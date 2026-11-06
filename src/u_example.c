#include "kernel.h"

/* Template for a new app: a window that counts mouse clicks. Copy this file to u_<name>.c and rename. */
typedef struct { int clicks; } ex_t;

static void ex_draw(window_t *w, int cx, int cy) {   /* cx,cy = top-left of the window content area */
    ex_t *e = w->priv;
    char buf[48];
    ksnprintf(buf, sizeof buf, "Clicks: %d", e->clicks);
    gfx_text(&font_med, cx + 24, cy + 24, buf, 0x00202020);
    gfx_text(&font_ui, cx + 24, cy + 60, "Click anywhere in this window", 0x00606060);
}
static void ex_mouse(window_t *w, int lx, int ly, int buttons, int ev) {
    (void)lx; (void)ly; (void)ev;
    static int prev;
    if ((buttons & 1) && !(prev & 1)) ((ex_t *)w->priv)->clicks++;
    prev = buttons;
}

window_t *app_example(int x, int y) {
    window_t *w = kzalloc(sizeof *w);
    ex_t *e = kzalloc(sizeof *e);
    if (!w || !e) { kfree(w); kfree(e); return NULL; }
    w->x = x; w->y = y; w->w = 360; w->h = 200 + TITLE_H;
    kstrcpy_n(w->title, "Example", sizeof w->title);
    w->draw = ex_draw; w->mouse = ex_mouse; w->priv = e;
    return w;
}
