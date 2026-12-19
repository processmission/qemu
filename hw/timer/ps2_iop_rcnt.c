/*
 * Sony PlayStation 2 I/O processor root counters
 *
 * Copyright (c) 2026 Process Mission
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "hw/timer/ps2_iop_rcnt.h"
#include "hw/core/irq.h"
#include "hw/core/resettable.h"
#include "migration/vmstate.h"
#include "qemu/bitops.h"
#include "qemu/host-utils.h"
#include "qemu/log.h"
#include "qemu/module.h"
#include "qemu/timer.h"
#include "trace.h"

static uint64_t ps2_iop_rcnt_wrap(PS2IOPRcntCounter *c)
{
    return c->index < PS2_IOP_RCNT_BANK_NUM ? 1ULL << 16 : 1ULL << 32;
}

static uint64_t ps2_iop_rcnt_freq(PS2IOPRcntCounter *c)
{
    static const unsigned int prescale[] = { 1, 8, 16, 256 };

    switch (c->index) {
    case 0:
        return c->mode & PS2_IOP_RCNT_MODE_EXT ? PS2_IOP_RCNT_PIXEL_HZ
                                               : PS2_IOP_RCNT_CLOCK_HZ;
    case 1:
    case 3:
        return c->mode & PS2_IOP_RCNT_MODE_EXT ? PS2_IOP_RCNT_HBLANK_HZ
                                               : PS2_IOP_RCNT_CLOCK_HZ;
    case 2:
        return c->mode & PS2_IOP_RCNT_MODE_DIV8 ? PS2_IOP_RCNT_CLOCK_HZ / 8
                                                : PS2_IOP_RCNT_CLOCK_HZ;
    default:
        return PS2_IOP_RCNT_CLOCK_HZ /
               prescale[extract32(c->mode, PS2_IOP_RCNT_MODE_PRESCALE_SHIFT,
                                  2)];
    }
}

static bool ps2_iop_rcnt_counting(PS2IOPRcntCounter *c)
{
    if (!(c->mode & PS2_IOP_RCNT_MODE_GATE)) {
        return true;
    }
    /* Counters 2, 4 and 5 have no gate signal: gate modes 0 and 2 stop them. */
    if (c->index == 2 || c->index >= 4) {
        return extract32(c->mode, PS2_IOP_RCNT_MODE_GATE_MODE_SHIFT, 2) & 1;
    }
    return true;
}

/* Ticks from the count to the next target or overflow event. */
static uint64_t ps2_iop_rcnt_next_event(PS2IOPRcntCounter *c, uint64_t count)
{
    uint64_t wrap = ps2_iop_rcnt_wrap(c);
    uint64_t to_target = ((c->target - count - 1) & (wrap - 1)) + 1;

    return MIN(wrap - count, to_target);
}

static void ps2_iop_rcnt_new_irq_mode(PS2IOPRcntCounter *c)
{
    c->mode &= ~PS2_IOP_RCNT_MODE_FLAGS;
    c->mode |= PS2_IOP_RCNT_MODE_IRQ_EN;
    c->irq_mode = c->mode & (PS2_IOP_RCNT_MODE_REPEAT |
                             PS2_IOP_RCNT_MODE_TOGGLE);
}

static void ps2_iop_rcnt_event(PS2IOPRcntCounter *c, bool overflow)
{
    uint32_t flag = overflow ? PS2_IOP_RCNT_MODE_OVF_FLAG
                             : PS2_IOP_RCNT_MODE_TGT_FLAG;
    uint32_t enable = overflow ? PS2_IOP_RCNT_MODE_OVF_IRQ
                               : PS2_IOP_RCNT_MODE_TGT_IRQ;
    bool repeat = c->irq_mode & PS2_IOP_RCNT_MODE_REPEAT;
    bool toggle = c->irq_mode & PS2_IOP_RCNT_MODE_TOGGLE;

    if (c->mode & enable) {
        if (c->mode & PS2_IOP_RCNT_MODE_IRQ_EN) {
            if (repeat || !(c->mode & flag)) {
                trace_ps2_iop_rcnt_irq(c->index, overflow);
                qemu_irq_pulse(c->irq);
            }
            /* A pulse drops bit 10 for a few cycles only: it stays set. */
            if (toggle) {
                c->mode ^= PS2_IOP_RCNT_MODE_IRQ_EN;
            }
        } else if (repeat && toggle) {
            c->mode ^= PS2_IOP_RCNT_MODE_IRQ_EN;
        }
    }
    c->mode |= flag;
}

static void ps2_iop_rcnt_advance(PS2IOPRcntCounter *c, uint64_t delta)
{
    uint64_t wrap = ps2_iop_rcnt_wrap(c);
    uint64_t period = (c->mode & PS2_IOP_RCNT_MODE_ZRET) && c->target ?
                      c->target : wrap;
    uint64_t count = c->count;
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
        if (count == c->target) {
            ps2_iop_rcnt_event(c, false);
            if (c->mode & PS2_IOP_RCNT_MODE_ZRET) {
                count = 0;
            }
        }

        /* Once the events repeat, whole pairs of periods change nothing. */
        if (since_event >= 3 * period && delta >= 2 * period) {
            delta %= 2 * period;
        }
    }
    c->count = count;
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
    bool repeat = c->irq_mode & PS2_IOP_RCNT_MODE_REPEAT;
    bool toggle = c->irq_mode & PS2_IOP_RCNT_MODE_TOGGLE;

    if (!(c->mode & PS2_IOP_RCNT_MODE_IRQ_EN) && !(repeat && toggle)) {
        return false;
    }
    if (repeat) {
        return c->mode & (PS2_IOP_RCNT_MODE_TGT_IRQ |
                          PS2_IOP_RCNT_MODE_OVF_IRQ);
    }
    return ((c->mode & PS2_IOP_RCNT_MODE_TGT_IRQ) &&
            !(c->mode & PS2_IOP_RCNT_MODE_TGT_FLAG)) ||
           ((c->mode & PS2_IOP_RCNT_MODE_OVF_IRQ) &&
            !(c->mode & PS2_IOP_RCNT_MODE_OVF_FLAG));
}

static void ps2_iop_rcnt_schedule(PS2IOPRcntCounter *c)
{
    uint64_t n;

    if (!ps2_iop_rcnt_counting(c) || !ps2_iop_rcnt_can_fire(c)) {
        timer_del(c->timer);
        return;
    }

    n = ps2_iop_rcnt_next_event(c, c->count);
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
    switch (reg) {
    case PS2_IOP_RCNT_COUNT:
        value = c->count;
        break;
    case PS2_IOP_RCNT_COUNT_HI:
        value = c->count >> 16;
        break;
    case PS2_IOP_RCNT_MODE:
        /* Reading the mode clears the flags and sets bit 10. */
        value = c->mode;
        ps2_iop_rcnt_new_irq_mode(c);
        ps2_iop_rcnt_schedule(c);
        break;
    case PS2_IOP_RCNT_TARGET:
        value = c->target;
        break;
    case PS2_IOP_RCNT_TARGET_HI:
        value = c->target >> 16;
        break;
    }
    trace_ps2_iop_rcnt_read(c->index, reg, value);
    return value;
}

static void ps2_iop_rcnt_write(PS2IOPRcntState *s, int bank, hwaddr addr,
                               uint64_t value, unsigned int size)
{
    int64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    PS2IOPRcntCounter *c;
    uint32_t mask, old;
    hwaddr reg;

    c = ps2_iop_rcnt_decode(s, bank, addr, size, &reg);
    if (!c) {
        return;
    }
    mask = ps2_iop_rcnt_wrap(c) - 1;

    trace_ps2_iop_rcnt_write(c->index, reg, value);
    ps2_iop_rcnt_sync(c, now);
    switch (reg) {
    case PS2_IOP_RCNT_COUNT:
        c->count = value & mask;
        ps2_iop_rcnt_rebase(c, now);
        break;
    case PS2_IOP_RCNT_COUNT_HI:
        /* Clears the low 16 bits, matching PCSX2 IopHwWrite.cpp. */
        c->count = value << 16;
        ps2_iop_rcnt_rebase(c, now);
        break;
    case PS2_IOP_RCNT_MODE:
        old = c->mode;
        c->mode = (value & PS2_IOP_RCNT_MODE_WRITE) |
                  (old & (PS2_IOP_RCNT_MODE_IRQ_EN | PS2_IOP_RCNT_MODE_FLAGS));
        /*
         * Matches PCSX2 IopCounters.cpp: any raised flag together with any
         * enabled IRQ bit (not necessarily paired) preserves flags/irq_mode.
         */
        if (!((old & PS2_IOP_RCNT_MODE_FLAGS) &&
              (old & (PS2_IOP_RCNT_MODE_TGT_IRQ |
                      PS2_IOP_RCNT_MODE_OVF_IRQ)))) {
            ps2_iop_rcnt_new_irq_mode(c);
        }
        if ((c->mode & PS2_IOP_RCNT_MODE_GATE) &&
            (c->index == 0 || c->index == 1 || c->index == 3)) {
            qemu_log_mask(LOG_UNIMP, "%s: counter %d blank gate\n",
                          __func__, c->index);
        }
        c->count = 0;
        ps2_iop_rcnt_rebase(c, now);
        break;
    case PS2_IOP_RCNT_TARGET:
        c->target = value & mask;
        break;
    case PS2_IOP_RCNT_TARGET_HI:
        /* Clears the low 16 bits, matching PCSX2 IopHwWrite.cpp. */
        c->target = value << 16;
        break;
    }
    ps2_iop_rcnt_schedule(c);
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
        c->count = 0;
        c->mode = PS2_IOP_RCNT_MODE_IRQ_EN;
        c->target = 0;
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

        c->index = i;
        c->timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, ps2_iop_rcnt_expire, c);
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
        VMSTATE_UINT32(count, PS2IOPRcntCounter),
        VMSTATE_UINT32(mode, PS2IOPRcntCounter),
        VMSTATE_UINT32(target, PS2IOPRcntCounter),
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

        if (c->count >= wrap || c->target >= wrap ||
            (c->mode & ~0x7fffu) ||
            (c->irq_mode & ~(PS2_IOP_RCNT_MODE_REPEAT |
                             PS2_IOP_RCNT_MODE_TOGGLE)) ||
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
