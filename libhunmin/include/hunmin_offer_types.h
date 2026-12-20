/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * hunmin_offer_types.h - the one candidate-offer record type shared by the
 * shared writer, the engine ingest API and the opt-in state (FE25 / #467).
 * Plain data only: no parser, lock or OS code. The default build compiles no
 * offer code and exports no symbol from this header.
 */
#ifndef HUNMIN_OFFER_TYPES_H
#define HUNMIN_OFFER_TYPES_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define HUNMIN_OFFER_SCHEMA_VERSION 1
#define HUNMIN_OFFER_MAX_LINE 1023
#define HUNMIN_OFFER_FIELD_COUNT 42
#define HUNMIN_OFFER_GM_BITS 0x0003u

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

/* Field order enum (OFFER_BIT(name) maps a field to its present bit). */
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

/* Engine sink called once per settled round (all members final, not-shown
 * filtered out). It must durably commit its state before returning 0; return
 * nonzero to reject, in which case the ring is left untouched and the rounds
 * replay on the next ingest. */
typedef struct hunmin_offer_engine_sink {
    void *user;
    int (*ingest_round)(void *user, const hunmin_offer_record *records,
                        int count);
} hunmin_offer_engine_sink;

#ifdef __cplusplus
}
#endif

#endif /* HUNMIN_OFFER_TYPES_H */
