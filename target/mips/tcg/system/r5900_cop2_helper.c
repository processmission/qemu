/*
 * R5900 coprocessor 2 helpers
 *
 * Copyright (c) 2026 Process Mission
 * Copyright (c) 2026 Mig Yang <temashking@foxmail.com>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "qemu/main-loop.h"
#include "cpu.h"
#include "exec/helper-proto.h"
#include "hw/mips/r5900_cop2.h"
#include "internal.h"

/* COP2 needs Status.CU2 in every mode, and a VU0 to talk to. */
static R5900Cop2 *r5900_cop2(CPUMIPSState *env, uintptr_t ra)
{
    MIPSCPU *cpu = env_archcpu(env);

    if (!(env->CP0_Status & (1 << CP0St_CU2))) {
        do_raise_exception_err(env, EXCP_CpU, 2, ra);
    }
    if (!cpu->cop2) {
        do_raise_exception(env, EXCP_RI, ra);
    }
    return R5900_COP2(cpu->cop2);
}

void helper_r5900_cop2_check(CPUMIPSState *env)
{
    r5900_cop2(env, GETPC());
}

/*
 * Read all 128 bits of VF register @fs under a single BQL acquisition.
 * Returns the low 64 bits and deposits the high 64 bits in env->r5900_cop2_hi.
 */
uint64_t helper_r5900_vf_read(CPUMIPSState *env, uint32_t fs)
{
    R5900Cop2 *c = r5900_cop2(env, GETPC());
    uint32_t v[4];

    BQL_LOCK_GUARD();
    R5900_COP2_GET_CLASS(c)->read_vf(c, fs, v);
    env->r5900_cop2_hi = deposit64(v[2], 32, 32, v[3]);
    return deposit64(v[0], 32, 32, v[1]);
}

void helper_r5900_vf_write(CPUMIPSState *env, uint32_t fs, uint64_t lo,
                           uint64_t hi)
{
    R5900Cop2 *c = r5900_cop2(env, GETPC());
    uint32_t v[4] = { lo, lo >> 32, hi, hi >> 32 };

    BQL_LOCK_GUARD();
    R5900_COP2_GET_CLASS(c)->write_vf(c, fs, v);
}

uint32_t helper_r5900_cfc2(CPUMIPSState *env, uint32_t fs)
{
    R5900Cop2 *c = r5900_cop2(env, GETPC());

    BQL_LOCK_GUARD();
    return R5900_COP2_GET_CLASS(c)->read_ctrl(c, fs);
}

void helper_r5900_ctc2(CPUMIPSState *env, uint32_t fs, uint32_t v)
{
    R5900Cop2 *c = r5900_cop2(env, GETPC());

    BQL_LOCK_GUARD();
    R5900_COP2_GET_CLASS(c)->write_ctrl(c, fs, v);
}

void helper_r5900_cop2_macro(CPUMIPSState *env, uint32_t insn)
{
    R5900Cop2 *c = r5900_cop2(env, GETPC());

    BQL_LOCK_GUARD();
    R5900_COP2_GET_CLASS(c)->macro(c, insn);
}
