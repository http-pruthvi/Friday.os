#include "kernel.h"
#include "crypto.h"
#include "pki.h"

/* Minimal TLS 1.2 client: ECDHE (X25519) + AES-128-GCM, cipher suites 0xC02F / 0xC02B.
 * The server certificate chain is validated against /CA.PEM (pki.c) and the ServerKeyExchange signature is
 * checked against the leaf key. `tls_verify = false` (terminal: "tlsverify off") disables this for testing. */
bool tls_verify = true;
const char *tls_err = "";

#define REC_MAX   (16384 + 512)
#define HS_MAX    (28 * 1024)
#define TR_MAX    (48 * 1024)

static struct {
    aesgcm_t cw, sw;
    uint8_t civ[4], siv[4];
    uint64_t cseq, sseq;
    bool txenc, rxenc, open;
    sha256_t hs;
    uint8_t rec[REC_MAX];               /* last decrypted record */
    uint8_t wire[REC_MAX + 32];
    uint8_t hsbuf[HS_MAX];
    int hsn;
    uint8_t app[REC_MAX];               /* pending application data */
    int appn, appp;
    bool closed;
    bool t13;                           /* TLS 1.3 record layer */
    bool chacha;                        /* ChaCha20-Poly1305 instead of AES-GCM */
    bool a256;                          /* AES-256-GCM (else AES-128) */
    bool h384;                          /* suite hash is SHA-384 (else SHA-256) */
    uint8_t tr[TR_MAX]; int trn;        /* raw handshake transcript, hashed on demand when h384 */
    uint8_t ckc[32], cks[32], civ12[12], siv12[12];     /* ChaCha keys; TLS 1.2 fixed IVs */
    uint8_t civ13[12], siv13[12], cap[48], sap[48];
} T;

/* TLS 1.3 session resumption (RFC 8446 4.6.1 / 2.2, psk_dhe_ke): one cached ticket, for the last host that sent one. The ticket is used once. */
static struct { char host[64]; uint8_t ticket[640]; int tl; uint8_t psk[48]; uint32_t age_add, life; uint64_t t0; bool h384, valid; } tc;
static char cur_host[64];
static uint8_t res_ms[48];                                           /* resumption master secret of the open session */
static bool res_have, psk_offer;
int tls_resumed_count;                                              /* sessions that were resumed (shown by Terminal: tlsinfo) */
bool tls_last_resumed;

/* ---- randomness: TSC + tick counter + MAC folded through SHA-256 (not a certified entropy source) ---- */
static uint8_t rng_state[32];
static uint64_t rdtsc(void) { uint32_t lo, hi; __asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi)); return ((uint64_t)hi << 32) | lo; }
static void rng_bytes(uint8_t *out, int n) {
    static uint32_t ctr;
    while (n > 0) {
        sha256_t c; uint8_t in[32];
        uint64_t t = rdtsc(), k = ticks;
        sha256_init(&c);
        sha256_update(&c, rng_state, 32);
        sha256_update(&c, &t, 8); sha256_update(&c, &k, 8); sha256_update(&c, net.mac, 6); sha256_update(&c, &ctr, 4);
        ctr++;
        sha256_final(&c, in);
        for (int i = 0; i < 32; i++) rng_state[i] ^= in[i];
        for (int i = 0; i < 32 && n > 0; i++, n--) *out++ = in[i];
    }
}

/* ---- transport helpers ---- */
static int read_exact(uint8_t *buf, int n, int timeout_ms) {     /* 1 ok, 0 closed before first byte, -1 error */
    int got = 0;
    while (got < n) {
        int r = tcp_recv(buf + got, n - got, timeout_ms);
        if (r == 0) return got == 0 ? 0 : -1;
        if (r < 0) return -1;
        got += r;
    }
    return 1;
}

static void be64(uint8_t *p, uint64_t v) { for (int i = 0; i < 8; i++) p[i] = (uint8_t)(v >> (56 - 8 * i)); }

static void aead_seal(const uint8_t iv[12], const uint8_t *aad, size_t al, const uint8_t *in, size_t n, uint8_t *out, uint8_t tag[16]) {
    if (T.chacha) chapoly_seal(T.ckc, iv, aad, al, in, n, out, tag); else aesgcm_seal(&T.cw, iv, aad, al, in, n, out, tag);
}
static int aead_open(const uint8_t iv[12], const uint8_t *aad, size_t al, const uint8_t *in, size_t n, uint8_t *out, const uint8_t tag[16]) {
    return T.chacha ? chapoly_open(T.cks, iv, aad, al, in, n, out, tag) : aesgcm_open(&T.sw, iv, aad, al, in, n, out, tag);
}

static void hs_update(const uint8_t *d, int n) {                    /* transcript: SHA-256 streamed, raw copy kept for SHA-384 suites */
    sha256_update(&T.hs, d, (size_t)n);
    if (T.trn >= 0 && T.trn + n <= TR_MAX) { for (int i = 0; i < n; i++) T.tr[T.trn + i] = d[i]; T.trn += n; }
    else T.trn = -1;                                                 /* too long: handshake will fail its checks */
}
#define HL (T.h384 ? 48 : 32)
static void hash_now(uint8_t out[48]) {
    if (T.h384) { if (T.trn < 0) { for (int i = 0; i < 48; i++) out[i] = 0; } else sha384(T.tr, (size_t)T.trn, out); }
    else { sha256_t c = T.hs; sha256_final(&c, out); }
}
static void hmac_h(const uint8_t *key, const uint8_t *msg, size_t ml, uint8_t *out) {      /* key is HL bytes */
    if (T.h384) hmac_sha384(key, 48, msg, ml, out); else hmac_sha256(key, 32, msg, ml, out);
}
static void prf12(const uint8_t *secret, size_t sl, const char *label, const uint8_t *seed, size_t seedl, uint8_t *out, size_t outl) {
    if (T.h384) tls12_prf384(secret, sl, label, seed, seedl, out, outl); else tls12_prf(secret, sl, label, seed, seedl, out, outl);
}

static bool send_record(uint8_t type, const uint8_t *d, int n) {
    uint8_t *w = T.wire;
    int len = n;
    w[0] = type; w[1] = 3; w[2] = 3;
    if (T.txenc && T.t13) {
        static uint8_t tmp[REC_MAX];
        uint8_t iv[12], aad[5];
        if (n > 16384) return false;
        for (int i = 0; i < n; i++) tmp[i] = d[i];
        tmp[n] = type;
        w[0] = 23;
        len = n + 1 + 16;
        aad[0] = 23; aad[1] = 3; aad[2] = 3; aad[3] = (uint8_t)(len >> 8); aad[4] = (uint8_t)len;
        for (int i = 0; i < 12; i++) iv[i] = T.civ13[i];
        for (int i = 0; i < 8; i++) iv[4 + i] ^= (uint8_t)(T.cseq >> (56 - 8 * i));
        aead_seal(iv, aad, 5, tmp, (size_t)n + 1, w + 5, w + 5 + n + 1);
        T.cseq++;
    } else if (T.txenc && T.chacha) {                                   /* TLS 1.2 ChaCha20-Poly1305: nonce = fixed IV xor sequence, no explicit nonce */
        uint8_t iv[12], aad[13];
        for (int i = 0; i < 12; i++) iv[i] = T.civ12[i];
        for (int i = 0; i < 8; i++) iv[4 + i] ^= (uint8_t)(T.cseq >> (56 - 8 * i));
        be64(aad, T.cseq); aad[8] = type; aad[9] = 3; aad[10] = 3; aad[11] = (uint8_t)(n >> 8); aad[12] = (uint8_t)n;
        aead_seal(iv, aad, 13, d, (size_t)n, w + 5, w + 5 + n);
        T.cseq++;
        len = n + 16;
    } else if (T.txenc) {
        uint8_t iv[12], aad[13];
        for (int i = 0; i < 4; i++) iv[i] = T.civ[i];
        be64(iv + 4, T.cseq);
        be64(aad, T.cseq); aad[8] = type; aad[9] = 3; aad[10] = 3; aad[11] = (uint8_t)(n >> 8); aad[12] = (uint8_t)n;
        be64(w + 5, T.cseq);
        aesgcm_seal(&T.cw, iv, aad, 13, d, (size_t)n, w + 13, w + 13 + n);
        T.cseq++;
        len = 8 + n + 16;
    } else for (int i = 0; i < n; i++) w[5 + i] = d[i];
    w[3] = (uint8_t)(len >> 8); w[4] = (uint8_t)len;
    return tcp_send(w, 5 + len) >= 0;
}

static bool send_hs(const uint8_t *msg, int n) {                 /* a complete handshake message, hashed then sent */
    hs_update(msg, n);
    return send_record(22, msg, n);
}

/* Read one record into T.rec. Returns plaintext length (>=0), -1 error, -2 closed. *type set. */
static int read_record(uint8_t *type, int timeout_ms) {
    uint8_t h[5];
    int r = read_exact(h, 5, timeout_ms);
    if (r == 0) return -2;
    if (r < 0) return -1;
    int len = (h[3] << 8) | h[4];
    if (len > REC_MAX + 8 + 16 || len > (int)sizeof T.wire) return -1;
    if (read_exact(T.wire, len, timeout_ms) <= 0) return -1;
    *type = h[0];
    if (T.t13 && T.rxenc && h[0] != 20) {
        if (h[0] != 23 || len < 17) return -1;
        int pl = len - 16;
        uint8_t iv[12];
        for (int i = 0; i < 12; i++) iv[i] = T.siv13[i];
        for (int i = 0; i < 8; i++) iv[4 + i] ^= (uint8_t)(T.sseq >> (56 - 8 * i));
        if (!aead_open(iv, h, 5, T.wire, (size_t)pl, T.rec, T.wire + pl)) return -1;
        T.sseq++;
        while (pl > 0 && T.rec[pl - 1] == 0) pl--;
        if (pl == 0) return -1;
        *type = T.rec[pl - 1];
        return pl - 1;
    }
    if (!T.rxenc || h[0] == 20) {
        for (int i = 0; i < len; i++) T.rec[i] = T.wire[i];
        return len;
    }
    if (T.chacha) {
        if (len < 16) return -1;
        int cl = len - 16;
        uint8_t iv[12], aad[13];
        for (int i = 0; i < 12; i++) iv[i] = T.siv12[i];
        for (int i = 0; i < 8; i++) iv[4 + i] ^= (uint8_t)(T.sseq >> (56 - 8 * i));
        be64(aad, T.sseq); aad[8] = h[0]; aad[9] = 3; aad[10] = 3; aad[11] = (uint8_t)(cl >> 8); aad[12] = (uint8_t)cl;
        if (!aead_open(iv, aad, 13, T.wire, (size_t)cl, T.rec, T.wire + cl)) return -1;
        T.sseq++;
        return cl;
    }
    if (len < 8 + 16) return -1;
    int pl = len - 8 - 16;
    uint8_t iv[12], aad[13];
    for (int i = 0; i < 4; i++) iv[i] = T.siv[i];
    for (int i = 0; i < 8; i++) iv[4 + i] = T.wire[i];
    be64(aad, T.sseq); aad[8] = h[0]; aad[9] = 3; aad[10] = 3; aad[11] = (uint8_t)(pl >> 8); aad[12] = (uint8_t)pl;
    if (!aesgcm_open(&T.sw, iv, aad, 13, T.wire + 8, (size_t)pl, T.rec, T.wire + 8 + pl)) return -1;
    T.sseq++;
    return pl;
}

static int put16(uint8_t *p, int v) { p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v; return 2; }

/* ---- TLS 1.3 (RFC 8446): TLS_AES_128_GCM_SHA256, x25519 ---- */
static void expand_label(const uint8_t *secret, const char *label, const uint8_t *ctx, int cl, uint8_t *out, int ol) {
    uint8_t info[2 + 1 + 6 + 12 + 1 + 48 + 1];
    int ll = (int)kstrlen(label), p = 0;
    info[p++] = (uint8_t)(ol >> 8); info[p++] = (uint8_t)ol;
    info[p++] = (uint8_t)(6 + ll);
    for (int i = 0; i < 6; i++) info[p++] = (uint8_t)"tls13 "[i];
    for (int i = 0; i < ll; i++) info[p++] = (uint8_t)label[i];
    info[p++] = (uint8_t)cl;
    for (int i = 0; i < cl; i++) info[p++] = ctx[i];
    info[p++] = 1;
    uint8_t t[48]; hmac_h(secret, info, (size_t)p, t);
    for (int i = 0; i < ol; i++) out[i] = t[i];
}
static void set_keys(const uint8_t *secret, bool client, uint8_t *iv) {
    uint8_t key[32];
    if (T.chacha) { expand_label(secret, "key", 0, 0, client ? T.ckc : T.cks, 32); }
    else if (T.a256) { expand_label(secret, "key", 0, 0, key, 32); aesgcm_init256(client ? &T.cw : &T.sw, key); }
    else { expand_label(secret, "key", 0, 0, key, 16); aesgcm_init(client ? &T.cw : &T.sw, key); }
    expand_label(secret, "iv", 0, 0, iv, 12);
}

static bool tls13_finish(const char *host, const uint8_t *shared, const uint8_t *psk, int timeout_ms) {
    uint8_t zero[48] = {0}, eh[48], early[48], derived[48], hs[48], chs[48], shs[48], th[48], master[48];
    pubkey_t leaf; bool have_leaf = false, got_fin = false, got_cv = false;
    { uint8_t z = 0; for (int i = 0; i < 32; i++) z |= shared[i]; if (!z) return false; }
    if (T.h384) sha384((const uint8_t *)"", 0, eh); else { sha256_t c; sha256_init(&c); sha256_final(&c, eh); }
    hmac_h(zero, psk ? psk : zero, (size_t)HL, early);                      /* early secret: PSK when resuming, else zeros */
    expand_label(early, "derived", eh, HL, derived, HL);
    { uint8_t t[48]; hmac_h(derived, shared, 32, t); for (int i = 0; i < HL; i++) hs[i] = t[i]; }
    hash_now(th);
    expand_label(hs, "c hs traffic", th, HL, chs, HL);
    expand_label(hs, "s hs traffic", th, HL, shs, HL);
    set_keys(shs, false, T.siv13); set_keys(chs, true, T.civ13);
    T.t13 = true; T.rxenc = true; T.sseq = 0; T.cseq = 0; T.txenc = false; T.hsn = 0;

    uint8_t type;
    while (!got_fin) {
        while (T.hsn < 4 || T.hsn < 4 + ((T.hsbuf[1] << 16) | (T.hsbuf[2] << 8) | T.hsbuf[3])) {
            int n = read_record(&type, timeout_ms);
            if (n < 0) return false;
            if (type == 21) { tls_err = "server sent an alert"; return false; }
            if (T.rxenc && type == 20) continue;                             /* middlebox-compat CCS */
            if (type != 22 || T.hsn + n > HS_MAX) return false;
            for (int i = 0; i < n; i++) T.hsbuf[T.hsn + i] = T.rec[i];
            T.hsn += n;
            if (T.hsn >= 4 && ((T.hsbuf[1] << 16) | (T.hsbuf[2] << 8) | T.hsbuf[3]) > HS_MAX - 4) return false;
        }
        int mt = T.hsbuf[0], ml = (T.hsbuf[1] << 16) | (T.hsbuf[2] << 8) | T.hsbuf[3];
        uint8_t *b = T.hsbuf + 4;
        bool hashed = false;
        if (mt == 8) {                                                        /* EncryptedExtensions */
        } else if (mt == 11) {                                                /* Certificate */
            hs_update(T.hsbuf, 4 + ml); hashed = true;
            if (tls_verify) {
                if (ml < 4 || b[0] + 1 + 3 > ml) { tls_err = "bad certificate message"; return false; }
                const uint8_t *rp = b + 1 + b[0]; const uint8_t *re = b + ml;
                int ll = (rp[0] << 16) | (rp[1] << 8) | rp[2]; rp += 3;
                if (rp + ll > re) { tls_err = "bad certificate message"; return false; }
                re = rp + ll;
                uint8_t *wp = b + 3;
                while (rp < re) {
                    if (re - rp < 3) return false;
                    int cl = (rp[0] << 16) | (rp[1] << 8) | rp[2];
                    if (rp + 3 + cl + 2 > re) return false;
                    for (int i = 0; i < 3 + cl; i++) wp[i] = rp[i];
                    wp += 3 + cl; rp += 3 + cl;
                    int xl = (rp[0] << 8) | rp[1]; rp += 2;
                    if (rp + xl > re) return false;
                    rp += xl;
                }
                int tot = (int)(wp - (b + 3));
                b[0] = (uint8_t)(tot >> 16); b[1] = (uint8_t)(tot >> 8); b[2] = (uint8_t)tot;
                const char *why = pki_verify_chain(host, b, tot + 3, &leaf);
                if (why) { tls_err = why; return false; }
                have_leaf = true;
            }
        } else if (mt == 15) {                                                /* CertificateVerify */
            if (tls_verify) {
                if (!have_leaf || ml < 4) { tls_err = "server sent no usable certificate"; return false; }
                int alg = (b[0] << 8) | b[1], sl = (b[2] << 8) | b[3];
                if (4 + sl > ml || (alg != 0x0804 && alg != 0x0805 && alg != 0x0806 && alg != 0x0403 && alg != 0x0503)) { tls_err = "unsupported signature type"; return false; }
                static const char ctxs[] = "TLS 1.3, server CertificateVerify";
                uint8_t sd[64 + 33 + 1 + 48];
                for (int i = 0; i < 64; i++) sd[i] = 0x20;
                for (int i = 0; i < 33; i++) sd[64 + i] = (uint8_t)ctxs[i];
                sd[97] = 0;
                hash_now(sd + 98);
                if (!pki_verify_sig(&leaf, alg, sd, 98 + HL, b + 4, sl)) { tls_err = "handshake signature is invalid"; return false; }
            }
            got_cv = true;
        } else if (mt == 20) {                                                /* Finished */
            if (ml != HL || (tls_verify && !got_cv && !psk)) return false;
            uint8_t fk[48], exp[48], d = 0;
            expand_label(shs, "finished", 0, 0, fk, HL);
            hash_now(th);
            hmac_h(fk, th, (size_t)HL, exp);
            for (int i = 0; i < HL; i++) d |= exp[i] ^ b[i];
            if (d) { tls_err = "server Finished does not match"; return false; }
            got_fin = true;
        } else return false;
        if (!hashed) hs_update(T.hsbuf, 4 + ml);
        for (int i = 4 + ml; i < T.hsn; i++) T.hsbuf[i - 4 - ml] = T.hsbuf[i];
        T.hsn -= 4 + ml;
    }
    /* application secrets (transcript through server Finished), then our Finished under the handshake keys */
    hash_now(th);
    expand_label(hs, "derived", eh, HL, derived, HL);
    hmac_h(derived, zero, (size_t)HL, master);
    expand_label(master, "c ap traffic", th, HL, T.cap, HL);
    expand_label(master, "s ap traffic", th, HL, T.sap, HL);
    uint8_t fk[48], fin[4 + 48];
    expand_label(chs, "finished", 0, 0, fk, HL);
    fin[0] = 20; fin[1] = 0; fin[2] = 0; fin[3] = (uint8_t)HL;
    hmac_h(fk, th, (size_t)HL, fin + 4);
    T.txenc = true; T.cseq = 0;
    if (!send_hs(fin, 4 + HL)) return false;
    set_keys(T.cap, true, T.civ13); T.cseq = 0;
    set_keys(T.sap, false, T.siv13); T.sseq = 0;
    T.open = true;
    hash_now(th);                                                     /* transcript through the client Finished -> resumption master secret */
    expand_label(master, "res master", th, HL, res_ms, HL); res_have = true;
    return true;
}

static uint8_t ch_buf[1280];                                          /* the ClientHello being sent (kept: HelloRetryRequest hashes the first one) */
static int build_ch(const uint8_t cr[32], const char *host, int grp, const uint8_t *ks, int kl, const uint8_t *cookie, int ckl) {
    uint8_t *ch = ch_buf; int p = 4;
    ch[p++] = 3; ch[p++] = 3;
    for (int i = 0; i < 32; i++) ch[p++] = cr[i];
    ch[p++] = 0;                                            /* no session id */
    p += put16(ch + p, 18); p += put16(ch + p, 0x1301); p += put16(ch + p, 0x1302); p += put16(ch + p, 0x1303); p += put16(ch + p, 0xC02F); p += put16(ch + p, 0xC02B); p += put16(ch + p, 0xC030); p += put16(ch + p, 0xC02C); p += put16(ch + p, 0xCCA8); p += put16(ch + p, 0xCCA9);
    ch[p++] = 1; ch[p++] = 0;                               /* null compression */
    int ext = p; p += 2;
    int hl = (int)kstrlen(host);
    p += put16(ch + p, 0);  p += put16(ch + p, hl + 5); p += put16(ch + p, hl + 3); ch[p++] = 0; p += put16(ch + p, hl);
    for (int i = 0; i < hl; i++) ch[p++] = (uint8_t)host[i];
    p += put16(ch + p, 10); p += put16(ch + p, 8); p += put16(ch + p, 6); p += put16(ch + p, 0x001d); p += put16(ch + p, 0x0017); p += put16(ch + p, 0x0018);   /* groups: x25519, P-256, P-384 (certificates) */
    p += put16(ch + p, 11); p += put16(ch + p, 2); ch[p++] = 1; ch[p++] = 0;                                   /* point formats */
    p += put16(ch + p, 13); p += put16(ch + p, 18); p += put16(ch + p, 16);
    p += put16(ch + p, 0x0804); p += put16(ch + p, 0x0805); p += put16(ch + p, 0x0806); p += put16(ch + p, 0x0403); p += put16(ch + p, 0x0503);
    p += put16(ch + p, 0x0401); p += put16(ch + p, 0x0501); p += put16(ch + p, 0x0601);                                                                              /* sig algs */
    p += put16(ch + p, 43); p += put16(ch + p, 5); ch[p++] = 4; p += put16(ch + p, 0x0304); p += put16(ch + p, 0x0303);                                              /* supported_versions */
    p += put16(ch + p, 51); p += put16(ch + p, kl + 6); p += put16(ch + p, kl + 4); p += put16(ch + p, grp); p += put16(ch + p, kl);                                 /* key_share */
    for (int i = 0; i < kl; i++) ch[p++] = ks[i];
    if (ckl > 0) { p += put16(ch + p, 44); p += put16(ch + p, ckl + 2); p += put16(ch + p, ckl); for (int i = 0; i < ckl; i++) ch[p++] = cookie[i]; }   /* cookie echoed after HelloRetryRequest */
    int bstart = 0, bl = tc.h384 ? 48 : 32;
    if (psk_offer) {                                                /* psk_key_exchange_modes (psk_dhe_ke) + pre_shared_key, which must be the last extension */
        p += put16(ch + p, 45); p += put16(ch + p, 2); ch[p++] = 1; ch[p++] = 1;
        int idl = 2 + tc.tl + 4;
        p += put16(ch + p, 41); p += put16(ch + p, 2 + idl + 2 + 1 + bl);
        p += put16(ch + p, idl); p += put16(ch + p, tc.tl);
        for (int i = 0; i < tc.tl; i++) ch[p++] = tc.ticket[i];
        uint32_t age = (uint32_t)((ticks - tc.t0) * 10) + tc.age_add;
        ch[p++] = (uint8_t)(age >> 24); ch[p++] = (uint8_t)(age >> 16); ch[p++] = (uint8_t)(age >> 8); ch[p++] = (uint8_t)age;
        bstart = p; p += put16(ch + p, 1 + bl); ch[p++] = (uint8_t)bl; for (int i = 0; i < bl; i++) ch[p++] = 0;
    }
    put16(ch + ext, p - ext - 2);
    ch[0] = 1; ch[1] = 0; put16(ch + 2, p - 4);
    if (psk_offer) {                                                /* binder = HMAC(finished key of "res binder", hash of the ClientHello up to the binders) */
        uint8_t zero[48] = {0}, early[48], eh[48], bk[48], fk[48], th[48], bd[48];
        bool save = T.h384; T.h384 = tc.h384;
        if (T.h384) sha384((const uint8_t *)"", 0, eh); else { sha256_t c; sha256_init(&c); sha256_final(&c, eh); }
        hmac_h(zero, tc.psk, (size_t)bl, early);
        expand_label(early, "res binder", eh, bl, bk, bl);
        expand_label(bk, "finished", 0, 0, fk, bl);
        if (T.h384) sha384(ch, (size_t)bstart, th); else { sha256_t c; sha256_init(&c); sha256_update(&c, ch, (size_t)bstart); sha256_final(&c, th); }
        hmac_h(fk, th, (size_t)bl, bd);
        T.h384 = save;
        for (int i = 0; i < bl; i++) ch[bstart + 3 + i] = bd[i];
    }
    return p;
}

static bool tls_connect_inner(const char *host, int timeout_ms) {
    uint8_t cr[32], sr[32], priv[32], pub[32], spub[65], pms[32], ms[48], kb[88];
    uint8_t ppriv[32], ppub[65];                              /* P-256 key pair (HelloRetryRequest, or a TLS 1.2 server that chose P-256) */
    int ugrp = 0x001d, hrr_cs = 0, ch1_len = 0; bool hrr_seen = false, psk_sel = false;
    static const uint8_t base[32] = { 9 };
    bool have_spub = false, have_leaf = false;
    pubkey_t leaf;
    tls_err = "";
    T.txenc = T.rxenc = T.closed = T.t13 = T.chacha = T.a256 = T.h384 = false; T.trn = 0; T.cseq = T.sseq = 0; T.hsn = 0; T.appn = T.appp = 0; T.open = false;
    sha256_init(&T.hs);
    rng_bytes(cr, 32); rng_bytes(priv, 32);
    x25519(pub, priv, base);

    /* ClientHello (offers x25519 first; a server that wants P-256 answers with HelloRetryRequest) */
    if (psk_offer) T.h384 = tc.h384;
    int p = build_ch(cr, host, 0x001d, pub, 32, 0, 0);
    ch1_len = p;
    if (!send_hs(ch_buf, p)) return false;

    /* server flight */
    bool done = false, sh = false, t13 = false;
    uint8_t type;
    while (!done) {
        /* make sure a complete handshake message is buffered */
        while (T.hsn < 4 || T.hsn < 4 + ((T.hsbuf[1] << 16) | (T.hsbuf[2] << 8) | T.hsbuf[3])) {
            int n = read_record(&type, timeout_ms);
            if (n < 0) return false;
            if (type == 21) return false;                    /* alert */
            if (type == 20) { if (sh && !t13) { T.rxenc = true; T.sseq = 0; } continue; }      /* TLS 1.2: server switches to encryption; 1.3 compat CCS is ignored */
            if (type != 22 || T.hsn + n > HS_MAX) return false;
            for (int i = 0; i < n; i++) T.hsbuf[T.hsn + i] = T.rec[i];
            T.hsn += n;
            if (T.hsn >= 4 && ((T.hsbuf[1] << 16) | (T.hsbuf[2] << 8) | T.hsbuf[3]) > HS_MAX - 4) return false;
        }
        int mt = T.hsbuf[0], ml = (T.hsbuf[1] << 16) | (T.hsbuf[2] << 8) | T.hsbuf[3];
        uint8_t *b = T.hsbuf + 4;
        if (mt == 2) {                                                  /* ServerHello */
            if (ml < 38 || b[0] != 3 || b[1] != 3) return false;
            for (int i = 0; i < 32; i++) sr[i] = b[2 + i];
            int sl = b[34];
            int cs = (b[35 + sl] << 8) | b[36 + sl];
            int eo = 35 + sl + 3;                                       /* extensions (TLS 1.3 detection) */
            int ver = 0, kgrp = 0, klen = 0, hrr_grp = 0, ckl = 0; const uint8_t *kptr = 0, *ck = 0;
            if (eo + 2 <= ml) {
                int el = (b[eo] << 8) | b[eo + 1]; eo += 2;
                int ee = eo + el < ml ? eo + el : ml;
                while (eo + 4 <= ee) {
                    int et = (b[eo] << 8) | b[eo + 1], xl = (b[eo + 2] << 8) | b[eo + 3];
                    if (eo + 4 + xl > ee) break;
                    if (et == 43 && xl == 2) ver = (b[eo + 4] << 8) | b[eo + 5];
                    if (et == 51 && xl == 2) hrr_grp = (b[eo + 4] << 8) | b[eo + 5];                          /* HelloRetryRequest: selected group only */
                    if (et == 41 && xl == 2 && ((b[eo + 4] << 8) | b[eo + 5]) == 0) psk_sel = true;                  /* server accepted our PSK */
                    if (et == 44 && xl >= 3) { ckl = (b[eo + 4] << 8) | b[eo + 5]; if (ckl + 2 == xl) ck = b + eo + 6; else ckl = 0; }
                    if (et == 51 && xl >= 4) { kgrp = (b[eo + 4] << 8) | b[eo + 5]; klen = (b[eo + 6] << 8) | b[eo + 7]; kptr = b + eo + 8; if (klen + 4 != xl) kptr = 0; }
                    eo += 4 + xl;
                }
            }
            if (ver == 0x0304) {
                static const uint8_t hrr[8] = { 0xCF,0x21,0xAD,0x74,0xE5,0x9A,0x61,0x11 };
                int same = 1; for (int i = 0; i < 8; i++) if (sr[i] != hrr[i]) same = 0;
                if (same) {                                             /* HelloRetryRequest: restart the transcript, send a second ClientHello with a P-256 key share */
                    psk_offer = false;                                  /* second ClientHello: full handshake (the ticket was for an x25519 session) */
                    if (hrr_seen || hrr_grp != 0x0017 || (cs != 0x1301 && cs != 0x1302 && cs != 0x1303) || ckl > 300) { tls_err = "server asked for a key share this client cannot give"; return false; }
                    hrr_seen = true; hrr_cs = cs; ugrp = 0x0017;
                    int hl2 = cs == 0x1302 ? 48 : 32; uint8_t mh[4 + 48];
                    if (cs == 0x1302) sha384(ch_buf, (size_t)ch1_len, mh + 4); else { sha256_t c; sha256_init(&c); sha256_update(&c, ch_buf, (size_t)ch1_len); sha256_final(&c, mh + 4); }
                    mh[0] = 254; mh[1] = 0; mh[2] = 0; mh[3] = (uint8_t)hl2;      /* message_hash replaces the first ClientHello in the transcript (RFC 8446 4.4.1) */
                    T.trn = 0; sha256_init(&T.hs); hs_update(mh, 4 + hl2);
                    hs_update(T.hsbuf, 4 + ml);
                    for (int i = 4 + ml; i < T.hsn; i++) T.hsbuf[i - 4 - ml] = T.hsbuf[i];
                    T.hsn -= 4 + ml;
                    uint8_t ckcopy[300]; for (int i = 0; i < ckl; i++) ckcopy[i] = ck[i];   /* ck points into hsbuf that was just shifted */
                    do { rng_bytes(ppriv, 32); } while (!p256_ecdh(ppriv, 0, ppub, pms));
                    ch1_len = build_ch(cr, host, 0x0017, ppub, 65, ckcopy, ckl);
                    if (!send_hs(ch_buf, ch1_len)) return false;
                    continue;
                }
                if ((cs != 0x1301 && cs != 0x1302 && cs != 0x1303) || (hrr_seen && cs != hrr_cs) || kgrp != ugrp || klen != (ugrp == 0x0017 ? 65 : 32) || !kptr) { tls_err = "unsupported TLS 1.3 parameters"; return false; }
                if (psk_sel && (!psk_offer || (cs == 0x1302) != tc.h384)) { tls_err = "server picked a PSK it was not offered"; return false; }
                for (int i = 0; i < klen; i++) spub[i] = kptr[i];
                t13 = true; T.chacha = cs == 0x1303; T.a256 = cs == 0x1302; T.h384 = cs == 0x1302;
            } else if (cs != 0xC02F && cs != 0xC02B && cs != 0xC030 && cs != 0xC02C && cs != 0xCCA8 && cs != 0xCCA9) return false;
            else { T.chacha = cs == 0xCCA8 || cs == 0xCCA9; T.a256 = cs == 0xC030 || cs == 0xC02C; T.h384 = T.a256; }
            sh = true;
        } else if (mt == 12) {                                          /* ServerKeyExchange */
            int cv = ml >= 4 ? (b[1] << 8) | b[2] : 0, plen = ml >= 4 ? b[3] : 0;
            if (!sh || b[0] != 3 || !((cv == 0x001d && plen == 32) || (cv == 0x0017 && plen == 65)) || ml < 4 + plen) return false;
            ugrp = cv;
            for (int i = 0; i < plen; i++) spub[i] = b[4 + i];
            have_spub = true;
            if (tls_verify) {                                           /* signature over client_random + server_random + ECDH params */
                int po = 4 + plen;
                if (!have_leaf || ml < po + 4) { tls_err = "server sent no usable certificate"; return false; }
                int alg = (b[po] << 8) | b[po + 1], sl = (b[po + 2] << 8) | b[po + 3];
                static uint8_t sd[64 + 4 + 65];
                for (int i = 0; i < 32; i++) { sd[i] = cr[i]; sd[32 + i] = sr[i]; }
                for (int i = 0; i < po; i++) sd[64 + i] = b[i];
                if (po + 4 + sl > ml || !pki_verify_sig(&leaf, alg, sd, 64 + po, b + po + 4, sl)) { tls_err = "key-exchange signature is invalid"; return false; }
            }
        } else if (mt == 14) {
            done = true;
        } else if (mt == 11) {
            if (tls_verify) {
                const char *why = pki_verify_chain(host, b, ml, &leaf);
                if (why) { tls_err = why; return false; }
                have_leaf = true;
            }
        } else if (mt == 13) {
            /* CertificateRequest: hashed but not interpreted */
        } else return false;
        hs_update(T.hsbuf, 4 + ml);
        for (int i = 4 + ml; i < T.hsn; i++) T.hsbuf[i - 4 - ml] = T.hsbuf[i];
        T.hsn -= 4 + ml;
        if (t13) break;
    }
    if (t13) {
        uint8_t sh32[32];
        if (ugrp == 0x0017) { if (!p256_ecdh(ppriv, spub, ppub, sh32)) { tls_err = "server key share is not a valid P-256 point"; return false; } }
        else x25519(sh32, priv, spub);
        tls_last_resumed = psk_sel;
        return tls13_finish(host, sh32, psk_sel ? tc.psk : 0, timeout_ms);
    }
    if (!have_spub) return false;

    /* key exchange + key schedule */
    if (ugrp == 0x0017) {                                            /* TLS 1.2 ECDHE with P-256 */
        uint8_t cke[70];
        do { rng_bytes(ppriv, 32); } while (!p256_ecdh(ppriv, 0, ppub, pms));
        cke[0] = 16; cke[1] = 0; cke[2] = 0; cke[3] = 66; cke[4] = 65;
        for (int i = 0; i < 65; i++) cke[5 + i] = ppub[i];
        if (!send_hs(cke, 70)) return false;
        if (!p256_ecdh(ppriv, spub, ppub, pms)) { tls_err = "server key share is not a valid P-256 point"; return false; }
    } else {
        uint8_t cke[37];
        cke[0] = 16; cke[1] = 0; cke[2] = 0; cke[3] = 33; cke[4] = 32;
        for (int i = 0; i < 32; i++) cke[5 + i] = pub[i];
        if (!send_hs(cke, 37)) return false;
        x25519(pms, priv, spub);
    }
    uint8_t seed[64];
    for (int i = 0; i < 32; i++) { seed[i] = cr[i]; seed[32 + i] = sr[i]; }
    prf12(pms, 32, "master secret", seed, 64, ms, 48);
    for (int i = 0; i < 32; i++) { seed[i] = sr[i]; seed[32 + i] = cr[i]; }
    if (T.chacha) {                                                   /* key block: client key, server key, client IV, server IV */
        prf12(ms, 48, "key expansion", seed, 64, kb, 88);
        for (int i = 0; i < 32; i++) { T.ckc[i] = kb[i]; T.cks[i] = kb[32 + i]; }
        for (int i = 0; i < 12; i++) { T.civ12[i] = kb[64 + i]; T.siv12[i] = kb[76 + i]; }
    } else {
        int kl = T.a256 ? 32 : 16;
        prf12(ms, 48, "key expansion", seed, 64, kb, (size_t)(2 * kl + 8));
        if (T.a256) { aesgcm_init256(&T.cw, kb); aesgcm_init256(&T.sw, kb + 32); } else { aesgcm_init(&T.cw, kb); aesgcm_init(&T.sw, kb + 16); }
        for (int i = 0; i < 4; i++) { T.civ[i] = kb[2 * kl + i]; T.siv[i] = kb[2 * kl + 4 + i]; }
    }

    uint8_t one = 1;
    if (!send_record(20, &one, 1)) return false;               /* ChangeCipherSpec */
    T.txenc = true; T.cseq = 0;
    uint8_t hh[48], fin[16];
    hash_now(hh);
    fin[0] = 20; fin[1] = 0; fin[2] = 0; fin[3] = 12;
    prf12(ms, 48, "client finished", hh, (size_t)HL, fin + 4, 12);
    if (!send_hs(fin, 16)) return false;

    hash_now(hh);
    uint8_t expect[12];
    prf12(ms, 48, "server finished", hh, (size_t)HL, expect, 12);
    for (;;) {
        int n = read_record(&type, timeout_ms);
        if (n < 0) return false;
        if (type == 20) { T.rxenc = true; T.sseq = 0; continue; }
        if (type != 22 || n != 16 || T.rec[0] != 20 || !T.rxenc) return false;
        uint8_t d = 0;
        for (int i = 0; i < 12; i++) d |= T.rec[4 + i] ^ expect[i];
        if (d) return false;
        break;
    }
    T.open = true;
    return true;
}

bool tls_connect(const char *host, int timeout_ms) {
    size_t hl = kstrlen(host);
    res_have = false; tls_last_resumed = false;
    psk_offer = tc.valid && hl < sizeof cur_host && !kstrcmp(tc.host, host) && ticks - tc.t0 < (uint64_t)tc.life * 100;
    if (psk_offer) tc.valid = false;                                  /* a ticket is used once; the new session brings a new one */
    bool was = psk_offer;
    kstrcpy_n(cur_host, host, sizeof cur_host);
    bool ok = tls_connect_inner(host, timeout_ms);
    if (ok && tls_last_resumed) tls_resumed_count++;
    if (!ok && was) tls_err = tls_err[0] ? tls_err : "resumed handshake failed (next connect will be a full handshake)";
    psk_offer = false;
    return ok;
}

int tls_send(const void *data, int len) {
    const uint8_t *d = data;
    int sent = 0;
    if (!T.open) return -1;
    while (sent < len) {
        int n = len - sent > 4096 ? 4096 : len - sent;
        if (!send_record(23, d + sent, n)) return -1;
        sent += n;
    }
    return sent;
}

int tls_recv(void *buf, int max, int timeout_ms) {                /* >0 bytes, 0 closed, <0 error/timeout */
    uint8_t *o = buf;
    if (!T.open) return -1;
    while (T.appp >= T.appn) {
        if (T.closed) return 0;
        uint8_t type;
        int n = read_record(&type, timeout_ms);
        if (n == -2) { T.closed = true; return 0; }              /* TCP FIN without close_notify */
        if (n < 0) return -1;
        if (type == 21) { T.closed = true; return 0; }
        if (T.t13 && type == 22) {                                    /* post-handshake: tickets are ignored, KeyUpdate is honoured */
            int o = 0;
            while (o + 4 <= n) {
                int ml = (T.rec[o + 1] << 16) | (T.rec[o + 2] << 8) | T.rec[o + 3];
                if (T.rec[o] == 4 && res_have && ml >= 13 && o + 4 + ml <= n) {          /* NewSessionTicket */
                    const uint8_t *q = T.rec + o + 4; int nl = q[8], tl;
                    tl = nl <= 32 && 9 + nl + 2 <= ml ? (q[9 + nl] << 8) | q[10 + nl] : 0;
                    uint32_t life = ((uint32_t)q[0] << 24) | (q[1] << 16) | (q[2] << 8) | q[3];
                    if (tl > 0 && tl <= (int)sizeof tc.ticket && 11 + nl + tl <= ml && life > 0 && kstrlen(cur_host) < sizeof tc.host) {
                        tc.age_add = ((uint32_t)q[4] << 24) | (q[5] << 16) | (q[6] << 8) | q[7];
                        tc.life = life > 604800 ? 604800 : life; tc.tl = tl; tc.h384 = T.h384; tc.t0 = ticks;
                        for (int i = 0; i < tl; i++) tc.ticket[i] = q[11 + nl + i];
                        expand_label(res_ms, "resumption", q + 9, nl, tc.psk, HL);
                        kstrcpy_n(tc.host, cur_host, sizeof tc.host); tc.valid = true;
                    }
                }
                if (T.rec[o] == 24 && ml == 1 && o + 5 <= n) {
                    expand_label(T.sap, "traffic upd", 0, 0, T.sap, HL);
                    set_keys(T.sap, false, T.siv13); T.sseq = 0;
                    if (T.rec[o + 4] == 1) {
                        uint8_t ku[5] = { 24, 0, 0, 1, 0 };
                        send_record(22, ku, 5);
                        expand_label(T.cap, "traffic upd", 0, 0, T.cap, HL);
                        set_keys(T.cap, true, T.civ13); T.cseq = 0;
                    }
                }
                o += 4 + ml;
            }
            continue;
        }
        if (type != 23) continue;
        for (int i = 0; i < n; i++) T.app[i] = T.rec[i];
        T.appn = n; T.appp = 0;
    }
    int k = T.appn - T.appp; if (k > max) k = max;
    for (int i = 0; i < k; i++) o[i] = T.app[T.appp + i];
    T.appp += k;
    return k;
}

void tls_close(void) {
    if (T.open && !T.closed) { uint8_t al[2] = { 1, 0 }; send_record(21, al, 2); }
    T.open = false;
}
