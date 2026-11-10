#include "slides.h"
#include "office.h"

/* .pptx (Office Open XML presentation) import/export for Friday Slides: title + text per slide, 3 layouts, solid backgrounds. */
typedef struct { char *p; size_t n, cap; bool bad; } pb_t;
static void pb_add(pb_t *b, const char *s, size_t n) {
    if (b->bad) return;
    if (b->n + n + 1 > b->cap) { size_t nc = b->cap ? b->cap * 2 : 4096; while (nc < b->n + n + 1) nc *= 2; char *np = kmalloc(nc); if (!np) { b->bad = true; return; } if (b->n) memcpy(np, b->p, b->n); kfree(b->p); b->p = np; b->cap = nc; }
    memcpy(b->p + b->n, s, n); b->n += n; b->p[b->n] = 0;
}
static void pb_s(pb_t *b, const char *s) { pb_add(b, s, kstrlen(s)); }
static void pb_esc(pb_t *b, const char *s, size_t n) {
    for (size_t i = 0; i < n; i++) {
        char c = s[i];
        if (c == '<') pb_s(b, "&lt;"); else if (c == '>') pb_s(b, "&gt;"); else if (c == '&') pb_s(b, "&amp;"); else if (c == '"') pb_s(b, "&quot;");
        else if ((unsigned char)c >= 32) pb_add(b, &c, 1);
    }
}
static void hex6(char *o, uint32_t rgb) { static const char H[] = "0123456789ABCDEF"; for (int i = 0; i < 6; i++) o[i] = H[(rgb >> (20 - 4 * i)) & 15]; o[6] = 0; }

#define XH "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n"
#define NS_A "xmlns:a=\"http://schemas.openxmlformats.org/drawingml/2006/main\""
#define NS_R "xmlns:r=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships\""
#define NS_P "xmlns:p=\"http://schemas.openxmlformats.org/presentationml/2006/main\""
#define REL_NS "http://schemas.openxmlformats.org/officeDocument/2006/relationships/"
#define GRP "<p:nvGrpSpPr><p:cNvPr id=\"1\" name=\"\"/><p:cNvGrpSpPr/><p:nvPr/></p:nvGrpSpPr><p:grpSpPr><a:xfrm><a:off x=\"0\" y=\"0\"/><a:ext cx=\"0\" cy=\"0\"/><a:chOff x=\"0\" y=\"0\"/><a:chExt cx=\"0\" cy=\"0\"/></a:xfrm></p:grpSpPr>"

static const char THEME[] = XH "<a:theme " NS_A " name=\"Friday\"><a:themeElements><a:clrScheme name=\"Friday\"><a:dk1><a:srgbClr val=\"1D1D1F\"/></a:dk1><a:lt1><a:srgbClr val=\"FFFFFF\"/></a:lt1><a:dk2><a:srgbClr val=\"3A3A3C\"/></a:dk2><a:lt2><a:srgbClr val=\"F2F2F7\"/></a:lt2><a:accent1><a:srgbClr val=\"0A84FF\"/></a:accent1><a:accent2><a:srgbClr val=\"34C759\"/></a:accent2><a:accent3><a:srgbClr val=\"FF9F0A\"/></a:accent3><a:accent4><a:srgbClr val=\"A855F7\"/></a:accent4><a:accent5><a:srgbClr val=\"FF453A\"/></a:accent5><a:accent6><a:srgbClr val=\"64D2FF\"/></a:accent6><a:hlink><a:srgbClr val=\"0A58CA\"/></a:hlink><a:folHlink><a:srgbClr val=\"8E44AD\"/></a:folHlink></a:clrScheme><a:fontScheme name=\"Friday\"><a:majorFont><a:latin typeface=\"Calibri\"/><a:ea typeface=\"\"/><a:cs typeface=\"\"/></a:majorFont><a:minorFont><a:latin typeface=\"Calibri\"/><a:ea typeface=\"\"/><a:cs typeface=\"\"/></a:minorFont></a:fontScheme><a:fmtScheme name=\"Friday\"><a:fillStyleLst><a:solidFill><a:schemeClr val=\"phClr\"/></a:solidFill><a:solidFill><a:schemeClr val=\"phClr\"/></a:solidFill><a:solidFill><a:schemeClr val=\"phClr\"/></a:solidFill></a:fillStyleLst><a:lnStyleLst><a:ln w=\"6350\"><a:solidFill><a:schemeClr val=\"phClr\"/></a:solidFill></a:ln><a:ln w=\"12700\"><a:solidFill><a:schemeClr val=\"phClr\"/></a:solidFill></a:ln><a:ln w=\"19050\"><a:solidFill><a:schemeClr val=\"phClr\"/></a:solidFill></a:ln></a:lnStyleLst><a:effectStyleLst><a:effectStyle><a:effectLst/></a:effectStyle><a:effectStyle><a:effectLst/></a:effectStyle><a:effectStyle><a:effectLst/></a:effectStyle></a:effectStyleLst><a:bgFillStyleLst><a:solidFill><a:schemeClr val=\"phClr\"/></a:solidFill><a:solidFill><a:schemeClr val=\"phClr\"/></a:solidFill><a:solidFill><a:schemeClr val=\"phClr\"/></a:solidFill></a:bgFillStyleLst></a:fmtScheme></a:themeElements></a:theme>";

static void ph_sp(pb_t *b, int id, const char *name, const char *ph, int x, int y, int cx, int cy) {   /* empty placeholder used by master/layouts */
    char t[400];
    ksnprintf(t, sizeof t, "<p:sp><p:nvSpPr><p:cNvPr id=\"%d\" name=\"%s\"/><p:cNvSpPr><a:spLocks noGrp=\"1\"/></p:cNvSpPr><p:nvPr><p:ph %s/></p:nvPr></p:nvSpPr><p:spPr><a:xfrm><a:off x=\"%d\" y=\"%d\"/><a:ext cx=\"%d\" cy=\"%d\"/></a:xfrm></p:spPr><p:txBody><a:bodyPr/><a:lstStyle/><a:p><a:endParaRPr lang=\"en-US\"/></a:p></p:txBody></p:sp>", id, name, ph, x, y, cx, cy);
    pb_s(b, t);
}
enum { TX = 609600, TY = 380000, TW = 10972800, TH = 1000000, BY = 1600000, BH = 4600000 };
static void rpr_attrs(pb_t *b, uint16_t f, int defsz, bool bold_default_off) {      /* ' sz=".." b=".." i=".."' */
    (void)bold_default_off;
    char t[64]; int sz = defsz + SLF_STEP(f) * 400; if (sz < 800) sz = 800;
    ksnprintf(t, sizeof t, " sz=\"%d\"%s%s", sz, (f & SLF_BOLD) ? " b=\"1\"" : "", (f & SLF_ITALIC) ? " i=\"1\"" : ""); pb_s(b, t);
}
static const char *algn_of(uint16_t f, bool centred_default) { int a = SLF_ALIGN(f); return a == 1 ? "l" : a == 2 ? "ctr" : a == 3 ? "r" : centred_default ? "ctr" : "l"; }
static void col_of(char *o, uint16_t f, const slide_t *s) { hex6(o, SLF_COL(f) ? SL_TC_RGB[SLF_COL(f)] : SL_FG_RGB[s->bg]); }
static void slide_xml(pb_t *b, const slide_t *s) {
    char t[1000];
    pb_s(b, XH "<p:sld " NS_A " " NS_R " " NS_P "><p:cSld><p:bg><p:bgPr><a:solidFill><a:srgbClr val=\"");
    char bgc[8]; hex6(bgc, SL_BG_RGB[s->bg]); pb_s(b, bgc);
    pb_s(b, "\"/></a:solidFill><a:effectLst/></p:bgPr></p:bg><p:spTree>" GRP);
    bool tl = s->layout == SL_LAY_TITLE;
    /* title */
    ksnprintf(t, sizeof t, "<p:sp><p:nvSpPr><p:cNvPr id=\"2\" name=\"Title\"/><p:cNvSpPr><a:spLocks noGrp=\"1\"/></p:cNvSpPr><p:nvPr><p:ph type=\"%s\"/></p:nvPr></p:nvSpPr><p:spPr><a:xfrm><a:off x=\"%d\" y=\"%d\"/><a:ext cx=\"%d\" cy=\"%d\"/></a:xfrm></p:spPr><p:txBody><a:bodyPr anchor=\"ctr\"><a:normAutofit/></a:bodyPr><a:lstStyle/><a:p><a:pPr algn=\"%s\"/><a:r><a:rPr lang=\"en-US\"",
        tl ? "ctrTitle" : "title", tl ? 914400 : TX, tl ? 2200000 : TY, tl ? 10363200 : TW, tl ? 1300000 : TH, algn_of(s->tf, tl));
    pb_s(b, t); rpr_attrs(b, s->tf, tl ? 4400 : 3600, false);
    { char tc[8], t2[80]; col_of(tc, s->tf, s); ksnprintf(t2, sizeof t2, "><a:solidFill><a:srgbClr val=\"%s\"/></a:solidFill></a:rPr><a:t>", tc); pb_s(b, t2); } pb_esc(b, s->title, kstrlen(s->title)); pb_s(b, "</a:t></a:r></a:p></p:txBody></p:sp>");
    if (s->layout != SL_LAY_TITLEONLY) {
        ksnprintf(t, sizeof t, "<p:sp><p:nvSpPr><p:cNvPr id=\"3\" name=\"Content\"/><p:cNvSpPr><a:spLocks noGrp=\"1\"/></p:cNvSpPr><p:nvPr><p:ph %s/></p:nvPr></p:nvSpPr><p:spPr><a:xfrm><a:off x=\"%d\" y=\"%d\"/><a:ext cx=\"%d\" cy=\"%d\"/></a:xfrm></p:spPr><p:txBody><a:bodyPr><a:normAutofit/></a:bodyPr><a:lstStyle/>",
            tl ? "type=\"subTitle\" idx=\"1\"" : "idx=\"1\"", tl ? 914400 : TX, tl ? 3700000 : BY, tl ? 10363200 : TW, tl ? 1800000 : BH);
        pb_s(b, t);
        const char *p = s->body; bool any = false;
        for (;;) {
            const char *e = p; while (*e && *e != '\n') e++;
            if (e > p) {
                any = true;
                if (tl) { ksnprintf(t, sizeof t, "<a:p><a:pPr marL=\"0\" indent=\"0\" algn=\"%s\"><a:buNone/></a:pPr>", algn_of(s->bf, true)); pb_s(b, t); }
                else { ksnprintf(t, sizeof t, "<a:p><a:pPr marL=\"342900\" indent=\"-342900\" algn=\"%s\"><a:buFont typeface=\"Arial\"/><a:buChar char=\"&#8226;\"/></a:pPr>", algn_of(s->bf, false)); pb_s(b, t); }
                pb_s(b, "<a:r><a:rPr lang=\"en-US\""); rpr_attrs(b, s->bf, 2400, false);
                { char tc[8], t2[80]; col_of(tc, s->bf, s); ksnprintf(t2, sizeof t2, "><a:solidFill><a:srgbClr val=\"%s\"/></a:solidFill></a:rPr><a:t>", tc); pb_s(b, t2); } pb_esc(b, p, (size_t)(e - p)); pb_s(b, "</a:t></a:r></a:p>");
            }
            if (!*e) break;
            p = e + 1;
        }
        if (!any) pb_s(b, "<a:p><a:endParaRPr lang=\"en-US\"/></a:p>");
        pb_s(b, "</p:txBody></p:sp>");
    }
    int npic = 0;
    for (int k = 0; k < s->nobj; k++) {
        const sobj_t *o = &s->o[k]; char tc[8];
        if (o->kind == SO_PIC) {
            ksnprintf(t, sizeof t, "<p:pic><p:nvPicPr><p:cNvPr id=\"%d\" name=\"Picture %d\"/><p:cNvPicPr><a:picLocks noChangeAspect=\"1\"/></p:cNvPicPr><p:nvPr/></p:nvPicPr><p:blipFill><a:blip r:embed=\"rId%d\"/><a:stretch><a:fillRect/></a:stretch></p:blipFill><p:spPr><a:xfrm><a:off x=\"%d\" y=\"%d\"/><a:ext cx=\"%d\" cy=\"%d\"/></a:xfrm><a:prstGeom prst=\"rect\"><a:avLst/></a:prstGeom></p:spPr></p:pic>",
                4 + k, k + 1, 2 + npic, o->x * 12192, o->y * 6858, o->w * 12192, o->h * 6858);
            pb_s(b, t); npic++; continue;
        }
        if (o->kind >= SO_LINE) {
            char lc[8]; hex6(lc, o->fill ? SL_TC_RGB[o->fill] : SL_FG_RGB[s->bg]);
            ksnprintf(t, sizeof t, "<p:cxnSp><p:nvCxnSpPr><p:cNvPr id=\"%d\" name=\"%s %d\"/><p:cNvCxnSpPr/><p:nvPr/></p:nvCxnSpPr><p:spPr><a:xfrm%s><a:off x=\"%d\" y=\"%d\"/><a:ext cx=\"%d\" cy=\"%d\"/></a:xfrm><a:prstGeom prst=\"line\"><a:avLst/></a:prstGeom><a:ln w=\"28575\"><a:solidFill><a:srgbClr val=\"%s\"/></a:solidFill>%s</a:ln></p:spPr></p:cxnSp>",
                4 + k, o->kind == SO_ARROW ? "Arrow" : "Line", k + 1, (o->tf & 1) ? " flipV=\"1\"" : "", o->x * 12192, o->y * 6858, o->w * 12192, o->h * 6858, lc, o->kind == SO_ARROW ? "<a:tailEnd type=\"triangle\"/>" : "");
            pb_s(b, t); continue;
        }
        hex6(tc, sobj_text_rgb(s, o));
        static const char *const prst[4] = { "rect", "roundRect", "ellipse", "rect" };
        bool tbx = o->kind == SO_TEXT;
        ksnprintf(t, sizeof t, "<p:sp><p:nvSpPr><p:cNvPr id=\"%d\" name=\"%s %d\"/><p:cNvSpPr%s/><p:nvPr/></p:nvSpPr><p:spPr><a:xfrm><a:off x=\"%d\" y=\"%d\"/><a:ext cx=\"%d\" cy=\"%d\"/></a:xfrm><a:prstGeom prst=\"%s\"><a:avLst/></a:prstGeom>",
            4 + k, tbx ? "TextBox" : "Shape", k + 1, tbx ? " txBox=\"1\"" : "", o->x * 12192, o->y * 6858, o->w * 12192, o->h * 6858, prst[o->kind & 3]);
        pb_s(b, t);
        if (o->fill) { char fc[8]; hex6(fc, SL_TC_RGB[o->fill]); ksnprintf(t, sizeof t, "<a:solidFill><a:srgbClr val=\"%s\"/></a:solidFill>", fc); pb_s(b, t); } else pb_s(b, "<a:noFill/>");
        pb_s(b, "<a:ln><a:noFill/></a:ln></p:spPr>");
        ksnprintf(t, sizeof t, "<p:txBody><a:bodyPr wrap=\"square\" anchor=\"%s\"><a:normAutofit/></a:bodyPr><a:lstStyle/>", tbx ? "t" : "ctr"); pb_s(b, t);
        if (o->text[0]) {
            ksnprintf(t, sizeof t, "<a:p><a:pPr algn=\"%s\"/><a:r><a:rPr lang=\"en-US\"", algn_of(o->tf, !tbx)); pb_s(b, t);
            rpr_attrs(b, o->tf, 1800, false);
            ksnprintf(t, sizeof t, "><a:solidFill><a:srgbClr val=\"%s\"/></a:solidFill></a:rPr><a:t>", tc); pb_s(b, t);
            pb_esc(b, o->text, kstrlen(o->text)); pb_s(b, "</a:t></a:r></a:p>");
        } else pb_s(b, "<a:p><a:endParaRPr lang=\"en-US\"/></a:p>");
        pb_s(b, "</p:txBody></p:sp>");
    }
    pb_s(b, "</p:spTree></p:cSld><p:clrMapOvr><a:masterClrMapping/></p:clrMapOvr></p:sld>");
}

bool pptx_export(const deck_t *d, uint8_t **out, size_t *outn) {
    zipw_t z; zipw_init(&z);
    bool ok = true;
    pb_t b = { 0 };
    char name[64], t[600];
    /* [Content_Types].xml */
    pb_s(&b, XH "<Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\"><Default Extension=\"rels\" ContentType=\"application/vnd.openxmlformats-package.relationships+xml\"/><Default Extension=\"xml\" ContentType=\"application/xml\"/><Default Extension=\"png\" ContentType=\"image/png\"/><Default Extension=\"jpg\" ContentType=\"image/jpeg\"/>"
        "<Override PartName=\"/ppt/presentation.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.presentationml.presentation.main+xml\"/>"
        "<Override PartName=\"/ppt/slideMasters/slideMaster1.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.presentationml.slideMaster+xml\"/>"
        "<Override PartName=\"/ppt/theme/theme1.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.theme+xml\"/>");
    for (int i = 1; i <= 3; i++) { ksnprintf(t, sizeof t, "<Override PartName=\"/ppt/slideLayouts/slideLayout%d.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.presentationml.slideLayout+xml\"/>", i); pb_s(&b, t); }
    for (int i = 1; i <= d->n; i++) { ksnprintf(t, sizeof t, "<Override PartName=\"/ppt/slides/slide%d.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.presentationml.slide+xml\"/>", i); pb_s(&b, t); }
    pb_s(&b, "</Types>");
    ok = !b.bad && zipw_add(&z, "[Content_Types].xml", b.p, b.n);
    static const char rels[] = XH "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\"><Relationship Id=\"rId1\" Type=\"" REL_NS "officeDocument\" Target=\"ppt/presentation.xml\"/></Relationships>";
    if (ok) ok = zipw_add(&z, "_rels/.rels", rels, sizeof rels - 1);
    /* presentation.xml + rels */
    b.n = 0;
    pb_s(&b, XH "<p:presentation " NS_A " " NS_R " " NS_P "><p:sldMasterIdLst><p:sldMasterId id=\"2147483648\" r:id=\"rId1\"/></p:sldMasterIdLst><p:sldIdLst>");
    for (int i = 0; i < d->n; i++) { ksnprintf(t, sizeof t, "<p:sldId id=\"%d\" r:id=\"rId%d\"/>", 256 + i, i + 2); pb_s(&b, t); }
    pb_s(&b, "</p:sldIdLst><p:sldSz cx=\"12192000\" cy=\"6858000\"/><p:notesSz cx=\"6858000\" cy=\"9144000\"/></p:presentation>");
    if (ok) ok = !b.bad && zipw_add(&z, "ppt/presentation.xml", b.p, b.n);
    b.n = 0;
    pb_s(&b, XH "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\"><Relationship Id=\"rId1\" Type=\"" REL_NS "slideMaster\" Target=\"slideMasters/slideMaster1.xml\"/>");
    for (int i = 0; i < d->n; i++) { ksnprintf(t, sizeof t, "<Relationship Id=\"rId%d\" Type=\"" REL_NS "slide\" Target=\"slides/slide%d.xml\"/>", i + 2, i + 1); pb_s(&b, t); }
    ksnprintf(t, sizeof t, "<Relationship Id=\"rId%d\" Type=\"" REL_NS "theme\" Target=\"theme/theme1.xml\"/></Relationships>", d->n + 2); pb_s(&b, t);
    if (ok) ok = !b.bad && zipw_add(&z, "ppt/_rels/presentation.xml.rels", b.p, b.n);
    if (ok) ok = zipw_add(&z, "ppt/theme/theme1.xml", THEME, sizeof THEME - 1);
    /* master */
    b.n = 0;
    pb_s(&b, XH "<p:sldMaster " NS_A " " NS_R " " NS_P "><p:cSld><p:bg><p:bgRef idx=\"1001\"><a:schemeClr val=\"bg1\"/></p:bgRef></p:bg><p:spTree>" GRP);
    ph_sp(&b, 2, "Title", "type=\"title\"", TX, TY, TW, TH);
    ph_sp(&b, 3, "Body", "type=\"body\" idx=\"1\"", TX, BY, TW, BH);
    pb_s(&b, "</p:spTree></p:cSld><p:clrMap bg1=\"lt1\" tx1=\"dk1\" bg2=\"lt2\" tx2=\"dk2\" accent1=\"accent1\" accent2=\"accent2\" accent3=\"accent3\" accent4=\"accent4\" accent5=\"accent5\" accent6=\"accent6\" hlink=\"hlink\" folHlink=\"folHlink\"/>"
        "<p:sldLayoutIdLst><p:sldLayoutId id=\"2147483649\" r:id=\"rId1\"/><p:sldLayoutId id=\"2147483650\" r:id=\"rId2\"/><p:sldLayoutId id=\"2147483651\" r:id=\"rId3\"/></p:sldLayoutIdLst>"
        "<p:txStyles><p:titleStyle><a:lvl1pPr><a:defRPr sz=\"3600\" b=\"1\"/></a:lvl1pPr></p:titleStyle><p:bodyStyle><a:lvl1pPr><a:defRPr sz=\"2400\"/></a:lvl1pPr></p:bodyStyle><p:otherStyle><a:lvl1pPr><a:defRPr sz=\"1800\"/></a:lvl1pPr></p:otherStyle></p:txStyles></p:sldMaster>");
    if (ok) ok = !b.bad && zipw_add(&z, "ppt/slideMasters/slideMaster1.xml", b.p, b.n);
    static const char mrels[] = XH "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\"><Relationship Id=\"rId1\" Type=\"" REL_NS "slideLayout\" Target=\"../slideLayouts/slideLayout1.xml\"/><Relationship Id=\"rId2\" Type=\"" REL_NS "slideLayout\" Target=\"../slideLayouts/slideLayout2.xml\"/><Relationship Id=\"rId3\" Type=\"" REL_NS "slideLayout\" Target=\"../slideLayouts/slideLayout3.xml\"/><Relationship Id=\"rId4\" Type=\"" REL_NS "theme\" Target=\"../theme/theme1.xml\"/></Relationships>";
    if (ok) ok = zipw_add(&z, "ppt/slideMasters/_rels/slideMaster1.xml.rels", mrels, sizeof mrels - 1);
    /* layouts */
    static const char lrels[] = XH "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\"><Relationship Id=\"rId1\" Type=\"" REL_NS "slideMaster\" Target=\"../slideMasters/slideMaster1.xml\"/></Relationships>";
    for (int i = 1; i <= 3 && ok; i++) {
        b.n = 0;
        ksnprintf(t, sizeof t, XH "<p:sldLayout " NS_A " " NS_R " " NS_P " type=\"%s\"><p:cSld name=\"%s\"><p:spTree>" GRP, i == 1 ? "title" : i == 2 ? "obj" : "titleOnly", i == 1 ? "Title Slide" : i == 2 ? "Title and Content" : "Title Only");
        pb_s(&b, t);
        if (i == 1) { ph_sp(&b, 2, "Title", "type=\"ctrTitle\"", 914400, 2200000, 10363200, 1300000); ph_sp(&b, 3, "Subtitle", "type=\"subTitle\" idx=\"1\"", 914400, 3700000, 10363200, 1800000); }
        else { ph_sp(&b, 2, "Title", "type=\"title\"", TX, TY, TW, TH); if (i == 2) ph_sp(&b, 3, "Content", "idx=\"1\"", TX, BY, TW, BH); }
        pb_s(&b, "</p:spTree></p:cSld><p:clrMapOvr><a:masterClrMapping/></p:clrMapOvr></p:sldLayout>");
        ksnprintf(name, sizeof name, "ppt/slideLayouts/slideLayout%d.xml", i);
        ok = !b.bad && zipw_add(&z, name, b.p, b.n);
        ksnprintf(name, sizeof name, "ppt/slideLayouts/_rels/slideLayout%d.xml.rels", i);
        if (ok) ok = zipw_add(&z, name, lrels, sizeof lrels - 1);
    }
    /* pictures (named by pool index, written once) */
    bool used[SL_MEDIA]; memset(used, 0, sizeof used);
    for (int i = 0; i < d->n; i++) for (int k = 0; k < d->s[i].nobj; k++) if (d->s[i].o[k].kind == SO_PIC && d->s[i].o[k].media < SL_MEDIA) used[d->s[i].o[k].media] = true;
    for (int m = 0; m < d->nmedia && ok; m++) if (used[m] && d->media[m].data) {
        ksnprintf(name, sizeof name, "ppt/media/image%d.%s", m + 1, d->media[m].data[0] == 0x89 ? "png" : "jpg");
        ok = zipw_add(&z, name, d->media[m].data, d->media[m].n);
    }
    /* slides */
    for (int i = 0; i < d->n && ok; i++) {
        b.n = 0; slide_xml(&b, &d->s[i]);
        ksnprintf(name, sizeof name, "ppt/slides/slide%d.xml", i + 1);
        ok = !b.bad && zipw_add(&z, name, b.p, b.n);
        int lay = d->s[i].layout == SL_LAY_TITLE ? 1 : d->s[i].layout == SL_LAY_BULLETS ? 2 : 3;
        b.n = 0;
        ksnprintf(t, sizeof t, XH "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\"><Relationship Id=\"rId1\" Type=\"" REL_NS "slideLayout\" Target=\"../slideLayouts/slideLayout%d.xml\"/>", lay);
        pb_s(&b, t);
        for (int k = 0, pc = 0; k < d->s[i].nobj; k++) if (d->s[i].o[k].kind == SO_PIC) {
            int m = d->s[i].o[k].media;
            ksnprintf(t, sizeof t, "<Relationship Id=\"rId%d\" Type=\"" REL_NS "image\" Target=\"../media/image%d.%s\"/>", 2 + pc++, m + 1, (m < d->nmedia && d->media[m].data && d->media[m].data[0] == 0x89) ? "png" : "jpg");
            pb_s(&b, t);
        }
        pb_s(&b, "</Relationships>");
        ksnprintf(name, sizeof name, "ppt/slides/_rels/slide%d.xml.rels", i + 1);
        if (ok) ok = !b.bad && zipw_add(&z, name, b.p, b.n);
    }
    kfree(b.p);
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
static const char *rid_of(const xnode_t *n) {                         /* the relationship-id attribute whatever its prefix (r:id) */
    for (const xattr_t *a = n->attrs; a; a = a->next) { size_t l = kstrlen(a->name); if (l >= 3 && !kstrcmp(a->name + l - 3, ":id") && kstrcmp(a->name, "id")) return a->val; }
    return NULL;
}
static int hexv(char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; }
static int near_bg(const char *hex) {
    if (!hex || kstrlen(hex) != 6) return 0;
    uint32_t v = 0; for (int i = 0; i < 6; i++) { int d = hexv(hex[i]); if (d < 0) return 0; v = (v << 4) | (uint32_t)d; }
    int best = 0, bd = 1 << 30;
    for (int i = 0; i < SL_BGS; i++) { int d = 0; for (int sh = 0; sh < 24; sh += 8) { int a = (int)((v >> sh) & 255) - (int)((SL_BG_RGB[i] >> sh) & 255); d += a < 0 ? -a : a; } if (d < bd) { bd = d; best = i; } }
    return best;
}
static int near_tc(uint32_t v, uint32_t autoc) {                      /* 0 = automatic text colour */
    if (v == autoc) return 0;
    int best = 0, bd = 150;
    for (int i = 1; i < 8; i++) { int d = 0; for (int sh = 0; sh < 24; sh += 8) { int a = (int)((v >> sh) & 255) - (int)((SL_TC_RGB[i] >> sh) & 255); d += a < 0 ? -a : a; } if (d < bd) { bd = d; best = i; } }
    return best;
}
static uint16_t read_style(const xnode_t *tb, int defsz, bool centred_default, uint16_t base, uint32_t autoc) {   /* style of the first run / paragraph of a text body */
    const xnode_t *p = NULL; for (const xnode_t *c = tb ? tb->child : NULL; c; c = c->next) if (nm_is(c, "p")) { p = c; break; }
    if (!p) return base;
    int b = (base & SLF_BOLD) != 0, it = (base & SLF_ITALIC) != 0, st = SLF_STEP(base), al = SLF_ALIGN(base), col = SLF_COL(base);
    const xnode_t *ppr = kid(p, "pPr"); const char *a = ppr ? xml_attr(ppr, "algn") : NULL;
    if (a) { int v = !kstrcmp(a, "l") ? 1 : !kstrcmp(a, "ctr") ? 2 : !kstrcmp(a, "r") ? 3 : 0; if (v == (centred_default ? 2 : 1)) v = 0; al = v; }
    const xnode_t *run = kid(p, "r"), *rp = run ? kid(run, "rPr") : NULL;
    if (rp) {
        const char *v;
        b = (v = xml_attr(rp, "b")) ? (v[0] == '1' || v[0] == 't') : 0;
        it = (v = xml_attr(rp, "i")) ? (v[0] == '1' || v[0] == 't') : 0;
        if ((v = xml_attr(rp, "sz"))) { int sz = 0; while (*v >= '0' && *v <= '9' && sz < 100000) sz = sz * 10 + (*v++ - '0'); st = (sz - defsz + (sz >= defsz ? 200 : -200)) / 400; if (st < -2) st = -2; if (st > 5) st = 5; }
        const xnode_t *c = kid(kid(rp, "solidFill"), "srgbClr"); const char *hv = c ? xml_attr(c, "val") : NULL;
        if (hv && kstrlen(hv) == 6) { uint32_t x = 0; for (int i = 0; i < 6; i++) { int d = hexv(hv[i]); x = (x << 4) | (uint32_t)(d < 0 ? 0 : d); } col = near_tc(x, autoc); }
    }
    return SLF_MK(b, it, st, al, col);
}
static void para_text(const xnode_t *p, char *out, int max) {         /* text of one <a:p>: runs concatenated, <a:br> = space */
    out[0] = 0; int l = 0;
    for (const xnode_t *c = p->child; c; c = c->next) {
        if (nm_is(c, "r")) { const xnode_t *t = kid(c, "t"); if (t) { char tmp[400]; office_ascii(tmp, xml_text(t), sizeof tmp); for (int i = 0; tmp[i] && l < max - 1; i++) out[l++] = tmp[i]; } }
        else if (nm_is(c, "br") && l < max - 1) out[l++] = ' ';
        else if (nm_is(c, "fld")) { const xnode_t *t = kid(c, "t"); if (t) { char tmp[200]; office_ascii(tmp, xml_text(t), sizeof tmp); for (int i = 0; tmp[i] && l < max - 1; i++) out[l++] = tmp[i]; } }
    }
    out[l] = 0;
    int a = 0; while (out[a] == ' ') a++;
    if (a) memmove(out, out + a, (size_t)(l - a + 1));
    l = (int)kstrlen(out); while (l > 0 && out[l - 1] == ' ') out[--l] = 0;
}
static int g_sw = 12192000, g_sh = 6858000;                          /* slide size of the file being imported (EMU) */
static int emu_pm(const char *a, int total) { long long v = 0; bool neg = false; if (a && *a == '-') { neg = true; a++; } while (a && *a >= '0' && *a <= '9' && v < 100000000000LL) v = v * 10 + (*a++ - '0'); v = v * 1000 / (total > 0 ? total : 1); return (int)(neg ? -v : v); }
static bool read_line(slide_t *s, const xnode_t *sp) {              /* connector / line shape -> SO_LINE or SO_ARROW */
    const xnode_t *spr = kid(sp, "spPr"), *xf = kid(spr, "xfrm"), *off = kid(xf, "off"), *ext = kid(xf, "ext"), *ln = kid(spr, "ln");
    if (!off || !ext || s->nobj >= SL_OBJS) return false;
    int x = emu_pm(xml_attr(off, "x"), g_sw), y = emu_pm(xml_attr(off, "y"), g_sh), w = emu_pm(xml_attr(ext, "cx"), g_sw), h = emu_pm(xml_attr(ext, "cy"), g_sh);
    if ((w < 4 && h < 4) || x < -1000 || y < -1000 || x > 1000 || y > 1000) return false;
    const char *fv = xml_attr(xf, "flipV");
    bool flip = fv && (fv[0] == '1' || fv[0] == 't');
    const xnode_t *te = kid(ln, "tailEnd"), *he = kid(ln, "headEnd");
    const char *tt = te ? xml_attr(te, "type") : NULL, *ht = he ? xml_attr(he, "type") : NULL;
    bool arrow = (tt && kstrcmp(tt, "none")) || (ht && kstrcmp(ht, "none"));
    int fill = 0;
    const xnode_t *sf = kid(ln, "solidFill"), *clr = sf ? kid(sf, "srgbClr") : NULL; const char *hv = clr ? xml_attr(clr, "val") : NULL;
    if (hv && kstrlen(hv) == 6) { uint32_t v = 0; for (int i = 0; i < 6; i++) { int d = hexv(hv[i]); v = (v << 4) | (uint32_t)(d < 0 ? 0 : d); } fill = near_tc(v, SL_FG_RGB[s->bg]); }
    int idx = slide_obj_add(s, arrow ? SO_ARROW : SO_LINE, x < 0 ? 0 : x, y < 0 ? 0 : y, w > 1000 ? 1000 : w, h > 1000 ? 1000 : h);
    if (idx < 0) return false;
    s->o[idx].fill = (uint8_t)fill; s->o[idx].tf = flip ? 1 : 0;
    return true;
}
static bool read_shape(slide_t *s, const xnode_t *sp, const xnode_t *tb) {   /* a non-placeholder shape / text box -> object; false if it could not be taken */
    { const xnode_t *g0 = kid(kid(sp, "spPr"), "prstGeom"); const char *p0 = g0 ? xml_attr(g0, "prst") : NULL; if (p0 && (!kstrcmp(p0, "line") || !kstrcmp(p0, "straightConnector1"))) return read_line(s, sp); }
    const xnode_t *spr = kid(sp, "spPr"), *xf = kid(spr, "xfrm"), *off = kid(xf, "off"), *ext = kid(xf, "ext");
    if (!off || !ext || s->nobj >= SL_OBJS) return false;
    const xnode_t *geo = kid(spr, "prstGeom"); const char *pr = geo ? xml_attr(geo, "prst") : NULL;
    const xnode_t *cnv = kid(kid(sp, "nvSpPr"), "cNvSpPr"); const char *tbx = cnv ? xml_attr(cnv, "txBox") : NULL;
    int kind = (tbx && tbx[0] == '1') ? SO_TEXT : (pr && !kstrcmp(pr, "ellipse")) ? SO_ELLIPSE : (pr && !kstrcmp(pr, "roundRect")) ? SO_ROUND : SO_RECT;
    int x = emu_pm(xml_attr(off, "x"), g_sw), y = emu_pm(xml_attr(off, "y"), g_sh), w = emu_pm(xml_attr(ext, "cx"), g_sw), h = emu_pm(xml_attr(ext, "cy"), g_sh);
    if (w < 10 || h < 10 || x < -1000 || y < -1000 || x > 1000 || y > 1000) return false;
    int fill = kind == SO_TEXT ? 0 : 4;
    if (kid(spr, "noFill")) fill = 0;
    const xnode_t *sf = kid(spr, "solidFill"), *clr = sf ? kid(sf, "srgbClr") : NULL; const char *hv = clr ? xml_attr(clr, "val") : NULL;
    if (hv && kstrlen(hv) == 6) { uint32_t v = 0; for (int i = 0; i < 6; i++) { int d = hexv(hv[i]); v = (v << 4) | (uint32_t)(d < 0 ? 0 : d); } int f = near_tc(v, 0xFFFFFFFF); fill = f ? f : 4; }
    char txt[SL_OTEXT]; int l = 0; txt[0] = 0;
    for (const xnode_t *p = tb ? tb->child : NULL; p; p = p->next) {
        if (!nm_is(p, "p")) continue;
        char line[200]; para_text(p, line, sizeof line);
        if (!line[0]) continue;
        if (l && l < SL_OTEXT - 1) txt[l++] = ' ';
        for (int i = 0; line[i] && l < SL_OTEXT - 1; i++) txt[l++] = line[i];
        txt[l] = 0;
    }
    if (!txt[0] && kind == SO_TEXT) return false;
    int idx = slide_obj_add(s, kind, x < 0 ? 0 : x, y < 0 ? 0 : y, w > 1000 ? 1000 : w, h > 1000 ? 1000 : h);
    if (idx < 0) return false;
    sobj_t *o = &s->o[idx]; o->fill = (uint8_t)fill; memcpy(o->text, txt, (size_t)l + 1);
    o->tf = SLF_DEFAULT_BODY;
    o->tf = read_style(tb, 1800, kind != SO_TEXT, SLF_DEFAULT_BODY, sobj_text_rgb(s, o));      /* colours equal to the automatic contrast colour stay automatic */
    return true;
}
static const zip_t *g_z; static char g_spath[110]; static char g_mpath[SL_MEDIA][110]; static int g_mnum;
static void resolve_path(char *out, int max, const char *base, const char *tg) {   /* tg relative to the folder of base (or absolute) */
    if (tg[0] == '/') { kstrcpy_n(out, tg + 1, max); return; }
    char dir[110]; kstrcpy_n(dir, base, sizeof dir);
    int l = (int)kstrlen(dir); while (l > 0 && dir[l - 1] != '/') l--; dir[l] = 0;
    while (!kstrncmp(tg, "../", 3)) { tg += 3; if (l > 0) { l--; while (l > 0 && dir[l - 1] != '/') l--; dir[l] = 0; } }
    ksnprintf(out, (size_t)max, "%s%s", dir, tg);
}
static void read_pic(deck_t *d, slide_t *s, const xnode_t *pic) {
    const xnode_t *blip = kid(kid(pic, "blipFill"), "blip"), *xf = kid(kid(pic, "spPr"), "xfrm"), *off = kid(xf, "off"), *ext = kid(xf, "ext");
    if (!blip || !off || !ext || !g_z || s->nobj >= SL_OBJS) return;
    const char *rid = NULL;
    for (const xattr_t *a = blip->attrs; a; a = a->next) { size_t l = kstrlen(a->name); if (l >= 5 && !kstrcmp(a->name + l - 5, "embed")) rid = a->val; }
    if (!rid) return;
    int x = emu_pm(xml_attr(off, "x"), g_sw), y = emu_pm(xml_attr(off, "y"), g_sh), w = emu_pm(xml_attr(ext, "cx"), g_sw), h = emu_pm(xml_attr(ext, "cy"), g_sh);
    if (w < 10 || h < 10 || x < -1000 || y < -1000 || x > 1000 || y > 1000) return;
    char rp[140], base[110]; kstrcpy_n(base, g_spath, sizeof base);
    int l = (int)kstrlen(base); int sl = l; while (sl > 0 && base[sl - 1] != '/') sl--;
    char dirp[110]; memcpy(dirp, base, (size_t)sl); dirp[sl] = 0;                    /* (ksnprintf has no %.*s) */
    ksnprintf(rp, sizeof rp, "%s_rels/%s.rels", dirp, base + sl);
    int ri = zip_find(g_z, rp); if (ri < 0) return;
    size_t rn; uint8_t *rx = zip_read(g_z, ri, &rn); if (!rx) return;
    xnode_t *rr = xml_parse((const char *)rx, rn);
    char path[110]; path[0] = 0;
    for (const xnode_t *r = rr ? rr->child : NULL; r; r = r->next) { const char *id = xml_attr(r, "Id"), *tg = xml_attr(r, "Target"); if (id && tg && !kstrcmp(id, rid)) { resolve_path(path, sizeof path, g_spath, tg); break; } }
    xml_free(rr); kfree(rx);
    if (!path[0]) return;
    int mi = -1;
    for (int i = 0; i < g_mnum; i++) if (!kstrcmp(g_mpath[i], path)) { mi = i; break; }
    if (mi < 0) {
        int zi = zip_find(g_z, path); if (zi < 0) return;
        size_t fn; uint8_t *fx = zip_read(g_z, zi, &fn); if (!fx) return;
        mi = deck_media_add(d, fx, fn); kfree(fx);
        if (mi < 0 || mi >= SL_MEDIA) return;
        kstrcpy_n(g_mpath[mi], path, sizeof g_mpath[mi]); g_mnum = mi + 1;
    }
    int idx = slide_obj_add(s, SO_PIC, x < 0 ? 0 : x, y < 0 ? 0 : y, w > 1000 ? 1000 : w, h > 1000 ? 1000 : h);
    if (idx >= 0) { s->o[idx].media = (uint8_t)mi; s->o[idx].fill = 0; }
}
static bool read_slide(deck_t *d, const uint8_t *xml, size_t n) {
    xnode_t *root = xml_parse((const char *)xml, n);
    if (!root) return false;
    if (d->n >= SL_MAX) { xml_free(root); return true; }
    slide_t *s = &d->s[d->n++]; memset(s, 0, sizeof *s); s->layout = SL_LAY_BULLETS; s->tf = SLF_DEFAULT_BODY; s->bf = SLF_DEFAULT_BODY;
    const xnode_t *csld = kid(root, "cSld");
    const xnode_t *bg = kid(kid(csld, "bg"), "bgPr");
    const xnode_t *sf = kid(bg, "solidFill"), *clr = kid(sf, "srgbClr");
    if (clr) s->bg = (uint8_t)near_bg(xml_attr(clr, "val"));
    bool has_title = false, has_sub = false, bf_set = false; int blen = 0;
    const xnode_t *tree = kid(csld, "spTree");
    for (const xnode_t *sp = tree ? tree->child : NULL; sp; sp = sp->next) {
        if (nm_is(sp, "pic")) { read_pic(d, s, sp); continue; }
        if (nm_is(sp, "cxnSp")) { read_line(s, sp); continue; }
        if (!nm_is(sp, "sp")) continue;
        const xnode_t *ph = kid(kid(kid(sp, "nvSpPr"), "nvPr"), "ph");
        const char *pt = ph ? xml_attr(ph, "type") : NULL;
        bool is_title = pt && (!kstrcmp(pt, "title") || !kstrcmp(pt, "ctrTitle"));
        if (pt && !kstrcmp(pt, "ctrTitle")) has_title = true;
        if (pt && !kstrcmp(pt, "subTitle")) has_sub = true;
        const xnode_t *tb = kid(sp, "txBody");
        if (!ph && read_shape(s, sp, tb)) continue;
        if (tb) {
            uint32_t autoc = SL_FG_RGB[s->bg]; bool any_text = false;
            for (const xnode_t *p = tb->child; p; p = p->next) if (nm_is(p, "p") && kid(p, "r")) { any_text = true; break; }
            if (any_text) {
                if (is_title) s->tf = read_style(tb, (pt && !kstrcmp(pt, "ctrTitle")) ? 4400 : 3600, pt && !kstrcmp(pt, "ctrTitle"), SLF_DEFAULT_BODY, autoc);
                else if (!bf_set) { s->bf = read_style(tb, 2400, pt && !kstrcmp(pt, "subTitle"), SLF_DEFAULT_BODY, autoc); bf_set = true; }
            }
        }
        for (const xnode_t *p = tb ? tb->child : NULL; p; p = p->next) {
            if (!nm_is(p, "p")) continue;
            char line[400]; para_text(p, line, sizeof line);
            if (!line[0]) continue;
            if (is_title) { int l = (int)kstrlen(s->title); if (l) { if (l < SL_TITLE - 1) s->title[l++] = ' '; } for (int i = 0; line[i] && l < SL_TITLE - 1; i++) s->title[l++] = line[i]; s->title[l] = 0; }
            else {
                if (blen > 0 && blen < SL_BODY - 1) s->body[blen++] = '\n';
                for (int i = 0; line[i] && blen < SL_BODY - 1; i++) s->body[blen++] = line[i];
                s->body[blen] = 0;
            }
        }
    }
    s->layout = (uint8_t)((has_title || has_sub) ? SL_LAY_TITLE : blen == 0 ? SL_LAY_TITLEONLY : SL_LAY_BULLETS);
    xml_free(root);
    return true;
}
bool pptx_import(deck_t *d, const uint8_t *buf, size_t len) {
    zip_t z;
    if (!zip_open(&z, buf, len)) return false;
    deck_t *t = deck_new();
    if (!t) { zip_close(&z); return false; }
    t->n = 0; g_z = &z; g_mnum = 0; g_spath[0] = 0;
    int pi = zip_find(&z, "ppt/presentation.xml"), ri = zip_find(&z, "ppt/_rels/presentation.xml.rels");
    bool any = false;
    if (pi >= 0 && ri >= 0) {
        size_t pn, rn; uint8_t *px = zip_read(&z, pi, &pn), *rx = zip_read(&z, ri, &rn);
        xnode_t *pr = px ? xml_parse((const char *)px, pn) : NULL, *rr = rx ? xml_parse((const char *)rx, rn) : NULL;
        const xnode_t *szn = kid(pr, "sldSz"); g_sw = 12192000; g_sh = 6858000;
        if (szn) { const char *a = xml_attr(szn, "cx"), *b = xml_attr(szn, "cy"); int cx = 0, cy = 0; while (a && *a >= '0' && *a <= '9' && cx < 100000000) cx = cx * 10 + (*a++ - '0'); while (b && *b >= '0' && *b <= '9' && cy < 100000000) cy = cy * 10 + (*b++ - '0'); if (cx > 0 && cy > 0) { g_sw = cx; g_sh = cy; } }
        const xnode_t *lst = kid(pr, "sldIdLst");
        for (const xnode_t *sid = lst ? lst->child : NULL; sid && rr; sid = sid->next) {
            const char *rid = nm_is(sid, "sldId") ? rid_of(sid) : NULL;
            if (!rid) continue;
            for (const xnode_t *r = rr->child; r; r = r->next) {
                const char *id = xml_attr(r, "Id"), *tg = xml_attr(r, "Target");
                if (!id || !tg || kstrcmp(id, rid)) continue;
                char path[110]; if (tg[0] == '/') kstrcpy_n(path, tg + 1, sizeof path); else ksnprintf(path, sizeof path, "ppt/%s", tg);
                int si = zip_find(&z, path); kstrcpy_n(g_spath, path, sizeof g_spath);
                if (si >= 0) { size_t sn; uint8_t *sx = zip_read(&z, si, &sn); if (sx) { if (read_slide(t, sx, sn)) any = true; kfree(sx); } }
                break;
            }
        }
        xml_free(pr); xml_free(rr); kfree(px); kfree(rx);
    }
    if (!any) {                                                      /* no usable slide list: try slide1.xml, slide2.xml, ... */
        for (int i = 1; i <= SL_MAX; i++) {
            char path[48]; ksnprintf(path, sizeof path, "ppt/slides/slide%d.xml", i);
            int si = zip_find(&z, path); if (si < 0) break; kstrcpy_n(g_spath, path, sizeof g_spath);
            size_t sn; uint8_t *sx = zip_read(&z, si, &sn); if (sx) { if (read_slide(t, sx, sn)) any = true; kfree(sx); }
        }
    }
    zip_close(&z); g_z = NULL;
    g_sw = 12192000; g_sh = 6858000;
    bool ok = any && t->n > 0;
    if (ok) deck_adopt(d, t);
    deck_free(t);
    return ok;
}
