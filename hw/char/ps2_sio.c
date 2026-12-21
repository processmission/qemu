/*
 * Sony PlayStation 2 Emotion Engine serial port (SIO)
 *
 * The EE SIO has a 16-byte receive FIFO and a transmit FIFO whose levels
 * are reported in SIO_ISR: bits 11:8 count received bytes and bits 15:12
 * give the transmit level, where 0x8 means full.  Only the receive FIFO
 * count in ISR is modelled; all other ISR bits and LSR read as 0.
 * Transmission is instantaneous here, so the transmit FIFO always reads
 * as empty.  The Linux driver polls, so no interrupt line is modelled.
 *
 * Copyright (c) 2026 Process Mission
 * Copyright (c) 2026 Mig Yang <temashking@foxmail.com>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "hw/char/ps2_sio.h"
#include "hw/core/qdev-properties.h"
#include "hw/core/qdev-properties-system.h"
#include "hw/core/register.h"
#include "hw/core/resettable.h"
#include "migration/vmstate.h"
#include "qemu/module.h"

REG32(LCR, PS2_SIO_LCR)
REG32(LSR, PS2_SIO_LSR)
REG32(IER, PS2_SIO_IER)
REG32(ISR, PS2_SIO_ISR)
    FIELD(ISR, RX_LEVEL, 8, 4)
REG32(FCR, PS2_SIO_FCR)
    FIELD(FCR, RFRST, 1, 1)
REG32(BGR, PS2_SIO_BGR)
REG32(TXFIFO, PS2_SIO_TXFIFO)
REG32(RXFIFO, PS2_SIO_RXFIFO)

static void ps2_sio_flush_rx(PS2SIOState *s)
{
    fifo8_reset(&s->rx_fifo);
    qemu_chr_fe_accept_input(&s->chr);
}

static int ps2_sio_can_receive(void *opaque)
{
    PS2SIOState *s = opaque;

    return fifo8_num_free(&s->rx_fifo);
}

static void ps2_sio_receive(void *opaque, const uint8_t *buf, int size)
{
    PS2SIOState *s = opaque;
    uint32_t n = MIN(MAX(size, 0), fifo8_num_free(&s->rx_fifo));

    if (n) {
        fifo8_push_all(&s->rx_fifo, buf, n);
    }
}

static uint8_t ps2_sio_pop(PS2SIOState *s)
{
    uint8_t c;

    if (fifo8_is_empty(&s->rx_fifo)) {
        return 0;
    }
    c = fifo8_pop(&s->rx_fifo);
    qemu_chr_fe_accept_input(&s->chr);
    return c;
}

static uint64_t ps2_sio_isr_post_read(RegisterInfo *reg, uint64_t val)
{
    PS2SIOState *s = PS2_SIO(reg->opaque);

    /* Only bits 11:8 (RX FIFO count) are modelled. */
    return FIELD_DP32(0, ISR, RX_LEVEL, MIN(fifo8_num_used(&s->rx_fifo), 0xf));
}

static void ps2_sio_fcr_post_write(RegisterInfo *reg, uint64_t val)
{
    PS2SIOState *s = PS2_SIO(reg->opaque);

    if (FIELD_EX32(val, FCR, RFRST)) {
        ps2_sio_flush_rx(s);
    }
}

static void ps2_sio_txfifo_post_write(RegisterInfo *reg, uint64_t val)
{
    PS2SIOState *s = PS2_SIO(reg->opaque);

    if (!device_is_in_reset(DEVICE(s))) {
        /*
         * Transmit only the lowest byte: ps2sdk and Linux write bytes, and
         * PCSX2's 32-bit 4-byte split is marked unconfirmed on hardware.
         */
        uint8_t ch = val;
        qemu_chr_fe_write_all(&s->chr, &ch, 1);
    }
    s->regs[R_TXFIFO] = 0;
}

static uint64_t ps2_sio_rxfifo_post_read(RegisterInfo *reg, uint64_t val)
{
    PS2SIOState *s = PS2_SIO(reg->opaque);

    return ps2_sio_pop(s);
}

static const RegisterAccessInfo ps2_sio_regs_info[] = {
    {
        .name = "LCR",
        .addr = A_LCR,
    }, {
        .name = "LSR",
        .addr = A_LSR,
        /* Line status bits are not modelled. */
        .ro = UINT32_MAX,
    }, {
        .name = "IER",
        .addr = A_IER,
    }, {
        .name = "ISR",
        .addr = A_ISR,
        /* Writing acknowledges the status bits, which are not latched. */
        .ro = UINT32_MAX,
        .post_read = ps2_sio_isr_post_read,
    }, {
        .name = "FCR",
        .addr = A_FCR,
        .post_write = ps2_sio_fcr_post_write,
    }, {
        .name = "BGR",
        .addr = A_BGR,
    }, {
        .name = "TXFIFO",
        .addr = A_TXFIFO,
        .post_write = ps2_sio_txfifo_post_write,
    }, {
        .name = "RXFIFO",
        .addr = A_RXFIFO,
        .ro = UINT32_MAX,
        .post_read = ps2_sio_rxfifo_post_read,
    },
};

static const MemoryRegionOps ps2_sio_ops = {
    .read = register_read_memory,
    .write = register_write_memory,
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

static void ps2_sio_reset_hold(Object *obj, ResetType type)
{
    PS2SIOState *s = PS2_SIO(obj);

    for (int i = 0; i < PS2_SIO_R_MAX; i++) {
        register_reset(&s->regs_info[i]);
    }
    ps2_sio_flush_rx(s);
}

static void ps2_sio_init(Object *obj)
{
    PS2SIOState *s = PS2_SIO(obj);
    RegisterInfoArray *reg_array;

    fifo8_create(&s->rx_fifo, PS2_SIO_FIFO_SIZE);
    reg_array = register_init_block32(DEVICE(obj), ps2_sio_regs_info,
                                      ARRAY_SIZE(ps2_sio_regs_info),
                                      s->regs_info, s->regs, &ps2_sio_ops,
                                      false, PS2_SIO_SIZE);
    sysbus_init_mmio(SYS_BUS_DEVICE(obj), &reg_array->mem);
}

static void ps2_sio_finalize(Object *obj)
{
    PS2SIOState *s = PS2_SIO(obj);

    fifo8_destroy(&s->rx_fifo);
}

static void ps2_sio_realize(DeviceState *dev, Error **errp)
{
    PS2SIOState *s = PS2_SIO(dev);

    qemu_chr_fe_set_handlers(&s->chr, ps2_sio_can_receive, ps2_sio_receive,
                             NULL, NULL, s, NULL, true);
}

static const Property ps2_sio_properties[] = {
    DEFINE_PROP_CHR("chardev", PS2SIOState, chr),
};

static const VMStateDescription vmstate_ps2_sio = {
    .name = TYPE_PS2_SIO,
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_ARRAY(regs, PS2SIOState, PS2_SIO_R_MAX),
        VMSTATE_FIFO8(rx_fifo, PS2SIOState),
        VMSTATE_END_OF_LIST()
    },
};

static void ps2_sio_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    ResettableClass *rc = RESETTABLE_CLASS(klass);

    dc->desc = "PlayStation 2 EE serial port";
    rc->phases.hold = ps2_sio_reset_hold;
    device_class_set_props(dc, ps2_sio_properties);
    dc->realize = ps2_sio_realize;
    dc->vmsd = &vmstate_ps2_sio;
    set_bit(DEVICE_CATEGORY_INPUT, dc->categories);
}

static const TypeInfo ps2_sio_types[] = {
    {
        .name = TYPE_PS2_SIO,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(PS2SIOState),
        .instance_init = ps2_sio_init,
        .instance_finalize = ps2_sio_finalize,
        .class_init = ps2_sio_class_init,
    },
};

DEFINE_TYPES(ps2_sio_types);
