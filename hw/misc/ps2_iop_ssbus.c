/*
 * Sony PlayStation 2 I/O processor SSBUS and ICFG configuration
 *
 * Copyright (c) 2026 Process Mission
 * Copyright (c) 2026 Mig Yang <temashking@foxmail.com>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "hw/misc/ps2_iop_ssbus.h"
#include "hw/core/irq.h"
#include "hw/core/register.h"
#include "hw/core/resettable.h"
#include "migration/vmstate.h"
#include "qemu/bitops.h"
#include "qemu/log.h"
#include "qemu/module.h"
#include "trace.h"

REG32(REG0, 0x00)
REG32(REG1, 0x04)
REG32(REG2, 0x08)
REG32(REG3, 0x0c)
REG32(REG4, 0x10)
REG32(REG5, 0x14)
REG32(REG6, 0x18)
REG32(REG7, 0x1c)
REG32(REG8, 0x20)

REG32(ICFG, 0x00)
    FIELD(ICFG, SBUS_IRQ, 1, 1)

static const RegisterAccessInfo ps2_iop_ssbus_regs_info[] = {
    { .name = "REG0", .addr = A_REG0 },
    { .name = "REG1", .addr = A_REG1 },
    { .name = "REG2", .addr = A_REG2 },
    { .name = "REG3", .addr = A_REG3 },
    { .name = "REG4", .addr = A_REG4 },
    { .name = "REG5", .addr = A_REG5 },
    { .name = "REG6", .addr = A_REG6 },
    { .name = "REG7", .addr = A_REG7 },
    { .name = "REG8", .addr = A_REG8 },
};

static const RegisterAccessInfo ps2_iop_icfg_regs_info[] = {
    { .name = "ICFG", .addr = A_ICFG },
};

static uint64_t ps2_iop_ssbus_bank_read(void *opaque, const char *name,
                                        hwaddr addr, unsigned int size)
{
    RegisterInfoArray *reg_array = opaque;
    unsigned int idx = addr / 4;
    uint32_t value;

    value = register_read(reg_array->r[idx], UINT32_MAX,
                          reg_array->prefix, reg_array->debug);
    trace_ps2_iop_ssbus_read(name, addr & ~3, value);
    return extract32(value, (addr & 3) * 8, size * 8);
}

static void ps2_iop_ssbus_bank_write(void *opaque, const char *name,
                                     hwaddr addr, uint64_t value,
                                     unsigned int size)
{
    RegisterInfoArray *reg_array = opaque;
    unsigned int idx = addr / 4;
    unsigned int shift = (addr & 3) * 8;
    uint32_t we = MAKE_64BIT_MASK(shift, size * 8);

    register_write(reg_array->r[idx], value << shift, we,
                   reg_array->prefix, reg_array->debug);
    trace_ps2_iop_ssbus_write(name, addr & ~3,
                              *(uint32_t *)reg_array->r[idx]->data);
}

static uint64_t ps2_iop_ssbus_read1(void *opaque, hwaddr addr,
                                    unsigned int size)
{
    return ps2_iop_ssbus_bank_read(opaque, "ssbus", addr, size);
}

static void ps2_iop_ssbus_write1(void *opaque, hwaddr addr, uint64_t value,
                                 unsigned int size)
{
    ps2_iop_ssbus_bank_write(opaque, "ssbus", addr, value, size);
}

static uint64_t ps2_iop_ssbus_read2(void *opaque, hwaddr addr,
                                    unsigned int size)
{
    return ps2_iop_ssbus_bank_read(opaque, "ssbus2", addr, size);
}

static void ps2_iop_ssbus_write2(void *opaque, hwaddr addr, uint64_t value,
                                 unsigned int size)
{
    ps2_iop_ssbus_bank_write(opaque, "ssbus2", addr, value, size);
}

static uint64_t ps2_iop_icfg_read(void *opaque, hwaddr addr,
                                  unsigned int size)
{
    RegisterInfoArray *reg_array = opaque;
    PS2IOPSSBusState *s = PS2_IOP_SSBUS(reg_array->r[0]->opaque);
    uint32_t value;

    value = register_read(&s->icfg_info[0], UINT32_MAX,
                          reg_array->prefix, reg_array->debug);
    trace_ps2_iop_ssbus_read("icfg", 0, value);
    return extract32(value, addr * 8, size * 8);
}

static void ps2_iop_icfg_write(void *opaque, hwaddr addr, uint64_t value,
                               unsigned int size)
{
    RegisterInfoArray *reg_array = opaque;
    PS2IOPSSBusState *s = PS2_IOP_SSBUS(reg_array->r[0]->opaque);
    unsigned int shift = addr * 8;
    uint32_t we = MAKE_64BIT_MASK(shift, size * 8);

    register_write(&s->icfg_info[0], value << shift, we,
                   reg_array->prefix, reg_array->debug);
    trace_ps2_iop_ssbus_write("icfg", 0, s->icfg);
    /*
     * Matches PCSX2: only halfword/word writes to offset 0 with bit 1 set
     * raise the EE SBUS interrupt.  Other ICFG bits are stored only.
     */
    if (addr == 0 && (value & R_ICFG_SBUS_IRQ_MASK)) {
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

    for (int bank = 0; bank < 2; bank++) {
        for (int i = 0; i < PS2_IOP_SSBUS_REGS; i++) {
            register_reset(&s->regs_info[bank][i]);
        }
    }
    register_reset(&s->icfg_info[0]);
}

static void ps2_iop_ssbus_init(Object *obj)
{
    PS2IOPSSBusState *s = PS2_IOP_SSBUS(obj);
    SysBusDevice *sbd = SYS_BUS_DEVICE(obj);
    RegisterInfoArray *reg_array;

    /* MMIO 0: SSBUS bank 1.  MMIO 1: SSBUS bank 2.  MMIO 2: ICFG. */
    reg_array = register_init_block32(DEVICE(obj), ps2_iop_ssbus_regs_info,
                                      ARRAY_SIZE(ps2_iop_ssbus_regs_info),
                                      s->regs_info[0], s->regs[0],
                                      &ps2_iop_ssbus_ops[0], false,
                                      PS2_IOP_SSBUS_SIZE);
    sysbus_init_mmio(sbd, &reg_array->mem);

    reg_array = register_init_block32(DEVICE(obj), ps2_iop_ssbus_regs_info,
                                      ARRAY_SIZE(ps2_iop_ssbus_regs_info),
                                      s->regs_info[1], s->regs[1],
                                      &ps2_iop_ssbus_ops[1], false, 0);
    memory_region_init_io(&s->bank2_iomem, obj, &ps2_iop_ssbus_ops[1],
                          reg_array, TYPE_PS2_IOP_SSBUS "2",
                          PS2_IOP_SSBUS_SIZE);
    sysbus_init_mmio(sbd, &s->bank2_iomem);

    reg_array = register_init_block32(DEVICE(obj), ps2_iop_icfg_regs_info,
                                      ARRAY_SIZE(ps2_iop_icfg_regs_info),
                                      s->icfg_info, &s->icfg,
                                      &ps2_iop_icfg_ops, false, 0);
    memory_region_init_io(&s->icfg_iomem, obj, &ps2_iop_icfg_ops, reg_array,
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
