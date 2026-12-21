/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * suggestion_state.h - engine-owned personal state (FE25 / #428, design section 5).
 *
 * libhunmin is the single owner of the state tables, ingest update rules,
 * decay/eviction, rollback and snapshot I/O. The on-disk layout is fixed at
 * 265,616 bytes per alternating snapshot; the state stores no key pointer or
 * raw key bytes, only precomputed key-id/model-digest and keyed hashes.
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

enum {
    HUNMIN_SUGGESTION_STATE_OK = 0,
    HUNMIN_SUGGESTION_STATE_NEWER_SCHEMA = 1,
    HUNMIN_SUGGESTION_STATE_FRESH = 2,
    HUNMIN_SUGGESTION_STATE_ERROR = -1
};

int suggestion_state_validate_config(const suggestion_state_config *cfg);

suggestion_state *suggestion_state_new_digests(
    const char *dir, const uint8_t key_id[8],
    const uint8_t model_digest[8], const char *model);
suggestion_state *suggestion_state_new(const char *dir,
                                       const uint8_t key32[32],
                                       const char *model);
void suggestion_state_free(suggestion_state *st);

int suggestion_state_configure(suggestion_state *st,
                               const suggestion_state_config *cfg);
void suggestion_state_get_config(const suggestion_state *st,
                                 suggestion_state_config *out);

int suggestion_state_load(suggestion_state *st, uint64_t now_wall_ms);
int suggestion_state_ingest_round(suggestion_state *st,
                                  const hunmin_suggestion_record *records,
                                  int count);
int suggestion_state_commit(suggestion_state *st, uint64_t now_wall_ms);
int suggestion_state_manual_rollback(suggestion_state *st,
                                     uint64_t now_wall_ms);
int suggestion_state_reset_files(const char *dir);

int suggestion_state_apply_live_key(suggestion_state *st,
                                    const uint8_t layout_digest[8],
                                    uint16_t key_code, uint64_t event_seq);
int suggestion_state_live_key(suggestion_state *st,
                              const uint8_t layout_digest[8],
                              uint16_t key_code);
void suggestion_state_advance_key_press_seq(suggestion_state *st,
                                            uint64_t event_seq);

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

typedef struct suggestion_state_word_entry {
    uint8_t hash[16];
    int32_t weight;
    uint64_t last_seq;
} suggestion_state_word_entry;
uint32_t suggestion_state_word_snapshot(const suggestion_state *st,
                                        suggestion_state_word_entry *out,
                                        uint32_t cap);

typedef struct suggestion_state_mru_entry {
    uint8_t hash[16];
    uint64_t last_seq;
} suggestion_state_mru_entry;
uint32_t suggestion_state_mru_count(const suggestion_state *st);
int suggestion_state_mru_at(const suggestion_state *st, uint32_t i,
                           uint8_t hash[16], uint64_t *last_seq);
uint32_t suggestion_state_mru_snapshot(const suggestion_state *st,
                                       suggestion_state_mru_entry *out,
                                       uint32_t cap);

typedef struct suggestion_state_key_entry {
    uint8_t layout[8];
    uint16_t code;
    uint16_t flags;
    int32_t weight;
    uint64_t last_seq;
} suggestion_state_key_entry;
uint32_t suggestion_state_key_snapshot(const suggestion_state *st,
                                       suggestion_state_key_entry *out,
                                       uint32_t cap);

typedef struct suggestion_state_probe_info {
    int newer_schema;
    int file_present[2];
    int header_ok[2];
    uint64_t version[2];
    uint8_t key_id[2][8];
    uint8_t model_digest[2][8];
    int current_slot;
} suggestion_state_probe_info;
int suggestion_state_probe_dir(const char *dir,
                               suggestion_state_probe_info *out);
int suggestion_state_body_valid(const char *dir, int slot);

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
const char *suggestion_state_model(const suggestion_state *st);

#ifdef __cplusplus
}
#endif

#endif /* HUNMIN_SUGGESTION_STATE_H */
