#include "kernel.h"
#include "image.h"

/* Photos: BMP viewer (uncompressed 24/32-bit). Prev/Next cycle through the pictures in the folder. */
#define PW (p->cw)
#define PH (p->ch)
#define TB 36
#define MAXDIM 1024

typedef struct {
    uint32_t dir;
    char name[16];
    uint32_t *px; int iw, ih;
    char names[24][16]; int n, cur;
    char msg[56];
    int cw, ch;
} ph_t;

static bool ext_is(const char *s, const char *e) {
    size_t n = kstrlen(s), l = kstrlen(e);
    if (n <= l + 1 || s[n - l - 1] != '.') return false;
    for (size_t i = 0; i < l; i++) if ((s[n - l + i] | 32) != e[i]) return false;
    return true;
}
static bool is_bmp(const char *s) { return ext_is(s, "bmp") || ext_is(s, "png") || ext_is(s, "jpg") || ext_is(s, "jpeg"); }
static uint32_t rd32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }
static uint32_t rd16(const uint8_t *p) { return p[0] | p[1] << 8; }

static bool load(ph_t *p, const char *name) {
    kfree(p->px); p->px = NULL;
    fs_dirent_t e;
    if (!fs_find(p->dir, name, &e) || e.is_dir || e.size < 64 || e.size > (12u << 20)) { kstrcpy_n(p->msg, "cannot open", sizeof p->msg); return false; }
    uint8_t *f = kmalloc(e.size);
    if (!f) { kstrcpy_n(p->msg, "out of memory", sizeof p->msg); return false; }
    bool ok = false;
    bool rd = fs_read_file(e.cluster, e.size, f, e.size) == (int)e.size;
    if (rd && (f[0] == 0x89 || (f[0] == 0xFF && f[1] == 0xD8))) {
        uint32_t *px; int iw, ih;
        if (img_decode(f, e.size, &px, &iw, &ih)) { p->px = px; p->iw = iw; p->ih = ih; ok = true; }
        else kstrcpy_n(p->msg, "unsupported image (progressive JPEG / interlaced PNG?)", sizeof p->msg);
    } else if (rd && f[0] == 'B' && f[1] == 'M') {
        uint32_t off = rd32(f + 10), w = rd32(f + 18);
        int32_t h = (int32_t)rd32(f + 22);
        uint32_t bpp = rd16(f + 28), comp = rd32(f + 30);
        bool flip = h > 0; if (h < 0) h = -h;
        if ((bpp == 24 || bpp == 32) && comp == 0 && w && h && w <= MAXDIM && h <= MAXDIM) {
            uint32_t *px = kmalloc((size_t)w * h * 4);
            uint32_t stride = (w * bpp / 8 + 3) & ~3u;
            if (px && off + (size_t)stride * h <= e.size) {
                for (uint32_t y = 0; y < (uint32_t)h; y++) {
                    const uint8_t *row = f + off + stride * (flip ? (uint32_t)h - 1 - y : y);
                    for (uint32_t x = 0; x < w; x++) {
                        const uint8_t *s = row + x * (bpp / 8);
                        px[y * w + x] = (uint32_t)s[2] << 16 | (uint32_t)s[1] << 8 | s[0];
                    }
                }
                p->px = px; p->iw = (int)w; p->ih = h; ok = true;
            } else kfree(px);
        } else kstrcpy_n(p->msg, "unsupported BMP", sizeof p->msg);
    } else kstrcpy_n(p->msg, "not a picture", sizeof p->msg);
    kfree(f);
    if (ok) { kstrcpy_n(p->name, name, sizeof p->name); p->msg[0] = 0; }
    return ok;
}

static void scan(ph_t *p) {
    static fs_dirent_t ents[64];
    int c = fs_list(p->dir, ents, 64);
    p->n = 0;
    for (int i = 0; i < c && p->n < 24; i++)
        if (!ents[i].is_dir && is_bmp(ents[i].name)) kstrcpy_n(p->names[p->n++], ents[i].name, 16);
    p->cur = 0;
    for (int i = 0; i < p->n; i++) if (!kstrcmp(p->names[i], p->name)) p->cur = i;
}

static void go(ph_t *p, int d) {
    if (p->n < 2) return;
    p->cur = (p->cur + d + p->n) % p->n;
    load(p, p->names[p->cur]);
}

static void ph_draw(window_t *w, int cx, int cy) {
    ph_t *p = w->priv; (void)w;
    gfx_fill_rect(cx, cy, PW, PH, 0x00181A20);
    gfx_fill_rect(cx, cy, PW, TB, COL_SIDEBAR);
    gfx_fill_rect(cx, cy + TB - 1, PW, 1, COL_LINE);
    gfx_rrect(cx + 8, cy + 6, 60, 24, 7, 0x00FFFFFF, 255);
    gfx_rrect_border(cx + 8, cy + 6, 60, 24, 7, 0, 36);
    gfx_text_c(&font_ui, cx + 38, cy + 10, "Prev", COL_INK);
    gfx_rrect(cx + 74, cy + 6, 60, 24, 7, COL_BLUE, 255);
    gfx_text_c(&font_ui, cx + 104, cy + 10, "Next", 0x00FFFFFF);
    char t[64];
    if (p->px) ksnprintf(t, sizeof t, "%s   %dx%d   (%d/%d)", p->name, p->iw, p->ih, p->cur + 1, p->n ? p->n : 1);
    else ksnprintf(t, sizeof t, "%s", p->msg[0] ? p->msg : "No pictures. Put .BMP/.PNG/.JPG files in /PICS");
    gfx_text(&font_ui, cx + 150, cy + 10, t, COL_INK);
    if (!p->px) return;
    int aw = PW - 24, ah = PH - TB - 24;                       /* fit, keep aspect, never enlarge past 2x */
    int dw = aw, dh = p->ih * aw / p->iw;
    if (dh > ah) { dh = ah; dw = p->iw * ah / p->ih; }
    if (dw > p->iw * 2) { dw = p->iw * 2; dh = p->ih * 2; }
    int ox = cx + (PW - dw) / 2, oy = cy + TB + (PH - TB - dh) / 2;
    gfx_shadow(ox, oy, dw, dh, 6, 8, 60);
    for (int y = 0; y < dh; y++) {
        const uint32_t *src = p->px + (size_t)(y * p->ih / dh) * p->iw;
        for (int x = 0; x < dw; x++) gfx_put_pixel(ox + x, oy + y, src[x * p->iw / dw]);
    }
}

static void ph_mouse(window_t *w, int lx, int ly, int buttons, int ev) {
    ph_t *p = w->priv; (void)buttons;
    if (ev != 1 || ly >= TB || ly < 6 || ly > 30) return;
    if (lx >= 8 && lx < 68) go(p, -1);
    else if (lx >= 74 && lx < 134) go(p, 1);
}
static void ph_key(window_t *w, int ch) {
    ph_t *p = w->priv;
    if (ch == KEY_LEFT) go(p, -1); else if (ch == KEY_RIGHT || ch == ' ') go(p, 1);
}
static void ph_resize(window_t *w, int cw, int ch) { ph_t *p = w->priv; p->cw = cw; p->ch = ch; }
static void ph_destroy(window_t *w) { kfree(((ph_t *)w->priv)->px); }

window_t *app_photos(int x, int y, uint32_t dir, const char *name) {
    window_t *w = kzalloc(sizeof *w);
    ph_t *p = kzalloc(sizeof *p);
    if (!w || !p) { kfree(w); kfree(p); return NULL; }
    p->cw = 600; p->ch = 440;
    p->dir = dir ? dir : fs_root();
    if (!name) {                                                   /* default: /PICS */
        fs_dirent_t e;
        if (fs_find(fs_root(), "PICS", &e) && e.is_dir) p->dir = e.cluster;
    }
    scan(p);
    if (name) load(p, name); else if (p->n) load(p, p->names[0]);
    w->x = x; w->y = y; w->w = PW + 2; w->h = PH + TITLE_H + 1;
    kstrcpy_n(w->title, "Photos", sizeof w->title);
    w->draw = ph_draw; w->mouse = ph_mouse; w->key = ph_key; w->destroy = ph_destroy; w->resize = ph_resize; w->minw = 360; w->minh = 260; w->priv = p;
    return w;
}
