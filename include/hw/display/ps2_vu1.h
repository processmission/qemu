/*
 * Sony PlayStation 2 vector unit 1 (VU1) and its interface (VIF1)
 *
 * Copyright (c) 2026 Process Mission
 * Copyright (c) 2026 Mig Yang <temashking@foxmail.com>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef HW_DISPLAY_PS2_VU1_H
#define HW_DISPLAY_PS2_VU1_H

#include "hw/core/sysbus.h"
#include "hw/display/ps2_gs.h"
#include "hw/display/ps2_vif.h"
#include "hw/display/ps2_vu.h"
#include "hw/dma/ps2_dmac.h"
#include "qemu/units.h"
#include "qom/object.h"

#define TYPE_PS2_VU1 "ps2-vu1"
OBJECT_DECLARE_SIMPLE_TYPE(PS2VU1State, PS2_VU1)

/* VU1 micro (program) and data memory at 0x11008000 and 0x1100c000. */
#define PS2_VU1_MEM_SIZE        (16 * KiB)

struct PS2VU1State {
    SysBusDevice parent_obj;

    MemoryRegion micro;
    MemoryRegion data;
    PS2DMACState *dmac;
    PS2GSState *gs;

    PS2VIF vif;
    PS2VU vu;
};

#endif
