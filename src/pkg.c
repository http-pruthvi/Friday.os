#include "kernel.h"

/* Package manager: the Packages app (catalog from /PKGS.TXT, installs on a worker thread so the UI never
 * freezes) and the registry of installed programs (/APPS.TXT, "command|Display Name") that the launcher
 * shows with generated icons.  Catalog line: "name|url|description" (name is the 8.3 file stored in /BIN). */

/* ---------------- installed-app registry ---------------- */
static char reg_cmd[PKG_MAX][16], reg_name[PKG_MAX][24];
static int reg_n;
static bool reg_loaded;

static int read_root(const char *file, char *buf, int max) {
    fs_dirent_t e;
    if (!fs_ready() || !fs_find(fs_root(), file, &e) || e.is_dir || e.size == 0) return 0;
    int n = fs_read_file(e.cluster, e.size, buf, (uint32_t)(max - 1));
    if (n < 0) n = 0;
    buf[n] = 0;
    return n;
}

/* split "a|b|c" lines; returns field count (max 3) */
static int fields(char *line, char **f) {
    int n = 0;
    f[n++] = line;
    for (char *p = line; *p && n < 3; p++) if (*p == '|') { *p = 0; f[n++] = p + 1; }
    return n;
}

void pkg_reload(void) {
    static char buf[2048];
    reg_n = 0; reg_loaded = true;
    int n = read_root("APPS.TXT", buf, sizeof buf);
    for (int i = 0; i < n && reg_n < PKG_MAX; ) {
        char *ln = buf + i;
        while (i < n && buf[i] != '\n') i++;
        buf[i] = 0; i++;
        if (ln[0] == '#' || ln[0] == 0) continue;
        char *cr = ln; while (*cr) { if (*cr == '\r') *cr = 0; cr++; }
        char *f[3];
        if (fields(ln, f) < 2) continue;
        kstrcpy_n(reg_cmd[reg_n], f[0], sizeof reg_cmd[0]);
        kstrcpy_n(reg_name[reg_n], f[1], sizeof reg_name[0]);
        reg_n++;
    }
}
int pkg_count(void) { if (!reg_loaded) pkg_reload(); return reg_n; }
const char *pkg_cmd(int i) { return reg_cmd[i]; }
const char *pkg_title(int i) { return reg_name[i]; }
void pkg_run(int i) {
    if (i < 0 || i >= reg_n) return;
    window_t *w = app_terminal_cmd(240, BAR_H + 80, reg_cmd[i]);
    if (w) { wm_open(w); w->app = APP_TERMINAL; }
}

static bool reg_has(const char *cmd) { for (int i = 0; i < pkg_count(); i++) if (!kstrcmp(reg_cmd[i], cmd)) return true; return false; }

static void reg_add(const char *cmd, const char *title) {
    if (reg_has(cmd) || reg_n >= PKG_MAX) return;
    kstrcpy_n(reg_cmd[reg_n], cmd, sizeof reg_cmd[0]);
    kstrcpy_n(reg_name[reg_n], title, sizeof reg_name[0]);
    reg_n++;
    static char out[PKG_MAX * 48];
    int o = 0;
    for (int i = 0; i < reg_n; i++) o += ksnprintf(out + o, sizeof out - (size_t)o, "%s|%s\n", reg_cmd[i], reg_name[i]);
    sysprot_unlock(1); fs_write_file(fs_root(), "APPS.TXT", out, (uint32_t)o); sysprot_unlock(-1);
}

/* ---------------- background installer ---------------- */
static struct { volatile int state; char name[16], title[24], url[160], msg[80]; } job;      /* 1 running, 2 done, 3 failed */

static void job_fn(void *arg) {
    (void)arg;
    int n = fpkg_get(job.url, job.name, job.msg, sizeof job.msg);
    if (n > 0) { reg_add(job.name, job.title); kstrcpy_n(job.msg, "Installed", sizeof job.msg); job.state = 2; }
    else job.state = 3;
    net_exclusive = false;
    sched_exit_current();
}

static bool job_start(const char *name, const char *title, const char *url) {
    if (job.state == 1) return false;
    kstrcpy_n(job.name, name, sizeof job.name); kstrcpy_n(job.title, title, sizeof job.title); kstrcpy_n(job.url, url, sizeof job.url);
    kstrcpy_n(job.msg, "Downloading...", sizeof job.msg);
    job.state = 1; net_exclusive = true;
    if (sched_spawn("pkg-install", job_fn, NULL, 0, 0, 0, false) < 0) { job.state = 3; net_exclusive = false; kstrcpy_n(job.msg, "No free thread", sizeof job.msg); return false; }
    return true;
}

/* ---------------- Packages window ---------------- */
#define CAT_MAX 12
#define ROW_H 54
#define PW 540
#define PH 420
typedef struct { char name[16], title[24], url[160], desc[64]; } cat_t;
typedef struct { cat_t c[CAT_MAX]; int n; int seen_state; } store_t;

static void store_load(store_t *s) {
    static char buf[4096];
    int n = read_root("PKGS.TXT", buf, sizeof buf);
    s->n = 0;
    for (int i = 0; i < n && s->n < CAT_MAX; ) {
        char *ln = buf + i;
        while (i < n && buf[i] != '\n') i++;
        buf[i] = 0; i++;
        if (ln[0] == '#' || ln[0] == 0) continue;
        for (char *p = ln; *p; p++) if (*p == '\r') *p = 0;
        char *f[3];
        if (fields(ln, f) < 3) continue;
        cat_t *c = &s->c[s->n++];
        kstrcpy_n(c->name, f[0], sizeof c->name);
        kstrcpy_n(c->title, f[0], sizeof c->title);
        for (char *p = c->title; *p; p++) if (*p >= 'A' && *p <= 'Z' && p != c->title) *p += 32;
        kstrcpy_n(c->url, f[1], sizeof c->url);
        kstrcpy_n(c->desc, f[2], sizeof c->desc);
    }
}

bool uapp_icon(int x, int y, int s, const char *name);              /* icons.c */
void pkg_icon(int x, int y, int s, const char *name) {          /* custom icon for known user apps, else generated: hue from the name, first letter */
    if (uapp_icon(x, y, s, name)) return;
    uint32_t h = 2166136261u;
    for (const char *p = name; *p; p++) h = (h ^ (uint8_t)*p) * 16777619u;
    static const uint32_t top[6] = { 0x0064D2FF, 0x0066E08A, 0x00FFB454, 0x00B58CFF, 0x00FF7A8A, 0x0060A5FF };
    static const uint32_t bot[6] = { 0x000A84FF, 0x00128C4A, 0x00D9600B, 0x005E5CE6, 0x00C2255C, 0x00264DB0 };
    int k = (int)(h % 6);
    gfx_shadow(x, y, s, s, s * 10 / 44 + 3, 5, 40);
    gfx_rrect_v(x, y, s, s, s * 10 / 44 + 3, top[k], bot[k], 255);
    char g[2] = { name[0] >= 'a' && name[0] <= 'z' ? (char)(name[0] - 32) : name[0], 0 };
    gfx_text_c(s >= 56 ? &font_big : &font_med, x + s / 2, y + (s >= 56 ? s / 2 - 17 : s / 2 - 12), g, 0x00FFFFFF);
}

static void store_draw(window_t *w, int cx, int cy) {
    store_t *s = w->priv;
    int cw = w->w - 2, ch = w->h - TITLE_H - 1;
    gfx_fill_rect(cx, cy, cw, ch, COL_WIN);
    gfx_text(&font_med, cx + 18, cy + 12, "Packages", COL_INK);
    gfx_text(&font_ui, cx + 18, cy + 38, "Programs from /PKGS.TXT. Installs run in the background.", COL_INK2);
    gfx_fill_rect(cx, cy + 62, cw, 1, COL_LINE);
    if (!s->n) gfx_text(&font_ui, cx + 18, cy + 80, "No catalog found. Put lines like  name|https://url|description  into PKGS.TXT.", COL_INK2);
    for (int i = 0; i < s->n; i++) {
        int y = cy + 64 + i * ROW_H;
        cat_t *c = &s->c[i];
        pkg_icon(cx + 18, y + 8, 38, c->title);
        gfx_text(&font_ui, cx + 68, y + 8, c->title, COL_INK);
        gfx_text(&font_sm, cx + 68, y + 28, c->desc, COL_INK2);
        bool have = reg_has(c->name), busy = job.state == 1 && !kstrcmp(job.name, c->name);
        int bx = cx + cw - 104, by = y + 11;
        if (busy) { gfx_rrect(bx, by, 86, 28, 14, 0x00D9E9FF, 255); gfx_text_c(&font_sm, bx + 43, by + 6, "Working...", COL_BLUE_D); }
        else if (have) { gfx_rrect(bx, by, 86, 28, 14, COL_BLUE, 255); gfx_text_c(&font_sm, bx + 43, by + 6, "Open", 0x00FFFFFF); }
        else { gfx_rrect(bx, by, 86, 28, 14, 0x00E4E6EC, 255); gfx_text_c(&font_sm, bx + 43, by + 6, "Install", COL_BLUE_D); }
        gfx_fill_rect(cx + 68, y + ROW_H - 1, cw - 86, 1, COL_LINE);
    }
    gfx_fill_rect(cx, cy + ch - 28, cw, 28, COL_SIDEBAR);
    gfx_text(&font_sm, cx + 14, cy + ch - 21, job.msg[0] ? job.msg : "Ready", job.state == 3 ? COL_RED : COL_INK2);
}

static void store_mouse(window_t *w, int lx, int ly, int buttons, int ev) {
    store_t *s = w->priv;
    (void)buttons;
    if (ev != 1) return;
    int cw = w->w - 2;
    for (int i = 0; i < s->n; i++) {
        int y = 64 + i * ROW_H;
        if (lx >= cw - 104 && lx < cw - 18 && ly >= y + 11 && ly < y + 39) {
            cat_t *c = &s->c[i];
            if (reg_has(c->name)) { for (int k = 0; k < reg_n; k++) if (!kstrcmp(reg_cmd[k], c->name)) pkg_run(k); }
            else job_start(c->name, c->title, c->url);
        }
    }
}

static bool store_poll(window_t *w) {
    store_t *s = w->priv;
    bool d = job.state != s->seen_state || job.state == 1;
    s->seen_state = job.state;
    if (d && job.state == 1 && (ticks % 20)) return false;      /* repaint the "Working" button now and then */
    return d;
}

window_t *app_store(int x, int y) {
    window_t *w = kzalloc(sizeof *w);
    store_t *s = kzalloc(sizeof *s);
    if (!w || !s) { kfree(w); kfree(s); return NULL; }
    w->x = x; w->y = y; w->w = PW + 2; w->h = PH + TITLE_H + 1;
    kstrcpy_n(w->title, "Packages", sizeof w->title);
    store_load(s);
    w->priv = s; w->draw = store_draw; w->mouse = store_mouse; w->poll = store_poll;
    return w;
}
