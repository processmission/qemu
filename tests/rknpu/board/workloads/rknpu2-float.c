/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "rk_npu_mm.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void check(int rc, const char *what)
{
    if (rc) {
        fprintf(stderr, "%s: %d\n", what, rc);
        exit(1);
    }
}
static uint32_t bits(float f)
{
    uint32_t b;
    memcpy(&b, &f, 4);
    return b;
}
static uint16_t bf16(float f)
{
    uint32_t b = bits(f);
    return (b + 0x7fff + ((b >> 16) & 1)) >> 16;
}
int main(int argc, char **argv)
{
    if (argc != 7 || (strcmp(argv[1], "bf16") && strcmp(argv[1], "tf32"))) {
        fprintf(stderr, "usage: %s bf16|tf32 DIRECTORY M N K LAYOUT\n",
                argv[0]);
        return 2;
    }
    const int tf = !strcmp(argv[1], "tf32");
    const int m = atoi(argv[3]), n = atoi(argv[4]), k = atoi(argv[5]);
    const int probe = getenv("PROBE") ? atoi(getenv("PROBE")) : 0;
    static const uint32_t special[] = {
        0x00000000, 0x80000000, 0x3f801000, 0xbf803fff,
        0x00800000, 0x007f0000, 0x00010000, 0x7f7f0000,
        0xff7f0000, 0x7f800000, 0xff800000, 0x7fc10000,
        0x3f808000, 0x3f818000, 0xbf808000, 0xbf818000,
    };
    rk_npu_mm_desc desc;
    rk_npu_mm_options options;
    rk_npu_mm_desc_init(&desc, m, n, k, 1);
    desc.a_type = desc.b_type = tf ? RK_NPU_MM_TF32 : RK_NPU_MM_BF16;
    desc.c_type = tf ? RK_NPU_MM_F32 : RK_NPU_MM_BF16;
    rk_npu_mm_options_init(&options);
    options.allowed_npu_core_mask = 1;
    options.split_k = 0;
    options.a_layout = options.c_layout = atoi(argv[6]);
    if (getenv("OUTPUT_LAYOUT")) {
        options.c_layout = atoi(getenv("OUTPUT_LAYOUT"));
    }
    rk_npu_mm_plan *plan;
    rk_npu_mm_info info;
    check(rk_npu_mm_plan_create(&desc, &options, &plan), "plan");
    check(rk_npu_mm_plan_get_info(plan, &info), "info");
    rk_npu_ctx *ctx = rk_npu_open(getenv("MFCP_NPU_DEVICE"));
    if (!ctx) {
        perror("rk_npu_open");
        return 1;
    }
    rk_npu_iommu_domain *domain = rk_npu_iommu_domain_create(ctx, 0);
    rk_npu_mm_workspace *workspace;
    check(rk_npu_mm_workspace_create(domain, plan, RK_NPU_MM_DEVICE_ONLY,
                                      &workspace), "workspace");
    void *a = calloc(1, info.host_a_bytes);
    void *b = calloc(1, info.host_b_bytes);
    void *c = calloc(1, info.host_c_bytes);
    if (!a || !b || !c) {
        return 1;
    }
    for (int row = 0; row < m; row++) {
        for (int x = 0; x < k; x++) {
            float value = ((row * 3 + x * 5) % 7 - 3) / 4.0f;
            if (probe) {
                uint32_t v = x == 0 ? special[row % 16] : 0;
                memcpy(&value, &v, 4);
                if (probe == 2) {
                    value = x == 0 ? 1.0f + (row % 2) / 128.0f :
                            x == 1 ? 1.0f / 256 : 0;
                    if (row & 2) {
                        value = -value;
                    }
                } else if (probe == 3) {
                    value = x == 0 ? 0x1p127f : 0;
                    if (row & 1) {
                        value = -value;
                    }
                }
            }
            if (tf) {
                ((float *)a)[row * k + x] = value;
            } else {
                ((uint16_t *)a)[row * k + x] =
                    probe ? bits(value) >> 16 : bf16(value);
            }
        }
    }
    for (int x = 0; x < k; x++) {
        for (int col = 0; col < n; col++) {
            float value = probe ? (x == 0 ? 1 : 0) :
                          ((x * 7 + col * 3) % 5 - 2) / 4.0f;
            if (probe == 2) {
                value = x < 2 ? 1 : 0;
            } else if (probe == 3) {
                value = x == 0 ? 2 : 0;
            }
            if (tf) {
                ((float *)b)[x * n + col] = value;
            } else {
                ((uint16_t *)b)[x * n + col] = bf16(value);
            }
        }
    }
    rk_npu_mem input = {0}, weight = {0}, output = {0};
    check(rk_npu_mem_alloc(domain, info.device.input_bytes, 0, &input),
          "input");
    check(rk_npu_mem_alloc(domain, info.device.weight_bytes, 0, &weight),
          "weight");
    check(rk_npu_mem_alloc(domain, info.device.output_bytes, 0, &output),
          "output");
    check(rk_npu_mm_pack_a(plan, a, info.host_a_bytes, &input), "pack A");
    check(rk_npu_mm_pack_b(plan, b, info.host_b_bytes, &weight), "pack B");
    memset(output.vaddr, 0xa5, output.size);
    check(rk_npu_mm_run_device(workspace, &input, &weight, &output), "run");
    check(rk_npu_mm_unpack_c(plan, &output, c, info.host_c_bytes), "unpack");
    unsigned errors = 0;
    for (int row = 0; row < m; row++) {
        for (int col = 0; col < n; col++) {
            float expected = 0;
            for (int x = 0; x < k; x++) {
                expected += ((row * 3 + x * 5) % 7 - 3) *
                            ((x * 7 + col * 3) % 5 - 2) / 16.0f;
            }
            uint32_t actual = tf ? bits(((float *)c)[row * n + col]) :
                              ((uint16_t *)c)[row * n + col];
            uint32_t wanted = tf ? bits(expected) : bf16(expected);
            if (probe == 1) {
                uint32_t raw = special[row % 16];

                wanted = tf ? raw & ~0x1fffU : raw >> 16;
                if (!(raw & 0x7fffffff)) {
                    wanted = 0;
                } else if ((raw & 0x7fffffff) > 0x7f800000) {
                    wanted = tf ? 0x7f800001 : 0x7f81;
                }
            } else if (probe == 2) {
                wanted = tf ? 0x3f808000 + (row & 1) * 0x10000 :
                              0x3f80 + (row & 1) * 2;
                if (row & 2) {
                    wanted |= tf ? 0x80000000 : 0x8000;
                }
            } else if (probe == 3) {
                wanted = tf ? 0x7f800000 : 0x7f80;
                if (row & 1) {
                    wanted |= tf ? 0x80000000 : 0x8000;
                }
            }
            if (probe && !col) {
                printf("row=%d output=%08x expected=%08x\n",
                       row, actual, wanted);
            }
            if (actual != wanted) {
                if (errors < 8) {
                    printf("%d,%d actual=%08x expected=%08x\n",
                           row, col, actual, wanted);
                }
                errors++;
            }
        }
    }
    char path[4096];
    snprintf(path, sizeof(path), "%s/checks.json", argv[2]);
    FILE *f = fopen(path, "wx");
    if (!f) {
        perror(path);
        return 1;
    }
    fprintf(f, "{\"version\":1,\"provenance\":{\"workload\":\"%s\"},"
               "\"checks\":[{\"submit\":1,\"iova\":%llu,"
               "\"spans\":[[0,%llu]],\"compare\":{\"type\":\"bytes\"}}]}\n",
            argv[1], (unsigned long long)output.dma_addr,
            (unsigned long long)info.device.output_bytes);
    fclose(f);
    printf("%s M=%d N=%d K=%d layout=%d errors=%u output_bytes=%llu\n",
           argv[1], m, n, k, atoi(argv[6]), errors,
           (unsigned long long)info.device.output_bytes);
    rk_npu_mem_free(ctx, &input);
    rk_npu_mem_free(ctx, &weight);
    rk_npu_mem_free(ctx, &output);
    rk_npu_mm_workspace_free(workspace);
    rk_npu_mm_plan_free(plan);
    rk_npu_iommu_domain_free(domain);
    rk_npu_close(ctx);
    free(a);
    free(b);
    free(c);
    return !!errors;
}
