/*
 * Sony PlayStation 2 subsystem interface (SIF)
 *
 * The SIF connects the Emotion Engine with the I/O processor (IOP).  Each
 * side has its view of the SIF registers, and the DMA channels SIF0 (IOP
 * to EE) and SIF1 (EE to IOP) of the two DMA controllers move quadwords
 * through a FIFO of 128 words in each direction.
 *
 * Protocol simplifications relative to hardware/ps2tek:
 * - IOP tag bit 30 (INT) ends the transfer like bit 31 (ERT), matching
 *   PCSX2 and DobieStation.
 * - SIF1 tag word count is masked with 0xffffc, dropping trailing words.
 * - SIF_CTRL channel activity bits (0x20/0x40/0x2000/0x4000) are not
 *   updated dynamically during DMA transfers.
 * - IOP CHCR.FROM_RAM direction bit is not enforced, matching ps2sdk.
 * - Register mirror aliases (mem & 0x8f0 in PCSX2) are not mapped.
 * - IOP DMA addresses are masked to 24 bits and word-aligned, so SIF DMA
 *   never reaches IOP MMIO registers (which begin at 0x1d000000).
 *
 * Copyright (c) 2026 Process Mission
 * Copyright (c) 2026 Mig Yang <temashking@foxmail.com>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "hw/misc/ps2_sif.h"
#include "hw/core/qdev-properties.h"
#include "hw/core/register.h"
#include "hw/core/resettable.h"
#include "migration/vmstate.h"
#include "qapi/error.h"
#include "system/dma.h"
#include "qemu/log.h"
#include "trace.h"

REG32(MAINADDR, PS2_SIF_MAINADDR)
REG32(SUBADDR, PS2_SIF_SUBADDR)
REG32(MSFLAG, PS2_SIF_MSFLAG)
REG32(SMFLAG, PS2_SIF_SMFLAG)
REG32(CTRL, PS2_SIF_CTRL)
REG32(BD6, PS2_SIF_BD6)

#define PS2_SIF_IOP_DMA_TAG_ERT (1u << 31)
#define PS2_SIF_IOP_DMA_TAG_INT (1u << 30)
#define PS2_SIF_ADDR_MASK       0x00fffffc
#define PS2_SIF0_MAX_WORDS      0xfffffu
#define PS2_SIF1_MAX_WORDS      0xffffcu
/* Upper bound on SIF0 FIFO rounds per start, to stop runaway chains. */
#define PS2_SIF_MAX_STEPS       65536

static uint32_t ps2_sif_fifo_free_words(PS2SIFState *s, int idx)
{
    return fifo8_num_free(&s->fifo[idx]) / 4;
}

static uint32_t ps2_sif_fifo_used_words(PS2SIFState *s, int idx)
{
    return fifo8_num_used(&s->fifo[idx]) / 4;
}

static void ps2_sif0_push_word(PS2SIFState *s, uint32_t word)
{
    uint8_t raw[4];

    stl_le_p(raw, word);
    fifo8_push_all(&s->fifo[0], raw, sizeof(raw));
    s->sif0_last_qw[s->sif0_qw_pos] = word;
    s->sif0_qw_pos = (s->sif0_qw_pos + 1) & 3;
}

static void ps2_sif0_abort_iop(PS2SIFState *s)
{
    s->sif0_words = 0;
    s->sif0_junk = 0;
    s->sif0_end = false;
}

static void ps2_sif1_abort_iop(PS2SIFState *s)
{
    s->sif1_words = 0;
    s->sif1_end = false;
}

/*
 * The IOP side of SIF0 pushes what it has into the FIFO.  Return whether
 * it moved anything.
 */
static bool ps2_sif0_iop_step(PS2SIFState *s)
{
    uint8_t buf[PS2_SIF_FIFO_BYTES];
    uint32_t madr, tadr, n;
    MemTxResult res;

    if (!ps2_iop_dma_channel_active(s->iop_dma, PS2_IOP_DMA_SIF0)) {
        return false;
    }
    if (s->sif0_words) {
        n = MIN(s->sif0_words, ps2_sif_fifo_free_words(s, 0));
        if (!n) {
            return false;
        }
        madr = ps2_iop_dma_channel_madr(s->iop_dma, PS2_IOP_DMA_SIF0) &
               PS2_SIF_ADDR_MASK;
        res = dma_memory_read(&s->iop_as, madr, buf, n * 4,
                              MEMTXATTRS_UNSPECIFIED);
        if (res != MEMTX_OK) {
            qemu_log_mask(LOG_GUEST_ERROR, "%s: SIF0 read failed at "
                          "0x%06" PRIx32 " (res %d)\n", __func__, madr, res);
            ps2_sif0_abort_iop(s);
            ps2_iop_dma_bus_error(s->iop_dma, PS2_IOP_DMA_SIF0);
            return false;
        }
        for (uint32_t i = 0; i < n; i++) {
            ps2_sif0_push_word(s, ldl_le_p(buf + i * 4));
        }
        ps2_iop_dma_channel_set_madr(s->iop_dma, PS2_IOP_DMA_SIF0,
                                     (madr + n * 4) & PS2_SIF_ADDR_MASK);
        s->sif0_words -= n;
        return true;
    }
    if (s->sif0_junk) {
        /*
         * A partial quadword is padded from the last complete one, at the
         * offsets it was not written at.
         */
        if (ps2_sif_fifo_free_words(s, 0) < s->sif0_junk) {
            return false;
        }
        for (; s->sif0_junk; s->sif0_junk--) {
            ps2_sif0_push_word(s, s->sif0_last_qw[s->sif0_qw_pos]);
        }
        return true;
    }
    if (s->sif0_end) {
        s->sif0_end = false;
        ps2_iop_dma_channel_done(s->iop_dma, PS2_IOP_DMA_SIF0);
        return true;
    }
    if (ps2_sif_fifo_free_words(s, 0) < 4) {
        return false;
    }

    /*
     * An IOP tag holds the IOP address and the word count of its data, and
     * the EE tag, which goes into the FIFO as a quadword along with the
     * first half of the next IOP tag.  Split the read if TADR wraps at
     * the 24-bit boundary.
     */
    tadr = ps2_iop_dma_channel_tadr(s->iop_dma, PS2_IOP_DMA_SIF0) &
           PS2_SIF_ADDR_MASK;
    if (tadr == 0x00fffff0) {
        res = dma_memory_read(&s->iop_as, tadr, buf, 16,
                              MEMTXATTRS_UNSPECIFIED);
        if (res == MEMTX_OK) {
            res = dma_memory_read(&s->iop_as, 0, buf + 16, 8,
                                  MEMTXATTRS_UNSPECIFIED);
        }
    } else {
        res = dma_memory_read(&s->iop_as, tadr, buf, 24,
                              MEMTXATTRS_UNSPECIFIED);
    }
    if (res != MEMTX_OK) {
        qemu_log_mask(LOG_GUEST_ERROR, "%s: SIF0 tag read failed at "
                      "0x%06" PRIx32 " (res %d)\n", __func__, tadr, res);
        ps2_sif0_abort_iop(s);
        ps2_iop_dma_bus_error(s->iop_dma, PS2_IOP_DMA_SIF0);
        return false;
    }
    for (int i = 2; i < 6; i++) {
        ps2_sif0_push_word(s, ldl_le_p(buf + i * 4));
    }
    madr = ldl_le_p(buf) & PS2_SIF_ADDR_MASK;
    ps2_iop_dma_channel_set_madr(s->iop_dma, PS2_IOP_DMA_SIF0, madr);
    s->sif0_words = extract32(ldl_le_p(buf + 4), 0, 20);
    s->sif0_junk = -s->sif0_words & 3;
    s->sif0_end = ldl_le_p(buf) & (PS2_SIF_IOP_DMA_TAG_ERT |
                                   PS2_SIF_IOP_DMA_TAG_INT);
    trace_ps2_sif0_tag(tadr, madr, s->sif0_words, s->sif0_end);
    ps2_iop_dma_channel_set_tadr(s->iop_dma, PS2_IOP_DMA_SIF0,
                                 (tadr + 16) & PS2_SIF_ADDR_MASK);
    return true;
}

/* The EE side of SIF0 takes quadwords from the FIFO. */
static bool ps2_sif0_ee_step(PS2SIFState *s)
{
    bool progress = false;
    uint8_t raw[16];
    uint32_t qw[4];

    while (ps2_sif_fifo_used_words(s, 0) >= 4 &&
           ps2_dmac_channel_active(s->dmac, PS2_DMAC_SIF0)) {
        fifo8_peek_buf(&s->fifo[0], raw, sizeof(raw));
        for (int i = 0; i < 4; i++) {
            qw[i] = ldl_le_p(raw + i * 4);
        }
        if (!ps2_dmac_receive(s->dmac, PS2_DMAC_SIF0, qw)) {
            break;
        }
        fifo8_drop(&s->fifo[0], sizeof(raw));
        progress = true;
    }
    return progress;
}

static void ps2_sif0_pump(void *opaque)
{
    PS2SIFState *s = opaque;
    bool progress;

    if (s->pumping[0]) {
        return;
    }
    s->pumping[0] = true;
    for (int n = 0; n < PS2_SIF_MAX_STEPS; n++) {
        progress = ps2_sif0_iop_step(s);
        progress |= ps2_sif0_ee_step(s);
        if (!progress) {
            s->pumping[0] = false;
            return;
        }
    }
    qemu_log_mask(LOG_GUEST_ERROR, "%s: SIF0 chains do not end\n", __func__);
    trace_ps2_sif_runaway(0);
    ps2_sif0_abort_iop(s);
    ps2_iop_dma_bus_error(s->iop_dma, PS2_IOP_DMA_SIF0);
    ps2_dmac_bus_error(s->dmac, PS2_DMAC_SIF0, 0);
    s->pumping[0] = false;
}

/* The IOP side of SIF1 takes what it can from the FIFO. */
static void ps2_sif1_pump(PS2SIFState *s)
{
    uint8_t buf[PS2_SIF_FIFO_BYTES];
    uint32_t madr, n, data;
    MemTxResult res;

    if (s->pumping[1]) {
        return;
    }
    s->pumping[1] = true;
    while (ps2_iop_dma_channel_active(s->iop_dma, PS2_IOP_DMA_SIF1)) {
        if (s->sif1_words) {
            n = MIN(s->sif1_words, ps2_sif_fifo_used_words(s, 1));
            if (!n) {
                break;
            }
            madr = ps2_iop_dma_channel_madr(s->iop_dma, PS2_IOP_DMA_SIF1) &
                   PS2_SIF_ADDR_MASK;
            fifo8_peek_buf(&s->fifo[1], buf, n * 4);
            res = dma_memory_write(&s->iop_as, madr, buf, n * 4,
                                   MEMTXATTRS_UNSPECIFIED);
            if (res != MEMTX_OK) {
                qemu_log_mask(LOG_GUEST_ERROR, "%s: SIF1 write failed at "
                              "0x%06" PRIx32 " (res %d)\n",
                              __func__, madr, res);
                ps2_sif1_abort_iop(s);
                ps2_iop_dma_bus_error(s->iop_dma, PS2_IOP_DMA_SIF1);
                break;
            }
            fifo8_drop(&s->fifo[1], n * 4);
            ps2_iop_dma_channel_set_madr(s->iop_dma, PS2_IOP_DMA_SIF1,
                                         (madr + n * 4) & PS2_SIF_ADDR_MASK);
            s->sif1_words -= n;
        } else if (s->sif1_end) {
            s->sif1_end = false;
            ps2_iop_dma_channel_done(s->iop_dma, PS2_IOP_DMA_SIF1);
        } else if (ps2_sif_fifo_used_words(s, 1) >= 4) {
            /* An IOP tag: the IOP address and the word count of its data */
            fifo8_pop_buf(&s->fifo[1], buf, 16);
            data = ldl_le_p(buf);
            madr = data & PS2_SIF_ADDR_MASK;
            ps2_iop_dma_channel_set_madr(s->iop_dma, PS2_IOP_DMA_SIF1, madr);
            s->sif1_words = ldl_le_p(buf + 4) & PS2_SIF1_MAX_WORDS;
            s->sif1_end = data & (PS2_SIF_IOP_DMA_TAG_ERT |
                                  PS2_SIF_IOP_DMA_TAG_INT);
            trace_ps2_sif1_tag(madr, s->sif1_words, s->sif1_end);
        } else {
            break;
        }
    }
    s->pumping[1] = false;
}

static void ps2_sif1_fifo_sink(void *opaque, const uint8_t *buf, uint32_t len)
{
    PS2SIFState *s = opaque;

    g_assert(QEMU_IS_ALIGNED(len, 4));
    g_assert(len <= fifo8_num_free(&s->fifo[1]));
    fifo8_push_all(&s->fifo[1], buf, len);
    ps2_sif1_pump(s);
}

static uint32_t ps2_sif1_fifo_space(void *opaque)
{
    PS2SIFState *s = opaque;

    return fifo8_num_free(&s->fifo[1]);
}

/* Only the chain mode of the SIF channels, where tags travel with data */
static bool ps2_sif_iop_chain(PS2SIFState *s, int ch)
{
    if (ps2_iop_dma_channel_chcr(s->iop_dma, ch) & PS2_IOP_DMA_CHCR_TAG) {
        return true;
    }
    qemu_log_mask(LOG_UNIMP, "%s: IOP DMA channel %d without tags\n",
                  __func__, ch);
    ps2_iop_dma_channel_done(s->iop_dma, ch);
    return false;
}

static void ps2_iop_sif0_start(void *opaque)
{
    PS2SIFState *s = opaque;

    ps2_sif0_abort_iop(s);
    if (ps2_sif_iop_chain(s, PS2_IOP_DMA_SIF0)) {
        ps2_sif0_pump(s);
    }
}

static void ps2_iop_sif0_stop(void *opaque)
{
    ps2_sif0_abort_iop(opaque);
}

static void ps2_iop_sif1_start(void *opaque)
{
    PS2SIFState *s = opaque;

    ps2_sif1_abort_iop(s);
    if (ps2_sif_iop_chain(s, PS2_IOP_DMA_SIF1)) {
        ps2_sif1_pump(s);
        ps2_dmac_channel_resume(s->dmac, PS2_DMAC_SIF1);
    }
}

static void ps2_iop_sif1_stop(void *opaque)
{
    ps2_sif1_abort_iop(opaque);
}

static const PS2DMACChannelOps ps2_sif0_fifo_ops = {
    .start = ps2_sif0_pump,
};

static const PS2DMACChannelOps ps2_sif1_fifo_ops = {
    .sink = ps2_sif1_fifo_sink,
    .space = ps2_sif1_fifo_space,
};

static const PS2IOPDMAChannelOps ps2_iop_sif0_ops = {
    .start = ps2_iop_sif0_start,
    .stop = ps2_iop_sif0_stop,
};

static const PS2IOPDMAChannelOps ps2_iop_sif1_ops = {
    .start = ps2_iop_sif1_start,
    .stop = ps2_iop_sif1_stop,
};

#define PS2_SIF_CTRL_EE_READ    0xf0000102
#define PS2_SIF_CTRL_IOP_READ   0xf0000002
/* The EE only writes bit 8 of CTRL. */
#define PS2_SIF_CTRL_EE         BIT(8)
#define PS2_SIF_CTRL_PS1_IRQ    BIT(18)
#define PS2_SIF_CTRL_PS1_RESET  BIT(19)
#define PS2_SIF_CTRL_IOP        0xf0
#define PS2_SIF_CTRL_IOP_RESET  0xa0
#define PS2_SIF_CTRL_STATE      0xf000
#define PS2_SIF_CTRL_STATE_INIT 0x2000
#define PS2_SIF_BD6_RESET       0x1d000060

static uint64_t ps2_sif_ee_subaddr_pre_write(RegisterInfo *reg, uint64_t val)
{
    qemu_log_mask(LOG_GUEST_ERROR, "%s: SMCOM is read-only for the EE\n",
                  __func__);
    return val;
}

static uint64_t ps2_sif_ee_msflag_pre_write(RegisterInfo *reg, uint64_t val)
{
    PS2SIFState *s = PS2_SIF(reg->opaque);

    return s->regs[R_MSFLAG] | val;
}

static uint64_t ps2_sif_ee_ctrl_post_read(RegisterInfo *reg, uint64_t val)
{
    return val | PS2_SIF_CTRL_EE_READ;
}

static uint64_t ps2_sif_ee_ctrl_pre_write(RegisterInfo *reg, uint64_t val)
{
    PS2SIFState *s = PS2_SIF(reg->opaque);

    if (val & (PS2_SIF_CTRL_PS1_IRQ | PS2_SIF_CTRL_PS1_RESET)) {
        qemu_log_mask(LOG_UNIMP, "%s: PS1 mode control 0x%" PRIx64 "\n",
                      __func__, val);
    }
    return (s->regs[R_CTRL] & ~PS2_SIF_CTRL_EE) | (val & PS2_SIF_CTRL_EE);
}

static const RegisterAccessInfo ps2_sif_ee_regs_info[] = {
    {
        .name = "MAINADDR",
        .addr = A_MAINADDR,
    }, {
        .name = "SUBADDR",
        .addr = A_SUBADDR,
        .ro = UINT32_MAX,
        .pre_write = ps2_sif_ee_subaddr_pre_write,
    }, {
        .name = "MSFLAG",
        .addr = A_MSFLAG,
        .pre_write = ps2_sif_ee_msflag_pre_write,
    }, {
        .name = "SMFLAG",
        .addr = A_SMFLAG,
        .w1c = UINT32_MAX,
    }, {
        .name = "CTRL",
        .addr = A_CTRL,
        .post_read = ps2_sif_ee_ctrl_post_read,
        .pre_write = ps2_sif_ee_ctrl_pre_write,
    }, {
        .name = "BD6",
        .addr = A_BD6,
        .reset = PS2_SIF_BD6_RESET,
    },
};

static uint64_t ps2_sif_read(void *opaque, hwaddr addr, unsigned int size)
{
    uint64_t value = register_read_memory(opaque, addr, size);

    trace_ps2_sif_read(addr, value);
    return value;
}

static void ps2_sif_write(void *opaque, hwaddr addr, uint64_t value,
                          unsigned int size)
{
    trace_ps2_sif_write(addr, value);
    register_write_memory(opaque, addr, value, size);
}

static const MemoryRegionOps ps2_sif_ops = {
    .read = ps2_sif_read,
    .write = ps2_sif_write,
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

static uint64_t ps2_sif_iop_mainaddr_pre_write(RegisterInfo *reg, uint64_t val)
{
    qemu_log_mask(LOG_GUEST_ERROR, "%s: MSCOM is read-only for the IOP\n",
                  __func__);
    return val;
}

static uint64_t ps2_sif_iop_smflag_pre_write(RegisterInfo *reg, uint64_t val)
{
    PS2SIFState *s = PS2_SIF(reg->opaque);

    return s->regs[R_SMFLAG] | val;
}

static uint64_t ps2_sif_iop_ctrl_post_read(RegisterInfo *reg, uint64_t val)
{
    return val | PS2_SIF_CTRL_IOP_READ;
}

static uint64_t ps2_sif_iop_ctrl_pre_write(RegisterInfo *reg, uint64_t val)
{
    PS2SIFState *s = PS2_SIF(reg->opaque);
    uint32_t ctrl = s->regs[R_CTRL];
    uint32_t toggle = val & PS2_SIF_CTRL_IOP;

    /*
     * The written bits 4-7 are all cleared if any of them is set, else
     * all set; bits 5 and 7 also set bits 12-15 to 2.
     */
    if (val & PS2_SIF_CTRL_IOP_RESET) {
        ctrl = (ctrl & ~PS2_SIF_CTRL_STATE) | PS2_SIF_CTRL_STATE_INIT;
    }
    if (ctrl & toggle) {
        ctrl &= ~toggle;
    } else {
        ctrl |= toggle;
    }
    return ctrl;
}

static uint64_t ps2_sif_iop_bd6_post_read(RegisterInfo *reg, uint64_t val)
{
    return 0;
}

static uint64_t ps2_sif_iop_bd6_pre_write(RegisterInfo *reg, uint64_t val)
{
    return 0;
}

static const RegisterAccessInfo ps2_sif_iop_regs_info[] = {
    {
        .name = "MAINADDR",
        .addr = A_MAINADDR,
        .ro = UINT32_MAX,
        .pre_write = ps2_sif_iop_mainaddr_pre_write,
    }, {
        .name = "SUBADDR",
        .addr = A_SUBADDR,
    }, {
        .name = "MSFLAG",
        .addr = A_MSFLAG,
        .w1c = UINT32_MAX,
    }, {
        .name = "SMFLAG",
        .addr = A_SMFLAG,
        .pre_write = ps2_sif_iop_smflag_pre_write,
    }, {
        .name = "CTRL",
        .addr = A_CTRL,
        .post_read = ps2_sif_iop_ctrl_post_read,
        .pre_write = ps2_sif_iop_ctrl_pre_write,
    }, {
        .name = "BD6",
        .addr = A_BD6,
        .post_read = ps2_sif_iop_bd6_post_read,
        .pre_write = ps2_sif_iop_bd6_pre_write,
    },
};

static uint64_t ps2_sif_iop_reg_read(void *opaque, hwaddr addr,
                                     unsigned int size)
{
    uint64_t value = register_read_memory(opaque, addr, size);

    trace_ps2_sif_iop_reg_read(addr, value);
    return value;
}

static void ps2_sif_iop_reg_write(void *opaque, hwaddr addr, uint64_t value,
                                  unsigned int size)
{
    trace_ps2_sif_iop_reg_write(addr, value);
    register_write_memory(opaque, addr, value, size);
}

static const MemoryRegionOps ps2_sif_iop_ops = {
    .read = ps2_sif_iop_reg_read,
    .write = ps2_sif_iop_reg_write,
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

static void ps2_sif_reset_hold(Object *obj, ResetType type)
{
    PS2SIFState *s = PS2_SIF(obj);

    for (int i = 0; i < PS2_SIF_R_MAX; i++) {
        register_reset(&s->ee_regs_info[i]);
    }
    for (int i = 0; i < ARRAY_SIZE(s->fifo); i++) {
        fifo8_reset(&s->fifo[i]);
        s->pumping[i] = false;
    }
    memset(s->sif0_last_qw, 0, sizeof(s->sif0_last_qw));
    s->sif0_qw_pos = 0;
    ps2_sif0_abort_iop(s);
    ps2_sif1_abort_iop(s);
}

static void ps2_sif_init(Object *obj)
{
    PS2SIFState *s = PS2_SIF(obj);
    RegisterInfoArray *reg_array;

    for (int i = 0; i < ARRAY_SIZE(s->fifo); i++) {
        fifo8_create(&s->fifo[i], PS2_SIF_FIFO_BYTES);
    }
    /* MMIO 0: EE register view.  MMIO 1: IOP register view. */
    reg_array = register_init_block32(DEVICE(obj), ps2_sif_ee_regs_info,
                                      ARRAY_SIZE(ps2_sif_ee_regs_info),
                                      s->ee_regs_info, s->regs, &ps2_sif_ops,
                                      false, PS2_SIF_SIZE);
    sysbus_init_mmio(SYS_BUS_DEVICE(obj), &reg_array->mem);

    reg_array = register_init_block32(DEVICE(obj), ps2_sif_iop_regs_info,
                                      ARRAY_SIZE(ps2_sif_iop_regs_info),
                                      s->iop_regs_info, s->regs,
                                      &ps2_sif_iop_ops, false, 0);
    memory_region_init_io(&s->iop_iomem, obj, &ps2_sif_iop_ops, reg_array,
                          TYPE_PS2_SIF "-iop", PS2_SIF_SIZE);
    sysbus_init_mmio(SYS_BUS_DEVICE(obj), &s->iop_iomem);
}

static void ps2_sif_finalize(Object *obj)
{
    PS2SIFState *s = PS2_SIF(obj);

    for (int i = 0; i < ARRAY_SIZE(s->fifo); i++) {
        fifo8_destroy(&s->fifo[i]);
    }
}

static void ps2_sif_realize(DeviceState *dev, Error **errp)
{
    PS2SIFState *s = PS2_SIF(dev);

    if (!s->dmac || !s->iop_mr || !s->iop_dma) {
        error_setg(errp, "%s: the dmac, iop-memory and iop-dma links must "
                   "be set", TYPE_PS2_SIF);
        return;
    }
    address_space_init(&s->iop_as, s->iop_mr, "ps2-iop");
    ps2_dmac_set_channel_ops(s->dmac, PS2_DMAC_SIF0, &ps2_sif0_fifo_ops, s);
    ps2_dmac_set_channel_ops(s->dmac, PS2_DMAC_SIF1, &ps2_sif1_fifo_ops, s);
    ps2_iop_dma_set_channel_ops(s->iop_dma, PS2_IOP_DMA_SIF0,
                                &ps2_iop_sif0_ops, s);
    ps2_iop_dma_set_channel_ops(s->iop_dma, PS2_IOP_DMA_SIF1,
                                &ps2_iop_sif1_ops, s);
}

static void ps2_sif_unrealize(DeviceState *dev)
{
    PS2SIFState *s = PS2_SIF(dev);

    address_space_destroy(&s->iop_as);
}

static const Property ps2_sif_properties[] = {
    DEFINE_PROP_LINK("dmac", PS2SIFState, dmac, TYPE_PS2_DMAC,
                     PS2DMACState *),
    DEFINE_PROP_LINK("iop-dma", PS2SIFState, iop_dma, TYPE_PS2_IOP_DMA,
                     PS2IOPDMAState *),
    DEFINE_PROP_LINK("iop-memory", PS2SIFState, iop_mr, TYPE_MEMORY_REGION,
                     MemoryRegion *),
};

static int ps2_sif_post_load(void *opaque, int version_id)
{
    PS2SIFState *s = opaque;

    if (s->sif0_words > PS2_SIF0_MAX_WORDS ||
        s->sif1_words > PS2_SIF1_MAX_WORDS ||
        s->sif0_junk > 3 || (s->sif1_words & 3) ||
        s->sif0_qw_pos >= 4) {
        return -EINVAL;
    }
    for (int i = 0; i < ARRAY_SIZE(s->fifo); i++) {
        uint32_t used = fifo8_num_used(&s->fifo[i]);

        if (used > PS2_SIF_FIFO_BYTES || !QEMU_IS_ALIGNED(used, 4)) {
            return -EINVAL;
        }
    }
    return 0;
}

static const VMStateDescription vmstate_ps2_sif = {
    .name = TYPE_PS2_SIF,
    .version_id = 1,
    .minimum_version_id = 1,
    .post_load = ps2_sif_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_ARRAY(regs, PS2SIFState, PS2_SIF_R_MAX),
        VMSTATE_FIFO8(fifo[0], PS2SIFState),
        VMSTATE_FIFO8(fifo[1], PS2SIFState),
        VMSTATE_UINT32_ARRAY(sif0_last_qw, PS2SIFState, 4),
        VMSTATE_UINT32(sif0_qw_pos, PS2SIFState),
        VMSTATE_UINT32(sif0_words, PS2SIFState),
        VMSTATE_UINT32(sif0_junk, PS2SIFState),
        VMSTATE_BOOL(sif0_end, PS2SIFState),
        VMSTATE_UINT32(sif1_words, PS2SIFState),
        VMSTATE_BOOL(sif1_end, PS2SIFState),
        VMSTATE_END_OF_LIST()
    },
};

static void ps2_sif_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    ResettableClass *rc = RESETTABLE_CLASS(klass);

    dc->desc = "Sony PlayStation 2 subsystem interface (SIF)";
    rc->phases.hold = ps2_sif_reset_hold;
    dc->realize = ps2_sif_realize;
    dc->unrealize = ps2_sif_unrealize;
    dc->vmsd = &vmstate_ps2_sif;
    device_class_set_props(dc, ps2_sif_properties);
}

static const TypeInfo ps2_sif_types[] = {
    {
        .name = TYPE_PS2_SIF,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(PS2SIFState),
        .instance_init = ps2_sif_init,
        .instance_finalize = ps2_sif_finalize,
        .class_init = ps2_sif_class_init,
    },
};

DEFINE_TYPES(ps2_sif_types);
