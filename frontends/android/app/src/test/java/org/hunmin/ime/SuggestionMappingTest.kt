/*
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * Tier E1: FE25 Android field mapping (#463 §5.2, merged #467 schema) and the
 * FIFO tap/settlement commands behind the synchronous RoundHandle contract.
 */
package org.hunmin.ime

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotEquals
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test
import java.io.File

class SuggestionMappingTest {
    private val key = ByteArray(32) { (it * 7 + 3).toByte() }

    private fun entry(
        rank: Int = 0, text: String = "가나", kind: String = "completion",
        cause: String = "none", firstError: Int = -1, guard: Int = 0,
        listGuard: Int = 0, typedKeys: Int = 2, score: Double = -2.5,
        freq: Double = 0.25, recent: Double = 0.0, context: Double = -0.5,
        editCost: Double = 1.25, dist0: Double = 0.0,
        engineIndex: Int = rank,
        language: String = "hangul", sourceKind: String = "lexicon",
        confidencePct: Int? = null,
    ) = CandidateOfferEntry(
        rank, engineIndex, text, kind, cause, firstError, guard, listGuard,
        typedKeys, score, freq, recent, context, editCost, dist0,
        language = language, sourceKind = sourceKind, confidencePct = confidencePct,
    )

    private fun round(
        entries: List<CandidateOfferEntry>,
        mv: String = "fixture/1",
        typedWord: String = "가나",
        latUs: ULong = 850u,
        mode: String = "hangul",
        layout: String = "dubeolsik",
        latinLayout: String = "us-qwerty",
    ) = CandidateOfferRound(
        sid = 7uL, modelVersion = mv, typedWord = typedWord, prevWord = null,
        latUs = latUs, entries = entries, shownCount = entries.size.coerceIn(1, 8),
        layout = layout, latinLayout = latinLayout, mode = mode,
    )

    private fun renderable(input: SuggestionInput): SuggestionRecord {
        val inp = input.copy(
            seq = 1uL, s = "2026-12-20T12:00:00Z", wt = 1_797_768_000_000uL,
            t = 0uL, dt = ULong.MAX_VALUE, oc = "pending",
        )
        val rec = SuggestionRecordWriter.buildRecord(key, inp)
        val line = SuggestionRecordWriter.renderRecord(rec)
        assertFalse(line.isEmpty())
        return rec
    }

    @Test
    fun completionRoundMapsEngineValuesToSchemaFields() {
        val out = SuggestionMapping.mapRound(round(listOf(
            entry(rank = 0, text = "가나", guard = 2, listGuard = 1, typedKeys = 2),
            entry(rank = 1, text = "가다", guard = 0, listGuard = 1, typedKeys = 2),
        )))
        assertTrue(out.diagnostics.isEmpty())
        assertEquals(2, out.inputs.size)
        val a = out.inputs[0]
        assertEquals("onscreen", a.sf); assertEquals("android", a.fe)
        assertEquals("dubeolsik", a.lay); assertEquals("us-qwerty", a.llay)
        assertEquals("hangul", a.mode)
        assertEquals("completion", a.ok); assertEquals("none", a.cause)
        assertEquals("none", a.eu); assertEquals(255, a.ei)
        assertEquals("none", a.ep); assertEquals(0, a.ew); assertEquals(0, a.ed)
        assertEquals(850uL, a.lat)
        assertEquals(0, a.rk); assertEquals(2, a.on); assertEquals(1, a.shown)
        assertEquals(7uL, a.sid)
        // engine guard bit 2 -> gm 0x0001; list bit 1 -> gm 0x0001
        assertEquals(0x0001, a.gm)
        // frequency 0x0001, context 0x0004, edit_cost 0x0008; recent/kf bits omitted
        assertEquals(0x000D, a.fm)
        assertEquals(250_000, a.fq)
        assertEquals(-500_000, a.cx)
        assertEquals(1250u, a.ec)
        assertEquals(-2_500_000, a.sc)
        assertEquals(4294967295u, a.mr)
        assertEquals(4294967295u, a.kr)
        assertEquals(0, a.kf)
        assertNull(a.keyLayout)
        assertEquals(0, a.keyCode)
        assertNull(a.prevWord)
        // #482 v2 appended fields
        assertEquals(2, a.v)
        assertEquals("hangul", a.cl)
        assertEquals(0, a.co)
        assertEquals("lexicon", a.ck)
        assertEquals(50, a.cf)
        assertEquals(CandidateConfidence.FORMULA, a.cv)
        assertEquals("none", a.mc)
        assertEquals("hangul", a.mode)
        assertEquals("dubeolsik", a.lay)
        assertEquals("us-qwerty", a.llay)
        renderable(a)
        // second row list-only guard mapping
        assertEquals(0x0001, out.inputs[1].gm)
    }

    @Test
    fun guardMappingAndSuppressedEmptyList() {
        val out = SuggestionMapping.mapRound(round(listOf(
            entry(guard = 0, listGuard = 4),
            entry(guard = 2, listGuard = 5),
        )))
        assertEquals(0x0002, out.inputs[0].gm)
        assertEquals(0x0003, out.inputs[1].gm)
        assertTrue(SuggestionMapping.mapRound(round(emptyList())).inputs.isEmpty())
        // engine suppress-valid active empty list: no row shape -> nothing
        assertEquals(0x0003, SuggestionRecordWriter.GM_BITS)
        assertEquals(0, SuggestionRecordWriter.GM_BITS and 0x0004)
    }

    @Test
    fun typoMappingCoversCausesInsertionAndExactEndPosition() {
        fun mapOne(cause: String, firstError: Int, typed: Int, kind: String = "correction"):
            SuggestionInput {
            val out = SuggestionMapping.mapRound(round(listOf(
                entry(kind = kind, cause = cause, firstError = firstError, typedKeys = typed),
            )))
            assertEquals(1, out.inputs.size)
            val rec = renderable(out.inputs[0])
            assertEquals("typo", rec.ok)
            return out.inputs[0]
        }
        val sub = mapOne("substitution", 1, 3)
        assertEquals("onscreen-neighbour", sub.cause)
        assertEquals("key", sub.eu); assertEquals(1, sub.ei); assertEquals("middle", sub.ep)
        assertEquals(3, sub.ew); assertEquals(1, sub.ed)
        assertEquals("transposition-rollover", mapOne("transposition", 0, 2).cause)
        assertEquals("start", mapOne("transposition", 0, 2).ep)
        assertEquals("rare-key-recall", mapOne("rare_key_recall", 1, 2).cause)
        assertEquals("late", mapOne("rare_key_recall", 1, 2).ep)
        assertEquals("omission", mapOne("omission", 1, 3).cause)
        assertEquals("doubling", mapOne("doubling", 2, 2).cause)
        assertEquals("unknown", mapOne("unknown", 0, 2).cause)
        // merged #467 schema: insertion has its own value and exact end position
        val ins = mapOne("insertion", 1, 3)
        assertEquals("insertion", ins.cause); assertEquals("key", ins.eu)
        assertEquals(1, ins.ei); assertEquals("middle", ins.ep); assertEquals(1, ins.ed)
        val omissionEnd = mapOne("omission", 3, 3)
        assertEquals(3, omissionEnd.ei); assertEquals("late", omissionEnd.ep)
        // engine cause none/empty -> unknown, fields kept when valid else canonical fallback
        val noneValid = mapOne("none", 1, 3)
        assertEquals("unknown", noneValid.cause); assertEquals("key", noneValid.eu)
        assertEquals(1, noneValid.ei); assertEquals(3, noneValid.ew)
        val noneInvalid = mapOne("", 0, 0)
        assertEquals("unknown", noneInvalid.cause); assertEquals("none", noneInvalid.eu)
        assertEquals(255, noneInvalid.ei); assertEquals("none", noneInvalid.ep)
        assertEquals(0, noneInvalid.ew); assertEquals(255, noneInvalid.ed)
        // insertion with invalid fields degrades to unknown fallback, schema-valid
        val insInvalid = mapOne("insertion", 5, 2)
        assertEquals("unknown", insInvalid.cause); assertEquals("none", insInvalid.eu)
    }

    @Test
    fun invalidKindModelVersionAndNonFiniteFeaturesSkipWithDiagnostics() {
        val badKind = SuggestionMapping.mapRound(round(listOf(entry(kind = ""))))
        assertTrue(badKind.inputs.isEmpty()); assertTrue(badKind.diagnostics.isNotEmpty())
        val badKind2 = SuggestionMapping.mapRound(round(listOf(entry(kind = "other"))))
        assertTrue(badKind2.inputs.isEmpty())
        val badMv = SuggestionMapping.mapRound(round(listOf(entry()), mv = "bad value with space"))
        assertTrue(badMv.inputs.isEmpty()); assertTrue(badMv.diagnostics.isNotEmpty())
        val tooLong = SuggestionMapping.mapRound(round(listOf(entry()), mv = "x".repeat(49)))
        assertTrue(tooLong.inputs.isEmpty())
        val emptyMv = SuggestionMapping.mapRound(round(listOf(entry()), mv = ""))
        assertTrue(emptyMv.inputs.isEmpty())
        // non-finite features clear their bit and write canonical zero
        val nan = SuggestionMapping.mapRound(round(listOf(
            entry(score = 1.0, freq = Double.NaN, context = Double.POSITIVE_INFINITY,
                editCost = Double.NEGATIVE_INFINITY),
        )))
        assertEquals(1, nan.inputs.size)
        assertEquals(0, nan.inputs[0].fm)
        assertEquals(0, nan.inputs[0].fq)
        assertEquals(0, nan.inputs[0].cx)
        assertEquals(0u, nan.inputs[0].ec)
        renderable(nan.inputs[0])
        // non-finite score skips the record
        val badScore = SuggestionMapping.mapRound(round(listOf(entry(score = Double.NaN))))
        assertTrue(badScore.inputs.isEmpty()); assertTrue(badScore.diagnostics.isNotEmpty())
        // one invalid middle entry skips the WHOLE round (ranks/handle stay
        // consistent; no partial write whose renumbering disagrees with the chip)
        val partial = SuggestionMapping.mapRound(round(listOf(
            entry(rank = 0), entry(rank = 1, kind = "other"), entry(rank = 2),
        )))
        assertTrue("partial invalid round is skipped whole", partial.inputs.isEmpty())
        assertTrue(partial.diagnostics.isNotEmpty())
        // saturation at int32 / uint32 bounds
        val sat = SuggestionMapping.mapRound(round(listOf(
            entry(score = 1e20, freq = -1e20, context = 1e20, editCost = 1e20),
        )))
        assertEquals(Int.MAX_VALUE, sat.inputs[0].sc)
        assertEquals(Int.MIN_VALUE, sat.inputs[0].fq)
        assertEquals(Int.MAX_VALUE, sat.inputs[0].cx)
        assertEquals(UInt.MAX_VALUE, sat.inputs[0].ec)
        renderable(sat.inputs[0])
        // FE25 scalar rounds half away from zero on both signs (shared with
        // CandidateConfidence and the C helper), not banker's rint.
        val half = SuggestionMapping.mapRound(round(listOf(
            entry(score = 2.5e-6),
            entry(rank = 1, score = -2.5e-6),
        )))
        assertEquals(2, half.inputs.size)
        assertEquals(3, half.inputs[0].sc)
        assertEquals(-3, half.inputs[1].sc)
    }

    @Test
    fun editCostUIntScalingRoundsHalfAwayFromZeroAndClamps() {
        fun ecOf(editCost: Double): UInt {
            val out = SuggestionMapping.mapRound(round(listOf(entry(editCost = editCost))))
            assertEquals(1, out.inputs.size)
            val rec = renderable(out.inputs[0])
            assertEquals("completion", rec.ok)
            return out.inputs[0].ec
        }
        // x = editCost * 1000: half-away differs from rint at 0.5 and 2.5.
        assertEquals(1u, ecOf(0.0005))
        assertEquals(2u, ecOf(0.0015))
        assertEquals(3u, ecOf(0.0025))
        assertEquals(500u, ecOf(0.5))
        assertEquals(1500u, ecOf(1.5))
        assertEquals(2500u, ecOf(2.5))
        assertEquals(0u, ecOf(0.0))
        assertEquals(0u, ecOf(-0.0005))
        assertEquals(0u, ecOf(-1.5))
        assertEquals(4_294_967_000u, ecOf(4_294_967.0))
        assertEquals(UInt.MAX_VALUE, ecOf(1e20))
        // non-finite clears the feature bit and writes canonical zero
        val nan = SuggestionMapping.mapRound(round(listOf(entry(editCost = Double.NaN))))
        assertEquals(1, nan.inputs.size)
        assertEquals(0x0005, nan.inputs[0].fm)
        assertEquals(0u, nan.inputs[0].ec)
        renderable(nan.inputs[0])
    }

    private class ManualExecutor : java.util.concurrent.Executor {
        private val q = ArrayDeque<Runnable>()
        override fun execute(command: Runnable) { q.addLast(command) }
        fun drain() { while (q.isNotEmpty()) q.removeFirst().run() }
        fun size() = q.size
    }

    private fun completionInput(sid: ULong) = SuggestionInput(
        s = "2026-12-20T12:00:00Z", wt = 1_797_768_000_000uL, t = 0uL,
        lat = 850uL, mv = "fixture/1", sf = "onscreen", fe = "android",
        lay = "dubeolsik", llay = "us-qwerty", mode = "hangul", ok = "completion",
        cause = "none", eu = "none", ei = 255, ep = "none", ew = 0, ed = 0,
        mr = 4294967295u, kr = 4294967295u, rk = 0, on = 1, sid = sid,
        shown = 1, suggestedWord = "가나", typedWord = "가나",
    )

    @Test
    fun latinLayerRoundMapsModeLayoutClCoCfAndTypoMetadata() {
        val out = SuggestionMapping.mapRound(round(
            listOf(
                entry(rank = 0, text = "opencode", kind = "completion",
                    language = "latin", sourceKind = "compound", typedKeys = 7,
                    score = -1.0, confidencePct = 80),
                entry(rank = 1, text = "hello", kind = "correction",
                    cause = "omission", firstError = 3, typedKeys = 4,
                    language = "latin", sourceKind = "dictionary",
                    score = -2.0, confidencePct = 20),
            ),
            mode = "latin", layout = "dubeolsik", latinLayout = "us-qwerty",
            typedWord = "helo",
        ))
        assertEquals(2, out.inputs.size)
        val comp = out.inputs[0]
        assertEquals("latin", comp.mode)
        assertEquals("dubeolsik", comp.lay)
        assertEquals("us-qwerty", comp.llay)
        assertEquals(2, comp.v)
        assertEquals("latin", comp.cl); assertEquals(0, comp.co)
        assertEquals("compound", comp.ck); assertEquals(80, comp.cf)
        assertEquals(CandidateConfidence.FORMULA, comp.cv); assertEquals("none", comp.mc)
        // Latin/non-lexicon sources never set the Korean M1 context bit/cx
        assertEquals(0x0009, comp.fm)
        assertEquals(0, comp.cx)
        assertEquals("completion", comp.ok); assertEquals("none", comp.cause)
        assertEquals("none", comp.eu); assertEquals(255, comp.ei)
        assertEquals("none", comp.ep); assertEquals(0, comp.ew); assertEquals(0, comp.ed)
        renderable(comp)
        val typo = out.inputs[1]
        assertEquals("latin", typo.cl); assertEquals(0, typo.co)
        assertEquals("dictionary", typo.ck); assertEquals(20, typo.cf)
        assertEquals(0x0009, typo.fm); assertEquals(0, typo.cx)
        assertEquals("typo", typo.ok); assertEquals("omission", typo.cause)
        assertEquals("key", typo.eu); assertEquals(3, typo.ei)
        assertEquals("late", typo.ep); assertEquals(4, typo.ew); assertEquals(1, typo.ed)
        renderable(typo)

        // Opposite Korean row in the Latin layer: cl=hangul, co=1.
        val opp = SuggestionMapping.mapRound(round(
            listOf(entry(rank = 0, text = "안녕", kind = "completion",
                language = "hangul", sourceKind = "lexicon", confidencePct = 100)),
            mode = "latin", layout = "dubeolsik", latinLayout = "us-qwerty",
            typedWord = "dkssud",
        ))
        assertEquals(1, opp.inputs.size)
        val ko = opp.inputs[0]
        assertEquals("latin", ko.mode); assertEquals("dubeolsik", ko.lay)
        assertEquals("us-qwerty", ko.llay)
        assertEquals("hangul", ko.cl); assertEquals(1, ko.co)
        assertEquals("lexicon", ko.ck); assertEquals(100, ko.cf)
        // Opposite Korean lexicon keeps the context bit (ck=lexicon)
        assertEquals(0x000D, ko.fm)
        renderable(ko)
    }

    @Test
    fun latinNonLexiconSourcesClearContextBitEvenWhenContextIsFinite() {
        val out = SuggestionMapping.mapRound(round(
            listOf(
                entry(rank = 0, text = "hello", language = "latin",
                    sourceKind = "dictionary", context = 0.0, confidencePct = 100),
                entry(rank = 1, text = "help", language = "latin",
                    sourceKind = "user", context = -0.5, confidencePct = 0),
            ),
            mode = "latin", layout = "dubeolsik", latinLayout = "us-qwerty",
            typedWord = "hel",
        ))
        assertEquals(2, out.inputs.size)
        for (inp in out.inputs) {
            assertEquals(0x0009, inp.fm)
            assertEquals(0, inp.cx)
            renderable(inp)
        }
        // A Hangul user entry is also non-lexicon/ending: context bit clear.
        val hangulUser = SuggestionMapping.mapRound(round(
            listOf(entry(rank = 0, text = "사용자", language = "hangul",
                sourceKind = "user", context = -0.5, confidencePct = 100)),
            mode = "hangul", typedWord = "사용자",
        ))
        assertEquals(1, hangulUser.inputs.size)
        assertEquals(0x0009, hangulUser.inputs[0].fm)
        assertEquals(0, hangulUser.inputs[0].cx)
        renderable(hangulUser.inputs[0])
    }

    @Test
    fun latinOppositeSelectionSettlesKeptWithModeChangeAndLatinLayout() {
        TraceSession.begin()
        val dir = File(System.getProperty("java.io.tmpdir"), "mapping-latin-v2-${System.nanoTime()}")
        try {
            val manual = ManualExecutor()
            val w = SuggestionRecordWriter(dir, true)
            val q = SuggestionCommandQueue(w, manual)
            val input = SuggestionMapping.mapRound(round(
                listOf(entry(rank = 0, text = "안녕", kind = "completion",
                    language = "hangul", sourceKind = "lexicon", confidencePct = 100)),
                mode = "latin", layout = "dubeolsik", latinLayout = "us-qwerty",
                typedWord = "dkssud",
            )).inputs.single()
            val h = q.suggestionRound(1uL, 1_000_000uL, 1_797_768_000_000uL, listOf(input))
            assertNotNull(h)
            assertTrue(q.tap(h!!, 0, 1_050_000uL))
            manual.drain()
            val kept = w.readSlotForTest(h.seqs[0].toULong())
            assertNotNull(kept)
            assertEquals("kept", kept!!.oc)
            assertEquals("latin", kept.mode)
            assertEquals("dubeolsik", kept.lay)
            assertEquals("us-qwerty", kept.llay)
            assertEquals("hangul", kept.cl)
            assertEquals(1, kept.co)
            assertEquals("lexicon", kept.ck)
            assertEquals(100, kept.cf)
            assertEquals(CandidateConfidence.FORMULA, kept.cv)
            assertEquals("hangul", kept.mc)
            // With no mode record change, kept mc is none.
            val dom = SuggestionMapping.mapRound(round(
                listOf(entry(rank = 0, text = "가나", kind = "completion",
                    language = "hangul", sourceKind = "lexicon", confidencePct = 100)),
                mode = "hangul", typedWord = "가나",
            )).inputs.single()
            val h2 = q.suggestionRound(2uL, 2_000_000uL, 1_797_768_000_000uL, listOf(dom))
            assertNotNull(h2)
            assertTrue(q.tap(h2!!, 0, 2_050_000uL))
            manual.drain()
            val kept2 = w.readSlotForTest(h2.seqs[0].toULong())!!
            assertEquals("none", kept2.mc)
        } finally {
            dir.deleteRecursively()
            TraceSession.end()
        }
    }

    @Test
    fun queueTapSettlesKeptWithSameTapUsAndModeSwitchFinishInput() {
        TraceSession.begin()
        val dir = File(System.getProperty("java.io.tmpdir"), "mapping-queue-${System.nanoTime()}")
        try {
            val manual = ManualExecutor()
            val w = SuggestionRecordWriter(dir, true)
            val q = SuggestionCommandQueue(w, manual)
            val h = q.suggestionRound(1uL, 1_000_000uL, 1_797_768_000_000uL,
                listOf(completionInput(1uL)))
            assertNotNull(h)
            // tap queued immediately behind WriteRound: select + boundary in one command
            assertTrue(q.tap(h!!, 0, 1_050_000uL))
            manual.drain()
            val kept = w.readSlotForTest(h.seqs[0].toULong())
            assertNotNull(kept)
            assertEquals("kept", kept!!.oc)
            assertEquals(50uL, kept.sd)
            assertEquals(50uL, kept.dt)

            // mode switch settles an unselected pending round mode-switched
            val h2 = q.suggestionRound(2uL, 2_000_000uL, 1_797_768_001_000uL,
                listOf(completionInput(2uL)))
            assertNotNull(h2)
            q.modeSwitched(h2!!, 2_100_000uL)
            manual.drain()
            val ms = w.readSlotForTest(h2.seqs[0].toULong())
            assertEquals("mode-switched", ms!!.oc)
            assertEquals(100uL, ms.dt)

            // finishInput settles pending unselected unknown then ingests (sink null no-op)
            val h3 = q.suggestionRound(3uL, 3_000_000uL, 1_797_768_002_000uL,
                listOf(completionInput(3uL)))
            assertNotNull(h3)
            q.finishInput(3_200_000uL)
            manual.drain()
            val fin = w.readSlotForTest(h3!!.seqs[0].toULong())
            assertEquals("unknown", fin!!.oc)
            assertEquals(200uL, fin.dt)
        } finally {
            dir.deleteRecursively()
            TraceSession.end()
        }
    }

    @Test
    fun optInWithoutTracingHasValidSessionAndTimes() {
        TraceSession.end()
        val dir = File(System.getProperty("java.io.tmpdir"), "mapping-clock-${System.nanoTime()}")
        try {
            // service begins the session when the build flag/opt-in arms it
            TraceSession.begin()
            val manual = ManualExecutor()
            val w = SuggestionRecordWriter(dir, false)
            val q = SuggestionCommandQueue(w, manual)
            q.setEnabled(true, 500_000uL)
            val h = q.suggestionRound(11uL, 1_250_000uL, 1_797_768_000_000uL,
                listOf(completionInput(11uL)))
            assertNotNull(h)
            assertTrue(q.tap(h!!, 0, 1_300_000uL))
            manual.drain()
            val rec = w.readSlotForTest(h.seqs[0].toULong())
            assertNotNull(rec)
            assertTrue(rec!!.s.isNotEmpty())
            assertEquals(1_250uL, rec.t) // ms floor-div from session us
            assertEquals(850uL, rec.lat)
            assertEquals(50uL, rec.sd)
            assertEquals(50uL, rec.dt)
        } finally {
            dir.deleteRecursively()
            TraceSession.end()
        }
    }

    @Test
    fun optInOffResetStillDeletesAndRingHasNoSyntheticWords() {
        val dir = File(System.getProperty("java.io.tmpdir"), "mapping-reset-${System.nanoTime()}")
        try {
            val session = SuggestionRecordSession(dir, enabled = true, installIngestSink = false)
            val r = round(listOf(entry(text = "합성단어")))
            val handle = session.offerRound(r, 1_000uL, 1_797_768_000_000uL)
            assertNotNull(handle)
            // Wait for the FIFO writer to create and populate the ring BEFORE
            // reset, so the no-synthetic-word byte assertion is not vacuous.
            val ring = File(dir, SuggestionRecordWriter.RING_FILE)
            val deadline = System.nanoTime() + 5_000_000_000L
            var bytes = ByteArray(0)
            while (System.nanoTime() < deadline) {
                if (ring.isFile) {
                    bytes = ring.readBytes()
                    val text = String(bytes, Charsets.ISO_8859_1)
                    if (bytes.size == SuggestionRecordWriter.FILE_BYTES && text.contains("\"fe\":\"android\"")) break
                }
                Thread.sleep(10)
            }
            assertTrue("ring was written before reset: ${bytes.size}",
                bytes.size == SuggestionRecordWriter.FILE_BYTES)
            assertTrue("record was actually written",
                String(bytes, Charsets.ISO_8859_1).contains("\"fe\":\"android\""))
            assertFalse("raw candidate text must not appear in ring bytes",
                String(bytes, Charsets.UTF_8).contains("합성단어"))
            assertFalse("typed text must not appear in ring bytes",
                String(bytes, Charsets.UTF_8).contains("가나"))
            // FIFO executor: disable settles pending, reset deletes key+ring+state.
            session.setEnabled(false, 2_000uL)
            session.reset(3_000uL)
            session.shutdown(4_000uL)
            assertFalse(File(dir, SuggestionRecordWriter.KEY_FILE).exists())
            assertFalse(File(dir, SuggestionRecordWriter.RING_FILE).exists())
            assertFalse(File(dir, SuggestionRecordWriter.STATE_A).exists())
            assertFalse(File(dir, SuggestionRecordWriter.STATE_B).exists())
        } finally {
            dir.deleteRecursively()
        }
    }
    @Test
    fun mixedStemParticleMapsLatinNoModeSwitchAndRejectsContradictions() {
        val out = SuggestionMapping.mapRound(round(
            listOf(entry(rank = 0, text = "sample은", kind = "completion",
                language = "latin", sourceKind = "mixed", typedKeys = 9,
                score = -1.0, context = 0.0, confidencePct = 100)),
            mode = "latin", layout = "dubeolsik", latinLayout = "us-qwerty",
            typedWord = "samplejgs",
        ))
        assertEquals(1, out.inputs.size)
        val inp = out.inputs[0]
        assertEquals("latin", inp.mode)
        assertEquals("latin", inp.cl); assertEquals(0, inp.co)
        assertEquals("mixed", inp.ck)
        assertEquals("completion", inp.ok); assertEquals("none", inp.mc)
        assertEquals(0x0009, inp.fm); assertEquals(0, inp.cx)
        val rec = renderable(inp)
        assertEquals("mixed", rec.ck)
        assertEquals("latin", rec.cl); assertEquals(0, rec.co)
        // Contradictory mixed mappings skip the whole round before recording.
        val hangulMixed = SuggestionMapping.mapRound(round(
            listOf(entry(rank = 0, text = "sample은", kind = "completion",
                language = "hangul", sourceKind = "mixed", confidencePct = 100)),
            mode = "latin", layout = "dubeolsik", latinLayout = "us-qwerty",
            typedWord = "samplejgs",
        ))
        assertTrue(hangulMixed.inputs.isEmpty())
        assertTrue(hangulMixed.diagnostics.isNotEmpty())
        val typoMixed = SuggestionMapping.mapRound(round(
            listOf(entry(rank = 0, text = "sample은", kind = "correction",
                cause = "omission", firstError = 0, language = "latin",
                sourceKind = "mixed", typedKeys = 9, confidencePct = 100)),
            mode = "latin", layout = "dubeolsik", latinLayout = "us-qwerty",
            typedWord = "samplejgs",
        ))
        assertTrue(typoMixed.inputs.isEmpty())
        assertTrue(typoMixed.diagnostics.isNotEmpty())
        // A mixed candidate inside a Hangul-mode round is a whole-round skip
        // (one bad entry skips the round; never writes a partial round).
        val hangulModeMixed = SuggestionMapping.mapRound(round(
            listOf(entry(rank = 0, text = "sample은", kind = "completion",
                language = "latin", sourceKind = "mixed", confidencePct = 100)),
            mode = "hangul", layout = "dubeolsik", latinLayout = "us-qwerty",
            typedWord = "samplejgs",
        ))
        assertTrue(hangulModeMixed.inputs.isEmpty())
        assertTrue(hangulModeMixed.diagnostics.isNotEmpty())
    }

}
