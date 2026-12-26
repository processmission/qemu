/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "qemu/osdep.h"
#include "qemu/bitops.h"
#include "qobject/qdict.h"
#include "libqtest.h"

#define ROCK5B          "-machine rock-5b -m 256M -serial null"
#define WDT_CR          0xfeaf0000
#define WDT_TORR        0xfeaf0004
#define WDT_CCVR        0xfeaf0008
#define WDT_CRR         0xfeaf000c
#define WDT_STAT        0xfeaf0010
#define WDT_EOI         0xfeaf0014
#define WDT_PARAM1      0xfeaf00f4
#define WDT_SPI         315
#define WDT_ENABLE      BIT(0)
#define WDT_IRQ_MODE    BIT(1)
#define WDT_KICK        0x76
#define CRU_CLKGATE15   0xfd7c083c
#define CRU_SOFTRST15   0xfd7c0a3c
#define CRU_GLBRST_ST   0xfd7c0c04
#define CRU_GLB_RST_CON 0xfd7c0c10

/* 65536 cycles at 24 MHz, rounded up to the next nanosecond. */
#define TIMEOUT_NS      2730667

static void test_restart(void)
{
    QTestState *qts = qtest_init(ROCK5B);

    g_assert_cmphex(qtest_readl(qts, WDT_CR), ==, 8);
    g_assert_cmphex(qtest_readl(qts, WDT_CCVR), ==, 0xffff);
    g_assert_true(qtest_readl(qts, WDT_PARAM1) & BIT(6));
    qtest_writel(qts, WDT_CR, WDT_ENABLE | WDT_IRQ_MODE);
    for (int top = 0; top < 16; top++) {
        qtest_writel(qts, WDT_TORR, top | 0xf0);
        qtest_writel(qts, WDT_CRR, WDT_KICK);
        g_assert_cmphex(qtest_readl(qts, WDT_TORR), ==, top);
        g_assert_cmphex(qtest_readl(qts, WDT_CCVR), ==, BIT(16 + top) - 1);
    }

    /* Neither a new TOP nor an invalid restart changes the current count. */
    qtest_clock_step(qts, 1000);
    qtest_writel(qts, WDT_TORR, 0);
    qtest_writel(qts, WDT_CRR, 0x75);
    qtest_writel(qts, WDT_CR, WDT_IRQ_MODE);
    g_assert_cmphex(qtest_readl(qts, WDT_CR), ==, WDT_ENABLE | WDT_IRQ_MODE);
    g_assert_cmphex(qtest_readl(qts, WDT_CCVR), ==, 0x7fffffff - 24);
    for (int i = 0; i < 3; i++) {
        qtest_writel(qts, WDT_CRR, WDT_KICK);
        qtest_clock_step(qts, TIMEOUT_NS - 1);
        g_assert_cmpuint(qtest_readl(qts, WDT_CCVR), ==, 0);
        g_assert_cmpuint(qtest_readl(qts, WDT_STAT), ==, 0);
    }
    qtest_clock_step(qts, 1);
    g_assert_cmpuint(qtest_readl(qts, WDT_STAT), ==, 1);
    qtest_writel(qts, WDT_CRR, WDT_KICK);
    g_assert_cmpuint(qtest_readl(qts, WDT_STAT), ==, 0);
    g_assert_cmphex(qtest_readl(qts, WDT_CCVR), ==, 0xffff);
    qtest_quit(qts);
}

static void expect_action(QTestState *qts, const char *action)
{
    QDict *event = qtest_qmp_eventwait_ref(qts, "WATCHDOG");

    g_assert_cmpstr(qdict_get_str(qdict_get_qdict(event, "data"), "action"),
                    ==, action);
    qobject_unref(event);
}

static void test_irq_reset(void)
{
    QTestState *qts = qtest_init(ROCK5B);

    qtest_irq_intercept_in(qts, "/machine/soc/gic");
    qtest_writel(qts, WDT_CR, WDT_ENABLE | WDT_IRQ_MODE);
    qtest_clock_step(qts, TIMEOUT_NS);
    g_assert_true(qtest_get_irq(qts, WDT_SPI));

    /* EOI is read-to-clear and leaves the next deadline unchanged. */
    qtest_clock_step(qts, 1000);
    qtest_writel(qts, WDT_EOI, 1);
    g_assert_cmpuint(qtest_readl(qts, WDT_EOI), ==, 1);
    g_assert_false(qtest_get_irq(qts, WDT_SPI));
    g_assert_cmphex(qtest_readl(qts, WDT_CCVR), ==, 0xffff - 24);
    qtest_clock_step(qts, TIMEOUT_NS - 1001);
    g_assert_false(qtest_get_irq(qts, WDT_SPI));
    qtest_clock_step(qts, 1);
    g_assert_true(qtest_get_irq(qts, WDT_SPI));

    /* Three periods take exactly 8192000 ns. Leave the IRQ pending. */
    qtest_clock_step(qts, 8192000 - 2 * TIMEOUT_NS - 1);
    g_assert_cmpuint(qtest_readl(qts, WDT_STAT), ==, 1);
    g_assert_cmphex(qtest_readl(qts, CRU_GLBRST_ST), ==, 0);
    qtest_clock_step(qts, 1);
    expect_action(qts, "reset");
    qtest_qmp_eventwait(qts, "RESET");
    g_assert_cmphex(qtest_readl(qts, CRU_GLBRST_ST), ==, 0x850);
    g_assert_cmphex(qtest_readl(qts, WDT_CR), ==, 8);
    g_assert_false(qtest_get_irq(qts, WDT_SPI));
    qtest_system_reset(qts);
    g_assert_cmphex(qtest_readl(qts, CRU_GLBRST_ST), ==, 0);
    qtest_quit(qts);
}

static void test_direct_reset(void)
{
    QTestState *qts = qtest_init(ROCK5B);

    qtest_writel(qts, CRU_GLB_RST_CON, 0);
    qtest_writel(qts, WDT_CR, WDT_ENABLE);
    qtest_clock_step(qts, TIMEOUT_NS);
    g_assert_cmphex(qtest_readl(qts, WDT_CR), ==, WDT_ENABLE);
    qtest_writel(qts, CRU_GLB_RST_CON, BIT(6));
    qtest_clock_step(qts, TIMEOUT_NS);
    expect_action(qts, "reset");
    qtest_qmp_eventwait(qts, "RESET");
    g_assert_cmphex(qtest_readl(qts, CRU_GLBRST_ST), ==, 0x860);
    qtest_writel(qts, CRU_GLBRST_ST, 0);
    g_assert_cmphex(qtest_readl(qts, CRU_GLBRST_ST), ==, 0);
    qtest_quit(qts);
}

static void test_action_none(void)
{
    QTestState *qts = qtest_init(ROCK5B " -action watchdog=none");

    qtest_writel(qts, WDT_CR, WDT_ENABLE);
    qtest_clock_step(qts, TIMEOUT_NS);
    expect_action(qts, "none");
    g_assert_cmphex(qtest_readl(qts, WDT_CR), ==, WDT_ENABLE);
    qtest_system_reset(qts);
    g_assert_cmphex(qtest_readl(qts, CRU_GLBRST_ST), ==, 0);
    qtest_quit(qts);
}

static void test_reboot_shutdown(void)
{
    QTestState *qts = qtest_init(ROCK5B " -action reboot=shutdown,"
                                 "shutdown=pause");

    qtest_writel(qts, WDT_CR, WDT_ENABLE);
    qtest_clock_step(qts, TIMEOUT_NS);
    expect_action(qts, "reset");
    qtest_qmp_eventwait(qts, "SHUTDOWN");

    /* The redirected request must not label a later host reset. */
    qtest_qmp_assert_success(qts, "{'execute': 'set-action',"
                             " 'arguments': {'reboot': 'reset'}}");
    qtest_system_reset(qts);
    g_assert_cmphex(qtest_readl(qts, CRU_GLBRST_ST), ==, 0);
    qtest_quit(qts);
}

static void test_clock_reset(void)
{
    QTestState *qts = qtest_init(ROCK5B);

    qtest_irq_intercept_in(qts, "/machine/soc/gic");
    qtest_writel(qts, WDT_CR, WDT_ENABLE | WDT_IRQ_MODE);
    qtest_clock_step(qts, 20);
    qtest_writel(qts, CRU_CLKGATE15, 0x00020002); /* Stop TCLK mid-tick. */
    qtest_clock_step(qts, TIMEOUT_NS);
    g_assert_cmphex(qtest_readl(qts, WDT_CCVR), ==, 0xffff);
    qtest_writel(qts, CRU_CLKGATE15, 0x00030001); /* Only APB gated. */
    g_assert_cmphex(qtest_readl(qts, WDT_CR), ==, 0);
    qtest_clock_step(qts, TIMEOUT_NS - 21);
    qtest_writel(qts, WDT_CRR, WDT_KICK);
    g_assert_false(qtest_get_irq(qts, WDT_SPI));
    qtest_clock_step(qts, 1);
    g_assert_true(qtest_get_irq(qts, WDT_SPI));
    qtest_writel(qts, CRU_CLKGATE15, 0x00010000);
    qtest_writel(qts, CRU_SOFTRST15, 0x00010001);
    g_assert_false(qtest_get_irq(qts, WDT_SPI));
    qtest_writel(qts, WDT_CR, WDT_ENABLE);
    qtest_writel(qts, CRU_SOFTRST15, 0x00010000);
    qtest_clock_step(qts, TIMEOUT_NS);
    g_assert_cmphex(qtest_readl(qts, WDT_CR), ==, 8);
    g_assert_cmphex(qtest_readl(qts, CRU_GLBRST_ST), ==, 0);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/rk3588/wdt/restart", test_restart);
    qtest_add_func("/rk3588/wdt/irq-reset", test_irq_reset);
    qtest_add_func("/rk3588/wdt/direct-reset", test_direct_reset);
    qtest_add_func("/rk3588/wdt/action-none", test_action_none);
    qtest_add_func("/rk3588/wdt/reboot-shutdown", test_reboot_shutdown);
    qtest_add_func("/rk3588/wdt/clock-reset", test_clock_reset);
    return g_test_run();
}
