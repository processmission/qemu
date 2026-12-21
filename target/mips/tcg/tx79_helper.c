/*
 * Toshiba TX79 (R5900) multimedia instruction helpers
 *
 * Copyright (c) 2026 Process Mission
 * Copyright (c) 2026 Mig Yang <temashking@foxmail.com>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Edge-case semantics (PMADDW/PMSUBW high word, PHMSBH odd words, divide
 * by zero) follow the PCSX2 interpreter, not hardware measurements.
 */

#include "qemu/osdep.h"
#include "cpu.h"
#include "exec/helper-proto.h"

/* A 128-bit GPR, HI or LO; lane 0 is the least significant. */
typedef struct MMIReg {
    uint64_t d[2];
} MMIReg;

static MMIReg mmi_get(CPUMIPSState *env, uint32_t r)
{
    return (MMIReg) { { env->active_tc.gpr[r], env->active_tc.gpr_hi[r] } };
}

static void mmi_set(CPUMIPSState *env, uint32_t r, MMIReg v)
{
    if (r) {
        env->active_tc.gpr[r] = v.d[0];
        env->active_tc.gpr_hi[r] = v.d[1];
    }
}

static MMIReg mmi_get_hi(CPUMIPSState *env)
{
    return (MMIReg) { { env->active_tc.HI[0], env->active_tc.HI[1] } };
}

static MMIReg mmi_get_lo(CPUMIPSState *env)
{
    return (MMIReg) { { env->active_tc.LO[0], env->active_tc.LO[1] } };
}

static void mmi_set_hilo(CPUMIPSState *env, MMIReg hi, MMIReg lo)
{
    env->active_tc.HI[0] = hi.d[0];
    env->active_tc.HI[1] = hi.d[1];
    env->active_tc.LO[0] = lo.d[0];
    env->active_tc.LO[1] = lo.d[1];
}

static uint64_t lane_u(MMIReg v, int i, int bits)
{
    return extract64(v.d[i * bits / 64], i * bits % 64, bits);
}

static int64_t lane_s(MMIReg v, int i, int bits)
{
    return sextract64(v.d[i * bits / 64], i * bits % 64, bits);
}

static void lane_set(MMIReg *v, int i, int bits, uint64_t x)
{
    v->d[i * bits / 64] = deposit64(v->d[i * bits / 64], i * bits % 64, bits,
                                    x);
}

static int64_t sat(int64_t x, int bits)
{
    return MIN(MAX(x, -(INT64_C(1) << (bits - 1))),
               (INT64_C(1) << (bits - 1)) - 1);
}

#define MMI_U(v, width) ((int64_t)((v) & MAKE_64BIT_MASK(0, width)))

/* Each lane of rd is expr of the signed lanes x of rs and y of rt. */
#define MMI_LANES(name, bits, expr)                                         \
void helper_mmi_##name(CPUMIPSState *env, uint32_t rd, uint32_t rs,      \
                       uint32_t rt)                                       \
{                                                                         \
    MMIReg a = mmi_get(env, rs), b = mmi_get(env, rt), d = { };           \
                                                                          \
    for (int i = 0; i < 128 / bits; i++) {                                \
        int64_t x = lane_s(a, i, bits), y = lane_s(b, i, bits);           \
                                                                          \
        lane_set(&d, i, bits, expr);                                      \
    }                                                                     \
    mmi_set(env, rd, d);                                                  \
}

/* Each lane of rd is expr of the signed lane y of rt. */
#define MMI_LANES_RT(name, bits, expr)                                      \
void helper_mmi_##name(CPUMIPSState *env, uint32_t rd, uint32_t rs,      \
                       uint32_t rt)                                       \
{                                                                         \
    MMIReg b = mmi_get(env, rt), d = { };                                 \
                                                                          \
    for (int i = 0; i < 128 / bits; i++) {                                \
        int64_t y = lane_s(b, i, bits);                                   \
                                                                          \
        lane_set(&d, i, bits, expr);                                      \
    }                                                                     \
    mmi_set(env, rd, d);                                                  \
}

MMI_LANES(pmaxw, 32, MAX(x, y))
MMI_LANES(pminw, 32, MIN(x, y))
MMI_LANES(pmaxh, 16, MAX(x, y))
MMI_LANES(pminh, 16, MIN(x, y))
MMI_LANES(paddsw, 32, sat(x + y, 32))
MMI_LANES(psubsw, 32, sat(x - y, 32))
MMI_LANES(paddsh, 16, sat(x + y, 16))
MMI_LANES(psubsh, 16, sat(x - y, 16))
MMI_LANES(paddsb, 8, sat(x + y, 8))
MMI_LANES(psubsb, 8, sat(x - y, 8))
MMI_LANES(psubuw, 32, MAX(MMI_U(x, 32) - MMI_U(y, 32), 0))
MMI_LANES(padduh, 16, MIN(MMI_U(x, 16) + MMI_U(y, 16), 0xffff))
MMI_LANES(psubuh, 16, MAX(MMI_U(x, 16) - MMI_U(y, 16), 0))
MMI_LANES(paddub, 8, MIN(MMI_U(x, 8) + MMI_U(y, 8), 0xff))
MMI_LANES(psubub, 8, MAX(MMI_U(x, 8) - MMI_U(y, 8), 0))
/* Halfwords 0-3 are subtracted, 4-7 added. */
MMI_LANES(padsbh, 16, i < 4 ? x - y : x + y)
/* The most negative value saturates. */
MMI_LANES_RT(pabsw, 32, MIN(y < 0 ? -y : y, INT32_MAX))
MMI_LANES_RT(pabsh, 16, MIN(y < 0 ? -y : y, INT16_MAX))
/* Between 1-5-5-5 halfwords and 8-8-8-8 words */
MMI_LANES_RT(pext5, 32, (MMI_U(y, 32) & 0x1f) << 3 |
             (MMI_U(y, 32) & 0x3e0) << 6 | (MMI_U(y, 32) & 0x7c00) << 9 |
             (MMI_U(y, 32) & 0x8000) << 16)
MMI_LANES_RT(ppac5, 32, (MMI_U(y, 32) >> 3 & 0x1f) |
             (MMI_U(y, 32) >> 6 & 0x3e0) | (MMI_U(y, 32) >> 9 & 0x7c00) |
             (MMI_U(y, 32) >> 16 & 0x8000))

/* Lane i of rd is lane sel[i] of rt, or of rs if SEL_RS is set. */
#define SEL_RS  0x80

static void mmi_shuffle(CPUMIPSState *env, uint32_t rd, uint32_t rs,
                        uint32_t rt, int bits, const uint8_t *sel)
{
    MMIReg a = mmi_get(env, rs), b = mmi_get(env, rt), d = { };

    for (int i = 0; i < 128 / bits; i++) {
        lane_set(&d, i, bits,
                 lane_u(sel[i] & SEL_RS ? a : b, sel[i] & ~SEL_RS, bits));
    }
    mmi_set(env, rd, d);
}

#define MMI_SHUFFLE(name, bits, ...)                                        \
void helper_mmi_##name(CPUMIPSState *env, uint32_t rd, uint32_t rs,      \
                       uint32_t rt)                                       \
{                                                                         \
    static const uint8_t sel[] = { __VA_ARGS__ };                         \
                                                                          \
    mmi_shuffle(env, rd, rs, rt, bits, sel);                              \
}

MMI_SHUFFLE(ppach, 16, 0, 2, 4, 6,
            SEL_RS | 0, SEL_RS | 2, SEL_RS | 4, SEL_RS | 6)
MMI_SHUFFLE(ppacb, 8, 0, 2, 4, 6, 8, 10, 12, 14,
            SEL_RS | 0, SEL_RS | 2, SEL_RS | 4, SEL_RS | 6,
            SEL_RS | 8, SEL_RS | 10, SEL_RS | 12, SEL_RS | 14)
MMI_SHUFFLE(pextuh, 16, 4, SEL_RS | 4, 5, SEL_RS | 5,
            6, SEL_RS | 6, 7, SEL_RS | 7)
MMI_SHUFFLE(pextub, 8, 8, SEL_RS | 8, 9, SEL_RS | 9,
            10, SEL_RS | 10, 11, SEL_RS | 11, 12, SEL_RS | 12,
            13, SEL_RS | 13, 14, SEL_RS | 14, 15, SEL_RS | 15)
MMI_SHUFFLE(pinth, 16, 0, SEL_RS | 4, 1, SEL_RS | 5,
            2, SEL_RS | 6, 3, SEL_RS | 7)
MMI_SHUFFLE(pinteh, 16, 0, SEL_RS | 0, 2, SEL_RS | 2,
            4, SEL_RS | 4, 6, SEL_RS | 6)
MMI_SHUFFLE(pexeh, 16, 2, 1, 0, 3, 6, 5, 4, 7)
MMI_SHUFFLE(prevh, 16, 3, 2, 1, 0, 7, 6, 5, 4)
MMI_SHUFFLE(pexch, 16, 0, 2, 1, 3, 4, 6, 5, 7)
MMI_SHUFFLE(pexew, 32, 2, 1, 0, 3)
MMI_SHUFFLE(pexcw, 32, 0, 2, 1, 3)

/* Words 0 and 2 of rt shifted by words 0 and 2 of rs, sign-extended */
static void mmi_shiftv(CPUMIPSState *env, uint32_t rd, uint32_t rs,
                       uint32_t rt, int op)
{
    MMIReg a = mmi_get(env, rs), b = mmi_get(env, rt), d = { };

    for (int k = 0; k < 2; k++) {
        uint32_t w = lane_u(b, 2 * k, 32);
        int s = lane_u(a, 2 * k, 32) & 0x1f;

        d.d[k] = (int32_t)(op < 0 ? w << s : op ? (int32_t)w >> s : w >> s);
    }
    mmi_set(env, rd, d);
}

void helper_mmi_psllvw(CPUMIPSState *env, uint32_t rd, uint32_t rs,
                       uint32_t rt)
{
    mmi_shiftv(env, rd, rs, rt, -1);
}

void helper_mmi_psrlvw(CPUMIPSState *env, uint32_t rd, uint32_t rs,
                       uint32_t rt)
{
    mmi_shiftv(env, rd, rs, rt, 0);
}

void helper_mmi_psravw(CPUMIPSState *env, uint32_t rd, uint32_t rs,
                       uint32_t rt)
{
    mmi_shiftv(env, rd, rs, rt, 1);
}

/* rd is the low 128 bits of rs:rt shifted right by SA bytes. */
void helper_mmi_qfsrv(CPUMIPSState *env, uint32_t rd, uint32_t rs,
                      uint32_t rt)
{
    MMIReg a = mmi_get(env, rs), b = mmi_get(env, rt), d;
    uint64_t w[4] = { b.d[0], b.d[1], a.d[0], a.d[1] };
    unsigned int sh = (env->active_tc.sa & 0xf) * 8;
    unsigned int q = sh / 64, r = sh % 64;

    for (int k = 0; k < 2; k++) {
        d.d[k] = r ? w[k + q] >> r | w[k + q + 1] << (64 - r) : w[k + q];
    }
    mmi_set(env, rd, d);
}

/*
 * The word multiplies and divides use words 0 and 2 of rs and rt, and
 * doublewords 0 and 1 of HI and LO.
 */
static void mmi_set_hilo_word(MMIReg *hi, MMIReg *lo, int k, uint32_t h,
                              uint32_t l)
{
    hi->d[k] = (int32_t)h;
    lo->d[k] = (int32_t)l;
}

/*
 * The high word of the sum is off by one in places, as PCSX2 and
 * DobieStation model it: the sum is divided by 2^32 - 1, and PMADDW adds
 * 0x70000000 for some rt in word 0.
 */
static void mmi_pmaddw(CPUMIPSState *env, uint32_t rd, uint32_t rs,
                       uint32_t rt, bool sub)
{
    MMIReg a = mmi_get(env, rs), b = mmi_get(env, rt), d;
    MMIReg hi = mmi_get_hi(env), lo = mmi_get_lo(env);

    for (int k = 0; k < 2; k++) {
        int64_t x = lane_s(a, 2 * k, 32), y = lane_s(b, 2 * k, 32);
        uint64_t p = x * y;
        uint64_t h = (uint64_t)lane_u(hi, 2 * k, 32) << 32;
        uint32_t l = lane_u(lo, 2 * k, 32);
        int64_t t = sub ? h - p : h + p;

        if (!sub && k == 0 && x != y &&
            ((y & 0x7fffffff) == 0 || (y & 0x7fffffff) == 0x7fffffff)) {
            t = (uint64_t)t + 0x70000000;
        }
        t /= INT64_C(0xffffffff);
        l = sub ? l - (uint32_t)p : l + (uint32_t)p;
        mmi_set_hilo_word(&hi, &lo, k, t, l);
        d.d[k] = deposit64(l, 32, 32, t);
    }
    mmi_set_hilo(env, hi, lo);
    mmi_set(env, rd, d);
}

void helper_mmi_pmaddw(CPUMIPSState *env, uint32_t rd, uint32_t rs,
                       uint32_t rt)
{
    mmi_pmaddw(env, rd, rs, rt, false);
}

void helper_mmi_pmsubw(CPUMIPSState *env, uint32_t rd, uint32_t rs,
                       uint32_t rt)
{
    mmi_pmaddw(env, rd, rs, rt, true);
}

/* PMULTW, PMULTUW and PMADDUW: rd gets the 64-bit results. */
static void mmi_pmultw(CPUMIPSState *env, uint32_t rd, uint32_t rs,
                       uint32_t rt, bool sign, bool acc)
{
    MMIReg a = mmi_get(env, rs), b = mmi_get(env, rt), d;
    MMIReg hi = mmi_get_hi(env), lo = mmi_get_lo(env);

    for (int k = 0; k < 2; k++) {
        uint64_t p;

        if (sign) {
            p = lane_s(a, 2 * k, 32) * lane_s(b, 2 * k, 32);
        } else {
            p = lane_u(a, 2 * k, 32) * lane_u(b, 2 * k, 32);
        }
        if (acc) {
            p += deposit64(lane_u(lo, 2 * k, 32), 32, 32,
                           lane_u(hi, 2 * k, 32));
        }
        mmi_set_hilo_word(&hi, &lo, k, p >> 32, p);
        d.d[k] = p;
    }
    mmi_set_hilo(env, hi, lo);
    mmi_set(env, rd, d);
}

void helper_mmi_pmultw(CPUMIPSState *env, uint32_t rd, uint32_t rs,
                       uint32_t rt)
{
    mmi_pmultw(env, rd, rs, rt, true, false);
}

void helper_mmi_pmultuw(CPUMIPSState *env, uint32_t rd, uint32_t rs,
                        uint32_t rt)
{
    mmi_pmultw(env, rd, rs, rt, false, false);
}

void helper_mmi_pmadduw(CPUMIPSState *env, uint32_t rd, uint32_t rs,
                        uint32_t rt)
{
    mmi_pmultw(env, rd, rs, rt, false, true);
}

/*
 * A signed divide by zero gives a quotient of 1 or -1 (against the sign of
 * the dividend) and the dividend as remainder; -2^31 / -1 gives -2^31.
 */
static void mmi_sdiv(int32_t x, int32_t y, uint32_t *q, uint32_t *r)
{
    if (x == INT32_MIN && y == -1) {
        *q = INT32_MIN;
        *r = 0;
    } else if (y) {
        *q = x / y;
        *r = x % y;
    } else {
        *q = x < 0 ? 1 : -1;
        *r = x;
    }
}

void helper_mmi_pdivw(CPUMIPSState *env, uint32_t rd, uint32_t rs,
                      uint32_t rt)
{
    MMIReg a = mmi_get(env, rs), b = mmi_get(env, rt);
    MMIReg hi = mmi_get_hi(env), lo = mmi_get_lo(env);
    uint32_t q, r;

    for (int k = 0; k < 2; k++) {
        mmi_sdiv(lane_s(a, 2 * k, 32), lane_s(b, 2 * k, 32), &q, &r);
        mmi_set_hilo_word(&hi, &lo, k, r, q);
    }
    mmi_set_hilo(env, hi, lo);
}

/* An unsigned divide by zero gives all ones and the dividend. */
void helper_mmi_pdivuw(CPUMIPSState *env, uint32_t rd, uint32_t rs,
                       uint32_t rt)
{
    MMIReg a = mmi_get(env, rs), b = mmi_get(env, rt);
    MMIReg hi = mmi_get_hi(env), lo = mmi_get_lo(env);

    for (int k = 0; k < 2; k++) {
        uint32_t x = lane_u(a, 2 * k, 32), y = lane_u(b, 2 * k, 32);

        mmi_set_hilo_word(&hi, &lo, k, y ? x % y : x, y ? x / y : -1);
    }
    mmi_set_hilo(env, hi, lo);
}

/* The four words of rs divided by halfword 0 of rt, into the HI/LO words */
void helper_mmi_pdivbw(CPUMIPSState *env, uint32_t rd, uint32_t rs,
                       uint32_t rt)
{
    MMIReg a = mmi_get(env, rs), b = mmi_get(env, rt), hi = { }, lo = { };
    uint32_t q, r;

    for (int i = 0; i < 4; i++) {
        mmi_sdiv(lane_s(a, i, 32), lane_s(b, 0, 16), &q, &r);
        lane_set(&hi, i, 32, r);
        lane_set(&lo, i, 32, q);
    }
    mmi_set_hilo(env, hi, lo);
}

/*
 * The halfword multiplies put the products of halfwords 0, 1, 4 and 5
 * in words 0-3 of LO and those of 2, 3, 6 and 7 in words 0-3 of HI.  rd
 * gets words 0 and 2 of LO and HI.
 */
static void mmi_set_rd_hilo(CPUMIPSState *env, uint32_t rd, MMIReg hi,
                            MMIReg lo)
{
    MMIReg d = { };

    for (int k = 0; k < 2; k++) {
        lane_set(&d, 2 * k, 32, lane_u(lo, 2 * k, 32));
        lane_set(&d, 2 * k + 1, 32, lane_u(hi, 2 * k, 32));
    }
    mmi_set_hilo(env, hi, lo);
    mmi_set(env, rd, d);
}

/* acc: 0 for PMULTH, 1 for PMADDH, -1 for PMSUBH */
static void mmi_pmulth(CPUMIPSState *env, uint32_t rd, uint32_t rs,
                       uint32_t rt, int acc)
{
    MMIReg a = mmi_get(env, rs), b = mmi_get(env, rt);
    MMIReg hi = mmi_get_hi(env), lo = mmi_get_lo(env);

    for (int i = 0; i < 8; i++) {
        MMIReg *dst = i & 2 ? &hi : &lo;
        int w = (i & 1) | (i & 4) >> 1;
        uint32_t p = lane_s(a, i, 16) * lane_s(b, i, 16);
        uint32_t old = lane_u(*dst, w, 32);

        lane_set(dst, w, 32, acc > 0 ? old + p : acc < 0 ? old - p : p);
    }
    mmi_set_rd_hilo(env, rd, hi, lo);
}

void helper_mmi_pmulth(CPUMIPSState *env, uint32_t rd, uint32_t rs,
                       uint32_t rt)
{
    mmi_pmulth(env, rd, rs, rt, 0);
}

void helper_mmi_pmaddh(CPUMIPSState *env, uint32_t rd, uint32_t rs,
                       uint32_t rt)
{
    mmi_pmulth(env, rd, rs, rt, 1);
}

void helper_mmi_pmsubh(CPUMIPSState *env, uint32_t rd, uint32_t rs,
                       uint32_t rt)
{
    mmi_pmulth(env, rd, rs, rt, -1);
}

/*
 * Pairs of halfword products go to LO, HI, LO and HI words 0, 0, 2 and 2;
 * the next word gets the odd product, inverted by PHMSBH, as PCSX2 models.
 */
static void mmi_phmadh(CPUMIPSState *env, uint32_t rd, uint32_t rs,
                       uint32_t rt, bool sub)
{
    MMIReg a = mmi_get(env, rs), b = mmi_get(env, rt);
    MMIReg hi = mmi_get_hi(env), lo = mmi_get_lo(env);

    for (int k = 0; k < 4; k++) {
        MMIReg *dst = k & 1 ? &hi : &lo;
        uint32_t odd = lane_s(a, 2 * k + 1, 16) * lane_s(b, 2 * k + 1, 16);
        uint32_t even = lane_s(a, 2 * k, 16) * lane_s(b, 2 * k, 16);

        lane_set(dst, k & 2, 32, sub ? odd - even : odd + even);
        lane_set(dst, (k & 2) + 1, 32, sub ? ~odd : odd);
    }
    mmi_set_rd_hilo(env, rd, hi, lo);
}

void helper_mmi_phmadh(CPUMIPSState *env, uint32_t rd, uint32_t rs,
                       uint32_t rt)
{
    mmi_phmadh(env, rd, rs, rt, false);
}

void helper_mmi_phmsbh(CPUMIPSState *env, uint32_t rd, uint32_t rs,
                       uint32_t rt)
{
    mmi_phmadh(env, rd, rs, rt, true);
}

/* Formats 0 to 4 are LW, UW, SLW, LH and SH; the translator checks fmt. */
void helper_mmi_pmfhl(CPUMIPSState *env, uint32_t rd, uint32_t fmt)
{
    MMIReg hi = mmi_get_hi(env), lo = mmi_get_lo(env), d = { };

    switch (fmt) {
    case 0:
    case 1:
        for (int k = 0; k < 2; k++) {
            lane_set(&d, 2 * k, 32, lane_u(lo, 2 * k + fmt, 32));
            lane_set(&d, 2 * k + 1, 32, lane_u(hi, 2 * k + fmt, 32));
        }
        break;
    case 2:
        for (int k = 0; k < 2; k++) {
            int64_t v = deposit64(lane_u(lo, 2 * k, 32), 32, 32,
                                  lane_u(hi, 2 * k, 32));

            d.d[k] = sat(v, 32);
        }
        break;
    case 3:
        for (int i = 0; i < 8; i++) {
            lane_set(&d, i, 16, lane_u(i & 2 ? hi : lo,
                                       (i & 1) * 2 + (i & 4), 16));
        }
        break;
    case 4:
        for (int i = 0; i < 8; i++) {
            int w = (i & 1) | (i & 4) >> 1;

            lane_set(&d, i, 16, sat(lane_s(i & 2 ? hi : lo, w, 32), 16));
        }
        break;
    default:
        g_assert_not_reached();
    }
    mmi_set(env, rd, d);
}

/* Words 0-3 of rs go to words 0 and 2 of LO and HI. */
void helper_mmi_pmthl(CPUMIPSState *env, uint32_t rs)
{
    MMIReg a = mmi_get(env, rs), hi = mmi_get_hi(env), lo = mmi_get_lo(env);

    for (int k = 0; k < 2; k++) {
        lane_set(&lo, 2 * k, 32, lane_u(a, 2 * k, 32));
        lane_set(&hi, 2 * k, 32, lane_u(a, 2 * k + 1, 32));
    }
    mmi_set_hilo(env, hi, lo);
}
