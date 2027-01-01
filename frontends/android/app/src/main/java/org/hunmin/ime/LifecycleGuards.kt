/*
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * LifecycleGuards — pure origin guards for asynchronous results that cross a
 * lifecycle boundary (FE8 2027-01-01 amendment, FE23 identity amendment).
 *
 * Android delivers voice results and Hanja overlay selections asynchronously.
 * Both must be bound to the editor/session that started them and dropped when
 * focus or the active editor changes before the result arrives. Keeping the
 * comparison here makes the decision testable without an Android service.
 */
package org.hunmin.ime

/**
 * The active editor and input connection a voice attempt started on.
 *
 * [sessionToken] identifies one live EditorSession (a parked session keeps its
 * token on return, a fresh session gets a new one), [key] carries the EditorKey
 * tuple, and [connection] is the exact InputConnection object that was active
 * when production started (FE8: equality of the field surface alone is not
 * enough to authorize delivery to a different document).
 */
internal data class VoiceOrigin(
    val sessionToken: Long,
    val key: EditorKey?,
    val connection: Any?,
) {
    /** True only for the same live session, key tuple and InputConnection. */
    fun matches(sessionToken: Long?, key: EditorKey?, connection: Any?): Boolean =
        this.sessionToken != 0L &&
            this.key != null &&
            this.connection != null &&
            this.sessionToken == sessionToken &&
            this.key == key &&
            this.connection === connection
}

/**
 * Origin token carried through the Hanja overlay intent and back on every
 * broadcast: the editor session that opened the dialog and the conversion
 * round token for the conversation (stepping keeps the same round token).
 */
internal data class HanjaOrigin(
    val editorToken: Long,
    val roundToken: Long,
)

/**
 * Whether a Hanja overlay broadcast belongs to the currently active editor
 * and the active Hanja conversation. Missing or mismatched tokens fail closed.
 */
internal fun hanjaOriginMatches(
    expected: HanjaOrigin?,
    intentEditorToken: Long,
    intentRoundToken: Long,
    activeEditorToken: Long?,
): Boolean =
    expected != null &&
        expected.editorToken != 0L &&
        expected.roundToken != 0L &&
        expected.editorToken == activeEditorToken &&
        expected.editorToken == intentEditorToken &&
        expected.roundToken == intentRoundToken
