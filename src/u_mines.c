#include "kernel.h"

#define GRID_SIZE 9
#define MINE_COUNT 10
#define CELL_SIZE 30

typedef struct {
    bool is_mine;
    bool is_revealed;
    bool is_flagged;
    int  adjacent;
} cell_t;

typedef struct {
    cell_t   grid[GRID_SIZE][GRID_SIZE];
    bool     first_click;
    bool     game_over;
    bool     won;
    bool     mouse_down;

    int      flags_placed;
    uint64_t start_tick;
    int      elapsed_sec;
    uint32_t rng_seed;
} mines_t;

static uint32_t rand_next(mines_t *g) {
    g->rng_seed = g->rng_seed * 1103515245u + 12345u;
    return (g->rng_seed >> 16) & 0x7FFFu;
}

static void mines_reset(mines_t *g) {
    g->first_click = true;
    g->game_over = false;
    g->won = false;
    g->mouse_down = false;
    g->flags_placed = 0;
    g->elapsed_sec = 0;
    g->start_tick = 0;

    for (int r = 0; r < GRID_SIZE; r++) {
        for (int c = 0; c < GRID_SIZE; c++) {
            g->grid[r][c].is_mine = false;
            g->grid[r][c].is_revealed = false;
            g->grid[r][c].is_flagged = false;
            g->grid[r][c].adjacent = 0;
        }
    }
}

static void place_mines_safe(mines_t *g, int safe_r, int safe_c) {
    int placed = 0;
    while (placed < MINE_COUNT) {
        int r = (int)(rand_next(g) % GRID_SIZE);
        int c = (int)(rand_next(g) % GRID_SIZE);

        /* Never place on or adjacent to first click */
        int dr = r - safe_r;
        int dc = c - safe_c;
        if (dr >= -1 && dr <= 1 && dc >= -1 && dc <= 1) continue;
        if (g->grid[r][c].is_mine) continue;

        g->grid[r][c].is_mine = true;
        placed++;
    }

    /* Compute adjacent numbers */
    for (int r = 0; r < GRID_SIZE; r++) {
        for (int c = 0; c < GRID_SIZE; c++) {
            if (g->grid[r][c].is_mine) continue;
            int count = 0;
            for (int dr = -1; dr <= 1; dr++) {
                for (int dc = -1; dc <= 1; dc++) {
                    int nr = r + dr, nc = c + dc;
                    if (nr >= 0 && nr < GRID_SIZE && nc >= 0 && nc < GRID_SIZE) {
                        if (g->grid[nr][nc].is_mine) count++;
                    }
                }
            }
            g->grid[r][c].adjacent = count;
        }
    }
}

static void check_win(mines_t *g) {
    int non_mines = GRID_SIZE * GRID_SIZE - MINE_COUNT;
    int revealed = 0;
    for (int r = 0; r < GRID_SIZE; r++) {
        for (int c = 0; c < GRID_SIZE; c++) {
            if (g->grid[r][c].is_revealed && !g->grid[r][c].is_mine) {
                revealed++;
            }
        }
    }

    if (revealed == non_mines) {
        g->won = true;
        g->game_over = true;
        beep(960, 150);
        notify("Minesweeper", "You cleared the minefield!");
    }
}

static void reveal_cell(mines_t *g, int start_r, int start_c) {
    if (start_r < 0 || start_r >= GRID_SIZE || start_c < 0 || start_c >= GRID_SIZE) return;
    if (g->grid[start_r][start_c].is_revealed || g->grid[start_r][start_c].is_flagged) return;

    if (g->first_click) {
        g->first_click = false;
        g->start_tick = ticks;
        place_mines_safe(g, start_r, start_c);
    }

    if (g->grid[start_r][start_c].is_mine) {
        /* Bomb exploded */
        g->grid[start_r][start_c].is_revealed = true;
        g->game_over = true;
        beep(200, 300);

        /* Reveal all other mines */
        for (int r = 0; r < GRID_SIZE; r++) {
            for (int c = 0; c < GRID_SIZE; c++) {
                if (g->grid[r][c].is_mine) {
                    g->grid[r][c].is_revealed = true;
                }
            }
        }
        return;
    }

    /* Queue-based BFS Flood Fill */
    int qr[GRID_SIZE * GRID_SIZE];
    int qc[GRID_SIZE * GRID_SIZE];
    int head = 0, tail = 0;

    g->grid[start_r][start_c].is_revealed = true;
    qr[tail] = start_r; qc[tail] = start_c; tail++;

    while (head < tail) {
        int cr = qr[head];
        int cc = qc[head];
        head++;

        if (g->grid[cr][cc].adjacent == 0) {
            for (int dr = -1; dr <= 1; dr++) {
                for (int dc = -1; dc <= 1; dc++) {
                    if (dr == 0 && dc == 0) continue;
                    int nr = cr + dr;
                    int nc = cc + dc;
                    if (nr >= 0 && nr < GRID_SIZE && nc >= 0 && nc < GRID_SIZE) {
                        if (!g->grid[nr][nc].is_revealed && !g->grid[nr][nc].is_flagged && !g->grid[nr][nc].is_mine) {
                            g->grid[nr][nc].is_revealed = true;
                            if (tail < GRID_SIZE * GRID_SIZE) {
                                qr[tail] = nr; qc[tail] = nc; tail++;
                            }
                        }
                    }
                }
            }
        }
    }

    beep(600, 15);
    check_win(g);
}

static void toggle_flag(mines_t *g, int r, int c) {
    if (r < 0 || r >= GRID_SIZE || c < 0 || c >= GRID_SIZE) return;
    if (g->grid[r][c].is_revealed || g->game_over) return;

    if (g->grid[r][c].is_flagged) {
        g->grid[r][c].is_flagged = false;
        g->flags_placed--;
    } else {
        g->grid[r][c].is_flagged = true;
        g->flags_placed++;
    }
    beep(750, 20);
}

static uint32_t num_color(int n) {
    switch (n) {
    case 1: return 0x000A84FF; /* Blue */
    case 2: return 0x0034C759; /* Green */
    case 3: return 0x00FF453A; /* Red */
    case 4: return 0x005E5CE6; /* Navy / Indigo */
    case 5: return 0x008E1A1A; /* Maroon */
    case 6: return 0x0064D2FF; /* Cyan */
    case 7: return 0x001D1D1F; /* Ink */
    default: return 0x008E8E93; /* Slate */
    }
}

static void mines_draw(window_t *w, int cx, int cy) {
    mines_t *g = w->priv;

    if (!g->first_click && !g->game_over) {
        g->elapsed_sec = (int)((ticks - g->start_tick) / 100);
        if (g->elapsed_sec > 999) g->elapsed_sec = 999;
    }

    /* Window Background */
    gfx_fill_rect(cx, cy, w->w, w->h - TITLE_H, COL_WIN);

    /* 1. Header Bar */
    int top_y = cy + 10;
    int top_h = 42;
    int top_w = w->w - 28;
    int top_x = cx + 14;

    gfx_rrect_v(top_x, top_y, top_w, top_h, 8, 0x001E293B, 0x000F172A, 255);
    gfx_rrect_border(top_x, top_y, top_w, top_h, 8, COL_LINE, 120);

    /* Flags Left Counter (Digital style) */
    char buf[16];
    int rem = MINE_COUNT - g->flags_placed;
    if (rem < 0) rem = 0;
    ksnprintf(buf, sizeof buf, "%03d", rem);
    gfx_text(&font_ub, top_x + 12, top_y + 11, buf, COL_RED);

    /* Smiley Face Button in Center */
    int sm_sz = 30;
    int sm_x = top_x + top_w / 2 - sm_sz / 2;
    int sm_y = top_y + 6;
    gfx_circle(sm_x + sm_sz / 2, sm_y + sm_sz / 2, sm_sz / 2, 0x00FBBF24, 255);
    gfx_circle(sm_x + sm_sz / 2, sm_y + sm_sz / 2, sm_sz / 2 - 1, 0x00F59E0B, 255);

    if (g->game_over && !g->won) {
        /* Dead face: X eyes, frown */
        gfx_text_c(&font_sm, sm_x + sm_sz / 2, sm_y + 6, "X X", 0x001E293B);
        gfx_text_c(&font_sm, sm_x + sm_sz / 2, sm_y + 16, "(", 0x001E293B);
    } else if (g->won) {
        /* Cool sunglasses face */
        gfx_text_c(&font_sm, sm_x + sm_sz / 2, sm_y + 6, "B)", 0x001E293B);
    } else if (g->mouse_down) {
        /* Surprised face :o */
        gfx_text_c(&font_sm, sm_x + sm_sz / 2, sm_y + 6, ":o", 0x001E293B);
    } else {
        /* Normal smile :) */
        gfx_circle(sm_x + 10, sm_y + 11, 2, 0x001E293B, 255);
        gfx_circle(sm_x + 20, sm_y + 11, 2, 0x001E293B, 255);
        gfx_line(sm_x + 10, sm_y + 20, sm_x + 20, sm_y + 20, 0x001E293B, 2);
    }

    /* Timer Counter (Digital style) */
    ksnprintf(buf, sizeof buf, "%03d", g->elapsed_sec);
    int tw = gfx_text_w(&font_ub, buf);
    gfx_text(&font_ub, top_x + top_w - 12 - tw, top_y + 11, buf, COL_RED);

    /* 2. Minefield Grid */
    int grid_x = cx + (w->w - GRID_SIZE * CELL_SIZE) / 2;
    int grid_y = top_y + top_h + 12;

    gfx_rrect(grid_x - 3, grid_y - 3, GRID_SIZE * CELL_SIZE + 6, GRID_SIZE * CELL_SIZE + 6, 4, 0x0094A3B8, 255);

    for (int r = 0; r < GRID_SIZE; r++) {
        for (int c = 0; c < GRID_SIZE; c++) {
            int tx = grid_x + c * CELL_SIZE;
            int ty = grid_y + r * CELL_SIZE;
            cell_t *cell = &g->grid[r][c];

            if (cell->is_revealed) {
                if (cell->is_mine) {
                    gfx_fill_rect(tx, ty, CELL_SIZE, CELL_SIZE, 0x00FEE2E2);
                    gfx_rect_outline(tx, ty, CELL_SIZE, CELL_SIZE, 0x00EF4444);

                    /* Mine symbol */
                    gfx_circle(tx + CELL_SIZE / 2, ty + CELL_SIZE / 2, 7, 0x000F172A, 255);
                    gfx_line(tx + 5, ty + CELL_SIZE / 2, tx + CELL_SIZE - 5, ty + CELL_SIZE / 2, 0x000F172A, 2);
                    gfx_line(tx + CELL_SIZE / 2, ty + 5, tx + CELL_SIZE / 2, ty + CELL_SIZE - 5, 0x000F172A, 2);
                    gfx_circle(tx + CELL_SIZE / 2 - 2, ty + CELL_SIZE / 2 - 2, 2, 0x00FFFFFF, 255);
                } else {
                    gfx_fill_rect(tx, ty, CELL_SIZE, CELL_SIZE, 0x00F1F5F9);
                    gfx_rect_outline(tx, ty, CELL_SIZE, CELL_SIZE, 0x00CBD5E1);

                    if (cell->adjacent > 0) {
                        char numstr[4];
                        ksnprintf(numstr, sizeof numstr, "%d", cell->adjacent);
                        gfx_text_c(&font_ub, tx + CELL_SIZE / 2, ty + 6, numstr, num_color(cell->adjacent));
                    }
                }
            } else {
                /* Unrevealed 3D beveled tile */
                gfx_fill_rect(tx, ty, CELL_SIZE, CELL_SIZE, 0x00E2E8F0);
                gfx_line(tx, ty, tx + CELL_SIZE - 1, ty, 0x00FFFFFF, 2);
                gfx_line(tx, ty, tx, ty + CELL_SIZE - 1, 0x00FFFFFF, 2);
                gfx_line(tx, ty + CELL_SIZE - 1, tx + CELL_SIZE - 1, ty + CELL_SIZE - 1, 0x0094A3B8, 2);
                gfx_line(tx + CELL_SIZE - 1, ty, tx + CELL_SIZE - 1, ty + CELL_SIZE - 1, 0x0094A3B8, 2);

                if (cell->is_flagged) {
                    /* Red Flag */
                    int fx = tx + 8;
                    int fy = ty + 6;
                    gfx_line(fx + 3, fy + 2, fx + 3, fy + 18, 0x000F172A, 2);
                    gfx_fill_rect(fx + 3, fy + 2, 10, 8, COL_RED);
                    gfx_line(fx, fy + 18, fx + 8, fy + 18, 0x000F172A, 2);
                }
            }
        }
    }
}

static void mines_mouse(window_t *w, int lx, int ly, int buttons, int ev) {
    mines_t *g = w->priv;

    if (ev == 1) g->mouse_down = true;
    else if (ev == 2) g->mouse_down = false;

    if (ev != 1) return;

    /* Check Smiley Reset Button */
    int top_y = 10;
    int top_h = 42;
    int top_w = w->w - 28;
    int top_x = 14;
    int sm_sz = 30;
    int sm_x = top_x + top_w / 2 - sm_sz / 2;
    int sm_y = top_y + 6;

    if (lx >= sm_x && lx <= sm_x + sm_sz && ly >= sm_y && ly <= sm_y + sm_sz) {
        mines_reset(g);
        beep(700, 20);
        return;
    }

    if (g->game_over) return;

    /* Check Minefield Grid */
    int grid_x = (w->w - GRID_SIZE * CELL_SIZE) / 2;
    int grid_y = top_y + top_h + 12;

    int c = (lx - grid_x) / CELL_SIZE;
    int r = (ly - grid_y) / CELL_SIZE;

    if (r >= 0 && r < GRID_SIZE && c >= 0 && c < GRID_SIZE) {
        /* Right click or Ctrl+Click toggles flag */
        if ((buttons & 2) || kbd_ctrl_down() || kbd_shift_down()) {
            toggle_flag(g, r, c);
        } else if (buttons & 1) {
            reveal_cell(g, r, c);
        }
    }
}

static void mines_key(window_t *w, int ch) {
    mines_t *g = w->priv;
    if (ch == 'r' || ch == 'R' || ch == ' ' || ch == 10 || ch == '\n') {
        mines_reset(g);
        beep(700, 20);
    }
}

window_t *app_mines(int x, int y) {
    window_t *w = kzalloc(sizeof *w);
    mines_t  *g = kzalloc(sizeof *g);
    if (!w || !g) {
        kfree(w);
        kfree(g);
        return NULL;
    }

    w->x = x;
    w->y = y;
    w->w = GRID_SIZE * CELL_SIZE + 28;      /* 298 */
    w->h = GRID_SIZE * CELL_SIZE + 42 + 24 + TITLE_H; /* 366 */
    kstrcpy_n(w->title, "Minesweeper", sizeof w->title);

    w->draw = mines_draw;
    w->mouse = mines_mouse;
    w->key = mines_key;
    w->animate = true;
    w->priv = g;

    g->rng_seed = (uint32_t)(ticks ^ 0xDEADBEEFu);
    mines_reset(g);

    return w;
}

