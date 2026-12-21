/*
 * Sony PlayStation 2 lite BIOS SIF: DMA to the EE, commands and RPC servers
 *
 * Copyright (c) 2026 Process Mission
 * Copyright (c) 2026 Mig Yang <temashking@foxmail.com>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "iop.h"

#define SIF_TAGS            32
#define SIF_PACKETS         (SIF_TAGS / 2)
#define SIF_PACKET_MAX      112
#define SIF_HANDLERS        32
#define SIF_SREGS           32
#define SIF_REPLY_LIMITS    4
#define RPC_PACKET_SIZE     64
#define RESET_SPIN_MAX      1000000

/* The flags of the IOP and EE parts of a SIF0 tag */
#define SIF_TAG_ERT         0x80000000
#define SIF_TAG_CNT         0x10000000
#define SIF_TAG_INT_O       0x80000000
#define SIF_CHCR_SIF0       0x01000701
#define SIF_CHCR_SIF1       0x41000300
#define SIF_BCR_BLOCK       0x20

#define SIF_DMA_INT_O       0x4

/* Writing bit 1 of ICFG interrupts the EE. */
#define ICFG                0xbf801450
#define ICFG_SBUS_IRQ       0x2

/* A transfer from IOP memory to EE memory */
struct sif_xfer {
    const void *src;
    void *dest;
    u32 size;
    u32 attr;
};

/* The IOP address and the word count, then the EE tag */
struct sif_tag {
    u32 data;
    u32 words;
    u32 count;
    u32 addr;
};

struct sif_buf {
    struct sif_tag tags[SIF_TAGS];
    u32 packets[SIF_PACKETS][SIF_PACKET_MAX / 4];
    int ntags;
    int npackets;
    u32 last_id;
} __attribute__((aligned(16)));

struct cmd_handler {
    SifCmdHandler_t func;
    void *harg;
};

struct reply_limit {
    SifRpcServerData_t *sd;
    u32 max_rsize;
};

static struct sif_buf sif_bufs[2];
static struct sif_buf *sif_cur = &sif_bufs[0];
static u32 cmdbuf[SIF_PACKET_MAX / 4] __attribute__((aligned(16)));
static u32 eebuf;
static u32 sregs[SIF_SREGS];
static struct cmd_handler sys_handlers[SIF_HANDLERS];
static struct cmd_handler usr_handlers[SIF_HANDLERS];
static struct reply_limit reply_limits[SIF_REPLY_LIMITS];
static SifRpcDataQueue_t *rpc_queues;
/*
 * DMA ids: the last one queued, the last one of the buffer in flight and
 * the last one of the buffer before it.
 */
static u32 dma_id, dma_started, dma_done;

/* sifman */

static int sif0_busy(void)
{
    return readl(DMA_SIF0 + DMA_CHCR) & DMA_CHCR_START;
}

/* Send the buffer that has been filled, and fill the other one. */
static void sif0_start(void)
{
    writel(0, DMA_SIF0 + DMA_CHCR);
    dma_done = dma_started;
    dma_started = sif_cur->last_id;
    writel((u32)sif_cur->tags, DMA_SIF0 + DMA_TADR);
    writel((readl(DMA_SIF0 + DMA_BCR) & 0xffff0000) | SIF_BCR_BLOCK,
           DMA_SIF0 + DMA_BCR);
    sif_cur = sif_cur == &sif_bufs[0] ? &sif_bufs[1] : &sif_bufs[0];
    sif_cur->ntags = 0;
    sif_cur->npackets = 0;
    writel(SIF_CHCR_SIF0, DMA_SIF0 + DMA_CHCR);
}

static int sif0_intr(void *arg)
{
    (void)arg;
    if (!sif0_busy() && sif_cur->ntags) {
        sif0_start();
    }
    return 1;
}

/*
 * Queue transfers, the last of which is a packet that is copied, with
 * interrupts disabled; the DMA id, or zero if there is no room.
 */
static u32 sif_set_dma(const struct sif_xfer *x, int n)
{
    struct sif_buf *b = sif_cur;
    struct sif_tag *t;
    u32 *pkt, words;

    if (n <= 0 || x[n - 1].size > SIF_PACKET_MAX ||
        b->ntags + n > SIF_TAGS || b->npackets == SIF_PACKETS) {
        return 0;
    }
    pkt = b->packets[b->npackets++];
    memcpy(pkt, x[n - 1].src, x[n - 1].size);
    if (b->ntags) {
        b->tags[b->ntags - 1].data &= ~SIF_TAG_ERT;
    }
    for (int i = 0; i < n; i++) {
        t = &b->tags[b->ntags++];
        words = (x[i].size + 3) >> 2;
        t->data = ((u32)(i == n - 1 ? pkt : x[i].src) & 0xffffff) |
                  (i == n - 1 ? SIF_TAG_ERT : 0);
        t->words = words;
        t->count = ((words + 3) >> 2) | SIF_TAG_CNT |
                   (x[i].attr & SIF_DMA_INT_O ? SIF_TAG_INT_O : 0);
        t->addr = (u32)x[i].dest & 0x1fffffff;
    }
    dma_id = dma_id + 1 ? dma_id + 1 : 1;
    b->last_id = dma_id;
    if (!sif0_busy()) {
        sif0_start();
    }
    return dma_id;
}

/* 0 while queued, 1 while in flight, otherwise -1 */
int sceSifDmaStat(u32 id)
{
    int state, ret = -1;

    CpuSuspendIntr(&state);
    if ((s32)(id - dma_started) > 0 && (s32)(id - dma_id) <= 0) {
        ret = 0;
    } else if (sif0_busy() && (s32)(id - dma_done) > 0 &&
               (s32)(id - dma_started) <= 0) {
        ret = 1;
    }
    CpuResumeIntr(state);
    return ret;
}

u32 sceSifSetSMFlag(u32 value)
{
    writel(value, SIF_SMFLAG);
    return readl(SIF_SMFLAG);
}

void sceSifIntrMain(void)
{
    u32 v = readl(ICFG);

    writel(v | ICFG_SBUS_IRQ, ICFG);
    writel(v & ~ICFG_SBUS_IRQ, ICFG);
}

/* sifcmd */

static u32 send_cmd(int cid, void *packet, int packet_size, void *src_extra,
                    void *dest_extra, int size_extra)
{
    SifCmdHeader_t *h = packet;
    struct sif_xfer x[2];
    int n = 0;

    if (packet_size < 16 || packet_size > SIF_PACKET_MAX || !eebuf ||
        (size_extra > 0 && !src_extra)) {
        return 0;
    }
    h->psize = packet_size;
    h->dsize = size_extra > 0 ? size_extra : 0;
    h->dest = size_extra > 0 ? (u32)dest_extra : 0;
    h->cid = cid;
    if (size_extra > 0) {
        x[n].src = src_extra;
        x[n].dest = dest_extra;
        x[n].size = size_extra;
        x[n].attr = 0;
        n++;
    }
    x[n].src = packet;
    x[n].dest = (void *)eebuf;
    x[n].size = packet_size;
    x[n].attr = SIF_DMA_INT_O;
    return sif_set_dma(x, n + 1);
}

u32 sceSifSendCmd(int cid, void *packet, int packet_size, void *src_extra,
                  void *dest_extra, int size_extra)
{
    int state;
    u32 ret;

    CpuSuspendIntr(&state);
    ret = send_cmd(cid, packet, packet_size, src_extra, dest_extra,
                   size_extra);
    CpuResumeIntr(state);
    return ret;
}

u32 isceSifSendCmd(int cid, void *packet, int packet_size, void *src_extra,
                   void *dest_extra, int size_extra)
{
    return send_cmd(cid, packet, packet_size, src_extra, dest_extra,
                    size_extra);
}

void sceSifAddCmdHandler(int cid, SifCmdHandler_t handler, void *harg)
{
    struct cmd_handler *h = cid & SIF_CMD_SYS ? sys_handlers : usr_handlers;
    u32 i = cid & ~SIF_CMD_SYS;
    int state;

    if (i < SIF_HANDLERS) {
        CpuSuspendIntr(&state);
        h[i].func = handler;
        h[i].harg = harg;
        CpuResumeIntr(state);
    }
}

/* The EE writes to the command buffer once DMA has been armed again. */
static void sif1_arm(void)
{
    writel(0, DMA_SIF1 + DMA_CHCR);
    writel((readl(DMA_SIF1 + DMA_BCR) & 0xffff0000) | SIF_BCR_BLOCK,
           DMA_SIF1 + DMA_BCR);
    writel(SIF_CHCR_SIF1, DMA_SIF1 + DMA_CHCR);
}

static int sif1_intr(void *arg)
{
    u32 pkt[SIF_PACKET_MAX / 4] = { 0 };
    struct cmd_handler *c;
    u32 psize = cmdbuf[0] & 0xff, i;

    (void)arg;
    if (psize < sizeof(SifCmdHeader_t)) {
        cmdbuf[0] &= ~0xff;
        sif1_arm();
        return 1;
    }
    if (psize > SIF_PACKET_MAX) {
        psize = SIF_PACKET_MAX;
    }
    memcpy(pkt, cmdbuf, (psize + 3) & ~3);
    ((SifCmdHeader_t *)pkt)->psize = psize;
    cmdbuf[0] &= ~0xff;
    sif1_arm();

    /* The command id follows the sizes and the address of the data. */
    c = pkt[2] & SIF_CMD_SYS ? sys_handlers : usr_handlers;
    i = pkt[2] & ~SIF_CMD_SYS;
    if (i < SIF_HANDLERS && c[i].func) {
        c[i].func(pkt, c[i].harg);
    }
    return 1;
}

static void change_saddr(void *data, void *harg)
{
    const SifCmdHeader_t *h = data;

    if (h->psize >= 20) {
        eebuf = ((u32 *)data)[4];
    }
}

static void write_sreg(void *data, void *harg)
{
    const SifCmdHeader_t *h = data;
    u32 *p = data;

    if (h->psize >= 24 && p[4] < SIF_SREGS) {
        sregs[p[4]] = p[5];
    }
}

static void init_cmd(void *data, void *harg)
{
    const SifCmdHeader_t *h = data;
    u32 *p = data;
    u32 sreg[6] = { 0, 0, 0, 0, 0, 1 };

    if (!p[3]) {
        if (h->psize >= 20) {
            eebuf = p[4];
        }
    } else {
        /* The RPC services are up: set software register 0 of the EE. */
        isceSifSendCmd(SIF_CMD_WRITE_SREG, sreg, sizeof(sreg), NULL, NULL, 0);
    }
}

/*
 * Nothing may come in or still go out while the kernel starts again.
 * The EE is expected to drain SIF0 before issuing RESET_CMD; bound the
 * wait so a misbehaving EE cannot hang the IOP in interrupt context.
 */
static void reset_cmd(void *data, void *harg)
{
    writel(0, DMA_SIF1 + DMA_CHCR);
    for (u32 spin = 0; spin < RESET_SPIN_MAX && sif0_busy(); spin++) {
    }
    writel(0, DMA_SIF0 + DMA_CHCR);
    kernel_reboot();
}

/* sifrpc */

void sif_set_reply_limit(SifRpcServerData_t *sd, u32 max_rsize)
{
    int state;

    CpuSuspendIntr(&state);
    for (int i = 0; i < SIF_REPLY_LIMITS; i++) {
        if (!reply_limits[i].sd || reply_limits[i].sd == sd) {
            reply_limits[i].sd = sd;
            reply_limits[i].max_rsize = max_rsize;
            break;
        }
    }
    CpuResumeIntr(state);
}

static u32 sif_reply_limit(SifRpcServerData_t *sd)
{
    for (int i = 0; i < SIF_REPLY_LIMITS; i++) {
        if (reply_limits[i].sd == sd) {
            return reply_limits[i].max_rsize;
        }
    }
    return 0;
}

static SifRpcServerData_t *find_server(int sid, SifRpcServerData_t *sd)
{
    SifRpcServerData_t *s;

    for (SifRpcDataQueue_t *q = rpc_queues; q; q = q->next) {
        for (s = q->link; s; s = s->link) {
            if (sd ? s == sd : s->sid == sid) {
                return s;
            }
        }
    }
    return NULL;
}

static void rpc_bind(void *data, void *harg)
{
    const SifCmdHeader_t *h = data;
    u32 *p = data;
    u32 rend[RPC_PACKET_SIZE / 4] = { 0 };
    SifRpcServerData_t *sd;

    if (h->psize < 36) {
        return;
    }
    sd = find_server(p[8], NULL);
    rend[5] = p[5];
    rend[7] = p[7];
    rend[8] = SIF_CMD_RPC_BIND;
    rend[9] = (u32)sd;
    rend[10] = sd ? (u32)sd->buf : 0;
    isceSifSendCmd(SIF_CMD_RPC_END, rend, sizeof(rend), NULL, NULL, 0);
}

static void rpc_call(void *data, void *harg)
{
    const SifCmdHeader_t *h = data;
    u32 *p = data;
    SifRpcServerData_t *sd;
    SifRpcDataQueue_t *q;

    if (h->psize < 56) {
        return;
    }
    sd = (SifRpcServerData_t *)p[13];
    if (!sd || !find_server(0, sd)) {
        return;
    }
    /* A server takes one call at a time: a second one gets no answer. */
    q = sd->base;
    for (SifRpcServerData_t *s = q->start; s; s = s->next) {
        if (s == sd) {
            return;
        }
    }
    sd->next = NULL;
    if (q->start) {
        q->end->next = sd;
    } else {
        q->start = sd;
    }
    q->end = sd;
    sd->pkt_addr = (void *)p[5];
    sd->client = (void *)p[7];
    sd->rpc_number = p[8];
    sd->size = p[9];
    sd->recvbuf = (void *)p[10];
    sd->rsize = p[11];
    sd->rmode = p[12];
    sd->rid = p[4];
    if (q->thread_id >= 0 && !q->active) {
        iWakeupThread(q->thread_id);
    }
}

void sceSifSetRpcQueue(SifRpcDataQueue_t *qd, int thread_id)
{
    SifRpcDataQueue_t **p;
    int state;

    CpuSuspendIntr(&state);
    qd->thread_id = thread_id;
    qd->active = 0;
    qd->link = NULL;
    qd->start = NULL;
    qd->end = NULL;
    qd->next = NULL;
    for (p = &rpc_queues; *p; p = &(*p)->next) {
    }
    *p = qd;
    CpuResumeIntr(state);
}

void sceSifRegisterRpc(SifRpcServerData_t *sd, int sid, SifRpcFunc_t func,
                       void *buf, SifRpcFunc_t cfunc, void *cbuf,
                       SifRpcDataQueue_t *qd)
{
    SifRpcServerData_t **p;
    int state;

    CpuSuspendIntr(&state);
    sd->sid = sid;
    sd->func = func;
    sd->buf = buf;
    sd->next = NULL;
    sd->link = NULL;
    sd->cfunc = cfunc;
    sd->cbuf = cbuf;
    sd->base = qd;
    for (p = &qd->link; *p; p = &(*p)->link) {
    }
    *p = sd;
    CpuResumeIntr(state);
}

SifRpcServerData_t *sceSifRemoveRpc(SifRpcServerData_t *sd,
                                    SifRpcDataQueue_t *qd)
{
    SifRpcServerData_t **p;
    SifRpcServerData_t *ret = NULL;
    int state;

    CpuSuspendIntr(&state);
    for (p = &qd->link; *p; p = &(*p)->link) {
        if (*p == sd) {
            *p = sd->link;
            ret = sd;
            break;
        }
    }
    CpuResumeIntr(state);
    return ret;
}

SifRpcDataQueue_t *sceSifRemoveRpcQueue(SifRpcDataQueue_t *qd)
{
    SifRpcDataQueue_t **p;
    SifRpcDataQueue_t *ret = NULL;
    int state;

    CpuSuspendIntr(&state);
    for (p = &rpc_queues; *p; p = &(*p)->next) {
        if (*p == qd) {
            *p = qd->next;
            ret = qd;
            break;
        }
    }
    CpuResumeIntr(state);
    return ret;
}

SifRpcServerData_t *sceSifGetNextRequest(SifRpcDataQueue_t *qd)
{
    SifRpcServerData_t *sd;
    int state;

    CpuSuspendIntr(&state);
    sd = qd->start;
    qd->active = sd != NULL;
    if (sd) {
        qd->start = sd->next;
    }
    CpuResumeIntr(state);
    return sd;
}

void sceSifExecRequest(SifRpcServerData_t *sd)
{
    u32 rend[RPC_PACKET_SIZE / 4] = { 0 };
    struct sif_xfer x[2];
    void *rec;
    u32 rsize = 0, limit, ram_avail;
    int n = 0, state;
    u32 ret;

    rec = sd->func(sd->rpc_number, sd->buf, sd->size);
    if (rec && sd->rsize > 0) {
        rsize = (u32)sd->rsize;
        limit = sif_reply_limit(sd);
        if (limit && rsize > limit) {
            rsize = limit;
        }
        ram_avail = IOP_RAM_SIZE - ((u32)rec & (IOP_RAM_SIZE - 1));
        if (rsize > ram_avail) {
            rsize = ram_avail;
        }
    }
    rend[7] = (u32)sd->client;
    rend[8] = SIF_CMD_RPC_CALL;
    if (sd->rmode) {
        while (eebuf &&
               !sceSifSendCmd(SIF_CMD_RPC_END, rend, sizeof(rend), rec,
                              sd->recvbuf, rsize)) {
            kernel_yield();
        }
        return;
    }

    /* Without an end function, the reply goes to the packet of the call. */
    if (rsize > 0) {
        x[n].src = rec;
        x[n].dest = sd->recvbuf;
        x[n].size = rsize;
        x[n].attr = 0;
        n++;
    }
    x[n].src = rend;
    x[n].dest = sd->pkt_addr;
    x[n].size = sizeof(rend);
    x[n].attr = 0;
    for (;;) {
        CpuSuspendIntr(&state);
        ret = sif_set_dma(x, n + 1);
        CpuResumeIntr(state);
        if (ret) {
            break;
        }
        kernel_yield();
    }
}

void sceSifRpcLoop(SifRpcDataQueue_t *qd)
{
    SifRpcServerData_t *sd;

    for (;;) {
        sd = sceSifGetNextRequest(qd);
        if (sd) {
            sceSifExecRequest(sd);
        } else {
            SleepThread();
        }
    }
}

void sif_init(void)
{
    int state;

    writel(0, DMA_SIF0 + DMA_CHCR);
    writel(0, DMA_SIF1 + DMA_CHCR);
    writel(readl(DPCR2) | DPCR2_SIF, DPCR2);
    eebuf = 0;
    rpc_queues = NULL;
    memset(reply_limits, 0, sizeof(reply_limits));
    dma_id = 0;
    dma_started = 0;
    dma_done = 0;

    CpuSuspendIntr(&state);
    RegisterIntrHandler(IOP_IRQ_DMA_SIF0, 1, sif0_intr, NULL);
    EnableIntr(IOP_IRQ_DMA_SIF0);
    RegisterIntrHandler(IOP_IRQ_DMA_SIF1, 1, sif1_intr, NULL);
    EnableIntr(IOP_IRQ_DMA_SIF1);
    CpuResumeIntr(state);

    sceSifAddCmdHandler(SIF_CMD_CHANGE_SADDR, change_saddr, NULL);
    sceSifAddCmdHandler(SIF_CMD_WRITE_SREG, write_sreg, NULL);
    sceSifAddCmdHandler(SIF_CMD_INIT_CMD, init_cmd, NULL);
    sceSifAddCmdHandler(SIF_CMD_RESET_CMD, reset_cmd, NULL);
    sceSifAddCmdHandler(SIF_CMD_RPC_BIND, rpc_bind, NULL);
    sceSifAddCmdHandler(SIF_CMD_RPC_CALL, rpc_call, NULL);
}

/*
 * Wait for the EE to clear SIFINIT and CMDINIT from a prior boot (as the
 * IOP reset protocol requires), then arm SIF1 and advertise cmdbuf and
 * BOOTEND to the EE.
 */
void sif_boot(void)
{
    while (readl(SIF_SMFLAG) & (SIF_SIFINIT | SIF_CMDINIT)) {
    }
    sif1_arm();
    writel((u32)cmdbuf, SIF_SUBADDR);
    writel(SIF_SIFINIT | SIF_CMDINIT, SIF_SMFLAG);
    writel(SIF_BOOTEND, SIF_SMFLAG);
}
