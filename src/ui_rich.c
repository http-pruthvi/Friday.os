#include "rich.h"

const uint32_t RD_PALETTE[16] = { 0x001D1D1F, 0x00D70015, 0x00FF9500, 0x00248A3D, 0x000A84FF, 0x007D3CC4, 0x006E6E73, 0x00000000,
                                  0x00FFFFFF, 0x008B4513, 0x00FF2D95, 0x0000A5A5, 0x005E5CE6, 0x00B58900, 0x0034C759, 0x008E8E93 };
static const uint32_t HI_COL[8] = { 0, 0x00FFF176, 0x00A5D6A7, 0x0080DEEA, 0x00F8BBD0, 0x00FFCC80, 0x00D0D0D5, 0x00EF9A9A };

#define LIST_PX 24
#define PARA_GAP 6

/* ---------- storage ---------- */
static bool grow(rdoc_t *d, int need) {
    if (need <= d->cap) return true;
    int nc = d->cap ? d->cap : 1024;
    while (nc < need) nc *= 2;
    char *nt = kmalloc((size_t)nc); uint16_t *ns = kmalloc((size_t)nc * 2);
    if (!nt || !ns) { kfree(nt); kfree(ns); return false; }
    if (d->len) { memcpy(nt, d->t, (size_t)d->len); memcpy(ns, d->s, (size_t)d->len * 2); }
    kfree(d->t); kfree(d->s); d->t = nt; d->s = ns; d->cap = nc;
    return true;
}
static bool grow_pa(rdoc_t *d, int need) {
    if (need <= d->pacap) return true;
    int nc = d->pacap ? d->pacap : 64;
    while (nc < need) nc *= 2;
    rpara_t *np = kmalloc((size_t)nc * sizeof(rpara_t));
    if (!np) return false;
    if (d->npa) memcpy(np, d->pa, (size_t)d->npa * sizeof(rpara_t));
    kfree(d->pa); d->pa = np; d->pacap = nc;
    return true;
}

rdoc_t *rdoc_new(void) {
    rdoc_t *d = kzalloc(sizeof *d);
    if (!d) return NULL;
    if (!grow(d, 1024) || !grow_pa(d, 64)) { rdoc_free(d); return NULL; }
    d->npa = 1; d->pa[0] = (rpara_t){ 0, 0, 0 };
    d->cur = RS_DEFAULT; d->dirty = true; d->layout_w = 400;
    return d;
}

static void snap_free(rsnap_t *s) { kfree(s->t); kfree(s->s); kfree(s->pa); s->t = NULL; s->s = NULL; s->pa = NULL; }
void rdoc_free(rdoc_t *d) {
    if (!d) return;
    for (int i = 0; i < d->nundo; i++) snap_free(&d->undo[i]);
    for (int i = 0; i < d->nredo; i++) snap_free(&d->redo[i]);
    kfree(d->t); kfree(d->s); kfree(d->pa); kfree(d->ln); kfree(d);
}

static bool snap_take(const rdoc_t *d, rsnap_t *s) {
    s->t = kmalloc((size_t)d->len + 1); s->s = kmalloc((size_t)d->len * 2 + 2); s->pa = kmalloc((size_t)d->npa * sizeof(rpara_t));
    if (!s->t || !s->s || !s->pa) { snap_free(s); return false; }
    memcpy(s->t, d->t, (size_t)d->len); memcpy(s->s, d->s, (size_t)d->len * 2); memcpy(s->pa, d->pa, (size_t)d->npa * sizeof(rpara_t));
    s->len = d->len; s->npa = d->npa; s->caret = d->caret; s->anchor = d->anchor; s->cur = d->cur;
    return true;
}
static bool snap_apply(rdoc_t *d, const rsnap_t *s) {
    if (!grow(d, s->len + 1) || !grow_pa(d, s->npa)) return false;
    memcpy(d->t, s->t, (size_t)s->len); memcpy(d->s, s->s, (size_t)s->len * 2); memcpy(d->pa, s->pa, (size_t)s->npa * sizeof(rpara_t));
    d->len = s->len; d->npa = s->npa; d->caret = s->caret; d->anchor = s->anchor; d->cur = s->cur; d->dirty = true;
    return true;
}
static void stack_drop_oldest(rsnap_t *st, int *n) { snap_free(&st[0]); for (int i = 1; i < *n; i++) st[i - 1] = st[i]; (*n)--; }

/* group: 0 = always a new undo step, >0 = merge with the previous step of the same group while typing quickly */
static void begin_edit(rdoc_t *d, int group) {
    d->modified = true;
    for (int i = 0; i < d->nredo; i++) snap_free(&d->redo[i]);
    d->nredo = 0;
    if (group && group == d->last_group && ticks - d->last_t < 120 && d->nundo) { d->last_t = ticks; return; }
    int lim = d->len > 200000 ? 8 : RD_UNDO_MAX;
    while (d->nundo >= lim) stack_drop_oldest(d->undo, &d->nundo);
    if (snap_take(d, &d->undo[d->nundo])) d->nundo++;
    d->last_group = group; d->last_t = ticks;
}
void rdoc_undo(rdoc_t *d) {
    if (!d->nundo) return;
    rsnap_t cur;
    if (snap_take(d, &cur) && d->nredo < RD_UNDO_MAX) d->redo[d->nredo++] = cur; else snap_free(&cur);
    rsnap_t *s = &d->undo[--d->nundo];
    snap_apply(d, s); snap_free(s);
    d->last_group = 0; d->modified = true;
}
void rdoc_redo(rdoc_t *d) {
    if (!d->nredo) return;
    rsnap_t cur;
    if (snap_take(d, &cur) && d->nundo < RD_UNDO_MAX) d->undo[d->nundo++] = cur; else snap_free(&cur);
    rsnap_t *s = &d->redo[--d->nredo];
    snap_apply(d, s); snap_free(s);
    d->last_group = 0; d->modified = true;
}

/* ---------- basics ---------- */
static int para_of(const rdoc_t *d, int pos) { int p = 0; for (int i = 0; i < pos && i < d->len; i++) if (d->t[i] == '\n') p++; return p; }
static int para_start(const rdoc_t *d, int pos) { while (pos > 0 && d->t[pos - 1] != '\n') pos--; return pos; }
static int para_end(const rdoc_t *d, int pos) { while (pos < d->len && d->t[pos] != '\n') pos++; return pos; }

bool rdoc_selection(const rdoc_t *d, int *a, int *b) {
    if (d->caret == d->anchor) return false;
    if (a) *a = d->caret < d->anchor ? d->caret : d->anchor;
    if (b) *b = d->caret < d->anchor ? d->anchor : d->caret;
    return true;
}
static void sync_cur(rdoc_t *d) {
    if (d->caret > 0 && d->t[d->caret - 1] != '\n') d->cur = d->s[d->caret - 1];
    else if (d->caret < d->len) d->cur = d->s[d->caret];
}

/* raw edits (no undo, no selection handling); keep the paragraph array in step with the newlines */
static bool raw_insert(rdoc_t *d, int pos, const char *s, int n, const uint16_t *sty, uint16_t one) {
    if (n <= 0) return true;
    int nl = 0;
    for (int i = 0; i < n; i++) if (s[i] == '\n') nl++;
    if (!grow(d, d->len + n + 1) || !grow_pa(d, d->npa + nl)) return false;
    int p = para_of(d, pos);
    memmove(d->t + pos + n, d->t + pos, (size_t)(d->len - pos));
    memmove(d->s + pos + n, d->s + pos, (size_t)(d->len - pos) * 2);
    memcpy(d->t + pos, s, (size_t)n);
    for (int i = 0; i < n; i++) d->s[pos + i] = sty ? sty[i] : one;
    d->len += n;
    if (nl) {
        rpara_t base = d->pa[p];
        memmove(d->pa + p + 1 + nl, d->pa + p + 1, (size_t)(d->npa - p - 1) * sizeof(rpara_t));
        for (int k = 0; k < nl; k++) d->pa[p + 1 + k] = base;
        d->npa += nl;
    }
    d->dirty = true;
    return true;
}
static void raw_delete(rdoc_t *d, int a, int b) {
    if (b <= a) return;
    int nl = 0;
    for (int i = a; i < b; i++) if (d->t[i] == '\n') nl++;
    int p = para_of(d, a);
    memmove(d->t + a, d->t + b, (size_t)(d->len - b));
    memmove(d->s + a, d->s + b, (size_t)(d->len - b) * 2);
    d->len -= b - a;
    if (nl) {
        memmove(d->pa + p + 1, d->pa + p + 1 + nl, (size_t)(d->npa - p - 1 - nl) * sizeof(rpara_t));
        d->npa -= nl;
    }
    d->dirty = true;
}

void rdoc_clear(rdoc_t *d) {
    for (int i = 0; i < d->nundo; i++) snap_free(&d->undo[i]);
    for (int i = 0; i < d->nredo; i++) snap_free(&d->redo[i]);
    d->nundo = d->nredo = 0; d->len = 0; d->npa = 1; d->pa[0] = (rpara_t){ 0, 0, 0 };
    d->caret = d->anchor = 0; d->cur = RS_DEFAULT; d->dirty = true; d->modified = false; d->last_group = 0;
}
void rdoc_set_plain(rdoc_t *d, const char *s, int n) {
    rdoc_clear(d);
    for (int i = 0; i < n; i++) {
        char c = s[i];
        if (c == '\r') continue;
        if (c == '\t') { raw_insert(d, d->len, "    ", 4, NULL, RS_DEFAULT); continue; }
        if (c != '\n' && (c < 32 || c > 126)) c = '?';
        raw_insert(d, d->len, &c, 1, NULL, RS_DEFAULT);
    }
    d->caret = d->anchor = 0; d->modified = false;
}
int rdoc_plain(const rdoc_t *d, char *out, int max) {
    int n = d->len < max ? d->len : max;
    memcpy(out, d->t, (size_t)n);
    return n;
}

static void del_sel(rdoc_t *d) {
    int a, b;
    if (!rdoc_selection(d, &a, &b)) return;
    raw_delete(d, a, b);
    d->caret = d->anchor = a;
}

void rdoc_insert(rdoc_t *d, const char *s, int n) {
    begin_edit(d, 1);
    del_sel(d);
    int pos = d->caret;
    for (int i = 0; i < n; i++) {
        char c = s[i];
        if (c == '\r') continue;
        if (c == '\t') { raw_insert(d, pos, "    ", 4, NULL, d->cur); pos += 4; continue; }
        if (c != '\n' && (c < 32 || c > 126)) c = '?';
        if (!raw_insert(d, pos, &c, 1, NULL, d->cur)) break;
        pos++;
    }
    d->caret = d->anchor = pos;
}

/* ---------- clipboard (rich inside Friday, plain text for every other app) ---------- */
static char *rc_t; static uint16_t *rc_s; static int rc_n;
void rdoc_copy(rdoc_t *d, bool cut) {
    int a, b;
    if (!rdoc_selection(d, &a, &b)) return;
    kfree(rc_t); kfree(rc_s);
    rc_n = b - a; rc_t = kmalloc((size_t)rc_n + 1); rc_s = kmalloc((size_t)rc_n * 2 + 2);
    if (!rc_t || !rc_s) { kfree(rc_t); kfree(rc_s); rc_t = NULL; rc_s = NULL; rc_n = 0; return; }
    memcpy(rc_t, d->t + a, (size_t)rc_n); memcpy(rc_s, d->s + a, (size_t)rc_n * 2);
    clip_set(rc_t, rc_n);
    if (cut) { begin_edit(d, 0); del_sel(d); }
}
void rdoc_paste(rdoc_t *d) {
    int n; const char *c = clip_get(&n);
    if (n <= 0) return;
    begin_edit(d, 0);
    del_sel(d);
    if (rc_t && n == rc_n && !memcmp(c, rc_t, (size_t)n)) {            /* our own clip: keep formatting */
        raw_insert(d, d->caret, rc_t, rc_n, rc_s, 0);
        d->caret += rc_n;
    } else {
        int pos = d->caret;
        for (int i = 0; i < n; i++) {
            char ch = c[i];
            if (ch == '\r') continue;
            if (ch == '\t') { raw_insert(d, pos, "    ", 4, NULL, d->cur); pos += 4; continue; }
            if (ch != '\n' && (ch < 32 || ch > 126)) ch = '?';
            if (!raw_insert(d, pos, &ch, 1, NULL, d->cur)) break;
            pos++;
        }
        d->caret = pos;
    }
    d->anchor = d->caret; d->last_group = 0;
}
void rdoc_select_all(rdoc_t *d) { d->anchor = 0; d->caret = d->len; }

/* ---------- formatting ---------- */
rpara_t rdoc_para_at(const rdoc_t *d, int pos) { return d->pa[para_of(d, pos)]; }

bool rdoc_flag_active(const rdoc_t *d, int flag) {
    int a, b;
    if (rdoc_selection(d, &a, &b)) { for (int i = a; i < b; i++) if (d->t[i] != '\n' && !(d->s[i] & flag)) return false; return true; }
    return (d->cur & flag) != 0;
}
static void style_range(rdoc_t *d, int a, int b, uint16_t mask, uint16_t val) {
    for (int i = a; i < b; i++) d->s[i] = (uint16_t)((d->s[i] & ~mask) | val);
    d->dirty = true;
}
void rdoc_toggle(rdoc_t *d, int flag) {
    bool on = !rdoc_flag_active(d, flag);
    int a, b;
    if (rdoc_selection(d, &a, &b)) { begin_edit(d, 0); style_range(d, a, b, (uint16_t)flag, on ? (uint16_t)flag : 0); }
    d->cur = (uint16_t)((d->cur & ~flag) | (on ? flag : 0));
}
static void set_field(rdoc_t *d, uint16_t mask, uint16_t val) {
    int a, b;
    if (rdoc_selection(d, &a, &b)) { begin_edit(d, 0); style_range(d, a, b, mask, val); }
    d->cur = (uint16_t)((d->cur & ~mask) | val);
    d->dirty = true;
}
void rdoc_set_size(rdoc_t *d, int i) { if (i < 0) i = 0; if (i >= WF_SIZES) i = WF_SIZES - 1; set_field(d, 7 << 4, (uint16_t)(i << 4)); }
void rdoc_set_color(rdoc_t *d, int i) { set_field(d, 15 << 7, (uint16_t)((i & 15) << 7)); }
void rdoc_set_hi(rdoc_t *d, int i) { set_field(d, 7 << 11, (uint16_t)((i & 7) << 11)); }

static void para_range(const rdoc_t *d, int *p0, int *p1) {
    int a = d->caret < d->anchor ? d->caret : d->anchor, b = d->caret < d->anchor ? d->anchor : d->caret;
    *p0 = para_of(d, a); *p1 = para_of(d, b > a ? b - 1 : b);
}
void rdoc_set_align(rdoc_t *d, int al) { begin_edit(d, 0); int p0, p1; para_range(d, &p0, &p1); for (int p = p0; p <= p1; p++) d->pa[p].align = (uint8_t)al; d->dirty = true; }
void rdoc_set_list(rdoc_t *d, int l) {
    begin_edit(d, 0);
    int p0, p1; para_range(d, &p0, &p1);
    int nl = d->pa[p0].list == l ? RL_NONE : l;
    for (int p = p0; p <= p1; p++) d->pa[p].list = (uint8_t)nl;
    d->dirty = true;
}
void rdoc_indent(rdoc_t *d, int delta) {
    begin_edit(d, 0);
    int p0, p1; para_range(d, &p0, &p1);
    for (int p = p0; p <= p1; p++) { int v = d->pa[p].indent + delta; d->pa[p].indent = (uint8_t)(v < 0 ? 0 : v > 8 ? 8 : v); }
    d->dirty = true;
}

/* ---------- layout ---------- */
static int adv_of(uint16_t st, unsigned char c) {
    const font_t *f = wfont(st & 3, RS_SIZE(st));
    if (c < 32 || c > 126) c = '?';
    return f->glyphs[c - 32].adv;
}
static bool add_line(rdoc_t *d, rline_t l) {
    if (d->nln >= d->lncap) {
        int nc = d->lncap ? d->lncap * 2 : 256;
        rline_t *n = kmalloc((size_t)nc * sizeof(rline_t));
        if (!n) return false;
        if (d->nln) memcpy(n, d->ln, (size_t)d->nln * sizeof(rline_t));
        kfree(d->ln); d->ln = n; d->lncap = nc;
    }
    d->ln[d->nln++] = l;
    return true;
}
static int indent_px(const rpara_t *p) { return p->indent * LIST_PX + (p->list ? LIST_PX : 0); }

void rdoc_layout(rdoc_t *d, int width) {
    d->layout_w = width < 80 ? 80 : width;
    d->nln = 0;
    int y = 0, start = 0, p = 0, ord = 0;
    while (start <= d->len) {
        int pend = para_end(d, start);
        const rpara_t *pa = &d->pa[p < d->npa ? p : d->npa - 1];
        int avail = d->layout_w - indent_px(pa); if (avail < 40) avail = 40;
        ord = pa->list == RL_NUMBER ? ((p > 0 && d->pa[p - 1].list == RL_NUMBER) ? ord + 1 : 1) : 0;
        int ls = start;
        for (;;) {
            int x = 0, i = ls, brk = -1, end;
            while (i < pend) {
                int a = adv_of(d->s[i], (unsigned char)d->t[i]);
                if (x + a > avail && i > ls) break;
                x += a;
                if (d->t[i] == ' ') brk = i + 1;
                i++;
            }
            if (i >= pend) end = pend; else end = (brk > ls) ? brk : i;
            int maxh = 0, maxasc = 0, w = 0, vis = 0;
            for (int k = ls; k < end; k++) {
                const font_t *f = wfont(d->s[k] & 3, RS_SIZE(d->s[k]));
                if (f->height > maxh) maxh = f->height;
                if (f->ascent > maxasc) maxasc = f->ascent;
                int a = adv_of(d->s[k], (unsigned char)d->t[k]);
                w += a;
                if (d->t[k] != ' ') vis = w;
            }
            if (end == ls) {                                             /* empty line: size from the paragraph mark / typing style */
                uint16_t st = pend < d->len ? d->s[pend] : d->cur;
                if (pend == d->len && d->caret != d->len) st = d->s[pend > 0 ? pend - 1 : 0];
                const font_t *f = wfont(st & 3, RS_SIZE(st)); maxh = f->height; maxasc = f->ascent;
            }
            rline_t l = { ls, end, y, maxh + 3 + maxh / 8, maxasc + 2 + maxh / 16, end == pend ? w : vis, p, ord };
            if (!add_line(d, l)) return;
            y += l.h;
            ls = end;
            if (end >= pend) break;
        }
        y += PARA_GAP;
        if (pend >= d->len) break;
        start = pend + 1; p++;
    }
    d->total_h = y + 12;
    d->dirty = false;
}

static int line_of(const rdoc_t *d, int pos) {          /* last line whose start <= pos */
    int lo = 0, hi = d->nln - 1, r = 0;
    while (lo <= hi) { int m = (lo + hi) / 2; if (d->ln[m].start <= pos) { r = m; lo = m + 1; } else hi = m - 1; }
    return r;
}
static int line_x0(const rdoc_t *d, const rline_t *l) {
    const rpara_t *pa = &d->pa[l->para < d->npa ? l->para : d->npa - 1];
    int ip = indent_px(pa), avail = d->layout_w - ip; if (avail < 40) avail = 40;
    int ox = 0;
    if (pa->align == RA_CENTER) ox = (avail - l->w) / 2; else if (pa->align == RA_RIGHT) ox = avail - l->w;
    return ip + (ox > 0 ? ox : 0);
}
static int pos_x(const rdoc_t *d, const rline_t *l, int pos) {
    int x = line_x0(d, l);
    for (int k = l->start; k < pos && k < l->end; k++) x += adv_of(d->s[k], (unsigned char)d->t[k]);
    return x;
}
static int line_pos_at_x(const rdoc_t *d, const rline_t *l, int px) {
    int x = line_x0(d, l), pos = l->start;
    for (; pos < l->end; pos++) {
        int a = adv_of(d->s[pos], (unsigned char)d->t[pos]);
        if (px < x + a / 2) return pos;
        x += a;
    }
    if (l->end > l->start && l->end < d->len && d->t[l->end] != '\n') return l->end - 1;   /* soft-wrapped line: stay on it */
    return l->end;
}
void rdoc_caret_xy(const rdoc_t *d, int *x, int *y, int *h) {
    if (!d->nln) { *x = *y = 0; *h = 16; return; }
    const rline_t *l = &d->ln[line_of(d, d->caret)];
    *x = pos_x(d, l, d->caret); *y = l->y; *h = l->h;
}
int rdoc_hit(const rdoc_t *d, int x, int y) {
    if (!d->nln) return 0;
    int li = 0;
    while (li + 1 < d->nln && d->ln[li + 1].y <= y) li++;
    return line_pos_at_x(d, &d->ln[li], x);
}
void rdoc_click(rdoc_t *d, int x, int y, bool extend) {
    int pos = rdoc_hit(d, x, y);
    d->caret = pos; if (!extend) d->anchor = pos;
    d->want_x = x; sync_cur(d);
}

/* ---------- drawing ---------- */
void rdoc_draw(rdoc_t *d, int x, int y, int w, int h, int scroll, bool focus) {
    gfx_clip(x, y, w, h);
    int sa = 0, sb = 0; bool hasSel = rdoc_selection(d, &sa, &sb);
    for (int li = 0; li < d->nln; li++) {
        const rline_t *l = &d->ln[li];
        int ly = y + l->y - scroll;
        if (ly + l->h < y) continue;
        if (ly > y + h) break;
        int x0 = x + line_x0(d, l);
        const rpara_t *pa = &d->pa[l->para < d->npa ? l->para : d->npa - 1];
        bool last = l->end >= d->len || d->t[l->end] == '\n';
        /* selection background */
        if (hasSel && sa <= l->end && sb >= l->start) {
            int a = sa > l->start ? sa : l->start, b = sb < l->end ? sb : l->end;
            int xa = x + pos_x(d, l, a), xb = x + pos_x(d, l, b);
            if (sb > l->end && last) xb += 6;                          /* selected paragraph mark */
            if (xb > xa) gfx_fill_rect_a(xa, ly, xb - xa, l->h, COL_BLUE, 90);
        }
        /* list marker */
        if (pa->list && (li == 0 || d->ln[li - 1].para != l->para)) {
            int mx = x + pa->indent * LIST_PX;
            uint16_t st = l->start < d->len ? d->s[l->start] : d->cur;
            const font_t *f = wfont(st & 3, RS_SIZE(st));
            if (pa->list == RL_BULLET) gfx_circle(mx + 12, ly + l->asc - f->ascent / 3, 3, RD_PALETTE[RS_COLOR(st)], 255);
            else { char nb[12]; ksnprintf(nb, sizeof nb, "%d.", l->ordinal); gfx_text(f, mx + 4, ly + l->asc - f->ascent, nb, RD_PALETTE[RS_COLOR(st)]); }
        }
        /* text, justified lines spread the spare width over the spaces */
        int spaces = 0, extra = 0;
        if (pa->align == RA_JUSTIFY && !last) {
            int avail = d->layout_w - indent_px(pa);
            for (int k = l->start; k < l->end; k++) if (d->t[k] == ' ' && k < l->end - 1) spaces++;
            if (spaces) extra = avail - l->w;
        }
        int cx = x0, k = l->start;
        while (k < l->end) {
            uint16_t st = d->s[k];
            int e = k;
            while (e < l->end && d->s[e] == st && !(spaces && d->t[e] == ' ')) e++;
            if (e == k) e++;                                           /* a single justified space */
            char buf[96]; int n = 0;
            const font_t *f = wfont(st & 3, RS_SIZE(st));
            int ytop = ly + l->asc - f->ascent, rw = 0;
            for (int j = k; j < e; j++) rw += adv_of(st, (unsigned char)d->t[j]);
            if (spaces && d->t[k] == ' ' && e == k + 1) {
                int add = extra / spaces; extra -= add; spaces--; rw += add;
            }
            if (RS_HI(st)) gfx_fill_rect(cx, ly + 1, rw, l->h - 2, HI_COL[RS_HI(st)]);
            uint32_t col = RD_PALETTE[RS_COLOR(st)];
            int tx = cx;
            for (int j = k; j < e;) {
                n = 0;
                while (j < e && n < (int)sizeof buf - 1) buf[n++] = d->t[j++];
                buf[n] = 0;
                tx = gfx_text(f, tx, ytop, buf, col);
            }
            if (st & RS_U) gfx_fill_rect(cx, ly + l->asc + 2, rw, 1, col);
            if (st & RS_S) gfx_fill_rect(cx, ly + l->asc - f->ascent / 3, rw, 1, col);
            cx += rw; k = e;
        }
        (void)last;
    }
    if (focus && (ticks / 50) % 2 == 0 && !hasSel && d->nln) {
        int cx, cy, ch; rdoc_caret_xy(d, &cx, &cy, &ch);
        gfx_fill_rect(x + cx, y + cy - scroll + 1, 2, ch - 2, COL_BLUE);
    }
    gfx_clip_reset();
}

/* ---------- keys ---------- */
static void set_caret(rdoc_t *d, int pos, bool extend) {
    if (pos < 0) pos = 0;
    if (pos > d->len) pos = d->len;
    d->caret = pos; if (!extend) d->anchor = pos;
    sync_cur(d);
}
static void move_vert(rdoc_t *d, int lines, bool extend) {
    if (!d->nln) return;
    int li = line_of(d, d->caret);
    int cx, cy, ch; rdoc_caret_xy(d, &cx, &cy, &ch);
    if (d->want_x < 0) d->want_x = cx;
    int nl = li + lines;
    if (nl < 0) { set_caret(d, 0, extend); return; }
    if (nl >= d->nln) { set_caret(d, d->len, extend); return; }
    int pos = line_pos_at_x(d, &d->ln[nl], d->want_x);
    int wx = d->want_x;
    set_caret(d, pos, extend);
    d->want_x = wx;
}
static int word_left(const rdoc_t *d, int p) { while (p > 0 && d->t[p - 1] == ' ') p--; while (p > 0 && d->t[p - 1] != ' ' && d->t[p - 1] != '\n') p--; return p; }
static int word_right(const rdoc_t *d, int p) { while (p < d->len && d->t[p] != ' ' && d->t[p] != '\n') p++; while (p < d->len && d->t[p] == ' ') p++; return p; }

bool rdoc_key(rdoc_t *d, int ch) {
    bool shift = kbd_shift_down(), ctrl = kbd_ctrl_down();
    if (ch & KEY_CTRL) {
        int l = ch & 0xFF;
        switch (l) {
        case 'a': rdoc_select_all(d); return true;
        case 'c': rdoc_copy(d, false); return true;
        case 'x': rdoc_copy(d, true); return true;
        case 'v': rdoc_paste(d); return true;
        case 'z': rdoc_undo(d); return true;
        case 'y': rdoc_redo(d); return true;
        case 'b': rdoc_toggle(d, RS_B); return true;
        case 'i': rdoc_toggle(d, RS_I); return true;
        case 'u': rdoc_toggle(d, RS_U); return true;
        case 'l': rdoc_set_align(d, RA_LEFT); return true;
        case 'e': rdoc_set_align(d, RA_CENTER); return true;
        case 'r': rdoc_set_align(d, RA_RIGHT); return true;
        case 'j': rdoc_set_align(d, RA_JUSTIFY); return true;
        }
        return false;
    }
    if (ch != KEY_UP && ch != KEY_DOWN && ch != KEY_PGUP && ch != KEY_PGDN) d->want_x = -1;
    switch (ch) {
    case KEY_LEFT:
        if (!shift && rdoc_selection(d, NULL, NULL)) { int a; rdoc_selection(d, &a, NULL); set_caret(d, a, false); }
        else set_caret(d, ctrl ? word_left(d, d->caret) : d->caret - 1, shift);
        return true;
    case KEY_RIGHT:
        if (!shift && rdoc_selection(d, NULL, NULL)) { int b; rdoc_selection(d, NULL, &b); set_caret(d, b, false); }
        else set_caret(d, ctrl ? word_right(d, d->caret) : d->caret + 1, shift);
        return true;
    case KEY_UP: move_vert(d, -1, shift); return true;
    case KEY_DOWN: move_vert(d, 1, shift); return true;
    case KEY_PGUP: move_vert(d, -12, shift); return true;
    case KEY_PGDN: move_vert(d, 12, shift); return true;
    case KEY_HOME: if (ctrl) set_caret(d, 0, shift); else if (d->nln) set_caret(d, d->ln[line_of(d, d->caret)].start, shift); return true;
    case KEY_END:
        if (ctrl) set_caret(d, d->len, shift);
        else if (d->nln) { const rline_t *l = &d->ln[line_of(d, d->caret)]; bool soft = l->end < d->len && d->t[l->end] != '\n'; set_caret(d, soft ? l->end - 1 : l->end, shift); }
        return true;
    case 8:                                                            /* Backspace */
        if (rdoc_selection(d, NULL, NULL)) { begin_edit(d, 0); del_sel(d); return true; }
        if (d->caret == 0) return true;
        {
            int p = para_of(d, d->caret);
            if (d->caret == para_start(d, d->caret) && (d->pa[p].list || d->pa[p].indent)) {     /* first remove list / indent */
                begin_edit(d, 0);
                if (d->pa[p].list) d->pa[p].list = RL_NONE; else d->pa[p].indent--;
                d->dirty = true; return true;
            }
        }
        begin_edit(d, 2); raw_delete(d, d->caret - 1, d->caret); d->caret--; d->anchor = d->caret; sync_cur(d);
        return true;
    case KEY_DEL:
        if (rdoc_selection(d, NULL, NULL)) { begin_edit(d, 0); del_sel(d); return true; }
        if (d->caret >= d->len) return true;
        begin_edit(d, 2); raw_delete(d, d->caret, d->caret + 1); d->anchor = d->caret;
        return true;
    case 10:                                                           /* Enter */
        {
            int p = para_of(d, d->caret);
            bool empty = para_start(d, d->caret) == para_end(d, d->caret);
            if (empty && d->pa[p].list && !rdoc_selection(d, NULL, NULL)) { begin_edit(d, 0); d->pa[p].list = RL_NONE; d->dirty = true; return true; }
        }
        rdoc_insert(d, "\n", 1);
        d->last_group = 0;
        return true;
    }
    if (ch == '\t') { rdoc_insert(d, "    ", 4); return true; }
    if (ch >= 32 && ch < 127) { char c = (char)ch; rdoc_insert(d, &c, 1); return true; }
    return false;
}

/* ---------- find ---------- */
static char lc(char c) { return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c; }
int rdoc_find(rdoc_t *d, const char *needle, int from, bool select) {
    int nl = (int)kstrlen(needle);
    if (nl <= 0) return -1;
    for (int pass = 0; pass < 2; pass++) {
        int lo = pass ? 0 : from, hi = pass ? from : d->len;
        for (int i = lo; i + nl <= d->len && i < hi + nl; i++) {
            int k = 0;
            while (k < nl && lc(d->t[i + k]) == lc(needle[k])) k++;
            if (k == nl) { if (select) { d->anchor = i; d->caret = i + nl; } return i; }
        }
    }
    return -1;
}

/* ---------- native format ---------- */
int rdoc_save_native(const rdoc_t *d, uint8_t **out) {
    int n = 12 + d->npa * 3 + d->len * 3;
    uint8_t *b = kmalloc((size_t)n);
    if (!b) return -1;
    b[0] = 'F'; b[1] = 'W'; b[2] = 'D'; b[3] = '1';
    for (int i = 0; i < 4; i++) { b[4 + i] = (uint8_t)(d->len >> (8 * i)); b[8 + i] = (uint8_t)(d->npa >> (8 * i)); }
    int o = 12;
    for (int i = 0; i < d->npa; i++) { b[o++] = d->pa[i].align; b[o++] = d->pa[i].list; b[o++] = d->pa[i].indent; }
    memcpy(b + o, d->t, (size_t)d->len); o += d->len;
    for (int i = 0; i < d->len; i++) { b[o++] = (uint8_t)d->s[i]; b[o++] = (uint8_t)(d->s[i] >> 8); }
    *out = b;
    return n;
}
bool rdoc_load_native(rdoc_t *d, const uint8_t *b, int n) {
    if (n < 12 || b[0] != 'F' || b[1] != 'W' || b[2] != 'D' || b[3] != '1') return false;
    int len = b[4] | (b[5] << 8) | (b[6] << 16) | (b[7] << 24), npa = b[8] | (b[9] << 8) | (b[10] << 16) | (b[11] << 24);
    if (len < 0 || npa < 1 || (long)12 + npa * 3 + (long)len * 3 > n) return false;
    int nl = 0;
    for (int i = 0; i < len; i++) if (b[12 + npa * 3 + i] == '\n') nl++;
    if (nl + 1 != npa) return false;
    rdoc_clear(d);
    if (!grow(d, len + 1) || !grow_pa(d, npa)) return false;
    int o = 12;
    for (int i = 0; i < npa; i++) { d->pa[i].align = b[o] & 3; d->pa[i].list = b[o + 1] > 2 ? 0 : b[o + 1]; d->pa[i].indent = b[o + 2] > 8 ? 8 : b[o + 2]; o += 3; }
    memcpy(d->t, b + o, (size_t)len); o += len;
    for (int i = 0; i < len; i++) { d->s[i] = (uint16_t)(b[o] | (b[o + 1] << 8)); o += 2; }
    d->len = len; d->npa = npa; d->caret = d->anchor = 0; d->dirty = true; d->modified = false;
    return true;
}

/* ---------- importer helpers (append-only, O(1) per call) ---------- */
void rdoc_import_text(rdoc_t *d, const char *s, int n, uint16_t style) {
    if (n <= 0 || d->len > 8000000 || !grow(d, d->len + n + 1)) return;
    memcpy(d->t + d->len, s, (size_t)n);
    for (int i = 0; i < n; i++) d->s[d->len + i] = style;
    d->len += n; d->dirty = true;
}
void rdoc_import_break(rdoc_t *d, rpara_t pa, uint16_t mark) {
    if (d->len > 8000000 || !grow(d, d->len + 2) || !grow_pa(d, d->npa + 1)) return;
    d->pa[d->npa - 1] = pa;
    d->t[d->len] = '\n'; d->s[d->len] = mark; d->len++;
    d->pa[d->npa++] = (rpara_t){ 0, 0, 0 };
    d->dirty = true;
}
void rdoc_import_done(rdoc_t *d, rpara_t pa) { d->pa[d->npa - 1] = pa; d->caret = d->anchor = 0; d->dirty = true; d->modified = false; }
int rdoc_pick_size(int pt) { int best = 0; for (int i = 0; i < WF_SIZES; i++) if ((WF_PT[i] - pt) * (WF_PT[i] - pt) < (WF_PT[best] - pt) * (WF_PT[best] - pt)) best = i; return best; }
int rdoc_pick_color(uint32_t rgb) {
    int best = 0; long bd = 1L << 40;
    for (int i = 0; i < 16; i++) {
        if (i == 8) continue;
        long dr = (long)((rgb >> 16) & 255) - (long)((RD_PALETTE[i] >> 16) & 255), dg = (long)((rgb >> 8) & 255) - (long)((RD_PALETTE[i] >> 8) & 255), db = (long)(rgb & 255) - (long)(RD_PALETTE[i] & 255);
        long dd = dr * dr + dg * dg + db * db;
        if (dd < bd) { bd = dd; best = i; }
    }
    return best;
}
