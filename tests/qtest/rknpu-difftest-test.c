/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qemu/osdep.h"
#include "qobject/qlist.h"
#include "libqtest.h"
#include "../rknpu/difftest.h"

static void test_fixture(const void *name)
{
    g_autofree char *path = g_build_filename(g_getenv("RKNPU_FIXTURE_DIR"),
                                            name, "trace.json", NULL);
    g_autoptr(RknpuTrace) trace = NULL;
    g_autoptr(QDict) report = NULL;
    Error *error = NULL;

    trace = rknpu_trace_load(path, &error);
    g_assert_null(error);
    g_assert_nonnull(trace);
    report = rknpu_replay(trace, NULL, &error);
    g_assert_null(error);
    g_assert_nonnull(report);
    g_assert_cmpstr(qdict_get_str(report, "result"), ==, "PASS");
}

static int replay_command(int argc, char **argv)
{
    char *path = NULL, *output = NULL, *qemu = NULL;
    gboolean validate_only = false;
    GOptionEntry options[] = {
        { "trace", 0, 0, G_OPTION_ARG_FILENAME, &path,
          "Trace JSON", "FILE" },
        { "output", 0, 0, G_OPTION_ARG_FILENAME, &output,
          "New result directory", "DIR" },
        { "qemu", 0, 0, G_OPTION_ARG_FILENAME, &qemu, "QEMU binary", "FILE" },
        { "validate-only", 0, 0, G_OPTION_ARG_NONE, &validate_only,
          "Validate without starting QEMU", NULL },
        { NULL }
    };
    g_autoptr(GOptionContext) context = g_option_context_new(NULL);
    g_autoptr(GError) io_error = NULL;
    g_autoptr(RknpuTrace) trace = NULL;
    g_autoptr(QDict) report = NULL;
    Error *error = NULL;
    int result = 2;
    g_option_context_add_main_entries(context, options, NULL);
    if (!g_option_context_parse(context, &argc, &argv, &io_error) ||
        argc != 1 || !path || (!validate_only && !output)) {
        g_printerr("%s\n", io_error ? io_error->message :
                    "use --trace FILE with --output DIR or --validate-only");
        goto out;
    }
    if (qemu) {
        g_setenv("QTEST_QEMU_BINARY", qemu, true);
    }
    trace = rknpu_trace_load(path, &error);
    if (!trace) {
        goto out;
    }
    if (validate_only) {
        result = 0;
        goto out;
    }
    report = rknpu_replay(trace, output, &error);
    if (report) {
        const char *status = qdict_get_str(report, "result");
        g_print("%s: %zu checks; %s/result.json\n", status,
                 qlist_size(qdict_get_qlist(report, "checks")), output);
        result = !strcmp(status, "PASS") ? 0 : !strcmp(status, "FAIL") ? 1 : 2;
    }
out:
    if (error) {
        g_printerr("%s\n", error_get_pretty(error));
        error_free(error);
    }
    g_free(path);
    g_free(output);
    g_free(qemu);
    return result;
}

int main(int argc, char **argv)
{
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--trace") ||
            g_str_has_prefix(argv[i], "--trace=")) {
            return replay_command(argc, argv);
        }
    }
    g_test_init(&argc, &argv, NULL);
    g_assert_nonnull(g_getenv("RKNPU_FIXTURE_DIR"));
    qtest_add_data_func("/rknpu-difftest/matmul", "matmul", test_fixture);
    qtest_add_data_func("/rknpu-difftest/dpu-add", "dpu-add",
                        test_fixture);
    qtest_add_data_func("/rknpu-difftest/w4a4", "w4a4", test_fixture);
    qtest_add_data_func("/rknpu-difftest/w4a8", "w4a8", test_fixture);
    qtest_add_data_func("/rknpu-difftest/bf16", "bf16", test_fixture);
    qtest_add_data_func("/rknpu-difftest/tf32", "tf32", test_fixture);
    return g_test_run();
}
