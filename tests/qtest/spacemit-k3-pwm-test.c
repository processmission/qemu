/*
 * QTest testcase for the SpacemiT K3 PWM controllers
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"

#define K3_PWM_CR                    0x00
#define K3_PWM_DCR                   0x04
#define K3_PWM_PCR                   0x08
#define K3_PWM_OUTCNT                0x10

#define K3_PWM_CR_MASK         0x17f
#define K3_PWM_DCR_MASK        0x7ff
#define K3_PWM_PCR_MASK        0x3ff
#define K3_PWM_OUTCNT_MASK           0xffff
#define K3_PWM_PCR_RESET             0x4

#define K3_PWM_NUM                   20

/*
 * The controllers live in two blocks, pwm0-pwm7 and pwm8-pwm19, with a 0x400
 * stride inside each block.  Bases follow the K3 device tree.
 */
static const struct {
    unsigned int num;
    uint64_t base;
} k3_pwm[K3_PWM_NUM] = {
    {  0, UINT64_C(0xd401a000) }, {  1, UINT64_C(0xd401a400) },
    {  2, UINT64_C(0xd401a800) }, {  3, UINT64_C(0xd401ac00) },
    {  4, UINT64_C(0xd401b000) }, {  5, UINT64_C(0xd401b400) },
    {  6, UINT64_C(0xd401b800) }, {  7, UINT64_C(0xd401bc00) },
    {  8, UINT64_C(0xd4020000) }, {  9, UINT64_C(0xd4020400) },
    { 10, UINT64_C(0xd4020800) }, { 11, UINT64_C(0xd4020c00) },
    { 12, UINT64_C(0xd4021000) }, { 13, UINT64_C(0xd4021400) },
    { 14, UINT64_C(0xd4021800) }, { 15, UINT64_C(0xd4021c00) },
    { 16, UINT64_C(0xd4022000) }, { 17, UINT64_C(0xd4022400) },
    { 18, UINT64_C(0xd4022800) }, { 19, UINT64_C(0xd4022c00) },
};

static QTestState *k3_pwm_qtest_init(void)
{
    return qtest_init("-M k3-pico-itx -bios none -display none "
                      "-nodefaults");
}

static void test_pwm_reset_values(void)
{
    QTestState *qts = k3_pwm_qtest_init();
    unsigned int i;

    for (i = 0; i < K3_PWM_NUM; i++) {
        uint64_t base = k3_pwm[i].base;

        g_assert_cmphex(qtest_readl(qts, base + K3_PWM_CR), ==, 0);
        g_assert_cmphex(qtest_readl(qts, base + K3_PWM_DCR), ==, 0);
        g_assert_cmphex(qtest_readl(qts, base + K3_PWM_PCR), ==,
                        K3_PWM_PCR_RESET);
        g_assert_cmphex(qtest_readl(qts, base + K3_PWM_OUTCNT), ==, 0);
    }

    qtest_quit(qts);
}

static void test_pwm_register_masks(void)
{
    QTestState *qts = k3_pwm_qtest_init();
    uint64_t base = k3_pwm[0].base;

    /* Reserved bits must read back as zero. */
    qtest_writel(qts, base + K3_PWM_CR, 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, base + K3_PWM_CR), ==,
                    K3_PWM_CR_MASK);

    qtest_writel(qts, base + K3_PWM_DCR, 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, base + K3_PWM_DCR), ==,
                    K3_PWM_DCR_MASK);

    qtest_writel(qts, base + K3_PWM_PCR, 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, base + K3_PWM_PCR), ==,
                    K3_PWM_PCR_MASK);

    qtest_writel(qts, base + K3_PWM_OUTCNT, 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, base + K3_PWM_OUTCNT), ==,
                    K3_PWM_OUTCNT_MASK);

    /* A working configuration with every defined field set. */
    qtest_writel(qts, base + K3_PWM_CR, 0x17f);
    qtest_writel(qts, base + K3_PWM_DCR, 0x7ff);
    qtest_writel(qts, base + K3_PWM_PCR, 0x3ff);
    qtest_writel(qts, base + K3_PWM_OUTCNT, 0xffff);
    g_assert_cmphex(qtest_readl(qts, base + K3_PWM_CR), ==, 0x17f);
    g_assert_cmphex(qtest_readl(qts, base + K3_PWM_DCR), ==, 0x7ff);
    g_assert_cmphex(qtest_readl(qts, base + K3_PWM_PCR), ==, 0x3ff);
    g_assert_cmphex(qtest_readl(qts, base + K3_PWM_OUTCNT), ==, 0xffff);

    qtest_quit(qts);
}

static void test_pwm_instance_isolation(void)
{
    QTestState *qts = k3_pwm_qtest_init();
    unsigned int i;

    for (i = 0; i < K3_PWM_NUM; i++) {
        qtest_writel(qts, k3_pwm[i].base + K3_PWM_CR, 0x100 | i);
        qtest_writel(qts, k3_pwm[i].base + K3_PWM_DCR, 0x400 | i);
        qtest_writel(qts, k3_pwm[i].base + K3_PWM_PCR, i + 1);
        qtest_writel(qts, k3_pwm[i].base + K3_PWM_OUTCNT, 0x1000 | i);
    }

    for (i = 0; i < K3_PWM_NUM; i++) {
        g_assert_cmphex(qtest_readl(qts, k3_pwm[i].base + K3_PWM_CR), ==,
                        0x100 | i);
        g_assert_cmphex(qtest_readl(qts, k3_pwm[i].base + K3_PWM_DCR), ==,
                        0x400 | i);
        g_assert_cmphex(qtest_readl(qts, k3_pwm[i].base + K3_PWM_PCR), ==,
                        i + 1);
        g_assert_cmphex(qtest_readl(qts, k3_pwm[i].base + K3_PWM_OUTCNT), ==,
                        0x1000 | i);
    }

    qtest_quit(qts);
}

static void test_pwm_undefined_offsets(void)
{
    QTestState *qts = k3_pwm_qtest_init();
    uint64_t base = k3_pwm[0].base;

    qtest_writel(qts, base + K3_PWM_CR, 0x17f);
    qtest_writel(qts, base + K3_PWM_DCR, 0x7ff);
    qtest_writel(qts, base + K3_PWM_PCR, 0x3ff);
    qtest_writel(qts, base + K3_PWM_OUTCNT, 0xffff);

    /*
     * The hole between PWM_PCR and PWM_OUTCNT reads as zero and writes are
     * ignored.
     */
    g_assert_cmphex(qtest_readl(qts, base + 0x0c), ==, 0);
    qtest_writel(qts, base + 0x0c, 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, base + 0x0c), ==, 0);

    /* Defined registers keep their values after the undefined accesses. */
    g_assert_cmphex(qtest_readl(qts, base + K3_PWM_CR), ==, 0x17f);
    g_assert_cmphex(qtest_readl(qts, base + K3_PWM_DCR), ==, 0x7ff);
    g_assert_cmphex(qtest_readl(qts, base + K3_PWM_PCR), ==, 0x3ff);
    g_assert_cmphex(qtest_readl(qts, base + K3_PWM_OUTCNT), ==, 0xffff);

    qtest_quit(qts);
}

static void test_pwm_system_reset(void)
{
    QTestState *qts = k3_pwm_qtest_init();
    uint64_t base = k3_pwm[K3_PWM_NUM - 1].base;

    qtest_writel(qts, base + K3_PWM_CR, 0x17f);
    qtest_writel(qts, base + K3_PWM_DCR, 0x7ff);
    qtest_writel(qts, base + K3_PWM_PCR, 0x3ff);
    qtest_writel(qts, base + K3_PWM_OUTCNT, 0xffff);
    qtest_system_reset(qts);

    g_assert_cmphex(qtest_readl(qts, base + K3_PWM_CR), ==, 0);
    g_assert_cmphex(qtest_readl(qts, base + K3_PWM_DCR), ==, 0);
    g_assert_cmphex(qtest_readl(qts, base + K3_PWM_PCR), ==,
                    K3_PWM_PCR_RESET);
    g_assert_cmphex(qtest_readl(qts, base + K3_PWM_OUTCNT), ==, 0);

    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);

    if (qtest_has_machine("k3-pico-itx")) {
        qtest_add_func("spacemit-k3-pwm/reset-values",
                       test_pwm_reset_values);
        qtest_add_func("spacemit-k3-pwm/register-masks",
                       test_pwm_register_masks);
        qtest_add_func("spacemit-k3-pwm/instance-isolation",
                       test_pwm_instance_isolation);
        qtest_add_func("spacemit-k3-pwm/undefined-offsets",
                       test_pwm_undefined_offsets);
        qtest_add_func("spacemit-k3-pwm/system-reset",
                       test_pwm_system_reset);
    }

    return g_test_run();
}
