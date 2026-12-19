/*
 * Sony PlayStation 2 EE memory controller (MCH) RDRAM serial interface
 *
 * Copyright (c) 2026 Process Mission
 * Copyright (c) 2026 Mig Yang <temashking@foxmail.com>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "hw/misc/ps2_mch.h"

#include "hw/core/register.h"
#include "migration/vmstate.h"
#include "qemu/module.h"
#include "trace.h"

REG32(RICM, 0x00)
    FIELD(RICM, SDEV, 0, 5)
    FIELD(RICM, SOP, 6, 4)
    FIELD(RICM, SA, 16, 12)
    FIELD(RICM, BUSY, 31, 1)
REG32(DRD, 0x10)
    FIELD(DRD, SRP, 7, 1)

#define PS2_MCH_SIZE            0x20
#define PS2_MCH_R_MAX           (PS2_MCH_SIZE / sizeof(uint32_t))

/* RDRAM register addresses (SA) and serial operations (SOP) */
#define PS2_MCH_SA_INIT         0x21
#define PS2_MCH_SA_CNFGA        0x23
#define PS2_MCH_SA_CNFGB        0x24
#define PS2_MCH_SA_DEVID        0x40
#define PS2_MCH_SOP_SRD         0
#define PS2_MCH_SOP_INIT        1

#define PS2_MCH_INIT_ACK        0x1f
#define PS2_MCH_CNFGA           0x0d0d
#define PS2_MCH_CNFGB           0x0090
#define PS2_MCH_RDRAM_DEVICES   2

struct PS2MCHState {
    SysBusDevice parent_obj;

    uint32_t regs[PS2_MCH_R_MAX];
    RegisterInfo regs_info[PS2_MCH_R_MAX];
    /* RDRAM devices that have answered the INIT command */
    uint32_t sdevid;
};

static uint64_t ps2_mch_ricm_pre_write(RegisterInfo *reg, uint64_t val)
{
    PS2MCHState *s = PS2_MCH(reg->opaque);

    /* An INIT with the SIO repeater bit of DRD clear restarts the count. */
    if (FIELD_EX32(val, RICM, SA) == PS2_MCH_SA_INIT &&
        FIELD_EX32(val, RICM, SOP) == PS2_MCH_SOP_INIT &&
        !FIELD_EX32(s->regs[R_DRD], DRD, SRP)) {
        s->sdevid = 0;
    }
    trace_ps2_mch_ricm_write(val, s->sdevid);
    /* Commands complete at once. */
    return FIELD_DP32(val, RICM, BUSY, 0);
}

static uint64_t ps2_mch_ricm_post_read(RegisterInfo *reg, uint64_t val)
{
    PS2MCHState *s = PS2_MCH(reg->opaque);

    trace_ps2_mch_read(A_RICM, 0, s->sdevid);
    return 0;
}

static uint64_t ps2_mch_drd_pre_write(RegisterInfo *reg, uint64_t val)
{
    trace_ps2_mch_drd_write(val);
    return val;
}

static uint64_t ps2_mch_drd_post_read(RegisterInfo *reg, uint64_t val)
{
    PS2MCHState *s = PS2_MCH(reg->opaque);
    uint32_t ricm = s->regs[R_RICM];
    uint32_t ret = 0;

    if (FIELD_EX32(ricm, RICM, SOP) == PS2_MCH_SOP_SRD) {
        switch (FIELD_EX32(ricm, RICM, SA)) {
        case PS2_MCH_SA_INIT:
            /* Each read answers for one more device on the channel. */
            if (s->sdevid < PS2_MCH_RDRAM_DEVICES) {
                s->sdevid++;
                ret = PS2_MCH_INIT_ACK;
            }
            break;
        case PS2_MCH_SA_CNFGA:
            ret = PS2_MCH_CNFGA;
            break;
        case PS2_MCH_SA_CNFGB:
            ret = PS2_MCH_CNFGB;
            break;
        case PS2_MCH_SA_DEVID:
            ret = FIELD_EX32(ricm, RICM, SDEV);
            break;
        default:
            break;
        }
    }
    trace_ps2_mch_read(A_DRD, ret, s->sdevid);
    return ret;
}

static const RegisterAccessInfo ps2_mch_regs_info[] = {
    {
        .name = "RICM",
        .addr = A_RICM,
        .pre_write = ps2_mch_ricm_pre_write,
        .post_read = ps2_mch_ricm_post_read,
    }, {
        .name = "DRD",
        .addr = A_DRD,
        .pre_write = ps2_mch_drd_pre_write,
        .post_read = ps2_mch_drd_post_read,
    },
};

static const MemoryRegionOps ps2_mch_ops = {
    .read = register_read_memory,
    .write = register_write_memory,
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

static void ps2_mch_reset_hold(Object *obj, ResetType type)
{
    PS2MCHState *s = PS2_MCH(obj);

    for (int i = 0; i < PS2_MCH_R_MAX; i++) {
        register_reset(&s->regs_info[i]);
    }
    s->sdevid = 0;
    trace_ps2_mch_reset();
}

static void ps2_mch_init(Object *obj)
{
    PS2MCHState *s = PS2_MCH(obj);
    RegisterInfoArray *reg_array;

    reg_array = register_init_block32(DEVICE(obj), ps2_mch_regs_info,
                                      ARRAY_SIZE(ps2_mch_regs_info),
                                      s->regs_info, s->regs, &ps2_mch_ops,
                                      false, PS2_MCH_SIZE);
    sysbus_init_mmio(SYS_BUS_DEVICE(obj), &reg_array->mem);
}

static int ps2_mch_post_load(void *opaque, int version_id)
{
    PS2MCHState *s = opaque;

    return s->sdevid > PS2_MCH_RDRAM_DEVICES ? -EINVAL : 0;
}

static const VMStateDescription vmstate_ps2_mch = {
    .name = TYPE_PS2_MCH,
    .version_id = 1,
    .minimum_version_id = 1,
    .post_load = ps2_mch_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(regs[R_RICM], PS2MCHState),
        VMSTATE_UINT32(regs[R_DRD], PS2MCHState),
        VMSTATE_UINT32(sdevid, PS2MCHState),
        VMSTATE_END_OF_LIST()
    },
};

static void ps2_mch_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    ResettableClass *rc = RESETTABLE_CLASS(klass);

    dc->desc = "PlayStation 2 EE memory controller serial interface";
    rc->phases.hold = ps2_mch_reset_hold;
    dc->vmsd = &vmstate_ps2_mch;
}

static const TypeInfo ps2_mch_types[] = {
    {
        .name = TYPE_PS2_MCH,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(PS2MCHState),
        .instance_init = ps2_mch_init,
        .class_init = ps2_mch_class_init,
    },
};

DEFINE_TYPES(ps2_mch_types)
