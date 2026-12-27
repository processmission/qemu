/*
 * RK3588 non-secure watchdog (RK3588 TRM, part 1, chapter 17)
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "qemu/bitops.h"
#include "qemu/timer.h"
#include "qemu/units.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-clock.h"
#include "hw/core/sysbus.h"
#include "hw/watchdog/rk3588_wdt.h"
#include "migration/vmstate.h"

#define WDT_CR              0x00
#define WDT_EN              BIT(0)
#define WDT_RMOD            BIT(1)
#define WDT_TORR            0x04
#define WDT_CCVR            0x08
#define WDT_CRR             0x0c
#define WDT_RESTART         0x76
#define WDT_STAT            0x10
#define WDT_EOI             0x14
#define WDT_COMP_PARAMS_1   0xf4
#define WDT_USE_FIX_TOP     BIT(6)

OBJECT_DECLARE_SIMPLE_TYPE(RK3588WdtState, RK3588_WDT)

struct RK3588WdtState {
    SysBusDevice parent_obj;
    MemoryRegion iomem;
    Clock *pclk;
    Clock *tclk;
    qemu_irq irq;
    qemu_irq reset_out;
    QEMUTimer timer;
    int64_t last_ns;
    uint64_t remaining; /* Billionths of a tick, including partial cycles. */
    uint32_t cr;
    uint32_t torr;
    bool pending;
};

OBJECT_DEFINE_SIMPLE_TYPE(RK3588WdtState, rk3588_wdt, RK3588_WDT,
                          SYS_BUS_DEVICE)

static uint64_t wdt_period(RK3588WdtState *s)
{
    return NANOSECONDS_PER_SECOND << (16 + s->torr);
}

static void wdt_set_irq(RK3588WdtState *s, bool pending)
{
    s->pending = pending;
    qemu_set_irq(s->irq, pending);
}

static void wdt_schedule(RK3588WdtState *s)
{
    uint64_t hz = clock_get_hz(s->tclk);

    if (hz && (s->cr & WDT_EN)) {
        timer_mod(&s->timer, s->last_ns + DIV_ROUND_UP(s->remaining, hz));
    } else {
        timer_del(&s->timer);
    }
}

/* MMIO can reach an expired counter before the timer callback runs. */
static void wdt_sync(void *opaque)
{
    RK3588WdtState *s = opaque;
    int64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    uint64_t elapsed = now - s->last_ns;
    uint64_t period;
    bool first;

    s->last_ns = now;
    if (!(s->cr & WDT_EN)) {
        return;
    }
    elapsed *= clock_get_hz(s->tclk);
    if (elapsed < s->remaining) {
        s->remaining -= elapsed;
        return;
    }

    /* Carry late and fractional ticks into the next timeout interval. */
    elapsed -= s->remaining;
    period = wdt_period(s);
    s->remaining = period - elapsed % period;
    first = (s->cr & WDT_RMOD) && !s->pending;
    if (first) {
        wdt_set_irq(s, true);
    }
    if (!first || elapsed >= period) {
        qemu_irq_pulse(s->reset_out);
    }
    wdt_schedule(s);
}

static void wdt_clock_update(void *opaque, ClockEvent event)
{
    if (event == ClockPreUpdate) {
        wdt_sync(opaque);
    } else {
        wdt_schedule(opaque);
    }
}

static uint64_t wdt_read(void *opaque, hwaddr offset, unsigned size)
{
    RK3588WdtState *s = opaque;
    bool pending;

    if (!clock_is_enabled(s->pclk)) {
        return 0;
    }
    wdt_sync(s);
    switch (offset) {
    case WDT_CR:
        return s->cr;
    case WDT_TORR:
        return s->torr;
    case WDT_CCVR:
        return (s->remaining - 1) / NANOSECONDS_PER_SECOND;
    case WDT_STAT:
        return s->pending;
    case WDT_EOI:
        pending = s->pending;
        wdt_set_irq(s, false);
        return pending;
    case WDT_COMP_PARAMS_1:
        /* Linux dw_wdt looks for fixed timeout ranges here. */
        return WDT_USE_FIX_TOP;
    default:
        return 0;
    }
}

static void wdt_restart(RK3588WdtState *s)
{
    wdt_set_irq(s, false);
    s->remaining = wdt_period(s);
    wdt_schedule(s);
}

static void wdt_write(void *opaque, hwaddr offset, uint64_t value,
                      unsigned size)
{
    RK3588WdtState *s = opaque;

    if (!clock_is_enabled(s->pclk)) {
        return;
    }
    wdt_sync(s);
    switch (offset) {
    case WDT_CR: {
        bool start = !(s->cr & WDT_EN) && (value & WDT_EN);

        /* Only reset can clear EN. Changing RMOD or RPL does not kick. */
        s->cr = (value & 0x1f) | (s->cr & WDT_EN);
        if (start) {
            wdt_restart(s);
        }
        break;
    }
    case WDT_TORR:
        s->torr = value & 0xf;
        break;
    case WDT_CRR:
        if ((value & 0xff) == WDT_RESTART) {
            wdt_restart(s);
        }
        break;
    }
}

static const MemoryRegionOps wdt_ops = {
    .read = wdt_read,
    .write = wdt_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 4, .max_access_size = 4 },
};

static void rk3588_wdt_reset(DeviceState *dev)
{
    RK3588WdtState *s = RK3588_WDT(dev);

    s->cr = 0x08;
    s->torr = 0;
    wdt_restart(s);
}

static void wdt_cru_reset(void *opaque, int n, int level)
{
    if (level) {
        device_cold_reset(DEVICE(opaque));
    }
}

static int wdt_post_load(void *opaque, int version_id)
{
    RK3588WdtState *s = opaque;

    if (s->torr > 15 || !s->remaining) {
        return -EINVAL;
    }
    qemu_set_irq(s->irq, s->pending);
    return 0;
}

static const VMStateDescription vmstate_rk3588_wdt = {
    .name = TYPE_RK3588_WDT,
    .version_id = 1,
    .minimum_version_id = 1,
    .post_load = wdt_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_CLOCK(pclk, RK3588WdtState),
        VMSTATE_CLOCK(tclk, RK3588WdtState),
        VMSTATE_TIMER(timer, RK3588WdtState),
        VMSTATE_INT64(last_ns, RK3588WdtState),
        VMSTATE_UINT64(remaining, RK3588WdtState),
        VMSTATE_UINT32(cr, RK3588WdtState),
        VMSTATE_UINT32(torr, RK3588WdtState),
        VMSTATE_BOOL(pending, RK3588WdtState),
        VMSTATE_END_OF_LIST()
    },
};

static void rk3588_wdt_init(Object *obj)
{
    RK3588WdtState *s = RK3588_WDT(obj);
    DeviceState *dev = DEVICE(obj);

    memory_region_init_io(&s->iomem, obj, &wdt_ops, s,
                          TYPE_RK3588_WDT, 64 * KiB);
    sysbus_init_mmio(SYS_BUS_DEVICE(obj), &s->iomem);
    sysbus_init_irq(SYS_BUS_DEVICE(obj), &s->irq);
    qdev_init_gpio_out_named(dev, &s->reset_out, "reset-out", 1);
    qdev_init_gpio_in_named(dev, wdt_cru_reset, "cru-reset", 1);
    s->pclk = qdev_init_clock_in(dev, "pclk", NULL, NULL, 0);
    s->tclk = qdev_init_clock_in(dev, "tclk", wdt_clock_update, s,
                                 ClockPreUpdate | ClockUpdate);
    timer_init_ns(&s->timer, QEMU_CLOCK_VIRTUAL, wdt_sync, s);
}

static void rk3588_wdt_finalize(Object *obj)
{
    timer_del(&RK3588_WDT(obj)->timer);
}

static void rk3588_wdt_class_init(ObjectClass *oc, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(oc);

    dc->vmsd = &vmstate_rk3588_wdt;
    dc->user_creatable = false;
    device_class_set_legacy_reset(dc, rk3588_wdt_reset);
    set_bit(DEVICE_CATEGORY_WATCHDOG, dc->categories);
}
