/*
 * Sony PlayStation 2 I/O processor DMA controller
 *
 * Copyright (c) 2026 Process Mission
 * Copyright (c) 2026 Mig Yang <temashking@foxmail.com>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef HW_DMA_PS2_IOP_DMA_H
#define HW_DMA_PS2_IOP_DMA_H

#include "hw/core/register.h"
#include "hw/core/sysbus.h"
#include "qom/object.h"

#define TYPE_PS2_IOP_DMA "ps2-iop-dma"
OBJECT_DECLARE_SIMPLE_TYPE(PS2IOPDMAState, PS2_IOP_DMA)

enum {
    PS2_IOP_DMA_SIF2 = 2,
    PS2_IOP_DMA_CDVD = 3,
    PS2_IOP_DMA_SPU1 = 4,
    PS2_IOP_DMA_SPU2 = 7,
    PS2_IOP_DMA_DEV9 = 8,
    PS2_IOP_DMA_SIF0 = 9,
    PS2_IOP_DMA_SIF1 = 10,
    PS2_IOP_DMA_SIO2IN = 11,
    PS2_IOP_DMA_SIO2OUT = 12,
    PS2_IOP_DMA_NUM_CHANNELS = 13,
    /* Each bank has 7 channel slots; the last one of bank 2 is unused. */
    PS2_IOP_DMA_BANK_CHANNELS = 7,
    PS2_IOP_DMA_NUM_SLOTS = 14,
};

/* The banks start at 0x1f801080 and 0x1f801500 (MMIO 0 and 1). */
#define PS2_IOP_DMA_BANK_SIZE   0x80
#define PS2_IOP_DMA_BANK_R_MAX  (PS2_IOP_DMA_BANK_SIZE / sizeof(uint32_t))

#define PS2_IOP_DMA_MADR        0x00
#define PS2_IOP_DMA_BCR         0x04
#define PS2_IOP_DMA_CHCR        0x08
#define PS2_IOP_DMA_TADR        0x0c
#define PS2_IOP_DMA_DPCR        0x70
#define PS2_IOP_DMA_DICR        0x74
#define PS2_IOP_DMA_DMACEN      0x78
#define PS2_IOP_DMA_DMACINTEN   0x7c

#define PS2_IOP_DMA_ADDR_MASK   0x00ffffff

#define PS2_IOP_DMA_CHCR_FROM_RAM   BIT(0)
#define PS2_IOP_DMA_CHCR_TAG        BIT(8)
#define PS2_IOP_DMA_CHCR_START      BIT(24)

#define PS2_IOP_DMA_DPCR_RESET  0x07777777

typedef struct PS2IOPDMAChannelOps {
    /*
     * The guest has started the channel.  The peripheral moves the data
     * and calls ps2_iop_dma_channel_done() (or ps2_iop_dma_bus_error()).
     */
    void (*start)(void *opaque);
    /*
     * Optional callback invoked when the guest clears CHCR.START while
     * the channel is active, so the peripheral can drop pending state.
     */
    void (*stop)(void *opaque);
} PS2IOPDMAChannelOps;

typedef struct PS2IOPDMAChannel {
    /* Started and not done; CHCR.START may be set while DPCR holds it. */
    bool running;

    const PS2IOPDMAChannelOps *ops;
    void *opaque;
} PS2IOPDMAChannel;

struct PS2IOPDMAState {
    SysBusDevice parent_obj;

    MemoryRegion iomem[2];
    qemu_irq irq;

    PS2IOPDMAChannel ch[PS2_IOP_DMA_NUM_SLOTS];
    uint32_t regs[2][PS2_IOP_DMA_BANK_R_MAX];
    RegisterInfo regs_info[2][PS2_IOP_DMA_BANK_R_MAX];
};

void ps2_iop_dma_set_channel_ops(PS2IOPDMAState *s, int ch,
                                 const PS2IOPDMAChannelOps *ops,
                                 void *opaque);
bool ps2_iop_dma_channel_active(PS2IOPDMAState *s, int ch);
void ps2_iop_dma_channel_done(PS2IOPDMAState *s, int ch);
void ps2_iop_dma_bus_error(PS2IOPDMAState *s, int ch);

uint32_t ps2_iop_dma_channel_madr(PS2IOPDMAState *s, int ch);
uint32_t ps2_iop_dma_channel_bcr(PS2IOPDMAState *s, int ch);
uint32_t ps2_iop_dma_channel_chcr(PS2IOPDMAState *s, int ch);
uint32_t ps2_iop_dma_channel_tadr(PS2IOPDMAState *s, int ch);
void ps2_iop_dma_channel_set_madr(PS2IOPDMAState *s, int ch, uint32_t madr);
void ps2_iop_dma_channel_set_tadr(PS2IOPDMAState *s, int ch, uint32_t tadr);

#endif
