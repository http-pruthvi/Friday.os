#include "sheet.h"
#include "office.h"

/* .xlsx (Office Open XML) import/export for Sheets: one worksheet, numbers, text, formulas (+ cached values), no styles. */

typedef struct { char *p; size_t n, cap; bool bad; } xb_t;
static void xb_add(xb_t *b, const char *s, size_t n) {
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
static void xb_s(xb_t *b, const char *s) { xb_add(b, s, kstrlen(s)); }
static void xb_esc(xb_t *b, const char *s) {
    for (; *s; s++) {
        if (*s == '&') xb_s(b, "&amp;"); else if (*s == '<') xb_s(b, "&lt;"); else if (*s == '>') xb_s(b, "&gt;");
        else if (*s == '"') xb_s(b, "&quot;"); else if ((unsigned char)*s >= 32 || *s == '\t') xb_add(b, s, 1);
    }
}

#define XF_MAX 200
static int xf_index(const uint16_t *xf, int n, uint16_t f) { for (int i = 0; i < n; i++) if (xf[i] == f) return i + 1; return 0; }   /* 0 = default style */
static void hex6(char *o, uint32_t rgb) { static const char H[] = "0123456789ABCDEF"; for (int i = 0; i < 6; i++) o[i] = H[(rgb >> (20 - 4 * i)) & 15]; o[6] = 0; }

bool xlsx_export(const sheet_t *sh, uint8_t **out, size_t *outn) {
    uint16_t xf[XF_MAX]; int nxf = 0;
    for (int r = 0; r < sh->used_rows; r++) for (int c = 0; c < sh->used_cols; c++) {
        uint16_t f = (uint16_t)(sheet_getfmt(sh, c, r) & ~SF_ITALIC);
        if (f && nxf < XF_MAX && !xf_index(xf, nxf, f)) xf[nxf++] = f;
    }
    xb_t sx = { 0 };
    xb_s(&sx, "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n<worksheet xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\">");
    bool anyw = false;
    for (int c = 0; c < SH_COLS; c++) if (sh->colw[c]) anyw = true;
    if (anyw) {
        xb_s(&sx, "<cols>");
        for (int c = 0; c < SH_COLS; c++) if (sh->colw[c]) {
            int w100 = sh->colw[c] * 100 / 7; char t[96];
            ksnprintf(t, sizeof t, "<col min=\"%d\" max=\"%d\" width=\"%d.%02d\" customWidth=\"1\"/>", c + 1, c + 1, w100 / 100, w100 % 100); xb_s(&sx, t);
        }
        xb_s(&sx, "</cols>");
    }
    xb_s(&sx, "<sheetData>");
    for (int r = 0; r < sh->used_rows; r++) {
        bool any = false;
        for (int c = 0; c < sh->used_cols; c++) if (sheet_text(sh, c, r)[0] || sheet_getfmt(sh, c, r)) any = true;
        if (!any) continue;
        char t[40]; ksnprintf(t, sizeof t, "<row r=\"%d\">", r + 1); xb_s(&sx, t);
        for (int c = 0; c < sh->used_cols; c++) {
            const char *raw = sheet_text(sh, c, r);
            int si = xf_index(xf, nxf, (uint16_t)(sheet_getfmt(sh, c, r) & ~SF_ITALIC));
            char ref[16], sat[24]; sheet_cellname(c, r, ref, sizeof ref);
            sat[0] = 0; if (si) ksnprintf(sat, sizeof sat, " s=\"%d\"", si);
            if (!raw[0]) { if (si) { xb_s(&sx, "<c r=\""); xb_s(&sx, ref); xb_s(&sx, "\""); xb_s(&sx, sat); xb_s(&sx, "/>"); } continue; }
            const sval_t *v = sheet_val(sh, c, r);
            char val[40]; sheet_fmt(v, val, sizeof val);
            xb_s(&sx, "<c r=\""); xb_s(&sx, ref); xb_s(&sx, "\""); xb_s(&sx, sat);
            if (raw[0] == '=' && raw[1]) {
                const char *ty = v->t == SV_TEXT ? " t=\"str\"" : v->t == SV_BOOL ? " t=\"b\"" : v->t == SV_ERR ? " t=\"e\"" : "";
                xb_s(&sx, ty); xb_s(&sx, "><f>"); xb_esc(&sx, raw + 1); xb_s(&sx, "</f><v>");
                if (v->t == SV_BOOL) xb_s(&sx, v->n ? "1" : "0"); else xb_esc(&sx, val);
                xb_s(&sx, "</v></c>");
            } else if (v->t == SV_NUM) { xb_s(&sx, "><v>"); xb_s(&sx, val); xb_s(&sx, "</v></c>"); }
            else { xb_s(&sx, " t=\"inlineStr\"><is><t xml:space=\"preserve\">"); xb_esc(&sx, raw); xb_s(&sx, "</t></is></c>"); }
        }
        xb_s(&sx, "</row>");
    }
    xb_s(&sx, "</sheetData>");
    for (int i = 0; i < sh->ncf; i++) {                                       /* conditional formatting rules (newest = priority 1) */
        const scf_t *r = &sh->cf[i]; char rg[40], a1[16], a2[16], t[240], na[40], nb[40];
        sheet_cellname(r->c1, r->r1, a1, sizeof a1); sheet_cellname(r->c2, r->r2, a2, sizeof a2);
        ksnprintf(rg, sizeof rg, "%s:%s", a1, a2);
        sval_t va = { SV_NUM, r->a, "" }, vb = { SV_NUM, r->b, "" }; sheet_fmt(&va, na, sizeof na); sheet_fmt(&vb, nb, sizeof nb);
        ksnprintf(t, sizeof t, "<conditionalFormatting sqref=\"%s\">", rg); xb_s(&sx, t);
        int pri = sh->ncf - i, dxf = r->fill & 7;
        if (r->op == CF_SCALE) {
            sval_t vm = { SV_NUM, (r->a + r->b) / 2, "" }; char nm[40]; sheet_fmt(&vm, nm, sizeof nm);
            ksnprintf(t, sizeof t, "<cfRule type=\"colorScale\" priority=\"%d\"><colorScale><cfvo type=\"num\" val=\"%s\"/><cfvo type=\"num\" val=\"%s\"/><cfvo type=\"num\" val=\"%s\"/>", pri, na, nm, nb); xb_s(&sx, t);
            xb_s(&sx, "<color rgb=\"FFF8696B\"/><color rgb=\"FFFFEB84\"/><color rgb=\"FF63BE7B\"/></colorScale></cfRule>");
        } else if (r->op == CF_BLANK) {
            ksnprintf(t, sizeof t, "<cfRule type=\"containsBlanks\" dxfId=\"%d\" priority=\"%d\"><formula>LEN(TRIM(%s))=0</formula></cfRule>", dxf, pri, a1); xb_s(&sx, t);
        } else if (r->op == CF_HAS) {
            ksnprintf(t, sizeof t, "<cfRule type=\"containsText\" dxfId=\"%d\" priority=\"%d\" operator=\"containsText\" text=\"", dxf, pri); xb_s(&sx, t); xb_esc(&sx, r->s);
            xb_s(&sx, "\"><formula>NOT(ISERROR(SEARCH(\""); xb_esc(&sx, r->s); xb_s(&sx, "\","); xb_s(&sx, a1); xb_s(&sx, ")))</formula></cfRule>");
        } else {
            const char *op = r->op == CF_GT ? "greaterThan" : r->op == CF_LT ? "lessThan" : "equal";
            ksnprintf(t, sizeof t, "<cfRule type=\"cellIs\" dxfId=\"%d\" priority=\"%d\" operator=\"%s\"><formula>", dxf, pri, op); xb_s(&sx, t);
            if (r->op == CF_EQ && r->s[0]) { xb_s(&sx, "\""); xb_esc(&sx, r->s); xb_s(&sx, "\""); } else xb_s(&sx, na);
            xb_s(&sx, "</formula></cfRule>");
        }
        xb_s(&sx, "</conditionalFormatting>");
    }
    xb_s(&sx, "</worksheet>");
    static const char ct[] = "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n<Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\"><Default Extension=\"rels\" ContentType=\"application/vnd.openxmlformats-package.relationships+xml\"/><Default Extension=\"xml\" ContentType=\"application/xml\"/><Override PartName=\"/xl/workbook.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.spreadsheetml.sheet.main+xml\"/><Override PartName=\"/xl/worksheets/sheet1.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.spreadsheetml.worksheet+xml\"/><Override PartName=\"/xl/styles.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.spreadsheetml.styles+xml\"/></Types>";
    static const char rels[] = "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\"><Relationship Id=\"rId1\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/officeDocument\" Target=\"xl/workbook.xml\"/></Relationships>";
    static const char wb[] = "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n<workbook xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\" xmlns:r=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships\"><sheets><sheet name=\"Sheet1\" sheetId=\"1\" r:id=\"rId1\"/></sheets></workbook>";
    static const char wrels[] = "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\"><Relationship Id=\"rId1\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/worksheet\" Target=\"worksheets/sheet1.xml\"/><Relationship Id=\"rId2\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/styles\" Target=\"styles.xml\"/></Relationships>";
    xb_t st = { 0 };
    xb_s(&st, "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n<styleSheet xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\"><numFmts count=\"1\"><numFmt numFmtId=\"164\" formatCode=\"&quot;$&quot;#,##0.00\"/></numFmts>");
    { char t[64]; ksnprintf(t, sizeof t, "<fonts count=\"%d\">", nxf + 1); xb_s(&st, t); }
    xb_s(&st, "<font><sz val=\"11\"/><name val=\"Calibri\"/></font>");
    for (int i = 0; i < nxf; i++) {
        char col[8]; hex6(col, SF_TEXT_RGB[SF_TCOL(xf[i])]);
        xb_s(&st, "<font>"); if (xf[i] & SF_BOLD) xb_s(&st, "<b/>");
        xb_s(&st, "<sz val=\"11\"/><color rgb=\"FF"); xb_s(&st, col); xb_s(&st, "\"/><name val=\"Calibri\"/></font>");
    }
    { char t[48]; ksnprintf(t, sizeof t, "</fonts><fills count=\"%d\">", nxf + 2); xb_s(&st, t); }
    xb_s(&st, "<fill><patternFill patternType=\"none\"/></fill><fill><patternFill patternType=\"gray125\"/></fill>");
    for (int i = 0; i < nxf; i++) {
        if (!SF_FILL(xf[i])) { xb_s(&st, "<fill><patternFill patternType=\"none\"/></fill>"); continue; }
        char col[8]; hex6(col, SF_FILL_RGB[SF_FILL(xf[i])]);
        xb_s(&st, "<fill><patternFill patternType=\"solid\"><fgColor rgb=\"FF"); xb_s(&st, col); xb_s(&st, "\"/><bgColor indexed=\"64\"/></patternFill></fill>");
    }
    xb_s(&st, "</fills><borders count=\"1\"><border><left/><right/><top/><bottom/><diagonal/></border></borders><cellStyleXfs count=\"1\"><xf numFmtId=\"0\" fontId=\"0\" fillId=\"0\" borderId=\"0\"/></cellStyleXfs>");
    { char t[160]; ksnprintf(t, sizeof t, "<cellXfs count=\"%d\"><xf numFmtId=\"0\" fontId=\"0\" fillId=\"0\" borderId=\"0\" xfId=\"0\"/>", nxf + 1); xb_s(&st, t); }
    static const int nfid[8] = { 0, 1, 2, 10, 164, 3, 0, 0 };
    static const char *const hal[4] = { NULL, "left", "center", "right" };
    for (int i = 0; i < nxf; i++) {
        char t[320]; int al = SF_ALIGN(xf[i]);
        ksnprintf(t, sizeof t, "<xf numFmtId=\"%d\" fontId=\"%d\" fillId=\"%d\" borderId=\"0\" xfId=\"0\" applyNumberFormat=\"1\" applyFont=\"1\" applyFill=\"1\"%s>", nfid[SF_NUM(xf[i])], i + 1, SF_FILL(xf[i]) ? i + 2 : 0, al ? " applyAlignment=\"1\"" : "");
        xb_s(&st, t);
        if (al) { xb_s(&st, "<alignment horizontal=\""); xb_s(&st, hal[al]); xb_s(&st, "\"/>"); }
        xb_s(&st, "</xf>");
    }
    xb_s(&st, "</cellXfs><cellStyles count=\"1\"><cellStyle name=\"Normal\" xfId=\"0\" builtinId=\"0\"/></cellStyles>");
    xb_s(&st, "<dxfs count=\"8\">");
    for (int i = 0; i < 8; i++) { char col[8], t[160]; hex6(col, SF_FILL_RGB[i]); ksnprintf(t, sizeof t, "<dxf><fill><patternFill><bgColor rgb=\"FF%s\"/></patternFill></fill></dxf>", col); xb_s(&st, t); }
    xb_s(&st, "</dxfs></styleSheet>");

    bool ok = !sx.bad && !st.bad;
    zipw_t z; zipw_init(&z);
    if (ok) ok = zipw_add(&z, "[Content_Types].xml", ct, sizeof ct - 1) && zipw_add(&z, "_rels/.rels", rels, sizeof rels - 1)
              && zipw_add(&z, "xl/workbook.xml", wb, sizeof wb - 1) && zipw_add(&z, "xl/_rels/workbook.xml.rels", wrels, sizeof wrels - 1)
              && zipw_add(&z, "xl/styles.xml", st.p, st.n) && zipw_add(&z, "xl/worksheets/sheet1.xml", sx.p, sx.n);
    kfree(sx.p); kfree(st.p);
    if (!ok) { uint8_t *junk = zipw_finish(&z, outn); kfree(junk); return false; }
    *out = zipw_finish(&z, outn);
    return *out != NULL;
}

/* ---------------- import ---------------- */
static bool nm_is(const xnode_t *n, const char *local) {
    const char *c = n->name; for (const char *p = c; *p; p++) if (*p == ':') c = p + 1;
    return !kstrcmp(c, local);
}
static const xnode_t *kid(const xnode_t *n, const char *local) { for (const xnode_t *c = n ? n->child : NULL; c; c = c->next) if (nm_is(c, local)) return c; return NULL; }

static void gather_text(const xnode_t *n, char *out, int max) {      /* all <t> text below n, concatenated (skips phonetic runs) */
    for (const xnode_t *c = n->child; c; c = c->next) {
        if (nm_is(c, "t")) { int l = (int)kstrlen(out); const char *t = xml_text(c); while (*t && l < max - 1) out[l++] = *t++; out[l] = 0; }
        else if (nm_is(c, "r") || nm_is(c, "is")) gather_text(c, out, max);
    }
}

static char to_ascii_fix(const char **pp) {                           /* one UTF-8 char -> ASCII approximation */
    const uint8_t *p = (const uint8_t *)*pp; uint32_t cp = *p; int more = cp >= 0xF0 ? 3 : cp >= 0xE0 ? 2 : cp >= 0xC0 ? 1 : 0;
    if (more) cp &= (0x3Fu >> more);
    p++;
    for (int k = 0; k < more && (*p & 0xC0) == 0x80; k++) cp = (cp << 6) | (*p++ & 0x3F);
    *pp = (const char *)p;
    if (cp < 128) return (char)cp;
    if (cp == 0x2018 || cp == 0x2019) return '\'';
    if (cp == 0x201C || cp == 0x201D) return '"';
    if (cp == 0x2013 || cp == 0x2014) return '-';
    if (cp == 0xA0) return ' ';
    return '?';
}
static void ascii_copy(char *dst, const char *src, int max) { int o = 0; while (*src && o < max - 1) { char c = to_ascii_fix(&src); if (c == '\n' || c == '\r' || c == '\t') c = ' '; if (c >= 32) dst[o++] = c; } dst[o] = 0; }

static bool sci_to_plain(const char *s, char *out, int max) {         /* "1.5E-3" -> "0.0015" (up to 6 decimals), plain numbers pass through */
    const char *e = s; while (*e && *e != 'E' && *e != 'e') e++;
    if (!*e) { kstrcpy_n(out, s, (size_t)max); return true; }
    int ex = 0, neg = 0; const char *q = e + 1; if (*q == '-') { neg = 1; q++; } else if (*q == '+') q++;
    while (*q >= '0' && *q <= '9') { ex = ex * 10 + (*q - '0'); if (ex > 40) return false; q++; }
    if (neg) ex = -ex;
    char dg[48]; int nd = 0, dot = -1, sign = 0; const char *p = s;
    if (*p == '-') { sign = 1; p++; }
    for (; p < e && nd < 40; p++) { if (*p == '.') dot = nd; else if (*p >= '0' && *p <= '9') dg[nd++] = *p; else return false; }
    if (dot < 0) dot = nd;
    int pos = dot + ex, o = 0;
    char t[100];
    if (sign) t[o++] = '-';
    if (pos <= 0) { t[o++] = '0'; t[o++] = '.'; for (int i = 0; i < -pos && o < 90; i++) t[o++] = '0'; for (int i = 0; i < nd && o < 96; i++) t[o++] = dg[i]; }
    else { for (int i = 0; i < pos && o < 90; i++) t[o++] = i < nd ? dg[i] : '0'; if (pos < nd) { t[o++] = '.'; for (int i = pos; i < nd && o < 96; i++) t[o++] = dg[i]; } }
    t[o] = 0;
    kstrcpy_n(out, t, (size_t)max);
    return true;
}

static int katoi_(const char *p) { int v = 0; while (*p >= '0' && *p <= '9' && v < 100000) v = v * 10 + (*p++ - '0'); return v; }
static int hexv(char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; }
static bool node_rgb(const xnode_t *n, uint32_t *rgb) {              /* <color rgb="FFRRGGBB"/> -> 0xRRGGBB; theme/indexed colours are ignored */
    const char *a = n ? xml_attr(n, "rgb") : NULL;
    if (!a) return false;
    size_t l = kstrlen(a); if (l != 8 && l != 6) return false;
    a += l - 6; uint32_t v = 0;
    for (int i = 0; i < 6; i++) { int d = hexv(a[i]); if (d < 0) return false; v = (v << 4) | (uint32_t)d; }
    *rgb = v; return true;
}
static int near_pal(const uint32_t *pal, int from, uint32_t rgb) {     /* nearest palette entry >= from (sum of channel differences) */
    int best = from, bd = 1 << 30;
    for (int i = from; i < 8; i++) {
        int d = 0; for (int sh = 0; sh < 24; sh += 8) { int a = (int)((rgb >> sh) & 255) - (int)((pal[i] >> sh) & 255); d += a < 0 ? -a : a; }
        if (d < bd) { bd = d; best = i; }
    }
    return best;
}
static int numfmt_of(int id, const char *code) {                       /* -> sheet number format 0..5 */
    if (id == 1) return 1;
    if (id == 2 || id == 4) return 2;
    if (id == 9 || id == 10) return 3;
    if (id == 3) return 5;
    if (id >= 164 && code) {
        bool dollar = false, pct = false, comma = false, dot = false;
        for (const char *p = code; *p; p++) { if (*p == '$') dollar = true; else if (*p == '%') pct = true; else if (*p == ',') comma = true; else if (*p == '.') dot = true; }
        if (pct) return 3;
        if (dollar) return 4;
        if (comma && !dot) return 5;
        if (dot) return 2;
        return 1;
    }
    return 0;
}
static int load_styles(zip_t *z, uint16_t *xf, int max) {              /* parses xl/styles.xml -> cellXfs as sheet format words; returns count */
    int i = zip_find(z, "xl/styles.xml"); if (i < 0) return 0;
    size_t n; uint8_t *buf = zip_read(z, i, &n); xnode_t *root = buf ? xml_parse((const char *)buf, n) : NULL;
    int cnt = 0;
    if (root) {
        const xnode_t *fonts = kid(root, "fonts"), *fills = kid(root, "fills"), *xfs = kid(root, "cellXfs"), *nfs = kid(root, "numFmts");
        int nfont = 0, nfill = 0;
        for (const xnode_t *f = fonts ? fonts->child : NULL; f; f = f->next) nfont++;
        for (const xnode_t *f = fills ? fills->child : NULL; f; f = f->next) nfill++;
        uint16_t *fo = kzalloc(sizeof(uint16_t) * (size_t)(nfont + 1)), *fi = kzalloc(sizeof(uint16_t) * (size_t)(nfill + 1));   /* fo: bold | colour<<4, fi: fill idx */
        if (fo && fi) {
            int k = 0;
            for (const xnode_t *f = fonts ? fonts->child : NULL; f; f = f->next, k++) {
                uint32_t rgb; int tc = 0;
                if (kid(f, "b")) fo[k] |= SF_BOLD;
                if (node_rgb(kid(f, "color"), &rgb) && rgb != 0x000000 && rgb != 0x1D1D1F) tc = near_pal(SF_TEXT_RGB, 1, rgb);
                fo[k] |= (uint16_t)(tc << 4);
            }
            k = 0;
            for (const xnode_t *f = fills ? fills->child : NULL; f; f = f->next, k++) {
                const xnode_t *pf = kid(f, "patternFill"); const char *pt = pf ? xml_attr(pf, "patternType") : NULL; uint32_t rgb;
                if (pt && !kstrcmp(pt, "solid") && node_rgb(kid(pf, "fgColor"), &rgb) && rgb != 0xFFFFFF) fi[k] = (uint16_t)near_pal(SF_FILL_RGB, 1, rgb);
            }
            for (const xnode_t *x = xfs ? xfs->child : NULL; x && cnt < max; x = x->next) {
                if (!nm_is(x, "xf")) continue;
                const char *a;
                int fid = (a = xml_attr(x, "fontId")) ? katoi_(a) : 0, fl = (a = xml_attr(x, "fillId")) ? katoi_(a) : 0, nid = (a = xml_attr(x, "numFmtId")) ? katoi_(a) : 0;
                const char *code = NULL;
                if (nid >= 164) for (const xnode_t *nf = nfs ? nfs->child : NULL; nf; nf = nf->next) { const char *ni = xml_attr(nf, "numFmtId"); if (ni && katoi_(ni) == nid) code = xml_attr(nf, "formatCode"); }
                int al = 0; const xnode_t *an = kid(x, "alignment"); const char *h = an ? xml_attr(an, "horizontal") : NULL;
                if (h) al = !kstrcmp(h, "left") ? 1 : !kstrcmp(h, "center") ? 2 : !kstrcmp(h, "right") ? 3 : 0;
                uint16_t fw = fid >= 0 && fid < nfont ? fo[fid] : 0;
                int fill = fl >= 0 && fl < nfill ? fi[fl] : 0;
                xf[cnt++] = SF_MK(fw & SF_BOLD, 0, al, (fw >> 4) & 7, fill, numfmt_of(nid, code));
            }
        }
        kfree(fo); kfree(fi);
    }
    xml_free(root); kfree(buf);
    return cnt;
}
/* conditional formatting: dxf fills -> palette index, then <conditionalFormatting> rules -> sheet rules */
static int load_dxf_fills(zip_t *z, uint8_t *out, int max) {
    int i = zip_find(z, "xl/styles.xml"); if (i < 0) return 0;
    size_t n; uint8_t *buf = zip_read(z, i, &n); xnode_t *root = buf ? xml_parse((const char *)buf, n) : NULL; int cnt = 0;
    const xnode_t *dx = kid(root, "dxfs");
    for (const xnode_t *d = dx ? dx->child : NULL; d && cnt < max; d = d->next) {
        if (!nm_is(d, "dxf")) continue;
        uint32_t rgb; const xnode_t *pf = kid(kid(d, "fill"), "patternFill"); uint8_t f = 1;
        if (node_rgb(kid(pf, "bgColor"), &rgb) || node_rgb(kid(pf, "fgColor"), &rgb)) f = (uint8_t)near_pal(SF_FILL_RGB, 1, rgb);
        out[cnt++] = f;
    }
    xml_free(root); kfree(buf);
    return cnt;
}
static void load_cf(sheet_t *sh, const xnode_t *root, const uint8_t *dxf, int ndxf) {
    for (const xnode_t *cf = root->child; cf; cf = cf->next) {
        if (!nm_is(cf, "conditionalFormatting")) continue;
        const char *sq = xml_attr(cf, "sqref"); int c1, r1, c2, r2; char tok[40]; int k = 0;
        if (!sq) continue;
        while (*sq && *sq != ' ' && k < 39) tok[k++] = *sq++;
        tok[k] = 0;
        char *colon = tok; while (*colon && *colon != ':') colon++;
        bool two = *colon == ':'; if (two) *colon = 0;
        if (!sheet_parse_ref(tok, &c1, &r1)) continue;
        c2 = c1; r2 = r1; if (two && !sheet_parse_ref(colon + 1, &c2, &r2)) continue;
        if (c2 < c1 || r2 < r1 || c2 >= SH_COLS || r2 >= SH_ROWS) continue;
        for (const xnode_t *ru = cf->child; ru; ru = ru->next) {
            if (!nm_is(ru, "cfRule")) continue;
            const char *ty = xml_attr(ru, "type"), *op = xml_attr(ru, "operator"), *di = xml_attr(ru, "dxfId"); if (!ty) continue;
            scf_t r; memset(&r, 0, sizeof r); r.c1 = (uint16_t)c1; r.r1 = (uint16_t)r1; r.c2 = (uint16_t)c2; r.r2 = (uint16_t)r2;
            int d = di ? katoi_(di) : -1; r.fill = (uint8_t)(d >= 0 && d < ndxf ? dxf[d] : 1);
            const xnode_t *fo = kid(ru, "formula");
            if (!kstrcmp(ty, "cellIs") && op && fo) {
                const char *ft = xml_text(fo); int64_t a;
                r.op = !kstrcmp(op, "greaterThan") ? CF_GT : !kstrcmp(op, "lessThan") ? CF_LT : !kstrcmp(op, "equal") ? CF_EQ : 0;
                if (!r.op) continue;
                if (ft[0] == '"') { size_t l = kstrlen(ft); if (r.op != CF_EQ || l < 2) continue; char tmp[26]; size_t m = l - 2 < 24 ? l - 2 : 24; memcpy(tmp, ft + 1, m); tmp[m] = 0; ascii_copy(r.s, tmp, sizeof r.s); }
                else if (sheet_parse_num(ft, &a)) r.a = a;
                else continue;
            } else if (!kstrcmp(ty, "containsText")) {
                const char *tx = xml_attr(ru, "text"); if (!tx || !tx[0]) continue;
                r.op = CF_HAS; ascii_copy(r.s, tx, sizeof r.s);
            } else if (!kstrcmp(ty, "containsBlanks")) r.op = CF_BLANK;
            else if (!kstrcmp(ty, "colorScale")) {
                const xnode_t *cs = kid(ru, "colorScale"); const char *first = NULL, *last = NULL; int64_t lo = 0, hi = 0; bool any = false;
                for (const xnode_t *v = cs ? cs->child : NULL; v; v = v->next) if (nm_is(v, "cfvo")) { const char *vt = xml_attr(v, "type"), *vv = xml_attr(v, "val"); if (vt && !kstrcmp(vt, "num") && vv) { if (!first) first = vv; last = vv; } else { if (!first) first = ""; last = ""; } }
                for (int rr = r1; rr <= r2 && rr < SH_ROWS; rr++) for (int cc = c1; cc <= c2; cc++) { const sval_t *x = sheet_val(sh, cc, rr); if (x->t != SV_NUM) continue; if (!any) { lo = hi = x->n; any = true; } else { if (x->n < lo) lo = x->n; if (x->n > hi) hi = x->n; } }
                int64_t t;
                if (first && first[0] && sheet_parse_num(first, &t)) lo = t;
                if (last && last[0] && sheet_parse_num(last, &t)) hi = t;
                r.op = CF_SCALE; r.a = lo; r.b = hi;
            } else continue;
            sheet_cf_add(sh, &r);
        }
    }
}
bool xlsx_import(sheet_t *sh, const uint8_t *buf, size_t len) {
    zip_t z;
    if (!zip_open(&z, buf, len)) return false;
    /* find the first sheet: workbook.xml -> r:id -> workbook.xml.rels target */
    char target[96] = "xl/worksheets/sheet1.xml";
    int wi = zip_find(&z, "xl/workbook.xml"), ri = zip_find(&z, "xl/_rels/workbook.xml.rels");
    if (wi >= 0 && ri >= 0) {
        size_t wn, rn; uint8_t *wx = zip_read(&z, wi, &wn), *rx = zip_read(&z, ri, &rn);
        xnode_t *wr = wx ? xml_parse((const char *)wx, wn) : NULL, *rr = rx ? xml_parse((const char *)rx, rn) : NULL;
        if (wr && rr) {
            const xnode_t *sheets = kid(wr, "sheets"), *s1 = kid(sheets, "sheet");
            const char *rid = s1 ? xml_attr(s1, "id") : NULL;
            if (rid) for (const xnode_t *r = rr->child; r; r = r->next) {
                const char *id = xml_attr(r, "Id"), *tg = xml_attr(r, "Target");
                if (id && tg && !kstrcmp(id, rid)) { if (tg[0] == '/') kstrcpy_n(target, tg + 1, sizeof target); else ksnprintf(target, sizeof target, "xl/%s", tg); }
            }
        }
        xml_free(wr); xml_free(rr); kfree(wx); kfree(rx);
    }
    int si = zip_find(&z, target);
    if (si < 0) { zip_close(&z); return false; }
    /* shared strings */
    char **ss = NULL; int nss = 0;
    uint8_t *ssx = NULL; xnode_t *ssr = NULL;
    int ssi = zip_find(&z, "xl/sharedStrings.xml");
    if (ssi >= 0) {
        size_t n; ssx = zip_read(&z, ssi, &n); ssr = ssx ? xml_parse((const char *)ssx, n) : NULL;
        if (ssr) {
            int cnt = 0; for (const xnode_t *c = ssr->child; c; c = c->next) if (nm_is(c, "si")) cnt++;
            if (cnt > 200000) cnt = 200000;
            ss = kzalloc(sizeof(char *) * (size_t)(cnt + 1));
            if (ss) for (const xnode_t *c = ssr->child; c && nss < cnt; c = c->next) if (nm_is(c, "si")) {
                char raw[256]; raw[0] = 0; gather_text(c, raw, sizeof raw);
                char *t = kmalloc(kstrlen(raw) + 1); if (t) { ascii_copy(t, raw, (int)kstrlen(raw) + 1); } ss[nss++] = t;
            }
        }
    }
    uint16_t *xfs = kzalloc(sizeof(uint16_t) * 4000); int nxfs = xfs ? load_styles(&z, xfs, 4000) : 0;
    size_t sn; uint8_t *sxm = zip_read(&z, si, &sn);
    xnode_t *root = sxm ? xml_parse((const char *)sxm, sn) : NULL;
    bool ok = false;
    if (root) {
        sheet_clear(sh);
        const xnode_t *cols = kid(root, "cols");
        for (const xnode_t *cn = cols ? cols->child : NULL; cn; cn = cn->next) {
            const char *mn = xml_attr(cn, "min"), *mx = xml_attr(cn, "max"), *wd = xml_attr(cn, "width");
            if (!mn || !mx || !wd) continue;
            int c1 = katoi_(mn) - 1, c2 = katoi_(mx) - 1, wi_ = katoi_(wd), fr = 0;
            const char *dp = wd; while (*dp && *dp != '.') dp++;
            if (*dp == '.') { dp++; if (dp[0] >= '0' && dp[0] <= '9') fr = (dp[0] - '0') * 10 + (dp[1] >= '0' && dp[1] <= '9' ? dp[1] - '0' : 0); }
            int px = wi_ * 7 + fr * 7 / 100; if (px < 30) px = 30; if (px > 400) px = 400;
            for (int c = c1 < 0 ? 0 : c1; c <= c2 && c < SH_COLS; c++) sh->colw[c] = (uint16_t)px;
        }
        const xnode_t *data = kid(root, "sheetData");
        for (const xnode_t *row = data ? data->child : NULL; row; row = row->next) {
            if (!nm_is(row, "row")) continue;
            for (const xnode_t *c = row->child; c; c = c->next) {
                if (!nm_is(c, "c")) continue;
                const char *ref = xml_attr(c, "r"); int col, rw;
                if (!ref || !sheet_parse_ref(ref, &col, &rw)) continue;
                const char *ty = xml_attr(c, "t");
                const xnode_t *f = kid(c, "f"), *v = kid(c, "v"), *is = kid(c, "is");
                char val[300]; val[0] = 0;
                if (is) { char raw[256]; raw[0] = 0; gather_text(is, raw, sizeof raw); ascii_copy(val, raw, sizeof val); }
                else if (v) {
                    const char *vt = xml_text(v);
                    if (ty && !kstrcmp(ty, "s")) { int k = 0; while (*vt >= '0' && *vt <= '9') k = k * 10 + (*vt++ - '0'); if (ss && k < nss && ss[k]) kstrcpy_n(val, ss[k], sizeof val); }
                    else if (ty && !kstrcmp(ty, "b")) kstrcpy_n(val, vt[0] == '1' ? "TRUE" : "FALSE", sizeof val);
                    else if (ty && (!kstrcmp(ty, "str") || !kstrcmp(ty, "e"))) ascii_copy(val, vt, sizeof val);
                    else if (!sci_to_plain(vt, val, sizeof val)) ascii_copy(val, vt, sizeof val);
                }
                char fb[300];
                const char *sa = xml_attr(c, "s"); int sidx = sa ? katoi_(sa) : 0;
                if (sidx > 0 && sidx < nxfs && xfs[sidx]) sheet_setfmt(sh, col, rw, xfs[sidx]);
                if (f && xml_text(f)[0]) { char ft[290]; ascii_copy(ft, xml_text(f), sizeof ft); ksnprintf(fb, sizeof fb, "=%s", ft); sheet_put(sh, col, rw, fb); }
                else if (val[0]) {
                    if (val[0] == '=') { ksnprintf(fb, sizeof fb, "'%s", val); sheet_put(sh, col, rw, fb); }   /* a text cell that merely starts with '=' */
                    else sheet_put(sh, col, rw, val);
                }
            }
        }
        sheet_recalc(sh);
        { uint8_t dxf[64]; int nd = load_dxf_fills(&z, dxf, 64); load_cf(sh, root, dxf, nd); }
        sh->modified = false;
        ok = true;
    }
    xml_free(root); kfree(sxm); kfree(xfs);
    for (int i = 0; i < nss; i++) kfree(ss[i]);
    kfree(ss); xml_free(ssr); kfree(ssx);
    zip_close(&z);
    return ok;
}
void office_ascii(char *dst, const char *src, int max) { ascii_copy(dst, src, max); }
