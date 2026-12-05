/*
 * QEMU RK3588 IOC and pin multiplexing tests
 *
 * Copyright (c) 2026 Process Mission
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include <glib/gstdio.h>
#include "qemu/bitops.h"
#include "libqtest.h"
#include "migration/migration-qmp.h"

#define ROCK5B_MACHINE_NAME "rock-5b"

#define RK3588_IOC_PMU1_BASE  0xfd5f0000ULL
#define RK3588_IOC_PMU2_BASE  0xfd5f4000ULL
#define RK3588_IOC_BUS_BASE   0xfd5f8000ULL
#define RK3588_IOC_VCCIO1_4_BASE 0xfd5f9000ULL
#define RK3588_IOC_VCCIO3_5_BASE 0xfd5fa000ULL
#define RK3588_IOC_VCCIO2_BASE 0xfd5fb000ULL
#define RK3588_IOC_VCCIO6_BASE 0xfd5fc000ULL
#define RK3588_IOC_EMMC_BASE   0xfd5fd000ULL
#define RK3588_UNIMPLEMENTED_BASE 0xfd8d0000ULL

#define ROCK5B_GPIO0_BASE 0xfd8a0000ULL
#define ROCK5B_GPIO1_BASE 0xfec20000ULL
#define ROCK5B_PWM0_BASE 0xfd8b0000ULL
#define ROCK5B_PWM1_BASE 0xfebd0000ULL
#define ROCK5B_PWM2_BASE 0xfebe0000ULL
#define ROCK5B_PWM3_BASE 0xfebf0000ULL
#define ROCK5B_SPI0_BASE 0xfeb00000ULL
#define ROCK5B_SPI1_BASE 0xfeb10000ULL
#define ROCK5B_SPI3_BASE 0xfeb30000ULL
#define ROCK5B_UART2_BASE 0xfeb50000ULL
#define ROCK5B_UART3_BASE 0xfeb60000ULL
#define ROCK5B_UART4_BASE 0xfeb70000ULL
#define ROCK5B_UART7_BASE 0xfeba0000ULL
#define ROCK5B_I2C0_BASE 0xfd880000ULL
#define ROCK5B_I2C1_BASE 0xfea90000ULL
#define ROCK5B_I2C3_BASE 0xfeab0000ULL
#define ROCK5B_I2C7_BASE 0xfec90000ULL
#define ROCK5B_I2C8_BASE 0xfeca0000ULL

/* 8N1, the reset divisor of 12, and the 24 MHz UART clock. */
#define UART_FRAME_NS 80001

#define GPIO_SWPORT_DR_L  0x00
#define GPIO_SWPORT_DR_H  0x04
#define GPIO_SWPORT_DDR_L 0x08
#define GPIO_SWPORT_DDR_H 0x0c
#define GPIO_EXT_PORT_L   0x70
#define GPIO_EXT_PORT_H   0x74

#define PWM_PERIOD 0x04
#define PWM_DUTY   0x08
#define PWM_CTRL   0x0c

#define PWM_CTRL_MODE_CONTINUOUS (1U << 1)
#define PWM_CTRL_DUTY_POL        BIT(3)
#define PWM_CTRL_PWM_EN          BIT(0)
#define PWM_CHANNELS_PER_CONTROLLER 4

#define I2C_CON_EN               BIT(0)
#define I2C_CON_START            BIT(3)
#define I2C_CON_STOP             BIT(4)

#define SPI_CTRLR0  0x00
#define SPI_SSIENR  0x08
#define SPI_SER     0x0c
#define SPI_BAUDR   0x10
#define SPI_TXDR    0x400
#define SPI_RXDR    0x800

#define PIN_GPIO0_C0 16
#define PIN_GPIO0_B5 13
#define PIN_GPIO0_B6 14
#define PIN_GPIO1_B1 41
#define PIN_GPIO1_B2 42
#define PIN_GPIO3_B5 109

static const uint64_t rk3588_ioc_bases[] = {
    RK3588_IOC_PMU1_BASE,
    RK3588_IOC_PMU2_BASE,
    RK3588_IOC_BUS_BASE,
    RK3588_IOC_VCCIO1_4_BASE,
    RK3588_IOC_VCCIO3_5_BASE,
    RK3588_IOC_VCCIO2_BASE,
    RK3588_IOC_VCCIO6_BASE,
    RK3588_IOC_EMMC_BASE,
};

static const uint64_t rock5b_gpio_bases[] = {
    0xfd8a0000, 0xfec20000, 0xfec30000, 0xfec40000, 0xfec50000,
};

static const uint64_t rock5b_pwm_bases[] = {
    ROCK5B_PWM0_BASE,
    ROCK5B_PWM1_BASE,
    ROCK5B_PWM2_BASE,
    ROCK5B_PWM3_BASE,
};

typedef struct PwmRouteCase {
    uint64_t base;
    uint32_t offset;
    unsigned int pad;
    unsigned int shift;
    unsigned int function;
    unsigned int pwm;
} PwmRouteCase;

static const PwmRouteCase pwm_routes[] = {
    { RK3588_IOC_PMU1_BASE, 0x08, 9, 4, 3, 5 },
    { RK3588_IOC_PMU2_BASE, 0x00, 15, 12, 3, 0 },
    { RK3588_IOC_PMU2_BASE, 0x04, 16, 0, 3, 1 },
    { RK3588_IOC_PMU2_BASE, 0x08, 20, 0, 3, 2 },
    { RK3588_IOC_BUS_BASE, 0x20, 34, 8, 0xb, 0 },
    { RK3588_IOC_BUS_BASE, 0x20, 35, 12, 0xb, 1 },
    { RK3588_IOC_BUS_BASE, 0x2c, 47, 12, 0xb, 13 },
    { RK3588_IOC_BUS_BASE, 0x3c, 63, 12, 0xb, 15 },
    { RK3588_IOC_BUS_BASE, 0x64, 103, 12, 0xb, 8 },
    { RK3588_IOC_BUS_BASE, 0x68, 105, 4, 0xb, 2 },
    { RK3588_IOC_BUS_BASE, 0x68, 106, 8, 0xb, 3 },
    { RK3588_IOC_BUS_BASE, 0x6c, 109, 4, 0xb, 12 },
    { RK3588_IOC_BUS_BASE, 0x6c, 110, 8, 0xb, 13 },
    { RK3588_IOC_BUS_BASE, 0x70, 114, 8, 0xb, 14 },
    { RK3588_IOC_BUS_BASE, 0x70, 115, 12, 0xb, 15 },
    { RK3588_IOC_BUS_BASE, 0x88, 138, 8, 0xb, 14 },
    { RK3588_IOC_BUS_BASE, 0x88, 139, 12, 0xb, 15 },
    { RK3588_IOC_BUS_BASE, 0x94, 148, 0, 0xb, 5 },
    { RK3588_IOC_BUS_BASE, 0x94, 149, 4, 0xb, 6 },
    { RK3588_IOC_BUS_BASE, 0x94, 150, 8, 0xb, 7 },
};

typedef struct HeaderPadCase {
    unsigned int header_pin;
    unsigned int pad;
} HeaderPadCase;

static const HeaderPadCase header_pads[] = {
    { 2, 139 },  { 4, 138 },  { 6, 115 },  { 7, 13 },   { 9, 14 },
    { 10, 113 }, { 11, 109 }, { 12, 111 }, { 14, 112 }, { 15, 100 },
    { 17, 148 }, { 18, 42 },  { 20, 41 },  { 22, 43 },  { 23, 44 },
    { 25, 45 },  { 26, 150 }, { 27, 149 }, { 28, 63 },  { 30, 47 },
    { 31, 114 }, { 32, 103 }, { 34, 110 }, { 35, 105 }, { 36, 0 },
    { 37, 106 }, { 39, 107 },
};

static QTestState *rock5b_pinmux_qtest_start(void)
{
    return qtest_init("-machine " ROCK5B_MACHINE_NAME
                      " -m 256M -serial null -display none");
}

static uint32_t ioc_write16(uint32_t mask, uint32_t value)
{
    return ((mask & 0xffff) << 16) | (value & 0xffff);
}

static void set_mux(QTestState *qts, uint64_t base, uint32_t offset,
                    unsigned int shift, unsigned int value)
{
    uint32_t mask = 0xf << shift;

    qtest_writel(qts, base + offset,
                 ioc_write16(mask, (value & 0xf) << shift));
}

static void gpio_write16_base(QTestState *qts, uint64_t base, uint32_t reg,
                              uint32_t mask, uint32_t value)
{
    qtest_writel(qts, base + reg, ioc_write16(mask, value));
}

static void gpio_write16(QTestState *qts, uint32_t reg, uint32_t mask,
                         uint32_t value)
{
    gpio_write16_base(qts, ROCK5B_GPIO0_BASE, reg, mask, value);
}

static void pwm_enable_fan(QTestState *qts, uint64_t base,
                           unsigned int channel)
{
    uint64_t channel_base = base + channel * 0x10;
    uint32_t ctrl = PWM_CTRL_MODE_CONTINUOUS | PWM_CTRL_DUTY_POL;

    qtest_writel(qts, channel_base + PWM_PERIOD, 1200);
    qtest_writel(qts, channel_base + PWM_DUTY, 600);
    qtest_writel(qts, channel_base + PWM_CTRL, ctrl);
    qtest_writel(qts, channel_base + PWM_CTRL, ctrl | PWM_CTRL_PWM_EN);
}

static void set_uart2_secondary(QTestState *qts)
{
    set_mux(qts, RK3588_IOC_BUS_BASE, 0x0c, 4, 10);
    set_mux(qts, RK3588_IOC_BUS_BASE, 0x0c, 8, 10);
}

static void set_uart2_m0(QTestState *qts)
{
    set_mux(qts, RK3588_IOC_PMU2_BASE, 0x00, 4, 8);
    set_mux(qts, RK3588_IOC_PMU2_BASE, 0x00, 8, 8);
    set_uart2_secondary(qts);
}

static void set_spi0_m2(QTestState *qts)
{
    set_mux(qts, RK3588_IOC_BUS_BASE, 0x28, 4, 8);
    set_mux(qts, RK3588_IOC_BUS_BASE, 0x28, 8, 8);
    set_mux(qts, RK3588_IOC_BUS_BASE, 0x28, 12, 8);
    set_mux(qts, RK3588_IOC_BUS_BASE, 0x2c, 0, 8);
    set_mux(qts, RK3588_IOC_BUS_BASE, 0x2c, 4, 8);
}

static void set_spi1_m1(QTestState *qts)
{
    set_mux(qts, RK3588_IOC_BUS_BASE, 0x6c, 12, 8);
    set_mux(qts, RK3588_IOC_BUS_BASE, 0x70, 0, 8);
    set_mux(qts, RK3588_IOC_BUS_BASE, 0x70, 4, 8);
    set_mux(qts, RK3588_IOC_BUS_BASE, 0x70, 8, 8);
    set_mux(qts, RK3588_IOC_BUS_BASE, 0x70, 12, 8);
}

static void set_spi3_m0(QTestState *qts)
{
    set_mux(qts, RK3588_IOC_BUS_BASE, 0x90, 8, 8);
    set_mux(qts, RK3588_IOC_BUS_BASE, 0x90, 12, 8);
    set_mux(qts, RK3588_IOC_BUS_BASE, 0x94, 0, 8);
    set_mux(qts, RK3588_IOC_BUS_BASE, 0x94, 4, 8);
    set_mux(qts, RK3588_IOC_BUS_BASE, 0x94, 8, 8);
}

typedef struct SpiRouteCase {
    uint64_t base;
    unsigned int spi;
    unsigned int sclk_pad;
    unsigned int mosi_pad;
    unsigned int miso_pin;
    unsigned int cs0_pad;
    unsigned int cs1_pad;
    void (*configure)(QTestState *qts);
} SpiRouteCase;

static const SpiRouteCase spi_routes[] = {
    { ROCK5B_SPI0_BASE, 0, 43, 42, 20, 44, 45, set_spi0_m2 },
    { ROCK5B_SPI1_BASE, 1, 113, 111, 14, 114, 115, set_spi1_m1 },
    { ROCK5B_SPI3_BASE, 3, 150, 149, 17, 146, 147, set_spi3_m0 },
};

static void set_uart4_m2(QTestState *qts)
{
    set_mux(qts, RK3588_IOC_BUS_BASE, 0x28, 8, 10);
    set_mux(qts, RK3588_IOC_BUS_BASE, 0x28, 12, 10);
}

static void set_uart2_m2(QTestState *qts)
{
    set_mux(qts, RK3588_IOC_BUS_BASE, 0x68, 4, 10);
    set_mux(qts, RK3588_IOC_BUS_BASE, 0x68, 8, 10);
}

static void set_uart3_m1(QTestState *qts)
{
    set_mux(qts, RK3588_IOC_BUS_BASE, 0x6c, 4, 10);
    set_mux(qts, RK3588_IOC_BUS_BASE, 0x6c, 8, 10);
}

static void set_uart7_m1(QTestState *qts)
{
    set_mux(qts, RK3588_IOC_BUS_BASE, 0x70, 0, 10);
    set_mux(qts, RK3588_IOC_BUS_BASE, 0x70, 4, 10);
}

typedef struct UartRouteCase {
    uint64_t base;
    unsigned int uart;
    unsigned int tx_pad;
    unsigned int rx_header_pin;
    void (*configure)(QTestState *qts);
} UartRouteCase;

static const UartRouteCase uart_routes[] = {
    { ROCK5B_UART2_BASE, 2, 13, 9, set_uart2_m0 },
    { ROCK5B_UART2_BASE, 2, 105, 37, set_uart2_m2 },
    { ROCK5B_UART3_BASE, 3, 109, 34, set_uart3_m1 },
    { ROCK5B_UART4_BASE, 4, 43, 18, set_uart4_m2 },
    { ROCK5B_UART7_BASE, 7, 112, 10, set_uart7_m1 },
};

static void set_i2c0_m1(QTestState *qts)
{
    set_mux(qts, RK3588_IOC_BUS_BASE, 0x94, 4, 9);
    set_mux(qts, RK3588_IOC_BUS_BASE, 0x94, 8, 9);
}

static void set_i2c1_m0(QTestState *qts)
{
    set_mux(qts, RK3588_IOC_PMU2_BASE, 0x00, 4, 8);
    set_mux(qts, RK3588_IOC_PMU2_BASE, 0x00, 8, 8);
    set_mux(qts, RK3588_IOC_BUS_BASE, 0x0c, 4, 9);
    set_mux(qts, RK3588_IOC_BUS_BASE, 0x0c, 8, 9);
}

static void set_i2c3_m1(QTestState *qts)
{
    set_mux(qts, RK3588_IOC_BUS_BASE, 0x6c, 12, 9);
    set_mux(qts, RK3588_IOC_BUS_BASE, 0x70, 0, 9);
}

static void set_i2c7_m3(QTestState *qts)
{
    set_mux(qts, RK3588_IOC_BUS_BASE, 0x88, 8, 9);
    set_mux(qts, RK3588_IOC_BUS_BASE, 0x88, 12, 9);
}

static void set_i2c8_m4(QTestState *qts)
{
    set_mux(qts, RK3588_IOC_BUS_BASE, 0x70, 8, 9);
    set_mux(qts, RK3588_IOC_BUS_BASE, 0x70, 12, 9);
}

typedef struct I2CRouteCase {
    uint64_t base;
    unsigned int scl_pin;
    unsigned int sda_pin;
    void (*configure)(QTestState *qts);
} I2CRouteCase;

static const I2CRouteCase i2c_routes[] = {
    { ROCK5B_I2C0_BASE, 27, 26, set_i2c0_m1 },
    { ROCK5B_I2C1_BASE, 7, 9, set_i2c1_m0 },
    { ROCK5B_I2C3_BASE, 12, 14, set_i2c3_m1 },
    { ROCK5B_I2C7_BASE, 4, 2, set_i2c7_m3 },
    { ROCK5B_I2C8_BASE, 31, 6, set_i2c8_m4 },
};

static void assert_i2c_idle(QTestState *qts, int scl_pin, int sda_pin)
{
    qtest_set_irq_in(qts, "/machine/pinmux", "header-in", scl_pin, 0);
    qtest_set_irq_in(qts, "/machine/pinmux", "header-in", scl_pin, -1);
    qtest_set_irq_in(qts, "/machine/pinmux", "header-in", sda_pin, 0);
    qtest_set_irq_in(qts, "/machine/pinmux", "header-in", sda_pin, -1);
    g_assert_true(qtest_get_irq(qts, scl_pin));
    g_assert_true(qtest_get_irq(qts, sda_pin));
}

static void assert_qom_child(QTestState *qts, const char *parent,
                             const char *name, const char *type)
{
    g_autofree char *expected_type = g_strdup_printf("child<%s>", type);
    QDict *response;
    QList *properties;
    QListEntry *entry;

    response = qtest_qmp(qts,
                         "{ 'execute': 'qom-list',"
                         "  'arguments': { 'path': %s } }", parent);
    g_assert_false(qdict_haskey(response, "error"));
    properties = qdict_get_qlist(response, "return");
    QLIST_FOREACH_ENTRY(properties, entry) {
        QDict *property = qobject_to(QDict, qlist_entry_obj(entry));

        if (!g_strcmp0(qdict_get_str(property, "name"), name)) {
            g_assert_cmpstr(qdict_get_str(property, "type"), ==,
                            expected_type);
            qobject_unref(response);
            return;
        }
    }

    qobject_unref(response);
    g_error("QOM child '%s' not found below '%s'", name, parent);
}

static void test_ioc_windows_and_reset(void)
{
    g_autofree gchar *log_path = NULL;
    g_autofree gchar *log = NULL;
    GError *error = NULL;
    QTestState *qts;
    int fd;

    fd = g_file_open_tmp("rk3588-pinmux-unimp-XXXXXX", &log_path, &error);
    g_assert_no_error(error);
    g_assert_cmpint(fd, >=, 0);
    g_assert_cmpint(close(fd), ==, 0);

    qts = qtest_initf("-machine " ROCK5B_MACHINE_NAME
                      " -m 256M -serial null -display none"
                      " -d unimp -D %s", log_path);

    assert_qom_child(qts, "/machine/soc", "pinmux", "rk3588-ioc");
    g_assert_cmphex(qtest_readl(qts, RK3588_IOC_PMU1_BASE), ==, 0x20);
    g_assert_cmphex(qtest_readl(qts, RK3588_IOC_PMU1_BASE + 0x20), ==,
                    0xc751);
    g_assert_cmphex(qtest_readl(qts, RK3588_IOC_PMU2_BASE + 0x2c), ==,
                    0x7d55);
    g_assert_cmphex(qtest_readl(qts, RK3588_IOC_PMU2_BASE + 0x38), ==,
                    0xff);
    g_assert_cmphex(qtest_readl(qts, RK3588_IOC_BUS_BASE + 0x98), ==,
                    0x5500);
    g_assert_cmphex(qtest_readl(qts, RK3588_IOC_VCCIO1_4_BASE + 0x20), ==,
                    0x6666);
    g_assert_cmphex(qtest_readl(qts, RK3588_IOC_VCCIO1_4_BASE + 0x110), ==,
                    0xd555);
    g_assert_cmphex(qtest_readl(qts, RK3588_IOC_VCCIO3_5_BASE + 0x44), ==,
                    0x1100);
    g_assert_cmphex(qtest_readl(qts, RK3588_IOC_VCCIO3_5_BASE + 0x120), ==,
                    0xf000);
    g_assert_cmphex(qtest_readl(qts, RK3588_IOC_VCCIO6_BASE + 0x80), ==,
                    0x6666);
    g_assert_cmphex(qtest_readl(qts, RK3588_IOC_VCCIO6_BASE + 0x144), ==,
                    0xd7fd);
    g_assert_cmphex(qtest_readl(qts, RK3588_IOC_VCCIO2_BASE + 0x98), ==,
                    0x6666);
    g_assert_cmphex(qtest_readl(qts, RK3588_IOC_VCCIO2_BASE + 0x14c), ==,
                    0x7ff);
    g_assert_cmphex(qtest_readl(qts, RK3588_IOC_EMMC_BASE + 0x120), ==,
                    0x57);
    g_assert_cmphex(qtest_readl(qts, RK3588_IOC_EMMC_BASE + 0x12c), ==,
                    0xffff);

    for (unsigned int i = 0; i < ARRAY_SIZE(rk3588_ioc_bases); i++) {
        (void)qtest_readl(qts, rk3588_ioc_bases[i] + 0xffc);
    }
    (void)qtest_readl(qts, RK3588_UNIMPLEMENTED_BASE);
    qtest_quit(qts);

    g_assert_true(g_file_get_contents(log_path, &log, NULL, NULL));
    g_assert_nonnull(strstr(log, "rk3588.pmu: unimplemented device"));
    g_assert_null(strstr(log, "rk3588.pmu1-ioc: unimplemented device"));
    g_assert_null(strstr(log, "rk3588.pmu2-ioc: unimplemented device"));
    g_assert_null(strstr(log, "rk3588.bus-ioc: unimplemented device"));
    g_assert_cmpint(g_unlink(log_path), ==, 0);
}

static void test_ioc_hiword_and_system_reset(void)
{
    QTestState *qts = rock5b_pinmux_qtest_start();

    qtest_writel(qts, RK3588_IOC_PMU2_BASE + 0x18,
                 ioc_write16(0xf, 5));
    g_assert_cmphex(qtest_readl(qts, RK3588_IOC_PMU2_BASE + 0x18), ==,
                    0x6665);

    /* A zero HIWORD is not a full-register write and must have no effect. */
    qtest_writel(qts, RK3588_IOC_PMU2_BASE + 0x18, 0);
    g_assert_cmphex(qtest_readl(qts, RK3588_IOC_PMU2_BASE + 0x18), ==,
                    0x6665);

    qtest_writel(qts, RK3588_IOC_BUS_BASE + 0x98,
                 ioc_write16(0x5500, 0));
    g_assert_cmphex(qtest_readl(qts, RK3588_IOC_BUS_BASE + 0x98), ==, 0);

    /*
     * ROCK 5B I2C1 supplies a pull-up on header pin 8 (GPIO0_B5).  It is an
     * external board input and must survive a warm reset independently of the
     * IOC's reset pull configuration.
     */
    g_assert_true(qtest_readl(qts, ROCK5B_GPIO0_BASE + GPIO_EXT_PORT_L) &
                  BIT(PIN_GPIO0_B5));
    qtest_system_reset(qts);
    g_assert_cmphex(qtest_readl(qts, RK3588_IOC_PMU1_BASE), ==, 0x20);
    g_assert_cmphex(qtest_readl(qts, RK3588_IOC_PMU2_BASE + 0x18), ==,
                    0x6666);
    g_assert_cmphex(qtest_readl(qts, RK3588_IOC_BUS_BASE + 0x98), ==,
                    0x5500);
    g_assert_true(qtest_readl(qts, ROCK5B_GPIO0_BASE + GPIO_EXT_PORT_L) &
                  BIT(PIN_GPIO0_B5));

    /* A connected external driver must also survive a warm reset. */
    qtest_set_irq_in(qts, "/machine/pinmux", "header-in", 7, 0);
    g_assert_false(qtest_readl(qts, ROCK5B_GPIO0_BASE + GPIO_EXT_PORT_L) &
                   BIT(PIN_GPIO0_B5));
    qtest_system_reset(qts);
    g_assert_false(qtest_readl(qts, ROCK5B_GPIO0_BASE + GPIO_EXT_PORT_L) &
                   BIT(PIN_GPIO0_B5));
    qtest_set_irq_in(qts, "/machine/pinmux", "header-in", 7, -1);
    g_assert_true(qtest_readl(qts, ROCK5B_GPIO0_BASE + GPIO_EXT_PORT_L) &
                  BIT(PIN_GPIO0_B5));

    qtest_quit(qts);
}

static void test_ioc_field_masks(void)
{
    QTestState *qts = rock5b_pinmux_qtest_start();

    /* GPIO1B IE has eight writable low bits; the upper byte is reserved. */
    qtest_writel(qts, RK3588_IOC_VCCIO1_4_BASE + 0x184, UINT32_MAX);
    g_assert_cmphex(qtest_readl(qts, RK3588_IOC_VCCIO1_4_BASE + 0x184),
                    ==, 0xff);

    /* GPIO1B0-B3 use 3-bit drive fields separated by reserved bits. */
    qtest_writel(qts, RK3588_IOC_VCCIO1_4_BASE + 0x28, UINT32_MAX);
    g_assert_cmphex(qtest_readl(qts, RK3588_IOC_VCCIO1_4_BASE + 0x28),
                    ==, 0x7777);

    qtest_writel(qts, RK3588_IOC_VCCIO1_4_BASE + 0x210, UINT32_MAX);
    g_assert_cmphex(qtest_readl(qts, RK3588_IOC_VCCIO1_4_BASE + 0x210),
                    ==, 0xff);

    /*
     * GPIO0 secondary selectors and reserved pad slots are also narrowed to
     * their TRM fields.  GPIO0B4, GPIO0C1-C3 and GPIO4C7 are reserved.
     */
    qtest_writel(qts, RK3588_IOC_PMU2_BASE, UINT32_MAX);
    g_assert_cmphex(qtest_readl(qts, RK3588_IOC_PMU2_BASE), ==, 0xfff0);
    qtest_writel(qts, RK3588_IOC_PMU1_BASE + 0x38, UINT32_MAX);
    g_assert_cmphex(qtest_readl(qts, RK3588_IOC_PMU1_BASE + 0x38),
                    ==, 0xff);
    qtest_writel(qts, RK3588_IOC_PMU2_BASE + 0x4c, UINT32_MAX);
    g_assert_cmphex(qtest_readl(qts, RK3588_IOC_PMU2_BASE + 0x4c),
                    ==, 0xe0);
    qtest_writel(qts, RK3588_IOC_VCCIO1_4_BASE + 0x280, UINT32_MAX);
    g_assert_cmphex(qtest_readl(qts, RK3588_IOC_VCCIO1_4_BASE + 0x280),
                    ==, 0x3);
    qtest_writel(qts, RK3588_IOC_BUS_BASE + 0x10, UINT32_MAX);
    g_assert_cmphex(qtest_readl(qts, RK3588_IOC_BUS_BASE + 0x10), ==, 0xf);
    /*
     * GPIO0_D6/D7 have no BUS_IOC secondary-selector fields; only D4/D5
     * contribute to this register's writable mask.
     */
    qtest_writel(qts, RK3588_IOC_BUS_BASE + 0x1c, UINT32_MAX);
    g_assert_cmphex(qtest_readl(qts, RK3588_IOC_BUS_BASE + 0x1c), ==, 0xff);
    qtest_writel(qts, RK3588_IOC_BUS_BASE + 0x94, UINT32_MAX);
    g_assert_cmphex(qtest_readl(qts, RK3588_IOC_BUS_BASE + 0x94), ==, 0xfff);

    /*
     * A nonzero HIWORD that selects no valid field must not fall back to a
     * full low-word write.
     */
    qtest_writel(qts, RK3588_IOC_PMU2_BASE + 0x4c,
                 ioc_write16(0xe0, 0xe0));
    g_assert_cmphex(qtest_readl(qts, RK3588_IOC_PMU2_BASE + 0x4c),
                    ==, 0xe0);
    qtest_writel(qts, RK3588_IOC_PMU2_BASE + 0x4c, 0xff000000);
    g_assert_cmphex(qtest_readl(qts, RK3588_IOC_PMU2_BASE + 0x4c),
                    ==, 0xe0);

    /* XIN_CON uses ordinary writes and masks its reserved bits. */
    qtest_writel(qts, RK3588_IOC_PMU1_BASE + 0x40, 0x9);
    g_assert_cmphex(qtest_readl(qts, RK3588_IOC_PMU1_BASE + 0x40), ==, 0x9);
    qtest_writel(qts, RK3588_IOC_PMU1_BASE + 0x40, 0xf);
    g_assert_cmphex(qtest_readl(qts, RK3588_IOC_PMU1_BASE + 0x40), ==, 0xd);

    /* Registers without modeled writable fields remain read-only. */
    qtest_writel(qts, RK3588_IOC_PMU1_BASE + 0xffc, UINT32_MAX);
    g_assert_cmphex(qtest_readl(qts, RK3588_IOC_PMU1_BASE + 0xffc), ==, 0);

    qtest_quit(qts);
}

static void test_gpio_pull(void)
{
    QTestState *qts = rock5b_pinmux_qtest_start();
    uint32_t bit = BIT(0);
    uint32_t mask = 3;
    uint32_t field = 3;

    /* GPIO0_A0 is undriven, so the weak pull determines the input value. */
    qtest_writel(qts, RK3588_IOC_PMU1_BASE + 0x20,
                 ioc_write16(mask, field));
    g_assert_cmphex(qtest_readl(qts, RK3588_IOC_PMU1_BASE + 0x20),
                    ==, 0xc753);
    g_assert_true(qtest_readl(qts, ROCK5B_GPIO0_BASE + GPIO_EXT_PORT_L) &
                  bit);

    field = 1;
    qtest_writel(qts, RK3588_IOC_PMU1_BASE + 0x20,
                 ioc_write16(mask, field));
    g_assert_cmphex(qtest_readl(qts, RK3588_IOC_PMU1_BASE + 0x20),
                    ==, 0xc751);
    g_assert_false(qtest_readl(qts, ROCK5B_GPIO0_BASE + GPIO_EXT_PORT_L) &
                   bit);

    /* A driven external level overrides the weak pull. */
    qtest_set_irq_in(qts, "/machine/pinmux", "header-in", 36, 1);
    g_assert_true(qtest_readl(qts, ROCK5B_GPIO0_BASE + GPIO_EXT_PORT_L) &
                  bit);
    field = 3;
    qtest_writel(qts, RK3588_IOC_PMU1_BASE + 0x20,
                 ioc_write16(mask, field));
    qtest_set_irq_in(qts, "/machine/pinmux", "header-in", 36, 0);
    g_assert_false(qtest_readl(qts, ROCK5B_GPIO0_BASE + GPIO_EXT_PORT_L) &
                   bit);

    /* Releasing the external line restores the IOC pull-up. */
    qtest_set_irq_in(qts, "/machine/pinmux", "header-in", 36, -1);
    g_assert_true(qtest_readl(qts, ROCK5B_GPIO0_BASE + GPIO_EXT_PORT_L) &
                  bit);

    qtest_quit(qts);
}

static void test_pdis(void)
{
    QTestState *qts = rock5b_pinmux_qtest_start();
    uint32_t pin = 0;

    qtest_irq_intercept_out_named(qts, "/machine/soc/pinmux", "gpio-in");

    qtest_writel(qts, RK3588_IOC_PMU1_BASE + 0x20,
                 ioc_write16(3, 1));
    g_assert_false(qtest_get_irq(qts, pin));
    qtest_writel(qts, RK3588_IOC_PMU1_BASE + 0x20,
                 ioc_write16(3, 3));
    g_assert_true(qtest_get_irq(qts, pin));

    gpio_write16(qts, GPIO_SWPORT_DDR_L, BIT(pin), BIT(pin));
    g_assert_true(qtest_get_irq(qts, pin));

    /* PDIS suppresses the enabled pin's internal pull. */
    qtest_writel(qts, RK3588_IOC_PMU1_BASE + 0x38,
                 ioc_write16(BIT(pin), BIT(pin)));
    g_assert_false(qtest_get_irq(qts, pin));

    gpio_write16(qts, GPIO_SWPORT_DDR_L, BIT(pin), 0);
    g_assert_true(qtest_get_irq(qts, pin));

    /* GPIO1_A0 uses the shared VCCIO1_4 PDIS field. */
    qtest_writel(qts, RK3588_IOC_VCCIO1_4_BASE + 0x110,
                 ioc_write16(3, 3));
    g_assert_true(qtest_get_irq(qts, 32));
    gpio_write16_base(qts, ROCK5B_GPIO1_BASE, GPIO_SWPORT_DDR_L,
                      BIT(0), BIT(0));
    g_assert_true(qtest_get_irq(qts, 32));
    qtest_writel(qts, RK3588_IOC_VCCIO1_4_BASE + 0x280,
                 ioc_write16(BIT(1), BIT(1)));
    g_assert_false(qtest_get_irq(qts, 32));
    gpio_write16_base(qts, ROCK5B_GPIO1_BASE, GPIO_SWPORT_DDR_L,
                      BIT(0), 0);
    g_assert_true(qtest_get_irq(qts, 32));

    qtest_quit(qts);
}

static void test_reserved_codes(void)
{
    g_autofree gchar *log_path = NULL;
    g_autofree gchar *log = NULL;
    GError *error = NULL;
    QTestState *qts;
    int fd;

    fd = g_file_open_tmp("rk3588-pinmux-field-XXXXXX", &log_path, &error);
    g_assert_no_error(error);
    g_assert_cmpint(fd, >=, 0);
    g_assert_cmpint(close(fd), ==, 0);

    qts = qtest_initf("-machine " ROCK5B_MACHINE_NAME
                      " -m 256M -serial null -display none"
                      " -d guest_errors -D %s", log_path);

    qtest_writel(qts, RK3588_IOC_VCCIO1_4_BASE + 0x28,
                 ioc_write16(7, 3));
    qtest_quit(qts);

    g_assert_true(g_file_get_contents(log_path, &log, NULL, NULL));
    g_assert_nonnull(strstr(log, "reserved drive code"));
    g_assert_null(strstr(log, "reserved pull code"));
    g_assert_cmpint(g_unlink(log_path), ==, 0);
}

static void test_gpio_pinmux(void)
{
    QTestState *qts = rock5b_pinmux_qtest_start();
    uint32_t bit = BIT(PIN_GPIO0_C0 % 16);

    qtest_irq_intercept_out_named(qts, "/machine/soc/pinmux", "pin-out");

    /* GPIO0_C0 resets to GPIO.  Its external input reaches GPIO0. */
    gpio_write16(qts, GPIO_SWPORT_DDR_H, bit, 0);
    qtest_set_irq_in(qts, "/machine/soc/pinmux", "pin-in",
                     PIN_GPIO0_C0, 1);
    g_assert_true(qtest_readl(qts, ROCK5B_GPIO0_BASE + GPIO_EXT_PORT_H) &
                  bit);

    /* Select PWM1_M0 and prove the external input no longer reaches GPIO. */
    set_mux(qts, RK3588_IOC_PMU2_BASE, 0x04, 0, 3);
    qtest_set_irq_in(qts, "/machine/soc/pinmux", "pin-in",
                     PIN_GPIO0_C0, 0);
    g_assert_true(qtest_readl(qts, ROCK5B_GPIO0_BASE + GPIO_EXT_PORT_H) &
                  bit);

    /* Returning to GPIO exposes the current pad input again. */
    set_mux(qts, RK3588_IOC_PMU2_BASE, 0x04, 0, 0);
    g_assert_false(qtest_readl(qts, ROCK5B_GPIO0_BASE + GPIO_EXT_PORT_H) &
                   bit);

    /* Configure the pad as a GPIO output in both directions. */
    gpio_write16(qts, GPIO_SWPORT_DDR_H, bit, bit);
    gpio_write16(qts, GPIO_SWPORT_DR_H, bit, bit);
    g_assert_true(qtest_get_irq(qts, PIN_GPIO0_C0));
    gpio_write16(qts, GPIO_SWPORT_DR_H, bit, 0);
    g_assert_false(qtest_get_irq(qts, PIN_GPIO0_C0));

    qtest_quit(qts);
}

static void test_gpio0_bus_secondary_mux(void)
{
    QTestState *qts = rock5b_pinmux_qtest_start();
    uint32_t bit = BIT(PIN_GPIO0_B5);

    qtest_irq_intercept_out_named(qts, "/machine/soc/pinmux", "pin-out");

    gpio_write16(qts, GPIO_SWPORT_DDR_L, bit, bit);
    gpio_write16(qts, GPIO_SWPORT_DR_L, bit, bit);
    g_assert_true(qtest_readl(qts, ROCK5B_GPIO0_BASE + GPIO_EXT_PORT_L) &
                  bit);
    g_assert_cmphex(qtest_readl(qts, RK3588_IOC_PMU2_BASE), ==, 0);
    g_assert_true(qtest_get_irq(qts, PIN_GPIO0_B5));

    /*
     * A secondary selector value is meaningful only after the PMU2 selector
     * selects BUS_IOC.  A direct PMU2 value of 10 must not alias UART2_TX.
     */
    set_uart2_secondary(qts);
    g_assert_true(qtest_get_irq(qts, PIN_GPIO0_B5));
    set_mux(qts, RK3588_IOC_PMU2_BASE, 0x00, 4, 10);
    g_assert_false(qtest_get_irq(qts, PIN_GPIO0_B5));

    set_mux(qts, RK3588_IOC_PMU2_BASE, 0x00, 4, 8);
    g_assert_true(qtest_get_irq(qts, PIN_GPIO0_B5));

    /* BUS_IOC value zero is not a GPIO selection. */
    set_mux(qts, RK3588_IOC_BUS_BASE, 0x0c, 4, 0);
    g_assert_false(qtest_get_irq(qts, PIN_GPIO0_B5));

    /* Only a direct primary zero returns the pad to GPIO. */
    set_mux(qts, RK3588_IOC_PMU2_BASE, 0x00, 4, 0);
    g_assert_true(qtest_get_irq(qts, PIN_GPIO0_B5));

    qtest_quit(qts);
}

static void test_fan_pwm_pinmux(void)
{
    QTestState *qts = rock5b_pinmux_qtest_start();
    uint32_t bit = BIT(PIN_GPIO0_C0 % 16);

    qtest_irq_intercept_out_named(qts, "/machine/pinmux", "fan-out");

    gpio_write16(qts, GPIO_SWPORT_DDR_H, bit, bit);
    gpio_write16(qts, GPIO_SWPORT_DR_H, bit, 0);
    set_mux(qts, RK3588_IOC_PMU2_BASE, 0x04, 0, 3);
    g_assert_cmphex(qtest_readl(qts, RK3588_IOC_PMU2_BASE + 0x04), ==, 3);

    pwm_enable_fan(qts, ROCK5B_PWM0_BASE, 1);
    g_assert_true(qtest_get_irq(qts, 0));

    /* GPIO output changes are isolated after PWM1_M0 is selected. */
    gpio_write16(qts, GPIO_SWPORT_DR_H, bit, bit);
    g_assert_true(qtest_get_irq(qts, 0));
    qtest_clock_step(qts, 25000);
    g_assert_false(qtest_get_irq(qts, 0));

    set_mux(qts, RK3588_IOC_PMU2_BASE, 0x04, 0, 0);
    g_assert_true(qtest_get_irq(qts, 0));
    set_mux(qts, RK3588_IOC_PMU2_BASE, 0x04, 0, 3);
    g_assert_false(qtest_get_irq(qts, 0));
    qtest_clock_step(qts, 25000);
    g_assert_true(qtest_get_irq(qts, 0));

    qtest_quit(qts);
}

static void test_board_header_gpio(void)
{
    QTestState *qts = rock5b_pinmux_qtest_start();
    uint32_t bit = BIT(PIN_GPIO0_B5 % 16);
    uint32_t pin37_bit = BIT(0);

    assert_qom_child(qts, "/machine", "pinmux", "rock-5b-pinmux");
    qtest_irq_intercept_out_named(qts, "/machine/pinmux", "header-out");

    /* GPIO0_B5 is physical header pin 8. */
    gpio_write16(qts, GPIO_SWPORT_DDR_L, bit, bit);
    gpio_write16(qts, GPIO_SWPORT_DR_L, bit, bit);
    g_assert_true(qtest_get_irq(qts, 7));

    gpio_write16(qts, GPIO_SWPORT_DDR_L, bit, 0);
    qtest_set_irq_in(qts, "/machine/pinmux", "header-in", 7, 1);
    g_assert_true(qtest_readl(qts, ROCK5B_GPIO0_BASE + GPIO_EXT_PORT_L) &
                  bit);
    qtest_writel(qts, RK3588_IOC_PMU2_BASE + 0x34,
                 ioc_write16(BIT(5), 0));
    g_assert_false(qtest_readl(qts, ROCK5B_GPIO0_BASE + GPIO_EXT_PORT_L) &
                   bit);
    qtest_writel(qts, RK3588_IOC_PMU2_BASE + 0x34,
                 ioc_write16(BIT(5), BIT(5)));
    g_assert_true(qtest_readl(qts, ROCK5B_GPIO0_BASE + GPIO_EXT_PORT_L) &
                  bit);

    /*
     * GPIO0_A0 is physical pin 37.  Power, ground and the SAR ADC position
     * must not alias pad 0 through the zero-filled mapping table.
     */
    gpio_write16(qts, GPIO_SWPORT_DDR_L, pin37_bit, pin37_bit);
    gpio_write16(qts, GPIO_SWPORT_DR_L, pin37_bit, pin37_bit);
    g_assert_true(qtest_get_irq(qts, 36));
    g_assert_false(qtest_get_irq(qts, 0));
    g_assert_false(qtest_get_irq(qts, 38));

    gpio_write16(qts, GPIO_SWPORT_DR_L, pin37_bit, 0);
    gpio_write16(qts, GPIO_SWPORT_DDR_L, pin37_bit, 0);
    g_assert_false(qtest_readl(qts, ROCK5B_GPIO0_BASE + GPIO_EXT_PORT_L) &
                   pin37_bit);
    qtest_set_irq_in(qts, "/machine/pinmux", "header-in", 0, 1);
    g_assert_false(qtest_readl(qts, ROCK5B_GPIO0_BASE + GPIO_EXT_PORT_L) &
                   pin37_bit);

    qtest_quit(qts);
}

static void test_board_header_map(void)
{
    QTestState *qts = rock5b_pinmux_qtest_start();

    qtest_irq_intercept_out_named(qts, "/machine/pinmux", "header-out");

    for (unsigned int i = 0; i < ARRAY_SIZE(header_pads); i++) {
        const HeaderPadCase *entry = &header_pads[i];
        unsigned int bank = entry->pad / 32;
        unsigned int pin = entry->pad % 32;
        uint32_t ddr_reg = pin < 16 ? GPIO_SWPORT_DDR_L : GPIO_SWPORT_DDR_H;
        uint32_t dr_reg = pin < 16 ? GPIO_SWPORT_DR_L : GPIO_SWPORT_DR_H;
        uint32_t mask = BIT(pin % 16);

        gpio_write16_base(qts, rock5b_gpio_bases[bank], ddr_reg, mask, mask);
        gpio_write16_base(qts, rock5b_gpio_bases[bank], dr_reg, mask, mask);
        g_assert_true(qtest_get_irq(qts, entry->header_pin));
        gpio_write16_base(qts, rock5b_gpio_bases[bank], dr_reg, mask, 0);
        g_assert_false(qtest_get_irq(qts, entry->header_pin));
        gpio_write16_base(qts, rock5b_gpio_bases[bank], ddr_reg, mask, 0);
    }

    qtest_quit(qts);
}

static void test_gpio_output_enable(void)
{
    QTestState *qts = rock5b_pinmux_qtest_start();

    qtest_irq_intercept_out_named(qts, "/machine/soc/gpio0", "gpio-oe");

    gpio_write16(qts, GPIO_SWPORT_DDR_L, BIT(5), BIT(5));
    g_assert_true(qtest_get_irq(qts, 5));
    gpio_write16(qts, GPIO_SWPORT_DDR_L, BIT(5), 0);
    g_assert_false(qtest_get_irq(qts, 5));

    qtest_quit(qts);
}

static void test_header_output_enable(void)
{
    QTestState *qts = rock5b_pinmux_qtest_start();

    qtest_irq_intercept_out_named(qts, "/machine/pinmux", "header-oe");

    gpio_write16(qts, GPIO_SWPORT_DDR_L, BIT(14), BIT(14));
    g_assert_true(qtest_get_irq(qts, 9));
    set_uart2_m0(qts);
    g_assert_true(qtest_get_irq(qts, 7));
    g_assert_false(qtest_get_irq(qts, 9));

    qtest_writel(qts, ROCK5B_GPIO1_BASE + GPIO_SWPORT_DDR_L,
                 ioc_write16(BIT(9), BIT(9)));
    g_assert_true(qtest_get_irq(qts, 20));
    set_spi0_m2(qts);
    g_assert_false(qtest_get_irq(qts, 9));
    g_assert_true(qtest_get_irq(qts, 18));
    g_assert_false(qtest_get_irq(qts, 20));
    g_assert_true(qtest_get_irq(qts, 22));
    g_assert_true(qtest_get_irq(qts, 23));

    set_i2c1_m0(qts);
    g_assert_false(qtest_get_irq(qts, 7));
    g_assert_false(qtest_get_irq(qts, 9));

    qtest_writel(qts, ROCK5B_I2C1_BASE, I2C_CON_EN | I2C_CON_START);
    g_assert_false(qtest_get_irq(qts, 7));
    g_assert_true(qtest_get_irq(qts, 9));

    qtest_quit(qts);
}

static void test_fan_output_enable(void)
{
    QTestState *qts = rock5b_pinmux_qtest_start();

    qtest_irq_intercept_out_named(qts, "/machine/pinmux", "fan-oe");
    set_mux(qts, RK3588_IOC_PMU2_BASE, 0x04, 0, 3);
    g_assert_true(qtest_get_irq(qts, 0));
    set_mux(qts, RK3588_IOC_PMU2_BASE, 0x04, 0, 0);
    g_assert_false(qtest_get_irq(qts, 0));

    /*
     * PWM1 is a direct PMU value.  A BUS_IOC value of 3 is not a second-level
     * PWM route and must not enable the fan output.
     */
    set_mux(qts, RK3588_IOC_PMU2_BASE, 0x04, 0, 8);
    set_mux(qts, RK3588_IOC_BUS_BASE, 0x10, 0, 3);
    g_assert_false(qtest_get_irq(qts, 0));

    qtest_quit(qts);
}

static void test_pinmux_migration(void)
{
    QTestState *src;
    QTestState *dst;
    g_autofree char *tmpdir =
        g_dir_make_tmp("rk3588-pinmux-migration-XXXXXX", NULL);
    g_autofree char *sock = g_strdup_printf("%s/migration.sock", tmpdir);
    g_autofree char *uri = g_strdup_printf("unix:%s", sock);
    int64_t now_ns;

    g_assert_nonnull(tmpdir);
    src = rock5b_pinmux_qtest_start();
    dst = qtest_init("-machine " ROCK5B_MACHINE_NAME
                     " -m 256M -serial null -display none -incoming defer");
    qtest_irq_intercept_out_named(src, "/machine/soc/pinmux", "pin-oe");
    qtest_irq_intercept_out_named(dst, "/machine/soc/pinmux", "pin-oe");

    set_uart2_m0(src);
    gpio_write16(src, GPIO_SWPORT_DDR_L, BIT(0), BIT(0));
    gpio_write16(src, GPIO_SWPORT_DR_L, BIT(0), BIT(0));
    /*
     * An output-low pad with its pull-up enabled makes the IOC republish a
     * GPIO input high if the bank's migrated DDR/DR state is restored late.
     */
    gpio_write16_base(src, ROCK5B_GPIO1_BASE, GPIO_SWPORT_DDR_L,
                      BIT(PIN_GPIO1_B1 % 16), BIT(PIN_GPIO1_B1 % 16));
    gpio_write16_base(src, ROCK5B_GPIO1_BASE, GPIO_SWPORT_DR_L,
                      BIT(PIN_GPIO1_B1 % 16), 0);
    qtest_writel(src, RK3588_IOC_VCCIO1_4_BASE + 0x114,
                 ioc_write16(3U << 2, 3U << 2));
    now_ns = qtest_clock_step(src, 1000);
    g_assert_true(qtest_get_irq(src, PIN_GPIO0_B5));
    g_assert_false(qtest_get_irq(src, PIN_GPIO0_B6));
    g_assert_true(qtest_get_irq(src, 0));
    g_assert_true(qtest_get_irq(src, PIN_GPIO1_B1));
    g_assert_cmpint(qtest_clock_set(dst, now_ns), ==, now_ns);

    migrate_incoming_qmp(dst, uri, NULL, "{}");
    migrate_qmp(src, dst, uri, NULL, "{}");
    wait_for_migration_complete(src);
    qtest_qmp_eventwait(dst, "RESUME");

    g_assert_cmphex(qtest_readl(dst, RK3588_IOC_PMU2_BASE) & 0xff0,
                    ==, 0x880);
    g_assert_cmphex(qtest_readl(dst, RK3588_IOC_BUS_BASE + 0x0c) & 0xff0,
                    ==, 0xaa0);
    g_assert_true(qtest_get_irq(dst, PIN_GPIO0_B5));
    g_assert_false(qtest_get_irq(dst, PIN_GPIO0_B6));
    g_assert_true(qtest_get_irq(dst, 0));
    g_assert_true(qtest_get_irq(dst, PIN_GPIO1_B1));

    qtest_quit(src);
    qtest_quit(dst);
    g_unlink(sock);
    g_rmdir(tmpdir);
}

static void test_i2c_pinmux_migration(void)
{
    QTestState *src;
    QTestState *dst;
    g_autofree char *tmpdir =
        g_dir_make_tmp("rk3588-i2c-pinmux-migration-XXXXXX", NULL);
    g_autofree char *sock = g_strdup_printf("%s/migration.sock", tmpdir);
    g_autofree char *uri = g_strdup_printf("unix:%s", sock);
    int64_t now_ns;

    g_assert_nonnull(tmpdir);
    src = rock5b_pinmux_qtest_start();
    dst = qtest_init("-machine " ROCK5B_MACHINE_NAME
                     " -m 256M -serial null -display none -incoming defer");
    qtest_irq_intercept_out_named(src, "/machine/pinmux", "header-out");
    qtest_irq_intercept_out_named(dst, "/machine/pinmux", "header-out");

    set_i2c1_m0(src);
    qtest_set_irq_in(src, "/machine/pinmux", "header-in", 7, 0);
    qtest_set_irq_in(src, "/machine/pinmux", "header-in", 7, -1);
    qtest_set_irq_in(src, "/machine/pinmux", "header-in", 9, 0);
    qtest_set_irq_in(src, "/machine/pinmux", "header-in", 9, -1);
    /* Keep an unrelated external driver active across migration. */
    qtest_set_irq_in(src, "/machine/pinmux", "header-in", 17, 0);
    qtest_writel(src, ROCK5B_I2C1_BASE, I2C_CON_EN | I2C_CON_START);
    now_ns = qtest_clock_step(src, 1000);
    g_assert_true(qtest_get_irq(src, 7));
    g_assert_false(qtest_get_irq(src, 9));
    g_assert_false(qtest_get_irq(src, 17));
    g_assert_cmpint(qtest_clock_set(dst, now_ns), ==, now_ns);

    migrate_incoming_qmp(dst, uri, NULL, "{}");
    migrate_qmp(src, dst, uri, NULL, "{}");
    wait_for_migration_complete(src);
    qtest_qmp_eventwait(dst, "RESUME");

    g_assert_true(qtest_get_irq(dst, 7));
    g_assert_false(qtest_get_irq(dst, 9));
    g_assert_false(qtest_get_irq(dst, 17));
    qtest_writel(dst, ROCK5B_I2C1_BASE, I2C_CON_EN | I2C_CON_STOP);
    g_assert_true(qtest_get_irq(dst, 7));
    g_assert_true(qtest_get_irq(dst, 9));

    qtest_quit(src);
    qtest_quit(dst);
    g_unlink(sock);
    g_rmdir(tmpdir);
}

static void test_i2c_pin_routes(void)
{
    QTestState *qts = rock5b_pinmux_qtest_start();

    qtest_irq_intercept_out_named(qts, "/machine/pinmux", "header-out");

    for (unsigned int i = 0; i < ARRAY_SIZE(i2c_routes); i++) {
        const I2CRouteCase *route = &i2c_routes[i];

        route->configure(qts);
        assert_i2c_idle(qts, route->scl_pin, route->sda_pin);
        qtest_writel(qts, route->base, I2C_CON_EN | I2C_CON_START);
        g_assert_true(qtest_get_irq(qts, route->scl_pin));
        g_assert_false(qtest_get_irq(qts, route->sda_pin));
        qtest_writel(qts, route->base, I2C_CON_EN | I2C_CON_STOP);
        g_assert_true(qtest_get_irq(qts, route->scl_pin));
        g_assert_true(qtest_get_irq(qts, route->sda_pin));
    }

    /*
     * UART2 shares the I2C1 pad pair.  Selecting it must remove the I2C
     * source; an external open-drain low is still visible on the board line.
     */
    set_i2c1_m0(qts);
    qtest_writel(qts, ROCK5B_I2C1_BASE, I2C_CON_EN | I2C_CON_START);
    g_assert_false(qtest_get_irq(qts, 9));
    set_uart2_m0(qts);
    g_assert_true(qtest_get_irq(qts, 7));
    g_assert_true(qtest_get_irq(qts, 9));
    qtest_set_irq_in(qts, "/machine/pinmux", "header-in", 9, 0);
    g_assert_false(qtest_get_irq(qts, 9));
    qtest_set_irq_in(qts, "/machine/pinmux", "header-in", 9, -1);
    g_assert_true(qtest_get_irq(qts, 9));
    qtest_writel(qts, ROCK5B_I2C1_BASE, I2C_CON_EN | I2C_CON_STOP);

    qtest_quit(qts);
}

static void test_uart_route_matrix(void)
{
    QTestState *qts = rock5b_pinmux_qtest_start();

    qtest_irq_intercept_out_named(qts, "/machine/soc/pinmux", "uart-rx");
    for (unsigned int i = 0; i < ARRAY_SIZE(uart_routes); i++) {
        const UartRouteCase *route = &uart_routes[i];

        route->configure(qts);
        qtest_set_irq_in(qts, "/machine/pinmux", "header-in",
                         route->rx_header_pin, 1);
        g_assert_true(qtest_get_irq(qts, route->uart));
        qtest_set_irq_in(qts, "/machine/pinmux", "header-in",
                         route->rx_header_pin, 0);
        g_assert_false(qtest_get_irq(qts, route->uart));
    }
    qtest_quit(qts);

    qts = rock5b_pinmux_qtest_start();
    qtest_irq_intercept_out_named(qts, "/machine/soc/pinmux", "pin-out");
    for (unsigned int i = 0; i < ARRAY_SIZE(uart_routes); i++) {
        const UartRouteCase *route = &uart_routes[i];

        route->configure(qts);
        qtest_set_irq_in(qts, "/machine/soc/pinmux", "uart-tx",
                         route->uart, 0);
        g_assert_false(qtest_get_irq(qts, route->tx_pad));
        qtest_set_irq_in(qts, "/machine/soc/pinmux", "uart-tx",
                         route->uart, 1);
        g_assert_true(qtest_get_irq(qts, route->tx_pad));
    }
    qtest_quit(qts);
}

static void test_uart2_function_route(void)
{
    QTestState *qts = rock5b_pinmux_qtest_start();

    qtest_irq_intercept_out_named(qts, "/machine/soc/pinmux", "uart-rx");
    set_uart2_secondary(qts);

    /*
     * A secondary selector without PMU value 8, or a direct PMU value equal
     * to the secondary UART number, must not connect RX.
     */
    qtest_set_irq_in(qts, "/machine/pinmux", "header-in", 9, 0);
    g_assert_true(qtest_get_irq(qts, 2));
    set_mux(qts, RK3588_IOC_PMU2_BASE, 0x00, 8, 10);
    g_assert_true(qtest_get_irq(qts, 2));

    /* GPIO0_B6 is UART2_RX_M0 on header pin 10. */
    set_mux(qts, RK3588_IOC_PMU2_BASE, 0x00, 8, 8);
    g_assert_false(qtest_get_irq(qts, 2));
    qtest_set_irq_in(qts, "/machine/pinmux", "header-in", 9, 1);
    g_assert_true(qtest_get_irq(qts, 2));
    qtest_writel(qts, RK3588_IOC_PMU2_BASE + 0x34,
                 ioc_write16(BIT(6), 0));
    qtest_set_irq_in(qts, "/machine/pinmux", "header-in", 9, 1);
    g_assert_false(qtest_get_irq(qts, 2));
    qtest_writel(qts, RK3588_IOC_PMU2_BASE + 0x34,
                 ioc_write16(BIT(6), BIT(6)));
    g_assert_true(qtest_get_irq(qts, 2));

    /*
     * Returning the pad to GPIO disconnects UART RX.  The UART endpoint
     * returns to idle high while subsequent header changes reach GPIO.
     */
    set_mux(qts, RK3588_IOC_PMU2_BASE, 0x00, 8, 0);
    qtest_set_irq_in(qts, "/machine/pinmux", "header-in", 9, 0);
    g_assert_true(qtest_get_irq(qts, 2));
    g_assert_false(qtest_readl(qts, ROCK5B_GPIO0_BASE + GPIO_EXT_PORT_L) &
                   BIT(PIN_GPIO0_B6 % 16));

    qtest_quit(qts);

    /* A real controller transmission drives the selected TX pad. */
    qts = rock5b_pinmux_qtest_start();
    qtest_irq_intercept_out_named(qts, "/machine/pinmux", "header-out");
    set_uart2_m0(qts);
    qtest_writel(qts, ROCK5B_UART2_BASE + 0x0c, 3);
    qtest_writel(qts, ROCK5B_UART2_BASE, 0x55);
    qtest_clock_step(qts, UART_FRAME_NS);
    g_assert_false(qtest_get_irq(qts, 7));
    qtest_clock_step(qts, UART_FRAME_NS / 2);
    g_assert_false(qtest_get_irq(qts, 7));
    qtest_clock_step(qts, UART_FRAME_NS - UART_FRAME_NS / 2);
    g_assert_true(qtest_get_irq(qts, 7));
    qtest_quit(qts);
}

static void test_spi_route_matrix(void)
{
    QTestState *qts = rock5b_pinmux_qtest_start();

    qtest_irq_intercept_out_named(qts, "/machine/soc/pinmux", "pin-out");

    for (unsigned int i = 0; i < ARRAY_SIZE(spi_routes); i++) {
        const SpiRouteCase *route = &spi_routes[i];

        route->configure(qts);
        qtest_writel(qts, route->base + SPI_CTRLR0,
                     BIT(23) | BIT(24) | 1);
        qtest_writel(qts, route->base + SPI_BAUDR, 2);
        qtest_writel(qts, route->base + SPI_SSIENR, 1);
        qtest_writel(qts, route->base + SPI_SER, 3);
        qtest_writel(qts, route->base + SPI_TXDR, 1);
        g_assert_true(qtest_get_irq(qts, route->sclk_pad));
        g_assert_true(qtest_get_irq(qts, route->cs0_pad));
        g_assert_true(qtest_get_irq(qts, route->cs1_pad));

        qtest_clock_step(qts, 100);
        g_assert_false(qtest_get_irq(qts, route->sclk_pad));
        g_assert_true(qtest_get_irq(qts, route->mosi_pad));
        qtest_writel(qts, route->base + SPI_SER, 0);
        g_assert_false(qtest_get_irq(qts, route->cs0_pad));
        g_assert_false(qtest_get_irq(qts, route->cs1_pad));
    }

    qtest_quit(qts);

    qts = rock5b_pinmux_qtest_start();
    qtest_irq_intercept_out_named(qts, "/machine/soc/pinmux",
                                  "spi-miso");

    for (unsigned int i = 0; i < ARRAY_SIZE(spi_routes); i++) {
        const SpiRouteCase *route = &spi_routes[i];

        route->configure(qts);
        qtest_set_irq_in(qts, "/machine/pinmux", "header-in",
                         route->miso_pin, 1);
        g_assert_true(qtest_get_irq(qts, route->spi));
    }

    /* IE gating is representative because all MISO routes share this path. */
    set_spi0_m2(qts);
    qtest_set_irq_in(qts, "/machine/pinmux", "header-in", 20, 1);
    g_assert_true(qtest_get_irq(qts, 0));
    qtest_writel(qts, RK3588_IOC_VCCIO1_4_BASE + 0x184,
                 ioc_write16(BIT(1), 0));
    g_assert_false(qtest_get_irq(qts, 0));
    qtest_writel(qts, RK3588_IOC_VCCIO1_4_BASE + 0x184,
                 ioc_write16(BIT(1), BIT(1)));
    g_assert_true(qtest_get_irq(qts, 0));

    qtest_quit(qts);

    /* With no SSI peripheral, SPI0 samples the MISO pad into the RX FIFO. */
    qts = rock5b_pinmux_qtest_start();
    set_spi0_m2(qts);
    qtest_set_irq_in(qts, "/machine/pinmux", "header-in", 20, 1);
    qtest_writel(qts, ROCK5B_SPI0_BASE + SPI_CTRLR0, BIT(23) | 1);
    qtest_writel(qts, ROCK5B_SPI0_BASE + SPI_BAUDR, 2);
    qtest_writel(qts, ROCK5B_SPI0_BASE + SPI_SSIENR, 1);
    qtest_writel(qts, ROCK5B_SPI0_BASE + SPI_SER, 1);
    qtest_writel(qts, ROCK5B_SPI0_BASE + SPI_TXDR, 0);
    qtest_clock_step(qts, 100);
    g_assert_cmphex(qtest_readl(qts, ROCK5B_SPI0_BASE + SPI_RXDR), ==, 0xff);

    /* Removing the MISO route must not leave the old high level cached. */
    set_mux(qts, RK3588_IOC_BUS_BASE, 0x28, 4, 0);
    qtest_writel(qts, ROCK5B_SPI0_BASE + SPI_TXDR, 0);
    qtest_clock_step(qts, 100);
    g_assert_cmphex(qtest_readl(qts, ROCK5B_SPI0_BASE + SPI_RXDR), ==, 0);

    qtest_quit(qts);
}

static void test_spi_disable_idle(void)
{
    QTestState *qts = rock5b_pinmux_qtest_start();

    qtest_irq_intercept_out_named(qts, "/machine/pinmux", "header-out");
    set_spi0_m2(qts);

    /* Idle SCLK follows CPOL immediately, before the first transfer. */
    qtest_writel(qts, ROCK5B_SPI0_BASE + SPI_CTRLR0,
                 BIT(23) | BIT(7) | 1);
    g_assert_true(qtest_get_irq(qts, 22));
    qtest_writel(qts, ROCK5B_SPI0_BASE + SPI_CTRLR0, BIT(23) | 1);
    g_assert_false(qtest_get_irq(qts, 22));

    qtest_writel(qts, ROCK5B_SPI0_BASE + SPI_BAUDR, 2);
    qtest_writel(qts, ROCK5B_SPI0_BASE + SPI_SSIENR, 1);
    qtest_writel(qts, ROCK5B_SPI0_BASE + SPI_SER, 1);
    qtest_writel(qts, ROCK5B_SPI0_BASE + SPI_TXDR, 1);
    g_assert_true(qtest_get_irq(qts, 22));

    qtest_writel(qts, ROCK5B_SPI0_BASE + SPI_SSIENR, 0);
    g_assert_false(qtest_get_irq(qts, 22));

    qtest_quit(qts);
}

static void test_function_conflict_switch(void)
{
    QTestState *qts = rock5b_pinmux_qtest_start();

    qtest_irq_intercept_out_named(qts, "/machine/pinmux", "header-out");

    /* Header pin 23 is UART4_TX_M2 until the guest selects SPI0_CLK_M2. */
    set_uart4_m2(qts);
    qtest_writel(qts, ROCK5B_UART4_BASE + 0x0c, 3);
    qtest_writel(qts, ROCK5B_UART4_BASE, 0x55);
    qtest_clock_step(qts, UART_FRAME_NS);
    g_assert_false(qtest_get_irq(qts, 22));

    set_spi0_m2(qts);
    qtest_writel(qts, ROCK5B_SPI0_BASE + SPI_CTRLR0, BIT(23) | 1);
    qtest_writel(qts, ROCK5B_SPI0_BASE + SPI_BAUDR, 2);
    qtest_writel(qts, ROCK5B_SPI0_BASE + SPI_SSIENR, 1);
    qtest_writel(qts, ROCK5B_SPI0_BASE + SPI_SER, 1);
    qtest_writel(qts, ROCK5B_SPI0_BASE + SPI_TXDR, 2);
    g_assert_true(qtest_get_irq(qts, 22));
    qtest_clock_step(qts, 100);
    g_assert_false(qtest_get_irq(qts, 22));

    qtest_quit(qts);
}

static void test_pwm_route_pad_numbers(void)
{
    QTestState *qts = rock5b_pinmux_qtest_start();

    qtest_irq_intercept_out_named(qts, "/machine/soc/pinmux", "pin-out");

    for (unsigned int i = 0; i < ARRAY_SIZE(pwm_routes); i++) {
        const PwmRouteCase *route = &pwm_routes[i];
        unsigned int controller = route->pwm / PWM_CHANNELS_PER_CONTROLLER;
        unsigned int channel = route->pwm % PWM_CHANNELS_PER_CONTROLLER;
        uint64_t channel_base = rock5b_pwm_bases[controller] + channel * 0x10;

        set_mux(qts, route->base, route->offset, route->shift,
                route->function);
        pwm_enable_fan(qts, rock5b_pwm_bases[controller], channel);
        g_assert_true(qtest_get_irq(qts, route->pad));

        qtest_writel(qts, channel_base + PWM_CTRL, 0);
        set_mux(qts, route->base, route->offset, route->shift, 0);
    }

    qtest_quit(qts);
}

static void test_header_pwm_pinmux(void)
{
    QTestState *qts = rock5b_pinmux_qtest_start();

    qtest_irq_intercept_out_named(qts, "/machine/pinmux", "header-out");

    /* Header pin 12 is GPIO3_B5/PWM12_M0, controller 3 channel 0. */
    set_mux(qts, RK3588_IOC_BUS_BASE, 0x6c, 4, 0xb);
    pwm_enable_fan(qts, ROCK5B_PWM3_BASE, 0);
    g_assert_true(qtest_get_irq(qts, 11));
    qtest_clock_step(qts, 25000);
    g_assert_false(qtest_get_irq(qts, 11));
    qtest_clock_step(qts, 25000);
    g_assert_true(qtest_get_irq(qts, 11));

    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);

    qtest_add_func("/rk3588/pinmux/windows-and-reset",
                   test_ioc_windows_and_reset);
    qtest_add_func("/rk3588/pinmux/hiword-and-system-reset",
                   test_ioc_hiword_and_system_reset);
    qtest_add_func("/rk3588/pinmux/field-masks", test_ioc_field_masks);
    qtest_add_func("/rk3588/pinmux/gpio-pull", test_gpio_pull);
    qtest_add_func("/rk3588/pinmux/pdis", test_pdis);
    qtest_add_func("/rk3588/pinmux/reserved-codes", test_reserved_codes);
    qtest_add_func("/rk3588/pinmux/gpio", test_gpio_pinmux);
    qtest_add_func("/rk3588/pinmux/gpio0-bus-secondary",
                   test_gpio0_bus_secondary_mux);
    qtest_add_func("/rk3588/pinmux/fan-pwm", test_fan_pwm_pinmux);
    qtest_add_func("/rk3588/pinmux/board-header-gpio",
                   test_board_header_gpio);
    qtest_add_func("/rk3588/pinmux/board-header-map",
                   test_board_header_map);
    qtest_add_func("/rk3588/pinmux/gpio-output-enable",
                   test_gpio_output_enable);
    qtest_add_func("/rk3588/pinmux/header-output-enable",
                   test_header_output_enable);
    qtest_add_func("/rk3588/pinmux/fan-output-enable",
                   test_fan_output_enable);
    qtest_add_func("/rk3588/pinmux/migration", test_pinmux_migration);
    qtest_add_func("/rk3588/pinmux/i2c-routes", test_i2c_pin_routes);
    qtest_add_func("/rk3588/pinmux/i2c-migration",
                   test_i2c_pinmux_migration);
    qtest_add_func("/rk3588/pinmux/uart-routes", test_uart_route_matrix);
    qtest_add_func("/rk3588/pinmux/uart2-function-route",
                   test_uart2_function_route);
    qtest_add_func("/rk3588/pinmux/spi-routes", test_spi_route_matrix);
    qtest_add_func("/rk3588/pinmux/spi-disable-idle",
                   test_spi_disable_idle);
    qtest_add_func("/rk3588/pinmux/function-conflict-switch",
                   test_function_conflict_switch);
    qtest_add_func("/rk3588/pinmux/pwm-route-pad-numbers",
                   test_pwm_route_pad_numbers);
    qtest_add_func("/rk3588/pinmux/header-pwm", test_header_pwm_pinmux);

    return g_test_run();
}
