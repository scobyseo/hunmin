/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * suggestion_hook.c - per-process hook shared by TSF, fcitx5 and IBus.
 */
#include "suggestion_hook.h"

#include <stdlib.h>
#include <string.h>

static hunmin_suggestion_session *g_session;
static int g_secure;
static int g_stored_opt_in;
static hunmin_suggestion_engine_sink g_sink;
static int g_has_sink;

int hunmin_suggestion_frontend_effective(int stored_opt_in) {
    const char *flag = getenv("HUNMIN_SUGGESTION_ENABLED");
    if (flag && *flag) return strcmp(flag, "0") != 0;
    return stored_opt_in ? 1 : 0;
}

static void ensure_session(void) {
    if (g_session) return;
    int enabled = hunmin_suggestion_frontend_effective(g_stored_opt_in);
    char dir[2048];
    dir[0] = '\0';
    if (enabled) {
        if (hunmin_suggestion_default_dir(dir, sizeof dir) != 0) enabled = 0;
    }
    g_session = hunmin_suggestion_session_new(enabled ? dir : NULL, enabled);
    g_secure = 0;
}

void hunmin_suggestion_frontend_set_opt_in(int stored_opt_in) {
    g_stored_opt_in = stored_opt_in ? 1 : 0;
    ensure_session();
    if (!g_session) return;
    int want = hunmin_suggestion_frontend_effective(g_stored_opt_in);
    if (hunmin_suggestion_session_enabled(g_session) != want)
        hunmin_suggestion_session_set_enabled(g_session, want);
}

int hunmin_suggestion_frontend_reset(void) {
    ensure_session();
    return g_session ? hunmin_suggestion_session_reset(g_session) : -1;
}

int hunmin_suggestion_frontend_reset_files_only(void) {
    char dir[2048];
    if (hunmin_suggestion_default_dir(dir, sizeof dir) != 0) return -1;
    return suggestion_reset_directory(dir);
}

void hunmin_suggestion_frontend_set_secure(int secure) {
    ensure_session();
    if (!g_session) return;
    int want = secure ? 1 : 0;
    if (want == g_secure) return;
    if (want) {
        hunmin_suggestion_session_enter_secure(g_session, g_has_sink ? &g_sink : NULL);
    } else {
        hunmin_suggestion_session_leave_secure(g_session);
    }
    g_secure = want;
}

void hunmin_suggestion_frontend_shutdown(void) {
    if (!g_session) return;
    /* Settle pending suggestions at the session-end boundary; with no sink the
     * now-final records stay in the ring for the next process to ingest. */
    hunmin_suggestion_session_end(g_session, g_has_sink ? &g_sink : NULL);
    hunmin_suggestion_session_free(g_session);
    g_session = NULL;
    g_secure = 0;
    g_has_sink = 0;
    memset(&g_sink, 0, sizeof g_sink);
}

hunmin_suggestion_session *hunmin_suggestion_frontend_session(void) {
    ensure_session();
    return g_session;
}

int hunmin_suggestion_frontend_enabled(void) {
    ensure_session();
    return g_session && hunmin_suggestion_session_enabled(g_session);
}

int hunmin_suggestion_frontend_is_secure(void) {
    return g_secure ? 1 : 0;
}

void hunmin_suggestion_frontend_set_sink(const hunmin_suggestion_engine_sink *sink) {
    if (sink && sink->ingest_round) {
        g_sink = *sink;
        g_has_sink = 1;
    } else {
        memset(&g_sink, 0, sizeof g_sink);
        g_has_sink = 0;
    }
}

int hunmin_suggestion_frontend_ingest(void) {
    if (!g_has_sink) return 0;
    ensure_session();
    if (!g_session || !hunmin_suggestion_session_enabled(g_session) || g_secure)
        return 0;
    hunmin_suggestion_ingest(g_session, &g_sink);
    return 1;
}

int hunmin_suggestion_frontend_timer_tick(void) {
    return hunmin_suggestion_frontend_ingest();
}
