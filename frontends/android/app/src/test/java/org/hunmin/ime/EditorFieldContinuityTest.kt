/*
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * Tier E1: the FE23 same-document continuity gate (2027-01-01 identity
 * amendment). Pure JVM: no Android InputConnection is needed, the service maps
 * the framework call onto the same tail() helper.
 */
package org.hunmin.ime

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class EditorFieldContinuityTest {
    @Test
    fun tailIsNullOnlyWhenTheHostSuppliesNoText() {
        assertNull(EditorFieldContinuity.tail(null))
        assertEquals("", EditorFieldContinuity.tail(""))
    }

    @Test
    fun tailIsTheBoundedSuffix() {
        assertEquals("abc", EditorFieldContinuity.tail("abc"))
        val long = "x".repeat(100)
        val tail = EditorFieldContinuity.tail(long)!!
        assertEquals(FieldTextFingerprint.TAIL_CHARS, tail.length)
        assertTrue(tail.all { it == 'x' })
        // The suffix is the LAST characters, not a prefix.
        val numbered = (0 until 100).joinToString("") { (it % 10).toString() }
        assertEquals(numbered.takeLast(FieldTextFingerprint.TAIL_CHARS), EditorFieldContinuity.tail(numbered))
    }

    @Test
    fun equalFingerprintsMeanTheSameDocumentPoint() {
        val parked = EditorFieldContinuity.fingerprint("안녕하세요")
        val current = EditorFieldContinuity.tail("안녕하세요")
        assertEquals(true, EditorFieldContinuity.sameDocument(parked, current))
    }

    @Test
    fun differentTextMeansADifferentDocument() {
        // Same field id, different conversation content: the gate must block restore.
        val parked = EditorFieldContinuity.fingerprint("message draft ㅍ")
        val current = EditorFieldContinuity.tail("another conversation")
        assertEquals(false, EditorFieldContinuity.sameDocument(parked, current))
    }

    @Test
    fun emptyFieldFingerprintsMatchAnEmptyNewDocument() {
        val parked = EditorFieldContinuity.fingerprint("")
        val current = EditorFieldContinuity.tail("")
        assertEquals(true, EditorFieldContinuity.sameDocument(parked, current))
    }

    @Test
    fun missingFingerprintOnEitherSideIsUnknownNotMismatch() {
        val parked = EditorFieldContinuity.fingerprint("some text")
        assertNull(EditorFieldContinuity.sameDocument(null, "some text"))
        assertNull(EditorFieldContinuity.sameDocument(parked, null))
        // Unknown must not be confused with a proven mismatch.
        assertFalse(EditorFieldContinuity.sameDocument(null, "x") == false)
    }
}
