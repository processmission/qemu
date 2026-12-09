/*
 * QEMU ROCK 5B PL330 DMAC controller tests
 *
 * Copyright (c) 2026 Process Mission
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "qemu/bitops.h"
#include "libqtest.h"

#define ROCK5B_MACHINE_NAME     "rock-5b"
#define ROCK5BPLUS_MACHINE_NAME "rock-5b-plus"

#define RK3588_DMAC0_BASE       0xfea10000ULL
#define RK3588_DMAC1_BASE       0xfea30000ULL
#define RK3588_DMAC2_BASE       0xfed10000ULL

#define RK3588_DMAC0_EVENT_SPI  86
#define RK3588_DMAC0_ABORT_SPI  87
#define RK3588_DMAC1_EVENT_SPI  88
#define RK3588_DMAC1_ABORT_SPI  89
#define RK3588_DMAC2_EVENT_SPI  90
#define RK3588_DMAC2_ABORT_SPI  91

/* PL330 register offsets. */
#define PL330_DSR               0x000
#define PL330_INTEN             0x020
#define PL330_INT_EVENT_RIS     0x024
#define PL330_INTMIS            0x028
#define PL330_INTCLR            0x02c
#define PL330_FSRD              0x030
#define PL330_FSRC              0x034
#define PL330_FTR(ch)           (0x040 + ((ch) * 4))
#define PL330_CSR(ch)           (0x100 + ((ch) * 8))
#define PL330_DBGSTATUS         0xd00
#define PL330_DBGCMD            0xd04
#define PL330_DBGINST0          0xd08
#define PL330_DBGINST1          0xd0c
#define PL330_CR0               0xe00
#define PL330_CR3               0xe0c
#define PL330_CR4               0xe10
#define PL330_CRD               0xe14
#define PL330_PERIPH_ID0        0xfe0
#define PL330_PCELL_ID0         0xff0
#define PL330_ALIAS_OFFSET      0x3000

#define PL330_EXPECTED_PID      0x00241330U
#define PL330_EXPECTED_CID      0xb105f00dU

#define PL330_FAULT_UNDEF_INSTR BIT(0)

/* PL330 microcode opcodes. */
#define OP_DMAEND               0x00
#define OP_DMAKILL              0x01
#define OP_DMALD                0x04
#define OP_DMAST                0x08
#define OP_DMALP0               0x20
#define OP_DMASEV               0x34
#define OP_DMALPEND0            0x38
#define OP_DMAGO_S              0xa0
#define OP_DMAGO_NS             0xa2
#define OP_DMAMOV               0xbc

#define DMAMOV_SAR              0
#define DMAMOV_CCR              1
#define DMAMOV_DAR              2

/*
 * CCR: src_inc=1, src_burst_size=4B (2), src_burst_len=4 beats (3),
 *      dst_inc=1, dst_burst_size=4B (2), dst_burst_len=4 beats (3).
 * Each DMALD+DMAST pair copies 16 bytes.
 */
#define PL330_CCR_M2M_16B \
    ((1U << 0) | (2U << 1) | (3U << 4) | \
     (1U << 14) | (2U << 15) | (3U << 18))

typedef struct RK3588DmacDesc {
    uint64_t base;
    unsigned int abort_spi;
    unsigned int event_spi;
} RK3588DmacDesc;

static const RK3588DmacDesc rk3588_dmacs[] = {
    { RK3588_DMAC0_BASE, RK3588_DMAC0_ABORT_SPI, RK3588_DMAC0_EVENT_SPI },
    { RK3588_DMAC1_BASE, RK3588_DMAC1_ABORT_SPI, RK3588_DMAC1_EVENT_SPI },
    { RK3588_DMAC2_BASE, RK3588_DMAC2_ABORT_SPI, RK3588_DMAC2_EVENT_SPI },
};

static QTestState *rock5b_dmac_start(const char *machine)
{
    return qtest_initf("-machine %s -m 256M -serial null -display none",
                       machine);
}

static uint32_t pl330_read_id4(QTestState *qts, uint64_t base)
{
    uint32_t id = 0;

    for (unsigned int i = 0; i < 4; i++) {
        id |= (qtest_readl(qts, base + i * 4) & 0xffU) << (i * 8);
    }
    return id;
}

static size_t emit_dmamov(uint8_t *buf, uint8_t reg, uint32_t val)
{
    buf[0] = OP_DMAMOV;
    buf[1] = reg;
    buf[2] = val & 0xff;
    buf[3] = (val >> 8) & 0xff;
    buf[4] = (val >> 16) & 0xff;
    buf[5] = (val >> 24) & 0xff;
    return 6;
}

static size_t build_m2m_program(uint8_t *buf, uint32_t src, uint32_t dst,
                                uint8_t loops, uint8_t event_id)
{
    size_t n = 0;
    size_t loop_start;

    n += emit_dmamov(buf + n, DMAMOV_SAR, src);
    n += emit_dmamov(buf + n, DMAMOV_DAR, dst);
    n += emit_dmamov(buf + n, DMAMOV_CCR, PL330_CCR_M2M_16B);

    buf[n++] = OP_DMALP0;
    buf[n++] = loops - 1;
    loop_start = n;
    buf[n++] = OP_DMALD;
    buf[n++] = OP_DMAST;
    buf[n++] = OP_DMALPEND0;
    {
        uint8_t back_jump = (uint8_t)(n - 1 - loop_start);
        buf[n++] = back_jump;
    }

    buf[n++] = OP_DMASEV;
    buf[n++] = (uint8_t)(event_id << 3);
    buf[n++] = OP_DMAEND;
    return n;
}

static void pl330_dmago(QTestState *qts, uint64_t base, uint8_t ch,
                        uint32_t pc, bool non_secure)
{
    uint32_t op = non_secure ? OP_DMAGO_NS : OP_DMAGO_S;
    uint32_t dbg0 = ((uint32_t)ch << 24) | (op << 16);

    g_assert_cmphex(qtest_readl(qts, base + PL330_DBGSTATUS), ==, 0);
    qtest_writel(qts, base + PL330_DBGINST0, dbg0);
    qtest_writel(qts, base + PL330_DBGINST1, pc);
    qtest_writel(qts, base + PL330_DBGCMD, 0);
}

static void pl330_dmakill_chan(QTestState *qts, uint64_t base, uint8_t ch)
{
    uint32_t dbg0 = (OP_DMAKILL << 16) | ((uint32_t)ch << 8) | 1U;

    qtest_writel(qts, base + PL330_DBGINST0, dbg0);
    qtest_writel(qts, base + PL330_DBGINST1, 0);
    qtest_writel(qts, base + PL330_DBGCMD, 0);
}

static void test_dmac_ids_and_config(void)
{
    g_autofree char *log = NULL;
    const char *log_path = "rk3588-dmac-unimp.log";
    QTestState *qts;

    unlink(log_path);
    qts = qtest_initf("-machine " ROCK5B_MACHINE_NAME
                      " -m 256M -serial null -display none"
                      " -d unimp -D \"%s\"", log_path);

    for (unsigned int i = 0; i < ARRAY_SIZE(rk3588_dmacs); i++) {
        uint64_t base = rk3588_dmacs[i].base;
        uint32_t cr0, cr3, cr4, crd;

        /* Both 4 KiB and 16 KiB (0x4000 AMBA DT) windows expose PL330 IDs. */
        g_assert_cmphex(pl330_read_id4(qts, base + PL330_PERIPH_ID0), ==,
                        PL330_EXPECTED_PID);
        g_assert_cmphex(pl330_read_id4(qts, base + PL330_PCELL_ID0), ==,
                        PL330_EXPECTED_CID);
        g_assert_cmphex(pl330_read_id4(qts, base + PL330_ALIAS_OFFSET +
                                       PL330_PERIPH_ID0), ==,
                        PL330_EXPECTED_PID);
        g_assert_cmphex(pl330_read_id4(qts, base + PL330_ALIAS_OFFSET +
                                       PL330_PCELL_ID0), ==,
                        PL330_EXPECTED_CID);

        /* Verify CR0: 8 channels, 32 peripheral requests, 16 events. */
        cr0 = qtest_readl(qts, base + PL330_CR0);
        g_assert_cmpuint((cr0 >> 4) & 0x7, ==, 7);
        g_assert_cmpuint((cr0 >> 12) & 0x1f, ==, 31);
        g_assert_cmpuint((cr0 >> 17) & 0x1f, ==, 15);

        /* Non-secure event and peripheral permissions are enabled. */
        cr3 = qtest_readl(qts, base + PL330_CR3);
        cr4 = qtest_readl(qts, base + PL330_CR4);
        g_assert_cmphex(cr3, ==, 0x0000ffffU);
        g_assert_cmphex(cr4, ==, 0xffffffffU);

        /* 64-bit AXI data width (encoding 0x3). */
        crd = qtest_readl(qts, base + PL330_CRD);
        g_assert_cmpuint(crd & 0x7, ==, 3);
    }

    qtest_quit(qts);

    g_assert_true(g_file_get_contents(log_path, &log, NULL, NULL));
    g_assert_null(strstr(log, "rk3588.dmac"));
    unlink(log_path);
}

static void test_dmac_m2m_transfer_and_irq(void)
{
    QTestState *qts = rock5b_dmac_start(ROCK5B_MACHINE_NAME);
    const size_t xfer_bytes = 256; /* 16 loops * 16 bytes */
    uint8_t src_buf[256];
    uint8_t dst_buf[256];
    uint8_t zero_buf[256];
    uint8_t code[64];

    memset(zero_buf, 0, sizeof(zero_buf));
    qtest_irq_intercept_in(qts, "/machine/soc/gic");

    for (unsigned int i = 0; i < ARRAY_SIZE(rk3588_dmacs); i++) {
        uint64_t base = rk3588_dmacs[i].base;
        unsigned int ev_spi = rk3588_dmacs[i].event_spi;
        uint32_t code_addr = 0x01000000U + i * 0x10000U;
        uint32_t src_addr = code_addr + 0x1000U;
        uint32_t dst_addr = code_addr + 0x2000U;

        /* Test both Secure (ns=0) and Non-Secure (ns=1) DMAGO transfers. */
        for (int ns = 0; ns <= 1; ns++) {
            uint8_t ch = (uint8_t)(i + ns * 3);
            uint8_t ev = (uint8_t)(ch + 1);
            size_t code_len;

            for (size_t b = 0; b < xfer_bytes; b++) {
                src_buf[b] = (uint8_t)(0x30 + i * 17 + ns * 53 + b);
            }
            qtest_memwrite(qts, src_addr, src_buf, xfer_bytes);
            qtest_memwrite(qts, dst_addr, zero_buf, xfer_bytes);

            code_len = build_m2m_program(code, src_addr, dst_addr, 16, ev);
            qtest_memwrite(qts, code_addr, code, code_len);

            qtest_writel(qts, base + PL330_INTEN, BIT(ev));
            g_assert_false(qtest_get_irq(qts, ev_spi));

            pl330_dmago(qts, base, ch, code_addr, ns != 0);

            /* Channel stopped cleanly without faults. */
            g_assert_cmpuint(qtest_readl(qts, base + PL330_CSR(ch)) & 0xf, ==,
                             0);
            g_assert_cmphex(qtest_readl(qts, base + PL330_FSRC), ==, 0);

            /* Verify transferred bytes match source exactly. */
            qtest_memread(qts, dst_addr, dst_buf, xfer_bytes);
            g_assert_cmpmem(dst_buf, xfer_bytes, src_buf, xfer_bytes);

            /* Event interrupt asserted on INTMIS and GIC SPI, then cleared. */
            g_assert_cmphex(qtest_readl(qts, base + PL330_INT_EVENT_RIS) &
                            BIT(ev), ==, BIT(ev));
            g_assert_cmphex(qtest_readl(qts, base + PL330_INTMIS) & BIT(ev),
                            ==, BIT(ev));
            g_assert_true(qtest_get_irq(qts, ev_spi));

            qtest_writel(qts, base + PL330_INTCLR, BIT(ev));
            g_assert_cmphex(qtest_readl(qts, base + PL330_INTMIS), ==, 0);
            g_assert_false(qtest_get_irq(qts, ev_spi));
        }
    }

    qtest_quit(qts);
}

static void test_dmac_multi_event_or_irq(void)
{
    QTestState *qts = rock5b_dmac_start(ROCK5B_MACHINE_NAME);
    uint64_t base = rk3588_dmacs[0].base;
    unsigned int ev_spi = rk3588_dmacs[0].event_spi;
    uint8_t code0[64], code1[64];
    uint8_t src[16] = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16 };
    size_t len0, len1;

    qtest_irq_intercept_in(qts, "/machine/soc/gic");
    qtest_memwrite(qts, 0x01101000, src, sizeof(src));

    len0 = build_m2m_program(code0, 0x01101000, 0x01102000, 1, 2);
    len1 = build_m2m_program(code1, 0x01101000, 0x01103000, 1, 11);
    qtest_memwrite(qts, 0x01100000, code0, len0);
    qtest_memwrite(qts, 0x01100100, code1, len1);

    qtest_writel(qts, base + PL330_INTEN, BIT(2) | BIT(11));
    pl330_dmago(qts, base, 0, 0x01100000, true);
    pl330_dmago(qts, base, 1, 0x01100100, true);

    g_assert_cmphex(qtest_readl(qts, base + PL330_INTMIS), ==,
                    BIT(2) | BIT(11));
    g_assert_true(qtest_get_irq(qts, ev_spi));

    /* Clearing only event 2 must keep the OR-ed GIC event line asserted. */
    qtest_writel(qts, base + PL330_INTCLR, BIT(2));
    g_assert_cmphex(qtest_readl(qts, base + PL330_INTMIS), ==, BIT(11));
    g_assert_true(qtest_get_irq(qts, ev_spi));

    /* Clearing event 11 drops the GIC line. */
    qtest_writel(qts, base + PL330_INTCLR, BIT(11));
    g_assert_cmphex(qtest_readl(qts, base + PL330_INTMIS), ==, 0);
    g_assert_false(qtest_get_irq(qts, ev_spi));

    qtest_quit(qts);
}

static void test_dmac_abort_fault_and_kill(void)
{
    QTestState *qts = rock5b_dmac_start(ROCK5B_MACHINE_NAME);
    const uint8_t bad_code[4] = { 0xff, 0xff, 0xff, 0xff };
    uint8_t good_code[64];
    uint8_t src[16] = { 0xa0, 0xa1, 0xa2, 0xa3, 0xa4, 0xa5, 0xa6, 0xa7,
                        0xa8, 0xa9, 0xaa, 0xab, 0xac, 0xad, 0xae, 0xaf };
    uint8_t dst[16];
    uint8_t zero[16] = { 0 };

    qtest_irq_intercept_in(qts, "/machine/soc/gic");

    for (unsigned int i = 0; i < ARRAY_SIZE(rk3588_dmacs); i++) {
        uint64_t base = rk3588_dmacs[i].base;
        unsigned int abort_spi = rk3588_dmacs[i].abort_spi;
        uint32_t bad_pc = 0x01200000U + i * 0x10000U;
        uint32_t good_pc = bad_pc + 0x100U;
        uint32_t src_addr = bad_pc + 0x1000U;
        uint32_t dst_addr = bad_pc + 0x2000U;
        size_t good_len;

        qtest_memwrite(qts, bad_pc, bad_code, sizeof(bad_code));
        g_assert_false(qtest_get_irq(qts, abort_spi));

        /* Executing an undefined opcode faults channel 2 and raises abort. */
        pl330_dmago(qts, base, 2, bad_pc, false);
        g_assert_cmphex(qtest_readl(qts, base + PL330_FSRC), ==, BIT(2));
        g_assert_cmphex(qtest_readl(qts, base + PL330_FTR(2)) &
                        PL330_FAULT_UNDEF_INSTR, ==, PL330_FAULT_UNDEF_INSTR);
        g_assert_true(qtest_get_irq(qts, abort_spi));

        /* DMAKILL clears the faulting channel and lowers irq_abort. */
        pl330_dmakill_chan(qts, base, 2);
        g_assert_cmphex(qtest_readl(qts, base + PL330_FSRC), ==, 0);
        g_assert_cmpuint(qtest_readl(qts, base + PL330_CSR(2)) & 0xf, ==, 0);
        g_assert_false(qtest_get_irq(qts, abort_spi));

        /* Verify the recovered channel can run a normal transfer afterward. */
        qtest_memwrite(qts, src_addr, src, sizeof(src));
        qtest_memwrite(qts, dst_addr, zero, sizeof(zero));
        good_len = build_m2m_program(good_code, src_addr, dst_addr, 1, 0);
        qtest_memwrite(qts, good_pc, good_code, good_len);
        pl330_dmago(qts, base, 2, good_pc, true);
        qtest_memread(qts, dst_addr, dst, sizeof(dst));
        g_assert_cmpmem(dst, sizeof(dst), src, sizeof(src));
    }

    qtest_quit(qts);
}

static void test_dmac_controller_isolation(void)
{
    QTestState *qts = rock5b_dmac_start(ROCK5B_MACHINE_NAME);
    uint8_t code[64];
    uint8_t src[16] = { 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88,
                        0x99, 0xaa, 0xbb, 0xcc, 0xdd, 0xee, 0xff, 0x01 };
    size_t len;

    qtest_irq_intercept_in(qts, "/machine/soc/gic");

    /* Each controller holds independent INTEN state. */
    qtest_writel(qts, rk3588_dmacs[0].base + PL330_INTEN, BIT(0));
    qtest_writel(qts, rk3588_dmacs[1].base + PL330_INTEN, BIT(3));
    qtest_writel(qts, rk3588_dmacs[2].base + PL330_INTEN, BIT(5));

    g_assert_cmphex(qtest_readl(qts, rk3588_dmacs[0].base + PL330_INTEN), ==,
                    BIT(0));
    g_assert_cmphex(qtest_readl(qts, rk3588_dmacs[1].base + PL330_INTEN), ==,
                    BIT(3));
    g_assert_cmphex(qtest_readl(qts, rk3588_dmacs[2].base + PL330_INTEN), ==,
                    BIT(5));

    /* Firing dmac1 event 3 asserts only SPI 89, leaving dmac0/dmac2 quiet. */
    qtest_memwrite(qts, 0x01301000, src, sizeof(src));
    len = build_m2m_program(code, 0x01301000, 0x01302000, 1, 3);
    qtest_memwrite(qts, 0x01300000, code, len);
    pl330_dmago(qts, rk3588_dmacs[1].base, 0, 0x01300000, true);

    g_assert_false(qtest_get_irq(qts, RK3588_DMAC0_EVENT_SPI));
    g_assert_true(qtest_get_irq(qts, RK3588_DMAC1_EVENT_SPI));
    g_assert_false(qtest_get_irq(qts, RK3588_DMAC2_EVENT_SPI));

    qtest_writel(qts, rk3588_dmacs[1].base + PL330_INTCLR, BIT(3));
    g_assert_false(qtest_get_irq(qts, RK3588_DMAC1_EVENT_SPI));

    qtest_quit(qts);
}

static void test_dmac_rock5b_plus(void)
{
    QTestState *qts = rock5b_dmac_start(ROCK5BPLUS_MACHINE_NAME);
    uint8_t code[64];
    uint8_t src[16] = { 0x5a, 0x5b, 0x5c, 0x5d, 0x5e, 0x5f, 0x60, 0x61,
                        0x62, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69 };
    uint8_t dst[16] = { 0 };
    size_t len;

    for (unsigned int i = 0; i < ARRAY_SIZE(rk3588_dmacs); i++) {
        uint64_t base = rk3588_dmacs[i].base;

        g_assert_cmphex(pl330_read_id4(qts, base + PL330_ALIAS_OFFSET +
                                       PL330_PERIPH_ID0), ==,
                        PL330_EXPECTED_PID);
    }

    qtest_memwrite(qts, 0x10401000, src, sizeof(src));
    qtest_memwrite(qts, 0x10402000, dst, sizeof(dst));
    len = build_m2m_program(code, 0x10401000, 0x10402000, 1, 0);
    qtest_memwrite(qts, 0x10400000, code, len);
    pl330_dmago(qts, rk3588_dmacs[2].base, 0, 0x10400000, true);
    qtest_memread(qts, 0x10402000, dst, sizeof(dst));
    g_assert_cmpmem(dst, sizeof(dst), src, sizeof(src));

    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);

    qtest_add_func("/rk3588/dmac/ids-and-config", test_dmac_ids_and_config);
    qtest_add_func("/rk3588/dmac/m2m-transfer-and-irq",
                   test_dmac_m2m_transfer_and_irq);
    qtest_add_func("/rk3588/dmac/multi-event-or-irq",
                   test_dmac_multi_event_or_irq);
    qtest_add_func("/rk3588/dmac/abort-fault-and-kill",
                   test_dmac_abort_fault_and_kill);
    qtest_add_func("/rk3588/dmac/controller-isolation",
                   test_dmac_controller_isolation);
    qtest_add_func("/rk3588/dmac/rock5b-plus", test_dmac_rock5b_plus);

    return g_test_run();
}
