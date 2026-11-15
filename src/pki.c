#include "kernel.h"
#include "crypto.h"
#include "pki.h"

/* X.509 certificate chain validation for the TLS client.
 *  - SHA-384/512, big-number Montgomery arithmetic, RSA PKCS#1 v1.5 and ECDSA P-256 signature checks
 *  - chain: leaf -> intermediates (sent by the server) -> a root from /CA.PEM on the disk
 *  - validity dates (RTC) and hostname (subjectAltName dNSName, with *.wildcards)
 * Not supported: P-384 / RSA-PSS signatures, name constraints, revocation (CRL/OCSP). Unsupported algorithms fail closed. */

/* ======================================================= SHA-512 / SHA-384 */
static const uint64_t K512[80] = {
 0x428a2f98d728ae22ULL,0x7137449123ef65cdULL,0xb5c0fbcfec4d3b2fULL,0xe9b5dba58189dbbcULL,0x3956c25bf348b538ULL,0x59f111f1b605d019ULL,0x923f82a4af194f9bULL,0xab1c5ed5da6d8118ULL,
 0xd807aa98a3030242ULL,0x12835b0145706fbeULL,0x243185be4ee4b28cULL,0x550c7dc3d5ffb4e2ULL,0x72be5d74f27b896fULL,0x80deb1fe3b1696b1ULL,0x9bdc06a725c71235ULL,0xc19bf174cf692694ULL,
 0xe49b69c19ef14ad2ULL,0xefbe4786384f25e3ULL,0x0fc19dc68b8cd5b5ULL,0x240ca1cc77ac9c65ULL,0x2de92c6f592b0275ULL,0x4a7484aa6ea6e483ULL,0x5cb0a9dcbd41fbd4ULL,0x76f988da831153b5ULL,
 0x983e5152ee66dfabULL,0xa831c66d2db43210ULL,0xb00327c898fb213fULL,0xbf597fc7beef0ee4ULL,0xc6e00bf33da88fc2ULL,0xd5a79147930aa725ULL,0x06ca6351e003826fULL,0x142929670a0e6e70ULL,
 0x27b70a8546d22ffcULL,0x2e1b21385c26c926ULL,0x4d2c6dfc5ac42aedULL,0x53380d139d95b3dfULL,0x650a73548baf63deULL,0x766a0abb3c77b2a8ULL,0x81c2c92e47edaee6ULL,0x92722c851482353bULL,
 0xa2bfe8a14cf10364ULL,0xa81a664bbc423001ULL,0xc24b8b70d0f89791ULL,0xc76c51a30654be30ULL,0xd192e819d6ef5218ULL,0xd69906245565a910ULL,0xf40e35855771202aULL,0x106aa07032bbd1b8ULL,
 0x19a4c116b8d2d0c8ULL,0x1e376c085141ab53ULL,0x2748774cdf8eeb99ULL,0x34b0bcb5e19b48a8ULL,0x391c0cb3c5c95a63ULL,0x4ed8aa4ae3418acbULL,0x5b9cca4f7763e373ULL,0x682e6ff3d6b2b8a3ULL,
 0x748f82ee5defb2fcULL,0x78a5636f43172f60ULL,0x84c87814a1f0ab72ULL,0x8cc702081a6439ecULL,0x90befffa23631e28ULL,0xa4506cebde82bde9ULL,0xbef9a3f7b2c67915ULL,0xc67178f2e372532bULL,
 0xca273eceea26619cULL,0xd186b8c721c0c207ULL,0xeada7dd6cde0eb1eULL,0xf57d4f7fee6ed178ULL,0x06f067aa72176fbaULL,0x0a637dc5a2c898a6ULL,0x113f9804bef90daeULL,0x1b710b35131c471bULL,
 0x28db77f523047d84ULL,0x32caab7b40c72493ULL,0x3c9ebe0a15c9bebcULL,0x431d67c49c100d4cULL,0x4cc5d4becb3e42b6ULL,0x597f299cfc657e2aULL,0x5fcb6fab3ad6faecULL,0x6c44198c4a475817ULL };

#define ROR64(x, n) (((x) >> (n)) | ((x) << (64 - (n))))
static void sha512_block(uint64_t h[8], const uint8_t *p) {
    uint64_t w[80], a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
    for (int i = 0; i < 16; i++) { w[i] = 0; for (int j = 0; j < 8; j++) w[i] = (w[i] << 8) | p[i * 8 + j]; }
    for (int i = 16; i < 80; i++) {
        uint64_t s0 = ROR64(w[i - 15], 1) ^ ROR64(w[i - 15], 8) ^ (w[i - 15] >> 7);
        uint64_t s1 = ROR64(w[i - 2], 19) ^ ROR64(w[i - 2], 61) ^ (w[i - 2] >> 6);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    for (int i = 0; i < 80; i++) {
        uint64_t S1 = ROR64(e, 14) ^ ROR64(e, 18) ^ ROR64(e, 41), ch = (e & f) ^ (~e & g);
        uint64_t t1 = hh + S1 + ch + K512[i] + w[i];
        uint64_t S0 = ROR64(a, 28) ^ ROR64(a, 34) ^ ROR64(a, 39), mj = (a & b) ^ (a & c) ^ (b & c);
        uint64_t t2 = S0 + mj;
        hh = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
    }
    h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
}

/* one-shot SHA-384 (bits == 384) / SHA-512 over a single buffer; returns digest length */
static int sha512_any(int bits, const uint8_t *msg, size_t n, uint8_t out[64]) {
    static const uint64_t i512[8] = { 0x6a09e667f3bcc908ULL,0xbb67ae8584caa73bULL,0x3c6ef372fe94f82bULL,0xa54ff53a5f1d36f1ULL,0x510e527fade682d1ULL,0x9b05688c2b3e6c1fULL,0x1f83d9abfb41bd6bULL,0x5be0cd19137e2179ULL };
    static const uint64_t i384[8] = { 0xcbbb9d5dc1059ed8ULL,0x629a292a367cd507ULL,0x9159015a3070dd17ULL,0x152fecd8f70e5939ULL,0x67332667ffc00b31ULL,0x8eb44a8768581511ULL,0xdb0c2e0d64f98fa7ULL,0x47b5481dbefa4fa4ULL };
    uint64_t h[8];
    for (int i = 0; i < 8; i++) h[i] = bits == 384 ? i384[i] : i512[i];
    size_t i = 0;
    for (; i + 128 <= n; i += 128) sha512_block(h, msg + i);
    uint8_t blk[256];
    size_t rem = n - i;
    for (size_t j = 0; j < rem; j++) blk[j] = msg[i + j];
    blk[rem] = 0x80;
    size_t total = rem + 1 + 16 <= 128 ? 128 : 256;
    for (size_t j = rem + 1; j < total; j++) blk[j] = 0;
    uint64_t bitlen = (uint64_t)n * 8;
    for (int j = 0; j < 8; j++) blk[total - 1 - j] = (uint8_t)(bitlen >> (8 * j));
    for (size_t j = 0; j < total; j += 128) sha512_block(h, blk + j);
    int dl = bits == 384 ? 48 : 64;
    for (int j = 0; j < dl; j++) out[j] = (uint8_t)(h[j / 8] >> (56 - 8 * (j % 8)));
    return dl;
}

/* ======================================================= big numbers (32-bit limbs, little endian) */
typedef uint32_t limb;
#define MAXL 130                                        /* 4160 bits: RSA-4096 plus slack */

typedef struct { int k; limb n[MAXL]; limb n0; limb r2[MAXL]; } mont_t;

static int bn_cmp(const limb *a, const limb *b, int k) {
    for (int i = k - 1; i >= 0; i--) if (a[i] != b[i]) return a[i] > b[i] ? 1 : -1;
    return 0;
}
static limb bn_sub(limb *r, const limb *a, const limb *b, int k) {      /* r = a - b, returns borrow */
    uint64_t br = 0;
    for (int i = 0; i < k; i++) { uint64_t d = (uint64_t)a[i] - b[i] - br; r[i] = (limb)d; br = (d >> 63) & 1; }
    return (limb)br;
}
static limb bn_add(limb *r, const limb *a, const limb *b, int k) {
    uint64_t c = 0;
    for (int i = 0; i < k; i++) { uint64_t s = (uint64_t)a[i] + b[i] + c; r[i] = (limb)s; c = s >> 32; }
    return (limb)c;
}
static void bn_from_be(limb *r, int k, const uint8_t *p, int len) {
    for (int i = 0; i < k; i++) r[i] = 0;
    for (int i = 0; i < len; i++) {
        int bit = (len - 1 - i);
        if (bit / 4 < k) r[bit / 4] |= (limb)p[i] << (8 * (bit % 4));
    }
}
static void bn_to_be(uint8_t *out, int len, const limb *a, int k) {
    for (int i = 0; i < len; i++) {
        int bit = len - 1 - i;
        out[i] = bit / 4 < k ? (uint8_t)(a[bit / 4] >> (8 * (bit % 4))) : 0;
    }
}
static bool bn_is_zero(const limb *a, int k) { for (int i = 0; i < k; i++) if (a[i]) return false; return true; }

static bool mont_init(mont_t *m, const uint8_t *n, int nlen) {
    while (nlen > 0 && *n == 0) { n++; nlen--; }                       /* strip leading zeros */
    if (nlen == 0 || nlen > (MAXL - 2) * 4 || !(n[nlen - 1] & 1)) return false;
    m->k = (nlen + 3) / 4;
    bn_from_be(m->n, m->k, n, nlen);
    limb x = m->n[0];
    for (int i = 0; i < 5; i++) x *= 2 - m->n[0] * x;                   /* x = n0^-1 mod 2^32 */
    m->n0 = (limb)(0 - x);
    int k = m->k;
    limb t[MAXL];
    for (int i = 0; i < k; i++) t[i] = 0;
    t[0] = 1;
    for (int i = 0; i < 2 * 32 * k; i++) {                              /* t = 2^(64k) mod n by repeated doubling */
        limb c = 0;
        for (int j = 0; j < k; j++) { limb nc = t[j] >> 31; t[j] = (t[j] << 1) | c; c = nc; }
        if (c || bn_cmp(t, m->n, k) >= 0) bn_sub(t, t, m->n, k);
    }
    for (int i = 0; i < k; i++) m->r2[i] = t[i];
    return true;
}

static void mont_mul(const mont_t *m, limb *r, const limb *a, const limb *b) {      /* r = a*b*R^-1 mod n (CIOS) */
    int k = m->k;
    limb t[MAXL + 2];
    for (int i = 0; i < k + 2; i++) t[i] = 0;
    for (int i = 0; i < k; i++) {
        uint64_t c = 0;
        for (int j = 0; j < k; j++) { uint64_t s = (uint64_t)t[j] + (uint64_t)a[j] * b[i] + c; t[j] = (limb)s; c = s >> 32; }
        uint64_t s = (uint64_t)t[k] + c; t[k] = (limb)s; t[k + 1] = (limb)(s >> 32);
        limb mm = t[0] * m->n0;
        s = (uint64_t)t[0] + (uint64_t)mm * m->n[0]; c = s >> 32;
        for (int j = 1; j < k; j++) { s = (uint64_t)t[j] + (uint64_t)mm * m->n[j] + c; t[j - 1] = (limb)s; c = s >> 32; }
        s = (uint64_t)t[k] + c; t[k - 1] = (limb)s;
        t[k] = t[k + 1] + (limb)(s >> 32);
    }
    if (t[k] || bn_cmp(t, m->n, k) >= 0) bn_sub(t, t, m->n, k);
    for (int i = 0; i < k; i++) r[i] = t[i];
}
static void to_mont(const mont_t *m, limb *r, const limb *a) { mont_mul(m, r, a, m->r2); }
static void from_mont(const mont_t *m, limb *r, const limb *a) {
    limb one[MAXL]; for (int i = 0; i < m->k; i++) one[i] = 0; one[0] = 1;
    mont_mul(m, r, a, one);
}
/* r = base^e (base and r in Montgomery form); e is a big-endian byte string */
static void mont_exp(const mont_t *m, limb *r, const limb *base, const uint8_t *e, int elen) {
    int k = m->k;
    limb acc[MAXL];
    limb one[MAXL]; for (int i = 0; i < k; i++) one[i] = 0; one[0] = 1;
    to_mont(m, acc, one);                                              /* 1 in Montgomery form */
    for (int i = 0; i < elen; i++)
        for (int b = 7; b >= 0; b--) {
            mont_mul(m, acc, acc, acc);
            if ((e[i] >> b) & 1) mont_mul(m, acc, acc, base);
        }
    for (int i = 0; i < k; i++) r[i] = acc[i];
}

/* ======================================================= RSA PKCS#1 v1.5 */
static bool pss_check(const uint8_t *em, int nlen, int modbits, int hbits, const uint8_t *mhash, int hlen);
static bool rsa_verify(const uint8_t *n, int nlen, const uint8_t *e, int elen, int hbits, const uint8_t *hash, int hlen,
                       const uint8_t *sig, int siglen, bool pss) {
    while (nlen > 0 && *n == 0) { n++; nlen--; }
    if (siglen != nlen || nlen < 64) return false;
    static mont_t m;
    if (!mont_init(&m, n, nlen)) return false;
    int k = m.k;
    limb s[MAXL], sm[MAXL], rm[MAXL], res[MAXL];
    bn_from_be(s, k, sig, siglen);
    if (bn_cmp(s, m.n, k) >= 0) return false;
    to_mont(&m, sm, s);
    mont_exp(&m, rm, sm, e, elen);
    from_mont(&m, res, rm);
    static uint8_t em[MAXL * 4];
    bn_to_be(em, nlen, res, k);
    if (pss) {
        int mb = nlen * 8; for (uint8_t t = n[0]; !(t & 0x80); t <<= 1) mb--;
        return pss_check(em, nlen, mb, hbits, hash, hlen);
    }
    static const uint8_t p256[19] = { 0x30,0x31,0x30,0x0d,0x06,0x09,0x60,0x86,0x48,0x01,0x65,0x03,0x04,0x02,0x01,0x05,0x00,0x04,0x20 };
    static const uint8_t p384[19] = { 0x30,0x41,0x30,0x0d,0x06,0x09,0x60,0x86,0x48,0x01,0x65,0x03,0x04,0x02,0x02,0x05,0x00,0x04,0x30 };
    static const uint8_t p512[19] = { 0x30,0x51,0x30,0x0d,0x06,0x09,0x60,0x86,0x48,0x01,0x65,0x03,0x04,0x02,0x03,0x05,0x00,0x04,0x40 };
    const uint8_t *pre = hbits == 256 ? p256 : hbits == 384 ? p384 : p512;
    int tl = 19 + hlen;
    if (nlen < tl + 11) return false;
    if (em[0] != 0 || em[1] != 1) return false;
    int ps = nlen - tl - 3;
    for (int i = 0; i < ps; i++) if (em[2 + i] != 0xFF) return false;
    if (em[2 + ps] != 0) return false;
    uint8_t d = 0;
    for (int i = 0; i < 19; i++) d |= em[3 + ps + i] ^ pre[i];
    for (int i = 0; i < hlen; i++) d |= em[3 + ps + 19 + i] ^ hash[i];
    return d == 0;
}

void sha384(const uint8_t *msg, size_t n, uint8_t out[48]) {
    uint8_t o[64]; sha512_any(384, msg, n, o);
    for (int i = 0; i < 48; i++) out[i] = o[i];
}

/* RSASSA-PSS (RFC 8017 9.1.2) with MGF1 over the same hash and salt length = hash length (what TLS requires). */
static int hash_any(int bits, const uint8_t *msg, size_t n, uint8_t *out) {
    if (bits == 256) { sha256_t c; sha256_init(&c); sha256_update(&c, msg, n); sha256_final(&c, out); return 32; }
    return sha512_any(bits, msg, n, out);
}
static bool pss_check(const uint8_t *em0, int nlen, int modbits, int hbits, const uint8_t *mhash, int hlen) {
    int embits = modbits - 1, emlen = (embits + 7) / 8;
    const uint8_t *em = em0 + (nlen - emlen);                          /* leading byte dropped when modbits-1 is a multiple of 8 */
    if (emlen < 2 * hlen + 2 || em[emlen - 1] != 0xBC) return false;
    int dbl = emlen - hlen - 1;
    static uint8_t db[MAXL * 4], buf[64 + 4], mp[8 + 64 + 64];
    uint8_t hh[64];
    for (int i = 0; i < hlen; i++) hh[i] = em[dbl + i];
    int top = 8 * emlen - embits;
    if (top && (em[0] >> (8 - top))) return false;
    for (int i = 0; i < hlen; i++) buf[i] = hh[i];
    for (uint32_t ctr = 0; (int)(ctr * hlen) < dbl; ctr++) {
        buf[hlen] = (uint8_t)(ctr >> 24); buf[hlen + 1] = (uint8_t)(ctr >> 16); buf[hlen + 2] = (uint8_t)(ctr >> 8); buf[hlen + 3] = (uint8_t)ctr;
        uint8_t m[64]; hash_any(hbits, buf, (size_t)hlen + 4, m);
        for (int j = 0; j < hlen && (int)(ctr * hlen) + j < dbl; j++) db[ctr * hlen + j] = m[j];
    }
    for (int i = 0; i < dbl; i++) db[i] ^= em[i];
    if (top) db[0] &= (uint8_t)(0xFF >> top);
    int z = dbl - hlen - 1;
    if (z < 0) return false;
    for (int i = 0; i < z; i++) if (db[i]) return false;
    if (db[z] != 1) return false;
    for (int i = 0; i < 8; i++) mp[i] = 0;
    for (int i = 0; i < hlen; i++) { mp[8 + i] = mhash[i]; mp[8 + hlen + i] = db[z + 1 + i]; }
    uint8_t h2[64]; hash_any(hbits, mp, (size_t)(8 + 2 * hlen), h2);
    uint8_t d = 0;
    for (int i = 0; i < hlen; i++) d |= h2[i] ^ hh[i];
    return d == 0;
}

/* ======================================================= ECDSA P-256 */
static const uint8_t P256_P[32] = { 0xFF,0xFF,0xFF,0xFF,0x00,0x00,0x00,0x01,0,0,0,0,0,0,0,0,0,0,0,0,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF };
static const uint8_t P256_N[32] = { 0xFF,0xFF,0xFF,0xFF,0x00,0x00,0x00,0x00,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xBC,0xE6,0xFA,0xAD,0xA7,0x17,0x9E,0x84,0xF3,0xB9,0xCA,0xC2,0xFC,0x63,0x25,0x51 };
static const uint8_t P256_B[32] = { 0x5A,0xC6,0x35,0xD8,0xAA,0x3A,0x93,0xE7,0xB3,0xEB,0xBD,0x55,0x76,0x98,0x86,0xBC,0x65,0x1D,0x06,0xB0,0xCC,0x53,0xB0,0xF6,0x3B,0xCE,0x3C,0x3E,0x27,0xD2,0x60,0x4B };
static const uint8_t P256_GX[32] = { 0x6B,0x17,0xD1,0xF2,0xE1,0x2C,0x42,0x47,0xF8,0xBC,0xE6,0xE5,0x63,0xA4,0x40,0xF2,0x77,0x03,0x7D,0x81,0x2D,0xEB,0x33,0xA0,0xF4,0xA1,0x39,0x45,0xD8,0x98,0xC2,0x96 };
static const uint8_t P256_GY[32] = { 0x4F,0xE3,0x42,0xE2,0xFE,0x1A,0x7F,0x9B,0x8E,0xE7,0xEB,0x4A,0x7C,0x0F,0x9E,0x16,0x2B,0xCE,0x33,0x57,0x6B,0x31,0x5E,0xCE,0xCB,0xB6,0x40,0x68,0x37,0xBF,0x51,0xF5 };

static const uint8_t P384_P[48] = { 0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFE,0xFF,0xFF,0xFF,0xFF,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0xFF,0xFF,0xFF,0xFF };
static const uint8_t P384_N[48] = { 0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xC7,0x63,0x4D,0x81,0xF4,0x37,0x2D,0xDF,0x58,0x1A,0x0D,0xB2,0x48,0xB0,0xA7,0x7A,0xEC,0xEC,0x19,0x6A,0xCC,0xC5,0x29,0x73 };
static const uint8_t P384_B[48] = { 0xB3,0x31,0x2F,0xA7,0xE2,0x3E,0xE7,0xE4,0x98,0x8E,0x05,0x6B,0xE3,0xF8,0x2D,0x19,0x18,0x1D,0x9C,0x6E,0xFE,0x81,0x41,0x12,0x03,0x14,0x08,0x8F,0x50,0x13,0x87,0x5A,0xC6,0x56,0x39,0x8D,0x8A,0x2E,0xD1,0x9D,0x2A,0x85,0xC8,0xED,0xD3,0xEC,0x2A,0xEF };
static const uint8_t P384_GX[48] = { 0xAA,0x87,0xCA,0x22,0xBE,0x8B,0x05,0x37,0x8E,0xB1,0xC7,0x1E,0xF3,0x20,0xAD,0x74,0x6E,0x1D,0x3B,0x62,0x8B,0xA7,0x9B,0x98,0x59,0xF7,0x41,0xE0,0x82,0x54,0x2A,0x38,0x55,0x02,0xF2,0x5D,0xBF,0x55,0x29,0x6C,0x3A,0x54,0x5E,0x38,0x72,0x76,0x0A,0xB7 };
static const uint8_t P384_GY[48] = { 0x36,0x17,0xDE,0x4A,0x96,0x26,0x2C,0x6F,0x5D,0x9E,0x98,0xBF,0x92,0x92,0xDC,0x29,0xF8,0xF4,0x1D,0xBD,0x28,0x9A,0x14,0x7C,0xE9,0xDA,0x31,0x13,0xB5,0xF0,0xB8,0xC0,0x0A,0x60,0xB1,0xCE,0x1D,0x7E,0x81,0x9D,0x7A,0x43,0x1D,0x7C,0x90,0xEA,0x0E,0x5F };
#define EKM 12
static int NK = 8, NB = 32;
static const uint8_t *CP, *CN, *CB, *CGX, *CGY;
typedef struct { limb x[EKM], y[EKM], z[EKM]; bool inf; } jpt_t;     /* Jacobian point, coordinates in Montgomery form mod p */
static mont_t FP, FN;

static void f_add(limb *r, const limb *a, const limb *b) { limb c = bn_add(r, a, b, NK); if (c || bn_cmp(r, FP.n, NK) >= 0) bn_sub(r, r, FP.n, NK); }
static void f_sub(limb *r, const limb *a, const limb *b) { limb br = bn_sub(r, a, b, NK); if (br) bn_add(r, r, FP.n, NK); }
static void f_mul(limb *r, const limb *a, const limb *b) { mont_mul(&FP, r, a, b); }

static void j_double(jpt_t *r, const jpt_t *p) {
    if (p->inf || bn_is_zero(p->y, NK)) { r->inf = true; return; }
    limb delta[EKM], gamma[EKM], beta[EKM], alpha[EKM], t[EKM], u[EKM];
    f_mul(delta, p->z, p->z); f_mul(gamma, p->y, p->y); f_mul(beta, p->x, gamma);
    f_sub(t, p->x, delta); f_add(u, p->x, delta); f_mul(alpha, t, u);
    f_add(t, alpha, alpha); f_add(alpha, t, alpha);                    /* 3*(x-d)(x+d) */
    limb x3[EKM], y3[EKM], z3[EKM], b4[EKM], b8[EKM];
    f_mul(t, alpha, alpha);
    f_add(b4, beta, beta); f_add(b4, b4, b4); f_add(b8, b4, b4);
    f_sub(x3, t, b8);
    f_add(t, p->y, p->z); f_mul(z3, t, t); f_sub(z3, z3, gamma); f_sub(z3, z3, delta);
    f_sub(t, b4, x3); f_mul(y3, alpha, t);
    f_mul(t, gamma, gamma); f_add(t, t, t); f_add(t, t, t); f_add(t, t, t);
    f_sub(y3, y3, t);
    for (int i = 0; i < NK; i++) { r->x[i] = x3[i]; r->y[i] = y3[i]; r->z[i] = z3[i]; }
    r->inf = false;
}

static void j_add(jpt_t *r, const jpt_t *p, const jpt_t *q) {
    if (p->inf) { *r = *q; return; }
    if (q->inf) { *r = *p; return; }
    limb z1z1[EKM], z2z2[EKM], u1[EKM], u2[EKM], s1[EKM], s2[EKM], h[EKM], rr[EKM], t[EKM];
    f_mul(z1z1, p->z, p->z); f_mul(z2z2, q->z, q->z);
    f_mul(u1, p->x, z2z2); f_mul(u2, q->x, z1z1);
    f_mul(t, q->z, z2z2); f_mul(s1, p->y, t);
    f_mul(t, p->z, z1z1); f_mul(s2, q->y, t);
    f_sub(h, u2, u1); f_sub(rr, s2, s1);
    if (bn_is_zero(h, NK)) { if (bn_is_zero(rr, NK)) j_double(r, p); else r->inf = true; return; }
    limb hh[EKM], hhh[EKM], v[EKM], x3[EKM], y3[EKM], z3[EKM];
    f_mul(hh, h, h); f_mul(hhh, h, hh); f_mul(v, u1, hh);
    f_mul(x3, rr, rr); f_sub(x3, x3, hhh); f_sub(x3, x3, v); f_sub(x3, x3, v);
    f_sub(t, v, x3); f_mul(y3, rr, t); f_mul(t, s1, hhh); f_sub(y3, y3, t);
    f_mul(t, p->z, q->z); f_mul(z3, t, h);
    for (int i = 0; i < NK; i++) { r->x[i] = x3[i]; r->y[i] = y3[i]; r->z[i] = z3[i]; }
    r->inf = false;
}

static void j_mul(jpt_t *r, const jpt_t *p, const uint8_t *k) {
    jpt_t acc; acc.inf = true;
    for (int i = 0; i < NB; i++)
        for (int b = 7; b >= 0; b--) {
            j_double(&acc, &acc);
            if ((k[i] >> b) & 1) j_add(&acc, &acc, p);
        }
    *r = acc;
}

static bool ecdsa_verify(int curve, const uint8_t *pt, int ptlen, const uint8_t *hash, int hlen, const uint8_t *r_be, const uint8_t *s_be) {
    if (curve == 384) { NK = 12; NB = 48; CP = P384_P; CN = P384_N; CB = P384_B; CGX = P384_GX; CGY = P384_GY; }
    else { NK = 8; NB = 32; CP = P256_P; CN = P256_N; CB = P256_B; CGX = P256_GX; CGY = P256_GY; }
    if (ptlen != 1 + 2 * NB || pt[0] != 4) return false;
    if (!mont_init(&FP, CP, NB) || !mont_init(&FN, CN, NB)) return false;
    limb xq[EKM], yq[EKM], one[EKM], t1[EKM], t2[EKM], bb[EKM];
    bn_from_be(xq, NK, pt + 1, NB); bn_from_be(yq, NK, pt + 1 + NB, NB);
    if (bn_cmp(xq, FP.n, NK) >= 0 || bn_cmp(yq, FP.n, NK) >= 0) return false;
    for (int i = 0; i < NK; i++) one[i] = 0;
    one[0] = 1;
    jpt_t Q, G;
    to_mont(&FP, Q.x, xq); to_mont(&FP, Q.y, yq); to_mont(&FP, Q.z, one); Q.inf = false;
    /* on-curve check: y^2 = x^3 - 3x + b */
    f_mul(t1, Q.y, Q.y);
    f_mul(t2, Q.x, Q.x); f_mul(t2, t2, Q.x);
    limb x3[EKM]; f_add(x3, Q.x, Q.x); f_add(x3, x3, Q.x);
    f_sub(t2, t2, x3);
    bn_from_be(bb, NK, CB, NB); to_mont(&FP, bb, bb);
    f_add(t2, t2, bb);
    if (bn_cmp(t1, t2, NK) != 0) return false;
    limb gx[EKM], gy[EKM];
    bn_from_be(gx, NK, CGX, NB); bn_from_be(gy, NK, CGY, NB);
    to_mont(&FP, G.x, gx); to_mont(&FP, G.y, gy); to_mont(&FP, G.z, one); G.inf = false;

    uint8_t zb[48] = {0};                                               /* hash as an NB-byte integer: leftmost bytes, or left-padded */
    if (hlen >= NB) for (int i = 0; i < NB; i++) zb[i] = hash[i];
    else for (int i = 0; i < hlen; i++) zb[NB - hlen + i] = hash[i];
    limb r[EKM], s[EKM], z[EKM];
    bn_from_be(r, NK, r_be, NB); bn_from_be(s, NK, s_be, NB); bn_from_be(z, NK, zb, NB);
    if (bn_is_zero(r, NK) || bn_is_zero(s, NK) || bn_cmp(r, FN.n, NK) >= 0 || bn_cmp(s, FN.n, NK) >= 0) return false;
    if (bn_cmp(z, FN.n, NK) >= 0) bn_sub(z, z, FN.n, NK);
    /* w = s^-1 mod n (Fermat), u1 = z*w, u2 = r*w */
    uint8_t nm2[48]; for (int i = 0; i < NB; i++) nm2[i] = CN[i];
    nm2[NB - 1] -= 2;                                                   /* n-2 (low byte is >= 0x51, no borrow) */
    limb sm[EKM], wm[EKM], zm[EKM], rm[EKM], u1m[EKM], u2m[EKM], u1[EKM], u2[EKM];
    to_mont(&FN, sm, s); mont_exp(&FN, wm, sm, nm2, NB);
    to_mont(&FN, zm, z); to_mont(&FN, rm, r);
    mont_mul(&FN, u1m, zm, wm); mont_mul(&FN, u2m, rm, wm);
    from_mont(&FN, u1, u1m); from_mont(&FN, u2, u2m);
    uint8_t k1[48], k2[48];
    bn_to_be(k1, NB, u1, NK); bn_to_be(k2, NB, u2, NK);
    jpt_t A, B, S;
    j_mul(&A, &G, k1); j_mul(&B, &Q, k2); j_add(&S, &A, &B);
    if (S.inf) return false;
    /* x = X / Z^2 */
    uint8_t pm2[48]; for (int i = 0; i < NB; i++) pm2[i] = CP[i];
    pm2[NB - 1] -= 2;                                                   /* p-2 (low byte 0xFF) */
    limb zi[EKM], zi2[EKM], xa[EKM], xr[EKM];
    mont_exp(&FP, zi, S.z, pm2, NB);
    f_mul(zi2, zi, zi); f_mul(xa, S.x, zi2);
    from_mont(&FP, xr, xa);
    if (bn_cmp(xr, FN.n, NK) >= 0) bn_sub(xr, xr, FN.n, NK);
    return bn_cmp(xr, r, NK) == 0;
}


/* ECDH on P-256 for TLS key exchange: pub = priv*G (65 bytes, 04||X||Y); if peer is given (65 bytes), shared = X of priv*peer.
 * Returns false for a private key outside [1, n-1], an invalid peer point (not on the curve) or a point at infinity.
 * The scalar multiplication is the plain double-and-add used for ECDSA verify: NOT constant time (fine for a hobby OS, not for a real client). */
static bool ec_affine(const jpt_t *S, uint8_t *x, uint8_t *y) {
    if (S->inf) return false;
    uint8_t pm2[48]; for (int i = 0; i < NB; i++) pm2[i] = CP[i];
    pm2[NB - 1] -= 2;
    limb zi[EKM], zi2[EKM], zi3[EKM], xa[EKM], ya[EKM], xr[EKM], yr[EKM];
    mont_exp(&FP, zi, S->z, pm2, NB);
    f_mul(zi2, zi, zi); f_mul(zi3, zi2, zi);
    f_mul(xa, S->x, zi2); f_mul(ya, S->y, zi3);
    from_mont(&FP, xr, xa); from_mont(&FP, yr, ya);
    bn_to_be(x, NB, xr, NK); if (y) bn_to_be(y, NB, yr, NK);
    return true;
}

bool p256_ecdh(const uint8_t priv[32], const uint8_t *peer, uint8_t pub[65], uint8_t shared[32]) {
    NK = 8; NB = 32; CP = P256_P; CN = P256_N; CB = P256_B; CGX = P256_GX; CGY = P256_GY;
    if (!mont_init(&FP, CP, NB)) return false;
    limb k[EKM], n[EKM], one[EKM], gx[EKM], gy[EKM];
    bn_from_be(k, NK, priv, NB); bn_from_be(n, NK, CN, NB);
    if (bn_is_zero(k, NK) || bn_cmp(k, n, NK) >= 0) return false;
    for (int i = 0; i < NK; i++) one[i] = 0;
    one[0] = 1;
    jpt_t G, A;
    bn_from_be(gx, NK, CGX, NB); bn_from_be(gy, NK, CGY, NB);
    to_mont(&FP, G.x, gx); to_mont(&FP, G.y, gy); to_mont(&FP, G.z, one); G.inf = false;
    j_mul(&A, &G, priv);
    pub[0] = 4;
    if (!ec_affine(&A, pub + 1, pub + 33)) return false;
    if (!peer) return true;
    if (peer[0] != 4) return false;
    limb xq[EKM], yq[EKM], t1[EKM], t2[EKM], x3[EKM], bb[EKM];
    bn_from_be(xq, NK, peer + 1, NB); bn_from_be(yq, NK, peer + 33, NB);
    if (bn_cmp(xq, FP.n, NK) >= 0 || bn_cmp(yq, FP.n, NK) >= 0) return false;
    jpt_t Q, B;
    to_mont(&FP, Q.x, xq); to_mont(&FP, Q.y, yq); to_mont(&FP, Q.z, one); Q.inf = false;
    f_mul(t1, Q.y, Q.y);                                               /* on-curve check: y^2 = x^3 - 3x + b */
    f_mul(t2, Q.x, Q.x); f_mul(t2, t2, Q.x);
    f_add(x3, Q.x, Q.x); f_add(x3, x3, Q.x);
    f_sub(t2, t2, x3);
    bn_from_be(bb, NK, CB, NB); to_mont(&FP, bb, bb);
    f_add(t2, t2, bb);
    if (bn_cmp(t1, t2, NK) != 0) return false;
    j_mul(&B, &Q, priv);
    return ec_affine(&B, shared, 0);
}

/* ======================================================= DER / X.509 */
typedef struct { const uint8_t *p; int n; } sl_t;

static bool der_next(const uint8_t **pp, const uint8_t *end, int *tag, const uint8_t **val, int *len) {
    const uint8_t *p = *pp;
    if (end - p < 2) return false;
    *tag = p[0];
    int l = p[1]; p += 2;
    if (l & 0x80) {
        int nb = l & 0x7F;
        if (nb < 1 || nb > 3 || end - p < nb) return false;
        l = 0; for (int i = 0; i < nb; i++) l = (l << 8) | *p++;
    }
    if (l < 0 || end - p < l) return false;
    *val = p; *len = l; *pp = p + l;
    return true;
}

enum { KEY_NONE = 0, KEY_RSA = 1, KEY_EC256 = 2, KEY_EC384 = 3 };
enum { SIG_NONE = 0, SIG_RSA256, SIG_RSA384, SIG_RSA512, SIG_EC256, SIG_EC384, SIG_PSS256, SIG_PSS384, SIG_PSS512 };

typedef struct {
    const uint8_t *tbs; int tbslen;
    const uint8_t *issuer, *subject; int ilen, slen;                     /* complete Name TLVs */
    uint64_t nb, na;                                                     /* YYYYMMDDhhmmss */
    pubkey_t key;
    int sigalg; const uint8_t *sig; int siglen;
    const uint8_t *san; int sanlen;
    bool ca;
} cert_t;

static bool oid_is(const uint8_t *v, int n, const uint8_t *o, int on) {
    if (n != on) return false;
    for (int i = 0; i < n; i++) if (v[i] != o[i]) return false;
    return true;
}
#define OID(name, ...) static const uint8_t name[] = { __VA_ARGS__ }
OID(O_RSA, 0x2a,0x86,0x48,0x86,0xf7,0x0d,0x01,0x01,0x01);
OID(O_SHA256RSA, 0x2a,0x86,0x48,0x86,0xf7,0x0d,0x01,0x01,0x0b);
OID(O_SHA384RSA, 0x2a,0x86,0x48,0x86,0xf7,0x0d,0x01,0x01,0x0c);
OID(O_SHA512RSA, 0x2a,0x86,0x48,0x86,0xf7,0x0d,0x01,0x01,0x0d);
OID(O_EC, 0x2a,0x86,0x48,0xce,0x3d,0x02,0x01);
OID(O_P256, 0x2a,0x86,0x48,0xce,0x3d,0x03,0x01,0x07);
OID(O_P384, 0x2b,0x81,0x04,0x00,0x22);
OID(O_ECDSA256, 0x2a,0x86,0x48,0xce,0x3d,0x04,0x03,0x02);
OID(O_ECDSA384, 0x2a,0x86,0x48,0xce,0x3d,0x04,0x03,0x03);
OID(O_SAN, 0x55,0x1d,0x11);
OID(O_BC, 0x55,0x1d,0x13);

static int sigalg_of(const uint8_t *v, int n) {
    if (oid_is(v, n, O_SHA256RSA, sizeof O_SHA256RSA)) return SIG_RSA256;
    if (oid_is(v, n, O_SHA384RSA, sizeof O_SHA384RSA)) return SIG_RSA384;
    if (oid_is(v, n, O_SHA512RSA, sizeof O_SHA512RSA)) return SIG_RSA512;
    if (oid_is(v, n, O_ECDSA256, sizeof O_ECDSA256)) return SIG_EC256;
    if (oid_is(v, n, O_ECDSA384, sizeof O_ECDSA384)) return SIG_EC384;
    return SIG_NONE;
}

static bool parse_time(const uint8_t *v, int n, int tag, uint64_t *out) {
    int off = 0, yl = 2;
    if (tag == 0x18) yl = 4;                                           /* GeneralizedTime */
    else if (tag != 0x17) return false;
    if (n < yl + 10) return false;
    uint64_t y = 0;
    for (int i = 0; i < yl; i++) { if (v[i] < '0' || v[i] > '9') return false; y = y * 10 + (uint64_t)(v[i] - '0'); }
    if (yl == 2) y += y >= 50 ? 1900 : 2000;
    uint64_t r = y;
    off = yl;
    for (int i = 0; i < 10; i++) { if (v[off + i] < '0' || v[off + i] > '9') return false; r = r * 10 + (uint64_t)(v[off + i] - '0'); }
    *out = r;
    return true;
}

static bool parse_cert(const uint8_t *der, int len, cert_t *c) {
    memset(c, 0, sizeof *c);
    const uint8_t *p = der, *end = der + len, *v; int tag, l;
    if (!der_next(&p, end, &tag, &v, &l) || tag != 0x30) return false;
    const uint8_t *cp = v, *cend = v + l;
    const uint8_t *tbs_start = cp;
    if (!der_next(&cp, cend, &tag, &v, &l) || tag != 0x30) return false;           /* tbsCertificate */
    c->tbs = tbs_start; c->tbslen = (int)(cp - tbs_start);
    const uint8_t *tp = v, *tend = v + l;
    if (!der_next(&tp, tend, &tag, &v, &l)) return false;
    if (tag == 0xA0) { if (!der_next(&tp, tend, &tag, &v, &l)) return false; }     /* skip version, then serial */
    if (tag != 0x02) return false;
    if (!der_next(&tp, tend, &tag, &v, &l) || tag != 0x30) return false;           /* signature alg (inner) */
    const uint8_t *st = tp;
    if (!der_next(&tp, tend, &tag, &v, &l) || tag != 0x30) return false;           /* issuer */
    c->issuer = st; c->ilen = (int)(tp - st);
    if (!der_next(&tp, tend, &tag, &v, &l) || tag != 0x30) return false;           /* validity */
    { const uint8_t *vp = v, *ve = v + l; const uint8_t *tv; int tt, tl;
      if (!der_next(&vp, ve, &tt, &tv, &tl) || !parse_time(tv, tl, tt, &c->nb)) return false;
      if (!der_next(&vp, ve, &tt, &tv, &tl) || !parse_time(tv, tl, tt, &c->na)) return false; }
    st = tp;
    if (!der_next(&tp, tend, &tag, &v, &l) || tag != 0x30) return false;           /* subject */
    c->subject = st; c->slen = (int)(tp - st);
    if (!der_next(&tp, tend, &tag, &v, &l) || tag != 0x30) return false;           /* SubjectPublicKeyInfo */
    { const uint8_t *sp = v, *se = v + l; const uint8_t *av; int at, al;
      if (!der_next(&sp, se, &at, &av, &al) || at != 0x30) return false;
      const uint8_t *ap = av, *ae = av + al; const uint8_t *ov; int ot, ol;
      if (!der_next(&ap, ae, &ot, &ov, &ol) || ot != 6) return false;
      const uint8_t *kv; int kt, kl;
      if (!der_next(&sp, se, &kt, &kv, &kl) || kt != 3 || kl < 2) return false;
      kv++; kl--;                                                                  /* unused-bits byte */
      if (oid_is(ov, ol, O_RSA, sizeof O_RSA)) {
          const uint8_t *rp = kv, *re = kv + kl; const uint8_t *sv; int stt, sl;
          if (!der_next(&rp, re, &stt, &sv, &sl) || stt != 0x30) return false;
          const uint8_t *np = sv, *ne = sv + sl; const uint8_t *nv; int nt, nl;
          if (!der_next(&np, ne, &nt, &nv, &nl) || nt != 2) return false;
          while (nl > 1 && *nv == 0) { nv++; nl--; }
          if (nl > (int)sizeof c->key.n) return false;
          for (int i = 0; i < nl; i++) c->key.n[i] = nv[i];
          c->key.nlen = nl;
          if (!der_next(&np, ne, &nt, &nv, &nl) || nt != 2 || nl > (int)sizeof c->key.e) return false;
          for (int i = 0; i < nl; i++) c->key.e[i] = nv[i];
          c->key.elen = nl;
          c->key.type = KEY_RSA;
      } else if (oid_is(ov, ol, O_EC, sizeof O_EC)) {
          const uint8_t *pv; int pt, pl;
          if (der_next(&ap, ae, &pt, &pv, &pl) && pt == 6) {
              if (oid_is(pv, pl, O_P256, sizeof O_P256) && kl == 65) { for (int i = 0; i < 65; i++) c->key.pt[i] = kv[i]; c->key.type = KEY_EC256; }
              else if (oid_is(pv, pl, O_P384, sizeof O_P384) && kl == 97) { for (int i = 0; i < 97; i++) c->key.pt[i] = kv[i]; c->key.type = KEY_EC384; }
          }
      }
    }
    /* extensions [3] */
    while (tp < tend) {
        if (!der_next(&tp, tend, &tag, &v, &l)) return false;
        if (tag != 0xA3) continue;
        const uint8_t *xp = v, *xe = v + l; const uint8_t *sv; int stt, sl;
        if (!der_next(&xp, xe, &stt, &sv, &sl) || stt != 0x30) return false;
        const uint8_t *ep = sv, *ee = sv + sl;
        while (ep < ee) {
            const uint8_t *ev; int et, el;
            if (!der_next(&ep, ee, &et, &ev, &el) || et != 0x30) return false;
            const uint8_t *fp = ev, *fe = ev + el; const uint8_t *ov; int ot, ol;
            if (!der_next(&fp, fe, &ot, &ov, &ol) || ot != 6) return false;
            const uint8_t *xv; int xt, xl;
            if (!der_next(&fp, fe, &xt, &xv, &xl)) return false;
            if (xt == 1) { if (!der_next(&fp, fe, &xt, &xv, &xl)) return false; }  /* critical flag */
            if (xt != 4) continue;
            if (oid_is(ov, ol, O_SAN, sizeof O_SAN)) { c->san = xv; c->sanlen = xl; }
            else if (oid_is(ov, ol, O_BC, sizeof O_BC)) {
                const uint8_t *bp = xv, *be = xv + xl; const uint8_t *bv; int bt, bl;
                if (der_next(&bp, be, &bt, &bv, &bl) && bt == 0x30) {
                    const uint8_t *q = bv, *qe = bv + bl; const uint8_t *qv; int qt, ql;
                    if (der_next(&q, qe, &qt, &qv, &ql) && qt == 1 && ql == 1 && qv[0]) c->ca = true;
                }
            }
        }
    }
    /* outer: signatureAlgorithm, signatureValue */
    if (!der_next(&cp, cend, &tag, &v, &l) || tag != 0x30) return false;
    { const uint8_t *ap = v, *ae = v + l; const uint8_t *ov; int ot, ol;
      if (!der_next(&ap, ae, &ot, &ov, &ol) || ot != 6) return false;
      c->sigalg = sigalg_of(ov, ol); }
    if (!der_next(&cp, cend, &tag, &v, &l) || tag != 3 || l < 2) return false;
    c->sig = v + 1; c->siglen = l - 1;
    return true;
}

/* verify `sig` over `msg` with an issuer's public key */
static bool check_sig(const pubkey_t *k, int alg, const uint8_t *msg, int mlen, const uint8_t *sig, int siglen) {
    uint8_t h[64]; int hl, hbits;
    if (alg == SIG_RSA256 || alg == SIG_EC256 || alg == SIG_PSS256) {
        sha256_t c; sha256_init(&c); sha256_update(&c, msg, (size_t)mlen); sha256_final(&c, h); hl = 32; hbits = 256;
    } else if (alg == SIG_RSA384 || alg == SIG_EC384 || alg == SIG_PSS384) { hl = sha512_any(384, msg, (size_t)mlen, h); hbits = 384; }
    else if (alg == SIG_RSA512 || alg == SIG_PSS512) { hl = sha512_any(512, msg, (size_t)mlen, h); hbits = 512; }
    else return false;
    if (alg == SIG_RSA256 || alg == SIG_RSA384 || alg == SIG_RSA512 || alg >= SIG_PSS256)
        return k->type == KEY_RSA && rsa_verify(k->n, k->nlen, k->e, k->elen, hbits, h, hl, sig, siglen, alg >= SIG_PSS256);
    if (k->type != KEY_EC256 && k->type != KEY_EC384) return false;
    int nb = k->type == KEY_EC384 ? 48 : 32;
    /* ECDSA-Sig-Value ::= SEQUENCE { r INTEGER, s INTEGER } */
    const uint8_t *p = sig, *end = sig + siglen, *v; int tag, l;
    if (!der_next(&p, end, &tag, &v, &l) || tag != 0x30) return false;
    const uint8_t *q = v, *qe = v + l; const uint8_t *rv, *sv; int rt, rl, st, sl;
    if (!der_next(&q, qe, &rt, &rv, &rl) || rt != 2 || !der_next(&q, qe, &st, &sv, &sl) || st != 2) return false;
    while (rl > 0 && *rv == 0) { rv++; rl--; }
    while (sl > 0 && *sv == 0) { sv++; sl--; }
    if (rl > nb || sl > nb || rl == 0 || sl == 0) return false;
    uint8_t rb[48] = {0}, sb[48] = {0};
    for (int i = 0; i < rl; i++) rb[nb - rl + i] = rv[i];
    for (int i = 0; i < sl; i++) sb[nb - sl + i] = sv[i];
    return ecdsa_verify(nb == 48 ? 384 : 256, k->pt, 1 + 2 * nb, h, hl, rb, sb);
}

bool pki_verify_sig(const pubkey_t *k, int tls_sigalg, const uint8_t *msg, int mlen, const uint8_t *sig, int siglen) {
    int alg = tls_sigalg == 0x0401 ? SIG_RSA256 : tls_sigalg == 0x0501 ? SIG_RSA384 : tls_sigalg == 0x0601 ? SIG_RSA512 :
              tls_sigalg == 0x0403 ? SIG_EC256 : tls_sigalg == 0x0503 ? SIG_EC384 :
              tls_sigalg == 0x0804 ? SIG_PSS256 : tls_sigalg == 0x0805 ? SIG_PSS384 : tls_sigalg == 0x0806 ? SIG_PSS512 : SIG_NONE;
    if (alg == SIG_NONE) return false;
    return check_sig(k, alg, msg, mlen, sig, siglen);
}

/* ---- hostname ---- */
static bool name_match(const char *pat, int pl, const char *host) {
    int hl = (int)kstrlen(host);
    char a[256], b[256];
    if (pl <= 0 || pl > 250 || hl > 250) return false;
    for (int i = 0; i < pl; i++) a[i] = pat[i] >= 'A' && pat[i] <= 'Z' ? (char)(pat[i] + 32) : pat[i];
    a[pl] = 0;
    for (int i = 0; i < hl; i++) b[i] = host[i] >= 'A' && host[i] <= 'Z' ? (char)(host[i] + 32) : host[i];
    b[hl] = 0;
    if (a[0] == '*' && a[1] == '.') {
        const char *dot = b; while (*dot && *dot != '.') dot++;
        if (!*dot || dot == b) return false;
        return !kstrcmp(dot, a + 1);
    }
    return !kstrcmp(a, b);
}
static bool host_ok(const cert_t *c, const char *host) {
    if (!c->san) return false;
    const uint8_t *p = c->san, *end = c->san + c->sanlen, *v; int tag, l;
    if (!der_next(&p, end, &tag, &v, &l) || tag != 0x30) return false;
    const uint8_t *q = v, *qe = v + l;
    while (q < qe) {
        const uint8_t *gv; int gt, gl;
        if (!der_next(&q, qe, &gt, &gv, &gl)) return false;
        if (gt == 0x82 && name_match((const char *)gv, gl, host)) return true;
    }
    return false;
}

/* ---- trust store (/CA.PEM) ---- */
static int b64v(int c) {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    return c == '+' ? 62 : c == '/' ? 63 : -1;
}
static uint8_t *ca_buf; static uint32_t ca_len; static bool ca_tried;
static void ca_load(void) {
    if (ca_tried) return;
    ca_tried = true;
    fs_dirent_t e;
    if (!fs_ready() || !fs_find(fs_root(), "CA.PEM", &e) || e.is_dir || e.size == 0 || e.size > (2u << 20)) return;
    ca_buf = kmalloc(e.size + 1);
    if (!ca_buf) return;
    int n = fs_read_file(e.cluster, e.size, ca_buf, e.size);
    if (n <= 0) { kfree(ca_buf); ca_buf = NULL; return; }
    ca_len = (uint32_t)n; ca_buf[ca_len] = 0;
}
/* next certificate in the bundle: decodes into der[] (max dmax bytes), returns length or 0 at the end */
static int ca_next(uint32_t *pos, uint8_t *der, int dmax) {
    static const char B[] = "-----BEGIN CERTIFICATE-----", E[] = "-----END CERTIFICATE-----";
    while (*pos < ca_len) {
        uint32_t i = *pos, j;
        bool found = false;
        for (; i + sizeof B < ca_len; i++) if (!kstrncmp((const char *)ca_buf + i, B, sizeof B - 1)) { found = true; break; }
        if (!found) { *pos = ca_len; return 0; }
        i += sizeof B - 1;
        for (j = i; j + sizeof E < ca_len; j++) if (!kstrncmp((const char *)ca_buf + j, E, sizeof E - 1)) break;
        *pos = j + sizeof E - 1;
        int n = 0, acc = 0, bits = 0;
        for (uint32_t x = i; x < j; x++) {
            int v = b64v(ca_buf[x]);
            if (v < 0) continue;
            acc = (acc << 6) | v; bits += 6;
            if (bits >= 8) { bits -= 8; if (n < dmax) der[n++] = (uint8_t)(acc >> bits); acc &= (1 << bits) - 1; }
        }
        if (n > 0 && n < dmax) return n;
    }
    return 0;
}

static int64_t now_stamp(void) {
    int y, mo, d, h, m, s;
    rtc_date(&y, &mo, &d); rtc_get(&h, &m, &s);
    return ((((int64_t)y * 100 + mo) * 100 + d) * 100 + h) * 10000 + m * 100 + s;
}

const char *pki_verify_chain(const char *host, const uint8_t *body, int blen, pubkey_t *leaf) {
    static cert_t chain[8];
    int n = 0;
    if (blen < 3) return "empty certificate message";
    int total = (body[0] << 16) | (body[1] << 8) | body[2];
    if (total + 3 > blen) return "bad certificate message";
    const uint8_t *p = body + 3, *end = body + 3 + total;
    while (p + 3 <= end && n < 8) {
        int cl = (p[0] << 16) | (p[1] << 8) | p[2];
        p += 3;
        if (cl <= 0 || p + cl > end) return "bad certificate length";
        if (!parse_cert(p, cl, &chain[n])) return "unreadable certificate";
        p += cl; n++;
    }
    if (n == 0) return "no certificate sent";
    if (chain[0].key.type == KEY_NONE) return "unsupported server key type";
    if (!host_ok(&chain[0], host)) return "certificate is for a different site name";
    int64_t now = now_stamp();
    for (int i = 0; i < n; i++)
        if ((int64_t)chain[i].nb > now || (int64_t)chain[i].na < now) return "certificate expired or not yet valid (check the clock)";
    /* link the chain, then find an anchor for the last certificate */
    for (int i = 0; i + 1 < n; i++) {
        if (chain[i].ilen != chain[i + 1].slen || memcmp(chain[i].issuer, chain[i + 1].subject, (size_t)chain[i].ilen) != 0) return "certificate chain is out of order";
        if (!chain[i + 1].ca) return "intermediate is not a CA";
        if (!check_sig(&chain[i + 1].key, chain[i].sigalg, chain[i].tbs, chain[i].tbslen, chain[i].sig, chain[i].siglen)) return "certificate signature invalid";
    }
    ca_load();
    if (!ca_buf) return "no trusted root certificates (CA.PEM missing)";
    static uint8_t der[4096];
    static cert_t root;
    cert_t *last = &chain[n - 1];
    uint32_t pos = 0;
    bool anchored = false, sawsub = false;
    for (int dl; !anchored && (dl = ca_next(&pos, der, sizeof der)) > 0; ) {
        if (!parse_cert(der, dl, &root)) continue;
        if (root.slen != last->ilen || memcmp(root.subject, last->issuer, (size_t)root.slen) != 0) continue;
        sawsub = true;
        if (check_sig(&root.key, last->sigalg, last->tbs, last->tbslen, last->sig, last->siglen)) anchored = true;
        if ((int64_t)root.nb > now || (int64_t)root.na < now) anchored = false;
    }
    if (!anchored) return sawsub ? "root signature check failed" : "issuer is not a trusted root";
    *leaf = chain[0].key;
    return NULL;
}
