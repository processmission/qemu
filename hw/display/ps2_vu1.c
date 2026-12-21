/*
 * Sony PlayStation 2 vector unit 1 (VU1) and its interface (VIF1)
 *
 * MMIO regions:
 *   0: VIF1 registers (0x10003c00)
 *   1: VIF1 FIFO      (0x10005000)
 *   2: VU1 micro RAM  (0x11008000)
 *   3: VU1 data RAM   (0x1100c000)
 *
 * Copyright (c) 2026 Process Mission
 * Copyright (c) 2026 Mig Yang <temashking@foxmail.com>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "qemu/units.h"
#include "hw/display/ps2_vu1.h"
#include "hw/core/qdev-properties.h"
#include "hw/core/resettable.h"
#include "migration/vmstate.h"
#include "qapi/error.h"
#include "qemu/log.h"
#include "trace.h"

#define VU1_DATA_QWORDS         (PS2_VU1_MEM_SIZE / 16)
#define VU1_MICRO_PAIRS         (PS2_VU1_MEM_SIZE / 8)

static const uint8_t *vu1_data_qword(PS2VU1State *s, uint32_t addr)
{
    return s->vu.data + (addr % VU1_DATA_QWORDS) * 16;
}

/* The GIF tag at a VU1 data address and the qwords of data after it */
static uint32_t vu1_gif_tag(PS2VU1State *s, uint32_t addr, bool *eop)
{
    const uint8_t *tag = vu1_data_qword(s, addr);
    uint32_t w0 = ldl_le_p(tag);
    uint32_t w1 = ldl_le_p(tag + 4);
    uint32_t nloop = extract32(w0, 0, 15);
    uint32_t nreg = extract32(w1, 28, 4) ?: 16;

    *eop = extract32(w0, 15, 1);
    switch (extract32(w1, 26, 2)) {
    case 0:
        return nloop * nreg;
    case 1:
        return DIV_ROUND_UP(nloop * nreg, 2);
    default:
        return nloop;
    }
}

/*
 * Send the GIF packets at a VU1 data address up to EOP to the GS at once
 * (PATH1), wrapping at the end of VU1 data memory.  Packets that would
 * take all of the memory can only wrap onto themselves; they are not sent
 * at all, as PCSX2 does for the BIOS.
 */
static void vu1_xgkick(void *opaque, uint32_t addr)
{
    PS2VU1State *s = opaque;
    uint32_t total = 0;
    bool eop = false;

    addr %= VU1_DATA_QWORDS;
    while (!eop) {
        total += 1 + vu1_gif_tag(s, addr + total, &eop);
        if (total >= VU1_DATA_QWORDS) {
            qemu_log_mask(LOG_GUEST_ERROR, "%s: GIF packets at 0x%x take "
                          "all of VU1 memory\n", __func__, addr);
            trace_ps2_vu1_xgkick(addr, 0);
            return;
        }
    }
    trace_ps2_vu1_xgkick(addr, total);
    for (uint32_t n = 0; n < total; n++) {
        ps2_gs_gif_write(s->gs, PS2_GIF_PATH1, vu1_data_qword(s, addr + n), 16);
    }
}

static uint32_t vu1_top(void *opaque)
{
    PS2VU1State *s = opaque;

    return ps2_vif_reg(&s->vif, PS2_VIF_TOP);
}

static uint32_t vu1_itop(void *opaque)
{
    PS2VU1State *s = opaque;

    return ps2_vif_reg(&s->vif, PS2_VIF_ITOP);
}

static const PS2VUOps vu1_ops = {
    .xgkick = vu1_xgkick,
    .top = vu1_top,
    .itop = vu1_itop,
};

/* DIRECT and DIRECTHL: VIF1 data for the GS (PATH2) */
static void vu1_direct(void *opaque, const uint8_t *buf, uint32_t len)
{
    PS2VU1State *s = opaque;

    ps2_gs_gif_write(s->gs, PS2_GIF_PATH2, buf, len);
}

static void vu1_mskpath3(void *opaque, bool mask)
{
    PS2VU1State *s = opaque;

    ps2_gs_set_mskpath3(s->gs, mask);
}

static void vif1_dma_sink(void *opaque, const uint8_t *buf, uint32_t len)
{
    PS2VU1State *s = opaque;

    ps2_vif_write(&s->vif, buf, len);
}

/* DMAC channel 1 to memory: read the GS local to host transfer. */
static void vif1_dma_start(void *opaque)
{
    PS2VU1State *s = opaque;

    if (!(ps2_vif_reg(&s->vif, PS2_VIF_STAT) & PS2_VIF_STAT_FDR)) {
        qemu_log_mask(LOG_GUEST_ERROR, "%s: VIF1->RAM DMA with STAT.FDR=0\n",
                      __func__);
    }
    if (!ps2_dmac_channel_qwc(s->dmac, PS2_DMAC_VIF1)) {
        ps2_dmac_channel_done(s->dmac, PS2_DMAC_VIF1);
        return;
    }
    while (ps2_dmac_channel_active(s->dmac, PS2_DMAC_VIF1) &&
           ps2_dmac_channel_qwc(s->dmac, PS2_DMAC_VIF1)) {
        uint8_t raw[16];
        uint32_t qw[4];

        ps2_gs_read_local(s->gs, raw, sizeof(raw));
        for (int i = 0; i < 4; i++) {
            qw[i] = ldl_le_p(raw + i * 4);
        }
        if (!ps2_dmac_receive(s->dmac, PS2_DMAC_VIF1, qw)) {
            break;
        }
    }
}

static const PS2DMACChannelOps vif1_dma_ops = {
    .sink = vif1_dma_sink,
    .start = vif1_dma_start,
};

static void ps2_vu1_reset_hold(Object *obj, ResetType type)
{
    PS2VU1State *s = PS2_VU1(obj);

    ps2_vif_reset(&s->vif);
    ps2_vu_reset(&s->vu);
}

static void ps2_vu1_init(Object *obj)
{
    PS2VU1State *s = PS2_VU1(obj);
    SysBusDevice *sbd = SYS_BUS_DEVICE(obj);

    s->vu.name = TYPE_PS2_VU1;
    s->vu.micro_pairs = VU1_MICRO_PAIRS;
    s->vu.data_qwords = VU1_DATA_QWORDS;
    s->vu.efu = true;
    s->vu.ops = &vu1_ops;
    s->vu.opaque = s;

    ps2_vif_init(&s->vif, obj, "ps2.vif1", true, &s->vu);
    s->vif.direct = vu1_direct;
    s->vif.mskpath3 = vu1_mskpath3;
    s->vif.opaque = s;
    /* MMIO slots 0 and 1 (VIF1); slots 2 and 3 are registered in realize(). */
    sysbus_init_mmio(sbd, &s->vif.iomem);
    sysbus_init_mmio(sbd, &s->vif.fifo_iomem);
    sysbus_init_irq(sbd, &s->vif.irq);
}

static void ps2_vu1_realize(DeviceState *dev, Error **errp)
{
    PS2VU1State *s = PS2_VU1(dev);

    if (!s->dmac || !s->gs) {
        error_setg(errp, "%s: the dmac and gs links must be set",
                   TYPE_PS2_VU1);
        return;
    }
    if (!memory_region_init_ram(&s->micro, OBJECT(dev), "ps2.vu1-micro",
                                PS2_VU1_MEM_SIZE, errp) ||
        !memory_region_init_ram(&s->data, OBJECT(dev), "ps2.vu1-data",
                                PS2_VU1_MEM_SIZE, errp)) {
        return;
    }
    /* MMIO slots 2 and 3 (VU1 micro and data RAM). */
    sysbus_init_mmio(SYS_BUS_DEVICE(dev), &s->micro);
    sysbus_init_mmio(SYS_BUS_DEVICE(dev), &s->data);
    s->vu.micro = memory_region_get_ram_ptr(&s->micro);
    s->vu.micro_mr = &s->micro;
    s->vu.data = memory_region_get_ram_ptr(&s->data);
    s->vu.data_mr = &s->data;
    ps2_dmac_set_channel_ops(s->dmac, PS2_DMAC_VIF1, &vif1_dma_ops, s);
}

static const Property ps2_vu1_properties[] = {
    DEFINE_PROP_LINK("dmac", PS2VU1State, dmac, TYPE_PS2_DMAC,
                     PS2DMACState *),
    DEFINE_PROP_LINK("gs", PS2VU1State, gs, TYPE_PS2_GS, PS2GSState *),
};

static int ps2_vu1_post_load(void *opaque, int version_id)
{
    PS2VU1State *s = opaque;

    if (s->vu.tpc >= VU1_MICRO_PAIRS || s->vu.q_wait || s->vu.p_wait) {
        return -EINVAL;
    }
    return ps2_vif_post_load(&s->vif);
}

static const VMStateDescription vmstate_ps2_vu1 = {
    .name = TYPE_PS2_VU1,
    .version_id = 1,
    .minimum_version_id = 1,
    .post_load = ps2_vu1_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_STRUCT(vif, PS2VU1State, 1, vmstate_ps2_vif, PS2VIF),
        VMSTATE_STRUCT(vu, PS2VU1State, 1, vmstate_ps2_vu, PS2VU),
        VMSTATE_END_OF_LIST()
    },
};

static void ps2_vu1_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    ResettableClass *rc = RESETTABLE_CLASS(klass);

    dc->desc = "PlayStation 2 vector unit 1 and VIF1";
    rc->phases.hold = ps2_vu1_reset_hold;
    dc->realize = ps2_vu1_realize;
    dc->vmsd = &vmstate_ps2_vu1;
    device_class_set_props(dc, ps2_vu1_properties);
    set_bit(DEVICE_CATEGORY_DISPLAY, dc->categories);
}

static const TypeInfo ps2_vu1_types[] = {
    {
        .name = TYPE_PS2_VU1,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(PS2VU1State),
        .instance_init = ps2_vu1_init,
        .class_init = ps2_vu1_class_init,
    },
};

DEFINE_TYPES(ps2_vu1_types);
