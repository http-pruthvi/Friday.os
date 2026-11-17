#include "kernel.h"
#include "ui.h"

/* Terminal command `uidemo`: a small window that shows the toolkit widgets (tabs, check boxes, radio buttons, drop-down list,
 * both scroll bars, a text field) working. It is also the reference for how an app feeds draw/mouse/key events to them. */
#define DW 380
#define DH 310
typedef struct {
    int tab, hottab, hot;
    bool c1, c2; ui_field_t f;
    int radio; ui_combo_t combo;
    ui_vscroll_t vs; ui_hscroll_t hs;
} uidemo_t;

static const char *const TABS[3] = { "Basics", "Choices", "Scroll" };
static const char *const RADIOS[3] = { "Small", "Medium", "Large" };
static const char *const UNITS[4] = { "Centimetres", "Inches", "Pixels", "Points" };
#define TY (UI_TABS_H + 14)                                       /* top of the tab content */

static void ud_draw(window_t *w, int cx, int cy) {
    uidemo_t *d = w->priv;
    gfx_fill_rect(cx, cy, w->w, w->h - TITLE_H, COL_WIN);
    ui_tabs_draw(cx + 8, cy, DW - 16, TABS, 3, d->tab, d->hottab);
    char b[96];
    if (d->tab == 0) {
        ui_check_draw(cx + 16, cy + TY, "Show hidden files", d->c1, d->hot == 1);
        ui_check_draw(cx + 16, cy + TY + 26, "Confirm before delete", d->c2, d->hot == 2);
        gfx_text(&font_ui, cx + 16, cy + TY + 62, "Name", COL_INK2);
        ui_field_draw(&d->f, cx + 16, cy + TY + 82, 260, 28);
    } else if (d->tab == 1) {
        for (int i = 0; i < 3; i++) ui_radio_draw(cx + 16, cy + TY + i * 26, RADIOS[i], d->radio == i, d->hot == 10 + i);
        ksnprintf(b, sizeof b, "Size: %s, unit: %s", RADIOS[d->radio], UNITS[d->combo.sel]);
        gfx_text(&font_ui, cx + 16, cy + TY + 94, b, COL_INK);
        gfx_text(&font_ui, cx + 16, cy + TY + 124, "Unit", COL_INK2);
    } else {
        ksnprintf(b, sizeof b, "vertical %d / 200, horizontal %d / 300", d->vs.pos, d->hs.pos);
        gfx_text(&font_ui, cx + 16, cy + TY, b, COL_INK);
        ui_vscroll_t v = d->vs; v.x += cx; v.y += cy; ui_vscroll_draw(&v);
        ui_hscroll_t h = d->hs; h.x += cx; h.y += cy; ui_hscroll_draw(&h);
    }
    if (d->tab == 1) ui_combo_draw(&d->combo, cx + 56, cy + TY + 118, 160);    /* last: the open list overlaps the content below it */
}
static void ud_mouse(window_t *w, int lx, int ly, int buttons, int ev) {
    uidemo_t *d = w->priv;
    d->hottab = ui_tabs_hit(8, 0, DW - 16, 3, lx, ly);
    if (d->tab == 1) { int r = ui_combo_mouse(&d->combo, 56, TY + 118, 160, lx, ly, buttons, ev); if (r) return; }
    if (ev == 1 && d->hottab >= 0) { d->tab = d->hottab; d->f.focus = false; d->combo.open = false; return; }
    d->hot = 0;
    if (d->tab == 0) d->hot = ui_check_hit(16, TY, "Show hidden files", lx, ly) ? 1 : ui_check_hit(16, TY + 26, "Confirm before delete", lx, ly) ? 2 : 0;
    if (d->tab == 1) for (int i = 0; i < 3; i++) if (ui_radio_hit(16, TY + i * 26, RADIOS[i], lx, ly)) d->hot = 10 + i;
    if (d->tab == 2 && (ui_vscroll_mouse(&d->vs, lx, ly, buttons, ev) || ui_hscroll_mouse(&d->hs, lx, ly, buttons, ev))) return;
    if (ev == 1) {
        if (d->hot == 1) d->c1 = !d->c1;
        else if (d->hot == 2) d->c2 = !d->c2;
        else if (d->hot >= 10) d->radio = d->hot - 10;
        if (d->tab == 0) { d->f.focus = ui_hit(16, TY + 82, 260, 28, lx, ly); if (d->f.focus) ui_field_click(&d->f, 16, lx); }
    }
}
static void ud_key(window_t *w, int ch) {
    uidemo_t *d = w->priv;
    if (d->tab == 0 && d->f.focus) ui_field_key(&d->f, ch);
    else if (d->tab == 1) ui_combo_key(&d->combo, ch);                       /* keyboard: Enter/Space/Down opens, arrows move, Enter picks, Esc closes */
}

window_t *app_uidemo(int x, int y) {
    window_t *w = kzalloc(sizeof *w); uidemo_t *d = kzalloc(sizeof *d);
    if (!w || !d) { kfree(w); kfree(d); return NULL; }
    w->x = x; w->y = y; w->w = DW; w->h = DH + TITLE_H;
    kstrcpy_n(w->title, "UI demo", sizeof w->title);
    w->draw = ud_draw; w->mouse = ud_mouse; w->key = ud_key; w->priv = d;
    d->vs = (ui_vscroll_t){ .x = DW - 14, .y = UI_TABS_H + 6, .h = 170, .total = 400, .view = 200, .pos = 0 };
    d->hs = (ui_hscroll_t){ .x = 16, .y = DH - 20, .w = 320, .total = 600, .view = 300, .pos = 0 };
    d->c2 = true; d->radio = 1; d->hottab = -1;
    d->combo = (ui_combo_t){ .items = UNITS, .n = 4, .sel = 0, .open = false, .hot = -1 };
    return w;
}
