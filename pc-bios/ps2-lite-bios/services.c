/*
 * Sony PlayStation 2 lite BIOS IOP services for the EE: memory and modules
 *
 * Copyright (c) 2026 Process Mission
 * Copyright (c) 2026 Mig Yang <temashking@foxmail.com>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "iop.h"

#define SID_HEAP            0x80000003
#define SID_LOADFILE        0x80000006

#define HEAP_ALLOC          1
#define HEAP_FREE           2

#define LF_MOD_LOAD         0
#define LF_SET_ADDR         2
#define LF_GET_ADDR         3
#define LF_MOD_BUF_LOAD     6
#define LF_PATH_MAX         252

#define SERVICES_PRIORITY   0x20
#define SERVICES_STACK      0x1000

/* mod_load and mod_buf_load: address, size of the arguments, path */
struct lf_load {
    u32 addr;
    u32 arg_size;
    char path[LF_PATH_MAX];
    char arg[LF_PATH_MAX];
};

static SifRpcDataQueue_t queue;
static SifRpcServerData_t heap_server, loadfile_server;
static u32 heap_buf[4] __attribute__((aligned(16)));
static u32 loadfile_buf[128] __attribute__((aligned(16)));
/*
 * Each server has its own 16-byte (1 SIF0 quadword) result buffer, which
 * may wait for SIF0 after a reply without exposing adjacent .bss data.
 */
static s32 heap_result[4] __attribute__((aligned(16)));
static s32 loadfile_result[4] __attribute__((aligned(16)));

static void *heap_rpc(int fno, void *buf, int size)
{
    u32 *p = buf;

    if (size < 4) {
        heap_result[0] = KE_ERROR;
        return heap_result;
    }
    switch (fno) {
    case HEAP_ALLOC:
        heap_result[0] = (u32)heap_alloc(p[0]);
        break;
    case HEAP_FREE:
        heap_result[0] = heap_free((void *)p[0]);
        break;
    default:
        heap_result[0] = KE_ERROR;
        break;
    }
    return heap_result;
}

static int name_eq(const char *a, const char *b, int n)
{
    for (int i = 0; i < n; i++) {
        if (a[i] != b[i]) {
            return 0;
        }
        if (!a[i]) {
            return 1;
        }
    }
    return 1;
}

static int romdir_name_eq(const char *path_name, const char *entry_name, int n)
{
    for (int i = 0; i < n; i++) {
        if (path_name[i] != entry_name[i]) {
            return 0;
        }
        if (!path_name[i]) {
            return 1;
        }
    }
    return path_name[n] == '\0';
}

/* Only the files of the ROM, which have nothing to run */
static s32 load_module(const char *path)
{
    const struct romdir_entry *e;

    if (!name_eq(path, "rom0:", 5)) {
        return KE_NOFILE;
    }
    for (e = romdir; e->name[0]; e++) {
        if (romdir_name_eq(path + 5, e->name, sizeof(e->name))) {
            return irx_new_id();
        }
    }
    return KE_NOFILE;
}

static s32 iop_access(int write, u32 addr, u32 type, u32 *value)
{
    u32 p = addr & 0x1fffffff;

    if (type < 3 && (p & ((1u << type) - 1))) {
        return KE_ERROR;
    }
    switch (type) {
    case 0:
        if (write) {
            writeb(*value, p);
        } else {
            *value = readb(p);
        }
        break;
    case 1:
        if (write) {
            writew(*value, p);
        } else {
            *value = readw(p);
        }
        break;
    case 2:
        if (write) {
            writel(*value, p);
        } else {
            *value = readl(p);
        }
        break;
    default:
        return KE_ERROR;
    }
    return KE_OK;
}

static void *loadfile_rpc(int fno, void *buf, int size)
{
    struct lf_load *ld = buf;
    u32 *p = buf;
    const u8 *file;
    u32 value, max_len, arg_size;
    s32 ret;

    loadfile_result[1] = 0;
    switch (fno) {
    case LF_MOD_LOAD:
        if (size < (int)offsetof(struct lf_load, path) + 1) {
            loadfile_result[0] = KE_ERROR;
            break;
        }
        max_len = (u32)size - offsetof(struct lf_load, path);
        if (max_len > LF_PATH_MAX) {
            max_len = LF_PATH_MAX;
        }
        ld->path[max_len - 1] = '\0';
        loadfile_result[0] = load_module(ld->path);
        break;
    case LF_SET_ADDR:
        if (size < 12) {
            loadfile_result[0] = KE_ERROR;
            break;
        }
        value = p[2];
        loadfile_result[0] = iop_access(1, p[0], p[1], &value);
        break;
    case LF_GET_ADDR:
        if (size < 8) {
            loadfile_result[0] = KE_ERROR;
            break;
        }
        value = 0;
        ret = iop_access(0, p[0], p[1], &value);
        loadfile_result[0] = ret < 0 ? ret : (s32)value;
        break;
    case LF_MOD_BUF_LOAD:
        if (size < (int)offsetof(struct lf_load, arg)) {
            loadfile_result[0] = KE_ERROR;
            break;
        }
        ld->path[LF_PATH_MAX - 1] = '\0';
        max_len = (u32)size - offsetof(struct lf_load, arg);
        arg_size = ld->arg_size < max_len ? ld->arg_size : max_len;
        file = (const u8 *)(ld->addr & 0x1fffff);
        loadfile_result[0] = irx_load(file, ld->path, ld->arg, arg_size,
                                      &loadfile_result[1]);
        break;
    default:
        loadfile_result[0] = KE_ERROR;
        break;
    }
    return loadfile_result;
}

static void services_thread(void *arg)
{
    sceSifRpcLoop(&queue);
}

void iop_main(void)
{
    iop_thread_t th = {
        .thread = services_thread,
        .stacksize = SERVICES_STACK,
        .priority = SERVICES_PRIORITY,
    };
    int thid;

    kernel_init();
    irx_init();
    sif_init();

    /* The servers are there before the EE can bind them. */
    thid = CreateThread(&th);
    sceSifSetRpcQueue(&queue, thid);
    sceSifRegisterRpc(&heap_server, SID_HEAP, heap_rpc, heap_buf, NULL, NULL,
                      &queue);
    sif_set_reply_limit(&heap_server, sizeof(heap_result));
    sceSifRegisterRpc(&loadfile_server, SID_LOADFILE, loadfile_rpc,
                      loadfile_buf, NULL, NULL, &queue);
    sif_set_reply_limit(&loadfile_server, sizeof(loadfile_result));
    StartThread(thid, NULL);

    sif_boot();
    schedule();
    kernel_start();
}
