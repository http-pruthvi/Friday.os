#include "kernel.h"

/* Kernel panic screen. Draws straight onto the hardware framebuffer with the 8x16 font (no heap, no window manager, no
   off-screen surface: all of that may be what just broke). Press R to restart. For a RIP, run:  addr2line -e build/kernel.elf -f 0xRIP */
extern const uint8_t font8x16[95][16];

extern char __ktext_start[], __ktext_end[];
static int px, py;
const char *panic_note;                  /* set by exception_handler for a kernel stack overflow (guard page hit) */
uint64_t pf_rbp;                           /* set by exception_handler: rbp of the code that faulted */
static uint64_t panic_rbp;                 /* frame pointer to start the backtrace from (set by the caller) */
static char rep[4096]; static int rn;      /* crash report text: no heap, it may be what broke */
static uint64_t bt[12]; static int nbt;
static void rcat(const char *t) { while (*t && rn < (int)sizeof rep - 1) rep[rn++] = *t++; rep[rn] = 0; }
#define RPUT(...) do { char t_[200]; ksnprintf(t_, sizeof t_, __VA_ARGS__); rcat(t_); } while (0)
static bool in_text(uint64_t a) { return a >= (uint64_t)__ktext_start && a < (uint64_t)__ktext_end; }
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

/* ---- postmortem debugger (key D on the panic screen): raw PS/2 keys, hardware framebuffer, no heap of its own. Everything it prints is mirrored to the serial port. ---- */
static uint64_t g_vec, g_err, g_rip, g_cs, g_rfl, g_rsp, g_cr2; static bool g_regs;
static int dbg_top;
static bool saved_flag;
#define BGCOL 0x000E1424
static void dclear(void) { for (int y = dbg_top; y < (int)fb.height; y++) for (int x = 0; x < (int)fb.width; x++) gfx_hw_put(x, y, BGCOL); px = 60; py = dbg_top; }
static void dout(const char *t) {
    serial_puts(t);
    for (; *t; t++) {
        if (*t == '\n') { nl(); if (py > (int)fb.height - 40) dclear(); }
        else ch(*t, 0x00C8CEDC);
    }
}
static const char sc_ascii[0x3A] = { 0,0,'1','2','3','4','5','6','7','8','9','0','-',0,0,0, 'q','w','e','r','t','y','u','i','o','p',0,0,0,0, 'a','s','d','f','g','h','j','k','l',0,0,0,0,0, 'z','x','c','v','b','n','m',',','.',0,0,0,0,' ' };
static bool do_save(void) {
    if (saved_flag) return true;
    saved_flag = true;
    return fs_ready() && fs_write_file(fs_root(), "CRASH.TXT", rep, (uint32_t)rn);
}
static void debugger(void) {
    char line[80]; int ln = 0;
    dclear();
    dout("Friday debugger  (help: m ADDR [N], bt, regs, log, save, reboot, q)\n");
    for (;;) {
        dout("dbg> "); ln = 0;
        for (;;) {                                                      /* read one line */
            while (!(inb(0x64) & 1)) __asm__ volatile ("pause");
            uint8_t sc = inb(0x60);
            if (sc & 0x80) continue;
            if (sc == 0x1C) { dout("\n"); break; }
            if (sc == 0x0E) { if (ln > 0) { ln--; px -= 8; for (int r = 0; r < 16; r++) for (int q = 0; q < 8; q++) gfx_hw_put(px + q, py + r, BGCOL); serial_puts("\b \b"); } continue; }
            if (sc < sizeof sc_ascii && sc_ascii[sc] && ln < (int)sizeof line - 1) { char c[2] = { sc_ascii[sc], 0 }; line[ln++] = c[0]; dout(c); }
        }
        line[ln] = 0;
        char *a1 = line; while (*a1 && *a1 != ' ') a1++;
        char *a2 = a1; if (*a1) { *a1++ = 0; while (*a1 == ' ') a1++; a2 = a1; while (*a2 && *a2 != ' ') a2++; if (*a2) { *a2++ = 0; while (*a2 == ' ') a2++; } }
        char o[200];
        if (!kstrcmp(line, "q")) { dout("back to the panic screen (R restarts)\n"); return; }
        else if (!kstrcmp(line, "reboot")) power_reboot();
        else if (!kstrcmp(line, "help") || line[0] == 0) dout("m ADDR [N]   hex dump (checked against the page tables, up to 128 bytes)\nbt           backtrace with function names (reads KSYMS.TXT from the disk)\nregs         registers at the fault\nlog          end of the kernel log\nsave         write CRASH.TXT\nreboot, q\n");
        else if (!kstrcmp(line, "regs")) {
            if (!g_regs) dout("no register frame (this was a kernel panic call, not a CPU exception)\n");
            else { ksnprintf(o, sizeof o, "vector %d err 0x%lx\nrip 0x%lx cs 0x%lx rflags 0x%lx\nrsp 0x%lx cr2 0x%lx\n", (int)g_vec, (unsigned long)g_err, (unsigned long)g_rip, (unsigned long)g_cs, (unsigned long)g_rfl, (unsigned long)g_rsp, (unsigned long)g_cr2); dout(o); }
        } else if (!kstrcmp(line, "bt")) {
            if (!nbt) dout("no backtrace\n");
            for (int i = 0; i < nbt; i++) { char nm[80]; if (!ksym_lookup(bt[i], nm, sizeof nm)) nm[0] = 0; ksnprintf(o, sizeof o, "#%d 0x%lx %s\n", i, (unsigned long)bt[i], nm); dout(o); }
        } else if (!kstrcmp(line, "m")) {
            uint64_t va; uint64_t n = 64;
            if (!*a1 || !ksym_parse(a1, &va)) { dout("usage: m 0xADDR [bytes]\n"); continue; }
            if (*a2) { uint64_t v2; if (ksym_parse(a2, &v2) && v2 > 0) n = v2; }
            if (n > 128) n = 128;
            if (!mem_va_ok(va, n)) { ksnprintf(o, sizeof o, "0x%lx is not mapped (%lu bytes)\n", (unsigned long)va, (unsigned long)n); dout(o); continue; }
            for (uint64_t i = 0; i < n; i += 16) {
                int k = ksnprintf(o, sizeof o, "%lx:", (unsigned long)(va + i));
                for (uint64_t j = 0; j < 16 && i + j < n; j++) k += ksnprintf(o + k, sizeof o - (size_t)k, " %02x", ((const uint8_t *)va)[i + j]);
                o[k++] = '\n'; o[k] = 0; dout(o);
            }
        } else if (!kstrcmp(line, "log")) {
            unsigned len; const char *lg = klog_text(&len);
            unsigned from = len; int nlines = 0;
            while (from > 0 && nlines < 7) { from--; if (lg[from] == '\n' && from + 1 < len) nlines++; }
            if (from < len && lg[from] == '\n') from++;
            for (unsigned i = from; i < len;) { char b[96]; unsigned k = 0; while (i < len && lg[i] != '\n' && k < sizeof b - 2) b[k++] = lg[i++]; if (i < len && lg[i] == '\n') i++; b[k++] = '\n'; b[k] = 0; dout(b); }
        } else if (!kstrcmp(line, "save")) { dout("saving...\n"); dout(do_save() ? "saved /CRASH.TXT\n" : "could not save\n"); }
        else dout("unknown command (help)\n");
    }
}

__attribute__((noreturn)) static void screen(const char *why, const char *detail, bool has_regs, uint64_t vec, uint64_t err, uint64_t rip,
                                             uint64_t cs, uint64_t rfl, uint64_t rsp, uint64_t cr2) {
    __asm__ volatile ("cli");
    g_regs = has_regs; g_vec = vec; g_err = err; g_rip = rip; g_cs = cs; g_rfl = rfl; g_rsp = rsp; g_cr2 = cr2;
    /* ---- crash report (also sent to the serial port; S saves it as /CRASH.TXT) ---- */
    rn = 0; rep[0] = 0; nbt = 0;
    uint64_t sp0 = has_regs ? rsp : (uint64_t)__builtin_frame_address(0);
    if (has_regs && in_text(rip)) bt[nbt++] = rip;
    for (uint64_t bp = panic_rbp, i = 0; i < 10 && nbt < 12; i++) {                    /* frame-pointer chain, only inside the stack we were on */
        if (bp < sp0 || bp - sp0 > 0x20000 || (bp & 7)) break;
        uint64_t ret = ((uint64_t *)bp)[1], next = ((uint64_t *)bp)[0];
        if (!in_text(ret)) break;
        bt[nbt++] = ret;
        if (next <= bp) break;
        bp = next;
    }
    RPUT("FRIDAY OS CRASH REPORT\nreason: %s\n%s\n", why, detail ? detail : "");
    if (has_regs) RPUT("vector %d  err 0x%lx\nrip 0x%lx  cs 0x%lx  rflags 0x%lx\nrsp 0x%lx  cr2 0x%lx\n", (int)vec, (unsigned long)err, (unsigned long)rip, (unsigned long)cs, (unsigned long)rfl, (unsigned long)rsp, (unsigned long)cr2);
    RPUT("process %d  uptime %u s\nkernel text 0x%lx - 0x%lx\n", sched_current_id(), (unsigned)(ticks / 100), (unsigned long)__ktext_start, (unsigned long)__ktext_end);
    RPUT("backtrace (Terminal: crashlog resolves the names; or addr2line -e build/kernel.elf -f ADDR):\n");
    for (int i = 0; i < nbt; i++) RPUT("  #%d 0x%lx\n", i, (unsigned long)bt[i]);
    if (has_regs && rsp >= 0xFFFF800000000000ULL && (rsp & 7) == 0) {                 /* loose return addresses on the stack (may be stale) */
        RPUT("code addresses found on the stack (may be stale):\n");
        int found = 0;
        for (int i = 0; i < 96 && found < 10; i++) { uint64_t v = ((const uint64_t *)rsp)[i]; if (in_text(v)) { RPUT("  ? 0x%lx\n", (unsigned long)v); found++; } }
    }
    {
        unsigned ln; const char *lg = klog_text(&ln);
        unsigned from = ln > 900 ? ln - 900 : 0;
        RPUT("kernel log tail:\n");
        for (unsigned i = from; i < ln && rn < (int)sizeof rep - 2; i++) rep[rn++] = lg[i] ? lg[i] : ' ';
        rep[rn] = 0;
    }
    serial_puts(rep);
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
    if (nbt) { str("backtrace:", 0x008A93A8); for (int i = 0; i < nbt && i < 5; i++) { str(" ", 0); hex(bt[i], 0x00C8CEDC); } nl(); }
    str("The same details were written to the serial port.", 0x008A93A8); nl();
    if (has_regs) { str("Find the code with:  addr2line -e build/kernel.elf -f <rip>", 0x008A93A8); nl(); }
    nl();
    str("Press R to restart, S to save this report as CRASH.TXT, D for a small debugger.", 0x00FFFFFF);
    nl(); str("(saving talks to the disk driver; if that is what crashed the PC may hang, then use the reset button)", 0x008A93A8);
    dbg_top = py + 60;
    uint64_t last = 0; bool saved = false;
    for (;;) {                                                    /* raw PS/2 poll: no interrupts, no drivers */
        if (inb(0x64) & 1) {
            uint8_t sc = inb(0x60);
            if (sc == 0x13 && sc != last) power_reboot();         /* 'R' make code */
            if (sc == 0x20 && sc != last) debugger();                /* 'D' */
            if (sc == 0x1F && sc != last && !saved) {             /* 'S': write the report */
                saved = true; saved_flag = true;
                nl(); nl(); str("saving...", 0xFFD60A);
                bool ok = fs_ready() && fs_write_file(fs_root(), "CRASH.TXT", rep, (uint32_t)rn);
                nl(); str(ok ? "saved /CRASH.TXT  -  Press R to restart." : "could not save the report.  Press R to restart.", ok ? 0x0030D158 : 0x00FF6B5E);
            }
            last = sc;
        }
        __asm__ volatile ("pause");
    }
}

__attribute__((noreturn)) void panic_exc(uint64_t vec, uint64_t err, uint64_t rip, uint64_t cs, uint64_t rfl, uint64_t rsp, uint64_t cr2) {
    char m[200];
    panic_rbp = pf_rbp;
    ksnprintf(m, sizeof m, "KERNEL PANIC: %s (vector %d) err=0x%lx rip=0x%lx rsp=0x%lx cr2=0x%lx\n", exc_name(vec), (int)vec,
              (unsigned long)err, (unsigned long)rip, (unsigned long)rsp, (unsigned long)cr2);
    serial_puts(m);
    if (panic_note) {
        ksnprintf(m, sizeof m, "%s [guard page hit]\n", panic_note);
        serial_puts(m);
    }
    screen(exc_name(vec), panic_note ? panic_note : "A CPU exception happened inside the kernel.", true, vec, err, rip, cs, rfl, rsp, cr2);
}

__attribute__((noreturn)) void kpanic(const char *msg) {
    panic_rbp = (uint64_t)__builtin_frame_address(0);
    serial_puts("KERNEL PANIC: "); serial_puts(msg); serial_puts("\n");
    screen("Kernel panic", msg, false, 0, 0, 0, 0, 0, 0, 0);
}
