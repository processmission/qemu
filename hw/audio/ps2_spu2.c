/*
 * Sony PlayStation 2 sound processor (SPU2), without sound output
 *
 * Copyright (c) 2026 Process Mission
 * Copyright (c) 2026 Mig Yang <temashking@foxmail.com>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "hw/audio/ps2_spu2.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-properties.h"
#include "hw/core/register.h"
#include "hw/core/resettable.h"
#include "migration/vmstate.h"
#include "qapi/error.h"
#include "qemu/bswap.h"
#include "qemu/log.h"
#include "qemu/module.h"
#include "qemu/units.h"
#include "trace.h"

REG16(IRQINFO, PS2_SPU2_IRQINFO)

#define PS2_SPU2_REG(off)       ((off) / 2)

/* Sync mode 1: BCR holds a block size and a block count. */
#define PS2_SPU2_CHCR_SYNC_MASK 0x600
#define PS2_SPU2_CHCR_SLICE     0x200

/* Chunk size and upper bound for a single SPU2 DMA transfer (2 MiB RAM). */
#define PS2_SPU2_DMA_CHUNK_HW   2048
#define PS2_SPU2_DMA_MAX_HW     (PS2_SPU2_RAM_SIZE / 2)

static uint16_t *ps2_spu2_reg(PS2SPU2State *s, int core, hwaddr off)
{
    return &s->regs[PS2_SPU2_REG(core * PS2_SPU2_CORE_SIZE + off)];
}

static uint32_t ps2_spu2_addr(PS2SPU2State *s, int core, hwaddr off)
{
    return ((uint32_t)*ps2_spu2_reg(s, core, off) << 16) |
           *ps2_spu2_reg(s, core, off + 2);
}

static void ps2_spu2_set_addr(PS2SPU2State *s, int core, hwaddr off,
                              uint32_t addr)
{
    *ps2_spu2_reg(s, core, off) = addr >> 16;
    *ps2_spu2_reg(s, core, off + 2) = addr;
}

static uint16_t *ps2_spu2_ram(PS2SPU2State *s, uint32_t addr)
{
    return (uint16_t *)memory_region_get_ram_ptr(&s->ram) +
           (addr & PS2_SPU2_RAM_MASK);
}

/* Migration copies the sound RAM, so mark the halfwords the SPU2 wrote. */
static void ps2_spu2_ram_dirty(PS2SPU2State *s, uint32_t addr, uint64_t len)
{
    uint32_t n = MIN(len, PS2_SPU2_RAM_MASK + 1 - addr);

    if (len > PS2_SPU2_RAM_MASK) {
        memory_region_set_dirty(&s->ram, 0, PS2_SPU2_RAM_SIZE);
        return;
    }
    memory_region_set_dirty(&s->ram, addr * 2, n * 2);
    if (len > n) {
        memory_region_set_dirty(&s->ram, 0, (len - n) * 2);
    }
}

static bool ps2_spu2_irq_enabled(PS2SPU2State *s, int core)
{
    return *ps2_spu2_reg(s, core, PS2_SPU2_ATTR) & PS2_SPU2_ATTR_IRQ;
}

static void ps2_spu2_irq(PS2SPU2State *s, int core)
{
    uint16_t *info = &s->regs[PS2_SPU2_REG(PS2_SPU2_IRQINFO)];

    if (!(*info & (4 << core)) && ps2_spu2_irq_enabled(s, core)) {
        *info |= 4 << core;
        trace_ps2_spu2_irq(core, *info);
        qemu_irq_pulse(s->irq);
    }
}

/* Raise the interrupt of each core whose IRQA is in [addr, addr + len). */
static void ps2_spu2_check_irqa(PS2SPU2State *s, uint32_t addr, uint64_t len)
{
    for (int i = 0; i < PS2_SPU2_CORES; i++) {
        uint32_t irqa = ps2_spu2_addr(s, i, PS2_SPU2_IRQA);

        if (((irqa - addr) & PS2_SPU2_RAM_MASK) < len &&
            irqa <= PS2_SPU2_RAM_MASK) {
            ps2_spu2_irq(s, i);
        }
    }
}

/* The data port at TSA, one halfword at a time */
static uint16_t ps2_spu2_data(PS2SPU2State *s, int core, bool write,
                              uint16_t value)
{
    uint32_t tsa = ps2_spu2_addr(s, core, PS2_SPU2_TSA) & PS2_SPU2_RAM_MASK;
    uint16_t *p = ps2_spu2_ram(s, tsa);

    ps2_spu2_check_irqa(s, tsa, 1);
    if (write) {
        stw_le_p(p, value);
        ps2_spu2_ram_dirty(s, tsa, 1);
    } else {
        value = lduw_le_p(p);
    }
    ps2_spu2_set_addr(s, core, PS2_SPU2_TSA, (tsa + 1) & PS2_SPU2_RAM_MASK);
    return value;
}

static int ps2_spu2_core_from_reg(RegisterInfo *reg)
{
    return reg->access->addr / PS2_SPU2_CORE_SIZE;
}

static uint64_t ps2_spu2_attr_pre_write(RegisterInfo *reg, uint64_t val)
{
    PS2SPU2State *s = PS2_SPU2(reg->opaque);
    int core = ps2_spu2_core_from_reg(reg);
    uint16_t *attr = ps2_spu2_reg(s, core, PS2_SPU2_ATTR);
    uint16_t *statx = ps2_spu2_reg(s, core, PS2_SPU2_STATX);
    uint16_t old = *attr;

    if (!(val & PS2_SPU2_ATTR_DMA_MODE) && !(*statx & PS2_SPU2_STATX_BUSY)) {
        *statx &= ~PS2_SPU2_STATX_READY;
    } else if (!(old & PS2_SPU2_ATTR_DMA_MODE) &&
               (val & PS2_SPU2_ATTR_DMA_MODE)) {
        *statx |= PS2_SPU2_STATX_READY;
    }
    if ((old & PS2_SPU2_ATTR_IRQ) && !(val & PS2_SPU2_ATTR_IRQ)) {
        s->regs[R_IRQINFO] &= ~(4 << core);
    }
    return val;
}

static uint64_t ps2_spu2_kon_pre_write(RegisterInfo *reg, uint64_t val)
{
    PS2SPU2State *s = PS2_SPU2(reg->opaque);
    int core = ps2_spu2_core_from_reg(reg);
    hwaddr off = reg->access->addr % PS2_SPU2_CORE_SIZE;

    /* Key on is immediate and clears the end flags of the voices. */
    *ps2_spu2_reg(s, core, PS2_SPU2_ENDX + off - PS2_SPU2_KON) &= ~val;
    return 0;
}

static uint64_t ps2_spu2_zero_pre_write(RegisterInfo *reg, uint64_t val)
{
    return 0;
}

static uint64_t ps2_spu2_data_post_read(RegisterInfo *reg, uint64_t val)
{
    PS2SPU2State *s = PS2_SPU2(reg->opaque);

    return ps2_spu2_data(s, ps2_spu2_core_from_reg(reg), false, 0);
}

static uint64_t ps2_spu2_data_pre_write(RegisterInfo *reg, uint64_t val)
{
    PS2SPU2State *s = PS2_SPU2(reg->opaque);

    ps2_spu2_data(s, ps2_spu2_core_from_reg(reg), true, val);
    return 0;
}

static void ps2_spu2_admas_post_write(RegisterInfo *reg, uint64_t val)
{
    PS2SPU2State *s = PS2_SPU2(reg->opaque);
    int core = ps2_spu2_core_from_reg(reg);

    if (!device_is_in_reset(DEVICE(s)) && (val & (core + 1))) {
        qemu_log_mask(LOG_UNIMP, "%s: core %d auto DMA\n", __func__, core);
    }
}

#define SPU2_RST_REG(rname, offset, rst) \
    { .name = rname, .addr = (offset), .reset = (rst) }
#define SPU2_RO_REG(rname, offset, rst) \
    { .name = rname, .addr = (offset), .reset = (rst), .ro = UINT16_MAX }
#define SPU2_PREW_REG(rname, offset, rst, fn) \
    { .name = rname, .addr = (offset), .reset = (rst), .pre_write = (fn) }

static const RegisterAccessInfo ps2_spu2_regs_info[] = {
    /* Core 0 */
    SPU2_RST_REG("C0_VMIXL_LO", PS2_SPU2_VMIXL, 0xffff),
    SPU2_RST_REG("C0_VMIXL_HI", PS2_SPU2_VMIXL + 2, 0x00ff),
    SPU2_RST_REG("C0_VMIXEL_LO", PS2_SPU2_VMIXEL, 0xffff),
    SPU2_RST_REG("C0_VMIXEL_HI", PS2_SPU2_VMIXEL + 2, 0x00ff),
    SPU2_RST_REG("C0_VMIXR_LO", PS2_SPU2_VMIXR, 0xffff),
    SPU2_RST_REG("C0_VMIXR_HI", PS2_SPU2_VMIXR + 2, 0x00ff),
    SPU2_RST_REG("C0_VMIXER_LO", PS2_SPU2_VMIXER, 0xffff),
    SPU2_RST_REG("C0_VMIXER_HI", PS2_SPU2_VMIXER + 2, 0x00ff),
    SPU2_RST_REG("C0_MMIX", PS2_SPU2_MMIX, 0xff0),
    SPU2_PREW_REG("C0_ATTR", PS2_SPU2_ATTR, 0, ps2_spu2_attr_pre_write),
    SPU2_RST_REG("C0_IRQA_HI", PS2_SPU2_IRQA, 0),
    SPU2_RST_REG("C0_IRQA_LO", PS2_SPU2_IRQA + 2, 0x0800),
    SPU2_PREW_REG("C0_KON_LO", PS2_SPU2_KON, 0, ps2_spu2_kon_pre_write),
    SPU2_PREW_REG("C0_KON_HI", PS2_SPU2_KON + 2, 0, ps2_spu2_kon_pre_write),
    SPU2_PREW_REG("C0_KOFF_LO", PS2_SPU2_KOFF, 0, ps2_spu2_zero_pre_write),
    SPU2_PREW_REG("C0_KOFF_HI", PS2_SPU2_KOFF + 2, 0, ps2_spu2_zero_pre_write),
    {
        .name = "C0_DATA",
        .addr = PS2_SPU2_DATA,
        .post_read = ps2_spu2_data_post_read,
        .pre_write = ps2_spu2_data_pre_write,
    }, {
        .name = "C0_ADMAS",
        .addr = PS2_SPU2_ADMAS,
        .post_write = ps2_spu2_admas_post_write,
    },
    SPU2_RST_REG("C0_ESA_HI", PS2_SPU2_ESA, 0x000e),
    SPU2_RST_REG("C0_ESA_LO", PS2_SPU2_ESA + 2, 0xfff8),
    SPU2_RST_REG("C0_EEA_HI", PS2_SPU2_EEA, 0x000e),
    SPU2_RO_REG("C0_EEA_LO", PS2_SPU2_EEA + 2, 0xffff),
    SPU2_PREW_REG("C0_ENDX_LO", PS2_SPU2_ENDX, 0xffff, ps2_spu2_zero_pre_write),
    SPU2_PREW_REG("C0_ENDX_HI", PS2_SPU2_ENDX + 2, 0x00ff,
                  ps2_spu2_zero_pre_write),
    SPU2_RST_REG("C0_STATX", PS2_SPU2_STATX, PS2_SPU2_STATX_READY),

    /* Core 1 */
    SPU2_RST_REG("C1_VMIXL_LO", PS2_SPU2_CORE_SIZE + PS2_SPU2_VMIXL, 0xffff),
    SPU2_RST_REG("C1_VMIXL_HI", PS2_SPU2_CORE_SIZE + PS2_SPU2_VMIXL + 2,
                 0x00ff),
    SPU2_RST_REG("C1_VMIXEL_LO", PS2_SPU2_CORE_SIZE + PS2_SPU2_VMIXEL, 0xffff),
    SPU2_RST_REG("C1_VMIXEL_HI", PS2_SPU2_CORE_SIZE + PS2_SPU2_VMIXEL + 2,
                 0x00ff),
    SPU2_RST_REG("C1_VMIXR_LO", PS2_SPU2_CORE_SIZE + PS2_SPU2_VMIXR, 0xffff),
    SPU2_RST_REG("C1_VMIXR_HI", PS2_SPU2_CORE_SIZE + PS2_SPU2_VMIXR + 2,
                 0x00ff),
    SPU2_RST_REG("C1_VMIXER_LO", PS2_SPU2_CORE_SIZE + PS2_SPU2_VMIXER, 0xffff),
    SPU2_RST_REG("C1_VMIXER_HI", PS2_SPU2_CORE_SIZE + PS2_SPU2_VMIXER + 2,
                 0x00ff),
    SPU2_RST_REG("C1_MMIX", PS2_SPU2_CORE_SIZE + PS2_SPU2_MMIX, 0xffc),
    SPU2_PREW_REG("C1_ATTR", PS2_SPU2_CORE_SIZE + PS2_SPU2_ATTR, 0,
                  ps2_spu2_attr_pre_write),
    SPU2_RST_REG("C1_IRQA_HI", PS2_SPU2_CORE_SIZE + PS2_SPU2_IRQA, 0),
    SPU2_RST_REG("C1_IRQA_LO", PS2_SPU2_CORE_SIZE + PS2_SPU2_IRQA + 2, 0x0800),
    SPU2_PREW_REG("C1_KON_LO", PS2_SPU2_CORE_SIZE + PS2_SPU2_KON, 0,
                  ps2_spu2_kon_pre_write),
    SPU2_PREW_REG("C1_KON_HI", PS2_SPU2_CORE_SIZE + PS2_SPU2_KON + 2, 0,
                  ps2_spu2_kon_pre_write),
    SPU2_PREW_REG("C1_KOFF_LO", PS2_SPU2_CORE_SIZE + PS2_SPU2_KOFF, 0,
                  ps2_spu2_zero_pre_write),
    SPU2_PREW_REG("C1_KOFF_HI", PS2_SPU2_CORE_SIZE + PS2_SPU2_KOFF + 2, 0,
                  ps2_spu2_zero_pre_write),
    {
        .name = "C1_DATA",
        .addr = PS2_SPU2_CORE_SIZE + PS2_SPU2_DATA,
        .post_read = ps2_spu2_data_post_read,
        .pre_write = ps2_spu2_data_pre_write,
    }, {
        .name = "C1_ADMAS",
        .addr = PS2_SPU2_CORE_SIZE + PS2_SPU2_ADMAS,
        .post_write = ps2_spu2_admas_post_write,
    },
    SPU2_RST_REG("C1_ESA_HI", PS2_SPU2_CORE_SIZE + PS2_SPU2_ESA, 0x000f),
    SPU2_RST_REG("C1_ESA_LO", PS2_SPU2_CORE_SIZE + PS2_SPU2_ESA + 2, 0xfff8),
    SPU2_RST_REG("C1_EEA_HI", PS2_SPU2_CORE_SIZE + PS2_SPU2_EEA, 0x000f),
    SPU2_RO_REG("C1_EEA_LO", PS2_SPU2_CORE_SIZE + PS2_SPU2_EEA + 2, 0xffff),
    SPU2_PREW_REG("C1_ENDX_LO", PS2_SPU2_CORE_SIZE + PS2_SPU2_ENDX, 0xffff,
                  ps2_spu2_zero_pre_write),
    SPU2_PREW_REG("C1_ENDX_HI", PS2_SPU2_CORE_SIZE + PS2_SPU2_ENDX + 2, 0x00ff,
                  ps2_spu2_zero_pre_write),
    SPU2_RST_REG("C1_STATX", PS2_SPU2_CORE_SIZE + PS2_SPU2_STATX,
                 PS2_SPU2_STATX_READY),

    /* Common area */
    SPU2_RST_REG("C0_AVOLL", PS2_SPU2_AVOLL, 0x7fff),
    SPU2_RST_REG("C0_AVOLR", PS2_SPU2_AVOLR, 0x7fff),
    SPU2_RST_REG("C0_BVOLL", PS2_SPU2_BVOLL, 0x7fff),
    SPU2_RST_REG("C0_BVOLR", PS2_SPU2_BVOLR, 0x7fff),
    SPU2_RO_REG("C0_MVOLXL", PS2_SPU2_MVOLXL, 0),
    SPU2_RO_REG("C0_MVOLXR", PS2_SPU2_MVOLXR, 0),
    SPU2_RST_REG("C1_AVOLL", PS2_SPU2_AVOLL + PS2_SPU2_COMMON_SIZE, 0x7fff),
    SPU2_RST_REG("C1_AVOLR", PS2_SPU2_AVOLR + PS2_SPU2_COMMON_SIZE, 0x7fff),
    SPU2_RST_REG("C1_BVOLL", PS2_SPU2_BVOLL + PS2_SPU2_COMMON_SIZE, 0x7fff),
    SPU2_RST_REG("C1_BVOLR", PS2_SPU2_BVOLR + PS2_SPU2_COMMON_SIZE, 0x7fff),
    SPU2_RO_REG("C1_MVOLXL", PS2_SPU2_MVOLXL + PS2_SPU2_COMMON_SIZE, 0),
    SPU2_RO_REG("C1_MVOLXR", PS2_SPU2_MVOLXR + PS2_SPU2_COMMON_SIZE, 0),
    { .name = "IRQINFO", .addr = A_IRQINFO },
};

static uint64_t ps2_spu2_read(void *opaque, hwaddr addr, unsigned int size)
{
    RegisterInfoArray *reg_array = opaque;
    PS2SPU2State *s = PS2_SPU2(reg_array->r[0]->opaque);
    RegisterInfo *reg = &s->regs_info[PS2_SPU2_REG(addr)];
    uint16_t value;

    if (reg->access) {
        value = register_read(reg, UINT16_MAX,
                              reg_array->prefix, reg_array->debug);
    } else {
        value = s->regs[PS2_SPU2_REG(addr)];
    }
    trace_ps2_spu2_read(addr, value);
    return value;
}

static void ps2_spu2_write(void *opaque, hwaddr addr, uint64_t value,
                           unsigned int size)
{
    RegisterInfoArray *reg_array = opaque;
    PS2SPU2State *s = PS2_SPU2(reg_array->r[0]->opaque);
    RegisterInfo *reg = &s->regs_info[PS2_SPU2_REG(addr)];

    trace_ps2_spu2_write(addr, value);
    if (reg->access) {
        register_write(reg, value, UINT16_MAX,
                       reg_array->prefix, reg_array->debug);
    } else {
        /* Unmodelled voice/reverb slots retain written values. */
        s->regs[PS2_SPU2_REG(addr)] = value;
    }
}

static const MemoryRegionOps ps2_spu2_ops = {
    .read = ps2_spu2_read,
    .write = ps2_spu2_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .impl = {
        .min_access_size = 2,
        .max_access_size = 2,
    },
    .valid = {
        .min_access_size = 2,
        .max_access_size = 2,
    },
};

/* Core 0 uses IOP DMA channel 4 and core 1 channel 7. */
static void ps2_spu2_dma_start(PS2SPU2State *s, int core)
{
    int ch = core ? PS2_IOP_DMA_SPU2 : PS2_IOP_DMA_SPU1;
    uint32_t chcr = ps2_iop_dma_channel_chcr(s->iop_dma, ch);
    uint32_t bcr = ps2_iop_dma_channel_bcr(s->iop_dma, ch);
    uint32_t madr = ps2_iop_dma_channel_madr(s->iop_dma, ch) &
                    PS2_IOP_DMA_ADDR_MASK;
    bool from_ram = chcr & PS2_IOP_DMA_CHCR_FROM_RAM;
    uint16_t *statx = ps2_spu2_reg(s, core, PS2_SPU2_STATX);
    uint64_t len = (uint64_t)(bcr >> 16) * (bcr & 0xffff) * 2;
    uint32_t tsa = ps2_spu2_addr(s, core, PS2_SPU2_TSA) & PS2_SPU2_RAM_MASK;
    uint32_t cur_tsa = tsa;
    uint64_t done = 0;
    uint8_t buf[PS2_SPU2_DMA_CHUNK_HW * 2] = { 0 };

    if ((chcr & PS2_SPU2_CHCR_SYNC_MASK) != PS2_SPU2_CHCR_SLICE) {
        qemu_log_mask(LOG_UNIMP, "%s: IOP DMA channel %d with CHCR 0x%08x\n",
                      __func__, ch, chcr);
        goto done;
    }
    if (from_ram && (*ps2_spu2_reg(s, core, PS2_SPU2_ADMAS) & (core + 1))) {
        qemu_log_mask(LOG_UNIMP, "%s: core %d auto DMA\n", __func__, core);
        goto done;
    }
    trace_ps2_spu2_dma(core, from_ram, madr, tsa, len);
    *statx &= ~PS2_SPU2_STATX_READY;
    if (len > PS2_SPU2_DMA_MAX_HW) {
        qemu_log_mask(LOG_GUEST_ERROR, "%s: core %d DMA length %" PRIu64
                      " halfwords exceeds sound RAM\n", __func__, core, len);
        *statx &= ~PS2_SPU2_STATX_BUSY;
        ps2_iop_dma_bus_error(s->iop_dma, ch);
        return;
    }
    if (from_ram && len < 2) {
        goto done;
    }
    while (done < len) {
        uint32_t chunk_hw = MIN(len - done, PS2_SPU2_DMA_CHUNK_HW);
        uint32_t iop_room = (PS2_IOP_DMA_ADDR_MASK + 1 - madr) / 2;
        MemTxResult res;

        chunk_hw = MIN(chunk_hw, PS2_SPU2_RAM_MASK + 1 - cur_tsa);
        if (iop_room) {
            chunk_hw = MIN(chunk_hw, iop_room);
        } else {
            chunk_hw = 1;
        }
        if (from_ram) {
            res = address_space_read(&s->iop_as, madr, MEMTXATTRS_UNSPECIFIED,
                                     buf, chunk_hw * 2);
            if (res != MEMTX_OK) {
                qemu_log_mask(LOG_GUEST_ERROR, "%s: core %d DMA read failed "
                              "at 0x%06" PRIx32 " (res %d)\n",
                              __func__, core, madr, res);
                if (done) {
                    ps2_spu2_ram_dirty(s, tsa, done);
                }
                ps2_spu2_set_addr(s, core, PS2_SPU2_TSA, cur_tsa);
                ps2_iop_dma_channel_set_madr(s->iop_dma, ch, madr);
                *statx &= ~PS2_SPU2_STATX_BUSY;
                ps2_iop_dma_bus_error(s->iop_dma, ch);
                return;
            }
            memcpy(ps2_spu2_ram(s, cur_tsa), buf, chunk_hw * 2);
        } else {
            memcpy(buf, ps2_spu2_ram(s, cur_tsa), chunk_hw * 2);
            res = address_space_write(&s->iop_as, madr, MEMTXATTRS_UNSPECIFIED,
                                      buf, chunk_hw * 2);
            if (res != MEMTX_OK) {
                qemu_log_mask(LOG_GUEST_ERROR, "%s: core %d DMA write failed "
                              "at 0x%06" PRIx32 " (res %d)\n",
                              __func__, core, madr, res);
                ps2_spu2_set_addr(s, core, PS2_SPU2_TSA, cur_tsa);
                ps2_iop_dma_channel_set_madr(s->iop_dma, ch, madr);
                *statx &= ~PS2_SPU2_STATX_BUSY;
                ps2_iop_dma_bus_error(s->iop_dma, ch);
                return;
            }
        }
        madr = (madr + chunk_hw * 2) & PS2_IOP_DMA_ADDR_MASK;
        cur_tsa = (cur_tsa + chunk_hw) & PS2_SPU2_RAM_MASK;
        done += chunk_hw;
    }
    if (from_ram) {
        ps2_spu2_ram_dirty(s, tsa, len);
    }
    ps2_iop_dma_channel_set_madr(s->iop_dma, ch, madr);
    ps2_spu2_set_addr(s, core, PS2_SPU2_TSA, cur_tsa);
    /* IRQA at the first halfword of the block does not interrupt. */
    if (len > 1) {
        ps2_spu2_check_irqa(s, (tsa + 1) & PS2_SPU2_RAM_MASK, len - 1);
    }
    if (*ps2_spu2_reg(s, core, PS2_SPU2_ATTR) & PS2_SPU2_ATTR_DMA_MODE) {
        *statx |= PS2_SPU2_STATX_READY;
    }
done:
    *statx &= ~PS2_SPU2_STATX_BUSY;
    ps2_iop_dma_channel_done(s->iop_dma, ch);
}

static void ps2_spu2_dma0_start(void *opaque)
{
    ps2_spu2_dma_start(opaque, 0);
}

static void ps2_spu2_dma1_start(void *opaque)
{
    ps2_spu2_dma_start(opaque, 1);
}

static const PS2IOPDMAChannelOps ps2_spu2_dma_ops[PS2_SPU2_CORES] = {
    { .start = ps2_spu2_dma0_start },
    { .start = ps2_spu2_dma1_start },
};

static void ps2_spu2_reset_hold(Object *obj, ResetType type)
{
    PS2SPU2State *s = PS2_SPU2(obj);
    uint16_t *ram = memory_region_get_ram_ptr(&s->ram);

    memset(s->regs, 0, sizeof(s->regs));
    for (int i = 0; i < PS2_SPU2_R_MAX; i++) {
        register_reset(&s->regs_info[i]);
    }
    memset(ram, 0, PS2_SPU2_RAM_SIZE);
    /* Voices that the BIOS leaves parked on a looping block */
    for (int i = 0; i < 8; i++) {
        stw_le_p(&ram[0x2800 + i], 0x0707);
        stw_le_p(&ram[0xe870 + i], 0x0707);
    }
    ps2_spu2_ram_dirty(s, 0, PS2_SPU2_RAM_MASK + 1);

    for (int c = 0; c < PS2_SPU2_CORES; c++) {
        for (int v = 0; v < PS2_SPU2_VOICES; v++) {
            hwaddr va = PS2_SPU2_VA + v * PS2_SPU2_VA_SIZE;

            *ps2_spu2_reg(s, c, v * PS2_SPU2_VOICE_SIZE + 4) = 0x3fff;
            ps2_spu2_set_addr(s, c, va, 0x2800);
            ps2_spu2_set_addr(s, c, va + 4, 0x2800);
            ps2_spu2_set_addr(s, c, va + 8, 0x2801);
        }
    }
}

static void ps2_spu2_init(Object *obj)
{
    PS2SPU2State *s = PS2_SPU2(obj);
    RegisterInfoArray *reg_array;

    reg_array = register_init_block16(DEVICE(obj), ps2_spu2_regs_info,
                                      ARRAY_SIZE(ps2_spu2_regs_info),
                                      s->regs_info, s->regs, &ps2_spu2_ops,
                                      false, PS2_SPU2_SIZE);
    sysbus_init_mmio(SYS_BUS_DEVICE(obj), &reg_array->mem);
    sysbus_init_irq(SYS_BUS_DEVICE(obj), &s->irq);
}

static void ps2_spu2_realize(DeviceState *dev, Error **errp)
{
    PS2SPU2State *s = PS2_SPU2(dev);

    if (!s->iop_mr || !s->iop_dma) {
        error_setg(errp, "%s: the iop-memory and iop-dma links must be set",
                   TYPE_PS2_SPU2);
        return;
    }
    /* The sound RAM is not on any bus; only the SPU2 reaches it. */
    if (!memory_region_init_ram(&s->ram, OBJECT(s), "ps2.spu2-ram",
                                PS2_SPU2_RAM_SIZE, errp)) {
        return;
    }
    address_space_init(&s->iop_as, s->iop_mr, "ps2-spu2");
    ps2_iop_dma_set_channel_ops(s->iop_dma, PS2_IOP_DMA_SPU1,
                                &ps2_spu2_dma_ops[0], s);
    ps2_iop_dma_set_channel_ops(s->iop_dma, PS2_IOP_DMA_SPU2,
                                &ps2_spu2_dma_ops[1], s);
}

static void ps2_spu2_unrealize(DeviceState *dev)
{
    PS2SPU2State *s = PS2_SPU2(dev);

    address_space_destroy(&s->iop_as);
}

static const Property ps2_spu2_properties[] = {
    DEFINE_PROP_LINK("iop-memory", PS2SPU2State, iop_mr, TYPE_MEMORY_REGION,
                     MemoryRegion *),
    DEFINE_PROP_LINK("iop-dma", PS2SPU2State, iop_dma, TYPE_PS2_IOP_DMA,
                     PS2IOPDMAState *),
};

static const VMStateDescription vmstate_ps2_spu2 = {
    .name = TYPE_PS2_SPU2,
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT16_ARRAY(regs, PS2SPU2State, PS2_SPU2_SIZE / 2),
        VMSTATE_END_OF_LIST()
    },
};

static void ps2_spu2_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    ResettableClass *rc = RESETTABLE_CLASS(klass);

    dc->desc = "Sony PlayStation 2 SPU2 sound processor";
    rc->phases.hold = ps2_spu2_reset_hold;
    dc->realize = ps2_spu2_realize;
    dc->unrealize = ps2_spu2_unrealize;
    dc->vmsd = &vmstate_ps2_spu2;
    device_class_set_props(dc, ps2_spu2_properties);
}

static const TypeInfo ps2_spu2_types[] = {
    {
        .name = TYPE_PS2_SPU2,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(PS2SPU2State),
        .instance_init = ps2_spu2_init,
        .class_init = ps2_spu2_class_init,
    },
};

DEFINE_TYPES(ps2_spu2_types);
