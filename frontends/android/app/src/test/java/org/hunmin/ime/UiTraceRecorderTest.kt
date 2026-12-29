/*
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * Tier E1, the UI trace sink (#312 usability evaluation).
 *
 * The sink must record the layers the engine trace cannot see — gesture
 * decisions with their trajectory and gates, symbol commits, page moves,
 * shift state — as parseable JSONL, escape the entries that contain quotes
 * and backslashes (a kaomoji like ¯\_(ツ)_/¯ would otherwise break the file
 * exactly when it is interesting), and stay inert when off.
 */
package org.hunmin.ime

import org.json.JSONObject
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test
import java.io.File

class UiTraceRecorderTest {

    @Test
    fun eventsAreParseableJsonlWithAMetaFirst() {
        val f = File.createTempFile("ui-trace-test", ".jsonl")
        try {
            UiTraceRecorder.enable(f, "e1-test")
            UiTraceRecorder.gesture("TEXT", "1", "DIGIT", 0f, -180f, 140L,
                "swipe_up", "SHIFTED_KEY", 157f, 26f, 31f)
            UiTraceRecorder.symbol("keypad-symbols-extended", "·")
            UiTraceRecorder.page("TEXT", "SYMBOLS", "tap")
            UiTraceRecorder.shift(armed = false, locked = true)
            UiTraceRecorder.mark("기대: ! 였음")
            UiTraceRecorder.disable()
            val lines = f.readLines().filter { it.isNotBlank() }.map { JSONObject(it) }
            assertEquals(6, lines.size)
            assertEquals("android-ui", lines[0].getJSONObject("meta").getString("platform"))
            val g = lines[1]
            assertEquals("gesture", g.getString("ui"))
            assertEquals("swipe_up", g.getString("recognized"))
            assertEquals(-180.0, g.getDouble("dy"), 0.01)
            assertEquals(157.0, g.getJSONObject("gates").getDouble("threshold_px"), 0.01)
            assertEquals("·", lines[2].getString("entry"))
            assertEquals("SYMBOLS", lines[3].getString("to"))
            assertTrue(lines[4].getBoolean("locked"))
            assertEquals("기대: ! 였음", lines[5].getString("label"))
        } finally {
            UiTraceRecorder.disable()
            f.delete()
        }
    }

    @Test
    fun entriesWithQuotesAndBackslashesStayParseable() {
        val f = File.createTempFile("ui-trace-test", ".jsonl")
        try {
            UiTraceRecorder.enable(f, "escape")
            // The kaomoji that would break a naive writer, and a quote entry.
            UiTraceRecorder.symbol("keypad-kaomoji", "¯\\_(ツ)_/¯")
            UiTraceRecorder.symbol("keypad-symbols", "\"")
            UiTraceRecorder.disable()
            val lines = f.readLines().filter { it.isNotBlank() }.map { JSONObject(it) }
            assertEquals("¯\\_(ツ)_/¯", lines[1].getString("entry"))
            assertEquals("\"", lines[2].getString("entry"))
        } finally {
            UiTraceRecorder.disable()
            f.delete()
        }
    }

    @Test
    fun resumeAppendsInsteadOfTruncating() {
        // #312 evaluation (2026-11-27): the IME service is recreated often; a
        // truncating re-open threw away a day of the session. A resumed trace
        // keeps the earlier lines and marks the seam.
        val f = File.createTempFile("ui-trace-test", ".jsonl")
        try {
            UiTraceRecorder.enable(f, "eval")
            UiTraceRecorder.symbol("p1", "before")
            UiTraceRecorder.disable()
            UiTraceRecorder.enable(f, "eval", resume = true)
            UiTraceRecorder.symbol("p2", "after")
            UiTraceRecorder.disable()
            val lines = f.readLines().filter { it.isNotBlank() }.map { JSONObject(it) }
            val entries = lines.filter { it.optString("ui") == "symbol" }.map { it.getString("entry") }
            assertEquals(listOf("before", "after"), entries)
            assertTrue("the resumed meta must mark the seam",
                lines.any { it.optJSONObject("meta")?.optBoolean("resumed") == true })
        } finally {
            UiTraceRecorder.disable()
            f.delete()
        }
    }

    @Test
    fun selectionAndDeleteRecordsCarryCountsAndTheDeleteUnitRidesTheMeta() {
        /* #399 / #400 (issue #367 measurement): the editor selection change
         * during composition and one delete action in its unit. Both carry
         * indices and lengths only -- a capture must be readable without
         * exposing what was typed. */
        val f = File.createTempFile("ui-trace-399-400", ".jsonl")
        try {
            UiTraceRecorder.setSessionMeta(marginPercent = 2, split = false, device = "test device",
                deleteUnit = "syllable")
            UiTraceRecorder.enable(f, "issues-399-400")
            UiTraceRecorder.selection(3, 10, 13, 10, 13, 4, 4)
            UiTraceRecorder.delete("syllable", "swipe_left", 4, 3, 2, 2)
            UiTraceRecorder.disable()
            val lines = f.readLines().filter { it.isNotBlank() }.map { JSONObject(it) }
            assertEquals(3, lines.size)
            val settings = lines[0].getJSONObject("meta").getJSONObject("settings")
            assertEquals("syllable", settings.getString("delete_unit"))
            assertEquals(2, settings.getInt("edge_margin_percent"))
            val sel = lines[1]
            assertEquals("selection", sel.getString("ui"))
            assertEquals(3, sel.getInt("composing"))
            assertEquals(10, sel.getInt("cand_start"))
            assertEquals(4, sel.getInt("new_start"))
            assertEquals(13, sel.getInt("old_end"))
            assertFalse("a selection record carries indices, never text", sel.has("text"))
            val del = lines[2]
            assertEquals("delete", del.getString("ui"))
            assertEquals("syllable", del.getString("unit"))
            assertEquals("swipe_left", del.getString("path"))
            assertEquals(4, del.getInt("chars_before"))
            assertEquals(3, del.getInt("chars_after"))
            assertEquals(2, del.getInt("dels_sent"))
            assertEquals(2, del.getInt("last_char_jamo"))
        } finally {
            UiTraceRecorder.disable()
            f.delete()
        }
    }

    @Test
    fun aMetaWithoutADeleteUnitOmitsTheField() {
        val f = File.createTempFile("ui-trace-399-meta", ".jsonl")
        try {
            UiTraceRecorder.setSessionMeta(marginPercent = 2, split = false, device = "test device")
            UiTraceRecorder.enable(f, "no-unit")
            UiTraceRecorder.disable()
            val meta = f.readLines().filter { it.isNotBlank() }.map { JSONObject(it) }[0]
                .getJSONObject("meta")
            assertFalse(meta.getJSONObject("settings").has("delete_unit"))
        } finally {
            UiTraceRecorder.disable()
            f.delete()
        }
    }

    @Test
    fun aPressIsOneRecordWithItsOutcomeAndTheSessionClock() {
        /* KP27: one line per press, written after the outcome is known, with
         * the point and the engine's own answer on it. Before this the press
         * was two records plus an engine event to pair, and the 9.4 % of presses
         * that reached nothing could not be attributed (measured 2026-12-04). */
        val f = File.createTempFile("ui-trace-press", ".jsonl")
        try {
            UiTraceRecorder.setSessionMeta(marginPercent = 2, split = false, device = "test device")
            UiTraceRecorder.enable(f, "kp27")
            UiTraceRecorder.press("TEXT", "q", "CHARACTER", 51f, 60f, 102, 121,
                "engine", consumed = true, commit = "안", preedit = "ㄴ")
            UiTraceRecorder.disable()
            val lines = f.readLines().filter { it.isNotBlank() }.map { JSONObject(it) }
            assertEquals(2, lines.size)
            val meta = lines[0].getJSONObject("meta")
            assertTrue("the ui meta names the session (KP27)", meta.has("started"))
            assertEquals("touch+hardware", meta.getString("surface"))
            assertEquals(2, meta.getJSONObject("settings").getInt("edge_margin_percent"))
            assertFalse(meta.getJSONObject("settings").getBoolean("split"))
            assertEquals("test device", meta.getString("device"))

            val p = lines[1]
            assertEquals("press", p.getString("ui"))
            assertEquals("engine", p.getString("outcome"))
            assertTrue(p.getBoolean("consumed"))
            assertEquals("안", p.getString("commit"))
            assertEquals("ㄴ", p.getString("preedit"))
            assertEquals(51.0, p.getDouble("x"), 0.01)
            assertEquals(60.0, p.getDouble("y"), 0.01)
            assertEquals(102, p.getInt("w"))
            assertEquals(121, p.getInt("h"))
            assertTrue("a press carries the session clock", p.has("t"))
            assertTrue(p.getLong("t") >= 0L)
        } finally {
            UiTraceRecorder.disable()
            f.delete()
        }
    }

    @Test
    fun aForwardedPressCarriesItsActualDeliveredTextAndPreedit() {
        /* #515: a forwarded press record must carry what THAT key actually
         * delivered in `commit` and the remaining display in `preedit` -- not
         * preedit in the commit slot, which hid a stale re-commit from ui.trace. */
        val f = File.createTempFile("ui-trace-forwarded", ".jsonl")
        try {
            UiTraceRecorder.enable(f, "515")
            val committed = HunminInputMethodService.forwardedTouchOutcome("나나", "")
            val clean = HunminInputMethodService.forwardedTouchOutcome("", "")
            UiTraceRecorder.press("TEXT", "backspace", "FUNCTION", 1f, 2f, 10, 20,
                committed.outcome, committed.consumed, committed.commit, committed.preedit)
            UiTraceRecorder.press("TEXT", "backspace", "FUNCTION", 1f, 2f, 10, 20,
                clean.outcome, clean.consumed, clean.commit, clean.preedit)
            UiTraceRecorder.disable()
            val presses = f.readLines().filter { it.isNotBlank() }
                .map { JSONObject(it) }.filter { it.optString("ui") == "press" }
            assertEquals(2, presses.size)
            assertEquals("forwarded", presses[0].getString("outcome"))
            assertFalse(presses[0].getBoolean("consumed"))
            assertEquals("a stale re-commit is visible as commit", "나나", presses[0].getString("commit"))
            assertEquals("preedit is the display, not the commit", "", presses[0].getString("preedit"))
            assertEquals("clean forwarded BackSpace has empty commit", "", presses[1].getString("commit"))
        } finally {
            UiTraceRecorder.disable()
            f.delete()
        }
    }

    @Test
    fun aPressThatReachedNothingSaysSo() {
        // The `none` outcome is the whole point of KP27: a press the adapter
        // never saw is a finding, not an absence (the 107 presses, 9.4 %).
        val f = File.createTempFile("ui-trace-drop", ".jsonl")
        try {
            UiTraceRecorder.enable(f, "kp27-drop")
            UiTraceRecorder.press("TEXT", "r", "CHARACTER", 1f, 2f, 10, 20,
                "none", consumed = false, commit = "", preedit = "")
            UiTraceRecorder.disable()
            val p = f.readLines().filter { it.isNotBlank() }
                .map { JSONObject(it) }.first { it.optString("ui") == "press" }
            assertEquals("none", p.getString("outcome"))
            assertFalse(p.getBoolean("consumed"))
        } finally {
            UiTraceRecorder.disable()
            f.delete()
        }
    }

    @Test
    fun pressCarriesAdditiveGeometryAndCandidateRecordsHaveNoText() {
        val f = File.createTempFile("ui-trace-463", ".jsonl")
        try {
            UiTraceRecorder.setSessionMeta(marginPercent = 2, split = false,
                device = "test device", deleteUnit = "key", candidateArm = "on")
            UiTraceRecorder.enable(f, "463-press")
            UiTraceRecorder.press("TEXT", "q", "CHARACTER", 10f, 20f, 100, 120,
                "engine", true, "ㅂ", "ㅂ",
                durMs = 87L, pointers = 2, pid = 0, pressure = 0.75f, size = 44.5f)
            UiTraceRecorder.press("TEXT", "w", "CHARACTER", -1f, -1f, 0, 0,
                "ui", false, "", "") // accessibility click: no touch fields
            UiTraceRecorder.candidate("shown", 0, 2, "completion", 1)
            UiTraceRecorder.candidate("accepted", 0, 2, "completion", 1)
            UiTraceRecorder.disable()
            val lines = f.readLines().filter { it.isNotBlank() }.map { JSONObject(it) }
            val meta = lines[0].getJSONObject("meta")
            assertEquals("on", meta.getJSONObject("settings").getString("candidate_arm"))
            val p = lines.first { it.optString("ui") == "press" && it.getString("key") == "q" }
            assertEquals(87L, p.getLong("dur_ms"))
            assertEquals(2, p.getInt("pointers"))
            assertEquals(0, p.getInt("pid"))
            assertEquals(0.75, p.getDouble("pressure"), 0.001)
            assertEquals(44.5, p.getDouble("size"), 0.01)
            val noTouch = lines.first { it.optString("ui") == "press" && it.getString("key") == "w" }
            for (k in listOf("x", "y", "w", "h", "dur_ms", "pointers", "pid", "pressure", "size"))
                assertFalse("accessibility press must omit $k", noTouch.has(k))
            val cands = lines.filter { it.optString("ui") == "candidate" }
            assertEquals(2, cands.size)
            assertEquals("shown", cands[0].getString("action"))
            assertEquals(2, cands[0].getInt("engine_index"))
            assertEquals(0, cands[0].getInt("rank"))
            assertEquals("completion", cands[0].getString("kind"))
            assertEquals(1, cands[0].getInt("shown_count"))
            assertFalse("ui: candidate must carry no text", cands[0].has("text"))
            assertFalse(cands[0].has("commit"))
        } finally {
            UiTraceRecorder.disable()
            f.delete()
        }
    }

    @Test
    fun correctionFieldsAreAdditiveAndOmittedWhenAbsent() {
        /* KP28: the press record's correction fields are additive numeric/
         * identifier fields — never text — and omitted when no offset applied. */
        val f = File.createTempFile("ui-trace-kp28", ".jsonl")
        try {
            UiTraceRecorder.enable(f, "kp28")
            UiTraceRecorder.press("TEXT", "q", "CHARACTER", -6f, 60f, 102, 121,
                "engine", true, "ㅂ", "ㅂ",
                corrU = -0.12f, corrV = 0.04f, staticKey = "w")
            UiTraceRecorder.press("TEXT", "q", "CHARACTER", 50f, 60f, 102, 121,
                "engine", true, "ㅂ", "ㅂ")
            UiTraceRecorder.disable()
            val presses = f.readLines().filter { it.isNotBlank() }.map { JSONObject(it) }
                .filter { it.optString("ui") == "press" }
            assertEquals(2, presses.size)
            val corrected = presses[0]
            assertEquals(-0.12, corrected.getDouble("corr_u"), 0.0001)
            assertEquals(0.04, corrected.getDouble("corr_v"), 0.0001)
            assertEquals("w", corrected.getString("static_key"))
            val plain = presses[1]
            for (k in listOf("corr_u", "corr_v", "static_key"))
                assertFalse("an uncorrected press must omit $k", plain.has(k))
        } finally {
            UiTraceRecorder.disable()
            f.delete()
        }
    }

    @Test
    fun offMeansNoWritesAndNoFile() {
        val f = File.createTempFile("ui-trace-test", ".jsonl")
        f.delete()   // the sink must not create it while off
        try {
            assertFalse(UiTraceRecorder.isEnabled)
            UiTraceRecorder.gesture("TEXT", "q", "CHARACTER", 0f, 0f, 0L,
                "tap", "TAP", 1f, 1f, 1f)
            UiTraceRecorder.symbol("x", "y")
            UiTraceRecorder.mark("z")
            assertFalse(f.exists())
        } finally {
            UiTraceRecorder.disable()
            f.delete()
        }
    }
}