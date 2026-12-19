/*
 * Sony PlayStation 2 I/O processor DMA controller
 *
 * Copyright (c) 2026 Process Mission
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "hw/dma/ps2_iop_dma.h"
#include "hw/core/irq.h"
#include "hw/core/resettable.h"
#include "migration/vmstate.h"
#include "qemu/bitops.h"
#include "qemu/log.h"
#include "qemu/module.h"
#include "trace.h"

#define PS2_IOP_DMA_DICR_FORCE      BIT(15)
#define PS2_IOP_DMA_DICR_MASK_SHIFT 16
#define PS2_IOP_DMA_DICR_MASTER     BIT(23)
#define PS2_IOP_DMA_DICR_FLAG_SHIFT 24
#define PS2_IOP_DMA_DICR_FLAGS      0x7f000000
#define PS2_IOP_DMA_DICR2_FLAGS     0x3f000000
#define PS2_IOP_DMA_DICR_WRITE      0x00ffffff
#define PS2_IOP_DMA_DICR2_WRITE     0x003f1fff
#define PS2_IOP_DMA_DICR_IRQ        BIT(31)

static uint32_t ps2_iop_dma_dicr_flags(int bank)
{
    return bank ? PS2_IOP_DMA_DICR2_FLAGS : PS2_IOP_DMA_DICR_FLAGS;
}

static uint32_t ps2_iop_dma_dicr_write_mask(int bank)
{
    return bank ? PS2_IOP_DMA_DICR2_WRITE : PS2_IOP_DMA_DICR_WRITE;
}

static int ps2_iop_dma_bank(int ch)
{
    return ch / PS2_IOP_DMA_BANK_CHANNELS;
}

static int ps2_iop_dma_index(int ch)
{
    return ch % PS2_IOP_DMA_BANK_CHANNELS;
}

/*
 * DICR bit 23 enables the interrupts of both banks.  Per ps2tek, the
 * combined line is DICR.15 || (DICR.23 && ((DICR | DICR2) & FLAGS)).
 * Note that DICR bits 0..6 (slice/chain interrupts) and DICR2 bits 0..12
 * (tag IQE interrupts) are stored only.
 */
static bool ps2_iop_dma_irq_level(PS2IOPDMAState *s)
{
    return (s->dicr[0] & PS2_IOP_DMA_DICR_FORCE) ||
           ((s->dicr[0] & PS2_IOP_DMA_DICR_MASTER) &&
            ((s->dicr[0] & PS2_IOP_DMA_DICR_FLAGS) ||
             (s->dicr[1] & PS2_IOP_DMA_DICR2_FLAGS)));
}

static void ps2_iop_dma_update_irq(PS2IOPDMAState *s)
{
    bool level = ps2_iop_dma_irq_level(s);

    trace_ps2_iop_dma_irq(s->dicr[0], s->dicr[1], level);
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
    return s->ch[ch].madr;
}

uint32_t ps2_iop_dma_channel_bcr(PS2IOPDMAState *s, int ch)
{
    assert(ch >= 0 && ch < PS2_IOP_DMA_NUM_CHANNELS);
    return s->ch[ch].bcr;
}

uint32_t ps2_iop_dma_channel_chcr(PS2IOPDMAState *s, int ch)
{
    assert(ch >= 0 && ch < PS2_IOP_DMA_NUM_CHANNELS);
    return s->ch[ch].chcr;
}

uint32_t ps2_iop_dma_channel_tadr(PS2IOPDMAState *s, int ch)
{
    assert(ch >= 0 && ch < PS2_IOP_DMA_NUM_CHANNELS);
    return s->ch[ch].tadr;
}

void ps2_iop_dma_channel_set_madr(PS2IOPDMAState *s, int ch, uint32_t madr)
{
    assert(ch >= 0 && ch < PS2_IOP_DMA_NUM_CHANNELS);
    s->ch[ch].madr = madr & PS2_IOP_DMA_ADDR_MASK;
}

void ps2_iop_dma_channel_set_tadr(PS2IOPDMAState *s, int ch, uint32_t tadr)
{
    assert(ch >= 0 && ch < PS2_IOP_DMA_NUM_CHANNELS);
    s->ch[ch].tadr = tadr & PS2_IOP_DMA_ADDR_MASK;
}

void ps2_iop_dma_channel_done(PS2IOPDMAState *s, int ch)
{
    int bank, i;

    assert(ch >= 0 && ch < PS2_IOP_DMA_NUM_CHANNELS);
    bank = ps2_iop_dma_bank(ch);
    i = ps2_iop_dma_index(ch);
    trace_ps2_iop_dma_done(ch);
    s->ch[ch].running = false;
    s->ch[ch].chcr &= ~PS2_IOP_DMA_CHCR_START;
    /* The SIF channels flag their end whatever the mask. */
    if ((s->dicr[bank] & BIT(PS2_IOP_DMA_DICR_MASK_SHIFT + i)) ||
        ch == PS2_IOP_DMA_SIF0 || ch == PS2_IOP_DMA_SIF1) {
        s->dicr[bank] |= BIT(PS2_IOP_DMA_DICR_FLAG_SHIFT + i);
    }
    ps2_iop_dma_update_irq(s);
}

void ps2_iop_dma_bus_error(PS2IOPDMAState *s, int ch)
{
    assert(ch >= 0 && ch < PS2_IOP_DMA_NUM_CHANNELS);
    s->ch[ch].running = false;
    s->ch[ch].chcr &= ~PS2_IOP_DMA_CHCR_START;
    s->dicr[0] |= PS2_IOP_DMA_DICR_FORCE;
    ps2_iop_dma_update_irq(s);
}

static void ps2_iop_dma_start(PS2IOPDMAState *s, int ch)
{
    PS2IOPDMAChannel *c = &s->ch[ch];

    trace_ps2_iop_dma_start(ch, c->madr, c->bcr, c->chcr, c->tadr);
    c->running = true;
    if (c->ops && c->ops->start) {
        c->ops->start(c->opaque);
    } else {
        qemu_log_mask(LOG_UNIMP, "%s: channel %d has no peripheral\n",
                      __func__, ch);
        ps2_iop_dma_channel_done(s, ch);
    }
}

static uint32_t ps2_iop_dma_read_reg(PS2IOPDMAState *s, int bank, hwaddr addr,
                                     bool quiet)
{
    PS2IOPDMAChannel *c;

    switch (addr) {
    case PS2_IOP_DMA_DPCR:
        return s->dpcr[bank];
    case PS2_IOP_DMA_DICR:
        if (bank) {
            return s->dicr[1];
        }
        return s->dicr[0] |
               (ps2_iop_dma_irq_level(s) ? PS2_IOP_DMA_DICR_IRQ : 0);
    case PS2_IOP_DMA_DMACEN:
    case PS2_IOP_DMA_DMACINTEN:
        if (!bank) {
            break;
        }
        return addr == PS2_IOP_DMA_DMACEN ? s->dmacen : s->dmacinten;
    default:
        c = &s->ch[bank * PS2_IOP_DMA_BANK_CHANNELS + addr / 16];
        switch (addr & 0xf) {
        case PS2_IOP_DMA_MADR:
            return c->madr;
        case PS2_IOP_DMA_BCR:
            return c->bcr;
        case PS2_IOP_DMA_CHCR:
            return c->chcr;
        case PS2_IOP_DMA_TADR:
            return c->tadr;
        }
    }
    if (!quiet) {
        qemu_log_mask(LOG_GUEST_ERROR, "%s: invalid offset 0x%" HWADDR_PRIx
                      " of bank %d\n", __func__, addr, bank + 1);
    }
    return 0;
}

static void ps2_iop_dma_write(PS2IOPDMAState *s, int bank, hwaddr addr,
                              uint32_t value)
{
    uint32_t flags = ps2_iop_dma_dicr_flags(bank);
    uint32_t wmask = ps2_iop_dma_dicr_write_mask(bank);
    PS2IOPDMAChannel *c;
    int ch;

    switch (addr) {
    case PS2_IOP_DMA_DPCR:
        s->dpcr[bank] = value;
        return;
    case PS2_IOP_DMA_DICR:
        /* Writing 1 to a flag clears it. */
        s->dicr[bank] = (s->dicr[bank] & flags) | (value & wmask);
        s->dicr[bank] &= ~(value & flags);
        ps2_iop_dma_update_irq(s);
        return;
    case PS2_IOP_DMA_DMACEN:
    case PS2_IOP_DMA_DMACINTEN:
        if (!bank) {
            break;
        }
        /* They are only stored: the channels run whatever they say. */
        if (addr == PS2_IOP_DMA_DMACEN) {
            s->dmacen = value & 1;
        } else {
            s->dmacinten = value;
        }
        return;
    default:
        ch = bank * PS2_IOP_DMA_BANK_CHANNELS + addr / 16;
        c = &s->ch[ch];
        if (c->running && !((addr & 0xf) == PS2_IOP_DMA_CHCR &&
                            !(value & PS2_IOP_DMA_CHCR_START))) {
            qemu_log_mask(LOG_GUEST_ERROR, "%s: write to active channel %d "
                          "offset 0x%" HWADDR_PRIx "\n", __func__, ch, addr);
            return;
        }
        switch (addr & 0xf) {
        case PS2_IOP_DMA_MADR:
            c->madr = value & PS2_IOP_DMA_ADDR_MASK;
            return;
        case PS2_IOP_DMA_BCR:
            c->bcr = value;
            return;
        case PS2_IOP_DMA_CHCR:
            c->chcr = value;
            /* A channel starts when its DPCR enable bit is set. */
            if (!(value & PS2_IOP_DMA_CHCR_START)) {
                if (c->running) {
                    c->running = false;
                    if (c->ops && c->ops->stop) {
                        c->ops->stop(c->opaque);
                    }
                }
            } else if (!c->running && ch < PS2_IOP_DMA_NUM_CHANNELS &&
                       (s->dpcr[bank] & (8u << (ps2_iop_dma_index(ch) * 4)))) {
                ps2_iop_dma_start(s, ch);
            }
            return;
        case PS2_IOP_DMA_TADR:
            c->tadr = value & PS2_IOP_DMA_ADDR_MASK;
            return;
        }
    }
    qemu_log_mask(LOG_GUEST_ERROR, "%s: invalid offset 0x%" HWADDR_PRIx
                  " of bank %d\n", __func__, addr, bank + 1);
}

static uint64_t ps2_iop_dma_bank_read(PS2IOPDMAState *s, int bank,
                                      hwaddr addr, unsigned int size)
{
    uint32_t value = ps2_iop_dma_read_reg(s, bank, addr & ~3, false);

    value = extract32(value, (addr & 3) * 8, size * 8);
    trace_ps2_iop_dma_read(bank + 1, addr, size, value);
    return value;
}

/* A narrow write keeps the other bytes, without setting DICR flags. */
static void ps2_iop_dma_bank_write(PS2IOPDMAState *s, int bank, hwaddr addr,
                                   uint64_t value, unsigned int size)
{
    uint32_t old = 0;

    if (size < 4) {
        old = ps2_iop_dma_read_reg(s, bank, addr & ~3, true);
        if ((addr & ~3) == PS2_IOP_DMA_DICR) {
            old &= ~(ps2_iop_dma_dicr_flags(bank) | PS2_IOP_DMA_DICR_IRQ);
        }
        value = deposit32(old, (addr & 3) * 8, size * 8, value);
    }
    trace_ps2_iop_dma_write(bank + 1, addr, size, value);
    ps2_iop_dma_write(s, bank, addr & ~3, value);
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
        s->ch[i].madr = 0;
        s->ch[i].bcr = 0;
        s->ch[i].chcr = 0;
        s->ch[i].tadr = 0;
        s->ch[i].running = false;
    }
    for (int i = 0; i < ARRAY_SIZE(s->dpcr); i++) {
        s->dpcr[i] = PS2_IOP_DMA_DPCR_RESET;
        s->dicr[i] = 0;
    }
    s->dmacen = 0;
    s->dmacinten = 0;
    ps2_iop_dma_update_irq(s);
}

static int ps2_iop_dma_post_load(void *opaque, int version_id)
{
    PS2IOPDMAState *s = opaque;

    if (s->ch[PS2_IOP_DMA_NUM_CHANNELS].running ||
        (s->dmacen & ~1) ||
        (s->dicr[0] & ~(PS2_IOP_DMA_DICR_FLAGS | PS2_IOP_DMA_DICR_WRITE)) ||
        (s->dicr[1] & ~(PS2_IOP_DMA_DICR2_FLAGS | PS2_IOP_DMA_DICR2_WRITE))) {
        return -EINVAL;
    }
    for (int i = 0; i < PS2_IOP_DMA_NUM_SLOTS; i++) {
        if ((s->ch[i].madr | s->ch[i].tadr) & ~PS2_IOP_DMA_ADDR_MASK) {
            return -EINVAL;
        }
    }
    return 0;
}

static void ps2_iop_dma_init(Object *obj)
{
    PS2IOPDMAState *s = PS2_IOP_DMA(obj);

    for (int i = 0; i < ARRAY_SIZE(s->iomem); i++) {
        g_autofree char *name = g_strdup_printf(TYPE_PS2_IOP_DMA "%d", i + 1);

        memory_region_init_io(&s->iomem[i], obj, &ps2_iop_dma_ops[i], s,
                              name, PS2_IOP_DMA_BANK_SIZE);
        sysbus_init_mmio(SYS_BUS_DEVICE(obj), &s->iomem[i]);
    }
    sysbus_init_irq(SYS_BUS_DEVICE(obj), &s->irq);
}

static const VMStateDescription vmstate_ps2_iop_dma_channel = {
    .name = TYPE_PS2_IOP_DMA "/channel",
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(madr, PS2IOPDMAChannel),
        VMSTATE_UINT32(bcr, PS2IOPDMAChannel),
        VMSTATE_UINT32(chcr, PS2IOPDMAChannel),
        VMSTATE_UINT32(tadr, PS2IOPDMAChannel),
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
        VMSTATE_UINT32_ARRAY(dpcr, PS2IOPDMAState, 2),
        VMSTATE_UINT32_ARRAY(dicr, PS2IOPDMAState, 2),
        VMSTATE_UINT32(dmacen, PS2IOPDMAState),
        VMSTATE_UINT32(dmacinten, PS2IOPDMAState),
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
