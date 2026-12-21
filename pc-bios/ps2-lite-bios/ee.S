/*
 * Sony PlayStation 2 lite BIOS EE stage
 *
 * Copyright (c) 2026 Process Mission
 * Copyright (c) 2026 Mig Yang <temashking@foxmail.com>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "lite-bios.h"

	.set	noreorder
	.set	noat

	.section .ee, "ax"
	.globl	ee_start
ee_start:
	lui	$t0, %hi(EE_STATUS)
	mtc0	$t0, CP0_STATUS
	/* sync.p */
	.word	0x0000040f

	/* Wait for the IOP to boot. */
	lui	$t0, %hi(EE_SIF_SMFLG)
	lui	$t2, %hi(SIF_BOOTEND)
1:	lw	$t1, %lo(EE_SIF_SMFLG)($t0)
	nop
	and	$t1, $t1, $t2
	beqz	$t1, 1b
	nop

	lui	$t0, %hi(LB_ROM_BASE + LB_EE_ENTRY)
	lw	$t0, %lo(LB_ROM_BASE + LB_EE_ENTRY)($t0)
	nop
	jr	$t0
	nop
