/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */
#ifndef HUNMIN_FCITX_LANGUAGEKEY_H_
#define HUNMIN_FCITX_LANGUAGEKEY_H_

#include <fcitx-utils/key.h>
#include <fcitx-utils/keysym.h>
#include <string>

namespace fcitx {

/* Which keys are 한/영 on this desktop (docs/SPEC-MODES.md §MODES-key-assignment, ruled
 * 2026-12-13, issue #375: the compound is built on the CONFIGURED key, not on
 * the fixed one).
 *
 * The store here is fcitx's own trigger list. The addon has no key setting of
 * its own -- that is what makes this frontend's half cheap -- and the trigger
 * list is exactly where the person already moved the language switch, so the
 * base and the single press cannot disagree on this platform.
 *
 * Only BARE entries are language keys:
 *
 *   Hangul                   a language key; the shipped default
 *   Zenkaku_Hankaku          a language key; the JIS keyboard's, also shipped
 *   Control+space            a shortcut, NOT the language key. Its Ctrl state
 *                            makes it a two-key gesture already, so "Ctrl + it"
 *                            would be Ctrl+Ctrl+space -- and claiming it would
 *                            take the desktop's own trigger away.
 *
 * MEASURED 2026-12-16 on fcitx5 5.1.19 (the first run of this code): taking
 * only the FIRST bare entry picks Zenkaku_Hankaku out of the shipped default
 * list and silently stops Ctrl+Hangul working, which is the behaviour the
 * fallback rule exists to keep. So every bare entry is a base, and the one the
 * row NAMES is chosen separately by configuredLanguageKey(): the lone Hangul
 * keysym first, because that is this IME's own key, and the other defaults are
 * furniture fcitx carries for every language.
 *
 * No bare entry (a person who removed Hangul from the list, or a build whose
 * defaults differ) answers the fixed key. That is the fallback the ruling keeps:
 * an install that configures nothing behaves exactly as before.
 *
 * Pure functions on purpose: the rule is asserted by tier D1 without a live
 * global config, and the adapter keeps the one call that reads fcitx's. */
inline KeyList configuredLanguageKeys(const KeyList &triggers) {
    const KeyStates ctrl(KeyState::Ctrl);
    const KeyStates alt(KeyState::Alt);
    const KeyStates super(KeyState::Super);
    const KeyStates shift(KeyState::Shift);
    KeyList keys;
    for (const Key &k : triggers) {
        const KeyStates states = k.states();
        const bool carriesState = bool(states & ctrl) || bool(states & alt) || bool(states & super) ||
                                  bool(states & shift);
        if (carriesState) {
            continue;
        }
        keys.push_back(k);
    }
    if (keys.empty()) {
        keys.push_back(Key(FcitxKey_Hangul));
    }
    return keys;
}

/* The one the settings row names. Hangul first: this IME is the Korean one, so
 * its own keysym is the key the person means, and the JIS entry that ships in
 * the same default list is not renamed away -- it still services the compound,
 * it is just not what the row advertises. */
inline Key configuredLanguageKey(const KeyList &triggers) {
    const KeyList keys = configuredLanguageKeys(triggers);
    for (const Key &k : keys) {
        if (k.sym() == FcitxKey_Hangul) {
            return k;
        }
    }
    return keys.front();
}

/* What the settings row calls that key (ReqMode13: what is written must be what
 * works, and the base half of the assignment is the platform's to name -- only
 * this side knows what its own key is called). The language keysyms and the
 * side-specific modifiers have the person's word for them, the same names the
 * other two frontends print; anything else is named the way fcitx names it, so a
 * row is never empty and never renames a key it does not know.
 *
 * Measured 2026-12-16 on fcitx5 5.1.19 (the first run of this code): a bare
 * `Alt_R` trigger prints `Alt_R` through Key::toString(), which is the keysym
 * name rather than the key's side -- the names below are why that does not reach
 * the dialog. */
inline std::string languageKeyName(const Key &key) {
    switch (key.sym()) {
    case FcitxKey_Hangul:
        return "한/영";
    case FcitxKey_Alt_R:
        return "오른쪽 Alt";
    case FcitxKey_Alt_L:
        return "왼쪽 Alt";
    case FcitxKey_Control_R:
        return "오른쪽 Ctrl";
    case FcitxKey_Control_L:
        return "왼쪽 Ctrl";
    case FcitxKey_Shift_R:
        return "오른쪽 Shift";
    case FcitxKey_Shift_L:
        return "왼쪽 Shift";
    default:
        return key.toString();
    }
}

} // namespace fcitx

#endif // HUNMIN_FCITX_LANGUAGEKEY_H_
