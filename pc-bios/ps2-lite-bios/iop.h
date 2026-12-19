/*
 * Sony PlayStation 2 lite BIOS IOP kernel interfaces
 *
 * Copyright (c) 2026 Process Mission
 * Copyright (c) 2026 Mig Yang <temashking@foxmail.com>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef PS2_LITE_BIOS_IOP_H
#define PS2_LITE_BIOS_IOP_H

#include "lite-bios.h"

typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;
typedef int s32;
typedef unsigned int size_t;

#define NULL ((void *)0)
#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
#define offsetof(type, member) __builtin_offsetof(type, member)

/* IOP physical RAM size (2 MiB) */
#define IOP_RAM_SIZE        0x200000

/* Registers, and memory that DMA or the EE also writes */
static inline u8 readb(u32 addr)
{
    return *(volatile u8 *)addr; /* not cached in a register */
}

static inline u16 readw(u32 addr)
{
    return *(volatile u16 *)addr; /* not cached in a register */
}

static inline u32 readl(u32 addr)
{
    return *(volatile u32 *)addr; /* not cached in a register */
}

static inline void writeb(u8 value, u32 addr)
{
    *(volatile u8 *)addr = value; /* not cached in a register */
}

static inline void writew(u16 value, u32 addr)
{
    *(volatile u16 *)addr = value; /* not cached in a register */
}

static inline void writel(u32 value, u32 addr)
{
    *(volatile u32 *)addr = value; /* not cached in a register */
}

/* The kernel does not use $gp; a module may, from its threads and handlers. */
static inline u32 get_gp(void)
{
    u32 gp;

    __asm__ volatile("move %0, $gp" : "=r"(gp));
    return gp;
}

static inline void set_gp(u32 gp)
{
    __asm__ volatile("move $gp, %0" : : "r"(gp));
}

/* IOP interrupt controller */
#define I_STAT              0xbf801070
#define I_MASK              0xbf801074
#define I_CTRL              0xbf801078
#define IRQ_DMA             3

/* IOP DMA: the interrupt registers of both banks, and the SIF channels */
#define DICR                0xbf8010f4
#define DPCR2               0xbf801570
#define DICR2               0xbf801574
#define DICR_MASK_SHIFT     16
#define DICR_MASTER         0x00800000
#define DICR_FLAG_SHIFT     24
#define DICR_FLAGS          0x7f000000
#define DMA_MADR            0x0
#define DMA_BCR             0x4
#define DMA_CHCR            0x8
#define DMA_TADR            0xc
#define DMA_CHCR_START      0x01000000
#define DMA_SIF0            0xbf801520
#define DMA_SIF1            0xbf801530
#define DPCR2_SIF           0x00008800

/* SIF registers, as seen by the IOP */
#define SIF_MAINADDR        0xbd000000
#define SIF_SUBADDR         0xbd000010
#define SIF_MSFLAG          0xbd000020
#define SIF_SMFLAG          0xbd000030

/* The interrupt numbers: the lines, then DMA channels 0-6 and 7-12 */
#define IOP_IRQ_DMA(ch)     ((ch) < 7 ? 0x20 + (ch) : 0x21 + (ch))
#define IOP_IRQ_DMA_SIF0    IOP_IRQ_DMA(9)
#define IOP_IRQ_DMA_SIF1    IOP_IRQ_DMA(10)
#define IOP_IRQ_NUM         0x2e

/* Errors of the IOP kernel */
#define KE_OK                   0
#define KE_ERROR                (-1)
#define KE_ILLEGAL_CONTEXT      (-100)
#define KE_ILLEGAL_INTRCODE     (-101)
#define KE_CPUDI                (-102)
#define KE_INTRDISABLE          (-103)
#define KE_FOUND_HANDLER        (-104)
#define KE_NOTFOUND_HANDLER     (-105)
#define KE_LINKERR              (-200)
#define KE_ILLEGAL_OBJECT       (-201)
#define KE_NOFILE               (-203)
#define KE_LIBRARY_FOUND        (-212)
#define KE_LIBRARY_NOTFOUND     (-213)
#define KE_ILLEGAL_LIBRARY      (-214)
#define KE_NO_MEMORY            (-400)
#define KE_ILLEGAL_ATTR         (-401)
#define KE_ILLEGAL_ENTRY        (-402)
#define KE_ILLEGAL_PRIORITY     (-403)
#define KE_ILLEGAL_STACK_SIZE   (-404)
#define KE_ILLEGAL_THID         (-406)
#define KE_UNKNOWN_THID         (-407)
#define KE_UNKNOWN_SEMID        (-408)
#define KE_DORMANT              (-413)
#define KE_NOT_DORMANT          (-414)
#define KE_SEMA_ZERO            (-419)
#define KE_SEMA_OVF             (-420)
#define KE_WAIT_DELETE          (-425)

/* intrman */
int RegisterIntrHandler(int irq, int mode, int (*handler)(void *), void *arg);
int ReleaseIntrHandler(int irq);
int EnableIntr(int irq);
int DisableIntr(int irq, int *res);
int CpuSuspendIntr(int *state);
int CpuResumeIntr(int state);
int QueryIntrContext(void);

/* thbase */
typedef struct {
    u32 attr;
    u32 option;
    void (*thread)(void *arg);
    u32 stacksize;
    u32 priority;
} iop_thread_t;

#define IDLE_PRIORITY       127

typedef struct {
    u32 lo;
    u32 hi;
} iop_sys_clock_t;

int CreateThread(iop_thread_t *thparam);
int DeleteThread(int thid);
int StartThread(int thid, void *arg);
void ExitThread(void);
int GetThreadId(void);
int SleepThread(void);
int WakeupThread(int thid);
int iWakeupThread(int thid);
int SetAlarm(iop_sys_clock_t *clock, unsigned int (*handler)(void *),
             void *arg);
void USec2SysClock(u32 usec, iop_sys_clock_t *clock);

/* thsemap */
typedef struct {
    u32 attr;
    u32 option;
    int initial;
    int max;
} iop_sema_t;

int CreateSema(iop_sema_t *sema);
int DeleteSema(int semid);
int SignalSema(int semid);
int iSignalSema(int semid);
int WaitSema(int semid);
int PollSema(int semid);

/* The files of the ROM, and the kernel in IOP RAM */
struct romdir_entry {
    char name[10];
    u16 extinfo;
    u32 size;
};

extern const struct romdir_entry romdir[];
extern u8 _kernel_start[], _kernel_end[], _bss_start[], _bss_end[];
extern u8 _module_list[];

/* loadcore and the IRX linker */
struct irx_library {
    u32 magic;
    u32 zero;
    u16 version;
    u16 flags;
    char name[8];
    void *funcs[];
};

int RegisterLibraryEntries(struct irx_library *lib);
int ReleaseLibraryEntries(struct irx_library *lib);
void irx_init(void);
int irx_new_id(void);
s32 irx_load(const u8 *file, const char *path, const char *args,
             u32 arg_size, s32 *modres);

/* Memory of the IOP RAM above the kernel */
void *heap_alloc(u32 size);
int heap_free(void *ptr);

void *memcpy(void *dest, const void *src, size_t n);
void *memset(void *s, int c, size_t n);

/* sifcmd and sifrpc */
typedef struct {
    u32 psize:8;
    u32 dsize:24;
    u32 dest;
    u32 cid;
    u32 opt;
} SifCmdHeader_t;

#define SIF_CMD_SYS             0x80000000
#define SIF_CMD_CHANGE_SADDR    (SIF_CMD_SYS | 0x00)
#define SIF_CMD_WRITE_SREG      (SIF_CMD_SYS | 0x01)
#define SIF_CMD_INIT_CMD        (SIF_CMD_SYS | 0x02)
#define SIF_CMD_RESET_CMD       (SIF_CMD_SYS | 0x03)
#define SIF_CMD_RPC_END         (SIF_CMD_SYS | 0x08)
#define SIF_CMD_RPC_BIND        (SIF_CMD_SYS | 0x09)
#define SIF_CMD_RPC_CALL        (SIF_CMD_SYS | 0x0a)

typedef void (*SifCmdHandler_t)(void *data, void *harg);
typedef void *(*SifRpcFunc_t)(int fno, void *buf, int size);

typedef struct SifRpcServerData {
    int sid;
    SifRpcFunc_t func;
    void *buf;
    int size;
    SifRpcFunc_t cfunc;
    void *cbuf;
    int size2;
    void *client;
    void *pkt_addr;
    int rpc_number;
    void *recvbuf;
    int rsize;
    int rmode;
    int rid;
    struct SifRpcServerData *link;
    struct SifRpcServerData *next;
    struct SifRpcDataQueue *base;
} SifRpcServerData_t;

typedef struct SifRpcDataQueue {
    int thread_id;
    int active;
    struct SifRpcServerData *link;
    struct SifRpcServerData *start;
    struct SifRpcServerData *end;
    struct SifRpcDataQueue *next;
} SifRpcDataQueue_t;

void sif_init(void);
void sif_boot(void);
void sif_set_reply_limit(SifRpcServerData_t *sd, u32 max_rsize);
int sceSifDmaStat(u32 id);
u32 sceSifSetSMFlag(u32 value);
void sceSifIntrMain(void);
void sceSifAddCmdHandler(int cid, SifCmdHandler_t handler, void *harg);
u32 sceSifSendCmd(int cid, void *packet, int packet_size, void *src_extra,
                  void *dest_extra, int size_extra);
u32 isceSifSendCmd(int cid, void *packet, int packet_size, void *src_extra,
                   void *dest_extra, int size_extra);
void sceSifSetRpcQueue(SifRpcDataQueue_t *qd, int thread_id);
void sceSifRegisterRpc(SifRpcServerData_t *sd, int sid, SifRpcFunc_t func,
                       void *buf, SifRpcFunc_t cfunc, void *cbuf,
                       SifRpcDataQueue_t *qd);
SifRpcServerData_t *sceSifRemoveRpc(SifRpcServerData_t *sd,
                                    SifRpcDataQueue_t *qd);
SifRpcDataQueue_t *sceSifRemoveRpcQueue(SifRpcDataQueue_t *qd);
SifRpcServerData_t *sceSifGetNextRequest(SifRpcDataQueue_t *qd);
void sceSifExecRequest(SifRpcServerData_t *sd);
void sceSifRpcLoop(SifRpcDataQueue_t *qd);

/* iop_entry.S */
void kernel_start(void) __attribute__((noreturn));
void kernel_yield(void);
void kernel_reboot(void) __attribute__((noreturn));

void kernel_init(void);
/* The kernel picks the thread to run next. */
void schedule(void);

#endif
