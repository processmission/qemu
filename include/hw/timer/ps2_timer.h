/*
 * Sony PlayStation 2 Emotion Engine timers
 *
 * Copyright (c) 2026 Process Mission
 * Copyright (c) 2026 Mig Yang <temashking@foxmail.com>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef HW_TIMER_PS2_TIMER_H
#define HW_TIMER_PS2_TIMER_H

#include "hw/core/clock.h"
#include "hw/core/register.h"
#include "hw/core/sysbus.h"
#include "qom/object.h"

#define TYPE_PS2_TIMER "ps2-timer"
OBJECT_DECLARE_SIMPLE_TYPE(PS2TimerState, PS2_TIMER)

#define PS2_TIMER_NUM           4
#define PS2_TIMER_STRIDE        0x800
#define PS2_TIMER_SIZE          (PS2_TIMER_NUM * PS2_TIMER_STRIDE)

#define PS2_TIMER_COUNT         0x00
#define PS2_TIMER_MODE          0x10
#define PS2_TIMER_COMP          0x20
#define PS2_TIMER_HOLD          0x30
#define PS2_TIMER_CH_SIZE       0x40
#define PS2_TIMER_CH_R_MAX      (PS2_TIMER_CH_SIZE / sizeof(uint32_t))

#define PS2_TIMER_MODE_CLKS     0x0003
#define PS2_TIMER_MODE_GATE     (1 << 2)
#define PS2_TIMER_MODE_ZRET     (1 << 6)
#define PS2_TIMER_MODE_CUE      (1 << 7)
#define PS2_TIMER_MODE_CMPE     (1 << 8)
#define PS2_TIMER_MODE_OVFE     (1 << 9)
#define PS2_TIMER_MODE_EQUF     (1 << 10)
#define PS2_TIMER_MODE_OVFF     (1 << 11)
#define PS2_TIMER_MODE_FLAGS    (PS2_TIMER_MODE_EQUF | PS2_TIMER_MODE_OVFF)

/* Bus clock cycles per NTSC horizontal scanline (per ps2tek). */
#define PS2_TIMER_HBLANK_DIV_NTSC 9370

typedef struct PS2TimerChannel {
    QEMUTimer *timer;
    qemu_irq irq;
    Clock *busclk;

    RegisterInfoArray *reg_array;
    uint32_t regs[PS2_TIMER_CH_R_MAX];
    RegisterInfo regs_info[PS2_TIMER_CH_R_MAX];

    /* Counting runs from base_ns; ticks already folded into count. */
    int64_t base_ns;
    uint64_t ticks_seen;
} PS2TimerChannel;

struct PS2TimerState {
    SysBusDevice parent_obj;

    MemoryRegion iomem;
    Clock *busclk;
    PS2TimerChannel ch[PS2_TIMER_NUM];
};

#endif
