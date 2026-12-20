#include "kernel.h"
#include "ui.h"
#include "slides.h"

/* Friday Slides: presentation app (thumbnails, on-canvas text editing, present mode, .FSL native + .pptx). Model in slides.c / fmt_pptx.c. */

enum { M_NEW = 1, M_OPEN, M_SAVE, M_SAVEAS, M_PRESENT, M_UNDO, M_REDO, M_ADD, M_ADDT, M_DUP, M_DEL, M_UP, M_DOWN, M_LAY0, M_LAY1, M_LAY2,
       M_BG0, M_BG1, M_BG2, M_BG3, M_BG4, M_BG5, M_BGALL,
       M_OB_LINE, M_OB_ARROW, M_OB_FLIP, M_OB_PIC, M_OB_RECT, M_OB_ROUND, M_OB_ELL, M_OB_TEXT, M_OB_FRONT, M_OB_BACK, M_OB_DEL, M_OF0, M_OF1, M_OF2, M_OF3, M_OF4, M_OF5, M_OF6, M_OF7,
       M_AI, M_BOLD, M_ITAL, M_BIG, M_SMALL, M_AL_D, M_AL_L, M_AL_C, M_AL_R, M_TC0, M_TC1, M_TC2, M_TC3, M_TC4, M_TC5, M_TC6, M_TC7 };
static const ui_menuitem_t file_items[] = { { "New", M_NEW, "" }, { "Open...", M_OPEN, "Ctrl+O" }, { "Save", M_SAVE, "Ctrl+S" }, { "Save As...", M_SAVEAS, "" }, { NULL, 0, NULL }, { "Present", M_PRESENT, "Ctrl+P" } };
static const ui_menuitem_t edit_items[] = { { "Undo", M_UNDO, "Ctrl+Z" }, { "Redo", M_REDO, "Ctrl+Y" }, { "Ask Friday AI: bullets", M_AI, "Ctrl+J" } };
static const ui_menuitem_t slide_items[] = { { "New slide", M_ADD, "Ctrl+M" }, { "New title slide", M_ADDT, "" }, { "Duplicate", M_DUP, "Ctrl+D" }, { "Delete", M_DEL, "Del" }, { NULL, 0, NULL },
    { "Move up", M_UP, "" }, { "Move down", M_DOWN, "" }, { NULL, 0, NULL }, { "Layout: title", M_LAY0, "" }, { "Layout: title + bullets", M_LAY1, "" }, { "Layout: title only", M_LAY2, "" } };
static const ui_menuitem_t design_items[] = { { "Background: white", M_BG0, "" }, { "Background: dark", M_BG1, "" }, { "Background: blue", M_BG2, "" }, { "Background: green", M_BG3, "" },
    { "Background: warm", M_BG4, "" }, { "Background: purple", M_BG5, "" }, { NULL, 0, NULL }, { "Use this background for all", M_BGALL, "" } };
static const ui_menuitem_t insert_items[] = { { "Picture...", M_OB_PIC, "" }, { NULL, 0, NULL }, { "Rectangle", M_OB_RECT, "" }, { "Rounded rectangle", M_OB_ROUND, "" }, { "Ellipse", M_OB_ELL, "" }, { "Text box", M_OB_TEXT, "" }, { "Line", M_OB_LINE, "" }, { "Arrow", M_OB_ARROW, "" }, { "Flip line / arrow", M_OB_FLIP, "" }, { NULL, 0, NULL },
    { "Bring to front", M_OB_FRONT, "" }, { "Send to back", M_OB_BACK, "" }, { "Delete object", M_OB_DEL, "Del" }, { NULL, 0, NULL },
    { "Fill: none", M_OF0, "" }, { "Fill: red", M_OF1, "" }, { "Fill: orange", M_OF2, "" }, { "Fill: green", M_OF3, "" }, { "Fill: blue", M_OF4, "" }, { "Fill: purple", M_OF5, "" }, { "Fill: gray", M_OF6, "" }, { "Fill: yellow", M_OF7, "" } };
static const ui_menuitem_t text_items[] = { { "Bold", M_BOLD, "Ctrl+B" }, { "Italic", M_ITAL, "Ctrl+I" }, { "Bigger text", M_BIG, "" }, { "Smaller text", M_SMALL, "" }, { NULL, 0, NULL },
    { "Align: default", M_AL_D, "" }, { "Align: left", M_AL_L, "" }, { "Align: centre", M_AL_C, "" }, { "Align: right", M_AL_R, "" }, { NULL, 0, NULL },
    { "Colour: automatic", M_TC0, "" }, { "Colour: red", M_TC1, "" }, { "Colour: orange", M_TC2, "" }, { "Colour: green", M_TC3, "" }, { "Colour: blue", M_TC4, "" }, { "Colour: purple", M_TC5, "" }, { "Colour: gray", M_TC6, "" }, { "Colour: yellow", M_TC7, "" } };
static const ui_menu_t menus[] = { { "File", file_items, 6 }, { "Edit", edit_items, 3 }, { "Slide", slide_items, 11 }, { "Insert", insert_items, 17 }, { "Text", text_items, 18 }, { "Design", design_items, 8 } };

#define TPW    156                         /* thumbnail panel width */
#define THW    120
#define THH    68
#define THGAP  12
#define STAT_H 24
#define UNDO_MAX 30
#define MAXWL  48

typedef struct { uint8_t *b; int n; } snap_t;
typedef struct { int start, len; bool first; } wl_t;
typedef struct { int x, y, w, h, lh; bool vc; const font_t *f; int nl; wl_t l[MAXWL]; } fld_t;
typedef struct {
    deck_t *d; uint32_t dir; char name[48];
    ui_menubar_t bar; int cw, ch;
    int cur, th_top;
    int ed; ued_t *ue;                                     /* ed: 0 none, 1 title, 2 body */
    bool present, drag;
    int sel, dk, dmx, dmy, dox, doy, dow, doh; bool moved, pend;          /* selected object, drag kind (1 move, 2 resize) + origin */
    char msg[40];
    bool ai_wait; int ai_slide;                            /* Ctrl+J: the slide title is asked, the answer becomes the bullet text */
    int confirm, after;
    snap_t und[UNDO_MAX]; int nund; snap_t red[UNDO_MAX]; int nred;
} sl_t;

static int imin(int a, int b) { return a < b ? a : b; }
static int imax(int a, int b) { return a > b ? a : b; }
static bool has_ext(const char *s, const char *ext) {
    int l = (int)kstrlen(s), e = (int)kstrlen(ext);
    if (l < e) return false;
    for (int i = 0; i < e; i++) if (((s[l - e + i]) | 32) != ((ext[i]) | 32)) return false;
    return true;
}
static bool has_dot(const char *s) { for (; *s; s++) if (*s == '.') return true; return false; }
static void set_title(window_t *win, sl_t *w) { ksnprintf(win->title, sizeof win->title, "Slides - %s%s", w->name[0] ? w->name : "Untitled", w->d->modified ? " *" : ""); }

/* ---------- undo (whole-deck snapshots) ---------- */
static void snaps_free(snap_t *a, int *n) { for (int i = 0; i < *n; i++) kfree(a[i].b); *n = 0; }
static bool snap_take(sl_t *w, snap_t *o) { o->n = deck_save_native(w->d, &o->b, false); return o->n >= 0; }
static void stop_edit(sl_t *w) { if (w->ue) { ued_free(w->ue); w->ue = NULL; } w->ed = 0; w->drag = false; w->dk = 0; }
static void undo_push(sl_t *w) {
    snaps_free(w->red, &w->nred);
    snap_t s; if (!snap_take(w, &s)) return;
    if (w->nund == UNDO_MAX) { kfree(w->und[0].b); memmove(&w->und[0], &w->und[1], sizeof(snap_t) * (UNDO_MAX - 1)); w->nund--; }
    w->und[w->nund++] = s;
}
static void undo_do(sl_t *w, bool redo) {
    snap_t *from = redo ? w->red : w->und; int *nf = redo ? &w->nred : &w->nund;
    snap_t *to = redo ? w->und : w->red; int *nt = redo ? &w->nund : &w->nred;
    if (*nf == 0) return;
    snap_t cur; if (!snap_take(w, &cur)) return;
    snap_t s = from[--*nf];
    stop_edit(w); w->sel = -1;
    if (deck_load_native(w->d, s.b, s.n, true)) {
        w->d->modified = true;
        if (*nt == UNDO_MAX) { kfree(to[0].b); memmove(&to[0], &to[1], sizeof(snap_t) * (UNDO_MAX - 1)); (*nt)--; }
        to[(*nt)++] = cur;
    } else kfree(cur.b);
    kfree(s.b);
    if (w->cur >= w->d->n) w->cur = w->d->n - 1;
}

/* ---------- geometry ---------- */
static void canvas_rect(const sl_t *w, int *x, int *y, int *cw, int *chh) {
    if (w->present) { int aw = w->cw, ah = w->ch; int ww = aw, hh = ww * 9 / 16; if (hh > ah) { hh = ah; ww = hh * 16 / 9; } *x = (aw - ww) / 2; *y = (ah - hh) / 2; *cw = ww; *chh = hh; return; }
    int ax = TPW + 24, ay = UI_MENU_H + 20, aw = w->cw - TPW - 48, ah = w->ch - UI_MENU_H - STAT_H - 40;
    if (aw < 80) aw = 80;
    if (ah < 45) ah = 45;
    int ww = aw, hh = ww * 9 / 16; if (hh > ah) { hh = ah; ww = hh * 16 / 9; }
    *x = ax + (aw - ww) / 2; *y = ay + (ah - hh) / 2; *cw = ww; *chh = hh;
}
static char *field_text(slide_t *s, int which, int *cap) {
    if (which == 1) { *cap = SL_TITLE; return s->title; }
    if (which == 2) { *cap = SL_BODY; return s->body; }
    *cap = SL_OTEXT; return s->o[which - 3].text;
}
static uint16_t sfmt(const slide_t *s, int which) { return which == 1 ? s->tf : which == 2 ? s->bf : s->o[which - 3].tf; }
static const font_t *fld_font(const slide_t *s, int which, int cw) {          /* Writer font family; size index from the canvas width + the user's size step */
    bool tl = s->layout == SL_LAY_TITLE; uint16_t f = sfmt(s, which);
    int base = which >= 2 ? (cw >= 800 ? 5 : cw >= 560 ? 4 : cw >= 360 ? 3 : 1) : (cw >= 800 ? 7 : cw >= 560 ? (tl ? 7 : 6) : cw >= 360 ? 5 : 3);
    int idx = base + SLF_STEP(f); if (idx < 0) idx = 0; if (idx >= WF_SIZES) idx = WF_SIZES - 1;
    return wfont((f & SLF_BOLD ? 1 : 0) | (f & SLF_ITALIC ? 2 : 0), idx);
}
static int eff_align(const slide_t *s, int which) { int a = SLF_ALIGN(sfmt(s, which)); if (a) return a; if (which >= 3) return s->o[which - 3].kind == SO_TEXT ? 1 : 2; return s->layout == SL_LAY_TITLE ? 2 : 1; }
static uint32_t eff_col(const slide_t *s, int which) { if (which >= 3) return sobj_text_rgb(s, &s->o[which - 3]); int c = SLF_COL(sfmt(s, which)); return c ? SL_TC_RGB[c] : SL_FG_RGB[s->bg]; }
static bool field_exists(const slide_t *s, int which) { if (which >= 3) return which - 3 < s->nobj && s->o[which - 3].kind < SO_PIC; return which == 1 || s->layout != SL_LAY_TITLEONLY; }

static int measure(const char *s, int n, const font_t *f) { char t[220]; if (n > 218) n = 218; memcpy(t, s, (size_t)n); t[n] = 0; return gfx_text_w(f, t); }
static void wrap(const char *s, const font_t *f, int maxw, fld_t *o) {
    o->nl = 0;
    int ps = 0;
    for (;;) {
        int pe = ps; while (s[pe] && s[pe] != '\n') pe++;
        int pos = ps; bool first = true;
        for (;;) {
            if (o->nl >= MAXWL) return;
            int end = pos, j = pos;
            while (j <= pe) {
                if (j == pe || s[j] == ' ') { if (measure(s + pos, j - pos, f) <= maxw || end == pos) end = j; else break; }
                j++;
            }
            if (end > pos && measure(s + pos, end - pos, f) > maxw) {            /* a single word wider than the box: cut by characters */
                int k = end; while (k > pos + 1 && measure(s + pos, k - pos, f) > maxw) k--;
                end = k;
            }
            o->l[o->nl].start = pos; o->l[o->nl].len = end - pos; o->l[o->nl].first = first; o->nl++;
            first = false; pos = end;
            if (pos < pe && s[pos] == ' ') pos++;
            if (pos >= pe) break;
        }
        if (!s[pe]) break;
        ps = pe + 1;
    }
}
/* field layout inside a canvas of size cw x chh (coordinates relative to the canvas origin) */
static void field_layout(const slide_t *s, int which, int cw, int chh, fld_t *o) {
    bool tl = s->layout == SL_LAY_TITLE;
    int px, py, pw, ph;
    if (which >= 3) {
        const sobj_t *ob = &s->o[which - 3];
        o->x = cw * ob->x / 1000 + 6; o->y = chh * ob->y / 1000 + 4; o->w = cw * ob->w / 1000 - 12; o->h = chh * ob->h / 1000 - 8;
        if (o->w < 8) o->w = 8;
        if (o->h < 8) o->h = 8;
        o->vc = ob->kind != SO_TEXT;
        o->f = fld_font(s, which, cw); o->lh = o->f->height + 6;
        wrap(ob->text, o->f, o->w - 4, o);
        return;
    }
    if (which == 1) { if (tl) { px = 8; py = 28; pw = 84; ph = 22; } else { px = 6; py = 5; pw = 88; ph = 17; } }
    else { if (tl) { px = 12; py = 54; pw = 76; ph = 30; } else { px = 8; py = 26; pw = 84; ph = 66; } }
    o->x = cw * px / 100; o->y = chh * py / 100; o->w = cw * pw / 100; o->h = chh * ph / 100;
    o->vc = which == 1;
    o->f = fld_font(s, which, cw);
    o->lh = o->f->height + (which == 1 ? 6 : 8);
    int indent = (which == 2 && !tl) ? o->f->height : 0;
    wrap(which == 1 ? s->title : s->body, o->f, o->w - indent - 4, o);
}

/* ---------- drawing a slide ---------- */
static int line_x(const fld_t *o, const slide_t *s, int which, const wl_t *l, const char *txt) {
    bool tl = s->layout == SL_LAY_TITLE;
    int tw = measure(txt + l->start, l->len, o->f);
    int indent = (which == 2 && !tl) ? o->f->height : 0, al = eff_align(s, which);
    if (al == 2) return o->x + (o->w - tw) / 2;
    if (al == 3) return o->x + o->w - tw - 2;
    return o->x + indent;
}
static int field_top(const fld_t *o) {                       /* vertical start: title is centred in its box, body top aligned */
    if (o->vc) { int th = o->nl * o->lh; return o->y + (o->h > th ? (o->h - th) / 2 : 0); }
    return o->y;
}
static void draw_field(sl_t *w, const slide_t *s, int which, int ox, int oy, int cw, int chh, uint32_t col, bool editing) {
    col = eff_col(s, which);
    fld_t *o = kmalloc(sizeof *o); if (!o) return;                       /* ~1KB: keep it off the small kernel stack */
    field_layout(s, which, cw, chh, o);
    int tcap; const char *txt = field_text((slide_t *)s, which, &tcap);
    bool tl = s->layout == SL_LAY_TITLE, bullets = which == 2 && !tl;
    int top = field_top(o);
    int sa = -1, sb = -1;
    if (editing && w->ue && ued_selection(w->ue, &sa, &sb)) {} else { sa = sb = -1; }
    int caret = editing && w->ue ? w->ue->caret : -1;
    gfx_clip(ox + o->x - 2, oy + o->y - 2, o->w + 4, o->h + 4);
    for (int i = 0; i < o->nl; i++) {
        const wl_t *l = &o->l[i];
        int ly = oy + top + i * o->lh; if (top + (i + 1) * o->lh > o->y + o->h + o->lh) break;
        int lx = ox + line_x(o, s, which, l, txt);
        if (sa >= 0) {                                                   /* selection highlight */
            int a = imax(sa, l->start), b = imin(sb, l->start + l->len + (txt[l->start + l->len] == '\n' ? 1 : 0));
            if (a < b) { int x1 = lx + measure(txt + l->start, imin(a, l->start + l->len) - l->start, o->f), x2 = lx + measure(txt + l->start, imin(b, l->start + l->len) - l->start, o->f) + (b > l->start + l->len ? 6 : 0); gfx_fill_rect_a(x1, ly, x2 - x1, o->lh, 0x000A84FF, 90); }
        }
        char t[220]; int n = imin(l->len, 218); memcpy(t, txt + l->start, (size_t)n); t[n] = 0;
        if (bullets && l->first) gfx_circle(lx - o->f->height / 2 - 1, ly + o->f->height / 2 + 2, imax(2, o->f->height / 8), col, 255);
        if (n) gfx_text(o->f, lx, ly, t, col);
        if (caret >= l->start && caret <= l->start + l->len && (ticks / 50) % 2 == 0 && !(i + 1 < o->nl && caret == o->l[i + 1].start && caret != l->start + l->len))
            gfx_fill_rect(lx + measure(txt + l->start, caret - l->start, o->f), ly, 2, o->f->height + 2, 0x000A84FF);
    }
    gfx_clip_reset();
    if (editing) gfx_rrect_border(ox + o->x - 4, oy + o->y - 2, o->w + 8, o->h + 4, 4, 0x000A84FF, 200);
    else if (!w->present && !txt[0] && which < 3) {
        gfx_clip(ox + o->x, oy + o->y, o->w, o->h);
        gfx_text(o->f, ox + o->x + (eff_align(s, which) == 2 ? (o->w - gfx_text_w(o->f, which == 1 ? "Click to add title" : "Click to add text")) / 2 : eff_align(s, which) == 3 ? o->w - gfx_text_w(o->f, which == 1 ? "Click to add title" : "Click to add text") : (bullets ? o->f->height : 0)), oy + top, which == 1 ? "Click to add title" : "Click to add text", col == 0x00FFFFFF ? 0x00A0A0A8 : 0x00A8A8B0);
        gfx_clip_reset();
    }
    kfree(o);
}
static int isqrt_(int v) { int r = 0; while ((r + 1) * (r + 1) <= v) r++; return r; }
static void line_obj(const sobj_t *o, int ox, int oy, int ow, int oh, uint32_t col, int th) {
    int x0 = ox, y0 = oy + ((o->tf & 1) ? oh : 0), x1 = ox + ow, y1 = oy + ((o->tf & 1) ? 0 : oh);
    gfx_line(x0, y0, x1, y1, col, th);
    if (o->kind != SO_ARROW) return;
    int dx = x1 - x0, dy = y1 - y0, len = isqrt_(dx * dx + dy * dy);
    if (len < 6) return;
    int ux = dx * 256 / len, uy = dy * 256 / len, hl = th * 4 + 10, hw = hl / 2;
    int bx = x1 - ux * hl / 256, by = y1 - uy * hl / 256;
    gfx_line(x1, y1, bx - uy * hw / 256, by + ux * hw / 256, col, th);
    gfx_line(x1, y1, bx + uy * hw / 256, by - ux * hw / 256, col, th);
}
static void shape_fill(int kind, int x, int y, int w, int h, uint32_t col) {
    if (w < 1 || h < 1) return;
    if (kind == SO_ROUND) { gfx_rrect(x, y, w, h, imax(3, imin(w, h) / 6), col, 255); return; }
    if (kind != SO_ELLIPSE) { gfx_fill_rect(x, y, w, h, col); return; }
    for (int dy = 0; dy < h; dy++) {                                       /* scanline ellipse: half width = (w/2) * sqrt(h^2 - t^2) / h */
        int t = 2 * dy + 1 - h, hw = w * isqrt_(imax(0, h * h - t * t)) / (2 * h);
        gfx_fill_rect(x + w / 2 - hw, y + dy, imax(1, 2 * hw), 1, col);
    }
}
static void draw_slide(sl_t *w, const slide_t *s, int x, int y, int cw, int chh, bool live) {
    gfx_fill_rect(x, y, cw, chh, SL_BG_RGB[s->bg]);
    uint32_t col = SL_FG_RGB[s->bg];
    draw_field(w, s, 1, x, y, cw, chh, col, live && w->ed == 1);
    if (field_exists(s, 2)) draw_field(w, s, 2, x, y, cw, chh, col, live && w->ed == 2);
    for (int k = 0; k < s->nobj; k++) {
        const sobj_t *o = &s->o[k];
        int ox = x + cw * o->x / 1000, oy = y + chh * o->y / 1000, ow = cw * o->w / 1000, oh = chh * o->h / 1000;
        gfx_clip(x, y, cw, chh);
        if (o->kind == SO_PIC) {
            if (o->media < w->d->nmedia) { const uint32_t *px = media_scaled(&w->d->media[o->media], ow, oh); if (px) gfx_blit(ox, oy, ow, oh, px); else gfx_fill_rect(ox, oy, ow, oh, 0x00D0D0D4); }
        } else if (o->kind >= SO_LINE) line_obj(o, ox, oy, ow, oh, o->fill ? SL_TC_RGB[o->fill] : SL_FG_RGB[s->bg], imax(2, cw / 300));
        else if (o->fill) shape_fill(o->kind, ox, oy, ow, oh, SL_TC_RGB[o->fill]);
        gfx_clip_reset();
        if (o->kind < SO_PIC) draw_field(w, s, 3 + k, x, y, cw, chh, col, live && w->ed == 3 + k);
        if (live && w->sel == k && !w->present) {
            gfx_rrect_border(ox - 1, oy - 1, ow + 2, oh + 2, 2, 0x000A84FF, 255);
            gfx_fill_rect(ox + ow - 5, oy + oh - 5, 10, 10, 0x000A84FF);
            gfx_fill_rect(ox + ow - 3, oy + oh - 3, 6, 6, 0x00FFFFFF);
        }
    }
}
static void draw_thumb(const slide_t *s, int x, int y) {
    gfx_fill_rect(x, y, THW, THH, SL_BG_RGB[s->bg]);
    uint32_t col = SL_FG_RGB[s->bg];
    bool tl = s->layout == SL_LAY_TITLE;
    gfx_clip(x, y, THW, THH);
    int tw = gfx_text_w(&font_sm, s->title);
    gfx_text(&font_sm, tl ? x + imax(4, (THW - tw) / 2) : x + 7, tl ? y + 22 : y + 7, s->title, col);
    for (int k = 0; k < s->nobj; k++) { const sobj_t *o = &s->o[k]; if (o->kind >= SO_LINE) { gfx_clip(x, y, THW, THH); line_obj(o, x + THW * o->x / 1000, y + THH * o->y / 1000, THW * o->w / 1000, THH * o->h / 1000, o->fill ? SL_TC_RGB[o->fill] : col, 1); gfx_clip_reset(); } else if (o->kind == SO_PIC) { gfx_clip(x, y, THW, THH); gfx_fill_rect(x + THW * o->x / 1000, y + THH * o->y / 1000, THW * o->w / 1000, THH * o->h / 1000, 0x00B8BCC4); gfx_clip_reset(); } else if (o->fill) { gfx_clip(x, y, THW, THH); shape_fill(o->kind, x + THW * o->x / 1000, y + THH * o->y / 1000, THW * o->w / 1000, THH * o->h / 1000, SL_TC_RGB[o->fill]); gfx_clip_reset(); } }
    if (s->layout != SL_LAY_TITLEONLY) {
        int ly = tl ? y + 40 : y + 24; const char *p = s->body;
        for (int k = 0; k < 6 && *p; k++) {
            const char *e = p; while (*e && *e != '\n') e++;
            int n = (int)(e - p); int bw = imin(THW - 22, n * 4 + 6);
            if (n) { if (!tl) gfx_circle(x + 10, ly + 2, 1, col, 200); gfx_fill_rect_a(tl ? x + (THW - bw) / 2 : x + 15, ly, bw, 3, col, 120); }
            ly += 8; if (!*e) break; p = e + 1;
        }
    }
    gfx_clip_reset();
}

/* ---------- files ---------- */
static void sw_save(window_t *win, sl_t *w) {
    uint8_t *buf = NULL; int n;
    if (has_ext(w->name, ".PPTX")) { size_t xn = 0; n = pptx_export(w->d, &buf, &xn) ? (int)xn : -1; }
    else n = deck_save_native(w->d, &buf, true);
    if (n < 0) { kstrcpy_n(w->msg, "out of memory", sizeof w->msg); return; }
    bool ok = fs_write_file(w->dir, w->name, buf, (uint32_t)n);
    kfree(buf);
    if (!ok) kstrcpy_n(w->msg, "save failed", sizeof w->msg);
    else { w->d->modified = false; kstrcpy_n(w->msg, "saved", sizeof w->msg); }
    set_title(win, w);
}
static void cb_open(window_t *win, uint32_t dir, const char *name);
static void cb_pic(window_t *win, uint32_t dir, const char *name) {
    sl_t *w = win->priv; deck_t *d = w->d; fs_dirent_t e;
    if (!fs_find(dir, name, &e) || e.is_dir || e.size > (4u << 20) || e.size < 16) { kstrcpy_n(w->msg, "cannot open picture (max 4 MB)", sizeof w->msg); return; }
    uint8_t *tmp = kmalloc(e.size); if (!tmp) { kstrcpy_n(w->msg, "out of memory", sizeof w->msg); return; }
    int got = fs_read_file(e.cluster, e.size, (char *)tmp, e.size);
    int mi = got > 0 ? deck_media_add(d, tmp, (size_t)got) : -1;
    kfree(tmp);
    if (mi < 0) { kstrcpy_n(w->msg, "not a PNG/JPEG picture (or pool full)", sizeof w->msg); return; }
    smedia_t *m = &d->media[mi];
    int pw = 500, ph = pw * m->h / m->w * 16 / 9;                  /* keep aspect on the 16:9 canvas */
    if (ph > 800) { ph = 800; pw = ph * m->w / m->h * 9 / 16; }
    if (pw < 40) pw = 40;
    if (ph < 40) ph = 40;
    stop_edit(w); undo_push(w);
    int k = slide_obj_add(&d->s[w->cur], SO_PIC, (1000 - pw) / 2, (1000 - ph) / 2, pw, ph);
    if (k < 0) { kstrcpy_n(w->msg, "object limit reached", sizeof w->msg); return; }
    d->s[w->cur].o[k].media = (uint8_t)mi; d->s[w->cur].o[k].fill = 0;
    w->sel = k; d->modified = true;
}
static void cb_save(window_t *win, uint32_t dir, const char *name);
static void do_new(sl_t *w) { stop_edit(w); w->sel = -1; deck_clear(w->d); snaps_free(w->und, &w->nund); snaps_free(w->red, &w->nred); w->name[0] = 0; w->cur = 0; w->th_top = 0; w->msg[0] = 0; }
static void perform(window_t *win, sl_t *w, int what) {
    if (what == 1) win->close_req = true;
    else if (what == 2) do_new(w);
    else if (what == 3) ui_filedlg(win->x + 40, win->y + 40, false, w->dir, NULL, win, cb_open);
}
static bool guard(sl_t *w, int what) { if (w->d->modified) { w->confirm = what; return true; } return false; }
static void cb_open(window_t *win, uint32_t dir, const char *name) {
    sl_t *w = win->priv;
    fs_dirent_t e;
    if (!fs_find(dir, name, &e) || e.is_dir || e.size > (8u << 20)) { kstrcpy_n(w->msg, "cannot open", sizeof w->msg); return; }
    uint8_t *tmp = kmalloc(e.size + 1); if (!tmp) return;
    int got = fs_read_file(e.cluster, e.size, (char *)tmp, e.size); if (got < 0) got = 0; tmp[got] = 0;
    bool ok = false;
    stop_edit(w); w->sel = -1;
    if (got >= 4 && tmp[0] == 'P' && tmp[1] == 'K') { ok = pptx_import(w->d, tmp, (size_t)got); if (!ok) kstrcpy_n(w->msg, "not a readable .pptx", sizeof w->msg); }
    else if (got >= 5 && !memcmp(tmp, "FSL1\n", 5)) { ok = deck_load_native(w->d, tmp, got, false); if (!ok) kstrcpy_n(w->msg, "damaged file", sizeof w->msg); }
    else kstrcpy_n(w->msg, "not a slides file", sizeof w->msg);
    kfree(tmp);
    if (!ok) return;
    snaps_free(w->und, &w->nund); snaps_free(w->red, &w->nred);
    w->dir = dir; kstrcpy_n(w->name, name, sizeof w->name); w->cur = 0; w->th_top = 0; w->msg[0] = 0;
    set_title(win, w);
}
static void cb_save(window_t *win, uint32_t dir, const char *name) {
    sl_t *w = win->priv;
    w->dir = dir; kstrcpy_n(w->name, name, sizeof w->name);
    if (!has_dot(w->name)) { int l = (int)kstrlen(w->name); if (l < 40) kstrcpy_n(w->name + l, ".FSL", 5); }
    sw_save(win, w);
    if (w->after && !w->d->modified) { int a = w->after; w->after = 0; perform(win, w, a); }
}

/* ---------- confirm dialog (same behaviour as Writer / Sheets) ---------- */
#define CF_W 380
#define CF_H 130
static void confirm_draw(sl_t *w, int cx, int cy, int mx, int my) {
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
static void confirm_do(window_t *win, sl_t *w, int choice) {
    int what = w->confirm; w->confirm = 0;
    if (choice == 2) return;
    if (choice == 1) { w->d->modified = false; perform(win, w, what); return; }
    if (w->name[0]) { sw_save(win, w); if (!w->d->modified) perform(win, w, what); }
    else { w->after = what; ui_filedlg(win->x + 40, win->y + 40, true, w->dir, "SLIDES.FSL", win, cb_save); }
}
static bool sw_poll(window_t *win) {
    sl_t *w = win->priv;
    if (!w->ai_wait) return false;
    static char out[5200];                                              /* >= ai.c AI_REPLY */
    int r = ai_async_poll(w, out, (int)sizeof out);
    if (r == 0) return false;
    w->ai_wait = false;
    if (r == 2) { kstrcpy_n(w->msg, "AI request lost", sizeof w->msg); return true; }
    if (r < 0) { kstrcpy_n(w->msg, "AI error (see Friday AI app)", sizeof w->msg); notify("Friday AI", out); return true; }
    if (w->ai_slide >= w->d->n) return true;
    slide_t *sl = &w->d->s[w->ai_slide];
    char body[SL_BODY]; int n = 0, lines = 0;
    for (const char *p = out; *p && lines < 6;) {
        while (*p == ' ' || *p == '-' || *p == '*' || *p == '\n' || *p == '\t') p++;                                                     /* skip bullet marks */
        { const char *q = p; while (*q >= '0' && *q <= '9') q++; if (q > p && q - p < 3 && (*q == '.' || *q == ')')) { p = q + 1; while (*p == ' ') p++; } }   /* and "1." numbering */
        if (!*p) break;
        int k = 0;
        if (n && n < SL_BODY - 1) body[n++] = '\n';
        while (*p && *p != '\n' && k < 70 && n < SL_BODY - 1) { body[n++] = *p++; k++; }
        while (*p && *p != '\n') p++;
        lines++;
    }
    body[n] = 0;
    if (!n) { kstrcpy_n(w->msg, "AI gave no bullets", sizeof w->msg); return true; }
    undo_push(w);
    kstrcpy_n(sl->body, body, SL_BODY);
    if (sl->layout == 2) sl->layout = 1;                                /* title-only slide: switch to title + bullets so the text shows */
    w->d->modified = true;
    kstrcpy_n(w->msg, "AI bullets inserted (Ctrl+Z undoes)", sizeof w->msg);
    return true;
}
static bool sw_can_close(window_t *win) { sl_t *w = win->priv; if (w->d->modified) { w->confirm = 1; return false; } return true; }

/* ---------- editing ---------- */
static void sync_text(sl_t *w) {                                       /* ued buffer -> slide field */
    if (!w->ue) return;
    slide_t *s = &w->d->s[w->cur];
    int cap; char *dst = field_text(s, w->ed, &cap);
    int n = imin(w->ue->len, cap - 1); memcpy(dst, w->ue->buf, (size_t)n); dst[n] = 0;
    w->d->modified = true;
}
static void start_edit(sl_t *w, int which, int pos) {
    slide_t *s = &w->d->s[w->cur];
    if (!field_exists(s, which)) return;
    if (w->ed == which && w->ue) { if (pos >= 0) { w->ue->caret = w->ue->anchor = imin(pos, w->ue->len); } return; }
    stop_edit(w);
    int cap; char *txt = field_text(s, which, &cap);
    w->ue = ued_new(cap); if (!w->ue) return;
    ued_set_text(w->ue, txt, (int)kstrlen(txt));
    w->ed = which;
    if (which >= 3) w->sel = which - 3; else w->sel = -1;
    w->ue->caret = w->ue->anchor = pos < 0 ? w->ue->len : imin(pos, w->ue->len);
    undo_push(w);
}
static int hit_offset(const sl_t *w, int which, int lx, int ly, bool *hit) {   /* canvas-relative click -> byte offset (or -1) */
    const slide_t *s = &w->d->s[w->cur];
    int cx, cy, cw, chh; canvas_rect(w, &cx, &cy, &cw, &chh);
    *hit = false;
    if (!field_exists(s, which)) return -1;
    fld_t *o = kmalloc(sizeof *o); if (!o) return -1;
    field_layout(s, which, cw, chh, o);
    int rx = lx - cx, ry = ly - cy, res = -1;
    if (rx >= o->x - 6 && rx < o->x + o->w + 6 && ry >= o->y - 4 && ry < o->y + o->h + 4) {
        *hit = true;
        int tcap; const char *txt = field_text((slide_t *)s, which, &tcap);
        int li = (ry - field_top(o)) / o->lh; if (li < 0) li = 0; if (li >= o->nl) li = o->nl - 1;
        if (o->nl == 0) res = 0;
        else {
            const wl_t *l = &o->l[li]; int base = line_x(o, s, which, l, txt) , best = l->len;
            for (int k = 0; k <= l->len; k++) { int cxk = measure(txt + l->start, k, o->f); int cxn = k < l->len ? measure(txt + l->start, k + 1, o->f) : cxk + 100; if (rx - base < (cxk + cxn) / 2) { best = k; break; } }
            res = l->start + best;
        }
    }
    kfree(o);
    return res;
}

/* ---------- actions ---------- */
static void goto_slide(sl_t *w, int i) { i = imax(0, imin(w->d->n - 1, i)); if (i != w->cur) { stop_edit(w); w->sel = -1; w->cur = i; } int vis = imax(1, (w->ch - UI_MENU_H - STAT_H) / (THH + THGAP)); if (w->cur < w->th_top) w->th_top = w->cur; if (w->cur >= w->th_top + vis) w->th_top = w->cur - vis + 1; }
static void apply_style(sl_t *w, int kind, int val) {               /* applies to the field being edited, otherwise to title + body */
    slide_t *s = &w->d->s[w->cur];
    undo_push(w);
    int lo = 1, hi = 2;
    if (w->ed) lo = hi = w->ed; else if (w->sel >= 0) lo = hi = 3 + w->sel;
    for (int which = lo; which <= hi; which++) {
        uint16_t *p = which == 1 ? &s->tf : which == 2 ? &s->bf : &s->o[which - 3].tf; uint16_t f = *p;
        int b = (f & SLF_BOLD) != 0, it = (f & SLF_ITALIC) != 0, st = SLF_STEP(f), al = SLF_ALIGN(f), col = SLF_COL(f);
        if (kind == 0) { static int nb; if (which == lo) nb = !b; b = nb; }
        else if (kind == 1) { static int ni; if (which == lo) ni = !it; it = ni; }
        else if (kind == 2) { st += val; if (st < -2) st = -2; if (st > 5) st = 5; }
        else if (kind == 3) al = val;
        else col = val;
        *p = SLF_MK(b, it, st, al, col);
    }
    w->d->modified = true;
}
static void act(window_t *win, sl_t *w, int id) {
    deck_t *d = w->d; bool done = true;
    if (w->sel >= d->s[w->cur].nobj) w->sel = -1;
    switch (id) {
    case M_NEW: if (!guard(w, 2)) do_new(w); break;
    case M_OPEN: if (!guard(w, 3)) ui_filedlg(win->x + 40, win->y + 40, false, w->dir, NULL, win, cb_open); break;
    case M_SAVE: if (w->name[0]) sw_save(win, w); else ui_filedlg(win->x + 40, win->y + 40, true, w->dir, "SLIDES.FSL", win, cb_save); break;
    case M_SAVEAS: ui_filedlg(win->x + 40, win->y + 40, true, w->dir, w->name[0] ? w->name : "SLIDES.FSL", win, cb_save); break;
    case M_PRESENT: stop_edit(w); w->present = true; break;
    case M_UNDO: undo_do(w, false); break;
    case M_REDO: undo_do(w, true); break;
    case M_AI: {
        stop_edit(w);
        const char *t = d->s[w->cur].title;
        if (w->ai_wait) { kstrcpy_n(w->msg, "AI is busy...", sizeof w->msg); break; }
        if (!t[0]) { kstrcpy_n(w->msg, "give the slide a title first", sizeof w->msg); break; }
        static char prompt[400];
        ksnprintf(prompt, sizeof prompt, "The user is making a presentation slide with the title below. Write 3 to 5 short bullet points for it, one per line, plain text, no bullet symbols, no numbering, under 60 characters each.\n---\n%s", t);
        for (char *c = prompt; *c; c++) if ((unsigned char)*c >= 127) *c = '?';
        if (ai_async_start(w, prompt)) { w->ai_wait = true; w->ai_slide = w->cur; kstrcpy_n(w->msg, "asking Friday AI...", sizeof w->msg); }
        else kstrcpy_n(w->msg, "AI busy / not set up", sizeof w->msg);
        break;
    }
    case M_ADD: case M_ADDT: stop_edit(w); undo_push(w); if (deck_add(d, w->cur, id == M_ADD ? SL_LAY_BULLETS : SL_LAY_TITLE)) goto_slide(w, w->cur + 1); else kstrcpy_n(w->msg, "slide limit reached", sizeof w->msg); break;
    case M_DUP: stop_edit(w); undo_push(w); if (deck_dup(d, w->cur)) goto_slide(w, w->cur + 1); else kstrcpy_n(w->msg, "slide limit reached", sizeof w->msg); break;
    case M_DEL: stop_edit(w); undo_push(w); deck_del(d, w->cur); goto_slide(w, imin(w->cur, d->n - 1)); break;
    case M_UP: stop_edit(w); undo_push(w); if (deck_move(d, w->cur, w->cur - 1)) goto_slide(w, w->cur - 1); break;
    case M_DOWN: stop_edit(w); undo_push(w); if (deck_move(d, w->cur, w->cur + 1)) goto_slide(w, w->cur + 1); break;
    case M_LAY0: case M_LAY1: case M_LAY2: stop_edit(w); undo_push(w); d->s[w->cur].layout = (uint8_t)(id - M_LAY0); d->modified = true; break;
    case M_BGALL: undo_push(w); for (int i = 0; i < d->n; i++) d->s[i].bg = d->s[w->cur].bg; d->modified = true; break;
    case M_OB_PIC: stop_edit(w); ui_filedlg(win->x + 40, win->y + 40, false, w->dir, NULL, win, cb_pic); break;
    case M_OB_RECT: case M_OB_ROUND: case M_OB_ELL: case M_OB_TEXT: {
        stop_edit(w); undo_push(w);
        bool tx = id == M_OB_TEXT; int k = slide_obj_add(&d->s[w->cur], id - M_OB_RECT, tx ? 300 : 350, tx ? 420 : 300, tx ? 400 : 300, tx ? 110 : 220);
        if (k < 0) kstrcpy_n(w->msg, "object limit reached", sizeof w->msg);
        else { w->sel = k; d->modified = true; if (tx) start_edit(w, 3 + k, -1); }
        break; }
    case M_OB_LINE: case M_OB_ARROW: {
        stop_edit(w); undo_push(w);
        int k = slide_obj_add(&d->s[w->cur], id == M_OB_LINE ? SO_LINE : SO_ARROW, 250, 400, 500, 0);
        if (k < 0) kstrcpy_n(w->msg, "object limit reached", sizeof w->msg); else { w->sel = k; d->modified = true; }
        break; }
    case M_OB_FLIP: if (w->sel >= 0 && d->s[w->cur].o[w->sel].kind >= SO_LINE) { undo_push(w); d->s[w->cur].o[w->sel].tf ^= 1; d->modified = true; } else kstrcpy_n(w->msg, "select a line first", sizeof w->msg); break;
    case M_OB_FRONT: case M_OB_BACK: if (w->sel >= 0) { stop_edit(w); undo_push(w); w->sel = slide_obj_z(&d->s[w->cur], w->sel, id == M_OB_FRONT); d->modified = true; } break;
    case M_OB_DEL: if (w->sel >= 0) { stop_edit(w); undo_push(w); slide_obj_del(&d->s[w->cur], w->sel); w->sel = -1; d->modified = true; } break;
    case M_OF0: case M_OF1: case M_OF2: case M_OF3: case M_OF4: case M_OF5: case M_OF6: case M_OF7:
        if (w->sel >= 0) { undo_push(w); d->s[w->cur].o[w->sel].fill = (uint8_t)(id - M_OF0); d->modified = true; } else kstrcpy_n(w->msg, "select a shape first", sizeof w->msg);
        break;
    case M_BOLD: apply_style(w, 0, 0); break;
    case M_ITAL: apply_style(w, 1, 0); break;
    case M_BIG: apply_style(w, 2, 1); break;
    case M_SMALL: apply_style(w, 2, -1); break;
    case M_AL_D: case M_AL_L: case M_AL_C: case M_AL_R: apply_style(w, 3, id - M_AL_D); break;
    case M_TC0: case M_TC1: case M_TC2: case M_TC3: case M_TC4: case M_TC5: case M_TC6: case M_TC7: apply_style(w, 4, id - M_TC0); break;
    default:
        if (id >= M_BG0 && id <= M_BG5) { undo_push(w); d->s[w->cur].bg = (uint8_t)(id - M_BG0); d->modified = true; }
        else done = false;
    }
    (void)done;
    set_title(win, w);
}

/* ---------- window callbacks ---------- */
static void sw_draw(window_t *win, int cx, int cy) {
    sl_t *w = win->priv;
    int mx = mouse.x - cx, my = mouse.y - cy;
    if (w->present) {
        gfx_fill_rect(cx, cy, w->cw, w->ch, 0x00000000);
        int x, y, cw, chh; canvas_rect(w, &x, &y, &cw, &chh);
        draw_slide(w, &w->d->s[w->cur], cx + x, cy + y, cw, chh, false);
        char t[24]; ksnprintf(t, sizeof t, "%d / %d", w->cur + 1, w->d->n);
        gfx_text(&font_sm, cx + w->cw - 60, cy + w->ch - 20, t, 0x00808088);
        return;
    }
    gfx_fill_rect(cx, cy, w->cw, w->ch, COL_PILL);
    /* thumbnails */
    gfx_fill_rect(cx, cy + UI_MENU_H, TPW, w->ch - UI_MENU_H, COL_WIN);
    gfx_fill_rect(cx + TPW - 1, cy + UI_MENU_H, 1, w->ch - UI_MENU_H, COL_LINE);
    gfx_clip(cx, cy + UI_MENU_H, TPW, w->ch - UI_MENU_H - STAT_H);
    for (int i = w->th_top; i < w->d->n; i++) {
        int ty = UI_MENU_H + 10 + (i - w->th_top) * (THH + THGAP);
        if (ty > w->ch - STAT_H) break;
        char nb[8]; ksnprintf(nb, sizeof nb, "%d", i + 1);
        gfx_text(&font_sm, cx + 6, cy + ty + 4, nb, COL_INK2);
        if (i == w->cur) gfx_rrect_border(cx + 24, cy + ty - 3, THW + 6, THH + 6, 5, COL_ACC, 255);
        draw_thumb(&w->d->s[i], cx + 27, cy + ty);
    }
    gfx_clip_reset();
    /* canvas */
    int x, y, cw, chh; canvas_rect(w, &x, &y, &cw, &chh);
    gfx_rrect(cx + x + 3, cy + y + 4, cw, chh, 4, 0x00000000, 28);
    draw_slide(w, &w->d->s[w->cur], cx + x, cy + y, cw, chh, true);
    /* status */
    gfx_fill_rect(cx, cy + w->ch - STAT_H, w->cw, STAT_H, COL_WIN);
    gfx_fill_rect(cx, cy + w->ch - STAT_H, w->cw, 1, COL_LINE);
    char st[96]; ksnprintf(st, sizeof st, "Slide %d of %d   %s", w->cur + 1, w->d->n, w->msg);
    gfx_text(&font_ui, cx + 10, cy + w->ch - STAT_H + 5, st, COL_INK2);
    if (!w->ed) gfx_text(&font_sm, cx + w->cw - 270, cy + w->ch - STAT_H + 7, "Click text to edit - Ctrl+P presents", COL_INK2);
    ui_menubar_draw(&w->bar, cx, cy, w->cw);
    if (w->confirm) confirm_draw(w, cx, cy, mx, my);
}

static void present_key(sl_t *w, int ch) {
    if (ch == 27) w->present = false;
    else if (ch == KEY_RIGHT || ch == KEY_DOWN || ch == KEY_PGDN || ch == ' ' || ch == 10) { if (w->cur < w->d->n - 1) w->cur++; else w->present = false; }
    else if (ch == KEY_LEFT || ch == KEY_UP || ch == KEY_PGUP || ch == 8) goto_slide(w, w->cur - 1);
    else if (ch == KEY_HOME) goto_slide(w, 0);
    else if (ch == KEY_END) goto_slide(w, w->d->n - 1);
}
static void sw_key(window_t *win, int ch) {
    sl_t *w = win->priv;
    if (w->confirm) { if (ch == 10) confirm_do(win, w, 0); else if (ch == 27) confirm_do(win, w, 2); return; }
    if (w->present) { present_key(w, ch); return; }
    if (ch & KEY_CTRL) {
        switch (ch & 0xFF) {
        case 's': act(win, w, M_SAVE); return;
        case 'o': act(win, w, M_OPEN); return;
        case 'n': act(win, w, M_NEW); return;
        case 'p': act(win, w, M_PRESENT); return;
        case 'm': act(win, w, M_ADD); return;
        case 'j': act(win, w, M_AI); return;
        case 'b': act(win, w, M_BOLD); return;
        case 'i': act(win, w, M_ITAL); return;
        case 'd': if (!w->ed) act(win, w, M_DUP); return;
        case 'y': if (w->ed) { ued_redo(w->ue); sync_text(w); } else act(win, w, M_REDO); return;
        case 'z': if (w->ed) { ued_undo(w->ue); sync_text(w); } else act(win, w, M_UNDO); return;
        default: break;
        }
    }
    if (w->ed && w->ue) {
        if (ch == 27) { stop_edit(w); return; }
        if (ch == '\t') { if (w->ed < 3) start_edit(w, w->ed == 1 ? 2 : 1, -1); return; }
        if (ch == 10 && w->ed >= 3) { stop_edit(w); return; }
        if (ch == 10 && w->ed == 1) { if (field_exists(&w->d->s[w->cur], 2)) start_edit(w, 2, -1); else stop_edit(w); return; }
        ued_key(w->ue, ch, 8);
        for (int i = 0; i < w->ue->len; i++) if (w->ue->buf[i] == '\t' || (w->ed != 2 && w->ue->buf[i] == '\n')) w->ue->buf[i] = ' ';
        sync_text(w);
        set_title(win, w);
        return;
    }
    if (w->sel >= 0 && w->sel < w->d->s[w->cur].nobj) {                    /* an object is selected: keys act on it */
        sobj_t *o = &w->d->s[w->cur].o[w->sel]; int st = kbd_shift_down() ? 1 : 10, dx = 0, dy = 0;
        switch (ch) {
        case KEY_DEL: case 8: act(win, w, M_OB_DEL); return;
        case 10: start_edit(w, 3 + w->sel, -1); return;
        case 27: w->sel = -1; return;
        case KEY_LEFT: dx = -st; break;
        case KEY_RIGHT: dx = st; break;
        case KEY_UP: dy = -st; break;
        case KEY_DOWN: dy = st; break;
        default: return;
        }
        undo_push(w); o->x = (int16_t)imax(0, imin(1000 - o->w, o->x + dx)); o->y = (int16_t)imax(0, imin(1000 - o->h, o->y + dy)); w->d->modified = true; set_title(win, w);
        return;
    }
    switch (ch) {
    case KEY_UP: case KEY_LEFT: case KEY_PGUP: goto_slide(w, w->cur - 1); break;
    case KEY_DOWN: case KEY_RIGHT: case KEY_PGDN: goto_slide(w, w->cur + 1); break;
    case KEY_HOME: goto_slide(w, 0); break;
    case KEY_END: goto_slide(w, w->d->n - 1); break;
    case KEY_DEL: act(win, w, M_DEL); break;
    case 10: start_edit(w, 1, -1); break;
    default: break;
    }
}
static void sw_mouse(window_t *win, int lx, int ly, int buttons, int ev) {
    sl_t *w = win->priv;
    if (w->confirm) {
        if (ev == 1 && (buttons & 1)) {
            int bx = (w->cw - CF_W) / 2, by = (w->ch - CF_H) / 2;
            if (ui_hit(bx + 16, by + 84, 100, 30, lx, ly)) confirm_do(win, w, 0);
            else if (ui_hit(bx + 126, by + 84, 130, 30, lx, ly)) confirm_do(win, w, 1);
            else if (ui_hit(bx + 266, by + 84, 98, 30, lx, ly)) confirm_do(win, w, 2);
        }
        return;
    }
    if (w->present) { if (ev == 1 && (buttons & 1)) present_key(w, ' '); return; }
    int r = ui_menubar_mouse(&w->bar, lx, ly, buttons, ev);
    if (r >= 0) { act(win, w, r); return; }
    if (r == -2) return;
    if (ev == 2 || !(buttons & 1)) {
        if (w->dk == 1 && !w->moved && w->pend && w->sel >= 0) { bool hit; int off = hit_offset(w, 3 + w->sel, lx, ly, &hit); start_edit(w, 3 + w->sel, hit ? off : -1); }
        w->dk = 0; w->drag = false; return;
    }
    if (ev == 0 && w->dk && w->sel >= 0 && w->sel < w->d->s[w->cur].nobj) {            /* moving / resizing the selected object */
        int cx, cy, cw, chh; canvas_rect(w, &cx, &cy, &cw, &chh);
        if (!w->moved && imax(lx - w->dmx, w->dmx - lx) + imax(ly - w->dmy, w->dmy - ly) >= 4) { w->moved = true; w->pend = false; undo_push(w); }
        if (w->moved) {
            sobj_t *o = &w->d->s[w->cur].o[w->sel]; int dx = (lx - w->dmx) * 1000 / imax(1, cw), dy = (ly - w->dmy) * 1000 / imax(1, chh);
            if (w->dk == 1) { o->x = (int16_t)imax(0, imin(1000 - o->w, w->dox + dx)); o->y = (int16_t)imax(0, imin(1000 - o->h, w->doy + dy)); }
            else { int mn = o->kind >= SO_LINE ? 0 : 30; o->w = (int16_t)imax(mn, imin(1000 - o->x, w->dow + dx)); o->h = (int16_t)imax(mn, imin(1000 - o->y, w->doh + dy)); }
            w->d->modified = true; set_title(win, w);
        }
        return;
    }
    if (ev == 0 && w->drag && w->ue) {                                   /* drag-select inside the field being edited */
        bool hit; int off = hit_offset(w, w->ed, lx, ly, &hit);
        if (off >= 0) { int row, col; ued_rc(w->ue, off, &row, &col); ued_click(w->ue, row, col, true); }
        return;
    }
    if (ev != 1) return;
    if (lx < TPW && ly > UI_MENU_H && ly < w->ch - STAT_H) {             /* thumbnails */
        int i = w->th_top + (ly - UI_MENU_H - 10 + (THH + THGAP)) / (THH + THGAP) - 1;
        if (ly - UI_MENU_H - 10 < 0) i = w->th_top;
        if (i >= 0 && i < w->d->n) goto_slide(w, i);
        return;
    }
    {   /* shapes sit above title and text */
        slide_t *sl = &w->d->s[w->cur];
        int cx, cy, cw, chh; canvas_rect(w, &cx, &cy, &cw, &chh);
        if (w->ed >= 3) { bool hit; hit_offset(w, w->ed, lx, ly, &hit); if (hit) goto text_click; }
        if (w->sel >= 0 && w->sel < sl->nobj) {                                        /* resize handle of the selected object */
            const sobj_t *o = &sl->o[w->sel]; int hx = cx + cw * (o->x + o->w) / 1000, hy = cy + chh * (o->y + o->h) / 1000;
            if (lx >= hx - 8 && lx <= hx + 8 && ly >= hy - 8 && ly <= hy + 8) {
                stop_edit(w); w->dk = 2; w->moved = false; w->pend = false; w->dmx = lx; w->dmy = ly; w->dow = o->w; w->doh = o->h; return;
            }
        }
        for (int k = sl->nobj - 1; k >= 0; k--) {
            const sobj_t *o = &sl->o[k];
            int x0 = cx + cw * o->x / 1000, y0 = cy + chh * o->y / 1000, x1 = x0 + cw * o->w / 1000, y1 = y0 + chh * o->h / 1000;
            int pad = o->kind >= SO_LINE ? 8 : 0;
            if (lx >= x0 - pad && lx < x1 + pad && ly >= y0 - pad && ly < y1 + pad) {
                bool was = w->sel == k;
                if (w->ed != 3 + k) stop_edit(w);
                w->sel = k; w->dk = 1; w->moved = false; w->pend = was; w->dmx = lx; w->dmy = ly; w->dox = o->x; w->doy = o->y;
                return;
            }
        }
        if (w->sel >= 0) w->sel = -1;
    }
    text_click:
    for (int which = 1; which <= 2 || which == w->ed; which = (which == 2 && w->ed >= 3) ? w->ed : which + 1) {
        bool hit; int off = hit_offset(w, which, lx, ly, &hit);
        if (hit) {
            start_edit(w, which, off);
            if (w->ue) { int row, col; ued_rc(w->ue, imax(0, off), &row, &col); ued_click(w->ue, row, col, kbd_shift_down()); w->drag = true; }
            return;
        }
    }
    stop_edit(w);
}
static void sw_wheel(window_t *win, int dz) {
    sl_t *w = win->priv;
    if (w->present) { goto_slide(w, w->cur + (dz > 0 ? 1 : -1)); return; }
    int vis = imax(1, (w->ch - UI_MENU_H - STAT_H) / (THH + THGAP));
    if (mouse.x - win->x < TPW + 2) w->th_top = imax(0, imin(imax(0, w->d->n - vis), w->th_top + dz));
    else goto_slide(w, w->cur + (dz > 0 ? 1 : -1));
}
static void sw_resize(window_t *win, int cw, int ch) { sl_t *w = win->priv; w->cw = cw; w->ch = ch; }
static void sw_destroy(window_t *win) {
    sl_t *w = win->priv;
    stop_edit(w);
    snaps_free(w->und, &w->nund); snaps_free(w->red, &w->nred);
    deck_free(w->d);
}

window_t *app_slides(int x, int y) {
    window_t *win = kzalloc(sizeof *win);
    sl_t *w = kzalloc(sizeof *w);
    if (!win || !w) { kfree(win); kfree(w); return NULL; }
    w->d = deck_new();
    if (!w->d) { kfree(win); kfree(w); return NULL; }
    w->dir = fs_root(); w->bar.menus = menus; w->bar.nmenus = 6; w->bar.open = -1; w->bar.hot = -1; w->sel = -1;
    win->x = x; win->y = y; win->w = 900; win->h = 540 + TITLE_H;
    w->cw = win->w - 2; w->ch = win->h - TITLE_H - 1;
    win->draw = sw_draw; win->key = sw_key; win->mouse = sw_mouse; win->wheel = sw_wheel; win->destroy = sw_destroy; win->resize = sw_resize; win->can_close = sw_can_close; win->poll = sw_poll;
    win->minw = 560; win->minh = 360; win->want_hover = true; win->animate = false; win->priv = w;
    set_title(win, w);
    return win;
}

window_t *app_slides_file(int x, int y, uint32_t dir, const char *name) {
    window_t *w = app_slides(x, y);
    if (w) cb_open(w, dir, name);
    return w;
}
