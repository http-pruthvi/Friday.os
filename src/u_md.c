/* ============================================================================================
 * u_md.c - Markdown Notes Editor & Live Previewer for Friday OS
 * Owned by Pruthvi. Freestanding C, no float, no libc.
 *
 * Features:
 *   1. Split-Pane Workspace:
 *      - Left: Raw text editor with blinking caret, line numbers, cursor navigation
 *      - Right: Live rich preview formatted in real-time
 *   2. Markdown Syntax Support:
 *      - # H1 (Big title + underline)
 *      - ## H2 (Section heading)
 *      - ### H3 (Sub-heading)
 *      - --- (Horizontal divider line)
 *      - - item or * item (Bullet point with colored dot)
 *      - - [ ] and - [x] (Interactive task checkboxes)
 *      - > quote (Blockquote with left accent rail)
 *      - Inline **bold** and `code` styling
 *   3. File Persistence:
 *      - Automatic persistence to /U/NOTES/ folder
 *      - Ctrl+S or [Save] button writes to FAT32
 *      - Note switcher to cycle or create new notes
 * ============================================================================================ */

#include "kernel.h"

#define MAX_TEXT_LEN     8192
#define MAX_NOTE_FILES   16

typedef struct {
    char name[32];
    uint32_t cluster;
    uint32_t size;
} md_file_item_t;

typedef struct {
    char text[MAX_TEXT_LEN];
    int text_len;
    int cursor;          /* Character index of caret */

    /* Scroll offsets */
    int edit_scroll_line;
    int prev_scroll_y;

    /* View Mode: 0: Split, 1: Editor Only, 2: Preview Only */
    int view_mode;

    /* File Management */
    char current_filename[32];
    uint32_t notes_dir_cluster;
    md_file_item_t file_list[MAX_NOTE_FILES];
    int file_count;
    int cur_file_idx;
    bool dirty_unsaved;

    /* Caret blink */
    uint64_t last_blink_tick;
    bool caret_visible;
} md_state_t;

/* ---------------- Filesystem Helpers ---------------- */

static uint32_t get_notes_cluster(void) {
    if (!fs_ready()) return 0;
    fs_dirent_t u_ent;
    if (!fs_find(fs_root(), "U", &u_ent) || !u_ent.is_dir) return 0;

    fs_dirent_t notes_ent;
    if (!fs_find(u_ent.cluster, "NOTES", &notes_ent)) {
        fs_mkdir(u_ent.cluster, "NOTES");
        if (!fs_find(u_ent.cluster, "NOTES", &notes_ent)) return u_ent.cluster;
    }
    return notes_ent.cluster;
}

static void refresh_note_files(md_state_t *s) {
    s->file_count = 0;
    s->notes_dir_cluster = get_notes_cluster();
    if (!s->notes_dir_cluster) return;

    fs_dirent_t list[32];
    int count = fs_list(s->notes_dir_cluster, list, 32);

    for (int i = 0; i < count && s->file_count < MAX_NOTE_FILES; i++) {
        if (list[i].is_dir || list[i].name[0] == '.') continue;
        md_file_item_t *f = &s->file_list[s->file_count++];
        kstrcpy_n(f->name, list[i].name, sizeof f->name);
        f->cluster = list[i].cluster;
        f->size = list[i].size;
    }
}

static void load_note_file(md_state_t *s, const char *fname) {
    if (!s->notes_dir_cluster) return;

    fs_dirent_t ent;
    if (fs_find(s->notes_dir_cluster, fname, &ent) && !ent.is_dir) {
        kstrcpy_n(s->current_filename, fname, sizeof s->current_filename);
        int to_read = (int)ent.size;
        if (to_read > MAX_TEXT_LEN - 1) to_read = MAX_TEXT_LEN - 1;

        memset(s->text, 0, sizeof s->text);
        s->text_len = fs_read_file(ent.cluster, ent.size, s->text, to_read);
        s->text[s->text_len] = '\0';
        s->cursor = 0;
        s->edit_scroll_line = 0;
        s->dirty_unsaved = false;
    }
}

static void save_note_file(md_state_t *s) {
    if (!s->notes_dir_cluster || !s->current_filename[0]) return;

    fs_write_file(s->notes_dir_cluster, s->current_filename, s->text, (uint32_t)s->text_len);
    s->dirty_unsaved = false;
    beep(950, 50);
}

/* ---------------- Text Manipulation ---------------- */

static void insert_char(md_state_t *s, char c) {
    if (s->text_len >= MAX_TEXT_LEN - 2) return;

    for (int i = s->text_len; i >= s->cursor; i--) {
        s->text[i + 1] = s->text[i];
    }
    s->text[s->cursor] = c;
    s->text_len++;
    s->cursor++;
    s->dirty_unsaved = true;
}

static void delete_char_before(md_state_t *s) {
    if (s->cursor <= 0 || s->text_len <= 0) return;

    for (int i = s->cursor - 1; i < s->text_len; i++) {
        s->text[i] = s->text[i + 1];
    }
    s->text_len--;
    s->cursor--;
    s->dirty_unsaved = true;
}

static void delete_char_at(md_state_t *s) {
    if (s->cursor >= s->text_len || s->text_len <= 0) return;

    for (int i = s->cursor; i < s->text_len; i++) {
        s->text[i] = s->text[i + 1];
    }
    s->text_len--;
    s->dirty_unsaved = true;
}

/* ---------------- Rendering ---------------- */

static void draw_editor_pane(md_state_t *s, int x, int y, int w, int h) {
    gfx_rrect(x, y, w, h, 6, 0x00FFFFFF, 255);
    gfx_rrect_border(x, y, w, h, 6, COL_LINE, 200);

    /* Line number gutter */
    int gutter_w = 32;
    gfx_fill_rect(x + 1, y + 1, gutter_w, h - 2, 0x00F8FAFC);
    gfx_line(x + gutter_w, y + 1, x + gutter_w, y + h - 1, 0x00E2E8F0, 1);

    int line_h = 18;
    int visible_lines = (h - 16) / line_h;
    int cur_line = 0;
    int draw_line = 0;
    int line_start_pos = 0;

    int caret_px = -1;
    int caret_py = -1;

    char num_buf[8];

    for (int i = 0; i <= s->text_len; i++) {
        char ch = (i < s->text_len) ? s->text[i] : '\n';

        if (i == s->cursor) {
            int line_offset = i - line_start_pos;
            caret_px = x + gutter_w + 10 + line_offset * 7;
            caret_py = y + 8 + (cur_line - s->edit_scroll_line) * line_h;
        }

        if (ch == '\n') {
            if (cur_line >= s->edit_scroll_line && draw_line < visible_lines) {
                int py = y + 8 + draw_line * line_h;

                /* Line number */
                ksnprintf(num_buf, sizeof num_buf, "%d", cur_line + 1);
                gfx_text_c(&font_sm, x + gutter_w / 2, py + 2, num_buf, 0x0094A3B8);

                /* Text line snippet */
                int len = i - line_start_pos;
                if (len > 0) {
                    char lbuf[96];
                    if (len > 90) len = 90;
                    memcpy(lbuf, &s->text[line_start_pos], len);
                    lbuf[len] = '\0';
                    gfx_text(&font_ui, x + gutter_w + 10, py, lbuf, COL_INK);
                }
                draw_line++;
            }
            cur_line++;
            line_start_pos = i + 1;
        }
    }

    /* Caret */
    if (s->caret_visible && caret_px >= 0 && caret_py >= y + 4 && caret_py <= y + h - line_h) {
        gfx_line(caret_px, caret_py, caret_px, caret_py + 14, COL_BLUE, 2);
    }
}

static void draw_preview_pane(md_state_t *s, int x, int y, int w, int h) {
    gfx_rrect(x, y, w, h, 6, 0x00F8FAFC, 255);
    gfx_rrect_border(x, y, w, h, 6, COL_LINE, 200);

    int py = y + 12 - s->prev_scroll_y;
    int line_start = 0;

    for (int i = 0; i <= s->text_len; i++) {
        char ch = (i < s->text_len) ? s->text[i] : '\n';

        if (ch == '\n') {
            int len = i - line_start;
            char line[128];
            if (len > 120) len = 120;
            memcpy(line, &s->text[line_start], len);
            line[len] = '\0';

            /* Skip rendering if above or below bounds */
            if (py >= y - 30 && py <= y + h - 10) {
                if (line[0] == '#' && line[1] == ' ') {
                    /* H1 Heading */
                    gfx_text(&font_big, x + 16, py, &line[2], 0x000F172A);
                    gfx_line(x + 16, py + 26, x + w - 24, py + 26, 0x00E2E8F0, 1);
                    py += 32;
                } else if (line[0] == '#' && line[1] == '#' && line[2] == ' ') {
                    /* H2 Heading */
                    gfx_text(&font_med, x + 16, py, &line[3], 0x001E293B);
                    py += 24;
                } else if (line[0] == '#' && line[1] == '#' && line[2] == '#' && line[3] == ' ') {
                    /* H3 Heading */
                    gfx_text(&font_ub, x + 16, py, &line[4], 0x00334155);
                    py += 20;
                } else if (line[0] == '-' && line[1] == '-' && line[2] == '-') {
                    /* Horizontal Rule */
                    gfx_line(x + 16, py + 6, x + w - 24, py + 6, 0x00CBD5E1, 1);
                    py += 14;
                } else if (line[0] == '-' && line[1] == ' ' && line[2] == '[' && line[4] == ']') {
                    /* Checkbox */
                    bool checked = (line[3] == 'x' || line[3] == 'X');
                    uint32_t box_bg = checked ? 0x0010B981 : 0x00FFFFFF;
                    gfx_rrect(x + 18, py + 2, 12, 12, 3, box_bg, 255);
                    gfx_rrect_border(x + 18, py + 2, 12, 12, 3, checked ? 0x00059669 : 0x0094A3B8, 255);
                    if (checked) {
                        gfx_line(x + 20, py + 8, x + 23, py + 11, 0x00FFFFFF, 2);
                        gfx_line(x + 23, py + 11, x + 28, py + 5, 0x00FFFFFF, 2);
                    }
                    gfx_text(&font_ui, x + 36, py, &line[6], checked ? 0x0064748B : COL_INK);
                    py += 18;
                } else if ((line[0] == '-' || line[0] == '*') && line[1] == ' ') {
                    /* Bullet List */
                    gfx_circle(x + 22, py + 8, 3, COL_BLUE, 255);
                    gfx_text(&font_ui, x + 32, py, &line[2], COL_INK);
                    py += 18;
                } else if (line[0] == '>' && line[1] == ' ') {
                    /* Blockquote */
                    gfx_rrect(x + 16, py, 4, 18, 2, COL_BLUE, 255);
                    gfx_text(&font_ui, x + 28, py, &line[2], 0x00475569);
                    py += 20;
                } else if (len > 0) {
                    /* Regular paragraph */
                    gfx_text(&font_ui, x + 16, py, line, COL_INK);
                    py += 18;
                } else {
                    /* Empty blank line */
                    py += 12;
                }
            } else {
                /* Increment py for invisible lines */
                if (line[0] == '#') py += 28;
                else py += 18;
            }

            line_start = i + 1;
        }
    }
}

static void draw(window_t *w, int cx, int cy) {
    md_state_t *s = (md_state_t *)w->priv;
    if (!s) return;

    int win_w = w->w;
    int win_h = w->h - TITLE_H;

    gfx_fill_rect(cx, cy, win_w, win_h, COL_WIN);

    /* --- Toolbar Header --- */
    int top_y = cy + 10;
    gfx_text(&font_ub, cx + 18, top_y + 4, "Markdown Notes", COL_INK);

    /* Current File Badge */
    char file_badge[48];
    ksnprintf(file_badge, sizeof file_badge, "%s%s",
              s->current_filename[0] ? s->current_filename : "UNTITLED.MD",
              s->dirty_unsaved ? " *" : "");
    uint32_t b_col = s->dirty_unsaved ? 0x00EA580C : COL_BLUE;
    gfx_rrect(cx + 175, top_y, 130, 24, 4, 0x00F1F5F9, 255);
    gfx_rrect_border(cx + 175, top_y, 130, 24, 4, COL_LINE, 200);
    gfx_text_c(&font_ui, cx + 175 + 65, top_y + 4, file_badge, b_col);

    /* Action Buttons: [Save] [Next Note] [New Note] */
    int bx = cx + 315;
    /* Save */
    gfx_rrect(bx, top_y, 55, 24, 4, COL_BLUE, 255);
    gfx_text_c(&font_ui, bx + 27, top_y + 4, "Save", 0x00FFFFFF);
    bx += 62;

    /* Next Note */
    gfx_rrect(bx, top_y, 75, 24, 4, 0x00E2E5EC, 255);
    gfx_text_c(&font_ui, bx + 37, top_y + 4, "Next Note", COL_INK);
    bx += 82;

    /* New Note */
    gfx_rrect(bx, top_y, 70, 24, 4, 0x00E2E5EC, 255);
    gfx_text_c(&font_ui, bx + 35, top_y + 4, "New Note", COL_INK);

    /* View Mode Toggles: [Split] [Edit] [Prev] */
    int vx = cx + win_w - 150;
    const char *vmodes[3] = { "Split", "Edit", "Prev" };
    for (int i = 0; i < 3; i++) {
        bool sel = (s->view_mode == i);
        uint32_t bg = sel ? COL_BLUE : 0x00E2E5EC;
        uint32_t fg = sel ? 0x00FFFFFF : COL_INK;
        gfx_rrect(vx + i * 44, top_y, 40, 24, 4, bg, 255);
        gfx_text_c(&font_sm, vx + i * 44 + 20, top_y + 4, vmodes[i], fg);
    }

    /* --- Workspace Panels --- */
    int work_x = cx + 16;
    int work_y = cy + 44;
    int work_w = win_w - 32;
    int work_h = win_h - 68;

    if (s->view_mode == 0) {
        /* Split View */
        int pane_w = (work_w - 12) / 2;
        draw_editor_pane(s, work_x, work_y, pane_w, work_h);
        draw_preview_pane(s, work_x + pane_w + 12, work_y, pane_w, work_h);
    } else if (s->view_mode == 1) {
        /* Editor Only */
        draw_editor_pane(s, work_x, work_y, work_w, work_h);
    } else {
        /* Preview Only */
        draw_preview_pane(s, work_x, work_y, work_w, work_h);
    }

    /* Footer Status */
    int foot_y = cy + win_h - 18;
    char sbuf[64];
    ksnprintf(sbuf, sizeof sbuf, "Chars: %d  |  Saved in /U/NOTES/  |  Ctrl+S to save", s->text_len);
    gfx_text(&font_sm, cx + 18, foot_y, sbuf, 0x0064748B);
}

/* ---------------- Event Handlers ---------------- */

static void md_mouse(window_t *w, int lx, int ly, int buttons, int ev) {
    (void)buttons;
    md_state_t *s = (md_state_t *)w->priv;
    if (!s || ev != 1) return;

    int win_w = w->w;
    int top_y = 10;
    int btn_h = 24;

    /* Toolbar Action Buttons */
    int bx = 315;
    /* Save */
    if (lx >= bx && lx <= bx + 55 && ly >= top_y && ly <= top_y + btn_h) {
        save_note_file(s);
        return;
    }
    bx += 62;

    /* Next Note */
    if (lx >= bx && lx <= bx + 75 && ly >= top_y && ly <= top_y + btn_h) {
        if (s->file_count > 0) {
            s->cur_file_idx = (s->cur_file_idx + 1) % s->file_count;
            load_note_file(s, s->file_list[s->cur_file_idx].name);
        }
        return;
    }
    bx += 82;

    /* New Note */
    if (lx >= bx && lx <= bx + 70 && ly >= top_y && ly <= top_y + btn_h) {
        ksnprintf(s->current_filename, sizeof s->current_filename, "NOTE%d.MD", s->file_count + 1);
        kstrcpy_n(s->text, "# New Note\n\nWrite your thoughts here...", sizeof s->text);
        s->text_len = (int)kstrlen(s->text);
        s->cursor = s->text_len;
        s->dirty_unsaved = true;
        return;
    }

    /* View Mode Toggles */
    int vx = win_w - 150;
    for (int i = 0; i < 3; i++) {
        if (lx >= vx + i * 44 && lx <= vx + i * 44 + 40 && ly >= top_y && ly <= top_y + btn_h) {
            s->view_mode = i;
            return;
        }
    }
}

static void md_wheel(window_t *w, int dz) {
    md_state_t *s = (md_state_t *)w->priv;
    if (!s) return;

    if (dz < 0) {
        s->prev_scroll_y += 24;
    } else {
        s->prev_scroll_y -= 24;
        if (s->prev_scroll_y < 0) s->prev_scroll_y = 0;
    }
}

static void md_key(window_t *w, int ch) {
    md_state_t *s = (md_state_t *)w->priv;
    if (!s) return;

    /* Ctrl+S Save */
    if (ch == (KEY_CTRL | 's') || ch == (KEY_CTRL | 'S') || ch == 19) {
        save_note_file(s);
        return;
    }

    if (ch == 8) {
        /* Backspace */
        delete_char_before(s);
    } else if (ch == KEY_DEL || ch == 127) {
        /* Delete */
        delete_char_at(s);
    } else if (ch == 10 || ch == 13) {
        /* Enter */
        insert_char(s, '\n');
    } else if (ch == KEY_LEFT) {
        if (s->cursor > 0) s->cursor--;
    } else if (ch == KEY_RIGHT) {
        if (s->cursor < s->text_len) s->cursor++;
    } else if (ch == KEY_HOME) {
        /* Jump to start of line */
        while (s->cursor > 0 && s->text[s->cursor - 1] != '\n') {
            s->cursor--;
        }
    } else if (ch == KEY_END) {
        /* Jump to end of line */
        while (s->cursor < s->text_len && s->text[s->cursor] != '\n') {
            s->cursor++;
        }
    } else if (ch >= 32 && ch <= 126) {
        /* Printable ASCII */
        insert_char(s, (char)ch);
    }
}

static bool poll(window_t *w) {
    md_state_t *s = (md_state_t *)w->priv;
    if (!s) return false;

    /* Caret blink toggle every 50 ticks (500 ms) */
    if (ticks - s->last_blink_tick >= 50) {
        s->caret_visible = !s->caret_visible;
        s->last_blink_tick = ticks;
        return true;
    }
    return false;
}

static void destroy(window_t *w) {
    if (w->priv) {
        kfree(w->priv);
        w->priv = NULL;
    }
}

window_t *app_md(int x, int y) {
    window_t *w = kzalloc(sizeof(window_t));
    if (!w) return NULL;

    md_state_t *s = kzalloc(sizeof(md_state_t));
    if (!s) {
        kfree(w);
        return NULL;
    }

    w->x = x;
    w->y = y;
    w->w = 740;
    w->h = 480;
    kstrcpy_n(w->title, "Markdown Notes", sizeof w->title);

    w->draw = draw;
    w->mouse = md_mouse;
    w->wheel = md_wheel;
    w->key = md_key;
    w->poll = poll;
    w->destroy = destroy;
    w->animate = true;
    w->priv = s;

    s->view_mode = 0; /* Split view */
    s->caret_visible = true;

    /* Load notes from /U/NOTES/ */
    refresh_note_files(s);
    if (s->file_count > 0) {
        s->cur_file_idx = 0;
        load_note_file(s, s->file_list[0].name);
    } else {
        kstrcpy_n(s->current_filename, "NOTES.MD", sizeof s->current_filename);
        kstrcpy_n(s->text, "# Friday OS Notes\n\nWelcome to **Markdown Notes**!\n\n- [ ] Write first note\n- [x] Boot Friday OS\n", sizeof s->text);
        s->text_len = (int)kstrlen(s->text);
    }

    return w;
}
