/*
 * Sony PlayStation 2 DVE (video encoder) serial port
 *
 * Copyright (c) 2026 Process Mission
 * Copyright (c) 2026 Mig Yang <temashking@foxmail.com>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef HW_DISPLAY_PS2_DVE_H
#define HW_DISPLAY_PS2_DVE_H

#include "hw/core/sysbus.h"
#include "qom/object.h"

#define TYPE_PS2_DVE "ps2-dve"
OBJECT_DECLARE_SIMPLE_TYPE(PS2DVEState, PS2_DVE)

#endif
