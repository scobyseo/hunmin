/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * fcitx_trace.cpp - the fcitx5 adapter's half of the opt-in personal key log.
 * The shared session state machine, meta line and release rule live in
 * frontends/common/trace/trace_session.c; this file adds only the platform
 * origin (x11), the data-directory answer and the monotonic clock.
 */
#include "fcitx_trace.h"

#include "trace_session.h"

#include <chrono>
#include <cstdlib>
#include <cstring>

namespace {

long long steady_now_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

const char *resolved_data_dir() {
    const char *env = std::getenv("HUNMIN_DATA_PATH");
    if (env && *env) return env;
    return HUNMIN_DEFAULT_DATA_DIR;
}

hunmin_trace_session *trace_session() {
    static hunmin_trace_session *session = nullptr;
    if (!session) {
        hunmin_trace_origin origin{};
        origin.platform = "x11";
        origin.data = resolved_data_dir();
        origin.case_label = "personal";
        origin.dialect = "personal-key";
        origin.now_ms = steady_now_ms;
        session = hunmin_trace_session_new(&origin);
    }
    return session;
}

} // namespace

void hunmin_fcitx_trace_set_layout(const hunmin_buffered_preedit *layer,
                                   const char *latin) {
    hunmin_trace_session_set_layout(
        trace_session(), layer ? hunmin_buffered_preedit_layout_id(layer) : "");
    hunmin_trace_session_set_latin_layout(trace_session(), latin ? latin : "");
}

void hunmin_fcitx_trace_reset(void) { hunmin_trace_session_reset(trace_session()); }

void hunmin_fcitx_trace_judged(int judged) {
    hunmin_trace_session_judged(trace_session(), judged);
}

void hunmin_fcitx_trace_flush(const char *shown) {
    hunmin_trace_session_flush(trace_session(), shown ? shown : "");
}

void hunmin_fcitx_trace_key(const hunmin_key_event *ev,
                            const hunmin_buffered_preedit *layer,
                            const char *commit, const char *preedit, int consumed) {
    hunmin_trace_session_mode(
        trace_session(), layer ? hunmin_buffered_preedit_language(layer) : -1);
    hunmin_trace_session_commit(trace_session(), commit ? commit : "");
    hunmin_trace_session_preedit(trace_session(), preedit ? preedit : "");
    hunmin_trace_session_event(trace_session(), ev, consumed ? 1 : 0, 0, 0);
}

void hunmin_fcitx_trace_raw(unsigned int base, int consumed,
                            const hunmin_buffered_preedit *layer) {
    hunmin_key_event ev{};
    ev.base = base;
    ev.id = HUNMIN_KEY_TEXT;
    hunmin_fcitx_trace_key(&ev, layer, "", "", consumed);
}
