/*
 * Sony PlayStation 2 I/O processor interrupt controller
 *
 * Copyright (c) 2026 Process Mission
 * Copyright (c) 2026 Mig Yang <temashking@foxmail.com>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "hw/intc/ps2_iop_intc.h"
#include "hw/core/irq.h"
#include "hw/core/register.h"
#include "hw/core/resettable.h"
#include "migration/vmstate.h"
#include "qemu/bitops.h"
#include "qemu/log.h"
#include "qemu/module.h"
#include "trace.h"

REG32(STAT, PS2_IOP_INTC_STAT)
REG32(MASK, PS2_IOP_INTC_MASK)
REG32(CTRL, PS2_IOP_INTC_CTRL)
    FIELD(CTRL, ENABLE, 0, 1)

#define PS2_IOP_INTC_LINES  MAKE_64BIT_MASK(0, PS2_IOP_INTC_NUM_IRQS)

static void ps2_iop_intc_update(PS2IOPINTCState *s)
{
    int level = FIELD_EX32(s->regs[R_CTRL], CTRL, ENABLE) &&
                (s->regs[R_STAT] & s->regs[R_MASK]);

    trace_ps2_iop_intc_update(s->regs[R_STAT], s->regs[R_MASK],
                              s->regs[R_CTRL], level);
    qemu_set_irq(s->irq, level);
}

/*
 * I_STAT latches the rising edge of each line.  Note that level-driven
 * sources (such as OHCI) must drop and re-assert their line to re-latch
 * after software clears I_STAT.
 */
static void ps2_iop_intc_set_irq(void *opaque, int n, int level)
{
    PS2IOPINTCState *s = opaque;
    uint32_t bit;

    assert(n >= 0 && n < PS2_IOP_INTC_NUM_IRQS);
    bit = 1u << n;
    if (level && !(s->level & bit)) {
        s->regs[R_STAT] |= bit;
    }
    if (level) {
        s->level |= bit;
    } else {
        s->level &= ~bit;
    }
    ps2_iop_intc_update(s);
}

static uint64_t ps2_iop_intc_stat_pre_write(RegisterInfo *reg, uint64_t val)
{
    PS2IOPINTCState *s = PS2_IOP_INTC(reg->opaque);

    /* Writing 0 acknowledges a line; untouched lanes keep old bits. */
    return s->regs[R_STAT] & val;
}

static void ps2_iop_intc_reg_post_write(RegisterInfo *reg, uint64_t val)
{
    PS2IOPINTCState *s = PS2_IOP_INTC(reg->opaque);

    ps2_iop_intc_update(s);
}

static uint64_t ps2_iop_intc_ctrl_post_read(RegisterInfo *reg, uint64_t val)
{
    PS2IOPINTCState *s = PS2_IOP_INTC(reg->opaque);

    /* CTRL has .cor set, so register_read() has already cleared it. */
    ps2_iop_intc_update(s);
    return val;
}

static const RegisterAccessInfo ps2_iop_intc_regs_info[] = {
    {
        .name = "STAT",
        .addr = A_STAT,
        .ro = ~PS2_IOP_INTC_LINES,
        .pre_write = ps2_iop_intc_stat_pre_write,
        .post_write = ps2_iop_intc_reg_post_write,
    }, {
        .name = "MASK",
        .addr = A_MASK,
        .ro = ~PS2_IOP_INTC_LINES,
        .post_write = ps2_iop_intc_reg_post_write,
    }, {
        .name = "CTRL",
        .addr = A_CTRL,
        .ro = ~R_CTRL_ENABLE_MASK,
        .cor = R_CTRL_ENABLE_MASK,
        .post_read = ps2_iop_intc_ctrl_post_read,
        .post_write = ps2_iop_intc_reg_post_write,
    },
};

static MemTxResult ps2_iop_intc_read(void *opaque, hwaddr addr, uint64_t *data,
                                     unsigned int size, MemTxAttrs attrs)
{
    RegisterInfoArray *reg_array = opaque;
    PS2IOPINTCState *s = PS2_IOP_INTC(reg_array->r[0]->opaque);
    unsigned int idx = addr / 4;
    unsigned int shift = (addr & 3) * 8;
    uint32_t value;

    if (idx >= PS2_IOP_INTC_R_MAX || !s->regs_info[idx].access) {
        qemu_log_mask(LOG_GUEST_ERROR, "%s: bad offset 0x%" HWADDR_PRIx "\n",
                      __func__, addr);
        *data = 0;
        return MEMTX_OK;
    }

    if (attrs.debug) {
        /* Skip I_CTRL clear-on-read side effect for debugger/monitor reads. */
        value = s->regs[idx];
    } else {
        /*
         * Any read within the I_CTRL word (including narrow reads of its
         * upper bytes, matching PCSX2) clears I_CTRL via .cor.
         */
        value = register_read(&s->regs_info[idx], UINT32_MAX,
                              reg_array->prefix, reg_array->debug);
    }

    value = extract32(value, shift, size * 8);
    trace_ps2_iop_intc_read(addr, size, value);
    *data = value;
    return MEMTX_OK;
}

static void ps2_iop_intc_write(void *opaque, hwaddr addr, uint64_t value,
                               unsigned int size)
{
    RegisterInfoArray *reg_array = opaque;
    PS2IOPINTCState *s = PS2_IOP_INTC(reg_array->r[0]->opaque);
    unsigned int idx = addr / 4;
    unsigned int shift = (addr & 3) * 8;
    uint32_t we = MAKE_64BIT_MASK(shift, size * 8);

    trace_ps2_iop_intc_write(addr, size, value);
    if (idx >= PS2_IOP_INTC_R_MAX || !s->regs_info[idx].access) {
        qemu_log_mask(LOG_GUEST_ERROR, "%s: bad offset 0x%" HWADDR_PRIx "\n",
                      __func__, addr);
        return;
    }
    register_write(&s->regs_info[idx], value << shift, we,
                   reg_array->prefix, reg_array->debug);
}

static const MemoryRegionOps ps2_iop_intc_ops = {
    .read_with_attrs = ps2_iop_intc_read,
    .write = ps2_iop_intc_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .impl = {
        .min_access_size = 1,
        .max_access_size = 4,
    },
    .valid = {
        .min_access_size = 1,
        .max_access_size = 4,
    },
};

static void ps2_iop_intc_reset_hold(Object *obj, ResetType type)
{
    PS2IOPINTCState *s = PS2_IOP_INTC(obj);

    for (int i = 0; i < PS2_IOP_INTC_R_MAX; i++) {
        register_reset(&s->regs_info[i]);
    }
    s->level = 0;
    ps2_iop_intc_update(s);
}

static int ps2_iop_intc_post_load(void *opaque, int version_id)
{
    PS2IOPINTCState *s = opaque;

    if (((s->regs[R_STAT] | s->regs[R_MASK] | s->level) &
         ~PS2_IOP_INTC_LINES) ||
        (s->regs[R_CTRL] & ~R_CTRL_ENABLE_MASK)) {
        return -EINVAL;
    }
    return 0;
}

static void ps2_iop_intc_init(Object *obj)
{
    PS2IOPINTCState *s = PS2_IOP_INTC(obj);
    RegisterInfoArray *reg_array;

    reg_array = register_init_block32(DEVICE(obj), ps2_iop_intc_regs_info,
                                      ARRAY_SIZE(ps2_iop_intc_regs_info),
                                      s->regs_info, s->regs, &ps2_iop_intc_ops,
                                      false, PS2_IOP_INTC_SIZE);
    sysbus_init_mmio(SYS_BUS_DEVICE(obj), &reg_array->mem);
    sysbus_init_irq(SYS_BUS_DEVICE(obj), &s->irq);
    qdev_init_gpio_in(DEVICE(obj), ps2_iop_intc_set_irq,
                      PS2_IOP_INTC_NUM_IRQS);
}

static const VMStateDescription vmstate_ps2_iop_intc = {
    .name = TYPE_PS2_IOP_INTC,
    .version_id = 1,
    .minimum_version_id = 1,
    .post_load = ps2_iop_intc_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_ARRAY(regs, PS2IOPINTCState, PS2_IOP_INTC_R_MAX),
        VMSTATE_UINT32(level, PS2IOPINTCState),
        VMSTATE_END_OF_LIST()
    },
};

static void ps2_iop_intc_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    ResettableClass *rc = RESETTABLE_CLASS(klass);

    dc->desc = "Sony PlayStation 2 IOP interrupt controller";
    rc->phases.hold = ps2_iop_intc_reset_hold;
    dc->vmsd = &vmstate_ps2_iop_intc;
}

static const TypeInfo ps2_iop_intc_types[] = {
    {
        .name = TYPE_PS2_IOP_INTC,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(PS2IOPINTCState),
        .instance_init = ps2_iop_intc_init,
        .class_init = ps2_iop_intc_class_init,
    },
};

DEFINE_TYPES(ps2_iop_intc_types);
