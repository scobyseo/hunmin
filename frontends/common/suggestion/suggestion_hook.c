/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * suggestion_hook.c - per-process trigger/secure/lifecycle hook shared by TSF,
 * fcitx5 and IBus (FE25-INGEST-TRIGGERS / FE25-INGEST-FRONTEND-CONTRACT).
 */
#include "suggestion_hook.h"

#include "suggestion_model.h"
#include "suggestion_key.h"
#include "../session/hunmin_session.h"
#ifdef HUNMIN_SUGGESTION_ENGINE_SINK
#include "suggestion_engine_sink.h"
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static hunmin_suggestion_session *g_session;
static int g_secure;
static int g_stored_opt_in;
/* set by shutdown; no accessor may resurrect a session until an explicit
 * process/addon start or config apply. */
static int g_terminated;
static hunmin_suggestion_engine_sink g_custom_sink;
static int g_has_custom_sink;
#ifdef HUNMIN_SUGGESTION_ENGINE_SINK
static hunmin_suggestion_engine_sink_ctx *g_engine_ctx;
static char g_desired_model[49];
static int g_want_engine;
static int g_engine_loaded;
#endif

static int do_disable(uint64_t event_us);
static void ensure_session(void);

/* Evaluation arm EVAL-ARMS (docs/DESIGN-SUGGESTION-RECORD.md): writer opt-in
 * stays ON while the engine ingest sink is left unbound, so the ring retains
 * the whole captured slice. Default (unset or any value except "0") keeps the
 * product behaviour: production ingest binds when the sink is compiled in. */
#ifdef HUNMIN_SUGGESTION_ENGINE_SINK
static int engine_sink_unbound_by_env(void) {
    const char *v = getenv("HUNMIN_SUGGESTION_INGEST");
    return v && *v && strcmp(v, "0") == 0;
}
#endif

int hunmin_suggestion_frontend_effective(int stored_opt_in) {
    const char *flag = getenv("HUNMIN_SUGGESTION_ENABLED");
    if (flag && *flag) return strcmp(flag, "0") != 0;
    return stored_opt_in ? 1 : 0;
}

void hunmin_suggestion_frontend_start(void) {
    g_terminated = 0;
    ensure_session();
    if (!g_session) return;
    int want = hunmin_suggestion_frontend_effective(g_stored_opt_in);
    if (hunmin_suggestion_session_enabled(g_session) == want) return;
    if (want)
        (void)hunmin_suggestion_frontend_set_enabled(1);
    else
        (void)do_disable(hunmin_session_now_us(NULL));
}

static void ensure_session(void) {
    if (g_session || g_terminated) return;
    int enabled = hunmin_suggestion_frontend_effective(g_stored_opt_in);
    char dir[2048];
    dir[0] = '\0';
    if (enabled) {
        if (hunmin_suggestion_default_dir(dir, sizeof dir) != 0) enabled = 0;
    }
    g_session = hunmin_suggestion_session_new(enabled ? dir : NULL, enabled);
    g_secure = 0;
}

static int session_dir(char *out, size_t cap) {
    if (g_session) {
        /* The session resolves the default directory itself; the hook also
         * needs it for lock checks/loading. */
    }
    return hunmin_suggestion_default_dir(out, cap);
}

static int suggestion_file_exists(const char *name) {
    char dir[2048];
    if (session_dir(dir, sizeof dir) != 0) return 0;
    char path[2048];
    int n = snprintf(path, sizeof path, "%s/%s", dir, name);
    if (n <= 0 || (size_t)n >= sizeof path) return 0;
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    fclose(f);
    return 1;
}

static const hunmin_suggestion_engine_sink *active_sink(void) {
    if (g_has_custom_sink) return &g_custom_sink;
#ifdef HUNMIN_SUGGESTION_ENGINE_SINK
    if (g_engine_ctx)
        return hunmin_suggestion_engine_sink_interface(g_engine_ctx);
#endif
    return NULL;
}

#ifdef HUNMIN_SUGGESTION_ENGINE_SINK
/* v2 sink sibling for the new FE25 v2 records (mixed rings keep v1 rounds
 * flowing through the optional v1 callback on the same interface). NULL when a
 * custom v1 test sink is installed. */
static const hunmin_suggestion_engine_sink_v2 *active_sink_v2(void) {
    if (g_has_custom_sink) return NULL;
    if (g_engine_ctx)
        return hunmin_suggestion_engine_sink_interface_v2(g_engine_ctx);
    return NULL;
}
#endif

#ifdef HUNMIN_SUGGESTION_ENGINE_SINK
static void engine_ctx_drop(void) {
    if (g_engine_ctx) {
        hunmin_suggestion_engine_sink_free(g_engine_ctx);
        g_engine_ctx = NULL;
    }
    g_engine_loaded = 0;
}
#endif

static int trigger_ingest_internal(void);

static int do_disable(uint64_t event_us) {
    ensure_session();
    if (!g_session) return 0;
    if (!hunmin_suggestion_session_enabled(g_session)) {
#ifdef HUNMIN_SUGGESTION_ENGINE_SINK
        engine_ctx_drop();
#endif
        return 0;
    }
    int rc = 0;
    if (!g_secure) {
        if (!g_has_custom_sink) (void)hunmin_suggestion_frontend_sync_engine_sink();
#ifdef HUNMIN_SUGGESTION_ENGINE_SINK
        const hunmin_suggestion_engine_sink_v2 *sink2 = active_sink_v2();
        if (sink2 && (sink2->ingest_round_v2 || sink2->ingest_round)) {
            int sr = hunmin_suggestion_session_end_at_v2(g_session, sink2, event_us);
            if (sr < 0) rc = sr;
            int fr = hunmin_suggestion_flush_state_v2(g_session, sink2);
            if (rc == 0 && fr < 0) rc = fr;
        } else
#endif
        {
            const hunmin_suggestion_engine_sink *sink = active_sink();
            int sr = hunmin_suggestion_session_end_at(g_session, sink, event_us);
            if (sr < 0) rc = sr;
            int fr = hunmin_suggestion_flush_state(g_session, sink);
            if (rc == 0 && fr < 0) rc = fr;
        }
    }
#ifdef HUNMIN_SUGGESTION_ENGINE_SINK
    engine_ctx_drop();
#endif
    int dr = hunmin_suggestion_session_set_enabled_at(g_session, 0, event_us);
    if (rc == 0 && dr < 0) rc = dr;
    return rc;
}

int hunmin_suggestion_frontend_set_enabled(int enabled) {
    if (enabled) {
        g_terminated = 0;
        ensure_session();
        if (!g_session) return -1;
        return hunmin_suggestion_session_set_enabled_at_v2(
            g_session, 1, hunmin_session_now_us(NULL));
    }
    return do_disable(hunmin_session_now_us(NULL));
}

int hunmin_suggestion_frontend_set_opt_in(int stored) {
    g_stored_opt_in = stored ? 1 : 0;
    /* Startup/config apply is an explicit lifecycle start, so an engine object
     * created after a previous last-engine shutdown can create a fresh session. */
    g_terminated = 0;
    int eff = hunmin_suggestion_frontend_effective(g_stored_opt_in);
    if (!g_session) {
        if (!eff) return 0;
        ensure_session();
        return 0;
    }
    int cur = hunmin_suggestion_session_enabled(g_session);
    if (eff == cur) return 0;
    if (eff) return hunmin_suggestion_frontend_set_enabled(1);
    return do_disable(hunmin_session_now_us(NULL));
}

int hunmin_suggestion_frontend_bind_engine_sink(const char *base_model_version) {
    char base[49];
    int fixed = 0;
    base[0] = 0;
    if (base_model_version && *base_model_version) {
        if (!hunmin_suggestion_base_model_version(base_model_version, base))
            return -1;
        fixed = 1;
    }
#ifdef HUNMIN_SUGGESTION_ENGINE_SINK
    /* Engine binding is explicit startup/config apply. */
    g_terminated = 0;
    ensure_session();
    if (!g_session) return -1;
    if (engine_sink_unbound_by_env()) {
        engine_ctx_drop();
        g_want_engine = 0;
        g_desired_model[0] = 0;
        return 0; /* unbound-capture measurement arm: writer only */
    }
    if (g_engine_ctx) {
        int same = (g_desired_model[0] == 0 && !fixed) ||
                   (fixed && strcmp(g_desired_model, base) == 0);
        if (same && hunmin_suggestion_session_enabled(g_session)) {
            g_want_engine = 1;
            return 0;
        }
        engine_ctx_drop();
    }
    g_desired_model[0] = 0;
    if (fixed) snprintf(g_desired_model, sizeof g_desired_model, "%s", base);
    g_want_engine = 1;
    /* While OFF record only the desired binding: no handle/context is made
     * until the session is enabled and a key exists (ingest_handle stays null). */
    if (!hunmin_suggestion_session_enabled(g_session)) return 0;
    char dir[2048];
    if (session_dir(dir, sizeof dir) != 0) return -1;
    hunmin_suggestion_key_source src;
    if (hunmin_suggestion_session_key_source(g_session, &src) != 0) return -1;
    g_engine_ctx = hunmin_suggestion_engine_sink_new(
        dir, fixed ? g_desired_model : NULL, &src);
    if (!g_engine_ctx) return -1;
    g_engine_loaded = 0;
    g_want_engine = 1;
    /* Records the desired base and creates no file; sync_engine_sink only
     * loads state/marks bound once a key exists/is loaded. */
    return 0;
#else
    (void)base;
    (void)fixed;
    return 0;
#endif
}

int hunmin_suggestion_frontend_sync_engine_sink(void) {
#ifdef HUNMIN_SUGGESTION_ENGINE_SINK
    ensure_session();
    if (!g_session || !hunmin_suggestion_session_enabled(g_session) ||
        g_secure)
        return 0;
    if (engine_sink_unbound_by_env()) {
        engine_ctx_drop();
        g_want_engine = 0;
        g_desired_model[0] = 0;
        return 0;
    }
    if (!g_want_engine) return 0;
    if (g_has_custom_sink) return 0;
    int kr = hunmin_suggestion_session_key_load_existing(g_session);
    if (kr == 0) return 0; /* waiting for first non-secure write key */
    if (kr < 0) return -1;
    if (!g_engine_ctx) {
        char dir[2048];
        if (session_dir(dir, sizeof dir) != 0) return -1;
        hunmin_suggestion_key_source src;
        if (hunmin_suggestion_session_key_source(g_session, &src) != 0)
            return -1;
        int fixed = g_desired_model[0] != 0;
        g_engine_ctx = hunmin_suggestion_engine_sink_new(
            dir, fixed ? g_desired_model : NULL, &src);
        if (!g_engine_ctx) return -1;
        g_engine_loaded = 0;
    }
    if (g_engine_loaded) return 1;
    hunmin_suggestion_ingest_state *h =
        hunmin_suggestion_engine_sink_ingest(g_engine_ctx);
    if (!h) return -1;
    char dir[2048];
    if (session_dir(dir, sizeof dir) != 0) return -1;
    hunmin_suggestion_lock lock;
    int have_lock = suggestion_lock_acquire(dir, 1, 200, &lock) == 0;
    if (!have_lock) return -1;
    int lr = hunmin_suggestion_ingest_load(h, hunmin_session_wall_ms());
    suggestion_lock_release(&lock);
    if (lr < 0) return -1;
    g_engine_loaded = 1;
    return 1; /* bound (newer schema disables personalization in the handle) */
#else
    return 0;
#endif
}

hunmin_suggestion_ingest_state *hunmin_suggestion_frontend_ingest_handle(void) {
#ifdef HUNMIN_SUGGESTION_ENGINE_SINK
    if (g_has_custom_sink) return NULL;
    if (engine_sink_unbound_by_env()) {
        engine_ctx_drop();
        g_want_engine = 0;
        g_desired_model[0] = 0;
        return NULL;
    }
    if (!g_engine_ctx) return NULL;
    return hunmin_suggestion_engine_sink_ingest(g_engine_ctx);
#else
    return NULL;
#endif
}

void hunmin_suggestion_frontend_detach_engine_sink(void) {
#ifdef HUNMIN_SUGGESTION_ENGINE_SINK
    engine_ctx_drop();
    g_want_engine = 0;
    g_desired_model[0] = 0;
#endif
}

int hunmin_suggestion_frontend_flush_state(void) {
    ensure_session();
    if (!g_session) return 0;
    if (!hunmin_suggestion_session_enabled(g_session) || g_secure) return 0;
    if (!g_has_custom_sink) (void)hunmin_suggestion_frontend_sync_engine_sink();
#ifdef HUNMIN_SUGGESTION_ENGINE_SINK
    const hunmin_suggestion_engine_sink_v2 *sink2 = active_sink_v2();
    if (sink2 && (sink2->ingest_round_v2 || sink2->ingest_round))
        return hunmin_suggestion_flush_state_v2(g_session, sink2);
#endif
    const hunmin_suggestion_engine_sink *sink = active_sink();
    if (!sink) return 0;
    return hunmin_suggestion_flush_state(g_session, sink);
}

void hunmin_suggestion_frontend_set_secure(int secure) {
    if (g_terminated) return;
    ensure_session();
    if (!g_session) return;
    int want = secure ? 1 : 0;
    if (want == g_secure) return;
    if (want) {
        if (!g_has_custom_sink) (void)hunmin_suggestion_frontend_sync_engine_sink();
#ifdef HUNMIN_SUGGESTION_ENGINE_SINK
        const hunmin_suggestion_engine_sink_v2 *sink2 = active_sink_v2();
        if (sink2 && (sink2->ingest_round_v2 || sink2->ingest_round))
            hunmin_suggestion_session_enter_secure_v2(g_session, sink2);
        else
#endif
        {
            const hunmin_suggestion_engine_sink *sink = active_sink();
            hunmin_suggestion_session_enter_secure(g_session, sink);
        }
        g_secure = 1;
    } else {
        hunmin_suggestion_session_leave_secure(g_session);
        g_secure = 0;
    }
}

void hunmin_suggestion_frontend_shutdown(void) {
    if (g_session) {
        if (!g_secure && !g_has_custom_sink)
            (void)hunmin_suggestion_frontend_sync_engine_sink();
#ifdef HUNMIN_SUGGESTION_ENGINE_SINK
        const hunmin_suggestion_engine_sink_v2 *sink2 = active_sink_v2();
        if (sink2 && (sink2->ingest_round_v2 || sink2->ingest_round)) {
            /* Settle pending suggestions unknown preserving sd per #467.2,
             * then ingest/flush once while the sink is still bound. */
            hunmin_suggestion_session_end_v2(g_session, sink2);
            hunmin_suggestion_flush_state_v2(g_session, sink2);
        } else
#endif
        {
            const hunmin_suggestion_engine_sink *sink = active_sink();
            hunmin_suggestion_session_end(g_session, sink);
            hunmin_suggestion_flush_state(g_session, sink);
        }
#ifdef HUNMIN_SUGGESTION_ENGINE_SINK
        engine_ctx_drop();
        g_want_engine = 0;
        g_desired_model[0] = 0;
#endif
        hunmin_suggestion_session_free(g_session);
        g_session = NULL;
    }
    g_secure = 0;
    g_has_custom_sink = 0;
    memset(&g_custom_sink, 0, sizeof g_custom_sink);
    g_terminated = 1;
}

hunmin_suggestion_session *hunmin_suggestion_frontend_session(void) {
    if (g_terminated) return NULL;
    ensure_session();
    return g_session;
}

int hunmin_suggestion_frontend_enabled(void) {
    if (g_terminated) return 0;
    ensure_session();
    return g_session && hunmin_suggestion_session_enabled(g_session);
}

int hunmin_suggestion_frontend_is_secure(void) {
    return g_secure ? 1 : 0;
}

void hunmin_suggestion_frontend_set_sink(const hunmin_suggestion_engine_sink *sink) {
    if (sink && sink->ingest_round) {
        g_custom_sink = *sink;
        g_has_custom_sink = 1;
    } else {
        memset(&g_custom_sink, 0, sizeof g_custom_sink);
        g_has_custom_sink = 0;
    }
}

int hunmin_suggestion_frontend_reset(void) {
    if (g_terminated) return -1;
    /* Clear caller/registry helper state without writes first. */
    g_has_custom_sink = 0;
    memset(&g_custom_sink, 0, sizeof g_custom_sink);
#ifdef HUNMIN_SUGGESTION_ENGINE_SINK
    engine_ctx_drop(); /* keep desired binding so next sync rebuilds fresh */
#endif
    ensure_session();
    if (!g_session) return -1;
    return hunmin_suggestion_session_reset_at_v2(g_session, hunmin_session_now_us(NULL));
}

int hunmin_suggestion_frontend_reset_files_only(void) {
    char dir[2048];
    if (session_dir(dir, sizeof dir) != 0) return -1;
    return suggestion_reset_directory(dir);
}

static int trigger_ingest_internal(void) {
    ensure_session();
    if (!g_session || !hunmin_suggestion_session_enabled(g_session) ||
        g_secure)
        return 0;
    if (!g_has_custom_sink) {
#ifdef HUNMIN_SUGGESTION_ENGINE_SINK
        int sr = hunmin_suggestion_frontend_sync_engine_sink();
        if (sr <= 0) return 0;
#else
        return 0;
#endif
    }
#ifdef HUNMIN_SUGGESTION_ENGINE_SINK
    const hunmin_suggestion_engine_sink_v2 *sink2 = active_sink_v2();
    if (sink2 && (sink2->ingest_round_v2 || sink2->ingest_round)) {
        int have_ring = suggestion_file_exists(HUNMIN_SUGGESTION_RING_FILE);
        int have_key = suggestion_file_exists(HUNMIN_SUGGESTION_KEY_FILE);
        if (!have_ring && !have_key) return 0; /* no-op, create nothing */
        if (have_ring) (void)hunmin_suggestion_ingest_v2(g_session, sink2);
        if (have_key) (void)hunmin_suggestion_flush_state_v2(g_session, sink2);
        return 1;
    }
#endif
    const hunmin_suggestion_engine_sink *sink = active_sink();
    if (!sink) return 0;
    int have_ring = suggestion_file_exists(HUNMIN_SUGGESTION_RING_FILE);
    int have_key = suggestion_file_exists(HUNMIN_SUGGESTION_KEY_FILE);
    if (!have_ring && !have_key) return 0; /* no-op, create nothing */
    if (have_ring) (void)hunmin_suggestion_ingest(g_session, sink);
    if (have_key) (void)hunmin_suggestion_flush_state(g_session, sink);
    return 1;
}

int hunmin_suggestion_frontend_ingest(void) {
    return trigger_ingest_internal();
}

int hunmin_suggestion_frontend_timer_tick(void) {
    return trigger_ingest_internal();
}
