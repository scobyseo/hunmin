/*
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * Tier E1: the SHARED hint policy (issue #333, HINT-engine-role ruled A1).
 *
 * The decision is one pure function used by all three frontends; it is
 * asserted here on a plain JVM so a desktop port cannot silently diverge on
 * the answer even though each frontend reads a different platform signal.
 */
package org.hunmin.ime

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

class EditorHintPolicyTest {
    @Test
    fun `the shared decision bypasses exactly password and raw`() {
        assertTrue(bypassComposition(EditorHint.PASSWORD))
        assertTrue(bypassComposition(EditorHint.RAW))
        for (h in listOf(EditorHint.PLAIN, EditorHint.NUMERIC, EditorHint.PHONE,
            EditorHint.DATETIME, EditorHint.EMAIL, EditorHint.URI)) {
            assertFalse("hint $h must keep composing", bypassComposition(h))
        }
    }

    @Test
    fun `the vocabulary is closed`() {
        assertEquals(8, EditorHint.entries.size)
    }
}
