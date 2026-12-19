/*
 * Sony PlayStation 2 serial I/O interface 2 (SIO2)
 *
 * Copyright (c) 2026 Process Mission
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef HW_MISC_PS2_SIO2_H
#define HW_MISC_PS2_SIO2_H

#include "hw/core/sysbus.h"
#include "hw/dma/ps2_iop_dma.h"
#include "qom/object.h"

#define TYPE_PS2_SIO2 "ps2-sio2"
OBJECT_DECLARE_SIMPLE_TYPE(PS2SIO2State, PS2_SIO2)

/*
 * Registers at 0x1f808200 (defined through 0x80; 0x84..0xff log LOG_UNIMP).
 *
 * Register rules match PCSX2 (note differences vs ps2sdk sio2regs.h:
 * SEND3 decodes 10-bit length and 1-bit port, RECV1 toggles 0x100/0x200
 * across queued pad/multitap commands, RECV1..3 are writable, and DATAOUT/
 * SIO2out always return 0xff with no output FIFO or 0x00 block padding).
 */
#define PS2_SIO2_SIZE           0x100
#define PS2_SIO2_SEND3          0x00
#define PS2_SIO2_SEND1          0x40
#define PS2_SIO2_SEND2          0x44
#define PS2_SIO2_DATAIN         0x60
#define PS2_SIO2_DATAOUT        0x64
#define PS2_SIO2_CTRL           0x68
#define PS2_SIO2_RECV1          0x6c
#define PS2_SIO2_RECV2          0x70
#define PS2_SIO2_RECV3          0x74
#define PS2_SIO2_FIFO_TX        0x78
#define PS2_SIO2_FIFO_RX        0x7c
#define PS2_SIO2_ISTAT          0x80

#define PS2_SIO2_CTRL_START     0x1
#define PS2_SIO2_CTRL_RESET     0xc
#define PS2_SIO2_CTRL_DEFAULT   0x3bc

#define PS2_SIO2_RECV1_ONE_PORT     0x100
#define PS2_SIO2_RECV1_TWO_PORTS    0x200
#define PS2_SIO2_RECV1_PORT1_MISSING 0x1d000
#define PS2_SIO2_RECV1_PORT2_MISSING 0x2d000
#define PS2_SIO2_RECV1_DISCONNECTED 0x1d100
#define PS2_SIO2_RECV2_DEFAULT      0xf

#define PS2_SIO2_QUEUE_LEN      16
#define PS2_SIO2_PORTS          4

struct PS2SIO2State {
    SysBusDevice parent_obj;

    MemoryRegion iomem;
    qemu_irq irq;
    MemoryRegion *iop_mr;
    AddressSpace iop_as;
    PS2IOPDMAState *iop_dma;

    uint32_t send3[PS2_SIO2_QUEUE_LEN];
    uint32_t send1[PS2_SIO2_PORTS];
    uint32_t send2[PS2_SIO2_PORTS];
    uint32_t ctrl;
    uint32_t recv1;
    uint32_t recv2;
    uint32_t recv3;
    uint32_t fifo_tx;
    uint32_t fifo_rx;
    uint32_t istat;

    /* The command of the queue entry that the DATAIN bytes go to */
    bool cmd_loaded;
    bool queue_done;
    uint32_t queue_pos;
    uint32_t cmd_len;
    uint32_t cmd_count;
    uint8_t cmd_mode;
    bool cmd_port;
    /* Bytes per SIO2in DMA block; 0 when the CPU writes DATAIN */
    uint32_t dma_block;
};

#endif
