#include "kernel.h"

/* ============================================================================================
 * Friday OS - Pomodoro Timer (25m Work / 5m Short Break / 15m Long Break)
 * Written by Pruthvi. Free-standing C, integer-only, ticks (100 Hz), liquid-glass UI.
 * ============================================================================================ */

#define MODE_WORK   0  /* 25 min */
#define MODE_SHORT  1  /* 5 min */
#define MODE_LONG   2  /* 15 min */

static const int mode_durations[3] = { 25 * 60, 5 * 60, 15 * 60 };
static const char *mode_titles[3] = { "Focus Session", "Short Break", "Long Break" };

typedef struct {
    int      mode;
    bool     running;
    int      remaining_sec;
    int      total_sec;
    int      completed_count;

    uint64_t last_tick;
    int      accum_ticks;
} pomo_t;

static void pomo_set_mode(pomo_t *p, int mode) {
    if (mode < 0 || mode > 2) mode = 0;
    p->mode = mode;
    p->running = false;
    p->total_sec = mode_durations[mode];
    p->remaining_sec = p->total_sec;
    p->accum_ticks = 0;
}

static void pomo_trigger_alarm(void) {
    beep(587, 80);
    beep(880, 120);
}

static void pomo_advance_cycle(pomo_t *p) {
    pomo_trigger_alarm();

    if (p->mode == MODE_WORK) {
        p->completed_count++;
        if ((p->completed_count % 4) == 0) {
            pomo_set_mode(p, MODE_LONG);
        } else {
            pomo_set_mode(p, MODE_SHORT);
        }
    } else {
        pomo_set_mode(p, MODE_WORK);
    }
}

/* ============================================================================================
 * DRAWING
 * ============================================================================================ */

static void pomo_draw(window_t *w, int cx, int cy) {
    pomo_t *p = w->priv;
    int win_w = w->w;
    int win_h = w->h - TITLE_H;

    /* Background */
    gfx_fill_rect(cx, cy, win_w, win_h, COL_WIN);

    /* 1. Mode Segmented Selector at top */
    int seg_y = cy + 16;
    int seg_w = (win_w - 40) / 3;
    int seg_h = 30;

    for (int m = 0; m < 3; m++) {
        int sx = cx + 20 + m * seg_w;
        bool is_active = (p->mode == m);
        uint32_t bg = is_active ? COL_BLUE : 0x00E2E5EC;
        uint32_t fg = is_active ? 0x00FFFFFF : COL_INK;

        gfx_rrect(sx + 2, seg_y, seg_w - 4, seg_h, 6, bg, 255);

        const char *lbl = (m == 0) ? "Focus" : (m == 1) ? "Short" : "Long";
        gfx_text_c(&font_ui, sx + seg_w / 2, seg_y + 7, lbl, fg);
    }

    /* 2. Main Timer Card */
    int card_x = cx + 20;
    int card_y = seg_y + seg_h + 16;
    int card_w = win_w - 40;
    int card_h = 160;

    gfx_shadow(card_x, card_y, card_w, card_h, 10, 4, 30);
    gfx_rrect(card_x, card_y, card_w, card_h, 10, 0x00FFFFFF, 255);
    gfx_rrect_border(card_x, card_y, card_w, card_h, 10, COL_LINE, 255);

    /* Session Mode Badge inside card */
    int badge_w = 110;
    int badge_x = card_x + (card_w - badge_w) / 2;
    int badge_y = card_y + 14;

    uint32_t badge_bg = (p->mode == MODE_WORK) ? COL_PILL : (p->mode == MODE_SHORT) ? 0x00E8F8F5 : 0x00FFF4E5;
    uint32_t badge_fg = (p->mode == MODE_WORK) ? COL_BLUE : (p->mode == MODE_SHORT) ? COL_GREEN : COL_ORANGE;

    gfx_rrect(badge_x, badge_y, badge_w, 22, 11, badge_bg, 255);
    gfx_text_c(&font_sm, badge_x + badge_w / 2, badge_y + 4, mode_titles[p->mode], badge_fg);

    /* Big Countdown Clock MM:SS */
    int min = p->remaining_sec / 60;
    int sec = p->remaining_sec % 60;
    char time_str[16];
    ksnprintf(time_str, sizeof time_str, "%02d:%02d", min, sec);

    uint32_t time_col = p->running ? COL_INK : 0x00787880;
    gfx_text_c(&font_huge, card_x + card_w / 2, card_y + 46, time_str, time_col);

    /* Progress Bar */
    int prog_w = card_w - 40;
    int prog_h = 6;
    int prog_x = card_x + 20;
    int prog_y = card_y + 114;

    gfx_rrect(prog_x, prog_y, prog_w, prog_h, 3, 0x00E2E5EC, 255);
    if (p->total_sec > 0) {
        int elapsed = p->total_sec - p->remaining_sec;
        if (elapsed < 0) elapsed = 0;
        int fill_w = (elapsed * prog_w) / p->total_sec;
        if (fill_w > prog_w) fill_w = prog_w;
        if (fill_w > 0) {
            gfx_rrect(prog_x, prog_y, fill_w, prog_h, 3, badge_fg, 255);
        }
    }

    /* Completed Pomodoro Session Dots (Cycle of 4) */
    int cycle_idx = p->completed_count % 4;
    int dot_start_x = card_x + card_w / 2 - 36;
    int dot_y = card_y + 134;

    for (int d = 0; d < 4; d++) {
        int dx = dot_start_x + d * 24;
        bool done = (d < cycle_idx) || (p->completed_count > 0 && cycle_idx == 0);
        uint32_t dot_col = done ? COL_GREEN : 0x00D1D5DB;
        gfx_circle(dx, dot_y, 5, dot_col, 255);
    }

    /* 3. Bottom Control Buttons */
    int btn_y = card_y + card_h + 20;
    int btn_h = 38;

    /* Start / Pause Button (Left) */
    int start_w = 140;
    int start_x = cx + (win_w - start_w - 74 - 74 - 20) / 2;
    uint32_t start_bg = p->running ? COL_ORANGE : COL_BLUE;
    const char *start_txt = p->running ? "Pause" : "Start";

    gfx_rrect(start_x, btn_y, start_w, btn_h, 8, start_bg, 255);
    gfx_text_c(&font_ub, start_x + start_w / 2, btn_y + 10, start_txt, 0x00FFFFFF);

    /* Reset Button (Middle) */
    int reset_w = 74;
    int reset_x = start_x + start_w + 10;
    gfx_rrect(reset_x, btn_y, reset_w, btn_h, 8, 0x00E2E5EC, 255);
    gfx_text_c(&font_ui, reset_x + reset_w / 2, btn_y + 10, "Reset", COL_INK);

    /* Skip Button (Right) */
    int skip_w = 74;
    int skip_x = reset_x + reset_w + 10;
    gfx_rrect(skip_x, btn_y, skip_w, btn_h, 8, 0x00E2E5EC, 255);
    gfx_text_c(&font_ui, skip_x + skip_w / 2, btn_y + 10, "Skip", COL_INK);
}

/* ============================================================================================
 * INPUT & EVENTS
 * ============================================================================================ */

static void pomo_mouse(window_t *w, int lx, int ly, int buttons, int ev) {
    pomo_t *p = w->priv;
    if (ev != 1 || !(buttons & 1)) return;

    int win_w = w->w;

    /* Mode selector clicks */
    int seg_y = 16;
    int seg_w = (win_w - 40) / 3;
    int seg_h = 30;

    if (ly >= seg_y && ly <= seg_y + seg_h) {
        for (int m = 0; m < 3; m++) {
            int sx = 20 + m * seg_w;
            if (lx >= sx && lx <= sx + seg_w) {
                pomo_set_mode(p, m);
                beep(600, 20);
                return;
            }
        }
    }

    /* Buttons */
    int card_y = seg_y + seg_h + 16;
    int card_h = 160;
    int btn_y = card_y + card_h + 20;
    int btn_h = 38;

    int start_w = 140;
    int start_x = (win_w - start_w - 74 - 74 - 20) / 2;
    int reset_w = 74;
    int reset_x = start_x + start_w + 10;
    int skip_w = 74;
    int skip_x = reset_x + reset_w + 10;

    if (ly >= btn_y && ly <= btn_y + btn_h) {
        /* Start / Pause */
        if (lx >= start_x && lx <= start_x + start_w) {
            p->running = !p->running;
            p->last_tick = ticks;
            p->accum_ticks = 0;
            beep(p->running ? 740 : 500, 25);
            return;
        }

        /* Reset */
        if (lx >= reset_x && lx <= reset_x + reset_w) {
            pomo_set_mode(p, p->mode);
            beep(420, 20);
            return;
        }

        /* Skip */
        if (lx >= skip_x && lx <= skip_x + skip_w) {
            pomo_advance_cycle(p);
            return;
        }
    }
}

static void pomo_key(window_t *w, int ch) {
    pomo_t *p = w->priv;

    if (ch == ' ' || ch == 10 || ch == '\n') { /* Space or Enter to toggle */
        p->running = !p->running;
        p->last_tick = ticks;
        p->accum_ticks = 0;
        beep(p->running ? 740 : 500, 25);
    } else if (ch == 'r' || ch == 'R') {
        pomo_set_mode(p, p->mode);
        beep(420, 20);
    } else if (ch == 's' || ch == 'S') {
        pomo_advance_cycle(p);
    }
}

static bool pomo_poll(window_t *w) {
    pomo_t *p = w->priv;
    if (!p->running) return false;

    uint64_t now = ticks;
    if (p->last_tick == 0) {
        p->last_tick = now;
        return false;
    }

    uint64_t delta = now - p->last_tick;
    p->last_tick = now;
    p->accum_ticks += (int)delta;

    /* 100 ticks per second in Friday OS */
    if (p->accum_ticks >= 100) {
        int seconds_passed = p->accum_ticks / 100;
        p->accum_ticks %= 100;

        p->remaining_sec -= seconds_passed;
        if (p->remaining_sec <= 0) {
            p->remaining_sec = 0;
            p->running = false;
            pomo_advance_cycle(p);
        }
        return true; /* Redraw clock */
    }

    return false;
}

/* ============================================================================================
 * CONSTRUCTOR
 * ============================================================================================ */

window_t *app_pomo(int x, int y) {
    window_t *w = kzalloc(sizeof *w);
    pomo_t   *p = kzalloc(sizeof *p);
    if (!w || !p) {
        kfree(w);
        kfree(p);
        return NULL;
    }

    w->x = x;
    w->y = y;
    w->w = 380;
    w->h = 286 + TITLE_H;
    kstrcpy_n(w->title, "Pomodoro Timer", sizeof w->title);

    w->draw = pomo_draw;
    w->mouse = pomo_mouse;
    w->key = pomo_key;
    w->poll = pomo_poll;
    w->animate = true;
    w->priv = p;

    pomo_set_mode(p, MODE_WORK);
    p->completed_count = 0;

    return w;
}

