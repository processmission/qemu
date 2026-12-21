/*
 * Sony PlayStation 2 CD/DVD drive controller (MechaCon)
 *
 * Copyright (c) 2026 Process Mission
 * Copyright (c) 2026 Mig Yang <temashking@foxmail.com>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef HW_MISC_PS2_CDVD_H
#define HW_MISC_PS2_CDVD_H

#include "hw/core/register.h"
#include "hw/core/sysbus.h"
#include "qom/object.h"

#define TYPE_PS2_CDVD "ps2-cdvd"
OBJECT_DECLARE_SIMPLE_TYPE(PS2CDVDState, PS2_CDVD)

/* Byte registers at 0x1f402000 */
#define PS2_CDVD_SIZE           0x100
#define PS2_CDVD_R_MAX          PS2_CDVD_SIZE
#define PS2_CDVD_NCMD           0x04
#define PS2_CDVD_NREADY         0x05
#define PS2_CDVD_NPARAM         0x05
#define PS2_CDVD_ERROR          0x06
#define PS2_CDVD_BREAK          0x07
#define PS2_CDVD_INTR_STAT      0x08
#define PS2_CDVD_STATUS         0x0a
#define PS2_CDVD_STICKY         0x0b
#define PS2_CDVD_TYPE           0x0f
#define PS2_CDVD_SCMD           0x16
#define PS2_CDVD_SREADY         0x17
#define PS2_CDVD_SPARAM         0x17
#define PS2_CDVD_SDATA          0x18
#define PS2_CDVD_DEC_SET        0x3a

#define PS2_CDVD_READY_ERROR    0x01
#define PS2_CDVD_READY_DEV9CON  0x04
#define PS2_CDVD_READY_MECHA    0x08
#define PS2_CDVD_READY_READY    0x40

#define PS2_CDVD_STATUS_STOP    0x00
#define PS2_CDVD_STATUS_TRAY    0x01
#define PS2_CDVD_STATUS_PAUSE   0x0a
#define PS2_CDVD_STATUS_SEEK    0x12

/*
 * INTR_STAT bits follow PCSX2 (Irq_CommandComplete = 0, Irq_Eject = 3);
 * note that ps2tek and DobieStation list command complete as bit 1.
 */
#define PS2_CDVD_IRQ_DONE       (1 << 0)
#define PS2_CDVD_IRQ_EJECT      (1 << 3)

#define PS2_CDVD_SREADY_EMPTY   0x40

#define PS2_CDVD_FIFO_SIZE      16
#define PS2_CDVD_NVM_SIZE       1024

struct PS2CDVDState {
    SysBusDevice parent_obj;

    qemu_irq irq;
    char *nvm_file;
    char *mec_file;
    char *romver;
    char *machine_name;
    const struct PS2CDVDNVMLayout *layout;
    uint32_t mecha_version;

    uint8_t regs[PS2_CDVD_R_MAX];
    RegisterInfo regs_info[PS2_CDVD_R_MAX];
    /* Read of offset 0x06 returns and clears error; write stores howto. */
    uint8_t error;
    uint32_t nparam_len;
    uint8_t sparam[PS2_CDVD_FIFO_SIZE];
    uint32_t sparam_len;
    uint8_t result[PS2_CDVD_FIFO_SIZE];
    uint32_t result_len;
    uint32_t result_pos;
    /* The open configuration area of the NVM */
    uint8_t config_write;
    uint8_t config_area;
    uint8_t config_blocks;
    uint8_t config_index;
    /* Offset of the guest RTC from the host clock, in seconds */
    int64_t rtc_offset;
    uint8_t nvm[PS2_CDVD_NVM_SIZE];
};

#endif
