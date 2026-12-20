/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * trace.c - the IBus frontend's half of the personal key log.
 *
 * The sink itself is COMMON code now: frontends/common/trace/trace_session.c
 * (issue #374) owns the state machine, the once-per-process meta line, the
 * `judged`/`mode`/`t` values and the release rule, so the four frontends carry
 * the same information and one evaluation can compare them. What stays in this
 * file is only what IBus knows and nothing else: the platform name, the data
 * override it reads, its monotonic clock, and the diagnostic raw keyval.
 *
 * This directory is opt-in measurement infrastructure: it compiles only under
 * HUNMIN_TRACE, so a shipped engine has no sink.
 */
#include "trace.h"

#include "trace_session.h"
#include "../hunmin_state.h"
#include <ibus.h>
#include <hunmin/editor_hint.h>

#include <stdlib.h>
#include <time.h>

/* Milliseconds since the log opened. "Noticed and stopped" (a long gap before a
 * repair) is only visible with a clock, and telling a typo from a repair needs
 * it — docs/trace-spec.md §"Personal key log". */
static long long ibus_now_ms(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0;
    return (long long)ts.tv_sec * 1000LL + (long long)(ts.tv_nsec / 1000000);
}

/* Diagnostic-only raw IBus keyval: base is 0 for every unmapped key, so without
 * this a Hangul press and a Right Alt press are indistinguishable in the log.
 * Off unless HUNMIN_TRACE_RAW is set. */
static int ibus_raw_enabled(void) { return getenv("HUNMIN_TRACE_RAW") != NULL; }

/* The one session for this process. Created on the first trace call (init calls
 * set_layout), and it opens its file on the first event — so a process that
 * never types writes nothing. */
static hunmin_trace_session *session(void) {
    static hunmin_trace_session *s = NULL;
    if (!s) {
        /* Which DATA this log was produced with. A replay of the same keys is
         * only faithful against the same layouts and dictionary: the dev lib
         * defaults to its own install prefix and the packaged one to
         * /usr/share/hunmin, and the two files differ (measured 2026-11-28:
         * 18 flips in the log, 229 in a replay that read the checkout's data).
         * An absent value is omitted, never written as an empty string. */
        const char *data_env = getenv("HUNMIN_DATA_PATH");
        hunmin_trace_origin origin = {
            .platform = "x11",
            .data = (data_env && *data_env) ? data_env : NULL,
            .case_label = "personal",
            .dialect = "personal-key",
            .source = NULL,
            .resumed = 0,
            .now_ms = ibus_now_ms,
            .raw_enabled = ibus_raw_enabled,
        };
        s = hunmin_trace_session_new(&origin);
    }
    return s;
}

void hunmin_ibus_trace_set_layout(const char *id) {
    hunmin_trace_session_set_layout(session(), id);
}

void hunmin_ibus_trace_set_latin_layout(const char *id) {
    hunmin_trace_session_set_latin_layout(session(), id);
}

void hunmin_ibus_trace_reset(void) { hunmin_trace_session_reset(session()); }

void hunmin_ibus_trace_commit(const char *text) { hunmin_trace_session_commit(session(), text); }

void hunmin_ibus_trace_preedit(const char *text) { hunmin_trace_session_preedit(session(), text); }

void hunmin_ibus_trace_judged(int language) { hunmin_trace_session_judged(session(), language); }

void hunmin_ibus_trace_mode(int language) { hunmin_trace_session_mode(session(), language); }

void hunmin_ibus_trace_event(const hunmin_key_event *ev, int consumed, unsigned int raw,
                             int is_release) {
    /* One line per key PRESS: the release guard lives in the session, the one
     * place a line is written (issue #359, docs/trace-spec.md). */
    hunmin_trace_session_event(session(), ev, consumed, raw, is_release);
}

/* Issue #342 diagnostic surface: compact read-only property labels that a host
 * unable to export the personal key log can read from the panel. Opt-in with
 * HUNMIN_TRACE; the shipped engine carries none of this. */
static IBusProperty *g_diag_prop;
static gboolean g_diag_first_key_pending;

void hunmin_ibus_trace_engine_init(void *engine, void *prop_list) {
    (void)engine;
    g_diag_prop = ibus_property_new("hunmin-diag", PROP_TYPE_NORMAL,
        ibus_text_new_from_string("mode=hangul judged=0"), NULL,
        ibus_text_new_from_string("issue-342-diagnostic"), TRUE, TRUE,
        PROP_STATE_UNCHECKED, NULL);
    g_object_ref_sink(g_diag_prop);
    ibus_prop_list_append((IBusPropList *)prop_list, g_diag_prop);
}

void hunmin_ibus_trace_engine_dispose(void) {
    g_clear_object(&g_diag_prop);
    g_diag_first_key_pending = FALSE;
}

void hunmin_ibus_trace_focus_in(void *engine, void *state) {
    hunmin_state *s = (hunmin_state *)state;
    int judged_language = -1;
    const bool judged = hunmin_state_take_judged_boundary(s, &judged_language);
    const int mode = hunmin_state_language(s);
    g_diag_first_key_pending = TRUE;
    gchar *diag = g_strdup_printf(
        "mode=%s judged=%d judged_language=%s first_key=-",
        mode == HUNMIN_LANGUAGE_LATIN ? "latin" : "hangul",
        judged ? 1 : 0,
        judged_language < 0 ? "none" :
            (judged_language == HUNMIN_LANGUAGE_LATIN ? "latin" : "hangul"));
    if (g_diag_prop) {
        ibus_property_set_label(g_diag_prop, ibus_text_new_from_string(diag));
        ibus_engine_update_property((IBusEngine *)engine, g_diag_prop);
    }
    g_free(diag);
}

void hunmin_ibus_trace_first_key(void *engine, void *state, const hunmin_key_event *ev,
                                 int used) {
    if (!g_diag_first_key_pending || !used || ev->language_key) return;
    g_diag_first_key_pending = FALSE;
    hunmin_state *s = (hunmin_state *)state;
    const int after = hunmin_state_language(s);
    gchar *diag = g_strdup_printf(
        "first_key=base%d-id%d-used%d-after%s-preedit=%s",
        ev->base, ev->id, used,
        after == HUNMIN_LANGUAGE_LATIN ? "latin" : "hangul",
        hunmin_state_preedit(s));
    if (g_diag_prop) {
        ibus_property_set_label(g_diag_prop, ibus_text_new_from_string(diag));
        ibus_engine_update_property((IBusEngine *)engine, g_diag_prop);
    }
    g_free(diag);
}

void hunmin_ibus_trace_declined(unsigned int keyval, unsigned int state) {
    const hunmin_key_event ev = { .base = keyval, .id = HUNMIN_KEY_TEXT };
    HUNMIN_TRACE_MODE(-1); /* no state change follows a declined key */
    HUNMIN_TRACE_EVENT(&ev, 0, keyval, (state & IBUS_RELEASE_MASK) != 0);
}
