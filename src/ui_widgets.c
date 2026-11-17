#include "ui.h"

bool ui_hit(int x, int y, int w, int h, int px, int py) { return px >= x && px < x + w && py >= y && py < y + h; }

void ui_button(int x, int y, int w, int h, const char *label, bool primary, bool hot) {
    uint32_t bg = primary ? (hot ? COL_ACC_D : COL_ACC) : (hot ? 0x00E3E6EB : 0x00FFFFFF);
    gfx_rrect(x, y, w, h, 7, bg, 255);
    if (!primary) gfx_rrect_border(x, y, w, h, 7, COL_LINE, 255);
    gfx_text_c(&font_ub, x + w / 2, y + (h - 14) / 2, label, primary ? 0x00FFFFFF : COL_INK);
}

/* ---- scrollbar ---- */
#define SB_W 12
static bool sb_thumb(const ui_vscroll_t *s, int *ty, int *th) {
    if (s->total <= s->view || s->h < 20) return false;
    int t = s->h * s->view / s->total;
    if (t < 20) t = 20;
    int range = s->total - s->view;
    int pos = s->pos < 0 ? 0 : s->pos > range ? range : s->pos;
    *th = t; *ty = s->y + (s->h - t) * pos / range;
    return true;
}
void ui_vscroll_draw(const ui_vscroll_t *s) {
    gfx_fill_rect(s->x, s->y, SB_W, s->h, 0x00F0F1F4);
    int ty, th;
    if (sb_thumb(s, &ty, &th)) gfx_rrect(s->x + 2, ty + 1, SB_W - 4, th - 2, 4, s->drag ? 0x00808389 : 0x00B4B7BD, 255);
}
bool ui_vscroll_mouse(ui_vscroll_t *s, int lx, int ly, int buttons, int ev) {
    int ty, th;
    if (!sb_thumb(s, &ty, &th)) return false;
    int range = s->total - s->view;
    if (ev == 2 || !(buttons & 1)) { bool was = s->drag; s->drag = false; return was; }
    if (ev == 1 && ui_hit(s->x, s->y, SB_W, s->h, lx, ly)) {
        if (ly >= ty && ly < ty + th) s->grab = ly - ty;
        else { s->grab = th / 2; }                                   /* click on the track: jump there */
        s->drag = true;
    }
    if (!s->drag) return false;
    int span = s->h - th;
    int top = ly - s->grab - s->y;
    if (span <= 0) return true;
    if (top < 0) top = 0;
    if (top > span) top = span;
    s->pos = (top * range + span / 2) / span;
    return true;
}

static bool hb_thumb(const ui_hscroll_t *s, int *tx, int *tw) {
    if (s->total <= s->view || s->w < 20) return false;
    int t = s->w * s->view / s->total;
    if (t < 20) t = 20;
    int range = s->total - s->view;
    int pos = s->pos < 0 ? 0 : s->pos > range ? range : s->pos;
    *tw = t; *tx = s->x + (s->w - t) * pos / range;
    return true;
}
void ui_hscroll_draw(const ui_hscroll_t *s) {
    gfx_fill_rect(s->x, s->y, s->w, SB_W, 0x00F0F1F4);
    int tx, tw;
    if (hb_thumb(s, &tx, &tw)) gfx_rrect(tx + 1, s->y + 2, tw - 2, SB_W - 4, 4, s->drag ? 0x00808389 : 0x00B4B7BD, 255);
}
bool ui_hscroll_mouse(ui_hscroll_t *s, int lx, int ly, int buttons, int ev) {
    int tx, tw;
    if (!hb_thumb(s, &tx, &tw)) return false;
    int range = s->total - s->view;
    if (ev == 2 || !(buttons & 1)) { bool was = s->drag; s->drag = false; return was; }
    if (ev == 1 && ui_hit(s->x, s->y, s->w, SB_W, lx, ly)) {
        if (lx >= tx && lx < tx + tw) s->grab = lx - tx;
        else s->grab = tw / 2;                                       /* click on the track: jump there */
        s->drag = true;
    }
    if (!s->drag) return false;
    int span = s->w - tw;
    int left = lx - s->grab - s->x;
    if (span <= 0) return true;
    if (left < 0) left = 0;
    if (left > span) left = span;
    s->pos = (left * range + span / 2) / span;
    return true;
}

/* ---- check box ---- */
void ui_check_draw(int x, int y, const char *label, bool on, bool hot) {
    gfx_rrect(x, y + 2, 16, 16, 4, on ? COL_ACC : (hot ? 0x00E3E6EB : 0x00FFFFFF), 255);
    if (!on) gfx_rrect_border(x, y + 2, 16, 16, 4, COL_LINE, 255);
    else { gfx_line(x + 4, y + 10, x + 7, y + 13, 0x00FFFFFF, 2); gfx_line(x + 7, y + 13, x + 12, y + 6, 0x00FFFFFF, 2); }
    gfx_text(&font_ui, x + 24, y + 2, label, COL_INK);
}
bool ui_check_hit(int x, int y, const char *label, int px, int py) { return ui_hit(x, y, 24 + gfx_text_w(&font_ui, label), UI_CHECK_H, px, py); }


/* ---- radio button ---- */
void ui_radio_draw(int x, int y, const char *label, bool on, bool hot) {
    gfx_rrect(x, y + 2, 16, 16, 8, on ? COL_ACC : (hot ? 0x00E3E6EB : 0x00FFFFFF), 255);
    if (!on) gfx_rrect_border(x, y + 2, 16, 16, 8, COL_LINE, 255);
    else gfx_circle(x + 8, y + 10, 3, 0x00FFFFFF, 255);
    gfx_text(&font_ui, x + 24, y + 2, label, COL_INK);
}
bool ui_radio_hit(int x, int y, const char *label, int px, int py) { return ui_hit(x, y, 24 + gfx_text_w(&font_ui, label), UI_RADIO_H, px, py); }

/* ---- tab bar ---- */
void ui_tabs_draw(int x, int y, int w, const char *const *labels, int n, int sel, int hot) {
    if (n <= 0) return;
    gfx_fill_rect(x, y + UI_TABS_H - 1, w, 1, COL_LINE);
    for (int i = 0; i < n; i++) {
        int x0 = x + w * i / n, x1 = x + w * (i + 1) / n;
        if (i == sel) { gfx_fill_rect(x0 + 6, y + UI_TABS_H - 3, x1 - x0 - 12, 3, COL_ACC); }
        else if (i == hot) gfx_rrect(x0 + 4, y + 3, x1 - x0 - 8, UI_TABS_H - 8, 6, 0x00E3E6EB, 255);
        gfx_text_c(i == sel ? &font_ub : &font_ui, (x0 + x1) / 2, y + 6, labels[i], i == sel ? COL_ACC : COL_INK);
    }
}
int ui_tabs_hit(int x, int y, int w, int n, int px, int py) {
    if (n <= 0 || w <= 0 || py < y || py >= y + UI_TABS_H || px < x || px >= x + w) return -1;
    int i = (px - x) * n / w;
    return i < n ? i : -1;
}

/* ---- drop-down list ---- */
#define COMBO_ROW 24
void ui_combo_draw(const ui_combo_t *c, int x, int y, int w) {
    gfx_rrect(x, y, w, UI_COMBO_H, 7, 0x00FFFFFF, 255);
    gfx_rrect_border(x, y, w, UI_COMBO_H, 7, c->open ? COL_ACC : COL_LINE, 255);
    if (c->n > 0) gfx_text(&font_ui, x + 10, y + 6, c->items[c->sel < 0 || c->sel >= c->n ? 0 : c->sel], 0x00202328);
    int ax = x + w - 18, ay = y + UI_COMBO_H / 2;                                    /* chevron */
    gfx_line(ax, ay - 2, ax + 4, ay + 2, COL_INK2, 2); gfx_line(ax + 4, ay + 2, ax + 8, ay - 2, COL_INK2, 2);
    if (!c->open) return;
    int lh = c->n * COMBO_ROW + 8, ly = y + UI_COMBO_H + 2;
    gfx_rrect(x, ly, w, lh, 8, 0x00FFFFFF, 255);
    gfx_rrect_border(x, ly, w, lh, 8, COL_LINE, 255);
    for (int i = 0; i < c->n; i++) {
        int ry = ly + 4 + i * COMBO_ROW;
        if (i == c->hot) gfx_rrect(x + 4, ry, w - 8, COMBO_ROW, 5, COL_ACC, 255);
        gfx_text(&font_ui, x + 12, ry + 4, c->items[i], i == c->hot ? 0x00FFFFFF : 0x00202328);
        if (i == c->sel && i != c->hot) gfx_fill_rect(x + 6, ry + COMBO_ROW / 2 - 2, 4, 4, COL_ACC);
    }
}
int ui_combo_mouse(ui_combo_t *c, int x, int y, int w, int lx, int ly, int buttons, int ev) {
    (void)buttons;
    int lt = y + UI_COMBO_H + 2;
    bool on_list = c->open && lx >= x && lx < x + w && ly >= lt + 4 && ly < lt + 4 + c->n * COMBO_ROW;
    if (ev == 0) { if (c->open) c->hot = on_list ? (ly - lt - 4) / COMBO_ROW : -1; return on_list ? -1 : 0; }
    if (ev != 1) return 0;
    if (ui_hit(x, y, w, UI_COMBO_H, lx, ly)) { c->open = !c->open; c->hot = c->sel; return -1; }
    if (!c->open) return 0;
    c->open = false;
    if (on_list) { int i = (ly - lt - 4) / COMBO_ROW; if (i != c->sel) { c->sel = i; return 1; } return -1; }
    return -1;                                                                    /* click elsewhere closes the list and is swallowed */
}

int ui_combo_key(ui_combo_t *c, int ch) {
    if (c->n <= 0) return 0;
    if (!c->open) {
        if (ch == 10 || ch == ' ' || ch == KEY_DOWN) { c->open = true; c->hot = c->sel; return -1; }
        return 0;
    }
    if (ch == KEY_DOWN) { c->hot = c->hot < 0 ? 0 : (c->hot + 1 < c->n ? c->hot + 1 : c->hot); return -1; }
    if (ch == KEY_UP) { c->hot = c->hot < 0 ? 0 : (c->hot > 0 ? c->hot - 1 : 0); return -1; }
    if (ch == 27) { c->open = false; return -1; }
    if (ch == 10 || ch == ' ') {
        c->open = false;
        if (c->hot >= 0 && c->hot < c->n && c->hot != c->sel) { c->sel = c->hot; return 1; }
        return -1;
    }
    return -1;                                                                    /* an open list swallows other keys */
}

/* ---- menu bar ---- */
#define ITEM_H 22
static int menu_x(const ui_menubar_t *b, int i) {
    int x = 8;
    for (int k = 0; k < i; k++) x += gfx_text_w(&font_ui, b->menus[k].title) + 20;
    return x;
}
static int menu_w(const ui_menu_t *m) {
    int w = 120;
    for (int i = 0; i < m->n; i++) {
        if (!m->items[i].label) continue;
        int t = gfx_text_w(&font_ui, m->items[i].label) + 32 + (m->items[i].hint ? gfx_text_w(&font_ui, m->items[i].hint) + 24 : 0);
        if (t > w) w = t;
    }
    return w;
}
static int item_h(const ui_menuitem_t *it) { return it->label ? ITEM_H : 9; }
static int menu_h(const ui_menu_t *m) { int h = 8; for (int i = 0; i < m->n; i++) h += item_h(&m->items[i]); return h; }

void ui_menubar_draw(const ui_menubar_t *b, int cx, int cy, int width) {
    gfx_fill_rect(cx, cy, width, UI_MENU_H, COL_SIDEBAR);
    gfx_fill_rect(cx, cy + UI_MENU_H - 1, width, 1, COL_LINE);
    for (int i = 0; i < b->nmenus; i++) {
        int x = menu_x(b, i), tw = gfx_text_w(&font_ui, b->menus[i].title);
        if (b->open == i) gfx_rrect(cx + x - 7, cy + 2, tw + 14, UI_MENU_H - 4, 5, COL_ACC, 255);
        gfx_text(&font_ui, cx + x, cy + 5, b->menus[i].title, b->open == i ? 0x00FFFFFF : COL_INK);
    }
    if (b->open < 0 || b->open >= b->nmenus) return;
    const ui_menu_t *m = &b->menus[b->open];
    int mx = cx + menu_x(b, b->open) - 8, my = cy + UI_MENU_H, mw = menu_w(m), mh = menu_h(m);
    gfx_shadow(mx, my, mw, mh, 8, 10, 60);
    gfx_rrect(mx, my, mw, mh, 8, 0x00FFFFFF, 255);
    gfx_rrect_border(mx, my, mw, mh, 8, COL_LINE, 255);
    int y = my + 4;
    for (int i = 0; i < m->n; i++) {
        const ui_menuitem_t *it = &m->items[i];
        if (!it->label) { gfx_fill_rect(mx + 10, y + 4, mw - 20, 1, COL_LINE); y += 9; continue; }
        bool hot = b->hot == i;
        if (hot) gfx_rrect(mx + 4, y, mw - 8, ITEM_H, 5, COL_ACC, 255);
        gfx_text(&font_ui, mx + 14, y + 4, it->label, hot ? 0x00FFFFFF : COL_INK);
        if (it->hint) gfx_text(&font_ui, mx + mw - 14 - gfx_text_w(&font_ui, it->hint), y + 4, it->hint, hot ? 0x00FFFFFF : COL_INK2);
        y += ITEM_H;
    }
}

int ui_menubar_mouse(ui_menubar_t *b, int lx, int ly, int buttons, int ev) {
    (void)buttons;
    int over = -1;
    for (int i = 0; i < b->nmenus; i++) {
        int x = menu_x(b, i), tw = gfx_text_w(&font_ui, b->menus[i].title);
        if (ui_hit(x - 7, 0, tw + 14, UI_MENU_H, lx, ly)) over = i;
    }
    if (b->open >= 0) {
        const ui_menu_t *m = &b->menus[b->open];
        int mx = menu_x(b, b->open) - 8, my = UI_MENU_H, mw = menu_w(m), mh = menu_h(m);
        if (ev == 0) {                                              /* hover */
            if (over >= 0) { b->open = over; b->hot = -1; return -2; }
            b->hot = -1;
            if (ui_hit(mx, my, mw, mh, lx, ly)) {
                int y = my + 4;
                for (int i = 0; i < m->n; i++) { int h = item_h(&m->items[i]); if (m->items[i].label && ly >= y && ly < y + h) b->hot = i; y += h; }
            }
            return -2;
        }
        if (ev == 1) {
            if (over >= 0) { b->open = b->open == over ? -1 : over; b->hot = -1; return -2; }
            int pick = -1;
            if (ui_hit(mx, my, mw, mh, lx, ly)) {
                int y = my + 4;
                for (int i = 0; i < m->n; i++) { int h = item_h(&m->items[i]); if (m->items[i].label && ly >= y && ly < y + h) pick = m->items[i].id; y += h; }
            }
            b->open = -1; b->hot = -1;
            return pick >= 0 ? pick : -2;                           /* a click anywhere else just closes the menu */
        }
        return -2;
    }
    if (ev == 1 && over >= 0) { b->open = over; b->hot = -1; return -2; }
    return -1;
}

/* ---- single-line text field ---- */
void ui_field_draw(const ui_field_t *f, int x, int y, int w, int h) {
    gfx_rrect(x, y, w, h, 6, 0x00FFFFFF, 255);
    gfx_rrect_border(x, y, w, h, 6, f->focus ? COL_ACC : COL_LINE, 255);
    int maxc = (w - 12) / 8;                                       /* font_ui is not fixed-width; scroll by characters */
    int start = f->caret > maxc ? f->caret - maxc : 0;
    char tmp[96]; int n = 0;
    for (int i = start; i < f->len && n < (int)sizeof tmp - 1 && n < maxc + 8; i++) tmp[n++] = f->buf[i];
    tmp[n] = 0;
    gfx_text(&font_ui, x + 6, y + (h - 14) / 2, tmp, COL_INK);
    if (f->focus && (ticks / 50) % 2 == 0) {
        char pre[96]; int p = 0;
        for (int i = start; i < f->caret && p < (int)sizeof pre - 1; i++) pre[p++] = f->buf[i];
        pre[p] = 0;
        gfx_fill_rect(x + 6 + gfx_text_w(&font_ui, pre), y + 4, 1, h - 8, COL_ACC);
    }
}
static void fins(ui_field_t *f, const char *s, int n) {
    for (int i = 0; i < n; i++) {
        if (f->len >= (int)sizeof f->buf - 1) return;
        char c = s[i];
        if (c < 32 || c > 126) continue;
        for (int k = f->len; k > f->caret; k--) f->buf[k] = f->buf[k - 1];
        f->buf[f->caret++] = c; f->len++; f->buf[f->len] = 0;
    }
}
bool ui_field_key(ui_field_t *f, int ch) {
    if (ch & KEY_CTRL) {
        if ((ch & 0xFF) == 'v') { int n; const char *t = clip_get(&n); for (int i = 0; i < n && t[i] != '\n'; i++) fins(f, t + i, 1); return true; }
        if ((ch & 0xFF) == 'a') { f->caret = f->len; return true; }
        return false;
    }
    switch (ch) {
    case '\b': if (f->caret > 0) { for (int k = f->caret - 1; k < f->len; k++) f->buf[k] = f->buf[k + 1]; f->caret--; f->len--; } return true;
    case KEY_DEL: if (f->caret < f->len) { for (int k = f->caret; k < f->len; k++) f->buf[k] = f->buf[k + 1]; f->len--; } return true;
    case KEY_LEFT: if (f->caret > 0) f->caret--; return true;
    case KEY_RIGHT: if (f->caret < f->len) f->caret++; return true;
    case KEY_HOME: f->caret = 0; return true;
    case KEY_END: f->caret = f->len; return true;
    default:
        if (ch >= 32 && ch < 127) { char c = (char)ch; fins(f, &c, 1); return true; }
        return false;
    }
}
void ui_field_click(ui_field_t *f, int x, int lx) {
    int best = 0, bd = 1 << 30;
    for (int i = 0; i <= f->len; i++) {
        char pre[96]; int p = 0;
        for (int k = 0; k < i && p < (int)sizeof pre - 1; k++) pre[p++] = f->buf[k];
        pre[p] = 0;
        int d = lx - (x + 6 + gfx_text_w(&font_ui, pre)); if (d < 0) d = -d;
        if (d < bd) { bd = d; best = i; }
    }
    f->caret = best;
}
