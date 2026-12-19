/*
 * Sony PlayStation 2 I/O processor SSBUS and ICFG registers
 *
 * Copyright (c) 2026 Process Mission
 * Copyright (c) 2026 Mig Yang <temashking@foxmail.com>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef HW_MISC_PS2_IOP_SSBUS_H
#define HW_MISC_PS2_IOP_SSBUS_H

#include "hw/core/register.h"
#include "hw/core/sysbus.h"
#include "qom/object.h"

#define TYPE_PS2_IOP_SSBUS "ps2-iop-ssbus"
OBJECT_DECLARE_SIMPLE_TYPE(PS2IOPSSBusState, PS2_IOP_SSBUS)

/*
 * Two banks of nine address and delay registers (MMIO 0 at 0x1f801000,
 * MMIO 1 at 0x1f801400) and ICFG (MMIO 2 at 0x1f801450).  Delay/base
 * values and non-SBUS-IRQ bits of ICFG are stored only.
 */
#define PS2_IOP_SSBUS_REGS      9
#define PS2_IOP_SSBUS_SIZE      (PS2_IOP_SSBUS_REGS * 4)
#define PS2_IOP_ICFG_SIZE       4

/* A halfword or word ICFG write with this bit interrupts the EE. */
#define PS2_IOP_ICFG_SBUS_IRQ   (1 << 1)

struct PS2IOPSSBusState {
    SysBusDevice parent_obj;

    MemoryRegion bank2_iomem;
    MemoryRegion icfg_iomem;
    qemu_irq sbus_irq;

    uint32_t regs[2][PS2_IOP_SSBUS_REGS];
    RegisterInfo regs_info[2][PS2_IOP_SSBUS_REGS];
    uint32_t icfg;
    RegisterInfo icfg_info[1];
};

#endif
