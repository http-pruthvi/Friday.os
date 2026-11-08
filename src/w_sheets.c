#include "kernel.h"
#include "ui.h"
#include "sheet.h"

/* Friday Sheets: spreadsheet app (grid, formulas, undo, CSV + native files). Engine in sheet.c. */

enum { M_NEW = 1, M_OPEN, M_SAVE, M_SAVEAS, M_EXPCSV, M_UNDO, M_REDO, M_CUT, M_COPY, M_PASTE, M_CLEAR, M_FILL, M_SUM };
static const ui_menuitem_t file_items[] = { { "New", M_NEW, "" }, { "Open...", M_OPEN, "Ctrl+O" }, { "Save", M_SAVE, "Ctrl+S" }, { "Save As...", M_SAVEAS, "" }, { NULL, 0, NULL }, { "Export as CSV...", M_EXPCSV, "" } };
static const ui_menuitem_t edit_items[] = { { "Undo", M_UNDO, "Ctrl+Z" }, { "Redo", M_REDO, "Ctrl+Y" }, { NULL, 0, NULL }, { "Cut", M_CUT, "Ctrl+X" }, { "Copy", M_COPY, "Ctrl+C" }, { "Paste", M_PASTE, "Ctrl+V" }, { "Clear cells", M_CLEAR, "Del" }, { NULL, 0, NULL }, { "Fill down", M_FILL, "Ctrl+D" }, { "AutoSum below", M_SUM, "" } };
static const ui_menu_t menus[] = { { "File", file_items, 6 }, { "Edit", edit_items, 10 } };

#define FB_Y   UI_MENU_H
#define FB_H   32
#define HDR_Y  (FB_Y + FB_H)
#define HDR_H  22
#define GRID_Y (HDR_Y + HDR_H)
#define RH     22
#define CWID   90
#define RHW    46
#define STAT_H 24
#define UNDO_MAX 30

typedef struct { uint8_t *b; int n; } snap_t;
typedef struct {
    sheet_t *sh;
    uint32_t dir; char name[48];
    ui_menubar_t bar; ui_vscroll_t sb;
    int cw, ch, top_row, left_col;
    int cur_c, cur_r, anc_c, anc_r;
    bool editing; char ed[256]; int edlen, edcaret;
    bool drag; int drag_mode;                              /* 0 cells, 1 columns, 2 rows */
    char msg[40];
    int confirm, after;
    snap_t und[UNDO_MAX]; int nund; snap_t red[UNDO_MAX]; int nred;
    char *cp_txt; int cp_c, cp_r;                          /* last text we put on the clipboard + its origin (lets paste adjust formulas) */
    uint64_t click_t; int click_c, click_r;
    uint32_t st_gen; int st_rect[4]; int st_n; int64_t st_sum;
} sw_t;

static int imin(int a, int b) { return a < b ? a : b; }
static int imax(int a, int b) { return a > b ? a : b; }
static int vis_rows(const sw_t *w) { int v = (w->ch - GRID_Y - STAT_H) / RH; return v < 1 ? 1 : v; }
static int vis_cols(const sw_t *w) { int v = (w->cw - RHW - 12) / CWID; return v < 1 ? 1 : v; }
static void sel_rect(const sw_t *w, int *c1, int *r1, int *c2, int *r2) {
    *c1 = imin(w->cur_c, w->anc_c); *c2 = imax(w->cur_c, w->anc_c);
    *r1 = imin(w->cur_r, w->anc_r); *r2 = imax(w->cur_r, w->anc_r);
}
static void ensure_visible(sw_t *w) {
    if (w->cur_r < w->top_row) w->top_row = w->cur_r;
    if (w->cur_r >= w->top_row + vis_rows(w)) w->top_row = w->cur_r - vis_rows(w) + 1;
    if (w->cur_c < w->left_col) w->left_col = w->cur_c;
    if (w->cur_c >= w->left_col + vis_cols(w)) w->left_col = w->cur_c - vis_cols(w) + 1;
    if (w->top_row < 0) w->top_row = 0;
    if (w->left_col < 0) w->left_col = 0;
}
static void set_title(window_t *win, sw_t *w) {
    ksnprintf(win->title, sizeof win->title, "Sheets - %s%s", w->name[0] ? w->name : "Untitled", w->sh->modified ? " *" : "");
}

/* ---------- undo ---------- */
static void snaps_free(snap_t *a, int *n) { for (int i = 0; i < *n; i++) kfree(a[i].b); *n = 0; }
static bool snap_take(sw_t *w, snap_t *out) { out->n = sheet_save_native(w->sh, &out->b); return out->n >= 0; }
static void undo_push(sw_t *w) {                         /* call BEFORE changing cells */
    snaps_free(w->red, &w->nred);
    if (w->nund == UNDO_MAX) { kfree(w->und[0].b); for (int i = 1; i < UNDO_MAX; i++) w->und[i - 1] = w->und[i]; w->nund--; }
    if (snap_take(w, &w->und[w->nund])) w->nund++;
}
static void undo_do(sw_t *w, bool redo) {
    snap_t *from = redo ? w->red : w->und; int *nf = redo ? &w->nred : &w->nund;
    snap_t *to = redo ? w->und : w->red; int *nt = redo ? &w->nund : &w->nred;
    if (!*nf) return;
    snap_t cur;
    if (snap_take(w, &cur)) { if (*nt == UNDO_MAX) { kfree(to[0].b); for (int i = 1; i < UNDO_MAX; i++) to[i - 1] = to[i]; (*nt)--; } to[(*nt)++] = cur; }
    snap_t s = from[--(*nf)];
    sheet_load_native(w->sh, s.b, s.n);
    kfree(s.b);
    w->sh->modified = true;
}

/* ---------- editing ---------- */
static void start_edit(sw_t *w, const char *init, bool append) {
    kstrcpy_n(w->ed, init, sizeof w->ed);
    w->edlen = (int)kstrlen(w->ed); w->edcaret = append ? w->edlen : w->edlen;
    w->editing = true;
}
static void cancel_edit(sw_t *w) { w->editing = false; }
static void move_cursor(sw_t *w, int dc, int dr, bool extend) {
    w->cur_c = imax(0, imin(SH_COLS - 1, w->cur_c + dc));
    w->cur_r = imax(0, imin(SH_ROWS - 1, w->cur_r + dr));
    if (!extend) { w->anc_c = w->cur_c; w->anc_r = w->cur_r; }
    ensure_visible(w);
}
static void commit_edit(sw_t *w, int dc, int dr) {
    if (!w->editing) return;
    w->editing = false;
    if (kstrcmp(w->ed, sheet_text(w->sh, w->cur_c, w->cur_r))) { undo_push(w); sheet_set(w->sh, w->cur_c, w->cur_r, w->ed); }
    move_cursor(w, dc, dr, false);
}

static void clear_sel(sw_t *w) {
    int c1, r1, c2, r2; sel_rect(w, &c1, &r1, &c2, &r2);
    undo_push(w);
    for (int r = r1; r <= r2; r++) for (int c = c1; c <= c2; c++) sheet_put(w->sh, c, r, "");
    sheet_recalc(w->sh);
}
static void copy_sel(sw_t *w) {
    int c1, r1, c2, r2; sel_rect(w, &c1, &r1, &c2, &r2);
    int cap = 64;
    for (int r = r1; r <= r2; r++) for (int c = c1; c <= c2; c++) cap += (int)kstrlen(sheet_text(w->sh, c, r)) + 1;
    if (cap > (4 << 20)) { kstrcpy_n(w->msg, "selection too large to copy", sizeof w->msg); return; }
    char *b = kmalloc((size_t)cap);
    if (!b) return;
    int n = 0;
    for (int r = r1; r <= r2; r++) for (int c = c1; c <= c2; c++) {
        const char *t = sheet_text(w->sh, c, r); int l = (int)kstrlen(t);
        memcpy(b + n, t, (size_t)l); n += l;
        b[n++] = c == c2 ? '\n' : '\t';
    }
    b[n] = 0;
    clip_set(b, n);
    kfree(w->cp_txt); w->cp_txt = b; w->cp_c = c1; w->cp_r = r1;
}
static void paste_clip(sw_t *w) {
    int n = 0; const char *t = clip_get(&n);
    if (!t || n <= 0) return;
    bool mine = w->cp_txt && !kstrcmp(w->cp_txt, t);
    int c1, r1, c2, r2; sel_rect(w, &c1, &r1, &c2, &r2);
    undo_push(w);
    int c = c1, r = r1, i = 0;
    char f[300], g[300];
    while (i < n && r < SH_ROWS) {
        int fl = 0;
        while (i < n && t[i] != '\t' && t[i] != '\n' && t[i] != '\r') { if (fl < 255) f[fl++] = t[i]; i++; }
        f[fl] = 0;
        const char *put = f;
        if (mine && f[0] == '=') { sheet_shift(f, (c - c1) + (c1 - w->cp_c), (r - r1) + (r1 - w->cp_r), g, sizeof g); put = g; }
        if (c < SH_COLS) sheet_put(w->sh, c, r, put);
        if (i >= n) break;
        char term = t[i++];
        if (term == '\t') c++;
        else { if (term == '\r' && i < n && t[i] == '\n') i++; r++; c = c1; }
    }
    sheet_recalc(w->sh);
}
static void fill_down(sw_t *w) {
    int c1, r1, c2, r2; sel_rect(w, &c1, &r1, &c2, &r2);
    if (r1 == r2) { r2 = imin(SH_ROWS - 1, r1 + 1); if (r2 == r1) return; }          /* single cell: fill the cell below */
    undo_push(w);
    char g[300];
    for (int c = c1; c <= c2; c++) {
        const char *src = sheet_text(w->sh, c, r1);
        for (int r = r1 + 1; r <= r2; r++) {
            if (src[0] == '=') { sheet_shift(src, 0, r - r1, g, sizeof g); sheet_put(w->sh, c, r, g); }
            else sheet_put(w->sh, c, r, src);
        }
    }
    sheet_recalc(w->sh);
}
static void autosum(sw_t *w) {
    int c1, r1, c2, r2; sel_rect(w, &c1, &r1, &c2, &r2);
    if (r2 + 1 >= SH_ROWS) return;
    undo_push(w);
    for (int c = c1; c <= c2; c++) {
        char a[16], b[16], f[64];
        sheet_cellname(c, r1, a, sizeof a); sheet_cellname(c, r2, b, sizeof b);
        ksnprintf(f, sizeof f, "=SUM(%s:%s)", a, b);
        sheet_put(w->sh, c, r2 + 1, f);
    }
    sheet_recalc(w->sh);
    w->cur_r = r2 + 1; w->anc_r = r2 + 1; w->cur_c = c1; w->anc_c = c1; ensure_visible(w);
}

/* ---------- files ---------- */
static bool has_ext(const char *s, const char *ext) {
    int l = (int)kstrlen(s), e = (int)kstrlen(ext);
    if (l < e) return false;
    for (int i = 0; i < e; i++) if (((s[l - e + i]) | 32) != ((ext[i]) | 32)) return false;
    return true;
}
static bool has_dot(const char *s) { for (; *s; s++) if (*s == '.') return true; return false; }
static void sw_save(window_t *win, sw_t *w, bool csv) {
    uint8_t *buf = NULL; int n;
    if (!csv && has_ext(w->name, ".XLSX")) { size_t xn = 0; n = xlsx_export(w->sh, &buf, &xn) ? (int)xn : -1; }
    else if (csv || has_ext(w->name, ".CSV")) { csv = true; n = sheet_export_csv(w->sh, &buf); }
    else n = sheet_save_native(w->sh, &buf);
    if (n < 0) { kstrcpy_n(w->msg, "out of memory", sizeof w->msg); return; }
    bool ok = fs_write_file(w->dir, w->name, buf, (uint32_t)n);
    kfree(buf);
    if (!ok) kstrcpy_n(w->msg, "save failed", sizeof w->msg);
    else if (has_ext(w->name, ".CSV") && !csv) { w->sh->modified = false; kstrcpy_n(w->msg, "saved", sizeof w->msg); }
    else { if (!csv) w->sh->modified = false; kstrcpy_n(w->msg, csv ? "CSV exported" : "saved", sizeof w->msg); }
    set_title(win, w);
}
static void cb_open(window_t *win, uint32_t dir, const char *name);
static void cb_save(window_t *win, uint32_t dir, const char *name);
static void do_new(sw_t *w) {
    sheet_clear(w->sh); snaps_free(w->und, &w->nund); snaps_free(w->red, &w->nred);
    w->name[0] = 0; w->cur_c = w->cur_r = w->anc_c = w->anc_r = 0; w->top_row = w->left_col = 0; w->editing = false; w->msg[0] = 0;
}
static void perform(window_t *win, sw_t *w, int what) {
    if (what == 1) win->close_req = true;
    else if (what == 2) do_new(w);
    else if (what == 3) ui_filedlg(win->x + 40, win->y + 40, false, w->dir, NULL, win, cb_open);
}
static bool guard(sw_t *w, int what) { if (w->sh->modified) { w->confirm = what; return true; } return false; }
static void cb_open(window_t *win, uint32_t dir, const char *name) {
    sw_t *w = win->priv;
    fs_dirent_t e;
    if (!fs_find(dir, name, &e) || e.is_dir || e.size > (4u << 20)) { kstrcpy_n(w->msg, "cannot open", sizeof w->msg); return; }
    uint8_t *tmp = kmalloc(e.size + 1);
    if (!tmp) return;
    int got = fs_read_file(e.cluster, e.size, (char *)tmp, e.size);
    if (got < 0) got = 0;
    tmp[got] = 0;
    bool ok;
    if (got >= 4 && tmp[0] == 'P' && tmp[1] == 'K') { ok = xlsx_import(w->sh, tmp, (size_t)got); if (!ok) kstrcpy_n(w->msg, "not a readable .xlsx", sizeof w->msg); }
    else if (got >= 5 && !memcmp(tmp, "FSH1\n", 5)) ok = sheet_load_native(w->sh, tmp, got);
    else ok = sheet_import_csv(w->sh, tmp, got);
    kfree(tmp);
    if (!ok) return;
    snaps_free(w->und, &w->nund); snaps_free(w->red, &w->nred);
    w->dir = dir; kstrcpy_n(w->name, name, sizeof w->name);
    w->cur_c = w->cur_r = w->anc_c = w->anc_r = 0; w->top_row = w->left_col = 0; w->editing = false; w->msg[0] = 0;
    set_title(win, w);
}
static void cb_save(window_t *win, uint32_t dir, const char *name) {
    sw_t *w = win->priv;
    w->dir = dir; kstrcpy_n(w->name, name, sizeof w->name);
    if (!has_dot(w->name)) { int l = (int)kstrlen(w->name); if (l < 40) kstrcpy_n(w->name + l, ".FSH", 5); }
    sw_save(win, w, false);
    if (w->after && !w->sh->modified) { int a = w->after; w->after = 0; perform(win, w, a); }
}
static void cb_expcsv(window_t *win, uint32_t dir, const char *name) {
    sw_t *w = win->priv;
    char keep[48]; uint32_t kd = w->dir; kstrcpy_n(keep, w->name, sizeof keep);
    w->dir = dir; kstrcpy_n(w->name, name, sizeof w->name);
    if (!has_dot(w->name)) { int l = (int)kstrlen(w->name); if (l < 40) kstrcpy_n(w->name + l, ".CSV", 5); }
    sw_save(win, w, true);
    w->dir = kd; kstrcpy_n(w->name, keep, sizeof w->name);
    set_title(win, w);
}

/* ---------- actions ---------- */
static void act(window_t *win, sw_t *w, int id) {
    w->after = 0;
    if (w->editing && id != M_SAVE && id != M_SAVEAS) commit_edit(w, 0, 0);
    switch (id) {
    case M_NEW: if (guard(w, 2)) return; do_new(w); break;
    case M_OPEN: if (guard(w, 3)) return; perform(win, w, 3); return;
    case M_SAVE: if (w->editing) commit_edit(w, 0, 0); if (w->name[0]) sw_save(win, w, false); else ui_filedlg(win->x + 40, win->y + 40, true, w->dir, "BOOK.FSH", win, cb_save); break;
    case M_SAVEAS: ui_filedlg(win->x + 40, win->y + 40, true, w->dir, w->name[0] ? w->name : "BOOK.FSH", win, cb_save); return;
    case M_EXPCSV: ui_filedlg(win->x + 40, win->y + 40, true, w->dir, "BOOK.CSV", win, cb_expcsv); return;
    case M_UNDO: undo_do(w, false); break;
    case M_REDO: undo_do(w, true); break;
    case M_CUT: copy_sel(w); clear_sel(w); break;
    case M_COPY: copy_sel(w); break;
    case M_PASTE: paste_clip(w); break;
    case M_CLEAR: clear_sel(w); break;
    case M_FILL: fill_down(w); break;
    case M_SUM: autosum(w); break;
    }
    set_title(win, w);
}

/* ---------- confirm dialog (same behaviour as Writer) ---------- */
#define CF_W 380
#define CF_H 130
static void confirm_draw(sw_t *w, int cx, int cy, int mx, int my) {
    int bx = (w->cw - CF_W) / 2, by = (w->ch - CF_H) / 2;
    gfx_fill_rect_a(cx, cy, w->cw, w->ch, 0x00000000, 70);
    gfx_rrect(cx + bx, cy + by, CF_W, CF_H, 12, COL_WIN, 255);
    char t[80]; ksnprintf(t, sizeof t, "Save changes to \"%s\"?", w->name[0] ? w->name : "Untitled");
    gfx_text(&font_ub, cx + bx + 20, cy + by + 18, t, COL_INK);
    gfx_text(&font_ui, cx + bx + 20, cy + by + 44, "Your changes will be lost if you don't save them.", COL_INK2);
    ui_button(cx + bx + 16, cy + by + 84, 100, 30, "Save", true, ui_hit(bx + 16, by + 84, 100, 30, mx, my));
    ui_button(cx + bx + 126, cy + by + 84, 130, 30, "Don't save", false, ui_hit(bx + 126, by + 84, 130, 30, mx, my));
    ui_button(cx + bx + 266, cy + by + 84, 98, 30, "Cancel", false, ui_hit(bx + 266, by + 84, 98, 30, mx, my));
}
static void confirm_do(window_t *win, sw_t *w, int choice) {      /* 0 save, 1 don't save, 2 cancel */
    int what = w->confirm; w->confirm = 0;
    if (choice == 2) return;
    if (choice == 1) { w->sh->modified = false; perform(win, w, what); return; }
    if (w->name[0]) { sw_save(win, w, false); if (!w->sh->modified) perform(win, w, what); }
    else { w->after = what; ui_filedlg(win->x + 40, win->y + 40, true, w->dir, "BOOK.FSH", win, cb_save); }
}
static bool sw_can_close(window_t *win) { sw_t *w = win->priv; if (w->sh->modified) { w->confirm = 1; return false; } return true; }

/* ---------- drawing ---------- */
static void colname(int c, char *o) { o[0] = (char)('A' + c); o[1] = 0; }
static void draw_stats(sw_t *w, int cx, int cy) {
    int c1, r1, c2, r2; sel_rect(w, &c1, &r1, &c2, &r2);
    if (w->st_gen != w->sh->gen || w->st_rect[0] != c1 || w->st_rect[1] != r1 || w->st_rect[2] != c2 || w->st_rect[3] != r2) {
        w->st_gen = w->sh->gen; w->st_rect[0] = c1; w->st_rect[1] = r1; w->st_rect[2] = c2; w->st_rect[3] = r2;
        w->st_n = 0; w->st_sum = 0;
        for (int r = r1; r <= r2; r++) for (int c = c1; c <= c2; c++) { const sval_t *v = sheet_val(w->sh, c, r); if (v->t == SV_NUM) { w->st_n++; w->st_sum += v->n; } }
    }
    int sy = cy + w->ch - STAT_H;
    gfx_fill_rect(cx, sy, w->cw, STAT_H, COL_SIDEBAR);
    gfx_fill_rect(cx, sy, w->cw, 1, COL_LINE);
    if (w->msg[0]) gfx_text(&font_sm, cx + 10, sy + 6, w->msg, COL_INK2);
    if (w->st_n > 1 || (c1 != c2 || r1 != r2)) {
        char a[40], b[40], t[120];
        sval_t s = { SV_NUM, w->st_sum, "" }; sheet_fmt(&s, a, sizeof a);
        sval_t av = { SV_NUM, w->st_n ? w->st_sum / w->st_n : 0, "" }; sheet_fmt(&av, b, sizeof b);
        ksnprintf(t, sizeof t, "Sum: %s    Average: %s    Count: %d", a, b, w->st_n);
        gfx_text(&font_sm, cx + w->cw - 12 - gfx_text_w(&font_sm, t) - 10, sy + 6, t, COL_INK2);
    }
}
static void sw_draw(window_t *win, int cx, int cy) {
    sw_t *w = win->priv;
    int mx = mouse.x - cx, my = mouse.y - cy;
    gfx_fill_rect(cx, cy, w->cw, w->ch, 0x00FFFFFF);
    int c1, r1, c2, r2; sel_rect(w, &c1, &r1, &c2, &r2);
    int vr = vis_rows(w), vc = vis_cols(w) + 1;
    int gx = cx + RHW, gy = cy + GRID_Y, gw = w->cw - RHW - 12, gh = w->ch - GRID_Y - STAT_H;
    /* formula bar */
    gfx_fill_rect(cx, cy + FB_Y, w->cw, FB_H, COL_WIN);
    gfx_fill_rect(cx, cy + FB_Y + FB_H - 1, w->cw, 1, COL_LINE);
    char nm[24];
    if (c1 == c2 && r1 == r2) sheet_cellname(w->cur_c, w->cur_r, nm, sizeof nm);
    else { char a[12], b[12]; sheet_cellname(c1, r1, a, sizeof a); sheet_cellname(c2, r2, b, sizeof b); ksnprintf(nm, sizeof nm, "%s:%s", a, b); }
    gfx_rrect(cx + 8, cy + FB_Y + 5, 80, 22, 6, 0x00FFFFFF, 255); gfx_rrect_border(cx + 8, cy + FB_Y + 5, 80, 22, 6, COL_LINE, 255);
    gfx_text_c(&font_ui, cx + 48, cy + FB_Y + 9, nm, COL_INK);
    gfx_text(&font_ub, cx + 100, cy + FB_Y + 8, "fx", COL_INK2);
    gfx_rrect(cx + 124, cy + FB_Y + 5, w->cw - 134, 22, 6, 0x00FFFFFF, 255); gfx_rrect_border(cx + 124, cy + FB_Y + 5, w->cw - 134, 22, 6, w->editing ? COL_BLUE : COL_LINE, 255);
    gfx_clip(cx + 128, cy + FB_Y + 5, w->cw - 142, 22);
    gfx_text(&font_ui, cx + 130, cy + FB_Y + 9, w->editing ? w->ed : sheet_text(w->sh, w->cur_c, w->cur_r), COL_INK);
    if (w->editing) { char t[256]; memcpy(t, w->ed, (size_t)w->edcaret); t[w->edcaret] = 0; gfx_fill_rect(cx + 130 + gfx_text_w(&font_ui, t), cy + FB_Y + 9, 1, 14, COL_BLUE); }
    gfx_clip_reset();
    /* headers */
    gfx_fill_rect(cx, cy + HDR_Y, w->cw, HDR_H, COL_SIDEBAR);
    gfx_fill_rect(cx, cy + GRID_Y, RHW, w->ch - GRID_Y - STAT_H, COL_SIDEBAR);
    for (int i = 0; i < vc && w->left_col + i < SH_COLS; i++) {
        int c = w->left_col + i, x = gx + i * CWID;
        if (c >= c1 && c <= c2) gfx_fill_rect(x, cy + HDR_Y, CWID, HDR_H, COL_PILL);
        char t[4]; colname(c, t); gfx_text_c(&font_ub, x + CWID / 2, cy + HDR_Y + 4, t, COL_INK2);
        gfx_fill_rect(x + CWID - 1, cy + HDR_Y, 1, HDR_H, COL_LINE);
    }
    gfx_fill_rect(cx, cy + GRID_Y - 1, w->cw, 1, COL_LINE);
    /* cells */
    gfx_clip(gx, gy, gw, gh);
    for (int j = 0; j < vr + 1 && w->top_row + j < SH_ROWS; j++) {
        int r = w->top_row + j, y = gy + j * RH;
        gfx_fill_rect(gx, y + RH - 1, gw, 1, 0x00E8EAEE);
        for (int i = 0; i < vc && w->left_col + i < SH_COLS; i++) {
            int c = w->left_col + i, x = gx + i * CWID;
            gfx_fill_rect(x + CWID - 1, y, 1, RH, 0x00E8EAEE);
            const sval_t *v = sheet_val(w->sh, c, r);
            if (v->t == SV_EMPTY) continue;
            char t[40]; sheet_fmt(v, t, sizeof t);
            int tw = gfx_text_w(&font_ui, t);
            uint32_t col = v->t == SV_ERR ? COL_RED : COL_INK;
            gfx_clip(x + 1, y, CWID - 2, RH - 1);
            int tx = (v->t == SV_NUM || v->t == SV_BOOL) ? x + CWID - 6 - tw : x + 6;
            if (v->t == SV_ERR || v->t == SV_BOOL) tx = x + (CWID - tw) / 2;
            gfx_text(&font_ui, tx < x + 3 ? x + 3 : tx, y + 4, t, col);
            gfx_clip(gx, gy, gw, gh);
        }
    }
    /* selection */
    {
        int sx = gx + (c1 - w->left_col) * CWID, sy = gy + (r1 - w->top_row) * RH;
        int sw2 = (c2 - c1 + 1) * CWID, sh2 = (r2 - r1 + 1) * RH;
        if (c1 != c2 || r1 != r2) gfx_fill_rect_a(sx, sy, sw2, sh2, COL_BLUE, 28);
        int ax = gx + (w->cur_c - w->left_col) * CWID, ay = gy + (w->cur_r - w->top_row) * RH;
        if (w->editing) {
            int tw = gfx_text_w(&font_ui, w->ed) + 16, bw = tw > CWID ? tw : CWID;
            gfx_fill_rect(ax, ay, bw, RH, 0x00FFFFFF);
            gfx_clip(ax, ay, bw, RH);
            gfx_text(&font_ui, ax + 6, ay + 4, w->ed, COL_INK);
            char t[256]; memcpy(t, w->ed, (size_t)w->edcaret); t[w->edcaret] = 0;
            gfx_fill_rect(ax + 6 + gfx_text_w(&font_ui, t), ay + 4, 1, 14, COL_BLUE);
            gfx_clip(gx, gy, gw, gh);
            gfx_fill_rect(ax, ay, bw, 2, COL_BLUE); gfx_fill_rect(ax, ay + RH - 2, bw, 2, COL_BLUE); gfx_fill_rect(ax, ay, 2, RH, COL_BLUE); gfx_fill_rect(ax + bw - 2, ay, 2, RH, COL_BLUE);
        } else {
            gfx_fill_rect(ax, ay, CWID, 2, COL_BLUE); gfx_fill_rect(ax, ay + RH - 2, CWID, 2, COL_BLUE); gfx_fill_rect(ax, ay, 2, RH, COL_BLUE); gfx_fill_rect(ax + CWID - 2, ay, 2, RH, COL_BLUE);
        }
    }
    gfx_clip_reset();
    /* row headers (drawn after the cells so they stay on top) */
    gfx_clip(cx, gy, RHW, gh);
    gfx_fill_rect(cx, gy, RHW, gh, COL_SIDEBAR);
    for (int j = 0; j < vr + 1 && w->top_row + j < SH_ROWS; j++) {
        int r = w->top_row + j, y = gy + j * RH;
        if (r >= r1 && r <= r2) gfx_fill_rect(cx, y, RHW, RH, COL_PILL);
        char t[12]; ksnprintf(t, sizeof t, "%d", r + 1); gfx_text_c(&font_sm, cx + RHW / 2, y + 5, t, COL_INK2);
        gfx_fill_rect(cx, y + RH - 1, RHW, 1, COL_LINE);
    }
    gfx_fill_rect(cx + RHW - 1, gy, 1, gh, COL_LINE);
    gfx_clip_reset();
    /* scrollbar + status */
    w->sb.x = w->cw - 12; w->sb.y = GRID_Y; w->sb.h = gh; w->sb.total = SH_ROWS; w->sb.view = vr; w->sb.pos = w->top_row;
    { ui_vscroll_t s = w->sb; s.x += cx; s.y += cy; ui_vscroll_draw(&s); }
    draw_stats(w, cx, cy);
    ui_menubar_draw(&w->bar, cx, cy, w->cw);
    if (w->confirm) confirm_draw(w, cx, cy, mx, my);
}

/* ---------- input ---------- */
static void sw_key(window_t *win, int ch) {
    sw_t *w = win->priv;
    if (w->confirm) { if (ch == 10) confirm_do(win, w, 0); else if (ch == 27) confirm_do(win, w, 2); return; }
    w->msg[0] = 0;
    bool shift = kbd_shift_down();
    if (ch & KEY_CTRL) {
        switch (ch & 0xFF) {
        case 's': act(win, w, M_SAVE); return;
        case 'o': act(win, w, M_OPEN); return;
        case 'n': act(win, w, M_NEW); return;
        case 'z': if (!w->editing) act(win, w, M_UNDO); return;
        case 'y': if (!w->editing) act(win, w, M_REDO); return;
        case 'c': if (!w->editing) act(win, w, M_COPY); return;
        case 'x': if (!w->editing) act(win, w, M_CUT); return;
        case 'v': if (!w->editing) act(win, w, M_PASTE); return;
        case 'd': if (!w->editing) act(win, w, M_FILL); return;
        case 'a': w->anc_c = 0; w->anc_r = 0; w->cur_c = imax(0, w->sh->used_cols - 1); w->cur_r = imax(0, w->sh->used_rows - 1); return;
        }
        return;
    }
    if (w->editing) {
        switch (ch) {
        case 10: commit_edit(w, 0, 1); break;
        case 9: commit_edit(w, 1, 0); break;
        case 27: cancel_edit(w); break;
        case KEY_UP: commit_edit(w, 0, -1); break;
        case KEY_DOWN: commit_edit(w, 0, 1); break;
        case KEY_LEFT: if (w->edcaret > 0) w->edcaret--; break;
        case KEY_RIGHT: if (w->edcaret < w->edlen) w->edcaret++; break;
        case KEY_HOME: w->edcaret = 0; break;
        case KEY_END: w->edcaret = w->edlen; break;
        case 8: if (w->edcaret > 0) { memmove(w->ed + w->edcaret - 1, w->ed + w->edcaret, (size_t)(w->edlen - w->edcaret + 1)); w->edcaret--; w->edlen--; } break;
        case KEY_DEL: if (w->edcaret < w->edlen) { memmove(w->ed + w->edcaret, w->ed + w->edcaret + 1, (size_t)(w->edlen - w->edcaret)); w->edlen--; } break;
        default:
            if (ch >= 32 && ch < 127 && w->edlen < (int)sizeof w->ed - 2) {
                memmove(w->ed + w->edcaret + 1, w->ed + w->edcaret, (size_t)(w->edlen - w->edcaret + 1));
                w->ed[w->edcaret++] = (char)ch; w->edlen++;
            }
        }
        return;
    }
    switch (ch) {
    case KEY_UP: move_cursor(w, 0, -1, shift); break;
    case KEY_DOWN: move_cursor(w, 0, 1, shift); break;
    case KEY_LEFT: move_cursor(w, -1, 0, shift); break;
    case KEY_RIGHT: move_cursor(w, 1, 0, shift); break;
    case 9: move_cursor(w, 1, 0, false); break;
    case KEY_PGUP: move_cursor(w, 0, -vis_rows(w), shift); break;
    case KEY_PGDN: move_cursor(w, 0, vis_rows(w), shift); break;
    case KEY_HOME: move_cursor(w, -SH_COLS, 0, shift); break;
    case KEY_END: move_cursor(w, SH_COLS, 0, shift); break;
    case 10: start_edit(w, sheet_text(w->sh, w->cur_c, w->cur_r), true); break;
    case 8: case KEY_DEL: act(win, w, M_CLEAR); break;
    default:
        if (ch >= 32 && ch < 127) { char t[2] = { (char)ch, 0 }; start_edit(w, t, true); }
    }
    set_title(win, w);
}

static void sw_mouse(window_t *win, int lx, int ly, int buttons, int ev) {
    sw_t *w = win->priv;
    if (w->confirm) {
        if (ev == 1 && (buttons & 1)) {
            int bx = (w->cw - CF_W) / 2, by = (w->ch - CF_H) / 2;
            if (ui_hit(bx + 16, by + 84, 100, 30, lx, ly)) confirm_do(win, w, 0);
            else if (ui_hit(bx + 126, by + 84, 130, 30, lx, ly)) confirm_do(win, w, 1);
            else if (ui_hit(bx + 266, by + 84, 98, 30, lx, ly)) confirm_do(win, w, 2);
        }
        return;
    }
    int r = ui_menubar_mouse(&w->bar, lx, ly, buttons, ev);
    if (r >= 0) { act(win, w, r); return; }
    if (r == -2) return;
    w->sb.x = w->cw - 12; w->sb.y = GRID_Y; w->sb.h = w->ch - GRID_Y - STAT_H; w->sb.total = SH_ROWS; w->sb.view = vis_rows(w); w->sb.pos = w->top_row;
    if (ui_vscroll_mouse(&w->sb, lx, ly, buttons, ev)) { w->top_row = w->sb.pos; return; }
    if (ev == 2 || !(buttons & 1)) { w->drag = false; return; }
    int gc = -1, gr = -1;
    bool in_grid = lx >= RHW && lx < w->cw - 12 && ly >= GRID_Y && ly < w->ch - STAT_H;
    if (in_grid) { gc = w->left_col + (lx - RHW) / CWID; gr = w->top_row + (ly - GRID_Y) / RH; if (gc >= SH_COLS) gc = SH_COLS - 1; if (gr >= SH_ROWS) gr = SH_ROWS - 1; }
    if (ev == 1) {
        if (ly >= FB_Y && ly < FB_Y + FB_H) { if (lx >= 124 && !w->editing) start_edit(w, sheet_text(w->sh, w->cur_c, w->cur_r), true); return; }
        if (w->editing) commit_edit(w, 0, 0);
        if (in_grid) {
            bool shift = kbd_shift_down();
            bool dbl = ticks - w->click_t < 40 && w->click_c == gc && w->click_r == gr;
            w->click_t = ticks; w->click_c = gc; w->click_r = gr;
            w->cur_c = gc; w->cur_r = gr;
            if (!shift) { w->anc_c = gc; w->anc_r = gr; }
            w->drag = true; w->drag_mode = 0;
            if (dbl) { start_edit(w, sheet_text(w->sh, gc, gr), true); w->drag = false; }
        } else if (ly >= HDR_Y && ly < GRID_Y && lx >= RHW) {          /* column header */
            int c = imin(SH_COLS - 1, w->left_col + (lx - RHW) / CWID);
            w->anc_c = w->cur_c = c; w->anc_r = 0; w->cur_r = imax(0, w->sh->used_rows - 1);
            w->drag = true; w->drag_mode = 1;
        } else if (lx < RHW && ly >= GRID_Y && ly < w->ch - STAT_H) {   /* row header */
            int rr = imin(SH_ROWS - 1, w->top_row + (ly - GRID_Y) / RH);
            w->anc_r = w->cur_r = rr; w->anc_c = 0; w->cur_c = imax(0, w->sh->used_cols - 1);
            w->drag = true; w->drag_mode = 2;
        }
    } else if (ev == 0 && w->drag) {
        if (w->drag_mode == 0 && in_grid) { w->cur_c = gc; w->cur_r = gr; }
        else if (w->drag_mode == 1 && lx >= RHW) { w->cur_c = imin(SH_COLS - 1, w->left_col + (lx - RHW) / CWID); }
        else if (w->drag_mode == 2 && ly >= GRID_Y) { w->cur_r = imin(SH_ROWS - 1, w->top_row + (ly - GRID_Y) / RH); }
        if (w->drag_mode == 0 && ly >= w->ch - STAT_H) { /* keep dragging below the grid: scroll */ w->top_row = imin(SH_ROWS - vis_rows(w), w->top_row + 1); }
    }
}
static void sw_wheel(window_t *win, int dz) {
    sw_t *w = win->priv;
    if (kbd_shift_down()) w->left_col = imax(0, imin(SH_COLS - 1, w->left_col + dz));
    else w->top_row = imax(0, imin(SH_ROWS - vis_rows(w), w->top_row + dz * 3));
}
static void sw_resize(window_t *win, int cw, int ch) { sw_t *w = win->priv; w->cw = cw; w->ch = ch; ensure_visible(w); }
static void sw_destroy(window_t *win) {
    sw_t *w = win->priv;
    snaps_free(w->und, &w->nund); snaps_free(w->red, &w->nred);
    kfree(w->cp_txt); sheet_free(w->sh);
}

window_t *app_sheets(int x, int y) {
    window_t *win = kzalloc(sizeof *win);
    sw_t *w = kzalloc(sizeof *w);
    if (!win || !w) { kfree(win); kfree(w); return NULL; }
    w->sh = sheet_new();
    if (!w->sh) { kfree(win); kfree(w); return NULL; }
    w->dir = fs_root(); w->bar.menus = menus; w->bar.nmenus = 2; w->bar.open = -1; w->bar.hot = -1;
    win->x = x; win->y = y; win->w = 900; win->h = 540 + TITLE_H;
    w->cw = win->w - 2; w->ch = win->h - TITLE_H - 1;
    win->draw = sw_draw; win->key = sw_key; win->mouse = sw_mouse; win->wheel = sw_wheel; win->destroy = sw_destroy; win->resize = sw_resize; win->can_close = sw_can_close;
    win->minw = 560; win->minh = 360; win->want_hover = true; win->priv = w;
    set_title(win, w);
    return win;
}
