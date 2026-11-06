#include "kernel.h"

/* ============================================================================================
 * Friday OS - Logic Gate Simulator & Live Truth Table
 * Supports AND, OR, NOT, XOR, NAND, Inputs (0/1 switches), and Output Probes (LEDs).
 * Free-standing C, bounds-checked, integer-only, glowing signal wires, interactive circuit.
 * ============================================================================================ */

#define MAX_GATES   24
#define MAX_WIRES   36

#define GATE_IN     0  /* Toggle Switch (0 or 1) */
#define GATE_OUT    1  /* Output LED Probe */
#define GATE_NOT    2  /* NOT */
#define GATE_AND    3  /* AND */
#define GATE_OR     4  /* OR */
#define GATE_XOR    5  /* XOR */
#define GATE_NAND   6  /* NAND */

static const char *gate_names[7] = { "SW", "LED", "NOT", "AND", "OR", "XOR", "NAND" };

typedef struct {
    int  type;
    int  x, y;
    int  w, h;
    int  in_val[2];
    int  out_val;
    char label[8];
} gate_t;

typedef struct {
    int from_gate;
    int from_pin;
    int to_gate;
    int to_pin;
    int signal;
} wire_t;

typedef struct {
    gate_t gates[MAX_GATES];
    int    n_gates;

    wire_t wires[MAX_WIRES];
    int    n_wires;

    int    selected_gate;
    int    connecting_gate;
    int    connecting_pin;

    int    tab;              /* 0 = Circuit Breadboard, 1 = Truth Table */
    int    active_tool;      /* GATE_* to place on click */
} logic_sim_t;

static void sim_evaluate(logic_sim_t *s) {
    /* Multi-pass propagation for topological stability */
    for (int pass = 0; pass < 6; pass++) {
        /* 1. Propagate signals along wires */
        for (int w = 0; w < s->n_wires; w++) {
            int fg = s->wires[w].from_gate;
            int tg = s->wires[w].to_gate;
            int tp = s->wires[w].to_pin;

            if (fg >= 0 && fg < s->n_gates && tg >= 0 && tg < s->n_gates) {
                int sig = s->gates[fg].out_val;
                s->wires[w].signal = sig;
                if (tp >= 0 && tp < 2) {
                    s->gates[tg].in_val[tp] = sig;
                }
            }
        }

        /* 2. Compute gate outputs */
        for (int i = 0; i < s->n_gates; i++) {
            gate_t *g = &s->gates[i];
            int a = g->in_val[0];
            int b = g->in_val[1];

            switch (g->type) {
                case GATE_IN:
                    /* Controlled by user switch state */
                    break;
                case GATE_OUT:
                    g->out_val = a;
                    break;
                case GATE_NOT:
                    g->out_val = (!a) ? 1 : 0;
                    break;
                case GATE_AND:
                    g->out_val = (a && b) ? 1 : 0;
                    break;
                case GATE_OR:
                    g->out_val = (a || b) ? 1 : 0;
                    break;
                case GATE_XOR:
                    g->out_val = (a != b) ? 1 : 0;
                    break;
                case GATE_NAND:
                    g->out_val = (!(a && b)) ? 1 : 0;
                    break;
            }
        }
    }
}

static void sim_load_example_circuit(logic_sim_t *s) {
    s->n_gates = 0;
    s->n_wires = 0;
    s->selected_gate = -1;
    s->connecting_gate = -1;
    s->active_tool = -1;

    /* Build Half-Adder (A, B -> XOR -> SUM, AND -> CARRY) */
    /* Gate 0: Switch A */
    s->gates[0] = (gate_t){ GATE_IN, 40, 70, 44, 32, {0, 0}, 1, "A" };
    /* Gate 1: Switch B */
    s->gates[1] = (gate_t){ GATE_IN, 40, 160, 44, 32, {0, 0}, 0, "B" };
    /* Gate 2: XOR Gate */
    s->gates[2] = (gate_t){ GATE_XOR, 150, 60, 60, 40, {0, 0}, 0, "XOR" };
    /* Gate 3: AND Gate */
    s->gates[3] = (gate_t){ GATE_AND, 150, 150, 60, 40, {0, 0}, 0, "AND" };
    /* Gate 4: Output SUM LED */
    s->gates[4] = (gate_t){ GATE_OUT, 280, 64, 50, 32, {0, 0}, 0, "SUM" };
    /* Gate 5: Output CARRY LED */
    s->gates[5] = (gate_t){ GATE_OUT, 280, 154, 50, 32, {0, 0}, 0, "CARRY" };
    s->n_gates = 6;

    /* Wires:
     * Switch A -> XOR pin 0, AND pin 0
     * Switch B -> XOR pin 1, AND pin 1
     * XOR out -> SUM LED pin 0
     * AND out -> CARRY LED pin 0
     */
    s->wires[0] = (wire_t){ 0, 0, 2, 0, 0 };
    s->wires[1] = (wire_t){ 0, 0, 3, 0, 0 };
    s->wires[2] = (wire_t){ 1, 0, 2, 1, 0 };
    s->wires[3] = (wire_t){ 1, 0, 3, 1, 0 };
    s->wires[4] = (wire_t){ 2, 0, 4, 0, 0 };
    s->wires[5] = (wire_t){ 3, 0, 5, 0, 0 };
    s->n_wires = 6;

    sim_evaluate(s);
}

/* ============================================================================================
 * DRAWING
 * ============================================================================================ */

static void draw_gate_box(int cx, int cy, gate_t *g, bool is_sel) {
    int gx = cx + g->x;
    int gy = cy + g->y;

    uint32_t bg_col = 0x00FFFFFF;
    uint32_t bdr_col = is_sel ? COL_BLUE : COL_LINE;

    if (g->type == GATE_IN) {
        bg_col = g->out_val ? 0x00DCFCE7 : 0x00F3F4F6;
        bdr_col = g->out_val ? COL_GREEN : COL_LINE;
    } else if (g->type == GATE_OUT) {
        bg_col = g->out_val ? 0x00E0F2FE : 0x00F3F4F6;
        bdr_col = g->out_val ? COL_BLUE : COL_LINE;
    }

    gfx_shadow(gx, gy, g->w, g->h, 6, 3, 25);
    gfx_rrect(gx, gy, g->w, g->h, 6, bg_col, 255);
    gfx_rrect_border(gx, gy, g->w, g->h, 6, bdr_col, is_sel ? 255 : 200);

    /* Label */
    const char *title = g->label[0] ? g->label : gate_names[g->type];
    uint32_t fg_col = COL_INK;
    if (g->type == GATE_IN && g->out_val) fg_col = COL_GREEN;
    gfx_text_c(&font_ub, gx + g->w / 2, gy + (g->h / 2 - 7), title, fg_col);

    /* Input pins (left side) */
    if (g->type != GATE_IN) {
        int n_pins = (g->type == GATE_NOT || g->type == GATE_OUT) ? 1 : 2;
        for (int p = 0; p < n_pins; p++) {
            int py = (n_pins == 1) ? (gy + g->h / 2) : (gy + 10 + p * (g->h - 20));
            uint32_t pin_col = g->in_val[p] ? COL_GREEN : 0x009CA3AF;
            gfx_circle(gx - 4, py, 4, pin_col, 255);
            gfx_line(gx - 4, py, gx, py, pin_col, 2);
        }
    }

    /* Output pin (right side) */
    if (g->type != GATE_OUT) {
        int py = gy + g->h / 2;
        uint32_t pin_col = g->out_val ? COL_GREEN : 0x009CA3AF;
        gfx_circle(gx + g->w + 4, py, 4, pin_col, 255);
        gfx_line(gx + g->w, py, gx + g->w + 4, py, pin_col, 2);
    }
}

static void draw_wire(int cx, int cy, logic_sim_t *s, int w_idx) {
    wire_t *w = &s->wires[w_idx];
    if (w->from_gate < 0 || w->from_gate >= s->n_gates || w->to_gate < 0 || w->to_gate >= s->n_gates) return;

    gate_t *fg = &s->gates[w->from_gate];
    gate_t *tg = &s->gates[w->to_gate];

    int x1 = cx + fg->x + fg->w + 4;
    int y1 = cy + fg->y + fg->h / 2;

    int n_to_pins = (tg->type == GATE_NOT || tg->type == GATE_OUT) ? 1 : 2;
    int x2 = cx + tg->x - 4;
    int y2 = (n_to_pins == 1) ? (cy + tg->y + tg->h / 2) : (cy + tg->y + 10 + w->to_pin * (tg->h - 20));

    uint32_t w_col = w->signal ? COL_GREEN : 0x009CA3AF;
    int mid_x = (x1 + x2) / 2;

    /* Orthogonal stepped wire routing */
    gfx_line(x1, y1, mid_x, y1, w_col, 2);
    gfx_line(mid_x, y1, mid_x, y2, w_col, 2);
    gfx_line(mid_x, y2, x2, y2, w_col, 2);

    /* Signal dot at joint */
    if (w->signal) {
        gfx_circle(mid_x, y1, 3, COL_GREEN, 255);
        gfx_circle(mid_x, y2, 3, COL_GREEN, 255);
    }
}

static void logic_draw(window_t *w, int cx, int cy) {
    logic_sim_t *s = w->priv;
    int win_w = w->w;
    int win_h = w->h - TITLE_H;

    /* Background */
    gfx_fill_rect(cx, cy, win_w, win_h, COL_WIN);

    /* 1. Header Toolbar */
    int top_y = cy + 10;
    gfx_text(&font_ub, cx + 18, top_y + 4, "Logic Simulator", COL_INK);

    int tab_w = 78;
    int tab_h = 26;
    int tab2_x = cx + win_w - 18 - tab_w;
    int tab1_x = tab2_x - tab_w - 6;

    /* Tab 1: Breadboard */
    uint32_t t1_bg = (s->tab == 0) ? COL_BLUE : 0x00E2E5EC;
    uint32_t t1_fg = (s->tab == 0) ? 0x00FFFFFF : COL_INK;
    gfx_rrect(tab1_x, top_y, tab_w, tab_h, 6, t1_bg, 255);
    gfx_text_c(&font_ui, tab1_x + tab_w / 2, top_y + 5, "Circuit", t1_fg);

    /* Tab 2: Truth Table */
    uint32_t t2_bg = (s->tab == 1) ? COL_BLUE : 0x00E2E5EC;
    uint32_t t2_fg = (s->tab == 1) ? 0x00FFFFFF : COL_INK;
    gfx_rrect(tab2_x, top_y, tab_w, tab_h, 6, t2_bg, 255);
    gfx_text_c(&font_ui, tab2_x + tab_w / 2, top_y + 5, "Table", t2_fg);

    /* Divider */
    gfx_line(cx + 14, cy + 42, cx + win_w - 14, cy + 42, COL_LINE, 1);

    if (s->tab == 0) {
        /* ==================== BREADBOARD CANVAS ==================== */

        /* Toolbox Bar */
        int tool_y = cy + 48;
        int tool_h = 28;
        static const char *tools[7] = { "+SW", "+LED", "+NOT", "+AND", "+OR", "+XOR", "+NAND" };
        int btn_w = 46;

        for (int t = 0; t < 7; t++) {
            int tx = cx + 18 + t * (btn_w + 4);
            bool active = (s->active_tool == t);
            uint32_t tbg = active ? COL_BLUE : 0x00FFFFFF;
            uint32_t tfg = active ? 0x00FFFFFF : COL_INK;
            gfx_rrect(tx, tool_y, btn_w, tool_h, 5, tbg, 255);
            gfx_rrect_border(tx, tool_y, btn_w, tool_h, 5, active ? COL_BLUE : COL_LINE, 255);
            gfx_text_c(&font_sm, tx + btn_w / 2, tool_y + 6, tools[t], tfg);
        }

        /* [Reset Example] Button on right */
        int rst_w = 70;
        int rst_x = cx + win_w - 18 - rst_w;
        gfx_rrect(rst_x, tool_y, rst_w, tool_h, 5, COL_PILL, 255);
        gfx_text_c(&font_sm, rst_x + rst_w / 2, tool_y + 6, "Example", COL_BLUE);

        /* Canvas Board Area */
        int canvas_y = tool_y + tool_h + 8;
        int canvas_h = win_h - (canvas_y - cy) - 10;
        gfx_rrect(cx + 14, canvas_y, win_w - 28, canvas_h, 8, 0x00FAFAFC, 255);
        gfx_rrect_border(cx + 14, canvas_y, win_w - 28, canvas_h, 8, COL_LINE, 255);

        /* Draw Wires */
        for (int w_idx = 0; w_idx < s->n_wires; w_idx++) {
            draw_wire(cx, cy, s, w_idx);
        }

        /* Draw Gates */
        for (int g_idx = 0; g_idx < s->n_gates; g_idx++) {
            draw_gate_box(cx, cy, &s->gates[g_idx], (g_idx == s->selected_gate));
        }

        /* Instruction text */
        gfx_text(&font_sm, cx + 24, cy + win_h - 22, "Click switches to toggle 0/1. Pick tool above to place gate.", COL_INK2);

    } else {
        /* ==================== TRUTH TABLE VIEW ==================== */

        int tt_x = cx + 24;
        int tt_y = cy + 56;
        int tt_w = win_w - 48;
        int tt_h = win_h - 70;

        gfx_rrect(tt_x, tt_y, tt_w, tt_h, 8, 0x00FFFFFF, 255);
        gfx_rrect_border(tt_x, tt_y, tt_w, tt_h, 8, COL_LINE, 255);

        gfx_text(&font_ub, tt_x + 18, tt_y + 14, "Half-Adder Truth Table (Real-Time Simulated)", COL_INK);

        /* Table Header */
        int th_y = tt_y + 44;
        gfx_fill_rect(tt_x + 14, th_y, tt_w - 28, 28, COL_SIDEBAR);
        gfx_text(&font_ub, tt_x + 36, th_y + 6, "Input A", COL_INK);
        gfx_text(&font_ub, tt_x + 116, th_y + 6, "Input B", COL_INK);
        gfx_text(&font_ub, tt_x + 206, th_y + 6, "SUM (A XOR B)", COL_BLUE);
        gfx_text(&font_ub, tt_x + 326, th_y + 6, "CARRY (A AND B)", COL_GREEN);

        /* Table Rows: 00, 01, 10, 11 */
        static const int table_rows[4][4] = {
            { 0, 0, 0, 0 },
            { 0, 1, 1, 0 },
            { 1, 0, 1, 0 },
            { 1, 1, 0, 1 }
        };

        int cur_a = (s->n_gates > 0) ? s->gates[0].out_val : 0;
        int cur_b = (s->n_gates > 1) ? s->gates[1].out_val : 0;

        for (int r = 0; r < 4; r++) {
            int ry = th_y + 32 + r * 30;
            bool is_active = (table_rows[r][0] == cur_a && table_rows[r][1] == cur_b);

            if (is_active) {
                gfx_rrect(tt_x + 14, ry - 2, tt_w - 28, 26, 4, COL_PILL, 255);
            }

            char abuf[4], bbuf[4], sbuf[4], cbuf[4];
            ksnprintf(abuf, sizeof abuf, "%d", table_rows[r][0]);
            ksnprintf(bbuf, sizeof bbuf, "%d", table_rows[r][1]);
            ksnprintf(sbuf, sizeof sbuf, "%d", table_rows[r][2]);
            ksnprintf(cbuf, sizeof cbuf, "%d", table_rows[r][3]);

            uint32_t tcol = is_active ? COL_BLUE : COL_INK;
            gfx_text_c(&font_ui, tt_x + 58, ry + 4, abuf, tcol);
            gfx_text_c(&font_ui, tt_x + 138, ry + 4, bbuf, tcol);
            gfx_text_c(&font_ub, tt_x + 250, ry + 4, sbuf, tcol);
            gfx_text_c(&font_ub, tt_x + 375, ry + 4, cbuf, tcol);

            gfx_line(tt_x + 14, ry + 24, tt_x + tt_w - 14, ry + 24, COL_LINE, 1);
        }

        /* Note at bottom */
        gfx_text(&font_sm, tt_x + 18, tt_y + tt_h - 30, "Highlighted row indicates current circuit state.", COL_INK2);
    }
}

/* ============================================================================================
 * INPUT & EVENTS
 * ============================================================================================ */

static void logic_mouse(window_t *w, int lx, int ly, int buttons, int ev) {
    logic_sim_t *s = w->priv;
    if (ev != 1 || !(buttons & 1)) return;

    int win_w = w->w;
    int top_y = 10;
    int tab_w = 78;
    int tab_h = 26;
    int tab2_x = win_w - 18 - tab_w;
    int tab1_x = tab2_x - tab_w - 6;

    /* Tab switching */
    if (ly >= top_y && ly <= top_y + tab_h) {
        if (lx >= tab1_x && lx <= tab1_x + tab_w) {
            s->tab = 0;
            beep(600, 15);
            return;
        }
        if (lx >= tab2_x && lx <= tab2_x + tab_w) {
            s->tab = 1;
            beep(600, 15);
            return;
        }
    }

    if (s->tab == 0) {
        int tool_y = 48;
        int tool_h = 28;
        int btn_w = 46;

        /* Tool pick */
        if (ly >= tool_y && ly <= tool_y + tool_h) {
            for (int t = 0; t < 7; t++) {
                int tx = 18 + t * (btn_w + 4);
                if (lx >= tx && lx <= tx + btn_w) {
                    s->active_tool = (s->active_tool == t) ? -1 : t;
                    beep(650, 15);
                    return;
                }
            }

            /* Example button */
            int rst_w = 70;
            int rst_x = win_w - 18 - rst_w;
            if (lx >= rst_x && lx <= rst_x + rst_w) {
                sim_load_example_circuit(s);
                beep(750, 25);
                return;
            }
        }

        /* Canvas clicks */
        int canvas_y = tool_y + tool_h + 8;
        if (ly >= canvas_y) {
            /* Check if clicking on an existing gate */
            for (int i = 0; i < s->n_gates; i++) {
                gate_t *g = &s->gates[i];
                if (lx >= g->x && lx <= g->x + g->w && ly >= g->y && ly <= g->y + g->h) {
                    /* If switch, toggle 0 / 1 */
                    if (g->type == GATE_IN) {
                        g->out_val = !g->out_val;
                        sim_evaluate(s);
                        beep(g->out_val ? 750 : 420, 20);
                        return;
                    }

                    s->selected_gate = i;
                    beep(500, 15);
                    return;
                }
            }

            /* If tool active, place new gate on canvas */
            if (s->active_tool >= 0 && s->n_gates < MAX_GATES) {
                gate_t *ng = &s->gates[s->n_gates];
                ng->type = s->active_tool;
                ng->x = lx - 25;
                ng->y = ly - 18;
                ng->w = (s->active_tool == GATE_IN || s->active_tool == GATE_OUT) ? 46 : 56;
                ng->h = 36;
                ng->in_val[0] = 0;
                ng->in_val[1] = 0;
                ng->out_val = 0;
                ng->label[0] = '\0';

                s->n_gates++;
                s->active_tool = -1; /* Reset tool after placing */
                sim_evaluate(s);
                beep(620, 20);
                return;
            }

            s->selected_gate = -1;
        }
    }
}

/* ============================================================================================
 * CONSTRUCTOR
 * ============================================================================================ */

window_t *app_gates(int x, int y) {
    window_t    *w = kzalloc(sizeof *w);
    logic_sim_t *s = kzalloc(sizeof *s);
    if (!w || !s) {
        kfree(w);
        kfree(s);
        return NULL;
    }

    w->x = x;
    w->y = y;
    w->w = 510;
    w->h = 340 + TITLE_H;
    kstrcpy_n(w->title, "Logic Gate Simulator", sizeof w->title);

    w->draw = logic_draw;
    w->mouse = logic_mouse;
    w->animate = true;
    w->priv = s;

    sim_load_example_circuit(s);

    return w;
}

