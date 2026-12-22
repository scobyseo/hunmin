/*
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * Issue #352 (KP19): where a 한/영 toggle came from.
 *
 * The mode change and its feedback are separate decisions. Every origin still
 * flips both language slots and refreshes the keypad and the strip; only the
 * transient toast is conditional. Keeping the answer in this table means a new
 * UI surface has to name its origin at the call site, rather than inheriting a
 * default that might steal window focus from the editor.
 *
 * See docs/SPEC-ANDROID-KEYPAD.md#§KP19 for the requirement and the ruling.
 */
package org.hunmin.ime

enum class ModeToggleOrigin {
    HARDWARE_KEY,
    AUTOMATIC_JUDGEMENT,
    CANDIDATE_SELECTION,
    UI;

    /** Whether this origin still shows the one-line mode toast. Candidate
     *  selection is UI-originated under KP19 (#482 §5.2): its mode change
     *  suppresses the toast/Activity launch. */
    val showModeToast: Boolean
        get() = this == HARDWARE_KEY || this == AUTOMATIC_JUDGEMENT
}
