/*
 * Sony PlayStation 2 Emotion Engine timers
 *
 * Four 16-bit up-counters clocked from the bus clock input (optionally
 * divided by 16 or 256) or from an NTSC-rate HBLANK approximation.  Each
 * can raise an interrupt on a compare match or an overflow, and can
 * return to zero on a compare match.  The counters advance lazily from
 * QEMU_CLOCK_VIRTUAL; a QEMUTimer is only armed when an interrupt is
 * enabled.  Gating and HOLD latching are not modelled.
 *
 * Copyright (c) 2026 Process Mission
 * Copyright (c) 2026 Mig Yang <temashking@foxmail.com>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "hw/timer/ps2_timer.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-clock.h"
#include "hw/core/register.h"
#include "hw/core/resettable.h"
#include "migration/vmstate.h"
#include "qapi/error.h"
#include "qemu/host-utils.h"
#include "qemu/log.h"
#include "qemu/module.h"
#include "qemu/timer.h"

REG32(COUNT, PS2_TIMER_COUNT)
REG32(MODE, PS2_TIMER_MODE)
    FIELD(MODE, CLKS, 0, 2)
    FIELD(MODE, GATE, 2, 1)
    FIELD(MODE, ZRET, 6, 1)
    FIELD(MODE, CUE, 7, 1)
    FIELD(MODE, CMPE, 8, 1)
    FIELD(MODE, OVFE, 9, 1)
    FIELD(MODE, EQUF, 10, 1)
    FIELD(MODE, OVFF, 11, 1)
REG32(COMP, PS2_TIMER_COMP)
REG32(HOLD, PS2_TIMER_HOLD)

static PS2TimerChannel *ps2_timer_channel_from_reg(PS2TimerState *s,
                                                   RegisterInfo *reg,
                                                   int *index)
{
    for (int i = 0; i < PS2_TIMER_NUM; i++) {
        if (reg >= s->ch[i].regs_info &&
            reg < s->ch[i].regs_info + PS2_TIMER_CH_R_MAX) {
            if (index) {
                *index = i;
            }
            return &s->ch[i];
        }
    }
    g_assert_not_reached();
}

static uint64_t ps2_timer_freq(PS2TimerChannel *t)
{
    uint64_t bus_hz = clock_get_hz(t->busclk);

    switch (FIELD_EX32(t->regs[R_MODE], MODE, CLKS)) {
    case 0:
        return bus_hz;
    case 1:
        return bus_hz / 16;
    case 2:
        return bus_hz / 256;
    default:
        /* Fixed NTSC scanline rate; PAL and GS-driven HBLANK are unmodelled. */
        return bus_hz / PS2_TIMER_HBLANK_DIV_NTSC;
    }
}

static uint32_t ps2_timer_period(PS2TimerChannel *t)
{
    return t->regs[R_COMP] ? t->regs[R_COMP] : 0x10000;
}

static void ps2_timer_advance(PS2TimerChannel *t, uint64_t delta)
{
    uint32_t count = t->regs[R_COUNT];
    uint32_t mode = t->regs[R_MODE];
    uint32_t comp = t->regs[R_COMP];
    uint64_t c = count + delta;
    bool target = false;
    bool overflow = false;
    bool fire = false;

    if (FIELD_EX32(mode, MODE, ZRET)) {
        uint32_t period = ps2_timer_period(t);

        if (count >= period) {
            /* Started above the target: it has to wrap around first. */
            if (c > 0xffff) {
                overflow = true;
                c -= 0x10000;
            } else {
                period = 0;
            }
        }
        if (period && c >= period) {
            target = true;
            c %= period;
        }
    } else {
        if ((count < comp && c >= comp) || delta >= 0x10000) {
            target = true;
        }
        if (c > 0xffff) {
            overflow = true;
            c &= 0xffff;
            if (c >= comp) {
                target = true;
            }
        }
    }
    t->regs[R_COUNT] = c;

    if (target && FIELD_EX32(mode, MODE, CMPE) &&
        !FIELD_EX32(mode, MODE, EQUF)) {
        mode = FIELD_DP32(mode, MODE, EQUF, 1);
        fire = true;
    }
    if (overflow && FIELD_EX32(mode, MODE, OVFE) &&
        !FIELD_EX32(mode, MODE, OVFF)) {
        mode = FIELD_DP32(mode, MODE, OVFF, 1);
        fire = true;
    }
    t->regs[R_MODE] = mode;
    if (fire) {
        qemu_irq_pulse(t->irq);
    }
}

static void ps2_timer_sync(PS2TimerChannel *t, int64_t now)
{
    uint64_t ticks;

    if (!FIELD_EX32(t->regs[R_MODE], MODE, CUE) || now < t->base_ns) {
        t->base_ns = now;
        t->ticks_seen = 0;
        return;
    }

    ticks = muldiv64(now - t->base_ns, ps2_timer_freq(t),
                     NANOSECONDS_PER_SECOND);
    if (ticks > t->ticks_seen) {
        uint64_t delta = ticks - t->ticks_seen;

        t->ticks_seen = ticks;
        ps2_timer_advance(t, delta);
    }
}

static void ps2_timer_rebase(PS2TimerChannel *t, int64_t now)
{
    t->base_ns = now;
    t->ticks_seen = 0;
}

static void ps2_timer_schedule(PS2TimerChannel *t)
{
    uint32_t mode = t->regs[R_MODE];
    uint32_t count = t->regs[R_COUNT];
    uint32_t comp = t->regs[R_COMP];
    uint64_t n;

    if (!FIELD_EX32(mode, MODE, CUE) ||
        !(mode & (R_MODE_CMPE_MASK | R_MODE_OVFE_MASK))) {
        timer_del(t->timer);
        return;
    }

    n = 0x10000 - count;
    if (FIELD_EX32(mode, MODE, ZRET)) {
        uint32_t period = ps2_timer_period(t);

        if (count < period) {
            n = period - count;
        }
    } else if (count < comp) {
        n = comp - count;
    }

    timer_mod(t->timer, t->base_ns + 1 +
              muldiv64(t->ticks_seen + n, NANOSECONDS_PER_SECOND,
                       ps2_timer_freq(t)));
}

static void ps2_timer_expire(void *opaque)
{
    PS2TimerChannel *t = opaque;

    ps2_timer_sync(t, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL));
    ps2_timer_schedule(t);
}

static uint64_t ps2_timer_count_post_read(RegisterInfo *reg, uint64_t val)
{
    PS2TimerState *s = PS2_TIMER(reg->opaque);
    PS2TimerChannel *t = ps2_timer_channel_from_reg(s, reg, NULL);

    ps2_timer_sync(t, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL));
    return t->regs[R_COUNT];
}

static void ps2_timer_count_post_write(RegisterInfo *reg, uint64_t val)
{
    PS2TimerState *s = PS2_TIMER(reg->opaque);
    PS2TimerChannel *t = ps2_timer_channel_from_reg(s, reg, NULL);

    if (!device_is_in_reset(DEVICE(s))) {
        ps2_timer_rebase(t, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL));
        ps2_timer_schedule(t);
    }
}

static uint64_t ps2_timer_mode_pre_write(RegisterInfo *reg, uint64_t val)
{
    PS2TimerState *s = PS2_TIMER(reg->opaque);
    int ch;

    ps2_timer_channel_from_reg(s, reg, &ch);
    if (FIELD_EX32(val, MODE, GATE)) {
        qemu_log_mask(LOG_UNIMP, "%s: timer %d gating is not modelled\n",
                      __func__, ch);
    }
    return val;
}

static void ps2_timer_mode_post_write(RegisterInfo *reg, uint64_t val)
{
    PS2TimerState *s = PS2_TIMER(reg->opaque);
    PS2TimerChannel *t = ps2_timer_channel_from_reg(s, reg, NULL);

    if (!device_is_in_reset(DEVICE(s))) {
        ps2_timer_rebase(t, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL));
        ps2_timer_schedule(t);
    }
}

static void ps2_timer_comp_post_write(RegisterInfo *reg, uint64_t val)
{
    PS2TimerState *s = PS2_TIMER(reg->opaque);
    PS2TimerChannel *t = ps2_timer_channel_from_reg(s, reg, NULL);

    if (!device_is_in_reset(DEVICE(s))) {
        ps2_timer_schedule(t);
    }
}

/* Only T0 and T1 expose the trailing HOLD entry. */
static const RegisterAccessInfo ps2_timer_ch_regs_info[] = {
    {
        .name = "COUNT",
        .addr = A_COUNT,
        .ro = ~0xffffu,
        .post_read = ps2_timer_count_post_read,
        .post_write = ps2_timer_count_post_write,
    }, {
        .name = "MODE",
        .addr = A_MODE,
        .w1c = R_MODE_EQUF_MASK | R_MODE_OVFF_MASK,
        .ro = ~0xfffu,
        .pre_write = ps2_timer_mode_pre_write,
        .post_write = ps2_timer_mode_post_write,
    }, {
        .name = "COMP",
        .addr = A_COMP,
        .ro = ~0xffffu,
        .post_write = ps2_timer_comp_post_write,
    }, {
        .name = "HOLD",
        .addr = A_HOLD,
        .ro = ~0xffffu,
    },
};

static uint64_t ps2_timer_read(void *opaque, hwaddr addr, unsigned int size)
{
    PS2TimerState *s = opaque;
    int ch = addr / PS2_TIMER_STRIDE;

    return register_read_memory(s->ch[ch].reg_array,
                                addr % PS2_TIMER_STRIDE, size);
}

static void ps2_timer_write(void *opaque, hwaddr addr, uint64_t value,
                            unsigned int size)
{
    PS2TimerState *s = opaque;
    int ch = addr / PS2_TIMER_STRIDE;
    PS2TimerChannel *t = &s->ch[ch];

    /* Sync before register_write() reads old MODE flags for W1C clearing. */
    ps2_timer_sync(t, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL));
    register_write_memory(t->reg_array, addr % PS2_TIMER_STRIDE, value, size);
}

static const MemoryRegionOps ps2_timer_ops = {
    .read = ps2_timer_read,
    .write = ps2_timer_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .impl = {
        .min_access_size = 4,
        .max_access_size = 4,
    },
    .valid = {
        .min_access_size = 4,
        .max_access_size = 4,
    },
};

static void ps2_timer_reset_hold(Object *obj, ResetType type)
{
    PS2TimerState *s = PS2_TIMER(obj);
    int64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);

    for (int i = 0; i < PS2_TIMER_NUM; i++) {
        PS2TimerChannel *t = &s->ch[i];

        timer_del(t->timer);
        for (int r = 0; r < PS2_TIMER_CH_R_MAX; r++) {
            register_reset(&t->regs_info[r]);
        }
        ps2_timer_rebase(t, now);
    }
}

static void ps2_timer_init(Object *obj)
{
    PS2TimerState *s = PS2_TIMER(obj);

    memory_region_init_io(&s->iomem, obj, &ps2_timer_ops, s, TYPE_PS2_TIMER,
                          PS2_TIMER_SIZE);
    sysbus_init_mmio(SYS_BUS_DEVICE(obj), &s->iomem);
    s->busclk = qdev_init_clock_in(DEVICE(obj), "bus-clk", NULL, NULL, 0);

    for (int i = 0; i < PS2_TIMER_NUM; i++) {
        PS2TimerChannel *t = &s->ch[i];
        int n = i < 2 ? ARRAY_SIZE(ps2_timer_ch_regs_info)
                      : ARRAY_SIZE(ps2_timer_ch_regs_info) - 1;

        t->busclk = s->busclk;
        t->timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, ps2_timer_expire, t);
        t->reg_array = register_init_block32(DEVICE(obj),
                                             ps2_timer_ch_regs_info, n,
                                             t->regs_info, t->regs,
                                             &ps2_timer_ops, false, 0);
        sysbus_init_irq(SYS_BUS_DEVICE(obj), &t->irq);
    }
}

static void ps2_timer_realize(DeviceState *dev, Error **errp)
{
    PS2TimerState *s = PS2_TIMER(dev);

    if (!clock_has_source(s->busclk) ||
        clock_get_hz(s->busclk) < PS2_TIMER_HBLANK_DIV_NTSC) {
        error_setg(errp, "%s: bus-clk must be connected and at least %u Hz",
                   TYPE_PS2_TIMER, PS2_TIMER_HBLANK_DIV_NTSC);
    }
}

static void ps2_timer_finalize(Object *obj)
{
    PS2TimerState *s = PS2_TIMER(obj);

    for (int i = 0; i < PS2_TIMER_NUM; i++) {
        timer_free(s->ch[i].timer);
    }
}

static int ps2_timer_channel_post_load(void *opaque, int version_id)
{
    PS2TimerChannel *t = opaque;
    int64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);

    if (t->regs[R_COUNT] > 0xffff || t->regs[R_COMP] > 0xffff ||
        t->regs[R_HOLD] > 0xffff || t->base_ns > now) {
        return -EINVAL;
    }
    return 0;
}

static const VMStateDescription vmstate_ps2_timer_channel = {
    .name = TYPE_PS2_TIMER "/channel",
    .version_id = 1,
    .minimum_version_id = 1,
    .post_load = ps2_timer_channel_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_TIMER_PTR(timer, PS2TimerChannel),
        VMSTATE_UINT32_ARRAY(regs, PS2TimerChannel, PS2_TIMER_CH_R_MAX),
        VMSTATE_INT64(base_ns, PS2TimerChannel),
        VMSTATE_UINT64(ticks_seen, PS2TimerChannel),
        VMSTATE_END_OF_LIST()
    },
};

static const VMStateDescription vmstate_ps2_timer = {
    .name = TYPE_PS2_TIMER,
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_STRUCT_ARRAY(ch, PS2TimerState, PS2_TIMER_NUM, 1,
                             vmstate_ps2_timer_channel, PS2TimerChannel),
        VMSTATE_END_OF_LIST()
    },
};

static void ps2_timer_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    ResettableClass *rc = RESETTABLE_CLASS(klass);

    dc->desc = "PlayStation 2 EE timers";
    dc->realize = ps2_timer_realize;
    rc->phases.hold = ps2_timer_reset_hold;
    dc->vmsd = &vmstate_ps2_timer;
}

static const TypeInfo ps2_timer_types[] = {
    {
        .name = TYPE_PS2_TIMER,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(PS2TimerState),
        .instance_init = ps2_timer_init,
        .instance_finalize = ps2_timer_finalize,
        .class_init = ps2_timer_class_init,
    },
};

DEFINE_TYPES(ps2_timer_types);
