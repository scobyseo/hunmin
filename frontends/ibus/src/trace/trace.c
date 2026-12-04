/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */
#include "trace.h"

#include "hunmin-build-id.h"
#include "trace_dialect.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* T2-1's personal key log for the IBus frontend: the same dialect fcitx5,
 * Android and TSF emit (docs/trace-spec.md §"Personal key log"). This lives
 * in its own directory and is compiled only under HUNMIN_TRACE, so it is
 * measurement infrastructure, not adapter logic: a shipped engine has no
 * sink, and the 700-line thin-adapter budget counts only the shipped files. */
static FILE *sink;
static char commit_buf[512];
static char preedit_buf[512];
/* The judgement the engine acted on for the key being traced: -1 none, else
 * HUNMIN_LANGUAGE_*. Set between HUNMIN_TRACE_RESET() and HUNMIN_TRACE_EVENT()
 * by the key path, so one line = one key = at most one rewrite. */
static int judged_lang = -1;
/* The layer's language AFTER the traced key (HUNMIN_LANGUAGE_*), -1 = unknown.
 * Preedit + mode is what makes a "도깨비" readable: the same text rendered by
 * the other language is the flip. */
static int mode_lang = -1;
/* Milliseconds since the log opened. "Noticed and stopped" (a long gap before a
 * repair) is only visible with a clock, and telling a typo from a repair needs
 * it — docs/trace-spec.md §"Personal key log". */
static long long opened_ms = -1;
/* The engine tells us the layout it actually resolved (not the requested env
 * id, which may have failed to load). The meta line is written on the first
 * key, after init, so this is always populated for a real run. */
static char layout_buf[64] = "";

static long long now_ms(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0;
    return (long long)ts.tv_sec * 1000LL + (long long)(ts.tv_nsec / 1000000);
}

void hunmin_ibus_trace_set_layout(const char *id) {
    snprintf(layout_buf, sizeof layout_buf, "%s", id ? id : "");
}

static FILE *trace_sink(void) {
    if (!sink) {
        const char *path = getenv("HUNMIN_TRACE_OUT");
        sink = (path && *path) ? fopen(path, "a") : stderr;
        opened_ms = now_ms();
        char started[32] = "";
        const time_t wall = time(NULL);
        struct tm tm_utc;
        if (gmtime_r(&wall, &tm_utc) != NULL)
            strftime(started, sizeof started, "%Y-%m-%dT%H:%M:%SZ", &tm_utc);
        /* Which DATA this log was produced with. A replay of the same keys is
         * only faithful against the same layouts and dictionary: the dev lib
         * defaults to its own install prefix and the packaged one to
         * /usr/share/hunmin, and the two files differ (measured 2026-11-28:
         * 18 flips in the log, 229 in a replay that read the checkout's data).
         * An absent value is omitted, never written as an empty string. */
        const char *data_env = getenv("HUNMIN_DATA_PATH");
        /* The field set and its order live in trace_dialect.c, once for every
         * C/C++ producer (issue #374). `engine` is the build-time revision
         * (docs/trace-spec.md `meta.engine`), because a log analysed days
         * later next to another build's log must say which is which. */
        hunmin_trace_meta meta = {
            .platform = "x11",
            .layout = layout_buf,
            .data = (data_env && *data_env) ? data_env : NULL,
            .case_label = "personal",
            .dialect = "personal-key",
            .started = started,
            .engine = HUNMIN_BUILD_ID,
            .source = NULL,
            .resumed = 0,
        };
        hunmin_trace_write_meta(sink, &meta);
        fflush(sink);
    }
    return sink;
}

void hunmin_ibus_trace_reset(void) {
    commit_buf[0] = preedit_buf[0] = '\0';
    judged_lang = -1;
}

void hunmin_ibus_trace_commit(const char *text) {
    size_t used = strlen(commit_buf);
    if (text && *text && used + 1 < sizeof commit_buf)
        snprintf(commit_buf + used, sizeof commit_buf - used, "%s", text);
}

void hunmin_ibus_trace_preedit(const char *text) {
    snprintf(preedit_buf, sizeof preedit_buf, "%s", text ? text : "");
}

void hunmin_ibus_trace_judged(int language) {
    judged_lang = language;
}

void hunmin_ibus_trace_mode(int language) {
    mode_lang = language;
}

void hunmin_ibus_trace_event(const hunmin_key_event *ev, int consumed, unsigned int raw,
                             int is_release) {
    /* One line per key PRESS (docs/trace-spec.md §"Personal key log"). IBus
     * delivers a release for every press and the release branch reaches the
     * sink through declined(); a release composes nothing and changes no
     * state, so it is not an event. Guarded here, before the sink is opened,
     * because "one line per press" is the dialect's rule and this is the one
     * place a line is written -- a caller cannot reintroduce the second line
     * per key (measured 329 presses / 659 lines, issue #359). */
    if (is_release) return;
    FILE *f = trace_sink();
    /* The rewrite, spelled the way hunmin-sim's --judge --trace spells it, so a
     * reader (and tools/gen-conformance.py's consumer) needs one vocabulary. */
    const char *judged = judged_lang < 0 ? NULL
                         : judged_lang == HUNMIN_LANGUAGE_LATIN ? "latin" : "hangul";
    const char *mode = mode_lang < 0 ? NULL
                       : mode_lang == HUNMIN_LANGUAGE_LATIN ? "latin" : "hangul";
    /* Diagnostic-only raw IBus keyval: base is 0 for every unmapped key, so
     * without this a Hangul press and a Right Alt press are indistinguishable
     * in the log. Off unless HUNMIN_TRACE_RAW is set. */
    hunmin_trace_event e = {
        .key = ev,
        .char_text = NULL,
        .commit = commit_buf,
        .preedit = preedit_buf,
        .judged = judged,
        .mode = mode,
        .t_ms = opened_ms >= 0 ? now_ms() - opened_ms : -1,
        .has_raw = getenv("HUNMIN_TRACE_RAW") != NULL,
        .raw = raw,
        .consumed = consumed,
    };
    /* `lang` (the Han/Eng key) is read from ev->language_key by the writer: it
     * is CONSUMED, so a reader that segmented words by `consumed` would glue it
     * onto the next word (docs/MODES-MEASUREMENT.md §1.6). */
    hunmin_trace_write_event(f, &e);
    fflush(f);
}
