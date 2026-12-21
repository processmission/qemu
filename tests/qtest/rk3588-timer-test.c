/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "qemu/osdep.h"
#include "qemu/bitops.h"
#include "libqtest.h"

#define TIMER_NS0_BASE          0xfeae0000ULL
#define TIMER_BANK_STRIDE       0x8000
#define TIMER_CHANNELS_PER_BANK 6
#define TIMER_CHANNEL_COUNT     (2 * TIMER_CHANNELS_PER_BANK)
#define TIMER_CHANNEL_STRIDE    0x20
#define TIMER_FIRST_SPI         289

#define CRU_BASE                0xfd7c0000ULL
#define CRU_CLKSEL0             0x300
#define CRU_CLKSEL60            0x3f0
#define CRU_CLKGATE15           0x83c
#define CRU_SOFTRST15           0xa3c
#define CRU_CLK_BUS_TIMER       BIT(2)
#define CRU_PCLK_BUSTIMER0      BIT(12)
#define CRU_TIMER0              BIT(15)

#define TIMER_LOAD_LO           0x00
#define TIMER_LOAD_HI           0x04
#define TIMER_CURRENT_LO        0x08
#define TIMER_CURRENT_HI        0x0c
#define TIMER_CONTROL           0x10
#define TIMER_STATUS            0x18
#define TIMER_VERSION           0xf0
#define TIMER_VERSION_ID        0x11972006

#define TIMER_ENABLE            BIT(0)
#define TIMER_ONESHOT           BIT(1)
#define TIMER_IRQ_ENABLE        BIT(2)
#define TIMER_IRQ_PENDING       BIT(0)

/* At 24 MHz, 24 cycles take one microsecond. */
#define TIMER_TEST_LOAD         24
#define TIMER_TEST_NS           1000

static QTestState *timer_test_start(void)
{
    QTestState *qts = qtest_init("-machine rock-5b -m 256M -serial null");

    qtest_irq_intercept_in(qts, "/machine/soc/gic");
    return qts;
}

static uint64_t timer_base(unsigned int channel)
{
    return TIMER_NS0_BASE + (channel / TIMER_CHANNELS_PER_BANK) *
           TIMER_BANK_STRIDE + (channel % TIMER_CHANNELS_PER_BANK) *
           TIMER_CHANNEL_STRIDE;
}

static void timer_start(QTestState *qts, uint64_t base, uint64_t load,
                        uint32_t mode)
{
    qtest_writel(qts, base + TIMER_LOAD_LO, load);
    qtest_writel(qts, base + TIMER_LOAD_HI, load >> 32);
    qtest_writel(qts, base + TIMER_CONTROL, TIMER_ENABLE | mode);
}

static uint64_t timer_current(QTestState *qts, uint64_t base)
{
    uint32_t lo = qtest_readl(qts, base + TIMER_CURRENT_LO);
    uint32_t hi = qtest_readl(qts, base + TIMER_CURRENT_HI);

    return ((uint64_t)hi << 32) | lo;
}

static void test_channel_mapping(void)
{
    QTestState *qts = timer_test_start();

    for (unsigned int bank = 0; bank < 2; bank++) {
        uint64_t version = TIMER_NS0_BASE + bank * TIMER_BANK_STRIDE +
                           TIMER_VERSION;

        g_assert_cmphex(qtest_readl(qts, version), ==, TIMER_VERSION_ID);
        qtest_writel(qts, version, UINT32_MAX);
        g_assert_cmphex(qtest_readl(qts, version), ==, 0xffff3fff);
        qtest_system_reset(qts);
        g_assert_cmphex(qtest_readl(qts, version), ==, TIMER_VERSION_ID);
    }

    for (unsigned int ch = 0; ch < TIMER_CHANNEL_COUNT; ch++) {
        uint64_t base = timer_base(ch);
        bool count_up = ch % TIMER_CHANNELS_PER_BANK == 5;

        timer_start(qts, base, TIMER_TEST_LOAD,
                    TIMER_ONESHOT | TIMER_IRQ_ENABLE);
        g_assert_cmpuint(timer_current(qts, base), ==,
                         count_up ? 0 : TIMER_TEST_LOAD);

        qtest_clock_step(qts, TIMER_TEST_NS / 2);
        g_assert_cmpuint(timer_current(qts, base), ==, TIMER_TEST_LOAD / 2);
        g_assert_false(qtest_get_irq(qts, TIMER_FIRST_SPI + ch));

        qtest_clock_step(qts, TIMER_TEST_NS / 2);
        g_assert_cmpuint(timer_current(qts, base), ==,
                         count_up ? TIMER_TEST_LOAD : 0);
        for (unsigned int i = 0; i < TIMER_CHANNEL_COUNT; i++) {
            g_assert_cmpint(qtest_get_irq(qts, TIMER_FIRST_SPI + i), ==,
                            i == ch);
        }

        qtest_writel(qts, base + TIMER_STATUS, TIMER_IRQ_PENDING);
        qtest_writel(qts, base + TIMER_CONTROL, 0);
    }

    qtest_quit(qts);
}

static void test_oneshot(void)
{
    QTestState *qts = timer_test_start();
    const unsigned int ch = TIMER_CHANNEL_COUNT - 1;
    const uint64_t base = timer_base(ch);
    const uint32_t mode = TIMER_ONESHOT | TIMER_IRQ_ENABLE;

    timer_start(qts, base, TIMER_TEST_LOAD, mode);
    qtest_clock_step(qts, TIMER_TEST_NS);
    qtest_writel(qts, base + TIMER_STATUS, TIMER_IRQ_PENDING);
    qtest_clock_step(qts, 3 * TIMER_TEST_NS);
    g_assert_cmpuint(timer_current(qts, base), ==, TIMER_TEST_LOAD);
    g_assert_cmphex(qtest_readl(qts, base + TIMER_STATUS), ==, 0);
    g_assert_false(qtest_get_irq(qts, TIMER_FIRST_SPI + ch));

    qtest_writel(qts, base + TIMER_CONTROL, 0);
    timer_start(qts, base, 2 * TIMER_TEST_LOAD, mode);
    qtest_clock_step(qts, TIMER_TEST_NS);
    g_assert_cmpuint(timer_current(qts, base), ==, TIMER_TEST_LOAD);
    g_assert_false(qtest_get_irq(qts, TIMER_FIRST_SPI + ch));
    qtest_clock_step(qts, TIMER_TEST_NS);
    g_assert_cmpuint(timer_current(qts, base), ==, 2 * TIMER_TEST_LOAD);
    g_assert_true(qtest_get_irq(qts, TIMER_FIRST_SPI + ch));

    qtest_quit(qts);
}

static void test_periodic(void)
{
    /* After the first expiry, the steady period is 25 ticks at 24 MHz. */
    const int64_t deadlines[] = { 2042, 3084, 4125 };
    QTestState *qts = timer_test_start();
    const uint64_t base = TIMER_NS0_BASE;

    timer_start(qts, base, TIMER_TEST_LOAD, TIMER_IRQ_ENABLE);
    qtest_clock_step(qts, TIMER_TEST_NS);
    g_assert_cmpuint(timer_current(qts, base), ==, 0);
    g_assert_true(qtest_get_irq(qts, TIMER_FIRST_SPI));

    /* The terminal count stays visible until the next 24 MHz tick. */
    qtest_clock_step(qts, 41);
    g_assert_cmpuint(timer_current(qts, base), ==, 0);
    qtest_clock_step(qts, 1);
    g_assert_cmpuint(timer_current(qts, base), ==, TIMER_TEST_LOAD);

    for (size_t i = 0; i < ARRAY_SIZE(deadlines); i++) {
        qtest_writel(qts, base + TIMER_STATUS, TIMER_IRQ_PENDING);
        qtest_clock_set(qts, deadlines[i] - 1);
        g_assert_false(qtest_get_irq(qts, TIMER_FIRST_SPI));
        qtest_clock_step(qts, 1);
        g_assert_cmpuint(timer_current(qts, base), ==, 0);
        g_assert_true(qtest_get_irq(qts, TIMER_FIRST_SPI));
    }

    qtest_quit(qts);
}

static void test_irq_mask_clear_reset(void)
{
    QTestState *qts = timer_test_start();
    const unsigned int ch = TIMER_CHANNELS_PER_BANK;
    const uint64_t base = timer_base(ch);
    const unsigned int irq = TIMER_FIRST_SPI + ch;
    const uint32_t control = TIMER_ENABLE | TIMER_ONESHOT;

    timer_start(qts, TIMER_NS0_BASE, 3 * TIMER_TEST_LOAD, TIMER_IRQ_ENABLE);
    timer_start(qts, base, TIMER_TEST_LOAD, TIMER_ONESHOT);
    qtest_clock_step(qts, TIMER_TEST_NS);
    g_assert_cmphex(qtest_readl(qts, base + TIMER_STATUS), ==,
                    TIMER_IRQ_PENDING);
    g_assert_false(qtest_get_irq(qts, irq));

    qtest_writel(qts, base + TIMER_CONTROL, control | TIMER_IRQ_ENABLE);
    g_assert_true(qtest_get_irq(qts, irq));
    qtest_writel(qts, base + TIMER_CONTROL, control);
    g_assert_false(qtest_get_irq(qts, irq));
    qtest_writel(qts, base + TIMER_CONTROL, TIMER_IRQ_ENABLE);
    g_assert_true(qtest_get_irq(qts, irq));
    qtest_writel(qts, base + TIMER_STATUS, 0);
    g_assert_true(qtest_get_irq(qts, irq));
    qtest_writel(qts, base + TIMER_STATUS, TIMER_IRQ_PENDING);
    g_assert_cmphex(qtest_readl(qts, base + TIMER_STATUS), ==, 0);
    g_assert_false(qtest_get_irq(qts, irq));

    qtest_writel(qts, base + TIMER_CONTROL, control | TIMER_IRQ_ENABLE);
    qtest_clock_step(qts, TIMER_TEST_NS);
    g_assert_true(qtest_get_irq(qts, irq));
    g_assert_cmpuint(timer_current(qts, TIMER_NS0_BASE), ==, TIMER_TEST_LOAD);
    qtest_system_reset(qts);
    qtest_clock_step(qts, 2 * TIMER_TEST_NS);
    g_assert_cmphex(qtest_readl(qts, TIMER_NS0_BASE + TIMER_STATUS), ==, 0);
    g_assert_cmphex(qtest_readl(qts, base + TIMER_LOAD_LO), ==, 0);
    g_assert_cmphex(qtest_readl(qts, base + TIMER_LOAD_HI), ==, 0);
    g_assert_cmphex(qtest_readl(qts, base + TIMER_CONTROL), ==, 0);
    g_assert_cmphex(qtest_readl(qts, base + TIMER_STATUS), ==, 0);
    g_assert_cmpuint(timer_current(qts, base), ==, 0);
    g_assert_false(qtest_get_irq(qts, irq));

    qtest_quit(qts);
}

static void test_64bit_count(void)
{
    QTestState *qts = timer_test_start();
    const unsigned int ch = 1;
    const uint64_t base = timer_base(ch);

    timer_start(qts, base, UINT64_MAX, TIMER_IRQ_ENABLE);
    g_assert_cmphex(qtest_readl(qts, base + TIMER_LOAD_LO), ==, UINT32_MAX);
    g_assert_cmphex(qtest_readl(qts, base + TIMER_LOAD_HI), ==, UINT32_MAX);
    g_assert_cmphex(timer_current(qts, base), ==, UINT64_MAX);

    qtest_writel(qts, base + TIMER_CURRENT_LO, 0);
    qtest_writel(qts, base + TIMER_CURRENT_HI, 0);
    qtest_clock_step(qts, TIMER_TEST_NS);
    g_assert_cmphex(timer_current(qts, base), ==,
                    UINT64_MAX - TIMER_TEST_LOAD);
    g_assert_cmphex(qtest_readl(qts, base + TIMER_STATUS), ==, 0);
    g_assert_false(qtest_get_irq(qts, TIMER_FIRST_SPI + ch));

    qtest_writel(qts, base + TIMER_CONTROL, 0);
    qtest_clock_step(qts, 2 * TIMER_TEST_NS);
    g_assert_cmphex(timer_current(qts, base), ==,
                    UINT64_MAX - TIMER_TEST_LOAD);

    qtest_quit(qts);
}

static void test_zero_load(void)
{
    QTestState *qts = timer_test_start();
    const uint64_t base = TIMER_NS0_BASE;

    qtest_writel(qts, base + TIMER_CONTROL, TIMER_ENABLE | TIMER_IRQ_ENABLE);
    qtest_clock_step(qts, 41);
    g_assert_false(qtest_get_irq(qts, TIMER_FIRST_SPI));
    qtest_clock_step(qts, 1);
    g_assert_true(qtest_get_irq(qts, TIMER_FIRST_SPI));
    qtest_writel(qts, base + TIMER_STATUS, TIMER_IRQ_PENDING);
    g_assert_false(qtest_get_irq(qts, TIMER_FIRST_SPI));
    qtest_clock_step(qts, 42);
    g_assert_true(qtest_get_irq(qts, TIMER_FIRST_SPI));

    qtest_quit(qts);
}

static void test_cru_clock_reset(void)
{
    QTestState *qts = timer_test_start();
    const uint64_t timer0 = timer_base(0);
    const uint64_t timer1 = timer_base(1);
    const uint32_t mode = TIMER_ONESHOT | TIMER_IRQ_ENABLE;
    const uint32_t timer0_mask = CRU_TIMER0 << 16;

    /* Use the 100 MHz bus source and count 20 ticks on both timers. */
    qtest_writel(qts, CRU_BASE + CRU_CLKSEL60,
                 (CRU_CLK_BUS_TIMER << 16) | CRU_CLK_BUS_TIMER);
    timer_start(qts, timer0, 100, mode);
    timer_start(qts, timer1, 100, mode);
    qtest_clock_step(qts, 200);
    g_assert_cmpuint(timer_current(qts, timer0), ==, 80);

    /* Gate only timer 0: timer 1 still completes. */
    qtest_writel(qts, CRU_BASE + CRU_CLKGATE15, timer0_mask | CRU_TIMER0);
    qtest_clock_step(qts, 10000);
    g_assert_cmpuint(timer_current(qts, timer0), ==, 80);
    g_assert_false(qtest_get_irq(qts, TIMER_FIRST_SPI));
    g_assert_true(qtest_get_irq(qts, TIMER_FIRST_SPI + 1));

    /* Divide the 1.2 GHz PLL by 24. The remaining 80 ticks take 1.6 us. */
    qtest_writel(qts, CRU_BASE + CRU_CLKSEL0, (0x7c0u << 16) | (23u << 6));
    qtest_writel(qts, CRU_BASE + CRU_CLKGATE15, timer0_mask);
    qtest_clock_step(qts, 1599);
    g_assert_false(qtest_get_irq(qts, TIMER_FIRST_SPI));
    qtest_clock_step(qts, 1);
    g_assert_true(qtest_get_irq(qts, TIMER_FIRST_SPI));

    qtest_writel(qts, CRU_BASE + CRU_SOFTRST15, timer0_mask | CRU_TIMER0);
    qtest_writel(qts, CRU_BASE + CRU_SOFTRST15, timer0_mask);
    g_assert_cmphex(qtest_readl(qts, timer0 + TIMER_CONTROL), ==, 0);
    g_assert_cmphex(qtest_readl(qts, timer0 + TIMER_LOAD_LO), ==, 0);
    g_assert_false(qtest_get_irq(qts, TIMER_FIRST_SPI));
    g_assert_true(qtest_get_irq(qts, TIMER_FIRST_SPI + 1));

    qtest_quit(qts);
}

static void test_cru_timer_bus_gate(void)
{
    QTestState *qts = timer_test_start();
    const uint64_t timer0 = timer_base(0);
    const uint64_t bank1 = timer_base(TIMER_CHANNELS_PER_BANK);
    const uint32_t mask = CRU_PCLK_BUSTIMER0 << 16;
    const uint32_t timer0_mask = CRU_TIMER0 << 16;

    timer_start(qts, timer0, TIMER_TEST_LOAD, TIMER_ONESHOT | TIMER_IRQ_ENABLE);
    /* Pulsing the functional gate must retain progress below one tick. */
    for (unsigned int i = 0; i < 2; i++) {
        qtest_clock_step(qts, 20);
        qtest_writel(qts, CRU_BASE + CRU_CLKGATE15, timer0_mask | CRU_TIMER0);
        qtest_writel(qts, CRU_BASE + CRU_CLKGATE15, timer0_mask);
    }
    qtest_writel(qts, CRU_BASE + CRU_CLKGATE15, mask | CRU_PCLK_BUSTIMER0);
    g_assert_cmphex(qtest_readl(qts, timer0 + TIMER_VERSION), ==, 0);
    g_assert_cmphex(qtest_readl(qts, bank1 + TIMER_VERSION), ==,
                    TIMER_VERSION_ID);
    qtest_writel(qts, timer0 + TIMER_CONTROL, 0);
    qtest_clock_step(qts, TIMER_TEST_NS - 41);
    g_assert_false(qtest_get_irq(qts, TIMER_FIRST_SPI));
    qtest_clock_step(qts, 1);
    g_assert_true(qtest_get_irq(qts, TIMER_FIRST_SPI));

    qtest_writel(qts, CRU_BASE + CRU_CLKGATE15, mask);
    g_assert_cmphex(qtest_readl(qts, timer0 + TIMER_VERSION), ==,
                    TIMER_VERSION_ID);
    g_assert_cmphex(qtest_readl(qts, timer0 + TIMER_STATUS), ==,
                    TIMER_IRQ_PENDING);

    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);

    qtest_add_func("/rk3588/timer-ns/channel-mapping", test_channel_mapping);
    qtest_add_func("/rk3588/timer-ns/oneshot", test_oneshot);
    qtest_add_func("/rk3588/timer-ns/periodic", test_periodic);
    qtest_add_func("/rk3588/timer-ns/irq-mask-clear-reset",
                   test_irq_mask_clear_reset);
    qtest_add_func("/rk3588/timer-ns/64bit-count", test_64bit_count);
    qtest_add_func("/rk3588/timer-ns/zero-load", test_zero_load);
    qtest_add_func("/rk3588/timer-ns/cru-clock-reset", test_cru_clock_reset);
    qtest_add_func("/rk3588/timer-ns/cru-bus-gate", test_cru_timer_bus_gate);

    return g_test_run();
}
