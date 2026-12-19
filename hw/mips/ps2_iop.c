/*
 * Sony PlayStation 2 I/O processor
 *
 * Copyright (c) 2026 Process Mission
 * Copyright (c) 2026 Mig Yang <temashking@foxmail.com>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "qapi/error.h"
#include "hw/core/clock.h"
#include "hw/core/qdev-clock.h"
#include "hw/core/qdev-properties.h"
#include "hw/mips/mips.h"
#include "hw/mips/ps2_iop.h"
#include "hw/misc/unimp.h"
#include "system/reset.h"

#define PS2_IOP_INTC_BASE   0x1f801070
#define PS2_IOP_DMA_BASE    0x1f801080
#define PS2_IOP_DMA2_BASE   0x1f801500
#define PS2_IOP_RCNT_BASE   0x1f801100
#define PS2_IOP_RCNT2_BASE  0x1f801480
#define PS2_IOP_SSBUS_BASE  0x1f801000
#define PS2_IOP_SSBUS2_BASE 0x1f801400
#define PS2_IOP_ICFG_BASE   0x1f801450
#define PS2_IOP_SIO2_BASE   0x1f808200

#define PS2_IOP_UNIMPLEMENTED(name, base, size, prio) \
    { "unimpl-" name, "ps2." name, base, size, prio }

static const UnimplementedDeviceConfig ps2_iop_unimpl_devices[] = {
    PS2_IOP_UNIMPLEMENTED("iop-scratchpad", 0x1f800000, 0x400, -1000),
    /* The rest of each I/O page */
    PS2_IOP_UNIMPLEMENTED("iop-hw", 0x1f801000, 0x1000, -1001),
    PS2_IOP_UNIMPLEMENTED("iop-hw2", 0x1f802000, 0x1000, -1001),
    PS2_IOP_UNIMPLEMENTED("iop-hw3", 0x1f803000, 0x1000, -1001),
    PS2_IOP_UNIMPLEMENTED("iop-hw8", 0x1f808000, 0x1000, -1001),
    PS2_IOP_UNIMPLEMENTED("iop-sio", 0x1f801040, 0x20, -1000),
    PS2_IOP_UNIMPLEMENTED("iop-rtc", 0x1f8014c0, 0x10, -1000),
    PS2_IOP_UNIMPLEMENTED("ilink", 0x1f808400, 0x200, -1000),
    PS2_IOP_UNIMPLEMENTED("iop-cachectl", 0xfffe0000, 0x200, -1000),
    { }
};

static const int ps2_iop_rcnt_irqs[PS2_IOP_RCNT_NUM] = {
    PS2_IOP_INTC_TIMER0, PS2_IOP_INTC_TIMER1, PS2_IOP_INTC_TIMER2,
    PS2_IOP_INTC_TIMER3, PS2_IOP_INTC_TIMER4, PS2_IOP_INTC_TIMER5,
};

static void ps2_iop_init(Object *obj)
{
    PS2IOPState *s = PS2_IOP(obj);

    s->cpuclk = clock_new(obj, "cpu-refclk");
    object_initialize_child(obj, "cluster", &s->cluster, TYPE_CPU_CLUSTER);
    qdev_prop_set_uint32(DEVICE(&s->cluster), "cluster-id", 1);
    object_initialize_child(obj, "intc", &s->intc, TYPE_PS2_IOP_INTC);
    qdev_pass_gpios(DEVICE(&s->intc), DEVICE(obj), NULL);
    object_initialize_child(obj, "dma", &s->dma, TYPE_PS2_IOP_DMA);
    object_initialize_child(obj, "rcnt", &s->rcnt, TYPE_PS2_IOP_RCNT);
    object_initialize_child(obj, "ssbus", &s->ssbus, TYPE_PS2_IOP_SSBUS);
    qdev_pass_gpios(DEVICE(&s->ssbus), DEVICE(obj), "sbus");
    object_initialize_child(obj, "sio2", &s->sio2, TYPE_PS2_SIO2);
}

static void ps2_iop_realize(DeviceState *dev, Error **errp)
{
    PS2IOPState *s = PS2_IOP(dev);
    DeviceState *cpu;
    SysBusDevice *sbd;

    if (!s->memory) {
        error_setg(errp, "%s: the memory property must be set", TYPE_PS2_IOP);
        return;
    }

    /* 2 MiB of RAM, mirrored up to 8 MiB */
    if (!memory_region_init_ram(&s->ram, OBJECT(s), "ps2.iop-ram",
                                PS2_IOP_RAM_SIZE, errp)) {
        return;
    }
    memory_region_add_subregion(s->memory, 0, &s->ram);
    for (int i = 1; i < PS2_IOP_RAM_MIRRORS; i++) {
        g_autofree char *name = g_strdup_printf("ps2.iop-ram-mirror%d", i);

        memory_region_init_alias(&s->ram_mirror[i - 1], OBJECT(s), name,
                                 &s->ram, 0, PS2_IOP_RAM_SIZE);
        memory_region_add_subregion(s->memory, i * PS2_IOP_RAM_SIZE,
                                    &s->ram_mirror[i - 1]);
    }

    clock_set_hz(s->cpuclk, PS2_IOP_CLOCK_HZ);
    cpu = qdev_new(MIPS_CPU_TYPE_NAME("R3000A"));
    object_property_add_child(OBJECT(&s->cluster), "cpu", OBJECT(cpu));
    qdev_connect_clock_in(cpu, "clk-in", s->cpuclk);
    object_property_set_bool(OBJECT(cpu), "big-endian", false, &error_abort);
    object_property_set_link(OBJECT(cpu), "memory", OBJECT(s->memory),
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
    /* Without a CP0 timer: CP0 registers 9 and 11 are breakpoint registers */
    cpu_mips_irq_init_cpu(s->cpu);
    qemu_register_resettable(OBJECT(s->cpu));

    sbd = SYS_BUS_DEVICE(&s->intc);
    if (!sysbus_realize(sbd, errp)) {
        return;
    }
    memory_region_add_subregion(s->memory, PS2_IOP_INTC_BASE,
                                sysbus_mmio_get_region(sbd, 0));
    sysbus_connect_irq(sbd, 0, s->cpu->env.irq[2]);

    sbd = SYS_BUS_DEVICE(&s->dma);
    if (!sysbus_realize(sbd, errp)) {
        return;
    }
    memory_region_add_subregion(s->memory, PS2_IOP_DMA_BASE,
                                sysbus_mmio_get_region(sbd, 0));
    memory_region_add_subregion(s->memory, PS2_IOP_DMA2_BASE,
                                sysbus_mmio_get_region(sbd, 1));
    sysbus_connect_irq(sbd, 0, qdev_get_gpio_in(dev, PS2_IOP_INTC_DMA));

    sbd = SYS_BUS_DEVICE(&s->rcnt);
    if (!sysbus_realize(sbd, errp)) {
        return;
    }
    memory_region_add_subregion(s->memory, PS2_IOP_RCNT_BASE,
                                sysbus_mmio_get_region(sbd, 0));
    memory_region_add_subregion(s->memory, PS2_IOP_RCNT2_BASE,
                                sysbus_mmio_get_region(sbd, 1));
    for (int i = 0; i < PS2_IOP_RCNT_NUM; i++) {
        sysbus_connect_irq(sbd, i,
                           qdev_get_gpio_in(dev, ps2_iop_rcnt_irqs[i]));
    }

    sbd = SYS_BUS_DEVICE(&s->ssbus);
    if (!sysbus_realize(sbd, errp)) {
        return;
    }
    memory_region_add_subregion(s->memory, PS2_IOP_SSBUS_BASE,
                                sysbus_mmio_get_region(sbd, 0));
    memory_region_add_subregion(s->memory, PS2_IOP_SSBUS2_BASE,
                                sysbus_mmio_get_region(sbd, 1));
    memory_region_add_subregion(s->memory, PS2_IOP_ICFG_BASE,
                                sysbus_mmio_get_region(sbd, 2));

    sbd = SYS_BUS_DEVICE(&s->sio2);
    object_property_set_link(OBJECT(sbd), "iop-memory", OBJECT(s->memory),
                             &error_abort);
    object_property_set_link(OBJECT(sbd), "iop-dma", OBJECT(&s->dma),
                             &error_abort);
    if (!sysbus_realize(sbd, errp)) {
        return;
    }
    memory_region_add_subregion(s->memory, PS2_IOP_SIO2_BASE,
                                sysbus_mmio_get_region(sbd, 0));
    sysbus_connect_irq(sbd, 0, qdev_get_gpio_in(dev, PS2_IOP_INTC_SIO2));

    create_unimplemented_devices(OBJECT(s), s->memory, ps2_iop_unimpl_devices);
}

static const Property ps2_iop_properties[] = {
    DEFINE_PROP_LINK("memory", PS2IOPState, memory, TYPE_MEMORY_REGION,
                     MemoryRegion *),
};

static void ps2_iop_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    dc->desc = "Sony PlayStation 2 I/O processor";
    dc->realize = ps2_iop_realize;
    /* The IOP is part of the PS2 machine. */
    dc->user_creatable = false;
    device_class_set_props(dc, ps2_iop_properties);
}

static const TypeInfo ps2_iop_types[] = {
    {
        .name = TYPE_PS2_IOP,
        .parent = TYPE_DEVICE,
        .instance_size = sizeof(PS2IOPState),
        .instance_init = ps2_iop_init,
        .class_init = ps2_iop_class_init,
    },
};

DEFINE_TYPES(ps2_iop_types);
