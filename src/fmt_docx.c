#include "rich.h"
#include "office.h"

/* .docx (Office Open XML) export and import for the Writer. Only what the Writer can show is written/read:
 * text, bold/italic/underline/strike, size, colour, highlight, alignment, indent, bullet/numbered lists, headings (as sizes). */

typedef struct { char *p; size_t n, cap; bool bad; } sb_t;
static void sb_add(sb_t *b, const char *s, size_t n) {
    if (b->bad) return;
    if (b->n + n + 1 > b->cap) {
        size_t nc = b->cap ? b->cap * 2 : 8192;
        while (nc < b->n + n + 1) nc *= 2;
        char *np = kmalloc(nc);
        if (!np) { b->bad = true; return; }
        if (b->n) memcpy(np, b->p, b->n);
        kfree(b->p); b->p = np; b->cap = nc;
    }
    memcpy(b->p + b->n, s, n); b->n += n; b->p[b->n] = 0;
}
static void sb_s(sb_t *b, const char *s) { sb_add(b, s, kstrlen(s)); }
static void sb_f(sb_t *b, const char *fmt, int a, int c) { char t[160]; ksnprintf(t, sizeof t, fmt, a, c); sb_s(b, t); }

static void sb_escaped(sb_t *b, const char *s, int n) {
    for (int i = 0; i < n; i++) {
        switch (s[i]) {
        case '&': sb_s(b, "&amp;"); break;
        case '<': sb_s(b, "&lt;"); break;
        case '>': sb_s(b, "&gt;"); break;
        default: sb_add(b, &s[i], 1);
        }
    }
}

static const char *HI_NAME[8] = { "", "yellow", "green", "cyan", "magenta", "darkYellow", "lightGray", "red" };

static void write_rpr(sb_t *b, uint16_t st) {
    char t[80];
    sb_s(b, "<w:rPr>");
    if (st & RS_B) sb_s(b, "<w:b/>");
    if (st & RS_I) sb_s(b, "<w:i/>");
    if (st & RS_S) sb_s(b, "<w:strike/>");
    if (st & RS_U) sb_s(b, "<w:u w:val=\"single\"/>");
    ksnprintf(t, sizeof t, "<w:color w:val=\"%06X\"/>", (unsigned)(RD_PALETTE[RS_COLOR(st)] & 0xFFFFFF)); sb_s(b, t);
    ksnprintf(t, sizeof t, "<w:sz w:val=\"%d\"/><w:szCs w:val=\"%d\"/>", WF_PT[RS_SIZE(st)] * 2, WF_PT[RS_SIZE(st)] * 2); sb_s(b, t);
    if (RS_HI(st)) { ksnprintf(t, sizeof t, "<w:highlight w:val=\"%s\"/>", HI_NAME[RS_HI(st)]); sb_s(b, t); }
    sb_s(b, "</w:rPr>");
}

bool docx_export(const rdoc_t *d, uint8_t **out, size_t *outn) {
    sb_t doc = { 0 }, num = { 0 };
    int dec_blocks = 0, cur_dec = 0;
    sb_s(&doc, "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n<w:document xmlns:w=\"http://schemas.openxmlformats.org/wordprocessingml/2006/main\"><w:body>");
    int start = 0, p = 0;
    for (;;) {
        int end = start; while (end < d->len && d->t[end] != '\n') end++;
        rpara_t pa = d->pa[p < d->npa ? p : d->npa - 1];
        sb_s(&doc, "<w:p><w:pPr>");
        if (pa.list == RL_NUMBER) {
            if (p == 0 || d->pa[p - 1].list != RL_NUMBER) cur_dec = 10 + dec_blocks++;
            sb_f(&doc, "<w:numPr><w:ilvl w:val=\"0\"/><w:numId w:val=\"%d\"/></w:numPr>", cur_dec, 0);
        } else if (pa.list == RL_BULLET) sb_s(&doc, "<w:numPr><w:ilvl w:val=\"0\"/><w:numId w:val=\"1\"/></w:numPr>");
        if (pa.indent || pa.list) sb_f(&doc, "<w:ind w:left=\"%d\" w:hanging=\"%d\"/>", (pa.list ? 720 : 0) + pa.indent * 360, pa.list ? 360 : 0);
        if (pa.align == RA_CENTER) sb_s(&doc, "<w:jc w:val=\"center\"/>");
        else if (pa.align == RA_RIGHT) sb_s(&doc, "<w:jc w:val=\"right\"/>");
        else if (pa.align == RA_JUSTIFY) sb_s(&doc, "<w:jc w:val=\"both\"/>");
        { uint16_t ms = end < d->len ? d->s[end] : (end > start ? d->s[end - 1] : d->cur); write_rpr(&doc, ms); }
        sb_s(&doc, "</w:pPr>");
        int i = start;
        while (i < end) {
            uint16_t st = d->s[i]; int j = i;
            while (j < end && d->s[j] == st) j++;
            sb_s(&doc, "<w:r>"); write_rpr(&doc, st); sb_s(&doc, "<w:t xml:space=\"preserve\">");
            sb_escaped(&doc, d->t + i, j - i);
            sb_s(&doc, "</w:t></w:r>");
            i = j;
        }
        sb_s(&doc, "</w:p>");
        if (end >= d->len) break;
        start = end + 1; p++;
    }
    sb_s(&doc, "<w:sectPr><w:pgSz w:w=\"11906\" w:h=\"16838\"/><w:pgMar w:top=\"1134\" w:right=\"1134\" w:bottom=\"1134\" w:left=\"1134\" w:header=\"709\" w:footer=\"709\" w:gutter=\"0\"/></w:sectPr></w:body></w:document>");

    /* numbering: id 1 = bullets, 10.. = one decimal list each (so every list restarts at 1) */
    sb_s(&num, "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n<w:numbering xmlns:w=\"http://schemas.openxmlformats.org/wordprocessingml/2006/main\">"
               "<w:abstractNum w:abstractNumId=\"0\"><w:multiLevelType w:val=\"singleLevel\"/><w:lvl w:ilvl=\"0\"><w:start w:val=\"1\"/><w:numFmt w:val=\"bullet\"/><w:lvlText w:val=\"&#8226;\"/><w:lvlJc w:val=\"left\"/><w:pPr><w:ind w:left=\"720\" w:hanging=\"360\"/></w:pPr></w:lvl></w:abstractNum>"
               "<w:abstractNum w:abstractNumId=\"1\"><w:multiLevelType w:val=\"singleLevel\"/><w:lvl w:ilvl=\"0\"><w:start w:val=\"1\"/><w:numFmt w:val=\"decimal\"/><w:lvlText w:val=\"%1.\"/><w:lvlJc w:val=\"left\"/><w:pPr><w:ind w:left=\"720\" w:hanging=\"360\"/></w:pPr></w:lvl></w:abstractNum>"
               "<w:num w:numId=\"1\"><w:abstractNumId w:val=\"0\"/></w:num>");
    for (int k = 0; k < dec_blocks; k++) sb_f(&num, "<w:num w:numId=\"%d\"><w:abstractNumId w:val=\"1\"/><w:lvlOverride w:ilvl=\"0\"><w:startOverride w:val=\"%d\"/></w:lvlOverride></w:num>", 10 + k, 1);
    sb_s(&num, "</w:numbering>");

    static const char ct[] = "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n<Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\"><Default Extension=\"rels\" ContentType=\"application/vnd.openxmlformats-package.relationships+xml\"/><Default Extension=\"xml\" ContentType=\"application/xml\"/><Override PartName=\"/word/document.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.wordprocessingml.document.main+xml\"/><Override PartName=\"/word/styles.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.wordprocessingml.styles+xml\"/><Override PartName=\"/word/numbering.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.wordprocessingml.numbering+xml\"/></Types>";
    static const char rels[] = "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\"><Relationship Id=\"rId1\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/officeDocument\" Target=\"word/document.xml\"/></Relationships>";
    static const char drels[] = "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\"><Relationship Id=\"rId1\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/styles\" Target=\"styles.xml\"/><Relationship Id=\"rId2\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/numbering\" Target=\"numbering.xml\"/></Relationships>";
    static const char styles[] = "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n<w:styles xmlns:w=\"http://schemas.openxmlformats.org/wordprocessingml/2006/main\"><w:docDefaults><w:rPrDefault><w:rPr><w:rFonts w:ascii=\"Calibri\" w:hAnsi=\"Calibri\" w:cs=\"Calibri\"/><w:sz w:val=\"24\"/><w:szCs w:val=\"24\"/></w:rPr></w:rPrDefault><w:pPrDefault><w:pPr><w:spacing w:after=\"120\" w:line=\"276\" w:lineRule=\"auto\"/></w:pPr></w:pPrDefault></w:docDefaults><w:style w:type=\"paragraph\" w:default=\"1\" w:styleId=\"Normal\"><w:name w:val=\"Normal\"/></w:style></w:styles>";

    bool ok = !doc.bad && !num.bad;
    zipw_t z; zipw_init(&z);
    if (ok) ok = zipw_add(&z, "[Content_Types].xml", ct, sizeof ct - 1) && zipw_add(&z, "_rels/.rels", rels, sizeof rels - 1)
              && zipw_add(&z, "word/document.xml", doc.p, doc.n) && zipw_add(&z, "word/_rels/document.xml.rels", drels, sizeof drels - 1)
              && zipw_add(&z, "word/styles.xml", styles, sizeof styles - 1) && zipw_add(&z, "word/numbering.xml", num.p, num.n);
    kfree(doc.p); kfree(num.p);
    if (!ok) { uint8_t *junk = zipw_finish(&z, outn); kfree(junk); return false; }
    *out = zipw_finish(&z, outn);
    return *out != NULL;
}

/* ================= import ================= */
static const char *colon_(const char *s) { for (; *s; s++) if (*s == ':') return s; return NULL; }
static bool nm(const xnode_t *n, const char *local) {
    const char *c = colon_(n->name);
    return !kstrcmp(c ? c + 1 : n->name, local);
}
static const xnode_t *kid(const xnode_t *n, const char *local) { for (const xnode_t *c = n ? n->child : NULL; c; c = c->next) if (nm(c, local)) return c; return NULL; }
static bool on(const xnode_t *e) { if (!e) return false; const char *v = xml_attr(e, "val"); return !v || (kstrcmp(v, "0") && kstrcmp(v, "false") && kstrcmp(v, "none")); }
static int hexv(char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; }
static int atoi_(const char *s) { int v = 0, neg = 0; if (!s) return 0; if (*s == '-') { neg = 1; s++; } while (*s >= '0' && *s <= '9') v = v * 10 + (*s++ - '0'); return neg ? -v : v; }

typedef struct { int numfmt_bullet[64]; int nnum; int ids[64]; } numinfo_t;     /* numId -> bullet? */

static void load_numbering(numinfo_t *ni, const xnode_t *root) {
    ni->nnum = 0;
    if (!root) return;
    int abs_id[32], abs_bullet[32], na = 0;
    for (const xnode_t *a = root->child; a; a = a->next) if (nm(a, "abstractNum") && na < 32) {
        const xnode_t *lvl = kid(a, "lvl"); const xnode_t *f = kid(lvl, "numFmt");
        abs_id[na] = atoi_(xml_attr(a, "abstractNumId")); abs_bullet[na] = f && xml_attr(f, "val") && !kstrcmp(xml_attr(f, "val"), "bullet"); na++;
    }
    for (const xnode_t *n = root->child; n; n = n->next) if (nm(n, "num") && ni->nnum < 64) {
        const xnode_t *a = kid(n, "abstractNumId"); int aid = a ? atoi_(xml_attr(a, "val")) : -1, b = 0;
        for (int i = 0; i < na; i++) if (abs_id[i] == aid) b = abs_bullet[i];
        ni->ids[ni->nnum] = atoi_(xml_attr(n, "numId")); ni->numfmt_bullet[ni->nnum] = b; ni->nnum++;
    }
}

typedef struct { rdoc_t *d; numinfo_t ni; bool have_para; rpara_t pa; uint16_t mark; int paras; } imp_t;

static void put_cp(imp_t *im, uint32_t cp, uint16_t st) {
    char c;
    if (cp < 128) { if (cp < 32 && cp != '\t') return; if (cp == '\t') { rdoc_import_text(im->d, "    ", 4, st); return; } c = (char)cp; }
    else switch (cp) {
        case 0x2018: case 0x2019: case 0x201B: c = '\''; break;
        case 0x201C: case 0x201D: c = '"'; break;
        case 0x2013: case 0x2014: case 0x2212: c = '-'; break;
        case 0x2022: case 0x25CF: case 0x00B7: c = '*'; break;
        case 0x00A0: case 0x2009: case 0x202F: c = ' '; break;
        case 0x2026: rdoc_import_text(im->d, "...", 3, st); return;
        default: c = '?';
    }
    rdoc_import_text(im->d, &c, 1, st);
}
static void put_utf8(imp_t *im, const char *s, uint16_t st) {
    const uint8_t *p = (const uint8_t *)s;
    while (*p) {
        uint32_t cp = *p;
        int more = cp >= 0xF0 ? 3 : cp >= 0xE0 ? 2 : cp >= 0xC0 ? 1 : 0;
        if (more) cp &= (0x3F >> more);
        p++;
        for (int k = 0; k < more && (*p & 0xC0) == 0x80; k++) cp = (cp << 6) | (*p++ & 0x3F);
        put_cp(im, cp, st);
    }
}

static uint16_t run_style(const xnode_t *r, uint16_t base) {
    uint16_t st = base;
    const xnode_t *pr = kid(r, "rPr");
    if (!pr) return st;
    const xnode_t *e;
    if ((e = kid(pr, "b"))) st = on(e) ? (uint16_t)(st | RS_B) : (uint16_t)(st & ~RS_B);
    if ((e = kid(pr, "i"))) st = on(e) ? (uint16_t)(st | RS_I) : (uint16_t)(st & ~RS_I);
    if ((e = kid(pr, "u"))) st = on(e) ? (uint16_t)(st | RS_U) : (uint16_t)(st & ~RS_U);
    if ((e = kid(pr, "strike"))) st = on(e) ? (uint16_t)(st | RS_S) : (uint16_t)(st & ~RS_S);
    if ((e = kid(pr, "sz")) && xml_attr(e, "val")) st = (uint16_t)((st & ~(7 << 4)) | (rdoc_pick_size(atoi_(xml_attr(e, "val")) / 2) << 4));
    if ((e = kid(pr, "color")) && xml_attr(e, "val")) {
        const char *v = xml_attr(e, "val");
        if (kstrlen(v) == 6 && hexv(v[0]) >= 0) { uint32_t rgb = 0; for (int i = 0; i < 6; i++) rgb = (rgb << 4) | (uint32_t)hexv(v[i]); st = (uint16_t)((st & ~(15 << 7)) | (rdoc_pick_color(rgb) << 7)); }
    }
    if ((e = kid(pr, "highlight")) && xml_attr(e, "val")) {
        const char *v = xml_attr(e, "val"); int h = 0;
        for (int i = 1; i < 8; i++) if (!kstrcmp(v, HI_NAME[i])) h = i;
        if (!h && kstrcmp(v, "none") && kstrcmp(v, "white")) h = 1;
        st = (uint16_t)((st & ~(7 << 11)) | (h << 11));
    }
    return st;
}

static void walk_runs(imp_t *im, const xnode_t *n, uint16_t base) {
    for (const xnode_t *c = n->child; c; c = c->next) {
        if (nm(c, "r")) {
            uint16_t st = run_style(c, base);
            for (const xnode_t *t = c->child; t; t = t->next) {
                if (nm(t, "t")) put_utf8(im, xml_text(t), st);
                else if (nm(t, "tab")) rdoc_import_text(im->d, "    ", 4, st);
                else if (nm(t, "br") || nm(t, "cr")) rdoc_import_text(im->d, " ", 1, st);
            }
        } else if (nm(c, "hyperlink") || nm(c, "ins") || nm(c, "smartTag") || nm(c, "sdt") || nm(c, "sdtContent") || nm(c, "fldSimple")) walk_runs(im, c, base);
    }
}

static void do_para(imp_t *im, const xnode_t *p) {
    rpara_t pa = { 0, 0, 0 };
    uint16_t base = RS_DEFAULT;
    const xnode_t *pr = kid(p, "pPr");
    if (pr) {
        const xnode_t *e;
        if ((e = kid(pr, "pStyle")) && xml_attr(e, "val")) {
            const char *s = xml_attr(e, "val");
            if (!kstrncmp(s, "Heading", 7) || !kstrncmp(s, "heading", 7)) { int lv = atoi_(s + 7); base = (uint16_t)(RS_B | (rdoc_pick_size(lv <= 1 ? 24 : lv == 2 ? 18 : 14) << 4)); }
            else if (!kstrcmp(s, "Title")) base = (uint16_t)(RS_B | (rdoc_pick_size(36) << 4));
            else if (!kstrncmp(s, "ListBullet", 10)) pa.list = RL_BULLET;
            else if (!kstrncmp(s, "ListNumber", 10)) pa.list = RL_NUMBER;
        }
        if ((e = kid(pr, "jc")) && xml_attr(e, "val")) {
            const char *v = xml_attr(e, "val");
            pa.align = !kstrcmp(v, "center") ? RA_CENTER : (!kstrcmp(v, "right") || !kstrcmp(v, "end")) ? RA_RIGHT : (!kstrcmp(v, "both") || !kstrcmp(v, "distribute")) ? RA_JUSTIFY : RA_LEFT;
        }
        const xnode_t *np = kid(pr, "numPr");
        if (np) {
            const xnode_t *ni = kid(np, "numId"); int id = ni ? atoi_(xml_attr(ni, "val")) : 0;
            if (id > 0) { pa.list = RL_NUMBER; for (int i = 0; i < im->ni.nnum; i++) if (im->ni.ids[i] == id && im->ni.numfmt_bullet[i]) pa.list = RL_BULLET; }
        }
        if ((e = kid(pr, "ind")) && xml_attr(e, "left")) {
            int tw = atoi_(xml_attr(e, "left")) - (pa.list ? 720 : 0);
            int lv = tw > 0 ? (tw + 180) / 360 : 0; pa.indent = (uint8_t)(lv > 8 ? 8 : lv);
        }
    }
    if (im->paras) rdoc_import_break(im->d, im->pa, im->mark);
    im->pa = pa; im->mark = base; im->paras++;
    im->d->pa[im->d->npa - 1] = pa;
    walk_runs(im, p, base);
}

static void walk_blocks(imp_t *im, const xnode_t *n) {
    for (const xnode_t *c = n->child; c; c = c->next) {
        if (nm(c, "p")) do_para(im, c);
        else if (nm(c, "tbl")) { for (const xnode_t *tr = c->child; tr; tr = tr->next) if (nm(tr, "tr")) for (const xnode_t *tc = tr->child; tc; tc = tc->next) if (nm(tc, "tc")) walk_blocks(im, tc); }
        else if (nm(c, "sdt") || nm(c, "sdtContent") || nm(c, "ins")) walk_blocks(im, c);
    }
}

bool docx_import(rdoc_t *d, const uint8_t *buf, size_t len) {
    zip_t z;
    if (!zip_open(&z, buf, len)) return false;
    int di = zip_find(&z, "word/document.xml");
    if (di < 0) { zip_close(&z); return false; }
    size_t dn = 0; uint8_t *dx = zip_read(&z, di, &dn);
    if (!dx) { zip_close(&z); return false; }
    xnode_t *root = xml_parse((const char *)dx, dn);
    kfree(dx);
    bool ok = false;
    if (root) {
        imp_t *im = kzalloc(sizeof *im);
        if (im) {
            im->d = d;
            int ni = zip_find(&z, "word/numbering.xml");
            xnode_t *nroot = NULL; uint8_t *nx = NULL;
            if (ni >= 0) { size_t nn; nx = zip_read(&z, ni, &nn); if (nx) nroot = xml_parse((const char *)nx, nn); }
            load_numbering(&im->ni, nroot);
            rdoc_clear(d);
            const xnode_t *body = kid(root, "body");
            if (body) { walk_blocks(im, body); rdoc_import_done(d, im->pa); ok = true; }
            xml_free(nroot); kfree(nx); kfree(im);
        }
        xml_free(root);
    }
    zip_close(&z);
    return ok;
}
