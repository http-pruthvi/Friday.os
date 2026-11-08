#include "ui.h"

/* Open / Save As dialog: folder list (folders first), ".." to go up, name field, OK / Cancel. */
#define MAXE   128
#define RH     22
#define LX     12
#define LY     34
#define LW     404
#define LH     220
#define SBX    (LX + LW)
#define DW     440
#define DH     336

typedef struct {
    fs_dirent_t ent[MAXE]; int n;           /* sorted: ".." first, then folders, then files */
    uint32_t dir; char path[96];
    int sel, top, last_click_i; uint64_t last_click_t;
    bool save; ui_field_t name; bool name_focus; bool fresh;   /* fresh: the prefilled name is "selected" - the first typed character replaces it */
    ui_vscroll_t sb;
    window_t *owner; ui_file_cb cb;
    int cw, ch;
} fd_t;

static bool dots(const char *s) { return s[0] == '.' && (!s[1] || (s[1] == '.' && !s[2])); }

static void fd_load(fd_t *d) {
    fs_dirent_t *tmp = kmalloc(sizeof(fs_dirent_t) * MAXE);
    d->n = 0; d->sel = -1; d->top = 0;
    if (!tmp) return;
    int n = fs_list(d->dir, tmp, MAXE);
    if (n < 0) n = 0;
    if (d->dir != fs_root()) {
        fs_dirent_t up; memset(&up, 0, sizeof up); kstrcpy_n(up.name, "..", sizeof up.name); up.is_dir = true;
        d->ent[d->n++] = up;
    }
    for (int pass = 0; pass < 2; pass++)
        for (int i = 0; i < n && d->n < MAXE; i++) {
            if (dots(tmp[i].name) || (tmp[i].is_dir ? 0 : 1) != pass) continue;
            d->ent[d->n++] = tmp[i];
        }
    kfree(tmp);
    d->sb.total = d->n; d->sb.view = LH / RH; d->sb.pos = 0;
}

static void fd_enter(fd_t *d, int i) {                       /* go into folder i */
    fs_dirent_t *e = &d->ent[i];
    if (!kstrcmp(e->name, "..")) {
        int l = (int)kstrlen(d->path);
        while (l > 0 && d->path[l - 1] != '/') l--;
        if (l > 1) l--;
        d->path[l] = 0;
        if (!d->path[0]) kstrcpy_n(d->path, "/", sizeof d->path);
    } else {
        int l = (int)kstrlen(d->path);
        if (l > 1 && l < (int)sizeof d->path - 2) { d->path[l++] = '/'; d->path[l] = 0; }
        ksnprintf(d->path + l, sizeof d->path - (size_t)l, "%s", e->name);
    }
    d->dir = e->cluster ? e->cluster : fs_root();
    fd_load(d);
}

static void fd_finish(window_t *w, fd_t *d) {                /* confirm: call back, close */
    char name[48];
    if (d->save) {
        if (!d->name.len) return;
        int n = 0;
        for (int i = 0; i < d->name.len && n < 47; i++) { char c = d->name.buf[i]; name[n++] = (c >= 'a' && c <= 'z') ? (char)(c - 32) : c; }
        name[n] = 0;
    } else {
        if (d->sel < 0 || d->ent[d->sel].is_dir) return;
        kstrcpy_n(name, d->ent[d->sel].name, sizeof name);
    }
    window_t *o = d->owner; ui_file_cb cb = d->cb; uint32_t dir = d->dir;
    w->close_req = true;
    if (cb && o && wm_alive(o)) cb(o, dir, name);
}

static void fd_ok(window_t *w, fd_t *d) {
    if (!d->save && d->sel >= 0 && d->ent[d->sel].is_dir) { fd_enter(d, d->sel); return; }
    fd_finish(w, d);
}

static void fd_activate(window_t *w, fd_t *d, int i) {
    if (d->ent[i].is_dir) { fd_enter(d, i); return; }
    if (d->save) { d->name.len = 0; d->name.caret = 0; d->name.buf[0] = 0; for (const char *s = d->ent[i].name; *s && d->name.len < 90; s++) d->name.buf[d->name.len++] = *s; d->name.buf[d->name.len] = 0; d->name.caret = d->name.len; }
    else { d->sel = i; fd_finish(w, d); }
}

static void fd_draw(window_t *w, int cx, int cy) {
    fd_t *d = w->priv;
    gfx_fill_rect(cx, cy, d->cw, d->ch, COL_WIN);
    char hdr[110]; ksnprintf(hdr, sizeof hdr, "Folder: %s", d->path);
    gfx_text(&font_ui, cx + LX, cy + 10, hdr, COL_INK2);
    gfx_rrect(cx + LX, cy + LY, LW, LH, 8, 0x00FFFFFF, 255);
    gfx_rrect_border(cx + LX, cy + LY, LW, LH, 8, COL_LINE, 255);
    int rows = LH / RH;
    for (int r = 0; r < rows; r++) {
        int i = d->top + r;
        if (i >= d->n) break;
        int y = cy + LY + r * RH;
        if (i == d->sel) gfx_rrect(cx + LX + 3, y + 1, LW - 6, RH - 2, 5, COL_PILL, 255);
        fs_dirent_t *e = &d->ent[i];
        gfx_rrect(cx + LX + 10, y + 5, 14, 12, 3, e->is_dir ? COL_BLUE : 0x00B4B7BD, 255);
        gfx_text(&font_ui, cx + LX + 32, y + 4, e->name, COL_INK);
        if (!e->is_dir) { char sz[24]; ksnprintf(sz, sizeof sz, "%u B", (unsigned)e->size); gfx_text(&font_sm, cx + LX + LW - 12 - gfx_text_w(&font_sm, sz), y + 6, sz, COL_INK2); }
    }
    if (!d->n) gfx_text(&font_ui, cx + LX + 12, cy + LY + 10, "(empty)", COL_INK2);
    ui_vscroll_t s = d->sb; s.x += cx; s.y += cy;
    ui_vscroll_draw(&s);
    gfx_text(&font_ui, cx + LX, cy + 270, d->save ? "Save as:" : "File:", COL_INK2);
    ui_field_t f = d->name; f.focus = d->save && d->name_focus;
    if (d->save) { ui_field_draw(&f, cx + 70, cy + 262, 300, 28); if (d->fresh) gfx_fill_rect_a(cx + 76, cy + 266, gfx_text_w(&font_ui, d->name.buf), 20, COL_BLUE, 60); }
    else { gfx_rrect(cx + 70, cy + 262, 300, 28, 6, 0x00F0F1F4, 255); gfx_text(&font_ui, cx + 76, cy + 269, d->sel >= 0 && !d->ent[d->sel].is_dir ? d->ent[d->sel].name : "", COL_INK); }
    ui_button(cx + DW - 12 - 2 - 80 - 8 - 80, cy + 298, 80, 28, "Cancel", false, ui_hit(DW - 182, 298, 80, 28, mouse.x - cx, mouse.y - cy));
    ui_button(cx + DW - 14 - 80, cy + 298, 80, 28, d->save ? "Save" : "Open", true, ui_hit(DW - 94, 298, 80, 28, mouse.x - cx, mouse.y - cy));
}

static void fd_scroll(fd_t *d, int by) {
    int max = d->n - LH / RH; if (max < 0) max = 0;
    d->top += by; if (d->top > max) d->top = max; if (d->top < 0) d->top = 0;
    d->sb.pos = d->top;
}

static void fd_mouse(window_t *w, int lx, int ly, int buttons, int ev) {
    fd_t *d = w->priv;
    d->sb.x = SBX; d->sb.y = LY; d->sb.h = LH;
    if (ui_vscroll_mouse(&d->sb, lx, ly, buttons, ev)) { d->top = d->sb.pos; return; }
    if (ev != 1 || !(buttons & 1)) return;
    if (ui_hit(LX, LY, LW, LH, lx, ly)) {
        int i = d->top + (ly - LY) / RH;
        if (i < d->n) {
            bool dbl = i == d->last_click_i && ticks - d->last_click_t < 40;
            d->sel = i; d->last_click_i = i; d->last_click_t = ticks; d->name_focus = false; d->fresh = false;
            if (d->save && !d->ent[i].is_dir) { d->name.len = 0; for (const char *s = d->ent[i].name; *s && d->name.len < 90; s++) d->name.buf[d->name.len++] = *s; d->name.buf[d->name.len] = 0; d->name.caret = d->name.len; }
            if (dbl) fd_activate(w, d, i);
        }
        return;
    }
    if (d->save && ui_hit(70, 262, 300, 28, lx, ly)) { d->name_focus = true; d->fresh = false; ui_field_click(&d->name, 70, lx); return; }
    if (ui_hit(DW - 182, 298, 80, 28, lx, ly)) { w->close_req = true; return; }
    if (ui_hit(DW - 94, 298, 80, 28, lx, ly)) fd_ok(w, d);
}

static void fd_key(window_t *w, int ch) {
    fd_t *d = w->priv;
    if (ch == 27) { w->close_req = true; return; }
    if (ch == '\n') { fd_ok(w, d); return; }
    if (d->save && d->name_focus && d->fresh) {
        d->fresh = false;
        if ((ch >= 32 && ch < 127) || ch == 8 || ch == KEY_DEL) { d->name.len = 0; d->name.caret = 0; d->name.buf[0] = 0; if (ch == 8 || ch == KEY_DEL) return; }
    }
    if (d->save && d->name_focus && ui_field_key(&d->name, ch)) return;
    if (ch == KEY_DOWN && d->sel + 1 < d->n) { d->sel++; if (d->sel >= d->top + LH / RH) fd_scroll(d, 1); }
    else if (ch == KEY_UP && d->sel > 0) { d->sel--; if (d->sel < d->top) fd_scroll(d, -1); }
    else if (ch == KEY_PGDN) fd_scroll(d, LH / RH);
    else if (ch == KEY_PGUP) fd_scroll(d, -(LH / RH));
    else if (ch == '\t' && d->save) d->name_focus = !d->name_focus;
    else if (d->save && ch >= 32 && ch < 127) { d->name_focus = true; if (d->fresh) { d->fresh = false; d->name.len = 0; d->name.caret = 0; d->name.buf[0] = 0; } ui_field_key(&d->name, ch); }
}

static void fd_wheel(window_t *w, int dz) { fd_scroll(w->priv, dz * 3); }

void ui_filedlg(int x, int y, bool save, uint32_t dir, const char *deflt, window_t *owner, ui_file_cb cb) {
    window_t *w = kzalloc(sizeof *w);
    fd_t *d = kzalloc(sizeof *d);
    if (!w || !d) { kfree(w); kfree(d); return; }
    d->dir = dir ? dir : fs_root(); d->save = save; d->owner = owner; d->cb = cb; d->sel = -1; d->last_click_i = -1;
    d->cw = DW; d->ch = DH;
    kstrcpy_n(d->path, d->dir == fs_root() ? "/" : "(subfolder)", sizeof d->path);
    if (deflt) for (const char *s = deflt; *s && d->name.len < 90; s++) d->name.buf[d->name.len++] = *s;
    d->name.buf[d->name.len] = 0; d->name.caret = d->name.len; d->name_focus = save; d->fresh = save && deflt && deflt[0];
    fd_load(d);
    w->x = x; w->y = y; w->w = DW + 2; w->h = DH + TITLE_H + 1;
    kstrcpy_n(w->title, save ? "Save As" : "Open File", sizeof w->title);
    w->draw = fd_draw; w->key = fd_key; w->mouse = fd_mouse; w->wheel = fd_wheel; w->priv = d; w->want_hover = true;
    wm_open(w);
}
