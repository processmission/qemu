/*
 * Sony PlayStation 2 serial I/O interface 2 (SIO2), with no devices
 *
 * Copyright (c) 2026 Process Mission
 * Copyright (c) 2026 Mig Yang <temashking@foxmail.com>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "hw/misc/ps2_sio2.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-properties.h"
#include "hw/core/register.h"
#include "hw/core/resettable.h"
#include "migration/vmstate.h"
#include "qapi/error.h"
#include "qemu/log.h"
#include "qemu/module.h"
#include "qemu/units.h"
#include "trace.h"

REG32(SEND3_0, PS2_SIO2_SEND3)
REG32(SEND1_0, PS2_SIO2_SEND1)
REG32(DATAIN, PS2_SIO2_DATAIN)
REG32(DATAOUT, PS2_SIO2_DATAOUT)
REG32(CTRL, PS2_SIO2_CTRL)
    FIELD(CTRL, START, 0, 1)
    FIELD(CTRL, RESET, 2, 2)
REG32(RECV1, PS2_SIO2_RECV1)
REG32(RECV2, PS2_SIO2_RECV2)
REG32(RECV3, PS2_SIO2_RECV3)
REG32(FIFO_TX, PS2_SIO2_FIFO_TX)
REG32(FIFO_RX, PS2_SIO2_FIFO_RX)
REG32(ISTAT, PS2_SIO2_ISTAT)

/* The first byte of a command selects the peripheral. */
#define PS2_SIO2_MODE_PAD       0x01
#define PS2_SIO2_MODE_MULTITAP  0x21

#define PS2_SIO2_SEND3_PORT     BIT(0)

/* Sync mode 1: BCR holds a block size and a block count. */
#define PS2_SIO2_CHCR_SYNC_MASK 0x600
#define PS2_SIO2_CHCR_SLICE     0x200

/* Chunk size and upper bound on a single SIO2 DMA transfer (IOP RAM). */
#define PS2_SIO2_DMA_CHUNK      4096
#define PS2_SIO2_DMA_MAX_BYTES  (2 * MiB)

static void ps2_sio2_soft_reset(PS2SIO2State *s)
{
    s->cmd_loaded = false;
    s->queue_done = false;
    s->queue_pos = 0;
    s->cmd_len = 0;
    s->cmd_count = 0;
    s->dma_block = 0;
    s->regs[R_RECV1] = 0;
}

static void ps2_sio2_open_port(PS2SIO2State *s)
{
    if (s->regs[R_RECV1] & PS2_SIO2_RECV1_ONE_PORT) {
        s->regs[R_RECV1] &= ~PS2_SIO2_RECV1_ONE_PORT;
        s->regs[R_RECV1] |= PS2_SIO2_RECV1_TWO_PORTS;
    } else {
        s->regs[R_RECV1] |= PS2_SIO2_RECV1_ONE_PORT;
    }
}

static void ps2_sio2_dispatch(PS2SIO2State *s)
{
    switch (s->cmd_mode) {
    case PS2_SIO2_MODE_PAD:
        ps2_sio2_open_port(s);
        s->regs[R_RECV1] |= s->cmd_port ? PS2_SIO2_RECV1_PORT2_MISSING
                                        : PS2_SIO2_RECV1_PORT1_MISSING;
        break;
    case PS2_SIO2_MODE_MULTITAP:
        ps2_sio2_open_port(s);
        s->regs[R_RECV1] |= PS2_SIO2_RECV1_PORT1_MISSING;
        break;
    default:
        s->regs[R_RECV1] = PS2_SIO2_RECV1_DISCONNECTED;
        break;
    }
    trace_ps2_sio2_command(s->queue_pos, s->cmd_mode, s->cmd_count,
                           s->regs[R_RECV1]);
    s->cmd_loaded = false;
    s->queue_pos++;
}

static void ps2_sio2_write_data(PS2SIO2State *s, uint8_t value)
{
    if (!s->cmd_loaded) {
        uint32_t entry;

        if (s->queue_pos >= PS2_SIO2_QUEUE_LEN) {
            qemu_log_mask(LOG_GUEST_ERROR, "%s: byte 0x%02x after the last "
                          "command\n", __func__, value);
            return;
        }
        entry = s->regs[R_SEND3_0 + s->queue_pos];
        s->cmd_len = extract32(entry, 8, 10);
        s->cmd_port = entry & PS2_SIO2_SEND3_PORT;
        s->queue_done = !s->cmd_len;
        s->cmd_count = 0;
        s->cmd_loaded = true;
    }
    if (s->queue_done) {
        qemu_log_mask(LOG_GUEST_ERROR, "%s: byte 0x%02x after empty queue "
                      "entry\n", __func__, value);
        return;
    }
    if (!s->cmd_count) {
        s->cmd_mode = value;
    }
    s->cmd_count++;
    if (s->dma_block ? s->cmd_count >= s->dma_block
                     : s->cmd_count >= s->cmd_len) {
        ps2_sio2_dispatch(s);
    }
}

static bool ps2_sio2_queue_ended(PS2SIO2State *s)
{
    return s->cmd_loaded ? s->queue_done : s->queue_pos >= PS2_SIO2_QUEUE_LEN;
}

static void ps2_sio2_irq(PS2SIO2State *s)
{
    if (!s->regs[R_ISTAT]) {
        qemu_irq_pulse(s->irq);
    }
    s->regs[R_ISTAT] |= 1;
}

static void ps2_sio2_send3_0_post_write(RegisterInfo *reg, uint64_t val)
{
    PS2SIO2State *s = PS2_SIO2(reg->opaque);

    if (!device_is_in_reset(DEVICE(s))) {
        ps2_sio2_soft_reset(s);
    }
}

static uint64_t ps2_sio2_datain_post_read(RegisterInfo *reg, uint64_t val)
{
    qemu_log_mask(LOG_GUEST_ERROR, "%s: read of DATAIN\n", __func__);
    return 0;
}

static uint64_t ps2_sio2_datain_pre_write(RegisterInfo *reg, uint64_t val)
{
    PS2SIO2State *s = PS2_SIO2(reg->opaque);

    ps2_sio2_write_data(s, val);
    return 0;
}

static uint64_t ps2_sio2_dataout_pre_write(RegisterInfo *reg, uint64_t val)
{
    qemu_log_mask(LOG_GUEST_ERROR, "%s: write of DATAOUT ignored\n", __func__);
    return val;
}

static uint64_t ps2_sio2_ctrl_pre_write(RegisterInfo *reg, uint64_t val)
{
    PS2SIO2State *s = PS2_SIO2(reg->opaque);

    /* Matches PCSX2: START takes precedence over RESET when both are set. */
    if (FIELD_EX32(val, CTRL, START)) {
        ps2_sio2_irq(s);
    } else if (FIELD_EX32(val, CTRL, RESET)) {
        s->cmd_loaded = false;
        s->queue_done = false;
        s->queue_pos = 0;
        s->cmd_count = 0;
        s->dma_block = 0;
    }
    return FIELD_DP32(val, CTRL, START, 0);
}

#define SIO2_SEND3(n) \
    { .name = "SEND3_" #n, .addr = A_SEND3_0 + 4 * (n) }
#define SIO2_SEND1(n) \
    { .name = "SEND1_" #n, .addr = A_SEND1_0 + 8 * (n) }
#define SIO2_SEND2(n) \
    { .name = "SEND2_" #n, .addr = A_SEND1_0 + 8 * (n) + 4 }

static const RegisterAccessInfo ps2_sio2_regs_info[] = {
    {
        .name = "SEND3_0",
        .addr = A_SEND3_0,
        .post_write = ps2_sio2_send3_0_post_write,
    },
    SIO2_SEND3(1), SIO2_SEND3(2), SIO2_SEND3(3), SIO2_SEND3(4),
    SIO2_SEND3(5), SIO2_SEND3(6), SIO2_SEND3(7), SIO2_SEND3(8),
    SIO2_SEND3(9), SIO2_SEND3(10), SIO2_SEND3(11), SIO2_SEND3(12),
    SIO2_SEND3(13), SIO2_SEND3(14), SIO2_SEND3(15),
    SIO2_SEND1(0), SIO2_SEND2(0), SIO2_SEND1(1), SIO2_SEND2(1),
    SIO2_SEND1(2), SIO2_SEND2(2), SIO2_SEND1(3), SIO2_SEND2(3),
    {
        .name = "DATAIN",
        .addr = A_DATAIN,
        .post_read = ps2_sio2_datain_post_read,
        .pre_write = ps2_sio2_datain_pre_write,
    }, {
        .name = "DATAOUT",
        .addr = A_DATAOUT,
        /* No peripheral answers: every reply byte is 0xff. */
        .reset = 0xff,
        .ro = UINT32_MAX,
        .pre_write = ps2_sio2_dataout_pre_write,
    }, {
        .name = "CTRL",
        .addr = A_CTRL,
        .reset = PS2_SIO2_CTRL_DEFAULT,
        .pre_write = ps2_sio2_ctrl_pre_write,
    }, {
        .name = "RECV1",
        .addr = A_RECV1,
        .reset = PS2_SIO2_RECV1_DISCONNECTED,
    }, {
        .name = "RECV2",
        .addr = A_RECV2,
        .reset = PS2_SIO2_RECV2_DEFAULT,
    }, {
        .name = "RECV3",
        .addr = A_RECV3,
    }, {
        .name = "FIFO_TX",
        .addr = A_FIFO_TX,
    }, {
        .name = "FIFO_RX",
        .addr = A_FIFO_RX,
    }, {
        .name = "ISTAT",
        .addr = A_ISTAT,
        .w1c = UINT32_MAX,
    },
};

static bool ps2_sio2_byte_reg(hwaddr addr)
{
    return addr == A_DATAIN || addr == A_DATAOUT;
}

static uint64_t ps2_sio2_read(void *opaque, hwaddr addr, unsigned int size)
{
    RegisterInfoArray *reg_array = opaque;
    PS2SIO2State *s = PS2_SIO2(reg_array->r[0]->opaque);
    RegisterInfo *reg;
    uint32_t value;

    if (size != (ps2_sio2_byte_reg(addr) ? 1 : 4)) {
        qemu_log_mask(LOG_GUEST_ERROR, "%s: %u-byte read of register 0x%02"
                      HWADDR_PRIx "\n", __func__, size, addr);
        return 0;
    }
    reg = &s->regs_info[addr / 4];
    if (!reg->access) {
        qemu_log_mask(LOG_UNIMP, "%s: unimplemented register 0x%02"
                      HWADDR_PRIx "\n", __func__, addr);
        return 0;
    }
    value = register_read(reg, UINT32_MAX, reg_array->prefix, reg_array->debug);
    trace_ps2_sio2_read(addr, value);
    return value;
}

static void ps2_sio2_write(void *opaque, hwaddr addr, uint64_t value,
                           unsigned int size)
{
    RegisterInfoArray *reg_array = opaque;
    PS2SIO2State *s = PS2_SIO2(reg_array->r[0]->opaque);
    RegisterInfo *reg;

    if (size != (ps2_sio2_byte_reg(addr) ? 1 : 4)) {
        qemu_log_mask(LOG_GUEST_ERROR, "%s: %u-byte write of register 0x%02"
                      HWADDR_PRIx " ignored\n", __func__, size, addr);
        return;
    }
    trace_ps2_sio2_write(addr, value);
    reg = &s->regs_info[addr / 4];
    if (!reg->access) {
        qemu_log_mask(LOG_UNIMP, "%s: unimplemented register 0x%02"
                      HWADDR_PRIx "\n", __func__, addr);
        return;
    }
    register_write(reg, value, UINT32_MAX, reg_array->prefix, reg_array->debug);
}

static const MemoryRegionOps ps2_sio2_ops = {
    .read = ps2_sio2_read,
    .write = ps2_sio2_write,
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

static bool ps2_sio2_dma_slice(PS2SIO2State *s, int ch, bool from_ram)
{
    uint32_t chcr = ps2_iop_dma_channel_chcr(s->iop_dma, ch);

    if ((chcr & PS2_SIO2_CHCR_SYNC_MASK) == PS2_SIO2_CHCR_SLICE &&
        !!(chcr & PS2_IOP_DMA_CHCR_FROM_RAM) == from_ram) {
        return true;
    }
    qemu_log_mask(LOG_UNIMP, "%s: IOP DMA channel %d with CHCR 0x%08x\n",
                  __func__, ch, chcr);
    ps2_iop_dma_channel_done(s->iop_dma, ch);
    return false;
}

/* SIO2in: blocks of command bytes from IOP RAM to DATAIN */
static void ps2_sio2_dma_in_start(void *opaque)
{
    PS2SIO2State *s = opaque;
    uint32_t bcr, madr, block_bytes;
    uint64_t len, done = 0;
    uint8_t buf[PS2_SIO2_DMA_CHUNK];

    if (!ps2_sio2_dma_slice(s, PS2_IOP_DMA_SIO2IN, true)) {
        return;
    }
    bcr = ps2_iop_dma_channel_bcr(s->iop_dma, PS2_IOP_DMA_SIO2IN);
    madr = ps2_iop_dma_channel_madr(s->iop_dma, PS2_IOP_DMA_SIO2IN) &
           PS2_IOP_DMA_ADDR_MASK;
    block_bytes = (bcr & 0xffff) * 4;
    len = (uint64_t)(bcr >> 16) * block_bytes;
    trace_ps2_sio2_dma(PS2_IOP_DMA_SIO2IN, madr, len);
    if (len > PS2_SIO2_DMA_MAX_BYTES) {
        qemu_log_mask(LOG_GUEST_ERROR, "%s: SIO2in DMA length %" PRIu64
                      " exceeds %" PRIu64 " bytes\n", __func__, len,
                      (uint64_t)PS2_SIO2_DMA_MAX_BYTES);
        ps2_iop_dma_bus_error(s->iop_dma, PS2_IOP_DMA_SIO2IN);
        return;
    }
    if (!len) {
        ps2_iop_dma_channel_done(s->iop_dma, PS2_IOP_DMA_SIO2IN);
        return;
    }
    s->dma_block = block_bytes;
    while (done < len) {
        uint32_t chunk;
        MemTxResult res;

        if (ps2_sio2_queue_ended(s)) {
            qemu_log_mask(LOG_GUEST_ERROR, "%s: %" PRIu64 " bytes after the "
                          "end of the queue\n", __func__, len - done);
            madr = (madr + (len - done)) & PS2_IOP_DMA_ADDR_MASK;
            break;
        }
        chunk = MIN(len - done, sizeof(buf));
        chunk = MIN(chunk, PS2_IOP_DMA_ADDR_MASK + 1 - madr);
        res = address_space_read(&s->iop_as, madr, MEMTXATTRS_UNSPECIFIED,
                                 buf, chunk);
        if (res != MEMTX_OK) {
            qemu_log_mask(LOG_GUEST_ERROR, "%s: SIO2in read failed at "
                          "0x%06" PRIx32 " (res %d)\n", __func__, madr, res);
            s->dma_block = 0;
            ps2_iop_dma_channel_set_madr(s->iop_dma, PS2_IOP_DMA_SIO2IN, madr);
            ps2_iop_dma_bus_error(s->iop_dma, PS2_IOP_DMA_SIO2IN);
            return;
        }
        for (uint32_t i = 0; i < chunk; i++) {
            if (ps2_sio2_queue_ended(s)) {
                qemu_log_mask(LOG_GUEST_ERROR, "%s: %" PRIu64 " bytes after "
                              "the end of the queue\n", __func__,
                              len - (done + i));
                madr = (madr + (len - (done + i))) & PS2_IOP_DMA_ADDR_MASK;
                done = len;
                goto finished;
            }
            ps2_sio2_write_data(s, buf[i]);
            madr = (madr + 1) & PS2_IOP_DMA_ADDR_MASK;
        }
        done += chunk;
    }
finished:
    s->dma_block = 0;
    ps2_iop_dma_channel_set_madr(s->iop_dma, PS2_IOP_DMA_SIO2IN, madr);
    ps2_iop_dma_channel_done(s->iop_dma, PS2_IOP_DMA_SIO2IN);
}

/* SIO2out: blocks of reply bytes from DATAOUT to IOP RAM */
static void ps2_sio2_dma_out_start(void *opaque)
{
    PS2SIO2State *s = opaque;
    uint32_t bcr, madr;
    uint64_t len, done = 0;
    uint8_t buf[PS2_SIO2_DMA_CHUNK];

    if (!ps2_sio2_dma_slice(s, PS2_IOP_DMA_SIO2OUT, false)) {
        return;
    }
    bcr = ps2_iop_dma_channel_bcr(s->iop_dma, PS2_IOP_DMA_SIO2OUT);
    madr = ps2_iop_dma_channel_madr(s->iop_dma, PS2_IOP_DMA_SIO2OUT) &
           PS2_IOP_DMA_ADDR_MASK;
    len = (uint64_t)(bcr >> 16) * (bcr & 0xffff) * 4;
    trace_ps2_sio2_dma(PS2_IOP_DMA_SIO2OUT, madr, len);
    if (len > PS2_SIO2_DMA_MAX_BYTES) {
        qemu_log_mask(LOG_GUEST_ERROR, "%s: SIO2out DMA length %" PRIu64
                      " exceeds %" PRIu64 " bytes\n", __func__, len,
                      (uint64_t)PS2_SIO2_DMA_MAX_BYTES);
        ps2_iop_dma_bus_error(s->iop_dma, PS2_IOP_DMA_SIO2OUT);
        return;
    }
    memset(buf, 0xff, MIN(len, sizeof(buf)));
    while (done < len) {
        uint32_t chunk = MIN(len - done, sizeof(buf));
        MemTxResult res;

        chunk = MIN(chunk, PS2_IOP_DMA_ADDR_MASK + 1 - madr);
        res = address_space_write(&s->iop_as, madr, MEMTXATTRS_UNSPECIFIED,
                                  buf, chunk);
        if (res != MEMTX_OK) {
            qemu_log_mask(LOG_GUEST_ERROR, "%s: SIO2out write failed at "
                          "0x%06" PRIx32 " (res %d)\n", __func__, madr, res);
            ps2_iop_dma_channel_set_madr(s->iop_dma, PS2_IOP_DMA_SIO2OUT,
                                         madr);
            ps2_iop_dma_bus_error(s->iop_dma, PS2_IOP_DMA_SIO2OUT);
            return;
        }
        madr = (madr + chunk) & PS2_IOP_DMA_ADDR_MASK;
        done += chunk;
    }
    ps2_iop_dma_channel_set_madr(s->iop_dma, PS2_IOP_DMA_SIO2OUT, madr);
    ps2_iop_dma_channel_done(s->iop_dma, PS2_IOP_DMA_SIO2OUT);
}

static const PS2IOPDMAChannelOps ps2_sio2_dma_in_ops = {
    .start = ps2_sio2_dma_in_start,
};

static const PS2IOPDMAChannelOps ps2_sio2_dma_out_ops = {
    .start = ps2_sio2_dma_out_start,
};

static void ps2_sio2_reset_hold(Object *obj, ResetType type)
{
    PS2SIO2State *s = PS2_SIO2(obj);

    ps2_sio2_soft_reset(s);
    s->cmd_mode = 0;
    s->cmd_port = false;
    for (int i = 0; i < PS2_SIO2_R_MAX; i++) {
        register_reset(&s->regs_info[i]);
    }
}

static void ps2_sio2_init(Object *obj)
{
    PS2SIO2State *s = PS2_SIO2(obj);
    RegisterInfoArray *reg_array;

    reg_array = register_init_block32(DEVICE(obj), ps2_sio2_regs_info,
                                      ARRAY_SIZE(ps2_sio2_regs_info),
                                      s->regs_info, s->regs, &ps2_sio2_ops,
                                      false, PS2_SIO2_SIZE);
    sysbus_init_mmio(SYS_BUS_DEVICE(obj), &reg_array->mem);
    sysbus_init_irq(SYS_BUS_DEVICE(obj), &s->irq);
}

static void ps2_sio2_realize(DeviceState *dev, Error **errp)
{
    PS2SIO2State *s = PS2_SIO2(dev);

    if (!s->iop_mr || !s->iop_dma) {
        error_setg(errp, "%s: the iop-memory and iop-dma links must be set",
                   TYPE_PS2_SIO2);
        return;
    }
    address_space_init(&s->iop_as, s->iop_mr, "ps2-sio2");
    ps2_iop_dma_set_channel_ops(s->iop_dma, PS2_IOP_DMA_SIO2IN,
                                &ps2_sio2_dma_in_ops, s);
    ps2_iop_dma_set_channel_ops(s->iop_dma, PS2_IOP_DMA_SIO2OUT,
                                &ps2_sio2_dma_out_ops, s);
}

static void ps2_sio2_unrealize(DeviceState *dev)
{
    PS2SIO2State *s = PS2_SIO2(dev);

    address_space_destroy(&s->iop_as);
}

static const Property ps2_sio2_properties[] = {
    DEFINE_PROP_LINK("iop-memory", PS2SIO2State, iop_mr, TYPE_MEMORY_REGION,
                     MemoryRegion *),
    DEFINE_PROP_LINK("iop-dma", PS2SIO2State, iop_dma, TYPE_PS2_IOP_DMA,
                     PS2IOPDMAState *),
};

static bool ps2_sio2_queue_valid(void *opaque, int version_id)
{
    PS2SIO2State *s = opaque;
    uint32_t limit = s->dma_block ? s->dma_block : s->cmd_len;

    if (s->queue_pos > PS2_SIO2_QUEUE_LEN || s->cmd_len > 0x3ff) {
        return false;
    }
    if (s->cmd_loaded) {
        if (s->queue_pos >= PS2_SIO2_QUEUE_LEN) {
            return false;
        }
        if (!s->queue_done && (s->cmd_len == 0 || s->cmd_count >= limit)) {
            return false;
        }
    }
    return true;
}

static const VMStateDescription vmstate_ps2_sio2 = {
    .name = TYPE_PS2_SIO2,
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_ARRAY(regs, PS2SIO2State, PS2_SIO2_R_MAX),
        VMSTATE_BOOL(cmd_loaded, PS2SIO2State),
        VMSTATE_BOOL(queue_done, PS2SIO2State),
        VMSTATE_UINT32(queue_pos, PS2SIO2State),
        VMSTATE_UINT32(cmd_len, PS2SIO2State),
        VMSTATE_UINT32(cmd_count, PS2SIO2State),
        VMSTATE_UINT8(cmd_mode, PS2SIO2State),
        VMSTATE_BOOL(cmd_port, PS2SIO2State),
        VMSTATE_UINT32(dma_block, PS2SIO2State),
        VMSTATE_VALIDATE("queue in range", ps2_sio2_queue_valid),
        VMSTATE_END_OF_LIST()
    },
};

static void ps2_sio2_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    ResettableClass *rc = RESETTABLE_CLASS(klass);

    dc->desc = "Sony PlayStation 2 SIO2 serial interface";
    rc->phases.hold = ps2_sio2_reset_hold;
    dc->realize = ps2_sio2_realize;
    dc->unrealize = ps2_sio2_unrealize;
    dc->vmsd = &vmstate_ps2_sio2;
    device_class_set_props(dc, ps2_sio2_properties);
}

static const TypeInfo ps2_sio2_types[] = {
    {
        .name = TYPE_PS2_SIO2,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(PS2SIO2State),
        .instance_init = ps2_sio2_init,
        .class_init = ps2_sio2_class_init,
    },
};

DEFINE_TYPES(ps2_sio2_types);
