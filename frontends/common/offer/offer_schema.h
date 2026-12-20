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

#ifdef __cplusplus
extern "C" {
#endif

#define HUNMIN_OFFER_SCHEMA_VERSION 1
#define HUNMIN_OFFER_MAX_LINE 1023
#define HUNMIN_OFFER_FIELD_COUNT 42

/* Outcome codes for the writer API (they map to the `oc` words). */
enum {
    HUNMIN_OFFER_OUTCOME_PENDING = 0,
    HUNMIN_OFFER_OUTCOME_KEPT = 1,
    HUNMIN_OFFER_OUTCOME_DISMISSED = 2,
    HUNMIN_OFFER_OUTCOME_RETYPED = 3,
    HUNMIN_OFFER_OUTCOME_BACKSPACE_UNDONE = 4,
    HUNMIN_OFFER_OUTCOME_NOT_CHOSEN = 5,
    HUNMIN_OFFER_OUTCOME_MODE_SWITCHED = 6,
    HUNMIN_OFFER_OUTCOME_UNKNOWN = 7,
    HUNMIN_OFFER_OUTCOME_NOT_SHOWN = 8
};

typedef struct hunmin_offer_record {
    uint64_t present; /* bit i: FIELD_ORDER[i] present */
    char crc[9];
    uint16_t v;
    char ki[17];
    uint64_t seq;
    char s[21];
    uint64_t wt, t, dt;
    int has_sd;
    uint64_t sd;
    uint64_t lat;
    char mv[49];
    char sf[16];
    char fe[16];
    char lay[32];
    int has_llay;
    char llay[32];
    char mode[16];
    char ok[16];
    char cause[32];
    char eu[16];
    uint16_t ei;
    char ep[16];
    uint16_t ew, ed;
    uint16_t gm, fm;
    int32_t fq;
    uint32_t mr;
    int32_t cx;
    uint32_t ec;
    int32_t kf;
    uint32_t kr;
    int has_kh;
    char kh[33];
    int32_t sc;
    uint8_t rk, on;
    uint64_t oid;
    uint8_t shown;
    char oh[33];
    char th[33];
    int has_ph;
    char ph[33];
    int has_fh;
    char fh[33];
    char oc[24];
} hunmin_offer_record;

/* Validate every domain, optional-presence and consistency rule (§1). */
int offer_validate_record(const hunmin_offer_record *r);

/* Render the canonical line (CRC computed) into out; returns 0 or -1. */
int offer_render_record(const hunmin_offer_record *r, char *out, size_t cap);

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

enum {
    OFFER_F_CRC = 0, OFFER_F_V, OFFER_F_KI, OFFER_F_SEQ, OFFER_F_S,
    OFFER_F_WT, OFFER_F_T, OFFER_F_DT, OFFER_F_SD, OFFER_F_LAT,
    OFFER_F_MV, OFFER_F_SF, OFFER_F_FE, OFFER_F_LAY, OFFER_F_LLAY,
    OFFER_F_MODE, OFFER_F_OK, OFFER_F_CAUSE, OFFER_F_EU, OFFER_F_EI,
    OFFER_F_EP, OFFER_F_EW, OFFER_F_ED, OFFER_F_GM, OFFER_F_FM,
    OFFER_F_FQ, OFFER_F_MR, OFFER_F_CX, OFFER_F_EC, OFFER_F_KF,
    OFFER_F_KR, OFFER_F_KH, OFFER_F_SC, OFFER_F_RK, OFFER_F_ON,
    OFFER_F_OID, OFFER_F_SHOWN, OFFER_F_OH, OFFER_F_TH, OFFER_F_PH,
    OFFER_F_FH, OFFER_F_OC
};

#define OFFER_BIT(name) (1ull << OFFER_F_##name)

#ifdef __cplusplus
}
#endif

#endif /* HUNMIN_OFFER_SCHEMA_H */
