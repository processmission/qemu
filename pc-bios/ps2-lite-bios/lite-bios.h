/*
 * Sony PlayStation 2 lite BIOS definitions
 *
 * Copyright (c) 2026 Process Mission
 * Copyright (c) 2026 Mig Yang <temashking@foxmail.com>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef PS2_LITE_BIOS_H
#define PS2_LITE_BIOS_H

/*
 * The header that the board patches, at a fixed ROM offset.
 * Keep in sync with hw/mips/ps2.c and tests/qtest/ps2-test.c.
 */
#define LB_HEADER           0x40
#define LB_MAGIC            0x4c325350  /* "PS2L" */
#define LB_VERSION          1
#define LB_EE_ENTRY         0x48

#define LB_ROM_BASE         0xbfc00000

/* COP0 */
#define CP0_STATUS          $12
#define CP0_CAUSE           $13
#define CP0_EPC             $14
#define CP0_PRID            $15

/* The PRId of the R5900 is 0x2e20, the one of the IOP is below. */
#define PRID_MIN_EE         0x100

/* CU0, BEV and the R5900 EIE master enable */
#define EE_STATUS           0x10410000

/* SIF flags of the IOP, as seen by the EE and by the IOP */
#define EE_SIF_SMFLG        0xb000f230
#define IOP_SIF_SMFLG       0xbd000030
#define SIF_SIFINIT         0x10000
#define SIF_CMDINIT         0x20000
#define SIF_BOOTEND         0x40000

/* The IOP exception vector, with BEV clear */
#define IOP_EXC_VECTOR      0x80000080

/* The saved registers of a thread: r1-r31, HI, LO, EPC and Status */
#define CTX_HI              (32 * 4)
#define CTX_LO              (33 * 4)
#define CTX_EPC             (34 * 4)
#define CTX_SR              (35 * 4)
#define CTX_SIZE            (36 * 4)

#endif
