/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * suggestion_engine_sink.h - shared C sink adapter from the suggestion ring to the
 * engine-owned FE25 state (§467.3): load once, ingest the round, durably
 * commit the snapshot; a failed commit leaves the ring untouched and retries
 * before the next round.
 */
#ifndef HUNMIN_SUGGESTION_ENGINE_SINK_H
#define HUNMIN_SUGGESTION_ENGINE_SINK_H

#include <stdint.h>

#include "hunmin_suggestion_types.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct hunmin_suggestion_engine_sink_ctx hunmin_suggestion_engine_sink_ctx;

/* `key` is borrowed from the writer and must outlive the context. */
hunmin_suggestion_engine_sink_ctx *hunmin_suggestion_engine_sink_new(
    const char *private_dir, const char *model_version, const uint8_t key[32]);
void hunmin_suggestion_engine_sink_free(hunmin_suggestion_engine_sink_ctx *ctx);
const hunmin_suggestion_engine_sink *hunmin_suggestion_engine_sink_interface(
    hunmin_suggestion_engine_sink_ctx *ctx);
/* Drop the cached state handle after a session reset (the ring/key/state
 * files were deleted); the next ingest reloads from disk so a fresh seq-1
 * round is not skipped as already consumed. Returns 0 or -1. */
int hunmin_suggestion_engine_sink_reset(hunmin_suggestion_engine_sink_ctx *ctx);

#ifdef __cplusplus
}
#endif

#endif /* HUNMIN_SUGGESTION_ENGINE_SINK_H */
