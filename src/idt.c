#include "kernel.h"

/* ---------------- GDT + TSS ---------------- */
struct __attribute__((packed)) gdtr { uint16_t limit; uint64_t base; };

struct __attribute__((packed)) tss {
    uint32_t reserved0;
    uint64_t rsp0, rsp1, rsp2;
    uint64_t reserved1;
    uint64_t ist[7];
    uint64_t reserved2;
    uint16_t reserved3;
    uint16_t iopb;
};

static struct tss tss;
static uint8_t nmi_stack[8192] __attribute__((aligned(16)));          /* IST2: NMI (a hardware error report) can arrive on any stack, also a broken one */
static uint8_t mce_stack[8192] __attribute__((aligned(16)));          /* IST3: machine check */
static uint8_t df_stack[16384] __attribute__((aligned(16)));          /* IST1: private stack for the double fault handler, so a broken kernel stack still gives a panic screen instead of a triple fault (reboot) */

/* 0x00 null | 0x08 kernel code | 0x10 kernel data | 0x18 user data | 0x20 user code | 0x28 TSS (2 slots) */
static uint64_t gdt[7] = {
    0x0000000000000000ULL,
    0x00AF9A000000FFFFULL,
    0x00CF92000000FFFFULL,
    0x00CFF2000000FFFFULL,
    0x00AFFA000000FFFFULL,
    0, 0,
};

extern void gdt_load(struct gdtr *g);

extern uint64_t sc_kstack;
/* Guard pages for the IST stacks: after the memory manager is up, #DF / NMI / #MC get stacks from the page allocator with an unmapped page below each, so a
 * runaway handler faults (and is named on the panic screen) instead of silently overwriting whatever lies below. */
static struct { uint64_t lo; const char *name; } ist_guard[3];
void idt_guard_stacks(void) {
    static const struct { int idx; int pages; const char *name; } cfgs[3] = { { 0, 4, "double fault" }, { 1, 2, "NMI" }, { 2, 2, "machine check" } };
    for (int i = 0; i < 3; i++) {
        uint8_t *block = pmm_alloc_contig(cfgs[i].pages + 1);
        if (!block || !vmm_guard_page(block, true)) continue;          /* keep the static stack */
        ist_guard[i].lo = (uint64_t)block; ist_guard[i].name = cfgs[i].name;
        tss.ist[cfgs[i].idx] = (uint64_t)block + 4096ULL * (uint64_t)(cfgs[i].pages + 1);
    }
}
static bool ist_guard_hit(uint64_t addr, const char **name) {
    for (int i = 0; i < 3; i++) if (ist_guard[i].lo && addr >= ist_guard[i].lo && addr < ist_guard[i].lo + 4096) { *name = ist_guard[i].name; return true; }
    return false;
}
static volatile bool nmi_hog_on;
static void __attribute__((noinline)) nmi_hog_rec(int d) { volatile char pad[480]; for (int i = 0; i < 480; i += 8) pad[i] = (char)d; if (d < 40) nmi_hog_rec(d + 1); pad[0] = pad[0]; }
void idt_test_nmi_overflow(void) { nmi_hog_on = true; __asm__ volatile ("int $2"); }   /* the NMI handler then recurses until its 8 KiB IST stack is used up */

void tss_set_rsp0(uint64_t rsp0) { tss.rsp0 = rsp0; sc_kstack = rsp0; }

void gdt_init(void) {
    uint64_t base = (uint64_t)&tss, limit = sizeof(tss) - 1;
    tss.iopb = sizeof(tss);
    tss.ist[0] = (uint64_t)df_stack + sizeof df_stack;
    tss.ist[1] = (uint64_t)nmi_stack + sizeof nmi_stack;
    tss.ist[2] = (uint64_t)mce_stack + sizeof mce_stack;
    gdt[5] = (limit & 0xFFFF) | ((base & 0xFFFFFF) << 16) | (0x89ULL << 40) |
             (((limit >> 16) & 0xF) << 48) | (((base >> 24) & 0xFF) << 56);
    gdt[6] = base >> 32;

    struct gdtr g = { sizeof(gdt) - 1, (uint64_t)&gdt };
    gdt_load(&g);
    __asm__ volatile ("ltr %w0" : : "r"((uint16_t)0x28));
}

/* ---------------- IDT ---------------- */
struct __attribute__((packed)) idt_entry {
    uint16_t off_lo;
    uint16_t sel;
    uint8_t  ist;
    uint8_t  attr;
    uint16_t off_mid;
    uint32_t off_hi;
    uint32_t zero;
};

static struct idt_entry idt[256];

extern uint64_t exc_stub_table[32];
extern void irq0_stub(void);
extern void irq1_stub(void);
extern void irq12_stub(void);
extern void irq3_stub(void);
extern void isr_syscall(void);

static void idt_set(int v, uint64_t handler, uint8_t attr) {
    idt[v].off_lo  = handler & 0xFFFF;
    idt[v].sel     = 0x08;
    idt[v].ist     = 0;
    idt[v].attr    = attr;
    idt[v].off_mid = (handler >> 16) & 0xFFFF;
    idt[v].off_hi  = (uint32_t)(handler >> 32);
    idt[v].zero    = 0;
}

void idt_init(void) {
    for (int i = 0; i < 32; i++) idt_set(i, exc_stub_table[i], 0x8E);
    idt[8].ist = 1;                             /* #DF runs on the IST1 stack */
    idt[2].ist = 2;                             /* NMI on IST2 */
    idt[18].ist = 3;                            /* #MC on IST3 */
    idt_set(32, (uint64_t)irq0_stub,  0x8E);    /* IRQ0  timer    (PIC remapped to 32) */
    idt_set(33, (uint64_t)irq1_stub,  0x8E);    /* IRQ1  keyboard */
    idt_set(35, (uint64_t)irq3_stub,  0x8E);    /* IRQ3  COM2: Friday voice bridge */
    idt_set(44, (uint64_t)irq12_stub, 0x8E);    /* IRQ12 mouse */
    idt_set(0x80, (uint64_t)isr_syscall, 0xEE); /* syscalls: DPL 3 so ring 3 may `int 0x80` */

    struct gdtr r = { sizeof(idt) - 1, (uint64_t)&idt };
    __asm__ volatile ("lidt %0" : : "m"(r));
}

/* ---------------- PIC ---------------- */
void pic_init(void) {
    outb(0x20, 0x11); io_wait();   /* ICW1: init, expect ICW4 */
    outb(0xA0, 0x11); io_wait();
    outb(0x21, 32);   io_wait();   /* ICW2: master offset 32 */
    outb(0xA1, 40);   io_wait();   /* ICW2: slave offset 40 */
    outb(0x21, 0x04); io_wait();   /* ICW3: slave on IRQ2 */
    outb(0xA1, 0x02); io_wait();
    outb(0x21, 0x01); io_wait();   /* ICW4: 8086 mode */
    outb(0xA1, 0x01); io_wait();

    outb(0x21, 0xF0);              /* unmask IRQ0-3 (timer, keyboard, cascade, COM2) */
    outb(0xA1, 0xEF);              /* unmask only IRQ12 (mouse) */
}

/* ---------------- PIT timer ---------------- */
volatile uint64_t ticks;
extern void sched_tick(void);

void pit_init(uint32_t hz) {
    uint32_t div = 1193182 / hz;
    outb(0x43, 0x36);              /* channel 0, lobyte/hibyte, rate generator */
    outb(0x40, div & 0xFF);
    outb(0x40, (div >> 8) & 0xFF);
}

void timer_irq_c(void) {
    ticks++;
    sched_tick();
    outb(0x20, 0x20);              /* EOI first: the next thread must be able to get timer IRQs */
    schedule_tick();               /* preemptive, weighted by priority */
}

/* ---------------- exceptions ---------------- */
extern uint64_t pf_rbp;
struct exc_frame { uint64_t vec, err, rip, cs, rflags, rsp, ss; };

void exception_handler(uint64_t vector, struct exc_frame *f) {
    uint64_t cr2;
    __asm__ volatile ("mov %%cr2, %0" : "=r"(cr2));
    char m[128];

    if (vector == 2 && nmi_hog_on) nmi_hog_rec(0);                       /* test only: crash nmistack */
    if ((f->cs & 3) == 3 && vector != 2 && vector != 18) {     /* NMI / machine check are hardware reports, not the program's fault: they panic */
        /* a user program misbehaved: kill it, the kernel keeps running */
        int n = ksnprintf(m, sizeof m,
                          "[pid %d] killed: exception %d (err 0x%lx) rip=0x%lx addr=0x%lx\n",
                          sched_current_id(), (int)vector, (unsigned long)f->err,
                          (unsigned long)f->rip, (unsigned long)cr2);
        console_write(m, (size_t)n);
        sched_exit_current();
    }

    if (vector == 14 || vector == 8) {                                 /* touched the guard page below a kernel stack? */
        int gid; const char *gname;
        if (sched_guard_hit(cr2, &gid, &gname)) {
            static char gm[96];
            ksnprintf(gm, sizeof gm, "Kernel stack overflow in thread %d (%s)", gid, gname);
            panic_note = gm;
        } else if (ist_guard_hit(cr2, &gname)) {
            static char gm[96];
            ksnprintf(gm, sizeof gm, "Kernel stack overflow in the %s handler stack", gname);
            panic_note = gm;
        }
    }
    pf_rbp = *(uint64_t *)__builtin_frame_address(0);                  /* the faulting code's rbp, saved by our own prologue */
    panic_exc(vector, f->err, f->rip, f->cs, f->rflags, f->rsp, cr2);
}
