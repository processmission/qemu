/*
 * Sony PlayStation 2 Emotion Engine interrupt controller (INTC)
 *
 * The INTC latches events from 16 sources into INTC_STAT and forwards
 * the unmasked ones to the R5900 interrupt line IP2.  INTC_STAT is
 * write-1-to-clear and INTC_MASK is write-1-to-toggle.
 *
 * Copyright (c) 2026 Process Mission
 * Copyright (c) 2026 Mig Yang <temashking@foxmail.com>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "hw/intc/ps2_intc.h"
#include "hw/core/irq.h"
#include "hw/core/register.h"
#include "hw/core/resettable.h"
#include "migration/vmstate.h"
#include "qemu/module.h"
#include "trace.h"

REG32(STAT, PS2_INTC_STAT)
REG32(MASK, PS2_INTC_MASK)

#define PS2_INTC_IRQ_MASK   ((1u << PS2_INTC_NUM_IRQS) - 1)

static void ps2_intc_update(PS2INTCState *s)
{
    qemu_set_irq(s->irq, (s->regs[R_STAT] & s->regs[R_MASK]) != 0);
}

/* Sources are latched on their rising edge, so devices may pulse them. */
static void ps2_intc_set_irq(void *opaque, int n, int level)
{
    PS2INTCState *s = opaque;
    uint32_t bit;

    assert(n >= 0 && n < PS2_INTC_NUM_IRQS);
    bit = 1u << n;

    if (level && !(s->level & bit)) {
        s->regs[R_STAT] |= bit;
    }
    if (level) {
        s->level |= bit;
    } else {
        s->level &= ~bit;
    }
    trace_ps2_intc_set_irq(n, level, s->regs[R_STAT], s->regs[R_MASK]);
    ps2_intc_update(s);
}

static uint64_t ps2_intc_mask_pre_write(RegisterInfo *reg, uint64_t val)
{
    PS2INTCState *s = PS2_INTC(reg->opaque);

    /* INTC_MASK is write-1-to-toggle. */
    return s->regs[R_MASK] ^ (val & PS2_INTC_IRQ_MASK);
}

static void ps2_intc_reg_post_write(RegisterInfo *reg, uint64_t val)
{
    PS2INTCState *s = PS2_INTC(reg->opaque);

    if (!device_is_in_reset(DEVICE(s))) {
        trace_ps2_intc_write(reg->access->addr, val,
                             s->regs[R_STAT], s->regs[R_MASK]);
    }
    ps2_intc_update(s);
}

static const RegisterAccessInfo ps2_intc_regs_info[] = {
    {
        .name = "STAT",
        .addr = A_STAT,
        .w1c = PS2_INTC_IRQ_MASK,
        .ro = ~PS2_INTC_IRQ_MASK,
        .post_write = ps2_intc_reg_post_write,
    }, {
        .name = "MASK",
        .addr = A_MASK,
        .pre_write = ps2_intc_mask_pre_write,
        .post_write = ps2_intc_reg_post_write,
    },
};

static const MemoryRegionOps ps2_intc_ops = {
    .read = register_read_memory,
    .write = register_write_memory,
    .endianness = DEVICE_LITTLE_ENDIAN,
    /* Narrow writes are not modelled; only 32-bit accesses are accepted. */
    .impl = {
        .min_access_size = 4,
        .max_access_size = 4,
    },
    .valid = {
        .min_access_size = 4,
        .max_access_size = 4,
    },
};

static void ps2_intc_reset_hold(Object *obj, ResetType type)
{
    PS2INTCState *s = PS2_INTC(obj);

    for (int i = 0; i < PS2_INTC_R_MAX; i++) {
        register_reset(&s->regs_info[i]);
    }
    /* Clear latched line levels so a post-reset edge is never swallowed. */
    s->level = 0;
    ps2_intc_update(s);
}

static void ps2_intc_init(Object *obj)
{
    PS2INTCState *s = PS2_INTC(obj);
    RegisterInfoArray *reg_array;

    reg_array = register_init_block32(DEVICE(obj), ps2_intc_regs_info,
                                      ARRAY_SIZE(ps2_intc_regs_info),
                                      s->regs_info, s->regs, &ps2_intc_ops,
                                      false, PS2_INTC_SIZE);
    sysbus_init_mmio(SYS_BUS_DEVICE(obj), &reg_array->mem);
    sysbus_init_irq(SYS_BUS_DEVICE(obj), &s->irq);
    qdev_init_gpio_in(DEVICE(obj), ps2_intc_set_irq, PS2_INTC_NUM_IRQS);
}

static int ps2_intc_post_load(void *opaque, int version_id)
{
    PS2INTCState *s = opaque;

    if ((s->regs[R_STAT] | s->regs[R_MASK] | s->level) & ~PS2_INTC_IRQ_MASK) {
        return -EINVAL;
    }
    ps2_intc_update(s);
    return 0;
}

static const VMStateDescription vmstate_ps2_intc = {
    .name = TYPE_PS2_INTC,
    .version_id = 1,
    .minimum_version_id = 1,
    .post_load = ps2_intc_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_ARRAY(regs, PS2INTCState, PS2_INTC_R_MAX),
        VMSTATE_UINT32(level, PS2INTCState),
        VMSTATE_END_OF_LIST()
    },
};

static void ps2_intc_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    ResettableClass *rc = RESETTABLE_CLASS(klass);

    dc->desc = "PlayStation 2 EE interrupt controller";
    rc->phases.hold = ps2_intc_reset_hold;
    dc->vmsd = &vmstate_ps2_intc;
}

static const TypeInfo ps2_intc_types[] = {
    {
        .name = TYPE_PS2_INTC,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(PS2INTCState),
        .instance_init = ps2_intc_init,
        .class_init = ps2_intc_class_init,
    },
};

DEFINE_TYPES(ps2_intc_types);
