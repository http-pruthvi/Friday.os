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
static uint32_t acc_col(void) { return theme.accent >= 0 && theme.accent < THEME_NACCENT ? theme_accents[theme.accent] : (uint32_t)theme.custom; }
static void palette(bool dark) {
    uint32_t a = acc_col();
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
    if (theme.accent < 0 || theme.accent > THEME_NACCENT) theme.accent = 0;   /* THEME_NACCENT itself = custom colour */
    if (theme.wp < 0 || theme.wp >= WP_COUNT) theme.wp = 0;
    if (theme.wpfit < 0 || theme.wpfit > 3) theme.wpfit = 0;
    if (theme.radius < 0 || theme.radius > 24) theme.radius = 12;
    if (theme.shadow < 0 || theme.shadow > 2) theme.shadow = 1;
    if (theme.blur < 0 || theme.blur > 2) theme.blur = 1;
    if (theme.topbar < 0 || theme.topbar > 2) theme.topbar = 0;
    if (theme.docksz < 0 || theme.docksz > 2) theme.docksz = 1;
    if (theme.font < 0 || theme.font > 3) theme.font = 0;
    if (theme.textsize < 0 || theme.textsize > 1) theme.textsize = 0;
    if (theme.wclock < 0 || theme.wclock > 2) theme.wclock = 1;
    if (theme.iconsz < 0 || theme.iconsz > 3) theme.iconsz = 2;
    uint32_t a = acc_col();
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

/* plain integer settings: key, field, min, max, default (add a row here + a Settings row; it is saved/loaded automatically) */
static const struct { const char *key; int *p; int lo, hi, def; } nkeys[] = {
    { "cursor=",    &theme.cursor,    0, 2, 0 }, { "cursorsz=",  &theme.cursorsz,  0, 1, 0 },
    { "snd=",       &theme.snd,       0, 1, 1 }, { "sndclick=",  &theme.sndclick,  0, 1, 0 },
    { "sndnotify=", &theme.sndnotify, 0, 1, 0 }, { "sndstart=",  &theme.sndstart,  0, 1, 0 },
    { "bootlogo=",  &theme.bootlogo,  0, 1, 1 }, { "ampm=",      &theme.ampm,      0, 1, 0 },
    { "anim=",      &theme.anim,      0, 1, 1 }, { "wpauto=",    &theme.wpauto,    0, 5, 0 }, { "custom=",    &theme.custom,    0, 0xFFFFFF, 0x0A84FF }, { "setup=",     &theme.setup,     0, 1, 0 }, { "lkclock=",   &theme.lkclock,   0, 1, 1 },
    { "lkname=",    &theme.lkname,    0, 1, 1 }, { "lkdim=",     &theme.lkdim,     0, 1, 0 },
    { "lkidle=",    &theme.lkidle,    0, 3, 0 },
};
#define NNK ((int)(sizeof nkeys / sizeof nkeys[0]))

static const char *const our_keys[] = { "accent=", "dark=", "darkmode=", "wallpaper=", "wpfit=", "wpfile=", "user=", "tz=", "kbd=",
    "depth=", "magnify=", "notify=", "reducet=", "radius=", "shadow=", "blur=", "topbar=", "docksz=", "dockhide=", "font=", "textsize=", "wclock=", "wsys=", "wcal=", "bigclk=", "iconsz=", 0 };

void theme_init(void) {
    theme.accent = 0; theme.dark = 0; theme.dark_mode = 0; theme.wp = 0; theme.wpfit = 0; theme.wpfile[0] = 0; theme.user[0] = 0;
    theme.radius = 12; theme.shadow = 1; theme.blur = 1; theme.topbar = 0; theme.docksz = 1; theme.dockhide = 0;
    theme.font = 0; theme.textsize = 0; theme.wclock = 1; theme.wsys = 1; theme.wcal = 1; theme.bigclk = 1; theme.iconsz = 2;
    for (int i = 0; i < NNK; i++) *nkeys[i].p = nkeys[i].def;
    char buf[800];
    if (cfg_load(buf, sizeof buf)) {
        for (char *p = buf; *p; ) {
            char *nl = p; while (*nl && *nl != '\n') nl++;
            if (!kstrncmp(p, "accent=", 7)) theme.accent = num(p + 7);
            else if (!kstrncmp(p, "dark=", 5)) theme.dark_mode = num(p + 5) ? 1 : 0;
            else if (!kstrncmp(p, "darkmode=", 9)) theme.dark_mode = num(p + 9);
            else if (!kstrncmp(p, "wallpaper=", 10)) theme.wp = num(p + 10);
            else if (!kstrncmp(p, "wpfit=", 6)) theme.wpfit = num(p + 6);
            else if (!kstrncmp(p, "wpfile=", 7)) { int k = 0; for (const char *q = p + 7; q < nl && k < 19; q++) theme.wpfile[k++] = *q; theme.wpfile[k] = 0; }
            else if (!kstrncmp(p, "user=", 5)) { int k = 0; for (const char *q = p + 5; q < nl && k < 23; q++) theme.user[k++] = *q; theme.user[k] = 0; }
            else if (!kstrncmp(p, "tz=", 3)) { tz_min = num(p + 3); if (tz_min < -720 || tz_min > 840) tz_min = 0; }
            else if (!kstrncmp(p, "kbd=", 4)) kbd_set_layout(num(p + 4));
            else if (!kstrncmp(p, "depth=", 6)) set_depth = num(p + 6) != 0;
            else if (!kstrncmp(p, "magnify=", 8)) set_magnify = num(p + 8) != 0;
            else if (!kstrncmp(p, "notify=", 7)) set_notify = num(p + 7) != 0;
            else if (!kstrncmp(p, "reducet=", 8)) set_reduce_t = num(p + 8) != 0;
            else if (!kstrncmp(p, "radius=", 7)) theme.radius = num(p + 7);
            else if (!kstrncmp(p, "shadow=", 7)) theme.shadow = num(p + 7);
            else if (!kstrncmp(p, "blur=", 5)) theme.blur = num(p + 5);
            else if (!kstrncmp(p, "topbar=", 7)) theme.topbar = num(p + 7);
            else if (!kstrncmp(p, "docksz=", 7)) theme.docksz = num(p + 7);
            else if (!kstrncmp(p, "dockhide=", 9)) theme.dockhide = num(p + 9) != 0;
            else if (!kstrncmp(p, "font=", 5)) theme.font = num(p + 5);
            else if (!kstrncmp(p, "textsize=", 9)) theme.textsize = num(p + 9);
            else if (!kstrncmp(p, "wclock=", 7)) theme.wclock = num(p + 7);
            else if (!kstrncmp(p, "wsys=", 5)) theme.wsys = num(p + 5);
            else if (!kstrncmp(p, "wcal=", 5)) theme.wcal = num(p + 5);
            else if (!kstrncmp(p, "bigclk=", 7)) theme.bigclk = num(p + 7);
            else if (!kstrncmp(p, "iconsz=", 7)) theme.iconsz = num(p + 7);
            else for (int i = 0; i < NNK; i++) if (!kstrncmp(p, nkeys[i].key, kstrlen(nkeys[i].key))) { int v = num(p + kstrlen(nkeys[i].key)); *nkeys[i].p = v < nkeys[i].lo || v > nkeys[i].hi ? nkeys[i].def : v; }
            p = *nl ? nl + 1 : nl;
        }
    }
    no_rebuild = true; theme_apply(); no_rebuild = false;
}

/* rewrite SYSTEM.CFG: replace our keys, keep every other line */
void theme_save(void) {
    char old[800], out[1100];
    int n = 0;
    out[0] = 0;
    if (cfg_load(old, sizeof old)) {
        for (char *p = old; *p; ) {
            char *nl = p; while (*nl && *nl != '\n') nl++;
            int len = (int)(nl - p);
            bool ours = false;
            for (int i = 0; our_keys[i]; i++) if (!kstrncmp(p, our_keys[i], kstrlen(our_keys[i]))) ours = true;
            for (int i = 0; i < NNK; i++) if (!kstrncmp(p, nkeys[i].key, kstrlen(nkeys[i].key))) ours = true;
            if (!ours && len > 0 && n + len + 1 < 300) { memcpy(out + n, p, (size_t)len); n += len; out[n++] = '\n'; }
            p = *nl ? nl + 1 : nl;
        }
    }
    n += ksnprintf(out + n, sizeof out - (size_t)n,
        "accent=%d\ndarkmode=%d\nwallpaper=%d\nwpfit=%d\nwpfile=%s\nuser=%s\ntz=%d\nkbd=%d\ndepth=%d\nmagnify=%d\nnotify=%d\nreducet=%d\nradius=%d\nshadow=%d\nblur=%d\ntopbar=%d\ndocksz=%d\ndockhide=%d\nfont=%d\ntextsize=%d\nwclock=%d\nwsys=%d\nwcal=%d\nbigclk=%d\niconsz=%d\n",
        theme.accent, theme.dark_mode, theme.wp, theme.wpfit, theme.wpfile, theme.user, tz_min, kbd_layout(),
        set_depth ? 1 : 0, set_magnify ? 1 : 0, set_notify ? 1 : 0, set_reduce_t ? 1 : 0,
        theme.radius, theme.shadow, theme.blur, theme.topbar, theme.docksz, theme.dockhide ? 1 : 0,
        theme.font, theme.textsize, theme.wclock, theme.wsys, theme.wcal, theme.bigclk, theme.iconsz);
    for (int i = 0; i < NNK; i++) n += ksnprintf(out + n, sizeof out - (size_t)n, "%s%d\n", nkeys[i].key, *nkeys[i].p);
    sysprot_unlock(+1);
    fs_write_file(fs_root(), "SYSTEM.CFG", out, (uint32_t)n);
    sysprot_unlock(-1);
}

void theme_set_wallpaper(int id, const char *file) {
    theme.wp = id;
    if (file) kstrcpy_n(theme.wpfile, file, sizeof theme.wpfile);
    if (id == WP_DEPTH) set_depth = true;
    theme_apply();
    theme_save();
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

/* wallpaper that changes by itself: wpauto 1..4 = slideshow every 1/5/30/60 min, 5 = by time of day */
static bool wp_auto_tick(void) {
    static const int mins[5] = { 0, 1, 5, 30, 60 };
    static int slot = -2, idx = -1;
    int a = theme.wpauto;
    if (!a) { slot = -2; return false; }
    int cur;
    if (a == 5) {
        int h, m, s; rtc_get(&h, &m, &s);
        cur = h < 7 ? WP_STARS : h < 16 ? WP_DEPTH : h < 19 ? WP_SUNSET : h < 23 ? WP_CITY : WP_STARS;
        if (cur == theme.wp) { slot = cur; return false; }
        slot = cur; theme.wp = cur;
    } else {
        cur = (int)(ticks / 6000 / (uint64_t)mins[a]);
        if (slot == -2) { slot = cur; return false; }          /* first look: keep what is on screen */
        if (cur == slot) return false;
        slot = cur;
        char names[24][16]; int np = wp_list(names, 24), total = WP_PICTURE + np;
        if (idx < 0) idx = theme.wp < WP_PICTURE ? theme.wp : 0;
        idx = (idx + 1) % total;
        if (idx < WP_PICTURE) theme.wp = idx;
        else { theme.wp = WP_PICTURE; kstrcpy_n(theme.wpfile, names[idx - WP_PICTURE], sizeof theme.wpfile); }
    }
    if (theme.wp == WP_DEPTH) set_depth = true;
    theme_apply();                                             /* not saved: the disk keeps your chosen wallpaper */
    return true;
}

bool theme_tick(void) {
    static uint64_t last = ~0ULL;
    if (ticks / 100 == last) return false;                     /* once a second */
    last = ticks / 100;
    bool ch = wp_auto_tick();
    if (theme.dark_mode != 2) return ch;
    int h, m, s; rtc_get(&h, &m, &s);
    if (h == dark_hour) return ch;
    dark_hour = h;
    int d = auto_dark();
    if (d == theme.dark) return ch;
    theme_apply();
    return true;
}

