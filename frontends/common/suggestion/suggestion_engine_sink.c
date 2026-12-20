/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * suggestion_engine_sink.c - durable-commit/retry adapter over hunmin_suggestion_ingest
 * (docs/DESIGN-SUGGESTION-RECORD.md §467.3).
 */
#include "suggestion_engine_sink.h"

#include "hunmin_suggestion_ingest.h"
#include "../session/hunmin_session.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct hunmin_suggestion_engine_sink_ctx {
    hunmin_suggestion_ingest_state *ingest;
    char dir[2048];
    char model[49];
    const uint8_t *key; /* borrowed from the platform writer */
    int loaded;
    int needs_commit;
    hunmin_suggestion_engine_sink iface;
};

static int sink_ingest_round(void *user, const hunmin_suggestion_record *records,
                             int count) {
    hunmin_suggestion_engine_sink_ctx *c = (hunmin_suggestion_engine_sink_ctx *)user;
    if (!c || !c->ingest || !records || count < 0) return -1;
    uint64_t now = hunmin_session_wall_ms();
    if (!c->loaded) {
        int lr = hunmin_suggestion_ingest_load(c->ingest, now);
        if (lr != 0) return lr < 0 ? -1 : 1;
        c->loaded = 1;
    }
    if (c->needs_commit) {
        /* Retry the previous round's commit before applying more; the round
         * re-passed by the ring is an idempotent skip in consumed_seq. */
        if (hunmin_suggestion_ingest_commit(c->ingest, now) != 0) return -1;
        c->needs_commit = 0;
    }
    if (count > 0) {
        int rr = hunmin_suggestion_ingest_round(c->ingest, records, count);
        if (rr != 0) return rr;
    }
    if (hunmin_suggestion_ingest_commit(c->ingest, now) != 0) {
        c->needs_commit = 1;
        return -1;
    }
    return 0;
}

hunmin_suggestion_engine_sink_ctx *hunmin_suggestion_engine_sink_new(
    const char *private_dir, const char *model_version, const uint8_t key[32]) {
    hunmin_suggestion_engine_sink_ctx *c =
        (hunmin_suggestion_engine_sink_ctx *)calloc(1, sizeof *c);
    if (!c) return NULL;
    if (private_dir) snprintf(c->dir, sizeof c->dir, "%s", private_dir);
    if (model_version) snprintf(c->model, sizeof c->model, "%s", model_version);
    c->key = key;
    c->ingest = hunmin_suggestion_ingest_new(private_dir, model_version, key);
    if (!c->ingest) {
        free(c);
        return NULL;
    }
    c->iface.user = c;
    c->iface.ingest_round = sink_ingest_round;
    return c;
}

void hunmin_suggestion_engine_sink_free(hunmin_suggestion_engine_sink_ctx *ctx) {
    if (!ctx) return;
    hunmin_suggestion_ingest_free(ctx->ingest);
    memset(ctx, 0, sizeof *ctx);
    free(ctx);
}

const hunmin_suggestion_engine_sink *hunmin_suggestion_engine_sink_interface(
    hunmin_suggestion_engine_sink_ctx *ctx) {
    return ctx ? &ctx->iface : NULL;
}

int hunmin_suggestion_engine_sink_reset(hunmin_suggestion_engine_sink_ctx *ctx) {
    if (!ctx) return -1;
    if (ctx->ingest) hunmin_suggestion_ingest_free(ctx->ingest);
    ctx->ingest = hunmin_suggestion_ingest_new(ctx->dir[0] ? ctx->dir : NULL,
                                          ctx->model[0] ? ctx->model : NULL,
                                          ctx->key);
    ctx->loaded = 0;
    ctx->needs_commit = 0;
    if (!ctx->ingest) return -1;
    ctx->iface.user = ctx;
    ctx->iface.ingest_round = sink_ingest_round;
    return 0;
}
