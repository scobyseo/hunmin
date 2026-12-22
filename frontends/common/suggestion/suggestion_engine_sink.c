/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * suggestion_engine_sink.c - transaction adapter over hunmin_suggestion_ingest
 * (docs/DESIGN-SUGGESTION-RECORD.md FE25-INGEST-SINK). The probe/dirty-retry/
 * reload ordering lives in libhunmin (suggestion_ingest_internal.h); this
 * adapter only maps the sink callbacks and owns the one ingest handle.
 */
#include "suggestion_engine_sink.h"

#include "suggestion_model.h"
#include "suggestion_ingest_internal.h"
#include "../session/hunmin_session.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct hunmin_suggestion_engine_sink_ctx {
    hunmin_suggestion_ingest_state *ingest;
    char dir[2048];
    char model[49];
    int fixed;
    hunmin_suggestion_key_source source;
    hunmin_suggestion_engine_sink iface;
    hunmin_suggestion_engine_sink_v2 iface_v2;
};

static int sink_begin_ingest(void *user) {
    hunmin_suggestion_engine_sink_ctx *c =
        (hunmin_suggestion_engine_sink_ctx *)user;
    if (!c || !c->ingest) return -1;
    return suggestion_ingest_tx_begin(c->ingest);
}

static int sink_ingest_round(void *user,
                             const hunmin_suggestion_record *records,
                             int count) {
    hunmin_suggestion_engine_sink_ctx *c =
        (hunmin_suggestion_engine_sink_ctx *)user;
    if (!c || !c->ingest || !records || count < 0) return -1;
    return hunmin_suggestion_ingest_round(c->ingest, records, count);
}

static int sink_ingest_round_v2(void *user,
                                const hunmin_suggestion_record_v2 *records,
                                int count) {
    hunmin_suggestion_engine_sink_ctx *c =
        (hunmin_suggestion_engine_sink_ctx *)user;
    if (!c || !c->ingest || !records || count < 0) return -1;
    return hunmin_suggestion_ingest_round_v2(c->ingest, records, count);
}

static int sink_finish_ingest(void *user) {
    hunmin_suggestion_engine_sink_ctx *c =
        (hunmin_suggestion_engine_sink_ctx *)user;
    if (!c || !c->ingest) return -1;
    return suggestion_ingest_tx_finish(c->ingest, hunmin_session_wall_ms());
}

static int sink_flush_state(void *user) {
    hunmin_suggestion_engine_sink_ctx *c =
        (hunmin_suggestion_engine_sink_ctx *)user;
    if (!c || !c->ingest) return -1;
    return suggestion_ingest_tx_flush(c->ingest, hunmin_session_wall_ms());
}

static int reopen_ingest(hunmin_suggestion_engine_sink_ctx *c) {
    if (c->ingest) hunmin_suggestion_ingest_free(c->ingest);
    c->ingest = hunmin_suggestion_ingest_new_with_key_source(
        c->dir[0] ? c->dir : NULL, c->fixed ? c->model : NULL, &c->source);
    if (!c->ingest) return -1;
    c->iface.user = c;
    c->iface.ingest_round = sink_ingest_round;
    c->iface.begin_ingest = sink_begin_ingest;
    c->iface.finish_ingest = sink_finish_ingest;
    c->iface.flush_state = sink_flush_state;
    c->iface_v2.user = c;
    c->iface_v2.ingest_round = sink_ingest_round;
    c->iface_v2.ingest_round_v2 = sink_ingest_round_v2;
    c->iface_v2.begin_ingest = sink_begin_ingest;
    c->iface_v2.finish_ingest = sink_finish_ingest;
    c->iface_v2.flush_state = sink_flush_state;
    return 0;
}

hunmin_suggestion_engine_sink_ctx *hunmin_suggestion_engine_sink_new(
    const char *private_dir, const char *model_version,
    const hunmin_suggestion_key_source *source) {
    if (!source || !source->acquire || !source->release) return NULL;
    char base[49];
    int fixed = 0;
    base[0] = 0;
    if (model_version && *model_version) {
        if (!hunmin_suggestion_base_model_version(model_version, base))
            return NULL;
        fixed = 1;
    }
    hunmin_suggestion_engine_sink_ctx *c =
        (hunmin_suggestion_engine_sink_ctx *)calloc(1, sizeof *c);
    if (!c) return NULL;
    if (private_dir) snprintf(c->dir, sizeof c->dir, "%s", private_dir);
    if (fixed) snprintf(c->model, sizeof c->model, "%s", base);
    c->fixed = fixed;
    c->source = *source;
    if (reopen_ingest(c) != 0) {
        memset(c, 0, sizeof *c);
        free(c);
        return NULL;
    }
    return c;
}

void hunmin_suggestion_engine_sink_free(hunmin_suggestion_engine_sink_ctx *ctx) {
    if (!ctx) return;
    if (ctx->ingest) hunmin_suggestion_ingest_free(ctx->ingest);
    memset(ctx, 0, sizeof *ctx);
    free(ctx);
}

const hunmin_suggestion_engine_sink *hunmin_suggestion_engine_sink_interface(
    hunmin_suggestion_engine_sink_ctx *ctx) {
    return ctx ? &ctx->iface : NULL;
}

const hunmin_suggestion_engine_sink_v2 *hunmin_suggestion_engine_sink_interface_v2(
    hunmin_suggestion_engine_sink_ctx *ctx) {
    return ctx ? &ctx->iface_v2 : NULL;
}

hunmin_suggestion_ingest_state *hunmin_suggestion_engine_sink_ingest(
    hunmin_suggestion_engine_sink_ctx *ctx) {
    return ctx ? ctx->ingest : NULL;
}

int hunmin_suggestion_engine_sink_reset(hunmin_suggestion_engine_sink_ctx *ctx) {
    if (!ctx) return -1;
    if (reopen_ingest(ctx) != 0) return -1;
    return 0;
}
