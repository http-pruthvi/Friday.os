/* ============================================================================================
 * u_sheet.c - Spreadsheet Lite & Table Calculator for Friday OS
 * Owned by Pruthvi. Freestanding C, no float, no libc.
 *
 * Features:
 *   1. 6 Columns (A-F) x 20 Rows (1-20) calculation grid (120 cells)
 *   2. Formula bar showing Cell Coordinate (e.g. B4), raw formula, evaluated value
 *   3. Built-in Integer Formula Engine:
 *      - =SUM(A1:A5)
 *      - =AVG(B1:B5)
 *      - =MAX(C1:C10)
 *      - =MIN(D1:D10)
 *      - =A1+B1, =A1-B1, =A1*B1, =A1/B1 (guarded against div-by-zero)
 *   4. Excel-style navigation:
 *      - Arrow keys, Enter (move down), Tab (move right)
 *      - Green accent active cell highlight
 *   5. Persistence: Save/load tabular data to /U/SHEET.CSV
 * ============================================================================================ */

#include "kernel.h"

#define COLS_COUNT      6   /* A, B, C, D, E, F */
#define ROWS_COUNT     20   /* 1 .. 20 */
#define CELL_TEXT_LEN  32

typedef struct {
    char raw[CELL_TEXT_LEN];   /* Raw string, e.g. "120" or "=SUM(A1:A5)" or "Salary" */
    int evaluated_val;         /* Evaluated numeric result */
    bool is_num;               /* True if cell is a valid numeric value */
} cell_t;

typedef struct {
    cell_t cells[ROWS_COUNT][COLS_COUNT];

    int sel_col;               /* 0..5 */
    int sel_row;               /* 0..19 */
    int scroll_row;            /* Vertical scroll offset */

    /* Inline editing */
    bool editing;
    char edit_buf[CELL_TEXT_LEN];
    int edit_cursor;

    /* Caret blink */
    uint64_t last_blink;
    bool caret_on;

    /* Persistence */
    bool dirty;
    char status_msg[48];
} sheet_state_t;

/* String helpers */
static int sheet_atoi(const char *s) {
    int res = 0;
    int sign = 1;
    while (*s == ' ') s++;
    if (*s == '-') { sign = -1; s++; }
    else if (*s == '+') s++;
    while (*s >= '0' && *s <= '9') {
        res = res * 10 + (*s - '0');
        s++;
    }
    return res * sign;
}

static bool sheet_is_int(const char *s) {
    while (*s == ' ') s++;
    if (*s == '-' || *s == '+') s++;
    if (*s < '0' || *s > '9') return false;
    while (*s >= '0' && *s <= '9') s++;
    while (*s == ' ') s++;
    return (*s == '\0');
}

/* Parse cell reference, e.g. "A1" or "C12". Returns true if valid, fills out_c and out_r (0-based) */
static bool parse_cell_ref(const char *s, int *out_c, int *out_r) {
    while (*s == ' ') s++;
    char col_char = *s;
    if (col_char >= 'a' && col_char <= 'f') col_char -= 32;
    if (col_char < 'A' || col_char > 'F') return false;
    s++;

    int row_num = 0;
    if (*s < '0' || *s > '9') return false;
    while (*s >= '0' && *s <= '9') {
        row_num = row_num * 10 + (*s - '0');
        s++;
    }
    if (row_num < 1 || row_num > ROWS_COUNT) return false;

    *out_c = col_char - 'A';
    *out_r = row_num - 1;
    return true;
}

/* ---------------- Formula Evaluation ---------------- */

static void evaluate_all_cells(sheet_state_t *s) {
    /* Pass 1: Parse literals and constants */
    for (int r = 0; r < ROWS_COUNT; r++) {
        for (int c = 0; c < COLS_COUNT; c++) {
            cell_t *cell = &s->cells[r][c];
            if (cell->raw[0] != '=') {
                if (sheet_is_int(cell->raw)) {
                    cell->evaluated_val = sheet_atoi(cell->raw);
                    cell->is_num = true;
                } else {
                    cell->evaluated_val = 0;
                    cell->is_num = false;
                }
            }
        }
    }

    /* Pass 2: Evaluate formulas */
    for (int r = 0; r < ROWS_COUNT; r++) {
        for (int c = 0; c < COLS_COUNT; c++) {
            cell_t *cell = &s->cells[r][c];
            if (cell->raw[0] == '=') {
                const char *f = cell->raw + 1;
                while (*f == ' ') f++;

                /* Check for =SUM(A1:A5) */
                if (kstrncmp(f, "SUM(", 4) == 0 || kstrncmp(f, "sum(", 4) == 0) {
                    const char *p = f + 4;
                    int c1, r1, c2, r2;
                    if (parse_cell_ref(p, &c1, &r1)) {
                        while (*p && *p != ':' && *p != '.') p++;
                        if (*p == ':' || *p == '.') {
                            while (*p == ':' || *p == '.') p++;
                            if (parse_cell_ref(p, &c2, &r2)) {
                                int sum = 0;
                                int min_r = r1 < r2 ? r1 : r2;
                                int max_r = r1 > r2 ? r1 : r2;
                                int min_c = c1 < c2 ? c1 : c2;
                                int max_c = c1 > c2 ? c1 : c2;
                                for (int ir = min_r; ir <= max_r; ir++) {
                                    for (int ic = min_c; ic <= max_c; ic++) {
                                        if (s->cells[ir][ic].is_num) sum += s->cells[ir][ic].evaluated_val;
                                    }
                                }
                                cell->evaluated_val = sum;
                                cell->is_num = true;
                                continue;
                            }
                        }
                    }
                }

                /* Check for =AVG(A1:A5) */
                if (kstrncmp(f, "AVG(", 4) == 0 || kstrncmp(f, "avg(", 4) == 0) {
                    const char *p = f + 4;
                    int c1, r1, c2, r2;
                    if (parse_cell_ref(p, &c1, &r1)) {
                        while (*p && *p != ':' && *p != '.') p++;
                        if (*p == ':' || *p == '.') {
                            while (*p == ':' || *p == '.') p++;
                            if (parse_cell_ref(p, &c2, &r2)) {
                                int sum = 0;
                                int cnt = 0;
                                int min_r = r1 < r2 ? r1 : r2;
                                int max_r = r1 > r2 ? r1 : r2;
                                int min_c = c1 < c2 ? c1 : c2;
                                int max_c = c1 > c2 ? c1 : c2;
                                for (int ir = min_r; ir <= max_r; ir++) {
                                    for (int ic = min_c; ic <= max_c; ic++) {
                                        if (s->cells[ir][ic].is_num) {
                                            sum += s->cells[ir][ic].evaluated_val;
                                            cnt++;
                                        }
                                    }
                                }
                                cell->evaluated_val = (cnt > 0) ? (sum / cnt) : 0;
                                cell->is_num = true;
                                continue;
                            }
                        }
                    }
                }

                /* Check for =MAX(A1:A5) */
                if (kstrncmp(f, "MAX(", 4) == 0 || kstrncmp(f, "max(", 4) == 0) {
                    const char *p = f + 4;
                    int c1, r1, c2, r2;
                    if (parse_cell_ref(p, &c1, &r1)) {
                        while (*p && *p != ':' && *p != '.') p++;
                        if (*p == ':' || *p == '.') {
                            while (*p == ':' || *p == '.') p++;
                            if (parse_cell_ref(p, &c2, &r2)) {
                                int max_val = -2147483647;
                                bool found = false;
                                int min_r = r1 < r2 ? r1 : r2;
                                int max_r = r1 > r2 ? r1 : r2;
                                int min_c = c1 < c2 ? c1 : c2;
                                int max_c = c1 > c2 ? c1 : c2;
                                for (int ir = min_r; ir <= max_r; ir++) {
                                    for (int ic = min_c; ic <= max_c; ic++) {
                                        if (s->cells[ir][ic].is_num) {
                                            if (!found || s->cells[ir][ic].evaluated_val > max_val) {
                                                max_val = s->cells[ir][ic].evaluated_val;
                                                found = true;
                                            }
                                        }
                                    }
                                }
                                cell->evaluated_val = found ? max_val : 0;
                                cell->is_num = true;
                                continue;
                            }
                        }
                    }
                }

                /* Check for =MIN(A1:A5) */
                if (kstrncmp(f, "MIN(", 4) == 0 || kstrncmp(f, "min(", 4) == 0) {
                    const char *p = f + 4;
                    int c1, r1, c2, r2;
                    if (parse_cell_ref(p, &c1, &r1)) {
                        while (*p && *p != ':' && *p != '.') p++;
                        if (*p == ':' || *p == '.') {
                            while (*p == ':' || *p == '.') p++;
                            if (parse_cell_ref(p, &c2, &r2)) {
                                int min_val = 2147483647;
                                bool found = false;
                                int min_r = r1 < r2 ? r1 : r2;
                                int max_r = r1 > r2 ? r1 : r2;
                                int min_c = c1 < c2 ? c1 : c2;
                                int max_c = c1 > c2 ? c1 : c2;
                                for (int ir = min_r; ir <= max_r; ir++) {
                                    for (int ic = min_c; ic <= max_c; ic++) {
                                        if (s->cells[ir][ic].is_num) {
                                            if (!found || s->cells[ir][ic].evaluated_val < min_val) {
                                                min_val = s->cells[ir][ic].evaluated_val;
                                                found = true;
                                            }
                                        }
                                    }
                                }
                                cell->evaluated_val = found ? min_val : 0;
                                cell->is_num = true;
                                continue;
                            }
                        }
                    }
                }

                /* Simple arithmetic: =A1+B1, =A1-B1, =A1*B1, =A1/B1 */
                int c1, r1, c2, r2;
                const char *p = f;
                if (parse_cell_ref(p, &c1, &r1)) {
                    while (*p && *p != '+' && *p != '-' && *p != '*' && *p != '/') p++;
                    char op = *p;
                    if (op) {
                        p++;
                        if (parse_cell_ref(p, &c2, &r2)) {
                            int v1 = s->cells[r1][c1].evaluated_val;
                            int v2 = s->cells[r2][c2].evaluated_val;
                            int res = 0;
                            if (op == '+') res = v1 + v2;
                            else if (op == '-') res = v1 - v2;
                            else if (op == '*') res = v1 * v2;
                            else if (op == '/' && v2 != 0) res = v1 / v2;

                            cell->evaluated_val = res;
                            cell->is_num = true;
                            continue;
                        }
                    }
                }

                /* Single cell reference: =A1 */
                if (parse_cell_ref(f, &c1, &r1)) {
                    cell->evaluated_val = s->cells[r1][c1].evaluated_val;
                    cell->is_num = s->cells[r1][c1].is_num;
                    continue;
                }

                cell->evaluated_val = 0;
                cell->is_num = false;
            }
        }
    }
}

/* ---------------- Persistence ---------------- */

static void save_sheet_csv(sheet_state_t *s) {
    if (!fs_ready()) return;
    fs_dirent_t u_ent;
    if (!fs_find(fs_root(), "U", &u_ent) || !u_ent.is_dir) return;

    char buf[4096];
    int len = 0;

    for (int r = 0; r < ROWS_COUNT; r++) {
        for (int c = 0; c < COLS_COUNT; c++) {
            const char *raw = s->cells[r][c].raw;
            int clen = (int)kstrlen(raw);
            if (len + clen + 2 < (int)sizeof(buf)) {
                memcpy(&buf[len], raw, clen);
                len += clen;
                if (c < COLS_COUNT - 1) buf[len++] = ',';
            }
        }
        if (len + 1 < (int)sizeof(buf)) buf[len++] = '\n';
    }

    fs_write_file(u_ent.cluster, "SHEET.CSV", buf, (uint32_t)len);
    kstrcpy_n(s->status_msg, "Saved to /U/SHEET.CSV", sizeof s->status_msg);
    s->dirty = false;
    beep(880, 50);
}

static void load_sheet_csv(sheet_state_t *s) {
    if (!fs_ready()) return;
    fs_dirent_t u_ent, f_ent;
    if (!fs_find(fs_root(), "U", &u_ent) || !u_ent.is_dir) return;
    if (!fs_find(u_ent.cluster, "SHEET.CSV", &f_ent) || f_ent.is_dir || f_ent.size == 0) {
        /* Initialize with starter template */
        kstrcpy_n(s->cells[0][0].raw, "Item", CELL_TEXT_LEN);
        kstrcpy_n(s->cells[0][1].raw, "Cost", CELL_TEXT_LEN);
        kstrcpy_n(s->cells[0][2].raw, "Qty", CELL_TEXT_LEN);
        kstrcpy_n(s->cells[0][3].raw, "Total", CELL_TEXT_LEN);

        kstrcpy_n(s->cells[1][0].raw, "Board", CELL_TEXT_LEN);
        kstrcpy_n(s->cells[1][1].raw, "45", CELL_TEXT_LEN);
        kstrcpy_n(s->cells[1][2].raw, "2", CELL_TEXT_LEN);
        kstrcpy_n(s->cells[1][3].raw, "=B2*C2", CELL_TEXT_LEN);

        kstrcpy_n(s->cells[2][0].raw, "Cables", CELL_TEXT_LEN);
        kstrcpy_n(s->cells[2][1].raw, "15", CELL_TEXT_LEN);
        kstrcpy_n(s->cells[2][2].raw, "4", CELL_TEXT_LEN);
        kstrcpy_n(s->cells[2][3].raw, "=B3*C3", CELL_TEXT_LEN);

        kstrcpy_n(s->cells[3][0].raw, "Sum", CELL_TEXT_LEN);
        kstrcpy_n(s->cells[3][3].raw, "=SUM(D2:D3)", CELL_TEXT_LEN);

        evaluate_all_cells(s);
        return;
    }

    char buf[4096];
    int to_read = (int)f_ent.size;
    if (to_read > (int)sizeof(buf) - 1) to_read = (int)sizeof(buf) - 1;

    int n = fs_read_file(f_ent.cluster, f_ent.size, buf, to_read);
    buf[n] = '\0';

    int cur_r = 0;
    int cur_c = 0;
    int cell_idx = 0;
    char cell_buf[CELL_TEXT_LEN];
    cell_buf[0] = '\0';

    for (int i = 0; i <= n && cur_r < ROWS_COUNT; i++) {
        char ch = buf[i];
        if (ch == ',' || ch == '\n' || ch == '\0') {
            cell_buf[cell_idx] = '\0';
            if (cur_c < COLS_COUNT) {
                kstrcpy_n(s->cells[cur_r][cur_c].raw, cell_buf, CELL_TEXT_LEN);
            }
            cell_idx = 0;
            cell_buf[0] = '\0';

            if (ch == ',') {
                cur_c++;
            } else {
                cur_r++;
                cur_c = 0;
            }
        } else if (cell_idx < CELL_TEXT_LEN - 1 && ch != '\r') {
            cell_buf[cell_idx++] = ch;
        }
    }

    evaluate_all_cells(s);
    kstrcpy_n(s->status_msg, "Loaded /U/SHEET.CSV", sizeof s->status_msg);
    s->dirty = false;
}

/* ---------------- Rendering ---------------- */

static void draw(window_t *w, int cx, int cy) {
    sheet_state_t *s = (sheet_state_t *)w->priv;
    if (!s) return;

    int win_w = w->w;
    int win_h = w->h - TITLE_H;

    gfx_fill_rect(cx, cy, win_w, win_h, COL_WIN);

    /* --- Toolbar Header --- */
    int top_y = cy + 8;
    gfx_text(&font_ub, cx + 16, top_y + 4, "Spreadsheet Lite", COL_INK);

    /* Save & New Buttons */
    int bx = cx + win_w - 180;
    gfx_rrect(bx, top_y, 65, 24, 4, 0x0010B981, 255);
    gfx_text_c(&font_ui, bx + 32, top_y + 4, "Save", 0x00FFFFFF);

    gfx_rrect(bx + 75, top_y, 85, 24, 4, 0x00E2E5EC, 255);
    gfx_text_c(&font_ui, bx + 75 + 42, top_y + 4, "Clear All", COL_INK);

    /* --- Formula Bar --- */
    int f_bar_y = cy + 38;
    int f_bar_h = 26;

    /* Active Cell Box (e.g. "B4") */
    char coord[8];
    coord[0] = (char)('A' + s->sel_col);
    ksnprintf(&coord[1], sizeof(coord) - 1, "%d", s->sel_row + 1);

    gfx_rrect(cx + 16, f_bar_y, 48, f_bar_h, 4, 0x00FFFFFF, 255);
    gfx_rrect_border(cx + 16, f_bar_y, 48, f_bar_h, 4, COL_LINE, 200);
    gfx_text_c(&font_ub, cx + 40, f_bar_y + 5, coord, COL_INK);

    /* Formula input text box */
    int fx = cx + 70;
    int fw = win_w - 86;
    gfx_rrect(fx, f_bar_y, fw, f_bar_h, 4, 0x00FFFFFF, 255);
    gfx_rrect_border(fx, f_bar_y, fw, f_bar_h, 4, s->editing ? 0x0010B981 : COL_LINE, 255);

    const char *disp_raw = s->editing ? s->edit_buf : s->cells[s->sel_row][s->sel_col].raw;
    gfx_text(&font_ui, fx + 10, f_bar_y + 5, disp_raw, COL_INK);

    /* Formula Bar Caret */
    if (s->editing && s->caret_on) {
        int c_x = fx + 10 + s->edit_cursor * 8;
        gfx_line(c_x, f_bar_y + 4, c_x, f_bar_y + f_bar_h - 4, 0x0010B981, 2);
    }

    /* --- Grid Area --- */
    int grid_x = cx + 16;
    int grid_y = cy + 72;
    int gutter_w = 34;
    int col_w = (win_w - 32 - gutter_w) / COLS_COUNT;
    int row_h = 22;
    int visible_rows = (win_h - 100) / row_h;
    if (visible_rows > ROWS_COUNT) visible_rows = ROWS_COUNT;

    /* Top-left corner box */
    gfx_fill_rect(grid_x, grid_y, gutter_w, row_h, 0x00E2E8F0);
    gfx_rrect_border(grid_x, grid_y, gutter_w, row_h, 0, COL_LINE, 200);

    /* Column Headers (A, B, C, D, E, F) */
    char col_lbl[2] = { 0, 0 };
    for (int c = 0; c < COLS_COUNT; c++) {
        int x = grid_x + gutter_w + c * col_w;
        uint32_t h_bg = (c == s->sel_col) ? 0x00D1FAE5 : 0x00F1F5F9;
        gfx_fill_rect(x, grid_y, col_w, row_h, h_bg);
        gfx_rrect_border(x, grid_y, col_w, row_h, 0, COL_LINE, 200);

        col_lbl[0] = (char)('A' + c);
        gfx_text_c(&font_ub, x + col_w / 2, grid_y + 4, col_lbl, COL_INK);
    }

    /* Grid Rows */
    char r_lbl[8];
    char val_str[32];

    for (int r = 0; r < visible_rows; r++) {
        int actual_r = s->scroll_row + r;
        if (actual_r >= ROWS_COUNT) break;

        int y = grid_y + row_h + r * row_h;

        /* Row gutter number */
        uint32_t r_bg = (actual_r == s->sel_row) ? 0x00D1FAE5 : 0x00F8FAFC;
        gfx_fill_rect(grid_x, y, gutter_w, row_h, r_bg);
        gfx_rrect_border(grid_x, y, gutter_w, row_h, 0, COL_LINE, 200);

        ksnprintf(r_lbl, sizeof r_lbl, "%d", actual_r + 1);
        gfx_text_c(&font_sm, grid_x + gutter_w / 2, y + 4, r_lbl, 0x0064748B);

        /* Cells in Row */
        for (int c = 0; c < COLS_COUNT; c++) {
            int x = grid_x + gutter_w + c * col_w;
            bool is_sel = (actual_r == s->sel_row && c == s->sel_col);

            uint32_t c_bg = is_sel ? 0x00F0FDF4 : 0x00FFFFFF;
            gfx_fill_rect(x, y, col_w, row_h, c_bg);
            gfx_rrect_border(x, y, col_w, row_h, 0, is_sel ? 0x0010B981 : 0x00E2E8F0, is_sel ? 255 : 200);

            if (is_sel) {
                /* Double border for active cell */
                gfx_rrect_border(x + 1, y + 1, col_w - 2, row_h - 2, 0, 0x0010B981, 255);
            }

            /* Cell text */
            cell_t *cell = &s->cells[actual_r][c];
            if (cell->is_num) {
                ksnprintf(val_str, sizeof val_str, "%d", cell->evaluated_val);
                /* Right align numbers */
                gfx_text(&font_ui, x + col_w - 8 - (int)kstrlen(val_str) * 7, y + 3, val_str, COL_INK);
            } else if (cell->raw[0]) {
                /* Left align text / unparsed raw */
                gfx_text(&font_ui, x + 6, y + 3, cell->raw, COL_INK);
            }
        }
    }

    /* Footer Status */
    int foot_y = cy + win_h - 18;
    gfx_text(&font_sm, cx + 18, foot_y, s->status_msg[0] ? s->status_msg : "Formulas: =SUM(A1:A5), =AVG, =MAX, =MIN, =A1+B1 | Press Enter to edit", 0x0064748B);
}

/* ---------------- Event Handlers ---------------- */

static void finish_editing(sheet_state_t *s) {
    if (s->editing) {
        kstrcpy_n(s->cells[s->sel_row][s->sel_col].raw, s->edit_buf, CELL_TEXT_LEN);
        s->editing = false;
        s->dirty = true;
        evaluate_all_cells(s);
    }
}

static void sheet_mouse(window_t *w, int lx, int ly, int buttons, int ev) {
    (void)buttons;
    sheet_state_t *s = (sheet_state_t *)w->priv;
    if (!s || ev != 1) return;

    int win_w = w->w;
    int top_y = 8;
    int bx = win_w - 180;

    /* Save button */
    if (lx >= bx && lx <= bx + 65 && ly >= top_y && ly <= top_y + 24) {
        finish_editing(s);
        save_sheet_csv(s);
        return;
    }

    /* Clear All button */
    if (lx >= bx + 75 && lx <= bx + 160 && ly >= top_y && ly <= top_y + 24) {
        finish_editing(s);
        for (int r = 0; r < ROWS_COUNT; r++) {
            for (int c = 0; c < COLS_COUNT; c++) {
                s->cells[r][c].raw[0] = '\0';
                s->cells[r][c].evaluated_val = 0;
                s->cells[r][c].is_num = false;
            }
        }
        kstrcpy_n(s->status_msg, "Grid cleared", sizeof s->status_msg);
        return;
    }

    /* Grid Clicks */
    int grid_x = 16;
    int grid_y = 72;
    int gutter_w = 34;
    int col_w = (win_w - 32 - gutter_w) / COLS_COUNT;
    int row_h = 22;

    if (lx >= grid_x + gutter_w && lx <= grid_x + gutter_w + COLS_COUNT * col_w &&
        ly >= grid_y + row_h && ly <= grid_y + row_h + 16 * row_h) {
        finish_editing(s);

        int c = (lx - (grid_x + gutter_w)) / col_w;
        int r = s->scroll_row + (ly - (grid_y + row_h)) / row_h;

        if (c >= 0 && c < COLS_COUNT && r >= 0 && r < ROWS_COUNT) {
            s->sel_col = c;
            s->sel_row = r;
        }
        return;
    }
}

static void sheet_wheel(window_t *w, int dz) {
    sheet_state_t *s = (sheet_state_t *)w->priv;
    if (!s) return;

    if (dz < 0) {
        if (s->scroll_row + 4 < ROWS_COUNT) s->scroll_row += 2;
    } else {
        if (s->scroll_row > 0) s->scroll_row -= 2;
        if (s->scroll_row < 0) s->scroll_row = 0;
    }
}

static void sheet_key(window_t *w, int ch) {
    sheet_state_t *s = (sheet_state_t *)w->priv;
    if (!s) return;

    if (s->editing) {
        if (ch == 10 || ch == 13) {
            /* Enter: finish editing and move down */
            finish_editing(s);
            if (s->sel_row < ROWS_COUNT - 1) s->sel_row++;
        } else if (ch == 27) {
            /* Esc: cancel editing */
            s->editing = false;
        } else if (ch == 8) {
            /* Backspace */
            if (s->edit_cursor > 0) {
                int len = (int)kstrlen(s->edit_buf);
                for (int i = s->edit_cursor - 1; i < len; i++) {
                    s->edit_buf[i] = s->edit_buf[i + 1];
                }
                s->edit_cursor--;
            }
        } else if (ch >= 32 && ch <= 126) {
            /* Printable char */
            int len = (int)kstrlen(s->edit_buf);
            if (len < CELL_TEXT_LEN - 2) {
                for (int i = len; i >= s->edit_cursor; i--) {
                    s->edit_buf[i + 1] = s->edit_buf[i];
                }
                s->edit_buf[s->edit_cursor] = (char)ch;
                s->edit_cursor++;
            }
        }
        return;
    }

    /* Navigation Mode */
    if (ch == KEY_UP) {
        if (s->sel_row > 0) s->sel_row--;
        if (s->sel_row < s->scroll_row) s->scroll_row = s->sel_row;
    } else if (ch == KEY_DOWN) {
        if (s->sel_row < ROWS_COUNT - 1) s->sel_row++;
        if (s->sel_row >= s->scroll_row + 15) s->scroll_row = s->sel_row - 14;
    } else if (ch == KEY_LEFT) {
        if (s->sel_col > 0) s->sel_col--;
    } else if (ch == KEY_RIGHT) {
        if (s->sel_col < COLS_COUNT - 1) s->sel_col++;
    } else if (ch == 9) {
        /* Tab: move right */
        if (s->sel_col < COLS_COUNT - 1) s->sel_col++;
        else if (s->sel_row < ROWS_COUNT - 1) { s->sel_col = 0; s->sel_row++; }
    } else if (ch == 10 || ch == 13) {
        /* Enter: start editing or move down */
        s->editing = true;
        kstrcpy_n(s->edit_buf, s->cells[s->sel_row][s->sel_col].raw, CELL_TEXT_LEN);
        s->edit_cursor = (int)kstrlen(s->edit_buf);
    } else if (ch == KEY_DEL || ch == 127) {
        /* Clear cell */
        s->cells[s->sel_row][s->sel_col].raw[0] = '\0';
        s->cells[s->sel_row][s->sel_col].evaluated_val = 0;
        s->cells[s->sel_row][s->sel_col].is_num = false;
        evaluate_all_cells(s);
    } else if (ch >= 32 && ch <= 126) {
        /* Start typing immediately */
        s->editing = true;
        s->edit_buf[0] = (char)ch;
        s->edit_buf[1] = '\0';
        s->edit_cursor = 1;
    }
}

static bool poll(window_t *w) {
    sheet_state_t *s = (sheet_state_t *)w->priv;
    if (!s) return false;

    if (s->editing && ticks - s->last_blink >= 50) {
        s->caret_on = !s->caret_on;
        s->last_blink = ticks;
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

window_t *app_sheet(int x, int y) {
    window_t *w = kzalloc(sizeof(window_t));
    if (!w) return NULL;

    sheet_state_t *s = kzalloc(sizeof(sheet_state_t));
    if (!s) {
        kfree(w);
        return NULL;
    }

    w->x = x;
    w->y = y;
    w->w = 720;
    w->h = 460;
    kstrcpy_n(w->title, "Spreadsheet", sizeof w->title);

    w->draw = draw;
    w->mouse = sheet_mouse;
    w->wheel = sheet_wheel;
    w->key = sheet_key;
    w->poll = poll;
    w->destroy = destroy;
    w->animate = true;
    w->priv = s;

    s->sel_col = 0;
    s->sel_row = 0;
    s->scroll_row = 0;
    s->caret_on = true;

    load_sheet_csv(s);

    return w;
}
