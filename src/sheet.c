#include "sheet.h"

/* ---------------- helpers ---------------- */
static char up(char c) { return (c >= 'a' && c <= 'z') ? (char)(c - 32) : c; }
static bool isdig(char c) { return c >= '0' && c <= '9'; }
static bool isalp(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }

static sval_t v_num(int64_t n) { sval_t v; memset(&v, 0, sizeof v); v.t = SV_NUM; v.n = n; return v; }
static sval_t v_bool(bool b) { sval_t v; memset(&v, 0, sizeof v); v.t = SV_BOOL; v.n = b ? 1 : 0; return v; }
static sval_t v_err(const char *e) { sval_t v; memset(&v, 0, sizeof v); v.t = SV_ERR; kstrcpy_n(v.s, e, sizeof v.s); return v; }
static sval_t v_text(const char *s, int n) { sval_t v; memset(&v, 0, sizeof v); v.t = SV_TEXT; if (n > 27) n = 27; memcpy(v.s, s, (size_t)n); v.s[n] = 0; return v; }
static sval_t v_empty(void) { sval_t v; memset(&v, 0, sizeof v); return v; }
#define E_NUM  v_err("#NUM!")
#define E_DIV  v_err("#DIV/0!")
#define E_VAL  v_err("#VALUE!")
#define E_REF  v_err("#REF!")
#define E_NAME v_err("#NAME?")
#define E_SYN  v_err("#ERROR!")

bool sheet_parse_num(const char *s, int64_t *out) {
    while (*s == ' ') s++;
    bool neg = false; if (*s == '-') { neg = true; s++; } else if (*s == '+') s++;
    if (!isdig(*s) && *s != '.') return false;
    int64_t ip = 0, fp = 0; int fd = 0; bool any = false;
    while (isdig(*s)) { ip = ip * 10 + (*s++ - '0'); any = true; if (ip > 9000000000000LL) return false; }
    if (*s == '.') { s++; while (isdig(*s)) { if (fd < 6) { fp = fp * 10 + (*s - '0'); fd++; } s++; any = true; } }
    if (!any) return false;
    while (fd < 6) { fp *= 10; fd++; }
    while (*s == ' ') s++;
    if (*s) return false;
    int64_t v = ip * SH_S + fp;
    *out = neg ? -v : v;
    return true;
}

int sheet_cellname(int col, int row, char *out, int max) { return ksnprintf(out, (size_t)max, "%c%d", 'A' + col, row + 1); }

static bool ref_at(const char **pp, int *col, int *row) {      /* [$]A[$]1 */
    const char *p = *pp;
    if (*p == '$') p++;
    if (!isalp(*p)) return false;
    int c = up(*p) - 'A'; p++;
    if (*p == '$') p++;
    if (!isdig(*p)) return false;
    int r = 0; while (isdig(*p)) { if (r > 100000) return false; r = r * 10 + (*p++ - '0'); }
    if (isalp(*p)) return false;                                  /* e.g. "A1B" is not a ref */
    *col = c; *row = r - 1; *pp = p;
    return true;
}
bool sheet_parse_ref(const char *s, int *col, int *row) {
    const char *p = s;
    if (!ref_at(&p, col, row)) return false;
    return *p == 0 && *col >= 0 && *col < SH_COLS && *row >= 0 && *row < SH_ROWS;
}

/* ---------------- fixed-point arithmetic ---------------- */
static bool f_mul(int64_t a, int64_t b, int64_t *o) {
    int64_t t;
    if (!__builtin_mul_overflow(a, b, &t)) { *o = (t >= 0 ? t + SH_S / 2 : t - SH_S / 2) / SH_S; return true; }
    int64_t hi = a / SH_S, lo = a % SH_S, x, y, z;
    if (__builtin_mul_overflow(hi, b, &x) || __builtin_mul_overflow(lo, b, &y)) return false;
    y /= SH_S;
    if (__builtin_add_overflow(x, y, &z)) return false;
    *o = z; return true;
}
static bool f_div(int64_t a, int64_t b, int64_t *o) {            /* b != 0 */
    int64_t t;
    if (!__builtin_mul_overflow(a, SH_S, &t)) { *o = (t + (((t < 0) == (b < 0)) ? b / 2 : -(b / 2))) / b; return true; }
    int64_t x = a / b, y = a % b, z, w;
    if (__builtin_mul_overflow(x, SH_S, &z) || __builtin_mul_overflow(y, SH_S, &w)) return false;
    w /= b;
    if (__builtin_add_overflow(z, w, o)) return false;
    return true;
}
static int64_t isqrt64(uint64_t x) { uint64_t r = 0, bit = 1ULL << 62; while (bit > x) bit >>= 2; while (bit) { if (x >= r + bit) { x -= r + bit; r = (r >> 1) + bit; } else r >>= 1; bit >>= 2; } return (int64_t)r; }

/* ---------------- evaluator ---------------- */
typedef struct { sheet_t *sh; const char *p; bool skip; int depth; } ev_t;
static sval_t cell_eval(sheet_t *sh, int c, int r, int depth);
static sval_t ex(ev_t *e);

static void ws(ev_t *e) { while (*e->p == ' ' || *e->p == '\t') e->p++; }
static bool as_num(const sval_t *v, int64_t *n) {
    if (v->t == SV_NUM || v->t == SV_BOOL) { *n = v->n; return true; }
    if (v->t == SV_EMPTY) { *n = 0; return true; }
    if (v->t == SV_TEXT) return sheet_parse_num(v->s, n);
    return false;
}

const uint32_t SF_TEXT_RGB[8] = { 0x001D1D1F, 0x00D92D20, 0x00E8710A, 0x001E8E3E, 0x000A58CA, 0x008E44AD, 0x006E6E73, 0x00FFFFFF };
const uint32_t SF_FILL_RGB[8] = { 0x00FFFFFF, 0x00FFF176, 0x00C8E6C9, 0x00BBDEFB, 0x00F8BBD0, 0x00FFE0B2, 0x00E0E0E3, 0x003A3A3C };

static bool fmt_number(int64_t n, int nf, char *out, int max) {
    int dec = 0; bool thou = false, pct = false, cur = false;
    switch (nf) { case 1: dec = 0; break; case 2: dec = 2; break; case 3: dec = 2; pct = true; break; case 4: dec = 2; thou = true; cur = true; break; case 5: dec = 0; thou = true; break; default: return false; }
    if (pct && __builtin_mul_overflow(n, 100, &n)) return false;
    bool neg = n < 0; uint64_t a = neg ? (uint64_t)(-(n + 1)) + 1 : (uint64_t)n;
    uint64_t unit = 1; for (int i = 0; i < 6 - dec; i++) unit *= 10;
    uint64_t r = (a + unit / 2) / unit, p10 = 1; for (int i = 0; i < dec; i++) p10 *= 10;
    uint64_t ip = r / p10, fp = r % p10;
    char t[48], ds[24]; int l = ksnprintf(ds, sizeof ds, "%lu", (unsigned long)ip), o = 0;
    if (neg && (ip || fp)) t[o++] = '-';
    if (cur) t[o++] = '$';
    for (int i = 0; i < l; i++) { if (thou && i && (l - i) % 3 == 0) t[o++] = ','; t[o++] = ds[i]; }
    if (dec) { char fs[8]; ksnprintf(fs, sizeof fs, "%02lu", (unsigned long)fp); t[o++] = '.'; t[o++] = fs[0]; t[o++] = fs[1]; }
    if (pct) t[o++] = '%';
    t[o] = 0;
    kstrcpy_n(out, t, (size_t)max);
    return true;
}
static void display_ex(const sheet_t *s, int col, int row, char *out, int max, bool formatted) {
    if (col >= 0 && col < SH_COLS && row >= 0 && row < SH_ROWS) {
        const scell_t *ce = &s->c[row * SH_COLS + col];
        if (ce->kind == 2 && ce->txt) { const char *t = ce->txt; if (t[0] == '\'') t++; kstrcpy_n(out, t, (size_t)max); return; }
        if (formatted && ce->kind != 0 && ce->v.t == SV_NUM && SF_NUM(ce->fmt) && fmt_number(ce->v.n, SF_NUM(ce->fmt), out, max)) return;
    }
    sheet_fmt(sheet_val(s, col, row), out, max);
}
void sheet_display(const sheet_t *s, int col, int row, char *out, int max) { display_ex(s, col, row, out, max, true); }
uint16_t sheet_getfmt(const sheet_t *s, int col, int row) { if (col < 0 || col >= SH_COLS || row < 0 || row >= SH_ROWS) return 0; return s->c[row * SH_COLS + col].fmt; }
bool sheet_setfmt(sheet_t *s, int col, int row, uint16_t fmt) {
    if (col < 0 || col >= SH_COLS || row < 0 || row >= SH_ROWS) return false;
    scell_t *ce = &s->c[row * SH_COLS + col];
    if (ce->fmt == fmt) return true;
    ce->fmt = fmt; s->modified = true;
    if (fmt) { if (col + 1 > s->used_cols) s->used_cols = col + 1; if (row + 1 > s->used_rows) s->used_rows = row + 1; }
    return true;
}
void sheet_fmt(const sval_t *v, char *out, int max) {
    switch (v->t) {
    case SV_EMPTY: out[0] = 0; break;
    case SV_TEXT: case SV_ERR: kstrcpy_n(out, v->s, (size_t)max); break;
    case SV_BOOL: kstrcpy_n(out, v->n ? "TRUE" : "FALSE", (size_t)max); break;
    default: {
        uint64_t a = v->n < 0 ? (uint64_t)(-(v->n + 1)) + 1 : (uint64_t)v->n;
        char t[40]; int l = ksnprintf(t, sizeof t, "%s%lu.%06lu", v->n < 0 ? "-" : "", (unsigned long)(a / SH_S), (unsigned long)(a % SH_S));
        while (l > 0 && t[l - 1] == '0') t[--l] = 0;
        if (l > 0 && t[l - 1] == '.') t[--l] = 0;
        kstrcpy_n(out, t, (size_t)max);
    }
    }
}

typedef struct { int c1, r1, c2, r2; } rng_t;
static bool try_range(ev_t *e, rng_t *g) {                      /* A1 or A1:B9 at the cursor, not followed by '(' */
    const char *q = e->p; int c, r;
    if (!ref_at(&q, &c, &r)) return false;
    g->c1 = g->c2 = c; g->r1 = g->r2 = r;
    if (*q == ':') { const char *q2 = q + 1; int c2, r2; if (!ref_at(&q2, &c2, &r2)) return false; g->c2 = c2; g->r2 = r2; q = q2; }
    e->p = q;
    if (g->c1 > g->c2) { int t = g->c1; g->c1 = g->c2; g->c2 = t; }
    if (g->r1 > g->r2) { int t = g->r1; g->r1 = g->r2; g->r2 = t; }
    return true;
}

/* aggregate over one argument (a range or a scalar expression) */
typedef struct { int64_t sum, mn, mx, prod; int cnt, cnta; bool err; sval_t ev; bool any; } agg_t;
static void agg_num(agg_t *a, int64_t n) {
    if (!a->any) { a->mn = a->mx = n; a->prod = n; a->any = true; } else { if (n < a->mn) a->mn = n; if (n > a->mx) a->mx = n; int64_t t; if (!f_mul(a->prod, n, &t)) a->err = true, a->ev = E_NUM; else a->prod = t; }
    int64_t s; if (__builtin_add_overflow(a->sum, n, &s)) { a->err = true; a->ev = E_NUM; } else a->sum = s;
    a->cnt++;
}
static void agg_arg(ev_t *e, agg_t *a) {
    ws(e);
    const char *save = e->p; rng_t g;
    if (!e->skip && try_range(e, &g)) {
        ws(e);
        if (*e->p == ',' || *e->p == ')') {
            for (int r = g.r1; r <= g.r2; r++) for (int c = g.c1; c <= g.c2; c++) {
                sval_t v = cell_eval(e->sh, c, r, e->depth + 1);
                if (v.t == SV_ERR) { if (!a->err) { a->err = true; a->ev = v; } }
                else if (v.t == SV_NUM) agg_num(a, v.n);
                if (v.t != SV_EMPTY) a->cnta++;
            }
            return;
        }
        e->p = save;
    }
    sval_t v = ex(e);
    if (v.t == SV_ERR) { if (!a->err) { a->err = true; a->ev = v; } return; }
    if (v.t != SV_EMPTY) a->cnta++;
    int64_t n; if (v.t == SV_NUM || v.t == SV_BOOL) agg_num(a, v.n); else if (v.t == SV_TEXT && as_num(&v, &n)) agg_num(a, n);
}

static bool is_true(const sval_t *v) { int64_t n; if (v->t == SV_TEXT) return v->s[0] != 0; return as_num(v, &n) && n != 0; }

static sval_t round_to(int64_t x, int digits) {
    if (digits < 0) digits = 0;
    if (digits >= 6) return v_num(x);
    int64_t u = 1; for (int i = 0; i < 6 - digits; i++) u *= 10;
    int64_t a = x < 0 ? -x : x, r = ((a + u / 2) / u) * u;
    return v_num(x < 0 ? -r : r);
}

static bool range_arg(ev_t *e, rng_t *g) {           /* the next argument must be a plain range / cell */
    ws(e);
    const char *save = e->p;
    if (try_range(e, g)) { ws(e); if (*e->p == ',' || *e->p == ')') return true; }
    e->p = save;
    return false;
}
static bool crit_match(const sval_t *cell, const sval_t *crit) {   /* SUMIF/COUNTIF criterion: 5, "x", ">5", "<>x", "<=3" */
    char cs[40]; int op = 0; const char *rest = NULL; int64_t cn, vn;
    if (crit->t == SV_TEXT) {
        const char *t = crit->s;
        if (t[0] == '>' && t[1] == '=') { op = 5; rest = t + 2; } else if (t[0] == '<' && t[1] == '=') { op = 3; rest = t + 2; }
        else if (t[0] == '<' && t[1] == '>') { op = 1; rest = t + 2; } else if (t[0] == '>') { op = 4; rest = t + 1; }
        else if (t[0] == '<') { op = 2; rest = t + 1; } else if (t[0] == '=') { op = 0; rest = t + 1; } else rest = t;
        kstrcpy_n(cs, rest, sizeof cs);
    } else { sheet_fmt(crit, cs, sizeof cs); }
    int cmp;
    if (sheet_parse_num(cs, &cn) && (cell->t == SV_NUM || cell->t == SV_BOOL)) { vn = cell->n; cmp = vn < cn ? -1 : vn > cn ? 1 : 0; }
    else {
        if (cell->t == SV_EMPTY && cs[0]) cmp = -1;
        else if (cell->t == SV_NUM && !sheet_parse_num(cs, &cn)) cmp = op == 1 ? 1 : -2;      /* number vs text never equal */
        else { char x[40], y[40]; sheet_fmt(cell, x, sizeof x); kstrcpy_n(y, cs, sizeof y); for (char *q = x; *q; q++) *q = up(*q); for (char *q = y; *q; q++) *q = up(*q); cmp = kstrcmp(x, y); if (cmp) cmp = cmp < 0 ? -1 : 1; }
    }
    if (cmp == -2) return op == 1;
    return op == 0 ? cmp == 0 : op == 1 ? cmp != 0 : op == 2 ? cmp < 0 : op == 3 ? cmp <= 0 : op == 4 ? cmp > 0 : cmp >= 0;
}
static sval_t range_func(ev_t *e, const char *name) {      /* SUMIF COUNTIF VLOOKUP; e->p is just after '(' */
    rng_t g, g2; sval_t a[3]; int na = 0; bool have2 = false;
    bool isv = !kstrcmp(name, "VLOOKUP");
    if (isv) {                                          /* VLOOKUP(key, range, col, [approx]) */
        a[0] = ex(e); ws(e); if (*e->p != ',') return E_SYN; e->p++;
        if (!range_arg(e, &g)) return E_SYN;
        ws(e); if (*e->p != ',') return E_SYN; e->p++;
        a[1] = ex(e); ws(e);
        na = 2;
        if (*e->p == ',') { e->p++; a[2] = ex(e); ws(e); na = 3; }
    } else {                                            /* SUMIF/COUNTIF(range, criterion, [sum_range]) */
        if (!range_arg(e, &g)) return E_SYN;
        ws(e); if (*e->p != ',') return E_SYN; e->p++;
        a[0] = ex(e); ws(e);
        if (*e->p == ',') { e->p++; if (!range_arg(e, &g2)) return E_SYN; have2 = true; ws(e); }
    }
    if (*e->p != ')') return E_SYN;
    e->p++;
    if (e->skip) return v_num(0);
    if (a[0].t == SV_ERR) return a[0];
    if (isv) {
        int64_t col; if (!as_num(&a[1], &col) || col < SH_S) return E_VAL;
        int ci = (int)(col / SH_S) - 1;
        if (g.c1 + ci > g.c2) return E_REF;
        bool approx = true;
        if (na == 3) { int64_t t; if (as_num(&a[2], &t)) approx = t != 0; }
        int found = -1; int64_t kn; bool knum = as_num(&a[0], &kn) && a[0].t != SV_TEXT;
        for (int r = g.r1; r <= g.r2; r++) {
            sval_t v = cell_eval(e->sh, g.c1, r, 0);
            if (v.t == SV_ERR || v.t == SV_EMPTY) continue;
            int cmp;
            if (knum && (v.t == SV_NUM || v.t == SV_BOOL)) cmp = v.n < kn ? -1 : v.n > kn ? 1 : 0;
            else if (!knum && v.t == SV_TEXT) { char x[40], y[40]; sheet_fmt(&v, x, sizeof x); sheet_fmt(&a[0], y, sizeof y); for (char *q = x; *q; q++) *q = up(*q); for (char *q = y; *q; q++) *q = up(*q); cmp = kstrcmp(x, y); }
            else continue;
            if (!approx) { if (cmp == 0) { found = r; break; } }
            else if (cmp <= 0) found = r; else break;
        }
        if (found < 0) return v_err("#N/A");
        sval_t out = cell_eval(e->sh, g.c1 + ci, found, 0);
        return out.t == SV_EMPTY ? v_num(0) : out;
    }
    int64_t sum = 0, cnt = 0;
    bool isc = !kstrcmp(name, "COUNTIF");
    for (int r = g.r1; r <= g.r2; r++) for (int c = g.c1; c <= g.c2; c++) {
        sval_t v = cell_eval(e->sh, c, r, 0);
        if (v.t == SV_ERR || !crit_match(&v, &a[0])) continue;
        cnt++;
        if (!isc) {
            sval_t s = have2 ? cell_eval(e->sh, g2.c1 + (c - g.c1), g2.r1 + (r - g.r1), 0) : v;
            if (s.t == SV_NUM && __builtin_add_overflow(sum, s.n, &sum)) return E_NUM;
        }
    }
    return isc ? v_num(cnt * SH_S) : v_num(sum);
}

static sval_t func(ev_t *e, const char *name) {
    /* arguments are parsed here; e->p is just after '(' */
    agg_t a; memset(&a, 0, sizeof a);
    bool agg = !kstrcmp(name, "SUM") || !kstrcmp(name, "AVERAGE") || !kstrcmp(name, "AVG") || !kstrcmp(name, "MIN") || !kstrcmp(name, "MAX") || !kstrcmp(name, "COUNT") || !kstrcmp(name, "COUNTA") || !kstrcmp(name, "PRODUCT");
    if (agg) {
        ws(e);
        if (*e->p != ')') for (;;) { agg_arg(e, &a); ws(e); if (*e->p == ',') { e->p++; continue; } break; }
        ws(e);
        if (*e->p != ')') return E_SYN;
        e->p++;
        if (e->skip) return v_num(0);
        if (a.err) return a.ev;
        if (!kstrcmp(name, "SUM")) return v_num(a.sum);
        if (!kstrcmp(name, "COUNT")) return v_num((int64_t)a.cnt * SH_S);
        if (!kstrcmp(name, "COUNTA")) return v_num((int64_t)a.cnta * SH_S);
        if (!kstrcmp(name, "PRODUCT")) return v_num(a.any ? a.prod : 0);
        if (!a.any) return !kstrcmp(name, "MIN") || !kstrcmp(name, "MAX") ? v_num(0) : E_DIV;
        if (!kstrcmp(name, "MIN")) return v_num(a.mn);
        if (!kstrcmp(name, "MAX")) return v_num(a.mx);
        int64_t r; if (!f_div(a.sum, (int64_t)a.cnt * SH_S, &r)) return E_NUM;
        return v_num(r);
    }
    if (!kstrcmp(name, "SUMIF") || !kstrcmp(name, "COUNTIF") || !kstrcmp(name, "VLOOKUP")) return range_func(e, name);
    /* scalar functions: up to 3 args */
    sval_t args[3]; int n = 0;
    bool is_if = !kstrcmp(name, "IF");
    ws(e);
    if (*e->p != ')') for (;;) {
        bool sk = e->skip;
        if (is_if && n >= 1 && !sk) {                    /* lazy branches */
            bool cond = is_true(&args[0]);
            e->skip = (n == 1) ? !cond : cond;
        }
        sval_t v = ex(e);
        e->skip = sk;
        if (n < 3) args[n++] = v; else if (!e->skip) return E_SYN;
        ws(e);
        if (*e->p == ',') { e->p++; continue; }
        break;
    }
    if (*e->p != ')') return E_SYN;
    e->p++;
    if (e->skip) return v_num(0);
    if (is_if) {
        if (n < 2) return E_SYN;
        if (args[0].t == SV_ERR) return args[0];
        bool c = is_true(&args[0]);
        if (c) return args[1];
        return n >= 3 ? args[2] : v_bool(false);
    }
    if (!kstrcmp(name, "IFERROR")) { if (n != 2) return E_SYN; return args[0].t == SV_ERR ? args[1] : args[0]; }
    for (int i = 0; i < n; i++) if (args[i].t == SV_ERR) return args[i];
    int64_t x = 0, y = 0;
    if (!kstrcmp(name, "LEFT") || !kstrcmp(name, "RIGHT") || !kstrcmp(name, "MID")) {
        bool mid = name[0] == 'M';
        if (n < (mid ? 3 : 1) || n > 3) return E_SYN;
        char t[40]; sheet_fmt(&args[0], t, sizeof t); int len = (int)kstrlen(t);
        int64_t p1 = 0, p2 = 0;
        if (n >= 2 && !as_num(&args[1], &p1)) return E_VAL;
        if (n >= 3 && !as_num(&args[2], &p2)) return E_VAL;
        int a, k;
        if (mid) { a = (int)(p1 / SH_S) - 1; k = (int)(p2 / SH_S); }
        else { k = n >= 2 ? (int)(p1 / SH_S) : 1; a = name[0] == 'L' ? 0 : len - k; }
        if (a < 0) a = 0;
        if (k < 0) k = 0;
        if (a > len) a = len;
        if (a + k > len) k = len - a;
        return v_text(t + a, k);
    }
    if (!kstrcmp(name, "NOT")) { if (n != 1) return E_SYN; return v_bool(!is_true(&args[0])); }
    if (!kstrcmp(name, "AND") || !kstrcmp(name, "OR")) {
        if (n < 1) return E_SYN;
        bool all = true, any = false;
        for (int i = 0; i < n; i++) { bool t = is_true(&args[i]); all = all && t; any = any || t; }
        return v_bool(name[0] == 'A' ? all : any);
    }
    if (!kstrcmp(name, "LEN")) { if (n != 1) return E_SYN; char t[40]; sheet_fmt(&args[0], t, sizeof t); return v_num((int64_t)kstrlen(t) * SH_S); }
    if (!kstrcmp(name, "UPPER")) { if (n != 1) return E_SYN; char t[40]; sheet_fmt(&args[0], t, sizeof t); for (char *q = t; *q; q++) *q = up(*q); return v_text(t, (int)kstrlen(t)); }
    if (n < 1 || !as_num(&args[0], &x)) return E_VAL;
    if (n >= 2 && !as_num(&args[1], &y)) return E_VAL;
    if (!kstrcmp(name, "ABS")) return v_num(x < 0 ? -x : x);
    if (!kstrcmp(name, "INT")) { int64_t q = x / SH_S; if (x < 0 && x % SH_S) q--; return v_num(q * SH_S); }
    if (!kstrcmp(name, "ROUND")) return round_to(x, n >= 2 ? (int)(y / SH_S) : 0);
    if (!kstrcmp(name, "SQRT")) {
        if (x < 0) return E_NUM;
        int64_t t; if (!__builtin_mul_overflow(x, SH_S, &t)) return v_num(isqrt64((uint64_t)t));
        return v_num(isqrt64((uint64_t)x) * 1000);
    }
    if (!kstrcmp(name, "MOD")) {
        if (n != 2) return E_SYN;
        if (y == 0) return E_DIV;
        int64_t r = x % y; if (r != 0 && ((r < 0) != (y < 0))) r += y;
        return v_num(r);
    }
    if (!kstrcmp(name, "POWER")) {
        if (n != 2) return E_SYN;
        if (y % SH_S) return E_NUM;
        int64_t k = y / SH_S, base = x, res = SH_S; bool neg = k < 0; if (neg) k = -k;
        if (k > 64) return E_NUM;
        while (k) { if (k & 1) { if (!f_mul(res, base, &res)) return E_NUM; } k >>= 1; if (k && !f_mul(base, base, &base)) return E_NUM; }
        if (neg) { if (res == 0) return E_DIV; if (!f_div(SH_S, res, &res)) return E_NUM; }
        return v_num(res);
    }
    return E_NAME;
}

static sval_t prim(ev_t *e) {
    ws(e);
    char c = *e->p;
    if (c == '(') { e->p++; sval_t v = ex(e); ws(e); if (*e->p != ')') return E_SYN; e->p++; return v; }
    if (c == '"') {
        const char *s = ++e->p; while (*e->p && *e->p != '"') e->p++;
        if (*e->p != '"') return E_SYN;
        sval_t v = v_text(s, (int)(e->p - s)); e->p++; return v;
    }
    if (isdig(c) || c == '.') {
        char t[40]; int n = 0; while ((isdig(*e->p) || *e->p == '.') && n < 38) t[n++] = *e->p++;
        t[n] = 0; int64_t v;
        if (!sheet_parse_num(t, &v)) return n >= 38 || (isdig(t[0]) && kstrlen(t) > 13) ? E_NUM : E_SYN;
        return v_num(v);
    }
    if (c == '$' || isalp(c)) {
        const char *q = e->p; int cc, rr;
        if (ref_at(&q, &cc, &rr)) {
            if (*q != '(') {
                rng_t g; if (try_range(e, &g)) {
                    if (e->skip) return v_num(0);
                    if (g.c1 != g.c2 || g.r1 != g.r2) return E_VAL;
                    return cell_eval(e->sh, g.c1, g.r1, e->depth + 1);
                }
            }
        }
        char name[16]; int n = 0;
        while (isalp(*e->p) && n < 15) name[n++] = up(*e->p++);
        name[n] = 0;
        ws(e);
        if (*e->p == '(') { e->p++; return func(e, name); }
        if (!kstrcmp(name, "TRUE")) return v_bool(true);
        if (!kstrcmp(name, "FALSE")) return v_bool(false);
        return E_NAME;
    }
    return E_SYN;
}
static sval_t unary(ev_t *e) {
    ws(e);
    if (*e->p == '-' || *e->p == '+') {
        bool neg = *e->p == '-'; e->p++;
        sval_t v = unary(e);
        if (v.t == SV_ERR || e->skip) return v;
        int64_t n; if (!as_num(&v, &n)) return E_VAL;
        return v_num(neg ? -n : n);
    }
    sval_t b = prim(e);
    ws(e);
    while (*e->p == '^') {
        e->p++;
        sval_t x = unary(e);
        if (b.t == SV_ERR) continue;
        if (x.t == SV_ERR) { b = x; continue; }
        if (e->skip) continue;
        int64_t bn, xn; if (!as_num(&b, &bn) || !as_num(&x, &xn)) { b = E_VAL; continue; }
        if (xn % SH_S || xn < 0 || xn / SH_S > 64) { b = E_NUM; continue; }
        int64_t k = xn / SH_S, res = SH_S, base = bn;
        while (k) { if (k & 1) { if (!f_mul(res, base, &res)) { res = 0; b = E_NUM; break; } } k >>= 1; if (k && !f_mul(base, base, &base)) { b = E_NUM; break; } }
        if (b.t != SV_ERR) b = v_num(res);
        ws(e);
    }
    return b;
}
static sval_t term(ev_t *e) {
    sval_t l = unary(e);
    for (;;) {
        ws(e);
        char op = *e->p;
        if (op != '*' && op != '/' && op != '%') return l;
        e->p++;
        sval_t r = unary(e);
        if (l.t == SV_ERR) continue;
        if (r.t == SV_ERR) { l = r; continue; }
        if (e->skip) continue;
        int64_t a, b, o;
        if (!as_num(&l, &a) || !as_num(&r, &b)) { l = E_VAL; continue; }
        if (op == '*') l = f_mul(a, b, &o) ? v_num(o) : E_NUM;
        else if (op == '/') l = b == 0 ? E_DIV : (f_div(a, b, &o) ? v_num(o) : E_NUM);
        else { if (b == 0) l = E_DIV; else { int64_t q = a % b; if (q && ((q < 0) != (b < 0))) q += b; l = v_num(q); } }
    }
}
static sval_t sum_(ev_t *e) {
    sval_t l = term(e);
    for (;;) {
        ws(e);
        char op = *e->p;
        if (op != '+' && op != '-') return l;
        e->p++;
        sval_t r = term(e);
        if (l.t == SV_ERR) continue;
        if (r.t == SV_ERR) { l = r; continue; }
        if (e->skip) continue;
        int64_t a, b, o;
        if (!as_num(&l, &a) || !as_num(&r, &b)) { l = E_VAL; continue; }
        if (op == '+' ? __builtin_add_overflow(a, b, &o) : __builtin_sub_overflow(a, b, &o)) l = E_NUM; else l = v_num(o);
    }
}
static sval_t cat(ev_t *e) {
    sval_t l = sum_(e);
    for (;;) {
        ws(e);
        if (*e->p != '&') return l;
        e->p++;
        sval_t r = sum_(e);
        if (l.t == SV_ERR) continue;
        if (r.t == SV_ERR) { l = r; continue; }
        if (e->skip) continue;
        char a[40], b[40], t[80]; sheet_fmt(&l, a, sizeof a); sheet_fmt(&r, b, sizeof b);
        ksnprintf(t, sizeof t, "%s%s", a, b); l = v_text(t, (int)kstrlen(t));
    }
}
static sval_t ex(ev_t *e) {
    sval_t l = cat(e);
    ws(e);
    char c = *e->p;
    if (c != '=' && c != '<' && c != '>') return l;
    int op;                                                   /* 0 =, 1 <>, 2 <, 3 <=, 4 >, 5 >= */
    if (c == '=') { e->p++; op = 0; }
    else if (c == '<') { e->p++; if (*e->p == '>') { e->p++; op = 1; } else if (*e->p == '=') { e->p++; op = 3; } else op = 2; }
    else { e->p++; if (*e->p == '=') { e->p++; op = 5; } else op = 4; }
    sval_t r = cat(e);
    if (l.t == SV_ERR) return l;
    if (r.t == SV_ERR) return r;
    if (e->skip) return v_num(0);
    int cmp;
    int64_t a = 0, b = 0;
    if ((l.t == SV_TEXT || r.t == SV_TEXT) && !(as_num(&l, &a) && as_num(&r, &b))) {
        char x[40], y[40]; sheet_fmt(&l, x, sizeof x); sheet_fmt(&r, y, sizeof y);
        for (char *q = x; *q; q++) *q = up(*q);
        for (char *q = y; *q; q++) *q = up(*q);
        cmp = kstrcmp(x, y);
    } else { as_num(&l, &a); as_num(&r, &b); cmp = a < b ? -1 : a > b ? 1 : 0; }
    bool res = op == 0 ? cmp == 0 : op == 1 ? cmp != 0 : op == 2 ? cmp < 0 : op == 3 ? cmp <= 0 : op == 4 ? cmp > 0 : cmp >= 0;
    return v_bool(res);
}

/* Evaluation is NOT recursive (the kernel stack is small): sheet_recalc() orders the cells so that every precedent is already
 * evaluated; a formula cell that is still stale when somebody reads it is part of a cycle. */
static sval_t cell_eval(sheet_t *sh, int c, int r, int depth) {
    (void)depth;
    if (c < 0 || c >= SH_COLS || r < 0 || r >= SH_ROWS) return E_REF;
    scell_t *ce = &sh->c[r * SH_COLS + c];
    if (ce->kind == 0) return v_empty();
    if (ce->kind != 3) return ce->v;
    if (ce->gen == sh->gen) return ce->v;
    return v_err("#CYCLE!");
}
static void eval_formula(sheet_t *sh, int c, int r) {
    scell_t *ce = &sh->c[r * SH_COLS + c];
    ev_t e = { .sh = sh, .p = ce->txt + 1, .skip = false, .depth = 0 };
    sval_t v = ex(&e);
    ws(&e);
    if (*e.p && v.t != SV_ERR) v = E_SYN;
    if (v.t == SV_EMPTY) v = v_num(0);
    ce->v = v; ce->gen = sh->gen;
}

/* precedents of a formula: walks the text, yielding every cell index of every reference / range */
typedef struct { const char *p; int c1, r1, c2, r2, c, r; bool in; } dit_t;
static int dep_next(const char *txt, dit_t *it) {
    for (;;) {
        if (it->in) {
            if (it->r > it->r2) it->in = false;
            else {
                int c = it->c, r = it->r;
                if (++it->c > it->c2) { it->c = it->c1; it->r++; }
                return r * SH_COLS + c;
            }
        }
        if (!it->p) it->p = txt + 1;
        char ch = *it->p;
        if (!ch) return -1;
        if (ch == '"') { it->p++; while (*it->p && *it->p != '"') it->p++; if (*it->p) it->p++; continue; }
        bool start = it->p == txt + 1 || !(isalp(it->p[-1]) || isdig(it->p[-1]));
        if (start && (isalp(ch) || ch == '$')) {
            const char *q = it->p; int c, r;
            if (ref_at(&q, &c, &r) && *q != '(') {
                int c2 = c, r2 = r;
                if (*q == ':') { const char *q2 = q + 1; int cc, rr; if (ref_at(&q2, &cc, &rr)) { c2 = cc; r2 = rr; q = q2; } }
                it->p = q;
                if (c > c2) { int t = c; c = c2; c2 = t; }
                if (r > r2) { int t = r; r = r2; r2 = t; }
                if (c < 0) c = 0;
                if (r < 0) r = 0;
                if (c2 >= SH_COLS) c2 = SH_COLS - 1;
                if (r2 >= SH_ROWS) r2 = SH_ROWS - 1;
                if (c <= c2 && r <= r2) { it->c1 = it->c = c; it->c2 = c2; it->r1 = it->r = r; it->r2 = r2; it->in = true; }
                continue;
            }
            while (isalp(*it->p) || isdig(*it->p) || *it->p == '$') it->p++;
            continue;
        }
        it->p++;
    }
}

/* ---------------- sheet ---------------- */
sheet_t *sheet_new(void) {
    sheet_t *s = kzalloc(sizeof *s);
    if (!s) return NULL;
    s->c = kzalloc(sizeof(scell_t) * SH_COLS * SH_ROWS);
    if (!s->c) { kfree(s); return NULL; }
    s->gen = 1;
    return s;
}
void sheet_clear(sheet_t *s) {
    for (int i = 0; i < SH_COLS * SH_ROWS; i++) { kfree(s->c[i].txt); memset(&s->c[i], 0, sizeof s->c[i]); }
    s->used_cols = s->used_rows = 0; s->gen++; s->modified = false; s->chart_type = 0; s->ncf = 0;
    memset(s->colw, 0, sizeof s->colw);
}
void sheet_cf_add(sheet_t *s, const scf_t *r) {
    if (s->ncf == SH_NCF) { for (int i = 1; i < SH_NCF; i++) s->cf[i - 1] = s->cf[i]; s->ncf--; }
    s->cf[s->ncf++] = *r;
}
void sheet_cf_clear(sheet_t *s) { s->ncf = 0; }
static bool ci_eq_(const char *a, const char *b, bool sub) {
    int al = (int)kstrlen(a), bl = (int)kstrlen(b);
    if (!sub && al != bl) return false;
    for (int i = 0; i + bl <= al; i++) {
        int k = 0;
        while (k < bl) { char x = a[i + k], y = b[k]; if (x >= 'A' && x <= 'Z') x = (char)(x + 32); if (y >= 'A' && y <= 'Z') y = (char)(y + 32); if (x != y) break; k++; }
        if (k == bl) return true;
        if (!sub) break;
    }
    return false;
}
static uint32_t mix_(uint32_t a, uint32_t b, int t) {           /* t 0..1000 */
    uint32_t o = 0;
    for (int sh = 0; sh < 24; sh += 8) { int x = (int)((a >> sh) & 255), y = (int)((b >> sh) & 255); o |= (uint32_t)(x + (y - x) * t / 1000) << sh; }
    return o;
}
bool sheet_cf_style(const sheet_t *s, int col, int row, uint32_t *rgb) {
    for (int i = s->ncf - 1; i >= 0; i--) {
        const scf_t *r = &s->cf[i];
        if (col < r->c1 || col > r->c2 || row < r->r1 || row > r->r2) continue;
        const sval_t *v = sheet_val(s, col, row);
        bool hit = false;
        switch (r->op) {
        case CF_GT: hit = v->t == SV_NUM && v->n > r->a; break;
        case CF_LT: hit = v->t == SV_NUM && v->n < r->a; break;
        case CF_EQ: hit = r->s[0] ? (v->t != SV_EMPTY && ci_eq_(sheet_text(s, col, row), r->s, false)) : (v->t == SV_NUM && v->n == r->a); break;
        case CF_HAS: hit = v->t != SV_EMPTY && r->s[0] && ci_eq_(sheet_text(s, col, row), r->s, true); break;
        case CF_BLANK: hit = v->t == SV_EMPTY; break;
        case CF_SCALE:
            if (v->t != SV_NUM) break;
            { int64_t span = r->b - r->a; int t = 500;
              if (span > 0) { int64_t q = span / 1000 + 1; int64_t d = (v->n - r->a) / q; t = d < 0 ? 0 : d > 1000 ? 1000 : (int)d; }
              *rgb = t < 500 ? mix_(0x00F8696B, 0x00FFEB84, t * 2) : mix_(0x00FFEB84, 0x0063BE7B, (t - 500) * 2);
              return true; }
        }
        if (hit) { *rgb = SF_FILL_RGB[r->fill & 7]; return true; }
    }
    return false;
}
void sheet_free(sheet_t *s) { if (!s) return; sheet_clear(s); kfree(s->c); kfree(s); }

typedef struct { int idx; dit_t it; } frame_t;
void sheet_recalc(sheet_t *s) {
    s->gen++;
    int total = SH_COLS * SH_ROWS;
    frame_t *stk = kmalloc(sizeof(frame_t) * (size_t)total);
    uint8_t *state = stk ? kzalloc((size_t)total) : NULL;      /* 1 = on the DFS stack, 2 = done */
    for (int r = 0; r < s->used_rows; r++) for (int c = 0; c < s->used_cols; c++) {
        int root = r * SH_COLS + c;
        if (s->c[root].kind != 3 || s->c[root].gen == s->gen) continue;
        if (!stk || !state) { eval_formula(s, c, r); continue; }          /* out of memory: plain pass (cycles undetected) */
        if (state[root]) continue;
        int sp = 0;
        stk[sp].idx = root; memset(&stk[sp].it, 0, sizeof stk[sp].it); sp++; state[root] = 1;
        while (sp) {
            frame_t *f = &stk[sp - 1];
            int d = dep_next(s->c[f->idx].txt, &f->it);
            if (d >= 0) {
                if (s->c[d].kind == 3 && !state[d]) { state[d] = 1; stk[sp].idx = d; memset(&stk[sp].it, 0, sizeof stk[sp].it); sp++; }
                continue;
            }
            eval_formula(s, f->idx % SH_COLS, f->idx / SH_COLS);
            state[f->idx] = 2;
            sp--;
        }
    }
    kfree(stk); kfree(state);
}
static void set_raw(sheet_t *s, int col, int row, const char *text);
bool sheet_put(sheet_t *s, int col, int row, const char *text) {
    if (col < 0 || col >= SH_COLS || row < 0 || row >= SH_ROWS) return false;
    set_raw(s, col, row, text);
    s->modified = true;
    return true;
}
static void set_raw(sheet_t *s, int col, int row, const char *text) {
    scell_t *ce = &s->c[row * SH_COLS + col];
    kfree(ce->txt); ce->txt = NULL;
    memset(&ce->v, 0, sizeof ce->v); ce->kind = 0; ce->gen = 0;
    size_t n = kstrlen(text);
    if (!n) return;
    ce->txt = kmalloc(n + 1);
    if (!ce->txt) return;
    memcpy(ce->txt, text, n + 1);
    int64_t num;
    if (text[0] == '=' && n > 1) ce->kind = 3;
    else if (sheet_parse_num(text, &num)) { ce->kind = 1; ce->v = v_num(num); }
    else { ce->kind = 2; ce->v = (text[0] == '\'') ? v_text(text + 1, (int)n - 1) : v_text(text, (int)n); }
    if (col + 1 > s->used_cols) s->used_cols = col + 1;
    if (row + 1 > s->used_rows) s->used_rows = row + 1;
}
bool sheet_set(sheet_t *s, int col, int row, const char *text) {
    if (col < 0 || col >= SH_COLS || row < 0 || row >= SH_ROWS) return false;
    set_raw(s, col, row, text);
    s->modified = true;
    sheet_recalc(s);
    return true;
}
const char *sheet_text(const sheet_t *s, int col, int row) {
    if (col < 0 || col >= SH_COLS || row < 0 || row >= SH_ROWS) return "";
    const scell_t *ce = &s->c[row * SH_COLS + col];
    return ce->txt ? ce->txt : "";
}
const sval_t *sheet_val(const sheet_t *s, int col, int row) {
    static const sval_t empty = { 0 };
    if (col < 0 || col >= SH_COLS || row < 0 || row >= SH_ROWS) return &empty;
    const scell_t *ce = &s->c[row * SH_COLS + col];
    if (ce->kind == 0) return &empty;
    return &ce->v;
}

void sheet_shift(const char *src, int dc, int dr, char *out, int max) {
    int o = 0; bool instr = false;
    const char *p = src;
    while (*p && o < max - 12) {
        if (*p == '"') instr = !instr;
        if (!instr && (isalp(*p) || *p == '$') && (p == src || !(isalp(p[-1]) || isdig(p[-1])))) {
            const char *q = p; bool ac = false, ar = false; int c, r;
            if (*q == '$') ac = true;
            const char *t = q; 
            if (ref_at(&t, &c, &r) && *t != '(') {
                const char *u = q; if (*u == '$') u++; u++;               /* past the column letter */
                if (*u == '$') ar = true;
                int nc = ac ? c : c + dc, nr = ar ? r : r + dr;
                if (nc < 0 || nc >= SH_COLS || nr < 0 || nr >= SH_ROWS) o += ksnprintf(out + o, (size_t)(max - o), "#REF!");
                else o += ksnprintf(out + o, (size_t)(max - o), "%s%c%s%d", ac ? "$" : "", 'A' + nc, ar ? "$" : "", nr + 1);
                p = t; continue;
            }
        }
        out[o++] = *p++;
    }
    out[o] = 0;
}

/* ---------------- files ---------------- */
typedef struct { char *p; int n, cap; bool bad; } sbuf_t;
static void sb_add(sbuf_t *b, const char *s, int n) {
    if (b->bad) return;
    if (b->n + n + 1 > b->cap) {
        int nc = b->cap ? b->cap * 2 : 4096; while (nc < b->n + n + 1) nc *= 2;
        char *np = kmalloc((size_t)nc); if (!np) { b->bad = true; return; }
        if (b->n) memcpy(np, b->p, (size_t)b->n);
        kfree(b->p); b->p = np; b->cap = nc;
    }
    memcpy(b->p + b->n, s, (size_t)n); b->n += n; b->p[b->n] = 0;
}
int sheet_save_native(const sheet_t *s, uint8_t **out) {
    sbuf_t b = { 0 };
    sb_add(&b, "FSH1\n", 5);
    if (s->chart_type) { char h[64]; int l = ksnprintf(h, sizeof h, "@CHART\t%d\t%d,%d,%d,%d\n", s->chart_type, s->chart_rng[0], s->chart_rng[1], s->chart_rng[2], s->chart_rng[3]); sb_add(&b, h, l); }
    for (int i = 0; i < s->ncf; i++) {
        const scf_t *r = &s->cf[i]; char h[120];
        int l = ksnprintf(h, sizeof h, "@CF\t%d\t%d,%d,%d,%d\t%d\t%ld\t%ld\t", r->op, r->c1, r->r1, r->c2, r->r2, r->fill, (long)r->a, (long)r->b);
        sb_add(&b, h, l); sb_add(&b, r->s, (int)kstrlen(r->s)); sb_add(&b, "\n", 1);
    }
    for (int r = 0; r < s->used_rows; r++) for (int c = 0; c < s->used_cols; c++) {
        const char *t = sheet_text(s, c, r);
        if (!*t) continue;
        char h[16]; int l = sheet_cellname(c, r, h, sizeof h);
        sb_add(&b, h, l); sb_add(&b, "\t", 1); sb_add(&b, t, (int)kstrlen(t)); sb_add(&b, "\n", 1);
    }
    for (int r = 0; r < s->used_rows; r++) for (int c = 0; c < s->used_cols; c++) {
        uint16_t f = s->c[r * SH_COLS + c].fmt;
        if (!f) continue;
        char h[40]; int l = ksnprintf(h, sizeof h, "@F\t%c%d\t%d\n", 'A' + c, r + 1, f); sb_add(&b, h, l);
    }
    for (int c = 0; c < SH_COLS; c++) if (s->colw[c]) { char h[32]; int l = ksnprintf(h, sizeof h, "@W\t%c\t%d\n", 'A' + c, s->colw[c]); sb_add(&b, h, l); }
    if (b.bad) { kfree(b.p); return -1; }
    *out = (uint8_t *)b.p; return b.n;
}
bool sheet_load_native(sheet_t *s, const uint8_t *buf, int n) {
    if (n < 5 || memcmp(buf, "FSH1\n", 5)) return false;
    sheet_clear(s);
    int i = 5;
    while (i < n) {
        int e = i; while (e < n && buf[e] != '\n') e++;
        int t = i; while (t < e && buf[t] != '\t') t++;
        if (e - i > 7 && !memcmp(buf + i, "@CHART\t", 7)) {
            int v[5], k = 0, cur = 0; bool in = false;
            for (int p = i + 7; p <= e && k < 5; p++) {
                if (p < e && buf[p] >= '0' && buf[p] <= '9') { cur = cur * 10 + (buf[p] - '0'); in = true; }
                else { if (in) v[k++] = cur; cur = 0; in = false; }
            }
            if (k == 5 && v[0] >= 1 && v[0] <= 3 && v[1] < SH_COLS && v[3] < SH_COLS && v[2] < SH_ROWS && v[4] < SH_ROWS) { s->chart_type = v[0]; for (int q = 0; q < 4; q++) s->chart_rng[q] = v[q + 1]; }
        } else if (e - i > 4 && !memcmp(buf + i, "@CF\t", 4)) {
            int64_t f[8]; int nf = 0, p = i + 4;                     /* op, c1,r1,c2,r2, fill, a, b  then the text after the last tab */
            while (nf < 8 && p < e) {
                int64_t sg = 1, v = 0; bool dig = false;
                if (buf[p] == '-') { sg = -1; p++; }
                while (p < e && buf[p] >= '0' && buf[p] <= '9') { v = v * 10 + (buf[p++] - '0'); dig = true; }
                if (!dig) break;
                f[nf++] = sg * v;
                if (p < e && (buf[p] == '\t' || buf[p] == ',')) p++; else break;
            }
            if (nf == 8 && f[0] >= 1 && f[0] <= 6 && f[1] >= 0 && f[2] >= 0 && f[3] >= 0 && f[4] >= 0 && f[1] < SH_COLS && f[3] < SH_COLS && f[2] < SH_ROWS && f[4] < SH_ROWS) {
                scf_t rr; memset(&rr, 0, sizeof rr);
                rr.op = (uint8_t)f[0]; rr.c1 = (uint16_t)f[1]; rr.r1 = (uint16_t)f[2]; rr.c2 = (uint16_t)f[3]; rr.r2 = (uint16_t)f[4];
                rr.fill = (uint8_t)(f[5] & 7); rr.a = f[6]; rr.b = f[7];
                if (p < e) { int l = e - p; if (l > 23) l = 23; memcpy(rr.s, buf + p, (size_t)l); }
                sheet_cf_add(s, &rr);
            }
        } else if (e - i > 3 && buf[i] == '@' && (buf[i + 1] == 'F' || buf[i + 1] == 'W') && buf[i + 2] == '\t') {
            char name[16]; int l = 0; int p = i + 3;
            while (p < e && buf[p] != '\t' && l < 15) name[l++] = (char)buf[p++];
            name[l] = 0;
            int val = 0; if (p < e) p++;
            while (p < e && buf[p] >= '0' && buf[p] <= '9') val = val * 10 + (buf[p++] - '0');
            if (buf[i + 1] == 'F') { int c, r; if (sheet_parse_ref(name, &c, &r) && val >= 0 && val < 65536) sheet_setfmt(s, c, r, (uint16_t)val); }
            else if (name[0] >= 'A' && name[0] <= 'Z' && !name[1] && val >= 20 && val <= 600) s->colw[name[0] - 'A'] = (uint16_t)val;
        } else if (t < e) {
            char name[16]; int l = t - i; if (l > 15) l = 15; memcpy(name, buf + i, (size_t)l); name[l] = 0;
            int c, r;
            if (sheet_parse_ref(name, &c, &r)) { char *tx = kmalloc((size_t)(e - t)); if (tx) { memcpy(tx, buf + t + 1, (size_t)(e - t - 1)); tx[e - t - 1] = 0; set_raw(s, c, r, tx); kfree(tx); } }
        }
        i = e + 1;
    }
    sheet_recalc(s); s->modified = false;
    return true;
}
int sheet_export_csv(const sheet_t *s, uint8_t **out) {
    sbuf_t b = { 0 };
    for (int r = 0; r < s->used_rows; r++) {
        for (int c = 0; c < s->used_cols; c++) {
            char t[256]; display_ex(s, c, r, t, sizeof t, false);
            bool q = false; for (char *p = t; *p; p++) if (*p == ',' || *p == '"' || *p == '\n') q = true;
            if (c) sb_add(&b, ",", 1);
            if (q) { sb_add(&b, "\"", 1); for (char *p = t; *p; p++) { if (*p == '"') sb_add(&b, "\"\"", 2); else sb_add(&b, p, 1); } sb_add(&b, "\"", 1); }
            else sb_add(&b, t, (int)kstrlen(t));
        }
        sb_add(&b, "\n", 1);
    }
    if (b.bad) { kfree(b.p); return -1; }
    if (!b.p) { b.p = kmalloc(1); if (!b.p) return -1; b.p[0] = 0; }
    *out = (uint8_t *)b.p; return b.n;
}
bool sheet_import_csv(sheet_t *s, const uint8_t *buf, int n) {
    sheet_clear(s);
    int r = 0, c = 0, i = 0;
    char f[200];
    while (i < n && r < SH_ROWS) {
        int fl = 0; bool q = false;
        if (buf[i] == '"') { q = true; i++; }
        for (; i < n; i++) {
            char ch = (char)buf[i];
            if (q) { if (ch == '"') { if (i + 1 < n && buf[i + 1] == '"') { if (fl < 199) f[fl++] = '"'; i++; } else { q = false; } } else if (fl < 199) f[fl++] = ch; }
            else if (ch == ',' || ch == '\n' || ch == '\r') break;
            else if (fl < 199) f[fl++] = ch;
        }
        f[fl] = 0;
        if (c < SH_COLS && fl) set_raw(s, c, r, f);
        char term = i < n ? (char)buf[i] : '\n';
        if (i < n) i++;
        if (term == ',') c++;
        else { if (term == '\r' && i < n && buf[i] == '\n') i++; r++; c = 0; }
    }
    sheet_recalc(s); s->modified = false;
    return true;
}

/* ---------------- sort ---------------- */
typedef struct { int src; uint8_t t; int64_t n; const char *s; } skey_t;
static int lower_c(int c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }
static int skey_cmp(const skey_t *a, const skey_t *b, bool desc) {         /* <0: a first. Empty cells always last; numbers before text */
    if ((a->t == SV_EMPTY) != (b->t == SV_EMPTY)) return a->t == SV_EMPTY ? 1 : -1;
    if (a->t == SV_EMPTY) return 0;
    int ra = a->t == SV_NUM || a->t == SV_BOOL ? 0 : 1, rb = b->t == SV_NUM || b->t == SV_BOOL ? 0 : 1, r;
    if (ra != rb) r = ra - rb;
    else if (ra == 0) r = a->n < b->n ? -1 : a->n > b->n ? 1 : 0;
    else { const char *p = a->s, *q = b->s; while (*p && lower_c((unsigned char)*p) == lower_c((unsigned char)*q)) { p++; q++; } r = lower_c((unsigned char)*p) - lower_c((unsigned char)*q); }
    return desc ? -r : r;
}
bool sheet_sort(sheet_t *s, int c1, int r1, int c2, int r2, int key, bool desc) {
    if (c1 < 0 || r1 < 0 || c2 >= SH_COLS || r2 >= SH_ROWS || c1 > c2 || r1 >= r2 || key < c1 || key > c2) return false;
    int n = r2 - r1 + 1, nc = c2 - c1 + 1;
    skey_t *k = kmalloc(sizeof(skey_t) * (size_t)n);
    char **tx = kzalloc(sizeof(char *) * (size_t)n * (size_t)nc);
    uint16_t *fm = kmalloc(sizeof(uint16_t) * (size_t)n * (size_t)nc);
    bool ok = k && tx && fm;
    for (int i = 0; ok && i < n; i++) {
        const sval_t *v = sheet_val(s, key, r1 + i);
        k[i].src = i; k[i].t = v->t; k[i].n = v->n; k[i].s = v->s;
        for (int c = 0; c < nc; c++) {
            const char *raw = sheet_text(s, c1 + c, r1 + i);
            if (raw[0]) { size_t l = kstrlen(raw) + 1; char *d = kmalloc(l); if (!d) { ok = false; break; } memcpy(d, raw, l); tx[i * nc + c] = d; }
            fm[i * nc + c] = sheet_getfmt(s, c1 + c, r1 + i);
        }
    }
    if (ok) {
        skey_t *tmp = kmalloc(sizeof(skey_t) * (size_t)n);                    /* stable merge sort (bottom-up) */
        if (!tmp) ok = false;
        else {
            for (int w = 1; w < n; w *= 2) {
                for (int lo = 0; lo < n; lo += 2 * w) {
                    int mid = lo + w < n ? lo + w : n, hi = lo + 2 * w < n ? lo + 2 * w : n, a = lo, b = mid, o = lo;
                    while (a < mid && b < hi) tmp[o++] = skey_cmp(&k[b], &k[a], desc) < 0 ? k[b++] : k[a++];
                    while (a < mid) tmp[o++] = k[a++];
                    while (b < hi) tmp[o++] = k[b++];
                }
                skey_t *sw = k; k = tmp; tmp = sw;
            }
            kfree(tmp);
        }
    }
    if (ok) {
        char buf[320];
        for (int i = 0; i < n; i++) {
            int sr = k[i].src;
            for (int c = 0; c < nc; c++) {
                const char *raw = tx[sr * nc + c];
                if (raw && raw[0] == '=') { sheet_shift(raw, 0, i - sr, buf, sizeof buf); sheet_put(s, c1 + c, r1 + i, buf); }
                else sheet_put(s, c1 + c, r1 + i, raw ? raw : "");
                sheet_setfmt(s, c1 + c, r1 + i, fm[sr * nc + c]);
            }
        }
        sheet_recalc(s);
        s->modified = true;
    }
    if (tx) for (int i = 0; i < n * nc; i++) kfree(tx[i]);
    kfree(tx); kfree(fm); kfree(k);
    return ok;
}
