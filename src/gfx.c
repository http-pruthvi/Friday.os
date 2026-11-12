#include "kernel.h"

extern const uint8_t font8x16[95][16];

fb_t fb;
static volatile uint32_t *hw;
static uint32_t hw_pitch;
static uint32_t scr_w, scr_h;                 /* real screen size (fb.* changes inside surfaces) */
static fb_t saved_fb;
static int  surf_depth;

void gfx_init(volatile uint32_t *hwbase, uint32_t w, uint32_t h, uint32_t pitch_px) {
    hw = hwbase;
    hw_pitch = pitch_px;
    scr_w = w; scr_h = h;
    fb.width = w;
    fb.height = h;
    fb.pitch_px = w;
    fb.base = kmalloc((size_t)w * h * 4);
    if (!fb.base) {
        serial_puts("gfx: back buffer allocation failed\n");
        for (;;) __asm__ volatile ("cli; hlt");
    }
}

/* Present the back buffer.  Writes to the framebuffer are the slow part, so a copy of what is on screen
 * is kept and only the pixels that changed since the last flip are written (row by row, first..last
 * differing pixel).  A still desktop costs almost nothing; a moving window only its own rows. */
static uint32_t *shown;                       /* what the hardware framebuffer currently holds */
static bool shown_ok;
uint64_t flip_px_written, flip_px_total;      /* statistics for the profiler */

void gfx_flip(void) {
    if (!shown) shown = kmalloc((size_t)scr_w * scr_h * 4);
    uint64_t written = 0;
    for (uint32_t y = 0; y < scr_h; y++) {
        uint32_t *src = fb.base + (size_t)y * scr_w;
        volatile uint32_t *dst = hw + (size_t)y * hw_pitch;
        uint32_t first = 0, last = scr_w;
        if (shown && shown_ok) {
            uint32_t *old = shown + (size_t)y * scr_w;
            while (first < scr_w && src[first] == old[first]) first++;
            if (first == scr_w) continue;
            last = scr_w;
            while (last > first && src[last - 1] == old[last - 1]) last--;
        }
        size_t n = (size_t)(last - first) * 4;
        void *d = (void *)(dst + first);
        const void *s = src + first;
        __asm__ volatile ("rep movsb" : "+D"(d), "+S"(s), "+c"(n) : : "memory");
        if (shown) memcpy(shown + (size_t)y * scr_w + first, src + first, (size_t)(last - first) * 4);
        written += last - first;
    }
    shown_ok = shown != NULL;
    flip_px_written += written; flip_px_total += (uint64_t)scr_w * scr_h;
}

/* the cursor (drawn straight into the hardware buffer) was overwritten or moved: nothing to do for the
 * shadow because kernel.c removes it before every flip; forget the shadow only if something else wrote */
void gfx_flip_invalidate(void) { shown_ok = false; }

void gfx_put_pixel(int x, int y, uint32_t color) {
    if (x < 0 || y < 0 || x >= (int)fb.width || y >= (int)fb.height) return;
    fb.base[(size_t)y * fb.width + x] = color;
}

/* optional clip rectangle for text/rect primitives (used by document views); gfx_clip_reset() restores the full screen */
static int clip_x0, clip_y0, clip_x1 = 0x7FFFFFFF, clip_y1 = 0x7FFFFFFF;
void gfx_clip(int x, int y, int w, int h) { clip_x0 = x; clip_y0 = y; clip_x1 = x + w; clip_y1 = y + h; }
void gfx_clip_reset(void) { clip_x0 = clip_y0 = 0; clip_x1 = clip_y1 = 0x7FFFFFFF; }

void gfx_fill_rect(int x, int y, int w, int h, uint32_t color) {
    int x0 = x < clip_x0 ? clip_x0 : x;
    int y0 = y < clip_y0 ? clip_y0 : y;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    int x1 = x + w > (int)fb.width  ? (int)fb.width  : x + w;
    int y1 = y + h > (int)fb.height ? (int)fb.height : y + h;
    if (x1 > clip_x1) x1 = clip_x1;
    if (y1 > clip_y1) y1 = clip_y1;
    for (int yy = y0; yy < y1; yy++) {
        uint32_t *row = fb.base + (size_t)yy * fb.width;
        for (int xx = x0; xx < x1; xx++) row[xx] = color;
    }
}

void gfx_rect_outline(int x, int y, int w, int h, uint32_t c) {
    gfx_fill_rect(x, y, w, 1, c);
    gfx_fill_rect(x, y + h - 1, w, 1, c);
    gfx_fill_rect(x, y, 1, h, c);
    gfx_fill_rect(x + w - 1, y, 1, h, c);
}

void gfx_blit(int x, int y, int w, int h, const uint32_t *src) {
    for (int r = 0; r < h; r++) {
        int yy = y + r;
        if (yy < 0 || yy >= (int)fb.height) continue;
        int sx = 0, dx = x, n = w;
        if (dx < 0) { sx = -dx; n += dx; dx = 0; }
        if (dx + n > (int)fb.width) n = (int)fb.width - dx;
        if (n <= 0) continue;
        void *d = fb.base + (size_t)yy * fb.width + dx;
        const void *s = src + (size_t)r * w + sx;
        size_t bytes = (size_t)n * 4;
        __asm__ volatile ("rep movsb" : "+D"(d), "+S"(s), "+c"(bytes) : : "memory");
    }
}

void gfx_draw_char(int x, int y, char c, uint32_t fg, uint32_t bg) {
    if (c < 32 || c > 126) c = '?';
    const uint8_t *g = font8x16[c - 32];
    for (int r = 0; r < 16; r++) {
        uint8_t bits = g[r];
        for (int q = 0; q < 8; q++) {
            if (bits & (0x80 >> q)) gfx_put_pixel(x + q, y + r, fg);
            else if (bg != GFX_TRANSPARENT) gfx_put_pixel(x + q, y + r, bg);
        }
    }
}

void gfx_draw_text(int x, int y, const char *s, uint32_t fg, uint32_t bg) {
    for (; *s; s++, x += 8) gfx_draw_char(x, y, *s, fg, bg);
}

uint32_t gfx_lerp(uint32_t a, uint32_t b, int t, int max) {
    int ar = (a >> 16) & 255, ag = (a >> 8) & 255, ab = a & 255;
    int br = (b >> 16) & 255, bg = (b >> 8) & 255, bb = b & 255;
    return ((uint32_t)(ar + (br - ar) * t / max) << 16) |
           ((uint32_t)(ag + (bg - ag) * t / max) << 8)  |
            (uint32_t)(ab + (bb - ab) * t / max);
}

void gfx_hw_put(int x, int y, uint32_t color) {
    if (x < 0 || y < 0 || x >= (int)scr_w || y >= (int)scr_h) return;
    hw[(size_t)y * hw_pitch + x] = color;
}

uint32_t gfx_hw_get(int x, int y) {
    if (x < 0 || y < 0 || x >= (int)scr_w || y >= (int)scr_h) return 0;
    return hw[(size_t)y * hw_pitch + x];
}


/* =====================================================================
 *  Design system: alpha, rounded shapes, blur, glass, text
 * ===================================================================== */
static inline uint32_t mix(uint32_t d, uint32_t s, int a) {      /* a: 0..255 = weight of s */
    if (a <= 0) return d;
    if (a >= 255) return s & 0xFFFFFF;
    uint32_t ia = 255 - (uint32_t)a;
    uint32_t r = ((d >> 16) & 255) * ia + ((s >> 16) & 255) * (uint32_t)a + 128;
    uint32_t g = ((d >> 8) & 255)  * ia + ((s >> 8) & 255)  * (uint32_t)a + 128;
    uint32_t b = (d & 255)         * ia + (s & 255)         * (uint32_t)a + 128;
    r = (r + (r >> 8)) >> 8; g = (g + (g >> 8)) >> 8; b = (b + (b >> 8)) >> 8;
    return (r << 16) | (g << 8) | b;
}

uint32_t gfx_px(int x, int y) {
    if (x < 0 || y < 0 || x >= (int)fb.width || y >= (int)fb.height) return 0;
    return fb.base[(size_t)y * fb.width + x];
}

void gfx_blend_px(int x, int y, uint32_t c, int a) {
    if (x < 0 || y < 0 || x >= (int)fb.width || y >= (int)fb.height || a <= 0) return;
    uint32_t *p = &fb.base[(size_t)y * fb.width + x];
    *p = mix(*p, c, a);
}

void gfx_fill_rect_a(int x, int y, int w, int h, uint32_t c, int a) {
    if (a >= 255) { gfx_fill_rect(x, y, w, h, c); return; }
    int x0 = x < clip_x0 ? clip_x0 : x, y0 = y < clip_y0 ? clip_y0 : y;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    int x1 = x + w > (int)fb.width ? (int)fb.width : x + w;
    int y1 = y + h > (int)fb.height ? (int)fb.height : y + h;
    if (x1 > clip_x1) x1 = clip_x1;
    if (y1 > clip_y1) y1 = clip_y1;
    for (int yy = y0; yy < y1; yy++) {
        uint32_t *row = fb.base + (size_t)yy * fb.width;
        for (int xx = x0; xx < x1; xx++) row[xx] = mix(row[xx], c, a);
    }
}

static uint32_t isqrt32(uint32_t v) {
    uint32_t r = 0, bit = 1u << 30;
    while (bit > v) bit >>= 2;
    while (bit) {
        if (v >= r + bit) { v -= r + bit; r = (r >> 1) + bit; } else r >>= 1;
        bit >>= 2;
    }
    return r;
}

/* coverage (0..255) of pixel (i,j) of a top-left corner quadrant with radius r */
static int corner_cov(int r, int i, int j) {
    int dx = 16 * r - (16 * i + 8), dy = 16 * r - (16 * j + 8);
    int d = (int)isqrt32((uint32_t)(dx * dx + dy * dy));
    int c = 16 * r - d + 8;
    if (c <= 0) return 0;
    if (c >= 16) return 255;
    return c * 255 / 16;
}

static inline void put_a(int x, int y, uint32_t c, int a) {
    if (a > 0 && x >= 0 && y >= 0 && x < (int)fb.width && y < (int)fb.height && x >= clip_x0 && x < clip_x1 && y >= clip_y0 && y < clip_y1) {
        uint32_t *p = &fb.base[(size_t)y * fb.width + x];
        *p = mix(*p, c, a);
    }
}

void gfx_rrect_v(int x, int y, int w, int h, int r, uint32_t top, uint32_t bot, int a) {
    if (w <= 0 || h <= 0 || a <= 0) return;
    if (r * 2 > w) r = w / 2;
    if (r * 2 > h) r = h / 2;
    for (int j = 0; j < h; j++) {
        int yy = y + j;
        if (yy < 0 || yy >= (int)fb.height) continue;
        uint32_t c = (top == bot) ? top : gfx_lerp(top, bot, j, h > 1 ? h - 1 : 1);
        int sx = x + (j < r || j >= h - r ? r : 0);
        int ex = x + w - (j < r || j >= h - r ? r : 0);
        if (j < r || j >= h - r) {
            int jj = j < r ? j : h - 1 - j;
            for (int i = 0; i < r; i++) {
                int cov = corner_cov(r, i, jj) * a / 255;
                put_a(x + i, yy, c, cov);
                put_a(x + w - 1 - i, yy, c, cov);
            }
        }
        int cx0 = sx < 0 ? 0 : sx, cx1 = ex > (int)fb.width ? (int)fb.width : ex;
        uint32_t *row = fb.base + (size_t)yy * fb.width;
        if (a >= 255) for (int xx = cx0; xx < cx1; xx++) row[xx] = c;
        else          for (int xx = cx0; xx < cx1; xx++) row[xx] = mix(row[xx], c, a);
    }
}

void gfx_rrect(int x, int y, int w, int h, int r, uint32_t c, int a) { gfx_rrect_v(x, y, w, h, r, c, c, a); }
void gfx_circle(int cx, int cy, int r, uint32_t c, int a) { gfx_rrect(cx - r, cy - r, 2 * r, 2 * r, r, c, a); }

void gfx_rrect_border(int x, int y, int w, int h, int r, uint32_t c, int a) {
    if (w <= 1 || h <= 1 || a <= 0) return;
    if (r * 2 > w) r = w / 2;
    if (r * 2 > h) r = h / 2;
    for (int i = r; i < w - r; i++) { put_a(x + i, y, c, a); put_a(x + i, y + h - 1, c, a); }
    for (int j = r; j < h - r; j++) { put_a(x, y + j, c, a); put_a(x + w - 1, y + j, c, a); }
    for (int j = 0; j < r; j++)
        for (int i = 0; i < r; i++) {
            int dx = 16 * r - (16 * i + 8), dy = 16 * r - (16 * j + 8);
            int d = (int)isqrt32((uint32_t)(dx * dx + dy * dy));
            int cov = 16 - (d > 16 * r - 8 ? d - (16 * r - 8) : (16 * r - 8) - d);
            if (cov <= 0) continue;
            int al = cov * a / 16;
            put_a(x + i, y + j, c, al);           put_a(x + w - 1 - i, y + j, c, al);
            put_a(x + i, y + h - 1 - j, c, al);   put_a(x + w - 1 - i, y + h - 1 - j, c, al);
        }
}

void gfx_shadow(int x, int y, int w, int h, int r, int size, int strength) {
    for (int k = size; k >= 1; k--) {
        int t = size - k + 1;                              /* 1 (outermost) .. size (nearest) */
        int a = strength * t * t / (size * size);
        gfx_rrect_border(x - k, y - k + size / 3, w + 2 * k, h + 2 * k, r + k, 0x000000, a);
    }
}

void gfx_line(int x0, int y0, int x1, int y1, uint32_t c, int t) {
    int dx = x1 > x0 ? x1 - x0 : x0 - x1, dy = y1 > y0 ? y1 - y0 : y0 - y1;
    int sx = x0 < x1 ? 1 : -1, sy = y0 < y1 ? 1 : -1, err = dx - dy;
    for (;;) {
        gfx_fill_rect(x0 - t / 2, y0 - t / 2, t, t, c);
        if (x0 == x1 && y0 == y1) break;
        int e2 = 2 * err;
        if (e2 > -dy) { err -= dy; x0 += sx; }
        if (e2 <  dx) { err += dx; y0 += sy; }
    }
}

/* ---------------- blur (in-place box blur, two passes) ---------------- */
static uint32_t blur_tmp[4096];

static void box_line(uint32_t *p, size_t stride, int n, int r) {
    if (n > 4096) return;
    for (int i = 0; i < n; i++) blur_tmp[i] = p[i * stride];
    int win = 2 * r + 1, sr = 0, sg = 0, sb = 0;
    for (int k = -r; k <= r; k++) {
        uint32_t c = blur_tmp[k < 0 ? 0 : (k >= n ? n - 1 : k)];
        sr += (c >> 16) & 255; sg += (c >> 8) & 255; sb += c & 255;
    }
    int inv = 65536 / win;
    for (int i = 0; i < n; i++) {
        p[i * stride] = ((uint32_t)((sr * inv) >> 16) << 16) | ((uint32_t)((sg * inv) >> 16) << 8) |
                        (uint32_t)((sb * inv) >> 16);
        int a = i + r + 1, b = i - r;
        uint32_t ca = blur_tmp[a >= n ? n - 1 : a], cb = blur_tmp[b < 0 ? 0 : b];
        sr += (int)((ca >> 16) & 255) - (int)((cb >> 16) & 255);
        sg += (int)((ca >> 8) & 255)  - (int)((cb >> 8) & 255);
        sb += (int)(ca & 255)         - (int)(cb & 255);
    }
}

static void blur_raw(int x0, int y0, int x1, int y1, int r) {
    for (int yy = y0; yy < y1; yy++) box_line(fb.base + (size_t)yy * fb.width + x0, 1, x1 - x0, r);
    for (int xx = x0; xx < x1; xx++) box_line(fb.base + (size_t)y0 * fb.width + xx, fb.width, y1 - y0, r);
}

/* Small blurred regions (topbar, dock, notifications) rarely change: remember the blurred result keyed by the
 * rectangle and a checksum of the pixels underneath, so an unchanged background is just a copy. */
#define BC_SLOTS 6
#define BC_MAXPX (2000 * 100)
static struct { int x, y, w, h, r; uint32_t sum; uint32_t *px; } bc[BC_SLOTS];
static int bc_next;

void gfx_blur_region(int x, int y, int w, int h, int r) {
    int x0 = x < 0 ? 0 : x, y0 = y < 0 ? 0 : y;
    int x1 = x + w > (int)fb.width ? (int)fb.width : x + w;
    int y1 = y + h > (int)fb.height ? (int)fb.height : y + h;
    if (x1 <= x0 || y1 <= y0 || r < 1) return;
    int cw = x1 - x0, ch = y1 - y0;
    if (surf_depth != 0 || (size_t)cw * ch > BC_MAXPX) { blur_raw(x0, y0, x1, y1, r); return; }
    uint32_t sum = 2166136261u;
    for (int yy = y0; yy < y1; yy++) {
        const uint32_t *p = fb.base + (size_t)yy * fb.width + x0;
        for (int i = 0; i < cw; i++) sum = (sum ^ p[i]) * 16777619u;
    }
    int slot = -1;
    for (int i = 0; i < BC_SLOTS; i++)
        if (bc[i].px && bc[i].x == x0 && bc[i].y == y0 && bc[i].w == cw && bc[i].h == ch && bc[i].r == r) { slot = i; break; }
    if (slot >= 0 && bc[slot].sum == sum) {
        for (int yy = 0; yy < ch; yy++)
            for (int i = 0; i < cw; i++) fb.base[(size_t)(y0 + yy) * fb.width + x0 + i] = bc[slot].px[(size_t)yy * cw + i];
        return;
    }
    if (slot < 0) { slot = bc_next; bc_next = (bc_next + 1) % BC_SLOTS; }
    blur_raw(x0, y0, x1, y1, r);
    if (!bc[slot].px) bc[slot].px = kmalloc((size_t)BC_MAXPX * 4);
    if (!bc[slot].px) return;
    bc[slot].x = x0; bc[slot].y = y0; bc[slot].w = cw; bc[slot].h = ch; bc[slot].r = r; bc[slot].sum = sum;
    for (int yy = 0; yy < ch; yy++)
        for (int i = 0; i < cw; i++) bc[slot].px[(size_t)yy * cw + i] = fb.base[(size_t)(y0 + yy) * fb.width + x0 + i];
}

void gfx_glass(int x, int y, int w, int h, int r, uint32_t tint, int ta, int blur) {
    if (r > 24) r = 24;
    if (set_reduce_t) { if (ta < 235) ta = 235; blur = 0; }
    if (theme.blur == 0) blur = 0; else if (theme.blur == 2) blur = blur * 3 / 2 + 1;
    static uint32_t sv[4][24 * 24];
    for (int j = 0; j < r; j++)
        for (int i = 0; i < r; i++) {
            sv[0][j * r + i] = gfx_px(x + i, y + j);
            sv[1][j * r + i] = gfx_px(x + w - 1 - i, y + j);
            sv[2][j * r + i] = gfx_px(x + i, y + h - 1 - j);
            sv[3][j * r + i] = gfx_px(x + w - 1 - i, y + h - 1 - j);
        }
    gfx_blur_region(x, y, w, h, blur);
    for (int j = 0; j < r; j++)                              /* put the square corners back */
        for (int i = 0; i < r; i++) {
            int cov = corner_cov(r, i, j);
            if (cov >= 255) continue;
            int px[4] = { x + i, x + w - 1 - i, x + i, x + w - 1 - i };
            int py[4] = { y + j, y + j, y + h - 1 - j, y + h - 1 - j };
            for (int k = 0; k < 4; k++)
                if (px[k] >= 0 && py[k] >= 0 && px[k] < (int)fb.width && py[k] < (int)fb.height)
                    fb.base[(size_t)py[k] * fb.width + px[k]] = mix(sv[k][j * r + i], gfx_px(px[k], py[k]), cov);
        }
    gfx_rrect(x, y, w, h, r, tint, ta);
    gfx_rrect_border(x, y, w, h, r, 0xFFFFFF, 46);
}

/* ---------------- offscreen surfaces ---------------- */
void gfx_surface_push(uint32_t *buf, int w, int h) {
    if (surf_depth++ == 0) saved_fb = fb;
    fb.base = buf; fb.width = (uint32_t)w; fb.height = (uint32_t)h; fb.pitch_px = (uint32_t)w;
}

void gfx_surface_pop(void) {
    if (surf_depth > 0 && --surf_depth == 0) fb = saved_fb;
}

/* copy a w*h surface to the screen with rounded corners (anti-aliased) */
void gfx_blit_round(int x, int y, int w, int h, const uint32_t *src, int r) {
    if (r * 2 > w) r = w / 2;
    if (r * 2 > h) r = h / 2;
    for (int j = 0; j < h; j++) {
        int yy = y + j;
        if (yy < 0 || yy >= (int)fb.height) continue;
        int sx = 0, ex = w;
        if (j < r || j >= h - r) {
            int jj = j < r ? j : h - 1 - j;
            sx = r; ex = w - r;
            for (int i = 0; i < r; i++) {
                int cov = corner_cov(r, i, jj);
                put_a(x + i, yy, src[(size_t)j * w + i], cov);
                put_a(x + w - 1 - i, yy, src[(size_t)j * w + w - 1 - i], cov);
            }
        }
        int dx0 = x + sx, n = ex - sx, so = sx;
        if (dx0 < 0) { so -= dx0; n += dx0; dx0 = 0; }
        if (dx0 + n > (int)fb.width) n = (int)fb.width - dx0;
        if (n <= 0) continue;
        void *d = fb.base + (size_t)yy * fb.width + dx0;
        const void *s = src + (size_t)j * w + so;
        size_t bytes = (size_t)n * 4;
        __asm__ volatile ("rep movsb" : "+D"(d), "+S"(s), "+c"(bytes) : : "memory");
    }
}

/* ---------------- proportional text ---------------- */
/* Settings > font / text size: the apps keep using font_sm..font_big, the choice is applied here */
static const font_t *fmap(const font_t *f) {
    if (!theme.font && !theme.textsize) return f;
    const font_t *inter[5] = { &font_sm, &font_ui, &font_ub, &font_med, &font_big };
    int k = -1;
    for (int i = 0; i < 5; i++) if (f == inter[i]) k = i;
    if (k < 0) return f;
    if (theme.textsize) { static const int up[5] = { 1, 3, 3, 4, 4 }; k = up[k]; }
    return theme.font >= 1 && theme.font <= 3 ? &font_alt[theme.font - 1][k] : inter[k];
}

int gfx_text_w(const font_t *f, const char *s) {
    f = fmap(f);
    int w = 0;
    for (; *s; s++) {
        unsigned char c = (unsigned char)*s;
        w += f->glyphs[(c < 32 || c > 126) ? '?' - 32 : c - 32].adv;
    }
    return w;
}

static int text_raw(const font_t *f, int x, int y, const char *s, uint32_t color) {
    for (; *s; s++) {
        unsigned char c = (unsigned char)*s;
        const glyph_t *g = &f->glyphs[(c < 32 || c > 126) ? '?' - 32 : c - 32];
        const uint8_t *bits = f->bits + g->off;
        for (int j = 0; j < g->h; j++)
            for (int i = 0; i < g->w; i++) {
                int a = bits[j * g->w + i];
                if (a) put_a(x + g->xoff + i, y + g->yoff + j, color, a);
            }
        x += g->adv;
    }
    return x;
}

int gfx_text(const font_t *f, int x, int y, const char *s, uint32_t color) {
    return text_raw(fmap(f), x, y, s, color);
}

void gfx_text_c(const font_t *f, int cx, int y, const char *s, uint32_t color) {
    gfx_text(f, cx - gfx_text_w(f, s) / 2, y, s, color);
}

void gfx_text_shadow(const font_t *f, int x, int y, const char *s, uint32_t color) {
    f = fmap(f);
    int px = x + 1;
    for (const char *p = s; *p; p++) {                      /* soft dark shadow */
        char one[2] = { *p, 0 };
        const glyph_t *g = &f->glyphs[((unsigned char)*p < 32 || (unsigned char)*p > 126) ? '?' - 32 : (unsigned char)*p - 32];
        const uint8_t *bits = f->bits + g->off;
        for (int j = 0; j < g->h; j++)
            for (int i = 0; i < g->w; i++) {
                int a = bits[j * g->w + i];
                if (a) put_a(px + g->xoff + i, y + 1 + g->yoff + j, 0x000000, a * 110 / 255);
            }
        px += g->adv; (void)one;
    }
    text_raw(f, x, y, s, color);
}

int gfx_screen_w(void) { return (int)scr_w; }
int gfx_screen_h(void) { return (int)scr_h; }
