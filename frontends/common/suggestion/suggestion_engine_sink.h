/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * suggestion_engine_sink.h - shared C sink adapter from the suggestion ring to the
 * engine-owned FE25 state (FE25-INGEST-SINK / #468): one handle per frontend
 * session, key-source lease (no raw key), transactional begin/round/finish/
 * flush with header-probe dirty retry and derive-on-first-round model handling.
 */
#ifndef HUNMIN_SUGGESTION_ENGINE_SINK_H
#define HUNMIN_SUGGESTION_ENGINE_SINK_H

#include <stdint.h>

#include "hunmin_suggestion_ingest.h"
#include "hunmin_suggestion_types.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct hunmin_suggestion_engine_sink_ctx hunmin_suggestion_engine_sink_ctx;

/* `model_version` non-empty selects the fixed base candidate model (normalized
 * by hunmin_suggestion_base_model_version; invalid -> NULL); NULL/"" selects
 * derive-on-first-round mode. `source` is copied; the source object must live
 * at least as long as the context. */
hunmin_suggestion_engine_sink_ctx *hunmin_suggestion_engine_sink_new(
    const char *private_dir, const char *model_version,
    const hunmin_suggestion_key_source *source);
void hunmin_suggestion_engine_sink_free(hunmin_suggestion_engine_sink_ctx *ctx);
const hunmin_suggestion_engine_sink *hunmin_suggestion_engine_sink_interface(
    hunmin_suggestion_engine_sink_ctx *ctx);
/* Appended v2 sink interface (#482): routes v2 rounds to
 * hunmin_suggestion_ingest_round_v2 and optional old v1 rounds to v1 ingest. */
const hunmin_suggestion_engine_sink_v2 *hunmin_suggestion_engine_sink_interface_v2(
    hunmin_suggestion_engine_sink_ctx *ctx);
/* One handle per session: borrowed ingest handle used for provider
 * attach/detach, live-key, flush and prepare-layout. */
hunmin_suggestion_ingest_state *hunmin_suggestion_engine_sink_ingest(
    hunmin_suggestion_engine_sink_ctx *ctx);
/* Drop the cached state handle after a session reset (the ring/key/state
 * files were deleted); the next sync/use reloads a fresh handle so a fresh
 * seq-1 round is not skipped as already consumed. Returns 0 or -1. */
int hunmin_suggestion_engine_sink_reset(hunmin_suggestion_engine_sink_ctx *ctx);

#ifdef __cplusplus
}
#endif

#endif /* HUNMIN_SUGGESTION_ENGINE_SINK_H */
