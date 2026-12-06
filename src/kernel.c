#include "kernel.h"
#include "limine.h"

/* ---------------- Limine requests ---------------- */
__attribute__((used, section(".limine_requests")))
static volatile LIMINE_BASE_REVISION(3)

__attribute__((used, section(".limine_requests")))
static volatile struct limine_framebuffer_request fb_request = {
    .id = LIMINE_FRAMEBUFFER_REQUEST, .revision = 0
};

__attribute__((used, section(".limine_requests")))
static volatile struct limine_hhdm_request hhdm_request = {
    .id = LIMINE_HHDM_REQUEST, .revision = 0
};

__attribute__((used, section(".limine_requests")))
static volatile struct limine_memmap_request memmap_request = {
    .id = LIMINE_MEMMAP_REQUEST, .revision = 0
};

__attribute__((used, section(".limine_requests")))
static volatile struct limine_rsdp_request rsdp_request = {
    .id = LIMINE_RSDP_REQUEST, .revision = 0
};

__attribute__((used, section(".limine_requests_start")))
static volatile LIMINE_REQUESTS_START_MARKER

__attribute__((used, section(".limine_requests_end")))
static volatile LIMINE_REQUESTS_END_MARKER

/* ---------------- libc bits the compiler may call ---------------- */
void *memcpy(void *d, const void *s, size_t n) {
    void *r = d;
    __asm__ volatile ("rep movsb" : "+D"(d), "+S"(s), "+c"(n) : : "memory");
    return r;
}
void *memset(void *p, int c, size_t n) {
    void *r = p;
    __asm__ volatile ("rep stosb" : "+D"(p), "+c"(n) : "a"(c) : "memory");
    return r;
}
void *memmove(void *d, const void *s, size_t n) {
    uint8_t *dd = d; const uint8_t *ss = s;
    if (dd == ss || !n) return d;
    if (dd < ss) { while (n--) *dd++ = *ss++; }
    else { dd += n; ss += n; while (n--) *--dd = *--ss; }
    return d;
}
int memcmp(const void *a, const void *b, size_t n) {
    const uint8_t *x = a, *y = b;
    for (; n; n--, x++, y++) if (*x != *y) return *x - *y;
    return 0;
}

/* ---------------- serial (COM1) for debug ---------------- */
#define COM1 0x3F8
void serial_init(void) {
    outb(COM1 + 1, 0x00);
    outb(COM1 + 3, 0x80);
    outb(COM1 + 0, 0x03);
    outb(COM1 + 1, 0x00);
    outb(COM1 + 3, 0x03);
    outb(COM1 + 2, 0xC7);
    outb(COM1 + 4, 0x0B);
}
static void serial_putc(char c) {
    for (int i = 0; i < 100000 && !(inb(COM1 + 5) & 0x20); i++) {}
    outb(COM1, (uint8_t)c);
}
/* kernel log: everything sent to the serial port is also kept in RAM, so on a real PC (no serial cable) 'bootlog' in the Terminal can show it */
static char klog_buf[16384]; static unsigned klog_len;
static void klog_add(char c) { if (klog_len < sizeof klog_buf) klog_buf[klog_len++] = c; }
const char *klog_text(unsigned *len) { *len = klog_len; return klog_buf; }
void serial_puts(const char *s) {
    while (*s) { klog_add(*s); if (*s == '\n') serial_putc('\r'); serial_putc(*s++); }
}
void serial_put_hex(uint64_t v) {
    static const char *h = "0123456789abcdef";
    serial_puts("0x");
    for (int i = 60; i >= 0; i -= 4) { klog_add(h[(v >> i) & 0xF]); serial_putc(h[(v >> i) & 0xF]); }
}

__attribute__((noreturn)) void panic_screen(uint32_t color) {
    for (int y = 0; y < (int)fb.height; y++)
        for (int x = 0; x < (int)fb.width; x++) gfx_hw_put(x, y, color);
    for (;;) __asm__ volatile ("cli; hlt");
}

/* ---------------- cursor (drawn straight onto the hardware framebuffer) ---------------- */
#define CUR_W 12
#define CUR_H 19

/* '#' = black outline, '.' = white fill, ' ' = transparent */
static const char *cursor_art[CUR_H] = {
    "#           ",
    "##          ",
    "#.#         ",
    "#..#        ",
    "#...#       ",
    "#....#      ",
    "#.....#     ",
    "#......#    ",
    "#.......#   ",
    "#........#  ",
    "#.........# ",
    "#......#####",
    "#...#..#    ",
    "#..# #..#   ",
    "#.#  #..#   ",
    "##    #..#  ",
    "#     #..#  ",
    "       ##   ",
    "            ",
};

static uint32_t under[CUR_W * CUR_H * 4];
static int cur_x = -1, cur_y = -1, cur_s = 1;   /* where the cursor is drawn, and its scale when drawn */

static void cursor_hide(void) {
    if (cur_x < 0) return;
    int S = cur_s, W = CUR_W * S;
    for (int y = 0; y < CUR_H * S; y++)
        for (int x = 0; x < W; x++)
            if (cursor_art[y / S][x / S] != ' ')
                gfx_hw_put(cur_x + x, cur_y + y, under[y * W + x]);
    cur_x = -1;
}

static void cursor_show(int px, int py) {
    int S = theme.cursorsz ? 2 : 1, W = CUR_W * S;
    uint32_t edge = 0x00000000, fill = 0x00FFFFFF;                 /* Classic */
    if (theme.cursor == 1) { edge = 0x00FFFFFF; fill = 0x00000000; }   /* Inverted */
    else if (theme.cursor == 2) fill = theme.blue;                     /* Accent */
    for (int y = 0; y < CUR_H * S; y++)
        for (int x = 0; x < W; x++)
            under[y * W + x] = gfx_hw_get(px + x, py + y);
    for (int y = 0; y < CUR_H * S; y++)
        for (int x = 0; x < W; x++) {
            char c = cursor_art[y / S][x / S];
            if (c == '#') gfx_hw_put(px + x, py + y, edge);
            else if (c == '.') gfx_hw_put(px + x, py + y, fill);
        }
    cur_x = px; cur_y = py; cur_s = S;
}

/* ---------------- boot splash ---------------- */
uint64_t last_input_tick;

void splash_step(int pct) {
    int W = (int)fb.width, H = (int)fb.height;
    gfx_fill_rect(0, 0, W, H, 0x00101018);
    const char *name = "Friday OS";
    if (theme.bootlogo) {
        gfx_circle(W / 2, H / 2 - 40, 34, theme.blue, 255);
        gfx_circle(W / 2, H / 2 - 40, 20, 0x00101018, 255);
        gfx_circle(W / 2, H / 2 - 40, 8, 0x00FFFFFF, 255);
        gfx_text(&font_med, (W - gfx_text_w(&font_med, name)) / 2, H / 2 + 20, name, 0x00FFFFFE);
        gfx_rrect(W / 2 - 80, H / 2 + 64, 160, 4, 2, 0x00FFFFFF, 50);
        gfx_rrect(W / 2 - 80, H / 2 + 64, pct * 160 / 100 > 4 ? pct * 160 / 100 : 4, 4, 2, 0x00FFFFFF, 220);
    } else {
        gfx_text(&font_ui, (W - gfx_text_w(&font_ui, name)) / 2, H / 2 - 8, name, 0x00C8C8D0);
    }
    gfx_flip();
}

/* ---------------- entry ---------------- */
static void halt_forever(void) { for (;;) __asm__ volatile ("cli; hlt"); }

extern uint64_t prof_scene, prof_win, prof_shell, prof_clip_n, prof_clip_t, prof_full_n, prof_full_t;
static inline uint64_t prof_tsc(void) { uint32_t lo, hi; __asm__ volatile ("rdtsc" : "=a"(lo), "=d"(hi)); return ((uint64_t)hi << 32) | lo; }
static void prof_frame(uint64_t draw, uint64_t flip) {            /* every 60 frames: average cost in microseconds */
    static uint64_t sd, sf, n, t_start, c_start;
    if (!n) { t_start = ticks; c_start = prof_tsc(); }
    sd += draw; sf += flip;
    if (++n == 60) {
        uint64_t dt = ticks - t_start ? ticks - t_start : 1, cpm = (prof_tsc() - c_start) / (dt * 10);   /* cycles per ms */
        if (!cpm) cpm = 1;
        char m[140];
        ksnprintf(m, sizeof m, "[prof] draw %lu us (scene %lu, windows %lu, shell %lu), flip %lu us, %lu%% px written\n",
                  (unsigned long)(sd / 60 * 1000 / cpm), (unsigned long)(prof_scene / 60 * 1000 / cpm), (unsigned long)(prof_win / 60 * 1000 / cpm),
                  (unsigned long)(prof_shell / 60 * 1000 / cpm), (unsigned long)(sf / 60 * 1000 / cpm),
                  (unsigned long)(flip_px_total ? flip_px_written * 100 / flip_px_total : 100));
        flip_px_written = flip_px_total = 0;
        serial_puts(m);
        ksnprintf(m, sizeof m, "[prof] full redraws %lu (avg %lu us), clipped redraws %lu (avg %lu us)\n", (unsigned long)prof_full_n, (unsigned long)(prof_full_n ? prof_full_t / prof_full_n * 1000 / cpm : 0),
                  (unsigned long)prof_clip_n, (unsigned long)(prof_clip_n ? prof_clip_t / prof_clip_n * 1000 / cpm : 0));
        serial_puts(m);
        prof_clip_n = prof_clip_t = prof_full_n = prof_full_t = 0;
        prof_scene = prof_win = prof_shell = 0;
        sd = sf = n = 0;
    }
}

uint64_t idle_tsc;                                              /* TSC cycles the GUI thread spent halted */
/* CPU idle percentage since the previous call, or since boot for the first call (100 = fully idle). Shown by the Terminal command `idle`. */
int cpu_idle_pct(void) {
    static uint64_t t_prev, i_prev; static int last = -1;
    uint64_t now = prof_tsc();
    uint64_t dt = now - t_prev, di = idle_tsc - i_prev;
    if (dt < 1000000ULL) return last < 0 ? 0 : last;             /* too short to say anything */
    last = (int)(di > dt ? 100 : di * 100 / dt);
    t_prev = now; i_prev = idle_tsc;
    return last;
}

static void kmain_rest(void);

void kmain(void) {
    serial_init();
    serial_puts("Friday OS 0.5: booting (x86_64)\n");

    if (!LIMINE_BASE_REVISION_SUPPORTED ||
        !fb_request.response || fb_request.response->framebuffer_count < 1 ||
        !hhdm_request.response || !memmap_request.response) {
        serial_puts("missing bootloader response\n");
        halt_forever();
    }

    gdt_init();
    idt_init();
    mem_init(hhdm_request.response->offset, memmap_request.response);
    vmm_init();
    idt_guard_stacks();                /* guard pages for the #DF / NMI / #MC stacks (needs the page allocator) */
    if (rsdp_request.response) acpi_init((uint64_t)rsdp_request.response->address);
    sched_init();
    sched_boot_stack(kmain_rest);      /* from here on the boot thread has a guard page and a canary; kmain_rest never returns */
}

static void kmain_rest(void) {
    linux_init();
    if (storage_init()) serial_puts("storage ready\n");
    else                           serial_puts("no usable disk/filesystem (Files app will be empty)\n");
    theme_init();

    char msg[64];
    ksnprintf(msg, sizeof msg, "memory: %lu MB total, %lu MB free\n",
              (unsigned long)(mem_total_kb() / 1024), (unsigned long)(mem_free_kb() / 1024));
    serial_puts(msg);

    struct limine_framebuffer *f = fb_request.response->framebuffers[0];
    gfx_init((volatile uint32_t *)f->address, (uint32_t)f->width, (uint32_t)f->height,
             (uint32_t)(f->pitch / 4));
    splash_step(15);
    wm_init();
    splash_step(40);

    pic_init();
    pit_init(100);
    kbd_init();
    friday_init();
    audio_init();
    net_init();
    if (mouse_init()) serial_puts("mouse ready\n");
    else              serial_puts("PS/2 mouse init failed\n");

    splash_step(80);
    wm_launch(0);                      /* start with a terminal open */
    lock_boot();                       /* password set: start at the lock screen */
    setup_first_boot();                /* first start of a fresh system: Setup wizard */
    wm_draw();
    gfx_flip();
    cursor_show(mouse.x, mouse.y);
    __asm__ volatile ("sti");
    last_input_tick = ticks;
    if (theme.sndstart) beep(660, 150);
    xhci_init();                       /* USB keyboard/mouse (needs the timer running) */

    uint64_t last_blink = ticks / 50;

    for (;;) {
        bool dirty = false, moved = false;
        int  mx = mouse.x, my = mouse.y;

        mouse_event_t ev;
        while (mouse_pop(&ev)) {          /* process every queued event in order */
            moved = true;
            mx = ev.x; my = ev.y;
            last_input_tick = ticks;
            { static int pb; if ((ev.buttons & 1) && !(pb & 1) && theme.sndclick) beep(1800, 8); pb = ev.buttons; }
            if (wm_mouse(ev.x, ev.y, ev.buttons, ev.dz)) dirty = true;
        }

        int k;
        while ((k = kbd_get()) >= 0) {
            last_input_tick = ticks;
            uint32_t sig0 = wm_state_sig(); bool modal0 = desk_modal();
            if (wm_key(k)) {
                dirty = true;
                if (!modal0 && !desk_modal() && k != 27 && sig0 == wm_state_sig() && !notify_active() && wm_full_recent()) wm_damage_front();   /* typing: only the window changes */
                else wm_damage_all();
            }
        }

        if (friday_poll()) { dirty = true; wm_damage_all(); }
        if (gui_pump()) { dirty = true; wm_damage_all(); }
        audio_poll();
        net_poll_bg();
        xhci_poll();
        lock_idle_check();
        if (theme_tick()) { dirty = true; wm_damage_all(); }
        static uint64_t anim_t;
        if ((wm_animating() || friday_status()) && ticks >= anim_t + 3) {
            anim_t = ticks; dirty = true;
            if (!friday_status() && wm_only_animate() && !desk_modal() && !notify_active() && wm_full_recent()) wm_damage_animated();      /* a game redraws only its own window; a full redraw still happens once a second */
            else wm_damage_all();
        }

        uint64_t blink = ticks / 50;
        if (blink != last_blink) {                                     /* caret blink: only the front window, and a full redraw at least once a second as a safety net */
            last_blink = blink; dirty = true;
            if (!desk_modal() && !notify_active() && wm_full_recent()) wm_damage_front(); else wm_damage_all();
        }

        if (dirty) {
            uint64_t t0 = prof_tsc();
            wm_draw();
            uint64_t t1 = prof_tsc();
            cursor_hide();                 /* the flip only writes changed pixels, so lift the cursor first */
            gfx_flip();
            uint64_t t2 = prof_tsc();
            prof_frame(t1 - t0, t2 - t1);
            cur_x = -1;                /* flip overwrote the cursor pixels */
            cursor_show(mx, my);
            if (wm_poll()) {                    /* e.g. the browser fetched a page: show it right away */
                wm_damage_all(); wm_draw(); cursor_hide(); gfx_flip(); cur_x = -1; cursor_show(mx, my);
            }
        } else if (moved) {
            cursor_hide();
            cursor_show(mx, my);
        } else {
            uint64_t h0 = prof_tsc();
            __asm__ volatile ("sti; hlt");                      /* nothing to do: sleep until the next interrupt (timer, key, mouse, network) */
            idle_tsc += prof_tsc() - h0;
        }
    }
}
