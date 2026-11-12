#include "kernel.h"

/* Breakout: hold the left button and drag (or use Left/Right keys). Click / Space launches the ball. */
#define BW 480
#define BH 360
#define COLS 10
#define ROWS 6
#define BRK_W 44
#define BRK_H 16
#define PAD_W 72
#define PAD_Y (BH - 28)

typedef struct {
    bool brick[ROWS][COLS];
    int  px;                       /* paddle left */
    int  bx, by, vx, vy;           /* ball position (1/16 px) and velocity */
    bool live;
    int  score, lives, best;
    uint64_t last;
    bool over;
} br_t;

static void reset_ball(br_t *g) { g->live = false; g->bx = (g->px + PAD_W / 2) * 16; g->by = (PAD_Y - 8) * 16; g->vx = 0; g->vy = 0; }

static void new_game(br_t *g) {
    for (int r = 0; r < ROWS; r++) for (int c = 0; c < COLS; c++) g->brick[r][c] = true;
    g->px = (BW - PAD_W) / 2; g->score = 0; g->lives = 3; g->over = false;
    reset_ball(g);
}

static const uint32_t row_col[ROWS] = { COL_RED, COL_ORANGE, 0x00FFD60A, COL_GREEN, COL_BLUE, COL_PURPLE };

static void step(br_t *g) {
    if (!g->live) { g->bx = (g->px + PAD_W / 2) * 16; return; }
    for (int s = 0; s < 3; s++) {                         /* substeps keep the ball from tunnelling */
        g->bx += g->vx; g->by += g->vy;
        int x = g->bx / 16, y = g->by / 16;
        if (x < 4)        { g->bx = 4 * 16;        g->vx = -g->vx; }
        if (x > BW - 4)   { g->bx = (BW - 4) * 16; g->vx = -g->vx; }
        if (y < 4)        { g->by = 4 * 16;        g->vy = -g->vy; }
        if (g->vy > 0 && y >= PAD_Y - 4 && y <= PAD_Y + 6 && x >= g->px - 3 && x <= g->px + PAD_W + 3) {
            int off = (x - (g->px + PAD_W / 2)) * 100 / (PAD_W / 2);        /* -100..100 */
            g->vx = off * 40 / 100; if (g->vx == 0) g->vx = 2;
            g->vy = -(44 - (g->vx < 0 ? -g->vx : g->vx) / 2);
            g->by = (PAD_Y - 5) * 16;
        }
        int c = (x - 8) / (BRK_W + 2), r = (y - 40) / (BRK_H + 2);
        if (r >= 0 && r < ROWS && c >= 0 && c < COLS && g->brick[r][c]) {
            g->brick[r][c] = false; g->score += 10 * (ROWS - r); g->vy = -g->vy;
            bool any = false;
            for (int rr = 0; rr < ROWS; rr++) for (int cc = 0; cc < COLS; cc++) any |= g->brick[rr][cc];
            if (!any) { for (int rr = 0; rr < ROWS; rr++) for (int cc = 0; cc < COLS; cc++) g->brick[rr][cc] = true; reset_ball(g); notify("Breakout", "Level cleared!"); }
        }
        if (y > BH) {
            if (--g->lives <= 0) { g->over = true; if (g->score > g->best) g->best = g->score; g->live = false; }
            else reset_ball(g);
            break;
        }
    }
}

static void br_draw(window_t *w, int cx, int cy) {
    br_t *g = w->priv;
    uint64_t dt = ticks - g->last; if (dt > 4) dt = 4;
    g->last = ticks;
    for (uint64_t i = 0; i < dt && !g->over; i++) step(g);

    gfx_rrect_v(cx, cy, BW, BH, 0, 0x001A2040, 0x000B1024, 255);
    for (int r = 0; r < ROWS; r++)
        for (int c = 0; c < COLS; c++)
            if (g->brick[r][c]) {
                int x = cx + 8 + c * (BRK_W + 2), y = cy + 40 + r * (BRK_H + 2);
                gfx_rrect_v(x, y, BRK_W, BRK_H, 4, row_col[r], gfx_lerp(row_col[r], 0x00000000, 1, 4), 255);
                gfx_fill_rect_a(x + 3, y + 2, BRK_W - 6, 2, 0x00FFFFFF, 70);
            }
    gfx_rrect_v(cx + g->px, cy + PAD_Y, PAD_W, 10, 5, 0x00FFFFFF, 0x009CB4E0, 255);
    gfx_circle(cx + g->bx / 16, cy + g->by / 16, 5, 0x00FFFFFF, 255);
    char t[48];
    ksnprintf(t, sizeof t, "Score %d", g->score);
    gfx_text(&font_ub, cx + 12, cy + 10, t, 0x00FFFFFE);
    for (int i = 0; i < g->lives; i++) gfx_circle(cx + BW - 18 - i * 16, cy + 18, 5, COL_RED, 255);
    if (g->best) { ksnprintf(t, sizeof t, "Best %d", g->best); gfx_text_c(&font_ui, cx + BW / 2, cy + 10, t, 0x00A8B4D8); }
    if (g->over) {
        gfx_glass(cx + BW / 2 - 120, cy + 130, 240, 90, 16, 0x00000000, 120, 6);
        gfx_text_c(&font_med, cx + BW / 2, cy + 144, "Game over", 0x00FFFFFE);
        gfx_text_c(&font_ui, cx + BW / 2, cy + 178, "Click to play again", 0x00D4DCEE);
    } else if (!g->live)
        gfx_text_c(&font_ui, cx + BW / 2, cy + BH - 70, "Click or press Space to launch", 0x00D4DCEE);
}

static void set_paddle(br_t *g, int lx) {
    g->px = lx - PAD_W / 2;
    if (g->px < 2) g->px = 2;
    if (g->px > BW - PAD_W - 2) g->px = BW - PAD_W - 2;
}

static void launch(br_t *g) {
    if (g->over) { int b = g->best; new_game(g); g->best = b; return; }
    if (!g->live) { g->live = true; g->vx = 18; g->vy = -40; }
}

static void br_mouse(window_t *w, int lx, int ly, int buttons, int ev) {
    br_t *g = w->priv; (void)ly; (void)buttons;
    set_paddle(g, lx);
    if (ev == 1) launch(g);
}

static void br_key(window_t *w, int ch) {
    br_t *g = w->priv;
    if (ch == KEY_LEFT) set_paddle(g, g->px + PAD_W / 2 - 24);
    else if (ch == KEY_RIGHT) set_paddle(g, g->px + PAD_W / 2 + 24);
    else if (ch == ' ' || ch == '\n') launch(g);
}

window_t *app_breakout(int x, int y) {
    window_t *w = kzalloc(sizeof *w);
    br_t *g = kzalloc(sizeof *g);
    if (!w || !g) { kfree(w); kfree(g); return NULL; }
    w->x = x; w->y = y; w->w = BW + 2; w->h = BH + TITLE_H + 1;
    kstrcpy_n(w->title, "Breakout", sizeof w->title);
    w->draw = br_draw; w->mouse = br_mouse; w->key = br_key; w->animate = true; w->priv = g;
    new_game(g); g->last = ticks;
    return w;
}
