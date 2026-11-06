#include "kernel.h"

/* ============================================================================================
 * Friday OS - Todo & Timetable App
 * Persists to /U/TODO.TXT via FAT32 fs_* API.
 * Free-standing C, integer-only, bounds-checked, liquid-glass UI.
 * ============================================================================================ */

#define MAX_TASKS    32
#define MAX_TEXT_LEN 64
#define INPUT_MAX    64

typedef struct {
    char text[MAX_TEXT_LEN];
    char time[8];     /* e.g. "09:00" if parsed, else "" */
    bool done;
} todo_task_t;

typedef struct {
    todo_task_t tasks[MAX_TASKS];
    int         n_tasks;

    int         tab;          /* 0 = All Tasks, 1 = Timetable */
    int         scroll_y;

    char        input_buf[INPUT_MAX];
    int         input_len;
    bool        input_focused;

    uint32_t    u_cluster;    /* Cluster of /U directory */
    bool        fs_available;
    uint64_t    save_flash_tick; /* Visual indicator when saved */
} todo_t;

/* Locate cluster of /U directory */
static uint32_t locate_u_dir(void) {
    if (!fs_ready()) return 0;
    fs_dirent_t ent;
    if (fs_find(fs_root(), "U", &ent) && ent.is_dir) {
        return ent.cluster;
    }
    return 0;
}

/* Parse time prefix like "09:00 " if present */
static void extract_time_if_any(const char *src, char *out_time, char *out_text, int max_text) {
    out_time[0] = '\0';
    out_text[0] = '\0';

    if (!src) return;

    /* Check if starts with HH:MM (e.g. 09:00 or 9:00) */
    int len = kstrlen(src);
    if (len >= 5 && src[2] == ':' && src[0] >= '0' && src[0] <= '9' && src[1] >= '0' && src[1] <= '9') {
        int i = 0;
        while (i < 5 && i < 7) {
            out_time[i] = src[i];
            i++;
        }
        out_time[i] = '\0';

        /* Skip spaces */
        while (src[i] == ' ') i++;
        kstrcpy_n(out_text, src + i, max_text);
        return;
    }

    kstrcpy_n(out_text, src, max_text);
}

/* Save current tasks to /U/TODO.TXT */
static void todo_save_to_disk(todo_t *td) {
    if (!td->u_cluster) {
        td->u_cluster = locate_u_dir();
        if (!td->u_cluster) return;
    }

    char file_buf[2048];
    int offset = 0;

    for (int i = 0; i < td->n_tasks; i++) {
        if (offset + 100 >= (int)sizeof(file_buf)) break;

        const char *tag = td->tasks[i].done ? "[x] " : "[ ] ";
        int tlen = kstrlen(tag);
        memcpy(file_buf + offset, tag, tlen);
        offset += tlen;

        if (td->tasks[i].time[0] != '\0') {
            int time_len = kstrlen(td->tasks[i].time);
            memcpy(file_buf + offset, td->tasks[i].time, time_len);
            offset += time_len;
            file_buf[offset++] = ' ';
        }

        int text_len = kstrlen(td->tasks[i].text);
        memcpy(file_buf + offset, td->tasks[i].text, text_len);
        offset += text_len;

        file_buf[offset++] = '\n';
    }

    file_buf[offset] = '\0';

    if (fs_write_file(td->u_cluster, "TODO.TXT", file_buf, offset)) {
        td->save_flash_tick = ticks;
    }
}

/* Load tasks from /U/TODO.TXT */
static void todo_load_from_disk(todo_t *td) {
    td->n_tasks = 0;
    td->u_cluster = locate_u_dir();
    if (!td->u_cluster) return;

    fs_dirent_t ent;
    if (!fs_find(td->u_cluster, "TODO.TXT", &ent) || ent.is_dir || ent.size == 0) {
        return;
    }

    char raw[2048];
    uint32_t to_read = (ent.size < sizeof(raw) - 1) ? ent.size : (sizeof(raw) - 1);
    int read_bytes = fs_read_file(ent.cluster, ent.size, raw, to_read);
    if (read_bytes <= 0) return;
    raw[read_bytes] = '\0';

    /* Parse line by line */
    int pos = 0;
    while (pos < read_bytes && td->n_tasks < MAX_TASKS) {
        /* Skip leading whitespace or newlines */
        while (pos < read_bytes && (raw[pos] == '\r' || raw[pos] == '\n')) pos++;
        if (pos >= read_bytes) break;

        int line_start = pos;
        while (pos < read_bytes && raw[pos] != '\r' && raw[pos] != '\n') pos++;
        int line_len = pos - line_start;
        if (line_len <= 0) continue;

        char line[128];
        int copy_len = (line_len < (int)sizeof(line) - 1) ? line_len : ((int)sizeof(line) - 1);
        memcpy(line, raw + line_start, copy_len);
        line[copy_len] = '\0';

        bool done = false;
        char *content = line;
        if (copy_len >= 4 && line[0] == '[' && (line[1] == 'x' || line[1] == 'X' || line[1] == ' ') && line[2] == ']') {
            done = (line[1] == 'x' || line[1] == 'X');
            content = line + 3;
            while (*content == ' ') content++;
        }

        if (*content != '\0') {
            td->tasks[td->n_tasks].done = done;
            extract_time_if_any(content, td->tasks[td->n_tasks].time, td->tasks[td->n_tasks].text, MAX_TEXT_LEN);
            td->n_tasks++;
        }
    }
}

/* Add a task */
static void todo_add_task(todo_t *td, const char *raw_text) {
    if (!raw_text || raw_text[0] == '\0' || td->n_tasks >= MAX_TASKS) return;

    /* Trim leading spaces */
    while (*raw_text == ' ') raw_text++;
    if (*raw_text == '\0') return;

    td->tasks[td->n_tasks].done = false;
    extract_time_if_any(raw_text, td->tasks[td->n_tasks].time, td->tasks[td->n_tasks].text, MAX_TEXT_LEN);
    td->n_tasks++;

    todo_save_to_disk(td);
    beep(520, 20);
}

/* Delete a task */
static void todo_delete_task(todo_t *td, int idx) {
    if (idx < 0 || idx >= td->n_tasks) return;

    for (int i = idx; i < td->n_tasks - 1; i++) {
        td->tasks[i] = td->tasks[i + 1];
    }
    td->n_tasks--;

    todo_save_to_disk(td);
    beep(340, 25);
}

/* Toggle done */
static void todo_toggle_task(todo_t *td, int idx) {
    if (idx < 0 || idx >= td->n_tasks) return;

    td->tasks[idx].done = !td->tasks[idx].done;
    todo_save_to_disk(td);

    if (td->tasks[idx].done) {
        beep(740, 25);
    } else {
        beep(480, 20);
    }
}

/* ============================================================================================
 * DRAWING
 * ============================================================================================ */

static void todo_draw(window_t *w, int cx, int cy) {
    todo_t *td = w->priv;
    int win_w = w->w;
    int win_h = w->h - TITLE_H;

    /* Background */
    gfx_fill_rect(cx, cy, win_w, win_h, COL_WIN);

    /* 1. Header & Segmented Tab Control */
    int header_y = cy + 12;
    gfx_text(&font_ub, cx + 20, header_y + 2, "Schedule & Tasks", COL_INK);

    /* Save indicator pill */
    if (td->save_flash_tick && (ticks - td->save_flash_tick < 150)) {
        gfx_rrect(cx + 200, header_y, 110, 22, 6, 0x00E8F8F5, 255);
        gfx_text_c(&font_sm, cx + 255, header_y + 4, "Saved /U/TODO", COL_GREEN);
    }

    /* Tabs on the right */
    int tab_w = 78;
    int tab_h = 26;
    int tab2_x = cx + win_w - 20 - tab_w;
    int tab1_x = tab2_x - tab_w - 6;

    /* Tab 1: Tasks */
    uint32_t t1_bg = (td->tab == 0) ? COL_BLUE : 0x00E2E5EC;
    uint32_t t1_fg = (td->tab == 0) ? 0x00FFFFFF : COL_INK;
    gfx_rrect(tab1_x, header_y, tab_w, tab_h, 6, t1_bg, 255);
    gfx_text_c(&font_ui, tab1_x + tab_w / 2, header_y + 5, "Tasks", t1_fg);

    /* Tab 2: Timetable */
    uint32_t t2_bg = (td->tab == 1) ? COL_BLUE : 0x00E2E5EC;
    uint32_t t2_fg = (td->tab == 1) ? 0x00FFFFFF : COL_INK;
    gfx_rrect(tab2_x, header_y, tab_w, tab_h, 6, t2_bg, 255);
    gfx_text_c(&font_ui, tab2_x + tab_w / 2, header_y + 5, "Timeline", t2_fg);

    /* Divider */
    gfx_line(cx + 16, cy + 48, cx + win_w - 16, cy + 48, COL_LINE, 1);

    if (td->tab == 0) {
        /* ==================== TASKS VIEW ==================== */

        /* Input field bar */
        int input_y = cy + 58;
        int input_h = 36;
        int btn_add_w = 64;
        int box_w = win_w - 40 - btn_add_w - 8;

        /* Input text box */
        uint32_t border_col = td->input_focused ? COL_BLUE : COL_LINE;
        gfx_rrect(cx + 20, input_y, box_w, input_h, 8, 0x00FFFFFF, 255);
        gfx_rrect_border(cx + 20, input_y, box_w, input_h, 8, border_col, 255);

        if (td->input_len > 0) {
            gfx_text(&font_ui, cx + 30, input_y + 10, td->input_buf, COL_INK);
            /* Blinking cursor */
            if (td->input_focused && ((ticks / 40) & 1)) {
                int tw = gfx_text_w(&font_ui, td->input_buf);
                gfx_line(cx + 30 + tw + 1, input_y + 8, cx + 30 + tw + 1, input_y + 26, COL_BLUE, 2);
            }
        } else {
            gfx_text(&font_ui, cx + 30, input_y + 10, "Add task (e.g. 15:00 Lab Meeting)...", COL_INK2);
        }

        /* [+ Add] Button */
        int add_x = cx + 20 + box_w + 8;
        gfx_rrect(add_x, input_y, btn_add_w, input_h, 8, COL_BLUE, 255);
        gfx_text_c(&font_ub, add_x + btn_add_w / 2, input_y + 10, "+ Add", 0x00FFFFFF);

        /* Progress Card */
        int done_cnt = 0;
        for (int i = 0; i < td->n_tasks; i++) {
            if (td->tasks[i].done) done_cnt++;
        }

        int prog_y = input_y + input_h + 12;
        char stat_buf[48];
        ksnprintf(stat_buf, sizeof stat_buf, "%d of %d completed", done_cnt, td->n_tasks);
        gfx_text(&font_sm, cx + 22, prog_y, stat_buf, COL_INK2);

        /* Progress bar */
        int bar_w = win_w - 40;
        int bar_h = 6;
        gfx_rrect(cx + 20, prog_y + 16, bar_w, bar_h, 3, 0x00E2E5EC, 255);
        if (td->n_tasks > 0) {
            int fill_w = (done_cnt * bar_w) / td->n_tasks;
            if (fill_w > 0) {
                gfx_rrect(cx + 20, prog_y + 16, fill_w, bar_h, 3, COL_GREEN, 255);
            }
        }

        /* Task List Items */
        int list_y = prog_y + 32;
        int item_h = 36;
        int max_visible = (win_h - (list_y - cy) - 10) / (item_h + 6);

        if (td->n_tasks == 0) {
            gfx_text_c(&font_med, cx + win_w / 2, list_y + 40, "No tasks yet!", COL_INK2);
            gfx_text_c(&font_ui, cx + win_w / 2, list_y + 64, "Type above and press Enter", COL_INK2);
        } else {
            for (int i = 0; i < td->n_tasks && i < max_visible; i++) {
                int item_y = list_y + i * (item_h + 6);
                todo_task_t *tk = &td->tasks[i];

                /* Row Card */
                uint32_t card_bg = tk->done ? 0x00F8F9FA : 0x00FFFFFF;
                gfx_rrect(cx + 20, item_y, bar_w, item_h, 8, card_bg, 255);
                gfx_rrect_border(cx + 20, item_y, bar_w, item_h, 8, COL_LINE, 255);

                /* Checkbox */
                int chk_sz = 18;
                int chk_x = cx + 30;
                int chk_y = item_y + (item_h - chk_sz) / 2;

                if (tk->done) {
                    gfx_rrect(chk_x, chk_y, chk_sz, chk_sz, 4, COL_GREEN, 255);
                    gfx_text_c(&font_ub, chk_x + chk_sz / 2, chk_y + 2, "v", 0x00FFFFFF);
                } else {
                    gfx_rrect(chk_x, chk_y, chk_sz, chk_sz, 4, 0x00FFFFFF, 255);
                    gfx_rrect_border(chk_x, chk_y, chk_sz, chk_sz, 4, COL_LINE, 255);
                }

                /* Time Pill (if present) */
                int text_x = chk_x + chk_sz + 12;
                if (tk->time[0] != '\0') {
                    int tp_w = 46;
                    gfx_rrect(text_x, item_y + 8, tp_w, 20, 5, COL_PILL, 255);
                    gfx_text_c(&font_sm, text_x + tp_w / 2, item_y + 11, tk->time, COL_BLUE);
                    text_x += tp_w + 8;
                }

                /* Text */
                uint32_t text_fg = tk->done ? COL_INK2 : COL_INK;
                gfx_text(&font_ui, text_x, item_y + 10, tk->text, text_fg);

                /* Strikethrough if done */
                if (tk->done) {
                    int tw = gfx_text_w(&font_ui, tk->text);
                    gfx_line(text_x, item_y + 18, text_x + tw, item_y + 18, COL_INK2, 1);
                }

                /* Delete [x] button on right */
                int del_x = cx + 20 + bar_w - 28;
                int del_y = item_y + 8;
                gfx_text(&font_ub, del_x, del_y, "x", 0x00C7C7CC);
            }
        }

    } else {
        /* ==================== TIMETABLE VIEW ==================== */

        int time_start_y = cy + 64;
        int row_h = 44;
        int max_events = (win_h - (time_start_y - cy) - 16) / row_h;

        int total_timed = 0;
        for (int i = 0; i < td->n_tasks; i++) {
            if (td->tasks[i].time[0] != '\0') total_timed++;
        }

        if (total_timed == 0) {
            gfx_text_c(&font_med, cx + win_w / 2, time_start_y + 40, "No timetable entries", COL_INK2);
            gfx_text_c(&font_ui, cx + win_w / 2, time_start_y + 64, "Add tasks with time (e.g. 10:00 Lecture)", COL_INK2);
        } else {
            /* Vertical timeline rail */
            int rail_x = cx + 80;
            gfx_line(rail_x, time_start_y, rail_x, time_start_y + (total_timed * row_h), COL_LINE, 2);

            int event_idx = 0;
            for (int i = 0; i < td->n_tasks && event_idx < max_events; i++) {
                if (td->tasks[i].time[0] == '\0') continue;

                int ey = time_start_y + event_idx * row_h;
                todo_task_t *tk = &td->tasks[i];

                /* Time label */
                gfx_text(&font_ub, cx + 24, ey + 10, tk->time, COL_BLUE);

                /* Timeline node circle */
                uint32_t node_col = tk->done ? COL_GREEN : COL_BLUE;
                gfx_circle(rail_x, ey + 18, 6, 0x00FFFFFF, 255);
                gfx_circle(rail_x, ey + 18, 4, node_col, 255);

                /* Schedule Card */
                int card_x = rail_x + 18;
                int card_w = win_w - card_x - 24;
                uint32_t card_bg = tk->done ? 0x00F8F9FA : 0x00FFFFFF;

                gfx_rrect(card_x, ey + 2, card_w, 34, 6, card_bg, 255);
                gfx_rrect_border(card_x, ey + 2, card_w, 34, 6, COL_LINE, 255);

                uint32_t tcol = tk->done ? COL_INK2 : COL_INK;
                gfx_text(&font_ui, card_x + 12, ey + 10, tk->text, tcol);
                if (tk->done) {
                    gfx_text(&font_sm, card_x + card_w - 56, ey + 11, "Done", COL_GREEN);
                }

                event_idx++;
            }
        }
    }
}

/* ============================================================================================
 * INPUT & EVENTS
 * ============================================================================================ */

static void todo_mouse(window_t *w, int lx, int ly, int buttons, int ev) {
    todo_t *td = w->priv;
    if (ev != 1 || !(buttons & 1)) return;

    int win_w = w->w;
    int header_y = 12;
    int tab_w = 78;
    int tab_h = 26;
    int tab2_x = win_w - 20 - tab_w;
    int tab1_x = tab2_x - tab_w - 6;

    /* Tab clicks */
    if (ly >= header_y && ly <= header_y + tab_h) {
        if (lx >= tab1_x && lx <= tab1_x + tab_w) {
            td->tab = 0;
            return;
        }
        if (lx >= tab2_x && lx <= tab2_x + tab_w) {
            td->tab = 1;
            return;
        }
    }

    if (td->tab == 0) {
        /* Input bar */
        int input_y = 58;
        int input_h = 36;
        int btn_add_w = 64;
        int box_w = win_w - 40 - btn_add_w - 8;
        int add_x = 20 + box_w + 8;

        /* Click Add button */
        if (lx >= add_x && lx <= add_x + btn_add_w && ly >= input_y && ly <= input_y + input_h) {
            if (td->input_len > 0) {
                todo_add_task(td, td->input_buf);
                td->input_buf[0] = '\0';
                td->input_len = 0;
            }
            return;
        }

        /* Click text box to focus */
        if (lx >= 20 && lx <= 20 + box_w && ly >= input_y && ly <= input_y + input_h) {
            td->input_focused = true;
            return;
        } else {
            td->input_focused = false;
        }

        /* Task rows */
        int list_y = input_y + input_h + 44;
        int item_h = 36;
        int bar_w = win_w - 40;

        for (int i = 0; i < td->n_tasks; i++) {
            int item_y = list_y + i * (item_h + 6);
            if (ly >= item_y && ly <= item_y + item_h && lx >= 20 && lx <= 20 + bar_w) {
                /* Check if clicked delete [x] */
                int del_x = 20 + bar_w - 28;
                if (lx >= del_x - 6) {
                    todo_delete_task(td, i);
                    return;
                }

                /* Click checkbox or row to toggle */
                todo_toggle_task(td, i);
                return;
            }
        }
    }
}

static void todo_key(window_t *w, int ch) {
    todo_t *td = w->priv;

    if (ch == 10 || ch == '\n') { /* Enter */
        if (td->input_len > 0) {
            todo_add_task(td, td->input_buf);
            td->input_buf[0] = '\0';
            td->input_len = 0;
        }
        return;
    }

    if (ch == 8 || ch == 0x7F) { /* Backspace */
        if (td->input_len > 0) {
            td->input_len--;
            td->input_buf[td->input_len] = '\0';
        }
        return;
    }

    /* Printable ASCII character */
    if (ch >= 32 && ch <= 126) {
        if (td->input_len < INPUT_MAX - 1) {
            td->input_buf[td->input_len++] = (char)ch;
            td->input_buf[td->input_len] = '\0';
            td->input_focused = true;
        }
    }
}

/* ============================================================================================
 * CONSTRUCTOR
 * ============================================================================================ */

window_t *app_todo(int x, int y) {
    window_t *w = kzalloc(sizeof *w);
    todo_t   *td = kzalloc(sizeof *td);
    if (!w || !td) {
        kfree(w);
        kfree(td);
        return NULL;
    }

    w->x = x;
    w->y = y;
    w->w = 480;
    w->h = 420 + TITLE_H;
    kstrcpy_n(w->title, "Todo & Timetable", sizeof w->title);

    w->draw = todo_draw;
    w->mouse = todo_mouse;
    w->key = todo_key;
    w->animate = true;
    w->priv = td;

    td->input_focused = true;
    todo_load_from_disk(td);

    return w;
}

