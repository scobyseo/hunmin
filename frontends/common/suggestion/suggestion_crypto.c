/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * suggestion_crypto.c - small, dependency-free SHA-256 / HMAC-SHA-256 / CRC-32.
 * Written for hunmin (no upstream code copied); FIPS 180-4 SHA-256 and
 * RFC 4231 HMAC are implemented from the published definitions.
 */
#include "suggestion_crypto.h"

#include <stdlib.h>
#include <string.h>

/* --- CRC-32/IEEE (zlib polynomial 0xEDB88320, init/xorout all ones) ------ */
uint32_t suggestion_crc32(const void *data, size_t len) {
    const uint8_t *p = (const uint8_t *)data;
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < len; i++) {
        crc ^= p[i];
        for (int b = 0; b < 8; b++)
            crc = (crc >> 1) ^ (0xEDB88320u & (uint32_t)-(int32_t)(crc & 1u));
    }
    return crc ^ 0xFFFFFFFFu;
}

/* --- SHA-256 ------------------------------------------------------------- */
static uint32_t rotr(uint32_t x, unsigned n) { return (x >> n) | (x << (32 - n)); }

static const uint32_t K[64] = {
    0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u,
    0x923f82a4u, 0xab1c5ed5u, 0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u,
    0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u, 0xe49b69c1u, 0xefbe4786u,
    0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
    0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u,
    0x06ca6351u, 0x14292967u, 0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u,
    0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u, 0xa2bfe8a1u, 0xa81a664bu,
    0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
    0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au,
    0x5b9cca4fu, 0x682e6ff3u, 0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u,
    0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u,
};

typedef struct {
    uint32_t s[8];
    uint64_t total;
    uint8_t block[64];
    size_t used;
} sha256_ctx;

static void sha256_transform(uint32_t s[8], const uint8_t block[64]) {
    uint32_t w[64];
    for (int i = 0; i < 16; i++)
        w[i] = ((uint32_t)block[i * 4] << 24) | ((uint32_t)block[i * 4 + 1] << 16) |
               ((uint32_t)block[i * 4 + 2] << 8) | block[i * 4 + 3];
    for (int i = 16; i < 64; i++) {
        uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a = s[0], b = s[1], c = s[2], d = s[3], e = s[4], f = s[5], g = s[6], h = s[7];
    for (int i = 0; i < 64; i++) {
        uint32_t S1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
        uint32_t ch = (e & f) ^ (~e & g);
        uint32_t t1 = h + S1 + ch + K[i] + w[i];
        uint32_t S0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
        uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        uint32_t t2 = S0 + maj;
        h = g; g = f; f = e; e = d + t1;
        d = c; c = b; b = a; a = t1 + t2;
    }
    s[0] += a; s[1] += b; s[2] += c; s[3] += d;
    s[4] += e; s[5] += f; s[6] += g; s[7] += h;
}

static void sha256_init(sha256_ctx *c) {
    c->s[0] = 0x6a09e667u; c->s[1] = 0xbb67ae85u;
    c->s[2] = 0x3c6ef372u; c->s[3] = 0xa54ff53au;
    c->s[4] = 0x510e527fu; c->s[5] = 0x9b05688cu;
    c->s[6] = 0x1f83d9abu; c->s[7] = 0x5be0cd19u;
    c->total = 0;
    c->used = 0;
}

static void sha256_update(sha256_ctx *c, const void *data, size_t len) {
    const uint8_t *p = (const uint8_t *)data;
    c->total += len;
    while (len) {
        size_t take = sizeof c->block - c->used;
        if (take > len) take = len;
        memcpy(c->block + c->used, p, take);
        c->used += take;
        p += take;
        len -= take;
        if (c->used == sizeof c->block) {
            sha256_transform(c->s, c->block);
            c->used = 0;
        }
    }
}

static void sha256_final(sha256_ctx *c, uint8_t out[32]) {
    uint64_t bits = c->total * 8u;
    uint8_t pad[72];
    size_t padlen = (c->used < 56) ? (56 - c->used) : (120 - c->used);
    memset(pad, 0, sizeof pad);
    pad[0] = 0x80;
    for (int i = 0; i < 8; i++)
        pad[padlen + i] = (uint8_t)(bits >> ((7 - i) * 8));
    sha256_update(c, pad, padlen + 8);
    for (int i = 0; i < 8; i++) {
        out[i * 4] = (uint8_t)(c->s[i] >> 24);
        out[i * 4 + 1] = (uint8_t)(c->s[i] >> 16);
        out[i * 4 + 2] = (uint8_t)(c->s[i] >> 8);
        out[i * 4 + 3] = (uint8_t)c->s[i];
    }
}

void suggestion_sha256(const void *data, size_t len, uint8_t out[32]) {
    sha256_ctx c;
    sha256_init(&c);
    sha256_update(&c, data, len);
    sha256_final(&c, out);
}

void suggestion_hmac_sha256(const uint8_t *key, size_t key_len, const void *msg,
                       size_t msg_len, uint8_t out[32]) {
    uint8_t k[64];
    uint8_t pad[64];
    memset(k, 0, sizeof k);
    if (key_len > 64) {
        suggestion_sha256(key, key_len, k);
    } else if (key_len) {
        memcpy(k, key, key_len);
    }
    sha256_ctx inner, outer;
    uint8_t ih[32];
    sha256_init(&inner);
    for (int i = 0; i < 64; i++) pad[i] = (uint8_t)(k[i] ^ 0x36);
    sha256_update(&inner, pad, 64);
    sha256_update(&inner, msg, msg_len);
    sha256_final(&inner, ih);
    sha256_init(&outer);
    for (int i = 0; i < 64; i++) pad[i] = (uint8_t)(k[i] ^ 0x5c);
    sha256_update(&outer, pad, 64);
    sha256_update(&outer, ih, 32);
    sha256_final(&outer, out);
    suggestion_secure_zero(k, sizeof k);
    suggestion_secure_zero(pad, sizeof pad);
}

void suggestion_hmac16_raw(const uint8_t *key, size_t key_len, const void *msg,
                      size_t msg_len, uint8_t out[16]) {
    uint8_t full[32];
    suggestion_hmac_sha256(key, key_len, msg, msg_len, full);
    memcpy(out, full, 16);
    suggestion_secure_zero(full, sizeof full);
}

void suggestion_hmac16(const uint8_t key[32], const char *label, const void *payload,
                  size_t payload_len, uint8_t out[16]) {
    /* HMAC over label || 0x00 || payload without concatenating the payload
     * into a bounded buffer: build the inner digest in two updates.  The
     * public suggestion_hmac_sha256 takes one message; for the bounded schema uses
     * we copy into a stack buffer, and for larger payloads we allocate. */
    size_t llen = label ? strlen(label) : 0;
    size_t total = llen + 1 + payload_len;
    uint8_t small[512];
    uint8_t *buf = small;
    uint8_t *heap = NULL;
    if (total > sizeof small) {
        heap = (uint8_t *)malloc(total);
        if (!heap) {
            memset(out, 0, 16);
            return;
        }
        buf = heap;
    }
    memcpy(buf, label, llen);
    buf[llen] = 0;
    if (payload_len) memcpy(buf + llen + 1, payload, payload_len);
    suggestion_hmac16_raw(key, 32, buf, total, out);
    suggestion_secure_zero(buf, total);
    if (heap) {
        suggestion_secure_zero(heap, total);
        free(heap);
    }
}

void suggestion_hex_lower(const uint8_t *bytes, size_t n, char *out) {
    static const char h[] = "0123456789abcdef";
    for (size_t i = 0; i < n; i++) {
        out[i * 2] = h[bytes[i] >> 4];
        out[i * 2 + 1] = h[bytes[i] & 15];
    }
    out[n * 2] = '\0';
}

int suggestion_ct_equal(const void *a, const void *b, size_t n) {
    const volatile uint8_t *x = (const volatile uint8_t *)a;
    const volatile uint8_t *y = (const volatile uint8_t *)b;
    uint8_t d = 0;
    for (size_t i = 0; i < n; i++) d |= (uint8_t)(x[i] ^ y[i]);
    return d == 0;
}

void suggestion_secure_zero(void *p, size_t n) {
    volatile uint8_t *v = (volatile uint8_t *)p;
    while (n--) *v++ = 0;
}
