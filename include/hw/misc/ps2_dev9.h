/*
 * Sony PlayStation 2 DEV9 expansion bay and SPEED interface
 *
 * Copyright (c) 2026 Process Mission
 * Copyright (c) 2026 Mig Yang <temashking@foxmail.com>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef HW_MISC_PS2_DEV9_H
#define HW_MISC_PS2_DEV9_H

#include "hw/core/register.h"
#include "hw/core/sysbus.h"
#include "qom/object.h"

#define TYPE_PS2_DEV9 "ps2-dev9"
OBJECT_DECLARE_SIMPLE_TYPE(PS2DEV9State, PS2_DEV9)

/* The DEV9 bridge registers of the IOP start at 0x1f801460 (MMIO 0). */
#define PS2_DEV9_SIZE           0x20
#define PS2_DEV9_1462           0x02
#define PS2_DEV9_POWER          0x0c
#define PS2_DEV9_REV            0x0e

/*
 * The registers of the SPEED chip in the expansion bay (MMIO 1), at
 * 0x10000000 on the IOP and 0x14000000 for the EE.  Its ATA task file
 * registers at offset 0x40..0x4f and device control at 0x5c belong to
 * a separate mmio-ide device.
 */
#define PS2_SPEED_SIZE          0x10000
#define PS2_SPEED_REGS_SIZE     0x100
#define PS2_SPEED_REV_1         0x02
#define PS2_SPEED_REV_3         0x04
#define PS2_SPEED_REV_8         0x0e
#define PS2_SPEED_REG_20        0x20
#define PS2_SPEED_INTR_STAT     0x28
#define PS2_SPEED_INTR_MASK     0x2a
#define PS2_SPEED_INTR_ATA0     BIT(0)
#define PS2_SPEED_ATA_BASE      0x40
#define PS2_SPEED_ATA_SIZE      0x10
#define PS2_SPEED_ATA_CTL       0x5c

#define PS2_DEV9_R_MAX          (PS2_DEV9_SIZE / sizeof(uint16_t))
#define PS2_SPEED_R_MAX         (PS2_SPEED_REGS_SIZE / sizeof(uint16_t))

struct PS2DEV9State {
    SysBusDevice parent_obj;

    MemoryRegion speed_iomem;
    qemu_irq irq;

    bool has_hdd;
    uint16_t dev9[PS2_DEV9_R_MAX];
    RegisterInfo dev9_info[PS2_DEV9_R_MAX];
    uint16_t speed[PS2_SPEED_R_MAX];
    RegisterInfo speed_info[PS2_SPEED_R_MAX];
};

#endif
