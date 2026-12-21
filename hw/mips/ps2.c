/*
 * Sony PlayStation 2
 *
 * Copyright (c) 2026 Process Mission
 * Copyright (c) 2026 Mig Yang <temashking@foxmail.com>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "qemu/units.h"
#include "qapi/error.h"
#include "qemu/ctype.h"
#include "qemu/datadir.h"
#include "qemu/error-report.h"
#include "target/mips/cpu.h"
#include "hw/core/boards.h"
#include "hw/core/loader.h"
#include "hw/core/qdev-properties.h"
#include "hw/core/split-irq.h"
#include "hw/core/sysbus.h"
#include "hw/audio/ps2_spu2.h"
#include "hw/display/ps2_dve.h"
#include "hw/ide/mmio.h"
#include "hw/mips/mips.h"
#include "hw/mips/ps2_ee.h"
#include "hw/mips/ps2_iop.h"
#include "hw/misc/ps2_cdvd.h"
#include "hw/misc/ps2_dev9.h"
#include "hw/misc/ps2_sif.h"
#include "hw/misc/unimp.h"
#include "hw/usb/hcd-ohci.h"
#include "system/address-spaces.h"
#include "system/blockdev.h"
#include "system/system.h"
#include "elf.h"

#define PS2_RAM_SIZE        (32 * MiB)
#define PS2_SIF_BASE        0x1000f200
#define PS2_GS_BASE         0x12000000
#define PS2_ROM1_BASE       0x1e000000
#define PS2_ROM2_BASE       0x1e400000
#define PS2_ROM0_BASE       0x1fc00000
#define PS2_ROM_SIZE        (4 * MiB)
#define PS2_DVE_BASE        0x1a000000

/* The EE reaches parts of the IOP bus through these SBUS windows. */
#define PS2_EE_SPEED_BASE   0x14000000
#define PS2_EE_IOP_RAM_BASE 0x1c000000
#define PS2_EE_IOP_RAM_SIZE (8 * MiB)
#define PS2_EE_IOP_IO_BASE  0x1f000000
#define PS2_EE_IOP_IO_SIZE  0xa00000

/* IOP physical addresses. */
#define PS2_IOP_SPEED_BASE  0x10000000
#define PS2_IOP_SIF_BASE    0x1d000000
#define PS2_IOP_CDVD_BASE   0x1f402000
#define PS2_IOP_DEV9_BASE   0x1f801460
#define PS2_IOP_OHCI_BASE   0x1f801600
#define PS2_IOP_SPU2_BASE   0x1f900000

#define PS2_UNIMPLEMENTED(name, base, size) \
    { "unimpl-" name, "ps2." name, base, size, -1000 }

static const hwaddr ps2_rom_base[] = {
    PS2_ROM0_BASE, PS2_ROM1_BASE, PS2_ROM2_BASE,
};

#define TYPE_PS2_MACHINE    MACHINE_TYPE_NAME("ps2")
OBJECT_DECLARE_SIMPLE_TYPE(PS2MachineState, PS2_MACHINE)

struct PS2MachineState {
    MachineState parent_obj;

    MemoryRegion rom[ARRAY_SIZE(ps2_rom_base)];
    MemoryRegion iop_mem;
    MemoryRegion iop_rom[ARRAY_SIZE(ps2_rom_base)];
    MemoryRegion sbus[3];
    MemoryRegion ata_cmd;
    char *nvm;
    char *mec;
    char *litebios;
};

static const UnimplementedDeviceConfig ps2_unimpl_devices[] = {
    PS2_UNIMPLEMENTED("dve", PS2_DVE_BASE, 0x10000),
    { }
};

static const UnimplementedDeviceConfig ps2_iop_unimpl_devices[] = {
    PS2_UNIMPLEMENTED("dev9-exp", 0x16000000, 0x200000),
    PS2_UNIMPLEMENTED("iop-exp1", 0x1f000000, 0x10000),
    /* The second SPU2 window that the BIOS maps through the SSBUS */
    PS2_UNIMPLEMENTED("spu2-ext", 0x1f900800, 0x800),
    { }
};

#define PS2_ROMVER_LEN      14

/* Each ROM file is padded to a multiple of 16 bytes. */
#define PS2_ROM_ALIGN       16

typedef struct PS2RomDirEntry {
    char name[10];
    uint16_t extinfo_size;
    uint32_t size;
} QEMU_PACKED PS2RomDirEntry;

/*
 * The ROM that starts an ELF kernel, and its header.
 * Keep in sync with pc-bios/ps2-lite-bios/lite-bios.h and
 * tests/qtest/ps2-test.c.
 */
#define PS2_LITE_BIOS               "ps2-lite-bios.bin"
#define PS2_LITE_BIOS_MAGIC         0x4c325350  /* "PS2L" */
#define PS2_LITE_BIOS_VERSION       1
#define PS2_LITE_BIOS_HEADER        0x40
#define PS2_LITE_BIOS_EE_ENTRY      0x48

/*
 * A BIOS image has a ROMDIR, which starts with RESET, the file at offset 0,
 * and lists a ROMVER file inside the image.  Small images (such as FPS2BIOS
 * or test images) are accepted as long as ROMVER lies inside the image.
 * Store the offset of ROMVER in *romver and return false if there is none.
 */
static bool ps2_find_romver(const uint8_t *image, size_t size,
                            uint64_t *romver)
{
    const PS2RomDirEntry *dir = (const PS2RomDirEntry *)image;
    size_t n = size / sizeof(PS2RomDirEntry), i;
    uint64_t offset = 0;

    for (i = 0; i < n; i++) {
        if (!strncmp(dir[i].name, "RESET", sizeof(dir[i].name))) {
            break;
        }
    }
    for (; i < n && dir[i].name[0] &&
           strnlen(dir[i].name, sizeof(dir[i].name)) < sizeof(dir[i].name);
         i++) {
        if (!strncmp(dir[i].name, "ROMVER", sizeof(dir[i].name))) {
            *romver = offset;
            return offset + PS2_ROMVER_LEN <= size;
        }
        offset += ROUND_UP((uint64_t)(uint32_t)ldl_le_p(&dir[i].size),
                           PS2_ROM_ALIGN);
    }
    return false;
}

/* Load the lite BIOS into ROM0 and write its ROM version to romver. */
static void ps2_load_lite_bios(PS2MachineState *pms, uint8_t *rom,
                               char *romver)
{
    const char *name = pms->litebios && pms->litebios[0] ? pms->litebios
                                                         : PS2_LITE_BIOS;
    g_autofree char *filename = qemu_find_file(QEMU_FILE_TYPE_BIOS, name);
    uint64_t offset;
    ssize_t size;

    if (!filename) {
        error_report("could not find the PS2 lite BIOS '%s'", name);
        exit(1);
    }
    size = load_image_size(filename, rom, PS2_ROM_SIZE);
    if (size < 0) {
        error_report("could not read '%s'", filename);
        exit(1);
    }
    if (size < PS2_LITE_BIOS_EE_ENTRY + 4 ||
        ldl_le_p(rom + PS2_LITE_BIOS_HEADER) != PS2_LITE_BIOS_MAGIC ||
        ldl_le_p(rom + PS2_LITE_BIOS_HEADER + 4) != PS2_LITE_BIOS_VERSION ||
        !ps2_find_romver(rom, size, &offset)) {
        error_report("'%s' is not a PS2 lite BIOS", filename);
        exit(1);
    }
    memcpy(romver, rom + offset, PS2_ROMVER_LEN);
}

/*
 * ROM0 holds a PS2 BIOS image given with -kernel, or the lite BIOS, which
 * starts an ELF kernel.  Return whether the lite BIOS was loaded, and write
 * the ROM version to romver.
 */
static bool ps2_load_rom0(PS2MachineState *pms, uint8_t *rom, char *romver)
{
    MachineState *machine = MACHINE(pms);
    const char *filename = machine->kernel_filename;
    bool has_litebios = pms->litebios && pms->litebios[0];
    uint8_t ident[EI_NIDENT] = { 0 };
    uint64_t entry, offset;
    int64_t file_size;
    ssize_t size;

    if (machine->initrd_filename) {
        warn_report("-initrd is ignored: the kernel has no way to find it");
    }
    if (machine->kernel_cmdline && *machine->kernel_cmdline) {
        warn_report("-append is ignored: the kernel has no way to find it");
    }
    if (!filename) {
        if (has_litebios) {
            warn_report("litebios is ignored without an ELF kernel");
        }
        return false;
    }

    size = load_image_size(filename, ident, sizeof(ident));
    if (size < 0) {
        error_report("could not read '%s'", filename);
        exit(1);
    }
    if (size < SELFMAG || memcmp(ident, ELFMAG, SELFMAG)) {
        file_size = get_image_size(filename, NULL);
        if (file_size > PS2_ROM_SIZE) {
            warn_report("'%s' is larger than 4 MiB; only the first 4 MiB are "
                        "mapped", filename);
        }
        /* As on a real ROM, only the first 4 MiB of a BIOS image are seen. */
        size = load_image_size(filename, rom, PS2_ROM_SIZE);
        if (size < 0) {
            error_report("could not read '%s'", filename);
            exit(1);
        }
        if (!ps2_find_romver(rom, size, &offset)) {
            error_report("'%s' is neither a PS2 BIOS image nor an ELF kernel",
                         filename);
            exit(1);
        }
        memcpy(romver, rom + offset, PS2_ROMVER_LEN);
        if (has_litebios) {
            warn_report("litebios is ignored with a BIOS image");
        }
        return false;
    }

    if (size < EI_NIDENT || ident[EI_CLASS] != ELFCLASS32 ||
        ident[EI_DATA] != ELFDATA2LSB) {
        error_report("kernel '%s' must be a 32-bit little-endian ELF",
                     filename);
        exit(1);
    }

    ps2_load_lite_bios(pms, rom, romver);
    size = load_elf(filename, NULL, cpu_mips_kseg0_to_phys, NULL, &entry,
                    NULL, NULL, NULL, ELFDATA2LSB, EM_MIPS, 1, 0);
    if (size < 0) {
        error_report("could not load kernel '%s': %s", filename,
                     load_elf_strerror(size));
        exit(1);
    }
    if (entry < 0x80000000u || entry >= 0xa0000000u ||
        !QEMU_IS_ALIGNED(entry, 4)) {
        error_report("kernel '%s' entry 0x%" PRIx64 " must be word-aligned "
                     "in KSEG0", filename, entry);
        exit(1);
    }
    /* The kernel is a 32-bit ELF linked in KSEG0. */
    stl_le_p(rom + PS2_LITE_BIOS_EE_ENTRY, entry);
    return true;
}

/* The NVM or MechaCon version file next to the BIOS image, as in PCSX2 */
static char *ps2_bios_sibling(const char *bios, const char *ext)
{
    g_autofree char *dir = g_path_get_dirname(bios);
    g_autofree char *base = g_path_get_basename(bios);
    const char *dot = strrchr(base, '.');
    g_autofree char *stem = dot ? g_strndup(base, dot - base) : g_strdup(base);
    g_autofree char *upper_name = g_strconcat(stem, ".", ext, NULL);
    g_autofree char *ext_lc = g_ascii_strdown(ext, -1);
    g_autofree char *lower_name = g_strconcat(stem, ".", ext_lc, NULL);
    g_autofree char *upper = g_build_filename(dir, upper_name, NULL);
    g_autofree char *lower = g_build_filename(dir, lower_name, NULL);

    if (g_file_test(upper, G_FILE_TEST_IS_REGULAR)) {
        return g_steal_pointer(&upper);
    }
    if (g_file_test(lower, G_FILE_TEST_IS_REGULAR)) {
        return g_steal_pointer(&lower);
    }
    return NULL;
}

static void ps2_init_cdvd(PS2MachineState *pms, MemoryRegion *iop_mem,
                          DeviceState *iop, bool lite_bios, const char *romver)
{
    MachineState *machine = MACHINE(pms);
    g_autofree char *nvm = g_strdup(pms->nvm);
    g_autofree char *mec = g_strdup(pms->mec);
    DeviceState *dev = qdev_new(TYPE_PS2_CDVD);

    object_property_add_child(OBJECT(machine), "cdvd", OBJECT(dev));
    if (machine->kernel_filename && !lite_bios) {
        if (!nvm) {
            nvm = ps2_bios_sibling(machine->kernel_filename, "NVM");
        }
        if (!mec) {
            mec = ps2_bios_sibling(machine->kernel_filename, "MEC");
        }
    }
    if (nvm) {
        qdev_prop_set_string(dev, "nvm", nvm);
    }
    if (mec) {
        qdev_prop_set_string(dev, "mec", mec);
    }
    /* Version digits and a region letter, as in 0160A */
    if (qemu_isdigit(romver[0]) && qemu_isdigit(romver[1]) &&
        qemu_isdigit(romver[2]) && qemu_isdigit(romver[3]) &&
        qemu_isupper(romver[4])) {
        qdev_prop_set_string(dev, "romver", romver);
    }
    /* Match the European v2.30 ROMVER (0230EC20040614) in the lite BIOS. */
    if (lite_bios) {
        qdev_prop_set_string(dev, "machine-name", "SCPH-50004");
    }
    sysbus_realize_and_unref(SYS_BUS_DEVICE(dev), &error_fatal);
    memory_region_add_subregion(iop_mem, PS2_IOP_CDVD_BASE,
                                sysbus_mmio_get_region(SYS_BUS_DEVICE(dev),
                                                       0));
    sysbus_connect_irq(SYS_BUS_DEVICE(dev), 0,
                       qdev_get_gpio_in(iop, PS2_IOP_INTC_CDVD));
}

static void ps2_init(MachineState *machine)
{
    PS2MachineState *pms = PS2_MACHINE(machine);
    MemoryRegion *sysmem = get_system_memory();
    MemoryRegion *iop_mem = &pms->iop_mem;
    MemoryRegion *iop_rom = pms->iop_rom;
    MemoryRegion *sbus = pms->sbus;
    MemoryRegion *ata_cmd = &pms->ata_cmd;
    DeviceState *ee, *iop, *gs, *sif, *dev9, *dev;
    DeviceState *vblank[2];
    DriveInfo *hdd;
    PS2EEState *ees;
    char romver[PS2_ROMVER_LEN + 1] = "";
    bool lite_bios;

    if (machine->ram_size != PS2_RAM_SIZE) {
        error_report("the PS2 has 32 MiB of RAM");
        exit(1);
    }

    memory_region_add_subregion(sysmem, 0, machine->ram);
    /* The boot ROM, the DVD player ROM and the Chinese font ROM. */
    for (int i = 0; i < ARRAY_SIZE(ps2_rom_base); i++) {
        g_autofree char *name = g_strdup_printf("ps2.rom%d", i);

        /* memory_region_register_ram() needs a NULL or DeviceState owner. */
        memory_region_init_rom(&pms->rom[i], NULL, name, PS2_ROM_SIZE,
                               &error_fatal);
        memory_region_add_subregion(sysmem, ps2_rom_base[i], &pms->rom[i]);
    }

    gs = qdev_new(TYPE_PS2_GS);
    object_property_add_child(OBJECT(machine), "gs", OBJECT(gs));
    sysbus_realize_and_unref(SYS_BUS_DEVICE(gs), &error_fatal);
    sysbus_mmio_map(SYS_BUS_DEVICE(gs), 0, PS2_GS_BASE);

    dev = qdev_new(TYPE_PS2_DVE);
    object_property_add_child(OBJECT(machine), "dve", OBJECT(dev));
    sysbus_realize_and_unref(SYS_BUS_DEVICE(dev), &error_fatal);
    sysbus_mmio_map(SYS_BUS_DEVICE(dev), 0, PS2_DVE_BASE);

    ee = qdev_new(TYPE_PS2_EE);
    ees = PS2_EE(ee);
    object_property_add_child(OBJECT(machine), "ee", OBJECT(ee));
    qdev_prop_set_string(ee, "cpu-type", machine->cpu_type);
    qdev_prop_set_chr(ee, "chardev", serial_hd(0));
    object_property_set_link(OBJECT(ee), "memory", OBJECT(sysmem),
                             &error_abort);
    object_property_set_link(OBJECT(ee), "gs", OBJECT(gs), &error_abort);
    qdev_realize_and_unref(ee, NULL, &error_fatal);

    create_unimplemented_devices(OBJECT(machine), sysmem, ps2_unimpl_devices);

    lite_bios = ps2_load_rom0(pms, memory_region_get_ram_ptr(&pms->rom[0]),
                              romver);

    /* The IOP bus with the ROMs, which the IOP boots from as well. */
    memory_region_init(iop_mem, OBJECT(machine), "ps2.iop", 4 * GiB);
    for (int i = 0; i < ARRAY_SIZE(ps2_rom_base); i++) {
        g_autofree char *name = g_strdup_printf("ps2.iop-rom%d", i);

        memory_region_init_alias(&iop_rom[i], OBJECT(machine), name,
                                 &pms->rom[i], 0, PS2_ROM_SIZE);
        memory_region_add_subregion(iop_mem, ps2_rom_base[i], &iop_rom[i]);
    }
    create_unimplemented_devices(OBJECT(machine), iop_mem,
                                 ps2_iop_unimpl_devices);

    iop = qdev_new(TYPE_PS2_IOP);
    object_property_add_child(OBJECT(machine), "iop", OBJECT(iop));
    object_property_set_link(OBJECT(iop), "memory", OBJECT(iop_mem),
                             &error_abort);
    qdev_realize_and_unref(iop, NULL, &error_fatal);
    qdev_connect_gpio_out_named(iop, "sbus", 0,
                                qdev_get_gpio_in(ee, PS2_INTC_SBUS));

    /* Both interrupt controllers see the start and the end of vblank. */
    sysbus_connect_irq(SYS_BUS_DEVICE(gs), 0,
                       qdev_get_gpio_in(ee, PS2_INTC_GS));
    for (int i = 0; i < ARRAY_SIZE(vblank); i++) {
        vblank[i] = qdev_new(TYPE_SPLIT_IRQ);
        object_property_add_child(OBJECT(machine), "vblank[*]",
                                  OBJECT(vblank[i]));
        qdev_prop_set_uint16(vblank[i], "num-lines", 2);
        qdev_realize_and_unref(vblank[i], NULL, &error_fatal);
        sysbus_connect_irq(SYS_BUS_DEVICE(gs), 1 + i,
                           qdev_get_gpio_in(vblank[i], 0));
    }
    qdev_connect_gpio_out(vblank[0], 0,
                          qdev_get_gpio_in(ee, PS2_INTC_VBLANK_START));
    qdev_connect_gpio_out(vblank[0], 1,
                          qdev_get_gpio_in(iop, PS2_IOP_INTC_VBLANK_START));
    qdev_connect_gpio_out(vblank[1], 0,
                          qdev_get_gpio_in(ee, PS2_INTC_VBLANK_END));
    qdev_connect_gpio_out(vblank[1], 1,
                          qdev_get_gpio_in(iop, PS2_IOP_INTC_VBLANK_END));

    ps2_init_cdvd(pms, iop_mem, iop, lite_bios, romver);

    dev = qdev_new(TYPE_PS2_SPU2);
    object_property_add_child(OBJECT(machine), "spu2", OBJECT(dev));
    object_property_set_link(OBJECT(dev), "iop-memory", OBJECT(iop_mem),
                             &error_fatal);
    object_property_set_link(OBJECT(dev), "iop-dma",
                             OBJECT(&PS2_IOP(iop)->dma), &error_fatal);
    sysbus_realize_and_unref(SYS_BUS_DEVICE(dev), &error_fatal);
    memory_region_add_subregion(iop_mem, PS2_IOP_SPU2_BASE,
                                sysbus_mmio_get_region(SYS_BUS_DEVICE(dev),
                                                       0));
    sysbus_connect_irq(SYS_BUS_DEVICE(dev), 0,
                       qdev_get_gpio_in(iop, PS2_IOP_INTC_SPU2));

    sif = qdev_new(TYPE_PS2_SIF);
    object_property_add_child(OBJECT(machine), "sif", OBJECT(sif));
    object_property_set_link(OBJECT(sif), "dmac", OBJECT(&ees->dmac),
                             &error_fatal);
    object_property_set_link(OBJECT(sif), "iop-memory", OBJECT(iop_mem),
                             &error_fatal);
    object_property_set_link(OBJECT(sif), "iop-dma",
                             OBJECT(&PS2_IOP(iop)->dma), &error_fatal);
    sysbus_realize_and_unref(SYS_BUS_DEVICE(sif), &error_fatal);
    sysbus_mmio_map(SYS_BUS_DEVICE(sif), 0, PS2_SIF_BASE);
    memory_region_add_subregion(iop_mem, PS2_IOP_SIF_BASE,
                                sysbus_mmio_get_region(SYS_BUS_DEVICE(sif),
                                                       1));

    /* The USB host controller of the IOP accesses the IOP bus directly. */
    dev = qdev_new(TYPE_SYSBUS_OHCI);
    object_property_add_child(OBJECT(machine), "ohci", OBJECT(dev));
    qdev_prop_set_uint32(dev, "num-ports", 2);
    object_property_set_link(OBJECT(dev), "dma-memory", OBJECT(iop_mem),
                             &error_abort);
    sysbus_realize_and_unref(SYS_BUS_DEVICE(dev), &error_fatal);
    memory_region_add_subregion(iop_mem, PS2_IOP_OHCI_BASE,
                                sysbus_mmio_get_region(SYS_BUS_DEVICE(dev),
                                                       0));
    sysbus_connect_irq(SYS_BUS_DEVICE(dev), 0,
                       qdev_get_gpio_in(iop, PS2_IOP_INTC_USB));

    /*
     * The expansion bay with SPEED and its ATA PIO interface, whose 16-bit
     * task file registers are 2 bytes apart, with device control at 0x5c.
     */
    hdd = drive_get(IF_IDE, 0, 0);
    dev9 = qdev_new(TYPE_PS2_DEV9);
    object_property_add_child(OBJECT(machine), "dev9", OBJECT(dev9));
    qdev_prop_set_bit(dev9, "has-hdd", hdd != NULL);
    sysbus_realize_and_unref(SYS_BUS_DEVICE(dev9), &error_fatal);
    sysbus_connect_irq(SYS_BUS_DEVICE(dev9), 0,
                       qdev_get_gpio_in(iop, PS2_IOP_INTC_DEV9));
    memory_region_add_subregion(iop_mem, PS2_IOP_DEV9_BASE,
                                sysbus_mmio_get_region(SYS_BUS_DEVICE(dev9),
                                                       0));
    memory_region_add_subregion(iop_mem, PS2_IOP_SPEED_BASE,
                                sysbus_mmio_get_region(SYS_BUS_DEVICE(dev9),
                                                       1));

    dev = qdev_new(TYPE_MMIO_IDE);
    object_property_add_child(OBJECT(machine), "ide", OBJECT(dev));
    qdev_prop_set_uint32(dev, "shift", 1);
    /* The IDE bus takes its interrupt line when it is realized. */
    sysbus_connect_irq(SYS_BUS_DEVICE(dev), 0,
                       qdev_get_gpio_in_named(dev9, "ata", 0));
    sysbus_realize_and_unref(SYS_BUS_DEVICE(dev), &error_fatal);
    /*
     * mmio-ide exposes 16 << shift (0x20) bytes on MMIO 0, which would
     * mirror the 8 ATA task file registers over SPEED 0x50..0x5b.  Map
     * only the first 0x10 bytes (0x40..0x4f).
     */
    memory_region_init_alias(ata_cmd, OBJECT(machine), "ps2.ata-cmd",
                             sysbus_mmio_get_region(SYS_BUS_DEVICE(dev), 0),
                             0, PS2_SPEED_ATA_SIZE);
    memory_region_add_subregion_overlap(iop_mem,
        PS2_IOP_SPEED_BASE + PS2_SPEED_ATA_BASE, ata_cmd, 1);
    memory_region_add_subregion_overlap(iop_mem,
        PS2_IOP_SPEED_BASE + PS2_SPEED_ATA_CTL,
        sysbus_mmio_get_region(SYS_BUS_DEVICE(dev), 1), 2);
    mmio_ide_init_drives(dev, hdd, NULL);

    /* SBUS windows of the EE into the IOP bus. */
    memory_region_init_alias(&sbus[0], OBJECT(machine), "ps2.sbus-speed",
                             iop_mem, PS2_IOP_SPEED_BASE, PS2_SPEED_SIZE);
    memory_region_add_subregion(sysmem, PS2_EE_SPEED_BASE, &sbus[0]);
    memory_region_init_alias(&sbus[1], OBJECT(machine), "ps2.sbus-iop-ram",
                             iop_mem, 0, PS2_EE_IOP_RAM_SIZE);
    memory_region_add_subregion(sysmem, PS2_EE_IOP_RAM_BASE, &sbus[1]);
    memory_region_init_alias(&sbus[2], OBJECT(machine), "ps2.sbus-iop-io",
                             iop_mem, PS2_EE_IOP_IO_BASE, PS2_EE_IOP_IO_SIZE);
    memory_region_add_subregion(sysmem, PS2_EE_IOP_IO_BASE, &sbus[2]);
}

static char *ps2_get_nvm(Object *obj, Error **errp)
{
    return g_strdup(PS2_MACHINE(obj)->nvm);
}

static void ps2_set_nvm(Object *obj, const char *value, Error **errp)
{
    PS2MachineState *pms = PS2_MACHINE(obj);

    g_free(pms->nvm);
    pms->nvm = g_strdup(value);
}

static char *ps2_get_mec(Object *obj, Error **errp)
{
    return g_strdup(PS2_MACHINE(obj)->mec);
}

static void ps2_set_mec(Object *obj, const char *value, Error **errp)
{
    PS2MachineState *pms = PS2_MACHINE(obj);

    g_free(pms->mec);
    pms->mec = g_strdup(value);
}

static char *ps2_get_litebios(Object *obj, Error **errp)
{
    return g_strdup(PS2_MACHINE(obj)->litebios);
}

static void ps2_set_litebios(Object *obj, const char *value, Error **errp)
{
    PS2MachineState *pms = PS2_MACHINE(obj);

    g_free(pms->litebios);
    pms->litebios = g_strdup(value);
}

static void ps2_machine_finalize(Object *obj)
{
    PS2MachineState *pms = PS2_MACHINE(obj);

    g_free(pms->nvm);
    g_free(pms->mec);
    g_free(pms->litebios);
}

static void ps2_machine_class_init(ObjectClass *oc, const void *data)
{
    static const char *const valid_cpu_types[] = {
        MIPS_CPU_TYPE_NAME("R5900"),
        NULL
    };
    MachineClass *mc = MACHINE_CLASS(oc);

    mc->desc = "Sony PlayStation 2";
    mc->init = ps2_init;
    mc->default_cpu_type = MIPS_CPU_TYPE_NAME("R5900");
    mc->valid_cpu_types = valid_cpu_types;
    mc->min_cpus = mc->max_cpus = mc->default_cpus = 2;
    mc->default_ram_size = PS2_RAM_SIZE;
    mc->default_ram_id = "ps2.ram";
    mc->block_default_type = IF_IDE;

    object_class_property_add_str(oc, "nvm", ps2_get_nvm, ps2_set_nvm);
    object_class_property_set_description(oc, "nvm",
        "NVM image of the CD/DVD controller, 1024 bytes; by default the "
        ".NVM file next to the BIOS image");
    object_class_property_add_str(oc, "mec", ps2_get_mec, ps2_set_mec);
    object_class_property_set_description(oc, "mec",
        "MechaCon version file, 4 bytes; by default the .MEC file next to "
        "the BIOS image");
    object_class_property_add_str(oc, "litebios", ps2_get_litebios,
                                  ps2_set_litebios);
    object_class_property_set_description(oc, "litebios",
        "ROM image that starts an ELF kernel given with -kernel; by default "
        PS2_LITE_BIOS);
}

static const TypeInfo ps2_machine_types[] = {
    {
        .name = TYPE_PS2_MACHINE,
        .parent = TYPE_MACHINE,
        .instance_size = sizeof(PS2MachineState),
        .instance_finalize = ps2_machine_finalize,
        .class_init = ps2_machine_class_init,
    },
};

DEFINE_TYPES(ps2_machine_types)
