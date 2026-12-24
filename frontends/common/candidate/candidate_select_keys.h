/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * candidate_select_keys.h - the shared canonical candidate selection-key
 * representation and list codec (docs/DESIGN-CANDIDATE-MODEL.md §2.7,
 * issue #308). FE11 placement: the key normalization, canonical list codec
 * and frontend configuration parsing/persistence helpers live in
 * frontends/common, not in individual adapters.
 */
#ifndef HUNMIN_CANDIDATE_SELECT_KEYS_H
#define HUNMIN_CANDIDATE_SELECT_KEYS_H

#include <stddef.h>
#include <stdint.h>

#include <hunmin.h>

#ifdef __cplusplus
extern "C" {
#endif

#define HUNMIN_CANDIDATE_SELECT_SLOTS 8
#define HUNMIN_CANDIDATE_SELECT_KEYS_MAX 103 /* ASCII chars, excluding NUL */
#define HUNMIN_CANDIDATE_SELECT_KEYS_CAP 104 /* bytes including NUL */
#define HUNMIN_CANDIDATE_SELECT_NAMED_BASE 0x100
#define HUNMIN_CANDIDATE_SELECT_KEYS_DEFAULT "F1,F2,,,,,,"

typedef struct hunmin_candidate_select_keys {
    int key[HUNMIN_CANDIDATE_SELECT_SLOTS];   /* 0, printable US base code,
                                               * or 0x100 + hunmin_key_id */
    int shift[HUNMIN_CANDIDATE_SELECT_SLOTS]; /* 0 or 1 */
} hunmin_candidate_select_keys;

/* 1 when `base` is a canonical unshifted US printable keycap: lowercase
 * a-z, digits 0-9, US punctuation (` - = [ ] \ ; ' , . /) or Space. */
int hunmin_candidate_select_is_printable_base(uint32_t base);

/* Normalize one platform printable key value and its shift state into the
 * single canonical (base, shift) pair: uppercase A-Z -> lowercase+shift,
 * shifted US punctuation -> unshifted base+shift, canonical printable
 * unshifted keys keep their base with the given shift. Returns 1 when the
 * pair is canonical printable, 0 otherwise (outputs untouched). */
int hunmin_candidate_select_normalize_key(uint32_t sym, uint32_t shift,
                                          uint32_t *base_out,
                                          uint32_t *shift_out);

/* Binding code for a named function key F1..F12: 0x100 + id; 0 otherwise. */
int hunmin_candidate_select_named_code(hunmin_key_id id);

/* Parse/validate the canonical eight-slot list string (max 103 chars, seven
 * commas). Returns 1 valid, 0 invalid. `out` may be NULL for validation. */
int hunmin_candidate_select_keys_parse(const char *text,
                                       hunmin_candidate_select_keys *out);
int hunmin_candidate_select_keys_valid(const char *text);

/* Format a parsed list to its canonical ASCII spelling. Returns 1 on success
 * (cap includes the NUL), 0 on failure/invalid keys/too-small cap. */
int hunmin_candidate_select_keys_format(const hunmin_candidate_select_keys *keys,
                                        char *out, size_t cap);

/* Parse `text`; on NULL/empty/invalid fill the documented default
 * F1,F2,,,,,,. Returns 1 when `text` was valid, 0 when the default was used. */
int hunmin_candidate_select_keys_parse_or_default(
    const char *text, hunmin_candidate_select_keys *out);

/* Apply the canonical list (or default on NULL/empty/invalid) to a layer's
 * candidate_select_key_0..7 / candidate_select_shift_0..7 options. Returns 1
 * when `text` was valid and applied, 0 when default was applied or layer is
 * NULL. */
int hunmin_candidate_select_keys_apply(hunmin_buffered_preedit *layer,
                                       const char *text);

#ifdef __cplusplus
}
#endif

#endif /* HUNMIN_CANDIDATE_SELECT_KEYS_H */
