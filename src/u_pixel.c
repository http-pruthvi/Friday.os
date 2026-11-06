/* ============================================================================================
 * u_pixel.c - Pixel Art & Sprite Editor for Friday OS
 * Owned by Pruthvi. Freestanding C, no float, no libc.
 *
 * Features:
 *   1. 16x16 Pixel Canvas with grid overlay and smooth zoom.
 *   2. 16-Color Curated Retro Palette (Pico-8 inspired).
 *   3. Drawing Tools:
 *      - Pencil (freehand draw)
 *      - Eraser
 *      - Fill Bucket (flood-fill BFS)
 *      - Eyedropper (color picker)
 *   4. Live 1x, 2x, 4x Actual Scale Sprite Previews.
 *   5. Presets (Heart, Coin, Smiley, Sword) & Persistence to /U/SPRITE.DAT.
 * ============================================================================================ */

#include "kernel.h"

#define GRID_SZ         16
#define PALETTE_SIZE    16

#define TOOL_PENCIL     0
#define TOOL_ERASER     1
#define TOOL_BUCKET     2
#define TOOL_PICKER     3

static const uint32_t PALETTE[PALETTE_SIZE] = {
    0x00000000, /* 0: Black */
    0x001D2B53, /* 1: Dark Blue */
    0x007E2553, /* 2: Dark Purple */
    0x00008751, /* 3: Dark Green */
    0x00AB5236, /* 4: Brown */
    0x005F574F, /* 5: Dark Gray */
    0x00C2C3C7, /* 6: Light Gray */
    0x00FFF1E8, /* 7: White */
    0x00FF004D, /* 8: Red */
    0x00FFA300, /* 9: Orange */
    0x00FFEC27, /* 10: Yellow */
    0x0000E436, /* 11: Green */
    0x0029ADFF, /* 12: Sky Blue */
    0x0083769C, /* 13: Lavender */
    0x00FF77A8, /* 14: Pink */
    0x00FFCCAA  /* 15: Peach */
};

typedef struct {
    uint8_t pixels[GRID_SZ][GRID_SZ]; /* Palette index 0..15 */

    int current_tool;                 /* TOOL_PENCIL, TOOL_ERASER, etc. */
    int current_color;                /* Palette index */
    bool mouse_drawing;

    /* Status & Persistence */
    bool dirty;
    char status_msg[48];
} pixel_state_t;

/* ---------------- Flood Fill ---------------- */

static void flood_fill(pixel_state_t *s, int start_x, int start_y, uint8_t target_col, uint8_t fill_col) {
    if (target_col == fill_col) return;

    struct { int x, y; } q[GRID_SZ * GRID_SZ + 8];
    int q_head = 0;
    int q_tail = 0;

    q[q_tail++] = (typeof(q[0])){ start_x, start_y };
    s->pixels[start_y][start_x] = fill_col;

    const int dx[4] = { 1, -1, 0, 0 };
    const int dy[4] = { 0, 0, 1, -1 };

    while (q_head < q_tail) {
        int cx = q[q_head].x;
        int cy = q[q_head].y;
        q_head++;

        for (int i = 0; i < 4; i++) {
            int nx = cx + dx[i];
            int ny = cy + dy[i];

            if (nx >= 0 && nx < GRID_SZ && ny >= 0 && ny < GRID_SZ) {
                if (s->pixels[ny][nx] == target_col) {
                    s->pixels[ny][nx] = fill_col;
                    if (q_tail < GRID_SZ * GRID_SZ) {
                        q[q_tail++] = (typeof(q[0])){ nx, ny };
                    }
                }
            }
        }
    }
}

/* ---------------- Presets ---------------- */

static void load_preset_heart(pixel_state_t *s) {
    for (int y = 0; y < GRID_SZ; y++) {
        for (int x = 0; x < GRID_SZ; x++) {
            s->pixels[y][x] = 7; /* White bg */
        }
    }
    const uint16_t heart_rows[16] = {
        0x0000, 0x0000, 0x0660, 0x0FF0, 0x1FF8, 0x3FFC, 0x3FFC, 0x3FFC,
        0x1FF8, 0x0FF0, 0x07E0, 0x03C0, 0x0180, 0x0000, 0x0000, 0x0000
    };
    for (int y = 0; y < 16; y++) {
        uint16_t row = heart_rows[y];
        for (int x = 0; x < 16; x++) {
            if (row & (1 << (15 - x))) s->pixels[y][x] = 8; /* Red */
        }
    }
    kstrcpy_n(s->status_msg, "Preset: Heart", sizeof s->status_msg);
}

static void load_preset_sword(pixel_state_t *s) {
    for (int y = 0; y < GRID_SZ; y++) {
        for (int x = 0; x < GRID_SZ; x++) {
            s->pixels[y][x] = 7;
        }
    }
    /* Simple 8-bit diagonal blade */
    for (int i = 2; i <= 9; i++) {
        s->pixels[i][15 - i] = 12;     /* Sky blue blade */
        s->pixels[i - 1][15 - i] = 6; /* Gray shine */
    }
    s->pixels[10][5] = 10; /* Gold guard */
    s->pixels[10][6] = 10;
    s->pixels[9][5] = 10;
    s->pixels[11][6] = 10;
    s->pixels[11][4] = 4;  /* Brown handle */
    s->pixels[12][3] = 4;
    s->pixels[13][2] = 10; /* Gold pommel */
    kstrcpy_n(s->status_msg, "Preset: Sword", sizeof s->status_msg);
}

static void clear_canvas(pixel_state_t *s) {
    for (int y = 0; y < GRID_SZ; y++) {
        for (int x = 0; x < GRID_SZ; x++) {
            s->pixels[y][x] = 7; /* White */
        }
    }
    kstrcpy_n(s->status_msg, "Canvas cleared", sizeof s->status_msg);
}

/* ---------------- Persistence ---------------- */

static void save_sprite(pixel_state_t *s) {
    if (!fs_ready()) return;
    fs_dirent_t u_ent;
    if (!fs_find(fs_root(), "U", &u_ent) || !u_ent.is_dir) return;

    uint8_t raw[GRID_SZ * GRID_SZ];
    for (int y = 0; y < GRID_SZ; y++) {
        for (int x = 0; x < GRID_SZ; x++) {
            raw[y * GRID_SZ + x] = s->pixels[y][x];
        }
    }

    fs_write_file(u_ent.cluster, "SPRITE.DAT", raw, sizeof raw);
    kstrcpy_n(s->status_msg, "Saved to /U/SPRITE.DAT", sizeof s->status_msg);
    s->dirty = false;
    beep(880, 50);
}

static void load_sprite(pixel_state_t *s) {
    if (!fs_ready()) return;
    fs_dirent_t u_ent, f_ent;
    if (!fs_find(fs_root(), "U", &u_ent) || !u_ent.is_dir) return;
    if (!fs_find(u_ent.cluster, "SPRITE.DAT", &f_ent) || f_ent.is_dir || f_ent.size != sizeof(s->pixels)) {
        load_preset_heart(s);
        return;
    }

    uint8_t raw[GRID_SZ * GRID_SZ];
    fs_read_file(f_ent.cluster, f_ent.size, raw, sizeof raw);
    for (int y = 0; y < GRID_SZ; y++) {
        for (int x = 0; x < GRID_SZ; x++) {
            s->pixels[y][x] = raw[y * GRID_SZ + x] % PALETTE_SIZE;
        }
    }
    kstrcpy_n(s->status_msg, "Loaded /U/SPRITE.DAT", sizeof s->status_msg);
    s->dirty = false;
}

/* ---------------- Rendering ---------------- */

static void draw(window_t *w, int cx, int cy) {
    pixel_state_t *s = (pixel_state_t *)w->priv;
    if (!s) return;

    int win_w = w->w;
    int win_h = w->h - TITLE_H;

    gfx_fill_rect(cx, cy, win_w, win_h, COL_WIN);

    /* --- Toolbar Header --- */
    int top_y = cy + 10;
    gfx_text(&font_ub, cx + 18, top_y + 4, "Pixel Art Studio", COL_INK);

    /* Tools: [Pencil] [Eraser] [Bucket] [Picker] */
    const char *tool_names[4] = { "Pencil", "Eraser", "Bucket", "Picker" };
    int tx = cx + 160;
    for (int i = 0; i < 4; i++) {
        bool sel = (s->current_tool == i);
        uint32_t bg = sel ? COL_BLUE : 0x00E2E5EC;
        uint32_t fg = sel ? 0x00FFFFFF : COL_INK;
        gfx_rrect(tx + i * 62, top_y, 56, 24, 4, bg, 255);
        gfx_text_c(&font_ui, tx + i * 62 + 28, top_y + 4, tool_names[i], fg);
    }

    /* Actions: [Heart] [Sword] [Clear] [Save] */
    int ax = cx + win_w - 220;
    gfx_rrect(ax, top_y, 48, 24, 4, 0x00E2E5EC, 255);
    gfx_text_c(&font_sm, ax + 24, top_y + 4, "Heart", COL_INK);

    gfx_rrect(ax + 52, top_y, 48, 24, 4, 0x00E2E5EC, 255);
    gfx_text_c(&font_sm, ax + 52 + 24, top_y + 4, "Sword", COL_INK);

    gfx_rrect(ax + 104, top_y, 48, 24, 4, 0x00E2E5EC, 255);
    gfx_text_c(&font_sm, ax + 104 + 24, top_y + 4, "Clear", COL_INK);

    gfx_rrect(ax + 156, top_y, 52, 24, 4, 0x0010B981, 255);
    gfx_text_c(&font_ui, ax + 156 + 26, top_y + 4, "Save", 0x00FFFFFF);

    /* --- Drawing Canvas (Left, 320x320 px) --- */
    int cv_x = cx + 20;
    int cv_y = cy + 46;
    int cell_sz = 20; /* 16 x 20 = 320 px */

    gfx_rrect(cv_x - 3, cv_y - 3, GRID_SZ * cell_sz + 6, GRID_SZ * cell_sz + 6, 6, 0x00CBD5E1, 255);

    for (int y = 0; y < GRID_SZ; y++) {
        for (int x = 0; x < GRID_SZ; x++) {
            int px = cv_x + x * cell_sz;
            int py = cv_y + y * cell_sz;
            uint32_t col = PALETTE[s->pixels[y][x]];

            gfx_fill_rect(px, py, cell_sz - 1, cell_sz - 1, col);
        }
    }

    /* --- Right Panel: Palette & Preview --- */
    int rp_x = cv_x + GRID_SZ * cell_sz + 24;
    int rp_y = cy + 46;

    /* 1. Color Palette */
    gfx_text(&font_ub, rp_x, rp_y, "Color Palette", COL_INK);

    int pal_y = rp_y + 24;
    int pal_slot = 32;
    for (int i = 0; i < PALETTE_SIZE; i++) {
        int col_r = i / 8;
        int col_c = i % 8;
        int bx = rp_x + col_c * (pal_slot + 4);
        int by = pal_y + col_r * (pal_slot + 4);

        bool is_cur = (s->current_color == i);
        gfx_rrect(bx, by, pal_slot, pal_slot, 4, PALETTE[i], 255);

        if (is_cur) {
            gfx_rrect_border(bx - 2, by - 2, pal_slot + 4, pal_slot + 4, 6, COL_BLUE, 255);
            gfx_circle(bx + pal_slot / 2, by + pal_slot / 2, 4, 0x00FFFFFF, 255);
        } else {
            gfx_rrect_border(bx, by, pal_slot, pal_slot, 4, 0x00CBD5E1, 200);
        }
    }

    /* 2. Actual Size Previews */
    int prev_y = pal_y + 2 * (pal_slot + 4) + 20;
    gfx_text(&font_ub, rp_x, prev_y, "Live Previews", COL_INK);

    /* 1x Preview (16x16) */
    int p1_x = rp_x;
    int p1_y = prev_y + 24;
    gfx_text(&font_sm, p1_x, p1_y - 2, "1x", 0x0064748B);
    for (int y = 0; y < GRID_SZ; y++) {
        for (int x = 0; x < GRID_SZ; x++) {
            gfx_fill_rect(p1_x + 24 + x, p1_y + y, 1, 1, PALETTE[s->pixels[y][x]]);
        }
    }

    /* 2x Preview (32x32) */
    int p2_x = rp_x + 60;
    gfx_text(&font_sm, p2_x, p1_y - 2, "2x", 0x0064748B);
    for (int y = 0; y < GRID_SZ; y++) {
        for (int x = 0; x < GRID_SZ; x++) {
            gfx_fill_rect(p2_x + 24 + x * 2, p1_y + y * 2, 2, 2, PALETTE[s->pixels[y][x]]);
        }
    }

    /* 4x Preview (64x64) */
    int p4_x = rp_x + 140;
    gfx_text(&font_sm, p4_x, p1_y - 2, "4x", 0x0064748B);
    gfx_rrect(p4_x + 24, p1_y, 64, 64, 4, 0x00FFFFFF, 255);
    gfx_rrect_border(p4_x + 24, p1_y, 64, 64, 4, 0x00E2E8F0, 200);
    for (int y = 0; y < GRID_SZ; y++) {
        for (int x = 0; x < GRID_SZ; x++) {
            gfx_fill_rect(p4_x + 24 + x * 4, p1_y + y * 4, 4, 4, PALETTE[s->pixels[y][x]]);
        }
    }

    /* Footer Status */
    int foot_y = cy + win_h - 18;
    gfx_text(&font_sm, cx + 20, foot_y, s->status_msg[0] ? s->status_msg : "Click/drag on canvas to draw | Palette 0..15", 0x0064748B);
}

/* ---------------- Event Handling ---------------- */

static void pixel_apply_tool(pixel_state_t *s, int gx, int gy) {
    if (gx < 0 || gx >= GRID_SZ || gy < 0 || gy >= GRID_SZ) return;

    if (s->current_tool == TOOL_PENCIL) {
        s->pixels[gy][gx] = (uint8_t)s->current_color;
        s->dirty = true;
    } else if (s->current_tool == TOOL_ERASER) {
        s->pixels[gy][gx] = 7; /* White */
        s->dirty = true;
    } else if (s->current_tool == TOOL_BUCKET) {
        flood_fill(s, gx, gy, s->pixels[gy][gx], (uint8_t)s->current_color);
        s->dirty = true;
    } else if (s->current_tool == TOOL_PICKER) {
        s->current_color = s->pixels[gy][gx];
        s->current_tool = TOOL_PENCIL;
    }
}

static void pixel_mouse(window_t *w, int lx, int ly, int buttons, int ev) {
    (void)buttons;
    pixel_state_t *s = (pixel_state_t *)w->priv;
    if (!s) return;

    int win_w = w->w;
    int top_y = 10;

    if (ev == 1) {
        /* 1. Tool Selection */
        int tx = 160;
        for (int i = 0; i < 4; i++) {
            if (lx >= tx + i * 62 && lx <= tx + i * 62 + 56 && ly >= top_y && ly <= top_y + 24) {
                s->current_tool = i;
                return;
            }
        }

        /* 2. Actions: [Heart] [Sword] [Clear] [Save] */
        int ax = win_w - 220;
        if (lx >= ax && lx <= ax + 48 && ly >= top_y && ly <= top_y + 24) {
            load_preset_heart(s);
            return;
        }
        if (lx >= ax + 52 && lx <= ax + 100 && ly >= top_y && ly <= top_y + 24) {
            load_preset_sword(s);
            return;
        }
        if (lx >= ax + 104 && lx <= ax + 152 && ly >= top_y && ly <= top_y + 24) {
            clear_canvas(s);
            return;
        }
        if (lx >= ax + 156 && lx <= ax + 208 && ly >= top_y && ly <= top_y + 24) {
            save_sprite(s);
            return;
        }

        /* 3. Palette Click */
        int cv_x = 20;
        int rp_x = cv_x + GRID_SZ * 20 + 24;
        int pal_y = 46 + 24;
        int pal_slot = 32;

        for (int i = 0; i < PALETTE_SIZE; i++) {
            int col_r = i / 8;
            int col_c = i % 8;
            int bx = rp_x + col_c * (pal_slot + 4);
            int by = pal_y + col_r * (pal_slot + 4);

            if (lx >= bx && lx <= bx + pal_slot && ly >= by && ly <= by + pal_slot) {
                s->current_color = i;
                return;
            }
        }
    }

    /* 4. Canvas Drawing (support drag when mouse is pressed) */
    int cv_x = 20;
    int cv_y = 46;
    int cell_sz = 20;

    if (ev == 1) s->mouse_drawing = true;
    else if (ev == 2) s->mouse_drawing = false;

    if (s->mouse_drawing && (ev == 0 || ev == 1)) {
        if (lx >= cv_x && lx < cv_x + GRID_SZ * cell_sz &&
            ly >= cv_y && ly < cv_y + GRID_SZ * cell_sz) {
            int gx = (lx - cv_x) / cell_sz;
            int gy = (ly - cv_y) / cell_sz;
            pixel_apply_tool(s, gx, gy);
        }
    }
}

static void pixel_key(window_t *w, int ch) {
    pixel_state_t *s = (pixel_state_t *)w->priv;
    if (!s) return;

    if (ch == 'p' || ch == 'P') s->current_tool = TOOL_PENCIL;
    else if (ch == 'e' || ch == 'E') s->current_tool = TOOL_ERASER;
    else if (ch == 'b' || ch == 'B') s->current_tool = TOOL_BUCKET;
    else if (ch == 'i' || ch == 'I') s->current_tool = TOOL_PICKER;
    else if (ch == 'c' || ch == 'C') clear_canvas(s);
    else if (ch >= '0' && ch <= '9') s->current_color = ch - '0';
}

static void destroy(window_t *w) {
    if (w->priv) {
        kfree(w->priv);
        w->priv = NULL;
    }
}

window_t *app_pixel(int x, int y) {
    window_t *w = kzalloc(sizeof(window_t));
    if (!w) return NULL;

    pixel_state_t *s = kzalloc(sizeof(pixel_state_t));
    if (!s) {
        kfree(w);
        return NULL;
    }

    w->x = x;
    w->y = y;
    w->w = 680;
    w->h = 420;
    kstrcpy_n(w->title, "Pixel Art", sizeof w->title);

    w->draw = draw;
    w->mouse = pixel_mouse;
    w->key = pixel_key;
    w->destroy = destroy;
    w->priv = s;

    s->current_tool = TOOL_PENCIL;
    s->current_color = 8; /* Red default */

    load_sprite(s);

    return w;
}
