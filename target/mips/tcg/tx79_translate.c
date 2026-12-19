/*
 * Toshiba TX79-specific instructions translation routines
 *
 *  Copyright (c) 2018 Fredrik Noring
 *  Copyright (c) 2021 Philippe Mathieu-Daudé
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "translate.h"
#include "tcg/tcg-op-gvec.h"

/* Include the auto-generated decoder.  */
#include "decode-tx79.c.inc"

/*
 *     Overview of the TX79-specific instruction set
 *     =============================================
 *
 * The R5900 and the C790 have 128-bit wide GPRs, where the upper 64 bits
 * are only used by the specific quadword (128-bit) LQ/SQ load/store
 * instructions and certain multimedia instructions (MMIs). These MMIs
 * configure the 128-bit data path as two 64-bit, four 32-bit, eight 16-bit
 * or sixteen 8-bit paths.
 *
 * Reference:
 *
 * The Toshiba TX System RISC TX79 Core Architecture manual,
 * https://wiki.qemu.org/File:C790.pdf
 */

bool decode_ext_tx79(DisasContext *ctx, uint32_t insn)
{
    if (TARGET_LONG_BITS == 64 && decode_tx79(ctx, insn)) {
        return true;
    }
    return false;
}

/*
 *     Three-Operand Multiply and Multiply-Add (4 instructions)
 *     --------------------------------------------------------
 * MADD    [rd,] rs, rt      Multiply/Add
 * MADDU   [rd,] rs, rt      Multiply/Add Unsigned
 * MULT    [rd,] rs, rt      Multiply (3-operand)
 * MULTU   [rd,] rs, rt      Multiply Unsigned (3-operand)
 */

/*
 *     Multiply Instructions for Pipeline 1 (10 instructions)
 *     ------------------------------------------------------
 * MULT1   [rd,] rs, rt      Multiply Pipeline 1
 * MULTU1  [rd,] rs, rt      Multiply Unsigned Pipeline 1
 * DIV1    rs, rt            Divide Pipeline 1
 * DIVU1   rs, rt            Divide Unsigned Pipeline 1
 * MADD1   [rd,] rs, rt      Multiply-Add Pipeline 1
 * MADDU1  [rd,] rs, rt      Multiply-Add Unsigned Pipeline 1
 * MFHI1   rd                Move From HI1 Register
 * MFLO1   rd                Move From LO1 Register
 * MTHI1   rs                Move To HI1 Register
 * MTLO1   rs                Move To LO1 Register
 */

static bool trans_MFHI1(DisasContext *ctx, arg_r *a)
{
    gen_store_gpr(cpu_HI[1], a->rd);

    return true;
}

static bool trans_MFLO1(DisasContext *ctx, arg_r *a)
{
    gen_store_gpr(cpu_LO[1], a->rd);

    return true;
}

static bool trans_MTHI1(DisasContext *ctx, arg_r *a)
{
    gen_load_gpr(cpu_HI[1], a->rs);

    return true;
}

static bool trans_MTLO1(DisasContext *ctx, arg_r *a)
{
    gen_load_gpr(cpu_LO[1], a->rs);

    return true;
}

/*
 *     Arithmetic (19 instructions)
 *     ----------------------------
 * PADDB   rd, rs, rt        Parallel Add Byte
 * PSUBB   rd, rs, rt        Parallel Subtract Byte
 * PADDH   rd, rs, rt        Parallel Add Halfword
 * PSUBH   rd, rs, rt        Parallel Subtract Halfword
 * PADDW   rd, rs, rt        Parallel Add Word
 * PSUBW   rd, rs, rt        Parallel Subtract Word
 * PADSBH  rd, rs, rt        Parallel Add/Subtract Halfword
 * PADDSB  rd, rs, rt        Parallel Add with Signed Saturation Byte
 * PSUBSB  rd, rs, rt        Parallel Subtract with Signed Saturation Byte
 * PADDSH  rd, rs, rt        Parallel Add with Signed Saturation Halfword
 * PSUBSH  rd, rs, rt        Parallel Subtract with Signed Saturation Halfword
 * PADDSW  rd, rs, rt        Parallel Add with Signed Saturation Word
 * PSUBSW  rd, rs, rt        Parallel Subtract with Signed Saturation Word
 * PADDUB  rd, rs, rt        Parallel Add with Unsigned saturation Byte
 * PSUBUB  rd, rs, rt        Parallel Subtract with Unsigned saturation Byte
 * PADDUH  rd, rs, rt        Parallel Add with Unsigned saturation Halfword
 * PSUBUH  rd, rs, rt        Parallel Subtract with Unsigned saturation Halfword
 * PADDUW  rd, rs, rt        Parallel Add with Unsigned saturation Word
 * PSUBUW  rd, rs, rt        Parallel Subtract with Unsigned saturation Word
 */

static bool trans_parallel_arith(DisasContext *ctx, arg_r *a,
                                 void (*gen_logic_i64)(TCGv_i64, TCGv_i64, TCGv_i64))
{
    TCGv_i64 ax, bx;

    if (a->rd == 0) {
        /* nop */
        return true;
    }

    ax = tcg_temp_new_i64();
    bx = tcg_temp_new_i64();

    /* Lower half */
    gen_load_gpr(ax, a->rs);
    gen_load_gpr(bx, a->rt);
    gen_logic_i64(cpu_gpr[a->rd], ax, bx);

    /* Upper half */
    gen_load_gpr_hi(ax, a->rs);
    gen_load_gpr_hi(bx, a->rt);
    gen_logic_i64(cpu_gpr_hi[a->rd], ax, bx);
    return true;
}

/* Parallel Subtract Byte */
static bool trans_PSUBB(DisasContext *ctx, arg_r *a)
{
    return trans_parallel_arith(ctx, a, tcg_gen_vec_sub8_i64);
}

/* Parallel Subtract Halfword */
static bool trans_PSUBH(DisasContext *ctx, arg_r *a)
{
    return trans_parallel_arith(ctx, a, tcg_gen_vec_sub16_i64);
}

/* Parallel Subtract Word */
static bool trans_PSUBW(DisasContext *ctx, arg_r *a)
{
    return trans_parallel_arith(ctx, a, tcg_gen_vec_sub32_i64);
}

/* Parallel Add Byte */
static bool trans_PADDB(DisasContext *ctx, arg_r *a)
{
    return trans_parallel_arith(ctx, a, tcg_gen_vec_add8_i64);
}

/* Parallel Add Halfword */
static bool trans_PADDH(DisasContext *ctx, arg_r *a)
{
    return trans_parallel_arith(ctx, a, tcg_gen_vec_add16_i64);
}

/* Parallel Add Word */
static bool trans_PADDW(DisasContext *ctx, arg_r *a)
{
    return trans_parallel_arith(ctx, a, tcg_gen_vec_add32_i64);
}

/*
 * The other MMIs work on the 128-bit GPRs, HI and LO in env through
 * helpers, given the register numbers.
 */
typedef void gen_mmi_fn(TCGv_env, TCGv_i32, TCGv_i32, TCGv_i32);

static bool gen_mmi(DisasContext *ctx, arg_r *a, gen_mmi_fn *fn)
{
    fn(tcg_env, tcg_constant_i32(a->rd), tcg_constant_i32(a->rs),
       tcg_constant_i32(a->rt));
    return true;
}

TRANS(PADSBH, gen_mmi, gen_helper_mmi_padsbh)
TRANS(PADDSB, gen_mmi, gen_helper_mmi_paddsb)
TRANS(PSUBSB, gen_mmi, gen_helper_mmi_psubsb)
TRANS(PADDSH, gen_mmi, gen_helper_mmi_paddsh)
TRANS(PSUBSH, gen_mmi, gen_helper_mmi_psubsh)
TRANS(PADDSW, gen_mmi, gen_helper_mmi_paddsw)
TRANS(PSUBSW, gen_mmi, gen_helper_mmi_psubsw)
TRANS(PADDUB, gen_mmi, gen_helper_mmi_paddub)
TRANS(PSUBUB, gen_mmi, gen_helper_mmi_psubub)
TRANS(PADDUH, gen_mmi, gen_helper_mmi_padduh)
TRANS(PSUBUH, gen_mmi, gen_helper_mmi_psubuh)
TRANS(PSUBUW, gen_mmi, gen_helper_mmi_psubuw)

static void gen_paddusw_i64(TCGv_i64 d, TCGv_i64 a, TCGv_i64 b)
{
    TCGv_i64 max = tcg_constant_i64(UINT32_MAX);
    TCGv_i64 lo = tcg_temp_new_i64();
    TCGv_i64 hi = tcg_temp_new_i64();
    TCGv_i64 t = tcg_temp_new_i64();

    tcg_gen_ext32u_i64(lo, a);
    tcg_gen_ext32u_i64(t, b);
    tcg_gen_add_i64(lo, lo, t);
    tcg_gen_umin_i64(lo, lo, max);
    tcg_gen_shri_i64(hi, a, 32);
    tcg_gen_shri_i64(t, b, 32);
    tcg_gen_add_i64(hi, hi, t);
    tcg_gen_umin_i64(hi, hi, max);
    tcg_gen_deposit_i64(d, lo, hi, 32, 32);
}

/* Parallel Add with Unsigned saturation Word */
static bool trans_PADDUW(DisasContext *ctx, arg_r *a)
{
    return trans_parallel_arith(ctx, a, gen_paddusw_i64);
}

/*
 *     Min/Max (4 instructions)
 *     ------------------------
 * PMAXH   rd, rs, rt        Parallel Maximum Halfword
 * PMINH   rd, rs, rt        Parallel Minimum Halfword
 * PMAXW   rd, rs, rt        Parallel Maximum Word
 * PMINW   rd, rs, rt        Parallel Minimum Word
 */

TRANS(PMAXH, gen_mmi, gen_helper_mmi_pmaxh)
TRANS(PMINH, gen_mmi, gen_helper_mmi_pminh)
TRANS(PMAXW, gen_mmi, gen_helper_mmi_pmaxw)
TRANS(PMINW, gen_mmi, gen_helper_mmi_pminw)

/*
 *     Absolute (2 instructions)
 *     -------------------------
 * PABSH   rd, rt            Parallel Absolute Halfword
 * PABSW   rd, rt            Parallel Absolute Word
 */

TRANS(PABSH, gen_mmi, gen_helper_mmi_pabsh)
TRANS(PABSW, gen_mmi, gen_helper_mmi_pabsw)

/*
 *     Logical (4 instructions)
 *     ------------------------
 * PAND    rd, rs, rt        Parallel AND
 * POR     rd, rs, rt        Parallel OR
 * PXOR    rd, rs, rt        Parallel XOR
 * PNOR    rd, rs, rt        Parallel NOR
 */

/* Parallel And */
static bool trans_PAND(DisasContext *ctx, arg_r *a)
{
    return trans_parallel_arith(ctx, a, tcg_gen_and_i64);
}

/* Parallel Or */
static bool trans_POR(DisasContext *ctx, arg_r *a)
{
    return trans_parallel_arith(ctx, a, tcg_gen_or_i64);
}

/* Parallel Exclusive Or */
static bool trans_PXOR(DisasContext *ctx, arg_r *a)
{
    return trans_parallel_arith(ctx, a, tcg_gen_xor_i64);
}

/* Parallel Not Or */
static bool trans_PNOR(DisasContext *ctx, arg_r *a)
{
    return trans_parallel_arith(ctx, a, tcg_gen_nor_i64);
}

/*
 *     Shift (9 instructions)
 *     ----------------------
 * PSLLH   rd, rt, sa        Parallel Shift Left Logical Halfword
 * PSRLH   rd, rt, sa        Parallel Shift Right Logical Halfword
 * PSRAH   rd, rt, sa        Parallel Shift Right Arithmetic Halfword
 * PSLLW   rd, rt, sa        Parallel Shift Left Logical Word
 * PSRLW   rd, rt, sa        Parallel Shift Right Logical Word
 * PSRAW   rd, rt, sa        Parallel Shift Right Arithmetic Word
 * PSLLVW  rd, rt, rs        Parallel Shift Left Logical Variable Word
 * PSRLVW  rd, rt, rs        Parallel Shift Right Logical Variable Word
 * PSRAVW  rd, rt, rs        Parallel Shift Right Arithmetic Variable Word
 */

/* op: -1 shifts left, 0 right logical, 1 right arithmetic */
static bool trans_parallel_shift(DisasContext *ctx, arg_r *a, unsigned wlen,
                                 int op)
{
    int sh = wlen == 16 ? a->sa & 0xf : a->sa;
    TCGv_i64 t0, t1, t2;

    if (a->rd == 0) {
        /* nop */
        return true;
    }

    t0 = tcg_temp_new_i64();
    t1 = tcg_temp_new_i64();
    t2 = tcg_temp_new_i64();

    for (int half = 0; half < 2; half++) {
        if (half) {
            gen_load_gpr_hi(t0, a->rt);
        } else {
            gen_load_gpr(t0, a->rt);
        }
        tcg_gen_movi_i64(t1, 0);
        for (int i = 0; i < 64 / wlen; i++) {
            if (op > 0) {
                tcg_gen_sextract_i64(t2, t0, wlen * i, wlen);
                tcg_gen_sari_i64(t2, t2, sh);
            } else if (op == 0) {
                tcg_gen_extract_i64(t2, t0, wlen * i, wlen);
                tcg_gen_shri_i64(t2, t2, sh);
            } else {
                tcg_gen_extract_i64(t2, t0, wlen * i, wlen);
                tcg_gen_shli_i64(t2, t2, sh);
            }
            tcg_gen_deposit_i64(t1, t1, t2, wlen * i, wlen);
        }
        tcg_gen_mov_i64(half ? cpu_gpr_hi[a->rd] : cpu_gpr[a->rd], t1);
    }
    return true;
}

TRANS(PSLLH, trans_parallel_shift, 16, -1)
TRANS(PSRLH, trans_parallel_shift, 16, 0)
TRANS(PSRAH, trans_parallel_shift, 16, 1)
TRANS(PSLLW, trans_parallel_shift, 32, -1)
TRANS(PSRLW, trans_parallel_shift, 32, 0)
TRANS(PSRAW, trans_parallel_shift, 32, 1)
TRANS(PSLLVW, gen_mmi, gen_helper_mmi_psllvw)
TRANS(PSRLVW, gen_mmi, gen_helper_mmi_psrlvw)
TRANS(PSRAVW, gen_mmi, gen_helper_mmi_psravw)

/*
 *     Compare (6 instructions)
 *     ------------------------
 * PCGTB   rd, rs, rt        Parallel Compare for Greater Than Byte
 * PCEQB   rd, rs, rt        Parallel Compare for Equal Byte
 * PCGTH   rd, rs, rt        Parallel Compare for Greater Than Halfword
 * PCEQH   rd, rs, rt        Parallel Compare for Equal Halfword
 * PCGTW   rd, rs, rt        Parallel Compare for Greater Than Word
 * PCEQW   rd, rs, rt        Parallel Compare for Equal Word
 */

static bool trans_parallel_compare(DisasContext *ctx, arg_r *a,
                                   TCGCond cond, unsigned wlen)
{
    TCGv_i64 c0, c1, ax, bx, t0, t1, t2;

    if (a->rd == 0) {
        /* nop */
        return true;
    }

    c0 = tcg_constant_i64(0);
    c1 = tcg_constant_i64(0xffffffff);
    ax = tcg_temp_new_i64();
    bx = tcg_temp_new_i64();
    t0 = tcg_temp_new_i64();
    t1 = tcg_temp_new_i64();
    t2 = tcg_temp_new_i64();

    /* Lower half */
    gen_load_gpr(ax, a->rs);
    gen_load_gpr(bx, a->rt);
    for (int i = 0; i < (64 / wlen); i++) {
        tcg_gen_sextract_i64(t0, ax, wlen * i, wlen);
        tcg_gen_sextract_i64(t1, bx, wlen * i, wlen);
        tcg_gen_movcond_i64(cond, t2, t1, t0, c1, c0);
        tcg_gen_deposit_i64(cpu_gpr[a->rd], cpu_gpr[a->rd], t2, wlen * i, wlen);
    }
    /* Upper half */
    gen_load_gpr_hi(ax, a->rs);
    gen_load_gpr_hi(bx, a->rt);
    for (int i = 0; i < (64 / wlen); i++) {
        tcg_gen_sextract_i64(t0, ax, wlen * i, wlen);
        tcg_gen_sextract_i64(t1, bx, wlen * i, wlen);
        tcg_gen_movcond_i64(cond, t2, t1, t0, c1, c0);
        tcg_gen_deposit_i64(cpu_gpr_hi[a->rd], cpu_gpr_hi[a->rd], t2, wlen * i, wlen);
    }
    return true;
}

/* Parallel Compare for Greater Than Byte */
static bool trans_PCGTB(DisasContext *ctx, arg_r *a)
{
    return trans_parallel_compare(ctx, a, TCG_COND_LT, 8);
}

/* Parallel Compare for Equal Byte */
static bool trans_PCEQB(DisasContext *ctx, arg_r *a)
{
    return trans_parallel_compare(ctx, a, TCG_COND_EQ, 8);
}

/* Parallel Compare for Greater Than Halfword */
static bool trans_PCGTH(DisasContext *ctx, arg_r *a)
{
    return trans_parallel_compare(ctx, a, TCG_COND_LT, 16);
}

/* Parallel Compare for Equal Halfword */
static bool trans_PCEQH(DisasContext *ctx, arg_r *a)
{
    return trans_parallel_compare(ctx, a, TCG_COND_EQ, 16);
}

/* Parallel Compare for Greater Than Word */
static bool trans_PCGTW(DisasContext *ctx, arg_r *a)
{
    return trans_parallel_compare(ctx, a, TCG_COND_LT, 32);
}

/* Parallel Compare for Equal Word */
static bool trans_PCEQW(DisasContext *ctx, arg_r *a)
{
    return trans_parallel_compare(ctx, a, TCG_COND_EQ, 32);
}

/*
 *     LZC (1 instruction)
 *     -------------------
 * PLZCW   rd, rs            Parallel Leading Zero or One Count Word
 */

/* Each word of rd[63:0] is the count of leading sign bits of rs, minus one. */
static bool trans_PLZCW(DisasContext *ctx, arg_r *a)
{
    TCGv_i64 t0;
    TCGv_i32 lo, hi;

    if (a->rd == 0) {
        /* nop */
        return true;
    }

    t0 = tcg_temp_new_i64();
    lo = tcg_temp_new_i32();
    hi = tcg_temp_new_i32();

    gen_load_gpr(t0, a->rs);
    tcg_gen_extr_i64_i32(lo, hi, t0);
    tcg_gen_clrsb_i32(lo, lo);
    tcg_gen_clrsb_i32(hi, hi);
    tcg_gen_concat_i32_i64(cpu_gpr[a->rd], lo, hi);
    return true;
}

/*
 *     Quadword Load and Store (2 instructions)
 *     ----------------------------------------
 * LQ      rt, offset(base)  Load Quadword
 * SQ      rt, offset(base)  Store Quadword
 */

static bool trans_LQ(DisasContext *ctx, arg_i *a)
{
    TCGv_i64 t0;
    TCGv_i64 addr;

    if (a->rt == 0) {
        /* nop */
        return true;
    }

    t0 = tcg_temp_new_i64();
    addr = tcg_temp_new_i64();

    gen_base_offset_addr(ctx, addr, a->base, a->offset);
    /*
     * Clear least-significant four bits of the effective
     * address, effectively creating an aligned address.
     */
    tcg_gen_andi_i64(addr, addr, ~0xf);

    /* Lower half */
    tcg_gen_qemu_ld_i64(t0, addr, ctx->mem_idx, mo_endian(ctx) | MO_UQ);
    gen_store_gpr(t0, a->rt);

    /* Upper half */
    tcg_gen_addi_i64(addr, addr, 8);
    tcg_gen_qemu_ld_i64(t0, addr, ctx->mem_idx, mo_endian(ctx) | MO_UQ);
    gen_store_gpr_hi(t0, a->rt);
    return true;
}

static bool trans_SQ(DisasContext *ctx, arg_i *a)
{
    TCGv_i64 t0 = tcg_temp_new_i64();
    TCGv_i64 addr = tcg_temp_new_i64();

    gen_base_offset_addr(ctx, addr, a->base, a->offset);
    /*
     * Clear least-significant four bits of the effective
     * address, effectively creating an aligned address.
     */
    tcg_gen_andi_i64(addr, addr, ~0xf);

    /* Lower half */
    gen_load_gpr(t0, a->rt);
    tcg_gen_qemu_st_i64(t0, addr, ctx->mem_idx, mo_endian(ctx) | MO_UQ);

    /* Upper half */
    tcg_gen_addi_i64(addr, addr, 8);
    gen_load_gpr_hi(t0, a->rt);
    tcg_gen_qemu_st_i64(t0, addr, ctx->mem_idx, mo_endian(ctx) | MO_UQ);
    return true;
}

/*
 *     Multiply and Divide (19 instructions)
 *     -------------------------------------
 * PMULTW  rd, rs, rt        Parallel Multiply Word
 * PMULTUW rd, rs, rt        Parallel Multiply Unsigned Word
 * PDIVW   rs, rt            Parallel Divide Word
 * PDIVUW  rs, rt            Parallel Divide Unsigned Word
 * PMADDW  rd, rs, rt        Parallel Multiply-Add Word
 * PMADDUW rd, rs, rt        Parallel Multiply-Add Unsigned Word
 * PMSUBW  rd, rs, rt        Parallel Multiply-Subtract Word
 * PMULTH  rd, rs, rt        Parallel Multiply Halfword
 * PMADDH  rd, rs, rt        Parallel Multiply-Add Halfword
 * PMSUBH  rd, rs, rt        Parallel Multiply-Subtract Halfword
 * PHMADH  rd, rs, rt        Parallel Horizontal Multiply-Add Halfword
 * PHMSBH  rd, rs, rt        Parallel Horizontal Multiply-Subtract Halfword
 * PDIVBW  rs, rt            Parallel Divide Broadcast Word
 * PMFHI   rd                Parallel Move From HI Register
 * PMFLO   rd                Parallel Move From LO Register
 * PMTHI   rs                Parallel Move To HI Register
 * PMTLO   rs                Parallel Move To LO Register
 * PMFHL   rd                Parallel Move From HI/LO Register
 * PMTHL   rs                Parallel Move To HI/LO Register
 */

/* HI1:HI0 and LO1:LO0 are the upper and lower halves of 128-bit HI/LO. */
static bool trans_PMFHI(DisasContext *ctx, arg_r *a)
{
    if (a->rd != 0) {
        tcg_gen_mov_i64(cpu_gpr[a->rd], cpu_HI[0]);
        tcg_gen_mov_i64(cpu_gpr_hi[a->rd], cpu_HI[1]);
    }
    return true;
}

static bool trans_PMFLO(DisasContext *ctx, arg_r *a)
{
    if (a->rd != 0) {
        tcg_gen_mov_i64(cpu_gpr[a->rd], cpu_LO[0]);
        tcg_gen_mov_i64(cpu_gpr_hi[a->rd], cpu_LO[1]);
    }
    return true;
}

static bool trans_PMTHI(DisasContext *ctx, arg_r *a)
{
    gen_load_gpr(cpu_HI[0], a->rs);
    gen_load_gpr_hi(cpu_HI[1], a->rs);
    return true;
}

static bool trans_PMTLO(DisasContext *ctx, arg_r *a)
{
    gen_load_gpr(cpu_LO[0], a->rs);
    gen_load_gpr_hi(cpu_LO[1], a->rs);
    return true;
}

TRANS(PMULTW, gen_mmi, gen_helper_mmi_pmultw)
TRANS(PMULTUW, gen_mmi, gen_helper_mmi_pmultuw)
TRANS(PDIVW, gen_mmi, gen_helper_mmi_pdivw)
TRANS(PDIVUW, gen_mmi, gen_helper_mmi_pdivuw)
TRANS(PMADDW, gen_mmi, gen_helper_mmi_pmaddw)
TRANS(PMADDUW, gen_mmi, gen_helper_mmi_pmadduw)
TRANS(PMSUBW, gen_mmi, gen_helper_mmi_pmsubw)
TRANS(PMULTH, gen_mmi, gen_helper_mmi_pmulth)
TRANS(PMADDH, gen_mmi, gen_helper_mmi_pmaddh)
TRANS(PMSUBH, gen_mmi, gen_helper_mmi_pmsubh)
TRANS(PHMADH, gen_mmi, gen_helper_mmi_phmadh)
TRANS(PHMSBH, gen_mmi, gen_helper_mmi_phmsbh)
TRANS(PDIVBW, gen_mmi, gen_helper_mmi_pdivbw)

/* Formats 5 to 31 are reserved. */
static bool trans_PMFHL(DisasContext *ctx, arg_r *a)
{
    if (a->sa > 4) {
        return false;
    }
    gen_helper_mmi_pmfhl(tcg_env, tcg_constant_i32(a->rd),
                         tcg_constant_i32(a->sa));
    return true;
}

/* Only the LW format moves anything, as PCSX2 models it. */
static bool trans_PMTHL(DisasContext *ctx, arg_r *a)
{
    if (a->sa == 0) {
        gen_helper_mmi_pmthl(tcg_env, tcg_constant_i32(a->rs));
    }
    return true;
}

/*
 *     Pack/Extend (11 instructions)
 *     -----------------------------
 * PPAC5   rd, rt            Parallel Pack to 5 bits
 * PPACB   rd, rs, rt        Parallel Pack to Byte
 * PPACH   rd, rs, rt        Parallel Pack to Halfword
 * PPACW   rd, rs, rt        Parallel Pack to Word
 * PEXT5   rd, rt            Parallel Extend Upper from 5 bits
 * PEXTUB  rd, rs, rt        Parallel Extend Upper from Byte
 * PEXTLB  rd, rs, rt        Parallel Extend Lower from Byte
 * PEXTUH  rd, rs, rt        Parallel Extend Upper from Halfword
 * PEXTLH  rd, rs, rt        Parallel Extend Lower from Halfword
 * PEXTUW  rd, rs, rt        Parallel Extend Upper from Word
 * PEXTLW  rd, rs, rt        Parallel Extend Lower from Word
 */

/* Parallel Pack to Word */
static bool trans_PPACW(DisasContext *ctx, arg_r *a)
{
    TCGv_i64 a0, b0, t0;

    if (a->rd == 0) {
        /* nop */
        return true;
    }

    a0 = tcg_temp_new_i64();
    b0 = tcg_temp_new_i64();
    t0 = tcg_temp_new_i64();

    gen_load_gpr(a0, a->rs);
    gen_load_gpr(b0, a->rt);

    gen_load_gpr_hi(t0, a->rt); /* b1 */
    tcg_gen_deposit_i64(cpu_gpr[a->rd], b0, t0, 32, 32);

    gen_load_gpr_hi(t0, a->rs); /* a1 */
    tcg_gen_deposit_i64(cpu_gpr_hi[a->rd], a0, t0, 32, 32);
    return true;
}

static void gen_pextw(TCGv_i64 dl, TCGv_i64 dh, TCGv_i64 a, TCGv_i64 b)
{
    tcg_gen_deposit_i64(dl, b, a, 32, 32);
    tcg_gen_shri_i64(b, b, 32);
    tcg_gen_deposit_i64(dh, a, b, 0, 32);
}

static bool trans_PEXTLx(DisasContext *ctx, arg_r *a, unsigned wlen)
{
    TCGv_i64 ax, bx;

    if (a->rd == 0) {
        /* nop */
        return true;
    }

    ax = tcg_temp_new_i64();
    bx = tcg_temp_new_i64();

    gen_load_gpr(ax, a->rs);
    gen_load_gpr(bx, a->rt);

    /* Lower half */
    for (int i = 0; i < 64 / (2 * wlen); i++) {
        tcg_gen_deposit_i64(cpu_gpr[a->rd],
                            cpu_gpr[a->rd], bx, 2 * wlen * i, wlen);
        tcg_gen_deposit_i64(cpu_gpr[a->rd],
                            cpu_gpr[a->rd], ax, 2 * wlen * i + wlen, wlen);
        tcg_gen_shri_i64(bx, bx, wlen);
        tcg_gen_shri_i64(ax, ax, wlen);
    }
    /* Upper half */
    for (int i = 0; i < 64 / (2 * wlen); i++) {
        tcg_gen_deposit_i64(cpu_gpr_hi[a->rd],
                            cpu_gpr_hi[a->rd], bx, 2 * wlen * i, wlen);
        tcg_gen_deposit_i64(cpu_gpr_hi[a->rd],
                            cpu_gpr_hi[a->rd], ax, 2 * wlen * i + wlen, wlen);
        tcg_gen_shri_i64(bx, bx, wlen);
        tcg_gen_shri_i64(ax, ax, wlen);
    }
    return true;
}

/* Parallel Extend Lower from Byte */
static bool trans_PEXTLB(DisasContext *ctx, arg_r *a)
{
    return trans_PEXTLx(ctx, a, 8);
}

/* Parallel Extend Lower from Halfword */
static bool trans_PEXTLH(DisasContext *ctx, arg_r *a)
{
    return trans_PEXTLx(ctx, a, 16);
}

/* Parallel Extend Lower from Word */
static bool trans_PEXTLW(DisasContext *ctx, arg_r *a)
{
    TCGv_i64 ax, bx;

    if (a->rd == 0) {
        /* nop */
        return true;
    }

    ax = tcg_temp_new_i64();
    bx = tcg_temp_new_i64();

    gen_load_gpr(ax, a->rs);
    gen_load_gpr(bx, a->rt);
    gen_pextw(cpu_gpr[a->rd], cpu_gpr_hi[a->rd], ax, bx);
    return true;
}

/* Parallel Extend Upper from Word */
static bool trans_PEXTUW(DisasContext *ctx, arg_r *a)
{
    TCGv_i64 ax, bx;

    if (a->rd == 0) {
        /* nop */
        return true;
    }

    ax = tcg_temp_new_i64();
    bx = tcg_temp_new_i64();

    gen_load_gpr_hi(ax, a->rs);
    gen_load_gpr_hi(bx, a->rt);
    gen_pextw(cpu_gpr[a->rd], cpu_gpr_hi[a->rd], ax, bx);
    return true;
}

TRANS(PPAC5, gen_mmi, gen_helper_mmi_ppac5)
TRANS(PPACB, gen_mmi, gen_helper_mmi_ppacb)
TRANS(PPACH, gen_mmi, gen_helper_mmi_ppach)
TRANS(PEXT5, gen_mmi, gen_helper_mmi_pext5)
TRANS(PEXTUB, gen_mmi, gen_helper_mmi_pextub)
TRANS(PEXTUH, gen_mmi, gen_helper_mmi_pextuh)

/*
 *     Others (16 instructions)
 *     ------------------------
 * PCPYH   rd, rt            Parallel Copy Halfword
 * PCPYLD  rd, rs, rt        Parallel Copy Lower Doubleword
 * PCPYUD  rd, rs, rt        Parallel Copy Upper Doubleword
 * PREVH   rd, rt            Parallel Reverse Halfword
 * PINTH   rd, rs, rt        Parallel Interleave Halfword
 * PINTEH  rd, rs, rt        Parallel Interleave Even Halfword
 * PEXEH   rd, rt            Parallel Exchange Even Halfword
 * PEXCH   rd, rt            Parallel Exchange Center Halfword
 * PEXEW   rd, rt            Parallel Exchange Even Word
 * PEXCW   rd, rt            Parallel Exchange Center Word
 * QFSRV   rd, rs, rt        Quadword Funnel Shift Right Variable
 * MFSA    rd                Move from Shift Amount Register
 * MTSA    rs                Move to Shift Amount Register
 * MTSAB   rs, immediate     Move Byte Count to Shift Amount Register
 * MTSAH   rs, immediate     Move Halfword Count to Shift Amount Register
 * PROT3W  rd, rt            Parallel Rotate 3 Words
 */

/* Parallel Copy Halfword */
static bool trans_PCPYH(DisasContext *s, arg_r *a)
{
    if (a->rd == 0) {
        /* nop */
        return true;
    }

    if (a->rt == 0) {
        tcg_gen_movi_i64(cpu_gpr[a->rd], 0);
        tcg_gen_movi_i64(cpu_gpr_hi[a->rd], 0);
        return true;
    }

    tcg_gen_deposit_i64(cpu_gpr[a->rd], cpu_gpr[a->rt], cpu_gpr[a->rt], 16, 16);
    tcg_gen_deposit_i64(cpu_gpr[a->rd], cpu_gpr[a->rd], cpu_gpr[a->rd], 32, 32);
    tcg_gen_deposit_i64(cpu_gpr_hi[a->rd], cpu_gpr_hi[a->rt], cpu_gpr_hi[a->rt], 16, 16);
    tcg_gen_deposit_i64(cpu_gpr_hi[a->rd], cpu_gpr_hi[a->rd], cpu_gpr_hi[a->rd], 32, 32);

    return true;
}

/* Parallel Copy Lower Doubleword */
static bool trans_PCPYLD(DisasContext *s, arg_r *a)
{
    if (a->rd == 0) {
        /* nop */
        return true;
    }

    if (a->rs == 0) {
        tcg_gen_movi_i64(cpu_gpr_hi[a->rd], 0);
    } else {
        tcg_gen_mov_i64(cpu_gpr_hi[a->rd], cpu_gpr[a->rs]);
    }

    if (a->rt == 0) {
        tcg_gen_movi_i64(cpu_gpr[a->rd], 0);
    } else if (a->rd != a->rt) {
        tcg_gen_mov_i64(cpu_gpr[a->rd], cpu_gpr[a->rt]);
    }

    return true;
}

/* Parallel Copy Upper Doubleword */
static bool trans_PCPYUD(DisasContext *s, arg_r *a)
{
    if (a->rd == 0) {
        /* nop */
        return true;
    }

    gen_load_gpr_hi(cpu_gpr[a->rd], a->rs);

    if (a->rt == 0) {
        tcg_gen_movi_i64(cpu_gpr_hi[a->rd], 0);
    } else if (a->rd != a->rt) {
        tcg_gen_mov_i64(cpu_gpr_hi[a->rd], cpu_gpr_hi[a->rt]);
    }

    return true;
}

/* Parallel Rotate 3 Words Left */
static bool trans_PROT3W(DisasContext *ctx, arg_r *a)
{
    TCGv_i64 ax;

    if (a->rd == 0) {
        /* nop */
        return true;
    }
    if (a->rt == 0) {
        tcg_gen_movi_i64(cpu_gpr[a->rd], 0);
        tcg_gen_movi_i64(cpu_gpr_hi[a->rd], 0);
        return true;
    }

    ax = tcg_temp_new_i64();

    tcg_gen_mov_i64(ax, cpu_gpr_hi[a->rt]);
    tcg_gen_deposit_i64(cpu_gpr_hi[a->rd], ax, cpu_gpr[a->rt], 0, 32);

    tcg_gen_deposit_i64(cpu_gpr[a->rd], cpu_gpr[a->rt], ax, 0, 32);
    tcg_gen_rotri_i64(cpu_gpr[a->rd], cpu_gpr[a->rd], 32);
    return true;
}

TRANS(PREVH, gen_mmi, gen_helper_mmi_prevh)
TRANS(PINTH, gen_mmi, gen_helper_mmi_pinth)
TRANS(PINTEH, gen_mmi, gen_helper_mmi_pinteh)
TRANS(PEXEH, gen_mmi, gen_helper_mmi_pexeh)
TRANS(PEXCH, gen_mmi, gen_helper_mmi_pexch)
TRANS(PEXEW, gen_mmi, gen_helper_mmi_pexew)
TRANS(PEXCW, gen_mmi, gen_helper_mmi_pexcw)
TRANS(QFSRV, gen_mmi, gen_helper_mmi_qfsrv)

/*
 * The SA register holds a byte count, 0 to 15, as PCSX2 models it. MTSAB
 * and MTSAH compute a byte and a halfword count, QFSRV uses it in bits.
 */
static void gen_store_sa(TCGv_i64 t)
{
    tcg_gen_andi_i64(t, t, 0xf);
    tcg_gen_st_i64(t, tcg_env, offsetof(CPUMIPSState, active_tc.sa));
}

static bool trans_MFSA(DisasContext *ctx, arg_r *a)
{
    if (a->rd != 0) {
        tcg_gen_ld_i64(cpu_gpr[a->rd], tcg_env,
                       offsetof(CPUMIPSState, active_tc.sa));
    }
    return true;
}

static bool trans_MTSA(DisasContext *ctx, arg_r *a)
{
    TCGv_i64 t0 = tcg_temp_new_i64();

    gen_load_gpr(t0, a->rs);
    gen_store_sa(t0);
    return true;
}

static bool trans_MTSAB(DisasContext *ctx, arg_MTSAB *a)
{
    TCGv_i64 t0 = tcg_temp_new_i64();

    gen_load_gpr(t0, a->rs);
    tcg_gen_xori_i64(t0, t0, a->imm & 0xf);
    gen_store_sa(t0);
    return true;
}

static bool trans_MTSAH(DisasContext *ctx, arg_MTSAH *a)
{
    TCGv_i64 t0 = tcg_temp_new_i64();

    gen_load_gpr(t0, a->rs);
    tcg_gen_xori_i64(t0, t0, a->imm & 0x7);
    tcg_gen_andi_i64(t0, t0, 0x7);
    tcg_gen_shli_i64(t0, t0, 1);
    gen_store_sa(t0);
    return true;
}

/*
 *     COP2 (VU0 macro mode)
 *     ---------------------
 * QMFC2   rt, fs            Move a VU0 floating point register to a GPR
 * CFC2    rt, fs            Move a VU0 integer or control register to a GPR
 * QMTC2   rt, fs            Move a GPR to a VU0 floating point register
 * CTC2    rt, fs            Move a GPR to a VU0 integer or control register
 * BC2     offset            Unimplemented (checks CU2 first)
 * LQC2    ft, offset(base)  Load a quadword to a VU0 register
 * SQC2    ft, offset(base)  Store a quadword from a VU0 register
 *
 * The remaining COP2 instructions run VU0 upper and lower instructions.
 * The I (interlock) bit has no effect, as VU0 finishes at once.
 */

#ifndef CONFIG_USER_ONLY
static bool trans_QMFC2(DisasContext *ctx, arg_cop2 *a)
{
    TCGv_i64 lo = tcg_temp_new_i64();
    TCGv_i64 hi = tcg_temp_new_i64();

    gen_helper_r5900_vf_read(lo, tcg_env, tcg_constant_i32(a->fs));
    tcg_gen_ld_i64(hi, tcg_env, offsetof(CPUMIPSState, r5900_cop2_hi));
    gen_store_gpr(lo, a->rt);
    gen_store_gpr_hi(hi, a->rt);
    return true;
}

static bool trans_QMTC2(DisasContext *ctx, arg_cop2 *a)
{
    TCGv_i64 lo = tcg_temp_new_i64();
    TCGv_i64 hi = tcg_temp_new_i64();

    gen_load_gpr(lo, a->rt);
    gen_load_gpr_hi(hi, a->rt);
    gen_helper_r5900_vf_write(tcg_env, tcg_constant_i32(a->fs), lo, hi);
    return true;
}

static bool trans_CFC2(DisasContext *ctx, arg_cop2 *a)
{
    TCGv_i32 t32 = tcg_temp_new_i32();
    TCGv t0 = tcg_temp_new();

    gen_helper_r5900_cfc2(t32, tcg_env, tcg_constant_i32(a->fs));
    tcg_gen_ext_i32_tl(t0, t32);
    gen_store_gpr(t0, a->rt);
    return true;
}

static bool trans_CTC2(DisasContext *ctx, arg_cop2 *a)
{
    TCGv_i32 t32 = tcg_temp_new_i32();
    TCGv t0 = tcg_temp_new();

    gen_load_gpr(t0, a->rt);
    tcg_gen_trunc_tl_i32(t32, t0);
    gen_helper_r5900_ctc2(tcg_env, tcg_constant_i32(a->fs), t32);
    /* CMSAR1 may kick GS and raise an IRQ, so exit the TB outside a slot. */
    if (!(ctx->hflags & MIPS_HFLAG_BMASK)) {
        tcg_gen_movi_tl(cpu_PC, ctx->base.pc_next + 4);
        ctx->base.is_jmp = DISAS_EXIT;
    }
    return true;
}

static bool trans_BC2(DisasContext *ctx, arg_BC2 *a)
{
    /* Raise EXCP_CpU(CE=2) when Status.CU2 is clear; BC2* is unimplemented. */
    gen_helper_r5900_cop2_check(tcg_env);
    generate_exception_end(ctx, EXCP_RI);
    return true;
}

static bool trans_VMACRO(DisasContext *ctx, arg_VMACRO *a)
{
    gen_helper_r5900_cop2_macro(tcg_env, tcg_constant_i32(ctx->opcode));
    return true;
}

static bool trans_LQC2(DisasContext *ctx, arg_i *a)
{
    TCGv_i64 lo = tcg_temp_new_i64();
    TCGv_i64 hi = tcg_temp_new_i64();
    TCGv_i64 addr = tcg_temp_new_i64();

    gen_helper_r5900_cop2_check(tcg_env);
    gen_base_offset_addr(ctx, addr, a->base, a->offset);
    tcg_gen_andi_i64(addr, addr, ~0xf);
    tcg_gen_qemu_ld_i64(lo, addr, ctx->mem_idx, mo_endian(ctx) | MO_UQ);
    tcg_gen_addi_i64(addr, addr, 8);
    tcg_gen_qemu_ld_i64(hi, addr, ctx->mem_idx, mo_endian(ctx) | MO_UQ);
    gen_helper_r5900_vf_write(tcg_env, tcg_constant_i32(a->rt), lo, hi);
    return true;
}

static bool trans_SQC2(DisasContext *ctx, arg_i *a)
{
    TCGv_i64 lo = tcg_temp_new_i64();
    TCGv_i64 hi = tcg_temp_new_i64();
    TCGv_i64 addr = tcg_temp_new_i64();

    gen_helper_r5900_vf_read(lo, tcg_env, tcg_constant_i32(a->rt));
    tcg_gen_ld_i64(hi, tcg_env, offsetof(CPUMIPSState, r5900_cop2_hi));
    gen_base_offset_addr(ctx, addr, a->base, a->offset);
    tcg_gen_andi_i64(addr, addr, ~0xf);
    tcg_gen_qemu_st_i64(lo, addr, ctx->mem_idx, mo_endian(ctx) | MO_UQ);
    tcg_gen_addi_i64(addr, addr, 8);
    tcg_gen_qemu_st_i64(hi, addr, ctx->mem_idx, mo_endian(ctx) | MO_UQ);
    return true;
}

/*
 *     COP0
 *     ----
 * EI                        Enable interrupts (set Status.EIE)
 * DI                        Disable interrupts (clear Status.EIE)
 *
 * Neither PCSX2 (pcsx2/COP0.cpp) nor ps2tek checks Status.CU0 for EI/DI;
 * Status.EDI gates user-mode use inside helper_tx79_eidi().
 */

static bool trans_EI(DisasContext *ctx, arg_EI *a)
{
    gen_helper_tx79_eidi(tcg_env, tcg_constant_i32(1));
    /* Leave the TB so that a pending interrupt is taken. */
    tcg_gen_movi_tl(cpu_PC, ctx->base.pc_next + 4);
    ctx->base.is_jmp = DISAS_EXIT;
    return true;
}

static bool trans_DI(DisasContext *ctx, arg_DI *a)
{
    gen_helper_tx79_eidi(tcg_env, tcg_constant_i32(0));
    return true;
}

static bool trans_BC0(DisasContext *ctx, arg_BC0 *a)
{
    TCGv_i32 t0;

    if (ctx->hflags & MIPS_HFLAG_BMASK) {
        gen_reserved_instruction(ctx);
        return true;
    }
    if (!check_cp0_enabled(ctx)) {
        return true;
    }
    /* rt 0 to 3 are BC0F, BC0T, BC0FL and BC0TL; the rest are reserved. */
    if (a->rt > 3) {
        gen_reserved_instruction(ctx);
        return true;
    }
    t0 = tcg_temp_new_i32();
    tcg_gen_ld_i32(t0, tcg_env, offsetof(CPUMIPSState, tx79_cpcond0));
    if (!(a->rt & 1)) {
        tcg_gen_xori_i32(t0, t0, 1);
    }
    tcg_gen_extu_i32_tl(bcond, t0);
    ctx->hflags |= a->rt & 2 ? MIPS_HFLAG_BL : MIPS_HFLAG_BC;
    ctx->hflags |= MIPS_HFLAG_BDS32;
    ctx->btarget = ctx->base.pc_next + 4 + (a->offset << 2);
    return true;
}
/*
 *     COP1 (FPU)
 *     ----------
 * The FPU has single format only, rounds toward zero, and clamps
 * operands and results to normal numbers (see tx79_fpu_helper.c).
 * ADDA.S, SUBA.S, MULA.S, MADDA.S and MSUBA.S write the accumulator,
 * which MADD.S and MSUB.S read.
 */

static bool tx79_cp1_enabled(DisasContext *ctx)
{
    if (!(ctx->hflags & MIPS_HFLAG_FPU)) {
        generate_exception_err(ctx, EXCP_CpU, 1);
        return false;
    }
    return true;
}

static void gen_store_acc(TCGv_i32 t)
{
    tcg_gen_st_i32(t, tcg_env, offsetof(CPUMIPSState, active_fpu.tx79_acc));
}

static bool trans_CFC1(DisasContext *ctx, arg_cop1 *a)
{
    TCGv t0 = tcg_temp_new();

    if (!tx79_cp1_enabled(ctx)) {
        return true;
    }
    switch (a->fs) {
    case 0:
        tcg_gen_movi_tl(t0, 0x2e00);
        break;
    case 31:
        {
            TCGv_i32 t32 = tcg_temp_new_i32();

            tcg_gen_andi_i32(t32, fpu_fcr31, TX79_FCR31_MASK);
            tcg_gen_ori_i32(t32, t32, TX79_FCR31_ONES);
            tcg_gen_ext_i32_tl(t0, t32);
        }
        break;
    default:
        tcg_gen_movi_tl(t0, 0);
        break;
    }
    gen_store_gpr(t0, a->rt);
    return true;
}

static bool trans_CTC1(DisasContext *ctx, arg_cop1 *a)
{
    TCGv t0 = tcg_temp_new();

    if (!tx79_cp1_enabled(ctx)) {
        return true;
    }
    if (a->fs == 31) {
        gen_load_gpr(t0, a->rt);
        tcg_gen_trunc_tl_i32(fpu_fcr31, t0);
        tcg_gen_andi_i32(fpu_fcr31, fpu_fcr31, TX79_FCR31_MASK);
        tcg_gen_ori_i32(fpu_fcr31, fpu_fcr31, TX79_FCR31_ONES);
    }
    return true;
}

typedef void gen_fp3_fn(TCGv_i32, TCGv_env, TCGv_i32, TCGv_i32);

/* fd, or ACC for a negative fd, = fn(fs, ft) */
static bool gen_fp3(DisasContext *ctx, arg_fp *a, gen_fp3_fn *fn, int fd)
{
    TCGv_i32 fs = tcg_temp_new_i32();
    TCGv_i32 ft = tcg_temp_new_i32();

    if (!tx79_cp1_enabled(ctx)) {
        return true;
    }
    gen_load_fpr32(ctx, fs, a->fs);
    gen_load_fpr32(ctx, ft, a->ft);
    fn(fs, tcg_env, fs, ft);
    if (fd < 0) {
        gen_store_acc(fs);
    } else {
        gen_store_fpr32(ctx, fs, fd);
    }
    return true;
}

static bool trans_ADD_S(DisasContext *ctx, arg_fp *a)
{
    return gen_fp3(ctx, a, gen_helper_tx79_add_s, a->fd);
}

static bool trans_SUB_S(DisasContext *ctx, arg_fp *a)
{
    return gen_fp3(ctx, a, gen_helper_tx79_sub_s, a->fd);
}

static bool trans_MUL_S(DisasContext *ctx, arg_fp *a)
{
    return gen_fp3(ctx, a, gen_helper_tx79_mul_s, a->fd);
}

static bool trans_DIV_S(DisasContext *ctx, arg_fp *a)
{
    return gen_fp3(ctx, a, gen_helper_tx79_div_s, a->fd);
}

static bool trans_RSQRT_S(DisasContext *ctx, arg_fp *a)
{
    return gen_fp3(ctx, a, gen_helper_tx79_rsqrt_s, a->fd);
}

static bool trans_ADDA_S(DisasContext *ctx, arg_fp *a)
{
    return gen_fp3(ctx, a, gen_helper_tx79_add_s, -1);
}

static bool trans_SUBA_S(DisasContext *ctx, arg_fp *a)
{
    return gen_fp3(ctx, a, gen_helper_tx79_sub_s, -1);
}

static bool trans_MULA_S(DisasContext *ctx, arg_fp *a)
{
    return gen_fp3(ctx, a, gen_helper_tx79_mul_s, -1);
}

static bool gen_madd(DisasContext *ctx, arg_fp *a, bool sub, int fd)
{
    TCGv_i32 fs = tcg_temp_new_i32();
    TCGv_i32 ft = tcg_temp_new_i32();

    if (!tx79_cp1_enabled(ctx)) {
        return true;
    }
    gen_load_fpr32(ctx, fs, a->fs);
    gen_load_fpr32(ctx, ft, a->ft);
    gen_helper_tx79_madd_s(fs, tcg_env, fs, ft, tcg_constant_i32(sub));
    if (fd < 0) {
        gen_store_acc(fs);
    } else {
        gen_store_fpr32(ctx, fs, fd);
    }
    return true;
}

static bool trans_MADD_S(DisasContext *ctx, arg_fp *a)
{
    return gen_madd(ctx, a, false, a->fd);
}

static bool trans_MSUB_S(DisasContext *ctx, arg_fp *a)
{
    return gen_madd(ctx, a, true, a->fd);
}

static bool trans_MADDA_S(DisasContext *ctx, arg_fp *a)
{
    return gen_madd(ctx, a, false, -1);
}

static bool trans_MSUBA_S(DisasContext *ctx, arg_fp *a)
{
    return gen_madd(ctx, a, true, -1);
}

static bool trans_SQRT_S(DisasContext *ctx, arg_fp *a)
{
    TCGv_i32 t0 = tcg_temp_new_i32();

    if (!tx79_cp1_enabled(ctx)) {
        return true;
    }
    gen_load_fpr32(ctx, t0, a->ft);
    gen_helper_tx79_sqrt_s(t0, tcg_env, t0);
    gen_store_fpr32(ctx, t0, a->fd);
    return true;
}

/* ABS.S, MOV.S and NEG.S: fd = fs with the sign cleared, kept or flipped */
static bool gen_fp_sign(DisasContext *ctx, arg_fp *a, int op)
{
    TCGv_i32 t0 = tcg_temp_new_i32();

    if (!tx79_cp1_enabled(ctx)) {
        return true;
    }
    gen_load_fpr32(ctx, t0, a->fs);
    if (op < 0) {
        tcg_gen_andi_i32(t0, t0, 0x7fffffff);
    } else if (op > 0) {
        tcg_gen_xori_i32(t0, t0, 0x80000000);
    }
    if (op) {
        tcg_gen_andi_i32(fpu_fcr31, fpu_fcr31, ~TX79_FCR31_OU);
    }
    gen_store_fpr32(ctx, t0, a->fd);
    return true;
}

static bool trans_ABS_S(DisasContext *ctx, arg_fp *a)
{
    return gen_fp_sign(ctx, a, -1);
}

static bool trans_MOV_S(DisasContext *ctx, arg_fp *a)
{
    return gen_fp_sign(ctx, a, 0);
}

static bool trans_NEG_S(DisasContext *ctx, arg_fp *a)
{
    return gen_fp_sign(ctx, a, 1);
}

/*
 * MAX.S and MIN.S compare the bits as signed integers, which orders two
 * floats unless both are negative.
 */
static bool gen_fp_minmax(DisasContext *ctx, arg_fp *a, bool max)
{
    TCGv_i32 fs = tcg_temp_new_i32();
    TCGv_i32 ft = tcg_temp_new_i32();
    TCGv_i32 lo = tcg_temp_new_i32();
    TCGv_i32 hi = tcg_temp_new_i32();
    TCGv_i32 neg = tcg_temp_new_i32();

    if (!tx79_cp1_enabled(ctx)) {
        return true;
    }
    gen_load_fpr32(ctx, fs, a->fs);
    gen_load_fpr32(ctx, ft, a->ft);
    tcg_gen_smin_i32(lo, fs, ft);
    tcg_gen_smax_i32(hi, fs, ft);
    tcg_gen_and_i32(neg, fs, ft);
    tcg_gen_movcond_i32(TCG_COND_LT, fs, neg, tcg_constant_i32(0),
                        max ? lo : hi, max ? hi : lo);
    tcg_gen_andi_i32(fpu_fcr31, fpu_fcr31, ~TX79_FCR31_OU);
    gen_store_fpr32(ctx, fs, a->fd);
    return true;
}

static bool trans_MAX_S(DisasContext *ctx, arg_fp *a)
{
    return gen_fp_minmax(ctx, a, true);
}

static bool trans_MIN_S(DisasContext *ctx, arg_fp *a)
{
    return gen_fp_minmax(ctx, a, false);
}

static bool trans_C_S(DisasContext *ctx, arg_C_S *a)
{
    TCGv_i32 fs = tcg_temp_new_i32();
    TCGv_i32 ft = tcg_temp_new_i32();

    if (!tx79_cp1_enabled(ctx)) {
        return true;
    }
    gen_load_fpr32(ctx, fs, a->fs);
    gen_load_fpr32(ctx, ft, a->ft);
    gen_helper_tx79_c_s(tcg_env, fs, ft, tcg_constant_i32(a->cond));
    return true;
}

static bool gen_fp_cvt(DisasContext *ctx, arg_fp *a,
                       void (*fn)(TCGv_i32, TCGv_i32))
{
    TCGv_i32 t0 = tcg_temp_new_i32();

    if (!tx79_cp1_enabled(ctx)) {
        return true;
    }
    gen_load_fpr32(ctx, t0, a->fs);
    fn(t0, t0);
    gen_store_fpr32(ctx, t0, a->fd);
    return true;
}

static bool trans_CVT_S_W(DisasContext *ctx, arg_fp *a)
{
    return gen_fp_cvt(ctx, a, gen_helper_tx79_cvt_s_w);
}

static bool trans_CVT_W_S(DisasContext *ctx, arg_fp *a)
{
    return gen_fp_cvt(ctx, a, gen_helper_tx79_cvt_w_s);
}

/* Any other COP1 instruction is reserved. */
static bool trans_COP1(DisasContext *ctx, arg_COP1 *a)
{
    switch (a->rs) {
    case 0:     /* MFC1 */
    case 4:     /* MTC1 */
    case 8:     /* BC1 */
        return false;
    }
    if (tx79_cp1_enabled(ctx)) {
        gen_reserved_instruction(ctx);
    }
    return true;
}
#else
/*
 * User-mode emulation keeps the common IEEE 754 FPU decoder, matching
 * Linux kernel trapping/emulation on the R5900.
 */
#define GEN_FALSE_TRANS(name)                                   \
static bool trans_##name(DisasContext *ctx, arg_##name * a)     \
{                                                               \
    return false;                                               \
}

GEN_FALSE_TRANS(QMFC2)
GEN_FALSE_TRANS(QMTC2)
GEN_FALSE_TRANS(CFC2)
GEN_FALSE_TRANS(CTC2)
GEN_FALSE_TRANS(BC2)
GEN_FALSE_TRANS(VMACRO)
GEN_FALSE_TRANS(LQC2)
GEN_FALSE_TRANS(SQC2)
GEN_FALSE_TRANS(EI)
GEN_FALSE_TRANS(DI)
GEN_FALSE_TRANS(BC0)
GEN_FALSE_TRANS(C_S)
GEN_FALSE_TRANS(COP1)
GEN_FALSE_TRANS(CFC1)
GEN_FALSE_TRANS(CTC1)
GEN_FALSE_TRANS(ADD_S)
GEN_FALSE_TRANS(SUB_S)
GEN_FALSE_TRANS(MUL_S)
GEN_FALSE_TRANS(DIV_S)
GEN_FALSE_TRANS(SQRT_S)
GEN_FALSE_TRANS(ABS_S)
GEN_FALSE_TRANS(MOV_S)
GEN_FALSE_TRANS(NEG_S)
GEN_FALSE_TRANS(RSQRT_S)
GEN_FALSE_TRANS(ADDA_S)
GEN_FALSE_TRANS(SUBA_S)
GEN_FALSE_TRANS(MULA_S)
GEN_FALSE_TRANS(MADD_S)
GEN_FALSE_TRANS(MSUB_S)
GEN_FALSE_TRANS(MADDA_S)
GEN_FALSE_TRANS(MSUBA_S)
GEN_FALSE_TRANS(CVT_W_S)
GEN_FALSE_TRANS(MAX_S)
GEN_FALSE_TRANS(MIN_S)
GEN_FALSE_TRANS(CVT_S_W)
#endif
