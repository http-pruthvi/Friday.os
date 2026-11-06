#include "kernel.h"

/* ============================================================================================
 * Friday OS - World Clock & Interactive Calendar
 * Uses rtc_get() and rtc_date() from kernel.
 * Free-standing C, pure integer math (no float/double), liquid-glass UI.
 * ============================================================================================ */

typedef struct {
    const char *city;
    const char *country;
    int offset_h;
    int offset_m;
} tz_info_t;

static const tz_info_t timezones[6] = {
    { "New Delhi", "India (IST)",       5, 30 },
    { "London",    "United Kingdom",    0,  0 },
    { "New York",  "United States",    -5,  0 },
    { "San Francisco", "United States",-8,  0 },
    { "Tokyo",     "Japan (JST)",       9,  0 },
    { "Sydney",    "Australia (AEST)", 10,  0 }
};

typedef struct {
    int  tab;          /* 0 = World Clock, 1 = Calendar */
    
    /* Real RTC time */
    int  cur_h, cur_m, cur_s;
    int  cur_y, cur_mo, cur_d;
    uint64_t last_rtc_tick;

    /* Calendar browse state */
    int  cal_y, cal_mo;
    int  selected_day;
} clock_app_t;

/* Sakamoto's algorithm for day of week: 0 = Sunday, 1 = Monday, ..., 6 = Saturday */
static int calc_day_of_week(int y, int m, int d) {
    static const int t[12] = { 0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4 };
    if (m < 3) y -= 1;
    int dow = (y + y / 4 - y / 100 + y / 400 + t[m - 1] + d) % 7;
    return (dow < 0) ? (dow + 7) : dow;
}

static bool is_leap_year(int y) {
    return ((y % 4 == 0 && y % 100 != 0) || (y % 400 == 0));
}

static int get_days_in_month(int y, int m) {
    static const int dim[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    if (m < 1 || m > 12) return 30;
    if (m == 2 && is_leap_year(y)) return 29;
    return dim[m - 1];
}

static const char *month_names[12] = {
    "January", "February", "March", "April", "May", "June",
    "July", "August", "September", "October", "November", "December"
};

static void update_rtc_data(clock_app_t *c) {
    rtc_get(&c->cur_h, &c->cur_m, &c->cur_s);
    rtc_date(&c->cur_y, &c->cur_mo, &c->cur_d);
    c->last_rtc_tick = ticks;
}

/* ============================================================================================
 * DRAWING
 * ============================================================================================ */

static void clock_draw_world(window_t *w, int cx, int cy, clock_app_t *c) {
    int win_w = w->w;
    int start_y = cy + 54;
    int card_w = (win_w - 50) / 2;
    int card_h = 88;

    for (int i = 0; i < 6; i++) {
        int row = i / 2;
        int col = i % 2;
        int kx = cx + 20 + col * (card_w + 10);
        int ky = start_y + row * (card_h + 10);

        /* Calculate local time for timezone */
        int total_mins = (c->cur_h * 60) + c->cur_m;
        int tz_offset_mins = (timezones[i].offset_h * 60) + timezones[i].offset_m;
        total_mins += tz_offset_mins;

        int day_diff = 0;
        if (total_mins < 0) {
            day_diff = -1;
            total_mins += 24 * 60;
        } else if (total_mins >= 24 * 60) {
            day_diff = 1;
            total_mins -= 24 * 60;
        }

        int th = total_mins / 60;
        int tm = total_mins % 60;
        int ts = c->cur_s;

        bool is_day = (th >= 6 && th < 18);

        /* Card background */
        gfx_rrect(kx, ky, card_w, card_h, 8, 0x00FFFFFF, 255);
        gfx_rrect_border(kx, ky, card_w, card_h, 8, COL_LINE, 255);

        /* City Name */
        gfx_text(&font_ub, kx + 12, ky + 12, timezones[i].city, COL_INK);
        gfx_text(&font_sm, kx + 12, ky + 28, timezones[i].country, COL_INK2);

        /* Day/Night Badge (Top Right) */
        int badge_w = 46;
        int bx = kx + card_w - badge_w - 10;
        int by = ky + 10;
        uint32_t b_bg = is_day ? 0x00FFF4E5 : 0x00ECEFF7;
        uint32_t b_fg = is_day ? COL_ORANGE : COL_INDIGO;
        gfx_rrect(bx, by, badge_w, 18, 9, b_bg, 255);
        gfx_text_c(&font_sm, bx + badge_w / 2, by + 2, is_day ? "Day" : "Night", b_fg);

        /* Time String HH:MM:SS */
        char time_buf[16];
        ksnprintf(time_buf, sizeof time_buf, "%02d:%02d:%02d", th, tm, ts);
        gfx_text(&font_med, kx + 12, ky + 52, time_buf, COL_INK);

        /* Day diff offset tag */
        if (day_diff != 0) {
            const char *dd_tag = (day_diff > 0) ? "+1 Day" : "-1 Day";
            gfx_text(&font_sm, kx + card_w - 48, ky + 58, dd_tag, COL_BLUE);
        }
    }
}

static void clock_draw_calendar(window_t *w, int cx, int cy, clock_app_t *c) {
    int win_w = w->w;
    int win_h = w->h - TITLE_H;

    /* Calendar Container Box */
    int cal_x = cx + 20;
    int cal_y = cy + 54;
    int cal_w = win_w - 40;
    int cal_h = win_h - 66;

    gfx_rrect(cal_x, cal_y, cal_w, cal_h, 8, 0x00FFFFFF, 255);
    gfx_rrect_border(cal_x, cal_y, cal_w, cal_h, 8, COL_LINE, 255);

    /* Month Navigation Header */
    int nav_y = cal_y + 14;

    /* Prev [<] Button */
    gfx_rrect(cal_x + 14, nav_y, 28, 24, 6, 0x00E2E5EC, 255);
    gfx_text_c(&font_ub, cal_x + 28, nav_y + 4, "<", COL_INK);

    /* Month + Year title */
    char my_buf[32];
    int mo_idx = (c->cal_mo >= 1 && c->cal_mo <= 12) ? (c->cal_mo - 1) : 0;
    ksnprintf(my_buf, sizeof my_buf, "%s %d", month_names[mo_idx], c->cal_y);
    gfx_text_c(&font_ub, cal_x + cal_w / 2, nav_y + 4, my_buf, COL_INK);

    /* Next [>] Button */
    gfx_rrect(cal_x + cal_w - 42, nav_y, 28, 24, 6, 0x00E2E5EC, 255);
    gfx_text_c(&font_ub, cal_x + cal_w - 28, nav_y + 4, ">", COL_INK);

    /* [Today] Button */
    int today_btn_w = 48;
    int today_btn_x = cal_x + cal_w - 42 - today_btn_w - 8;
    gfx_rrect(today_btn_x, nav_y, today_btn_w, 24, 6, COL_PILL, 255);
    gfx_text_c(&font_sm, today_btn_x + today_btn_w / 2, nav_y + 5, "Today", COL_BLUE);

    /* Day of week row (Su Mo Tu We Th Fr Sa) */
    static const char *dows[7] = { "Su", "Mo", "Tu", "We", "Th", "Fr", "Sa" };
    int dow_y = nav_y + 36;
    int cell_w = (cal_w - 28) / 7;

    for (int i = 0; i < 7; i++) {
        int dx = cal_x + 14 + i * cell_w;
        uint32_t dow_col = (i == 0 || i == 6) ? COL_INK2 : COL_INK;
        gfx_text_c(&font_ub, dx + cell_w / 2, dow_y, dows[i], dow_col);
    }

    gfx_line(cal_x + 14, dow_y + 20, cal_x + cal_w - 14, dow_y + 20, COL_LINE, 1);

    /* Dates Grid */
    int first_dow = calc_day_of_week(c->cal_y, c->cal_mo, 1);
    int total_days = get_days_in_month(c->cal_y, c->cal_mo);

    int grid_y = dow_y + 26;
    int cell_h = 32;

    int cur_col = first_dow;
    int cur_row = 0;

    for (int day = 1; day <= total_days; day++) {
        int cell_x = cal_x + 14 + cur_col * cell_w;
        int cell_cy = grid_y + cur_row * cell_h;

        bool is_today = (c->cal_y == c->cur_y && c->cal_mo == c->cur_mo && day == c->cur_d);
        bool is_selected = (day == c->selected_day);

        if (is_today) {
            /* Blue pill for today */
            gfx_circle(cell_x + cell_w / 2, cell_cy + 10, 13, COL_BLUE, 255);
        } else if (is_selected) {
            gfx_circle(cell_x + cell_w / 2, cell_cy + 10, 13, 0x00E2E5EC, 255);
        }

        char day_str[4];
        ksnprintf(day_str, sizeof day_str, "%d", day);

        uint32_t day_fg = is_today ? 0x00FFFFFF : (cur_col == 0 || cur_col == 6) ? COL_INK2 : COL_INK;
        gfx_text_c(&font_ui, cell_x + cell_w / 2, cell_cy + 3, day_str, day_fg);

        cur_col++;
        if (cur_col == 7) {
            cur_col = 0;
            cur_row++;
        }
    }
}

static void clock_draw(window_t *w, int cx, int cy) {
    clock_app_t *c = w->priv;
    int win_w = w->w;
    int win_h = w->h - TITLE_H;

    /* Background */
    gfx_fill_rect(cx, cy, win_w, win_h, COL_WIN);

    /* Header Bar: Title and Segmented Tabs */
    int top_y = cy + 12;
    gfx_text(&font_ub, cx + 20, top_y + 4, "Clock & Calendar", COL_INK);

    int tab_w = 88;
    int tab_h = 28;
    int tab2_x = cx + win_w - 20 - tab_w;
    int tab1_x = tab2_x - tab_w - 6;

    /* Tab 1: World Clock */
    uint32_t t1_bg = (c->tab == 0) ? COL_BLUE : 0x00E2E5EC;
    uint32_t t1_fg = (c->tab == 0) ? 0x00FFFFFF : COL_INK;
    gfx_rrect(tab1_x, top_y, tab_w, tab_h, 6, t1_bg, 255);
    gfx_text_c(&font_ui, tab1_x + tab_w / 2, top_y + 6, "Clocks", t1_fg);

    /* Tab 2: Calendar */
    uint32_t t2_bg = (c->tab == 1) ? COL_BLUE : 0x00E2E5EC;
    uint32_t t2_fg = (c->tab == 1) ? 0x00FFFFFF : COL_INK;
    gfx_rrect(tab2_x, top_y, tab_w, tab_h, 6, t2_bg, 255);
    gfx_text_c(&font_ui, tab2_x + tab_w / 2, top_y + 6, "Calendar", t2_fg);

    /* Divider */
    gfx_line(cx + 16, cy + 46, cx + win_w - 16, cy + 46, COL_LINE, 1);

    if (c->tab == 0) {
        clock_draw_world(w, cx, cy, c);
    } else {
        clock_draw_calendar(w, cx, cy, c);
    }
}

/* ============================================================================================
 * INPUT & EVENTS
 * ============================================================================================ */

static void clock_mouse(window_t *w, int lx, int ly, int buttons, int ev) {
    clock_app_t *c = w->priv;
    if (ev != 1 || !(buttons & 1)) return;

    int win_w = w->w;
    int top_y = 12;
    int tab_w = 88;
    int tab_h = 28;
    int tab2_x = win_w - 20 - tab_w;
    int tab1_x = tab2_x - tab_w - 6;

    /* Tab clicks */
    if (ly >= top_y && ly <= top_y + tab_h) {
        if (lx >= tab1_x && lx <= tab1_x + tab_w) {
            c->tab = 0;
            beep(600, 15);
            return;
        }
        if (lx >= tab2_x && lx <= tab2_x + tab_w) {
            c->tab = 1;
            beep(600, 15);
            return;
        }
    }

    /* Calendar Controls */
    if (c->tab == 1) {
        int cal_x = 20;
        int cal_y = 54;
        int cal_w = win_w - 40;
        int nav_y = cal_y + 14;

        /* Prev Month [<] */
        if (lx >= cal_x + 14 && lx <= cal_x + 42 && ly >= nav_y && ly <= nav_y + 24) {
            c->cal_mo--;
            if (c->cal_mo < 1) {
                c->cal_mo = 12;
                c->cal_y--;
            }
            beep(500, 15);
            return;
        }

        /* Next Month [>] */
        if (lx >= cal_x + cal_w - 42 && lx <= cal_x + cal_w - 14 && ly >= nav_y && ly <= nav_y + 24) {
            c->cal_mo++;
            if (c->cal_mo > 12) {
                c->cal_mo = 1;
                c->cal_y++;
            }
            beep(500, 15);
            return;
        }

        /* Today Button */
        int today_btn_w = 48;
        int today_btn_x = cal_x + cal_w - 42 - today_btn_w - 8;
        if (lx >= today_btn_x && lx <= today_btn_x + today_btn_w && ly >= nav_y && ly <= nav_y + 24) {
            c->cal_y = c->cur_y;
            c->cal_mo = c->cur_mo;
            c->selected_day = c->cur_d;
            beep(700, 20);
            return;
        }

        /* Day Click */
        int dow_y = nav_y + 36;
        int grid_y = dow_y + 26;
        int cell_w = (cal_w - 28) / 7;
        int cell_h = 32;
        int first_dow = calc_day_of_week(c->cal_y, c->cal_mo, 1);
        int total_days = get_days_in_month(c->cal_y, c->cal_mo);

        if (ly >= grid_y) {
            int click_row = (ly - grid_y) / cell_h;
            int click_col = (lx - (cal_x + 14)) / cell_w;
            if (click_col >= 0 && click_col < 7 && click_row >= 0) {
                int clicked_day = click_row * 7 + click_col - first_dow + 1;
                if (clicked_day >= 1 && clicked_day <= total_days) {
                    c->selected_day = clicked_day;
                    beep(650, 15);
                }
            }
        }
    }
}

static bool clock_poll(window_t *w) {
    clock_app_t *c = w->priv;

    /* Poll RTC every 50 ticks (half second) */
    if (ticks - c->last_rtc_tick >= 50) {
        int old_s = c->cur_s;
        update_rtc_data(c);
        if (c->cur_s != old_s) {
            return true; /* Trigger redraw for clock second hand */
        }
    }
    return false;
}

/* ============================================================================================
 * CONSTRUCTOR
 * ============================================================================================ */

window_t *app_clock(int x, int y) {
    window_t *w = kzalloc(sizeof *w);
    clock_app_t *c = kzalloc(sizeof *c);
    if (!w || !c) {
        kfree(w);
        kfree(c);
        return NULL;
    }

    w->x = x;
    w->y = y;
    w->w = 480;
    w->h = 360 + TITLE_H;
    kstrcpy_n(w->title, "Clock & Calendar", sizeof w->title);

    w->draw = clock_draw;
    w->mouse = clock_mouse;
    w->poll = clock_poll;
    w->animate = true;
    w->priv = c;

    update_rtc_data(c);
    c->cal_y = c->cur_y;
    c->cal_mo = c->cur_mo;
    c->selected_day = c->cur_d;

    return w;
}

