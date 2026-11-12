#include "kernel.h"
#include "image.h"

/* Wallpapers: original anime-style scenes drawn with code (no copyrighted characters) + your own
   pictures from /PICS (PNG/JPG/BMP). Everything draws into fb.base (desk.c swaps that to its scene). */

const char *const wp_names[WP_COUNT] = { "Depth", "Aurora", "Sakura", "Night city", "Sunset", "Starry sky", "My picture" };

static uint32_t rs = 12345;
static uint32_t rnd(void) { rs = rs * 1664525u + 1013904223u; return rs >> 8; }
static int rr(int n) { return n > 0 ? (int)(rnd() % (uint32_t)n) : 0; }
static int W, H;

static int sn(int p) {                                    /* sine, p = 0..1023 per turn, result -512..512 */
    p &= 1023;
    int h = p & 511, v = h * (512 - h) * 4 / 512;
    return p < 512 ? v : -v;
}

static void vgrad(int y0, int y1, uint32_t a, uint32_t b) {
    if (y1 <= y0) return;
    for (int y = y0; y < y1 && y < H; y++) gfx_fill_rect(0, y, W, 1, gfx_lerp(a, b, y - y0, y1 - y0));
}

static void halo(int cx, int cy, int r, uint32_t col, int amax) {
    for (int k = 6; k >= 1; k--) gfx_circle(cx, cy, r + k * r / 3, col, amax * (7 - k) / 7 / 3);
}

static void hills(int base, int amp, int per, int ph, uint32_t col) {
    for (int x = 0; x < W; x++) {
        int y = base - (sn(x * 1024 / per + ph) * amp / 512 + sn(x * 3072 / per + ph * 3) * amp / 4 / 512);
        if (y < H) gfx_fill_rect(x, y, 1, H - y, col);
    }
}

static void stars(int n, int ymax, int bright) {
    for (int i = 0; i < n; i++) {
        int x = rr(W), y = rr(ymax), a = 60 + rr(160);
        gfx_blend_px(x, y, 0x00FFFFFF, a);
        if (rr(100) < bright) { gfx_blend_px(x + 1, y, 0x00FFFFFF, a / 2); gfx_blend_px(x, y + 1, 0x00FFFFFF, a / 2);
                                gfx_blend_px(x - 1, y, 0x00FFFFFF, a / 3); gfx_blend_px(x, y - 1, 0x00FFFFFF, a / 3); }
    }
}

static void blossom(int x, int y, int r) {
    static const uint32_t pk[3] = { 0x00FFB7D0, 0x00FF9EC0, 0x00FFD3E2 };
    for (int i = 0; i < 7; i++) gfx_circle(x + rr(r * 2) - r, y + rr(r * 2) - r, 3 + rr(5), pk[rr(3)], 190);
}

static void branch(int x0, int y0, int len, int ang, int th, int depth) {
    int x1 = x0 + len * sn(ang + 256) / 512, y1 = y0 - len * sn(ang) / 512;
    gfx_line(x0, y0, x1, y1, 0x00301828, th);
    if (depth <= 0) { blossom(x1, y1, 26); return; }
    branch(x1, y1, len * 7 / 10, ang + 60 + rr(40), th > 1 ? th - 1 : 1, depth - 1);
    branch(x1, y1, len * 7 / 10, ang - 60 - rr(40), th > 1 ? th - 1 : 1, depth - 1);
    if (depth > 2) blossom(x1, y1, 18);
}

static void scene_sakura(void) {
    int hz = H * 70 / 100;
    vgrad(0, hz, 0x007A6FC4, 0x00F7B6D2);
    vgrad(hz, H, 0x00F7B6D2, 0x00FFE3E8);
    int mx = W * 70 / 100, my = H * 26 / 100, mr = H * 12 / 100;
    halo(mx, my, mr, 0x00FFF2E0, 200);
    gfx_circle(mx, my, mr, 0x00FFF6EA, 255);
    hills(hz - H / 20, H / 14, W / 2, 20, 0x00B48CC8);
    hills(hz + H / 30, H / 12, W / 3, 300, 0x008C6BB0);
    hills(H * 88 / 100, H / 18, W / 4, 90, 0x004A3C7A);
    rs = 777;
    int tx = W * 12 / 100, ty = H;
    gfx_line(tx, ty, tx + 20, H * 62 / 100, 0x00301828, 22);
    branch(tx + 20, H * 62 / 100, H * 22 / 100, 300, 10, 4);
    branch(tx + 12, H * 74 / 100, H * 18 / 100, 160, 8, 3);
    branch(tx + 18, H * 66 / 100, H * 20 / 100, 380, 7, 3);
    for (int i = 0; i < 120; i++) {                                   /* falling petals */
        int x = rr(W), y = rr(H), r = 1 + rr(3);
        gfx_circle(x, y, r, i % 3 ? 0x00FFD3E2 : 0x00FFFFFF, 150);
        gfx_circle(x + r, y - 1, r, 0x00FFB7D0, 120);
    }
}

static void scene_city(void) {
    int hz = H * 78 / 100;
    vgrad(0, hz, 0x000B0B2E, 0x00E0509A);
    vgrad(0, hz * 55 / 100, 0x00060620, 0x002A1458);
    rs = 4242;
    stars(180, hz * 55 / 100, 20);
    int mx = W * 78 / 100, my = H * 22 / 100, mr = H * 8 / 100;
    halo(mx, my, mr, 0x00FFD6F0, 180);
    gfx_circle(mx, my, mr, 0x00FFF0F8, 255);
    for (int layer = 0; layer < 3; layer++) {
        uint32_t body = layer == 0 ? 0x002A1A56 : layer == 1 ? 0x001A1040 : 0x000C0826;
        int x = -rr(30), minh = H * (24 - layer * 5) / 100, maxh = H * (50 - layer * 8) / 100;
        while (x < W) {
            int bw = 34 + rr(60) + layer * 10, bh = minh + rr(maxh - minh);
            int by = H - bh - (layer == 2 ? 0 : H / 16 - layer * H / 40);
            gfx_fill_rect(x, by, bw, H - by, body);
            if (rr(4) == 0) gfx_fill_rect(x + bw / 2, by - 18, 2, 18, body);         /* antenna */
            if (layer > 0)
                for (int wy = by + 10; wy < H - 14; wy += 14)
                    for (int wx = x + 6; wx < x + bw - 8; wx += 12) {
                        int r = rr(100);
                        if (r < 22) gfx_fill_rect(wx, wy, 5, 7, 0x00FFD66B);
                        else if (r < 29) gfx_fill_rect(wx, wy, 5, 7, 0x006EE7FF);
                        else if (r < 34) gfx_fill_rect(wx, wy, 5, 7, 0x00FF6BC6);
                    }
            x += bw + 2 + rr(8);
        }
    }
    int sx = W * 40 / 100, sy = H * 36 / 100;                                         /* neon sign glow */
    for (int k = 6; k >= 1; k--) gfx_rrect(sx - k * 3, sy - k * 3, 120 + k * 6, 30 + k * 6, 8 + k, 0x00FF3FA4, 14);
    gfx_rrect(sx, sy, 120, 30, 6, 0x00FF7CC8, 255);
    gfx_rrect(sx + 4, sy + 4, 112, 22, 4, 0x00330A28, 255);
}

static void scene_sunset(void) {
    int hz = H * 62 / 100;
    vgrad(0, hz, 0x003A1C71, 0x00FFAF7B);
    vgrad(hz, H, 0x00FF9A6B, 0x002A1A4D);
    int sx = W * 50 / 100, sr = H * 11 / 100;
    halo(sx, hz - sr / 2, sr, 0x00FFE6B0, 230);
    gfx_circle(sx, hz - sr / 2, sr, 0x00FFF1CF, 255);
    rs = 99;
    for (int i = 0; i < 9; i++) {                                                     /* streak clouds */
        int cy = H * (10 + i * 5) / 100, cw = W / 6 + rr(W / 5), cx = rr(W);
        gfx_rrect(cx, cy, cw, 6 + rr(8), 6, i % 2 ? 0x00FFC2A8 : 0x00D98AC0, 110);
    }
    gfx_fill_rect(0, hz, W, 2, 0x00FFD9A8);
    for (int i = 0; i < 36; i++) {                                                    /* water glints */
        int y = hz + 6 + i * (H - hz) / 38, hw = sr * 3 / 2 - i * 3 + rr(20);
        if (hw < 8) hw = 8;
        gfx_rrect(sx - hw / 2 + rr(20) - 10, y, hw, 3, 1, 0x00FFE0B0, 200 - i * 4 > 40 ? 200 - i * 4 : 40);
    }
    gfx_rrect(W * 72 / 100, hz - 7, W / 7, 9, 4, 0x00382458, 255);                    /* far island */
    gfx_rrect(W * 76 / 100, hz - 13, W / 16, 8, 4, 0x00382458, 255);
    for (int i = 0; i < 5; i++) {                                                     /* birds */
        int bx = W * 20 / 100 + i * 34, by = H * 24 / 100 + (i % 2) * 14;
        gfx_line(bx - 8, by - 4, bx, by, 0x00301840, 2); gfx_line(bx, by, bx + 8, by - 4, 0x00301840, 2);
    }
}

static void pine(int x, int base, int h, uint32_t col) {
    for (int i = 0; i < 4; i++) {
        int y = base - h + i * h / 5, hw = h / 8 + i * h / 9;
        for (int r = 0; r < h / 3; r++) gfx_fill_rect(x - hw * r / (h / 3) , y + r, hw * r / (h / 3) * 2 + 1, 1, col);
    }
    gfx_fill_rect(x - 1, base - h / 6, 3, h / 6, col);
}

static void scene_stars(void) {
    int hz = H * 82 / 100;
    vgrad(0, hz, 0x00050818, 0x004B3B8F);
    vgrad(hz, H, 0x004B3B8F, 0x00050818);
    rs = 2024;
    for (int i = 0; i < 26; i++) {                                                    /* milky way band */
        int t = i * W * 12 / 10 / 26 - W / 10, x = t, y = H * 55 / 100 - t * 45 / 100;
        halo(x, y, H / 22 + rr(H / 30), 0x00A9B8FF, 90);
    }
    stars(420, hz, 18);
    for (int i = 0; i < 6; i++) { int x = rr(W), y = rr(hz * 6 / 10); gfx_circle(x, y, 2, 0x00FFFFFF, 255);
        gfx_line(x - 7, y, x + 7, y, 0x00FFFFFF, 1); gfx_line(x, y - 7, x, y + 7, 0x00FFFFFF, 1); }
    for (int k = 0; k < 40; k++) gfx_blend_px(W * 70 / 100 - k * 4, H * 14 / 100 + k * 2, 0x00FFFFFF, 255 - k * 6);   /* shooting star */
    hills(hz, H / 14, W / 2, 10, 0x0008091C);
    hills(H * 94 / 100, H / 22, W / 3, 200, 0x0004050E);
    pine(W * 14 / 100, H * 90 / 100, H * 22 / 100, 0x0004050E);
    pine(W * 19 / 100, H * 92 / 100, H * 16 / 100, 0x0004050E);
    pine(W * 86 / 100, H * 91 / 100, H * 20 / 100, 0x0004050E);
    int cx = W * 64 / 100, cy = H * 90 / 100;                                         /* cabin with a warm window */
    gfx_fill_rect(cx, cy, 46, 30, 0x0004050E);
    for (int r = 0; r < 18; r++) gfx_fill_rect(cx - 6 + r, cy - 18 + r, 58 - r * 2, 1, 0x0004050E);
    gfx_fill_rect(cx + 14, cy + 8, 10, 10, 0x00FFC857);
    halo(cx + 19, cy + 13, 8, 0x00FFC857, 120);
}

static bool ext_ok(const char *s) {
    size_t n = kstrlen(s), d = n;
    while (d > 0 && s[d - 1] != '.') d--;
    if (d == 0 || n - d < 3 || n - d > 4) return false;
    char l[5]; size_t k = 0;
    for (; s[d + k] && k < 4; k++) l[k] = (char)(s[d + k] | 32);
    l[k] = 0;
    return !kstrcmp(l, "png") || !kstrcmp(l, "jpg") || !kstrcmp(l, "bmp") || !kstrcmp(l, "jpeg");
}

int wp_list(char names[][16], int max) {
    fs_dirent_t e, ents[64];
    if (!fs_find(fs_root(), "PICS", &e) || !e.is_dir) return 0;
    int n = fs_list(e.cluster, ents, 64), c = 0;
    for (int i = 0; i < n && c < max; i++)
        if (!ents[i].is_dir && ents[i].size > 64 && ents[i].size < (16u << 20) && ext_ok(ents[i].name)) kstrcpy_n(names[c++], ents[i].name, 16);
    return c;
}

static uint32_t rd32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }

static bool load_pic(const char *name, uint32_t **px, int *iw, int *ih) {
    fs_dirent_t e, d;
    if (!fs_find(fs_root(), "PICS", &d) || !d.is_dir) return false;
    if (!fs_find(d.cluster, name, &e) || e.is_dir || e.size < 64 || e.size > (16u << 20)) return false;
    uint8_t *f = kmalloc(e.size);
    if (!f) return false;
    bool ok = false;
    if (fs_read_file(e.cluster, e.size, f, e.size) == (int)e.size) {
        if (f[0] == 0x89 || (f[0] == 0xFF && f[1] == 0xD8)) ok = img_decode(f, e.size, px, iw, ih);
        else if (f[0] == 'B' && f[1] == 'M') {
            uint32_t off = rd32(f + 10), w = rd32(f + 18);
            int32_t h = (int32_t)rd32(f + 22);
            uint32_t bpp = f[28] | f[29] << 8, comp = rd32(f + 30);
            bool flip = h > 0; if (h < 0) h = -h;
            if ((bpp == 24 || bpp == 32) && comp == 0 && w && h && w <= 4096 && h <= 4096) {
                uint32_t stride = (w * bpp / 8 + 3) & ~3u;
                uint32_t *p = kmalloc((size_t)w * (uint32_t)h * 4);
                if (p && off + (size_t)stride * (uint32_t)h <= e.size) {
                    for (uint32_t y = 0; y < (uint32_t)h; y++) {
                        const uint8_t *row = f + off + stride * (flip ? (uint32_t)h - 1 - y : y);
                        for (uint32_t x = 0; x < w; x++) { const uint8_t *s = row + x * (bpp / 8); p[y * w + x] = (uint32_t)s[2] << 16 | (uint32_t)s[1] << 8 | s[0]; }
                    }
                    *px = p; *iw = (int)w; *ih = h; ok = true;
                } else kfree(p);
            }
        }
    }
    kfree(f);
    return ok;
}

/* fit: 0 fill (crop), 1 fit (letterbox), 2 stretch, 3 centre 1:1 */
static bool scene_picture(const char *name, int fit) {
    uint32_t *px; int iw, ih;
    if (!name[0] || !load_pic(name, &px, &iw, &ih)) return false;
    gfx_fill_rect(0, 0, W, H, 0x00000000);
    int dw = W, dh = H, dx = 0, dy = 0;
    if (fit == 0 || fit == 1) {
        bool wider = (long)iw * H > (long)ih * W;                 /* image is wider than the screen */
        if ((fit == 0) == wider) { dh = H; dw = iw * H / ih; } else { dw = W; dh = ih * W / iw; }
    } else if (fit == 3) { dw = iw; dh = ih; }
    if (dw < 1) dw = 1;
    if (dh < 1) dh = 1;
    dx = (W - dw) / 2; dy = (H - dh) / 2;
    for (int y = 0; y < H; y++) {
        int sy = y - dy;
        if (sy < 0 || sy >= dh) continue;
        int iy = (int)((long)sy * ih / dh);
        for (int x = 0; x < W; x++) {
            int sx = x - dx;
            if (sx < 0 || sx >= dw) continue;
            fb.base[y * W + x] = px[iy * iw + (int)((long)sx * iw / dw)];
        }
    }
    kfree(px);
    return true;
}

/* draw wallpaper id into fb.base (the caller points it at the scene buffer). false = not handled here. */
bool wp_draw(int id, const char *file, int fit) {
    W = (int)fb.width; H = (int)fb.height;
    switch (id) {
    case WP_SAKURA: scene_sakura(); return true;
    case WP_CITY:   scene_city();   return true;
    case WP_SUNSET: scene_sunset(); return true;
    case WP_STARS:  scene_stars();  return true;
    case WP_PICTURE: return scene_picture(file, fit);
    }
    return false;
}
