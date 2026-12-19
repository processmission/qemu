/*
 * Sony PlayStation 2 vector unit interface (VIF0 and VIF1)
 *
 * Copyright (c) 2026 Process Mission
 * Copyright (c) 2026 Mig Yang <temashking@foxmail.com>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "qemu/bitops.h"
#include "qemu/log.h"
#include "hw/core/register.h"
#include "hw/display/ps2_vif.h"
#include "trace.h"

#define VIF_REG(off)            ((off) >> 2)

REG32(STAT, PS2_VIF_STAT)
    FIELD(STAT, MRK, 6, 1)
    FIELD(STAT, DBF, 7, 1)
    FIELD(STAT, INT, 11, 1)
    FIELD(STAT, ER1, 13, 1)
    FIELD(STAT, FDR, 23, 1)
REG32(FBRST, PS2_VIF_FBRST)
    FIELD(FBRST, RST, 0, 1)
    FIELD(FBRST, STC, 3, 1)
REG32(ERR, PS2_VIF_ERR)
    FIELD(ERR, MII, 0, 1)
REG32(MARK, PS2_VIF_MARK)
REG32(CYCLE, PS2_VIF_CYCLE)
REG32(MODE, PS2_VIF_MODE)
REG32(NUM, PS2_VIF_NUM)
REG32(MASK, PS2_VIF_MASK)
REG32(CODE, PS2_VIF_CODE)
REG32(ITOPS, PS2_VIF_ITOPS)
REG32(BASE, PS2_VIF_BASE)
REG32(OFST, PS2_VIF_OFST)
REG32(TOPS, PS2_VIF_TOPS)
REG32(ITOP, PS2_VIF_ITOP)
REG32(TOP, PS2_VIF_TOP)
REG32(R0, PS2_VIF_R0)
REG32(C0, PS2_VIF_C0)

enum {
    VIF_NOP = 0x00,
    VIF_STCYCL = 0x01,
    VIF_OFFSET = 0x02,
    VIF_BASE = 0x03,
    VIF_ITOP = 0x04,
    VIF_STMOD = 0x05,
    VIF_MSKPATH3 = 0x06,
    VIF_MARK = 0x07,
    VIF_FLUSHE = 0x10,
    VIF_FLUSH = 0x11,
    VIF_FLUSHA = 0x13,
    VIF_MSCAL = 0x14,
    VIF_MSCALF = 0x15,
    VIF_MSCNT = 0x17,
    VIF_STMASK = 0x20,
    VIF_STROW = 0x30,
    VIF_STCOL = 0x31,
    VIF_MPG = 0x4a,
    VIF_DIRECT = 0x50,
    VIF_DIRECTHL = 0x51,
    VIF_UNPACK = 0x60,
};

static uint8_t *vif_data_qword(PS2VIF *vif, uint32_t addr)
{
    return vif->vu->data + (addr % vif->vu->data_qwords) * 16;
}

static void vif_update_irq(PS2VIF *vif)
{
    bool pending = (vif->regs[VIF_REG(PS2_VIF_STAT)] & PS2_VIF_STAT_INT) &&
                   !(vif->regs[VIF_REG(PS2_VIF_ERR)] & PS2_VIF_ERR_MII);

    qemu_set_irq(vif->irq, pending);
}

static void vif_start_vu(PS2VIF *vif, uint32_t pc)
{
    uint32_t *regs = vif->regs;
    uint32_t *stat = &regs[VIF_REG(PS2_VIF_STAT)];

    if (vif->vif1) {
        /* Swap the double buffer. */
        regs[VIF_REG(PS2_VIF_TOP)] = regs[VIF_REG(PS2_VIF_TOPS)];
        regs[VIF_REG(PS2_VIF_ITOP)] = regs[VIF_REG(PS2_VIF_ITOPS)];
        *stat ^= PS2_VIF_STAT_DBF;
        regs[VIF_REG(PS2_VIF_TOPS)] = regs[VIF_REG(PS2_VIF_BASE)] +
            ((*stat & PS2_VIF_STAT_DBF) ? regs[VIF_REG(PS2_VIF_OFST)] : 0);
    } else {
        regs[VIF_REG(PS2_VIF_ITOPS)] &= 0xff;
        regs[VIF_REG(PS2_VIF_ITOP)] = regs[VIF_REG(PS2_VIF_ITOPS)];
    }
    ps2_vu_run(vif->vu, pc);
}

/* The vectors of an UNPACK that take data, with CL and WL of CYCLE. */
static uint32_t vif_unpack_vectors(uint32_t num, uint32_t cl, uint32_t wl)
{
    if (wl <= cl) {
        return num;
    }
    return num / wl * cl + MIN(num % wl, cl);
}

static uint32_t vif_unpack_words(PS2VIF *vif, uint32_t cmd)
{
    uint32_t cycle = vif->regs[VIF_REG(PS2_VIF_CYCLE)];
    uint32_t num = extract32(cmd, 16, 8) ?: 256;
    unsigned int vn = extract32(cmd, 26, 2), vl = extract32(cmd, 24, 2);
    uint32_t bits = vl == 3 ? 16 : (32 >> vl) * (vn + 1);
    uint32_t vectors = vif_unpack_vectors(num, extract32(cycle, 0, 8),
                                          extract32(cycle, 8, 8) ?: 256);

    return DIV_ROUND_UP(vectors * bits, 32);
}

/* Element e of the UNPACK data, as a 32-bit value. */
static uint32_t vif_unpack_element(PS2VIF *vif, uint32_t e,
                                   unsigned int vl, bool usn)
{
    uint32_t size = 32 >> vl;
    uint32_t bit = e * size;
    uint32_t w = bit / 32;
    uint32_t v;

    if (w >= vif->unpack_len) {
        return 0;
    }
    v = extract32(vif->unpack_data[w], bit % 32, size);
    if (size < 32 && !usn) {
        v = sextract32(v, 0, size);
    }
    return v;
}

static void vif_unpack(PS2VIF *vif)
{
    uint32_t cmd = vif->cmd;
    uint32_t *regs = vif->regs;
    uint32_t cycle = regs[VIF_REG(PS2_VIF_CYCLE)];
    uint32_t cl = extract32(cycle, 0, 8), wl = extract32(cycle, 8, 8) ?: 256;
    uint32_t num = extract32(cmd, 16, 8) ?: 256;
    unsigned int vn = extract32(cmd, 26, 2), vl = extract32(cmd, 24, 2);
    bool usn = extract32(cmd, 14, 1), masked = extract32(cmd, 28, 1);
    uint32_t mode = regs[VIF_REG(PS2_VIF_MODE)] & 3;
    uint32_t mask = regs[VIF_REG(PS2_VIF_MASK)];
    uint32_t addr = extract32(cmd, 0, 10);
    uint32_t vec = 0;

    if (vif->vif1 && extract32(cmd, 15, 1)) {
        addr += regs[VIF_REG(PS2_VIF_TOPS)];
    }

    for (uint32_t n = 0; n < num; n++) {
        uint32_t pos = n % wl;
        uint32_t row = MIN(pos, 3);
        uint32_t qaddr = wl <= cl ? addr + n / wl * cl + pos : addr + n;
        uint8_t *mem = vif_data_qword(vif, qaddr);
        bool has_data = wl <= cl || pos < cl;
        uint32_t d[4] = { 0 };

        if (has_data) {
            if (vl == 3) {
                uint32_t c = vif_unpack_element(vif, vec, 1, true);

                d[0] = extract32(c, 0, 5) << 3;
                d[1] = extract32(c, 5, 5) << 3;
                d[2] = extract32(c, 10, 5) << 3;
                d[3] = extract32(c, 15, 1) << 7;
            } else if (vn == 0) {
                d[0] = vif_unpack_element(vif, vec, vl, usn);
                d[1] = d[2] = d[3] = d[0];
            } else {
                /* V2 repeats x and y; V3 takes w from the next element. */
                uint32_t comps = vn + 1;

                for (int f = 0; f < 4; f++) {
                    uint32_t e = vec * comps + (vn == 1 ? f % 2 : f);

                    d[f] = vif_unpack_element(vif, e, vl, usn);
                }
            }
            vec++;
        }

        for (int f = 0; f < 4; f++) {
            unsigned int m = masked ? extract32(mask, (row * 4 + f) * 2, 2) : 0;
            uint32_t *r = &regs[VIF_REG(PS2_VIF_R0 + f * 16)];

            if (!has_data && m == 0) {
                m = 1;
            }
            switch (m) {
            case 0:
                if (vl != 3) {
                    if (mode == 1) {
                        d[f] += *r;
                    } else if (mode == 2) {
                        *r += d[f];
                        d[f] = *r;
                    } else if (mode == 3) {
                        *r = d[f];
                    }
                }
                stl_le_p(mem + f * 4, d[f]);
                break;
            case 1:
                stl_le_p(mem + f * 4, *r);
                break;
            case 2:
                stl_le_p(mem + f * 4,
                         regs[VIF_REG(PS2_VIF_C0 + row * 16)]);
                break;
            }
        }
        memory_region_set_dirty(vif->vu->data_mr,
                                (qaddr % vif->vu->data_qwords) * 16, 16);
    }
}

/* Take one word of the data of the current VIFcode. */
static void vif_data(PS2VIF *vif, uint32_t word)
{
    unsigned int op = extract32(vif->cmd, 24, 7);
    uint32_t *regs = vif->regs;
    PS2VU *vu = vif->vu;
    uint8_t buf[4];

    vif->cmd_left--;
    switch (op) {
    case VIF_STMASK:
        regs[VIF_REG(PS2_VIF_MASK)] = word;
        break;
    case VIF_STROW:
        regs[VIF_REG(PS2_VIF_R0 + (3 - vif->cmd_left) * 16)] = word;
        break;
    case VIF_STCOL:
        regs[VIF_REG(PS2_VIF_C0 + (3 - vif->cmd_left) * 16)] = word;
        break;
    case VIF_MPG: {
        uint32_t off = (vif->cmd_addr++ % (vu->micro_pairs * 2)) * 4;

        stl_le_p(vu->micro + off, word);
        memory_region_set_dirty(vu->micro_mr, off, 4);
        break;
    }
    case VIF_DIRECT:
    case VIF_DIRECTHL:
        if (!vif->direct) {
            qemu_log_mask(LOG_GUEST_ERROR, "%s: DIRECT without GS sink\n",
                          vif->name);
            break;
        }
        stl_le_p(buf, word);
        vif->direct(vif->opaque, buf, sizeof(buf));
        break;
    default:
        /* UNPACK */
        vif->unpack_data[vif->unpack_len++] = word;
        if (!vif->cmd_left) {
            vif_unpack(vif);
        }
        break;
    }
}

/* The VIFcodes that only VIF1 has */
static bool vif_vif1_only(unsigned int op)
{
    switch (op) {
    case VIF_OFFSET:
    case VIF_BASE:
    case VIF_MSKPATH3:
    case VIF_FLUSH:
    case VIF_FLUSHA:
    case VIF_DIRECT:
    case VIF_DIRECTHL:
        return true;
    default:
        return false;
    }
}

static void vif_command(PS2VIF *vif, uint32_t cmd)
{
    unsigned int op = extract32(cmd, 24, 7);
    uint32_t imm = extract32(cmd, 0, 16);
    uint32_t num = extract32(cmd, 16, 8);
    uint32_t *regs = vif->regs;

    trace_ps2_vif_code(vif->name, cmd);
    vif->cmd = cmd;
    vif->cmd_left = 0;
    regs[VIF_REG(PS2_VIF_CODE)] = cmd;

    if (cmd & BIT(31)) {
        regs[VIF_REG(PS2_VIF_STAT)] |= PS2_VIF_STAT_INT;
        vif_update_irq(vif);
    }

    if (op >= VIF_UNPACK) {
        unsigned int vn = extract32(cmd, 26, 2), vl = extract32(cmd, 24, 2);

        if (vl == 3 && vn != 3) {
            regs[VIF_REG(PS2_VIF_STAT)] |= PS2_VIF_STAT_ER1;
            qemu_log_mask(LOG_GUEST_ERROR, "%s: reserved UNPACK 0x%08x\n",
                          vif->name, cmd);
            return;
        }
        vif->cmd_left = vif_unpack_words(vif, cmd);
        vif->unpack_len = 0;
        regs[VIF_REG(PS2_VIF_NUM)] = num;
        /* CL == 0 with WL > 0 fills purely from R/C without FIFO data. */
        if (!vif->cmd_left) {
            vif_unpack(vif);
        }
        return;
    }
    if (!vif->vif1 && vif_vif1_only(op)) {
        regs[VIF_REG(PS2_VIF_STAT)] |= PS2_VIF_STAT_ER1;
        op = 0x7f;
    }

    switch (op) {
    case VIF_NOP:
    case VIF_FLUSHE:
    case VIF_FLUSH:
    case VIF_FLUSHA:
        break;
    case VIF_MSKPATH3:
        if (vif->mskpath3) {
            vif->mskpath3(vif->opaque, !!(imm & BIT(15)));
        }
        break;
    case VIF_STCYCL:
        regs[VIF_REG(PS2_VIF_CYCLE)] = imm;
        break;
    case VIF_OFFSET:
        regs[VIF_REG(PS2_VIF_OFST)] = imm & 0x3ff;
        regs[VIF_REG(PS2_VIF_STAT)] &= ~PS2_VIF_STAT_DBF;
        regs[VIF_REG(PS2_VIF_TOPS)] = regs[VIF_REG(PS2_VIF_BASE)];
        break;
    case VIF_BASE:
        regs[VIF_REG(PS2_VIF_BASE)] = imm & 0x3ff;
        break;
    case VIF_ITOP:
        regs[VIF_REG(PS2_VIF_ITOPS)] = imm & 0x3ff;
        break;
    case VIF_STMOD:
        regs[VIF_REG(PS2_VIF_MODE)] = imm & 3;
        break;
    case VIF_MARK:
        regs[VIF_REG(PS2_VIF_MARK)] = imm;
        regs[VIF_REG(PS2_VIF_STAT)] |= PS2_VIF_STAT_MRK;
        break;
    case VIF_MSCAL:
    case VIF_MSCALF:
        vif_start_vu(vif, imm);
        break;
    case VIF_MSCNT:
        vif_start_vu(vif, vif->vu->tpc);
        break;
    case VIF_STMASK:
        vif->cmd_left = 1;
        break;
    case VIF_STROW:
    case VIF_STCOL:
        vif->cmd_left = 4;
        break;
    case VIF_MPG:
        vif->cmd_left = (num ?: 256) * 2;
        vif->cmd_addr = imm * 2;
        break;
    case VIF_DIRECT:
    case VIF_DIRECTHL:
        vif->cmd_left = (imm ?: 0x10000) * 4;
        break;
    default:
        qemu_log_mask(LOG_GUEST_ERROR, "%s: bad VIFcode 0x%08x\n", vif->name,
                      cmd);
        break;
    }
}

static void vif_write_word(PS2VIF *vif, uint32_t word)
{
    if (vif->cmd_left) {
        vif_data(vif, word);
    } else {
        vif_command(vif, word);
    }
}

void ps2_vif_write(PS2VIF *vif, const uint8_t *buf, uint32_t len)
{
    g_assert(QEMU_IS_ALIGNED(len, 4));
    for (uint32_t i = 0; i < len; i += 4) {
        vif_write_word(vif, ldl_le_p(buf + i));
    }
}

/* FBRST.RST: drop the current VIFcode; VIF0 keeps STAT.MRK. */
static void vif_reset_parser(PS2VIF *vif)
{
    vif->cmd = 0;
    vif->cmd_left = 0;
    vif->cmd_addr = 0;
    vif->unpack_len = 0;
    vif->regs[VIF_REG(PS2_VIF_STAT)] &= vif->vif1 ? 0 : PS2_VIF_STAT_MRK;
    vif->regs[VIF_REG(PS2_VIF_ERR)] = 0;
    vif_update_irq(vif);
}

void ps2_vif_reset(PS2VIF *vif)
{
    for (int i = 0; i < PS2_VIF_R_MAX; i++) {
        register_reset(&vif->regs_info[i]);
    }
    vif_reset_parser(vif);
    vif->cmd_addr = 0;
}

uint32_t ps2_vif_reg(PS2VIF *vif, hwaddr reg)
{
    return vif->regs[VIF_REG(reg)];
}

static uint64_t vif_ro_pre_write(RegisterInfo *reg, uint64_t val)
{
    PS2VIF *vif = reg->opaque;

    qemu_log_mask(LOG_GUEST_ERROR, "%s: write of 0x%" PRIx64
                  " to register 0x%" HWADDR_PRIx "\n", vif->name, val,
                  reg->access->addr);
    return val;
}

static uint64_t vif_stat_pre_write(RegisterInfo *reg, uint64_t val)
{
    PS2VIF *vif = reg->opaque;
    uint32_t old = vif->regs[R_STAT];

    if (vif->vif1) {
        return (old & ~R_STAT_FDR_MASK) | (val & R_STAT_FDR_MASK);
    }
    return old;
}

static uint64_t vif_fbrst_post_read(RegisterInfo *reg, uint64_t val)
{
    return 0;
}

static uint64_t vif_fbrst_pre_write(RegisterInfo *reg, uint64_t val)
{
    PS2VIF *vif = reg->opaque;

    if (FIELD_EX32(val, FBRST, RST)) {
        vif_reset_parser(vif);
    }
    if (FIELD_EX32(val, FBRST, STC)) {
        vif->regs[R_STAT] &= ~(R_STAT_INT_MASK | R_STAT_ER1_MASK);
        vif_update_irq(vif);
    }
    return 0;
}

static void vif_err_post_write(RegisterInfo *reg, uint64_t val)
{
    PS2VIF *vif = reg->opaque;

    if (!device_is_in_reset(vif->owner)) {
        vif_update_irq(vif);
    }
}

static void vif_mark_post_write(RegisterInfo *reg, uint64_t val)
{
    PS2VIF *vif = reg->opaque;

    if (!device_is_in_reset(vif->owner)) {
        vif->regs[R_STAT] &= ~R_STAT_MRK_MASK;
    }
}

#define VIF_RO_REG(rname, offset) \
    { .name = rname, .addr = (offset), .ro = UINT32_MAX, \
      .pre_write = vif_ro_pre_write }

static const RegisterAccessInfo ps2_vif_regs_info[] = {
    {
        .name = "STAT",
        .addr = A_STAT,
        .pre_write = vif_stat_pre_write,
    }, {
        .name = "FBRST",
        .addr = A_FBRST,
        .post_read = vif_fbrst_post_read,
        .pre_write = vif_fbrst_pre_write,
    }, {
        .name = "ERR",
        .addr = A_ERR,
        .ro = ~7u,
        .post_write = vif_err_post_write,
    }, {
        .name = "MARK",
        .addr = A_MARK,
        .ro = ~0xffffu,
        .post_write = vif_mark_post_write,
    },
    VIF_RO_REG("CYCLE", A_CYCLE),
    VIF_RO_REG("MODE", A_MODE),
    VIF_RO_REG("NUM", A_NUM),
    VIF_RO_REG("MASK", A_MASK),
    VIF_RO_REG("CODE", A_CODE),
    VIF_RO_REG("ITOPS", A_ITOPS),
    VIF_RO_REG("BASE", A_BASE),
    VIF_RO_REG("OFST", A_OFST),
    VIF_RO_REG("TOPS", A_TOPS),
    VIF_RO_REG("ITOP", A_ITOP),
    VIF_RO_REG("TOP", A_TOP),
    VIF_RO_REG("RSVD_F0", 0x0f0),
    VIF_RO_REG("R0", A_R0),
    VIF_RO_REG("R1", A_R0 + 0x10),
    VIF_RO_REG("R2", A_R0 + 0x20),
    VIF_RO_REG("R3", A_R0 + 0x30),
    VIF_RO_REG("C0", A_C0),
    VIF_RO_REG("C1", A_C0 + 0x10),
    VIF_RO_REG("C2", A_C0 + 0x20),
    VIF_RO_REG("C3", A_C0 + 0x30),
};

static const MemoryRegionOps vif_ops = {
    .read = register_read_memory,
    .write = register_write_memory,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = {
        .min_access_size = 4,
        .max_access_size = 4,
    },
    .impl = {
        .min_access_size = 4,
        .max_access_size = 4,
    },
};

static uint64_t vif_fifo_read(void *opaque, hwaddr addr, unsigned int size)
{
    PS2VIF *vif = opaque;

    qemu_log_mask(LOG_GUEST_ERROR, "%s: read of the VIF FIFO\n", vif->name);
    return 0;
}

static void vif_fifo_write(void *opaque, hwaddr addr, uint64_t val,
                           unsigned int size)
{
    vif_write_word(opaque, val);
}

static const MemoryRegionOps vif_fifo_ops = {
    .read = vif_fifo_read,
    .write = vif_fifo_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = {
        .min_access_size = 4,
        .max_access_size = 8,
    },
    .impl = {
        .min_access_size = 4,
        .max_access_size = 4,
    },
};

void ps2_vif_init(PS2VIF *vif, Object *owner, const char *name, bool vif1,
                  PS2VU *vu)
{
    g_autofree char *fifo = g_strdup_printf("%s-fifo", name);
    RegisterInfoArray *reg_array;

    vif->name = name;
    vif->vif1 = vif1;
    vif->owner = DEVICE(owner);
    vif->vu = vu;
    reg_array = register_init_block32(DEVICE(owner), ps2_vif_regs_info,
                                      ARRAY_SIZE(ps2_vif_regs_info),
                                      vif->regs_info, vif->regs, &vif_ops,
                                      false, 0);
    for (int i = 0; i < reg_array->num_elements; i++) {
        reg_array->r[i]->opaque = vif;
    }
    memory_region_init_io(&vif->iomem, owner, &vif_ops, reg_array, name,
                          PS2_VIF_SIZE);
    memory_region_init_io(&vif->fifo_iomem, owner, &vif_fifo_ops, vif, fifo,
                          PS2_VIF_FIFO_SIZE);
}

/* The data that the current VIFcode still takes must fit it. */
int ps2_vif_post_load(PS2VIF *vif)
{
    unsigned int op = extract32(vif->cmd, 24, 7);
    uint32_t max;

    if (vif->unpack_len > PS2_VIF_UNPACK_MAX) {
        return -EINVAL;
    }
    if (!vif->cmd_left) {
        return 0;
    }
    if (op >= VIF_UNPACK) {
        max = vif_unpack_words(vif, vif->cmd);
        return vif->cmd_left <= max &&
               vif->unpack_len == max - vif->cmd_left ? 0 : -EINVAL;
    }
    switch (op) {
    case VIF_STMASK:
        max = 1;
        break;
    case VIF_STROW:
    case VIF_STCOL:
        max = 4;
        break;
    case VIF_MPG:
        max = 256 * 2;
        break;
    case VIF_DIRECT:
    case VIF_DIRECTHL:
        max = vif->vif1 ? 0x10000 * 4 : 0;
        break;
    default:
        max = 0;
        break;
    }
    return vif->cmd_left <= max ? 0 : -EINVAL;
}

const VMStateDescription vmstate_ps2_vif = {
    .name = "ps2-vif",
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_ARRAY(regs, PS2VIF, PS2_VIF_R_MAX),
        VMSTATE_UINT32(cmd, PS2VIF),
        VMSTATE_UINT32(cmd_left, PS2VIF),
        VMSTATE_UINT32(cmd_addr, PS2VIF),
        VMSTATE_UINT32_ARRAY(unpack_data, PS2VIF, PS2_VIF_UNPACK_MAX),
        VMSTATE_UINT32(unpack_len, PS2VIF),
        VMSTATE_END_OF_LIST()
    },
};
