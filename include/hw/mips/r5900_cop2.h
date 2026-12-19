/*
 * R5900 coprocessor 2 interface
 *
 * Copyright (c) 2026 Process Mission
 * Copyright (c) 2026 Mig Yang <temashking@foxmail.com>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef HW_MIPS_R5900_COP2_H
#define HW_MIPS_R5900_COP2_H

#include "qom/object.h"

#define TYPE_R5900_COP2 "r5900-cop2"

typedef struct R5900Cop2Class R5900Cop2Class;
DECLARE_CLASS_CHECKERS(R5900Cop2Class, R5900_COP2, TYPE_R5900_COP2)
#define R5900_COP2(obj) \
    INTERFACE_CHECK(R5900Cop2, (obj), TYPE_R5900_COP2)

typedef struct R5900Cop2 R5900Cop2;

struct R5900Cop2Class {
    InterfaceClass parent_class;

    /* QMFC2 and QMTC2: a 128-bit floating point register, x first. */
    void (*read_vf)(R5900Cop2 *c, unsigned int reg, uint32_t *v);
    void (*write_vf)(R5900Cop2 *c, unsigned int reg, const uint32_t *v);
    /* CFC2 and CTC2: an integer or control register. */
    uint32_t (*read_ctrl)(R5900Cop2 *c, unsigned int reg);
    void (*write_ctrl)(R5900Cop2 *c, unsigned int reg, uint32_t v);
    /* A macro instruction, with bit 25 set. */
    void (*macro)(R5900Cop2 *c, uint32_t insn);
};

#endif
