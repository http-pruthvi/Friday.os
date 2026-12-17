#include "rich.h"

/* Friday Writer: rich text documents (native .FWD and Word .docx; PDF export comes later). */
enum { M_NEW = 1, M_OPEN, M_SAVE, M_SAVEAS, M_EXPTXT, M_EXPPDF, M_UNDO, M_REDO, M_CUT, M_COPY, M_PASTE, M_ALL, M_FIND,
       M_BOLD, M_ITAL, M_UND, M_STRIKE, M_LEFT, M_CENTER, M_RIGHT, M_JUST, M_BUL, M_NUM, M_IND, M_OUTD, M_BIG, M_SMALL, M_AI };

static const ui_menuitem_t file_items[] = { { "New", M_NEW, "" }, { "Open...", M_OPEN, "Ctrl+O" }, { "Save", M_SAVE, "Ctrl+S" }, { "Save As...", M_SAVEAS, "" }, { NULL, 0, NULL }, { "Export as text...", M_EXPTXT, "" }, { "Export as PDF...", M_EXPPDF, "" } };
static const ui_menuitem_t edit_items[] = { { "Undo", M_UNDO, "Ctrl+Z" }, { "Redo", M_REDO, "Ctrl+Y" }, { NULL, 0, NULL }, { "Cut", M_CUT, "Ctrl+X" }, { "Copy", M_COPY, "Ctrl+C" }, { "Paste", M_PASTE, "Ctrl+V" }, { "Select All", M_ALL, "Ctrl+A" }, { NULL, 0, NULL }, { "Find...", M_FIND, "Ctrl+F" }, { "Ask Friday AI", M_AI, "Ctrl+J" } };
static const ui_menuitem_t fmt_items[] = { { "Bold", M_BOLD, "Ctrl+B" }, { "Italic", M_ITAL, "Ctrl+I" }, { "Underline", M_UND, "Ctrl+U" }, { "Strikethrough", M_STRIKE, "" }, { NULL, 0, NULL },
                                           { "Align left", M_LEFT, "Ctrl+L" }, { "Center", M_CENTER, "Ctrl+E" }, { "Align right", M_RIGHT, "Ctrl+R" }, { "Justify", M_JUST, "Ctrl+J" }, { NULL, 0, NULL },
                                           { "Bullet list", M_BUL, "" }, { "Numbered list", M_NUM, "" }, { "Increase indent", M_IND, "" }, { "Decrease indent", M_OUTD, "" }, { NULL, 0, NULL },
                                           { "Bigger text", M_BIG, "" }, { "Smaller text", M_SMALL, "" } };
static const ui_menu_t menus[] = { { "File", file_items, 7 }, { "Edit", edit_items, 9 }, { "Format", fmt_items, 17 } };

#define TB_Y   UI_MENU_H
#define TB_H   36
#define FIND_H 34
#define STAT_H 22
#define PAGE_MAX 794
#define PAD_TOP 18

typedef struct {
    rdoc_t *d;
    uint32_t dir; char name[48];
    ui_menubar_t bar;
    ui_vscroll_t sb;
    int scroll, cw, ch;
    bool find_open; ui_field_t find; int popup;           /* popup: 0 none, 1 text colour, 2 highlight */
    bool dragging; int words, chars; char msg[40];
    int click_n; uint64_t click_t; int click_pos;
    bool ai_wait, ai_sel; int ai_a, ai_b;                 /* Ctrl+J: Ask Friday AI (selection, or the whole text, first 2.5 KB) */
    int confirm, after;                                   /* confirm: pending unsaved-changes prompt (1 close, 2 new, 3 open); after: action to run once a Save As finishes */
} wr_t;

/* geometry of the page area */
static int top_y(const wr_t *w) { return TB_Y + TB_H + (w->find_open ? FIND_H : 0); }
static int view_h(const wr_t *w) { int h = w->ch - top_y(w) - STAT_H; return h < 40 ? 40 : h; }
static int page_w(const wr_t *w) { int v = w->cw - 12 - 32; if (v > PAGE_MAX) v = PAGE_MAX; return v < 200 ? 200 : v; }
static int margin(const wr_t *w) { return page_w(w) >= 560 ? 56 : 24; }
static int page_x(const wr_t *w) { return (w->cw - 12 - page_w(w)) / 2; }

static void count_words(wr_t *w) {
    int words = 0; bool in = false;
    for (int i = 0; i < w->d->len; i++) { char c = w->d->t[i]; bool sp = c == ' ' || c == '\n'; if (!sp && !in) words++; in = !sp; }
    w->words = words; w->chars = w->d->len;
}
static void relayout(wr_t *w) {
    rdoc_layout(w->d, page_w(w) - 2 * margin(w));
    count_words(w);
    w->sb.total = w->d->total_h + 2 * PAD_TOP + 8; w->sb.view = view_h(w);
    int max = w->sb.total - w->sb.view; if (max < 0) max = 0;
    if (w->scroll > max) w->scroll = max;
    if (w->scroll < 0) w->scroll = 0;
    w->sb.pos = w->scroll;
}
static void set_title(window_t *win, wr_t *w) {
    ksnprintf(win->title, sizeof win->title, "Writer - %s%s", w->name[0] ? w->name : "Untitled", w->d->modified ? " *" : "");
}
static void ensure_visible(wr_t *w) {
    int x, y, h; rdoc_caret_xy(w->d, &x, &y, &h);
    y += PAD_TOP;
    if (y < w->scroll) w->scroll = y - 8;
    if (y + h > w->scroll + view_h(w)) w->scroll = y + h - view_h(w) + 8;
    if (w->scroll < 0) w->scroll = 0;
    w->sb.pos = w->scroll;
}
static void after_edit(window_t *win, wr_t *w, bool keep_visible) {
    relayout(w);
    if (keep_visible) ensure_visible(w);
    relayout(w);
    set_title(win, w);
}

/* ---------- files ---------- */
static bool has_dot(const char *s) { for (; *s; s++) if (*s == '.') return true; return false; }
static bool is_docx(const char *s) {
    int l = (int)kstrlen(s);
    return l > 5 && s[l - 5] == '.' && (s[l - 4] | 32) == 'd' && (s[l - 3] | 32) == 'o' && (s[l - 2] | 32) == 'c' && (s[l - 1] | 32) == 'x';
}
static void wr_save(window_t *win, wr_t *w, int text) {   /* 0 native/docx by extension, 1 plain text, 2 pdf */
    uint8_t *buf = NULL; int n;
    char fname[48]; kstrcpy_n(fname, w->name, sizeof fname);
    if (text == 2) { size_t pn = 0; n = pdf_export(w->d, &buf, &pn) ? (int)pn : -1; }
    else if (text) { buf = kmalloc((size_t)w->d->len + 1); if (!buf) return; n = rdoc_plain(w->d, (char *)buf, w->d->len); }
    else if (is_docx(fname)) { size_t dn = 0; n = docx_export(w->d, &buf, &dn) ? (int)dn : -1; }
    else n = rdoc_save_native(w->d, &buf);
    if (n < 0) { kstrcpy_n(w->msg, "out of memory", sizeof w->msg); return; }
    bool ok = fs_write_file(w->dir, fname, buf, (uint32_t)n);
    kfree(buf);
    if (ok && text == 0) { w->d->modified = false; kstrcpy_n(w->msg, "saved", sizeof w->msg); }
    else if (ok) kstrcpy_n(w->msg, text == 2 ? "PDF exported" : "text exported", sizeof w->msg);
    else kstrcpy_n(w->msg, "save failed", sizeof w->msg);
    set_title(win, w);
}
static void cb_open(window_t *win, uint32_t dir, const char *name);
static void cb_save(window_t *win, uint32_t dir, const char *name);
static void do_new(wr_t *w) { rdoc_clear(w->d); w->name[0] = 0; w->scroll = 0; w->msg[0] = 0; }
static void perform(window_t *win, wr_t *w, int what) {
    if (what == 1) win->close_req = true;
    else if (what == 2) { do_new(w); after_edit(win, w, false); }
    else if (what == 3) ui_filedlg(win->x + 40, win->y + 40, false, w->dir, NULL, win, cb_open);
}
static bool guard(wr_t *w, int what) { if (w->d->modified) { w->confirm = what; return true; } return false; }
static void cb_open(window_t *win, uint32_t dir, const char *name) {
    wr_t *w = win->priv;
    fs_dirent_t e;
    if (!fs_find(dir, name, &e) || e.is_dir || e.size > (4u << 20)) { kstrcpy_n(w->msg, "cannot open", sizeof w->msg); return; }
    uint8_t *tmp = kmalloc(e.size + 1);
    if (!tmp) return;
    int got = fs_read_file(e.cluster, e.size, (char *)tmp, e.size);
    if (got < 0) got = 0;
    if (got >= 4 && tmp[0] == 'P' && tmp[1] == 'K') {
        if (!docx_import(w->d, tmp, (size_t)got)) { kfree(tmp); kstrcpy_n(w->msg, "not a readable .docx", sizeof w->msg); return; }
    } else if (!rdoc_load_native(w->d, tmp, got)) rdoc_set_plain(w->d, (const char *)tmp, got);
    kfree(tmp);
    w->dir = dir; kstrcpy_n(w->name, name, sizeof w->name); w->scroll = 0; w->msg[0] = 0;
    after_edit(win, w, false);
}
static void cb_save(window_t *win, uint32_t dir, const char *name) {
    wr_t *w = win->priv;
    w->dir = dir; kstrcpy_n(w->name, name, sizeof w->name);
    if (!has_dot(w->name)) { int l = (int)kstrlen(w->name); if (l < 40) kstrcpy_n(w->name + l, ".FWD", 5); }
    wr_save(win, w, 0);
    if (w->after && !w->d->modified) { int a = w->after; w->after = 0; perform(win, w, a); }
}
static void cb_exppdf(window_t *win, uint32_t dir, const char *name) {
    wr_t *w = win->priv;
    char keep[48]; uint32_t kd = w->dir; kstrcpy_n(keep, w->name, sizeof keep);
    w->dir = dir; kstrcpy_n(w->name, name, sizeof w->name);
    if (!has_dot(w->name)) { int l = (int)kstrlen(w->name); if (l < 40) kstrcpy_n(w->name + l, ".PDF", 5); }
    wr_save(win, w, 2);
    w->dir = kd; kstrcpy_n(w->name, keep, sizeof w->name);
    set_title(win, w);
}
static void cb_export(window_t *win, uint32_t dir, const char *name) {
    wr_t *w = win->priv;
    char keep[48]; uint32_t kd = w->dir; kstrcpy_n(keep, w->name, sizeof keep);
    w->dir = dir; kstrcpy_n(w->name, name, sizeof w->name);
    if (!has_dot(w->name)) { int l = (int)kstrlen(w->name); if (l < 40) kstrcpy_n(w->name + l, ".TXT", 5); }
    wr_save(win, w, 1);
    w->dir = kd; kstrcpy_n(w->name, keep, sizeof w->name);
    set_title(win, w);
}

/* ---------- actions ---------- */
static void act(window_t *win, wr_t *w, int id) {
    rdoc_t *d = w->d;
    w->after = 0;
    switch (id) {
    case M_NEW: if (guard(w, 2)) return; do_new(w); break;
    case M_OPEN: if (guard(w, 3)) return; perform(win, w, 3); return;
    case M_SAVE: if (w->name[0]) wr_save(win, w, 0); else ui_filedlg(win->x + 40, win->y + 40, true, w->dir, "DOC.FWD", win, cb_save); return;
    case M_SAVEAS: ui_filedlg(win->x + 40, win->y + 40, true, w->dir, w->name[0] ? w->name : "DOC.FWD", win, cb_save); return;
    case M_EXPPDF: ui_filedlg(win->x + 40, win->y + 40, true, w->dir, "DOC.PDF", win, cb_exppdf); return;
    case M_EXPTXT: ui_filedlg(win->x + 40, win->y + 40, true, w->dir, "DOC.TXT", win, cb_export); return;
    case M_UNDO: rdoc_undo(d); break;
    case M_REDO: rdoc_redo(d); break;
    case M_CUT: rdoc_copy(d, true); break;
    case M_COPY: rdoc_copy(d, false); break;
    case M_PASTE: rdoc_paste(d); break;
    case M_ALL: rdoc_select_all(d); break;
    case M_AI: {
        if (w->ai_wait) { kstrcpy_n(w->msg, "AI is busy...", sizeof w->msg); break; }
        static char prompt[3700];
        int sa, sb; bool sel = rdoc_selection(d, &sa, &sb);
        if (!sel) { sa = 0; sb = d->len; }
        if (sb - sa > 2500) sb = sa + 2500;
        if (sb <= sa) { kstrcpy_n(w->msg, "write something first", sizeof w->msg); break; }
        int pl = ksnprintf(prompt, sizeof prompt, "The user is in a word processor and sent you the text below. If it is an instruction or a question, answer it; if it is draft text, improve it. Reply with only the resulting text as plain paragraphs, no markdown, no commentary.\n---\n");
        memcpy(prompt + pl, d->t + sa, (size_t)(sb - sa)); prompt[pl + sb - sa] = 0;
        for (char *c = prompt + pl; *c; c++) if ((unsigned char)*c >= 127) *c = '?';
        if (ai_async_start(w, prompt)) { w->ai_wait = true; w->ai_sel = sel; w->ai_a = sa; w->ai_b = sb; kstrcpy_n(w->msg, "asking Friday AI...", sizeof w->msg); }
        else kstrcpy_n(w->msg, "AI busy / not set up", sizeof w->msg);
        break;
    }
    case M_FIND: w->find_open = true; w->find.focus = true; relayout(w); return;
    case M_BOLD: rdoc_toggle(d, RS_B); break;
    case M_ITAL: rdoc_toggle(d, RS_I); break;
    case M_UND: rdoc_toggle(d, RS_U); break;
    case M_STRIKE: rdoc_toggle(d, RS_S); break;
    case M_LEFT: rdoc_set_align(d, RA_LEFT); break;
    case M_CENTER: rdoc_set_align(d, RA_CENTER); break;
    case M_RIGHT: rdoc_set_align(d, RA_RIGHT); break;
    case M_JUST: rdoc_set_align(d, RA_JUSTIFY); break;
    case M_BUL: rdoc_set_list(d, RL_BULLET); break;
    case M_NUM: rdoc_set_list(d, RL_NUMBER); break;
    case M_IND: rdoc_indent(d, 1); break;
    case M_OUTD: rdoc_indent(d, -1); break;
    case M_BIG: rdoc_set_size(d, RS_SIZE(d->cur) + 1); break;
    case M_SMALL: rdoc_set_size(d, RS_SIZE(d->cur) - 1); break;
    }
    after_edit(win, w, true);
}

/* ---------- toolbar ---------- */
typedef struct { int x, w, id; } tb_t;
#define TBN 17
static const tb_t tbs[TBN] = {
    { 8, 28, M_BOLD }, { 38, 28, M_ITAL }, { 68, 28, M_UND }, { 98, 28, M_STRIKE },
    { 136, 24, M_SMALL }, { 184, 24, M_BIG },
    { 220, 28, 100 }, { 250, 28, 101 },
    { 288, 28, M_LEFT }, { 318, 28, M_CENTER }, { 348, 28, M_RIGHT }, { 378, 28, M_JUST },
    { 416, 28, M_BUL }, { 446, 28, M_NUM }, { 484, 28, M_OUTD }, { 514, 28, M_IND }, { 0, 0, 0 } };

static bool tb_active(const wr_t *w, int id) {
    rdoc_t *d = w->d;
    rpara_t p = rdoc_para_at(d, d->caret);
    switch (id) {
    case M_BOLD: return rdoc_flag_active(d, RS_B);
    case M_ITAL: return rdoc_flag_active(d, RS_I);
    case M_UND: return rdoc_flag_active(d, RS_U);
    case M_STRIKE: return rdoc_flag_active(d, RS_S);
    case M_LEFT: return p.align == RA_LEFT;
    case M_CENTER: return p.align == RA_CENTER;
    case M_RIGHT: return p.align == RA_RIGHT;
    case M_JUST: return p.align == RA_JUSTIFY;
    case M_BUL: return p.list == RL_BULLET;
    case M_NUM: return p.list == RL_NUMBER;
    }
    return false;
}

static void draw_align_icon(int x, int y, int al) {
    static const int wd[4] = { 14, 9, 12, 7 };
    for (int k = 0; k < 4; k++) {
        int lw = (k % 2) ? wd[k % 4] - 3 : 14;
        if (al == RA_JUSTIFY) lw = 14;
        int lx = al == RA_CENTER ? x + (14 - lw) / 2 : al == RA_RIGHT ? x + 14 - lw : x;
        gfx_fill_rect(lx, y + k * 4, lw, 2, COL_INK);
    }
}

#define CF_W 380
#define CF_H 130
static void confirm_draw(wr_t *w, int cx, int cy, int mx, int my) {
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
static void confirm_do(window_t *win, wr_t *w, int choice) {      /* 0 save, 1 don't save, 2 cancel */
    int what = w->confirm; w->confirm = 0;
    if (choice == 2) return;
    if (choice == 1) { w->d->modified = false; perform(win, w, what); return; }
    if (w->name[0]) { wr_save(win, w, 0); if (!w->d->modified) perform(win, w, what); }
    else { w->after = what; ui_filedlg(win->x + 40, win->y + 40, true, w->dir, "DOC.FWD", win, cb_save); }
}
static bool wr_can_close(window_t *win) { wr_t *w = win->priv; if (w->d->modified) { w->confirm = 1; return false; } return true; }

static void wr_draw(window_t *win, int cx, int cy) {
    wr_t *w = win->priv;
    rdoc_t *d = w->d;
    if (d->dirty) relayout(w);
    gfx_fill_rect(cx, cy, w->cw, w->ch, 0x00E4E6EB);                       /* desk behind the page */
    int vy = top_y(w), vh = view_h(w), px = page_x(w), pw = page_w(w);
    /* page */
    gfx_clip(cx, cy + vy, w->cw - 12, vh);
    int pagetop = cy + vy + PAD_TOP - w->scroll;
    int pageh = d->total_h + 40; if (pageh < vh - PAD_TOP) pageh = vh - PAD_TOP;
    gfx_fill_rect(cx + px + 3, pagetop + 3, pw, pageh, 0x00D3D6DC);
    gfx_fill_rect(cx + px, pagetop, pw, pageh, 0x00FFFFFF);
    gfx_clip_reset();
    rdoc_draw(d, cx + px + margin(w), cy + vy, pw - 2 * margin(w), vh, w->scroll - PAD_TOP, !w->find.focus);
    ui_vscroll_t s = w->sb; s.x = w->cw - 12 + cx; s.y = vy + cy; s.h = vh; ui_vscroll_draw(&s);
    /* toolbar */
    gfx_fill_rect(cx, cy + TB_Y, w->cw, TB_H, COL_WIN);
    gfx_fill_rect(cx, cy + TB_Y + TB_H - 1, w->cw, 1, COL_LINE);
    int mx = mouse.x - cx, my = mouse.y - cy;
    for (int i = 0; tbs[i].w; i++) {
        const tb_t *t = &tbs[i];
        bool act = tb_active(w, t->id), hot = ui_hit(t->x, TB_Y + 5, t->w, 26, mx, my);
        gfx_rrect(cx + t->x, cy + TB_Y + 5, t->w, 26, 6, act ? COL_PILL : hot ? 0x00E6E8EC : COL_WIN, 255);
        if (act) gfx_rrect_border(cx + t->x, cy + TB_Y + 5, t->w, 26, 6, COL_ACC, 255);
        int bx = cx + t->x + t->w / 2, by = cy + TB_Y + 11;
        switch (t->id) {
        case M_BOLD: gfx_text_c(&font_ub, bx, by, "B", COL_INK); break;
        case M_ITAL: gfx_text_c(wfont(2, 2), bx, by - 1, "I", COL_INK); break;
        case M_UND: gfx_text_c(&font_ui, bx, by - 1, "U", COL_INK); gfx_fill_rect(bx - 4, by + 15, 9, 1, COL_INK); break;
        case M_STRIKE: gfx_text_c(&font_ui, bx, by, "S", COL_INK); gfx_fill_rect(bx - 5, by + 7, 11, 1, COL_INK); break;
        case M_SMALL: gfx_text_c(&font_ub, bx, by, "-", COL_INK); break;
        case M_BIG: gfx_text_c(&font_ub, bx, by, "+", COL_INK); break;
        case 100: gfx_text_c(&font_ub, bx, by - 2, "A", COL_INK); gfx_fill_rect(bx - 7, by + 12, 14, 3, RD_PALETTE[RS_COLOR(d->cur)]); break;
        case 101: gfx_text_c(&font_ub, bx, by - 2, "H", COL_INK); gfx_fill_rect(bx - 7, by + 12, 14, 3, RS_HI(d->cur) ? ((const uint32_t[]){ 0, 0xFFF176, 0xA5D6A7, 0x80DEEA, 0xF8BBD0, 0xFFCC80, 0xD0D0D5, 0xEF9A9A })[RS_HI(d->cur)] : 0x00DDDDDD); break;
        case M_LEFT: draw_align_icon(bx - 7 + 0, by - 1, RA_LEFT); break;
        case M_CENTER: draw_align_icon(bx - 7, by - 1, RA_CENTER); break;
        case M_RIGHT: draw_align_icon(bx - 7, by - 1, RA_RIGHT); break;
        case M_JUST: draw_align_icon(bx - 7, by - 1, RA_JUSTIFY); break;
        case M_BUL: gfx_circle(bx - 6, by + 3, 2, COL_INK, 255); gfx_fill_rect(bx - 1, by + 2, 8, 2, COL_INK); gfx_circle(bx - 6, by + 10, 2, COL_INK, 255); gfx_fill_rect(bx - 1, by + 9, 8, 2, COL_INK); break;
        case M_NUM: gfx_text(&font_sm, bx - 9, by - 1, "1.", COL_INK); gfx_text(&font_sm, bx - 9, by + 7, "2.", COL_INK); gfx_fill_rect(bx + 1, by + 3, 7, 2, COL_INK); gfx_fill_rect(bx + 1, by + 11, 7, 2, COL_INK); break;
        case M_OUTD: gfx_text_c(&font_ub, bx, by - 1, "<", COL_INK); break;
        case M_IND: gfx_text_c(&font_ub, bx, by - 1, ">", COL_INK); break;
        }
    }
    char sz[16]; ksnprintf(sz, sizeof sz, "%d", WF_PT[RS_SIZE(d->cur)]);
    gfx_rrect(cx + 162, cy + TB_Y + 5, 20, 26, 5, 0x00FFFFFF, 255);
    gfx_text_c(&font_ui, cx + 172, cy + TB_Y + 10, sz, COL_INK);
    /* find bar */
    if (w->find_open) {
        int fy = cy + TB_Y + TB_H;
        gfx_fill_rect(cx, fy, w->cw, FIND_H, COL_SIDEBAR);
        gfx_text(&font_ui, cx + 10, fy + 9, "Find:", COL_INK2);
        ui_field_draw(&w->find, cx + 52, fy + 4, 220, 26);
        ui_button(cx + 280, fy + 4, 60, 26, "Next", true, ui_hit(280, TB_Y + TB_H + 4, 60, 26, mx, my));
        ui_button(cx + 346, fy + 4, 60, 26, "Close", false, ui_hit(346, TB_Y + TB_H + 4, 60, 26, mx, my));
    }
    /* status bar */
    gfx_fill_rect(cx, cy + w->ch - STAT_H, w->cw, STAT_H, COL_SIDEBAR);
    char st[96];
    int cl = 0, cc = 0; { int pos = d->caret, ls = pos; while (ls > 0 && d->t[ls - 1] != '\n') ls--; cc = pos - ls + 1; for (int i = 0; i < pos; i++) if (d->t[i] == '\n') cl++; cl++; }
    ksnprintf(st, sizeof st, "Words: %d   Characters: %d   Ln %d, Col %d   %s", w->words, w->chars, cl, cc, w->msg);
    gfx_text(&font_sm, cx + 10, cy + w->ch - STAT_H + 4, st, COL_INK2);
    /* colour popup */
    if (w->popup) {
        int ox = w->popup == 1 ? 220 : 250, oy = TB_Y + TB_H - 2;
        gfx_rrect(cx + ox, cy + oy, 8 * 24 + 12, w->popup == 1 ? 2 * 24 + 12 : 24 + 12, 8, 0x00FFFFFF, 255);
        gfx_rrect_border(cx + ox, cy + oy, 8 * 24 + 12, w->popup == 1 ? 2 * 24 + 12 : 24 + 12, 8, COL_LINE, 255);
        int n = w->popup == 1 ? 16 : 8;
        for (int i = 0; i < n; i++) {
            uint32_t c = w->popup == 1 ? RD_PALETTE[i] : (i == 0 ? 0x00FFFFFF : ((const uint32_t[]){ 0, 0xFFF176, 0xA5D6A7, 0x80DEEA, 0xF8BBD0, 0xFFCC80, 0xD0D0D5, 0xEF9A9A })[i]);
            gfx_rrect(cx + ox + 6 + (i % 8) * 24, cy + oy + 6 + (i / 8) * 24, 20, 20, 5, c, 255);
            gfx_rrect_border(cx + ox + 6 + (i % 8) * 24, cy + oy + 6 + (i / 8) * 24, 20, 20, 5, COL_LINE, 255);
        }
    }
    ui_menubar_draw(&w->bar, cx, cy, w->cw);
    if (w->confirm) confirm_draw(w, cx, cy, mouse.x - cx, mouse.y - cy);
}

static void wr_key(window_t *win, int ch) {
    wr_t *w = win->priv;
    if (w->confirm) { if (ch == 10) confirm_do(win, w, 0); else if (ch == 27) confirm_do(win, w, 2); return; }
    if (w->popup) { w->popup = 0; if (ch == 27) return; }
    if (w->find_open && w->find.focus) {
        if (ch == 27) { w->find_open = false; w->find.focus = false; relayout(w); return; }
        if (ch == 10) { int p = rdoc_find(w->d, w->find.buf, w->d->caret, true); if (p < 0) kstrcpy_n(w->msg, "not found", sizeof w->msg); else w->msg[0] = 0; after_edit(win, w, true); return; }
        if (ui_field_key(&w->find, ch)) return;
    }
    if (ch & KEY_CTRL) {
        switch (ch & 0xFF) {
        case 's': act(win, w, M_SAVE); return;
        case 'o': act(win, w, M_OPEN); return;
        case 'f': act(win, w, M_FIND); return;
        case 'n': act(win, w, M_NEW); return;
        case 'j': act(win, w, M_AI); return;
        }
    }
    if (rdoc_key(w->d, ch)) after_edit(win, w, true);
}

static void wr_mouse(window_t *win, int lx, int ly, int buttons, int ev) {
    wr_t *w = win->priv;
    rdoc_t *d = w->d;
    if (w->confirm) {
        if (ev == 1 && (buttons & 1)) {
            int bx = (w->cw - CF_W) / 2, by = (w->ch - CF_H) / 2;
            if (ui_hit(bx + 16, by + 84, 100, 30, lx, ly)) confirm_do(win, w, 0);
            else if (ui_hit(bx + 126, by + 84, 130, 30, lx, ly)) confirm_do(win, w, 1);
            else if (ui_hit(bx + 266, by + 84, 98, 30, lx, ly)) confirm_do(win, w, 2);
        }
        return;
    }
    int vy = top_y(w), vh = view_h(w);
    int r = ui_menubar_mouse(&w->bar, lx, ly, buttons, ev);
    if (r >= 0) { w->popup = 0; act(win, w, r); return; }
    if (r == -2) { w->popup = 0; return; }
    w->sb.x = w->cw - 12; w->sb.y = vy; w->sb.h = vh;
    if (ui_vscroll_mouse(&w->sb, lx, ly, buttons, ev)) { w->scroll = w->sb.pos; return; }
    if (ev == 2 || !(buttons & 1)) { w->dragging = false; return; }
    if (ev == 1) {
        /* colour popup */
        if (w->popup) {
            int ox = w->popup == 1 ? 220 : 250, oy = TB_Y + TB_H - 2, n = w->popup == 1 ? 16 : 8;
            for (int i = 0; i < n; i++) if (ui_hit(ox + 6 + (i % 8) * 24, oy + 6 + (i / 8) * 24, 20, 20, lx, ly)) { if (w->popup == 1) rdoc_set_color(d, i); else rdoc_set_hi(d, i); }
            w->popup = 0; after_edit(win, w, false); return;
        }
        /* toolbar */
        if (ui_hit(0, TB_Y, w->cw, TB_H, lx, ly)) {
            for (int i = 0; tbs[i].w; i++) if (ui_hit(tbs[i].x, TB_Y + 5, tbs[i].w, 26, lx, ly)) {
                if (tbs[i].id == 100) w->popup = 1; else if (tbs[i].id == 101) w->popup = 2; else act(win, w, tbs[i].id);
                return;
            }
            return;
        }
        if (w->find_open && ly >= TB_Y + TB_H && ly < vy) {
            int fy = TB_Y + TB_H;
            if (ui_hit(52, fy + 4, 220, 26, lx, ly)) { w->find.focus = true; ui_field_click(&w->find, 52, lx); return; }
            if (ui_hit(280, fy + 4, 60, 26, lx, ly)) { int p = rdoc_find(d, w->find.buf, d->caret, true); if (p < 0) kstrcpy_n(w->msg, "not found", sizeof w->msg); else w->msg[0] = 0; after_edit(win, w, true); return; }
            if (ui_hit(346, fy + 4, 60, 26, lx, ly)) { w->find_open = false; w->find.focus = false; relayout(w); return; }
            return;
        }
        if (ly < vy || ly >= vy + vh || lx >= w->cw - 12) return;
        w->find.focus = false;
        w->dragging = true;
    }
    if (!w->dragging) return;
    int dx = lx - (page_x(w) + margin(w)), dy = ly - vy + w->scroll - PAD_TOP;
    bool shift = kbd_shift_down();
    if (ev == 1) {
        int pos = rdoc_hit(d, dx, dy);
        bool same = ticks - w->click_t < 50 && pos == w->click_pos;
        w->click_n = same ? w->click_n + 1 : 1; w->click_t = ticks; w->click_pos = pos;
        rdoc_click(d, dx, dy, shift);
        if (w->click_n == 2) {                                             /* double click: select the word */
            int a = pos, b = pos;
            while (a > 0 && d->t[a - 1] != ' ' && d->t[a - 1] != '\n') a--;
            while (b < d->len && d->t[b] != ' ' && d->t[b] != '\n') b++;
            d->anchor = a; d->caret = b;
        } else if (w->click_n >= 3) {                                      /* triple click: the paragraph */
            int a = pos, b = pos;
            while (a > 0 && d->t[a - 1] != '\n') a--;
            while (b < d->len && d->t[b] != '\n') b++;
            d->anchor = a; d->caret = b; w->click_n = 0;
        }
    } else {
        if (ly < vy) w->scroll -= 12; else if (ly > vy + vh) w->scroll += 12;     /* drag past the edge scrolls */
        dy = ly - vy + w->scroll - PAD_TOP;
        rdoc_click(d, dx, dy, true);
    }
    relayout(w); w->sb.pos = w->scroll;
}

static void wr_wheel(window_t *win, int dz) {
    wr_t *w = win->priv;
    int max = w->sb.total - w->sb.view; if (max < 0) max = 0;
    w->scroll += dz * 48;
    if (w->scroll > max) w->scroll = max;
    if (w->scroll < 0) w->scroll = 0;
    w->sb.pos = w->scroll;
}
static void wr_resize(window_t *win, int cw, int ch) {
    wr_t *w = win->priv;
    w->cw = cw; w->ch = ch;
    relayout(w);
}
static bool wr_poll(window_t *win) {
    wr_t *w = win->priv;
    if (!w->ai_wait) return false;
    static char out[5200];   /* >= ai.c AI_REPLY */
    int r = ai_async_poll(w, out, (int)sizeof out);
    if (r == 0) return false;
    w->ai_wait = false;
    if (r == 2) { kstrcpy_n(w->msg, "AI request lost", sizeof w->msg); return true; }
    if (r < 0) { kstrcpy_n(w->msg, "AI error (see Friday AI app)", sizeof w->msg); notify("Friday AI", out); return true; }
    int n = 0;                                                         /* drop ``` fence lines */
    for (char *p = out; *p;) {
        char *nl = p; while (*nl && *nl != '\n') nl++;
        if (kstrncmp(p, "```", 3)) { memmove(out + n, p, (size_t)(nl - p)); n += (int)(nl - p); if (*nl) out[n++] = '\n'; }
        p = *nl ? nl + 1 : nl;
    }
    while (n > 0 && out[n - 1] == '\n') n--;
    out[n] = 0;
    rdoc_t *d = w->d;
    d->last_group = 0;                                                 /* the answer is its own undo step, even if it arrives right after typing */
    if (w->ai_sel) { int a = w->ai_a < d->len ? w->ai_a : d->len, b = w->ai_b < d->len ? w->ai_b : d->len; d->anchor = a; d->caret = b; }
    else { d->anchor = d->caret = d->len; rdoc_insert(d, "\n\n", 2); }
    rdoc_insert(d, out, n);
    kstrcpy_n(w->msg, "AI answer inserted (Ctrl+Z undoes)", sizeof w->msg);
    after_edit(win, w, true);
    return true;
}
static void wr_destroy(window_t *win) { wr_t *w = win->priv; rdoc_free(w->d); }

window_t *app_writer(int x, int y) {
    window_t *win = kzalloc(sizeof *win);
    wr_t *w = kzalloc(sizeof *w);
    if (!win || !w) { kfree(win); kfree(w); return NULL; }
    w->d = rdoc_new();
    if (!w->d) { kfree(win); kfree(w); return NULL; }
    w->dir = fs_root(); w->bar.menus = menus; w->bar.nmenus = 3; w->bar.open = -1; w->bar.hot = -1;
    win->x = x; win->y = y; win->w = 880; win->h = 520 + TITLE_H;
    w->cw = win->w - 2; w->ch = win->h - TITLE_H - 1;
    win->draw = wr_draw; win->key = wr_key; win->mouse = wr_mouse; win->wheel = wr_wheel; win->destroy = wr_destroy; win->resize = wr_resize; win->can_close = wr_can_close; win->poll = wr_poll;
    win->minw = 560; win->minh = 380; win->want_hover = true; win->priv = w;
    relayout(w); set_title(win, w);
    return win;
}

window_t *app_writer_file(int x, int y, uint32_t dir, const char *name) {      /* Writer with a file already loaded (Files app) */
    window_t *w = app_writer(x, y);
    if (w) cb_open(w, dir, name);
    return w;
}
