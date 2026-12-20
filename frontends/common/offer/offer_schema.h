/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * offer_schema.h - the shared candidate offer record schema (FE25 / #428).
 *
 * Canonical bytes, CRC-32 and keyed hashes. One implementation serves TSF,
 * fcitx5, IBus (and the tests that pin the Kotlin writer to the same fixture).
 * Compiled only under HUNMIN_OFFER_RECORD in shipped frontends; the test
 * targets compile it unconditionally.
 */
#ifndef HUNMIN_OFFER_SCHEMA_H
#define HUNMIN_OFFER_SCHEMA_H

#include <stddef.h>
#include <stdint.h>

#include "offer_crypto.h"

#include "hunmin_offer_types.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Validate every domain, optional-presence and consistency rule (§1). */
int offer_validate_record(const hunmin_offer_record *r);

/* Render the canonical line (CRC computed) into out; returns 0 or -1. */
int offer_render_record(const hunmin_offer_record *r, char *out, size_t cap);

/* Map engine guard bits (HUNMIN_CANDIDATE_GUARD_* 1/2/4) to the record `gm`
 * mask 0x0001/0x0002; raw engine bits are never copied. */
unsigned offer_map_guard_bits(unsigned entry_guard, unsigned list_guard);

/* Parse and validate one canonical line (trailing ASCII spaces stripped).
 * Returns 0 on success, -1 on any rejection. */
int offer_parse_record(const char *line, size_t len, hunmin_offer_record *out);

/* Hashing helpers (label || 0x00 || payload, first 16 bytes hex). */
void offer_hash_word(const uint8_t key[32], const char *word_utf8,
                     char out[33]);
void offer_hash_prefix(const uint8_t key[32], const char *word_utf8,
                       char out[33]);
void offer_hash_key(const uint8_t key[32], const char *layout, uint16_t code,
                    char out[33]);
void offer_hash_layout(const uint8_t key[32], const char *layout,
                       uint8_t out8[8]);
void offer_hash_model(const uint8_t key[32], const char *model,
                      uint8_t out8[8]);
void offer_key_id(const uint8_t key[32], uint8_t out8[8]);
void offer_key_id_hex(const uint8_t key[32], char out[17]);

/* Field names in canonical order (defined in offer_schema.c; parsed by
 * tools/offer_schema.py). */
extern const char *const OFFER_FIELD_ORDER[];

#ifdef __cplusplus
}
#endif

#endif /* HUNMIN_OFFER_SCHEMA_H */
