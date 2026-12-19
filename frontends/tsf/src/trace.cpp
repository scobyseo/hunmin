/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * trace.cpp - the TIP's half of the personal key log: the platform, the data
 * directory, the layout the engine resolved, a monotonic clock, and the place
 * the judgement is handed over. The log's format, values and release rule are
 * common code (frontends/common/trace/trace_session.c, issue #374); see trace.h
 * for why that split is the point.
 *
 * The two values the TIP once got wrong, both measured 2026-12-05:
 *   `data`  - read from HUNMIN_DATA_PATH, an engine variable no TIP host sets;
 *             the TIP's own source is HUNMIN_DATA_DIR / <module>\data. A real
 *             capture carried no `data`, so tools/personal-log-check.py refused
 *             the log ("meta lacks data"). It now asks hunmin_tsf_data_dir(),
 *             the resolution the engine itself runs.
 *   `layout`- was the literal "", so the id the engine resolved never reached
 *             the log. ApplyConfigStore() feeds it.
 */
#include "trace.h"

#include "datadir.h" /* hunmin_tsf_data_dir: the directory the engine read */
#include "trace_session.h"

#include <windows.h>

/* Milliseconds from a monotonic source. GetTickCount64 never goes backwards and
 * has no epoch, which is exactly what `t` needs: the delta from the log's first
 * line, not a wall clock. */
static long long tsf_now_ms(void) { return (long long)GetTickCount64(); }

static hunmin_trace_session *session(void) {
    static hunmin_trace_session *s = NULL;
    if (!s) {
        /* The directory the engine actually read, not an environment variable a
         * TIP host does not set. Empty means "none was found", which omits the
         * field rather than inventing one. */
        char data_dir[2048] = "";
        hunmin_tsf_data_dir(data_dir, sizeof data_dir);
        /* C++17: member assignment, not a designated initializer (the TIP builds
         * with /std:c++17). */
        hunmin_trace_origin origin{};
        origin.platform = "win32";
        origin.data = data_dir[0] ? data_dir : NULL;
        origin.case_label = "personal";
        origin.dialect = "personal-key";
        origin.source = NULL;
        origin.resumed = 0;
        origin.now_ms = tsf_now_ms;
        origin.raw_enabled = NULL; /* the TIP has no raw key value to report */
        s = hunmin_trace_session_new(&origin);
    }
    return s;
}

void hunmin_tsf_trace_set_layout(const char *id) { hunmin_trace_session_set_layout(session(), id); }

void hunmin_tsf_trace_set_latin_layout(const char *id) {
    hunmin_trace_session_set_latin_layout(session(), id);
}

void hunmin_tsf_trace_reset(void) { hunmin_trace_session_reset(session()); }

void hunmin_tsf_trace_judged(int language) { hunmin_trace_session_judged(session(), language); }

void hunmin_tsf_trace_mode(int language) { hunmin_trace_session_mode(session(), language); }

void hunmin_tsf_trace_event(const hunmin_key_event *ev, const char *commit, const char *preedit, int consumed) {
    hunmin_trace_session_commit(session(), commit);
    hunmin_trace_session_preedit(session(), preedit);
    hunmin_trace_session_event(session(), ev, consumed, 0, 0);
}

void hunmin_tsf_trace_passthrough(const hunmin_key_event *ev, const char *commit) {
    hunmin_trace_session_reset(session());
    hunmin_trace_session_mode(session(), HUNMIN_LANGUAGE_LATIN);
    hunmin_trace_session_commit(session(), commit);
    hunmin_trace_session_preedit(session(), "");
    hunmin_trace_session_event(session(), ev, 0, 0, 0);
}
