/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef RKNPU_DIFFTEST_H
#define RKNPU_DIFFTEST_H

#include "qapi/error.h"
#include "qobject/qdict.h"

#define RKNPU_PAGE_SIZE 4096
#define RKNPU_RAM_START 0x800000
#define RKNPU_RAM_END 0x18000000
#define RKNPU_TABLE_START 0x210000

typedef enum RknpuOpKind {
    RKNPU_MAP, RKNPU_UNMAP, RKNPU_SET_SPACE, RKNPU_WRITE_MEMORY,
    RKNPU_WRITE32, RKNPU_WAIT32, RKNPU_OBSERVE32, RKNPU_CHECK32,
    RKNPU_CHECK_MEMORY,
} RknpuOpKind;

typedef struct RknpuCompare {
    const char *type;
    unsigned size;
    bool floating, sign, equal_nan;
    double atol, rtol;
} RknpuCompare;

typedef struct RknpuBuffer {
    uint32_t id;
    uint64_t size, address;
} RknpuBuffer;

typedef struct RknpuSpan {
    uint64_t offset, size;
} RknpuSpan;

typedef struct RknpuOp {
    RknpuOpKind kind;
    uint32_t space, core, value, mask, timeout_ms;
    uint64_t address, offset, size;
    unsigned permissions;
    bool not_equal, expect_timeout;
    char *label;
    RknpuBuffer *buffer;
    GBytes *data;
    GArray *spans;
    RknpuCompare compare;
} RknpuOp;

typedef struct RknpuTrace {
    GHashTable *buffers;
    GPtrArray *operations;
} RknpuTrace;

RknpuTrace *rknpu_trace_load(const char *path, Error **errp);
void rknpu_trace_free(RknpuTrace *trace);
G_DEFINE_AUTOPTR_CLEANUP_FUNC(RknpuTrace, rknpu_trace_free)

bool rknpu_compare_parse(QDict *dict, RknpuCompare *rule, Error **errp);
QDict *rknpu_compare(const void *actual, const void *expected, size_t size,
                    const RknpuCompare *rule);

/* Returns a report for PASS/FAIL/ERROR. Output may be NULL for CI runs. */
QDict *rknpu_replay(RknpuTrace *trace, const char *output, Error **errp);

#endif
