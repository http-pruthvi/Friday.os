#include "ui.h"

/* Friday AI: a chat assistant inside the OS.
 *  - ai_query(): one blocking request to any OpenAI-compatible "chat/completions" API over HTTPS (net.c http_post_json + tls.c).
 *  - Chat window (app_ai) runs the request on a worker thread so the desktop never freezes; Terminal `ai <question>` calls it directly.
 *  - Settings live in /AI.CFG on the disk (host=, path=, model=, key=, port=, tls=). The API key is typed once with "/key ..." in the chat and is
 *    never part of the OS image or the git repo.
 *  - The assistant can open apps: when asked, it ends its answer with a line "ACTION: open <app>", which the window turns into wm_launch(). Nothing else. */

#define AI_REQ    14000
#define AI_RESP   20000
#define AI_REPLY  5000
#define HIST_N    8                  /* kept messages (user + assistant), oldest dropped first */
#define HIST_LEN  1200

typedef struct { char host[64], path[96], model[48], key[160], extra[96]; uint16_t port; bool tls; } ai_cfg_t;   /* extra: raw JSON members added to the request, e.g. "reasoning_effort":"none" */
static ai_cfg_t cfg;

static const char SYS[] =
    "You are Friday, the built-in assistant of Friday OS, a 64-bit hobby operating system written in C and NASM by a student called Pruthvi. "
    "The user talks to you in a small window with a plain-text font, so never use markdown, bullets or code fences; answer in at most 6 short lines. "
    "If the user writes Hinglish, answer in Hinglish. "
    "Apps you can open: terminal, files, notepad, browser, paint, photos, music, settings, tasks, writer, sheets, slides, code, packages, breakout. "
    "If the user asks you to open an app, reply with one short sentence and put a last line exactly like: ACTION: open browser";

/* ------------------------------------------------------------------ config */
static int read_root(const char *file, char *buf, int max) {
    fs_dirent_t e;
    if (!fs_ready() || !fs_find(fs_root(), file, &e) || e.is_dir || e.size == 0) return 0;
    int n = fs_read_file(e.cluster, e.size, buf, (uint32_t)(max - 1));
    if (n < 0) n = 0;
    buf[n] = 0;
    return n;
}

static void cfg_load(void) {
    kstrcpy_n(cfg.host, "generativelanguage.googleapis.com", sizeof cfg.host);        /* Gemini's OpenAI-compatible endpoint is the default; any OpenAI-style API works */
    kstrcpy_n(cfg.path, "/v1beta/openai/chat/completions", sizeof cfg.path);
    kstrcpy_n(cfg.model, "gemini-2.5-flash", sizeof cfg.model);
    cfg.key[0] = 0; cfg.extra[0] = 0; cfg.port = 443; cfg.tls = true;
    static char buf[1024];
    int n = read_root("AI.CFG", buf, sizeof buf);
    for (int i = 0; i < n;) {
        char *ln = buf + i;
        while (i < n && buf[i] != '\n') i++;
        buf[i < n ? i++ : i] = 0;
        int l = (int)kstrlen(ln);
        while (l > 0 && (ln[l - 1] == '\r' || ln[l - 1] == ' ')) ln[--l] = 0;
        char *eq = ln;
        while (*eq && *eq != '=') eq++;
        if (!*eq) continue;
        *eq++ = 0;
        if (!kstrcmp(ln, "host")) kstrcpy_n(cfg.host, eq, sizeof cfg.host);
        else if (!kstrcmp(ln, "path")) kstrcpy_n(cfg.path, eq, sizeof cfg.path);
        else if (!kstrcmp(ln, "model")) kstrcpy_n(cfg.model, eq, sizeof cfg.model);
        else if (!kstrcmp(ln, "key")) kstrcpy_n(cfg.key, eq, sizeof cfg.key);
        else if (!kstrcmp(ln, "extra")) kstrcpy_n(cfg.extra, eq, sizeof cfg.extra);
        else if (!kstrcmp(ln, "port")) { int p = 0; while (*eq >= '0' && *eq <= '9') p = p * 10 + (*eq++ - '0'); if (p > 0 && p < 65536) cfg.port = (uint16_t)p; }
        else if (!kstrcmp(ln, "tls")) cfg.tls = *eq != '0';
    }
}

static bool cfg_save(void) {
    static char buf[800];
    int n = ksnprintf(buf, sizeof buf, "host=%s\npath=%s\nmodel=%s\nkey=%s\nextra=%s\nport=%d\ntls=%d\n", cfg.host, cfg.path, cfg.model, cfg.key, cfg.extra, (int)cfg.port, cfg.tls ? 1 : 0);
    return fs_ready() && fs_write_file(fs_root(), "AI.CFG", buf, (uint32_t)n);
}

/* ------------------------------------------------------------------ JSON in / out */
static int jcat(char *o, int n, int max, const char *s) { while (*s && n < max - 1) o[n++] = *s++; return n; }
static int jesc(char *o, int n, int max, const char *s) {
    for (; *s && n < max - 8; s++) {
        unsigned char c = (unsigned char)*s;
        if (c == '"' || c == '\\') { o[n++] = '\\'; o[n++] = (char)c; }
        else if (c == '\n') { o[n++] = '\\'; o[n++] = 'n'; }
        else if (c < 32) o[n++] = ' ';
        else o[n++] = (char)c;
    }
    return n;
}

static char map_cp(uint32_t cp, char *extra) {                    /* the font is ASCII: common typography becomes its ASCII twin */
    *extra = 0;
    if (cp < 0x80) return (char)cp;
    switch (cp) {
    case 0xA0: return ' ';
    case 0x2018: case 0x2019: return '\'';
    case 0x201C: case 0x201D: return '"';
    case 0x2013: case 0x2014: return '-';
    case 0x2022: return '*';
    case 0x2026: *extra = '.'; return '.';
    default: return '?';
    }
}

/* p points just after the opening quote; returns the decoded length (NUL-terminated in out) */
static int jdecode(const char *p, char *out, int max) {
    int n = 0;
    while (*p && *p != '"' && n < max - 3) {
        uint32_t cp; char ex;
        unsigned char c = (unsigned char)*p;
        if (c == '\\') {
            p++;
            switch (*p) {
            case 'n': cp = '\n'; p++; break;
            case 't': cp = ' '; p++; break;
            case 'r': p++; continue;
            case 'b': case 'f': p++; continue;
            case 'u': {
                cp = 0; p++;
                for (int k = 0; k < 4 && *p; k++, p++) { char h = *p; cp = cp * 16 + (uint32_t)(h >= '0' && h <= '9' ? h - '0' : (h | 32) >= 'a' && (h | 32) <= 'f' ? (h | 32) - 'a' + 10 : 0); }
                if (cp >= 0xD800 && cp < 0xE000) cp = '?';
                break;
            }
            case 0: continue;
            default: cp = (unsigned char)*p++; break;               /* \" \\ \/ */
            }
        } else if (c < 0x80) { cp = c; p++; }
        else {                                                      /* UTF-8 sequence */
            int len = c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : 2;
            cp = len == 4 ? (c & 7u) : len == 3 ? (c & 15u) : (c & 31u);
            p++;
            for (int k = 1; k < len && ((unsigned char)*p & 0xC0) == 0x80; k++, p++) cp = (cp << 6) | ((unsigned char)*p & 63u);
        }
        char m = map_cp(cp, &ex);
        out[n++] = m;
        if (ex) { out[n++] = '.'; out[n++] = '.'; }
    }
    out[n] = 0;
    return n;
}

static const char *jfind(const char *b, const char *key) {         /* "key": "<string>" -> pointer after the opening quote, else NULL */
    int kl = (int)kstrlen(key);
    for (const char *p = b; *p; p++) {
        if (*p != '"' || kstrncmp(p + 1, key, (size_t)kl) || p[1 + kl] != '"') continue;
        const char *q = p + 2 + kl;
        while (*q == ' ' || *q == ':' || *q == '\n') q++;
        if (*q == '"') return q + 1;
    }
    return NULL;
}

static bool has(const char *h, const char *n) {
    int nl = (int)kstrlen(n);
    for (; *h; h++) if (!kstrncmp(h, n, (size_t)nl)) return true;
    return false;
}

void ai_status(char *out, int n) { cfg_load(); ksnprintf(out, (size_t)n, "AI: %s%s  model %s  key %s  tls %s", cfg.host, cfg.path, cfg.model, cfg.key[0] ? "set" : "NOT set", cfg.tls ? "on" : "off"); }

/* ------------------------------------------------------------------ one request */
static struct { bool user; char text[HIST_LEN]; } hist[HIST_N];
static int hist_n;
static char req_buf[AI_REQ], resp_buf[AI_RESP];
static volatile bool in_flight;

static void hist_add(bool user, const char *t) {
    if (hist_n == HIST_N) { for (int i = 2; i < HIST_N; i++) hist[i - 2] = hist[i]; hist_n -= 2; }
    hist[hist_n].user = user;
    kstrcpy_n(hist[hist_n].text, t, HIST_LEN);
    hist_n++;
}

void ai_forget(void) { hist_n = 0; }

/* returns true with the answer in out, or false with a readable error in out */
bool ai_query(const char *q, char *out, int outmax) {
    if (in_flight) { kstrcpy_n(out, "Still busy with the previous question.", (size_t)outmax); return false; }
    cfg_load();
    if (!cfg.key[0]) { kstrcpy_n(out, "No API key yet. Type  /key YOUR_KEY  here (free key: aistudio.google.com, or any OpenAI-compatible service).", (size_t)outmax); return false; }
    if (!net.ip) { kstrcpy_n(out, "No network. Check that the VM has an Intel PRO/1000 adapter set to NAT or Bridged.", (size_t)outmax); return false; }
    in_flight = true;

    int n = 0, m = (int)sizeof req_buf;
    n = jcat(req_buf, n, m, "{\"model\":\""); n = jesc(req_buf, n, m, cfg.model);
    n = jcat(req_buf, n, m, "\",\"max_tokens\":2000,");     /* thinking models spend part of this on reasoning before the visible answer */
    if (cfg.extra[0]) { n = jcat(req_buf, n, m, cfg.extra); n = jcat(req_buf, n, m, ","); }
    n = jcat(req_buf, n, m, "\"messages\":[{\"role\":\"system\",\"content\":\""); n = jesc(req_buf, n, m, SYS); n = jcat(req_buf, n, m, "\"}");
    for (int i = 0; i < hist_n; i++) {
        n = jcat(req_buf, n, m, hist[i].user ? ",{\"role\":\"user\",\"content\":\"" : ",{\"role\":\"assistant\",\"content\":\"");
        n = jesc(req_buf, n, m, hist[i].text); n = jcat(req_buf, n, m, "\"}");
    }
    n = jcat(req_buf, n, m, ",{\"role\":\"user\",\"content\":\""); n = jesc(req_buf, n, m, q); n = jcat(req_buf, n, m, "\"}]}");
    req_buf[n] = 0;

    char extra[200];
    ksnprintf(extra, sizeof extra, "Authorization: Bearer %s\r\n", cfg.key);
    int status = 0;
    int r = http_post_json(cfg.host, cfg.port, cfg.path, extra, req_buf, resp_buf, (int)sizeof resp_buf, &status, cfg.tls);
    bool ok = false;
    if (r < 0) {
        const char *why = r == -1 ? "could not find" : r == -2 ? "could not connect to" : r == -5 ? "secure connection failed to" : "bad answer from";
        ksnprintf(out, (size_t)outmax, "Network error: %s %s%s%s", why, cfg.host, r == -5 && tls_err[0] ? " - " : "", r == -5 ? tls_err : "");
    } else if (status == 200) {
        const char *s = jfind(resp_buf, "content");
        if (s && jdecode(s, out, outmax) > 0) { ok = true; hist_add(true, q); hist_add(false, out); }
        else if (has(resp_buf, "\"finish_reason\":\"length\"") || has(resp_buf, "\"finish_reason\": \"length\""))
            kstrcpy_n(out, "The model ran out of tokens while thinking and gave no text. Use a non-thinking model (/model NAME) or turn thinking off (/extra \"reasoning_effort\":\"none\" for Gemini).", (size_t)outmax);
        else kstrcpy_n(out, "The AI answered with no text (it may have blocked the request).", (size_t)outmax);
    } else {
        const char *s = jfind(resp_buf, "message");
        char msg[200];
        if (s) jdecode(s, msg, sizeof msg); else msg[0] = 0;
        ksnprintf(out, (size_t)outmax, "AI service error (HTTP %d)%s%s", status, msg[0] ? ": " : "", msg);
        if (status == 401 || status == 403) { size_t l = kstrlen(out); ksnprintf(out + l, (size_t)outmax - l, "  Check the key with /key.");}
    }
    in_flight = false;
    return ok;
}

/* ------------------------------------------------------------------ background job for the window */
static struct { volatile int state; const void *owner; char q[3600]; char reply[AI_REPLY]; } job;           /* 1 running, 2 answered, 3 failed */

static void job_fn(void *arg) {
    (void)arg;
    job.state = ai_query(job.q, job.reply, (int)sizeof job.reply) ? 2 : 3;
    net_exclusive = false;
    sched_exit_current();
}

static bool job_start(const char *q) {
    if (job.state == 1 || in_flight) return false;
    job.owner = NULL;
    kstrcpy_n(job.q, q, sizeof job.q);
    job.reply[0] = 0;
    job.state = 1; net_exclusive = true;
    if (sched_spawn("ai-net", job_fn, NULL, 0, 0, 0, false) < 0) { job.state = 3; net_exclusive = false; kstrcpy_n(job.reply, "No free thread.", sizeof job.reply); return false; }
    return true;
}

/* other apps (Notepad: Ctrl+J) use the same background job: start with their own pointer as owner, poll until it answers */
bool ai_async_start(const void *owner, const char *prompt) {
    if (!job_start(prompt)) return false;
    job.owner = owner;
    return true;
}
int ai_async_poll(const void *owner, char *out, int max) {      /* 0 still working, 1 answer in out, -1 error text in out, 2 nothing running for this owner */
    if (job.owner != owner || job.state == 0) return 2;
    if (job.state == 1) return 0;
    kstrcpy_n(out, job.reply, (size_t)max);
    int r = job.state == 2 ? 1 : -1;
    job.state = 0; job.owner = NULL;
    return r;
}

/* Shared "Ask Friday AI" (Ctrl+J) for the text editors (Notepad, Code): the selection - or the whole text - goes out, the answer replaces the selection /
 * is appended, and Ctrl+Z undoes it. Fences (```) the model may add around code are removed. */
void ai_edit_ask(const void *owner, ued_t *e, ai_edit_t *st, bool code, char *msg, int msgmax) {
    if (st->wait) { kstrcpy_n(msg, "AI is busy...", (size_t)msgmax); return; }
    static char prompt[3700];
    int sa, sb; bool sel = ued_selection(e, &sa, &sb);
    if (!sel) { sa = 0; sb = e->len; }
    if (sb - sa > 2500) sb = sa + 2500;
    if (sb <= sa) { kstrcpy_n(msg, code ? "write some code or a comment first" : "write something first", (size_t)msgmax); return; }
    int pl = ksnprintf(prompt, sizeof prompt, code
        ? "The user is in a code editor and sent you the text below. If it is an instruction or a comment describing what they want, write the code; if it is code, fix or improve it. Reply with only the resulting code (comments are fine), no markdown fences, no commentary.\n---\n"
        : "The user is in a plain-text editor and sent you the text below. If it is an instruction or a question, answer it; if it is draft text, improve it. Reply with only the resulting text, no commentary.\n---\n");
    memcpy(prompt + pl, e->buf + sa, (size_t)(sb - sa)); prompt[pl + sb - sa] = 0;
    for (char *c = prompt + pl; *c; c++) if ((unsigned char)*c >= 127) *c = '?';
    if (ai_async_start(owner, prompt)) { st->wait = true; st->sel = sel; st->a = sa; st->b = sb; kstrcpy_n(msg, "asking Friday AI...", (size_t)msgmax); }
    else kstrcpy_n(msg, "AI busy / not set up", (size_t)msgmax);
}

bool ai_edit_poll(const void *owner, ued_t *e, ai_edit_t *st, char *msg, int msgmax) {      /* true when something changed (redraw) */
    if (!st->wait) return false;
    static char out[AI_REPLY];
    int r = ai_async_poll(owner, out, (int)sizeof out);
    if (r == 0) return false;
    st->wait = false;
    if (r == 2) { kstrcpy_n(msg, "AI request lost", (size_t)msgmax); return true; }
    if (r < 0) { kstrcpy_n(msg, "AI error (see Friday AI app)", (size_t)msgmax); notify("Friday AI", out); return true; }
    int w = 0;                                                         /* drop ``` fence lines */
    for (char *p = out; *p;) {
        char *nl = p; while (*nl && *nl != '\n') nl++;
        bool fence = !kstrncmp(p, "```", 3);
        if (!fence) { memmove(out + w, p, (size_t)(nl - p)); w += (int)(nl - p); if (*nl) out[w++] = '\n'; }
        p = *nl ? nl + 1 : nl;
    }
    while (w > 0 && out[w - 1] == '\n') w--;
    out[w] = 0;
    if (st->sel) { int a = st->a < e->len ? st->a : e->len, b = st->b < e->len ? st->b : e->len; e->anchor = a; e->caret = b; }
    else { e->anchor = e->caret = e->len; ued_insert(e, "\n\n", 2); }
    ued_insert(e, out, w);
    kstrcpy_n(msg, "AI answer inserted (Ctrl+Z undoes)", (size_t)msgmax);
    return true;
}

/* ------------------------------------------------------------------ chat window */
#define TXCAP  16000
#define INH    44
#define MAXLN  700

typedef struct { const char *p; int len; uint8_t kind; } line_t;
enum { K_USER = 1, K_BOT, K_ERR, K_NOTE };

typedef struct {
    char tx[TXCAP]; int txn;               /* entries: [kind][text...][0] */
    char in[240]; int inl;
    int back;                              /* lines scrolled up from the bottom */
    int cw, ch;
    bool waiting, voice;                   /* voice: the pending question was spoken, so the answer is spoken back */
    line_t ln[MAXLN]; int nln;
} ai_t;

static void tx_add(ai_t *a, int kind, const char *text) {
    int l = (int)kstrlen(text);
    if (l > TXCAP / 2) l = TXCAP / 2;
    while (a->txn + l + 2 > TXCAP) {                                  /* forget the oldest entry */
        int e = 1;
        while (e < a->txn && a->tx[e]) e++;
        e++;
        memmove(a->tx, a->tx + e, (size_t)(a->txn - e));
        a->txn -= e;
    }
    a->tx[a->txn++] = (char)kind;
    memcpy(a->tx + a->txn, text, (size_t)l);
    a->txn += l;
    a->tx[a->txn++] = 0;
    a->back = 0;
}

static void ln_push(ai_t *a, const char *p, int len, int kind) {
    if (a->nln == MAXLN) { memmove(a->ln, a->ln + 1, sizeof(line_t) * (MAXLN - 1)); a->nln--; }
    a->ln[a->nln].p = p; a->ln[a->nln].len = len; a->ln[a->nln].kind = (uint8_t)kind; a->nln++;
}

static void layout(ai_t *a, int cols) {
    a->nln = 0;
    for (int i = 0; i < a->txn;) {
        int kind = (unsigned char)a->tx[i++];
        const char *p = a->tx + i;
        int tl = (int)kstrlen(p);
        i += tl + 1;
        if (tl == 0) { ln_push(a, p, 0, kind); continue; }
        while (*p) {
            if (*p == '\n') { ln_push(a, p, 0, kind); p++; continue; }
            int len = 0;
            while (p[len] && p[len] != '\n' && len < cols) len++;
            int brk = len;
            if (p[len] && p[len] != '\n') {                           /* mid-word: back up to the last space */
                int s = len;
                while (s > 0 && p[s] != ' ') s--;
                if (s > 0) brk = s;
            }
            ln_push(a, p, brk, kind);
            p += brk;
            while (*p == ' ') p++;
            if (*p == '\n') p++;
        }
    }
}

static int app_by_name(const char *n) {
    static const struct { const char *name; int app; } t[] = {
        { "terminal", APP_TERMINAL }, { "files", APP_FILES }, { "notepad", APP_NOTEPAD }, { "browser", APP_BROWSER }, { "paint", APP_PAINT },
        { "photos", APP_PHOTOS }, { "music", APP_PLAYER }, { "settings", APP_SETTINGS }, { "tasks", APP_TASKS }, { "writer", APP_WRITER },
        { "sheets", APP_SHEETS }, { "slides", APP_SLIDES }, { "code", APP_CODE }, { "packages", APP_STORE }, { "breakout", APP_BREAKOUT },
    };
    for (unsigned i = 0; i < sizeof t / sizeof t[0]; i++) {
        const char *a = t[i].name, *b = n;
        while (*a && (*a | 32) == (*b | 32)) { a++; b++; }
        if (!*a && (!*b || *b == ' ' || *b == '\n' || *b == '\r')) return t[i].app;
    }
    return -1;
}

static void got_reply(ai_t *a, bool ok, char *text) {
    char *act = NULL;                                                  /* a last line "ACTION: open <app>" is executed and hidden */
    for (char *p = text; *p; p++) if ((p == text || p[-1] == '\n') && !kstrncmp(p, "ACTION: open ", 13)) act = p;
    int app = -1;
    if (ok && act) { app = app_by_name(act + 13); *act = 0; int l = (int)kstrlen(text); while (l > 0 && (text[l - 1] == '\n' || text[l - 1] == ' ')) text[--l] = 0; }
    if (text[0] || app < 0) tx_add(a, ok ? K_BOT : K_ERR, ok ? text : text);
    if (app >= 0) wm_launch(app);
}

static void ask_full(ai_t *a, const char *shown, const char *q, bool voice) {
    char line[300];
    if (job.state == 1) { tx_add(a, K_NOTE, "Wait for the answer first..."); return; }
    ksnprintf(line, sizeof line, "You: %s%s", voice ? "(voice) " : "", shown);
    tx_add(a, K_USER, line);
    if (job_start(q)) { a->waiting = true; a->voice = voice; } else tx_add(a, K_ERR, job.reply[0] ? job.reply : "Busy, try again in a moment.");
}

static void ask(ai_t *a, const char *q, bool voice) { ask_full(a, q, q, voice); }

static char vq[256]; static volatile bool vq_set;
void ai_voice_ask(const char *q) {
    kstrcpy_n(vq, q, sizeof vq); vq_set = true;
    if (!wm_app_windows(APP_AI)) wm_launch(APP_AI);
}

static void submit(ai_t *a) {
    char *q = a->in;
    while (*q == ' ') q++;
    if (!*q) return;
    char line[260];
    if (q[0] == '/') {
        if (!kstrncmp(q, "/key ", 5)) {
            const char *k = q + 5; while (*k == ' ') k++;
            cfg_load(); kstrcpy_n(cfg.key, k, sizeof cfg.key);
            tx_add(a, K_NOTE, cfg_save() ? "Key saved to AI.CFG on the disk. Ask me something!" : "Could not write AI.CFG (is the disk writable?)");
        } else if (!kstrncmp(q, "/model ", 7)) {
            const char *k = q + 7; while (*k == ' ') k++;
            cfg_load(); kstrcpy_n(cfg.model, k, sizeof cfg.model);
            tx_add(a, K_NOTE, cfg_save() ? "Model saved." : "Could not write AI.CFG");
        } else if (!kstrncmp(q, "/extra", 6)) {
            const char *k = q + 6; while (*k == ' ') k++;
            cfg_load(); kstrcpy_n(cfg.extra, kstrcmp(k, "off") ? k : "", sizeof cfg.extra);
            tx_add(a, K_NOTE, cfg_save() ? (cfg.extra[0] ? "Extra request fields saved." : "Extra request fields removed.") : "Could not write AI.CFG");
        } else if (!kstrncmp(q, "/file ", 6) || !kstrcmp(q, "/crash")) {
            /* the AI reads a file of this OS: /file NAME [question] or /crash (explain the saved panic report) */
            bool crash = !kstrcmp(q, "/crash");
            char name[16]; const char *rest = q + 6; int nl = 0;
            if (crash) kstrcpy_n(name, "CRASH.TXT", sizeof name);
            else { while (*rest == ' ') rest++; while (rest[nl] && rest[nl] != ' ' && nl < 14) { name[nl] = rest[nl]; nl++; } name[nl] = 0; rest += nl; while (*rest == ' ') rest++; }
            static char fbuf[2800];
            int n = name[0] ? read_root(name, fbuf, sizeof fbuf) : 0;
            if (n <= 0) tx_add(a, K_ERR, crash ? "No CRASH.TXT yet (on the panic screen press S to save it)." : "Could not read that file (root folder only, 8.3 name, e.g. /file README.TXT).");
            else {
                for (int i = 0; i < n; i++) if ((unsigned char)fbuf[i] >= 127 || (fbuf[i] < 32 && fbuf[i] != '\n')) fbuf[i] = fbuf[i] == '\t' ? ' ' : '?';
                static char full[3600];
                ksnprintf(full, sizeof full, "Here is the file %s from my Friday OS disk:\n%s\n--- end of file ---\n%s", name, fbuf,
                          crash ? "This is a crash report of my own kernel. Explain the most likely cause in simple words and what I should check next." : *rest ? rest : "Explain what this file is.");
                ksnprintf(line, sizeof line, "%s%s%s", crash ? "/crash" : "/file ", crash ? "" : name, crash || !*rest ? "" : " ...");
                ask_full(a, line, full, false);
            }
        } else if (!kstrcmp(q, "/clear")) { a->txn = 0; ai_forget(); a->back = 0; }
        else if (!kstrcmp(q, "/config")) {
            cfg_load();
            ksnprintf(line, sizeof line, "host %s  model %s  key %s  (edit AI.CFG for host/path to use another service)", cfg.host, cfg.model, cfg.key[0] ? "set" : "NOT set");
            tx_add(a, K_NOTE, line);
        } else tx_add(a, K_NOTE, "/key KEY   save your API key\n/model NAME   choose the model\n/extra JSON-FIELDS | off   add raw fields to every request\n/file NAME [question]   AI reads a file from the root folder\n/crash   explain the saved panic report (CRASH.TXT)\n/config   show settings\n/clear   forget this chat");
        a->inl = 0; a->in[0] = 0;
        return;
    }
    ask(a, q, false);
    a->inl = 0; a->in[0] = 0;
}

static void ai_draw(window_t *w, int cx, int cy) {
    ai_t *a = w->priv;
    int rows = (a->ch - INH) / 16, cols = (a->cw - 20) / 8;
    if (rows < 1) rows = 1;
    if (cols < 8) cols = 8;
    gfx_fill_rect(cx, cy, a->cw, a->ch, COL_WIN);
    layout(a, cols);
    int total = a->nln + (a->waiting ? 1 : 0);
    int maxback = total > rows ? total - rows : 0;
    if (a->back > maxback) a->back = maxback;
    int first = total - rows - a->back;
    if (first < 0) first = 0;
    for (int r = 0; r < rows && first + r < total; r++) {
        int li = first + r, py = cy + 6 + r * 16;
        if (li >= a->nln) {
            static const char *dots[] = { "Friday is thinking", "Friday is thinking.", "Friday is thinking..", "Friday is thinking..." };
            gfx_text(&font_ui, cx + 10, py, dots[(ticks / 40) & 3], COL_INK2);
            continue;
        }
        line_t *l = &a->ln[li];
        uint32_t col = l->kind == K_USER ? COL_ACC : l->kind == K_ERR ? COL_ORANGE : l->kind == K_NOTE ? COL_INK2 : COL_INK;
        for (int i = 0; i < l->len && i < cols; i++) gfx_draw_char(cx + 10 + i * 8, py, l->p[i], col, GFX_TRANSPARENT);
    }
    if (a->nln == 0 && !a->waiting) {
        gfx_text(&font_ui, cx + 10, cy + 8, "Friday AI - ask anything, or say \"open browser\".", COL_INK2);
        gfx_text(&font_ui, cx + 10, cy + 30, "First time: type  /key YOUR_API_KEY   (/help for commands)", COL_INK2);
    }

    int by = cy + a->ch - INH;                                          /* input bar */
    gfx_fill_rect(cx, by, a->cw, INH, COL_SIDEBAR);
    gfx_fill_rect(cx, by, a->cw, 1, COL_LINE);
    int fx = cx + 8, fw = a->cw - 16 - 72;
    gfx_rrect(fx, by + 7, fw, 30, 6, 0x00FFFFFF, 255);
    int vis = (fw - 16) / 8, off = a->inl > vis ? a->inl - vis : 0;
    for (int i = off; i < a->inl; i++) gfx_draw_char(fx + 8 + (i - off) * 8, by + 14, a->in[i], 0x00202020, GFX_TRANSPARENT);
    if ((ticks / 50) % 2 == 0) gfx_fill_rect(fx + 8 + (a->inl - off) * 8, by + 13, 2, 16, COL_ACC);
    ui_button(cx + a->cw - 72, by + 7, 64, 30, "Send", true, false);
}

static void ai_key(window_t *w, int ch) {
    ai_t *a = w->priv;
    if (ch & KEY_CTRL) {                                               /* Ctrl+V: paste (first line only; handy for a long API key) */
        if ((ch & 0xFF) == 'v') { int n; const char *t = clip_get(&n); for (int i = 0; i < n && t[i] != '\n' && t[i] != '\r'; i++) if (t[i] >= 32 && t[i] < 127 && a->inl < (int)sizeof a->in - 1) { a->in[a->inl++] = t[i]; a->in[a->inl] = 0; } }
        return;
    }
    if (ch == '\n') { submit(a); return; }
    if (ch == '\b') { if (a->inl > 0) a->in[--a->inl] = 0; return; }
    if (ch >= 32 && ch < 127 && a->inl < (int)sizeof a->in - 1) { a->in[a->inl++] = (char)ch; a->in[a->inl] = 0; }
}

static void ai_mouse(window_t *w, int lx, int ly, int buttons, int ev) {
    ai_t *a = w->priv;
    if (ev == 1 && (buttons & 1) && ui_hit(a->cw - 72, a->ch - INH + 7, 64, 30, lx, ly)) submit(a);
}

static void ai_wheel(window_t *w, int dz) { ai_t *a = w->priv; a->back -= dz * 3; if (a->back < 0) a->back = 0; }

static bool ai_poll(window_t *w) {
    ai_t *a = w->priv;
    if (vq_set && !a->waiting && job.state != 1) { vq_set = false; ask(a, vq, true); return true; }
    if (!a->waiting) { w->animate = false; return false; }
    w->animate = true;
    if (job.state == 2 || job.state == 3) {
        bool ok = job.state == 2;
        job.state = 0;
        a->waiting = false; w->animate = false;
        got_reply(a, ok, job.reply);
        if (a->voice) { friday_say(job.reply); a->voice = false; }
        return true;
    }
    return false;
}

static void ai_resize(window_t *w, int cw, int ch) { ai_t *a = w->priv; a->cw = cw; a->ch = ch; }

window_t *app_ai(int x, int y) {
    window_t *w = kzalloc(sizeof *w);
    ai_t *a = kzalloc(sizeof *a);
    if (!w || !a) { kfree(w); kfree(a); return NULL; }
    a->cw = 520; a->ch = 400;
    w->x = x; w->y = y; w->w = a->cw + 2; w->h = a->ch + TITLE_H + 1;
    kstrcpy_n(w->title, "Friday AI", sizeof w->title);
    w->draw = ai_draw; w->key = ai_key; w->mouse = ai_mouse; w->wheel = ai_wheel; w->poll = ai_poll; w->resize = ai_resize; w->minw = 320; w->minh = 220;
    w->priv = a;
    return w;
}
