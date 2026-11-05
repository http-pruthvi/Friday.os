#include "kernel.h"

/* ================= inflate (puff-style) ================= */
typedef struct { uint16_t count[16]; uint16_t symbol[288]; } huff_t;
typedef struct {
    const uint8_t *src, *end;
    uint32_t bitbuf; int bitcnt;
    uint8_t *dst; size_t dpos, dcap;
    int err;
} inf_t;

static int ibits(inf_t *s, int need) {
    uint32_t v = s->bitbuf;
    while (s->bitcnt < need) {
        if (s->src >= s->end) { s->err = 1; return 0; }
        v |= (uint32_t)*s->src++ << s->bitcnt;
        s->bitcnt += 8;
    }
    s->bitbuf = v >> need;
    s->bitcnt -= need;
    return (int)(v & ((1u << need) - 1));
}

static int hconstruct(huff_t *h, const uint16_t *len, int n) {
    uint16_t offs[16];
    for (int i = 0; i < 16; i++) h->count[i] = 0;
    for (int i = 0; i < n; i++) h->count[len[i]]++;
    if (h->count[0] == n) return 0;
    int left = 1;
    for (int l = 1; l < 16; l++) { left <<= 1; left -= h->count[l]; if (left < 0) return left; }
    offs[1] = 0;
    for (int l = 1; l < 15; l++) offs[l + 1] = (uint16_t)(offs[l] + h->count[l]);
    for (int i = 0; i < n; i++) if (len[i]) h->symbol[offs[len[i]]++] = (uint16_t)i;
    return left;
}

static int hdecode(inf_t *s, const huff_t *h) {
    int code = 0, first = 0, index = 0;
    for (int l = 1; l < 16; l++) {
        code |= ibits(s, 1);
        if (s->err) return -1;
        int count = h->count[l];
        if (code - count < first) return h->symbol[index + (code - first)];
        index += count; first += count; first <<= 1; code <<= 1;
    }
    return -1;
}

static const uint16_t LBASE[29] = {3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258};
static const uint16_t LEXT[29]  = {0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0};
static const uint16_t DBASE[30] = {1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,1025,1537,2049,3073,4097,6145,8193,12289,16385,24577};
static const uint16_t DEXT[30]  = {0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,7,7,8,8,9,9,10,10,11,11,12,12,13,13};

static int codes(inf_t *s, const huff_t *lc, const huff_t *dc) {
    for (;;) {
        int sym = hdecode(s, lc);
        if (sym < 0) return -1;
        if (sym < 256) {
            if (s->dpos >= s->dcap) return -1;
            s->dst[s->dpos++] = (uint8_t)sym;
        } else if (sym == 256) return 0;
        else {
            sym -= 257;
            if (sym >= 29) return -1;
            int len = LBASE[sym] + ibits(s, LEXT[sym]);
            int ds = hdecode(s, dc);
            if (ds < 0 || ds >= 30) return -1;
            size_t dist = (size_t)DBASE[ds] + (size_t)ibits(s, DEXT[ds]);
            if (s->err || dist > s->dpos || s->dpos + (size_t)len > s->dcap) return -1;
            for (int i = 0; i < len; i++) { s->dst[s->dpos] = s->dst[s->dpos - dist]; s->dpos++; }
        }
    }
}

static int inflate_block_dynamic(inf_t *s) {
    static const uint8_t order[19] = {16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15};
    uint16_t lengths[320];
    huff_t lc, dc;
    int nlen = ibits(s, 5) + 257, ndist = ibits(s, 5) + 1, ncode = ibits(s, 4) + 4;
    if (nlen > 286 || ndist > 30) return -1;
    int i;
    for (i = 0; i < 19; i++) lengths[i] = 0;
    for (i = 0; i < ncode; i++) lengths[order[i]] = (uint16_t)ibits(s, 3);
    if (hconstruct(&lc, lengths, 19) != 0) return -1;
    i = 0;
    while (i < nlen + ndist) {
        int sym = hdecode(s, &lc);
        if (sym < 0) return -1;
        if (sym < 16) lengths[i++] = (uint16_t)sym;
        else {
            int len = 0, rep;
            if (sym == 16) { if (i == 0) return -1; len = lengths[i - 1]; rep = 3 + ibits(s, 2); }
            else if (sym == 17) rep = 3 + ibits(s, 3);
            else rep = 11 + ibits(s, 7);
            if (i + rep > nlen + ndist) return -1;
            while (rep--) lengths[i++] = (uint16_t)len;
        }
    }
    if (lengths[256] == 0) return -1;
    int e = hconstruct(&lc, lengths, nlen);
    if (e < 0 || (e > 0 && nlen - lc.count[0] != 1)) return -1;
    e = hconstruct(&dc, lengths + nlen, ndist);
    if (e < 0 || (e > 0 && ndist - dc.count[0] != 1)) return -1;
    return codes(s, &lc, &dc);
}

/* raw DEFLATE stream (zip) or zlib stream (png) -> dst; returns bytes or -1 */
static int inflate_core(const uint8_t *src, size_t n, uint8_t *dst, size_t cap) {
    inf_t s = { src, src + n, 0, 0, dst, 0, cap, 0 };
    int last;
    do {
        last = ibits(&s, 1);
        int type = ibits(&s, 2);
        if (s.err) return -1;
        if (type == 0) {
            s.bitbuf = 0; s.bitcnt = 0;
            if (s.src + 4 > s.end) return -1;
            unsigned len = s.src[0] | (unsigned)s.src[1] << 8;
            s.src += 4;
            if (s.src + len > s.end || s.dpos + len > cap) return -1;
            for (unsigned i = 0; i < len; i++) dst[s.dpos++] = *s.src++;
        } else if (type == 1) {
            uint16_t l[288]; huff_t lc, dc;
            int i;
            for (i = 0; i < 144; i++) l[i] = 8;
            for (; i < 256; i++) l[i] = 9;
            for (; i < 280; i++) l[i] = 7;
            for (; i < 288; i++) l[i] = 8;
            hconstruct(&lc, l, 288);
            for (i = 0; i < 30; i++) l[i] = 5;
            hconstruct(&dc, l, 30);
            if (codes(&s, &lc, &dc) < 0) return -1;
        } else if (type == 2) {
            if (inflate_block_dynamic(&s) < 0) return -1;
        } else return -1;
    } while (!last);
    return (int)s.dpos;
}

int raw_inflate(const uint8_t *src, size_t n, uint8_t *dst, size_t cap) { return inflate_core(src, n, dst, cap); }
int zinflate(const uint8_t *src, size_t n, uint8_t *dst, size_t cap) { if (n < 6) return -1; return inflate_core(src + 2, n - 2, dst, cap); }

