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
static void palette(bool dark) {
    uint32_t a = theme_accents[theme.accent];
    if (dark) {
        theme.win = 0x001E1F23; theme.sidebar = 0x002A2B30; theme.ink = 0x00F2F2F5;
        theme.ink2 = 0x009A9AA2; theme.line = 0x003A3B41; theme.pill = mix(a, 0x001E1F23, 28);
    } else {
        theme.win = 0x00F5F6F8; theme.sidebar = 0x00ECEEF2; theme.ink = 0x001D1D1F;
        theme.ink2 = 0x006E6E73; theme.line = 0x00DCDEE3; theme.pill = mix(a, 0x00FFFFFF, 18);
    }
}

static int auto_dark(void) { int h, m, s; rtc_get(&h, &m, &s); return h >= 19 || h < 7; }

void theme_apply(void) {
    if (theme.accent < 0 || theme.accent >= THEME_NACCENT) theme.accent = 0;
    if (theme.wp < 0 || theme.wp >= WP_COUNT) theme.wp = 0;
    if (theme.wpfit < 0 || theme.wpfit > 3) theme.wpfit = 0;
    uint32_t a = theme_accents[theme.accent];
    theme.blue = a;
    theme.blue_d = mix(0x00000000, a, 20);
    if (theme.dark_mode < 0 || theme.dark_mode > 2) theme.dark_mode = 0;
    theme.dark = theme.dark_mode == 2 ? auto_dark() : theme.dark_mode;
    palette(theme.dark);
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
    theme.accent = 0; theme.dark = 0; theme.dark_mode = 0; theme.wp = 0; theme.wpfit = 0; theme.wpfile[0] = 0;
    char buf[512];
    if (cfg_load(buf, sizeof buf)) {
        for (char *p = buf; *p; ) {
            char *nl = p; while (*nl && *nl != '\n') nl++;
            if (!kstrncmp(p, "accent=", 7)) theme.accent = num(p + 7);
            else if (!kstrncmp(p, "dark=", 5)) theme.dark_mode = num(p + 5) ? 1 : 0;
            else if (!kstrncmp(p, "darkmode=", 9)) theme.dark_mode = num(p + 9);
            else if (!kstrncmp(p, "wallpaper=", 10)) theme.wp = num(p + 10);
            else if (!kstrncmp(p, "wpfit=", 6)) theme.wpfit = num(p + 6);
            else if (!kstrncmp(p, "wpfile=", 7)) { int k = 0; for (p += 7; p < nl && k < 19; p++) theme.wpfile[k++] = *p; theme.wpfile[k] = 0; }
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
            bool ours = !kstrncmp(p, "accent=", 7) || !kstrncmp(p, "dark=", 5) || !kstrncmp(p, "darkmode=", 9) || !kstrncmp(p, "wallpaper=", 10) || !kstrncmp(p, "wpfit=", 6) || !kstrncmp(p, "wpfile=", 7);
            if (!ours && len > 0 && n + len + 1 < 400) { memcpy(out + n, p, (size_t)len); n += len; out[n++] = '\n'; }
            p = *nl ? nl + 1 : nl;
        }
    }
    n += ksnprintf(out + n, sizeof out - (size_t)n, "accent=%d\ndarkmode=%d\nwallpaper=%d\nwpfit=%d\nwpfile=%s\n", theme.accent, theme.dark_mode, theme.wp, theme.wpfit, theme.wpfile);
    sysprot_unlock(+1);
    fs_write_file(fs_root(), "SYSTEM.CFG", out, (uint32_t)n);
    sysprot_unlock(-1);
}

/* ---- dark mode: windows are drawn with the light palette, then colour-mapped ("smart invert"):
   neutral greys are inverted, light pastels are darkened keeping their hue, saturated colours stay. ---- */
static theme_t saved_theme;
static int dark_hour = -1;

void theme_dark_begin(void) { saved_theme = theme; palette(false); }
void theme_dark_end(void)   { theme = saved_theme; }

static const char *const no_dark[] = { "Terminal", "Photos", "Pixel Art", "Browser", "Music", "Piano", "Sound Lab",
    "Breakout", "Snake", "Tetris", "2048", "Minesweeper", "Chess", "Code", 0 };
bool theme_dark_skip(const char *t) {
    for (int i = 0; no_dark[i]; i++) { size_t n = kstrlen(no_dark[i]); if (!kstrncmp(t, no_dark[i], n)) return true; }
    return false;
}

static inline void rgbsat(uint32_t c, int *mn, int *sat) {
    int r = (c >> 16) & 255, g = (c >> 8) & 255, b = c & 255;
    int mx = r > g ? (r > b ? r : b) : (g > b ? g : b);
    *mn = r < g ? (r < b ? r : b) : (g < b ? g : b);
    *sat = mx - *mn;
}
static inline bool light_neutral(uint32_t c) { int mn, sat; rgbsat(c, &mn, &sat); return sat < 14 && mn >= 190; }
static inline bool solid_colour(uint32_t c) { int mn, sat; rgbsat(c, &mn, &sat); return sat >= 110 || (sat >= 48 && mn < 150); }

void theme_dark_filter(uint32_t *px, int stride, int w, int h) {
    for (int y = 0; y < h; y++) {
        uint32_t *row = px + (size_t)y * (size_t)stride;
        for (int x = 0; x < w; x++) {
            uint32_t c = row[x];
            if ((c & 0xFFFFFF) == 0xFFFFFE) { row[x] = 0x00FFFFFF; continue; }     /* white text marker */
            if (light_neutral(c)) {                    /* a short light run between two solid colours = white text on a button */
                int e = x;
                while (e < w && light_neutral(row[e])) e++;
                if (e - x <= 4 && x > 0 && e < w && solid_colour(row[x - 1]) && solid_colour(row[e])) { x = e - 1; continue; }
            }
            int mn, sat; rgbsat(c, &mn, &sat);
            if (mn + sat < 0x48 && sat >= 6) continue;      /* tinted near-black = dark by design (consoles): keep */
            int r = (c >> 16) & 255, g = (c >> 8) & 255, b = c & 255;
            if (sat < 14 || (mn < 150 && sat < 48)) {
                r = 28 + (255 - r) * 194 / 255; g = 28 + (255 - g) * 194 / 255; b = 30 + (255 - b) * 194 / 255;
            } else if (mn >= 150 && sat < 110) {          /* light pastel */
                r = r * 38 / 100; g = g * 38 / 100; b = b * 38 / 100;
            } else continue;
            row[x] = (uint32_t)(r << 16 | g << 8 | b);
        }
    }
}

bool theme_tick(void) {
    if (theme.dark_mode != 2) return false;
    int h, m, s; rtc_get(&h, &m, &s);
    if (h == dark_hour) return false;
    dark_hour = h;
    int d = auto_dark();
    if (d == theme.dark) return false;
    theme_apply();
    return true;
}

/* ---- Personalise window: tabs Colour / Wallpaper ---- */
#define PW_W 460
#define PW_H 350
#define NPIC 8
typedef struct { int tab; char names[NPIC * 4][16]; int n, page; } pers_t;

static const uint32_t wp_top[WP_COUNT - 1] = { 0x001B2552, 0x002D3E61, 0x007A6FC4, 0x000B0B2E, 0x003A1C71, 0x00050818 };
static const uint32_t wp_bot[WP_COUNT - 1] = { 0x00F2A38C, 0x004BA0BC, 0x00FFE3E8, 0x00E0509A, 0x00FFAF7B, 0x004B3B8F };

static void pill_btn(int x, int y, int w, int h, const char *t, bool on) {
    gfx_rrect(x, y, w, h, h / 2, on ? COL_ACC : 0x00FFFFFF, 255);
    if (!on) gfx_rrect_border(x, y, w, h, h / 2, 0x00000000, 30);
    gfx_text(&font_ub, x + w / 2 - gfx_text_w(&font_ub, t) / 2, y + h / 2 - 8, t, on ? 0x00FFFFFF : 0x001D1D1F);
}

static void tab_colour(int cx, int cy) {
    static const char *modes[3] = { "Light", "Dark", "Auto" };
    gfx_text(&font_med, cx + 18, cy + 42, "Appearance", COL_INK);
    for (int i = 0; i < 3; i++) pill_btn(cx + 14 + i * 108, cy + 68, 100, 26, modes[i], theme.dark_mode == i);
    if (theme.dark_mode == 2) gfx_text(&font_sm, cx + 14 + 3 * 108 + 4, cy + 74, "dark 19:00-07:00", COL_INK2);
    gfx_text(&font_med, cx + 18, cy + 106, "Accent colour", COL_INK);
    for (int i = 0; i < THEME_NACCENT; i++) {
        int x = cx + 22 + i * 52, y = cy + 134;
        if (i == theme.accent) gfx_circle(x + 20, y + 20, 23, COL_INK, 255);
        gfx_circle(x + 20, y + 20, 20, theme_accents[i], 255);
        int tw = gfx_text_w(&font_sm, theme_accent_names[i]);
        gfx_text(&font_sm, x + 20 - tw / 2, y + 48, theme_accent_names[i], COL_INK2);
    }
    gfx_rrect(cx + 14, cy + 196, PW_W - 28, 96, 12, 0x00FFFFFF, 255);
    gfx_rrect_border(cx + 14, cy + 196, PW_W - 28, 96, 12, 0x00000000, 30);
    gfx_text(&font_ub, cx + 30, cy + 204, "Preview", 0x001D1D1F);
    gfx_rrect(cx + 30, cy + 228, 110, 28, 14, COL_ACC, 255);
    gfx_text(&font_ub, cx + 30 + 55 - gfx_text_w(&font_ub, "Button") / 2, cy + 234, "Button", 0x00FFFFFE);
    gfx_rrect(cx + 156, cy + 228, 130, 28, 14, COL_PILL, 255);
    gfx_text(&font_ub, cx + 156 + 65 - gfx_text_w(&font_ub, "Selected") / 2, cy + 234, "Selected", COL_ACC);
    gfx_fill_rect(cx + 30, cy + 272, 240, 6, COL_LINE);
    gfx_fill_rect(cx + 30, cy + 272, 150, 6, COL_ACC);
    gfx_text(&font_ui, cx + 18, cy + 306, "Window style and fonts follow. Saved in /SYSTEM.CFG.", COL_INK2);
}

static void tab_wall(pers_t *p, int cx, int cy) {
    gfx_text(&font_med, cx + 18, cy + 42, "Built-in", COL_INK);
    for (int i = 0; i < WP_COUNT - 1; i++) {
        int x = cx + 14 + (i % 3) * 146, y = cy + 68 + (i / 3) * 62;
        gfx_rrect(x, y, 136, 54, 10, wp_top[i], 255);
        for (int r = 8; r < 46; r++) gfx_fill_rect(x + 2, y + r, 132, 1, gfx_lerp(wp_top[i], wp_bot[i], r - 8, 38));
        gfx_rrect_border(x, y, 136, 54, 10, i == theme.wp ? COL_ACC : 0x00000000, i == theme.wp ? 255 : 40);
        if (i == theme.wp) gfx_rrect_border(x + 1, y + 1, 134, 52, 9, COL_ACC, 255);
        gfx_text(&font_sm, x + 8, y + 36, wp_names[i], 0x00FFFFFE);
    }
    gfx_text(&font_med, cx + 18, cy + 196, "My pictures  (/PICS)", COL_INK);
    if (p->n > NPIC) {
        gfx_text(&font_ub, cx + PW_W - 62, cy + 198, "<", COL_INK);
        gfx_text(&font_ub, cx + PW_W - 30, cy + 198, ">", COL_INK);
    }
    if (!p->n) gfx_text(&font_ui, cx + 18, cy + 226, "No pictures. Put .PNG / .JPG / .BMP files in /PICS", COL_INK2);
    for (int k = 0; k < NPIC; k++) {
        int i = p->page * NPIC + k;
        if (i >= p->n) break;
        int x = cx + 14 + (k % 4) * 108, y = cy + 222 + (k / 4) * 30;
        pill_btn(x, y, 100, 24, p->names[i], theme.wp == WP_PICTURE && !kstrcmp(theme.wpfile, p->names[i]));
    }
    static const char *fits[4] = { "Fill", "Fit", "Stretch", "Center" };
    for (int i = 0; i < 4; i++) pill_btn(cx + 14 + i * 108, cy + 292, 100, 26, fits[i], theme.wpfit == i);
}

static void pw_draw(window_t *w, int cx, int cy) {
    pers_t *p = w->priv;
    gfx_fill_rect(cx, cy, PW_W, PW_H, COL_SIDEBAR);
    pill_btn(cx + 14, cy + 8, 100, 26, "Colour", p->tab == 0);
    pill_btn(cx + 122, cy + 8, 100, 26, "Wallpaper", p->tab == 1);
    if (p->tab == 0) tab_colour(cx, cy); else tab_wall(p, cx, cy);
}

static void set_wp(int id, const char *file) {
    theme.wp = id;
    if (file) kstrcpy_n(theme.wpfile, file, sizeof theme.wpfile);
    if (id == WP_DEPTH) set_depth = true;
    theme_apply();
    theme_save();
}

static void pw_mouse(window_t *w, int lx, int ly, int buttons, int ev) {
    pers_t *p = w->priv; (void)buttons;
    if (ev != 1) return;
    if (ly >= 8 && ly < 34) {
        if (lx >= 14 && lx < 114) p->tab = 0;
        else if (lx >= 122 && lx < 222) { p->tab = 1; p->n = wp_list(p->names, NPIC * 4); p->page = 0; }
        return;
    }
    if (p->tab == 0) {
        if (ly >= 68 && ly < 94) {
            int m = (lx - 14) / 108;
            if (lx >= 14 && m < 3 && (lx - 14) % 108 < 100) { theme.dark_mode = m; theme_apply(); theme_save(); wm_damage_all(); }
            return;
        }
        if (ly < 134 || ly > 182) return;
        int i = (lx - 22) / 52;
        if (i < 0 || i >= THEME_NACCENT || ((lx - 22) % 52) > 42) return;
        theme.accent = i; theme_apply(); theme_save();
        return;
    }
    if (ly >= 68 && ly < 68 + 2 * 62) {
        int col = (lx - 14) / 146, row = (ly - 68) / 62;
        if (lx >= 14 && col < 3 && (lx - 14) % 146 < 136 && (ly - 68) % 62 < 54 && col + row * 3 < WP_COUNT - 1) set_wp(col + row * 3, NULL);
    } else if (ly >= 194 && ly < 218 && p->n > NPIC) {
        if (lx >= PW_W - 70 && lx < PW_W - 44 && p->page > 0) p->page--;
        else if (lx >= PW_W - 38 && (p->page + 1) * NPIC < p->n) p->page++;
    } else if (ly >= 222 && ly < 222 + 60) {
        int col = (lx - 14) / 108, row = (ly - 222) / 30, i = p->page * NPIC + row * 4 + col;
        if (lx >= 14 && col < 4 && (lx - 14) % 108 < 100 && (ly - 222) % 30 < 24 && i < p->n) set_wp(WP_PICTURE, p->names[i]);
    } else if (ly >= 292 && ly < 318) {
        int col = (lx - 14) / 108;
        if (lx >= 14 && col < 4 && (lx - 14) % 108 < 100) { theme.wpfit = col; if (theme.wp == WP_PICTURE) theme_apply(); theme_save(); }
    }
}

window_t *app_personalise(int x, int y) {
    window_t *w = kzalloc(sizeof *w);
    pers_t *p = kzalloc(sizeof *p);
    if (!w || !p) { kfree(w); kfree(p); return NULL; }
    w->x = x; w->y = y; w->w = PW_W + 2; w->h = PW_H + TITLE_H + 1;
    kstrcpy_n(w->title, "Personalise", sizeof w->title);
    w->draw = pw_draw; w->mouse = pw_mouse; w->priv = p;
    return w;
}
