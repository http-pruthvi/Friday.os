/* ============================================================================================
 * u_hex.c - Hex Viewer & Binary Inspector for Friday OS
 * Owned by Pruthvi. Freestanding C, no float, no libc.
 *
 * Features:
 *   1. Real FAT32 file loader: Browse files in root, /boot, /BIN, /U or quick files.
 *   2. Classic 3-column view:
 *      Offset (8 hex digits) | Hex Dump (16 bytes per row) | ASCII column
 *   3. Interactive Data Inspector:
 *      Click any byte to inspect: Hex, uint8, int8, uint16, uint32, Binary bits, Char.
 *   4. Navigation:
 *      Scroll bar, Up/Down, Page Up/Down, Jump to Start, End, +256, -256.
 * ============================================================================================ */

#include "kernel.h"

#define MAX_HEX_BUF     32768
#define BYTES_PER_ROW   16
#define VISIBLE_ROWS    18

typedef struct {
    char name[32];
    uint32_t cluster;
    uint32_t size;
    bool is_dir;
} file_item_t;

typedef struct {
    /* File & Buffer */
    uint8_t buffer[MAX_HEX_BUF];
    int file_size;
    int loaded_bytes;
    char current_file[40];

    /* Navigation */
    int scroll_row;      /* Row index (each row = 16 bytes) */
    int selected_byte;   /* Byte offset selected by user */

    /* File List Sidebar */
    file_item_t files[32];
    int file_count;
    int selected_file_idx;
    uint32_t current_dir_cluster;
    char current_dir_name[16];

    /* Jump offset */
    int jump_offset;
} hex_state_t;

/* Format an integer into hex string (fixed width with leading zeros) */
static void fmt_hex_n(char *out, uint32_t val, int digits) {
    const char hex_chars[] = "0123456789ABCDEF";
    for (int i = digits - 1; i >= 0; i--) {
        out[i] = hex_chars[val & 0x0F];
        val >>= 4;
    }
    out[digits] = '\0';
}

/* Format an integer into binary string (8 bits) */
static void fmt_bin8(char *out, uint8_t val) {
    for (int i = 7; i >= 0; i--) {
        out[7 - i] = (val & (1 << i)) ? '1' : '0';
    }
    out[8] = '\0';
}

/* Populate sidebar file list from current directory */
static void load_dir_files(hex_state_t *s, uint32_t dir_cluster, const char *dir_name) {
    if (!fs_ready()) return;

    s->current_dir_cluster = dir_cluster;
    kstrcpy_n(s->current_dir_name, dir_name, sizeof s->current_dir_name);
    s->file_count = 0;

    fs_dirent_t raw_list[32];
    int count = fs_list(dir_cluster, raw_list, 32);

    for (int i = 0; i < count && s->file_count < 32; i++) {
        if (raw_list[i].name[0] == '.') continue;
        file_item_t *item = &s->files[s->file_count++];
        kstrcpy_n(item->name, raw_list[i].name, sizeof item->name);
        item->cluster = raw_list[i].cluster;
        item->size = raw_list[i].size;
        item->is_dir = raw_list[i].is_dir;
    }
}

/* Load file content into buffer */
static void open_file_by_item(hex_state_t *s, const file_item_t *item) {
    if (!fs_ready() || item->is_dir) return;

    ksnprintf(s->current_file, sizeof s->current_file, "/%s/%s",
              s->current_dir_name[0] ? s->current_dir_name : "", item->name);

    int to_read = (int)item->size;
    if (to_read > MAX_HEX_BUF) to_read = MAX_HEX_BUF;

    memset(s->buffer, 0, sizeof s->buffer);
    s->loaded_bytes = fs_read_file(item->cluster, item->size, s->buffer, to_read);
    s->file_size = (int)item->size;

    s->scroll_row = 0;
    s->selected_byte = 0;
}

/* ---------------- Rendering ---------------- */

static void draw_hex_view(window_t *w, int cx, int cy) {
    hex_state_t *s = (hex_state_t *)w->priv;
    if (!s) return;

    int win_w = w->w;
    int win_h = w->h - TITLE_H;

    gfx_fill_rect(cx, cy, win_w, win_h, COL_WIN);

    /* --- Left Sidebar: File Browser (180 px wide) --- */
    int sb_w = 175;
    int sb_h = win_h - 20;
    gfx_rrect(cx + 10, cy + 10, sb_w, sb_h, 8, 0x00F8FAFC, 255);
    gfx_rrect_border(cx + 10, cy + 10, sb_w, sb_h, 8, COL_LINE, 200);

    /* Sidebar Title & Quick Nav */
    gfx_text(&font_ub, cx + 18, cy + 18, "Disk Files", COL_INK);

    /* Quick directory buttons */
    const char *dirs[3] = { "/", "boot", "U" };
    int dir_btn_w = 42;
    for (int i = 0; i < 3; i++) {
        bool is_cur = (kstrcmp(s->current_dir_name, dirs[i]) == 0);
        uint32_t bg = is_cur ? COL_BLUE : 0x00E2E5EC;
        uint32_t fg = is_cur ? 0x00FFFFFF : COL_INK;
        gfx_rrect(cx + 18 + i * 48, cy + 38, dir_btn_w, 20, 4, bg, 255);
        gfx_text_c(&font_sm, cx + 18 + i * 48 + dir_btn_w / 2, cy + 40, dirs[i], fg);
    }

    /* List Files */
    int fy = cy + 68;
    for (int i = 0; i < s->file_count && i < 16; i++) {
        file_item_t *f = &s->files[i];
        bool sel = (i == s->selected_file_idx);

        if (sel) {
            gfx_rrect(cx + 14, fy - 2, sb_w - 8, 20, 4, 0x00E0E7FF, 255);
        }

        char item_str[36];
        if (f->is_dir) {
            ksnprintf(item_str, sizeof item_str, "[%s]", f->name);
            gfx_text(&font_ui, cx + 20, fy, item_str, COL_BLUE);
        } else {
            ksnprintf(item_str, sizeof item_str, "%s", f->name);
            gfx_text(&font_ui, cx + 20, fy, item_str, sel ? 0x001E3A8A : COL_INK);

            char sz_buf[16];
            ksnprintf(sz_buf, sizeof sz_buf, "%dB", f->size);
            gfx_text_c(&font_sm, cx + sb_w - 15, fy + 2, sz_buf, 0x0064748B);
        }
        fy += 21;
    }

    /* --- Middle Area: Hex Dump Grid (365 px wide) --- */
    int hex_x = cx + sb_w + 20;
    int hex_y = cy + 10;
    int hex_w = 370;
    int hex_h = win_h - 20;

    gfx_rrect(hex_x, hex_y, hex_w, hex_h, 8, 0x00FFFFFF, 255);
    gfx_rrect_border(hex_x, hex_y, hex_w, hex_h, 8, COL_LINE, 200);

    /* Hex Header (File Path & Offset info) */
    char file_hdr[64];
    ksnprintf(file_hdr, sizeof file_hdr, "%s (%d bytes)",
              s->current_file[0] ? s->current_file : "No file opened", s->file_size);
    gfx_text(&font_ub, hex_x + 12, hex_y + 10, file_hdr, COL_INK);

    /* Column Headers (aligned per column without overlapping ASCII) */
    int col_y = hex_y + 32;
    gfx_text(&font_sm, hex_x + 12, col_y, "OFFSET", 0x0064748B);
    for (int b = 0; b < BYTES_PER_ROW; b++) {
        int group_extra = (b / 4) * 4;
        int bx = hex_x + 85 + b * 13 + group_extra;
        char bh[4];
        fmt_hex_n(bh, b, 2);
        gfx_text(&font_sm, bx, col_y, bh, 0x0064748B);
    }
    gfx_text(&font_sm, hex_x + 300, col_y, "ASCII", 0x0064748B);

    gfx_line(hex_x + 10, col_y + 15, hex_x + hex_w - 10, col_y + 15, 0x00E2E8F0, 1);

    /* Render Visible Rows */
    int total_rows = (s->loaded_bytes + BYTES_PER_ROW - 1) / BYTES_PER_ROW;
    if (total_rows == 0) total_rows = 1;

    int row_start_y = col_y + 20;
    char hex_str[10];

    for (int r = 0; r < VISIBLE_ROWS; r++) {
        int cur_row = s->scroll_row + r;
        int row_y = row_start_y + r * 18;

        if (cur_row >= total_rows) break;

        uint32_t offset = cur_row * BYTES_PER_ROW;
        fmt_hex_n(hex_str, offset, 8);
        gfx_text(&font_ui, hex_x + 12, row_y, hex_str, 0x00475569);

        /* Render 16 Bytes Hex */
        char byte_hex[4];
        char ascii_char[2] = { 0, 0 };

        for (int b = 0; b < BYTES_PER_ROW; b++) {
            int byte_idx = cur_row * BYTES_PER_ROW + b;
            if (byte_idx >= s->loaded_bytes) break;

            uint8_t val = s->buffer[byte_idx];
            fmt_hex_n(byte_hex, val, 2);

            int group_extra = (b / 4) * 4;
            int bx = hex_x + 85 + b * 13 + group_extra;

            /* Selected byte highlight */
            if (byte_idx == s->selected_byte) {
                gfx_rrect(bx - 2, row_y - 1, 14, 15, 2, COL_BLUE, 255);
                gfx_text(&font_sm, bx, row_y, byte_hex, 0x00FFFFFF);
            } else {
                uint32_t b_col = (val == 0) ? 0x0094A3B8 : COL_INK;
                gfx_text(&font_sm, bx, row_y, byte_hex, b_col);
            }

            /* ASCII column */
            int ax = hex_x + 300 + b * 4;
            char ch = (val >= 32 && val <= 126) ? (char)val : '.';
            ascii_char[0] = ch;

            if (byte_idx == s->selected_byte) {
                gfx_rrect(ax - 1, row_y - 1, 6, 15, 1, 0x00FDE047, 255);
                gfx_text(&font_sm, ax, row_y, ascii_char, 0x00000000);
            } else {
                gfx_text(&font_sm, ax, row_y, ascii_char, (ch == '.') ? 0x0094A3B8 : COL_INK);
            }
        }
    }

    /* Scroll Navigation Indicators */
    int nav_y = hex_y + hex_h - 26;
    gfx_line(hex_x + 10, nav_y - 6, hex_x + hex_w - 10, nav_y - 6, 0x00E2E8F0, 1);

    char row_info[32];
    ksnprintf(row_info, sizeof row_info, "Row %d / %d", s->scroll_row + 1, total_rows);
    gfx_text(&font_sm, hex_x + 12, nav_y, row_info, 0x0064748B);

    /* Quick jump buttons: [Top] [PgUp] [PgDn] [Bottom] */
    const char *jumps[4] = { "Top", "PgUp", "PgDn", "End" };
    int jx = hex_x + 180;
    for (int i = 0; i < 4; i++) {
        gfx_rrect(jx + i * 45, nav_y - 2, 40, 18, 3, 0x00E2E5EC, 255);
        gfx_text_c(&font_sm, jx + i * 45 + 20, nav_y, jumps[i], COL_INK);
    }

    /* --- Right Panel: Data Inspector (145 px wide) --- */
    int insp_x = hex_x + hex_w + 12;
    int insp_y = cy + 10;
    int insp_w = win_w - (insp_x - cx) - 10;
    int insp_h = win_h - 20;

    gfx_rrect(insp_x, insp_y, insp_w, insp_h, 8, 0x00F8FAFC, 255);
    gfx_rrect_border(insp_x, insp_y, insp_w, insp_h, 8, COL_LINE, 200);

    gfx_text(&font_ub, insp_x + 12, insp_y + 12, "Inspector", COL_INK);

    if (s->loaded_bytes > 0 && s->selected_byte >= 0 && s->selected_byte < s->loaded_bytes) {
        int idx = s->selected_byte;
        uint8_t u8 = s->buffer[idx];
        int8_t s8 = (int8_t)u8;

        /* Little-endian 16-bit and 32-bit values */
        uint16_t u16 = (idx + 1 < s->loaded_bytes) ? (uint16_t)(u8 | (s->buffer[idx + 1] << 8)) : u8;
        int16_t s16 = (int16_t)u16;

        uint32_t u32 = 0;
        for (int k = 0; k < 4 && idx + k < s->loaded_bytes; k++) {
            u32 |= ((uint32_t)s->buffer[idx + k]) << (k * 8);
        }
        int32_t s32 = (int32_t)u32;

        int iy = insp_y + 40;
        char lbuf[48];

        /* Offset */
        gfx_text(&font_sm, insp_x + 12, iy, "Offset:", 0x0064748B);
        ksnprintf(lbuf, sizeof lbuf, "0x%X (%d)", idx, idx);
        gfx_text(&font_ui, insp_x + 12, iy + 14, lbuf, COL_BLUE);
        iy += 38;

        /* Hex & Char */
        gfx_text(&font_sm, insp_x + 12, iy, "Hex / Char:", 0x0064748B);
        char c_val = (u8 >= 32 && u8 <= 126) ? (char)u8 : '.';
        ksnprintf(lbuf, sizeof lbuf, "0x%02X  '%c'", u8, c_val);
        gfx_text(&font_ui, insp_x + 12, iy + 14, lbuf, COL_INK);
        iy += 38;

        /* Binary Bits */
        gfx_text(&font_sm, insp_x + 12, iy, "Binary (8-bit):", 0x0064748B);
        char bin_str[10];
        fmt_bin8(bin_str, u8);
        gfx_text(&font_ui, insp_x + 12, iy + 14, bin_str, 0x000F766E);
        iy += 38;

        /* uint8 / int8 */
        gfx_text(&font_sm, insp_x + 12, iy, "int8 / uint8:", 0x0064748B);
        ksnprintf(lbuf, sizeof lbuf, "%d / %u", s8, u8);
        gfx_text(&font_ui, insp_x + 12, iy + 14, lbuf, COL_INK);
        iy += 38;

        /* uint16 (LE) */
        gfx_text(&font_sm, insp_x + 12, iy, "int16 / uint16:", 0x0064748B);
        ksnprintf(lbuf, sizeof lbuf, "%d / %u", s16, u16);
        gfx_text(&font_ui, insp_x + 12, iy + 14, lbuf, COL_INK);
        iy += 38;

        /* uint32 (LE) */
        gfx_text(&font_sm, insp_x + 12, iy, "int32 / uint32:", 0x0064748B);
        ksnprintf(lbuf, sizeof lbuf, "%d", s32);
        gfx_text(&font_ui, insp_x + 12, iy + 14, lbuf, COL_INK);
        ksnprintf(lbuf, sizeof lbuf, "0x%08X", u32);
        gfx_text(&font_sm, insp_x + 12, iy + 30, lbuf, 0x0064748B);
    } else {
        gfx_text(&font_ui, insp_x + 12, insp_y + 45, "No byte selected", 0x0094A3B8);
    }
}

/* ---------------- Event Handlers ---------------- */

static void hex_mouse(window_t *w, int lx, int ly, int buttons, int ev) {
    (void)buttons;
    (void)w;
    hex_state_t *s = (hex_state_t *)w->priv;
    if (!s || ev != 1) return;

    int sb_w = 175;

    /* 1. Quick Directory Bar clicks */
    if (lx >= 18 && lx <= 18 + 3 * 48 && ly >= 38 && ly <= 58) {
        int idx = (lx - 18) / 48;
        if (idx == 0) {
            load_dir_files(s, fs_root(), "");
        } else if (idx == 1) {
            fs_dirent_t ent;
            if (fs_find(fs_root(), "boot", &ent) && ent.is_dir) {
                load_dir_files(s, ent.cluster, "boot");
            }
        } else if (idx == 2) {
            fs_dirent_t ent;
            if (fs_find(fs_root(), "U", &ent) && ent.is_dir) {
                load_dir_files(s, ent.cluster, "U");
            }
        }
        return;
    }

    /* 2. File list clicks */
    if (lx >= 10 && lx <= 10 + sb_w && ly >= 68 && ly <= 68 + 16 * 21) {
        int f_idx = (ly - 68) / 21;
        if (f_idx >= 0 && f_idx < s->file_count) {
            s->selected_file_idx = f_idx;
            file_item_t *item = &s->files[f_idx];
            if (item->is_dir) {
                load_dir_files(s, item->cluster, item->name);
            } else {
                open_file_by_item(s, item);
            }
        }
        return;
    }

    /* 3. Hex dump byte selection clicks */
    int hex_x = sb_w + 20;
    int col_y = 42;
    int row_start_y = col_y + 20;

    int total_rows = (s->loaded_bytes + BYTES_PER_ROW - 1) / BYTES_PER_ROW;

    if (lx >= hex_x + 85 && lx <= hex_x + 85 + 16 * 13 + 16 &&
        ly >= row_start_y && ly <= row_start_y + VISIBLE_ROWS * 18) {
        int r = (ly - row_start_y) / 18;
        int cur_row = s->scroll_row + r;
        if (cur_row < total_rows) {
            int rel_x = lx - (hex_x + 85);
            int b = rel_x / 14;
            if (b >= 0 && b < 16) {
                int byte_idx = cur_row * BYTES_PER_ROW + b;
                if (byte_idx < s->loaded_bytes) {
                    s->selected_byte = byte_idx;
                }
            }
        }
        return;
    }

    /* 4. Quick Jump navigation buttons */
    int hex_w = 370;
    int nav_y = hex_w > 0 ? (w->h - TITLE_H - 36) : 0;
    int jx = hex_x + 180;
    if (lx >= jx && lx <= jx + 4 * 45 && ly >= nav_y && ly <= nav_y + 20) {
        int btn = (lx - jx) / 45;
        if (btn == 0) {
            /* Top */
            s->scroll_row = 0;
            s->selected_byte = 0;
        } else if (btn == 1) {
            /* PgUp */
            s->scroll_row -= VISIBLE_ROWS;
            if (s->scroll_row < 0) s->scroll_row = 0;
            s->selected_byte = s->scroll_row * BYTES_PER_ROW;
        } else if (btn == 2) {
            /* PgDn */
            s->scroll_row += VISIBLE_ROWS;
            if (s->scroll_row > total_rows - VISIBLE_ROWS) {
                s->scroll_row = total_rows - VISIBLE_ROWS;
            }
            if (s->scroll_row < 0) s->scroll_row = 0;
            s->selected_byte = s->scroll_row * BYTES_PER_ROW;
        } else if (btn == 3) {
            /* End */
            s->scroll_row = total_rows - VISIBLE_ROWS;
            if (s->scroll_row < 0) s->scroll_row = 0;
            s->selected_byte = s->loaded_bytes > 0 ? s->loaded_bytes - 1 : 0;
        }
        return;
    }
}

static void hex_wheel(window_t *w, int dz) {
    hex_state_t *s = (hex_state_t *)w->priv;
    if (!s) return;

    int total_rows = (s->loaded_bytes + BYTES_PER_ROW - 1) / BYTES_PER_ROW;
    if (dz < 0) {
        s->scroll_row += 3;
        if (s->scroll_row > total_rows - VISIBLE_ROWS) {
            s->scroll_row = total_rows - VISIBLE_ROWS;
        }
    } else {
        s->scroll_row -= 3;
        if (s->scroll_row < 0) s->scroll_row = 0;
    }
    if (s->scroll_row < 0) s->scroll_row = 0;
}

static void hex_key(window_t *w, int ch) {
    hex_state_t *s = (hex_state_t *)w->priv;
    if (!s) return;

    int total_rows = (s->loaded_bytes + BYTES_PER_ROW - 1) / BYTES_PER_ROW;

    if (ch == KEY_UP) {
        if (s->selected_byte >= BYTES_PER_ROW) {
            s->selected_byte -= BYTES_PER_ROW;
            int sel_row = s->selected_byte / BYTES_PER_ROW;
            if (sel_row < s->scroll_row) s->scroll_row = sel_row;
        }
    } else if (ch == KEY_DOWN) {
        if (s->selected_byte + BYTES_PER_ROW < s->loaded_bytes) {
            s->selected_byte += BYTES_PER_ROW;
            int sel_row = s->selected_byte / BYTES_PER_ROW;
            if (sel_row >= s->scroll_row + VISIBLE_ROWS) {
                s->scroll_row = sel_row - VISIBLE_ROWS + 1;
            }
        }
    } else if (ch == KEY_LEFT) {
        if (s->selected_byte > 0) {
            s->selected_byte--;
            int sel_row = s->selected_byte / BYTES_PER_ROW;
            if (sel_row < s->scroll_row) s->scroll_row = sel_row;
        }
    } else if (ch == KEY_RIGHT) {
        if (s->selected_byte + 1 < s->loaded_bytes) {
            s->selected_byte++;
            int sel_row = s->selected_byte / BYTES_PER_ROW;
            if (sel_row >= s->scroll_row + VISIBLE_ROWS) {
                s->scroll_row = sel_row - VISIBLE_ROWS + 1;
            }
        }
    } else if (ch == KEY_PGUP) {
        s->scroll_row -= VISIBLE_ROWS;
        if (s->scroll_row < 0) s->scroll_row = 0;
        s->selected_byte = s->scroll_row * BYTES_PER_ROW;
    } else if (ch == KEY_PGDN) {
        s->scroll_row += VISIBLE_ROWS;
        if (s->scroll_row > total_rows - VISIBLE_ROWS) {
            s->scroll_row = total_rows - VISIBLE_ROWS;
        }
        if (s->scroll_row < 0) s->scroll_row = 0;
        s->selected_byte = s->scroll_row * BYTES_PER_ROW;
    } else if (ch == KEY_HOME) {
        s->scroll_row = 0;
        s->selected_byte = 0;
    } else if (ch == KEY_END) {
        s->scroll_row = total_rows - VISIBLE_ROWS;
        if (s->scroll_row < 0) s->scroll_row = 0;
        s->selected_byte = s->loaded_bytes > 0 ? s->loaded_bytes - 1 : 0;
    }
}

static void destroy(window_t *w) {
    if (w->priv) {
        kfree(w->priv);
        w->priv = NULL;
    }
}

window_t *app_hex(int x, int y) {
    window_t *w = kzalloc(sizeof(window_t));
    if (!w) return NULL;

    hex_state_t *s = kzalloc(sizeof(hex_state_t));
    if (!s) {
        kfree(w);
        return NULL;
    }

    w->x = x;
    w->y = y;
    w->w = 720;
    w->h = 460;
    kstrcpy_n(w->title, "Hex Viewer", sizeof w->title);

    w->draw = draw_hex_view;
    w->mouse = hex_mouse;
    w->wheel = hex_wheel;
    w->key = hex_key;
    w->destroy = destroy;
    w->priv = s;

    /* Initialize files from root */
    load_dir_files(s, fs_root(), "");

    /* If files available, auto-open the first regular file or README.TXT */
    for (int i = 0; i < s->file_count; i++) {
        if (!s->files[i].is_dir) {
            s->selected_file_idx = i;
            open_file_by_item(s, &s->files[i]);
            break;
        }
    }

    return w;
}
