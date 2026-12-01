/*
 * Radxa ROCK 5B board pin routing
 *
 * Copyright (c) 2026 Process Mission
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "hw/arm/rock-5b-pinmux.h"
#include "hw/core/irq.h"
#include "migration/vmstate.h"
#include "qemu/bitops.h"
#include "qemu/module.h"

typedef struct Rock5BPinLine {
    bool soc_out;
    bool soc_out_oe;
    bool external_driven;
    bool external_level;
    int header_level;
    int soc_in_level;
    int header_oe_level;
} Rock5BPinLine;

struct Rock5BPinmuxState {
    DeviceState parent_obj;

    Rock5BPinLine line[ROCK5B_PINMUX_HEADER_PINS];
    qemu_irq soc_in[ROCK5B_PINMUX_HEADER_PINS];
    qemu_irq header_out[ROCK5B_PINMUX_HEADER_PINS];
    qemu_irq header_oe[ROCK5B_PINMUX_HEADER_PINS];
    qemu_irq fan_out[1];
    qemu_irq fan_oe[1];
};

/*
 * Header positions use a zero-based array index; entry 0 is physical pin 1.
 * A value of -1 marks power, ground, or a position that is not modeled.
 */
static const int rock5b_header_pads[ROCK5B_PINMUX_HEADER_PINS] = {
    -1,  -1,  139, -1,  138, -1,  115, 13,
    -1,  14,  113, 109, 111, -1,  112, 100,
    -1,  148, 42,  -1,  41,  -1,  43,  44,
    -1,  45,  150, 149, 63,  -1,  47,  114,
    103, -1,  110, 105, 0,   106, -1,  107,
};

/*
 * The five I2C buses exposed on the header have board pull-ups.  The
 * resistor remains connected independent of the selected pin function.
 */
static const uint64_t rock5b_header_i2c_pullups =
    BIT_ULL(2) | BIT_ULL(4) | BIT_ULL(6) | BIT_ULL(7) | BIT_ULL(9) |
    BIT_ULL(12) | BIT_ULL(14) | BIT_ULL(26) | BIT_ULL(27) | BIT_ULL(31);

#define ROCK5B_PIN_LEVEL_INVALID 2

int rock5b_pinmux_header_pad(unsigned int header_pin)
{
    if (header_pin >= ROCK5B_PINMUX_HEADER_PINS) {
        return -1;
    }

    return rock5b_header_pads[header_pin];
}

static void rock5b_pinmux_update_line(Rock5BPinmuxState *s, unsigned int pin)
{
    Rock5BPinLine *line = &s->line[pin];
    int header_level = -1;
    int soc_in_level = -1;

    if (line->soc_out_oe) {
        header_level = line->soc_out;
    }
    if (line->external_driven) {
        if (header_level < 0) {
            header_level = line->external_level;
        }
        soc_in_level = line->external_level;
    } else if (rock5b_header_i2c_pullups & BIT_ULL(pin)) {
        if (header_level < 0) {
            header_level = 1;
        }
        soc_in_level = 1;
    }

    if (header_level != line->header_level) {
        line->header_level = header_level;
        qemu_set_irq(s->header_out[pin], header_level);
    }
    if (soc_in_level != line->soc_in_level) {
        line->soc_in_level = soc_in_level;
        qemu_set_irq(s->soc_in[pin], soc_in_level);
    }
    if (line->soc_out_oe != line->header_oe_level) {
        line->header_oe_level = line->soc_out_oe;
        qemu_set_irq(s->header_oe[pin], line->soc_out_oe);
    }
}

static void rock5b_pinmux_set_header_in(void *opaque, int pin, int level)
{
    Rock5BPinmuxState *s = ROCK5B_PINMUX(opaque);
    Rock5BPinLine *line = &s->line[pin];

    if (level < 0) {
        line->external_driven = false;
    } else {
        line->external_driven = true;
        line->external_level = level;
    }
    rock5b_pinmux_update_line(s, pin);
}

static void rock5b_pinmux_set_soc_out(void *opaque, int pin, int level)
{
    Rock5BPinmuxState *s = ROCK5B_PINMUX(opaque);

    s->line[pin].soc_out = level;
    rock5b_pinmux_update_line(s, pin);
}

static void rock5b_pinmux_set_soc_out_oe(void *opaque, int pin, int level)
{
    Rock5BPinmuxState *s = ROCK5B_PINMUX(opaque);

    s->line[pin].soc_out_oe = level;
    rock5b_pinmux_update_line(s, pin);
}

static void rock5b_pinmux_set_fan_soc_out(void *opaque, int n, int level)
{
    Rock5BPinmuxState *s = ROCK5B_PINMUX(opaque);

    (void)n;
    qemu_set_irq(s->fan_out[0], level);
}

static void rock5b_pinmux_set_fan_soc_out_oe(void *opaque, int n, int level)
{
    Rock5BPinmuxState *s = ROCK5B_PINMUX(opaque);

    (void)n;
    qemu_set_irq(s->fan_oe[0], level);
}

void rock5b_pinmux_reset_state(DeviceState *dev)
{
    Rock5BPinmuxState *s = ROCK5B_PINMUX(dev);

    for (unsigned int pin = 0; pin < ROCK5B_PINMUX_HEADER_PINS; pin++) {
        /*
         * Board pull-ups and voltages come from the static wiring.  An
         * externally driven line is also independent of the SoC reset.
         */
        s->line[pin] = (Rock5BPinLine) {
            .external_driven = s->line[pin].external_driven,
            .external_level = s->line[pin].external_level,
            .header_level = ROCK5B_PIN_LEVEL_INVALID,
            .soc_in_level = ROCK5B_PIN_LEVEL_INVALID,
            .header_oe_level = ROCK5B_PIN_LEVEL_INVALID,
        };
        rock5b_pinmux_update_line(s, pin);
    }
}

static int rock5b_pinmux_post_load(void *opaque, int version_id)
{
    Rock5BPinmuxState *s = opaque;

    for (unsigned int pin = 0; pin < ROCK5B_PINMUX_HEADER_PINS; pin++) {
        qemu_set_irq(s->header_out[pin], s->line[pin].header_level);
        qemu_set_irq(s->soc_in[pin], s->line[pin].soc_in_level);
        qemu_set_irq(s->header_oe[pin], s->line[pin].header_oe_level);
    }

    return 0;
}

static const VMStateDescription vmstate_rock5b_pin_line = {
    .name = TYPE_ROCK5B_PINMUX "/line",
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_BOOL(soc_out, Rock5BPinLine),
        VMSTATE_BOOL(soc_out_oe, Rock5BPinLine),
        VMSTATE_BOOL(external_driven, Rock5BPinLine),
        VMSTATE_BOOL(external_level, Rock5BPinLine),
        VMSTATE_INT32(header_level, Rock5BPinLine),
        VMSTATE_INT32(soc_in_level, Rock5BPinLine),
        VMSTATE_INT32(header_oe_level, Rock5BPinLine),
        VMSTATE_END_OF_LIST(),
    },
};

static const VMStateDescription vmstate_rock5b_pinmux = {
    .name = TYPE_ROCK5B_PINMUX,
    .version_id = 1,
    .minimum_version_id = 1,
    .post_load = rock5b_pinmux_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_STRUCT_ARRAY(line, Rock5BPinmuxState,
                             ROCK5B_PINMUX_HEADER_PINS, 1,
                             vmstate_rock5b_pin_line, Rock5BPinLine),
        VMSTATE_END_OF_LIST(),
    },
};

static void rock5b_pinmux_init(Object *obj)
{
    Rock5BPinmuxState *s = ROCK5B_PINMUX(obj);
    DeviceState *dev = DEVICE(obj);

    qdev_init_gpio_in_named(dev, rock5b_pinmux_set_header_in,
                            "header-in", ROCK5B_PINMUX_HEADER_PINS);
    qdev_init_gpio_out_named(dev, s->soc_in, "soc-in",
                             ROCK5B_PINMUX_HEADER_PINS);
    qdev_init_gpio_in_named(dev, rock5b_pinmux_set_soc_out,
                            "soc-out", ROCK5B_PINMUX_HEADER_PINS);
    qdev_init_gpio_in_named(dev, rock5b_pinmux_set_soc_out_oe,
                            "soc-out-oe", ROCK5B_PINMUX_HEADER_PINS);
    qdev_init_gpio_out_named(dev, s->header_out, "header-out",
                             ROCK5B_PINMUX_HEADER_PINS);
    qdev_init_gpio_out_named(dev, s->header_oe, "header-oe",
                             ROCK5B_PINMUX_HEADER_PINS);
    qdev_init_gpio_in_named(dev, rock5b_pinmux_set_fan_soc_out,
                            "fan-soc-out", 1);
    qdev_init_gpio_in_named(dev, rock5b_pinmux_set_fan_soc_out_oe,
                            "fan-soc-out-oe", 1);
    qdev_init_gpio_out_named(dev, s->fan_out, "fan-out", 1);
    qdev_init_gpio_out_named(dev, s->fan_oe, "fan-oe", 1);
}

static void rock5b_pinmux_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    dc->desc = "Radxa ROCK 5B header and fan pin routing";
    dc->user_creatable = false;
    dc->vmsd = &vmstate_rock5b_pinmux;
    device_class_set_legacy_reset(dc, rock5b_pinmux_reset_state);
}

static const TypeInfo rock5b_pinmux_info = {
    .name = TYPE_ROCK5B_PINMUX,
    .parent = TYPE_DEVICE,
    .instance_size = sizeof(Rock5BPinmuxState),
    .instance_init = rock5b_pinmux_init,
    .class_init = rock5b_pinmux_class_init,
};

static void rock5b_pinmux_register_types(void)
{
    type_register_static(&rock5b_pinmux_info);
}

type_init(rock5b_pinmux_register_types)
