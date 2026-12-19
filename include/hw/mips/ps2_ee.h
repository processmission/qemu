/*
 * Sony PlayStation 2 Emotion Engine
 *
 * Copyright (c) 2026 Process Mission
 * Copyright (c) 2026 Mig Yang <temashking@foxmail.com>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef HW_MIPS_PS2_EE_H
#define HW_MIPS_PS2_EE_H

#include "hw/core/qdev.h"
#include "hw/char/ps2_sio.h"
#include "hw/cpu/cluster.h"
#include "hw/display/ps2_gs.h"
#include "hw/display/ps2_vu0.h"
#include "hw/display/ps2_vu1.h"
#include "hw/dma/ps2_dmac.h"
#include "hw/intc/ps2_intc.h"
#include "hw/timer/ps2_timer.h"
#include "target/mips/cpu.h"
#include "qom/object.h"

#define TYPE_PS2_EE "ps2-ee"
OBJECT_DECLARE_SIMPLE_TYPE(PS2EEState, PS2_EE)

#define PS2_EE_CLOCK_HZ     294912000
#define PS2_EE_SPR_PADDR    0x100000000ULL

struct PS2EEState {
    DeviceState parent_obj;

    CPUClusterState cluster;
    MIPSCPU *cpu;
    Clock *cpuclk;
    Clock *busclk;
    MemoryRegion cpu_memory;
    MemoryRegion cpu_bus;
    MemoryRegion spr;
    MemoryRegion dma_memory;
    MemoryRegion dma_bus;
    MemoryRegion dma_spr;
    PS2INTCState intc;
    PS2TimerState timer;
    PS2SIOState sio;
    PS2DMACState dmac;
    PS2VU0State vu0;
    PS2VU1State vu1;
    DeviceState *mch;

    char *cpu_type;
    MemoryRegion *memory;
    PS2GSState *gs;
};

#endif
