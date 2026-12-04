/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * trace_dialect.h — the personal key log's ONE C/C++ writer.
 *
 * Four frontends used to render the same dialect, and each carried its own
 * copy of the field set, the order and the escaping; by 2026-12-04 three of
 * them had the same escaping bug (#359) and two readers carried workarounds
 * for their differences (issue #374). The Kotlin recorder is the one writer
 * for its language; this is the one for C and C++.
 *
 * The field set and its ORDER live in trace_dialect.c and nowhere else:
 *   meta:  platform, layout, latin_layout, data, case, dialect, started,
 *          engine, source, resumed                   (absent fields are skipped)
 *   event: in, char, commit, preedit, judged, mode, lang, t, raw, consumed
 *          (optional fields are skipped)
 * A field added here is added for every C/C++ producer at once; a field added
 * anywhere else is the duplication this file exists to remove.
 *
 * The escaping is an explicit complete table rather than cJSON. That is a
 * decision, recorded where the code is (the issue asked for it): the TSF TIP
 * links an engine archive whose MSVC DLL does not export cJSON_*, so a cJSON
 * trace build would work on two frontends and fail on the third. Measured
 * 2026-12-04: the 6-line escaper these replace escaped only `"` and `\`, and a
 * raw newline split one record into two unparseable lines. The table here is
 * the one the Android recorder already used: quote, backslash, \n, \r, \t and
 * every other control character as \u00XX.
 */
#ifndef HUNMIN_TRACE_DIALECT_H
#define HUNMIN_TRACE_DIALECT_H

#include <stdio.h>

#include "hunmin.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Meta fields. Every pointer may be NULL, which omits the field: an absent
 * value is honest, an empty string pretending to be a path is not. */
typedef struct hunmin_trace_meta {
    const char *platform;   /* x11 | win32 | android */
    const char *layout;      /* the hangul slot's id */
    const char *latin_layout; /* the latin slot's id (two-slot frontends) */
    const char *data;       /* the data directory the engine ran with */
    const char *case_label; /* rendered as "case" */
    const char *dialect;    /* "personal-key" */
    const char *started;    /* "<UTC ISO-8601>" */
    const char *engine;     /* HUNMIN_BUILD_ID: sha, <sha>-dirty, unknown */
    const char *source;     /* optional provenance */
    int resumed;            /* nonzero writes "resumed":true */
} hunmin_trace_meta;

/* One event. `commit` and `preedit` are always written (empty when none), so a
 * reader never has to distinguish "absent" from "nothing happened". */
typedef struct hunmin_trace_event {
    const hunmin_key_event *key;
    const char *char_text; /* optional adapter-chosen character */
    const char *commit;
    const char *preedit;
    const char *judged; /* "latin" | "hangul" | NULL */
    const char *mode;   /* "latin" | "hangul" | NULL */
    long long t_ms;     /* milliseconds since the log opened; < 0 = absent */
    int has_raw;        /* nonzero writes in.raw */
    unsigned int raw;   /* diagnostic raw platform value */
    int consumed;
} hunmin_trace_event;

/* Write `s` as a JSON string, quotes included. Never fails the input method:
 * an allocation-free loop, so there is no failure path. */
void hunmin_trace_write_string(FILE *f, const char *s);

/* Write the meta line, LF-terminated. */
void hunmin_trace_write_meta(FILE *f, const hunmin_trace_meta *m);

/* Write one event line, LF-terminated. A release is not an event: the caller
 * returns before calling this (the rule is the dialect's, docs/trace-spec.md). */
void hunmin_trace_write_event(FILE *f, const hunmin_trace_event *e);

/* Write a teardown flush line, LF-terminated. */
void hunmin_trace_write_flush(FILE *f, const char *text);

#ifdef __cplusplus
} /* extern "C" */
#endif

#endif /* HUNMIN_TRACE_DIALECT_H */
