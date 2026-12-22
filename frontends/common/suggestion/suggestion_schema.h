/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * suggestion_schema.h - the shared candidate suggestion record schema (FE25 / #428).
 *
 * Canonical bytes, CRC-32 and keyed hashes. One implementation serves TSF,
 * fcitx5, IBus (and the tests that pin the Kotlin writer to the same fixture).
 * Compiled only under HUNMIN_SUGGESTION_RECORD in shipped frontends; the test
 * targets compile it unconditionally. v1 functions stay v1-only; v2 (#482)
 * adds the appended fields and version-aware helpers.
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
int suggestion_validate_record_v2(const hunmin_suggestion_record_v2 *r);

/* Render the canonical line (CRC computed) into out; returns 0 or -1. */
int suggestion_render_record(const hunmin_suggestion_record *r, char *out, size_t cap);
int suggestion_render_record_v2(const hunmin_suggestion_record_v2 *r, char *out,
                                size_t cap);
/* Version-aware render/parse: v1 records stay v1 bytes; v2 records use 48
 * fields appended after `oc`. `parse_record_any` accepts both versions and
 * stores a v1 record in the unchanged prefix of the v2 struct. */
int suggestion_render_record_any(const hunmin_suggestion_record_v2 *r, char *out,
                                 size_t cap);
int suggestion_parse_record_any(const char *line, size_t len,
                                hunmin_suggestion_record_v2 *out);

/* Closed confidence-formula allowlist (initial v2: relative-shown-softmax-v2).
 * No other/free-form id is accepted; unknown/future ids fail closed. */
int suggestion_confidence_formula_known(const char *cv);

/* Map engine guard bits (HUNMIN_CANDIDATE_GUARD_* 1/2/4) to the record `gm`
 * mask 0x0001/0x0002; raw engine bits are never copied. */
unsigned suggestion_map_guard_bits(unsigned entry_guard, unsigned list_guard);

/* Parse and validate one canonical line (trailing ASCII spaces stripped).
 * v1 parser accepts v1 only (old readers reject v2 fail-closed); v2 parser
 * accepts v2 only; any parser accepts both. Returns 0 success, -1 rejection. */
int suggestion_parse_record(const char *line, size_t len, hunmin_suggestion_record *out);
int suggestion_parse_record_v2(const char *line, size_t len,
                               hunmin_suggestion_record_v2 *out);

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
extern const char *const SUGGESTION_FIELD_ORDER_V2[];

#ifdef __cplusplus
}
#endif

#endif /* HUNMIN_SUGGESTION_SCHEMA_H */
