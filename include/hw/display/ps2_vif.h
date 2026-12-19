/*
 * Sony PlayStation 2 vector unit interface (VIF)
 *
 * Copyright (c) 2026 Process Mission
 * Copyright (c) 2026 Mig Yang <temashking@foxmail.com>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef HW_DISPLAY_PS2_VIF_H
#define HW_DISPLAY_PS2_VIF_H

#include "hw/core/irq.h"
#include "hw/core/register.h"
#include "hw/display/ps2_vu.h"
#include "migration/vmstate.h"
#include "system/memory.h"

/* VIF registers at 0x10003800 (VIF0) and 0x10003c00 (VIF1), 16 bytes apart */
#define PS2_VIF_SIZE            0x400
#define PS2_VIF_STAT            0x000
#define PS2_VIF_FBRST           0x010
#define PS2_VIF_ERR             0x020
#define PS2_VIF_MARK            0x030
#define PS2_VIF_CYCLE           0x040
#define PS2_VIF_MODE            0x050
#define PS2_VIF_NUM             0x060
#define PS2_VIF_MASK            0x070
#define PS2_VIF_CODE            0x080
#define PS2_VIF_ITOPS           0x090
/* BASE, OFST, TOPS and TOP are VIF1 only. */
#define PS2_VIF_BASE            0x0a0
#define PS2_VIF_OFST            0x0b0
#define PS2_VIF_TOPS            0x0c0
#define PS2_VIF_ITOP            0x0d0
#define PS2_VIF_TOP             0x0e0
#define PS2_VIF_R0              0x100
#define PS2_VIF_C0              0x140
#define PS2_VIF_REGS_SIZE       0x180
#define PS2_VIF_R_MAX           (PS2_VIF_REGS_SIZE / sizeof(uint32_t))
#define PS2_VIF_NUM_REGS        (PS2_VIF_REGS_SIZE / 0x10)

#define PS2_VIF_STAT_MRK        (1 << 6)
#define PS2_VIF_STAT_DBF        (1 << 7)
#define PS2_VIF_STAT_INT        (1 << 11)
#define PS2_VIF_STAT_ER1        (1 << 13)
#define PS2_VIF_STAT_FDR        (1 << 23)
#define PS2_VIF_FBRST_RST       (1 << 0)
#define PS2_VIF_FBRST_STC       (1 << 3)
#define PS2_VIF_ERR_MII         (1 << 0)

/* The longest UNPACK: 256 vectors of 4 words. */
#define PS2_VIF_UNPACK_MAX      1024

/* The VIF FIFOs at 0x10004000 (VIF0) and 0x10005000 (VIF1). */
#define PS2_VIF_FIFO_SIZE       0x1000

typedef struct PS2VIF {
    /* Set by ps2_vif_init() */
    const char *name;
    bool vif1;
    DeviceState *owner;
    PS2VU *vu;
    MemoryRegion iomem;
    MemoryRegion fifo_iomem;
    qemu_irq irq;
    /* DIRECT and DIRECTHL (VIF1): data for the GS */
    void (*direct)(void *opaque, const uint8_t *buf, uint32_t len);
    /* MSKPATH3 (VIF1): mask or unmask GIF PATH3 */
    void (*mskpath3)(void *opaque, bool mask);
    void *opaque;

    /* Registers, indexed by offset / 4 */
    uint32_t regs[PS2_VIF_R_MAX];
    RegisterInfo regs_info[PS2_VIF_R_MAX];
    /* The VIFcode being processed and the words of data it still takes. */
    uint32_t cmd;
    uint32_t cmd_left;
    /* The next address of MPG, in words */
    uint32_t cmd_addr;
    /* The data of the UNPACK being received */
    uint32_t unpack_data[PS2_VIF_UNPACK_MAX];
    uint32_t unpack_len;
} PS2VIF;

extern const VMStateDescription vmstate_ps2_vif;

/* Set up the register and FIFO regions of the VIF of vu. */
void ps2_vif_init(PS2VIF *vif, Object *owner, const char *name, bool vif1,
                  PS2VU *vu);
void ps2_vif_reset(PS2VIF *vif);
/* Take whole words of VIFcodes and their data, from DMA. */
void ps2_vif_write(PS2VIF *vif, const uint8_t *buf, uint32_t len);
uint32_t ps2_vif_reg(PS2VIF *vif, hwaddr reg);
int ps2_vif_post_load(PS2VIF *vif);

#endif
