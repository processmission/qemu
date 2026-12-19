/*
 * Sony PlayStation 2 I/O processor interrupt controller
 *
 * Copyright (c) 2026 Process Mission
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "hw/intc/ps2_iop_intc.h"
#include "hw/core/irq.h"
#include "hw/core/resettable.h"
#include "migration/vmstate.h"
#include "qemu/bitops.h"
#include "qemu/log.h"
#include "qemu/module.h"
#include "trace.h"

#define PS2_IOP_INTC_LINES  MAKE_64BIT_MASK(0, PS2_IOP_INTC_NUM_IRQS)

static void ps2_iop_intc_update(PS2IOPINTCState *s)
{
    int level = (s->ctrl & PS2_IOP_INTC_CTRL_ENABLE) && (s->stat & s->mask);

    trace_ps2_iop_intc_update(s->stat, s->mask, s->ctrl, level);
    qemu_set_irq(s->irq, level);
}

/*
 * I_STAT latches the rising edge of each line.  Note that level-driven
 * sources (such as OHCI) must drop and re-assert their line to re-latch
 * after software clears I_STAT.
 */
static void ps2_iop_intc_set_irq(void *opaque, int n, int level)
{
    PS2IOPINTCState *s = opaque;
    uint32_t bit;

    assert(n >= 0 && n < PS2_IOP_INTC_NUM_IRQS);
    bit = 1u << n;
    if (level && !(s->level & bit)) {
        s->stat |= bit;
    }
    if (level) {
        s->level |= bit;
    } else {
        s->level &= ~bit;
    }
    ps2_iop_intc_update(s);
}

static MemTxResult ps2_iop_intc_read(void *opaque, hwaddr addr, uint64_t *data,
                                     unsigned int size, MemTxAttrs attrs)
{
    PS2IOPINTCState *s = opaque;
    unsigned int shift = (addr & 3) * 8;
    uint32_t value;

    switch (addr & ~3) {
    case PS2_IOP_INTC_STAT:
        value = s->stat;
        break;
    case PS2_IOP_INTC_MASK:
        value = s->mask;
        break;
    case PS2_IOP_INTC_CTRL:
        /*
         * Any read within the I_CTRL word (including narrow reads of its
         * upper bytes, matching PCSX2) disables interrupts.  Skip the side
         * effect for debugger/monitor reads.
         */
        value = s->ctrl;
        if (!attrs.debug) {
            s->ctrl = 0;
            ps2_iop_intc_update(s);
        }
        break;
    default:
        qemu_log_mask(LOG_GUEST_ERROR, "%s: bad offset 0x%" HWADDR_PRIx "\n",
                      __func__, addr);
        *data = 0;
        return MEMTX_OK;
    }
    value = extract32(value, shift, size * 8);
    trace_ps2_iop_intc_read(addr, size, value);
    *data = value;
    return MEMTX_OK;
}

static void ps2_iop_intc_write(void *opaque, hwaddr addr, uint64_t value,
                               unsigned int size)
{
    PS2IOPINTCState *s = opaque;
    unsigned int shift = (addr & 3) * 8;
    uint32_t lanes = MAKE_64BIT_MASK(shift, size * 8);
    uint32_t v = value << shift;

    trace_ps2_iop_intc_write(addr, size, value);
    switch (addr & ~3) {
    case PS2_IOP_INTC_STAT:
        /* Writing 0 acknowledges a line. */
        s->stat &= v | ~lanes;
        break;
    case PS2_IOP_INTC_MASK:
        s->mask = ((s->mask & ~lanes) | v) & PS2_IOP_INTC_LINES;
        break;
    case PS2_IOP_INTC_CTRL:
        s->ctrl = ((s->ctrl & ~lanes) | v) & PS2_IOP_INTC_CTRL_ENABLE;
        break;
    default:
        qemu_log_mask(LOG_GUEST_ERROR, "%s: bad offset 0x%" HWADDR_PRIx "\n",
                      __func__, addr);
        return;
    }
    ps2_iop_intc_update(s);
}

static const MemoryRegionOps ps2_iop_intc_ops = {
    .read_with_attrs = ps2_iop_intc_read,
    .write = ps2_iop_intc_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .impl = {
        .min_access_size = 1,
        .max_access_size = 4,
    },
    .valid = {
        .min_access_size = 1,
        .max_access_size = 4,
    },
};

static void ps2_iop_intc_reset_hold(Object *obj, ResetType type)
{
    PS2IOPINTCState *s = PS2_IOP_INTC(obj);

    s->stat = 0;
    s->mask = 0;
    s->ctrl = 0;
    s->level = 0;
    ps2_iop_intc_update(s);
}

static int ps2_iop_intc_post_load(void *opaque, int version_id)
{
    PS2IOPINTCState *s = opaque;

    if (((s->stat | s->mask | s->level) & ~PS2_IOP_INTC_LINES) ||
        (s->ctrl & ~PS2_IOP_INTC_CTRL_ENABLE)) {
        return -EINVAL;
    }
    return 0;
}

static void ps2_iop_intc_init(Object *obj)
{
    PS2IOPINTCState *s = PS2_IOP_INTC(obj);

    memory_region_init_io(&s->iomem, obj, &ps2_iop_intc_ops, s,
                          TYPE_PS2_IOP_INTC, PS2_IOP_INTC_SIZE);
    sysbus_init_mmio(SYS_BUS_DEVICE(obj), &s->iomem);
    sysbus_init_irq(SYS_BUS_DEVICE(obj), &s->irq);
    qdev_init_gpio_in(DEVICE(obj), ps2_iop_intc_set_irq,
                      PS2_IOP_INTC_NUM_IRQS);
}

static const VMStateDescription vmstate_ps2_iop_intc = {
    .name = TYPE_PS2_IOP_INTC,
    .version_id = 1,
    .minimum_version_id = 1,
    .post_load = ps2_iop_intc_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(stat, PS2IOPINTCState),
        VMSTATE_UINT32(mask, PS2IOPINTCState),
        VMSTATE_UINT32(ctrl, PS2IOPINTCState),
        VMSTATE_UINT32(level, PS2IOPINTCState),
        VMSTATE_END_OF_LIST()
    },
};

static void ps2_iop_intc_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    ResettableClass *rc = RESETTABLE_CLASS(klass);

    dc->desc = "Sony PlayStation 2 IOP interrupt controller";
    rc->phases.hold = ps2_iop_intc_reset_hold;
    dc->vmsd = &vmstate_ps2_iop_intc;
}

static const TypeInfo ps2_iop_intc_types[] = {
    {
        .name = TYPE_PS2_IOP_INTC,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(PS2IOPINTCState),
        .instance_init = ps2_iop_intc_init,
        .class_init = ps2_iop_intc_class_init,
    },
};

DEFINE_TYPES(ps2_iop_intc_types);
