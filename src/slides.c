#include "slides.h"

const uint32_t SL_BG_RGB[SL_BGS] = { 0x00FFFFFF, 0x001C1C1E, 0x000A58CA, 0x001E8E3E, 0x00FFF3E0, 0x005B3FA0 };
const uint32_t SL_FG_RGB[SL_BGS] = { 0x001D1D1F, 0x00FFFFFF, 0x00FFFFFF, 0x00FFFFFF, 0x003E2723, 0x00FFFFFF };
const uint32_t SL_TC_RGB[8] = { 0, 0x00D92D20, 0x00E8710A, 0x001E8E3E, 0x000A58CA, 0x008E44AD, 0x006E6E73, 0x00FFD60A };

static void slide_init(slide_t *s, int layout, int bg) { memset(s, 0, sizeof *s); s->layout = (uint8_t)layout; s->bg = (uint8_t)bg; s->tf = SLF_DEFAULT_TITLE; s->bf = SLF_DEFAULT_BODY; }
int slide_obj_add(slide_t *s, int kind, int x, int y, int w, int h) {
    if (s->nobj >= SL_OBJS) return -1;
    sobj_t *o = &s->o[s->nobj]; memset(o, 0, sizeof *o);
    o->kind = (uint8_t)kind; o->x = (int16_t)x; o->y = (int16_t)y; o->w = (int16_t)w; o->h = (int16_t)h; o->tf = SLF_DEFAULT_BODY;
    o->fill = (kind == SO_TEXT || kind >= SO_LINE) ? 0 : 4;
    if (kind >= SO_LINE) o->tf = 0;
    return s->nobj++;
}
uint32_t sobj_text_rgb(const slide_t *s, const sobj_t *o) {
    int c = SLF_COL(o->tf);
    if (c) return SL_TC_RGB[c];
    if (!o->fill) return SL_FG_RGB[s->bg];
    uint32_t f = SL_TC_RGB[o->fill]; int lum = (int)((f >> 16) & 255) * 3 + (int)((f >> 8) & 255) * 6 + (int)(f & 255);
    return lum < 1500 ? 0x00FFFFFF : 0x001D1D1F;
}
void slide_obj_del(slide_t *s, int i) { if (i < 0 || i >= s->nobj) return; memmove(&s->o[i], &s->o[i + 1], sizeof(sobj_t) * (size_t)(s->nobj - i - 1)); s->nobj--; }
int slide_obj_z(slide_t *s, int i, bool front) {
    if (i < 0 || i >= s->nobj) return i;
    sobj_t t = s->o[i];
    if (front) { memmove(&s->o[i], &s->o[i + 1], sizeof(sobj_t) * (size_t)(s->nobj - i - 1)); s->o[s->nobj - 1] = t; return s->nobj - 1; }
    memmove(&s->o[1], &s->o[0], sizeof(sobj_t) * (size_t)i); s->o[0] = t; return 0;
}
/* ---- picture pool ---- */
static void media_free_one(smedia_t *m) { kfree(m->data); kfree(m->px); kfree(m->sc); memset(m, 0, sizeof *m); }
static void media_free_all(deck_t *d) { for (int i = 0; i < d->nmedia; i++) media_free_one(&d->media[i]); d->nmedia = 0; }
int deck_media_add(deck_t *d, const uint8_t *file, size_t n) {
    if (d->nmedia >= SL_MEDIA || n < 16) return -1;
    size_t tot = n; for (int i = 0; i < d->nmedia; i++) tot += d->media[i].n;
    if (tot > SL_MEDIA_BYTES) return -1;
    smedia_t *m = &d->media[d->nmedia]; memset(m, 0, sizeof *m);
    m->data = kmalloc(n); if (!m->data) return -1;
    memcpy(m->data, file, n); m->n = (uint32_t)n;
    if (!img_decode(file, n, &m->px, &m->w, &m->h) || m->w < 1 || m->h < 1) { media_free_one(m); return -1; }
    return d->nmedia++;
}
const uint32_t *media_scaled(smedia_t *m, int w, int h) {
    if (!m->px || w < 1 || h < 1 || w > 1600 || h > 1000) return NULL;
    if (m->sc && m->scw == w && m->sch == h) return m->sc;
    uint32_t *nb = kmalloc((size_t)w * (size_t)h * 4); if (!nb) return NULL;
    for (int y = 0; y < h; y++) { const uint32_t *row = m->px + (size_t)(y * m->h / h) * (size_t)m->w; for (int x = 0; x < w; x++) nb[(size_t)y * (size_t)w + (size_t)x] = row[x * m->w / w]; }
    kfree(m->sc); m->sc = nb; m->scw = w; m->sch = h;
    return nb;
}
static const char B64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
static size_t b64_enc(const uint8_t *in, size_t n, char *out) {
    size_t o = 0;
    for (size_t i = 0; i < n; i += 3) {
        uint32_t v = (uint32_t)in[i] << 16 | (i + 1 < n ? (uint32_t)in[i + 1] << 8 : 0) | (i + 2 < n ? in[i + 2] : 0);
        out[o++] = B64[v >> 18]; out[o++] = B64[(v >> 12) & 63]; out[o++] = i + 1 < n ? B64[(v >> 6) & 63] : '='; out[o++] = i + 2 < n ? B64[v & 63] : '=';
    }
    return o;
}
static int b64_val(char c) { return c >= 'A' && c <= 'Z' ? c - 'A' : c >= 'a' && c <= 'z' ? c - 'a' + 26 : c >= '0' && c <= '9' ? c - '0' + 52 : c == '+' ? 62 : c == '/' ? 63 : -1; }
static size_t b64_dec(const char *in, size_t n, uint8_t *out) {
    size_t o = 0; uint32_t acc = 0; int bits = 0;
    for (size_t i = 0; i < n; i++) { int v = b64_val(in[i]); if (v < 0) continue; acc = (acc << 6) | (uint32_t)v; bits += 6; if (bits >= 8) { bits -= 8; out[o++] = (uint8_t)(acc >> bits); } }
    return o;
}
static void deck_take(deck_t *d, deck_t *t) {                         /* d becomes t (pictures included); t is emptied of pictures */
    media_free_all(d);
    *d = *t; memset(t->media, 0, sizeof t->media); t->nmedia = 0;
}
void deck_adopt(deck_t *d, deck_t *t) { deck_take(d, t); d->modified = false; }

deck_t *deck_new(void) { deck_t *d = kzalloc(sizeof *d); if (!d) return NULL; deck_clear(d); return d; }
void deck_free(deck_t *d) { if (d) media_free_all(d); kfree(d); }
void deck_clear(deck_t *d) { media_free_all(d); memset(d, 0, sizeof *d); d->n = 1; slide_init(&d->s[0], SL_LAY_TITLE, 0); }
bool deck_add(deck_t *d, int after, int layout) {
    if (d->n >= SL_MAX) return false;
    if (after < 0) after = 0;
    if (after >= d->n) after = d->n - 1;
    int at = after + 1;
    memmove(&d->s[at + 1], &d->s[at], sizeof(slide_t) * (size_t)(d->n - at));
    slide_init(&d->s[at], layout, d->s[after].bg);
    d->n++; d->modified = true; return true;
}
bool deck_dup(deck_t *d, int idx) {
    if (d->n >= SL_MAX || idx < 0 || idx >= d->n) return false;
    memmove(&d->s[idx + 2], &d->s[idx + 1], sizeof(slide_t) * (size_t)(d->n - idx - 1));
    d->s[idx + 1] = d->s[idx]; d->n++; d->modified = true; return true;
}
void deck_del(deck_t *d, int idx) {
    if (idx < 0 || idx >= d->n) return;
    if (d->n == 1) { slide_init(&d->s[0], SL_LAY_TITLE, d->s[0].bg); d->modified = true; return; }
    memmove(&d->s[idx], &d->s[idx + 1], sizeof(slide_t) * (size_t)(d->n - idx - 1));
    d->n--; d->modified = true;
}
bool deck_move(deck_t *d, int idx, int to) {
    if (idx < 0 || idx >= d->n || to < 0 || to >= d->n || idx == to) return false;
    slide_t tmp = d->s[idx];
    if (to > idx) memmove(&d->s[idx], &d->s[idx + 1], sizeof(slide_t) * (size_t)(to - idx));
    else memmove(&d->s[to + 1], &d->s[to], sizeof(slide_t) * (size_t)(idx - to));
    d->s[to] = tmp; d->modified = true; return true;
}

/* ---- native format: "FSL1\n", per slide: "S\t<layout>\t<bg>\n", "T\t<title>\n", "B\t<body line>\n" ---- */
int deck_save_native(const deck_t *d, uint8_t **out, bool with_media) {
    size_t cap = 16;
    if (with_media) for (int i = 0; i < d->nmedia; i++) cap += (size_t)d->media[i].n * 4 / 3 + 64;
    for (int i = 0; i < d->n; i++) cap += 64 + kstrlen(d->s[i].title) + kstrlen(d->s[i].body) * 2 + 16 + (size_t)d->s[i].nobj * (SL_OTEXT + 60);
    char *b = kmalloc(cap); if (!b) return -1;
    size_t n = 0;
    memcpy(b, "FSL1\n", 5); n = 5;
    if (with_media) for (int i = 0; i < d->nmedia; i++) { n += (size_t)ksnprintf(b + n, cap - n, "M\t%d\t", i); n += b64_enc(d->media[i].data, d->media[i].n, b + n); b[n++] = '\n'; }
    for (int i = 0; i < d->n; i++) {
        const slide_t *s = &d->s[i];
        n += (size_t)ksnprintf(b + n, cap - n, "S\t%d\t%d\nF\t%d\t%d\nT\t%s\n", s->layout, s->bg, s->tf, s->bf, s->title);
        for (int k = 0; k < s->nobj; k++) {
            const sobj_t *o = &s->o[k];
            if (o->kind == SO_PIC) { n += (size_t)ksnprintf(b + n, cap - n, "P\t%d\t%d\t%d\t%d\t%d\n", o->x, o->y, o->w, o->h, o->media); continue; }
            n += (size_t)ksnprintf(b + n, cap - n, "O\t%d\t%d\t%d\t%d\t%d\t%d\t%d\t%s\n", o->kind, o->fill, o->x, o->y, o->w, o->h, o->tf, o->text);
        }
        const char *p = s->body;
        for (;;) {
            const char *e = p; while (*e && *e != '\n') e++;
            if (e > p || *e) { n += (size_t)ksnprintf(b + n, cap - n, "B\t"); memcpy(b + n, p, (size_t)(e - p)); n += (size_t)(e - p); b[n++] = '\n'; }
            if (!*e) break;
            p = e + 1;
        }
    }
    *out = (uint8_t *)b; return (int)n;
}
bool deck_load_native(deck_t *d, const uint8_t *buf, int len, bool keep_media) {
    if (len < 5 || memcmp(buf, "FSL1\n", 5)) return false;
    deck_t *t = deck_new(); if (!t) return false;
    t->n = 0;
    int i = 5, blen = 0;
    while (i < len) {
        int e = i; while (e < len && buf[e] != '\n') e++;
        if (e - i >= 2 && buf[i + 1] == '\t') {
            char k = (char)buf[i]; const char *v = (const char *)buf + i + 2; int vl = e - i - 2;
            if (k == 'M') {
                int idx = 0, j = 0; while (j < vl && v[j] >= '0' && v[j] <= '9') idx = idx * 10 + (v[j++] - '0'); if (j < vl) j++;
                if (idx == t->nmedia && idx < SL_MEDIA && !keep_media) {
                    uint8_t *raw = kmalloc((size_t)(vl - j) * 3 / 4 + 8);
                    if (raw) { size_t rn = b64_dec(v + j, (size_t)(vl - j), raw); if (deck_media_add(t, raw, rn) < 0) { smedia_t *m = &t->media[t->nmedia]; memset(m, 0, sizeof *m); t->media[t->nmedia].n = 0; t->nmedia++; } kfree(raw); }
                }
            } else if (k == 'S') {
                if (t->n >= SL_MAX) break;
                slide_t *s = &t->s[t->n++]; slide_init(s, 1, 0); blen = 0;
                int lay = 0, bg = 0, j = 0;
                while (j < vl && v[j] >= '0' && v[j] <= '9') lay = lay * 10 + (v[j++] - '0');
                if (j < vl) j++;
                while (j < vl && v[j] >= '0' && v[j] <= '9') bg = bg * 10 + (v[j++] - '0');
                s->layout = (uint8_t)(lay < SL_LAYOUTS ? lay : 1); s->bg = (uint8_t)(bg < SL_BGS ? bg : 0);
            } else if (t->n > 0) {
                slide_t *s = &t->s[t->n - 1];
                if (k == 'P') {
                    int val[5], nv = 0, j = 0;
                    while (nv < 5 && j < vl) { int sg = 1, a = 0; if (v[j] == '-') { sg = -1; j++; } while (j < vl && v[j] >= '0' && v[j] <= '9') a = a * 10 + (v[j++] - '0'); val[nv++] = sg * a; if (j < vl) j++; }
                    if (nv == 5 && s->nobj < SL_OBJS) { sobj_t *o = &s->o[s->nobj]; memset(o, 0, sizeof *o); o->kind = SO_PIC; o->x = (int16_t)val[0]; o->y = (int16_t)val[1]; o->w = (int16_t)val[2]; o->h = (int16_t)val[3]; o->media = (uint8_t)val[4]; o->tf = SLF_DEFAULT_BODY; s->nobj++; }
                }
                else if (k == 'O') {
                    if (s->nobj < SL_OBJS) {
                        sobj_t *o = &s->o[s->nobj]; int val[7], nv = 0, j = 0;
                        while (nv < 7 && j < vl) { int sg = 1, a = 0; if (v[j] == '-') { sg = -1; j++; } while (j < vl && v[j] >= '0' && v[j] <= '9') a = a * 10 + (v[j++] - '0'); val[nv++] = sg * a; if (j < vl) j++; }
                        if (nv == 7) {
                            memset(o, 0, sizeof *o);
                            o->kind = (uint8_t)((val[0] < 4 || val[0] == SO_LINE || val[0] == SO_ARROW) ? (val[0] < 0 ? 0 : val[0]) : 0); o->fill = (uint8_t)(val[1] & 7); o->x = (int16_t)val[2]; o->y = (int16_t)val[3]; o->w = (int16_t)val[4]; o->h = (int16_t)val[5]; o->tf = (uint16_t)(val[6] & 0x3FF);
                            int c = vl - j; if (c > SL_OTEXT - 1) c = SL_OTEXT - 1; if (c > 0) memcpy(o->text, v + j, (size_t)c);
                            s->nobj++;
                        }
                    }
                }
                else if (k == 'F') { int a = 0, b2 = 0, j = 0; while (j < vl && v[j] >= '0' && v[j] <= '9') a = a * 10 + (v[j++] - '0'); if (j < vl) j++; while (j < vl && v[j] >= '0' && v[j] <= '9') b2 = b2 * 10 + (v[j++] - '0'); s->tf = (uint16_t)(a & 0x3FF); s->bf = (uint16_t)(b2 & 0x3FF); }
                else if (k == 'T') { int c = vl < SL_TITLE - 1 ? vl : SL_TITLE - 1; memcpy(s->title, v, (size_t)c); s->title[c] = 0; }
                else if (k == 'B') {
                    if (blen > 0 && blen < SL_BODY - 1) s->body[blen++] = '\n';
                    int c = vl; if (c > SL_BODY - 1 - blen) c = SL_BODY - 1 - blen;
                    if (c > 0) { memcpy(s->body + blen, v, (size_t)c); blen += c; }
                    s->body[blen] = 0;
                }
            }
        }
        i = e + 1;
    }
    bool ok = t->n > 0;
    if (ok) {
        if (keep_media) { smedia_t keep[SL_MEDIA]; int nk = d->nmedia; memcpy(keep, d->media, sizeof keep); *d = *t; memcpy(d->media, keep, sizeof keep); d->nmedia = nk; memset(t->media, 0, sizeof t->media); t->nmedia = 0; }
        else deck_take(d, t);
        for (int i = 0; i < d->n; i++) for (int k = 0; k < d->s[i].nobj; k++) if (d->s[i].o[k].kind == SO_PIC && (d->s[i].o[k].media >= d->nmedia || !d->media[d->s[i].o[k].media].px)) { slide_obj_del(&d->s[i], k); k--; }
        d->modified = false;
    }
    deck_free(t); return ok;
}
