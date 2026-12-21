/*
 * Sony PlayStation 2 I/O processor interrupt controller
 *
 * Copyright (c) 2026 Process Mission
 * Copyright (c) 2026 Mig Yang <temashking@foxmail.com>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef HW_INTC_PS2_IOP_INTC_H
#define HW_INTC_PS2_IOP_INTC_H

#include "hw/core/register.h"
#include "hw/core/sysbus.h"
#include "qom/object.h"

#define TYPE_PS2_IOP_INTC "ps2-iop-intc"
OBJECT_DECLARE_SIMPLE_TYPE(PS2IOPINTCState, PS2_IOP_INTC)

/* Input lines, also the bit numbers of I_STAT and I_MASK. */
enum {
    PS2_IOP_INTC_VBLANK_START = 0,
    PS2_IOP_INTC_CDVD = 2,
    PS2_IOP_INTC_DMA = 3,
    PS2_IOP_INTC_TIMER0 = 4,
    PS2_IOP_INTC_TIMER1 = 5,
    PS2_IOP_INTC_TIMER2 = 6,
    PS2_IOP_INTC_SPU2 = 9,
    PS2_IOP_INTC_VBLANK_END = 11,
    PS2_IOP_INTC_DEV9 = 13,
    PS2_IOP_INTC_TIMER3 = 14,
    PS2_IOP_INTC_TIMER4 = 15,
    PS2_IOP_INTC_TIMER5 = 16,
    PS2_IOP_INTC_SIO2 = 17,
    PS2_IOP_INTC_USB = 22,
    PS2_IOP_INTC_NUM_IRQS = 26,
};

#define PS2_IOP_INTC_STAT   0x00
#define PS2_IOP_INTC_MASK   0x04
#define PS2_IOP_INTC_CTRL   0x08
#define PS2_IOP_INTC_SIZE   0x10
#define PS2_IOP_INTC_R_MAX  (PS2_IOP_INTC_SIZE / sizeof(uint32_t))

#define PS2_IOP_INTC_CTRL_ENABLE    1

struct PS2IOPINTCState {
    SysBusDevice parent_obj;

    qemu_irq irq;

    uint32_t regs[PS2_IOP_INTC_R_MAX];
    RegisterInfo regs_info[PS2_IOP_INTC_R_MAX];
    uint32_t level;
};

#endif
