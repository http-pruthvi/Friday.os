#include "kernel.h"

typedef struct {
    int grid[4][4];
    int score;
    int best;
    bool game_over;
    bool won;
    bool keep_playing;
    uint32_t rng_seed;
} game2048_t;

static uint32_t rand_next(game2048_t *g) {
    g->rng_seed = g->rng_seed * 1103515245u + 12345u;
    return (g->rng_seed >> 16) & 0x7FFFu;
}

static void spawn_tile(game2048_t *g) {
    int empty_count = 0;
    for (int r = 0; r < 4; r++) {
        for (int c = 0; c < 4; c++) {
            if (g->grid[r][c] == 0) empty_count++;
        }
    }
    if (empty_count == 0) return;

    int target = (int)(rand_next(g) % empty_count);
    int count = 0;
    for (int r = 0; r < 4; r++) {
        for (int c = 0; c < 4; c++) {
            if (g->grid[r][c] == 0) {
                if (count == target) {
                    /* 90% chance of 2, 10% chance of 4 */
                    g->grid[r][c] = (rand_next(g) % 10 == 0) ? 4 : 2;
                    return;
                }
                count++;
            }
        }
    }
}

static void new_game(game2048_t *g) {
    g->score = 0;
    g->game_over = false;
    g->won = false;
    g->keep_playing = false;
    for (int r = 0; r < 4; r++) {
        for (int c = 0; c < 4; c++) {
            g->grid[r][c] = 0;
        }
    }
    spawn_tile(g);
    spawn_tile(g);
}

static bool check_game_over(const game2048_t *g) {
    for (int r = 0; r < 4; r++) {
        for (int c = 0; c < 4; c++) {
            if (g->grid[r][c] == 0) return false;
            if (c < 3 && g->grid[r][c] == g->grid[r][c + 1]) return false;
            if (r < 3 && g->grid[r][c] == g->grid[r + 1][c]) return false;
        }
    }
    return true;
}

static bool slide_row_left(int row[4], int *score) {
    bool moved = false;
    int temp[4] = {0, 0, 0, 0};
    int t = 0;

    for (int i = 0; i < 4; i++) {
        if (row[i] != 0) temp[t++] = row[i];
    }

    for (int i = 0; i < 3; i++) {
        if (temp[i] != 0 && temp[i] == temp[i + 1]) {
            temp[i] *= 2;
            *score += temp[i];
            temp[i + 1] = 0;
            i++;
        }
    }

    int final[4] = {0, 0, 0, 0};
    t = 0;
    for (int i = 0; i < 4; i++) {
        if (temp[i] != 0) final[t++] = temp[i];
    }

    for (int i = 0; i < 4; i++) {
        if (row[i] != final[i]) {
            moved = true;
            row[i] = final[i];
        }
    }
    return moved;
}

static void move_left(game2048_t *g) {
    bool moved = false;
    int prev_score = g->score;
    for (int r = 0; r < 4; r++) {
        if (slide_row_left(g->grid[r], &g->score)) moved = true;
    }
    if (moved) {
        if (g->score > prev_score) beep(800, 30);
        else beep(440, 15);

        if (g->score > g->best) g->best = g->score;
        spawn_tile(g);
        if (check_game_over(g)) {
            g->game_over = true;
            beep(220, 200);
        }
    }
}

static void move_right(game2048_t *g) {
    bool moved = false;
    int prev_score = g->score;
    for (int r = 0; r < 4; r++) {
        int rev[4] = { g->grid[r][3], g->grid[r][2], g->grid[r][1], g->grid[r][0] };
        if (slide_row_left(rev, &g->score)) {
            moved = true;
            g->grid[r][0] = rev[3];
            g->grid[r][1] = rev[2];
            g->grid[r][2] = rev[1];
            g->grid[r][3] = rev[0];
        }
    }
    if (moved) {
        if (g->score > prev_score) beep(800, 30);
        else beep(440, 15);

        if (g->score > g->best) g->best = g->score;
        spawn_tile(g);
        if (check_game_over(g)) {
            g->game_over = true;
            beep(220, 200);
        }
    }
}

static void move_up(game2048_t *g) {
    bool moved = false;
    int prev_score = g->score;
    for (int c = 0; c < 4; c++) {
        int col[4] = { g->grid[0][c], g->grid[1][c], g->grid[2][c], g->grid[3][c] };
        if (slide_row_left(col, &g->score)) {
            moved = true;
            g->grid[0][c] = col[0];
            g->grid[1][c] = col[1];
            g->grid[2][c] = col[2];
            g->grid[3][c] = col[3];
        }
    }
    if (moved) {
        if (g->score > prev_score) beep(800, 30);
        else beep(440, 15);

        if (g->score > g->best) g->best = g->score;
        spawn_tile(g);
        if (check_game_over(g)) {
            g->game_over = true;
            beep(220, 200);
        }
    }
}

static void move_down(game2048_t *g) {
    bool moved = false;
    int prev_score = g->score;
    for (int c = 0; c < 4; c++) {
        int col[4] = { g->grid[3][c], g->grid[2][c], g->grid[1][c], g->grid[0][c] };
        if (slide_row_left(col, &g->score)) {
            moved = true;
            g->grid[3][c] = col[0];
            g->grid[2][c] = col[1];
            g->grid[1][c] = col[2];
            g->grid[0][c] = col[3];
        }
    }
    if (moved) {
        if (g->score > prev_score) beep(800, 30);
        else beep(440, 15);

        if (g->score > g->best) g->best = g->score;
        spawn_tile(g);
        if (check_game_over(g)) {
            g->game_over = true;
            beep(220, 200);
        }
    }
}

static void get_tile_colors(int val, uint32_t *bg, uint32_t *fg) {
    switch (val) {
    case 0:    *bg = 0x00CDC1B4; *fg = 0x00776E65; break;
    case 2:    *bg = 0x00EEE4DA; *fg = 0x00776E65; break;
    case 4:    *bg = 0x00EDE0C8; *fg = 0x00776E65; break;
    case 8:    *bg = 0x00F2B179; *fg = 0x00FFFFFF; break;
    case 16:   *bg = 0x00F59563; *fg = 0x00FFFFFF; break;
    case 32:   *bg = 0x00F67C5F; *fg = 0x00FFFFFF; break;
    case 64:   *bg = 0x00F65E3B; *fg = 0x00FFFFFF; break;
    case 128:  *bg = 0x00EDCF72; *fg = 0x00FFFFFF; break;
    case 256:  *bg = 0x00EDCC61; *fg = 0x00FFFFFF; break;
    case 512:  *bg = 0x00EDC850; *fg = 0x00FFFFFF; break;
    case 1024: *bg = 0x00EDC53F; *fg = 0x00FFFFFF; break;
    case 2048: *bg = 0x00EDC22E; *fg = 0x00FFFFFF; break;
    default:   *bg = 0x003C3A32; *fg = 0x00FFFFFF; break;
    }
}

static void game2048_draw(window_t *w, int cx, int cy) {
    game2048_t *g = w->priv;

    /* Background */
    gfx_fill_rect(cx, cy, w->w, w->h - TITLE_H, 0x00FAF8EF);

    /* 1. Header */
    gfx_text(&font_huge, cx + 16, cy + 10, "2048", 0x00776E65);
    gfx_text(&font_sm, cx + 16, cy + 54, "Join the numbers to get 2048!", 0x008F7A66);

    /* Score and Best cards */
    int card_w = 70;
    int card_h = 42;
    int score_x = cx + w->w - 16 - card_w * 2 - 8;
    int best_x  = cx + w->w - 16 - card_w;
    int card_y  = cy + 12;

    gfx_rrect(score_x, card_y, card_w, card_h, 6, 0x00BBADA0, 255);
    gfx_text_c(&font_sm, score_x + card_w / 2, card_y + 4, "SCORE", 0x00EEE4DA);
    char sbuf[32];
    ksnprintf(sbuf, sizeof sbuf, "%d", g->score);
    gfx_text_c(&font_ub, score_x + card_w / 2, card_y + 20, sbuf, 0x00FFFFFF);

    gfx_rrect(best_x, card_y, card_w, card_h, 6, 0x00BBADA0, 255);
    gfx_text_c(&font_sm, best_x + card_w / 2, card_y + 4, "BEST", 0x00EEE4DA);
    ksnprintf(sbuf, sizeof sbuf, "%d", g->best);
    gfx_text_c(&font_ub, best_x + card_w / 2, card_y + 20, sbuf, 0x00FFFFFF);

    /* "New Game" button */
    int btn_ng_w = 88;
    int btn_ng_h = 24;
    int btn_ng_x = cx + w->w - 16 - btn_ng_w;
    int btn_ng_y = cy + 60;
    gfx_rrect(btn_ng_x, btn_ng_y, btn_ng_w, btn_ng_h, 4, 0x008F7A66, 255);
    gfx_text_c(&font_sm, btn_ng_x + btn_ng_w / 2, btn_ng_y + 5, "New Game", 0x00F9F6F2);

    /* 2. Board */
    int board_size = 338;
    int tile_size  = 72;
    int gap        = 10;
    int board_x    = cx + (w->w - board_size) / 2;
    int board_y    = cy + 92;

    gfx_rrect(board_x, board_y, board_size, board_size, 8, 0x00BBADA0, 255);

    for (int r = 0; r < 4; r++) {
        for (int c = 0; c < 4; c++) {
            int tx = board_x + gap + c * (tile_size + gap);
            int ty = board_y + gap + r * (tile_size + gap);

            int val = g->grid[r][c];
            uint32_t bg, fg;
            get_tile_colors(val, &bg, &fg);

            gfx_rrect(tx, ty, tile_size, tile_size, 6, bg, 255);

            if (val > 0) {
                char vstr[16];
                ksnprintf(vstr, sizeof vstr, "%d", val);
                const font_t *f = &font_big;
                int text_y = ty + 20;

                if (val >= 1024) {
                    f = &font_ui;
                    text_y = ty + 28;
                } else if (val >= 128) {
                    f = &font_med;
                    text_y = ty + 24;
                }

                gfx_text_c(f, tx + tile_size / 2, text_y, vstr, fg);
            }
        }
    }

    /* 3. Game Over / Win Overlay */
    if (g->game_over) {
        gfx_glass(board_x, board_y, board_size, board_size, 8, 0x00FAF8EF, 200, 6);
        gfx_text_c(&font_huge, board_x + board_size / 2, board_y + 110, "Game Over!", 0x00776E65);
        gfx_text_c(&font_ui, board_x + board_size / 2, board_y + 160, "Click New Game to try again", 0x008F7A66);
    }
}

static void game2048_key(window_t *w, int ch) {
    game2048_t *g = w->priv;

    if (g->game_over) {
        if (ch == 10 || ch == '\n' || ch == 'r' || ch == 'R' || ch == ' ') {
            new_game(g);
        }
        return;
    }

    if (ch == KEY_LEFT || ch == 'a' || ch == 'A') {
        move_left(g);
    } else if (ch == KEY_RIGHT || ch == 'd' || ch == 'D') {
        move_right(g);
    } else if (ch == KEY_UP || ch == 'w' || ch == 'W') {
        move_up(g);
    } else if (ch == KEY_DOWN || ch == 's' || ch == 'S') {
        move_down(g);
    } else if (ch == 'r' || ch == 'R') {
        new_game(g);
    }
}

static void game2048_mouse(window_t *w, int lx, int ly, int buttons, int ev) {
    game2048_t *g = w->priv;
    if (ev != 1 || !(buttons & 1)) return;

    /* "New Game" button */
    int btn_ng_w = 88;
    int btn_ng_h = 24;
    int btn_ng_x = w->w - 16 - btn_ng_w;
    int btn_ng_y = 60;

    if (lx >= btn_ng_x && lx <= btn_ng_x + btn_ng_w && ly >= btn_ng_y && ly <= btn_ng_y + btn_ng_h) {
        new_game(g);
        beep(700, 20);
        return;
    }

    if (g->game_over) {
        new_game(g);
        beep(700, 20);
    }
}

window_t *app_2048(int x, int y) {
    window_t *w = kzalloc(sizeof *w);
    game2048_t *g = kzalloc(sizeof *g);
    if (!w || !g) {
        kfree(w);
        kfree(g);
        return NULL;
    }

    w->x = x;
    w->y = y;
    w->w = 366;
    w->h = 444 + TITLE_H;
    kstrcpy_n(w->title, "2048", sizeof w->title);

    w->draw = game2048_draw;
    w->key = game2048_key;
    w->mouse = game2048_mouse;
    w->priv = g;

    g->rng_seed = (uint32_t)(ticks ^ 0xC0FFEE11u);
    new_game(g);

    return w;
}

