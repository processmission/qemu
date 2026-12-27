/*
 * QEMU ROCK 5B machine tests
 *
 * Copyright (c) 2026 Process Mission
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "qemu/bitops.h"
#include "qemu/bswap.h"
#include "qemu/cutils.h"
#include "qemu/units.h"
#include "qemu/timer.h"
#include "qemu/sockets.h"
#include "qobject/qdict.h"
#include "qobject/qlist.h"
#include "libqtest.h"
#include <stddef.h>
#include <stdint.h>

#define ROCK5B_LOW_RAM_BASE     0x00000000ULL
#define ROCK5B_FIRMWARE_BASE    0x00200000ULL
#define ROCK5B_GIC_DIST_BASE    0xfe600000ULL
#define ROCK5B_GIC_ITS0_BASE    0xfe640000ULL
#define ROCK5B_SFC_BASE         0xfe2b0000ULL
#define ROCK5B_SDMMC_BASE       0xfe2c0000ULL
#define ROCK5B_UART2_BASE       0xfeb50000ULL
#define ROCK5B_UART3_BASE       0xfeb60000ULL
#define ROCK5B_USB3OTG0_BASE    0xfc000000ULL
#define ROCK5B_PCIE2X1L2_APB    0xfe190000ULL
#define ROCK5B_PCIE2X1L2_DBI    0xa41000000ULL
#define ROCK5B_PCIE2X1L2_CFG    0xf4000000ULL
#define ROCK5B_CRU_BASE         0xfd7c0000ULL

#define CRU_CLKSEL43            0x3ac
#define CRU_CLKSEL45            0x3b4
#define CRU_CLKGATE11           0x82c
#define CRU_CLKGATE13           0x834
#define CRU_SOFTRST11           0xa2c
#define CRU_SOFTRST13           0xa34
#define CRU_I2C1_SCLK           BIT(0)
#define CRU_UART2_SCLK          BIT(0)

#define RK3X_I2C_CON            0x000
#define RK3X_I2C_CLKDIV         0x004
#define RK3X_I2C_MRXADDR        0x008
#define RK3X_I2C_MRXRADDR       0x00c
#define RK3X_I2C_MTXCNT         0x010
#define RK3X_I2C_MRXCNT         0x014
#define RK3X_I2C_IEN            0x018
#define RK3X_I2C_IPD            0x01c
#define RK3X_I2C_FCNT           0x020
#define RK3X_I2C_SCL_OE_DB      0x024
#define RK3X_I2C_TXBUFFER       0x100
#define RK3X_I2C_RXBUFFER       0x200
#define RK3X_I2C_CON1           0x228

#define RK3X_I2C_CON_EN         (1u << 0)
#define RK3X_I2C_CON_MOD_REGISTER_TX (1u << 1)
#define RK3X_I2C_CON_MOD_RX     (2u << 1)
#define RK3X_I2C_CON_START      (1u << 3)
#define RK3X_I2C_CON_STOP       (1u << 4)
#define RK3X_I2C_CON_LASTACK    (1u << 5)
#define RK3X_I2C_CON_ACTACK     (1u << 6)
#define RK3X_I2C_VERSION_MASK   (0x1ffu << 16)
#define RK3X_I2C_VERSION        (5u << 16)

#define RK3X_I2C_INT_MBTF       (1u << 2)
#define RK3X_I2C_INT_MBRF       (1u << 3)
#define RK3X_I2C_INT_START      (1u << 4)
#define RK3X_I2C_INT_STOP       (1u << 5)
#define RK3X_I2C_INT_NAKRCV     (1u << 6)

#define RK3X_I2C_CON1_AUTO_STOP          (1u << 0)
#define RK3X_I2C_CON1_TX_END_AUTO_STOP   (1u << 1)
#define RK3X_I2C_CON1_NACK_AUTO_STOP     (1u << 2)

#define RK3X_I2C_FIFO_SIZE      32
#define TMP105_REG_CONFIG       0x01

/* ROCK 5B HYM8563 RTC and its GPIO0_B0 interrupt route. */

#define ROCK5B_IOC_PMU1_BASE    0xfd5f0000
#define ROCK5B_IOC_GPIO0B_PULL  0x024
#define ROCK5B_IOC_GPIO0B_IE    0x02c
#define ROCK5B_GPIO0_SPI        277
#define HYM8563_CTL2            0x01
#define HYM8563_SEC             0x02
#define HYM8563_ALARM_MIN       0x09
#define ROCK5B_GPIO0_BASE       0xfd8a0000
#define ROCK5B_GPIO_INT_EN_L          0x10
#define ROCK5B_GPIO_INT_MASK_L        0x18
#define ROCK5B_GPIO_INT_TYPE_L        0x20
#define ROCK5B_GPIO_INT_POLARITY_L    0x28
#define ROCK5B_GPIO_INT_STATUS_L      0x50
#define ROCK5B_GPIO_PORT_EOI_L        0x60
#define ROCK5B_GPIO_EXT_PORT_L        0x70

/* RK3588 pcie2x1l2 APB vendor registers (PCIE_CLIENT_*). */
#define RK_PCIE_CLIENT_GENERAL_CON      0x000
#define RK_PCIE_CLIENT_LTSSM_STATUS     0x300
#define RK_PCIE_LTSSM_LINK_UP           0x00030011U

/* DesignWare iATU viewport registers. */
#define DW_PCIE_ATU_VIEWPORT            0x900
#define DW_PCIE_ATU_CR1                 0x904
#define DW_PCIE_ATU_CR2                 0x908
#define DW_PCIE_ATU_LOWER_BASE          0x90c
#define DW_PCIE_ATU_UPPER_BASE          0x910
#define DW_PCIE_ATU_LIMIT               0x914
#define DW_PCIE_ATU_LOWER_TARGET        0x918
#define DW_PCIE_ATU_UPPER_TARGET        0x91c
#define DW_PCIE_ATU_TYPE_CFG0           0x4
#define DW_PCIE_ATU_ENABLE              0x80000000U
#define DW_PCIE_DBI_TAIL_OFFSET         0x1000

#define RTL8125_VENDOR_ID               0x10ec
#define RTL8125_DEVICE_ID               0x8125

/* DWC3 global/device registers. */
#define DWC3_GCOREID            0x0000c120
#define DWC3_GCTL               0x0000c110
#define DWC3_DCFG               0x0000c700

#define DWC3_GCOREID_VALUE      0x5533330a
#define DWC3_GCTL_RESET         0x30c13004

/* DW8250 UART status register, 32-bit register window. */
#define DW_UART_THR             0x00
#define DW_UART_RBR             0x00
#define DW_UART_IER             0x04
#define DW_UART_IIR             0x08
#define DW_UART_FCR             0x08
#define DW_UART_LCR             0x0c
#define DW_UART_MCR             0x10
#define DW_UART_SCR             0x1c
#define DW_UART_LSR             0x14
#define DW_UART_USR             0x7c

#define DW_UART_IER_RDI         BIT(0)
#define DW_UART_IER_THRI        BIT(1)
#define DW_UART_IER_RLSI        BIT(2)
#define DW_UART_IIR_NO_INT      BIT(0)
#define DW_UART_IIR_THRI        0x02
#define DW_UART_IIR_RDI         0x04
#define DW_UART_IIR_CTI         0x0c
#define DW_UART_IIR_FIFO_MASK   0xc0
#define DW_UART_FCR_FE          BIT(0)
#define DW_UART_FCR_ITL_4       0x40
#define DW_UART_LCR_DLAB        BIT(7)
#define DW_UART_LCR_8N1         0x03
#define DW_UART_MCR_LOOP        BIT(4)
#define DW_UART_LSR_DR          BIT(0)
#define DW_UART_LSR_BI          BIT(4)
#define DW_UART_LSR_THRE        BIT(5)
#define DW_UART_LSR_TEMT        BIT(6)
#define DW_UART_USR_RFNE        BIT(3)
#define ROCK5B_UART2_IRQ        333

/* dw_mmc core register offsets (DesignWare Mobile Storage Host). */
#define DW_MMC_CTRL             0x000
#define DW_MMC_PWREN            0x004
#define DW_MMC_BLKSIZ           0x01c
#define DW_MMC_BYTCNT           0x020
#define DW_MMC_INTMASK          0x024
#define DW_MMC_CMDARG           0x028
#define DW_MMC_CMD              0x02c
#define DW_MMC_RESP0            0x030
#define DW_MMC_MINTSTS          0x040
#define DW_MMC_RINTSTS          0x044
#define DW_MMC_STATUS           0x048
#define DW_MMC_FIFOTH           0x04c
#define DW_MMC_CDETECT          0x050
#define DW_MMC_VERID            0x06c
#define DW_MMC_HCON             0x070
#define DW_MMC_RST_N            0x078
#define DW_MMC_BMOD             0x080
#define DW_MMC_DBADDR           0x088
#define DW_MMC_IDSTS            0x08c
#define DW_MMC_IDINTEN          0x090
#define DW_MMC_CDTHRCTL         0x100
/* VERID >= 0x240a: 0x100 is the PIO FIFO data port during a transfer. */
#define DW_MMC_FIFO             0x100
#define DW_MMC_ENABLE_SHIFT     0x110
#define DW_MMC_RK_TIMING_CON0   0x130
#define DW_MMC_LEGACY_DATA      0x200

#define DW_MMC_CTRL_RESET       BIT(0)
#define DW_MMC_CTRL_FIFO_RESET  BIT(1)
#define DW_MMC_CTRL_DMA_RESET   BIT(2)
#define DW_MMC_CTRL_INT_ENABLE  BIT(4)
#define DW_MMC_CTRL_DMA_ENABLE  BIT(5)
#define DW_MMC_CTRL_USE_IDMAC   BIT(25)
#define DW_MMC_DESC_OWN         BIT(31)
#define DW_MMC_DESC_CH          BIT(4)
#define DW_MMC_DESC_LD          BIT(2)
#define DW_MMC_CMD_RESP_EXP     BIT(6)
#define DW_MMC_CMD_RESP_LONG    BIT(7)
#define DW_MMC_CMD_DAT_EXP      BIT(9)
#define DW_MMC_CMD_START        BIT(31)

#define DW_MMC_INT_CMD_DONE     BIT(2)
#define DW_MMC_INT_DATA_OVER    BIT(3)
#define DW_MMC_INT_RTO          BIT(8)

#define DW_MMC_STATUS_FIFO_EMPTY BIT(2)
#define DW_MMC_BMOD_SWRESET     BIT(0)
#define DW_MMC_BMOD_ENABLE      BIT(7)

/* IP values probed by the drivers (see include/hw/sd/dw_mmc.h). */
#define DW_MMC_VERID_270A       0x0000270a
#define DW_MMC_FIFOTH_POR       0x00800000

#define DW_MMC_BLOCK_SIZE       512
#define DW_MMC_IMAGE_SIZE       (8 * MiB)
#define DW_MMC_IMAGE_BLOCKS     (DW_MMC_IMAGE_SIZE / DW_MMC_BLOCK_SIZE)
#define ROCK5B_SDMMC_SPI        203

static const uint32_t rock5b_i2c_bases[] = {
    0xfd880000, 0xfea90000, 0xfeaa0000, 0xfeab0000, 0xfeac0000,
    0xfead0000, 0xfec80000, 0xfec90000, 0xfeca0000,
};

static const unsigned int rock5b_i2c_spis[] = {
    317, 318, 319, 320, 321, 322, 323, 324, 325,
};

static bool rock5b_qtest_require_device(const char *device)
{
    if (qtest_has_device(device)) {
        return true;
    }

    g_test_skip("required I2C device model is not available");
    return false;
}

static uint32_t mmio_read32(QTestState *qts, uint64_t addr)
{
    return qtest_readl(qts, addr);
}

static void rock5b_uart_write(QTestState *qts, uint64_t base,
                              uint32_t reg, uint32_t value)
{
    qtest_writel(qts, base + reg, value);
}

static uint32_t rock5b_uart_read(QTestState *qts, uint64_t base,
                                 uint32_t reg)
{
    return qtest_readl(qts, base + reg);
}

static char *rock5b_uart_socket_path(void)
{
    g_autofree char *dir = g_dir_make_tmp("rock5b-uart-XXXXXX", NULL);

    g_assert_nonnull(dir);
    return g_build_filename(dir, "serial.sock", NULL);
}

static int rock5b_uart_connect(QTestState *qts, const char *socket_path)
{
    Error *err = NULL;
    int fd = unix_connect(socket_path, &err);

    g_assert_null(err);
    g_assert_cmpint(fd, >=, 0);
#ifndef _WIN32
    {
        struct timeval timeout = { .tv_sec = 2 };

        g_assert_cmpint(setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO,
                                   &timeout, sizeof(timeout)), ==, 0);
    }
#endif
    qtest_qmp_assert_success(qts, "{ 'execute' : 'query-status'}");
    return fd;
}

static char rock5b_uart_recv_byte(int fd)
{
    char data;
    ssize_t ret;

    do {
        ret = recv(fd, &data, sizeof(data), 0);
    } while (ret < 0 && errno == EINTR);
    g_assert_cmpint(ret, ==, sizeof(data));
    return data;
}

static void rock5b_uart_send(int fd, const char *data, size_t size)
{
    g_assert_cmpint(qemu_write_full(fd, data, size), ==, size);
}

static void rock5b_uart_wait_lsr(QTestState *qts, uint64_t base,
                                 uint32_t mask, uint32_t value)
{
    uint32_t status = 0;

    for (unsigned int i = 0; i < 1000; i++) {
        status = rock5b_uart_read(qts, base, DW_UART_LSR);
        if ((status & mask) == value) {
            return;
        }
        g_usleep(1000);
    }
    g_assert_cmphex(status & mask, ==, value);
}

static void rock5b_uart_wait_irq(QTestState *qts, int irq, bool level)
{
    for (unsigned int i = 0; i < 1000; i++) {
        if (qtest_get_irq(qts, irq) == level) {
            return;
        }
        g_usleep(1000);
    }
    g_assert_cmpint(qtest_get_irq(qts, irq), ==, level);
}

static void rock5b_uart_qtest_quit(QTestState *qts, int fd,
                                  const char *socket_path)
{
    g_autofree char *socket_dir = g_path_get_dirname(socket_path);

    close(fd);
    qtest_quit(qts);
    g_unlink(socket_path);
    g_rmdir(socket_dir);
}

static QTestState *rock5b_uart2_qtest_init(int *serial_fd,
                                           char **socket_path)
{
    QTestState *qts;

    *socket_path = rock5b_uart_socket_path();
    /* Slot 0 is Type-C CDC; slot 1 is UART2 on the board header. */
    qts = qtest_initf("-machine rock-5b -m 256M "
                      "-chardev socket,id=uart2,path=%s,server=on,wait=off "
                      "-serial null -serial chardev:uart2 -display none",
                      *socket_path);
    *serial_fd = rock5b_uart_connect(qts, *socket_path);
    return qts;
}

static void test_uart2_chardev(void)
{
    int serial_fd;
    g_autofree char *socket_path = NULL;
    QTestState *qts = rock5b_uart2_qtest_init(&serial_fd, &socket_path);
    const char rx_data[] = "R";

    /* A guest write to THR must arrive at the UART2 character backend. */
    rock5b_uart_write(qts, ROCK5B_UART2_BASE, DW_UART_THR, 'T');
    qtest_clock_step(qts, 100000);
    g_assert_cmpint(rock5b_uart_recv_byte(serial_fd), ==, 'T');
    g_assert_cmphex(rock5b_uart_read(qts, ROCK5B_UART2_BASE, DW_UART_LSR) &
                    (DW_UART_LSR_THRE | DW_UART_LSR_TEMT), ==,
                    DW_UART_LSR_THRE | DW_UART_LSR_TEMT);

    /* Host input must become readable from RBR and clear the RX-ready bit. */
    rock5b_uart_send(serial_fd, rx_data, sizeof(rx_data) - 1);
    rock5b_uart_wait_lsr(qts, ROCK5B_UART2_BASE, DW_UART_LSR_DR,
                         DW_UART_LSR_DR);
    g_assert_cmphex(rock5b_uart_read(qts, ROCK5B_UART2_BASE, DW_UART_LSR) &
                    DW_UART_LSR_DR, ==, DW_UART_LSR_DR);
    g_assert_cmphex(rock5b_uart_read(qts, ROCK5B_UART2_BASE, DW_UART_USR) &
                    DW_UART_USR_RFNE, ==, DW_UART_USR_RFNE);
    g_assert_cmphex(rock5b_uart_read(qts, ROCK5B_UART2_BASE, DW_UART_RBR),
                    ==, 'R');
    g_assert_cmphex(rock5b_uart_read(qts, ROCK5B_UART2_BASE, DW_UART_LSR) &
                    DW_UART_LSR_DR, ==, 0);

    rock5b_uart_qtest_quit(qts, serial_fd, socket_path);
}

static void test_uart2_rx_fifo_irq(void)
{
    int serial_fd;
    g_autofree char *socket_path = NULL;
    QTestState *qts = rock5b_uart2_qtest_init(&serial_fd, &socket_path);

    qtest_irq_intercept_in(qts, "/machine/soc/gic");
    rock5b_uart_write(qts, ROCK5B_UART2_BASE, DW_UART_FCR,
                      DW_UART_FCR_FE | DW_UART_FCR_ITL_4);
    g_assert_cmphex(rock5b_uart_read(qts, ROCK5B_UART2_BASE, DW_UART_IIR) &
                    DW_UART_IIR_FIFO_MASK, ==, DW_UART_IIR_FIFO_MASK);
    rock5b_uart_write(qts, ROCK5B_UART2_BASE, DW_UART_IER, DW_UART_IER_RDI);

    /* Four bytes reach the FIFO trigger level and raise the UART2 IRQ. */
    rock5b_uart_send(serial_fd, "AB", 2);
    rock5b_uart_wait_lsr(qts, ROCK5B_UART2_BASE, DW_UART_LSR_DR,
                         DW_UART_LSR_DR);
    g_assert_false(qtest_get_irq(qts, ROCK5B_UART2_IRQ));
    g_assert_cmphex(rock5b_uart_read(qts, ROCK5B_UART2_BASE, DW_UART_IIR) &
                    DW_UART_IIR_FIFO_MASK, ==, DW_UART_IIR_FIFO_MASK);
    rock5b_uart_send(serial_fd, "CD", 2);
    rock5b_uart_wait_irq(qts, ROCK5B_UART2_IRQ, true);
    g_assert_cmphex(rock5b_uart_read(qts, ROCK5B_UART2_BASE, DW_UART_LSR) &
                    DW_UART_LSR_DR, ==, DW_UART_LSR_DR);
    g_assert_cmphex(rock5b_uart_read(qts, ROCK5B_UART2_BASE, DW_UART_IIR) &
                    0x0f, ==, DW_UART_IIR_RDI);
    rock5b_uart_wait_irq(qts, ROCK5B_UART2_IRQ, true);

    /* Masking drops the IRQ without discarding the pending FIFO contents. */
    rock5b_uart_write(qts, ROCK5B_UART2_BASE, DW_UART_IER, 0);
    g_assert_false(qtest_get_irq(qts, ROCK5B_UART2_IRQ));

    /* Re-enabling RDI reasserts the IRQ while the trigger condition remains. */
    rock5b_uart_write(qts, ROCK5B_UART2_BASE, DW_UART_IER, DW_UART_IER_RDI);
    g_assert_true(qtest_get_irq(qts, ROCK5B_UART2_IRQ));
    g_assert_cmphex(rock5b_uart_read(qts, ROCK5B_UART2_BASE, DW_UART_RBR),
                    ==, 'A');
    g_assert_false(qtest_get_irq(qts, ROCK5B_UART2_IRQ));
    g_assert_cmphex(rock5b_uart_read(qts, ROCK5B_UART2_BASE, DW_UART_RBR),
                    ==, 'B');
    g_assert_cmphex(rock5b_uart_read(qts, ROCK5B_UART2_BASE, DW_UART_RBR),
                    ==, 'C');
    g_assert_cmphex(rock5b_uart_read(qts, ROCK5B_UART2_BASE, DW_UART_RBR),
                    ==, 'D');
    g_assert_cmphex(rock5b_uart_read(qts, ROCK5B_UART2_BASE, DW_UART_LSR) &
                    DW_UART_LSR_DR, ==, 0);

    /* A reset must clear a fresh pending receive interrupt and its data. */
    rock5b_uart_write(qts, ROCK5B_UART2_BASE, DW_UART_FCR, 0);
    rock5b_uart_send(serial_fd, "X", 1);
    rock5b_uart_wait_irq(qts, ROCK5B_UART2_IRQ, true);
    qtest_system_reset(qts);
    g_assert_false(qtest_get_irq(qts, ROCK5B_UART2_IRQ));
    g_assert_cmphex(rock5b_uart_read(qts, ROCK5B_UART2_BASE, DW_UART_IER),
                    ==, 0);
    g_assert_cmphex(rock5b_uart_read(qts, ROCK5B_UART2_BASE, DW_UART_IIR) &
                    0x0f, ==, DW_UART_IIR_NO_INT);
    g_assert_cmphex(rock5b_uart_read(qts, ROCK5B_UART2_BASE, DW_UART_LSR) &
                    DW_UART_LSR_DR, ==, 0);

    rock5b_uart_qtest_quit(qts, serial_fd, socket_path);
}

static void test_uart3_isolation(void)
{
    g_autofree char *uart2_path = rock5b_uart_socket_path();
    g_autofree char *uart3_path = rock5b_uart_socket_path();
    int uart2_fd, uart3_fd;
    QTestState *qts = qtest_initf("-machine rock-5b -m 256M "
        "-chardev socket,id=uart2,path=%s,server=on,wait=off "
        "-chardev socket,id=uart3,path=%s,server=on,wait=off "
        "-serial null -serial chardev:uart2 -serial null "
        "-serial chardev:uart3 -display none", uart2_path, uart3_path);

    uart2_fd = rock5b_uart_connect(qts, uart2_path);
    uart3_fd = rock5b_uart_connect(qts, uart3_path);

    /* UART2 is slot 1 and UART3 is slot 3; each has a distinct backend. */
    rock5b_uart_write(qts, ROCK5B_UART2_BASE, DW_UART_SCR, 0x52);
    rock5b_uart_write(qts, ROCK5B_UART3_BASE, DW_UART_SCR, 0x53);
    g_assert_cmphex(rock5b_uart_read(qts, ROCK5B_UART2_BASE, DW_UART_SCR),
                    ==, 0x52);
    g_assert_cmphex(rock5b_uart_read(qts, ROCK5B_UART3_BASE, DW_UART_SCR),
                    ==, 0x53);

    rock5b_uart_write(qts, ROCK5B_UART2_BASE, DW_UART_THR, '2');
    rock5b_uart_write(qts, ROCK5B_UART3_BASE, DW_UART_THR, '3');
    qtest_clock_step(qts, 100000);
    g_assert_cmpint(rock5b_uart_recv_byte(uart2_fd), ==, '2');
    g_assert_cmpint(rock5b_uart_recv_byte(uart3_fd), ==, '3');

    rock5b_uart_send(uart2_fd, "a", 1);
    rock5b_uart_send(uart3_fd, "b", 1);
    rock5b_uart_wait_lsr(qts, ROCK5B_UART2_BASE, DW_UART_LSR_DR,
                         DW_UART_LSR_DR);
    rock5b_uart_wait_lsr(qts, ROCK5B_UART3_BASE, DW_UART_LSR_DR,
                         DW_UART_LSR_DR);
    g_assert_cmphex(rock5b_uart_read(qts, ROCK5B_UART2_BASE, DW_UART_RBR),
                    ==, 'a');
    g_assert_cmphex(rock5b_uart_read(qts, ROCK5B_UART3_BASE, DW_UART_RBR),
                    ==, 'b');
    g_assert_cmphex(rock5b_uart_read(qts, ROCK5B_UART2_BASE, DW_UART_LSR) &
                    DW_UART_LSR_DR, ==, 0);
    g_assert_cmphex(rock5b_uart_read(qts, ROCK5B_UART3_BASE, DW_UART_LSR) &
                    DW_UART_LSR_DR, ==, 0);

    rock5b_uart_qtest_quit(qts, uart2_fd, uart2_path);
    close(uart3_fd);
    g_unlink(uart3_path);
    g_autofree char *uart3_dir = g_path_get_dirname(uart3_path);
    g_rmdir(uart3_dir);
}

static void test_uart2_cru(void)
{
    g_autofree char *socket_path = NULL;
    int fd;
    QTestState *qts = rock5b_uart2_qtest_init(&fd, &socket_path);
    const uint64_t base = ROCK5B_UART2_BASE;
    const uint64_t gate = ROCK5B_CRU_BASE + CRU_CLKGATE13;
    const uint64_t reset = ROCK5B_CRU_BASE + CRU_SOFTRST13;
    const uint32_t sclk_mask = CRU_UART2_SCLK << 16;

    qtest_irq_intercept_in(qts, "/machine/soc/gic");
    rock5b_uart_write(qts, base, DW_UART_LCR,
                      DW_UART_LCR_DLAB | DW_UART_LCR_8N1);
    rock5b_uart_write(qts, base, DW_UART_THR, 12); /* DLL */
    rock5b_uart_write(qts, base, DW_UART_IER, 0);  /* DLM */
    rock5b_uart_write(qts, base, DW_UART_LCR, DW_UART_LCR_8N1);

    /* 8N1 at XIN24M / (16 * 12) sends one character in 80 us. */
    rock5b_uart_write(qts, base, DW_UART_THR, 'A');
    qtest_clock_step(qts, 79999);
    g_assert_cmphex(rock5b_uart_read(qts, base, DW_UART_LSR) &
                    DW_UART_LSR_TEMT, ==, 0);
    qtest_clock_step(qts, 2);
    g_assert_cmpint(rock5b_uart_recv_byte(fd), ==, 'A');

    /* Select the 1.2 GHz GPLL divided by 25, then the integer path. */
    qtest_writel(qts, ROCK5B_CRU_BASE + CRU_CLKSEL43,
                 (0xfcu << 16) | (24u << 2));
    qtest_writel(qts, ROCK5B_CRU_BASE + CRU_CLKSEL45, 3u << 16);
    rock5b_uart_write(qts, base, DW_UART_THR, 'B');
    qtest_clock_step(qts, 39999);
    g_assert_cmphex(rock5b_uart_read(qts, base, DW_UART_LSR) &
                    DW_UART_LSR_TEMT, ==, 0);
    qtest_clock_step(qts, 2);
    g_assert_cmpint(rock5b_uart_recv_byte(fd), ==, 'B');

    /* Draining the FIFO at a gate transition raises THRE exactly once. */
    rock5b_uart_write(qts, base, DW_UART_FCR, DW_UART_FCR_FE);
    rock5b_uart_write(qts, base, DW_UART_IER, DW_UART_IER_THRI);
    rock5b_uart_write(qts, base, DW_UART_THR, 'E');
    rock5b_uart_write(qts, base, DW_UART_THR, 'F');
    g_assert_false(qtest_get_irq(qts, ROCK5B_UART2_IRQ));
    qtest_writel(qts, gate, sclk_mask | CRU_UART2_SCLK);
    g_assert_cmpint(rock5b_uart_recv_byte(fd), ==, 'E');
    g_assert_cmpint(rock5b_uart_recv_byte(fd), ==, 'F');
    g_assert_cmphex(rock5b_uart_read(qts, base, DW_UART_IIR) &
                    ~DW_UART_IIR_FIFO_MASK, ==, DW_UART_IIR_THRI);
    qtest_writel(qts, gate, sclk_mask);
    qtest_writel(qts, gate, sclk_mask | CRU_UART2_SCLK);
    g_assert_cmphex(rock5b_uart_read(qts, base, DW_UART_IIR) &
                    ~DW_UART_IIR_FIFO_MASK, ==, DW_UART_IIR_NO_INT);

    /* The gated serial clock blocks outgoing bytes and incoming breaks. */
    rock5b_uart_write(qts, base, DW_UART_IER, DW_UART_IER_RLSI);
    rock5b_uart_write(qts, base, DW_UART_THR, 'X');
    qtest_qmp_assert_success(qts, "{'execute':'chardev-send-break',"
                                 "'arguments':{'id':'uart2'}}");
    g_assert_false(qtest_get_irq(qts, ROCK5B_UART2_IRQ));
    g_assert_cmphex(rock5b_uart_read(qts, base, DW_UART_LSR) &
                    (DW_UART_LSR_BI | DW_UART_LSR_DR), ==, 0);
    qtest_clock_step(qts, 100000);
    qtest_writel(qts, gate, sclk_mask);
    qtest_qmp_assert_success(qts, "{'execute':'chardev-send-break',"
                                 "'arguments':{'id':'uart2'}}");
    g_assert_true(qtest_get_irq(qts, ROCK5B_UART2_IRQ));
    g_assert_cmphex(rock5b_uart_read(qts, base, DW_UART_LSR) &
                    (DW_UART_LSR_BI | DW_UART_LSR_DR), ==,
                    DW_UART_LSR_BI | DW_UART_LSR_DR);
    g_assert_cmphex(rock5b_uart_read(qts, base, DW_UART_RBR), ==, 0);
    rock5b_uart_write(qts, base, DW_UART_THR, 'C');
    qtest_clock_step(qts, 40001);
    g_assert_cmpint(rock5b_uart_recv_byte(fd), ==, 'C');

    rock5b_uart_write(qts, base, DW_UART_FCR, DW_UART_FCR_FE);
    rock5b_uart_write(qts, base, DW_UART_IER, DW_UART_IER_RDI);
    rock5b_uart_write(qts, ROCK5B_UART3_BASE, DW_UART_SCR, 0x53);
    rock5b_uart_send(fd, "D", 1);
    rock5b_uart_wait_irq(qts, ROCK5B_UART2_IRQ, true);
    qtest_writel(qts, reset, sclk_mask | CRU_UART2_SCLK);

    /* Writes must not restart the controller while its reset is asserted. */
    rock5b_uart_write(qts, base, DW_UART_IER, DW_UART_IER_THRI);
    g_assert_false(qtest_get_irq(qts, ROCK5B_UART2_IRQ));
    g_assert_cmphex(rock5b_uart_read(qts, base, DW_UART_IER), ==, 0);

    qtest_writel(qts, reset, sclk_mask);
    g_assert_false(qtest_get_irq(qts, ROCK5B_UART2_IRQ));
    g_assert_cmphex(rock5b_uart_read(qts, base, DW_UART_IER), ==, 0);
    g_assert_cmphex(rock5b_uart_read(qts, base, DW_UART_LSR) &
                    DW_UART_LSR_DR, ==, 0);
    g_assert_cmphex(rock5b_uart_read(qts, ROCK5B_UART3_BASE, DW_UART_SCR),
                    ==, 0x53);

    /* A clock switch must preserve the timeout with less than one tick left. */
    qtest_writel(qts, ROCK5B_CRU_BASE + CRU_CLKSEL45, (3u << 16) | 2);
    rock5b_uart_write(qts, base, DW_UART_LCR, DW_UART_LCR_8N1);
    rock5b_uart_write(qts, base, DW_UART_FCR,
                      DW_UART_FCR_FE | DW_UART_FCR_ITL_4);
    rock5b_uart_write(qts, base, DW_UART_IER, DW_UART_IER_RDI);
    rock5b_uart_write(qts, base, DW_UART_MCR, DW_UART_MCR_LOOP);
    rock5b_uart_write(qts, base, DW_UART_THR, 'T');
    qtest_clock_step(qts, 80001);
    qtest_clock_step(qts, 319980);
    g_assert_false(qtest_get_irq(qts, ROCK5B_UART2_IRQ));
    qtest_writel(qts, ROCK5B_CRU_BASE + CRU_CLKSEL45, 3u << 16);
    qtest_clock_step(qts, 100);
    g_assert_true(qtest_get_irq(qts, ROCK5B_UART2_IRQ));
    g_assert_cmphex(rock5b_uart_read(qts, base, DW_UART_IIR) &
                    ~DW_UART_IIR_FIFO_MASK, ==, DW_UART_IIR_CTI);

    rock5b_uart_qtest_quit(qts, fd, socket_path);
}

static void test_machine_topology(void)
{
    QTestState *qts = qtest_init("-machine rock-5b -m 256M -smp 8 "
                                 "-serial null -display none");

    /* Low RAM is populated and writable. */
    qtest_writel(qts, ROCK5B_LOW_RAM_BASE + 0x1000, 0x5a5aa5a5);
    g_assert_cmphex(mmio_read32(qts, ROCK5B_LOW_RAM_BASE + 0x1000),
                    ==, 0x5a5aa5a5);
    qtest_writel(qts, ROCK5B_FIRMWARE_BASE, 0xdeadbeef);
    g_assert_cmphex(mmio_read32(qts, ROCK5B_FIRMWARE_BASE), ==, 0xdeadbeef);

    /* GICv3 distributor and the two ITS windows are mapped. */
    g_assert_cmphex(mmio_read32(qts, ROCK5B_GIC_DIST_BASE + 0x8), !=, 0);
    (void)mmio_read32(qts, ROCK5B_GIC_ITS0_BASE);
    (void)mmio_read32(qts, ROCK5B_GIC_ITS0_BASE + 0x1000);

    /* SFC and the DW8250 UART respond. */
    (void)mmio_read32(qts, ROCK5B_SFC_BASE);
    g_assert_cmphex(mmio_read32(qts, ROCK5B_UART2_BASE + DW_UART_USR),
                    ==, 0x6);

    /* The Type-C DWC3 UDC is modeled at its RK3588 window. */
    g_assert_cmphex(mmio_read32(qts, ROCK5B_USB3OTG0_BASE + DWC3_GCOREID),
                    ==, DWC3_GCOREID_VALUE);
    g_assert_cmphex(mmio_read32(qts, ROCK5B_USB3OTG0_BASE + DWC3_GCTL),
                    ==, DWC3_GCTL_RESET);

    qtest_writel(qts, ROCK5B_USB3OTG0_BASE + DWC3_DCFG, 0x00000004);
    g_assert_cmphex(mmio_read32(qts, ROCK5B_USB3OTG0_BASE + DWC3_DCFG),
                    ==, 0x00000004);

    qtest_quit(qts);
}

static bool rock5b_qom_has_child(QTestState *qts, const char *path,
                                 const char *child_name)
{
    g_autofree char *request = g_strdup_printf(
        "{'execute': 'qom-list', 'arguments': {'path': '%s'}}", path);
    QDict *resp;
    QList *children;
    const QListEntry *entry;
    bool found = false;

    qtest_qmp_send_raw(qts, "%s", request);
    resp = qtest_qmp_receive(qts);
    g_assert_true(resp);
    children = qdict_get_qlist(resp, "return");
    g_assert_true(children);
    QLIST_FOREACH_ENTRY(children, entry) {
        QDict *child = qobject_to(QDict, qlist_entry_obj(entry));
        const char *name = qdict_get_str(child, "name");

        if (g_str_equal(name, child_name)) {
            found = true;
            break;
        }
    }
    qobject_unref(resp);

    return found;
}

static void test_i2c_controllers(void)
{
    QTestState *qts = qtest_init("-machine rock-5b -m 128M -smp 8 "
                                 "-serial null -display none");

    for (unsigned int i = 0; i < ARRAY_SIZE(rock5b_i2c_bases); i++) {
        uint32_t con = qtest_readl(qts, rock5b_i2c_bases[i] + RK3X_I2C_CON);
        g_autofree char *bus_name = g_strdup_printf("i2c%u-bus", i);
        g_autofree char *controller_name = g_strdup_printf("i2c%u", i);
        g_autofree char *controller_path =
            g_strdup_printf("/machine/soc/%s", controller_name);

        g_assert_cmphex(con & RK3X_I2C_VERSION_MASK, ==, RK3X_I2C_VERSION);
        g_assert_true(rock5b_qom_has_child(qts, "/machine/soc",
                                           controller_name));
        g_assert_true(rock5b_qom_has_child(qts, controller_path, bus_name));
    }

    qtest_quit(qts);
}

static void test_i2c_register_semantics(void)
{
    QTestState *qts = qtest_init("-machine rock-5b -m 128M -smp 8 "
                                 "-serial null -display none");

    for (unsigned int i = 0; i < ARRAY_SIZE(rock5b_i2c_bases); i++) {
        const uint32_t base = rock5b_i2c_bases[i];

        g_assert_cmphex(qtest_readl(qts, base + RK3X_I2C_CLKDIV), ==, 1);
        g_assert_cmphex(qtest_readl(qts, base + RK3X_I2C_SCL_OE_DB),
                        ==, 0x20);
        g_assert_cmphex(qtest_readl(qts, base + RK3X_I2C_FCNT), ==, 0);

        qtest_writel(qts, base + RK3X_I2C_FCNT, 0x12345678);
        g_assert_cmphex(qtest_readl(qts, base + RK3X_I2C_FCNT), ==, 0);

        qtest_writel(qts, base + RK3X_I2C_RXBUFFER, 0xdeadbeef);
        g_assert_cmphex(qtest_readl(qts, base + RK3X_I2C_RXBUFFER), ==, 0);

        qtest_writel(qts, base + RK3X_I2C_MTXCNT, 0xffffffff);
        g_assert_cmphex(qtest_readl(qts, base + RK3X_I2C_MTXCNT), ==, 0x3f);
        qtest_writel(qts, base + RK3X_I2C_MRXCNT, 0xffffffff);
        g_assert_cmphex(qtest_readl(qts, base + RK3X_I2C_MRXCNT), ==, 0x3f);
    }

    qtest_quit(qts);
}

static void rock5b_i2c_write_config(QTestState *qts, uint32_t base,
                                    uint8_t address, uint8_t value)
{
    qtest_writel(qts, base + RK3X_I2C_TXBUFFER,
                 address | (TMP105_REG_CONFIG << 8) | (value << 16));
    qtest_writel(qts, base + RK3X_I2C_CON,
                 RK3X_I2C_CON_EN | RK3X_I2C_CON_START |
                 RK3X_I2C_CON_ACTACK);
    qtest_writel(qts, base + RK3X_I2C_MTXCNT, 3);
    g_assert_cmphex(qtest_readl(qts, base + RK3X_I2C_IPD) &
                    RK3X_I2C_INT_MBTF, ==, RK3X_I2C_INT_MBTF);

    qtest_writel(qts, base + RK3X_I2C_CON,
                 RK3X_I2C_CON_EN | RK3X_I2C_CON_STOP);
    g_assert_cmphex(qtest_readl(qts, base + RK3X_I2C_IPD) &
                    RK3X_I2C_INT_STOP, ==, RK3X_I2C_INT_STOP);
    qtest_writel(qts, base + RK3X_I2C_IPD, 0xff);
}

static uint8_t rock5b_i2c_read_config(QTestState *qts, uint32_t base,
                                      uint8_t address)
{
    uint8_t value;

    qtest_writel(qts, base + RK3X_I2C_MRXADDR, address);
    qtest_writel(qts, base + RK3X_I2C_MRXRADDR,
                 TMP105_REG_CONFIG | (1u << 24));
    qtest_writel(qts, base + RK3X_I2C_CON,
                 RK3X_I2C_CON_EN | RK3X_I2C_CON_MOD_REGISTER_TX |
                 RK3X_I2C_CON_START | RK3X_I2C_CON_LASTACK |
                 RK3X_I2C_CON_ACTACK);
    qtest_writel(qts, base + RK3X_I2C_MRXCNT, 1);
    g_assert_cmphex(qtest_readl(qts, base + RK3X_I2C_IPD) &
                    RK3X_I2C_INT_MBRF, ==, RK3X_I2C_INT_MBRF);

    qtest_writel(qts, base + RK3X_I2C_CON,
                 RK3X_I2C_CON_EN | RK3X_I2C_CON_STOP);
    g_assert_cmphex(qtest_readl(qts, base + RK3X_I2C_IPD) &
                    RK3X_I2C_INT_STOP, ==, RK3X_I2C_INT_STOP);
    value = qtest_readl(qts, base + RK3X_I2C_RXBUFFER) & 0xff;
    qtest_writel(qts, base + RK3X_I2C_IPD, 0xff);

    return value;
}
static void rock5b_rtc_write_regs(QTestState *qts, uint32_t base,
                                  uint8_t reg, const uint8_t *data,
                                  size_t len)
{
    uint8_t buf[10];
    size_t i, j;

    g_assert_cmpuint(len, <=, 8);
    buf[0] = 0xa2;
    buf[1] = reg;
    memcpy(&buf[2], data, len);

    for (i = 0; i < len + 2; i += 4) {
        uint32_t word = 0;
        for (j = 0; j < 4 && i + j < len + 2; j++) {
            word |= (uint32_t)buf[i + j] << (8 * j);
        }
        qtest_writel(qts, base + RK3X_I2C_TXBUFFER + i, word);
    }
    qtest_writel(qts, base + RK3X_I2C_CON,
             RK3X_I2C_CON_EN | RK3X_I2C_CON_START |
             RK3X_I2C_CON_ACTACK);
    qtest_writel(qts, base + RK3X_I2C_MTXCNT, len + 2);

    g_assert_cmphex(qtest_readl(qts, base + RK3X_I2C_IPD) &
                    RK3X_I2C_INT_MBTF, ==, RK3X_I2C_INT_MBTF);
    g_assert_cmphex(qtest_readl(qts, base + RK3X_I2C_IPD) &
                    RK3X_I2C_INT_NAKRCV, ==, 0);

    qtest_writel(qts, base + RK3X_I2C_CON,
            RK3X_I2C_CON_EN | RK3X_I2C_CON_STOP);
    qtest_writel(qts, base + RK3X_I2C_IPD, 0xff);
}

static void rock5b_rtc_read_regs(QTestState *qts, uint32_t base,
                                 uint8_t reg, uint8_t *data, size_t len)
{
    size_t i;

    qtest_writel(qts, base + RK3X_I2C_MRXADDR, 0xa2);
    qtest_writel(qts, base + RK3X_I2C_MRXRADDR, reg | (1u << 24));
    qtest_writel(qts, base + RK3X_I2C_CON,
                RK3X_I2C_CON_EN | RK3X_I2C_CON_MOD_REGISTER_TX |
                RK3X_I2C_CON_START | RK3X_I2C_CON_ACTACK |
                RK3X_I2C_CON_LASTACK);
    qtest_writel(qts, base + RK3X_I2C_MRXCNT, len);

    g_assert_cmphex(qtest_readl(qts, base + RK3X_I2C_IPD) &
                    RK3X_I2C_INT_MBRF, ==, RK3X_I2C_INT_MBRF);
    for (i = 0; i < len; i++) {
        data[i] = (qtest_readl(qts, base + RK3X_I2C_RXBUFFER +
                            4 * (i / 4)) >> (8 * (i % 4))) & 0xff;
    }

    qtest_writel(qts, base + RK3X_I2C_CON,
        RK3X_I2C_CON_EN | RK3X_I2C_CON_STOP);
    qtest_writel(qts, base + RK3X_I2C_IPD, 0xff);
}

/*
 * Route the HYM8563 active-low IRQ through GPIO0_B0 as a level interrupt.
 * The IOC and GPIO registers are reset by qtest_system_reset(), so this
 * helper must be called again after a system reset if the GPIO/GIC path is
 * to be observed.
 */
static void rock5b_rtc_irq_setup(QTestState *qts)
{
    const uint32_t gpio_b0 = BIT(8);

    /* IOC: enable the GPIO0_B0 pad input and its pull-up. */
    qtest_writel(qts, ROCK5B_IOC_PMU1_BASE + ROCK5B_IOC_GPIO0B_IE,
                 ((uint32_t)BIT(0) << 16) | BIT(0));
    qtest_writel(qts, ROCK5B_IOC_PMU1_BASE + ROCK5B_IOC_GPIO0B_PULL,
                 ((uint32_t)3 << 16) | 3);

    /* GPIO0_B0: level-sensitive, active-low, unmasked and enabled. */
    qtest_writel(qts, ROCK5B_GPIO0_BASE + ROCK5B_GPIO_INT_TYPE_L,
                 ((uint32_t)gpio_b0 << 16) | 0);
    qtest_writel(qts, ROCK5B_GPIO0_BASE + ROCK5B_GPIO_INT_POLARITY_L,
                 ((uint32_t)gpio_b0 << 16) | 0);
    qtest_writel(qts, ROCK5B_GPIO0_BASE + ROCK5B_GPIO_INT_MASK_L,
                 ((uint32_t)gpio_b0 << 16) | 0);
    qtest_writel(qts, ROCK5B_GPIO0_BASE + ROCK5B_GPIO_INT_EN_L,
                 ((uint32_t)gpio_b0 << 16) | gpio_b0);
}

static void test_i2c6_rtc_write(void)
{
    if (!rock5b_qtest_require_device("hym8563")) {
        return;
    }
    QTestState *qts = qtest_init(
        "-machine rock-5b -m 128M -smp 8 "
        "-serial null -display none"
    );
    const uint32_t base = rock5b_i2c_bases[6];

    qtest_writel(qts, base + RK3X_I2C_TXBUFFER, 0xa2 | (0x00 << 8));
    qtest_writel(qts, base + RK3X_I2C_CON,
            RK3X_I2C_CON_EN | RK3X_I2C_CON_START |
                 RK3X_I2C_CON_ACTACK);
    qtest_writel(qts, base + RK3X_I2C_MTXCNT, 2);

    g_assert_cmphex(qtest_readl(qts, base + RK3X_I2C_IPD) &
                    RK3X_I2C_INT_MBTF, ==, RK3X_I2C_INT_MBTF);
    g_assert_cmphex(qtest_readl(qts, base + RK3X_I2C_IPD) &
                    RK3X_I2C_INT_NAKRCV, ==, 0);
    g_assert_cmphex(qtest_readl(qts, base + RK3X_I2C_FCNT), ==, 2);

    qtest_writel(qts, base + RK3X_I2C_CON, RK3X_I2C_CON_EN | RK3X_I2C_CON_STOP);
    g_assert_cmphex(qtest_readl(qts, base + RK3X_I2C_IPD) &
                    RK3X_I2C_INT_STOP, ==, RK3X_I2C_INT_STOP);

    qtest_writel(qts, base + RK3X_I2C_IPD, 0xff);
    qtest_quit(qts);
}

static void test_i2c6_rtc_irq(void)
{
    QTestState *qts = qtest_init("-machine rock-5b -m 128M -smp 8 "
                                            "-serial null -display none");
    const uint32_t base = rock5b_i2c_bases[6];
    const uint32_t gpio_b0 = BIT(8);
    qtest_writel(qts, ROCK5B_IOC_PMU1_BASE + ROCK5B_IOC_GPIO0B_IE,
            BIT(0) << 16 | BIT(0));
    qtest_writel(qts, ROCK5B_IOC_PMU1_BASE + ROCK5B_IOC_GPIO0B_PULL,
            (3 << 16) | 3);

    g_assert_true(qtest_readl(qts, ROCK5B_GPIO0_BASE +
                ROCK5B_GPIO_EXT_PORT_L) & gpio_b0);

    qtest_writel(qts, base + RK3X_I2C_TXBUFFER,
            0xa2 | (0x01 << 8) | (0x0a << 16));
    qtest_writel(qts, base + RK3X_I2C_CON,
            RK3X_I2C_CON_EN | RK3X_I2C_CON_START | RK3X_I2C_CON_ACTACK);
    qtest_writel(qts, base + RK3X_I2C_MTXCNT, 3);

    g_assert_cmphex(qtest_readl(qts, base + RK3X_I2C_IPD) &
                    RK3X_I2C_INT_MBTF, ==, RK3X_I2C_INT_MBTF);
    g_assert_false(qtest_readl(qts, ROCK5B_GPIO0_BASE +
                                ROCK5B_GPIO_EXT_PORT_L) & gpio_b0);

    qtest_writel(qts, base + RK3X_I2C_IPD, 0xff);
    qtest_quit(qts);
}

static void test_i2c6_rtc_read(void)
{
    QTestState *qts = qtest_init("-machine rock-5b"
                                  " -smp 8 -m 128M");
    const uint32_t base = rock5b_i2c_bases[6];
    static const uint8_t date[8] = {
        0x02, 0x45, 0x30, 0x11, 0x07, 0x06, 0x03, 0x26,
    };
    uint32_t i;

    qtest_writel(qts, base + RK3X_I2C_TXBUFFER,
                 0xa2 | (date[0] << 8) | (date[1] << 16) |
                 (date[2] << 24));
    qtest_writel(qts, base + RK3X_I2C_TXBUFFER + 4,
                 date[3] | (date[4] << 8) | (date[5] << 16) | (date[6] << 24));
    qtest_writel(qts, base + RK3X_I2C_TXBUFFER + 8, date[7]);
    qtest_writel(qts, base + RK3X_I2C_CON,
                 RK3X_I2C_CON_EN | RK3X_I2C_CON_START | RK3X_I2C_CON_ACTACK);
    qtest_writel(qts, base + RK3X_I2C_MTXCNT, 9);

    g_assert_cmphex(qtest_readl(qts, base + RK3X_I2C_IPD) & RK3X_I2C_INT_MBTF,
                    ==, RK3X_I2C_INT_MBTF);
    qtest_writel(qts, base + RK3X_I2C_CON, RK3X_I2C_CON_EN | RK3X_I2C_CON_STOP);
    qtest_writel(qts, base + RK3X_I2C_IPD, 0xff);

    qtest_writel(qts, base + RK3X_I2C_MRXADDR, 0xa2);
    qtest_writel(qts, base + RK3X_I2C_MRXRADDR, HYM8563_SEC | (1u << 24));
    qtest_writel(qts, base + RK3X_I2C_CON1,
                 RK3X_I2C_CON1_AUTO_STOP |
                 RK3X_I2C_CON1_NACK_AUTO_STOP);
    qtest_writel(qts, base + RK3X_I2C_CON,
                 RK3X_I2C_CON_EN | RK3X_I2C_CON_MOD_REGISTER_TX |
                 RK3X_I2C_CON_START | RK3X_I2C_CON_LASTACK |
                 RK3X_I2C_CON_ACTACK);
    qtest_writel(qts, base + RK3X_I2C_MRXCNT, 7);

    g_assert_cmphex(qtest_readl(qts, base + RK3X_I2C_IPD) & RK3X_I2C_INT_MBRF,
                    ==, RK3X_I2C_INT_MBRF);
    g_assert_cmphex(qtest_readl(qts, base + RK3X_I2C_IPD) & RK3X_I2C_INT_STOP,
                    ==, 0);
    g_assert_cmphex(qtest_readl(qts, base + RK3X_I2C_IPD) & RK3X_I2C_INT_NAKRCV,
                    ==, 0);
    for (i = 0; i < 7; i++) {
        uint8_t byte = (qtest_readl(qts, base + RK3X_I2C_RXBUFFER + 4 * (i / 4))
                        >> (8 * (i % 4))) & 0xff;

        g_assert_cmphex(byte, ==, date[i + 1]);
    }

    qtest_writel(qts, base + RK3X_I2C_CON,
                 RK3X_I2C_CON_EN | RK3X_I2C_CON_STOP);
    g_assert_cmphex(qtest_readl(qts, base + RK3X_I2C_IPD) & RK3X_I2C_INT_STOP,
                    ==, RK3X_I2C_INT_STOP);

    qtest_writel(qts, base + RK3X_I2C_IPD, 0xff);
    qtest_quit(qts);
}

static void test_i2c6_rtc_time_advance(void)
{
    QTestState *qts = qtest_init(
        "-machine rock-5b -m 128M -smp 8 "
                    "-serial null -display none "
                    "-rtc base=2026-01-01T00:00:00,clock=vm");
    const uint32_t base = rock5b_i2c_bases[6];

    uint8_t rtc_time[7];

    rock5b_rtc_read_regs(qts, base, HYM8563_SEC, rtc_time, sizeof(rtc_time));
    g_assert_cmphex(rtc_time[0], ==, 0x00);

    qtest_clock_step(qts, NANOSECONDS_PER_SECOND);

    rock5b_rtc_read_regs(qts, base, HYM8563_SEC, rtc_time, sizeof(rtc_time));
    g_assert_cmphex(rtc_time[0], ==, 0x01);

    qtest_quit(qts);
}

static void test_i2c6_rtc_date_rollover(void)
{
    QTestState *qts = qtest_init(
        "-machine rock-5b -m 128M -smp 8 "
        "-serial null -display none "
        "-rtc base=2026-12-31T23:59:59,clock=vm");

        const uint32_t base = rock5b_i2c_bases[6];
        uint8_t rtc_time[7];

        rock5b_rtc_read_regs(qts, base, HYM8563_SEC, rtc_time,
                        sizeof(rtc_time));
        g_assert_cmphex(rtc_time[0], ==, 0x59);
        g_assert_cmphex(rtc_time[1], ==, 0x59);
        g_assert_cmphex(rtc_time[2], ==, 0x23);
        g_assert_cmphex(rtc_time[3], ==, 0x31);
        g_assert_cmphex(rtc_time[5], ==, 0x12);
        g_assert_cmphex(rtc_time[6], ==, 0x26);

        qtest_clock_step(qts, NANOSECONDS_PER_SECOND);
        rock5b_rtc_read_regs(qts, base, HYM8563_SEC, rtc_time,
                        sizeof(rtc_time));

        g_assert_cmphex(rtc_time[0], ==, 0x00);
        g_assert_cmphex(rtc_time[1], ==, 0x00);
        g_assert_cmphex(rtc_time[2], ==, 0x00);
        g_assert_cmphex(rtc_time[3], ==, 0x01);
        g_assert_cmphex(rtc_time[5], ==, 0x01);
        g_assert_cmphex(rtc_time[6], ==, 0x27);

        qtest_quit(qts);
}

static void test_i2c6_rtc_century_rollover(void)
{
    QTestState *qts = qtest_init(
        "-machine rock-5b -m 128M -smp 8 "
        "-serial null -display none "
        "-rtc base=2099-12-31T23:59:59,clock=vm");
    const uint32_t base = rock5b_i2c_bases[6];
    uint8_t rtc_time[7];

    rock5b_rtc_read_regs(qts, base, HYM8563_SEC, rtc_time,
                         sizeof(rtc_time));
    g_assert_cmphex(rtc_time[0], ==, 0x59);
    g_assert_cmphex(rtc_time[1], ==, 0x59);
    g_assert_cmphex(rtc_time[2], ==, 0x23);
    g_assert_cmphex(rtc_time[3], ==, 0x31);
    g_assert_cmphex(rtc_time[5], ==, 0x12);
    g_assert_cmphex(rtc_time[6], ==, 0x99);

    qtest_clock_step(qts, NANOSECONDS_PER_SECOND);

    rock5b_rtc_read_regs(qts, base, HYM8563_SEC, rtc_time,
                         sizeof(rtc_time));
    g_assert_cmphex(rtc_time[0], ==, 0x00);
    g_assert_cmphex(rtc_time[1], ==, 0x00);
    g_assert_cmphex(rtc_time[2], ==, 0x00);
    g_assert_cmphex(rtc_time[3], ==, 0x01);
    g_assert_cmphex(rtc_time[5], ==, 0x81); /* CENT | January */
    g_assert_cmphex(rtc_time[6], ==, 0x00);

    qtest_quit(qts);
}

static void test_i2c6_rtc_alarm(void)
{
    QTestState *qts = qtest_init(
        "-machine rock-5b -m 128M -smp 8 "
        "-serial null -display none "
        "-rtc base=2026-12-31T23:34:00,clock=vm");
    const uint32_t base = rock5b_i2c_bases[6];
    const uint32_t gpio_b0 = BIT(8);


    rock5b_rtc_irq_setup(qts);

    qtest_irq_intercept_in(qts, "/machine/soc/gic");
    g_assert_false(qtest_get_irq(qts, ROCK5B_GPIO0_SPI));

    uint8_t alarm[4] = {
        0x34,
        0x80,
        0x80,
        0x80,
    };

    rock5b_rtc_write_regs(qts, base, HYM8563_ALARM_MIN,
                    alarm, sizeof(alarm));
    rock5b_rtc_write_regs(qts, base, HYM8563_CTL2,
                    (uint8_t[]){ 0x02 }, 1);

    qtest_clock_step(qts, NANOSECONDS_PER_SECOND);
    g_assert_false(qtest_readl(qts, ROCK5B_GPIO0_BASE +
                           ROCK5B_GPIO_EXT_PORT_L) & gpio_b0);
    g_assert_true(qtest_readl(qts, ROCK5B_GPIO0_BASE +
                          ROCK5B_GPIO_INT_STATUS_L) & gpio_b0);
    g_assert_true(qtest_get_irq(qts, ROCK5B_GPIO0_SPI));

    uint8_t disable = 0x80;
    rock5b_rtc_write_regs(qts, base, HYM8563_ALARM_MIN,
                    &disable, 1);

    rock5b_rtc_write_regs(qts, base, HYM8563_CTL2,
                    (uint8_t[]){ 0x00 }, 1);

    g_assert_true(qtest_readl(qts, ROCK5B_GPIO0_BASE +
                          ROCK5B_GPIO_EXT_PORT_L) & gpio_b0);
    g_assert_false(qtest_readl(qts, ROCK5B_GPIO0_BASE +
                           ROCK5B_GPIO_INT_STATUS_L) & gpio_b0);
    g_assert_false(qtest_get_irq(qts, ROCK5B_GPIO0_SPI));

    qtest_quit(qts);
}

static void test_i2c6_rtc_reset(void)
{
    QTestState *qts = qtest_init(
        "-machine rock-5b -m 128M -smp 8 "
        "-serial null -display none "
        "-rtc base=2026-01-01T00:34:00,clock=vm");
    const uint32_t base = rock5b_i2c_bases[6];
    const uint32_t gpio_b0 = BIT(8);
    uint8_t ctl2;
    rock5b_rtc_irq_setup(qts);

    qtest_irq_intercept_in(qts, "/machine/soc/gic");
    g_assert_false(qtest_get_irq(qts, ROCK5B_GPIO0_SPI));

    uint8_t alarm[4] = {
    0x34,
    0x80,
    0x80,
    0x80,
    };

    rock5b_rtc_write_regs(qts, base, HYM8563_ALARM_MIN, alarm, sizeof(alarm));
    rock5b_rtc_write_regs(qts, base, HYM8563_CTL2, (uint8_t[]){ 0x02 }, 1);

    qtest_clock_step(qts, NANOSECONDS_PER_SECOND);
    g_assert_false(qtest_readl(qts, ROCK5B_GPIO0_BASE +
                           ROCK5B_GPIO_EXT_PORT_L) & gpio_b0);
    g_assert_true(qtest_readl(qts, ROCK5B_GPIO0_BASE +
                          ROCK5B_GPIO_INT_STATUS_L) & gpio_b0);
    g_assert_true(qtest_get_irq(qts, ROCK5B_GPIO0_SPI));

    qtest_system_reset(qts);

    rock5b_rtc_read_regs(qts, base, HYM8563_CTL2, &ctl2, 1);
    g_assert_cmphex(ctl2 & (BIT(3) | BIT(1)), ==, 0);

    rock5b_rtc_irq_setup(qts);
    g_assert_true(qtest_readl(qts, ROCK5B_GPIO0_BASE +
                              ROCK5B_GPIO_EXT_PORT_L) & gpio_b0);
    g_assert_false(qtest_readl(qts, ROCK5B_GPIO0_BASE +
                               ROCK5B_GPIO_INT_STATUS_L) & gpio_b0);
    g_assert_false(qtest_get_irq(qts, ROCK5B_GPIO0_SPI));
    qtest_quit(qts);
}

static void test_i2c_real_devices(void)
{
    const uint32_t base0 = 0xfd880000;
    const uint32_t base1 = 0xfea90000;
    uint32_t fcnt0;

    if (!rock5b_qtest_require_device("tmp105")) {
        return;
    }

    QTestState *qts = qtest_init(
        "-machine rock-5b -m 128M -smp 8 "
        "-device tmp105,bus=i2c0-bus,address=0x48 "
        "-device tmp105,bus=i2c1-bus,address=0x49");

    g_assert_cmphex(qtest_readl(qts, base1 + RK3X_I2C_IPD), ==, 0);
    g_assert_cmphex(qtest_readl(qts, base1 + RK3X_I2C_FCNT), ==, 0);

    rock5b_i2c_write_config(qts, base0, 0x90, 0x60);
    g_assert_cmphex(qtest_readl(qts, base1 + RK3X_I2C_IPD), ==, 0);
    g_assert_cmphex(qtest_readl(qts, base1 + RK3X_I2C_FCNT), ==, 0);
    g_assert_cmphex(rock5b_i2c_read_config(qts, base0, 0x90), ==, 0x60);
    g_assert_cmphex(qtest_readl(qts, base1 + RK3X_I2C_IPD), ==, 0);
    g_assert_cmphex(qtest_readl(qts, base1 + RK3X_I2C_FCNT), ==, 0);

    fcnt0 = qtest_readl(qts, base0 + RK3X_I2C_FCNT);
    rock5b_i2c_write_config(qts, base1, 0x92, 0x20);
    g_assert_cmphex(rock5b_i2c_read_config(qts, base1, 0x92), ==, 0x20);
    g_assert_cmphex(qtest_readl(qts, base0 + RK3X_I2C_IPD), ==, 0);
    g_assert_cmphex(qtest_readl(qts, base0 + RK3X_I2C_FCNT), ==, fcnt0);

    qtest_quit(qts);
}

static void rock5b_i2c_trigger_nack(QTestState *qts, uint32_t base,
                                    uint32_t con1)
{
    qtest_writel(qts, base + RK3X_I2C_TXBUFFER, 0xfe);
    qtest_writel(qts, base + RK3X_I2C_CON1, con1);
    qtest_writel(qts, base + RK3X_I2C_CON,
                 RK3X_I2C_CON_EN | RK3X_I2C_CON_START |
                 RK3X_I2C_CON_ACTACK);
    qtest_writel(qts, base + RK3X_I2C_MTXCNT, 1);
}

static void test_i2c_nack_recovery(void)
{
    const uint32_t base = 0xfd880000;

    if (!rock5b_qtest_require_device("tmp105")) {
        return;
    }

    QTestState *qts = qtest_init(
        "-machine rock-5b -m 128M -smp 8 "
        "-device tmp105,bus=i2c0-bus,address=0x48");

    rock5b_i2c_trigger_nack(qts, base,
                            RK3X_I2C_CON1_AUTO_STOP |
                            RK3X_I2C_CON1_TX_END_AUTO_STOP |
                            RK3X_I2C_CON1_NACK_AUTO_STOP);
    g_assert_cmphex(qtest_readl(qts, base + RK3X_I2C_IPD) &
                    RK3X_I2C_INT_NAKRCV, ==, RK3X_I2C_INT_NAKRCV);
    g_assert_cmphex(qtest_readl(qts, base + RK3X_I2C_IPD) &
                    RK3X_I2C_INT_STOP, ==, RK3X_I2C_INT_STOP);

    qtest_writel(qts, base + RK3X_I2C_IPD, 0xff);
    g_assert_cmphex(qtest_readl(qts, base + RK3X_I2C_IPD), ==, 0);
    qtest_writel(qts, base + RK3X_I2C_CON1, 0);

    /*
     * Match the Linux rk3x-i2c state machine: CON.START is a separate
     * interrupt, and a NACK without CON1 auto-stop is completed by a
     * software STOP even though the data state has already returned idle.
     */
    qtest_writel(qts, base + RK3X_I2C_IEN, RK3X_I2C_INT_START);
    qtest_writel(qts, base + RK3X_I2C_CON,
                 RK3X_I2C_CON_EN | RK3X_I2C_CON_START |
                 RK3X_I2C_CON_ACTACK);
    g_assert_cmphex(qtest_readl(qts, base + RK3X_I2C_IPD) &
                    RK3X_I2C_INT_START, ==, RK3X_I2C_INT_START);
    qtest_writel(qts, base + RK3X_I2C_IPD, RK3X_I2C_INT_START);
    qtest_writel(qts, base + RK3X_I2C_CON, RK3X_I2C_CON_EN);
    qtest_writel(qts, base + RK3X_I2C_TXBUFFER, 0xfe);
    qtest_writel(qts, base + RK3X_I2C_MTXCNT, 1);
    g_assert_cmphex(qtest_readl(qts, base + RK3X_I2C_IPD) &
                    RK3X_I2C_INT_NAKRCV, ==, RK3X_I2C_INT_NAKRCV);
    g_assert_cmphex(qtest_readl(qts, base + RK3X_I2C_IPD) &
                    RK3X_I2C_INT_STOP, ==, 0);

    qtest_writel(qts, base + RK3X_I2C_IPD, RK3X_I2C_INT_NAKRCV);
    qtest_writel(qts, base + RK3X_I2C_IEN, RK3X_I2C_INT_STOP);
    qtest_writel(qts, base + RK3X_I2C_CON,
                 RK3X_I2C_CON_EN | RK3X_I2C_CON_STOP);
    g_assert_cmphex(qtest_readl(qts, base + RK3X_I2C_IPD) &
                    RK3X_I2C_INT_STOP, ==, RK3X_I2C_INT_STOP);
    qtest_writel(qts, base + RK3X_I2C_IPD, 0xff);
    qtest_writel(qts, base + RK3X_I2C_IEN, 0);

    rock5b_i2c_write_config(qts, base, 0x90, 0x40);
    g_assert_cmphex(rock5b_i2c_read_config(qts, base, 0x90), ==, 0x40);
    g_assert_cmphex(qtest_readl(qts, base + RK3X_I2C_IPD) &
                    RK3X_I2C_INT_NAKRCV, ==, 0);

    qtest_quit(qts);
}

static void test_i2c_con1_auto_stop(void)
{
    const uint32_t base = 0xfd880000;

    QTestState *qts = qtest_init(
        "-machine rock-5b -m 128M -smp 8 -serial null -display none");

    /* NACK_AUTO_STOP is ignored while CON1.AUTO_STOP is clear. */
    rock5b_i2c_trigger_nack(qts, base,
                            RK3X_I2C_CON1_TX_END_AUTO_STOP |
                            RK3X_I2C_CON1_NACK_AUTO_STOP);
    g_assert_cmphex(qtest_readl(qts, base + RK3X_I2C_IPD) &
                    RK3X_I2C_INT_NAKRCV, ==, RK3X_I2C_INT_NAKRCV);
    g_assert_cmphex(qtest_readl(qts, base + RK3X_I2C_IPD) &
                    RK3X_I2C_INT_STOP, ==, 0);

    /* AUTO_STOP enables NACK_AUTO_STOP. */
    qtest_writel(qts, base + RK3X_I2C_IPD, 0xff);
    rock5b_i2c_trigger_nack(qts, base,
                            RK3X_I2C_CON1_AUTO_STOP |
                            RK3X_I2C_CON1_NACK_AUTO_STOP);
    g_assert_cmphex(qtest_readl(qts, base + RK3X_I2C_IPD) &
                    RK3X_I2C_INT_NAKRCV, ==, RK3X_I2C_INT_NAKRCV);
    g_assert_cmphex(qtest_readl(qts, base + RK3X_I2C_IPD) &
                    RK3X_I2C_INT_STOP, ==, RK3X_I2C_INT_STOP);

    /*
     * NACK_AUTO_STOP remains required for STOP.  ACTACK alone ends the bus
     * transfer after reporting NAKRCV.
     */
    qtest_writel(qts, base + RK3X_I2C_IPD, 0xff);
    rock5b_i2c_trigger_nack(qts, base,
                            RK3X_I2C_CON1_AUTO_STOP |
                            RK3X_I2C_CON1_TX_END_AUTO_STOP);
    g_assert_cmphex(qtest_readl(qts, base + RK3X_I2C_IPD) &
                    RK3X_I2C_INT_NAKRCV, ==, RK3X_I2C_INT_NAKRCV);
    g_assert_cmphex(qtest_readl(qts, base + RK3X_I2C_IPD) &
                    RK3X_I2C_INT_STOP, ==, 0);

    qtest_quit(qts);
}

static void test_i2c_con1_tx_end_auto_stop(void)
{
    const uint32_t base = 0xfd880000;

    if (!rock5b_qtest_require_device("tmp105")) {
        return;
    }

    QTestState *qts = qtest_init(
        "-machine rock-5b -m 128M -smp 8 "
        "-device tmp105,bus=i2c0-bus,address=0x48");

    /* TX_END_AUTO_STOP is ignored while CON1.AUTO_STOP is clear. */
    qtest_writel(qts, base + RK3X_I2C_CON1,
                 RK3X_I2C_CON1_TX_END_AUTO_STOP);
    qtest_writel(qts, base + RK3X_I2C_TXBUFFER, 0x90);
    qtest_writel(qts, base + RK3X_I2C_CON,
                 RK3X_I2C_CON_EN | RK3X_I2C_CON_START |
                 RK3X_I2C_CON_ACTACK);
    qtest_writel(qts, base + RK3X_I2C_MTXCNT, 1);
    g_assert_cmphex(qtest_readl(qts, base + RK3X_I2C_IPD) &
                    RK3X_I2C_INT_MBTF, ==, RK3X_I2C_INT_MBTF);
    g_assert_cmphex(qtest_readl(qts, base + RK3X_I2C_IPD) &
                    RK3X_I2C_INT_STOP, ==, 0);

    /* AUTO_STOP also enables TX_END_AUTO_STOP without a NAK. */
    qtest_writel(qts, base + RK3X_I2C_IPD, RK3X_I2C_INT_MBTF);
    qtest_writel(qts, base + RK3X_I2C_CON1,
                 RK3X_I2C_CON1_AUTO_STOP |
                 RK3X_I2C_CON1_TX_END_AUTO_STOP);
    qtest_writel(qts, base + RK3X_I2C_TXBUFFER, 0x90);
    qtest_writel(qts, base + RK3X_I2C_CON,
                 RK3X_I2C_CON_EN | RK3X_I2C_CON_START |
                 RK3X_I2C_CON_ACTACK);
    qtest_writel(qts, base + RK3X_I2C_MTXCNT, 1);
    g_assert_cmphex(qtest_readl(qts, base + RK3X_I2C_IPD) &
                    RK3X_I2C_INT_STOP, ==, RK3X_I2C_INT_STOP);

    qtest_quit(qts);
}

static void test_i2c_actack_tx_nack(void)
{
    const uint32_t base = 0xfd880000;

    QTestState *qts = qtest_init(
        "-machine rock-5b -m 128M -smp 8 -serial null -display none");

    /*
     * ACTACK clear ignores the NAK and completes the byte count.  NAKRCV and
     * MBTF are both observable, matching the Linux I2C_M_IGNORE_NAK path.
     */
    qtest_writel(qts, base + RK3X_I2C_CON1, 0);
    qtest_writel(qts, base + RK3X_I2C_TXBUFFER, 0xfe);
    qtest_writel(qts, base + RK3X_I2C_CON,
                 RK3X_I2C_CON_EN | RK3X_I2C_CON_START);
    qtest_writel(qts, base + RK3X_I2C_MTXCNT, 1);
    g_assert_cmphex(qtest_readl(qts, base + RK3X_I2C_IPD) &
                    RK3X_I2C_INT_NAKRCV, ==, RK3X_I2C_INT_NAKRCV);
    g_assert_cmphex(qtest_readl(qts, base + RK3X_I2C_IPD) &
                    RK3X_I2C_INT_MBTF, ==, RK3X_I2C_INT_MBTF);
    g_assert_cmphex(qtest_readl(qts, base + RK3X_I2C_IPD) &
                    RK3X_I2C_INT_STOP, ==, 0);

    qtest_quit(qts);
}

static void test_i2c_actack_rx_nack(void)
{
    const uint32_t base = 0xfd880000;

    QTestState *qts = qtest_init(
        "-machine rock-5b -m 128M -smp 8 -serial null -display none");

    /* ACTACK clear also ignores a read-address NAK and completes RXCNT. */
    qtest_writel(qts, base + RK3X_I2C_CON1, 0);
    qtest_writel(qts, base + RK3X_I2C_MRXADDR, 0xfe);
    qtest_writel(qts, base + RK3X_I2C_MRXRADDR, 0);
    qtest_writel(qts, base + RK3X_I2C_CON,
                 RK3X_I2C_CON_EN | RK3X_I2C_CON_MOD_RX |
                 RK3X_I2C_CON_START);
    qtest_writel(qts, base + RK3X_I2C_MRXCNT, 1);
    g_assert_cmphex(qtest_readl(qts, base + RK3X_I2C_IPD) &
                    RK3X_I2C_INT_NAKRCV, ==, RK3X_I2C_INT_NAKRCV);
    g_assert_cmphex(qtest_readl(qts, base + RK3X_I2C_IPD) &
                    RK3X_I2C_INT_MBRF, ==, RK3X_I2C_INT_MBRF);
    g_assert_cmphex(qtest_readl(qts, base + RK3X_I2C_IPD) &
                    RK3X_I2C_INT_STOP, ==, 0);

    qtest_quit(qts);
}

static void test_i2c_actack_address_phase(void)
{
    const uint32_t base = 0xfd880000;
    uint8_t value;

    if (!rock5b_qtest_require_device("tmp105")) {
        return;
    }

    QTestState *qts = qtest_init(
        "-machine rock-5b -m 128M -smp 8 "
        "-device tmp105,bus=i2c0-bus,address=0x48");

    /*
     * Address NACK must consume the address phase even while ACTACK is
     * clear.  The payload beginning with 0x90, 0x01, 0x60 must not be
     * reinterpreted as a new transfer to the TMP105 at 0x48.
     */
    rock5b_i2c_write_config(qts, base, 0x90, 0x20);
    g_assert_cmphex(rock5b_i2c_read_config(qts, base, 0x90), ==, 0x20);

    qtest_writel(qts, base + RK3X_I2C_CON1, 0);
    for (unsigned int i = 0; i < RK3X_I2C_FIFO_SIZE / 4; i++) {
        qtest_writel(qts, base + RK3X_I2C_TXBUFFER + i * 4,
                     i ? 0 : 0xfe);
    }
    qtest_writel(qts, base + RK3X_I2C_CON,
                 RK3X_I2C_CON_EN | RK3X_I2C_CON_START);
    qtest_writel(qts, base + RK3X_I2C_MTXCNT, RK3X_I2C_FIFO_SIZE);
    g_assert_cmphex(qtest_readl(qts, base + RK3X_I2C_IPD) &
                    RK3X_I2C_INT_NAKRCV, ==, RK3X_I2C_INT_NAKRCV);
    g_assert_cmphex(qtest_readl(qts, base + RK3X_I2C_IPD) &
                    RK3X_I2C_INT_MBTF, ==, RK3X_I2C_INT_MBTF);

    /* Clear MBTF so the next segment has to complete independently. */
    qtest_writel(qts, base + RK3X_I2C_IPD, RK3X_I2C_INT_MBTF);
    qtest_writel(qts, base + RK3X_I2C_TXBUFFER,
                 0x90 | (0x01 << 8) | (0x60 << 16));
    qtest_writel(qts, base + RK3X_I2C_MTXCNT, 3);
    g_assert_cmphex(qtest_readl(qts, base + RK3X_I2C_IPD) &
                    RK3X_I2C_INT_MBTF, ==, RK3X_I2C_INT_MBTF);
    qtest_writel(qts, base + RK3X_I2C_CON,
                 RK3X_I2C_CON_EN | RK3X_I2C_CON_STOP);
    qtest_writel(qts, base + RK3X_I2C_IPD, 0xff);

    value = rock5b_i2c_read_config(qts, base, 0x90);
    g_assert_cmphex(value, ==, 0x20);

    qtest_quit(qts);
}

static void test_i2c_irq_mask_clear(void)
{
    QTestState *qts = qtest_init(
        "-machine rock-5b -m 128M -smp 8 -serial null -display none");

    qtest_irq_intercept_in(qts, "/machine/soc/gic");

    for (unsigned int i = 0; i < ARRAY_SIZE(rock5b_i2c_bases); i++) {
        const uint32_t base = rock5b_i2c_bases[i];
        const unsigned int spi = rock5b_i2c_spis[i];

        qtest_writel(qts, base + RK3X_I2C_IEN, 0);
        qtest_writel(qts, base + RK3X_I2C_IPD, 0xff);
        rock5b_i2c_trigger_nack(qts, base,
                                RK3X_I2C_CON1_AUTO_STOP |
                                RK3X_I2C_CON1_TX_END_AUTO_STOP |
                                RK3X_I2C_CON1_NACK_AUTO_STOP);
        g_assert_cmphex(qtest_readl(qts, base + RK3X_I2C_IPD) &
                        RK3X_I2C_INT_NAKRCV, ==, RK3X_I2C_INT_NAKRCV);
        g_assert_false(qtest_get_irq(qts, spi));

        qtest_writel(qts, base + RK3X_I2C_IPD, 0xff);
        qtest_writel(qts, base + RK3X_I2C_IEN, RK3X_I2C_INT_NAKRCV);
        rock5b_i2c_trigger_nack(qts, base,
                                RK3X_I2C_CON1_AUTO_STOP |
                                RK3X_I2C_CON1_TX_END_AUTO_STOP |
                                RK3X_I2C_CON1_NACK_AUTO_STOP);
        g_assert_true(qtest_get_irq(qts, spi));

        for (unsigned int j = 0; j < ARRAY_SIZE(rock5b_i2c_spis); j++) {
            if (j != i) {
                g_assert_false(qtest_get_irq(qts, rock5b_i2c_spis[j]));
            }
        }

        qtest_writel(qts, base + RK3X_I2C_IPD,
                     RK3X_I2C_INT_NAKRCV | RK3X_I2C_INT_STOP);
        g_assert_false(qtest_get_irq(qts, spi));
        qtest_writel(qts, base + RK3X_I2C_IEN, 0);
    }

    qtest_quit(qts);
}

static void test_i2c_reset_recovery(void)
{
    const uint32_t base = rock5b_i2c_bases[1];
    const unsigned int spi = rock5b_i2c_spis[1];
    const uint32_t mask = CRU_I2C1_SCLK << 16;
    const uint32_t start = RK3X_I2C_CON_EN | RK3X_I2C_CON_START |
                          RK3X_I2C_CON_ACTACK;

    if (!rock5b_qtest_require_device("tmp105")) {
        return;
    }

    QTestState *qts = qtest_init(
        "-machine rock-5b -m 128M -smp 8 "
        "-device tmp105,bus=i2c1-bus,address=0x48");

    qtest_irq_intercept_in(qts, "/machine/soc/gic");
    qtest_writel(qts, base + RK3X_I2C_IEN, RK3X_I2C_INT_MBTF);
    qtest_writel(qts, base + RK3X_I2C_TXBUFFER,
                 0x90 | (TMP105_REG_CONFIG << 8) | (0x60 << 16));
    qtest_writel(qts, ROCK5B_CRU_BASE + CRU_CLKGATE11, mask | CRU_I2C1_SCLK);
    qtest_writel(qts, base + RK3X_I2C_CON, start);
    qtest_writel(qts, base + RK3X_I2C_MTXCNT, 3);
    g_assert_cmphex(qtest_readl(qts, base + RK3X_I2C_IPD), ==, 0);
    g_assert_false(qtest_get_irq(qts, spi));

    qtest_writel(qts, ROCK5B_CRU_BASE + CRU_CLKGATE11, mask);
    qtest_writel(qts, base + RK3X_I2C_CON, start);
    qtest_writel(qts, base + RK3X_I2C_MTXCNT, 3);
    g_assert_true(qtest_get_irq(qts, spi));

    qtest_writel(qts, ROCK5B_CRU_BASE + CRU_SOFTRST11, mask | CRU_I2C1_SCLK);
    qtest_writel(qts, base + RK3X_I2C_IEN, RK3X_I2C_INT_START);
    qtest_writel(qts, base + RK3X_I2C_TXBUFFER, 0x90);
    g_assert_false(qtest_get_irq(qts, spi));
    qtest_writel(qts, ROCK5B_CRU_BASE + CRU_SOFTRST11, mask);
    g_assert_cmphex(qtest_readl(qts, base + RK3X_I2C_CON) &
                    RK3X_I2C_VERSION_MASK, ==, RK3X_I2C_VERSION);
    g_assert_cmphex(qtest_readl(qts, base + RK3X_I2C_IEN), ==, 0);
    g_assert_cmphex(qtest_readl(qts, base + RK3X_I2C_IPD), ==, 0);
    g_assert_cmphex(qtest_readl(qts, base + RK3X_I2C_FCNT), ==, 0);
    g_assert_cmphex(qtest_readl(qts, base + RK3X_I2C_TXBUFFER), ==, 0);
    g_assert_false(qtest_get_irq(qts, spi));

    g_assert_cmphex(rock5b_i2c_read_config(qts, base, 0x90), ==, 0x60);
    rock5b_i2c_write_config(qts, base, 0x90, 0x20);
    g_assert_cmphex(rock5b_i2c_read_config(qts, base, 0x90), ==, 0x20);

    qtest_quit(qts);
}

static void test_i2c_reset_isolation(void)
{
    if (!rock5b_qtest_require_device("tmp105")) {
        return;
    }

    QTestState *qts = qtest_init(
        "-machine rock-5b -m 128M -smp 8 "
        "-device tmp105,bus=i2c0-bus,address=0x48 "
        "-device tmp105,bus=i2c1-bus,address=0x48 "
        "-device tmp105,bus=i2c2-bus,address=0x48 "
        "-device tmp105,bus=i2c3-bus,address=0x48 "
        "-device tmp105,bus=i2c4-bus,address=0x48 "
        "-device tmp105,bus=i2c5-bus,address=0x48 "
        "-device tmp105,bus=i2c6-bus,address=0x48 "
        "-device tmp105,bus=i2c7-bus,address=0x48 "
        "-device tmp105,bus=i2c8-bus,address=0x48");

    qtest_irq_intercept_in(qts, "/machine/soc/gic");

    for (unsigned int i = 0; i < ARRAY_SIZE(rock5b_i2c_bases); i++) {
        qtest_writel(qts, rock5b_i2c_bases[i] + RK3X_I2C_TXBUFFER,
                     0x90 | (TMP105_REG_CONFIG << 8) |
                     ((0x20 + i * 3) << 16));
        qtest_writel(qts, rock5b_i2c_bases[i] + RK3X_I2C_CON,
                     RK3X_I2C_CON_EN | RK3X_I2C_CON_START |
                     RK3X_I2C_CON_ACTACK);
        qtest_writel(qts, rock5b_i2c_bases[i] + RK3X_I2C_MTXCNT, 3);
        g_assert_cmphex(qtest_readl(qts,
                                    rock5b_i2c_bases[i] + RK3X_I2C_IPD) &
                        RK3X_I2C_INT_MBTF, ==, RK3X_I2C_INT_MBTF);
    }

    qtest_writel(qts, rock5b_i2c_bases[0] + RK3X_I2C_IPD,
                 RK3X_I2C_INT_MBTF);
    g_assert_cmphex(qtest_readl(qts,
                                rock5b_i2c_bases[0] + RK3X_I2C_IPD) &
                    RK3X_I2C_INT_MBTF, ==, 0);
    g_assert_cmphex(qtest_readl(qts,
                                rock5b_i2c_bases[1] + RK3X_I2C_IPD) &
                    RK3X_I2C_INT_MBTF, ==, RK3X_I2C_INT_MBTF);

    qtest_system_reset(qts);

    for (unsigned int i = 0; i < ARRAY_SIZE(rock5b_i2c_bases); i++) {
        const uint32_t base = rock5b_i2c_bases[i];
        const unsigned int spi = rock5b_i2c_spis[i];

        g_assert_cmphex(qtest_readl(qts, base + RK3X_I2C_CON) &
                        ~RK3X_I2C_VERSION_MASK, ==, 0);
        g_assert_cmphex(qtest_readl(qts, base + RK3X_I2C_CLKDIV), ==, 1);
        g_assert_cmphex(qtest_readl(qts, base + RK3X_I2C_SCL_OE_DB),
                        ==, 0x20);
        g_assert_cmphex(qtest_readl(qts, base + RK3X_I2C_MTXCNT), ==, 0);
        g_assert_cmphex(qtest_readl(qts, base + RK3X_I2C_MRXCNT), ==, 0);
        g_assert_cmphex(qtest_readl(qts, base + RK3X_I2C_IEN), ==, 0);
        g_assert_cmphex(qtest_readl(qts, base + RK3X_I2C_IPD), ==, 0);
        g_assert_cmphex(qtest_readl(qts, base + RK3X_I2C_FCNT), ==, 0);
        g_assert_cmphex(qtest_readl(qts, base + RK3X_I2C_CON1), ==, 0);
        g_assert_false(qtest_get_irq(qts, spi));
    }

    for (unsigned int i = 0; i < ARRAY_SIZE(rock5b_i2c_bases); i++) {
        const uint8_t value = 0x20 + i * 3;

        rock5b_i2c_write_config(qts, rock5b_i2c_bases[i], 0x90, value);
        g_assert_cmphex(rock5b_i2c_read_config(qts, rock5b_i2c_bases[i],
                                              0x90), ==, value);
    }

    qtest_quit(qts);
}

static void rock5b_i2c_fill_buffer(QTestState *qts, uint32_t reg,
                                   const uint8_t *data, size_t len)
{
    for (size_t i = 0; i < len; i += 4) {
        uint32_t value = 0;

        for (size_t j = 0; j < 4 && i + j < len; j++) {
            value |= (uint32_t)data[i + j] << (j * 8);
        }
        qtest_writel(qts, reg + i, value);
    }
}

static void rock5b_i2c_read_buffer(QTestState *qts, uint32_t reg,
                                   uint8_t *data, size_t len)
{
    for (size_t i = 0; i < len; i += 4) {
        uint32_t value = qtest_readl(qts, reg + i);

        for (size_t j = 0; j < 4 && i + j < len; j++) {
            data[i + j] = value >> (j * 8);
        }
    }
}

static void rock5b_i2c_eeprom_write(QTestState *qts, uint32_t base,
                                    const uint8_t *data, size_t len)
{
    uint8_t tx[RK3X_I2C_FIFO_SIZE] = { 0xa0, 0 };
    size_t first = MIN(len, sizeof(tx) - 2);
    size_t remain = len - first;

    memcpy(tx + 2, data, first);
    rock5b_i2c_fill_buffer(qts, base + RK3X_I2C_TXBUFFER,
                           tx, first + 2);
    qtest_writel(qts, base + RK3X_I2C_CON,
                 RK3X_I2C_CON_EN | RK3X_I2C_CON_START |
                 RK3X_I2C_CON_ACTACK);
    qtest_writel(qts, base + RK3X_I2C_MTXCNT, first + 2);
    g_assert_cmphex(qtest_readl(qts, base + RK3X_I2C_IPD) &
                    RK3X_I2C_INT_MBTF, ==, RK3X_I2C_INT_MBTF);
    g_assert_cmphex(qtest_readl(qts, base + RK3X_I2C_IPD) &
                    RK3X_I2C_INT_STOP, ==, 0);
    qtest_writel(qts, base + RK3X_I2C_IPD, RK3X_I2C_INT_MBTF);

    if (remain) {
        rock5b_i2c_fill_buffer(qts, base + RK3X_I2C_TXBUFFER,
                               data + first, remain);
        qtest_writel(qts, base + RK3X_I2C_MTXCNT, remain);
    }

    qtest_writel(qts, base + RK3X_I2C_CON,
                 RK3X_I2C_CON_EN | RK3X_I2C_CON_STOP);
    qtest_writel(qts, base + RK3X_I2C_IPD, 0xff);
}

static void test_i2c_fifo_tx(void)
{
    const uint32_t base = 0xfd880000;
    uint8_t data[33];
    uint8_t actual[31];
    uint8_t tail[2];

    if (!rock5b_qtest_require_device("at24c-eeprom")) {
        return;
    }

    QTestState *qts = qtest_init(
        "-machine rock-5b -m 128M -smp 8 "
        "-device at24c-eeprom,bus=i2c0-bus,address=0x50,"
        "rom-size=256,address-size=1");

    for (size_t i = 0; i < ARRAY_SIZE(data); i++) {
        data[i] = 0x5a + i * 7;
    }

    rock5b_i2c_eeprom_write(qts, base, data, ARRAY_SIZE(data));

    qtest_writel(qts, base + RK3X_I2C_CON1, 0);
    qtest_writel(qts, base + RK3X_I2C_MRXADDR, 0xa0);
    qtest_writel(qts, base + RK3X_I2C_MRXRADDR, 1u << 24);
    qtest_writel(qts, base + RK3X_I2C_CON,
                 RK3X_I2C_CON_EN | RK3X_I2C_CON_MOD_REGISTER_TX |
                 RK3X_I2C_CON_START | RK3X_I2C_CON_LASTACK |
                 RK3X_I2C_CON_ACTACK);
    qtest_writel(qts, base + RK3X_I2C_MRXCNT, ARRAY_SIZE(actual));
    g_assert_cmphex(qtest_readl(qts, base + RK3X_I2C_IPD) &
                    RK3X_I2C_INT_MBRF, ==, RK3X_I2C_INT_MBRF);
    rock5b_i2c_read_buffer(qts, base + RK3X_I2C_RXBUFFER,
                           actual, ARRAY_SIZE(actual));
    g_assert_cmpmem(actual, sizeof(actual), data, sizeof(actual));

    qtest_writel(qts, base + RK3X_I2C_CON,
                 RK3X_I2C_CON_EN | RK3X_I2C_CON_STOP);
    qtest_writel(qts, base + RK3X_I2C_IPD, 0xff);
    qtest_writel(qts, base + RK3X_I2C_MRXRADDR,
                 ARRAY_SIZE(actual) | (1u << 24));
    qtest_writel(qts, base + RK3X_I2C_CON,
                 RK3X_I2C_CON_EN | RK3X_I2C_CON_MOD_REGISTER_TX |
                 RK3X_I2C_CON_START | RK3X_I2C_CON_LASTACK |
                 RK3X_I2C_CON_ACTACK);
    qtest_writel(qts, base + RK3X_I2C_MRXCNT, ARRAY_SIZE(tail));
    g_assert_cmphex(qtest_readl(qts, base + RK3X_I2C_IPD) &
                    RK3X_I2C_INT_MBRF, ==, RK3X_I2C_INT_MBRF);
    rock5b_i2c_read_buffer(qts, base + RK3X_I2C_RXBUFFER,
                           tail, ARRAY_SIZE(tail));
    g_assert_cmpmem(tail, sizeof(tail), data + ARRAY_SIZE(actual),
                    sizeof(tail));

    qtest_quit(qts);
}

static void test_i2c_fifo_rx(void)
{
    const uint32_t base = 0xfd880000;
    uint8_t expected[33];
    uint8_t actual[33];

    if (!rock5b_qtest_require_device("at24c-eeprom")) {
        return;
    }

    QTestState *qts = qtest_init(
        "-machine rock-5b -m 128M -smp 8 "
        "-device at24c-eeprom,bus=i2c0-bus,address=0x50,"
        "rom-size=256,address-size=1");

    for (size_t i = 0; i < ARRAY_SIZE(expected); i++) {
        expected[i] = 0x33 + i * 5;
    }
    rock5b_i2c_eeprom_write(qts, base, expected, ARRAY_SIZE(expected));

    qtest_writel(qts, base + RK3X_I2C_MRXADDR, 0xa0);
    qtest_writel(qts, base + RK3X_I2C_MRXRADDR, 1u << 24);
    qtest_writel(qts, base + RK3X_I2C_CON,
                 RK3X_I2C_CON_EN | RK3X_I2C_CON_MOD_REGISTER_TX |
                 RK3X_I2C_CON_START | RK3X_I2C_CON_ACTACK);
    qtest_writel(qts, base + RK3X_I2C_MRXCNT, 32);
    g_assert_cmphex(qtest_readl(qts, base + RK3X_I2C_IPD) &
                    RK3X_I2C_INT_MBRF, ==, RK3X_I2C_INT_MBRF);
    g_assert_cmphex(qtest_readl(qts, base + RK3X_I2C_IPD) &
                    RK3X_I2C_INT_STOP, ==, 0);
    rock5b_i2c_read_buffer(qts, base + RK3X_I2C_RXBUFFER, actual, 32);
    qtest_writel(qts, base + RK3X_I2C_IPD, RK3X_I2C_INT_MBRF);
    qtest_writel(qts, base + RK3X_I2C_CON,
                 RK3X_I2C_CON_EN | RK3X_I2C_CON_MOD_RX |
                 RK3X_I2C_CON_LASTACK | RK3X_I2C_CON_ACTACK);
    qtest_writel(qts, base + RK3X_I2C_MRXCNT, 1);
    g_assert_cmphex(qtest_readl(qts, base + RK3X_I2C_IPD) &
                    RK3X_I2C_INT_MBRF, ==, RK3X_I2C_INT_MBRF);
    actual[32] = qtest_readl(qts, base + RK3X_I2C_RXBUFFER) & 0xff;
    qtest_writel(qts, base + RK3X_I2C_CON,
                 RK3X_I2C_CON_EN | RK3X_I2C_CON_STOP);
    g_assert_cmphex(qtest_readl(qts, base + RK3X_I2C_IPD) &
                    RK3X_I2C_INT_STOP, ==, RK3X_I2C_INT_STOP);
    g_assert_cmpmem(actual, sizeof(actual), expected, sizeof(expected));

    qtest_quit(qts);
}

static void test_i2c_repeated_start(void)
{
    const uint32_t base = 0xfd880000;
    QTestState *qts;

    if (!rock5b_qtest_require_device("at24c-eeprom")) {
        return;
    }

    qts = qtest_init(
        "-machine rock-5b -m 128M -smp 8 "
        "-device at24c-eeprom,bus=i2c0-bus,address=0x50,"
        "rom-size=256,address-size=2");

    /*
     * EEPROM address-size is two bytes, but only one register-address byte
     * is supplied.  A repeated START preserves haveaddr=1, so the EEPROM
     * reports 0xff.  If the controller ends the transfer between phases,
     * I2C_FINISH clears haveaddr and the read returns EEPROM memory instead.
     */
    qtest_writel(qts, base + RK3X_I2C_MRXADDR, 0xa0);
    qtest_writel(qts, base + RK3X_I2C_MRXRADDR,
                 5 | (1u << 24));
    qtest_writel(qts, base + RK3X_I2C_CON,
                 RK3X_I2C_CON_EN | RK3X_I2C_CON_MOD_REGISTER_TX |
                 RK3X_I2C_CON_START | RK3X_I2C_CON_LASTACK |
                 RK3X_I2C_CON_ACTACK);
    qtest_writel(qts, base + RK3X_I2C_MRXCNT, 1);
    g_assert_cmphex(qtest_readl(qts, base + RK3X_I2C_IPD) &
                    RK3X_I2C_INT_MBRF, ==, RK3X_I2C_INT_MBRF);
    g_assert_cmphex(qtest_readl(qts, base + RK3X_I2C_RXBUFFER) & 0xff,
                    ==, 0xff);

    qtest_writel(qts, base + RK3X_I2C_CON,
                 RK3X_I2C_CON_EN | RK3X_I2C_CON_STOP);
    g_assert_cmphex(qtest_readl(qts, base + RK3X_I2C_IPD) &
                    RK3X_I2C_INT_STOP, ==, RK3X_I2C_INT_STOP);

    qtest_quit(qts);
}

/*
 * The RK3588 pcie2x1l2 link must be modeled well enough for an unmodified
 * Zephyr pcie_dw_rockchip driver to bring the link up and enumerate the
 * onboard RTL8125 endpoint through the DesignWare iATU:
 *
 *  - the Rockchip APB window reports the LTSSM link-up bits the driver polls;
 *  - the 4 MiB DBI window is fully mapped (the driver writes DBI2 at +0x100000
 *    during root setup, so an unmapped tail would abort the guest);
 *  - programming the outbound CFG0 iATU viewport exposes the endpoint config
 *    space at the DT config window (0xf4000000), where vendor/device
 *    10ec:8125 must be visible.
 */
static void test_pcie_rtl8125(void)
{
    QTestState *qts = qtest_init("-machine rock-5b -m 256M "
                                 "-serial null -display none");

    /* Rockchip APB vendor window: LTSSM reports L0/link-up. */
    g_assert_cmphex(qtest_readl(qts, ROCK5B_PCIE2X1L2_APB +
                               RK_PCIE_CLIENT_LTSSM_STATUS),
                    ==, RK_PCIE_LTSSM_LINK_UP);
    g_assert_cmphex(qtest_readl(qts, ROCK5B_PCIE2X1L2_APB +
                               RK_PCIE_CLIENT_GENERAL_CON), ==, 0);

    /* DBI core header is the DesignWare root port (PCI-to-PCI bridge). */
    g_assert_cmphex(qtest_readl(qts, ROCK5B_PCIE2X1L2_DBI) & 0xffff, !=,
                    0xffff);
    g_assert_cmphex((qtest_readl(qts, ROCK5B_PCIE2X1L2_DBI + 0x0c) >> 16) &
                    0xff, ==, 0x01);

    /* DBI2 (inside the 4 MiB window) is mapped and RAZ/WI, not unassigned. */
    g_assert_cmphex(qtest_readl(qts, ROCK5B_PCIE2X1L2_DBI +
                               DW_PCIE_DBI_TAIL_OFFSET + 0x10), ==, 0);

    /* Root port bus numbers: primary 0, secondary 1, subordinate 0xff. */
    qtest_writel(qts, ROCK5B_PCIE2X1L2_DBI + 0x18, 0x00ff0100);

    /* Program outbound iATU viewport 0 as CFG0 for bus 1, dev 0, fn 0. */
    qtest_writel(qts, ROCK5B_PCIE2X1L2_DBI + DW_PCIE_ATU_VIEWPORT, 0);
    qtest_writel(qts, ROCK5B_PCIE2X1L2_DBI + DW_PCIE_ATU_LOWER_BASE,
                 ROCK5B_PCIE2X1L2_CFG);
    qtest_writel(qts, ROCK5B_PCIE2X1L2_DBI + DW_PCIE_ATU_UPPER_BASE, 0);
    qtest_writel(qts, ROCK5B_PCIE2X1L2_DBI + DW_PCIE_ATU_LIMIT,
                 ROCK5B_PCIE2X1L2_CFG + 0x100000 - 1);
    qtest_writel(qts, ROCK5B_PCIE2X1L2_DBI + DW_PCIE_ATU_LOWER_TARGET,
                 0x01000000);
    qtest_writel(qts, ROCK5B_PCIE2X1L2_DBI + DW_PCIE_ATU_UPPER_TARGET, 0);
    qtest_writel(qts, ROCK5B_PCIE2X1L2_DBI + DW_PCIE_ATU_CR1,
                 DW_PCIE_ATU_TYPE_CFG0);
    qtest_writel(qts, ROCK5B_PCIE2X1L2_DBI + DW_PCIE_ATU_CR2,
                 DW_PCIE_ATU_ENABLE);

    /* The RTL8125 endpoint is visible at bus 1, dev 0, fn 0. */
    g_assert_cmphex(qtest_readl(qts, ROCK5B_PCIE2X1L2_CFG) & 0xffff,
                    ==, RTL8125_VENDOR_ID);
    g_assert_cmphex(qtest_readl(qts, ROCK5B_PCIE2X1L2_CFG) >> 16,
                    ==, RTL8125_DEVICE_ID);
    /* Ethernet class, and a writable command register for MEM|MASTER. */
    g_assert_cmphex(qtest_readl(qts, ROCK5B_PCIE2X1L2_CFG + 0x08) &
                    0xffffff00, ==, 0x02000000);
    qtest_writel(qts, ROCK5B_PCIE2X1L2_CFG + 0x04, 0x6);
    g_assert_cmphex(qtest_readl(qts, ROCK5B_PCIE2X1L2_CFG + 0x04) & 0x7,
                    ==, 0x6);

    qtest_quit(qts);
}

/* SD card image offsets 0..511 carry a known test pattern. */
static void rock5b_sdmmc_pattern(uint8_t *buf)
{
    for (unsigned int i = 0; i < DW_MMC_BLOCK_SIZE; i++) {
        buf[i] = (i * 7 + 0x5a) & 0xff;
    }
}

static char *rock5b_sdmmc_create_image(void)
{
    uint8_t pattern[DW_MMC_BLOCK_SIZE];
    g_autoptr(GError) error = NULL;
    char *path = NULL;
    int fd;

    fd = g_file_open_tmp("rock5b-sdmmc-XXXXXX", &path, &error);
    g_assert_no_error(error);
    g_assert_cmpint(fd, >=, 0);
    g_assert_cmpint(ftruncate(fd, DW_MMC_IMAGE_SIZE), ==, 0);

    /*
     * Block 0 keeps the classic rock5b_sdmmc_pattern() used by the PIO
     * test; later blocks carry a block-index-dependent pattern so a large
     * IDMAC transfer can prove that every descriptor was serviced.
     */
    for (unsigned int block = 0; block < DW_MMC_IMAGE_BLOCKS; block++) {
        for (unsigned int i = 0; i < DW_MMC_BLOCK_SIZE; i++) {
            pattern[i] = (block * 13 + i * 7 + 0x5a) & 0xff;
        }
        g_assert_cmpint(lseek(fd, (off_t)block * DW_MMC_BLOCK_SIZE,
                              SEEK_SET), ==,
                        (off_t)block * DW_MMC_BLOCK_SIZE);
        g_assert_cmpint(qemu_write_full(fd, pattern, sizeof(pattern)), ==,
                        sizeof(pattern));
    }
    close(fd);

    return path;
}

static uint32_t rock5b_sdmmc_command(QTestState *qts, uint32_t index,
                                     uint32_t argument, uint32_t flags)
{
    uint32_t raw;

    qtest_writel(qts, ROCK5B_SDMMC_BASE + DW_MMC_RINTSTS, UINT32_MAX);
    qtest_writel(qts, ROCK5B_SDMMC_BASE + DW_MMC_CMDARG, argument);
    qtest_writel(qts, ROCK5B_SDMMC_BASE + DW_MMC_CMD,
                 DW_MMC_CMD_START | flags | index);
    raw = qtest_readl(qts, ROCK5B_SDMMC_BASE + DW_MMC_RINTSTS);
    g_assert_cmphex(raw & DW_MMC_INT_CMD_DONE, ==, DW_MMC_INT_CMD_DONE);
    g_assert_cmphex(raw & DW_MMC_INT_RTO, ==, 0);

    return qtest_readl(qts, ROCK5B_SDMMC_BASE + DW_MMC_RESP0);
}

/* Bring the attached SD card from idle to transfer state (SD spec path). */
static void rock5b_sdmmc_init_card(QTestState *qts)
{
    uint32_t rca;

    qtest_writel(qts, ROCK5B_SDMMC_BASE + DW_MMC_PWREN, 1);
    rock5b_sdmmc_command(qts, 0, 0, 0);
    rock5b_sdmmc_command(qts, 55, 0, DW_MMC_CMD_RESP_EXP);
    rock5b_sdmmc_command(qts, 41, 0x41200000, DW_MMC_CMD_RESP_EXP);
    rock5b_sdmmc_command(qts, 2, 0,
                         DW_MMC_CMD_RESP_EXP | DW_MMC_CMD_RESP_LONG);
    rca = rock5b_sdmmc_command(qts, 3, 0, DW_MMC_CMD_RESP_EXP) & 0xffff0000;
    g_assert_cmphex(rca, !=, 0);
    rock5b_sdmmc_command(qts, 7, rca, DW_MMC_CMD_RESP_EXP);
    rock5b_sdmmc_command(qts, 16, DW_MMC_BLOCK_SIZE, DW_MMC_CMD_RESP_EXP);
}

/*
 * sdmmc@fe2c0000 is the RK3588 SD-card controller (Synopsys dw_mmc).  The
 * test pins the reset-visible register contract that the firmware drivers
 * probe, then checks that no drive means "no card", and that an SD image on
 * the legacy -drive if=sd,index=2 interface is attached to the controller's
 * SD bus: card detect, command/response, GIC SPI 203 delivery and a PIO
 * block read from the card.
 */
static void test_sdmmc(void)
{
    g_autofree char *sd_path = rock5b_sdmmc_create_image();
    uint8_t expected[DW_MMC_BLOCK_SIZE];
    uint8_t actual[DW_MMC_BLOCK_SIZE];
    QTestState *qts;
    uint32_t ctrl;
    uint32_t raw;

    /* No drive: the slot is empty. */
    qts = qtest_init("-machine rock-5b -m 256M -serial null -display none");
    g_assert_cmphex(mmio_read32(qts, ROCK5B_SDMMC_BASE + DW_MMC_VERID),
                    ==, DW_MMC_VERID_270A);
    g_assert_cmphex(mmio_read32(qts, ROCK5B_SDMMC_BASE + DW_MMC_HCON), ==, 0);
    g_assert_cmphex(mmio_read32(qts, ROCK5B_SDMMC_BASE + DW_MMC_RST_N), ==, 1);
    g_assert_cmphex(mmio_read32(qts, ROCK5B_SDMMC_BASE + DW_MMC_CDETECT) & 1,
                    ==, 1);
    g_assert_cmphex(mmio_read32(qts, ROCK5B_SDMMC_BASE + DW_MMC_STATUS) &
                    DW_MMC_STATUS_FIFO_EMPTY, ==, DW_MMC_STATUS_FIFO_EMPTY);
    g_assert_cmphex(mmio_read32(qts, ROCK5B_SDMMC_BASE + DW_MMC_FIFOTH),
                    ==, DW_MMC_FIFOTH_POR);

    qtest_writel(qts, ROCK5B_SDMMC_BASE + DW_MMC_CTRL,
                 DW_MMC_CTRL_RESET | DW_MMC_CTRL_FIFO_RESET |
                 DW_MMC_CTRL_DMA_RESET);
    ctrl = mmio_read32(qts, ROCK5B_SDMMC_BASE + DW_MMC_CTRL);
    g_assert_cmphex(ctrl & (DW_MMC_CTRL_RESET | DW_MMC_CTRL_FIFO_RESET |
                            DW_MMC_CTRL_DMA_RESET), ==, 0);

    qtest_writel(qts, ROCK5B_SDMMC_BASE + DW_MMC_BMOD,
                 DW_MMC_BMOD_ENABLE | DW_MMC_BMOD_SWRESET);
    g_assert_cmphex(mmio_read32(qts, ROCK5B_SDMMC_BASE + DW_MMC_BMOD),
                    ==, DW_MMC_BMOD_ENABLE);
    qtest_writel(qts, ROCK5B_SDMMC_BASE + DW_MMC_DBADDR, 0x00300000);
    g_assert_cmphex(mmio_read32(qts, ROCK5B_SDMMC_BASE + DW_MMC_DBADDR),
                    ==, 0x00300000);
    qtest_writel(qts, ROCK5B_SDMMC_BASE + DW_MMC_IDINTEN, 0x00000303);
    g_assert_cmphex(mmio_read32(qts, ROCK5B_SDMMC_BASE + DW_MMC_IDINTEN),
                    ==, 0x00000303);
    g_assert_cmphex(mmio_read32(qts, ROCK5B_SDMMC_BASE + DW_MMC_IDSTS), ==, 0);

    /*
     * With no card attached a response-expecting command times out; a CMD0
     * with START only completes and the START bit self-clears.
     */
    rock5b_sdmmc_command(qts, 0, 0, 0);
    qtest_writel(qts, ROCK5B_SDMMC_BASE + DW_MMC_RINTSTS, UINT32_MAX);
    qtest_writel(qts, ROCK5B_SDMMC_BASE + DW_MMC_CMD,
                 DW_MMC_CMD_START | DW_MMC_CMD_RESP_EXP);
    raw = mmio_read32(qts, ROCK5B_SDMMC_BASE + DW_MMC_RINTSTS);
    g_assert_cmphex(raw & DW_MMC_INT_RTO, ==, DW_MMC_INT_RTO);
    g_assert_cmphex(raw & DW_MMC_INT_CMD_DONE, ==, 0);

    qtest_writel(qts, ROCK5B_SDMMC_BASE + DW_MMC_CTRL, DW_MMC_CTRL_INT_ENABLE);
    qtest_writel(qts, ROCK5B_SDMMC_BASE + DW_MMC_INTMASK, DW_MMC_INT_CMD_DONE);
    qtest_writel(qts, ROCK5B_SDMMC_BASE + DW_MMC_CMD, DW_MMC_CMD_START);
    g_assert_cmphex(mmio_read32(qts, ROCK5B_SDMMC_BASE + DW_MMC_CMD) &
                    DW_MMC_CMD_START, ==, 0);
    g_assert_cmphex(mmio_read32(qts, ROCK5B_SDMMC_BASE + DW_MMC_MINTSTS),
                    ==, DW_MMC_INT_CMD_DONE);
    qtest_writel(qts, ROCK5B_SDMMC_BASE + DW_MMC_RINTSTS,
                 DW_MMC_INT_CMD_DONE);
    g_assert_cmphex(mmio_read32(qts, ROCK5B_SDMMC_BASE + DW_MMC_MINTSTS),
                    ==, 0);

    /* The 0x100 CDTHRCTL register and the legacy 0x200 data port. */
    qtest_writel(qts, ROCK5B_SDMMC_BASE + DW_MMC_CDTHRCTL, 0x00100001);
    g_assert_cmphex(mmio_read32(qts, ROCK5B_SDMMC_BASE + DW_MMC_CDTHRCTL),
                    ==, 0x00100001);
    qtest_writel(qts, ROCK5B_SDMMC_BASE + DW_MMC_LEGACY_DATA, 0xa5a5a5a5);
    g_assert_cmphex(mmio_read32(qts, ROCK5B_SDMMC_BASE + DW_MMC_LEGACY_DATA),
                    ==, 0);
    qtest_writel(qts, ROCK5B_SDMMC_BASE + DW_MMC_ENABLE_SHIFT, 1);
    g_assert_cmphex(mmio_read32(qts, ROCK5B_SDMMC_BASE + DW_MMC_ENABLE_SHIFT),
                    ==, 1);

    /* RK3588 does not use the internal phase registers; they are RAZ/WI. */
    qtest_writel(qts, ROCK5B_SDMMC_BASE + DW_MMC_RK_TIMING_CON0,
                 0xffffffff);
    g_assert_cmphex(mmio_read32(qts, ROCK5B_SDMMC_BASE +
                                DW_MMC_RK_TIMING_CON0), ==, 0);

    /* Controller reset restores the reset-visible state. */
    qtest_system_reset(qts);
    g_assert_cmphex(mmio_read32(qts, ROCK5B_SDMMC_BASE + DW_MMC_VERID),
                    ==, DW_MMC_VERID_270A);
    g_assert_cmphex(mmio_read32(qts, ROCK5B_SDMMC_BASE + DW_MMC_RINTSTS),
                    ==, 0);
    qtest_quit(qts);

    /*
     * -drive if=sd,index=2 attaches an SD card to the dw_mmc SD bus, the
     * same legacy drive interface the downstream machine used for the
     * board's microSD slot (mmc dev 1 in U-Boot).
     */
    qts = qtest_initf("-machine rock-5b -m 256M -serial null -display none "
                      "-drive file=%s,format=raw,if=sd,index=2",
                      sd_path);
    g_assert_cmphex(mmio_read32(qts, ROCK5B_SDMMC_BASE + DW_MMC_CDETECT) & 1,
                    ==, 0);

    /*
     * Command completion raises the controller IRQ line that is wired to GIC
     * SPI 203 (INTID 235).  RINTSTS W1C deasserts it again.
     */
    qtest_irq_intercept_in(qts, "/machine/soc/gic");
    qtest_writel(qts, ROCK5B_SDMMC_BASE + DW_MMC_CTRL, DW_MMC_CTRL_INT_ENABLE);
    qtest_writel(qts, ROCK5B_SDMMC_BASE + DW_MMC_INTMASK, DW_MMC_INT_CMD_DONE);
    rock5b_sdmmc_command(qts, 0, 0, 0);
    g_assert_true(qtest_get_irq(qts, ROCK5B_SDMMC_SPI));
    qtest_writel(qts, ROCK5B_SDMMC_BASE + DW_MMC_RINTSTS, UINT32_MAX);
    g_assert_false(qtest_get_irq(qts, ROCK5B_SDMMC_SPI));

    /* CMD8 (SEND_IF_COND) must echo the supplied check pattern. */
    g_assert_cmphex(rock5b_sdmmc_command(qts, 8, 0x1aa,
                                         DW_MMC_CMD_RESP_EXP),
                    ==, 0x1aa);

    /* Initialize the card, then read block 0 through the PIO FIFO. */
    rock5b_sdmmc_init_card(qts);
    qtest_writel(qts, ROCK5B_SDMMC_BASE + DW_MMC_BLKSIZ, DW_MMC_BLOCK_SIZE);
    qtest_writel(qts, ROCK5B_SDMMC_BASE + DW_MMC_BYTCNT, DW_MMC_BLOCK_SIZE);
    rock5b_sdmmc_command(qts, 17, 0,
                         DW_MMC_CMD_RESP_EXP | DW_MMC_CMD_DAT_EXP);
    for (unsigned int i = 0; i < sizeof(actual); i += sizeof(uint32_t)) {
        uint32_t word = qtest_readl(qts, ROCK5B_SDMMC_BASE + DW_MMC_FIFO);
        stl_le_p(actual + i, word);
    }
    raw = mmio_read32(qts, ROCK5B_SDMMC_BASE + DW_MMC_RINTSTS);
    g_assert_cmphex(raw & DW_MMC_INT_DATA_OVER, ==, DW_MMC_INT_DATA_OVER);
    rock5b_sdmmc_pattern(expected);
    g_assert_cmpmem(actual, sizeof(actual), expected, sizeof(expected));

    qtest_quit(qts);
    unlink(sd_path);
}

#define DW_MMC_IDMAC_DESC_BASE  0x00100000ULL
#define DW_MMC_IDMAC_DEST_BASE  0x01000000ULL
#define DW_MMC_IDMAC_DESC_COUNT 6000

static void rock5b_sdmmc_block_pattern(unsigned int block, uint8_t *buf)
{
    for (unsigned int i = 0; i < DW_MMC_BLOCK_SIZE; i++) {
        buf[i] = (block * 13 + i * 7 + 0x5a) & 0xff;
    }
}

/*
 * Large IDMAC transfers: real U-Boot reads a 108 MiB initramfs through the
 * IDMAC descriptor ring.  Each descriptor here covers 512 bytes; 6000
 * descriptors deliberately exceed the historical 4096-descriptor model cap,
 * which silently truncated the transfer after 2 MiB and corrupted the SD
 * payload.  Verify the tail descriptors are serviced too.
 */
static void test_sdmmc_idmac(void)
{
    char *sd_path = rock5b_sdmmc_create_image();
    QTestState *qts = qtest_initf("-machine rock-5b -m 256M -serial null "
                                  "-display none "
                                  "-drive file=%s,format=raw,if=sd,index=2",
                                  sd_path);
    g_autofree uint8_t *descs =
        g_malloc0(DW_MMC_IDMAC_DESC_COUNT * 16);
    uint8_t expected[DW_MMC_BLOCK_SIZE];
    uint8_t actual[DW_MMC_BLOCK_SIZE];
    const unsigned int samples[] = { 0, 4094, 4095, 4096, 4097, 5999 };
    uint32_t raw;

    for (unsigned int i = 0; i < DW_MMC_IDMAC_DESC_COUNT; i++) {
        uint8_t *d = descs + i * 16;
        uint32_t des0 = DW_MMC_DESC_OWN | DW_MMC_DESC_CH;
        uint64_t next = DW_MMC_IDMAC_DESC_BASE + (i + 1) * 16;

        if (i == DW_MMC_IDMAC_DESC_COUNT - 1) {
            des0 |= DW_MMC_DESC_LD;
        }
        stl_le_p(d, des0);
        stl_le_p(d + 4, DW_MMC_BLOCK_SIZE);             /* buffer1 size */
        stl_le_p(d + 8,
                 DW_MMC_IDMAC_DEST_BASE + i * DW_MMC_BLOCK_SIZE);
        stl_le_p(d + 12, next);                          /* next desc */
    }
    qtest_memwrite(qts, DW_MMC_IDMAC_DESC_BASE, descs,
                   DW_MMC_IDMAC_DESC_COUNT * 16);

    qtest_writel(qts, ROCK5B_SDMMC_BASE + DW_MMC_PWREN, 1);
    rock5b_sdmmc_init_card(qts);
    qtest_writel(qts, ROCK5B_SDMMC_BASE + DW_MMC_CTRL,
                 DW_MMC_CTRL_INT_ENABLE | DW_MMC_CTRL_DMA_ENABLE |
                 DW_MMC_CTRL_USE_IDMAC);
    qtest_writel(qts, ROCK5B_SDMMC_BASE + DW_MMC_BMOD,
                 DW_MMC_BMOD_ENABLE);
    qtest_writel(qts, ROCK5B_SDMMC_BASE + DW_MMC_DBADDR,
                 DW_MMC_IDMAC_DESC_BASE);
    qtest_writel(qts, ROCK5B_SDMMC_BASE + DW_MMC_BLKSIZ,
                 DW_MMC_BLOCK_SIZE);
    qtest_writel(qts, ROCK5B_SDMMC_BASE + DW_MMC_BYTCNT,
                 DW_MMC_IDMAC_DESC_COUNT * DW_MMC_BLOCK_SIZE);
    qtest_writel(qts, ROCK5B_SDMMC_BASE + DW_MMC_INTMASK,
                 DW_MMC_INT_DATA_OVER);

    rock5b_sdmmc_command(qts, 18, 0,
                         DW_MMC_CMD_RESP_EXP | DW_MMC_CMD_DAT_EXP);
    raw = qtest_readl(qts, ROCK5B_SDMMC_BASE + DW_MMC_RINTSTS);
    g_assert_cmphex(raw & DW_MMC_INT_DATA_OVER, ==, DW_MMC_INT_DATA_OVER);

    for (unsigned int i = 0; i < ARRAY_SIZE(samples); i++) {
        unsigned int block = samples[i];

        qtest_memread(qts, DW_MMC_IDMAC_DEST_BASE +
                      (uint64_t)block * DW_MMC_BLOCK_SIZE,
                      actual, sizeof(actual));
        rock5b_sdmmc_block_pattern(block, expected);
        g_assert_cmpmem(actual, sizeof(actual), expected, sizeof(expected));
    }

    qtest_quit(qts);
    unlink(sd_path);
}

/*
 * The CRU clock/reset banks use the Rockchip high-word write mask: the upper
 * 16 bits of the written value select the bits that are modified.  Real
 * firmware writes 0x30003000 to the reset-status bank at 0x30a04 and expects
 * 0x3000 when reading it back.
 */
static void test_cru_reset_bank(void)
{
    QTestState *qts = qtest_init("-machine rock-5b -m 256M -serial null "
                                 "-display none");

    qtest_writel(qts, ROCK5B_CRU_BASE + 0x30a04, 0x30003000);
    g_assert_cmphex(qtest_readl(qts, ROCK5B_CRU_BASE + 0x30a04), ==, 0x3000);

    /* A zero write mask changes nothing. */
    qtest_writel(qts, ROCK5B_CRU_BASE + 0x30a04, 0x00008000);
    g_assert_cmphex(qtest_readl(qts, ROCK5B_CRU_BASE + 0x30a04), ==, 0x3000);

    /* A full mask replaces only the low 16 bits with the supplied data. */
    qtest_writel(qts, ROCK5B_CRU_BASE + 0x30a04, 0xffff0030);
    g_assert_cmphex(qtest_readl(qts, ROCK5B_CRU_BASE + 0x30a04), ==, 0x30);

    /* Clock-gate registers follow the same high-word-mask rule. */
    qtest_writel(qts, ROCK5B_CRU_BASE + 0x0844, 0x00040004);
    g_assert_cmphex(qtest_readl(qts, ROCK5B_CRU_BASE + 0x0844), ==, 0x4);

    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);

    qtest_add_func("/rock-5b/machine-topology", test_machine_topology);
    qtest_add_func("/rock-5b/i2c-controllers", test_i2c_controllers);
    qtest_add_func("/rock-5b/i2c-register-semantics",
                   test_i2c_register_semantics);
    qtest_add_func("/rock-5b/i2c-real-devices", test_i2c_real_devices);
    qtest_add_func("/rock-5b/i2c6-rtc-write", test_i2c6_rtc_write);
    qtest_add_func("/rock-5b/i2c-nack-recovery", test_i2c_nack_recovery);
    qtest_add_func("/rock-5b/i2c-con1-auto-stop",
                   test_i2c_con1_auto_stop);
    qtest_add_func("/rock-5b/i2c-con1-tx-end-auto-stop",
                   test_i2c_con1_tx_end_auto_stop);
    qtest_add_func("/rock-5b/i2c-actack-tx-nack",
                   test_i2c_actack_tx_nack);
    qtest_add_func("/rock-5b/i2c-actack-rx-nack",
                   test_i2c_actack_rx_nack);
    qtest_add_func("/rock-5b/i2c-actack-address-phase",
                   test_i2c_actack_address_phase);
    qtest_add_func("/rock-5b/i2c-irq-mask-clear", test_i2c_irq_mask_clear);
    qtest_add_func("/rock-5b/i2c-reset", test_i2c_reset_recovery);
    qtest_add_func("/rock-5b/i2c-reset-isolation",
                   test_i2c_reset_isolation);
    qtest_add_func("/rock-5b/i2c-fifo-tx", test_i2c_fifo_tx);
    qtest_add_func("/rock-5b/i2c-fifo-rx", test_i2c_fifo_rx);
    qtest_add_func("/rock-5b/i2c-repeated-start", test_i2c_repeated_start);
    qtest_add_func("/rock-5b/pcie-rtl8125", test_pcie_rtl8125);
    qtest_add_func("/rock-5b/sdmmc", test_sdmmc);
    qtest_add_func("/rock-5b/cru", test_cru_reset_bank);
    qtest_add_func("/rock-5b/sdmmc-idmac", test_sdmmc_idmac);
    qtest_add_func("/rock-5b/uart2-chardev", test_uart2_chardev);
    qtest_add_func("/rock-5b/uart2-rx-fifo-irq", test_uart2_rx_fifo_irq);
    qtest_add_func("/rock-5b/uart3-isolation", test_uart3_isolation);
    qtest_add_func("/rock-5b/uart2-cru", test_uart2_cru);
    qtest_add_func("/rock-5b/i2c6-rtc-irq", test_i2c6_rtc_irq);
    qtest_add_func("/rock-5b/i2c6-rtc-read", test_i2c6_rtc_read);
    qtest_add_func("/rock-5b/i2c6-rtc-time-advance",
                   test_i2c6_rtc_time_advance);
    qtest_add_func("/rock-5b/i2c6-rtc-date-rollover",
                   test_i2c6_rtc_date_rollover);
    qtest_add_func("/rock-5b/i2c6-rtc-century-rollover",
                   test_i2c6_rtc_century_rollover);
    qtest_add_func("/rock-5b/i2c6-rtc-alarm", test_i2c6_rtc_alarm);
    qtest_add_func("/rock-5b/i2c6-rtc-reset", test_i2c6_rtc_reset);

    return g_test_run();
}
