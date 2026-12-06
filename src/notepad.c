#include "ui.h"

/* Notepad: plain-text editor on the shared toolkit: text engine (ui_edit.c) + menu bar, find bar, scrollbar (ui_widgets.c).
 * Selection (mouse drag / Shift+arrows), Ctrl+A/C/X/V/Z/Y/S/F. Long lines are clipped, not wrapped. */

#define TX     8
#define CAP    32768
#define SBW    12
#define STATH  20
#define FINDH  34

enum { M_NEW = 1, M_OPEN, M_SAVE, M_SAVEAS, M_UNDO, M_REDO, M_CUT, M_COPY, M_PASTE, M_ALL, M_FIND, M_NEXT, M_AI };

static const ui_menuitem_t file_items[] = { { "New", M_NEW, "" }, { "Open...", M_OPEN, "Ctrl+O" }, { "Save", M_SAVE, "Ctrl+S" }, { "Save As...", M_SAVEAS, "" } };
static const ui_menuitem_t edit_items[] = {
    { "Undo", M_UNDO, "Ctrl+Z" }, { "Redo", M_REDO, "Ctrl+Y" }, { NULL, 0, NULL },
    { "Cut", M_CUT, "Ctrl+X" }, { "Copy", M_COPY, "Ctrl+C" }, { "Paste", M_PASTE, "Ctrl+V" }, { "Select All", M_ALL, "Ctrl+A" }, { NULL, 0, NULL },
    { "Find...", M_FIND, "Ctrl+F" }, { "Find Next", M_NEXT, "Enter in Find" }, { NULL, 0, NULL },
    { "Ask Friday AI", M_AI, "Ctrl+J" },
};
static const ui_menu_t menus[] = { { "File", file_items, 4 }, { "Edit", edit_items, 12 } };

typedef struct {
    uint32_t dir;
    char name[48];
    ued_t *ed;
    int  top;
    char msg[40];
    int cw, ch;
    bool dragging;
    ui_menubar_t bar;
    ui_vscroll_t sb;
    bool find_open; ui_field_t find;
    bool ai_wait; int ai_a, ai_b; bool ai_sel;     /* Ctrl+J: waiting for Friday AI; where the answer goes */
} np_t;

static int text_y(const np_t *n) { return UI_MENU_H + (n->find_open ? FINDH : 0) + 4; }
static int rows_of(const np_t *n) { int r = (n->ch - text_y(n) - STATH) / 16; return r < 1 ? 1 : r; }
static int cols_of(const np_t *n) { int c = (n->cw - SBW - 2 * TX) / 8; return c < 1 ? 1 : c; }

static void scroll_to_caret(np_t *n) {
    int r, c, rows = rows_of(n);
    ued_rc(n->ed, n->ed->caret, &r, &c);
    if (r < n->top) n->top = r;
    if (r >= n->top + rows) n->top = r - rows + 1;
}

static void np_save(np_t *n) {
    if (!n->name[0]) kstrcpy_n(n->name, "UNTITLED.TXT", sizeof n->name);
    if (fs_write_file(n->dir, n->name, n->ed->buf, (uint32_t)n->ed->len)) { n->ed->modified = false; kstrcpy_n(n->msg, "saved", sizeof n->msg); }
    else kstrcpy_n(n->msg, "SAVE FAILED", sizeof n->msg);
}

static char lower(char c) { return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c; }

/* select the next match of the find text after the caret (wraps around) */
static void find_next(np_t *n) {
    ued_t *e = n->ed; int fl = n->find.len;
    if (!fl) return;
    int sa, sb, start = e->caret;
    if (ued_selection(e, &sa, &sb)) start = sb;
    for (int pass = 0; pass < 2; pass++) {
        int from = pass ? 0 : start, to = pass ? start + fl - 1 : e->len;
        for (int i = from; i + fl <= e->len && i < to + 1; i++) {
            int k = 0;
            while (k < fl && lower(e->buf[i + k]) == lower(n->find.buf[k])) k++;
            if (k == fl) { e->anchor = i; e->caret = i + fl; scroll_to_caret(n); n->msg[0] = 0; return; }
        }
    }
    kstrcpy_n(n->msg, "not found", sizeof n->msg);
}

static void np_load(window_t *w, np_t *n, uint32_t dir, const char *name) {
    fs_dirent_t e;
    if (!fs_find(dir, name, &e) || e.is_dir || e.size >= CAP) { kstrcpy_n(n->msg, e.size >= CAP ? "file too big" : "cannot open", sizeof n->msg); return; }
    char *tmp = kmalloc(e.size + 1);
    if (!tmp) return;
    int got = fs_read_file(e.cluster, e.size, tmp, e.size), len = 0;
    for (int i = 0; i < got; i++) if (tmp[i] != '\r') tmp[len++] = tmp[i];      /* normalise CRLF */
    ued_set_text(n->ed, tmp, len);
    kfree(tmp);
    n->dir = dir; kstrcpy_n(n->name, name, sizeof n->name); n->top = 0; n->msg[0] = 0;
    ksnprintf(w->title, sizeof w->title, "Notepad - %s", name);
}
static void np_opened(window_t *w, uint32_t dir, const char *name) { np_load(w, w->priv, dir, name); }
static void np_saved_as(window_t *w, uint32_t dir, const char *name) {
    np_t *n = w->priv;
    n->dir = dir; kstrcpy_n(n->name, name, sizeof n->name);
    np_save(n);
    ksnprintf(w->title, sizeof w->title, "Notepad - %s", name);
}

static void act(window_t *w, np_t *n, int id) {
    ued_t *e = n->ed;
    n->msg[0] = 0;
    switch (id) {
    case M_NEW: ued_set_text(e, "", 0); n->name[0] = 0; n->top = 0; break;
    case M_OPEN: ui_filedlg(w->x + 40, w->y + 40, false, n->dir, NULL, w, np_opened); break;
    case M_SAVE: if (n->name[0]) np_save(n); else ui_filedlg(w->x + 40, w->y + 40, true, n->dir, "NOTE.TXT", w, np_saved_as); break;
    case M_SAVEAS: ui_filedlg(w->x + 40, w->y + 40, true, n->dir, n->name[0] ? n->name : "NOTE.TXT", w, np_saved_as); break;
    case M_UNDO: ued_undo(e); break;
    case M_REDO: ued_redo(e); break;
    case M_CUT: ued_key(e, KEY_CTRL | 'x', 1); break;
    case M_COPY: ued_key(e, KEY_CTRL | 'c', 1); break;
    case M_PASTE: ued_key(e, KEY_CTRL | 'v', 1); break;
    case M_ALL: ued_select_all(e); break;
    case M_FIND: n->find_open = true; n->find.focus = true; break;
    case M_NEXT: find_next(n); break;
    case M_AI: {                                           /* selected text (or the whole note) goes to Friday AI; the answer replaces the selection / is added at the end */
        if (n->ai_wait) { kstrcpy_n(n->msg, "AI is busy...", sizeof n->msg); break; }
        static char prompt[3600];
        int sa, sb; bool sel = ued_selection(e, &sa, &sb);
        if (!sel) { sa = 0; sb = e->len; }
        if (sb - sa > 2500) sb = sa + 2500;
        if (sb <= sa) { kstrcpy_n(n->msg, "write something first", sizeof n->msg); break; }
        int pl = ksnprintf(prompt, sizeof prompt, "The user is in a plain-text editor and sent you the text below. If it is an instruction or a question, answer it; if it is draft text, improve it. Reply with only the resulting text, no commentary.\n---\n");
        memcpy(prompt + pl, e->buf + sa, (size_t)(sb - sa)); prompt[pl + sb - sa] = 0;
        for (char *c = prompt + pl; *c; c++) if ((unsigned char)*c >= 127) *c = '?';
        if (ai_async_start(n, prompt)) { n->ai_wait = true; n->ai_sel = sel; n->ai_a = sa; n->ai_b = sb; kstrcpy_n(n->msg, "asking Friday AI...", sizeof n->msg); }
        else kstrcpy_n(n->msg, "AI busy / not set up", sizeof n->msg);
        break;
    }
    }
    scroll_to_caret(n);
}

static void np_draw(window_t *w, int cx, int cy) {
    np_t *n = w->priv;
    ued_t *e = n->ed;
    int rows = rows_of(n), cols = cols_of(n), ty = text_y(n);
    gfx_fill_rect(cx, cy, n->cw, n->ch, 0x00FFFFFF);

    /* selection background and text */
    int sa, sb; bool has = ued_selection(e, &sa, &sb);
    int row = 0, col = 0, crow, ccol;
    ued_rc(e, e->caret, &crow, &ccol);
    for (int i = 0; i < e->len; i++) {
        if (row >= n->top + rows) break;
        bool vis = row >= n->top && col < cols;
        int px = cx + TX + col * 8, py = cy + ty + (row - n->top) * 16;
        bool selected = has && i >= sa && i < sb;
        char ch = e->buf[i];
        if (ch == '\n') {
            if (selected && vis) gfx_fill_rect(px, py, 5, 16, 0x00B8D4FF);
            row++; col = 0; continue;
        }
        if (vis) {
            if (selected) gfx_fill_rect(px, py, 8, 16, 0x00B8D4FF);
            gfx_draw_char(px, py, ch, COL_INK, GFX_TRANSPARENT);
        }
        col++;
    }
    if (!n->find.focus && (ticks / 50) % 2 == 0 && crow >= n->top && crow < n->top + rows && ccol < cols)
        gfx_fill_rect(cx + TX + ccol * 8, cy + ty + (crow - n->top) * 16 + 1, 2, 15, COL_ACC);

    /* scrollbar */
    n->sb.x = n->cw - SBW; n->sb.y = UI_MENU_H + (n->find_open ? FINDH : 0); n->sb.h = n->ch - n->sb.y - STATH;
    n->sb.total = ued_rows(e); n->sb.view = rows; n->sb.pos = n->top;
    ui_vscroll_t sbc = n->sb; sbc.x += cx; sbc.y += cy;
    ui_vscroll_draw(&sbc);

    /* find bar */
    if (n->find_open) {
        gfx_fill_rect(cx, cy + UI_MENU_H, n->cw, FINDH, COL_WIN);
        gfx_fill_rect(cx, cy + UI_MENU_H + FINDH - 1, n->cw, 1, COL_LINE);
        gfx_text(&font_ui, cx + 8, cy + UI_MENU_H + 9, "Find", COL_INK2);
        ui_field_draw(&n->find, cx + 48, cy + UI_MENU_H + 4, 200, 26);
        ui_button(cx + 256, cy + UI_MENU_H + 4, 64, 26, "Next", true, false);
        ui_button(cx + 326, cy + UI_MENU_H + 4, 26, 26, "x", false, false);
    }

    /* status bar */
    int sy = cy + n->ch - STATH;
    gfx_fill_rect(cx, sy, n->cw, STATH, COL_SIDEBAR);
    gfx_fill_rect(cx, sy, n->cw, 1, COL_LINE);
    char st[80];
    ksnprintf(st, sizeof st, "%s%s    Ln %d, Col %d    %d chars", n->name[0] ? n->name : "(new file)", e->modified ? " *" : "", crow + 1, ccol + 1, e->len);
    gfx_text(&font_sm, cx + 8, sy + 4, st, COL_INK2);
    if (n->msg[0]) gfx_text(&font_sm, cx + n->cw - 12 - gfx_text_w(&font_sm, n->msg), sy + 4, n->msg, COL_ORANGE);

    ui_menubar_draw(&n->bar, cx, cy, n->cw);                 /* last: the open menu overlaps everything */
}

static void np_key(window_t *w, int ch) {
    np_t *n = w->priv;
    n->msg[0] = 0;
    if (n->bar.open >= 0) { if (ch == 27) n->bar.open = -1; return; }
    if (ch & KEY_CTRL) {
        int l = ch & 0xFF;
        if (l == 's') { act(w, n, M_SAVE); return; }
        if (l == 'o') { act(w, n, M_OPEN); return; }
        if (l == 'f') { act(w, n, M_FIND); return; }
        if (l == 'j') { act(w, n, M_AI); return; }
    }
    if (n->find_open && n->find.focus) {
        if (ch == 27) { n->find_open = false; n->find.focus = false; return; }
        if (ch == '\n') { find_next(n); return; }
        ui_field_key(&n->find, ch);
        return;
    }
    ued_key(n->ed, ch, rows_of(n));
    scroll_to_caret(n);
}

static void np_mouse(window_t *w, int lx, int ly, int buttons, int ev) {
    np_t *n = w->priv;
    int r = ui_menubar_mouse(&n->bar, lx, ly, buttons, ev);
    if (r >= 0) { act(w, n, r); return; }
    if (r == -2) return;
    if (ui_vscroll_mouse(&n->sb, lx, ly, buttons, ev)) { n->top = n->sb.pos; return; }
    if (ev == 2 || !(buttons & 1)) { n->dragging = false; return; }
    if (n->find_open && ly >= UI_MENU_H && ly < UI_MENU_H + FINDH) {
        if (ev != 1) return;
        n->find.focus = ui_hit(48, UI_MENU_H + 4, 200, 26, lx, ly);
        if (n->find.focus) ui_field_click(&n->find, 48, lx);
        if (ui_hit(256, UI_MENU_H + 4, 64, 26, lx, ly)) find_next(n);
        if (ui_hit(326, UI_MENU_H + 4, 26, 26, lx, ly)) { n->find_open = false; n->find.focus = false; }
        return;
    }
    if (ev == 1) { if (ly < text_y(n) - 4 || ly >= n->ch - STATH) return; n->dragging = true; n->find.focus = false; }
    else if (!n->dragging) return;
    int row = n->top + (ly - text_y(n)) / 16;
    int col = (lx - TX + 4) / 8;
    ued_click(n->ed, row, col, ev == 0 || kbd_shift_down());
    scroll_to_caret(n);
}

static void np_wheel(window_t *w, int dz) {
    np_t *n = w->priv;
    n->top += dz * 3;
    int max = ued_rows(n->ed) - 1;
    if (n->top > max) n->top = max;
    if (n->top < 0) n->top = 0;
}

static bool np_poll(window_t *w) {
    np_t *n = w->priv;
    if (!n->ai_wait) return false;
    static char out[5000];
    int r = ai_async_poll(n, out, (int)sizeof out);
    if (r == 0) return false;
    n->ai_wait = false;
    if (r == 2) { kstrcpy_n(n->msg, "AI request lost", sizeof n->msg); return true; }
    if (r < 0) { kstrcpy_n(n->msg, "AI: see Friday AI app", sizeof n->msg); notify("Friday AI", out); return true; }
    ued_t *e = n->ed;
    if (n->ai_sel) { int a = n->ai_a < e->len ? n->ai_a : e->len, b = n->ai_b < e->len ? n->ai_b : e->len; e->anchor = a; e->caret = b; }
    else { e->anchor = e->caret = e->len; ued_insert(e, "\n\n", 2); }
    ued_insert(e, out, (int)kstrlen(out));
    kstrcpy_n(n->msg, "AI answer inserted (Ctrl+Z undoes)", sizeof n->msg);
    scroll_to_caret(n);
    return true;
}

static void np_resize(window_t *w, int cw, int ch) {
    np_t *n = w->priv;
    n->cw = cw; n->ch = ch;
    scroll_to_caret(n);
}

static void np_destroy(window_t *w) {
    np_t *n = w->priv;
    ued_free(n->ed);
}

window_t *app_notepad(int x, int y, uint32_t dir, const char *name) {
    window_t *w = kzalloc(sizeof *w);
    np_t *n = kzalloc(sizeof *n);
    ued_t *ed = ued_new(CAP);
    if (!w || !n || !ed) { kfree(w); kfree(n); ued_free(ed); return NULL; }

    n->ed = ed; n->cw = 560; n->ch = 380;
    n->dir = dir;
    n->bar.menus = menus; n->bar.nmenus = 2; n->bar.open = -1; n->bar.hot = -1;
    if (name) {
        kstrcpy_n(n->name, name, sizeof n->name);
        fs_dirent_t e;
        if (fs_find(dir, name, &e) && !e.is_dir && e.size < CAP) {
            char *tmp = kmalloc(e.size + 1);
            if (tmp) {
                int got = fs_read_file(e.cluster, e.size, tmp, e.size);
                int len = 0;
                for (int i = 0; i < got; i++) if (tmp[i] != '\r') tmp[len++] = tmp[i];      /* normalise CRLF */
                ued_set_text(ed, tmp, len);
                kfree(tmp);
            }
        }
    }
    w->x = x; w->y = y; w->w = n->cw + 2; w->h = n->ch + TITLE_H + 1;
    ksnprintf(w->title, sizeof w->title, "Notepad%s%s", name ? " - " : "", name ? name : "");
    w->draw = np_draw; w->key = np_key; w->mouse = np_mouse; w->wheel = np_wheel; w->destroy = np_destroy; w->poll = np_poll; w->resize = np_resize; w->minw = 380; w->minh = 220; w->want_hover = true;
    w->priv = n;
    return w;
}
