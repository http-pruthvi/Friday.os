#include "ui.h"

/* Code editor: Notepad's text engine + line numbers, syntax colours (C/C++, Python, Lua, JavaScript, asm),
 * auto-indent, Tab / Shift+Tab, comment toggle, find and ":N" go-to-line, tab stops drawn 4 wide, Run for .PY/.LUA.
 * Colouring is computed while drawing, only for the visible rows (no allocation). */

#define TX     6
#define CAP    65536
#define SBW    12
#define STATH  20
#define FINDH  34
#define TABW   4

enum { M_NEW = 1, M_OPEN, M_SAVE, M_SAVEAS, M_RUN, M_UNDO, M_REDO, M_CUT, M_COPY, M_PASTE, M_ALL, M_FIND, M_NEXT, M_IND, M_UNIND, M_COMM, M_AI };
enum { C_DEF, C_KW, C_TYPE, C_STR, C_COM, C_NUM, C_PRE, C_FN, NCOL };
static const uint32_t TCOL[NCOL] = { 0x001D1D1F, 0x009B2393, 0x000B4F79, 0x00C41A16, 0x005D6C79, 0x001C00CF, 0x00643820, 0x00326D74 };

typedef struct {
    const char *name, *lc;                          /* line comment prefix (or NULL) */
    const char *const *kw, *const *ty;
    bool blk, pre, triple, strs;                    /* C block comments, #preprocessor, python triple quotes, quoted strings */
} lang_t;

static const char *const kw_c[] = { "if", "else", "for", "while", "do", "switch", "case", "default", "break", "continue", "return", "goto", "sizeof", "typedef", "struct", "union", "enum", "static", "extern", "const", "volatile", "inline", "register", "unsigned", "signed", "class", "public", "private", "namespace", "template", "new", "delete", "this", NULL };
static const char *const ty_c[] = { "int", "char", "short", "long", "float", "double", "void", "bool", "size_t", "uint8_t", "uint16_t", "uint32_t", "uint64_t", "int8_t", "int16_t", "int32_t", "int64_t", "NULL", "true", "false", "auto", NULL };
static const char *const kw_py[] = { "def", "class", "if", "elif", "else", "for", "while", "return", "import", "from", "as", "try", "except", "finally", "raise", "with", "pass", "break", "continue", "lambda", "yield", "global", "nonlocal", "assert", "del", "in", "is", "not", "and", "or", NULL };
static const char *const ty_py[] = { "None", "True", "False", "self", "int", "str", "list", "dict", "float", "bool", "tuple", "set", NULL };
static const char *const kw_lua[] = { "and", "break", "do", "else", "elseif", "end", "for", "function", "goto", "if", "in", "local", "not", "or", "repeat", "return", "then", "until", "while", NULL };
static const char *const ty_lua[] = { "nil", "true", "false", "self", NULL };
static const char *const kw_js[] = { "function", "var", "let", "const", "if", "else", "for", "while", "do", "return", "break", "continue", "switch", "case", "default", "new", "class", "extends", "import", "export", "from", "try", "catch", "finally", "throw", "typeof", "instanceof", "in", "of", "async", "await", NULL };
static const char *const ty_js[] = { "null", "true", "false", "undefined", "this", NULL };
static const char *const kw_asm[] = { "mov", "push", "pop", "call", "ret", "jmp", "je", "jne", "jz", "jnz", "cmp", "add", "sub", "lea", "xor", "and", "or", "int", "iretq", "global", "extern", "section", NULL };
static const char *const ty_asm[] = { "rax", "rbx", "rcx", "rdx", "rsi", "rdi", "rsp", "rbp", "eax", "ebx", "ecx", "edx", "r8", "r9", "r10", "r11", NULL };

static const lang_t L_PLAIN = { "Plain text", NULL, NULL, NULL, false, false, false, false };
static const lang_t L_C   = { "C/C++",  "//", kw_c,   ty_c,   true,  true,  false, true };
static const lang_t L_PY  = { "Python", "#",  kw_py,  ty_py,  false, false, true,  true };
static const lang_t L_LUA = { "Lua",    "--", kw_lua, ty_lua, false, false, false, true };
static const lang_t L_JS  = { "JavaScript", "//", kw_js, ty_js, true, false, false, true };
static const lang_t L_ASM = { "Assembly", ";", kw_asm, ty_asm, false, false, false, false };

static const ui_menuitem_t file_items[] = { { "New", M_NEW, "" }, { "Open...", M_OPEN, "Ctrl+O" }, { "Save", M_SAVE, "Ctrl+S" }, { "Save As...", M_SAVEAS, "" }, { NULL, 0, NULL }, { "Run (.PY / .LUA)", M_RUN, "Ctrl+R" } };
static const ui_menuitem_t edit_items[] = {
    { "Undo", M_UNDO, "Ctrl+Z" }, { "Redo", M_REDO, "Ctrl+Y" }, { NULL, 0, NULL },
    { "Cut", M_CUT, "Ctrl+X" }, { "Copy", M_COPY, "Ctrl+C" }, { "Paste", M_PASTE, "Ctrl+V" }, { "Select All", M_ALL, "Ctrl+A" }, { NULL, 0, NULL },
    { "Find / go to :line", M_FIND, "Ctrl+F" }, { "Find Next", M_NEXT, "Enter in Find" }, { NULL, 0, NULL },
    { "Indent", M_IND, "Tab" }, { "Unindent", M_UNIND, "Shift+Tab" }, { "Toggle comment", M_COMM, "Ctrl+K" }, { NULL, 0, NULL },
    { "Ask Friday AI", M_AI, "Ctrl+J" },
};
static const ui_menu_t menus[] = { { "File", file_items, 6 }, { "Edit", edit_items, 16 } };

typedef struct {
    uint32_t dir;
    char name[48];
    ued_t *ed;
    const lang_t *lg;
    int top, left;
    char msg[44];
    ai_edit_t ai;                               /* Ctrl+J: Ask Friday AI */
    int cw, ch;
    bool dragging;
    ui_menubar_t bar;
    ui_vscroll_t sb;
    bool find_open; ui_field_t find;
} cd_t;

static char lower(char c) { return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c; }
static const char *const kw_mk[] = { "ifeq", "ifneq", "ifdef", "ifndef", "else", "endif", "include", "define", "endef", "export", "override", "wildcard", "patsubst", "subst", "shell", "foreach", "filter", "firstword", NULL };
static const char *const ty_mk[] = { "PHONY", "all", "clean", "install", "run", "CC", "CFLAGS", "LDFLAGS", "OBJ", "SRC", NULL };
static const char *const kw_sh[] = { "if", "then", "else", "elif", "fi", "for", "while", "do", "done", "case", "esac", "in", "function", "return", "exit", "export", "local", "echo", "cd", "set", "unset", "source", NULL };
static const char *const ty_sh[] = { "true", "false", NULL };
static const char *const ty_json[] = { "true", "false", "null", NULL };
static const lang_t L_JSON = { "JSON", NULL, NULL, ty_json, false, false, false, true };
static const lang_t L_MK   = { "Makefile", "#", kw_mk, ty_mk, false, false, false, true };
static const lang_t L_SH   = { "Shell", "#", kw_sh, ty_sh, false, false, false, true };
static const lang_t L_MD   = { "Markdown", NULL, NULL, NULL, false, true, false, false };   /* '#' headings use the preprocessor colour */

static bool is_id0(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_'; }
static bool is_id(char c) { return is_id0(c) || (c >= '0' && c <= '9'); }

static const lang_t *lang_for(const char *name) {
    int n = (int)kstrlen(name), d = n;
    while (d > 0 && name[d - 1] != '.') d--;
    if (!kstrcmp(name, "Makefile") || !kstrcmp(name, "MAKEFILE") || !kstrcmp(name, "makefile")) return &L_MK;
    if (d == 0) return &L_PLAIN;
    char e[6]; int k = 0;
    for (int i = d; i < n && k < 5; i++) e[k++] = lower(name[i]);
    e[k] = 0;
    if (!kstrcmp(e, "c") || !kstrcmp(e, "h") || !kstrcmp(e, "cc") || !kstrcmp(e, "cpp") || !kstrcmp(e, "hpp") || !kstrcmp(e, "cxx")) return &L_C;
    if (!kstrcmp(e, "py")) return &L_PY;
    if (!kstrcmp(e, "lua")) return &L_LUA;
    if (!kstrcmp(e, "js")) return &L_JS;
    if (!kstrcmp(e, "asm") || !kstrcmp(e, "s") || !kstrcmp(e, "inc")) return &L_ASM;
    if (!kstrcmp(e, "json")) return &L_JSON;
    if (!kstrcmp(e, "mk")) return &L_MK;
    if (!kstrcmp(e, "sh")) return &L_SH;
    if (!kstrcmp(e, "md")) return &L_MD;
    return &L_PLAIN;
}

/* ---- tokeniser: length and class of the token starting at i ---- */
static bool in_list(const char *const *l, const char *w) { if (!l) return false; for (; *l; l++) if (!kstrcmp(*l, w)) return true; return false; }

static int token(const lang_t *l, const char *b, int i, int len, bool bol, bool classify, int *cls) {
    char c = b[i];
    *cls = C_DEF;
    if (l->lc) {
        int ll = (int)kstrlen(l->lc);
        if (i + ll <= len && !kstrncmp(b + i, l->lc, (size_t)ll)) { int j = i; while (j < len && b[j] != '\n') j++; *cls = C_COM; return j - i; }
    }
    if (l->pre && c == '#' && bol) { int j = i; while (j < len && b[j] != '\n') j++; *cls = C_PRE; return j - i; }
    if (l->blk && c == '/' && i + 1 < len && b[i + 1] == '*') {
        int j = i + 2; while (j + 1 < len && !(b[j] == '*' && b[j + 1] == '/')) j++;
        j = j + 1 < len ? j + 2 : len; *cls = C_COM; return j - i;
    }
    if (l->triple && (c == '"' || c == '\'') && i + 2 < len && b[i + 1] == c && b[i + 2] == c) {
        int j = i + 3; while (j + 2 < len && !(b[j] == c && b[j + 1] == c && b[j + 2] == c)) j++;
        j = j + 2 < len ? j + 3 : len; *cls = C_STR; return j - i;
    }
    if (l->strs && (c == '"' || c == '\'' || (c == '`' && l == &L_JS))) {
        int j = i + 1;
        while (j < len && b[j] != '\n') { if (b[j] == '\\' && j + 1 < len && b[j + 1] != '\n') { j += 2; continue; } if (b[j] == c) { j++; break; } j++; }
        *cls = C_STR;
        if (l == &L_JSON) { int k = j; while (k < len && b[k] == ' ') k++; if (k < len && b[k] == ':') *cls = C_TYPE; }   /* object keys */
        return j - i;
    }
    if (c >= '0' && c <= '9') { int j = i; while (j < len && (is_id(b[j]) || b[j] == '.')) j++; *cls = C_NUM; return j - i; }
    if (is_id0(c)) {
        int j = i; while (j < len && is_id(b[j])) j++;
        if (classify && (l->kw || l->ty)) {
            char w[20]; int n = j - i;
            if (n < (int)sizeof w) {
                memcpy(w, b + i, (size_t)n); w[n] = 0;
                if (in_list(l->kw, w)) *cls = C_KW;
                else if (in_list(l->ty, w)) *cls = C_TYPE;
            }
            if (*cls == C_DEF) { int k = j; while (k < len && b[k] == ' ') k++; if (k < len && b[k] == '(') *cls = C_FN; }
        }
        return j - i;
    }
    return 1;
}

/* ---- geometry ---- */
static int digits_of(int v) { int d = 1; while (v >= 10) { v /= 10; d++; } return d; }
static int gutter_w(const cd_t *n) { return (digits_of(ued_rows(n->ed)) < 3 ? 3 : digits_of(ued_rows(n->ed))) * 8 + 14; }
static int text_y(const cd_t *n) { return UI_MENU_H + (n->find_open ? FINDH : 0) + 2; }
static int rows_of(const cd_t *n) { int r = (n->ch - text_y(n) - STATH) / 16; return r < 1 ? 1 : r; }
static int cols_of(const cd_t *n) { int c = (n->cw - SBW - gutter_w(n) - TX) / 8; return c < 1 ? 1 : c; }

static int line_start(const ued_t *e, int pos) { while (pos > 0 && e->buf[pos - 1] != '\n') pos--; return pos; }
static int disp_col(const ued_t *e, int pos) {                       /* screen column of a byte offset (tabs stop every 4) */
    int d = 0;
    for (int i = line_start(e, pos); i < pos; i++) d += e->buf[i] == '\t' ? TABW - d % TABW : 1;
    return d;
}
static void scroll_to_caret(cd_t *n) {
    int r, c, rows = rows_of(n), cols = cols_of(n);
    ued_rc(n->ed, n->ed->caret, &r, &c);
    if (r < n->top) n->top = r;
    if (r >= n->top + rows) n->top = r - rows + 1;
    int dc = disp_col(n->ed, n->ed->caret);
    if (dc < n->left) n->left = dc;
    if (dc >= n->left + cols - 1) n->left = dc - cols + 2;
    if (n->left < 0) n->left = 0;
}

/* ---- files ---- */
static void set_title(window_t *w, cd_t *n) { ksnprintf(w->title, sizeof w->title, "Code%s%s", n->name[0] ? " - " : "", n->name); n->lg = n->name[0] ? lang_for(n->name) : &L_C; }
static void cd_save(window_t *w, cd_t *n) {
    if (!n->name[0]) { kstrcpy_n(n->name, "MAIN.C", sizeof n->name); set_title(w, n); }
    if (fs_write_file(n->dir, n->name, n->ed->buf, (uint32_t)n->ed->len)) { n->ed->modified = false; kstrcpy_n(n->msg, "saved", sizeof n->msg); }
    else kstrcpy_n(n->msg, "SAVE FAILED", sizeof n->msg);
}
static void cd_load(window_t *w, cd_t *n, uint32_t dir, const char *name) {
    fs_dirent_t e;
    if (!fs_find(dir, name, &e) || e.is_dir || e.size >= CAP) { kstrcpy_n(n->msg, (e.size >= CAP) ? "file too big (64 KB max)" : "cannot open", sizeof n->msg); return; }
    char *tmp = kmalloc(e.size + 1);
    if (!tmp) return;
    int got = fs_read_file(e.cluster, e.size, tmp, e.size), len = 0;
    for (int i = 0; i < got; i++) if (tmp[i] != '\r') tmp[len++] = tmp[i];
    ued_set_text(n->ed, tmp, len);
    kfree(tmp);
    n->dir = dir; kstrcpy_n(n->name, name, sizeof n->name); n->top = n->left = 0; n->msg[0] = 0;
    set_title(w, n);
}
static void cd_opened(window_t *w, uint32_t dir, const char *name) { cd_load(w, w->priv, dir, name); }
static void cd_saved_as(window_t *w, uint32_t dir, const char *name) {
    cd_t *n = w->priv;
    n->dir = dir; kstrcpy_n(n->name, name, sizeof n->name);
    set_title(w, n); cd_save(w, n);
}

/* "/" or "/FOLDER/" for a directory cluster (root and its direct sub-folders) */
static bool dir_path(uint32_t dir, char *out, int max) {
    if (dir == fs_root()) { kstrcpy_n(out, "/", max); return true; }
    fs_dirent_t *l = kmalloc(sizeof(fs_dirent_t) * 64);
    if (!l) return false;
    int c = fs_list(fs_root(), l, 64); bool ok = false;
    for (int i = 0; i < c; i++) if (l[i].is_dir && l[i].cluster == dir) { ksnprintf(out, (size_t)max, "/%s/", l[i].name); ok = true; break; }
    kfree(l);
    return ok;
}
static void run_file(window_t *w, cd_t *n) {
    if (!n->name[0]) { kstrcpy_n(n->msg, "save the file first", sizeof n->msg); return; }
    const char *prog = n->lg == &L_PY ? "python3" : n->lg == &L_LUA ? "lua" : NULL;
    if (!prog) { kstrcpy_n(n->msg, "Run supports .PY and .LUA", sizeof n->msg); return; }
    char path[64];
    if (!dir_path(n->dir, path, sizeof path)) { kstrcpy_n(n->msg, "Run: file must be in / or a top folder", sizeof n->msg); return; }
    cd_save(w, n);
    char cmd[160]; ksnprintf(cmd, sizeof cmd, "%s %s%s", prog, path, n->name);
    window_t *t = app_terminal_cmd(w->x + 40, w->y + 60, cmd);
    if (t) { wm_open(t); t->app = APP_TERMINAL; }
}

/* ---- editing helpers ---- */
static void indent_lines(cd_t *n, bool dedent) {                     /* every line touched by the selection (or the caret line) */
    ued_t *e = n->ed; int a, b;
    bool had = ued_selection(e, &a, &b);
    if (!had) a = b = e->caret;
    int s0 = line_start(e, a), e1 = b; if (b > a && b > 0 && e->buf[b - 1] == '\n') e1 = b - 1;
    int starts[64], ns = 0;
    for (int p = s0; ns < 64;) { starts[ns++] = p; while (p < e->len && e->buf[p] != '\n') p++; if (p >= e->len || p >= e1) break; p++; }
    int shift = 0;
    for (int k = ns - 1; k >= 0; k--) {                              /* last line first: earlier offsets stay valid */
        int p = starts[k];
        if (!dedent) { e->anchor = e->caret = p; ued_insert(e, "    ", TABW); shift += TABW; }
        else {
            int c = 0; while (c < TABW && p + c < e->len && e->buf[p + c] == ' ') c++;
            if (c == 0 && p < e->len && e->buf[p] == '\t') c = 1;
            if (c) { e->anchor = p; e->caret = p + c; ued_insert(e, "", 0); shift -= c; }
        }
    }
    int end = e1 + shift; if (end < s0) end = s0; if (end > e->len) end = e->len;
    if (!had) { int c = a + shift; if (c < s0) c = s0; if (c > e->len) c = e->len; e->anchor = e->caret = c; }
    else { e->anchor = s0; e->caret = end; }
}
static void toggle_comment(cd_t *n) {
    ued_t *e = n->ed; const char *lc = n->lg->lc;
    if (!lc) { kstrcpy_n(n->msg, "no comment style for this file", sizeof n->msg); return; }
    int ll = (int)kstrlen(lc), a, b;
    bool had = ued_selection(e, &a, &b);
    if (!had) a = b = e->caret;
    int s0 = line_start(e, a), e1 = b; if (b > a && b > 0 && e->buf[b - 1] == '\n') e1 = b - 1;
    int starts[64], ns = 0;
    for (int p = s0; ns < 64;) { starts[ns++] = p; while (p < e->len && e->buf[p] != '\n') p++; if (p >= e->len || p >= e1) break; p++; }
    bool all = true;                                                  /* all non-blank lines already commented -> uncomment */
    for (int k = 0; k < ns; k++) { int p = starts[k]; while (p < e->len && (e->buf[p] == ' ' || e->buf[p] == '\t')) p++; if (p < e->len && e->buf[p] != '\n' && kstrncmp(e->buf + p, lc, (size_t)ll)) all = false; }
    int shift = 0;
    for (int k = ns - 1; k >= 0; k--) {
        int p = starts[k]; while (p < e->len && (e->buf[p] == ' ' || e->buf[p] == '\t')) p++;
        if (p >= e->len || e->buf[p] == '\n') continue;
        if (all) { int c = ll; if (p + c < e->len && e->buf[p + c] == ' ') c++; e->anchor = p; e->caret = p + c; ued_insert(e, "", 0); shift -= c; }
        else { char t[8]; ksnprintf(t, sizeof t, "%s ", lc); e->anchor = e->caret = p; ued_insert(e, t, ll + 1); shift += ll + 1; }
    }
    int end = e1 + shift; if (end < s0) end = s0; if (end > e->len) end = e->len;
    if (!had) { int c = a + shift; if (c < s0) c = s0; if (c > e->len) c = e->len; e->anchor = e->caret = c; }
    else { e->anchor = s0; e->caret = end; }
}
static void enter_key(cd_t *n) {                                      /* newline + same indentation (+4 after { or :, split a {} pair) */
    ued_t *e = n->ed; int a, b;
    if (ued_selection(e, &a, &b)) { e->caret = b; e->anchor = a; ued_insert(e, "", 0); }
    int p = e->caret, ls = line_start(e, p), ind = 0;
    while (ls + ind < p && (e->buf[ls + ind] == ' ' || e->buf[ls + ind] == '\t')) ind++;
    char out[96]; int o = 0; out[o++] = '\n';
    for (int i = 0; i < ind && o < 60; i++) out[o++] = e->buf[ls + i];
    int q = p - 1; while (q >= ls && (e->buf[q] == ' ' || e->buf[q] == '\t')) q--;
    char last = q >= ls ? e->buf[q] : 0, next = p < e->len ? e->buf[p] : 0;
    bool open = last == '{' || last == '(' || last == '[' || (last == ':' && n->lg == &L_PY);
    bool pair = (last == '{' && next == '}') || (last == '[' && next == ']') || (last == '(' && next == ')');
    if (open) for (int i = 0; i < TABW && o < 70; i++) out[o++] = ' ';
    int caret_off = o;
    if (pair) { out[o++] = '\n'; for (int i = 0; i < ind && o < 94; i++) out[o++] = e->buf[ls + i]; }
    ued_insert(e, out, o);
    if (pair) e->caret = e->anchor = e->caret - (o - caret_off);
}

/* ---- find / go to ---- */
static void goto_line(cd_t *n, int ln) {
    int rows = ued_rows(n->ed); if (ln < 1) ln = 1; if (ln > rows) ln = rows;
    int p = ued_pos(n->ed, ln - 1, 0); n->ed->caret = n->ed->anchor = p;
    ksnprintf(n->msg, sizeof n->msg, "line %d", ln);
}
static void find_next(cd_t *n) {
    ued_t *e = n->ed; int fl = n->find.len;
    if (!fl) return;
    if (n->find.buf[0] == ':') { int v = 0; for (int i = 1; i < fl; i++) if (n->find.buf[i] >= '0' && n->find.buf[i] <= '9') v = v * 10 + (n->find.buf[i] - '0'); goto_line(n, v); return; }
    int sa, sb, start = e->caret;
    if (ued_selection(e, &sa, &sb)) start = sb;
    for (int pass = 0; pass < 2; pass++) {
        int from = pass ? 0 : start, to = pass ? start + fl - 1 : e->len;
        for (int i = from; i + fl <= e->len && i < to + 1; i++) {
            int k = 0;
            while (k < fl && lower(e->buf[i + k]) == lower(n->find.buf[k])) k++;
            if (k == fl) { e->anchor = i; e->caret = i + fl; scroll_to_caret(n); n->msg[0] = 0; return; }
        }
    }
    kstrcpy_n(n->msg, "not found", sizeof n->msg);
}

static void act(window_t *w, cd_t *n, int id) {
    ued_t *e = n->ed;
    n->msg[0] = 0;
    switch (id) {
    case M_NEW: ued_set_text(e, "", 0); n->name[0] = 0; n->top = n->left = 0; set_title(w, n); break;
    case M_OPEN: ui_filedlg(w->x + 40, w->y + 40, false, n->dir, NULL, w, cd_opened); break;
    case M_SAVE: if (n->name[0]) cd_save(w, n); else ui_filedlg(w->x + 40, w->y + 40, true, n->dir, "MAIN.C", w, cd_saved_as); break;
    case M_SAVEAS: ui_filedlg(w->x + 40, w->y + 40, true, n->dir, n->name[0] ? n->name : "MAIN.C", w, cd_saved_as); break;
    case M_RUN: run_file(w, n); break;
    case M_UNDO: ued_undo(e); break;
    case M_REDO: ued_redo(e); break;
    case M_CUT: ued_key(e, KEY_CTRL | 'x', 1); break;
    case M_COPY: ued_key(e, KEY_CTRL | 'c', 1); break;
    case M_PASTE: ued_key(e, KEY_CTRL | 'v', 1); break;
    case M_ALL: ued_select_all(e); break;
    case M_FIND: n->find_open = true; n->find.focus = true; break;
    case M_NEXT: find_next(n); break;
    case M_IND: indent_lines(n, false); break;
    case M_UNIND: indent_lines(n, true); break;
    case M_COMM: toggle_comment(n); break;
    case M_AI: ai_edit_ask(n, e, &n->ai, true, n->msg, sizeof n->msg); break;
    }
    scroll_to_caret(n);
}

/* ---- drawing ---- */
static void cd_draw(window_t *w, int cx, int cy) {
    cd_t *n = w->priv;
    ued_t *e = n->ed;
    int rows = rows_of(n), cols = cols_of(n), ty = text_y(n), gw = gutter_w(n), total = ued_rows(e);
    gfx_fill_rect(cx, cy, n->cw, n->ch, 0x00FFFFFF);
    int sa, sb; bool has = ued_selection(e, &sa, &sb);
    int crow, ccol; ued_rc(e, e->caret, &crow, &ccol);

    /* gutter + current line */
    gfx_fill_rect(cx, cy + ty - 2, gw, n->ch - ty - STATH + 2, 0x00F5F6F8);
    gfx_fill_rect(cx + gw - 1, cy + ty - 2, 1, n->ch - ty - STATH + 2, COL_LINE);
    if (crow >= n->top && crow < n->top + rows) gfx_fill_rect(cx + gw, cy + ty + (crow - n->top) * 16, n->cw - gw - SBW, 16, 0x00F2F7FF);
    for (int r = 0; r < rows && n->top + r < total; r++) {
        char num[12]; ksnprintf(num, sizeof num, "%d", n->top + r + 1);
        gfx_text(&font_sm, cx + gw - 10 - gfx_text_w(&font_sm, num), cy + ty + r * 16 + 2, num, n->top + r == crow ? COL_INK : 0x00A0A4AE);
    }

    gfx_clip(cx + gw, cy + ty, n->cw - gw - SBW, rows * 16);
    int row = 0, dcol = 0, run_end = 0, cls = C_DEF, caret_dc = 0;
    bool bol = true;
    for (int i = 0; i <= e->len; i++) {
        if (i == e->caret) caret_dc = dcol;
        if (i == e->len || row >= n->top + rows) break;
        if (i >= run_end) { int l = token(n->lg, e->buf, i, e->len, bol, row >= n->top, &cls); run_end = i + (l < 1 ? 1 : l); }
        char ch = e->buf[i];
        bool selected = has && i >= sa && i < sb;
        int wd = ch == '\t' ? TABW - dcol % TABW : 1;
        bool vis = row >= n->top && dcol + wd > n->left && dcol < n->left + cols;
        int px = cx + gw + TX + (dcol - n->left) * 8, py = cy + ty + (row - n->top) * 16;
        if (ch == '\n') {
            if (selected && row >= n->top) gfx_fill_rect(px, py, 5, 16, 0x00B8D4FF);
            row++; dcol = 0; bol = true; continue;
        }
        if (vis) {
            if (selected) gfx_fill_rect(px, py, wd * 8, 16, 0x00B8D4FF);
            if (ch != '\t' && ch != ' ') gfx_draw_char(px, py, ch, TCOL[cls], GFX_TRANSPARENT);
        }
        if (ch != ' ' && ch != '\t') bol = false;
        dcol += wd;
    }
    if (e->caret >= e->len) caret_dc = dcol;
    if (!n->find.focus && (ticks / 50) % 2 == 0 && crow >= n->top && crow < n->top + rows && caret_dc >= n->left && caret_dc < n->left + cols)
        gfx_fill_rect(cx + gw + TX + (caret_dc - n->left) * 8 - 1, cy + ty + (crow - n->top) * 16 + 1, 2, 15, COL_ACC);
    gfx_clip_reset();

    n->sb.x = n->cw - SBW; n->sb.y = UI_MENU_H + (n->find_open ? FINDH : 0); n->sb.h = n->ch - n->sb.y - STATH;
    n->sb.total = total; n->sb.view = rows; n->sb.pos = n->top;
    ui_vscroll_t sbc = n->sb; sbc.x += cx; sbc.y += cy;
    ui_vscroll_draw(&sbc);

    if (n->find_open) {
        gfx_fill_rect(cx, cy + UI_MENU_H, n->cw, FINDH, COL_WIN);
        gfx_fill_rect(cx, cy + UI_MENU_H + FINDH - 1, n->cw, 1, COL_LINE);
        gfx_text(&font_ui, cx + 8, cy + UI_MENU_H + 9, "Find", COL_INK2);
        ui_field_draw(&n->find, cx + 48, cy + UI_MENU_H + 4, 200, 26);
        ui_button(cx + 256, cy + UI_MENU_H + 4, 64, 26, "Next", true, false);
        ui_button(cx + 326, cy + UI_MENU_H + 4, 26, 26, "x", false, false);
        gfx_text(&font_sm, cx + 362, cy + UI_MENU_H + 11, "type :42 to jump to a line", COL_INK2);
    }

    int sy = cy + n->ch - STATH;
    gfx_fill_rect(cx, sy, n->cw, STATH, COL_SIDEBAR);
    gfx_fill_rect(cx, sy, n->cw, 1, COL_LINE);
    char st[100];
    ksnprintf(st, sizeof st, "%s%s    %s    Ln %d, Col %d    %d chars", n->name[0] ? n->name : "(new file)", e->modified ? " *" : "", n->lg->name, crow + 1, ccol + 1, e->len);
    gfx_text(&font_sm, cx + 8, sy + 4, st, COL_INK2);
    if (n->msg[0]) gfx_text(&font_sm, cx + n->cw - 12 - gfx_text_w(&font_sm, n->msg), sy + 4, n->msg, COL_ORANGE);

    ui_menubar_draw(&n->bar, cx, cy, n->cw);
}

static void cd_key(window_t *w, int ch) {
    cd_t *n = w->priv;
    n->msg[0] = 0;
    if (n->bar.open >= 0) { if (ch == 27) n->bar.open = -1; return; }
    if (ch & KEY_CTRL) {
        int l = ch & 0xFF;
        if (l == 's') { act(w, n, M_SAVE); return; }
        if (l == 'o') { act(w, n, M_OPEN); return; }
        if (l == 'f') { act(w, n, M_FIND); return; }
        if (l == 'r') { act(w, n, M_RUN); return; }
        if (l == 'k') { act(w, n, M_COMM); return; }
        if (l == 'j') { act(w, n, M_AI); return; }
    }
    if (n->find_open && n->find.focus) {
        if (ch == 27) { n->find_open = false; n->find.focus = false; return; }
        if (ch == '\n') { find_next(n); return; }
        ui_field_key(&n->find, ch);
        return;
    }
    if (ch == '\t') { int a, b; if (kbd_shift_down()) indent_lines(n, true); else if (ued_selection(n->ed, &a, &b)) indent_lines(n, false); else ued_insert(n->ed, "    ", TABW); }
    else if (ch == '\n') enter_key(n);
    else if ((ch == '}' || ch == ']' || ch == ')') && n->lg->blk != n->lg->triple) {          /* closing bracket on an indent-only line steps back one level */
        ued_t *e = n->ed; int ls = line_start(e, e->caret), p = ls; bool blank = true;
        while (p < e->caret) { if (e->buf[p] != ' ' && e->buf[p] != '\t') blank = false; p++; }
        int a0, b0;
        if (blank && e->caret > ls && !ued_selection(e, &a0, &b0)) { int c = 0; while (c < TABW && e->caret - 1 - c >= ls && e->buf[e->caret - 1 - c] == ' ') c++; if (!c && e->buf[e->caret - 1] == '\t') c = 1; if (c) { e->anchor = e->caret - c; ued_insert(e, "", 0); } }
        ued_key(e, ch, rows_of(n));
    }
    else ued_key(n->ed, ch, rows_of(n));
    scroll_to_caret(n);
}

static int pos_at(cd_t *n, int lx, int ly) {                           /* byte offset under a mouse position (tabs aware) */
    int row = n->top + (ly - text_y(n)) / 16; if (row < 0) row = 0;
    int target = (lx - gutter_w(n) - TX + 4) / 8 + n->left; if (target < 0) target = 0;
    int p = ued_pos(n->ed, row, 0), d = 0;
    while (p < n->ed->len && n->ed->buf[p] != '\n') { int wd = n->ed->buf[p] == '\t' ? TABW - d % TABW : 1; if (target < d + (wd + 1) / 2) break; d += wd; p++; }
    return p;
}
static void cd_mouse(window_t *w, int lx, int ly, int buttons, int ev) {
    cd_t *n = w->priv;
    int r = ui_menubar_mouse(&n->bar, lx, ly, buttons, ev);
    if (r >= 0) { act(w, n, r); return; }
    if (r == -2) return;
    if (ui_vscroll_mouse(&n->sb, lx, ly, buttons, ev)) { n->top = n->sb.pos; return; }
    if (ev == 2 || !(buttons & 1)) { n->dragging = false; return; }
    if (n->find_open && ly >= UI_MENU_H && ly < UI_MENU_H + FINDH) {
        if (ev != 1) return;
        n->find.focus = ui_hit(48, UI_MENU_H + 4, 200, 26, lx, ly);
        if (n->find.focus) ui_field_click(&n->find, 48, lx);
        if (ui_hit(256, UI_MENU_H + 4, 64, 26, lx, ly)) find_next(n);
        if (ui_hit(326, UI_MENU_H + 4, 26, 26, lx, ly)) { n->find_open = false; n->find.focus = false; }
        return;
    }
    if (ev == 1) { if (ly < text_y(n) - 2 || ly >= n->ch - STATH) return; n->dragging = true; n->find.focus = false; }
    else if (!n->dragging) return;
    int p = pos_at(n, lx, ly), rr, cc;
    ued_rc(n->ed, p, &rr, &cc);
    ued_click(n->ed, rr, cc, ev == 0 || kbd_shift_down());
    scroll_to_caret(n);
}

static void cd_wheel(window_t *w, int dz) {
    cd_t *n = w->priv;
    n->top += dz * 3;
    int max = ued_rows(n->ed) - 1;
    if (n->top > max) n->top = max;
    if (n->top < 0) n->top = 0;
}
static bool cd_poll(window_t *w) {
    cd_t *n = w->priv;
    bool ch = ai_edit_poll(n, n->ed, &n->ai, n->msg, sizeof n->msg);
    if (ch) scroll_to_caret(n);
    return ch;
}
static void cd_resize(window_t *w, int cw, int ch) { cd_t *n = w->priv; n->cw = cw; n->ch = ch; scroll_to_caret(n); }
static void cd_destroy(window_t *w) { cd_t *n = w->priv; ued_free(n->ed); }

window_t *app_code(int x, int y, uint32_t dir, const char *name) {
    window_t *w = kzalloc(sizeof *w);
    cd_t *n = kzalloc(sizeof *n);
    ued_t *ed = ued_new(CAP);
    if (!w || !n || !ed) { kfree(w); kfree(n); ued_free(ed); return NULL; }
    n->ed = ed; n->cw = 700; n->ch = 460; n->dir = dir; n->lg = &L_C;
    n->bar.menus = menus; n->bar.nmenus = 2; n->bar.open = -1; n->bar.hot = -1;
    w->x = x; w->y = y; w->w = n->cw + 2; w->h = n->ch + TITLE_H + 1;
    w->draw = cd_draw; w->key = cd_key; w->mouse = cd_mouse; w->wheel = cd_wheel; w->destroy = cd_destroy; w->poll = cd_poll; w->resize = cd_resize; w->minw = 420; w->minh = 240; w->want_hover = true;
    w->priv = n;
    set_title(w, n);
    if (name) cd_load(w, n, dir, name);
    return w;
}
