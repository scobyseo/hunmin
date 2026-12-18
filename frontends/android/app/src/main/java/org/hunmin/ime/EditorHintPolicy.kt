/*
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * EditorHintPolicy — the SHARED decision for editor-provided input hints
 * (issue #333, HINT-engine-role ruled A1 2026-11-29).
 *
 * Ruling (maintainer, 2026-11-29): the frontend owns the hint mode, and the
 * DECISION LOGIC is shared code. Every frontend reads its own platform signal
 * and maps it to [EditorHint]; this one pure function answers the only
 * question the engine cares about — must the key bypass composition and
 * judgement? — and each frontend implements the bypass with its own platform
 * mechanism. No engine option, no ABI symbol, no judgement rule was added: in
 * a hint that bypasses, the engine never sees a key, so ReqMode3's single rule
 * is untouched by construction.
 *
 * All hint values are chosen (not inferred) by the frontend from its own
 * source: Android's EditorInfo.inputType, fcitx5's CapabilityFlag bits,
 * IBus's set-content-type purpose/hints, TSF's ITfInputScope values. Nothing
 * here imports an Android or Windows type; that is why the same file can be
 * compiled into all three frontends.
 */
package org.hunmin.ime

/**
 * The editor's hint, normalised across frontends. [PLAIN] is the fail-open
 * default: an unknown or contradictory signal must leave composition alone
 * (the same rule the Android secure guard uses for TYPE_NULL).
 */
enum class EditorHint {
    PLAIN,
    PASSWORD,
    NUMERIC,
    PHONE,
    DATETIME,
    EMAIL,
    URI,
    /** The editor asked for raw keys (Android TYPE_NULL, fcitx5 Disable). */
    RAW,
}

/**
 * The one shared policy (pure, no platform dependency): does this hint require
 * raw delivery — no Hangul composition and no language judgement?
 *
 * [PASSWORD] and [RAW] bypass. [NUMERIC]/[PHONE]/[DATETIME] do NOT bypass on
 * their own: the keypad's numeric page already commits digits and symbols
 * directly through the app-read path (KP11), while hardware keys keep the
 * normal engine path (KP17's surface independence). Email/URI stay on the
 * normal path until a separate ruling changes the judgement's evidence model.
 */
fun bypassComposition(hint: EditorHint): Boolean =
    hint == EditorHint.PASSWORD || hint == EditorHint.RAW
