/*
 * Sony PlayStation 2 lite BIOS ROM directory and files
 *
 * Copyright (c) 2026 Process Mission
 * Copyright (c) 2026 Mig Yang <temashking@foxmail.com>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "lite-bios.h"

#define ET_SCE_IOPRELEXEC   0xff80
#define EM_MIPS             8
#define EV_CURRENT          1
#define SHT_PROGBITS        1
#define SHT_STRTAB          3
#define SHT_IOPMOD          0x70000080
#define IRX_EXPORT_MAGIC    0x41c00000

/* A 16-byte entry: a name of up to 9 characters, EXTINFO size, file size */
.macro	romdir_entry name, size
.Lname\@:
	.ascii	"\name"
	.fill	10 - (. - .Lname\@), 1, 0
	.hword	0
	.word	\size
.endm

.macro	irx_shdr name, type, offset, size
	.word	\name, \type, 0, 0, \offset, \size, 0, 0, 4, 0
.endm

/*
 * An IRX object: ELF header, .iopmod with the module name, .text with the
 * export tables of the libraries, .shstrtab and the section headers.
 */
.macro	irx_begin id, modname
\id:
	.byte	0x7f, 'E', 'L', 'F', 1, 1, EV_CURRENT, 0
	.fill	8, 1, 0
	.hword	ET_SCE_IOPRELEXEC, EM_MIPS
	.word	EV_CURRENT, 0, 0, \id\()_shdr - \id, 0
	.hword	52, 32, 0, 40, 4, 3
\id\()_iopmod:
	.word	0xffffffff, 0, 0, \id\()_text_end - \id\()_text, 0, 0
	.hword	0x0101
	.asciz	"\modname"
\id\()_iopmod_end:
	.balign	4
\id\()_text:
.endm

/* A library with no functions, which ends its table with a zero. */
.macro	irx_export lib, version
	.word	IRX_EXPORT_MAGIC, 0, \version
.Llib\@:
	.ascii	"\lib"
	.fill	8 - (. - .Llib\@), 1, 0
	.word	0
.endm

.macro	irx_end id
\id\()_text_end:
\id\()_strtab:
	.byte	0
	.asciz	".iopmod"
	.asciz	".text"
	.asciz	".shstrtab"
\id\()_strtab_end:
	.balign	4
\id\()_shdr:
	.fill	40, 1, 0
	irx_shdr 1, SHT_IOPMOD, \id\()_iopmod - \id, \
		\id\()_iopmod_end - \id\()_iopmod
	irx_shdr 9, SHT_PROGBITS, \id\()_text - \id, \
		\id\()_text_end - \id\()_text
	irx_shdr 15, SHT_STRTAB, \id\()_strtab - \id, \
		\id\()_strtab_end - \id\()_strtab
\id\()_end:
.endm

	.section .romdir, "a"
	.globl	romdir
romdir:
	romdir_entry RESET, _reset_size
	romdir_entry ROMDIR, romdir_end - romdir
	romdir_entry EXTINFO, 0
	romdir_entry ROMVER, romver_end - romver
	romdir_entry IOPKERN, iopkern_end - iopkern
	romdir_entry ADDDRV, adddrv_end - adddrv
	.fill	16, 1, 0
romdir_end:

/* Version 2.30, Europe, consumer console, dated 2004-06-14 */
	.balign	16
romver:
	.asciz	"0230EC20040614\n"
romver_end:

/* The libraries of the IOP kernel, for the IRX modules of Linux */
	.balign	16
	irx_begin iopkern, "IOP_lite_kernel"
	irx_export loadcore, 0x0101
	irx_export intrman, 0x0102
	irx_export sifman, 0x0101
	irx_export sifcmd, 0x0101
	irx_export thbase, 0x0101
	irx_export thsemap, 0x0101
	irx_end iopkern

	.balign	16
	irx_begin adddrv, "Add_file_driver"
	irx_end adddrv
	.balign	16
