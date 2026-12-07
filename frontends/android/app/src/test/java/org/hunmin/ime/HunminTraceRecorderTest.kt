/*
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * Tier E1, issue #374: the personal key log names the build that wrote it.
 *
 * A log is analysed days later next to another log from another build. Until
 * meta.engine existed, nothing in either file said which was which. The value
 * comes from the same build-time task that writes HunminBuildId for the APK,
 * so the assertion is against that generated object, not a literal.
 */
package org.hunmin.ime

import org.json.JSONObject
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test
import java.io.File

class HunminTraceRecorderTest {

    private fun metaOf(append: Boolean = false): JSONObject {
        val file = File.createTempFile("hunmin-trace-test", ".jsonl")
        try {
            HunminTraceRecorder.enable(file, "dubeolsik", append = append,
                latinLayout = "us-qwerty")
            /* The meta line is written on the first event, not by enable(): the
             * layout ids belong to the engine and arrive between the two
             * (issue #374). */
            HunminTraceRecorder.event(100, 0, 0, 0, 'd', "", "", true)
            HunminTraceRecorder.disable()
            val first = file.readLines().first { it.isNotBlank() }
            return JSONObject(first).getJSONObject("meta")
        } finally {
            file.delete()
        }
    }

    @Test
    fun metaNamesTheBuildThatWroteIt() {
        val meta = metaOf()
        assertEquals(HunminBuildId.VALUE, meta.getString("engine"))
        // The spelling is a contract (docs/trace-spec.md): a sha, <sha>-dirty,
        // or unknown. An empty value would read as "cannot judge" without
        // saying so.
        assertTrue(
            "engine must be a sha, <sha>-dirty, or unknown: ${meta.getString("engine")}",
            meta.getString("engine") == "unknown" ||
                meta.getString("engine").endsWith("-dirty") ||
                meta.getString("engine").length >= 7
        )
    }

    @Test
    fun metaNamesBothLayoutSlots() {
        /* Issue #374, maintainer 2026-12-05: `mode` says which slot produced a
         * key, so a capture that switched languages is only replayable when the
         * meta names the layout of each. One id was the earlier shape. */
        val meta = metaOf()
        assertEquals("dubeolsik", meta.getString("layout"))
        assertEquals("us-qwerty", meta.getString("latin_layout"))
    }

    @Test
    fun bothSinksNameTheSameSessionAndShareOneClock() {
        /* KP27's acceptance: the engine sink and the ui sink describe ONE
         * session — the same `started` (the session id) and `t` from the same
         * monotonic origin — so one reader can put an on-screen press and an
         * engine answer on one timeline. Measured before this (2026-12-04): the
         * two wrote different markers, and 107 of 1,142 presses could not be
         * paired with an answer. */
        TraceSession.end()
        val e = File.createTempFile("shared-session-e3", ".jsonl")
        val u = File.createTempFile("shared-session-ui", ".jsonl")
        try {
            HunminTraceRecorder.enable(e, "dubeolsik")
            UiTraceRecorder.setSessionMeta(marginPercent = 2, split = false, device = "test")
            UiTraceRecorder.enable(u, "kp27")
            HunminTraceRecorder.event(100, 0, 0, 0, 'd', "", "ㅇ", true)
            UiTraceRecorder.press("TEXT", "d", "CHARACTER", 1f, 2f, 3, 4,
                "engine", consumed = true, commit = "", preedit = "ㅇ")
            HunminTraceRecorder.disable()
            UiTraceRecorder.disable()

            val engineLines = e.readLines().filter { it.isNotBlank() }
            val uiLines = u.readLines().filter { it.isNotBlank() }
            val engineStarted = JSONObject(engineLines[0]).getJSONObject("meta")
                .getString("started")
            val uiStarted = JSONObject(uiLines[0]).getJSONObject("meta")
                .getString("started")
            assertEquals("one session, one id", engineStarted, uiStarted)

            val engineT = JSONObject(engineLines[1]).getLong("t")
            val uiT = JSONObject(uiLines[1]).getLong("t")
            assertTrue("both clocks count from the same origin: $engineT vs $uiT",
                kotlin.math.abs(engineT - uiT) < 1_000L)
        } finally {
            HunminTraceRecorder.disable()
            UiTraceRecorder.disable()
            TraceSession.end()
            e.delete()
            u.delete()
        }
    }

    @Test
    fun anEventCarriesTheSameFieldsAsEveryOtherProducer() {
        /* Issue #374: the four logs used to carry different information in the
         * same format. `judged` and `mode` are what separate "the person typed
         * Latin" from "the engine rewrote the word", and `t` is what makes
         * "noticed and stopped" visible -- none of them existed here. `char` is
         * written only when the adapter chose one: the C/C++ writer omits it,
         * and a JSON null was a fourth spelling of the same absence. */
        val file = File.createTempFile("hunmin-trace-event", ".jsonl")
        try {
            HunminTraceRecorder.enable(file, "sin3-p2")
            HunminTraceRecorder.event(100, 0, 0, 0, 'd', "", "ㅇ", true,
                judged = "latin", mode = "latin")
            HunminTraceRecorder.event(32, 0, 0, 0, null, "안", "", false, mode = "hangul")
            HunminTraceRecorder.disable()

            val lines = file.readLines().filter { it.isNotBlank() }
            assertEquals(3, lines.size) /* meta + two events */
            val first = JSONObject(lines[1])
            assertEquals("latin", first.getString("judged"))
            assertEquals("latin", first.getString("mode"))
            assertEquals("d", first.getString("char"))
            assertTrue("t must be written once the session is open", first.has("t"))
            assertTrue("t is milliseconds since the log opened", first.getLong("t") >= 0L)

            val second = JSONObject(lines[2])
            assertFalse("no judgement on this key", second.has("judged"))
            assertEquals("hangul", second.getString("mode"))
            assertFalse("an absent char is omitted, not null", second.has("char"))
            assertTrue(second.getLong("t") >= first.getLong("t")) /* monotone */
        } finally {
            HunminTraceRecorder.disable()
            file.delete()
        }
    }

    @Test
    fun aResumedLogStillNamesTheBuild() {
        // enable(append = true) writes a second meta line so a session killed
        // and recreated keeps its earlier lines; the seam must be attributable
        // too, or the first half of the capture loses its producer.
        val meta = metaOf(append = true)
        assertEquals(HunminBuildId.VALUE, meta.getString("engine"))
        assertTrue(meta.optBoolean("resumed"))
    }
}
