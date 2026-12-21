/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * suggestion_ingest_internal.h - internal transaction entry points used by the
 * shared engine sink adapter (FE25-INGEST-SINK / #468). These are not ABI
 * symbols; only the frontends/common/suggestion sink adapter includes this.
 */
#ifndef HUNMIN_SUGGESTION_INGEST_INTERNAL_H
#define HUNMIN_SUGGESTION_INGEST_INTERNAL_H

#include <stdint.h>

#include "hunmin_suggestion_ingest.h"

#ifdef __cplusplus
extern "C" {
#endif

/* begin_ingest: key/generation check, header-only probe, dirty retry/requeue
 * and reload/newer ordering. Derive-before-model is a no-op key check.
 * Returns 0 ready, 2 newer schema, -1 transient/error. */
HUNMIN_EXPORT int suggestion_ingest_tx_begin(hunmin_suggestion_ingest_state *st);

/* finish_ingest: drain queued live keys once and commit one snapshot (only if
 * dirty/keys changed). Returns 0 committed/nothing, 2 newer, -1 error. */
HUNMIN_EXPORT int suggestion_ingest_tx_finish(hunmin_suggestion_ingest_state *st,
                                             uint64_t now_wall_ms);

/* flush_state: begin ordering then drain live keys and commit at most one
 * snapshot if keys/dirty changed; never touches the ring. Derive-before-model
 * returns 0 without file I/O and leaves queued keys intact. */
HUNMIN_EXPORT int suggestion_ingest_tx_flush(hunmin_suggestion_ingest_state *st,
                                            uint64_t now_wall_ms);

/* Test-only non-ABI probe: physical key mapping (token & 0x7f) finds a key
 * table entry for the cached layout digest; onscreen returns 0 (identity
 * deferred until #463/#464). */
int suggestion_ingest_test_key_present(hunmin_suggestion_ingest_state *st,
                                       const char *layout, uint8_t token,
                                       int onscreen_surface);

#ifdef __cplusplus
}
#endif

#endif /* HUNMIN_SUGGESTION_INGEST_INTERNAL_H */
