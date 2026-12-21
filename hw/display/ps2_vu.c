/*
 * Sony PlayStation 2 vector unit core
 *
 * Copyright (c) 2026 Process Mission
 * Copyright (c) 2026 Mig Yang <temashking@foxmail.com>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "qemu/bitops.h"
#include "qemu/host-utils.h"
#include "qemu/log.h"
#include "hw/display/ps2_vu.h"
#include <math.h>

/* Stop a program that does not end. */
#define VU_MAX_STEPS            (16 * 1024 * 1024)

/* Upper instruction bits. */
#define VU_UPPER_I              (1u << 31)
#define VU_UPPER_E              (1u << 30)

/* MAC flags: Z, S, U and O, with x in the highest bit of each nibble. */
#define VU_MAC_Z(f)             (1u << (3 - (f)))
#define VU_MAC_S(f)             (1u << (7 - (f)))
#define VU_MAC_U(f)             (1u << (11 - (f)))
#define VU_MAC_O(f)             (1u << (15 - (f)))
#define VU_STATUS_Z             (1u << 0)
#define VU_STATUS_S             (1u << 1)
#define VU_STATUS_U             (1u << 2)
#define VU_STATUS_O             (1u << 3)
#define VU_STATUS_I             (1u << 4)
#define VU_STATUS_D             (1u << 5)
#define VU_STATUS_STICKY_SHIFT  6

/* FDIV latencies, in instruction pairs. */
#define VU_DIV_LATENCY          7
#define VU_RSQRT_LATENCY        13
#define VU_EFU_LATENCY          12

/* VU0 data addresses with this bit hold the VU1 registers. */
#define VU0_VU1_REGS            0x400

/* The STATUS flags that follow each instruction, below the sticky ones. */
#define VU_STATUS_FLAGS         0x3f

/* The arithmetic of upper instructions. */
enum {
    VU_ADD,
    VU_SUB,
    VU_MADD,
    VU_MSUB,
    VU_MUL,
    VU_MAX,
    VU_MINI,
};

/* The result of an upper instruction, committed after the lower one. */
typedef struct VUResult {
    uint32_t v[4];
    uint32_t dest;
    /* A VF register, or -1 for ACC, or -2 for nothing. */
    int reg;
    bool flags;
    uint32_t u_mask;
    uint32_t o_mask;
    bool clip;
    uint32_t clip_flag;
} VUResult;

#define VU_RESULT_ACC           (-1)
#define VU_RESULT_NONE          (-2)

/* VU floats have no infinities, NaNs or denormals. */
static float vu_f(uint32_t v)
{
    uint32_t exp = extract32(v, 23, 8);
    float f;

    if (exp == 0) {
        v &= 0x80000000;
    } else if (exp == 0xff) {
        v = (v & 0x80000000) | 0x7f7fffff;
    }
    memcpy(&f, &v, sizeof(f));
    return f;
}

static uint32_t vu_u_flags(float f, bool *underflow, bool *overflow)
{
    uint32_t v;
    uint32_t exp;

    memcpy(&v, &f, sizeof(v));
    exp = extract32(v, 23, 8);
    if (exp == 0) {
        if (underflow && (v & 0x7fffff)) {
            *underflow = true;
        }
        v &= 0x80000000;
    } else if (exp == 0xff) {
        if (overflow) {
            *overflow = true;
        }
        v = (v & 0x80000000) | 0x7f7fffff;
    }
    return v;
}

static uint32_t vu_u(float f)
{
    return vu_u_flags(f, NULL, NULL);
}

static void vu_set_vi(PS2VU *vu, unsigned int reg, uint32_t v)
{
    if (reg) {
        vu->vi[reg] = v;
    }
}

static void vu_set_vf(PS2VU *vu, unsigned int reg, unsigned int dest,
                      const uint32_t *v)
{
    if (!reg) {
        return;
    }
    for (int f = 0; f < 4; f++) {
        if (dest & (8 >> f)) {
            vu->vf[reg][f] = v[f];
        }
    }
}

uint32_t ps2_vu_read_reg(PS2VU *vu, unsigned int reg)
{
    if (reg < 16) {
        return vu->vi[reg];
    }
    switch (reg) {
    case PS2_VU_REG_STATUS:
        return vu->status;
    case PS2_VU_REG_MAC:
        return vu->mac;
    case PS2_VU_REG_CLIP:
        return vu->clip;
    case PS2_VU_REG_R:
        return vu->r;
    case PS2_VU_REG_I:
        return vu->i;
    case PS2_VU_REG_Q:
        return vu->q;
    case PS2_VU_REG_P:
        return vu->p;
    case PS2_VU_REG_TPC:
        return vu->tpc;
    }
    qemu_log_mask(LOG_GUEST_ERROR, "%s: read of register %u\n", vu->name, reg);
    return 0;
}

void ps2_vu_write_reg(PS2VU *vu, unsigned int reg, uint32_t v)
{
    if (reg < 16) {
        vu_set_vi(vu, reg, v);
        return;
    }
    switch (reg) {
    case PS2_VU_REG_STATUS:
        vu->status = v & 0xfff;
        break;
    case PS2_VU_REG_MAC:
        vu->mac = v & 0xffff;
        break;
    case PS2_VU_REG_CLIP:
        vu->clip = v & 0xffffff;
        break;
    case PS2_VU_REG_R:
        vu->r = v;
        break;
    case PS2_VU_REG_I:
        vu->i = v;
        break;
    case PS2_VU_REG_Q:
        vu->q = v;
        break;
    case PS2_VU_REG_P:
        vu->p = v;
        break;
    default:
        qemu_log_mask(LOG_GUEST_ERROR, "%s: write of 0x%x to register %u\n",
                      vu->name, v, reg);
        break;
    }
}

void ps2_vu_write_ctrl_reg(PS2VU *vu, unsigned int reg, uint32_t v)
{
    switch (reg) {
    case 0:
    case PS2_VU_REG_MAC:
    case PS2_VU_REG_TPC:
    case PS2_VU_REG_VPU_STAT:
        /* Read-only */
        break;
    case PS2_VU_REG_STATUS:
        /* Only the sticky flags can be written. */
        vu->status = (vu->status & VU_STATUS_FLAGS) |
                     (v & 0xfff & ~VU_STATUS_FLAGS);
        break;
    case PS2_VU_REG_R:
        vu->r = (v & 0x7fffff) | 0x3f800000;
        break;
    default:
        ps2_vu_write_reg(vu, reg, v);
        break;
    }
}

/* Load a quadword of data memory. */
static void vu_load(PS2VU *vu, uint32_t addr, uint32_t *v)
{
    uint32_t qword;
    const uint8_t *mem;

    if (vu->vu1 && (addr & VU0_VU1_REGS)) {
        unsigned int n = addr & 0x3f;

        if (n < 32) {
            memcpy(v, vu->vu1->vf[n], 16);
        } else {
            v[0] = ps2_vu_read_reg(vu->vu1, n - 32);
            v[1] = v[2] = v[3] = 0;
        }
        return;
    }
    qword = addr & (vu->data_qwords - 1);
    mem = vu->data + qword * 16;

    for (int f = 0; f < 4; f++) {
        v[f] = ldl_le_p(mem + f * 4);
    }
}

/* Store the fields in dest of a quadword of data memory. */
static void vu_store(PS2VU *vu, uint32_t addr, unsigned int dest,
                     const uint32_t *v)
{
    uint32_t qword;
    uint8_t *mem;

    if (vu->vu1 && (addr & VU0_VU1_REGS)) {
        unsigned int n = addr & 0x3f;

        if (n < 32) {
            vu_set_vf(vu->vu1, n, dest, v);
        } else if (dest & 8) {
            ps2_vu_write_ctrl_reg(vu->vu1, n - 32, v[0]);
        }
        return;
    }
    qword = addr & (vu->data_qwords - 1);
    mem = vu->data + qword * 16;

    for (int f = 0; f < 4; f++) {
        if (dest & (8 >> f)) {
            stl_le_p(mem + f * 4, v[f]);
        }
    }
    memory_region_set_dirty(vu->data_mr, qword * 16, 16);
}

/* The first field in dest of a quadword, for ILW and ILWR. */
static uint32_t vu_load_field(PS2VU *vu, uint32_t addr, unsigned int dest)
{
    uint32_t v[4];

    vu_load(vu, addr, v);
    for (int f = 0; f < 4; f++) {
        if (dest & (8 >> f)) {
            return v[f];
        }
    }
    return 0;
}

static float vu_arith(int op, float acc, float a, float b)
{
    switch (op) {
    case VU_ADD:
        return a + b;
    case VU_SUB:
        return a - b;
    case VU_MADD:
        return acc + a * b;
    case VU_MSUB:
        return acc - a * b;
    case VU_MUL:
        return a * b;
    case VU_MAX:
        return a > b ? a : b;
    case VU_MINI:
        return a < b ? a : b;
    }
    g_assert_not_reached();
}

/* An upper arithmetic instruction: fs op b, with b by field. */
static void vu_upper_arith(PS2VU *vu, VUResult *r, int op,
                           const uint32_t *a, const uint32_t *b)
{
    r->u_mask = 0;
    r->o_mask = 0;
    for (int f = 0; f < 4; f++) {
        if (r->dest & (8 >> f)) {
            bool u = false, o = false;

            r->v[f] = vu_u_flags(vu_arith(op, vu_f(vu->acc[f]), vu_f(a[f]),
                                          vu_f(b[f])), &u, &o);
            if (u) {
                r->u_mask |= VU_MAC_U(f);
            }
            if (o) {
                r->o_mask |= VU_MAC_O(f);
            }
        }
    }
    r->flags = op != VU_MAX && op != VU_MINI;
}

static void vu_commit_flags(PS2VU *vu, const VUResult *r)
{
    uint32_t mac = r->u_mask | r->o_mask, status;

    for (int f = 0; f < 4; f++) {
        if (!(r->dest & (8 >> f))) {
            continue;
        }
        if (!(r->v[f] & 0x7fffffff)) {
            mac |= VU_MAC_Z(f);
        }
        if (r->v[f] & 0x80000000) {
            mac |= VU_MAC_S(f);
        }
    }
    vu->mac = mac;
    status = ((mac & 0x000f) ? VU_STATUS_Z : 0) |
             ((mac & 0x00f0) ? VU_STATUS_S : 0) |
             ((mac & 0x0f00) ? VU_STATUS_U : 0) |
             ((mac & 0xf000) ? VU_STATUS_O : 0);
    /* Preserve I/D/IS/DS set by FDIV/SQRT/RSQRT; update Z/S/U/O + sticky. */
    vu->status = (vu->status & ~0x0f) | status |
                 (status << VU_STATUS_STICKY_SHIFT);
}

static void vu_commit(PS2VU *vu, const VUResult *r)
{
    if (r->reg == VU_RESULT_ACC) {
        for (int f = 0; f < 4; f++) {
            if (r->dest & (8 >> f)) {
                vu->acc[f] = r->v[f];
            }
        }
    } else if (r->reg >= 0) {
        vu_set_vf(vu, r->reg, r->dest, r->v);
    }
    if (r->flags) {
        vu_commit_flags(vu, r);
    }
    if (r->clip) {
        vu->clip = r->clip_flag;
    }
}

static void vu_upper(PS2VU *vu, uint32_t insn, VUResult *r)
{
    unsigned int op = extract32(insn, 0, 6);
    unsigned int ft = extract32(insn, 16, 5);
    unsigned int fs = extract32(insn, 11, 5);
    unsigned int fd = extract32(insn, 6, 5);
    unsigned int bc = extract32(insn, 0, 2);
    const uint32_t *a = vu->vf[fs];
    uint32_t b[4], a2[4];
    static const int bc_ops[] = {
        VU_ADD, VU_SUB, VU_MADD, VU_MSUB, VU_MAX, VU_MINI, VU_MUL,
    };
    static const int qi_ops[] = {
        [0x20] = VU_ADD, [0x21] = VU_MADD, [0x22] = VU_ADD, [0x23] = VU_MADD,
        [0x24] = VU_SUB, [0x25] = VU_MSUB, [0x26] = VU_SUB, [0x27] = VU_MSUB,
    };
    static const int reg_ops[] = {
        VU_ADD, VU_MADD, VU_MUL, VU_MAX, VU_SUB, VU_MSUB, -1, VU_MINI,
    };
    static const int acc_qi_ops[] = {
        VU_ADD, VU_MADD, VU_ADD, VU_MADD, VU_SUB, VU_MSUB, VU_SUB, VU_MSUB,
    };
    unsigned int row, col;

    r->dest = extract32(insn, 21, 4);
    r->reg = fd;
    r->flags = false;
    r->clip = false;

    if (op < 0x1c) {
        for (int f = 0; f < 4; f++) {
            b[f] = vu->vf[ft][bc];
        }
        vu_upper_arith(vu, r, bc_ops[op >> 2], a, b);
        return;
    }
    if (op < 0x28) {
        bool use_i;
        int aop;

        switch (op) {
        case 0x1c:
            use_i = false;
            aop = VU_MUL;
            break;
        case 0x1d:
            use_i = true;
            aop = VU_MAX;
            break;
        case 0x1e:
            use_i = true;
            aop = VU_MUL;
            break;
        case 0x1f:
            use_i = true;
            aop = VU_MINI;
            break;
        default:
            use_i = op & 2;
            aop = qi_ops[op];
            break;
        }
        for (int f = 0; f < 4; f++) {
            b[f] = use_i ? vu->i : vu->q;
        }
        vu_upper_arith(vu, r, aop, a, b);
        return;
    }
    if (op < 0x30) {
        if (op == 0x2e) {
            /* OPMSUB: ACC minus the cross product terms. */
            a2[0] = a[1];
            a2[1] = a[2];
            a2[2] = a[0];
            b[0] = vu->vf[ft][2];
            b[1] = vu->vf[ft][0];
            b[2] = vu->vf[ft][1];
            a2[3] = b[3] = 0;
            vu_upper_arith(vu, r, VU_MSUB, a2, b);
        } else {
            vu_upper_arith(vu, r, reg_ops[op - 0x28], a, vu->vf[ft]);
        }
        return;
    }
    if (op < 0x3c) {
        qemu_log_mask(LOG_GUEST_ERROR, "%s: bad upper 0x%08x\n", vu->name,
                      insn);
        r->reg = VU_RESULT_NONE;
        return;
    }

    row = extract32(insn, 6, 5);
    col = bc;
    r->reg = VU_RESULT_ACC;
    switch (row) {
    case 0: case 1: case 2: case 3: case 6:
        /* ADDAbc, SUBAbc, MADDAbc, MSUBAbc, MULAbc */
        for (int f = 0; f < 4; f++) {
            b[f] = vu->vf[ft][col];
        }
        vu_upper_arith(vu, r, row == 6 ? VU_MUL : bc_ops[row], a, b);
        break;
    case 4:
    case 5: {
        static const float scale[] = { 1.0f, 16.0f, 4096.0f, 32768.0f };

        /* ITOFn and FTOIn */
        r->reg = ft;
        for (int f = 0; f < 4; f++) {
            if (row == 4) {
                r->v[f] = vu_u((float)(int32_t)a[f] / scale[col]);
            } else {
                float x = vu_f(a[f]) * scale[col];

                if (x >= 0x1p31f) {
                    r->v[f] = INT32_MAX;
                } else if (x <= -2147483648.0f) {
                    r->v[f] = INT32_MIN;
                } else {
                    r->v[f] = (int32_t)x;
                }
            }
        }
        break;
    }
    case 7:
        switch (col) {
        case 0:
        case 2:
            /* MULAq, MULAi */
            for (int f = 0; f < 4; f++) {
                b[f] = col ? vu->i : vu->q;
            }
            vu_upper_arith(vu, r, VU_MUL, a, b);
            break;
        case 1:
            /* ABS */
            r->reg = ft;
            for (int f = 0; f < 4; f++) {
                r->v[f] = vu_u(vu_f(a[f])) & 0x7fffffff;
            }
            break;
        case 3: {
            /* CLIPw: compare x, y and z against +-|w| of ft. */
            float w = fabsf(vu_f(vu->vf[ft][3]));
            uint32_t judge = 0;

            for (int f = 0; f < 3; f++) {
                float x = vu_f(a[f]);

                if (x > w) {
                    judge |= 1 << (f * 2);
                }
                if (x < -w) {
                    judge |= 2 << (f * 2);
                }
            }
            r->reg = VU_RESULT_NONE;
            r->clip = true;
            r->clip_flag = ((vu->clip << 6) | judge) & 0xffffff;
            break;
        }
        }
        break;
    case 8:
    case 9:
        /* ADDAq, MADDAq, ADDAi, MADDAi, SUBAq, MSUBAq, SUBAi, MSUBAi */
        for (int f = 0; f < 4; f++) {
            b[f] = col & 2 ? vu->i : vu->q;
        }
        vu_upper_arith(vu, r, acc_qi_ops[(row - 8) * 4 + col], a, b);
        break;
    case 10:
    case 11:
        if (row == 11 && col == 3) {
            /* NOP */
            r->reg = VU_RESULT_NONE;
        } else if (row == 11 && col == 2) {
            /* OPMULA */
            a2[0] = a[1];
            a2[1] = a[2];
            a2[2] = a[0];
            b[0] = vu->vf[ft][2];
            b[1] = vu->vf[ft][0];
            b[2] = vu->vf[ft][1];
            a2[3] = b[3] = 0;
            vu_upper_arith(vu, r, VU_MUL, a2, b);
        } else if (row == 10 && col == 3) {
            r->reg = VU_RESULT_NONE;
        } else {
            static const int ops[] = {
                VU_ADD, VU_MADD, VU_MUL, -1, VU_SUB, VU_MSUB,
            };

            /* ADDA, MADDA, MULA, SUBA, MSUBA */
            vu_upper_arith(vu, r, ops[(row - 10) * 4 + col], a, vu->vf[ft]);
        }
        break;
    default:
        qemu_log_mask(LOG_GUEST_ERROR, "%s: bad upper 0x%08x\n", vu->name,
                      insn);
        r->reg = VU_RESULT_NONE;
        break;
    }
}

static float vu_efu(unsigned int row, unsigned int col, const uint32_t *v,
                    unsigned int fsf)
{
    float x = vu_f(v[0]), y = vu_f(v[1]), z = vu_f(v[2]), w = vu_f(v[3]);
    float e = vu_f(v[fsf]);

    switch (row << 2 | col) {
    case 0x1c << 2 | 0:
        return x * x + y * y + z * z;           /* ESADD */
    case 0x1c << 2 | 1: {
        float s = x * x + y * y + z * z;

        return s != 0.0f ? 1.0f / s : 0.0f;     /* ERSADD */
    }
    case 0x1c << 2 | 2:
        return sqrtf(x * x + y * y + z * z);    /* ELENG */
    case 0x1c << 2 | 3: {
        float s = sqrtf(x * x + y * y + z * z);

        return s != 0.0f ? 1.0f / s : 0.0f;     /* ERLENG */
    }
    case 0x1d << 2 | 0:
        /* Avoid host-dependent 0/0 NaN sign. */
        return x != 0.0f ? atanf(y / x) :
               (y == 0.0f ? 0.0f : copysignf((float)M_PI_2, y)); /* EATANxy */
    case 0x1d << 2 | 1:
        return x != 0.0f ? atanf(z / x) :
               (z == 0.0f ? 0.0f : copysignf((float)M_PI_2, z)); /* EATANxz */
    case 0x1d << 2 | 2:
        return x + y + z + w;                   /* ESUM */
    case 0x1e << 2 | 0:
        return e >= 0.0f ? sqrtf(e) : e;        /* ESQRT (PCSX2) */
    case 0x1e << 2 | 1:
        return e > 0.0f ? 1.0f / sqrtf(e) : e;  /* ERSQRT (PCSX2) */
    case 0x1e << 2 | 2:
        return e != 0.0f ? 1.0f / e : 0.0f;     /* ERCPR (PCSX2) */
    case 0x1f << 2 | 0:
        return sinf(e);                         /* ESIN */
    case 0x1f << 2 | 1:
        return atanf(e);                        /* EATAN */
    case 0x1f << 2 | 2:
        return expf(-e);                        /* EEXP */
    }
    return 0;
}

static void vu_set_q_bits(PS2VU *vu, uint32_t q_bits, uint32_t latency)
{
    if (vu->q_wait) {
        vu->q = vu->q_next;
    }
    vu->q_next = q_bits;
    vu->q_wait = latency;
}

static void vu_set_q(PS2VU *vu, float q, uint32_t latency)
{
    vu_set_q_bits(vu, vu_u(q), latency);
}

static void vu_bad_lower(PS2VU *vu, uint32_t insn)
{
    qemu_log_mask(LOG_GUEST_ERROR, "%s: bad lower 0x%08x\n", vu->name, insn);
}

/* The special lower instructions of opcode 0x40 with function 0x3c-0x3f. */
static void vu_lower_t3(PS2VU *vu, uint32_t insn)
{
    unsigned int row = extract32(insn, 6, 5);
    unsigned int col = extract32(insn, 0, 2);
    unsigned int dest = extract32(insn, 21, 4);
    unsigned int ft = extract32(insn, 16, 5);
    unsigned int fs = extract32(insn, 11, 5);
    unsigned int ftf = extract32(insn, 23, 2);
    unsigned int fsf = extract32(insn, 21, 2);
    uint32_t v[4];

    switch (row << 2 | col) {
    case 0x0c << 2 | 0:
        /* MOVE */
        vu_set_vf(vu, ft, dest, vu->vf[fs]);
        break;
    case 0x0c << 2 | 1:
        /* MR32 */
        v[0] = vu->vf[fs][1];
        v[1] = vu->vf[fs][2];
        v[2] = vu->vf[fs][3];
        v[3] = vu->vf[fs][0];
        vu_set_vf(vu, ft, dest, v);
        break;
    case 0x0d << 2 | 0:
        /* LQI ft, (is++) */
        vu_load(vu, vu->vi[fs & 15], v);
        vu_set_vf(vu, ft, dest, v);
        vu_set_vi(vu, fs & 15, vu->vi[fs & 15] + 1);
        break;
    case 0x0d << 2 | 1:
        /* SQI fs, (it++) */
        vu_store(vu, vu->vi[ft & 15], dest, vu->vf[fs]);
        vu_set_vi(vu, ft & 15, vu->vi[ft & 15] + 1);
        break;
    case 0x0d << 2 | 2:
        /* LQD ft, (--is) */
        vu_set_vi(vu, fs & 15, vu->vi[fs & 15] - 1);
        vu_load(vu, vu->vi[fs & 15], v);
        vu_set_vf(vu, ft, dest, v);
        break;
    case 0x0d << 2 | 3:
        /* SQD fs, (--it) */
        vu_set_vi(vu, ft & 15, vu->vi[ft & 15] - 1);
        vu_store(vu, vu->vi[ft & 15], dest, vu->vf[fs]);
        break;
    case 0x0e << 2 | 0: {
        /* DIV (matches PCSX2 VUops.cpp; avoids host NaN sign on 0/0). */
        uint32_t sa = vu->vf[fs][fsf], sb = vu->vf[ft][ftf];
        float a = vu_f(sa), b = vu_f(sb);

        vu->status &= ~(VU_STATUS_I | VU_STATUS_D);
        if (b == 0.0f) {
            uint32_t flag = (a == 0.0f) ? VU_STATUS_I : VU_STATUS_D;
            uint32_t sign = (sa ^ sb) & 0x80000000;

            vu->status |= flag | (flag << VU_STATUS_STICKY_SHIFT);
            vu_set_q_bits(vu, sign | 0x7f7fffff, VU_DIV_LATENCY);
        } else {
            vu_set_q(vu, a / b, VU_DIV_LATENCY);
        }
        break;
    }
    case 0x0e << 2 | 1: {
        /* SQRT (matches PCSX2 VUops.cpp). */
        float b = vu_f(vu->vf[ft][ftf]);

        vu->status &= ~(VU_STATUS_I | VU_STATUS_D);
        if (b < 0.0f) {
            vu->status |= VU_STATUS_I | (VU_STATUS_I << VU_STATUS_STICKY_SHIFT);
        }
        vu_set_q(vu, sqrtf(fabsf(b)), VU_DIV_LATENCY);
        break;
    }
    case 0x0e << 2 | 2: {
        /* RSQRT (matches PCSX2 VUops.cpp; avoids host NaN sign on 0/0). */
        uint32_t sa = vu->vf[fs][fsf], sb = vu->vf[ft][ftf];
        float a = vu_f(sa), b = vu_f(sb);

        vu->status &= ~(VU_STATUS_I | VU_STATUS_D);
        if (b == 0.0f) {
            uint32_t sign = (sa ^ sb) & 0x80000000;

            if (a != 0.0f) {
                vu->status |= VU_STATUS_D |
                              (VU_STATUS_D << VU_STATUS_STICKY_SHIFT);
                vu_set_q_bits(vu, sign | 0x7f7fffff, VU_RSQRT_LATENCY);
            } else {
                vu->status |= VU_STATUS_I |
                              (VU_STATUS_I << VU_STATUS_STICKY_SHIFT);
                vu_set_q_bits(vu, sign, VU_RSQRT_LATENCY);
            }
        } else {
            if (b < 0.0f) {
                vu->status |= VU_STATUS_I |
                              (VU_STATUS_I << VU_STATUS_STICKY_SHIFT);
            }
            vu_set_q(vu, a / sqrtf(fabsf(b)), VU_RSQRT_LATENCY);
        }
        break;
    }
    case 0x0e << 2 | 3:
        /* WAITQ */
        if (vu->q_wait) {
            vu->q = vu->q_next;
            vu->q_wait = 0;
        }
        break;
    case 0x0f << 2 | 0:
        /* MTIR */
        vu_set_vi(vu, ft & 15, vu->vf[fs][fsf] & 0xffff);
        break;
    case 0x0f << 2 | 1:
        /* MFIR */
        for (int f = 0; f < 4; f++) {
            v[f] = (int16_t)vu->vi[fs & 15];
        }
        vu_set_vf(vu, ft, dest, v);
        break;
    case 0x0f << 2 | 2:
        /* ILWR */
        if (dest) {
            vu_set_vi(vu, ft & 15,
                      vu_load_field(vu, vu->vi[fs & 15], dest) & 0xffff);
        }
        break;
    case 0x0f << 2 | 3:
        /* ISWR */
        for (int f = 0; f < 4; f++) {
            v[f] = vu->vi[ft & 15];
        }
        vu_store(vu, vu->vi[fs & 15], dest, v);
        break;
    case 0x10 << 2 | 0:
        /* RNEXT */
        vu->r = 0x3f800000 | (((vu->r << 1) |
                (extract32(vu->r, 4, 1) ^ extract32(vu->r, 22, 1))) & 0x7fffff);
        /* fall through */
    case 0x10 << 2 | 1:
        /* RGET */
        for (int f = 0; f < 4; f++) {
            v[f] = vu->r;
        }
        vu_set_vf(vu, ft, dest, v);
        break;
    case 0x10 << 2 | 2:
        /* RINIT */
        vu->r = 0x3f800000 | (vu->vf[fs][fsf] & 0x7fffff);
        break;
    case 0x10 << 2 | 3:
        /* RXOR */
        vu->r = 0x3f800000 | ((vu->r ^ vu->vf[fs][fsf]) & 0x7fffff);
        break;
    case 0x19 << 2 | 0:
        /* MFP */
        if (!vu->efu) {
            vu_bad_lower(vu, insn);
            break;
        }
        for (int f = 0; f < 4; f++) {
            v[f] = vu->p;
        }
        vu_set_vf(vu, ft, dest, v);
        break;
    case 0x1a << 2 | 0:
    case 0x1a << 2 | 1:
        /* XTOP, XITOP */
        if (!vu->ops) {
            vu_bad_lower(vu, insn);
        } else if (col ? vu->ops->itop : vu->ops->top) {
            vu_set_vi(vu, ft & 15, col ? vu->ops->itop(vu->opaque) :
                      vu->ops->top(vu->opaque));
        }
        break;
    case 0x1b << 2 | 0:
        /* XGKICK */
        if (!vu->ops) {
            vu_bad_lower(vu, insn);
        } else if (vu->ops->xgkick) {
            vu->ops->xgkick(vu->opaque, vu->vi[fs & 15]);
        }
        break;
    case 0x1e << 2 | 3:
        /* WAITP */
        if (!vu->efu) {
            vu_bad_lower(vu, insn);
            break;
        }
        if (vu->p_wait) {
            vu->p = vu->p_next;
            vu->p_wait = 0;
        }
        break;
    default:
        if (row >= 0x1c && vu->efu) {
            if (vu->p_wait) {
                vu->p = vu->p_next;
            }
            vu->p_next = vu_u(vu_efu(row, col, vu->vf[fs], fsf));
            vu->p_wait = VU_EFU_LATENCY;
            break;
        }
        vu_bad_lower(vu, insn);
        break;
    }
}

/*
 * Execute a lower instruction at pair pc.  Returns the target of a taken
 * branch, or -1.
 */
static int vu_lower(PS2VU *vu, uint32_t insn, uint32_t pc)
{
    unsigned int op = extract32(insn, 25, 7);
    unsigned int dest = extract32(insn, 21, 4);
    unsigned int it = extract32(insn, 16, 5) & 15;
    unsigned int is = extract32(insn, 11, 5) & 15;
    unsigned int id = extract32(insn, 6, 5) & 15;
    int32_t imm11 = sextract32(insn, 0, 11);
    uint32_t imm15 = extract32(insn, 21, 4) << 11 | extract32(insn, 0, 11);
    uint32_t imm24 = extract32(insn, 0, 24);
    uint32_t imm12 = extract32(insn, 21, 1) << 11 | extract32(insn, 0, 11);
    uint32_t mask = vu->micro_pairs - 1;
    int target = (pc + 1 + imm11) & mask;
    int16_t a = vu->vi[is], b = vu->vi[it];
    uint32_t v[4];

    switch (op) {
    case 0x00:
        /* LQ ft, imm(is) */
        vu_load(vu, vu->vi[is] + imm11, v);
        vu_set_vf(vu, extract32(insn, 16, 5), dest, v);
        break;
    case 0x01:
        /* SQ fs, imm(it) */
        vu_store(vu, vu->vi[it] + imm11, dest, vu->vf[extract32(insn, 11, 5)]);
        break;
    case 0x04:
        /* ILW it, imm(is) */
        if (dest) {
            vu_set_vi(vu, it,
                      vu_load_field(vu, vu->vi[is] + imm11, dest) & 0xffff);
        }
        break;
    case 0x05:
        /* ISW it, imm(is) */
        for (int f = 0; f < 4; f++) {
            v[f] = vu->vi[it];
        }
        vu_store(vu, vu->vi[is] + imm11, dest, v);
        break;
    case 0x08:
        vu_set_vi(vu, it, vu->vi[is] + imm15);  /* IADDIU */
        break;
    case 0x09:
        vu_set_vi(vu, it, vu->vi[is] - imm15);  /* ISUBIU */
        break;
    case 0x10:
        vu->vi[1] = (vu->clip & 0xffffff) == imm24; /* FCEQ */
        break;
    case 0x11:
        vu->clip = imm24;                       /* FCSET */
        break;
    case 0x12:
        vu->vi[1] = (vu->clip & imm24) != 0;    /* FCAND */
        break;
    case 0x13:
        vu->vi[1] = ((vu->clip | imm24) & 0xffffff) == 0xffffff; /* FCOR */
        break;
    case 0x14:
        vu_set_vi(vu, it, (vu->status & 0xfff) == imm12); /* FSEQ */
        break;
    case 0x15:
        vu->status = (vu->status & 0x3f) | (imm12 & 0xfc0); /* FSSET */
        break;
    case 0x16:
        vu_set_vi(vu, it, vu->status & imm12);  /* FSAND */
        break;
    case 0x17:
        vu_set_vi(vu, it, ((vu->status | imm12) & 0xfff) == 0xfff); /* FSOR */
        break;
    case 0x18:
        vu_set_vi(vu, it, (vu->mac & 0xffff) == vu->vi[is]); /* FMEQ */
        break;
    case 0x1a:
        vu_set_vi(vu, it, vu->mac & vu->vi[is]); /* FMAND */
        break;
    case 0x1b:
        /* FMOR */
        vu_set_vi(vu, it, ((vu->mac | vu->vi[is]) & 0xffff) == 0xffff);
        break;
    case 0x1c:
        vu_set_vi(vu, it, vu->clip & 0xfff);    /* FCGET */
        break;
    case 0x20:
        return target;                          /* B */
    case 0x21:
        vu_set_vi(vu, it, (pc + 2) & mask);     /* BAL */
        return target;
    case 0x24:
        return vu->vi[is] & mask;               /* JR */
    case 0x25:
        target = vu->vi[is] & mask;             /* JALR */
        vu_set_vi(vu, it, (pc + 2) & mask);
        return target;
    case 0x28:
        return a == b ? target : -1;            /* IBEQ */
    case 0x29:
        return a != b ? target : -1;            /* IBNE */
    case 0x2c:
        return a < 0 ? target : -1;             /* IBLTZ */
    case 0x2d:
        return a > 0 ? target : -1;             /* IBGTZ */
    case 0x2e:
        return a <= 0 ? target : -1;            /* IBLEZ */
    case 0x2f:
        return a >= 0 ? target : -1;            /* IBGEZ */
    case 0x40:
        switch (extract32(insn, 0, 6)) {
        case 0x30:
            vu_set_vi(vu, id, vu->vi[is] + vu->vi[it]); /* IADD */
            break;
        case 0x31:
            vu_set_vi(vu, id, vu->vi[is] - vu->vi[it]); /* ISUB */
            break;
        case 0x32:
            vu_set_vi(vu, it, vu->vi[is] + sextract32(insn, 6, 5)); /* IADDI */
            break;
        case 0x34:
            vu_set_vi(vu, id, vu->vi[is] & vu->vi[it]); /* IAND */
            break;
        case 0x35:
            vu_set_vi(vu, id, vu->vi[is] | vu->vi[it]); /* IOR */
            break;
        case 0x3c ... 0x3f:
            vu_lower_t3(vu, insn);
            break;
        default:
            vu_bad_lower(vu, insn);
            break;
        }
        break;
    default:
        vu_bad_lower(vu, insn);
        break;
    }
    return -1;
}

/* Results that are still on their way are ready when a program ends. */
static void vu_flush(PS2VU *vu)
{
    if (vu->q_wait) {
        vu->q = vu->q_next;
        vu->q_wait = 0;
    }
    if (vu->p_wait) {
        vu->p = vu->p_next;
        vu->p_wait = 0;
    }
}

/*
 * Each instruction pair takes one step; the upper instruction sees the
 * registers as they were before the lower one.
 */
void ps2_vu_run(PS2VU *vu, uint32_t pc)
{
    uint32_t next;
    bool ending = false;

    assert(is_power_of_2(vu->micro_pairs));
    assert(is_power_of_2(vu->data_qwords));
    pc &= vu->micro_pairs - 1;
    next = (pc + 1) & (vu->micro_pairs - 1);
    for (uint32_t step = 0; step < VU_MAX_STEPS; step++) {
        uint32_t lower = ldl_le_p(vu->micro + pc * 8);
        uint32_t upper = ldl_le_p(vu->micro + pc * 8 + 4);
        uint32_t new_next = (next + 1) & (vu->micro_pairs - 1);
        bool end = ending;
        VUResult r;
        int target = -1;

        if (vu->q_wait && !--vu->q_wait) {
            vu->q = vu->q_next;
        }
        if (vu->p_wait && !--vu->p_wait) {
            vu->p = vu->p_next;
        }

        vu_upper(vu, upper, &r);
        if (!(upper & VU_UPPER_I)) {
            target = vu_lower(vu, lower, pc);
        }
        vu_commit(vu, &r);
        if (upper & VU_UPPER_I) {
            vu->i = lower;
        }
        vu->vi[0] = 0;

        if (target >= 0) {
            new_next = target;
        }
        if (upper & VU_UPPER_E) {
            ending = true;
        }
        pc = next;
        next = new_next;
        if (end) {
            vu->tpc = pc;
            vu_flush(vu);
            return;
        }
    }
    qemu_log_mask(LOG_GUEST_ERROR, "%s: program at 0x%x does not end\n",
                  vu->name, pc * 8);
    vu->tpc = pc;
    vu_flush(vu);
}

/*
 * A COP2 macro instruction is a micro upper instruction, or a lower one of
 * opcode 0x40, in the low 25 bits.  Per PCSX2 R5900OpcodeTables.cpp,
 * SPECIAL2 rows >= 0x11 (e.g. XITOP, XTOP, XGKICK) are invalid in macro mode.
 */
void ps2_vu_macro(PS2VU *vu, uint32_t insn)
{
    unsigned int funct = extract32(insn, 0, 6);
    unsigned int row = extract32(insn, 6, 5);
    VUResult r;

    assert(is_power_of_2(vu->data_qwords));
    if (funct < 0x30 || (funct >= 0x3c && row < 0x0c)) {
        vu_upper(vu, insn & 0x01ffffff, &r);
        vu_commit(vu, &r);
    } else if ((funct <= 0x35 && funct != 0x33) ||
               (funct >= 0x3c && row >= 0x0c && row <= 0x10)) {
        vu_lower(vu, 0x80000000 | (insn & 0x01ffffff), 0);
    } else {
        qemu_log_mask(LOG_GUEST_ERROR, "%s: bad macro 0x%08x\n", vu->name,
                      insn);
    }
    vu->vi[0] = 0;
    vu_flush(vu);
}

void ps2_vu_reset(PS2VU *vu)
{
    vu->tpc = 0;
    memset(vu->vf, 0, sizeof(vu->vf));
    vu->vf[0][3] = 0x3f800000;
    memset(vu->acc, 0, sizeof(vu->acc));
    memset(vu->vi, 0, sizeof(vu->vi));
    vu->q = vu->p = vu->i = 0;
    vu->q_next = vu->q_wait = vu->p_next = vu->p_wait = 0;
    vu->r = 0x3f800000;
    vu->clip = vu->mac = vu->status = 0;
}

const VMStateDescription vmstate_ps2_vu = {
    .name = "ps2-vu",
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(tpc, PS2VU),
        VMSTATE_UINT32_2DARRAY(vf, PS2VU, 32, 4),
        VMSTATE_UINT32_ARRAY(acc, PS2VU, 4),
        VMSTATE_UINT16_ARRAY(vi, PS2VU, 16),
        VMSTATE_UINT32(q, PS2VU),
        VMSTATE_UINT32(p, PS2VU),
        VMSTATE_UINT32(q_next, PS2VU),
        VMSTATE_UINT32(q_wait, PS2VU),
        VMSTATE_UINT32(p_next, PS2VU),
        VMSTATE_UINT32(p_wait, PS2VU),
        VMSTATE_UINT32(i, PS2VU),
        VMSTATE_UINT32(r, PS2VU),
        VMSTATE_UINT32(clip, PS2VU),
        VMSTATE_UINT32(mac, PS2VU),
        VMSTATE_UINT32(status, PS2VU),
        VMSTATE_END_OF_LIST()
    },
};
