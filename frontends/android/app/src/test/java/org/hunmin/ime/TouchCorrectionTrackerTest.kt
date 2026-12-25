/*
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * Tier E1, KP28 final-text filtering and correction transfer (issue #497).
 *
 * A text press is learned only when its output survives the tracked commits,
 * preedits and deletes; a deleted press is excluded from the wrong key and,
 * when replaced by a retype within reach, its point joins the intended key.
 */
package org.hunmin.ime

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

class TouchCorrectionTrackerTest {

    private val qRect = TouchRect(0f, 0f, 100f, 100f)
    private val wRect = TouchRect(100f, 0f, 200f, 100f)
    private val eRect = TouchRect(200f, 0f, 300f, 100f)
    private val bucket = "TEXT:dubeolsik"

    private fun sample(u: Double = 0.5, v: Double = 0.5) =
        TouchSample(u, v, "engine", 1, 0.5f, 40f, 100, 100)

    private fun obs(
        keyId: String,
        rect: TouchRect,
        rootX: Float,
        preedit: String = "",
        commit: String = "",
        outcome: String = "engine",
        kind: KeypadKey.Kind = KeypadKey.Kind.CHARACTER,
        timeMs: Long = 100L,
        generation: Long = 1L,
        bucket: String = this.bucket,
    ): TouchPressObservation {
        val u = ((rootX - rect.left) / rect.width).toDouble()
        return TouchPressObservation(
            bucket = bucket,
            keyId = keyId,
            kind = kind,
            outcome = outcome,
            sample = sample(u = u),
            commit = commit,
            preedit = preedit,
            rootX = rootX,
            rootY = 50f,
            keyRect = rect,
            generation = generation,
            timeMs = timeMs,
        )
    }

    @Test
    fun deletedPressIsExcludedAndTransferredToRetypedKey() {
        val tracker = TouchCorrectionTracker()
        // Aiming at w but the seam press was captured as q (near q's right edge).
        tracker.onPress(obs("q", qRect, rootX = 95f, preedit = "ㅂ", timeMs = 100L))
        tracker.onDelete("key", "tap", 1, 0, 1, "", timeMs = 150L)
        val retype = tracker.onPress(obs("w", wRect, rootX = 150f, preedit = "ㅈ", timeMs = 200L))

        assertEquals(1, retype.size)
        val transferred = retype.single()
        assertEquals("w", transferred.keyId)
        assertEquals("TEXT:dubeolsik", transferred.bucket)
        assertEquals(-0.05, transferred.sample.u, 0.0001)
        assertEquals(0.5, transferred.sample.v, 0.0001)

        // The retype's own press is also learned later; the deleted q is never emitted.
        val flushed = tracker.onFlush(300L)
        assertEquals(listOf("w"), flushed.map { it.keyId })
        assertEquals(0.5, flushed.single().sample.u, 0.0001)
    }

    @Test
    fun preeditUndoExcludesOnlyTheUndonePress() {
        val tracker = TouchCorrectionTracker()
        tracker.onPress(obs("g", qRect, rootX = 50f, preedit = "ㅎ"))
        tracker.onPress(obs("k", wRect, rootX = 150f, preedit = "하"))
        // Backspace restores the earlier composition state "ㅎ": only k is undone.
        tracker.onDelete("key", "tap", 1, 1, 1, "ㅎ")
        val flushed = tracker.onFlush(500L)
        assertEquals(listOf("g"), flushed.map { it.keyId })
    }

    @Test
    fun retypeSameKeyExcludesOriginalWithoutTransfer() {
        val tracker = TouchCorrectionTracker()
        tracker.onPress(obs("q", qRect, rootX = 50f, preedit = "ㅂ"))
        tracker.onDelete("key", "tap", 1, 0, 1, "")
        val retype = tracker.onPress(obs("q", qRect, rootX = 52f, preedit = "ㅂ"))
        assertTrue("a same-key retype is not a wrong-key transfer", retype.isEmpty())
        val flushed = tracker.onFlush(500L)
        assertEquals(listOf("q"), flushed.map { it.keyId })
        assertEquals(0.52, flushed.single().sample.u, 0.0001)
    }

    @Test
    fun intentionalDeleteWithoutRetypeExcludesPress() {
        val tracker = TouchCorrectionTracker()
        tracker.onPress(obs("q", qRect, rootX = 50f, preedit = "ㅂ"))
        tracker.onDelete("key", "tap", 1, 0, 1, "")
        assertTrue(tracker.onFlush(500L).isEmpty())
    }

    @Test
    fun boundarySettlesOlderWordsAndClearsRetypingSuspects() {
        val tracker = TouchCorrectionTracker(TouchCorrectionTracker.Options(keepSegments = 2))
        // Word 1: q + space.
        tracker.onPress(obs("q", qRect, rootX = 50f, preedit = "ㅂ"))
        tracker.onPress(obs("space", TouchRect(0f, 200f, 400f, 300f), rootX = 200f,
            commit = "ㅂ ", outcome = "engine", kind = KeypadKey.Kind.FUNCTION))
        assertTrue(tracker.onBoundary(false, 200L).isEmpty())
        // Word 2: w + space. The second boundary settles word 1 + its space.
        tracker.onPress(obs("w", wRect, rootX = 150f, preedit = "ㅈ"))
        tracker.onPress(obs("space", TouchRect(0f, 200f, 400f, 300f), rootX = 200f,
            commit = "ㅈ ", outcome = "engine", kind = KeypadKey.Kind.FUNCTION))
        val settled = tracker.onBoundary(false, 400L)
        assertEquals(listOf("q", "space"), settled.map { it.keyId })
        val flushed = tracker.onFlush(500L)
        assertEquals(listOf("w", "space"), flushed.map { it.keyId })

        // A boundary closes the retype window: no transfer across it.
        val tracker2 = TouchCorrectionTracker()
        tracker2.onPress(obs("q", qRect, rootX = 95f, preedit = "ㅂ"))
        tracker2.onDelete("key", "tap", 1, 0, 1, "")
        tracker2.onBoundary(false, 200L)
        val retype = tracker2.onPress(obs("w", wRect, rootX = 150f, preedit = "ㅈ"))
        assertTrue(retype.isEmpty())
    }

    @Test
    fun transferRespectsReachBucketGenerationAndTimeWindow() {
        // q point is a full key width away from w: beyond MAX_OFFSET_FRACTION reach.
        val far = TouchCorrectionTracker()
        far.onPress(obs("q", qRect, rootX = 5f, preedit = "ㅂ"))
        far.onDelete("key", "tap", 1, 0, 1, "")
        assertTrue(far.onPress(obs("w", wRect, rootX = 150f, preedit = "ㅈ")).isEmpty())
        assertEquals(listOf("w"), far.onFlush(500L).map { it.keyId })

        // Different layout/page bucket never transfers.
        val otherBucket = TouchCorrectionTracker()
        otherBucket.onPress(obs("q", qRect, rootX = 95f, preedit = "ㅂ"))
        otherBucket.onDelete("key", "tap", 1, 0, 1, "")
        assertTrue(otherBucket.onPress(obs("w", wRect, rootX = 150f, preedit = "ㅈ",
            bucket = "TEXT:us-qwerty")).isEmpty())

        // Geometry generation change (rotation/rebuild) voids the root point.
        val newGen = TouchCorrectionTracker()
        newGen.onPress(obs("q", qRect, rootX = 95f, preedit = "ㅂ", generation = 1L))
        newGen.onDelete("key", "tap", 1, 0, 1, "")
        assertTrue(newGen.onPress(obs("w", wRect, rootX = 150f, preedit = "ㅈ",
            generation = 2L)).isEmpty())

        // Time expiry closes the retype window.
        val stale = TouchCorrectionTracker()
        stale.onPress(obs("q", qRect, rootX = 95f, preedit = "ㅂ", timeMs = 100L))
        stale.onDelete("key", "tap", 1, 0, 1, "", timeMs = 150L)
        assertTrue(stale.onPress(obs("w", wRect, rootX = 150f, preedit = "ㅈ",
            timeMs = 5000L)).isEmpty())
    }

    @Test
    fun committedDeleteExcludesTheRemovedCharOwner() {
        val tracker = TouchCorrectionTracker()
        // Committed Latin characters: each press owns one committed char.
        tracker.onPress(obs("q", qRect, rootX = 50f, commit = "q", outcome = "engine"))
        tracker.onPress(obs("w", wRect, rootX = 150f, commit = "w", outcome = "engine"))
        // No composing preedit: DEL removes the last committed char (owner w).
        tracker.onDelete("key", "tap", 0, 0, 1, "")
        val flushed = tracker.onFlush(500L)
        assertEquals(listOf("q"), flushed.map { it.keyId })
    }

    @Test
    fun directSymbolCommitAndLaterDeleteExcludesTheSymbolPress() {
        val tracker = TouchCorrectionTracker()
        // A symbol direct commit flushes the composition first, then owns its char.
        tracker.onPress(obs("q", qRect, rootX = 50f, preedit = "ㅂ"))
        tracker.onPress(obs("·", eRect, rootX = 250f, commit = "·", outcome = "ui",
            kind = KeypadKey.Kind.SYMBOL))
        tracker.onDelete("key", "tap", 0, 0, 1, "")
        val flushed = tracker.onFlush(500L)
        assertEquals(listOf("q"), flushed.map { it.keyId })
    }

    @Test
    fun ineligibleSampleStillMapsOutputButNeverLearns() {
        val tracker = TouchCorrectionTracker()
        val bad = obs("q", qRect, rootX = 50f, preedit = "ㅂ").let {
            it.copy(sample = it.sample.copy(pointers = 2))
        }
        tracker.onPress(bad)
        tracker.onDelete("key", "tap", 1, 0, 1, "")
        val retype = tracker.onPress(obs("w", wRect, rootX = 150f, preedit = "ㅈ"))
        assertTrue("an ineligible wrong press cannot transfer", retype.isEmpty())
        val flushed = tracker.onFlush(500L)
        assertEquals(listOf("w"), flushed.map { it.keyId })
        assertFalse(flushed.any { it.keyId == "q" })
    }

    @Test
    fun committedDeleteTransfersToRetypedKeyWithinReach() {
        val tracker = TouchCorrectionTracker()
        // Committed q (owner q) deleted, then w retyped with the old point still
        // within w's correction reach.
        tracker.onPress(obs("q", qRect, rootX = 95f, commit = "q"))
        tracker.onDelete("key", "tap", 0, 0, 1, "")
        val retype = tracker.onPress(obs("w", wRect, rootX = 150f, commit = "w"))
        assertEquals(1, retype.size)
        assertEquals("w", retype.single().keyId)
        assertEquals(-0.05, retype.single().sample.u, 0.0001)
        assertEquals(listOf("w"), tracker.onFlush(500L).map { it.keyId })
    }

    @Test
    fun deleteAllClearsComposedAndCommittedPendingText() {
        val tracker = TouchCorrectionTracker()
        tracker.onPress(obs("q", qRect, rootX = 50f, commit = "q"))
        tracker.onPress(obs("w", wRect, rootX = 150f, preedit = "ㅈ"))
        tracker.onDelete("all", "long_press", 1, 0, 0, "")
        assertTrue(tracker.onFlush(500L).isEmpty())
    }
}
