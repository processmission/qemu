/*
 * Sony PlayStation 2 I/O processor root counters
 *
 * Copyright (c) 2026 Process Mission
 * Copyright (c) 2026 Mig Yang <temashking@foxmail.com>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "hw/timer/ps2_iop_rcnt.h"
#include "hw/core/irq.h"
#include "hw/core/register.h"
#include "hw/core/resettable.h"
#include "migration/vmstate.h"
#include "qemu/bitops.h"
#include "qemu/host-utils.h"
#include "qemu/log.h"
#include "qemu/module.h"
#include "qemu/timer.h"
#include "trace.h"

REG32(COUNT, PS2_IOP_RCNT_COUNT)
REG32(MODE, PS2_IOP_RCNT_MODE)
    FIELD(MODE, GATE, 0, 1)
    FIELD(MODE, GATE_MODE, 1, 2)
    FIELD(MODE, ZRET, 3, 1)
    FIELD(MODE, TGT_IRQ, 4, 1)
    FIELD(MODE, OVF_IRQ, 5, 1)
    FIELD(MODE, REPEAT, 6, 1)
    FIELD(MODE, TOGGLE, 7, 1)
    FIELD(MODE, EXT, 8, 1)
    FIELD(MODE, DIV8, 9, 1)
    FIELD(MODE, IRQ_EN, 10, 1)
    FIELD(MODE, TGT_FLAG, 11, 1)
    FIELD(MODE, OVF_FLAG, 12, 1)
    FIELD(MODE, PRESCALE, 13, 2)
REG32(TARGET, PS2_IOP_RCNT_TARGET)

static PS2IOPRcntCounter *ps2_iop_rcnt_from_reg(PS2IOPRcntState *s,
                                                RegisterInfo *reg)
{
    for (int i = 0; i < PS2_IOP_RCNT_NUM; i++) {
        if (reg >= s->cnt[i].regs_info &&
            reg < s->cnt[i].regs_info + PS2_IOP_RCNT_CH_R_MAX) {
            return &s->cnt[i];
        }
    }
    g_assert_not_reached();
}

static uint64_t ps2_iop_rcnt_wrap(PS2IOPRcntCounter *c)
{
    return c->index < PS2_IOP_RCNT_BANK_NUM ? 1ULL << 16 : 1ULL << 32;
}

static uint64_t ps2_iop_rcnt_freq(PS2IOPRcntCounter *c)
{
    static const unsigned int prescale[] = { 1, 8, 16, 256 };
    uint32_t mode = c->regs[R_MODE];

    switch (c->index) {
    case 0:
        return FIELD_EX32(mode, MODE, EXT) ? PS2_IOP_RCNT_PIXEL_HZ
                                           : PS2_IOP_RCNT_CLOCK_HZ;
    case 1:
    case 3:
        return FIELD_EX32(mode, MODE, EXT) ? PS2_IOP_RCNT_HBLANK_HZ
                                           : PS2_IOP_RCNT_CLOCK_HZ;
    case 2:
        return FIELD_EX32(mode, MODE, DIV8) ? PS2_IOP_RCNT_CLOCK_HZ / 8
                                            : PS2_IOP_RCNT_CLOCK_HZ;
    default:
        return PS2_IOP_RCNT_CLOCK_HZ /
               prescale[FIELD_EX32(mode, MODE, PRESCALE)];
    }
}

static bool ps2_iop_rcnt_counting(PS2IOPRcntCounter *c)
{
    uint32_t mode = c->regs[R_MODE];

    if (!FIELD_EX32(mode, MODE, GATE)) {
        return true;
    }
    /* Counters 2, 4 and 5 have no gate signal: gate modes 0 and 2 stop them. */
    if (c->index == 2 || c->index >= 4) {
        return FIELD_EX32(mode, MODE, GATE_MODE) & 1;
    }
    return true;
}

/* Ticks from the count to the next target or overflow event. */
static uint64_t ps2_iop_rcnt_next_event(PS2IOPRcntCounter *c, uint64_t count)
{
    uint64_t wrap = ps2_iop_rcnt_wrap(c);
    uint64_t to_target = ((c->regs[R_TARGET] - count - 1) & (wrap - 1)) + 1;

    return MIN(wrap - count, to_target);
}

static void ps2_iop_rcnt_new_irq_mode(PS2IOPRcntCounter *c)
{
    c->regs[R_MODE] &= ~PS2_IOP_RCNT_MODE_FLAGS;
    c->regs[R_MODE] |= R_MODE_IRQ_EN_MASK;
    c->irq_mode = c->regs[R_MODE] & (R_MODE_REPEAT_MASK | R_MODE_TOGGLE_MASK);
}

static void ps2_iop_rcnt_event(PS2IOPRcntCounter *c, bool overflow)
{
    uint32_t flag = overflow ? R_MODE_OVF_FLAG_MASK : R_MODE_TGT_FLAG_MASK;
    uint32_t enable = overflow ? R_MODE_OVF_IRQ_MASK : R_MODE_TGT_IRQ_MASK;
    bool repeat = c->irq_mode & R_MODE_REPEAT_MASK;
    bool toggle = c->irq_mode & R_MODE_TOGGLE_MASK;

    if (c->regs[R_MODE] & enable) {
        if (c->regs[R_MODE] & R_MODE_IRQ_EN_MASK) {
            if (repeat || !(c->regs[R_MODE] & flag)) {
                trace_ps2_iop_rcnt_irq(c->index, overflow);
                qemu_irq_pulse(c->irq);
            }
            /* A pulse drops bit 10 for a few cycles only: it stays set. */
            if (toggle) {
                c->regs[R_MODE] ^= R_MODE_IRQ_EN_MASK;
            }
        } else if (repeat && toggle) {
            c->regs[R_MODE] ^= R_MODE_IRQ_EN_MASK;
        }
    }
    c->regs[R_MODE] |= flag;
}

static void ps2_iop_rcnt_advance(PS2IOPRcntCounter *c, uint64_t delta)
{
    uint64_t wrap = ps2_iop_rcnt_wrap(c);
    uint32_t target = c->regs[R_TARGET];
    uint64_t period = FIELD_EX32(c->regs[R_MODE], MODE, ZRET) && target ?
                      target : wrap;
    uint64_t count = c->regs[R_COUNT];
    uint64_t since_event = 0;
    bool seen = false;

    while (delta) {
        uint64_t step = ps2_iop_rcnt_next_event(c, count);

        if (delta < step) {
            count += delta;
            break;
        }
        delta -= step;
        count += step;
        if (seen) {
            since_event += step;
        }
        seen = true;

        /* The overflow is seen first; it rearms a target at 0. */
        if (count == wrap) {
            count = 0;
            ps2_iop_rcnt_event(c, true);
        }
        if (count == target) {
            ps2_iop_rcnt_event(c, false);
            if (FIELD_EX32(c->regs[R_MODE], MODE, ZRET)) {
                count = 0;
            }
        }

        /* Once the events repeat, whole pairs of periods change nothing. */
        if (since_event >= 3 * period && delta >= 2 * period) {
            delta %= 2 * period;
        }
    }
    c->regs[R_COUNT] = count;
}

static void ps2_iop_rcnt_rebase(PS2IOPRcntCounter *c, int64_t now)
{
    c->base_ns = now;
    c->ticks_seen = 0;
}

static void ps2_iop_rcnt_sync(PS2IOPRcntCounter *c, int64_t now)
{
    uint64_t ticks;

    if (!ps2_iop_rcnt_counting(c)) {
        ps2_iop_rcnt_rebase(c, now);
        return;
    }
    if (now <= c->base_ns) {
        return;
    }

    ticks = muldiv64(now - c->base_ns, ps2_iop_rcnt_freq(c),
                     NANOSECONDS_PER_SECOND);
    if (ticks > c->ticks_seen) {
        uint64_t delta = ticks - c->ticks_seen;

        c->ticks_seen = ticks;
        ps2_iop_rcnt_advance(c, delta);
    }
}

/* Whether a later target or overflow event can still pulse the IRQ. */
static bool ps2_iop_rcnt_can_fire(PS2IOPRcntCounter *c)
{
    uint32_t mode = c->regs[R_MODE];
    bool repeat = c->irq_mode & R_MODE_REPEAT_MASK;
    bool toggle = c->irq_mode & R_MODE_TOGGLE_MASK;

    if (!(mode & R_MODE_IRQ_EN_MASK) && !(repeat && toggle)) {
        return false;
    }
    if (repeat) {
        return mode & (R_MODE_TGT_IRQ_MASK | R_MODE_OVF_IRQ_MASK);
    }
    return ((mode & R_MODE_TGT_IRQ_MASK) && !(mode & R_MODE_TGT_FLAG_MASK)) ||
           ((mode & R_MODE_OVF_IRQ_MASK) && !(mode & R_MODE_OVF_FLAG_MASK));
}

static void ps2_iop_rcnt_schedule(PS2IOPRcntCounter *c)
{
    uint64_t n;

    if (!ps2_iop_rcnt_counting(c) || !ps2_iop_rcnt_can_fire(c)) {
        timer_del(c->timer);
        return;
    }

    n = ps2_iop_rcnt_next_event(c, c->regs[R_COUNT]);
    timer_mod(c->timer, c->base_ns + 1 +
              muldiv64(c->ticks_seen + n, NANOSECONDS_PER_SECOND,
                       ps2_iop_rcnt_freq(c)));
}

static void ps2_iop_rcnt_expire(void *opaque)
{
    PS2IOPRcntCounter *c = opaque;

    ps2_iop_rcnt_sync(c, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL));
    ps2_iop_rcnt_schedule(c);
}

static void ps2_iop_rcnt_count_post_write(RegisterInfo *reg, uint64_t val)
{
    PS2IOPRcntState *s = PS2_IOP_RCNT(reg->opaque);
    PS2IOPRcntCounter *c = ps2_iop_rcnt_from_reg(s, reg);

    if (!device_is_in_reset(DEVICE(s))) {
        ps2_iop_rcnt_rebase(c, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL));
        ps2_iop_rcnt_schedule(c);
    }
}

static uint64_t ps2_iop_rcnt_mode_post_read(RegisterInfo *reg, uint64_t val)
{
    PS2IOPRcntState *s = PS2_IOP_RCNT(reg->opaque);
    PS2IOPRcntCounter *c = ps2_iop_rcnt_from_reg(s, reg);

    /* Reading the mode clears the flags and sets bit 10. */
    ps2_iop_rcnt_new_irq_mode(c);
    ps2_iop_rcnt_schedule(c);
    return val;
}

static uint64_t ps2_iop_rcnt_mode_pre_write(RegisterInfo *reg, uint64_t val)
{
    PS2IOPRcntState *s = PS2_IOP_RCNT(reg->opaque);
    PS2IOPRcntCounter *c = ps2_iop_rcnt_from_reg(s, reg);
    uint32_t old = c->regs[R_MODE];

    /*
     * Matches PCSX2 IopCounters.cpp: any raised flag together with any
     * enabled IRQ bit (not necessarily paired) preserves flags/irq_mode.
     */
    if (!((old & PS2_IOP_RCNT_MODE_FLAGS) &&
          (old & (R_MODE_TGT_IRQ_MASK | R_MODE_OVF_IRQ_MASK)))) {
        val = (val & ~PS2_IOP_RCNT_MODE_FLAGS) | R_MODE_IRQ_EN_MASK;
        c->irq_mode = val & (R_MODE_REPEAT_MASK | R_MODE_TOGGLE_MASK);
    }
    if (FIELD_EX32(val, MODE, GATE) &&
        (c->index == 0 || c->index == 1 || c->index == 3)) {
        qemu_log_mask(LOG_UNIMP, "%s: counter %d blank gate\n",
                      __func__, c->index);
    }
    c->regs[R_COUNT] = 0;
    return val;
}

static void ps2_iop_rcnt_mode_post_write(RegisterInfo *reg, uint64_t val)
{
    PS2IOPRcntState *s = PS2_IOP_RCNT(reg->opaque);
    PS2IOPRcntCounter *c = ps2_iop_rcnt_from_reg(s, reg);

    if (!device_is_in_reset(DEVICE(s))) {
        ps2_iop_rcnt_rebase(c, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL));
        ps2_iop_rcnt_schedule(c);
    }
}

static void ps2_iop_rcnt_target_post_write(RegisterInfo *reg, uint64_t val)
{
    PS2IOPRcntState *s = PS2_IOP_RCNT(reg->opaque);
    PS2IOPRcntCounter *c = ps2_iop_rcnt_from_reg(s, reg);

    if (!device_is_in_reset(DEVICE(s))) {
        ps2_iop_rcnt_schedule(c);
    }
}

static const RegisterAccessInfo ps2_iop_rcnt16_regs_info[] = {
    {
        .name = "COUNT",
        .addr = A_COUNT,
        .ro = ~0xffffu,
        .post_write = ps2_iop_rcnt_count_post_write,
    }, {
        .name = "MODE",
        .addr = A_MODE,
        .reset = R_MODE_IRQ_EN_MASK,
        .ro = ~PS2_IOP_RCNT_MODE_WRITE,
        .post_read = ps2_iop_rcnt_mode_post_read,
        .pre_write = ps2_iop_rcnt_mode_pre_write,
        .post_write = ps2_iop_rcnt_mode_post_write,
    }, {
        .name = "TARGET",
        .addr = A_TARGET,
        .ro = ~0xffffu,
        .post_write = ps2_iop_rcnt_target_post_write,
    },
};

static const RegisterAccessInfo ps2_iop_rcnt32_regs_info[] = {
    {
        .name = "COUNT",
        .addr = A_COUNT,
        .post_write = ps2_iop_rcnt_count_post_write,
    }, {
        .name = "MODE",
        .addr = A_MODE,
        .reset = R_MODE_IRQ_EN_MASK,
        .ro = ~PS2_IOP_RCNT_MODE_WRITE,
        .post_read = ps2_iop_rcnt_mode_post_read,
        .pre_write = ps2_iop_rcnt_mode_pre_write,
        .post_write = ps2_iop_rcnt_mode_post_write,
    }, {
        .name = "TARGET",
        .addr = A_TARGET,
        .post_write = ps2_iop_rcnt_target_post_write,
    },
};

static PS2IOPRcntCounter *ps2_iop_rcnt_decode(PS2IOPRcntState *s, int bank,
                                              hwaddr addr, unsigned int size,
                                              hwaddr *reg)
{
    PS2IOPRcntCounter *c = &s->cnt[bank * PS2_IOP_RCNT_BANK_NUM +
                                   addr / PS2_IOP_RCNT_STRIDE];

    *reg = addr % PS2_IOP_RCNT_STRIDE;
    if (size == 1) {
        qemu_log_mask(LOG_GUEST_ERROR, "%s: byte access to counter %d "
                      "ignored\n", __func__, c->index);
        return NULL;
    }
    switch (*reg) {
    case PS2_IOP_RCNT_COUNT:
    case PS2_IOP_RCNT_MODE:
    case PS2_IOP_RCNT_TARGET:
        return c;
    case PS2_IOP_RCNT_COUNT_HI:
    case PS2_IOP_RCNT_TARGET_HI:
        /* The upper halves of the 32-bit counters */
        if (bank && size == 2) {
            return c;
        }
        break;
    }
    qemu_log_mask(LOG_GUEST_ERROR, "%s: bad %u-byte access to counter %d "
                  "offset 0x%" HWADDR_PRIx "\n", __func__, size, c->index,
                  *reg);
    return NULL;
}

static uint64_t ps2_iop_rcnt_read(PS2IOPRcntState *s, int bank, hwaddr addr,
                                  unsigned int size)
{
    PS2IOPRcntCounter *c;
    uint64_t value = 0;
    hwaddr reg;

    c = ps2_iop_rcnt_decode(s, bank, addr, size, &reg);
    if (!c) {
        return 0;
    }

    ps2_iop_rcnt_sync(c, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL));
    if (reg == PS2_IOP_RCNT_COUNT_HI || reg == PS2_IOP_RCNT_TARGET_HI) {
        value = register_read_memory(c->reg_array, reg - 2, 4) >> 16;
    } else {
        value = register_read_memory(c->reg_array, reg, 4);
    }
    trace_ps2_iop_rcnt_read(c->index, reg, value);
    return value;
}

static void ps2_iop_rcnt_write(PS2IOPRcntState *s, int bank, hwaddr addr,
                               uint64_t value, unsigned int size)
{
    PS2IOPRcntCounter *c;
    hwaddr reg;

    c = ps2_iop_rcnt_decode(s, bank, addr, size, &reg);
    if (!c) {
        return;
    }

    trace_ps2_iop_rcnt_write(c->index, reg, value);
    ps2_iop_rcnt_sync(c, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL));
    if (reg == PS2_IOP_RCNT_COUNT_HI || reg == PS2_IOP_RCNT_TARGET_HI) {
        /* Clears the low 16 bits, matching PCSX2 IopHwWrite.cpp. */
        register_write_memory(c->reg_array, reg - 2, value << 16, 4);
    } else {
        register_write_memory(c->reg_array, reg, value, 4);
    }
}

static uint64_t ps2_iop_rcnt_read16(void *opaque, hwaddr addr,
                                    unsigned int size)
{
    return ps2_iop_rcnt_read(opaque, 0, addr, size);
}

static void ps2_iop_rcnt_write16(void *opaque, hwaddr addr, uint64_t value,
                                 unsigned int size)
{
    ps2_iop_rcnt_write(opaque, 0, addr, value, size);
}

static uint64_t ps2_iop_rcnt_read32(void *opaque, hwaddr addr,
                                    unsigned int size)
{
    return ps2_iop_rcnt_read(opaque, 1, addr, size);
}

static void ps2_iop_rcnt_write32(void *opaque, hwaddr addr, uint64_t value,
                                 unsigned int size)
{
    ps2_iop_rcnt_write(opaque, 1, addr, value, size);
}

static const MemoryRegionOps ps2_iop_rcnt_ops[2] = {
    {
        .read = ps2_iop_rcnt_read16,
        .write = ps2_iop_rcnt_write16,
        .endianness = DEVICE_LITTLE_ENDIAN,
        .impl = {
            .min_access_size = 1,
            .max_access_size = 4,
        },
        .valid = {
            .min_access_size = 1,
            .max_access_size = 4,
        },
    },
    {
        .read = ps2_iop_rcnt_read32,
        .write = ps2_iop_rcnt_write32,
        .endianness = DEVICE_LITTLE_ENDIAN,
        .impl = {
            .min_access_size = 1,
            .max_access_size = 4,
        },
        .valid = {
            .min_access_size = 1,
            .max_access_size = 4,
        },
    },
};

static void ps2_iop_rcnt_reset_hold(Object *obj, ResetType type)
{
    PS2IOPRcntState *s = PS2_IOP_RCNT(obj);
    int64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);

    for (int i = 0; i < PS2_IOP_RCNT_NUM; i++) {
        PS2IOPRcntCounter *c = &s->cnt[i];

        timer_del(c->timer);
        for (int r = 0; r < PS2_IOP_RCNT_CH_R_MAX; r++) {
            register_reset(&c->regs_info[r]);
        }
        c->irq_mode = 0;
        ps2_iop_rcnt_rebase(c, now);
    }
}

static void ps2_iop_rcnt_init(Object *obj)
{
    PS2IOPRcntState *s = PS2_IOP_RCNT(obj);

    for (int i = 0; i < 2; i++) {
        memory_region_init_io(&s->iomem[i], obj, &ps2_iop_rcnt_ops[i], s,
                              i ? TYPE_PS2_IOP_RCNT "2" : TYPE_PS2_IOP_RCNT,
                              PS2_IOP_RCNT_SIZE);
        sysbus_init_mmio(SYS_BUS_DEVICE(obj), &s->iomem[i]);
    }

    for (int i = 0; i < PS2_IOP_RCNT_NUM; i++) {
        PS2IOPRcntCounter *c = &s->cnt[i];
        int bank = i / PS2_IOP_RCNT_BANK_NUM;
        const RegisterAccessInfo *info = bank ? ps2_iop_rcnt32_regs_info
                                              : ps2_iop_rcnt16_regs_info;
        int n = bank ? ARRAY_SIZE(ps2_iop_rcnt32_regs_info)
                     : ARRAY_SIZE(ps2_iop_rcnt16_regs_info);

        c->index = i;
        c->timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, ps2_iop_rcnt_expire, c);
        c->reg_array = register_init_block32(DEVICE(obj), info, n,
                                             c->regs_info, c->regs,
                                             &ps2_iop_rcnt_ops[bank], false,
                                             0);
        sysbus_init_irq(SYS_BUS_DEVICE(obj), &c->irq);
    }
}

static void ps2_iop_rcnt_finalize(Object *obj)
{
    PS2IOPRcntState *s = PS2_IOP_RCNT(obj);

    for (int i = 0; i < PS2_IOP_RCNT_NUM; i++) {
        timer_free(s->cnt[i].timer);
    }
}

static const VMStateDescription vmstate_ps2_iop_rcnt_counter = {
    .name = TYPE_PS2_IOP_RCNT "/counter",
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_TIMER_PTR(timer, PS2IOPRcntCounter),
        VMSTATE_UINT32_ARRAY(regs, PS2IOPRcntCounter, PS2_IOP_RCNT_CH_R_MAX),
        VMSTATE_UINT32(irq_mode, PS2IOPRcntCounter),
        VMSTATE_INT64(base_ns, PS2IOPRcntCounter),
        VMSTATE_UINT64(ticks_seen, PS2IOPRcntCounter),
        VMSTATE_END_OF_LIST()
    },
};

static int ps2_iop_rcnt_post_load(void *opaque, int version_id)
{
    PS2IOPRcntState *s = opaque;
    int64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);

    for (int i = 0; i < PS2_IOP_RCNT_NUM; i++) {
        PS2IOPRcntCounter *c = &s->cnt[i];
        uint64_t wrap = ps2_iop_rcnt_wrap(c);

        if (c->regs[R_COUNT] >= wrap || c->regs[R_TARGET] >= wrap ||
            (c->regs[R_MODE] & ~0x7fffu) ||
            (c->irq_mode & ~(R_MODE_REPEAT_MASK | R_MODE_TOGGLE_MASK)) ||
            c->base_ns > now) {
            return -EINVAL;
        }
    }
    return 0;
}

static const VMStateDescription vmstate_ps2_iop_rcnt = {
    .name = TYPE_PS2_IOP_RCNT,
    .version_id = 1,
    .minimum_version_id = 1,
    .post_load = ps2_iop_rcnt_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_STRUCT_ARRAY(cnt, PS2IOPRcntState, PS2_IOP_RCNT_NUM, 1,
                             vmstate_ps2_iop_rcnt_counter, PS2IOPRcntCounter),
        VMSTATE_END_OF_LIST()
    },
};

static void ps2_iop_rcnt_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    ResettableClass *rc = RESETTABLE_CLASS(klass);

    dc->desc = "Sony PlayStation 2 IOP root counters";
    rc->phases.hold = ps2_iop_rcnt_reset_hold;
    dc->vmsd = &vmstate_ps2_iop_rcnt;
}

static const TypeInfo ps2_iop_rcnt_types[] = {
    {
        .name = TYPE_PS2_IOP_RCNT,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(PS2IOPRcntState),
        .instance_init = ps2_iop_rcnt_init,
        .instance_finalize = ps2_iop_rcnt_finalize,
        .class_init = ps2_iop_rcnt_class_init,
    },
};

DEFINE_TYPES(ps2_iop_rcnt_types);
