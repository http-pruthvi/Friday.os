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

bool xlsx_export(const sheet_t *sh, uint8_t **out, size_t *outn) {
    xb_t sx = { 0 };
    xb_s(&sx, "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n<worksheet xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\"><sheetData>");
    for (int r = 0; r < sh->used_rows; r++) {
        bool any = false;
        for (int c = 0; c < sh->used_cols; c++) if (sheet_text(sh, c, r)[0]) any = true;
        if (!any) continue;
        char t[40]; ksnprintf(t, sizeof t, "<row r=\"%d\">", r + 1); xb_s(&sx, t);
        for (int c = 0; c < sh->used_cols; c++) {
            const char *raw = sheet_text(sh, c, r);
            if (!raw[0]) continue;
            const sval_t *v = sheet_val(sh, c, r);
            char ref[16], val[40]; sheet_cellname(c, r, ref, sizeof ref); sheet_fmt(v, val, sizeof val);
            xb_s(&sx, "<c r=\""); xb_s(&sx, ref); xb_s(&sx, "\"");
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
    xb_s(&sx, "</sheetData></worksheet>");
    static const char ct[] = "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n<Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\"><Default Extension=\"rels\" ContentType=\"application/vnd.openxmlformats-package.relationships+xml\"/><Default Extension=\"xml\" ContentType=\"application/xml\"/><Override PartName=\"/xl/workbook.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.spreadsheetml.sheet.main+xml\"/><Override PartName=\"/xl/worksheets/sheet1.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.spreadsheetml.worksheet+xml\"/><Override PartName=\"/xl/styles.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.spreadsheetml.styles+xml\"/></Types>";
    static const char rels[] = "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\"><Relationship Id=\"rId1\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/officeDocument\" Target=\"xl/workbook.xml\"/></Relationships>";
    static const char wb[] = "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n<workbook xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\" xmlns:r=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships\"><sheets><sheet name=\"Sheet1\" sheetId=\"1\" r:id=\"rId1\"/></sheets></workbook>";
    static const char wrels[] = "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\"><Relationship Id=\"rId1\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/worksheet\" Target=\"worksheets/sheet1.xml\"/><Relationship Id=\"rId2\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/styles\" Target=\"styles.xml\"/></Relationships>";
    static const char styles[] = "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n<styleSheet xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\"><fonts count=\"1\"><font><sz val=\"11\"/><name val=\"Calibri\"/></font></fonts><fills count=\"2\"><fill><patternFill patternType=\"none\"/></fill><fill><patternFill patternType=\"gray125\"/></fill></fills><borders count=\"1\"><border><left/><right/><top/><bottom/><diagonal/></border></borders><cellStyleXfs count=\"1\"><xf numFmtId=\"0\" fontId=\"0\" fillId=\"0\" borderId=\"0\"/></cellStyleXfs><cellXfs count=\"1\"><xf numFmtId=\"0\" fontId=\"0\" fillId=\"0\" borderId=\"0\" xfId=\"0\"/></cellXfs><cellStyles count=\"1\"><cellStyle name=\"Normal\" xfId=\"0\" builtinId=\"0\"/></cellStyles></styleSheet>";
    bool ok = !sx.bad;
    zipw_t z; zipw_init(&z);
    if (ok) ok = zipw_add(&z, "[Content_Types].xml", ct, sizeof ct - 1) && zipw_add(&z, "_rels/.rels", rels, sizeof rels - 1)
              && zipw_add(&z, "xl/workbook.xml", wb, sizeof wb - 1) && zipw_add(&z, "xl/_rels/workbook.xml.rels", wrels, sizeof wrels - 1)
              && zipw_add(&z, "xl/styles.xml", styles, sizeof styles - 1) && zipw_add(&z, "xl/worksheets/sheet1.xml", sx.p, sx.n);
    kfree(sx.p);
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
    size_t sn; uint8_t *sxm = zip_read(&z, si, &sn);
    xnode_t *root = sxm ? xml_parse((const char *)sxm, sn) : NULL;
    bool ok = false;
    if (root) {
        sheet_clear(sh);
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
                if (f && xml_text(f)[0]) { char ft[290]; ascii_copy(ft, xml_text(f), sizeof ft); ksnprintf(fb, sizeof fb, "=%s", ft); sheet_put(sh, col, rw, fb); }
                else if (val[0]) {
                    if (val[0] == '=') { ksnprintf(fb, sizeof fb, "'%s", val); sheet_put(sh, col, rw, fb); }   /* a text cell that merely starts with '=' */
                    else sheet_put(sh, col, rw, val);
                }
            }
        }
        sheet_recalc(sh); sh->modified = false;
        ok = true;
    }
    xml_free(root); kfree(sxm);
    for (int i = 0; i < nss; i++) kfree(ss[i]);
    kfree(ss); xml_free(ssr); kfree(ssx);
    zip_close(&z);
    return ok;
}
