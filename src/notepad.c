#include "ui.h"

/* Notepad: plain-text editor on the shared text engine (ui_edit.c): selection (mouse drag / Shift+arrows),
 * Ctrl+A/C/X/V/Z/Y/S, undo/redo. Long lines are clipped, not wrapped. */

#define NW     (n->cw)
#define NH     (n->ch)
#define COLS   ((n->cw - 2 * TX) / 8)
#define ROWS   ((n->ch - TY - 4) / 16)
#define TX     8
#define TY     38
#define CAP    32768

typedef struct {
    uint32_t dir;
    char name[16];
    ued_t *ed;
    int  top;
    char msg[40];
    int cw, ch;
    bool dragging;
} np_t;

static void scroll_to_caret(np_t *n) {
    int r, c;
    ued_rc(n->ed, n->ed->caret, &r, &c);
    if (r < n->top) n->top = r;
    if (r >= n->top + ROWS) n->top = r - ROWS + 1;
}

static void np_draw(window_t *w, int cx, int cy) {
    np_t *n = w->priv;
    ued_t *e = n->ed;
    gfx_fill_rect(cx, cy, NW, NH, 0x00FFFFFF);

    /* toolbar */
    gfx_fill_rect(cx, cy, NW, 32, COL_SIDEBAR);
    gfx_fill_rect(cx, cy + 31, NW, 1, COL_LINE);
    gfx_rrect(cx + 6, cy + 4, 64, 24, 7, e->modified ? COL_BLUE : COL_GREEN, 255);
    gfx_text_c(&font_ub, cx + 38, cy + 8, "Save", 0x00FFFFFF);
    char title[40];
    ksnprintf(title, sizeof title, "%s%s", n->name[0] ? n->name : "(new file)", e->modified ? " *" : "");
    gfx_text(&font_ui, cx + 84, cy + 8, title, COL_INK);
    if (n->msg[0]) gfx_text(&font_ui, cx + NW - 10 - gfx_text_w(&font_ui, n->msg), cy + 8, n->msg, COL_ORANGE);

    /* selection background first, then text */
    int sa, sb; bool has = ued_selection(e, &sa, &sb);
    int row = 0, col = 0, crow, ccol;
    ued_rc(e, e->caret, &crow, &ccol);
    for (int i = 0; i <= e->len; i++) {
        bool vis = row >= n->top && row < n->top + ROWS && col < COLS;
        int px = cx + TX + col * 8, py = cy + TY + (row - n->top) * 16;
        bool selected = has && i >= sa && i < sb;
        if (i == e->len) break;
        char ch = e->buf[i];
        if (ch == '\n') {
            if (selected && row >= n->top && row < n->top + ROWS && col < COLS) gfx_fill_rect(px, py, 5, 16, 0x00B8D4FF);   /* selected line break */
            row++; col = 0; if (row >= n->top + ROWS) break; continue;
        }
        if (vis) {
            if (selected) gfx_fill_rect(px, py, 8, 16, 0x00B8D4FF);
            gfx_draw_char(px, py, ch, COL_INK, GFX_TRANSPARENT);
        }
        col++;
    }
    if ((ticks / 50) % 2 == 0 && crow >= n->top && crow < n->top + ROWS && ccol < COLS)
        gfx_fill_rect(cx + TX + ccol * 8, cy + TY + (crow - n->top) * 16 + 1, 2, 15, COL_BLUE);
}

static void np_save(np_t *n) {
    if (!n->name[0]) kstrcpy_n(n->name, "UNTITLED.TXT", sizeof n->name);
    if (fs_write_file(n->dir, n->name, n->ed->buf, (uint32_t)n->ed->len)) { n->ed->modified = false; kstrcpy_n(n->msg, "saved", sizeof n->msg); }
    else kstrcpy_n(n->msg, "SAVE FAILED", sizeof n->msg);
}

static void np_key(window_t *w, int ch) {
    np_t *n = w->priv;
    n->msg[0] = 0;
    if ((ch & KEY_CTRL) && (ch & 0xFF) == 's') { np_save(n); return; }
    ued_key(n->ed, ch, ROWS);
    scroll_to_caret(n);
}

static void np_mouse(window_t *w, int lx, int ly, int buttons, int ev) {
    np_t *n = w->priv;
    if (ev == 2 || !(buttons & 1)) { n->dragging = false; return; }
    if (ev == 1 && ly < 32) {
        if (lx >= 6 && lx < 70 && ly >= 4 && ly < 28) np_save(n);
        return;
    }
    if (ev == 1) { if (ly < TY) return; n->dragging = true; }
    else if (!n->dragging) return;
    int row = n->top + (ly - TY) / 16;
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
    w->x = x; w->y = y; w->w = NW + 2; w->h = NH + TITLE_H + 1;
    ksnprintf(w->title, sizeof w->title, "Notepad%s%s", name ? " - " : "", name ? name : "");
    w->draw = np_draw; w->key = np_key; w->mouse = np_mouse; w->wheel = np_wheel; w->destroy = np_destroy; w->resize = np_resize; w->minw = 320; w->minh = 200;
    w->priv = n;
    return w;
}
