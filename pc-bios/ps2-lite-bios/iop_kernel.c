/*
 * Sony PlayStation 2 lite BIOS IOP kernel: interrupts, threads,
 * semaphores and memory
 *
 * Copyright (c) 2026 Process Mission
 * Copyright (c) 2026 Mig Yang <temashking@foxmail.com>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "iop.h"

#define NUM_THREADS         24
#define NUM_SEMAS           32
#define MIN_STACK_SIZE      0x130
#define STACK_ALIGN         256
#define THREAD_STATUS       0x404       /* IM2 and IEp */
#define HEAP_END            0x200000
#define HEAP_MIN_SPLIT      32
#define NUM_ALARMS          16

/* Root counter 5: 32 bits at the system clock, alarms on its target */
#define RCNT5               0xbf8014a0
#define RCNT_COUNT          0x0
#define RCNT_MODE           0x4
#define RCNT_TARGET         0x8
#define RCNT_MODE_ALARM     0x50        /* target interrupt, repeated */
#define IRQ_RCNT5           16
#define ALARM_MIN           3686        /* ticks, 100 us */
#define ALARM_MAX           0x7fffffff

#define REG_A0              4
#define REG_GP              28
#define REG_SP              29
#define REG_RA              31
#define CTX_WORDS           (CTX_SIZE / 4)

enum {
    THS_FREE,
    THS_DORMANT,
    THS_READY,
    THS_WAIT,
};

struct sema;

struct thread {
    u32 ctx[CTX_WORDS];
    int status;
    int priority;
    int wakeups;
    void (*entry)(void *arg);
    u8 *stack;
    u32 stacksize;
    u32 gp;
    /* The semaphore it waits for, else it sleeps. */
    struct sema *sema;
    struct thread *wait_next;
    int wait_result;
};

struct sema {
    int used;
    int count;
    int max;
    struct thread *wait_head;
    struct thread *wait_tail;
};

struct intr_handler {
    int (*func)(void *arg);
    void *arg;
    u32 gp;
};

struct alarm {
    unsigned int (*handler)(void *arg);
    void *arg;
    u32 deadline;
    u32 gp;
};

struct heap_block {
    u32 size;
    u32 used;
    u32 pad[2];
};

u32 *cur_ctx;

static u32 boot_ctx[CTX_WORDS];
static struct thread threads[NUM_THREADS];
static struct thread *cur;
static struct sema semas[NUM_SEMAS];
static struct intr_handler handlers[IOP_IRQ_NUM];
static struct alarm alarms[NUM_ALARMS];
static int in_intr;
static struct heap_block *heap_start;
static volatile u32 fault_cause, fault_epc; /* inspectable on fault */

void *memcpy(void *dest, const void *src, size_t n)
{
    u8 *d = dest;
    const u8 *s = src;

    while (n--) {
        *d++ = *s++;
    }
    return dest;
}

void *memset(void *s, int c, size_t n)
{
    u8 *p = s;

    while (n--) {
        *p++ = c;
    }
    return s;
}

static u32 get_status(void)
{
    u32 v;

    __asm__ volatile("mfc0 %0, $12" : "=r"(v));
    return v;
}

static void set_status(u32 v)
{
    __asm__ volatile("mtc0 %0, $12" : : "r"(v) : "memory");
}

static u32 intr_disable(void)
{
    u32 sr = get_status();

    set_status(sr & ~1);
    return sr & 1;
}

static void intr_restore(u32 ie)
{
    if (ie) {
        set_status(get_status() | 1);
    }
}

/* Let a thread that has become ready run, unless in an interrupt. */
static void reschedule(void)
{
    if (!in_intr && cur) {
        kernel_yield();
    }
}

/* Wait with interrupts disabled until the kernel wakes the thread. */
static int block(void)
{
    cur->status = THS_WAIT;
    kernel_yield();
    return cur->wait_result;
}

static void unblock(struct thread *t, int result)
{
    t->status = THS_READY;
    t->sema = NULL;
    t->wait_result = result;
}

/* intrman */

static u32 dicr_reg(int bank)
{
    return bank ? DICR2 : DICR;
}

/* The interrupt mask bit of a DMA channel, in DICR or DICR2. */
static int dma_irq_bit(int irq, int *bank)
{
    int ch = irq < 0x28 ? irq - 0x20 : irq - 0x21;

    *bank = ch >= 7;
    return DICR_MASK_SHIFT + (*bank ? ch - 7 : ch);
}

static int valid_irq(int irq)
{
    /* 0x27 is the DMA bus error. */
    return irq >= 0 && irq < IOP_IRQ_NUM && irq != 0x27;
}

int RegisterIntrHandler(int irq, int mode, int (*handler)(void *), void *arg)
{
    u32 ie;

    (void)mode;
    if (in_intr) {
        return KE_ILLEGAL_CONTEXT;
    }
    if (!valid_irq(irq)) {
        return KE_ILLEGAL_INTRCODE;
    }
    if (!handler) {
        return KE_ERROR;
    }
    ie = intr_disable();
    if (handlers[irq].func) {
        intr_restore(ie);
        return KE_FOUND_HANDLER;
    }
    handlers[irq].func = handler;
    handlers[irq].arg = arg;
    handlers[irq].gp = get_gp();
    intr_restore(ie);
    return KE_OK;
}

int ReleaseIntrHandler(int irq)
{
    u32 ie;
    int res;

    if (in_intr) {
        return KE_ILLEGAL_CONTEXT;
    }
    if (!valid_irq(irq)) {
        return KE_ILLEGAL_INTRCODE;
    }
    ie = intr_disable();
    if (!handlers[irq].func) {
        intr_restore(ie);
        return KE_NOTFOUND_HANDLER;
    }
    DisableIntr(irq, &res);
    handlers[irq].func = NULL;
    intr_restore(ie);
    return KE_OK;
}

int EnableIntr(int irq)
{
    u32 ie;
    int bank, bit;

    if (!valid_irq(irq)) {
        return KE_ILLEGAL_INTRCODE;
    }
    ie = intr_disable();
    if (irq < 32) {
        writel(readl(I_MASK) | (1u << irq), I_MASK);
    } else {
        bit = dma_irq_bit(irq, &bank);
        /* Writing zero to the flags keeps them. */
        writel((readl(dicr_reg(bank)) & ~DICR_FLAGS) | (1u << bit),
               dicr_reg(bank));
        writel(readl(I_MASK) | (1u << IRQ_DMA), I_MASK);
    }
    intr_restore(ie);
    return KE_OK;
}

int DisableIntr(int irq, int *res)
{
    u32 ie, v;
    int bank, bit, ret = KE_OK;

    if (!valid_irq(irq)) {
        return KE_ILLEGAL_INTRCODE;
    }
    ie = intr_disable();
    if (irq < 32) {
        v = readl(I_MASK);
        bit = irq;
        writel(v & ~(1u << bit), I_MASK);
    } else {
        bit = dma_irq_bit(irq, &bank);
        v = readl(dicr_reg(bank)) & ~DICR_FLAGS;
        writel(v & ~(1u << bit), dicr_reg(bank));
    }
    if (!(v & (1u << bit))) {
        ret = KE_INTRDISABLE;
    }
    if (res) {
        *res = ret == KE_OK ? irq : 0;
    }
    intr_restore(ie);
    return ret;
}

int CpuSuspendIntr(int *state)
{
    u32 ie = intr_disable();

    if (state) {
        *state = ie;
    }
    return ie ? KE_OK : KE_CPUDI;
}

int CpuResumeIntr(int state)
{
    intr_restore(state);
    return KE_OK;
}

int QueryIntrContext(void)
{
    return in_intr;
}

/* Run a handler; one that returns zero disables its interrupt. */
static void call_handler(int irq)
{
    struct intr_handler *h = &handlers[irq];

    if (!h->func) {
        return;
    }
    set_gp(h->gp);
    if (!h->func(h->arg)) {
        DisableIntr(irq, NULL);
    }
}

/*
 * The DMA line stays up while a flag is set, and the controller latches
 * its edges, so the flags are taken until there are none.
 */
static void dma_dispatch(void)
{
    u32 v, flags[2];
    int bank, ch, more = 1;

    while (more) {
        more = 0;
        for (bank = 0; bank < 2; bank++) {
            v = readl(dicr_reg(bank));
            flags[bank] = (v & DICR_FLAGS) >> DICR_FLAG_SHIFT;
            if (flags[bank]) {
                writel(v, dicr_reg(bank));
                more = 1;
            }
            /* The SIF channels set their flag whatever the mask. */
            flags[bank] &= v >> DICR_MASK_SHIFT;
        }
        for (ch = 0; ch < 13; ch++) {
            if (flags[ch >= 7] & (1u << (ch >= 7 ? ch - 7 : ch))) {
                call_handler(IOP_IRQ_DMA(ch));
            }
        }
    }
}

static void intr_dispatch(void)
{
    u32 stat;
    int irq;

    while ((stat = readl(I_STAT) & readl(I_MASK))) {
        for (irq = 0; irq < 32; irq++) {
            if (!(stat & (1u << irq))) {
                continue;
            }
            writel(~(1u << irq), I_STAT);
            if (irq == IRQ_DMA) {
                dma_dispatch();
            } else {
                call_handler(irq);
            }
        }
    }
}

static void intr_init(void)
{
    writel(0, I_MASK);
    writel(0, I_STAT);
    writel(DICR_FLAGS, DICR2);
    writel(DICR_FLAGS | DICR_MASTER, DICR);
    writel(1, I_CTRL);
}

/* thbase */

static struct thread *get_thread(int thid)
{
    if (thid < 1 || thid > NUM_THREADS ||
        threads[thid - 1].status == THS_FREE) {
        return NULL;
    }
    return &threads[thid - 1];
}

/* Keep the current thread unless one of a higher priority is ready. */
void schedule(void)
{
    struct thread *best = NULL, *t;
    int start = cur ? cur - threads + 1 : 0;

    for (int i = 0; i < NUM_THREADS; i++) {
        t = &threads[(start + i) % NUM_THREADS];
        if (t->status == THS_READY &&
            (!best || t->priority < best->priority)) {
            best = t;
        }
    }
    if (!best) {
        /* Fallback to the idle thread created in kernel_init(). */
        best = &threads[0];
    }
    if (cur && cur->status == THS_READY && cur->priority <= best->priority) {
        best = cur;
    }
    cur = best;
    cur_ctx = best->ctx;
}

static int new_thread(void (*entry)(void *), u32 stacksize, int priority)
{
    struct thread *t = NULL;
    u32 ie, size;

    size = (stacksize + STACK_ALIGN - 1) & ~(STACK_ALIGN - 1);
    ie = intr_disable();
    for (int i = 0; i < NUM_THREADS; i++) {
        if (threads[i].status == THS_FREE) {
            t = &threads[i];
            break;
        }
    }
    if (!t) {
        intr_restore(ie);
        return KE_NO_MEMORY;
    }
    t->stack = heap_alloc(size);
    if (!t->stack) {
        intr_restore(ie);
        return KE_NO_MEMORY;
    }
    t->status = THS_DORMANT;
    t->priority = priority;
    t->entry = entry;
    t->stacksize = size;
    t->gp = get_gp();
    intr_restore(ie);
    return t - threads + 1;
}

int CreateThread(iop_thread_t *thparam)
{
    if (in_intr) {
        return KE_ILLEGAL_CONTEXT;
    }
    if (!thparam) {
        return KE_ERROR;
    }
    if (!thparam->thread || ((u32)thparam->thread & 3)) {
        return KE_ILLEGAL_ENTRY;
    }
    /* The lowest priority is the one of the idle thread. */
    if (thparam->priority < 1 || thparam->priority >= IDLE_PRIORITY) {
        return KE_ILLEGAL_PRIORITY;
    }
    if (thparam->stacksize < MIN_STACK_SIZE ||
        thparam->stacksize > HEAP_END) {
        return KE_ILLEGAL_STACK_SIZE;
    }
    return new_thread(thparam->thread, thparam->stacksize,
                      thparam->priority);
}

int DeleteThread(int thid)
{
    struct thread *t;
    u32 ie;

    if (in_intr) {
        return KE_ILLEGAL_CONTEXT;
    }
    ie = intr_disable();
    t = get_thread(thid);
    if (!t) {
        intr_restore(ie);
        return KE_UNKNOWN_THID;
    }
    if (t->status != THS_DORMANT) {
        intr_restore(ie);
        return KE_NOT_DORMANT;
    }
    heap_free(t->stack);
    t->status = THS_FREE;
    intr_restore(ie);
    return KE_OK;
}

int StartThread(int thid, void *arg)
{
    struct thread *t;
    u32 ie;

    if (in_intr) {
        return KE_ILLEGAL_CONTEXT;
    }
    ie = intr_disable();
    t = get_thread(thid);
    if (!t) {
        intr_restore(ie);
        return KE_UNKNOWN_THID;
    }
    if (t->status != THS_DORMANT) {
        intr_restore(ie);
        return KE_NOT_DORMANT;
    }
    memset(t->ctx, 0, sizeof(t->ctx));
    t->ctx[REG_A0] = (u32)arg;
    t->ctx[REG_GP] = t->gp;
    t->ctx[REG_SP] = (u32)t->stack + t->stacksize - 16;
    t->ctx[REG_RA] = (u32)ExitThread;
    t->ctx[CTX_EPC / 4] = (u32)t->entry;
    t->ctx[CTX_SR / 4] = THREAD_STATUS;
    t->wakeups = 0;
    t->status = THS_READY;
    reschedule();
    intr_restore(ie);
    return KE_OK;
}

void ExitThread(void)
{
    intr_disable();
    cur->status = THS_DORMANT;
    kernel_yield();
    for (;;) {
    }
}

int GetThreadId(void)
{
    return cur ? cur - threads + 1 : KE_ILLEGAL_CONTEXT;
}

int SleepThread(void)
{
    u32 ie;
    int ret = KE_OK;

    if (in_intr) {
        return KE_ILLEGAL_CONTEXT;
    }
    ie = intr_disable();
    if (cur->wakeups) {
        cur->wakeups--;
    } else {
        ret = block();
    }
    intr_restore(ie);
    return ret;
}

static int wakeup(int thid)
{
    struct thread *t = get_thread(thid);

    if (!t) {
        return KE_UNKNOWN_THID;
    }
    /* An interrupt may wake the thread that it stopped. */
    if (t == cur && !in_intr) {
        return KE_ILLEGAL_THID;
    }
    if (t->status == THS_DORMANT) {
        return KE_DORMANT;
    }
    if (t->status == THS_WAIT && !t->sema) {
        unblock(t, KE_OK);
    } else {
        t->wakeups++;
    }
    return KE_OK;
}

int WakeupThread(int thid)
{
    u32 ie;
    int ret;

    if (in_intr) {
        return KE_ILLEGAL_CONTEXT;
    }
    ie = intr_disable();
    ret = wakeup(thid);
    reschedule();
    intr_restore(ie);
    return ret;
}

int iWakeupThread(int thid)
{
    return wakeup(thid);
}

/* thsemap */

static struct sema *get_sema(int semid)
{
    if (semid < 1 || semid > NUM_SEMAS || !semas[semid - 1].used) {
        return NULL;
    }
    return &semas[semid - 1];
}

int CreateSema(iop_sema_t *param)
{
    u32 ie;

    if (in_intr) {
        return KE_ILLEGAL_CONTEXT;
    }
    if (!param || param->max <= 0 || param->initial < 0 ||
        param->initial > param->max) {
        return KE_ILLEGAL_ATTR;
    }
    ie = intr_disable();
    for (int i = 0; i < NUM_SEMAS; i++) {
        if (!semas[i].used) {
            semas[i].used = 1;
            semas[i].count = param->initial;
            semas[i].max = param->max;
            semas[i].wait_head = NULL;
            semas[i].wait_tail = NULL;
            intr_restore(ie);
            return i + 1;
        }
    }
    intr_restore(ie);
    return KE_NO_MEMORY;
}

int DeleteSema(int semid)
{
    struct sema *s;
    u32 ie;

    if (in_intr) {
        return KE_ILLEGAL_CONTEXT;
    }
    ie = intr_disable();
    s = get_sema(semid);
    if (!s) {
        intr_restore(ie);
        return KE_UNKNOWN_SEMID;
    }
    for (struct thread *t = s->wait_head; t; t = t->wait_next) {
        unblock(t, KE_WAIT_DELETE);
    }
    s->used = 0;
    reschedule();
    intr_restore(ie);
    return KE_OK;
}

static int sema_signal(int semid)
{
    struct sema *s = get_sema(semid);
    struct thread *t;

    if (!s) {
        return KE_UNKNOWN_SEMID;
    }
    t = s->wait_head;
    if (t) {
        s->wait_head = t->wait_next;
        unblock(t, KE_OK);
    } else if (s->count >= s->max) {
        return KE_SEMA_OVF;
    } else {
        s->count++;
    }
    return KE_OK;
}

int SignalSema(int semid)
{
    u32 ie;
    int ret;

    if (in_intr) {
        return KE_ILLEGAL_CONTEXT;
    }
    ie = intr_disable();
    ret = sema_signal(semid);
    reschedule();
    intr_restore(ie);
    return ret;
}

int iSignalSema(int semid)
{
    return sema_signal(semid);
}

int WaitSema(int semid)
{
    struct sema *s;
    u32 ie;
    int ret = KE_OK;

    if (in_intr) {
        return KE_ILLEGAL_CONTEXT;
    }
    ie = intr_disable();
    s = get_sema(semid);
    if (!s) {
        ret = KE_UNKNOWN_SEMID;
    } else if (s->count > 0) {
        s->count--;
    } else {
        cur->sema = s;
        cur->wait_next = NULL;
        if (s->wait_head) {
            s->wait_tail->wait_next = cur;
        } else {
            s->wait_head = cur;
        }
        s->wait_tail = cur;
        ret = block();
    }
    intr_restore(ie);
    return ret;
}

int PollSema(int semid)
{
    struct sema *s;
    u32 ie;
    int ret = KE_OK;

    ie = intr_disable();
    s = get_sema(semid);
    if (!s) {
        ret = KE_UNKNOWN_SEMID;
    } else if (s->count > 0) {
        s->count--;
    } else {
        ret = KE_SEMA_ZERO;
    }
    intr_restore(ie);
    return ret;
}

/* Alarms */

/* Aim the counter at the next deadline, or just ahead if it has passed. */
static void alarm_program(void)
{
    struct alarm *next = NULL;
    u32 t, now;

    for (int i = 0; i < NUM_ALARMS; i++) {
        if (alarms[i].handler &&
            (!next || (s32)(alarms[i].deadline - next->deadline) < 0)) {
            next = &alarms[i];
        }
    }
    if (!next) {
        return;
    }
    t = next->deadline;
    for (;;) {
        writel(t, RCNT5 + RCNT_TARGET);
        now = readl(RCNT5 + RCNT_COUNT);
        if ((s32)(now - t) < 0) {
            return;
        }
        t = now + ALARM_MIN;
    }
}

/* A handler returns the ticks from its deadline to the next, or zero. */
static int alarm_intr(void *arg)
{
    struct alarm *a;
    u32 now = readl(RCNT5 + RCNT_COUNT), ticks;

    for (int i = 0; i < NUM_ALARMS; i++) {
        a = &alarms[i];
        if (!a->handler || (s32)(now - a->deadline) < 0) {
            continue;
        }
        set_gp(a->gp);
        ticks = a->handler(a->arg);
        if (!ticks) {
            a->handler = NULL;
            continue;
        }
        if (ticks < ALARM_MIN) {
            ticks = ALARM_MIN;
        } else if (ticks > ALARM_MAX) {
            ticks = ALARM_MAX;
        }
        a->deadline += ticks;
    }
    alarm_program();
    return 1;
}

int SetAlarm(iop_sys_clock_t *clock, unsigned int (*handler)(void *),
             void *arg)
{
    struct alarm *a = NULL;
    u32 ie, ticks;

    if (in_intr) {
        return KE_ILLEGAL_CONTEXT;
    }
    if (!clock || !handler) {
        return KE_ERROR;
    }
    ticks = clock->hi || clock->lo > ALARM_MAX ? ALARM_MAX : clock->lo;
    if (ticks < ALARM_MIN) {
        ticks = ALARM_MIN;
    }
    ie = intr_disable();
    for (int i = 0; i < NUM_ALARMS; i++) {
        if (alarms[i].handler == handler && alarms[i].arg == arg) {
            intr_restore(ie);
            return KE_FOUND_HANDLER;
        }
        if (!alarms[i].handler && !a) {
            a = &alarms[i];
        }
    }
    if (!a) {
        intr_restore(ie);
        return KE_NO_MEMORY;
    }
    a->handler = handler;
    a->arg = arg;
    a->gp = get_gp();
    a->deadline = readl(RCNT5 + RCNT_COUNT) + ticks;
    alarm_program();
    intr_restore(ie);
    return KE_OK;
}

/* 36.864 ticks of the system clock per microsecond */
void USec2SysClock(u32 usec, iop_sys_clock_t *clock)
{
    unsigned long long t = (unsigned long long)usec * 36 +
                           (usec / 1000) * 864 + (usec % 1000) * 864 / 1000;

    clock->lo = t;
    clock->hi = t >> 32;
}

static void alarm_init(void)
{
    writel(RCNT_MODE_ALARM, RCNT5 + RCNT_MODE);
    RegisterIntrHandler(IRQ_RCNT5, 1, alarm_intr, NULL);
    EnableIntr(IRQ_RCNT5);
}

/* Memory: first fit, with a header ahead of each block */

static struct heap_block *heap_next(struct heap_block *b)
{
    return (struct heap_block *)((u8 *)(b + 1) + b->size);
}

static void heap_init(void)
{
    heap_start = (struct heap_block *)(((u32)_bss_end + 15) & ~15);
    heap_start->size = HEAP_END - (u32)(heap_start + 1);
    heap_start->used = 0;
}

void *heap_alloc(u32 size)
{
    struct heap_block *b, *n;
    void *ret = NULL;
    u32 ie;

    if (!size || size > HEAP_END) {
        return NULL;
    }
    size = (size + 15) & ~15;
    ie = intr_disable();
    for (b = heap_start; (u32)b < HEAP_END; b = heap_next(b)) {
        if (b->used || b->size < size) {
            continue;
        }
        if (b->size - size >= HEAP_MIN_SPLIT) {
            n = (struct heap_block *)((u8 *)(b + 1) + size);
            n->size = b->size - size - sizeof(*n);
            n->used = 0;
            b->size = size;
        }
        b->used = 1;
        ret = b + 1;
        break;
    }
    intr_restore(ie);
    return ret;
}

int heap_free(void *ptr)
{
    struct heap_block *b, *n;
    int ret = KE_ERROR;
    u32 ie;

    if (!ptr) {
        return KE_ERROR;
    }
    ie = intr_disable();
    for (b = heap_start; (u32)b < HEAP_END; b = heap_next(b)) {
        if (b + 1 == ptr && b->used) {
            b->used = 0;
            ret = KE_OK;
            break;
        }
    }
    /* Merge the free neighbours. */
    for (b = heap_start; (u32)b < HEAP_END; b = heap_next(b)) {
        while (!b->used && (u32)(n = heap_next(b)) < HEAP_END && !n->used) {
            b->size += sizeof(*n) + n->size;
        }
    }
    intr_restore(ie);
    return ret;
}

/* Exceptions: interrupts and the system call of kernel_yield */

#define EXC_INT             0
#define EXC_SYS             8

void exc_handler(u32 cause)
{
    switch ((cause >> 2) & 0x1f) {
    case EXC_INT:
        in_intr = 1;
        intr_dispatch();
        in_intr = 0;
        break;
    case EXC_SYS:
        cur_ctx[CTX_EPC / 4] += 4;
        break;
    default:
        /* A fault of the kernel or of a module; record cause and EPC. */
        fault_cause = cause;
        fault_epc = cur_ctx[CTX_EPC / 4];
        for (;;) {
        }
    }
    schedule();
}

static void idle_thread(void *arg)
{
    (void)arg;
    for (;;) {
    }
}

void kernel_init(void)
{
    cur_ctx = boot_ctx;
    intr_init();
    heap_init();
    alarm_init();
    StartThread(new_thread(idle_thread, MIN_STACK_SIZE, IDLE_PRIORITY), NULL);
}
