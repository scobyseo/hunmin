/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * trace_session.c - the personal key log's session: the values and the state.
 * See trace_session.h for why this is common code and trace_dialect.c for the
 * bytes (this file writes none of them itself).
 */
#include "trace_session.h"

#include "hunmin-build-id.h"
#include "trace_dialect.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* The origin's strings are COPIED in, not pointed at: a frontend builds its
 * origin on the stack (a resolved data path is a local buffer), and the session
 * outlives it. Measured 2026-12-05: the TIP's data path was a stack buffer, and
 * the meta line carried the stack's next occupant instead of the directory. */
struct hunmin_trace_session {
    hunmin_trace_origin origin;
    char platform_buf[32];
    char data_buf[2048];
    char case_buf[64];
    char dialect_buf[32];
    char source_buf[512];
    FILE *sink; /* non-NULL once the file (or stderr) is chosen: ISA opened */
    long long opened_ms;
    char commit_buf[512];
    char preedit_buf[512];
    int judged_lang; /* -1 none, else HUNMIN_LANGUAGE_* */
    int mode_lang;   /* -1 unknown, else HUNMIN_LANGUAGE_* */
    char layout_buf[64];
    char latin_layout_buf[64];
};

/* "<UTC ISO-8601>", the dialect's `started`. gmtime_r is POSIX, gmtime_s is
 * MSVC's; both write the same string. */
static void utc_now(char *out, size_t cap) {
    const time_t wall = time(NULL);
    struct tm tm_utc;
    int ok = 0;
#if defined(_WIN32)
    ok = gmtime_s(&tm_utc, &wall) == 0;
#else
    ok = gmtime_r(&wall, &tm_utc) != NULL;
#endif
    if (ok)
        strftime(out, cap, "%Y-%m-%dT%H:%M:%SZ", &tm_utc);
    else
        out[0] = '\0';
}

static FILE *trace_sink(hunmin_trace_session *s) {
    if (!s->sink) {
        const char *path = getenv("HUNMIN_TRACE_OUT");
        s->sink = (path && *path) ? fopen(path, "a") : stderr;
        /* A path that cannot be opened must not take the input method down:
         * fall back to stderr, the way the fcitx5 and TSF sinks already did
         * (the IBus sink had no guard, and a failed fopen left a NULL FILE). */
        if (!s->sink)
            s->sink = stderr;
        s->opened_ms = s->origin.now_ms ? s->origin.now_ms() : -1;
        char started[32] = "";
        utc_now(started, sizeof started);
        hunmin_trace_meta meta = {
            .platform = s->origin.platform,
            .layout = s->layout_buf,
            .latin_layout = s->latin_layout_buf,
            .data = s->origin.data,
            .case_label = s->origin.case_label,
            .dialect = s->origin.dialect,
            .started = started,
            .engine = HUNMIN_BUILD_ID,
            .source = s->origin.source,
            .resumed = s->origin.resumed,
        };
        hunmin_trace_write_meta(s->sink, &meta);
        fflush(s->sink);
    }
    return s->sink;
}

/* An absent value stays absent (NULL), never an empty string pretending to be
 * one -- the dialect's rule for every optional field. */
static const char *copy_in(char *dst, size_t cap, const char *src) {
    if (!src || !*src)
        return NULL;
    snprintf(dst, cap, "%s", src);
    return dst;
}

hunmin_trace_session *hunmin_trace_session_new(const hunmin_trace_origin *origin) {
    hunmin_trace_session *s = calloc(1, sizeof *s);
    if (!s)
        return NULL;
    if (origin) {
        s->origin = *origin;
        s->origin.platform = copy_in(s->platform_buf, sizeof s->platform_buf, origin->platform);
        s->origin.data = copy_in(s->data_buf, sizeof s->data_buf, origin->data);
        s->origin.case_label = copy_in(s->case_buf, sizeof s->case_buf, origin->case_label);
        s->origin.dialect = copy_in(s->dialect_buf, sizeof s->dialect_buf, origin->dialect);
        s->origin.source = copy_in(s->source_buf, sizeof s->source_buf, origin->source);
    }
    s->judged_lang = -1;
    s->mode_lang = -1;
    s->opened_ms = -1;
    return s;
}

void hunmin_trace_session_set_layout(hunmin_trace_session *s, const char *id) {
    if (!s)
        return;
    snprintf(s->layout_buf, sizeof s->layout_buf, "%s", id ? id : "");
}

void hunmin_trace_session_set_latin_layout(hunmin_trace_session *s, const char *id) {
    if (!s)
        return;
    snprintf(s->latin_layout_buf, sizeof s->latin_layout_buf, "%s", id ? id : "");
}

void hunmin_trace_session_reset(hunmin_trace_session *s) {
    if (!s)
        return;
    s->commit_buf[0] = s->preedit_buf[0] = '\0';
    s->judged_lang = -1;
    s->mode_lang = -1;
}

void hunmin_trace_session_commit(hunmin_trace_session *s, const char *text) {
    if (!s)
        return;
    const size_t used = strlen(s->commit_buf);
    if (text && *text && used + 1 < sizeof s->commit_buf)
        snprintf(s->commit_buf + used, sizeof s->commit_buf - used, "%s", text);
}

void hunmin_trace_session_preedit(hunmin_trace_session *s, const char *text) {
    if (!s)
        return;
    snprintf(s->preedit_buf, sizeof s->preedit_buf, "%s", text ? text : "");
}

void hunmin_trace_session_judged(hunmin_trace_session *s, int language) {
    if (s)
        s->judged_lang = language;
}

void hunmin_trace_session_mode(hunmin_trace_session *s, int language) {
    if (s)
        s->mode_lang = language;
}

/* The dialect's vocabulary for a language: one spelling for `judged`, `mode`
 * and every reader (modes-metrics.py's own words). */
static const char *language_word(int language) {
    if (language < 0)
        return NULL;
    return language == HUNMIN_LANGUAGE_LATIN ? "latin" : "hangul";
}

void hunmin_trace_session_flush(hunmin_trace_session *s, const char *text) {
    if (!s)
        return;
    FILE *f = trace_sink(s);
    hunmin_trace_write_flush(f, text);
    fflush(f);
}

void hunmin_trace_session_event(hunmin_trace_session *s, const hunmin_key_event *ev,
                                int consumed, unsigned int raw, int is_release) {
    if (!s)
        return;
    if (is_release)
        return;
    FILE *f = trace_sink(s);
    hunmin_trace_event e = {
        .key = ev,
        .char_text = NULL,
        .commit = s->commit_buf,
        .preedit = s->preedit_buf,
        .judged = language_word(s->judged_lang),
        .mode = language_word(s->mode_lang),
        .t_ms = (s->opened_ms >= 0 && s->origin.now_ms) ? s->origin.now_ms() - s->opened_ms : -1,
        .has_raw = s->origin.raw_enabled ? s->origin.raw_enabled() : 0,
        .raw = raw,
        .consumed = consumed,
    };
    /* `lang` (the Han/Eng key) is read from ev->language_key by the writer: it is
     * CONSUMED, so a reader that segmented words by `consumed` would glue it onto
     * the next word (docs/MODES-MEASUREMENT.md §1.6). */
    hunmin_trace_write_event(f, &e);
    fflush(f);
}
