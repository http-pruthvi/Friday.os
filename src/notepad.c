#include "kernel.h"

/* Notepad: plain-text editor. Click to place the caret, type, wheel/arrows to move,
 * "Save" (mouse) writes the file back to disk. Long lines are clipped, not wrapped. */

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
    char *buf;
    int  len, caret, top, want_col;
    bool modified;
    char msg[40];
    int cw, ch;
} np_t;

static int line_start(const np_t *n, int i) { while (i > 0 && n->buf[i - 1] != '\n') i--; return i; }
static int line_end(const np_t *n, int i)   { while (i < n->len && n->buf[i] != '\n') i++; return i; }

static void caret_rc(const np_t *n, int *row, int *col) {
    int r = 0, c = 0;
    for (int i = 0; i < n->caret; i++) {
        if (n->buf[i] == '\n') { r++; c = 0; } else c++;
    }
    *row = r; *col = c;
}

static int total_rows(const np_t *n) {
    int r = 1;
    for (int i = 0; i < n->len; i++) if (n->buf[i] == '\n') r++;
    return r;
}

static void scroll_to_caret(np_t *n) {
    int r, c;
    caret_rc(n, &r, &c);
    if (r < n->top) n->top = r;
    if (r >= n->top + ROWS) n->top = r - ROWS + 1;
}

static void insert(np_t *n, char ch) {
    if (n->len >= CAP - 1) return;
    for (int i = n->len; i > n->caret; i--) n->buf[i] = n->buf[i - 1];
    n->buf[n->caret++] = ch;
    n->len++;
    n->modified = true;
}

static void erase_at(np_t *n, int pos) {
    if (pos < 0 || pos >= n->len) return;
    for (int i = pos; i < n->len - 1; i++) n->buf[i] = n->buf[i + 1];
    n->len--;
    n->modified = true;
}

static void np_draw(window_t *w, int cx, int cy) {
    np_t *n = w->priv;
    gfx_fill_rect(cx, cy, NW, NH, 0x00FFFFFF);

    /* toolbar */
    gfx_fill_rect(cx, cy, NW, 32, COL_SIDEBAR);
    gfx_fill_rect(cx, cy + 31, NW, 1, COL_LINE);
    gfx_rrect(cx + 6, cy + 4, 64, 24, 7, n->modified ? COL_BLUE : COL_GREEN, 255);
    gfx_text_c(&font_ub, cx + 38, cy + 8, "Save", 0x00FFFFFF);
    char title[40];
    ksnprintf(title, sizeof title, "%s%s", n->name[0] ? n->name : "(new file)", n->modified ? " *" : "");
    gfx_text(&font_ui, cx + 84, cy + 8, title, COL_INK);
    if (n->msg[0]) gfx_text(&font_ui, cx + NW - 10 - gfx_text_w(&font_ui, n->msg), cy + 8, n->msg, COL_ORANGE);

    /* text */
    int row = 0, col = 0, crow, ccol;
    caret_rc(n, &crow, &ccol);
    for (int i = 0; i < n->len; i++) {
        char ch = n->buf[i];
        if (ch == '\n') { row++; col = 0; continue; }
        if (row >= n->top && row < n->top + ROWS && col < COLS)
            gfx_draw_char(cx + TX + col * 8, cy + TY + (row - n->top) * 16, ch, COL_INK, GFX_TRANSPARENT);
        col++;
        if (row >= n->top + ROWS) break;
    }
    if ((ticks / 50) % 2 == 0 && crow >= n->top && crow < n->top + ROWS && ccol < COLS)
        gfx_fill_rect(cx + TX + ccol * 8, cy + TY + (crow - n->top) * 16 + 1, 2, 15, COL_BLUE);
}

static void np_key(window_t *w, int ch) {
    np_t *n = w->priv;
    n->msg[0] = 0;
    int r, c;
    switch (ch) {
    case '\b':      if (n->caret > 0) { n->caret--; erase_at(n, n->caret); } break;
    case KEY_DEL:   erase_at(n, n->caret); break;
    case '\n':      insert(n, '\n'); break;
    case '\t':      for (int k = 0; k < 4; k++) insert(n, ' '); break;
    case KEY_LEFT:  if (n->caret > 0) n->caret--; break;
    case KEY_RIGHT: if (n->caret < n->len) n->caret++; break;
    case KEY_HOME:  n->caret = line_start(n, n->caret); break;
    case KEY_END:   n->caret = line_end(n, n->caret); break;
    case KEY_UP: case KEY_DOWN: case KEY_PGUP: case KEY_PGDN: {
        caret_rc(n, &r, &c);
        n->want_col = c;
        int steps = (ch == KEY_PGUP || ch == KEY_PGDN) ? ROWS : 1;
        for (int s = 0; s < steps; s++) {
            if (ch == KEY_UP || ch == KEY_PGUP) {
                int ls = line_start(n, n->caret);
                if (ls == 0) break;
                int ps = line_start(n, ls - 1), pe = ls - 1;
                n->caret = ps + n->want_col < pe ? ps + n->want_col : pe;
            } else {
                int le = line_end(n, n->caret);
                if (le >= n->len) break;
                int ns = le + 1, ne = line_end(n, ns);
                n->caret = ns + n->want_col < ne ? ns + n->want_col : ne;
            }
        }
        break;
    }
    default:
        if (ch >= 32 && ch < 127) insert(n, (char)ch);
    }
    scroll_to_caret(n);
}

static void np_save(np_t *n) {
    if (!n->name[0]) kstrcpy_n(n->name, "UNTITLED.TXT", sizeof n->name);
    if (fs_write_file(n->dir, n->name, n->buf, (uint32_t)n->len)) { n->modified = false; kstrcpy_n(n->msg, "saved", sizeof n->msg); }
    else kstrcpy_n(n->msg, "SAVE FAILED", sizeof n->msg);
}

static void np_mouse(window_t *w, int lx, int ly, int buttons, int ev) {
    np_t *n = w->priv;
    (void)buttons;
    if (ev != 1) return;
    if (ly < 32) {
        if (lx >= 6 && lx < 70 && ly >= 4 && ly < 28) np_save(n);
        return;
    }
    if (ly < TY) return;
    int row = n->top + (ly - TY) / 16;
    int col = (lx - TX) / 8;
    if (col < 0) col = 0;
    int i = 0, r = 0;
    while (r < row && i < n->len) { if (n->buf[i] == '\n') r++; i++; }
    if (r < row) { n->caret = n->len; return; }          /* below the last line */
    int e = line_end(n, i);
    n->caret = i + col < e ? i + col : e;
    n->want_col = col;
}

static void np_wheel(window_t *w, int dz) {
    np_t *n = w->priv;
    n->top += dz * 3;
    int max = total_rows(n) - 1;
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
    kfree(n->buf);
}

window_t *app_notepad(int x, int y, uint32_t dir, const char *name) {
    window_t *w = kzalloc(sizeof *w);
    np_t *n = kzalloc(sizeof *n);
    char *buf = kzalloc(CAP);
    if (!w || !n || !buf) { kfree(w); kfree(n); kfree(buf); return NULL; }

    n->buf = buf; n->cw = 560; n->ch = 380;
    n->dir = dir;
    if (name) {
        kstrcpy_n(n->name, name, sizeof n->name);
        fs_dirent_t e;
        if (fs_find(dir, name, &e) && !e.is_dir && e.size < CAP) {
            int got = fs_read_file(e.cluster, e.size, buf, CAP - 1);
            n->len = got > 0 ? got : 0;
            for (int i = 0; i < n->len; i++)                 /* normalise CRLF and tabs */
                if (buf[i] == '\r') { for (int k = i; k < n->len - 1; k++) buf[k] = buf[k + 1]; n->len--; i--; }
        }
    }
    w->x = x; w->y = y; w->w = NW + 2; w->h = NH + TITLE_H + 1;
    ksnprintf(w->title, sizeof w->title, "Notepad%s%s", name ? " - " : "", name ? name : "");
    w->draw = np_draw; w->key = np_key; w->mouse = np_mouse; w->wheel = np_wheel; w->destroy = np_destroy; w->resize = np_resize; w->minw = 320; w->minh = 200;
    w->priv = n;
    return w;
}
