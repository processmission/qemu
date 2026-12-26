/*
 * SpacemiT K3 PWM controller
 *
 * Copyright (c) 2026 Process Mission
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef HW_MISC_SPACEMIT_K3_PWM_H
#define HW_MISC_SPACEMIT_K3_PWM_H

#include "hw/core/sysbus.h"
#include "qom/object.h"

#define TYPE_SPACEMIT_K3_PWM "spacemit.k3.pwm"
OBJECT_DECLARE_SIMPLE_TYPE(SpacemitK3PWMState, SPACEMIT_K3_PWM)

#define SPACEMIT_K3_PWM_MMIO_SIZE 0x14

struct SpacemitK3PWMState {
    SysBusDevice parent_obj;

    MemoryRegion mmio;
    uint32_t cr;
    uint32_t dcr;
    uint32_t pcr;
    uint32_t outcnt;
};

#endif /* HW_MISC_SPACEMIT_K3_PWM_H */
