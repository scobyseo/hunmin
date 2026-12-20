/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * hunmin_suggestion_ingest.h - opt-in engine-owned FE25 ingest handle and provider
 * bridge (docs/DESIGN-SUGGESTION-RECORD.md §467.3). Compiled into hunmin and
 * hunmin_static only when HUNMIN_SUGGESTION_RECORD=ON; the default build exposes
 * none of these symbols and hunmin.h is unchanged.
 */
#ifndef HUNMIN_SUGGESTION_INGEST_H
#define HUNMIN_SUGGESTION_INGEST_H

#include "hunmin.h"
#include "hunmin_suggestion_types.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct hunmin_suggestion_ingest_state hunmin_suggestion_ingest_state;

/* Create a state handle over private_dir. `key` is borrowed from the platform
 * writer and must outlive the handle; the engine never copies or persists a
 * second key. No I/O until load/round/commit. */
HUNMIN_EXPORT hunmin_suggestion_ingest_state *hunmin_suggestion_ingest_new(const char *private_dir,
                                                           const char *model_version,
                                                           const uint8_t key[32]);
/* Load the newest snapshot (off key path). Returns 0 ok/fresh, 1 newer schema
 * (left untouched, personalization disabled), -1 error. */
HUNMIN_EXPORT int hunmin_suggestion_ingest_load(hunmin_suggestion_ingest_state *st,
                                           uint64_t now_wall_ms);
/* Apply one settled round. records[i].seq is required; records with
 * seq <= consumed_seq are idempotent skips. Returns 0 ok, nonzero on an
 * invalid record. Advances in-memory consumed_seq. */
HUNMIN_EXPORT int hunmin_suggestion_ingest_round(hunmin_suggestion_ingest_state *st,
                                            const hunmin_suggestion_record *records,
                                            int count);
/* Decay to now_wall_ms and write the alternating snapshot atomically. */
HUNMIN_EXPORT int hunmin_suggestion_ingest_commit(hunmin_suggestion_ingest_state *st,
                                             uint64_t now_wall_ms);
HUNMIN_EXPORT uint64_t hunmin_suggestion_ingest_consumed_seq(const hunmin_suggestion_ingest_state *st);
/* Detach every still-attached layer, zeroize the state, free the handle. */
HUNMIN_EXPORT void hunmin_suggestion_ingest_free(hunmin_suggestion_ingest_state *st);

/* Bind the engine-owned read-only provider (fe25-personal/1) to a layer using
 * the layer's active lexicon (loaded at attach if needed) and the borrowed key.
 * Precomputes both word_id->hash and hash->word_id maps plus the recent-id view
 * off the key path; a later candidate-data reload requires detach/attach
 * (hunmin_suggestion_ingest_load also rebuilds the maps). detach/free/reset or layer
 * free removes the binding and reverts to public-only. */
HUNMIN_EXPORT int hunmin_suggestion_ingest_attach_layer(hunmin_suggestion_ingest_state *st,
                                                   hunmin_buffered_preedit *l);
HUNMIN_EXPORT void hunmin_suggestion_ingest_detach_layer(hunmin_suggestion_ingest_state *st,
                                                    hunmin_buffered_preedit *l);

#ifdef __cplusplus
}
#endif

#endif /* HUNMIN_SUGGESTION_INGEST_H */
