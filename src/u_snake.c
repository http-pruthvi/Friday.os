#include "kernel.h"

#define GRID_W    24
#define GRID_H    16
#define CELL_SZ   16
#define MAX_SNAKE (GRID_W * GRID_H) /* 384 */

typedef struct {
    int x;
    int y;
} point_t;

typedef struct {
    point_t  body[MAX_SNAKE];
    int      len;
    int      dx, dy;
    int      next_dx, next_dy;
    point_t  food;
    int      score;
    int      foods_eaten;
    int      speed_ticks;
    uint64_t last_tick;
    uint32_t rng_seed;
    bool     game_over;
} snake_t;

static void snake_spawn_food(snake_t *s) {
    if (s->len >= MAX_SNAKE) return;

    for (int tries = 0; tries < 500; tries++) {
        s->rng_seed = s->rng_seed * 1103515245u + 12345u;
        int rx = (int)((s->rng_seed >> 16) % GRID_W);
        s->rng_seed = s->rng_seed * 1103515245u + 12345u;
        int ry = (int)((s->rng_seed >> 16) % GRID_H);

        bool on_snake = false;
        for (int i = 0; i < s->len && i < MAX_SNAKE; i++) {
            if (s->body[i].x == rx && s->body[i].y == ry) {
                on_snake = true;
                break;
            }
        }
        if (!on_snake) {
            s->food.x = rx;
            s->food.y = ry;
            return;
        }
    }

    /* Fallback: scan for first empty cell */
    for (int y = 0; y < GRID_H; y++) {
        for (int x = 0; x < GRID_W; x++) {
            bool on_snake = false;
            for (int i = 0; i < s->len && i < MAX_SNAKE; i++) {
                if (s->body[i].x == x && s->body[i].y == y) {
                    on_snake = true;
                    break;
                }
            }
            if (!on_snake) {
                s->food.x = x;
                s->food.y = y;
                return;
            }
        }
    }
}

static void snake_reset(snake_t *s) {
    s->rng_seed = (uint32_t)(ticks ^ 0xA5A5A5A5u);
    s->len = 3;
    s->body[0].x = 12; s->body[0].y = 8;
    s->body[1].x = 11; s->body[1].y = 8;
    s->body[2].x = 10; s->body[2].y = 8;

    s->dx = 1;
    s->dy = 0;
    s->next_dx = 1;
    s->next_dy = 0;
    s->score = 0;
    s->foods_eaten = 0;
    s->speed_ticks = 15; /* 150 ms per step at 100 Hz */
    s->last_tick = ticks;
    s->game_over = false;

    snake_spawn_food(s);
}

static void snake_step(snake_t *s) {
    if (s->game_over) return;

    /* Apply requested direction change */
    s->dx = s->next_dx;
    s->dy = s->next_dy;

    int next_x = s->body[0].x + s->dx;
    int next_y = s->body[0].y + s->dy;

    /* Boundary collision check */
    if (next_x < 0 || next_x >= GRID_W || next_y < 0 || next_y >= GRID_H) {
        s->game_over = true;
        beep(220, 200);
        return;
    }

    bool eating = (next_x == s->food.x && next_y == s->food.y);
    int check_len = eating ? s->len : (s->len - 1);
    for (int i = 0; i < check_len && i < MAX_SNAKE; i++) {
        if (s->body[i].x == next_x && s->body[i].y == next_y) {
            s->game_over = true;
            beep(220, 200);
            return;
        }
    }

    if (eating) {
        if (s->len < MAX_SNAKE) {
            for (int i = s->len; i > 0; i--) {
                s->body[i] = s->body[i - 1];
            }
            s->body[0].x = next_x;
            s->body[0].y = next_y;
            s->len++;
        }
        s->score += 10;
        s->foods_eaten++;
        beep(880, 40);

        /* Speed up every 5 foods (minimum 5 ticks = 50ms) */
        if ((s->foods_eaten % 5) == 0 && s->speed_ticks > 5) {
            s->speed_ticks -= 2;
            if (s->speed_ticks < 5) s->speed_ticks = 5;
        }

        snake_spawn_food(s);
    } else {
        for (int i = s->len - 1; i > 0; i--) {
            s->body[i] = s->body[i - 1];
        }
        s->body[0].x = next_x;
        s->body[0].y = next_y;
    }
}

static void snake_draw(window_t *w, int cx, int cy) {
    snake_t *s = w->priv;

    /* Update game clock */
    uint64_t now = ticks;
    if (!s->game_over && now - s->last_tick >= (uint64_t)s->speed_ticks) {
        s->last_tick = now;
        snake_step(s);
    }

    /* Window background */
    int content_w = w->w;
    int content_h = w->h - TITLE_H;
    gfx_fill_rect(cx, cy, content_w, content_h, COL_WIN);

    /* Header Bar: Score, Length, Speed */
    char buf[64];
    ksnprintf(buf, sizeof buf, "Score: %d", s->score);
    gfx_text(&font_ub, cx + 14, cy + 10, buf, COL_INK);

    ksnprintf(buf, sizeof buf, "Length: %d", s->len);
    gfx_text(&font_ui, cx + 130, cy + 11, buf, COL_INK2);

    int speed_lvl = 1 + (15 - s->speed_ticks) / 2;
    ksnprintf(buf, sizeof buf, "Level: %d", speed_lvl);
    gfx_text(&font_ui, cx + 220, cy + 11, buf, COL_INK2);

    /* Board dimensions */
    int bx = cx + 12;
    int by = cy + 34;
    int bw = GRID_W * CELL_SZ; /* 384 */
    int bh = GRID_H * CELL_SZ; /* 256 */

    /* Sleek dark board background */
    gfx_rrect_v(bx, by, bw, bh, 8, 0x001A2035, 0x00101422, 255);
    gfx_rrect_border(bx, by, bw, bh, 8, 0x00334155, 180);

    /* Food */
    int fx = bx + s->food.x * CELL_SZ;
    int fy = by + s->food.y * CELL_SZ;
    gfx_circle(fx + CELL_SZ / 2, fy + CELL_SZ / 2, CELL_SZ / 2 - 2, COL_RED, 255);
    gfx_circle(fx + CELL_SZ / 2 - 1, fy + CELL_SZ / 2 - 2, 2, 0x00FF9999, 200);

    /* Snake Body */
    for (int i = s->len - 1; i >= 1; i--) {
        if (i >= MAX_SNAKE) continue;
        int sx = bx + s->body[i].x * CELL_SZ;
        int sy = by + s->body[i].y * CELL_SZ;
        gfx_rrect(sx + 1, sy + 1, CELL_SZ - 2, CELL_SZ - 2, 3, 0x002DB34D, 240);
        gfx_fill_rect_a(sx + 3, sy + 3, CELL_SZ - 6, 2, 0x0080E090, 80);
    }

    /* Snake Head */
    if (s->len > 0) {
        int hx = bx + s->body[0].x * CELL_SZ;
        int hy = by + s->body[0].y * CELL_SZ;
        gfx_rrect(hx + 1, hy + 1, CELL_SZ - 2, CELL_SZ - 2, 4, COL_GREEN, 255);

        /* Eyes based on direction */
        int e1x = hx + 4, e1y = hy + 4;
        int e2x = hx + 10, e2y = hy + 4;
        if (s->dx == 1) {
            e1x = hx + 10; e1y = hy + 4;
            e2x = hx + 10; e2y = hy + 10;
        } else if (s->dx == -1) {
            e1x = hx + 4;  e1y = hy + 4;
            e2x = hx + 4;  e2y = hy + 10;
        } else if (s->dy == 1) {
            e1x = hx + 4;  e1y = hy + 10;
            e2x = hx + 10; e2y = hy + 10;
        } else if (s->dy == -1) {
            e1x = hx + 4;  e1y = hy + 4;
            e2x = hx + 10; e2y = hy + 4;
        }
        gfx_fill_rect(e1x, e1y, 2, 2, 0x00000000);
        gfx_fill_rect(e2x, e2y, 2, 2, 0x00000000);
    }

    /* Game Over Overlay */
    if (s->game_over) {
        int ow = 260;
        int oh = 96;
        int ox = cx + (content_w - ow) / 2;
        int oy = cy + (content_h - oh) / 2;

        gfx_glass(ox, oy, ow, oh, 12, 0x000A0F1D, 210, 8);
        gfx_rrect_border(ox, oy, ow, oh, 12, 0x00FF453A, 140);
        gfx_text_c(&font_med, ox + ow / 2, oy + 12, "Game Over", COL_RED);

        ksnprintf(buf, sizeof buf, "Final Score: %d", s->score);
        gfx_text_c(&font_ui, ox + ow / 2, oy + 42, buf, 0x00F1F5F9);
        gfx_text_c(&font_sm, ox + ow / 2, oy + 68, "Press Enter or Click to Restart", 0x0094A3B8);
    }
}

static void snake_key(window_t *w, int ch) {
    snake_t *s = w->priv;

    if (s->game_over) {
        if (ch == 10 || ch == '\n' || ch == ' ' || ch == 'r' || ch == 'R') {
            snake_reset(s);
        }
        return;
    }

    if ((ch == KEY_UP || ch == 'w' || ch == 'W') && s->dy != 1) {
        s->next_dx = 0;
        s->next_dy = -1;
    } else if ((ch == KEY_DOWN || ch == 's' || ch == 'S') && s->dy != -1) {
        s->next_dx = 0;
        s->next_dy = 1;
    } else if ((ch == KEY_LEFT || ch == 'a' || ch == 'A') && s->dx != 1) {
        s->next_dx = -1;
        s->next_dy = 0;
    } else if ((ch == KEY_RIGHT || ch == 'd' || ch == 'D') && s->dx != -1) {
        s->next_dx = 1;
        s->next_dy = 0;
    }
}

static void snake_mouse(window_t *w, int lx, int ly, int buttons, int ev) {
    (void)lx; (void)ly;
    snake_t *s = w->priv;
    if (s->game_over && ev == 1 && (buttons & 1)) {
        snake_reset(s);
    }
}

window_t *app_snake(int x, int y) {
    window_t *w = kzalloc(sizeof *w);
    snake_t  *s = kzalloc(sizeof *s);
    if (!w || !s) {
        kfree(w);
        kfree(s);
        return NULL;
    }

    w->x = x;
    w->y = y;
    w->w = GRID_W * CELL_SZ + 24;      /* 408 */
    w->h = GRID_H * CELL_SZ + 34 + 14 + TITLE_H; /* 334 */
    kstrcpy_n(w->title, "Snake", sizeof w->title);

    w->draw = snake_draw;
    w->key = snake_key;
    w->mouse = snake_mouse;
    w->animate = true;
    w->priv = s;

    snake_reset(s);

    return w;
}
