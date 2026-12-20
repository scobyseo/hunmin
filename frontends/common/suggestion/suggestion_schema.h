/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * suggestion_schema.h - the shared candidate suggestion record schema (FE25 / #428).
 *
 * Canonical bytes, CRC-32 and keyed hashes. One implementation serves TSF,
 * fcitx5, IBus (and the tests that pin the Kotlin writer to the same fixture).
 * Compiled only under HUNMIN_SUGGESTION_RECORD in shipped frontends; the test
 * targets compile it unconditionally.
 */
#ifndef HUNMIN_SUGGESTION_SCHEMA_H
#define HUNMIN_SUGGESTION_SCHEMA_H

#include <stddef.h>
#include <stdint.h>

#include "suggestion_crypto.h"

#include "hunmin_suggestion_types.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Validate every domain, optional-presence and consistency rule (§1). */
int suggestion_validate_record(const hunmin_suggestion_record *r);

/* Render the canonical line (CRC computed) into out; returns 0 or -1. */
int suggestion_render_record(const hunmin_suggestion_record *r, char *out, size_t cap);

/* Map engine guard bits (HUNMIN_CANDIDATE_GUARD_* 1/2/4) to the record `gm`
 * mask 0x0001/0x0002; raw engine bits are never copied. */
unsigned suggestion_map_guard_bits(unsigned entry_guard, unsigned list_guard);

/* Parse and validate one canonical line (trailing ASCII spaces stripped).
 * Returns 0 on success, -1 on any rejection. */
int suggestion_parse_record(const char *line, size_t len, hunmin_suggestion_record *out);

/* Hashing helpers (label || 0x00 || payload, first 16 bytes hex). */
void suggestion_hash_word(const uint8_t key[32], const char *word_utf8,
                     char out[33]);
void suggestion_hash_prefix(const uint8_t key[32], const char *word_utf8,
                       char out[33]);
void suggestion_hash_key(const uint8_t key[32], const char *layout, uint16_t code,
                    char out[33]);
void suggestion_hash_layout(const uint8_t key[32], const char *layout,
                       uint8_t out8[8]);
void suggestion_hash_model(const uint8_t key[32], const char *model,
                      uint8_t out8[8]);
void suggestion_key_id(const uint8_t key[32], uint8_t out8[8]);
void suggestion_key_id_hex(const uint8_t key[32], char out[17]);

/* Field names in canonical order (defined in suggestion_schema.c; parsed by
 * tools/suggestion_schema.py). */
extern const char *const SUGGESTION_FIELD_ORDER[];

#ifdef __cplusplus
}
#endif

#endif /* HUNMIN_SUGGESTION_SCHEMA_H */
