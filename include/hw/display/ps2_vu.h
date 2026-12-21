/*
 * Sony PlayStation 2 vector unit core
 *
 * Copyright (c) 2026 Process Mission
 * Copyright (c) 2026 Mig Yang <temashking@foxmail.com>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef HW_DISPLAY_PS2_VU_H
#define HW_DISPLAY_PS2_VU_H

#include "migration/vmstate.h"
#include "system/memory.h"

/* VU control register numbers, as used by CFC2 and CTC2. */
#define PS2_VU_REG_STATUS       16
#define PS2_VU_REG_MAC          17
#define PS2_VU_REG_CLIP         18
#define PS2_VU_REG_R            20
#define PS2_VU_REG_I            21
#define PS2_VU_REG_Q            22
#define PS2_VU_REG_P            23
#define PS2_VU_REG_TPC          26
#define PS2_VU_REG_CMSAR0       27
#define PS2_VU_REG_FBRST        28
#define PS2_VU_REG_VPU_STAT     29
#define PS2_VU_REG_CMSAR1       31

typedef struct PS2VU PS2VU;

/* What a VU sees outside itself; a NULL member does nothing. */
typedef struct PS2VUOps {
    /* XGKICK: send the GIF packets at a data address to the GS. */
    void (*xgkick)(void *opaque, uint32_t addr);
    /* XTOP and XITOP: the TOP and ITOP registers of the VIF. */
    uint32_t (*top)(void *opaque);
    uint32_t (*itop)(void *opaque);
} PS2VUOps;

struct PS2VU {
    const char *name;
    /* Backing RAM accessed strictly via ldl_le_p() / stl_le_p(). */
    uint8_t *micro;
    MemoryRegion *micro_mr;
    uint32_t micro_pairs;
    uint8_t *data;
    MemoryRegion *data_mr;
    uint32_t data_qwords;
    /* VU1 has the elementary function unit. */
    bool efu;
    /* VU0 sees the registers of VU1 at data address 0x400. */
    PS2VU *vu1;
    const PS2VUOps *ops;
    void *opaque;

    /* Where a program stopped, in instruction pairs. */
    uint32_t tpc;
    uint32_t vf[32][4];
    uint32_t acc[4];
    uint16_t vi[16];
    uint32_t q;
    uint32_t p;
    /* The results of FDIV and EFU instructions, after a latency. */
    uint32_t q_next;
    uint32_t q_wait;
    uint32_t p_next;
    uint32_t p_wait;
    uint32_t i;
    uint32_t r;
    uint32_t clip;
    uint32_t mac;
    uint32_t status;
};

extern const VMStateDescription vmstate_ps2_vu;

void ps2_vu_reset(PS2VU *vu);
/* Run a program from pair pc until it ends. */
void ps2_vu_run(PS2VU *vu, uint32_t pc);
/* Execute a COP2 macro instruction other than VCALLMS and VCALLMSR. */
void ps2_vu_macro(PS2VU *vu, uint32_t insn);
/* VI0-15 and the control registers of the VU itself. */
uint32_t ps2_vu_read_reg(PS2VU *vu, unsigned int reg);
void ps2_vu_write_reg(PS2VU *vu, unsigned int reg, uint32_t v);
/* Protected control register write (enforces RO/sticky/R rules). */
void ps2_vu_write_ctrl_reg(PS2VU *vu, unsigned int reg, uint32_t v);

#endif
