#pragma once
#include <stdint.h>
#include <stdbool.h>

typedef struct {
    int type;                                   /* 0 none, 1 RSA, 2 EC P-256, 3 EC P-384 */
    uint8_t n[512]; int nlen;
    uint8_t e[8];   int elen;
    uint8_t pt[97];                             /* uncompressed EC point */
} pubkey_t;

/* Validate a TLS Certificate handshake body (3-byte list length + certs) for `host`. NULL on success, else a reason. */
const char *pki_verify_chain(const char *host, const uint8_t *body, int blen, pubkey_t *leaf);
/* Check a TLS 1.2 SignatureAndHashAlgorithm signature (0x0401 rsa-sha256, 0x0501/0x0601 rsa-sha384/512, 0x0403 ecdsa-p256-sha256). */
bool pki_verify_sig(const pubkey_t *k, int tls_sigalg, const uint8_t *msg, int mlen, const uint8_t *sig, int siglen);
/* P-256 ECDH (TLS key exchange): pub = priv*G; with `peer` (65-byte uncompressed point) also shared = x(priv*peer). false = bad key / point. */
bool p256_ecdh(const uint8_t priv[32], const uint8_t *peer, uint8_t pub[65], uint8_t shared[32]);
