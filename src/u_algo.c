/* ============================================================================================
 * u_algo.c - Algorithm Visualizer for Friday OS
 * Owned by Pruthvi. Free-standing C, no float, no libc.
 *
 * Features:
 *   1. Sorting Visualizer:
 *      - Bubble Sort, Selection Sort, Insertion Sort, Quick Sort (iterative)
 *      - Step-by-step animation with active compare, swap, and sorted color-coding
 *      - Real-time comparison & swap counters, speed controls (Slow, Med, Fast), Shuffle
 *   2. Grid Pathfinding Visualizer:
 *      - 20x12 grid with interactive wall placing/clearing
 *      - Breadth-First Search (BFS) and Depth-First Search (DFS)
 *      - Frontier exploration visualization & final shortest path trace
 *      - Maze presets, step control, and real-time explored/path length counters
 * ============================================================================================ */

#include "kernel.h"

#define NUM_BARS       32
#define GRID_COLS      20
#define GRID_ROWS      12

#define CELL_EMPTY     0
#define CELL_WALL      1
#define CELL_START     2
#define CELL_TARGET    3

#define ALGO_BUBBLE    0
#define ALGO_SELECT    1
#define ALGO_INSERT    2
#define ALGO_QUICK     3

#define PATH_BFS       0
#define PATH_DFS       1

typedef struct {
    int r, c;
} grid_pos_t;

typedef struct {
    int l, r;
} qrange_t;

typedef struct {
    int tab;              /* 0: Sorting, 1: Pathfinding */

    /* --- Sorting State --- */
    int sort_algo;        /* 0: Bubble, 1: Selection, 2: Insertion, 3: Quick */
    int bars[NUM_BARS];
    bool is_sorted[NUM_BARS];
    int active_a;
    int active_b;
    bool is_swap;
    int comps;
    int swaps;
    bool sort_running;
    bool sort_finished;
    int sort_speed;       /* 1: Slow (10 ticks), 2: Med (3 ticks), 3: Fast (1 tick) */
    uint64_t last_sort_tick;

    /* Bubble Sort State */
    int b_i, b_j;
    bool b_swapped;

    /* Selection Sort State */
    int s_i, s_j, s_min;

    /* Insertion Sort State */
    int in_i, in_j, in_key;
    bool in_picked;

    /* Quick Sort State */
    qrange_t qstack[64];
    int qtop;
    int q_l, q_r;
    int q_i, q_j;
    int q_pivot;
    bool q_partitioning;

    /* --- Pathfinding State --- */
    int path_algo;        /* 0: BFS, 1: DFS */
    uint8_t grid[GRID_ROWS][GRID_COLS];
    bool visited[GRID_ROWS][GRID_COLS];
    bool in_path[GRID_ROWS][GRID_COLS];
    grid_pos_t parent[GRID_ROWS][GRID_COLS];
    grid_pos_t start_pos;
    grid_pos_t target_pos;

    grid_pos_t queue[GRID_ROWS * GRID_COLS + 8];
    int q_head;
    int q_tail;
    bool in_queue[GRID_ROWS][GRID_COLS];

    bool path_running;
    bool path_finished;
    bool path_found;
    int path_speed;       /* 1: Slow, 2: Med, 3: Fast */
    uint64_t last_path_tick;
    int visited_count;
    int path_length;

    uint32_t rng_state;
} algo_state_t;

/* Simple LCG Pseudo-random number generator */
static uint32_t algo_rand(algo_state_t *s) {
    if (s->rng_state == 0) s->rng_state = 0x12345678;
    s->rng_state = s->rng_state * 1664525u + 1013904223u;
    return s->rng_state;
}

/* ---------------- Sorting Engine ---------------- */

static void reset_sort_vars(algo_state_t *s) {
    s->active_a = -1;
    s->active_b = -1;
    s->is_swap = false;
    s->comps = 0;
    s->swaps = 0;
    s->sort_running = false;
    s->sort_finished = false;

    for (int i = 0; i < NUM_BARS; i++) s->is_sorted[i] = false;

    /* Bubble */
    s->b_i = 0;
    s->b_j = 0;
    s->b_swapped = false;

    /* Selection */
    s->s_i = 0;
    s->s_j = 1;
    s->s_min = 0;

    /* Insertion */
    s->in_i = 1;
    s->in_j = 0;
    s->in_key = 0;
    s->in_picked = false;

    /* Quick */
    s->qtop = 0;
    s->qstack[s->qtop].l = 0;
    s->qstack[s->qtop].r = NUM_BARS - 1;
    s->qtop++;
    s->q_partitioning = false;
}

static void shuffle_bars(algo_state_t *s) {
    for (int i = 0; i < NUM_BARS; i++) {
        /* Generate distinct heights between 12 and 98 */
        s->bars[i] = 12 + (i * 86) / (NUM_BARS > 1 ? NUM_BARS - 1 : 1);
    }
    /* Fisher-Yates shuffle */
    for (int i = NUM_BARS - 1; i > 0; i--) {
        int j = (int)(algo_rand(s) % (uint32_t)(i + 1));
        int tmp = s->bars[i];
        s->bars[i] = s->bars[j];
        s->bars[j] = tmp;
    }
    reset_sort_vars(s);
}

static void step_bubble(algo_state_t *s) {
    if (s->sort_finished) return;

    if (s->b_i >= NUM_BARS - 1) {
        for (int k = 0; k < NUM_BARS; k++) s->is_sorted[k] = true;
        s->sort_finished = true;
        s->sort_running = false;
        return;
    }

    s->active_a = s->b_j;
    s->active_b = s->b_j + 1;
    s->comps++;

    if (s->bars[s->b_j] > s->bars[s->b_j + 1]) {
        int tmp = s->bars[s->b_j];
        s->bars[s->b_j] = s->bars[s->b_j + 1];
        s->bars[s->b_j + 1] = tmp;
        s->swaps++;
        s->is_swap = true;
        s->b_swapped = true;
    } else {
        s->is_swap = false;
    }

    s->b_j++;
    if (s->b_j >= NUM_BARS - 1 - s->b_i) {
        s->is_sorted[NUM_BARS - 1 - s->b_i] = true;
        if (!s->b_swapped) {
            for (int k = 0; k < NUM_BARS; k++) s->is_sorted[k] = true;
            s->sort_finished = true;
            s->sort_running = false;
            return;
        }
        s->b_i++;
        s->b_j = 0;
        s->b_swapped = false;
    }
}

static void step_selection(algo_state_t *s) {
    if (s->sort_finished) return;

    if (s->s_i >= NUM_BARS - 1) {
        s->is_sorted[NUM_BARS - 1] = true;
        s->sort_finished = true;
        s->sort_running = false;
        return;
    }

    s->active_a = s->s_j;
    s->active_b = s->s_min;
    s->comps++;
    s->is_swap = false;

    if (s->bars[s->s_j] < s->bars[s->s_min]) {
        s->s_min = s->s_j;
    }

    s->s_j++;
    if (s->s_j >= NUM_BARS) {
        if (s->s_min != s->s_i) {
            int tmp = s->bars[s->s_i];
            s->bars[s->s_i] = s->bars[s->s_min];
            s->bars[s->s_min] = tmp;
            s->swaps++;
            s->is_swap = true;
        }
        s->is_sorted[s->s_i] = true;
        s->s_i++;
        s->s_min = s->s_i;
        s->s_j = s->s_i + 1;
    }
}

static void step_insertion(algo_state_t *s) {
    if (s->sort_finished) return;

    if (s->in_i >= NUM_BARS) {
        for (int k = 0; k < NUM_BARS; k++) s->is_sorted[k] = true;
        s->sort_finished = true;
        s->sort_running = false;
        return;
    }

    if (!s->in_picked) {
        s->in_key = s->bars[s->in_i];
        s->in_j = s->in_i - 1;
        s->in_picked = true;
    }

    if (s->in_j >= 0) {
        s->active_a = s->in_j;
        s->active_b = s->in_j + 1;
        s->comps++;
        if (s->bars[s->in_j] > s->in_key) {
            s->bars[s->in_j + 1] = s->bars[s->in_j];
            s->swaps++;
            s->is_swap = true;
            s->in_j--;
            return;
        } else {
            s->bars[s->in_j + 1] = s->in_key;
            s->in_picked = false;
            s->is_sorted[s->in_i] = true;
            s->in_i++;
        }
    } else {
        s->bars[0] = s->in_key;
        s->in_picked = false;
        s->is_sorted[s->in_i] = true;
        s->in_i++;
    }
}

static void step_quick(algo_state_t *s) {
    if (s->sort_finished) return;

    if (!s->q_partitioning) {
        if (s->qtop <= 0) {
            for (int k = 0; k < NUM_BARS; k++) s->is_sorted[k] = true;
            s->sort_finished = true;
            s->sort_running = false;
            return;
        }
        s->qtop--;
        s->q_l = s->qstack[s->qtop].l;
        s->q_r = s->qstack[s->qtop].r;

        if (s->q_l >= s->q_r) {
            if (s->q_l >= 0 && s->q_l < NUM_BARS) s->is_sorted[s->q_l] = true;
            return;
        }

        s->q_pivot = s->bars[s->q_r];
        s->q_i = s->q_l - 1;
        s->q_j = s->q_l;
        s->q_partitioning = true;
    }

    if (s->q_j < s->q_r) {
        s->active_a = s->q_j;
        s->active_b = s->q_r;
        s->comps++;
        if (s->bars[s->q_j] < s->q_pivot) {
            s->q_i++;
            if (s->q_i != s->q_j) {
                int tmp = s->bars[s->q_i];
                s->bars[s->q_i] = s->bars[s->q_j];
                s->bars[s->q_j] = tmp;
                s->swaps++;
                s->is_swap = true;
            } else {
                s->is_swap = false;
            }
        } else {
            s->is_swap = false;
        }
        s->q_j++;
    } else {
        /* Pivot swap */
        int p_idx = s->q_i + 1;
        if (p_idx != s->q_r) {
            int tmp = s->bars[p_idx];
            s->bars[p_idx] = s->bars[s->q_r];
            s->bars[s->q_r] = tmp;
            s->swaps++;
            s->is_swap = true;
        }
        s->is_sorted[p_idx] = true;
        s->q_partitioning = false;

        /* Push right and left subranges */
        if (s->qtop < 62) {
            s->qstack[s->qtop].l = p_idx + 1;
            s->qstack[s->qtop].r = s->q_r;
            s->qtop++;
            s->qstack[s->qtop].l = s->q_l;
            s->qstack[s->qtop].r = p_idx - 1;
            s->qtop++;
        }
    }
}

static void step_sort(algo_state_t *s) {
    switch (s->sort_algo) {
        case ALGO_BUBBLE: step_bubble(s); break;
        case ALGO_SELECT: step_selection(s); break;
        case ALGO_INSERT: step_insertion(s); break;
        case ALGO_QUICK:  step_quick(s); break;
    }
}

/* ---------------- Pathfinding Engine ---------------- */

static void reset_path_search(algo_state_t *s) {
    s->path_running = false;
    s->path_finished = false;
    s->path_found = false;
    s->visited_count = 0;
    s->path_length = 0;
    s->q_head = 0;
    s->q_tail = 0;

    for (int r = 0; r < GRID_ROWS; r++) {
        for (int c = 0; c < GRID_COLS; c++) {
            s->visited[r][c] = false;
            s->in_path[r][c] = false;
            s->in_queue[r][c] = false;
            s->parent[r][c].r = -1;
            s->parent[r][c].c = -1;
        }
    }

    /* Enqueue start */
    s->queue[s->q_tail++] = s->start_pos;
    s->in_queue[s->start_pos.r][s->start_pos.c] = true;
}

static void init_maze(algo_state_t *s) {
    for (int r = 0; r < GRID_ROWS; r++) {
        for (int c = 0; c < GRID_COLS; c++) {
            s->grid[r][c] = CELL_EMPTY;
        }
    }

    s->start_pos.r = 2;
    s->start_pos.c = 2;
    s->target_pos.r = 9;
    s->target_pos.c = 17;

    s->grid[s->start_pos.r][s->start_pos.c] = CELL_START;
    s->grid[s->target_pos.r][s->target_pos.c] = CELL_TARGET;

    /* Preset obstacle walls */
    for (int r = 1; r < 9; r++) s->grid[r][5] = CELL_WALL;
    for (int r = 3; r < 11; r++) s->grid[r][10] = CELL_WALL;
    for (int r = 1; r < 8; r++) s->grid[r][14] = CELL_WALL;
    for (int c = 6; c < 10; c++) s->grid[3][c] = CELL_WALL;
    for (int c = 11; c < 15; c++) s->grid[7][c] = CELL_WALL;

    reset_path_search(s);
}

static void clear_walls(algo_state_t *s) {
    for (int r = 0; r < GRID_ROWS; r++) {
        for (int c = 0; c < GRID_COLS; c++) {
            if (s->grid[r][c] == CELL_WALL) s->grid[r][c] = CELL_EMPTY;
        }
    }
    reset_path_search(s);
}

static void step_path(algo_state_t *s) {
    if (s->path_finished) return;

    if (s->q_head >= s->q_tail) {
        /* Queue/Stack empty -> no path */
        s->path_finished = true;
        s->path_running = false;
        s->path_found = false;
        return;
    }

    grid_pos_t cur;
    if (s->path_algo == PATH_BFS) {
        /* BFS: FIFO Queue */
        cur = s->queue[s->q_head++];
    } else {
        /* DFS: LIFO Stack */
        s->q_tail--;
        cur = s->queue[s->q_tail];
    }

    s->visited[cur.r][cur.c] = true;
    s->visited_count++;

    /* Target Reached */
    if (cur.r == s->target_pos.r && cur.c == s->target_pos.c) {
        s->path_finished = true;
        s->path_running = false;
        s->path_found = true;

        /* Trace backtrack path */
        grid_pos_t p = cur;
        int len = 0;
        while (p.r != -1 && p.c != -1) {
            s->in_path[p.r][p.c] = true;
            len++;
            if (p.r == s->start_pos.r && p.c == s->start_pos.c) break;
            p = s->parent[p.r][p.c];
        }
        s->path_length = len > 0 ? len - 1 : 0;
        beep(880, 80);
        return;
    }

    /* 4-Directional exploration: Up, Right, Down, Left */
    const int dr[4] = { -1, 0, 1, 0 };
    const int dc[4] = {  0, 1, 0, -1 };

    for (int i = 0; i < 4; i++) {
        int nr = cur.r + dr[i];
        int nc = cur.c + dc[i];

        if (nr < 0 || nr >= GRID_ROWS || nc < 0 || nc >= GRID_COLS) continue;
        if (s->grid[nr][nc] == CELL_WALL) continue;
        if (s->visited[nr][nc]) continue;
        if (s->in_queue[nr][nc]) continue;

        s->parent[nr][nc] = cur;
        s->in_queue[nr][nc] = true;
        if (s->q_tail < (int)(sizeof(s->queue) / sizeof(s->queue[0])) - 1) {
            s->queue[s->q_tail++] = (grid_pos_t){ nr, nc };
        }
    }
}

/* ---------------- UI & Window Handlers ---------------- */

static void draw_sort_tab(algo_state_t *s, int cx, int cy, int win_w, int win_h) {
    (void)win_h;
    int top_y = cy + 44;

    /* Algorithm Selection Tabs */
    const char *names[4] = { "Bubble Sort", "Selection", "Insertion", "Quick Sort" };
    int btn_w = 95;
    int btn_h = 24;
    int cur_x = cx + 20;

    for (int i = 0; i < 4; i++) {
        bool sel = (s->sort_algo == i);
        uint32_t bg = sel ? COL_BLUE : 0x00E2E5EC;
        uint32_t fg = sel ? 0x00FFFFFF : COL_INK;
        gfx_rrect(cur_x, top_y, btn_w, btn_h, 5, bg, 255);
        gfx_text_c(&font_ui, cur_x + btn_w / 2, top_y + 4, names[i], fg);
        cur_x += btn_w + 8;
    }

    /* Action Controls */
    cur_x = cx + 440;
    /* Play/Pause */
    uint32_t run_bg = s->sort_running ? 0x00EF4444 : 0x0010B981;
    gfx_rrect(cur_x, top_y, 65, btn_h, 5, run_bg, 255);
    gfx_text_c(&font_ui, cur_x + 32, top_y + 4, s->sort_running ? "Pause" : "Play", 0x00FFFFFF);
    cur_x += 72;

    /* Step */
    gfx_rrect(cur_x, top_y, 52, btn_h, 5, 0x00E2E5EC, 255);
    gfx_text_c(&font_ui, cur_x + 26, top_y + 4, "Step", COL_INK);
    cur_x += 60;

    /* Shuffle */
    gfx_rrect(cur_x, top_y, 64, btn_h, 5, 0x00E2E5EC, 255);
    gfx_text_c(&font_ui, cur_x + 32, top_y + 4, "Shuffle", COL_INK);

    /* Bar Chart Arena */
    int chart_x = cx + 24;
    int chart_y = cy + 85;
    int chart_w = win_w - 48;
    int chart_h = 240;

    gfx_rrect(chart_x, chart_y, chart_w, chart_h, 8, 0x00F8FAFC, 255);
    gfx_rrect_border(chart_x, chart_y, chart_w, chart_h, 8, COL_LINE, 200);

    /* Baseline */
    int base_y = chart_y + chart_h - 18;
    gfx_line(chart_x + 10, base_y, chart_x + chart_w - 10, base_y, 0x00CBD5E1, 2);

    int total_bar_w = (chart_w - 30);
    int bar_slot = total_bar_w / NUM_BARS;
    int bar_w = bar_slot > 3 ? bar_slot - 3 : 2;

    for (int i = 0; i < NUM_BARS; i++) {
        int bx = chart_x + 15 + i * bar_slot;
        int bh = (s->bars[i] * (chart_h - 40)) / 100;
        int by = base_y - bh;

        uint32_t bar_col = 0x003B82F6; /* Normal blue */
        if (s->is_sorted[i]) {
            bar_col = 0x0010B981;       /* Sorted Green */
        } else if (i == s->active_a || i == s->active_b) {
            bar_col = s->is_swap ? 0x00EF4444 : 0x00F59E0B; /* Swap Red / Comp Amber */
        }

        gfx_rrect(bx, by, bar_w, bh, 3, bar_col, 255);
    }

    /* Footer Stats & Status */
    int stat_y = chart_y + chart_h + 16;
    char buf[64];

    ksnprintf(buf, sizeof buf, "Comparisons: %d", s->comps);
    gfx_text(&font_ub, cx + 24, stat_y, buf, COL_INK);

    ksnprintf(buf, sizeof buf, "Swaps: %d", s->swaps);
    gfx_text(&font_ub, cx + 180, stat_y, buf, COL_INK);

    const char *status_str = s->sort_finished ? "Sorted! Press Shuffle to retry." :
                             (s->sort_running ? "Sorting in progress..." : "Paused (Press Play or Step)");
    uint32_t status_col = s->sort_finished ? 0x00059669 : (s->sort_running ? COL_BLUE : 0x0064748B);
    gfx_text(&font_ui, cx + 330, stat_y, status_str, status_col);

    /* Speed Toggles */
    int spd_x = cx + win_w - 130;
    gfx_text(&font_sm, spd_x - 45, stat_y + 2, "Speed:", 0x0064748B);
    const char *spds[3] = { "1x", "2x", "4x" };
    for (int i = 0; i < 3; i++) {
        bool sel = (s->sort_speed == i + 1);
        uint32_t bg = sel ? COL_BLUE : 0x00E2E5EC;
        uint32_t fg = sel ? 0x00FFFFFF : COL_INK;
        gfx_rrect(spd_x + i * 38, stat_y - 3, 32, 20, 4, bg, 255);
        gfx_text_c(&font_sm, spd_x + i * 38 + 16, stat_y, spds[i], fg);
    }
}

static void draw_path_tab(algo_state_t *s, int cx, int cy, int win_w, int win_h) {
    (void)win_h;
    int top_y = cy + 44;

    /* BFS / DFS Mode Toggles */
    const char *pnames[2] = { "Breadth-First (BFS)", "Depth-First (DFS)" };
    int btn_w = 140;
    int btn_h = 24;
    int cur_x = cx + 20;

    for (int i = 0; i < 2; i++) {
        bool sel = (s->path_algo == i);
        uint32_t bg = sel ? COL_BLUE : 0x00E2E5EC;
        uint32_t fg = sel ? 0x00FFFFFF : COL_INK;
        gfx_rrect(cur_x, top_y, btn_w, btn_h, 5, bg, 255);
        gfx_text_c(&font_ui, cur_x + btn_w / 2, top_y + 4, pnames[i], fg);
        cur_x += btn_w + 10;
    }

    /* Action Controls */
    cur_x = cx + 330;
    /* Play/Pause */
    uint32_t run_bg = s->path_running ? 0x00EF4444 : 0x0010B981;
    gfx_rrect(cur_x, top_y, 75, btn_h, 5, run_bg, 255);
    gfx_text_c(&font_ui, cur_x + 37, top_y + 4, s->path_running ? "Pause" : "Find Path", 0x00FFFFFF);
    cur_x += 82;

    /* Step */
    gfx_rrect(cur_x, top_y, 50, btn_h, 5, 0x00E2E5EC, 255);
    gfx_text_c(&font_ui, cur_x + 25, top_y + 4, "Step", COL_INK);
    cur_x += 58;

    /* Maze Preset */
    gfx_rrect(cur_x, top_y, 60, btn_h, 5, 0x00E2E5EC, 255);
    gfx_text_c(&font_ui, cur_x + 30, top_y + 4, "Maze", COL_INK);
    cur_x += 68;

    /* Clear Walls */
    gfx_rrect(cur_x, top_y, 75, btn_h, 5, 0x00E2E5EC, 255);
    gfx_text_c(&font_ui, cur_x + 37, top_y + 4, "Clear", COL_INK);

    /* Grid Arena */
    int grid_ox = cx + (win_w - (GRID_COLS * 24)) / 2;
    int grid_oy = cy + 85;
    int cell_sz = 24;

    gfx_rrect(grid_ox - 4, grid_oy - 4, GRID_COLS * cell_sz + 8, GRID_ROWS * cell_sz + 8, 6, 0x00CBD5E1, 255);

    for (int r = 0; r < GRID_ROWS; r++) {
        for (int c = 0; c < GRID_COLS; c++) {
            int x = grid_ox + c * cell_sz;
            int y = grid_oy + r * cell_sz;

            uint32_t cell_bg = 0x00FFFFFF;

            if (r == s->start_pos.r && c == s->start_pos.c) {
                cell_bg = 0x0010B981; /* Start Green */
            } else if (r == s->target_pos.r && c == s->target_pos.c) {
                cell_bg = 0x00EF4444; /* Target Red */
            } else if (s->in_path[r][c]) {
                cell_bg = 0x00F59E0B; /* Shortest Path Gold */
            } else if (s->grid[r][c] == CELL_WALL) {
                cell_bg = 0x00334155; /* Wall Dark Slate */
            } else if (s->visited[r][c]) {
                cell_bg = 0x00BAE6FD; /* Visited light sky */
            } else if (s->in_queue[r][c]) {
                cell_bg = 0x00E0F2FE; /* Frontier cyan */
            }

            gfx_fill_rect(x, y, cell_sz - 1, cell_sz - 1, cell_bg);

            /* Icons / Labels on Start and Target */
            if (r == s->start_pos.r && c == s->start_pos.c) {
                gfx_text_c(&font_ub, x + cell_sz / 2 - 1, y + 4, "S", 0x00FFFFFF);
            } else if (r == s->target_pos.r && c == s->target_pos.c) {
                gfx_text_c(&font_ub, x + cell_sz / 2 - 1, y + 4, "E", 0x00FFFFFF);
            }
        }
    }

    /* Footer Stats & Guide */
    int stat_y = grid_oy + GRID_ROWS * cell_sz + 18;
    char buf[64];

    ksnprintf(buf, sizeof buf, "Visited: %d", s->visited_count);
    gfx_text(&font_ub, cx + 24, stat_y, buf, COL_INK);

    ksnprintf(buf, sizeof buf, "Path Length: %d", s->path_length);
    gfx_text(&font_ub, cx + 160, stat_y, buf, COL_INK);

    const char *p_status = s->path_finished ?
        (s->path_found ? "Path Found!" : "No Path Exists!") :
        (s->path_running ? "Exploring cells..." : "Click grid cells to add/remove walls.");
    uint32_t p_col = s->path_found ? 0x00059669 : (s->path_finished ? 0x00DC2626 : 0x0064748B);
    gfx_text(&font_ui, cx + 300, stat_y, p_status, p_col);
}

static void draw(window_t *w, int cx, int cy) {
    algo_state_t *s = (algo_state_t *)w->priv;
    if (!s) return;

    int win_w = w->w;
    int win_h = w->h - TITLE_H;

    /* Clean background */
    gfx_fill_rect(cx, cy, win_w, win_h, COL_WIN);

    /* Header Nav Tabs */
    int top_y = cy + 10;
    gfx_text(&font_ub, cx + 20, top_y + 4, "Algorithm Studio", COL_INK);

    int tab_w = 125;
    int tab_h = 26;
    int tab1_x = cx + win_w - (tab_w * 2 + 30);
    int tab2_x = tab1_x + tab_w + 8;

    uint32_t t1_bg = (s->tab == 0) ? COL_BLUE : 0x00E2E5EC;
    uint32_t t1_fg = (s->tab == 0) ? 0x00FFFFFF : COL_INK;
    gfx_rrect(tab1_x, top_y, tab_w, tab_h, 6, t1_bg, 255);
    gfx_text_c(&font_ui, tab1_x + tab_w / 2, top_y + 5, "1. Sorting", t1_fg);

    uint32_t t2_bg = (s->tab == 1) ? COL_BLUE : 0x00E2E5EC;
    uint32_t t2_fg = (s->tab == 1) ? 0x00FFFFFF : COL_INK;
    gfx_rrect(tab2_x, top_y, tab_w, tab_h, 6, t2_bg, 255);
    gfx_text_c(&font_ui, tab2_x + tab_w / 2, top_y + 5, "2. Pathfinding", t2_fg);

    /* Render Active Tab */
    if (s->tab == 0) {
        draw_sort_tab(s, cx, cy, win_w, win_h);
    } else {
        draw_path_tab(s, cx, cy, win_w, win_h);
    }
}

static void algo_mouse(window_t *w, int lx, int ly, int buttons, int ev) {
    (void)buttons;
    algo_state_t *s = (algo_state_t *)w->priv;
    if (!s || ev != 1) return;

    int win_w = w->w;
    int top_y = 10;

    /* Main Tab Navigation */
    int tab_w = 125;
    int tab_h = 26;
    int tab1_x = win_w - (tab_w * 2 + 30);
    int tab2_x = tab1_x + tab_w + 8;

    if (ly >= top_y && ly <= top_y + tab_h) {
        if (lx >= tab1_x && lx <= tab1_x + tab_w) {
            s->tab = 0;
            return;
        }
        if (lx >= tab2_x && lx <= tab2_x + tab_w) {
            s->tab = 1;
            return;
        }
    }

    if (s->tab == 0) {
        /* Sorting Tab clicks */
        int sub_y = 44;
        int btn_h = 24;

        /* Algorithm selection */
        int cur_x = 20;
        int btn_w = 95;
        for (int i = 0; i < 4; i++) {
            if (lx >= cur_x && lx <= cur_x + btn_w && ly >= sub_y && ly <= sub_y + btn_h) {
                s->sort_algo = i;
                reset_sort_vars(s);
                return;
            }
            cur_x += btn_w + 8;
        }

        /* Play / Pause */
        cur_x = 440;
        if (lx >= cur_x && lx <= cur_x + 65 && ly >= sub_y && ly <= sub_y + btn_h) {
            if (s->sort_finished) reset_sort_vars(s);
            s->sort_running = !s->sort_running;
            return;
        }
        cur_x += 72;

        /* Step */
        if (lx >= cur_x && lx <= cur_x + 52 && ly >= sub_y && ly <= sub_y + btn_h) {
            s->sort_running = false;
            step_sort(s);
            return;
        }
        cur_x += 60;

        /* Shuffle */
        if (lx >= cur_x && lx <= cur_x + 64 && ly >= sub_y && ly <= sub_y + btn_h) {
            shuffle_bars(s);
            return;
        }

        /* Speed buttons */
        int chart_h = 240;
        int stat_y = 85 + chart_h + 16;
        int spd_x = win_w - 130;
        if (ly >= stat_y - 3 && ly <= stat_y + 18) {
            for (int i = 0; i < 3; i++) {
                if (lx >= spd_x + i * 38 && lx <= spd_x + i * 38 + 32) {
                    s->sort_speed = i + 1;
                    return;
                }
            }
        }
    } else {
        /* Pathfinding Tab clicks */
        int sub_y = 44;
        int btn_h = 24;

        /* Algo selection */
        int cur_x = 20;
        int btn_w = 140;
        for (int i = 0; i < 2; i++) {
            if (lx >= cur_x && lx <= cur_x + btn_w && ly >= sub_y && ly <= sub_y + btn_h) {
                s->path_algo = i;
                reset_path_search(s);
                return;
            }
            cur_x += btn_w + 10;
        }

        /* Find Path / Pause */
        cur_x = 330;
        if (lx >= cur_x && lx <= cur_x + 75 && ly >= sub_y && ly <= sub_y + btn_h) {
            if (s->path_finished) reset_path_search(s);
            s->path_running = !s->path_running;
            return;
        }
        cur_x += 82;

        /* Step */
        if (lx >= cur_x && lx <= cur_x + 50 && ly >= sub_y && ly <= sub_y + btn_h) {
            s->path_running = false;
            step_path(s);
            return;
        }
        cur_x += 58;

        /* Maze Preset */
        if (lx >= cur_x && lx <= cur_x + 60 && ly >= sub_y && ly <= sub_y + btn_h) {
            init_maze(s);
            return;
        }
        cur_x += 68;

        /* Clear Walls */
        if (lx >= cur_x && lx <= cur_x + 75 && ly >= sub_y && ly <= sub_y + btn_h) {
            clear_walls(s);
            return;
        }

        /* Grid Click -> Toggle Walls */
        int grid_ox = (win_w - (GRID_COLS * 24)) / 2;
        int grid_oy = 85;
        int cell_sz = 24;

        if (lx >= grid_ox && lx < grid_ox + GRID_COLS * cell_sz &&
            ly >= grid_oy && ly < grid_oy + GRID_ROWS * cell_sz) {
            int c = (lx - grid_ox) / cell_sz;
            int r = (ly - grid_oy) / cell_sz;

            if (r >= 0 && r < GRID_ROWS && c >= 0 && c < GRID_COLS) {
                /* Can't place wall on Start or Target */
                if ((r == s->start_pos.r && c == s->start_pos.c) ||
                    (r == s->target_pos.r && c == s->target_pos.c)) {
                    return;
                }
                s->grid[r][c] = (s->grid[r][c] == CELL_WALL) ? CELL_EMPTY : CELL_WALL;
                reset_path_search(s);
            }
        }
    }
}

static void algo_key(window_t *w, int ch) {
    algo_state_t *s = (algo_state_t *)w->priv;
    if (!s) return;

    if (ch == ' ' ) {
        /* Space: toggle Play/Pause */
        if (s->tab == 0) {
            if (s->sort_finished) reset_sort_vars(s);
            s->sort_running = !s->sort_running;
        } else {
            if (s->path_finished) reset_path_search(s);
            s->path_running = !s->path_running;
        }
    } else if (ch == 's' || ch == 'S') {
        /* S: Step */
        if (s->tab == 0) {
            s->sort_running = false;
            step_sort(s);
        } else {
            s->path_running = false;
            step_path(s);
        }
    } else if (ch == 'r' || ch == 'R') {
        /* R: Reset / Shuffle */
        if (s->tab == 0) {
            shuffle_bars(s);
        } else {
            reset_path_search(s);
        }
    } else if (ch == 9) {
        /* Tab key: switch tab */
        s->tab = 1 - s->tab;
    }
}

static bool poll(window_t *w) {
    algo_state_t *s = (algo_state_t *)w->priv;
    if (!s) return false;

    bool req_redraw = false;

    if (s->tab == 0 && s->sort_running) {
        /* Delay ticks based on speed: 1: 8 ticks, 2: 3 ticks, 3: 1 tick */
        uint64_t interval = (s->sort_speed == 1) ? 8 : ((s->sort_speed == 2) ? 3 : 1);
        if (ticks - s->last_sort_tick >= interval) {
            step_sort(s);
            s->last_sort_tick = ticks;
            req_redraw = true;
        }
    } else if (s->tab == 1 && s->path_running) {
        uint64_t interval = (s->path_speed == 1) ? 6 : ((s->path_speed == 2) ? 2 : 1);
        if (ticks - s->last_path_tick >= interval) {
            step_path(s);
            s->last_path_tick = ticks;
            req_redraw = true;
        }
    }

    return req_redraw;
}

static void destroy(window_t *w) {
    if (w->priv) {
        kfree(w->priv);
        w->priv = NULL;
    }
}

window_t *app_algo(int x, int y) {
    window_t *w = kzalloc(sizeof(window_t));
    if (!w) return NULL;

    algo_state_t *s = kzalloc(sizeof(algo_state_t));
    if (!s) {
        kfree(w);
        return NULL;
    }

    w->x = x;
    w->y = y;
    w->w = 680;
    w->h = 440;
    kstrcpy_n(w->title, "Algorithm Visualizer", sizeof w->title);

    w->draw = draw;
    w->mouse = algo_mouse;
    w->key = algo_key;
    w->poll = poll;
    w->destroy = destroy;
    w->animate = true;
    w->priv = s;

    /* Initialize Default State */
    s->tab = 0;
    s->sort_algo = ALGO_BUBBLE;
    s->sort_speed = 2; /* Normal */
    s->path_algo = PATH_BFS;
    s->path_speed = 2;
    s->rng_state = 0x98765432;

    shuffle_bars(s);
    init_maze(s);

    return w;
}
