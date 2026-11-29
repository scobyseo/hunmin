/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * The one hint value every desktop frontend translates its own signal into,
 * and the one decision every desktop frontend asks of it (issue #343, R3 on
 * #333: the frontend owns the hint mode; the decision is a shared pure
 * function; no engine mode flag and no ABI change).
 *
 * This header is deliberately frontend-only. libhunmin never learns which
 * kind of editor has focus, and the bypass mechanism -- silent purge plus raw
 * key delivery -- stays in the fcitx5 / IBus / TSF adapters.
 */
#ifndef HUNMIN_EDITOR_HINT_H
#define HUNMIN_EDITOR_HINT_H

#ifdef __cplusplus
extern "C" {
#endif

typedef enum hunmin_editor_hint {
    HUNMIN_EDITOR_HINT_NONE = 0,
    /* A field that must receive the literal key stream and nothing else. */
    HUNMIN_EDITOR_HINT_PASSWORD,
    HUNMIN_EDITOR_HINT_SENSITIVE,
    HUNMIN_EDITOR_HINT_DISABLED,
    /* Signals carried for the common vocabulary. They do not bypass today;
     * any autoswitch policy for them is a separate ruling. */
    HUNMIN_EDITOR_HINT_NUMERIC,
    HUNMIN_EDITOR_HINT_PHONE,
    HUNMIN_EDITOR_HINT_EMAIL,
    HUNMIN_EDITOR_HINT_URL,
    HUNMIN_EDITOR_HINT_NAME,
    HUNMIN_EDITOR_HINT_DATE,
    HUNMIN_EDITOR_HINT_TIME,
    HUNMIN_EDITOR_HINT_MULTILINE,
    HUNMIN_EDITOR_HINT_TERMINAL
} hunmin_editor_hint;

/* The shared decision. Pure: no frontend object, no engine call, no state.
 * A secure or raw-editor field gets the key unchanged; everything else keeps
 * the ordinary composition path. */
static inline int hunmin_editor_hint_should_bypass_engine(hunmin_editor_hint hint) {
    return hint == HUNMIN_EDITOR_HINT_PASSWORD || hint == HUNMIN_EDITOR_HINT_SENSITIVE ||
           hint == HUNMIN_EDITOR_HINT_DISABLED;
}

#ifdef __cplusplus
}
#endif

#endif /* HUNMIN_EDITOR_HINT_H */
