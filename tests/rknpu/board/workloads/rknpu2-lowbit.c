/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "rk_npu_w4a8.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void check(int rc, const char *name)
{
    if (rc) {
        fprintf(stderr, "%s: %d\n", name, rc);
        exit(1);
    }
}

int main(int argc, char **argv)
{
    if (argc != 6 || (strcmp(argv[1], "a4") && strcmp(argv[1], "a8"))) {
        fprintf(stderr, "usage: %s a4|a8 M N K K_TILE\n", argv[0]);
        return 2;
    }
    const int a8 = !strcmp(argv[1], "a8");
    const int m = atoi(argv[2]), n = atoi(argv[3]), k = atoi(argv[4]);
    const int kt = atoi(argv[5]);
    if (m < 1 || n < 1 || k < 1 || kt < 32) {
        return 2;
    }
    int8_t *a = malloc(m * k), *b = malloc(k * n);
    int32_t *c = calloc(m * n, sizeof(*c));
    float *af = calloc(m * k, sizeof(*af));
    float *cf = calloc(m * n, sizeof(*cf));
    float *scale = calloc(n, sizeof(*scale));
    if (!a || !b || !c || !af || !cf || !scale) {
        return 1;
    }
    for (int i = 0; i < m; i++) {
        for (int j = 0; j < k; j++) {
            a[i * k + j] = a8 ? (j == k - 1 ? 127 :
                                  (i * 3 + j * 7) % 255 - 127) :
                                (i * 3 + j * 7) % 16 - 8;
            af[i * k + j] = a[i * k + j] * (1 << (i % 3)) / 4.0f;
        }
    }
    for (int j = 0; j < n; j++) {
        scale[j] = (1 << (j % 4)) / 8.0f;
        for (int x = 0; x < k; x++) {
            b[x * n + j] = (x * 3 + j * 5) % 16 - 8;
        }
    }
    rk_npu_ctx *ctx = rk_npu_open(getenv("MFCP_NPU_DEVICE"));
    rk_npu_iommu_domain *domain = ctx ?
        rk_npu_iommu_domain_create(ctx, 0) : NULL;
    if (!domain) {
        return 1;
    }
    rk_npu_i4_weight_config wc = {.K = k, .N = n, .k_tile = kt};
    if (a8) {
        rk_npu_w4a8_config cfg;
        rk_npu_w4a8_config_init(&cfg, m, n, k);
        cfg.k_tile = kt;
        cfg.npu_core_mask = 1;
        cfg.pipeline = RK_NPU_W4A8_SERIAL;
        cfg.cpu_threads = 1;
        rk_npu_w4a8_options options;
        rk_npu_w4a8_options_init(&options);
        if (getenv("PANEL8")) {
            options.input_layout = RK_NPU_W4A8_INPUT_PANEL8;
        }
        rk_npu_w4a8_weights *w =
            rk_npu_w4a8_weights_create(domain, &wc, b, scale);
        rk_npu_w4a8_workspace *ws =
            rk_npu_w4a8_workspace_create_ex(domain, &cfg, &options);
        if (!w || !ws) {
            return 1;
        }
        check(rk_npu_w4a8_run_f32(ws, w, af, cf, NULL), "w4a8");
        rk_npu_w4a8_workspace_free(ws);
        rk_npu_w4a8_weights_free(w);
    } else {
        rk_npu_i4_config cfg;
        rk_npu_i4_config_init(&cfg, m, n, k);
        cfg.k_tile = kt;
        cfg.npu_core_mask = 1;
        cfg.pipeline = 0;
        cfg.cpu_threads = 1;
        rk_npu_i4i4i32_weights *w =
            rk_npu_i4i4i32_weights_create(domain, &wc, b);
        rk_npu_i4_workspace *ws = rk_npu_i4_workspace_create(domain, &cfg);
        if (!w || !ws) {
            return 1;
        }
        check(rk_npu_i4i4i32_run(ws, w, a, c, NULL), "w4a4");
        rk_npu_i4_workspace_free(ws);
        rk_npu_i4i4i32_weights_free(w);
    }
    unsigned errors = 0;
    for (int i = 0; i < m; i++) {
        for (int j = 0; j < n; j++) {
            int32_t sum = 0;
            for (int x = 0; x < k; x++) {
                sum += a[i * k + x] * b[x * n + j];
            }
            float expected = a8 ? sum * ((1 << (i % 3)) / 4.0f) *
                                     scale[j] : sum;
            float actual = a8 ? cf[i * n + j] : c[i * n + j];
            if (actual != expected) {
                if (errors < 4) {
                    printf("[%d,%d] actual=%g expected=%g\n",
                           i, j, actual, expected);
                }
                errors++;
            }
        }
    }
    printf("%s M=%d N=%d K=%d K_TILE=%d mismatches=%u\n",
           argv[1], m, n, k, kt, errors);
    const char *capture = getenv("MFCP_CAPTURE_DIR");
    if (capture && !errors) {
        char path[4096];
        int length = snprintf(path, sizeof(path), "%s/checks.json", capture);
        if (length < 0 || length >= (int)sizeof(path)) {
            fprintf(stderr, "capture path too long\n");
            return 1;
        }
        FILE *checks = fopen(path, "wx");
        if (!checks) {
            perror("checks.json");
            return 1;
        }
        fputs("{\"version\":1,\"sync_outputs\":true}\n", checks);
        if (fclose(checks)) {
            perror("checks.json");
            return 1;
        }
    }
    rk_npu_iommu_domain_free(domain);
    rk_npu_close(ctx);
    free(a);
    free(b);
    free(c);
    free(af);
    free(cf);
    free(scale);
    return !!errors;
}
