/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * trace_session.h - the personal key log's session: the VALUES and the state
 * machine, one implementation for every C/C++ frontend (issue #374).
 *
 * The dialect has two halves and each has one home:
 *   - the BYTES: frontends/common/trace/trace_dialect.c (field set, order,
 *     escaping, the flush line);
 *   - the VALUES: this file (which layout/data/platform, the judgement the
 *     engine acted on, the layer's language, the session clock, the release
 *     rule, the once-per-process meta line).
 *
 * Why the second half is common too. Until 2026-12-05 each frontend carried its
 * own copy of it: IBus's copy was the complete one, and fcitx5's, TSF's and
 * Android's were subsets that had silently lost `judged`, `mode` and `t`. The
 * four then produced different information in the same format, which is what
 * makes one evaluation unable to compare them -- the whole point of the
 * dialect. A frontend now supplies only what only it knows: platform, the
 * resolved data directory, the layout id, the engine calls that yield the
 * judgement and the language, and a clock.
 *
 * Compiled only under -DHUNMIN_TRACE (each frontend adds it to its own target),
 * so a shipped binary has no sink, no fopen and no getenv on the key path.
 */
#ifndef HUNMIN_TRACE_SESSION_H
#define HUNMIN_TRACE_SESSION_H

#include <hunmin.h>

#ifdef __cplusplus
extern "C" {
#endif

/* An opaque session: one log file per process, opened on the first event. */
typedef struct hunmin_trace_session hunmin_trace_session;

/* What the frontend knows and the session cannot. Every string is copied or
 * read once at hunmin_trace_session_new(); the struct does not have to outlive
 * that call. A NULL string omits the field -- an absent value is honest. */
typedef struct hunmin_trace_origin {
    const char *platform;   /* "x11" | "win32" | "android" */
    const char *data;       /* the data directory the ENGINE READ (not an env
                             * var read a second time: a TIP host never sets
                             * HUNMIN_DATA_PATH, and the log must not name a
                             * directory the engine did not read) */
    const char *case_label; /* rendered as "case" */
    const char *dialect;    /* "personal-key" */
    const char *source;     /* optional provenance */
    int resumed;            /* nonzero writes "resumed":true */
    /* Monotonic session clock, milliseconds. NULL omits `t` -- the dialect
     * says the field is written when the sink has a clock, and a log without
     * one is still readable ("noticed and stopped" is weaker, not wrong). */
    long long (*now_ms)(void);
    /* Nonzero writes the diagnostic `in.raw` (IBus: HUNMIN_TRACE_RAW). NULL
     * never writes it: a platform without a raw key value has none to report. */
    int (*raw_enabled)(void);
} hunmin_trace_origin;

/* Allocate a session. It writes nothing until the first event, so a frontend
 * may create it at init and never produce a log. Never freed: the sink lives
 * as long as the process, like the file handle it owns. */
hunmin_trace_session *hunmin_trace_session_new(const hunmin_trace_origin *origin);

/* The layout id the frontend RESOLVED (not the one a stale setting named), for
 * `meta.layout`. Called before the first event; re-calling it updates nothing
 * once the meta line is written. */
void hunmin_trace_session_set_layout(hunmin_trace_session *s, const char *id);

/* The latin slot's id, where the frontend has one. `layout` alone answers
 * "which Hangul layout", and a capture that switched languages needs both to be
 * replayable -- `mode` says which produced each key (maintainer ruling,
 * 2026-12-05). */
void hunmin_trace_session_set_latin_layout(hunmin_trace_session *s, const char *id);

/* Per-key lifecycle: reset, then any of commit/preedit/judged/mode, then the
 * event. `commit` accumulates (a syllable unit commits more than once per key). */
void hunmin_trace_session_reset(hunmin_trace_session *s);
void hunmin_trace_session_commit(hunmin_trace_session *s, const char *text);
void hunmin_trace_session_preedit(hunmin_trace_session *s, const char *text);
/* HUNMIN_LANGUAGE_*, or -1 for "the engine judged nothing here". */
void hunmin_trace_session_judged(hunmin_trace_session *s, int language);
/* HUNMIN_LANGUAGE_* AFTER the key, or -1 when it is not known. */
void hunmin_trace_session_mode(hunmin_trace_session *s, int language);

/* One event line. A key RELEASE is not an event -- it composes nothing and
 * changes no state -- so `is_release` returns before the file is opened. That
 * rule is the dialect's (docs/trace-spec.md), and it is enforced here, the one
 * place a line is written, so no caller can reintroduce the second line per key
 * (measured 329 presses / 659 lines, issue #359). */
void hunmin_trace_session_event(hunmin_trace_session *s, const hunmin_key_event *ev,
                                int consumed, unsigned int raw, int is_release);

/* The teardown line `{"flush":"<text>"}` a frontend writes when it hands a word
 * over outside a key (fcitx5's commit point). It opens the sink if this is the
 * first call, so a log that never typed still has its meta line first. */
void hunmin_trace_session_flush(hunmin_trace_session *s, const char *text);

#ifdef __cplusplus
} /* extern "C" */
#endif

#endif /* HUNMIN_TRACE_SESSION_H */
