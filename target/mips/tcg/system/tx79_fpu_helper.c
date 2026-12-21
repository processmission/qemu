/*
 * TX79 FPU helpers
 *
 * Copyright (c) 2026 Process Mission
 * Copyright (c) 2026 Mig Yang <temashking@foxmail.com>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Based on the PCSX2 interpreter (pcsx2/FPU.cpp); DIV.S clears I and D
 * before checking the divisor, matching the PCSX2 recompilers.  Results
 * on real R5900 hardware can differ in the least significant bit.
 */

#include "qemu/osdep.h"
#include "cpu.h"
#include "exec/helper-proto.h"
#include "fpu/softfloat.h"

#define TX79_FMAX              0x7f7fffff

/*
 * The FPU has no infinity, NaN or denormal: an operand with exponent 0
 * reads as zero, and one with exponent 255 as the largest normal.
 */
static float32 tx79_in(uint32_t v)
{
    switch (extract32(v, 23, 8)) {
    case 0:
        return make_float32(v & 0x80000000);
    case 0xff:
        return make_float32((v & 0x80000000) | TX79_FMAX);
    default:
        return make_float32(v);
    }
}

static void tx79_status(float_status *st)
{
    memset(st, 0, sizeof(*st));
    set_float_rounding_mode(float_round_to_zero, st);
}

/*
 * Clamp a result: an overflow gives the largest normal and sets O, and
 * an underflow gives zero and sets U.  Each flag is cleared when it does
 * not happen, unless the flags mask leaves it out.
 */
static uint32_t tx79_out(CPUMIPSState *env, float32 r, float_status *st,
                          uint32_t flags)
{
    uint32_t v = float32_val(r);
    uint32_t *fcr31 = &env->active_fpu.fcr31;

    if (get_float_exception_flags(st) & float_flag_overflow) {
        *fcr31 |= flags & (TX79_FCR31_O | TX79_FCR31_SO);
        return (v & 0x80000000) | TX79_FMAX;
    }
    *fcr31 &= ~(flags & TX79_FCR31_O);
    if ((get_float_exception_flags(st) & float_flag_underflow) ||
        (!extract32(v, 23, 8) && extract32(v, 0, 23))) {
        *fcr31 |= flags & (TX79_FCR31_U | TX79_FCR31_SU);
        return v & 0x80000000;
    }
    *fcr31 &= ~(flags & TX79_FCR31_U);
    return v;
}

#define TX79_OU_FLAGS  (TX79_FCR31_OU | TX79_FCR31_SOU)

uint32_t helper_tx79_add_s(CPUMIPSState *env, uint32_t fs, uint32_t ft)
{
    float_status st;

    tx79_status(&st);
    return tx79_out(env, float32_add(tx79_in(fs), tx79_in(ft), &st), &st,
                     TX79_OU_FLAGS);
}

uint32_t helper_tx79_sub_s(CPUMIPSState *env, uint32_t fs, uint32_t ft)
{
    float_status st;

    tx79_status(&st);
    return tx79_out(env, float32_sub(tx79_in(fs), tx79_in(ft), &st), &st,
                     TX79_OU_FLAGS);
}

uint32_t helper_tx79_mul_s(CPUMIPSState *env, uint32_t fs, uint32_t ft)
{
    float_status st;

    tx79_status(&st);
    return tx79_out(env, float32_mul(tx79_in(fs), tx79_in(ft), &st), &st,
                     TX79_OU_FLAGS);
}

/* ACC + fs * ft, or ACC - fs * ft; the product is clamped on its own. */
uint32_t helper_tx79_madd_s(CPUMIPSState *env, uint32_t fs, uint32_t ft,
                             uint32_t sub)
{
    float32 acc = tx79_in(env->active_fpu.tx79_acc);
    float32 prod;
    float_status st;

    tx79_status(&st);
    prod = float32_mul(tx79_in(fs), tx79_in(ft), &st);
    prod = tx79_in(float32_val(prod));
    set_float_exception_flags(0, &st);
    return tx79_out(env, sub ? float32_sub(acc, prod, &st) :
                     float32_add(acc, prod, &st), &st, TX79_OU_FLAGS);
}

/*
 * DIV.S clears I and D; a zero divisor sets D, or I for 0 / 0, and gives
 * the largest normal.
 */
uint32_t helper_tx79_div_s(CPUMIPSState *env, uint32_t fs, uint32_t ft)
{
    float_status st;

    env->active_fpu.fcr31 &= ~(TX79_FCR31_I | TX79_FCR31_D);
    if (!extract32(ft, 23, 8)) {
        env->active_fpu.fcr31 |= extract32(fs, 23, 8) ?
            TX79_FCR31_D | TX79_FCR31_SD : TX79_FCR31_I | TX79_FCR31_SI;
        return ((fs ^ ft) & 0x80000000) | TX79_FMAX;
    }
    tx79_status(&st);
    return tx79_out(env, float32_div(tx79_in(fs), tx79_in(ft), &st), &st,
                     0);
}

/* SQRT.S takes ft; a negative ft sets I and uses its magnitude. */
uint32_t helper_tx79_sqrt_s(CPUMIPSState *env, uint32_t ft)
{
    float_status st;

    env->active_fpu.fcr31 &= ~(TX79_FCR31_I | TX79_FCR31_D);
    if (!extract32(ft, 23, 8)) {
        return ft & 0x80000000;
    }
    if (ft & 0x80000000) {
        env->active_fpu.fcr31 |= TX79_FCR31_I | TX79_FCR31_SI;
    }
    tx79_status(&st);
    return float32_val(float32_sqrt(float32_abs(tx79_in(ft)), &st));
}

/* fs / sqrt(ft), with D for a zero ft and I for a negative one. */
uint32_t helper_tx79_rsqrt_s(CPUMIPSState *env, uint32_t fs, uint32_t ft)
{
    float_status st;
    float32 root;

    env->active_fpu.fcr31 &= ~(TX79_FCR31_I | TX79_FCR31_D);
    if (!extract32(ft, 23, 8)) {
        env->active_fpu.fcr31 |= TX79_FCR31_D | TX79_FCR31_SD;
        return (ft & 0x80000000) | TX79_FMAX;
    }
    if (ft & 0x80000000) {
        env->active_fpu.fcr31 |= TX79_FCR31_I | TX79_FCR31_SI;
    }
    tx79_status(&st);
    root = float32_sqrt(float32_abs(tx79_in(ft)), &st);
    return tx79_out(env, float32_div(tx79_in(fs), root, &st), &st, 0);
}

/* C.F, C.EQ, C.LT and C.LE: cond bit 0 is "equal" and bit 1 "less". */
void helper_tx79_c_s(CPUMIPSState *env, uint32_t fs, uint32_t ft,
                      uint32_t cond)
{
    float_status st;
    FloatRelation rel;
    bool c;

    tx79_status(&st);
    rel = float32_compare_quiet(tx79_in(fs), tx79_in(ft), &st);
    c = ((cond & 1) && rel == float_relation_equal) ||
        ((cond & 2) && rel == float_relation_less);
    if (c) {
        env->active_fpu.fcr31 |= TX79_FCR31_C;
    } else {
        env->active_fpu.fcr31 &= ~TX79_FCR31_C;
    }
}

uint32_t helper_tx79_cvt_s_w(uint32_t fs)
{
    float_status st;

    tx79_status(&st);
    return float32_val(int32_to_float32(fs, &st));
}

/* A magnitude of 2^31 or more saturates by sign. */
uint32_t helper_tx79_cvt_w_s(uint32_t fs)
{
    float_status st;

    if (extract32(fs, 23, 8) > 157) {
        return fs & 0x80000000 ? 0x80000000 : 0x7fffffff;
    }
    tx79_status(&st);
    return float32_to_int32_round_to_zero(tx79_in(fs), &st);
}
