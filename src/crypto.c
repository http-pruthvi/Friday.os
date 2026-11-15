#include "crypto.h"

/* ---- SHA-256 ---- */
static const uint32_t K[64] = {
0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2 };
#define ROR(x,n) (((x) >> (n)) | ((x) << (32 - (n))))

static void sha_block(sha256_t *c, const uint8_t *p) {
    uint32_t w[64], a, b, cc, d, e, f, g, h;
    for (int i = 0; i < 16; i++) w[i] = (uint32_t)p[4*i] << 24 | (uint32_t)p[4*i+1] << 16 | (uint32_t)p[4*i+2] << 8 | p[4*i+3];
    for (int i = 16; i < 64; i++) {
        uint32_t s0 = ROR(w[i-15], 7) ^ ROR(w[i-15], 18) ^ (w[i-15] >> 3);
        uint32_t s1 = ROR(w[i-2], 17) ^ ROR(w[i-2], 19) ^ (w[i-2] >> 10);
        w[i] = w[i-16] + s0 + w[i-7] + s1;
    }
    a = c->h[0]; b = c->h[1]; cc = c->h[2]; d = c->h[3]; e = c->h[4]; f = c->h[5]; g = c->h[6]; h = c->h[7];
    for (int i = 0; i < 64; i++) {
        uint32_t t1 = h + (ROR(e, 6) ^ ROR(e, 11) ^ ROR(e, 25)) + ((e & f) ^ (~e & g)) + K[i] + w[i];
        uint32_t t2 = (ROR(a, 2) ^ ROR(a, 13) ^ ROR(a, 22)) + ((a & b) ^ (a & cc) ^ (b & cc));
        h = g; g = f; f = e; e = d + t1; d = cc; cc = b; b = a; a = t1 + t2;
    }
    c->h[0] += a; c->h[1] += b; c->h[2] += cc; c->h[3] += d; c->h[4] += e; c->h[5] += f; c->h[6] += g; c->h[7] += h;
}

void sha256_init(sha256_t *c) {
    static const uint32_t iv[8] = { 0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19 };
    for (int i = 0; i < 8; i++) c->h[i] = iv[i];
    c->len = 0; c->n = 0;
}
void sha256_update(sha256_t *c, const void *data, size_t n) {
    const uint8_t *d = data;
    c->len += n;
    while (n) {
        size_t k = 64 - c->n; if (k > n) k = n;
        for (size_t i = 0; i < k; i++) c->buf[c->n + i] = d[i];
        c->n += k; d += k; n -= k;
        if (c->n == 64) { sha_block(c, c->buf); c->n = 0; }
    }
}
void sha256_final(sha256_t *c, uint8_t out[32]) {
    uint64_t bits = c->len * 8;
    uint8_t pad = 0x80;
    sha256_update(c, &pad, 1);
    pad = 0;
    while (c->n != 56) sha256_update(c, &pad, 1);
    uint8_t lb[8];
    for (int i = 0; i < 8; i++) lb[i] = (uint8_t)(bits >> (56 - 8 * i));
    sha256_update(c, lb, 8);
    for (int i = 0; i < 8; i++) { out[4*i] = (uint8_t)(c->h[i] >> 24); out[4*i+1] = (uint8_t)(c->h[i] >> 16); out[4*i+2] = (uint8_t)(c->h[i] >> 8); out[4*i+3] = (uint8_t)c->h[i]; }
}

void hmac_sha256(const uint8_t *key, size_t kl, const uint8_t *msg, size_t ml, uint8_t out[32]) {
    uint8_t k[64] = {0}, ip[64], op[64], in[32];
    sha256_t c;
    if (kl > 64) { sha256_init(&c); sha256_update(&c, key, kl); sha256_final(&c, k); } else for (size_t i = 0; i < kl; i++) k[i] = key[i];
    for (int i = 0; i < 64; i++) { ip[i] = k[i] ^ 0x36; op[i] = k[i] ^ 0x5c; }
    sha256_init(&c); sha256_update(&c, ip, 64); sha256_update(&c, msg, ml); sha256_final(&c, in);
    sha256_init(&c); sha256_update(&c, op, 64); sha256_update(&c, in, 32); sha256_final(&c, out);
}

/* TLS 1.2 PRF = P_SHA256(secret, label + seed). Seed up to 128 bytes. */
void tls12_prf(const uint8_t *secret, size_t sl, const char *label, const uint8_t *seed, size_t seedl, uint8_t *out, size_t outl) {
    uint8_t ls[160], a[32], buf[32 + 160], t[32];
    size_t ll = 0, n = 0;
    while (label[ll]) { ls[ll] = (uint8_t)label[ll]; ll++; }
    for (size_t i = 0; i < seedl; i++) ls[ll + i] = seed[i];
    size_t lsl = ll + seedl;
    hmac_sha256(secret, sl, ls, lsl, a);
    while (n < outl) {
        for (int i = 0; i < 32; i++) buf[i] = a[i];
        for (size_t i = 0; i < lsl; i++) buf[32 + i] = ls[i];
        hmac_sha256(secret, sl, buf, 32 + lsl, t);
        for (int i = 0; i < 32 && n < outl; i++) out[n++] = t[i];
        hmac_sha256(secret, sl, a, 32, a);
    }
}

/* ---- AES-128 + GCM (compact, not constant-time) ---- */
static uint8_t sbox[256];
static int sbox_ready;
static uint8_t xt(uint8_t x) { return (uint8_t)((x << 1) ^ ((x >> 7) * 0x1b)); }
static void make_sbox(void) {
    uint8_t p = 1, q = 1;
    do {
        p = p ^ (uint8_t)(p << 1) ^ (uint8_t)((p & 0x80) ? 0x1b : 0);
        q ^= (uint8_t)(q << 1); q ^= (uint8_t)(q << 2); q ^= (uint8_t)(q << 4); if (q & 0x80) q ^= 0x09;
        uint8_t x = q ^ (uint8_t)((q << 1) | (q >> 7)) ^ (uint8_t)((q << 2) | (q >> 6)) ^ (uint8_t)((q << 3) | (q >> 5)) ^ (uint8_t)((q << 4) | (q >> 4));
        sbox[p] = x ^ 0x63;
    } while (p != 1);
    sbox[0] = 0x63;
    sbox_ready = 1;
}

static void aes_expand(uint8_t *rk, const uint8_t *key, int nk) {          /* nk = key words: 4 (AES-128) or 8 (AES-256) */
    uint8_t rc = 1;
    int total = 16 * (nk + 7);
    for (int i = 0; i < 4 * nk; i++) rk[i] = key[i];
    for (int i = 4 * nk; i < total; i += 4) {
        uint8_t t[4] = { rk[i-4], rk[i-3], rk[i-2], rk[i-1] };
        if ((i / 4) % nk == 0) {
            uint8_t u = t[0];
            t[0] = sbox[t[1]] ^ rc; t[1] = sbox[t[2]]; t[2] = sbox[t[3]]; t[3] = sbox[u];
            rc = xt(rc);
        } else if (nk > 6 && (i / 4) % nk == 4) {
            for (int j = 0; j < 4; j++) t[j] = sbox[t[j]];
        }
        for (int j = 0; j < 4; j++) rk[i + j] = rk[i - 4 * nk + j] ^ t[j];
    }
}

static void aes_enc(const uint8_t *rk, int nr, const uint8_t in[16], uint8_t out[16]) {
    uint8_t s[16];
    for (int i = 0; i < 16; i++) s[i] = in[i] ^ rk[i];
    for (int r = 1; r <= nr; r++) {
        uint8_t t[16];
        for (int i = 0; i < 16; i++) t[i] = sbox[s[i]];
        /* shift rows: state is column-major, s[4*c + r] */
        uint8_t u[16];
        for (int c = 0; c < 4; c++) for (int rr = 0; rr < 4; rr++) u[4*c + rr] = t[4*((c + rr) & 3) + rr];
        if (r < nr) {
            for (int c = 0; c < 4; c++) {
                uint8_t *a = u + 4*c, a0 = a[0], a1 = a[1], a2 = a[2], a3 = a[3];
                uint8_t all = a0 ^ a1 ^ a2 ^ a3;
                a[0] = a0 ^ all ^ xt(a0 ^ a1);
                a[1] = a1 ^ all ^ xt(a1 ^ a2);
                a[2] = a2 ^ all ^ xt(a2 ^ a3);
                a[3] = a3 ^ all ^ xt(a3 ^ a0);
            }
        }
        for (int i = 0; i < 16; i++) s[i] = u[i] ^ rk[16*r + i];
    }
    for (int i = 0; i < 16; i++) out[i] = s[i];
}

static void gmul(uint8_t x[16], const uint8_t h[16]) {            /* x = x * h in GF(2^128), GCM bit order */
    uint8_t z[16] = {0}, v[16];
    for (int i = 0; i < 16; i++) v[i] = h[i];
    for (int i = 0; i < 128; i++) {
        if ((x[i >> 3] >> (7 - (i & 7))) & 1) for (int j = 0; j < 16; j++) z[j] ^= v[j];
        int lsb = v[15] & 1;
        for (int j = 15; j > 0; j--) v[j] = (uint8_t)((v[j] >> 1) | (v[j-1] << 7));
        v[0] >>= 1;
        if (lsb) v[0] ^= 0xe1;
    }
    for (int i = 0; i < 16; i++) x[i] = z[i];
}

static void ghash_upd(uint8_t y[16], const uint8_t h[16], const uint8_t *d, size_t n) {
    while (n) {
        size_t k = n < 16 ? n : 16;
        for (size_t i = 0; i < k; i++) y[i] ^= d[i];
        gmul(y, h);
        d += k; n -= k;
    }
}

static void aesgcm_setup(aesgcm_t *g, const uint8_t *key, int nk) {
    if (!sbox_ready) make_sbox();
    aes_expand(g->rk, key, nk);
    g->nr = nk + 6;
    uint8_t z[16] = {0};
    aes_enc(g->rk, g->nr, z, g->h);
}
void aesgcm_init(aesgcm_t *g, const uint8_t key[16]) { aesgcm_setup(g, key, 4); }
void aesgcm_init256(aesgcm_t *g, const uint8_t key[32]) { aesgcm_setup(g, key, 8); }

static void gcm_crypt(const aesgcm_t *g, const uint8_t iv[12], const uint8_t *in, size_t n, uint8_t *out) {
    uint8_t ctr[16], ks[16];
    for (int i = 0; i < 12; i++) ctr[i] = iv[i];
    uint32_t c = 2;
    for (size_t o = 0; o < n; o += 16) {
        ctr[12] = (uint8_t)(c >> 24); ctr[13] = (uint8_t)(c >> 16); ctr[14] = (uint8_t)(c >> 8); ctr[15] = (uint8_t)c; c++;
        aes_enc(g->rk, g->nr, ctr, ks);
        size_t k = n - o < 16 ? n - o : 16;
        for (size_t i = 0; i < k; i++) out[o + i] = in[o + i] ^ ks[i];
    }
}

static void gcm_tag(const aesgcm_t *g, const uint8_t iv[12], const uint8_t *aad, size_t al, const uint8_t *ct, size_t n, uint8_t tag[16]) {
    uint8_t y[16] = {0}, lb[16], j0[16], ek[16];
    ghash_upd(y, g->h, aad, al);
    ghash_upd(y, g->h, ct, n);
    uint64_t ab = (uint64_t)al * 8, cb = (uint64_t)n * 8;
    for (int i = 0; i < 8; i++) { lb[i] = (uint8_t)(ab >> (56 - 8*i)); lb[8 + i] = (uint8_t)(cb >> (56 - 8*i)); }
    ghash_upd(y, g->h, lb, 16);
    for (int i = 0; i < 12; i++) j0[i] = iv[i];
    j0[12] = 0; j0[13] = 0; j0[14] = 0; j0[15] = 1;
    aes_enc(g->rk, g->nr, j0, ek);
    for (int i = 0; i < 16; i++) tag[i] = y[i] ^ ek[i];
}

void aesgcm_seal(const aesgcm_t *g, const uint8_t iv[12], const uint8_t *aad, size_t al, const uint8_t *in, size_t n, uint8_t *out, uint8_t tag[16]) {
    gcm_crypt(g, iv, in, n, out);
    gcm_tag(g, iv, aad, al, out, n, tag);
}
int aesgcm_open(const aesgcm_t *g, const uint8_t iv[12], const uint8_t *aad, size_t al, const uint8_t *in, size_t n, uint8_t *out, const uint8_t tag[16]) {
    uint8_t t[16], d = 0;
    gcm_tag(g, iv, aad, al, in, n, t);
    for (int i = 0; i < 16; i++) d |= t[i] ^ tag[i];
    if (d) return 0;
    gcm_crypt(g, iv, in, n, out);
    return 1;
}

/* ---- X25519 (TweetNaCl-style field arithmetic) ---- */
typedef int64_t gf[16];
static const gf c121665 = { 0xDB41, 1 };

static void car25519(gf o) {
    int64_t c;
    for (int i = 0; i < 16; i++) {
        o[i] += (1LL << 16);
        c = o[i] >> 16;
        o[(i + 1) * (i < 15)] += c - 1 + 37 * (c - 1) * (i == 15);
        o[i] -= c << 16;
    }
}
static void sel25519(gf p, gf q, int b) {
    int64_t c = ~((int64_t)b - 1);
    for (int i = 0; i < 16; i++) { int64_t t = c & (p[i] ^ q[i]); p[i] ^= t; q[i] ^= t; }
}
static void pack25519(uint8_t *o, const gf n) {
    gf m, t;
    for (int i = 0; i < 16; i++) t[i] = n[i];
    car25519(t); car25519(t); car25519(t);
    for (int j = 0; j < 2; j++) {
        m[0] = t[0] - 0xffed;
        for (int i = 1; i < 15; i++) { m[i] = t[i] - 0xffff - ((m[i-1] >> 16) & 1); m[i-1] &= 0xffff; }
        m[15] = t[15] - 0x7fff - ((m[14] >> 16) & 1);
        int b = (int)((m[15] >> 16) & 1);
        m[14] &= 0xffff;
        sel25519(t, m, 1 - b);
    }
    for (int i = 0; i < 16; i++) { o[2*i] = (uint8_t)(t[i] & 0xff); o[2*i+1] = (uint8_t)(t[i] >> 8); }
}
static void unpack25519(gf o, const uint8_t *n) {
    for (int i = 0; i < 16; i++) o[i] = n[2*i] + ((int64_t)n[2*i+1] << 8);
    o[15] &= 0x7fff;
}
static void fadd(gf o, const gf a, const gf b) { for (int i = 0; i < 16; i++) o[i] = a[i] + b[i]; }
static void fsub(gf o, const gf a, const gf b) { for (int i = 0; i < 16; i++) o[i] = a[i] - b[i]; }
static void fmul(gf o, const gf a, const gf b) {
    int64_t t[31];
    for (int i = 0; i < 31; i++) t[i] = 0;
    for (int i = 0; i < 16; i++) for (int j = 0; j < 16; j++) t[i + j] += a[i] * b[j];
    for (int i = 0; i < 15; i++) t[i] += 38 * t[i + 16];
    for (int i = 0; i < 16; i++) o[i] = t[i];
    car25519(o); car25519(o);
}
static void fsq(gf o, const gf a) { fmul(o, a, a); }
static void inv25519(gf o, const gf i) {
    gf c;
    for (int a = 0; a < 16; a++) c[a] = i[a];
    for (int a = 253; a >= 0; a--) { fsq(c, c); if (a != 2 && a != 4) fmul(c, c, i); }
    for (int a = 0; a < 16; a++) o[a] = c[a];
}

void x25519(uint8_t q[32], const uint8_t n[32], const uint8_t p[32]) {
    uint8_t z[32];
    int64_t x[80];
    gf a, b, c, d, e, f;
    for (int i = 0; i < 31; i++) z[i] = n[i];
    z[31] = (n[31] & 127) | 64;
    z[0] &= 248;
    unpack25519(x, p);
    for (int i = 0; i < 16; i++) { b[i] = x[i]; d[i] = a[i] = c[i] = 0; }
    a[0] = d[0] = 1;
    for (int i = 254; i >= 0; --i) {
        int r = (z[i >> 3] >> (i & 7)) & 1;
        sel25519(a, b, r); sel25519(c, d, r);
        fadd(e, a, c); fsub(a, a, c); fadd(c, b, d); fsub(b, b, d);
        fsq(d, e); fsq(f, a); fmul(a, c, a); fmul(c, b, e);
        fadd(e, a, c); fsub(a, a, c); fsq(b, a); fsub(c, d, f);
        fmul(a, c, c121665); fadd(a, a, d); fmul(c, c, a);
        fmul(a, d, f); fmul(d, b, x); fsq(b, e);
        sel25519(a, b, r); sel25519(c, d, r);
    }
    for (int i = 0; i < 16; i++) { x[i + 16] = a[i]; x[i + 32] = c[i]; x[i + 48] = b[i]; x[i + 64] = d[i]; }
    inv25519(x + 32, x + 32);
    fmul(x + 16, x + 16, x + 32);
    pack25519(q, x + 16);
}

/* ---- ChaCha20-Poly1305 (RFC 8439), integer-only. Poly1305 uses 5 x 26-bit limbs. ---- */
static uint32_t rol32(uint32_t v, int n) { return (v << n) | (v >> (32 - n)); }
static uint32_t ld32(const uint8_t *p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24); }
static void st32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }

#define QR(a, b, c, d) a += b; d ^= a; d = rol32(d, 16); c += d; b ^= c; b = rol32(b, 12); \
                       a += b; d ^= a; d = rol32(d, 8);  c += d; b ^= c; b = rol32(b, 7)

static void chacha_block(const uint8_t key[32], uint32_t ctr, const uint8_t nonce[12], uint8_t out[64]) {
    uint32_t s[16], x[16];
    s[0] = 0x61707865; s[1] = 0x3320646e; s[2] = 0x79622d32; s[3] = 0x6b206574;
    for (int i = 0; i < 8; i++) s[4 + i] = ld32(key + 4 * i);
    s[12] = ctr; s[13] = ld32(nonce); s[14] = ld32(nonce + 4); s[15] = ld32(nonce + 8);
    for (int i = 0; i < 16; i++) x[i] = s[i];
    for (int r = 0; r < 10; r++) {
        QR(x[0], x[4], x[8],  x[12]); QR(x[1], x[5], x[9],  x[13]); QR(x[2], x[6], x[10], x[14]); QR(x[3], x[7], x[11], x[15]);
        QR(x[0], x[5], x[10], x[15]); QR(x[1], x[6], x[11], x[12]); QR(x[2], x[7], x[8],  x[13]); QR(x[3], x[4], x[9],  x[14]);
    }
    for (int i = 0; i < 16; i++) st32(out + 4 * i, x[i] + s[i]);
}

static void chacha_xor(const uint8_t key[32], uint32_t ctr, const uint8_t nonce[12], const uint8_t *in, size_t n, uint8_t *out) {
    uint8_t ks[64];
    for (size_t o = 0; o < n; o += 64, ctr++) {
        chacha_block(key, ctr, nonce, ks);
        size_t k = n - o < 64 ? n - o : 64;
        for (size_t i = 0; i < k; i++) out[o + i] = in[o + i] ^ ks[i];
    }
}

typedef struct { uint32_t r[5], h[5], pad[4]; } poly_t;

static void poly_init(poly_t *p, const uint8_t key[32]) {
    p->r[0] = ld32(key) & 0x3ffffff;
    p->r[1] = (ld32(key + 3) >> 2) & 0x3ffff03;
    p->r[2] = (ld32(key + 6) >> 4) & 0x3ffc0ff;
    p->r[3] = (ld32(key + 9) >> 6) & 0x3f03fff;
    p->r[4] = (ld32(key + 12) >> 8) & 0x00fffff;
    for (int i = 0; i < 5; i++) p->h[i] = 0;
    for (int i = 0; i < 4; i++) p->pad[i] = ld32(key + 16 + 4 * i);
}

static void poly_block(poly_t *p, const uint8_t *m) {                  /* one full 16-byte block, high bit set */
    uint32_t r0 = p->r[0], r1 = p->r[1], r2 = p->r[2], r3 = p->r[3], r4 = p->r[4];
    uint32_t s1 = r1 * 5, s2 = r2 * 5, s3 = r3 * 5, s4 = r4 * 5;
    uint32_t h0 = p->h[0] + (ld32(m) & 0x3ffffff);
    uint32_t h1 = p->h[1] + ((ld32(m + 3) >> 2) & 0x3ffffff);
    uint32_t h2 = p->h[2] + ((ld32(m + 6) >> 4) & 0x3ffffff);
    uint32_t h3 = p->h[3] + ((ld32(m + 9) >> 6) & 0x3ffffff);
    uint32_t h4 = p->h[4] + ((ld32(m + 12) >> 8) | (1u << 24));
    uint64_t d0 = (uint64_t)h0 * r0 + (uint64_t)h1 * s4 + (uint64_t)h2 * s3 + (uint64_t)h3 * s2 + (uint64_t)h4 * s1;
    uint64_t d1 = (uint64_t)h0 * r1 + (uint64_t)h1 * r0 + (uint64_t)h2 * s4 + (uint64_t)h3 * s3 + (uint64_t)h4 * s2;
    uint64_t d2 = (uint64_t)h0 * r2 + (uint64_t)h1 * r1 + (uint64_t)h2 * r0 + (uint64_t)h3 * s4 + (uint64_t)h4 * s3;
    uint64_t d3 = (uint64_t)h0 * r3 + (uint64_t)h1 * r2 + (uint64_t)h2 * r1 + (uint64_t)h3 * r0 + (uint64_t)h4 * s4;
    uint64_t d4 = (uint64_t)h0 * r4 + (uint64_t)h1 * r3 + (uint64_t)h2 * r2 + (uint64_t)h3 * r1 + (uint64_t)h4 * r0;
    uint32_t c;
    c = (uint32_t)(d0 >> 26); h0 = (uint32_t)d0 & 0x3ffffff; d1 += c;
    c = (uint32_t)(d1 >> 26); h1 = (uint32_t)d1 & 0x3ffffff; d2 += c;
    c = (uint32_t)(d2 >> 26); h2 = (uint32_t)d2 & 0x3ffffff; d3 += c;
    c = (uint32_t)(d3 >> 26); h3 = (uint32_t)d3 & 0x3ffffff; d4 += c;
    c = (uint32_t)(d4 >> 26); h4 = (uint32_t)d4 & 0x3ffffff; h0 += c * 5;
    c = h0 >> 26; h0 &= 0x3ffffff; h1 += c;
    p->h[0] = h0; p->h[1] = h1; p->h[2] = h2; p->h[3] = h3; p->h[4] = h4;
}

static void poly_data(poly_t *p, const uint8_t *d, size_t n) {         /* data zero-padded to a multiple of 16 */
    size_t i = 0;
    for (; i + 16 <= n; i += 16) poly_block(p, d + i);
    if (i < n) { uint8_t b[16] = {0}; for (size_t k = 0; i + k < n; k++) b[k] = d[i + k]; poly_block(p, b); }
}

static void poly_finish(poly_t *p, uint8_t tag[16]) {
    uint32_t h0 = p->h[0], h1 = p->h[1], h2 = p->h[2], h3 = p->h[3], h4 = p->h[4], c;
    c = h1 >> 26; h1 &= 0x3ffffff; h2 += c;
    c = h2 >> 26; h2 &= 0x3ffffff; h3 += c;
    c = h3 >> 26; h3 &= 0x3ffffff; h4 += c;
    c = h4 >> 26; h4 &= 0x3ffffff; h0 += c * 5;
    c = h0 >> 26; h0 &= 0x3ffffff; h1 += c;
    uint32_t g0 = h0 + 5; c = g0 >> 26; g0 &= 0x3ffffff;
    uint32_t g1 = h1 + c; c = g1 >> 26; g1 &= 0x3ffffff;
    uint32_t g2 = h2 + c; c = g2 >> 26; g2 &= 0x3ffffff;
    uint32_t g3 = h3 + c; c = g3 >> 26; g3 &= 0x3ffffff;
    uint32_t g4 = h4 + c - (1u << 26);
    uint32_t mask = (g4 >> 31) - 1;                                    /* all ones when h >= p */
    g0 &= mask; g1 &= mask; g2 &= mask; g3 &= mask; g4 &= mask;
    mask = ~mask;
    h0 = (h0 & mask) | g0; h1 = (h1 & mask) | g1; h2 = (h2 & mask) | g2; h3 = (h3 & mask) | g3; h4 = (h4 & mask) | g4;
    uint32_t w0 = h0 | (h1 << 26), w1 = (h1 >> 6) | (h2 << 20), w2 = (h2 >> 12) | (h3 << 14), w3 = (h3 >> 18) | (h4 << 8);
    uint64_t f = (uint64_t)w0 + p->pad[0]; st32(tag, (uint32_t)f);
    f = (uint64_t)w1 + p->pad[1] + (f >> 32); st32(tag + 4, (uint32_t)f);
    f = (uint64_t)w2 + p->pad[2] + (f >> 32); st32(tag + 8, (uint32_t)f);
    f = (uint64_t)w3 + p->pad[3] + (f >> 32); st32(tag + 12, (uint32_t)f);
}

static void chapoly_mac(const uint8_t key[32], const uint8_t nonce[12], const uint8_t *aad, size_t al, const uint8_t *ct, size_t n, uint8_t tag[16]) {
    uint8_t pk[64], lens[16];
    chacha_block(key, 0, nonce, pk);
    poly_t p; poly_init(&p, pk);
    poly_data(&p, aad, al); poly_data(&p, ct, n);
    st32(lens, (uint32_t)al); st32(lens + 4, (uint32_t)((uint64_t)al >> 32));
    st32(lens + 8, (uint32_t)n); st32(lens + 12, (uint32_t)((uint64_t)n >> 32));
    poly_block(&p, lens);
    poly_finish(&p, tag);
}

void chapoly_seal(const uint8_t key[32], const uint8_t iv[12], const uint8_t *aad, size_t al, const uint8_t *in, size_t n, uint8_t *out, uint8_t tag[16]) {
    chacha_xor(key, 1, iv, in, n, out);
    chapoly_mac(key, iv, aad, al, out, n, tag);
}

int chapoly_open(const uint8_t key[32], const uint8_t iv[12], const uint8_t *aad, size_t al, const uint8_t *in, size_t n, uint8_t *out, const uint8_t tag[16]) {
    uint8_t t[16], d = 0;
    chapoly_mac(key, iv, aad, al, in, n, t);
    for (int i = 0; i < 16; i++) d |= t[i] ^ tag[i];
    if (d) return 0;
    chacha_xor(key, 1, iv, in, n, out);
    return 1;
}

/* ---- HMAC-SHA384 and the TLS 1.2 PRF over it (small messages only: used by the TLS key schedule) ---- */
void hmac_sha384(const uint8_t *key, size_t kl, const uint8_t *msg, size_t ml, uint8_t out[48]) {
    uint8_t k[128] = {0}, buf[128 + 512], in[48];
    if (ml > 512) ml = 512;
    if (kl > 128) { sha384(key, kl, k); } else for (size_t i = 0; i < kl; i++) k[i] = key[i];
    for (int i = 0; i < 128; i++) buf[i] = k[i] ^ 0x36;
    for (size_t i = 0; i < ml; i++) buf[128 + i] = msg[i];
    sha384(buf, 128 + ml, in);
    for (int i = 0; i < 128; i++) buf[i] = k[i] ^ 0x5c;
    for (int i = 0; i < 48; i++) buf[128 + i] = in[i];
    sha384(buf, 128 + 48, out);
}

void tls12_prf384(const uint8_t *secret, size_t sl, const char *label, const uint8_t *seed, size_t seedl, uint8_t *out, size_t outl) {
    uint8_t ls[160], a[48], buf[48 + 160], t[48];
    size_t ll = 0, n = 0;
    while (label[ll]) { ls[ll] = (uint8_t)label[ll]; ll++; }
    for (size_t i = 0; i < seedl; i++) ls[ll + i] = seed[i];
    size_t lsl = ll + seedl;
    hmac_sha384(secret, sl, ls, lsl, a);
    while (n < outl) {
        for (int i = 0; i < 48; i++) buf[i] = a[i];
        for (size_t i = 0; i < lsl; i++) buf[48 + i] = ls[i];
        hmac_sha384(secret, sl, buf, 48 + lsl, t);
        for (int i = 0; i < 48 && n < outl; i++) out[n++] = t[i];
        hmac_sha384(secret, sl, a, 48, a);
    }
}
