#include "kernel.h"

#define MAX_THREADS  32
#define KSTACK_PAGES 4

typedef enum { T_UNUSED = 0, T_READY, T_SLEEP, T_DEAD } tstate_t;

typedef struct {
    uint64_t rsp;                  /* saved kernel stack pointer (must stay first) */
    uint64_t kstack_top;
    void    *kstack;
    uint64_t cr3;
    tstate_t state;
    uint64_t wake;
    int      id;
    char     name[16];
    bool     user;
    int8_t   pri;                  /* -1 low, 0 normal, +1 high (inherited by children) */
    uint64_t vrun;                 /* virtual run time: the scheduler runs the ready thread with the smallest value */
    bool     stopped;              /* job control: Ctrl+Z / SIGSTOP; the scheduler skips it */
    uint64_t user_rip, user_rsp;
    uint64_t cpu_ticks;
    void    *priv;                 /* Linux-compat process state (lsys.c) */
    uint64_t fs_base;
    uint64_t clear_tid;            /* CLONE_CHILD_CLEARTID address: zeroed + futex-woken at thread exit */
    uint8_t  fx[512] __attribute__((aligned(16)));   /* FXSAVE area: user programs (glibc) use SSE */
} thread_t;

static thread_t threads[MAX_THREADS];
static thread_t *current;
static int next_id = 1;

extern void switch_to(uint64_t *old_rsp, uint64_t new_rsp);
extern void thread_trampoline(void);
extern void jump_user(uint64_t rip, uint64_t rsp);

/* ---------------- console log (shown in the Tasks window) ---------------- */
#define CON_SIZE 4096
static char con_buf[CON_SIZE];
static size_t con_len;

void console_write(const char *s, size_t n) {
    uint64_t fl = irq_save();
    for (size_t i = 0; i < n; i++) {
        if (con_len == CON_SIZE) {                    /* drop the oldest quarter */
            memmove(con_buf, con_buf + CON_SIZE / 4, CON_SIZE - CON_SIZE / 4);
            con_len = CON_SIZE - CON_SIZE / 4;
        }
        con_buf[con_len++] = s[i];
    }
    irq_restore(fl);
    for (size_t i = 0; i < n; i++) {                  /* mirror to serial */
        char c[2] = { s[i], 0 };
        serial_puts(c);
    }
}

size_t console_copy(char *dst, size_t max) {
    uint64_t fl = irq_save();
    size_t n = con_len < max ? con_len : max;
    memcpy(dst, con_buf + (con_len - n), n);
    irq_restore(fl);
    return n;
}

/* ---------------- scheduler ---------------- */
#define STACK_MAGIC 0x5AFE57AC4BADC0DEULL
void sched_init(void) {
    memset(threads, 0, sizeof threads);
    threads[0].state = T_READY;
    threads[0].cr3 = vmm_kernel_cr3();
    threads[0].id = 0;
    kstrcpy_n(threads[0].name, "kernel", sizeof threads[0].name);
    current = &threads[0];
}

/* The boot thread (0) starts on the small stack the bootloader gave us, with nothing below it that we control. Move it to a stack of our own (128 KiB) with a
 * guard page below it and the canary on top of the guard, so an overflow of the Terminal / GUI thread is caught like any other thread. Called once, before the
 * timer runs; `fn` continues the boot and never returns. If no memory is found we just keep the old stack. */
#define BOOT_STACK_PAGES 32
void sched_boot_stack(void (*fn)(void)) {
    uint8_t *block = pmm_alloc_contig(BOOT_STACK_PAGES + 1);
    if (!block || !vmm_guard_page(block, true)) { fn(); return; }
    uint8_t *stack = block + 4096;
    for (int i = 0; i < 4; i++) ((uint64_t *)stack)[i] = STACK_MAGIC;
    threads[0].kstack = stack;
    threads[0].kstack_top = (uint64_t)stack + BOOT_STACK_PAGES * 4096ULL;
    __asm__ volatile ("mov %0, %%rsp\n\txor %%ebp, %%ebp\n\tcall *%1\n\t" : : "r"(threads[0].kstack_top), "r"(fn) : "memory");
    for (;;) __asm__ volatile ("hlt");
}

static void reap(thread_t *t) {
    if (t->kstack) {                                          /* the block is 1 guard page + the stack */
        uint8_t *base = (uint8_t *)t->kstack - 4096;
        vmm_guard_page(base, false);
        pmm_free(base, KSTACK_PAGES + 1);
    }
    if (t->cr3 && t->cr3 != vmm_kernel_cr3()) {
        bool shared = false;                                   /* threads of one process share an address space */
        for (int i = 0; i < MAX_THREADS; i++)
            if (&threads[i] != t && threads[i].cr3 == t->cr3 && threads[i].state != T_UNUSED && threads[i].state != T_DEAD) shared = true;
        if (!shared) {
            vmm_destroy_space(t->cr3);
            for (int i = 0; i < MAX_THREADS; i++) if (threads[i].cr3 == t->cr3) threads[i].cr3 = 0;   /* dead siblings must not free it again */
        }
    }
    memset(t, 0, sizeof *t);
}

/* how fast virtual time advances per timer tick: a high-priority thread ages slowly and so gets more CPU (shares about 8 : 4 : 1) */
static inline uint64_t vrun_step(const thread_t *t) { return t->pri > 0 ? 1 : t->pri < 0 ? 8 : 2; }

/* Stack overflow detection, two layers. 1) Every kernel stack has an unmapped guard page just below it (sched_spawn): the first byte written below the stack
 * faults at once and the exception handler names the thread (sched_guard_hit). 2) The lowest 32 bytes of the stack hold a magic value (canary) that the scheduler
 * checks on every tick and yield; it catches a stack that was clobbered without leaving the stack. The boot thread (0) gets both through sched_boot_stack(). */
static void stack_check(const thread_t *t) {
    if (!t->kstack) return;
    const uint64_t *c = t->kstack;
    if (c[0] == STACK_MAGIC && c[1] == STACK_MAGIC && c[2] == STACK_MAGIC && c[3] == STACK_MAGIC) return;
    static char msg[80];
    ksnprintf(msg, sizeof msg, "Kernel stack canary overwritten in thread %d (%s)", t->id, t->name);
    kpanic(msg);
}

bool sched_guard_hit(uint64_t addr, int *id, const char **name) {
    for (int i = 0; i < MAX_THREADS; i++) {
        const thread_t *t = &threads[i];
        if (t->state == T_UNUSED || !t->kstack) continue;
        uint64_t lo = (uint64_t)t->kstack - 4096;
        if (addr >= lo && addr < lo + 4096) { *id = t->id; *name = t->name; return true; }
    }
    return false;
}
void sched_smash_canary(void) { if (current->kstack) *(volatile uint64_t *)current->kstack = 0; }

static void do_schedule(bool tick) {
    uint64_t fl = irq_save();
    stack_check(current);

    uint64_t minv = ~0ULL;                             /* smallest virtual time among runnable threads */
    for (int i = 0; i < MAX_THREADS; i++) {
        thread_t *t = &threads[i];
        if (t->state == T_READY && !t->stopped && t->vrun < minv) minv = t->vrun;
    }
    if (minv == ~0ULL) minv = current->vrun;
    for (int i = 0; i < MAX_THREADS; i++) {
        thread_t *t = &threads[i];
        if (t->state == T_SLEEP && ticks >= t->wake) { t->state = T_READY; if (t->vrun < minv) t->vrun = minv; }   /* no bonus for having slept */
        if (t->state == T_DEAD && t != current) reap(t);
    }

    int cur = (int)(current - threads);
    thread_t *next = NULL;
    for (int i = 1; i < MAX_THREADS; i++) {                          /* every other thread; ties go to the one after us in round-robin order */
        thread_t *t = &threads[(cur + i) % MAX_THREADS];
        if (t->state == T_READY && !t->stopped && (!next || t->vrun < next->vrun)) next = t;
    }
    if (!next) { irq_restore(fl); return; }
    /* timer tick: keep running while we are still the most deserving; a voluntary schedule() always yields */
    if (tick && current->state == T_READY && !current->stopped && current->vrun <= next->vrun) { irq_restore(fl); return; }

    thread_t *prev = current;
    current = next;
    tss_set_rsp0(next->kstack_top);
    if (next->fs_base != prev->fs_base) wrmsr(0xC0000100, next->fs_base);
    if (next->cr3 != prev->cr3)
        __asm__ volatile ("mov %0, %%cr3" : : "r"(next->cr3) : "memory");
    __asm__ volatile ("fxsave %0" : "=m"(*(uint8_t (*)[512])prev->fx));
    __asm__ volatile ("fxrstor %0" : : "m"(*(uint8_t (*)[512])next->fx));
    switch_to(&prev->rsp, next->rsp);
    irq_restore(fl);                                  /* runs when this thread is resumed */
}

void schedule(void) { do_schedule(false); }
void schedule_tick(void) { do_schedule(true); }      /* from the timer interrupt */

static void user_entry(void *arg) {
    (void)arg;
    jump_user(current->user_rip, current->user_rsp);
}

int sched_spawn(const char *name, void (*fn)(void *), void *arg,
                uint64_t cr3, uint64_t user_rip, uint64_t user_rsp, bool user) {
    uint64_t fl = irq_save();
    thread_t *t = NULL;
    for (int i = 1; i < MAX_THREADS; i++)
        if (threads[i].state == T_UNUSED) { t = &threads[i]; break; }
    if (!t) { irq_restore(fl); return -1; }

    uint8_t *block = pmm_alloc_contig(KSTACK_PAGES + 1);       /* page 0 = guard page, pages 1.. = the stack */
    if (!block) { irq_restore(fl); return -1; }
    void *stack = block + 4096;
    vmm_guard_page(block, true);                               /* if this fails the stack still works, only without the guard */

    memset(t, 0, sizeof *t);
    t->kstack = stack;
    for (int i = 0; i < 4; i++) ((uint64_t *)stack)[i] = STACK_MAGIC;
    t->kstack_top = (uint64_t)stack + KSTACK_PAGES * 4096ULL;
    t->cr3 = cr3 ? cr3 : vmm_kernel_cr3();
    t->id = next_id++;
    t->user = user;
    t->pri = current->pri; t->vrun = current->vrun;
    t->user_rip = user_rip;
    t->user_rsp = user_rsp;
    if (user) t->priv = arg;
    *(uint16_t *)(t->fx + 0) = 0x037F;                 /* x87 control word */
    *(uint32_t *)(t->fx + 24) = 0x1F80;                /* MXCSR: all exceptions masked */
    kstrcpy_n(t->name, name, sizeof t->name);

    uint64_t *sp = (uint64_t *)t->kstack_top;
    *--sp = 0;                                        /* alignment dummy */
    *--sp = (uint64_t)thread_trampoline;              /* "return" address for switch_to */
    *--sp = 0;                                        /* rbp */
    *--sp = 0;                                        /* rbx */
    *--sp = (uint64_t)(user ? (void (*)(void *))user_entry : fn);   /* r12 */
    *--sp = (uint64_t)arg;                            /* r13 */
    *--sp = 0;                                        /* r14 */
    *--sp = 0;                                        /* r15 */
    t->rsp = (uint64_t)sp;
    t->state = T_READY;

    int id = t->id;
    irq_restore(fl);
    return id;
}

extern __attribute__((noreturn)) void jump_regs(struct regs *r);
static void fork_entry(void *arg) {
    struct regs local = *(struct regs *)arg;           /* copy onto this thread's kernel stack */
    kfree(arg);
    jump_regs(&local);
}

/* fork: new thread that resumes in user mode with the given register frame (rax already 0). */
int sched_spawn_fork(const char *name, void *priv, uint64_t cr3, const struct regs *r, bool set_fs, uint64_t fs, uint64_t clear_tid) {
    struct regs *cp = kmalloc(sizeof *cp);
    if (!cp) return -1;
    *cp = *r;
    int id = sched_spawn(name, fork_entry, cp, cr3, 0, 0, false);
    if (id < 0) { kfree(cp); return -1; }
    uint64_t fl = irq_save();
    for (int i = 1; i < MAX_THREADS; i++)
        if (threads[i].id == id) {
            threads[i].user = true;
            threads[i].priv = priv;
            threads[i].fs_base = set_fs ? fs : current->fs_base;
            threads[i].clear_tid = clear_tid;
            memcpy(threads[i].fx, current->fx, 512);
        }
    irq_restore(fl);
    return id;
}

/* execve: swap the current thread's address space, returns the old one (caller destroys it). */
uint64_t sched_swap_cr3(uint64_t cr3) {
    uint64_t fl = irq_save();
    uint64_t old = current->cr3;
    current->cr3 = cr3;
    __asm__ volatile ("mov %0, %%cr3" : : "r"(cr3) : "memory");
    irq_restore(fl);
    return old;
}

uint64_t sched_clear_tid(void) { return current->clear_tid; }
void sched_set_clear_tid(uint64_t a) { current->clear_tid = a; }

/* kill every user thread of one process (except the caller / the given id) */
int sched_kill_priv(void *priv, int except_id) {
    int n = 0;
    uint64_t fl = irq_save();
    for (int i = 1; i < MAX_THREADS; i++) {
        thread_t *t = &threads[i];
        if (t->user && t->priv == priv && t->id != except_id && t != current && (t->state == T_READY || t->state == T_SLEEP)) { t->state = T_DEAD; n++; }
    }
    irq_restore(fl);
    return n;
}

/* stop / continue every thread of one process (job control) */
int sched_stop_priv(void *priv, bool stop) {
    int n = 0;
    uint64_t fl = irq_save();
    for (int i = 1; i < MAX_THREADS; i++) {
        thread_t *t = &threads[i];
        if (t->user && t->priv == priv && t != current && (t->state == T_READY || t->state == T_SLEEP)) { t->stopped = stop; if (!stop && t->vrun < current->vrun) t->vrun = current->vrun; n++; }
    }
    irq_restore(fl);
    return n;
}

/* priority: -1 low, 0 normal, +1 high. by thread id, or for every thread of one process */
bool sched_set_pri(int id, int pri) {
    if (pri < -1) pri = -1;
    if (pri > 1) pri = 1;
    bool ok = false;
    uint64_t fl = irq_save();
    for (int i = 0; i < MAX_THREADS; i++)
        if (threads[i].id == id && threads[i].state != T_UNUSED && threads[i].state != T_DEAD) { threads[i].pri = (int8_t)pri; ok = true; }
    irq_restore(fl);
    return ok;
}
void sched_set_pri_priv(void *priv, int pri) {
    if (pri < -1) pri = -1;
    if (pri > 1) pri = 1;
    uint64_t fl = irq_save();
    for (int i = 1; i < MAX_THREADS; i++)
        if (threads[i].user && threads[i].priv == priv && threads[i].state != T_UNUSED && threads[i].state != T_DEAD) threads[i].pri = (int8_t)pri;
    irq_restore(fl);
}
int sched_get_pri(void) { return current->pri; }

bool sched_alive(int id) {
    for (int i = 1; i < MAX_THREADS; i++)
        if (threads[i].id == id && (threads[i].state == T_READY || threads[i].state == T_SLEEP)) return true;
    return false;
}

__attribute__((noreturn)) void sched_exit_current(void) {
    __asm__ volatile ("cli");
    current->state = T_DEAD;
    schedule();
    for (;;) __asm__ volatile ("hlt");
}

void sched_sleep_ms(uint64_t ms) {
    uint64_t fl = irq_save();
    uint64_t t = ms / 10;
    current->wake = ticks + (t ? t : 1);
    current->state = T_SLEEP;
    schedule();
    irq_restore(fl);
}

int  sched_current_id(void)      { return current->id; }
bool sched_current_is_user(void) { return current->user; }
uint64_t sched_current_cr3(void) { return current->cr3; }

int sched_snapshot(thread_info_t *out, int max) {
    uint64_t fl = irq_save();
    int n = 0;
    for (int i = 0; i < MAX_THREADS && n < max; i++) {
        thread_t *t = &threads[i];
        if (t->state == T_UNUSED) continue;
        out[n].id = t->id;
        kstrcpy_n(out[n].name, t->name, sizeof out[n].name);
        out[n].state = t->stopped ? "stopped" : t->state == T_READY ? (t == current ? "running" : "ready")
                     : t->state == T_SLEEP ? "sleeping" : "exiting";
        out[n].cpu_ticks = t->cpu_ticks;
        out[n].user = t->user;
        out[n].pri = t->pri;
        n++;
    }
    irq_restore(fl);
    return n;
}

bool sched_kill(int id) {
    uint64_t fl = irq_save();
    bool ok = false;
    for (int i = 1; i < MAX_THREADS; i++) {
        thread_t *t = &threads[i];
        if (t->id == id && t->user && t != current &&
            (t->state == T_READY || t->state == T_SLEEP)) {
            t->state = T_DEAD;
            ok = true;
            break;
        }
    }
    irq_restore(fl);
    if (ok) {
        char m[48];
        int n = ksnprintf(m, sizeof m, "[pid %d] killed by user\n", id);
        console_write(m, (size_t)n);
    }
    return ok;
}

/* called from the timer IRQ */
void sched_tick(void) {
    current->cpu_ticks++;
    current->vrun += vrun_step(current);
}

void *sched_priv(void) { return current->priv; }
void sched_set_fs(uint64_t base) { current->fs_base = base; wrmsr(0xC0000100, base); }
