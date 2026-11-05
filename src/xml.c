#include "office.h"

typedef struct { const char *p, *end; bool bad; int depth; } xp_t;

static bool nm_char(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == ':' || c == '_' || c == '-' || c == '.'; }
static bool ws(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; }

static int put_utf8(char *o, uint32_t c) {
    if (c < 0x80) { o[0] = (char)c; return 1; }
    if (c < 0x800) { o[0] = (char)(0xC0 | c >> 6); o[1] = (char)(0x80 | (c & 63)); return 2; }
    if (c < 0x10000) { o[0] = (char)(0xE0 | c >> 12); o[1] = (char)(0x80 | ((c >> 6) & 63)); o[2] = (char)(0x80 | (c & 63)); return 3; }
    o[0] = (char)(0xF0 | c >> 18); o[1] = (char)(0x80 | ((c >> 12) & 63)); o[2] = (char)(0x80 | ((c >> 6) & 63)); o[3] = (char)(0x80 | (c & 63)); return 4;
}

/* decode entities of s[0..n) into a new NUL-terminated string */
static char *decode(const char *s, size_t n) {
    char *o = kmalloc(n + 1);
    if (!o) return NULL;
    size_t j = 0;
    for (size_t i = 0; i < n;) {
        if (s[i] != '&') { o[j++] = s[i++]; continue; }
        size_t k = i + 1;
        while (k < n && k - i < 12 && s[k] != ';') k++;
        if (k >= n || s[k] != ';') { o[j++] = s[i++]; continue; }
        const char *e = s + i + 1; size_t el = k - i - 1;
        if (el == 2 && !kstrncmp(e, "lt", 2)) o[j++] = '<';
        else if (el == 2 && !kstrncmp(e, "gt", 2)) o[j++] = '>';
        else if (el == 3 && !kstrncmp(e, "amp", 3)) o[j++] = '&';
        else if (el == 4 && !kstrncmp(e, "quot", 4)) o[j++] = '"';
        else if (el == 4 && !kstrncmp(e, "apos", 4)) o[j++] = '\'';
        else if (el >= 2 && e[0] == '#') {
            uint32_t c = 0; bool ok = true;
            if (e[1] == 'x' || e[1] == 'X') { for (size_t q = 2; q < el; q++) { char d = e[q]; int v = d >= '0' && d <= '9' ? d - '0' : d >= 'a' && d <= 'f' ? d - 'a' + 10 : d >= 'A' && d <= 'F' ? d - 'A' + 10 : -1; if (v < 0) { ok = false; break; } c = c * 16 + (uint32_t)v; } if (el == 2) ok = false; }
            else for (size_t q = 1; q < el; q++) { if (e[q] < '0' || e[q] > '9') { ok = false; break; } c = c * 10 + (uint32_t)(e[q] - '0'); }
            if (!ok || c > 0x10FFFF || c == 0) { o[j++] = '?'; } else j += (size_t)put_utf8(o + j, c);
        } else { o[j++] = '&'; k = i; }                                  /* unknown entity: keep '&' literally */
        i = k + 1;
    }
    o[j] = 0;
    return o;
}

static xnode_t *nnew(xnode_t *parent) {
    xnode_t *n = kmalloc(sizeof *n);
    if (!n) return NULL;
    memset(n, 0, sizeof *n);
    n->parent = parent;
    if (parent) { if (parent->last) parent->last->next = n; else parent->child = n; parent->last = n; }
    return n;
}

void xml_free(xnode_t *n) {
    while (n) {
        xnode_t *nx = n->next;
        xml_free(n->child);
        for (xattr_t *a = n->attrs; a;) { xattr_t *an = a->next; if (a->val) kfree(a->val); kfree(a); a = an; }
        if (n->text) kfree(n->text);
        kfree(n);
        n = nx;
    }
}

static void append_text(xnode_t *n, char *t) {
    if (!t) return;
    if (!n->text) { n->text = t; return; }
    size_t a = kstrlen(n->text), b = kstrlen(t);
    char *m = kmalloc(a + b + 1);
    if (m) { memcpy(m, n->text, a); memcpy(m + a, t, b + 1); kfree(n->text); n->text = m; }
    kfree(t);
}

static bool starts(const xp_t *x, const char *lit) { size_t l = kstrlen(lit); return (size_t)(x->end - x->p) >= l && !kstrncmp(x->p, lit, l); }
static void skip_to(xp_t *x, const char *lit) {                          /* advance just past `lit` */
    size_t l = kstrlen(lit);
    while ((size_t)(x->end - x->p) >= l) { if (!kstrncmp(x->p, lit, l)) { x->p += l; return; } x->p++; }
    x->bad = true; x->p = x->end;
}

xnode_t *xml_parse(const char *s, size_t n) {
    xp_t x = { s, s + n, false, 0 };
    xnode_t *root = NULL, *cur = NULL;
    while (x.p < x.end && !x.bad) {
        if (*x.p != '<') {
            const char *t = x.p;
            while (x.p < x.end && *x.p != '<') x.p++;
            if (cur) append_text(cur, decode(t, (size_t)(x.p - t)));
            continue;
        }
        if (starts(&x, "<?")) { skip_to(&x, "?>"); continue; }
        if (starts(&x, "<!--")) { skip_to(&x, "-->"); continue; }
        if (starts(&x, "<![CDATA[")) {
            x.p += 9; const char *t = x.p; skip_to(&x, "]]>");
            if (!x.bad && cur) { size_t l = (size_t)(x.p - 3 - t); char *c = kmalloc(l + 1); if (c) { memcpy(c, t, l); c[l] = 0; append_text(cur, c); } }
            continue;
        }
        if (starts(&x, "<!")) { while (x.p < x.end && *x.p != '>') x.p++; if (x.p < x.end) x.p++; continue; }       /* DOCTYPE (no internal subset support) */
        if (starts(&x, "</")) {
            x.p += 2;
            const char *nm = x.p;
            while (x.p < x.end && nm_char(*x.p)) x.p++;
            size_t l = (size_t)(x.p - nm);
            while (x.p < x.end && ws(*x.p)) x.p++;
            if (x.p >= x.end || *x.p != '>' || !cur || kstrlen(cur->name) != l || kstrncmp(cur->name, nm, l)) { x.bad = true; break; }
            x.p++;
            cur = cur->parent; x.depth--;
            if (!cur) break;                                              /* root closed */
            continue;
        }
        /* start tag */
        x.p++;
        const char *nm = x.p;
        while (x.p < x.end && nm_char(*x.p)) x.p++;
        size_t l = (size_t)(x.p - nm);
        if (l == 0 || l >= sizeof cur->name || x.depth > 200) { x.bad = true; break; }
        if (!cur && root) { x.bad = true; break; }
        xnode_t *nd = nnew(cur);
        if (!nd) { x.bad = true; break; }
        memcpy(nd->name, nm, l); nd->name[l] = 0;
        if (!root) root = nd;
        xattr_t **tail = &nd->attrs;
        bool selfclose = false;
        for (;;) {
            while (x.p < x.end && ws(*x.p)) x.p++;
            if (x.p >= x.end) { x.bad = true; break; }
            if (*x.p == '/') { if (x.p + 1 < x.end && x.p[1] == '>') { x.p += 2; selfclose = true; } else x.bad = true; break; }
            if (*x.p == '>') { x.p++; break; }
            const char *an = x.p;
            while (x.p < x.end && nm_char(*x.p)) x.p++;
            size_t al = (size_t)(x.p - an);
            if (al == 0 || al >= sizeof((xattr_t *)0)->name) { x.bad = true; break; }
            while (x.p < x.end && ws(*x.p)) x.p++;
            if (x.p >= x.end || *x.p != '=') { x.bad = true; break; }
            x.p++;
            while (x.p < x.end && ws(*x.p)) x.p++;
            if (x.p >= x.end || (*x.p != '"' && *x.p != '\'')) { x.bad = true; break; }
            char q = *x.p++; const char *vs = x.p;
            while (x.p < x.end && *x.p != q) x.p++;
            if (x.p >= x.end) { x.bad = true; break; }
            xattr_t *a = kmalloc(sizeof *a);
            if (!a) { x.bad = true; break; }
            memset(a, 0, sizeof *a);
            memcpy(a->name, an, al); a->name[al] = 0;
            a->val = decode(vs, (size_t)(x.p - vs));
            x.p++;
            *tail = a; tail = &a->next;
        }
        if (x.bad) break;
        if (!selfclose) { cur = nd; x.depth++; }
        else if (!cur) break;                                              /* <root/> */
    }
    if (x.bad || !root || cur) { xml_free(root); return NULL; }
    /* drop whitespace-only text from elements that have children (indentation) */
    for (xnode_t *st = root; st;) {
        if (st->child && st->text) { bool all = true; for (const char *c = st->text; *c; c++) if (!ws(*c)) { all = false; break; } if (all) { kfree(st->text); st->text = NULL; } }
        if (st->child) st = st->child;
        else { while (st && !st->next) st = st->parent; if (st) st = st->next; }
    }
    return root;
}

static bool nmatch(const char *have, const char *want) {
    if (!want) return true;
    if (!kstrcmp(have, want)) return true;
    for (const char *c = want; *c; c++) if (*c == ':') return false;       /* prefixed pattern must match exactly */
    const char *col = NULL;
    for (const char *c = have; *c; c++) if (*c == ':') col = c;
    return col && !kstrcmp(col + 1, want);
}

xnode_t *xml_child(const xnode_t *n, const char *name) {
    if (!n) return NULL;
    for (xnode_t *c = n->child; c; c = c->next) if (nmatch(c->name, name)) return c;
    return NULL;
}
xnode_t *xml_next(const xnode_t *n, const char *name) {
    if (!n) return NULL;
    for (xnode_t *c = n->next; c; c = c->next) if (nmatch(c->name, name)) return c;
    return NULL;
}
const char *xml_attr(const xnode_t *n, const char *name) {
    if (!n) return NULL;
    for (xattr_t *a = n->attrs; a; a = a->next) if (nmatch(a->name, name)) return a->val;
    return NULL;
}
const char *xml_text(const xnode_t *n) { return n && n->text ? n->text : ""; }
