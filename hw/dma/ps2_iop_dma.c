/*
 * Sony PlayStation 2 I/O processor DMA controller
 *
 * Copyright (c) 2026 Process Mission
 * Copyright (c) 2026 Mig Yang <temashking@foxmail.com>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "hw/dma/ps2_iop_dma.h"
#include "hw/core/irq.h"
#include "hw/core/register.h"
#include "hw/core/resettable.h"
#include "migration/vmstate.h"
#include "qemu/bitops.h"
#include "qemu/log.h"
#include "qemu/module.h"
#include "trace.h"

REG32(DPCR, PS2_IOP_DMA_DPCR)
REG32(DICR, PS2_IOP_DMA_DICR)
REG32(DMACEN, PS2_IOP_DMA_DMACEN)
REG32(DMACINTEN, PS2_IOP_DMA_DMACINTEN)

#define PS2_IOP_DMA_DICR_FORCE      BIT(15)
#define PS2_IOP_DMA_DICR_MASK_SHIFT 16
#define PS2_IOP_DMA_DICR_MASTER     BIT(23)
#define PS2_IOP_DMA_DICR_FLAG_SHIFT 24
#define PS2_IOP_DMA_DICR_FLAGS      0x7f000000
#define PS2_IOP_DMA_DICR2_FLAGS     0x3f000000
#define PS2_IOP_DMA_DICR_WRITE      0x00ffffff
#define PS2_IOP_DMA_DICR2_WRITE     0x003f1fff
#define PS2_IOP_DMA_DICR_IRQ        BIT(31)

static int ps2_iop_dma_bank(int ch)
{
    return ch / PS2_IOP_DMA_BANK_CHANNELS;
}

static int ps2_iop_dma_index(int ch)
{
    return ch % PS2_IOP_DMA_BANK_CHANNELS;
}

static uint32_t *ps2_iop_dma_ch_reg(PS2IOPDMAState *s, int ch, hwaddr off)
{
    return &s->regs[ps2_iop_dma_bank(ch)][ps2_iop_dma_index(ch) * 4 + off / 4];
}

static int ps2_iop_dma_bank_from_reg(PS2IOPDMAState *s, RegisterInfo *reg)
{
    if (reg >= s->regs_info[1] &&
        reg < s->regs_info[1] + PS2_IOP_DMA_BANK_R_MAX) {
        return 1;
    }
    return 0;
}

static int ps2_iop_dma_channel_from_reg(PS2IOPDMAState *s, RegisterInfo *reg)
{
    int bank = ps2_iop_dma_bank_from_reg(s, reg);

    return bank * PS2_IOP_DMA_BANK_CHANNELS + reg->access->addr / 16;
}

/*
 * DICR bit 23 enables the interrupts of both banks.  Per ps2tek, the
 * combined line is DICR.15 || (DICR.23 && ((DICR | DICR2) & FLAGS)).
 * Note that DICR bits 0..6 (slice/chain interrupts) and DICR2 bits 0..12
 * (tag IQE interrupts) are stored only.
 */
static bool ps2_iop_dma_irq_level(PS2IOPDMAState *s)
{
    uint32_t dicr0 = s->regs[0][R_DICR];
    uint32_t dicr1 = s->regs[1][R_DICR];

    return (dicr0 & PS2_IOP_DMA_DICR_FORCE) ||
           ((dicr0 & PS2_IOP_DMA_DICR_MASTER) &&
            ((dicr0 & PS2_IOP_DMA_DICR_FLAGS) ||
             (dicr1 & PS2_IOP_DMA_DICR2_FLAGS)));
}

static void ps2_iop_dma_update_irq(PS2IOPDMAState *s)
{
    bool level = ps2_iop_dma_irq_level(s);

    trace_ps2_iop_dma_irq(s->regs[0][R_DICR], s->regs[1][R_DICR], level);
    qemu_set_irq(s->irq, level);
}

void ps2_iop_dma_set_channel_ops(PS2IOPDMAState *s, int ch,
                                 const PS2IOPDMAChannelOps *ops,
                                 void *opaque)
{
    assert(ch >= 0 && ch < PS2_IOP_DMA_NUM_CHANNELS);
    s->ch[ch].ops = ops;
    s->ch[ch].opaque = opaque;
}

bool ps2_iop_dma_channel_active(PS2IOPDMAState *s, int ch)
{
    assert(ch >= 0 && ch < PS2_IOP_DMA_NUM_CHANNELS);
    return s->ch[ch].running;
}

uint32_t ps2_iop_dma_channel_madr(PS2IOPDMAState *s, int ch)
{
    assert(ch >= 0 && ch < PS2_IOP_DMA_NUM_CHANNELS);
    return *ps2_iop_dma_ch_reg(s, ch, PS2_IOP_DMA_MADR);
}

uint32_t ps2_iop_dma_channel_bcr(PS2IOPDMAState *s, int ch)
{
    assert(ch >= 0 && ch < PS2_IOP_DMA_NUM_CHANNELS);
    return *ps2_iop_dma_ch_reg(s, ch, PS2_IOP_DMA_BCR);
}

uint32_t ps2_iop_dma_channel_chcr(PS2IOPDMAState *s, int ch)
{
    assert(ch >= 0 && ch < PS2_IOP_DMA_NUM_CHANNELS);
    return *ps2_iop_dma_ch_reg(s, ch, PS2_IOP_DMA_CHCR);
}

uint32_t ps2_iop_dma_channel_tadr(PS2IOPDMAState *s, int ch)
{
    assert(ch >= 0 && ch < PS2_IOP_DMA_NUM_CHANNELS);
    return *ps2_iop_dma_ch_reg(s, ch, PS2_IOP_DMA_TADR);
}

void ps2_iop_dma_channel_set_madr(PS2IOPDMAState *s, int ch, uint32_t madr)
{
    assert(ch >= 0 && ch < PS2_IOP_DMA_NUM_CHANNELS);
    *ps2_iop_dma_ch_reg(s, ch, PS2_IOP_DMA_MADR) = madr & PS2_IOP_DMA_ADDR_MASK;
}

void ps2_iop_dma_channel_set_tadr(PS2IOPDMAState *s, int ch, uint32_t tadr)
{
    assert(ch >= 0 && ch < PS2_IOP_DMA_NUM_CHANNELS);
    *ps2_iop_dma_ch_reg(s, ch, PS2_IOP_DMA_TADR) = tadr & PS2_IOP_DMA_ADDR_MASK;
}

void ps2_iop_dma_channel_done(PS2IOPDMAState *s, int ch)
{
    int bank, i;

    assert(ch >= 0 && ch < PS2_IOP_DMA_NUM_CHANNELS);
    bank = ps2_iop_dma_bank(ch);
    i = ps2_iop_dma_index(ch);
    trace_ps2_iop_dma_done(ch);
    s->ch[ch].running = false;
    *ps2_iop_dma_ch_reg(s, ch, PS2_IOP_DMA_CHCR) &= ~PS2_IOP_DMA_CHCR_START;
    /* The SIF channels flag their end whatever the mask. */
    if ((s->regs[bank][R_DICR] & BIT(PS2_IOP_DMA_DICR_MASK_SHIFT + i)) ||
        ch == PS2_IOP_DMA_SIF0 || ch == PS2_IOP_DMA_SIF1) {
        s->regs[bank][R_DICR] |= BIT(PS2_IOP_DMA_DICR_FLAG_SHIFT + i);
    }
    ps2_iop_dma_update_irq(s);
}

void ps2_iop_dma_bus_error(PS2IOPDMAState *s, int ch)
{
    assert(ch >= 0 && ch < PS2_IOP_DMA_NUM_CHANNELS);
    s->ch[ch].running = false;
    *ps2_iop_dma_ch_reg(s, ch, PS2_IOP_DMA_CHCR) &= ~PS2_IOP_DMA_CHCR_START;
    s->regs[0][R_DICR] |= PS2_IOP_DMA_DICR_FORCE;
    ps2_iop_dma_update_irq(s);
}

static void ps2_iop_dma_start(PS2IOPDMAState *s, int ch)
{
    PS2IOPDMAChannel *c = &s->ch[ch];

    trace_ps2_iop_dma_start(ch,
                            *ps2_iop_dma_ch_reg(s, ch, PS2_IOP_DMA_MADR),
                            *ps2_iop_dma_ch_reg(s, ch, PS2_IOP_DMA_BCR),
                            *ps2_iop_dma_ch_reg(s, ch, PS2_IOP_DMA_CHCR),
                            *ps2_iop_dma_ch_reg(s, ch, PS2_IOP_DMA_TADR));
    c->running = true;
    if (c->ops && c->ops->start) {
        c->ops->start(c->opaque);
    } else {
        qemu_log_mask(LOG_UNIMP, "%s: channel %d has no peripheral\n",
                      __func__, ch);
        ps2_iop_dma_channel_done(s, ch);
    }
}

static uint64_t ps2_iop_dma_ch_reg_pre_write(RegisterInfo *reg, uint64_t val)
{
    PS2IOPDMAState *s = PS2_IOP_DMA(reg->opaque);
    int ch = ps2_iop_dma_channel_from_reg(s, reg);

    if (s->ch[ch].running) {
        qemu_log_mask(LOG_GUEST_ERROR, "%s: write to active channel %d "
                      "offset 0x%" HWADDR_PRIx "\n", __func__, ch,
                      reg->access->addr);
        return *(uint32_t *)reg->data;
    }
    return val;
}

static uint64_t ps2_iop_dma_chcr_pre_write(RegisterInfo *reg, uint64_t val)
{
    PS2IOPDMAState *s = PS2_IOP_DMA(reg->opaque);
    int bank = ps2_iop_dma_bank_from_reg(s, reg);
    int ch = ps2_iop_dma_channel_from_reg(s, reg);
    PS2IOPDMAChannel *c = &s->ch[ch];

    if (c->running && (val & PS2_IOP_DMA_CHCR_START)) {
        qemu_log_mask(LOG_GUEST_ERROR, "%s: write to active channel %d "
                      "offset 0x%" HWADDR_PRIx "\n", __func__, ch,
                      reg->access->addr);
        return *(uint32_t *)reg->data;
    }
    *(uint32_t *)reg->data = val;
    /* A channel starts when its DPCR enable bit is set. */
    if (!(val & PS2_IOP_DMA_CHCR_START)) {
        if (c->running) {
            c->running = false;
            if (c->ops && c->ops->stop) {
                c->ops->stop(c->opaque);
            }
        }
    } else if (!c->running && ch < PS2_IOP_DMA_NUM_CHANNELS &&
               (s->regs[bank][R_DPCR] &
                (8u << (ps2_iop_dma_index(ch) * 4)))) {
        ps2_iop_dma_start(s, ch);
    }
    return *(uint32_t *)reg->data;
}

static uint64_t ps2_iop_dma_dicr1_post_read(RegisterInfo *reg, uint64_t val)
{
    PS2IOPDMAState *s = PS2_IOP_DMA(reg->opaque);

    return val | (ps2_iop_dma_irq_level(s) ? PS2_IOP_DMA_DICR_IRQ : 0);
}

static void ps2_iop_dma_dicr_post_write(RegisterInfo *reg, uint64_t val)
{
    PS2IOPDMAState *s = PS2_IOP_DMA(reg->opaque);

    if (!device_is_in_reset(DEVICE(s))) {
        ps2_iop_dma_update_irq(s);
    }
}

#define IOP_DMA_MADR(i) \
    { .name = "CH" #i "_MADR", .addr = (i) * 16 + PS2_IOP_DMA_MADR, \
      .ro = ~PS2_IOP_DMA_ADDR_MASK, \
      .pre_write = ps2_iop_dma_ch_reg_pre_write }
#define IOP_DMA_BCR(i) \
    { .name = "CH" #i "_BCR", .addr = (i) * 16 + PS2_IOP_DMA_BCR, \
      .pre_write = ps2_iop_dma_ch_reg_pre_write }
#define IOP_DMA_CHCR(i) \
    { .name = "CH" #i "_CHCR", .addr = (i) * 16 + PS2_IOP_DMA_CHCR, \
      .pre_write = ps2_iop_dma_chcr_pre_write }
#define IOP_DMA_TADR(i) \
    { .name = "CH" #i "_TADR", .addr = (i) * 16 + PS2_IOP_DMA_TADR, \
      .ro = ~PS2_IOP_DMA_ADDR_MASK, \
      .pre_write = ps2_iop_dma_ch_reg_pre_write }

static const RegisterAccessInfo ps2_iop_dma_bank1_regs_info[] = {
    IOP_DMA_MADR(0), IOP_DMA_BCR(0), IOP_DMA_CHCR(0), IOP_DMA_TADR(0),
    IOP_DMA_MADR(1), IOP_DMA_BCR(1), IOP_DMA_CHCR(1), IOP_DMA_TADR(1),
    IOP_DMA_MADR(2), IOP_DMA_BCR(2), IOP_DMA_CHCR(2), IOP_DMA_TADR(2),
    IOP_DMA_MADR(3), IOP_DMA_BCR(3), IOP_DMA_CHCR(3), IOP_DMA_TADR(3),
    IOP_DMA_MADR(4), IOP_DMA_BCR(4), IOP_DMA_CHCR(4), IOP_DMA_TADR(4),
    IOP_DMA_MADR(5), IOP_DMA_BCR(5), IOP_DMA_CHCR(5), IOP_DMA_TADR(5),
    IOP_DMA_MADR(6), IOP_DMA_BCR(6), IOP_DMA_CHCR(6), IOP_DMA_TADR(6),
    {
        .name = "DPCR",
        .addr = A_DPCR,
        .reset = PS2_IOP_DMA_DPCR_RESET,
    }, {
        .name = "DICR",
        .addr = A_DICR,
        .w1c = PS2_IOP_DMA_DICR_FLAGS,
        .ro = ~(PS2_IOP_DMA_DICR_WRITE | PS2_IOP_DMA_DICR_FLAGS),
        .post_read = ps2_iop_dma_dicr1_post_read,
        .post_write = ps2_iop_dma_dicr_post_write,
    },
};

static const RegisterAccessInfo ps2_iop_dma_bank2_regs_info[] = {
    IOP_DMA_MADR(0), IOP_DMA_BCR(0), IOP_DMA_CHCR(0), IOP_DMA_TADR(0),
    IOP_DMA_MADR(1), IOP_DMA_BCR(1), IOP_DMA_CHCR(1), IOP_DMA_TADR(1),
    IOP_DMA_MADR(2), IOP_DMA_BCR(2), IOP_DMA_CHCR(2), IOP_DMA_TADR(2),
    IOP_DMA_MADR(3), IOP_DMA_BCR(3), IOP_DMA_CHCR(3), IOP_DMA_TADR(3),
    IOP_DMA_MADR(4), IOP_DMA_BCR(4), IOP_DMA_CHCR(4), IOP_DMA_TADR(4),
    IOP_DMA_MADR(5), IOP_DMA_BCR(5), IOP_DMA_CHCR(5), IOP_DMA_TADR(5),
    IOP_DMA_MADR(6), IOP_DMA_BCR(6), IOP_DMA_CHCR(6), IOP_DMA_TADR(6),
    {
        .name = "DPCR2",
        .addr = A_DPCR,
        .reset = PS2_IOP_DMA_DPCR_RESET,
    }, {
        .name = "DICR2",
        .addr = A_DICR,
        .w1c = PS2_IOP_DMA_DICR2_FLAGS,
        .ro = ~(PS2_IOP_DMA_DICR2_WRITE | PS2_IOP_DMA_DICR2_FLAGS),
        .post_write = ps2_iop_dma_dicr_post_write,
    }, {
        /* Stored only: channels run regardless of DMACEN/DMACINTEN. */
        .name = "DMACEN",
        .addr = A_DMACEN,
        .ro = ~1u,
    }, {
        .name = "DMACINTEN",
        .addr = A_DMACINTEN,
    },
};

static uint64_t ps2_iop_dma_bank_read(void *opaque, int bank,
                                      hwaddr addr, unsigned int size)
{
    RegisterInfoArray *reg_array = opaque;
    PS2IOPDMAState *s = PS2_IOP_DMA(reg_array->r[0]->opaque);
    RegisterInfo *reg = &s->regs_info[bank][addr / 4];
    uint32_t value = 0;

    if (!reg->access) {
        qemu_log_mask(LOG_GUEST_ERROR, "%s: invalid offset 0x%" HWADDR_PRIx
                      " of bank %d\n", __func__, addr & ~3, bank + 1);
    } else {
        value = register_read(reg, UINT32_MAX,
                              reg_array->prefix, reg_array->debug);
    }
    value = extract32(value, (addr & 3) * 8, size * 8);
    trace_ps2_iop_dma_read(bank + 1, addr, size, value);
    return value;
}

static void ps2_iop_dma_bank_write(void *opaque, int bank, hwaddr addr,
                                   uint64_t value, unsigned int size)
{
    RegisterInfoArray *reg_array = opaque;
    PS2IOPDMAState *s = PS2_IOP_DMA(reg_array->r[0]->opaque);
    RegisterInfo *reg = &s->regs_info[bank][addr / 4];
    unsigned int shift = (addr & 3) * 8;
    uint32_t we = MAKE_64BIT_MASK(shift, size * 8);

    trace_ps2_iop_dma_write(bank + 1, addr, size, value);
    if (!reg->access) {
        qemu_log_mask(LOG_GUEST_ERROR, "%s: invalid offset 0x%" HWADDR_PRIx
                      " of bank %d\n", __func__, addr & ~3, bank + 1);
        return;
    }
    register_write(reg, value << shift, we,
                   reg_array->prefix, reg_array->debug);
}

static uint64_t ps2_iop_dma_bank1_read(void *opaque, hwaddr addr,
                                       unsigned int size)
{
    return ps2_iop_dma_bank_read(opaque, 0, addr, size);
}

static void ps2_iop_dma_bank1_write(void *opaque, hwaddr addr, uint64_t value,
                                    unsigned int size)
{
    ps2_iop_dma_bank_write(opaque, 0, addr, value, size);
}

static uint64_t ps2_iop_dma_bank2_read(void *opaque, hwaddr addr,
                                       unsigned int size)
{
    return ps2_iop_dma_bank_read(opaque, 1, addr, size);
}

static void ps2_iop_dma_bank2_write(void *opaque, hwaddr addr, uint64_t value,
                                    unsigned int size)
{
    ps2_iop_dma_bank_write(opaque, 1, addr, value, size);
}

static const MemoryRegionOps ps2_iop_dma_ops[2] = {
    {
        .read = ps2_iop_dma_bank1_read,
        .write = ps2_iop_dma_bank1_write,
        .endianness = DEVICE_LITTLE_ENDIAN,
        .impl = {
            .min_access_size = 1,
            .max_access_size = 4,
        },
        .valid = {
            .min_access_size = 1,
            .max_access_size = 4,
        },
    },
    {
        .read = ps2_iop_dma_bank2_read,
        .write = ps2_iop_dma_bank2_write,
        .endianness = DEVICE_LITTLE_ENDIAN,
        .impl = {
            .min_access_size = 1,
            .max_access_size = 4,
        },
        .valid = {
            .min_access_size = 1,
            .max_access_size = 4,
        },
    },
};

static void ps2_iop_dma_reset_hold(Object *obj, ResetType type)
{
    PS2IOPDMAState *s = PS2_IOP_DMA(obj);

    for (int i = 0; i < PS2_IOP_DMA_NUM_SLOTS; i++) {
        s->ch[i].running = false;
    }
    for (int bank = 0; bank < 2; bank++) {
        for (int r = 0; r < PS2_IOP_DMA_BANK_R_MAX; r++) {
            register_reset(&s->regs_info[bank][r]);
        }
    }
    ps2_iop_dma_update_irq(s);
}

static int ps2_iop_dma_post_load(void *opaque, int version_id)
{
    PS2IOPDMAState *s = opaque;

    if (s->ch[PS2_IOP_DMA_NUM_CHANNELS].running ||
        (s->regs[1][R_DMACEN] & ~1u) ||
        (s->regs[0][R_DICR] &
         ~(PS2_IOP_DMA_DICR_FLAGS | PS2_IOP_DMA_DICR_WRITE)) ||
        (s->regs[1][R_DICR] &
         ~(PS2_IOP_DMA_DICR2_FLAGS | PS2_IOP_DMA_DICR2_WRITE))) {
        return -EINVAL;
    }
    for (int i = 0; i < PS2_IOP_DMA_NUM_SLOTS; i++) {
        if ((*ps2_iop_dma_ch_reg(s, i, PS2_IOP_DMA_MADR) |
             *ps2_iop_dma_ch_reg(s, i, PS2_IOP_DMA_TADR)) &
            ~PS2_IOP_DMA_ADDR_MASK) {
            return -EINVAL;
        }
    }
    return 0;
}

static void ps2_iop_dma_init(Object *obj)
{
    PS2IOPDMAState *s = PS2_IOP_DMA(obj);
    static const RegisterAccessInfo *const bank_info[2] = {
        ps2_iop_dma_bank1_regs_info,
        ps2_iop_dma_bank2_regs_info,
    };
    static const int bank_num[2] = {
        ARRAY_SIZE(ps2_iop_dma_bank1_regs_info),
        ARRAY_SIZE(ps2_iop_dma_bank2_regs_info),
    };

    for (int i = 0; i < ARRAY_SIZE(s->iomem); i++) {
        g_autofree char *name = g_strdup_printf(TYPE_PS2_IOP_DMA "%d", i + 1);
        RegisterInfoArray *reg_array;

        reg_array = register_init_block32(DEVICE(obj), bank_info[i],
                                          bank_num[i], s->regs_info[i],
                                          s->regs[i], &ps2_iop_dma_ops[i],
                                          false, 0);
        memory_region_init_io(&s->iomem[i], obj, &ps2_iop_dma_ops[i],
                              reg_array, name, PS2_IOP_DMA_BANK_SIZE);
        sysbus_init_mmio(SYS_BUS_DEVICE(obj), &s->iomem[i]);
    }
    sysbus_init_irq(SYS_BUS_DEVICE(obj), &s->irq);
}

static const VMStateDescription vmstate_ps2_iop_dma_channel = {
    .name = TYPE_PS2_IOP_DMA "/channel",
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_BOOL(running, PS2IOPDMAChannel),
        VMSTATE_END_OF_LIST()
    },
};

static const VMStateDescription vmstate_ps2_iop_dma = {
    .name = TYPE_PS2_IOP_DMA,
    .version_id = 1,
    .minimum_version_id = 1,
    .post_load = ps2_iop_dma_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_STRUCT_ARRAY(ch, PS2IOPDMAState, PS2_IOP_DMA_NUM_SLOTS, 1,
                             vmstate_ps2_iop_dma_channel, PS2IOPDMAChannel),
        VMSTATE_UINT32_2DARRAY(regs, PS2IOPDMAState, 2, PS2_IOP_DMA_BANK_R_MAX),
        VMSTATE_END_OF_LIST()
    },
};

static void ps2_iop_dma_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    ResettableClass *rc = RESETTABLE_CLASS(klass);

    dc->desc = "Sony PlayStation 2 IOP DMA controller";
    rc->phases.hold = ps2_iop_dma_reset_hold;
    dc->vmsd = &vmstate_ps2_iop_dma;
}

static const TypeInfo ps2_iop_dma_types[] = {
    {
        .name = TYPE_PS2_IOP_DMA,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(PS2IOPDMAState),
        .instance_init = ps2_iop_dma_init,
        .class_init = ps2_iop_dma_class_init,
    },
};

DEFINE_TYPES(ps2_iop_dma_types);
