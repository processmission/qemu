/*
 * Radxa ROCK 5B board pin routing
 *
 * Copyright (c) 2026 Process Mission
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef HW_ARM_ROCK_5B_PINMUX_H
#define HW_ARM_ROCK_5B_PINMUX_H

#include "hw/core/qdev.h"
#include "qom/object.h"

#define TYPE_ROCK5B_PINMUX "rock-5b-pinmux"
OBJECT_DECLARE_SIMPLE_TYPE(Rock5BPinmuxState, ROCK5B_PINMUX)

#define ROCK5B_PINMUX_HEADER_PINS 40

/*
 * header-in, soc-in and header-out use 0/1 for a driven level and -1 for a
 * floating line.  soc-in reports the board-side level before the SoC output;
 * header-out includes the SoC output, and header-oe is its output-enable.
 */
int rock5b_pinmux_header_pad(unsigned int header_pin);
void rock5b_pinmux_reset_state(DeviceState *dev);

#endif /* HW_ARM_ROCK_5B_PINMUX_H */
