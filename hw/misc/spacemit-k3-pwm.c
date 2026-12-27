/*
 * SpacemiT K3 PWM controller
 *
 * Copyright (c) 2026 Process Mission
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Each PWM channel has a 0x14-byte register file: PWM_CR, PWM_DCR and
 * PWM_PCR at 0x00/0x04/0x08 and PWM_OUTCNT at 0x10.  The controllers have
 * no interrupt output; each one drives a PWM pin.  The Linux device tree
 * only claims 0x10 bytes, which does not cover PWM_OUTCNT.
 */

#include "qemu/osdep.h"
#include "qemu/bitops.h"
#include "qemu/log.h"
#include "qemu/module.h"
#include "hw/misc/spacemit-k3-pwm.h"
#include "migration/vmstate.h"

#define K3_PWM_CR                      0x00
#define K3_PWM_DCR                     0x04
#define K3_PWM_PCR                     0x08
#define K3_PWM_OUTCNT                  0x10

#define K3_PWM_CR_PRESCALE_MASK        0x3fU
#define K3_PWM_CR_SHUTDOWN             BIT(6)
#define K3_PWM_CR_OUTCNT_EN            BIT(8)
#define K3_PWM_CR_MASK                 (K3_PWM_CR_PRESCALE_MASK | \
                                        K3_PWM_CR_SHUTDOWN | \
                                        K3_PWM_CR_OUTCNT_EN)

#define K3_PWM_DCR_DUTY_MASK           0x3ffU
#define K3_PWM_DCR_FULL_DUTY           BIT(10)
#define K3_PWM_DCR_MASK                (K3_PWM_DCR_DUTY_MASK | \
                                        K3_PWM_DCR_FULL_DUTY)

#define K3_PWM_PCR_PERIOD_MASK         0x3ffU
#define K3_PWM_PCR_RESET               0x4

#define K3_PWM_OUTCNT_MASK             0xffffU

static uint64_t spacemit_k3_pwm_read(void *opaque, hwaddr addr,
                                     unsigned int size)
{
    SpacemitK3PWMState *s = SPACEMIT_K3_PWM(opaque);

    switch (addr) {
    case K3_PWM_CR:
        return s->cr;
    case K3_PWM_DCR:
        return s->dcr;
    case K3_PWM_PCR:
        return s->pcr;
    case K3_PWM_OUTCNT:
        return s->outcnt;
    default:
        qemu_log_mask(LOG_UNIMP,
                      "%s: unimplemented read at offset 0x%" HWADDR_PRIx
                      "\n", __func__, addr);
        return 0;
    }
}

static void spacemit_k3_pwm_write(void *opaque, hwaddr addr, uint64_t value,
                                  unsigned int size)
{
    SpacemitK3PWMState *s = SPACEMIT_K3_PWM(opaque);

    switch (addr) {
    case K3_PWM_CR:
        s->cr = value & K3_PWM_CR_MASK;
        break;
    case K3_PWM_DCR:
        s->dcr = value & K3_PWM_DCR_MASK;
        break;
    case K3_PWM_PCR:
        s->pcr = value & K3_PWM_PCR_PERIOD_MASK;
        break;
    case K3_PWM_OUTCNT:
        s->outcnt = value & K3_PWM_OUTCNT_MASK;
        break;
    default:
        qemu_log_mask(LOG_UNIMP,
                      "%s: unimplemented write at offset 0x%" HWADDR_PRIx
                      "\n", __func__, addr);
        break;
    }
}

static const MemoryRegionOps spacemit_k3_pwm_ops = {
    .read = spacemit_k3_pwm_read,
    .write = spacemit_k3_pwm_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .impl = {
        .min_access_size = 4,
        .max_access_size = 4,
    },
    .valid = {
        .min_access_size = 4,
        .max_access_size = 4,
    },
};

static void spacemit_k3_pwm_reset(DeviceState *dev)
{
    SpacemitK3PWMState *s = SPACEMIT_K3_PWM(dev);

    s->cr = 0;
    s->dcr = 0;
    s->pcr = K3_PWM_PCR_RESET;
    s->outcnt = 0;
}

static const VMStateDescription vmstate_spacemit_k3_pwm = {
    .name = TYPE_SPACEMIT_K3_PWM,
    .version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(cr, SpacemitK3PWMState),
        VMSTATE_UINT32(dcr, SpacemitK3PWMState),
        VMSTATE_UINT32(pcr, SpacemitK3PWMState),
        VMSTATE_UINT32(outcnt, SpacemitK3PWMState),
        VMSTATE_END_OF_LIST(),
    },
};

static void spacemit_k3_pwm_realize(DeviceState *dev, Error **errp)
{
    SpacemitK3PWMState *s = SPACEMIT_K3_PWM(dev);

    memory_region_init_io(&s->mmio, OBJECT(dev), &spacemit_k3_pwm_ops, s,
                          TYPE_SPACEMIT_K3_PWM,
                          SPACEMIT_K3_PWM_MMIO_SIZE);
    sysbus_init_mmio(SYS_BUS_DEVICE(dev), &s->mmio);
}

static void spacemit_k3_pwm_class_init(ObjectClass *oc, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(oc);

    dc->realize = spacemit_k3_pwm_realize;
    device_class_set_legacy_reset(dc, spacemit_k3_pwm_reset);
    dc->vmsd = &vmstate_spacemit_k3_pwm;
    dc->desc = "SpacemiT K3 PWM controller";
}

static const TypeInfo spacemit_k3_pwm_type_info = {
    .name = TYPE_SPACEMIT_K3_PWM,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(SpacemitK3PWMState),
    .class_init = spacemit_k3_pwm_class_init,
};

static void spacemit_k3_pwm_register_types(void)
{
    type_register_static(&spacemit_k3_pwm_type_info);
}

type_init(spacemit_k3_pwm_register_types)
