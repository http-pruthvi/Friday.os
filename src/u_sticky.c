#include "kernel.h"

/* ============================================================================================
 * Friday OS - Sticky Notes App
 * Persists to /U/STICKY.TXT via FAT32 fs_* API.
 * Free-standing C, multi-note pastel cards, full keyboard editing, liquid-glass aesthetic.
 * ============================================================================================ */

#define MAX_STICKIES  8
#define MAX_NOTE_LEN  512

static const uint32_t sticky_palettes[4][3] = {
    /* bg,          border,      ink */
    { 0x00FEF9C3, 0x00FDE047, 0x00713F12 }, /* Yellow */
    { 0x00DCFCE7, 0x0086EFAC, 0x0014532D }, /* Mint */
    { 0x00E0F2FE, 0x007DD3FC, 0x000C4A6E }, /* Blue */
    { 0x00FCE7F3, 0x00F472B6, 0x00831843 }  /* Pink */
};

typedef struct {
    char text[MAX_NOTE_LEN];
    int  len;
    int  color; /* 0..3 */
} sticky_note_t;

typedef struct {
    sticky_note_t notes[MAX_STICKIES];
    int           n_notes;
    int           active_note;
    int           cursor;
    uint32_t      u_cluster;
    uint64_t      save_flash_tick;
} sticky_t;

static uint32_t locate_u_dir(void) {
    if (!fs_ready()) return 0;
    fs_dirent_t ent;
    if (fs_find(fs_root(), "U", &ent) && ent.is_dir) {
        return ent.cluster;
    }
    return 0;
}

static void sticky_save_to_disk(sticky_t *st) {
    if (!st->u_cluster) {
        st->u_cluster = locate_u_dir();
        if (!st->u_cluster) return;
    }

    char out[4096];
    int offset = 0;

    for (int i = 0; i < st->n_notes; i++) {
        if (offset + MAX_NOTE_LEN + 32 >= (int)sizeof(out)) break;

        const char *tag = (st->notes[i].color == 1) ? "[MINT]\n" :
                          (st->notes[i].color == 2) ? "[BLUE]\n" :
                          (st->notes[i].color == 3) ? "[PINK]\n" : "[YELLOW]\n";
        int tlen = kstrlen(tag);
        memcpy(out + offset, tag, tlen);
        offset += tlen;

        int nlen = st->notes[i].len;
        if (nlen > 0) {
            memcpy(out + offset, st->notes[i].text, nlen);
            offset += nlen;
            if (out[offset - 1] != '\n') {
                out[offset++] = '\n';
            }
        }

        if (i < st->n_notes - 1) {
            const char *sep = "===\n";
            int slen = kstrlen(sep);
            memcpy(out + offset, sep, slen);
            offset += slen;
        }
    }
    out[offset] = '\0';

    if (fs_write_file(st->u_cluster, "STICKY.TXT", out, offset)) {
        st->save_flash_tick = ticks;
    }
}

static void sticky_load_from_disk(sticky_t *st) {
    st->n_notes = 0;
    st->active_note = 0;
    st->cursor = 0;
    st->u_cluster = locate_u_dir();
    if (!st->u_cluster) return;

    fs_dirent_t ent;
    if (!fs_find(st->u_cluster, "STICKY.TXT", &ent) || ent.is_dir || ent.size == 0) {
        return;
    }

    char raw[4096];
    uint32_t to_read = (ent.size < sizeof(raw) - 1) ? ent.size : (sizeof(raw) - 1);
    int read_bytes = fs_read_file(ent.cluster, ent.size, raw, to_read);
    if (read_bytes <= 0) return;
    raw[read_bytes] = '\0';

    /* Parse notes separated by === */
    int pos = 0;
    while (pos < read_bytes && st->n_notes < MAX_STICKIES) {
        /* Skip leading whitespace/newlines */
        while (pos < read_bytes && (raw[pos] == '\r' || raw[pos] == '\n')) pos++;
        if (pos >= read_bytes) break;

        int note_color = 0;
        if (raw[pos] == '[') {
            if (kstrncmp(raw + pos, "[MINT]", 6) == 0)      { note_color = 1; pos += 6; }
            else if (kstrncmp(raw + pos, "[BLUE]", 6) == 0) { note_color = 2; pos += 6; }
            else if (kstrncmp(raw + pos, "[PINK]", 6) == 0) { note_color = 3; pos += 6; }
            else if (kstrncmp(raw + pos, "[YELLOW]", 8) == 0) { note_color = 0; pos += 8; }
            while (pos < read_bytes && (raw[pos] == '\r' || raw[pos] == '\n')) pos++;
        }

        /* Read text until === or end of buffer */
        int start = pos;
        while (pos < read_bytes) {
            if (pos + 3 <= read_bytes && raw[pos] == '=' && raw[pos+1] == '=' && raw[pos+2] == '=') {
                break;
            }
            pos++;
        }

        int text_len = pos - start;
        while (text_len > 0 && (raw[start + text_len - 1] == '\r' || raw[start + text_len - 1] == '\n')) {
            text_len--;
        }

        sticky_note_t *n = &st->notes[st->n_notes];
        n->color = note_color;
        int copy_len = (text_len < MAX_NOTE_LEN - 1) ? text_len : (MAX_NOTE_LEN - 1);
        if (copy_len > 0) {
            memcpy(n->text, raw + start, copy_len);
        }
        n->text[copy_len] = '\0';
        n->len = copy_len;
        st->n_notes++;

        /* Skip === delimiter */
        if (pos + 3 <= read_bytes && raw[pos] == '=' && raw[pos+1] == '=' && raw[pos+2] == '=') {
            pos += 3;
            while (pos < read_bytes && (raw[pos] == '\r' || raw[pos] == '\n')) pos++;
        }
    }
}

static void sticky_init_default(sticky_t *st) {
    if (st->n_notes > 0) return;

    st->n_notes = 1;
    st->active_note = 0;
    sticky_note_t *n = &st->notes[0];
    n->color = 0;
    const char *welcome = "Welcome to Sticky Notes!\n\n- Click color dots to change theme\n- Use [+] to add new note\n- Edits save to /U/STICKY.TXT automatically";
    kstrcpy_n(n->text, welcome, sizeof(n->text));
    n->len = kstrlen(n->text);
    st->cursor = n->len;
}

/* ============================================================================================
 * DRAWING
 * ============================================================================================ */

static void sticky_draw(window_t *w, int cx, int cy) {
    sticky_t *st = w->priv;
    int win_w = w->w;
    int win_h = w->h - TITLE_H;

    if (st->active_note < 0 || st->active_note >= st->n_notes) {
        st->active_note = 0;
    }
    sticky_note_t *n = &st->notes[st->active_note];
    int color_idx = (n->color >= 0 && n->color <= 3) ? n->color : 0;
    uint32_t bg_col     = sticky_palettes[color_idx][0];
    uint32_t border_col = sticky_palettes[color_idx][1];
    uint32_t ink_col    = sticky_palettes[color_idx][2];

    /* Note Card background */
    gfx_fill_rect(cx, cy, win_w, win_h, bg_col);
    gfx_rect_outline(cx, cy, win_w, win_h, border_col);

    /* 1. Top Toolbar */
    int bar_y = cy + 10;

    /* Previous [<] Button */
    gfx_rrect(cx + 12, bar_y, 24, 22, 4, 0x00FFFFFF, 160);
    gfx_text_c(&font_ub, cx + 24, bar_y + 3, "<", ink_col);

    /* Note Indicator "1 of 3" */
    char ind_buf[24];
    ksnprintf(ind_buf, sizeof ind_buf, "%d / %d", st->active_note + 1, st->n_notes);
    gfx_text(&font_sm, cx + 42, bar_y + 4, ind_buf, ink_col);

    /* Next [>] Button */
    int next_x = cx + 80;
    gfx_rrect(next_x, bar_y, 24, 22, 4, 0x00FFFFFF, 160);
    gfx_text_c(&font_ub, next_x + 12, bar_y + 3, ">", ink_col);

    /* New [+] Button */
    int add_x = next_x + 30;
    gfx_rrect(add_x, bar_y, 24, 22, 4, 0x00FFFFFF, 160);
    gfx_text_c(&font_ub, add_x + 12, bar_y + 3, "+", ink_col);

    /* Delete [Trash/X] Button */
    if (st->n_notes > 1) {
        int del_x = add_x + 30;
        gfx_rrect(del_x, bar_y, 24, 22, 4, 0x00FFFFFF, 160);
        gfx_text_c(&font_ub, del_x + 12, bar_y + 3, "x", 0x00D93838);
    }

    /* Color Swatches (Top Right) */
    int swatch_r = 6;
    for (int c = 0; c < 4; c++) {
        int sw_x = cx + win_w - 68 + c * 15;
        int sw_y = bar_y + 11;
        gfx_circle(sw_x, sw_y, swatch_r, sticky_palettes[c][0], 255);
        gfx_circle(sw_x, sw_y, swatch_r, sticky_palettes[c][1], 255);
        if (c == n->color) {
            gfx_circle(sw_x, sw_y, 2, sticky_palettes[c][2], 255);
        }
    }

    /* Divider */
    gfx_line(cx + 12, bar_y + 28, cx + win_w - 12, bar_y + 28, border_col, 1);

    /* 2. Text Editor Area */
    int text_x = cx + 16;
    int text_y = bar_y + 36;
    int line_h = 18;
    int max_lines = (win_h - 48) / line_h;

    int cur_line = 0;
    int cur_col = 0;

    int pos = 0;
    int l_idx = 0;
    while (pos <= n->len && l_idx < max_lines) {
        int l_start = pos;
        while (pos < n->len && n->text[pos] != '\n') {
            pos++;
        }

        int l_len = pos - l_start;
        char l_buf[80];
        int cp = (l_len < (int)sizeof(l_buf) - 1) ? l_len : ((int)sizeof(l_buf) - 1);
        if (cp > 0) {
            memcpy(l_buf, n->text + l_start, cp);
        }
        l_buf[cp] = '\0';

        int ly = text_y + l_idx * line_h;
        if (cp > 0) {
            gfx_text(&font_ui, text_x, ly, l_buf, ink_col);
        }

        /* Check if cursor is on this line */
        if (st->cursor >= l_start && st->cursor <= pos) {
            cur_line = l_idx;
            int sub_len = st->cursor - l_start;
            char sub_buf[80];
            int sub_cp = (sub_len < (int)sizeof(sub_buf) - 1) ? sub_len : ((int)sizeof(sub_buf) - 1);
            if (sub_cp > 0) {
                memcpy(sub_buf, n->text + l_start, sub_cp);
            }
            sub_buf[sub_cp] = '\0';
            cur_col = (sub_cp > 0) ? gfx_text_w(&font_ui, sub_buf) : 0;

            /* Blinking cursor line */
            if ((ticks / 35) & 1) {
                int cx_pos = text_x + cur_col;
                gfx_line(cx_pos, ly, cx_pos, ly + 14, ink_col, 2);
            }
        }

        if (pos < n->len && n->text[pos] == '\n') pos++;
        l_idx++;
        if (pos == n->len && n->text[pos - 1] == '\n' && l_idx < max_lines) {
            /* Extra blank line at end */
            int ly_extra = text_y + l_idx * line_h;
            if (st->cursor == n->len) {
                cur_line = l_idx;
                cur_col = 0;
                if ((ticks / 35) & 1) {
                    gfx_line(text_x, ly_extra, text_x, ly_extra + 14, ink_col, 2);
                }
            }
            break;
        }
    }

    (void)cur_line; (void)cur_col;

    /* Save indicator in bottom right */
    if (st->save_flash_tick && (ticks - st->save_flash_tick < 150)) {
        gfx_text(&font_sm, cx + win_w - 52, cy + win_h - 16, "Saved", border_col);
    }
}

/* ============================================================================================
 * INPUT & EVENTS
 * ============================================================================================ */

static void sticky_mouse(window_t *w, int lx, int ly, int buttons, int ev) {
    sticky_t *st = w->priv;
    if (ev != 1 || !(buttons & 1)) return;

    int win_w = w->w;
    int bar_y = 10;

    /* Prev [<] */
    if (lx >= 12 && lx <= 36 && ly >= bar_y && ly <= bar_y + 22) {
        if (st->active_note > 0) {
            st->active_note--;
            st->cursor = st->notes[st->active_note].len;
            beep(600, 15);
        }
        return;
    }

    /* Next [>] */
    int next_x = 80;
    if (lx >= next_x && lx <= next_x + 24 && ly >= bar_y && ly <= bar_y + 22) {
        if (st->active_note < st->n_notes - 1) {
            st->active_note++;
            st->cursor = st->notes[st->active_note].len;
            beep(600, 15);
        }
        return;
    }

    /* Add [+] */
    int add_x = next_x + 30;
    if (lx >= add_x && lx <= add_x + 24 && ly >= bar_y && ly <= bar_y + 22) {
        if (st->n_notes < MAX_STICKIES) {
            st->active_note = st->n_notes;
            st->notes[st->n_notes].color = (st->n_notes) % 4;
            st->notes[st->n_notes].text[0] = '\0';
            st->notes[st->n_notes].len = 0;
            st->n_notes++;
            st->cursor = 0;
            sticky_save_to_disk(st);
            beep(750, 25);
        }
        return;
    }

    /* Delete [x] */
    int del_x = add_x + 30;
    if (st->n_notes > 1 && lx >= del_x && lx <= del_x + 24 && ly >= bar_y && ly <= bar_y + 22) {
        for (int i = st->active_note; i < st->n_notes - 1; i++) {
            st->notes[i] = st->notes[i + 1];
        }
        st->n_notes--;
        if (st->active_note >= st->n_notes) st->active_note = st->n_notes - 1;
        st->cursor = st->notes[st->active_note].len;
        sticky_save_to_disk(st);
        beep(350, 25);
        return;
    }

    /* Color Swatches */
    for (int c = 0; c < 4; c++) {
        int sw_x = win_w - 68 + c * 15;
        int sw_y = bar_y + 11;
        int dx = lx - sw_x;
        int dy = ly - sw_y;
        if (dx * dx + dy * dy <= 8 * 8) {
            st->notes[st->active_note].color = c;
            sticky_save_to_disk(st);
            beep(650, 15);
            return;
        }
    }
}

static void sticky_key(window_t *w, int ch) {
    sticky_t *st = w->priv;
    if (st->active_note < 0 || st->active_note >= st->n_notes) return;
    sticky_note_t *n = &st->notes[st->active_note];

    /* Navigation keys */
    if (ch == KEY_LEFT) {
        if (st->cursor > 0) st->cursor--;
        return;
    }
    if (ch == KEY_RIGHT) {
        if (st->cursor < n->len) st->cursor++;
        return;
    }
    if (ch == KEY_HOME) {
        /* Move to start of line */
        while (st->cursor > 0 && n->text[st->cursor - 1] != '\n') st->cursor--;
        return;
    }
    if (ch == KEY_END) {
        /* Move to end of line */
        while (st->cursor < n->len && n->text[st->cursor] != '\n') st->cursor++;
        return;
    }

    /* Backspace */
    if (ch == 8 || ch == 0x7F) {
        if (st->cursor > 0) {
            for (int i = st->cursor - 1; i < n->len; i++) {
                n->text[i] = n->text[i + 1];
            }
            n->len--;
            st->cursor--;
            sticky_save_to_disk(st);
        }
        return;
    }

    /* Enter / Newline */
    if (ch == 10 || ch == '\n') {
        if (n->len < MAX_NOTE_LEN - 2) {
            for (int i = n->len; i >= st->cursor; i--) {
                n->text[i + 1] = n->text[i];
            }
            n->text[st->cursor] = '\n';
            n->len++;
            st->cursor++;
            sticky_save_to_disk(st);
        }
        return;
    }

    /* Printable ASCII */
    if (ch >= 32 && ch <= 126) {
        if (n->len < MAX_NOTE_LEN - 2) {
            for (int i = n->len; i >= st->cursor; i--) {
                n->text[i + 1] = n->text[i];
            }
            n->text[st->cursor] = (char)ch;
            n->len++;
            st->cursor++;
            sticky_save_to_disk(st);
        }
    }
}

/* ============================================================================================
 * CONSTRUCTOR
 * ============================================================================================ */

window_t *app_sticky(int x, int y) {
    window_t *w = kzalloc(sizeof *w);
    sticky_t *st = kzalloc(sizeof *st);
    if (!w || !st) {
        kfree(w);
        kfree(st);
        return NULL;
    }

    w->x = x;
    w->y = y;
    w->w = 340;
    w->h = 240 + TITLE_H;
    kstrcpy_n(w->title, "Sticky Notes", sizeof w->title);

    w->draw = sticky_draw;
    w->mouse = sticky_mouse;
    w->key = sticky_key;
    w->animate = true;
    w->priv = st;

    sticky_load_from_disk(st);
    sticky_init_default(st);

    return w;
}

