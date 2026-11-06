#include "kernel.h"

#define BOARD_W  10
#define BOARD_H  20
#define CELL_SZ  18

typedef struct {
    int8_t x, y;
} pt_t;

static const pt_t PIECES[7][4][4] = {
    /* 0: I */
    {
        { {-1, 0}, {0, 0}, {1, 0}, {2, 0} },
        { {1, -1}, {1, 0}, {1, 1}, {1, 2} },
        { {-1, 1}, {0, 1}, {1, 1}, {2, 1} },
        { {0, -1}, {0, 0}, {0, 1}, {0, 2} }
    },
    /* 1: O */
    {
        { {0, 0}, {1, 0}, {0, 1}, {1, 1} },
        { {0, 0}, {1, 0}, {0, 1}, {1, 1} },
        { {0, 0}, {1, 0}, {0, 1}, {1, 1} },
        { {0, 0}, {1, 0}, {0, 1}, {1, 1} }
    },
    /* 2: T */
    {
        { {-1, 0}, {0, 0}, {1, 0}, {0, -1} },
        { {0, -1}, {0, 0}, {0, 1}, {1, 0} },
        { {-1, 0}, {0, 0}, {1, 0}, {0, 1} },
        { {0, -1}, {0, 0}, {0, 1}, {-1, 0} }
    },
    /* 3: S */
    {
        { {0, 0}, {1, 0}, {-1, 1}, {0, 1} },
        { {0, -1}, {0, 0}, {1, 0}, {1, 1} },
        { {0, 0}, {1, 0}, {-1, 1}, {0, 1} },
        { {0, -1}, {0, 0}, {1, 0}, {1, 1} }
    },
    /* 4: Z */
    {
        { {-1, 0}, {0, 0}, {0, 1}, {1, 1} },
        { {1, -1}, {0, 0}, {1, 0}, {0, 1} },
        { {-1, 0}, {0, 0}, {0, 1}, {1, 1} },
        { {1, -1}, {0, 0}, {1, 0}, {0, 1} }
    },
    /* 5: J */
    {
        { {-1, -1}, {-1, 0}, {0, 0}, {1, 0} },
        { {0, -1}, {1, -1}, {0, 0}, {0, 1} },
        { {-1, 0}, {0, 0}, {1, 0}, {1, 1} },
        { {0, -1}, {0, 0}, {-1, 1}, {0, 1} }
    },
    /* 6: L */
    {
        { {1, -1}, {-1, 0}, {0, 0}, {1, 0} },
        { {0, -1}, {0, 0}, {0, 1}, {1, 1} },
        { {-1, 0}, {0, 0}, {1, 0}, {-1, 1} },
        { {-1, -1}, {0, -1}, {0, 0}, {0, 1} }
    }
};

static const uint32_t PIECE_COLORS[8] = {
    0x00000000,
    COL_CYAN,   /* I */
    0x00FFD60A, /* O */
    COL_PURPLE, /* T */
    COL_GREEN,  /* S */
    COL_RED,    /* Z */
    COL_BLUE,   /* J */
    COL_ORANGE  /* L */
};

typedef struct {
    uint8_t  board[BOARD_H][BOARD_W];
    int      cur_type;
    int      cur_rot;
    int      cur_x, cur_y;

    int      next_type;
    int      score;
    int      lines;
    int      level;

    bool     game_over;
    bool     paused;
    uint64_t last_drop;
    uint32_t rng_seed;
} tetris_t;

static uint32_t rand_next(tetris_t *g) {
    g->rng_seed = g->rng_seed * 1103515245u + 12345u;
    return (g->rng_seed >> 16) & 0x7FFFu;
}

static bool can_place(const tetris_t *g, int type, int rot, int px, int py) {
    for (int i = 0; i < 4; i++) {
        int x = px + PIECES[type][rot][i].x;
        int y = py + PIECES[type][rot][i].y;
        if (x < 0 || x >= BOARD_W || y >= BOARD_H) return false;
        if (y >= 0 && g->board[y][x] != 0) return false;
    }
    return true;
}

static void spawn_next_piece(tetris_t *g) {
    g->cur_type = g->next_type;
    g->cur_rot = 0;
    g->cur_x = 4;
    g->cur_y = 1;
    g->next_type = (int)(rand_next(g) % 7);

    if (!can_place(g, g->cur_type, g->cur_rot, g->cur_x, g->cur_y)) {
        g->game_over = true;
        beep(200, 300);
    }
}

static void tetris_reset(tetris_t *g) {
    for (int r = 0; r < BOARD_H; r++) {
        for (int c = 0; c < BOARD_W; c++) {
            g->board[r][c] = 0;
        }
    }
    g->score = 0;
    g->lines = 0;
    g->level = 1;
    g->game_over = false;
    g->paused = false;
    g->last_drop = ticks;

    g->next_type = (int)(rand_next(g) % 7);
    spawn_next_piece(g);
}

static void clear_full_rows(tetris_t *g) {
    int cleared = 0;
    for (int r = BOARD_H - 1; r >= 0; r--) {
        bool full = true;
        for (int c = 0; c < BOARD_W; c++) {
            if (g->board[r][c] == 0) {
                full = false;
                break;
            }
        }
        if (full) {
            cleared++;
            for (int row = r; row > 0; row--) {
                for (int c = 0; c < BOARD_W; c++) {
                    g->board[row][c] = g->board[row - 1][c];
                }
            }
            for (int c = 0; c < BOARD_W; c++) g->board[0][c] = 0;
            r++;
        }
    }

    if (cleared > 0) {
        int pts = (cleared == 1) ? 100 : (cleared == 2) ? 300 : (cleared == 3) ? 500 : 800;
        g->score += pts * g->level;
        g->lines += cleared;
        g->level = 1 + g->lines / 10;
        if (cleared == 4) beep(1200, 80);
        else beep(880, 40);
    }
}

static void lock_current_piece(tetris_t *g) {
    for (int i = 0; i < 4; i++) {
        int x = g->cur_x + PIECES[g->cur_type][g->cur_rot][i].x;
        int y = g->cur_y + PIECES[g->cur_type][g->cur_rot][i].y;
        if (x >= 0 && x < BOARD_W && y >= 0 && y < BOARD_H) {
            g->board[y][x] = (uint8_t)(g->cur_type + 1);
        }
    }
    beep(350, 15);
    clear_full_rows(g);
    spawn_next_piece(g);
}

static void try_drop(tetris_t *g) {
    if (can_place(g, g->cur_type, g->cur_rot, g->cur_x, g->cur_y + 1)) {
        g->cur_y++;
    } else {
        lock_current_piece(g);
    }
}

static void hard_drop(tetris_t *g) {
    int drop_dist = 0;
    while (can_place(g, g->cur_type, g->cur_rot, g->cur_x, g->cur_y + 1)) {
        g->cur_y++;
        drop_dist++;
    }
    g->score += drop_dist * 2;
    lock_current_piece(g);
}

static void try_rotate(tetris_t *g) {
    int next_rot = (g->cur_rot + 1) % 4;

    /* Basic Wall Kicks: try in place, then left, right */
    int kicks[5] = { 0, -1, 1, -2, 2 };
    for (int k = 0; k < 5; k++) {
        if (can_place(g, g->cur_type, next_rot, g->cur_x + kicks[k], g->cur_y)) {
            g->cur_x += kicks[k];
            g->cur_rot = next_rot;
            beep(520, 15);
            return;
        }
    }
}

static void tetris_draw(window_t *w, int cx, int cy) {
    tetris_t *g = w->priv;

    /* Gravity Timer update */
    if (!g->game_over && !g->paused) {
        int delay = 50 - (g->level * 4);
        if (delay < 8) delay = 8;
        if (ticks - g->last_drop >= (uint64_t)delay) {
            g->last_drop = ticks;
            try_drop(g);
        }
    }

    /* Window Background */
    gfx_fill_rect(cx, cy, w->w, w->h - TITLE_H, COL_WIN);

    /* 1. Board Well */
    int bx = cx + 14;
    int by = cy + 14;
    int bw = BOARD_W * CELL_SZ;
    int bh = BOARD_H * CELL_SZ;

    gfx_rrect_v(bx - 3, by - 3, bw + 6, bh + 6, 6, 0x00151C2C, 0x000B0E17, 255);
    gfx_rrect_border(bx - 3, by - 3, bw + 6, bh + 6, 6, 0x00334155, 180);

    /* Draw Placed Blocks on Board */
    for (int r = 0; r < BOARD_H; r++) {
        for (int c = 0; c < BOARD_W; c++) {
            int px = bx + c * CELL_SZ;
            int py = by + r * CELL_SZ;
            uint8_t val = g->board[r][c];

            if (val > 0 && val <= 7) {
                uint32_t col = PIECE_COLORS[val];
                gfx_rrect(px + 1, py + 1, CELL_SZ - 2, CELL_SZ - 2, 3, col, 255);
                gfx_fill_rect_a(px + 2, py + 2, CELL_SZ - 4, 2, 0x00FFFFFF, 80);
            } else {
                /* Subtle empty cell grid dots */
                gfx_fill_rect_a(px + CELL_SZ / 2, py + CELL_SZ / 2, 1, 1, 0x00334155, 100);
            }
        }
    }

    /* Draw Ghost Piece (Landing Preview) */
    if (!g->game_over) {
        int gy = g->cur_y;
        while (can_place(g, g->cur_type, g->cur_rot, g->cur_x, gy + 1)) gy++;

        for (int i = 0; i < 4; i++) {
            int x = g->cur_x + PIECES[g->cur_type][g->cur_rot][i].x;
            int y = gy + PIECES[g->cur_type][g->cur_rot][i].y;
            if (x >= 0 && x < BOARD_W && y >= 0 && y < BOARD_H) {
                int px = bx + x * CELL_SZ;
                int py = by + y * CELL_SZ;
                gfx_rrect_border(px + 1, py + 1, CELL_SZ - 2, CELL_SZ - 2, 3, 0x0064748B, 150);
            }
        }

        /* Draw Current Falling Piece */
        uint32_t col = PIECE_COLORS[g->cur_type + 1];
        for (int i = 0; i < 4; i++) {
            int x = g->cur_x + PIECES[g->cur_type][g->cur_rot][i].x;
            int y = g->cur_y + PIECES[g->cur_type][g->cur_rot][i].y;
            if (x >= 0 && x < BOARD_W && y >= 0 && y < BOARD_H) {
                int px = bx + x * CELL_SZ;
                int py = by + y * CELL_SZ;
                gfx_rrect(px + 1, py + 1, CELL_SZ - 2, CELL_SZ - 2, 3, col, 255);
                gfx_fill_rect_a(px + 2, py + 2, CELL_SZ - 4, 2, 0x00FFFFFF, 100);
            }
        }
    }

    /* 2. Side Panel */
    int sx = bx + bw + 14;
    int sy = by;
    int sw = 118;

    /* Next Piece Card */
    gfx_rrect(sx, sy, sw, 84, 8, COL_SIDEBAR, 255);
    gfx_rrect_border(sx, sy, sw, 84, 8, COL_LINE, 180);
    gfx_text(&font_sm, sx + 10, sy + 6, "NEXT", COL_INK2);

    int n_cx = sx + sw / 2 - 8;
    int n_cy = sy + 44;
    uint32_t ncol = PIECE_COLORS[g->next_type + 1];
    for (int i = 0; i < 4; i++) {
        int nx = n_cx + PIECES[g->next_type][0][i].x * 14;
        int ny = n_cy + PIECES[g->next_type][0][i].y * 14;
        gfx_rrect(nx, ny, 12, 12, 2, ncol, 255);
    }

    /* Score Card */
    int card_y = sy + 94;
    gfx_rrect(sx, card_y, sw, 52, 8, COL_SIDEBAR, 255);
    gfx_rrect_border(sx, card_y, sw, 52, 8, COL_LINE, 180);
    gfx_text(&font_sm, sx + 10, card_y + 6, "SCORE", COL_INK2);
    char buf[32];
    ksnprintf(buf, sizeof buf, "%d", g->score);
    gfx_text(&font_ub, sx + 10, card_y + 24, buf, COL_INK);

    /* Lines Card */
    card_y += 60;
    gfx_rrect(sx, card_y, sw, 52, 8, COL_SIDEBAR, 255);
    gfx_rrect_border(sx, card_y, sw, 52, 8, COL_LINE, 180);
    gfx_text(&font_sm, sx + 10, card_y + 6, "LINES", COL_INK2);
    ksnprintf(buf, sizeof buf, "%d", g->lines);
    gfx_text(&font_ub, sx + 10, card_y + 24, buf, COL_INK);

    /* Level Card */
    card_y += 60;
    gfx_rrect(sx, card_y, sw, 52, 8, COL_SIDEBAR, 255);
    gfx_rrect_border(sx, card_y, sw, 52, 8, COL_LINE, 180);
    gfx_text(&font_sm, sx + 10, card_y + 6, "LEVEL", COL_INK2);
    ksnprintf(buf, sizeof buf, "%d", g->level);
    gfx_text(&font_ub, sx + 10, card_y + 24, buf, COL_BLUE);

    /* Restart Button */
    int btn_y = sy + bh - 32;
    gfx_rrect(sx, btn_y, sw, 32, 6, COL_PILL, 255);
    gfx_rrect_border(sx, btn_y, sw, 32, 6, COL_BLUE, 140);
    gfx_text_c(&font_ui, sx + sw / 2, btn_y + 7, "New Game", COL_BLUE);

    /* 3. Game Over / Pause Overlay */
    if (g->game_over) {
        gfx_glass(bx, by + 120, bw, 100, 8, 0x000F172A, 220, 8);
        gfx_rrect_border(bx, by + 120, bw, 100, 8, COL_RED, 160);
        gfx_text_c(&font_med, bx + bw / 2, by + 138, "Game Over", COL_RED);
        gfx_text_c(&font_sm, bx + bw / 2, by + 172, "Press Enter / R", 0x00F1F5F9);
    }
}

static void tetris_key(window_t *w, int ch) {
    tetris_t *g = w->priv;

    if (g->game_over) {
        if (ch == 10 || ch == '\n' || ch == 'r' || ch == 'R' || ch == ' ') {
            tetris_reset(g);
        }
        return;
    }

    if (ch == KEY_LEFT || ch == 'a' || ch == 'A') {
        if (can_place(g, g->cur_type, g->cur_rot, g->cur_x - 1, g->cur_y)) {
            g->cur_x--;
            beep(400, 10);
        }
    } else if (ch == KEY_RIGHT || ch == 'd' || ch == 'D') {
        if (can_place(g, g->cur_type, g->cur_rot, g->cur_x + 1, g->cur_y)) {
            g->cur_x++;
            beep(400, 10);
        }
    } else if (ch == KEY_UP || ch == 'w' || ch == 'W') {
        try_rotate(g);
    } else if (ch == KEY_DOWN || ch == 's' || ch == 'S') {
        if (can_place(g, g->cur_type, g->cur_rot, g->cur_x, g->cur_y + 1)) {
            g->cur_y++;
            g->score += 1;
        }
    } else if (ch == ' ' || ch == 10 || ch == '\n') {
        hard_drop(g);
    } else if (ch == 'p' || ch == 'P') {
        g->paused = !g->paused;
    } else if (ch == 'r' || ch == 'R') {
        tetris_reset(g);
    }
}

static void tetris_mouse(window_t *w, int lx, int ly, int buttons, int ev) {
    tetris_t *g = w->priv;
    if (ev != 1 || !(buttons & 1)) return;

    /* Restart button */
    int bw = BOARD_W * CELL_SZ;
    int bh = BOARD_H * CELL_SZ;
    int sx = 14 + bw + 14;
    int sw = 118;
    int btn_y = 14 + bh - 32;

    if (lx >= sx && lx <= sx + sw && ly >= btn_y && ly <= btn_y + 32) {
        tetris_reset(g);
        beep(700, 20);
        return;
    }

    if (g->game_over) {
        tetris_reset(g);
        beep(700, 20);
    }
}

window_t *app_tetris(int x, int y) {
    window_t *w = kzalloc(sizeof *w);
    tetris_t *g = kzalloc(sizeof *g);
    if (!w || !g) {
        kfree(w);
        kfree(g);
        return NULL;
    }

    w->x = x;
    w->y = y;
    w->w = 340;
    w->h = 428 + TITLE_H;
    kstrcpy_n(w->title, "Tetris", sizeof w->title);

    w->draw = tetris_draw;
    w->key = tetris_key;
    w->mouse = tetris_mouse;
    w->animate = true;
    w->priv = g;

    g->rng_seed = (uint32_t)(ticks ^ 0xFEEDFACEu);
    tetris_reset(g);

    return w;
}

