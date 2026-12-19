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
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "hw/misc/ps2_dev9.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-properties.h"
#include "hw/core/resettable.h"
#include "migration/vmstate.h"
#include "qemu/log.h"
#include "qemu/module.h"
#include "trace.h"

/* An expansion device; 0x20 would be a PC card. */
#define PS2_DEV9_REV_EXPANSION  0x30

/* The SPEED revision, ATA capability, and HDD-present flag in REV_8. */
#define PS2_SPEED_REVISION      0x11
#define PS2_SPEED_CAPS_ATA      0x02
#define PS2_SPEED_REV_8_HDD     0x02

static uint64_t ps2_dev9_read(void *opaque, hwaddr addr, unsigned int size)
{
    PS2DEV9State *s = opaque;
    uint16_t value;

    switch (addr) {
    case PS2_DEV9_REV:
        value = PS2_DEV9_REV_EXPANSION;
        break;
    case PS2_DEV9_1462:
        /* Bit 0 clear: a device is in the bay. */
        value = 0;
        break;
    default:
        value = s->dev9[addr / 2];
        break;
    }
    trace_ps2_dev9_read(addr, value);
    return value;
}

static void ps2_dev9_write(void *opaque, hwaddr addr, uint64_t value,
                           unsigned int size)
{
    PS2DEV9State *s = opaque;

    trace_ps2_dev9_write(addr, value);
    if (addr == PS2_DEV9_REV || addr == PS2_DEV9_1462) {
        return;
    }
    s->dev9[addr / 2] = value;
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
    qemu_set_irq(s->irq, !!(s->intr_stat & s->speed[PS2_SPEED_INTR_MASK / 2]));
}

static void ps2_speed_ata_irq(void *opaque, int n, int level)
{
    PS2DEV9State *s = opaque;

    if (level) {
        s->intr_stat |= PS2_SPEED_INTR_ATA0;
    } else {
        s->intr_stat &= ~PS2_SPEED_INTR_ATA0;
    }
    ps2_speed_update(s);
}

/* Byte accesses reach either half of a 16-bit register. */
static uint64_t ps2_speed_read(void *opaque, hwaddr addr, unsigned int size)
{
    PS2DEV9State *s = opaque;
    hwaddr reg = addr & ~1;
    uint16_t value;

    if (addr >= PS2_SPEED_REGS_SIZE) {
        qemu_log_mask(LOG_UNIMP, "%s: unimplemented offset 0x%" HWADDR_PRIx
                      "\n", __func__, addr);
        return 0;
    }

    switch (reg) {
    case PS2_SPEED_REV_1:
        value = PS2_SPEED_REVISION;
        break;
    case PS2_SPEED_REV_3:
        value = PS2_SPEED_CAPS_ATA;
        break;
    case PS2_SPEED_REV_8:
        value = s->has_hdd ? PS2_SPEED_REV_8_HDD : 0;
        break;
    case PS2_SPEED_REG_20:
        /* Official adaptor reports 1 (non-1 triggers ps2atad GameStar mode). */
        value = 1;
        break;
    case PS2_SPEED_INTR_STAT:
        value = s->intr_stat;
        break;
    default:
        value = s->speed[reg / 2];
        break;
    }
    value = extract32(value, (addr & 1) * 8, size * 8);
    trace_ps2_speed_read(addr, value);
    return value;
}

static void ps2_speed_write(void *opaque, hwaddr addr, uint64_t value,
                            unsigned int size)
{
    PS2DEV9State *s = opaque;
    hwaddr reg = addr & ~1;

    if (addr >= PS2_SPEED_REGS_SIZE) {
        qemu_log_mask(LOG_UNIMP, "%s: unimplemented offset 0x%" HWADDR_PRIx
                      "\n", __func__, addr);
        return;
    }
    trace_ps2_speed_write(addr, value);
    switch (reg) {
    case PS2_SPEED_INTR_STAT:
        /* The causes follow their lines. */
        qemu_log_mask(LOG_GUEST_ERROR, "%s: INTR_STAT is read-only\n",
                      __func__);
        return;
    case PS2_SPEED_REV_1:
    case PS2_SPEED_REV_3:
    case PS2_SPEED_REV_8:
    case PS2_SPEED_REG_20:
        return;
    default:
        break;
    }
    s->speed[reg / 2] = deposit32(s->speed[reg / 2], (addr & 1) * 8,
                                  size * 8, value);
    ps2_speed_update(s);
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

    memset(s->dev9, 0, sizeof(s->dev9));
    memset(s->speed, 0, sizeof(s->speed));
    s->intr_stat = 0;
}

static void ps2_dev9_reset_exit(Object *obj, ResetType type)
{
    ps2_speed_update(PS2_DEV9(obj));
}

static void ps2_dev9_init(Object *obj)
{
    PS2DEV9State *s = PS2_DEV9(obj);

    memory_region_init_io(&s->dev9_iomem, obj, &ps2_dev9_ops, s,
                          TYPE_PS2_DEV9, PS2_DEV9_SIZE);
    sysbus_init_mmio(SYS_BUS_DEVICE(obj), &s->dev9_iomem);
    memory_region_init_io(&s->speed_iomem, obj, &ps2_speed_ops, s,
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
        VMSTATE_UINT16_ARRAY(dev9, PS2DEV9State, PS2_DEV9_SIZE / 2),
        VMSTATE_UINT16_ARRAY(speed, PS2DEV9State, PS2_SPEED_REGS_SIZE / 2),
        VMSTATE_UINT16(intr_stat, PS2DEV9State),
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
