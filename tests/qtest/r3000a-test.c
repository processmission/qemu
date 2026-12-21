/*
 * QTest testcase for the R3000A CPU
 *
 * Copyright (c) 2026 Process Mission
 * Copyright (c) 2026 Mig Yang <temashking@foxmail.com>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "qemu/bswap.h"
#include "libqtest.h"

/* The Malta flash, mapped at the reset vector */
#define ROM_SIZE        0x1000
#define ROM_HANDLER     0x180
#define ROM_MAIN        0x200
#define ROM_MAIN_PC     0xbfc00200

#define RAM_VECTOR      0x80
#define RAM_USER        0x2000
#define RESULT          0x1000
#define FAULTS          0x1200
#define USER_RESULT     0x1f00
#define DONE            0x1ffc
#define TIMEOUT_US      (10 * G_USEC_PER_SEC)

#define CAUSE_MASK      0xb000037c
#define CAUSE_BD        0x80000000
#define CAUSE_INT       0x00000100
#define CAUSE_ADEL      0x10
#define CAUSE_ADES      0x14
#define CAUSE_SYS       0x20
#define CAUSE_BP        0x24
#define CAUSE_RI        0x28
#define CAUSE_CPU       0x2c

static const uint32_t reset_code[] = {
    0x1000007f, /* b main */
    0x00000000, /* nop */
};

/*
 * The exception vector: record Cause, EPC, Status and BadVAddr at s5,
 * then skip the instruction, or for an interrupt clear Cause.
 */
static const uint32_t handler_code[] = {
    0x401a6800, /* mfc0 k0, $13 */
    0x401b7000, /* mfc0 k1, $14 */
    0x00140900, /* sll at, s4, 4 */
    0x00350821, /* addu at, at, s5 */
    0xac3a0000, /* sw k0, 0(at) */
    0xac3b0004, /* sw k1, 4(at) */
    0x401a6000, /* mfc0 k0, $12 */
    0x00000000, /* nop */
    0xac3a0008, /* sw k0, 8(at) */
    0x401a4000, /* mfc0 k0, $8 */
    0x00000000, /* nop */
    0xac3a000c, /* sw k0, 12(at) */
    0x26940001, /* addiu s4, s4, 1 */
    0x401a6800, /* mfc0 k0, $13 */
    0x00000000, /* nop */
    0x3341007c, /* andi at, k0, 0x7c */
    0x14200004, /* bnez at, 1f */
    0x00000000, /* nop */
    0x40806800, /* mtc0 zero, $13 */
    0x03600008, /* jr k1 */
    0x42000010, /* rfe */
    0x07400003, /* 1: bltz k0, 2f */
    0x277b0004, /* addiu k1, k1, 4 */
    0x03600008, /* jr k1 */
    0x42000010, /* rfe */
    0x277b0004, /* 2: addiu k1, k1, 4 */
    0x03600008, /* jr k1 */
    0x42000010, /* rfe */
};

/* The vector with BEV clear: count the entry in s6, then go to the handler */
static const uint32_t ram_vector_code[] = {
    0x3c1abfc0, /* lui k0, 0xbfc0 */
    0x375a0180, /* ori k0, k0, 0x180 */
    0x03400008, /* jr k0 */
    0x26d60001, /* addiu s6, s6, 1 */
};

/*
 * Results at s0: PRId, Status after reset, the writable Cause and Status
 * bits, the breakpoint and unimplemented registers, the KU/IE stack, the
 * vectors, and the stores with Status.IsC set.  Then the exceptions and
 * an interrupt that an RFE in a delay slot unmasks.
 */
static const uint32_t main_code[] = {
    0x3c10a000, /* lui s0, 0xa000 */
    0x36101000, /* ori s0, s0, 0x1000 */
    0x3c15a000, /* lui s5, 0xa000 */
    0x36b51200, /* ori s5, s5, 0x1200 */
    0x0000a025, /* move s4, zero */
    0x0000b025, /* move s6, zero */
    0x40087800, /* mfc0 t0, $15 */
    0x40096000, /* mfc0 t1, $12 */
    0xae080000, /* sw t0, 0x00(s0) */
    0xae090004, /* sw t1, 0x04(s0) */
    0x2408ffff, /* addiu t0, zero, -1 */
    0x40886800, /* mtc0 t0, $13 */
    0x00000000, /* nop */
    0x40096800, /* mfc0 t1, $13 */
    0x40806800, /* mtc0 zero, $13 */
    0xae090008, /* sw t1, 0x08(s0) */
    0x2408fffc, /* addiu t0, zero, -4 */
    0x40886000, /* mtc0 t0, $12 */
    0x00000000, /* nop */
    0x40096000, /* mfc0 t1, $12 */
    0x3c080040, /* lui t0, 0x0040 */
    0x40886000, /* mtc0 t0, $12 */
    0x00000000, /* nop */
    0xae09000c, /* sw t1, 0x0c(s0) */
    0x3c081111, /* lui t0, 0x1111 */
    0x3c092222, /* lui t1, 0x2222 */
    0x3c0a3333, /* lui t2, 0x3333 */
    0x3c0b4444, /* lui t3, 0x4444 */
    0x3c0c5555, /* lui t4, 0x5555 */
    0x40881800, /* mtc0 t0, $3 */
    0x40892800, /* mtc0 t1, $5 */
    0x408a3800, /* mtc0 t2, $7 */
    0x408b4800, /* mtc0 t3, $9 */
    0x408c5800, /* mtc0 t4, $11 */
    0x408c2000, /* mtc0 t4, $4 */
    0x40081800, /* mfc0 t0, $3 */
    0x40092800, /* mfc0 t1, $5 */
    0x400a3800, /* mfc0 t2, $7 */
    0x400b4800, /* mfc0 t3, $9 */
    0x400c5800, /* mfc0 t4, $11 */
    0xae080010, /* sw t0, 0x10(s0) */
    0xae090014, /* sw t1, 0x14(s0) */
    0xae0a0018, /* sw t2, 0x18(s0) */
    0xae0b001c, /* sw t3, 0x1c(s0) */
    0xae0c0020, /* sw t4, 0x20(s0) */
    0x40082000, /* mfc0 t0, $4 */
    0x40095000, /* mfc0 t1, $10 */
    0xae080024, /* sw t0, 0x24(s0) */
    0xae090028, /* sw t1, 0x28(s0) */
    0x3c080040, /* lui t0, 0x0040 */
    0x3508000d, /* ori t0, t0, 0x0d */
    0x40886000, /* mtc0 t0, $12 */
    0x00000000, /* nop */
    0x0000000c, /* syscall */
    0x40096000, /* mfc0 t1, $12 */
    0xae160030, /* sw s6, 0x30(s0) */
    0xae09002c, /* sw t1, 0x2c(s0) */
    0x40806000, /* mtc0 zero, $12 */
    0x00000000, /* nop */
    0x0000000d, /* break */
    0xae160034, /* sw s6, 0x34(s0) */
    0x10000001, /* beq zero, zero, 3f */
    0x0000000d, /* break */
    0x42000018, /* 3: eret */
    0x50000001, /* beql zero, zero, .+8 */
    0x00000000, /* nop */
    0x42000020, /* wait */
    0x42000002, /* tlbwi */
    0x40086001, /* mfc0 t0, $12, 1 */
    0xc2080000, /* ll t0, 0(s0) */
    0x340b0002, /* ori t3, zero, 2 */
    0x34080114, /* 4: ori t0, zero, 0x114 */
    0x40886000, /* mtc0 t0, $12 */
    0x256bffff, /* addiu t3, t3, -1 */
    0x15600003, /* bnez t3, 5f */
    0x00000000, /* nop */
    0x34090100, /* ori t1, zero, 0x100 */
    0x40896800, /* mtc0 t1, $13 */
    0x10000001, /* 5: b 6f */
    0x42000010, /* rfe */
    0x258c0001, /* 6: addiu t4, t4, 1 */
    0x1560fff5, /* bnez t3, 4b */
    0x00000000, /* nop */
    0x40806000, /* mtc0 zero, $12 */
    0x3c0da000, /* lui t5, 0xa000 */
    0x35ad1100, /* ori t5, t5, 0x1100 */
    0x3c0e8000, /* lui t6, 0x8000 */
    0x35ce1104, /* ori t6, t6, 0x1104 */
    0x3c0fbf00, /* lui t7, 0xbf00 */
    0x35ef0408, /* ori t7, t7, 0x0408 */
    0x3c18be00, /* lui t8, 0xbe00 */
    0x34080011, /* ori t0, zero, 0x11 */
    0xada80000, /* sw t0, 0(t5) */
    0xadc80000, /* sw t0, 0(t6) */
    0xade00000, /* sw zero, 0(t7) */
    0x3c080001, /* lui t0, 0x0001 */
    0x40886000, /* mtc0 t0, $12 */
    0x00000000, /* nop */
    0x34090022, /* ori t1, zero, 0x22 */
    0xada90000, /* sw t1, 0(t5) */
    0xadc90000, /* sw t1, 0(t6) */
    0x3409005a, /* ori t1, zero, 0x5a */
    0xade90000, /* sw t1, 0(t7) */
    0x3c099898, /* lui t1, 0x9898 */
    0x35299898, /* ori t1, t1, 0x9898 */
    0xaf090000, /* sw t1, 0(t8) */
    0x8daa0000, /* lw t2, 0(t5) */
    0x40806000, /* mtc0 zero, $12 */
    0x00000000, /* nop */
    0xae0a0038, /* sw t2, 0x38(s0) */
    0x8daa0000, /* lw t2, 0(t5) */
    0x00000000, /* nop */
    0xae0a003c, /* sw t2, 0x3c(s0) */
    0x8dca0000, /* lw t2, 0(t6) */
    0x00000000, /* nop */
    0xae0a0040, /* sw t2, 0x40(s0) */
    0x8dea0000, /* lw t2, 0(t7) */
    0x00000000, /* nop */
    0xae0a0044, /* sw t2, 0x44(s0) */
    0x34090033, /* ori t1, zero, 0x33 */
    0xada90000, /* sw t1, 0(t5) */
    0x8daa0000, /* lw t2, 0(t5) */
    0x00000000, /* nop */
    0xae0a0048, /* sw t2, 0x48(s0) */
    0x8f0a0000, /* lw t2, 0(t8) */
    0x00000000, /* nop */
    0xae0a004c, /* sw t2, 0x4c(s0) */
    0x3c099898, /* lui t1, 0x9898 */
    0x35299898, /* ori t1, t1, 0x9898 */
    0xaf090000, /* sw t1, 0(t8) */
    0x8f0a0040, /* lw t2, 0x40(t8) */
    0x00000000, /* nop */
    0xae0a0050, /* sw t2, 0x50(s0) */
    0x2409ffff, /* addiu t1, zero, -1 */
    0xaf090000, /* sw t1, 0(t8) */
    0x34080008, /* ori t0, zero, 0x08 */
    0x40886000, /* mtc0 t0, $12 */
    0x34082000, /* ori t0, zero, 0x2000 */
    0x01000008, /* jr t0 */
    0x42000010, /* rfe */
};

/* In user mode: kseg accesses, COP0 without CU0, then kuseg accesses */
static const uint32_t user_code[] = {
    0x8e080000, /* lw t0, 0(s0) */
    0xae080000, /* sw t0, 0(s0) */
    0x40086000, /* mfc0 t0, $12 */
    0x42000010, /* rfe */
    0x8c091000, /* lw t1, 0x1000(zero) */
    0x00000000, /* nop */
    0xac091f00, /* sw t1, 0x1f00(zero) */
    0x34090001, /* ori t1, zero, 1 */
    0xac091ffc, /* sw t1, 0x1ffc(zero) */
    0x1000ffff, /* 7: b 7b */
    0x00000000, /* nop */
};

static char *make_rom(void)
{
    g_autofree uint8_t *rom = g_malloc0(ROM_SIZE);
    char *path;
    int fd;

    /*
     * Malta swaps the words of its flash on little-endian targets, so
     * big-endian words fit both.
     */
    for (int i = 0; i < ARRAY_SIZE(reset_code); i++) {
        stl_be_p(rom + i * 4, reset_code[i]);
    }
    for (int i = 0; i < ARRAY_SIZE(handler_code); i++) {
        stl_be_p(rom + ROM_HANDLER + i * 4, handler_code[i]);
    }
    for (int i = 0; i < ARRAY_SIZE(main_code); i++) {
        stl_be_p(rom + ROM_MAIN + i * 4, main_code[i]);
    }
    fd = g_file_open_tmp("r3000a-rom-XXXXXX", &path, NULL);
    g_assert(fd >= 0);
    g_assert(write(fd, rom, ROM_SIZE) == ROM_SIZE);
    close(fd);
    return path;
}

static void write_words(QTestState *qts, uint64_t addr, const uint32_t *w,
                        size_t n)
{
    for (size_t i = 0; i < n; i++) {
        qtest_writel(qts, addr + i * 4, w[i]);
    }
}

static size_t code_index(const uint32_t *code, size_t n, uint32_t insn)
{
    for (size_t i = 0; i < n; i++) {
        if (code[i] == insn) {
            return i;
        }
    }
    g_assert_not_reached();
}

static void assert_fault(QTestState *qts, int i, uint32_t cause,
                         uint32_t epc, uint32_t status)
{
    uint64_t f = FAULTS + i * 16;

    g_test_message("fault %d", i);
    g_assert_cmphex(qtest_readl(qts, f) & CAUSE_MASK, ==, cause);
    g_assert_cmphex(qtest_readl(qts, f + 4), ==, epc);
    g_assert_cmphex(qtest_readl(qts, f + 8), ==, status);
}

static void test_r3000a(void)
{
    static const uint32_t results[] = {
        /* PRId, Status after reset (BEV), Cause and Status writes */
        0x0000001f, 0x00400000, 0x00000300, 0x1043ff3c,
        /* BPC, BDA, DCIC, BDAM and BPCM; unimplemented registers */
        0x11110000, 0x22220000, 0x33330000, 0x44440000, 0x55550000,
        0xffffffff, 0xffffffff,
        /* Status after SYSCALL and RFE, then entries to the RAM vector */
        0x0040003d, 0, 1,
        /* IsC: RAM, I/O, normal RAM store, ROMD isolated store, ROMD CFI */
        0x11, 0x11, 0x11, 0x5a, 0x33, 0x1000007f, 0x51,
    };
    g_autofree char *rom = make_rom();
    QTestState *qts = qtest_initf("-M malta -cpu R3000A -bios %s "
                                  "-accel tcg -S", rom);
    size_t n = ARRAY_SIZE(main_code);
    uint32_t sys = ROM_MAIN_PC + code_index(main_code, n, 0x0000000c) * 4;
    uint32_t brk = ROM_MAIN_PC + code_index(main_code, n, 0x0000000d) * 4;
    uint32_t ri = ROM_MAIN_PC + code_index(main_code, n, 0x42000018) * 4;
    uint32_t irq = ROM_MAIN_PC + code_index(main_code, n, 0x258c0001) * 4;
    gint64 end = g_get_monotonic_time() + TIMEOUT_US;

    unlink(rom);
    write_words(qts, RAM_VECTOR, ram_vector_code, ARRAY_SIZE(ram_vector_code));
    write_words(qts, RAM_USER, user_code, ARRAY_SIZE(user_code));
    qtest_qmp_assert_success(qts, "{ 'execute': 'cont' }");
    while (qtest_readl(qts, DONE) != 1) {
        if (g_get_monotonic_time() > end) {
            g_autofree char *regs = qtest_hmp(qts, "info registers");

            g_test_message("guest did not finish: %s", regs);
            g_assert_not_reached();
        }
        g_usleep(10 * 1000);
    }

    for (int i = 0; i < ARRAY_SIZE(results); i++) {
        g_test_message("result 0x%x", i * 4);
        g_assert_cmphex(qtest_readl(qts, RESULT + i * 4), ==, results[i]);
    }
    g_assert_cmphex(qtest_readl(qts, USER_RESULT), ==, 0x1f);

    /* SYSCALL with BEV set pushes the KU/IE stack, BREAK with BEV clear */
    assert_fault(qts, 0, CAUSE_SYS, sys, 0x00400034);
    assert_fault(qts, 1, CAUSE_BP, brk, 0);
    /* in a delay slot, EPC is the branch */
    assert_fault(qts, 2, CAUSE_BD | CAUSE_BP, brk + 8, 0);
    /* ERET, BEQL, WAIT, TLBWI, MFC0 with sel 1 and LL are reserved */
    assert_fault(qts, 3, CAUSE_RI, ri, 0);
    assert_fault(qts, 4, CAUSE_RI, ri + 4, 0);
    for (int i = 0; i < 4; i++) {
        assert_fault(qts, 5 + i, CAUSE_RI, ri + 12 + i * 4, 0);
    }
    /* the interrupt comes at the branch target, with IEc and IEp pushed */
    assert_fault(qts, 9, CAUSE_INT, irq, 0x00000114);
    /* user mode: kseg accesses, then MFC0 and RFE without CU0 */
    assert_fault(qts, 10, CAUSE_ADEL, RAM_USER, 0x00000008);
    assert_fault(qts, 11, CAUSE_ADES, RAM_USER + 4, 0x00000008);
    g_assert_cmphex(qtest_readl(qts, FAULTS + 10 * 16 + 12), ==, 0xa0001000);
    g_assert_cmphex(qtest_readl(qts, FAULTS + 11 * 16 + 12), ==, 0xa0001000);
    assert_fault(qts, 12, CAUSE_CPU, RAM_USER + 8, 0x00000008);
    assert_fault(qts, 13, CAUSE_CPU, RAM_USER + 12, 0x00000008);
    g_assert_cmphex(qtest_readl(qts, FAULTS + 14 * 16), ==, 0);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);

    if (qtest_has_accel("tcg") && qtest_has_machine("malta")) {
        qtest_add_func("r3000a/cpu", test_r3000a);
    }
    return g_test_run();
}
