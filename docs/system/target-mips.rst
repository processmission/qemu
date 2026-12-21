.. _MIPS-System-emulator:

MIPS System emulator
--------------------

Four executables cover simulation of 32 and 64-bit MIPS systems in both
endian options, ``qemu-system-mips``, ``qemu-system-mipsel``,
``qemu-system-mips64`` and ``qemu-system-mips64el``. Seven different
machine types are emulated:

-  The MIPS Malta prototype board \"malta\"

-  The MIPS Boston board \"boston\". This machine needs the 64-bit
   emulator.

-  An ACER Pica \"pica61\". This machine needs the 64-bit emulator.

-  A MIPS Magnum R4000 machine \"magnum\". This machine needs the
   64-bit emulator.

-  A Lemote Fuloong 2E \"fuloong2e\". This machine needs the 64-bit
   little endian emulator, ``qemu-system-mips64el``.

-  A Loongson-3 virtual platform \"loongson3-virt\". This machine needs
   the 64-bit little endian emulator, ``qemu-system-mips64el``.

-  A Sony PlayStation 2 \"ps2\". This machine needs the 64-bit little
   endian emulator, ``qemu-system-mips64el``.

The Malta emulation supports the following devices:

-  Core board with MIPS 24Kf CPU and Galileo system controller

-  PIIX4 PCI/USB/SMbus controller

-  The Multi-I/O chip's serial device

-  PCI network cards (PCnet32 and others)

-  Malta FPGA serial device

-  Cirrus (default) or any other PCI VGA graphics card

The Boston board emulation supports the following devices:

-  Xilinx FPGA, which includes a PCIe root port and an UART

-  Intel EG20T PCH connects the I/O peripherals, but only the SATA bus
   is emulated

The ACER Pica emulation supports:

-  MIPS R4000 CPU

-  PC-style IRQ and DMA controllers

-  PC Keyboard

-  IDE controller

The MIPS Magnum R4000 emulation supports:

-  MIPS R4000 CPU

-  PC-style IRQ controller

-  PC Keyboard

-  SCSI controller

-  G364 framebuffer

The Fuloong 2E emulation supports:

-  Loongson 2E CPU

-  Bonito64 system controller as North Bridge

-  VT82C686 chipset as South Bridge

-  RTL8139D as a network card chipset

The Loongson-3 virtual platform emulation supports:

-  Loongson 3A CPU

-  LIOINTC as interrupt controller

-  GPEX and virtio as peripheral devices

.. _ps2:

Sony PlayStation 2 (``ps2``)
~~~~~~~~~~~~~~~~~~~~~~~~~~~~

The ``ps2`` machine models the PlayStation 2 with a fixed 32 MiB of main
RAM (passing another ``-m`` size is rejected).  ``-kernel`` takes either
a PlayStation 2 BIOS image or a Linux kernel for the PlayStation 2.

A BIOS image is a raw dump of the boot ROM, recognized by its ROM
directory, which starts with the RESET file and lists a ROMVER file.
QEMU maps its first 4 MiB as the boot ROM.  The Emotion Engine and the
I/O processor (IOP) both run it from the reset vector, and its reset
code tells them apart by their processor ID.  The two processors
exchange the SIF flags and their first SIF DMA transfers, and the IOP
reads the console configuration from the CD/DVD drive controller and
ends its boot.  The BIOS then shows its system menu, with the Browser
and System Configuration entries, on the graphic console.  With no
controller emulated, the menu cannot be operated.

The CD/DVD drive controller keeps the console configuration in a 1 KiB
NVM, and reports its version from a 4-byte MechaCon version file.
QEMU loads them from the ``.NVM``/``.nvm`` and ``.MEC``/``.mec`` files
next to the BIOS image, as PCSX2 does, or from the files given with the
``nvm`` and ``mec`` machine options::

  qemu-system-mips64el -M ps2,nvm=scph39001.nvm,mec=scph39001.mec \
      -kernel scph39001.bin

Without an NVM file, the NVM starts with the default configuration of
the region of the BIOS.  Writes to the NVM are not saved to the file.

An ELF file is loaded as the Linux kernel, such as the one built by the
meta-playstation2 layer (``linux-ps2``, ``ps2_defconfig``), with its
OpenGL library and the games that draw through it.  QEMU then loads
``ps2-lite-bios.bin``, a small boot ROM built from
``pc-bios/ps2-lite-bios/``, into the BIOS ROM, and configures the CD/DVD
controller with model ``SCPH-50004`` matching the European v2.30
``ROMVER`` (``0230EC20040614``) in the lite BIOS.  Its IOP code reports
that the IOP has booted, and its EE code then jumps to the kernel.  The
IOP goes on running the small kernel of the boot ROM, which links and
runs the IOP modules that Linux loads, and answers the remote procedure
calls that Linux makes to them.

The ``litebios`` machine option loads another boot ROM (it is ignored
with a warning when no ELF kernel is passed or when booting a BIOS
image)::

  qemu-system-mips64el -M ps2,litebios=my-lite-bios.bin -kernel vmlinux

The PlayStation 2 emulation supports:

-  Emotion Engine with an R5900 CPU, its FPU and 32 MiB of RAM, and the
   scratchpad RAM mapped through TLB entries

-  RDRAM serial interface of the memory controller

-  I/O processor with an R3000A CPU, 2 MiB of RAM, its interrupt
   controller, its DMA controller (the SIF, SIO2 and SPU2 channels), its
   six root counters and its SSBUS configuration registers

-  Interrupt and DMA controllers, timers and the serial port (``ttyS0``)

-  Vector unit 0, as coprocessor 2 of the CPU, which also starts its
   microprograms, and its interface VIF0, which loads and runs VU0
   microprograms from its FIFO and from DMA channel 0

-  Vector unit 1 and its interface VIF1, which load and run VU1
   microprograms that pass their GIF packets to the GS (``XGKICK``),
   along with ``MSKPATH3`` masking and VIF1 ``I``-bit interrupts;
   full GIF PATH1/PATH2/PATH3 arbitration, VU1 completion interrupts,
   and ``FLUSHE``/``FLUSH``/``FLUSHA`` synchronization are not implemented

-  Graphics Synthesizer and GIF, fed by VU1, VIF1 and the GIF FIFO,
   with a graphic console showing the frame buffer in frame or field
   mode.  Drawing covers points, lines, triangles and sprites, with
   textures, colour lookup tables, fog, alpha and depth tests, alpha
   blending, and host-to-local, local-to-local, and local-to-host (via
   VIF1) transfers.  There is no antialiasing, mipmapping or bilinear
   filtering.

-  Serial port of the video encoder (DVE)

-  CD/DVD drive controller without a disc: N-command status and errors,
   the S-commands for the MechaCon version, the tray, the real time
   clock, the NVM and the console configuration, and its interrupt

-  SIO2 serial interface without controllers or memory cards: commands
   written by the IOP or sent by IOP DMA find no peripheral and every
   reply byte is 0xff

-  SPU2 registers, its 2 MiB of sound RAM, its IOP DMA channels and its
   interrupt, without sound output, voices, effects or auto DMA

-  SIF registers of the EE and the IOP, and SIF DMA between them

-  USB OHCI host controller of the IOP, with two ports

-  Expansion bay with the SPEED chip, its interrupt, and an ATA PIO hard
   disk given with ``-drive if=ide`` (ATA DMA, SMAP Ethernet networking,
   and EEPROM bit-banging are not implemented)

There is no sound output, disc, network adapter, controller or memory
card.  Accesses to the devices that are not emulated, such as the IPU,
are logged with ``-d unimp``.

The kernel must be a 32-bit little endian MIPS ELF file linked in KSEG0.
As there is no way to pass a command line or an initial RAM disk to it,
``-append`` and ``-initrd`` are ignored with a warning; build them into
the kernel with ``CONFIG_CMDLINE`` and ``CONFIG_INITRAMFS_SOURCE``.  For
both the frame buffer and the serial port as consoles, with the shell on
the serial port, use ``console=tty0 console=ttyS0``.

Example::

   qemu-system-mips64el -M ps2 -kernel vmlinux -serial stdio \
       -drive file=hdd.img,if=ide,format=raw \
       -device usb-kbd -device usb-storage,drive=usbd \
       -drive file=usb.img,if=none,id=usbd,format=raw

The BIOS prints its start-up messages on the serial port::

   qemu-system-mips64el -M ps2 -kernel SCPH-39001.BIN -serial stdio

.. include:: cpu-models-mips.rst.inc

.. _nanoMIPS-System-emulator:

nanoMIPS System emulator
~~~~~~~~~~~~~~~~~~~~~~~~

Executable ``qemu-system-mipsel`` also covers simulation of 32-bit
nanoMIPS system in little endian mode:

-  nanoMIPS I7200 CPU

Example of ``qemu-system-mipsel`` usage for nanoMIPS is shown below:

Download ``<disk_image_file>`` from
https://mipsdistros.mips.com/LinuxDistro/nanomips/buildroot/index.html.

Download ``<kernel_image_file>`` from
https://mipsdistros.mips.com/LinuxDistro/nanomips/kernels/v4.15.18-432-gb2eb9a8b07a1-20180627102142/index.html.

Start system emulation of Malta board with nanoMIPS I7200 CPU::

   qemu-system-mipsel -cpu I7200 -kernel <kernel_image_file> \
       -M malta -serial stdio -m <memory_size> -drive file=<disk_image_file>,format=raw \
       -append "mem=256m@0x0 rw console=ttyS0 vga=cirrus vesa=0x111 root=/dev/sda"
