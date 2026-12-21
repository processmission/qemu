/*
 * Sony PlayStation 2 sound processor (SPU2)
 *
 * Copyright (c) 2026 Process Mission
 * Copyright (c) 2026 Mig Yang <temashking@foxmail.com>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef HW_AUDIO_PS2_SPU2_H
#define HW_AUDIO_PS2_SPU2_H

#include "hw/core/register.h"
#include "hw/core/sysbus.h"
#include "hw/dma/ps2_iop_dma.h"
#include "qom/object.h"

#define TYPE_PS2_SPU2 "ps2-spu2"
OBJECT_DECLARE_SIMPLE_TYPE(PS2SPU2State, PS2_SPU2)

/* 16-bit registers at 0x1f900000; core 1 is at core 0 + 0x400 */
#define PS2_SPU2_SIZE           0x800
#define PS2_SPU2_R_MAX          (PS2_SPU2_SIZE / sizeof(uint16_t))
#define PS2_SPU2_CORE_SIZE      0x400
#define PS2_SPU2_CORES          2

/* Per-core offsets */
#define PS2_SPU2_VMIXL          0x188
#define PS2_SPU2_VMIXEL         0x18c
#define PS2_SPU2_VMIXR          0x190
#define PS2_SPU2_VMIXER         0x194
#define PS2_SPU2_MMIX           0x198
#define PS2_SPU2_ATTR           0x19a
#define PS2_SPU2_IRQA           0x19c
#define PS2_SPU2_KON            0x1a0
#define PS2_SPU2_KOFF           0x1a4
#define PS2_SPU2_TSA            0x1a8
#define PS2_SPU2_DATA           0x1ac
#define PS2_SPU2_ADMAS          0x1b0
#define PS2_SPU2_VA             0x1c0
#define PS2_SPU2_ESA            0x2e0
#define PS2_SPU2_EEA            0x33c
#define PS2_SPU2_ENDX           0x340
#define PS2_SPU2_STATX          0x344
/* Common area, 0x28 bytes per core */
#define PS2_SPU2_MVOLL          0x760
#define PS2_SPU2_AVOLL          0x768
#define PS2_SPU2_AVOLR          0x76a
#define PS2_SPU2_BVOLL          0x76c
#define PS2_SPU2_BVOLR          0x76e
#define PS2_SPU2_MVOLXL         0x770
#define PS2_SPU2_MVOLXR         0x772
#define PS2_SPU2_COMMON_SIZE    0x28
#define PS2_SPU2_IRQINFO        0x7c2

#define PS2_SPU2_VOICES         24
#define PS2_SPU2_VOICE_SIZE     0x10
#define PS2_SPU2_VA_SIZE        0x0c

#define PS2_SPU2_ATTR_DMA_MODE  0x30
#define PS2_SPU2_ATTR_IRQ       BIT(6)
#define PS2_SPU2_STATX_READY    BIT(7)
#define PS2_SPU2_STATX_BUSY     BIT(10)

/* 2 MiB of sound RAM, addressed in halfwords */
#define PS2_SPU2_RAM_SIZE       (2 * MiB)
#define PS2_SPU2_RAM_MASK       0xfffff

struct PS2SPU2State {
    SysBusDevice parent_obj;

    MemoryRegion ram;
    qemu_irq irq;
    MemoryRegion *iop_mr;
    AddressSpace iop_as;
    PS2IOPDMAState *iop_dma;

    uint16_t regs[PS2_SPU2_R_MAX];
    RegisterInfo regs_info[PS2_SPU2_R_MAX];
};

#endif
