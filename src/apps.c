#include "kernel.h"

/* ====================================================================
 *  Terminal
 * ==================================================================== */
#define T_DCOLS 64
#define T_DROWS 22
#define T_MAXC 160
#define T_MAXR 48
#define T_PAD  8
#define PROMPT "friday> "
#define T_JOBS 4

typedef struct {
    char buf[T_MAXR][T_MAXC];
    int  cols, rows;
    int  row, col;
    char line[T_MAXC];
    int  len;
    tty_t *tty; bool busy; int esc, escn;      /* running Linux program: its tty, and ANSI-escape skipping state */
    char fgcmd[24];                            /* name of the foreground program (shown by jobs / Stopped) */
    struct { tty_t *tty; char cmd[24]; int state; } job[T_JOBS];     /* job control: state 0 free, 1 running in background, 2 stopped */
} term_t;

static void t_newline(term_t *t) {
    t->col = 0;
    if (t->row < t->rows - 1) { t->row++; return; }
    for (int r = 0; r < t->rows - 1; r++)
        for (int c = 0; c < t->cols; c++) t->buf[r][c] = t->buf[r + 1][c];
    for (int c = 0; c < t->cols; c++) t->buf[t->rows - 1][c] = ' ';
}

static term_t *cur_term;                      /* terminal that is running `selftest` */
static void st_out(const char *m);
static bool term_mirror;                      /* `serial on`: copy everything the Terminal prints to the serial port (used by make test) */
static void t_putc(term_t *t, char c) {
    if (term_mirror) { char b[2] = { c, 0 }; serial_puts(b); }
    if (c == '\n') { t_newline(t); return; }
    if (t->col >= t->cols) t_newline(t);
    t->buf[t->row][t->col++] = c;
}

static void t_puts(term_t *t, const char *s) { while (*s) t_putc(t, *s++); }
static void st_out(const char *m) { if (cur_term) t_puts(cur_term, m); }

static void t_prompt(term_t *t) { t_puts(t, PROMPT); t->len = 0; }

/* ---- job control: Ctrl+Z stops the foreground program, `cmd &` starts one in the background, jobs / fg / bg / kill %N ---- */
static int job_free_slot(term_t *t) { for (int i = 0; i < T_JOBS; i++) if (!t->job[i].state) return i; return -1; }

static int job_parse(term_t *t, const char *a, int want_stopped) {           /* "", "2" or "%2" -> slot index or -1 */
    while (*a == ' ') a++;
    if (*a == '%') a++;
    if (*a >= '1' && *a <= '9') { int i = *a - '1'; return (i < T_JOBS && t->job[i].state) ? i : -1; }
    for (int i = T_JOBS - 1; i >= 0; i--) if (t->job[i].state && (!want_stopped || t->job[i].state == 2)) return i;
    return -1;
}

static void job_report(term_t *t, int i, const char *what) {
    char m[80];
    if (t->col) t_newline(t);
    ksnprintf(m, sizeof m, "[%d]+  %s  %s\n", i + 1, what, t->job[i].cmd);
    t_puts(t, m);
}

static void stop_foreground(term_t *t) {
    int j = job_free_slot(t);
    if (j < 0) { t_puts(t, "^Z (no free job slot, program keeps running)\n"); return; }
    lproc_stop(t->tty, true);
    t->job[j].tty = t->tty; t->job[j].state = 2;
    kstrcpy_n(t->job[j].cmd, t->fgcmd, sizeof t->job[j].cmd);
    t->tty = NULL; t->busy = false; t->len = 0; t->esc = 0;
    t_puts(t, "^Z");
    job_report(t, j, "Stopped");
    t_prompt(t);
}

static void job_fg(term_t *t, const char *a) {
    int j = job_parse(t, a, 0);
    if (j < 0) { t_puts(t, "fg: no such job\n"); return; }
    if (t->tty) { kfree(t->tty); t->tty = NULL; }                 /* the idle spare tty is not needed any more */
    t->tty = t->job[j].tty; t->job[j].tty = NULL; t->job[j].state = 0;
    kstrcpy_n(t->fgcmd, t->job[j].cmd, sizeof t->fgcmd);
    lproc_stop(t->tty, false);
    t->busy = true; t->len = 0;
    t_puts(t, t->fgcmd); t_putc(t, '\n');
}

static void job_bg(term_t *t, const char *a) {
    int j = job_parse(t, a, 1);
    if (j < 0 || t->job[j].state != 2) { t_puts(t, "bg: no stopped job\n"); return; }
    lproc_stop(t->job[j].tty, false);
    t->job[j].state = 1;
    char m[80]; ksnprintf(m, sizeof m, "[%d]+  %s &\n", j + 1, t->job[j].cmd); t_puts(t, m);
}

static void job_kill(term_t *t, const char *a) {
    int j = job_parse(t, a, 0);
    if (j < 0) { t_puts(t, "kill: no such job\n"); return; }
    lproc_kill(t->job[j].tty); sched_kill(t->job[j].tty->pid);
    kfree(t->job[j].tty); t->job[j].tty = NULL;
    job_report(t, j, "Killed ");
    t->job[j].state = 0;
}

static void __attribute__((noinline)) stack_hog_rec(int d) { volatile char pad[480]; for (int i = 0; i < 480; i += 8) pad[i] = (char)d; if (d < 34) stack_hog_rec(d + 1); pad[0] = pad[0]; }
static void stack_hog(void *arg) { (void)arg; stack_hog_rec(0); for (;;) schedule(); }         /* 34 x ~500 bytes is just over 16 KiB: the first write below the stack hits the guard page */
static void __attribute__((noinline)) boot_hog_rec(int d) { volatile char pad[480]; for (int i = 0; i < 480; i += 8) pad[i] = (char)d; if (d < 300) boot_hog_rec(d + 1); pad[0] = pad[0]; }   /* 300 x ~500 bytes > 128 KiB */
static void canary_hog(void *arg) { (void)arg; sched_smash_canary(); for (;;) schedule(); }        /* overwrites its own canary; the scheduler notices at the next switch */
static void job_list(term_t *t) {
    bool any = false;
    for (int i = 0; i < T_JOBS; i++) if (t->job[i].state) { any = true; job_report(t, i, t->job[i].state == 2 ? "Stopped" : "Running"); }
    if (!any) t_puts(t, "no jobs\n");
}

/* start a Linux program; returns true when it now owns the terminal (foreground) */
static bool t_launch(term_t *t, const char *path, const char *args, bool bg, const char *label) {
    int slot = -1;
    tty_t *tt;
    if (bg) {
        slot = job_free_slot(t);
        if (slot < 0) { t_puts(t, "too many background jobs (jobs / kill %N)\n"); return false; }
        tt = tty_new();
    } else {
        if (!t->tty) t->tty = tty_new();
        tt = t->tty;
    }
    if (!tt) { t_puts(t, "could not start program\n"); return false; }
    tt->cols = t->cols; tt->rows = t->rows;
    int id = lproc_spawn(path, args, tt);
    if (id < 0) {
        if (bg) kfree(tt);
        t_puts(t, id == -3 ? "not a static x86-64 Linux program\n" : "could not start program\n");
        return false;
    }
    if (bg) {
        t->job[slot].tty = tt; t->job[slot].state = 1;
        kstrcpy_n(t->job[slot].cmd, label, sizeof t->job[slot].cmd);
        char m[48]; ksnprintf(m, sizeof m, "[%d] %d\n", slot + 1, id); t_puts(t, m);
        return false;
    }
    kstrcpy_n(t->fgcmd, label, sizeof t->fgcmd);
    t->busy = true; t->len = 0;
    return true;
}

static void t_exec(term_t *t) {
    char *c = t->line;
    char out[96];
    while (*c == ' ') c++;
    bool bg = false;
    { int n = (int)kstrlen(c); while (n > 0 && c[n - 1] == ' ') c[--n] = 0;
      if (n > 0 && c[n - 1] == '&') { bg = true; c[--n] = 0; while (n > 0 && c[n - 1] == ' ') c[--n] = 0; } }

    if (!*c) {
    } else if (!kstrcmp(c, "serial on") || !kstrcmp(c, "serial off")) { term_mirror = c[7] == 'o' && c[8] == 'n'; t_puts(t, term_mirror ? "serial mirror on\n" : "serial mirror off\n");
    } else if (!kstrcmp(c, "selftest")) { cur_term = t; selftest_run(st_out);
    } else if (!kstrcmp(c, "jobs")) { job_list(t);
    } else if (!kstrncmp(c, "fg", 2) && (c[2] == 0 || c[2] == ' ')) {
        job_fg(t, c + 2);
        if (t->busy) return;
    } else if (!kstrncmp(c, "bg", 2) && (c[2] == 0 || c[2] == ' ')) { job_bg(t, c + 2);
    } else if (!kstrncmp(c, "kill %", 6)) { job_kill(t, c + 5);
    } else if (!kstrncmp(c, "crash", 5) && (c[5] == 0 || c[5] == ' ')) {      /* test the panic screen (really crashes the kernel) */
        const char *k = c[5] ? c + 6 : "ud";
        if (!kstrcmp(k, "msg")) kpanic("Test panic from the Terminal (crash msg).");
        else if (!kstrcmp(k, "pf")) { volatile uint64_t *bad = (volatile uint64_t *)0xFFFF900000000000ULL; *bad = 1; }
        else if (!kstrcmp(k, "df")) __asm__ volatile ("mov $0x10, %%rsp; ud2" ::: "memory");         /* unusable stack: the CPU cannot deliver #UD, so it raises a double fault */
        else if (!kstrcmp(k, "nmistack")) idt_test_nmi_overflow();                                                 /* NMI handler recurses until its own 8 KiB stack is used up */
        else if (!kstrcmp(k, "canary")) sched_spawn("canaryhog", canary_hog, 0, 0, 0, 0, false);
        else if (!kstrcmp(k, "bstack")) boot_hog_rec(0);                                                        /* recurses on the boot thread itself until its 128 KiB stack is used up */
        else if (!kstrcmp(k, "stack")) sched_spawn("stackhog", stack_hog, 0, 0, 0, 0, false);                  /* a kernel thread that recurses until its 16 KiB stack is used up */
        else if (!kstrcmp(k, "div")) __asm__ volatile ("xor %%ecx, %%ecx; mov $1, %%eax; xor %%edx, %%edx; div %%ecx" ::: "eax", "ecx", "edx");
        else __asm__ volatile ("ud2");
    } else if (!kstrncmp(c, "dls ", 4) || !kstrncmp(c, "dcat ", 5) || !kstrncmp(c, "dcp ", 4)) {   /* read-only look at another disk: dls N [/path], dcat N /path, dcp N /path NAME */
        bool ls = c[1] == 'l', cat = c[1] == 'c' && c[2] == 'a';
        const char *a = c + (ls ? 4 : cat ? 5 : 4);
        int dev = 0; bool dig = false;
        while (*a >= '0' && *a <= '9') { dev = dev * 10 + (*a++ - '0'); dig = true; if (dev > 99) break; }
        while (*a == ' ') a++;
        char path[96]; int pl = 0;
        while (*a && *a != ' ' && pl < 95) path[pl++] = *a++;
        path[pl] = 0;
        while (*a == ' ') a++;
        if (!dig || (!ls && !path[0]) || (!ls && !cat && !*a)) t_puts(t, "usage: dls N [/folder]   dcat N /file   dcp N /file NAME   (N from: disks)\n");
        else if (ls) {
            char *lb = kmalloc(8192);
            if (!lb) t_puts(t, "out of memory\n");
            else { int n = md_list(dev, path[0] ? path : "/", lb, 8192); if (n < 0) { t_puts(t, md_error()); t_putc(t, '\n'); } else if (!n) t_puts(t, "(empty)\n"); else t_puts(t, lb); kfree(lb); }
        } else {
            void *fb = NULL; int n = md_read(dev, path, &fb, cat ? 8192 : 16u << 20);
            if (n < 0) { t_puts(t, md_error()); t_putc(t, '\n'); }
            else if (cat) { char *p = fb; for (int i = 0; i < n; i++) { char ch = p[i]; if (ch == '\n' || ch == '\t' || (ch >= 32 && ch < 127)) t_putc(t, ch); else t_putc(t, '.'); } t_putc(t, '\n'); }
            else {
                bool ok = fs_ready() && fs_write_file(fs_root(), a, fb, (uint32_t)n);
                if (ok) ksnprintf(out, sizeof out, "copied %d bytes to /%s\n", n, a);
                else ksnprintf(out, sizeof out, "could not write /%s\n", a);
                t_puts(t, out);
            }
            kfree(fb);
        }
    } else if (!kstrcmp(c, "uidemo")) {
        extern window_t *app_uidemo(int x, int y);
        window_t *dw = app_uidemo(220, 160);
        if (dw) { wm_open(dw); t_puts(t, "opened the UI demo window\n"); } else t_puts(t, "out of memory\n");
    } else if (!kstrcmp(c, "fcache")) {
        { char fb[700]; lproc_fc_dump(fb, sizeof fb); t_puts(t, fb); }
    } else if (!kstrcmp(c, "idle")) {
        ksnprintf(out, sizeof out, "CPU idle: %d%% (time halted in hlt since the previous `idle`, or since boot)\n", cpu_idle_pct()); t_puts(t, out);
    } else if (!kstrcmp(c, "acpi")) {
        { char ab[640]; acpi_describe(ab, sizeof ab); t_puts(t, ab); }
    } else if (!kstrncmp(c, "mouse", 5) && (c[5] == 0 || c[5] == ' ')) {                                 /* PS/2 / USB mouse counters: lost bytes show as resync / timeouts */
        const char *arg = c[5] ? c + 6 : NULL;
        if (arg && !kstrcmp(arg, "trace")) {                        /* move the pointer, then run this: raw numbers of the last events */
            char ln[120]; t_puts(t, "last pointer events (oldest first; 10 ms ticks):\n");
            for (int i = 0; mouse_trace_line(i, ln, sizeof ln); i++) t_puts(t, ln);
        } else if (arg && !kstrcmp(arg, "clear")) { mouse_trace_clear(); t_puts(t, "trace cleared\n"); }
        else { char ms[200]; mouse_stats(ms, sizeof ms); t_puts(t, ms); }
    } else if (!kstrcmp(c, "ps")) {                                  /* every kernel/user thread: id, state, CPU time, priority */
        thread_info_t *ti = kmalloc(sizeof *ti * 64);
        if (!ti) { t_puts(t, "out of memory\n"); }
        else {
            int n = sched_snapshot(ti, 64);
            t_puts(t, "  ID  NAME           STATE      CPU(s)  PRI   KIND\n");
            for (int i = 0; i < n; i++) {
                const char *pr = ti[i].pri < 0 ? "low" : ti[i].pri > 0 ? "high" : "norm";
                ksnprintf(out, sizeof out, "%4d  %-13s  %-9s  %d.%02d  %s  %s\n", ti[i].id, ti[i].name, ti[i].state ? ti[i].state : "?",
                          (int)(ti[i].cpu_ticks / 100), (int)(ti[i].cpu_ticks % 100), pr, ti[i].user ? "user" : "kernel");
                t_puts(t, out);
            }
            kfree(ti);
        }
    } else if (!kstrncmp(c, "peek", 4) && (c[4] == 0 || c[4] == ' ')) {        /* peek [ADDR [N]]: hex dump of kernel/physical-map memory, checked against the page tables; no ADDR continues the last dump */
        static uint64_t pk_next;
        uint64_t va = pk_next, n = 64; const char *q = c + 4;
        while (*q == ' ') q++;
        if (*q) {
            if (!ksym_parse(q, &va)) { t_puts(t, "usage: peek 0xADDRESS [bytes up to 256]\n"); goto peek_done; }
            while (*q && *q != ' ') q++;
            while (*q == ' ') q++;
            if (*q) { if (q[0] == '0' && q[1] == 'x') ksym_parse(q, &n); else { n = 0; for (; *q >= '0' && *q <= '9'; q++) n = n * 10 + (uint64_t)(*q - '0'); } }     /* decimal, or 0x..., count */
        } else if (!va) { t_puts(t, "usage: peek 0xADDRESS [bytes up to 256]\n"); goto peek_done; }
        if (n == 0 || n > 256) n = n ? 256 : 64;
        if (!mem_va_ok(va, n)) { ksnprintf(out, sizeof out, "%lx is not mapped (range of %lu bytes)\n", (unsigned long)va, (unsigned long)n); t_puts(t, out); goto peek_done; }
        for (uint64_t o = 0; o < n; o += 8) {
            char ln[96]; int k = ksnprintf(ln, sizeof ln, "%016lx ", (unsigned long)(va + o));
            for (uint64_t i = 0; i < 8; i++) k += o + i < n ? ksnprintf(ln + k, (int)sizeof ln - k, " %02x", ((volatile uint8_t *)(va + o))[i]) : ksnprintf(ln + k, (int)sizeof ln - k, "   ");
            k += ksnprintf(ln + k, (int)sizeof ln - k, "  ");
            for (uint64_t i = 0; i < 8 && o + i < n; i++) { uint8_t b = ((volatile uint8_t *)(va + o))[i]; ln[k++] = b >= 32 && b < 127 ? (char)b : '.'; }
            ln[k++] = '\n'; ln[k] = 0; t_puts(t, ln);
        }
        pk_next = va + n;
        peek_done: ;
    } else if (!kstrncmp(c, "ksym ", 5)) {                           /* ksym ADDR: which kernel function is that address in */
        uint64_t v; char sy[96];
        if (!ksym_parse(c + 5, &v)) t_puts(t, "usage: ksym 0xADDRESS\n");
        else if (ksym_lookup(v, sy, sizeof sy)) { t_puts(t, sy); t_putc(t, '\n'); }
        else t_puts(t, "no symbol (is /KSYMS.TXT on the disk?)\n");
    } else if (!kstrcmp(c, "crashlog") || !kstrcmp(c, "crashlog clear") || !kstrcmp(c, "crashlog full")) {   /* the report the panic screen saved (S key), with function names */
        fs_dirent_t e;
        if (!fs_ready() || !fs_find(fs_root(), "CRASH.TXT", &e) || e.is_dir) t_puts(t, "no crash report (the panic screen saves one when you press S)\n");
        else if (c[9] == 'c') { t_puts(t, fs_delete(fs_root(), "CRASH.TXT") ? "CRASH.TXT deleted\n" : "could not delete CRASH.TXT\n"); }
        else {
            char *rp = kmalloc(e.size + 1);
            if (rp) {
                int n = fs_read_file(e.cluster, e.size, rp, e.size);
                if (n < 0) n = 0;
                rp[n] = 0;
                char ln[150]; int k = 0;
                for (int i = 0; i <= n; i++) {
                    if (i == n || rp[i] == '\n' || k >= (int)sizeof ln - 80) {
                        ln[k] = 0;
                        if (c[9] != 'f' && !kstrncmp(ln, "kernel log tail", 15)) { t_puts(t, "(kernel log tail left out: crashlog full)\n"); break; }
                        const char *h = NULL;
                        for (int q = 0; ln[q]; q++) if (ln[q] == '0' && ln[q + 1] == 'x' && ((ln[0] == ' ' && ln[1] == ' ' && (ln[2] == '#' || ln[2] == '?')) || !kstrncmp(ln, "rip ", 4))) { h = ln + q; break; }
                        uint64_t v; char sy[80];
                        if (h && ksym_parse(h, &v) && ksym_lookup(v, sy, sizeof sy)) { int l = (int)kstrlen(ln); ksnprintf(ln + l, sizeof ln - (size_t)l, "  %s", sy); }
                        t_puts(t, ln); t_putc(t, '\n'); k = 0;
                        if (i < n && rp[i] != '\n') ln[k++] = rp[i];
                    } else ln[k++] = rp[i];
                }
                kfree(rp);
            }
        }
    } else if (!kstrcmp(c, "cache")) {
        unsigned h, m; disk_cache_stats(&h, &m);
        ksnprintf(out, sizeof out, "block cache: %u hits, %u misses (4 MiB, write-through)\n", h, m); t_puts(t, out);
    } else if (!kstrcmp(c, "help")) {
        t_puts(t, "Commands:\n");
        t_puts(t, "  cache     block cache statistics\n");
        t_puts(t, "  mouse                   mouse driver counters (lost PS/2 bytes, resyncs)\n  crash [ud|pf|df|stack|bstack|nmistack|canary|div|msg]   test the panic screen (stops the OS!); there press S to save /CRASH.TXT\n");
        t_puts(t, "  crashlog [full|clear]   show the saved crash report with function names;  ksym 0xADDR   name an address\n");
        t_puts(t, "  acpi                what the ACPI tables say: CPUs, APICs, HPET\n");
        t_puts(t, "  dls|dcat|dcp N ...  look at another disk read-only (list with: disks)\n");
        t_puts(t, "  jobs|fg|bg|kill %N   job control (Ctrl+Z stops a program, NAME & runs it in the background)\n");
        t_puts(t, "  tabs: Ctrl+Shift+T new, W close, D split/merge, N next (or click the tab bar)\n");
        t_puts(t, "  help      this list\n");
        t_puts(t, "  clear     clear the screen\n");
        t_puts(t, "  ls        list the disk root folder\n");
        t_puts(t, "  cat FILE  show a file in the root folder\n");
        t_puts(t, "  about     system information\n");
        t_puts(t, "  mem       memory usage\n");
        t_puts(t, "  time      current RTC time\n");
        t_puts(t, "  uptime    time since boot\n");
        t_puts(t, "  echo TXT  print TXT\n");
        t_puts(t, "  open APP  open paint|files|notepad|tasks\n");
        t_puts(t, "  reboot    restart the machine\n");
        t_puts(t, "  shutdown  power off\n");
        t_puts(t, "  ip|ping|dns|wget|nslookup  network tools\n  diag                    build id + mouse, USB, network, AI status (copy this when reporting a problem)\n  ai <question>           ask Friday AI (set the key once in the Friday AI app)\n");
        t_puts(t, "  NAME args  run a Linux program from /BIN\n");
        t_puts(t, "  fpkg get URL [NAME]|list|rm NAME  install programs\n");
    } else if (!kstrcmp(c, "ls")) {
        fs_dirent_t ents[48];
        int n = fs_ready() ? fs_list(fs_root(), ents, 48) : -1;
        if (n < 0) t_puts(t, "no filesystem\n");
        for (int k = 0; k < n; k++) {
            if (!kstrcmp(ents[k].name, "..")) continue;
            if (ents[k].is_dir) ksnprintf(out, sizeof out, "  %s/\n", ents[k].name);
            else ksnprintf(out, sizeof out, "  %s  (%lu B)\n", ents[k].name, (unsigned long)ents[k].size);
            t_puts(t, out);
        }
    } else if (!kstrncmp(c, "cat ", 4)) {
        fs_dirent_t e;
        static char fbuf[1025];
        if (!fs_ready() || !fs_find(fs_root(), c + 4, &e) || e.is_dir) t_puts(t, "no such file\n");
        else {
            int got = fs_read_file(e.cluster, e.size, fbuf, 1024);
            for (int k = 0; k < got; k++) {
                char ch = fbuf[k];
                if (ch == '\n') t_putc(t, '\n');
                else if (ch >= 32 && ch < 127) t_putc(t, ch);
            }
            t_putc(t, '\n');
        }
    } else if (!kstrcmp(c, "ip")) {
        char s1[16], s2[16], s3[16];
        if (!net.present) t_puts(t, "no network card (use Intel PRO/1000 in VirtualBox)\n");
        else {
            ksnprintf(out, sizeof out, "mac %02x:%02x:%02x:%02x:%02x:%02x  link %s\n", net.mac[0], net.mac[1], net.mac[2], net.mac[3], net.mac[4], net.mac[5], net.link ? "up" : "down");
            t_puts(t, out);
            if (!net.bound) t_puts(t, "waiting for DHCP...\n");
            else {
                net_ip_str(net.ip, s1); net_ip_str(net.gw, s2); net_ip_str(net.dns, s3);
                ksnprintf(out, sizeof out, "ip %s  gateway %s  dns %s\n", s1, s2, s3);
                t_puts(t, out);
            }
        }
    } else if (!kstrncmp(c, "ping ", 5)) {
        uint32_t ip;
        if (!net_resolve(c + 5, &ip)) t_puts(t, "cannot resolve host\n");
        else {
            char s[16]; net_ip_str(ip, s);
            for (int i = 0; i < 4; i++) {
                int ms = net_ping(ip, 1500);
                if (ms < 0) ksnprintf(out, sizeof out, "request timed out\n");
                else if (ms < 10) ksnprintf(out, sizeof out, "reply from %s: time<10ms\n", s);
                else ksnprintf(out, sizeof out, "reply from %s: time=%dms\n", s, ms);
                t_puts(t, out);
            }
        }
    } else if (!kstrncmp(c, "dns ", 4)) {
        uint32_t ip;
        if (net_parse_ip(c + 4, &ip)) { net.dns = ip; t_puts(t, "dns server set\n"); } else t_puts(t, "usage: dns 8.8.8.8\n");
    } else if (!kstrncmp(c, "fpkg", 4) && (c[4] == 0 || c[4] == ' ')) {
        const char *sub = c + 4; while (*sub == ' ') sub++;
        if (!kstrncmp(sub, "get ", 4)) {
            char url[160], nm[16]; nm[0] = 0;
            kstrcpy_n(url, sub + 4, sizeof url);
            for (char *sp = url; *sp; sp++) if (*sp == ' ') { *sp = 0; kstrcpy_n(nm, sp + 1, sizeof nm); break; }
            if (!nm[0]) {                                           /* default name: last URL component, 8.3-safe */
                const char *ls = url; for (const char *q = url; *q; q++) if (*q == '/') ls = q + 1;
                int k = 0; for (; ls[k] && ls[k] != '?' && k < 8; k++) nm[k] = ls[k];
                nm[k] = 0;
            }
            char msg[80];
            int n = nm[0] ? fpkg_get(url, nm, msg, sizeof msg) : -1;
            if (n > 0) { ksnprintf(out, sizeof out, "installed %s (%d bytes). Run it by typing %s\n", nm, n, nm); t_puts(t, out); }
            else { ksnprintf(out, sizeof out, "fpkg: %s\n", nm[0] ? msg : "give a name"); t_puts(t, out); }
        } else if (!kstrncmp(sub, "rm ", 3)) {
            fs_dirent_t bd;
            sysprot_unlock(1);
            bool ok = fs_ready() && fs_find(fs_root(), "BIN", &bd) && fs_delete(bd.cluster, sub + 3);
            sysprot_unlock(-1);
            t_puts(t, ok ? "removed\n" : "fpkg: not found\n");
        } else if (!kstrcmp(sub, "list")) {
            fs_dirent_t bd, ents[40];
            int cnt = (fs_ready() && fs_find(fs_root(), "BIN", &bd)) ? fs_list(bd.cluster, ents, 40) : 0;
            for (int i = 0; i < cnt; i++) {
                if (ents[i].is_dir) continue;
                ksnprintf(out, sizeof out, "  %s  (%u bytes)\n", ents[i].name, (unsigned)ents[i].size);
                t_puts(t, out);
            }
        } else t_puts(t, "fpkg get URL [NAME] | fpkg list | fpkg rm NAME\n");
    } else if (!kstrncmp(c, "ai ", 3)) {
        static char aibuf[5000];
        t_puts(t, "asking Friday AI...\n");
        bool ok = ai_query(c + 3, aibuf, sizeof aibuf);
        t_puts(t, aibuf); t_puts(t, ok ? "\n" : "\n(see /key and /config in the Friday AI app)\n");
    } else if (!kstrncmp(c, "wget ", 5)) {
        static char page[65536];
        char url[80], host[48], path[64], fname[16];
        kstrcpy_n(url, c + 5, sizeof url);
        fname[0] = 0;
        for (char *sp = url; *sp; sp++) if (*sp == ' ') { *sp = 0; kstrcpy_n(fname, sp + 1, sizeof fname); break; }
        const char *u = url; uint16_t port = 80; bool use_tls = false;
        if (!kstrncmp(u, "http://", 7)) u += 7;
        else if (!kstrncmp(u, "https://", 8)) { u += 8; port = 443; use_tls = true; }
        int hn = 0;
        while (*u && *u != '/' && *u != ':' && hn < 47) host[hn++] = *u++;
        host[hn] = 0;
        if (*u == ':') { u++; port = 0; while (*u >= '0' && *u <= '9') port = (uint16_t)(port * 10 + (*u++ - '0')); }
        kstrcpy_n(path, *u ? u : "/", sizeof path);
        int status;
        t_puts(t, "fetching...\n");
        extern int http_keepalive_reused;
        int reused0 = http_keepalive_reused;
        int n = http_get_ex(host, port, path, page, sizeof page, &status, use_tls);
        if (n < 0) { ksnprintf(out, sizeof out, "failed (%d)%s%s\n", n, use_tls && tls_err[0] ? ": " : "", use_tls ? tls_err : ""); t_puts(t, out); }
        else {
            ksnprintf(out, sizeof out, "HTTP %d, %d bytes%s\n", status, n, http_keepalive_reused != reused0 ? " (kept-alive connection)" : ""); t_puts(t, out);
            if (fname[0] && fs_ready()) {
                bool ok = fs_write_file(fs_root(), fname, page, (uint32_t)n);
                t_puts(t, ok ? "saved to disk\n" : "save failed\n");
            }
            int lines = 0;
            for (int i = 0; i < n && lines < 12; i++) {
                char ch = page[i];
                if (ch == '\n') { t_putc(t, '\n'); lines++; }
                else if (ch >= 32 && ch < 127) t_putc(t, ch);
            }
            t_putc(t, '\n');
        }
    } else if (!kstrncmp(c, "nslookup ", 9)) {
        uint32_t ip;
        if (net_resolve(c + 9, &ip)) { char s[16]; net_ip_str(ip, s); ksnprintf(out, sizeof out, "%s has address %s\n", c + 9, s); }
        else ksnprintf(out, sizeof out, "lookup failed\n");
        t_puts(t, out);
    } else if (!kstrcmp(c, "clear")) {
        for (int r = 0; r < t->rows; r++)
            for (int k = 0; k < t->cols; k++) t->buf[r][k] = ' ';
        t->row = 0;                       /* prompt is printed at the top */
        t->col = 0;
    } else if (!kstrcmp(c, "about")) {
        t_puts(t, "Friday OS 0.5 - 64-bit, mouse-first hobby OS\n");
        ksnprintf(out, sizeof out, "Display: %dx%d\n", (int)fb.width, (int)fb.height);
        t_puts(t, out);
    } else if (!kstrcmp(c, "mem")) {
        ksnprintf(out, sizeof out, "Total %lu MB, free %lu MB\n",
                  (unsigned long)(mem_total_kb() / 1024), (unsigned long)(mem_free_kb() / 1024));
        t_puts(t, out);
    } else if (!kstrcmp(c, "time")) {
        int h, m, s;
        rtc_get(&h, &m, &s);
        ksnprintf(out, sizeof out, "%02d:%02d:%02d (RTC)\n", h, m, s);
        t_puts(t, out);
    } else if (!kstrcmp(c, "uptime")) {
        unsigned long secs = (unsigned long)(ticks / 100);
        ksnprintf(out, sizeof out, "up %lu min %lu s\n", secs / 60, secs % 60);
        t_puts(t, out);
    } else if (!kstrncmp(c, "echo ", 5)) {
        t_puts(t, c + 5);
        t_putc(t, '\n');
    } else if (!kstrcmp(c, "open terminal")) { wm_launch(0);
    } else if (!kstrcmp(c, "open paint"))    { wm_launch(1);
    } else if (!kstrcmp(c, "open about"))    { wm_launch(2);
    } else if (!kstrcmp(c, "open tasks"))    { wm_launch(3);
    } else if (!kstrcmp(c, "open files"))    { wm_launch(4);
    } else if (!kstrcmp(c, "open notepad"))  { wm_launch(5);
    } else if (!kstrcmp(c, "open ai"))       { wm_launch(APP_AI);
    } else if (!kstrcmp(c, "audio")) {
        ksnprintf(out, sizeof out, "sound card: %s\n", audio_name());
        t_puts(t, out);
    } else if (!kstrncmp(c, "bootlog", 7)) {
        unsigned n; const char *lg = klog_text(&n);
        if (!kstrcmp(c, "bootlog save")) {
            t_puts(t, fs_ready() && fs_write_file(fs_root(), "BOOTLOG.TXT", lg, n) ? "saved BOOTLOG.TXT on the disk (copy it to another PC to share)\n" : "could not save BOOTLOG.TXT\n");
        } else {
            char ln[120]; int k = 0;                        /* show the whole log, one line at a time */
            for (unsigned i = 0; i < n; i++) {
                if (lg[i] == '\n' || k >= (int)sizeof ln - 2) { ln[k++] = '\n'; ln[k] = 0; t_puts(t, ln); k = 0; if (lg[i] != '\n') ln[k++] = lg[i]; }
                else ln[k++] = lg[i];
            }
            if (k) { ln[k++] = '\n'; ln[k] = 0; t_puts(t, ln); }
        }
    } else if (!kstrcmp(c, "disks")) {
        disk_scan();
        for (int i = 0; i < disk_count(); i++) {
            ksnprintf(out, sizeof out, "  %d  %s  %u MB%s\n", i, disk_name(i), (unsigned)(disk_sectors(i) >> 11), i == disk_boot_index() ? "   (running from this one)" : "");
            t_puts(t, out);
        }
    } else if (!kstrncmp(c, "install ", 8)) {                       /* test command: install <disk> [user]; the Installer app is the normal way */
        int d = c[8] - '0'; inst_opts_t o; memset(&o, 0, sizeof o);
        kstrcpy_n(o.user, c[9] == ' ' ? c + 10 : "friday", sizeof o.user); o.tz_min = 330;
        if (!inst_begin(d, &o)) { t_puts(t, inst_message()); t_putc(t, '\n'); }
        else {
            int last = -1;
            while (inst_step()) if (inst_percent() / 10 != last) { last = inst_percent() / 10; ksnprintf(out, sizeof out, "install %d%%\n", inst_percent()); serial_puts(out); }
            t_puts(t, inst_message()); t_putc(t, '\n');
        }
    } else if (!kstrcmp(c, "diag")) {                                  /* one screen with everything needed to report a problem from a real PC / VirtualBox */
        char b[300];
        ksnprintf(b, sizeof b, "FRIDAY DIAG  build %s  screen %ux%u  up %us\n", build_id, (unsigned)fb.width, (unsigned)fb.height, (unsigned)(ticks / 100)); t_puts(t, b);
        mouse_stats(b, sizeof b); t_puts(t, b);
        t_puts(t, xhci_info());
        if (!net.present) t_puts(t, "net: no network card\n");
        else { char s1[16]; net_ip_str(net.ip, s1); ksnprintf(b, sizeof b, "net: link %s, %s%s\n", net.link ? "up" : "down", net.bound ? "ip " : "no IP yet", net.bound ? s1 : ""); t_puts(t, b); }
        ai_status(b, sizeof b); t_puts(t, b); t_puts(t, "\n");
    } else if (!kstrcmp(c, "usb")) {
        t_puts(t, xhci_info());
    } else if (!kstrncmp(c, "sysprot", 7)) {
        if (!kstrcmp(c, "sysprot off")) sysprot_set(false);
        else if (!kstrcmp(c, "sysprot on")) sysprot_set(true);
        t_puts(t, sysprot_enabled() ? "system files are protected (boot files, /EFI /boot /LIB /PY, limine.conf, CA.PEM, BUSYBOX, PYTHON3, LUA). 'sysprot off' unlocks until reboot\n"
                                    : "WARNING: system file protection is OFF until reboot ('sysprot on' re-enables)\n");
    } else if (!kstrcmp(c, "tlsinfo")) {
        char tb[96]; ksnprintf(tb, sizeof tb, "TLS 1.3 sessions resumed: %d, last connection resumed: %s", tls_resumed_count, tls_last_resumed ? "yes" : "no");
        t_puts(t, tb); t_puts(t, "\n");
    } else if (!kstrncmp(c, "tlsverify", 9)) {
        if (!kstrcmp(c, "tlsverify off")) tls_verify = false;
        else if (!kstrcmp(c, "tlsverify on")) tls_verify = true;
        t_puts(t, tls_verify ? "HTTPS certificates are checked (tlsverify off disables)\n" : "WARNING: HTTPS certificates are NOT checked\n");
    } else if (!kstrncmp(c, "reboot ", 7) && c[7] >= '1' && c[7] <= '4') { power_reboot_via(c[7] - '0');      /* test hooks: 1 kbd, 2 ACPI, 3 CF9, 4 triple fault */
    } else if (!kstrcmp(c, "reboot"))   { power_reboot();
    } else if (!kstrcmp(c, "shutdown")) { power_shutdown();
    } else {
        char name[48], path[96];
        int n = 0;
        while (c[n] && c[n] != ' ' && n < 47) { name[n] = c[n]; n++; }
        name[n] = 0;
        const char *args = c + n;
        while (*args == ' ') args++;
        if (lproc_find(name, path, sizeof path)) {
            if (t_launch(t, path, args, bg, name)) return;                      /* output arrives via term_poll */
        } else if (lproc_applet(name) && lproc_find("busybox", path, sizeof path)) {        /* BusyBox applet (grep, sed, awk, vi, ...) */
            if (t_launch(t, path, c, bg, name)) return;
        } else {
            ksnprintf(out, sizeof out, "unknown command: %s\n", c);
            t_puts(t, out);
        }
    }
    t_prompt(t);
}

static void term_key(window_t *w, int ch) {
    term_t *t = w->priv;
    if (ch & KEY_CTRL) ch = (ch & 0x1F);                      /* Ctrl+C -> 3, Ctrl+D -> 4, ... */
    if (t->busy) {                                    /* a Linux program owns the keyboard */
        tty_t *tt = t->tty;
        if (ch == 3) { lproc_kill(tt); sched_kill(tt->pid); tt->running = false; t_puts(t, "^C\n"); return; }
        uint32_t lf = tt->lflag ? tt->lflag : 0xA3B;
        if (ch == 26 && (lf & 1)) { stop_foreground(t); return; }       /* Ctrl+Z (ISIG) */
        if (ch == 4 && (lf & 2)) { tt->eof = true; return; }
        if (!(lf & 2)) {                                              /* program put the tty in raw mode: pass keys straight through */
            if (ch == '\b') ch = 127;
            tt->in[tt->ih % sizeof tt->in] = (char)ch; tt->ih++;
            if (lf & 8) t_putc(t, (char)ch);
            return;
        }
        if (ch == '\n') {
            t_newline(t);
            for (int i = 0; i < t->len; i++) { tt->in[tt->ih % sizeof tt->in] = t->line[i]; tt->ih++; }
            tt->in[tt->ih % sizeof tt->in] = '\n'; tt->ih++;
            t->len = 0;
        } else if (ch == '\b') {
            if (t->len > 0 && t->col > 0) { t->len--; t->col--; t->buf[t->row][t->col] = ' '; }
        } else if (ch >= 32 && ch < 127 && t->len < t->cols - 1) { t->line[t->len++] = (char)ch; t_putc(t, (char)ch); }
        return;
    }
    if (ch == '\n') {
        t->line[t->len] = 0;
        t_newline(t);
        t_exec(t);
    } else if (ch == '\b') {
        if (t->len > 0) {
            t->len--;
            if (t->col == 0) { if (t->row > 0) { t->row--; t->col = t->cols; } }
            t->col--;
            t->buf[t->row][t->col] = ' ';
        }
    } else if (ch >= 32 && ch < 127 && t->len < t->cols - (int)sizeof(PROMPT)) {
        t->line[t->len++] = (char)ch;
        t_putc(t, (char)ch);
    }
}

static void term_draw(window_t *w, int cx, int cy) {
    term_t *t = w->priv;
    int cw = w->w - 2, ch = w->h - TITLE_H - 1;
    gfx_fill_rect(cx, cy, cw, ch, 0x000F1218);
    gfx_fill_rect(cx, cy, cw, 1, 0x001C212B);
    for (int r = 0; r < t->rows; r++) {
        bool prompt = !kstrncmp(t->buf[r], PROMPT, sizeof(PROMPT) - 1);
        bool banner = r == 0;
        for (int c = 0; c < t->cols; c++) {
            char chh = t->buf[r][c];
            if (chh == ' ') continue;
            uint32_t col = banner ? COL_GREEN : prompt ? (c < (int)sizeof(PROMPT) - 1 ? COL_CYAN : 0x00F5F5F7) : 0x00AEB6C4;
            gfx_draw_char(cx + T_PAD + c * 8, cy + T_PAD + r * 16, chh, col, GFX_TRANSPARENT);
        }
    }
    if ((ticks / 50) % 2 == 0) {
        int col = t->col < t->cols ? t->col : t->cols - 1;
        gfx_rrect(cx + T_PAD + col * 8, cy + T_PAD + t->row * 16 + 1, 8, 14, 2, COL_CYAN, 210);
    }
}

/* move everything a program wrote into the screen buffer (minimal ANSI handling) */
static bool t_drain(term_t *t, tty_t *tt) {
    bool ch = false;
    while (tt->ot != tt->oh) {
        char c = tt->out[tt->ot % sizeof tt->out];
        tt->ot++;
        ch = true;
        if (t->esc == 1) { t->esc = (c == '[') ? 2 : 0; t->escn = 0; continue; }          /* minimal ANSI: cursor left/right, erase line */
        if (t->esc == 2) {
            if (c >= '0' && c <= '9') { t->escn = t->escn * 10 + (c - '0'); continue; }
            if (c == ';' || c == '?') continue;
            if (c >= '@' && c <= '~') {
                int n = t->escn ? t->escn : 1;
                if (c == 'D') { t->col -= n; if (t->col < 0) t->col = 0; }
                else if (c == 'C') { t->col += n; if (t->col > t->cols - 1) t->col = t->cols - 1; }
                else if (c == 'K') for (int x = t->col; x < t->cols; x++) t->buf[t->row][x] = ' ';
                t->esc = 0;
            }
            continue;
        }
        if (c == 27) { t->esc = 1; continue; }
        if (c == '\r') { t->col = 0; continue; }
        if (c == '\b') { if (t->col > 0) t->col--; continue; }
        if (c == 7) continue;
        if (c == '\t') { do t_putc(t, ' '); while (t->col % 8); continue; }
        if ((unsigned char)c >= 32 || c == '\n') t_putc(t, c);
    }
    return ch;
}

/* the prompt line the user was typing is redrawn after background output */
static void t_redraw_prompt(term_t *t) {
    int n = t->len;
    if (t->col) t_newline(t);
    t_puts(t, PROMPT);
    for (int i = 0; i < n; i++) t_putc(t, t->line[i]);
    t->len = n;
}

static bool term_poll(window_t *w) {
    term_t *t = w->priv;
    bool ch = false;
    if (t->tty) {
        tty_t *tt = t->tty;
        ch = t_drain(t, tt);
        if (t->busy && !tt->running && tt->ot == tt->oh) {
            char m[40];
            if (t->col) t_putc(t, '\n');
            ksnprintf(m, sizeof m, "[exit %d]\n", tt->status);
            t_puts(t, m);
            t->busy = false;
            t_prompt(t);
            ch = true;
        }
    }
    for (int i = 0; i < T_JOBS; i++) {                      /* background / stopped jobs */
        tty_t *jt = t->job[i].tty;
        if (!t->job[i].state || !jt) continue;
        if (jt->ot != jt->oh) {
            if (!t->busy && t->col) t_newline(t);           /* do not glue its output to the half-typed line */
            t_drain(t, jt);
            if (!t->busy) t_redraw_prompt(t);
            ch = true;
        }
        if (!jt->running && jt->ot == jt->oh) {
            char m[80];
            if (!t->busy && t->col) t_newline(t);
            ksnprintf(m, sizeof m, "[%d]+  Done (exit %d)  %s\n", i + 1, jt->status, t->job[i].cmd);
            t_puts(t, m);
            kfree(jt); t->job[i].tty = NULL; t->job[i].state = 0;
            if (!t->busy) t_redraw_prompt(t);
            ch = true;
        }
    }
    return ch;
}

static void term_resize(window_t *w, int cw, int ch) {
    term_t *t = w->priv;
    int nc = (cw - 2 * T_PAD) / 8, nr = (ch - 2 * T_PAD) / 16;
    if (nc < 20) nc = 20;
    if (nc > T_MAXC) nc = T_MAXC;
    if (nr < 4) nr = 4;
    if (nr > T_MAXR) nr = T_MAXR;
    if (t->row >= nr) {                                   /* shrinking: keep the bottom (the prompt) in view */
        int d = t->row - nr + 1;
        for (int r = 0; r + d < T_MAXR; r++) memcpy(t->buf[r], t->buf[r + d], T_MAXC);
        for (int r = T_MAXR - d; r < T_MAXR; r++) memset(t->buf[r], ' ', T_MAXC);
        t->row -= d;
    }
    if (t->col > nc) t->col = nc;
    t->cols = nc; t->rows = nr;
    if (t->tty) { t->tty->cols = nc; t->tty->rows = nr; }
}

static void term_destroy(window_t *w) {
    term_t *t = w->priv;
    if (t->tty) { if (t->busy) { lproc_kill(t->tty); sched_kill(t->tty->pid); } kfree(t->tty); }
    for (int i = 0; i < T_JOBS; i++)
        if (t->job[i].state && t->job[i].tty) { lproc_kill(t->job[i].tty); sched_kill(t->job[i].tty->pid); kfree(t->job[i].tty); }
}

static window_t *alloc_window(int x, int y, int w, int h, const char *title) {
    window_t *win = kzalloc(sizeof *win);
    if (!win) return NULL;
    win->x = x; win->y = y; win->w = w; win->h = h;
    kstrcpy_n(win->title, title, sizeof win->title);
    return win;
}

/* ---- tabs and split view: the window owns up to T_TABS terminals; the old single-terminal callbacks are reused by
 *      pointing w->priv (and a temporary w->w / w->h) at one of them while it draws, reads keys or polls ---- */
#define T_TABS 4
#define TB_H   24
#define TAB_W  96
typedef struct { term_t *t[T_TABS]; int n, pane[2], focus; bool split; } tabs_t;

static term_t *term_new(void) {
    term_t *t = kzalloc(sizeof *t);
    if (!t) return NULL;
    t->cols = T_DCOLS; t->rows = T_DROWS;
    for (int r = 0; r < T_MAXR; r++)
        for (int c = 0; c < T_MAXC; c++) t->buf[r][c] = ' ';
    t_puts(t, "Friday OS 0.5  -  type 'help' for commands\n");
    t_prompt(t);
    return t;
}

static term_t *tw_first(window_t *w) { return ((tabs_t *)w->priv)->t[0]; }

static int tw_focus_tab(const tabs_t *s) { return s->pane[s->split ? s->focus : 0]; }

/* pixel rectangle of pane p inside the content area (below the tab bar) */
static void tw_rect(const window_t *w, const tabs_t *s, int p, int *x, int *y, int *pw, int *ph) {
    int cw = w->w - 2, ch = w->h - TITLE_H - 1;
    *y = TB_H; *ph = ch - TB_H;
    if (!s->split) { *x = 0; *pw = cw; return; }
    int half = (cw - 2) / 2;
    *x = p ? cw - half : 0; *pw = half;
}

static void tw_layout(window_t *w) {                    /* tell every terminal how many columns/rows it gets */
    tabs_t *s = w->priv;
    int ow = w->w, oh = w->h;
    for (int i = 0; i < s->n; i++) {
        int pw, ph, x, y, p = 0;
        if (s->split && s->pane[1] == i) p = 1;
        tw_rect(w, s, p, &x, &y, &pw, &ph);
        w->priv = s->t[i];
        term_resize(w, pw, ph);
    }
    w->priv = s; w->w = ow; w->h = oh;
}

static void tw_resize(window_t *w, int cw, int ch) { (void)cw; (void)ch; tw_layout(w); }

static void tw_fix_panes(tabs_t *s) {
    if (s->pane[0] >= s->n) s->pane[0] = 0;
    if (!s->split || s->n < 2) { s->split = false; s->focus = 0; return; }
    if (s->pane[1] >= s->n || s->pane[1] == s->pane[0]) s->pane[1] = (s->pane[0] + 1) % s->n;
}

static void tw_add(window_t *w) {
    tabs_t *s = w->priv;
    if (s->n >= T_TABS) return;
    term_t *t = term_new();
    if (!t) return;
    s->t[s->n] = t;
    int idx = s->n++;
    if (s->split) { s->pane[s->focus] = idx; } else s->pane[0] = idx;
    tw_fix_panes(s);
    tw_layout(w);
}

static void tw_free_term(window_t *w, tabs_t *s, term_t *t) {
    w->priv = t; term_destroy(w); w->priv = s;
    kfree(t);
}

static void tw_close(window_t *w, int i) {
    tabs_t *s = w->priv;
    if (s->n <= 1) { w->close_req = true; return; }                     /* closing the last tab closes the window */
    tw_free_term(w, s, s->t[i]);
    for (int k = i; k + 1 < s->n; k++) s->t[k] = s->t[k + 1];
    s->n--;
    for (int p = 0; p < 2; p++) { if (s->pane[p] > i) s->pane[p]--; else if (s->pane[p] == i) s->pane[p] = i < s->n ? i : s->n - 1; }
    tw_fix_panes(s);
    tw_layout(w);
}

static void tw_toggle_split(window_t *w) {
    tabs_t *s = w->priv;
    if (s->split) { s->pane[0] = tw_focus_tab(s); s->split = false; s->focus = 0; }
    else {
        if (s->n < 2) tw_add(w);
        if (s->n < 2) return;
        s->split = true; s->focus = 0;
        s->pane[1] = (s->pane[0] + 1) % s->n;
    }
    tw_fix_panes(s);
    tw_layout(w);
}

static void tw_select(window_t *w, int i) {                        /* show tab i in the focused pane */
    tabs_t *s = w->priv;
    if (!s->split) { s->pane[0] = i; return; }
    int f = s->focus;
    if (s->pane[1 - f] == i) s->pane[1 - f] = s->pane[f];         /* already in the other pane: swap them */
    s->pane[f] = i;
    tw_layout(w);
}

static void tw_draw(window_t *w, int cx, int cy) {
    tabs_t *s = w->priv;
    int cw = w->w - 2;
    gfx_fill_rect(cx, cy, cw, TB_H, 0x00181C25);
    int shown[T_TABS] = {0};
    shown[s->pane[0]] = 1; if (s->split) shown[s->pane[1]] = 2;
    for (int i = 0; i < s->n; i++) {
        int x = cx + 6 + i * TAB_W;
        bool foc = i == tw_focus_tab(s);
        gfx_rrect(x, cy + 3, TAB_W - 4, TB_H - 3, 6, foc ? 0x000F1218 : shown[i] ? 0x00262C38 : 0x00202531, 255);
        char lb[24]; ksnprintf(lb, sizeof lb, "Shell %d", i + 1);
        gfx_text(&font_sm, x + 10, cy + 8, lb, foc ? COL_CYAN : 0x00AEB6C4);
        gfx_text(&font_sm, x + TAB_W - 22, cy + 8, "x", 0x00808896);
    }
    if (s->n < T_TABS) gfx_text(&font_ub, cx + 12 + s->n * TAB_W, cy + 5, "+", COL_CYAN);
    gfx_text(&font_sm, cx + cw - 52, cy + 8, s->split ? "Merge" : "Split", COL_CYAN);
    int ow = w->w, oh = w->h, rx[2], ry[2], rw[2], rh[2];
    for (int p = 0; p < 2; p++) tw_rect(w, s, p, &rx[p], &ry[p], &rw[p], &rh[p]);      /* before w->w is temporarily changed */
    for (int p = 0; p < (s->split ? 2 : 1); p++) {
        int x = rx[p], y = ry[p], pw = rw[p], ph = rh[p];
        w->priv = s->t[s->pane[p]]; w->w = pw + 2; w->h = ph + TITLE_H + 1;
        term_draw(w, cx + x, cy + y);
        if (s->split && p == s->focus) gfx_fill_rect(cx + x, cy + y, pw, 2, COL_CYAN);       /* focus marker */
    }
    w->priv = s; w->w = ow; w->h = oh;
    if (s->split) { int x, y, pw, ph; tw_rect(w, s, 0, &x, &y, &pw, &ph); gfx_fill_rect(cx + x + pw, cy + TB_H, 2, ph, 0x002A3040); }
}

static void tw_key(window_t *w, int ch) {
    tabs_t *s = w->priv;
    if ((ch & KEY_CTRL) && kbd_shift_down()) {                          /* Ctrl+Shift+T / W / D / N: tab and split control */
        int l = (ch & 0xFF) | 0x20;
        if (l == 't') { tw_add(w); return; }
        if (l == 'w') { tw_close(w, tw_focus_tab(s)); return; }
        if (l == 'd') { tw_toggle_split(w); return; }
        if (l == 'n') { if (s->split) s->focus ^= 1; else s->pane[0] = (s->pane[0] + 1) % s->n; return; }
    }
    w->priv = s->t[tw_focus_tab(s)];
    term_key(w, ch);
    w->priv = s;
}

static void tw_mouse(window_t *w, int lx, int ly, int buttons, int ev) {
    tabs_t *s = w->priv;
    if (ev != 1 || !(buttons & 1)) return;
    int cw = w->w - 2;
    if (ly < TB_H) {
        if (lx >= cw - 60) { tw_toggle_split(w); return; }
        int i = (lx - 6) / TAB_W;
        if (lx >= 6 && i < s->n) {
            if (lx - 6 - i * TAB_W >= TAB_W - 26) tw_close(w, i); else tw_select(w, i);
        } else if (i == s->n && s->n < T_TABS) tw_add(w);
        return;
    }
    if (s->split) { int x, y, pw, ph; tw_rect(w, s, 0, &x, &y, &pw, &ph); s->focus = lx >= x + pw ? 1 : 0; }
}

static bool tw_poll(window_t *w) {
    tabs_t *s = w->priv;
    bool ch = false;
    for (int i = 0; i < s->n; i++) { w->priv = s->t[i]; if (term_poll(w)) ch = true; }
    w->priv = s;
    return ch;
}

static void tw_destroy(window_t *w) {
    tabs_t *s = w->priv;
    for (int i = 0; i < s->n; i++) tw_free_term(w, s, s->t[i]);
    s->n = 0;
}

window_t *app_terminal(int x, int y) {
    window_t *w = alloc_window(x, y, T_DCOLS * 8 + 2 * T_PAD + 2, T_DROWS * 16 + 2 * T_PAD + TB_H + TITLE_H + 1, "Terminal");
    if (!w) return NULL;
    tabs_t *s = kzalloc(sizeof *s);
    if (!s) { kfree(w); return NULL; }
    s->t[0] = term_new();
    if (!s->t[0]) { kfree(s); kfree(w); return NULL; }
    s->n = 1;
    w->priv = s;
    w->resize = tw_resize; w->minw = 300; w->minh = 160 + TB_H;
    w->draw = tw_draw;
    w->key = tw_key;
    w->mouse = tw_mouse;
    w->poll = tw_poll;
    w->destroy = tw_destroy;
    return w;
}

window_t *app_terminal_cmd(int x, int y, const char *cmd) {
    window_t *w = app_terminal(x, y);
    if (!w) return NULL;
    term_t *t = tw_first(w);
    t_puts(t, cmd); t_putc(t, '\n');
    kstrcpy_n(t->line, cmd, sizeof t->line);
    t_exec(t);
    return w;
}

/* ====================================================================
 *  Paint (mouse-first drawing app)
 * ==================================================================== */
#define P_W    520                 /* start size */
#define P_H    320
#define PMAX_W 1280                /* canvas buffer (the window can be resized up to this) */
#define PMAX_H 720
#define P_TOOL 42
#define P_NCOL 8

static const uint32_t palette[P_NCOL] = {
    0x001D1D1F, 0x00FFFFFF, 0x00FF453A, 0x00FF9F0A,
    0x00FFD60A, 0x0034C759, 0x000A84FF, 0x00BF5AF2,
};
static const int brush_r[3] = { 1, 3, 6 };

typedef struct {
    uint32_t *canvas;           /* PMAX_W x PMAX_H, stride PMAX_W; only cw x ch is shown */
    int cw, ch;
    int color, size;
    bool erase;
    int last_x, last_y;
    char msg[28];
    uint64_t msg_until;
} paint_t;

static void paint_clear(paint_t *p) {
    for (int i = 0; i < PMAX_W * PMAX_H; i++) p->canvas[i] = 0x00FFFFFF;
}

static void stamp(paint_t *p, int x, int y, uint32_t c) {
    int r = brush_r[p->size];
    for (int dy = -r; dy <= r; dy++)
        for (int dx = -r; dx <= r; dx++) {
            if (dx * dx + dy * dy > r * r + r) continue;
            int px = x + dx, py = y + dy;
            if (px >= 0 && py >= 0 && px < p->cw && py < p->ch) p->canvas[py * PMAX_W + px] = c;
        }
}

static void stroke(paint_t *p, int x0, int y0, int x1, int y1, uint32_t c) {
    int dx = x1 - x0, dy = y1 - y0;
    int steps = (dx < 0 ? -dx : dx) > (dy < 0 ? -dy : dy) ? (dx < 0 ? -dx : dx) : (dy < 0 ? -dy : dy);
    if (steps == 0) { stamp(p, x0, y0, c); return; }
    for (int i = 0; i <= steps; i++)
        stamp(p, x0 + dx * i / steps, y0 + dy * i / steps, c);
}

/* toolbar layout */
#define SW_X(i)   (14 + (i) * 29)
#define SZ_X(i)   (262 + (i) * 26)
#define ERASE_X   344
#define CLEAR_X   398
#define SAVE_X    454

static void paint_save(paint_t *p) {
    int W = p->cw, H = p->ch;
    int rowb = (W * 3 + 3) & ~3;
    uint32_t sz = 54 + (uint32_t)(rowb * H);
    uint8_t *b = kmalloc(sz);
    if (!b) { kstrcpy_n(p->msg, "out of memory", sizeof p->msg); return; }
    for (uint32_t i = 0; i < 54; i++) b[i] = 0;
    b[0] = 'B'; b[1] = 'M';
    b[2] = (uint8_t)sz; b[3] = (uint8_t)(sz >> 8); b[4] = (uint8_t)(sz >> 16); b[5] = (uint8_t)(sz >> 24);
    b[10] = 54; b[14] = 40;
    b[18] = (uint8_t)W; b[19] = (uint8_t)(W >> 8);
    b[22] = (uint8_t)H; b[23] = (uint8_t)(H >> 8);
    b[26] = 1; b[28] = 24;
    uint8_t *o = b + 54;
    for (int y = H - 1; y >= 0; y--) {
        for (int x = 0; x < W; x++) {
            uint32_t c = p->canvas[y * PMAX_W + x];
            *o++ = (uint8_t)c; *o++ = (uint8_t)(c >> 8); *o++ = (uint8_t)(c >> 16);
        }
        for (int k = W * 3; k < rowb; k++) *o++ = 0;
    }
    bool ok = fs_ready() && fs_write_file(fs_root(), "PAINT.BMP", b, sz);
    kfree(b);
    kstrcpy_n(p->msg, ok ? "Saved PAINT.BMP" : "Save failed", sizeof p->msg);
    p->msg_until = ticks + 300;
}

static void paint_resize(window_t *w, int cw, int ch) {
    paint_t *p = w->priv;
    p->cw = cw < PMAX_W ? cw : PMAX_W;
    p->ch = ch - P_TOOL < PMAX_H ? ch - P_TOOL : PMAX_H;
    if (p->ch < 1) p->ch = 1;
}

static void paint_mouse(window_t *w, int lx, int ly, int buttons, int ev) {
    paint_t *p = w->priv;
    if (ly < P_TOOL) {
        if (ev != 1) return;
        for (int i = 0; i < P_NCOL; i++)
            if (lx >= SW_X(i) - 2 && lx < SW_X(i) + 26 && ly >= 6 && ly < 36) { p->color = i; p->erase = false; }
        for (int i = 0; i < 3; i++) if (lx >= SZ_X(i) && lx < SZ_X(i) + 24 && ly >= 9 && ly < 33) p->size = i;
        if (lx >= ERASE_X && lx < ERASE_X + 48 && ly >= 9 && ly < 33) p->erase = !p->erase;
        if (lx >= CLEAR_X && lx < CLEAR_X + 50 && ly >= 9 && ly < 33) paint_clear(p);
        if (lx >= SAVE_X && lx < SAVE_X + 50 && ly >= 9 && ly < 33) paint_save(p);
        return;
    }
    if (ev == 2) return;
    uint32_t col = (p->erase || (buttons & 2)) ? 0x00FFFFFF : palette[p->color];   /* right button erases too */
    int cx = lx, cy = ly - P_TOOL;
    if (ev == 1) { p->last_x = cx; p->last_y = cy; }
    if (buttons) stroke(p, p->last_x, p->last_y, cx, cy, col);
    p->last_x = cx; p->last_y = cy;
}

static void pbtn(int x, int y, int w, const char *t, bool on) {
    gfx_rrect(x, y, w, 24, 7, on ? COL_ACC : 0x00FFFFFF, 255);
    if (!on) gfx_rrect_border(x, y, w, 24, 7, 0x00000000, 36);
    gfx_text_c(&font_ub, x + w / 2, y + 5, t, on ? 0x00FFFFFF : COL_INK);
}

static void paint_draw(window_t *w, int cx, int cy) {
    paint_t *p = w->priv;
    for (int j = 0; j < p->ch; j++) gfx_blit(cx, cy + P_TOOL + j, p->cw, 1, p->canvas + j * PMAX_W);
    gfx_fill_rect(cx, cy, p->cw, P_TOOL, COL_SIDEBAR);
    gfx_fill_rect(cx, cy + P_TOOL - 1, p->cw, 1, COL_LINE);
    for (int i = 0; i < P_NCOL; i++) {
        int x = cx + SW_X(i) + 12, y = cy + 21;
        if (i == p->color && !p->erase) gfx_circle(x, y, 14, COL_ACC, 255);
        gfx_circle(x, y, 11, 0x00FFFFFF, 255);
        gfx_circle(x, y, 10, palette[i], 255);
        if (i == 1) gfx_rrect_border(x - 10, y - 10, 20, 20, 10, 0x00000000, 50);
    }
    for (int i = 0; i < 3; i++) {
        int x = cx + SZ_X(i);
        gfx_rrect(x, cy + 9, 24, 24, 7, i == p->size ? COL_PILL : 0x00FFFFFF, 255);
        gfx_circle(x + 12, cy + 21, brush_r[i] + 1, COL_INK, 255);
    }
    pbtn(cx + ERASE_X, cy + 9, 48, "Erase", p->erase);
    pbtn(cx + CLEAR_X, cy + 9, 50, "Clear", false);
    pbtn(cx + SAVE_X, cy + 9, 50, "Save", false);
    if (p->msg[0] && ticks < p->msg_until) {
        int mw = gfx_text_w(&font_ui, p->msg) + 24;
        gfx_rrect(cx + p->cw / 2 - mw / 2, cy + P_TOOL + p->ch - 40, mw, 28, 14, 0x00000000, 190);
        gfx_text_c(&font_ui, cx + p->cw / 2, cy + P_TOOL + p->ch - 33, p->msg, 0x00FFFFFE);
    }
}

static void paint_destroy(window_t *w) {
    paint_t *p = w->priv;
    kfree(p->canvas);
}

window_t *app_paint(int x, int y) {
    window_t *w = alloc_window(x, y, P_W + 2, P_TOOL + P_H + TITLE_H + 1, "Paint");
    if (!w) return NULL;
    paint_t *p = kzalloc(sizeof *p);
    uint32_t *canvas = kmalloc((size_t)PMAX_W * PMAX_H * 4);
    if (!p || !canvas) { kfree(p); kfree(canvas); kfree(w); return NULL; }
    p->canvas = canvas;
    p->color = 0; p->size = 1; p->cw = P_W; p->ch = P_H;
    paint_clear(p);
    w->priv = p;
    w->draw = paint_draw;
    w->mouse = paint_mouse;
    w->destroy = paint_destroy;
    w->resize = paint_resize; w->minw = P_W; w->minh = P_TOOL + 160;
    return w;
}

/* ====================================================================
 *  About
 * ==================================================================== */
static void about_draw(window_t *w, int cx, int cy) {
    int cw = w->w - 2, ch = w->h - TITLE_H - 1;
    gfx_fill_rect(cx, cy, cw, ch, COL_WIN);
    gfx_rrect_v(cx + 20, cy + 18, 56, 56, 14, 0x0064D2FF, COL_ACC, 255);
    gfx_text_c(&font_big, cx + 48, cy + 29, "F", 0x00FFFFFE);
    gfx_text(&font_med, cx + 92, cy + 22, "Friday OS", COL_INK);
    gfx_text(&font_ui, cx + 92, cy + 48, "Version 0.5  -  mouse-first 64-bit OS", COL_INK2);
    gfx_fill_rect(cx + 20, cy + 90, cw - 40, 1, COL_LINE);

    char line[64];
    int y = cy + 104;
    static const char *keys[4] = { "Display", "Memory", "Uptime", "Boot" };
    unsigned long secs = (unsigned long)(ticks / 100);
    ksnprintf(line, sizeof line, "%dx%d", gfx_screen_w(), gfx_screen_h());
    char vals[4][40];
    kstrcpy_n(vals[0], line, 40);
    ksnprintf(vals[1], 40, "%lu / %lu MB free", (unsigned long)(mem_free_kb() / 1024), (unsigned long)(mem_total_kb() / 1024));
    ksnprintf(vals[2], 40, "%lu min %lu s", secs / 60, secs % 60);
    kstrcpy_n(vals[3], "Limine / UEFI", 40);
    for (int i = 0; i < 4; i++, y += 22) {
        gfx_text(&font_ub, cx + 20, y, keys[i], COL_INK);
        gfx_text(&font_ui, cx + 110, y, vals[i], COL_INK2);
    }
}

window_t *app_about(int x, int y) {
    window_t *w = alloc_window(x, y, 380, 214 + TITLE_H, "About Friday OS");
    if (!w) return NULL;
    w->draw = about_draw;
    return w;
}
