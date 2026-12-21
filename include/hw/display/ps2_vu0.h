/*
 * Sony PlayStation 2 vector unit 0 (VU0) and its interface (VIF0)
 *
 * Copyright (c) 2026 Process Mission
 * Copyright (c) 2026 Mig Yang <temashking@foxmail.com>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef HW_DISPLAY_PS2_VU0_H
#define HW_DISPLAY_PS2_VU0_H

#include "hw/core/sysbus.h"
#include "hw/display/ps2_vif.h"
#include "hw/display/ps2_vu.h"
#include "hw/display/ps2_vu1.h"
#include "hw/dma/ps2_dmac.h"
#include "qemu/units.h"
#include "qom/object.h"

#define TYPE_PS2_VU0 "ps2-vu0"
OBJECT_DECLARE_SIMPLE_TYPE(PS2VU0State, PS2_VU0)

/*
 * VU0 micro and data memory, each mirrored four times in a window at
 * 0x11000000 and 0x11004000.
 */
#define PS2_VU0_MEM_SIZE        (4 * KiB)
#define PS2_VU0_WINDOW_SIZE     (16 * KiB)
#define PS2_VU0_MIRRORS         (PS2_VU0_WINDOW_SIZE / PS2_VU0_MEM_SIZE)

struct PS2VU0State {
    SysBusDevice parent_obj;

    MemoryRegion micro_window;
    MemoryRegion data_window;
    MemoryRegion micro;
    MemoryRegion data;
    MemoryRegion micro_mirror[PS2_VU0_MIRRORS - 1];
    MemoryRegion data_mirror[PS2_VU0_MIRRORS - 1];
    PS2VU1State *vu1;
    PS2DMACState *dmac;

    PS2VIF vif;
    PS2VU vu;
    uint32_t cmsar0;
    uint32_t fbrst;
};

#endif
