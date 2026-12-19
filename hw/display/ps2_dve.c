/*
 * Sony PlayStation 2 DVE (video encoder) serial port
 *
 * Copyright (c) 2026 Process Mission
 * Copyright (c) 2026 Mig Yang <temashking@foxmail.com>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "hw/display/ps2_dve.h"

#include "hw/core/register.h"
#include "migration/vmstate.h"
#include "qemu/log.h"
#include "qemu/module.h"
#include "trace.h"

REG16(CMD, 0x00)
    FIELD(CMD, COUNT, 0, 4)
    FIELD(CMD, START, 7, 1)
REG16(ADDR, 0x02)
REG16(UNK04, 0x04)
REG16(STAT, 0x06)
    FIELD(STAT, NACK, 0, 1)
    FIELD(STAT, DONE, 1, 1)
REG16(UNK08, 0x08)
REG16(POWER, 0x0a)
    FIELD(POWER, ON, 0, 1)
REG16(DATA0, 0x10)
REG16(DATA1, 0x12)

#define PS2_DVE_SIZE            0x20
#define PS2_DVE_R_MAX           (PS2_DVE_SIZE / sizeof(uint16_t))

/* Bus address bytes of the DVE: 7-bit address 0x21 with the R/W bit. */
#define PS2_DVE_ADDR_WRITE      0x42
#define PS2_DVE_ADDR_READ       0x43

#define PS2_DVE_NUM_REGS        256

struct PS2DVEState {
    SysBusDevice parent_obj;

    uint16_t regs[PS2_DVE_R_MAX];
    RegisterInfo regs_info[PS2_DVE_R_MAX];
    /* The register file of the DVE chip behind the port */
    uint8_t index;
    uint8_t dve_regs[PS2_DVE_NUM_REGS];
};

static void ps2_dve_xfer(PS2DVEState *s, unsigned count)
{
    uint16_t addr = s->regs[R_ADDR];
    bool nack = false;

    if (!FIELD_EX16(s->regs[R_POWER], POWER, ON) ||
        (addr != PS2_DVE_ADDR_WRITE && addr != PS2_DVE_ADDR_READ)) {
        nack = true;
    } else if (addr == PS2_DVE_ADDR_WRITE && (count == 1 || count == 2)) {
        /* The first byte written selects the DVE register. */
        s->index = s->regs[R_DATA0];
        if (count == 2) {
            s->dve_regs[s->index] = s->regs[R_DATA1];
        }
    } else if (addr == PS2_DVE_ADDR_READ && count == 1) {
        s->regs[R_DATA0] = s->dve_regs[s->index];
    } else {
        qemu_log_mask(LOG_UNIMP, "%s: %u-byte transfer with address 0x%02x\n",
                      __func__, count, addr);
    }

    s->regs[R_STAT] = FIELD_DP16(s->regs[R_STAT], STAT, DONE, 1);
    if (nack) {
        s->regs[R_STAT] = FIELD_DP16(s->regs[R_STAT], STAT, NACK, 1);
    }
    trace_ps2_dve_xfer(addr, count, s->index, s->regs[R_DATA0],
                       s->regs[R_STAT]);
}

static void ps2_dve_cmd_post_write(RegisterInfo *reg, uint64_t val)
{
    PS2DVEState *s = PS2_DVE(reg->opaque);

    if (FIELD_EX16(val, CMD, START)) {
        ps2_dve_xfer(s, FIELD_EX16(val, CMD, COUNT));
    }
}

static uint64_t ps2_dve_stat_pre_write(RegisterInfo *reg, uint64_t val)
{
    PS2DVEState *s = PS2_DVE(reg->opaque);

    /* Any write clears NACK and DONE. */
    return s->regs[R_STAT] & ~(R_STAT_NACK_MASK | R_STAT_DONE_MASK);
}

#define PS2_DVE_DATA(n) \
    { .name = "DATA" #n, .addr = A_DATA0 + 2 * (n) }

static const RegisterAccessInfo ps2_dve_regs_info[] = {
    {
        .name = "CMD",
        .addr = A_CMD,
        .post_write = ps2_dve_cmd_post_write,
    }, {
        .name = "ADDR",
        .addr = A_ADDR,
    }, {
        .name = "UNK04",
        .addr = A_UNK04,
        .unimp = 0xffff,
    }, {
        .name = "STAT",
        .addr = A_STAT,
        .pre_write = ps2_dve_stat_pre_write,
    }, {
        .name = "UNK08",
        .addr = A_UNK08,
        .unimp = 0xffff,
    }, {
        .name = "POWER",
        .addr = A_POWER,
        .reset = R_POWER_ON_MASK,
    },
    PS2_DVE_DATA(0), PS2_DVE_DATA(1), PS2_DVE_DATA(2), PS2_DVE_DATA(3),
    PS2_DVE_DATA(4), PS2_DVE_DATA(5), PS2_DVE_DATA(6), PS2_DVE_DATA(7),
};

static uint64_t ps2_dve_read(void *opaque, hwaddr addr, unsigned size)
{
    uint64_t val = register_read_memory(opaque, addr, size);

    trace_ps2_dve_read(addr, val);
    return val;
}

static void ps2_dve_write(void *opaque, hwaddr addr, uint64_t val,
                          unsigned size)
{
    trace_ps2_dve_write(addr, val);
    register_write_memory(opaque, addr, val, size);
}

static const MemoryRegionOps ps2_dve_ops = {
    .read = ps2_dve_read,
    .write = ps2_dve_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .impl = {
        .min_access_size = 2,
        .max_access_size = 2,
    },
    .valid = {
        .min_access_size = 2,
        .max_access_size = 2,
    },
};

static void ps2_dve_reset_hold(Object *obj, ResetType type)
{
    PS2DVEState *s = PS2_DVE(obj);

    for (int i = 0; i < PS2_DVE_R_MAX; i++) {
        register_reset(&s->regs_info[i]);
    }
    s->index = 0;
    memset(s->dve_regs, 0, sizeof(s->dve_regs));
    trace_ps2_dve_reset();
}

static void ps2_dve_init(Object *obj)
{
    PS2DVEState *s = PS2_DVE(obj);
    RegisterInfoArray *reg_array;

    reg_array = register_init_block16(DEVICE(obj), ps2_dve_regs_info,
                                      ARRAY_SIZE(ps2_dve_regs_info),
                                      s->regs_info, s->regs, &ps2_dve_ops,
                                      false, PS2_DVE_SIZE);
    sysbus_init_mmio(SYS_BUS_DEVICE(obj), &reg_array->mem);
}

static const VMStateDescription vmstate_ps2_dve = {
    .name = TYPE_PS2_DVE,
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT16_ARRAY(regs, PS2DVEState, PS2_DVE_R_MAX),
        VMSTATE_UINT8(index, PS2DVEState),
        VMSTATE_UINT8_ARRAY(dve_regs, PS2DVEState, PS2_DVE_NUM_REGS),
        VMSTATE_END_OF_LIST()
    },
};

static void ps2_dve_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    ResettableClass *rc = RESETTABLE_CLASS(klass);

    dc->desc = "PlayStation 2 DVE video encoder port";
    rc->phases.hold = ps2_dve_reset_hold;
    dc->vmsd = &vmstate_ps2_dve;
}

static const TypeInfo ps2_dve_types[] = {
    {
        .name = TYPE_PS2_DVE,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(PS2DVEState),
        .instance_init = ps2_dve_init,
        .class_init = ps2_dve_class_init,
    },
};

DEFINE_TYPES(ps2_dve_types)
