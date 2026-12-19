/*
 * QTest testcases for the Sony PlayStation 2 machine
 *
 * Copyright (c) 2026 Process Mission
 * Copyright (c) 2026 Mig Yang <temashking@foxmail.com>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include <sys/socket.h>
#include <sys/un.h>
#include "qemu/bitops.h"
#include "qemu/bswap.h"
#include "qemu/cutils.h"
#include "qobject/qdict.h"
#include "elf.h"
#include "libqtest.h"

#define RAM_KERNEL      0x00100000
#define KSEG0_KERNEL    0x80100000

#define EE_TIMER_BASE   0x10000000
#define EE_TIMER_STRIDE 0x800
#define EE_TIMER_COUNT  0x00
#define EE_TIMER_MODE   0x10
#define EE_TIMER_COMP   0x20
#define EE_TIMER_HOLD   0x30
#define EE_TIMER_ZRET   (1 << 6)
#define EE_TIMER_CUE    (1 << 7)
#define EE_TIMER_CMPE   (1 << 8)
#define EE_TIMER_OVFE   (1 << 9)
#define EE_TIMER_EQUF   (1 << 10)
#define EE_TIMER_OVFF   (1 << 11)

#define EE_INTC_STAT    0x1000f000
#define EE_INTC_MASK    0x1000f010
#define INTC_VBLANK_START 2
#define INTC_VBLANK_END 3
#define EE_SIF_MSCOM    0x1000f200
#define EE_SIF_SMCOM    0x1000f210
#define EE_SIF_MSFLAG   0x1000f220
#define EE_SIF_SMFLAG   0x1000f230
#define EE_SIF_CTRL     0x1000f240
#define EE_SIF_BD6      0x1000f260
#define SMFLAG_IOP_UP   0x70000
#define SIF_SIFINIT     0x10000
#define SIF_CMDINIT     0x20000
#define SIF_BOOTEND     0x40000
#define SIF_CTRL_EE     0xf0000102
#define SIF_CTRL_IOP    0xf0000002
#define SIF_BD6_RESET   0x1d000060

#define EE_SPEED_BASE   0x14000000
#define EE_IOP_RAM_BASE 0x1c000000
#define IOP_RAM_SIZE    0x200000
#define EE_DEV9_BASE    0x1f801460
#define EE_OHCI_BASE    0x1f801600
#define DEV9_1462       0x02
#define DEV9_REV        0x0e
#define SPEED_REV_1     0x02
#define SPEED_REV_3     0x04
#define SPEED_REV_8     0x0e
#define SPEED_REG_20    0x20
#define SPEED_INTR_STAT 0x28
#define SPEED_INTR_MASK 0x2a
#define SPEED_ATA_DATA  0x40
#define SPEED_ATA_NSECTOR 0x44
#define SPEED_ATA_SECTOR 0x46
#define SPEED_ATA_LCYL  0x48
#define SPEED_ATA_HCYL  0x4a
#define SPEED_ATA_DEVICE 0x4c
#define SPEED_ATA_STATUS 0x4e  /* the command register on writes */
#define ATA_READ_SECTORS 0x20
#define ATA_CHECK_POWER 0xe5   /* a command without data */
#define OHCI_REVISION   0x10
#define OHCI_CONTROL    0x04
#define OHCI_INTR_STATUS 0x0c
#define OHCI_INTR_ENABLE 0x10
#define OHCI_HCCA       0x18
#define OHCI_OPERATIONAL 0x80
#define OHCI_INTR_SF    (1 << 2)
#define EE_IOP_INTC     0x1f801070
#define EE_IOP_SSBUS    0x1f801000
#define EE_IOP_SSBUS2   0x1f801400
#define EE_IOP_ICFG     0x1f801450
#define IOP_SSBUS_REGS  9
#define ICFG_SBUS_IRQ   BIT(1)
#define INTC_SBUS       1
#define EE_IOP_RCNT     0x1f801100
#define EE_IOP_RCNT2    0x1f801480
#define RCNT_COUNT      0x0
#define RCNT_COUNT_HI   0x2
#define RCNT_MODE       0x4
#define RCNT_TARGET     0x8
#define RCNT_TARGET_HI  0xa
#define RCNT_GATE       BIT(0)
#define RCNT_GATE_MODE1 BIT(1)
#define RCNT_ZRET       BIT(3)
#define RCNT_TGT_IRQ    BIT(4)
#define RCNT_OVF_IRQ    BIT(5)
#define RCNT_REPEAT     BIT(6)
#define RCNT_TOGGLE     BIT(7)
#define RCNT_EXT        BIT(8)
#define RCNT_DIV8       BIT(9)
#define RCNT_IRQ_EN     BIT(10)
#define RCNT_TGT_FLAG   BIT(11)
#define RCNT_OVF_FLAG   BIT(12)
#define RCNT_PRESCALE(n) ((n) << 13)
#define IOP_INTC_STAT   0x0
#define IOP_INTC_MASK   0x4
#define IOP_INTC_CTRL   0x8
#define IOP_INTC_LINES  0x03ffffff
#define IOP_INTC_VBLANK_START 0
#define IOP_INTC_VBLANK_END 11
#define IOP_INTC_DMA    3
#define IOP_INTC_DEV9   13
#define IOP_INTC_USB    22
#define CAUSE_IP2       0x400

/* The IOP DMA banks, which the EE reaches at the same addresses. */
#define EE_IOP_DMA1     0x1f801080
#define EE_IOP_DMA2     0x1f801500
#define IOP_DMA_MADR    0x0
#define IOP_DMA_BCR     0x4
#define IOP_DMA_CHCR    0x8
#define IOP_DMA_TADR    0xc
#define IOP_DMA_DPCR    0x70
#define IOP_DMA_DICR    0x74
#define IOP_DMA_DMACEN  0x78
#define IOP_DMA_DMACINTEN 0x7c
#define IOP_DMA_DPCR_RESET 0x07777777
#define IOP_DMA_CHCR_FROM_RAM 0x00000001
#define IOP_DMA_CHCR_TAG 0x00000100
#define IOP_DMA_CHCR_START 0x01000000
#define IOP_DICR_FORCE  BIT(15)
#define IOP_DICR_MASTER BIT(23)
#define IOP_DICR_IRQ    BIT(31)
#define IOP_DMA_CH(bank, i) ((bank) + (i) * 0x10)
#define IOP_DPCR_EN(i)  (8u << ((i) * 4))
#define IOP_DICR_MASK(i) BIT(16 + (i))
#define IOP_DICR_FLAG(i) BIT(24 + (i))
#define IOP_DMA_SIF0    2   /* channel 9 */
#define IOP_DMA_SIF1    3   /* channel 10 */
#define IOP_TAG_END     0x80000000
#define EE_DMAC_SIF0    0x1000c000
#define EE_DMAC_SIF1    0x1000c400
#define EE_D_STAT_SIF0  BIT(5)
#define EE_D_STAT_SIF1  BIT(6)
#define EE_DMA_TAG_RET  (6u << 28)

#define EE_SIO_BASE     0x1000f100
#define EE_SIO_ISR      (EE_SIO_BASE + 0x30)
#define EE_SIO_FCR      (EE_SIO_BASE + 0x40)
#define EE_SIO_TXFIFO   (EE_SIO_BASE + 0x80)
#define EE_SIO_RXFIFO   (EE_SIO_BASE + 0xc0)
#define EE_SIO_FCR_RFRST 0x02

#define EE_MCH_RICM     0x1000f430
#define EE_MCH_DRD      0x1000f440

/* An MCH serial command: RDRAM register, operation and device */
#define MCH_RICM(sa, sop, sdev) ((sa) << 16 | (sop) << 6 | (sdev))
#define MCH_RICM_BUSY   0x80000000
#define MCH_DRD_SRP     (1 << 7)
#define MCH_SA_INIT     0x21
#define MCH_SA_CNFGA    0x23
#define MCH_SA_CNFGB    0x24
#define MCH_SA_DEVID    0x40
#define MCH_SOP_SRD     0
#define MCH_SOP_INIT    1
#define MCH_INIT_ACK    0x1f

#define EE_DMAC_TO_SPR  0x1000d400
#define EE_DMAC_VIF1    0x10009000
#define EE_DMAC_GIF     0x1000a000
#define EE_DMAC_CTRL    0x1000e000
#define EE_DMAC_STAT    0x1000e010
#define EE_DMAC_PCR     0x1000e020
#define EE_DMAC_ENABLER 0x1000f520
#define EE_DMAC_ENABLEW 0x1000f590
#define EE_DMA_CHCR_CHAIN (1u << 2)
#define EE_DMA_CHCR_TIE (1u << 7)
#define EE_DMA_CHCR_STR (1u << 8)
#define EE_DMA_TAG_CNT  (1u << 28)
#define EE_DMA_TAG_NEXT (2u << 28)
#define EE_DMA_TAG_REF  (3u << 28)
#define EE_DMA_TAG_CALL (5u << 28)
#define EE_DMA_TAG_RET  (6u << 28)
#define EE_DMA_TAG_END  (7u << 28)
#define EE_DMA_TAG_IRQ  (1u << 31)

#define EE_DVE_BASE     0x1a000000
#define DVE_CMD         0x00
#define DVE_ADDR        0x02
#define DVE_UNK04       0x04
#define DVE_STAT        0x06
#define DVE_UNK08       0x08
#define DVE_POWER       0x0a
#define DVE_DATA0       0x10
#define DVE_DATA1       0x12
#define DVE_CMD_START   0x80
#define DVE_STAT_NACK   (1 << 0)
#define DVE_STAT_DONE   (1 << 1)
#define DVE_ADDR_WRITE  0x42
#define DVE_ADDR_READ   0x43
#define DVE_REG_ID      0x7e

#define EE_CDVD         0x1f402000
#define CDVD_NCMD       0x04
#define CDVD_NREADY     0x05
#define CDVD_NPARAM     0x05
#define CDVD_ERROR      0x06
#define CDVD_INTR_STAT  0x08
#define CDVD_STATUS     0x0a
#define CDVD_STICKY     0x0b
#define CDVD_TYPE       0x0f
#define CDVD_SCMD       0x16
#define CDVD_SREADY     0x17
#define CDVD_SPARAM     0x17
#define CDVD_SDATA      0x18
#define CDVD_READY      0x4c
#define CDVD_PAUSE      0x0a
#define CDVD_TRAY_OPEN  0x01
#define CDVD_STICKY_RESET 0x1b
#define CDVD_SREADY_EMPTY 0x40
#define CDVD_IRQ_DONE   BIT(0)
#define CDVD_IRQ_EJECT  BIT(3)
#define CDVD_NVM_SIZE   1024
#define IOP_INTC_CDVD   2

#define EE_SIO2         0x1f808200
#define SIO2_SEND3(n)   (EE_SIO2 + (n) * 4)
#define SIO2_SEND1(n)   (EE_SIO2 + 0x40 + (n) * 8)
#define SIO2_SEND2(n)   (EE_SIO2 + 0x44 + (n) * 8)
#define SIO2_DATAIN     (EE_SIO2 + 0x60)
#define SIO2_DATAOUT    (EE_SIO2 + 0x64)
#define SIO2_CTRL       (EE_SIO2 + 0x68)
#define SIO2_RECV1      (EE_SIO2 + 0x6c)
#define SIO2_RECV2      (EE_SIO2 + 0x70)
#define SIO2_RECV3      (EE_SIO2 + 0x74)
#define SIO2_FIFO_TX    (EE_SIO2 + 0x78)
#define SIO2_FIFO_RX    (EE_SIO2 + 0x7c)
#define SIO2_ISTAT      (EE_SIO2 + 0x80)
#define SIO2_CMD(len, port) ((len) << 8 | (port))
#define SIO2_CTRL_RESET 0x3bc
#define SIO2_CTRL_START 0x3bd
#define SIO2_NO_PAD     0x1d100
#define SIO2_PORT2_PAD  0x2d100
#define SIO2_BOTH_PADS  0x3d200
#define IOP_INTC_SIO2   17
#define IOP_DMA_SIO2IN  4   /* channel 11 */
#define IOP_DMA_SIO2OUT 5   /* channel 12 */
#define IOP_DMA_SLICE   0x01000200

#define EE_SPU2         0x1f900000
#define SPU2_CORE(c)    (EE_SPU2 + (c) * 0x400)
#define SPU2_PITCH(v)   ((v) * 0x10 + 0x4)
#define SPU2_VMIXL      0x188
#define SPU2_VMIXER     0x194
#define SPU2_MMIX       0x198
#define SPU2_ATTR       0x19a
#define SPU2_IRQA       0x19c
#define SPU2_KON        0x1a0
#define SPU2_KOFF       0x1a4
#define SPU2_TSA        0x1a8
#define SPU2_DATA       0x1ac
#define SPU2_ADMAS      0x1b0
#define SPU2_SSA(v)     (0x1c0 + (v) * 0xc)
#define SPU2_ESA        0x2e0
#define SPU2_EEA        0x33c
#define SPU2_ENDX       0x340
#define SPU2_STATX      0x344
#define SPU2_COMMON(c)  (EE_SPU2 + 0x760 + (c) * 0x28)
#define SPU2_AVOLL      0x08
#define SPU2_BVOLR      0x0e
#define SPU2_MVOLXL     0x10
#define SPU2_MVOLXR     0x12
#define SPU2_SPDIF_OUT  (EE_SPU2 + 0x7c0)
#define SPU2_IRQINFO    (EE_SPU2 + 0x7c2)
#define SPU2_ATTR_DMA   0x20
#define SPU2_ATTR_IRQ   0x40
#define SPU2_READY      0x80
#define SPU2_BUSY       0x400
#define IOP_INTC_SPU2   9
#define IOP_DMA_SPU1    4   /* channel 4 */
#define IOP_DMA_SPU2    0   /* channel 7 */

#define GIF_CTRL        0x10003000
#define GIF_MODE        0x10003010
#define GIF_STAT        0x10003020
#define VIF0_REGS       0x10003800
#define VIF1_REGS       0x10003c00
#define VIF1_STAT       0x10003c00
#define VIF1_FBRST      0x10003c10
#define VIF1_R0         0x10003d00
#define VIF0_FIFO       0x10004000
#define VIF1_FIFO       0x10005000
#define GIF_FIFO        0x10006000
#define EE_DMAC_VIF0    0x10008000
#define EE_DMAC_CHCR    0x00
#define EE_DMAC_MADR    0x10
#define EE_DMAC_QWC     0x20
#define EE_DMAC_TADR    0x30
#define EE_DMAC_CHCR_TTE 0x040
#define VIF_STAT        0x00
#define VIF_FBRST       0x10
#define VIF_ERR         0x20
#define VIF_MARK        0x30
#define VIF_CYCLE       0x40
#define VIF_ITOPS       0x90
#define VIF_BASE        0xa0
#define VIF_OFST        0xb0
#define VIF_ITOP        0xd0
#define VIF_STAT_MRK    (1 << 6)
#define VIF_STAT_INT    (1 << 11)
#define EE_INTC_VIF0    (1u << 4)
#define VU0_MICRO       0x11000000
#define VU0_DATA        0x11004000
#define VU1_MICRO       0x11008000
#define VU1_DATA        0x1100c000
#define EE_VECTOR       0x00000180
#define COP2_RESULT     0x00200000
#define COP2_INPUT      0x00210000
#define COP2_DONE       (COP2_RESULT + 0xa8)
#define COP2_FAULTS     (COP2_RESULT + 0xc0)
#define COP2_FAULT      0x48590800 /* cfc2 t9, $vi1 */
#define COP2_NFAULTS    5
#define COP2_TIMEOUT_US (5 * G_USEC_PER_SEC)
#define CAUSE_CE_EXC    0x3000007c
#define CAUSE_CPU_CE2   (2 << 28 | 11 << 2)

#define F_0_5           0x3f000000
#define F_1_0           0x3f800000
#define F_1_5           0x3fc00000
#define F_2_0           0x40000000
#define F_2_5           0x40200000
#define F_3_0           0x40400000
#define F_3_5           0x40600000
#define F_4_0           0x40800000
#define F_4_5           0x40900000
#define GS_PMODE        0x12000000
#define GS_SMODE2       0x12000020
#define GS_DISPFB2      0x12000090
#define GS_DISPLAY2     0x120000a0
#define GS_CSR          0x12001000
#define GS_SIGLBLID     0x12001080

#define ROM0_BASE       0x1fc00000
#define ROM1_BASE       0x1e000000
#define ROM2_BASE       0x1e400000
#define RESET_PC        "pc=0xffffffffbfc00000"
#define KERNEL_PC       "pc=0xffffffff80100000"

#define ROM_SIZE        0x400000
/*
 * The lite BIOS that starts an ELF kernel, and its header.
 * Keep in sync with pc-bios/ps2-lite-bios/lite-bios.h and hw/mips/ps2.c.
 */
#define LITE_BIOS_SIZE  0x8000
#define LITE_BIOS_RESET 0x401a7800  /* mfc0 k0, $15 */
#define LITE_BIOS_MAGIC 0x4c325350  /* "PS2L" */
#define LITE_BIOS_HDR   0x40
#define LITE_BIOS_ENTRY 0x48
#define LITE_BIOS_IOP   0x2000
#define LITE_BIOS_FREE  0x1000      /* unused, between the EE and IOP code */
#define LITE_BIOS_GO    0x100
#define LITE_BIOS_COUNT 0x104
#define LITE_BIOS_RAM   0x200000    /* the IOP kernel runs from IOP RAM */
#define BIOS_TEST_SIZE  0x1000
#define ROMDIR_OFFSET   0x40
#define BIOS_RESET_CODE 0x3c1a8000

/* b . ; nop */
static const uint32_t kernel_code[] = { 0x1000ffff, 0x00000000 };

/*
 * A BIOS whose reset code sends the IOP (PRId 0x1f) to 0xbfc02000 and the
 * EE to 0xbfc00800.  Each CPU stores its PRId at 0x100 of its RAM; the IOP
 * also stores Status, then takes the vblank start interrupt and stores
 * Cause, I_STAT, EPC and Status at 0x108.
 */
#define PRID_BIOS_SIZE  0x4000
#define PRID_RESULT     0x100
#define PRID_DONE       (PRID_RESULT + 0x14)
#define PRID_TIMEOUT_US (10 * 1000 * 1000)
#define PRID_IOP_LOOP   0xbfc02038

static const uint32_t prid_reset[] = {
    0x401a7800, /* mfc0 k0, $15 */
    0x00000000, /* nop */
    0x2f5a0100, /* sltiu k0, k0, 0x100 */
    0x134001fc, /* beqz k0, ee */
    0x00000000, /* nop */
    0x100007fa, /* b iop */
    0x00000000, /* nop */
};

/* The IOP exception vector with BEV set, at 0xbfc00180 */
static const uint32_t prid_handler[] = {
    0x3c1ba000, /* lui k1, 0xa000 */
    0x401a6800, /* mfc0 k0, $13 */
    0x00000000, /* nop */
    0xaf7a0108, /* sw k0, 0x108(k1) */
    0x3c1abf80, /* lui k0, 0xbf80 */
    0x8f5a1070, /* lw k0, 0x1070(k0) */
    0x00000000, /* nop */
    0xaf7a010c, /* sw k0, 0x10c(k1) */
    0x401a7000, /* mfc0 k0, $14 */
    0x00000000, /* nop */
    0xaf7a0110, /* sw k0, 0x110(k1) */
    0x401a6000, /* mfc0 k0, $12 */
    0x00000000, /* nop */
    0xaf7a0114, /* sw k0, 0x114(k1) */
    0x1000ffff, /* 1: b 1b */
    0x00000000, /* nop */
};

/* At 0xbfc00800 */
static const uint32_t prid_ee[] = {
    0x3c10a000, /* lui s0, 0xa000 */
    0x40087800, /* mfc0 t0, $15 */
    0x00000000, /* nop */
    0xae080100, /* sw t0, 0x100(s0) */
    0x1000ffff, /* 1: b 1b */
    0x00000000, /* nop */
};

/* At 0xbfc02000: enable the vblank start interrupt and IM2 */
static const uint32_t prid_iop[] = {
    0x3c10a000, /* lui s0, 0xa000 */
    0x40087800, /* mfc0 t0, $15 */
    0x00000000, /* nop */
    0xae080100, /* sw t0, 0x100(s0) */
    0x40086000, /* mfc0 t0, $12 */
    0x00000000, /* nop */
    0xae080104, /* sw t0, 0x104(s0) */
    0x3c11bf80, /* lui s1, 0xbf80 */
    0x24080001, /* li t0, 1 */
    0xae281074, /* sw t0, 0x1074(s1) */
    0xae281078, /* sw t0, 0x1078(s1) */
    0x3c080040, /* lui t0, 0x0040 */
    0x35080401, /* ori t0, t0, 0x0401 */
    0x40886000, /* mtc0 t0, $12 */
    0x1000ffff, /* loop: b loop */
    0x00000000, /* nop */
};

/*
 * IOP code for the PRId split BIOS that checks the IOP side of the SIF.
 * Results at 0x200 of IOP RAM; 0x220 is set after the first stage, which
 * waits for CMDINIT; the second stage waits for BOOTEND.
 */
#define SIF_RESULT      0x200
#define SIF_STAGE1_DONE (SIF_RESULT + 0x20)
#define SIF_STAGE2_CTRL (SIF_RESULT + 0x24)
#define SIF_MSCOM_VALUE 0xcafe0000
#define SIF_SMCOM_VALUE 0x12345678

static const uint32_t sif_iop[] = {
    0x3c10a000, /* lui s0, 0xa000 */
    0x3c11bd00, /* lui s1, 0xbd00 */
    0x8e280060, /* lw t0, 0x60(s1) */
    0x00000000, /* nop */
    0xae080200, /* sw t0, 0x200(s0) */
    0x8e280040, /* lw t0, 0x40(s1) */
    0x00000000, /* nop */
    0xae080204, /* sw t0, 0x204(s0) */
    0x3c090002, /* lui t1, 2 */
    0x8e280020, /* 1: lw t0, 0x20(s1) */
    0x00000000, /* nop */
    0x01094024, /* and t0, t0, t1 */
    0x1100fffc, /* beqz t0, 1b */
    0x00000000, /* nop */
    0x8e280000, /* lw t0, 0x00(s1) */
    0x00000000, /* nop */
    0xae080208, /* sw t0, 0x208(s0) */
    0xae290020, /* sw t1, 0x20(s1) */
    0x8e280020, /* lw t0, 0x20(s1) */
    0x00000000, /* nop */
    0xae08020c, /* sw t0, 0x20c(s0) */
    0xae300000, /* sw s0, 0x00(s1) */
    0x24080020, /* li t0, 0x20 */
    0xae280040, /* sw t0, 0x40(s1) */
    0x8e280040, /* lw t0, 0x40(s1) */
    0x00000000, /* nop */
    0xae080210, /* sw t0, 0x210(s0) */
    0x24080030, /* li t0, 0x30 */
    0xae280040, /* sw t0, 0x40(s1) */
    0x8e280040, /* lw t0, 0x40(s1) */
    0x00000000, /* nop */
    0xae080214, /* sw t0, 0x214(s0) */
    0x24080010, /* li t0, 0x10 */
    0xae280040, /* sw t0, 0x40(s1) */
    0x8e280040, /* lw t0, 0x40(s1) */
    0x00000000, /* nop */
    0xae080218, /* sw t0, 0x218(s0) */
    0xae300060, /* sw s0, 0x60(s1) */
    0x8e280010, /* lw t0, 0x10(s1) */
    0x00000000, /* nop */
    0xae08021c, /* sw t0, 0x21c(s0) */
    0x3c081234, /* lui t0, 0x1234 */
    0x35085678, /* ori t0, t0, 0x5678 */
    0xae280010, /* sw t0, 0x10(s1) */
    0x3c080001, /* lui t0, 1 */
    0xae280030, /* sw t0, 0x30(s1) */
    0x3c080006, /* lui t0, 6 */
    0xae280030, /* sw t0, 0x30(s1) */
    0x24080001, /* li t0, 1 */
    0xae080220, /* sw t0, 0x220(s0) */
    0x3c090004, /* lui t1, 4 */
    0x8e280020, /* 2: lw t0, 0x20(s1) */
    0x00000000, /* nop */
    0x01094024, /* and t0, t0, t1 */
    0x1100fffc, /* beqz t0, 2b */
    0x00000000, /* nop */
    0x8e280040, /* lw t0, 0x40(s1) */
    0x00000000, /* nop */
    0xae080224, /* sw t0, 0x224(s0) */
    0x1000ffff, /* 3: b 3b */
    0x00000000, /* nop */
};

static void unlink_tmp(gpointer p)
{
    unlink(p);
    g_free(p);
}

static char *write_tmp(const void *buf, size_t len)
{
    char *path;
    int fd;

    fd = g_file_open_tmp("ps2-kernel-XXXXXX", &path, NULL);
    g_assert(fd >= 0);
    g_assert(write(fd, buf, len) == len);
    close(fd);
    g_test_queue_destroy(unlink_tmp, g_strdup(path));
    return path;
}

/* Write a 32-bit little-endian ELF that loads code at KSEG0_KERNEL. */
static char *make_kernel_entry(const uint32_t *code, size_t n, uint32_t entry)
{
    struct {
        Elf32_Ehdr ehdr;
        Elf32_Phdr phdr;
    } QEMU_PACKED *elf;
    size_t size = sizeof(*elf) + n * sizeof(uint32_t);
    g_autofree uint8_t *image = g_malloc0(size);
    uint8_t *p = image + sizeof(*elf);

    elf = (void *)image;
    memcpy(elf->ehdr.e_ident, ELFMAG, SELFMAG);
    elf->ehdr.e_ident[EI_CLASS] = ELFCLASS32;
    elf->ehdr.e_ident[EI_DATA] = ELFDATA2LSB;
    elf->ehdr.e_ident[EI_VERSION] = EV_CURRENT;
    elf->ehdr.e_type = cpu_to_le16(ET_EXEC);
    elf->ehdr.e_machine = cpu_to_le16(EM_MIPS);
    elf->ehdr.e_version = cpu_to_le32(EV_CURRENT);
    elf->ehdr.e_entry = cpu_to_le32(entry);
    elf->ehdr.e_phoff = cpu_to_le32(sizeof(Elf32_Ehdr));
    elf->ehdr.e_ehsize = cpu_to_le16(sizeof(Elf32_Ehdr));
    elf->ehdr.e_phentsize = cpu_to_le16(sizeof(Elf32_Phdr));
    elf->ehdr.e_phnum = cpu_to_le16(1);
    elf->phdr.p_type = cpu_to_le32(PT_LOAD);
    elf->phdr.p_offset = cpu_to_le32(sizeof(*elf));
    elf->phdr.p_vaddr = cpu_to_le32(KSEG0_KERNEL);
    elf->phdr.p_paddr = cpu_to_le32(KSEG0_KERNEL);
    elf->phdr.p_filesz = cpu_to_le32(n * sizeof(uint32_t));
    elf->phdr.p_memsz = cpu_to_le32(n * sizeof(uint32_t));
    elf->phdr.p_flags = cpu_to_le32(PF_R | PF_X);
    for (int i = 0; i < n; i++) {
        stl_le_p(p + i * sizeof(uint32_t), code[i]);
    }

    return write_tmp(image, size);
}

static char *make_kernel(const uint32_t *code, size_t n)
{
    return make_kernel_entry(code, n, KSEG0_KERNEL);
}

static char *make_elf64_header(void)
{
    Elf64_Ehdr ehdr = { 0 };

    memcpy(ehdr.e_ident, ELFMAG, SELFMAG);
    ehdr.e_ident[EI_CLASS] = ELFCLASS64;
    ehdr.e_ident[EI_DATA] = ELFDATA2LSB;
    ehdr.e_ident[EI_VERSION] = EV_CURRENT;
    ehdr.e_type = cpu_to_le16(ET_EXEC);
    ehdr.e_machine = cpu_to_le16(EM_MIPS);
    ehdr.e_version = cpu_to_le32(EV_CURRENT);
    ehdr.e_entry = cpu_to_le64(0xffffffff80100000ULL);
    return write_tmp(&ehdr, sizeof(ehdr));
}

/*
 * Add a ROMDIR to a BIOS image after its reset code: entries of 10-byte
 * names and 16-bit and 32-bit sizes.  Without ROMVER it is not a BIOS.
 */
static void add_romdir(uint8_t *image, bool romver)
{
    static const char *const files[] = { "RESET", "ROMDIR", "EXTINFO",
                                         "ROMVER" };

    for (int i = 0; i < ARRAY_SIZE(files) - !romver; i++) {
        uint8_t *e = image + ROMDIR_OFFSET + i * 16;

        memcpy(e, files[i], strlen(files[i]));
        stl_le_p(e + 12, i ? 0x10 : ROMDIR_OFFSET);
    }
}

static char *make_bios(bool romver, size_t size)
{
    g_autofree uint8_t *image = g_malloc0(size);

    stl_le_p(image, BIOS_RESET_CODE);
    add_romdir(image, romver);
    return write_tmp(image, size);
}

static void assert_reset_pc(QTestState *qts)
{
    g_autofree char *regs = qtest_hmp(qts, "info registers");

    g_assert_nonnull(strstr(regs, RESET_PC));
}

/* CPU 0 is the EE, CPU 1 the IOP. */
static uint64_t cpu_pc(QTestState *qts, int cpu)
{
    g_autofree char *regs = qtest_hmp(qts, "info registers %d", cpu);
    const char *pc = strstr(regs, "pc=0x");
    const char *end;
    uint64_t value;

    g_assert_nonnull(pc);
    g_assert_cmpint(qemu_strtou64(pc + strlen("pc="), &end, 16, &value), ==,
                    0);
    return value;
}

/* QEMU has read the -kernel file once it runs. */
static void put_words(uint8_t *p, const uint32_t *w, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        stl_le_p(p + i * 4, w[i]);
    }
}

static char *make_prid_bios(const uint32_t *iop, size_t n)
{
    g_autofree uint8_t *image = g_malloc0(PRID_BIOS_SIZE);

    put_words(image, prid_reset, ARRAY_SIZE(prid_reset));
    put_words(image + 0x180, prid_handler, ARRAY_SIZE(prid_handler));
    put_words(image + 0x800, prid_ee, ARRAY_SIZE(prid_ee));
    put_words(image + 0x2000, iop, n);
    add_romdir(image, true);
    return write_tmp(image, PRID_BIOS_SIZE);
}

static uint32_t cpu_cause(QTestState *qts, int cpu)
{
    g_autofree char *regs = qtest_hmp(qts, "info registers %d", cpu);
    const char *cause = strstr(regs, "Cause   0x");
    const char *end;
    unsigned long value;

    g_assert_nonnull(cause);
    g_assert_cmpint(qemu_strtoul(cause + strlen("Cause   "), &end, 16,
                                 &value), ==, 0);
    return value;
}

static QTestState *ps2_boot_args(char *kernel, const char *args)
{
    QTestState *qts = qtest_initf("%s -M ps2 -kernel %s", args, kernel);

    unlink(kernel);
    g_free(kernel);
    return qts;
}

static QTestState *ps2_boot(char *kernel)
{
    return ps2_boot_args(kernel, "");
}

static QTestState *ps2_start(void)
{
    return ps2_boot(make_kernel(kernel_code, ARRAY_SIZE(kernel_code)));
}

/* The EE, IOP and R5900 address spaces, as "info mtree" prints them. */
static const char *const ps2_mtree[] = {
    "0000000000000000-0000000001ffffff (prio 0, ram): ps2.ram",
    "0000000010000000-0000000010001fff (prio 0, i/o): ps2-timer",
    "0000000010002000-0000000010002fff (prio -1000, i/o): ps2.ipu",
    "0000000010003000-00000000100030ff (prio 0, i/o): ps2-gs-gif",
    "0000000010003800-0000000010003bff (prio 0, i/o): ps2.vif0",
    "0000000010003c00-0000000010003fff (prio 0, i/o): ps2.vif1",
    "0000000010004000-0000000010004fff (prio 0, i/o): ps2.vif0-fifo",
    "0000000010005000-0000000010005fff (prio 0, i/o): ps2.vif1-fifo",
    "0000000010006000-0000000010006fff (prio 0, i/o): ps2-gs-gif-fifo",
    "0000000010007000-0000000010007fff (prio -1000, i/o): ps2.ipu-fifo",
    "0000000010008000-000000001000e0ff (prio 0, i/o): ps2-dmac",
    "000000001000e000-000000001000efff (prio -1000, i/o): ps2.dmac-ctrl",
    "000000001000f000-000000001000f01f (prio 0, i/o): ps2-intc",
    "000000001000f100-000000001000f1ff (prio 0, i/o): ps2-sio",
    "000000001000f200-000000001000f2ff (prio 0, i/o): ps2-sif",
    "000000001000f430-000000001000f44f (prio 0, i/o): ps2-mch",
    "000000001000f500-000000001000f5ff (prio 0, i/o): ps2-dmac-enable",
    "000000001000f000-000000001000ffff (prio -1000, i/o): ps2.ee-sysregs",
    "0000000011000000-0000000011003fff (prio 0, i/o): ps2.vu0-micro-window",
    "0000000011000000-0000000011000fff (prio 0, ram): ps2.vu0-micro",
    "0000000011003000-0000000011003fff (prio 0, ram): "
        "alias ps2.vu0-micro-mirror3 @ps2.vu0-micro "
        "0000000000000000-0000000000000fff",
    "0000000011004000-0000000011007fff (prio 0, i/o): ps2.vu0-data-window",
    "0000000011004000-0000000011004fff (prio 0, ram): ps2.vu0-data",
    "0000000011007000-0000000011007fff (prio 0, ram): "
        "alias ps2.vu0-data-mirror3 @ps2.vu0-data "
        "0000000000000000-0000000000000fff",
    "0000000011008000-000000001100bfff (prio 0, ram): ps2.vu1-micro",
    "000000001100c000-000000001100ffff (prio 0, ram): ps2.vu1-data",
    "0000000012000000-0000000013ffffff (prio 0, i/o): ps2-gs",
    "0000000014000000-000000001400ffff (prio 0, container): "
        "alias ps2.sbus-speed @ps2.iop 0000000010000000-000000001000ffff",
    "000000001a000000-000000001a00001f (prio 0, i/o): ps2-dve",
    "000000001a000000-000000001a00ffff (prio -1000, i/o): ps2.dve",
    "000000001c000000-000000001c7fffff (prio 0, container): "
        "alias ps2.sbus-iop-ram @ps2.iop 0000000000000000-00000000007fffff",
    "000000001e000000-000000001e3fffff (prio 0, rom): ps2.rom1",
    "000000001e400000-000000001e7fffff (prio 0, rom): ps2.rom2",
    "000000001f000000-000000001f9fffff (prio 0, container): "
        "alias ps2.sbus-iop-io @ps2.iop 000000001f000000-000000001f9fffff",
    "000000001fc00000-000000001fffffff (prio 0, rom): ps2.rom0",

    "0000000000000000-00000000ffffffff (prio 0, container): ps2.iop",
    "0000000000000000-00000000001fffff (prio 0, ram): ps2.iop-ram",
    "0000000000600000-00000000007fffff (prio 0, ram): "
        "alias ps2.iop-ram-mirror3 @ps2.iop-ram",
    "0000000010000000-000000001000ffff (prio 0, i/o): ps2-speed",
    "0000000010000040-000000001000004f (prio 1, container): "
        "alias ps2.ata-cmd @ide-mmio.1 0000000000000000-000000000000000f",
    "000000001000005c-000000001000005f (prio 2, i/o): ide-mmio.2",
    "0000000016000000-00000000161fffff (prio -1000, i/o): ps2.dev9-exp",
    "000000001d000000-000000001d0000ff (prio 0, i/o): ps2-sif-iop",
    "000000001e000000-000000001e3fffff (prio 0, rom): "
        "alias ps2.iop-rom1 @ps2.rom1",
    "000000001e400000-000000001e7fffff (prio 0, rom): "
        "alias ps2.iop-rom2 @ps2.rom2",
    "000000001f000000-000000001f00ffff (prio -1000, i/o): ps2.iop-exp1",
    "000000001f402000-000000001f4020ff (prio 0, i/o): ps2-cdvd",
    "000000001f800000-000000001f8003ff (prio -1000, i/o): ps2.iop-scratchpad",
    "000000001f801000-000000001f801023 (prio 0, i/o): ps2-iop-ssbus",
    "000000001f801000-000000001f801fff (prio -1001, i/o): ps2.iop-hw",
    "000000001f801040-000000001f80105f (prio -1000, i/o): ps2.iop-sio",
    "000000001f801070-000000001f80107f (prio 0, i/o): ps2-iop-intc",
    "000000001f801080-000000001f8010ff (prio 0, i/o): ps2-iop-dma1",
    "000000001f801100-000000001f80112f (prio 0, i/o): ps2-iop-rcnt",
    "000000001f801400-000000001f801423 (prio 0, i/o): ps2-iop-ssbus2",
    "000000001f801450-000000001f801453 (prio 0, i/o): ps2-iop-icfg",
    "000000001f801460-000000001f80147f (prio 0, i/o): ps2-dev9",
    "000000001f801480-000000001f8014af (prio 0, i/o): ps2-iop-rcnt2",
    "000000001f8014c0-000000001f8014cf (prio -1000, i/o): ps2.iop-rtc",
    "000000001f801500-000000001f80157f (prio 0, i/o): ps2-iop-dma2",
    "000000001f801600-000000001f8016ff (prio 0, i/o): ohci",
    "000000001f802000-000000001f802fff (prio -1001, i/o): ps2.iop-hw2",
    "000000001f803000-000000001f803fff (prio -1001, i/o): ps2.iop-hw3",
    "000000001f808000-000000001f808fff (prio -1001, i/o): ps2.iop-hw8",
    "000000001f808200-000000001f8082ff (prio 0, i/o): ps2-sio2",
    "000000001f808400-000000001f8085ff (prio -1000, i/o): ps2.ilink",
    "000000001f900000-000000001f9007ff (prio 0, i/o): ps2-spu2",
    "000000001f900800-000000001f900fff (prio -1000, i/o): ps2.spu2-ext",
    "000000001fc00000-000000001fffffff (prio 0, rom): "
        "alias ps2.iop-rom0 @ps2.rom0",
    "00000000fffe0000-00000000fffe01ff (prio -1000, i/o): ps2.iop-cachectl",
};

static void test_memory_map(void)
{
    QTestState *qts = ps2_start();
    g_autofree char *mtree = qtest_hmp(qts, "info mtree");

    for (int i = 0; i < ARRAY_SIZE(ps2_mtree); i++) {
        if (!strstr(mtree, ps2_mtree[i])) {
            g_test_message("missing from info mtree: %s", ps2_mtree[i]);
            g_test_fail();
        }
    }
    /* Unmodeled windows have names: no catch-all over the I/O space. */
    g_assert_null(strstr(mtree, ": ps2.io\r"));
    g_assert_null(strstr(mtree, ": ps2.io\n"));
    qtest_quit(qts);
}

/* Find a file of a ROM through its ROMDIR, as Linux does. */
static const uint8_t *rom_file(const uint8_t *rom, size_t size,
                               const char *name, uint32_t *file_size)
{
    const uint8_t *dir = memmem(rom, size, "RESET", sizeof("RESET"));
    uint32_t offset = 0;

    g_assert_nonnull(dir);
    /* RESET, the file at offset 0, ends where ROMDIR starts. */
    g_assert_cmpuint(ROUND_UP(ldl_le_p(dir + 12), 16), ==, dir - rom);
    for (const uint8_t *e = dir;; e += 16) {
        g_assert_cmpuint(e + 16 - rom, <=, size);
        if (!e[0]) {
            break;
        }
        if (!strcmp((const char *)e, name)) {
            *file_size = ldl_le_p(e + 12);
            g_assert_cmpuint(offset + *file_size, <=, size);
            return rom + offset;
        }
        offset += ROUND_UP(ldl_le_p(e + 12), 16);
    }
    return NULL;
}

/* The version of a library that an IRX object exports in .text, or 0 */
static uint32_t irx_export(const uint8_t *irx, const char *lib)
{
    const uint8_t *shdr = irx + ldl_le_p(irx + 0x20);
    const uint8_t *strtab = irx + ldl_le_p(shdr + 3 * 40 + 16);

    g_assert(!memcmp(irx, ELFMAG, SELFMAG));
    g_assert_cmphex(lduw_le_p(irx + 0x10), ==, 0xff80);
    g_assert_cmphex(ldl_le_p(shdr + 40 + 4), ==, 0x70000080);
    g_assert_cmpstr((const char *)strtab + ldl_le_p(shdr + 2 * 40), ==,
                    ".text");
    for (uint32_t i = 0; i < ldl_le_p(shdr + 2 * 40 + 20); i += 4) {
        const uint8_t *p = irx + ldl_le_p(shdr + 2 * 40 + 16) + i;

        if (ldl_le_p(p) == 0x41c00000 && !strncmp((const char *)p + 12, lib,
                                                  8)) {
            return ldl_le_p(p + 8);
        }
    }
    return 0;
}

static void test_rom(void)
{
    QTestState *qts = ps2_start();
    static const struct {
        const char *name;
        uint32_t version;
    } libs[] = {
        { "loadcore", 0x0101 }, { "intrman", 0x0102 }, { "sifman", 0x0101 },
        { "sifcmd", 0x0101 }, { "thbase", 0x0101 }, { "thsemap", 0x0101 },
    };
    uint8_t rom[LITE_BIOS_SIZE];
    const uint8_t *file;
    uint32_t size;

    /* The kernel is in RAM; ROM0 holds the lite BIOS and its entry. */
    g_assert_cmphex(qtest_readl(qts, RAM_KERNEL), ==, kernel_code[0]);
    g_assert_cmphex(qtest_readl(qts, ROM0_BASE), ==, LITE_BIOS_RESET);
    g_assert_cmphex(qtest_readl(qts, ROM0_BASE + LITE_BIOS_HDR), ==,
                    LITE_BIOS_MAGIC);
    g_assert_cmphex(qtest_readl(qts, ROM0_BASE + LITE_BIOS_ENTRY), ==,
                    KSEG0_KERNEL);
    qtest_writel(qts, ROM0_BASE, 0);
    g_assert_cmphex(qtest_readl(qts, ROM0_BASE), ==, LITE_BIOS_RESET);

    /* Its ROMDIR has the files that Linux reads. */
    qtest_memread(qts, ROM0_BASE, rom, sizeof(rom));
    file = rom_file(rom, sizeof(rom), "ROMDIR", &size);
    g_assert_nonnull(file);
    g_assert_cmpuint(size % 16, ==, 0);
    g_assert(buffer_is_zero(file + size - 16, 16));
    g_assert_null(rom_file(rom, sizeof(rom), "OSDSYS", &size));
    file = rom_file(rom, sizeof(rom), "ROMVER", &size);
    g_assert_nonnull(file);
    g_assert_cmpstr((const char *)file, ==, "0230EC20040614\n");
    g_assert_nonnull(rom_file(rom, sizeof(rom), "EXTINFO", &size));
    file = rom_file(rom, sizeof(rom), "IOPKERN", &size);
    g_assert_nonnull(file);
    for (int i = 0; i < ARRAY_SIZE(libs); i++) {
        g_assert_cmphex(irx_export(file, libs[i].name), ==, libs[i].version);
    }
    g_assert_cmphex(irx_export(file, "sysclib"), ==, 0);
    file = rom_file(rom, sizeof(rom), "ADDDRV", &size);
    g_assert_nonnull(file);
    g_assert_cmphex(irx_export(file, "loadcore"), ==, 0);

    /* Without a DVD player or font ROM image, ROM1 and ROM2 are empty. */
    g_assert_cmphex(qtest_readl(qts, ROM1_BASE), ==, 0);
    g_assert_cmphex(qtest_readl(qts, ROM2_BASE), ==, 0);
    qtest_quit(qts);
}

static void test_intc(void)
{
    QTestState *qts = ps2_start();

    g_assert_cmphex(qtest_readl(qts, EE_INTC_STAT), ==, 0);
    g_assert_cmphex(qtest_readl(qts, EE_INTC_MASK), ==, 0);

    /* INTC_MASK is write-1-to-toggle and restricted to 16 bits. */
    qtest_writel(qts, EE_INTC_MASK, 0xffff0205);
    g_assert_cmphex(qtest_readl(qts, EE_INTC_MASK), ==, 0x0205);
    qtest_writel(qts, EE_INTC_MASK, 0x0003);
    g_assert_cmphex(qtest_readl(qts, EE_INTC_MASK), ==, 0x0206);

    /* Reset clears INTC_MASK and INTC_STAT. */
    qtest_system_reset(qts);
    g_assert_cmphex(qtest_readl(qts, EE_INTC_STAT), ==, 0);
    g_assert_cmphex(qtest_readl(qts, EE_INTC_MASK), ==, 0);
    qtest_quit(qts);
}

static void test_irq(void)
{
    QTestState *qts = ps2_start();

    for (int i = 0; i < 4; i++) {
        uint64_t base = EE_TIMER_BASE + i * EE_TIMER_STRIDE;

        qtest_writel(qts, base + EE_TIMER_COMP, 0x10);
        qtest_writel(qts, base + EE_TIMER_MODE,
                     EE_TIMER_CUE | EE_TIMER_CMPE);
        qtest_clock_step(qts, 1000);
        g_assert_cmphex(qtest_readl(qts, EE_INTC_STAT), ==, 1u << (9 + i));
        g_assert_cmphex(qtest_readl(qts, base + EE_TIMER_MODE) & EE_TIMER_EQUF,
                        ==, EE_TIMER_EQUF);
        /* Flag already set: a second match does not pulse INTC again. */
        qtest_writel(qts, EE_INTC_STAT, 1u << (9 + i));
        qtest_writel(qts, base + EE_TIMER_COUNT, 0);
        qtest_clock_step(qts, 1000);
        g_assert_cmphex(qtest_readl(qts, EE_INTC_STAT), ==, 0);
        /* Write-1-to-clear EQUF and stop timer. */
        qtest_writel(qts, base + EE_TIMER_MODE, EE_TIMER_EQUF);
        g_assert_cmphex(qtest_readl(qts, base + EE_TIMER_MODE) & EE_TIMER_EQUF,
                        ==, 0);
    }

    /* ZRET returns to zero at COMP. */
    qtest_writel(qts, EE_TIMER_BASE + EE_TIMER_COUNT, 0);
    qtest_writel(qts, EE_TIMER_BASE + EE_TIMER_COMP, 0x10);
    qtest_writel(qts, EE_TIMER_BASE + EE_TIMER_MODE,
                 EE_TIMER_ZRET | EE_TIMER_CUE | EE_TIMER_CMPE);
    /* 16 bus ticks at 147.456 MHz is ~108.5 ns; 150 ns crosses COMP once. */
    qtest_clock_step(qts, 150);
    g_assert_cmpuint(qtest_readl(qts, EE_TIMER_BASE + EE_TIMER_COUNT), <, 0x10);
    g_assert_cmphex(qtest_readl(qts, EE_INTC_STAT), ==, 1u << 9);
    qtest_writel(qts, EE_INTC_STAT, 1u << 9);
    qtest_writel(qts, EE_TIMER_BASE + EE_TIMER_MODE, EE_TIMER_EQUF);

    /* Overflow interrupt from 0xfffe. */
    qtest_writel(qts, EE_TIMER_BASE + EE_TIMER_COUNT, 0xfffe);
    qtest_writel(qts, EE_TIMER_BASE + EE_TIMER_MODE,
                 EE_TIMER_CUE | EE_TIMER_OVFE);
    qtest_clock_step(qts, 1000);
    g_assert_cmphex(qtest_readl(qts, EE_INTC_STAT), ==, 1u << 9);
    g_assert_cmphex(qtest_readl(qts, EE_TIMER_BASE + EE_TIMER_MODE) &
                    EE_TIMER_OVFF, ==, EE_TIMER_OVFF);
    qtest_writel(qts, EE_INTC_STAT, 1u << 9);
    qtest_writel(qts, EE_TIMER_BASE + EE_TIMER_MODE, EE_TIMER_OVFF);

    /* Prescaler CLKS=1 (/16): 1000 ns is ~9 ticks. */
    qtest_writel(qts, EE_TIMER_BASE + EE_TIMER_COUNT, 0);
    qtest_writel(qts, EE_TIMER_BASE + EE_TIMER_MODE, 1 | EE_TIMER_CUE);
    qtest_clock_step(qts, 1000);
    g_assert_cmpuint(qtest_readl(qts, EE_TIMER_BASE + EE_TIMER_COUNT), ==, 9);

    /* Prescaler CLKS=2 (/256): 10000 ns is ~5 ticks. */
    qtest_writel(qts, EE_TIMER_BASE + EE_TIMER_COUNT, 0);
    qtest_writel(qts, EE_TIMER_BASE + EE_TIMER_MODE, 2 | EE_TIMER_CUE);
    qtest_clock_step(qts, 10000);
    g_assert_cmpuint(qtest_readl(qts, EE_TIMER_BASE + EE_TIMER_COUNT), ==, 5);
    qtest_writel(qts, EE_TIMER_BASE + EE_TIMER_MODE, 0);

    /* Prescaler CLKS=3 (HBLANK, 15734 Hz): 1 ms is ~15 ticks. */
    qtest_writel(qts, EE_TIMER_BASE + EE_TIMER_COUNT, 0);
    qtest_writel(qts, EE_TIMER_BASE + EE_TIMER_MODE, 3 | EE_TIMER_CUE);
    qtest_clock_step(qts, 1000000);
    g_assert_cmpuint(qtest_readl(qts, EE_TIMER_BASE + EE_TIMER_COUNT), ==, 15);
    qtest_writel(qts, EE_TIMER_BASE + EE_TIMER_MODE, 0);

    /* HOLD exists only on T0 and T1. */
    qtest_writel(qts, EE_TIMER_BASE + EE_TIMER_HOLD, 0x1234);
    g_assert_cmphex(qtest_readl(qts, EE_TIMER_BASE + EE_TIMER_HOLD), ==,
                    0x1234);
    qtest_writel(qts, EE_TIMER_BASE + 2 * EE_TIMER_STRIDE + EE_TIMER_HOLD,
                 0x5678);
    g_assert_cmphex(qtest_readl(qts, EE_TIMER_BASE + 2 * EE_TIMER_STRIDE +
                                EE_TIMER_HOLD), ==, 0);

    qtest_quit(qts);
}

static void test_sio(void)
{
    g_autofree char *dir = g_dir_make_tmp("ps2-sio-XXXXXX", NULL);
    g_autofree char *sock = g_build_filename(dir, "sio.sock", NULL);
    g_autofree char *args = g_strdup_printf(
        "-chardev socket,id=sio0,path=%s,server=on,wait=off "
        "-serial chardev:sio0", sock);
    QTestState *qts = ps2_boot_args(make_kernel(kernel_code,
                                                ARRAY_SIZE(kernel_code)),
                                    args);
    struct sockaddr_un un = { .sun_family = AF_UNIX };
    char tx[2] = { 0 };
    const char rx[] = "xyz";
    int fd;

    g_assert_nonnull(dir);
    g_assert_cmpuint(strlen(sock), <, sizeof(un.sun_path));
    g_strlcpy(un.sun_path, sock, sizeof(un.sun_path));
    fd = socket(AF_UNIX, SOCK_STREAM, 0);
    g_assert_cmpint(fd, >=, 0);
    g_assert_cmpint(connect(fd, (struct sockaddr *)&un, sizeof(un)), ==, 0);

    /* TXFIFO sends the lowest byte immediately. */
    qtest_writel(qts, EE_SIO_TXFIFO, 0x12345641);
    qtest_writeb(qts, EE_SIO_TXFIFO, 'B');
    g_assert_cmpint(recv(fd, tx, 2, MSG_WAITALL), ==, 2);
    g_assert_cmpint(tx[0], ==, 'A');
    g_assert_cmpint(tx[1], ==, 'B');

    /* Receive bytes, verify ISR count, pop one, then flush with RFRST. */
    g_assert_cmpint(send(fd, rx, 3, 0), ==, 3);
    for (int i = 0; i < 100 && (qtest_readl(qts, EE_SIO_ISR) >> 8) < 3; i++) {
        g_usleep(1000);
        qtest_clock_step(qts, 1000);
    }
    g_assert_cmphex(qtest_readl(qts, EE_SIO_ISR), ==, 3u << 8);
    g_assert_cmpint(qtest_readb(qts, EE_SIO_RXFIFO), ==, 'x');
    g_assert_cmphex(qtest_readl(qts, EE_SIO_ISR), ==, 2u << 8);
    qtest_writel(qts, EE_SIO_FCR, EE_SIO_FCR_RFRST);
    g_assert_cmphex(qtest_readl(qts, EE_SIO_ISR), ==, 0);

    close(fd);
    unlink(sock);
    rmdir(dir);
    qtest_quit(qts);
}

static uint32_t mch_read(QTestState *qts, uint32_t ricm)
{
    qtest_writel(qts, EE_MCH_RICM, ricm);
    return qtest_readl(qts, EE_MCH_DRD);
}

static void mch_assert_init_acks(QTestState *qts)
{
    uint32_t ricm = MCH_RICM(MCH_SA_INIT, MCH_SOP_SRD, 0);

    /* Both RDRAM devices answer INIT once, then nothing answers. */
    g_assert_cmphex(mch_read(qts, ricm), ==, MCH_INIT_ACK);
    g_assert_cmphex(qtest_readl(qts, EE_MCH_DRD), ==, MCH_INIT_ACK);
    g_assert_cmphex(qtest_readl(qts, EE_MCH_DRD), ==, 0);
    g_assert_cmphex(qtest_readl(qts, EE_MCH_DRD), ==, 0);
}

static void test_mch(void)
{
    QTestState *qts = ps2_start();
    uint32_t init = MCH_RICM(MCH_SA_INIT, MCH_SOP_INIT, 0);

    mch_assert_init_acks(qts);
    /* Only the INIT operation restarts the count, not a read of INIT. */
    g_assert_cmphex(mch_read(qts, MCH_RICM(MCH_SA_INIT, MCH_SOP_SRD, 0)), ==,
                    0);

    /* INIT restarts the count only while the SIO repeater bit is clear. */
    qtest_writel(qts, EE_MCH_DRD, MCH_DRD_SRP);
    qtest_writel(qts, EE_MCH_RICM, init);
    g_assert_cmphex(mch_read(qts, MCH_RICM(MCH_SA_INIT, MCH_SOP_SRD, 0)), ==,
                    0);
    qtest_writel(qts, EE_MCH_DRD, 0x85f);
    qtest_writel(qts, EE_MCH_RICM, init | MCH_RICM_BUSY);
    mch_assert_init_acks(qts);

    /* RICM reads 0; the command still selects what DRD returns. */
    qtest_writel(qts, EE_MCH_RICM, init);
    qtest_writel(qts, EE_MCH_RICM, 0xb021f01f);
    g_assert_cmphex(qtest_readl(qts, EE_MCH_RICM), ==, 0);
    g_assert_cmphex(qtest_readl(qts, EE_MCH_DRD), ==, MCH_INIT_ACK);

    /* Narrow accesses and the holes between the registers do nothing. */
    g_assert_cmphex(qtest_readw(qts, EE_MCH_DRD), ==, 0);
    g_assert_cmphex(qtest_readl(qts, EE_MCH_RICM + 4), ==, 0);
    g_assert_cmphex(qtest_readl(qts, EE_MCH_DRD + 4), ==, 0);
    g_assert_cmphex(qtest_readl(qts, EE_MCH_DRD), ==, MCH_INIT_ACK);
    g_assert_cmphex(qtest_readl(qts, EE_MCH_DRD), ==, 0);

    g_assert_cmphex(mch_read(qts, MCH_RICM(MCH_SA_CNFGA, MCH_SOP_SRD, 0)), ==,
                    0x0d0d);
    g_assert_cmphex(mch_read(qts, MCH_RICM(MCH_SA_CNFGB, MCH_SOP_SRD, 0)), ==,
                    0x0090);
    g_assert_cmphex(mch_read(qts, MCH_RICM_BUSY |
                             MCH_RICM(MCH_SA_DEVID, MCH_SOP_SRD, 0x15)), ==,
                    0x15);
    g_assert_cmphex(mch_read(qts,
                             MCH_RICM(MCH_SA_DEVID, MCH_SOP_SRD, 0x3f)), ==,
                    0x1f);

    /* Other operations and other RDRAM registers read 0. */
    g_assert_cmphex(mch_read(qts, MCH_RICM(MCH_SA_CNFGA, MCH_SOP_INIT, 0)), ==,
                    0);
    g_assert_cmphex(mch_read(qts, MCH_RICM(MCH_SA_DEVID, 2, 0x15)), ==, 0);
    g_assert_cmphex(mch_read(qts, MCH_RICM(0x22, MCH_SOP_SRD, 0)), ==, 0);

    /* Reset clears the count and DRD. */
    qtest_writel(qts, EE_MCH_DRD, MCH_DRD_SRP);
    qtest_system_reset(qts);
    mch_assert_init_acks(qts);
    qtest_writel(qts, EE_MCH_RICM, init);
    mch_assert_init_acks(qts);
    qtest_quit(qts);
}

static void write_qw(QTestState *qts, uint64_t addr, uint32_t w0, uint32_t w1)
{
    qtest_writel(qts, addr, w0);
    qtest_writel(qts, addr + 4, w1);
    qtest_writel(qts, addr + 8, 0);
    qtest_writel(qts, addr + 12, 0);
}

static void test_dmac(void)
{
    QTestState *qts = ps2_start();

    g_assert_cmphex(qtest_readl(qts, EE_DMAC_ENABLER), ==, 0x1201);
    qtest_writel(qts, EE_DMAC_ENABLEW, 0x1200);
    g_assert_cmphex(qtest_readl(qts, EE_DMAC_ENABLER), ==, 0x1200);
    g_assert_cmphex(qtest_readl(qts, EE_DMAC_ENABLEW), ==, 0x1200);

    /* Enable DMAC and run a source chain: CALL -> REF -> CNT -> RET -> END. */
    qtest_writel(qts, EE_DMAC_CTRL, 1);
    qtest_writel(qts, EE_DMAC_PCR, 1u << 9);
    write_qw(qts, 0x200000, EE_DMA_TAG_CALL | 0, 0x200100);
    write_qw(qts, 0x200010, EE_DMA_TAG_END | 1, 0);
    write_qw(qts, 0x200100, EE_DMA_TAG_REF | 1, 0x200200);
    write_qw(qts, 0x200110, EE_DMA_TAG_CNT | 1, 0);
    write_qw(qts, 0x200130, EE_DMA_TAG_RET | 0, 0);

    qtest_writel(qts, EE_DMAC_TO_SPR + 0x30, 0x200000);
    qtest_writel(qts, EE_DMAC_TO_SPR + 0x20, 0);
    qtest_writel(qts, EE_DMAC_TO_SPR, EE_DMA_CHCR_CHAIN | EE_DMA_CHCR_STR);
    g_assert_cmphex(qtest_readl(qts, EE_DMAC_TO_SPR) & EE_DMA_CHCR_STR, ==, 0);
    g_assert_cmphex(qtest_readl(qts, EE_DMAC_TO_SPR) & (3u << 4), ==, 0);
    g_assert_cmphex(qtest_readl(qts, EE_DMAC_STAT), ==, 1u << 9);
    /* D_STAT W1C for status bits and W1T for mask bits. */
    qtest_writel(qts, EE_DMAC_STAT, (1u << 9) | (1u << 25));
    g_assert_cmphex(qtest_readl(qts, EE_DMAC_STAT), ==, 1u << 25);
    qtest_writel(qts, EE_DMAC_STAT, 1u << 25);
    g_assert_cmphex(qtest_readl(qts, EE_DMAC_STAT), ==, 0);

    /* TIE ends a chain on a tag with the IRQ bit set. */
    write_qw(qts, 0x200000, EE_DMA_TAG_IRQ | EE_DMA_TAG_NEXT | 0, 0x200400);
    qtest_writel(qts, EE_DMAC_TO_SPR + 0x30, 0x200000);
    qtest_writel(qts, EE_DMAC_TO_SPR,
                 EE_DMA_CHCR_CHAIN | EE_DMA_CHCR_TIE | EE_DMA_CHCR_STR);
    g_assert_cmphex(qtest_readl(qts, EE_DMAC_TO_SPR) & EE_DMA_CHCR_STR, ==, 0);
    g_assert_cmphex(qtest_readl(qts, EE_DMAC_TO_SPR + 0x30), ==, 0x200400);
    qtest_writel(qts, EE_DMAC_STAT, 1u << 9);

    /* CALL stack overflow raises BEIS and clears CHCR.STR. */
    write_qw(qts, 0x200300, EE_DMA_TAG_CALL | 0, 0x200310);
    write_qw(qts, 0x200310, EE_DMA_TAG_CALL | 0, 0x200320);
    write_qw(qts, 0x200320, EE_DMA_TAG_CALL | 0, 0x200330);
    qtest_writel(qts, EE_DMAC_TO_SPR + 0x30, 0x200300);
    qtest_writel(qts, EE_DMAC_TO_SPR, EE_DMA_CHCR_CHAIN | EE_DMA_CHCR_STR);
    g_assert_cmphex(qtest_readl(qts, EE_DMAC_TO_SPR) & EE_DMA_CHCR_STR, ==, 0);
    g_assert_cmphex(qtest_readl(qts, EE_DMAC_STAT) & (1u << 15), ==, 1u << 15);
    qtest_quit(qts);
}

static uint16_t dve_readw(QTestState *qts, uint32_t reg)
{
    return qtest_readw(qts, EE_DVE_BASE + reg);
}

static void dve_writew(QTestState *qts, uint32_t reg, uint16_t val)
{
    qtest_writew(qts, EE_DVE_BASE + reg, val);
}

/* Start a transfer the way the BIOS does and return STAT. */
static uint16_t dve_xfer(QTestState *qts, uint16_t addr, unsigned count)
{
    dve_writew(qts, DVE_STAT, DVE_STAT_NACK | DVE_STAT_DONE);
    dve_writew(qts, DVE_ADDR, addr);
    dve_writew(qts, DVE_CMD, DVE_CMD_START | count);
    return dve_readw(qts, DVE_STAT);
}

static void dve_write_reg(QTestState *qts, uint16_t reg, uint16_t val)
{
    dve_writew(qts, DVE_DATA0, reg);
    dve_writew(qts, DVE_DATA1, val);
    g_assert_cmphex(dve_xfer(qts, DVE_ADDR_WRITE, 2), ==, DVE_STAT_DONE);
}

static uint16_t dve_read_reg(QTestState *qts, uint16_t reg)
{
    dve_writew(qts, DVE_DATA0, reg);
    g_assert_cmphex(dve_xfer(qts, DVE_ADDR_WRITE, 1), ==, DVE_STAT_DONE);
    g_assert_cmphex(dve_xfer(qts, DVE_ADDR_READ, 1), ==, DVE_STAT_DONE);
    return dve_readw(qts, DVE_DATA0);
}

static void test_dve(void)
{
    QTestState *qts = ps2_start();

    /* Reset: the DVE is powered and its registers read 0. */
    g_assert_cmphex(dve_readw(qts, DVE_POWER), ==, 1);
    g_assert_cmphex(dve_readw(qts, DVE_STAT), ==, 0);
    g_assert_cmphex(dve_readw(qts, DVE_CMD), ==, 0);
    g_assert_cmphex(dve_read_reg(qts, DVE_REG_ID), ==, 0);

    /* START is not cleared; any STAT write clears NACK and DONE. */
    g_assert_cmphex(dve_readw(qts, DVE_CMD), ==, DVE_CMD_START | 1);
    g_assert_cmphex(dve_readw(qts, DVE_STAT), ==, DVE_STAT_DONE);
    dve_writew(qts, DVE_STAT, 0xfffc);
    g_assert_cmphex(dve_readw(qts, DVE_STAT), ==, 0);
    g_assert_cmphex(dve_xfer(qts, 0x40, 1), ==,
                    DVE_STAT_NACK | DVE_STAT_DONE);
    dve_writew(qts, DVE_STAT, 0);
    g_assert_cmphex(dve_readw(qts, DVE_STAT), ==, 0);

    /* A CMD write without START does nothing. */
    dve_writew(qts, DVE_ADDR, DVE_ADDR_READ);
    dve_writew(qts, DVE_CMD, 1);
    g_assert_cmphex(dve_readw(qts, DVE_STAT), ==, 0);

    /* Write, then read back; only the low byte of DATA is used. */
    dve_write_reg(qts, 0x55, 0x1a5);
    g_assert_cmphex(dve_read_reg(qts, 0x55), ==, 0xa5);
    g_assert_cmphex(dve_read_reg(qts, 0x56), ==, 0);
    g_assert_cmphex(dve_read_reg(qts, 0x155), ==, 0xa5);

    /* Other byte counts complete without moving data or the index. */
    dve_writew(qts, DVE_DATA0, 0x1234);
    g_assert_cmphex(dve_xfer(qts, DVE_ADDR_READ, 2), ==, DVE_STAT_DONE);
    g_assert_cmphex(dve_readw(qts, DVE_DATA0), ==, 0x1234);
    dve_writew(qts, DVE_DATA0, 0x56);
    dve_writew(qts, DVE_DATA1, 0x77);
    g_assert_cmphex(dve_xfer(qts, DVE_ADDR_WRITE, 3), ==, DVE_STAT_DONE);
    g_assert_cmphex(dve_xfer(qts, DVE_ADDR_WRITE, 0), ==, DVE_STAT_DONE);
    g_assert_cmphex(dve_xfer(qts, DVE_ADDR_READ, 1), ==, DVE_STAT_DONE);
    g_assert_cmphex(dve_readw(qts, DVE_DATA0), ==, 0xa5);
    g_assert_cmphex(dve_read_reg(qts, 0x56), ==, 0);

    /* Other bus addresses are not acknowledged. */
    dve_writew(qts, DVE_DATA0, 0x55);
    g_assert_cmphex(dve_xfer(qts, 0x40, 1), ==,
                    DVE_STAT_NACK | DVE_STAT_DONE);
    g_assert_cmphex(dve_xfer(qts, 0x41, 1), ==,
                    DVE_STAT_NACK | DVE_STAT_DONE);
    g_assert_cmphex(dve_readw(qts, DVE_DATA0), ==, 0x55);

    /* Transfers fail while the DVE is powered off. */
    dve_writew(qts, DVE_POWER, 0);
    dve_writew(qts, DVE_DATA0, 0x55);
    dve_writew(qts, DVE_DATA1, 0x11);
    g_assert_cmphex(dve_xfer(qts, DVE_ADDR_WRITE, 2), ==,
                    DVE_STAT_NACK | DVE_STAT_DONE);
    g_assert_cmphex(dve_xfer(qts, DVE_ADDR_READ, 1), ==,
                    DVE_STAT_NACK | DVE_STAT_DONE);
    g_assert_cmphex(dve_readw(qts, DVE_DATA0), ==, 0x55);
    dve_writew(qts, DVE_POWER, 1);
    g_assert_cmphex(dve_read_reg(qts, 0x55), ==, 0xa5);

    /* The two unknown registers are stored. */
    dve_writew(qts, DVE_UNK04, 1);
    dve_writew(qts, DVE_UNK08, 3);
    g_assert_cmphex(dve_readw(qts, DVE_UNK04), ==, 1);
    g_assert_cmphex(dve_readw(qts, DVE_UNK08), ==, 3);
    for (int i = 2; i < 8; i++) {
        dve_writew(qts, DVE_DATA0 + 2 * i, 0xbe00 + i);
    }
    for (int i = 2; i < 8; i++) {
        g_assert_cmphex(dve_readw(qts, DVE_DATA0 + 2 * i), ==, 0xbe00 + i);
    }

    /* Only 16-bit accesses are valid. */
    qtest_writeb(qts, EE_DVE_BASE + DVE_UNK04, 0xff);
    g_assert_cmphex(dve_readw(qts, DVE_UNK04), ==, 1);
    g_assert_cmphex(qtest_readb(qts, EE_DVE_BASE + DVE_POWER), ==, 0);

    /* Reset clears the port and the DVE registers and powers it on. */
    dve_writew(qts, DVE_POWER, 0);
    qtest_system_reset(qts);
    g_assert_cmphex(dve_readw(qts, DVE_POWER), ==, 1);
    g_assert_cmphex(dve_readw(qts, DVE_UNK04), ==, 0);
    g_assert_cmphex(dve_readw(qts, DVE_STAT), ==, 0);
    g_assert_cmphex(dve_read_reg(qts, 0x55), ==, 0);
    qtest_quit(qts);
}

static void gif_fifo_qword(QTestState *qts, const uint64_t qw[2])
{
    qtest_writeq(qts, GIF_FIFO, qw[0]);
    qtest_writeq(qts, GIF_FIFO + 8, qw[1]);
}

static void gif_tag_ad(uint64_t qw[2], uint32_t nloop, bool eop)
{
    qw[0] = nloop | ((uint64_t)eop << 15) | (1ULL << 60);
    qw[1] = 0x0e;
}

static void gif_fifo_ad(QTestState *qts, uint32_t reg, uint64_t val)
{
    uint64_t qw[2];

    gif_tag_ad(qw, 1, true);
    gif_fifo_qword(qts, qw);
    qw[0] = val;
    qw[1] = reg;
    gif_fifo_qword(qts, qw);
}

static void test_gs_gif(void)
{
    QTestState *qts = ps2_start();
    uint64_t qw[2];

    /* PSE pauses PATH3 DMA until cleared; GIF_STAT reports PSE and FQC. */
    gif_tag_ad(qw, 1, true);
    qtest_writeq(qts, 0x200000, qw[0]);
    qtest_writeq(qts, 0x200008, qw[1]);
    qtest_writeq(qts, 0x200010, 0);
    qtest_writeq(qts, 0x200018, 0x61); /* FINISH */
    qtest_writel(qts, GIF_CTRL, 1 << 3);
    qtest_writel(qts, EE_DMAC_CTRL, 1);
    qtest_writel(qts, EE_DMAC_GIF + 0x10, 0x200000);
    qtest_writel(qts, EE_DMAC_GIF + 0x20, 2);
    qtest_writel(qts, EE_DMAC_GIF, EE_DMA_CHCR_STR);
    g_assert_cmphex(qtest_readl(qts, GIF_STAT) & ((1 << 3) | (0x1f << 24)), ==,
                    (1 << 3) | (2 << 24));
    g_assert_cmphex(qtest_readq(qts, GS_CSR) & 2, ==, 0);
    qtest_writel(qts, GIF_CTRL, 0);
    g_assert_cmphex(qtest_readq(qts, GS_CSR) & 2, ==, 2);
    qtest_writeq(qts, GS_CSR, 2);

    /* M3R masks PATH3 until cleared. */
    qtest_writel(qts, GIF_MODE, 1);
    qtest_writel(qts, EE_DMAC_GIF + 0x10, 0x200000);
    qtest_writel(qts, EE_DMAC_GIF + 0x20, 2);
    qtest_writel(qts, EE_DMAC_GIF, EE_DMA_CHCR_STR);
    g_assert_cmphex(qtest_readl(qts, GIF_STAT) & 1, ==, 1);
    g_assert_cmphex(qtest_readq(qts, GS_CSR) & 2, ==, 0);
    qtest_writel(qts, GIF_MODE, 0);
    g_assert_cmphex(qtest_readq(qts, GS_CSR) & 2, ==, 2);
    qtest_writeq(qts, GS_CSR, 2);

    /* Consecutive SIGNAL events queue the second until W1C. */
    gif_fifo_ad(qts, 0x60, 0x11ULL | (0xffffffffULL << 32));
    gif_fifo_ad(qts, 0x60, 0x22ULL | (0xffffffffULL << 32));
    gif_fifo_ad(qts, 0x61, 0);
    g_assert_cmphex(qtest_readq(qts, GS_CSR) & 3, ==, 3);
    g_assert_cmphex(qtest_readq(qts, GS_SIGLBLID) & 0xffffffffULL, ==, 0x11);
    qtest_writeq(qts, GS_CSR, 1);
    g_assert_cmphex(qtest_readq(qts, GS_CSR) & 3, ==, 3);
    g_assert_cmphex(qtest_readq(qts, GS_SIGLBLID) & 0xffffffffULL, ==, 0x22);
    qtest_writeq(qts, GS_CSR, 3);
    g_assert_cmphex(qtest_readq(qts, GS_CSR) & 3, ==, 0);
    qtest_quit(qts);
}

static void wait_migrate_done(QTestState *qts)
{
    gint64 end = g_get_monotonic_time() + 10 * G_USEC_PER_SEC;

    for (;;) {
        QDict *rsp = qtest_qmp(qts, "{ 'execute': 'query-migrate' }");
        QDict *ret = qdict_get_qdict(rsp, "return");
        const char *status = qdict_get_str(ret, "status");

        if (g_str_equal(status, "completed")) {
            qobject_unref(rsp);
            return;
        }
        g_assert_cmpstr(status, !=, "failed");
        qobject_unref(rsp);
        g_assert_cmpint(g_get_monotonic_time(), <=, end);
        g_usleep(10 * 1000);
    }
}

static void test_gs_migrate_idle(void)
{
    g_autofree char *dir = g_dir_make_tmp("ps2-mig-XXXXXX", NULL);
    g_autofree char *mig = g_build_filename(dir, "state", NULL);
    g_autofree char *src_k = make_kernel(kernel_code, ARRAY_SIZE(kernel_code));
    g_autofree char *dst_k = g_strdup(src_k);
    g_autofree char *uri = g_strdup_printf("exec:cat > %s", mig);
    g_autofree char *in_uri = g_strdup_printf("exec:cat %s", mig);
    g_autofree char *in_args = g_strdup_printf("-incoming '%s'", in_uri);
    QTestState *src, *dst;

    /* Migrate before any GIFtag has arrived (gif_nreg == 0). */
    src = qtest_initf("-M ps2 -kernel %s", src_k);
    qtest_qmp_assert_success(src, "{ 'execute': 'migrate', "
                             "'arguments': { 'uri': %s } }", uri);
    wait_migrate_done(src);
    qtest_quit(src);

    dst = qtest_initf("-M ps2 -kernel %s %s", dst_k, in_args);
    wait_migrate_done(dst);
    gif_fifo_ad(dst, 0x61, 0);
    g_assert_cmphex(qtest_readq(dst, GS_CSR) & 2, ==, 2);
    qtest_quit(dst);

    unlink(src_k);
    unlink(mig);
    rmdir(dir);
}

static uint32_t gs_events(QTestState *qts)
{
    uint32_t csr = qtest_readl(qts, GS_CSR);

    qtest_writel(qts, GS_CSR, 3);
    return csr & 3;
}

/* Put qwords into VU1 data memory at addr through VIF1 UNPACK V4-32. */
static void vu1_unpack(QTestState *qts, uint32_t addr, const uint64_t *qw,
                       int n)
{
    qtest_writel(qts, VIF1_FIFO, 0x01000101);   /* STCYCL 1, 1 */
    qtest_writel(qts, VIF1_FIFO, 0x6c000000 | n << 16 | addr);
    for (int i = 0; i < n * 2; i++) {
        qtest_writel(qts, VIF1_FIFO, qw[i]);
        qtest_writel(qts, VIF1_FIFO, qw[i] >> 32);
    }
}

/* Run XGKICK of the VU1 data address addr from a VU1 micro program. */
static void vu1_xgkick(QTestState *qts, uint32_t addr)
{
    const uint32_t prog[] = {
        0x10010000 | addr, 0x000002ff,  /* iaddiu vi01, vi00, addr; nop */
        0x80000efc, 0x400002ff,         /* xgkick vi01; nop[E] */
        0x8000033c, 0x000002ff,         /* nop; nop */
    };

    qtest_writel(qts, VIF1_FIFO, 0x4a000000 | 3 << 16);    /* MPG 3, 0 */
    for (int i = 0; i < ARRAY_SIZE(prog); i++) {
        qtest_writel(qts, VIF1_FIFO, prog[i]);
    }
    qtest_writel(qts, VIF1_FIFO, 0x14000000);   /* MSCAL 0 */
}

static void test_gif(void)
{
    QTestState *qts = ps2_start();
    uint64_t qw[6];

    /* XGKICK wraps at the end of VU1 data memory (PATH1). */
    gif_tag_ad(qw, 1, true);
    vu1_unpack(qts, 1023, qw, 1);
    qw[0] = 0;
    qw[1] = 0x61; /* FINISH */
    vu1_unpack(qts, 0, qw, 1);
    vu1_xgkick(qts, 1023);
    g_assert_cmphex(gs_events(qts), ==, 2);

    /* 1023 qwords go; 1024 take all of VU1 memory and are dropped. */
    vu1_unpack(qts, 1022, qw, 1);
    gif_tag_ad(qw, 1022, true);
    vu1_unpack(qts, 0, qw, 1);
    vu1_xgkick(qts, 0);
    g_assert_cmphex(gs_events(qts), ==, 2);
    gif_tag_ad(qw, 1023, true);
    vu1_unpack(qts, 0, qw, 1);
    vu1_xgkick(qts, 0);
    g_assert_cmphex(gs_events(qts), ==, 0);

    /* MSKPATH3 pauses PATH3 while DIRECT (PATH2) still delivers. */
    qtest_writel(qts, VIF1_FIFO, 0x06008000); /* MSKPATH3 1 */
    g_assert_cmphex(qtest_readl(qts, GIF_STAT) & 2, ==, 2);
    gif_fifo_ad(qts, 0x61, 0);
    g_assert_cmphex(qtest_readl(qts, GS_CSR) & 2, ==, 0);
    qtest_writel(qts, VIF1_FIFO, 0x50000002); /* DIRECT 2 qwords */
    gif_tag_ad(qw, 1, true);
    qw[2] = 0;
    qw[3] = 0x60; /* SIGNAL */
    for (int i = 0; i < 4; i++) {
        qtest_writel(qts, VIF1_FIFO, qw[i]);
        qtest_writel(qts, VIF1_FIFO, qw[i] >> 32);
    }
    g_assert_cmphex(gs_events(qts), ==, 1);
    qtest_writel(qts, VIF1_FIFO, 0x06000000); /* MSKPATH3 0 */
    g_assert_cmphex(gs_events(qts), ==, 2);
    qtest_quit(qts);
}

#define VU_T3(row, col, ft, fs, ftf, fsf) \
    ((0x40u << 25) | ((ftf) << 23) | ((fsf) << 21) | ((ft) << 16) | \
     ((fs) << 11) | ((row) << 6) | 0x3cu | (col))

static void test_vif1_vu1(void)
{
    QTestState *qts = ps2_start();
    const uint32_t vu_prog[] = {
        /* 0: DIV vf0.x / vf0.x (0/0 -> +Fmax, STATUS.I + IS) */
        VU_T3(0x0e, 0, 0, 0, 0, 0), 0x000002ff,
        /* 1: WAITQ */
        VU_T3(0x0e, 3, 0, 0, 0, 0), 0x000002ff,
        /* 2: FSAND vi1, 0xfff; ADDq vf2.x, vf0.x, Q */
        (0x16u << 25) | (1u << 16) | 0xfff,
        (8u << 21) | (2u << 6) | 0x20u,
        /* 3: ISW.x vi1, 0(vi0) ; SQ.x vf2, 1(vi0) */
        (0x05u << 25) | (8u << 21) | (1u << 16), 0x000002ff,
        /* 4: SQ.x vf2, 1(vi0) */
        (0x01u << 25) | (8u << 21) | (2u << 11) | 1u, 0x000002ff,
        /* 5: ERCPR vf0.x (0 -> 0) ; WAITP ; MFP.x vf3 ; SQ.x vf3, 2(vi0) */
        VU_T3(0x1e, 2, 0, 0, 0, 0), 0x000002ff,
        VU_T3(0x1e, 3, 0, 0, 0, 0), 0x000002ff,
        VU_T3(0x19, 0, 3, 0, 0, 0) | (8u << 21), 0x000002ff,
        (0x01u << 25) | (8u << 21) | (3u << 11) | 2u, 0x000002ff,
        /* 9: ESQRT vf1.x (-1.0 -> -1.0) ; WAITP ; MFP.x vf4 ; SQ.x vf4, 3 */
        VU_T3(0x1e, 0, 0, 1, 0, 0), 0x000002ff,
        VU_T3(0x1e, 3, 0, 0, 0, 0), 0x000002ff,
        VU_T3(0x19, 0, 4, 0, 0, 0) | (8u << 21), 0x000002ff,
        (0x01u << 25) | (8u << 21) | (4u << 11) | 3u, 0x400002ff,
        0x8000033c, 0x000002ff,
    };
    const uint32_t bal_prog[] = {
        /* 0x7ff: BAL vi2, +1 -> target 0x1, delay slot 0x0, link 0x1 */
        (0x21u << 25) | (2u << 16) | 1u, 0x000002ff,
        0x8000033c, 0x000002ff,
    };
    uint8_t expect[48];
    uint32_t addr;

    /* CL=0, WL=4 fills from R0..R3 without FIFO data. */
    qtest_writel(qts, VIF1_FIFO, 0x30000000); /* STROW */
    qtest_writel(qts, VIF1_FIFO, 0x11111111);
    qtest_writel(qts, VIF1_FIFO, 0x22222222);
    qtest_writel(qts, VIF1_FIFO, 0x33333333);
    qtest_writel(qts, VIF1_FIFO, 0x44444444);
    qtest_writel(qts, VIF1_FIFO, 0x01000400); /* STCYCL WL=4 CL=0 */
    qtest_writel(qts, VIF1_FIFO, 0x6c040000); /* UNPACK V4-32 num=4 addr=0 */
    g_assert_cmphex(qtest_readl(qts, VU1_DATA), ==, 0x11111111);
    g_assert_cmphex(qtest_readl(qts, VU1_DATA + 4), ==, 0x22222222);
    g_assert_cmphex(qtest_readl(qts, VU1_DATA + 16), ==, 0x11111111);

    /* WL=0 means 256 (fill mode when CL=2, NUM=3). */
    qtest_writel(qts, VIF1_FIFO, 0x01000002); /* STCYCL WL=0 CL=2 */
    qtest_writel(qts, VIF1_FIFO, 0x6c030010);
    for (int i = 0; i < 8; i++) {
        qtest_writel(qts, VIF1_FIFO, i < 4 ? 0xa1 : 0xb1);
    }
    g_assert_cmphex(qtest_readl(qts, VU1_DATA + 0x10 * 16), ==, 0xa1);
    g_assert_cmphex(qtest_readl(qts, VU1_DATA + 0x11 * 16), ==, 0xb1);
    g_assert_cmphex(qtest_readl(qts, VU1_DATA + 0x12 * 16), ==, 0x11111111);

    /* Reserved UNPACK 0x63 sets STAT.ER1. */
    qtest_writel(qts, VIF1_FIFO, 0x63010020);
    g_assert_cmphex(qtest_readl(qts, VIF1_STAT) & (1u << 13), ==, 1u << 13);
    qtest_writel(qts, VIF1_FBRST, 8); /* STC */
    g_assert_cmphex(qtest_readl(qts, VIF1_STAT) & (1u << 13), ==, 0);

    /* V4-5 ignores STMOD; STMOD=3 writes back R0..R3. */
    qtest_writel(qts, VIF1_FIFO, 0x01000101);
    qtest_writel(qts, VIF1_FIFO, 0x05000001); /* STMOD=1 */
    qtest_writel(qts, VIF1_FIFO, 0x6f010020); /* V4-5 */
    qtest_writel(qts, VIF1_FIFO, 0);
    g_assert_cmphex(qtest_readl(qts, VU1_DATA + 0x20 * 16), ==, 0);
    qtest_writel(qts, VIF1_FIFO, 0x05000003); /* STMOD=3 */
    qtest_writel(qts, VIF1_FIFO, 0x6c010021);
    qtest_writel(qts, VIF1_FIFO, 1);
    qtest_writel(qts, VIF1_FIFO, 2);
    qtest_writel(qts, VIF1_FIFO, 3);
    qtest_writel(qts, VIF1_FIFO, 4);
    g_assert_cmphex(qtest_readl(qts, VIF1_R0), ==, 1);
    g_assert_cmphex(qtest_readl(qts, VIF1_R0 + 0x30), ==, 4);

    /* VIFcode bit 31 raises INTC_STAT.VIF1; FBRST.STC clears it. */
    qtest_writel(qts, VIF1_FIFO, 0x80000000);
    g_assert_cmphex(qtest_readl(qts, VIF1_STAT) & (1u << 11), ==, 1u << 11);
    g_assert_cmphex(qtest_readl(qts, EE_INTC_STAT) & (1u << 5), ==, 1u << 5);
    qtest_writel(qts, VIF1_FBRST, 8);
    g_assert_cmphex(qtest_readl(qts, VIF1_STAT) & (1u << 11), ==, 0);

    /* VU1 DIV 0/0, ERCPR(0), ESQRT(-1) and BAL wrap at 0x7ff. */
    qtest_writel(qts, VIF1_FIFO, 0x05000000);
    qtest_writel(qts, VIF1_FIFO, 0x6c010000);
    qtest_writel(qts, VIF1_FIFO, 0);
    qtest_writel(qts, VIF1_FIFO, 0);
    qtest_writel(qts, VIF1_FIFO, 0);
    qtest_writel(qts, VIF1_FIFO, 0);
    qtest_writel(qts, VIF1_FIFO, 0x4a000000 | (ARRAY_SIZE(vu_prog) / 2) << 16);
    for (int i = 0; i < ARRAY_SIZE(vu_prog); i++) {
        qtest_writel(qts, VIF1_FIFO, vu_prog[i]);
    }
    /* Put -1.0 in data[4].x and load vf1 via a 1-instruction helper. */
    qtest_writel(qts, VU1_DATA + 4 * 16, 0xbf800000);
    qtest_writel(qts, VIF1_FIFO, 0x4a000000 | (1 << 16) | 100);
    qtest_writel(qts, VIF1_FIFO, (0x00u << 25) | (8u << 21) | (1u << 16) | 4u);
    qtest_writel(qts, VIF1_FIFO, 0x400002ff);
    qtest_writel(qts, VIF1_FIFO, 0x14000064); /* load vf1 from addr 4 */
    qtest_writel(qts, VIF1_FIFO, 0x14000000); /* run vu_prog at 0 */
    g_assert_cmphex(qtest_readl(qts, VU1_DATA) & 0x410, ==, 0x410);
    g_assert_cmphex(qtest_readl(qts, VU1_DATA + 16), ==, 0x7f7fffff);
    g_assert_cmphex(qtest_readl(qts, VU1_DATA + 32), ==, 0);
    g_assert_cmphex(qtest_readl(qts, VU1_DATA + 48), ==, 0xbf800000);

    /* BAL at pc=0x7ff wraps return PC to 0x1. */
    qtest_writel(qts, VIF1_FIFO, 0x4a0007ff | (2 << 16));
    for (int i = 0; i < ARRAY_SIZE(bal_prog); i++) {
        qtest_writel(qts, VIF1_FIFO, bal_prog[i]);
    }
    qtest_writel(qts, VIF1_FIFO, 0x4a000001 | (1 << 16));
    qtest_writel(qts, VIF1_FIFO, (0x05u << 25) | (8u << 21) | (2u << 16));
    qtest_writel(qts, VIF1_FIFO, 0x400002ff);
    qtest_writel(qts, VIF1_FIFO, 0x140007ff);
    g_assert_cmphex(qtest_readl(qts, VU1_DATA), ==, 1);

    /* 24-bit cross-chunk GS readback (3 x 1 qword) + BEIS + QWC=0. */
    for (int i = 0; i < 48; i++) {
        expect[i] = i + 1;
    }
    gif_fifo_ad(qts, 0x50, (1ULL << 48) | (1ULL << 56) |
                (1ULL << 16) | (1ULL << 24)); /* PSMCT24 src & dst */
    gif_fifo_ad(qts, 0x51, 0);
    gif_fifo_ad(qts, 0x52, 16 | (1ULL << 32));
    gif_fifo_ad(qts, 0x53, 0); /* host->local */
    qtest_writeq(qts, GIF_FIFO, 3 | (1ULL << 15) | (2ULL << 58));
    qtest_writeq(qts, GIF_FIFO + 8, 0);
    for (int i = 0; i < 48; i += 4) {
        qtest_writel(qts, GIF_FIFO, ldl_le_p(expect + i));
    }
    gif_fifo_ad(qts, 0x53, 1); /* local->host */
    qtest_writel(qts, VIF1_STAT, 1u << 23); /* FDR=1 */
    addr = 0x300000;
    for (int chunk = 0; chunk < 3; chunk++) {
        qtest_writel(qts, EE_DMAC_VIF1 + 0x10, addr + chunk * 16);
        qtest_writel(qts, EE_DMAC_VIF1 + 0x20, 1);
        qtest_writel(qts, EE_DMAC_VIF1, EE_DMA_CHCR_STR); /* DIR=0 */
    }
    for (int i = 0; i < 48; i++) {
        g_assert_cmphex(qtest_readb(qts, addr + i), ==, expect[i]);
    }

    /* QWC=0 completes cleanly; unmapped MADR raises BEIS and clears STR. */
    qtest_writel(qts, EE_DMAC_VIF1 + 0x10, 0x300000);
    qtest_writel(qts, EE_DMAC_VIF1 + 0x20, 0);
    qtest_writel(qts, EE_DMAC_VIF1, EE_DMA_CHCR_STR);
    g_assert_cmphex(qtest_readl(qts, EE_DMAC_VIF1) & EE_DMA_CHCR_STR, ==, 0);

    qtest_writel(qts, EE_DMAC_STAT, 0xffff);
    qtest_writel(qts, EE_DMAC_VIF1 + 0x10, 0x30000000);
    qtest_writel(qts, EE_DMAC_VIF1 + 0x20, 1);
    qtest_writel(qts, EE_DMAC_VIF1, EE_DMA_CHCR_STR);
    g_assert_cmphex(qtest_readl(qts, EE_DMAC_VIF1) & EE_DMA_CHCR_STR, ==, 0);
    g_assert_cmphex(qtest_readl(qts, EE_DMAC_STAT) & (1u << 15), ==, 1u << 15);
    qtest_quit(qts);
}

#ifdef CONFIG_PIXMAN
/* The red, green and blue of each pixel of a screendump */
static uint8_t *gs_screendump(QTestState *qts, int *w, int *h)
{
    g_autofree char *path = g_strdup_printf("%s/ps2-gs-%d.ppm",
                                            g_get_tmp_dir(), getpid());
    g_autofree char *ppm = NULL;
    uint8_t *rgb;
    size_t len;
    bool ok;
    int n;

    qtest_qmp_assert_success(qts, "{ 'execute': 'screendump', "
                             "'arguments': { 'filename': %s } }", path);
    ok = g_file_get_contents(path, &ppm, &len, NULL);
    unlink(path);
    g_assert(ok);
    g_assert_cmpint(sscanf(ppm, "P6 %d %d 255%n", w, h, &n), ==, 2);
    g_assert_cmpuint(len, ==, n + 1 + *w * *h * 3);
    rgb = g_malloc(*w * *h * 3);
    memcpy(rgb, ppm + n + 1, *w * *h * 3);
    return rgb;
}

static void gs_set_display(QTestState *qts, uint32_t fbp, uint32_t fbw,
                           uint32_t psm, uint32_t w, uint32_t h)
{
    qtest_writeq(qts, GS_DISPFB2, (uint64_t)fbp | ((uint64_t)fbw << 9) |
                 ((uint64_t)psm << 15));
    qtest_writeq(qts, GS_DISPLAY2, ((uint64_t)(w - 1) << 32) |
                 ((uint64_t)(h - 1) << 44));
    qtest_writeq(qts, GS_PMODE, 2);
    qtest_writeq(qts, GS_SMODE2, 1);
}

static void gs_fill_rect(QTestState *qts, uint32_t w, uint32_t h,
                         uint32_t rgba, uint32_t z, bool nloop0_mid)
{
    uint64_t qw[2];

    gif_fifo_ad(qts, 0x1a, 1); /* PRMODECONT.AC = 1 */
    gif_fifo_ad(qts, 0x00, 6); /* PRIM = sprite (untextured, Q = 0) */
    gif_fifo_ad(qts, 0x01, rgba);
    gif_fifo_ad(qts, 0x05, (uint64_t)z << 32);
    if (nloop0_mid) {
        /* NLOOP=0 with PRE=1 and PRIM=6 must not clear the pending vertex. */
        qw[0] = (1ULL << 46) | (6ULL << 47);
        qw[1] = 0;
        gif_fifo_qword(qts, qw);
    }
    gif_fifo_ad(qts, 0x05, ((uint64_t)(w * 16)) |
                ((uint64_t)(h * 16) << 16) | ((uint64_t)z << 32));
}

static void test_gs_field(void)
{
    QTestState *qts = ps2_start();
    g_autofree uint8_t *rgb = NULL;
    int w, h;

    /* 8x2 pixels of PSMCT32 at 0: a red line, then a green one */
    gif_fifo_ad(qts, 0x50, 1ULL << 48);         /* BITBLTBUF DBW 1 */
    gif_fifo_ad(qts, 0x51, 0);                  /* TRXPOS */
    gif_fifo_ad(qts, 0x52, 8 | 2ULL << 32);     /* TRXREG 8x2 */
    gif_fifo_ad(qts, 0x53, 0);                  /* TRXDIR host to local */
    qtest_writeq(qts, GIF_FIFO, 4 | 1ULL << 15 | 2ULL << 58); /* IMAGE */
    qtest_writeq(qts, GIF_FIFO + 8, 0);
    for (int i = 0; i < 8; i++) {
        uint64_t px = i < 4 ? 0x000000ff : 0x0000ff00;

        qtest_writeq(qts, GIF_FIFO + (i & 1) * 8, px | px << 32);
    }

    qtest_writeq(qts, GS_DISPFB2, 1 << 9);
    qtest_writeq(qts, GS_DISPLAY2, 7ULL << 32 | 3ULL << 44);
    qtest_writeq(qts, GS_PMODE, 2);

    /* Non-double-scanline modes (INT alone or FFMD alone). */
    for (int smode2 = 1; smode2 <= 2; smode2++) {
        qtest_writeq(qts, GS_SMODE2, smode2);
        rgb = gs_screendump(qts, &w, &h);
        g_assert_cmpint(w, ==, 8);
        g_assert_cmpint(h, ==, 4);
        g_assert_cmphex(rgb[0 * 24], ==, 0xff);
        g_assert_cmphex(rgb[1 * 24 + 1], ==, 0xff);
        g_assert_cmphex(rgb[2 * 24 + 1], ==, 0);
        g_free(rgb);
    }

    /* Interlaced FRAME mode (INT=1, FFMD=1): each buffer line shown twice. */
    qtest_writeq(qts, GS_SMODE2, 3);
    rgb = gs_screendump(qts, &w, &h);
    for (int y = 0; y < 4; y++) {
        for (int x = 0; x < 8; x++) {
            const uint8_t *p = &rgb[(y * 8 + x) * 3];

            g_assert_cmphex(p[0], ==, y < 2 ? 0xff : 0);
            g_assert_cmphex(p[1], ==, y < 2 ? 0 : 0xff);
            g_assert_cmphex(p[2], ==, 0);
        }
    }
    qtest_quit(qts);
}

static void test_gs_raster(void)
{
    QTestState *qts = ps2_start();
    g_autofree uint8_t *rgb = NULL;
    int w, h;

    /* Untextured sprite with Q=0 and NLOOP=0 GIFtag between vertices. */
    gif_fifo_ad(qts, 0x40, 63ULL << 16 | 31ULL << 48); /* SCISSOR 64x32 */
    gif_fifo_ad(qts, 0x4c, 1ULL << 16);            /* FRAME FBW=1 PSMCT32 */
    gif_fifo_ad(qts, 0x4e, 0);                     /* ZBUF ZBP=0 PSMZ32 */
    gif_fifo_ad(qts, 0x47, 1ULL << 16 | 1ULL << 17); /* ZTE=1 ZTST=ALWAYS */
    gs_fill_rect(qts, 64, 32, 0x000000ff, 1, true);
    /* Interleaved clear: ZBP=0 clears the right half of page 0 via XOR 0x18. */
    gs_fill_rect(qts, 32, 32, 0x00000000, 0, false);
    gs_set_display(qts, 0, 1, 0, 64, 32);
    rgb = gs_screendump(qts, &w, &h);
    g_assert_cmphex(rgb[0], ==, 0);
    g_assert_cmphex(rgb[(32) * 3], ==, 0);
    g_free(rgb);

    /* Adjacent triangles sharing a diagonal must not double-blend. */
    gif_fifo_ad(qts, 0x47, 0);
    gif_fifo_ad(qts, 0x4c, 1ULL << 16);
    gs_fill_rect(qts, 4, 4, 0, 0, false);
    gif_fifo_ad(qts, 0x42, 0x00 | (0x02 << 2) | (0x02 << 4) | (0x01 << 6) |
                (0x80ULL << 32)); /* (Cs - 0) * FIX(0x80) + Cd = Cs + Cd */
    gif_fifo_ad(qts, 0x00, 3 | (1 << 6)); /* TRIANGLE, ABE=1 */
    gif_fifo_ad(qts, 0x01, 0x00000040);
    gif_fifo_ad(qts, 0x05, 0);
    gif_fifo_ad(qts, 0x05, 4 * 16);
    gif_fifo_ad(qts, 0x05, (4 * 16) << 16);
    gif_fifo_ad(qts, 0x05, 4 * 16);
    gif_fifo_ad(qts, 0x05, (4 * 16) | ((4 * 16) << 16));
    gif_fifo_ad(qts, 0x05, (4 * 16) << 16);
    rgb = gs_screendump(qts, &w, &h);
    for (int y = 0; y < 4; y++) {
        for (int x = 0; x < 4; x++) {
            g_assert_cmphex(rgb[(y * 64 + x) * 3], ==, 0x40);
        }
    }
    g_free(rgb);

    /* DATE on PSMCT16 (bit 15 = 0) and PSMCT24 (always passes). */
    gif_fifo_ad(qts, 0x4c, (1ULL << 16) | (2ULL << 24)); /* PSMCT16 */
    gif_fifo_ad(qts, 0x47, 0);
    gs_fill_rect(qts, 2, 2, 0x00000000, 0, false);
    gif_fifo_ad(qts, 0x47, (1ULL << 14) | (0ULL << 15)); /* DATE=1 DATM=0 */
    gs_fill_rect(qts, 1, 1, 0x000000ff, 0, false);
    gs_set_display(qts, 0, 1, 2, 4, 2);
    rgb = gs_screendump(qts, &w, &h);
    g_assert_cmphex(rgb[0], ==, 0xf8);
    g_free(rgb);

    gif_fifo_ad(qts, 0x4c, (1ULL << 16) | (1ULL << 24)); /* PSMCT24 */
    gif_fifo_ad(qts, 0x47, 0);
    gs_fill_rect(qts, 2, 2, 0x00000000, 0, false);
    gif_fifo_ad(qts, 0x47, (1ULL << 14) | (0ULL << 15)); /* DATE=1 DATM=0 */
    gs_fill_rect(qts, 1, 1, 0x000000ff, 0, false);
    gs_set_display(qts, 0, 1, 1, 4, 2);
    rgb = gs_screendump(qts, &w, &h);
    g_assert_cmphex(rgb[0], ==, 0xff);
    qtest_quit(qts);
}
#endif

/* VF1, VF2 and a quadword for the GPRs */
static const uint32_t cop2_input[] = {
    F_1_0, F_2_0, F_3_0, F_4_0,
    F_0_5, F_0_5, F_0_5, F_0_5,
    0x11111111, 0x22222222, 0x33333333, 0x44444444,
};

/*
 * VU0 micro: IADDIU VI8, VI0, 0x77 at pair 0, IADDIU VI9, VI0, 0x55 at
 * pair 2, and DIV Q, VF2x, VF1x at pair 4, written through the first
 * mirror.  VU1 micro: an empty program at pair 0, then SQ VF1, 0(VI0) and
 * ISW.x VI3, 1(VI0) at pair 3.  Each lower word comes before its upper
 * word, and NOP[E] ends a program.
 */
static const uint32_t vu0_micro[] = {
    0x10080077, 0x400002ff, 0x8000033c, 0x000002ff,
    0x10090055, 0x400002ff, 0x8000033c, 0x000002ff,
};
static const uint32_t vu0_micro_div[] = {
    0x800113bc, 0x400002ff, 0x8000033c, 0x000002ff,
};
static const uint32_t vu1_micro[] = {
    0x8000033c, 0x400002ff, 0x8000033c, 0x000002ff,
    0x8000033c, 0x000002ff, 0x03e00800, 0x000002ff,
    0x0b030001, 0x400002ff, 0x8000033c, 0x000002ff,
};

/* COP2 moves, loads and stores, macros, and VU0 and VU1 micro calls */
static const uint32_t cop2_code[] = {
    0x3c10a020, /* lui s0, 0xa020 */
    0x3c11a021, /* lui s1, 0xa021 */
    0x0000a025, /* move s4, zero */
    /* CU2 and CU0 */
    0x3c085000, /* lui t0, 0x5000 */
    0x40886000, /* mtc0 t0, Status */
    0x0000040f, /* sync.p */
    /* MAC is read-only */
    0x3409ffff, /* li t1, 0xffff */
    0x48c98800, /* ctc2 t1, $vi17 */
    0x484a8800, /* cfc2 t2, $vi17 */
    0xae0a0000, /* sw t2, 0(s0) */
    /* VI registers have 16 bits, and VI0 stays 0 */
    0x3c090001, /* lui t1, 0x1 */
    0x35292345, /* ori t1, t1, 0x2345 */
    0x48c90800, /* ctc2 t1, $vi1 */
    0x484a0800, /* cfc2 t2, $vi1 */
    0xae0a0004, /* sw t2, 4(s0) */
    0x48c90000, /* ctc2 t1, $vi0 */
    0x484a0000, /* cfc2 t2, $vi0 */
    0xae0a0008, /* sw t2, 8(s0) */
    /* R keeps 23 bits, FBRST its debug and trap enable bits */
    0x2409ffff, /* li t1, -1 */
    0x48c9a000, /* ctc2 t1, $vi20 */
    0x484aa000, /* cfc2 t2, $vi20 */
    0xae0a000c, /* sw t2, 12(s0) */
    0x48c9e000, /* ctc2 t1, $vi28 */
    0x484ae000, /* cfc2 t2, $vi28 */
    0xae0a0010, /* sw t2, 16(s0) */
    /* FBRST reset bits clear the corresponding debug bits */
    0x34090c0e, /* li t1, 0x0c0e */
    0x48c9e000, /* ctc2 t1, $vi28 */
    0x484ae000, /* cfc2 t2, $vi28 */
    0xae0a00a4, /* sw t2, 164(s0) */
    0x34090e0c, /* li t1, 0x0e0c */
    0x48c9e000, /* ctc2 t1, $vi28 */
    0x484ae000, /* cfc2 t2, $vi28 */
    0xae0a00ac, /* sw t2, 172(s0) */
    /* CFC2 sign-extends */
    0x3c098000, /* lui t1, 0x8000 */
    0x48c9a800, /* ctc2 t1, $vi21 */
    0x484aa800, /* cfc2 t2, $vi21 */
    0xfe0a0018, /* sd t2, 24(s0) */
    /* QMTC2 and QMFC2 move 128 bits; VF0 stays (0, 0, 0, 1) */
    0x7a290020, /* lq t1, 32(s1) */
    0x48a94000, /* qmtc2 t1, $vf8 */
    0x482a4000, /* qmfc2 t2, $vf8 */
    0x7e0a0020, /* sq t2, 32(s0) */
    0x48a90000, /* qmtc2 t1, $vf0 */
    0x482a0000, /* qmfc2 t2, $vf0 */
    0x7e0a0030, /* sq t2, 48(s0) */
    /* LQC2 and SQC2 ignore the low four address bits */
    0xda210000, /* lqc2 $vf1, 0(s1) */
    0xda22001c, /* lqc2 $vf2, 28(s1) */
    0x4be208e8, /* vadd.xyzw $vf3, $vf1, $vf2 */
    0xfa030040, /* sqc2 $vf3, 64(s0) */
    0x4be2092c, /* vsub.xyzw $vf4, $vf1, $vf2 */
    0xfa04005c, /* sqc2 $vf4, 92(s0) */
    0x4b020968, /* vadd.x $vf5, $vf1, $vf2 */
    0xfa050060, /* sqc2 $vf5, 96(s0) */
    /* Integer macros, and Q after a macro VDIV */
    0x4a0202b2, /* viaddi $vi2, $vi0, 10 */
    0x4a0208f5, /* vior $vi3, $vi1, $vi2 */
    0x484a1800, /* cfc2 t2, $vi3 */
    0xae0a0070, /* sw t2, 112(s0) */
    0x4a020bbc, /* vdiv $Q, $vf1, $vf2 */
    0x484ab000, /* cfc2 t2, $vi22 */
    0xae0a0074, /* sw t2, 116(s0) */
    /* Micro-only XITOP is rejected in macro mode; vi1 stays 0x2345 */
    0x4a0106bd, /* bad macro (XITOP encoding) */
    0x484a0800, /* cfc2 t2, $vi1 */
    0xae0a00a0, /* sw t2, 160(s0) */
    /* VU0 data from 0x400 is the VU1 registers */
    0x34090401, /* li t1, 0x401 */
    0x48c92000, /* ctc2 t1, $vi4 */
    0x48c92800, /* ctc2 t1, $vi5 */
    0x4be41b7d, /* vsqi.xyzw $vf3, ($vi4++) */
    0x4be72b7c, /* vlqi.xyzw $vf7, ($vi5++) */
    0xfa070080, /* sqc2 $vf7, 128(s0) */
    0x484a2000, /* cfc2 t2, $vi4 */
    0xae0a0078, /* sw t2, 120(s0) */
    0x34090423, /* li t1, 0x423 */
    0x48c93000, /* ctc2 t1, $vi6 */
    0x4b0333ff, /* viswr.x $vi3, ($vi6) */
    0x4b0733fe, /* vilwr.x $vi7, ($vi6) */
    0x484a3800, /* cfc2 t2, $vi7 */
    0xae0a007c, /* sw t2, 124(s0) */
    /* VU1 MAC via 0x400 stays read-only */
    0x34090431, /* li t1, 0x431 */
    0x48c93000, /* ctc2 t1, $vi6 */
    0x4b0333ff, /* viswr.x $vi3, ($vi6) */
    0x4b0733fe, /* vilwr.x $vi7, ($vi6) */
    0x484a3800, /* cfc2 t2, $vi7 */
    0xae0a009c, /* sw t2, 156(s0) */
    /* CMSAR1 runs VU1, and VCALLMS and VCALLMSR run VU0 */
    0x34090003, /* li t1, 0x3 */
    0x48c9f800, /* ctc2 t1, $vi31 */
    0x4a000038, /* vcallms 0x0 */
    0x484a4000, /* cfc2 t2, $vi8 */
    0xae0a0090, /* sw t2, 144(s0) */
    0x34090002, /* li t1, 0x2 */
    0x48c9d800, /* ctc2 t1, $vi27 */
    0x4a00d839, /* vcallmsr $vi27 */
    0x484a4800, /* cfc2 t2, $vi9 */
    0xae0a0094, /* sw t2, 148(s0) */
    0x484ad800, /* cfc2 t2, $vi27 */
    0xae0a0098, /* sw t2, 152(s0) */
    /* Q is ready, and TPC is past the delay slot, when a program ends */
    0x4a000138, /* vcallms 0x20 */
    0x484ab000, /* cfc2 t2, $vi22 */
    0xae0a00b8, /* sw t2, 184(s0) */
    0x484ad000, /* cfc2 t2, $vi26 */
    0xae0a00bc, /* sw t2, 188(s0) */
    /* CTC2 writes only the sticky STATUS flags; CLIP has 24 bits */
    0x4be10a6c, /* vsub.xyzw $vf9, $vf1, $vf1 */
    0x34090ffe, /* li t1, 0xffe */
    0x48c98000, /* ctc2 t1, $vi16 */
    0x484a8000, /* cfc2 t2, $vi16 */
    0xae0a00b0, /* sw t2, 176(s0) */
    0x2409ffff, /* li t1, -1 */
    0x48c99000, /* ctc2 t1, $vi18 */
    0x484a9000, /* cfc2 t2, $vi18 */
    0xae0a00b4, /* sw t2, 180(s0) */
    /*
     * Without CU2, COP2 (including BC2F) raises CpU CE=2, even with an
     * unmapped address.
     */
    0x3c081000, /* lui t0, 0x1000 */
    0x40886000, /* mtc0 t0, Status */
    0x0000040f, /* sync.p */
    0x48590800, /* cfc2 t9, $vi1 */
    0xd80a0000, /* lqc2 $vf10, 0(zero) */
    0xf8010000, /* sqc2 $vf1, 0(zero) */
    0x4be20ae8, /* vadd.xyzw $vf11, $vf1, $vf2 */
    0x49000000, /* bc2f +0 */
    /* None of them wrote a register */
    0x3c085000, /* lui t0, 0x5000 */
    0x40886000, /* mtc0 t0, Status */
    0x0000040f, /* sync.p */
    0x482a5000, /* qmfc2 t2, $vf10 */
    0x7e0a0100, /* sq t2, 256(s0) */
    0x482a5800, /* qmfc2 t2, $vf11 */
    0x7e0a0110, /* sq t2, 272(s0) */
    0x341a0001, /* li k0, 0x1 */
    0xae1a00a8, /* sw k0, 168(s0) */
    0x1000ffff, /* b . */
    0x00000000, /* nop */
};

/* The general exception vector: record Cause and EPC, and skip the insn */
static const uint32_t cop2_handler[] = {
    0x401a6800, /* mfc0 k0, Cause */
    0x401b7000, /* mfc0 k1, EPC */
    0x001408c0, /* sll at, s4, 0x3 */
    0x00300821, /* addu at, at, s0 */
    0xac3a00c0, /* sw k0, 192(at) */
    0xac3b00c4, /* sw k1, 196(at) */
    0x26940001, /* addiu s4, s4, 1 */
    0x277b0004, /* addiu k1, k1, 4 */
    0x409b7000, /* mtc0 k1, EPC */
    0x0000040f, /* sync.p */
    0x42000018, /* eret */
};

static void write_words(QTestState *qts, uint64_t addr, const uint32_t *words,
                        size_t n)
{
    for (size_t i = 0; i < n; i++) {
        qtest_writel(qts, addr + i * 4, words[i]);
    }
}

static void assert_qword(QTestState *qts, uint64_t addr, uint32_t x,
                         uint32_t y, uint32_t z, uint32_t w)
{
    g_assert_cmphex(qtest_readl(qts, addr + 0), ==, x);
    g_assert_cmphex(qtest_readl(qts, addr + 4), ==, y);
    g_assert_cmphex(qtest_readl(qts, addr + 8), ==, z);
    g_assert_cmphex(qtest_readl(qts, addr + 12), ==, w);
}

static void vif_fifo(QTestState *qts, uint64_t fifo, const uint32_t *w,
                     size_t n)
{
    for (size_t i = 0; i < n; i++) {
        qtest_writel(qts, fifo, w[i]);
    }
}

static void test_vif0(void)
{
    QTestState *qts = ps2_start();
    const uint32_t prog[] = {
        0x4a000000 | 5 << 16 | 0x200,   /* MPG 5, 0x200: wraps to 0 */
        0x800106bd, 0x000002ff,         /* xitop vi01 */
        0x10020055, 0x000002ff,         /* iaddiu vi02, vi00, 0x55 */
        0x800206bc, 0x000002ff,         /* xtop vi02: does nothing */
        0x0b010000, 0x000002ff,         /* isw.x vi01, 0(vi00) */
        0x0a820000, 0x400002ff,         /* isw.y vi02, 0(vi00); nop[E] */
        0x04000000 | 0x1ff,             /* ITOP 0x1ff */
        0x14000000,                     /* MSCAL 0 */
    };
    const uint32_t vif1_only[] = {
        0x03000005,                     /* BASE 5 */
        0x02000007,                     /* OFFSET 7 */
        0x51000001,                     /* DIRECTHL 1: no data on VIF0 */
        0x50000001,                     /* DIRECT 1 */
        0x01000203,                     /* STCYCL 3, 2 */
    };
    const uint32_t unpack[] = {
        0x01000101,                     /* STCYCL 1, 1 */
        0x6c010100,                     /* UNPACK V4-32 1, 0x100: wraps */
        0x11, 0x22, 0x33, 0x44,
    };
    const uint32_t reset[] = {
        0x30000000, 1, 2,               /* STROW, cut short */
    };

    /* A VU0 program from VIF0; MSCAL cuts ITOPS to 8 bits for ITOP. */
    vif_fifo(qts, VIF0_FIFO, prog, ARRAY_SIZE(prog));
    g_assert_cmphex(qtest_readl(qts, VIF0_REGS + VIF_ITOPS), ==, 0xff);
    g_assert_cmphex(qtest_readl(qts, VIF0_REGS + VIF_ITOP), ==, 0xff);
    g_assert_cmphex(qtest_readl(qts, VU0_DATA), ==, 0xff);
    g_assert_cmphex(qtest_readl(qts, VU0_DATA + 4), ==, 0x55);

    /* The VIFcodes of VIF1 only are dropped. */
    vif_fifo(qts, VIF0_FIFO, vif1_only, ARRAY_SIZE(vif1_only));
    g_assert_cmphex(qtest_readl(qts, VIF0_REGS + VIF_BASE), ==, 0);
    g_assert_cmphex(qtest_readl(qts, VIF0_REGS + VIF_OFST), ==, 0);
    g_assert_cmphex(qtest_readl(qts, VIF0_REGS + VIF_CYCLE), ==, 0x203);

    /* UNPACK addresses wrap at the 256 qwords of VU0 data. */
    vif_fifo(qts, VIF0_FIFO, unpack, ARRAY_SIZE(unpack));
    for (int i = 0; i < 4; i++) {
        g_assert_cmphex(qtest_readl(qts, VU0_DATA + i * 4), ==, 0x11 * (i + 1));
    }

    /* FBRST.RST drops the current VIFcode; a 64-bit write is two words. */
    vif_fifo(qts, VIF0_FIFO, reset, ARRAY_SIZE(reset));
    qtest_writel(qts, VIF0_REGS + VIF_FBRST, 1);
    qtest_writeq(qts, VIF0_FIFO, 0x0100030400000000ULL);
    g_assert_cmphex(qtest_readl(qts, VIF0_REGS + VIF_CYCLE), ==, 0x304);

    /* VIFcode.I raises STAT.INT and EE_INTC_VIF0 (line 4); STC clears it. */
    qtest_writel(qts, EE_INTC_STAT, EE_INTC_VIF0);
    qtest_writel(qts, VIF0_FIFO, 0x80000000);
    g_assert_cmphex(qtest_readl(qts, VIF0_REGS + VIF_STAT) & VIF_STAT_INT,
                    ==, VIF_STAT_INT);
    g_assert_cmphex(qtest_readl(qts, EE_INTC_STAT) & EE_INTC_VIF0,
                    ==, EE_INTC_VIF0);
    qtest_writel(qts, VIF0_REGS + VIF_FBRST, 8);
    g_assert_cmphex(qtest_readl(qts, VIF0_REGS + VIF_STAT) & VIF_STAT_INT,
                    ==, 0);
    qtest_writel(qts, EE_INTC_STAT, EE_INTC_VIF0);

    /* DMA channel 0, normal: an UNPACK to qword 5 */
    qtest_writel(qts, 0x100000, 0x6c010005);
    for (int i = 0; i < 4; i++) {
        qtest_writel(qts, 0x100004 + i * 4, 0xa0 + i);
    }
    for (int i = 5; i < 8; i++) {
        qtest_writel(qts, 0x100000 + i * 4, 0);
    }
    qtest_writel(qts, EE_DMAC_VIF0 + EE_DMAC_MADR, 0x100000);
    qtest_writel(qts, EE_DMAC_VIF0 + EE_DMAC_QWC, 2);
    qtest_writel(qts, EE_DMAC_VIF0 + EE_DMAC_CHCR, EE_DMA_CHCR_STR);
    g_assert_cmphex(qtest_readl(qts, EE_DMAC_VIF0 + EE_DMAC_CHCR) &
                    EE_DMA_CHCR_STR, ==, 0);
    for (int i = 0; i < 4; i++) {
        g_assert_cmphex(qtest_readl(qts, VU0_DATA + 5 * 16 + i * 4), ==,
                        0xa0 + i);
    }

    /* Source chain with TTE: the tag's upper half is VIFcodes too. */
    qtest_writel(qts, 0x100000, 1 | EE_DMA_TAG_END);
    qtest_writel(qts, 0x100004, 0);
    qtest_writel(qts, 0x100008, 0x07001234);    /* MARK 0x1234 */
    qtest_writel(qts, 0x10000c, 0);
    qtest_writel(qts, 0x100010, 0x01000506);    /* STCYCL 6, 5 */
    qtest_writel(qts, EE_DMAC_VIF0 + EE_DMAC_TADR, 0x100000);
    qtest_writel(qts, EE_DMAC_VIF0 + EE_DMAC_CHCR, EE_DMA_CHCR_CHAIN |
                 EE_DMAC_CHCR_TTE | EE_DMA_CHCR_STR);
    g_assert_cmphex(qtest_readl(qts, EE_DMAC_VIF0 + EE_DMAC_CHCR) &
                    EE_DMA_CHCR_STR, ==, 0);
    g_assert_cmphex(qtest_readl(qts, VIF0_REGS + VIF_MARK), ==, 0x1234);
    g_assert_cmphex(qtest_readl(qts, VIF0_REGS + VIF_STAT), ==, VIF_STAT_MRK);
    g_assert_cmphex(qtest_readl(qts, VIF0_REGS + VIF_CYCLE), ==, 0x506);

    /* STAT.FDR is VIF1 only. */
    qtest_writel(qts, VIF0_REGS + VIF_STAT, 1 << 23);
    g_assert_cmphex(qtest_readl(qts, VIF0_REGS + VIF_STAT), ==, VIF_STAT_MRK);

    /* ERR keeps its three mask bits. */
    qtest_writel(qts, VIF0_REGS + VIF_ERR, 0xff);
    g_assert_cmphex(qtest_readl(qts, VIF0_REGS + VIF_ERR), ==, 7);

    /* FBRST.RST clears ERR; VIF0 keeps STAT.MRK. */
    qtest_writel(qts, VIF0_REGS + VIF_FBRST, 1);
    g_assert_cmphex(qtest_readl(qts, VIF0_REGS + VIF_ERR), ==, 0);
    g_assert_cmphex(qtest_readl(qts, VIF0_REGS + VIF_STAT), ==, VIF_STAT_MRK);

    /* Writing MARK clears STAT.MRK. */
    qtest_writel(qts, VIF0_REGS + VIF_MARK, 0x42);
    g_assert_cmphex(qtest_readl(qts, VIF0_REGS + VIF_MARK), ==, 0x42);
    g_assert_cmphex(qtest_readl(qts, VIF0_REGS + VIF_STAT), ==, 0);

    /* VIF1 RST clears all of STAT. */
    qtest_writel(qts, VIF1_FIFO, 0x07000001);   /* MARK 1 */
    qtest_writel(qts, VIF1_REGS + VIF_ERR, 7);
    qtest_writel(qts, VIF1_REGS + VIF_FBRST, 1);
    g_assert_cmphex(qtest_readl(qts, VIF1_REGS + VIF_ERR), ==, 0);
    g_assert_cmphex(qtest_readl(qts, VIF1_REGS + VIF_STAT), ==, 0);

    /* VIF1 takes the same VIFcodes; DIRECTHL takes the rest as data. */
    vif_fifo(qts, VIF1_FIFO, vif1_only, ARRAY_SIZE(vif1_only));
    g_assert_cmphex(qtest_readl(qts, VIF1_REGS + VIF_BASE), ==, 5);
    g_assert_cmphex(qtest_readl(qts, VIF1_REGS + VIF_OFST), ==, 7);
    g_assert_cmphex(qtest_readl(qts, VIF1_REGS + VIF_CYCLE), ==, 0);
    qtest_quit(qts);
}

static void test_cop2(void)
{
    QTestState *qts = ps2_boot_args(make_kernel(cop2_code,
                                                ARRAY_SIZE(cop2_code)),
                                    "-accel tcg -S");
    gint64 end = g_get_monotonic_time() + COP2_TIMEOUT_US;
    uint32_t fault = 0;

    write_words(qts, EE_VECTOR, cop2_handler, ARRAY_SIZE(cop2_handler));
    write_words(qts, COP2_INPUT, cop2_input, ARRAY_SIZE(cop2_input));
    write_words(qts, VU0_MICRO, vu0_micro, ARRAY_SIZE(vu0_micro));
    write_words(qts, VU0_MICRO + 0x1020, vu0_micro_div,
                ARRAY_SIZE(vu0_micro_div));
    write_words(qts, VU1_MICRO, vu1_micro, ARRAY_SIZE(vu1_micro));
    /* Set VIF0.ITOP to 0x77 so an accepted XITOP would clobber $vi1. */
    qtest_writel(qts, VIF0_FIFO, 0x04000077);
    qtest_writel(qts, VIF0_FIFO, 0x14000000);
    qtest_qmp_assert_success(qts, "{ 'execute': 'cont' }");
    while (qtest_readl(qts, COP2_DONE) != 1) {
        if (g_get_monotonic_time() > end) {
            g_autofree char *regs = qtest_hmp(qts, "info registers");

            g_test_message("guest did not finish: %s", regs);
            g_assert_not_reached();
        }
        g_usleep(10 * 1000);
    }

    /* CTC2 and CFC2 */
    g_assert_cmphex(qtest_readl(qts, COP2_RESULT + 0x00), ==, 0);
    g_assert_cmphex(qtest_readl(qts, COP2_RESULT + 0x04), ==, 0x2345);
    g_assert_cmphex(qtest_readl(qts, COP2_RESULT + 0x08), ==, 0);
    g_assert_cmphex(qtest_readl(qts, COP2_RESULT + 0x0c), ==, 0x7fffff);
    /* Writing -1 sets RST0 (bit 1) and RST1 (bit 9), clearing 0x0c0c. */
    g_assert_cmphex(qtest_readl(qts, COP2_RESULT + 0x10), ==, 0);
    g_assert_cmphex(qtest_readl(qts, COP2_RESULT + 0xa4), ==, 0x0c00);
    g_assert_cmphex(qtest_readl(qts, COP2_RESULT + 0xac), ==, 0x000c);
    g_assert_cmphex(qtest_readq(qts, COP2_RESULT + 0x18), ==,
                    0xffffffff80000000ULL);
    /* QMTC2 and QMFC2 */
    assert_qword(qts, COP2_RESULT + 0x20, 0x11111111, 0x22222222,
                 0x33333333, 0x44444444);
    assert_qword(qts, COP2_RESULT + 0x30, 0, 0, 0, F_1_0);
    /* LQC2, SQC2 and float macros */
    assert_qword(qts, COP2_RESULT + 0x40, F_1_5, F_2_5, F_3_5, F_4_5);
    assert_qword(qts, COP2_RESULT + 0x50, F_0_5, F_1_5, F_2_5, F_3_5);
    assert_qword(qts, COP2_RESULT + 0x60, F_1_5, 0, 0, 0);
    /* VIOR, VDIV, and rejected XITOP in macro mode */
    g_assert_cmphex(qtest_readl(qts, COP2_RESULT + 0x70), ==, 0x234f);
    g_assert_cmphex(qtest_readl(qts, COP2_RESULT + 0x74), ==, F_2_0);
    g_assert_cmphex(qtest_readl(qts, COP2_RESULT + 0xa0), ==, 0x2345);
    /* The VU1 registers, through VSQI, VLQI, VISWR and VILWR */
    g_assert_cmphex(qtest_readl(qts, COP2_RESULT + 0x78), ==, 0x402);
    g_assert_cmphex(qtest_readl(qts, COP2_RESULT + 0x7c), ==, 0x234f);
    g_assert_cmphex(qtest_readl(qts, COP2_RESULT + 0x9c), ==, 0);
    assert_qword(qts, COP2_RESULT + 0x80, F_1_5, F_2_5, F_3_5, F_4_5);
    assert_qword(qts, VU0_DATA + 0x010, 0, 0, 0, 0);
    assert_qword(qts, VU0_DATA + 0x230, 0, 0, 0, 0);
    /* The VU1 program that CMSAR1 ran saw them */
    assert_qword(qts, VU1_DATA, F_1_5, F_2_5, F_3_5, F_4_5);
    g_assert_cmphex(qtest_readl(qts, VU1_DATA + 0x10), ==, 0x234f);
    /* VCALLMS, VCALLMSR and CMSAR0 */
    g_assert_cmphex(qtest_readl(qts, COP2_RESULT + 0x90), ==, 0x77);
    g_assert_cmphex(qtest_readl(qts, COP2_RESULT + 0x94), ==, 0x55);
    g_assert_cmphex(qtest_readl(qts, COP2_RESULT + 0x98), ==, 2);
    /* Q and TPC after a VU0 program */
    g_assert_cmphex(qtest_readl(qts, COP2_RESULT + 0xb8), ==, F_0_5);
    g_assert_cmphex(qtest_readl(qts, COP2_RESULT + 0xbc), ==, 6);
    /* STATUS keeps Z from VSUB, and CLIP */
    g_assert_cmphex(qtest_readl(qts, COP2_RESULT + 0xb0), ==, 0xfc1);
    g_assert_cmphex(qtest_readl(qts, COP2_RESULT + 0xb4), ==, 0xffffff);

    /* With Status.CU2 clear, CFC2, LQC2, SQC2, VADD and BC2F are CpU CE 2 */
    while (cop2_code[fault] != COP2_FAULT) {
        fault++;
    }
    for (int i = 0; i < COP2_NFAULTS; i++) {
        g_assert_cmphex(qtest_readl(qts, COP2_FAULTS + i * 8) & CAUSE_CE_EXC,
                        ==, CAUSE_CPU_CE2);
        g_assert_cmphex(qtest_readl(qts, COP2_FAULTS + i * 8 + 4), ==,
                        KSEG0_KERNEL + (fault + i) * 4);
    }
    g_assert_cmphex(qtest_readl(qts, COP2_FAULTS + COP2_NFAULTS * 8), ==, 0);
    assert_qword(qts, COP2_RESULT + 0x100, 0, 0, 0, 0);
    assert_qword(qts, COP2_RESULT + 0x110, 0, 0, 0, 0);
    qtest_quit(qts);
}

static void test_sbus(void)
{
    QTestState *qts = ps2_start();

    /* 2 MiB of IOP RAM, mirrored over the 8 MiB window. */
    qtest_writel(qts, EE_IOP_RAM_BASE + 0x10, 0x12345678);
    for (int i = 1; i < 4; i++) {
        g_assert_cmphex(qtest_readl(qts, EE_IOP_RAM_BASE + i * IOP_RAM_SIZE
                                    + 0x10), ==, 0x12345678);
    }

    /* IOP devices: DEV9 bridge, SPEED (without HDD), and OHCI USB host. */
    g_assert_cmphex(qtest_readw(qts, EE_DEV9_BASE + DEV9_REV), ==, 0x30);
    g_assert_cmphex(qtest_readw(qts, EE_DEV9_BASE + DEV9_1462), ==, 0);
    qtest_writew(qts, EE_DEV9_BASE + DEV9_REV, 0xffff);
    g_assert_cmphex(qtest_readw(qts, EE_DEV9_BASE + DEV9_REV), ==, 0x30);
    g_assert_cmphex(qtest_readw(qts, EE_SPEED_BASE + SPEED_REV_1), ==, 0x11);
    g_assert_cmphex(qtest_readw(qts, EE_SPEED_BASE + SPEED_REV_3), ==, 0x02);
    g_assert_cmphex(qtest_readw(qts, EE_SPEED_BASE + SPEED_REV_8), ==, 0);
    g_assert_cmphex(qtest_readw(qts, EE_SPEED_BASE + SPEED_REG_20), ==, 1);
    qtest_writew(qts, EE_SPEED_BASE + SPEED_REG_20, 0);
    g_assert_cmphex(qtest_readw(qts, EE_SPEED_BASE + SPEED_REG_20), ==, 1);
    g_assert_cmphex(qtest_readl(qts, EE_OHCI_BASE) & 0xff, ==, OHCI_REVISION);
    qtest_quit(qts);
}

static const int iop_rcnt_irq[] = { 4, 5, 6, 14, 15, 16 };
/* Counts after 100 us with prescaler 1, 8, 16 and 256 */
static const uint32_t iop_rcnt_prescaled[] = { 3686, 460, 230, 14 };

static uint32_t rcnt_reg(int n, uint32_t reg)
{
    return n < 3 ? EE_IOP_RCNT + n * 0x10 + reg
                 : EE_IOP_RCNT2 + (n - 3) * 0x10 + reg;
}

static uint32_t iop_stat(QTestState *qts)
{
    return qtest_readl(qts, EE_IOP_INTC + IOP_INTC_STAT);
}

/* The six IOP root counters run at 36.864 MHz: 27.1 ns per tick. */
static void test_iop_rcnt(void)
{
    QTestState *qts = ps2_boot(make_bios(true, BIOS_TEST_SIZE));

    for (int n = 0; n < 6; n++) {
        g_assert_cmphex(qtest_readl(qts, rcnt_reg(n, RCNT_MODE)), ==,
                        RCNT_IRQ_EN);
        g_assert_cmphex(qtest_readl(qts, rcnt_reg(n, RCNT_TARGET)), ==, 0);
    }

    /* Each counter raises its own IOP INTC line on a target match. */
    for (int n = 0; n < 6; n++) {
        qtest_writel(qts, rcnt_reg(n, RCNT_TARGET), 0x100);
        qtest_writel(qts, rcnt_reg(n, RCNT_MODE), RCNT_TGT_IRQ);
        g_assert_cmphex(qtest_readl(qts, rcnt_reg(n, RCNT_COUNT)), ==, 0);
        qtest_clock_step(qts, 6900);
        g_assert_cmphex(iop_stat(qts), ==, 0);
        g_assert_cmphex(qtest_readl(qts, rcnt_reg(n, RCNT_COUNT)), ==, 0xfe);
        qtest_clock_step(qts, 100);
        g_assert_cmphex(iop_stat(qts), ==, BIT(iop_rcnt_irq[n]));
        g_assert_cmphex(qtest_readl(qts, rcnt_reg(n, RCNT_COUNT)), ==, 0x102);
        /* Reading the mode returns the flag, then clears it. */
        g_assert_cmphex(qtest_readl(qts, rcnt_reg(n, RCNT_MODE)), ==,
                        RCNT_TGT_FLAG | RCNT_IRQ_EN | RCNT_TGT_IRQ);
        g_assert_cmphex(qtest_readl(qts, rcnt_reg(n, RCNT_MODE)), ==,
                        RCNT_IRQ_EN | RCNT_TGT_IRQ);
        qtest_writel(qts, rcnt_reg(n, RCNT_MODE), 0);
        qtest_writel(qts, EE_IOP_INTC + IOP_INTC_STAT, 0);
    }

    /* Without repeat, a raised flag stops the next interrupt. */
    qtest_writel(qts, rcnt_reg(1, RCNT_MODE), RCNT_TGT_IRQ | RCNT_ZRET);
    qtest_clock_step(qts, 7000);
    g_assert_cmphex(iop_stat(qts), ==, BIT(5));
    g_assert_cmphex(qtest_readl(qts, rcnt_reg(1, RCNT_COUNT)), ==, 2);
    qtest_writel(qts, EE_IOP_INTC + IOP_INTC_STAT, 0);
    qtest_clock_step(qts, 6944);
    g_assert_cmphex(iop_stat(qts), ==, 0);
    qtest_readl(qts, rcnt_reg(1, RCNT_MODE));
    qtest_clock_step(qts, 6944);
    g_assert_cmphex(iop_stat(qts), ==, BIT(5));
    qtest_writel(qts, EE_IOP_INTC + IOP_INTC_STAT, 0);

    /* Repeat with toggle interrupts on every other target match. */
    qtest_writel(qts, rcnt_reg(4, RCNT_MODE),
                 RCNT_TGT_IRQ | RCNT_ZRET | RCNT_REPEAT | RCNT_TOGGLE);
    qtest_clock_step(qts, 7000);
    g_assert_cmphex(iop_stat(qts), ==, BIT(15));
    qtest_writel(qts, EE_IOP_INTC + IOP_INTC_STAT, 0);
    qtest_clock_step(qts, 6944);
    g_assert_cmphex(iop_stat(qts), ==, 0);
    qtest_clock_step(qts, 6944);
    g_assert_cmphex(iop_stat(qts), ==, BIT(15));
    qtest_writel(qts, EE_IOP_INTC + IOP_INTC_STAT, 0);

    /* A mode write keeps a raised and enabled flag and bit 10. */
    qtest_writel(qts, rcnt_reg(4, RCNT_MODE), RCNT_TGT_IRQ | RCNT_OVF_FLAG);
    g_assert_cmphex(qtest_readl(qts, rcnt_reg(4, RCNT_MODE)), ==,
                    RCNT_TGT_FLAG | RCNT_TGT_IRQ);

    /* Repeat alone interrupts on every target match. */
    qtest_writel(qts, rcnt_reg(4, RCNT_MODE), RCNT_TGT_IRQ | RCNT_ZRET |
                 RCNT_REPEAT);
    qtest_clock_step(qts, 7000);
    g_assert_cmphex(iop_stat(qts), ==, BIT(15));
    qtest_writel(qts, EE_IOP_INTC + IOP_INTC_STAT, 0);
    qtest_clock_step(qts, 6944);
    g_assert_cmphex(iop_stat(qts), ==, BIT(15));
    qtest_writel(qts, rcnt_reg(4, RCNT_MODE), 0);
    qtest_writel(qts, EE_IOP_INTC + IOP_INTC_STAT, 0);

    /* Without repeat, toggle clears bit 10 permanently. */
    qtest_writel(qts, rcnt_reg(4, RCNT_MODE),
                 RCNT_TGT_IRQ | RCNT_ZRET | RCNT_TOGGLE);
    qtest_clock_step(qts, 7000);
    g_assert_cmphex(iop_stat(qts), ==, BIT(15));
    qtest_writel(qts, EE_IOP_INTC + IOP_INTC_STAT, 0);
    qtest_writel(qts, rcnt_reg(4, RCNT_MODE),
                 RCNT_TGT_IRQ | RCNT_ZRET | RCNT_TOGGLE | RCNT_IRQ_EN);
    qtest_clock_step(qts, 707000);
    g_assert_cmphex(iop_stat(qts), ==, 0);
    g_assert_cmphex(qtest_readl(qts, rcnt_reg(4, RCNT_MODE)), ==,
                    RCNT_TGT_FLAG | RCNT_TGT_IRQ | RCNT_ZRET | RCNT_TOGGLE);
    qtest_writel(qts, rcnt_reg(4, RCNT_MODE), 0);

    /* Zero return: 368 ticks past a target of 0x100 leave 0x70. */
    qtest_writel(qts, rcnt_reg(1, RCNT_MODE), RCNT_ZRET);
    qtest_clock_step(qts, 10000);
    g_assert_cmphex(qtest_readl(qts, rcnt_reg(1, RCNT_COUNT)), ==, 0x70);
    qtest_writel(qts, rcnt_reg(1, RCNT_MODE), 0);
    g_assert_cmphex(qtest_readl(qts, rcnt_reg(1, RCNT_COUNT)), ==, 0);
    qtest_clock_step(qts, 10000);
    g_assert_cmphex(qtest_readl(qts, rcnt_reg(1, RCNT_COUNT)), ==, 0x170);
    qtest_writel(qts, rcnt_reg(1, RCNT_MODE), 0xffff);
    g_assert_cmphex(qtest_readl(qts, rcnt_reg(1, RCNT_MODE)), ==,
                    0x63ff | RCNT_IRQ_EN);
    qtest_writel(qts, rcnt_reg(1, RCNT_MODE), 0);

    /* The 16-bit counters overflow at 0x10000. */
    qtest_writel(qts, rcnt_reg(2, RCNT_TARGET), 0xffff);
    qtest_writel(qts, rcnt_reg(2, RCNT_MODE), RCNT_OVF_IRQ);
    qtest_clock_step(qts, 1777000);
    g_assert_cmphex(iop_stat(qts), ==, 0);
    qtest_clock_step(qts, 1000);
    g_assert_cmphex(iop_stat(qts), ==, BIT(6));
    g_assert_cmphex(qtest_readl(qts, rcnt_reg(2, RCNT_MODE)) &
                    (RCNT_TGT_FLAG | RCNT_OVF_FLAG), ==,
                    RCNT_TGT_FLAG | RCNT_OVF_FLAG);
    qtest_writel(qts, rcnt_reg(2, RCNT_MODE), 0);
    qtest_writel(qts, EE_IOP_INTC + IOP_INTC_STAT, 0);
    qtest_writel(qts, rcnt_reg(0, RCNT_COUNT), 0x12345);
    g_assert_cmphex(qtest_readl(qts, rcnt_reg(0, RCNT_COUNT)), ==, 0x2345);
    qtest_writel(qts, rcnt_reg(0, RCNT_TARGET), 0x10100);
    g_assert_cmphex(qtest_readl(qts, rcnt_reg(0, RCNT_TARGET)), ==, 0x100);
    qtest_writel(qts, rcnt_reg(2, RCNT_TARGET), 0);
    qtest_writel(qts, rcnt_reg(2, RCNT_MODE), RCNT_TGT_IRQ);
    qtest_clock_step(qts, 1778000);
    g_assert_cmphex(iop_stat(qts), ==, BIT(6));
    g_assert_cmphex(qtest_readl(qts, rcnt_reg(2, RCNT_MODE)), ==,
                    RCNT_TGT_FLAG | RCNT_OVF_FLAG | RCNT_IRQ_EN |
                    RCNT_TGT_IRQ);
    qtest_writel(qts, rcnt_reg(2, RCNT_MODE), 0);
    qtest_writel(qts, EE_IOP_INTC + IOP_INTC_STAT, 0);

    /* The 32-bit counters overflow at 1 << 32, and have halfword access. */
    qtest_writel(qts, rcnt_reg(3, RCNT_MODE), RCNT_OVF_IRQ);
    qtest_writel(qts, rcnt_reg(3, RCNT_COUNT), 0xffffff00);
    g_assert_cmphex(qtest_readl(qts, rcnt_reg(3, RCNT_COUNT)), ==,
                    0xffffff00);
    g_assert_cmphex(qtest_readw(qts, rcnt_reg(3, RCNT_COUNT_HI)), ==, 0xffff);
    qtest_clock_step(qts, 7000);
    g_assert_cmphex(iop_stat(qts), ==, BIT(14));
    g_assert_cmphex(qtest_readl(qts, rcnt_reg(3, RCNT_COUNT)), ==, 2);
    g_assert_cmphex(qtest_readl(qts, rcnt_reg(3, RCNT_MODE)), ==,
                    RCNT_OVF_FLAG | RCNT_IRQ_EN | RCNT_OVF_IRQ);
    qtest_writel(qts, rcnt_reg(3, RCNT_MODE), 0);
    qtest_writel(qts, EE_IOP_INTC + IOP_INTC_STAT, 0);
    qtest_writel(qts, rcnt_reg(3, RCNT_COUNT), 0x5678);
    qtest_writew(qts, rcnt_reg(3, RCNT_COUNT_HI), 0x1234);
    g_assert_cmphex(qtest_readl(qts, rcnt_reg(3, RCNT_COUNT)), ==,
                    0x12340000);
    qtest_writew(qts, rcnt_reg(5, RCNT_TARGET_HI), 0x5678);
    g_assert_cmphex(qtest_readl(qts, rcnt_reg(5, RCNT_TARGET)), ==,
                    0x56780000);
    g_assert_cmphex(qtest_readw(qts, rcnt_reg(5, RCNT_TARGET_HI)), ==, 0x5678);
    qtest_writew(qts, rcnt_reg(0, RCNT_COUNT_HI), 0x1234);
    g_assert_cmphex(qtest_readw(qts, rcnt_reg(0, RCNT_COUNT_HI)), ==, 0);

    /* Clock sources: 100 us is 3686 cycles. */
    qtest_writel(qts, rcnt_reg(0, RCNT_MODE), RCNT_EXT);
    qtest_writel(qts, rcnt_reg(2, RCNT_MODE), RCNT_DIV8);
    for (int i = 0; i < 4; i++) {
        qtest_writel(qts, rcnt_reg(4, RCNT_MODE), RCNT_PRESCALE(i));
        qtest_clock_step(qts, 100000);
        g_assert_cmphex(qtest_readl(qts, rcnt_reg(4, RCNT_COUNT)), ==,
                        iop_rcnt_prescaled[i]);
    }
    g_assert_cmphex(qtest_readl(qts, rcnt_reg(0, RCNT_COUNT)), ==, 5400);
    g_assert_cmphex(qtest_readl(qts, rcnt_reg(2, RCNT_COUNT)), ==, 1843);

    /* Counters 1 and 3 count horizontal blanks. */
    qtest_writel(qts, rcnt_reg(1, RCNT_MODE), RCNT_EXT);
    qtest_writel(qts, rcnt_reg(3, RCNT_MODE), RCNT_EXT);
    qtest_clock_step(qts, 1000000);
    g_assert_cmphex(qtest_readl(qts, rcnt_reg(1, RCNT_COUNT)), ==, 15);
    g_assert_cmphex(qtest_readl(qts, rcnt_reg(3, RCNT_COUNT)), ==, 15);

    /* Gate modes 0 and 2 stop counter 5; modes 1 and 3 let it run. */
    for (int gm = 0; gm < 4; gm++) {
        qtest_writel(qts, rcnt_reg(5, RCNT_MODE), RCNT_GATE | (gm << 1));
        qtest_clock_step(qts, 100000);
        g_assert_cmphex(qtest_readl(qts, rcnt_reg(5, RCNT_COUNT)), ==,
                        (gm & 1) ? 3686 : 0);
    }

    qtest_system_reset(qts);
    for (int n = 0; n < 6; n++) {
        g_assert_cmphex(qtest_readl(qts, rcnt_reg(n, RCNT_MODE)), ==,
                        RCNT_IRQ_EN);
        g_assert_cmphex(qtest_readl(qts, rcnt_reg(n, RCNT_COUNT)), ==, 0);
        g_assert_cmphex(qtest_readl(qts, rcnt_reg(n, RCNT_TARGET)), ==, 0);
    }
    qtest_quit(qts);
}

/* SSBUS stores its delay and address registers; ICFG interrupts the EE. */
static void test_iop_ssbus(void)
{
    QTestState *qts = ps2_boot(make_bios(true, BIOS_TEST_SIZE));

    for (int i = 0; i < IOP_SSBUS_REGS; i++) {
        qtest_writel(qts, EE_IOP_SSBUS + i * 4, 0x11110000 + i);
        qtest_writel(qts, EE_IOP_SSBUS2 + i * 4, 0x22220000 + i);
    }
    for (int i = 0; i < IOP_SSBUS_REGS; i++) {
        g_assert_cmphex(qtest_readl(qts, EE_IOP_SSBUS + i * 4), ==,
                        0x11110000 + i);
        g_assert_cmphex(qtest_readl(qts, EE_IOP_SSBUS2 + i * 4), ==,
                        0x22220000 + i);
    }
    qtest_writeb(qts, EE_IOP_SSBUS2 + 0x21, 0xab);
    g_assert_cmphex(qtest_readl(qts, EE_IOP_SSBUS2 + 0x20), ==, 0x2222ab08);
    g_assert_cmphex(qtest_readw(qts, EE_IOP_SSBUS + 0x22), ==, 0x1111);

    /* Each halfword or word write of ICFG bit 1 raises EE INTC line 1. */
    g_assert_cmphex(qtest_readl(qts, EE_INTC_STAT) & BIT(INTC_SBUS), ==, 0);
    qtest_writel(qts, EE_IOP_ICFG, (uint32_t)~ICFG_SBUS_IRQ);
    g_assert_cmphex(qtest_readl(qts, EE_INTC_STAT) & BIT(INTC_SBUS), ==, 0);
    g_assert_cmphex(qtest_readl(qts, EE_IOP_ICFG), ==,
                    (uint32_t)~ICFG_SBUS_IRQ);
    qtest_writeb(qts, EE_IOP_ICFG, ICFG_SBUS_IRQ);
    qtest_writew(qts, EE_IOP_ICFG + 2, ICFG_SBUS_IRQ);
    g_assert_cmphex(qtest_readl(qts, EE_INTC_STAT) & BIT(INTC_SBUS), ==, 0);
    for (int i = 0; i < 2; i++) {
        if (i) {
            qtest_writew(qts, EE_IOP_ICFG, ICFG_SBUS_IRQ);
        } else {
            qtest_writel(qts, EE_IOP_ICFG, ICFG_SBUS_IRQ);
        }
        g_assert_cmphex(qtest_readl(qts, EE_INTC_STAT) & BIT(INTC_SBUS), ==,
                        BIT(INTC_SBUS));
        qtest_writel(qts, EE_INTC_STAT, BIT(INTC_SBUS));
        g_assert_cmphex(qtest_readl(qts, EE_INTC_STAT) & BIT(INTC_SBUS), ==, 0);
    }
    g_assert_cmphex(qtest_readl(qts, EE_IOP_ICFG), ==, ICFG_SBUS_IRQ);

    qtest_system_reset(qts);
    g_assert_cmphex(qtest_readl(qts, EE_IOP_SSBUS), ==, 0);
    g_assert_cmphex(qtest_readl(qts, EE_IOP_SSBUS2 + 0x20), ==, 0);
    g_assert_cmphex(qtest_readl(qts, EE_IOP_ICFG), ==, 0);
    qtest_quit(qts);
}

static void test_iop_intc(void)
{
    QTestState *qts = ps2_boot(make_bios(true, BIOS_TEST_SIZE));
    uint32_t vblank = BIT(IOP_INTC_VBLANK_START) | BIT(IOP_INTC_VBLANK_END);

    g_assert_cmphex(qtest_readl(qts, EE_IOP_INTC + IOP_INTC_STAT), ==, 0);
    g_assert_cmphex(qtest_readl(qts, EE_IOP_INTC + 0x0c), ==, 0);
    qtest_writel(qts, EE_IOP_INTC + IOP_INTC_MASK, 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, EE_IOP_INTC + IOP_INTC_MASK), ==,
                    IOP_INTC_LINES);
    qtest_writel(qts, EE_IOP_INTC + IOP_INTC_STAT, 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, EE_IOP_INTC + IOP_INTC_STAT), ==, 0);

    /* Both interrupt controllers latch the start and the end of vblank. */
    qtest_clock_step(qts, 20 * 1000 * 1000);
    g_assert_cmphex(qtest_readl(qts, EE_IOP_INTC + IOP_INTC_STAT), ==,
                    vblank);
    g_assert_cmphex(qtest_readb(qts, EE_IOP_INTC + IOP_INTC_STAT + 1), ==,
                    vblank >> 8);
    g_assert_cmphex(qtest_readl(qts, EE_INTC_STAT) &
                    (BIT(INTC_VBLANK_START) | BIT(INTC_VBLANK_END)), ==,
                    BIT(INTC_VBLANK_START) | BIT(INTC_VBLANK_END));

    /* I_CTRL enables the request to IP2 of the IOP; reading it disables. */
    g_assert_cmphex(cpu_cause(qts, 1) & CAUSE_IP2, ==, 0);
    qtest_writel(qts, EE_IOP_INTC + IOP_INTC_CTRL, 0xffffffff);
    g_assert_cmphex(cpu_cause(qts, 1) & CAUSE_IP2, ==, CAUSE_IP2);
    g_assert_cmphex(cpu_cause(qts, 0) & CAUSE_IP2, ==, 0);
    g_assert_cmphex(qtest_readl(qts, EE_IOP_INTC + IOP_INTC_CTRL), ==, 1);
    g_assert_cmphex(cpu_cause(qts, 1) & CAUSE_IP2, ==, 0);
    g_assert_cmphex(qtest_readw(qts, EE_IOP_INTC + IOP_INTC_CTRL), ==, 0);

    /* Narrow reads of upper bytes of I_CTRL also disable interrupts. */
    qtest_writeb(qts, EE_IOP_INTC + IOP_INTC_CTRL, 1);
    g_assert_cmphex(cpu_cause(qts, 1) & CAUSE_IP2, ==, CAUSE_IP2);
    g_assert_cmphex(qtest_readb(qts, EE_IOP_INTC + IOP_INTC_CTRL + 1), ==, 0);
    g_assert_cmphex(cpu_cause(qts, 1) & CAUSE_IP2, ==, 0);
    qtest_writeb(qts, EE_IOP_INTC + IOP_INTC_CTRL, 1);
    g_assert_cmphex(qtest_readw(qts, EE_IOP_INTC + IOP_INTC_CTRL + 2), ==, 0);
    g_assert_cmphex(cpu_cause(qts, 1) & CAUSE_IP2, ==, 0);

    /* I_MASK gates the request. */
    qtest_writeb(qts, EE_IOP_INTC + IOP_INTC_CTRL, 1);
    qtest_writel(qts, EE_IOP_INTC + IOP_INTC_MASK, 0);
    g_assert_cmphex(cpu_cause(qts, 1) & CAUSE_IP2, ==, 0);
    qtest_writel(qts, EE_IOP_INTC + IOP_INTC_MASK,
                 BIT(IOP_INTC_VBLANK_END));
    g_assert_cmphex(cpu_cause(qts, 1) & CAUSE_IP2, ==, CAUSE_IP2);

    /* Writing 0 to an I_STAT bit acknowledges it, in the written bytes only. */
    qtest_writew(qts, EE_IOP_INTC + IOP_INTC_STAT + 2, 0);
    qtest_writew(qts, EE_IOP_INTC + IOP_INTC_STAT, 0xfffe);
    g_assert_cmphex(qtest_readl(qts, EE_IOP_INTC + IOP_INTC_STAT), ==,
                    BIT(IOP_INTC_VBLANK_END));
    g_assert_cmphex(cpu_cause(qts, 1) & CAUSE_IP2, ==, CAUSE_IP2);
    qtest_writeb(qts, EE_IOP_INTC + IOP_INTC_STAT + 1, 0xff);
    g_assert_cmphex(qtest_readl(qts, EE_IOP_INTC + IOP_INTC_STAT), ==,
                    BIT(IOP_INTC_VBLANK_END));
    qtest_writeb(qts, EE_IOP_INTC + IOP_INTC_STAT + 1, 0xf7);
    g_assert_cmphex(qtest_readl(qts, EE_IOP_INTC + IOP_INTC_STAT), ==, 0);
    g_assert_cmphex(cpu_cause(qts, 1) & CAUSE_IP2, ==, 0);

    /* The USB host controller interrupts the IOP and DMAs HCCA in IOP RAM. */
    qtest_writel(qts, EE_IOP_RAM_BASE + 0x10080, 0);
    qtest_writel(qts, EE_OHCI_BASE + OHCI_HCCA, 0x10000);
    qtest_writel(qts, EE_OHCI_BASE + OHCI_INTR_ENABLE, OHCI_INTR_SF);
    qtest_writel(qts, EE_OHCI_BASE + OHCI_CONTROL, OHCI_OPERATIONAL);
    qtest_clock_step(qts, 2 * 1000 * 1000);
    g_assert_cmphex(qtest_readl(qts, EE_IOP_INTC + IOP_INTC_STAT) &
                    BIT(IOP_INTC_USB), ==, BIT(IOP_INTC_USB));
    g_assert_cmpuint(qtest_readw(qts, EE_IOP_RAM_BASE + 0x10080), >=, 1);

    /* A line that stays asserted is latched once. */
    qtest_writel(qts, EE_IOP_INTC + IOP_INTC_STAT,
                 (uint32_t)~BIT(IOP_INTC_USB));
    qtest_clock_step(qts, 2 * 1000 * 1000);
    g_assert_cmphex(qtest_readl(qts, EE_IOP_INTC + IOP_INTC_STAT) &
                    BIT(IOP_INTC_USB), ==, 0);
    qtest_writel(qts, EE_OHCI_BASE + OHCI_INTR_STATUS, OHCI_INTR_SF);
    qtest_clock_step(qts, 2 * 1000 * 1000);
    g_assert_cmphex(qtest_readl(qts, EE_IOP_INTC + IOP_INTC_STAT) &
                    BIT(IOP_INTC_USB), ==, BIT(IOP_INTC_USB));

    qtest_system_reset(qts);
    g_assert_cmphex(qtest_readl(qts, EE_IOP_INTC + IOP_INTC_STAT), ==, 0);
    g_assert_cmphex(qtest_readl(qts, EE_IOP_INTC + IOP_INTC_MASK), ==, 0);
    g_assert_cmphex(qtest_readl(qts, EE_IOP_INTC + IOP_INTC_CTRL), ==, 0);
    qtest_quit(qts);
}

/* Wait for IOP code to leave a nonzero word in IOP RAM. */
static void wait_iop_word(QTestState *qts, uint32_t offset)
{
    gint64 end = g_get_monotonic_time() + PRID_TIMEOUT_US;

    while (qtest_readl(qts, EE_IOP_RAM_BASE + offset) == 0) {
        if (g_get_monotonic_time() > end) {
            g_autofree char *regs = qtest_hmp(qts, "info registers -a");

            g_test_message("guest did not finish: %s", regs);
            g_assert_not_reached();
        }
        g_usleep(10 * 1000);
    }
}

/* Both CPUs run the reset code, which tells them apart by PRId. */
static void test_prid_split(void)
{
    QTestState *qts = ps2_boot_args(make_prid_bios(prid_iop,
                                                   ARRAY_SIZE(prid_iop)),
                                    "-accel tcg");

    wait_iop_word(qts, PRID_DONE);
    g_assert_cmphex(qtest_readl(qts, PRID_RESULT), ==, 0x2e20);
    g_assert_cmphex(qtest_readl(qts, EE_IOP_RAM_BASE + PRID_RESULT), ==,
                    0x1f);
    /* Status after reset: BEV */
    g_assert_cmphex(qtest_readl(qts, EE_IOP_RAM_BASE + PRID_RESULT + 4), ==,
                    0x00400000);
    /* An interrupt on IP2, from vblank start, with IEc pushed to IEp */
    g_assert_cmphex(qtest_readl(qts, EE_IOP_RAM_BASE + PRID_RESULT + 8) &
                    0xff7c, ==, CAUSE_IP2);
    g_assert_cmphex(qtest_readl(qts, EE_IOP_RAM_BASE + PRID_RESULT + 0xc) &
                    BIT(IOP_INTC_VBLANK_START), ==, BIT(IOP_INTC_VBLANK_START));
    g_assert_cmphex(qtest_readl(qts, EE_IOP_RAM_BASE + PRID_RESULT + 0x10), ==,
                    PRID_IOP_LOOP);
    g_assert_cmphex(qtest_readl(qts, EE_IOP_RAM_BASE + PRID_RESULT + 0x14), ==,
                    0x00400404);

    /* A system reset restarts both CPUs at the reset vector. */
    qtest_writel(qts, PRID_RESULT, 0);
    qtest_writel(qts, EE_IOP_RAM_BASE + PRID_DONE, 0);
    qtest_system_reset(qts);
    wait_iop_word(qts, PRID_DONE);
    g_assert_cmphex(qtest_readl(qts, PRID_RESULT), ==, 0x2e20);
    qtest_quit(qts);
}

/* The registers and the interrupt of the IOP DMA controller. */
static void test_iop_dma(void)
{
    QTestState *qts = ps2_boot(make_bios(true, BIOS_TEST_SIZE));
    uint32_t ch0 = IOP_DMA_CH(EE_IOP_DMA1, 0);
    uint32_t sif0 = IOP_DMA_CH(EE_IOP_DMA2, IOP_DMA_SIF0);
    uint32_t unused = IOP_DMA_CH(EE_IOP_DMA2, 6);
    uint32_t dicr = IOP_DICR_MASK(0) | IOP_DICR_MASTER;

    g_assert_cmphex(qtest_readl(qts, EE_IOP_DMA1 + IOP_DMA_DPCR), ==,
                    IOP_DMA_DPCR_RESET);
    g_assert_cmphex(qtest_readl(qts, EE_IOP_DMA2 + IOP_DMA_DPCR), ==,
                    IOP_DMA_DPCR_RESET);
    g_assert_cmphex(qtest_readl(qts, EE_IOP_DMA1 + IOP_DMA_DICR), ==, 0);

    /* A channel does not start without its DPCR enable bit; MADR is 24-bit. */
    qtest_writel(qts, ch0 + IOP_DMA_MADR, 0xff001234);
    qtest_writel(qts, ch0 + IOP_DMA_CHCR, IOP_DMA_CHCR_START);
    g_assert_cmphex(qtest_readl(qts, ch0 + IOP_DMA_MADR), ==, 0x1234);
    g_assert_cmphex(qtest_readl(qts, ch0 + IOP_DMA_CHCR), ==,
                    IOP_DMA_CHCR_START);
    qtest_writel(qts, ch0 + IOP_DMA_CHCR, 0);

    /* A channel without a device ends at once and flags its end. */
    qtest_writel(qts, EE_IOP_DMA1 + IOP_DMA_DICR, dicr);
    qtest_writel(qts, EE_IOP_DMA1 + IOP_DMA_DPCR,
                 IOP_DMA_DPCR_RESET | IOP_DPCR_EN(0));
    qtest_writel(qts, ch0 + IOP_DMA_CHCR, IOP_DMA_CHCR_START);
    g_assert_cmphex(qtest_readl(qts, ch0 + IOP_DMA_CHCR), ==, 0);
    g_assert_cmphex(qtest_readl(qts, EE_IOP_DMA1 + IOP_DMA_DICR), ==,
                    dicr | IOP_DICR_FLAG(0) | IOP_DICR_IRQ);
    g_assert_cmphex(qtest_readl(qts, EE_IOP_INTC + IOP_INTC_STAT), ==,
                    BIT(IOP_INTC_DMA));

    /* Writing 1 to a flag clears it. */
    qtest_writel(qts, EE_IOP_INTC + IOP_INTC_STAT, 0);
    qtest_writel(qts, EE_IOP_DMA1 + IOP_DMA_DICR, dicr | IOP_DICR_FLAG(1));
    g_assert_cmphex(qtest_readl(qts, EE_IOP_DMA1 + IOP_DMA_DICR), ==,
                    dicr | IOP_DICR_FLAG(0) | IOP_DICR_IRQ);
    qtest_writel(qts, EE_IOP_DMA1 + IOP_DMA_DICR, dicr | IOP_DICR_FLAG(0));
    g_assert_cmphex(qtest_readl(qts, EE_IOP_DMA1 + IOP_DMA_DICR), ==, dicr);

    /* DICR bit 15 forces the interrupt. */
    qtest_writel(qts, EE_IOP_DMA1 + IOP_DMA_DICR, IOP_DICR_FORCE);
    g_assert_cmphex(qtest_readl(qts, EE_IOP_DMA1 + IOP_DMA_DICR), ==,
                    IOP_DICR_FORCE | IOP_DICR_IRQ);
    g_assert_cmphex(qtest_readl(qts, EE_IOP_INTC + IOP_INTC_STAT), ==,
                    BIT(IOP_INTC_DMA));
    qtest_writel(qts, EE_IOP_DMA1 + IOP_DMA_DICR, 0);
    qtest_writel(qts, EE_IOP_INTC + IOP_INTC_STAT, 0);

    /* Without its mask bit, a channel ends without a flag. */
    qtest_writel(qts, ch0 + IOP_DMA_CHCR, IOP_DMA_CHCR_START);
    g_assert_cmphex(qtest_readl(qts, ch0 + IOP_DMA_CHCR), ==, 0);
    g_assert_cmphex(qtest_readl(qts, EE_IOP_DMA1 + IOP_DMA_DICR), ==, 0);

    /*
     * The SIF channels flag their end whatever the mask, and DICR bit 23
     * enables the interrupts of the second bank as well.
     */
    qtest_writel(qts, EE_IOP_DMA2 + IOP_DMA_DPCR,
                 IOP_DMA_DPCR_RESET | IOP_DPCR_EN(IOP_DMA_SIF0) |
                 IOP_DPCR_EN(6));
    qtest_writel(qts, sif0 + IOP_DMA_CHCR, IOP_DMA_CHCR_START);
    g_assert_cmphex(qtest_readl(qts, sif0 + IOP_DMA_CHCR), ==, 0);
    g_assert_cmphex(qtest_readl(qts, EE_IOP_DMA2 + IOP_DMA_DICR), ==,
                    IOP_DICR_FLAG(IOP_DMA_SIF0));
    g_assert_cmphex(qtest_readl(qts, EE_IOP_DMA1 + IOP_DMA_DICR), ==, 0);
    g_assert_cmphex(qtest_readl(qts, EE_IOP_INTC + IOP_INTC_STAT), ==, 0);
    qtest_writel(qts, EE_IOP_DMA1 + IOP_DMA_DICR, IOP_DICR_MASTER);
    g_assert_cmphex(qtest_readl(qts, EE_IOP_DMA1 + IOP_DMA_DICR), ==,
                    IOP_DICR_MASTER | IOP_DICR_IRQ);
    g_assert_cmphex(qtest_readl(qts, EE_IOP_INTC + IOP_INTC_STAT), ==,
                    BIT(IOP_INTC_DMA));
    qtest_writel(qts, EE_IOP_DMA2 + IOP_DMA_DICR, IOP_DICR_FLAG(IOP_DMA_SIF0));
    g_assert_cmphex(qtest_readl(qts, EE_IOP_DMA2 + IOP_DMA_DICR), ==, 0);
    g_assert_cmphex(qtest_readl(qts, EE_IOP_DMA1 + IOP_DMA_DICR), ==,
                    IOP_DICR_MASTER);

    /* Narrow accesses keep the other bytes; only their own flags clear. */
    qtest_writew(qts, EE_IOP_DMA2 + IOP_DMA_DPCR, 0);
    g_assert_cmphex(qtest_readl(qts, EE_IOP_DMA2 + IOP_DMA_DPCR), ==,
                    (IOP_DMA_DPCR_RESET | IOP_DPCR_EN(IOP_DMA_SIF0) |
                     IOP_DPCR_EN(6)) & 0xffff0000);
    g_assert_cmphex(qtest_readb(qts, EE_IOP_DMA2 + IOP_DMA_DPCR + 3), ==, 0xf);
    qtest_writew(qts, EE_IOP_DMA2 + IOP_DMA_DPCR, IOP_DPCR_EN(IOP_DMA_SIF0));
    qtest_writel(qts, EE_IOP_DMA2 + IOP_DMA_DICR, IOP_DICR_MASK(IOP_DMA_SIF0));
    qtest_writel(qts, sif0 + IOP_DMA_CHCR, IOP_DMA_CHCR_START);
    qtest_writeb(qts, EE_IOP_DMA2 + IOP_DMA_DICR + 1, 0);
    g_assert_cmphex(qtest_readl(qts, EE_IOP_DMA2 + IOP_DMA_DICR), ==,
                    IOP_DICR_MASK(IOP_DMA_SIF0) | IOP_DICR_FLAG(IOP_DMA_SIF0));
    qtest_writeb(qts, EE_IOP_DMA2 + IOP_DMA_DICR + 3, 1 << IOP_DMA_SIF0);
    g_assert_cmphex(qtest_readl(qts, EE_IOP_DMA2 + IOP_DMA_DICR), ==,
                    IOP_DICR_MASK(IOP_DMA_SIF0));
    g_assert_cmphex(qtest_readl(qts, EE_IOP_DMA1 + IOP_DMA_DICR), ==,
                    IOP_DICR_MASTER);

    /* DICR2 drops reserved bits 13..15, 22..23 and 30..31. */
    qtest_writel(qts, EE_IOP_DMA2 + IOP_DMA_DICR, 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, EE_IOP_DMA2 + IOP_DMA_DICR), ==, 0x3f1fff);

    /* The last slot of the second bank holds values but never starts. */
    qtest_writel(qts, unused + IOP_DMA_MADR, 0x5678);
    qtest_writel(qts, unused + IOP_DMA_CHCR, IOP_DMA_CHCR_START);
    g_assert_cmphex(qtest_readl(qts, unused + IOP_DMA_MADR), ==, 0x5678);
    g_assert_cmphex(qtest_readl(qts, unused + IOP_DMA_CHCR), ==,
                    IOP_DMA_CHCR_START);

    /* Only the second bank has DMACEN and DMACINTEN. */
    qtest_writel(qts, EE_IOP_DMA2 + IOP_DMA_DMACEN, 0xffffffff);
    qtest_writel(qts, EE_IOP_DMA2 + IOP_DMA_DMACINTEN, 0x12345678);
    g_assert_cmphex(qtest_readl(qts, EE_IOP_DMA2 + IOP_DMA_DMACEN), ==, 1);
    g_assert_cmphex(qtest_readl(qts, EE_IOP_DMA2 + IOP_DMA_DMACINTEN), ==,
                    0x12345678);
    g_assert_cmphex(qtest_readl(qts, EE_IOP_DMA1 + IOP_DMA_DMACEN), ==, 0);

    qtest_system_reset(qts);
    g_assert_cmphex(qtest_readl(qts, EE_IOP_DMA2 + IOP_DMA_DPCR), ==,
                    IOP_DMA_DPCR_RESET);
    g_assert_cmphex(qtest_readl(qts, EE_IOP_DMA1 + IOP_DMA_DICR), ==, 0);
    g_assert_cmphex(qtest_readl(qts, EE_IOP_DMA2 + IOP_DMA_DICR), ==, 0);
    g_assert_cmphex(qtest_readl(qts, EE_IOP_DMA2 + IOP_DMA_DMACEN), ==, 0);
    g_assert_cmphex(qtest_readl(qts, unused + IOP_DMA_CHCR), ==, 0);
    qtest_quit(qts);
}

/* The IOP side of the SIF registers, against the EE side. */
static void test_sif_iop(void)
{
    QTestState *qts = ps2_boot_args(make_prid_bios(sif_iop,
                                                   ARRAY_SIZE(sif_iop)),
                                    "-accel tcg");

    /* The IOP code only reads until the EE sets CMDINIT. */
    g_assert_cmphex(qtest_readl(qts, EE_SIF_BD6), ==, SIF_BD6_RESET);
    qtest_writel(qts, EE_SIF_SMCOM, 0xdead);
    qtest_writel(qts, EE_SIF_MSCOM, SIF_MSCOM_VALUE);
    qtest_writel(qts, EE_SIF_MSFLAG, SIF_CMDINIT | 1);
    wait_iop_word(qts, SIF_STAGE1_DONE);

    /* What the IOP read: BD6, CTRL, MSCOM, MSFLG, CTRL x3, SMCOM */
    g_assert_cmphex(qtest_readl(qts, EE_IOP_RAM_BASE + SIF_RESULT), ==, 0);
    g_assert_cmphex(qtest_readl(qts, EE_IOP_RAM_BASE + SIF_RESULT + 4), ==,
                    SIF_CTRL_IOP);
    g_assert_cmphex(qtest_readl(qts, EE_IOP_RAM_BASE + SIF_RESULT + 8), ==,
                    SIF_MSCOM_VALUE);
    g_assert_cmphex(qtest_readl(qts, EE_IOP_RAM_BASE + SIF_RESULT + 0xc), ==,
                    1);
    g_assert_cmphex(qtest_readl(qts, EE_IOP_RAM_BASE + SIF_RESULT + 0x10), ==,
                    SIF_CTRL_IOP | 0x2020);
    g_assert_cmphex(qtest_readl(qts, EE_IOP_RAM_BASE + SIF_RESULT + 0x14), ==,
                    SIF_CTRL_IOP | 0x2000);
    g_assert_cmphex(qtest_readl(qts, EE_IOP_RAM_BASE + SIF_RESULT + 0x18), ==,
                    SIF_CTRL_IOP | 0x2010);
    g_assert_cmphex(qtest_readl(qts, EE_IOP_RAM_BASE + SIF_RESULT + 0x1c), ==,
                    0);

    /* What the IOP wrote: MSCOM is read-only, its BD6 write clears it. */
    g_assert_cmphex(qtest_readl(qts, EE_SIF_MSCOM), ==, SIF_MSCOM_VALUE);
    g_assert_cmphex(qtest_readl(qts, EE_SIF_SMCOM), ==, SIF_SMCOM_VALUE);
    g_assert_cmphex(qtest_readl(qts, EE_SIF_MSFLAG), ==, 1);
    g_assert_cmphex(qtest_readl(qts, EE_SIF_SMFLAG), ==, SMFLAG_IOP_UP);
    g_assert_cmphex(qtest_readl(qts, EE_SIF_CTRL), ==, SIF_CTRL_EE | 0x2010);
    g_assert_cmphex(qtest_readl(qts, EE_SIF_BD6), ==, 0);

    /* The EE keeps only bit 8 of its CTRL writes, and clears SMFLG bits. */
    qtest_writel(qts, EE_SIF_CTRL, 0x120);
    qtest_writel(qts, EE_SIF_SMFLAG, SIF_CMDINIT);
    g_assert_cmphex(qtest_readl(qts, EE_SIF_SMFLAG), ==,
                    SIF_SIFINIT | SIF_BOOTEND);
    qtest_writel(qts, EE_SIF_MSFLAG, SIF_BOOTEND);
    wait_iop_word(qts, SIF_STAGE2_CTRL);
    g_assert_cmphex(qtest_readl(qts, EE_IOP_RAM_BASE + SIF_STAGE2_CTRL), ==,
                    SIF_CTRL_IOP | 0x2110);

    qtest_system_reset(qts);
    g_assert_cmphex(qtest_readl(qts, EE_SIF_MSCOM), ==, 0);
    g_assert_cmphex(qtest_readl(qts, EE_SIF_SMCOM), ==, 0);
    g_assert_cmphex(qtest_readl(qts, EE_SIF_MSFLAG), ==, 0);
    g_assert_cmphex(qtest_readl(qts, EE_SIF_SMFLAG), ==, 0);
    g_assert_cmphex(qtest_readl(qts, EE_SIF_CTRL), ==, SIF_CTRL_EE);
    g_assert_cmphex(qtest_readl(qts, EE_SIF_BD6), ==, SIF_BD6_RESET);
    qtest_quit(qts);
}

/* The EE side of the SIF registers. */
static void test_sif_ee(void)
{
    QTestState *qts = ps2_boot(make_bios(true, BIOS_TEST_SIZE));

    g_assert_cmphex(qtest_readl(qts, EE_SIF_CTRL), ==, SIF_CTRL_EE);
    g_assert_cmphex(qtest_readl(qts, EE_SIF_BD6), ==, SIF_BD6_RESET);
    /* SMCOM belongs to the IOP. */
    qtest_writel(qts, EE_SIF_MSCOM, SIF_MSCOM_VALUE);
    qtest_writel(qts, EE_SIF_SMCOM, SIF_SMCOM_VALUE);
    qtest_writel(qts, EE_SIF_BD6, 0xff);
    qtest_writel(qts, EE_SIF_CTRL, 0xff);
    g_assert_cmphex(qtest_readl(qts, EE_SIF_MSCOM), ==, SIF_MSCOM_VALUE);
    g_assert_cmphex(qtest_readl(qts, EE_SIF_SMCOM), ==, 0);
    g_assert_cmphex(qtest_readl(qts, EE_SIF_BD6), ==, 0xff);
    g_assert_cmphex(qtest_readl(qts, EE_SIF_CTRL), ==, SIF_CTRL_EE);
    /* The EE sets MSFLG bits. */
    qtest_writel(qts, EE_SIF_MSFLAG, 1);
    qtest_writel(qts, EE_SIF_MSFLAG, 2);
    g_assert_cmphex(qtest_readl(qts, EE_SIF_MSFLAG), ==, 3);

    qtest_system_reset(qts);
    g_assert_cmphex(qtest_readl(qts, EE_SIF_MSCOM), ==, 0);
    g_assert_cmphex(qtest_readl(qts, EE_SIF_MSFLAG), ==, 0);
    g_assert_cmphex(qtest_readl(qts, EE_SIF_BD6), ==, SIF_BD6_RESET);
    qtest_quit(qts);
}

#define SIF_EE_DST      0x00300000
#define SIF_EE_SRC      0x00310000
#define SIF_IOP_SRC     0x1000
#define SIF_IOP_TAGS    0x2000
#define SIF_IOP_DST     0x3000
/* More than the 128 words that a SIF FIFO holds */
#define SIF0_WORDS      162
#define SIF1_WORDS      160

/* SIF DMA from the IOP to the EE and back, through the FIFOs. */
static void test_sif_dma(void)
{
    QTestState *qts = ps2_boot(make_bios(true, BIOS_TEST_SIZE));
    uint32_t sif0 = IOP_DMA_CH(EE_IOP_DMA2, IOP_DMA_SIF0);
    uint32_t sif1 = IOP_DMA_CH(EE_IOP_DMA2, IOP_DMA_SIF1);
    static const uint32_t data[] = {
        0xd0, 0xd1, 0xd2, 0xd3, 0xd4, 0xd5,
    };
    /* The data address and word count, then the EE destination chain tag */
    static const uint32_t tag[] = {
        IOP_TAG_END | SIF_IOP_SRC, ARRAY_SIZE(data),
        EE_DMA_TAG_END | 2, SIF_EE_DST, 0, 0,
    };

    write_words(qts, EE_IOP_RAM_BASE + SIF_IOP_SRC, data, ARRAY_SIZE(data));
    write_words(qts, EE_IOP_RAM_BASE + SIF_IOP_TAGS, tag, ARRAY_SIZE(tag));
    qtest_writel(qts, EE_IOP_DMA2 + IOP_DMA_DPCR,
                 IOP_DMA_DPCR_RESET | IOP_DPCR_EN(IOP_DMA_SIF0));
    qtest_writel(qts, EE_IOP_DMA1 + IOP_DMA_DICR, IOP_DICR_MASTER);

    /* SIF0: the FIFO holds what the IOP sends until the EE takes it. */
    qtest_writel(qts, sif0 + IOP_DMA_TADR, SIF_IOP_TAGS);
    qtest_writel(qts, sif0 + IOP_DMA_CHCR, IOP_DMA_CHCR_START |
                 IOP_DMA_CHCR_TAG | IOP_DMA_CHCR_FROM_RAM);
    g_assert_cmphex(qtest_readl(qts, sif0 + IOP_DMA_CHCR), ==,
                    IOP_DMA_CHCR_TAG | IOP_DMA_CHCR_FROM_RAM);
    g_assert_cmphex(qtest_readl(qts, EE_IOP_DMA2 + IOP_DMA_DICR), ==,
                    IOP_DICR_FLAG(IOP_DMA_SIF0));
    g_assert_cmphex(qtest_readl(qts, EE_IOP_INTC + IOP_INTC_STAT), ==,
                    BIT(IOP_INTC_DMA));
    g_assert_cmphex(qtest_readl(qts, SIF_EE_DST), ==, 0);

    qtest_writel(qts, EE_DMAC_SIF0 + EE_DMAC_CHCR,
                 EE_DMA_CHCR_CHAIN | EE_DMA_CHCR_STR);
    g_assert_cmphex(qtest_readl(qts, EE_DMAC_SIF0 + EE_DMAC_CHCR) &
                    EE_DMA_CHCR_STR, ==, 0);
    g_assert_cmphex(qtest_readl(qts, EE_DMAC_STAT), ==, EE_D_STAT_SIF0);
    /* The partial quadword is padded from the one before. */
    assert_qword(qts, SIF_EE_DST, 0xd0, 0xd1, 0xd2, 0xd3);
    assert_qword(qts, SIF_EE_DST + 16, 0xd4, 0xd5, 0xd2, 0xd3);
    g_assert_cmphex(qtest_readl(qts, SIF_EE_DST + 32), ==, 0);

    /* The IOP stops on a full FIFO and goes on as the EE drains it. */
    for (int i = 0; i < SIF0_WORDS; i++) {
        qtest_writel(qts, EE_IOP_RAM_BASE + SIF_IOP_SRC + 0x100 + i * 4,
                     0x50000000 + i);
    }
    qtest_writel(qts, EE_IOP_RAM_BASE + SIF_IOP_TAGS + 0x100,
                 IOP_TAG_END | (SIF_IOP_SRC + 0x100));
    qtest_writel(qts, EE_IOP_RAM_BASE + SIF_IOP_TAGS + 0x104, SIF0_WORDS);
    qtest_writel(qts, EE_IOP_RAM_BASE + SIF_IOP_TAGS + 0x108,
                 EE_DMA_TAG_END | DIV_ROUND_UP(SIF0_WORDS, 4));
    qtest_writel(qts, EE_IOP_RAM_BASE + SIF_IOP_TAGS + 0x10c,
                 SIF_EE_DST + 0x1000);
    qtest_writel(qts, EE_IOP_DMA2 + IOP_DMA_DICR, IOP_DICR_FLAG(IOP_DMA_SIF0));
    qtest_writel(qts, EE_DMAC_STAT, EE_D_STAT_SIF0);
    /* The tag address has 24 bits. */
    qtest_writel(qts, sif0 + IOP_DMA_TADR,
                 0xff000000 | (SIF_IOP_TAGS + 0x100));
    qtest_writel(qts, sif0 + IOP_DMA_CHCR, IOP_DMA_CHCR_START |
                 IOP_DMA_CHCR_TAG | IOP_DMA_CHCR_FROM_RAM);
    g_assert_cmphex(qtest_readl(qts, sif0 + IOP_DMA_CHCR), ==,
                    IOP_DMA_CHCR_START | IOP_DMA_CHCR_TAG |
                    IOP_DMA_CHCR_FROM_RAM);
    g_assert_cmphex(qtest_readl(qts, EE_IOP_DMA2 + IOP_DMA_DICR), ==, 0);
    /* Starting a running channel again changes nothing. */
    qtest_writel(qts, sif0 + IOP_DMA_CHCR, IOP_DMA_CHCR_START |
                 IOP_DMA_CHCR_TAG | IOP_DMA_CHCR_FROM_RAM);

    qtest_writel(qts, EE_DMAC_SIF0 + EE_DMAC_CHCR,
                 EE_DMA_CHCR_CHAIN | EE_DMA_CHCR_STR);
    g_assert_cmphex(qtest_readl(qts, EE_DMAC_SIF0 + EE_DMAC_CHCR) &
                    EE_DMA_CHCR_STR, ==, 0);
    g_assert_cmphex(qtest_readl(qts, sif0 + IOP_DMA_CHCR), ==,
                    IOP_DMA_CHCR_TAG | IOP_DMA_CHCR_FROM_RAM);
    g_assert_cmphex(qtest_readl(qts, EE_IOP_DMA2 + IOP_DMA_DICR), ==,
                    IOP_DICR_FLAG(IOP_DMA_SIF0));
    for (int i = 0; i < SIF0_WORDS; i++) {
        g_assert_cmphex(qtest_readl(qts, SIF_EE_DST + 0x1000 + i * 4), ==,
                        0x50000000 + i);
    }
    g_assert_cmphex(qtest_readl(qts, SIF_EE_DST + 0x1000 + SIF0_WORDS * 4),
                    ==, 0x50000000 + SIF0_WORDS - 4);
    g_assert_cmphex(qtest_readl(qts, SIF_EE_DST + 0x1000 + SIF0_WORDS * 4 + 4),
                    ==, 0x50000000 + SIF0_WORDS - 3);
    g_assert_cmphex(qtest_readl(qts, SIF_EE_DST + 0x1000 + SIF0_WORDS * 4 + 8),
                    ==, 0);

    /*
     * SIF1: an EE source chain, with the IOP tag ahead of the data.  Its
     * RET tag without a return address ends it.
     */
    qtest_writel(qts, SIF_EE_SRC, EE_DMA_TAG_RET | (1 + SIF1_WORDS / 4));
    qtest_writel(qts, SIF_EE_SRC + 16, IOP_TAG_END | SIF_IOP_DST);
    qtest_writel(qts, SIF_EE_SRC + 20, SIF1_WORDS);
    for (int i = 0; i < SIF1_WORDS; i++) {
        qtest_writel(qts, SIF_EE_SRC + 32 + i * 4, 0x51000000 + i);
    }

    /*
     * The EE channel sends whatever CHCR.DIR says and stalls on a full
     * FIFO, which the IOP channel leaves alone until DPCR enables it.
     */
    qtest_writel(qts, sif1 + IOP_DMA_CHCR,
                 IOP_DMA_CHCR_START | IOP_DMA_CHCR_TAG);
    qtest_writel(qts, EE_DMAC_SIF1 + EE_DMAC_TADR, SIF_EE_SRC);
    qtest_writel(qts, EE_DMAC_SIF1 + EE_DMAC_CHCR,
                 EE_DMA_CHCR_CHAIN | EE_DMA_CHCR_TIE | EE_DMA_CHCR_STR);
    g_assert_cmphex(qtest_readl(qts, EE_DMAC_SIF1 + EE_DMAC_CHCR) &
                    EE_DMA_CHCR_STR, ==, EE_DMA_CHCR_STR);
    g_assert_cmphex(qtest_readl(qts, sif1 + IOP_DMA_CHCR), ==,
                    IOP_DMA_CHCR_START | IOP_DMA_CHCR_TAG);
    g_assert_cmphex(qtest_readl(qts, EE_IOP_RAM_BASE + SIF_IOP_DST), ==, 0);

    qtest_writel(qts, EE_IOP_DMA2 + IOP_DMA_DPCR,
                 IOP_DMA_DPCR_RESET | IOP_DPCR_EN(IOP_DMA_SIF0) |
                 IOP_DPCR_EN(IOP_DMA_SIF1));
    qtest_writel(qts, sif1 + IOP_DMA_CHCR,
                 IOP_DMA_CHCR_START | IOP_DMA_CHCR_TAG);
    g_assert_cmphex(qtest_readl(qts, sif1 + IOP_DMA_CHCR), ==,
                    IOP_DMA_CHCR_TAG);
    g_assert_cmphex(qtest_readl(qts, EE_DMAC_SIF1 + EE_DMAC_CHCR) &
                    EE_DMA_CHCR_STR, ==, 0);
    g_assert_cmphex(qtest_readl(qts, EE_DMAC_STAT), ==,
                    EE_D_STAT_SIF0 | EE_D_STAT_SIF1);
    g_assert_cmphex(qtest_readl(qts, EE_DMAC_SIF1 + EE_DMAC_TADR), ==,
                    SIF_EE_SRC);
    g_assert_cmphex(qtest_readl(qts, EE_IOP_DMA2 + IOP_DMA_DICR), ==,
                    IOP_DICR_FLAG(IOP_DMA_SIF0) | IOP_DICR_FLAG(IOP_DMA_SIF1));
    for (int i = 0; i < SIF1_WORDS; i++) {
        g_assert_cmphex(qtest_readl(qts, EE_IOP_RAM_BASE + SIF_IOP_DST + i * 4),
                        ==, 0x51000000 + i);
    }
    g_assert_cmphex(qtest_readl(qts, EE_IOP_RAM_BASE + SIF_IOP_DST +
                                SIF1_WORDS * 4), ==, 0);

    /* Unmapped TADR raises DICR.15 bus error and clears CHCR.START. */
    qtest_writel(qts, EE_IOP_DMA1 + IOP_DMA_DICR, 0);
    qtest_writel(qts, sif0 + IOP_DMA_TADR, 0x00800000);
    qtest_writel(qts, sif0 + IOP_DMA_CHCR, IOP_DMA_CHCR_START |
                 IOP_DMA_CHCR_TAG | IOP_DMA_CHCR_FROM_RAM);
    g_assert_cmphex(qtest_readl(qts, sif0 + IOP_DMA_CHCR) &
                    IOP_DMA_CHCR_START, ==, 0);
    g_assert_cmphex(qtest_readl(qts, EE_IOP_DMA1 + IOP_DMA_DICR) &
                    IOP_DICR_FORCE, ==, IOP_DICR_FORCE);
    qtest_quit(qts);
}

static void test_boot_bios(gconstpointer data)
{
    size_t size = GPOINTER_TO_SIZE(data);
    QTestState *qts = ps2_boot(make_bios(true, size));

    g_assert_cmphex(qtest_readl(qts, ROM0_BASE), ==, BIOS_RESET_CODE);
    g_assert_cmphex(qtest_readl(qts, ROM0_BASE + ROMDIR_OFFSET), ==,
                    ldl_le_p("RESE"));
    assert_reset_pc(qts);
    qtest_quit(qts);
}

static void test_boot_none(void)
{
    QTestState *qts = qtest_init("-M ps2");

    g_assert_cmphex(qtest_readl(qts, ROM0_BASE), ==, 0);
    qtest_quit(qts);
}

/*
 * QEMU refuses to start this machine with these arguments.  If it started,
 * its monitor would read "quit" and QEMU would exit 0.
 */
static void assert_fails_machine(const char *machine, const char *extra,
                                 const char *image, const char *msg)
{
    char *quit = write_tmp("quit\n", 5);
    g_autofree char *chardev = g_strdup_printf(
        "file,id=mon,path=/dev/null,input-path=%s", quit);
    g_autofree char *err = NULL;
    g_autoptr(GError) error = NULL;
    g_auto(GStrv) parts = NULL;
    g_autoptr(GPtrArray) argv = g_ptr_array_new();
    int status;
    bool ok;

    g_ptr_array_add(argv, (char *)qtest_qemu_binary(NULL));
    g_ptr_array_add(argv, (char *)"-M");
    g_ptr_array_add(argv, (char *)machine);
    if (extra) {
        parts = g_strsplit(extra, " ", -1);
        for (int i = 0; parts[i]; i++) {
            g_ptr_array_add(argv, parts[i]);
        }
    }
    if (image) {
        g_ptr_array_add(argv, (char *)"-kernel");
        g_ptr_array_add(argv, (char *)image);
    }
    g_ptr_array_add(argv, (char *)"-display");
    g_ptr_array_add(argv, (char *)"none");
    g_ptr_array_add(argv, (char *)"-nodefaults");
    g_ptr_array_add(argv, (char *)"-S");
    g_ptr_array_add(argv, (char *)"-chardev");
    g_ptr_array_add(argv, chardev);
    g_ptr_array_add(argv, (char *)"-object");
    g_ptr_array_add(argv, (char *)"monitor-hmp,id=hmp,chardev=mon");
    g_ptr_array_add(argv, NULL);

    ok = g_spawn_sync(NULL, (char **)argv->pdata, NULL,
                      G_SPAWN_STDOUT_TO_DEV_NULL, NULL, NULL, NULL, &err,
                      &status, &error);
    unlink(quit);
    g_free(quit);
    g_assert_true(ok);
    g_assert_false(g_spawn_check_exit_status(status, NULL));
    g_assert_nonnull(strstr(err, msg));
}

static void assert_fails_args(const char *extra, const char *image,
                              const char *msg)
{
    assert_fails_machine("ps2", extra, image, msg);
}

/* Wait for the EE to reach the kernel entry. */
static void wait_kernel(QTestState *qts)
{
    gint64 end = g_get_monotonic_time() + PRID_TIMEOUT_US;

    for (;;) {
        g_autofree char *regs = qtest_hmp(qts, "info registers 0");

        if (strstr(regs, KERNEL_PC)) {
            break;
        }
        g_assert_cmpint(g_get_monotonic_time(), <=, end);
        g_usleep(10 * 1000);
    }
}

/*
 * The IOP kernel of the lite BIOS boots the SIF from IOP RAM, then the EE
 * starts Linux.
 */
static void test_boot_elf(void)
{
    QTestState *qts = ps2_boot_args(make_kernel(kernel_code,
                                                ARRAY_SIZE(kernel_code)),
                                    "-accel tcg");

    wait_kernel(qts);
    g_assert_cmphex(qtest_readl(qts, EE_SIF_SMFLAG), ==, SMFLAG_IOP_UP);
    /* The IOP kernel of the lite BIOS runs from IOP RAM. */
    g_assert_cmphex(cpu_pc(qts, 1), <, LITE_BIOS_RAM);
    qtest_quit(qts);
}

/* The lite BIOS that QEMU loads for an ELF kernel. */
static uint8_t *lite_bios(void)
{
    QTestState *qts = ps2_start();
    uint8_t *rom = g_malloc(LITE_BIOS_SIZE);

    qtest_memread(qts, ROM0_BASE, rom, LITE_BIOS_SIZE);
    qtest_quit(qts);
    return rom;
}

/* The IOP entry jumps to code that runs in the unused space of RESET. */
static const uint32_t lite_bios_jump[] = {
    0x0bf00400, /* j 0xbfc01000 */
    0x00000000, /* nop */
};

/*
 * IOP code that sets SIFINIT and CMDINIT, then BOOTEND once the word at
 * LITE_BIOS_GO of IOP RAM is set, then counts at LITE_BIOS_COUNT
 */
static const uint32_t lite_bios_iop[] = {
    0x3c08bd00, /* lui t0, 0xbd00 */
    0x3c090003, /* lui t1, 0x3 */
    0xad090030, /* sw t1, 0x30(t0) */
    0x3c0aa000, /* lui t2, 0xa000 */
    0x8d490100, /* 1: lw t1, 0x100(t2) */
    0x00000000, /* nop */
    0x1120fffd, /* beqz t1, 1b */
    0x00000000, /* nop */
    0x3c090004, /* lui t1, 0x4 */
    0xad090030, /* sw t1, 0x30(t0) */
    0x256b0001, /* 2: addiu t3, t3, 1 */
    0xad4b0104, /* sw t3, 0x104(t2) */
    0x1000fffd, /* b 2b */
    0x00000000, /* nop */
};

/* The EE stage of the lite BIOS waits for the IOP to boot. */
static void test_lite_bios_wait(void)
{
    g_autofree uint8_t *rom = lite_bios();
    g_autofree char *bios = NULL;
    g_autofree char *args = NULL;
    g_autofree char *regs = NULL;
    gint64 end = g_get_monotonic_time() + PRID_TIMEOUT_US;
    uint32_t count;
    QTestState *qts;

    put_words(rom + LITE_BIOS_IOP, lite_bios_jump, ARRAY_SIZE(lite_bios_jump));
    put_words(rom + LITE_BIOS_FREE, lite_bios_iop, ARRAY_SIZE(lite_bios_iop));
    bios = write_tmp(rom, LITE_BIOS_SIZE);
    args = g_strdup_printf("-accel tcg -M ps2,litebios=%s", bios);
    qts = ps2_boot_args(make_kernel(kernel_code, ARRAY_SIZE(kernel_code)),
                        args);
    unlink(bios);

    while (qtest_readl(qts, EE_SIF_SMFLAG) != 0x30000) {
        g_assert_cmpint(g_get_monotonic_time(), <=, end);
        g_usleep(10 * 1000);
    }
    g_usleep(100 * 1000);
    regs = qtest_hmp(qts, "info registers 0");
    g_assert_nonnull(strstr(regs, "pc=0xffffffffbfc008"));
    g_assert_cmphex(qtest_readl(qts, EE_SIF_SMFLAG), ==, 0x30000);

    qtest_writel(qts, EE_IOP_RAM_BASE + LITE_BIOS_GO, 1);
    wait_kernel(qts);
    g_assert_cmphex(qtest_readl(qts, EE_SIF_SMFLAG), ==, SMFLAG_IOP_UP);
    /* The IOP goes on running. */
    count = qtest_readl(qts, EE_IOP_RAM_BASE + LITE_BIOS_COUNT);
    end = g_get_monotonic_time() + PRID_TIMEOUT_US;
    while (qtest_readl(qts, EE_IOP_RAM_BASE + LITE_BIOS_COUNT) == count) {
        g_assert_cmpint(g_get_monotonic_time(), <=, end);
        g_usleep(10 * 1000);
    }
    qtest_quit(qts);
}

/* QEMU refuses a litebios file that is truncated, or lacks header/ROMVER. */
static void test_lite_bios_bad(void)
{
    g_autofree uint8_t *rom = lite_bios();
    g_autofree char *kernel = make_kernel(kernel_code,
                                          ARRAY_SIZE(kernel_code));
    uint8_t *romver = memmem(rom, LITE_BIOS_SIZE, "ROMVER", 7);
    static const struct {
        uint32_t offset;
        uint8_t value;
    } bad[] = {
        { LITE_BIOS_HDR, 'Q' },
        { LITE_BIOS_HDR + 4, 2 },
        { 0, 'Q' },
    };
    g_autofree char *trunc_bios = NULL;
    g_autofree char *trunc_machine = NULL;

    g_assert_nonnull(romver);
    for (int i = 0; i < ARRAY_SIZE(bad); i++) {
        uint8_t *p = bad[i].offset ? rom + bad[i].offset : romver + 5;
        uint8_t good = *p;
        g_autofree char *bios = NULL;
        g_autofree char *machine = NULL;

        *p = bad[i].value;
        bios = write_tmp(rom, LITE_BIOS_SIZE);
        machine = g_strdup_printf("ps2,litebios=%s", bios);
        assert_fails_machine(machine, NULL, kernel, "is not a PS2 lite BIOS");
        unlink(bios);
        *p = good;
    }
    trunc_bios = write_tmp(rom, LITE_BIOS_ENTRY);
    trunc_machine = g_strdup_printf("ps2,litebios=%s", trunc_bios);
    assert_fails_machine(trunc_machine, NULL, kernel,
                         "is not a PS2 lite BIOS");
    unlink(trunc_bios);
    assert_fails_machine("ps2,litebios=no-such-lite-bios.bin", NULL, kernel,
                         "could not find the PS2 lite BIOS");
    unlink(kernel);
}

/* QEMU refuses a -kernel file that is neither a BIOS image nor an ELF. */
static void assert_rejected(char *image, const char *msg)
{
    assert_fails_args(NULL, image, msg);
    unlink(image);
    g_free(image);
}

static void test_boot_bad(void)
{
    assert_rejected(write_tmp("not a kernel", 12),
                    "is neither a PS2 BIOS image nor an ELF");
}

static void test_boot_no_romver(void)
{
    assert_rejected(make_bios(false, BIOS_TEST_SIZE),
                    "is neither a PS2 BIOS image nor an ELF");
}

static void test_boot_elf_bad_entry(void)
{
    assert_rejected(make_kernel_entry(kernel_code, ARRAY_SIZE(kernel_code),
                                      KSEG0_KERNEL + 2),
                    "must be word-aligned in KSEG0");
}

static void test_boot_elf64(void)
{
    assert_rejected(make_elf64_header(),
                    "must be a 32-bit little-endian ELF");
}

static void test_boot_bad_cpu(void)
{
    assert_fails_args("-cpu 5Kc", NULL, "Invalid CPU model: 5Kc");
}

static uint8_t cdvd_readb(QTestState *qts, uint32_t reg)
{
    return qtest_readb(qts, EE_CDVD + reg);
}

static void cdvd_ncmd(QTestState *qts, uint8_t cmd, size_t nparam)
{
    for (size_t i = 0; i < nparam; i++) {
        qtest_writeb(qts, EE_CDVD + CDVD_NPARAM, 0);
    }
    qtest_writeb(qts, EE_CDVD + CDVD_NCMD, cmd);
}

/* Issue an S-command and return the length of its reply. */
static size_t cdvd_scmd(QTestState *qts, uint8_t cmd, const uint8_t *param,
                        size_t nparam, uint8_t *reply)
{
    size_t n = 0;

    for (size_t i = 0; i < nparam; i++) {
        qtest_writeb(qts, EE_CDVD + CDVD_SPARAM, param[i]);
    }
    qtest_writeb(qts, EE_CDVD + CDVD_SCMD, cmd);
    g_assert_cmphex(cdvd_readb(qts, CDVD_SCMD), ==, cmd);
    while (!(cdvd_readb(qts, CDVD_SREADY) & CDVD_SREADY_EMPTY)) {
        g_assert_cmpuint(n, <, 16);
        reply[n++] = cdvd_readb(qts, CDVD_SDATA);
    }
    g_assert_cmphex(cdvd_readb(qts, CDVD_SDATA), ==, 0);
    return n;
}

static void cdvd_assert_reply(QTestState *qts, uint8_t cmd,
                              const uint8_t *param, size_t nparam,
                              const uint8_t *expect, size_t len)
{
    uint8_t reply[16];

    g_assert_cmpuint(cdvd_scmd(qts, cmd, param, nparam, reply), ==, len);
    g_assert_cmpmem(reply, len, expect, len);
}

#define CDVD_ASSERT_REPLY(qts, cmd, param, ...) do {                      \
        static const uint8_t expect_[] = { __VA_ARGS__ };               \
        cdvd_assert_reply(qts, cmd, param, sizeof(param), expect_,      \
                          sizeof(expect_));                             \
    } while (0)

#define CDVD_ASSERT_REPLY0(qts, cmd, ...) do {                            \
        static const uint8_t expect_[] = { __VA_ARGS__ };               \
        cdvd_assert_reply(qts, cmd, NULL, 0, expect_, sizeof(expect_)); \
    } while (0)

/* Read a 16-byte block of a configuration area of the NVM. */
static void cdvd_read_config(QTestState *qts, uint8_t area, uint8_t block,
                             uint8_t *reply)
{
    const uint8_t open[] = { 0, area, block + 1 };

    g_assert_cmpuint(cdvd_scmd(qts, 0x40, open, sizeof(open), reply), ==, 1);
    for (int i = 0; i <= block; i++) {
        g_assert_cmpuint(cdvd_scmd(qts, 0x41, NULL, 0, reply), ==, 16);
    }
    g_assert_cmpuint(cdvd_scmd(qts, 0x43, NULL, 0, reply + 16), ==, 1);
}

static void cdvd_ack_iop(QTestState *qts)
{
    qtest_writel(qts, EE_IOP_INTC + IOP_INTC_STAT,
                 (uint32_t)~BIT(IOP_INTC_CDVD));
    g_assert_cmphex(iop_stat(qts) & BIT(IOP_INTC_CDVD), ==, 0);
}

static void cdvd_assert_ready(QTestState *qts)
{
    g_assert_cmphex(cdvd_readb(qts, CDVD_NREADY), ==, CDVD_READY);
    g_assert_cmphex(cdvd_readb(qts, CDVD_STATUS), ==, CDVD_PAUSE);
    g_assert_cmphex(cdvd_readb(qts, CDVD_STICKY), ==, CDVD_STICKY_RESET);
}

static const uint8_t cdvd_ilink_id[] = {
    0x00, 0xac, 0xff, 0xff, 0xff, 0xff, 0xb9, 0x86,
};

static void test_cdvd_ncmd(void)
{
    QTestState *qts = ps2_boot(make_bios(true, BIOS_TEST_SIZE));

    /* The tray is closed, without a disc. */
    cdvd_assert_ready(qts);
    g_assert_cmphex(cdvd_readb(qts, CDVD_TYPE), ==, 0);
    g_assert_cmphex(cdvd_readb(qts, CDVD_INTR_STAT), ==, 0);
    g_assert_cmphex(cdvd_readb(qts, CDVD_ERROR), ==, 0);
    g_assert_cmphex(cdvd_readb(qts, CDVD_SREADY), ==, CDVD_SREADY_EMPTY);
    g_assert_cmphex(iop_stat(qts) & BIT(IOP_INTC_CDVD), ==, 0);

    /* A NOP completes with IOP interrupt 2. */
    cdvd_ncmd(qts, 0, 0);
    g_assert_cmphex(cdvd_readb(qts, CDVD_INTR_STAT), ==, CDVD_IRQ_DONE);
    g_assert_cmphex(cdvd_readb(qts, CDVD_NREADY), ==, CDVD_READY);
    g_assert_cmphex(iop_stat(qts) & BIT(IOP_INTC_CDVD), ==,
                    BIT(IOP_INTC_CDVD));
    cdvd_ack_iop(qts);

    /* An interrupt that is still pending is not raised again. */
    cdvd_ncmd(qts, 0, 0);
    g_assert_cmphex(iop_stat(qts) & BIT(IOP_INTC_CDVD), ==, 0);
    qtest_writeb(qts, EE_CDVD + CDVD_INTR_STAT, CDVD_IRQ_DONE);
    g_assert_cmphex(cdvd_readb(qts, CDVD_INTR_STAT), ==, 0);
    cdvd_ncmd(qts, 0, 0);
    g_assert_cmphex(iop_stat(qts) & BIT(IOP_INTC_CDVD), ==,
                    BIT(IOP_INTC_CDVD));
    cdvd_ack_iop(qts);

    /* Commands that need a disc fail; reading the error clears it. */
    cdvd_ncmd(qts, 0x06, 11);
    g_assert_cmphex(cdvd_readb(qts, CDVD_NCMD), ==, 0x06);
    g_assert_cmphex(cdvd_readb(qts, CDVD_NREADY), ==, CDVD_READY | 1);
    g_assert_cmphex(cdvd_readb(qts, CDVD_ERROR), ==, 0x12);
    g_assert_cmphex(cdvd_readb(qts, CDVD_ERROR), ==, 0);

    /* A NOP takes no parameter. */
    cdvd_ncmd(qts, 0, 1);
    g_assert_cmphex(cdvd_readb(qts, CDVD_ERROR), ==, 0x22);
    cdvd_ncmd(qts, 0, 0);
    g_assert_cmphex(cdvd_readb(qts, CDVD_NCMD), ==, 0);
    g_assert_cmphex(cdvd_readb(qts, CDVD_NREADY), ==, CDVD_READY);
    g_assert_cmphex(cdvd_readb(qts, CDVD_ERROR), ==, 0);

    /* Only byte accesses reach the registers. */
    qtest_writew(qts, EE_CDVD + CDVD_NCMD, 0x0006);
    qtest_writel(qts, EE_CDVD + CDVD_INTR_STAT, 0xffffffff);
    g_assert_cmphex(cdvd_readb(qts, CDVD_NCMD), ==, 0);
    g_assert_cmphex(cdvd_readb(qts, CDVD_INTR_STAT), ==, CDVD_IRQ_DONE);
    g_assert_cmphex(qtest_readw(qts, EE_CDVD + CDVD_NCMD), ==, 0);
    g_assert_cmphex(qtest_readl(qts, EE_CDVD + CDVD_INTR_STAT), ==, 0);

    qtest_system_reset(qts);
    cdvd_assert_ready(qts);
    g_assert_cmphex(cdvd_readb(qts, CDVD_INTR_STAT), ==, 0);
    qtest_quit(qts);
}

static void test_cdvd_scmd(void)
{
    QTestState *qts = ps2_boot(make_bios(true, BIOS_TEST_SIZE));
    static const uint8_t mecha_version[] = { 0x00 };
    static const uint8_t mecha_status[] = { 0x30 };
    static const uint8_t mecha_cid_w[] = { 0x44, 1, 2, 3, 4, 5, 6, 7, 8 };
    static const uint8_t mecha_cid_r[] = { 0x45 };
    static const uint8_t mecha_temp[] = { 0xef };
    static const uint8_t mecha_renew[] = { 0xfd };
    static const uint8_t mecha_unknown[] = { 0x99 };
    static const uint8_t model0[] = { 0 };
    static const uint8_t nvm_write0[] = { 0x00, 0x00, 0xaa, 0xbb };
    static const uint8_t nvm_read0[] = { 0x00, 0x00 };
    static const uint8_t nvm_write[] = { 0x01, 0x40, 0x12, 0x34 };
    static const uint8_t nvm_read[] = { 0x01, 0x40 };
    static const uint8_t nvm_area2[] = { 0x01, 0x00 };
    static const uint8_t nvm_end[] = { 0x02, 0x00 };
    static const uint8_t config_write[] = { 1, 2, 1 };
    static const uint8_t config_empty[] = { 0, 0, 0 };
    static const uint8_t config_read2[] = { 0, 2, 1 };
    static const uint8_t nvm_area0_end[] = { 0x01, 0x60, 0x56, 0x78 };
    static const uint8_t rtc[] = { 0x99, 0x05, 0x04, 0x03, 0, 0x02, 0x01,
                                   0x20 };
    static const uint8_t rtc_short[] = { 0x01, 0x02 };
    static const uint8_t rtc_bad_bcd[] = { 0xff, 0x04, 0x03, 0, 0x02, 0x01,
                                           0x20 };
    static const uint8_t rtc_bad_date[] = { 0x05, 0x04, 0x03, 0, 0x00, 0x00,
                                            0x20 };
    static const uint8_t tray_open[] = { 0 };
    static const uint8_t tray_close[] = { 1 };
    uint8_t reply[32];
    uint8_t block[16];

    CDVD_ASSERT_REPLY(qts, 0x03, mecha_version, 0x03, 0x06, 0x02, 0x00);
    CDVD_ASSERT_REPLY(qts, 0x03, mecha_status, CDVD_PAUSE, 0);
    CDVD_ASSERT_REPLY(qts, 0x03, mecha_cid_w, 0);
    CDVD_ASSERT_REPLY(qts, 0x03, mecha_cid_r, 0, 1, 2, 3, 4, 5, 6, 7, 8);
    CDVD_ASSERT_REPLY(qts, 0x03, mecha_temp, 0, 0x0f, 0x05);
    CDVD_ASSERT_REPLY(qts, 0x03, mecha_renew, 0, 0x04, 0x12, 0x10, 0x01, 0x30);
    CDVD_ASSERT_REPLY(qts, 0x03, mecha_unknown, 0x81);
    CDVD_ASSERT_REPLY0(qts, 0x7f, 0x80);
    CDVD_ASSERT_REPLY0(qts, 0x15, 5);
    CDVD_ASSERT_REPLY0(qts, 0x02, 0x80, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);

    /* The default NVM has an iLink ID and no model name. */
    g_assert_cmpuint(cdvd_scmd(qts, 0x12, NULL, 0, reply), ==, 9);
    g_assert_cmphex(reply[0], ==, 0);
    g_assert_cmpmem(reply + 1, 8, cdvd_ilink_id, 8);
    CDVD_ASSERT_REPLY(qts, 0x17, model0, 0, 0, 0, 0, 0, 0, 0, 0, 0);

    /* Short parameters on 0x0b fail and do not overwrite NVM word 0. */
    CDVD_ASSERT_REPLY(qts, 0x0b, nvm_write0, 0);
    CDVD_ASSERT_REPLY0(qts, 0x0b, 0xff);
    CDVD_ASSERT_REPLY(qts, 0x0a, nvm_read0, 0, 0xaa, 0xbb);

    /* NVM words go out high byte first and are stored low byte first. */
    CDVD_ASSERT_REPLY(qts, 0x0b, nvm_write, 0);
    CDVD_ASSERT_REPLY(qts, 0x0a, nvm_read, 0, 0x12, 0x34);
    CDVD_ASSERT_REPLY(qts, 0x0a, nvm_end, 0xff);
    cdvd_read_config(qts, 0, 0, reply);
    g_assert_cmphex(reply[0], ==, 0x34);
    g_assert_cmphex(reply[1], ==, 0x12);
    g_assert_cmphex(reply[16], ==, 0);

    /* A block past the opened ones or past the area reads as 0. */
    CDVD_ASSERT_REPLY(qts, 0x40, config_empty, 0);
    CDVD_ASSERT_REPLY0(qts, 0x41,
                       0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);
    CDVD_ASSERT_REPLY0(qts, 0x43, 0);
    CDVD_ASSERT_REPLY(qts, 0x0b, nvm_area0_end, 0);
    cdvd_read_config(qts, 0, 4, reply);
    g_assert_cmphex(reply[0], ==, 0);
    g_assert_cmphex(reply[1], ==, 0);

    /* The default language of a Japanese console */
    cdvd_read_config(qts, 1, 1, reply);
    g_assert_cmphex(reply[0], ==, 0x20);
    g_assert_cmphex(reply[1], ==, 0x20);
    g_assert_cmphex(reply[5], ==, 0x70);
    g_assert_cmphex(reply[15], ==, 0x30);

    /* Write a block of area 2, which is open for writing only. */
    for (int i = 0; i < sizeof(block); i++) {
        block[i] = 0xa0 + i;
    }
    CDVD_ASSERT_REPLY(qts, 0x40, config_write, 0);
    CDVD_ASSERT_REPLY0(qts, 0x41,
                       0x80, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);
    g_assert_cmpuint(cdvd_scmd(qts, 0x42, block, sizeof(block), reply), ==, 1);
    CDVD_ASSERT_REPLY0(qts, 0x43, 0);
    cdvd_read_config(qts, 2, 0, reply);
    g_assert_cmpmem(reply, 16, block, 16);
    CDVD_ASSERT_REPLY(qts, 0x40, config_read2, 0);
    memset(reply, 0x55, 16);
    g_assert_cmpuint(cdvd_scmd(qts, 0x42, reply, 16, reply + 16), ==, 1);
    CDVD_ASSERT_REPLY0(qts, 0x43, 0);
    cdvd_read_config(qts, 2, 0, reply);
    g_assert_cmpmem(reply, 16, block, 16);
    CDVD_ASSERT_REPLY(qts, 0x0a, nvm_area2, 0, 0xa1, 0xa0);

    /* The clock keeps the time of the last seven parameters, in BCD. */
    CDVD_ASSERT_REPLY(qts, 0x09, rtc, 0);
    g_assert_cmpuint(cdvd_scmd(qts, 0x08, NULL, 0, reply), ==, 8);
    g_assert_cmphex(reply[0], ==, 0);
    g_assert_cmphex(reply[1], >=, 0x05);
    g_assert_cmphex(reply[1], <=, 0x15);
    g_assert_cmpmem(reply + 2, 6, rtc + 2, 6);
    CDVD_ASSERT_REPLY(qts, 0x09, rtc_short, 0x80);
    CDVD_ASSERT_REPLY(qts, 0x09, rtc_bad_bcd, 0x80);
    CDVD_ASSERT_REPLY(qts, 0x09, rtc_bad_date, 0x80);

    /* Opening the tray raises the eject interrupt; the drive is not ready. */
    CDVD_ASSERT_REPLY(qts, 0x06, tray_open, 0);
    g_assert_cmphex(cdvd_readb(qts, CDVD_STATUS), ==, CDVD_TRAY_OPEN);
    g_assert_cmphex(cdvd_readb(qts, CDVD_NREADY), ==, CDVD_READY & ~0x40);
    g_assert_cmphex(cdvd_readb(qts, CDVD_INTR_STAT), ==, CDVD_IRQ_EJECT);
    g_assert_cmphex(iop_stat(qts) & BIT(IOP_INTC_CDVD), ==,
                    BIT(IOP_INTC_CDVD));
    CDVD_ASSERT_REPLY(qts, 0x03, mecha_status, CDVD_TRAY_OPEN, 8);
    CDVD_ASSERT_REPLY(qts, 0x06, tray_open, 0x80);
    cdvd_ncmd(qts, 0x06, 0);
    g_assert_cmphex(cdvd_readb(qts, CDVD_NCMD), ==, 0);
    g_assert_cmphex(cdvd_readb(qts, CDVD_ERROR), ==, 0x13);

    /* The sticky status keeps the tray bit until it is cleared. */
    CDVD_ASSERT_REPLY0(qts, 0x05, 0);
    g_assert_cmphex(cdvd_readb(qts, CDVD_STICKY), ==, CDVD_TRAY_OPEN);
    CDVD_ASSERT_REPLY(qts, 0x06, tray_close, 0);
    cdvd_assert_ready(qts);
    CDVD_ASSERT_REPLY(qts, 0x06, tray_close, 0x80);
    CDVD_ASSERT_REPLY0(qts, 0x05, 0);
    g_assert_cmphex(cdvd_readb(qts, CDVD_STICKY), ==, 0);

    /* Only byte accesses reach the registers. */
    qtest_writew(qts, EE_CDVD + CDVD_SCMD, 0x0003);
    g_assert_cmphex(cdvd_readb(qts, CDVD_SCMD), ==, 0x05);
    g_assert_cmphex(qtest_readw(qts, EE_CDVD + CDVD_SCMD), ==, 0);

    /* The NVM stays across a reset. */
    CDVD_ASSERT_REPLY(qts, 0x06, tray_open, 0);
    qtest_system_reset(qts);
    cdvd_assert_ready(qts);
    CDVD_ASSERT_REPLY(qts, 0x0a, nvm_read, 0, 0x12, 0x34);
    qtest_quit(qts);
}

/* The ELF path has a newer BIOS from Europe and a model name. */
static void test_cdvd_elf(void)
{
    QTestState *qts = ps2_start();
    static const uint8_t model0[] = { 0 };
    static const uint8_t model8[] = { 8 };
    static const uint8_t ilink_sum[] = { 0x00, 0xf4 };
    uint8_t reply[32];

    CDVD_ASSERT_REPLY(qts, 0x17, model0, 0, 'S', 'C', 'P', 'H', '-', '5', '0',
                      '0');
    CDVD_ASSERT_REPLY(qts, 0x17, model8, 0, '0', '4', 0, 0, 0, 0, 0, 0);
    CDVD_ASSERT_REPLY(qts, 0x0a, ilink_sum, 0, 0x18, 0);
    cdvd_read_config(qts, 1, 1, reply);
    g_assert_cmphex(reply[0], ==, 0x30);
    g_assert_cmphex(reply[1], ==, 0x21);
    g_assert_cmphex(reply[5], ==, 0x70);
    g_assert_cmphex(reply[15], ==, 0x41);
    qtest_quit(qts);
}

static char *write_file(const char *dir, const char *name, const void *buf,
                        size_t len)
{
    char *path = g_build_filename(dir, name, NULL);

    g_assert_true(g_file_set_contents(path, buf, len, NULL));
    return path;
}

/* A BIOS for a v1.60 American console, with its ROMVER after a ROMDIR */
static char *write_bios_romver(const char *dir, const char *name)
{
    g_autofree uint8_t *image = g_malloc0(BIOS_TEST_SIZE);

    stl_le_p(image, BIOS_RESET_CODE);
    add_romdir(image, true);
    stl_le_p(image + ROMDIR_OFFSET + 16 + 12, 0x40);
    memcpy(image + 0x90, "0160AC20011004\n", 15);
    return write_file(dir, name, image, BIOS_TEST_SIZE);
}

static void test_cdvd_files(void)
{
    g_autofree char *dir = g_dir_make_tmp("ps2-cdvd-XXXXXX", NULL);
    g_autofree char *bios = NULL;
    g_autofree uint8_t *nvm = g_malloc0(CDVD_NVM_SIZE);
    static const uint8_t mec[] = { 0x01, 0x02, 0x05, 0x00 };
    static const uint8_t other_mec[] = { 0x04, 0x02, 0x05, 0x00 };
    static const uint8_t mecha_version[] = { 0x00 };
    static const uint8_t model0[] = { 0 };
    g_autofree char *nvm_path = NULL, *mec_path = NULL;
    g_autofree char *other_nvm = NULL, *other_mec_path = NULL;
    g_autofree char *bad_nvm = NULL, *bad_mec = NULL;
    uint8_t reply[32];
    QTestState *qts;

    g_assert_nonnull(dir);
    bios = write_bios_romver(dir, "scph.bin");

    /* The .NVM and .mec files next to the BIOS */
    memset(nvm + 0x1c0, 0x11, 8);
    memset(nvm + 0x1e0, 0x22, 8);
    nvm_path = write_file(dir, "scph.NVM", nvm, CDVD_NVM_SIZE);
    mec_path = write_file(dir, "scph.mec", mec, sizeof(mec));
    qts = qtest_initf("-M ps2 -kernel %s", bios);
    CDVD_ASSERT_REPLY(qts, 0x03, mecha_version, 0x01, 0x02, 0x05, 0x00);
    g_assert_cmpuint(cdvd_scmd(qts, 0x12, NULL, 0, reply), ==, 9);
    g_assert_cmphex(reply[1], ==, 0x11);
    g_assert_cmphex(reply[8], ==, 0x11);
    qtest_quit(qts);

    /* The machine options come first. */
    memset(nvm + 0x1c0, 0, 8);
    memcpy(nvm + 0x1a0, "SCPH-39001", 10);
    other_nvm = write_file(dir, "other.nvm", nvm, CDVD_NVM_SIZE);
    other_mec_path = write_file(dir, "other.mec", other_mec,
                                sizeof(other_mec));
    qts = qtest_initf("-M ps2,nvm=%s,mec=%s -kernel %s", other_nvm,
                      other_mec_path, bios);
    CDVD_ASSERT_REPLY(qts, 0x03, mecha_version, 0x04, 0x02, 0x05, 0x00);
    CDVD_ASSERT_REPLY(qts, 0x17, model0, 0, 'S', 'C', 'P', 'H', '-', '3', '9',
                      '0');
    /* An NVM without an iLink ID gives the default one. */
    g_assert_cmpuint(cdvd_scmd(qts, 0x12, NULL, 0, reply), ==, 9);
    g_assert_cmpmem(reply + 1, 8, cdvd_ilink_id, 8);
    qtest_quit(qts);

    /* Files of the wrong size */
    bad_nvm = g_strdup_printf("-M ps2,nvm=%s", mec_path);
    assert_fails_args(bad_nvm, bios, "has 4 bytes instead of 1024");
    bad_mec = g_strdup_printf("-M ps2,mec=%s", other_nvm);
    assert_fails_args(bad_mec, bios, "has 1024 bytes instead of 4");

    /* Without files, the default NVM has the language of the BIOS region. */
    unlink(nvm_path);
    unlink(mec_path);
    qts = qtest_initf("-M ps2 -kernel %s", bios);
    CDVD_ASSERT_REPLY(qts, 0x03, mecha_version, 0x03, 0x06, 0x02, 0x00);
    cdvd_read_config(qts, 1, 1, reply);
    g_assert_cmphex(reply[0], ==, 0x30);
    g_assert_cmphex(reply[1], ==, 0x21);
    g_assert_cmphex(reply[15], ==, 0x41);
    g_assert_cmpuint(cdvd_scmd(qts, 0x12, NULL, 0, reply), ==, 9);
    g_assert_cmpmem(reply + 1, 8, cdvd_ilink_id, 8);
    qtest_quit(qts);

    unlink(other_nvm);
    unlink(other_mec_path);
    unlink(bios);
    g_assert_cmpint(rmdir(dir), ==, 0);
}

static void sio2_send(QTestState *qts, const uint8_t *buf, size_t len)
{
    for (size_t i = 0; i < len; i++) {
        qtest_writeb(qts, SIO2_DATAIN, buf[i]);
    }
}

static void sio2_ack_iop(QTestState *qts)
{
    qtest_writel(qts, EE_IOP_INTC + IOP_INTC_STAT,
                 (uint32_t)~BIT(IOP_INTC_SIO2));
    g_assert_cmphex(iop_stat(qts) & BIT(IOP_INTC_SIO2), ==, 0);
}

static void sio2_assert_reset(QTestState *qts)
{
    g_assert_cmphex(qtest_readl(qts, SIO2_CTRL), ==, SIO2_CTRL_RESET);
    g_assert_cmphex(qtest_readl(qts, SIO2_RECV1), ==, SIO2_NO_PAD);
    g_assert_cmphex(qtest_readl(qts, SIO2_RECV2), ==, 0xf);
    g_assert_cmphex(qtest_readl(qts, SIO2_RECV3), ==, 0);
    g_assert_cmphex(qtest_readl(qts, SIO2_ISTAT), ==, 0);
    g_assert_cmphex(qtest_readl(qts, SIO2_SEND3(1)), ==, 0);
    g_assert_cmphex(qtest_readl(qts, SIO2_SEND1(3)), ==, 0);
}

static const uint8_t sio2_pad_cmd[] = { 0x01, 0x42, 0x00 };

static void test_sio2(void)
{
    QTestState *qts = ps2_boot(make_bios(true, BIOS_TEST_SIZE));
    static const uint8_t memcard_cmd[] = { 0x81, 0x00, 0x00 };
    static const uint8_t multitap_cmd[] = { 0x21, 0x00 };

    sio2_assert_reset(qts);
    g_assert_cmphex(qtest_readb(qts, SIO2_DATAOUT), ==, 0xff);

    /* SEND1 and SEND2 interleave; the last SEND3 entry is at 0x3c. */
    qtest_writel(qts, SIO2_SEND1(0), 0x11);
    qtest_writel(qts, SIO2_SEND2(0), 0x22);
    qtest_writel(qts, SIO2_SEND1(3), 0x33);
    qtest_writel(qts, SIO2_SEND2(3), 0x44);
    qtest_writel(qts, SIO2_SEND3(15), 0x55);
    g_assert_cmphex(qtest_readl(qts, SIO2_SEND1(0)), ==, 0x11);
    g_assert_cmphex(qtest_readl(qts, SIO2_SEND2(0)), ==, 0x22);
    g_assert_cmphex(qtest_readl(qts, SIO2_SEND1(3)), ==, 0x33);
    g_assert_cmphex(qtest_readl(qts, SIO2_SEND2(3)), ==, 0x44);
    g_assert_cmphex(qtest_readl(qts, SIO2_SEND3(15)), ==, 0x55);

    /* FIFO_TX and FIFO_RX store written values. */
    qtest_writel(qts, SIO2_FIFO_TX, 0x12345678);
    qtest_writel(qts, SIO2_FIFO_RX, 0x9abcdef0);
    g_assert_cmphex(qtest_readl(qts, SIO2_FIFO_TX), ==, 0x12345678);
    g_assert_cmphex(qtest_readl(qts, SIO2_FIFO_RX), ==, 0x9abcdef0);

    /*
     * No pad answers on either port, and a memory card command finds
     * nothing.  The queue ends at the first empty entry.
     */
    qtest_writel(qts, SIO2_SEND3(1), SIO2_CMD(3, 0));
    qtest_writel(qts, SIO2_SEND3(2), SIO2_CMD(3, 0));
    qtest_writel(qts, SIO2_SEND3(3), 0);
    qtest_writel(qts, SIO2_SEND3(0), SIO2_CMD(3, 1));
    g_assert_cmphex(qtest_readl(qts, SIO2_RECV1), ==, 0);
    qtest_writel(qts, SIO2_CTRL, SIO2_CTRL_RESET);
    sio2_send(qts, sio2_pad_cmd, 3);
    g_assert_cmphex(qtest_readl(qts, SIO2_RECV1), ==, SIO2_PORT2_PAD);
    sio2_send(qts, sio2_pad_cmd, 3);
    g_assert_cmphex(qtest_readl(qts, SIO2_RECV1), ==, SIO2_BOTH_PADS);
    sio2_send(qts, memcard_cmd, 3);
    g_assert_cmphex(qtest_readl(qts, SIO2_RECV1), ==, SIO2_NO_PAD);
    sio2_send(qts, sio2_pad_cmd, 3);
    g_assert_cmphex(qtest_readl(qts, SIO2_RECV1), ==, SIO2_NO_PAD);
    for (int i = 0; i < 9; i++) {
        g_assert_cmphex(qtest_readb(qts, SIO2_DATAOUT), ==, 0xff);
    }

    /* A multitap probe on the second port */
    qtest_writel(qts, SIO2_SEND3(1), SIO2_CMD(2, 1));
    qtest_writel(qts, SIO2_SEND3(0), SIO2_CMD(2, 1));
    sio2_send(qts, sio2_pad_cmd, 2);
    sio2_send(qts, multitap_cmd, 2);
    g_assert_cmphex(qtest_readl(qts, SIO2_RECV1), ==, SIO2_BOTH_PADS);

    /*
     * Starting the queue keeps it; a CTRL write with the reset bits and
     * without START goes back to the first entry.
     */
    qtest_writel(qts, SIO2_SEND3(1), SIO2_CMD(3, 0));
    qtest_writel(qts, SIO2_SEND3(2), 0);
    qtest_writel(qts, SIO2_SEND3(0), SIO2_CMD(3, 1));
    sio2_send(qts, sio2_pad_cmd, 2);
    qtest_writel(qts, SIO2_CTRL, SIO2_CTRL_START);
    sio2_send(qts, sio2_pad_cmd + 2, 1);
    g_assert_cmphex(qtest_readl(qts, SIO2_RECV1), ==, SIO2_PORT2_PAD);
    sio2_send(qts, sio2_pad_cmd, 2);
    qtest_writel(qts, SIO2_CTRL, SIO2_CTRL_RESET);
    sio2_send(qts, sio2_pad_cmd, 3);
    sio2_send(qts, sio2_pad_cmd, 3);
    g_assert_cmphex(qtest_readl(qts, SIO2_RECV1), ==, 0x3d300);

    /* START raises IOP interrupt 17 once until ISTAT is cleared. */
    g_assert_cmphex(qtest_readl(qts, SIO2_CTRL), ==, SIO2_CTRL_RESET);
    g_assert_cmphex(qtest_readl(qts, SIO2_ISTAT), ==, 1);
    g_assert_cmphex(iop_stat(qts) & BIT(IOP_INTC_SIO2), ==,
                    BIT(IOP_INTC_SIO2));
    sio2_ack_iop(qts);
    qtest_writel(qts, SIO2_CTRL, SIO2_CTRL_START);
    g_assert_cmphex(iop_stat(qts) & BIT(IOP_INTC_SIO2), ==, 0);
    qtest_writel(qts, SIO2_ISTAT, 2);
    g_assert_cmphex(qtest_readl(qts, SIO2_ISTAT), ==, 1);
    qtest_writel(qts, SIO2_ISTAT, 1);
    g_assert_cmphex(qtest_readl(qts, SIO2_ISTAT), ==, 0);
    qtest_writel(qts, SIO2_CTRL, SIO2_CTRL_START);
    g_assert_cmphex(iop_stat(qts) & BIT(IOP_INTC_SIO2), ==,
                    BIT(IOP_INTC_SIO2));
    sio2_ack_iop(qts);

    /* Bytes after the sixteenth command are dropped. */
    for (int i = 15; i >= 0; i--) {
        qtest_writel(qts, SIO2_SEND3(i), SIO2_CMD(1, 1));
    }
    for (int i = 0; i < 16; i++) {
        sio2_send(qts, sio2_pad_cmd, 1);
    }
    g_assert_cmphex(qtest_readl(qts, SIO2_RECV1), ==, 0x2d200);
    sio2_send(qts, sio2_pad_cmd, 1);
    g_assert_cmphex(qtest_readl(qts, SIO2_RECV1), ==, 0x2d200);

    /* A command keeps the port that SEND3 gave it when it started. */
    qtest_writel(qts, SIO2_SEND3(1), SIO2_CMD(3, 0));
    qtest_writel(qts, SIO2_SEND3(0), SIO2_CMD(3, 1));
    sio2_send(qts, sio2_pad_cmd, 3);
    sio2_send(qts, sio2_pad_cmd, 1);
    qtest_writel(qts, SIO2_SEND3(1), SIO2_CMD(3, 1));
    sio2_send(qts, sio2_pad_cmd + 1, 2);
    g_assert_cmphex(qtest_readl(qts, SIO2_RECV1), ==, SIO2_BOTH_PADS);

    /* DATAIN and DATAOUT take bytes, the other registers words. */
    qtest_writel(qts, SIO2_SEND3(0), SIO2_CMD(3, 1));
    qtest_writel(qts, SIO2_DATAIN, 0x01);
    qtest_writew(qts, SIO2_DATAIN, 0x01);
    qtest_writeb(qts, SIO2_DATAOUT, 0x01);
    qtest_writew(qts, SIO2_CTRL, 0);
    g_assert_cmphex(qtest_readl(qts, SIO2_DATAOUT), ==, 0);
    g_assert_cmphex(qtest_readb(qts, SIO2_DATAIN), ==, 0);
    g_assert_cmphex(qtest_readw(qts, SIO2_CTRL), ==, 0);
    g_assert_cmphex(qtest_readl(qts, SIO2_CTRL), ==, SIO2_CTRL_RESET);
    sio2_send(qts, sio2_pad_cmd, 2);
    g_assert_cmphex(qtest_readl(qts, SIO2_RECV1), ==, 0);
    sio2_send(qts, sio2_pad_cmd + 2, 1);
    g_assert_cmphex(qtest_readl(qts, SIO2_RECV1), ==, SIO2_PORT2_PAD);

    qtest_writel(qts, SIO2_RECV2, 0x1234);
    qtest_writel(qts, SIO2_RECV3, 0x5678);
    g_assert_cmphex(qtest_readl(qts, SIO2_RECV2), ==, 0x1234);
    g_assert_cmphex(qtest_readl(qts, SIO2_RECV3), ==, 0x5678);
    g_assert_cmphex(qtest_readl(qts, EE_SIO2 + 0x84), ==, 0);

    qtest_system_reset(qts);
    sio2_assert_reset(qts);
    g_assert_cmphex(qtest_readl(qts, SIO2_SEND3(0)), ==, 0);
    qtest_quit(qts);
}

static void test_sio2_dma(void)
{
    QTestState *qts = ps2_boot(make_bios(true, BIOS_TEST_SIZE));
    uint32_t in = IOP_DMA_CH(EE_IOP_DMA2, IOP_DMA_SIO2IN);
    uint32_t out = IOP_DMA_CH(EE_IOP_DMA2, IOP_DMA_SIO2OUT);
    static const uint8_t cmds[] = {
        0x01, 0x42, 0x00, 0x00, 0x01, 0x42, 0x00, 0x00,
    };
    uint8_t reply[12];

    qtest_writel(qts, EE_IOP_DMA2 + IOP_DMA_DPCR,
                 IOP_DMA_DPCR_RESET | IOP_DPCR_EN(IOP_DMA_SIO2IN) |
                 IOP_DPCR_EN(IOP_DMA_SIO2OUT));

    /* Each SIO2in block is one command, whatever its length in SEND3. */
    qtest_memwrite(qts, EE_IOP_RAM_BASE + 0x1000, cmds, sizeof(cmds));
    qtest_writel(qts, SIO2_SEND3(1), SIO2_CMD(3, 0));
    qtest_writel(qts, SIO2_SEND3(2), 0);
    qtest_writel(qts, SIO2_SEND3(0), SIO2_CMD(3, 1));
    qtest_writel(qts, SIO2_CTRL, SIO2_CTRL_RESET);
    qtest_writel(qts, in + IOP_DMA_MADR, 0x1000);
    qtest_writel(qts, in + IOP_DMA_BCR, 2 << 16 | 1);
    qtest_writel(qts, in + IOP_DMA_CHCR,
                 IOP_DMA_SLICE | IOP_DMA_CHCR_FROM_RAM);
    g_assert_cmphex(qtest_readl(qts, in + IOP_DMA_CHCR), ==,
                    0x200 | IOP_DMA_CHCR_FROM_RAM);
    g_assert_cmphex(qtest_readl(qts, in + IOP_DMA_MADR), ==, 0x1008);
    g_assert_cmphex(qtest_readl(qts, SIO2_RECV1), ==, SIO2_BOTH_PADS);

    /* Switching back to CPU DATAIN after DMA11 uses SEND3 length (3, not 4). */
    qtest_writel(qts, SIO2_RECV1, 0);
    qtest_writel(qts, SIO2_CTRL, SIO2_CTRL_RESET);
    sio2_send(qts, sio2_pad_cmd, 3);
    g_assert_cmphex(qtest_readl(qts, SIO2_RECV1), ==, SIO2_PORT2_PAD);

    /* SIO2out writes 0xff for every reply byte. */
    memset(reply, 0, sizeof(reply));
    qtest_memwrite(qts, EE_IOP_RAM_BASE + 0x2000, reply, sizeof(reply));
    qtest_writel(qts, out + IOP_DMA_MADR, 0x2000);
    qtest_writel(qts, out + IOP_DMA_BCR, 2 << 16 | 1);
    qtest_writel(qts, out + IOP_DMA_CHCR, IOP_DMA_SLICE);
    g_assert_cmphex(qtest_readl(qts, out + IOP_DMA_CHCR), ==, 0x200);
    g_assert_cmphex(qtest_readl(qts, out + IOP_DMA_MADR), ==, 0x2008);
    qtest_memread(qts, EE_IOP_RAM_BASE + 0x2000, reply, sizeof(reply));
    for (int i = 0; i < sizeof(reply); i++) {
        g_assert_cmphex(reply[i], ==, i < 8 ? 0xff : 0);
    }

    /* Other sync modes and the wrong direction end without a transfer. */
    qtest_writel(qts, SIO2_SEND3(0), SIO2_CMD(3, 1));
    qtest_writel(qts, in + IOP_DMA_MADR, 0x1000);
    qtest_writel(qts, in + IOP_DMA_CHCR,
                 IOP_DMA_CHCR_START | IOP_DMA_CHCR_FROM_RAM);
    qtest_writel(qts, in + IOP_DMA_CHCR, IOP_DMA_SLICE);
    g_assert_cmphex(qtest_readl(qts, in + IOP_DMA_CHCR), ==, 0x200);
    g_assert_cmphex(qtest_readl(qts, in + IOP_DMA_MADR), ==, 0x1000);
    g_assert_cmphex(qtest_readl(qts, SIO2_RECV1), ==, 0);
    qtest_writel(qts, out + IOP_DMA_MADR, 0x2008);
    qtest_writel(qts, out + IOP_DMA_CHCR,
                 IOP_DMA_SLICE | IOP_DMA_CHCR_FROM_RAM);
    qtest_writel(qts, out + IOP_DMA_CHCR, IOP_DMA_SLICE | 0x400);
    g_assert_cmphex(qtest_readl(qts, out + IOP_DMA_CHCR), ==, 0x600);
    g_assert_cmphex(qtest_readl(qts, out + IOP_DMA_MADR), ==, 0x2008);
    g_assert_cmphex(qtest_readb(qts, EE_IOP_RAM_BASE + 0x2008), ==, 0);

    /* An SIO2in block past the end of the queue is dropped. */
    qtest_writel(qts, SIO2_SEND3(1), 0);
    qtest_writel(qts, SIO2_SEND3(0), SIO2_CMD(3, 1));
    qtest_writel(qts, in + IOP_DMA_MADR, 0x1000);
    qtest_writel(qts, in + IOP_DMA_CHCR,
                 IOP_DMA_SLICE | IOP_DMA_CHCR_FROM_RAM);
    g_assert_cmphex(qtest_readl(qts, in + IOP_DMA_MADR), ==, 0x1008);
    g_assert_cmphex(qtest_readl(qts, SIO2_RECV1), ==, SIO2_PORT2_PAD);

    /* So is a block after the sixteenth command. */
    for (int i = 0; i < 17; i++) {
        qtest_memwrite(qts, EE_IOP_RAM_BASE + 0x3000 + i * 4, cmds, 4);
    }
    for (int i = 15; i >= 0; i--) {
        qtest_writel(qts, SIO2_SEND3(i), SIO2_CMD(1, 1));
    }
    qtest_writel(qts, in + IOP_DMA_MADR, 0x3000);
    qtest_writel(qts, in + IOP_DMA_BCR, 17 << 16 | 1);
    qtest_writel(qts, in + IOP_DMA_CHCR,
                 IOP_DMA_SLICE | IOP_DMA_CHCR_FROM_RAM);
    g_assert_cmphex(qtest_readl(qts, in + IOP_DMA_MADR), ==, 0x3044);
    g_assert_cmphex(qtest_readl(qts, SIO2_RECV1), ==, 0x2d200);

    /* Oversized BCR and unmapped MADR fail fast with DICR.15 bus error. */
    qtest_writel(qts, EE_IOP_DMA1 + IOP_DMA_DICR, 0);
    qtest_writel(qts, out + IOP_DMA_MADR, 0x2000);
    qtest_writel(qts, out + IOP_DMA_BCR, 0xffffffff);
    qtest_writel(qts, out + IOP_DMA_CHCR, IOP_DMA_SLICE);
    g_assert_cmphex(qtest_readl(qts, out + IOP_DMA_CHCR) &
                    IOP_DMA_CHCR_START, ==, 0);
    g_assert_cmphex(qtest_readl(qts, EE_IOP_DMA1 + IOP_DMA_DICR) &
                    IOP_DICR_FORCE, ==, IOP_DICR_FORCE);
    qtest_writel(qts, EE_IOP_DMA1 + IOP_DMA_DICR, 0);
    qtest_writel(qts, out + IOP_DMA_MADR, 0x00800000);
    qtest_writel(qts, out + IOP_DMA_BCR, 1 << 16 | 1);
    qtest_writel(qts, out + IOP_DMA_CHCR, IOP_DMA_SLICE);
    g_assert_cmphex(qtest_readl(qts, EE_IOP_DMA1 + IOP_DMA_DICR) &
                    IOP_DICR_FORCE, ==, IOP_DICR_FORCE);
    qtest_quit(qts);
}

static uint16_t spu2_read(QTestState *qts, int core, uint32_t reg)
{
    return qtest_readw(qts, SPU2_CORE(core) + reg);
}

static void spu2_write(QTestState *qts, int core, uint32_t reg, uint16_t val)
{
    qtest_writew(qts, SPU2_CORE(core) + reg, val);
}

static void spu2_set_addr(QTestState *qts, int core, uint32_t reg,
                          uint32_t addr)
{
    spu2_write(qts, core, reg, addr >> 16);
    spu2_write(qts, core, reg + 2, addr);
}

static uint32_t spu2_addr(QTestState *qts, int core, uint32_t reg)
{
    return ((uint32_t)spu2_read(qts, core, reg) << 16) |
           spu2_read(qts, core, reg + 2);
}

static uint16_t spu2_peek(QTestState *qts, int core, uint32_t addr)
{
    spu2_set_addr(qts, core, SPU2_TSA, addr);
    return spu2_read(qts, core, SPU2_DATA);
}

static void spu2_ack_iop(QTestState *qts)
{
    qtest_writel(qts, EE_IOP_INTC + IOP_INTC_STAT,
                 (uint32_t)~BIT(IOP_INTC_SPU2));
    g_assert_cmphex(iop_stat(qts) & BIT(IOP_INTC_SPU2), ==, 0);
}

static void spu2_assert_reset(QTestState *qts)
{
    for (int c = 0; c < 2; c++) {
        g_assert_cmphex(spu2_read(qts, c, SPU2_STATX), ==, SPU2_READY);
        g_assert_cmphex(spu2_read(qts, c, SPU2_ATTR), ==, 0);
        g_assert_cmphex(spu2_read(qts, c, SPU2_ENDX + 2), ==, 0xff);
        g_assert_cmphex(spu2_read(qts, c, SPU2_ENDX), ==, 0xffff);
        g_assert_cmphex(spu2_read(qts, c, SPU2_MMIX), ==, c ? 0xffc : 0xff0);
        g_assert_cmphex(spu2_read(qts, c, SPU2_VMIXL), ==, 0xffff);
        g_assert_cmphex(spu2_read(qts, c, SPU2_VMIXER + 2), ==, 0xff);
        g_assert_cmphex(spu2_addr(qts, c, SPU2_IRQA), ==, 0x800);
        g_assert_cmphex(spu2_addr(qts, c, SPU2_TSA), ==, 0);
        g_assert_cmphex(spu2_addr(qts, c, SPU2_ESA), ==,
                        c ? 0xffff8 : 0xefff8);
        g_assert_cmphex(spu2_addr(qts, c, SPU2_EEA), ==,
                        c ? 0xfffff : 0xeffff);
        for (int v = 0; v < 24; v += 23) {
            g_assert_cmphex(spu2_read(qts, c, SPU2_PITCH(v)), ==, 0x3fff);
            g_assert_cmphex(spu2_addr(qts, c, SPU2_SSA(v)), ==, 0x2800);
            g_assert_cmphex(spu2_addr(qts, c, SPU2_SSA(v) + 4), ==, 0x2800);
            g_assert_cmphex(spu2_addr(qts, c, SPU2_SSA(v) + 8), ==, 0x2801);
        }
        g_assert_cmphex(qtest_readw(qts, SPU2_COMMON(c) + SPU2_AVOLL), ==,
                        0x7fff);
        g_assert_cmphex(qtest_readw(qts, SPU2_COMMON(c) + SPU2_BVOLR), ==,
                        0x7fff);
    }
    g_assert_cmphex(qtest_readw(qts, SPU2_IRQINFO), ==, 0);
    g_assert_cmphex(spu2_read(qts, 0, SPU2_PITCH(0) + 2), ==, 0);
}

static void test_spu2(void)
{
    QTestState *qts = ps2_boot(make_bios(true, BIOS_TEST_SIZE));

    spu2_assert_reset(qts);

    /* The sound RAM starts with two looping blocks; the rest is zero. */
    g_assert_cmphex(spu2_peek(qts, 0, 0x27ff), ==, 0);
    g_assert_cmphex(spu2_peek(qts, 0, 0x2800), ==, 0x0707);
    g_assert_cmphex(spu2_peek(qts, 0, 0x2807), ==, 0x0707);
    g_assert_cmphex(spu2_peek(qts, 0, 0x2808), ==, 0);
    g_assert_cmphex(spu2_peek(qts, 1, 0xe86f), ==, 0);
    g_assert_cmphex(spu2_peek(qts, 1, 0xe870), ==, 0x0707);
    g_assert_cmphex(spu2_peek(qts, 1, 0xe877), ==, 0x0707);
    g_assert_cmphex(spu2_peek(qts, 1, 0xe878), ==, 0);

    /* EEA + 2 ignores writes (PCSX2 RegWrite_Null). */
    spu2_write(qts, 0, SPU2_EEA + 2, 0x1234);
    g_assert_cmphex(spu2_addr(qts, 0, SPU2_EEA), ==, 0xeffff);

    /* High bit on IRQA/TSA high halfword does not trigger UB. */
    spu2_set_addr(qts, 0, SPU2_IRQA, 0x80001000u);
    g_assert_cmphex(spu2_addr(qts, 0, SPU2_IRQA), ==, 0x80001000u);

    /* The data port moves TSA by one halfword and wraps at 1 MiB. */
    spu2_set_addr(qts, 0, SPU2_TSA, 0x1000);
    spu2_write(qts, 0, SPU2_DATA, 0x1234);
    spu2_write(qts, 0, SPU2_DATA, 0x5678);
    g_assert_cmphex(spu2_addr(qts, 0, SPU2_TSA), ==, 0x1002);
    g_assert_cmphex(spu2_peek(qts, 1, 0x1000), ==, 0x1234);
    g_assert_cmphex(spu2_read(qts, 1, SPU2_DATA), ==, 0x5678);
    g_assert_cmphex(spu2_addr(qts, 1, SPU2_TSA), ==, 0x1002);
    spu2_set_addr(qts, 1, SPU2_TSA, 0x1fffff);
    spu2_write(qts, 1, SPU2_DATA, 0xaaaa);
    g_assert_cmphex(spu2_addr(qts, 1, SPU2_TSA), ==, 0);
    spu2_write(qts, 1, SPU2_DATA, 0xbbbb);
    g_assert_cmphex(spu2_peek(qts, 0, 0xfffff), ==, 0xaaaa);
    g_assert_cmphex(spu2_read(qts, 0, SPU2_DATA), ==, 0xbbbb);

    /*
     * Reaching IRQA through either core raises IOP interrupt 9 and flags
     * the core in IRQINFO, once until the flag is cleared.
     */
    spu2_set_addr(qts, 0, SPU2_IRQA, 0x1000);
    spu2_set_addr(qts, 1, SPU2_IRQA, 0x1001);
    g_assert_cmphex(spu2_peek(qts, 0, 0x1000), ==, 0x1234);
    g_assert_cmphex(iop_stat(qts) & BIT(IOP_INTC_SPU2), ==, 0);
    spu2_write(qts, 0, SPU2_ATTR, SPU2_ATTR_IRQ);
    g_assert_cmphex(spu2_peek(qts, 1, 0x1000), ==, 0x1234);
    g_assert_cmphex(qtest_readw(qts, SPU2_IRQINFO), ==, 0x4);
    g_assert_cmphex(iop_stat(qts) & BIT(IOP_INTC_SPU2), ==,
                    BIT(IOP_INTC_SPU2));
    spu2_ack_iop(qts);
    g_assert_cmphex(spu2_peek(qts, 0, 0x1000), ==, 0x1234);
    g_assert_cmphex(iop_stat(qts) & BIT(IOP_INTC_SPU2), ==, 0);
    spu2_write(qts, 1, SPU2_ATTR, SPU2_ATTR_IRQ);
    spu2_set_addr(qts, 0, SPU2_TSA, 0x1001);
    spu2_write(qts, 0, SPU2_DATA, 0x9999);
    g_assert_cmphex(qtest_readw(qts, SPU2_IRQINFO), ==, 0xc);
    g_assert_cmphex(iop_stat(qts) & BIT(IOP_INTC_SPU2), ==,
                    BIT(IOP_INTC_SPU2));
    spu2_ack_iop(qts);
    /* Disabling the interrupt of a core clears its flag. */
    spu2_write(qts, 1, SPU2_ATTR, 0);
    g_assert_cmphex(qtest_readw(qts, SPU2_IRQINFO), ==, 0x4);
    spu2_write(qts, 1, SPU2_ATTR, 0);
    spu2_write(qts, 0, SPU2_ATTR, SPU2_ATTR_IRQ | SPU2_ATTR_DMA);
    g_assert_cmphex(qtest_readw(qts, SPU2_IRQINFO), ==, 0x4);
    qtest_writew(qts, SPU2_IRQINFO, 0);
    g_assert_cmphex(spu2_peek(qts, 0, 0x1000), ==, 0x1234);
    g_assert_cmphex(qtest_readw(qts, SPU2_IRQINFO), ==, 0x4);
    spu2_ack_iop(qts);
    /* An IRQA beyond the sound RAM is never reached. */
    qtest_writew(qts, SPU2_IRQINFO, 0);
    spu2_set_addr(qts, 0, SPU2_IRQA, 0x101000);
    g_assert_cmphex(spu2_peek(qts, 0, 0x1000), ==, 0x1234);
    g_assert_cmphex(qtest_readw(qts, SPU2_IRQINFO), ==, 0);
    g_assert_cmphex(iop_stat(qts) & BIT(IOP_INTC_SPU2), ==, 0);
    spu2_write(qts, 0, SPU2_ATTR, 0);

    /*
     * DMA mode sets STATX bit 7; leaving it clears the bit unless a
     * transfer is busy.
     */
    g_assert_cmphex(spu2_read(qts, 0, SPU2_STATX), ==, 0);
    g_assert_cmphex(spu2_read(qts, 1, SPU2_STATX), ==, 0);
    spu2_write(qts, 0, SPU2_ATTR, SPU2_ATTR_DMA);
    g_assert_cmphex(spu2_read(qts, 0, SPU2_STATX), ==, SPU2_READY);
    spu2_write(qts, 0, SPU2_STATX, 0);
    spu2_write(qts, 0, SPU2_ATTR, 3 * SPU2_ATTR_DMA / 2);
    g_assert_cmphex(spu2_read(qts, 0, SPU2_STATX), ==, 0);
    spu2_write(qts, 0, SPU2_STATX, SPU2_BUSY | SPU2_READY);
    spu2_write(qts, 0, SPU2_ATTR, 0);
    g_assert_cmphex(spu2_read(qts, 0, SPU2_STATX), ==,
                    SPU2_BUSY | SPU2_READY);

    /* Key on clears the end flags of its voices; KON and KOFF read 0. */
    spu2_write(qts, 1, SPU2_KON, 0x0005);
    spu2_write(qts, 1, SPU2_KON + 2, 0x0081);
    g_assert_cmphex(spu2_read(qts, 1, SPU2_ENDX), ==, 0xfffa);
    g_assert_cmphex(spu2_read(qts, 1, SPU2_ENDX + 2), ==, 0x7e);
    g_assert_cmphex(spu2_read(qts, 1, SPU2_KON), ==, 0);
    g_assert_cmphex(spu2_read(qts, 1, SPU2_KON + 2), ==, 0);
    spu2_write(qts, 1, SPU2_KOFF, 0x1234);
    spu2_write(qts, 1, SPU2_KOFF + 2, 0x12);
    g_assert_cmphex(spu2_read(qts, 1, SPU2_KOFF), ==, 0);
    g_assert_cmphex(spu2_read(qts, 1, SPU2_KOFF + 2), ==, 0);
    g_assert_cmphex(spu2_read(qts, 0, SPU2_ENDX), ==, 0xffff);
    /* Any write to an ENDX half clears it. */
    spu2_write(qts, 1, SPU2_ENDX + 2, 0x12);
    g_assert_cmphex(spu2_read(qts, 1, SPU2_ENDX + 2), ==, 0);
    g_assert_cmphex(spu2_read(qts, 1, SPU2_ENDX), ==, 0xfffa);
    spu2_write(qts, 1, SPU2_ENDX, 0xffff);
    g_assert_cmphex(spu2_read(qts, 1, SPU2_ENDX), ==, 0);

    /* MVOLX is read-only; the other registers keep what is written. */
    for (int c = 0; c < 2; c++) {
        qtest_writew(qts, SPU2_COMMON(c) + SPU2_MVOLXL, 0x1234);
        qtest_writew(qts, SPU2_COMMON(c) + SPU2_MVOLXR, 0x1234);
        g_assert_cmphex(qtest_readw(qts, SPU2_COMMON(c) + SPU2_MVOLXL), ==,
                        0);
        g_assert_cmphex(qtest_readw(qts, SPU2_COMMON(c) + SPU2_MVOLXR), ==,
                        0);
        qtest_writew(qts, SPU2_COMMON(c), 0x2345);
        g_assert_cmphex(qtest_readw(qts, SPU2_COMMON(c)), ==, 0x2345);
    }
    qtest_writew(qts, SPU2_SPDIF_OUT, 0x0100);
    g_assert_cmphex(qtest_readw(qts, SPU2_SPDIF_OUT), ==, 0x0100);
    spu2_write(qts, 1, SPU2_ADMAS, 0x2);
    g_assert_cmphex(spu2_read(qts, 1, SPU2_ADMAS), ==, 0x2);
    spu2_write(qts, 1, SPU2_PITCH(23), 0x1000);
    g_assert_cmphex(spu2_read(qts, 1, SPU2_PITCH(23)), ==, 0x1000);
    g_assert_cmphex(spu2_read(qts, 0, SPU2_PITCH(23)), ==, 0x3fff);

    /* Low halfword of EEA is read-only. */
    spu2_write(qts, 0, SPU2_EEA + 2, 0x1234);
    g_assert_cmphex(spu2_read(qts, 0, SPU2_EEA + 2), ==, 0xffff);

    /* Byte and unaligned accesses are rejected by .valid = { 2, 2 }. */
    qtest_writeb(qts, SPU2_CORE(0) + SPU2_MMIX, 0);
    g_assert_cmphex(spu2_read(qts, 0, SPU2_MMIX), ==, 0xff0);
    g_assert_cmphex(qtest_readb(qts, SPU2_CORE(0) + SPU2_MMIX), ==, 0);
    qtest_writew(qts, SPU2_CORE(0) + SPU2_MMIX + 1, 0);
    g_assert_cmphex(spu2_read(qts, 0, SPU2_MMIX), ==, 0xff0);
    spu2_set_addr(qts, 0, SPU2_TSA, 0x1000);
    qtest_writeb(qts, SPU2_CORE(0) + SPU2_DATA, 0);
    g_assert_cmphex(qtest_readb(qts, SPU2_CORE(0) + SPU2_DATA), ==, 0);
    g_assert_cmphex(spu2_addr(qts, 0, SPU2_TSA), ==, 0x1000);

    qtest_system_reset(qts);
    spu2_assert_reset(qts);
    g_assert_cmphex(spu2_peek(qts, 0, 0x1000), ==, 0);
    g_assert_cmphex(spu2_peek(qts, 0, 0xfffff), ==, 0);
    g_assert_cmphex(spu2_read(qts, 1, SPU2_ADMAS), ==, 0);
    qtest_quit(qts);
}

static void spu2_dma(QTestState *qts, uint32_t ch, uint32_t madr,
                     uint32_t bcr, uint32_t chcr)
{
    qtest_writel(qts, ch + IOP_DMA_MADR, madr);
    qtest_writel(qts, ch + IOP_DMA_BCR, bcr);
    qtest_writel(qts, ch + IOP_DMA_CHCR, chcr);
    g_assert_cmphex(qtest_readl(qts, ch + IOP_DMA_CHCR), ==,
                    chcr & ~IOP_DMA_CHCR_START);
}

static void test_spu2_dma(void)
{
    QTestState *qts = ps2_boot(make_bios(true, BIOS_TEST_SIZE));
    uint32_t ch4 = IOP_DMA_CH(EE_IOP_DMA1, IOP_DMA_SPU1);
    uint32_t ch7 = IOP_DMA_CH(EE_IOP_DMA2, IOP_DMA_SPU2);
    uint32_t to_spu = IOP_DMA_SLICE | IOP_DMA_CHCR_FROM_RAM;

    qtest_writel(qts, EE_IOP_DMA1 + IOP_DMA_DPCR,
                 IOP_DMA_DPCR_RESET | IOP_DPCR_EN(IOP_DMA_SPU1));
    qtest_writel(qts, EE_IOP_DMA2 + IOP_DMA_DPCR,
                 IOP_DMA_DPCR_RESET | IOP_DPCR_EN(IOP_DMA_SPU2));
    for (int i = 0; i < 16; i++) {
        qtest_writew(qts, EE_IOP_RAM_BASE + 0x1000 + i * 2, 0x1010 * i + 1);
        qtest_writew(qts, EE_IOP_RAM_BASE + 0x2000 + i * 2, 0);
    }

    /* A transfer outside DMA mode clears STATX bit 7, set at reset. */
    g_assert_cmphex(spu2_read(qts, 0, SPU2_STATX), ==, SPU2_READY);
    spu2_set_addr(qts, 0, SPU2_TSA, 0x3000);
    spu2_dma(qts, ch4, 0x1000, 1 << 16 | 8, to_spu);
    g_assert_cmphex(spu2_read(qts, 0, SPU2_STATX), ==, 0);

    /*
     * Channel 4 writes the sound RAM at core 0's TSA and ends the transfer
     * with STATX bit 7 in DMA mode.  IRQA in the block raises the interrupt.
     */
    spu2_write(qts, 0, SPU2_ATTR, SPU2_ATTR_DMA | SPU2_ATTR_IRQ);
    spu2_write(qts, 0, SPU2_STATX, SPU2_BUSY);
    spu2_set_addr(qts, 0, SPU2_TSA, 0x3000);
    spu2_set_addr(qts, 0, SPU2_IRQA, 0x300f);
    spu2_dma(qts, ch4, 0x1000, 2 << 16 | 4, to_spu);
    g_assert_cmphex(qtest_readl(qts, ch4 + IOP_DMA_MADR), ==, 0x1020);
    g_assert_cmphex(spu2_addr(qts, 0, SPU2_TSA), ==, 0x3010);
    g_assert_cmphex(spu2_read(qts, 0, SPU2_STATX), ==, SPU2_READY);
    g_assert_cmphex(qtest_readw(qts, SPU2_IRQINFO), ==, 0x4);
    g_assert_cmphex(iop_stat(qts) & BIT(IOP_INTC_SPU2), ==,
                    BIT(IOP_INTC_SPU2));
    g_assert_cmphex(spu2_peek(qts, 1, 0x2fff), ==, 0);
    for (int i = 0; i < 16; i++) {
        g_assert_cmphex(spu2_read(qts, 1, SPU2_DATA), ==, 0x1010 * i + 1);
    }
    g_assert_cmphex(spu2_read(qts, 1, SPU2_DATA), ==, 0);
    spu2_ack_iop(qts);
    qtest_writew(qts, SPU2_IRQINFO, 0);

    /* Channel 7 reads at core 1's TSA; outside DMA mode bit 7 stays 0. */
    spu2_write(qts, 1, SPU2_ATTR, 0);
    spu2_set_addr(qts, 1, SPU2_TSA, 0x3001);
    spu2_dma(qts, ch7, 0x2000, 1 << 16 | 4, IOP_DMA_SLICE);
    g_assert_cmphex(qtest_readl(qts, ch7 + IOP_DMA_MADR), ==, 0x2010);
    g_assert_cmphex(spu2_addr(qts, 1, SPU2_TSA), ==, 0x3009);
    g_assert_cmphex(spu2_read(qts, 1, SPU2_STATX), ==, 0);
    for (int i = 0; i < 16; i++) {
        g_assert_cmphex(qtest_readw(qts, EE_IOP_RAM_BASE + 0x2000 + i * 2), ==,
                        i < 8 ? 0x1010 * (i + 1) + 1 : 0);
    }

    /*
     * IRQA just outside the block or at its first halfword does not
     * interrupt; at the second halfword it does.
     */
    spu2_set_addr(qts, 0, SPU2_TSA, 0x3000);
    spu2_set_addr(qts, 0, SPU2_IRQA, 0x3010);
    spu2_dma(qts, ch4, 0x1000, 1 << 16 | 8, to_spu);
    spu2_set_addr(qts, 0, SPU2_TSA, 0x3000);
    spu2_set_addr(qts, 0, SPU2_IRQA, 0x2fff);
    spu2_dma(qts, ch4, 0x1000, 1 << 16 | 8, to_spu);
    spu2_set_addr(qts, 0, SPU2_TSA, 0x3000);
    spu2_set_addr(qts, 0, SPU2_IRQA, 0x3000);
    spu2_dma(qts, ch4, 0x1000, 1 << 16 | 8, to_spu);
    g_assert_cmphex(qtest_readw(qts, SPU2_IRQINFO), ==, 0);
    g_assert_cmphex(iop_stat(qts) & BIT(IOP_INTC_SPU2), ==, 0);
    spu2_set_addr(qts, 0, SPU2_TSA, 0x3000);
    spu2_set_addr(qts, 0, SPU2_IRQA, 0x3001);
    spu2_dma(qts, ch4, 0x1000, 1 << 16 | 8, to_spu);
    g_assert_cmphex(qtest_readw(qts, SPU2_IRQINFO), ==, 0x4);
    spu2_ack_iop(qts);
    qtest_writew(qts, SPU2_IRQINFO, 0);

    /* A block wraps at the end of the sound RAM, and so does IRQA. */
    spu2_set_addr(qts, 0, SPU2_TSA, 0xffff8);
    spu2_set_addr(qts, 0, SPU2_IRQA, 0x7);
    spu2_dma(qts, ch4, 0x1000, 1 << 16 | 8, to_spu);
    g_assert_cmphex(spu2_addr(qts, 0, SPU2_TSA), ==, 0x8);
    g_assert_cmphex(qtest_readw(qts, SPU2_IRQINFO), ==, 0x4);
    spu2_ack_iop(qts);
    qtest_writew(qts, SPU2_IRQINFO, 0);
    g_assert_cmphex(spu2_peek(qts, 1, 0xffff8), ==, 1);
    g_assert_cmphex(spu2_peek(qts, 1, 0), ==, 0x1010 * 8 + 1);
    g_assert_cmphex(spu2_peek(qts, 1, 0x7), ==, 0x1010 * 15 + 1);

    /*
     * An empty write clears STATX bit 7.  Auto DMA writes and other sync
     * modes end without a transfer.
     */
    spu2_dma(qts, ch4, 0x1000, 1 << 16, to_spu);
    g_assert_cmphex(spu2_read(qts, 0, SPU2_STATX), ==, 0);
    spu2_write(qts, 1, SPU2_ATTR, SPU2_ATTR_DMA);
    spu2_write(qts, 1, SPU2_STATX, 0);
    spu2_dma(qts, ch7, 0x2000, 0, IOP_DMA_SLICE);
    g_assert_cmphex(spu2_addr(qts, 1, SPU2_TSA), ==, 0x8);
    g_assert_cmphex(spu2_read(qts, 1, SPU2_STATX), ==, SPU2_READY);
    spu2_set_addr(qts, 0, SPU2_TSA, 0x5000);
    spu2_write(qts, 0, SPU2_STATX, SPU2_BUSY);
    spu2_write(qts, 0, SPU2_ADMAS, 0x1);
    spu2_dma(qts, ch4, 0x1000, 1 << 16 | 8, to_spu);
    g_assert_cmphex(qtest_readl(qts, ch4 + IOP_DMA_MADR), ==, 0x1000);
    g_assert_cmphex(spu2_read(qts, 0, SPU2_STATX), ==, 0);
    spu2_dma(qts, ch4, 0x2000, 1 << 16 | 8, IOP_DMA_SLICE);
    g_assert_cmphex(qtest_readl(qts, ch4 + IOP_DMA_MADR), ==, 0x2020);
    spu2_write(qts, 0, SPU2_ADMAS, 0x2);
    spu2_dma(qts, ch4, 0x1000, 1 << 16 | 8, IOP_DMA_CHCR_START |
             IOP_DMA_CHCR_FROM_RAM);
    spu2_dma(qts, ch4, 0x1000, 1 << 16 | 8, to_spu | 0x400);
    g_assert_cmphex(qtest_readl(qts, ch4 + IOP_DMA_MADR), ==, 0x1000);
    g_assert_cmphex(spu2_addr(qts, 0, SPU2_TSA), ==, 0x5010);
    spu2_dma(qts, ch4, 0x1000, 1 << 16 | 8, to_spu);
    g_assert_cmphex(spu2_addr(qts, 0, SPU2_TSA), ==, 0x5020);
    spu2_set_addr(qts, 1, SPU2_TSA, 0x5000);
    spu2_write(qts, 1, SPU2_ADMAS, 0x1);
    spu2_dma(qts, ch7, 0x1000, 1 << 16 | 8, to_spu);
    g_assert_cmphex(qtest_readl(qts, ch7 + IOP_DMA_MADR), ==, 0x1020);
    spu2_write(qts, 1, SPU2_ADMAS, 0x2);
    spu2_dma(qts, ch7, 0x1000, 1 << 16 | 8, to_spu);
    g_assert_cmphex(qtest_readl(qts, ch7 + IOP_DMA_MADR), ==, 0x1000);
    g_assert_cmphex(spu2_addr(qts, 1, SPU2_TSA), ==, 0x5010);

    /* Oversized BCR and unmapped MADR fail fast with DICR.15 bus error. */
    qtest_writel(qts, EE_IOP_DMA1 + IOP_DMA_DICR, 0);
    spu2_dma(qts, ch4, 0x1000, 0xffffffff, to_spu);
    g_assert_cmphex(qtest_readl(qts, EE_IOP_DMA1 + IOP_DMA_DICR) &
                    IOP_DICR_FORCE, ==, IOP_DICR_FORCE);
    qtest_writel(qts, EE_IOP_DMA1 + IOP_DMA_DICR, 0);
    spu2_set_addr(qts, 0, SPU2_TSA, 0x6000);
    spu2_dma(qts, ch4, 0x00800000, 1 << 16 | 4, to_spu);
    g_assert_cmphex(qtest_readl(qts, EE_IOP_DMA1 + IOP_DMA_DICR) &
                    IOP_DICR_FORCE, ==, IOP_DICR_FORCE);
    g_assert_cmphex(spu2_peek(qts, 0, 0x6000), ==, 0);
    qtest_quit(qts);
}

static uint32_t speed_ata_command(QTestState *qts)
{
    qtest_writew(qts, EE_SPEED_BASE + SPEED_ATA_DEVICE, 0);
    qtest_writew(qts, EE_SPEED_BASE + SPEED_ATA_STATUS, ATA_CHECK_POWER);
    return qtest_readw(qts, EE_SPEED_BASE + SPEED_INTR_STAT);
}

/*
 * SPEED INTR_STAT bit 0 follows the ATA interrupt line; INTR_MASK lets it
 * interrupt the IOP on DEV9.  Verify HDD presence, non-mirrored SPEED
 * registers 0x50..0x5b, and ATA PIO sector reads.
 */
static void test_dev9_intr(void)
{
    g_autofree uint8_t *disk = g_malloc0(1 * 1024 * 1024);
    g_autofree char *path = NULL;
    g_autofree char *args = NULL;
    QTestState *qts;

    stw_le_p(disk, 0x1234);
    stw_le_p(disk + 2, 0x5678);
    stw_le_p(disk + 510, 0xaa55);
    path = write_tmp(disk, 1 * 1024 * 1024);
    args = g_strdup_printf("-drive if=ide,format=raw,file=%s", path);
    qts = ps2_boot_args(make_bios(true, BIOS_TEST_SIZE), args);

    unlink(path);
    g_assert_cmphex(qtest_readw(qts, EE_SPEED_BASE + SPEED_REV_8), ==, 0x0002);
    g_assert_cmphex(qtest_readw(qts, EE_SPEED_BASE + SPEED_REG_20), ==, 1);

    /* SPEED 0x50..0x5b must not mirror ATA task file 0x40..0x4b. */
    qtest_writew(qts, EE_SPEED_BASE + SPEED_ATA_NSECTOR, 0x55);
    g_assert_cmphex(qtest_readw(qts, EE_SPEED_BASE + SPEED_ATA_NSECTOR), ==,
                    0x55);
    g_assert_cmphex(qtest_readw(qts, EE_SPEED_BASE + 0x54), ==, 0);
    qtest_writew(qts, EE_SPEED_BASE + 0x54, 0xbeef);
    g_assert_cmphex(qtest_readw(qts, EE_SPEED_BASE + 0x54), ==, 0xbeef);
    g_assert_cmphex(qtest_readw(qts, EE_SPEED_BASE + SPEED_ATA_NSECTOR), ==,
                    0x55);

    g_assert_cmphex(qtest_readw(qts, EE_SPEED_BASE + SPEED_INTR_STAT), ==, 0);
    g_assert_cmphex(speed_ata_command(qts), ==, 1);
    g_assert_cmphex(iop_stat(qts) & BIT(IOP_INTC_DEV9), ==, 0);
    qtest_writew(qts, EE_SPEED_BASE + SPEED_INTR_MASK, 1);
    g_assert_cmphex(qtest_readw(qts, EE_SPEED_BASE + SPEED_INTR_MASK), ==, 1);
    g_assert_cmphex(iop_stat(qts) & BIT(IOP_INTC_DEV9), ==,
                    BIT(IOP_INTC_DEV9));

    /* Bytes are the halves of the registers. */
    g_assert_cmphex(qtest_readb(qts, EE_SPEED_BASE + SPEED_INTR_STAT), ==, 1);
    g_assert_cmphex(qtest_readb(qts, EE_SPEED_BASE + SPEED_INTR_STAT + 1), ==,
                    0);
    qtest_writeb(qts, EE_SPEED_BASE + SPEED_INTR_MASK + 1, 0x12);
    g_assert_cmphex(qtest_readw(qts, EE_SPEED_BASE + SPEED_INTR_MASK), ==,
                    0x1201);
    qtest_writeb(qts, EE_SPEED_BASE + SPEED_INTR_STAT + 1, 0xff);
    g_assert_cmphex(qtest_readw(qts, EE_SPEED_BASE + SPEED_INTR_STAT), ==, 1);
    qtest_writeb(qts, EE_SPEED_BASE + SPEED_INTR_MASK + 1, 0);

    /* Writes do not clear a cause; reading the ATA status does. */
    qtest_writew(qts, EE_SPEED_BASE + SPEED_INTR_STAT, 0);
    g_assert_cmphex(qtest_readw(qts, EE_SPEED_BASE + SPEED_INTR_STAT), ==, 1);
    qtest_writel(qts, EE_IOP_INTC + IOP_INTC_STAT, 0);
    qtest_readw(qts, EE_SPEED_BASE + SPEED_ATA_STATUS);
    g_assert_cmphex(qtest_readw(qts, EE_SPEED_BASE + SPEED_INTR_STAT), ==, 0);
    g_assert_cmphex(iop_stat(qts) & BIT(IOP_INTC_DEV9), ==, 0);
    g_assert_cmphex(speed_ata_command(qts), ==, 1);
    g_assert_cmphex(iop_stat(qts) & BIT(IOP_INTC_DEV9), ==,
                    BIT(IOP_INTC_DEV9));

    /* Masking the cause drops the line, unmasking raises it again. */
    qtest_writew(qts, EE_SPEED_BASE + SPEED_INTR_MASK, 0);
    qtest_writel(qts, EE_IOP_INTC + IOP_INTC_STAT, 0);
    qtest_writew(qts, EE_SPEED_BASE + SPEED_INTR_MASK, 1);
    g_assert_cmphex(iop_stat(qts) & BIT(IOP_INTC_DEV9), ==,
                    BIT(IOP_INTC_DEV9));

    /* Read LBA 0 via 16-bit ATA PIO. */
    qtest_readw(qts, EE_SPEED_BASE + SPEED_ATA_STATUS);
    qtest_writew(qts, EE_SPEED_BASE + SPEED_ATA_NSECTOR, 1);
    qtest_writew(qts, EE_SPEED_BASE + SPEED_ATA_SECTOR, 0);
    qtest_writew(qts, EE_SPEED_BASE + SPEED_ATA_LCYL, 0);
    qtest_writew(qts, EE_SPEED_BASE + SPEED_ATA_HCYL, 0);
    qtest_writew(qts, EE_SPEED_BASE + SPEED_ATA_DEVICE, 0xe0);
    qtest_writew(qts, EE_SPEED_BASE + SPEED_ATA_STATUS, ATA_READ_SECTORS);
    g_assert_cmphex(qtest_readw(qts, EE_SPEED_BASE + SPEED_INTR_STAT), ==, 1);
    g_assert_cmphex(qtest_readw(qts, EE_SPEED_BASE + SPEED_ATA_DATA), ==,
                    0x1234);
    g_assert_cmphex(qtest_readw(qts, EE_SPEED_BASE + SPEED_ATA_DATA), ==,
                    0x5678);
    for (int i = 2; i < 255; i++) {
        g_assert_cmphex(qtest_readw(qts, EE_SPEED_BASE + SPEED_ATA_DATA), ==,
                        0);
    }
    g_assert_cmphex(qtest_readw(qts, EE_SPEED_BASE + SPEED_ATA_DATA), ==,
                    0xaa55);

    qtest_system_reset(qts);
    g_assert_cmphex(qtest_readw(qts, EE_SPEED_BASE + SPEED_INTR_STAT), ==, 0);
    g_assert_cmphex(qtest_readw(qts, EE_SPEED_BASE + SPEED_INTR_MASK), ==, 0);
    /* The line went down with the reset, so the next cause raises it. */
    qtest_writew(qts, EE_SPEED_BASE + SPEED_INTR_MASK, 1);
    g_assert_cmphex(speed_ata_command(qts), ==, 1);
    g_assert_cmphex(iop_stat(qts) & BIT(IOP_INTC_DEV9), ==,
                    BIT(IOP_INTC_DEV9));
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);

    qtest_add_func("ps2/memory-map", test_memory_map);
    qtest_add_func("ps2/rom", test_rom);
    qtest_add_func("ps2/intc", test_intc);
    qtest_add_func("ps2/irq", test_irq);
    qtest_add_func("ps2/sio", test_sio);
    qtest_add_func("ps2/mch", test_mch);
    qtest_add_func("ps2/dmac", test_dmac);
    qtest_add_func("ps2/dve", test_dve);
    qtest_add_func("ps2/gs/gif", test_gs_gif);
    qtest_add_func("ps2/gif", test_gif);
    qtest_add_func("ps2/vif1", test_vif1_vu1);
    qtest_add_func("ps2/vif0", test_vif0);
    qtest_add_func("ps2/sbus", test_sbus);
    qtest_add_func("ps2/iop-intc", test_iop_intc);
    qtest_add_func("ps2/iop-rcnt", test_iop_rcnt);
    qtest_add_func("ps2/iop-ssbus", test_iop_ssbus);
    qtest_add_func("ps2/sif-ee", test_sif_ee);
    qtest_add_func("ps2/iop-dma", test_iop_dma);
    qtest_add_func("ps2/sif-dma", test_sif_dma);
    if (qtest_has_accel("tcg")) {
        qtest_add_func("ps2/cop2", test_cop2);
        qtest_add_func("ps2/prid-split", test_prid_split);
        qtest_add_func("ps2/boot/elf", test_boot_elf);
        qtest_add_func("ps2/boot/lite-bios-wait", test_lite_bios_wait);
        qtest_add_func("ps2/sif-iop", test_sif_iop);
    }
    qtest_add_func("ps2/gs/migrate-idle", test_gs_migrate_idle);
#ifdef CONFIG_PIXMAN
    qtest_add_func("ps2/gs/field", test_gs_field);
    qtest_add_func("ps2/gs/raster", test_gs_raster);
#endif
    qtest_add_data_func("ps2/boot/bios", GSIZE_TO_POINTER(BIOS_TEST_SIZE),
                        test_boot_bios);
    qtest_add_data_func("ps2/boot/bios-large", GSIZE_TO_POINTER(ROM_SIZE + 1),
                        test_boot_bios);
    qtest_add_func("ps2/boot/none", test_boot_none);
    qtest_add_func("ps2/boot/bad", test_boot_bad);
    qtest_add_func("ps2/boot/no-romver", test_boot_no_romver);
    qtest_add_func("ps2/boot/elf-bad-entry", test_boot_elf_bad_entry);
    qtest_add_func("ps2/boot/elf64", test_boot_elf64);
    qtest_add_func("ps2/boot/bad-cpu", test_boot_bad_cpu);
    qtest_add_func("ps2/boot/lite-bios-bad", test_lite_bios_bad);
    qtest_add_func("ps2/cdvd/ncmd", test_cdvd_ncmd);
    qtest_add_func("ps2/cdvd/scmd", test_cdvd_scmd);
    qtest_add_func("ps2/cdvd/elf", test_cdvd_elf);
    qtest_add_func("ps2/cdvd/files", test_cdvd_files);
    qtest_add_func("ps2/sio2", test_sio2);
    qtest_add_func("ps2/sio2/dma", test_sio2_dma);
    qtest_add_func("ps2/spu2", test_spu2);
    qtest_add_func("ps2/spu2/dma", test_spu2_dma);
    qtest_add_func("ps2/dev9/intr", test_dev9_intr);

    return g_test_run();
}
