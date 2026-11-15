#include <stdint.h>
#include <stddef.h>
#include "image.h"

/* PNG (8/16-bit and palette/gray bit depths, non-interlaced) and baseline JPEG decoder.
 * No floating point (kernel is built without SSE). Output is 0x00RRGGBB, alpha composited on white.
 * Large JPEGs are box-downscaled by 1/2, 1/4 or 1/8 while decoding so they fit IMG_MAXDIM. */

void *kmalloc(size_t n);
void kfree(void *p);

#define IMG_MAXDIM 1024
#define PNG_MAXRAW (24u << 20)

int zinflate(const uint8_t *src, size_t n, uint8_t *dst, size_t cap);

/* ================= PNG ================= */
static uint32_t be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }

static int paeth(int a, int b, int c) {
    int p = a + b - c, pa = p > a ? p - a : a - p, pb = p > b ? p - b : b - p, pc = p > c ? p - c : c - p;
    return pa <= pb && pa <= pc ? a : pb <= pc ? b : c;
}

/* undo the per-row filters of `rows` scanlines (each stride+1 bytes with a leading filter byte), in place */
static void png_unfilter(uint8_t *buf, uint32_t rows, size_t stride, size_t bpp) {
    for (uint32_t y = 0; y < rows; y++) {
        uint8_t *row = buf + y * (stride + 1), *prev = y ? row - (stride + 1) + 1 : NULL;
        int ft = row[0];
        row++;
        for (size_t i = 0; i < stride; i++) {
            int a = i >= bpp ? row[i - bpp] : 0, b = prev ? prev[i] : 0, c = (prev && i >= bpp) ? prev[i - bpp] : 0, x = row[i];
            switch (ft) {
            case 1: x += a; break;
            case 2: x += b; break;
            case 3: x += (a + b) >> 1; break;
            case 4: x += paeth(a, b, c); break;
            }
            row[i] = (uint8_t)x;
        }
    }
}

static const uint8_t A7_X0[7] = { 0, 4, 0, 2, 0, 1, 0 }, A7_Y0[7] = { 0, 0, 4, 0, 2, 0, 1 };
static const uint8_t A7_DX[7] = { 8, 8, 4, 4, 2, 2, 1 }, A7_DY[7] = { 8, 8, 8, 4, 4, 2, 2 };

static size_t a7_size(uint32_t w, uint32_t h, size_t bpp_bits) {          /* bytes of the 7 filtered pass images */
    size_t tot = 0;
    for (int p = 0; p < 7; p++) {
        uint32_t pw = w > A7_X0[p] ? (w - A7_X0[p] + A7_DX[p] - 1) / A7_DX[p] : 0, ph = h > A7_Y0[p] ? (h - A7_Y0[p] + A7_DY[p] - 1) / A7_DY[p] : 0;
        if (pw && ph) tot += (size_t)ph * (((size_t)pw * bpp_bits + 7) / 8 + 1);
    }
    return tot;
}

/* Adam7: unfilter every pass and scatter its pixels into a normal (filter byte 0) image of w x h */
static void a7_expand(uint8_t *src, uint8_t *dst, uint32_t w, uint32_t h, size_t bpp_bits) {
    size_t stride = ((size_t)w * bpp_bits + 7) / 8, bpp = bpp_bits < 8 ? 1 : bpp_bits / 8;
    __builtin_memset(dst, 0, (stride + 1) * h);
    for (int p = 0; p < 7; p++) {
        uint32_t pw = w > A7_X0[p] ? (w - A7_X0[p] + A7_DX[p] - 1) / A7_DX[p] : 0, ph = h > A7_Y0[p] ? (h - A7_Y0[p] + A7_DY[p] - 1) / A7_DY[p] : 0;
        if (!pw || !ph) continue;
        size_t ps = ((size_t)pw * bpp_bits + 7) / 8;
        png_unfilter(src, ph, ps, bpp);
        for (uint32_t y = 0; y < ph; y++) {
            const uint8_t *sr = src + (size_t)y * (ps + 1) + 1;
            uint8_t *dr = dst + (size_t)(A7_Y0[p] + y * A7_DY[p]) * (stride + 1) + 1;
            for (uint32_t x = 0; x < pw; x++) {
                uint32_t X = A7_X0[p] + x * A7_DX[p];
                if (bpp_bits >= 8) __builtin_memcpy(dr + (size_t)X * (bpp_bits / 8), sr + (size_t)x * (bpp_bits / 8), bpp_bits / 8);
                else {
                    size_t sb = x * bpp_bits, db = (size_t)X * bpp_bits;
                    int v = (sr[sb / 8] >> (8 - bpp_bits - (sb % 8))) & ((1 << bpp_bits) - 1);
                    dr[db / 8] |= (uint8_t)(v << (8 - bpp_bits - (db % 8)));
                }
            }
        }
        src += ps + 1 > 0 ? (size_t)ph * (ps + 1) : 0;
    }
}

static bool png_decode(const uint8_t *f, size_t n, uint32_t **out, int *ow, int *oh) {
    uint32_t w = 0, h = 0, plt[256];
    int depth = 0, ctype = 0, nplt = 0, interlaced = 0;
    uint8_t trns[256];
    for (int i = 0; i < 256; i++) trns[i] = 255;
    uint8_t *idat = kmalloc(n);
    if (!idat) return false;
    size_t idn = 0;
    size_t p = 8;
    while (p + 12 <= n) {
        uint32_t cl = be32(f + p);
        const uint8_t *t = f + p + 4, *d = f + p + 8;
        if (p + 12 + cl > n) break;
        if (!__builtin_memcmp(t, "IHDR", 4) && cl >= 13) {
            w = be32(d); h = be32(d + 4); depth = d[8]; ctype = d[9];
            interlaced = d[12] == 1;
            if (d[12] > 1) { kfree(idat); return false; }
        } else if (!__builtin_memcmp(t, "PLTE", 4)) {
            nplt = (int)(cl / 3); if (nplt > 256) nplt = 256;
            for (int i = 0; i < nplt; i++) plt[i] = (uint32_t)d[3*i] << 16 | (uint32_t)d[3*i+1] << 8 | d[3*i+2];
        } else if (!__builtin_memcmp(t, "tRNS", 4) && ctype == 3) {
            for (uint32_t i = 0; i < cl && i < 256; i++) trns[i] = d[i];
        } else if (!__builtin_memcmp(t, "IDAT", 4)) {
            for (uint32_t i = 0; i < cl; i++) idat[idn++] = d[i];
        } else if (!__builtin_memcmp(t, "IEND", 4)) break;
        p += 12 + cl;
    }
    int ch = ctype == 0 ? 1 : ctype == 2 ? 3 : ctype == 3 ? 1 : ctype == 4 ? 2 : ctype == 6 ? 4 : 0;
    if (!ch || !w || !h || w > 8192 || h > 8192 || (depth != 1 && depth != 2 && depth != 4 && depth != 8 && depth != 16) ||
        (depth == 16 && ctype == 3) || (depth < 8 && ctype != 0 && ctype != 3)) { kfree(idat); return false; }
    size_t bpp_bits = (size_t)ch * depth;
    size_t stride = (w * bpp_bits + 7) / 8;
    size_t raw = (stride + 1) * h;
    size_t inflated = interlaced ? a7_size(w, h, bpp_bits) : raw;
    if (raw > PNG_MAXRAW || inflated > PNG_MAXRAW) { kfree(idat); return false; }
    uint8_t *buf = kmalloc(inflated);
    if (!buf) { kfree(idat); return false; }
    int got = zinflate(idat, idn, buf, inflated);
    kfree(idat);
    if (got < (int)inflated) { kfree(buf); return false; }

    size_t bpp = bpp_bits < 8 ? 1 : bpp_bits / 8;
    if (interlaced) {                                                            /* Adam7: rebuild a normal image first */
        uint8_t *flat = kmalloc(raw);
        if (!flat) { kfree(buf); return false; }
        a7_expand(buf, flat, w, h, bpp_bits);
        kfree(buf);
        buf = flat;
    } else png_unfilter(buf, h, stride, bpp);
    int step = 1;
    while ((int)(w / step) > IMG_MAXDIM || (int)(h / step) > IMG_MAXDIM) step++;
    int dw = (int)((w + step - 1) / step), dh = (int)((h + step - 1) / step);
    uint32_t *px = kmalloc((size_t)dw * dh * 4);
    if (!px) { kfree(buf); return false; }
    for (int dy = 0; dy < dh; dy++) {
        const uint8_t *row = buf + (size_t)dy * step * (stride + 1) + 1;
        for (int dx = 0; dx < dw; dx++) {
            uint32_t x = (uint32_t)dx * step;
            int r, g, b, a = 255;
            if (depth < 8) {
                int per = 8 / depth, v = (row[x / per] >> (8 - depth * (int)(x % per + 1))) & ((1 << depth) - 1);
                if (ctype == 3) { uint32_t c = v < nplt ? plt[v] : 0; r = (int)(c >> 16) & 255; g = (int)(c >> 8) & 255; b = (int)c & 255; a = trns[v]; }
                else { r = g = b = v * 255 / ((1 << depth) - 1); }
            } else {
                const uint8_t *s = row + x * (bpp_bits / 8);
                int m = depth == 16 ? 2 : 1;
                switch (ctype) {
                case 0: r = g = b = s[0]; break;
                case 2: r = s[0]; g = s[m]; b = s[2*m]; break;
                case 3: { uint32_t c = s[0] < nplt ? plt[s[0]] : 0; r = (int)(c >> 16) & 255; g = (int)(c >> 8) & 255; b = (int)c & 255; a = trns[s[0]]; break; }
                case 4: r = g = b = s[0]; a = s[m]; break;
                default: r = s[0]; g = s[m]; b = s[2*m]; a = s[3*m]; break;
                }
            }
            if (a < 255) { r = (r * a + 255 * (255 - a)) / 255; g = (g * a + 255 * (255 - a)) / 255; b = (b * a + 255 * (255 - a)) / 255; }
            px[dy * dw + dx] = (uint32_t)r << 16 | (uint32_t)g << 8 | (uint32_t)b;
        }
    }
    kfree(buf);
    *out = px; *ow = dw; *oh = dh;
    return true;
}

/* ================= JPEG (baseline / extended sequential Huffman) ================= */
typedef struct { uint8_t count[17]; uint8_t sym[256]; bool ok; } jh_t;
typedef struct {
    const uint8_t *p, *end;
    uint32_t buf; int cnt;
    bool hit;
} jbits_t;

static const uint8_t ZZ[64] = {
    0,1,8,16,9,2,3,10,17,24,32,25,18,11,4,5,12,19,26,33,40,48,41,34,27,20,13,6,7,14,21,28,
    35,42,49,56,57,50,43,36,29,22,15,23,30,37,44,51,58,59,52,45,38,31,39,46,53,60,61,54,47,55,62,63 };

static const int16_t COSQ[8][8] = {
    {1448, 2009, 1892, 1703, 1448, 1138, 784, 400},
    {1448, 1703, 784, -400, -1448, -2009, -1892, -1138},
    {1448, 1138, -784, -2009, -1448, 400, 1892, 1703},
    {1448, 400, -1892, -1138, 1448, 1703, -784, -2009},
    {1448, -400, -1892, 1138, 1448, -1703, -784, 2009},
    {1448, -1138, -784, 2009, -1448, -400, 1892, -1703},
    {1448, -1703, 784, 400, -1448, 2009, -1892, 1138},
    {1448, -2009, 1892, -1703, 1448, -1138, 784, -400} };

static int jbit(jbits_t *b) {
    if (b->cnt == 0) {
        int v = 0;
        if (!b->hit && b->p < b->end) {
            v = *b->p++;
            if (v == 0xFF) {
                int nx = b->p < b->end ? *b->p : 0;
                if (nx == 0) b->p++;
                else { b->p--; b->hit = true; v = 0; }               /* marker: feed zeros until the caller resyncs */
            }
        }
        b->buf = (uint32_t)v; b->cnt = 8;
    }
    b->cnt--;
    return (int)((b->buf >> b->cnt) & 1);
}
static int jbits(jbits_t *b, int n) { int v = 0; while (n--) v = (v << 1) | jbit(b); return v; }
static int jdecode(jbits_t *b, const jh_t *h) {
    int code = 0, first = 0, index = 0;
    for (int l = 1; l <= 16; l++) {
        code |= jbit(b);
        int c = h->count[l];
        if (code - c < first) return h->sym[index + (code - first)];
        index += c; first += c; first <<= 1; code <<= 1;
    }
    return 0;
}
static int jext(jbits_t *b, int s) {
    if (!s) return 0;
    int v = jbits(b, s);
    return v < (1 << (s - 1)) ? v - (1 << s) + 1 : v;
}

static void jidct(const int *in, uint8_t *out, int stride) {
    int t[64];
    for (int y = 0; y < 8; y++)                                    /* rows */
        for (int x = 0; x < 8; x++) {
            int s = 0;
            for (int u = 0; u < 8; u++) s += COSQ[x][u] * in[y * 8 + u];
            t[y * 8 + x] = s >> 12;
        }
    for (int x = 0; x < 8; x++)                                    /* columns */
        for (int y = 0; y < 8; y++) {
            int s = 0;
            for (int v = 0; v < 8; v++) s += COSQ[y][v] * t[v * 8 + x];
            s = (s >> 12) + 128;
            out[y * stride + x] = (uint8_t)(s < 0 ? 0 : s > 255 ? 255 : s);
        }
}

/* ---- progressive JPEG: every scan refines the coefficient arrays (kept in natural order, not yet dequantised) ---- */
typedef struct { int id, hs, vs, tq, dc, ac, pred; int16_t *co; int bw, bh; } jcomp_t;

static void prog_block(jbits_t *br, int16_t *blk, jcomp_t *c, const jh_t *dcT, const jh_t *acT, int ss, int se, int ah, int al, int *eobrun) {
    if (ss == 0) {                                                 /* DC scan */
        if (ah == 0) {
            int t = jdecode(br, dcT);
            c->pred += jext(br, t & 15);
            blk[0] = (int16_t)(c->pred * (1 << al));
        } else if (jbit(br)) blk[0] |= (int16_t)(1 << al);
        return;
    }
    if (ah == 0) {                                                 /* AC, first pass */
        if (*eobrun > 0) { (*eobrun)--; return; }
        for (int k = ss; k <= se; ) {
            int rs = jdecode(br, acT), r = rs >> 4, s = rs & 15;
            if (!s) {
                if (r < 15) { *eobrun = (1 << r) - 1; if (r) *eobrun += jbits(br, r); break; }
                k += 16;
            } else {
                k += r;
                if (k > 63) break;
                blk[ZZ[k]] = (int16_t)(jext(br, s) * (1 << al));
                k++;
            }
        }
        return;
    }
    int bit = 1 << al;                                             /* AC, refinement pass */
    if (*eobrun > 0) {
        (*eobrun)--;
        for (int k = ss; k <= se; k++) { int16_t *q = &blk[ZZ[k]]; if (*q && jbit(br) && !(*q & bit)) *q = (int16_t)(*q + (*q > 0 ? bit : -bit)); }
        return;
    }
    int k = ss;
    do {
        int rs = jdecode(br, acT), r = rs >> 4, s = rs & 15;
        if (!s) {
            if (r < 15) { *eobrun = (1 << r) - 1; if (r) *eobrun += jbits(br, r); r = 64; }
        } else s = jbit(br) ? bit : -bit;
        while (k <= se) {
            int16_t *q = &blk[ZZ[k++]];
            if (*q) { if (jbit(br) && !(*q & bit)) *q = (int16_t)(*q + (*q > 0 ? bit : -bit)); }
            else { if (r == 0) { *q = (int16_t)s; break; } r--; }
        }
    } while (k <= se);
}

/* one scan: ns components (indices sel[]), spectral band ss..se, successive approximation ah/al */
static void prog_scan(jbits_t *br, jcomp_t *c, const int *sel, int ns, int ss, int se, int ah, int al, int ri,
                      const jh_t *dcT, const jh_t *acT, int hmax, int vmax, int mcux, int mcuy, int w, int h) {
    int eobrun = 0, units = 0;
    #define PS_RESTART() do { if (ri && units == ri) { br->cnt = 0; br->hit = false; \
        while (br->p + 1 < br->end && !(br->p[0] == 0xFF && br->p[1] >= 0xD0 && br->p[1] <= 0xD7)) br->p++; \
        if (br->p + 1 < br->end) br->p += 2; \
        for (int q = 0; q < ns; q++) { c[sel[q]].pred = 0; } eobrun = 0; units = 0; } units++; } while (0)
    if (ns > 1) {
        for (int my = 0; my < mcuy; my++) for (int mx = 0; mx < mcux; mx++) {
            PS_RESTART();
            for (int q = 0; q < ns; q++) {
                jcomp_t *cc = &c[sel[q]];
                for (int by = 0; by < cc->vs; by++) for (int bx = 0; bx < cc->hs; bx++) {
                    int16_t *blk = cc->co + ((size_t)(my * cc->vs + by) * cc->bw + (size_t)(mx * cc->hs + bx)) * 64;
                    prog_block(br, blk, cc, &dcT[cc->dc], &acT[cc->ac], ss, se, ah, al, &eobrun);
                }
            }
        }
    } else {
        jcomp_t *cc = &c[sel[0]];
        int cbw = ((w * cc->hs + hmax - 1) / hmax + 7) / 8, cbh = ((h * cc->vs + vmax - 1) / vmax + 7) / 8;
        for (int by = 0; by < cbh; by++) for (int bx = 0; bx < cbw; bx++) {
            PS_RESTART();
            prog_block(br, cc->co + ((size_t)by * cc->bw + (size_t)bx) * 64, cc, &dcT[cc->dc], &acT[cc->ac], ss, se, ah, al, &eobrun);
        }
    }
    #undef PS_RESTART
}

static bool jpeg_decode(const uint8_t *f, size_t n, uint32_t **out, int *ow, int *oh) {
    static jh_t dcT[4], acT[4];
    uint16_t qt[4][64];
    int w = 0, h = 0, nc = 0, ri = 0;
    jcomp_t c[4];
    bool prog = false;
    int hmax = 1, vmax = 1, mcux = 0, mcuy = 0;
    for (int i = 0; i < 4; i++) { dcT[i].ok = acT[i].ok = false; for (int k = 0; k < 64; k++) qt[i][k] = 1; }
    size_t p = 2;
    if (n < 4 || f[0] != 0xFF || f[1] != 0xD8) return false;
    while (p + 4 <= n) {
        if (f[p] != 0xFF) { p++; continue; }
        int m = f[p + 1];
        if (m == 0xFF) { p++; continue; }
        if (m == 0xD9) break;
        if (m == 0xD8 || (m >= 0xD0 && m <= 0xD7) || m == 0x01 || m == 0) { p += 2; continue; }
        size_t len = ((size_t)f[p + 2] << 8) | f[p + 3];
        const uint8_t *d = f + p + 4;
        if (p + 2 + len > n) return false;
        if (m == 0xDB) {
            size_t i = 0;
            while (i < len - 2) {
                int pq = d[i] >> 4, tq = d[i] & 3; i++;
                for (int k = 0; k < 64; k++) { qt[tq][k] = pq ? (uint16_t)((d[i] << 8) | d[i + 1]) : d[i]; i += pq ? 2 : 1; }
            }
        } else if (m == 0xC4) {
            size_t i = 0;
            while (i + 17 <= len - 2) {
                int tc = d[i] >> 4, th = d[i] & 3; i++;
                jh_t *t = tc ? &acT[th] : &dcT[th];
                int tot = 0;
                t->count[0] = 0;
                for (int k = 1; k <= 16; k++) { t->count[k] = d[i + k - 1]; tot += t->count[k]; }
                i += 16;
                if (tot > 256) return false;
                for (int k = 0; k < tot; k++) t->sym[k] = d[i + k];
                i += (size_t)tot; t->ok = true;
            }
        } else if (m == 0xC0 || m == 0xC1 || m == 0xC2) {
            prog = m == 0xC2;
            if (d[0] != 8) return false;
            h = (d[1] << 8) | d[2]; w = (d[3] << 8) | d[4]; nc = d[5];
            if (nc != 1 && nc != 3) return false;
            for (int i = 0; i < nc; i++) { c[i].id = d[6 + 3*i]; c[i].hs = d[7 + 3*i] >> 4; c[i].vs = d[7 + 3*i] & 15; c[i].tq = d[8 + 3*i] & 3; c[i].pred = 0; c[i].co = NULL; if (!c[i].hs || !c[i].vs || c[i].hs > 4 || c[i].vs > 4) return false; }
        } else if (m >= 0xC3 && m <= 0xCF && m != 0xC4 && m != 0xC8 && m != 0xCC) {
            return false;                                              /* progressive / lossless / arithmetic */
        } else if (m == 0xDD) {
            ri = (d[0] << 8) | d[1];
        } else if (m == 0xDA && prog) {
            int ns = d[0], sel[4];
            if (!w || !h || ns < 1 || ns > nc || (size_t)(1 + 2 * ns + 3) > len - 2) goto fail;
            if (!c[0].co) {                                              /* first scan: allocate the coefficient planes */
                for (int i = 0; i < nc; i++) { if (c[i].hs > hmax) hmax = c[i].hs; if (c[i].vs > vmax) vmax = c[i].vs; }
                mcux = (w + 8 * hmax - 1) / (8 * hmax); mcuy = (h + 8 * vmax - 1) / (8 * vmax);
                size_t total = 0;
                for (int i = 0; i < nc; i++) { c[i].bw = mcux * c[i].hs; c[i].bh = mcuy * c[i].vs; total += (size_t)c[i].bw * c[i].bh * 128; }
                if (total > (48u << 20)) goto fail;                      /* too large for the heap */
                for (int i = 0; i < nc; i++) {
                    c[i].co = kmalloc((size_t)c[i].bw * c[i].bh * 128);
                    if (!c[i].co) goto fail;
                    for (size_t k = 0; k < (size_t)c[i].bw * c[i].bh * 64; k++) c[i].co[k] = 0;
                }
            }
            for (int i = 0; i < ns; i++) {
                sel[i] = -1;
                for (int k = 0; k < nc; k++) if (c[k].id == d[1 + 2*i]) { sel[i] = k; c[k].dc = d[2 + 2*i] >> 4 & 3; c[k].ac = d[2 + 2*i] & 3; c[k].pred = 0; }
                if (sel[i] < 0) goto fail;
            }
            int ss = d[1 + 2*ns], se = d[2 + 2*ns], ah = d[3 + 2*ns] >> 4, al = d[3 + 2*ns] & 15;
            if (ss > se || se > 63 || (ss == 0 && se != 0 && false) || (ss > 0 && ns != 1)) goto fail;
            jbits_t sb = { f + p + 2 + len, f + n, 0, 0, false };
            prog_scan(&sb, c, sel, ns, ss, se, ah, al, ri, dcT, acT, hmax, vmax, mcux, mcuy, w, h);
            p = (size_t)(sb.p - f);                                      /* continue at the next marker */
            while (p + 1 < n && !(f[p] == 0xFF && f[p + 1] != 0 && f[p + 1] != 0xFF && !(f[p + 1] >= 0xD0 && f[p + 1] <= 0xD7))) p++;
            continue;
        } else if (m == 0xDA) {
            if (!w || !h || d[0] != nc) return false;
            for (int i = 0; i < nc; i++) {
                for (int k = 0; k < nc; k++) if (c[k].id == d[1 + 2*i]) { c[k].dc = d[2 + 2*i] >> 4 & 3; c[k].ac = d[2 + 2*i] & 3; }
            }
            p += 2 + len;
            break;
        }
        p += 2 + len;
    }
    if (!w || !h || !nc || (prog ? !c[0].co : p >= n)) goto fail;
    for (int i = 0; i < nc; i++) { if (c[i].hs > hmax) hmax = c[i].hs; if (c[i].vs > vmax) vmax = c[i].vs; }
    int sc = 1;
    while (w / sc > IMG_MAXDIM || h / sc > IMG_MAXDIM) sc *= 2;
    if (sc > 8) goto fail;
    int dw = (w + sc - 1) / sc, dh = (h + sc - 1) / sc;
    uint32_t *acc = kmalloc((size_t)dw * dh * 12), *px = kmalloc((size_t)dw * dh * 4);
    if (!acc || !px) { kfree(acc); kfree(px); goto fail; }
    for (size_t i = 0; i < (size_t)dw * dh * 3; i++) acc[i] = 0;

    int mw = 8 * hmax, mh = 8 * vmax;
    mcux = (w + mw - 1) / mw; mcuy = (h + mh - 1) / mh;
    static uint8_t big[4][32 * 32];
    jbits_t br = { f + p, f + n, 0, 0, false };
    int rstcount = 0;
    for (int my = 0; my < mcuy; my++) for (int mx = 0; mx < mcux; mx++) {
        if (!prog && ri && rstcount == ri) {                                    /* restart: resync at the next RSTn marker */
            br.cnt = 0; br.hit = false;
            while (br.p + 1 < br.end && !(br.p[0] == 0xFF && br.p[1] >= 0xD0 && br.p[1] <= 0xD7)) br.p++;
            if (br.p + 1 < br.end) br.p += 2;
            for (int i = 0; i < nc; i++) c[i].pred = 0;
            rstcount = 0;
        }
        rstcount++;
        for (int ci = 0; ci < nc; ci++) {
            int cw = c[ci].hs * 8;
            for (int by = 0; by < c[ci].vs; by++) for (int bx = 0; bx < c[ci].hs; bx++) {
                int blk[64];
                if (prog) {
                    const int16_t *src = c[ci].co + ((size_t)(my * c[ci].vs + by) * c[ci].bw + (size_t)(mx * c[ci].hs + bx)) * 64;
                    for (int k = 0; k < 64; k++) blk[ZZ[k]] = src[ZZ[k]] * qt[c[ci].tq][k];
                    jidct(blk, &big[ci][(by * 8) * cw + bx * 8], cw);
                    continue;
                }
                for (int k = 0; k < 64; k++) blk[k] = 0;
                int tt = jdecode(&br, &dcT[c[ci].dc]);
                c[ci].pred += jext(&br, tt & 15);
                blk[0] = c[ci].pred * qt[c[ci].tq][0];
                for (int k = 1; k < 64; ) {
                    int rs = jdecode(&br, &acT[c[ci].ac]);
                    int r = rs >> 4, s = rs & 15;
                    if (!s) { if (r == 15) { k += 16; continue; } break; }
                    k += r;
                    if (k > 63) break;
                    blk[ZZ[k]] = jext(&br, s) * qt[c[ci].tq][k];
                    k++;
                }
                jidct(blk, &big[ci][(by * 8) * cw + bx * 8], cw);
            }
        }
        for (int py = 0; py < mh; py++) {
            int y = my * mh + py;
            if (y >= h) break;
            for (int pxl = 0; pxl < mw; pxl++) {
                int x = mx * mw + pxl;
                if (x >= w) break;
                int comp[3];
                for (int ci = 0; ci < nc; ci++) comp[ci] = big[ci][(py * c[ci].vs / vmax) * (c[ci].hs * 8) + pxl * c[ci].hs / hmax];
                int r, g, b;
                if (nc == 1) r = g = b = comp[0];
                else {
                    int Y = comp[0], cb = comp[1] - 128, cr = comp[2] - 128;
                    r = Y + ((91881 * cr) >> 16);
                    g = Y - ((22554 * cb + 46802 * cr) >> 16);
                    b = Y + ((116130 * cb) >> 16);
                    r = r < 0 ? 0 : r > 255 ? 255 : r; g = g < 0 ? 0 : g > 255 ? 255 : g; b = b < 0 ? 0 : b > 255 ? 255 : b;
                }
                size_t o = ((size_t)(y / sc) * dw + (size_t)(x / sc)) * 3;
                acc[o] += (uint32_t)r; acc[o + 1] += (uint32_t)g; acc[o + 2] += (uint32_t)b;
            }
        }
    }
    for (int y = 0; y < dh; y++) for (int x = 0; x < dw; x++) {
        int cw2 = (x == dw - 1 && w % sc) ? w % sc : sc, ch2 = (y == dh - 1 && h % sc) ? h % sc : sc;
        uint32_t cnt = (uint32_t)(cw2 * ch2);
        size_t o = ((size_t)y * dw + x) * 3;
        px[(size_t)y * dw + x] = (acc[o] / cnt) << 16 | (acc[o + 1] / cnt) << 8 | (acc[o + 2] / cnt);
    }
    kfree(acc);
    for (int i = 0; i < nc; i++) kfree(c[i].co);
    *out = px; *ow = dw; *oh = dh;
    return true;
fail:
    for (int i = 0; i < 4; i++) if (i < nc) kfree(c[i].co);
    return false;
}

bool img_decode(const uint8_t *f, size_t n, uint32_t **px, int *w, int *h) {
    if (n > 8 && f[0] == 0x89 && f[1] == 'P' && f[2] == 'N' && f[3] == 'G') return png_decode(f, n, px, w, h);
    if (n > 4 && f[0] == 0xFF && f[1] == 0xD8) return jpeg_decode(f, n, px, w, h);
    return false;
}
