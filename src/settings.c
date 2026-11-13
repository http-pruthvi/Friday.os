#include "kernel.h"

/* Settings: sidebar of categories + detail pane (macOS / Windows style, neutral colours).
   Immediate-mode: draw() lays the pane out and records every clickable rect in hits[]; mouse() reads them. */
#define SW_W 800
#define SW_H 540
#define SB_W 208
#define RH 44                                   /* row height */
#define NHIT 128
#define NPIC 8

enum { C_NETWORK, C_BLUETOOTH, C_DISPLAY, C_SOUND, C_NOTIF, C_APPEAR, C_WALL, C_DOCK, C_LOCK, C_PRIVACY, C_USERS,
       C_TIME, C_LANG, C_ACCESS, C_STORAGE, C_POWER, C_DEV, C_ABOUT, C_COUNT };
static const char *const cat_name[C_COUNT] = { "Network", "Bluetooth", "Display", "Sound", "Notifications", "Appearance",
    "Wallpaper", "Desktop & Dock", "Lock Screen", "Privacy & Security", "Users", "Date & Time", "Language & Region",
    "Accessibility", "Storage", "Power", "Developer", "About" };
static const bool cat_gap_before[C_COUNT] = { 0, 0, 0, 0, 0, 1, 0, 0, 1, 0, 0, 1, 0, 0, 0, 0, 1, 0 };

enum { H_NONE, H_CAT, H_SEARCH, H_DEPTH, H_MAGNIFY, H_NOTIF, H_DARK, H_ACCENT, H_WPB, H_WPP, H_WPFIT, H_PGL, H_PGR,
       H_LOCKSET, H_LOCKNOW, H_SYSPROT, H_VOL, H_TEST, H_SHUT, H_REBOOT, H_NAME, H_TZM, H_TZP, H_TZ0, H_KBD,
       H_REDUCE_T, H_REDUCE_M, H_RADIUS, H_SHADOW, H_BLUR, H_TOPBAR, H_DOCKSZ, H_DOCKHIDE, H_DDOPEN, H_DDPICK, H_FONT, H_TEXTSZ, H_WCLOCK, H_WSYS, H_WCAL, H_BIGCLK, H_ICONSZ,
       H_CURSOR, H_CURSORSZ, H_SND, H_SNDCLICK, H_SNDNOTIFY, H_SNDSTART, H_BOOTLOGO, H_LKCLOCK, H_LKNAME, H_LKDIM, H_LKIDLE, H_INSTALLER, H_PRESET, H_HUE, H_AMPM, H_ANIM, H_WPAUTO };

typedef struct { int x, y, w, h, id, v; } hit_t;
typedef struct {
    int cat, nh, drag, page, npics, ncur;
    hit_t hit[NHIT];
    char names[NPIC * 4][16];
    char search[16]; int slen;
    bool edit_name; char ebuf[24]; int elen;
    int scroll, maxscroll;                      /* detail pane scroll (px) */
    int open;                                   /* id of the drop-down whose list is open (0 = none) */
    int ov_x, ov_y, ov_w, ov_n, ov_sel; const char *const *ov_opts;
} st_t;

/* ---- drawing helpers ---- */
static int clip_y0, clip_y1, pane_bottom;                 /* while a pane is drawn: visible band + lowest pixel used (for scrolling) */
static void reg(st_t *s, int x, int y, int w, int h, int id, int v) {
    if (clip_y1 && (y + h <= clip_y0 || y >= clip_y1)) return;
    if (s->nh < NHIT) s->hit[s->nh++] = (hit_t){ x, y, w, h, id, v };
}

static void card(int x, int y, int w, int rows) {
    if (y + rows * RH > pane_bottom) pane_bottom = y + rows * RH;
    gfx_rrect(x, y, w, rows * RH, 10, 0x00FFFFFF, 255);
    gfx_rrect_border(x, y, w, rows * RH, 10, 0x00000000, 22);
    for (int i = 1; i < rows; i++) gfx_fill_rect(x + 16, y + i * RH, w - 16, 1, COL_LINE);
}

static void rowtxt(int x, int y, int w, const char *label, const char *val) {
    gfx_text(&font_ui, x + 16, y + (RH - 16) / 2, label, COL_INK);
    if (val) { int tw = gfx_text_w(&font_ui, val); gfx_text(&font_ui, x + w - 16 - tw, y + (RH - 16) / 2, val, COL_INK2); }
}

static const char *const onoff[2] = { "Off", "On" };
static const char *const cur_lab[3] = { "Classic", "Inverted", "Accent" }, *const cursz_lab[2] = { "Normal", "Large" };
static const char *const lkbg_lab[2] = { "Dim", "Dark" }, *const lkidle_lab[4] = { "Never", "1 minute", "5 minutes", "15 minutes" };
static const char *const preset_lab[6] = { "Choose...", "Default", "Sakura", "Midnight", "Ocean", "Mono" };
static const char *const fmt_lab[2] = { "24-hour", "12-hour" };
static const char *const wpa_lab[6] = { "Off", "Every minute", "Every 5 minutes", "Every 30 minutes", "Every hour", "By time of day" };
static int cur_cx;                                              /* content x of the Settings window while drawing */
static int hue_x, hue_w;                                        /* hue strip geometry, window-content coordinates */

static uint32_t hue_rgb(int h) {                                /* h 0..359, vivid but not harsh */
    int sect = h / 60 % 6, f = (h % 60) * 255 / 60, hi = 242, lo = 40, mid_up = lo + (hi - lo) * f / 255, mid_dn = hi - (hi - lo) * f / 255;
    int r, g, b;
    switch (sect) { case 0: r = hi; g = mid_up; b = lo; break; case 1: r = mid_dn; g = hi; b = lo; break; case 2: r = lo; g = hi; b = mid_up; break;
                    case 3: r = lo; g = mid_dn; b = hi; break; case 4: r = mid_up; g = lo; b = hi; break; default: r = hi; g = lo; b = mid_dn; }
    return ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
}
static const char *const boot_lab[2] = { "Text", "Logo" };

static void dropdown(st_t *s, int rx, int y, int bw, int id, const char *const *opts, int n, int sel) {
    int bx = rx - bw, by = y + (RH - 26) / 2;
    gfx_rrect(bx, by, bw, 26, 7, 0x00F3F4F6, 255);
    gfx_rrect_border(bx, by, bw, 26, 7, 0x00000000, s->open == id ? 90 : 45);
    gfx_text(&font_ui, bx + 12, by + 5, opts[sel], COL_INK);
    int cx = bx + bw - 16, cy = by + 13;                                         /* chevron */
    gfx_line(cx - 4, cy - 2, cx, cy + 2, COL_INK2, 2); gfx_line(cx, cy + 2, cx + 4, cy - 2, COL_INK2, 2);
    reg(s, bx, by, bw, 26, H_DDOPEN, id);
    if (s->open == id) { s->ov_x = bx; s->ov_y = by + 30; s->ov_w = bw; s->ov_opts = opts; s->ov_n = n; s->ov_sel = sel; }
}

static void toggle(st_t *s, int x, int y, int w, int id, bool on) {            /* On / Off drop-down, right-aligned in a row */
    dropdown(s, x + w - 16, y, 84, id, onoff, 2, on ? 1 : 0);
}

static int button(st_t *s, int rx, int y, const char *label, int id, int v) {   /* right edge at rx; returns left edge */
    int bw = gfx_text_w(&font_ui, label) + 24, bh = 26, bx = rx - bw, by = y + (RH - bh) / 2;
    gfx_rrect(bx, by, bw, bh, 7, 0x00F3F4F6, 255);
    gfx_rrect_border(bx, by, bw, bh, 7, 0x00000000, 45);
    gfx_text(&font_ui, bx + 12, by + 5, label, COL_INK);
    reg(s, bx, by, bw, bh, id, v);
    return bx;
}

static void segmented(st_t *s, int x, int y, int w, const char *const *lab, int n, int sel, int id) {
    if (y + 28 > pane_bottom) pane_bottom = y + 28;
    gfx_rrect(x, y, w, 28, 8, 0x00E4E6EA, 255);
    int sw = (w - 4) / n;
    for (int i = 0; i < n; i++) {
        int sx = x + 2 + i * sw;
        if (i == sel) { gfx_rrect(sx, y + 2, sw, 24, 6, 0x00FFFFFF, 255); gfx_rrect_border(sx, y + 2, sw, 24, 6, 0x00000000, 40); }
        gfx_text(&font_ui, sx + sw / 2 - gfx_text_w(&font_ui, lab[i]) / 2, y + 6, lab[i], i == sel ? COL_INK : COL_INK2);
        reg(s, sx, y, sw, 28, id, i);
    }
}

static void note(int x, int y, const char *t) { if (y + 16 > pane_bottom) pane_bottom = y + 16; gfx_text(&font_sm, x + 4, y, t, COL_INK2); }

/* small monochrome category glyphs, 16x16 */
static void glyph(int c, int x, int y, uint32_t k) {
    switch (c) {
    case C_NETWORK:   gfx_circle(x + 8, y + 8, 7, k, 255); gfx_circle(x + 8, y + 8, 5, 0x00E9EBEF, 255); gfx_line(x + 1, y + 8, x + 15, y + 8, k, 1); gfx_line(x + 8, y + 1, x + 8, y + 15, k, 1); break;
    case C_BLUETOOTH: gfx_line(x + 4, y + 4, x + 12, y + 11, k, 2); gfx_line(x + 4, y + 12, x + 12, y + 5, k, 2); gfx_line(x + 8, y + 1, x + 8, y + 15, k, 2); break;
    case C_DISPLAY:   gfx_rrect(x, y + 1, 16, 10, 2, k, 255); gfx_fill_rect(x + 6, y + 11, 4, 3, k); gfx_fill_rect(x + 3, y + 14, 10, 2, k); break;
    case C_SOUND:     gfx_fill_rect(x + 1, y + 5, 4, 6, k); gfx_line(x + 5, y + 5, x + 10, y + 1, k, 2); gfx_line(x + 5, y + 11, x + 10, y + 15, k, 2); gfx_line(x + 12, y + 5, x + 14, y + 11, k, 1); break;
    case C_NOTIF:     gfx_rrect(x + 2, y + 2, 12, 10, 5, k, 255); gfx_fill_rect(x, y + 11, 16, 2, k); gfx_circle(x + 8, y + 14, 2, k, 255); break;
    case C_APPEAR:    gfx_circle(x + 8, y + 8, 7, k, 255); gfx_fill_rect(x + 8, y + 1, 8, 15, 0x00E9EBEF); gfx_circle(x + 8, y + 8, 7, k, 90); break;
    case C_WALL:      gfx_rrect(x, y + 1, 16, 13, 2, k, 255); gfx_circle(x + 11, y + 5, 2, 0x00E9EBEF, 255); gfx_line(x + 1, y + 13, x + 6, y + 8, 0x00E9EBEF, 2); gfx_line(x + 6, y + 8, x + 14, y + 13, 0x00E9EBEF, 2); break;
    case C_DOCK:      gfx_rrect(x, y + 10, 16, 5, 2, k, 255); gfx_rrect(x + 1, y + 1, 14, 7, 2, k, 120); break;
    case C_LOCK:      gfx_rrect(x + 1, y + 7, 14, 9, 2, k, 255); gfx_circle(x + 8, y + 6, 4, k, 255); gfx_circle(x + 8, y + 6, 2, 0x00E9EBEF, 255); gfx_fill_rect(x + 7, y + 10, 2, 3, 0x00E9EBEF); break;
    case C_PRIVACY:   gfx_rrect(x + 2, y, 12, 15, 5, k, 255); gfx_fill_rect(x + 7, y + 4, 2, 6, 0x00E9EBEF); break;
    case C_USERS:     gfx_circle(x + 8, y + 5, 4, k, 255); gfx_rrect(x + 1, y + 10, 14, 6, 3, k, 255); break;
    case C_TIME:      gfx_circle(x + 8, y + 8, 7, k, 255); gfx_circle(x + 8, y + 8, 5, 0x00E9EBEF, 255); gfx_line(x + 8, y + 8, x + 8, y + 4, k, 1); gfx_line(x + 8, y + 8, x + 11, y + 9, k, 1); break;
    case C_LANG:      gfx_rrect(x, y + 3, 16, 10, 2, k, 255); for (int i = 0; i < 4; i++) gfx_fill_rect(x + 2 + i * 3, y + 5, 2, 2, 0x00E9EBEF); gfx_fill_rect(x + 4, y + 9, 8, 2, 0x00E9EBEF); break;
    case C_ACCESS:    gfx_circle(x + 8, y + 3, 2, k, 255); gfx_line(x + 1, y + 6, x + 15, y + 6, k, 2); gfx_line(x + 8, y + 6, x + 8, y + 11, k, 2); gfx_line(x + 8, y + 11, x + 4, y + 15, k, 2); gfx_line(x + 8, y + 11, x + 12, y + 15, k, 2); break;
    case C_STORAGE:   gfx_rrect(x, y + 3, 16, 11, 3, k, 255); gfx_circle(x + 12, y + 10, 1, 0x00E9EBEF, 255); gfx_fill_rect(x + 3, y + 10, 6, 1, 0x00E9EBEF); break;
    case C_POWER:     gfx_circle(x + 8, y + 9, 6, k, 255); gfx_circle(x + 8, y + 9, 4, 0x00E9EBEF, 255); gfx_fill_rect(x + 7, y, 2, 8, k); break;
    case C_DEV:       gfx_line(x + 5, y + 3, x, y + 8, k, 2); gfx_line(x, y + 8, x + 5, y + 13, k, 2); gfx_line(x + 11, y + 3, x + 16, y + 8, k, 2); gfx_line(x + 16, y + 8, x + 11, y + 13, k, 2); break;
    default:          gfx_circle(x + 8, y + 8, 7, k, 255); gfx_fill_rect(x + 7, y + 7, 2, 6, 0x00E9EBEF); gfx_fill_rect(x + 7, y + 4, 2, 2, 0x00E9EBEF); break;
    }
}

/* ---- panes ---- */
static void ip_str(char *b, size_t n, uint32_t ip) {
    ksnprintf(b, n, "%u.%u.%u.%u", (ip >> 24) & 255, (ip >> 16) & 255, (ip >> 8) & 255, ip & 255);
}
static void mb_str(char *b, size_t n, uint64_t sectors) {
    uint64_t mb = sectors / 2048;
    if (mb >= 1024) ksnprintf(b, n, "%u.%u GB", (unsigned)(mb / 1024), (unsigned)(mb % 1024 * 10 / 1024));
    else ksnprintf(b, n, "%u MB", (unsigned)mb);
}

static void pane_network(st_t *s, int x, int y, int w) {
    char t[40];
    card(x, y, w, 3);
    rowtxt(x, y, w, "Status", !net.present ? "No network adapter" : net.bound ? "Connected" : net.link ? "Getting an address..." : "Cable unplugged");
    rowtxt(x, y + RH, w, "Adapter", net.present ? "Intel e1000" : "none");
    ksnprintf(t, sizeof t, "%02x:%02x:%02x:%02x:%02x:%02x", net.mac[0], net.mac[1], net.mac[2], net.mac[3], net.mac[4], net.mac[5]);
    rowtxt(x, y + 2 * RH, w, "MAC address", net.present ? t : "-");
    y += 3 * RH + 24;
    card(x, y, w, 4);
    ip_str(t, sizeof t, net.ip);   rowtxt(x, y, w, "IP address", net.bound ? t : "-");
    ip_str(t, sizeof t, net.mask); rowtxt(x, y + RH, w, "Subnet mask", net.bound ? t : "-");
    ip_str(t, sizeof t, net.gw);   rowtxt(x, y + 2 * RH, w, "Router", net.bound ? t : "-");
    ip_str(t, sizeof t, net.dns);  rowtxt(x, y + 3 * RH, w, "DNS server", net.bound ? t : "-");
    note(x, y + 4 * RH + 10, "Address is assigned automatically (DHCP). Wi-Fi is not supported yet, only wired Ethernet.");
    (void)s;
}

static void pane_bluetooth(st_t *s, int x, int y, int w) {
    card(x, y, w, 1);
    rowtxt(x, y, w, "Bluetooth", "Not available");
    note(x, y + RH + 10, "Friday OS has no Bluetooth driver yet.");
    (void)s;
}

static void pane_display(st_t *s, int x, int y, int w) {
    char t[40];
    card(x, y, w, 3);
    ksnprintf(t, sizeof t, "%d x %d", gfx_screen_w(), gfx_screen_h());
    rowtxt(x, y, w, "Resolution", t);
    rowtxt(x, y + RH, w, "Colour depth", "32-bit");
    rowtxt(x, y + 2 * RH, w, "Graphics", "UEFI framebuffer");
    note(x, y + 3 * RH + 10, "The resolution is set by the firmware at boot (VirtualBox: change the guest window / VBoxVGA settings).");
    (void)s;
}

static void pane_sound(st_t *s, int x, int y, int w) {
    char t[24];
    card(x, y, w, 7);
    rowtxt(x, y, w, "Output device", audio_ready() ? audio_name() : "None");
    gfx_text(&font_ui, x + 16, y + RH + 14, "Volume", COL_INK);
    int sx = x + 120, sw = w - 120 - 70, sy = y + RH + 21, v = audio_volume();
    gfx_rrect(sx, sy - 2, sw, 5, 2, 0x00D0D3D9, 255);
    gfx_rrect(sx, sy - 2, sw * v / 100 > 4 ? sw * v / 100 : 4, 5, 2, COL_ACC, 255);
    gfx_circle(sx + sw * v / 100, sy, 8, 0x00FFFFFE, 255);
    gfx_rrect_border(sx + sw * v / 100 - 8, sy - 8, 16, 16, 8, 0x00000000, 60);
    reg(s, sx - 8, sy - 12, sw + 16, 24, H_VOL, 0);
    ksnprintf(t, sizeof t, "%d%%", v);
    gfx_text(&font_ui, x + w - 16 - gfx_text_w(&font_ui, t), y + RH + 14, t, COL_INK2);
    gfx_text(&font_ui, x + 16, y + 2 * RH + 14, "Test sound", COL_INK);
    button(s, x + w - 16, y + 2 * RH, "Play", H_TEST, 0);
    rowtxt(x, y + 3 * RH, w, "System sounds (beeps)", NULL); toggle(s, x, y + 3 * RH, w, H_SND, theme.snd);
    rowtxt(x, y + 4 * RH, w, "Click sound", NULL);          toggle(s, x, y + 4 * RH, w, H_SNDCLICK, theme.sndclick);
    rowtxt(x, y + 5 * RH, w, "Notification sound", NULL);   toggle(s, x, y + 5 * RH, w, H_SNDNOTIFY, theme.sndnotify);
    rowtxt(x, y + 6 * RH, w, "Startup sound", NULL);        toggle(s, x, y + 6 * RH, w, H_SNDSTART, theme.sndstart);
    if (!audio_ready()) note(x, y + 7 * RH + 10, "No supported sound card found (AC97 or Intel HD Audio).");
}

static void pane_notif(st_t *s, int x, int y, int w) {
    card(x, y, w, 1);
    rowtxt(x, y, w, "Allow notifications", NULL);
    toggle(s, x, y, w, H_NOTIF, set_notify);
    note(x, y + RH + 10, "Banners that appear at the top right, for example when an app opens.");
}

static const char *const dark_lab[3] = { "Light", "Dark", "Auto" };
static void pane_appear(st_t *s, int x, int y, int w) {
    card(x, y, w, 4);
    rowtxt(x, y, w, "Preset", NULL); dropdown(s, x + w - 16, y, 150, H_PRESET, preset_lab, 6, 0);
    y += RH;
    gfx_text(&font_ui, x + 16, y + 14, "Appearance", COL_INK);
    segmented(s, x + w - 16 - 210, y + 8, 210, dark_lab, 3, theme.dark_mode, H_DARK);
    gfx_text(&font_ui, x + 16, y + 2 * RH + 14, "Custom colour", COL_INK);
    {   int sx = x + w - 16 - 280, sy = y + 2 * RH + 12;
        for (int i = 0; i < 28; i++) gfx_fill_rect(sx + i * 10, sy, 10, 20, hue_rgb(i * 360 / 28));
        gfx_rrect_border(sx - 1, sy - 1, 282, 22, 4, 0x00000000, 50);
        if (theme.accent == THEME_NACCENT) { for (int i = 0; i < 28; i++) if (hue_rgb(i * 360 / 28) == (uint32_t)theme.custom) gfx_rrect_border(sx + i * 10 - 2, sy - 3, 14, 26, 4, COL_INK, 255); }
        hue_x = sx - cur_cx; hue_w = 280;
        reg(s, sx, sy - 2, 280, 24, H_HUE, 0);
    }
    gfx_text(&font_ui, x + 16, y + RH + 14, "Accent colour", COL_INK);
    for (int i = 0; i < THEME_NACCENT; i++) {
        int cx = x + w - 16 - (THEME_NACCENT - i) * 26 + 10, cy = y + RH + RH / 2;
        if (i == theme.accent) gfx_circle(cx, cy, 10, COL_INK2, 255);
        if (i == theme.accent) gfx_circle(cx, cy, 8, 0x00FFFFFF, 255);
        gfx_circle(cx, cy, i == theme.accent ? 6 : 8, theme_accents[i], 255);
        reg(s, cx - 12, cy - 12, 24, 24, H_ACCENT, i);
    }
    y -= RH;
    note(x, y + 4 * RH + 10, "Auto uses dark from 19:00 to 07:00. The accent colour is used for switches and selections.");
    static const char *const rad_lab[4] = { "Square", "Small", "Medium", "Large" };
    static const char *const shd_lab[3] = { "Off", "Soft", "Strong" };
    static const char *const blr_lab[3] = { "Off", "Normal", "Strong" };
    static const char *const bar_lab[3] = { "Glass", "Solid", "Clear" };
    static const int rad_val[4] = { 0, 6, 12, 18 };
    int rsel = 2; for (int i = 0; i < 4; i++) if (rad_val[i] == theme.radius) rsel = i;
    y += 4 * RH + 34;
    card(x, y, w, 2);
    gfx_text(&font_ui, x + 16, y + 14, "Window corners", COL_INK);
    segmented(s, x + w - 16 - 280, y + 8, 280, rad_lab, 4, rsel, H_RADIUS);
    gfx_text(&font_ui, x + 16, y + RH + 14, "Window shadow", COL_INK);
    segmented(s, x + w - 16 - 280, y + RH + 8, 280, shd_lab, 3, theme.shadow, H_SHADOW);
    y += 2 * RH + 20;
    card(x, y, w, 2);
    gfx_text(&font_ui, x + 16, y + 14, "Glass blur", COL_INK);
    segmented(s, x + w - 16 - 280, y + 8, 280, blr_lab, 3, theme.blur, H_BLUR);
    gfx_text(&font_ui, x + 16, y + RH + 14, "Top bar", COL_INK);
    segmented(s, x + w - 16 - 280, y + RH + 8, 280, bar_lab, 3, theme.topbar, H_TOPBAR);
    note(x, y + 2 * RH + 10, "Glass blur Off makes the desktop faster on slow computers.");
    static const char *const fnt_lab[4] = { "Inter", "Carlito", "Serif", "Mono" };
    static const char *const txt_lab[2] = { "Default", "Large" };
    y += 2 * RH + 30;
    card(x, y, w, 2);
    gfx_text(&font_ui, x + 16, y + 14, "Font", COL_INK);
    segmented(s, x + w - 16 - 280, y + 8, 280, fnt_lab, 4, theme.font, H_FONT);
    gfx_text(&font_ui, x + 16, y + RH + 14, "Text size", COL_INK);
    segmented(s, x + w - 16 - 280, y + RH + 8, 280, txt_lab, 2, theme.textsize, H_TEXTSZ);
    note(x, y + 2 * RH + 10, "Large text can make dense apps (Sheets, Terminal) look crowded.");
}

static void pane_wall(st_t *s, int x, int y, int w) {
    static const uint32_t top[6] = { 0x001B2552, 0x002D3E61, 0x007A6FC4, 0x000B0B2E, 0x003A1C71, 0x00050818 };
    static const uint32_t bot[6] = { 0x00F2A38C, 0x004BA0BC, 0x00FFE3E8, 0x00E0509A, 0x00FFAF7B, 0x004B3B8F };
    int tw = (w - 2 * 12) / 3, th = 62;
    for (int i = 0; i < 6; i++) {
        int tx = x + (i % 3) * (tw + 12), ty = y + (i / 3) * (th + 26);
        gfx_rrect(tx, ty, tw, th, 8, top[i], 255);
        for (int r = 6; r < th - 2; r++) gfx_fill_rect(tx + 2, ty + r, tw - 4, 1, gfx_lerp(top[i], bot[i], r - 6, th - 8));
        bool sel = theme.wp == i;
        gfx_rrect_border(tx, ty, tw, th, 8, sel ? COL_INK : 0x00000000, sel ? 220 : 40);
        if (sel) gfx_rrect_border(tx + 1, ty + 1, tw - 2, th - 2, 7, COL_INK, 220);
        gfx_text(&font_sm, tx + tw / 2 - gfx_text_w(&font_sm, wp_names[i]) / 2, ty + th + 4, wp_names[i], sel ? COL_INK : COL_INK2);
        reg(s, tx, ty, tw, th + 20, H_WPB, i);
    }
    y += 2 * (th + 26) + 4;
    gfx_text(&font_ub, x + 4, y, "My pictures  (/PICS)", COL_INK);
    if (s->npics > NPIC) { button(s, x + w - 36, y - 10, "<", H_PGL, 0); button(s, x + w, y - 10, ">", H_PGR, 0); }
    y += 24;
    if (!s->npics) note(x, y + 4, "No pictures. Put .PNG / .JPG / .BMP files into the /PICS folder.");
    int pw = (w - 3 * 8) / 4;
    for (int k = 0; k < NPIC; k++) {
        int i = s->page * NPIC + k;
        if (i >= s->npics) break;
        int px = x + (k % 4) * (pw + 8), py = y + (k / 4) * 32;
        bool sel = theme.wp == WP_PICTURE && !kstrcmp(theme.wpfile, s->names[i]);
        gfx_rrect(px, py, pw, 26, 7, sel ? 0x00E4E6EA : 0x00FFFFFF, 255);
        gfx_rrect_border(px, py, pw, 26, 7, sel ? COL_INK : 0x00000000, sel ? 160 : 40);
        gfx_text(&font_sm, px + 8, py + 6, s->names[i], COL_INK);
        reg(s, px, py, pw, 26, H_WPP, i);
    }
    static const char *const fit[4] = { "Fill", "Fit", "Stretch", "Center" };
    gfx_text(&font_ui, x + 4, y + 74, "Picture fit", COL_INK);
    segmented(s, x + w - 300, y + 68, 300, fit, 4, theme.wpfit, H_WPFIT);
    card(x, y + 112, w, 1);
    rowtxt(x, y + 112, w, "Change wallpaper automatically", NULL); dropdown(s, x + w - 16, y + 112, 170, H_WPAUTO, wpa_lab, 6, theme.wpauto);
    note(x, y + 112 + RH + 10, "Slideshow cycles the scenes and your /PICS pictures. Time of day: Depth, Sunset, City, Stars.");
}

static void pane_dock(st_t *s, int x, int y, int w) {
    static const char *const dsz_lab[3] = { "Small", "Medium", "Large" };
    card(x, y, w, 5);
    rowtxt(x, y + 4 * RH, w, "Window animations", NULL); toggle(s, x, y + 4 * RH, w, H_ANIM, theme.anim);
    gfx_text(&font_ui, x + 16, y + 14, "Dock icon size", COL_INK);
    segmented(s, x + w - 16 - 240, y + 8, 240, dsz_lab, 3, theme.docksz, H_DOCKSZ);
    rowtxt(x, y + RH, w, "Magnify dock icons", NULL); toggle(s, x, y + RH, w, H_MAGNIFY, set_magnify);
    rowtxt(x, y + 2 * RH, w, "Hide dock automatically", NULL); toggle(s, x, y + 2 * RH, w, H_DOCKHIDE, theme.dockhide);
    rowtxt(x, y + 3 * RH, w, "Depth wallpaper (clock behind the mountains)", NULL); toggle(s, x, y + 3 * RH, w, H_DEPTH, set_depth);
    static const char *const wck_lab[3] = { "Off", "Analog", "Digital" };
    static const char *const isz_lab[4] = { "Hidden", "Small", "Medium", "Large" };
    y += 5 * RH + 20;
    card(x, y, w, 5);
    gfx_text(&font_ui, x + 16, y + 14, "Clock widget", COL_INK);
    segmented(s, x + w - 16 - 240, y + 8, 240, wck_lab, 3, theme.wclock, H_WCLOCK);
    rowtxt(x, y + RH, w, "System widget (memory, uptime)", NULL); toggle(s, x, y + RH, w, H_WSYS, theme.wsys);
    rowtxt(x, y + 2 * RH, w, "Calendar widget", NULL); toggle(s, x, y + 2 * RH, w, H_WCAL, theme.wcal);
    rowtxt(x, y + 3 * RH, w, "Big clock (Depth wallpaper)", NULL); toggle(s, x, y + 3 * RH, w, H_BIGCLK, theme.bigclk);
    gfx_text(&font_ui, x + 16, y + 4 * RH + 14, "Desktop icons", COL_INK);
    segmented(s, x + w - 16 - 320, y + 4 * RH + 8, 320, isz_lab, 4, theme.iconsz, H_ICONSZ);
}

static void pane_lock(st_t *s, int x, int y, int w) {
    card(x, y, w, 7);
    gfx_text(&font_ui, x + 16, y + (RH - 16) / 2, "Password", COL_INK);
    { const char *v = lock_has_password() ? "Set" : "Not set";
      int bx = button(s, x + w - 16, y, lock_has_password() ? "Change" : "Set", H_LOCKSET, 0);
      gfx_text(&font_ui, bx - 12 - gfx_text_w(&font_ui, v), y + (RH - 16) / 2, v, COL_INK2); }
    rowtxt(x, y + RH, w, "Lock now (Ctrl+Shift+L)", NULL); button(s, x + w - 16, y + RH, "Lock", H_LOCKNOW, 0);
    rowtxt(x, y + 2 * RH, w, "Lock at start", lock_has_password() ? "On" : "Off, needs a password");
    rowtxt(x, y + 3 * RH, w, "Show clock", NULL);      toggle(s, x, y + 3 * RH, w, H_LKCLOCK, theme.lkclock);
    rowtxt(x, y + 4 * RH, w, "Show user name", NULL);  toggle(s, x, y + 4 * RH, w, H_LKNAME, theme.lkname);
    rowtxt(x, y + 5 * RH, w, "Background", NULL);      dropdown(s, x + w - 16, y + 5 * RH, 110, H_LKDIM, lkbg_lab, 2, theme.lkdim);
    rowtxt(x, y + 6 * RH, w, "Lock when idle", NULL);  dropdown(s, x + w - 16, y + 6 * RH, 130, H_LKIDLE, lkidle_lab, 4, theme.lkidle);
    note(x, y + 7 * RH + 10, "Clock shows when the background is Dark or the desktop clock is off. Idle lock needs a password.");
}

static void pane_privacy(st_t *s, int x, int y, int w) {
    card(x, y, w, 1);
    rowtxt(x, y, w, "System file protection", NULL); toggle(s, x, y, w, H_SYSPROT, sysprot_enabled());
    note(x, y + RH + 10, "Blocks apps from changing or deleting the files Friday OS needs to boot.");
    (void)s;
}

static void pane_users(st_t *s, int x, int y, int w) {
    card(x, y, w, 2);
    rowtxt(x, y, w, "Name", NULL);
    if (s->edit_name) {
        char t[28]; ksnprintf(t, sizeof t, "%s_", s->ebuf);
        gfx_text(&font_ui, x + w - 16 - gfx_text_w(&font_ui, t), y + (RH - 16) / 2, t, COL_INK);
    } else {
        const char *u = theme.user[0] ? theme.user : "Friday";
        gfx_text(&font_ui, x + w - 16 - gfx_text_w(&font_ui, u) - 60, y + (RH - 16) / 2, u, COL_INK2);
        button(s, x + w - 16, y, "Edit", H_NAME, 0);
    }
    rowtxt(x, y + RH, w, "Account type", "Administrator");
    note(x, y + 2 * RH + 10, s->edit_name ? "Type a name, Enter to save, Esc to cancel." : "Set during install or here.");
}

static void pane_time(st_t *s, int x, int y, int w) {
    char t[40]; int h, m, sc, yy, mo, d;
    rtc_get(&h, &m, &sc); rtc_date(&yy, &mo, &d);
    card(x, y, w, 3);
    { char hm[16]; time_hm(hm, sizeof hm, h, m, true); ksnprintf(t, sizeof t, "%s  (%02d s)", hm, sc); } rowtxt(x, y, w, "Time", t);
    ksnprintf(t, sizeof t, "%02d-%02d-%04d", d, mo, yy); rowtxt(x, y + RH, w, "Date", t);
    int a = tz_min < 0 ? -tz_min : tz_min;
    ksnprintf(t, sizeof t, "UTC%c%02d:%02d", tz_min < 0 ? '-' : '+', a / 60, a % 60);
    rowtxt(x, y + 2 * RH, w, "Time zone", NULL);
    int b2 = button(s, x + w - 16, y + 2 * RH, "+30 min", H_TZP, 0);
    int b1 = button(s, b2 - 6, y + 2 * RH, "-30 min", H_TZM, 0);
    gfx_text(&font_ui, b1 - 14 - gfx_text_w(&font_ui, t), y + 2 * RH + (RH - 16) / 2, t, COL_INK2);
    y += 3 * RH + 16;
    card(x, y, w, 2);
    rowtxt(x, y, w, "Time format", NULL); dropdown(s, x + w - 16, y, 110, H_AMPM, fmt_lab, 2, theme.ampm);
    rowtxt(x, y + RH, w, "Reset to UTC", NULL); button(s, x + w - 16, y + RH, "UTC", H_TZ0, 0);
    note(x, y + 2 * RH + 10, "India is UTC+05:30. The hardware clock is read as UTC and shifted by the time zone.");
}

static void pane_lang(st_t *s, int x, int y, int w) {
    card(x, y, w, 1);
    rowtxt(x, y, w, "Region", "English");
    y += RH + 20;
    gfx_text(&font_ub, x + 4, y, "Keyboard layout", COL_INK);
    y += 24;
    int n = kbd_layout_count();
    card(x, y, w, n);
    for (int i = 0; i < n; i++) {
        rowtxt(x, y + i * RH, w, kbd_layout_name(i), NULL);
        if (i == kbd_layout()) { int kx = x + w - 30, ky = y + i * RH + RH / 2; gfx_line(kx, ky, kx + 4, ky + 5, COL_ACC, 2); gfx_line(kx + 4, ky + 5, kx + 12, ky - 5, COL_ACC, 2); }
        reg(s, x, y + i * RH, w, RH, H_KBD, i);
    }
    note(x, y + n * RH + 10, "Applies to the whole system. Type in the search box to try it.");
}

static void pane_access(st_t *s, int x, int y, int w) {
    card(x, y, w, 3);
    rowtxt(x, y, w, "Reduce transparency", NULL); toggle(s, x, y, w, H_REDUCE_T, set_reduce_t);
    rowtxt(x, y + RH, w, "Pointer style", NULL);     dropdown(s, x + w - 16, y + RH, 110, H_CURSOR, cur_lab, 3, theme.cursor);
    rowtxt(x, y + 2 * RH, w, "Pointer size", NULL);  dropdown(s, x + w - 16, y + 2 * RH, 110, H_CURSORSZ, cursz_lab, 2, theme.cursorsz);
    note(x, y + 3 * RH + 10, "Reduce transparency makes glass panels (widgets, dock, notifications) solid.");
}

static void pane_storage(st_t *s, int x, int y, int w) {
    char t[48];
    int n = disk_count(), boot = disk_boot_index();
    if (n < 1) n = 1;
    card(x, y, w, n);
    if (!disk_count()) rowtxt(x, y, w, "No disk found", NULL);
    for (int i = 0; i < disk_count(); i++) {
        char sz[24]; mb_str(sz, sizeof sz, disk_sectors(i));
        ksnprintf(t, sizeof t, "%s%s", sz, i == boot ? "  (Friday OS)" : "");
        rowtxt(x, y + i * RH, w, disk_name(i), t);
    }
    y += n * RH + 24;
    card(x, y, w, 2);
    ksnprintf(t, sizeof t, "%u MB", (unsigned)(mem_total_kb() / 1024)); rowtxt(x, y, w, "Memory (RAM)", t);
    ksnprintf(t, sizeof t, "%u MB", (unsigned)(mem_free_kb() / 1024));  rowtxt(x, y + RH, w, "Free memory", t);
    y += 2 * RH + 24;
    card(x, y, w, 1);
    rowtxt(x, y, w, "Install Friday OS on another disk", NULL); button(s, x + w - 16, y, "Open Installer", H_INSTALLER, 0);
}

static void pane_power(st_t *s, int x, int y, int w) {
    card(x, y, w, 3);
    rowtxt(x, y + 2 * RH, w, "Startup screen", NULL); dropdown(s, x + w - 16, y + 2 * RH, 110, H_BOOTLOGO, boot_lab, 2, theme.bootlogo);
    rowtxt(x, y, w, "Restart", NULL);   button(s, x + w - 16, y, "Restart", H_REBOOT, 0);
    rowtxt(x, y + RH, w, "Shut down", NULL); button(s, x + w - 16, y + RH, "Shut down", H_SHUT, 0);
    note(x, y + 3 * RH + 10, "Close your files first. Unsaved work is lost.");
}

static void pane_dev(st_t *s, int x, int y, int w) {
    card(x, y, w, 3);
    rowtxt(x, y, w, "Voice bridge port", "COM2  115200 8N1");
    rowtxt(x, y + RH, w, "Packet", "AA 55 CMD ARG");
    rowtxt(x, y + 2 * RH, w, "Commands", "1 launch, 2 close, 3 launcher, 4 text, 5 ping, 6 minimize");
    note(x, y + 3 * RH + 10, "VirtualBox: Serial port 2 = Named Pipe. Host helper: tools/friday_bridge.py");
    (void)s;
}

static void pane_about(st_t *s, int x, int y, int w) {
    char t[48];
    uint64_t up = ticks / 100;
    gfx_rrect(x + w / 2 - 36, y, 72, 72, 18, 0x00E4E6EA, 255);
    gfx_text(&font_big, x + w / 2 - gfx_text_w(&font_big, "F") / 2, y + 20, "F", COL_INK2);
    gfx_text(&font_big, x + w / 2 - gfx_text_w(&font_big, "Friday OS") / 2, y + 82, "Friday OS", COL_INK);
    gfx_text(&font_ui, x + w / 2 - gfx_text_w(&font_ui, "Version 0.5   mouse-first 64-bit OS") / 2, y + 116, "Version 0.5   mouse-first 64-bit OS", COL_INK2);
    y += 150;
    card(x, y, w, 5);
    rowtxt(x, y, w, "User", theme.user[0] ? theme.user : "Friday");
    ksnprintf(t, sizeof t, "%d x %d", gfx_screen_w(), gfx_screen_h()); rowtxt(x, y + RH, w, "Display", t);
    ksnprintf(t, sizeof t, "%u MB total, %u MB free", (unsigned)(mem_total_kb() / 1024), (unsigned)(mem_free_kb() / 1024)); rowtxt(x, y + 2 * RH, w, "Memory", t);
    ksnprintf(t, sizeof t, "%u h %u min", (unsigned)(up / 3600), (unsigned)(up / 60 % 60)); rowtxt(x, y + 3 * RH, w, "Uptime", t);
    rowtxt(x, y + 4 * RH, w, "Boot", "Limine / UEFI");
    note(x, y + 5 * RH + 10, "Software update: Friday OS has no update service yet. You are on the newest version you built.");
    (void)s;
}

static bool visible(st_t *s, int c) {
    if (!s->slen) return true;
    const char *n = cat_name[c];
    size_t nl = kstrlen(n);
    for (size_t i = 0; i + (size_t)s->slen <= nl; i++) {
        size_t j = 0;
        while (j < (size_t)s->slen && ((n[i + j] | 32) == (s->search[j] | 32))) j++;
        if (j == (size_t)s->slen) return true;
    }
    return false;
}

static void st_draw2(window_t *w, int cx, int cy);
static void st_draw(window_t *w, int cx, int cy) {
    int ts = theme.textsize; theme.textsize = 0;            /* Settings keeps its own fixed layout */
    st_draw2(w, cx, cy);
    theme.textsize = ts;
}

static void st_draw2(window_t *w, int cx, int cy) {
    st_t *s = w->priv;
    s->nh = 0; s->ov_n = 0; cur_cx = cx;
    gfx_fill_rect(cx, cy, SB_W, SW_H, COL_SIDEBAR);
    gfx_fill_rect(cx + SB_W, cy, SW_W - SB_W, SW_H, COL_WIN);
    gfx_fill_rect(cx + SB_W, cy, 1, SW_H, COL_LINE);
    /* search */
    gfx_rrect(cx + 12, cy + 12, SB_W - 24, 28, 8, 0x00FFFFFF, 255);
    gfx_rrect_border(cx + 12, cy + 12, SB_W - 24, 28, 8, 0x00000000, 30);
    gfx_text(&font_ui, cx + 24, cy + 18, s->slen ? s->search : "Search", s->slen ? COL_INK : COL_INK2);
    if (s->slen) { char c[2] = { 0, 0 }; (void)c; gfx_fill_rect(cx + 24 + gfx_text_w(&font_ui, s->search) + 1, cy + 19, 1, 14, COL_INK); }
    int y = cy + 52;
    for (int c = 0; c < C_COUNT; c++) {
        if (!visible(s, c)) continue;
        if (cat_gap_before[c] && !s->slen) y += 6;
        if (c == s->cat) gfx_rrect(cx + 8, y, SB_W - 16, 26, 7, 0x00DADDE3, 255);
        glyph(c, cx + 18, y + 5, COL_INK2);
        gfx_text(&font_ui, cx + 44, y + 5, cat_name[c], COL_INK);
        reg(s, cx + 8, y, SB_W - 16, 26, H_CAT, c);
        y += 26;
    }
    /* detail */
    int px = cx + SB_W + 28, pw = SW_W - SB_W - 56, py = cy + 74;
    gfx_text(&font_big, px, cy + 22, cat_name[s->cat], COL_INK);
    if (s->scroll > s->maxscroll) s->scroll = s->maxscroll;
    py -= s->scroll; pane_bottom = 0; clip_y0 = cy + 64; clip_y1 = cy + SW_H;
    gfx_clip(cx + SB_W + 1, clip_y0, SW_W - SB_W - 1, SW_H - 64);
    switch (s->cat) {
    case C_NETWORK:   pane_network(s, px, py, pw); break;
    case C_BLUETOOTH: pane_bluetooth(s, px, py, pw); break;
    case C_DISPLAY:   pane_display(s, px, py, pw); break;
    case C_SOUND:     pane_sound(s, px, py, pw); break;
    case C_NOTIF:     pane_notif(s, px, py, pw); break;
    case C_APPEAR:    pane_appear(s, px, py, pw); break;
    case C_WALL:      pane_wall(s, px, py, pw); break;
    case C_DOCK:      pane_dock(s, px, py, pw); break;
    case C_LOCK:      pane_lock(s, px, py, pw); break;
    case C_PRIVACY:   pane_privacy(s, px, py, pw); break;
    case C_USERS:     pane_users(s, px, py, pw); break;
    case C_TIME:      pane_time(s, px, py, pw); break;
    case C_LANG:      pane_lang(s, px, py, pw); break;
    case C_ACCESS:    pane_access(s, px, py, pw); break;
    case C_STORAGE:   pane_storage(s, px, py, pw); break;
    case C_POWER:     pane_power(s, px, py, pw); break;
    case C_DEV:       pane_dev(s, px, py, pw); break;
    default:          pane_about(s, px, py, pw); break;
    }
    gfx_clip_reset(); clip_y0 = clip_y1 = 0;
    s->maxscroll = pane_bottom + s->scroll + 24 > cy + SW_H ? pane_bottom + s->scroll + 24 - (cy + SW_H) : 0;
    if (s->maxscroll > 0) {                                   /* thin scroll indicator */
        int th = (SW_H - 70) * (SW_H - 70) / (SW_H - 70 + s->maxscroll), ty = cy + 66 + (SW_H - 74 - th) * s->scroll / s->maxscroll;
        gfx_rrect(cx + SW_W - 8, ty, 4, th, 2, COL_INK2, 120);
    }
    if (s->open && s->ov_n) {                                  /* drop-down list on top of everything */
        int lh = 28, mh = s->ov_n * lh + 8, my = s->ov_y;
        if (my + mh > cy + SW_H - 6) my = s->ov_y - 34 - mh;
        gfx_shadow(s->ov_x, my, s->ov_w, mh, 8, 10, 60);
        gfx_rrect(s->ov_x, my, s->ov_w, mh, 8, 0x00FFFFFF, 255);
        gfx_rrect_border(s->ov_x, my, s->ov_w, mh, 8, 0x00000000, 50);
        for (int i = 0; i < s->ov_n; i++) {
            int ry = my + 4 + i * lh;
            if (i == s->ov_sel) gfx_rrect(s->ov_x + 4, ry, s->ov_w - 8, lh - 2, 6, 0x00E9ECF1, 255);
            gfx_text(&font_ui, s->ov_x + 12, ry + 6, s->ov_opts[i], COL_INK);
            if (i == s->ov_sel) { int kx = s->ov_x + s->ov_w - 22, ky = ry + 13; gfx_line(kx, ky, kx + 3, ky + 4, COL_ACC, 2); gfx_line(kx + 3, ky + 4, kx + 9, ky - 4, COL_ACC, 2); }
            reg(s, s->ov_x + 4, ry, s->ov_w - 8, lh - 2, H_DDPICK, i);
        }
    } else s->open = 0;
    /* hit rects are stored in window-content coordinates */
    for (int i = 0; i < s->nh; i++) { s->hit[i].x -= cx; s->hit[i].y -= cy; }
}

static void set_volume_from(st_t *s, int lx) {
    for (int i = 0; i < s->nh; i++)
        if (s->hit[i].id == H_VOL) {
            int sw = s->hit[i].w - 16, v = (lx - (s->hit[i].x + 8)) * 100 / (sw > 0 ? sw : 1);
            audio_set_volume(v < 0 ? 0 : v > 100 ? 100 : v);
        }
}

static void act(st_t *s, int id, int v, int lx) {
    switch (id) {
        case H_DDOPEN: s->open = s->open == v ? 0 : v; break;
        case H_CAT: s->cat = v; s->scroll = 0; s->edit_name = false; if (s->cat == C_WALL) { s->npics = wp_list(s->names, NPIC * 4); s->page = 0; } break;
        case H_DEPTH: set_depth = v != 0; theme_save(); desk_rebuild(); break;
        case H_MAGNIFY: set_magnify = v != 0; theme_save(); break;
        case H_NOTIF: set_notify = v != 0; theme_save(); break;
        case H_DARK: theme.dark_mode = v; theme_apply(); theme_save(); wm_damage_all(); break;
        case H_ACCENT: theme.accent = v; theme_apply(); theme_save(); break;
        case H_WPB: theme_set_wallpaper(v, NULL); break;
        case H_WPP: theme_set_wallpaper(WP_PICTURE, s->names[v]); break;
        case H_WPFIT: theme.wpfit = v; theme_apply(); theme_save(); break;
        case H_PGL: if (s->page > 0) s->page--; break;
        case H_PGR: if ((s->page + 1) * NPIC < s->npics) s->page++; break;
        case H_LOCKSET: lock_set_password(); break;
        case H_LOCKNOW: lock_now(); break;
        case H_SYSPROT: sysprot_set(v != 0); break;
        case H_VOL: s->drag = H_VOL; set_volume_from(s, lx); break;
        case H_TEST: audio_play_tune(0); break;
        case H_SHUT: power_shutdown(); break;
        case H_REBOOT: power_reboot(); break;
        case H_NAME: s->edit_name = true; s->elen = (int)kstrlen(theme.user); kstrcpy_n(s->ebuf, theme.user, sizeof s->ebuf); break;
        case H_TZM: tz_min -= 30; if (tz_min < -720) tz_min = -720; theme_save(); break;
        case H_TZP: tz_min += 30; if (tz_min > 840) tz_min = 840; theme_save(); break;
        case H_TZ0: tz_min = 0; theme_save(); break;
        case H_KBD: kbd_set_layout(v); theme_save(); break;
        case H_RADIUS: { static const int rv[4] = { 0, 6, 12, 18 }; theme.radius = rv[v]; theme_save(); wm_damage_all(); break; }
        case H_SHADOW: theme.shadow = v; theme_save(); wm_damage_all(); break;
        case H_BLUR: theme.blur = v; theme_save(); wm_damage_all(); desk_rebuild(); break;
        case H_TOPBAR: theme.topbar = v; theme_save(); wm_damage_all(); break;
        case H_DOCKSZ: theme.docksz = v; theme_save(); wm_damage_all(); break;
        case H_FONT: theme.font = v; theme_save(); wm_damage_all(); desk_rebuild(); break;
        case H_TEXTSZ: theme.textsize = v; theme_save(); wm_damage_all(); desk_rebuild(); break;
        case H_WCLOCK: theme.wclock = v; theme_save(); desk_rebuild(); break;
        case H_WSYS: theme.wsys = v; theme_save(); desk_rebuild(); break;
        case H_WCAL: theme.wcal = v; theme_save(); desk_rebuild(); break;
        case H_BIGCLK: theme.bigclk = v; theme_save(); desk_rebuild(); break;
        case H_PRESET: {
            static const int acc[6] = { 0, 0, 2, 1, 6, 7 }, dk[6] = { 0, 0, 0, 1, 0, 1 }, wpp[6] = { 0, 0, WP_SAKURA, WP_STARS, WP_AURORA, WP_CITY };
            if (v < 1 || v > 5) break;
            theme.accent = acc[v]; theme.dark_mode = dk[v]; theme.wpauto = 0; theme.radius = v == 5 ? 6 : 12; theme.shadow = 1;
            theme_set_wallpaper(wpp[v], NULL); wm_damage_all(); break; }
        case H_HUE: for (int i = 0; i < s->nh; i++) if (s->hit[i].id == H_HUE) {
                int hh = (lx - hue_x) * 28 / hue_w; hh = hh < 0 ? 0 : hh > 27 ? 27 : hh;
                theme.custom = (int)hue_rgb(hh * 360 / 28); theme.accent = THEME_NACCENT; theme_apply(); theme_save(); wm_damage_all(); }
            s->drag = H_HUE; break;
        case H_AMPM: theme.ampm = v; theme_save(); break;
        case H_ANIM: theme.anim = v; theme_save(); break;
        case H_WPAUTO: theme.wpauto = v; theme_save(); break;
        case H_INSTALLER: wm_launch(APP_INSTALLER); break;
        case H_CURSOR: theme.cursor = v; theme_save(); break;
        case H_CURSORSZ: theme.cursorsz = v; theme_save(); break;
        case H_SND: theme.snd = v; theme_save(); break;
        case H_SNDCLICK: theme.sndclick = v; theme_save(); break;
        case H_SNDNOTIFY: theme.sndnotify = v; theme_save(); break;
        case H_SNDSTART: theme.sndstart = v; theme_save(); break;
        case H_BOOTLOGO: theme.bootlogo = v; theme_save(); break;
        case H_LKCLOCK: theme.lkclock = v; theme_save(); wm_damage_all(); break;
        case H_LKNAME: theme.lkname = v; theme_save(); wm_damage_all(); break;
        case H_LKDIM: theme.lkdim = v; theme_save(); wm_damage_all(); break;
        case H_LKIDLE: theme.lkidle = v; theme_save(); break;
        case H_ICONSZ: theme.iconsz = v; theme_save(); desk_rebuild(); break;
        case H_DOCKHIDE: theme.dockhide = v != 0; theme_save(); wm_damage_all(); break;
        case H_REDUCE_T: set_reduce_t = v != 0; theme_save(); wm_damage_all(); desk_rebuild(); break;
        }
}

static void st_mouse(window_t *w, int lx, int ly, int buttons, int ev) {
    st_t *s = w->priv;
    if (ev == 2 || !(buttons & 1)) { if (ev == 2) s->drag = 0; if (!s->drag) return; }
    if (s->drag == H_VOL) { set_volume_from(s, lx); return; }
    if (s->drag == H_HUE) { act(s, H_HUE, 0, lx); return; }
    if (ev != 1) return;
    if (s->open) {                                              /* an open list takes the click first */
        int ctl = s->open;
        s->open = 0;
        for (int i = 0; i < s->nh; i++) {
            hit_t *h = &s->hit[i];
            if (h->id == H_DDPICK && lx >= h->x && lx < h->x + h->w && ly >= h->y && ly < h->y + h->h) { act(s, ctl, h->v, lx); break; }
        }
        return;
    }
    for (int i = 0; i < s->nh; i++) {
        hit_t *h = &s->hit[i];
        if (lx < h->x || lx >= h->x + h->w || ly < h->y || ly >= h->y + h->h) continue;
        act(s, h->id, h->v, lx);
        return;
    }
}

static void st_key(window_t *w, int ch) {
    st_t *s = w->priv;
    if (s->edit_name) {
        if (ch == 10) { kstrcpy_n(theme.user, s->ebuf, sizeof theme.user); theme_save(); s->edit_name = false; }
        else if (ch == 27) s->edit_name = false;
        else if (ch == 8) { if (s->elen > 0) s->ebuf[--s->elen] = 0; }
        else if (ch >= 32 && ch < 127 && s->elen < 20) { s->ebuf[s->elen++] = (char)ch; s->ebuf[s->elen] = 0; }
        return;
    }
    if (s->open) { if (ch == 27) s->open = 0; return; }
    if (ch == 8) { if (s->slen > 0) s->search[--s->slen] = 0; }
    else if (ch == 27) { s->slen = 0; s->search[0] = 0; }
    else if (ch >= 32 && ch < 127 && s->slen < 14) { s->search[s->slen++] = (char)ch; s->search[s->slen] = 0; }
    else if (ch == 10) { for (int c = 0; c < C_COUNT; c++) if (visible(s, c)) { s->cat = c; break; } }
}

static void st_wheel(window_t *w, int dz) {
    st_t *s = w->priv;
    s->scroll += dz > 0 ? 44 : -44;
    if (s->scroll > s->maxscroll) s->scroll = s->maxscroll;
    if (s->scroll < 0) s->scroll = 0;
}

window_t *app_settings(int x, int y) {
    window_t *w = kzalloc(sizeof *w);
    st_t *s = kzalloc(sizeof *s);
    if (!w || !s) { kfree(w); kfree(s); return NULL; }
    s->cat = C_APPEAR;
    w->w = SW_W + 2; w->h = SW_H + TITLE_H + 1;
    if (y + w->h > 712) y = 712 - w->h;
    if (y < 34) y = 34;
    w->x = x; w->y = y;
    kstrcpy_n(w->title, "Settings", sizeof w->title);
    w->draw = st_draw; w->mouse = st_mouse; w->key = st_key; w->wheel = st_wheel; w->priv = s;
    return w;
}
