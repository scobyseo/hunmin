/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * suggestion_crypto.h - SHA-256/HMAC-SHA-256/CRC-32 primitives shared by the
 * suggestion-record writer and the engine-owned personal state (issue #428).
 *
 * These functions are internal (no hunmin_* ABI symbols). The source is
 * compiled into libhunmin (the state owner) and into the shared C writer's
 * test targets so there is one implementation of the bytes.
 */
#ifndef HUNMIN_SUGGESTION_CRYPTO_H
#define HUNMIN_SUGGESTION_CRYPTO_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

uint32_t suggestion_crc32(const void *data, size_t len);
void suggestion_sha256(const void *data, size_t len, uint8_t out[32]);
void suggestion_hmac_sha256(const uint8_t *key, size_t key_len, const void *msg,
                       size_t msg_len, uint8_t out[32]);
/* RFC 4231 HMAC-SHA-256 truncated to 16 bytes; `msg` is the full message
 * (label || 0x00 || payload is assembled by the caller or by the domain helper). */
void suggestion_hmac16_raw(const uint8_t *key, size_t key_len, const void *msg,
                      size_t msg_len, uint8_t out[16]);
/* HMAC over label || 0x00 || payload. */
void suggestion_hmac16(const uint8_t key[32], const char *label, const void *payload,
                  size_t payload_len, uint8_t out[16]);
void suggestion_hex_lower(const uint8_t *bytes, size_t n, char *out);
int suggestion_ct_equal(const void *a, const void *b, size_t n);
void suggestion_secure_zero(void *p, size_t n);

#ifdef __cplusplus
}
#endif

#endif /* HUNMIN_SUGGESTION_CRYPTO_H */
