/*
 * Sony PlayStation 2 Emotion Engine DMA controller (DMAC)
 *
 * Copyright (c) 2026 Process Mission
 * Copyright (c) 2026 Mig Yang <temashking@foxmail.com>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef HW_DMA_PS2_DMAC_H
#define HW_DMA_PS2_DMAC_H

#include "hw/core/register.h"
#include "hw/core/sysbus.h"
#include "qom/object.h"

#define TYPE_PS2_DMAC "ps2-dmac"
OBJECT_DECLARE_SIMPLE_TYPE(PS2DMACState, PS2_DMAC)

enum {
    PS2_DMAC_VIF0 = 0,
    PS2_DMAC_VIF1 = 1,
    PS2_DMAC_GIF = 2,
    PS2_DMAC_FROM_IPU = 3,
    PS2_DMAC_TO_IPU = 4,
    PS2_DMAC_SIF0 = 5,
    PS2_DMAC_SIF1 = 6,
    PS2_DMAC_SIF2 = 7,
    PS2_DMAC_FROM_SPR = 8,
    PS2_DMAC_TO_SPR = 9,
    PS2_DMAC_NUM_CHANNELS = 10,
};

/* The channel registers start at 0x10008000, the globals at 0x1000e000. */
#define PS2_DMAC_CHAN_SIZE      0x6100
#define PS2_DMAC_GLOBAL_BASE    0x6000
/* D_ENABLER and D_ENABLEW live in a second window at 0x1000f500. */
#define PS2_DMAC_ENABLE_SIZE    0x100

/*
 * The DMAC sees the EE bus below 2 GiB; bit 31 of a memory address selects
 * the 16 KiB scratchpad, which wraps.
 */
#define PS2_DMAC_ADDR_SPR       0x80000000u
#define PS2_DMAC_SPR_SIZE       0x4000
#define PS2_DMAC_SPR_MASK       (PS2_DMAC_SPR_SIZE - 16)

#define PS2_DMAC_CHCR           0x00
#define PS2_DMAC_MADR           0x10
#define PS2_DMAC_QWC            0x20
#define PS2_DMAC_TADR           0x30
#define PS2_DMAC_ASR0           0x40
#define PS2_DMAC_ASR1           0x50
#define PS2_DMAC_SADR           0x80
#define PS2_DMAC_CH_SIZE        0x90
#define PS2_DMAC_CH_R_MAX       (PS2_DMAC_CH_SIZE / sizeof(uint32_t))

#define PS2_DMAC_CHCR_DIR       (1 << 0)
#define PS2_DMAC_CHCR_MOD       (3 << 2)
#define PS2_DMAC_CHCR_MOD_CHAIN (1 << 2)
#define PS2_DMAC_CHCR_MOD_INTERLEAVE (2 << 2)
#define PS2_DMAC_CHCR_ASP_SHIFT 4
#define PS2_DMAC_CHCR_ASP       (3 << PS2_DMAC_CHCR_ASP_SHIFT)
#define PS2_DMAC_CHCR_TTE       (1 << 6)
#define PS2_DMAC_CHCR_TIE       (1 << 7)
#define PS2_DMAC_CHCR_STR       (1 << 8)

#define PS2_DMAC_D_CTRL         0x00
#define PS2_DMAC_D_STAT         0x10
#define PS2_DMAC_D_PCR          0x20
#define PS2_DMAC_D_SQWC         0x30
#define PS2_DMAC_D_RBSR         0x40
#define PS2_DMAC_D_RBOR         0x50
#define PS2_DMAC_D_STADR        0x60
#define PS2_DMAC_GLOBAL_SIZE    0x70
#define PS2_DMAC_GLOBAL_R_MAX   (PS2_DMAC_GLOBAL_SIZE / sizeof(uint32_t))

#define PS2_DMAC_D_CTRL_DMAE      (1 << 0)
#define PS2_DMAC_D_CTRL_MFD       (3 << 2)
#define PS2_DMAC_D_CTRL_STS_SHIFT 4
#define PS2_DMAC_D_CTRL_STD       (3 << 6)

#define PS2_DMAC_D_ENABLER      0x20
#define PS2_DMAC_D_ENABLEW      0x90
#define PS2_DMAC_ENABLE_R_MAX   (PS2_DMAC_ENABLE_SIZE / sizeof(uint32_t))
#define PS2_DMAC_ENABLE_DISABLE (1u << 16)

typedef struct PS2DMACChannelOps {
    /* Memory-to-peripheral channels: one call per block read from RAM. */
    void (*sink)(void *opaque, const uint8_t *buf, uint32_t len);
    /*
     * Memory-to-peripheral channels, optional: the bytes the peripheral
     * takes now.  The channel stalls when it is full, until the peripheral
     * calls ps2_dmac_channel_resume().
     */
    uint32_t (*space)(void *opaque);
    /*
     * Peripheral-to-memory channels: the guest has started the channel.
     * The peripheral writes RAM itself and calls ps2_dmac_channel_done(),
     * or hands over quadwords with ps2_dmac_receive().
     */
    void (*start)(void *opaque);
} PS2DMACChannelOps;

typedef struct PS2DMACChannel {
    RegisterInfoArray *reg_array;
    uint32_t regs[PS2_DMAC_CH_R_MAX];
    RegisterInfo regs_info[PS2_DMAC_CH_R_MAX];

    const PS2DMACChannelOps *ops;
    void *opaque;
} PS2DMACChannel;

struct PS2DMACState {
    SysBusDevice parent_obj;

    MemoryRegion iomem;
    MemoryRegion enable_iomem;
    MemoryRegion *memory;
    AddressSpace as;
    qemu_irq irq;
    qemu_irq cpcond0;

    PS2DMACChannel ch[PS2_DMAC_NUM_CHANNELS];
    RegisterInfoArray *global_reg_array;
    uint32_t global_regs[PS2_DMAC_GLOBAL_R_MAX];
    RegisterInfo global_regs_info[PS2_DMAC_GLOBAL_R_MAX];
    RegisterInfoArray *enable_reg_array;
    uint32_t enable_regs[PS2_DMAC_ENABLE_R_MAX];
    RegisterInfo enable_regs_info[PS2_DMAC_ENABLE_R_MAX];
    /* Per channel: the source chain tag being sent ends the transfer. */
    uint32_t tag_end;
    /* Transient re-entrancy guards (transfers finish synchronously). */
    uint32_t running;
    uint32_t resume_pending;
};

void ps2_dmac_set_channel_ops(PS2DMACState *s, int ch,
                              const PS2DMACChannelOps *ops, void *opaque);
bool ps2_dmac_channel_active(PS2DMACState *s, int ch);
uint32_t ps2_dmac_channel_qwc(PS2DMACState *s, int ch);
void ps2_dmac_channel_done(PS2DMACState *s, int ch);
void ps2_dmac_bus_error(PS2DMACState *s, int ch, uint32_t addr);
/*
 * Resume a stalled memory-to-peripheral channel.  If called re-entrantly
 * from a channel callback, resumption is deferred until the outer call
 * unwinds.
 */
void ps2_dmac_channel_resume(PS2DMACState *s, int ch);
bool ps2_dmac_receive(PS2DMACState *s, int ch, const uint32_t qw[4]);
MemTxResult ps2_dmac_rw(PS2DMACState *s, uint32_t addr, void *buf,
                        uint32_t len, bool is_write);

#endif
