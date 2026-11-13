#include "kernel.h"

/* Tasks: start programs with the mouse, watch the process list, kill misbehaving ones,
 * and read what programs print through the write() system call. */

#define TK_W        560
#define TK_H        380
#define BTN_W       100
#define BTN_H       24
#define LIST_Y      64
#define LIST_ROWS   8
#define CON_Y       214
#define CON_LINES   10
#define CON_COLS    66

static char con_tmp[4096];

static void tasks_draw(window_t *w, int cx, int cy) {
    (void)w;
    gfx_fill_rect(cx, cy, TK_W, TK_H, COL_WIN);

    /* run buttons */
    for (int i = 0; i < proc_count(); i++) {
        int bx = cx + 8 + i * (BTN_W + 8);
        char label[24];
        ksnprintf(label, sizeof label, "Run %s", proc_name(i));
        gfx_rrect(bx, cy + 8, BTN_W, BTN_H, 7, COL_ACC, 255);
        gfx_text_c(&font_ui, bx + BTN_W / 2, cy + 12, label, 0x00FFFFFE);
    }

    /* process list */
    gfx_fill_rect(cx, cy + 40, TK_W, 20, COL_SIDEBAR);
    gfx_text(&font_sm, cx + 12, cy + 44, "PID", COL_INK2);
    gfx_text(&font_sm, cx + 56, cy + 44, "NAME", COL_INK2);
    gfx_text(&font_sm, cx + 180, cy + 44, "STATE", COL_INK2);
    gfx_text(&font_sm, cx + 260, cy + 44, "CPU (s)", COL_INK2);
    gfx_text(&font_sm, cx + 340, cy + 44, "PRIORITY", COL_INK2);
    thread_info_t info[16];
    int n = sched_snapshot(info, 16);
    int row = 0;
    for (int i = 0; i < n && row < LIST_ROWS; i++, row++) {
        char line[64];
        int y = cy + LIST_Y + row * 16;
        if (row & 1) gfx_fill_rect_a(cx + 4, y - 1, TK_W - 8, 16, 0x00000000, 6);
        ksnprintf(line, sizeof line, "%d", info[i].id);
        gfx_text(&font_ui, cx + 12, y - 2, line, COL_INK);
        gfx_text(&font_ui, cx + 56, y - 2, info[i].name, COL_INK);
        gfx_text(&font_ui, cx + 180, y - 2, info[i].state, info[i].user ? 0x001E8E3E : COL_ORANGE);
        ksnprintf(line, sizeof line, "%lu.%02lu", (unsigned long)(info[i].cpu_ticks / 100),
                  (unsigned long)(info[i].cpu_ticks % 100));
        gfx_text(&font_ui, cx + 260, y - 2, line, COL_INK2);
        if (info[i].user) {                                  /* priority: click to cycle Low -> Normal -> High */
            static const char *pn[3] = { "Low", "Normal", "High" };
            gfx_rrect(cx + 336, y - 1, 64, 15, 6, info[i].pri ? COL_ACC : COL_SIDEBAR, info[i].pri ? 60 : 255);
            gfx_text_c(&font_sm, cx + 368, y - 1, pn[info[i].pri + 1], COL_INK);
        }
        if (info[i].user) {                                  /* kill button */
            gfx_rrect(cx + TK_W - 32, y, 22, 14, 7, COL_RED, 255);
            gfx_text_c(&font_sm, cx + TK_W - 21, y - 1, "x", 0x00FFFFFE);
        }
    }

    /* console: dark inset */
    gfx_text(&font_ub, cx + 12, cy + CON_Y - 22, "Console", COL_INK);
    gfx_rrect(cx + 8, cy + CON_Y - 2, TK_W - 16, TK_H - CON_Y - 6, 8, 0x001A1D25, 255);
    size_t len = console_copy(con_tmp, sizeof con_tmp);

    int starts[CON_LINES], cnt = 0;                           /* start offsets of the last lines */
    size_t ls = 0;
    for (size_t i = 0; i <= len; i++) {
        if (i == len || con_tmp[i] == '\n') {
            if (i > ls || i < len) {
                starts[cnt % CON_LINES] = (int)ls;
                cnt++;
            }
            ls = i + 1;
        }
    }
    int shown = cnt < CON_LINES ? cnt : CON_LINES;
    for (int k = 0; k < shown; k++) {
        int idx = (cnt - shown + k) % CON_LINES;
        char line[CON_COLS + 1];
        int s = starts[idx], c = 0;
        while ((size_t)(s + c) < len && con_tmp[s + c] != '\n' && c < CON_COLS) {
            line[c] = con_tmp[s + c];
            c++;
        }
        line[c] = 0;
        gfx_draw_text(cx + 14, cy + CON_Y + 4 + k * 16, line, 0x00B8F0C8, GFX_TRANSPARENT);
    }
}

static void tasks_mouse(window_t *w, int lx, int ly, int buttons, int ev) {
    (void)w; (void)buttons;
    if (ev != 1) return;

    if (ly >= 8 && ly < 8 + BTN_H) {                          /* run buttons */
        for (int i = 0; i < proc_count(); i++) {
            int bx = 8 + i * (BTN_W + 8);
            if (lx >= bx && lx < bx + BTN_W) { proc_spawn(i); return; }
        }
    }

    if (lx >= 336 && lx < 400) {                              /* priority buttons */
        thread_info_t info[16];
        int n = sched_snapshot(info, 16);
        for (int i = 0; i < n && i < LIST_ROWS; i++) {
            int y = LIST_Y + i * 16;
            if (info[i].user && ly >= y - 1 && ly < y + 14) { sched_set_pri(info[i].id, info[i].pri >= 1 ? -1 : info[i].pri + 1); return; }
        }
    }

    if (lx >= TK_W - 30 && lx < TK_W - 10) {                  /* kill buttons */
        thread_info_t info[16];
        int n = sched_snapshot(info, 16);
        for (int i = 0; i < n && i < LIST_ROWS; i++) {
            int y = LIST_Y + i * 16;
            if (info[i].user && ly >= y && ly < y + 14) { sched_kill(info[i].id); return; }
        }
    }
}

window_t *app_tasks(int x, int y) {
    window_t *win = kzalloc(sizeof *win);
    if (!win) return NULL;
    win->x = x; win->y = y; win->w = TK_W + 2; win->h = TK_H + TITLE_H + 1;
    kstrcpy_n(win->title, "Tasks", sizeof win->title);
    win->draw = tasks_draw;
    win->mouse = tasks_mouse;
    return win;
}
