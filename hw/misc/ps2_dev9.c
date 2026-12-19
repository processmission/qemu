/*
 * Sony PlayStation 2 DEV9 expansion bay and SPEED interface
 *
 * The DEV9 bridge of the IOP (MMIO 0, 0x1f801460) powers and resets the
 * device in the expansion bay.  The device here is an expansion device
 * (not a PC card) built around the SPEED chip (MMIO 1, 0x10000000 on the
 * IOP) with an ATA PIO interface for a hard disk, as on the network
 * adaptor.  SPEED reports its capabilities in its revision registers; the
 * ATA task file registers at SPEED offset 0x40..0x4f and device control at
 * 0x5c belong to an IDE channel modelled apart.  SPEED ATA DMA (IOP DMA
 * channel 8), SMAP Ethernet, and EEPROM bit-banging are not implemented;
 * other SPEED registers only store the values written to them.
 *
 * SPEED drives a level-sensitive interrupt output to the IOP (DEV9) while
 * any cause in INTR_STAT is enabled in INTR_MASK; ATA is the only cause.
 * Because the IOP INTC latches rising edges, guest drivers must clear the
 * peripheral cause (e.g. reading ATA status) before expecting a new IRQ.
 *
 * Copyright (c) 2026 Process Mission
 * Copyright (c) 2026 Mig Yang <temashking@foxmail.com>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "hw/misc/ps2_dev9.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-properties.h"
#include "hw/core/register.h"
#include "hw/core/resettable.h"
#include "migration/vmstate.h"
#include "qemu/bitops.h"
#include "qemu/log.h"
#include "qemu/module.h"
#include "trace.h"

/* An expansion device; 0x20 would be a PC card. */
#define PS2_DEV9_REV_EXPANSION  0x30

/* The SPEED revision, ATA capability, and HDD-present flag in REV_8. */
#define PS2_SPEED_REVISION      0x11
#define PS2_SPEED_CAPS_ATA      0x02
#define PS2_SPEED_REV_8_HDD     0x02

REG16(DEV9_1462, PS2_DEV9_1462)
REG16(DEV9_POWER, PS2_DEV9_POWER)
REG16(DEV9_REV, PS2_DEV9_REV)

REG16(SPEED_REV_1, PS2_SPEED_REV_1)
REG16(SPEED_REV_3, PS2_SPEED_REV_3)
REG16(SPEED_REV_8, PS2_SPEED_REV_8)
REG16(SPEED_REG_20, PS2_SPEED_REG_20)
REG16(SPEED_INTR_STAT, PS2_SPEED_INTR_STAT)
    FIELD(SPEED_INTR_STAT, ATA0, 0, 1)
REG16(SPEED_INTR_MASK, PS2_SPEED_INTR_MASK)

#define RW_REG16(prefix, off) \
    { .name = prefix "_" #off, .addr = (off) }

static const RegisterAccessInfo ps2_dev9_regs_info[] = {
    RW_REG16("DEV9", 0x00),
    {
        .name = "DEV9_1462",
        .addr = A_DEV9_1462,
        /* Bit 0 clear: a device is in the bay. */
        .ro = UINT16_MAX,
    },
    RW_REG16("DEV9", 0x04),
    RW_REG16("DEV9", 0x06),
    RW_REG16("DEV9", 0x08),
    RW_REG16("DEV9", 0x0a),
    {
        .name = "DEV9_POWER",
        .addr = A_DEV9_POWER,
    }, {
        .name = "DEV9_REV",
        .addr = A_DEV9_REV,
        .reset = PS2_DEV9_REV_EXPANSION,
        .ro = UINT16_MAX,
    },
    RW_REG16("DEV9", 0x10),
    RW_REG16("DEV9", 0x12),
    RW_REG16("DEV9", 0x14),
    RW_REG16("DEV9", 0x16),
    RW_REG16("DEV9", 0x18),
    RW_REG16("DEV9", 0x1a),
    RW_REG16("DEV9", 0x1c),
    RW_REG16("DEV9", 0x1e),
};

static uint64_t ps2_dev9_read(void *opaque, hwaddr addr, unsigned int size)
{
    uint64_t value = register_read_memory(opaque, addr, size);

    trace_ps2_dev9_read(addr, value);
    return value;
}

static void ps2_dev9_write(void *opaque, hwaddr addr, uint64_t value,
                           unsigned int size)
{
    trace_ps2_dev9_write(addr, value);
    register_write_memory(opaque, addr, value, size);
}

static const MemoryRegionOps ps2_dev9_ops = {
    .read = ps2_dev9_read,
    .write = ps2_dev9_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .impl = {
        .min_access_size = 2,
        .max_access_size = 2,
    },
    .valid = {
        .min_access_size = 1,
        .max_access_size = 4,
    },
};

static void ps2_speed_update(PS2DEV9State *s)
{
    bool level = (s->speed[R_SPEED_INTR_STAT] &
                  s->speed[R_SPEED_INTR_MASK]) != 0;

    qemu_set_irq(s->irq, level);
}

static void ps2_speed_ata_irq(void *opaque, int n, int level)
{
    PS2DEV9State *s = opaque;

    s->speed[R_SPEED_INTR_STAT] = FIELD_DP16(s->speed[R_SPEED_INTR_STAT],
                                             SPEED_INTR_STAT, ATA0, !!level);
    ps2_speed_update(s);
}

static uint64_t ps2_speed_rev8_post_read(RegisterInfo *reg, uint64_t val)
{
    PS2DEV9State *s = PS2_DEV9(reg->opaque);

    return s->has_hdd ? PS2_SPEED_REV_8_HDD : 0;
}

static uint64_t ps2_speed_intr_stat_pre_write(RegisterInfo *reg, uint64_t val)
{
    /* The causes follow their lines. */
    qemu_log_mask(LOG_GUEST_ERROR, "%s: INTR_STAT is read-only\n", __func__);
    return val;
}

static void ps2_speed_intr_mask_post_write(RegisterInfo *reg, uint64_t val)
{
    PS2DEV9State *s = PS2_DEV9(reg->opaque);

    if (!device_is_in_reset(DEVICE(s))) {
        ps2_speed_update(s);
    }
}

static const RegisterAccessInfo ps2_speed_regs_info[] = {
    {
        .name = "SPEED_REV_1",
        .addr = A_SPEED_REV_1,
        .reset = PS2_SPEED_REVISION,
        .ro = UINT16_MAX,
    }, {
        .name = "SPEED_REV_3",
        .addr = A_SPEED_REV_3,
        .reset = PS2_SPEED_CAPS_ATA,
        .ro = UINT16_MAX,
    }, {
        .name = "SPEED_REV_8",
        .addr = A_SPEED_REV_8,
        .ro = UINT16_MAX,
        .post_read = ps2_speed_rev8_post_read,
    }, {
        .name = "SPEED_REG_20",
        .addr = A_SPEED_REG_20,
        /* Official adaptor reports 1 (non-1 triggers ps2atad GameStar mode). */
        .reset = 1,
        .ro = UINT16_MAX,
    }, {
        .name = "SPEED_INTR_STAT",
        .addr = A_SPEED_INTR_STAT,
        .ro = UINT16_MAX,
        .pre_write = ps2_speed_intr_stat_pre_write,
    }, {
        .name = "SPEED_INTR_MASK",
        .addr = A_SPEED_INTR_MASK,
        .post_write = ps2_speed_intr_mask_post_write,
    },
};

/* Byte accesses reach either half of a 16-bit register. */
static uint64_t ps2_speed_read(void *opaque, hwaddr addr, unsigned int size)
{
    RegisterInfoArray *reg_array = opaque;
    PS2DEV9State *s = PS2_DEV9(reg_array->r[0]->opaque);
    RegisterInfo *reg;
    uint16_t value;

    if (addr >= PS2_SPEED_REGS_SIZE) {
        qemu_log_mask(LOG_UNIMP, "%s: unimplemented offset 0x%" HWADDR_PRIx
                      "\n", __func__, addr);
        return 0;
    }

    reg = &s->speed_info[addr / 2];
    if (reg->access) {
        value = register_read(reg, UINT16_MAX,
                              reg_array->prefix, reg_array->debug);
    } else {
        value = s->speed[addr / 2];
    }
    value = extract32(value, (addr & 1) * 8, size * 8);
    trace_ps2_speed_read(addr, value);
    return value;
}

static void ps2_speed_write(void *opaque, hwaddr addr, uint64_t value,
                            unsigned int size)
{
    RegisterInfoArray *reg_array = opaque;
    PS2DEV9State *s = PS2_DEV9(reg_array->r[0]->opaque);
    RegisterInfo *reg;
    unsigned int shift = (addr & 1) * 8;
    uint16_t we = MAKE_64BIT_MASK(shift, size * 8);

    if (addr >= PS2_SPEED_REGS_SIZE) {
        qemu_log_mask(LOG_UNIMP, "%s: unimplemented offset 0x%" HWADDR_PRIx
                      "\n", __func__, addr);
        return;
    }
    trace_ps2_speed_write(addr, value);
    reg = &s->speed_info[addr / 2];
    if (reg->access) {
        register_write(reg, value << shift, we,
                       reg_array->prefix, reg_array->debug);
    } else {
        s->speed[addr / 2] = deposit32(s->speed[addr / 2], shift,
                                       size * 8, value);
    }
}

static const MemoryRegionOps ps2_speed_ops = {
    .read = ps2_speed_read,
    .write = ps2_speed_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .impl = {
        .min_access_size = 1,
        .max_access_size = 2,
    },
    .valid = {
        .min_access_size = 1,
        .max_access_size = 4,
    },
};

static void ps2_dev9_reset_hold(Object *obj, ResetType type)
{
    PS2DEV9State *s = PS2_DEV9(obj);

    memset(s->speed, 0, sizeof(s->speed));
    for (int i = 0; i < PS2_DEV9_R_MAX; i++) {
        register_reset(&s->dev9_info[i]);
    }
    for (int i = 0; i < PS2_SPEED_R_MAX; i++) {
        register_reset(&s->speed_info[i]);
    }
}

static void ps2_dev9_reset_exit(Object *obj, ResetType type)
{
    ps2_speed_update(PS2_DEV9(obj));
}

static void ps2_dev9_init(Object *obj)
{
    PS2DEV9State *s = PS2_DEV9(obj);
    RegisterInfoArray *reg_array;

    reg_array = register_init_block16(DEVICE(obj), ps2_dev9_regs_info,
                                      ARRAY_SIZE(ps2_dev9_regs_info),
                                      s->dev9_info, s->dev9, &ps2_dev9_ops,
                                      false, PS2_DEV9_SIZE);
    sysbus_init_mmio(SYS_BUS_DEVICE(obj), &reg_array->mem);

    reg_array = register_init_block16(DEVICE(obj), ps2_speed_regs_info,
                                      ARRAY_SIZE(ps2_speed_regs_info),
                                      s->speed_info, s->speed, &ps2_speed_ops,
                                      false, 0);
    memory_region_init_io(&s->speed_iomem, obj, &ps2_speed_ops, reg_array,
                          "ps2-speed", PS2_SPEED_SIZE);
    sysbus_init_mmio(SYS_BUS_DEVICE(obj), &s->speed_iomem);

    sysbus_init_irq(SYS_BUS_DEVICE(obj), &s->irq);
    qdev_init_gpio_in_named(DEVICE(obj), ps2_speed_ata_irq, "ata", 1);
}

static const Property ps2_dev9_properties[] = {
    DEFINE_PROP_BOOL("has-hdd", PS2DEV9State, has_hdd, false),
};

static const VMStateDescription vmstate_ps2_dev9 = {
    .name = TYPE_PS2_DEV9,
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT16_ARRAY(dev9, PS2DEV9State, PS2_DEV9_R_MAX),
        VMSTATE_UINT16_ARRAY(speed, PS2DEV9State, PS2_SPEED_R_MAX),
        VMSTATE_END_OF_LIST()
    },
};

static void ps2_dev9_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    ResettableClass *rc = RESETTABLE_CLASS(klass);

    dc->desc = "PlayStation 2 DEV9 expansion bay and SPEED interface";
    device_class_set_props(dc, ps2_dev9_properties);
    rc->phases.hold = ps2_dev9_reset_hold;
    rc->phases.exit = ps2_dev9_reset_exit;
    dc->vmsd = &vmstate_ps2_dev9;
}

static const TypeInfo ps2_dev9_types[] = {
    {
        .name = TYPE_PS2_DEV9,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(PS2DEV9State),
        .instance_init = ps2_dev9_init,
        .class_init = ps2_dev9_class_init,
    },
};

DEFINE_TYPES(ps2_dev9_types);
