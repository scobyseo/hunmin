/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * editor_hint.h — the ONE frontend-shared editor-hint contract (HINT-engine-role on #333).
 *
 * Direction: frontends -> libhunmin. Each frontend reads its own platform
 * signal (Android EditorInfo, fcitx5 CapabilityFlag, IBus purpose/hints, TSF
 * InputScope) and translates it into one of these values. The pure decision
 * lives HERE, in the core include tree; the mechanism that bypasses
 * composition stays in the frontend. No platform type appears below, no
 * engine state is added, and no ABI symbol is exported: this is a header-only
 * contract, and only `hunmin.h` is installed by the package.
 *
 * The enum is the union of the values the desktop lanes carried before the
 * consolidation (#343's frontend/common header and #344's libhunmin header).
 * PRIVATE and SENSITIVE are deliberately DIFFERENT: TSF's IS_PRIVATE was
 * measured as reported-but-not-a-password in #344's test, while fcitx5's
 * CapabilityFlag::Sensitive bypasses today. Merging them would change TSF
 * behavior; that is a maintainer ruling, not a refactor detail.
 */
#ifndef HUNMIN_EDITOR_HINT_H_
#define HUNMIN_EDITOR_HINT_H_

#ifdef __cplusplus
extern "C" {
#endif

typedef enum hunmin_editor_hint {
    HUNMIN_EDITOR_HINT_NONE = 0, /* no hint reported: today's behavior */
    /* Fields that must receive the literal key stream and nothing else. */
    HUNMIN_EDITOR_HINT_PASSWORD,
    HUNMIN_EDITOR_HINT_SENSITIVE,
    HUNMIN_EDITOR_HINT_DISABLED,
    /* Ordinary modes: carried in the vocabulary, no bypass today. Any
     * autoswitch policy for them is a separate ruling (#333 §9 HINT-email-uri-judgement). */
    HUNMIN_EDITOR_HINT_NUMERIC,
    HUNMIN_EDITOR_HINT_PHONE,
    HUNMIN_EDITOR_HINT_EMAIL,
    HUNMIN_EDITOR_HINT_URL,
    HUNMIN_EDITOR_HINT_NAME,
    HUNMIN_EDITOR_HINT_DATE,
    HUNMIN_EDITOR_HINT_TIME,
    HUNMIN_EDITOR_HINT_MULTILINE,
    HUNMIN_EDITOR_HINT_TERMINAL,
    HUNMIN_EDITOR_HINT_SEARCH,
    /* Reported but NOT a password decision (TSF IS_PRIVATE, #344). */
    HUNMIN_EDITOR_HINT_PRIVATE
} hunmin_editor_hint;

/* The one shared decision. Pure: no frontend object, no engine call, no state.
 * A secure or raw-editor field gets the key unchanged; everything else keeps
 * the ordinary composition path. */
static inline int hunmin_editor_hint_should_bypass_engine(hunmin_editor_hint hint) {
    return hint == HUNMIN_EDITOR_HINT_PASSWORD ||
           hint == HUNMIN_EDITOR_HINT_SENSITIVE ||
           hint == HUNMIN_EDITOR_HINT_DISABLED;
}

#ifdef __cplusplus
} /* extern "C" */
#endif

#endif /* HUNMIN_EDITOR_HINT_H_ */
