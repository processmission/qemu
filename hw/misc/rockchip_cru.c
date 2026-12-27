/*
 * Rockchip RK3588 clock registers
 *
 * Copyright (C) 2026 Process Mission
 *
 * Authors:
 *    Chao Liu <chao.liu@processmission.com>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "qemu/bitops.h"
#include "qemu/log.h"
#include "qemu/module.h"
#include "hw/core/irq.h"
#include "hw/core/register.h"
#include "hw/core/sysbus.h"
#include "hw/misc/rockchip_cru.h"
#include "migration/vmstate.h"
#include "qom/object.h"
#include "system/runstate-action.h"
#include "system/watchdog.h"

#define TYPE_ROCKCHIP_CRU "rockchip-cru"
OBJECT_DECLARE_SIMPLE_TYPE(RockchipCRUState, ROCKCHIP_CRU)

#define ROCKCHIP_CRU_SIZE 0x5c000
#define ROCKCHIP_CRU_NUM_PLL_REGS (4 * 3 + 5 * 4 + 5)
#define ROCKCHIP_CRU_NUM_DDR_REGS (4 * (2 * 7 + 3))
#define ROCKCHIP_CRU_NUM_REGS (ROCKCHIP_CRU_NUM_PLL_REGS + 10 + 31 + 5 + \
                             ROCKCHIP_CRU_NUM_DDR_REGS)
#define ROCKCHIP_CRU_NUM_WORDS (ROCKCHIP_CRU_SIZE / 4)
#define ROCKCHIP_CRU_RKNPU_RESET_COUNT 3
#define ROCKCHIP_CRU_RESET_COUNT (ROCKCHIP_CRU_WDT + 1)
#define CRU_CPLL_CON0 0x1a0
#define CRU_GPLL_CON0 0x1c0
#define CRU_MODE_CON0 0x280
#define CRU_CLKSEL_CON(n) (0x300 + (n) * 4)
#define CRU_CLKGATE_CON(n) (0x800 + (n) * 4)
#define CRU_SOFTRST_CON(n) (0xa00 + (n) * 4)
#define CRU_GLBRST_ST 0xc04
#define CRU_GLB_RST_CON 0xc10
#define WDT_RST_ENABLE BIT(6)
#define WDT_RST_FIRST BIT(11)
#define CRU_PMU1 0x30000
#define CRU_XIN24M_HZ 24000000
#define CRU_XIN32K_HZ 32768

struct RockchipCRUState {
    SysBusDevice parent_obj;
    MemoryRegion iomem;
    RegisterInfo regs_info[ROCKCHIP_CRU_NUM_REGS];
    uint32_t regs[ROCKCHIP_CRU_NUM_REGS];
    /* Other registers use storage with a high-word write mask. */
    uint32_t generic[ROCKCHIP_CRU_NUM_WORDS];
    qemu_irq rknpu_reset[ROCKCHIP_CRU_RKNPU_RESET_COUNT];
    Clock *clocks[ROCKCHIP_CRU_CLOCK_COUNT];
    qemu_irq peripheral_reset[ROCKCHIP_CRU_RESET_COUNT];
    bool reset_levels[ROCKCHIP_CRU_RESET_COUNT];
    uint32_t wdt_reset_status;
};

#define PLL_POWER_DOWN BIT(13)
#define PLL_BYPASS BIT(15)
#define PLL_LOCKED BIT(15)

static const struct {
    hwaddr offset;
    uint32_t mask;
} rockchip_cru_rknpu_resets[ROCKCHIP_CRU_RKNPU_RESET_COUNT] = {
    [0] = { CRU_SOFTRST_CON(30), BIT(6) | BIT(8) },
    [1] = { CRU_SOFTRST_CON(27), BIT(0) | BIT(2) },
    [2] = { CRU_SOFTRST_CON(28), BIT(0) | BIT(2) },
};

static void rockchip_cru_update_rknpu_reset(RockchipCRUState *s, hwaddr offset,
                                           uint32_t old, uint32_t value)
{
    for (unsigned int i = 0; i < ARRAY_SIZE(rockchip_cru_rknpu_resets); i++) {
        if (offset == rockchip_cru_rknpu_resets[i].offset) {
            uint32_t mask = rockchip_cru_rknpu_resets[i].mask;
            bool asserted = value & mask;

            if (asserted != (bool)(old & mask)) {
                qemu_set_irq(s->rknpu_reset[i], asserted);
            }
            return;
        }
    }
}

static uint64_t rockchip_cru_masked_write(RegisterInfo *reg, uint64_t value)
{
    uint32_t old = *(uint32_t *)reg->data;
    uint16_t mask = value >> 16;

    return (old & ~mask) | (value & mask);
}

static RegisterInfo *rockchip_cru_register(RockchipCRUState *s, hwaddr offset)
{
    for (unsigned int i = 0; i < ARRAY_SIZE(s->regs_info); i++) {
        if (s->regs_info[i].access->addr == offset) {
            return &s->regs_info[i];
        }
    }
    return NULL;
}

static bool rockchip_cru_pll_ready(uint32_t con0, uint32_t con1)
{
    return !(con1 & PLL_POWER_DOWN) && extract32(con0, 0, 10) >= 64 &&
           extract32(con1, 0, 6) && extract32(con1, 6, 3) <= 6;
}

static uint64_t rockchip_cru_pll_lock(RegisterInfo *reg, uint64_t value)
{
    RockchipCRUState *s = ROCKCHIP_CRU(reg->opaque);
    hwaddr base = reg->access->addr - 0x18;
    uint32_t con0 = *(uint32_t *)rockchip_cru_register(s, base)->data;
    uint32_t con1 = *(uint32_t *)rockchip_cru_register(s, base + 4)->data;

    /* PLL settling is synchronous after configuration and power-up. */
    return (value & ~PLL_LOCKED) |
           (rockchip_cru_pll_ready(con0, con1) ? PLL_LOCKED : 0);
}

#define CRU_PLL_CON0(label, base) \
    { .name = label "_CON0", .addr = base, \
      .pre_write = rockchip_cru_masked_write }

#define CRU_PLL_CON1(label, base) \
    { .name = label "_CON1", .addr = base + 4, \
      .pre_write = rockchip_cru_masked_write }

#define CRU_PLL_CON2(label, base) \
    { .name = label "_CON2", .addr = base + 8, .ro = 0xffff0000 }

#define CRU_PLL_CON6(label, base) \
    { .name = label "_CON6", .addr = base + 0x18, .ro = UINT32_MAX, \
      .post_read = rockchip_cru_pll_lock }

#define CRU_CLOCK(label, offset) \
    { .name = label, .addr = offset, .pre_write = rockchip_cru_masked_write }

#define CRU_FRAC(label, offset, reset_value) \
    { .name = label, .addr = offset, .reset = reset_value }

static const RegisterAccessInfo rockchip_cru_pll_regs[] = {
    CRU_PLL_CON0("B0PLL", 0x50000),
    CRU_PLL_CON1("B0PLL", 0x50000),
    CRU_PLL_CON6("B0PLL", 0x50000),
    CRU_PLL_CON0("B1PLL", 0x52020),
    CRU_PLL_CON1("B1PLL", 0x52020),
    CRU_PLL_CON6("B1PLL", 0x52020),
    CRU_PLL_CON0("LPLL", 0x58040),
    CRU_PLL_CON1("LPLL", 0x58040),
    CRU_PLL_CON6("LPLL", 0x58040),
    CRU_PLL_CON0("V0PLL", 0x00160),
    CRU_PLL_CON1("V0PLL", 0x00160),
    CRU_PLL_CON2("V0PLL", 0x00160),
    CRU_PLL_CON6("V0PLL", 0x00160),
    CRU_PLL_CON0("AUPLL", 0x00180),
    CRU_PLL_CON1("AUPLL", 0x00180),
    CRU_PLL_CON2("AUPLL", 0x00180),
    CRU_PLL_CON6("AUPLL", 0x00180),
    CRU_PLL_CON0("CPLL", 0x001a0),
    CRU_PLL_CON1("CPLL", 0x001a0),
    CRU_PLL_CON2("CPLL", 0x001a0),
    CRU_PLL_CON6("CPLL", 0x001a0),
    CRU_PLL_CON0("GPLL", 0x001c0),
    CRU_PLL_CON1("GPLL", 0x001c0),
    CRU_PLL_CON2("GPLL", 0x001c0),
    CRU_PLL_CON6("GPLL", 0x001c0),
    CRU_PLL_CON0("NPLL", 0x001e0),
    CRU_PLL_CON1("NPLL", 0x001e0),
    CRU_PLL_CON6("NPLL", 0x001e0),
    CRU_PLL_CON0("PPLL", 0x08200),
    CRU_PLL_CON1("PPLL", 0x08200),
    CRU_PLL_CON2("PPLL", 0x08200),
    CRU_PLL_CON6("PPLL", 0x08200),

    /* SBUSCRU SPLL: RK3588 TRM Part1, section 2.13. */
    { .name = "SPLL_CON0", .addr = 0x18220, .ro = 0x7c00,
      .pre_write = rockchip_cru_masked_write },
    { .name = "SPLL_CON1", .addr = 0x18224, .ro = 0xde00,
      .pre_write = rockchip_cru_masked_write },
    { .name = "SPLL_CON4", .addr = 0x18230, .reset = 0x0002,
      .ro = 0x3e01, .pre_write = rockchip_cru_masked_write },
    { .name = "SPLL_CON5", .addr = 0x18234, .reset = 0x07e0,
      .ro = 0xf81e, .pre_write = rockchip_cru_masked_write },
    { .name = "SPLL_CON6", .addr = 0x18238, .ro = 0x03ff,
      .pre_write = rockchip_cru_masked_write,
      .post_read = rockchip_cru_pll_lock },
};

static const RegisterAccessInfo rockchip_cru_clock_regs[] = {
    CRU_CLOCK("MODE_CON0", 0x00280),
    CRU_CLOCK("CLKSEL_CON8", 0x00320),
    CRU_CLOCK("CLKSEL_CON9", 0x00324),
    CRU_CLOCK("CLKSEL_CON38", 0x00398),
    CRU_CLOCK("CLKSEL_CON78", 0x00438),
    CRU_CLOCK("CLKSEL_CON165", 0x00594),
    CRU_CLOCK("CLKGATE_CON19", 0x0084c),
    CRU_CLOCK("BIGCORE0_MODE_CON0", 0x50280),
    CRU_CLOCK("BIGCORE1_MODE_CON0", 0x52280),
    CRU_CLOCK("DSU_MODE_CON0", 0x58280),

    /* Fractional dividers store the numerator and denominator in 32 bits. */
    CRU_FRAC("CLKSEL_CON25", 0x00364, 0x03355460),
    CRU_FRAC("CLKSEL_CON27", 0x0036c, 0x03355460),
    CRU_FRAC("CLKSEL_CON29", 0x00374, 0x03355460),
    CRU_FRAC("CLKSEL_CON31", 0x0037c, 0x03355460),
    CRU_FRAC("CLKSEL_CON33", 0x00384, 0x03355460),
    CRU_FRAC("CLKSEL_CON35", 0x0038c, 0x03355460),
    CRU_FRAC("CLKSEL_CON42", 0x003a8, 0x001403de),
    CRU_FRAC("CLKSEL_CON44", 0x003b0, 0x001403de),
    CRU_FRAC("CLKSEL_CON46", 0x003b8, 0x001403de),
    CRU_FRAC("CLKSEL_CON48", 0x003c0, 0x001403de),
    CRU_FRAC("CLKSEL_CON50", 0x003c8, 0x001403de),
    CRU_FRAC("CLKSEL_CON52", 0x003d0, 0x001403de),
    CRU_FRAC("CLKSEL_CON54", 0x003d8, 0x001403de),
    CRU_FRAC("CLKSEL_CON56", 0x003e0, 0x001403de),
    CRU_FRAC("CLKSEL_CON58", 0x003e8, 0x001403de),
    CRU_FRAC("CLKSEL_CON119", 0x004dc, 0x03355460),
    CRU_FRAC("CLKSEL_CON121", 0x004e4, 0x03355460),
    CRU_FRAC("CLKSEL_CON123", 0x004ec, 0x03355460),
    CRU_FRAC("CLKSEL_CON125", 0x004f4, 0x03355460),
    CRU_FRAC("CLKSEL_CON130", 0x00508, 0x03355460),
    CRU_FRAC("CLKSEL_CON139", 0x0052c, 0x03355460),
    CRU_FRAC("CLKSEL_CON141", 0x00534, 0x03355460),
    CRU_FRAC("CLKSEL_CON145", 0x00544, 0x03355460),
    CRU_FRAC("CLKSEL_CON147", 0x0054c, 0x03355460),
    CRU_FRAC("CLKSEL_CON149", 0x00554, 0x03355460),
    CRU_FRAC("CLKSEL_CON151", 0x0055c, 0x03355460),
    CRU_FRAC("CLKSEL_CON154", 0x00568, 0x03355460),
    CRU_FRAC("CLKSEL_CON156", 0x00570, 0x03355460),
    CRU_FRAC("PMU1_CLKSEL_CON4", 0x30310, 0x001403de),
    CRU_FRAC("PMU1_CLKSEL_CON6", 0x30318, 0x03355460),
    CRU_FRAC("PMU1_CLKSEL_CON8", 0x30320, 0x03355460),

    { .name = "GLB_CNT_TH", .addr = 0xc00, .reset = 0x64,
      .ro = 0xfffffc00 },
    { .name = "GLBRST_ST", .addr = CRU_GLBRST_ST, .ro = 0xffff0000 },
    { .name = "GLB_SRST_FST_VALUE", .addr = 0xc08, .ro = 0xffff0000 },
    { .name = "GLB_SRST_SND_VALUE", .addr = 0xc0c, .ro = 0xffff0000 },
    /* Firmware routes WDT0 to the first global reset before Linux boots. */
    { .name = "GLB_RST_CON", .addr = CRU_GLB_RST_CON, .ro = 0xffff0020,
      .reset = WDT_RST_ENABLE | WDT_RST_FIRST },
};

#define CRU_DDR_HIWORD(label, offset, mask, reset_value) \
    { .name = label, .addr = offset, .reset = reset_value, \
      .ro = (uint16_t)~(mask), .pre_write = rockchip_cru_masked_write }

#define CRU_DDR_PLL_CON6(label, base) \
    { .name = label "_CON6", .addr = base + 0x18, .ro = 0x03ff, \
      .pre_write = rockchip_cru_masked_write, \
      .post_read = rockchip_cru_pll_lock }

/* DDR CRU registers: RK3588 TRM Part1, sections 2.5-2.8. */
static const RegisterAccessInfo rockchip_cru_ddr_regs[] = {
    CRU_DDR_HIWORD("D0APLL_CON0", 0x40000, 0x83ff, 0x8000),
    CRU_DDR_HIWORD("D0APLL_CON1", 0x40004, 0x21ff, 0),
    CRU_PLL_CON2("D0APLL", 0x40000),
    CRU_DDR_HIWORD("D0APLL_CON3", 0x4000c, 0xffff, 0),
    CRU_DDR_HIWORD("D0APLL_CON4", 0x40010, 0xc1f9, 0),
    CRU_DDR_HIWORD("D0APLL_CON5", 0x40014, 0x0001, 0),
    CRU_DDR_PLL_CON6("D0APLL", 0x40000),
    CRU_DDR_HIWORD("D0BPLL_CON0", 0x40020, 0x83ff, 0x8000),
    CRU_DDR_HIWORD("D0BPLL_CON1", 0x40024, 0x21ff, 0),
    CRU_PLL_CON2("D0BPLL", 0x40020),
    CRU_DDR_HIWORD("D0BPLL_CON3", 0x4002c, 0xffff, 0),
    CRU_DDR_HIWORD("D0BPLL_CON4", 0x40030, 0xc1f9, 0),
    CRU_DDR_HIWORD("D0BPLL_CON5", 0x40034, 0x0001, 0),
    CRU_DDR_PLL_CON6("D0BPLL", 0x40020),
    CRU_DDR_HIWORD("DDR0CRU_CLKSEL_CON00", 0x40300, 0x1, 0),
    CRU_DDR_HIWORD("DDR0CRU_GATE_CON00", 0x40800, 0x38, 0),
    CRU_DDR_HIWORD("DDR0CRU_SOFTRST_CON00", 0x40a00, 0x1e, 0x6),

    CRU_DDR_HIWORD("D1APLL_CON0", 0x44000, 0x83ff, 0x8000),
    CRU_DDR_HIWORD("D1APLL_CON1", 0x44004, 0x21ff, 0),
    CRU_PLL_CON2("D1APLL", 0x44000),
    CRU_DDR_HIWORD("D1APLL_CON3", 0x4400c, 0xffff, 0),
    CRU_DDR_HIWORD("D1APLL_CON4", 0x44010, 0xc1f9, 0),
    CRU_DDR_HIWORD("D1APLL_CON5", 0x44014, 0x0001, 0),
    CRU_DDR_PLL_CON6("D1APLL", 0x44000),
    CRU_DDR_HIWORD("D1BPLL_CON0", 0x44020, 0x83ff, 0x8000),
    CRU_DDR_HIWORD("D1BPLL_CON1", 0x44024, 0x21ff, 0),
    CRU_PLL_CON2("D1BPLL", 0x44020),
    CRU_DDR_HIWORD("D1BPLL_CON3", 0x4402c, 0xffff, 0),
    CRU_DDR_HIWORD("D1BPLL_CON4", 0x44030, 0xc1f9, 0),
    CRU_DDR_HIWORD("D1BPLL_CON5", 0x44034, 0x0001, 0),
    CRU_DDR_PLL_CON6("D1BPLL", 0x44020),
    CRU_DDR_HIWORD("DDR1CRU_CLKSEL_CON00", 0x44300, 0x1, 0),
    CRU_DDR_HIWORD("DDR1CRU_GATE_CON00", 0x44800, 0x38, 0),
    CRU_DDR_HIWORD("DDR1CRU_SOFTRST_CON00", 0x44a00, 0x1e, 0x6),

    CRU_DDR_HIWORD("D2APLL_CON0", 0x48000, 0x83ff, 0x8000),
    CRU_DDR_HIWORD("D2APLL_CON1", 0x48004, 0x21ff, 0),
    CRU_PLL_CON2("D2APLL", 0x48000),
    CRU_DDR_HIWORD("D2APLL_CON3", 0x4800c, 0xffff, 0),
    CRU_DDR_HIWORD("D2APLL_CON4", 0x48010, 0xc1f9, 0),
    CRU_DDR_HIWORD("D2APLL_CON5", 0x48014, 0x0001, 0),
    CRU_DDR_PLL_CON6("D2APLL", 0x48000),
    CRU_DDR_HIWORD("D2BPLL_CON0", 0x48020, 0x83ff, 0x8000),
    CRU_DDR_HIWORD("D2BPLL_CON1", 0x48024, 0x21ff, 0),
    CRU_PLL_CON2("D2BPLL", 0x48020),
    CRU_DDR_HIWORD("D2BPLL_CON3", 0x4802c, 0xffff, 0),
    CRU_DDR_HIWORD("D2BPLL_CON4", 0x48030, 0xc1f9, 0),
    CRU_DDR_HIWORD("D2BPLL_CON5", 0x48034, 0x0001, 0),
    CRU_DDR_PLL_CON6("D2BPLL", 0x48020),
    CRU_DDR_HIWORD("DDR2CRU_CLKSEL_CON00", 0x48300, 0x1, 0),
    CRU_DDR_HIWORD("DDR2CRU_GATE_CON00", 0x48800, 0x38, 0),
    CRU_DDR_HIWORD("DDR2CRU_SOFTRST_CON00", 0x48a00, 0x1e, 0x6),

    CRU_DDR_HIWORD("D3APLL_CON0", 0x4c000, 0x83ff, 0x8000),
    CRU_DDR_HIWORD("D3APLL_CON1", 0x4c004, 0x21ff, 0),
    CRU_PLL_CON2("D3APLL", 0x4c000),
    CRU_DDR_HIWORD("D3APLL_CON3", 0x4c00c, 0xffff, 0),
    CRU_DDR_HIWORD("D3APLL_CON4", 0x4c010, 0xc1f9, 0),
    CRU_DDR_HIWORD("D3APLL_CON5", 0x4c014, 0x0001, 0),
    CRU_DDR_PLL_CON6("D3APLL", 0x4c000),
    CRU_DDR_HIWORD("D3BPLL_CON0", 0x4c020, 0x83ff, 0x8000),
    CRU_DDR_HIWORD("D3BPLL_CON1", 0x4c024, 0x21ff, 0),
    CRU_PLL_CON2("D3BPLL", 0x4c020),
    CRU_DDR_HIWORD("D3BPLL_CON3", 0x4c02c, 0xffff, 0),
    CRU_DDR_HIWORD("D3BPLL_CON4", 0x4c030, 0xc1f9, 0),
    CRU_DDR_HIWORD("D3BPLL_CON5", 0x4c034, 0x0001, 0),
    CRU_DDR_PLL_CON6("D3BPLL", 0x4c020),
    CRU_DDR_HIWORD("DDR3CRU_CLKSEL_CON00", 0x4c300, 0x1, 0),
    CRU_DDR_HIWORD("DDR3CRU_GATE_CON00", 0x4c800, 0x38, 0),
    CRU_DDR_HIWORD("DDR3CRU_SOFTRST_CON00", 0x4ca00, 0x1e, 0x6),
};

G_STATIC_ASSERT(ARRAY_SIZE(rockchip_cru_ddr_regs) == ROCKCHIP_CRU_NUM_DDR_REGS);
G_STATIC_ASSERT(ARRAY_SIZE(rockchip_cru_pll_regs) +
                ARRAY_SIZE(rockchip_cru_clock_regs) +
                ARRAY_SIZE(rockchip_cru_ddr_regs) == ROCKCHIP_CRU_NUM_REGS);

static bool rockchip_cru_reserved(hwaddr offset)
{
    /* Unlisted offsets in DDR0..3 CRU are reserved. */
    if (offset >= 0x40000 && offset < 0x50000) {
        return true;
    }

    switch (offset) {
    case 0x50008: /* B0PLL */
    case 0x52028: /* B1PLL */
    case 0x58048: /* LPLL */
    case 0x001e8: /* NPLL */
    case 0x18228: /* SPLL has no CON2 or CON3. */
    case 0x1822c:
        return true;
    default:
        return false;
    }
}

/*
 * Clock routing follows the RK3588 TRM CRU register descriptions and the
 * clock/reset IDs in the Linux RK3588 CRU driver.
 *
 * A slot is a gate or soft-reset bit number in either the main or PMU1
 * CRU. The upper half of each corresponding register is the write mask.
 */
#define PMU_SLOT_FLAG BIT(15)
#define CRU_SLOT(reg, bit) ((reg) * 16 + (bit))
#define PMU_SLOT(reg, bit) (PMU_SLOT_FLAG | CRU_SLOT(reg, bit))
#define CRU_NO_SLOT UINT16_MAX

typedef struct RockchipCRUPort {
    const char *name;
    uint16_t pclk;
    uint16_t clock;
    /* Secondary clock outputs share their controller's reset. */
    RockchipCRUClock reset;
} RockchipCRUPort;

#define UART(n) [ROCKCHIP_CRU_UART0 + (n)] = { "uart" #n, \
    CRU_SLOT(12, 1 + (n)), CRU_SLOT(12, 13 + 3 * ((n) - 1)) }
#define I2C(n) [ROCKCHIP_CRU_I2C0 + (n)] = { "i2c" #n, CRU_SLOT(10, 7 + (n)), \
                                            CRU_SLOT(11, (n) - 1) }
#define SPI(n) [ROCKCHIP_CRU_SPI0 + (n)] = { "spi" #n, CRU_SLOT(14, 6 + (n)), \
                                            CRU_SLOT(14, 11 + (n)) }
#define PWM(n) [ROCKCHIP_CRU_PWM0 + (n)] = { "pwm" #n, \
    CRU_SLOT(15, 3 * (n)), CRU_SLOT(15, 3 * (n) + 1) }
#define PWM_OSC(n) [ROCKCHIP_CRU_PWM0_OSC + (n)] = { "pwm" #n "-osc", \
    CRU_NO_SLOT, CRU_SLOT(15, 3 * (n) + 2), ROCKCHIP_CRU_PWM0 + (n) }
#define PWM_BUS(n) [ROCKCHIP_CRU_PWM0_BUS + (n)] = { "pwm" #n "-bus", \
    CRU_NO_SLOT, CRU_SLOT(15, 3 * (n)), ROCKCHIP_CRU_PWM0 + (n) }
#define TIMER(n) [ROCKCHIP_CRU_TIMER0 + (n)] = { "timer" #n, CRU_NO_SLOT, \
                                                CRU_SLOT(15, 15 + (n)) }

static const RockchipCRUPort rockchip_cru_ports[ROCKCHIP_CRU_CLOCK_COUNT] = {
    [ROCKCHIP_CRU_GPIO0] = { "gpio0", PMU_SLOT(5, 5), PMU_SLOT(5, 6) },
    [ROCKCHIP_CRU_GPIO0 + 1] = { "gpio1", CRU_SLOT(16, 14), CRU_SLOT(16, 15) },
    [ROCKCHIP_CRU_GPIO0 + 2] = { "gpio2", CRU_SLOT(17, 0), CRU_SLOT(17, 1) },
    [ROCKCHIP_CRU_GPIO0 + 3] = { "gpio3", CRU_SLOT(17, 2), CRU_SLOT(17, 3) },
    [ROCKCHIP_CRU_GPIO0 + 4] = { "gpio4", CRU_SLOT(17, 4), CRU_SLOT(17, 5) },
    [ROCKCHIP_CRU_UART0] = { "uart0", PMU_SLOT(2, 6), PMU_SLOT(2, 5) },
    UART(1), UART(2), UART(3), UART(4), UART(5), UART(6), UART(7), UART(8),
    UART(9),
    [ROCKCHIP_CRU_I2C0] = { "i2c0", PMU_SLOT(2, 1), PMU_SLOT(2, 2) },
    I2C(1), I2C(2), I2C(3), I2C(4), I2C(5), I2C(6), I2C(7), I2C(8),
    SPI(0), SPI(1), SPI(2), SPI(3), SPI(4),
    [ROCKCHIP_CRU_PWM0] = { "pwm0", PMU_SLOT(1, 12), PMU_SLOT(1, 13) },
    PWM(1), PWM(2), PWM(3),
    [ROCKCHIP_CRU_SARADC] = { "saradc", CRU_SLOT(11, 14), CRU_SLOT(11, 15) },
    TIMER(0), TIMER(1), TIMER(2), TIMER(3), TIMER(4), TIMER(5),
    TIMER(6), TIMER(7), TIMER(8), TIMER(9), TIMER(10), TIMER(11),
    [ROCKCHIP_CRU_TIMER_BUS0] = { "timer-bus0", CRU_NO_SLOT, CRU_SLOT(15, 12) },
    [ROCKCHIP_CRU_TIMER_BUS1] = { "timer-bus1", CRU_NO_SLOT, CRU_SLOT(15, 13) },
    [ROCKCHIP_CRU_WDT] = { "wdt", CRU_SLOT(15, 0), CRU_SLOT(15, 1) },
    [ROCKCHIP_CRU_PWM0_OSC] = { "pwm0-osc", CRU_NO_SLOT, PMU_SLOT(1, 14),
                                ROCKCHIP_CRU_PWM0 },
    PWM_OSC(1), PWM_OSC(2), PWM_OSC(3),
    [ROCKCHIP_CRU_PWM0_BUS] = { "pwm0-bus", CRU_NO_SLOT, PMU_SLOT(1, 12),
                                ROCKCHIP_CRU_PWM0 },
    PWM_BUS(1), PWM_BUS(2), PWM_BUS(3),
    [ROCKCHIP_CRU_WDT_BUS] = { "wdt-bus", CRU_NO_SLOT, CRU_SLOT(15, 0),
                               ROCKCHIP_CRU_WDT },
    [ROCKCHIP_CRU_SARADC_BUS] = { "saradc-bus", CRU_NO_SLOT, CRU_SLOT(11, 14),
                                  ROCKCHIP_CRU_SARADC },
};

Clock *rockchip_cru_get_clock(DeviceState *dev, RockchipCRUClock id)
{
    return ROCKCHIP_CRU(dev)->clocks[id];
}

static uint32_t *rockchip_cru_storage(RockchipCRUState *s, hwaddr offset)
{
    RegisterInfo *reg = rockchip_cru_register(s, offset);

    return reg ? reg->data : &s->generic[offset / 4];
}

static uint32_t rockchip_cru_sel(RockchipCRUState *s, hwaddr bank, unsigned n)
{
    return *rockchip_cru_storage(s, bank + CRU_CLKSEL_CON(n));
}

static bool rockchip_cru_slot_set(RockchipCRUState *s, uint16_t slot,
                                   hwaddr base)
{
    hwaddr bank = (slot & PMU_SLOT_FLAG) ? CRU_PMU1 : 0;
    unsigned bit = slot & ~PMU_SLOT_FLAG;

    return slot != CRU_NO_SLOT &&
           (*rockchip_cru_storage(s, bank + base + (bit / 16) * 4) &
            BIT(bit % 16));
}

static bool rockchip_cru_clock_gated(RockchipCRUState *s, uint16_t slot)
{
    return rockchip_cru_slot_set(s, slot, CRU_CLKGATE_CON(0));
}

static bool rockchip_cru_in_reset(RockchipCRUState *s, RockchipCRUClock id)
{
    const RockchipCRUPort *port = &rockchip_cru_ports[id];

    return rockchip_cru_slot_set(s, port->pclk, CRU_SOFTRST_CON(0)) ||
           (id != ROCKCHIP_CRU_SARADC &&
            rockchip_cru_slot_set(s, port->clock, CRU_SOFTRST_CON(0)));
}

static void rockchip_cru_update_peripheral_resets(RockchipCRUState *s,
                                                   bool propagate)
{
    for (unsigned i = 0; i < ARRAY_SIZE(s->reset_levels); i++) {
        bool level = rockchip_cru_in_reset(s, i);

        if (propagate && s->reset_levels[i] != level) {
            qemu_set_irq(s->peripheral_reset[i], level);
        }
        s->reset_levels[i] = level;
    }
}

static uint64_t rockchip_cru_pll_hz(RockchipCRUState *s, hwaddr base,
                                    unsigned shift)
{
    uint32_t mode = extract32(*rockchip_cru_storage(s, CRU_MODE_CON0),
                              shift, 2);
    uint32_t con0 = *rockchip_cru_storage(s, base);
    uint32_t con1 = *rockchip_cru_storage(s, base + 4);
    uint32_t m = extract32(con0, 0, 10);
    uint32_t p = extract32(con1, 0, 6);
    uint32_t postdiv = extract32(con1, 6, 3);
    int32_t frac = sextract32(*rockchip_cru_storage(s, base + 8), 0, 16);

    if (mode == 0 || (mode == 1 && (con0 & PLL_BYPASS))) {
        return CRU_XIN24M_HZ;
    }
    if (mode == 2) {
        return CRU_XIN32K_HZ;
    }
    if (mode != 1 || !rockchip_cru_pll_ready(con0, con1)) {
        return 0;
    }

    return CRU_XIN24M_HZ * (((int64_t)m << 16) + frac) /
           ((uint64_t)p << (16 + postdiv));
}

static uint64_t rockchip_cru_uart_hz(RockchipCRUState *s, unsigned n,
                                     uint64_t gpll, uint64_t cpll)
{
    hwaddr bank = n ? 0 : CRU_PMU1;
    unsigned frac_reg = n ? 40 + n * 2 : 4;
    unsigned div_shift = n > 1 ? 2 : n ? 9 : 7;
    uint32_t selector = rockchip_cru_sel(s, bank, frac_reg - 1);
    uint32_t mux = rockchip_cru_sel(s, bank, frac_reg + 1) & 3;
    uint16_t gate = rockchip_cru_ports[ROCKCHIP_CRU_UART0 + n].clock;
    uint64_t rate;

    if (mux == 2) {
        return CRU_XIN24M_HZ;
    }
    if (mux == 3 || rockchip_cru_clock_gated(s, gate - 2)) {
        return 0;
    }
    rate = (!n || extract32(selector, div_shift + 5, 1) ? cpll : gpll) /
           (extract32(selector, div_shift, 5) + 1);
    if (mux == 1) {
        uint32_t fraction = rockchip_cru_sel(s, bank, frac_reg);
        uint32_t denominator = extract32(fraction, 0, 16);

        if (!denominator || rockchip_cru_clock_gated(s, gate - 1)) {
            return 0;
        }
        rate = rate * extract32(fraction, 16, 16) / denominator;
    }
    return rate;
}

static void rockchip_cru_update_clocks(RockchipCRUState *s, bool propagate)
{
    static const unsigned source_gate[] = { 0, 1, 2, 3, 7 };
    uint64_t gpll = rockchip_cru_pll_hz(s, CRU_GPLL_CON0, 2);
    uint64_t cpll = rockchip_cru_pll_hz(s, CRU_CPLL_CON0, 8);
    uint64_t sources[ARRAY_SIZE(source_gate)];
    uint64_t rates[ROCKCHIP_CRU_CLOCK_COUNT];
    uint64_t pclk, pmu_pclk, pmu400, timer;
    uint32_t pmusel0 = rockchip_cru_sel(s, CRU_PMU1, 0);
    uint32_t pmusel1 = rockchip_cru_sel(s, CRU_PMU1, 1);
    uint32_t sel38 = rockchip_cru_sel(s, 0, 38);
    uint32_t sel59 = rockchip_cru_sel(s, 0, 59);
    uint32_t sel60 = rockchip_cru_sel(s, 0, 60);
    uint32_t saradc = rockchip_cru_sel(s, 0, 40);

    /* Main CRU's GPLL/CPLL-derived 50/100/150/200/400 MHz roots. */
    for (unsigned i = 0; i < ARRAY_SIZE(source_gate); i++) {
        unsigned n = source_gate[i];
        uint32_t sel = rockchip_cru_sel(s, 0, n / 2);
        unsigned shift = (n % 2) * 6;
        uint64_t pll = extract32(sel, shift + 5, 1) ? cpll : gpll;

        sources[i] = rockchip_cru_clock_gated(s, CRU_SLOT(0, n)) ? 0 :
                     pll / (extract32(sel, shift, 5) + 1);
    }
    const uint64_t pwm[] = { sources[1], sources[0], CRU_XIN24M_HZ, 0 };
    const uint64_t spi[] = { sources[3], sources[2], CRU_XIN24M_HZ, 0 };

    pclk = rockchip_cru_clock_gated(s, CRU_SLOT(1, 1)) ? 0 :
           pwm[extract32(rockchip_cru_sel(s, 0, 8), 7, 2)];
    pmu400 = rockchip_cru_clock_gated(s, PMU_SLOT(0, 4)) ? 0 :
             (extract32(pmusel1, 5, 1) ? CRU_XIN24M_HZ : sources[4]) /
             (extract32(pmusel1, 0, 5) + 1);
    const uint64_t pmu[] = {
        rockchip_cru_clock_gated(s, PMU_SLOT(0, 1)) ? 0 :
            pmu400 / (extract32(pmusel0, 4, 3) + 1),
        rockchip_cru_clock_gated(s, PMU_SLOT(0, 0)) ? 0 :
            pmu400 / (extract32(pmusel0, 0, 4) + 1),
        CRU_XIN24M_HZ, 0,
    };

    pmu_pclk = rockchip_cru_clock_gated(s, PMU_SLOT(0, 7)) ||
               rockchip_cru_clock_gated(s, PMU_SLOT(5, 0)) ? 0 :
               pmu[extract32(pmusel1, 8, 2)];

    rates[ROCKCHIP_CRU_GPIO0] = pmu_pclk;
    for (unsigned i = 1; i < 5; i++) {
        rates[ROCKCHIP_CRU_GPIO0 + i] = pclk;
    }
    rates[ROCKCHIP_CRU_I2C0] = extract32(rockchip_cru_sel(s, CRU_PMU1, 3), 6, 1)
        ? pmu[0]
        : (rockchip_cru_clock_gated(s, PMU_SLOT(0, 2)) ? 0 :
           pmu400 / (extract32(pmusel0, 7, 3) + 1));
    for (unsigned i = 1; i < 9; i++) {
        rates[ROCKCHIP_CRU_I2C0 + i] = extract32(sel38, 5 + i, 1) ?
                                      sources[1] : sources[3];
    }
    for (unsigned i = 0; i < 10; i++) {
        rates[ROCKCHIP_CRU_UART0 + i] = rockchip_cru_uart_hz(s, i, gpll, cpll);
    }
    for (unsigned i = 0; i < 5; i++) {
        rates[ROCKCHIP_CRU_SPI0 + i] = spi[extract32(sel59, 2 + i * 2, 2)];
    }
    rates[ROCKCHIP_CRU_PWM0] = pmu[extract32(rockchip_cru_sel(s, CRU_PMU1, 2),
                                             9, 2)];
    rates[ROCKCHIP_CRU_PWM0 + 1] = pwm[extract32(sel59, 12, 2)];
    rates[ROCKCHIP_CRU_PWM0 + 2] = pwm[extract32(sel59, 14, 2)];
    rates[ROCKCHIP_CRU_PWM0 + 3] = pwm[extract32(sel60, 0, 2)];
    for (unsigned i = 0; i < 4; i++) {
        rates[ROCKCHIP_CRU_PWM0_OSC + i] = CRU_XIN24M_HZ;
        rates[ROCKCHIP_CRU_PWM0_BUS + i] = i == 0 ? pmu_pclk : pclk;
    }
    rates[ROCKCHIP_CRU_SARADC] = (extract32(saradc, 14, 1) ?
                                 CRU_XIN24M_HZ : gpll) /
                                (extract32(saradc, 6, 8) + 1);
    rates[ROCKCHIP_CRU_SARADC_BUS] = pclk;

    timer = rockchip_cru_clock_gated(s, CRU_SLOT(15, 14)) ? 0 :
            (extract32(sel60, 2, 1) ? sources[1] : CRU_XIN24M_HZ);
    for (unsigned i = 0; i < 12; i++) {
        rates[ROCKCHIP_CRU_TIMER0 + i] = timer;
    }
    rates[ROCKCHIP_CRU_TIMER_BUS0] = pclk;
    rates[ROCKCHIP_CRU_TIMER_BUS1] = pclk;
    rates[ROCKCHIP_CRU_WDT] = CRU_XIN24M_HZ;
    rates[ROCKCHIP_CRU_WDT_BUS] = pclk;

    for (unsigned i = 0; i < ARRAY_SIZE(rockchip_cru_ports); i++) {
        const RockchipCRUPort *port = &rockchip_cru_ports[i];
        RockchipCRUClock reset = i < ARRAY_SIZE(s->reset_levels) ?
                                 i : port->reset;
        uint16_t gate = i < ROCKCHIP_CRU_UART0 ? port->pclk : port->clock;
        uint64_t bus_hz = port->pclk & PMU_SLOT_FLAG ? pmu_pclk : pclk;
        uint64_t hz = rates[i];

        /*
         * UART, I2C and SPI combine the APB and functional clocks.
         * GPIO exposes its APB clock; debounce is register storage.
         */
        if (rockchip_cru_clock_gated(s, gate) ||
            (i >= ROCKCHIP_CRU_UART0 && i < ROCKCHIP_CRU_PWM0 &&
             (rockchip_cru_clock_gated(s, port->pclk) || !bus_hz)) ||
            s->reset_levels[reset]) {
            hz = 0;
        }
        if (clock_set_hz(s->clocks[i], hz) && propagate) {
            clock_propagate(s->clocks[i]);
        }
    }
}

static uint64_t rockchip_cru_read(void *opaque, hwaddr offset, unsigned size)
{
    RockchipCRUState *s = opaque;
    RegisterInfo *reg = rockchip_cru_register(s, offset);

    if (reg) {
        return register_read(reg, UINT32_MAX, TYPE_ROCKCHIP_CRU, false);
    }
    if (rockchip_cru_reserved(offset)) {
        return 0;
    }
    if ((offset & (sizeof(uint32_t) - 1)) == 0 &&
        offset + sizeof(uint32_t) <= ROCKCHIP_CRU_SIZE) {
        return s->generic[offset / sizeof(uint32_t)];
    }
    qemu_log_mask(LOG_GUEST_ERROR,
                  "rockchip-cru: invalid read at 0x%" HWADDR_PRIx
                  " size %u\n", offset, size);
    return 0;
}

static void rockchip_cru_write(void *opaque, hwaddr offset, uint64_t value,
                               unsigned size)
{
    RockchipCRUState *s = opaque;
    RegisterInfo *reg = rockchip_cru_register(s, offset);
    bool pmu = offset >= CRU_PMU1;
    hwaddr addr = pmu ? offset - CRU_PMU1 : offset;

    if (reg) {
        register_write(reg, value, UINT32_MAX, TYPE_ROCKCHIP_CRU, false);
    } else if (rockchip_cru_reserved(offset)) {
        return;
    } else if ((offset & (sizeof(uint32_t) - 1)) == 0 &&
               offset + sizeof(uint32_t) <= ROCKCHIP_CRU_SIZE) {
        uint32_t *slot = &s->generic[offset / sizeof(uint32_t)];
        uint32_t old = *slot;
        uint16_t mask = value >> 16;

        /* Rockchip high-word write mask: only masked low bits are written. */
        *slot = (old & ~mask) | (value & mask);
        rockchip_cru_update_rknpu_reset(s, offset, old, *slot);
    } else {
        qemu_log_mask(LOG_GUEST_ERROR,
                      "rockchip-cru: invalid write at 0x%" HWADDR_PRIx
                      " = 0x%" PRIx64 " size %u\n", offset, value, size);
        return;
    }

    if (addr >= CRU_SOFTRST_CON(pmu ? 1 : 10) &&
        addr <= CRU_SOFTRST_CON(pmu ? 5 : 17)) {
        rockchip_cru_update_peripheral_resets(s, true);
    } else if (!((addr >= CRU_CLKSEL_CON(0) &&
                  addr <= CRU_CLKSEL_CON(pmu ? 17 : 61)) ||
                 (addr >= CRU_CLKGATE_CON(0) &&
                  addr <= CRU_CLKGATE_CON(pmu ? 5 : 17)) ||
                 (!pmu && (offset == CRU_MODE_CON0 ||
                           (offset >= CRU_CPLL_CON0 &&
                            offset <= CRU_GPLL_CON0 + 8))))) {
        return;
    }
    rockchip_cru_update_clocks(s, true);
}

static const MemoryRegionOps rockchip_cru_ops = {
    .read = rockchip_cru_read,
    .write = rockchip_cru_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 4,
    .valid.max_access_size = 4,
};

static void rockchip_cru_reset_registers(RockchipCRUState *s)
{
    for (unsigned int i = 0; i < ARRAY_SIZE(s->regs_info); i++) {
        register_reset(&s->regs_info[i]);
    }
    memset(s->generic, 0, sizeof(s->generic));

    /*
     * The machine supports booting Linux without a firmware stage. Start
     * with nominal firmware clocks while preserving the device models'
     * 24 MHz UART/PWM/timer and 1 MHz SARADC inputs.
     */
    *rockchip_cru_storage(s, CRU_MODE_CON0) = BIT(8) | BIT(2);
    *rockchip_cru_storage(s, CRU_CPLL_CON0) = 250;
    *rockchip_cru_storage(s, CRU_CPLL_CON0 + 4) = (1 << 6) | 2;
    *rockchip_cru_storage(s, CRU_GPLL_CON0) = 200;
    *rockchip_cru_storage(s, CRU_GPLL_CON0 + 4) = (1 << 6) | 2;
    *rockchip_cru_storage(s, CRU_CLKSEL_CON(0)) = (11 << 6) | 23;
    *rockchip_cru_storage(s, CRU_CLKSEL_CON(1)) = (5 << 6) | 7;
    *rockchip_cru_storage(s, CRU_CLKSEL_CON(3)) = 2 << 6;
    *rockchip_cru_storage(s, CRU_CLKSEL_CON(40)) = BIT(14) | (23 << 6);
    for (unsigned i = 0; i < 9; i++) {
        *rockchip_cru_storage(s, CRU_CLKSEL_CON(43 + i * 2)) = 2;
    }
    *rockchip_cru_storage(s, CRU_CLKSEL_CON(59)) |= (2 << 14) | (2 << 12);
    *rockchip_cru_storage(s, CRU_CLKSEL_CON(60)) = 2;
    *rockchip_cru_storage(s, CRU_PMU1 + CRU_CLKSEL_CON(0)) =
        (1 << 7) | (3 << 4) | 7;
    *rockchip_cru_storage(s, CRU_PMU1 + CRU_CLKSEL_CON(2)) = 2 << 9;
    *rockchip_cru_storage(s, CRU_PMU1 + CRU_CLKSEL_CON(5)) = 2;
}

static void rockchip_cru_wdt_reset(void *opaque, int n, int level)
{
    RockchipCRUState *s = opaque;
    uint32_t con = *rockchip_cru_storage(s, CRU_GLB_RST_CON);

    if (!level || !(con & WDT_RST_ENABLE) || s->wdt_reset_status) {
        return;
    }

    if (get_watchdog_action() == WATCHDOG_ACTION_RESET &&
        reboot_action == REBOOT_ACTION_RESET) {
        /* GLBRST_ST records WDT0, watchdog and the selected reset stage. */
        s->wdt_reset_status = BIT(11) | BIT(6) |
                              (con & WDT_RST_FIRST ? BIT(4) : BIT(5));
    }
    watchdog_perform_action();
}

static void rockchip_cru_reset(DeviceState *dev)
{
    RockchipCRUState *s = ROCKCHIP_CRU(dev);

    rockchip_cru_reset_registers(s);
    *rockchip_cru_storage(s, CRU_GLBRST_ST) = s->wdt_reset_status;
    s->wdt_reset_status = 0;
    for (unsigned int i = 0; i < ARRAY_SIZE(s->rknpu_reset); i++) {
        qemu_set_irq(s->rknpu_reset[i], 0);
    }
    rockchip_cru_update_peripheral_resets(s, true);
    rockchip_cru_update_clocks(s, true);
}

static int rockchip_cru_post_load(void *opaque, int version_id)
{
    RockchipCRUState *s = opaque;

    rockchip_cru_update_peripheral_resets(s, false);
    rockchip_cru_update_clocks(s, false);
    return 0;
}

static const VMStateDescription vmstate_rockchip_cru = {
    .name = TYPE_ROCKCHIP_CRU,
    .version_id = 1,
    .minimum_version_id = 1,
    .post_load = rockchip_cru_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_ARRAY(regs, RockchipCRUState, ROCKCHIP_CRU_NUM_REGS),
        VMSTATE_UINT32_ARRAY(generic, RockchipCRUState, ROCKCHIP_CRU_NUM_WORDS),
        VMSTATE_END_OF_LIST()
    },
};

static void rockchip_cru_init(Object *obj)
{
    RockchipCRUState *s = ROCKCHIP_CRU(obj);

    /* Keep sparse CRU addresses in a compact RegisterInfo array. */
    for (unsigned int i = 0; i < ARRAY_SIZE(s->regs_info); i++) {
        const RegisterAccessInfo *access;
        unsigned int pll_regs = ARRAY_SIZE(rockchip_cru_pll_regs);
        unsigned int clock_regs = ARRAY_SIZE(rockchip_cru_clock_regs);

        if (i < pll_regs) {
            access = &rockchip_cru_pll_regs[i];
        } else if (i < pll_regs + clock_regs) {
            access = &rockchip_cru_clock_regs[i - pll_regs];
        } else {
            access = &rockchip_cru_ddr_regs[i - pll_regs - clock_regs];
        }
        s->regs_info[i] = (RegisterInfo) {
            .data = &s->regs[i],
            .data_size = sizeof(s->regs[i]),
            .access = access,
            .opaque = s,
        };
    }
    memory_region_init_io(&s->iomem, obj, &rockchip_cru_ops, s,
                          TYPE_ROCKCHIP_CRU, ROCKCHIP_CRU_SIZE);
    sysbus_init_mmio(SYS_BUS_DEVICE(obj), &s->iomem);
    qdev_init_gpio_in_named(DEVICE(obj), rockchip_cru_wdt_reset,
                            "wdt-reset", 1);
    qdev_init_gpio_out_named(DEVICE(obj), s->rknpu_reset, "rknpu-reset",
                             ARRAY_SIZE(s->rknpu_reset));
    qdev_init_gpio_out_named(DEVICE(obj), s->peripheral_reset,
                             "peripheral-reset",
                             ARRAY_SIZE(s->peripheral_reset));
    for (unsigned i = 0; i < ARRAY_SIZE(rockchip_cru_ports); i++) {
        s->clocks[i] = qdev_init_clock_out(DEVICE(obj),
                                           rockchip_cru_ports[i].name);
    }
    rockchip_cru_reset_registers(s);
    rockchip_cru_update_clocks(s, false);
}

static void rockchip_cru_class_init(ObjectClass *oc, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(oc);

    device_class_set_legacy_reset(dc, rockchip_cru_reset);
    dc->vmsd = &vmstate_rockchip_cru;
}

static const TypeInfo rockchip_cru_type_info = {
    .name = TYPE_ROCKCHIP_CRU,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(RockchipCRUState),
    .instance_init = rockchip_cru_init,
    .class_init = rockchip_cru_class_init,
};

static void rockchip_cru_register_types(void)
{
    type_register_static(&rockchip_cru_type_info);
}

type_init(rockchip_cru_register_types)
