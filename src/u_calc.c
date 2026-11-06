#include "kernel.h"

#define EXPR_MAX 128
#define HIST_MAX 128
#define SCALE    1000000LL

typedef enum {
    MODE_SCI = 0,
    MODE_PROG = 1
} calc_mode_t;

typedef enum {
    RADIX_HEX = 16,
    RADIX_DEC = 10,
    RADIX_OCT = 8,
    RADIX_BIN = 2
} prog_radix_t;

typedef struct {
    int64_t val;
    bool err;
} dec_t;

typedef struct {
    calc_mode_t  mode;
    prog_radix_t radix;

    char expr[EXPR_MAX];
    char history[HIST_MAX];
    char result[64];

    dec_t    sci_mem;
    uint64_t prog_val;
    bool     has_result;
    bool     has_error;

    int      pressed_btn;
    uint64_t press_tick;
} calc_t;

/* ---- Fixed-Point Decimal Arithmetic (No Floats) ---- */

static inline dec_t dec_from_int(int64_t n) {
    dec_t d;
    d.val = n * SCALE;
    d.err = false;
    return d;
}

static dec_t dec_add(dec_t a, dec_t b) {
    dec_t r;
    if (a.err || b.err) { r.val = 0; r.err = true; return r; }
    r.val = a.val + b.val;
    r.err = false;
    return r;
}

static dec_t dec_sub(dec_t a, dec_t b) {
    dec_t r;
    if (a.err || b.err) { r.val = 0; r.err = true; return r; }
    r.val = a.val - b.val;
    r.err = false;
    return r;
}

static dec_t dec_mul(dec_t a, dec_t b) {
    dec_t r;
    if (a.err || b.err) { r.val = 0; r.err = true; return r; }
    int64_t hi_a = a.val / SCALE, lo_a = a.val % SCALE;
    int64_t hi_b = b.val / SCALE, lo_b = b.val % SCALE;
    r.val = (hi_a * hi_b) * SCALE + (hi_a * lo_b) + (lo_a * hi_b) + (lo_a * lo_b) / SCALE;
    r.err = false;
    return r;
}

static dec_t dec_div(dec_t a, dec_t b) {
    dec_t r;
    if (a.err || b.err || b.val == 0) {
        r.val = 0;
        r.err = true;
        return r;
    }
    int64_t hi_a = a.val / b.val;
    int64_t rem  = a.val % b.val;
    r.val = hi_a * SCALE + (rem * SCALE) / b.val;
    r.err = false;
    return r;
}

static dec_t dec_mod(dec_t a, dec_t b) {
    dec_t r;
    if (a.err || b.err || b.val == 0) {
        r.val = 0;
        r.err = true;
        return r;
    }
    r.val = a.val % b.val;
    r.err = false;
    return r;
}

static int64_t isqrt64(int64_t n) {
    if (n <= 0) return 0;
    int64_t x0 = n / 2;
    if (x0 == 0) return 1;
    int64_t x1 = (x0 + n / x0) / 2;
    while (x1 < x0) {
        x0 = x1;
        x1 = (x0 + n / x0) / 2;
    }
    return x0;
}

static int64_t dec_sqrt(int64_t v) {
    if (v <= 0) return 0;
    if (v < 9000000000000LL) {
        return isqrt64(v * SCALE);
    } else {
        return isqrt64(v) * 1000LL;
    }
}

static dec_t dec_pow(dec_t a, dec_t b) {
    dec_t r;
    if (a.err || b.err) { r.val = 0; r.err = true; return r; }
    int64_t exp = b.val / SCALE;
    if (exp < 0 || exp > 24) {
        r.val = 0;
        r.err = true;
        return r;
    }
    r = dec_from_int(1);
    dec_t base = a;
    while (exp > 0) {
        if (exp & 1) r = dec_mul(r, base);
        base = dec_mul(base, base);
        exp >>= 1;
    }
    return r;
}

static void format_decimal(char *buf, size_t sz, int64_t val, bool err) {
    if (err) {
        kstrcpy_n(buf, "Error", sz);
        return;
    }
    bool neg = false;
    if (val < 0) {
        neg = true;
        val = -val;
    }
    int64_t whole = val / SCALE;
    int64_t frac  = val % SCALE;

    if (frac == 0) {
        if (neg) ksnprintf(buf, sz, "-%ld", whole);
        else     ksnprintf(buf, sz, "%ld", whole);
    } else {
        char fstr[8];
        ksnprintf(fstr, sizeof fstr, "%06ld", frac);
        int flen = (int)kstrlen(fstr);
        while (flen > 0 && fstr[flen - 1] == '0') {
            fstr[--flen] = '\0';
        }
        if (neg) ksnprintf(buf, sz, "-%ld.%s", whole, fstr);
        else     ksnprintf(buf, sz, "%ld.%s", whole, fstr);
    }
}

static dec_t parse_dec_str(const char **p) {
    dec_t d = {0, false};
    bool neg = false;
    if (**p == '-') {
        neg = true;
        (*p)++;
    }
    int64_t whole = 0;
    while (**p >= '0' && **p <= '9') {
        whole = whole * 10 + (**p - '0');
        (*p)++;
    }
    int64_t frac = 0;
    int64_t div = 1;
    if (**p == '.') {
        (*p)++;
        while (**p >= '0' && **p <= '9') {
            if (div < SCALE) {
                frac = frac * 10 + (**p - '0');
                div *= 10;
            }
            (*p)++;
        }
    }
    while (div < SCALE) {
        frac *= 10;
        div *= 10;
    }
    d.val = whole * SCALE + frac;
    if (neg) d.val = -d.val;
    return d;
}

/* ---- Scientific Expression Parser ---- */

typedef struct {
    const char *p;
    bool err;
} parser_t;

static dec_t parse_expr(parser_t *prs);

static void skip_ws(parser_t *prs) {
    while (*prs->p == ' ' || *prs->p == '\t') prs->p++;
}

static dec_t parse_primary(parser_t *prs) {
    skip_ws(prs);
    dec_t r = {0, false};
    if (prs->err) return r;

    if (prs->p[0] == 'p' && prs->p[1] == 'i') {
        prs->p += 2;
        r.val = 3141592LL;
        return r;
    }

    if (kstrncmp(prs->p, "sqrt", 4) == 0) {
        prs->p += 4;
        skip_ws(prs);
        if (*prs->p == '(') {
            prs->p++;
            dec_t arg = parse_expr(prs);
            skip_ws(prs);
            if (*prs->p == ')') prs->p++;
            else prs->err = true;
            if (arg.err || arg.val < 0) {
                prs->err = true;
                r.err = true;
                return r;
            }
            r.val = dec_sqrt(arg.val);
            return r;
        } else {
            prs->err = true;
            r.err = true;
            return r;
        }
    }

    if (*prs->p == '(') {
        prs->p++;
        r = parse_expr(prs);
        skip_ws(prs);
        if (*prs->p == ')') prs->p++;
        else prs->err = true;
        return r;
    }

    if (*prs->p == '+') {
        prs->p++;
        return parse_primary(prs);
    }
    if (*prs->p == '-') {
        prs->p++;
        dec_t sub = parse_primary(prs);
        sub.val = -sub.val;
        return sub;
    }

    if ((*prs->p >= '0' && *prs->p <= '9') || *prs->p == '.') {
        r = parse_dec_str(&prs->p);
        return r;
    }

    prs->err = true;
    r.err = true;
    return r;
}

static dec_t parse_power(parser_t *prs) {
    dec_t a = parse_primary(prs);
    skip_ws(prs);
    while (*prs->p == '^') {
        prs->p++;
        dec_t b = parse_primary(prs);
        a = dec_pow(a, b);
        skip_ws(prs);
    }
    return a;
}

static dec_t parse_term(parser_t *prs) {
    dec_t a = parse_power(prs);
    skip_ws(prs);
    while (*prs->p == '*' || *prs->p == '/' || *prs->p == '%') {
        char op = *prs->p++;
        dec_t b = parse_power(prs);
        if (op == '*') a = dec_mul(a, b);
        else if (op == '/') a = dec_div(a, b);
        else if (op == '%') a = dec_mod(a, b);
        skip_ws(prs);
    }
    return a;
}

static dec_t parse_expr(parser_t *prs) {
    dec_t a = parse_term(prs);
    skip_ws(prs);
    while (*prs->p == '+' || *prs->p == '-') {
        char op = *prs->p++;
        dec_t b = parse_term(prs);
        if (op == '+') a = dec_add(a, b);
        else if (op == '-') a = dec_sub(a, b);
        skip_ws(prs);
    }
    return a;
}

/* ---- Programmer Mode Parser & Formatters ---- */

static void format_bin64(char *buf, size_t sz, uint64_t v) {
    if (sz == 0) return;
    size_t pos = 0;
    bool started = false;
    for (int i = 63; i >= 0; i--) {
        int b = (int)((v >> i) & 1);
        if (b != 0) started = true;
        if (started || i < 8) {
            if (pos + 2 < sz) {
                buf[pos++] = b ? '1' : '0';
                if (i > 0 && (i % 4) == 0 && pos + 1 < sz) {
                    buf[pos++] = ' ';
                }
            }
        }
    }
    if (pos == 0 && pos + 1 < sz) buf[pos++] = '0';
    buf[pos] = '\0';
}

static void format_oct64(char *buf, size_t sz, uint64_t v) {
    char tmp[32];
    int len = 0;
    do {
        tmp[len++] = (char)('0' + (v & 7));
        v >>= 3;
    } while (v && len < 30);
    size_t pos = 0;
    while (len > 0 && pos + 1 < sz) {
        buf[pos++] = tmp[--len];
    }
    buf[pos] = '\0';
}

typedef struct {
    const char *p;
    prog_radix_t default_radix;
    bool err;
} prog_parser_t;

static uint64_t prog_parse_or(prog_parser_t *prs);

static void prog_skip_ws(prog_parser_t *prs) {
    while (*prs->p == ' ' || *prs->p == '\t') prs->p++;
}

static uint64_t prog_parse_primary(prog_parser_t *prs) {
    prog_skip_ws(prs);
    if (prs->err) return 0;

    if (*prs->p == '(') {
        prs->p++;
        uint64_t v = prog_parse_or(prs);
        prog_skip_ws(prs);
        if (*prs->p == ')') prs->p++;
        else prs->err = true;
        return v;
    }

    if (*prs->p == '~') {
        prs->p++;
        return ~prog_parse_primary(prs);
    }
    if (*prs->p == '-') {
        prs->p++;
        return 0ULL - prog_parse_primary(prs);
    }

    int base = prs->default_radix;
    if (prs->p[0] == '0') {
        if (prs->p[1] == 'x' || prs->p[1] == 'X') { base = 16; prs->p += 2; }
        else if (prs->p[1] == 'b' || prs->p[1] == 'B') { base = 2; prs->p += 2; }
        else if (prs->p[1] == 'o' || prs->p[1] == 'O') { base = 8; prs->p += 2; }
    }

    uint64_t val = 0;
    bool got_digit = false;
    while (*prs->p) {
        char c = *prs->p;
        int d = -1;
        if (c >= '0' && c <= '9') d = c - '0';
        else if (c >= 'a' && c <= 'f') d = c - 'a' + 10;
        else if (c >= 'A' && c <= 'F') d = c - 'A' + 10;
        if (d >= 0 && d < base) {
            val = val * (uint64_t)base + (uint64_t)d;
            got_digit = true;
            prs->p++;
        } else {
            break;
        }
    }
    if (!got_digit) {
        prs->err = true;
        return 0;
    }
    return val;
}

static uint64_t prog_parse_mul(prog_parser_t *prs) {
    uint64_t a = prog_parse_primary(prs);
    prog_skip_ws(prs);
    while (*prs->p == '*' || *prs->p == '/' || *prs->p == '%') {
        char op = *prs->p++;
        uint64_t b = prog_parse_primary(prs);
        if (op == '*') {
            a = a * b;
        } else if (op == '/') {
            if (b == 0) { prs->err = true; return 0; }
            a = a / b;
        } else if (op == '%') {
            if (b == 0) { prs->err = true; return 0; }
            a = a % b;
        }
        prog_skip_ws(prs);
    }
    return a;
}

static uint64_t prog_parse_add(prog_parser_t *prs) {
    uint64_t a = prog_parse_mul(prs);
    prog_skip_ws(prs);
    while (*prs->p == '+' || *prs->p == '-') {
        char op = *prs->p++;
        uint64_t b = prog_parse_mul(prs);
        if (op == '+') a = a + b;
        else if (op == '-') a = a - b;
        prog_skip_ws(prs);
    }
    return a;
}

static uint64_t prog_parse_shift(prog_parser_t *prs) {
    uint64_t a = prog_parse_add(prs);
    prog_skip_ws(prs);
    while ((prs->p[0] == '<' && prs->p[1] == '<') || (prs->p[0] == '>' && prs->p[1] == '>')) {
        char op = prs->p[0];
        prs->p += 2;
        uint64_t b = prog_parse_add(prs);
        if (b > 63) b = 63;
        if (op == '<') a = a << b;
        else a = a >> b;
        prog_skip_ws(prs);
    }
    return a;
}

static uint64_t prog_parse_and(prog_parser_t *prs) {
    uint64_t a = prog_parse_shift(prs);
    prog_skip_ws(prs);
    while (*prs->p == '&') {
        prs->p++;
        uint64_t b = prog_parse_shift(prs);
        a = a & b;
        prog_skip_ws(prs);
    }
    return a;
}

static uint64_t prog_parse_xor(prog_parser_t *prs) {
    uint64_t a = prog_parse_and(prs);
    prog_skip_ws(prs);
    while (*prs->p == '^') {
        prs->p++;
        uint64_t b = prog_parse_and(prs);
        a = a ^ b;
        prog_skip_ws(prs);
    }
    return a;
}

static uint64_t prog_parse_or(prog_parser_t *prs) {
    uint64_t a = prog_parse_xor(prs);
    prog_skip_ws(prs);
    while (*prs->p == '|') {
        prs->p++;
        uint64_t b = prog_parse_xor(prs);
        a = a | b;
        prog_skip_ws(prs);
    }
    return a;
}

/* ---- Core Calculator Actions ---- */

static void calc_eval(calc_t *s) {
    if (s->expr[0] == '\0') return;

    kstrcpy_n(s->history, s->expr, sizeof s->history);

    if (s->mode == MODE_SCI) {
        parser_t prs = { s->expr, false };
        dec_t res = parse_expr(&prs);
        if (prs.err || res.err) {
            s->has_error = true;
            s->has_result = false;
            kstrcpy_n(s->result, "Error", sizeof s->result);
            beep(250, 150);
        } else {
            s->has_error = false;
            s->has_result = true;
            format_decimal(s->result, sizeof s->result, res.val, false);
            kstrcpy_n(s->expr, s->result, sizeof s->expr);
        }
    } else {
        prog_parser_t prs = { s->expr, s->radix, false };
        uint64_t res = prog_parse_or(&prs);
        if (prs.err) {
            s->has_error = true;
            s->has_result = false;
            kstrcpy_n(s->result, "Error", sizeof s->result);
            beep(250, 150);
        } else {
            s->has_error = false;
            s->has_result = true;
            s->prog_val = res;
            if (s->radix == RADIX_HEX)      ksnprintf(s->result, sizeof s->result, "%lx", res);
            else if (s->radix == RADIX_OCT) format_oct64(s->result, sizeof s->result, res);
            else if (s->radix == RADIX_BIN) format_bin64(s->result, sizeof s->result, res);
            else                            ksnprintf(s->result, sizeof s->result, "%lu", res);
            kstrcpy_n(s->expr, s->result, sizeof s->expr);
        }
    }
}

static void calc_append(calc_t *s, const char *str) {
    if (s->has_result && !s->has_error) {
        char c = str[0];
        bool is_op = (c == '+' || c == '-' || c == '*' || c == '/' || c == '%' ||
                      c == '^' || c == '&' || c == '|' || c == '<' || c == '>');
        if (!is_op) {
            s->expr[0] = '\0';
        }
        s->has_result = false;
    }
    s->has_error = false;

    size_t cur = kstrlen(s->expr);
    size_t add = kstrlen(str);
    if (cur + add + 1 < sizeof s->expr) {
        kstrcpy_n(s->expr + cur, str, sizeof(s->expr) - cur);
    }
}

static void calc_backspace(calc_t *s) {
    size_t len = kstrlen(s->expr);
    if (len > 0) {
        s->expr[len - 1] = '\0';
        s->has_result = false;
        s->has_error = false;
    }
}

static void calc_clear(calc_t *s) {
    s->expr[0] = '\0';
    s->result[0] = '\0';
    s->has_result = false;
    s->has_error = false;
}

/* ---- Drawing & User Interface ---- */

typedef struct {
    const char *label;
    const char *action;
    int col, row, colspan;
    uint32_t bg_col;
    uint32_t text_col;
} btn_def_t;

static const btn_def_t sci_btns[] = {
    { "MC",   "MC",   0, 0, 1, 0x00ECEEF2, 0x00475569 },
    { "MR",   "MR",   1, 0, 1, 0x00ECEEF2, 0x00475569 },
    { "M+",   "M+",   2, 0, 1, 0x00ECEEF2, 0x00475569 },
    { "M-",   "M-",   3, 0, 1, 0x00ECEEF2, 0x00475569 },
    { "C",    "C",    4, 0, 1, 0x00FEE2E2, 0x00DC2626 },

    { "(",    "(",    0, 1, 1, 0x00ECEEF2, 0x001E293B },
    { ")",    ")",    1, 1, 1, 0x00ECEEF2, 0x001E293B },
    { "sqrt", "sqrt", 2, 1, 1, 0x00ECEEF2, 0x001E293B },
    { "^",    "^",    3, 1, 1, 0x00ECEEF2, 0x001E293B },
    { "/",    "/",    4, 1, 1, 0x00E0E7FF, 0x004338CA },

    { "7",    "7",    0, 2, 1, 0x00FFFFFF, 0x000F172A },
    { "8",    "8",    1, 2, 1, 0x00FFFFFF, 0x000F172A },
    { "9",    "9",    2, 2, 1, 0x00FFFFFF, 0x000F172A },
    { "*",    "*",    3, 2, 1, 0x00E0E7FF, 0x004338CA },
    { "%",    "%",    4, 2, 1, 0x00E0E7FF, 0x004338CA },

    { "4",    "4",    0, 3, 1, 0x00FFFFFF, 0x000F172A },
    { "5",    "5",    1, 3, 1, 0x00FFFFFF, 0x000F172A },
    { "6",    "6",    2, 3, 1, 0x00FFFFFF, 0x000F172A },
    { "-",    "-",    3, 3, 1, 0x00E0E7FF, 0x004338CA },
    { "Bksp", "BACK", 4, 3, 1, 0x00ECEEF2, 0x00475569 },

    { "1",    "1",    0, 4, 1, 0x00FFFFFF, 0x000F172A },
    { "2",    "2",    1, 4, 1, 0x00FFFFFF, 0x000F172A },
    { "3",    "3",    2, 4, 1, 0x00FFFFFF, 0x000F172A },
    { "+",    "+",    3, 4, 1, 0x00E0E7FF, 0x004338CA },
    { "+/-",  "+/-",  4, 4, 1, 0x00ECEEF2, 0x00475569 },

    { "0",    "0",    0, 5, 1, 0x00FFFFFF, 0x000F172A },
    { ".",    ".",    1, 5, 1, 0x00FFFFFF, 0x000F172A },
    { "pi",   "pi",   2, 5, 1, 0x00ECEEF2, 0x00475569 },
    { "=",    "=",    3, 5, 2, 0x000A84FF, 0x00FFFFFF },
};
#define SCI_BTN_COUNT (int)(sizeof sci_btns / sizeof sci_btns[0])

static const btn_def_t prog_btns[] = {
    { "AND",  "&",    0, 0, 1, 0x00ECEEF2, 0x00334155 },
    { "OR",   "|",    1, 0, 1, 0x00ECEEF2, 0x00334155 },
    { "XOR",  "^",    2, 0, 1, 0x00ECEEF2, 0x00334155 },
    { "NOT",  "~",    3, 0, 1, 0x00ECEEF2, 0x00334155 },
    { "C",    "C",    4, 0, 1, 0x00FEE2E2, 0x00DC2626 },
    { "Bksp", "BACK", 5, 0, 1, 0x00ECEEF2, 0x00475569 },

    { "LSH",  "<<",   0, 1, 1, 0x00ECEEF2, 0x00334155 },
    { "RSH",  ">>",   1, 1, 1, 0x00ECEEF2, 0x00334155 },
    { "MOD",  "%",    2, 1, 1, 0x00ECEEF2, 0x00334155 },
    { "(",    "(",    3, 1, 1, 0x00ECEEF2, 0x001E293B },
    { ")",    ")",    4, 1, 1, 0x00ECEEF2, 0x001E293B },
    { "/",    "/",    5, 1, 1, 0x00E0E7FF, 0x004338CA },

    { "A",    "A",    0, 2, 1, 0x00F1F5F9, 0x000F172A },
    { "B",    "B",    1, 2, 1, 0x00F1F5F9, 0x000F172A },
    { "7",    "7",    2, 2, 1, 0x00FFFFFF, 0x000F172A },
    { "8",    "8",    3, 2, 1, 0x00FFFFFF, 0x000F172A },
    { "9",    "9",    4, 2, 1, 0x00FFFFFF, 0x000F172A },
    { "*",    "*",    5, 2, 1, 0x00E0E7FF, 0x004338CA },

    { "C",    "c_hex",0, 3, 1, 0x00F1F5F9, 0x000F172A },
    { "D",    "D",    1, 3, 1, 0x00F1F5F9, 0x000F172A },
    { "4",    "4",    2, 3, 1, 0x00FFFFFF, 0x000F172A },
    { "5",    "5",    3, 3, 1, 0x00FFFFFF, 0x000F172A },
    { "6",    "6",    4, 3, 1, 0x00FFFFFF, 0x000F172A },
    { "-",    "-",    5, 3, 1, 0x00E0E7FF, 0x004338CA },

    { "E",    "E",    0, 4, 1, 0x00F1F5F9, 0x000F172A },
    { "F",    "F",    1, 4, 1, 0x00F1F5F9, 0x000F172A },
    { "1",    "1",    2, 4, 1, 0x00FFFFFF, 0x000F172A },
    { "2",    "2",    3, 4, 1, 0x00FFFFFF, 0x000F172A },
    { "3",    "3",    4, 4, 1, 0x00FFFFFF, 0x000F172A },
    { "+",    "+",    5, 4, 1, 0x00E0E7FF, 0x004338CA },

    { "RoL",  "ROL",  0, 5, 1, 0x00ECEEF2, 0x00334155 },
    { "RoR",  "ROR",  1, 5, 1, 0x00ECEEF2, 0x00334155 },
    { "0",    "0",    2, 5, 1, 0x00FFFFFF, 0x000F172A },
    { "+/-",  "+/-",  3, 5, 1, 0x00ECEEF2, 0x00475569 },
    { "=",    "=",    4, 5, 2, 0x000A84FF, 0x00FFFFFF },
};
#define PROG_BTN_COUNT (int)(sizeof prog_btns / sizeof prog_btns[0])

static bool is_btn_enabled(const calc_t *s, const btn_def_t *b) {
    if (s->mode != MODE_PROG) return true;
    char c = b->label[0];
    if (c >= 'A' && c <= 'F' && b->label[1] == '\0') {
        return (s->radix == RADIX_HEX);
    }
    if (c == '8' || c == '9') {
        return (s->radix == RADIX_HEX || s->radix == RADIX_DEC);
    }
    if (c >= '2' && c <= '7') {
        return (s->radix != RADIX_BIN);
    }
    return true;
}

static void calc_execute_action(calc_t *s, const char *act) {
    beep(750, 15);

    if (kstrcmp(act, "C") == 0) {
        calc_clear(s);
    } else if (kstrcmp(act, "BACK") == 0) {
        calc_backspace(s);
    } else if (kstrcmp(act, "=") == 0) {
        calc_eval(s);
    } else if (kstrcmp(act, "+/-") == 0) {
        if (s->expr[0] == '-') {
            for (size_t i = 0; s->expr[i]; i++) s->expr[i] = s->expr[i + 1];
        } else if (s->expr[0] != '\0') {
            char tmp[EXPR_MAX];
            ksnprintf(tmp, sizeof tmp, "-%s", s->expr);
            kstrcpy_n(s->expr, tmp, sizeof s->expr);
        }
    } else if (kstrcmp(act, "MC") == 0) {
        s->sci_mem.val = 0;
        s->sci_mem.err = false;
    } else if (kstrcmp(act, "MR") == 0) {
        char buf[32];
        format_decimal(buf, sizeof buf, s->sci_mem.val, s->sci_mem.err);
        calc_append(s, buf);
    } else if (kstrcmp(act, "M+") == 0) {
        calc_eval(s);
        parser_t prs = { s->expr, false };
        dec_t v = parse_expr(&prs);
        s->sci_mem = dec_add(s->sci_mem, v);
    } else if (kstrcmp(act, "M-") == 0) {
        calc_eval(s);
        parser_t prs = { s->expr, false };
        dec_t v = parse_expr(&prs);
        s->sci_mem = dec_sub(s->sci_mem, v);
    } else if (kstrcmp(act, "sqrt") == 0) {
        calc_append(s, "sqrt(");
    } else if (kstrcmp(act, "c_hex") == 0) {
        calc_append(s, "C");
    } else if (kstrcmp(act, "ROL") == 0) {
        calc_eval(s);
        s->prog_val = (s->prog_val << 1) | (s->prog_val >> 63);
        ksnprintf(s->expr, sizeof s->expr, "%lx", s->prog_val);
    } else if (kstrcmp(act, "ROR") == 0) {
        calc_eval(s);
        s->prog_val = (s->prog_val >> 1) | (s->prog_val << 63);
        ksnprintf(s->expr, sizeof s->expr, "%lx", s->prog_val);
    } else {
        calc_append(s, act);
    }
}

static void calc_draw(window_t *w, int cx, int cy) {
    calc_t *s = w->priv;

    /* Background */
    gfx_fill_rect(cx, cy, w->w, w->h - TITLE_H, COL_WIN);

    /* 1. Mode Switcher Tabs */
    int tab_w = (w->w - 28 - 10) / 2;
    int tab_y = cy + 10;
    int tab_h = 28;

    /* Scientific Tab */
    uint32_t sci_bg = (s->mode == MODE_SCI) ? COL_BLUE : COL_SIDEBAR;
    uint32_t sci_fg = (s->mode == MODE_SCI) ? 0x00FFFFFF : COL_INK;
    gfx_rrect(cx + 14, tab_y, tab_w, tab_h, 6, sci_bg, 255);
    gfx_text_c(&font_ui, cx + 14 + tab_w / 2, tab_y + 6, "Scientific", sci_fg);

    /* Programmer Tab */
    uint32_t prog_bg = (s->mode == MODE_PROG) ? COL_BLUE : COL_SIDEBAR;
    uint32_t prog_fg = (s->mode == MODE_PROG) ? 0x00FFFFFF : COL_INK;
    gfx_rrect(cx + 14 + tab_w + 10, tab_y, tab_w, tab_h, 6, prog_bg, 255);
    gfx_text_c(&font_ui, cx + 14 + tab_w + 10 + tab_w / 2, tab_y + 6, "Programmer (64-bit)", prog_fg);

    /* 2. Display Card */
    int disp_y = cy + 44;
    int disp_w = w->w - 28;
    int disp_h = (s->mode == MODE_SCI) ? 76 : 100;

    gfx_rrect_v(cx + 14, disp_y, disp_w, disp_h, 8, 0x00FFFFFF, 0x00F8FAFC, 255);
    gfx_rrect_border(cx + 14, disp_y, disp_w, disp_h, 8, COL_LINE, 180);

    if (s->mode == MODE_SCI) {
        /* Memory badge */
        if (s->sci_mem.val != 0) {
            gfx_rrect(cx + 22, disp_y + 10, 22, 16, 4, COL_PILL, 255);
            gfx_text(&font_sm, cx + 29, disp_y + 11, "M", COL_BLUE);
        }

        /* History line */
        if (s->history[0]) {
            int hw = gfx_text_w(&font_sm, s->history);
            gfx_text(&font_sm, cx + 14 + disp_w - 14 - hw, disp_y + 10, s->history, COL_INK2);
        }

        /* Active line */
        const char *disp = s->expr[0] ? s->expr : (s->has_result ? s->result : "0");
        uint32_t text_col = s->has_error ? COL_RED : COL_INK;
        int tw = gfx_text_w(&font_med, disp);
        if (tw > disp_w - 28) {
            gfx_text(&font_ui, cx + 22, disp_y + 40, disp, text_col);
        } else {
            gfx_text(&font_med, cx + 14 + disp_w - 14 - tw, disp_y + 36, disp, text_col);
        }
    } else {
        /* Programmer Mode Display with Live 4-Radix Preview */
        char hex_buf[48], dec_buf[48], oct_buf[48], bin_buf[80];
        ksnprintf(hex_buf, sizeof hex_buf, "HEX: 0x%lx", s->prog_val);
        ksnprintf(dec_buf, sizeof dec_buf, "DEC: %lu", s->prog_val);
        format_oct64(oct_buf, sizeof oct_buf, s->prog_val);
        format_bin64(bin_buf, sizeof bin_buf, s->prog_val);

        /* Radix selection indicators */
        const char *labels[] = { "HEX", "DEC", "OCT", "BIN" };
        prog_radix_t rads[] = { RADIX_HEX, RADIX_DEC, RADIX_OCT, RADIX_BIN };
        for (int r = 0; r < 4; r++) {
            int rx = cx + 22 + r * 68;
            int ry = disp_y + 8;
            bool active = (s->radix == rads[r]);
            gfx_rrect(rx, ry, 60, 18, 4, active ? COL_BLUE : COL_SIDEBAR, 255);
            gfx_text_c(&font_sm, rx + 30, ry + 2, labels[r], active ? 0x00FFFFFF : COL_INK);
        }

        /* Expression / Active Value */
        const char *disp = s->expr[0] ? s->expr : (s->has_result ? s->result : "0");
        int tw = gfx_text_w(&font_med, disp);
        gfx_text(&font_med, cx + 14 + disp_w - 14 - tw, disp_y + 34, disp, s->has_error ? COL_RED : COL_INK);

        /* Binary live line */
        char bin_line[96];
        ksnprintf(bin_line, sizeof bin_line, "BIN %s", bin_buf);
        gfx_text(&font_sm, cx + 22, disp_y + 76, bin_line, COL_INK2);
    }

    /* 3. Button Keypad Grid */
    int key_y = disp_y + disp_h + 12;
    int cols = (s->mode == MODE_SCI) ? 5 : 6;
    int gap = 8;
    int btn_w = (disp_w - (cols - 1) * gap) / cols;
    int btn_h = 42;

    int count = (s->mode == MODE_SCI) ? SCI_BTN_COUNT : PROG_BTN_COUNT;
    const btn_def_t *btns = (s->mode == MODE_SCI) ? sci_btns : prog_btns;

    for (int i = 0; i < count; i++) {
        const btn_def_t *b = &btns[i];
        int bx = cx + 14 + b->col * (btn_w + gap);
        int by = key_y + b->row * (btn_h + gap);
        int bw = btn_w * b->colspan + (b->colspan - 1) * gap;

        bool enabled = is_btn_enabled(s, b);
        uint32_t bg = enabled ? b->bg_col : COL_SIDEBAR;
        uint32_t fg = enabled ? b->text_col : COL_LINE;

        /* Visual press feedback */
        if (s->pressed_btn == i && (ticks - s->press_tick < 15)) {
            bg = COL_PILL;
        }

        gfx_rrect(bx, by, bw, btn_h, 6, bg, 255);
        gfx_rrect_border(bx, by, bw, btn_h, 6, COL_LINE, 120);

        if (b->label[1] == '\0' && ((b->label[0] >= '0' && b->label[0] <= '9') || b->label[0] == '=')) {
            gfx_text_c(&font_ub, bx + bw / 2, by + 10, b->label, fg);
        } else {
            gfx_text_c(&font_ui, bx + bw / 2, by + 12, b->label, fg);
        }
    }
}

static void calc_mouse(window_t *w, int lx, int ly, int buttons, int ev) {
    calc_t *s = w->priv;
    if (ev != 1 || !(buttons & 1)) return;

    /* Check Mode Tabs */
    int tab_w = (w->w - 28 - 10) / 2;
    int tab_y = 10;
    int tab_h = 28;

    if (ly >= tab_y && ly <= tab_y + tab_h) {
        if (lx >= 14 && lx <= 14 + tab_w) {
            s->mode = MODE_SCI;
            beep(600, 20);
            return;
        } else if (lx >= 14 + tab_w + 10 && lx <= 14 + tab_w + 10 + tab_w) {
            s->mode = MODE_PROG;
            beep(600, 20);
            return;
        }
    }

    /* Check Programmer Radix Switcher */
    if (s->mode == MODE_PROG) {
        int disp_y = 44;
        if (ly >= disp_y + 8 && ly <= disp_y + 26) {
            prog_radix_t rads[] = { RADIX_HEX, RADIX_DEC, RADIX_OCT, RADIX_BIN };
            for (int r = 0; r < 4; r++) {
                int rx = 22 + r * 68;
                if (lx >= rx && lx <= rx + 60) {
                    s->radix = rads[r];
                    beep(600, 20);
                    return;
                }
            }
        }
    }

    /* Check Keypad Buttons */
    int disp_h = (s->mode == MODE_SCI) ? 76 : 100;
    int key_y = 44 + disp_h + 12;
    int cols = (s->mode == MODE_SCI) ? 5 : 6;
    int gap = 8;
    int disp_w = w->w - 28;
    int btn_w = (disp_w - (cols - 1) * gap) / cols;
    int btn_h = 42;

    int count = (s->mode == MODE_SCI) ? SCI_BTN_COUNT : PROG_BTN_COUNT;
    const btn_def_t *btns = (s->mode == MODE_SCI) ? sci_btns : prog_btns;

    for (int i = 0; i < count; i++) {
        const btn_def_t *b = &btns[i];
        int bx = 14 + b->col * (btn_w + gap);
        int by = key_y + b->row * (btn_h + gap);
        int bw = btn_w * b->colspan + (b->colspan - 1) * gap;

        if (lx >= bx && lx <= bx + bw && ly >= by && ly <= by + btn_h) {
            if (is_btn_enabled(s, b)) {
                s->pressed_btn = i;
                s->press_tick = ticks;
                calc_execute_action(s, b->action);
            }
            return;
        }
    }
}

static void calc_key(window_t *w, int ch) {
    calc_t *s = w->priv;

    if (ch == 10 || ch == '\n' || ch == '=') {
        calc_execute_action(s, "=");
    } else if (ch == 8 || ch == KEY_DEL) {
        calc_execute_action(s, "BACK");
    } else if (ch == 27 || ch == 'c' || ch == 'C') {
        calc_execute_action(s, "C");
    } else if (ch >= '0' && ch <= '9') {
        char str[2] = { (char)ch, '\0' };
        calc_execute_action(s, str);
    } else if (ch == '+' || ch == '-' || ch == '*' || ch == '/' || ch == '%' || ch == '^' || ch == '(' || ch == ')') {
        char str[2] = { (char)ch, '\0' };
        calc_execute_action(s, str);
    } else if (ch == '.') {
        if (s->mode == MODE_SCI) calc_execute_action(s, ".");
    } else if ((ch >= 'a' && ch <= 'f') || (ch >= 'A' && ch <= 'F')) {
        if (s->mode == MODE_PROG && s->radix == RADIX_HEX) {
            char upper = (ch >= 'a') ? (char)(ch - 'a' + 'A') : (char)ch;
            char str[2] = { upper, '\0' };
            calc_execute_action(s, str);
        }
    } else if (ch == '&' || ch == '|' || ch == '~') {
        if (s->mode == MODE_PROG) {
            char str[2] = { (char)ch, '\0' };
            calc_execute_action(s, str);
        }
    }
}

window_t *app_calc(int x, int y) {
    window_t *w = kzalloc(sizeof *w);
    calc_t   *s = kzalloc(sizeof *s);
    if (!w || !s) {
        kfree(w);
        kfree(s);
        return NULL;
    }

    w->x = x;
    w->y = y;
    w->w = 440;
    w->h = 490 + TITLE_H;
    kstrcpy_n(w->title, "Calculator", sizeof w->title);

    w->draw = calc_draw;
    w->key = calc_key;
    w->mouse = calc_mouse;
    w->priv = s;

    s->mode = MODE_SCI;
    s->radix = RADIX_DEC;
    s->sci_mem.val = 0;
    s->sci_mem.err = false;
    s->pressed_btn = -1;

    return w;
}
