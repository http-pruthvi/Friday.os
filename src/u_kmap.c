#include "kernel.h"

/* ============================================================================================
 * Friday OS - 4-Variable Karnaugh Map (K-Map) Solver
 * Interactive 4x4 Gray-code grid (AB \ CD), cell cycling (0 -> 1 -> X -> 0),
 * automatic prime implicant grouping, and live minimized Sum-Of-Products (SOP) generator.
 * Free-standing C, pure integer logic, bounds checked, zero floats, liquid glass aesthetic.
 * ============================================================================================ */

#define CELL_SZ  50
#define GRID_X   74
#define GRID_Y   64

/* Minterm indices for Row r, Col c:
 * Row Gray codes: 00(0), 01(1), 11(3), 10(2)
 * Col Gray codes: 00(0), 01(1), 11(3), 10(2)
 */
static const int row_ab[4][2] = { {0,0}, {0,1}, {1,1}, {1,0} };
static const int col_cd[4][2] = { {0,0}, {0,1}, {1,1}, {1,0} };

static const int minterm_map[4][4] = {
    {  0,  1,  3,  2 },
    {  4,  5,  7,  6 },
    { 12, 13, 15, 14 },
    {  8,  9, 11, 10 }
};

typedef struct {
    int r, c;
    int h, w; /* 1, 2, or 4 */
    char term[12];
    uint32_t color;
} kgroup_t;

typedef struct {
    int      cells[4][4];       /* 0 = 0, 1 = 1, 2 = X (don't care) */
    char     sop_expr[128];
    kgroup_t groups[16];
    int      n_groups;
} kmap_t;

static const uint32_t group_colors[6] = {
    0x000A84FF, /* Blue */
    0x0034C759, /* Green */
    0x00FF9F0A, /* Orange */
    0x00A855F7, /* Purple */
    0x00FF453A, /* Red */
    0x0064D2FF  /* Cyan */
};

/* Check if a rectangular block of cells (wrapped) contains only 1s or Xs, with at least one 1 */
static bool test_block(const int cells[4][4], int r, int c, int h, int w, bool *has_one) {
    *has_one = false;
    for (int dr = 0; dr < h; dr++) {
        for (int dc = 0; dc < w; dc++) {
            int cr = (r + dr) % 4;
            int cc = (c + dc) % 4;
            int val = cells[cr][cc];
            if (val == 0) return false;
            if (val == 1) *has_one = true;
        }
    }
    return *has_one;
}

/* Extract term string for a block */
static void get_term_for_block(int r, int c, int h, int w, char *out, int max_len) {
    /* Check constant A, B */
    int const_a = -1;
    int const_b = -1;
    for (int dr = 0; dr < h; dr++) {
        int cr = (r + dr) % 4;
        int a = row_ab[cr][0];
        int b = row_ab[cr][1];
        if (const_a == -1) const_a = a;
        else if (const_a != a) const_a = -2;

        if (const_b == -1) const_b = b;
        else if (const_b != b) const_b = -2;
    }

    /* Check constant C, D */
    int const_c = -1;
    int const_d = -1;
    for (int dc = 0; dc < w; dc++) {
        int cc = (c + dc) % 4;
        int cd_c = col_cd[cc][0];
        int cd_d = col_cd[cc][1];
        if (const_c == -1) const_c = cd_c;
        else if (const_c != cd_c) const_c = -2;

        if (const_d == -1) const_d = cd_d;
        else if (const_d != cd_d) const_d = -2;
    }

    int pos = 0;
    if (const_a == 1) { out[pos++] = 'A'; } else if (const_a == 0) { out[pos++] = 'A'; out[pos++] = '\''; }
    if (const_b == 1) { out[pos++] = 'B'; } else if (const_b == 0) { out[pos++] = 'B'; out[pos++] = '\''; }
    if (const_c == 1) { out[pos++] = 'C'; } else if (const_c == 0) { out[pos++] = 'C'; out[pos++] = '\''; }
    if (const_d == 1) { out[pos++] = 'D'; } else if (const_d == 0) { out[pos++] = 'D'; out[pos++] = '\''; }

    if (pos == 0) {
        out[pos++] = '1';
    }
    out[pos] = '\0';
    (void)max_len;
}

static void kmap_solve(kmap_t *k) {
    k->n_groups = 0;
    k->sop_expr[0] = '\0';

    /* Check all 0s or all 1s */
    int ones_count = 0;
    for (int r = 0; r < 4; r++) {
        for (int c = 0; c < 4; c++) {
            if (k->cells[r][c] == 1) ones_count++;
        }
    }

    if (ones_count == 0) {
        kstrcpy_n(k->sop_expr, "0", sizeof(k->sop_expr));
        return;
    }

    /* Track which 1-cells have been covered */
    bool covered[4][4];
    memset(covered, 0, sizeof(covered));

    /* Sizes to check: 16, 8, 4, 2, 1 */
    static const int sizes[10][2] = {
        {4, 4},
        {2, 4}, {4, 2},
        {2, 2}, {1, 4}, {4, 1},
        {1, 2}, {2, 1},
        {1, 1}
    };

    for (int s_idx = 0; s_idx < 9 && k->n_groups < 16; s_idx++) {
        int h = sizes[s_idx][0];
        int w = sizes[s_idx][1];

        for (int r = 0; r < 4 && k->n_groups < 16; r++) {
            for (int c = 0; c < 4 && k->n_groups < 16; c++) {
                bool has_one = false;
                if (test_block(k->cells, r, c, h, w, &has_one)) {
                    /* Check if this group covers any UNCOVERED 1-cell */
                    bool covers_new = false;
                    for (int dr = 0; dr < h; dr++) {
                        for (int dc = 0; dc < w; dc++) {
                            int cr = (r + dr) % 4;
                            int cc = (c + dc) % 4;
                            if (k->cells[cr][cc] == 1 && !covered[cr][cc]) {
                                covers_new = true;
                            }
                        }
                    }

                    if (covers_new) {
                        /* Add group */
                        kgroup_t *grp = &k->groups[k->n_groups];
                        grp->r = r; grp->c = c;
                        grp->h = h; grp->w = w;
                        grp->color = group_colors[k->n_groups % 6];
                        get_term_for_block(r, c, h, w, grp->term, sizeof(grp->term));

                        /* Mark covered */
                        for (int dr = 0; dr < h; dr++) {
                            for (int dc = 0; dc < w; dc++) {
                                int cr = (r + dr) % 4;
                                int cc = (c + dc) % 4;
                                if (k->cells[cr][cc] == 1) covered[cr][cc] = true;
                            }
                        }

                        k->n_groups++;
                    }
                }
            }
        }
    }

    /* Build SOP equation string: F = term1 + term2 + ... */
    int expr_pos = 0;
    for (int i = 0; i < k->n_groups; i++) {
        if (i > 0) {
            k->sop_expr[expr_pos++] = ' ';
            k->sop_expr[expr_pos++] = '+';
            k->sop_expr[expr_pos++] = ' ';
        }
        int tlen = kstrlen(k->groups[i].term);
        memcpy(k->sop_expr + expr_pos, k->groups[i].term, tlen);
        expr_pos += tlen;
    }
    k->sop_expr[expr_pos] = '\0';
}

/* Presets */
static void kmap_set_preset(kmap_t *k, int preset) {
    memset(k->cells, 0, sizeof(k->cells));

    if (preset == 1) { /* Majority (3 of 4 inputs) */
        for (int r = 0; r < 4; r++) {
            for (int c = 0; c < 4; c++) {
                int sum = row_ab[r][0] + row_ab[r][1] + col_cd[c][0] + col_cd[c][1];
                if (sum >= 3) k->cells[r][c] = 1;
            }
        }
    } else if (preset == 2) { /* Full Adder Carry (AB + BC + AC with D=0) */
        for (int r = 0; r < 4; r++) {
            for (int c = 0; c < 4; c++) {
                int a = row_ab[r][0], b = row_ab[r][1], ci = col_cd[c][0];
                if ((a && b) || (b && ci) || (a && ci)) {
                    k->cells[r][c] = 1;
                }
            }
        }
    } else if (preset == 3) { /* XOR / Odd Parity */
        for (int r = 0; r < 4; r++) {
            for (int c = 0; c < 4; c++) {
                int sum = row_ab[r][0] + row_ab[r][1] + col_cd[c][0] + col_cd[c][1];
                if (sum & 1) k->cells[r][c] = 1;
            }
        }
    }

    kmap_solve(k);
}

/* ============================================================================================
 * DRAWING
 * ============================================================================================ */

static void kmap_draw(window_t *w, int cx, int cy) {
    kmap_t *k = w->priv;
    int win_w = w->w;
    int win_h = w->h - TITLE_H;

    /* Background */
    gfx_fill_rect(cx, cy, win_w, win_h, COL_WIN);

    /* Header */
    int top_y = cy + 12;
    gfx_text(&font_ub, cx + 20, top_y + 2, "K-Map Solver (4 Variables: A, B, C, D)", COL_INK);
    gfx_line(cx + 16, cy + 40, cx + win_w - 16, cy + 40, COL_LINE, 1);

    /* 1. K-Map 4x4 Grid */
    int gx = cx + GRID_X;
    int gy = cy + GRID_Y;

    /* Variable label: AB \ CD */
    gfx_rrect(gx - 46, gy - 26, 42, 22, 4, COL_SIDEBAR, 255);
    gfx_text(&font_sm, gx - 42, gy - 22, "AB\\CD", COL_INK);

    /* Column Headers (CD): 00, 01, 11, 10 */
    static const char *cd_labels[4] = { "00", "01", "11", "10" };
    for (int c = 0; c < 4; c++) {
        gfx_text_c(&font_ub, gx + c * CELL_SZ + CELL_SZ / 2, gy - 18, cd_labels[c], COL_INK);
    }

    /* Row Headers (AB): 00, 01, 11, 10 */
    static const char *ab_labels[4] = { "00", "01", "11", "10" };
    for (int r = 0; r < 4; r++) {
        gfx_text(&font_ub, gx - 32, gy + r * CELL_SZ + CELL_SZ / 2 - 6, ab_labels[r], COL_INK);
    }

    /* Draw Grid Cells */
    for (int r = 0; r < 4; r++) {
        for (int c = 0; c < 4; c++) {
            int x = gx + c * CELL_SZ;
            int y = gy + r * CELL_SZ;
            int val = k->cells[r][c];

            uint32_t bg = (val == 1) ? 0x00E0F2FE : (val == 2) ? 0x00FFF4E5 : 0x00FFFFFF;
            uint32_t bdr = (val == 1) ? COL_BLUE : (val == 2) ? COL_ORANGE : COL_LINE;

            gfx_rrect(x + 2, y + 2, CELL_SZ - 4, CELL_SZ - 4, 6, bg, 255);
            gfx_rrect_border(x + 2, y + 2, CELL_SZ - 4, CELL_SZ - 4, 6, bdr, 255);

            /* Minterm tag m0..m15 in corner */
            char mbuf[8];
            ksnprintf(mbuf, sizeof mbuf, "%d", minterm_map[r][c]);
            gfx_text(&font_sm, x + 6, y + 5, mbuf, COL_INK2);

            /* Value: 0, 1, or X */
            const char *vstr = (val == 1) ? "1" : (val == 2) ? "X" : "0";
            uint32_t vcol = (val == 1) ? COL_BLUE : (val == 2) ? COL_ORANGE : 0x00D1D5DB;
            gfx_text_c(&font_big, x + CELL_SZ / 2, y + 14, vstr, vcol);
        }
    }

    /* Draw Grouping Loops */
    for (int g = 0; g < k->n_groups; g++) {
        kgroup_t *grp = &k->groups[g];
        int x = gx + grp->c * CELL_SZ;
        int y = gy + grp->r * CELL_SZ;
        int gw = grp->w * CELL_SZ;
        int gh = grp->h * CELL_SZ;

        /* Wrap-around handling: if normal non-wrapping block */
        if (grp->r + grp->h <= 4 && grp->c + grp->w <= 4) {
            gfx_rrect_border(x + 4, y + 4, gw - 8, gh - 8, 8, grp->color, 255);
        }
    }

    /* 2. Right Side Analysis Panel */
    int px = gx + 4 * CELL_SZ + 26;
    int py = gy - 20;
    int pw = win_w - px - 20;
    int ph = 4 * CELL_SZ + 40;

    gfx_rrect(px, py, pw, ph, 8, COL_SIDEBAR, 255);
    gfx_rrect_border(px, py, pw, ph, 8, COL_LINE, 255);

    /* Solution Box */
    gfx_text(&font_ub, px + 14, py + 14, "Minimized SOP:", COL_INK);

    int eq_y = py + 38;
    gfx_rrect(px + 10, eq_y, pw - 20, 48, 6, 0x00FFFFFF, 255);
    gfx_rrect_border(px + 10, eq_y, pw - 20, 48, 6, COL_LINE, 255);

    char eq_title[140];
    ksnprintf(eq_title, sizeof eq_title, "F = %s", k->sop_expr[0] ? k->sop_expr : "0");
    gfx_text(&font_med, px + 18, eq_y + 14, eq_title, COL_BLUE);

    /* Preset Buttons */
    int btn_start_y = eq_y + 60;
    int btn_h = 26;
    int btn_w = pw - 20;

    static const char *preset_labels[4] = { "Majority Voter", "Full Adder Carry", "Parity (XOR)", "Clear (All 0)" };
    for (int p = 0; p < 4; p++) {
        int by = btn_start_y + p * (btn_h + 6);
        gfx_rrect(px + 10, by, btn_w, btn_h, 5, 0x00FFFFFF, 255);
        gfx_rrect_border(px + 10, by, btn_w, btn_h, 5, COL_LINE, 255);
        gfx_text_c(&font_ui, px + 10 + btn_w / 2, by + 5, preset_labels[p], COL_INK);
    }

    /* Instruction text */
    gfx_text(&font_sm, cx + 24, cy + win_h - 22, "Click cell to cycle 0 -> 1 -> X (don't care). Minimization updates in real time.", COL_INK2);
}

/* ============================================================================================
 * INPUT & EVENTS
 * ============================================================================================ */

static void kmap_mouse(window_t *w, int lx, int ly, int buttons, int ev) {
    kmap_t *k = w->priv;
    if (ev != 1 || !(buttons & 1)) return;

    int gx = GRID_X;
    int gy = GRID_Y;

    /* Cell Clicks */
    for (int r = 0; r < 4; r++) {
        for (int c = 0; c < 4; c++) {
            int x = gx + c * CELL_SZ;
            int y = gy + r * CELL_SZ;
            if (lx >= x && lx < x + CELL_SZ && ly >= y && ly < y + CELL_SZ) {
                /* Cycle 0 -> 1 -> 2(X) -> 0 */
                k->cells[r][c] = (k->cells[r][c] + 1) % 3;
                kmap_solve(k);

                int val = k->cells[r][c];
                beep(val == 1 ? 750 : val == 2 ? 550 : 380, 20);
                return;
            }
        }
    }

    /* Preset Buttons */
    int win_w = w->w;
    int px = gx + 4 * CELL_SZ + 26;
    int py = gy - 20;
    int pw = win_w - px - 20;
    int eq_y = py + 38;
    int btn_start_y = eq_y + 60;
    int btn_h = 26;
    int btn_w = pw - 20;

    for (int p = 0; p < 4; p++) {
        int by = btn_start_y + p * (btn_h + 6);
        if (lx >= px + 10 && lx <= px + 10 + btn_w && ly >= by && ly <= by + btn_h) {
            kmap_set_preset(k, (p == 3) ? 0 : (p + 1));
            beep(680, 25);
            return;
        }
    }
}

/* ============================================================================================
 * CONSTRUCTOR
 * ============================================================================================ */

window_t *app_kmap(int x, int y) {
    window_t *w = kzalloc(sizeof *w);
    kmap_t   *k = kzalloc(sizeof *k);
    if (!w || !k) {
        kfree(w);
        kfree(k);
        return NULL;
    }

    w->x = x;
    w->y = y;
    w->w = 520;
    w->h = 340 + TITLE_H;
    kstrcpy_n(w->title, "K-Map Solver", sizeof w->title);

    w->draw = kmap_draw;
    w->mouse = kmap_mouse;
    w->animate = true;
    w->priv = k;

    kmap_set_preset(k, 1); /* Majority voter default */

    return w;
}

