#include "kernel.h"

/* Settings: a few switches and the Friday voice-bridge info. */
#define SW_W 460
#define SW_H 420

static void toggle(int cx, int cy, bool on) {
    gfx_rrect(cx, cy, 42, 24, 12, on ? COL_GREEN : 0x00C8CBD2, 255);
    gfx_circle(cx + (on ? 30 : 12), cy + 12, 10, 0x00FFFFFF, 255);
}

static void row(int cx, int y, const char *title, const char *sub, bool on) {
    gfx_rrect(cx + 14, y, SW_W - 28, 48, 12, 0x00FFFFFF, 255);
    gfx_rrect_border(cx + 14, y, SW_W - 28, 48, 12, 0x00000000, 30);
    gfx_text(&font_ub, cx + 30, y + 7, title, COL_INK);
    gfx_text(&font_ui, cx + 30, y + 26, sub, COL_INK2);
    toggle(cx + SW_W - 14 - 16 - 42, y + 12, on);
}

static void btn_row(int cx, int y, const char *title, const char *sub, const char *label) {
    gfx_rrect(cx + 14, y, SW_W - 28, 48, 12, 0x00FFFFFF, 255);
    gfx_rrect_border(cx + 14, y, SW_W - 28, 48, 12, 0x00000000, 30);
    gfx_text(&font_ub, cx + 30, y + 7, title, COL_INK);
    gfx_text(&font_ui, cx + 30, y + 26, sub, COL_INK2);
    int bw = gfx_text_w(&font_ub, label) + 28;
    gfx_rrect(cx + SW_W - 30 - bw, y + 10, bw, 28, 14, COL_ACC, 255);
    gfx_text(&font_ub, cx + SW_W - 30 - bw + 14, y + 15, label, 0x00FFFFFE);
}

static void st_draw(window_t *w, int cx, int cy) {
    (void)w;
    gfx_fill_rect(cx, cy, SW_W, SW_H, COL_SIDEBAR);
    gfx_text(&font_med, cx + 18, cy + 14, "Appearance", COL_INK);
    { int bw = gfx_text_w(&font_ub, "Personalise") + 28; gfx_rrect(cx + SW_W - 14 - bw, cy + 10, bw, 26, 13, COL_ACC, 255); gfx_text(&font_ub, cx + SW_W - 14 - bw + 14, cy + 14, "Personalise", 0x00FFFFFE); }
    row(cx, cy + 40,  "Depth wallpaper", "Clock sits behind the mountains", set_depth);
    row(cx, cy + 94, "Dock magnification", "Icons grow under the pointer", set_magnify);

    gfx_text(&font_med, cx + 18, cy + 154, "Security", COL_INK);
    btn_row(cx, cy + 184, "Lock screen password", lock_has_password() ? "Set. Friday OS starts locked" : "Not set. Friday OS starts unlocked", lock_has_password() ? "Change" : "Set");
    btn_row(cx, cy + 238, "Lock now", "Same as Ctrl+Shift+L", "Lock");

    gfx_text(&font_med, cx + 18, cy + 296, "Friday voice bridge", COL_INK);
    gfx_rrect(cx + 14, cy + 326, SW_W - 28, 84, 12, 0x00FFFFFF, 255);
    gfx_rrect_border(cx + 14, cy + 326, SW_W - 28, 84, 12, 0x00000000, 30);
    gfx_text(&font_ub, cx + 30, cy + 334, "COM2  115200 8N1  (VirtualBox: Named Pipe)", COL_INK);
    gfx_text(&font_ui, cx + 30, cy + 354, "Packet: AA 55 CMD ARG   (1 launch, 2 close, 3 launcher,", COL_INK2);
    gfx_text(&font_ui, cx + 30, cy + 370, "4 text, 5 ping, 6 minimize)   Reply: 06", COL_INK2);
    gfx_text(&font_ui, cx + 30, cy + 386, "Use tools/friday_bridge.py on the host", COL_INK2);
}

static void st_mouse(window_t *w, int lx, int ly, int buttons, int ev) {
    (void)w; (void)buttons;
    if (ev != 1) return;
    if (ly < 38 && lx > SW_W - 140) { window_t *p = app_personalise(300, 200); if (p) wm_open(p); }
    else if (ly >= 40 && ly < 88)  { set_depth = !set_depth; desk_rebuild(); }
    else if (ly >= 94 && ly < 142) set_magnify = !set_magnify;
    else if (ly >= 184 && ly < 232) lock_set_password();
    else if (ly >= 238 && ly < 286) lock_now();
    (void)lx;
}

window_t *app_settings(int x, int y) {
    window_t *w = kzalloc(sizeof *w);
    if (!w) return NULL;
    w->x = x; w->y = y; w->w = SW_W + 2; w->h = SW_H + TITLE_H + 1;
    kstrcpy_n(w->title, "Settings", sizeof w->title);
    w->draw = st_draw; w->mouse = st_mouse;
    return w;
}
