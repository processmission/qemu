/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Cached-memory matmul workload using the RKNN Runtime 1.4 API. */
#include "rknn_matmul_api.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void check(int result, const char *name)
{
    if (result) {
        fprintf(stderr, "%s: %d\n", name, result);
        exit(1);
    }
}

int main(int argc, char **argv)
{
    if (argc != 2) {
        return 2;
    }
    rknn_matmul_ctx ctx;
    rknn_matmul_info info = {0};
    rknn_matmul_io_attr io = {0};
    info.M = 4;
    info.N = 32;
    info.K = 32;
    info.type = RKNN_TENSOR_FLOAT16;
    check(rknn_matmul_create(&ctx, &info, &io), "create");
    check(rknn_matmul_set_core_mask(ctx, RKNN_NPU_CORE_0), "core");
    rknn_tensor_mem *a = rknn_create_mem(ctx, io.A.size);
    rknn_tensor_mem *b = rknn_create_mem(ctx, io.B.size);
    rknn_tensor_mem *c = rknn_create_mem(ctx, io.C.size);
    if (!a || !b || !c) {
        return 1;
    }
    for (unsigned i = 0; i < io.A.size / 2; ++i) {
        ((uint16_t *)a->virt_addr)[i] = 0x3c00;
    }
    for (unsigned i = 0; i < io.B.size / 2; ++i) {
        ((uint16_t *)b->virt_addr)[i] = 0x3c00;
    }
    memset(c->virt_addr, 0xa5, io.C.size);
    check(rknn_matmul_set_io_mem(ctx, a, &io.A), "A");
    check(rknn_matmul_set_io_mem(ctx, b, &io.B), "B");
    check(rknn_matmul_set_io_mem(ctx, c, &io.C), "C");
    char path[4096];
    snprintf(path, sizeof(path), "%s/checks.json", argv[1]);
    FILE *f = fopen(path, "wx");
    if (!f) {
        return 1;
    }
    fprintf(
        f, "{\"version\":1,\"provenance\":{\"runtime\":\"RKNN Runtime 1.4.0\"},"
           "\"checks\":[");
    unsigned mismatches = 0;
    const uint16_t input_bits[] = {0x3c00, 0x4000, 0xbc00};
    const float expected[] = {32, 64, -32};
    for (unsigned iteration = 0; iteration < 3; ++iteration) {
        for (unsigned i = 0; i < io.A.size / 2; ++i) {
            ((uint16_t *)a->virt_addr)[i] = input_bits[iteration];
        }
        check(rknn_matmul_run(ctx), "run");
        unsigned errors = 0;
        for (unsigned i = 0; i < 128; ++i) {
            errors += ((float *)c->virt_addr)[i] != expected[iteration];
        }
        mismatches += errors;
        printf("submit=%u elements=128 mismatches=%u expected=%g\n",
               iteration + 1, errors, expected[iteration]);
        fprintf(f,
                "%s{\"submit\":%u,\"iova\":%llu,\"spans\":[[0,512]],"
                "\"compare\":{\"type\":\"f32\",\"atol\":0,\"rtol\":0},"
                "\"tensor\":{\"shape\":[4,32],\"quantization\":null}}",
                iteration ? "," : "", iteration + 1,
                (unsigned long long)c->phys_addr);
    }
    fprintf(f, "]}\n");
    if (fclose(f)) {
        return 1;
    }
    check(rknn_destroy_mem(ctx, c), "free C");
    check(rknn_destroy_mem(ctx, b), "free B");
    check(rknn_destroy_mem(ctx, a), "free A");
    check(rknn_matmul_destroy(ctx), "destroy");
    return mismatches ? 1 : 0;
}
