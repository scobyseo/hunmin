/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * editor_hint.h - the FRONTEND-SHARED editor-hint policy (issue #344).
 *
 * Each frontend reads its own platform signal (Android EditorInfo, fcitx5 /
 * IBus capabilities, Windows TSF InputScope) and maps it to one of these
 * values. The decision logic is this one pure function; the mechanism that
 * bypasses composition stays in the frontend. Ruling: issue #333 §9 R3,
 * maintainer 2026-11-29 -- "the frontend owns the hint mode; the DECISION
 * LOGIC is shared as a pure function across frontends; no engine mode flag,
 * no ABI change."
 *
 * Header-only and C-compatible: no engine symbol is added, so the ABI list
 * (libhunmin/tests/abi/symbols.txt) is unchanged.
 */
#ifndef HUNMIN_EDITOR_HINT_H_
#define HUNMIN_EDITOR_HINT_H_

#ifdef __cplusplus
extern "C" {
#endif

typedef enum hunmin_editor_hint {
    HUNMIN_EDITOR_HINT_DEFAULT = 0, /* no hint reported: today's behaviour */
    HUNMIN_EDITOR_HINT_TEXT,
    HUNMIN_EDITOR_HINT_PASSWORD, /* secure field: no composition, no judgement */
    HUNMIN_EDITOR_HINT_NUMERIC,
    HUNMIN_EDITOR_HINT_PHONE,
    HUNMIN_EDITOR_HINT_EMAIL,
    HUNMIN_EDITOR_HINT_URL,
    HUNMIN_EDITOR_HINT_DATETIME,
    HUNMIN_EDITOR_HINT_SEARCH,
    HUNMIN_EDITOR_HINT_PRIVATE
} hunmin_editor_hint;

/* The whole shared policy for the first ship. Fail open: only a field the
 * platform explicitly calls a password (or a secure PIN variant) bypasses
 * the engine. Autoswitch policy for URL/email/numeric is a separate open
 * question (#333 §9 R5) and is deliberately NOT decided here. */
static inline int hunmin_editor_hint_should_bypass(hunmin_editor_hint hint) {
    return hint == HUNMIN_EDITOR_HINT_PASSWORD ? 1 : 0;
}

#ifdef __cplusplus
} /* extern "C" */
#endif

#endif /* HUNMIN_EDITOR_HINT_H_ */
