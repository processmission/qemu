/*
 * Sony PlayStation 2 EE memory controller (MCH) RDRAM serial interface
 *
 * Copyright (c) 2026 Process Mission
 * Copyright (c) 2026 Mig Yang <temashking@foxmail.com>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef HW_MISC_PS2_MCH_H
#define HW_MISC_PS2_MCH_H

#include "hw/core/sysbus.h"
#include "qom/object.h"

#define TYPE_PS2_MCH "ps2-mch"
OBJECT_DECLARE_SIMPLE_TYPE(PS2MCHState, PS2_MCH)

#endif
