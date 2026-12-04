#include "kernel.h"

/* Desktop shell: wallpaper, widgets, glass top bar, floating dock, launcher, power menu.
 * Look and feel borrowed from the NextKDE "liquid glass" design. */

static const int16_t SIN60[60] = { 0,107,213,316,416,512,602,685,761,828,887,935,974,1002,1018,1024,1018,1002,974,935,887,828,761,685,602,512,416,316,213,107,0,-107,-213,-316,-416,-512,-602,-685,-761,-828,-887,-935,-974,-1002,-1018,-1024,-1018,-1002,-974,-935,-887,-828,-761,-685,-602,-512,-416,-316,-213,-107 };
static int isin(int k)  { return SIN60[((k % 60) + 60) % 60]; }
static int icos(int k)  { return SIN60[(((k + 15) % 60) + 60) % 60]; }

static uint32_t *scene;                  /* wallpaper + baked glass cards */
static uint32_t *bgcache;                /* scene + clocks + widgets + desktop icons, refreshed once a second */
static uint64_t bg_sec = ~0ULL;          /* uptime second the cache was drawn in */
static int SW, SH;

/* layout of widgets */
#define WX      24
static int wy_clk, wy_sys, wy_cal;                  /* widget stack: hidden widgets leave no gap */
#define CLK_Y   wy_clk
#define CLK_S   196
#define SYS_Y   wy_sys
#define SYS_H   92
#define CAL_Y   wy_cal
#define CAL_H   196

bool set_magnify = true, set_depth = true, set_notify = true, set_reduce_t = false;
static bool launcher_open, power_open;
static char query[24];
static int  qlen;
static int  hover_sig;

/* dock items: 0 = launcher, 1.. = apps */
#define NDOCK 16
static const int dock_app[NDOCK] = { -1, APP_TERMINAL, APP_AI, APP_BROWSER, APP_FILES, APP_NOTEPAD, APP_WRITER, APP_SHEETS, APP_SLIDES, APP_PHOTOS, APP_PLAYER, APP_PAINT, APP_BREAKOUT, APP_TASKS, APP_SETTINGS, APP_ABOUT };
static const int dock_icon_px[3] = { 36, 44, 56 };
#define ICON   (dock_icon_px[theme.docksz < 0 || theme.docksz > 2 ? 1 : theme.docksz])
#define GAP    10
#define DOCK_PAD 12

static const char *month_names[12] = { "January","February","March","April","May","June","July",
                                       "August","September","October","November","December" };
static const char *dow_names[7] = { "Sun","Mon","Tue","Wed","Thu","Fri","Sat" };

static int dow_of(int y, int m, int d) {         /* 0 = Sunday */
    static const int t[12] = { 0,3,2,5,0,3,5,1,4,6,2,4 };
    if (m < 3) y--;
    return (y + y / 4 - y / 100 + y / 400 + t[m - 1] + d) % 7;
}
static int days_in(int y, int m) {
    static const int d[12] = { 31,28,31,30,31,30,31,31,30,31,30,31 };
    if (m == 2 && ((y % 4 == 0 && y % 100 != 0) || y % 400 == 0)) return 29;
    return d[m - 1];
}

static bool in_rect(int px, int py, int x, int y, int w, int h) {
    return px >= x && px < x + w && py >= y && py < y + h;
}

/* ---------------------------------------------------------------- wallpaper */
static void glow(uint32_t *buf, int cx, int cy, int rx, int ry, uint32_t col, int peak) {
    for (int y = cy - ry; y < cy + ry; y++) {
        if (y < 0 || y >= SH) continue;
        for (int x = cx - rx; x < cx + rx; x++) {
            if (x < 0 || x >= SW) continue;
            int dx = (x - cx) * 256 / rx, dy = (y - cy) * 256 / ry;
            int d2 = (dx * dx + dy * dy) >> 8;                 /* 0..256 */
            if (d2 >= 256) continue;
            int f = 256 - d2;
            int a = peak * f / 256 * f / 256;
            uint32_t *p = &buf[y * SW + x];
            *p = gfx_lerp(*p, col, a, 255);
        }
    }
}

static void card(int x, int y, int w, int h) { gfx_glass(x, y, w, h, 18, 0x00FFFFFF, 34, 9); }

/* ---------------------------------------------------------- depth wallpaper */
static uint32_t *sky;                    /* background without the foreground ridge */
static uint8_t  *fgmask;                 /* foreground coverage (only needed behind the big clock) */
#define CK_W 640
#define CK_H 170
static int ck_x, ck_y;

static int wave(int x, int period) {     /* smooth -1024..1024 */
    int k = x * 60 * 16 / period;
    int i = (k >> 4) % 60, f = k & 15;
    return (isin(i) * (16 - f) + isin(i + 1) * f) / 16;
}

static void ridge(uint32_t *buf, uint8_t *mask, int base, int amp, int period, int seed, int peak, int pcx, uint32_t top_c, uint32_t bot_c) {
    for (int x = 0; x < SW; x++) {
        int h = wave(x + seed, period) * amp / 1024 + wave(x * 3 + seed * 7, period) * amp / 3 / 1024;
        int u = (x - pcx) * 256 / period;
        h += peak * 256 / (256 + u * u / 256);
        int top16 = (base - h) * 4;                          /* quarter-pixel precision */
        int ytop = top16 / 4, cov = 255 - (top16 & 3) * 64;
        if (ytop < 0) ytop = 0;
        for (int y = ytop; y < SH; y++) {
            int tt = y - ytop, tm = (SH - ytop) / 2 + 1; if (tt > tm) tt = tm;
            uint32_t c = gfx_lerp(top_c, bot_c, tt, tm);
            if (y == ytop) c = gfx_lerp(buf[y * SW + x], c, cov, 255);
            buf[y * SW + x] = c;
            if (mask) mask[y * SW + x] = (y == ytop) ? (uint8_t)cov : 255;
        }
    }
}

static void bake_depth(void) {
    int hz = SH * 62 / 100;
    for (int y = 0; y < SH; y++) {
        uint32_t c = y < hz ? gfx_lerp(0x001B2552, 0x00F2A38C, y * y / hz, hz)       /* dusk sky, warm at the horizon */
                            : 0x00F2A38C;
        if (y < hz / 2) c = gfx_lerp(0x001B2552, 0x00536BB4, y, hz / 2);
        else if (y < hz) c = gfx_lerp(0x00536BB4, 0x00F2A38C, y - hz / 2, hz - hz / 2);
        for (int x = 0; x < SW; x++) sky[y * SW + x] = c;
    }
    uint32_t *real = fb.base; fb.base = sky;
    glow(sky, SW * 55 / 100, hz, SW / 3, SH / 3, 0x00FFE2B0, 200);
    glow(sky, SW * 20 / 100, SH * 20 / 100, SW / 4, SH / 5, 0x007E6CD0, 70);
    for (int i = 0; i < 70; i++) {                                               /* faint stars */
        int sx = (i * 7919 + 13) % SW, sy = (i * 104729 + 7) % (hz * 6 / 10);
        gfx_blend_px(sx, sy, 0x00FFFFFF, 60 + (i % 3) * 40);
    }
    fb.base = real;
    ridge(sky, NULL, SH * 52 / 100, SH / 14, SW / 2, 11, 0, SW / 2, 0x00B890B0, 0x00D49AA0);   /* far, hazy */
    ridge(sky, NULL, SH * 62 / 100, SH / 12, SW / 3, 40, SH / 7, SW * 85 / 100, 0x00746AA8, 0x00B07CA0);
    ridge(sky, NULL, SH * 70 / 100, SH / 10, SW / 4, 71, SH / 6, SW * 22 / 100, 0x00404888, 0x006C5C98);
    for (size_t i = 0; i < (size_t)SW * SH; i++) scene[i] = sky[i];
    memset(fgmask, 0, (size_t)SW * SH);
    ridge(scene, fgmask, SH * 84 / 100, SH / 16, SW / 5, 5, SH * 66 / 100, SW * 61 / 100, 0x001A2250, 0x000A1030);   /* foreground */
}

static void widget_layout(void) {
    int y = BAR_H + 22;
    wy_clk = y; if (theme.wclock) y += CLK_S + 14;
    wy_sys = y; if (theme.wsys)   y += SYS_H + 14;
    wy_cal = y;
}

void desk_rebuild(void) {
    if (!scene) return;
    bg_sec = ~0ULL;                                   /* invalidate the composed background */
    uint32_t *real = fb.base;
    fb.base = scene;
    if (theme.wp == WP_DEPTH && set_depth && sky && fgmask) bake_depth();
    else if (theme.wp >= WP_SAKURA && wp_draw(theme.wp, theme.wpfile, theme.wpfit)) { }
    else {
        for (int y = 0; y < SH; y++) {
            uint32_t c = gfx_lerp(COL_WP_TOP, COL_WP_BOT, y, SH);
            for (int x = 0; x < SW; x++) scene[y * SW + x] = c;
        }
        glow(scene, SW * 3 / 4, SH * 3 / 10, SW / 3, SH / 3, 0x0090D8E8, 110);
        glow(scene, SW / 5, SH * 9 / 10, SW / 3, SH / 3, 0x00506AA8, 120);
        glow(scene, SW / 2, SH / 8, SW / 4, SH / 5, 0x006A5ACD, 70);
    }
    widget_layout();
    if (theme.wclock) card(WX, CLK_Y, CLK_S, CLK_S);
    if (theme.wsys) card(WX, SYS_Y, CLK_S, SYS_H);
    if (theme.wcal) card(WX, CAL_Y, CLK_S, CAL_H);
    fb.base = real;
}

void desk_init(void) {
    SW = (int)fb.width; SH = (int)fb.height;
    scene  = kmalloc((size_t)SW * SH * 4);
    sky    = kmalloc((size_t)SW * SH * 4);
    fgmask = kmalloc((size_t)SW * SH);
    if (!scene) { serial_puts("desk: no scene memory\n"); return; }
    ck_x = (SW - CK_W) / 2; ck_y = BAR_H + 18;
    desk_rebuild();
}

/* big clock that sits BEHIND the foreground ridge */
static void text_scaled(const font_t *f, int x, int y, const char *s, int scale, uint32_t col, int alpha) {
    for (; *s; s++) {
        unsigned char c = (unsigned char)*s;
        const glyph_t *g = &f->glyphs[(c < 32 || c > 126) ? '?' - 32 : c - 32];
        const uint8_t *bits = f->bits + g->off;
        for (int j = 0; j < g->h; j++)
            for (int i = 0; i < g->w; i++) {
                int a = bits[j * g->w + i] * alpha / 255;
                if (!a) continue;
                int px = x + (g->xoff + i) * scale, py = y + (g->yoff + j) * scale;
                for (int yy = 0; yy < scale; yy++)
                    for (int xx = 0; xx < scale; xx++) gfx_blend_px(px + xx, py + yy, col, a);
            }
        x += g->adv * scale;
    }
}

static void draw_depth_clock(void) {
    int h, m, s, Y, M, D;
    rtc_get(&h, &m, &s); rtc_date(&Y, &M, &D);
    for (int y = ck_y; y < ck_y + CK_H; y++)                       /* restore the sky behind the clock */
        memcpy(fb.base + (size_t)y * SW + ck_x, sky + (size_t)y * SW + ck_x, CK_W * 4);
    char t[48];
    time_hm(t, sizeof t, h, m, false);
    int tw = gfx_text_w(&font_huge, t);
    text_scaled(&font_huge, ck_x + (CK_W - tw) / 2, ck_y - 6, t, 1, 0x00FFFFFF, 230);
    if (M >= 1 && M <= 12) {
        static const char *dn[7] = { "Sunday","Monday","Tuesday","Wednesday","Thursday","Friday","Saturday" };
        ksnprintf(t, sizeof t, "%s, %d %s", dn[dow_of(Y, M, D)], D, month_names[M - 1]);
        gfx_text_c(&font_med, ck_x + CK_W / 2, ck_y + CK_H - 22, t, 0x00FFFFFE);
    }
    for (int y = ck_y; y < ck_y + CK_H; y++)                       /* put the foreground ridge back on top */
        for (int x = ck_x; x < ck_x + CK_W; x++) {
            uint8_t mk = fgmask[y * SW + x];
            if (mk) gfx_blend_px(x, y, scene[y * SW + x], mk);
        }
}

/* ------------------------------------------------------------------ widgets */
static void draw_clock_digital(void) {
    int h, m, s, Y, M, D;
    rtc_get(&h, &m, &s); rtc_date(&Y, &M, &D);
    char t[32];
    time_hm(t, sizeof t, h, m, false);
    int tw = gfx_text_w(&font_big, t) * 2;
    text_scaled(&font_big, WX + (CLK_S - tw) / 2, CLK_Y + 44, t, 2, 0x00FFFFFF, 240);
    if (M >= 1 && M <= 12) {
        ksnprintf(t, sizeof t, "%s %d %s", dow_names[dow_of(Y, M, D)], D, month_names[M - 1]);
        gfx_text_c(&font_ub, WX + CLK_S / 2, CLK_Y + 122, t, 0x00E6ECF8);
    }
    ksnprintf(t, sizeof t, ":%02d", s);
    gfx_text_c(&font_ui, WX + CLK_S / 2, CLK_Y + 146, t, 0x00C8D4EC);
}

static void draw_clock(void) {
    if (theme.wclock == 2) { draw_clock_digital(); return; }
    int cx = WX + CLK_S / 2, cy = CLK_Y + CLK_S / 2, R = CLK_S / 2 - 20;
    gfx_circle(cx, cy, R + 6, 0x00000000, 40);
    gfx_circle(cx, cy, R + 4, 0x00F4F6FA, 235);
    for (int k = 0; k < 60; k += 5) {
        int x0 = cx + isin(k) * (R - 4) / 1024, y0 = cy - icos(k) * (R - 4) / 1024;
        int x1 = cx + isin(k) * (R - 10) / 1024, y1 = cy - icos(k) * (R - 10) / 1024;
        gfx_line(x0, y0, x1, y1, 0x0034343A, k % 15 == 0 ? 3 : 2);
    }
    int h, m, s;
    rtc_get(&h, &m, &s);
    int hk = ((h % 12) * 5 + m / 12) % 60;
    gfx_line(cx, cy, cx + isin(hk) * (R - 28) / 1024, cy - icos(hk) * (R - 28) / 1024, 0x001D1D1F, 4);
    gfx_line(cx, cy, cx + isin(m) * (R - 12) / 1024, cy - icos(m) * (R - 12) / 1024, 0x001D1D1F, 3);
    gfx_line(cx, cy, cx + isin(s) * (R - 8) / 1024, cy - icos(s) * (R - 8) / 1024, COL_ORANGE, 2);
    gfx_circle(cx, cy, 5, COL_ORANGE, 255);
    gfx_circle(cx, cy, 2, 0x00F4F6FA, 255);
}

static void draw_system(void) {
    char t[48];
    int x = WX + 16, y = SYS_Y + 12;
    gfx_text(&font_ub, x, y, "Friday OS 0.5", 0x00FFFFFE);
    uint64_t tot = mem_total_kb(), fr = mem_free_kb(), used = tot - fr;
    ksnprintf(t, sizeof t, "Memory  %lu / %lu MB", (unsigned long)(used / 1024), (unsigned long)(tot / 1024));
    gfx_text(&font_ui, x, y + 22, t, 0x00E6ECF8);
    int bw = CLK_S - 32;
    gfx_rrect(x, y + 44, bw, 6, 3, 0x00FFFFFF, 60);
    int fill = tot ? (int)(used * (uint64_t)bw / tot) : 0;
    if (fill < 6) fill = 6;
    gfx_rrect(x, y + 44, fill, 6, 3, COL_CYAN, 255);
    uint64_t up = ticks / 100;
    ksnprintf(t, sizeof t, "Uptime  %lu:%02lu:%02lu", (unsigned long)(up / 3600), (unsigned long)(up / 60 % 60), (unsigned long)(up % 60));
    gfx_text(&font_sm, x, y + 56, t, 0x00C8D4EC);
}

static void draw_calendar(void) {
    int Y, M, D;
    rtc_date(&Y, &M, &D);
    if (M < 1 || M > 12) return;
    char t[32];
    int x = WX + 14, y = CAL_Y + 12;
    ksnprintf(t, sizeof t, "%s %d", month_names[M - 1], Y);
    gfx_text(&font_ub, x + 2, y, t, 0x00FFFFFE);
    static const char *hd[7] = { "M","T","W","T","F","S","S" };
    int cw = (CLK_S - 28) / 7;
    for (int i = 0; i < 7; i++) gfx_text_c(&font_sm, x + i * cw + cw / 2, y + 26, hd[i], i >= 5 ? 0x00FF9A94 : 0x00C8D4EC);
    int first = (dow_of(Y, M, 1) + 6) % 7;               /* Monday = 0 */
    int n = days_in(Y, M);
    for (int d = 1; d <= n; d++) {
        int idx = first + d - 1, col = idx % 7, row = idx / 7;
        int px = x + col * cw + cw / 2, py = y + 46 + row * 22;
        if (d == D) gfx_circle(px, py + 8, 10, COL_ACC, 255);
        ksnprintf(t, sizeof t, "%d", d);
        gfx_text_c(&font_sm, px, py + 1, t, d == D ? 0x00FFFFFF : (col >= 5 ? 0x00FFB8B3 : 0x00FFFFFE));
    }
}

/* ------------------------------------------------------------ desktop icons */
#define DI_N 3
static const char *di_name[DI_N] = { "Files", "README.TXT", "Terminal" };

static void draw_app_icon(int kind, int x, int y, int s);

static const int di_px[4] = { 0, 36, 48, 64 };
static void di_pos(int i, int *x, int *y) { int z = di_px[theme.iconsz]; *x = SW - 92; *y = BAR_H + 22 + i * (z + 48); }

static void draw_desktop_icons(void) {
    int z = di_px[theme.iconsz];
    if (!z) return;
    for (int i = 0; i < DI_N; i++) {
        int x, y; di_pos(i, &x, &y);
        int ix = x + (72 - z) / 2;
        if (i == 0)      draw_app_icon(APP_FILES, ix, y, z);
        else if (i == 2) draw_app_icon(APP_TERMINAL, ix, y, z);
        else {
            int pw = z * 3 / 4;
            gfx_shadow(ix + (z - pw) / 2, y, pw, z, 5, 5, 40);
            gfx_rrect_v(ix + (z - pw) / 2, y, pw, z, 5, 0x00FFFFFF, 0x00E4E7EE, 255);
            for (int k = 0; k < 4; k++) gfx_rrect(ix + (z - pw) / 2 + pw / 6, y + z / 4 + k * z * 7 / 48, pw * 2 / 3 - (k == 3 ? pw / 4 : 0), 3, 1, 0x00B4BAC6, 255);
        }
        gfx_text_shadow(&font_ui, x + 36 - gfx_text_w(&font_ui, di_name[i]) / 2, y + z + 6, di_name[i], 0x00FFFFFE);
    }
}

bool desk_bg_press(int mx, int my) {
    int z = di_px[theme.iconsz];
    if (!z) return false;
    for (int i = 0; i < DI_N; i++) {
        int x, y; di_pos(i, &x, &y);
        if (!in_rect(mx, my, x, y, 72, z + 28)) continue;
        if (i == 0) wm_launch(APP_FILES);
        else if (i == 2) wm_launch(APP_TERMINAL);
        else { window_t *w = app_notepad(140, 70, fs_root(), "README.TXT"); if (w) { wm_open(w); w->app = APP_NOTEPAD; } }
        return true;
    }
    return false;
}

static void copy_px(void *d, const void *s) {
    size_t n = (size_t)SW * SH * 4;
    __asm__ volatile ("rep movsb" : "+D"(d), "+S"(s), "+c"(n) : : "memory");
}

/* The background (wallpaper, big clock, analog clock, widgets, icons) only changes once a second, so it is
 * composed into a cache then and each frame is just one block copy instead of ~16 ms of drawing. */
void desk_draw_scene(void) {
    if (!bgcache) bgcache = kmalloc((size_t)SW * SH * 4);
    uint64_t sec = ticks / 100;
    if (bgcache && sec == bg_sec) { copy_px(fb.base, bgcache); return; }
    if (scene) copy_px(fb.base, scene);
    int ts = theme.textsize; theme.textsize = 0;            /* fixed-size shell: only the font family applies */
    if (theme.wp == WP_DEPTH && set_depth && sky && theme.bigclk) draw_depth_clock();
    if (theme.wclock) draw_clock();
    if (theme.wsys) draw_system();
    if (theme.wcal) draw_calendar();
    draw_desktop_icons();
    theme.textsize = ts;
    if (bgcache && fb.base != bgcache) { copy_px(bgcache, fb.base); bg_sec = sec; }
}

bool desk_scene_rect(int x0, int y0, int x1, int y1) {
    if (!bgcache || ticks / 100 != bg_sec) return false;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > SW) x1 = SW;
    if (y1 > SH) y1 = SH;
    for (int y = y0; y < y1; y++) memcpy(fb.base + (size_t)y * SW + x0, bgcache + (size_t)y * SW + x0, (size_t)(x1 - x0) * 4);
    return true;
}
/* -------------------------------------------------------------------- icons */
#define P(v) ((v) * s / 44)

static void draw_app_icon(int kind, int x, int y, int s) {
    int r = s * 10 / 44 + 3;
    gfx_shadow(x, y, s, s, r, 5, 40);
    switch (kind) {
    case -1: /* launcher */
        gfx_rrect_v(x, y, s, s, r, 0x00F2F3F7, 0x00B9BDC9, 255);
        static const uint32_t dc[9] = { COL_RED, COL_ORANGE, 0x00FFD60A, COL_GREEN, COL_CYAN, COL_BLUE, COL_INDIGO, COL_PURPLE, 0x00FF5FA2 };
        for (int i = 0; i < 9; i++)
            gfx_circle(x + P(11) + (i % 3) * P(11), y + P(11) + (i / 3) * P(11), P(4) + 1, dc[i], 255);
        break;
    case APP_TERMINAL:
        gfx_rrect_v(x, y, s, s, r, 0x004A4F5C, 0x0016181E, 255);
        gfx_line(x + P(11), y + P(14), x + P(19), y + P(22), 0x0064D2FF, 3);
        gfx_line(x + P(19), y + P(22), x + P(11), y + P(30), 0x0064D2FF, 3);
        gfx_rrect(x + P(23), y + P(29), P(11), 3, 1, 0x00FFFFFF, 230);
        break;
    case APP_FILES:
        gfx_rrect_v(x, y, s, s, r, 0x005AC8FA, 0x000A6CE0, 255);
        gfx_rrect(x + P(8), y + P(11), P(15), P(10), 3, 0x00D8ECFF, 255);
        gfx_rrect_v(x + P(7), y + P(15), P(30), P(21), 4, 0x00FFFFFF, 0x00D4E6FB, 255);
        break;
    case APP_NOTEPAD:
        gfx_rrect_v(x, y, s, s, r, 0x00FFD84D, 0x00FF9500, 255);
        gfx_rrect(x + P(11), y + P(7), P(22), P(30), 3, 0x00FFFFFF, 250);
        for (int k = 0; k < 4; k++) gfx_rrect(x + P(15), y + P(13) + k * P(6), P(14) - (k == 3 ? P(5) : 0), 2, 1, 0x00B8BCC6, 255);
        break;
    case APP_WRITER:
        gfx_rrect_v(x, y, s, s, r, 0x005AB0FF, 0x000A5AD6, 255);
        gfx_rrect(x + P(10), y + P(6), P(24), P(32), 3, 0x00FFFFFF, 250);
        gfx_text_c(&font_med, x + P(22), y + P(8), "W", 0x000A5AD6);
        for (int k = 0; k < 2; k++) gfx_rrect(x + P(14), y + P(28) + k * P(5), P(16) - (k ? P(6) : 0), 2, 1, 0x00B8BCC6, 255);
        break;
    case APP_SHEETS:
        gfx_rrect_v(x, y, s, s, r, 0x0054D98C, 0x00158A3E, 255);
        gfx_rrect(x + P(8), y + P(8), P(28), P(28), 3, 0x00FFFFFF, 250);
        for (int k = 1; k < 4; k++) { gfx_fill_rect(x + P(8), y + P(8) + k * P(7), P(28), 1, 0x00B8BCC6); gfx_fill_rect(x + P(8) + k * P(7), y + P(8), 1, P(28), 0x00B8BCC6); }
        gfx_fill_rect(x + P(8), y + P(8), P(28), P(7), 0x00158A3E);
        break;
    case APP_CODE:
        gfx_rrect_v(x, y, s, s, r, 0x00404654, 0x0014161C, 255);
        gfx_text_c(&font_med, x + P(13), y + P(9), "<", 0x0064D2FF);
        gfx_text_c(&font_med, x + P(25), y + P(9), "/", 0x00FFB347);
        gfx_text_c(&font_med, x + P(32), y + P(9), ">", 0x0064D2FF);
        gfx_rrect(x + P(9), y + P(28), P(14), 3, 1, 0x00FF7AB2, 255);
        gfx_rrect(x + P(26), y + P(28), P(9), 3, 1, 0x0090E0A0, 255);
        break;
    case APP_SLIDES:
        gfx_rrect_v(x, y, s, s, r, 0x00FFB347, 0x00E8590C, 255);
        gfx_rrect(x + P(7), y + P(10), P(30), P(21), 3, 0x00FFFFFF, 250);
        gfx_rrect(x + P(11), y + P(14), P(14), 3, 1, 0x00E8590C, 255);
        gfx_rrect(x + P(11), y + P(20), P(20), 2, 1, 0x00B8BCC6, 255);
        gfx_rrect(x + P(11), y + P(24), P(16), 2, 1, 0x00B8BCC6, 255);
        gfx_rrect(x + P(17), y + P(33), P(10), 2, 1, 0x00FFFFFF, 230);
        break;
    case APP_PAINT:
        gfx_rrect_v(x, y, s, s, r, 0x00C77DFF, 0x005E5CE6, 255);
        gfx_circle(x + P(15), y + P(16), P(5), COL_RED, 255);
        gfx_circle(x + P(29), y + P(16), P(5), 0x00FFD60A, 255);
        gfx_circle(x + P(15), y + P(29), P(5), COL_GREEN, 255);
        gfx_circle(x + P(29), y + P(29), P(5), COL_CYAN, 255);
        break;
    case APP_TASKS:
        gfx_rrect_v(x, y, s, s, r, 0x0055E07A, 0x001E8E3E, 255);
        gfx_rrect(x + P(10), y + P(24), P(6), P(10), 2, 0x00FFFFFF, 255);
        gfx_rrect(x + P(19), y + P(16), P(6), P(18), 2, 0x00FFFFFF, 255);
        gfx_rrect(x + P(28), y + P(9),  P(6), P(25), 2, 0x00FFFFFF, 255);
        break;
    case APP_BREAKOUT:
        gfx_rrect_v(x, y, s, s, r, 0x00FF6B81, 0x00B8184A, 255);
        for (int i = 0; i < 4; i++) gfx_rrect(x + P(7) + i * P(8), y + P(9), P(7), P(5), 1, i & 1 ? 0x00FFD60A : 0x00FFFFFF, 235);
        gfx_circle(x + P(24), y + P(26), P(3) + 1, 0x00FFFFFF, 255);
        gfx_rrect(x + P(13), y + P(34), P(18), P(4), 2, 0x00FFFFFF, 255);
        break;
    case APP_BROWSER:
        gfx_rrect_v(x, y, s, s, r, 0x0064D2FF, 0x000A5BD8, 255);
        gfx_circle(x + s / 2, y + s / 2, P(14), 0x00FFFFFF, 235);
        gfx_circle(x + s / 2, y + s / 2, P(11), 0x0034A0F0, 255);
        gfx_line(x + P(9), y + s / 2, x + P(35), y + s / 2, 0x00FFFFFF, 2);
        gfx_line(x + s / 2, y + P(9), x + s / 2, y + P(35), 0x00FFFFFF, 2);
        gfx_rrect_border(x + P(16), y + P(10), P(12), P(24), P(6), 0x00FFFFFF, 255);
        gfx_line(x + P(11), y + P(17), x + P(33), y + P(17), 0x00FFFFFF, 1);
        gfx_line(x + P(11), y + P(27), x + P(33), y + P(27), 0x00FFFFFF, 1);
        break;
    case APP_PLAYER:
        gfx_rrect_v(x, y, s, s, r, 0x00FF5F7E, 0x00D1215B, 255);
        gfx_circle(x + P(17), y + P(30), P(5), 0x00FFFFFF, 255);
        gfx_rrect(x + P(20), y + P(10), 3, P(21), 1, 0x00FFFFFF, 255);
        gfx_line(x + P(21), y + P(10), x + P(32), y + P(15), 0x00FFFFFF, 3);
        break;
    case APP_PHOTOS:
        gfx_rrect_v(x, y, s, s, r, 0x0064D2FF, 0x00BF5AF2, 255);
        gfx_rrect(x + P(8), y + P(10), P(28), P(24), 4, 0x00FFFFFF, 245);
        gfx_circle(x + P(16), y + P(17), P(3) + 1, 0x00FFD60A, 255);
        gfx_line(x + P(10), y + P(31), x + P(19), y + P(22), 0x0034C759, 3);
        gfx_line(x + P(19), y + P(22), x + P(27), y + P(31), 0x0034C759, 3);
        break;
    case APP_SETTINGS:
        gfx_rrect_v(x, y, s, s, r, 0x00B4B9C6, 0x00596070, 255);
        for (int i = 0; i < 3; i++) {
            gfx_rrect(x + P(9), y + P(10) + i * P(10), P(26), 3, 1, 0x00FFFFFF, 220);
            gfx_circle(x + P(14) + ((i * 11) % 17), y + P(10) + i * P(10) + 1, P(4), 0x00FFFFFF, 255);
        }
        break;
    case APP_INSTALLER:
        gfx_rrect_v(x, y, s, s, r, 0x0034C759, 0x00128A3A, 255);
        gfx_line(x + s / 2, y + P(10), x + s / 2, y + P(27), 0x00FFFFFF, 3);
        gfx_line(x + s / 2 - P(7), y + P(21), x + s / 2, y + P(29), 0x00FFFFFF, 3); gfx_line(x + s / 2 + P(7), y + P(21), x + s / 2, y + P(29), 0x00FFFFFF, 3);
        gfx_rrect(x + P(10), y + P(33), P(24), 3, 1, 0x00FFFFFF, 255);
        break;
    case APP_AI:
        gfx_rrect_v(x, y, s, s, r, 0x00B57BFF, 0x004A2FD0, 255);
        gfx_rrect(x + P(8), y + P(9), P(28), P(20), 6, 0x00FFFFFF, 245);
        gfx_line(x + P(14), y + P(29), x + P(12), y + P(35), 0x00FFFFFF, 3);
        gfx_circle(x + P(16), y + P(19), P(2) + 1, 0x004A2FD0, 255); gfx_circle(x + P(22), y + P(19), P(2) + 1, 0x004A2FD0, 255); gfx_circle(x + P(28), y + P(19), P(2) + 1, 0x004A2FD0, 255);
        break;
    case APP_STORE: gfx_rrect_v(x, y, s, s, r, 0x0064D2FF, COL_ACC_D, 255); gfx_rrect(x + P(12), y + P(17), P(20), P(15), 3, 0x00FFFFFF, 255); gfx_line(x + P(16), y + P(17), x + P(16), y + P(12), 0x00FFFFFF, 2); gfx_line(x + P(28), y + P(17), x + P(28), y + P(12), 0x00FFFFFF, 2); gfx_line(x + P(16), y + P(12), x + P(28), y + P(12), 0x00FFFFFF, 2); break;
    default: /* about */
        gfx_rrect_v(x, y, s, s, r, 0x00A8A8AF, 0x0048484D, 255);
        gfx_circle(x + s / 2, y + P(13), P(3) + 1, 0x00FFFFFF, 255);
        gfx_rrect(x + s / 2 - P(2) - 1, y + P(19), P(4) + 2, P(14), 2, 0x00FFFFFF, 255);
        break;
    }
    gfx_rrect(x + 1, y + 1, s - 2, s * 46 / 100, r - 1, 0x00FFFFFF, 30);           /* glass sheen */
    gfx_rrect_border(x, y, s, s, r, 0x00FFFFFF, 60);
    gfx_rrect_border(x + 1, y + 1, s - 2, s - 2, r - 1, 0x00000000, 22);             /* inner edge for depth */
}

/* --------------------------------------------------------------------- dock */
static int dk_x[NDOCK], dk_s[NDOCK], dk_y0, dk_bx, dk_bw, dk_by, dk_bh;
static bool dk_visible = true;

static void dock_layout(int mx, int my) {
    int total = 0;
    bool near = set_magnify && my > SH - 120;
    for (int i = 0; i < NDOCK; i++) {
        int base = ICON + GAP * 0;
        int s = base;
        if (near) {
            int cx = SW / 2 + (i - NDOCK / 2) * (ICON + GAP);        /* rest centre estimate */
            int d = mx - cx; if (d < 0) d = -d;
            if (d < 110) s = base + (base * 5 / 10) * (110 - d) / 110;
        }
        dk_s[i] = s;
        total += s + (i ? GAP : 0);
    }
    dk_bw = total + DOCK_PAD * 2;
    dk_bh = ICON + 22;
    dk_bx = (SW - dk_bw) / 2;
    dk_by = SH - dk_bh - 12;
    int x = dk_bx + DOCK_PAD;
    for (int i = 0; i < NDOCK; i++) { dk_x[i] = x; x += dk_s[i] + GAP; }
    dk_y0 = dk_by + dk_bh - 11;                    /* icon bottoms sit here */
    if (!theme.dockhide || my >= SH - 6) dk_visible = true;
    else if (my < dk_by - 20) dk_visible = false;
}

static int dock_hit(int mx, int my) {
    if (!dk_visible) return -1;
    if (!in_rect(mx, my, dk_bx - 6, SH - 150, dk_bw + 12, 150)) return -1;
    for (int i = 0; i < NDOCK; i++)
        if (mx >= dk_x[i] - GAP / 2 && mx < dk_x[i] + dk_s[i] + GAP / 2 && my >= dk_y0 - dk_s[i] - 6) return i;
    return -1;
}

static void draw_dock(void) {
    dock_layout(mouse.x, mouse.y);
    if (!dk_visible) return;
    gfx_shadow(dk_bx, dk_by, dk_bw, dk_bh, 22, 10, 50);
    gfx_glass(dk_bx, dk_by, dk_bw, dk_bh, 22, 0x00FFFFFF, 46, 8);
    int hov = dock_hit(mouse.x, mouse.y);
    for (int i = 0; i < NDOCK; i++) {
        int s = dk_s[i], y = dk_y0 - s;
        draw_app_icon(dock_app[i], dk_x[i], y, s);
        if (dock_app[i] >= 0 && wm_app_windows(dock_app[i]) > 0)
            gfx_circle(dk_x[i] + s / 2, dk_by + dk_bh - 5, 2, 0x00FFFFFF, 230);
    }
    if (hov >= 0) {
        const char *name = dock_app[hov] < 0 ? "Launcher" : app_names[dock_app[hov]];
        int tw = gfx_text_w(&font_ui, name) + 22;
        int tx = dk_x[hov] + dk_s[hov] / 2 - tw / 2, ty = dk_y0 - dk_s[hov] - 38;
        gfx_glass(tx, ty, tw, 26, 13, 0x00181C28, 120, 5);
        gfx_text(&font_ui, tx + 11, ty + 4, name, 0x00FFFFFE);
    }
}

/* ------------------------------------------------------------------ top bar */
static void draw_power_icon(int cx, int cy, uint32_t c) {
    for (int a = 0; a < 60; a++) {                       /* ring with a gap at the top */
        if (a > 52 || a < 8) continue;
        gfx_circle(cx + isin(a) * 6 / 1024, cy - icos(a) * 6 / 1024, 1, c, 255);
    }
    gfx_rrect(cx - 1, cy - 8, 2, 8, 1, c, 255);
}

static void draw_topbar(void) {
    int ts = theme.textsize; theme.textsize = 0;
    if (theme.topbar == 1) gfx_fill_rect(0, 0, SW, BAR_H, 0x00161C2E);
    else if (theme.topbar == 2) gfx_fill_rect_a(0, 0, SW, BAR_H, 0x00161C2E, 40);
    else gfx_glass(0, 0, SW, BAR_H, 0, 0x00161C2E, 110, 7);
    gfx_fill_rect_a(0, BAR_H - 1, SW, 1, 0x00FFFFFF, 36);
    gfx_rrect_v(10, 6, 16, 16, 5, 0x0064D2FF, 0x000A84FF, 255);
    gfx_text(&font_ub, 34, 5, "Friday OS", 0x00FFFFFE);
    static char dt[40], t[40]; static uint64_t t_sec = ~0ULL;
    if (ticks / 100 != t_sec) {              /* CMOS port reads are slow: refresh once a second */
        t_sec = ticks / 100;
        int h, m, s, Y, M, D;
        rtc_get(&h, &m, &s);
        rtc_date(&Y, &M, &D);
        dt[0] = 0;
        if (M >= 1 && M <= 12)
        { char hm[16]; time_hm(hm, sizeof hm, h, m, true); ksnprintf(dt, sizeof dt, "%s %d %s   %s", dow_names[dow_of(Y, M, D)], D, month_names[M - 1], hm); }
    }
    if (dt[0]) gfx_text(&font_ui, 112, 5, dt, 0x00E8EEFA);
    int px = SW - 24;
    bool hot = in_rect(mouse.x, mouse.y, px - 14, 0, 28, BAR_H) || power_open;
    if (hot) gfx_rrect(px - 14, 3, 28, BAR_H - 6, 8, 0x00FFFFFF, 60);
    draw_power_icon(px, BAR_H / 2 + 1, 0x00FFFFFF);
    if (net.present && net.bound) { char ip[16]; net_ip_str(net.ip, ip); ksnprintf(t, sizeof t, "%s", ip); }
    else ksnprintf(t, sizeof t, "%s", net.present ? "connecting..." : "offline");
    gfx_text(&font_ui, px - 24 - gfx_text_w(&font_ui, t) - 90, 5, t, 0x00A8E6C0);
    ksnprintf(t, sizeof t, "RAM %lu MB", (unsigned long)((mem_total_kb() - mem_free_kb()) / 1024));
    gfx_text(&font_ui, px - 24 - gfx_text_w(&font_ui, t), 5, t, 0x00E8EEFA);
    theme.textsize = ts;
}

/* ------------------------------------------------------------ notifications */
#define NN 4
static struct { char title[24], body[48]; uint64_t until; } nt[NN];

void notify(const char *title, const char *body) {
    if (!set_notify) return;
    if (theme.sndnotify) beep(1320, 70);
    for (int i = NN - 1; i > 0; i--) nt[i] = nt[i - 1];
    kstrcpy_n(nt[0].title, title, sizeof nt[0].title);
    kstrcpy_n(nt[0].body, body, sizeof nt[0].body);
    nt[0].until = ticks + 500;
}

int notify_active(void) { int n = 0; for (int i = 0; i < NN; i++) if (nt[i].until > ticks) n++; return n; }

static void draw_notifications(void) {
    int row = 0;
    for (int i = 0; i < NN; i++) {
        if (nt[i].until <= ticks) continue;
        int w = 300, h = 54, x = SW - w - 14, y = BAR_H + 10 + row * (h + 8);
        gfx_shadow(x, y, w, h, 14, 8, 50);
        gfx_glass(x, y, w, h, 14, 0x00181C28, 140, 8);
        gfx_rrect_v(x + 12, y + 13, 28, 28, 8, 0x0064D2FF, COL_INDIGO, 255);
        gfx_text(&font_ub, x + 52, y + 9, nt[i].title, 0x00FFFFFE);
        gfx_text(&font_ui, x + 52, y + 28, nt[i].body, 0x00D4DCEE);
        row++;
    }
}

bool desk_shell_overlaps(int x0, int y0, int x1, int y1) {
    (void)x0; (void)x1;
    if (desk_modal() || friday_status()) return true;
    if (y0 < BAR_H + 6) return true;                                 /* top bar */
    if (y1 > SH - 100) return true;                                  /* dock and its shadow (the tooltip only shows on hover, which redraws everything) */
    for (int i = 0; i < NN; i++) if (nt[i].until > ticks) return true;
    return false;
}

static void draw_friday(void) {
    const char *s = friday_status();
    int pulse = (int)(ticks / 4) % 60;
    int r = 5 + (isin(pulse) + 1024) * 2 / 2048;
    if (!s) { gfx_circle(SW / 2, BAR_H / 2, 4, 0x0064D2FF, 90); return; }
    char t[64];
    ksnprintf(t, sizeof t, "\"%s\"", s);
    int tw = gfx_text_w(&font_ui, t) + 44, x = SW / 2 - tw / 2;
    gfx_rrect(x, 3, tw, BAR_H - 6, 11, COL_INDIGO, 200);
    gfx_circle(x + 14, BAR_H / 2, r + 3, 0x0064D2FF, 70);
    gfx_circle(x + 14, BAR_H / 2, r, 0x00FFFFFF, 255);
    gfx_text(&font_ui, x + 30, 5, t, 0x00FFFFFE);
}

/* ---------------------------------------------------------------- power menu */
static int pm_x(void) { return SW - 176; }
static void draw_power_menu(void) {
    int x = pm_x(), y = BAR_H + 6, w = 164, h = 84;
    gfx_shadow(x, y, w, h, 14, 10, 50);
    gfx_glass(x, y, w, h, 14, 0x00181C28, 150, 8);
    static const char *items[2] = { "Restart", "Shut down" };
    for (int i = 0; i < 2; i++) {
        int iy = y + 8 + i * 34;
        bool hot = in_rect(mouse.x, mouse.y, x + 6, iy, w - 12, 30);
        if (hot) gfx_rrect(x + 6, iy, w - 12, 30, 8, COL_ACC, 255);
        gfx_text(&font_ui, x + 20, iy + 7, items[i], 0x00FFFFFE);
    }
}

/* ----------------------------------------------------------------- launcher */
static bool match(const char *name) {
    if (!qlen) return true;
    for (int i = 0; name[i]; i++) {
        int k = 0;
        while (k < qlen) {
            char a = name[i + k], b = query[k];
            if (a >= 'A' && a <= 'Z') a += 32;
            if (b >= 'A' && b <= 'Z') b += 32;
            if (a != b) break;
            k++;
        }
        if (k == qlen) return true;
    }
    return false;
}

static int lc_list[NAPPS + PKG_MAX + UAPP_MAX], lc_n;
static const char *lc_name(int id) { return id >= 2000 ? u_apps[id - 2000].name : id >= 1000 ? pkg_title(id - 1000) : app_names[id]; }
static void lc_launch(int id) { if (id >= 2000) wm_launch_user(id - 2000); else if (id >= 1000) pkg_run(id - 1000); else wm_launch(id); }
static int lc_scroll;                                   /* first visible row of the app grid */
#define LC_Y0 170
static int lc_vis_rows(void) { int r = (SH - LC_Y0 - 30) / 120; return r < 1 ? 1 : r; }
static int lc_max_scroll(void) { int rows = (lc_n + 5) / 6, m = rows - lc_vis_rows(); return m < 0 ? 0 : m; }
static void lc_clamp(void) { int m = lc_max_scroll(); if (lc_scroll > m) lc_scroll = m; if (lc_scroll < 0) lc_scroll = 0; }
static bool lc_visible(int i) { int r = i / 6 - lc_scroll; return r >= 0 && r < lc_vis_rows(); }
static void lc_pos(int i, int *x, int *y) {
    int cols = 6, cw = 130;
    int gx = (SW - cols * cw) / 2;
    *x = gx + (i % cols) * cw + (cw - 64) / 2;
    *y = LC_Y0 + (i / cols - lc_scroll) * 120;
}
void desk_wheel(int dz) { if (launcher_open) { lc_scroll += dz > 0 ? 1 : -1; lc_clamp(); } }
static const int lc_order[NAPPS] = { APP_TERMINAL, APP_AI, APP_BROWSER, APP_FILES, APP_NOTEPAD, APP_WRITER, APP_SHEETS, APP_SLIDES, APP_CODE, APP_PHOTOS, APP_PLAYER, APP_PAINT, APP_BREAKOUT, APP_STORE, APP_TASKS, APP_SETTINGS, APP_INSTALLER, APP_ABOUT };

static void draw_launcher(void) {
    gfx_blur_region(0, 0, SW, SH, 12);
    gfx_blur_region(0, 0, SW, SH, 12);
    gfx_fill_rect_a(0, 0, SW, SH, 0x000E1424, 120);
    int bw = 420, bx = (SW - bw) / 2, by = 90;
    gfx_glass(bx, by, bw, 40, 20, 0x00FFFFFF, 40, 6);
    gfx_circle(bx + 24, by + 19, 6, 0x00FFFFFF, 0);                 /* placeholder (no-op) */
    gfx_circle(bx + 24, by + 18, 6, 0x00D8E0F0, 255);
    gfx_circle(bx + 24, by + 18, 4, 0x00606C86, 255);
    gfx_line(bx + 28, by + 22, bx + 33, by + 27, 0x00D8E0F0, 2);
    if (qlen) {
        int ex = gfx_text(&font_med, bx + 46, by + 9, query, 0x00FFFFFE);
        if ((ticks / 50) % 2 == 0) gfx_fill_rect(ex + 2, by + 9, 2, 20, 0x0064D2FF);
    } else {
        gfx_text(&font_med, bx + 46, by + 9, "Search", 0x00A8B4CC);
    }
    lc_n = 0;
    for (int i = 0; i < NAPPS; i++) if (match(app_names[lc_order[i]])) lc_list[lc_n++] = lc_order[i];
    for (int i = 0; i < u_napps; i++) if (match(u_apps[i].name)) lc_list[lc_n++] = 2000 + i;
    for (int i = 0; i < pkg_count(); i++) if (match(pkg_title(i))) lc_list[lc_n++] = 1000 + i;
    lc_clamp();
    for (int i = 0; i < lc_n; i++) {
        if (!lc_visible(i)) continue;
        int x, y; lc_pos(i, &x, &y);
        bool hot = in_rect(mouse.x, mouse.y, x - 20, y - 10, 104, 104);
        if (hot || (i == 0 && qlen)) gfx_rrect(x - 20, y - 10, 104, 104, 18, 0x00FFFFFF, 40);
        if (lc_list[i] >= 2000) pkg_icon(x, y, 64, u_apps[lc_list[i] - 2000].name);
        else if (lc_list[i] >= 1000) pkg_icon(x, y, 64, pkg_title(lc_list[i] - 1000)); else draw_app_icon(lc_list[i], x, y, 64);
        gfx_text_shadow(&font_ui, x + 32 - gfx_text_w(&font_ui, lc_name(lc_list[i])) / 2, y + 74, lc_name(lc_list[i]), 0x00FFFFFE);
    }
    if (lc_max_scroll() > 0) {                                  /* scroll bar + count */
        int th = SH - LC_Y0 - 30, bh = th * lc_vis_rows() / ((lc_n + 5) / 6);
        int by2 = LC_Y0 + (th - bh) * lc_scroll / lc_max_scroll();
        gfx_rrect(SW - 20, LC_Y0, 6, th, 3, 0x00FFFFFF, 30);
        gfx_rrect(SW - 20, by2, 6, bh, 3, 0x00FFFFFF, 140);
    }
    char cnt[32]; ksnprintf(cnt, sizeof cnt, "%d apps", lc_n);
    gfx_text(&font_sm, bx + bw - gfx_text_w(&font_sm, cnt), by + 46, cnt, 0x00A8B4CC);
}

void desk_toggle_launcher(void) { if (!launcher_open) pkg_reload(); launcher_open = !launcher_open; qlen = 0; query[0] = 0; lc_scroll = 0; power_open = false; }
static void launcher_close(void) { launcher_open = false; qlen = 0; query[0] = 0; lc_scroll = 0; }

/* ---------------------------------------------------------------- interface */
void desk_draw_shell(void) {
    if (launcher_open) { draw_launcher(); return; }
    draw_topbar();
    draw_friday();
    draw_dock();
    if (power_open) draw_power_menu();
    draw_notifications();
}

bool desk_modal(void) { return launcher_open || power_open; }

bool desk_key(int ch) {
    if (launcher_open) {
        if (ch == 27) launcher_close();
        else if (ch == '\n') {
            lc_n = 0;
            for (int i = 0; i < NAPPS && !lc_n; i++) if (match(app_names[lc_order[i]])) lc_list[lc_n++] = lc_order[i];
            for (int i = 0; i < u_napps && !lc_n; i++) if (match(u_apps[i].name)) lc_list[lc_n++] = 2000 + i;
            for (int i = 0; i < pkg_count() && !lc_n; i++) if (match(pkg_title(i))) lc_list[lc_n++] = 1000 + i;
            if (lc_n) { int a = lc_list[0]; launcher_close(); lc_launch(a); } else launcher_close();
        }
        else if (ch == KEY_DOWN) { lc_scroll++; lc_clamp(); }
        else if (ch == KEY_UP) { lc_scroll--; lc_clamp(); }
        else if (ch == KEY_PGDN) { lc_scroll += lc_vis_rows(); lc_clamp(); }
        else if (ch == KEY_PGUP) { lc_scroll -= lc_vis_rows(); lc_clamp(); }
        else if (ch == '\b') { if (qlen) query[--qlen] = 0; lc_scroll = 0; }
        else if (ch >= 32 && ch < 127 && qlen < (int)sizeof query - 1) { query[qlen++] = (char)ch; query[qlen] = 0; lc_scroll = 0; }
        return true;
    }
    if (power_open && ch == 27) { power_open = false; return true; }
    return false;
}

bool desk_press(int mx, int my) {
    if (launcher_open) {
        for (int i = 0; i < lc_n; i++) {
            if (!lc_visible(i)) continue;
            int x, y; lc_pos(i, &x, &y);
            if (in_rect(mx, my, x - 20, y - 10, 104, 104)) { int a = lc_list[i]; launcher_close(); lc_launch(a); return true; }
        }
        if (!in_rect(mx, my, (SW - 420) / 2, 90, 420, 40)) launcher_close();
        return true;
    }
    if (power_open) {
        int x = pm_x(), y = BAR_H + 6;
        power_open = false;
        if (in_rect(mx, my, x + 6, y + 8, 152, 30)) power_reboot();
        else if (in_rect(mx, my, x + 6, y + 42, 152, 30)) power_shutdown();
        return true;
    }
    if (my < BAR_H) {
        if (mx >= SW - 40) power_open = true;
        return true;
    }
    dock_layout(mx, my);
    int hit = dock_hit(mx, my);
    if (hit >= 0) {
        if (dock_app[hit] < 0) { pkg_reload(); launcher_open = true; qlen = 0; query[0] = 0; lc_scroll = 0; }
        else wm_toggle_app(dock_app[hit]);
        return true;
    }
    return false;
}

bool desk_hover(int mx, int my) {
    dock_layout(mx, my);
    int sig = 0;
    if (my > SH - 150) sig = 1000 + mx;                  /* magnification follows the pointer */
    if (my < BAR_H && mx >= SW - 40) sig = 5;
    if (power_open) sig += 7 * 4096 + (my > BAR_H + 40 ? 1 : 0);
    if (launcher_open) sig += my / 40 * 64 + mx / 40 + 99999;
    bool ch = sig != hover_sig;
    hover_sig = sig;
    return ch;
}
