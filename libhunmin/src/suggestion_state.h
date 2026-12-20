/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * suggestion_state.h - engine-owned personal state (FE25 / #428, design §5).
 *
 * libhunmin is the single owner of the state tables, ingest update rules,
 * decay/eviction, rollback and snapshot I/O. Frontends only encode records and
 * hand observed outcomes to the engine; Kotlin holds no state logic. The
 * on-disk layout is fixed at 265,616 bytes per alternating snapshot.
 */
#ifndef HUNMIN_SUGGESTION_STATE_H
#define HUNMIN_SUGGESTION_STATE_H

#include <stdint.h>

#include "hunmin_suggestion_types.h"

#ifdef __cplusplus
extern "C" {
#endif

#define SUGGESTION_STATE_MAGIC "HUNST001"
#define SUGGESTION_STATE_SCHEMA 1
#define SUGGESTION_STATE_HEADER_BYTES 256
#define SUGGESTION_STATE_FILE_BYTES 265616
#define SUGGESTION_STATE_WORDS 4096
#define SUGGESTION_STATE_PREFIXES 4096
#define SUGGESTION_STATE_MRU 512
#define SUGGESTION_STATE_KEYS 256
#define SUGGESTION_STATE_CALIBRATION 64
#define SUGGESTION_STATE_WINDOW 50
#define SUGGESTION_STATE_WINDOW_BYTES 8
#define SUGGESTION_STATE_Q16 65536

typedef struct suggestion_state suggestion_state;

typedef struct suggestion_state_config {
    int automatic_rollback;       /* default 0 (OFF until the maintainer rules) */
    uint32_t min_selected_rounds; /* default 20 in the 50-round window */
    uint32_t precision_limit_permille; /* e.g. 900 = 90.0 % */
    uint32_t undo_limit;          /* max selected-undone rounds in window */
} suggestion_state_config;

/* Snapshot load result codes (returned by suggestion_state_load). */
enum {
    HUNMIN_SUGGESTION_STATE_OK = 0,
    HUNMIN_SUGGESTION_STATE_NEWER_SCHEMA = 1,
    HUNMIN_SUGGESTION_STATE_FRESH = 2,
    HUNMIN_SUGGESTION_STATE_ERROR = -1
};

/* Create a state handle. `key` is borrowed (the engine never stores a second
 * copy); `dir` is the private directory. No I/O until load/commit/ingest. */
suggestion_state *suggestion_state_new(const char *dir,
                                           const uint8_t *key32,
                                           const char *model);
void suggestion_state_free(suggestion_state *st);

void suggestion_state_configure(suggestion_state *st,
                                  const suggestion_state_config *cfg);
void suggestion_state_get_config(const suggestion_state *st,
                                   suggestion_state_config *out);

/* Load the newest valid snapshot under the caller's installation lock.
 * Key mismatch discards stale snapshots and starts fresh; a newer schema is
 * left untouched and disables personalization; a corrupt current snapshot
 * rolls the previous forward or starts fresh. */
int suggestion_state_load(suggestion_state *st, uint64_t now_wall_ms);

/* Apply one settled round (all members final). Records already baked into
 * consumed_seq are skipped. Returns 0 on success. */
int suggestion_state_ingest_round(suggestion_state *st,
                                    const hunmin_suggestion_record *records,
                                    int count);
/* Commit decay to now_wall_ms and write the alternating snapshot atomically
 * (temp + fsync + rename). Under the caller's installation lock. */
int suggestion_state_commit(suggestion_state *st, uint64_t now_wall_ms);

/* Manual rollback to the previous snapshot as a new monotonic version. */
int suggestion_state_manual_rollback(suggestion_state *st,
                                       uint64_t now_wall_ms);

/* Reset deletes both snapshots (key/ring are the writer's reset ordering). */
int suggestion_state_reset_files(const char *dir);

/* Live key recency (non-secure key path); persisted only by the next commit. */
int suggestion_state_live_key(suggestion_state *st, const char *layout,
                                uint16_t key_code);

/* Read-only provider seam for the future candidate core. Each query applies
 * decay from updated_wall_ms to now_wall_ms without mutating state. */
int32_t suggestion_state_word_weight(const suggestion_state *st,
                                       const uint8_t hash[16],
                                       uint64_t now_wall_ms, int *present,
                                       uint32_t *mru_age);
int32_t suggestion_state_prefix_weight(const suggestion_state *st,
                                         const uint8_t hash[16],
                                         uint64_t now_wall_ms, int *present);
int32_t suggestion_state_key_weight(const suggestion_state *st,
                                      const uint8_t layout_digest[8],
                                      uint16_t key_code,
                                      uint64_t now_wall_ms, int *present,
                                      uint32_t *key_recency);
int32_t suggestion_state_calibration(const suggestion_state *st,
                                       int surface, int kind, int cause,
                                       int which, uint64_t now_wall_ms);
void suggestion_state_window_counts(const suggestion_state *st,
                                      uint32_t *decided, uint32_t *kept,
                                      uint32_t *selected_undone,
                                      uint32_t *dismissed, uint32_t *retyped);

/* Read-only MRU enumeration for the candidate-model provider adapter
 * (DESIGN-SUGGESTION-RECORD §467.3): occupied MRU entries, most recent first.
 * The sorted view is cached per state and invalidated on mutation, so repeated
 * queries are O(1); mru_snapshot copies up to cap entries in one pass and
 * returns the number written. */
typedef struct suggestion_state_mru_entry {
    uint8_t hash[16];
    uint64_t last_seq;
} suggestion_state_mru_entry;
uint32_t suggestion_state_mru_count(const suggestion_state *st);
int suggestion_state_mru_at(const suggestion_state *st, uint32_t i,
                       uint8_t hash[16], uint64_t *last_seq);
uint32_t suggestion_state_mru_snapshot(const suggestion_state *st,
                                  suggestion_state_mru_entry *out, uint32_t cap);

/* On-disk layout helpers exposed for tests/fixtures. */
void suggestion_state_encode(const suggestion_state *st,
                               uint8_t out[SUGGESTION_STATE_FILE_BYTES]);
int suggestion_state_decode(const uint8_t in[SUGGESTION_STATE_FILE_BYTES],
                              suggestion_state *st, int *out_schema);
uint64_t suggestion_state_state_version(const suggestion_state *st);
uint64_t suggestion_state_consumed_seq(const suggestion_state *st);
uint32_t suggestion_state_rollback_latch(const suggestion_state *st);
uint64_t suggestion_state_rolled_back_from(const suggestion_state *st);
uint64_t suggestion_state_word_event_seq(const suggestion_state *st);
uint64_t suggestion_state_key_press_seq(const suggestion_state *st);
uint64_t suggestion_state_updated_wall_ms(const suggestion_state *st);

#ifdef __cplusplus
}
#endif

#endif /* HUNMIN_SUGGESTION_STATE_H */
