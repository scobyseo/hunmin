/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * hunmin_suggestion_ingest.h - opt-in engine-owned FE25 ingest handle and provider
 * bridge (docs/DESIGN-SUGGESTION-RECORD.md FE25-INGEST). Compiled into hunmin
 * and hunmin_static only when HUNMIN_SUGGESTION_RECORD=ON; the default build
 * exposes none of these symbols and hunmin.h is unchanged.
 */
#ifndef HUNMIN_SUGGESTION_INGEST_H
#define HUNMIN_SUGGESTION_INGEST_H

#include "hunmin.h"
#include "hunmin_suggestion_types.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct hunmin_suggestion_ingest_state hunmin_suggestion_ingest_state;

/* The one result-code table shared by the public ingest API, sink callbacks
 * and Kotlin SuggestionIngestResult. DROP is only returned by round/sink
 * round; other entry points only return OK, RETRY or DISABLED_NEWER. */
typedef enum hunmin_suggestion_ingest_result {
    HUNMIN_SUGGESTION_INGEST_OK = 0,
    HUNMIN_SUGGESTION_INGEST_DROP = 1,
    HUNMIN_SUGGESTION_INGEST_DISABLED_NEWER = 2,
    HUNMIN_SUGGESTION_INGEST_RETRY = -1
} hunmin_suggestion_ingest_result;

/* Borrowed key lease: valid only between acquire and release. */
typedef struct hunmin_suggestion_key_lease {
    const uint8_t *key;   /* borrowed 32 bytes, valid only until release */
    uint64_t generation;  /* >0; changes on bind/retire/rotate */
} hunmin_suggestion_key_lease;

typedef struct hunmin_suggestion_key_source {
    void *user;
    /* Acquire the owner's shared key guard and return a borrowed key pointer
     * plus generation. 0 ok; nonzero absent/disabled/retired/error. Never
     * called from a key-path callback. */
    int (*acquire)(void *user, hunmin_suggestion_key_lease *out);
    void (*release)(void *user, const hunmin_suggestion_key_lease *lease);
} hunmin_suggestion_key_source;

/* Runtime-only personal-state configuration (never persisted). Defaults:
 * automatic_rollback=0 (OFF), min_selected_rounds=20,
 * precision_limit_permille=900, undo_limit=0. */
typedef struct hunmin_suggestion_personal_config {
    int automatic_rollback;            /* 0 or 1 only */
    uint32_t min_selected_rounds;      /* 1..50 */
    uint32_t precision_limit_permille; /* 1..1000 */
    uint32_t undo_limit;               /* 0..50 */
} hunmin_suggestion_personal_config;

/* Production constructor: the engine copies only the callback struct; the
 * source object and its user live at least as long as the handle. A non-empty
 * model_version selects the fixed active base (normalized by
 * hunmin_suggestion_base_model_version); NULL/"" selects derive-on-first-round
 * mode. No key bytes are stored in the handle. */
HUNMIN_EXPORT hunmin_suggestion_ingest_state *
hunmin_suggestion_ingest_new_with_key_source(
    const char *private_dir, const char *model_version,
    const hunmin_suggestion_key_source *source);

/* Test/standalone convenience only: wraps a static single-thread key source
 * (generation 1, no lock). Production frontends and Android use
 * hunmin_suggestion_ingest_new_with_key_source. */
HUNMIN_EXPORT hunmin_suggestion_ingest_state *hunmin_suggestion_ingest_new(
    const char *private_dir, const char *model_version, const uint8_t key[32]);

/* Load the newest snapshot (off key path). Returns 0 ok/fresh, 2 newer schema
 * (left untouched, personalization disabled), -1 transient error/retired key. */
HUNMIN_EXPORT int hunmin_suggestion_ingest_load(hunmin_suggestion_ingest_state *st,
                                                uint64_t now_wall_ms);

/* Apply one settled round (one homogeneous round, all shown, 1..8 members in
 * rk/seq order). Records with seq <= consumed_seq are idempotent skips.
 * Returns 0 accepted/skipped, 1 permanent invalid/unsupported round (no state
 * or consumed_seq change), 2 newer schema, -1 transient/caller error. */
HUNMIN_EXPORT int hunmin_suggestion_ingest_round(
    hunmin_suggestion_ingest_state *st, const hunmin_suggestion_record *records,
    int count);
/* v2 round ingest (#482): validates v2 records, normalizes them into the
 * unchanged state-schema-1 slots and keeps calibration slots 44..63 reserved. */
HUNMIN_EXPORT int hunmin_suggestion_ingest_round_v2(
    hunmin_suggestion_ingest_state *st,
    const hunmin_suggestion_record_v2 *records, int count);

/* Decay to now_wall_ms and write the alternating snapshot atomically. Returns
 * 0 ok, 2 newer schema, -1 transient error. */
HUNMIN_EXPORT int hunmin_suggestion_ingest_commit(
    hunmin_suggestion_ingest_state *st, uint64_t now_wall_ms);
HUNMIN_EXPORT uint64_t hunmin_suggestion_ingest_consumed_seq(
    const hunmin_suggestion_ingest_state *st);

/* Detach every still-attached layer, zeroize the state, free the handle. */
HUNMIN_EXPORT void hunmin_suggestion_ingest_free(hunmin_suggestion_ingest_state *st);

/* Bind the engine-owned read-only provider (fe25-personal/1) to a layer using
 * the layer's active lexicon (loaded at attach if needed) and a transient key
 * lease. Precomputes word_id->hash/hash->word_id maps off the key path; a
 * later candidate-data reload requires detach/attach. Unbound/keyless/derive-
 * before-first-model attaches record the layer as pending and register the
 * layer detach hook without setting the provider (layer stays public-only). */
HUNMIN_EXPORT int hunmin_suggestion_ingest_attach_layer(
    hunmin_suggestion_ingest_state *st, hunmin_buffered_preedit *l);
HUNMIN_EXPORT void hunmin_suggestion_ingest_detach_layer(
    hunmin_suggestion_ingest_state *st, hunmin_buffered_preedit *l);

/* Cache the layout digest off the key path under one transient key lease (no
 * file I/O). live_key never hashes or touches key bytes. Returns 0 cached,
 * -1 invalid/retired key. */
HUNMIN_EXPORT int hunmin_suggestion_ingest_prepare_layout(
    hunmin_suggestion_ingest_state *st, const char *layout);

/* Queue one non-secure text-key press for the next commit; no key access, no
 * file I/O, no writer lock wait, bounded lock-free queue. Returns 0
 * accepted/ignored (including cache miss/inactive/full), -1 invalid args. */
HUNMIN_EXPORT int hunmin_suggestion_ingest_live_key(
    hunmin_suggestion_ingest_state *st, const char *layout, uint16_t key_code);

/* Flush pending live keys/dirty state without touching the ring. Derived mode
 * before the first model round is a no-op (queued keys stay intact). Returns
 * 0 committed/nothing, 2 newer schema, -1 transient error. */
HUNMIN_EXPORT int hunmin_suggestion_ingest_flush(
    hunmin_suggestion_ingest_state *st, uint64_t now_wall_ms);

/* Atomic dropped-event diagnostic count since handle bind/reset. */
HUNMIN_EXPORT uint64_t hunmin_suggestion_ingest_dropped_keys(
    const hunmin_suggestion_ingest_state *st);

/* Runtime-only config: validates automatic_rollback == 0 or 1 (rejects any
 * other value with -1 and leaves config unchanged), min_selected_rounds 1..50,
 * precision_limit_permille 1..1000, undo_limit 0..50. NULL args -> -1. */
HUNMIN_EXPORT int hunmin_suggestion_ingest_configure(
    hunmin_suggestion_ingest_state *st,
    const hunmin_suggestion_personal_config *cfg);
HUNMIN_EXPORT int hunmin_suggestion_ingest_get_config(
    const hunmin_suggestion_ingest_state *st,
    hunmin_suggestion_personal_config *out);

/* Manual rollback to the previous valid snapshot as a new monotonic version,
 * preserving consumed_seq; 0 ok, 2 newer schema, -1 no valid previous/error. */
HUNMIN_EXPORT int hunmin_suggestion_ingest_rollback(
    hunmin_suggestion_ingest_state *st, uint64_t now_wall_ms);

#ifdef __cplusplus
}
#endif

#endif /* HUNMIN_SUGGESTION_INGEST_H */
