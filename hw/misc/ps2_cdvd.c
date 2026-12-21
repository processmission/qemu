/*
 * Sony PlayStation 2 CD/DVD drive controller (MechaCon), without a disc
 *
 * Copyright (c) 2026 Process Mission
 * Copyright (c) 2026 Mig Yang <temashking@foxmail.com>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "hw/misc/ps2_cdvd.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-properties.h"
#include "hw/core/register.h"
#include "hw/core/resettable.h"
#include "migration/vmstate.h"
#include "qapi/error.h"
#include "qemu/bcd.h"
#include "qemu/bswap.h"
#include "qemu/ctype.h"
#include "qemu/cutils.h"
#include "qemu/log.h"
#include "qemu/module.h"
#include "system/rtc.h"
#include "system/runstate.h"
#include "trace.h"

REG8(NCMD, PS2_CDVD_NCMD)
REG8(NREADY, PS2_CDVD_NREADY)
REG8(HOWTO, PS2_CDVD_ERROR)
REG8(BREAK, PS2_CDVD_BREAK)
REG8(INTR_STAT, PS2_CDVD_INTR_STAT)
REG8(STATUS, PS2_CDVD_STATUS)
REG8(STICKY, PS2_CDVD_STICKY)
REG8(POS_SEC, 0x0d)
REG8(TYPE, PS2_CDVD_TYPE)
REG8(SCMD, PS2_CDVD_SCMD)
REG8(SREADY, PS2_CDVD_SREADY)
REG8(SDATA, PS2_CDVD_SDATA)
REG8(DEC_SET, PS2_CDVD_DEC_SET)

/* N-command errors */
#define PS2_CDVD_ERR_NO_DISC    0x12
#define PS2_CDVD_ERR_NOT_READY  0x13
#define PS2_CDVD_ERR_PARAM      0x22

#define PS2_CDVD_MECHA_VERSION  0x00020603

/* Japan Standard Time is UTC+9. */
#define PS2_CDVD_JST_OFFSET     (9 * 60 * 60)

typedef struct PS2CDVDNVMLayout {
    uint16_t config[3];
    uint16_t console_id;
    uint16_t ilink_id;
    uint16_t model;
} PS2CDVDNVMLayout;

/* The BIOS moved some NVM fields in version 1.70. */
#define PS2_CDVD_NVM_V170       ((1 << 8) | 70)

static const PS2CDVDNVMLayout ps2_cdvd_nvm_layout[] = {
    {
        .config = { 0x280, 0x300, 0x200 },
        .console_id = 0x1c8,
        .ilink_id = 0x1c0,
        .model = 0x1a0,
    }, {
        .config = { 0x270, 0x2b0, 0x200 },
        .console_id = 0x1f0,
        .ilink_id = 0x1e0,
        .model = 0x1b0,
    },
};

/* Blocks of 16 bytes in each configuration area */
static const uint8_t ps2_cdvd_config_blocks[] = { 4, 2, 7 };

static const uint8_t ps2_cdvd_ilink_id[8] = {
    0x00, 0xac, 0xff, 0xff, 0xff, 0xff, 0xb9, 0x86,
};

typedef struct PS2CDVDFixedReply {
    uint8_t cmd;
    uint8_t len;
    uint8_t data[2];
} PS2CDVDFixedReply;

/* S-commands for parts of the console that are not there */
static const PS2CDVDFixedReply ps2_cdvd_fixed_replies[] = {
    { 0x14, 1 },                /* audio digital output */
    { 0x15, 1, { 5 } },         /* forbid DVD player */
    { 0x16, 1 },                /* auto adjust */
    { 0x1a, 1, { 1 } },         /* boot certify */
    { 0x1b, 1 },                /* cancel power off */
    { 0x1c, 1 },                /* blue LED */
    { 0x1e, 5, { 0, 0x14 } },   /* remote control key */
    { 0x20, 3, { 0, 1 } },      /* remote control status */
    { 0x22, 10 },               /* wake up time */
    { 0x24, 1 },                /* remote control bypass */
    { 0x29, 1 },                /* game start notice */
    { 0x31, 1 },                /* set medium removal */
    { 0x32, 2 },                /* get medium removal */
};

static void ps2_cdvd_set_irq(PS2CDVDState *s, uint8_t bit)
{
    if (!(s->regs[R_INTR_STAT] & bit)) {
        qemu_irq_pulse(s->irq);
    }
    s->regs[R_INTR_STAT] |= bit;
    trace_ps2_cdvd_irq(s->regs[R_INTR_STAT]);
}

static void ps2_cdvd_set_ready(PS2CDVDState *s, uint8_t ready)
{
    s->regs[R_NREADY] = ready | PS2_CDVD_READY_MECHA | PS2_CDVD_READY_DEV9CON;
}

static void ps2_cdvd_set_status(PS2CDVDState *s, uint8_t status)
{
    s->regs[R_STATUS] = status;
    s->regs[R_STICKY] |= status;
}

/* The drive closes its tray and finds no disc right away. */
static void ps2_cdvd_close_tray(PS2CDVDState *s)
{
    ps2_cdvd_set_status(s, PS2_CDVD_STATUS_STOP);
    ps2_cdvd_set_status(s, PS2_CDVD_STATUS_SEEK);
    ps2_cdvd_set_status(s, PS2_CDVD_STATUS_PAUSE);
    ps2_cdvd_set_ready(s, PS2_CDVD_READY_READY);
}

static void ps2_cdvd_nvm_read(PS2CDVDState *s, uint8_t *buf, unsigned int addr,
                              unsigned int len)
{
    for (unsigned int i = 0; i < len; i++) {
        buf[i] = addr + i < PS2_CDVD_NVM_SIZE ? s->nvm[addr + i] : 0;
    }
}

static void ps2_cdvd_nvm_write(PS2CDVDState *s, const uint8_t *buf,
                               unsigned int addr, unsigned int len)
{
    for (unsigned int i = 0; i < len && addr + i < PS2_CDVD_NVM_SIZE; i++) {
        s->nvm[addr + i] = buf[i];
    }
}

static void ps2_cdvd_ncmd(PS2CDVDState *s, uint8_t cmd)
{
    uint8_t error = 0;

    if (!(s->regs[R_NREADY] & PS2_CDVD_READY_READY)) {
        error = PS2_CDVD_ERR_NOT_READY;
    } else {
        s->regs[R_NCMD] = cmd;
        if (cmd) {
            error = PS2_CDVD_ERR_NO_DISC;
        } else if (s->nparam_len) {
            error = PS2_CDVD_ERR_PARAM;
        } else {
            ps2_cdvd_set_ready(s, PS2_CDVD_READY_READY);
        }
    }
    trace_ps2_cdvd_ncmd(cmd, s->nparam_len, error);
    if (error) {
        s->error = error;
        s->regs[R_NREADY] |= PS2_CDVD_READY_ERROR;
    }
    ps2_cdvd_set_irq(s, PS2_CDVD_IRQ_DONE);
    s->nparam_len = 0;
}

static void ps2_cdvd_result(PS2CDVDState *s, uint32_t len)
{
    s->result_len = len;
    s->result_pos = 0;
}

static void ps2_cdvd_mecha_cmd(PS2CDVDState *s)
{
    if (s->sparam_len < 1) {
        qemu_log_mask(LOG_GUEST_ERROR, "%s: missing MechaCon subcommand\n",
                      __func__);
        ps2_cdvd_result(s, 1);
        s->result[0] = 0x80;
        return;
    }
    switch (s->sparam[0]) {
    case 0x00:
        ps2_cdvd_result(s, 4);
        stl_le_p(s->result, s->mecha_version);
        break;
    case 0x30:
        ps2_cdvd_result(s, 2);
        s->result[0] = s->regs[R_STATUS];
        s->result[1] = s->regs[R_STATUS] & PS2_CDVD_STATUS_TRAY ? 8 : 0;
        break;
    case 0x44:
        ps2_cdvd_result(s, 1);
        if (s->sparam_len < 9) {
            qemu_log_mask(LOG_GUEST_ERROR, "%s: console ID write needs 9 "
                          "parameters, got %u\n", __func__, s->sparam_len);
            s->result[0] = 0x80;
            return;
        }
        ps2_cdvd_nvm_write(s, &s->sparam[1], s->layout->console_id, 8);
        break;
    case 0x45:
        ps2_cdvd_result(s, 9);
        ps2_cdvd_nvm_read(s, &s->result[1], s->layout->console_id, 8);
        break;
    case 0xef:
        /* Temperature, 30.5 degrees */
        ps2_cdvd_result(s, 3);
        s->result[1] = 0x0f;
        s->result[2] = 0x05;
        break;
    case 0xfd:
        /* Renewal date, 2004-12-10 01:30, in BCD */
        ps2_cdvd_result(s, 6);
        s->result[1] = 0x04;
        s->result[2] = 0x12;
        s->result[3] = 0x10;
        s->result[4] = 0x01;
        s->result[5] = 0x30;
        break;
    default:
        qemu_log_mask(LOG_UNIMP, "%s: unimplemented MechaCon command 0x%02x\n",
                      __func__, s->sparam[0]);
        ps2_cdvd_result(s, 1);
        s->result[0] = 0x81;
        break;
    }
}

static void ps2_cdvd_tray_cmd(PS2CDVDState *s)
{
    ps2_cdvd_result(s, 1);
    if (s->sparam_len < 1) {
        qemu_log_mask(LOG_GUEST_ERROR, "%s: missing tray parameter\n",
                      __func__);
        s->result[0] = 0x80;
        return;
    }
    if (s->sparam[0] == 0) {
        if (s->regs[R_STATUS] & PS2_CDVD_STATUS_TRAY) {
            s->result[0] = 0x80;
            return;
        }
        ps2_cdvd_set_status(s, PS2_CDVD_STATUS_TRAY);
        ps2_cdvd_set_ready(s, 0);
        ps2_cdvd_set_irq(s, PS2_CDVD_IRQ_EJECT);
    } else {
        if (!(s->regs[R_STATUS] & PS2_CDVD_STATUS_TRAY)) {
            s->result[0] = 0x80;
            return;
        }
        ps2_cdvd_close_tray(s);
    }
}

static bool ps2_cdvd_bcd_valid(uint8_t v)
{
    return (v & 0x0f) <= 9 && (v >> 4) <= 9;
}

/* Assumes -rtc base=utc so JST is UTC + 9 hours. */
static void ps2_cdvd_read_rtc(PS2CDVDState *s)
{
    struct tm tm;

    qemu_get_timedate(&tm, s->rtc_offset + PS2_CDVD_JST_OFFSET);
    ps2_cdvd_result(s, 8);
    s->result[1] = to_bcd(tm.tm_sec);
    s->result[2] = to_bcd(tm.tm_min);
    s->result[3] = to_bcd(tm.tm_hour);
    s->result[5] = to_bcd(tm.tm_mday);
    s->result[6] = to_bcd(tm.tm_mon + 1);
    s->result[7] = to_bcd(tm.tm_year % 100);
}

static void ps2_cdvd_write_rtc(PS2CDVDState *s)
{
    struct tm tm = { 0 };
    const uint8_t *p;
    int sec, min, hour, mday, mon, year;

    ps2_cdvd_result(s, 1);
    if (s->sparam_len < 7) {
        qemu_log_mask(LOG_GUEST_ERROR, "%s: %u parameters, 7 needed\n",
                      __func__, s->sparam_len);
        s->result[0] = 0x80;
        return;
    }
    /* The last seven parameters count. */
    p = &s->sparam[s->sparam_len - 7];
    if (!ps2_cdvd_bcd_valid(p[0]) || !ps2_cdvd_bcd_valid(p[1]) ||
        !ps2_cdvd_bcd_valid(p[2]) || !ps2_cdvd_bcd_valid(p[4]) ||
        !ps2_cdvd_bcd_valid(p[5] & 0x7f) || !ps2_cdvd_bcd_valid(p[6])) {
        qemu_log_mask(LOG_GUEST_ERROR, "%s: invalid BCD RTC value\n",
                      __func__);
        s->result[0] = 0x80;
        return;
    }
    sec = from_bcd(p[0]);
    min = from_bcd(p[1]);
    hour = from_bcd(p[2]);
    mday = from_bcd(p[4]);
    mon = from_bcd(p[5] & 0x7f);
    year = from_bcd(p[6]);
    if (sec > 59 || min > 59 || hour > 23 || mday < 1 || mday > 31 ||
        mon < 1 || mon > 12 || year > 99) {
        qemu_log_mask(LOG_GUEST_ERROR, "%s: out-of-range RTC value\n",
                      __func__);
        s->result[0] = 0x80;
        return;
    }
    tm.tm_sec = sec;
    tm.tm_min = min;
    tm.tm_hour = hour;
    tm.tm_mday = mday;
    tm.tm_mon = mon - 1;
    tm.tm_year = year + 100;
    s->rtc_offset = qemu_timedate_diff(&tm) - PS2_CDVD_JST_OFFSET;
}

/* The NVM holds 16-bit words, which go out high byte first. */
static void ps2_cdvd_nvm_cmd(PS2CDVDState *s, bool write)
{
    unsigned int need = write ? 4 : 2;
    unsigned int addr;

    if (s->sparam_len < need) {
        qemu_log_mask(LOG_GUEST_ERROR, "%s: NVM %s needs %u parameters, "
                      "got %u\n", __func__, write ? "write" : "read",
                      need, s->sparam_len);
        ps2_cdvd_result(s, 1);
        s->result[0] = 0xff;
        return;
    }
    addr = lduw_be_p(s->sparam);
    ps2_cdvd_result(s, write || addr >= PS2_CDVD_NVM_SIZE / 2 ? 1 : 3);
    if (addr >= PS2_CDVD_NVM_SIZE / 2) {
        qemu_log_mask(LOG_GUEST_ERROR, "%s: word 0x%x out of range\n",
                      __func__, addr);
        s->result[0] = 0xff;
    } else if (write) {
        s->nvm[2 * addr] = s->sparam[3];
        s->nvm[2 * addr + 1] = s->sparam[2];
    } else {
        s->result[1] = s->nvm[2 * addr + 1];
        s->result[2] = s->nvm[2 * addr];
    }
}

static void ps2_cdvd_read_ilink_id(PS2CDVDState *s)
{
    ps2_cdvd_result(s, 9);
    ps2_cdvd_nvm_read(s, &s->result[1], s->layout->ilink_id, 8);
    if (!s->result[3] && !s->result[4]) {
        memcpy(&s->result[1], ps2_cdvd_ilink_id, sizeof(ps2_cdvd_ilink_id));
    }
}

/* Areas other than 0 and 2 are the second one, without a block limit. */
static unsigned int ps2_cdvd_config_addr(PS2CDVDState *s)
{
    unsigned int area = s->config_area == 2 ? 2 : !!s->config_area;

    return s->layout->config[area] + 16 * s->config_index;
}

static bool ps2_cdvd_config_full(PS2CDVDState *s)
{
    return s->config_area < ARRAY_SIZE(ps2_cdvd_config_blocks) &&
           s->config_index >= ps2_cdvd_config_blocks[s->config_area];
}

static void ps2_cdvd_config_cmd(PS2CDVDState *s, uint8_t cmd)
{
    ps2_cdvd_result(s, cmd == 0x41 ? 16 : 1);
    switch (cmd) {
    case 0x40:
        if (s->sparam_len < 3) {
            qemu_log_mask(LOG_GUEST_ERROR, "%s: OpenConfig needs 3 "
                          "parameters, got %u\n", __func__, s->sparam_len);
            s->result[0] = 0x80;
            return;
        }
        s->config_write = s->sparam[0];
        s->config_area = s->sparam[1];
        s->config_blocks = s->sparam[2];
        s->config_index = 0;
        break;
    case 0x41:
        if (s->config_write) {
            s->result[0] = 0x80;
        } else if (s->config_index < s->config_blocks &&
                   !ps2_cdvd_config_full(s)) {
            ps2_cdvd_nvm_read(s, s->result, ps2_cdvd_config_addr(s), 16);
            s->config_index++;
        }
        break;
    case 0x42:
        if (s->sparam_len < 16) {
            qemu_log_mask(LOG_GUEST_ERROR, "%s: WriteConfig needs 16 "
                          "parameters, got %u\n", __func__, s->sparam_len);
            s->result[0] = 0x80;
            return;
        }
        if (s->config_write == 1 && s->config_index < s->config_blocks &&
            !ps2_cdvd_config_full(s)) {
            ps2_cdvd_nvm_write(s, s->sparam, ps2_cdvd_config_addr(s), 16);
            s->config_index++;
        }
        break;
    case 0x43:
        s->config_write = 0;
        s->config_area = 0;
        s->config_blocks = 0;
        s->config_index = 0;
        break;
    }
}

static void ps2_cdvd_scmd(PS2CDVDState *s, uint8_t cmd)
{
    s->regs[R_SCMD] = cmd;
    memset(s->result, 0, sizeof(s->result));
    switch (cmd) {
    case 0x02:
        /* Q subchannel, an error without a disc */
        ps2_cdvd_result(s, 11);
        s->result[0] = 0x80;
        break;
    case 0x03:
        ps2_cdvd_mecha_cmd(s);
        break;
    case 0x05:
        ps2_cdvd_result(s, 1);
        s->regs[R_STICKY] = s->regs[R_STATUS] & PS2_CDVD_STATUS_TRAY;
        break;
    case 0x06:
        ps2_cdvd_tray_cmd(s);
        break;
    case 0x08:
        ps2_cdvd_read_rtc(s);
        break;
    case 0x09:
        ps2_cdvd_write_rtc(s);
        break;
    case 0x0a:
    case 0x0b:
        ps2_cdvd_nvm_cmd(s, cmd == 0x0b);
        break;
    case 0x0f:
        ps2_cdvd_result(s, 1);
        qemu_system_shutdown_request(SHUTDOWN_CAUSE_GUEST_SHUTDOWN);
        break;
    case 0x12:
        ps2_cdvd_read_ilink_id(s);
        break;
    case 0x13:
        ps2_cdvd_result(s, 1);
        if (s->sparam_len < 9) {
            qemu_log_mask(LOG_GUEST_ERROR, "%s: iLink ID write needs 9 "
                          "parameters, got %u\n", __func__, s->sparam_len);
            s->result[0] = 0x80;
            break;
        }
        ps2_cdvd_nvm_write(s, &s->sparam[1], s->layout->ilink_id, 8);
        break;
    case 0x17:
        /* Offset is bounds-checked inside ps2_cdvd_nvm_read() (PCSX2). */
        if (s->sparam_len < 1) {
            qemu_log_mask(LOG_GUEST_ERROR, "%s: model read needs 1 "
                          "parameter\n", __func__);
            ps2_cdvd_result(s, 1);
            s->result[0] = 0x80;
            break;
        }
        ps2_cdvd_result(s, 9);
        ps2_cdvd_nvm_read(s, &s->result[1], s->layout->model + s->sparam[0], 8);
        break;
    case 0x18:
        /* Offset is bounds-checked inside ps2_cdvd_nvm_write() (PCSX2). */
        ps2_cdvd_result(s, 1);
        if (s->sparam_len < 9) {
            qemu_log_mask(LOG_GUEST_ERROR, "%s: model write needs 9 "
                          "parameters, got %u\n", __func__, s->sparam_len);
            s->result[0] = 0x80;
            break;
        }
        ps2_cdvd_nvm_write(s, &s->sparam[1],
                           s->layout->model + s->sparam[0], 8);
        break;
    case 0x40 ... 0x43:
        ps2_cdvd_config_cmd(s, cmd);
        break;
    default:
        for (int i = 0; i < ARRAY_SIZE(ps2_cdvd_fixed_replies); i++) {
            const PS2CDVDFixedReply *r = &ps2_cdvd_fixed_replies[i];

            if (r->cmd == cmd) {
                ps2_cdvd_result(s, r->len);
                memcpy(s->result, r->data, MIN(r->len, sizeof(r->data)));
                goto done;
            }
        }
        qemu_log_mask(LOG_UNIMP, "%s: unimplemented S-command 0x%02x\n",
                      __func__, cmd);
        ps2_cdvd_result(s, 1);
        s->result[0] = 0x80;
        break;
    }
done:
    trace_ps2_cdvd_scmd(cmd, s->sparam_len, s->result_len);
    s->sparam_len = 0;
    memset(s->sparam, 0, sizeof(s->sparam));
}

static void ps2_cdvd_push(uint8_t *fifo, uint32_t *len, uint8_t value)
{
    if (*len >= PS2_CDVD_FIFO_SIZE) {
        qemu_log_mask(LOG_GUEST_ERROR, "ps2_cdvd: parameter overflow\n");
        *len = 0;
    }
    fifo[(*len)++] = value;
}

static uint64_t ps2_cdvd_ncmd_pre_write(RegisterInfo *reg, uint64_t val)
{
    PS2CDVDState *s = PS2_CDVD(reg->opaque);

    ps2_cdvd_ncmd(s, val);
    return s->regs[R_NCMD];
}

static uint64_t ps2_cdvd_nparam_pre_write(RegisterInfo *reg, uint64_t val)
{
    PS2CDVDState *s = PS2_CDVD(reg->opaque);

    /* N-command parameters are only counted while no disc is modelled. */
    if (s->nparam_len >= PS2_CDVD_FIFO_SIZE) {
        qemu_log_mask(LOG_GUEST_ERROR, "ps2_cdvd: parameter overflow\n");
        s->nparam_len = 0;
    }
    s->nparam_len++;
    return s->regs[R_NREADY];
}

static uint64_t ps2_cdvd_error_post_read(RegisterInfo *reg, uint64_t val)
{
    PS2CDVDState *s = PS2_CDVD(reg->opaque);
    uint8_t value = s->error;

    s->error = 0;
    return value;
}

static uint64_t ps2_cdvd_scmd_pre_write(RegisterInfo *reg, uint64_t val)
{
    PS2CDVDState *s = PS2_CDVD(reg->opaque);

    ps2_cdvd_scmd(s, val);
    return s->regs[R_SCMD];
}

static uint64_t ps2_cdvd_sready_post_read(RegisterInfo *reg, uint64_t val)
{
    PS2CDVDState *s = PS2_CDVD(reg->opaque);

    return s->result_pos < s->result_len ? 0 : PS2_CDVD_SREADY_EMPTY;
}

static uint64_t ps2_cdvd_sparam_pre_write(RegisterInfo *reg, uint64_t val)
{
    PS2CDVDState *s = PS2_CDVD(reg->opaque);

    ps2_cdvd_push(s->sparam, &s->sparam_len, val);
    return 0;
}

static uint64_t ps2_cdvd_sdata_post_read(RegisterInfo *reg, uint64_t val)
{
    PS2CDVDState *s = PS2_CDVD(reg->opaque);

    return s->result_pos < s->result_len ? s->result[s->result_pos++] : 0;
}

static uint64_t ps2_cdvd_unimp_read(RegisterInfo *reg, uint64_t val)
{
    qemu_log_mask(LOG_UNIMP, "%s: unimplemented register 0x%02" HWADDR_PRIx
                  "\n", __func__, reg->access->addr);
    return 0xff;
}

static uint64_t ps2_cdvd_unimp_write(RegisterInfo *reg, uint64_t val)
{
    qemu_log_mask(LOG_UNIMP, "%s: unimplemented register 0x%02" HWADDR_PRIx
                  "\n", __func__, reg->access->addr);
    return val;
}

#define CDVD_RO_ZERO(off) \
    { .name = "ZERO_" #off, .addr = (off), .ro = UINT8_MAX, \
      .pre_write = ps2_cdvd_unimp_write }

#define CDVD_WO_IGNORE(off) \
    { .name = "IGN_" #off, .addr = (off), .ro = UINT8_MAX, \
      .post_read = ps2_cdvd_unimp_read }

static const RegisterAccessInfo ps2_cdvd_regs_info[] = {
    {
        .name = "NCMD",
        .addr = A_NCMD,
        .pre_write = ps2_cdvd_ncmd_pre_write,
    }, {
        .name = "NREADY",
        .addr = A_NREADY,
        .pre_write = ps2_cdvd_nparam_pre_write,
    }, {
        .name = "HOWTO",
        .addr = A_HOWTO,
        .post_read = ps2_cdvd_error_post_read,
    }, {
        .name = "BREAK",
        .addr = A_BREAK,
        .ro = UINT8_MAX,
    }, {
        .name = "INTR_STAT",
        .addr = A_INTR_STAT,
        .w1c = UINT8_MAX,
    },
    CDVD_WO_IGNORE(0x09),
    {
        .name = "STATUS",
        .addr = A_STATUS,
        .ro = UINT8_MAX,
    }, {
        .name = "STICKY",
        .addr = A_STICKY,
        .ro = UINT8_MAX,
        .pre_write = ps2_cdvd_unimp_write,
    },
    CDVD_RO_ZERO(0x0c),
    {
        .name = "POS_SEC",
        .addr = A_POS_SEC,
        /* Seconds of the current position, the MSF of sector 0 */
        .reset = 0x02,
        .ro = UINT8_MAX,
        .pre_write = ps2_cdvd_unimp_write,
    },
    CDVD_RO_ZERO(0x0e),
    {
        .name = "TYPE",
        .addr = A_TYPE,
        .ro = UINT8_MAX,
    },
    CDVD_RO_ZERO(0x13),
    CDVD_WO_IGNORE(0x14),
    CDVD_RO_ZERO(0x15),
    {
        .name = "SCMD",
        .addr = A_SCMD,
        .pre_write = ps2_cdvd_scmd_pre_write,
    }, {
        .name = "SREADY",
        .addr = A_SREADY,
        .post_read = ps2_cdvd_sready_post_read,
        .pre_write = ps2_cdvd_sparam_pre_write,
    }, {
        .name = "SDATA",
        .addr = A_SDATA,
        .ro = UINT8_MAX,
        .post_read = ps2_cdvd_sdata_post_read,
    },
    /* Disc keys, all 0 without a disc */
    CDVD_RO_ZERO(0x20), CDVD_RO_ZERO(0x21), CDVD_RO_ZERO(0x22),
    CDVD_RO_ZERO(0x23), CDVD_RO_ZERO(0x24),
    CDVD_RO_ZERO(0x28), CDVD_RO_ZERO(0x29), CDVD_RO_ZERO(0x2a),
    CDVD_RO_ZERO(0x2b), CDVD_RO_ZERO(0x2c),
    CDVD_RO_ZERO(0x30), CDVD_RO_ZERO(0x31), CDVD_RO_ZERO(0x32),
    CDVD_RO_ZERO(0x33), CDVD_RO_ZERO(0x34),
    CDVD_RO_ZERO(0x38), CDVD_RO_ZERO(0x39),
    {
        .name = "DEC_SET",
        .addr = A_DEC_SET,
    },
};

static uint64_t ps2_cdvd_read(void *opaque, hwaddr addr, unsigned int size)
{
    RegisterInfoArray *reg_array = opaque;
    PS2CDVDState *s = PS2_CDVD(reg_array->r[0]->opaque);
    RegisterInfo *reg;
    uint8_t value;

    if (size != 1) {
        qemu_log_mask(LOG_GUEST_ERROR, "%s: %u-byte read of register 0x%02"
                      HWADDR_PRIx "\n", __func__, size, addr);
        return 0;
    }
    reg = &s->regs_info[addr];
    if (!reg->access) {
        qemu_log_mask(LOG_UNIMP, "%s: unimplemented register 0x%02" HWADDR_PRIx
                      "\n", __func__, addr);
        value = 0xff;
    } else {
        value = register_read(reg, UINT8_MAX,
                              reg_array->prefix, reg_array->debug);
    }
    trace_ps2_cdvd_read(addr, value);
    return value;
}

static void ps2_cdvd_write(void *opaque, hwaddr addr, uint64_t value,
                           unsigned int size)
{
    RegisterInfoArray *reg_array = opaque;
    PS2CDVDState *s = PS2_CDVD(reg_array->r[0]->opaque);
    RegisterInfo *reg;

    if (size != 1) {
        qemu_log_mask(LOG_GUEST_ERROR, "%s: %u-byte write of register 0x%02"
                      HWADDR_PRIx " ignored\n", __func__, size, addr);
        return;
    }
    trace_ps2_cdvd_write(addr, value);
    reg = &s->regs_info[addr];
    if (!reg->access) {
        qemu_log_mask(LOG_UNIMP, "%s: unimplemented register 0x%02" HWADDR_PRIx
                      "\n", __func__, addr);
        return;
    }
    register_write(reg, value, UINT8_MAX, reg_array->prefix, reg_array->debug);
}

/*
 * Allow 1..4 byte accesses into read/write so wider accesses are ignored
 * intact instead of being split into multiple byte accesses by memory.c.
 */
static const MemoryRegionOps ps2_cdvd_ops = {
    .read = ps2_cdvd_read,
    .write = ps2_cdvd_write,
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

static void ps2_cdvd_reset_hold(Object *obj, ResetType type)
{
    PS2CDVDState *s = PS2_CDVD(obj);

    for (int i = 0; i < PS2_CDVD_R_MAX; i++) {
        register_reset(&s->regs_info[i]);
    }
    s->error = 0;
    s->nparam_len = 0;
    s->sparam_len = 0;
    memset(s->sparam, 0, sizeof(s->sparam));
    s->result_len = 0;
    s->result_pos = 0;
    s->config_write = 0;
    s->config_area = 0;
    s->config_blocks = 0;
    s->config_index = 0;
    ps2_cdvd_set_status(s, PS2_CDVD_STATUS_TRAY);
    ps2_cdvd_close_tray(s);
}

static void ps2_cdvd_init(Object *obj)
{
    PS2CDVDState *s = PS2_CDVD(obj);
    RegisterInfoArray *reg_array;

    reg_array = register_init_block8(DEVICE(obj), ps2_cdvd_regs_info,
                                     ARRAY_SIZE(ps2_cdvd_regs_info),
                                     s->regs_info, s->regs, &ps2_cdvd_ops,
                                     false, PS2_CDVD_SIZE);
    sysbus_init_mmio(SYS_BUS_DEVICE(obj), &reg_array->mem);
    sysbus_init_irq(SYS_BUS_DEVICE(obj), &s->irq);
}

/* The PS2 language settings that a new NVM gets for a BIOS region */
static void ps2_cdvd_default_language(uint8_t *config, char region)
{
    switch (region) {
    case 'T':
    case 'X':
    case 'P':
        return;
    case 'A':
    case 'E':
    case 'H':
        config[0] = 0x30;
        config[1] = 0x21;
        config[15] = 0x41;
        break;
    case 'C':
        config[0] = 0x30;
        config[1] = 0x2b;
        config[15] = 0x4b;
        break;
    default:
        config[0] = 0x20;
        config[1] = 0x20;
        config[15] = 0x30;
        break;
    }
    config[5] = 0x70;
}

static void ps2_cdvd_default_nvm(PS2CDVDState *s, bool v170, char region)
{
    const PS2CDVDNVMLayout *l = s->layout;

    memcpy(&s->nvm[l->ilink_id], ps2_cdvd_ilink_id, sizeof(ps2_cdvd_ilink_id));
    if (v170) {
        /* The checksum of the iLink ID */
        s->nvm[l->ilink_id + 9] = 0x18;
    }
    ps2_cdvd_default_language(&s->nvm[l->config[1] + 16], region);
    if (s->machine_name) {
        strpadcpy((char *)&s->nvm[l->model], 16, s->machine_name, 0);
    }
}

static bool ps2_cdvd_load(const char *file, void *buf, size_t size,
                          Error **errp)
{
    struct stat st;
    size_t got = 0;
    int fd;

    fd = qemu_open_old(file, O_RDONLY | O_BINARY);
    if (fd < 0) {
        error_setg_errno(errp, errno, "could not read '%s'", file);
        return false;
    }
    if (fstat(fd, &st) < 0) {
        error_setg_errno(errp, errno, "could not stat '%s'", file);
        close(fd);
        return false;
    }
    if (!S_ISREG(st.st_mode)) {
        error_setg(errp, "'%s' is not a regular file", file);
        close(fd);
        return false;
    }
    if (st.st_size != size) {
        error_setg(errp, "'%s' has %" PRId64 " bytes instead of %zu", file,
                   (int64_t)st.st_size, size);
        close(fd);
        return false;
    }
    while (got < size) {
        ssize_t n = read(fd, (uint8_t *)buf + got, size - got);

        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            error_setg_errno(errp, errno, "could not read '%s'", file);
            close(fd);
            return false;
        }
        if (n == 0) {
            error_setg(errp, "'%s' has %zu bytes instead of %zu", file,
                       got, size);
            close(fd);
            return false;
        }
        got += n;
    }
    close(fd);
    return true;
}

static void ps2_cdvd_realize(DeviceState *dev, Error **errp)
{
    PS2CDVDState *s = PS2_CDVD(dev);
    unsigned int version = 0;
    char region = 'J';
    uint8_t mec[4];

    if (s->romver) {
        const char *r = s->romver;

        if (strlen(r) < 5 || !qemu_isdigit(r[0]) || !qemu_isdigit(r[1]) ||
            !qemu_isdigit(r[2]) || !qemu_isdigit(r[3])) {
            error_setg(errp, "romver '%s' does not start with a version "
                       "and a region, as in 0160AC", r);
            return;
        }
        version = ((r[0] - '0') * 10 + r[1] - '0') << 8 |
                  ((r[2] - '0') * 10 + r[3] - '0');
        region = r[4];
    }
    s->layout = &ps2_cdvd_nvm_layout[version >= PS2_CDVD_NVM_V170];
    if (s->nvm_file) {
        if (!ps2_cdvd_load(s->nvm_file, s->nvm, sizeof(s->nvm), errp)) {
            return;
        }
    } else {
        ps2_cdvd_default_nvm(s, version >= PS2_CDVD_NVM_V170, region);
    }
    s->mecha_version = PS2_CDVD_MECHA_VERSION;
    if (s->mec_file) {
        if (!ps2_cdvd_load(s->mec_file, mec, sizeof(mec), errp)) {
            return;
        }
        s->mecha_version = ldl_le_p(mec);
    }
}

static const Property ps2_cdvd_properties[] = {
    DEFINE_PROP_STRING("nvm", PS2CDVDState, nvm_file),
    DEFINE_PROP_STRING("mec", PS2CDVDState, mec_file),
    DEFINE_PROP_STRING("romver", PS2CDVDState, romver),
    DEFINE_PROP_STRING("machine-name", PS2CDVDState, machine_name),
};

static bool ps2_cdvd_fifo_valid(void *opaque, int version_id)
{
    PS2CDVDState *s = opaque;

    return s->nparam_len <= PS2_CDVD_FIFO_SIZE &&
           s->sparam_len <= PS2_CDVD_FIFO_SIZE &&
           s->result_len <= PS2_CDVD_FIFO_SIZE &&
           s->result_pos <= s->result_len &&
           s->rtc_offset <= INT64_MAX - PS2_CDVD_JST_OFFSET &&
           s->rtc_offset >= INT64_MIN + PS2_CDVD_JST_OFFSET;
}

static const VMStateDescription vmstate_ps2_cdvd = {
    .name = TYPE_PS2_CDVD,
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(mecha_version, PS2CDVDState),
        VMSTATE_UINT8_ARRAY(regs, PS2CDVDState, PS2_CDVD_R_MAX),
        VMSTATE_UINT8(error, PS2CDVDState),
        VMSTATE_UINT32(nparam_len, PS2CDVDState),
        VMSTATE_UINT8_ARRAY(sparam, PS2CDVDState, PS2_CDVD_FIFO_SIZE),
        VMSTATE_UINT32(sparam_len, PS2CDVDState),
        VMSTATE_UINT8_ARRAY(result, PS2CDVDState, PS2_CDVD_FIFO_SIZE),
        VMSTATE_UINT32(result_len, PS2CDVDState),
        VMSTATE_UINT32(result_pos, PS2CDVDState),
        VMSTATE_UINT8(config_write, PS2CDVDState),
        VMSTATE_UINT8(config_area, PS2CDVDState),
        VMSTATE_UINT8(config_blocks, PS2CDVDState),
        VMSTATE_UINT8(config_index, PS2CDVDState),
        VMSTATE_INT64(rtc_offset, PS2CDVDState),
        VMSTATE_UINT8_ARRAY(nvm, PS2CDVDState, PS2_CDVD_NVM_SIZE),
        VMSTATE_VALIDATE("fifos in range", ps2_cdvd_fifo_valid),
        VMSTATE_END_OF_LIST()
    },
};

static void ps2_cdvd_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    ResettableClass *rc = RESETTABLE_CLASS(klass);

    dc->desc = "Sony PlayStation 2 CD/DVD drive controller (MechaCon)";
    rc->phases.hold = ps2_cdvd_reset_hold;
    dc->realize = ps2_cdvd_realize;
    dc->vmsd = &vmstate_ps2_cdvd;
    device_class_set_props(dc, ps2_cdvd_properties);
}

static const TypeInfo ps2_cdvd_types[] = {
    {
        .name = TYPE_PS2_CDVD,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(PS2CDVDState),
        .instance_init = ps2_cdvd_init,
        .class_init = ps2_cdvd_class_init,
    },
};

DEFINE_TYPES(ps2_cdvd_types);
