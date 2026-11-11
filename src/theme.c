#include "kernel.h"

/* Theme core: accent colour (+ light/dark, UI for dark comes in M3), persisted in /SYSTEM.CFG.
   The installer writes the same file (accent = index into theme_accents). */

theme_t theme;
const uint32_t theme_accents[THEME_NACCENT] = {
    0x000A84FF, 0x00A855F7, 0x00FF5FA2, 0x00FF453A, 0x00FF9F0A, 0x0034C759, 0x0030B0C7, 0x006E6E73 };
const char *const theme_accent_names[THEME_NACCENT] = {
    "Blue", "Purple", "Pink", "Red", "Orange", "Green", "Teal", "Graphite" };

static uint32_t mix(uint32_t a, uint32_t b, int pa) {           /* pa% of a over b */
    uint32_t r = 0;
    for (int s = 0; s <= 16; s += 8) {
        int ca = (a >> s) & 255, cb = (b >> s) & 255;
        r |= (uint32_t)((ca * pa + cb * (100 - pa)) / 100) << s;
    }
    return r;
}

static bool no_rebuild;
void theme_apply(void) {
    if (theme.accent < 0 || theme.accent >= THEME_NACCENT) theme.accent = 0;
    uint32_t a = theme_accents[theme.accent];
    theme.blue = a;
    theme.blue_d = mix(0x00000000, a, 20);
    if (theme.dark) {
        theme.win = 0x001E1F23; theme.sidebar = 0x002A2B30; theme.ink = 0x00F2F2F5;
        theme.ink2 = 0x009A9AA2; theme.line = 0x003A3B41; theme.pill = mix(a, 0x001E1F23, 28);
    } else {
        theme.win = 0x00F5F6F8; theme.sidebar = 0x00ECEEF2; theme.ink = 0x001D1D1F;
        theme.ink2 = 0x006E6E73; theme.line = 0x00DCDEE3; theme.pill = mix(a, 0x00FFFFFF, 18);
    }
    if (!no_rebuild) desk_rebuild();
}

static int cfg_load(char *buf, int max) {
    fs_dirent_t e;
    if (!fs_find(fs_root(), "SYSTEM.CFG", &e) || e.size == 0) return 0;
    uint32_t n = e.size < (uint32_t)max - 1 ? e.size : (uint32_t)max - 1;
    int r = fs_read_file(e.cluster, n, buf, n);
    if (r < 0) return 0;
    buf[r] = 0;
    return r;
}

static int num(const char *s) {
    int neg = 0, v = 0;
    if (*s == '-') { neg = 1; s++; }
    while (*s >= '0' && *s <= '9') v = v * 10 + (*s++ - '0');
    return neg ? -v : v;
}

void theme_init(void) {
    theme.accent = 0; theme.dark = 0;
    char buf[512];
    if (cfg_load(buf, sizeof buf)) {
        for (char *p = buf; *p; ) {
            char *nl = p; while (*nl && *nl != '\n') nl++;
            if (!kstrncmp(p, "accent=", 7)) theme.accent = num(p + 7);
            else if (!kstrncmp(p, "dark=", 5)) theme.dark = num(p + 5) ? 1 : 0;
            p = *nl ? nl + 1 : nl;
        }
    }
    no_rebuild = true; theme_apply(); no_rebuild = false;
}

/* rewrite SYSTEM.CFG: replace our keys, keep every other line (user=, tz=, ...) */
void theme_save(void) {
    char old[512], out[640];
    int n = 0;
    out[0] = 0;
    if (cfg_load(old, sizeof old)) {
        for (char *p = old; *p; ) {
            char *nl = p; while (*nl && *nl != '\n') nl++;
            int len = (int)(nl - p);
            bool ours = !kstrncmp(p, "accent=", 7) || !kstrncmp(p, "dark=", 5);
            if (!ours && len > 0 && n + len + 1 < 400) { memcpy(out + n, p, (size_t)len); n += len; out[n++] = '\n'; }
            p = *nl ? nl + 1 : nl;
        }
    }
    n += ksnprintf(out + n, sizeof out - (size_t)n, "accent=%d\ndark=%d\n", theme.accent, theme.dark);
    sysprot_unlock(+1);
    fs_write_file(fs_root(), "SYSTEM.CFG", out, (uint32_t)n);
    sysprot_unlock(-1);
}

/* ---- Personalise window ---- */
#define PW_W 460
#define PW_H 330

static void pw_draw(window_t *w, int cx, int cy) {
    (void)w;
    gfx_fill_rect(cx, cy, PW_W, PW_H, COL_SIDEBAR);
    gfx_text(&font_med, cx + 18, cy + 14, "Accent colour", COL_INK);
    for (int i = 0; i < THEME_NACCENT; i++) {
        int x = cx + 22 + i * 52, y = cy + 52;
        if (i == theme.accent) gfx_circle(x + 20, y + 20, 23, COL_INK, 255);
        gfx_circle(x + 20, y + 20, 20, theme_accents[i], 255);
        int tw = gfx_text_w(&font_sm, theme_accent_names[i]);
        gfx_text(&font_sm, x + 20 - tw / 2, y + 48, theme_accent_names[i], COL_INK2);
    }
    gfx_rrect(cx + 14, cy + 124, PW_W - 28, 110, 12, 0x00FFFFFF, 255);
    gfx_rrect_border(cx + 14, cy + 124, PW_W - 28, 110, 12, 0x00000000, 30);
    gfx_text(&font_ub, cx + 30, cy + 134, "Preview", 0x001D1D1F);
    gfx_rrect(cx + 30, cy + 164, 110, 30, 15, COL_ACC, 255);
    gfx_text(&font_ub, cx + 30 + 55 - gfx_text_w(&font_ub, "Button") / 2, cy + 171, "Button", 0x00FFFFFF);
    gfx_rrect(cx + 156, cy + 164, 130, 30, 15, COL_PILL, 255);
    gfx_text(&font_ub, cx + 156 + 65 - gfx_text_w(&font_ub, "Selected") / 2, cy + 171, "Selected", COL_ACC);
    gfx_fill_rect(cx + 30, cy + 210, 240, 6, COL_LINE);
    gfx_fill_rect(cx + 30, cy + 210, 150, 6, COL_ACC);
    gfx_text(&font_ui, cx + 18, cy + 252, "Wallpaper, dark mode, window style and fonts follow.", COL_INK2);
    gfx_text(&font_ui, cx + 18, cy + 272, "Saved in /SYSTEM.CFG and applied at every boot.", COL_INK2);
}

static void pw_mouse(window_t *w, int lx, int ly, int buttons, int ev) {
    (void)w; (void)buttons;
    if (ev != 1 || ly < 52 || ly > 100) return;
    int i = (lx - 22) / 52;
    if (i < 0 || i >= THEME_NACCENT || ((lx - 22) % 52) > 42) return;
    theme.accent = i;
    theme_apply();
    theme_save();
}

window_t *app_personalise(int x, int y) {
    window_t *w = kzalloc(sizeof *w);
    if (!w) return NULL;
    w->x = x; w->y = y; w->w = PW_W + 2; w->h = PW_H + TITLE_H + 1;
    kstrcpy_n(w->title, "Personalise", sizeof w->title);
    w->draw = pw_draw; w->mouse = pw_mouse;
    return w;
}
