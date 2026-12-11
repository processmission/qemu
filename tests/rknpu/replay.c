/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qemu/osdep.h"
#include "qobject/qjson.h"
#include "qobject/qlist.h"
#include "../qtest/libqtest.h"
#include "difftest.h"

#define MACHINE "rk3588-evb,rknpu=on"

static const uint64_t mmus[3][2] = {
    { 0xfdab9000, 0xfdaba000 }, { 0xfdaca000 }, { 0xfdada000 },
};

typedef struct AddressSpace {
    uint64_t directory, tables[1024];
} AddressSpace;

typedef struct ReplayMemory {
    QTestState *qts;
    GHashTable *spaces;
    AddressSpace *active[3];
    uint64_t next_table;
} ReplayMemory;

static uint64_t new_table(ReplayMemory *memory)
{
    uint64_t address = memory->next_table;
    memory->next_table += RKNPU_PAGE_SIZE;
    g_assert(memory->next_table <= RKNPU_RAM_START);
    qtest_memset(memory->qts, address, 0, RKNPU_PAGE_SIZE);
    return address;
}

static AddressSpace *address_space(ReplayMemory *memory, uint32_t id)
{
    AddressSpace *space = g_hash_table_lookup(memory->spaces,
                                             GUINT_TO_POINTER(id));
    if (!space) {
        space = g_new0(AddressSpace, 1);
        space->directory = new_table(memory);
        g_hash_table_insert(memory->spaces, GUINT_TO_POINTER(id), space);
    }
    return space;
}

static void select_space(ReplayMemory *memory, const RknpuOp *op)
{
    AddressSpace *space = address_space(memory, op->space);
    for (unsigned i = 0; i < 2 && mmus[op->core][i]; i++) {
        uint64_t base = mmus[op->core][i];
        qtest_writel(memory->qts, base, space->directory);
        qtest_writel(memory->qts, base + 8, 4); /* ZAP_CACHE */
        qtest_writel(memory->qts, base + 8, 0); /* ENABLE_PAGING */
    }
    memory->active[op->core] = space;
}

static void map_memory(ReplayMemory *memory, const RknpuOp *op)
{
    AddressSpace *space = address_space(memory, op->space);
    for (uint64_t offset = 0; offset < op->size; offset += RKNPU_PAGE_SIZE) {
        uint64_t va = op->address + offset;
        uint32_t value = 0;
        if (!space->tables[va >> 22]) {
            space->tables[va >> 22] = new_table(memory);
            qtest_writel(memory->qts, space->directory + (va >> 22) * 4,
                         space->tables[va >> 22] | 1);
        }
        if (op->kind == RKNPU_MAP) {
            value = (op->buffer->address + op->offset + offset) |
                    op->permissions | 1;
        }
        qtest_writel(memory->qts,
                     space->tables[va >> 22] + ((va >> 12) & 1023) * 4, value);
    }
    for (unsigned core = 0; core < 3; core++) {
        if (memory->active[core] == space) {
            for (unsigned i = 0; i < 2 && mmus[core][i]; i++) {
                qtest_writel(memory->qts, mmus[core][i] + 8, 4);
            }
        }
    }
}

static bool save_file(const char *directory, const char *name,
                      const void *data, size_t size, Error **errp)
{
    g_autofree char *path = g_build_filename(directory, name, NULL);
    g_autoptr(GError) error = NULL;
    if (!g_file_set_contents(path, data, size, &error)) {
        error_setg(errp, "%s", error->message);
        return false;
    }
    return true;
}

static QDict *execute(QTestState *qts, const RknpuOp *op, const char *output,
                      unsigned index, Error **errp)
{
    QDict *check = NULL;
    uint32_t value;
    switch (op->kind) {
    case RKNPU_WRITE_MEMORY: {
        gsize size;
        const uint8_t *data = g_bytes_get_data(op->data, &size);
        for (size_t off = 0; off < size; off += 65536) {
            qtest_memwrite(qts, op->buffer->address + op->offset + off,
                           data + off, MIN(size - off, 65536));
        }
        break;
    }
    case RKNPU_WRITE32:
        qtest_writel(qts, op->address, op->value);
        break;
    case RKNPU_WAIT32:
    case RKNPU_OBSERVE32: {
        int64_t deadline = g_get_monotonic_time() +
                           op->timeout_ms * INT64_C(1000);
        bool matched;
        do {
            value = qtest_readl(qts, op->address);
            matched = (value & op->mask) == (op->value & op->mask);
            matched ^= op->not_equal;
            if (matched || g_get_monotonic_time() >= deadline) {
                break;
            }
            qtest_clock_step(qts, 100000);
            g_usleep(1000);
        } while (true);
        if (op->kind == RKNPU_OBSERVE32) {
            check = qdict_new();
            qdict_put_str(check, "result",
                           matched != op->expect_timeout ? "PASS" : "FAIL");
            qdict_put_str(check, "observed", matched ? "matched" : "timeout");
            qdict_put_str(check, "expected",
                           op->expect_timeout ? "timeout" : "matched");
            qdict_put_int(check, "address", op->address);
            qdict_put_int(check, "last_value", value);
        } else if (!matched) {
            error_setg(errp, "wait32 at 0x%" PRIx64 ": actual=0x%x, "
                       "expected=0x%x, mask=0x%x", op->address, value,
                       op->value, op->mask);
        }
        break;
    }
    case RKNPU_CHECK32:
        value = qtest_readl(qts, op->address);
        check = qdict_new();
        qdict_put_str(check, "result",
                       (value & op->mask) == (op->value & op->mask) ?
                       "PASS" : "FAIL");
        qdict_put_int(check, "address", op->address);
        qdict_put_int(check, "actual", value);
        qdict_put_int(check, "expected", op->value);
        qdict_put_int(check, "mask", op->mask);
        break;
    case RKNPU_CHECK_MEMORY: {
        gsize size;
        const void *expected = g_bytes_get_data(op->data, &size);
        g_autofree uint8_t *actual = g_malloc(size);
        uint64_t offset = 0;
        QList *spans = qlist_new();
        for (unsigned i = 0; i < op->spans->len; i++) {
            RknpuSpan *span = &g_array_index(op->spans, RknpuSpan, i);
            QList *range = qlist_new();
            qlist_append_int(range, span->offset);
            qlist_append_int(range, span->size);
            qlist_append(spans, range);
            for (uint64_t off = 0; off < span->size; off += 65536) {
                qtest_memread(qts, op->buffer->address + span->offset + off,
                              actual + offset + off,
                              MIN(span->size - off, 65536));
            }
            offset += span->size;
        }
        check = rknpu_compare(actual, expected, size, &op->compare);
        qdict_put_int(check, "buffer", op->buffer->id);
        qdict_put(check, "spans", spans);
        if (output) {
            g_autofree char *name = g_strdup_printf("actual-%u.bin", index);
            save_file(output, name, actual, size, errp);
        }
        break;
    }
    default:
        g_assert_not_reached();
    }
    if (check) {
        qdict_put_int(check, "operation", index);
        qdict_put_str(check, "label", op->label);
    }
    return check;
}

QDict *rknpu_replay(RknpuTrace *trace, const char *output, Error **errp)
{
    g_autoptr(GHashTable) spaces = g_hash_table_new_full(g_direct_hash,
                                               g_direct_equal, NULL, g_free);
    g_autoptr(GDateTime) now = g_date_time_new_now_utc();
    g_autofree char *date = g_date_time_format_iso8601(now);
    g_autoptr(QDict) version = NULL;
    QDict *report;
    QList *checks;
    QTestState *qts;
    Error *error = NULL;
    bool failed = false;
    const char *qemu = g_getenv("QTEST_QEMU_BINARY");

    if (!qemu) {
        error_setg(errp, "QTEST_QEMU_BINARY must name the QEMU executable");
        return NULL;
    }
    if (output && g_mkdir(output, 0755)) {
        error_setg_errno(errp, errno, "create output directory %s", output);
        return NULL;
    }
    qts = qtest_init("-machine " MACHINE " -smp 1 -m 512M");
    ReplayMemory memory = {
        .qts = qts, .spaces = spaces, .next_table = RKNPU_TABLE_START,
    };
    report = qdict_new();
    checks = qlist_new();
    version = qtest_qmp(qts, "{'execute': 'query-version'}");
    qdict_put_obj(report, "qemu_version",
                   qobject_ref(qdict_get(version, "return")));
    qdict_put_str(report, "qemu", qemu);
    qdict_put_str(report, "validated_at", date);
    qdict_put_str(report, "machine", MACHINE);
    qdict_put(report, "checks", checks);
    for (unsigned i = 0; i < trace->operations->len; i++) {
        RknpuOp *op = g_ptr_array_index(trace->operations, i);
        QDict *check = NULL;
        if (op->kind == RKNPU_MAP || op->kind == RKNPU_UNMAP) {
            map_memory(&memory, op);
        } else if (op->kind == RKNPU_SET_SPACE) {
            select_space(&memory, op);
        } else {
            check = execute(qts, op, output, i, &error);
        }
        if (check) {
            failed |= !strcmp(qdict_get_str(check, "result"), "FAIL");
            qlist_append(checks, check);
        }
        if (error) {
            qdict_put_str(report, "error", error_get_pretty(error));
            qdict_put_int(report, "operation", i);
            break;
        }
    }
    qdict_put_str(report, "result", error ? "ERROR" : failed ? "FAIL" : "PASS");
    qdict_put_int(report, "operations", trace->operations->len);
    error_free(error);
    qtest_quit(qts);
    if (output) {
        g_autoptr(GString) json = qobject_to_json_pretty(QOBJECT(report), true);
        if (!save_file(output, "result.json", json->str, json->len, errp)) {
            qobject_unref(report);
            return NULL;
        }
    }
    return report;
}
