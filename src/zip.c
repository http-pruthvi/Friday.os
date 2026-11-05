#include "office.h"

uint32_t crc32_calc(uint32_t crc, const void *data, size_t n) {
    static uint32_t tab[256]; static bool init;
    if (!init) {
        for (uint32_t i = 0; i < 256; i++) { uint32_t c = i; for (int k = 0; k < 8; k++) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1; tab[i] = c; }
        init = true;
    }
    const uint8_t *p = data;
    crc = ~crc;
    while (n--) crc = tab[(crc ^ *p++) & 0xFF] ^ (crc >> 8);
    return ~crc;
}

static uint32_t r16(const uint8_t *p) { return p[0] | (uint32_t)p[1] << 8; }
static uint32_t r32(const uint8_t *p) { return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }

bool zip_open(zip_t *z, const uint8_t *buf, size_t len) {
    z->buf = buf; z->len = len; z->n = 0; z->e = NULL;
    if (len < 22) return false;
    size_t lo = len > 22 + 65535 ? len - 22 - 65535 : 0, p = len - 22;
    for (;; p--) {
        if (r32(buf + p) == 0x06054b50) break;
        if (p == lo) return false;
    }
    int cnt = (int)r16(buf + p + 10);
    size_t cdsz = r32(buf + p + 12), cdoff = r32(buf + p + 16);
    if (cnt > ZIP_MAXENT || cdoff > len || cdsz > len - cdoff) return false;
    z->e = kmalloc(sizeof(zip_ent_t) * (size_t)(cnt ? cnt : 1));
    if (!z->e) return false;
    size_t q = cdoff;
    for (int i = 0; i < cnt; i++) {
        if (q + 46 > cdoff + cdsz || r32(buf + q) != 0x02014b50) { kfree(z->e); z->e = NULL; return false; }
        zip_ent_t *e = &z->e[i];
        e->method = (uint16_t)r16(buf + q + 10); e->crc = r32(buf + q + 16); e->csize = r32(buf + q + 20); e->usize = r32(buf + q + 24);
        size_t nl = r16(buf + q + 28), xl = r16(buf + q + 30), cl = r16(buf + q + 32);
        e->off = r32(buf + q + 42);
        if (q + 46 + nl + xl + cl > cdoff + cdsz) { kfree(z->e); z->e = NULL; return false; }
        size_t k = nl < sizeof e->name - 1 ? nl : sizeof e->name - 1;
        for (size_t j = 0; j < k; j++) e->name[j] = (char)buf[q + 46 + j];
        e->name[k] = 0;
        q += 46 + nl + xl + cl;
    }
    z->n = cnt;
    return true;
}

void zip_close(zip_t *z) { if (z->e) kfree(z->e); z->e = NULL; z->n = 0; }

int zip_find(const zip_t *z, const char *name) {
    for (int i = 0; i < z->n; i++) if (!kstrcmp(z->e[i].name, name)) return i;
    return -1;
}

uint8_t *zip_read(const zip_t *z, int idx, size_t *outlen) {
    if (idx < 0 || idx >= z->n) return NULL;
    const zip_ent_t *e = &z->e[idx];
    if (e->usize > (64u << 20) || (size_t)e->off + 30 > z->len || r32(z->buf + e->off) != 0x04034b50) return NULL;
    size_t dpos = (size_t)e->off + 30 + r16(z->buf + e->off + 26) + r16(z->buf + e->off + 28);
    if (dpos > z->len || e->csize > z->len - dpos) return NULL;
    uint8_t *out = kmalloc((size_t)e->usize + 1);
    if (!out) return NULL;
    if (e->method == 0) {
        if (e->csize != e->usize) { kfree(out); return NULL; }
        memcpy(out, z->buf + dpos, e->usize);
    } else if (e->method == 8) {
        int got = raw_inflate(z->buf + dpos, e->csize, out, e->usize);
        if (got < 0 || (uint32_t)got != e->usize) { kfree(out); return NULL; }
    } else { kfree(out); return NULL; }
    out[e->usize] = 0;
    if (crc32_calc(0, out, e->usize) != e->crc) { kfree(out); return NULL; }
    if (outlen) *outlen = e->usize;
    return out;
}

/* ---- writer: stored entries ---- */
void zipw_init(zipw_t *w) { w->buf = NULL; w->len = w->cap = 0; w->n = 0; w->e = kmalloc(sizeof(w->e[0]) * ZIP_MAXENT); w->bad = !w->e; }

static bool wgrow(zipw_t *w, size_t add) {
    if (w->bad) return false;
    if (w->len + add <= w->cap) return true;
    size_t nc = w->cap ? w->cap : 4096;
    while (nc < w->len + add) nc *= 2;
    uint8_t *nb = kmalloc(nc);
    if (!nb) { w->bad = true; return false; }
    if (w->buf) { memcpy(nb, w->buf, w->len); kfree(w->buf); }
    w->buf = nb; w->cap = nc;
    return true;
}
static void w16(zipw_t *w, uint32_t v) { w->buf[w->len++] = (uint8_t)v; w->buf[w->len++] = (uint8_t)(v >> 8); }
static void w32(zipw_t *w, uint32_t v) { w16(w, v & 0xFFFF); w16(w, v >> 16); }

bool zipw_add(zipw_t *w, const char *name, const void *data, size_t len) {
    size_t nl = kstrlen(name);
    if (w->bad || w->n >= ZIP_MAXENT || nl >= 96 || len > 0x7FFFFFFF || !wgrow(w, 30 + nl + len)) { w->bad = true; return false; }
    uint32_t crc = crc32_calc(0, data, len);
    w->e[w->n].crc = crc; w->e[w->n].size = (uint32_t)len; w->e[w->n].off = (uint32_t)w->len;
    kstrcpy_n(w->e[w->n].name, name, sizeof w->e[0].name);
    w->n++;
    w32(w, 0x04034b50); w16(w, 20); w16(w, 0); w16(w, 0); w16(w, 0); w16(w, 0x2821);
    w32(w, crc); w32(w, (uint32_t)len); w32(w, (uint32_t)len); w16(w, (uint32_t)nl); w16(w, 0);
    memcpy(w->buf + w->len, name, nl); w->len += nl;
    if (len) memcpy(w->buf + w->len, data, len);
    w->len += len;
    return true;
}

uint8_t *zipw_finish(zipw_t *w, size_t *outlen) {
    if (w->bad) { if (w->buf) kfree(w->buf); if (w->e) kfree(w->e); return NULL; }
    size_t cd = w->len;
    for (int i = 0; i < w->n; i++) {
        size_t nl = kstrlen(w->e[i].name);
        if (!wgrow(w, 46 + nl)) { if (w->buf) kfree(w->buf); kfree(w->e); return NULL; }
        w32(w, 0x02014b50); w16(w, 20); w16(w, 20); w16(w, 0); w16(w, 0); w16(w, 0); w16(w, 0x2821);
        w32(w, w->e[i].crc); w32(w, w->e[i].size); w32(w, w->e[i].size); w16(w, (uint32_t)nl); w16(w, 0); w16(w, 0);
        w16(w, 0); w16(w, 0); w32(w, 0); w32(w, w->e[i].off);
        memcpy(w->buf + w->len, w->e[i].name, nl); w->len += nl;
    }
    size_t cdsz = w->len - cd;
    if (!wgrow(w, 22)) { if (w->buf) kfree(w->buf); kfree(w->e); return NULL; }
    w32(w, 0x06054b50); w16(w, 0); w16(w, 0); w16(w, (uint32_t)w->n); w16(w, (uint32_t)w->n); w32(w, (uint32_t)cdsz); w32(w, (uint32_t)cd); w16(w, 0);
    kfree(w->e);
    if (outlen) *outlen = w->len;
    return w->buf;
}
