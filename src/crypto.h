#pragma once
#include <stdint.h>
#include <stddef.h>

typedef struct { uint32_t h[8]; uint64_t len; uint8_t buf[64]; size_t n; } sha256_t;
void sha256_init(sha256_t *c);
void sha256_update(sha256_t *c, const void *d, size_t n);
void sha256_final(sha256_t *c, uint8_t out[32]);
void hmac_sha256(const uint8_t *key, size_t kl, const uint8_t *msg, size_t ml, uint8_t out[32]);
void tls12_prf(const uint8_t *secret, size_t sl, const char *label, const uint8_t *seed, size_t seedl, uint8_t *out, size_t outl);

typedef struct { uint8_t rk[240]; uint8_t h[16]; int nr; } aesgcm_t;
void aesgcm_init(aesgcm_t *g, const uint8_t key[16]);
void aesgcm_init256(aesgcm_t *g, const uint8_t key[32]);
void sha384(const uint8_t *msg, size_t n, uint8_t out[48]);
void hmac_sha384(const uint8_t *key, size_t kl, const uint8_t *msg, size_t ml, uint8_t out[48]);   /* ml <= 512 */
void tls12_prf384(const uint8_t *secret, size_t sl, const char *label, const uint8_t *seed, size_t seedl, uint8_t *out, size_t outl);
void aesgcm_seal(const aesgcm_t *g, const uint8_t iv[12], const uint8_t *aad, size_t al, const uint8_t *in, size_t n, uint8_t *out, uint8_t tag[16]);
int  aesgcm_open(const aesgcm_t *g, const uint8_t iv[12], const uint8_t *aad, size_t al, const uint8_t *in, size_t n, uint8_t *out, const uint8_t tag[16]);

void x25519(uint8_t out[32], const uint8_t scalar[32], const uint8_t point[32]);

/* ChaCha20-Poly1305 AEAD (RFC 8439): 32-byte key, 12-byte nonce, 16-byte tag. */
void chapoly_seal(const uint8_t key[32], const uint8_t iv[12], const uint8_t *aad, size_t al, const uint8_t *in, size_t n, uint8_t *out, uint8_t tag[16]);
int  chapoly_open(const uint8_t key[32], const uint8_t iv[12], const uint8_t *aad, size_t al, const uint8_t *in, size_t n, uint8_t *out, const uint8_t tag[16]);
