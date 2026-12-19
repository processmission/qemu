/*
 * Sony PlayStation 2 subsystem interface (SIF)
 *
 * Copyright (c) 2026 Process Mission
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef HW_MISC_PS2_SIF_H
#define HW_MISC_PS2_SIF_H

#include "hw/core/sysbus.h"
#include "hw/dma/ps2_dmac.h"
#include "hw/dma/ps2_iop_dma.h"
#include "qemu/fifo8.h"
#include "qom/object.h"

#define TYPE_PS2_SIF "ps2-sif"
OBJECT_DECLARE_SIMPLE_TYPE(PS2SIFState, PS2_SIF)

/*
 * The SIF registers start at 0x1000f200 (EE, MMIO 0) and
 * 0x1d000000 (IOP, MMIO 1).
 */
#define PS2_SIF_SIZE            0x100
#define PS2_SIF_MAINADDR        0x00
#define PS2_SIF_SUBADDR         0x10
#define PS2_SIF_MSFLAG          0x20
#define PS2_SIF_SMFLAG          0x30
#define PS2_SIF_CTRL            0x40
#define PS2_SIF_BD6             0x60

#define PS2_SIF_FIFO_WORDS      128
#define PS2_SIF_FIFO_BYTES      (PS2_SIF_FIFO_WORDS * 4)

struct PS2SIFState {
    SysBusDevice parent_obj;

    MemoryRegion iomem;
    MemoryRegion iop_iomem;
    PS2DMACState *dmac;
    PS2IOPDMAState *iop_dma;
    MemoryRegion *iop_mr;
    AddressSpace iop_as;

    uint32_t mainaddr;
    uint32_t subaddr;
    uint32_t msflag;
    uint32_t smflag;
    uint32_t ctrl;
    uint32_t bd6;

    /* The SIF0 (IOP to EE) and SIF1 (EE to IOP) FIFOs (little-endian). */
    Fifo8 fifo[2];
    /* Last quadword pushed into SIF0, used to pad partial quadwords. */
    uint32_t sif0_last_qw[4];
    uint32_t sif0_qw_pos;
    /* The IOP side: words left of the current tag, and end flag. */
    uint32_t sif0_words;
    uint32_t sif0_junk;
    bool sif0_end;
    uint32_t sif1_words;
    bool sif1_end;
    bool pumping[2];
};

#endif
