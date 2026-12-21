/*
 * Sony PlayStation 2 lite BIOS IRX linker, module list and libraries
 *
 * Copyright (c) 2026 Process Mission
 * Copyright (c) 2026 Mig Yang <temashking@foxmail.com>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "iop.h"

#define ET_SCE_IOPRELEXEC   0xff80
#define EM_MIPS             8
#define PT_LOAD             1
#define PT_SCE_IOPMOD       0x70000080
#define SHT_REL             9

#define R_MIPS_NONE         0
#define R_MIPS_32           2
#define R_MIPS_26           4
#define R_MIPS_HI16         5
#define R_MIPS_LO16         6

#define IRX_IMPORT_MAGIC    0x41e00000
#define IRX_EXPORT_MAGIC    0x41c00000
#define INSN_JR_RA          0x03e00008
#define INSN_J              0x08000000
#define INSN_ADDIU_OP       9

/* What a module start returns in its low bits */
#define NO_RESIDENT_END     1

#define NUM_LIBS            16
#define MAX_ARGS            16
#define MOD_NAME_MAX        32
#define MOD_PATH_MAX        252

/* The list that the EE walks, from IOP address 0x800 */
#define MODULE_LIST         ((struct iop_module *)_module_list)

struct elf_hdr {
    u8 ident[16];
    u16 type;
    u16 machine;
    u32 version;
    u32 entry;
    u32 phoff;
    u32 shoff;
    u32 flags;
    u16 ehsize;
    u16 phentsize;
    u16 phnum;
    u16 shentsize;
    u16 shnum;
    u16 shstrndx;
};

struct elf_phdr {
    u32 type;
    u32 offset;
    u32 vaddr;
    u32 paddr;
    u32 filesz;
    u32 memsz;
    u32 flags;
    u32 align;
};

struct elf_shdr {
    u32 name;
    u32 type;
    u32 flags;
    u32 addr;
    u32 offset;
    u32 size;
    u32 link;
    u32 info;
    u32 addralign;
    u32 entsize;
};

struct elf_rel {
    u32 offset;
    u32 info;
};

struct iopmod {
    u32 id;
    u32 entry;
    u32 gp;
    u32 text_size;
    u32 data_size;
    u32 bss_size;
    u16 version;
    char name[];
};

struct iop_module {
    u32 next;
    u32 name;
    u16 version;
    u16 newflags;
    u16 id;
    u16 flags;
    u32 entry;
    u32 gp;
    u32 text_start;
    u32 text_size;
    u32 data_size;
    u32 bss_size;
    u32 unused[2];
};

/* Follows the image in its memory block. */
struct module_block {
    struct iop_module info;
    char name[MOD_NAME_MAX];
    char path[MOD_PATH_MAX];
    char args[MOD_PATH_MAX];
    char *argv[MAX_ARGS + 2];
};

struct builtin_library {
    char name[8];
    u16 version;
    u16 count;
    void *const *funcs;
};

static void *const loadcore_funcs[] = {
    [6] = RegisterLibraryEntries,
    [7] = ReleaseLibraryEntries,
};

static void *const intrman_funcs[] = {
    [4] = RegisterIntrHandler,
    [5] = ReleaseIntrHandler,
    [6] = EnableIntr,
    [7] = DisableIntr,
    [17] = CpuSuspendIntr,
    [18] = CpuResumeIntr,
    [23] = QueryIntrContext,
};

static void *const sifman_funcs[] = {
    [8] = sceSifDmaStat,
    [24] = sceSifSetSMFlag,
    [28] = sceSifIntrMain,
};

static void *const sifcmd_funcs[] = {
    [10] = sceSifAddCmdHandler,
    [12] = sceSifSendCmd,
    [13] = isceSifSendCmd,
    [17] = sceSifRegisterRpc,
    [19] = sceSifSetRpcQueue,
    [22] = sceSifRpcLoop,
    [24] = sceSifRemoveRpc,
    [25] = sceSifRemoveRpcQueue,
};

static void *const thbase_funcs[] = {
    [4] = CreateThread,
    [5] = DeleteThread,
    [6] = StartThread,
    [35] = SetAlarm,
    [39] = USec2SysClock,
};

static void *const thsemap_funcs[] = {
    [4] = CreateSema,
    [5] = DeleteSema,
    [7] = iSignalSema,
    [8] = WaitSema,
};

/* As listed by IOPKERN in the ROM */
static const struct builtin_library builtins[] = {
    { "loadcore", 0x0101, ARRAY_SIZE(loadcore_funcs), loadcore_funcs },
    { "intrman", 0x0102, ARRAY_SIZE(intrman_funcs), intrman_funcs },
    { "sifman", 0x0101, ARRAY_SIZE(sifman_funcs), sifman_funcs },
    { "sifcmd", 0x0101, ARRAY_SIZE(sifcmd_funcs), sifcmd_funcs },
    { "thbase", 0x0101, ARRAY_SIZE(thbase_funcs), thbase_funcs },
    { "thsemap", 0x0101, ARRAY_SIZE(thsemap_funcs), thsemap_funcs },
};

static struct irx_library *libs[NUM_LIBS];
static int next_id;

static int lib_name_eq(const char *a, const char *b)
{
    for (int i = 0; i < 8; i++) {
        if (a[i] != b[i]) {
            return 0;
        }
        if (!a[i]) {
            break;
        }
    }
    return 1;
}

static u32 str_len(const char *s, u32 max)
{
    u32 n = 0;

    while (n < max && s[n]) {
        n++;
    }
    return n;
}

/* As in loadcore, only the major versions have to be the same. */
static int version_ok(u16 version, u16 wanted)
{
    return (version >> 8) == (wanted >> 8);
}

static void *find_func(const char *name, u16 version, u32 index)
{
    const struct builtin_library *b;
    struct irx_library *l;
    u32 n;

    for (b = builtins; b < builtins + ARRAY_SIZE(builtins); b++) {
        if (lib_name_eq(b->name, name)) {
            return version_ok(b->version, version) && index < b->count ?
                   b->funcs[index] : NULL;
        }
    }
    for (int i = 0; i < NUM_LIBS; i++) {
        l = libs[i];
        if (!l || !lib_name_eq(l->name, name) ||
            !version_ok(l->version, version)) {
            continue;
        }
        for (n = 0; l->funcs[n]; n++) {
        }
        return index < n ? l->funcs[index] : NULL;
    }
    return NULL;
}

/* loadcore */

int RegisterLibraryEntries(struct irx_library *lib)
{
    int state, slot = -1;

    if (!lib || lib->magic != IRX_EXPORT_MAGIC) {
        return KE_ILLEGAL_LIBRARY;
    }
    for (u32 i = 0; i < ARRAY_SIZE(builtins); i++) {
        if (lib_name_eq(builtins[i].name, lib->name)) {
            return KE_LIBRARY_FOUND;
        }
    }
    CpuSuspendIntr(&state);
    for (int i = 0; i < NUM_LIBS; i++) {
        if (!libs[i]) {
            if (slot < 0) {
                slot = i;
            }
        } else if (lib_name_eq(libs[i]->name, lib->name) &&
                   (libs[i]->version >> 8) == (lib->version >> 8)) {
            CpuResumeIntr(state);
            return KE_LIBRARY_FOUND;
        }
    }
    if (slot < 0) {
        CpuResumeIntr(state);
        return KE_NO_MEMORY;
    }
    libs[slot] = lib;
    CpuResumeIntr(state);
    return KE_OK;
}

int ReleaseLibraryEntries(struct irx_library *lib)
{
    int state, ret = KE_LIBRARY_NOTFOUND;

    CpuSuspendIntr(&state);
    for (int i = 0; i < NUM_LIBS; i++) {
        if (lib && libs[i] == lib) {
            libs[i] = NULL;
            ret = KE_OK;
            break;
        }
    }
    CpuResumeIntr(state);
    return ret;
}

/* The linker */

static int relocate(u8 *base, u32 size, const struct elf_rel *rel, u32 n)
{
    u32 *p, *lo, v;
    u32 i, j;

    for (i = 0; i < n; i++) {
        if (rel[i].offset > size || size - rel[i].offset < 4 ||
            (rel[i].offset & 3)) {
            return KE_ILLEGAL_OBJECT;
        }
        p = (u32 *)(base + rel[i].offset);
        switch (rel[i].info & 0xff) {
        case R_MIPS_NONE:
            break;
        case R_MIPS_32:
            *p += (u32)base;
            break;
        case R_MIPS_26:
            v = (u32)base + ((*p & 0x3ffffff) << 2);
            *p = (*p & 0xfc000000) | ((v >> 2) & 0x3ffffff);
            break;
        case R_MIPS_HI16:
            /* The low half of the addend is in the LO16 that follows. */
            for (j = i + 1; j < n && ((rel[j].info & 0xff) == R_MIPS_HI16 ||
                                      (rel[j].info & 0xff) == R_MIPS_NONE);
                 j++) {
            }
            if (j == n || (rel[j].info & 0xff) != R_MIPS_LO16 ||
                rel[j].offset > size || size - rel[j].offset < 4 ||
                (rel[j].offset & 3)) {
                return KE_ILLEGAL_OBJECT;
            }
            lo = (u32 *)(base + rel[j].offset);
            v = (u32)base + (*p << 16) + (short)*lo;
            *p = (*p & 0xffff0000) | (((v + 0x8000) >> 16) & 0xffff);
            break;
        case R_MIPS_LO16:
            *p = (*p & 0xffff0000) | ((*p + (u32)base) & 0xffff);
            break;
        default:
            return KE_ILLEGAL_OBJECT;
        }
    }
    return KE_OK;
}

/*
 * Each stub of an import table, jr ra and addiu $0, $0, index, becomes a
 * jump to the function; two zero words end the table.
 */
static int link_imports(u8 *base, u32 text_size)
{
    u32 *w = (u32 *)base, n = text_size / 4, *s;
    struct irx_library *imp;
    void *f;

    for (u32 i = 0; i + 5 < n; i++) {
        if (w[i] != IRX_IMPORT_MAGIC || w[i + 1]) {
            continue;
        }
        imp = (struct irx_library *)&w[i];
        for (s = &w[i + 5]; ; s += 2) {
            if (s + 1 >= w + n) {
                return KE_LINKERR;
            }
            if (!s[0] && !s[1]) {
                break;
            }
            f = find_func(imp->name, imp->version, s[1] & 0xffff);
            if (s[0] != INSN_JR_RA || s[1] >> 26 != INSN_ADDIU_OP || !f) {
                return KE_LINKERR;
            }
            s[0] = INSN_J | (((u32)f >> 2) & 0x3ffffff);
        }
        i = s - w;
    }
    return KE_OK;
}

static void list_add(struct iop_module *m)
{
    struct iop_module *p = MODULE_LIST;
    int state;

    CpuSuspendIntr(&state);
    while (p->next) {
        p = (struct iop_module *)p->next;
    }
    m->next = 0;
    p->next = (u32)m;
    CpuResumeIntr(state);
}

static void list_remove(struct iop_module *m)
{
    struct iop_module *p = MODULE_LIST;
    int state;

    CpuSuspendIntr(&state);
    while (p->next && p->next != (u32)m) {
        p = (struct iop_module *)p->next;
    }
    if (p->next == (u32)m) {
        p->next = m->next;
    }
    CpuResumeIntr(state);
}

static int call_entry(u32 entry, u32 gp, int argc, char **argv)
{
    u32 saved = get_gp();
    int ret;

    set_gp(gp);
    ret = ((int (*)(int, char **))entry)(argc, argv);
    set_gp(saved);
    return ret;
}

int irx_new_id(void)
{
    int state, id;

    CpuSuspendIntr(&state);
    id = next_id++;
    CpuResumeIntr(state);
    return id;
}

/* Whether a part of the file is aligned and in IOP RAM */
static int in_file(const u8 *file, u32 off, u32 len, u32 align)
{
    u32 limit = IOP_RAM_SIZE - (u32)file;

    return !(off & (align - 1)) && off <= limit && len <= limit - off;
}

/* A module that does not stay leaves no library behind. */
static void release_libraries(const u8 *start, const u8 *end)
{
    int state;

    CpuSuspendIntr(&state);
    for (int i = 0; i < NUM_LIBS; i++) {
        if ((const u8 *)libs[i] >= start && (const u8 *)libs[i] < end) {
            libs[i] = NULL;
        }
    }
    CpuResumeIntr(state);
}

/*
 * Copy, relocate, link and start the module of an IRX file in IOP RAM;
 * the module id, or an error.
 */
s32 irx_load(const u8 *file, const char *path, const char *args,
             u32 arg_size, s32 *modres)
{
    const struct elf_hdr *eh = (const struct elf_hdr *)file;
    const struct elf_phdr *ph, *iopmod_ph = NULL, *load_ph = NULL;
    const struct elf_shdr *sh;
    const struct iopmod *mod;
    struct module_block *mb;
    u32 size, n, p, name_max;
    u8 *base;
    int argc = 0, ret;

    *modres = 0;
    if ((u32)file >= IOP_RAM_SIZE || ((u32)file & 3) ||
        !in_file(file, 0, sizeof(*eh), 4) ||
        eh->ident[0] != 0x7f || eh->ident[1] != 'E' || eh->ident[2] != 'L' ||
        eh->ident[3] != 'F' || eh->ident[4] != 1 || eh->ident[5] != 1 ||
        eh->type != ET_SCE_IOPRELEXEC || eh->machine != EM_MIPS ||
        eh->phnum < 2 || eh->phentsize != sizeof(*ph) ||
        !in_file(file, eh->phoff, eh->phnum * sizeof(*ph), 4) ||
        (eh->shnum && (eh->shentsize != sizeof(*sh) ||
                       !in_file(file, eh->shoff, eh->shnum * sizeof(*sh),
                                4)))) {
        return KE_ILLEGAL_OBJECT;
    }
    ph = (const struct elf_phdr *)(file + eh->phoff);
    for (n = 0; n < eh->phnum; n++) {
        if (ph[n].type == PT_SCE_IOPMOD) {
            if (iopmod_ph) {
                return KE_ILLEGAL_OBJECT;
            }
            iopmod_ph = &ph[n];
        } else if (ph[n].type == PT_LOAD) {
            if (load_ph) {
                return KE_ILLEGAL_OBJECT;
            }
            load_ph = &ph[n];
        }
    }
    if (!iopmod_ph || !load_ph || iopmod_ph->filesz < sizeof(*mod) ||
        !in_file(file, iopmod_ph->offset, iopmod_ph->filesz, 4) ||
        !in_file(file, load_ph->offset, load_ph->filesz, 1) ||
        load_ph->filesz > load_ph->memsz || load_ph->memsz > IOP_RAM_SIZE) {
        return KE_ILLEGAL_OBJECT;
    }
    mod = (const struct iopmod *)(file + iopmod_ph->offset);
    if (mod->text_size > load_ph->memsz || mod->entry >= mod->text_size ||
        (mod->entry & 3)) {
        return KE_ILLEGAL_OBJECT;
    }

    size = (load_ph->memsz + 15) & ~15;
    base = heap_alloc(size + sizeof(*mb));
    if (!base) {
        return KE_NO_MEMORY;
    }
    memcpy(base, file + load_ph->offset, load_ph->filesz);
    memset(base + load_ph->filesz, 0, size - load_ph->filesz);

    sh = (const struct elf_shdr *)(file + eh->shoff);
    for (n = 0; n < eh->shnum; n++) {
        if (sh[n].type != SHT_REL) {
            continue;
        }
        ret = sh[n].entsize != sizeof(struct elf_rel) ||
              (sh[n].size % sizeof(struct elf_rel)) ||
              !in_file(file, sh[n].offset, sh[n].size, 4) ?
              KE_ILLEGAL_OBJECT :
              relocate(base, load_ph->memsz,
                       (const struct elf_rel *)(file + sh[n].offset),
                       sh[n].size / sizeof(struct elf_rel));
        if (ret < 0) {
            heap_free(base);
            return ret;
        }
    }
    ret = link_imports(base, mod->text_size);
    if (ret < 0) {
        heap_free(base);
        return ret;
    }

    mb = (struct module_block *)(base + size);
    memset(mb, 0, sizeof(*mb));
    name_max = iopmod_ph->filesz - sizeof(*mod);
    if (name_max > MOD_NAME_MAX - 1) {
        name_max = MOD_NAME_MAX - 1;
    }
    memcpy(mb->name, mod->name, str_len(mod->name, name_max));
    memcpy(mb->path, path, str_len(path, MOD_PATH_MAX - 1));
    if (arg_size > MOD_PATH_MAX) {
        arg_size = MOD_PATH_MAX;
    }
    memcpy(mb->args, args, arg_size);
    if (arg_size) {
        mb->args[arg_size - 1] = '\0';
    }
    /* The path, then each string of the arguments */
    mb->argv[argc++] = mb->path;
    for (p = 0; p < arg_size && argc <= MAX_ARGS; argc++) {
        mb->argv[argc] = &mb->args[p];
        p += str_len(&mb->args[p], arg_size - p) + 1;
    }

    mb->info.name = (u32)mb->name;
    mb->info.version = mod->version;
    mb->info.id = irx_new_id();
    mb->info.entry = (u32)base + mod->entry;
    mb->info.gp = (u32)base + mod->gp;
    mb->info.text_start = (u32)base;
    mb->info.text_size = mod->text_size;
    mb->info.data_size = mod->data_size;
    mb->info.bss_size = mod->bss_size;
    list_add(&mb->info);

    *modres = call_entry(mb->info.entry, mb->info.gp, argc, mb->argv);
    ret = mb->info.id;
    if ((*modres & 3) == NO_RESIDENT_END) {
        /*
         * Like Sony loadcore, release registered libraries and free the
         * module block; modules returning NO_RESIDENT_END are expected not
         * to leave threads, interrupt handlers, or alarms behind.
         */
        list_remove(&mb->info);
        release_libraries(base, (u8 *)(mb + 1));
        heap_free(base);
    }
    return ret;
}

void irx_init(void)
{
    struct iop_module *k = MODULE_LIST;

    memset(k, 0, sizeof(*k));
    k->name = (u32)"IOP_lite_kernel";
    k->version = 0x0101;
    k->id = 1;
    k->text_start = (u32)_kernel_start;
    k->text_size = _kernel_end - _kernel_start;
    k->bss_size = _bss_end - _bss_start;
    next_id = 2;
}
