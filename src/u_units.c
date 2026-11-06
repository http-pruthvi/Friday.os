#include "kernel.h"

#define SCALE 1000000LL

typedef struct {
    const char *name;
    const char *symbol;
    int64_t factor; /* relative to base unit */
} unit_def_t;

typedef struct {
    const char *cat_name;
    int num_units;
    unit_def_t units[8];
} cat_def_t;

static const cat_def_t g_cats[] = {
    {
        "Length", 8,
        {
            { "Meters",       "m",   1000000LL },
            { "Kilometers",   "km",  1000000000LL },
            { "Centimeters",  "cm",  10000LL },
            { "Millimeters",  "mm",  1000LL },
            { "Miles",        "mi",  1609344000LL },
            { "Yards",        "yd",  914400LL },
            { "Feet",         "ft",  304800LL },
            { "Inches",       "in",  25400LL }
        }
    },
    {
        "Mass", 6,
        {
            { "Kilograms",    "kg",  1000000000LL },
            { "Grams",        "g",   1000000LL },
            { "Milligrams",   "mg",  1000LL },
            { "Tonnes",       "t",   1000000000000LL },
            { "Pounds",       "lb",  453592370LL },
            { "Ounces",       "oz",  28349523LL }
        }
    },
    {
        "Temperature", 3,
        {
            { "Celsius",      "deg C", 0 },
            { "Fahrenheit",   "deg F", 0 },
            { "Kelvin",       "K",     0 }
        }
    },
    {
        "Speed", 5,
        {
            { "Meters/sec",   "m/s",  1000000LL },
            { "Km/hour",      "km/h", 277778LL },
            { "Miles/hour",   "mph",  447040LL },
            { "Knots",        "kn",   514444LL },
            { "Feet/sec",     "ft/s", 304800LL }
        }
    },
    {
        "Data", 5,
        {
            { "Bytes",        "B",   1LL },
            { "Kilobytes",    "KB",  1024LL },
            { "Megabytes",    "MB",  1048576LL },
            { "Gigabytes",    "GB",  1073741824LL },
            { "Terabytes",    "TB",  1099511627776LL }
        }
    }
};
#define NUM_CATS (int)(sizeof g_cats / sizeof g_cats[0])

typedef struct {
    int cat;
    int from_idx;
    int to_idx;

    char in_buf[32];
    char out_buf[32];

    int dropdown_open; /* 0 = none, 1 = from dropdown, 2 = to dropdown */
    int pressed_btn;
    uint64_t press_tick;
} units_t;

/* ---- Conversion Engine (Zero Floats) ---- */

static int64_t parse_fixed(const char *s) {
    if (!s || !*s) return 0;
    bool neg = false;
    if (*s == '-') { neg = true; s++; }
    int64_t whole = 0;
    while (*s >= '0' && *s <= '9') {
        whole = whole * 10 + (*s - '0');
        s++;
    }
    int64_t frac = 0;
    int64_t div = 1;
    if (*s == '.') {
        s++;
        while (*s >= '0' && *s <= '9') {
            if (div < SCALE) {
                frac = frac * 10 + (*s - '0');
                div *= 10;
            }
            s++;
        }
    }
    while (div < SCALE) {
        frac *= 10;
        div *= 10;
    }
    int64_t res = whole * SCALE + frac;
    return neg ? -res : res;
}

static void format_fixed(char *buf, size_t sz, int64_t val) {
    bool neg = false;
    if (val < 0) { neg = true; val = -val; }
    int64_t whole = val / SCALE;
    int64_t frac  = val % SCALE;
    if (frac == 0) {
        if (neg) ksnprintf(buf, sz, "-%ld", whole);
        else     ksnprintf(buf, sz, "%ld", whole);
    } else {
        char fstr[8];
        ksnprintf(fstr, sizeof fstr, "%06ld", frac);
        int flen = (int)kstrlen(fstr);
        while (flen > 0 && fstr[flen - 1] == '0') fstr[--flen] = '\0';
        if (neg) ksnprintf(buf, sz, "-%ld.%s", whole, fstr);
        else     ksnprintf(buf, sz, "%ld.%s", whole, fstr);
    }
}

static void units_calc(units_t *s) {
    if (s->in_buf[0] == '\0') {
        s->out_buf[0] = '0';
        s->out_buf[1] = '\0';
        return;
    }
    int64_t in_val = parse_fixed(s->in_buf);

    if (s->cat == 2) {
        /* Temperature */
        int64_t c = 0;
        if (s->from_idx == 0)      c = in_val;
        else if (s->from_idx == 1) c = ((in_val - 32000000LL) * 5) / 9;
        else if (s->from_idx == 2) c = in_val - 273150000LL;

        int64_t out_val = 0;
        if (s->to_idx == 0)      out_val = c;
        else if (s->to_idx == 1) out_val = (c * 9) / 5 + 32000000LL;
        else if (s->to_idx == 2) out_val = c + 273150000LL;

        format_fixed(s->out_buf, sizeof s->out_buf, out_val);
    } else {
        int64_t num = g_cats[s->cat].units[s->from_idx].factor;
        int64_t den = g_cats[s->cat].units[s->to_idx].factor;
        if (den <= 0) den = 1;

        int64_t whole = in_val / den;
        int64_t rem   = in_val % den;
        int64_t out_val = whole * num + (rem * num) / den;

        format_fixed(s->out_buf, sizeof s->out_buf, out_val);
    }
}

static void units_append_char(units_t *s, char c) {
    size_t len = kstrlen(s->in_buf);
    if (c == '.') {
        for (size_t i = 0; i < len; i++) {
            if (s->in_buf[i] == '.') return;
        }
    }
    if (len + 1 < sizeof s->in_buf) {
        s->in_buf[len] = c;
        s->in_buf[len + 1] = '\0';
        units_calc(s);
    }
}

static void units_backspace(units_t *s) {
    size_t len = kstrlen(s->in_buf);
    if (len > 0) {
        s->in_buf[len - 1] = '\0';
        units_calc(s);
    }
}

static void units_clear(units_t *s) {
    s->in_buf[0] = '\0';
    s->out_buf[0] = '0';
    s->out_buf[1] = '\0';
}

static void units_toggle_sign(units_t *s) {
    if (s->in_buf[0] == '-') {
        for (size_t i = 0; s->in_buf[i]; i++) s->in_buf[i] = s->in_buf[i + 1];
    } else if (s->in_buf[0] != '\0') {
        char tmp[32];
        ksnprintf(tmp, sizeof tmp, "-%s", s->in_buf);
        kstrcpy_n(s->in_buf, tmp, sizeof s->in_buf);
    }
    units_calc(s);
}

static void units_swap(units_t *s) {
    int tmp = s->from_idx;
    s->from_idx = s->to_idx;
    s->to_idx = tmp;
    beep(650, 20);
    units_calc(s);
}

/* ---- Drawing ---- */

typedef struct {
    const char *label;
    int col, row, colspan;
} kbtn_t;

static const kbtn_t key_btns[] = {
    { "7",    0, 0, 1 },
    { "8",    1, 0, 1 },
    { "9",    2, 0, 1 },
    { "C",    3, 0, 1 },

    { "4",    0, 1, 1 },
    { "5",    1, 1, 1 },
    { "6",    2, 1, 1 },
    { "Bksp", 3, 1, 1 },

    { "1",    0, 2, 1 },
    { "2",    1, 2, 1 },
    { "3",    2, 2, 1 },
    { "+/-",  3, 2, 1 },

    { "0",    0, 3, 1 },
    { ".",    1, 3, 1 },
    { "Swap Units", 2, 3, 2 },
};
#define KEY_BTN_COUNT (int)(sizeof key_btns / sizeof key_btns[0])

static void units_draw(window_t *w, int cx, int cy) {
    units_t *s = w->priv;

    /* Window Background */
    gfx_fill_rect(cx, cy, w->w, w->h - TITLE_H, COL_WIN);

    /* 1. Category Switcher Tabs */
    int cat_y = cy + 10;
    int cat_h = 28;
    int gap = 6;
    int cat_w = (w->w - 28 - (NUM_CATS - 1) * gap) / NUM_CATS;

    for (int i = 0; i < NUM_CATS; i++) {
        int x = cx + 14 + i * (cat_w + gap);
        bool active = (s->cat == i);
        uint32_t bg = active ? COL_BLUE : COL_SIDEBAR;
        uint32_t fg = active ? 0x00FFFFFF : COL_INK;
        gfx_rrect(x, cat_y, cat_w, cat_h, 6, bg, 255);
        gfx_text_c(&font_sm, x + cat_w / 2, cat_y + 6, g_cats[i].cat_name, fg);
    }

    /* 2. From Panel */
    int card_w = w->w - 28;
    int from_y = cy + 48;
    int card_h = 56;

    gfx_rrect_v(cx + 14, from_y, card_w, card_h, 8, 0x00FFFFFF, 0x00F8FAFC, 255);
    gfx_rrect_border(cx + 14, from_y, card_w, card_h, 8, COL_BLUE, 200);

    gfx_text(&font_sm, cx + 24, from_y + 8, "From", COL_INK2);

    const char *in_disp = s->in_buf[0] ? s->in_buf : "0";
    gfx_text(&font_med, cx + 24, from_y + 24, in_disp, COL_INK);

    /* From Unit Dropdown Button */
    int btn_unit_w = 120;
    int btn_unit_h = 32;
    int from_btn_x = cx + 14 + card_w - btn_unit_w - 12;
    int from_btn_y = from_y + 12;
    gfx_rrect(from_btn_x, from_btn_y, btn_unit_w, btn_unit_h, 6, COL_PILL, 255);
    gfx_rrect_border(from_btn_x, from_btn_y, btn_unit_w, btn_unit_h, 6, COL_BLUE, 140);

    char from_label[32];
    ksnprintf(from_label, sizeof from_label, "%s v", g_cats[s->cat].units[s->from_idx].symbol);
    gfx_text_c(&font_ui, from_btn_x + btn_unit_w / 2, from_btn_y + 7, from_label, COL_BLUE);

    /* Quick Swap Button in between */
    int swap_y = from_y + card_h + 8;
    int swap_w = 40;
    int swap_h = 24;
    int swap_x = cx + w->w / 2 - swap_w / 2;
    gfx_rrect(swap_x, swap_y, swap_w, swap_h, 12, COL_SIDEBAR, 255);
    gfx_rrect_border(swap_x, swap_y, swap_w, swap_h, 12, COL_LINE, 180);
    gfx_text_c(&font_sm, swap_x + swap_w / 2, swap_y + 4, "< >", COL_INK);

    /* 3. To Panel */
    int to_y = swap_y + swap_h + 8;
    gfx_rrect_v(cx + 14, to_y, card_w, card_h, 8, 0x00FFFFFF, 0x00F8FAFC, 255);
    gfx_rrect_border(cx + 14, to_y, card_w, card_h, 8, COL_LINE, 180);

    gfx_text(&font_sm, cx + 24, to_y + 8, "To", COL_INK2);

    const char *out_disp = s->out_buf[0] ? s->out_buf : "0";
    gfx_text(&font_med, cx + 24, to_y + 24, out_disp, COL_INK);

    /* To Unit Dropdown Button */
    int to_btn_x = cx + 14 + card_w - btn_unit_w - 12;
    int to_btn_y = to_y + 12;
    gfx_rrect(to_btn_x, to_btn_y, btn_unit_w, btn_unit_h, 6, COL_SIDEBAR, 255);
    gfx_rrect_border(to_btn_x, to_btn_y, btn_unit_w, btn_unit_h, 6, COL_LINE, 140);

    char to_label[32];
    ksnprintf(to_label, sizeof to_label, "%s v", g_cats[s->cat].units[s->to_idx].symbol);
    gfx_text_c(&font_ui, to_btn_x + btn_unit_w / 2, to_btn_y + 7, to_label, COL_INK);

    /* 4. Numeric Keypad */
    int key_y = to_y + card_h + 16;
    int kcols = 4;
    int kgap = 8;
    int kbtn_w = (card_w - (kcols - 1) * kgap) / kcols;
    int kbtn_h = 42;

    for (int i = 0; i < KEY_BTN_COUNT; i++) {
        const kbtn_t *b = &key_btns[i];
        int bx = cx + 14 + b->col * (kbtn_w + kgap);
        int by = key_y + b->row * (kbtn_h + kgap);
        int bw = kbtn_w * b->colspan + (b->colspan - 1) * kgap;

        uint32_t bg = 0x00FFFFFF;
        uint32_t fg = COL_INK;

        if (b->label[0] == 'C' && b->label[1] == '\0') {
            bg = 0x00FEE2E2; fg = 0x00DC2626;
        } else if (b->label[0] == 'S' || b->label[0] == 'B') {
            bg = COL_SIDEBAR; fg = 0x00334155;
        } else if (b->label[0] == '+' && b->label[1] == '/') {
            bg = COL_SIDEBAR; fg = 0x00334155;
        }

        if (s->pressed_btn == i && (ticks - s->press_tick < 15)) {
            bg = COL_PILL;
        }

        gfx_rrect(bx, by, bw, kbtn_h, 6, bg, 255);
        gfx_rrect_border(bx, by, bw, kbtn_h, 6, COL_LINE, 120);

        if (b->label[1] == '\0' && (b->label[0] >= '0' && b->label[0] <= '9')) {
            gfx_text_c(&font_ub, bx + bw / 2, by + 10, b->label, fg);
        } else {
            gfx_text_c(&font_ui, bx + bw / 2, by + 12, b->label, fg);
        }
    }

    /* 5. Dropdown Popup Overlay */
    if (s->dropdown_open != 0) {
        int target_y = (s->dropdown_open == 1) ? (from_btn_y + btn_unit_h + 4) : (to_btn_y + btn_unit_h + 4);
        int target_x = (s->dropdown_open == 1) ? from_btn_x : to_btn_x;
        int num_items = g_cats[s->cat].num_units;
        int item_h = 26;
        int pop_h = num_items * item_h + 8;
        int pop_w = 140;
        int pop_x = target_x + btn_unit_w - pop_w;

        gfx_glass(pop_x, target_y, pop_w, pop_h, 8, 0x00FFFFFF, 245, 6);
        gfx_rrect_border(pop_x, target_y, pop_w, pop_h, 8, COL_LINE, 220);

        for (int u = 0; u < num_items; u++) {
            int iy = target_y + 4 + u * item_h;
            bool selected = (s->dropdown_open == 1) ? (s->from_idx == u) : (s->to_idx == u);
            if (selected) {
                gfx_rrect(pop_x + 4, iy, pop_w - 8, item_h, 4, COL_PILL, 255);
            }
            char item_str[48];
            ksnprintf(item_str, sizeof item_str, "%s (%s)", g_cats[s->cat].units[u].name, g_cats[s->cat].units[u].symbol);
            gfx_text(&font_sm, pop_x + 10, iy + 5, item_str, selected ? COL_BLUE : COL_INK);
        }
    }
}

static void units_mouse(window_t *w, int lx, int ly, int buttons, int ev) {
    units_t *s = w->priv;
    if (ev != 1 || !(buttons & 1)) return;

    /* If dropdown is open, handle popup item selection */
    if (s->dropdown_open != 0) {
        int card_w = w->w - 28;
        int btn_unit_w = 120;
        int btn_unit_h = 32;
        int from_btn_x = 14 + card_w - btn_unit_w - 12;
        int from_btn_y = 48 + 12;
        int to_btn_y = from_btn_y + 56 + 24 + 16;
        int target_y = (s->dropdown_open == 1) ? (from_btn_y + btn_unit_h + 4) : (to_btn_y + btn_unit_h + 4);
        int pop_w = 140;
        int pop_x = from_btn_x + btn_unit_w - pop_w;
        int num_items = g_cats[s->cat].num_units;
        int item_h = 26;
        int pop_h = num_items * item_h + 8;

        if (lx >= pop_x && lx <= pop_x + pop_w && ly >= target_y && ly <= target_y + pop_h) {
            int selected_u = (ly - (target_y + 4)) / item_h;
            if (selected_u >= 0 && selected_u < num_items) {
                if (s->dropdown_open == 1) s->from_idx = selected_u;
                else s->to_idx = selected_u;
                beep(600, 15);
                units_calc(s);
            }
        }
        s->dropdown_open = 0;
        return;
    }

    /* 1. Category Tabs */
    int cat_y = 10;
    int cat_h = 28;
    int gap = 6;
    int cat_w = (w->w - 28 - (NUM_CATS - 1) * gap) / NUM_CATS;
    if (ly >= cat_y && ly <= cat_y + cat_h) {
        for (int i = 0; i < NUM_CATS; i++) {
            int x = 14 + i * (cat_w + gap);
            if (lx >= x && lx <= x + cat_w) {
                s->cat = i;
                s->from_idx = 0;
                s->to_idx = (g_cats[i].num_units > 1) ? 1 : 0;
                beep(600, 20);
                units_calc(s);
                return;
            }
        }
    }

    /* 2. Unit Dropdown Buttons */
    int card_w = w->w - 28;
    int btn_unit_w = 120;
    int btn_unit_h = 32;
    int from_btn_x = 14 + card_w - btn_unit_w - 12;
    int from_btn_y = 48 + 12;
    int to_btn_x = from_btn_x;
    int to_btn_y = from_btn_y + 56 + 24 + 16;

    if (lx >= from_btn_x && lx <= from_btn_x + btn_unit_w && ly >= from_btn_y && ly <= from_btn_y + btn_unit_h) {
        s->dropdown_open = 1;
        beep(550, 15);
        return;
    }
    if (lx >= to_btn_x && lx <= to_btn_x + btn_unit_w && ly >= to_btn_y && ly <= to_btn_y + btn_unit_h) {
        s->dropdown_open = 2;
        beep(550, 15);
        return;
    }

    /* Middle Swap Button */
    int swap_y = 48 + 56 + 8;
    int swap_w = 40;
    int swap_h = 24;
    int swap_x = w->w / 2 - swap_w / 2;
    if (lx >= swap_x && lx <= swap_x + swap_w && ly >= swap_y && ly <= swap_y + swap_h) {
        units_swap(s);
        return;
    }

    /* 3. Numeric Keypad */
    int key_y = to_btn_y + 44 + 16;
    int kcols = 4;
    int kgap = 8;
    int kbtn_w = (card_w - (kcols - 1) * kgap) / kcols;
    int kbtn_h = 42;

    for (int i = 0; i < KEY_BTN_COUNT; i++) {
        const kbtn_t *b = &key_btns[i];
        int bx = 14 + b->col * (kbtn_w + kgap);
        int by = key_y + b->row * (kbtn_h + kgap);
        int bw = kbtn_w * b->colspan + (b->colspan - 1) * kgap;

        if (lx >= bx && lx <= bx + bw && ly >= by && ly <= by + kbtn_h) {
            s->pressed_btn = i;
            s->press_tick = ticks;
            beep(750, 15);

            if (b->label[0] >= '0' && b->label[0] <= '9') {
                units_append_char(s, b->label[0]);
            } else if (b->label[0] == '.') {
                units_append_char(s, '.');
            } else if (b->label[0] == 'C') {
                units_clear(s);
            } else if (b->label[0] == 'B') {
                units_backspace(s);
            } else if (b->label[0] == '+') {
                units_toggle_sign(s);
            } else if (b->label[0] == 'S') {
                units_swap(s);
            }
            return;
        }
    }
}

static void units_key(window_t *w, int ch) {
    units_t *s = w->priv;
    if (s->dropdown_open != 0) {
        s->dropdown_open = 0;
        return;
    }

    if (ch >= '0' && ch <= '9') {
        units_append_char(s, (char)ch);
    } else if (ch == '.') {
        units_append_char(s, '.');
    } else if (ch == 8 || ch == KEY_DEL) {
        units_backspace(s);
    } else if (ch == 27 || ch == 'c' || ch == 'C') {
        units_clear(s);
    } else if (ch == 's' || ch == 'S') {
        units_swap(s);
    }
}

window_t *app_units(int x, int y) {
    window_t *w = kzalloc(sizeof *w);
    units_t  *s = kzalloc(sizeof *s);
    if (!w || !s) {
        kfree(w);
        kfree(s);
        return NULL;
    }

    w->x = x;
    w->y = y;
    w->w = 420;
    w->h = 470 + TITLE_H;
    kstrcpy_n(w->title, "Unit Converter", sizeof w->title);

    w->draw = units_draw;
    w->key = units_key;
    w->mouse = units_mouse;
    w->priv = s;

    s->cat = 0; /* Length */
    s->from_idx = 0; /* Meters */
    s->to_idx = 6;   /* Feet */
    kstrcpy_n(s->in_buf, "1", sizeof s->in_buf);
    units_calc(s);

    s->pressed_btn = -1;
    return w;
}

