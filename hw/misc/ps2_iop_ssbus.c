/*
 * Sony PlayStation 2 I/O processor SSBUS and ICFG configuration
 *
 * Copyright (c) 2026 Process Mission
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "hw/misc/ps2_iop_ssbus.h"
#include "hw/core/irq.h"
#include "hw/core/resettable.h"
#include "migration/vmstate.h"
#include "qemu/bitops.h"
#include "qemu/log.h"
#include "qemu/module.h"
#include "trace.h"

static const char *const ps2_iop_ssbus_names[] = { "ssbus", "ssbus2" };

static uint64_t ps2_iop_ssbus_bank_read(PS2IOPSSBusState *s, int bank,
                                        hwaddr addr, unsigned int size)
{
    uint32_t value = s->regs[bank][addr / 4];

    trace_ps2_iop_ssbus_read(ps2_iop_ssbus_names[bank], addr & ~3, value);
    return extract32(value, (addr & 3) * 8, size * 8);
}

static void ps2_iop_ssbus_bank_write(PS2IOPSSBusState *s, int bank,
                                     hwaddr addr, uint64_t value,
                                     unsigned int size)
{
    uint32_t *reg = &s->regs[bank][addr / 4];

    *reg = deposit32(*reg, (addr & 3) * 8, size * 8, value);
    trace_ps2_iop_ssbus_write(ps2_iop_ssbus_names[bank], addr & ~3, *reg);
}

static uint64_t ps2_iop_ssbus_read1(void *opaque, hwaddr addr,
                                    unsigned int size)
{
    return ps2_iop_ssbus_bank_read(opaque, 0, addr, size);
}

static void ps2_iop_ssbus_write1(void *opaque, hwaddr addr, uint64_t value,
                                 unsigned int size)
{
    ps2_iop_ssbus_bank_write(opaque, 0, addr, value, size);
}

static uint64_t ps2_iop_ssbus_read2(void *opaque, hwaddr addr,
                                    unsigned int size)
{
    return ps2_iop_ssbus_bank_read(opaque, 1, addr, size);
}

static void ps2_iop_ssbus_write2(void *opaque, hwaddr addr, uint64_t value,
                                 unsigned int size)
{
    ps2_iop_ssbus_bank_write(opaque, 1, addr, value, size);
}

static uint64_t ps2_iop_icfg_read(void *opaque, hwaddr addr,
                                  unsigned int size)
{
    PS2IOPSSBusState *s = opaque;

    trace_ps2_iop_ssbus_read("icfg", 0, s->icfg);
    return extract32(s->icfg, addr * 8, size * 8);
}

static void ps2_iop_icfg_write(void *opaque, hwaddr addr, uint64_t value,
                               unsigned int size)
{
    PS2IOPSSBusState *s = opaque;

    s->icfg = deposit32(s->icfg, addr * 8, size * 8, value);
    trace_ps2_iop_ssbus_write("icfg", 0, s->icfg);
    /*
     * Matches PCSX2: only halfword/word writes to offset 0 with bit 1 set
     * raise the EE SBUS interrupt.  Other ICFG bits are stored only.
     */
    if (addr == 0 && (value & PS2_IOP_ICFG_SBUS_IRQ)) {
        if (size >= 2) {
            trace_ps2_iop_ssbus_sbus_irq(s->icfg);
            qemu_irq_pulse(s->sbus_irq);
        } else {
            qemu_log_mask(LOG_GUEST_ERROR, "%s: byte write to ICFG does not "
                          "trigger SBUS IRQ\n", __func__);
        }
    }
}

static const MemoryRegionOps ps2_iop_ssbus_ops[2] = {
    {
        .read = ps2_iop_ssbus_read1,
        .write = ps2_iop_ssbus_write1,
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
        .read = ps2_iop_ssbus_read2,
        .write = ps2_iop_ssbus_write2,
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

static const MemoryRegionOps ps2_iop_icfg_ops = {
    .read = ps2_iop_icfg_read,
    .write = ps2_iop_icfg_write,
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

static void ps2_iop_ssbus_reset_hold(Object *obj, ResetType type)
{
    PS2IOPSSBusState *s = PS2_IOP_SSBUS(obj);

    memset(s->regs, 0, sizeof(s->regs));
    s->icfg = 0;
}

static void ps2_iop_ssbus_init(Object *obj)
{
    PS2IOPSSBusState *s = PS2_IOP_SSBUS(obj);
    SysBusDevice *sbd = SYS_BUS_DEVICE(obj);

    /* MMIO 0: SSBUS bank 1.  MMIO 1: SSBUS bank 2.  MMIO 2: ICFG. */
    for (int i = 0; i < 2; i++) {
        memory_region_init_io(&s->iomem[i], obj, &ps2_iop_ssbus_ops[i], s,
                              i ? TYPE_PS2_IOP_SSBUS "2" : TYPE_PS2_IOP_SSBUS,
                              PS2_IOP_SSBUS_SIZE);
        sysbus_init_mmio(sbd, &s->iomem[i]);
    }
    memory_region_init_io(&s->icfg_iomem, obj, &ps2_iop_icfg_ops, s,
                          "ps2-iop-icfg", PS2_IOP_ICFG_SIZE);
    sysbus_init_mmio(sbd, &s->icfg_iomem);
    qdev_init_gpio_out_named(DEVICE(obj), &s->sbus_irq, "sbus", 1);
}

static const VMStateDescription vmstate_ps2_iop_ssbus = {
    .name = TYPE_PS2_IOP_SSBUS,
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_2DARRAY(regs, PS2IOPSSBusState, 2, PS2_IOP_SSBUS_REGS),
        VMSTATE_UINT32(icfg, PS2IOPSSBusState),
        VMSTATE_END_OF_LIST()
    },
};

static void ps2_iop_ssbus_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    ResettableClass *rc = RESETTABLE_CLASS(klass);

    dc->desc = "Sony PlayStation 2 IOP SSBUS and ICFG registers";
    rc->phases.hold = ps2_iop_ssbus_reset_hold;
    dc->vmsd = &vmstate_ps2_iop_ssbus;
}

static const TypeInfo ps2_iop_ssbus_types[] = {
    {
        .name = TYPE_PS2_IOP_SSBUS,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(PS2IOPSSBusState),
        .instance_init = ps2_iop_ssbus_init,
        .class_init = ps2_iop_ssbus_class_init,
    },
};

DEFINE_TYPES(ps2_iop_ssbus_types);
