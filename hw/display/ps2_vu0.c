/*
 * Sony PlayStation 2 vector unit 0 (VU0) and its interface (VIF0)
 *
 * Copyright (c) 2026 Process Mission
 * Copyright (c) 2026 Mig Yang <temashking@foxmail.com>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "qemu/bitops.h"
#include "qemu/log.h"
#include "hw/display/ps2_vu0.h"
#include "hw/core/qdev-properties.h"
#include "hw/core/resettable.h"
#include "hw/mips/r5900_cop2.h"
#include "migration/vmstate.h"
#include "qapi/error.h"
#include "trace.h"

#define VU0_DATA_QWORDS         (PS2_VU0_MEM_SIZE / 16)
#define VU0_MICRO_PAIRS         (PS2_VU0_MEM_SIZE / 8)

/* FBRST keeps debug/trap enable bits; VU0/VU1 reset bits clear them. */
#define VU0_FBRST_MASK          0x0c0c
#define VU0_FBRST_RST0          (1u << 1)
#define VU0_FBRST_RST1          (1u << 9)

#define VU0_VCALLMS             0x38
#define VU0_VCALLMSR            0x39

static void ps2_vu0_read_vf(R5900Cop2 *c, unsigned int reg, uint32_t *v)
{
    PS2VU0State *s = PS2_VU0(c);

    memcpy(v, s->vu.vf[reg], sizeof(s->vu.vf[reg]));
}

static void ps2_vu0_write_vf(R5900Cop2 *c, unsigned int reg,
                             const uint32_t *v)
{
    PS2VU0State *s = PS2_VU0(c);

    if (reg) {
        memcpy(s->vu.vf[reg], v, sizeof(s->vu.vf[reg]));
    }
}

static uint32_t ps2_vu0_read_ctrl(R5900Cop2 *c, unsigned int reg)
{
    PS2VU0State *s = PS2_VU0(c);
    uint32_t v;

    switch (reg) {
    case PS2_VU_REG_R:
        v = s->vu.r & 0x7fffff;
        break;
    case PS2_VU_REG_CMSAR0:
        v = s->cmsar0;
        break;
    case PS2_VU_REG_FBRST:
        v = s->fbrst;
        break;
    case PS2_VU_REG_VPU_STAT:
    case PS2_VU_REG_CMSAR1:
        /* Both VUs are always idle. */
        v = 0;
        break;
    default:
        /* Register 23 (P) remains readable/writable, matching PCSX2 VU0.cpp. */
        v = ps2_vu_read_reg(&s->vu, reg);
        break;
    }
    trace_ps2_vu0_cfc2(reg, v);
    return v;
}

static void ps2_vu0_write_ctrl(R5900Cop2 *c, unsigned int reg, uint32_t v)
{
    PS2VU0State *s = PS2_VU0(c);

    trace_ps2_vu0_ctc2(reg, v);
    switch (reg) {
    case PS2_VU_REG_CMSAR0:
        s->cmsar0 = v & 0xffff;
        break;
    case PS2_VU_REG_FBRST:
        /* Matching PCSX2 VU0.cpp: reset bits clear the unit's debug bits. */
        s->fbrst = v & VU0_FBRST_MASK;
        if (v & VU0_FBRST_RST0) {
            s->fbrst &= ~0x000c;
        }
        if (v & VU0_FBRST_RST1) {
            s->fbrst &= ~0x0c00;
        }
        break;
    case PS2_VU_REG_CMSAR1:
        trace_ps2_vu0_start(1, v & 0xffff);
        ps2_vu_run(&s->vu1->vu, v & 0xffff);
        break;
    default:
        ps2_vu_write_ctrl_reg(&s->vu, reg, v);
        break;
    }
}

static void ps2_vu0_macro(R5900Cop2 *c, uint32_t insn)
{
    PS2VU0State *s = PS2_VU0(c);
    uint32_t pc;

    switch (extract32(insn, 0, 6)) {
    case VU0_VCALLMS:
        pc = extract32(insn, 6, 15);
        break;
    case VU0_VCALLMSR:
        pc = s->cmsar0;
        break;
    default:
        ps2_vu_macro(&s->vu, insn);
        return;
    }
    trace_ps2_vu0_start(0, pc);
    ps2_vu_run(&s->vu, pc);
}

/* XITOP reads the ITOP of VIF0; XTOP and XGKICK do nothing. */
static uint32_t vu0_itop(void *opaque)
{
    PS2VU0State *s = opaque;

    return ps2_vif_reg(&s->vif, PS2_VIF_ITOP);
}

static const PS2VUOps vu0_ops = {
    .itop = vu0_itop,
};

static void vif0_dma_sink(void *opaque, const uint8_t *buf, uint32_t len)
{
    PS2VU0State *s = opaque;

    ps2_vif_write(&s->vif, buf, len);
}

static const PS2DMACChannelOps vif0_dma_ops = {
    .sink = vif0_dma_sink,
};

static void ps2_vu0_reset_hold(Object *obj, ResetType type)
{
    PS2VU0State *s = PS2_VU0(obj);

    ps2_vif_reset(&s->vif);
    ps2_vu_reset(&s->vu);
    s->cmsar0 = 0;
    s->fbrst = 0;
}

static void ps2_vu0_init(Object *obj)
{
    PS2VU0State *s = PS2_VU0(obj);

    s->vu.name = TYPE_PS2_VU0;
    s->vu.micro_pairs = VU0_MICRO_PAIRS;
    s->vu.data_qwords = VU0_DATA_QWORDS;
    s->vu.ops = &vu0_ops;
    s->vu.opaque = s;
    ps2_vif_init(&s->vif, obj, "ps2.vif0", false, &s->vu);
}

static bool ps2_vu0_init_mem(PS2VU0State *s, MemoryRegion *window,
                             MemoryRegion *mem, MemoryRegion *mirror,
                             const char *name, Error **errp)
{
    Object *obj = OBJECT(s);
    g_autofree char *wname = g_strdup_printf("%s-window", name);

    if (!memory_region_init_ram(mem, obj, name, PS2_VU0_MEM_SIZE, errp)) {
        return false;
    }
    memory_region_init(window, obj, wname, PS2_VU0_WINDOW_SIZE);
    memory_region_add_subregion(window, 0, mem);
    for (int i = 0; i < PS2_VU0_MIRRORS - 1; i++) {
        g_autofree char *mname = g_strdup_printf("%s-mirror%d", name, i + 1);

        memory_region_init_alias(&mirror[i], obj, mname, mem, 0,
                                 PS2_VU0_MEM_SIZE);
        memory_region_add_subregion(window, (i + 1) * PS2_VU0_MEM_SIZE,
                                    &mirror[i]);
    }
    sysbus_init_mmio(SYS_BUS_DEVICE(s), window);
    return true;
}

static void ps2_vu0_realize(DeviceState *dev, Error **errp)
{
    PS2VU0State *s = PS2_VU0(dev);

    if (!s->vu1 || !DEVICE(s->vu1)->realized || !s->dmac) {
        error_setg(errp, "%s: the dmac link and a realized vu1 must be set",
                   TYPE_PS2_VU0);
        return;
    }
    if (!ps2_vu0_init_mem(s, &s->micro_window, &s->micro, s->micro_mirror,
                          "ps2.vu0-micro", errp) ||
        !ps2_vu0_init_mem(s, &s->data_window, &s->data, s->data_mirror,
                          "ps2.vu0-data", errp)) {
        return;
    }
    /* MMIO 0 and 1 are the windows; 2 and 3 the VIF0 registers and FIFO. */
    sysbus_init_mmio(SYS_BUS_DEVICE(s), &s->vif.iomem);
    sysbus_init_mmio(SYS_BUS_DEVICE(s), &s->vif.fifo_iomem);
    sysbus_init_irq(SYS_BUS_DEVICE(s), &s->vif.irq);
    s->vu.micro = memory_region_get_ram_ptr(&s->micro);
    s->vu.micro_mr = &s->micro;
    s->vu.data = memory_region_get_ram_ptr(&s->data);
    s->vu.data_mr = &s->data;
    s->vu.vu1 = &s->vu1->vu;
    ps2_dmac_set_channel_ops(s->dmac, PS2_DMAC_VIF0, &vif0_dma_ops, s);
}

static const Property ps2_vu0_properties[] = {
    DEFINE_PROP_LINK("vu1", PS2VU0State, vu1, TYPE_PS2_VU1, PS2VU1State *),
    DEFINE_PROP_LINK("dmac", PS2VU0State, dmac, TYPE_PS2_DMAC,
                     PS2DMACState *),
};

static int ps2_vu0_post_load(void *opaque, int version_id)
{
    PS2VU0State *s = opaque;

    if (s->vu.tpc >= VU0_MICRO_PAIRS || s->vu.q_wait || s->vu.p_wait) {
        return -EINVAL;
    }
    return ps2_vif_post_load(&s->vif);
}

static const VMStateDescription vmstate_ps2_vu0 = {
    .name = TYPE_PS2_VU0,
    .version_id = 1,
    .minimum_version_id = 1,
    .post_load = ps2_vu0_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_STRUCT(vif, PS2VU0State, 1, vmstate_ps2_vif, PS2VIF),
        VMSTATE_STRUCT(vu, PS2VU0State, 1, vmstate_ps2_vu, PS2VU),
        VMSTATE_UINT32(cmsar0, PS2VU0State),
        VMSTATE_UINT32(fbrst, PS2VU0State),
        VMSTATE_END_OF_LIST()
    },
};

static void ps2_vu0_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    ResettableClass *rc = RESETTABLE_CLASS(klass);
    R5900Cop2Class *cc = R5900_COP2_CLASS(klass);

    dc->desc = "PlayStation 2 vector unit 0 and VIF0";
    rc->phases.hold = ps2_vu0_reset_hold;
    dc->realize = ps2_vu0_realize;
    dc->vmsd = &vmstate_ps2_vu0;
    device_class_set_props(dc, ps2_vu0_properties);
    set_bit(DEVICE_CATEGORY_DISPLAY, dc->categories);
    cc->read_vf = ps2_vu0_read_vf;
    cc->write_vf = ps2_vu0_write_vf;
    cc->read_ctrl = ps2_vu0_read_ctrl;
    cc->write_ctrl = ps2_vu0_write_ctrl;
    cc->macro = ps2_vu0_macro;
}

static const TypeInfo ps2_vu0_types[] = {
    {
        .name = TYPE_PS2_VU0,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(PS2VU0State),
        .instance_init = ps2_vu0_init,
        .class_init = ps2_vu0_class_init,
        .interfaces = (const InterfaceInfo[]) {
            { TYPE_R5900_COP2 },
            { }
        },
    },
};

DEFINE_TYPES(ps2_vu0_types);
