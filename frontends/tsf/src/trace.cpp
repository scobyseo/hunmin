/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * trace.cpp - the TIP's personal key-log sink: the VALUES, not the bytes.
 *
 * Every line is rendered by frontends/common/trace/trace_dialect.c; this file
 * only fills its structs (see trace.h for why that split is the point). The
 * two values the TIP once got wrong are here:
 *
 *   `data`  - read from HUNMIN_DATA_PATH, an engine variable no TIP host sets;
 *             the TIP's own source is HUNMIN_DATA_DIR / <module>\data. So a
 *             real capture carried NO `data` and tools/personal-log-check.py
 *             refused the log ("meta lacks data", measured 2026-12-05). It now
 *             asks hunmin_tsf_data_dir(), the same resolution the engine runs,
 *             so the log cannot name a directory the engine did not read.
 *   `layout`- was the literal "", so the id the engine resolved never reached
 *             the log. hunmin_tsf_trace_set_layout() is fed by
 *             ApplyConfigStore(), the same place the engine's slots resolve.
 */
#include "trace.h"

#include "datadir.h" /* hunmin_tsf_data_dir: the directory the engine read */
#include "hunmin-build-id.h"
#include "trace_dialect.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>

namespace {

/* The resolved hangul-slot id, written by the service before the sink opens
 * (the meta line is written once, on the first event). */
char layoutBuf[64] = "";

FILE *traceSink() {
    static FILE *sink = nullptr;
    static bool opened = false;
    if (!opened) {
        opened = true;
        const char *path = getenv("HUNMIN_TRACE_OUT");
        sink = (path && *path) ? fopen(path, "a") : nullptr;
        if (!sink)
            sink = stderr;
        char started[32] = "";
        const std::time_t wall = std::time(nullptr);
        if (const std::tm *tm_utc = std::gmtime(&wall))
            std::strftime(started, sizeof started, "%Y-%m-%dT%H:%M:%SZ", tm_utc);
        /* The directory the engine actually read, not an environment variable
         * that a TIP host does not set. Empty means "none was found", which
         * omits the field rather than inventing one. */
        char dataDir[2048] = "";
        hunmin_tsf_data_dir(dataDir, sizeof dataDir);
        hunmin_trace_meta meta{};
        meta.platform = "win32";
        meta.layout = layoutBuf;
        meta.data = dataDir[0] ? dataDir : nullptr;
        meta.case_label = "personal";
        meta.dialect = "personal-key";
        meta.started = started;
        meta.engine = HUNMIN_BUILD_ID;
        hunmin_trace_write_meta(sink, &meta);
        fflush(sink);
    }
    return sink;
}

} // namespace

void hunmin_tsf_trace_set_layout(const char *id) {
    std::snprintf(layoutBuf, sizeof layoutBuf, "%s", id ? id : "");
}

void hunmin_tsf_trace_event(const hunmin_key_event *ev, const char *commit, const char *preedit, int consumed) {
    FILE *f = traceSink();
    hunmin_trace_event e{};
    e.key = ev;
    e.commit = commit ? commit : "";
    e.preedit = preedit ? preedit : "";
    e.t_ms = -1; /* the TIP has no session clock: `t` is omitted, not faked */
    e.consumed = consumed ? 1 : 0;
    hunmin_trace_write_event(f, &e);
    fflush(f);
}
