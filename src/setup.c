#include "kernel.h"

/* Setup app. Two modes share one wizard:
 *  - INSTALLER (launcher "Installer"): pick another disk, personalise, erase + copy Friday OS onto it (engine: install.c)
 *  - FIRST BOOT (opens once, until /SYSTEM.CFG has setup=1): personalise THIS system; every choice is applied live. */

enum { M_INSTALL, M_FIRST };
enum { S_WELCOME, S_DISK, S_USER, S_LOOK, S_REGION, S_CONFIRM, S_PROGRESS, S_DONE };
enum { F_NAME, F_PW, F_PW2 };
enum { A_NEXT = 1, A_BACK, A_SKIP, A_DISK, A_FIELD, A_DARK, A_ACCENT, A_WP, A_TZM, A_TZP, A_KBD, A_REFRESH, A_GO, A_CLOSE, A_RESTART };

#define W_W 760
#define W_H 520
#define MAXH 40
#define MAXD 8

typedef struct { int x, y, w, h, id, v; } hit_t;
typedef struct {
    int mode, step, field;
    char name[24], pw[33], pw2[33];
    int wp, accent, dark, tz, kbd;
    int nd, dsk[MAXD], dsel;
    hit_t h[MAXH]; int nh, ox, oy;
    char err[64];
} su_t;

static void reg(su_t *s, int x, int y, int w, int h, int id, int v) {
    if (s->nh < MAXH) s->h[s->nh++] = (hit_t){ x - s->ox, y - s->oy, w, h, id, v };
}

static int btn(su_t *s, int x, int y, int w, const char *t, int id, int v, int kind) {   /* kind 0 plain, 1 primary, 2 danger, 3 disabled */
    uint32_t bg = kind == 1 ? COL_ACC : kind == 2 ? 0x00D93025 : COL_PILL, fg = kind == 1 || kind == 2 ? COL_TXT_W : kind == 3 ? COL_INK2 : COL_INK;
    gfx_rrect(x, y, w, 32, 9, bg, 255);
    if (kind == 0 || kind == 3) gfx_rrect_border(x, y, w, 32, 9, 0x00000000, 40);
    gfx_text(&font_ui, x + (w - gfx_text_w(&font_ui, t)) / 2, y + 8, t, fg);
    if (kind != 3) reg(s, x, y, w, 32, id, v);
    return x + w;
}

static void field(su_t *s, int x, int y, int w, const char *label, const char *val, bool mask, int which) {
    gfx_text(&font_ui, x, y, label, COL_INK2);
    gfx_rrect(x, y + 20, w, 36, 9, COL_PILL, 255);
    gfx_rrect_border(x, y + 20, w, 36, 9, s->field == which ? COL_ACC : 0x00000000, s->field == which ? 255 : 45);
    char t[34]; int n = 0;
    if (mask) { for (; val[n] && n < 32; n++) t[n] = '*'; t[n] = 0; } else kstrcpy_n(t, val, sizeof t);
    int ex = gfx_text(&font_ui, x + 12, y + 29, t, COL_INK);
    if (s->field == which && (ticks / 50) % 2 == 0) gfx_fill_rect(ex + 1, y + 28, 2, 18, COL_INK);
    reg(s, x, y + 20, w, 36, A_FIELD, which);
}

static void apply_live(su_t *s) {                          /* first-boot mode: preview every choice at once */
    if (s->mode != M_FIRST) return;
    theme.accent = s->accent; theme.dark_mode = s->dark; theme_apply();
    tz_min = s->tz; kbd_set_layout(s->kbd);
    wm_damage_all();
}

static void tzstr(int tz, char *o, int n) { int a = tz < 0 ? -tz : tz; ksnprintf(o, (size_t)n, "UTC%c%d:%02d", tz < 0 ? '-' : '+', a / 60, a % 60); }

static const int order_inst[] = { S_WELCOME, S_DISK, S_USER, S_LOOK, S_REGION, S_CONFIRM, S_PROGRESS, S_DONE };
static const int order_first[] = { S_WELCOME, S_USER, S_LOOK, S_REGION, S_DONE };
static const int *order(su_t *s, int *n) { if (s->mode == M_FIRST) { *n = 5; return order_first; } *n = 8; return order_inst; }
static int pos(su_t *s) { int n; const int *o = order(s, &n); for (int i = 0; i < n; i++) if (o[i] == s->step) return i; return 0; }

static void refresh_disks(su_t *s) {
    disk_scan(); s->nd = 0; s->dsel = -1;
    for (int i = 0; i < disk_count() && s->nd < MAXD; i++) if (i != disk_boot_index()) s->dsk[s->nd++] = i;
}

static bool valid_user(su_t *s) {
    if (!s->name[0]) { kstrcpy_n(s->err, "Enter a name for this computer's user.", sizeof s->err); return false; }
    if (kstrcmp(s->pw, s->pw2)) { kstrcpy_n(s->err, "The two passwords do not match.", sizeof s->err); return false; }
    s->err[0] = 0; return true;
}

static void finish_first(su_t *s, bool skipped) {
    if (!skipped) {
        kstrcpy_n(theme.user, s->name, sizeof theme.user);
        if (s->pw[0]) lock_write_config(s->pw);
    }
    theme.setup = 1; theme_save(); wm_damage_all();
}

static void go(su_t *s, int d, window_t *w) {
    int n; const int *o = order(s, &n); int p = pos(s) + d;
    if (p < 0 || p >= n) return;
    if (d > 0) {
        if (s->step == S_USER && !valid_user(s)) return;
        if (s->step == S_DISK && s->dsel < 0) { kstrcpy_n(s->err, "Choose a disk first.", sizeof s->err); return; }
    }
    s->err[0] = 0; s->step = o[p];
    if (s->step == S_DISK) refresh_disks(s);
    if (s->step == S_DONE && s->mode == M_FIRST) { finish_first(s, false); kstrcpy_n(w->title, "Welcome", sizeof w->title); }
}

static void start_install(su_t *s) {
    inst_opts_t o; memset(&o, 0, sizeof o);
    kstrcpy_n(o.user, s->name, sizeof o.user); kstrcpy_n(o.password, s->pw, sizeof o.password);
    o.wallpaper = s->wp; o.accent = s->accent; o.tz_min = s->tz; o.kbd = s->kbd; o.dark = s->dark;
    if (inst_begin(s->dsk[s->dsel], &o)) s->step = S_PROGRESS;
    else { kstrcpy_n(s->err, inst_message(), sizeof s->err); s->step = S_DISK; refresh_disks(s); }
}

static const char *const dark_lab[3] = { "Light", "Dark", "Auto" };

static void su_draw(window_t *w, int cx, int cy) {
    su_t *s = w->priv; s->nh = 0; s->ox = cx; s->oy = cy;
    int W = w->w, H = w->h - TITLE_H;
    gfx_fill_rect(cx, cy, W, H, COL_WIN);
    /* progress dots */
    int n; order(s, &n); int p = pos(s);
    for (int i = 0; i < n; i++) gfx_circle(cx + W / 2 - (n - 1) * 8 + i * 16, cy + 22, 3, i <= p ? COL_ACC : COL_LINE, 255);
    int x = cx + 56, y = cy + 56, cw = W - 112;
    const char *title = "", *sub = "";
    char t[64];
    switch (s->step) {
    case S_WELCOME:
        title = s->mode == M_FIRST ? "Welcome to Friday OS" : "Install Friday OS";
        sub = s->mode == M_FIRST ? "Let's make this computer yours. It takes about a minute." : "Copy Friday OS onto another disk, with your own settings.";
        gfx_text(&font_big, x, y, title, COL_INK); gfx_text(&font_ui, x, y + 44, sub, COL_INK2);
        gfx_circle(cx + W / 2, cy + 250, 56, theme.blue, 255); gfx_circle(cx + W / 2, cy + 250, 34, COL_WIN, 255); gfx_circle(cx + W / 2, cy + 250, 14, theme.blue, 255);
        if (s->mode == M_INSTALL) gfx_text(&font_sm, x, cy + H - 118, "The disk you choose will be erased. The disk you started from is never touched.", COL_INK2);
        break;
    case S_DISK:
        gfx_text(&font_big, x, y, "Choose a disk", COL_INK); gfx_text(&font_ui, x, y + 44, "Everything on the selected disk will be erased.", COL_INK2);
        for (int i = 0; i < s->nd; i++) {
            int ry = y + 84 + i * 48, d = s->dsk[i]; uint64_t mb = disk_sectors(d) >> 11;
            gfx_rrect(x, ry, cw, 40, 9, i == s->dsel ? COL_ACC : COL_PILL, i == s->dsel ? 40 : 255);
            gfx_rrect_border(x, ry, cw, 40, 9, i == s->dsel ? COL_ACC : 0x00000000, i == s->dsel ? 255 : 40);
            gfx_circle(x + 24, ry + 20, 8, i == s->dsel ? COL_ACC : COL_INK2, 255); gfx_circle(x + 24, ry + 20, 6, COL_WIN, 255);
            if (i == s->dsel) gfx_circle(x + 24, ry + 20, 4, COL_ACC, 255);
            ksnprintf(t, sizeof t, "%s", disk_name(d)); gfx_text(&font_ui, x + 44, ry + 11, t, COL_INK);
            if (mb >= 1024) ksnprintf(t, sizeof t, "%u.%u GB", (unsigned)(mb / 1024), (unsigned)(mb % 1024 * 10 / 1024)); else ksnprintf(t, sizeof t, "%u MB", (unsigned)mb);
            gfx_text(&font_ui, x + cw - 16 - gfx_text_w(&font_ui, t), ry + 11, t, COL_INK2);
            reg(s, x, ry, cw, 40, A_DISK, i);
        }
        if (!s->nd) gfx_text(&font_ui, x, y + 90, "No other disk found. Attach a second disk, then press Refresh.", COL_INK2);
        btn(s, x + cw - 100, cy + H - 132, 100, "Refresh", A_REFRESH, 0, 0);
        break;
    case S_USER:
        gfx_text(&font_big, x, y, "Create your account", COL_INK); gfx_text(&font_ui, x, y + 44, "A password is optional. Leave it empty for none.", COL_INK2);
        field(s, x, y + 84, 360, "Name", s->name, false, F_NAME);
        field(s, x, y + 156, 360, "Password (optional)", s->pw, true, F_PW);
        field(s, x, y + 228, 360, "Confirm password", s->pw2, true, F_PW2);
        break;
    case S_LOOK:
        gfx_text(&font_big, x, y, "Make it yours", COL_INK); gfx_text(&font_ui, x, y + 44, "You can change all of this later in Settings.", COL_INK2);
        gfx_text(&font_ui, x, y + 88, "Appearance", COL_INK2);
        for (int i = 0; i < 3; i++) {
            int bx = x + 110 + i * 92; bool sel = s->dark == i;
            gfx_rrect(bx, y + 80, 84, 30, 8, sel ? COL_ACC : COL_PILL, sel ? 255 : 255);
            gfx_text(&font_ui, bx + 42 - gfx_text_w(&font_ui, dark_lab[i]) / 2, y + 87, dark_lab[i], sel ? COL_TXT_W : COL_INK);
            reg(s, bx, y + 80, 84, 30, A_DARK, i);
        }
        gfx_text(&font_ui, x, y + 138, "Accent", COL_INK2);
        for (int i = 0; i < THEME_NACCENT; i++) {
            int ax = x + 124 + i * 36; gfx_circle(ax, y + 146, 11, theme_accents[i], 255);
            if (i == s->accent) gfx_rrect_border(ax - 15, y + 131, 30, 30, 15, COL_INK, 255);
            reg(s, ax - 15, y + 131, 30, 30, A_ACCENT, i);
        }
        gfx_text(&font_ui, x, y + 190, "Wallpaper", COL_INK2);
        for (int i = 0; i < WP_PICTURE; i++) {
            int bx = x + (i % 3) * 190, by = y + 214 + (i / 3) * 46; bool sel = s->wp == i;
            gfx_rrect(bx, by, 180, 38, 9, COL_PILL, 255);
            gfx_rrect_border(bx, by, 180, 38, 9, sel ? COL_ACC : 0x00000000, sel ? 255 : 40);
            gfx_text(&font_ui, bx + 90 - gfx_text_w(&font_ui, wp_names[i]) / 2, by + 10, wp_names[i], COL_INK);
            reg(s, bx, by, 180, 38, A_WP, i);
        }
        break;
    case S_REGION:
        gfx_text(&font_big, x, y, "Region and keyboard", COL_INK); gfx_text(&font_ui, x, y + 44, "Sets the clock and the keys you type with.", COL_INK2);
        gfx_text(&font_ui, x, y + 96, "Time zone", COL_INK2);
        btn(s, x + 130, y + 86, 80, "-30 min", A_TZM, 0, 0);
        tzstr(s->tz, t, sizeof t); gfx_text(&font_med, x + 230, y + 90, t, COL_INK);
        btn(s, x + 370, y + 86, 80, "+30 min", A_TZP, 0, 0);
        gfx_text(&font_ui, x, y + 160, "Keyboard", COL_INK2);
        for (int i = 0; i < kbd_layout_count() && i < 4; i++) {
            int bx = x + 130 + i * 206; bool sel = s->kbd == i;
            gfx_rrect(bx, y + 150, 196, 34, 9, sel ? COL_ACC : COL_PILL, 255);
            gfx_text(&font_ui, bx + 98 - gfx_text_w(&font_ui, kbd_layout_name(i)) / 2, y + 159, kbd_layout_name(i), sel ? COL_TXT_W : COL_INK);
            reg(s, bx, y + 150, 196, 34, A_KBD, i);
        }
        break;
    case S_CONFIRM:
        gfx_text(&font_big, x, y, "Ready to install", COL_INK);
        ksnprintf(t, sizeof t, "Target: %s", disk_name(s->dsk[s->dsel])); gfx_text(&font_ui, x, y + 60, t, COL_INK);
        ksnprintf(t, sizeof t, "User: %s%s", s->name, s->pw[0] ? " (with password)" : ""); gfx_text(&font_ui, x, y + 88, t, COL_INK);
        gfx_text(&font_ui, x, y + 116, wp_names[s->wp], COL_INK2);
        gfx_rrect(x, y + 156, cw, 56, 10, 0x00FDECEA, 255);
        ksnprintf(t, sizeof t, "All data on %s will be erased.", disk_name(s->dsk[s->dsel]));
        gfx_text(&font_ub, x + 16, y + 164, t, 0x00B3261E); gfx_text(&font_sm, x + 16, y + 188, "This cannot be undone. Make sure it is the right disk.", 0x00B3261E);
        break;
    case S_PROGRESS:
        gfx_text(&font_big, x, y, inst_failed() ? "Installation failed" : "Installing...", COL_INK);
        gfx_rrect(x, y + 100, cw, 10, 5, COL_LINE, 255);
        { int pw = cw * inst_percent() / 100; gfx_rrect(x, y + 100, pw > 10 ? pw : 10, 10, 5, inst_failed() ? 0x00D93025 : COL_ACC, 255); }
        ksnprintf(t, sizeof t, "%d%%", inst_percent()); gfx_text(&font_ui, x, y + 124, t, COL_INK);
        gfx_text(&font_ui, x, y + 150, inst_message(), COL_INK2);
        break;
    case S_DONE:
        if (s->mode == M_FIRST) { gfx_text(&font_big, x, y, "You're all set", COL_INK); ksnprintf(t, sizeof t, "Welcome, %s.", s->name); gfx_text(&font_ui, x, y + 44, t, COL_INK2); }
        else { gfx_text(&font_big, x, y, "Installation complete", COL_INK); gfx_text(&font_ui, x, y + 44, inst_message(), COL_INK2); }
        break;
    }
    if (s->err[0]) gfx_text(&font_ui, x, cy + H - 96, s->err, 0x00D93025);
    /* bottom bar */
    int by = cy + H - 56, bx = cx + W - 56;
    bool first = s->step == S_WELCOME, last = s->step == S_DONE;
    if (s->step == S_PROGRESS) {
        if (inst_failed()) btn(s, bx - 100, by, 100, "Back", A_BACK, 0, 1);
    } else if (last) {
        if (s->mode == M_FIRST) btn(s, bx - 120, by, 120, "Start", A_CLOSE, 0, 1);
        else { btn(s, bx - 110, by, 110, "Restart", A_RESTART, 0, 1); btn(s, bx - 110 - 106, by, 100, "Close", A_CLOSE, 0, 0); }
    } else if (s->step == S_CONFIRM) {
        btn(s, bx - 170, by, 170, "Erase and install", A_GO, 0, 2); btn(s, bx - 170 - 96, by, 90, "Back", A_BACK, 0, 0);
    } else {
        btn(s, bx - 100, by, 100, first ? "Start" : "Next", A_NEXT, 0, 1);
        if (!first) btn(s, bx - 100 - 96, by, 90, "Back", A_BACK, 0, 0);
        if (first && s->mode == M_FIRST) btn(s, cx + 56, by, 120, "Skip setup", A_SKIP, 0, 0);
    }
}

static void do_act(window_t *w, int id, int v) {
    su_t *s = w->priv;
    switch (id) {
    case A_NEXT: go(s, +1, w); break;
    case A_BACK: if (s->step == S_PROGRESS) { s->step = S_CONFIRM; } else go(s, -1, w); break;
    case A_SKIP: finish_first(s, true); w->close_req = true; break;
    case A_DISK: s->dsel = v; s->err[0] = 0; break;
    case A_REFRESH: refresh_disks(s); break;
    case A_FIELD: s->field = v; break;
    case A_DARK: s->dark = v; apply_live(s); break;
    case A_ACCENT: s->accent = v; apply_live(s); break;
    case A_WP: s->wp = v; if (s->mode == M_FIRST) theme_set_wallpaper(v, NULL); break;
    case A_TZM: if (s->tz > -720) s->tz -= 30; apply_live(s); break;
    case A_TZP: if (s->tz < 840) s->tz += 30; apply_live(s); break;
    case A_KBD: s->kbd = v; apply_live(s); break;
    case A_GO: start_install(s); break;
    case A_CLOSE: w->close_req = true; break;
    case A_RESTART: power_reboot(); break;
    }
}

static void su_mouse(window_t *w, int lx, int ly, int buttons, int ev) {
    su_t *s = w->priv;
    if (ev != 1 || !(buttons & 1)) return;
    for (int i = s->nh - 1; i >= 0; i--) {
        hit_t *h = &s->h[i];
        if (lx >= h->x && lx < h->x + h->w && ly >= h->y && ly < h->y + h->h) { do_act(w, h->id, h->v); return; }
    }
}

static void su_key(window_t *w, int ch) {
    su_t *s = w->priv;
    if (s->step == S_USER) {
        char *b = s->field == F_NAME ? s->name : s->field == F_PW ? s->pw : s->pw2;
        int max = s->field == F_NAME ? 23 : 32, n = (int)kstrlen(b);
        if (ch == '\t') { s->field = (s->field + 1) % 3; return; }
        if (ch == 8) { if (n) b[n - 1] = 0; return; }
        if (ch == 10) { if (s->field < F_PW2) s->field++; else go(s, +1, w); return; }
        if (ch >= 32 && ch < 127 && n < max) { b[n] = (char)ch; b[n + 1] = 0; s->err[0] = 0; }
        return;
    }
    if (s->step == S_DISK && s->nd && (ch == KEY_UP || ch == KEY_DOWN)) {
        s->dsel = ch == KEY_DOWN ? (s->dsel + 1 >= s->nd ? s->nd - 1 : s->dsel + 1) : (s->dsel <= 0 ? 0 : s->dsel - 1); s->err[0] = 0; return;
    }
    if (ch == 10 && s->step == S_CONFIRM) { start_install(s); return; }
    if (ch == 10 && s->step != S_CONFIRM && s->step != S_PROGRESS) { if (s->step == S_DONE) w->close_req = true; else go(s, +1, w); }
}

static bool su_poll(window_t *w) {
    su_t *s = w->priv;
    if (s->step != S_PROGRESS) return false;
    uint64_t t0 = ticks;
    while (ticks == t0 && inst_step()) { }                  /* work for up to one 10 ms tick, keep the UI alive */
    if (inst_done()) s->step = S_DONE;
    return true;
}

static bool su_can_close(window_t *w) {
    su_t *s = w->priv;
    if (s->step == S_PROGRESS && inst_running()) return false;      /* never close in the middle of writing a disk */
    if (s->mode == M_FIRST && s->step != S_DONE) finish_first(s, true);
    return true;
}

static window_t *make(int x, int y, int mode) {
    window_t *w = kzalloc(sizeof *w); su_t *s = kzalloc(sizeof *s);
    if (!w || !s) { kfree(w); kfree(s); return NULL; }
    w->x = x; w->y = y; w->w = W_W; w->h = W_H + TITLE_H;
    kstrcpy_n(w->title, mode == M_FIRST ? "Setup" : "Installer", sizeof w->title);
    w->draw = su_draw; w->mouse = su_mouse; w->key = su_key; w->poll = su_poll; w->can_close = su_can_close; w->priv = s;
    s->mode = mode; s->accent = theme.accent; s->dark = theme.dark_mode; s->wp = theme.wp < WP_PICTURE ? theme.wp : 0; s->tz = tz_min; s->kbd = kbd_layout();
    if (mode == M_FIRST) kstrcpy_n(s->name, theme.user, sizeof s->name);
    return w;
}

window_t *app_installer(int x, int y) { return make(x, y, M_INSTALL); }

void setup_first_boot(void) {                              /* called once at startup when /SYSTEM.CFG has no setup=1 */
    if (theme.setup || lock_active()) return;
    int sw = gfx_screen_w(), sh = gfx_screen_h();
    window_t *w = make((sw - W_W) / 2, (sh - W_H - TITLE_H) / 2, M_FIRST);
    if (w) wm_open(w);
}
