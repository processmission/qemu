/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qemu/osdep.h"
#include "qobject/qjson.h"
#include "qobject/qlist.h"
#include "qobject/qnum.h"
#include "difftest.h"

/* These readers keep the first error; defaults are never executed. */
static uint64_t number(QObject *obj, uint64_t low, uint64_t high,
                       const char *name, Error **errp)
{
    QNum *num = qobject_to(QNum, obj);
    uint64_t value;

    if (*errp) {
        return 0;
    }
    if (!num || !qnum_get_try_uint(num, &value) ||
        value < low || value > high) {
        error_setg(errp, "invalid %s", name);
        return 0;
    }
    return value;
}

static uint64_t field(QDict *dict, const char *name, uint64_t low,
                      uint64_t high, Error **errp)
{
    return number(qdict_get(dict, name), low, high, name, errp);
}

static const char *string(QDict *dict, const char *name, Error **errp)
{
    const char *value = qdict_get_try_str(dict, name);
    if (!value && !*errp) {
        error_setg(errp, "missing or invalid %s", name);
    }
    return value ? value : "";
}

static void op_free(gpointer ptr)
{
    RknpuOp *op = ptr;
    g_free(op->label);
    g_clear_pointer(&op->data, g_bytes_unref);
    g_clear_pointer(&op->spans, g_array_unref);
    g_free(op);
}

void rknpu_trace_free(RknpuTrace *trace)
{
    if (trace) {
        g_hash_table_unref(trace->buffers);
        g_ptr_array_unref(trace->operations);
        g_free(trace);
    }
}

static GBytes *load_data(QDict *ref, const char *root, Error **errp)
{
    const char *name = string(ref, "file", errp);
    const char *hash = string(ref, "sha256", errp);
    uint64_t size = field(ref, "size", 1, 0x10000000, errp);
    g_autofree char *data = NULL;
    g_autofree char *digest = NULL;

    if (*errp) {
        return NULL;
    }
    g_autofree char *joined = g_build_filename(root, name, NULL);
    g_autofree char *path = realpath(joined, NULL);
    g_autofree char *prefix = g_strconcat(root,
                                 !strcmp(root, "/") ? "" : "/", NULL);
    g_autoptr(GError) error = NULL;
    gsize length;
    if (!path || !g_str_has_prefix(path, prefix)) {
        error_setg(errp, "missing data file or path escapes trace: %s",
                   name);
        return NULL;
    }
    if (!g_file_get_contents(path, &data, &length, &error)) {
        error_setg(errp, "%s", error->message);
        return NULL;
    }
    if (length != size) {
        error_setg(errp, "data size mismatch: %s", name);
        return NULL;
    }
    digest = g_compute_checksum_for_data(G_CHECKSUM_SHA256,
                                         (uint8_t *)data, size);
    if (strcmp(digest, hash)) {
        error_setg(errp, "data hash mismatch: %s", name);
        return NULL;
    }
    return g_bytes_new_take(g_steal_pointer(&data), size);
}

static bool parse_spans(RknpuOp *op, QDict *dict, Error **errp)
{
    QList *spans = qobject_to(QList, qdict_get(dict, "spans"));
    const QListEntry *entry;
    uint64_t total = 0, size = g_bytes_get_size(op->data);

    if (!spans || qlist_empty(spans)) {
        error_setg(errp, "empty or invalid comparison spans");
        return false;
    }
    op->spans = g_array_new(false, false, sizeof(RknpuSpan));
    QLIST_FOREACH_ENTRY(spans, entry) {
        QList *range = qobject_to(QList, entry->value);
        const QListEntry *first;
        RknpuSpan span;
        if (!range || qlist_size(range) != 2) {
            error_setg(errp, "invalid comparison span");
            return false;
        }
        first = qlist_first(range);
        span.offset = number(first->value, 0, op->buffer->size - 1,
                             "span offset", errp);
        span.size = number(qlist_next(first)->value, 1,
                           op->buffer->size - span.offset, "span size", errp);
        if (*errp) {
            return false;
        }
        if (span.size > size - total) {
            error_setg(errp, "spans exceed reference size");
            return false;
        }
        total += span.size;
        g_array_append_val(op->spans, span);
    }
    if (total != size || size % op->compare.size) {
        error_setg(errp, "comparison size/type mismatch");
        return false;
    }
    return true;
}

static bool parse_op(RknpuTrace *trace, RknpuOp *op, QDict *dict,
                     const char *root, Error **errp)
{
    static const char * const kinds[] = {
        "map", "unmap", "set-space", "write-memory", "write32", "wait32",
        "observe32", "check32", "check-memory",
    };
    const char *kind = string(dict, "op", errp);
    unsigned i;
    for (i = 0; i < G_N_ELEMENTS(kinds); i++) {
        if (!strcmp(kind, kinds[i])) {
            break;
        }
    }
    if (*errp) {
        return false;
    }
    if (i == G_N_ELEMENTS(kinds)) {
        error_setg(errp, "unsupported operation: %s", kind);
        return false;
    }
    op->kind = i;
    op->label = g_strdup(qdict_haskey(dict, "label") ?
                         string(dict, "label", errp) : kind);
    if (*errp) {
        return false;
    }
    if (op->kind == RKNPU_MAP || op->kind == RKNPU_WRITE_MEMORY ||
        op->kind == RKNPU_CHECK_MEMORY) {
        uint32_t id = field(dict, "buffer", 0, UINT32_MAX, errp);
        op->buffer = g_hash_table_lookup(trace->buffers, GUINT_TO_POINTER(id));
        if (*errp) {
            return false;
        }
        if (!op->buffer) {
            error_setg(errp, "unknown buffer: %u", id);
            return false;
        }
    }
    switch (op->kind) {
    case RKNPU_MAP:
    case RKNPU_UNMAP:
        op->space = field(dict, "space", 0, UINT32_MAX, errp);
        op->address = field(dict, "iova", 0, UINT32_MAX, errp);
        op->size = field(dict, "size", RKNPU_PAGE_SIZE,
                         (UINT64_C(1) << 32) - op->address, errp);
        if (op->kind == RKNPU_MAP) {
            const char *perm = string(dict, "permissions", errp);
            op->offset = field(dict, "offset", 0, op->buffer->size, errp);
            op->permissions = !strcmp(perm, "r") ? 2 :
                              !strcmp(perm, "w") ? 4 :
                              !strcmp(perm, "rw") ? 6 : 0;
        }
        if (*errp) {
            return false;
        }
        if ((op->address | op->size | op->offset) % RKNPU_PAGE_SIZE ||
            (op->kind == RKNPU_MAP &&
             (!op->permissions || op->size > op->buffer->size - op->offset))) {
            error_setg(errp, "unaligned/out-of-bounds mapping or permissions");
            return false;
        }
        break;
    case RKNPU_SET_SPACE:
        op->core = field(dict, "core", 0, 2, errp);
        op->space = field(dict, "space", 0, UINT32_MAX, errp);
        break;
    case RKNPU_WRITE_MEMORY:
    case RKNPU_CHECK_MEMORY: {
        QDict *ref = qobject_to(QDict, qdict_get(dict, "data"));
        if (!ref) {
            error_setg(errp, "missing data reference");
            return false;
        }
        op->data = load_data(ref, root, errp);
        if (!op->data) {
            return false;
        }
        if (op->kind == RKNPU_WRITE_MEMORY) {
            op->offset = field(dict, "offset", 0, op->buffer->size, errp);
            if (!*errp && g_bytes_get_size(op->data) >
                op->buffer->size - op->offset) {
                error_setg(errp, "memory write exceeds buffer");
            }
        } else {
            QDict *rule = qobject_to(QDict, qdict_get(dict, "compare"));
            if (!rule && qdict_haskey(dict, "compare")) {
                error_setg(errp, "invalid comparison object");
                return false;
            }
            if (!rknpu_compare_parse(rule, &op->compare, errp) ||
                !parse_spans(op, dict, errp)) {
                return false;
            }
        }
        break;
    }
    default:
        op->address = field(dict, "address", 0xfdab0000, 0xfdadffff, errp);
        op->value = field(dict, "value", 0, UINT32_MAX, errp);
        if (op->kind != RKNPU_WRITE32) {
            op->mask = field(dict, "mask", 1, UINT32_MAX, errp);
        }
        if (op->kind == RKNPU_WAIT32 || op->kind == RKNPU_OBSERVE32) {
            op->timeout_ms = qdict_haskey(dict, "timeout_ms") ?
                             field(dict, "timeout_ms", 1, 60000, errp) : 10000;
        }
        if (*errp) {
            return false;
        }
        if (op->address % 4 || (op->address >= 0xfdab9000 &&
                               op->address < 0xfdab9100) ||
            (op->address & 0xffff) / 0x100 == 0xa0) {
            error_setg(errp, "unaligned MMIO or direct IOMMU access");
            return false;
        }
        if (op->kind == RKNPU_OBSERVE32) {
            const char *condition = string(dict, "condition", errp);
            const char *expected = string(dict, "expected", errp);
            if (*errp) {
                return false;
            }
            if ((strcmp(condition, "equal") &&
                 strcmp(condition, "not-equal")) ||
                (strcmp(expected, "matched") && strcmp(expected, "timeout"))) {
                error_setg(errp, "invalid wait observation");
                return false;
            }
            op->not_equal = !strcmp(condition, "not-equal");
            op->expect_timeout = !strcmp(expected, "timeout");
        }
    }
    return !*errp;
}

/* Validate the mapping lifetime before starting QEMU. */
static bool check_mappings(RknpuTrace *trace, Error **errp)
{
    g_autoptr(GHashTable) pages = g_hash_table_new_full(g_int64_hash,
                                             g_int64_equal, g_free, NULL);
    g_autoptr(GHashTable) tables = g_hash_table_new_full(g_int64_hash,
                                             g_int64_equal, g_free, NULL);
    unsigned checks = 0;
    for (unsigned i = 0; i < trace->operations->len; i++) {
        RknpuOp *op = g_ptr_array_index(trace->operations, i);
        uint64_t key = ((uint64_t)op->space << 32) | UINT32_MAX;
        if (op->kind == RKNPU_MAP || op->kind == RKNPU_UNMAP ||
            op->kind == RKNPU_SET_SPACE) {
            g_hash_table_add(tables, g_memdup2(&key, sizeof(key)));
        }
        if (op->kind != RKNPU_MAP && op->kind != RKNPU_UNMAP) {
            checks += op->kind == RKNPU_CHECK_MEMORY ||
                      op->kind == RKNPU_CHECK32 || op->kind == RKNPU_OBSERVE32;
            continue;
        }
        for (uint64_t off = 0; off < op->size; off += RKNPU_PAGE_SIZE) {
            key = ((uint64_t)op->space << 32) | (op->address + off);
            bool mapped = g_hash_table_contains(pages, &key);
            if (mapped == (op->kind == RKNPU_MAP)) {
                error_setg(errp,
                           "operation %u: overlapping map or absent unmap", i);
                return false;
            }
            if (op->kind == RKNPU_MAP) {
                g_hash_table_add(pages, g_memdup2(&key, sizeof(key)));
            } else {
                g_hash_table_remove(pages, &key);
            }
            key = ((uint64_t)op->space << 32) | ((op->address + off) >> 22);
            g_hash_table_add(tables, g_memdup2(&key, sizeof(key)));
        }
    }
    if (!checks || g_hash_table_size(tables) >
        (RKNPU_RAM_START - RKNPU_TABLE_START) / RKNPU_PAGE_SIZE) {
        error_setg(errp, "no comparisons or page-table budget exceeded");
        return false;
    }
    return true;
}

RknpuTrace *rknpu_trace_load(const char *path, Error **errp)
{
    g_autofree char *contents = NULL;
    g_autofree char *parent = g_path_get_dirname(path);
    g_autofree char *root = realpath(parent, NULL);
    g_autoptr(GError) io_error = NULL;
    QObject *object = NULL;
    g_autoptr(RknpuTrace) trace = NULL;
    Error *error = NULL;
    QDict *dict;
    QList *buffers, *operations;
    const QListEntry *entry;
    uint64_t next_pa = RKNPU_RAM_START;

    if (!root || !g_file_get_contents(path, &contents, NULL, &io_error)) {
        error_setg(errp, "read trace: %s", io_error ? io_error->message :
                   g_strerror(errno));
        return NULL;
    }
    object = qobject_from_json(contents, errp);
    if (!object) {
        return NULL;
    }
    dict = qobject_to(QDict, object);
    if (!dict || g_strcmp0(qdict_get_try_str(dict, "format"),
                           "rk3588-npu-trace") ||
        g_strcmp0(qdict_get_try_str(dict, "initial_state"), "reset")) {
        error_setg(&error, "unsupported trace format or initial state");
        goto fail;
    }
    field(dict, "version", 1, 1, &error);
    if (error) {
        goto fail;
    }
    buffers = qobject_to(QList, qdict_get(dict, "buffers"));
    operations = qobject_to(QList, qdict_get(dict, "operations"));
    if (!buffers || !operations) {
        error_setg(&error, "missing buffers or operations");
        goto fail;
    }
    trace = g_new0(RknpuTrace, 1);
    trace->buffers = g_hash_table_new_full(g_direct_hash, g_direct_equal,
                                          NULL, g_free);
    trace->operations = g_ptr_array_new_with_free_func(op_free);
    QLIST_FOREACH_ENTRY(buffers, entry) {
        QDict *b = qobject_to(QDict, entry->value);
        g_autofree RknpuBuffer *buffer = g_new0(RknpuBuffer, 1);
        if (!b) {
            error_setg(&error, "invalid buffer");
            goto fail;
        }
        buffer->id = field(b, "id", 0, UINT32_MAX, &error);
        buffer->size = field(b, "size", 1, 0x10000000, &error);
        buffer->address = next_pa;
        if (error) {
            goto fail;
        }
        next_pa += ROUND_UP(buffer->size, RKNPU_PAGE_SIZE);
        if (g_hash_table_contains(trace->buffers,
                                  GUINT_TO_POINTER(buffer->id)) ||
            next_pa > RKNPU_RAM_END) {
            error_setg(&error,
                       "duplicate buffer or replay RAM budget exceeded");
            goto fail;
        }
        g_hash_table_insert(trace->buffers,
                            GUINT_TO_POINTER(buffer->id), buffer);
        g_steal_pointer(&buffer);
    }
    QLIST_FOREACH_ENTRY(operations, entry) {
        QDict *op_dict = qobject_to(QDict, entry->value);
        RknpuOp *op = g_new0(RknpuOp, 1);
        g_ptr_array_add(trace->operations, op);
        if (!op_dict) {
            error_setg(&error, "invalid operation object");
        } else {
            parse_op(trace, op, op_dict, root, &error);
        }
        if (error) {
            error_prepend(&error, "operation %u: ", trace->operations->len - 1);
            goto fail;
        }
    }
    if (!check_mappings(trace, &error)) {
        goto fail;
    }
    qobject_unref(object);
    return g_steal_pointer(&trace);
fail:
    qobject_unref(object);
    error_propagate(errp, error);
    return NULL;
}
