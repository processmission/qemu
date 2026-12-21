/*
 * Rockchip RK3588 six-channel bus timer
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "qemu/bitops.h"
#include "qemu/module.h"
#include "qemu/timer.h"
#include "qemu/units.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-clock.h"
#include "hw/core/sysbus.h"
#include "hw/timer/rk3588_timer.h"
#include "migration/vmstate.h"

#define TIMER_STRIDE       0x20
#define TIMER_LOAD_LO      0x00
#define TIMER_LOAD_HI      0x04
#define TIMER_CURRENT_LO   0x08
#define TIMER_CURRENT_HI   0x0c
#define TIMER_CONTROL      0x10
#define TIMER_INT_STATUS   0x18
#define TIMER_REVISION     0xf0
#define TIMER_REVISION_ID  0x11972006
#define TIMER_REVISION_WRITABLE 0xffff3fff

#define TIMER_ENABLE       BIT(0)
#define TIMER_ONESHOT      BIT(1)
#define TIMER_IRQ_ENABLE   BIT(2)

OBJECT_DECLARE_SIMPLE_TYPE(RK3588TimerState, RK3588_TIMER)

typedef struct RK3588TimerChannel {
    QEMUTimer event;
    qemu_irq irq;
    Clock *clock;
    uint64_t load;
    /* Reload limit while enabled, frozen count while disabled. */
    uint64_t count;
    uint64_t start_tick;
    uint64_t clock_tick;
    int64_t clock_ns;
    uint32_t clock_subtick; /* Fraction of a tick in billionths. */
    uint32_t control;
    bool pending;
    bool reset_asserted;
} RK3588TimerChannel;

struct RK3588TimerState {
    SysBusDevice parent_obj;
    MemoryRegion iomem;
    Clock *pclk;
    uint32_t revision;
    RK3588TimerChannel channel[RK3588_TIMER_CHANNELS];
};

OBJECT_DEFINE_SIMPLE_TYPE(RK3588TimerState, rk3588_timer, RK3588_TIMER,
                          SYS_BUS_DEVICE)

static uint64_t timer_ticks(const RK3588TimerChannel *c, int64_t ns,
                            uint32_t *subtick)
{
    uint64_t elapsed = ns - c->clock_ns;
    uint64_t hz = clock_get_hz(c->clock);
    uint64_t partial = elapsed % NANOSECONDS_PER_SECOND * hz + c->clock_subtick;

    if (subtick) {
        *subtick = partial % NANOSECONDS_PER_SECOND;
    }
    return c->clock_tick + elapsed / NANOSECONDS_PER_SECOND * hz +
           partial / NANOSECONDS_PER_SECOND;
}

static uint64_t timer_phase(const RK3588TimerChannel *c, uint64_t elapsed)
{
    if (elapsed > c->count && !(c->control & TIMER_ONESHOT)) {
        /* The terminal value is visible for one tick before reloading. */
        return elapsed % (c->count + 1);
    }
    return MIN(elapsed, c->count);
}

static uint64_t timer_count(const RK3588TimerChannel *c, unsigned int index,
                            uint64_t now)
{
    uint64_t phase;

    if (!(c->control & TIMER_ENABLE)) {
        return c->count;
    }

    phase = timer_phase(c, now - c->start_tick);
    /* The sixth channel of each bank counts up. */
    return index == RK3588_TIMER_CHANNELS - 1 ? phase : c->count - phase;
}

static void timer_update_irq(RK3588TimerChannel *c)
{
    qemu_set_irq(c->irq, c->pending && (c->control & TIMER_IRQ_ENABLE));
}

static void timer_expire(void *opaque)
{
    RK3588TimerChannel *c = opaque;

    c->pending = true;
    timer_update_irq(c);
}

static uint64_t timer_sync_at(RK3588TimerChannel *c, int64_t now,
                              uint32_t *subtick)
{
    /* Guest MMIO can observe the deadline before the callback runs. */
    if (timer_pending(&c->event) && timer_expired(&c->event, now)) {
        timer_del(&c->event);
        timer_expire(c);
    }
    return timer_ticks(c, now, subtick);
}

static uint64_t timer_sync(RK3588TimerChannel *c)
{
    return timer_sync_at(c, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL), NULL);
}

static void timer_schedule(RK3588TimerChannel *c, uint64_t now)
{
    uint32_t hz = clock_get_hz(c->clock);
    uint64_t elapsed, delay;

    timer_del(&c->event);
    /* While pending, only the visible count changes. */
    if (!hz || !(c->control & TIMER_ENABLE) || c->pending) {
        return;
    }

    elapsed = now - c->start_tick;
    if ((c->control & TIMER_ONESHOT) && elapsed >= MAX(c->count, 1)) {
        return;
    }
    delay = c->count - timer_phase(c, elapsed);
    if (!delay) {
        /* At the terminal value, schedule the next period. */
        delay = c->count + 1;
    }

    /* A 64-bit load can outlast QEMU's signed nanosecond clock. */
    if (delay <= timer_ticks(c, INT64_MAX, NULL) - now) {
        uint64_t ticks = now + delay - c->clock_tick;
        int64_t tail = (int64_t)(ticks % hz) * NANOSECONDS_PER_SECOND -
                       c->clock_subtick;
        uint64_t deadline_ns = c->clock_ns +
                               ticks / hz * NANOSECONDS_PER_SECOND;

        /* Truncation toward zero already rounds a negative tail up. */
        deadline_ns += (tail > 0 ? tail + hz - 1 : tail) / hz;
        timer_mod(&c->event, deadline_ns);
    }
}

static void timer_clock_update(void *opaque, ClockEvent event)
{
    RK3588TimerChannel *c = opaque;

    if (event == ClockPreUpdate) {
        int64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);

        c->clock_tick = timer_sync_at(c, now, &c->clock_subtick);
        c->clock_ns = now;
    } else {
        timer_schedule(c, c->clock_tick);
    }
}

static uint64_t rk3588_timer_read(void *opaque, hwaddr offset, unsigned size)
{
    RK3588TimerState *s = opaque;
    unsigned int index = offset / TIMER_STRIDE;
    RK3588TimerChannel *c;

    if (!clock_is_enabled(s->pclk)) {
        return 0;
    }
    if (index >= RK3588_TIMER_CHANNELS) {
        return offset == TIMER_REVISION ? s->revision : 0;
    }
    c = &s->channel[index];

    switch (offset % TIMER_STRIDE) {
    case TIMER_LOAD_LO:
        return (uint32_t)c->load;
    case TIMER_LOAD_HI:
        return c->load >> 32;
    case TIMER_CURRENT_LO:
        return (uint32_t)timer_count(c, index, timer_sync(c));
    case TIMER_CURRENT_HI:
        return timer_count(c, index, timer_sync(c)) >> 32;
    case TIMER_CONTROL:
        return c->control;
    case TIMER_INT_STATUS:
        timer_sync(c);
        return c->pending;
    default:
        return 0;
    }
}

static void rk3588_timer_write(void *opaque, hwaddr offset, uint64_t value,
                               unsigned size)
{
    RK3588TimerState *s = opaque;
    unsigned int index = offset / TIMER_STRIDE;
    RK3588TimerChannel *c;

    if (!clock_is_enabled(s->pclk)) {
        return;
    }
    if (index >= RK3588_TIMER_CHANNELS) {
        if (offset == TIMER_REVISION) {
            s->revision = value & TIMER_REVISION_WRITABLE;
        }
        return;
    }
    c = &s->channel[index];
    if (c->reset_asserted) {
        return;
    }

    switch (offset % TIMER_STRIDE) {
    case TIMER_LOAD_LO:
        c->load = deposit64(c->load, 0, 32, value);
        break;
    case TIMER_LOAD_HI:
        c->load = deposit64(c->load, 32, 32, value);
        break;
    case TIMER_CONTROL: {
        uint32_t changed = c->control ^ value;
        uint64_t now = timer_sync(c);

        if (changed & TIMER_ENABLE) {
            if (value & TIMER_ENABLE) {
                c->count = c->load;
                c->start_tick = now;
            } else {
                c->count = timer_count(c, index, now);
            }
        }
        c->control = value & (TIMER_ENABLE | TIMER_ONESHOT | TIMER_IRQ_ENABLE);
        if (changed & (TIMER_ENABLE | TIMER_ONESHOT)) {
            timer_schedule(c, now);
        }
        timer_update_irq(c);
        break;
    }
    case TIMER_INT_STATUS: {
        uint64_t now = timer_sync(c);

        /* The Linux Rockchip timer driver acknowledges by writing bit 0. */
        if ((value & 1) && c->pending) {
            c->pending = false;
            timer_update_irq(c);
            timer_schedule(c, now);
        }
        break;
    }
    }
}

static const MemoryRegionOps rk3588_timer_ops = {
    .read = rk3588_timer_read,
    .write = rk3588_timer_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 4, .max_access_size = 4 },
};

static void timer_channel_reset(RK3588TimerChannel *c)
{
    timer_del(&c->event);
    c->load = 0;
    c->count = 0;
    c->start_tick = 0;
    c->control = 0;
    c->pending = false;
    timer_update_irq(c);
}

static void timer_reset_input(void *opaque, int index, int level)
{
    RK3588TimerState *s = opaque;
    RK3588TimerChannel *c = &s->channel[index];

    if (level) {
        timer_channel_reset(c);
    }
    c->reset_asserted = level;
}

static void timer_bank_reset(void *opaque, int n, int level)
{
    if (level) {
        device_cold_reset(DEVICE(opaque));
    }
}

static void rk3588_timer_reset(DeviceState *dev)
{
    RK3588TimerState *s = RK3588_TIMER(dev);

    s->revision = TIMER_REVISION_ID;
    for (unsigned int i = 0; i < RK3588_TIMER_CHANNELS; i++) {
        RK3588TimerChannel *c = &s->channel[i];

        timer_channel_reset(c);
        c->clock_ns = 0;
        c->clock_tick = 0;
        c->clock_subtick = 0;
    }
}

static int timer_channel_post_load(void *opaque, int version_id)
{
    timer_update_irq(opaque);
    return 0;
}

static const VMStateDescription vmstate_rk3588_timer_clock = {
    .name = "rk3588-timer-channel/clock",
    .version_id = 2,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_CLOCK(clock, RK3588TimerChannel),
        VMSTATE_UINT64(clock_tick, RK3588TimerChannel),
        VMSTATE_INT64(clock_ns, RK3588TimerChannel),
        VMSTATE_BOOL(reset_asserted, RK3588TimerChannel),
        VMSTATE_UINT32_V(clock_subtick, RK3588TimerChannel, 2),
        VMSTATE_END_OF_LIST()
    },
};

static const VMStateDescription vmstate_rk3588_timer_channel = {
    .name = "rk3588-timer-channel",
    .version_id = 1,
    .minimum_version_id = 1,
    .post_load = timer_channel_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_TIMER(event, RK3588TimerChannel),
        VMSTATE_UINT64(load, RK3588TimerChannel),
        VMSTATE_UINT64(count, RK3588TimerChannel),
        VMSTATE_UINT64(start_tick, RK3588TimerChannel),
        VMSTATE_UINT32(control, RK3588TimerChannel),
        VMSTATE_BOOL(pending, RK3588TimerChannel),
        VMSTATE_END_OF_LIST()
    },
    .subsections = (const VMStateDescription * const []) {
        &vmstate_rk3588_timer_clock,
        NULL
    },
};

static const VMStateDescription vmstate_rk3588_timer = {
    .name = TYPE_RK3588_TIMER,
    .version_id = 2,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(revision, RK3588TimerState),
        VMSTATE_STRUCT_ARRAY(channel, RK3588TimerState, RK3588_TIMER_CHANNELS,
                             1, vmstate_rk3588_timer_channel,
                             RK3588TimerChannel),
        VMSTATE_CLOCK_V(pclk, RK3588TimerState, 2),
        VMSTATE_END_OF_LIST()
    },
};

static void rk3588_timer_init(Object *obj)
{
    RK3588TimerState *s = RK3588_TIMER(obj);
    SysBusDevice *sbd = SYS_BUS_DEVICE(obj);

    memory_region_init_io(&s->iomem, obj, &rk3588_timer_ops, s,
                          TYPE_RK3588_TIMER, 32 * KiB);
    sysbus_init_mmio(sbd, &s->iomem);
    s->pclk = qdev_init_clock_in(DEVICE(obj), "pclk", NULL, NULL, 0);
    qdev_init_gpio_in_named(DEVICE(obj), timer_bank_reset, "cru-reset", 1);
    qdev_init_gpio_in_named(DEVICE(obj), timer_reset_input, "timer-reset",
                            RK3588_TIMER_CHANNELS);

    for (unsigned int i = 0; i < RK3588_TIMER_CHANNELS; i++) {
        RK3588TimerChannel *c = &s->channel[i];
        g_autofree char *name = g_strdup_printf("timer%u", i);

        c->clock = qdev_init_clock_in(DEVICE(obj), name, timer_clock_update,
                                      c, ClockPreUpdate | ClockUpdate);
        timer_init_ns(&c->event, QEMU_CLOCK_VIRTUAL, timer_expire, c);
        sysbus_init_irq(sbd, &c->irq);
    }
}

static void rk3588_timer_finalize(Object *obj)
{
    RK3588TimerState *s = RK3588_TIMER(obj);

    for (unsigned int i = 0; i < RK3588_TIMER_CHANNELS; i++) {
        timer_del(&s->channel[i].event);
    }
}

static void rk3588_timer_class_init(ObjectClass *oc, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(oc);

    dc->vmsd = &vmstate_rk3588_timer;
    dc->user_creatable = false;
    device_class_set_legacy_reset(dc, rk3588_timer_reset);
}
