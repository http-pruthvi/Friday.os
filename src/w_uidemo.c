#include "kernel.h"
#include "ui.h"

/* Terminal command `uidemo`: a small window that shows the toolkit widgets (check boxes, both scroll bars, a text field) working.
 * It is also the reference for how an app feeds draw/mouse/key events to them. */
typedef struct { bool c1, c2; ui_vscroll_t vs; ui_hscroll_t hs; ui_field_t f; int hot; } uidemo_t;

static void ud_draw(window_t *w, int cx, int cy) {
    uidemo_t *d = w->priv;
    gfx_fill_rect(cx, cy, w->w, w->h - TITLE_H, COL_WIN);
    gfx_text(&font_ub, cx + 16, cy + 14, "Toolkit widgets", COL_INK);
    ui_check_draw(cx + 16, cy + 44, "Show hidden files", d->c1, d->hot == 1);
    ui_check_draw(cx + 16, cy + 70, "Confirm before delete", d->c2, d->hot == 2);
    char b[64];
    ksnprintf(b, sizeof b, "vertical position %d / 200, horizontal %d / 300", d->vs.pos, d->hs.pos);
    gfx_text(&font_ui, cx + 16, cy + 104, b, COL_INK);
    ui_field_draw(&d->f, cx + 16, cy + 132, 260, 28);
    ui_vscroll_t v = d->vs; v.x += cx; v.y += cy; ui_vscroll_draw(&v);
    ui_hscroll_t h = d->hs; h.x += cx; h.y += cy; ui_hscroll_draw(&h);
}
static void ud_mouse(window_t *w, int lx, int ly, int buttons, int ev) {
    uidemo_t *d = w->priv;
    d->hot = ui_check_hit(16, 44, "Show hidden files", lx, ly) ? 1 : ui_check_hit(16, 70, "Confirm before delete", lx, ly) ? 2 : 0;
    if (ui_vscroll_mouse(&d->vs, lx, ly, buttons, ev) || ui_hscroll_mouse(&d->hs, lx, ly, buttons, ev)) return;
    if (ev == 1) {
        if (d->hot == 1) d->c1 = !d->c1;
        else if (d->hot == 2) d->c2 = !d->c2;
        d->f.focus = ui_hit(16, 132, 260, 28, lx, ly);
        if (d->f.focus) ui_field_click(&d->f, 16, lx);
    }
}
static void ud_key(window_t *w, int ch) { uidemo_t *d = w->priv; if (d->f.focus) ui_field_key(&d->f, ch); }

window_t *app_uidemo(int x, int y) {
    window_t *w = kzalloc(sizeof *w); uidemo_t *d = kzalloc(sizeof *d);
    if (!w || !d) { kfree(w); kfree(d); return NULL; }
    w->x = x; w->y = y; w->w = 360; w->h = 220 + TITLE_H;
    kstrcpy_n(w->title, "UI demo", sizeof w->title);
    w->draw = ud_draw; w->mouse = ud_mouse; w->key = ud_key; w->priv = d;
    d->vs = (ui_vscroll_t){ .x = 360 - 14, .y = 6, .h = 160, .total = 400, .view = 200, .pos = 0 };
    d->hs = (ui_hscroll_t){ .x = 16, .y = 220 - 20, .w = 300, .total = 600, .view = 300, .pos = 0 };
    d->c2 = true;
    return w;
}
