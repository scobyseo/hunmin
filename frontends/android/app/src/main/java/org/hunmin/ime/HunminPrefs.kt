/*
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * HunminPrefs — the one file and the keys shared by the IME service and the
 * settings screen.
 *
 * The automatic-switch value is the engine's (docs/SPEC-MODES.md §ReqMode13), and
 * the service records only the read-back so the next editor's fresh layer can
 * be given the same answer. The system settings screen writes that same
 * read-back; a second literal here would be a second home for a value two
 * processes already have to agree about.
 */
package org.hunmin.ime

internal object HunminPrefs {
    const val FILE = "hunmin"

    /** The last read-back of the engine's `autoswitch` option. */
    const val AUTOSWITCH = "autoswitch"

    /** KP14: the long swipe-left delete unit (DeleteUnit.pref). */
    const val SWIPE_LEFT_DELETE = "swipe_left_delete"

    /** #312: the long-press hold timeout in ms (configurable, default 200). */
    const val LONG_PRESS_TIMEOUT = "long_press_timeout_ms"
    /** KP24: the palm margin at each display edge, as a percent of the width
     *  (EdgeMargin.percent). 0 is a legal choice: no margin, the picture's
     *  edge-to-edge grid. */
    const val KEYPAD_EDGE_MARGIN = "keypad_edge_margin"

    /** FE25 opt-in runtime switch for the candidate suggestion record (default OFF;
     *  also gated by the build-time HunminSuggestionBuildFlag). */
    const val SUGGESTION_RECORD_ENABLED = "suggestion_record_enabled"

    /** KP28: learned touch-offset correction opt-out (default ON; off stops
     *  learning and applying and leaves static hit boxes in force). */
    const val TOUCH_CORRECTION_ENABLED = "touch_correction_enabled"

    /** KP28: app-private aggregate model (schema JSON; counts/means only —
     *  never raw points, typed text or candidates). */
    const val TOUCH_CORRECTION_MODEL = "touch_correction_model"
}
