/*
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * Tier E1, KP28 touch-position correction (issue #497).
 *
 * Every decision here is pure Kotlin: eligibility gates, minimum samples,
 * aggregate running means and storage round-trip, radial/band clamping,
 * hit-rect mapping with static fallback, layout/page bucket isolation,
 * opt-out and reset. KeypadView is the Android dispatch seam; its unchanged
 * target path delegates to platform dispatch so gestures, multi-pointer,
 * accessibility clicks and candidate chips keep their existing tests.
 */
package org.hunmin.ime

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class TouchCorrectionTest {

    private fun sample(
        u: Double = 0.5,
        v: Double = 0.5,
        outcome: String = "engine",
        pointers: Int? = 1,
        pressure: Float? = 0.5f,
        size: Float? = 40f,
        w: Int = 100,
        h: Int = 100,
    ) = TouchSample(u, v, outcome, pointers, pressure, size, w, h)

    @Test
    fun eligibilityUsesPointAndAdditiveGates() {
        assertTrue(TouchCorrection.eligible(sample()))
        assertTrue("optional additive fields stay optional",
            TouchCorrection.eligible(sample(pointers = null, pressure = null, size = null)))
        assertFalse("a press that reached nothing is not a sample",
            TouchCorrection.eligible(sample(outcome = "none")))
        assertFalse(TouchCorrection.eligible(sample(w = 0)))
        assertFalse(TouchCorrection.eligible(sample(h = 0)))
        assertFalse("multi-pointer presses are excluded",
            TouchCorrection.eligible(sample(pointers = 2)))
        assertFalse("palm-sized contact is excluded",
            TouchCorrection.eligible(sample(size = 151f)))
        assertTrue("contact up to the ratio is accepted",
            TouchCorrection.eligible(sample(size = 150f)))
        assertFalse(TouchCorrection.eligible(sample(pressure = -1f)))
        assertFalse(TouchCorrection.eligible(sample(u = 2.0)))
        assertTrue("a corrected seam point inside the slack is accepted",
            TouchCorrection.eligible(sample(u = -0.4, v = 1.3)))
        assertFalse("past the slack is not a real keycap point",
            TouchCorrection.eligible(sample(u = 1.6)))
    }

    @Test
    fun offsetWaitsForMinimumSamplesThenUsesTheMean() {
        val state = TouchCorrectionState()
        val bucket = TouchCorrection.bucket(KeypadState.Page.TEXT, "dubeolsik")
        // Seven presses: still static (MIN_SAMPLES = 8).
        repeat(7) { state.observe(bucket, "q", sample(u = 0.4, v = 0.5)) }
        assertEquals(TouchOffset.ZERO, state.offset(bucket, "q"))
        val changed = state.observe(bucket, "q", sample(u = 0.4, v = 0.5))
        assertTrue(changed)
        val off = state.offset(bucket, "q")
        assertEquals(-0.1f, off.u, 0.001f)
        assertEquals(0f, off.v, 0.001f)
        assertEquals(8, state.model().stats(bucket, "q")!!.n)
    }

    @Test
    fun learnedOffsetIsRadiallyClampedToTheKeycapFraction() {
        val state = TouchCorrectionState()
        val bucket = TouchCorrection.bucket(KeypadState.Page.TEXT, "dubeolsik")
        repeat(8) { state.observe(bucket, "q", sample(u = 1.0, v = 1.0)) }
        val off = state.offset(bucket, "q")
        val mag = kotlin.math.hypot(off.u.toDouble(), off.v.toDouble())
        assertEquals(TouchCorrection.MAX_OFFSET_FRACTION.toDouble(), mag, 0.001)
        assertEquals(off.u, off.v, 0.0001f)

        val axis = TouchCorrection.clampOffset(0.9, 0.0)
        assertEquals(TouchCorrection.MAX_OFFSET_FRACTION, axis.u, 0.0001f)
        assertEquals(0f, axis.v, 0.0001f)
        assertEquals(TouchOffset.ZERO, TouchCorrection.clampOffset(Double.NaN, 0.1))
    }

    @Test
    fun runningMeanIsBoundedAtTheHistoryCap() {
        var stats = TouchStats(0, 0.5, 0.5)
        repeat(TouchCorrection.MAX_SAMPLES + 50) { stats = stats.add(0.9, 0.1) }
        assertEquals(TouchCorrection.MAX_SAMPLES, stats.n)
        assertTrue("capped mean stays finite", stats.meanU.isFinite() && stats.meanV.isFinite())
        assertEquals(0.9, stats.meanU, 0.001)
        assertEquals(0.1, stats.meanV, 0.001)
    }

    @Test
    fun modelRoundTripAndMalformedStorageDegradeToEmpty() {
        val model = TouchCorrectionModel()
            .observe("TEXT:dubeolsik", "q", 0.4, 0.6)
            .observe("TEXT:dubeolsik", "w", 0.5, 0.5)
        val decoded = TouchCorrectionModel.decode(model.encode())
        assertEquals(model.stats("TEXT:dubeolsik", "q"), decoded.stats("TEXT:dubeolsik", "q"))
        assertEquals(model.stats("TEXT:dubeolsik", "w"), decoded.stats("TEXT:dubeolsik", "w"))
        assertEquals(TouchCorrectionModel(), TouchCorrectionModel.decode(""))
        assertEquals(TouchCorrectionModel(), TouchCorrectionModel.decode("not json"))
        assertEquals(TouchCorrectionModel(),
            TouchCorrectionModel.decode("""{"schema":99,"buckets":{}}"""))
        // Corrupt stats are skipped, never crash before the first key.
        val corrupt = """{"schema":1,"buckets":{"TEXT:dubeolsik":{"q":["x",1]}}}"""
        assertEquals(TouchCorrectionModel(), TouchCorrectionModel.decode(corrupt))
    }

    @Test
    fun optOutStopsLearningAndApplyingAndResetClears() {
        val bucket = "TEXT:dubeolsik"
        val state = TouchCorrectionState()
        repeat(8) { state.observe(bucket, "q", sample(u = 0.4, v = 0.5)) }
        assertFalse(state.offset(bucket, "q").isZero)

        state.setCorrectionEnabled(false)
        assertEquals(TouchOffset.ZERO, state.offset(bucket, "q"))
        assertFalse("off must not learn", state.observe(bucket, "q", sample(u = 0.1, v = 0.1)))
        state.setCorrectionEnabled(true)
        assertEquals(-0.1f, state.offset(bucket, "q").u, 0.001f)
        assertTrue("state decode keeps the stored opt-out",
            !TouchCorrectionState.decode(enabled = false, state.encode()).enabled)

        state.reset()
        assertEquals(TouchOffset.ZERO, state.offset(bucket, "q"))
        assertNull(state.model().stats(bucket, "q"))
        assertTrue(state.model().buckets.isEmpty())
    }

    @Test
    fun bucketsSeparateLayoutsAndPages() {
        assertEquals("TEXT:dubeolsik",
            TouchCorrection.bucket(KeypadState.Page.TEXT, "dubeolsik"))
        assertEquals("TEXT:us-qwerty",
            TouchCorrection.bucket(KeypadState.Page.TEXT, "us-qwerty"))
        assertEquals("", TouchCorrection.bucket(KeypadState.Page.TEXT, ""))

        val state = TouchCorrectionState()
        repeat(8) {
            state.observe("TEXT:dubeolsik", "q", sample(u = 0.3, v = 0.5))
            state.observe("SYMBOLS:keypad-symbols", "q", sample(u = 0.8, v = 0.5))
        }
        assertTrue(state.offset("TEXT:dubeolsik", "q").u < -0.1f)
        assertTrue(state.offset("SYMBOLS:keypad-symbols", "q").u > 0.1f)
        assertEquals(TouchOffset.ZERO, state.offset("TEXT:us-qwerty", "q"))

        val caps = KeypadKeycaps.parse(
            """{"id":"dubeolsik","mode":"hangul","keys":{"q":{"plain":"ᄇ","shift":"ᄈ"}}}""")
        assertEquals("dubeolsik", caps.id)
        val screen = SymbolScreen(emptyList(), "keypad-symbols")
        assertEquals("keypad-symbols", screen.id)
    }

    @Test
    fun hitTestShiftsSeamAndBreaksOverlapByNearestCentre() {
        val left = HitTarget("q", TouchRect(0f, 0f, 100f, 100f), TouchOffset(0.15f, 0f))
        val right = HitTarget("w", TouchRect(100f, 0f, 200f, 100f), TouchOffset.ZERO)
        // x=105 is inside the static right key and the shifted left key; the
        // shifted left rect's centre is closer, so the seam moved to the left.
        val hit = KeypadHitTest.resolve(105f, 50f, listOf(left, right))!!
        assertEquals(0, hit.index)
        assertEquals(1, hit.staticIndex)
        assertTrue(hit.changed)
        assertEquals(0.15f, hit.offset.u, 0.0001f)

        // Deep inside the right key, the right key still wins.
        val rightHit = KeypadHitTest.resolve(180f, 50f, listOf(left, right))!!
        assertEquals(1, rightHit.index)
        assertEquals(1, rightHit.staticIndex)
        assertFalse(rightHit.changed)
    }

    @Test
    fun hitTestFallsBackToStaticAndKeepsZeroOffsetStatic() {
        val shifted = HitTarget("q", TouchRect(0f, 0f, 100f, 100f), TouchOffset(0.2f, 0f))
        // Static left edge falls outside the shifted rect; fallback must keep q.
        val fallback = KeypadHitTest.resolve(5f, 50f, listOf(shifted))!!
        assertEquals(0, fallback.index)
        assertFalse(fallback.changed)
        // Zero offset is exactly static.
        val static = HitTarget("q", TouchRect(0f, 0f, 100f, 100f))
        val zero = KeypadHitTest.resolve(50f, 50f, listOf(static))!!
        assertEquals(0, zero.index)
        assertEquals(0, zero.staticIndex)
        assertFalse(zero.changed)
        assertEquals(TouchOffset.ZERO, zero.offset)
        assertNull(KeypadHitTest.resolve(150f, 50f, listOf(static)))
    }

    @Test
    fun hitTestBoundsKeepPalmMarginGapAndCandidateAreasUntouched() {
        // Left key band starts at x=20 (a 20 px palm margin). Even an oversized
        // offset cannot claim a point in the margin.
        val banded = HitTarget(
            "q", TouchRect(20f, 0f, 120f, 100f), TouchOffset(-0.5f, 0f),
            bounds = TouchRect(20f, 0f, 120f, 100f),
        )
        assertNull(KeypadHitTest.resolve(5f, 50f, listOf(banded)))
        val inside = KeypadHitTest.resolve(30f, 50f, listOf(banded))!!
        assertEquals(0, inside.index)

        // Split halves with a gap band: a rightward shift cannot cross into the
        // centre gap or reach the other half's band.
        val leftHalf = HitTarget(
            "space", TouchRect(0f, 0f, 100f, 100f), TouchOffset(0.4f, 0f),
            bounds = TouchRect(0f, 0f, 100f, 100f),
        )
        val rightHalf = HitTarget(
            "space", TouchRect(200f, 0f, 300f, 100f), TouchOffset(-0.4f, 0f),
            bounds = TouchRect(200f, 0f, 300f, 100f),
        )
        // The gap point belongs to neither key (candidate strip owns it).
        assertNull(KeypadHitTest.resolve(150f, 50f, listOf(leftHalf, rightHalf)))
        assertEquals(0, KeypadHitTest.resolve(90f, 50f, listOf(leftHalf, rightHalf))!!.index)
        assertEquals(1, KeypadHitTest.resolve(210f, 50f, listOf(leftHalf, rightHalf))!!.index)
    }
}
