/* ============================================================================================
 * u_plot.c - Function & Math Curve Plotter for Friday OS
 * Owned by Pruthvi. Freestanding C, no float, no libc.
 *
 * Features:
 *   1. 2D Cartesian Coordinate System:
 *      - X and Y axes with origin (0, 0), grid lines, tick labels
 *      - Pure fixed-point integer math (1000 = 1.000)
 *   2. Function Presets:
 *      - Parabola: y = x^2 / 4
 *      - Cubic: y = (x^3 - 4x) / 4
 *      - Sine Wave: y = sin(x)
 *      - Cosine Wave: y = cos(x)
 *      - Wave Harmonic: y = sin(x) + sin(2x) / 2
 *      - Damped Oscillator: y = sin(2x) / (1 + x^2 / 8)
 *      - Bell Curve (Gaussian/Lorentzian): y = 4 / (1 + x^2 / 2)
 *   3. Interactive Features:
 *      - Zoom In / Zoom Out / Reset Origin
 *      - Mouse crosshair inspection showing exact (x, y) coordinates
 * ============================================================================================ */

#include "kernel.h"

#define SCALE_UNIT    1000   /* 1.0 in fixed-point */

#define FUNC_PARABOLA 0
#define FUNC_CUBIC    1
#define FUNC_SIN      2
#define FUNC_COS      3
#define FUNC_HARMONIC 4
#define FUNC_DAMPED   5
#define FUNC_BELL     6

typedef struct {
    int current_func;

    /* Viewport transform */
    int origin_x;         /* Screen pixel x of (0, 0) relative to plot area */
    int origin_y;         /* Screen pixel y of (0, 0) relative to plot area */
    int zoom_level;       /* Pixels per 1.0 unit (default 40 px) */

    /* Mouse inspection */
    int mouse_px;
    int mouse_py;
    bool mouse_in_plot;

    /* Custom polynomial coefficient modifiers */
    int param_a;          /* e.g. amplitude or slope (scaled 1000 = 1.0) */
} plot_state_t;

/* ---------------- Fixed-Point Math ---------------- */

/* Integer absolute value */
static int iabs(int v) {
    return v < 0 ? -v : v;
}

/*
 * Integer Sine via Bhaskara I formula (pure integer arithmetic).
 * Input: deg (degrees, can be negative or > 360)
 * Output: scaled by 1000 (i.e. -1000 to +1000)
 */
static int isin_deg(int deg) {
    deg = deg % 360;
    if (deg < 0) deg += 360;

    int sign = 1;
    if (deg >= 180) {
        sign = -1;
        deg -= 180;
    }

    if (deg == 0 || deg == 180) return 0;
    if (deg == 90) return sign * 1000;

    /* Bhaskara I: 4*x*(180 - x) / (40500 - x*(180 - x)) */
    int64_t num = 4LL * deg * (180 - deg);
    int64_t den = 40500LL - (int64_t)deg * (180 - deg);
    if (den == 0) return sign * 1000;

    int64_t val = (num * 1000LL) / den;
    return (int)(sign * val);
}

static int icos_deg(int deg) {
    return isin_deg(deg + 90);
}

/*
 * Evaluate y for a given x (both in fixed-point units, where 1000 = 1.0)
 * Returns y in fixed-point units (1000 = 1.0)
 */
static int eval_function(plot_state_t *s, int x_fp) {
    int64_t x = x_fp;

    switch (s->current_func) {
        case FUNC_PARABOLA: {
            /* y = x^2 / 4 */
            int64_t y = (x * x) / (4LL * SCALE_UNIT);
            return (int)y;
        }

        case FUNC_CUBIC: {
            /* y = (x^3 - 4*x) / 4 */
            int64_t x2 = (x * x) / SCALE_UNIT;
            int64_t x3 = (x2 * x) / SCALE_UNIT;
            int64_t y = (x3 - 4LL * x) / 4LL;
            return (int)y;
        }

        case FUNC_SIN: {
            /* Convert x_fp (rad/scaled) to degrees: deg = x * 180 / 3142 */
            int deg = (int)((x * 180LL) / 3142LL);
            return isin_deg(deg);
        }

        case FUNC_COS: {
            int deg = (int)((x * 180LL) / 3142LL);
            return icos_deg(deg);
        }

        case FUNC_HARMONIC: {
            /* y = sin(x) + sin(2x) / 2 */
            int deg1 = (int)((x * 180LL) / 3142LL);
            int deg2 = (int)((2LL * x * 180LL) / 3142LL);
            int y1 = isin_deg(deg1);
            int y2 = isin_deg(deg2) / 2;
            return y1 + y2;
        }

        case FUNC_DAMPED: {
            /* y = sin(2x) / (1 + x^2 / 8) */
            int deg = (int)((2LL * x * 180LL) / 3142LL);
            int64_t s_val = isin_deg(deg);
            int64_t den = SCALE_UNIT + (x * x) / (8LL * SCALE_UNIT);
            if (den == 0) den = 1;
            return (int)((s_val * SCALE_UNIT) / den);
        }

        case FUNC_BELL: {
            /* y = 3 / (1 + x^2 / 2) */
            int64_t den = SCALE_UNIT + (x * x) / (2LL * SCALE_UNIT);
            if (den == 0) den = 1;
            return (int)((3000LL * SCALE_UNIT) / den);
        }

        default:
            return 0;
    }
}

/* ---------------- Rendering ---------------- */

static void draw_plot(window_t *w, int cx, int cy) {
    plot_state_t *s = (plot_state_t *)w->priv;
    if (!s) return;

    int win_w = w->w;
    int win_h = w->h - TITLE_H;

    gfx_fill_rect(cx, cy, win_w, win_h, COL_WIN);

    /* --- Top Controls Toolbar --- */
    int top_y = cy + 10;
    gfx_text(&font_ub, cx + 18, top_y + 4, "Function Plotter", COL_INK);

    /* Preset Buttons */
    const char *f_names[7] = {
        "x^2 / 4", "Cubic", "sin(x)", "cos(x)", "Harmonic", "Damped", "Bell"
    };
    int btn_w = 64;
    int btn_h = 24;
    int bx = cx + 155;

    for (int i = 0; i < 7; i++) {
        bool sel = (s->current_func == i);
        uint32_t bg = sel ? COL_BLUE : 0x00E2E5EC;
        uint32_t fg = sel ? 0x00FFFFFF : COL_INK;
        gfx_rrect(bx, top_y, btn_w, btn_h, 4, bg, 255);
        gfx_text_c(&font_sm, bx + btn_w / 2, top_y + 4, f_names[i], fg);
        bx += btn_w + 6;
    }

    /* Zoom & Reset Buttons */
    int zx = cx + win_w - 110;
    gfx_rrect(zx, top_y, 26, btn_h, 4, 0x00E2E5EC, 255);
    gfx_text_c(&font_ui, zx + 13, top_y + 3, "+", COL_INK);

    gfx_rrect(zx + 32, top_y, 26, btn_h, 4, 0x00E2E5EC, 255);
    gfx_text_c(&font_ui, zx + 45, top_y + 3, "-", COL_INK);

    gfx_rrect(zx + 64, top_y, 36, btn_h, 4, 0x00E2E5EC, 255);
    gfx_text_c(&font_sm, zx + 82, top_y + 4, "Reset", COL_INK);

    /* --- Plot Arena --- */
    int plot_x = cx + 18;
    int plot_y = cy + 46;
    int plot_w = win_w - 36;
    int plot_h = win_h - 76;

    gfx_rrect(plot_x, plot_y, plot_w, plot_h, 8, 0x00FFFFFF, 255);
    gfx_rrect_border(plot_x, plot_y, plot_w, plot_h, 8, COL_LINE, 200);

    int ox = plot_x + s->origin_x;
    int oy = plot_y + s->origin_y;
    int zoom = s->zoom_level;
    if (zoom < 10) zoom = 10;

    /* Grid Lines & Number Ticks */
    /* Vertical grid lines (X steps) */
    for (int gx = ox; gx < plot_x + plot_w; gx += zoom) {
        if (gx > plot_x) gfx_line(gx, plot_y + 2, gx, plot_y + plot_h - 2, 0x00F1F5F9, 1);
    }
    for (int gx = ox; gx > plot_x; gx -= zoom) {
        if (gx < plot_x + plot_w) gfx_line(gx, plot_y + 2, gx, plot_y + plot_h - 2, 0x00F1F5F9, 1);
    }

    /* Horizontal grid lines (Y steps) */
    for (int gy = oy; gy < plot_y + plot_h; gy += zoom) {
        if (gy > plot_y) gfx_line(plot_x + 2, gy, plot_x + plot_w - 2, gy, 0x00F1F5F9, 1);
    }
    for (int gy = oy; gy > plot_y; gy -= zoom) {
        if (gy < plot_y + plot_h) gfx_line(plot_x + 2, gy, plot_x + plot_w - 2, gy, 0x00F1F5F9, 1);
    }

    /* Main Axes */
    if (oy >= plot_y && oy <= plot_y + plot_h) {
        gfx_line(plot_x + 2, oy, plot_x + plot_w - 2, oy, 0x0094A3B8, 2);
    }
    if (ox >= plot_x && ox <= plot_x + plot_w) {
        gfx_line(ox, plot_y + 2, ox, plot_y + plot_h - 2, 0x0094A3B8, 2);
    }

    /* Axis Tick Labels */
    char tbuf[16];
    /* X Ticks */
    int step_units = 1;
    if (zoom < 25) step_units = 2;
    for (int u = -15; u <= 15; u += step_units) {
        if (u == 0) continue;
        int tx = ox + u * zoom;
        if (tx >= plot_x + 10 && tx <= plot_x + plot_w - 20) {
            gfx_line(tx, oy - 3, tx, oy + 3, 0x0064748B, 1);
            ksnprintf(tbuf, sizeof tbuf, "%d", u);
            gfx_text_c(&font_sm, tx, oy + 5, tbuf, 0x0064748B);
        }
    }
    /* Y Ticks */
    for (int u = -10; u <= 10; u += step_units) {
        if (u == 0) continue;
        int ty = oy - u * zoom;
        if (ty >= plot_y + 10 && ty <= plot_y + plot_h - 15) {
            gfx_line(ox - 3, ty, ox + 3, ty, 0x0064748B, 1);
            ksnprintf(tbuf, sizeof tbuf, "%d", u);
            gfx_text(&font_sm, ox + 6, ty - 6, tbuf, 0x0064748B);
        }
    }

    /* --- Plot Curve --- */
    int prev_sx = -1;
    int prev_sy = -1;

    for (int px = 0; px < plot_w; px += 2) {
        int screen_x = plot_x + px;
        /* Calculate fixed-point x: x_fp = (px - origin_x) * 1000 / zoom */
        int x_diff = px - s->origin_x;
        int x_fp = (x_diff * SCALE_UNIT) / zoom;

        int y_fp = eval_function(s, x_fp);

        /* Map y_fp back to screen y: y_diff = y_fp * zoom / 1000 */
        int y_diff = (y_fp * zoom) / SCALE_UNIT;
        int screen_y = oy - y_diff;

        /* Clamp to plot boundary */
        if (prev_sx >= 0) {
            /* Only draw segment if at least partially inside */
            if ((prev_sy >= plot_y && prev_sy <= plot_y + plot_h) ||
                (screen_y >= plot_y && screen_y <= plot_y + plot_h)) {
                int y1 = prev_sy;
                int y2 = screen_y;
                if (y1 < plot_y) y1 = plot_y;
                if (y1 > plot_y + plot_h) y1 = plot_y + plot_h;
                if (y2 < plot_y) y2 = plot_y;
                if (y2 > plot_y + plot_h) y2 = plot_y + plot_h;

                gfx_line(prev_sx, y1, screen_x, y2, COL_BLUE, 2);
            }
        }

        prev_sx = screen_x;
        prev_sy = screen_y;
    }

    /* --- Crosshair Inspection --- */
    if (s->mouse_in_plot) {
        int mx = s->mouse_px;
        int my = s->mouse_py;

        if (mx >= plot_x && mx <= plot_x + plot_w && my >= plot_y && my <= plot_y + plot_h) {
            /* Vertical line */
            gfx_line(mx, plot_y + 2, mx, plot_y + plot_h - 2, 0x00CBD5E1, 1);

            int x_diff = mx - ox;
            int x_fp = (x_diff * SCALE_UNIT) / zoom;
            int y_fp = eval_function(s, x_fp);
            int curve_sy = oy - (y_fp * zoom) / SCALE_UNIT;

            if (curve_sy >= plot_y && curve_sy <= plot_y + plot_h) {
                gfx_circle(mx, curve_sy, 4, 0x00EF4444, 255);
            }

            /* Tooltip Pill */
            char pill[48];
            int x_int = x_fp / 1000;
            int x_dec = iabs(x_fp % 1000) / 10;
            int y_int = y_fp / 1000;
            int y_dec = iabs(y_fp % 1000) / 10;

            ksnprintf(pill, sizeof pill, "x: %d.%02d  y: %d.%02d", x_int, x_dec, y_int, y_dec);

            int pill_w = 140;
            int pill_h = 22;
            int pill_x = mx + 12;
            if (pill_x + pill_w > plot_x + plot_w - 10) pill_x = mx - pill_w - 12;
            int pill_y = curve_sy - 28;
            if (pill_y < plot_y + 10) pill_y = curve_sy + 12;

            gfx_shadow(pill_x, pill_y, pill_w, pill_h, 4, 2, 20);
            gfx_rrect(pill_x, pill_y, pill_w, pill_h, 4, 0x001E293B, 240);
            gfx_text_c(&font_sm, pill_x + pill_w / 2, pill_y + 4, pill, 0x00FFFFFF);
        }
    }

    /* --- Footer Status / Formula Info --- */
    int foot_y = cy + win_h - 22;
    const char *formulas[7] = {
        "Formula: y = x^2 / 4",
        "Formula: y = (x^3 - 4x) / 4",
        "Formula: y = sin(x)  (periodic in 2*pi)",
        "Formula: y = cos(x)",
        "Formula: y = sin(x) + sin(2x) / 2",
        "Formula: y = sin(2x) / (1 + x^2 / 8)",
        "Formula: y = 3 / (1 + x^2 / 2)  [Gaussian/Lorentzian]"
    };
    gfx_text(&font_ui, cx + 20, foot_y, formulas[s->current_func], COL_INK);

    char z_info[32];
    ksnprintf(z_info, sizeof z_info, "Scale: %d px/unit", zoom);
    gfx_text(&font_sm, cx + win_w - 120, foot_y + 2, z_info, 0x0064748B);
}

/* ---------------- Event Handlers ---------------- */

static void plot_mouse(window_t *w, int lx, int ly, int buttons, int ev) {
    (void)buttons;
    plot_state_t *s = (plot_state_t *)w->priv;
    if (!s) return;

    int win_w = w->w;
    int top_y = 10;
    int btn_h = 24;

    /* Preset Clicks */
    int bx = 155;
    int btn_w = 64;
    for (int i = 0; i < 7; i++) {
        if (ev == 1 && lx >= bx && lx <= bx + btn_w && ly >= top_y && ly <= top_y + btn_h) {
            s->current_func = i;
            return;
        }
        bx += btn_w + 6;
    }

    /* Zoom & Reset Clicks */
    int zx = win_w - 110;
    if (ev == 1 && ly >= top_y && ly <= top_y + btn_h) {
        if (lx >= zx && lx <= zx + 26) {
            /* Zoom In */
            s->zoom_level += 8;
            if (s->zoom_level > 120) s->zoom_level = 120;
            return;
        }
        if (lx >= zx + 32 && lx <= zx + 58) {
            /* Zoom Out */
            s->zoom_level -= 8;
            if (s->zoom_level < 14) s->zoom_level = 14;
            return;
        }
        if (lx >= zx + 64 && lx <= zx + 100) {
            /* Reset */
            s->zoom_level = 42;
            s->origin_x = (win_w - 36) / 2;
            s->origin_y = (w->h - TITLE_H - 76) / 2;
            return;
        }
    }

    /* Mouse motion inside plot area */
    int plot_x = 18;
    int plot_y = 46;
    int plot_w = win_w - 36;
    int plot_h = w->h - TITLE_H - 76;

    if (lx >= plot_x && lx <= plot_x + plot_w && ly >= plot_y && ly <= plot_y + plot_h) {
        s->mouse_px = lx;
        s->mouse_py = ly;
        s->mouse_in_plot = true;
    } else {
        s->mouse_in_plot = false;
    }
}

static void plot_wheel(window_t *w, int dz) {
    plot_state_t *s = (plot_state_t *)w->priv;
    if (!s) return;

    if (dz < 0) {
        s->zoom_level += 6;
        if (s->zoom_level > 120) s->zoom_level = 120;
    } else {
        s->zoom_level -= 6;
        if (s->zoom_level < 14) s->zoom_level = 14;
    }
}

static void plot_key(window_t *w, int ch) {
    plot_state_t *s = (plot_state_t *)w->priv;
    if (!s) return;

    if (ch == '+' || ch == '=') {
        s->zoom_level += 8;
        if (s->zoom_level > 120) s->zoom_level = 120;
    } else if (ch == '-' || ch == '_') {
        s->zoom_level -= 8;
        if (s->zoom_level < 14) s->zoom_level = 14;
    } else if (ch == KEY_LEFT) {
        s->origin_x += 20;
    } else if (ch == KEY_RIGHT) {
        s->origin_x -= 20;
    } else if (ch == KEY_UP) {
        s->origin_y += 20;
    } else if (ch == KEY_DOWN) {
        s->origin_y -= 20;
    } else if (ch == 'r' || ch == 'R') {
        s->zoom_level = 42;
        s->origin_x = (w->w - 36) / 2;
        s->origin_y = (w->h - TITLE_H - 76) / 2;
    } else if (ch >= '1' && ch <= '7') {
        s->current_func = ch - '1';
    }
}

static void destroy(window_t *w) {
    if (w->priv) {
        kfree(w->priv);
        w->priv = NULL;
    }
}

window_t *app_plot(int x, int y) {
    window_t *w = kzalloc(sizeof(window_t));
    if (!w) return NULL;

    plot_state_t *s = kzalloc(sizeof(plot_state_t));
    if (!s) {
        kfree(w);
        return NULL;
    }

    w->x = x;
    w->y = y;
    w->w = 680;
    w->h = 460;
    kstrcpy_n(w->title, "Function Plotter", sizeof w->title);

    w->draw = draw_plot;
    w->mouse = plot_mouse;
    w->wheel = plot_wheel;
    w->key = plot_key;
    w->destroy = destroy;
    w->priv = s;

    /* Initialize Origin to center of plot viewport */
    s->current_func = FUNC_PARABOLA;
    s->zoom_level = 42;
    s->origin_x = (w->w - 36) / 2;
    s->origin_y = (w->h - TITLE_H - 76) / 2;
    s->param_a = SCALE_UNIT;

    return w;
}
