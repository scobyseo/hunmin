/*
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * Tier E1: origin guards for asynchronous results crossing a lifecycle
 * boundary (FE8 2027-01-01 amendment, FE23 identity amendment, FE27 E5).
 */
package org.hunmin.ime

import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

class LifecycleGuardsTest {
    private val keyA = EditorKey.of("app", 1, 1, 0)
    private val keyB = EditorKey.of("other", 1, 1, 0)

    @Test
    fun voiceResultIsAcceptedOnlyForTheOriginatingSessionKeyAndConnection() {
        val connection = Any()
        val origin = VoiceOrigin(sessionToken = 7L, key = keyA, connection = connection)
        // Same live session, key tuple and connection object: deliver.
        assertTrue(origin.matches(7L, keyA, connection))
        // Another live editor session: drop.
        assertFalse("session token changed", origin.matches(8L, keyA, connection))
        assertFalse("no active editor", origin.matches(null, keyA, connection))
        // Same session key is not enough when the key tuple changed.
        assertFalse("key tuple changed", origin.matches(7L, keyB, connection))
        assertFalse("key missing", origin.matches(7L, null, connection))
        // A replaced connection (return to the same field after a switch) is
        // a different input connection even if the EditorKey is equal.
        assertFalse("connection object changed", origin.matches(7L, keyA, Any()))
        assertFalse("connection missing", origin.matches(7L, keyA, null))
    }

    @Test
    fun voiceOriginWithoutLiveIdentityNeverMatches() {
        val noEditor = VoiceOrigin(sessionToken = 0L, key = null, connection = null)
        assertFalse(noEditor.matches(0L, null, null))
        val noConnection = VoiceOrigin(sessionToken = 1L, key = keyA, connection = null)
        assertFalse(noConnection.matches(1L, keyA, null))
    }

    @Test
    fun hanjaBroadcastIsAcceptedOnlyForTheActiveEditorAndRoundToken() {
        val expected = HanjaOrigin(editorToken = 3L, roundToken = 9L)
        assertTrue(hanjaOriginMatches(expected, 3L, 9L, 3L))
        // Another editor session (or a finished/null active editor) drops.
        assertFalse("active editor changed", hanjaOriginMatches(expected, 3L, 9L, 4L))
        assertFalse("no active editor", hanjaOriginMatches(expected, 3L, 9L, null))
        // Another conversion round of the same editor drops.
        assertFalse("round token changed", hanjaOriginMatches(expected, 3L, 10L, 3L))
        // Missing/zero tokens and no expected conversation drop (fail closed).
        assertFalse("missing round extra", hanjaOriginMatches(expected, 3L, 0L, 3L))
        assertFalse("missing editor extra", hanjaOriginMatches(expected, 0L, 9L, 3L))
        assertFalse("no conversation", hanjaOriginMatches(null, 3L, 9L, 3L))
        assertFalse(
            "zero expected token",
            hanjaOriginMatches(HanjaOrigin(0L, 0L), 0L, 0L, 0L),
        )
    }
}
