/* ============================================================================================
 * u_hub.c - App Hub & All Applications Catalog for Friday OS
 * Owned by Pruthvi. Freestanding C, no float, no libc.
 *
 * Provides a searchable, categorized, fully scrollable application launcher for all 36+ apps.
 * Works seamlessly inside a window so users can browse and launch any app without screen cutoff.
 * ============================================================================================ */
#include "kernel.h"

#define WIN_W 640
#define WIN_H 480

#define COL_CARD_BG   0x00FFFFFF
#define COL_CARD_HOV  0x00EBF2FC
#define COL_CARD_BRD  0x00D0DCEB
#define COL_CARD_ACT  0x00D6E6FB

typedef enum {
    CAT_ALL = 0,
    CAT_OFFICE,
    CAT_STEM,
    CAT_CREATIVE,
    CAT_GAMES,
    CAT_SYSTEM,
    CAT_COUNT
} app_cat_t;

typedef struct {
    const char *name;
    const char *desc;
    app_cat_t   cat;
    bool        is_user;
    int         id;
} hub_entry_t;

typedef struct {
    char        query[32];
    int         qlen;
    app_cat_t   active_cat;
    int         scroll_y;
    int         max_scroll;
    int         hover_idx;
} hub_state_t;

static inline bool in_rect(int x, int y, int rx, int ry, int rw, int rh) {
    return x >= rx && x < rx + rw && y >= ry && y < ry + rh;
}

static const char *cat_names[CAT_COUNT] = {
    "All Apps", "Office", "STEM & Dev", "Creative", "Games", "System"
};

/* Categorized registry of all apps */
static const hub_entry_t all_entries[] = {
    /* Office & Productivity */
    { "Spreadsheet",     "Tables & Formulas", CAT_OFFICE,   true,  19 },
    { "Markdown Notes",  "Rich Notes Editor", CAT_OFFICE,   true,  18 },
    { "Todo & Schedule", "Tasks & Timetable", CAT_OFFICE,   true,  8  },
    { "Sticky Notes",    "Desktop Notes",     CAT_OFFICE,   true,  10 },
    { "Contacts",        "Address Book",      CAT_OFFICE,   true,  21 },
    { "Pomodoro",        "Focus & Interval",  CAT_OFFICE,   true,  9  },
    { "World Clock",     "Timezones & Cal",   CAT_OFFICE,   true,  11 },
    { "Flashcards",      "Study & Memory",    CAT_OFFICE,   true,  12 },

    /* STEM & Dev */
    { "Calculator",      "Sci & Programmer",  CAT_STEM,     true,  2  },
    { "Unit Converter",  "Units & Metric",    CAT_STEM,     true,  3  },
    { "Logic Gates",     "Circuits & Truth",  CAT_STEM,     true,  13 },
    { "K-Map Solver",    "Logic Minimizer",   CAT_STEM,     true,  14 },
    { "Algorithms",      "Sorting & Search",  CAT_STEM,     true,  15 },
    { "Function Plotter","2D Math Curves",    CAT_STEM,     true,  17 },
    { "Hex Viewer",      "Binary Inspector",  CAT_STEM,     true,  16 },
    { "System Monitor",  "CPU & RAM Graphs",  CAT_STEM,     true,  20 },

    /* Creative & Media */
    { "Piano",           "Keyboard Synth",    CAT_CREATIVE, true,  22 },
    { "Pixel Art",       "16x16 Sprite Draw", CAT_CREATIVE, true,  23 },
    { "Sound Lab",       "Oscilloscope Tone", CAT_CREATIVE, true,  24 },
    { "Photos",          "Image Viewer",      CAT_CREATIVE, false, 4  },
    { "Paint",           "Drawing Canvas",    CAT_CREATIVE, false, 6  },
    { "Music Player",    "WAV Audio Player",  CAT_CREATIVE, false, 5  },

    /* Games */
    { "Chess",           "Minimax AI Engine", CAT_GAMES,    true,  7  },
    { "Tetris",          "Block Puzzle",      CAT_GAMES,    true,  6  },
    { "Minesweeper",     "Logic Grid",        CAT_GAMES,    true,  5  },
    { "2048",            "Number Slider",     CAT_GAMES,    true,  4  },
    { "Snake",           "Classic Arcade",    CAT_GAMES,    true,  1  },
    { "Breakout",        "Paddle & Brick",    CAT_GAMES,    false, 7  },

    /* System & Built-in */
    { "Terminal",        "Command Shell",     CAT_SYSTEM,   false, 0  },
    { "Files",           "Storage Explorer",  CAT_SYSTEM,   false, 2  },
    { "Notepad",         "Simple Text File",  CAT_SYSTEM,   false, 3  },
    { "Browser",         "HTML Web Viewer",   CAT_SYSTEM,   false, 1  },
    { "Packages",        "Software Store",    CAT_SYSTEM,   false, 8  },
    { "Tasks",           "Process Manager",   CAT_SYSTEM,   false, 9  },
    { "Settings",        "System Preferences",CAT_SYSTEM,   false, 10 },
    { "About Friday OS", "System & Hardware", CAT_SYSTEM,   false, 11 },
};
static const int num_all_entries = (int)(sizeof all_entries / sizeof all_entries[0]);

static bool match_query(const char *name, const char *desc, const char *q, int qlen) {
    if (!qlen) return true;
    for (int i = 0; name[i]; i++) {
        int k = 0;
        while (k < qlen) {
            char a = name[i + k], b = q[k];
            if (a >= 'A' && a <= 'Z') a += 32;
            if (b >= 'A' && b <= 'Z') b += 32;
            if (a != b) break;
            k++;
        }
        if (k == qlen) return true;
    }
    if (desc) {
        for (int i = 0; desc[i]; i++) {
            int k = 0;
            while (k < qlen) {
                char a = desc[i + k], b = q[k];
                if (a >= 'A' && a <= 'Z') a += 32;
                if (b >= 'A' && b <= 'Z') b += 32;
                if (a != b) break;
                k++;
            }
            if (k == qlen) return true;
        }
    }
    return false;
}

static void hub_draw(window_t *w, int cx, int cy) {
    hub_state_t *st = (hub_state_t *)w->priv;
    if (!st) return;

    int ww = w->w, wh = w->h - TITLE_H;

    /* Background */
    gfx_fill_rect(cx, cy, ww, wh, COL_WIN);

    /* Header Bar */
    int hdr_h = 88;
    gfx_fill_rect(cx, cy, ww, hdr_h, 0x00F8FAFC);
    gfx_line(cx, cy + hdr_h, cx + ww, cy + hdr_h, COL_CARD_BRD, 1);

    /* Search Input Box */
    int sb_x = cx + 16, sb_y = cy + 12, sb_w = 320, sb_h = 32;
    gfx_rrect(sb_x, sb_y, sb_w, sb_h, 8, 0x00FFFFFF, 255);
    gfx_rrect_border(sb_x, sb_y, sb_w, sb_h, 8, st->qlen ? COL_BLUE : COL_CARD_BRD, 1);

    /* Magnifier icon */
    gfx_circle(sb_x + 14, sb_y + 14, 5, 0x008899B0, 0);
    gfx_circle(sb_x + 14, sb_y + 14, 4, 0x00FFFFFF, 0);
    gfx_line(sb_x + 18, sb_y + 18, sb_x + 23, sb_y + 23, 0x008899B0, 2);

    if (st->qlen > 0) {
        int tx = gfx_text(&font_ui, sb_x + 28, sb_y + 8, st->query, COL_INK);
        if ((ticks / 40) % 2 == 0) {
            gfx_fill_rect(tx + 2, sb_y + 7, 2, 18, COL_BLUE);
        }
    } else {
        gfx_text(&font_ui, sb_x + 28, sb_y + 8, "Search all apps (type to filter)...", COL_INK2);
    }

    /* Category Filter Pills */
    int cat_y = cy + 52;
    int cat_x = cx + 16;
    for (int i = 0; i < CAT_COUNT; i++) {
        int tw = gfx_text_w(&font_sm, cat_names[i]) + 18;
        bool active = (st->active_cat == (app_cat_t)i);
        bool hot = in_rect(mouse.x, mouse.y, cat_x, cat_y, tw, 24);

        uint32_t bg = active ? COL_BLUE : (hot ? COL_CARD_HOV : 0x00EDF2F7);
        uint32_t fg = active ? 0x00FFFFFF : (hot ? COL_BLUE : COL_INK);

        gfx_rrect(cat_x, cat_y, tw, 24, 6, bg, 255);
        gfx_text(&font_sm, cat_x + 9, cat_y + 5, cat_names[i], fg);
        cat_x += tw + 8;
    }

    /* Grid Area */
    int grid_top = cy + hdr_h + 8;
    int grid_h = wh - hdr_h - 16;
    int cols = 3;
    int card_w = (ww - 32 - (cols - 1) * 12) / cols;
    int card_h = 58;

    /* Filter entries */
    int matched[64];
    int count = 0;
    for (int i = 0; i < num_all_entries && count < 64; i++) {
        if (st->active_cat != CAT_ALL && all_entries[i].cat != st->active_cat) continue;
        if (!match_query(all_entries[i].name, all_entries[i].desc, st->query, st->qlen)) continue;
        matched[count++] = i;
    }

    int total_rows = (count + cols - 1) / cols;
    int content_h = total_rows * (card_h + 10) + 16;
    st->max_scroll = content_h > grid_h ? content_h - grid_h : 0;
    if (st->scroll_y > st->max_scroll) st->scroll_y = st->max_scroll;
    if (st->scroll_y < 0) st->scroll_y = 0;

    /* Result count badge in header */
    char cbuf[32];
    ksnprintf(cbuf, sizeof cbuf, "%d apps found", count);
    gfx_text(&font_sm, cx + ww - gfx_text_w(&font_sm, cbuf) - 20, cy + 20, cbuf, COL_INK2);

    /* Render cards */
    st->hover_idx = -1;
    for (int idx = 0; idx < count; idx++) {
        int r = idx / cols;
        int c = idx % cols;
        int kx = cx + 16 + c * (card_w + 12);
        int ky = grid_top + r * (card_h + 10) - st->scroll_y;

        if (ky + card_h < grid_top || ky > cy + wh) continue;

        bool hot = in_rect(mouse.x, mouse.y, kx, ky, card_w, card_h);
        if (hot) st->hover_idx = idx;

        uint32_t cbg = hot ? COL_CARD_HOV : COL_CARD_BG;
        uint32_t cbrd = hot ? COL_BLUE : COL_CARD_BRD;

        gfx_rrect(kx, ky, card_w, card_h, 10, cbg, 255);
        gfx_rrect_border(kx, ky, card_w, card_h, 10, cbrd, 1);

        /* Icon */
        const hub_entry_t *ent = &all_entries[matched[idx]];
        pkg_icon(kx + 8, ky + 9, 40, ent->name);

        /* App Title & Desc */
        gfx_text(&font_ub, kx + 56, ky + 12, ent->name, hot ? COL_BLUE : COL_INK);
        gfx_text(&font_sm, kx + 56, ky + 32, ent->desc, COL_INK2);
    }

    /* Scrollbar if needed */
    if (st->max_scroll > 0) {
        int sb_track_h = grid_h;
        int sb_thumb_h = (grid_h * grid_h) / content_h;
        if (sb_thumb_h < 24) sb_thumb_h = 24;
        int sb_thumb_y = grid_top + (st->scroll_y * (sb_track_h - sb_thumb_h)) / st->max_scroll;

        gfx_rrect(cx + ww - 8, sb_thumb_y, 5, sb_thumb_h, 3, 0x008090A8, 140);
    }
}

static void hub_key(window_t *w, int ch) {
    hub_state_t *st = (hub_state_t *)w->priv;
    if (!st) return;

    if (ch == 27) { /* Esc clears query or closes */
        if (st->qlen > 0) {
            st->qlen = 0;
            st->query[0] = 0;
            st->scroll_y = 0;
        }
    } else if (ch == '\b') {
        if (st->qlen > 0) {
            st->query[--st->qlen] = 0;
            st->scroll_y = 0;
        }
    } else if (ch >= 32 && ch < 127) {
        if (st->qlen < (int)sizeof st->query - 1) {
            st->query[st->qlen++] = (char)ch;
            st->query[st->qlen] = 0;
            st->scroll_y = 0;
        }
    } else if (ch == KEY_UP) {
        st->scroll_y -= 40;
        if (st->scroll_y < 0) st->scroll_y = 0;
    } else if (ch == KEY_DOWN) {
        st->scroll_y += 40;
        if (st->scroll_y > st->max_scroll) st->scroll_y = st->max_scroll;
    } else if (ch == KEY_PGUP) {
        st->scroll_y -= 160;
        if (st->scroll_y < 0) st->scroll_y = 0;
    } else if (ch == KEY_PGDN) {
        st->scroll_y += 160;
        if (st->scroll_y > st->max_scroll) st->scroll_y = st->max_scroll;
    }
}

static void hub_mouse(window_t *w, int lx, int ly, int buttons, int ev) {
    hub_state_t *st = (hub_state_t *)w->priv;
    if (!st || ev != 1 || !(buttons & 1)) return;

    /* Category pills */
    int cat_y = 52;
    int cat_x = 16;
    for (int i = 0; i < CAT_COUNT; i++) {
        int tw = gfx_text_w(&font_sm, cat_names[i]) + 18;
        if (in_rect(lx, ly, cat_x, cat_y, tw, 24)) {
            st->active_cat = (app_cat_t)i;
            st->scroll_y = 0;
            return;
        }
        cat_x += tw + 8;
    }

    /* Cards click */
    int hdr_h = 88;
    int grid_top = hdr_h + 8;
    int cols = 3;
    int card_w = (w->w - 32 - (cols - 1) * 12) / cols;
    int card_h = 58;

    int matched[64];
    int count = 0;
    for (int i = 0; i < num_all_entries && count < 64; i++) {
        if (st->active_cat != CAT_ALL && all_entries[i].cat != st->active_cat) continue;
        if (!match_query(all_entries[i].name, all_entries[i].desc, st->query, st->qlen)) continue;
        matched[count++] = i;
    }

    for (int idx = 0; idx < count; idx++) {
        int r = idx / cols;
        int c = idx % cols;
        int kx = 16 + c * (card_w + 12);
        int ky = grid_top + r * (card_h + 10) - st->scroll_y;

        if (in_rect(lx, ly, kx, ky, card_w, card_h)) {
            const hub_entry_t *ent = &all_entries[matched[idx]];
            if (ent->is_user) {
                wm_launch_user(ent->id);
            } else {
                wm_launch(ent->id);
            }
            return;
        }
    }
}

static void hub_wheel(window_t *w, int dz) {
    hub_state_t *st = (hub_state_t *)w->priv;
    if (!st) return;

    st->scroll_y -= dz * 36;
    if (st->scroll_y < 0) st->scroll_y = 0;
    if (st->scroll_y > st->max_scroll) st->scroll_y = st->max_scroll;
}

static void hub_destroy(window_t *w) {
    (void)w;
}

window_t *app_hub(int x, int y) {
    window_t *w = kzalloc(sizeof *w);
    if (!w) return NULL;

    hub_state_t *st = kzalloc(sizeof *st);
    if (!st) { kfree(w); return NULL; }

    kstrcpy_n(w->title, "App Hub", sizeof w->title);
    w->x       = x;
    w->y       = y;
    w->w       = WIN_W;
    w->h       = WIN_H;
    w->draw    = hub_draw;
    w->key     = hub_key;
    w->mouse   = hub_mouse;
    w->wheel   = hub_wheel;
    w->destroy = hub_destroy;
    w->priv    = st;

    return w;
}
