/*
 * Sony PlayStation 2 lite BIOS linker script
 *
 * Copyright (c) 2026 Process Mission
 * Copyright (c) 2026 Mig Yang <temashking@foxmail.com>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

OUTPUT_FORMAT("elf32-tradlittlemips")
OUTPUT_ARCH(mips)
ENTRY(_start)

SECTIONS {
	. = 0xbfc00000;
	.reset : {
		*(.reset)
	}
	/* The EE and the IOP start at fixed offsets, as with a Sony BIOS. */
	. = 0xbfc00800;
	.ee : {
		*(.ee)
	}
	. = 0xbfc02000;
	.iop : {
		*(.iop)
	}
	/* The kernel runs from IOP RAM, which kuseg maps as it is. */
	.kernel 0x1000 : AT(LOADADDR(.iop) + SIZEOF(.iop)) {
		_kernel_start = .;
		*(.text*)
		*(.rodata*)
		*(.data*)
		. = ALIGN(16);
		_kernel_end = .;
	}
	_kernel_rom = LOADADDR(.kernel);
	/* The list of modules, where the EE looks for it */
	_module_list = 0x800;
	.bss (NOLOAD) : {
		_bss_start = .;
		*(.bss*)
		*(COMMON)
		. = ALIGN(16);
		_bss_end = .;
	}
	/* RESET is all code before ROMDIR, which follows it. */
	. = LOADADDR(.kernel) + SIZEOF(.kernel);
	_reset_size = . - 0xbfc00000;
	. = ALIGN(16);
	.romdir : AT(ADDR(.romdir)) {
		*(.romdir)
	}
	_rom_end = .;

	/DISCARD/ : {
		*(.reginfo .MIPS.abiflags .pdr .gnu.attributes)
		*(.comment .note*)
	}
}

ASSERT(_rom_end - 0xbfc00000 <= 0x8000, "the lite BIOS exceeds 32 KiB")
ASSERT(_bss_end < 0x200000 - 16, "the IOP kernel exceeds IOP RAM")
