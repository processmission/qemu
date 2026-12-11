/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Exactly representable FP16 inputs using the public matmul library API. */
#include "rk_npu_matmul_f16.h"

#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void check(int rc, const char *what)
{
    if (rc) {
        fprintf(stderr, "%s: %s (%d)\n", what, rk_npu_strerror(rc), rc);
        exit(1);
    }
}

int main(int argc, char **argv)
{
    if (argc != 3 ||
        (strcmp(argv[2], "matmul") && strcmp(argv[2], "add"))) {
        fprintf(
            stderr, "usage: %s OUTPUT_DIRECTORY matmul|add\n", argv[0]);
        return 2;
    }
    char path[4096];
    const bool add = !strcmp(argv[2], "add");
    const bool update_input = getenv("SAMPLE_UPDATE_INPUT");
    const char *device = getenv("MFCP_NPU_DEVICE");
    const int M =
        getenv("SAMPLE_M") ? atoi(getenv("SAMPLE_M")) : 4;
    const int core =
        getenv("SAMPLE_CORE") ? atoi(getenv("SAMPLE_CORE")) : 0;
    const int repeats = getenv("SAMPLE_REPEATS")
                            ? atoi(getenv("SAMPLE_REPEATS"))
                            : 1;
    const bool multicore = getenv("SAMPLE_MULTICORE");
    const int N = multicore ? 96 : 32;
    const int K = 32;
    if (M < 1 || M > 64 || core < 0 || core > 2 || repeats < 1 ||
        repeats > 100) {
        fprintf(stderr, "sample parameters outside supported range\n");
        return 2;
    }
    if (multicore && add) {
        fprintf(stderr, "multicore sample uses the plain matmul path\n");
        return 2;
    }
    rk_npu_ctx *ctx = rk_npu_open(device);
    if (!ctx) {
        perror("rk_npu_open");
        return 1;
    }
    rk_npu_iommu_domain *domain = rk_npu_iommu_domain_create(ctx, 0);
    if (!domain) {
        fprintf(stderr, "domain 0 failed\n");
        return 1;
    }
    rk_npu_matmul_f16_config cfg = {0};
    rk_npu_matmul_f16_config_init(&cfg, M, N, K,
                                  add ? RK_NPU_FUSE_ADD : RK_NPU_FUSE_NONE);
    cfg.core_mask = multicore ? 7 : 1 << core;
    cfg.n_tile = multicore ? 32 : 0;
    cfg.timeout_ms = 2000;
    rk_npu_matmul_sizes sizes = {0};
    check(rk_npu_matmul_f16_query(&cfg, &sizes), "query");
    rk_npu_mem input = {0}, weight = {0}, operand = {0}, output = {0};
    check(rk_npu_mem_alloc(domain, sizes.input_bytes, RK_NPU_MEM_NON_CACHEABLE,
                           &input),
          "allocate input");
    check(rk_npu_mem_alloc(domain, sizes.weight_bytes, RK_NPU_MEM_NON_CACHEABLE,
                           &weight),
          "allocate weight");
    check(rk_npu_mem_alloc(domain, sizes.output_bytes, RK_NPU_MEM_NON_CACHEABLE,
                           &output),
          "allocate output");
    if (add) {
        check(rk_npu_mem_alloc(domain, sizes.operand_bytes,
                               RK_NPU_MEM_NON_CACHEABLE, &operand),
              "allocate operand");
    }
    rk_npu_matmul_f16_plan *plan = rk_npu_matmul_f16_prepare(domain, &cfg);
    if (!plan) {
        fprintf(stderr, "prepare failed\n");
        return 1;
    }

    size_t elements = M * N;
    __fp16 *a = calloc(M * K, sizeof(*a));
    __fp16 *b = calloc(K * N, sizeof(*b));
    __fp16 *c = calloc(elements, sizeof(*c));
    __fp16 *expected = calloc(elements, sizeof(*expected));
    float *actual = calloc(elements, sizeof(*actual));
    if (!a || !b || !c || !expected || !actual) {
        perror("allocate sample data");
        return 1;
    }
    for (int m = 0; m < M; ++m) {
        for (int k = 0; k < K; ++k) {
            a[m * K + k] = (m * 3 + k * 5) % 7 - 3;
        }
    }
    for (int k = 0; k < K; ++k) {
        for (int n = 0; n < N; ++n) {
            b[k * N + n] = (k * 7 + n * 3) % 5 - 2;
        }
    }
    for (int m = 0; m < M; ++m) {
        for (int n = 0; n < N; ++n) {
            int value = 0;
            for (int k = 0; k < K; ++k) {
                value += (int)a[m * K + k] * (int)b[k * N + n];
            }
            c[m * N + n] = (m + n) % 5 - 2;
            expected[m * N + n] = value + (add ? (int)c[m * N + n] : 0);
        }
    }
    check(rk_npu_matmul_f16_pack_a(&cfg, (uint16_t *)a, &input),
          "pack A");
    check(rk_npu_matmul_f16_pack_b(&cfg, (uint16_t *)b, &weight),
          "pack B");
    if (add) {
        check(rk_npu_matmul_f16_pack_operand(&cfg, (uint16_t *)c, &operand),
              "pack operand");
    }
    memset(output.vaddr, 0xa5, output.size);

    int length = snprintf(path, sizeof(path), "%s/checks.json", argv[1]);
    if (length < 0 || length >= (int)sizeof(path)) {
        fprintf(stderr, "output path too long\n");
        return 1;
    }
    FILE *checks = fopen(path, "wx");
    if (!checks) {
        perror("checks.json");
        return 1;
    }
    fprintf(
        checks,
        "{\"version\":1,\"provenance\":{"
        "\"workload\":\"rknpu2-matmul\",\"runtime\":\"rknpu2_matmul_open\"},"
        "\"checks\":[");
    size_t total_mismatches = 0;
    for (int iteration = 0; iteration < repeats; ++iteration) {
        if (iteration && update_input) {
            for (int i = 0; i < M * K; ++i) {
                a[i] = -a[i];
            }
            for (size_t i = 0; i < elements; ++i) {
                expected[i] = -(int)expected[i] + (add ? 2 * (int)c[i] : 0);
            }
            memset(input.vaddr, 0, input.size);
            check(rk_npu_matmul_f16_pack_a(&cfg, (uint16_t *)a, &input),
                  "update A");
        }
        check(rk_npu_matmul_f16_run(ctx, plan, &input, &weight,
                                    add ? &operand : NULL, &output),
              "run");
        check(rk_npu_matmul_f16_unpack_d_f32(&cfg, &output, actual),
              "unpack");
        size_t mismatches = 0;
        double max_error = 0;
        for (size_t i = 0; i < elements; ++i) {
            const double error =
                fabs((double)actual[i] - (double)expected[i]);
            if (!isfinite(actual[i]) || error != 0) {
                ++mismatches;
            }
            if (error > max_error) {
                max_error = error;
            }
        }
        printf("case=%s M=%d N=%d K=%d core=%d iteration=%d "
               "elements=%zu mismatches=%zu max_abs_error=%g\n",
               argv[2], M, N, K, core, iteration + 1, elements,
               mismatches, max_error);
        total_mismatches += mismatches;
        fprintf(checks, "%s{\"submit\":%d,\"iova\":%llu,\"spans\":[",
                iteration ? "," : "", iteration + 1,
                (unsigned long long)output.dma_addr);
        if (add) {
            for (int m = 0; m < M; ++m) {
                for (int block = 0; block < 2; ++block) {
                    fprintf(
                        checks, "%s[%d,32]", m || block ? "," : "",
                        m * 128 + block * 64);
                }
            }
        } else {
            fprintf(checks, "[0,%d]", M * N * 2);
        }
        fprintf(checks,
                "],\"compare\":{\"type\":\"f16\",\"atol\":0,\"rtol\":0},"
                "\"tensor\":{\"shape\":[%d,%d],\"quantization\":null}}",
                M, N);
    }
    fprintf(checks, "],\"cpu_writes\":[");
    if (update_input) {
        for (int iteration = 1; iteration < repeats; ++iteration) {
            fprintf(
                checks,
                "%s{\"submit\":%d,\"iova\":%llu,\"spans\":[[0,%llu]]}",
                iteration > 1 ? "," : "", iteration + 1,
                (unsigned long long)input.dma_addr,
                (unsigned long long)input.size);
        }
    }
    fprintf(checks, "]}\n");
    if (fclose(checks)) {
        perror("checks.json");
        return 1;
    }
    printf("input_iova=0x%llx weight_iova=0x%llx output_iova=0x%llx\n",
           (unsigned long long)input.dma_addr,
           (unsigned long long)weight.dma_addr,
           (unsigned long long)output.dma_addr);
    free(actual);
    free(expected);
    free(c);
    free(b);
    free(a);
    rk_npu_matmul_f16_plan_free(plan);
    if (add) {
        check(rk_npu_mem_free(ctx, &operand), "free operand");
    }
    check(rk_npu_mem_free(ctx, &output), "free output");
    check(rk_npu_mem_free(ctx, &weight), "free weight");
    check(rk_npu_mem_free(ctx, &input), "free input");
    rk_npu_iommu_domain_free(domain);
    rk_npu_close(ctx);
    return total_mismatches ? 1 : 0;
}
