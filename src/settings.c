#include "kernel.h"

/* Settings: a few switches and the Friday voice-bridge info. */
#define SW_W 460
#define SW_H 330

static void toggle(int cx, int cy, bool on) {
    gfx_rrect(cx, cy, 42, 24, 12, on ? COL_GREEN : 0x00C8CBD2, 255);
    gfx_circle(cx + (on ? 30 : 12), cy + 12, 10, 0x00FFFFFF, 255);
}

static void row(int cx, int y, const char *title, const char *sub, bool on) {
    gfx_rrect(cx + 14, y, SW_W - 28, 56, 12, 0x00FFFFFF, 255);
    gfx_rrect_border(cx + 14, y, SW_W - 28, 56, 12, 0x00000000, 30);
    gfx_text(&font_ub, cx + 30, y + 10, title, COL_INK);
    gfx_text(&font_ui, cx + 30, y + 30, sub, COL_INK2);
    toggle(cx + SW_W - 14 - 16 - 42, y + 16, on);
}

static void st_draw(window_t *w, int cx, int cy) {
    (void)w;
    gfx_fill_rect(cx, cy, SW_W, SW_H, COL_SIDEBAR);
    gfx_text(&font_med, cx + 18, cy + 14, "Appearance", COL_INK);
    row(cx, cy + 46,  "Depth wallpaper", "Clock sits behind the mountains", set_depth);
    row(cx, cy + 112, "Dock magnification", "Icons grow under the pointer", set_magnify);

    gfx_text(&font_med, cx + 18, cy + 188, "Friday voice bridge", COL_INK);
    gfx_rrect(cx + 14, cy + 220, SW_W - 28, 92, 12, 0x00FFFFFF, 255);
    gfx_rrect_border(cx + 14, cy + 220, SW_W - 28, 92, 12, 0x00000000, 30);
    gfx_text(&font_ub, cx + 30, cy + 230, "COM2  115200 8N1  (VirtualBox: Named Pipe)", COL_INK);
    gfx_text(&font_ui, cx + 30, cy + 252, "Packet: AA 55 CMD ARG   (1 launch, 2 close, 3 launcher,", COL_INK2);
    gfx_text(&font_ui, cx + 30, cy + 270, "4 text, 5 ping, 6 minimize)   Reply: 06", COL_INK2);
    gfx_text(&font_ui, cx + 30, cy + 288, "Use tools/friday_bridge.py on the host", COL_INK2);
}

static void st_mouse(window_t *w, int lx, int ly, int buttons, int ev) {
    (void)w; (void)buttons;
    if (ev != 1) return;
    if (ly >= 46 && ly < 102)  { set_depth = !set_depth; desk_rebuild(); }
    else if (ly >= 112 && ly < 168) set_magnify = !set_magnify;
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
