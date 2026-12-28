// evp.h: the few OpenSSL calls that object.c makes, so the browser build needs no OpenSSL. SHA-1 only.
#ifndef CRAFT_WEB_EVP_H
#define CRAFT_WEB_EVP_H
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    uint32_t h[5];
    uint64_t n;
    uint8_t b[64];
} EVP_MD_CTX;

static inline EVP_MD_CTX *EVP_MD_CTX_new(void) { return malloc(sizeof(EVP_MD_CTX)); }

static inline const void *EVP_sha1(void) { return NULL; }

static inline int EVP_DigestInit_ex(EVP_MD_CTX *c, const void *kind, void *engine) {
    (void)kind;
    (void)engine;
    *c = (EVP_MD_CTX){.h = {0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476, 0xC3D2E1F0}};
    return 1;
}

static inline uint32_t sha1_rol(uint32_t x, int k) { return x << k | x >> (32 - k); }

static inline void sha1_block(EVP_MD_CTX *c, const uint8_t *p) {
    uint32_t w[80], a = c->h[0], b = c->h[1], d = c->h[2], e = c->h[3], f = c->h[4];
    for (int i = 0; i < 16; i++)
        w[i] = (uint32_t)p[4 * i] << 24 | (uint32_t)p[4 * i + 1] << 16 | (uint32_t)p[4 * i + 2] << 8 | p[4 * i + 3];
    for (int i = 16; i < 80; i++) w[i] = sha1_rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
    for (int i = 0; i < 80; i++) {
        uint32_t g = i < 20 ? ((b & d) | (~b & e)) + 0x5A827999
                     : i < 40 ? (b ^ d ^ e) + 0x6ED9EBA1
                     : i < 60 ? ((b & d) | (b & e) | (d & e)) + 0x8F1BBCDC
                              : (b ^ d ^ e) + 0xCA62C1D6;
        uint32_t t = sha1_rol(a, 5) + g + f + w[i];
        f = e;
        e = d;
        d = sha1_rol(b, 30);
        b = a;
        a = t;
    }
    c->h[0] += a;
    c->h[1] += b;
    c->h[2] += d;
    c->h[3] += e;
    c->h[4] += f;
}

static inline int EVP_DigestUpdate(EVP_MD_CTX *c, const void *v, size_t n) {
    const uint8_t *p = v;
    while (n) {
        size_t at = c->n % 64, k = 64 - at < n ? 64 - at : n;
        memcpy(c->b + at, p, k);
        c->n += k;
        p += k;
        n -= k;
        if (at + k == 64) sha1_block(c, c->b);
    }
    return 1;
}

static inline int EVP_DigestFinal_ex(EVP_MD_CTX *c, uint8_t *out, unsigned *len) {
    uint64_t bits = c->n * 8;
    uint8_t end[72] = {0x80}, size[8];
    (void)len;
    for (int i = 0; i < 8; i++) size[i] = (uint8_t)(bits >> (56 - 8 * i));
    EVP_DigestUpdate(c, end, (c->n % 64 < 56 ? 56 : 120) - c->n % 64);
    EVP_DigestUpdate(c, size, 8);
    for (int i = 0; i < 20; i++) out[i] = (uint8_t)(c->h[i / 4] >> (24 - 8 * (i % 4)));
    return 1;
}
#endif
