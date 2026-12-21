/*
 * Sony PlayStation 2 Emotion Engine
 *
 * Copyright (c) 2026 Process Mission
 * Copyright (c) 2026 Mig Yang <temashking@foxmail.com>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "qemu/units.h"
#include "qapi/error.h"
#include "hw/core/clock.h"
#include "hw/core/qdev-clock.h"
#include "hw/core/qdev-properties.h"
#include "hw/mips/mips.h"
#include "hw/mips/ps2_ee.h"
#include "hw/misc/ps2_mch.h"
#include "hw/misc/unimp.h"
#include "system/reset.h"

#define PS2_EE_TIMER_BASE       0x10000000
#define PS2_EE_GIF_BASE         0x10003000
#define PS2_EE_VIF0_BASE        0x10003800
#define PS2_EE_VIF1_BASE        0x10003c00
#define PS2_EE_VIF0_FIFO_BASE   0x10004000
#define PS2_EE_VIF1_FIFO_BASE   0x10005000
#define PS2_EE_GIF_FIFO_BASE    0x10006000
#define PS2_EE_DMAC_BASE        0x10008000
#define PS2_EE_INTC_BASE        0x1000f000
#define PS2_EE_SIO_BASE         0x1000f100
#define PS2_EE_MCH_BASE         0x1000f430
#define PS2_EE_DMAC_ENABLE_BASE 0x1000f500
#define PS2_EE_VU0_MICRO_BASE   0x11000000
#define PS2_EE_VU0_DATA_BASE    0x11004000
#define PS2_EE_VU1_MICRO_BASE   0x11008000
#define PS2_EE_VU1_DATA_BASE    0x1100c000

#define PS2_EE_UNIMPLEMENTED(name, base, size) \
    { "unimpl-" name, "ps2." name, base, size, -1000 }

static const UnimplementedDeviceConfig ps2_ee_unimpl_devices[] = {
    PS2_EE_UNIMPLEMENTED("ipu", 0x10002000, 0x1000),
    PS2_EE_UNIMPLEMENTED("ipu-fifo", 0x10007000, 0x1000),
    PS2_EE_UNIMPLEMENTED("dmac-ctrl", 0x1000e000, 0x1000),
    /* The rest of the INTC, SIO, SIF, MCH and DMAC page */
    PS2_EE_UNIMPLEMENTED("ee-sysregs", 0x1000f000, 0x1000),
    { }
};

static void ps2_ee_map(PS2EEState *s, SysBusDevice *sbd, int n, hwaddr base)
{
    memory_region_add_subregion(s->memory, base,
                                sysbus_mmio_get_region(sbd, n));
}

static void ps2_ee_init(Object *obj)
{
    PS2EEState *s = PS2_EE(obj);

    s->cpuclk = clock_new(obj, "cpu-refclk");
    s->busclk = clock_new(obj, "bus-refclk");
    object_initialize_child(obj, "cluster", &s->cluster, TYPE_CPU_CLUSTER);
    qdev_prop_set_uint32(DEVICE(&s->cluster), "cluster-id", 0);
    object_initialize_child(obj, "intc", &s->intc, TYPE_PS2_INTC);
    object_initialize_child(obj, "timer", &s->timer, TYPE_PS2_TIMER);
    object_initialize_child(obj, "sio", &s->sio, TYPE_PS2_SIO);
    object_initialize_child(obj, "dmac", &s->dmac, TYPE_PS2_DMAC);
    object_initialize_child(obj, "vu0", &s->vu0, TYPE_PS2_VU0);
    object_initialize_child(obj, "vu1", &s->vu1, TYPE_PS2_VU1);
    object_property_add_alias(obj, "chardev", OBJECT(&s->sio), "chardev");
    qdev_pass_gpios(DEVICE(&s->intc), DEVICE(obj), NULL);
}

static void ps2_ee_realize(DeviceState *dev, Error **errp)
{
    PS2EEState *s = PS2_EE(dev);
    DeviceState *cpu;
    SysBusDevice *sbd;
    CPUMIPSState *env;

    if (!s->memory || !s->gs || !s->cpu_type) {
        error_setg(errp, "%s: the memory, gs and cpu-type properties must "
                   "be set", TYPE_PS2_EE);
        return;
    }

    if (strcmp(s->cpu_type, MIPS_CPU_TYPE_NAME("R5900"))) {
        error_setg(errp, "%s requires an R5900 CPU", TYPE_PS2_EE);
        return;
    }

    /*
     * The scratchpad sits above the 32-bit EE bus for the CPU TLB S bit,
     * and at bit 31 in the DMAC address space.
     */
    memory_region_init(&s->cpu_memory, OBJECT(s), "ps2.ee-cpu",
                       PS2_EE_SPR_PADDR + PS2_DMAC_SPR_SIZE);
    memory_region_init_alias(&s->cpu_bus, OBJECT(s), "ps2.ee-bus", s->memory,
                             0, 4 * GiB);
    memory_region_add_subregion(&s->cpu_memory, 0, &s->cpu_bus);
    if (!memory_region_init_ram(&s->spr, OBJECT(s), "ps2.spr",
                                PS2_DMAC_SPR_SIZE, errp)) {
        return;
    }
    memory_region_add_subregion(&s->cpu_memory, PS2_EE_SPR_PADDR, &s->spr);

    memory_region_init(&s->dma_memory, OBJECT(s), "ps2.ee-dma", 4 * GiB);
    memory_region_init_alias(&s->dma_bus, OBJECT(s), "ps2.ee-dma-bus",
                             s->memory, 0, PS2_DMAC_ADDR_SPR);
    memory_region_add_subregion(&s->dma_memory, 0, &s->dma_bus);
    memory_region_init_alias(&s->dma_spr, OBJECT(s), "ps2.ee-dma-spr",
                             &s->spr, 0, PS2_DMAC_SPR_SIZE);
    memory_region_add_subregion(&s->dma_memory, PS2_DMAC_ADDR_SPR,
                                &s->dma_spr);

    clock_set_hz(s->cpuclk, PS2_EE_CLOCK_HZ);
    clock_set_hz(s->busclk, PS2_EE_CLOCK_HZ / 2);
    cpu = qdev_new(s->cpu_type);
    env = &MIPS_CPU(cpu)->env;
    object_property_add_child(OBJECT(&s->cluster), "cpu", OBJECT(cpu));
    qdev_connect_clock_in(cpu, "clk-in", s->cpuclk);
    object_property_set_bool(OBJECT(cpu), "big-endian", false, &error_abort);
    object_property_set_uint(OBJECT(cpu), "scratchpad-base", PS2_EE_SPR_PADDR,
                             &error_abort);
    object_property_set_link(OBJECT(cpu), "memory", OBJECT(&s->cpu_memory),
                             &error_abort);
    object_property_set_link(OBJECT(cpu), "cop2", OBJECT(&s->vu0),
                             &error_abort);
    /* The cluster must hold the CPU when it is realized. */
    if (!qdev_realize(DEVICE(&s->cluster), NULL, errp)) {
        object_unref(OBJECT(cpu));
        return;
    }
    if (!qdev_realize_and_unref(cpu, NULL, errp)) {
        return;
    }
    s->cpu = MIPS_CPU(cpu);
    cpu_mips_irq_init_cpu(s->cpu);
    cpu_mips_clock_init(s->cpu);
    qemu_register_resettable(OBJECT(s->cpu));

    sbd = SYS_BUS_DEVICE(&s->intc);
    if (!sysbus_realize(sbd, errp)) {
        return;
    }
    ps2_ee_map(s, sbd, 0, PS2_EE_INTC_BASE);
    sysbus_connect_irq(sbd, 0, env->irq[2]);

    qdev_connect_clock_in(DEVICE(&s->timer), "bus-clk", s->busclk);
    sbd = SYS_BUS_DEVICE(&s->timer);
    if (!sysbus_realize(sbd, errp)) {
        return;
    }
    ps2_ee_map(s, sbd, 0, PS2_EE_TIMER_BASE);
    for (int i = 0; i < PS2_TIMER_NUM; i++) {
        sysbus_connect_irq(sbd, i, qdev_get_gpio_in(dev, PS2_INTC_TIMER0 + i));
    }

    sbd = SYS_BUS_DEVICE(&s->sio);
    if (!sysbus_realize(sbd, errp)) {
        return;
    }
    ps2_ee_map(s, sbd, 0, PS2_EE_SIO_BASE);

    s->mch = qdev_new(TYPE_PS2_MCH);
    object_property_add_child(OBJECT(s), "mch", OBJECT(s->mch));
    sbd = SYS_BUS_DEVICE(s->mch);
    if (!sysbus_realize_and_unref(sbd, errp)) {
        return;
    }
    ps2_ee_map(s, sbd, 0, PS2_EE_MCH_BASE);

    object_property_set_link(OBJECT(&s->dmac), "memory",
                             OBJECT(&s->dma_memory), &error_abort);
    sbd = SYS_BUS_DEVICE(&s->dmac);
    if (!sysbus_realize(sbd, errp)) {
        return;
    }
    ps2_ee_map(s, sbd, 0, PS2_EE_DMAC_BASE);
    ps2_ee_map(s, sbd, 1, PS2_EE_DMAC_ENABLE_BASE);
    sysbus_connect_irq(sbd, 0, env->irq[3]);
    qdev_connect_gpio_out_named(DEVICE(&s->dmac), "cpcond0", 0,
                                qdev_get_gpio_in_named(DEVICE(s->cpu),
                                                       "cpcond0", 0));

    /* The GIF of the EE feeds the GS. */
    ps2_ee_map(s, SYS_BUS_DEVICE(s->gs), 1, PS2_EE_GIF_BASE);
    ps2_ee_map(s, SYS_BUS_DEVICE(s->gs), 2, PS2_EE_GIF_FIFO_BASE);
    ps2_gs_set_dmac(s->gs, &s->dmac);
    ps2_dmac_set_channel_ops(&s->dmac, PS2_DMAC_GIF, ps2_gs_get_dma_ops(),
                             s->gs);

    object_property_set_link(OBJECT(&s->vu1), "dmac", OBJECT(&s->dmac),
                             &error_abort);
    object_property_set_link(OBJECT(&s->vu1), "gs", OBJECT(s->gs),
                             &error_abort);
    sbd = SYS_BUS_DEVICE(&s->vu1);
    if (!sysbus_realize(sbd, errp)) {
        return;
    }
    ps2_ee_map(s, sbd, 0, PS2_EE_VIF1_BASE);
    ps2_ee_map(s, sbd, 1, PS2_EE_VIF1_FIFO_BASE);
    ps2_ee_map(s, sbd, 2, PS2_EE_VU1_MICRO_BASE);
    ps2_ee_map(s, sbd, 3, PS2_EE_VU1_DATA_BASE);
    sysbus_connect_irq(sbd, 0, qdev_get_gpio_in(dev, PS2_INTC_VIF1));

    object_property_set_link(OBJECT(&s->vu0), "vu1", OBJECT(&s->vu1),
                             &error_abort);
    object_property_set_link(OBJECT(&s->vu0), "dmac", OBJECT(&s->dmac),
                             &error_abort);
    sbd = SYS_BUS_DEVICE(&s->vu0);
    if (!sysbus_realize(sbd, errp)) {
        return;
    }
    ps2_ee_map(s, sbd, 0, PS2_EE_VU0_MICRO_BASE);
    ps2_ee_map(s, sbd, 1, PS2_EE_VU0_DATA_BASE);
    ps2_ee_map(s, sbd, 2, PS2_EE_VIF0_BASE);
    ps2_ee_map(s, sbd, 3, PS2_EE_VIF0_FIFO_BASE);
    sysbus_connect_irq(sbd, 0, qdev_get_gpio_in(dev, PS2_INTC_VIF0));

    create_unimplemented_devices(OBJECT(s), s->memory, ps2_ee_unimpl_devices);
}

static const Property ps2_ee_properties[] = {
    DEFINE_PROP_STRING("cpu-type", PS2EEState, cpu_type),
    DEFINE_PROP_LINK("memory", PS2EEState, memory, TYPE_MEMORY_REGION,
                     MemoryRegion *),
    DEFINE_PROP_LINK("gs", PS2EEState, gs, TYPE_PS2_GS, PS2GSState *),
};

static void ps2_ee_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    dc->realize = ps2_ee_realize;
    /* The EE is part of the PS2 machine. */
    dc->user_creatable = false;
    device_class_set_props(dc, ps2_ee_properties);
}

static const TypeInfo ps2_ee_types[] = {
    {
        .name = TYPE_PS2_EE,
        .parent = TYPE_DEVICE,
        .instance_size = sizeof(PS2EEState),
        .instance_init = ps2_ee_init,
        .class_init = ps2_ee_class_init,
    },
};

DEFINE_TYPES(ps2_ee_types);
