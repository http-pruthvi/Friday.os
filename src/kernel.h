#ifndef KERNEL_H
#define KERNEL_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

/* ---- port I/O ---- */
static inline void outb(uint16_t port, uint8_t v) {
    __asm__ volatile ("outb %0, %1" : : "a"(v), "Nd"(port));
}
static inline void outw(uint16_t port, uint16_t v) {
    __asm__ volatile ("outw %0, %1" : : "a"(v), "Nd"(port));
}
static inline void outl(uint16_t port, uint32_t v) {
    __asm__ volatile ("outl %0, %1" : : "a"(v), "Nd"(port));
}
static inline uint32_t inl(uint16_t port) {
    uint32_t v;
    __asm__ volatile ("inl %1, %0" : "=a"(v) : "Nd"(port));
    return v;
}
static inline uint16_t inw(uint16_t port) {
    uint16_t v;
    __asm__ volatile ("inw %1, %0" : "=a"(v) : "Nd"(port));
    return v;
}
static inline uint8_t inb(uint16_t port) {
    uint8_t v;
    __asm__ volatile ("inb %1, %0" : "=a"(v) : "Nd"(port));
    return v;
}
static inline void io_wait(void) { outb(0x80, 0); }

/* ---- interrupt-flag helpers (cheap critical sections on a single CPU) ---- */
static inline uint64_t irq_save(void) {
    uint64_t f;
    __asm__ volatile ("pushfq; pop %0; cli" : "=r"(f) : : "memory");
    return f;
}
static inline void irq_restore(uint64_t f) {
    if (f & 0x200) __asm__ volatile ("sti" : : : "memory");
}

/* ---- freestanding libc basics (kernel.c) ---- */
void *memcpy(void *d, const void *s, size_t n);
void *memset(void *p, int c, size_t n);
void *memmove(void *d, const void *s, size_t n);
int   memcmp(const void *a, const void *b, size_t n);

/* ---- memory (mem.c) ---- */
struct limine_memmap_response;
void   mem_init(uint64_t hhdm_offset, struct limine_memmap_response *mm);
void  *pmm_alloc_contig(size_t pages);          /* returns HHDM virtual address */
void   pmm_free(void *virt, size_t pages);
uint64_t mem_hhdm(void);
bool   mem_va_ok(uint64_t va, uint64_t len);     /* all of [va, va+len) is mapped (page-table walk; for debugging reads) */
uint64_t mem_total_kb(void);
uint64_t mem_free_kb(void);
void  *kmalloc(size_t n);
void  *kzalloc(size_t n);
void   kfree(void *p);

/* ---- strings / formatting / misc (util.c) ---- */
size_t kstrlen(const char *s);
int    kstrcmp(const char *a, const char *b);
int    kstrncmp(const char *a, const char *b, size_t n);
void   kstrcpy_n(char *dst, const char *src, size_t n);
int    ksnprintf(char *buf, size_t n, const char *fmt, ...);
void   rtc_get(int *h, int *m, int *s);
void   rtc_date(int *y, int *mo, int *d);
void   power_reboot(void);
void   power_shutdown(void);
int    selftest_run(void (*output)(const char *));   /* selftest.c: returns the number of failed checks */
void   power_reboot_via(int method);    /* 0 all in order, 1 keyboard ctrl, 2 ACPI reset reg, 3 port 0xCF9, 4 triple fault */
void   acpi_describe(char *out, int max);   /* processors/APICs/HPET found in the ACPI tables */
int    lproc_fc_dump(char *out, int max);   /* shared file cache slots and their users */
int    cpu_idle_pct(void);                  /* % of time the CPU slept in hlt since the last call */
uint64_t hpet_mono_ns(void);                /* ns since boot from the HPET main counter; 0 when the machine has no HPET */
void   acpi_init(uint64_t rsdp);     /* finds the ACPI PM1 control port + S5 sleep type for a real shutdown */

/* ---- graphics (gfx.c, font.c) ---- */
#define GFX_TRANSPARENT 0xFF000000u

typedef struct {
    uint32_t *base;                  /* back buffer, tightly packed */
    uint32_t width, height, pitch_px;
} fb_t;

extern fb_t fb;
void     gfx_init(volatile uint32_t *hw, uint32_t w, uint32_t h, uint32_t pitch_px);
void     gfx_flip(void);
void     gfx_fill_rect(int x, int y, int w, int h, uint32_t color);
void     gfx_clip(int x, int y, int w, int h);   /* restrict fills + text to this rectangle (always pair with gfx_clip_reset) */
void     gfx_clip_reset(void);
void     gfx_rect_outline(int x, int y, int w, int h, uint32_t color);
void     gfx_put_pixel(int x, int y, uint32_t color);
void     gfx_flip_invalidate(void);
extern uint64_t flip_px_written, flip_px_total;
void     gfx_blit(int x, int y, int w, int h, const uint32_t *src);
void     gfx_draw_char(int x, int y, char c, uint32_t fg, uint32_t bg);
void     gfx_draw_text(int x, int y, const char *s, uint32_t fg, uint32_t bg);
uint32_t gfx_lerp(uint32_t a, uint32_t b, int t, int max);

/* ---- design system: fonts, alpha, rounded shapes, glass ---- */
typedef struct { uint8_t w, h; int8_t xoff, yoff; uint8_t adv; uint32_t off; } glyph_t;
typedef struct { uint8_t height, ascent; const glyph_t *glyphs; const uint8_t *bits; } font_t;
extern const font_t font_sm, font_ui, font_ub, font_med, font_big, font_huge;
extern const font_t font_alt[3][5];   /* Settings > font: Carlito, DejaVu Serif, DejaVu Sans Mono (sm ui ub med big) */   /* Inter, anti-aliased */

int      gfx_text(const font_t *f, int x, int y, const char *s, uint32_t color);   /* returns end x */
int      gfx_text_w(const font_t *f, const char *s);
void     gfx_text_c(const font_t *f, int cx, int y, const char *s, uint32_t color);
void     gfx_text_shadow(const font_t *f, int x, int y, const char *s, uint32_t color);
void     gfx_blend_px(int x, int y, uint32_t color, int alpha);
void     gfx_fill_rect_a(int x, int y, int w, int h, uint32_t color, int alpha);
void     gfx_rrect(int x, int y, int w, int h, int r, uint32_t color, int alpha);
void     gfx_rrect_v(int x, int y, int w, int h, int r, uint32_t top, uint32_t bottom, int alpha);
void     gfx_rrect_border(int x, int y, int w, int h, int r, uint32_t color, int alpha);
void     gfx_circle(int cx, int cy, int r, uint32_t color, int alpha);
void     gfx_line(int x0, int y0, int x1, int y1, uint32_t color, int thick);
void     gfx_blur_region(int x, int y, int w, int h, int radius);
void     gfx_glass(int x, int y, int w, int h, int r, uint32_t tint, int tint_alpha, int blur);
void     gfx_shadow(int x, int y, int w, int h, int r, int size, int strength);
void     gfx_surface_push(uint32_t *buf, int w, int h);   /* draw into an offscreen surface */
void     gfx_surface_pop(void);
void     gfx_blit_round(int x, int y, int w, int h, const uint32_t *src, int r);
int      gfx_screen_w(void);                              /* real screen size, even inside a surface */
int      gfx_screen_h(void);
uint32_t gfx_px(int x, int y);                              /* read back-buffer pixel */

/* runtime theme (theme.c): accent + light/dark; the COL_* below follow it */
enum { WP_DEPTH = 0, WP_AURORA, WP_SAKURA, WP_CITY, WP_SUNSET, WP_STARS, WP_PICTURE, WP_COUNT };
extern const char *const wp_names[WP_COUNT];
bool wp_draw(int id, const char *file, int fit);      /* into fb.base; false = caller draws it */
int  wp_list(char names[][16], int max);              /* pictures in /PICS */
typedef struct { int accent, dark, dark_mode, wp, wpfit, radius, shadow, blur, topbar, docksz, dockhide, font, textsize, wclock, wsys, wcal, bigclk, iconsz,
    cursor, cursorsz, snd, sndclick, sndnotify, sndstart, bootlogo, setup, ampm, anim, wpauto, custom, lkclock, lkname, lkdim, lkidle; char wpfile[20], user[24]; uint32_t blue, blue_d, win, sidebar, ink, ink2, pill, line; } theme_t;
extern theme_t theme;
#define THEME_NACCENT 8
extern const uint32_t theme_accents[THEME_NACCENT];
extern const char *const theme_accent_names[THEME_NACCENT];
void theme_init(void);                 /* defaults, then read /SYSTEM.CFG */
void theme_apply(void);                /* recompute colours from accent/dark, repaint desktop */
void theme_save(void);
bool theme_tick(void);                 /* auto light/dark by clock; true when the look changed */
void theme_dark_begin(void);           /* draw a window with the light palette ... */
void theme_dark_end(void);             /* ... restore, then filter the pixels */
bool theme_dark_skip(const char *title);
void theme_dark_filter(uint32_t *px, int stride, int w, int h);                 /* write accent/dark back to /SYSTEM.CFG (other keys kept) */
#define COL_ACC     (theme.blue)       /* follows the accent; COL_BLUE below stays fixed (usable in static tables) */
#define COL_ACC_D   (theme.blue_d)
#define COL_BLUE    0x000A84FF
#define COL_BLUE_D  0x000066CC
#define COL_WIN     (theme.win)
#define COL_SIDEBAR (theme.sidebar)
#define COL_INK     (theme.ink)
#define COL_INK2    (theme.ink2)
#define COL_PILL    (theme.pill)
#define COL_LINE    (theme.line)
/* theme (colours follow the NextKDE "macOS / liquid glass" look) */
/* white TEXT: use this instead of 0x00FFFFFF so dark mode keeps it white (backgrounds use 0x00FFFFFF) */
#define COL_TXT_W   0x00FFFFFE
#define COL_RED     0x00FF453A
#define COL_GREEN   0x0034C759
#define COL_ORANGE  0x00FF9F0A
#define COL_INDIGO  0x005E5CE6
#define COL_CYAN    0x0064D2FF
#define COL_PURPLE  0x00A855F7
#define COL_WP_TOP  0x002D3E61
#define COL_WP_BOT  0x004BA0BC

/* direct hardware framebuffer access (used for the cursor) */
void     gfx_hw_put(int x, int y, uint32_t color);
uint32_t gfx_hw_get(int x, int y);

/* ---- CPU tables (idt.c / cpu.asm) ---- */
void gdt_init(void);
void idt_init(void);
void pic_init(void);
void pit_init(uint32_t hz);
extern volatile uint64_t ticks;      /* 100 Hz */

/* ---- PCI, disk, filesystem (pci.c, ahci.c, fat32.c) ---- */
uint32_t pci_read32(uint8_t bus, uint8_t dev, uint8_t fn, uint8_t off);
void     pci_write32(uint8_t bus, uint8_t dev, uint8_t fn, uint8_t off, uint32_t v);
bool     pci_find_class(uint8_t cls, uint8_t sub, uint8_t prog, uint8_t *bus, uint8_t *dev, uint8_t *fn);
bool     ahci_init(void);
int      ahci_count(void);                     /* SATA disks found (up to 4) */
uint64_t ahci_sectors(int i);
void     ahci_select(int i);
bool     ahci_read(uint64_t lba, uint32_t count, void *buf);
bool     ahci_write(uint64_t lba, uint32_t count, const void *buf);
bool     nvme_init(void);
bool     nvme_read(uint64_t lba, uint32_t count, void *buf);
bool     nvme_write(uint64_t lba, uint32_t count, const void *buf);
bool     storage_init(void);                 /* disk.c: finds the controller with the Friday OS FAT32 and mounts it */
bool     disk_read(uint64_t lba, uint32_t count, void *buf);
bool     disk_write(uint64_t lba, uint32_t count, const void *buf);
void     disk_cache_stats(unsigned *hits, unsigned *misses);   /* block cache (disk.c) */
/* device list: SATA disks, NVMe, USB sticks. disk_select() routes disk_read/disk_write to one of them (the FAT32 driver follows). */
int      disk_scan(void);                      /* (re)build the list, initialising controllers that were not needed for boot; returns count */
int      disk_count(void);
const char *disk_name(int i);                  /* "SATA 0", "NVMe 0", "USB 1" */
uint64_t disk_sectors(int i);
int      disk_boot_index(void);                /* the device the running system lives on (-1 unknown) */
bool     disk_select(int i);
int      disk_current(void);
/* multidisk.c: read-only look at another disk (temporary switch of the one global FAT32 volume; refused while Linux programs run) */
int      md_list(int dev, const char *path, char *out, int max);                  /* text listing; <0 error */
int      md_read(int dev, const char *path, void **buf, uint32_t max);          /* kmalloc'ed file; bytes, <0 error; caller kfree()s */
const char *md_error(void);
void     fs_state_get(void *out);
void     fs_state_put(const void *in);
size_t   fs_state_size(void);
uint64_t nvme_sectors(void);
uint64_t usb_storage_sectors(int i);

typedef struct {
    char     name[64];
    bool     is_dir;
    uint32_t size;
    uint32_t cluster;
} fs_dirent_t;

bool     fs_init(void);
bool     fs_ready(void);
uint32_t fs_root(void);
int      fs_list(uint32_t dir, fs_dirent_t *out, int max);
bool     fs_find(uint32_t dir, const char *name, fs_dirent_t *out);
int      fs_read_file(uint32_t cluster, uint32_t size, void *buf, uint32_t max);
bool     fs_write_file(uint32_t dir, const char *name, const void *data, uint32_t size);
bool     fs_delete(uint32_t dir, const char *name);
bool     fs_mkdir(uint32_t dir, const char *name);

/* ---- system file protection (sysprot.c): checked inside fs_write_file / fs_delete / fs_mkdir ---- */
bool     sysprot_denies(uint32_t dir, const char *name);
void     sysprot_unlock(int delta);          /* +1 / -1 around kernel code that may change protected files */
bool     sysprot_enabled(void);
void     sysprot_set(bool on);
bool     sysprot_last_denied(void);          /* true once after a write/delete was refused by the protection */

/* ---- GDT/TSS extras (idt.c) ---- */
void tss_set_rsp0(uint64_t rsp0);
void idt_guard_stacks(void);
void idt_test_nmi_overflow(void);
#define USER_CS 0x23
#define USER_DS 0x1B

/* ---- virtual memory (vmm.c) ---- */
#define PTE_P 0x1ULL
#define PTE_W 0x2ULL
#define PTE_U 0x4ULL
#define USER_TOP 0x0000800000000000ULL
void     vmm_init(void);
uint64_t vmm_kernel_cr3(void);
uint64_t vmm_new_space(void);                       /* returns PML4 physical address */
bool     vmm_map(uint64_t pml4, uint64_t va, uint64_t pa, uint64_t flags);
bool     vmm_guard_page(void *va, bool on);          /* kernel direct-map page: inaccessible (guard) or accessible again */
bool     vmm_unmap(uint64_t pml4, uint64_t va);      /* free one user page */
uint64_t vmm_translate(uint64_t pml4, uint64_t va); /* physical address or 0 */
bool     vmm_user_ok(uint64_t pml4, uint64_t va, uint64_t len);
void     vmm_destroy_space(uint64_t pml4);
void    *vmm_map_mmio(uint64_t phys, size_t len);   /* uncached kernel mapping for device registers */

/* ---- scheduler (sched.c) ---- */
typedef struct {
    int id;
    char name[16];
    const char *state;
    uint64_t cpu_ticks;
    bool user;
    int pri;                 /* -1 low, 0 normal, +1 high */
} thread_info_t;

void sched_init(void);
void sched_boot_stack(void (*fn)(void));   /* run fn on a new guarded 128 KiB boot stack (does not return) */
void schedule(void);
void schedule_tick(void);       /* timer interrupt only */
int  sched_spawn(const char *name, void (*fn)(void *), void *arg,
                 uint64_t cr3, uint64_t user_rip, uint64_t user_rsp, bool user);
__attribute__((noreturn)) void sched_exit_current(void);
void sched_sleep_ms(uint64_t ms);
int  sched_current_id(void);
bool sched_current_is_user(void);
uint64_t sched_current_cr3(void);
int  sched_snapshot(thread_info_t *out, int max);
bool sched_kill(int id);
bool sched_set_pri(int id, int pri);              /* -1 low, 0 normal, +1 high */
void sched_set_pri_priv(void *priv, int pri);     /* every thread of one process */
int  sched_get_pri(void);                         /* priority of the calling thread */
void console_write(const char *s, size_t n);
size_t console_copy(char *dst, size_t max);

/* ---- processes (proc.c) ---- */
int         proc_count(void);
const char *proc_name(int idx);
int         proc_spawn(int idx);
int         proc_spawn_image(const char *name, const uint8_t *img, size_t len);

/* ---- Linux x86-64 compatibility (lsys.c) ---- */
typedef struct {
    char out[8192]; volatile uint32_t oh, ot;      /* process -> terminal */
    char in[1024];  volatile uint32_t ih, it;      /* terminal -> process */
    volatile bool running, eof;
    volatile int status;
    int pid;
    volatile uint32_t lflag;                       /* termios c_lflag the program set (ICANON 0x2, ECHO 0x8) */
    volatile int cols, rows;                       /* window size reported by TIOCGWINSZ (0 = default 64x22) */
} tty_t;
tty_t *tty_new(void);
int    lproc_spawn(const char *path, const char *arg, tty_t *tty);   /* argv = path + whitespace-split arg; returns pid or <0 */
void   linux_init(void);
int    fpkg_get(const char *url, const char *name, char *msg, int mmax);   /* download an ELF into /BIN */
extern bool tls_verify;
extern const char *tls_err;                  /* why the last TLS handshake failed */
bool   lproc_find(const char *cmd, char *out, int max);
bool   lproc_applet(const char *name);          /* is this a BusyBox applet name? */
void  *sched_priv(void);
struct regs;
int    sched_spawn_fork(const char *name, void *priv, uint64_t cr3, const struct regs *r, bool set_fs, uint64_t fs, uint64_t clear_tid);
uint64_t sched_clear_tid(void);
void   sched_set_clear_tid(uint64_t a);
int    sched_kill_priv(void *priv, int except_id);
int    sched_stop_priv(void *priv, bool stop);    /* job control: stop/continue all threads of a process */
uint64_t sched_swap_cr3(uint64_t cr3);
bool   sched_alive(int id);
uint64_t vmm_clone_space(uint64_t src);
void   lproc_stop(tty_t *t, bool stop);      /* Ctrl+Z / fg / bg: stop or continue every process on a terminal */
void   lproc_kill(tty_t *t);                 /* kill every process attached to a terminal */
void   sched_set_fs(uint64_t base);
static inline void wrmsr(uint32_t msr, uint64_t v) { __asm__ volatile ("wrmsr" : : "c"(msr), "a"((uint32_t)v), "d"((uint32_t)(v >> 32))); }
static inline uint64_t rdmsr(uint32_t msr) { uint32_t lo, hi; __asm__ volatile ("rdmsr" : "=a"(lo), "=d"(hi) : "c"(msr)); return ((uint64_t)hi << 32) | lo; }

/* ---- syscalls (syscall.c) ---- */
struct regs {
    uint64_t r15, r14, r13, r12, r11, r10, r9, r8, rdi, rsi, rbp, rbx, rdx, rcx, rax;
    uint64_t rip, cs, rflags, rsp, ss;
};
void syscall_c(struct regs *r);

/* ---- PS/2 mouse (mouse.c) ---- */
typedef struct {
    int x, y;
    bool left, right, middle;
    bool moved;      /* set by IRQ, cleared by the main loop */
} mouse_state_t;

typedef struct { int x, y, buttons, dz; } mouse_event_t;   /* buttons: 1 left, 2 right, 4 middle; dz: wheel, + = scroll down */

extern volatile mouse_state_t mouse;
bool mouse_pop(mouse_event_t *e);     /* next queued event, false if none */
bool mouse_init(void);
void mouse_irq_c(void);
void mouse_trace_raw(int x, int y, int sx, int sy);
void mouse_trace_clear(void);
int mouse_trace_line(int i, char *out, size_t n);   /* `mouse trace`: last events with raw values */
void mouse_stats(char *out, size_t n);          /* counters for the Terminal `mouse` command (packets, resyncs, drops) */

/* ---- PS/2 keyboard (kbd.c) ---- */
void kbd_init(void);
void kbd_irq_c(void);
int  kbd_get(void);                  /* -1 if empty, else ASCII (8=backspace, 10=enter) or a KEY_* code */
#define KEY_UP    0x80
#define KEY_DOWN  0x81
#define KEY_LEFT  0x82
#define KEY_RIGHT 0x83
#define KEY_HOME  0x84
#define KEY_END   0x85
#define KEY_PGUP  0x86
#define KEY_PGDN  0x87
#define KEY_DEL   0x7F
#define KEY_CTRL  0x200               /* Ctrl+letter arrives as KEY_CTRL | 'a'..'z' (Terminal turns it into ^A..^Z) */
bool kbd_shift_down(void);          /* modifier state right now (for Shift+arrow selection etc.) */
bool kbd_ctrl_down(void);

void kbd_inject(uint16_t key);       /* USB keyboard: queue one key (same codes as kbd_get) */
void kbd_set_mods(bool shift, bool ctrl);
void mouse_abs(int x, int y, int buttons, int wheel_down);          /* USB tablet: absolute position in screen pixels */
void mouse_move(int dx, int dy_down, int buttons, int wheel_down);   /* USB mouse: relative move (dy + = down), buttons bit0 left, wheel + = scroll down */

/* ---- USB xHCI keyboard/mouse (xhci.c) ---- */
bool xhci_init(void);                /* safe to call twice; works before interrupts are on */
int  usb_storage_count(void);
void usb_storage_select(int i);
bool usb_read(uint64_t lba, uint32_t count, void *buf);
bool usb_write(uint64_t lba, uint32_t count, const void *buf);
void xhci_poll(void);
const char *xhci_info(void);

/* ---- window manager (wm.c) ---- */
#define TITLE_H     30
#define BAR_H       28
#define TASKBAR_H   0

typedef struct window window_t;
struct window {
    int  x, y, w, h;                 /* outer rectangle including title bar */
    char title[32];
    void (*draw)(window_t *, int cx, int cy);
    void (*key)(window_t *, int ch);
    /* ev: 0 = move, 1 = press, 2 = release. lx/ly relative to content. */
    void (*mouse)(window_t *, int lx, int ly, int buttons, int ev);
    void (*wheel)(window_t *, int dz);
    void (*destroy)(window_t *);     /* free app-owned resources (priv itself is freed by wm) */
    void *priv;
    int  app;                        /* which launcher entry created it (-1 = none) */
    bool minimized;
    bool animate;                    /* wants continuous redraw (games) */
    bool (*poll)(window_t *);        /* called from the main loop after drawing; true = redraw now */
    void (*resize)(window_t *, int cw, int ch);   /* non-NULL = resizable (grip + maximize); cw/ch = content size */
    int  minw, minh;                 /* minimum outer size for resizable windows */
    bool maxed; int sx, sy, sw, sh;  /* maximize state (wm) */
    bool close_req;                  /* set by a window to ask the wm to close it safely (handled after the poll loop) */
    bool (*can_close)(window_t *);   /* optional: called when the user clicks the close button; return false to veto (the app shows its own prompt, then sets close_req) */
    uint64_t born;                   /* tick when opened (open animation) */
    bool want_hover;                 /* also deliver ev=0 moves while no button is pressed (menus, hover effects) */
};

bool gui_pump(void);                                            /* Linux GUI windows (gui.c), main loop */
int  gui_open(int owner, int w, int h, const char *title);
int  gui_present(int h, int owner, const uint32_t *src, int w, int ht);
int  gui_event(int h, int owner, int *out, int timeout_ms);
void gui_close(int h, int owner);
void gui_close_owner(int owner);

void wm_init(void);
void wm_open(window_t *w);
void wm_close(window_t *w);
bool wm_alive(window_t *w);          /* is this window still open? */
void wm_launch(int app);             /* APP_* below */
int  wm_app_windows(int app);        /* how many windows of this app are open */
void wm_toggle_app(int app);         /* focus / restore / minimize / launch (dock click) */
bool wm_app_front(int app);
window_t *wm_front(void);
bool wm_animating(void);
bool wm_poll(void);

/* ---- extra apps: register them in src/u_apps.c only (no other shared file needs touching) ---- */
#define UAPP_MAX 64
typedef struct { const char *name; window_t *(*open)(int x, int y); } uapp_t;
extern const uapp_t u_apps[];
extern const int u_napps;
void wm_launch_user(int i);

enum { APP_TERMINAL = 0, APP_PAINT, APP_ABOUT, APP_TASKS, APP_FILES, APP_NOTEPAD, APP_BREAKOUT, APP_SETTINGS, APP_PHOTOS, APP_PLAYER, APP_BROWSER, APP_STORE, APP_WRITER, APP_SHEETS, APP_SLIDES, APP_CODE, APP_INSTALLER, APP_AI, NAPPS };
extern const char *app_names[NAPPS];

/* ---- audio: Intel AC97 + chiptune sequencer + WAV (audio.c) ---- */
bool  audio_init(void);
bool  hda_init(uint8_t b, uint8_t d, uint8_t f, uint64_t buf_phys, int nbuf, int bytes);   /* Intel HDA backend */
void  hda_start(void);
int   hda_index(void);
bool  audio_ready(void);
const char *audio_name(void);                  /* "AC97", "Intel HD Audio" or "none ..." */
void  audio_poll(void);                        /* keep the DMA ring filled; call often */
int   tune_count(void);
const char *tune_name(int i);
void  audio_play_tune(int i);
void  audio_play_wav(uint8_t *data, size_t len, const char *name);   /* takes ownership of data */
void  audio_pause(bool p);
bool  audio_paused(void);
bool  audio_playing(void);
bool  audio_ended(void);                       /* current source finished (clears the flag) */
void  audio_set_volume(int v);                 /* 0..100 */
int   audio_volume(void);
int   audio_pos_ms(void);
int   audio_len_ms(void);                      /* 0 = unknown/endless */
const char *audio_title(void);
int   audio_level(int band);                   /* 0..100, 16 history bands */

/* ---- networking: Intel e1000 + ARP/IPv4/ICMP/UDP + DHCP + DNS (net.c) ---- */
typedef struct { bool present, link, bound; uint8_t mac[6]; uint32_t ip, mask, gw, dns; } net_info_t;   /* IPs: host order a<<24|b<<16|c<<8|d */
extern net_info_t net;
bool net_init(void);
void net_poll(void);                                   /* run from the main loop; also called while waiting */
int  net_ping(uint32_t ip, int timeout_ms);            /* round-trip ms (10 ms resolution) or -1 */
bool net_resolve(const char *name, uint32_t *ip);      /* dotted quad or DNS A lookup (blocking, 3 s) */
bool net_parse_ip(const char *s, uint32_t *ip);
void net_ip_str(uint32_t ip, char *out);               /* out >= 16 bytes */
bool tcp_connect(uint32_t ip, uint16_t port, int timeout_ms);       /* one connection at a time */
int  tcp_send(const void *data, int len);              /* blocks until acknowledged; <0 on error */
int  tcp_recv(void *buf, int max, int timeout_ms);     /* >0 bytes, 0 = peer closed, <0 timeout/reset */
void tcp_close(void);
/* handle API (net.c): up to 3 more connections at the same time, used by the Linux socket layer */
int  tcp_open(uint32_t ip, uint16_t port, int timeout_ms);     /* handle 1..7 or -1 */
int  tcp_listen(uint16_t port);                                /* listener handle or -1 (port in use / table full) */
int  tcp_accept(int lh, uint32_t *ip, uint16_t *port, int timeout_ms);   /* connection handle (use tcp_hsend/hrecv/hclose) or -1 */
int  tcp_lready(int lh);                                       /* a connection is waiting */
void tcp_lclose(int lh);
int  tcp_hsend(int h, const void *data, int len);
int  tcp_hrecv(int h, void *buf, int max, int timeout_ms);
void tcp_hclose(int h);
int  tcp_hready(int h);
int  tcp_havail(int h);
uint16_t tcp_hport(int h);
bool tcp_busy(void);                                   /* a connection exists (the stack serves one at a time) */
int  tcp_ready(void);                                  /* bit0 data waiting, bit1 EOF/reset */
uint16_t tcp_local_port(void);
int  udp_sock_open(uint16_t port);                     /* UDP sockets (port 0 = pick one); -1 if none free */
void udp_sock_close(int i);
uint16_t udp_sock_port(int i);
bool udp_sock_send(int i, uint32_t ip, uint16_t port, const void *data, size_t len);
int  udp_sock_recv(int i, void *buf, int max, uint32_t *ip, uint16_t *port, bool consume);
int  tcp_avail(void);
int  udp_sock_pending(int i);
/* HTTP/1.0 GET: returns body length (>=0) with *status set, or <0 on failure. Body is NUL-terminated. */
/* TLS 1.2 (tls.c): call after tcp_connect(); server certificate is not verified */
bool tls_connect(const char *host, int timeout_ms);
extern int tls_resumed_count; extern bool tls_last_resumed;      /* TLS 1.3 PSK resumption statistics (Terminal: tlsinfo) */
int  tls_send(const void *data, int len);
int  tls_recv(void *buf, int max, int timeout_ms);
void tls_close(void);
int  http_get_ex(const char *host, uint16_t port, const char *path, char *body, int max, int *status, bool tls);
int  http_post_json(const char *host, uint16_t port, const char *path, const char *extra, const char *json, char *body, int max, int *status, bool tls);   /* body of the reply, <0 on failure */
extern volatile bool net_exclusive;
void net_poll_bg(void);                                /* main-loop poll; no-op while a worker owns the stack */
extern char http_location[160];                        /* Location header of the last 3xx response */
int  http_get(const char *host, uint16_t port, const char *path, char *body, int max, int *status);

/* ---- Friday voice bridge over COM2 + notifications + PC speaker (friday.c) ---- */
void friday_init(void);
bool friday_poll(void);                         /* run queued packets; true = redraw needed */
void friday_irq_c(void);
void beep(int hz, int ms);
void friday_say(const char *s);                 /* send text to the host bridge to be spoken (COM2) */
void ai_voice_ask(const char *q);               /* spoken question -> Friday AI window (ai.c) */
const char *friday_status(void);                /* last heard phrase while fresh, else NULL */
void notify(const char *title, const char *body);
int  notify_active(void);

/* ---- desktop shell (desk.c): wallpaper, widgets, top bar, dock, launcher ---- */
void desk_init(void);
void desk_draw_scene(void);          /* wallpaper, widgets, desktop icons */
void desk_draw_shell(void);          /* top bar, dock, menus, launcher (drawn above windows) */
bool desk_press(int mx, int my);     /* true = click consumed by the shell */
bool desk_bg_press(int mx, int my);  /* desktop icons (below windows) */
bool desk_key(int ch);               /* launcher search / menus */
bool desk_hover(int mx, int my);     /* true if the pointer is over something that animates */
bool desk_modal(void);
void desk_wheel(int dz);             /* launcher grid scroll */
void desk_toggle_launcher(void);
/* ---- lock screen (lock.c) ---- */
bool lock_active(void);                 /* locked, or in the set-password dialog: all input is swallowed */
bool lock_key(int ch);                  /* true = consumed */
void lock_draw(void);
void lock_now(void);
void lock_boot(void);                   /* at startup: lock if a password is set */
void lock_set_password(void);           /* modal dialog: new password twice (empty = remove) */
bool lock_has_password(void);
void lock_write_config(const char *pw);   /* write /LOCK.CFG on the CURRENTLY mounted volume (installer) */
/* ---- installer engine (install.c) ---- */
typedef struct { char user[24]; char password[33]; int wallpaper, accent, tz_min, kbd, dark; } inst_opts_t;
bool inst_begin(int target_disk, const inst_opts_t *opts);   /* false + message on refusal (own disk, too small...) */
bool inst_step(void);                                        /* small slice of work; true while running */
void inst_abort(void);
bool inst_done(void); bool inst_failed(void); bool inst_running(void);
const char *inst_message(void); int inst_percent(void);
extern bool set_magnify, set_depth;     /* Settings app */
extern bool set_notify, set_reduce_t;   /* notifications on; solid instead of glass */
extern int  tz_min;                     /* minutes east of UTC; rtc_get/rtc_date return local time */
int  kbd_layout_count(void);
const char *kbd_layout_name(int i);
int  kbd_layout(void);
void kbd_set_layout(int l);
void theme_set_wallpaper(int id, const char *file);
void time_hm(char *out, int n, int h, int m, bool suffix);   /* "13:05" or "1:05 PM" (Settings > Date & Time) */
void splash_step(int pct);             /* boot logo: progress 0..100 (no-op when the logo is off) */
extern uint64_t last_input_tick;       /* any key / mouse event (idle lock) */
void lock_idle_check(void);
void desk_rebuild(void);
void wm_draw(void);
uint32_t wm_state_sig(void);                           /* fingerprint of window list/order/geometry/titles */
void wm_damage_front(void);
bool wm_only_animate(void);
void wm_damage_animated(void);                            /* next frame: redraw only the front window's area */
bool wm_full_recent(void);                             /* a full redraw happened in the last second */
void wm_damage_all(void);                              /* next frame: redraw everything */
bool desk_scene_rect(int x0, int y0, int x1, int y1);   /* restore the background inside a rectangle (false = cache stale) */
bool desk_shell_overlaps(int x0, int y0, int x1, int y1);   /* top bar, dock, notifications, menus */
bool wm_mouse(int x, int y, int buttons, int dz);
bool wm_key(int ch);

/* ---- package manager (pkg.c) ---- */
#define PKG_MAX 24
int  pkg_count(void);                                  /* installed programs listed in /APPS.TXT */
const char *pkg_cmd(int i);
const char *pkg_title(int i);
void pkg_reload(void);
void pkg_run(int i);
void pkg_icon(int x, int y, int s, const char *name);
window_t *app_store(int x, int y);
window_t *app_terminal_cmd(int x, int y, const char *cmd);   /* Terminal that runs cmd at once */

/* ---- apps (apps.c) ---- */
window_t *app_terminal(int x, int y);
window_t *app_paint(int x, int y);
window_t *app_about(int x, int y);
window_t *app_tasks(int x, int y);
window_t *app_breakout(int x, int y);
window_t *app_settings(int x, int y);
window_t *app_installer(int x, int y);
window_t *app_ai(int x, int y);                         /* Friday AI chat (ai.c) */
bool ai_query(const char *q, char *out, int outmax);   /* one blocking request; false = out holds the error */
void ai_forget(void);
bool ai_local(const char *q, char *out, int outmax);   /* offline helper (ai_local.c): false = could not help */
void ai_status(char *out, int n);
extern const char *build_id;                    /* git commit of this build (build/buildid.c) */
bool ai_async_start(const void *owner, const char *prompt);              /* background question for another app (Notepad Ctrl+J) */
int  ai_async_poll(const void *owner, char *out, int max);               /* 0 working, 1 answer, -1 error text, 2 idle */
void setup_first_boot(void);           /* opens the Setup wizard once (until setup=1 is saved) */
window_t *app_browser(int x, int y, const char *url);                  /* url NULL = home page */
window_t *app_player(int x, int y, uint32_t dir, const char *name);   /* name NULL = just open */
window_t *app_photos(int x, int y, uint32_t dir, const char *name);   /* name NULL = first picture in /PICS */
window_t *app_files(int x, int y);
window_t *app_writer(int x, int y);
window_t *app_sheets(int x, int y);
window_t *app_slides(int x, int y);
window_t *app_writer_file(int x, int y, uint32_t dir, const char *name);   /* Office apps with a file loaded (Files app) */
window_t *app_sheets_file(int x, int y, uint32_t dir, const char *name);
window_t *app_slides_file(int x, int y, uint32_t dir, const char *name);
window_t *app_code(int x, int y, uint32_t dir, const char *name);   /* name NULL = new file */
window_t *app_notepad(int x, int y, uint32_t dir, const char *name);   /* name NULL = new file */

/* ---- debug / panic ---- */
void serial_init(void);
void serial_puts(const char *s);
bool ksym_lookup(uint64_t addr, char *out, int max);   /* "function+0xOFF" from /KSYMS.TXT (ksym.c) */
bool ksym_parse(const char *s, uint64_t *v);
const char *klog_text(unsigned *len);          /* kernel log kept in RAM (first 16 KB) */
void serial_put_hex(uint64_t v);
extern const char *panic_note;                   /* extra line for the panic screen (set by the exception handler, e.g. kernel stack overflow) */
bool sched_guard_hit(uint64_t addr, int *id, const char **name);   /* is addr in the guard page of a kernel thread stack? */
void sched_smash_canary(void);                   /* test only (Terminal crash canary) */
__attribute__((noreturn)) void panic_screen(uint32_t color);
__attribute__((noreturn)) void panic_exc(uint64_t vec, uint64_t err, uint64_t rip, uint64_t cs, uint64_t rfl, uint64_t rsp, uint64_t cr2);
__attribute__((noreturn)) void kpanic(const char *msg);   /* full-screen panic with a message (panic.c) */

#endif
