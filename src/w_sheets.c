#include "kernel.h"
#include "ui.h"
#include "sheet.h"

/* Friday Sheets: spreadsheet app (grid, formulas, undo, CSV + native files). Engine in sheet.c. */

enum { M_NEW = 1, M_OPEN, M_SAVE, M_SAVEAS, M_EXPCSV, M_UNDO, M_REDO, M_CUT, M_COPY, M_PASTE, M_CLEAR, M_FILL, M_SUM, M_AI, M_CH_COL, M_CH_LINE, M_CH_PIE, M_CH_OFF,
       M_SORTA, M_SORTD, M_FLT_EQ, M_FLT_HAS, M_FLT_NB, M_FLT_OFF,
       M_CF_GT, M_CF_LT, M_CF_EQ, M_CF_HAS, M_CF_BLANK, M_CF_SCALE, M_CF_CLEAR,
       M_BOLD, M_AL_AUTO, M_AL_L, M_AL_C, M_AL_R, M_NF0, M_NF1, M_NF2, M_NF3, M_NF4, M_NF5, M_COLWIDE, M_COLNARROW,
       M_TC0, M_TC1, M_TC2, M_TC3, M_TC4, M_TC5, M_TC6, M_TC7, M_FL0, M_FL1, M_FL2, M_FL3, M_FL4, M_FL5, M_FL6, M_FL7 };
static const ui_menuitem_t file_items[] = { { "New", M_NEW, "" }, { "Open...", M_OPEN, "Ctrl+O" }, { "Save", M_SAVE, "Ctrl+S" }, { "Save As...", M_SAVEAS, "" }, { NULL, 0, NULL }, { "Export as CSV...", M_EXPCSV, "" } };
static const ui_menuitem_t edit_items[] = { { "Undo", M_UNDO, "Ctrl+Z" }, { "Redo", M_REDO, "Ctrl+Y" }, { NULL, 0, NULL }, { "Cut", M_CUT, "Ctrl+X" }, { "Copy", M_COPY, "Ctrl+C" }, { "Paste", M_PASTE, "Ctrl+V" }, { "Clear cells", M_CLEAR, "Del" }, { NULL, 0, NULL }, { "Fill down", M_FILL, "Ctrl+D" }, { "AutoSum below", M_SUM, "" }, { "Ask Friday AI", M_AI, "Ctrl+J" } };
static const ui_menuitem_t chart_items[] = { { "Column chart", M_CH_COL, "" }, { "Line chart", M_CH_LINE, "" }, { "Pie chart", M_CH_PIE, "" }, { NULL, 0, NULL }, { "Remove chart", M_CH_OFF, "" } };
static const ui_menuitem_t format_items[] = {
    { "Bold", M_BOLD, "Ctrl+B" }, { NULL, 0, NULL },
    { "Align: automatic", M_AL_AUTO, "" }, { "Align: left", M_AL_L, "" }, { "Align: centre", M_AL_C, "" }, { "Align: right", M_AL_R, "" }, { NULL, 0, NULL },
    { "Number: general", M_NF0, "" }, { "Number: 0", M_NF1, "" }, { "Number: 0.00", M_NF2, "" }, { "Number: percent", M_NF3, "" }, { "Number: currency $", M_NF4, "" }, { "Number: thousands", M_NF5, "" }, { NULL, 0, NULL },
    { "Column wider", M_COLWIDE, "" }, { "Column narrower", M_COLNARROW, "" } };
static const ui_menuitem_t colour_items[] = {
    { "Text: default", M_TC0, "" }, { "Text: red", M_TC1, "" }, { "Text: orange", M_TC2, "" }, { "Text: green", M_TC3, "" }, { "Text: blue", M_TC4, "" }, { "Text: purple", M_TC5, "" }, { "Text: gray", M_TC6, "" }, { "Text: white", M_TC7, "" }, { NULL, 0, NULL },
    { "Fill: none", M_FL0, "" }, { "Fill: yellow", M_FL1, "" }, { "Fill: green", M_FL2, "" }, { "Fill: blue", M_FL3, "" }, { "Fill: pink", M_FL4, "" }, { "Fill: orange", M_FL5, "" }, { "Fill: gray", M_FL6, "" }, { "Fill: dark", M_FL7, "" } };
static const ui_menuitem_t data_items[] = { { "Sort A to Z (by active column)", M_SORTA, "" }, { "Sort Z to A (by active column)", M_SORTD, "" }, { "Filter: rows equal to active cell", M_FLT_EQ, "" }, { "Filter: rows containing active cell", M_FLT_HAS, "" }, { "Filter: hide blank rows (active column)", M_FLT_NB, "" }, { "Show all rows", M_FLT_OFF, "" } };
static const ui_menuitem_t rules_items[] = { { "Highlight: greater than active cell", M_CF_GT, "" }, { "Highlight: less than active cell", M_CF_LT, "" }, { "Highlight: equal to active cell", M_CF_EQ, "" }, { "Highlight: containing active cell text", M_CF_HAS, "" }, { "Highlight: blank cells", M_CF_BLANK, "" }, { "Colour scale (red-yellow-green)", M_CF_SCALE, "" }, { NULL, 0, NULL }, { "Clear all highlight rules", M_CF_CLEAR, "" } };
static const ui_menu_t menus[] = { { "File", file_items, 6 }, { "Edit", edit_items, 10 }, { "Format", format_items, 16 }, { "Colour", colour_items, 17 }, { "Data", data_items, 6 }, { "Rules", rules_items, 8 }, { "Chart", chart_items, 5 } };

#define FB_Y   UI_MENU_H
#define FB_H   32
#define HDR_Y  (FB_Y + FB_H)
#define HDR_H  22
#define GRID_Y (HDR_Y + HDR_H)
#define RH     22
#define RHW    46
#define STAT_H 24
#define UNDO_MAX 30

#define CH_MAXS 8
#define CH_MAXC 24
typedef struct { int nser, ncat; bool named, labeled; char sname[CH_MAXS][14]; char cat[CH_MAXC][14]; int64_t v[CH_MAXS][CH_MAXC]; } cd_t;
typedef struct { uint8_t *b; int n; } snap_t;
typedef struct {
    sheet_t *sh;
    uint32_t dir; char name[48];
    ui_menubar_t bar; ui_vscroll_t sb;
    int cw, ch, top_row, left_col;
    int cur_c, cur_r, anc_c, anc_r;
    bool editing; char ed[256]; int edlen, edcaret;
    bool drag; int drag_mode, rs_col;                              /* 0 cells, 1 columns, 2 rows */
    char msg[40];
    bool ai_wait; int ai_c, ai_r;                          /* Ctrl+J: the active cell's text is asked, the answer goes into the cell below */
    int confirm, after;
    snap_t und[UNDO_MAX]; int nund; snap_t red[UNDO_MAX]; int nred;
    char *cp_txt; int cp_c, cp_r;                          /* last text we put on the clipboard + its origin (lets paste adjust formulas) */
    uint64_t click_t; int click_c, click_r;
    uint32_t st_gen; int st_rect[4]; int st_n; int64_t st_sum;
    cd_t cd;
    uint16_t vm[SH_ROWS]; int nvis; bool flt;                 /* filter: visible rows in order */
    int tab_col;                                           /* column where a Tab-run started (Enter returns there), -1 = none */
} sw_t;

static int imin(int a, int b) { return a < b ? a : b; }
static int imax(int a, int b) { return a > b ? a : b; }
static int vis_rows(const sw_t *w) { int v = (w->ch - GRID_Y - STAT_H) / RH; return v < 1 ? 1 : v; }
static int nrows(const sw_t *w) { return w->flt ? w->nvis : SH_ROWS; }
static int rowat(const sw_t *w, int vi) { return w->flt ? (vi < w->nvis ? w->vm[vi] : SH_ROWS) : vi; }
static int visidx(const sw_t *w, int r) {                          /* index of row r in the visible list (nearest visible row at or after it) */
    if (!w->flt) return r;
    for (int i = 0; i < w->nvis; i++) if (w->vm[i] >= r) return i;
    return w->nvis > 0 ? w->nvis - 1 : 0;
}
static int panel_w(const sw_t *w) { if (!w->sh->chart_type) return 0; int p = w->cw * 4 / 10; if (p < 280) p = 280; if (p > 460) p = 460; return w->cw - p < 300 ? 0 : p; }
static int gridw(const sw_t *w) { return w->cw - RHW - 12 - panel_w(w); }
static int cwd_(const sw_t *w, int c) { int v = w->sh->colw[c]; return v ? v : SH_DEFW; }
static int col_off(const sw_t *w, int c) {                      /* x of column c relative to the grid's left edge (negative if scrolled past) */
    int o = 0;
    if (c >= w->left_col) { for (int k = w->left_col; k < c; k++) o += cwd_(w, k); }
    else { for (int k = c; k < w->left_col; k++) o -= cwd_(w, k); }
    return o;
}
static int col_at(const sw_t *w, int gx) {                       /* column under grid-relative x */
    int c = w->left_col, x = 0;
    while (c < SH_COLS - 1) { int cw = cwd_(w, c); if (gx < x + cw) return c; x += cw; c++; }
    return SH_COLS - 1;
}
static void sel_rect(const sw_t *w, int *c1, int *r1, int *c2, int *r2) {
    *c1 = imin(w->cur_c, w->anc_c); *c2 = imax(w->cur_c, w->anc_c);
    *r1 = imin(w->cur_r, w->anc_r); *r2 = imax(w->cur_r, w->anc_r);
}
static void ensure_visible(sw_t *w) {
    int cv = visidx(w, w->cur_r);
    if (cv < w->top_row) w->top_row = cv;
    if (cv >= w->top_row + vis_rows(w)) w->top_row = cv - vis_rows(w) + 1;
    if (w->cur_c < w->left_col) w->left_col = w->cur_c;
    while (w->left_col < w->cur_c && col_off(w, w->cur_c) + cwd_(w, w->cur_c) > gridw(w)) w->left_col++;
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
    if (w->flt && dr) { int vi = imax(0, imin(nrows(w) - 1, visidx(w, w->cur_r) + dr)); w->cur_r = rowat(w, vi); }
    else w->cur_r = imax(0, imin(SH_ROWS - 1, w->cur_r + dr));
    if (!extend) { w->anc_c = w->cur_c; w->anc_r = w->cur_r; }
    ensure_visible(w);
}
static void commit_edit(sw_t *w, int dc, int dr) {
    if (!w->editing) return;
    w->editing = false;
    if (kstrcmp(w->ed, sheet_text(w->sh, w->cur_c, w->cur_r))) { undo_push(w); sheet_set(w->sh, w->cur_c, w->cur_r, w->ed); }
    if (dc == 1 && dr == 0) { if (w->tab_col < 0) w->tab_col = w->cur_c; }
    move_cursor(w, dc, dr, false);
    if (dr == 1 && dc == 0 && w->tab_col >= 0) { w->cur_c = w->anc_c = w->tab_col; ensure_visible(w); }
    if (!(dc == 1 && dr == 0)) w->tab_col = -1;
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
#define A_ (int)'A'
static void flt_off(sw_t *w) { if (w->flt) { w->flt = false; w->top_row = imin(w->top_row, SH_ROWS - 1); } }
static bool ci_has(const char *h, const char *n, bool whole) {
    int hl = (int)kstrlen(h), nl = (int)kstrlen(n);
    if (whole) return hl == nl && ci_has(h, n, false);
    for (int i = 0; i + nl <= hl; i++) { int k = 0; while (k < nl) { char a = h[i + k], b = n[k]; if (a >= 'A' && a <= 'Z') a = (char)(a + 32); if (b >= 'A' && b <= 'Z') b = (char)(b + 32); if (a != b) break; k++; } if (k == nl) return true; }
    return false;
}
static void do_filter(sw_t *w, int id) {                           /* row 1 (the header) always stays; rows past the data stay so you can keep typing */
    if (id == M_FLT_OFF) { flt_off(w); w->top_row = 0; ensure_visible(w); kstrcpy_n(w->msg, "all rows shown", sizeof w->msg); return; }
    int col = w->cur_c; char key[96]; sheet_display(w->sh, w->cur_c, w->cur_r, key, sizeof key);
    if (id != M_FLT_NB && !key[0]) { kstrcpy_n(w->msg, "active cell is empty", sizeof w->msg); return; }
    int n = 0, hidden = 0, used = w->sh->used_rows;
    for (int r = 0; r < SH_ROWS; r++) {
        bool keep = true;
        if (r > 0 && r < used) {
            char t[96]; sheet_display(w->sh, col, r, t, sizeof t);
            keep = id == M_FLT_EQ ? ci_has(t, key, true) : id == M_FLT_HAS ? ci_has(t, key, false) : t[0] != 0;
        }
        if (keep) w->vm[n++] = (uint16_t)r; else hidden++;
    }
    if (hidden == 0) { flt_off(w); kstrcpy_n(w->msg, "nothing to hide", sizeof w->msg); return; }
    w->nvis = n; w->flt = true; w->top_row = 0;
    if (w->cur_r > 0 && w->cur_r < used && visidx(w, w->cur_r) >= n) w->cur_r = 0;
    w->anc_r = w->cur_r = rowat(w, visidx(w, w->cur_r)); w->anc_c = w->cur_c;
    ensure_visible(w);
    ksnprintf(w->msg, sizeof w->msg, "filter: %d rows hidden", hidden);
}
static void do_sort(sw_t *w, bool desc) {
    flt_off(w);
    int c1, r1, c2, r2; sel_rect(w, &c1, &r1, &c2, &r2);
    if (c1 == c2 && r1 == r2) { c1 = 0; r1 = 0; c2 = imax(0, w->sh->used_cols - 1); r2 = imax(0, w->sh->used_rows - 1); }     /* single cell: the whole data area */
    int key = w->cur_c < c1 ? c1 : w->cur_c > c2 ? c2 : w->cur_c;
    bool hdr = false, alltext = true, anynum = false;                                   /* header row: all text above at least one number */
    for (int c = c1; c <= c2; c++) { const sval_t *v = sheet_val(w->sh, c, r1); if (v->t != SV_TEXT && v->t != SV_EMPTY) alltext = false; }
    if (r1 < r2) for (int c = c1; c <= c2; c++) if (sheet_val(w->sh, c, r1 + 1)->t == SV_NUM) anynum = true;
    if (alltext && anynum) { hdr = true; r1++; }
    if (r1 >= r2) { kstrcpy_n(w->msg, "nothing to sort", sizeof w->msg); return; }
    undo_push(w);
    if (!sheet_sort(w->sh, c1, r1, c2, r2, key, desc)) { kstrcpy_n(w->msg, "sort failed", sizeof w->msg); return; }
    char nm[2] = { (char)(A_ + key), 0 };
    ksnprintf(w->msg, sizeof w->msg, "sorted by %s%s", nm, hdr ? " (header kept)" : "");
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
    w->name[0] = 0; w->cur_c = w->cur_r = w->anc_c = w->anc_r = 0; w->top_row = w->left_col = 0; w->flt = false; w->editing = false; w->msg[0] = 0;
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
    w->cur_c = w->cur_r = w->anc_c = w->anc_r = 0; w->top_row = w->left_col = 0; w->flt = false; w->editing = false; w->msg[0] = 0;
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
static void apply_fmt(sw_t *w, int kind, int val) {            /* kind 0 bold toggle, 1 align, 2 text colour, 3 fill, 4 number format */
    int c1, r1, c2, r2; sel_rect(w, &c1, &r1, &c2, &r2);
    if ((long)(c2 - c1 + 1) * (r2 - r1 + 1) > 20000) return;
    undo_push(w);
    bool setb = kind != 0 || !(sheet_getfmt(w->sh, c1, r1) & SF_BOLD);
    for (int r = r1; r <= r2; r++) for (int c = c1; c <= c2; c++) {
        uint16_t f = sheet_getfmt(w->sh, c, r);
        int b = (f & SF_BOLD) != 0, it = (f & SF_ITALIC) != 0, al = SF_ALIGN(f), tc = SF_TCOL(f), fl = SF_FILL(f), nf = SF_NUM(f);
        if (kind == 0) b = setb; else if (kind == 1) al = val; else if (kind == 2) tc = val; else if (kind == 3) fl = val; else nf = val;
        sheet_setfmt(w->sh, c, r, SF_MK(b, it, al, tc, fl, nf));
    }
    w->sh->modified = true;
}
/* conditional formatting: the rule compares against the ACTIVE cell; it covers the selection, or the whole column when only one cell is selected */
static void add_rule(sw_t *w, int id) {
    if (id == M_CF_CLEAR) { undo_push(w); sheet_cf_clear(w->sh); w->sh->modified = true; kstrcpy_n(w->msg, "highlight rules cleared", sizeof w->msg); return; }
    int c1, r1, c2, r2; sel_rect(w, &c1, &r1, &c2, &r2);
    if (c1 == c2 && r1 == r2) { r1 = 0; r2 = SH_ROWS - 1; }
    scf_t r; memset(&r, 0, sizeof r);
    r.c1 = (uint16_t)c1; r.r1 = (uint16_t)r1; r.c2 = (uint16_t)c2; r.r2 = (uint16_t)r2;
    const sval_t *v = sheet_val(w->sh, w->cur_c, w->cur_r);
    if (id == M_CF_GT || id == M_CF_LT) {
        if (v->t != SV_NUM) { kstrcpy_n(w->msg, "active cell must hold a number", sizeof w->msg); return; }
        r.op = id == M_CF_GT ? CF_GT : CF_LT; r.fill = id == M_CF_GT ? 4 : 3; r.a = v->n;
    } else if (id == M_CF_EQ) {
        if (v->t == SV_EMPTY) { kstrcpy_n(w->msg, "active cell is empty", sizeof w->msg); return; }
        r.op = CF_EQ; r.fill = 1;
        if (v->t == SV_NUM) r.a = v->n; else kstrcpy_n(r.s, sheet_text(w->sh, w->cur_c, w->cur_r), sizeof r.s);
    } else if (id == M_CF_HAS) {
        const char *t = sheet_text(w->sh, w->cur_c, w->cur_r);
        if (!*t) { kstrcpy_n(w->msg, "active cell is empty", sizeof w->msg); return; }
        r.op = CF_HAS; r.fill = 2; kstrcpy_n(r.s, t, sizeof r.s);
    } else if (id == M_CF_BLANK) {
        r.op = CF_BLANK; r.fill = 6;
        r.r2 = (uint16_t)imin(r.r2, imax(w->sh->used_rows, 1) - 1);       /* only up to the last used row, not 500 */
    } else {
        int64_t lo = 0, hi = 0; bool any = false;
        for (int rr = r1; rr <= r2 && rr < SH_ROWS; rr++) for (int cc = c1; cc <= c2; cc++) {
            const sval_t *x = sheet_val(w->sh, cc, rr);
            if (x->t != SV_NUM) continue;
            if (!any) { lo = hi = x->n; any = true; } else { if (x->n < lo) lo = x->n; if (x->n > hi) hi = x->n; }
        }
        if (!any) { kstrcpy_n(w->msg, "no numbers in range", sizeof w->msg); return; }
        r.op = CF_SCALE; r.a = lo; r.b = hi;
    }
    undo_push(w); sheet_cf_add(w->sh, &r); w->sh->modified = true;
    kstrcpy_n(w->msg, "rule added (Rules > Clear to remove)", sizeof w->msg);
}
static void col_resize(sw_t *w, int delta) {
    int c1, r1, c2, r2; sel_rect(w, &c1, &r1, &c2, &r2);
    undo_push(w);
    for (int c = c1; c <= c2; c++) { int nw = cwd_(w, c) + delta; w->sh->colw[c] = (uint16_t)(nw < 30 ? 30 : nw > 400 ? 400 : nw); }
    w->sh->modified = true;
}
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
    case M_AI: {
        const char *t = sheet_text(w->sh, w->cur_c, w->cur_r);
        if (w->ai_wait) { kstrcpy_n(w->msg, "AI is busy...", sizeof w->msg); break; }
        if (!t[0] || t[0] == '=') { kstrcpy_n(w->msg, "type a question in a cell first", sizeof w->msg); break; }
        if (w->cur_r + 1 >= SH_ROWS) break;
        static char prompt[600];
        ksnprintf(prompt, sizeof prompt, "The user is in a spreadsheet and typed the question or text below into a cell. Reply with ONE short line of plain text (under 120 characters, no markdown, no quotes) that fits in a cell.\n---\n%s", t);
        for (char *c = prompt; *c; c++) if ((unsigned char)*c >= 127) *c = '?';
        if (ai_async_start(w, prompt)) { w->ai_wait = true; w->ai_c = w->cur_c; w->ai_r = w->cur_r + 1; kstrcpy_n(w->msg, "asking Friday AI...", sizeof w->msg); }
        else kstrcpy_n(w->msg, "AI busy / not set up", sizeof w->msg);
        break;
    }
    case M_SORTA: case M_SORTD: if (w->editing) commit_edit(w, 0, 0); do_sort(w, id == M_SORTD); break;
    case M_CF_GT: case M_CF_LT: case M_CF_EQ: case M_CF_HAS: case M_CF_BLANK: case M_CF_SCALE: case M_CF_CLEAR: add_rule(w, id); break;
    case M_FLT_EQ: case M_FLT_HAS: case M_FLT_NB: case M_FLT_OFF: do_filter(w, id); break;
    case M_SUM: autosum(w); break;
    case M_CH_COL: case M_CH_LINE: case M_CH_PIE: {
        int c1, r1, c2, r2; sel_rect(w, &c1, &r1, &c2, &r2);
        if (c1 == c2 && r1 == r2) { c1 = 0; r1 = 0; c2 = imax(0, w->sh->used_cols - 1); r2 = imax(0, w->sh->used_rows - 1); }
        undo_push(w);
        w->sh->chart_type = id == M_CH_COL ? 1 : id == M_CH_LINE ? 2 : 3;
        w->sh->chart_rng[0] = c1; w->sh->chart_rng[1] = r1; w->sh->chart_rng[2] = c2; w->sh->chart_rng[3] = r2;
        w->sh->modified = true;
        break;
    }
    case M_BOLD: apply_fmt(w, 0, 0); break;
    case M_AL_AUTO: case M_AL_L: case M_AL_C: case M_AL_R: apply_fmt(w, 1, id - M_AL_AUTO); break;
    case M_NF0: case M_NF1: case M_NF2: case M_NF3: case M_NF4: case M_NF5: apply_fmt(w, 4, id - M_NF0); break;
    case M_COLWIDE: col_resize(w, 20); break;
    case M_COLNARROW: col_resize(w, -20); break;
    case M_TC0: case M_TC1: case M_TC2: case M_TC3: case M_TC4: case M_TC5: case M_TC6: case M_TC7: apply_fmt(w, 2, id - M_TC0); break;
    case M_FL0: case M_FL1: case M_FL2: case M_FL3: case M_FL4: case M_FL5: case M_FL6: case M_FL7: apply_fmt(w, 3, id - M_FL0); break;
    case M_CH_OFF: if (w->sh->chart_type) { undo_push(w); w->sh->chart_type = 0; w->sh->modified = true; } break;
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
static bool sw_poll(window_t *win) {
    sw_t *w = win->priv;
    if (!w->ai_wait) return false;
    static char out[5200];                                              /* >= ai.c AI_REPLY */
    int r = ai_async_poll(w, out, (int)sizeof out);
    if (r == 0) return false;
    w->ai_wait = false;
    if (r == 2) { kstrcpy_n(w->msg, "AI request lost", sizeof w->msg); return true; }
    if (r < 0) { kstrcpy_n(w->msg, "AI error (see Friday AI app)", sizeof w->msg); notify("Friday AI", out); return true; }
    char cell[200]; int n = 0;
    if (out[0] == '=' || out[0] == '+' || out[0] == '-' || out[0] == '@') cell[n++] = '\'';      /* never let an answer become a formula */
    for (const char *p = out; *p && *p != '\n' && n < (int)sizeof cell - 1; p++) cell[n++] = *p;
    cell[n] = 0;
    undo_push(w);
    sheet_set(w->sh, w->ai_c, w->ai_r, cell);
    kstrcpy_n(w->msg, "AI answer in the cell below", sizeof w->msg);
    return true;
}
static bool sw_can_close(window_t *win) { sw_t *w = win->priv; if (w->sh->modified) { w->confirm = 1; return false; } return true; }

/* ---------- drawing ---------- */
static void colname(int c, char *o) { o[0] = (char)('A' + c); o[1] = 0; }

/* ---------------- charts ---------------- */
static const uint32_t CH_COL[8] = { 0x000A84FF, 0x0034C759, 0x00FF9F0A, 0x00A855F7, 0x00FF453A, 0x0064D2FF, 0x005E5CE6, 0x00FFD60A };
static const int16_t SIN90[91] = { 0, 17, 35, 52, 70, 87, 105, 122, 139, 156, 174, 191, 208, 225, 242, 259, 276, 292, 309, 326, 342, 358, 375, 391, 407, 423, 438, 454, 469, 485, 500, 515, 530, 545, 559, 574, 588, 602, 616, 629, 643, 656, 669, 682, 695, 707, 719, 731, 743, 755, 766, 777, 788, 799, 809, 819, 829, 839, 848, 857, 866, 875, 883, 891, 899, 906, 914, 921, 927, 934, 940, 946, 951, 956, 961, 966, 970, 974, 978, 982, 985, 988, 990, 993, 995, 996, 998, 999, 999, 1000, 1000 };
static int sin_d(int d) { d %= 360; if (d < 0) d += 360; if (d <= 90) return SIN90[d]; if (d <= 180) return SIN90[180 - d]; if (d <= 270) return -SIN90[d - 180]; return -SIN90[360 - d]; }
static int cos_d(int d) { return sin_d(d + 90); }

static void chart_collect(const sheet_t *s, cd_t *o) {
    memset(o, 0, sizeof *o);
    int c1 = s->chart_rng[0], r1 = s->chart_rng[1], c2 = s->chart_rng[2], r2 = s->chart_rng[3];
    if (c2 < c1 || r2 < r1) return;
    bool head = false;
    for (int c = c1 + (c2 > c1 ? 1 : 0); c <= c2; c++) if (sheet_val(s, c, r1)->t == SV_TEXT) head = true;
    int d0 = r1 + (head ? 1 : 0);
    bool lab = false;
    if (c2 > c1) for (int r = d0; r <= r2; r++) if (sheet_val(s, c1, r)->t == SV_TEXT) lab = true;
    int sc = c1 + (lab ? 1 : 0);
    o->named = head; o->labeled = lab;
    for (int c = sc; c <= c2 && o->nser < CH_MAXS; c++) {
        int k = o->nser++;
        if (head) sheet_display(s, c, r1, o->sname[k], sizeof o->sname[k]); else ksnprintf(o->sname[k], sizeof o->sname[k], "%c", 'A' + c);
        int n = 0;
        for (int r = d0; r <= r2 && n < CH_MAXC; r++, n++) { const sval_t *v = sheet_val(s, c, r); o->v[k][n] = v->t == SV_NUM ? v->n : 0; }
        if (n > o->ncat) o->ncat = n;
    }
    for (int i = 0; i < o->ncat; i++) { if (lab) sheet_display(s, c1, d0 + i, o->cat[i], sizeof o->cat[i]); else ksnprintf(o->cat[i], sizeof o->cat[i], "%d", i + 1); }
}
static int64_t nice_step(int64_t range) {                 /* 1/2/5 x 10^k, giving 3-5 ticks */
    int64_t want = range / 4; if (want < 1) want = 1;
    for (int64_t p = 1; p < (1LL << 60) / 10; p *= 10) { if (p >= want) return p; if (2 * p >= want) return 2 * p; if (5 * p >= want) return 5 * p; }
    return want;
}
static int pseudo_angle(int dx, int dy) {                 /* monotone in the true angle (clockwise from 12 o'clock), 0..3999 */
    int ax = dx < 0 ? -dx : dx, ay = dy < 0 ? -dy : dy, sum = ax + ay;
    if (!sum) return 0;
    if (dx >= 0 && dy < 0) return ax * 1000 / sum;
    if (dx >= 0) return 1000 + ay * 1000 / sum;
    if (dy >= 0) return 2000 + ax * 1000 / sum;
    return 3000 + ay * 1000 / sum;
}
static void draw_chart(const cd_t *d, int type, int x, int y, int w, int h) {
    gfx_fill_rect(x, y, w, h, 0x00FFFFFF);
    char ttl[48]; ksnprintf(ttl, sizeof ttl, "%s", type == 1 ? "Column chart" : type == 2 ? "Line chart" : "Pie chart");
    gfx_text(&font_ub, x + 14, y + 10, ttl, COL_INK);
    if (!d->nser || !d->ncat) { gfx_text(&font_ui, x + 14, y + 40, "Select cells with numbers, then Chart menu.", COL_INK2); return; }
    int legend_n = type == 3 ? d->ncat : d->nser;
    int lw = 0; for (int i = 0; i < legend_n; i++) { int tw = gfx_text_w(&font_sm, type == 3 ? d->cat[i] : d->sname[i]) + 24; if (tw > lw) lw = tw; }
    /* legend: one row per entry under the title, wrapped left to right */
    int lx = x + 14, ly = y + 34;
    for (int i = 0; i < legend_n; i++) {
        const char *nm = type == 3 ? d->cat[i] : d->sname[i];
        int tw = gfx_text_w(&font_sm, nm) + 24;
        if (lx + tw > x + w - 10) { lx = x + 14; ly += 18; }
        gfx_fill_rect(lx, ly + 3, 10, 10, CH_COL[i % 8]);
        gfx_text(&font_sm, lx + 15, ly, nm, COL_INK2);
        lx += tw + 6;
    }
    int top = ly + 26;
    if (type == 3) {
        int64_t tot = 0; for (int i = 0; i < d->ncat; i++) if (d->v[0][i] > 0) tot += d->v[0][i] / 1000;
        int rad = (w < h - (top - y) ? w : h - (top - y)) / 2 - 16;
        if (tot <= 0 || rad < 10) { gfx_text(&font_ui, x + 14, top, "Nothing to draw (first column must be positive).", COL_INK2); return; }
        int cx = x + w / 2, cy = top + rad + 8;
        int bnd[CH_MAXC + 1]; int64_t acc = 0; bnd[0] = 0;
        for (int i = 0; i < d->ncat; i++) {
            if (d->v[0][i] > 0) acc += d->v[0][i] / 1000;
            int deg = (int)(acc * 360 / tot);                  /* boundary angle, clockwise from 12 o'clock */
            int bx = sin_d(deg), by = -cos_d(deg);
            bnd[i + 1] = deg >= 360 ? 4000 : pseudo_angle(bx, by);
        }
        for (int row = -rad; row <= rad; row++) {
            int half = 0; while ((half + 1) * (half + 1) + row * row <= rad * rad) half++;
            int run_start = -half, run_col = -1;
            for (int col = -half; col <= half + 1; col++) {
                int sl = -1;
                if (col <= half) { int pa = pseudo_angle(col, row); for (int i = 0; i < d->ncat; i++) if (d->v[0][i] > 0 && pa >= bnd[i] && pa < bnd[i + 1]) { sl = i; break; } if (sl < 0 && d->ncat) sl = d->ncat - 1; }
                if (sl != run_col) { if (run_col >= 0 && col > run_start) gfx_fill_rect(cx + run_start, cy + row, col - run_start, 1, CH_COL[run_col % 8]); run_start = col; run_col = sl; }
            }
        }
        return;
    }
    int x0 = x + 52, x1 = x + w - 14, y0 = top, y1 = y + h - 26;
    if (x1 - x0 < 40 || y1 - y0 < 40) return;
    int64_t vmin = 0, vmax = 0;
    for (int k = 0; k < d->nser; k++) for (int i = 0; i < d->ncat; i++) { if (d->v[k][i] < vmin) vmin = d->v[k][i]; if (d->v[k][i] > vmax) vmax = d->v[k][i]; }
    if (vmax == vmin) vmax = vmin + SH_S;
    int64_t step = nice_step(vmax - vmin);
    int64_t tmin = (vmin >= 0 ? 0 : -((-vmin + step - 1) / step) * step), tmax = ((vmax + step - 1) / step) * step;
    if (tmax == tmin) tmax = tmin + step;
    int64_t span = (tmax - tmin) / 1000; if (span < 1) span = 1;
    #define YPOS(v) (y1 - (int)(((v) - tmin) / 1000 * (y1 - y0) / span))
    for (int64_t t = tmin; t <= tmax; t += step) {
        int yy = YPOS(t);
        gfx_fill_rect(x0, yy, x1 - x0, 1, t == 0 ? COL_INK2 : 0x00E8EAEE);
        char lb[24]; sval_t sv = { SV_NUM, t, "" }; sheet_fmt(&sv, lb, sizeof lb);
        gfx_text(&font_sm, x0 - 6 - gfx_text_w(&font_sm, lb), yy - 7, lb, COL_INK2);
    }
    int cwid = (x1 - x0) / d->ncat; if (cwid < 1) cwid = 1;
    int zero = YPOS(0);
    for (int i = 0; i < d->ncat; i++) {
        int cxm = x0 + i * cwid + cwid / 2;
        int skip = (gfx_text_w(&font_sm, d->cat[i]) > cwid && (i % 2)) ? 1 : 0;
        if (!skip || d->ncat < 8) { gfx_clip(x0 + i * cwid, y1 + 4, cwid, 16); gfx_text(&font_sm, cxm - gfx_text_w(&font_sm, d->cat[i]) / 2 < x0 + i * cwid ? x0 + i * cwid : cxm - gfx_text_w(&font_sm, d->cat[i]) / 2, y1 + 6, d->cat[i], COL_INK2); gfx_clip_reset(); }
    }
    if (type == 1) {
        int bw = (cwid * 7 / 10) / d->nser; if (bw < 2) bw = 2;
        for (int i = 0; i < d->ncat; i++) for (int k = 0; k < d->nser; k++) {
            int bx = x0 + i * cwid + (cwid - bw * d->nser) / 2 + k * bw, yy = YPOS(d->v[k][i]);
            int top2 = yy < zero ? yy : zero, hh = (yy < zero ? zero - yy : yy - zero); if (hh < 1 && d->v[k][i]) hh = 1;
            gfx_fill_rect(bx, top2, bw - 1, hh, CH_COL[k % 8]);
        }
    } else {
        for (int k = 0; k < d->nser; k++) {
            int px = 0, py = 0;
            for (int i = 0; i < d->ncat; i++) {
                int cxm = x0 + i * cwid + cwid / 2, yy = YPOS(d->v[k][i]);
                if (i) gfx_line(px, py, cxm, yy, CH_COL[k % 8], 2);
                gfx_fill_rect(cxm - 3, yy - 3, 7, 7, CH_COL[k % 8]);
                px = cxm; py = yy;
            }
        }
    }
    #undef YPOS
}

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
        sval_t av = { SV_NUM, w->st_n ? (w->st_sum + (w->st_sum >= 0 ? w->st_n / 2 : -(w->st_n / 2))) / w->st_n : 0, "" }; sheet_fmt(&av, b, sizeof b);
        ksnprintf(t, sizeof t, "Sum: %s    Average: %s    Count: %d", a, b, w->st_n);
        gfx_text(&font_sm, cx + w->cw - 12 - gfx_text_w(&font_sm, t) - 10, sy + 6, t, COL_INK2);
    }
}
static void sw_draw(window_t *win, int cx, int cy) {
    sw_t *w = win->priv;
    int mx = mouse.x - cx, my = mouse.y - cy;
    gfx_fill_rect(cx, cy, w->cw, w->ch, 0x00FFFFFF);
    int c1, r1, c2, r2; sel_rect(w, &c1, &r1, &c2, &r2);
    int vr = vis_rows(w);
    int gx = cx + RHW, gy = cy + GRID_Y, gw = w->cw - RHW - 12 - panel_w(w), gh = w->ch - GRID_Y - STAT_H;
    /* formula bar */
    gfx_fill_rect(cx, cy + FB_Y, w->cw, FB_H, COL_WIN);
    gfx_fill_rect(cx, cy + FB_Y + FB_H - 1, w->cw, 1, COL_LINE);
    char nm[24];
    if (c1 == c2 && r1 == r2) sheet_cellname(w->cur_c, w->cur_r, nm, sizeof nm);
    else { char a[12], b[12]; sheet_cellname(c1, r1, a, sizeof a); sheet_cellname(c2, r2, b, sizeof b); ksnprintf(nm, sizeof nm, "%s:%s", a, b); }
    gfx_rrect(cx + 8, cy + FB_Y + 5, 80, 22, 6, 0x00FFFFFF, 255); gfx_rrect_border(cx + 8, cy + FB_Y + 5, 80, 22, 6, COL_LINE, 255);
    gfx_text_c(&font_ui, cx + 48, cy + FB_Y + 9, nm, COL_INK);
    gfx_text(&font_ub, cx + 100, cy + FB_Y + 8, "fx", COL_INK2);
    gfx_rrect(cx + 124, cy + FB_Y + 5, w->cw - 134, 22, 6, 0x00FFFFFF, 255); gfx_rrect_border(cx + 124, cy + FB_Y + 5, w->cw - 134, 22, 6, w->editing ? COL_ACC : COL_LINE, 255);
    gfx_clip(cx + 128, cy + FB_Y + 5, w->cw - 142, 22);
    gfx_text(&font_ui, cx + 130, cy + FB_Y + 9, w->editing ? w->ed : sheet_text(w->sh, w->cur_c, w->cur_r), COL_INK);
    if (w->editing) { char t[256]; memcpy(t, w->ed, (size_t)w->edcaret); t[w->edcaret] = 0; gfx_fill_rect(cx + 130 + gfx_text_w(&font_ui, t), cy + FB_Y + 9, 1, 14, COL_ACC); }
    gfx_clip_reset();
    /* headers */
    gfx_fill_rect(cx, cy + HDR_Y, w->cw, HDR_H, COL_SIDEBAR);
    gfx_fill_rect(cx, cy + GRID_Y, RHW, w->ch - GRID_Y - STAT_H, COL_SIDEBAR);
    for (int c = w->left_col, x = gx; c < SH_COLS && x < gx + gw; x += cwd_(w, c), c++) {
        int cwc = cwd_(w, c);
        if (c >= c1 && c <= c2) gfx_fill_rect(x, cy + HDR_Y, cwc, HDR_H, COL_PILL);
        char t[4]; colname(c, t); gfx_text_c(&font_ub, x + cwc / 2, cy + HDR_Y + 4, t, COL_INK2);
        gfx_fill_rect(x + cwc - 1, cy + HDR_Y, 1, HDR_H, COL_LINE);
    }
    gfx_fill_rect(cx, cy + GRID_Y - 1, w->cw, 1, COL_LINE);
    /* cells */
    gfx_clip(gx, gy, gw, gh);
    for (int j = 0; j < vr + 1 && w->top_row + j < nrows(w); j++) {
        int r = rowat(w, w->top_row + j), y = gy + j * RH;
        gfx_fill_rect(gx, y + RH - 1, gw, 1, 0x00E8EAEE);
        for (int c = w->left_col, x = gx; c < SH_COLS && x < gx + gw; x += cwd_(w, c), c++) {
            int cwc = cwd_(w, c);
            uint16_t f = sheet_getfmt(w->sh, c, r);
            uint32_t cfc;
            if (SF_FILL(f)) gfx_fill_rect(x, y, cwc - 1, RH - 1, SF_FILL_RGB[SF_FILL(f)]);
            if (w->sh->ncf && sheet_cf_style(w->sh, c, r, &cfc)) gfx_fill_rect(x, y, cwc - 1, RH - 1, cfc);
            gfx_fill_rect(x + cwc - 1, y, 1, RH, 0x00E8EAEE);
            const sval_t *v = sheet_val(w->sh, c, r);
            if (v->t == SV_EMPTY) continue;
            char t[96]; sheet_display(w->sh, c, r, t, sizeof t);
            const font_t *fn = (f & SF_BOLD) ? &font_ub : &font_ui;
            int tw = gfx_text_w(fn, t);
            uint32_t col = v->t == SV_ERR ? COL_RED : SF_TEXT_RGB[SF_TCOL(f)];
            gfx_clip(x + 1, y, cwc - 2, RH - 1);
            int al = SF_ALIGN(f), tx;
            if (al == 0) { tx = (v->t == SV_NUM) ? x + cwc - 6 - tw : (v->t == SV_ERR || v->t == SV_BOOL) ? x + (cwc - tw) / 2 : x + 6; }
            else tx = al == 1 ? x + 6 : al == 2 ? x + (cwc - tw) / 2 : x + cwc - 6 - tw;
            gfx_text(fn, tx < x + 3 ? x + 3 : tx, y + 4, t, col);
            gfx_clip(gx, gy, gw, gh);
        }
    }
    /* selection */
    {
        int sx = gx + col_off(w, c1), sy = gy + (visidx(w, r1) - w->top_row) * RH;
        int sw2 = col_off(w, c2) + cwd_(w, c2) - col_off(w, c1), sh2 = (visidx(w, r2) - visidx(w, r1) + 1) * RH;
        if (c1 != c2 || r1 != r2) gfx_fill_rect_a(sx, sy, sw2, sh2, COL_ACC, 28);
        int ax = gx + col_off(w, w->cur_c), ay = gy + (visidx(w, w->cur_r) - w->top_row) * RH, cwa = cwd_(w, w->cur_c);
        if (w->editing) {
            int tw = gfx_text_w(&font_ui, w->ed) + 16, bw = tw > cwa ? tw : cwa;
            gfx_fill_rect(ax, ay, bw, RH, 0x00FFFFFF);
            gfx_clip(ax, ay, bw, RH);
            gfx_text(&font_ui, ax + 6, ay + 4, w->ed, COL_INK);
            char t[256]; memcpy(t, w->ed, (size_t)w->edcaret); t[w->edcaret] = 0;
            gfx_fill_rect(ax + 6 + gfx_text_w(&font_ui, t), ay + 4, 1, 14, COL_ACC);
            gfx_clip(gx, gy, gw, gh);
            gfx_fill_rect(ax, ay, bw, 2, COL_ACC); gfx_fill_rect(ax, ay + RH - 2, bw, 2, COL_ACC); gfx_fill_rect(ax, ay, 2, RH, COL_ACC); gfx_fill_rect(ax + bw - 2, ay, 2, RH, COL_ACC);
        } else {
            gfx_fill_rect(ax, ay, cwa, 2, COL_ACC); gfx_fill_rect(ax, ay + RH - 2, cwa, 2, COL_ACC); gfx_fill_rect(ax, ay, 2, RH, COL_ACC); gfx_fill_rect(ax + cwa - 2, ay, 2, RH, COL_ACC);
        }
    }
    gfx_clip_reset();
    /* row headers (drawn after the cells so they stay on top) */
    gfx_clip(cx, gy, RHW, gh);
    gfx_fill_rect(cx, gy, RHW, gh, COL_SIDEBAR);
    for (int j = 0; j < vr + 1 && w->top_row + j < nrows(w); j++) {
        int r = rowat(w, w->top_row + j), y = gy + j * RH;
        if (r >= r1 && r <= r2) gfx_fill_rect(cx, y, RHW, RH, COL_PILL);
        char t[12]; ksnprintf(t, sizeof t, "%d", r + 1); gfx_text_c(&font_sm, cx + RHW / 2, y + 5, t, COL_INK2);
        gfx_fill_rect(cx, y + RH - 1, RHW, 1, COL_LINE);
    }
    gfx_fill_rect(cx + RHW - 1, gy, 1, gh, COL_LINE);
    gfx_clip_reset();
    /* scrollbar + status */
    w->sb.x = w->cw - 12 - panel_w(w); w->sb.y = GRID_Y; w->sb.h = gh; w->sb.total = nrows(w); w->sb.view = vr; w->sb.pos = w->top_row;
    { ui_vscroll_t s = w->sb; s.x += cx; s.y += cy; ui_vscroll_draw(&s); }
    if (panel_w(w)) {
        int pw = panel_w(w), px = cx + w->cw - pw, py = cy + HDR_Y, ph = w->ch - HDR_Y - STAT_H;
        chart_collect(w->sh, &w->cd);
        gfx_clip(px, py, pw, ph);
        draw_chart(&w->cd, w->sh->chart_type, px, py, pw, ph);
        gfx_fill_rect(px, py, 1, ph, COL_LINE);
        gfx_clip_reset();
    }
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
        case 'j': act(win, w, M_AI); return;
        case 'b': if (!w->editing) act(win, w, M_BOLD); return;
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
    if (!(ch >= 32 && ch < 127)) w->tab_col = -1;             /* typing keeps a Tab-run alive, anything else ends it */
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
    w->sb.x = w->cw - 12 - panel_w(w); w->sb.y = GRID_Y; w->sb.h = w->ch - GRID_Y - STAT_H; w->sb.total = nrows(w); w->sb.view = vis_rows(w); w->sb.pos = w->top_row;
    if (ui_vscroll_mouse(&w->sb, lx, ly, buttons, ev)) { w->top_row = w->sb.pos; return; }
    if (ev == 2 || !(buttons & 1)) { w->drag = false; return; }
    int gc = -1, gr = -1;
    bool in_grid = lx >= RHW && lx < w->cw - 12 - panel_w(w) && ly >= GRID_Y && ly < w->ch - STAT_H;
    if (in_grid) { gc = col_at(w, lx - RHW); gr = rowat(w, w->top_row + (ly - GRID_Y) / RH); if (gc >= SH_COLS) gc = SH_COLS - 1; if (gr >= SH_ROWS) gr = SH_ROWS - 1; }
    if (ev == 1 && ly >= HDR_Y && ly < GRID_Y && lx >= RHW && lx < w->cw - 12 - panel_w(w)) {   /* grab a column border */
        for (int c = w->left_col; c < SH_COLS; c++) {
            int bx = RHW + col_off(w, c) + cwd_(w, c);
            if (lx >= bx - 3 && lx <= bx + 3) { if (w->editing) commit_edit(w, 0, 0); undo_push(w); w->drag = true; w->drag_mode = 3; w->rs_col = c; return; }
            if (bx > lx + 3) break;
        }
    }
    if (ev == 1) {
        if (ly >= FB_Y && ly < FB_Y + FB_H) { if (lx >= 124 && !w->editing) start_edit(w, sheet_text(w->sh, w->cur_c, w->cur_r), true); return; }
        if (w->editing) commit_edit(w, 0, 0);
        w->tab_col = -1;
        if (in_grid) {
            bool shift = kbd_shift_down();
            bool dbl = ticks - w->click_t < 40 && w->click_c == gc && w->click_r == gr;
            w->click_t = ticks; w->click_c = gc; w->click_r = gr;
            w->cur_c = gc; w->cur_r = gr;
            if (!shift) { w->anc_c = gc; w->anc_r = gr; }
            w->drag = true; w->drag_mode = 0;
            if (dbl) { start_edit(w, sheet_text(w->sh, gc, gr), true); w->drag = false; }
        } else if (ly >= HDR_Y && ly < GRID_Y && lx >= RHW) {          /* column header */
            int c = col_at(w, lx - RHW);
            w->anc_c = w->cur_c = c; w->anc_r = 0; w->cur_r = imax(0, w->sh->used_rows - 1);
            w->drag = true; w->drag_mode = 1;
        } else if (lx < RHW && ly >= GRID_Y && ly < w->ch - STAT_H) {   /* row header */
            int rr = imin(SH_ROWS - 1, rowat(w, w->top_row + (ly - GRID_Y) / RH));
            w->anc_r = w->cur_r = rr; w->anc_c = 0; w->cur_c = imax(0, w->sh->used_cols - 1);
            w->drag = true; w->drag_mode = 2;
        }
    } else if (ev == 0 && w->drag && w->drag_mode == 3) {
        int nw = lx - RHW - col_off(w, w->rs_col);
        w->sh->colw[w->rs_col] = (uint16_t)(nw < 30 ? 30 : nw > 400 ? 400 : nw); w->sh->modified = true;
    } else if (ev == 0 && w->drag) {
        if (w->drag_mode == 0 && in_grid) { w->cur_c = gc; w->cur_r = gr; }
        else if (w->drag_mode == 1 && lx >= RHW) { w->cur_c = col_at(w, lx - RHW); }
        else if (w->drag_mode == 2 && ly >= GRID_Y) { w->cur_r = imin(SH_ROWS - 1, rowat(w, w->top_row + (ly - GRID_Y) / RH)); }
        if (w->drag_mode == 0 && ly >= w->ch - STAT_H) { /* keep dragging below the grid: scroll */ w->top_row = imax(0, imin(nrows(w) - vis_rows(w), w->top_row + 1)); }
    }
}
static void sw_wheel(window_t *win, int dz) {
    sw_t *w = win->priv;
    if (kbd_shift_down()) w->left_col = imax(0, imin(SH_COLS - 1, w->left_col + dz));
    else w->top_row = imax(0, imin(nrows(w) - vis_rows(w), w->top_row + dz * 3));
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
    w->tab_col = -1;
    w->dir = fs_root(); w->bar.menus = menus; w->bar.nmenus = 7; w->bar.open = -1; w->bar.hot = -1;
    win->x = x; win->y = y; win->w = 900; win->h = 540 + TITLE_H;
    w->cw = win->w - 2; w->ch = win->h - TITLE_H - 1;
    win->draw = sw_draw; win->key = sw_key; win->mouse = sw_mouse; win->wheel = sw_wheel; win->destroy = sw_destroy; win->resize = sw_resize; win->can_close = sw_can_close; win->poll = sw_poll;
    win->minw = 560; win->minh = 360; win->want_hover = true; win->priv = w;
    set_title(win, w);
    return win;
}

window_t *app_sheets_file(int x, int y, uint32_t dir, const char *name) {
    window_t *w = app_sheets(x, y);
    if (w) cb_open(w, dir, name);
    return w;
}
