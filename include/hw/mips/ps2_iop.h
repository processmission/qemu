/*
 * Sony PlayStation 2 I/O processor
 *
 * Copyright (c) 2026 Process Mission
 * Copyright (c) 2026 Mig Yang <temashking@foxmail.com>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef HW_MIPS_PS2_IOP_H
#define HW_MIPS_PS2_IOP_H

#include "qemu/units.h"
#include "hw/core/qdev.h"
#include "hw/cpu/cluster.h"
#include "hw/dma/ps2_iop_dma.h"
#include "hw/intc/ps2_iop_intc.h"
#include "hw/misc/ps2_iop_ssbus.h"
#include "hw/misc/ps2_sio2.h"
#include "hw/timer/ps2_iop_rcnt.h"
#include "target/mips/cpu.h"
#include "qom/object.h"

#define TYPE_PS2_IOP "ps2-iop"
OBJECT_DECLARE_SIMPLE_TYPE(PS2IOPState, PS2_IOP)

#define PS2_IOP_CLOCK_HZ    36864000
#define PS2_IOP_RAM_SIZE    (2 * MiB)
#define PS2_IOP_RAM_MIRRORS 4

struct PS2IOPState {
    DeviceState parent_obj;

    CPUClusterState cluster;
    MIPSCPU *cpu;
    Clock *cpuclk;
    MemoryRegion ram;
    MemoryRegion ram_mirror[PS2_IOP_RAM_MIRRORS - 1];
    PS2IOPINTCState intc;
    PS2IOPDMAState dma;
    PS2IOPRcntState rcnt;
    PS2IOPSSBusState ssbus;
    PS2SIO2State sio2;

    MemoryRegion *memory;
};

#endif
