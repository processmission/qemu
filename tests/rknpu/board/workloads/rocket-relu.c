/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Self-contained FP16 ReLU through the native Rocket UAPI. */
#define _POSIX_C_SOURCE 200809L
#include <fcntl.h>
#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#include "rocket_accel.h"

enum {
    WIDTH = 2, HEIGHT = 2, CHANNELS = 32,
    ELEMENTS = WIDTH * HEIGHT * CHANNELS,
    BUFFER_SIZE = 4096,
    INPUT = 0, OUTPUT, COMMANDS, BUFFER_COUNT,
};

enum {
    DPU_POINTER = 0x4004, DPU_FEATURE_MODE = 0x400c,
    DPU_DATA_FORMAT = 0x4010, DPU_DST_ADDR = 0x4020,
    DPU_DST_SURF_STRIDE = 0x4024, DPU_WIDTH = 0x4030,
    DPU_HEIGHT = 0x4034, DPU_CHANNELS = 0x403c,
    DPU_BS_CFG = 0x4040, DPU_BS_OW_CFG = 0x4050,
    DPU_WDMA_SIZE_0 = 0x4058, DPU_WDMA_SIZE_1 = 0x405c,
    DPU_BN_CFG = 0x4060, DPU_EW_CFG = 0x4070,
    DPU_OUT_CVT_SCALE = 0x4084, DPU_SURFACE_ADD = 0x40c0,
    RDMA_POINTER = 0x5004, RDMA_WIDTH = 0x500c,
    RDMA_HEIGHT = 0x5010, RDMA_CHANNELS = 0x5014,
    RDMA_SRC_ADDR = 0x5018, RDMA_BRDMA_CFG = 0x501c,
    RDMA_NRDMA_CFG = 0x5028, RDMA_ERDMA_CFG = 0x5034,
    RDMA_FEATURE_MODE = 0x5044, RDMA_SRC_DMA_CFG = 0x5048,
    RDMA_SURF_NOTCH = 0x504c, RDMA_PAD_CFG = 0x5064,
    RDMA_WEIGHT = 0x5068,
};

typedef struct Buffer {
    struct drm_rocket_create_bo bo;
    void *data;
} Buffer;

typedef struct Context {
    int fd;
    Buffer buffers[BUFFER_COUNT];
    unsigned command_count;
} Context;

static void check(int result, const char *what)
{
    if (result < 0) {
        perror(what);
        exit(1);
    }
}

static void sync_buffer(int fd, Buffer *buffer, int to_cpu)
{
    if (to_cpu) {
        struct timespec now;
        clock_gettime(CLOCK_MONOTONIC, &now);
        struct drm_rocket_prep_bo prep = {
            .handle = buffer->bo.handle,
            .timeout_ns = (int64_t)now.tv_sec * 1000000000 + now.tv_nsec +
                          INT64_C(2000000000),
        };
        check(ioctl(fd, DRM_IOCTL_ROCKET_PREP_BO, &prep), "PREP_BO");
    } else {
        struct drm_rocket_fini_bo fini = { .handle = buffer->bo.handle };
        check(ioctl(fd, DRM_IOCTL_ROCKET_FINI_BO, &fini), "FINI_BO");
    }
}

static __fp16 input_value(unsigned index, unsigned phase)
{
    return ((int)((index * 7 + phase * 3) % 33) - 16) / 4.0f;
}

static void fill_input(Buffer *buffer, unsigned phase)
{
    __fp16 *input = buffer->data;
    for (unsigned i = 0; i < ELEMENTS; i++) {
        input[i] = input_value(i, phase);
    }
}

static unsigned make_commands(Buffer *buffers)
{
#define REG(target, reg, value) \
    (((uint64_t)(target) << 48) | ((uint64_t)(value) << 16) | (reg))
    const unsigned dpu = 0x1001, rdma = 0x2001;
    const uint64_t commands[] = {
        REG(dpu, DPU_POINTER, 0x0e),
        REG(dpu, DPU_FEATURE_MODE, 0x1e5),
        REG(dpu, DPU_DATA_FORMAT, 0x48000002),
        REG(dpu, DPU_DST_ADDR, buffers[OUTPUT].bo.dma_address),
        REG(dpu, DPU_DST_SURF_STRIDE, WIDTH * HEIGHT << 4),
        REG(dpu, DPU_WIDTH, WIDTH - 1),
        REG(dpu, DPU_HEIGHT, HEIGHT - 1),
        REG(dpu, DPU_CHANNELS, (CHANNELS - 1) << 16 | (CHANNELS - 1)),
        /* Bypass the BS add/multiply stages and enable ReLU. */
        REG(dpu, DPU_BS_CFG, (1 << 1) | (1 << 4)),
        REG(dpu, DPU_BS_OW_CFG, 2),
        REG(dpu, DPU_WDMA_SIZE_0, CHANNELS - 1),
        REG(dpu, DPU_WDMA_SIZE_1, (HEIGHT - 1) << 16 | (WIDTH - 1)),
        REG(dpu, DPU_BN_CFG, 0x53),
        REG(dpu, DPU_EW_CFG, 0x383),
        REG(dpu, DPU_OUT_CVT_SCALE, 0x10001),
        REG(dpu, DPU_SURFACE_ADD, WIDTH * HEIGHT << 4),
        REG(rdma, RDMA_POINTER, 0x0e),
        REG(rdma, RDMA_WIDTH, WIDTH - 1),
        REG(rdma, RDMA_HEIGHT, HEIGHT - 1),
        REG(rdma, RDMA_CHANNELS, CHANNELS - 1),
        REG(rdma, RDMA_SRC_ADDR, buffers[INPUT].bo.dma_address),
        REG(rdma, RDMA_BRDMA_CFG, 0),
        REG(rdma, RDMA_NRDMA_CFG, 0),
        REG(rdma, RDMA_ERDMA_CFG, 1),
        /* Read FP16 into the DPU's FP32 processing path. */
        REG(rdma, RDMA_FEATURE_MODE, 0x17849),
        REG(rdma, RDMA_SRC_DMA_CFG, 0),
        REG(rdma, RDMA_SURF_NOTCH, 0),
        REG(rdma, RDMA_PAD_CFG, 0),
        REG(rdma, RDMA_WEIGHT, 0x01010101),
        REG(0x0101, 0x0014, 0),
        REG(0x0041, 0, 0),
        /* Start DPU and DPU-RDMA. */
        REG(0x0081, 0x0008, 0x18),
    };
#undef REG
    memcpy(buffers[COMMANDS].data, commands, sizeof(commands));
    return sizeof(commands) / sizeof(commands[0]);
}

static void create_context(Context *ctx, unsigned phase)
{
    ctx->fd = open(getenv("MFCP_NPU_DEVICE"), O_RDWR | O_CLOEXEC);
    check(ctx->fd, "open accelerator");
    for (unsigned i = 0; i < BUFFER_COUNT; i++) {
        Buffer *buffer = &ctx->buffers[i];
        buffer->bo = (struct drm_rocket_create_bo) { .size = BUFFER_SIZE };
        check(ioctl(ctx->fd, DRM_IOCTL_ROCKET_CREATE_BO, &buffer->bo),
              "CREATE_BO");
        if (buffer->bo.dma_address > UINT32_MAX) {
            fprintf(stderr, "buffer address exceeds command field\n");
            exit(1);
        }
        buffer->data = mmap(NULL, BUFFER_SIZE, PROT_READ | PROT_WRITE,
                            MAP_SHARED, ctx->fd, buffer->bo.offset);
        if (buffer->data == MAP_FAILED) {
            check(-1, "mmap");
        }
        sync_buffer(ctx->fd, buffer, 1);
        memset(buffer->data, i == OUTPUT ? 0xa5 : 0, BUFFER_SIZE);
    }
    fill_input(&ctx->buffers[INPUT], phase);
    ctx->command_count = make_commands(ctx->buffers);
    for (unsigned i = 0; i < BUFFER_COUNT; i++) {
        sync_buffer(ctx->fd, &ctx->buffers[i], 0);
    }
}

static void submit_jobs(Context *ctx, int job_count, int task_count)
{
    struct drm_rocket_task tasks[16];
    struct drm_rocket_job jobs[3];
    uint32_t inputs[] = {ctx->buffers[INPUT].bo.handle,
                         ctx->buffers[COMMANDS].bo.handle};
    uint32_t output = ctx->buffers[OUTPUT].bo.handle;
    for (int i = 0; i < task_count; i++) {
        tasks[i] = (struct drm_rocket_task) {
            .regcmd = ctx->buffers[COMMANDS].bo.dma_address,
            .regcmd_count = ctx->command_count,
        };
    }
    for (int i = 0; i < job_count; i++) {
        jobs[i] = (struct drm_rocket_job) {
            .tasks = (uintptr_t)tasks, .task_count = task_count,
            .task_struct_size = sizeof(tasks[0]),
            .in_bo_handles = (uintptr_t)inputs, .in_bo_handle_count = 2,
            .out_bo_handles = (uintptr_t)&output, .out_bo_handle_count = 1,
        };
    }
    struct drm_rocket_submit submit = {
        .jobs = (uintptr_t)jobs, .job_count = job_count,
        .job_struct_size = sizeof(jobs[0]),
    };
    check(ioctl(ctx->fd, DRM_IOCTL_ROCKET_SUBMIT, &submit), "SUBMIT");
}

static void read_result(Context *ctx, unsigned phase, int submission,
                        FILE *checks)
{
    Buffer *output = &ctx->buffers[OUTPUT];
    sync_buffer(ctx->fd, output, 1);
    unsigned errors = 0;
    for (unsigned i = 0; i < ELEMENTS; i++) {
        __fp16 value = input_value(i, phase);
        __fp16 expected = value > 0 ? value : 0;
        errors += ((__fp16 *)output->data)[i] != expected;
    }
    printf("submit=%d elements=%d mismatches=%u\n",
           submission, ELEMENTS, errors);
    if (errors) {
        exit(1);
    }
    fprintf(checks,
            "%s{\"submit\":%d,\"iova\":%" PRIu64 ",\"spans\":[[0,%zu]],"
            "\"compare\":{\"type\":\"f16\"}}",
            submission > 1 ? "," : "", submission,
            (uint64_t)output->bo.dma_address, ELEMENTS * sizeof(__fp16));
    sync_buffer(ctx->fd, output, 0);
}

static void destroy_context(Context *ctx)
{
    for (unsigned i = 0; i < BUFFER_COUNT; i++) {
        Buffer *buffer = &ctx->buffers[i];
        munmap(buffer->data, BUFFER_SIZE);
        struct drm_gem_close close_bo = { .handle = buffer->bo.handle };
        check(ioctl(ctx->fd, DRM_IOCTL_GEM_CLOSE, &close_bo), "GEM_CLOSE");
    }
    close(ctx->fd);
}

int main(int argc, char **argv)
{
    const char *capture = getenv("MFCP_CAPTURE_DIR");
    const char *contexts_env = getenv("SAMPLE_CONTEXTS");
    int contexts = contexts_env ? atoi(contexts_env) : 1;
    bool update_input = getenv("SAMPLE_UPDATE_INPUT");
    bool recreate = getenv("SAMPLE_RECREATE");
    Context ctx[3] = {0};
    char path[4096];

    if (argc != 4 || !getenv("MFCP_NPU_DEVICE") || !capture) {
        fprintf(stderr, "usage: %s REPEATS JOBS TASKS\n", argv[0]);
        return 2;
    }
    int repeats = atoi(argv[1]);
    int job_count = atoi(argv[2]);
    int task_count = atoi(argv[3]);
    if (repeats < 1 || job_count < 1 || job_count > 3 ||
        task_count < 1 || task_count > 16 || contexts < 1 || contexts > 3) {
        return 2;
    }
    snprintf(path, sizeof(path), "%s/checks.json", capture);
    FILE *checks = fopen(path, "wx");
    if (!checks) {
        check(-1, "checks file");
    }
    fprintf(checks, "{\"version\":1,"
                    "\"provenance\":{\"workload\":\"rocket-relu\"},"
                    "\"checks\":[");
    for (int iteration = 0; iteration < repeats; iteration++) {
        for (int c = 0; c < contexts; c++) {
            unsigned phase = c + (update_input ? iteration : 0);
            if (!iteration || recreate) {
                create_context(&ctx[c], phase);
            } else if (update_input) {
                sync_buffer(ctx[c].fd, &ctx[c].buffers[INPUT], 1);
                fill_input(&ctx[c].buffers[INPUT], phase);
                sync_buffer(ctx[c].fd, &ctx[c].buffers[INPUT], 0);
            }
        }
        for (int c = 0; c < contexts; c++) {
            submit_jobs(&ctx[c], job_count, task_count);
        }
        for (int c = 0; c < contexts; c++) {
            unsigned phase = c + (update_input ? iteration : 0);
            read_result(&ctx[c], phase, iteration * contexts + c + 1, checks);
        }
        if (recreate || iteration == repeats - 1) {
            for (int c = 0; c < contexts; c++) {
                destroy_context(&ctx[c]);
            }
        }
    }
    fprintf(checks, "]}\n");
    check(fclose(checks), "checks file");
    return 0;
}
