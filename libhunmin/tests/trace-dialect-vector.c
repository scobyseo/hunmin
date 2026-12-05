/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * trace-dialect-vector.c — render the shared trace-dialect vector.
 *
 * One expected set of bytes (tests/trace/dialect-vector.jsonl) that the one
 * C/C++ writer must produce, so the field set, its order and the escaper
 * cannot drift between the IBus, fcitx5 and TSF sinks (issue #374). The
 * frontends' own tests then assert only that they pass the right VALUES; the
 * bytes are asserted here, once.
 *
 * The scenario is fixed on purpose: a meta line with every field present, a
 * press with every optional event field, a declined key with none, a string
 * carrying all four escape kinds (quote, backslash, short form, control), and
 * a teardown flush.
 */
#include <stdio.h>

#include "trace_dialect.h"

int main(void) {
    hunmin_trace_meta meta = {
        .platform = "x11",
        .layout = "dubeolsik",
        .data = "/usr/share/hunmin",
        .case_label = "vector",
        .dialect = "personal-key",
        .started = "2026-12-04T00:00:00Z",
        .engine = "0123456789abcdef0123456789abcdef01234567",
        .source = "tests/golden/x.jsonl",
        .resumed = 1,
    };
    hunmin_trace_write_meta(stdout, &meta);

    hunmin_key_event press = {.base = 'd', .shift = 0, .mods = 0,
                              .id = HUNMIN_KEY_TEXT, .language_key = 0};
    hunmin_trace_event full = {
        .key = &press,
        .char_text = "d",
        .commit = "",
        .preedit = "ㅇ",
        .judged = "hangul",
        .mode = "hangul",
        .t_ms = 12,
        .has_raw = 1,
        .raw = 100,
        .consumed = 1,
    };
    hunmin_trace_write_event(stdout, &full);

    hunmin_key_event space = {.base = ' ', .shift = 0, .mods = 0,
                              .id = HUNMIN_KEY_TEXT, .language_key = 0};
    hunmin_trace_event declined = {
        .key = &space,
        .commit = "hello",
        .preedit = "",
        .judged = "latin",
        .mode = "latin",
        .t_ms = 42,
        .has_raw = 0,
        .consumed = 0,
    };
    hunmin_trace_write_event(stdout, &declined);

    /* Every escape kind in one field: quote, backslash, \n, \t, and a control
     * character that only \u00XX can write. */
    hunmin_key_event q = {.base = 'q', .shift = 0, .mods = 0,
                          .id = HUNMIN_KEY_TEXT, .language_key = 0};
    hunmin_trace_event nasty = {
        .key = &q,
        .char_text = "q",
        .commit = "a\"b\\c\nd\te\x01" "f",
        .preedit = "",
        .t_ms = -1,
        .consumed = 0,
    };
    hunmin_trace_write_event(stdout, &nasty);

    hunmin_trace_write_flush(stdout, "hello");
    return 0;
}
