#include "kernel.h"

/* Kernel panic screen. Draws straight onto the hardware framebuffer with the 8x16 font (no heap, no window manager, no
   off-screen surface: all of that may be what just broke). Press R to restart. For a RIP, run:  addr2line -e build/kernel.elf -f 0xRIP */
extern const uint8_t font8x16[95][16];

static int px, py;
static void ch(char c, uint32_t col) {
    if (c < 32 || c > 126) c = '?';
    const uint8_t *g = font8x16[c - 32];
    for (int r = 0; r < 16; r++)
        for (int q = 0; q < 8; q++)
            if (g[r] & (0x80 >> q)) gfx_hw_put(px + q, py + r, col);
    px += 8;
}
static void str(const char *s, uint32_t col) { for (; *s; s++) ch(*s, col); }
static void nl(void) { px = 60; py += 20; }
static void hex(uint64_t v, uint32_t col) {
    static const char *h = "0123456789abcdef";
    str("0x", col);
    for (int i = 60; i >= 0; i -= 4) ch(h[(v >> i) & 0xF], col);
}
static void reg(const char *name, uint64_t v) { str(name, 0x008A93A8); str(" ", 0); hex(v, 0x00FFFFFF); str("   ", 0); }

static const char *exc_name(uint64_t v) {
    switch (v) {
    case 0: return "Divide error"; case 1: return "Debug"; case 2: return "Non-maskable interrupt"; case 3: return "Breakpoint";
    case 4: return "Overflow"; case 5: return "Bound range"; case 6: return "Invalid opcode"; case 7: return "Device not available";
    case 8: return "Double fault"; case 10: return "Invalid TSS"; case 11: return "Segment not present"; case 12: return "Stack fault";
    case 13: return "General protection fault"; case 14: return "Page fault"; case 16: return "x87 floating point";
    case 17: return "Alignment check"; case 18: return "Machine check"; case 19: return "SIMD floating point";
    default: return "Unknown exception";
    }
}

__attribute__((noreturn)) static void screen(const char *why, const char *detail, bool has_regs, uint64_t vec, uint64_t err, uint64_t rip,
                                             uint64_t cs, uint64_t rfl, uint64_t rsp, uint64_t cr2) {
    __asm__ volatile ("cli");
    int W = (int)fb.width, H = (int)fb.height;
    for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) gfx_hw_put(x, y, 0x000E1424);
    for (int y = 0; y < 6; y++) for (int x = 0; x < W; x++) gfx_hw_put(x, y, 0x00D93025);
    px = 60; py = 50;
    str(":(", 0x00FF6B5E); nl();
    str("Friday OS stopped because of a kernel error.", 0x00FFFFFF); nl(); nl();
    str(why, 0x00FFD60A); nl();
    if (detail && detail[0]) { str(detail, 0x00C8CEDC); nl(); }
    nl();
    if (has_regs) {
        uint64_t cr3; __asm__ volatile ("mov %%cr3, %0" : "=r"(cr3));
        reg("vector", vec); reg("error", err); nl();
        reg("rip   ", rip); reg("cs   ", cs); nl();
        reg("rsp   ", rsp); reg("rflags", rfl); nl();
        reg("cr2   ", cr2); reg("cr3  ", cr3); nl();
        if (vec == 14) {                                          /* decode the page-fault error code */
            str("page fault: ", 0x008A93A8);
            str(err & 1 ? "protection violation" : "page not present", 0x00FFFFFF);
            str(err & 2 ? ", while writing" : ", while reading", 0x00FFFFFF);
            str(err & 4 ? ", in user mode" : ", in kernel mode", 0x00FFFFFF);
            if (err & 16) str(", instruction fetch", 0x00FFFFFF);
            nl();
        }
        nl();
        if (rsp >= 0xFFFF800000000000ULL && (rsp & 7) == 0) {     /* top of the kernel stack (only if it looks like one) */
            str("stack:", 0x008A93A8); nl();
            const uint64_t *sp = (const uint64_t *)rsp;
            for (int i = 0; i < 8; i++) { hex(sp[i], 0x00C8CEDC); str("  ", 0); if (i == 3) nl(); }
            nl(); nl();
        }
    }
    char t[64];
    ksnprintf(t, sizeof t, "process %d   uptime %u s", sched_current_id(), (unsigned)(ticks / 100));
    str(t, 0x008A93A8); nl(); nl();
    str("The same details were written to the serial port.", 0x008A93A8); nl();
    if (has_regs) { str("Find the code with:  addr2line -e build/kernel.elf -f <rip>", 0x008A93A8); nl(); }
    nl();
    str("Press R to restart.", 0x00FFFFFF);
    uint64_t last = 0;
    for (;;) {                                                    /* raw PS/2 poll: no interrupts, no drivers */
        if (inb(0x64) & 1) {
            uint8_t sc = inb(0x60);
            if (sc == 0x13 && sc != last) power_reboot();         /* 'R' make code */
            last = sc;
        }
        __asm__ volatile ("pause");
    }
}

__attribute__((noreturn)) void panic_exc(uint64_t vec, uint64_t err, uint64_t rip, uint64_t cs, uint64_t rfl, uint64_t rsp, uint64_t cr2) {
    char m[200];
    ksnprintf(m, sizeof m, "KERNEL PANIC: %s (vector %d) err=0x%lx rip=0x%lx rsp=0x%lx cr2=0x%lx\n", exc_name(vec), (int)vec,
              (unsigned long)err, (unsigned long)rip, (unsigned long)rsp, (unsigned long)cr2);
    serial_puts(m);
    screen(exc_name(vec), "A CPU exception happened inside the kernel.", true, vec, err, rip, cs, rfl, rsp, cr2);
}

__attribute__((noreturn)) void kpanic(const char *msg) {
    serial_puts("KERNEL PANIC: "); serial_puts(msg); serial_puts("\n");
    screen("Kernel panic", msg, false, 0, 0, 0, 0, 0, 0, 0);
}
