/*
 * Sony PlayStation 2 lite BIOS IOP entry and exception code
 *
 * Copyright (c) 2026 Process Mission
 * Copyright (c) 2026 Mig Yang <temashking@foxmail.com>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "lite-bios.h"

	.set	noreorder
	.set	noat

/* The kernel runs from IOP RAM, where the ROM holds a copy of it. */
	.section .iop, "ax"
	.globl	iop_start
iop_start:
	mtc0	$zero, CP0_STATUS
	la	$sp, boot_stack_top

	la	$t0, _kernel_rom
	la	$t1, _kernel_start
	la	$t2, _kernel_end
1:	lw	$t3, 0($t0)
	addiu	$t0, $t0, 4
	sw	$t3, 0($t1)
	addiu	$t1, $t1, 4
	sltu	$t3, $t1, $t2
	bnez	$t3, 1b
	nop

	la	$t1, _bss_start
	la	$t2, _bss_end
2:	sw	$zero, 0($t1)
	addiu	$t1, $t1, 4
	sltu	$t3, $t1, $t2
	bnez	$t3, 2b
	nop

	la	$t0, exc_vector
	li	$t1, IOP_EXC_VECTOR
	addiu	$t2, $t0, 16
3:	lw	$t3, 0($t0)
	addiu	$t0, $t0, 4
	sw	$t3, 0($t1)
	sltu	$t3, $t0, $t2
	bnez	$t3, 3b
	addiu	$t1, $t1, 4

	la	$t0, iop_main
	jr	$t0
	nop

	.text
/* Copied to the exception vector */
exc_vector:
	lui	$k0, %hi(exc_entry)
	addiu	$k0, $k0, %lo(exc_entry)
	jr	$k0
	nop

/* Save the context of the current thread, handle, resume a thread. */
exc_entry:
	lui	$k0, %hi(cur_ctx)
	lw	$k0, %lo(cur_ctx)($k0)
	nop
	.irp	n, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, \
		17, 18, 19, 20, 21, 22, 23, 24, 25, 28, 29, 30, 31
	sw	$\n, (\n * 4)($k0)
	.endr
	mfhi	$t0
	mflo	$t1
	sw	$t0, CTX_HI($k0)
	sw	$t1, CTX_LO($k0)
	mfc0	$t0, CP0_EPC
	mfc0	$t1, CP0_STATUS
	sw	$t0, CTX_EPC($k0)
	sw	$t1, CTX_SR($k0)

	la	$sp, exc_stack_top
	mfc0	$a0, CP0_CAUSE
	jal	exc_handler
	nop

	.globl	kernel_start
kernel_start:
	lui	$k0, %hi(cur_ctx)
	lw	$k0, %lo(cur_ctx)($k0)
	nop
	lw	$t0, CTX_HI($k0)
	lw	$t1, CTX_LO($k0)
	mthi	$t0
	mtlo	$t1
	/* IEc stays clear until RFE pops the mode of the thread. */
	lw	$t0, CTX_SR($k0)
	nop
	mtc0	$t0, CP0_STATUS
	.irp	n, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, \
		17, 18, 19, 20, 21, 22, 23, 24, 25, 28, 29, 30, 31
	lw	$\n, (\n * 4)($k0)
	.endr
	lw	$k1, CTX_EPC($k0)
	nop
	jr	$k1
	rfe

/* Let the kernel pick the thread to run. */
	.globl	kernel_yield
kernel_yield:
	syscall
	jr	$ra
	nop

	.globl	kernel_reboot
kernel_reboot:
	mtc0	$zero, CP0_STATUS
	la	$t0, iop_start
	jr	$t0
	nop

	.bss
	.balign	16
	.space	1024
boot_stack_top:
	.space	1024
exc_stack_top:
