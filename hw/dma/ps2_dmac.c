/*
 * Sony PlayStation 2 Emotion Engine DMA controller (DMAC)
 *
 * Ten channels move quadwords between main RAM and the EE peripherals.
 * When the guest sets CHCR.STR, memory-to-peripheral channels walk normal
 * or source-chain mode synchronously and hand each block to the attached
 * peripheral, stalling while it is full.  Peripheral-to-memory channels
 * are fed by the peripheral itself.
 *
 * D_CTRL.STD, D_CTRL.MFD/RBSR/RBOR (MFIFO), D_SQWC (interleave mode),
 * D_CTRL.RELE/RCYC, D_CTRL.DMAE gating, D_ENABLEW.16 disabling and D_PCR
 * channel gating are stored only and log LOG_UNIMP when used.
 *
 * Copyright (c) 2026 Process Mission
 * Copyright (c) 2026 Mig Yang <temashking@foxmail.com>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "hw/dma/ps2_dmac.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-properties.h"
#include "hw/core/register.h"
#include "hw/core/resettable.h"
#include "migration/vmstate.h"
#include "qapi/error.h"
#include "qemu/log.h"
#include "qemu/module.h"
#include "system/dma.h"
#include "trace.h"

REG32(CHCR, PS2_DMAC_CHCR)
    FIELD(CHCR, DIR, 0, 1)
    FIELD(CHCR, MOD, 2, 2)
    FIELD(CHCR, ASP, 4, 2)
    FIELD(CHCR, TTE, 6, 1)
    FIELD(CHCR, TIE, 7, 1)
    FIELD(CHCR, STR, 8, 1)
REG32(MADR, PS2_DMAC_MADR)
REG32(QWC, PS2_DMAC_QWC)
REG32(TADR, PS2_DMAC_TADR)
REG32(ASR0, PS2_DMAC_ASR0)
REG32(ASR1, PS2_DMAC_ASR1)
REG32(SADR, PS2_DMAC_SADR)

REG32(D_CTRL, PS2_DMAC_D_CTRL)
    FIELD(D_CTRL, DMAE, 0, 1)
    FIELD(D_CTRL, MFD, 2, 2)
    FIELD(D_CTRL, STS, 4, 2)
    FIELD(D_CTRL, STD, 6, 2)
REG32(D_STAT, PS2_DMAC_D_STAT)
REG32(D_PCR, PS2_DMAC_D_PCR)
REG32(D_SQWC, PS2_DMAC_D_SQWC)
REG32(D_RBSR, PS2_DMAC_D_RBSR)
REG32(D_RBOR, PS2_DMAC_D_RBOR)
REG32(D_STADR, PS2_DMAC_D_STADR)

REG32(D_ENABLER, PS2_DMAC_D_ENABLER)
REG32(D_ENABLEW, PS2_DMAC_D_ENABLEW)

/* Offsets of the channel register blocks from 0x10008000. */
static const hwaddr ps2_dmac_chan_base[PS2_DMAC_NUM_CHANNELS] = {
    [PS2_DMAC_VIF0] = 0x0000,
    [PS2_DMAC_VIF1] = 0x1000,
    [PS2_DMAC_GIF] = 0x2000,
    [PS2_DMAC_FROM_IPU] = 0x3000,
    [PS2_DMAC_TO_IPU] = 0x3400,
    [PS2_DMAC_SIF0] = 0x4000,
    [PS2_DMAC_SIF1] = 0x4400,
    [PS2_DMAC_SIF2] = 0x4800,
    [PS2_DMAC_FROM_SPR] = 0x5000,
    [PS2_DMAC_TO_SPR] = 0x5400,
};

/* Source chain tag IDs. */
enum {
    PS2_DMA_TAG_REFE = 0,
    PS2_DMA_TAG_CNT = 1,
    PS2_DMA_TAG_NEXT = 2,
    PS2_DMA_TAG_REF = 3,
    PS2_DMA_TAG_REFS = 4,
    PS2_DMA_TAG_CALL = 5,
    PS2_DMA_TAG_RET = 6,
    PS2_DMA_TAG_END = 7,
};

/* Destination chain tag IDs, besides CNT and END. */
#define PS2_DMA_TAG_CNTS        0

/* The channel of each D_CTRL.STS value, which sets D_STADR. */
static const int ps2_dmac_stall_source[4] = {
    -1, PS2_DMAC_SIF0, PS2_DMAC_FROM_SPR, PS2_DMAC_FROM_IPU,
};

/* Upper bound on chain tags per transfer, to stop runaway loops. */
#define PS2_DMAC_MAX_TAGS       65536

static int ps2_dmac_channel_from_reg(PS2DMACState *s, RegisterInfo *reg)
{
    for (int i = 0; i < PS2_DMAC_NUM_CHANNELS; i++) {
        if (reg >= s->ch[i].regs_info &&
            reg < s->ch[i].regs_info + PS2_DMAC_CH_R_MAX) {
            return i;
        }
    }
    g_assert_not_reached();
}

static uint32_t *ps2_dmac_asr(PS2DMACChannel *c, unsigned int idx)
{
    return &c->regs[idx ? R_ASR1 : R_ASR0];
}

static void ps2_dmac_update_irq(PS2DMACState *s)
{
    uint32_t stat = s->global_regs[R_D_STAT];
    uint32_t pcr = s->global_regs[R_D_PCR];
    uint32_t pending = stat & (stat >> 16) & 0x7fff;
    /* A bus error interrupts regardless of the mask. */
    bool level = pending || (stat & 0x8000);

    trace_ps2_dmac_irq(stat, level);
    qemu_set_irq(s->irq, level);
    /* CPCOND0: every channel in D_PCR CPC has its D_STAT CIS bit set. */
    qemu_set_irq(s->cpcond0, ((stat | ~pcr) & 0x3ff) == 0x3ff);
}

void ps2_dmac_set_channel_ops(PS2DMACState *s, int ch,
                              const PS2DMACChannelOps *ops, void *opaque)
{
    s->ch[ch].ops = ops;
    s->ch[ch].opaque = opaque;
}

bool ps2_dmac_channel_active(PS2DMACState *s, int ch)
{
    return s->ch[ch].regs[R_CHCR] & R_CHCR_STR_MASK;
}

uint32_t ps2_dmac_channel_qwc(PS2DMACState *s, int ch)
{
    return s->ch[ch].regs[R_QWC];
}

void ps2_dmac_channel_done(PS2DMACState *s, int ch)
{
    s->ch[ch].regs[R_CHCR] &= ~R_CHCR_STR_MASK;
    s->ch[ch].regs[R_QWC] = 0;
    s->global_regs[R_D_STAT] |= 1u << ch;
    ps2_dmac_update_irq(s);
}

void ps2_dmac_bus_error(PS2DMACState *s, int ch, uint32_t addr)
{
    qemu_log_mask(LOG_GUEST_ERROR, "%s: channel %d bus error at 0x%08x\n",
                  __func__, ch, addr);
    s->ch[ch].regs[R_CHCR] &= ~R_CHCR_STR_MASK;
    s->global_regs[R_D_STAT] |= 1u << 15;
    ps2_dmac_update_irq(s);
}

/* Move whole quadwords between a buffer and RAM or the scratchpad. */
MemTxResult ps2_dmac_rw(PS2DMACState *s, uint32_t addr, void *buf,
                        uint32_t len, bool is_write)
{
    DMADirection dir = is_write ? DMA_DIRECTION_FROM_DEVICE
                                : DMA_DIRECTION_TO_DEVICE;
    MemTxResult res = MEMTX_OK;

    assert(QEMU_IS_ALIGNED(len, 16));
    if (!(addr & PS2_DMAC_ADDR_SPR)) {
        return dma_memory_rw(&s->as, addr & ~0xf, buf, len, dir,
                             MEMTXATTRS_UNSPECIFIED);
    }
    for (uint32_t i = 0; i < len;) {
        uint32_t off = (addr + i) & PS2_DMAC_SPR_MASK;
        uint32_t n = MIN(len - i, PS2_DMAC_SPR_SIZE - off);

        res |= dma_memory_rw(&s->as, PS2_DMAC_ADDR_SPR | off,
                             (uint8_t *)buf + i, n, dir,
                             MEMTXATTRS_UNSPECIFIED);
        i += n;
    }
    return res;
}

static bool ps2_dmac_send(PS2DMACState *s, int ch, uint32_t addr,
                          uint32_t qwc)
{
    PS2DMACChannel *c = &s->ch[ch];
    uint32_t len = qwc * 16;
    g_autofree uint8_t *buf = NULL;

    if (!qwc) {
        return true;
    }

    buf = g_malloc(len);
    if (ps2_dmac_rw(s, addr, buf, len, false) != MEMTX_OK) {
        ps2_dmac_bus_error(s, ch, addr);
        return false;
    }
    if (c->ops && c->ops->sink) {
        c->ops->sink(c->opaque, buf, len);
    }
    return true;
}

/* The bytes the peripheral of a memory-to-peripheral channel takes now. */
static uint32_t ps2_dmac_space(PS2DMACChannel *c)
{
    if (c->ops && c->ops->space) {
        return c->ops->space(c->opaque);
    }
    return UINT32_MAX;
}

/*
 * Send the block at MADR as far as the peripheral takes it.  Return
 * whether the block is complete.
 */
static bool ps2_dmac_send_block(PS2DMACState *s, int ch)
{
    PS2DMACChannel *c = &s->ch[ch];

    while (c->regs[R_QWC]) {
        uint32_t qwc = MIN(c->regs[R_QWC], ps2_dmac_space(c) / 16);

        if (!qwc || !ps2_dmac_send(s, ch, c->regs[R_MADR], qwc)) {
            return false;
        }
        c->regs[R_MADR] += qwc * 16;
        c->regs[R_QWC] -= qwc;
    }
    return true;
}

static void ps2_dmac_run_chain(PS2DMACState *s, int ch)
{
    PS2DMACChannel *c = &s->ch[ch];

    /*
     * A residual normal-mode block goes first.  A stalled transfer
     * finishes the block of its last tag, which may end it.
     */
    if (c->regs[R_QWC]) {
        if (!ps2_dmac_send_block(s, ch)) {
            return;
        }
        if (s->tag_end & BIT(ch)) {
            ps2_dmac_channel_done(s, ch);
            return;
        }
    }

    for (int n = 0; n < PS2_DMAC_MAX_TAGS; n++) {
        uint64_t tag[2];
        uint32_t qwc, id, addr, asp, data;
        bool tte = FIELD_EX32(c->regs[R_CHCR], CHCR, TTE) &&
                   c->ops && c->ops->sink;
        bool end = false;

        if (tte && ps2_dmac_space(c) < 8) {
            return;
        }
        if (ps2_dmac_rw(s, c->regs[R_TADR], tag, sizeof(tag),
                        false) != MEMTX_OK) {
            ps2_dmac_bus_error(s, ch, c->regs[R_TADR]);
            return;
        }
        tag[0] = le64_to_cpu(tag[0]);
        qwc = extract64(tag[0], 0, 16);
        id = extract64(tag[0], 28, 3);
        addr = extract64(tag[0], 32, 32) & ~0xf;
        c->regs[R_CHCR] = deposit32(c->regs[R_CHCR], 16, 16,
                                    extract64(tag[0], 16, 16));
        asp = FIELD_EX32(c->regs[R_CHCR], CHCR, ASP);

        if (tte) {
            c->ops->sink(c->opaque, (uint8_t *)&tag[1], 8);
        }

        data = c->regs[R_TADR] + 16;
        switch (id) {
        case PS2_DMA_TAG_REFE:
            data = addr;
            c->regs[R_TADR] += 16;
            end = true;
            break;
        case PS2_DMA_TAG_CNT:
            c->regs[R_TADR] = data + qwc * 16;
            break;
        case PS2_DMA_TAG_NEXT:
            c->regs[R_TADR] = addr;
            break;
        case PS2_DMA_TAG_REF:
        case PS2_DMA_TAG_REFS:
            data = addr;
            c->regs[R_TADR] += 16;
            break;
        case PS2_DMA_TAG_CALL:
            if (asp >= 2) {
                ps2_dmac_bus_error(s, ch, c->regs[R_TADR]);
                return;
            }
            *ps2_dmac_asr(c, asp++) = data + qwc * 16;
            c->regs[R_TADR] = addr;
            break;
        case PS2_DMA_TAG_RET:
            if (asp) {
                c->regs[R_TADR] = *ps2_dmac_asr(c, --asp);
            } else {
                end = true;
            }
            break;
        case PS2_DMA_TAG_END:
            end = true;
            break;
        }
        c->regs[R_CHCR] = FIELD_DP32(c->regs[R_CHCR], CHCR, ASP, asp);
        if ((tag[0] >> 31 & 1) && FIELD_EX32(c->regs[R_CHCR], CHCR, TIE)) {
            end = true;
        }
        s->tag_end = deposit32(s->tag_end, ch, 1, end);

        c->regs[R_MADR] = data;
        c->regs[R_QWC] = qwc;
        if (!ps2_dmac_send_block(s, ch)) {
            return;
        }
        if (end) {
            ps2_dmac_channel_done(s, ch);
            return;
        }
    }

    qemu_log_mask(LOG_GUEST_ERROR, "%s: channel %d chain does not end\n",
                  __func__, ch);
    ps2_dmac_bus_error(s, ch, c->regs[R_TADR]);
}

static void ps2_dmac_transfer(PS2DMACState *s, int ch)
{
    PS2DMACChannel *c = &s->ch[ch];

    if (s->running & BIT(ch)) {
        s->resume_pending |= BIT(ch);
        return;
    }

    s->running |= BIT(ch);
    do {
        uint32_t mod = c->regs[R_CHCR] & PS2_DMAC_CHCR_MOD;

        s->resume_pending &= ~BIT(ch);
        if (mod == PS2_DMAC_CHCR_MOD_CHAIN) {
            ps2_dmac_run_chain(s, ch);
        } else {
            if (mod == PS2_DMAC_CHCR_MOD_INTERLEAVE) {
                qemu_log_mask(LOG_UNIMP, "%s: channel %d interleave mode is "
                              "treated as normal\n", __func__, ch);
            }
            if (ps2_dmac_send_block(s, ch)) {
                ps2_dmac_channel_done(s, ch);
            }
        }
    } while ((s->resume_pending & BIT(ch)) &&
             (c->regs[R_CHCR] & R_CHCR_STR_MASK));
    s->running &= ~BIT(ch);
    ps2_dmac_update_irq(s);
}

/* Only VIF1 and SIF2 take their direction from CHCR.DIR. */
static bool ps2_dmac_from_memory(PS2DMACState *s, int ch)
{
    switch (ch) {
    case PS2_DMAC_VIF1:
    case PS2_DMAC_SIF2:
        return FIELD_EX32(s->ch[ch].regs[R_CHCR], CHCR, DIR);
    case PS2_DMAC_FROM_IPU:
    case PS2_DMAC_SIF0:
    case PS2_DMAC_FROM_SPR:
        return false;
    default:
        return true;
    }
}

static void ps2_dmac_start(PS2DMACState *s, int ch)
{
    PS2DMACChannel *c = &s->ch[ch];
    uint32_t ctrl = s->global_regs[R_D_CTRL];
    uint32_t pcr = s->global_regs[R_D_PCR];

    if (!FIELD_EX32(ctrl, D_CTRL, DMAE)) {
        qemu_log_mask(LOG_UNIMP, "%s: channel %d started with D_CTRL.DMAE=0\n",
                      __func__, ch);
    }
    if (s->enable_regs[R_D_ENABLEW] & PS2_DMAC_ENABLE_DISABLE) {
        qemu_log_mask(LOG_UNIMP, "%s: channel %d started with D_ENABLEW "
                      "disabled\n", __func__, ch);
    }
    if ((pcr & BIT(31)) && !(pcr & BIT(16 + ch))) {
        qemu_log_mask(LOG_UNIMP, "%s: channel %d started while masked by "
                      "D_PCR\n", __func__, ch);
    }

    if (!ps2_dmac_from_memory(s, ch)) {
        /* Peripheral to memory: wait for the peripheral to deliver. */
        if (c->ops && c->ops->start) {
            c->ops->start(c->opaque);
        }
        return;
    }
    s->tag_end &= ~BIT(ch);
    ps2_dmac_transfer(s, ch);
}

void ps2_dmac_channel_resume(PS2DMACState *s, int ch)
{
    PS2DMACChannel *c = &s->ch[ch];

    if ((c->regs[R_CHCR] & R_CHCR_STR_MASK) && ps2_dmac_from_memory(s, ch)) {
        ps2_dmac_transfer(s, ch);
    }
}

static bool ps2_dmac_is_stall_source(PS2DMACState *s, int ch)
{
    return ps2_dmac_stall_source[FIELD_EX32(s->global_regs[R_D_CTRL],
                                            D_CTRL, STS)] == ch;
}

/* Whether the destination chain tag in CHCR ends the transfer. */
static bool ps2_dmac_dest_tag_end(PS2DMACChannel *c)
{
    uint32_t chcr = c->regs[R_CHCR];

    return extract32(chcr, 28, 3) == PS2_DMA_TAG_END ||
           (extract32(chcr, 31, 1) && FIELD_EX32(chcr, CHCR, TIE));
}

bool ps2_dmac_receive(PS2DMACState *s, int ch, const uint32_t qw[4])
{
    PS2DMACChannel *c = &s->ch[ch];
    bool chain = (c->regs[R_CHCR] & PS2_DMAC_CHCR_MOD) ==
                 PS2_DMAC_CHCR_MOD_CHAIN;
    bool cnts = extract32(c->regs[R_CHCR], 28, 3) == PS2_DMA_TAG_CNTS;
    uint32_t buf[4];

    if (!(c->regs[R_CHCR] & R_CHCR_STR_MASK) || ps2_dmac_from_memory(s, ch)) {
        return false;
    }
    if (!c->regs[R_QWC] && !chain) {
        ps2_dmac_channel_done(s, ch);
        return false;
    }

    if (!c->regs[R_QWC]) {
        /* Without data to go, the quadword is a destination chain tag. */
        c->regs[R_CHCR] = deposit32(c->regs[R_CHCR], 16, 16,
                                    extract32(qw[0], 16, 16));
        c->regs[R_MADR] = qw[1] & ~0xf;
        c->regs[R_QWC] = extract32(qw[0], 0, 16);
        cnts = extract32(qw[0], 28, 3) == PS2_DMA_TAG_CNTS;
        if (cnts && ps2_dmac_is_stall_source(s, ch)) {
            s->global_regs[R_D_STADR] = c->regs[R_MADR];
        }
    } else {
        for (int i = 0; i < 4; i++) {
            buf[i] = cpu_to_le32(qw[i]);
        }
        if (ps2_dmac_rw(s, c->regs[R_MADR], buf, sizeof(buf),
                        true) != MEMTX_OK) {
            ps2_dmac_bus_error(s, ch, c->regs[R_MADR]);
            return false;
        }
        c->regs[R_MADR] += 16;
        c->regs[R_QWC]--;
        if (!c->regs[R_QWC] && (!chain || cnts) &&
            ps2_dmac_is_stall_source(s, ch)) {
            s->global_regs[R_D_STADR] = c->regs[R_MADR];
        }
    }

    if (!c->regs[R_QWC] && (!chain || ps2_dmac_dest_tag_end(c))) {
        ps2_dmac_channel_done(s, ch);
    }
    ps2_dmac_update_irq(s);
    return true;
}

static uint64_t ps2_dmac_chcr_pre_write(RegisterInfo *reg, uint64_t val)
{
    PS2DMACState *s = PS2_DMAC(reg->opaque);
    int ch = ps2_dmac_channel_from_reg(s, reg);
    PS2DMACChannel *c = &s->ch[ch];
    bool was_active = c->regs[R_CHCR] & R_CHCR_STR_MASK;

    c->regs[R_CHCR] = val;
    if (!was_active && (val & R_CHCR_STR_MASK)) {
        ps2_dmac_start(s, ch);
    }
    return c->regs[R_CHCR];
}

static const RegisterAccessInfo ps2_dmac_ch_regs_info[] = {
    {
        .name = "CHCR",
        .addr = A_CHCR,
        .pre_write = ps2_dmac_chcr_pre_write,
    }, {
        .name = "MADR",
        .addr = A_MADR,
        .ro = 0xf,
    }, {
        .name = "QWC",
        .addr = A_QWC,
        .ro = ~0xffffu,
    }, {
        .name = "TADR",
        .addr = A_TADR,
        .ro = 0xf,
    }, {
        .name = "ASR0",
        .addr = A_ASR0,
        .ro = 0xf,
    }, {
        .name = "ASR1",
        .addr = A_ASR1,
        .ro = 0xf,
    }, {
        .name = "SADR",
        .addr = A_SADR,
        .ro = ~0x3ff0u,
    },
};

static uint64_t ps2_dmac_d_ctrl_pre_write(RegisterInfo *reg, uint64_t val)
{
    if (val & (R_D_CTRL_MFD_MASK | R_D_CTRL_STD_MASK)) {
        qemu_log_mask(LOG_UNIMP, "%s: D_CTRL MFIFO/STD 0x%" PRIx64
                      " not modelled\n", __func__, val);
    }
    return val;
}

static uint64_t ps2_dmac_d_stat_pre_write(RegisterInfo *reg, uint64_t val)
{
    PS2DMACState *s = PS2_DMAC(reg->opaque);
    uint32_t old_mask = s->global_regs[R_D_STAT] & 0xffff0000u;

    /* Status bits (15:0) are already W1C; mask bits (31:16) are W1T. */
    return (val & 0xffffu) | (old_mask ^ (val & 0xffff0000u));
}

static void ps2_dmac_irq_post_write(RegisterInfo *reg, uint64_t val)
{
    PS2DMACState *s = PS2_DMAC(reg->opaque);

    if (!device_is_in_reset(DEVICE(s))) {
        ps2_dmac_update_irq(s);
    }
}

static uint64_t ps2_dmac_unimp_nonzero_pre_write(RegisterInfo *reg,
                                                 uint64_t val)
{
    if (val) {
        qemu_log_mask(LOG_UNIMP, "%s: %s is not modelled\n",
                      __func__, reg->access->name);
    }
    return val;
}

static const RegisterAccessInfo ps2_dmac_global_regs_info[] = {
    {
        .name = "D_CTRL",
        .addr = A_D_CTRL,
        .pre_write = ps2_dmac_d_ctrl_pre_write,
    }, {
        .name = "D_STAT",
        .addr = A_D_STAT,
        .w1c = 0xffffu,
        .pre_write = ps2_dmac_d_stat_pre_write,
        .post_write = ps2_dmac_irq_post_write,
    }, {
        .name = "D_PCR",
        .addr = A_D_PCR,
        .post_write = ps2_dmac_irq_post_write,
    }, {
        .name = "D_SQWC",
        .addr = A_D_SQWC,
        .pre_write = ps2_dmac_unimp_nonzero_pre_write,
    }, {
        .name = "D_RBSR",
        .addr = A_D_RBSR,
        .pre_write = ps2_dmac_unimp_nonzero_pre_write,
    }, {
        .name = "D_RBOR",
        .addr = A_D_RBOR,
        .pre_write = ps2_dmac_unimp_nonzero_pre_write,
    }, {
        .name = "D_STADR",
        .addr = A_D_STADR,
    },
};

static uint64_t ps2_dmac_enabler_post_read(RegisterInfo *reg, uint64_t val)
{
    PS2DMACState *s = PS2_DMAC(reg->opaque);

    return s->enable_regs[R_D_ENABLEW];
}

static uint64_t ps2_dmac_enabler_pre_write(RegisterInfo *reg, uint64_t val)
{
    qemu_log_mask(LOG_UNIMP, "%s: unimplemented write to D_ENABLER\n",
                  __func__);
    return val;
}

static const RegisterAccessInfo ps2_dmac_enable_regs_info[] = {
    {
        .name = "D_ENABLER",
        .addr = A_D_ENABLER,
        .ro = UINT32_MAX,
        .post_read = ps2_dmac_enabler_post_read,
        .pre_write = ps2_dmac_enabler_pre_write,
    }, {
        .name = "D_ENABLEW",
        .addr = A_D_ENABLEW,
        .reset = 0x1201,
    },
};

static int ps2_dmac_decode(hwaddr addr, hwaddr *reg)
{
    for (int i = 0; i < PS2_DMAC_NUM_CHANNELS; i++) {
        if (addr >= ps2_dmac_chan_base[i] &&
            addr < ps2_dmac_chan_base[i] + 0x100) {
            *reg = addr - ps2_dmac_chan_base[i];
            return i;
        }
    }
    return -1;
}

static uint64_t ps2_dmac_read(void *opaque, hwaddr addr, unsigned int size)
{
    PS2DMACState *s = opaque;
    hwaddr reg;
    int ch;

    if (addr >= PS2_DMAC_GLOBAL_BASE) {
        return register_read_memory(s->global_reg_array,
                                    addr - PS2_DMAC_GLOBAL_BASE, size);
    }

    ch = ps2_dmac_decode(addr, &reg);
    if (ch < 0) {
        qemu_log_mask(LOG_GUEST_ERROR, "%s: bad offset 0x%" HWADDR_PRIx "\n",
                      __func__, addr);
        return 0;
    }
    return register_read_memory(s->ch[ch].reg_array, reg, size);
}

static void ps2_dmac_write(void *opaque, hwaddr addr, uint64_t value,
                           unsigned int size)
{
    PS2DMACState *s = opaque;
    hwaddr reg;
    int ch;

    trace_ps2_dmac_write(addr, value);
    if (addr >= PS2_DMAC_GLOBAL_BASE) {
        register_write_memory(s->global_reg_array,
                              addr - PS2_DMAC_GLOBAL_BASE, value, size);
        return;
    }

    ch = ps2_dmac_decode(addr, &reg);
    if (ch < 0) {
        qemu_log_mask(LOG_GUEST_ERROR, "%s: bad offset 0x%" HWADDR_PRIx "\n",
                      __func__, addr);
        return;
    }
    register_write_memory(s->ch[ch].reg_array, reg, value, size);
}

static const MemoryRegionOps ps2_dmac_ops = {
    .read = ps2_dmac_read,
    .write = ps2_dmac_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .impl = {
        .min_access_size = 4,
        .max_access_size = 4,
    },
    .valid = {
        .min_access_size = 4,
        .max_access_size = 4,
    },
};

static const MemoryRegionOps ps2_dmac_enable_ops = {
    .read = register_read_memory,
    .write = register_write_memory,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .impl = {
        .min_access_size = 4,
        .max_access_size = 4,
    },
    .valid = {
        .min_access_size = 4,
        .max_access_size = 4,
    },
};

static void ps2_dmac_reset_hold(Object *obj, ResetType type)
{
    PS2DMACState *s = PS2_DMAC(obj);

    for (int i = 0; i < PS2_DMAC_NUM_CHANNELS; i++) {
        for (int r = 0; r < PS2_DMAC_CH_R_MAX; r++) {
            register_reset(&s->ch[i].regs_info[r]);
        }
    }
    for (int r = 0; r < PS2_DMAC_GLOBAL_R_MAX; r++) {
        register_reset(&s->global_regs_info[r]);
    }
    for (int r = 0; r < PS2_DMAC_ENABLE_R_MAX; r++) {
        register_reset(&s->enable_regs_info[r]);
    }
    s->tag_end = 0;
    s->running = 0;
    s->resume_pending = 0;
    ps2_dmac_update_irq(s);
}

static void ps2_dmac_init(Object *obj)
{
    PS2DMACState *s = PS2_DMAC(obj);

    for (int i = 0; i < PS2_DMAC_NUM_CHANNELS; i++) {
        s->ch[i].reg_array = register_init_block32(
            DEVICE(obj), ps2_dmac_ch_regs_info,
            ARRAY_SIZE(ps2_dmac_ch_regs_info),
            s->ch[i].regs_info, s->ch[i].regs, &ps2_dmac_ops, false, 0);
    }
    s->global_reg_array = register_init_block32(
        DEVICE(obj), ps2_dmac_global_regs_info,
        ARRAY_SIZE(ps2_dmac_global_regs_info),
        s->global_regs_info, s->global_regs, &ps2_dmac_ops, false, 0);
    s->enable_reg_array = register_init_block32(
        DEVICE(obj), ps2_dmac_enable_regs_info,
        ARRAY_SIZE(ps2_dmac_enable_regs_info),
        s->enable_regs_info, s->enable_regs, &ps2_dmac_enable_ops, false, 0);

    memory_region_init_io(&s->iomem, obj, &ps2_dmac_ops, s, TYPE_PS2_DMAC,
                          PS2_DMAC_CHAN_SIZE);
    sysbus_init_mmio(SYS_BUS_DEVICE(obj), &s->iomem);
    memory_region_init_io(&s->enable_iomem, obj, &ps2_dmac_enable_ops,
                          s->enable_reg_array, TYPE_PS2_DMAC "-enable",
                          PS2_DMAC_ENABLE_SIZE);
    sysbus_init_mmio(SYS_BUS_DEVICE(obj), &s->enable_iomem);
    sysbus_init_irq(SYS_BUS_DEVICE(obj), &s->irq);
    qdev_init_gpio_out_named(DEVICE(obj), &s->cpcond0, "cpcond0", 1);
}

static void ps2_dmac_realize(DeviceState *dev, Error **errp)
{
    PS2DMACState *s = PS2_DMAC(dev);

    if (!s->memory) {
        error_setg(errp, "%s: the memory link must be set", TYPE_PS2_DMAC);
        return;
    }
    address_space_init(&s->as, s->memory, TYPE_PS2_DMAC);
}

static const Property ps2_dmac_properties[] = {
    DEFINE_PROP_LINK("memory", PS2DMACState, memory, TYPE_MEMORY_REGION,
                     MemoryRegion *),
};

/* QWC is a 16-bit register. */
static int ps2_dmac_channel_post_load(void *opaque, int version_id)
{
    PS2DMACChannel *c = opaque;

    return c->regs[R_QWC] > 0xffff ? -EINVAL : 0;
}

static const VMStateDescription vmstate_ps2_dmac_channel = {
    .name = TYPE_PS2_DMAC "/channel",
    .version_id = 1,
    .minimum_version_id = 1,
    .post_load = ps2_dmac_channel_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_ARRAY(regs, PS2DMACChannel, PS2_DMAC_CH_R_MAX),
        VMSTATE_END_OF_LIST()
    },
};

static const VMStateDescription vmstate_ps2_dmac = {
    .name = TYPE_PS2_DMAC,
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_STRUCT_ARRAY(ch, PS2DMACState, PS2_DMAC_NUM_CHANNELS, 1,
                             vmstate_ps2_dmac_channel, PS2DMACChannel),
        VMSTATE_UINT32_ARRAY(global_regs, PS2DMACState, PS2_DMAC_GLOBAL_R_MAX),
        VMSTATE_UINT32_ARRAY(enable_regs, PS2DMACState, PS2_DMAC_ENABLE_R_MAX),
        VMSTATE_UINT32(tag_end, PS2DMACState),
        VMSTATE_END_OF_LIST()
    },
};

static void ps2_dmac_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    ResettableClass *rc = RESETTABLE_CLASS(klass);

    dc->desc = "PlayStation 2 EE DMA controller";
    rc->phases.hold = ps2_dmac_reset_hold;
    dc->realize = ps2_dmac_realize;
    dc->vmsd = &vmstate_ps2_dmac;
    device_class_set_props(dc, ps2_dmac_properties);
}

static const TypeInfo ps2_dmac_types[] = {
    {
        .name = TYPE_PS2_DMAC,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(PS2DMACState),
        .instance_init = ps2_dmac_init,
        .class_init = ps2_dmac_class_init,
    },
};

DEFINE_TYPES(ps2_dmac_types);
