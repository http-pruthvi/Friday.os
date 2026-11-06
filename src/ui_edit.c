#include "ui.h"

ued_t *ued_new(int cap) {
    ued_t *e = kzalloc(sizeof *e);
    if (!e) return NULL;
    e->buf = kzalloc((size_t)cap);
    if (!e->buf) { kfree(e); return NULL; }
    e->cap = cap;
    return e;
}

static void op_free(ued_op_t *o) { if (o->del) kfree(o->del); if (o->ins) kfree(o->ins); o->del = o->ins = NULL; o->del_len = o->ins_len = 0; }
static void stack_clear(ued_op_t *s, int *n) { for (int i = 0; i < *n; i++) op_free(&s[i]); *n = 0; }

void ued_free(ued_t *e) {
    if (!e) return;
    stack_clear(e->undo, &e->nundo); stack_clear(e->redo, &e->nredo);
    kfree(e->buf); kfree(e);
}

static char *dup(const char *s, int n) {
    char *d = kmalloc((size_t)(n > 0 ? n : 1));
    if (d && n > 0) memcpy(d, s, (size_t)n);
    return d;
}

/* raw replace of [pos,pos+dl) by s[0..il) without recording undo */
static bool raw_replace(ued_t *e, int pos, int dl, const char *s, int il) {
    if (pos < 0 || dl < 0 || pos + dl > e->len || e->len - dl + il >= e->cap) return false;
    memmove(e->buf + pos + il, e->buf + pos + dl, (size_t)(e->len - pos - dl));
    if (il) memcpy(e->buf + pos, s, (size_t)il);
    e->len += il - dl;
    e->buf[e->len] = 0;
    e->modified = true;
    return true;
}

static void push_undo(ued_t *e, int pos, const char *del, int dl, const char *ins, int il) {
    stack_clear(e->redo, &e->nredo);
    /* merge a run of single typed characters (no newline) into one undo step */
    if (e->nundo && dl == 0 && il == 1 && ins[0] != '\n' && ins[0] != ' ') {
        ued_op_t *p = &e->undo[e->nundo - 1];
        if (p->del_len == 0 && p->ins_len > 0 && p->ins_len < 64 && p->pos + p->ins_len == pos && p->ins[p->ins_len - 1] != '\n') {
            char *n = kmalloc((size_t)p->ins_len + 1);
            if (n) { memcpy(n, p->ins, (size_t)p->ins_len); n[p->ins_len] = ins[0]; kfree(p->ins); p->ins = n; p->ins_len++; return; }
        }
    }
    if (e->nundo == UED_UNDO_MAX) { op_free(&e->undo[0]); memmove(&e->undo[0], &e->undo[1], sizeof(ued_op_t) * (UED_UNDO_MAX - 1)); e->nundo--; }
    ued_op_t *o = &e->undo[e->nundo++];
    o->pos = pos; o->del_len = dl; o->ins_len = il;
    o->del = dl ? dup(del, dl) : NULL; o->ins = il ? dup(ins, il) : NULL;
}

bool ued_selection(const ued_t *e, int *a, int *b) {
    if (e->anchor == e->caret) return false;
    *a = e->anchor < e->caret ? e->anchor : e->caret;
    *b = e->anchor < e->caret ? e->caret : e->anchor;
    return true;
}

/* replace [pos,pos+dl) with s, recording undo; caret ends after the inserted text */
static void edit(ued_t *e, int pos, int dl, const char *s, int il) {
    char *old = dl ? dup(e->buf + pos, dl) : NULL;
    if (dl && !old) return;
    if (!raw_replace(e, pos, dl, s, il)) { if (old) kfree(old); return; }
    push_undo(e, pos, old, dl, s, il);
    if (old) kfree(old);
    e->caret = e->anchor = pos + il;
}

void ued_insert(ued_t *e, const char *s, int n) {
    int a, b;
    if (n < 0) n = 0;
    if (ued_selection(e, &a, &b)) edit(e, a, b - a, s, n);
    else edit(e, e->caret, 0, s, n);
}

void ued_set_text(ued_t *e, const char *s, int n) {
    stack_clear(e->undo, &e->nundo); stack_clear(e->redo, &e->nredo);
    if (n > e->cap - 1) n = e->cap - 1;
    if (n < 0) n = 0;
    if (n) memcpy(e->buf, s, (size_t)n);
    e->len = n; e->buf[n] = 0;
    e->caret = e->anchor = 0; e->want_col = 0; e->modified = false;
}

void ued_select_all(ued_t *e) { e->anchor = 0; e->caret = e->len; }

void ued_undo(ued_t *e) {
    if (!e->nundo) return;
    ued_op_t o = e->undo[--e->nundo];                    /* ownership moves to the redo stack */
    raw_replace(e, o.pos, o.ins_len, o.del, o.del_len);
    e->caret = e->anchor = o.pos + o.del_len;
    if (e->nredo == UED_UNDO_MAX) { op_free(&e->redo[0]); memmove(&e->redo[0], &e->redo[1], sizeof(ued_op_t) * (UED_UNDO_MAX - 1)); e->nredo--; }
    e->redo[e->nredo++] = o;
}

void ued_redo(ued_t *e) {
    if (!e->nredo) return;
    ued_op_t o = e->redo[--e->nredo];
    raw_replace(e, o.pos, o.del_len, o.ins, o.ins_len);
    e->caret = e->anchor = o.pos + o.ins_len;
    e->undo[e->nundo++] = o;                              /* nundo < MAX because an undo preceded this */
}

static int line_start(const ued_t *e, int i) { while (i > 0 && e->buf[i - 1] != '\n') i--; return i; }
static int line_end(const ued_t *e, int i)   { while (i < e->len && e->buf[i] != '\n') i++; return i; }

void ued_rc(const ued_t *e, int pos, int *row, int *col) {
    int r = 0, c = 0;
    for (int i = 0; i < pos && i < e->len; i++) { if (e->buf[i] == '\n') { r++; c = 0; } else c++; }
    *row = r; *col = c;
}
int ued_rows(const ued_t *e) { int r = 1; for (int i = 0; i < e->len; i++) if (e->buf[i] == '\n') r++; return r; }
int ued_pos(const ued_t *e, int row, int col) {
    int i = 0, r = 0;
    if (col < 0) col = 0;
    while (r < row && i < e->len) { if (e->buf[i] == '\n') r++; i++; }
    if (r < row) return e->len;
    int le = line_end(e, i);
    return i + col < le ? i + col : le;
}

void ued_click(ued_t *e, int row, int col, bool extend) {
    e->caret = ued_pos(e, row < 0 ? 0 : row, col);
    if (!extend) e->anchor = e->caret;
    int r, c; ued_rc(e, e->caret, &r, &c); e->want_col = c;
}

static void del_selection(ued_t *e) { int a, b; if (ued_selection(e, &a, &b)) edit(e, a, b - a, NULL, 0); }

static void do_copy(ued_t *e) { int a, b; if (ued_selection(e, &a, &b)) clip_set(e->buf + a, b - a); }

static bool key_inner(ued_t *e, int ch, int page_rows) {
    bool sel = kbd_shift_down();                          /* Shift+movement extends the selection */
    int r, c;
    if (ch & KEY_CTRL) {
        switch (ch & 0xFF) {
        case 'a': ued_select_all(e); return true;
        case 'c': do_copy(e); return true;
        case 'x': do_copy(e); del_selection(e); return true;
        case 'v': { int n; const char *t = clip_get(&n); if (n) ued_insert(e, t, n); return true; }
        case 'z': ued_undo(e); return true;
        case 'y': ued_redo(e); return true;
        default: return false;
        }
    }
    switch (ch) {
    case '\b': { int a, b; if (ued_selection(e, &a, &b)) del_selection(e); else if (e->caret > 0) edit(e, e->caret - 1, 1, NULL, 0); return true; }
    case KEY_DEL: { int a, b; if (ued_selection(e, &a, &b)) del_selection(e); else if (e->caret < e->len) edit(e, e->caret, 1, NULL, 0); return true; }
    case '\n': ued_insert(e, "\n", 1); return true;
    case '\t': ued_insert(e, "    ", 4); return true;
    case KEY_LEFT:  if (e->caret > 0) e->caret--; goto moved;
    case KEY_RIGHT: if (e->caret < e->len) e->caret++; goto moved;
    case KEY_HOME:  e->caret = line_start(e, e->caret); goto moved;
    case KEY_END:   e->caret = line_end(e, e->caret); goto moved;
    case KEY_UP: case KEY_DOWN: case KEY_PGUP: case KEY_PGDN: {
        ued_rc(e, e->caret, &r, &c);
        int want = e->want_col;
        int steps = (ch == KEY_PGUP || ch == KEY_PGDN) ? (page_rows > 0 ? page_rows : 10) : 1;
        int tr = r + ((ch == KEY_UP || ch == KEY_PGUP) ? -steps : steps);
        if (tr < 0) { e->caret = 0; } else if (tr >= ued_rows(e)) { e->caret = e->len; } else e->caret = ued_pos(e, tr, want);
        if (!sel) e->anchor = e->caret;
        return true;                                       /* want_col is kept */
    }
    default:
        if (ch >= 32 && ch < 127) { char k = (char)ch; ued_insert(e, &k, 1); return true; }
        return false;
    }
moved:
    if (!sel) e->anchor = e->caret;
    ued_rc(e, e->caret, &r, &c); e->want_col = c;
    return true;
}

bool ued_key(ued_t *e, int ch, int page_rows) {
    bool ok = key_inner(e, ch, page_rows);
    if (ok && ch != KEY_UP && ch != KEY_DOWN && ch != KEY_PGUP && ch != KEY_PGDN) { int r, c; ued_rc(e, e->caret, &r, &c); e->want_col = c; }
    return ok;
}
