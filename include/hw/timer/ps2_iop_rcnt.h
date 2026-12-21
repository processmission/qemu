/*
 * Sony PlayStation 2 I/O processor root counters
 *
 * Copyright (c) 2026 Process Mission
 * Copyright (c) 2026 Mig Yang <temashking@foxmail.com>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef HW_TIMER_PS2_IOP_RCNT_H
#define HW_TIMER_PS2_IOP_RCNT_H

#include "hw/core/register.h"
#include "hw/core/sysbus.h"
#include "qom/object.h"

#define TYPE_PS2_IOP_RCNT "ps2-iop-rcnt"
OBJECT_DECLARE_SIMPLE_TYPE(PS2IOPRcntState, PS2_IOP_RCNT)

/*
 * Counters 0-2 are 16-bit (MMIO 0 at 0x1f801100) and 3-5 are 32-bit
 * (MMIO 1 at 0x1f801480).  Interrupt outputs 0-5 connect to IOP INTC
 * lines 4, 5, 6, 14, 15 and 16.
 *
 * Limitations: blank gating on counters 0/1/3 is unimplemented, HBlank
 * is hardcoded to NTSC (15734 Hz, no PAL or GS sync), and interrupts
 * are pulsed.
 */
#define PS2_IOP_RCNT_NUM        6
#define PS2_IOP_RCNT_BANK_NUM   3
#define PS2_IOP_RCNT_STRIDE     0x10
#define PS2_IOP_RCNT_SIZE       (PS2_IOP_RCNT_BANK_NUM * PS2_IOP_RCNT_STRIDE)
#define PS2_IOP_RCNT_CH_R_MAX   (PS2_IOP_RCNT_STRIDE / sizeof(uint32_t))

#define PS2_IOP_RCNT_COUNT      0x0
#define PS2_IOP_RCNT_COUNT_HI   0x2
#define PS2_IOP_RCNT_MODE       0x4
#define PS2_IOP_RCNT_TARGET     0x8
#define PS2_IOP_RCNT_TARGET_HI  0xa

#define PS2_IOP_RCNT_MODE_GATE      (1 << 0)
#define PS2_IOP_RCNT_MODE_GATE_MODE_SHIFT 1
#define PS2_IOP_RCNT_MODE_ZRET      (1 << 3)
#define PS2_IOP_RCNT_MODE_TGT_IRQ   (1 << 4)
#define PS2_IOP_RCNT_MODE_OVF_IRQ   (1 << 5)
#define PS2_IOP_RCNT_MODE_REPEAT    (1 << 6)
#define PS2_IOP_RCNT_MODE_TOGGLE    (1 << 7)
#define PS2_IOP_RCNT_MODE_EXT       (1 << 8)
#define PS2_IOP_RCNT_MODE_DIV8      (1 << 9)
#define PS2_IOP_RCNT_MODE_IRQ_EN    (1 << 10)
#define PS2_IOP_RCNT_MODE_TGT_FLAG  (1 << 11)
#define PS2_IOP_RCNT_MODE_OVF_FLAG  (1 << 12)
#define PS2_IOP_RCNT_MODE_PRESCALE_SHIFT 13
#define PS2_IOP_RCNT_MODE_WRITE     0x63ff
#define PS2_IOP_RCNT_MODE_FLAGS     (PS2_IOP_RCNT_MODE_TGT_FLAG | \
                                     PS2_IOP_RCNT_MODE_OVF_FLAG)

#define PS2_IOP_RCNT_CLOCK_HZ   36864000
#define PS2_IOP_RCNT_PIXEL_HZ   13500000
/* NTSC horizontal blank rate */
#define PS2_IOP_RCNT_HBLANK_HZ  15734

typedef struct PS2IOPRcntCounter {
    QEMUTimer *timer;
    qemu_irq irq;
    int index;

    RegisterInfoArray *reg_array;
    uint32_t regs[PS2_IOP_RCNT_CH_R_MAX];
    RegisterInfo regs_info[PS2_IOP_RCNT_CH_R_MAX];
    /* The repeat and toggle bits of the mode, latched with bit 10 */
    uint32_t irq_mode;

    /* Counting runs from base_ns; ticks already folded into count. */
    int64_t base_ns;
    uint64_t ticks_seen;
} PS2IOPRcntCounter;

struct PS2IOPRcntState {
    SysBusDevice parent_obj;

    MemoryRegion iomem[2];
    PS2IOPRcntCounter cnt[PS2_IOP_RCNT_NUM];
};

#endif
