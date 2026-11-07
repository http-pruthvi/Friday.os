#include "rich.h"
#include "office.h"
#include "pdfw.h"

/* PDF export for the Writer: A4, standard Helvetica fonts (not embedded), own line breaking, no compression.
 * All positions are kept in milli-points (1/1000 pt) so no floating point is needed. */

typedef struct { char *p; size_t n, cap; bool bad; } pb_t;
static void pb_add(pb_t *b, const char *s, size_t n) {
    if (b->bad) return;
    if (b->n + n + 1 > b->cap) {
        size_t nc = b->cap ? b->cap * 2 : 16384;
        while (nc < b->n + n + 1) nc *= 2;
        char *np = kmalloc(nc);
        if (!np) { b->bad = true; return; }
        if (b->n) memcpy(np, b->p, b->n);
        kfree(b->p); b->p = np; b->cap = nc;
    }
    memcpy(b->p + b->n, s, n); b->n += n; b->p[b->n] = 0;
}
static void pb_s(pb_t *b, const char *s) { pb_add(b, s, kstrlen(s)); }
static void pb_ch(pb_t *b, char c) { pb_add(b, &c, 1); }
static void pb_milli(pb_t *b, long v) {              /* "12.34" */
    char t[24]; if (v < 0) { pb_ch(b, '-'); v = -v; }
    ksnprintf(t, sizeof t, "%d.%02d", (int)(v / 1000), (int)((v % 1000) / 10)); pb_s(b, t);
}
static void pb_int(pb_t *b, long v) { char t[24]; ksnprintf(t, sizeof t, "%d", (int)v); pb_s(b, t); }
static void pb_rgb(pb_t *b, uint32_t c) {
    for (int k = 16; k >= 0; k -= 8) { int v = (int)((c >> k) & 255); pb_milli(b, v * 1000 / 255); pb_ch(b, ' '); }
}

#define PW 595000L
#define PH 842000L
#define PM 57000L
static const uint32_t HI_RGB[8] = { 0, 0xFFF176, 0xA5D6A7, 0x80DEEA, 0xF8BBD0, 0xFFCC80, 0xD0D0D5, 0xEF9A9A };

static long cw_milli(char c, uint16_t st) {
    int i = (c >= 32 && c <= 126) ? c - 32 : 0;
    return (long)((st & RS_B) ? PDFW_BOLD[i] : PDFW_REG[i]) * WF_PT[RS_SIZE(st)];
}

typedef struct { pb_t cs; int *pg; int npg, pgcap; long y; } pdf_t;

static void new_page(pdf_t *P) {
    if (P->npg >= P->pgcap) {
        int nc = P->pgcap ? P->pgcap * 2 : 16; int *np = kmalloc((size_t)nc * sizeof(int));
        if (!np) { P->cs.bad = true; return; }
        if (P->npg) memcpy(np, P->pg, (size_t)P->npg * sizeof(int));
        kfree(P->pg); P->pg = np; P->pgcap = nc;
    }
    P->pg[P->npg++] = (int)P->cs.n;
    P->y = PH - PM;
}

static void put_text(pb_t *b, const char *s, int n) {
    pb_ch(b, '(');
    for (int i = 0; i < n; i++) {
        char c = s[i];
        if (c == '(' || c == ')' || c == '\\') pb_ch(b, '\\');
        pb_ch(b, c);
    }
    pb_s(b, ") Tj\n");
}
static void font_sel(pb_t *b, uint16_t st) {
    char t[24]; ksnprintf(t, sizeof t, "/F%d %d Tf\n", 1 + ((st & RS_B) ? 1 : 0) + ((st & RS_I) ? 2 : 0), WF_PT[RS_SIZE(st)]); pb_s(b, t);
}

static void do_line(pdf_t *P, const rdoc_t *d, int a, int e, long x0, long avail, int align, bool last, long lh, long base_off, const char *marker, uint16_t mst) {
    pb_t *c = &P->cs;
    while (e > a && d->t[e - 1] == ' ') e--;
    long w = 0; int nsp = 0;
    for (int i = a; i < e; i++) { w += cw_milli(d->t[i], d->s[i]); if (d->t[i] == ' ') nsp++; }
    long x = x0, extra = 0;
    if (align == RA_CENTER) x = x0 + (avail - w) / 2;
    else if (align == RA_RIGHT) x = x0 + avail - w;
    else if (align == RA_JUSTIFY && !last && nsp > 0 && w < avail) extra = (avail - w) / nsp;
    if (x < x0) x = x0;
    long base = P->y - base_off;
    if (marker) {
        pb_s(c, "BT\n"); font_sel(c, mst); pb_rgb(c, RD_PALETTE[RS_COLOR(mst)]); pb_s(c, "rg\n1 0 0 1 ");
        long mw = 0; for (const char *m = marker; *m; m++) mw += cw_milli(*m == '\x95' ? 'o' : *m, mst);
        pb_milli(c, x0 - mw - 4000); pb_ch(c, ' '); pb_milli(c, base); pb_s(c, " Tm\n"); put_text(c, marker, (int)kstrlen(marker)); pb_s(c, "ET\n");
    }
    int i = a;
    while (i < e) {
        uint16_t st = d->s[i]; int j = i; long rw = 0; int rsp = 0;
        while (j < e && d->s[j] == st) { rw += cw_milli(d->t[j], st); if (d->t[j] == ' ') rsp++; j++; }
        rw += extra * rsp;
        int sz = WF_PT[RS_SIZE(st)];
        if (RS_HI(st)) { pb_rgb(c, HI_RGB[RS_HI(st)]); pb_s(c, "rg\n"); pb_milli(c, x); pb_ch(c, ' '); pb_milli(c, base - sz * 200L); pb_ch(c, ' '); pb_milli(c, rw); pb_ch(c, ' '); pb_milli(c, sz * 1200L); pb_s(c, " re f\n"); }
        pb_s(c, "BT\n"); font_sel(c, st); pb_rgb(c, RD_PALETTE[RS_COLOR(st)]); pb_s(c, "rg\n");
        pb_milli(c, extra); pb_s(c, " Tw\n1 0 0 1 "); pb_milli(c, x); pb_ch(c, ' '); pb_milli(c, base); pb_s(c, " Tm\n");
        put_text(c, d->t + i, j - i);
        pb_s(c, "ET\n");
        if (st & (RS_U | RS_S)) {
            pb_rgb(c, RD_PALETTE[RS_COLOR(st)]); pb_s(c, "RG\n"); pb_milli(c, sz * 60L); pb_s(c, " w\n");
            if (st & RS_U) { pb_milli(c, x); pb_ch(c, ' '); pb_milli(c, base - sz * 120L); pb_s(c, " m "); pb_milli(c, x + rw); pb_ch(c, ' '); pb_milli(c, base - sz * 120L); pb_s(c, " l S\n"); }
            if (st & RS_S) { pb_milli(c, x); pb_ch(c, ' '); pb_milli(c, base + sz * 280L); pb_s(c, " m "); pb_milli(c, x + rw); pb_ch(c, ' '); pb_milli(c, base + sz * 280L); pb_s(c, " l S\n"); }
        }
        x += rw; i = j;
    }
    (void)lh;
}

bool pdf_export(const rdoc_t *d, uint8_t **out, size_t *outn) {
    pdf_t P; memset(&P, 0, sizeof P);
    new_page(&P);
    int start = 0, p = 0, ord = 0;
    for (;;) {
        int end = start; while (end < d->len && d->t[end] != '\n') end++;
        rpara_t pa = d->pa[p < d->npa ? p : d->npa - 1];
        if (pa.list == RL_NUMBER) ord = (p > 0 && d->pa[p - 1].list == RL_NUMBER) ? ord + 1 : 1;
        long x0 = PM + pa.indent * 18000L + (pa.list ? 18000L : 0), avail = PW - PM - x0;
        uint16_t mark = end < d->len ? d->s[end] : (end > start ? d->s[end - 1] : d->cur);
        char mk[16]; const char *marker = NULL;
        if (pa.list == RL_BULLET) { mk[0] = '\x95'; mk[1] = 0; marker = mk; }
        else if (pa.list == RL_NUMBER) { ksnprintf(mk, sizeof mk, "%d.", ord); marker = mk; }
        int ls = start;
        for (;;) {
            long w = 0; int lastsp = -1, i = ls, brk = -1;
            while (i < end) {
                long cwm = cw_milli(d->t[i], d->s[i]);
                if (w + cwm > avail && i > ls) { if (d->t[i] == ' ') lastsp = i; brk = i; break; }
                if (d->t[i] == ' ') lastsp = i;
                w += cwm; i++;
            }
            int le, nxt; bool last = false;
            if (brk < 0) { le = end; nxt = end; last = true; }
            else if (lastsp > ls) { le = lastsp; nxt = lastsp + 1; }
            else if (d->t[brk] == ' ') { le = brk; nxt = brk + 1; }
            else { le = brk; nxt = brk; }
            long maxsz = 0;
            for (int k = ls; k < le; k++) { long s = WF_PT[RS_SIZE(d->s[k])]; if (s > maxsz) maxsz = s; }
            if (le == ls) maxsz = WF_PT[RS_SIZE(mark)];
            long lh = maxsz * 1250L;
            if (P.y - lh < PM) new_page(&P);
            do_line(&P, d, ls, le, x0, avail, pa.align, last, lh, maxsz * 950L, ls == start ? marker : NULL, mark);
            P.y -= lh;
            if (last) break;
            ls = nxt;
        }
        P.y -= 6000;
        if (end >= d->len) break;
        start = end + 1; p++;
    }
    if (P.cs.bad) { kfree(P.cs.p); kfree(P.pg); return false; }

    /* assemble the file */
    pb_t o = { 0 }; long *off = kmalloc(sizeof(long) * (size_t)(7 + P.npg * 2)); int nobj = 6 + P.npg * 2;
    if (!off) { kfree(P.cs.p); kfree(P.pg); return false; }
    pb_s(&o, "%PDF-1.4\n%\xE2\xE3\xCF\xD3\n");
    char t[160];
    #define OBJ(k) do { off[k] = (long)o.n; ksnprintf(t, sizeof t, "%d 0 obj\n", (int)(k)); pb_s(&o, t); } while (0)
    OBJ(1); pb_s(&o, "<< /Type /Catalog /Pages 2 0 R >>\nendobj\n");
    OBJ(2); pb_s(&o, "<< /Type /Pages /Count "); pb_int(&o, P.npg); pb_s(&o, " /Kids [");
    for (int i = 0; i < P.npg; i++) { ksnprintf(t, sizeof t, "%d 0 R ", 7 + i * 2); pb_s(&o, t); }
    pb_s(&o, "] >>\nendobj\n");
    static const char *fn[4] = { "Helvetica", "Helvetica-Bold", "Helvetica-Oblique", "Helvetica-BoldOblique" };
    for (int f = 0; f < 4; f++) { OBJ(3 + f); ksnprintf(t, sizeof t, "<< /Type /Font /Subtype /Type1 /BaseFont /%s /Encoding /WinAnsiEncoding >>\nendobj\n", fn[f]); pb_s(&o, t); }
    for (int i = 0; i < P.npg; i++) {
        size_t s = (size_t)P.pg[i], e = i + 1 < P.npg ? (size_t)P.pg[i + 1] : P.cs.n;
        OBJ(7 + i * 2);
        ksnprintf(t, sizeof t, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 595 842] /Resources << /Font << /F1 3 0 R /F2 4 0 R /F3 5 0 R /F4 6 0 R >> >> /Contents %d 0 R >>\nendobj\n", 8 + i * 2); pb_s(&o, t);
        OBJ(8 + i * 2);
        ksnprintf(t, sizeof t, "<< /Length %d >>\nstream\n", (int)(e - s)); pb_s(&o, t); pb_add(&o, P.cs.p + s, e - s); pb_s(&o, "endstream\nendobj\n");
    }
    long xr = (long)o.n;
    ksnprintf(t, sizeof t, "xref\n0 %d\n0000000000 65535 f \n", nobj + 1); pb_s(&o, t);
    for (int i = 1; i <= nobj; i++) { ksnprintf(t, sizeof t, "%010d 00000 n \n", (int)off[i]); pb_s(&o, t); }
    ksnprintf(t, sizeof t, "trailer\n<< /Size %d /Root 1 0 R >>\nstartxref\n%d\n%%%%EOF\n", nobj + 1, (int)xr); pb_s(&o, t);
    kfree(off); kfree(P.cs.p); kfree(P.pg);
    if (o.bad) { kfree(o.p); return false; }
    *out = (uint8_t *)o.p; *outn = o.n;
    return true;
}
