#include "kernel.h"
#include "image.h"

/* Browser: text-mode web browser. Fetches http:// pages (redirects, chunked), reads file:NAME from the
 * disk, parses HTML into positioned words (headings, links, lists, bold, pre) and lets you click links.
 * https:// needs TLS, which is not implemented yet - the page says so. */

#define BW      (b->cw)
#define BH      (b->ch)
#define TOOL_H  38
#define STAT_H  20
#define SBW     10
#define PAGE_Y  TOOL_H
#define PAGE_H  (BH - TOOL_H - STAT_H)
#define MAXW    (BW - SBW - 24)
#define PAGECAP 65536
#define POOLCAP 65536
#define MAXWORDS 6000
#define MAXLINKS 300
#define HREFCAP  16384
#define HIST     16
#define URLCAP   200
#define MAXIMG   8
#define IMGBUF   (3u << 20)
#define IMG_MAXW (MAXW - 40)
#define IMG_MAXH 640

enum { F_UI, F_UB, F_MED, F_BIG, F_SM };
#define WF_LINK 1
#define WF_HR   2
#define WF_IMG  4

typedef struct { int16_t x, w, h; int32_t y; uint8_t font, flags; int16_t link; uint32_t off; } word_t;
typedef struct { char url[URLCAP]; uint32_t *px; int w, h, state; } img_t;     /* state 0 todo, 1 loading, 2 ready, 3 failed */

typedef struct {
    int cw, ch;                                  /* content size (resizable) */
    bool isText;
    char *page, *pool, *hrefs, *imgbuf;
    img_t img[MAXIMG]; int nimg, job, jobImg, htmlLen; bool isHtml;
    word_t *words;
    int nwords, poolLen, hrefLen, nlinks;
    uint32_t linkOff[MAXLINKS];
    int docH, scroll;
    char url[URLCAP];
    char edit[URLCAP];
    bool editing;
    char hist[HIST][URLCAP];
    int hn, hpos;
    char status[80];
    char title[32];
    bool pending, seen, started;
    volatile bool running, done;
    bool ok, isFile;
    int len;
    char errT[40], errM[120], finalUrl[URLCAP];
    int hover;
    /* layout state */
    int cx, cy, lineh, indent, curFont, bold, link, pre, listDepth;
} br_t;

static const font_t *fnt(int f) {
    switch (f) { case F_UB: return &font_ub; case F_MED: return &font_med; case F_BIG: return &font_big; case F_SM: return &font_sm; default: return &font_ui; }
}

/* ---------------- layout ---------------- */

static void lay_newline(br_t *b) {
    if (b->cx > b->indent) { b->cy += b->lineh; b->cx = b->indent; }
    b->lineh = 18;
}
static void lay_blank(br_t *b) {
    lay_newline(b);
    if (b->cy > 0 && b->nwords) b->cy += 8;
}

static void lay_word(br_t *b, const char *s, int len, int flags) {
    if (b->nwords >= MAXWORDS || b->poolLen + len + 1 >= POOLCAP || len <= 0) return;
    int font = b->curFont;
    if (b->bold && font == F_UI) font = F_UB;
    memcpy(b->pool + b->poolLen, s, (size_t)len);
    b->pool[b->poolLen + len] = 0;
    int w = gfx_text_w(fnt(font), b->pool + b->poolLen);
    if (b->cx > b->indent && b->cx + w > MAXW && !b->pre) { b->cy += b->lineh; b->cx = b->indent; b->lineh = 18; }
    int h = fnt(font)->height + 5;
    if (h > b->lineh) b->lineh = h;
    word_t *wd = &b->words[b->nwords++];
    wd->x = (int16_t)(b->cx + 12); wd->w = (int16_t)w; wd->h = (int16_t)(fnt(font)->height + 4); wd->y = b->cy; wd->font = (uint8_t)font;
    wd->flags = (uint8_t)(flags | (b->link >= 0 ? WF_LINK : 0));
    wd->link = (int16_t)b->link; wd->off = (uint32_t)b->poolLen;
    b->poolLen += len + 1;
    b->cx += w + 5;
}

static int get_attr(const char *t, int n, const char *name, char *out, int max) {
    int nl = (int)kstrlen(name);
    for (int i = 0; i + nl < n; i++) {
        if (t[i] != ' ' && t[i] != '\t' && t[i] != '\n') continue;
        int j = i + 1, k = 0;
        while (k < nl && j + k < n && (t[j + k] | 32) == name[k]) k++;
        if (k < nl || t[j + k] != '=') continue;
        j += k + 1;
        char q = 0;
        if (j < n && (t[j] == '"' || t[j] == '\'')) q = t[j++];
        int o = 0;
        while (j < n && o < max - 1 && (q ? t[j] != q : (t[j] != ' ' && t[j] != '>'))) out[o++] = t[j++];
        out[o] = 0;
        return o;
    }
    return -1;
}

static bool tag_is(const char *nm, const char *want) { return kstrcmp(nm, want) == 0; }

static int utf8_map(const uint8_t *s, int *adv) {
    if (s[0] == 0xE2 && s[1] == 0x80) {
        *adv = 3;
        switch (s[2]) { case 0x98: case 0x99: return '\''; case 0x9C: case 0x9D: return '"'; case 0x93: case 0x94: return '-'; case 0xA2: return '*'; case 0xA6: return '.'; }
        return '?';
    }
    *adv = s[0] >= 0xF0 ? 4 : s[0] >= 0xE0 ? 3 : s[0] >= 0xC0 ? 2 : 1;
    return s[0] == 0xC2 && s[1] == 0xA0 ? ' ' : '?';
}

static void resolve_url(const char *base, const char *href, char *out, int max);

static int img_slot(br_t *b, const char *url) {
    if (kstrncmp(url, "http://", 7) && kstrncmp(url, "https://", 8) && kstrncmp(url, "file:", 5)) return -1;
    for (int i = 0; i < b->nimg; i++) if (!kstrcmp(b->img[i].url, url)) return i;
    if (b->nimg >= MAXIMG) return -1;
    img_t *im = &b->img[b->nimg];
    kstrcpy_n(im->url, url, sizeof im->url);
    im->px = NULL; im->w = im->h = im->state = 0;
    return b->nimg++;
}

static void lay_image(br_t *b, int ix) {
    lay_newline(b);
    if (b->nwords >= MAXWORDS) return;
    img_t *im = &b->img[ix];
    word_t *wd = &b->words[b->nwords++];
    wd->x = (int16_t)(12 + b->indent); wd->w = (int16_t)im->w; wd->h = (int16_t)im->h; wd->y = b->cy;
    wd->font = 0; wd->flags = (uint8_t)(WF_IMG | (b->link >= 0 ? WF_LINK : 0)); wd->link = (int16_t)b->link; wd->off = (uint32_t)ix;
    b->cy += im->h + 6; b->cx = b->indent; b->lineh = 18;
}

static void parse_html(br_t *b, const char *h, int n) {
    b->nwords = b->poolLen = b->hrefLen = b->nlinks = 0;
    b->cx = b->indent = 0; b->cy = 0; b->lineh = 18; b->curFont = F_UI;
    b->bold = 0; b->link = -1; b->pre = 0; b->listDepth = 0; b->title[0] = 0;
    bool skip = false, in_title = false;
    char word[64]; int wl = 0;
    char ttl[32]; int tl = 0;
    int i = 0;

#define FLUSH() do { if (wl) { lay_word(b, word, wl, 0); wl = 0; } } while (0)

    while (i < n) {
        unsigned char c = (unsigned char)h[i];
        if (c == '<') {
            if (!kstrncmp(h + i, "<!--", 4)) {
                i += 4;
                while (i + 2 < n && kstrncmp(h + i, "-->", 3)) i++;
                i += 3; continue;
            }
            int e = i + 1; char q = 0;
            while (e < n && (q || h[e] != '>')) { if (q) { if (h[e] == q) q = 0; } else if (h[e] == '"' || h[e] == '\'') q = h[e]; e++; }
            const char *t = h + i + 1; int tn = e - i - 1;
            bool closing = tn > 0 && t[0] == '/';
            if (closing) { t++; tn--; }
            char nm[12]; int k = 0;
            while (k < tn && k < 11 && t[k] != ' ' && t[k] != '/' && t[k] != '\n' && t[k] != '\t' && t[k] != '\r') { nm[k] = (char)(t[k] >= 'A' && t[k] <= 'Z' ? t[k] + 32 : t[k]); k++; }
            nm[k] = 0;
            i = e + 1;
            if (nm[0] == '!') continue;
            FLUSH();
            if (tag_is(nm, "script") || tag_is(nm, "style")) {
                if (!closing) {                                  /* jump to matching close tag */
                    while (i + 8 < n && !(h[i] == '<' && h[i + 1] == '/' && (h[i + 2] | 32) == nm[0] && (h[i + 3] | 32) == nm[1])) i++;
                    while (i < n && h[i] != '>') i++;
                    i++;
                }
                continue;
            }
            if (tag_is(nm, "title")) { in_title = !closing; if (closing) { ttl[tl] = 0; kstrcpy_n(b->title, ttl, sizeof b->title); } continue; }
            if (tag_is(nm, "b") || tag_is(nm, "strong")) { b->bold += closing ? (b->bold ? -1 : 0) : 1; continue; }
            if (tag_is(nm, "a")) {
                if (closing) { b->link = -1; continue; }
                char href[160];
                if (get_attr(t, tn, "href", href, sizeof href) > 0 && b->nlinks < MAXLINKS && b->hrefLen + (int)kstrlen(href) + 1 < HREFCAP) {
                    b->linkOff[b->nlinks] = (uint32_t)b->hrefLen;
                    kstrcpy_n(b->hrefs + b->hrefLen, href, sizeof href);
                    b->hrefLen += (int)kstrlen(href) + 1;
                    b->link = b->nlinks++;
                }
                continue;
            }
            if (nm[0] == 'h' && nm[1] >= '1' && nm[1] <= '6' && !nm[2]) {
                lay_blank(b);
                b->curFont = closing ? F_UI : nm[1] == '1' ? F_BIG : nm[1] == '2' ? F_MED : F_UB;
                if (!closing) b->lineh = fnt(b->curFont)->height + 5;
                continue;
            }
            if (tag_is(nm, "pre")) { lay_blank(b); b->pre = !closing; if (closing) lay_blank(b); continue; }
            if (tag_is(nm, "ul") || tag_is(nm, "ol")) {
                lay_newline(b);
                if (closing) { if (b->listDepth) b->listDepth--; } else b->listDepth++;
                b->indent = b->listDepth * 18; b->cx = b->indent;
                if (!closing || !b->listDepth) lay_blank(b);
                continue;
            }
            if (tag_is(nm, "li")) {
                if (closing) continue;
                lay_newline(b);
                int sv = b->link; b->link = -1;
                b->cx = b->indent - 12 > 0 ? b->indent - 12 : 0;
                lay_word(b, "*", 1, 0);
                b->cx = b->indent;
                b->link = sv;
                continue;
            }
            if (tag_is(nm, "br")) { lay_newline(b); continue; }
            if (tag_is(nm, "hr")) {
                lay_newline(b);
                if (b->nwords < MAXWORDS) { word_t *wd = &b->words[b->nwords++]; wd->x = 12; wd->w = MAXW; wd->h = 1; wd->y = b->cy + 4; wd->font = 0; wd->flags = WF_HR; wd->link = -1; wd->off = 0; }
                b->cy += 12;
                continue;
            }
            if (tag_is(nm, "img")) {
                char alt[48], src[160];
                if (get_attr(t, tn, "src", src, sizeof src) > 0) {
                    char full[URLCAP];
                    resolve_url(b->url, src, full, sizeof full);
                    int ix = img_slot(b, full);
                    if (ix >= 0 && b->img[ix].state == 2) { lay_image(b, ix); continue; }
                }
                if (get_attr(t, tn, "alt", alt, sizeof alt) <= 0) kstrcpy_n(alt, "image", sizeof alt);
                char tmp[56]; ksnprintf(tmp, sizeof tmp, "[%s]", alt);
                lay_word(b, tmp, (int)kstrlen(tmp), 0);
                continue;
            }
            if (tag_is(nm, "td") || tag_is(nm, "th")) { if (!closing) b->cx += 14; continue; }
            if (tag_is(nm, "p") || tag_is(nm, "blockquote") || tag_is(nm, "table") || tag_is(nm, "dl")) { lay_blank(b); continue; }
            if (tag_is(nm, "div") || tag_is(nm, "tr") || tag_is(nm, "section") || tag_is(nm, "article") || tag_is(nm, "header") ||
                tag_is(nm, "footer") || tag_is(nm, "nav") || tag_is(nm, "form") || tag_is(nm, "dt") || tag_is(nm, "dd") || tag_is(nm, "center")) { lay_newline(b); continue; }
            continue;
        }
        if (skip) { i++; continue; }
        /* text */
        int ch;
        if (c == '&') {
            int j = i + 1, v = -1;
            if (j < n && h[j] == '#') {
                int num = 0; j++;
                while (j < n && h[j] >= '0' && h[j] <= '9') num = num * 10 + (h[j++] - '0');
                v = num < 127 && num >= 32 ? num : num == 8217 || num == 8216 ? '\'' : num == 8211 || num == 8212 ? '-' : '?';
            } else {
                const char *names[] = { "amp;", "lt;", "gt;", "quot;", "nbsp;", "apos;", "copy;", "mdash;", "ndash;", "hellip;" };
                const int vals[]    = { '&',    '<',   '>',   '"',     ' ',      '\'',     'c',     '-',       '-',       '.' };
                for (int k = 0; k < 10; k++) { int L = (int)kstrlen(names[k]); if (!kstrncmp(h + j, names[k], (size_t)L)) { v = vals[k]; j += L; break; } }
            }
            if (v >= 0) { if (j < n && h[j] == ';' && h[j - 1] != ';') j++; ch = v; i = j; goto have; }
            { int j2 = i + 1; while (j2 < n && j2 - i < 9 && ((h[j2] | 32) >= 'a' && (h[j2] | 32) <= 'z')) j2++;
              if (j2 < n && h[j2] == ';' && j2 > i + 1) { ch = '?'; i = j2 + 1; goto have; } }
            ch = '&'; i++;
        } else if (c >= 0x80) {
            int adv; ch = utf8_map((const uint8_t *)h + i, &adv); i += adv;
        } else { ch = c; i++; }
    have:
        if (in_title) { if (tl < 30 && ch >= 32) ttl[tl++] = (char)ch; continue; }
        if (b->pre) {
            if (ch == '\n') { FLUSH(); lay_newline(b); }
            else if (ch == '\r') {}
            else if (ch == '\t') { FLUSH(); b->cx += 28; }
            else if (ch == ' ') { FLUSH(); b->cx += 6; }
            else if (wl < 62) word[wl++] = (char)ch;
            continue;
        }
        if (ch == ' ' || ch == '\n' || ch == '\r' || ch == '\t') { FLUSH(); continue; }
        if (wl < 62) word[wl++] = (char)ch;
        if (wl >= 62) FLUSH();
    }
    FLUSH();
    lay_newline(b);
    b->docH = b->cy + 20;
#undef FLUSH
}

static void parse_text(br_t *b, const char *s, int n) {      /* plain text: one pre block */
    char *tmp = b->pool;                                      /* reuse not possible; just wrap as pre html-less */
    (void)tmp;
    b->nwords = b->poolLen = b->hrefLen = b->nlinks = 0;
    b->cx = b->indent = 0; b->cy = 0; b->lineh = 18; b->curFont = F_UI; b->bold = 0; b->link = -1; b->pre = 1; b->title[0] = 0;
    char word[64]; int wl = 0;
    for (int i = 0; i < n; i++) {
        char c = s[i];
        if (c == '\n') { if (wl) { lay_word(b, word, wl, 0); wl = 0; } lay_newline(b); }
        else if (c == '\r') {}
        else if (c == '\t') { if (wl) { lay_word(b, word, wl, 0); wl = 0; } b->cx += 28; }
        else if (c == ' ') { if (wl) { lay_word(b, word, wl, 0); wl = 0; } b->cx += 6; }
        else if ((unsigned char)c >= 32 && (unsigned char)c < 127) { word[wl++] = c; if (wl >= 62) { lay_word(b, word, wl, 0); wl = 0; } }
    }
    if (wl) lay_word(b, word, wl, 0);
    lay_newline(b);
    b->docH = b->cy + 20;
}

/* ---------------- navigation ---------------- */

static void show_html(br_t *b, const char *html) {
    int n = (int)kstrlen(html);
    if (n >= PAGECAP) n = PAGECAP - 1;
    memcpy(b->page, html, (size_t)n); b->page[n] = 0;
    b->isHtml = true; b->isText = false; b->htmlLen = n;
    parse_html(b, b->page, n); b->scroll = 0;
}

static void home_page(br_t *b) {
    char h[1400], ip[20] = "none";
    if (net.bound) net_ip_str(net.ip, ip);
    ksnprintf(h, sizeof h,
        "<h1>Friday Browser</h1><p>A small text-mode browser built into Friday OS. Type a URL above and press Enter.</p>"
        "<h2>Network</h2><ul><li>Status: %s</li><li>IP address: %s</li></ul>"
        "<h2>Try</h2><ul><li><a href=\"http://10.0.2.2:8000/\">http://10.0.2.2:8000/</a> - the host machine (VirtualBox NAT)</li>"
        "<li><a href=\"http://example.com/\">http://example.com/</a></li>"
        "<li><a href=\"file:README.TXT\">file:README.TXT</a> - a file from the disk</li></ul>"
        "<hr><p>HTTPS works (TLS 1.2, server certificates are not verified yet). Backspace = back, Up/Down/PageUp/PageDown or the wheel scroll.</p>",
        net.bound ? "online" : "waiting for DHCP", ip);
    show_html(b, h);
    kstrcpy_n(b->title, "Home", sizeof b->title);
}

static void error_page(br_t *b, const char *title, const char *msg) {
    char h[400];
    ksnprintf(h, sizeof h, "<h1>%s</h1><p>%s</p><p>URL: %s</p>", title, msg, b->url);
    show_html(b, h);
    kstrcpy_n(b->title, title, sizeof b->title);
}

static bool looks_html(const char *s, int n) {
    int lim = n < 1024 ? n : 1024;
    for (int i = 0; i < lim; i++) if (s[i] == '<' && (s[i + 1] == '!' || s[i + 1] == 'h' || s[i + 1] == 'H' || s[i + 1] == 'p' || s[i + 1] == 'b' || s[i + 1] == 'd' || s[i + 1] == 'u' || s[i + 1] == 'a' || s[i + 1] == 't')) return true;
    return false;
}

static bool split_url(const char *u, char *host, int hmax, uint16_t *port, char *path, int pmax, bool *tls) {
    *tls = false;
    if (!kstrncmp(u, "https://", 8)) { *tls = true; u += 8; }
    else if (!kstrncmp(u, "http://", 7)) u += 7;
    else return false;
    int i = 0;
    while (*u && *u != '/' && *u != ':' && i < hmax - 1) host[i++] = *u++;
    host[i] = 0;
    *port = *tls ? 443 : 80;
    if (*u == ':') { u++; int p = 0; while (*u >= '0' && *u <= '9') p = p * 10 + (*u++ - '0'); *port = (uint16_t)(p ? p : (*tls ? 443 : 80)); }
    kstrcpy_n(path, *u ? u : "/", (size_t)pmax);
    return host[0] != 0;
}

static void resolve_url(const char *base, const char *href, char *out, int max) {
    if (!kstrncmp(href, "http://", 7) || !kstrncmp(href, "https://", 8) || !kstrncmp(href, "file:", 5) || !kstrncmp(href, "about:", 6)) { kstrcpy_n(out, href, (size_t)max); return; }
    if (!kstrncmp(base, "file:", 5)) { ksnprintf(out, (size_t)max, "file:%s", href); return; }
    char origin[URLCAP]; kstrcpy_n(origin, base, sizeof origin);
    int sl = 0, i = 0;
    for (; origin[i]; i++) if (origin[i] == '/' && ++sl == 3) break;      /* origin = scheme://host[:port] */
    int ol = i; origin[ol] = 0;
    if (href[0] == '/' && href[1] == '/') { ksnprintf(out, (size_t)max, "http:%s", href); return; }
    if (href[0] == '/') { ksnprintf(out, (size_t)max, "%s%s", origin, href); return; }
    int last = (int)kstrlen(base);
    while (last > ol && base[last - 1] != '/') last--;
    if (last <= ol) { ksnprintf(out, (size_t)max, "%s/%s", origin, href); return; }
    char dir[URLCAP]; kstrcpy_n(dir, base, sizeof dir); dir[last] = 0;
    ksnprintf(out, (size_t)max, "%s%s", dir, href);
}

/* The network part runs in a kernel thread so the desktop keeps moving; parsing happens back in poll(). */
static volatile int fetch_busy;

static void fail(br_t *b, const char *t, const char *m) { b->ok = false; kstrcpy_n(b->errT, t, sizeof b->errT); kstrcpy_n(b->errM, m, sizeof b->errM); }

static void fetch_worker(void *arg) {
    br_t *b = arg;
    char url[URLCAP]; kstrcpy_n(url, b->job ? b->img[b->jobImg].url : b->url, sizeof url);
    char *dst = b->job ? b->imgbuf : b->page;
    int cap = b->job ? (int)IMGBUF : PAGECAP;
    b->ok = false; b->len = 0; b->isFile = false;
    for (int hop = 0; hop < 5; hop++) {
        char host[64], path[160]; uint16_t port; int status = 0; bool tls = false;
        if (!split_url(url, host, sizeof host, &port, path, sizeof path, &tls)) { fail(b, "Bad address", "Use an address like http://host/path."); goto out; }
        if (!net.bound) { fail(b, "No network", "The network is not connected (no IP address yet)."); goto out; }
        ksnprintf(b->status, sizeof b->status, b->job ? "Loading image from %s..." : "Connecting to %s...", host);
        int n = http_get_ex(host, port, path, dst, cap, &status, tls);
        if (n < 0) { fail(b, "Cannot load page", n == -1 ? "DNS lookup failed." : n == -2 ? "Connection failed or timed out." : n == -5 ? (tls_err[0] ? tls_err : "The secure (TLS) handshake failed.") : "The server sent an invalid response."); goto out; }
        if ((status == 301 || status == 302 || status == 303 || status == 307 || status == 308) && http_location[0]) {
            char loc[URLCAP]; resolve_url(url, http_location, loc, sizeof loc);
            kstrcpy_n(url, loc, sizeof url);
            continue;
        }
        if (status >= 400) { char m[40]; ksnprintf(m, sizeof m, "Server returned HTTP %d.", status); fail(b, "Page error", m); goto out; }
        b->ok = true; b->len = n;
        goto out;
    }
    fail(b, "Too many redirects", "The server kept redirecting.");
out:
    kstrcpy_n(b->finalUrl, url, sizeof b->finalUrl);
    net_exclusive = false;
    fetch_busy = 0;
    b->done = true;
    b->running = false;
    sched_exit_current();
}

static void free_images(br_t *b) {
    for (int i = 0; i < b->nimg; i++) { kfree(b->img[i].px); b->img[i].px = NULL; }
    b->nimg = 0;
}

static void finish_fetch(br_t *b, window_t *w) {
    b->pending = false; b->done = false;
    free_images(b);
    b->isHtml = false;
    kstrcpy_n(b->url, b->finalUrl, sizeof b->url);
    if (b->ok) {
        b->page[b->len] = 0;
        if (looks_html(b->page, b->len)) { b->isHtml = true; b->htmlLen = b->len; parse_html(b, b->page, b->len); } else { b->isText = true; b->htmlLen = b->len; parse_text(b, b->page, b->len); }
        b->scroll = 0;
        if (!b->title[0]) { char host[64]; uint16_t p; char pa[8]; bool tl; if (split_url(b->url, host, sizeof host, &p, pa, sizeof pa, &tl)) kstrcpy_n(b->title, host, sizeof b->title); }
    } else error_page(b, b->errT, b->errM);
    b->status[0] = 0;
    ksnprintf(w->title, sizeof w->title, "Browser - %s", b->title[0] ? b->title : "page");
    kstrcpy_n(b->edit, b->url, sizeof b->edit);
}

static void start_fetch(br_t *b, window_t *w) {
    char url[URLCAP]; kstrcpy_n(url, b->url, sizeof url);
    if (!kstrcmp(url, "about:home") || !url[0]) { b->pending = false; free_images(b); b->isHtml = b->isText = false; home_page(b); ksnprintf(w->title, sizeof w->title, "Browser - Home"); return; }
    if (!kstrncmp(url, "file:", 5)) {
        b->pending = false; free_images(b); b->isHtml = b->isText = false;
        fs_dirent_t e;
        if (fs_ready() && fs_find(fs_root(), url + 5, &e) && !e.is_dir) {
            int got = fs_read_file(e.cluster, e.size, b->page, PAGECAP - 1);
            if (got < 0) got = 0;
            b->page[got] = 0;
            int L = (int)kstrlen(url);
            if (looks_html(b->page, got) && !(L > 4 && !kstrcmp(url + L - 4, ".TXT"))) { b->isHtml = true; b->htmlLen = got; parse_html(b, b->page, got); } else { b->isText = true; b->htmlLen = got; parse_text(b, b->page, got); }
            b->scroll = 0;
            if (!b->title[0]) kstrcpy_n(b->title, url + 5, sizeof b->title);
        } else error_page(b, "File not found", "No such file on the Friday disk.");
        ksnprintf(w->title, sizeof w->title, "Browser - %s", b->title[0] ? b->title : "file");
        kstrcpy_n(b->edit, b->url, sizeof b->edit);
        return;
    }
    if (fetch_busy) { b->pending = false; free_images(b); error_page(b, "Network busy", "Another page is still loading. Try again in a moment."); return; }
    fetch_busy = 1; net_exclusive = true;
    b->running = true; b->done = false; b->job = 0;
    if (sched_spawn("browser-net", fetch_worker, b, 0, 0, 0, false) < 0) { b->running = false; net_exclusive = false; fetch_busy = 0; b->pending = false; error_page(b, "Out of threads", "Could not start the network worker."); }
}

/* ---- inline images: downloaded one at a time after the page is shown, then the page is laid out again ---- */
static void load_img(br_t *b, int ix, const uint8_t *buf, size_t n) {
    img_t *im = &b->img[ix];
    uint32_t *px; int w, h;
    im->state = 3;
    if (!img_decode(buf, n, &px, &w, &h)) return;
    int nw = w, nh = h;
    if (nw > IMG_MAXW) { nh = nh * IMG_MAXW / nw; nw = IMG_MAXW; }
    if (nh > IMG_MAXH) { nw = nw * IMG_MAXH / nh; nh = IMG_MAXH; }
    if (nw < 1) nw = 1;
    if (nh < 1) nh = 1;
    if (nw != w || nh != h) {
        uint32_t *sp = kmalloc((size_t)nw * nh * 4);
        if (!sp) { kfree(px); return; }
        for (int y = 0; y < nh; y++) for (int x = 0; x < nw; x++) sp[y * nw + x] = px[(y * h / nh) * w + x * w / nw];
        kfree(px); px = sp;
    }
    im->px = px; im->w = nw; im->h = nh; im->state = 2;
}

static void relayout(br_t *b) {
    if (b->isHtml) parse_html(b, b->page, b->htmlLen);
    else if (b->isText) parse_text(b, b->page, b->htmlLen);
}

static bool next_image(br_t *b) {
    bool changed = false;
    if (b->running || b->pending || !b->imgbuf) return false;
    for (int i = 0; i < b->nimg; i++) {
        img_t *im = &b->img[i];
        if (im->state != 0) continue;
        if (!kstrncmp(im->url, "file:", 5)) {
            fs_dirent_t e;
            im->state = 3;
            if (fs_ready() && fs_find(fs_root(), im->url + 5, &e) && !e.is_dir && e.size < IMGBUF) {
                int got = fs_read_file(e.cluster, e.size, b->imgbuf, IMGBUF);
                if (got > 0) load_img(b, i, (const uint8_t *)b->imgbuf, (size_t)got);
            }
            if (im->state == 2) { relayout(b); changed = true; }
            continue;
        }
        if (fetch_busy) return changed;
        im->state = 1; b->jobImg = i; b->job = 1;
        fetch_busy = 1; net_exclusive = true;
        b->running = true; b->done = false;
        if (sched_spawn("browser-img", fetch_worker, b, 0, 0, 0, false) < 0) { b->running = false; net_exclusive = false; fetch_busy = 0; im->state = 3; }
        return changed;
    }
    return changed;
}

static void finish_image(br_t *b) {
    b->done = false;
    int i = b->jobImg;
    b->status[0] = 0;
    if (b->ok && b->len > 0) load_img(b, i, (const uint8_t *)b->imgbuf, (size_t)b->len); else b->img[i].state = 3;
    b->job = 0;
    if (b->img[i].state == 2) relayout(b);
}

static void go(br_t *b, const char *url, bool push) {
    char u[URLCAP];
    if (b->running) return;                                   /* a load is in flight: ignore until it finishes */
    kstrcpy_n(u, url, sizeof u);
    if (!u[0]) kstrcpy_n(u, "about:home", sizeof u);
    else if (kstrncmp(u, "http://", 7) && kstrncmp(u, "https://", 8) && kstrncmp(u, "file:", 5) && kstrncmp(u, "about:", 6)) {
        char t[URLCAP]; ksnprintf(t, sizeof t, "http://%s", u); kstrcpy_n(u, t, sizeof u);
        int sl = 0; for (int i = 0; u[i]; i++) if (u[i] == '/') sl++;
        if (sl == 2) { int L = (int)kstrlen(u); if (L < URLCAP - 2) { u[L] = '/'; u[L + 1] = 0; } }
    }
    kstrcpy_n(b->url, u, sizeof b->url);
    kstrcpy_n(b->edit, u, sizeof b->edit);
    if (push) {
        if (b->hn && b->hpos < b->hn - 1) b->hn = b->hpos + 1;
        if (b->hn == HIST) { for (int i = 1; i < HIST; i++) kstrcpy_n(b->hist[i - 1], b->hist[i], URLCAP); b->hn--; }
        kstrcpy_n(b->hist[b->hn], u, URLCAP); b->hpos = b->hn++;
    }
    b->editing = false;
    b->pending = true; b->seen = false; b->started = false;
}

static void go_back(br_t *b) {
    if (b->hpos > 0) { b->hpos--; go(b, b->hist[b->hpos], false); }
}

/* ---------------- window hooks ---------------- */

static void clamp_scroll(br_t *b) {
    int max = b->docH - PAGE_H; if (max < 0) max = 0;
    if (b->scroll > max) b->scroll = max;
    if (b->scroll < 0) b->scroll = 0;
}

static int word_at(br_t *b, int lx, int ly) {
    if (ly < PAGE_Y || ly >= PAGE_Y + PAGE_H) return -1;
    int py = ly - PAGE_Y + b->scroll;
    for (int i = 0; i < b->nwords; i++) {
        word_t *wd = &b->words[i];
        if (!(wd->flags & WF_LINK)) continue;
        int h = wd->h;
        if (lx >= wd->x && lx < wd->x + wd->w && py >= wd->y && py < wd->y + h) return i;
    }
    return -1;
}

static void br_draw(window_t *w, int cx, int cy) {
    br_t *b = w->priv;
    gfx_fill_rect(cx, cy, BW, BH, 0x00FFFFFF);
    if (b->pending) b->seen = true;
    clamp_scroll(b);

    if (b->pending) {
        gfx_text(&font_med, cx + 24, cy + PAGE_Y + 30, "Loading...", COL_INK2);
        gfx_text(&font_ui, cx + 24, cy + PAGE_Y + 60, b->url, COL_INK2);
    } else {
        for (int i = 0; i < b->nwords; i++) {
            word_t *wd = &b->words[i];
            int sy = wd->y - b->scroll;
            int h = wd->h;
            if (sy + h < 0 || sy > PAGE_H) continue;
            int dx = cx + wd->x, dy = cy + PAGE_Y + sy;
            if (wd->flags & WF_IMG) {
                img_t *im = &b->img[wd->off];
                if (im->px) for (int r = 0; r < im->h; r++) { int yy = sy + r; if (yy >= 0 && yy < PAGE_H) gfx_blit(dx, cy + PAGE_Y + yy, im->w, 1, im->px + (size_t)r * im->w); }
                continue;
            }
            if (wd->flags & WF_HR) { gfx_fill_rect(dx, dy, wd->w, 1, COL_LINE); continue; }
            bool lk = wd->flags & WF_LINK;
            gfx_text(fnt(wd->font), dx, dy, b->pool + wd->off, lk ? (i == b->hover ? COL_BLUE_D : COL_BLUE) : COL_INK);
            if (lk) gfx_fill_rect(dx, dy + fnt(wd->font)->height + 1, wd->w, 1, COL_BLUE);
        }
        /* scrollbar */
        int tx = cx + BW - SBW, ty = cy + PAGE_Y;
        gfx_fill_rect(tx, ty, SBW, PAGE_H, 0x00F0F1F4);
        if (b->docH > PAGE_H) {
            int th = PAGE_H * PAGE_H / b->docH; if (th < 24) th = 24;
            int range = PAGE_H - th, max = b->docH - PAGE_H;
            gfx_rrect(tx + 1, ty + (max ? range * b->scroll / max : 0), SBW - 2, th, 4, 0x00B4B8C2, 255);
        }
    }

    /* toolbar (drawn after the page so partially scrolled words are hidden) */
    gfx_fill_rect(cx, cy, BW, TOOL_H, COL_SIDEBAR);
    gfx_fill_rect(cx, cy + TOOL_H - 1, BW, 1, COL_LINE);
    gfx_rrect(cx + 8, cy + 7, 26, 24, 7, b->hpos > 0 ? COL_BLUE : COL_LINE, 255);
    gfx_text_c(&font_ub, cx + 21, cy + 11, "<", 0x00FFFFFF);
    gfx_rrect(cx + 40, cy + 7, 26, 24, 7, COL_BLUE, 255);
    gfx_text_c(&font_ub, cx + 53, cy + 11, "R", 0x00FFFFFF);
    int ux = cx + 74, uw = BW - 74 - 62;
    gfx_rrect(ux, cy + 6, uw, 26, 13, 0x00FFFFFF, 255);
    gfx_rrect_border(ux, cy + 6, uw, 26, 13, b->editing ? COL_BLUE : COL_LINE, 255);
    const char *shown = b->editing ? b->edit : (b->pending ? b->url : b->url);
    int tx2 = gfx_text(&font_ui, ux + 12, cy + 12, shown[0] ? shown : "about:home", COL_INK);
    if (b->editing && (ticks / 50) % 2 == 0) gfx_fill_rect(tx2 + 1, cy + 11, 2, 15, COL_BLUE);
    gfx_rrect(cx + BW - 54, cy + 7, 46, 24, 7, COL_GREEN, 255);
    gfx_text_c(&font_ub, cx + BW - 31, cy + 11, "Go", 0x00FFFFFF);

    /* status bar */
    gfx_fill_rect(cx, cy + BH - STAT_H, BW, STAT_H, COL_SIDEBAR);
    gfx_fill_rect(cx, cy + BH - STAT_H, BW, 1, COL_LINE);
    char st[100];
    if (b->status[0]) kstrcpy_n(st, b->status, sizeof st);
    else if (b->hover >= 0 && b->words[b->hover].link >= 0) kstrcpy_n(st, b->hrefs + b->linkOff[b->words[b->hover].link], sizeof st);
    else ksnprintf(st, sizeof st, "%s", b->pending ? "Loading..." : "Done");
    gfx_text(&font_sm, cx + 10, cy + BH - STAT_H + 4, st, COL_INK2);
}

static void br_key(window_t *w, int ch) {
    br_t *b = w->priv;
    if (b->editing) {
        int L = (int)kstrlen(b->edit);
        if (ch == '\n') go(b, b->edit, true);
        else if (ch == 27) { b->editing = false; kstrcpy_n(b->edit, b->url, sizeof b->edit); }
        else if (ch == '\b') { if (L) b->edit[L - 1] = 0; }
        else if (ch >= 32 && ch < 127 && L < URLCAP - 1) { b->edit[L] = (char)ch; b->edit[L + 1] = 0; }
        return;
    }
    switch (ch) {
    case KEY_UP:   b->scroll -= 40; break;
    case KEY_DOWN: b->scroll += 40; break;
    case KEY_PGUP: b->scroll -= PAGE_H - 30; break;
    case KEY_PGDN: case ' ': b->scroll += PAGE_H - 30; break;
    case KEY_HOME: b->scroll = 0; break;
    case KEY_END:  b->scroll = b->docH; break;
    case '\b':     go_back(b); break;
    case 'r':      go(b, b->url, false); break;
    case '\n': case '/': b->editing = true; break;
    default:
        if (ch >= 33 && ch < 127) { b->editing = true; b->edit[0] = 0; br_key(w, ch); }
    }
    clamp_scroll(b);
}

static void br_mouse(window_t *w, int lx, int ly, int buttons, int ev) {
    br_t *b = w->priv;
    (void)buttons;
    b->hover = word_at(b, lx, ly);
    if (ev != 1) return;
    if (ly < TOOL_H) {
        if (lx >= 8 && lx < 34) go_back(b);
        else if (lx >= 40 && lx < 66) go(b, b->url, false);
        else if (lx >= BW - 54) go(b, b->edit, true);
        else if (lx >= 74) { b->editing = true; kstrcpy_n(b->edit, b->url, sizeof b->edit); }
        return;
    }
    if (lx >= BW - SBW && ly >= PAGE_Y && ly < PAGE_Y + PAGE_H) {
        int max = b->docH - PAGE_H;
        if (max > 0) b->scroll = max * (ly - PAGE_Y) / PAGE_H;
        clamp_scroll(b);
        return;
    }
    b->editing = false;
    if (b->hover >= 0) {
        int l = b->words[b->hover].link;
        const char *href = b->hrefs + b->linkOff[l];
        if (href[0] == '#' || !kstrncmp(href, "mailto:", 7) || !kstrncmp(href, "javascript:", 11)) return;
        char full[URLCAP];
        resolve_url(b->url, href, full, sizeof full);
        go(b, full, true);
    }
}

static void br_wheel(window_t *w, int dz) {
    br_t *b = w->priv;
    b->scroll += dz * 48;
    clamp_scroll(b);
}

static bool br_poll(window_t *w) {
    br_t *b = w->priv;
    bool ch = false;
    if (b->pending && b->seen && !b->started && !b->running) { b->started = true; start_fetch(b, w); ch = !b->pending; }
    if (b->done) { if (b->job) finish_image(b); else finish_fetch(b, w); ch = true; }
    if (!b->pending && !b->running && next_image(b)) ch = true;
    if (b->running && (ticks % 25 == 0)) ch = true;               /* keep the status text fresh */
    return ch;
}

static void br_resize(window_t *w, int cw, int ch) {
    br_t *b = w->priv;
    b->cw = cw; b->ch = ch;
    if (!b->pending) { relayout(b); clamp_scroll(b); }
}

static void br_destroy(window_t *w) {
    br_t *b = w->priv;
    for (int i = 0; i < 1500 && b->running; i++) sched_sleep_ms(10);   /* let the worker finish before freeing its buffers */
    free_images(b);
    kfree(b->page); kfree(b->pool); kfree(b->hrefs); kfree(b->words); kfree(b->imgbuf);
}

window_t *app_browser(int x, int y, const char *url) {
    window_t *w = kzalloc(sizeof *w);
    br_t *b = kzalloc(sizeof *b);
    if (!w || !b) { kfree(w); kfree(b); return NULL; }
    b->page = kzalloc(PAGECAP); b->pool = kzalloc(POOLCAP); b->hrefs = kzalloc(HREFCAP);
    b->words = kzalloc(sizeof(word_t) * MAXWORDS);
    b->imgbuf = kmalloc(IMGBUF);
    if (!b->page || !b->pool || !b->hrefs || !b->words) { kfree(b->page); kfree(b->pool); kfree(b->hrefs); kfree(b->words); kfree(b); kfree(w); return NULL; }
    b->hover = -1; b->cw = 760; b->ch = 520;
    w->x = x; w->y = y; w->w = BW + 2; w->h = BH + TITLE_H + 1;
    kstrcpy_n(w->title, "Browser", sizeof w->title);
    w->draw = br_draw; w->key = br_key; w->mouse = br_mouse; w->wheel = br_wheel; w->poll = br_poll; w->destroy = br_destroy; w->resize = br_resize; w->minw = 420; w->minh = 300;
    w->priv = b;
    go(b, url ? url : "about:home", true);
    return w;
}
