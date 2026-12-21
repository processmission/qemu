/*
 * Sony PlayStation 2 lite BIOS reset code, shared by the EE and the IOP
 *
 * Copyright (c) 2026 Process Mission
 * Copyright (c) 2026 Mig Yang <temashking@foxmail.com>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "lite-bios.h"

	.set	noreorder
	.set	noat

	.section .reset, "ax"
	.globl	_start
_start:
	mfc0	$k0, CP0_PRID
	nop
	sltiu	$k0, $k0, PRID_MIN_EE
	beqz	$k0, ee_start
	nop
	j	iop_start
	nop

	.org	LB_HEADER
	.word	LB_MAGIC
	.word	LB_VERSION
	/* The entry point of the EE kernel, set by the board. */
	.word	0
	.word	0

/* No exceptions are expected while booting. */
	.org	0x180
iop_exception:
	b	iop_exception
	nop

	.org	0x200
ee_tlb_refill:
	b	ee_tlb_refill
	nop

	.org	0x280
ee_counter:
	b	ee_counter
	nop

	.org	0x300
ee_debug:
	b	ee_debug
	nop

	.org	0x380
ee_exception:
	b	ee_exception
	nop

	.org	0x400
ee_interrupt:
	b	ee_interrupt
	nop
