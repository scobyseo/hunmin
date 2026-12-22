/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * hunmin_suggestion_types.h - the one candidate-suggestion record type shared by the
 * shared writer, the engine ingest API and the opt-in state (FE25 / #467).
 * Plain data only: no parser, lock or OS code. The default build compiles no
 * suggestion code and exports no symbol from this header.
 */
#ifndef HUNMIN_SUGGESTION_TYPES_H
#define HUNMIN_SUGGESTION_TYPES_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define HUNMIN_SUGGESTION_SCHEMA_VERSION 1
#define HUNMIN_SUGGESTION_SCHEMA_VERSION_V2 2
#define HUNMIN_SUGGESTION_MAX_LINE 1023
#define HUNMIN_SUGGESTION_FIELD_COUNT 42
#define HUNMIN_SUGGESTION_FIELD_COUNT_V2 48
#define HUNMIN_SUGGESTION_GM_BITS 0x0003u
#define HUNMIN_SUGGESTION_CONFIDENCE_FORMULA_V2 "relative-shown-softmax-v2"

/* Outcome codes for the writer API (they map to the `oc` words). */
enum {
    HUNMIN_SUGGESTION_OUTCOME_PENDING = 0,
    HUNMIN_SUGGESTION_OUTCOME_KEPT = 1,
    HUNMIN_SUGGESTION_OUTCOME_DISMISSED = 2,
    HUNMIN_SUGGESTION_OUTCOME_RETYPED = 3,
    HUNMIN_SUGGESTION_OUTCOME_BACKSPACE_UNDONE = 4,
    HUNMIN_SUGGESTION_OUTCOME_NOT_CHOSEN = 5,
    HUNMIN_SUGGESTION_OUTCOME_MODE_SWITCHED = 6,
    HUNMIN_SUGGESTION_OUTCOME_UNKNOWN = 7,
    HUNMIN_SUGGESTION_OUTCOME_NOT_SHOWN = 8
};

typedef struct hunmin_suggestion_record {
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
    uint64_t sid;
    uint8_t shown;
    char sh[33];
    char th[33];
    int has_ph;
    char ph[33];
    int has_fh;
    char fh[33];
    char oc[24];
} hunmin_suggestion_record;

/* Field order enum (SUGGESTION_BIT(name) maps a field to its present bit). */
enum {
    SUGGESTION_F_CRC = 0, SUGGESTION_F_V, SUGGESTION_F_KI, SUGGESTION_F_SEQ, SUGGESTION_F_S,
    SUGGESTION_F_WT, SUGGESTION_F_T, SUGGESTION_F_DT, SUGGESTION_F_SD, SUGGESTION_F_LAT,
    SUGGESTION_F_MV, SUGGESTION_F_SF, SUGGESTION_F_FE, SUGGESTION_F_LAY, SUGGESTION_F_LLAY,
    SUGGESTION_F_MODE, SUGGESTION_F_OK, SUGGESTION_F_CAUSE, SUGGESTION_F_EU, SUGGESTION_F_EI,
    SUGGESTION_F_EP, SUGGESTION_F_EW, SUGGESTION_F_ED, SUGGESTION_F_GM, SUGGESTION_F_FM,
    SUGGESTION_F_FQ, SUGGESTION_F_MR, SUGGESTION_F_CX, SUGGESTION_F_EC, SUGGESTION_F_KF,
    SUGGESTION_F_KR, SUGGESTION_F_KH, SUGGESTION_F_SC, SUGGESTION_F_RK, SUGGESTION_F_ON,
    SUGGESTION_F_SID, SUGGESTION_F_SHOWN, SUGGESTION_F_SH, SUGGESTION_F_TH, SUGGESTION_F_PH,
    SUGGESTION_F_FH, SUGGESTION_F_OC,
    /* v2 continuation (#482): field bits 42..47. */
    SUGGESTION_F_CL, SUGGESTION_F_CO, SUGGESTION_F_CK, SUGGESTION_F_CF,
    SUGGESTION_F_CV, SUGGESTION_F_MC
};

#define SUGGESTION_BIT(name) (1ull << SUGGESTION_F_##name)

/* FE25 v2 record (#482, DESIGN-AUTOSWITCH-CANDIDATES §6.1): the unchanged
 * v1 record plus the six appended fields cl/co/ck/cf/cv/mc. The v1 struct,
 * field count, schema version and v1 functions stay byte/source compatible. */
typedef struct hunmin_suggestion_record_v2 {
    hunmin_suggestion_record v1;
    char cl[16];
    uint8_t co;
    char ck[24];
    uint8_t cf;
    char cv[33];
    char mc[16];
} hunmin_suggestion_record_v2;

/* Engine sink for the FE25 ingest transaction (FE25-INGEST-SINK). All
 * callbacks use the shared result enum in hunmin_suggestion_ingest.h:
 * 0 accept/commit, 1 drop this round permanently (only ingest_round), -1
 * transient abort (ring untouched, retry), 2 newer schema (abort, disable).
 * Optional callbacks appended to the aggregate: existing initializers zero
 * them, and custom/test sinks with NULL begin/finish/flush keep per-round
 * durable callback behaviour. */
typedef struct hunmin_suggestion_engine_sink {
    void *user;
    int (*ingest_round)(void *user, const hunmin_suggestion_record *records,
                        int count);
    int (*begin_ingest)(void *user);   /* start one ring transaction */
    int (*finish_ingest)(void *user);  /* commit accepted rounds + live keys once */
    int (*flush_state)(void *user);    /* flush live keys/dirty state when no rounds */
} hunmin_suggestion_engine_sink;

/* FE25 v2 engine sink interface (#482): an appended sibling, never a resize
 * of the v1 struct. v1 sink/producers keep using hunmin_suggestion_engine_sink
 * and ingest_round (v1 only). New v2 producers pass both v2 rounds
 * (ingest_round_v2) and, for old pending v1 rounds in a mixed ring, v1 rounds
 * (optional ingest_round). */
typedef struct hunmin_suggestion_engine_sink_v2 {
    void *user;
    int (*ingest_round)(void *user, const hunmin_suggestion_record *records,
                        int count);
    int (*ingest_round_v2)(void *user,
                           const hunmin_suggestion_record_v2 *records,
                           int count);
    int (*begin_ingest)(void *user);
    int (*finish_ingest)(void *user);
    int (*flush_state)(void *user);
} hunmin_suggestion_engine_sink_v2;

#ifdef __cplusplus
}
#endif

#endif /* HUNMIN_SUGGESTION_TYPES_H */
