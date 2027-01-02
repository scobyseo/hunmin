/*
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * SuggestionRecordWriterTest — pins the Kotlin writer to tests/suggestion/vector.json
 * and exercises key/ring/ingest/secure/reset behaviour (FE25 / #428).
 */
package org.hunmin.ime

import java.io.File
import java.io.RandomAccessFile
import org.json.JSONArray
import org.json.JSONObject
import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class SuggestionRecordWriterTest {

    private fun fixtureFile(): File {
        val root = System.getenv("HUNMIN_REPO_ROOT") ?: "../../../.."
        return File(root, "tests/suggestion/vector.json")
    }

    private fun fixture(): JSONObject = JSONObject(fixtureFile().readText(Charsets.UTF_8))

    private fun jstr(o: JSONObject, k: String): String? =
        if (o.has(k) && !o.isNull(k)) o.getString(k) else null

    private fun ju64(o: JSONObject, k: String): ULong = o.get(k).toString().toULong()

    private fun inputFromJson(o: JSONObject): SuggestionInput {
        fun s(k: String) = jstr(o, k)
        fun i(k: String, d: Int) = if (o.has(k)) o.getInt(k) else d
        return SuggestionInput(
            seq = if (o.has("seq")) ju64(o, "seq") else 0u,
            s = s("s"),
            wt = if (o.has("wt")) ju64(o, "wt") else 0u,
            t = if (o.has("t")) ju64(o, "t") else 0u,
            dt = if (o.has("dt")) ju64(o, "dt") else null,
            sd = if (o.has("sd")) ju64(o, "sd") else null,
            lat = if (o.has("lat")) ju64(o, "lat") else 0u,
            mv = s("mv") ?: "",
            sf = s("sf") ?: "physical",
            fe = s("fe") ?: "tsf",
            lay = s("lay") ?: "sin3-p2-basic",
            llay = s("llay"),
            mode = s("mode") ?: "hangul",
            ok = s("ok") ?: "completion",
            cause = s("cause") ?: "none",
            eu = s("eu") ?: "none",
            ei = i("ei", 255),
            ep = s("ep") ?: "none",
            ew = i("ew", 0),
            ed = i("ed", 0),
            gm = i("gm", 0),
            fm = i("fm", 0),
            fq = i("fq", 0),
            mr = if (o.has("mr")) ju64(o, "mr").toUInt() else 4294967295u,
            cx = i("cx", 0),
            ec = if (o.has("ec")) ju64(o, "ec").toUInt() else 0u,
            kf = i("kf", 0),
            kr = if (o.has("kr")) ju64(o, "kr").toUInt() else 4294967295u,
            keyLayout = s("key_layout"),
            keyCode = i("key_code", 0),
            sc = i("sc", 0),
            rk = i("rk", 0),
            on = i("on", 1),
            sid = if (o.has("sid")) ju64(o, "sid") else 0u,
            shown = i("shown", 0),
            oc = s("oc"),
            suggestedWord = s("suggested_word"),
            typedWord = s("typed_word"),
            prevWord = s("prev_word"),
            finalWord = s("final_word"),
            v = if (o.has("v")) o.getInt("v") else 1,
            cl = s("cl"),
            co = if (o.has("co")) o.getInt("co") else null,
            ck = s("ck"),
            cf = if (o.has("cf")) o.getInt("cf") else null,
            cv = s("cv"),
            mc = s("mc"),
        )
    }

    @Test fun fixturePinsFieldOrderAndKeyId() {
        val f = fixture()
        val key = SuggestionRecordWriter.unhex(f.getString("test_key_hex"))!!
        assertEquals(32, key.size)
        assertEquals(f.getString("key_id_hex"), SuggestionRecordWriter.keyIdHex(key))
    }

    @Test fun fixturePinsHmacVectors() {
        val f = fixture()
        val key = SuggestionRecordWriter.unhex(f.getString("test_key_hex"))!!
        val hv = f.getJSONArray("hmac_vectors")
        for (i in 0 until hv.length()) {
            val o = hv.getJSONObject(i)
            val domain = o.getString("domain")
            val payload = if (o.has("payload_hex"))
                SuggestionRecordWriter.unhex(o.getString("payload_hex"))!!
            else o.getString("payload").toByteArray(Charsets.UTF_8)
            assertEquals(
                "hmac $domain",
                o.getString("tag"),
                SuggestionRecordWriter.hmac16Hex(key, domain, payload),
            )
        }
        val rv = f.getJSONArray("hmac_raw_vectors")
        for (i in 0 until rv.length()) {
            val o = rv.getJSONObject(i)
            val k = SuggestionRecordWriter.unhex(o.getString("key_hex"))!!
            val m = SuggestionRecordWriter.unhex(o.getString("message_hex"))!!
            assertEquals(o.getString("tag"), SuggestionRecordWriter.hex(SuggestionRecordWriter.hmac16Raw(k, m)))
        }
    }

    @Test fun fixturePinsCanonicalRecordBytes() {
        val f = fixture()
        val key = SuggestionRecordWriter.unhex(f.getString("test_key_hex"))!!
        val cases = f.getJSONArray("cases")
        var maxLen = 0
        for (i in 0 until cases.length()) {
            val c = cases.getJSONObject(i)
            val inp = inputFromJson(c.getJSONObject("input"))
            val rec = SuggestionRecordWriter.buildRecord(key, inp)
            val line = SuggestionRecordWriter.renderRecord(rec)
            assertEquals("case ${c.getString("name")}", c.getString("expect"), line)
            val parsed = SuggestionRecordWriter.parseLine(line.toByteArray(Charsets.US_ASCII))
            assertEquals(line, SuggestionRecordWriter.renderRecord(parsed))
            maxLen = maxOf(maxLen, line.length)
        }
        assertEquals(f.getInt("max_line_bytes"), maxLen)
        assertTrue(maxLen <= SuggestionRecordWriter.MAX_LINE)
        val v2cases = f.getJSONArray("v2_cases")
        var maxLenV2 = 0
        for (i in 0 until v2cases.length()) {
            val c = v2cases.getJSONObject(i)
            val inp = inputFromJson(c.getJSONObject("input"))
            val rec = SuggestionRecordWriter.buildRecord(key, inp)
            assertEquals(2, rec.v)
            val line = SuggestionRecordWriter.renderRecord(rec)
            assertEquals("v2 case ${c.getString("name")}", c.getString("expect"), line)
            val parsed = SuggestionRecordWriter.parseLine(line.toByteArray(Charsets.US_ASCII))
            assertEquals(2, parsed.v)
            assertEquals(line, SuggestionRecordWriter.renderRecord(parsed))
            maxLenV2 = maxOf(maxLenV2, line.length)
        }
        assertEquals(f.getInt("max_line_bytes_v2"), maxLenV2)
        assertTrue(maxLenV2 <= SuggestionRecordWriter.MAX_LINE)
    }

    @Test fun fixturePinsNegativeRejections() {
        val f = fixture()
        val neg = f.getJSONArray("negative_cases")
        for (i in 0 until neg.length()) {
            val c = neg.getJSONObject(i)
            val line = c.getString("line").toByteArray(Charsets.UTF_8)
            var rejected = false
            try {
                SuggestionRecordWriter.parseLine(line)
            } catch (e: Exception) {
                rejected = true
            }
            assertTrue("negative case ${c.getString("name")} was accepted", rejected)
        }
        val neg2 = f.getJSONArray("v2_negative_cases")
        for (i in 0 until neg2.length()) {
            val c = neg2.getJSONObject(i)
            val line = c.getString("line").toByteArray(Charsets.UTF_8)
            var rejected = false
            try {
                SuggestionRecordWriter.parseLine(line)
            } catch (e: Exception) {
                rejected = true
            }
            assertTrue("v2 negative case ${c.getString("name")} was accepted", rejected)
        }
    }

    @Test fun fixturePinsRingBytesAndRecovery() {
        val f = fixture()
        val key = SuggestionRecordWriter.unhex(f.getString("test_key_hex"))!!
        val kid = SuggestionRecordWriter.keyIdBytes(key)
        val writer = SuggestionRecordWriter(null, false)
        val rc = f.getJSONArray("ring_cases")
        for (i in 0 until rc.length()) {
            val c = rc.getJSONObject(i)
            val name = c.getString("name")
            if (c.has("header_fields") && c.has("header_hex")) {
                val hf = c.getJSONObject("header_fields")
                val schema = if (hf.has("schema")) hf.getInt("schema") else 2
                val h = SuggestionRecordWriter.Header(
                    schema = schema,
                    generation = hf.getLong("generation"),
                    writeSeq = hf.get("write_seq").toString().toULong(),
                    ingestSeq = hf.get("ingest_seq").toString().toULong(),
                    droppedOverflow = hf.getLong("dropped_overflow"),
                    droppedExpired = hf.getLong("dropped_expired"),
                    droppedEncode = hf.getLong("dropped_encode"),
                    droppedCorrupt = hf.getLong("dropped_corrupt"),
                    keyId = SuggestionRecordWriter.unhex(hf.getString("key_id"))!!,
                    lastWallMs = hf.get("last_wall_ms").toString().toULong(),
                    droppedOldSchema = if (hf.has("dropped_old_schema")) hf.getLong("dropped_old_schema") else 0L,
                )
                assertEquals(name, c.getString("header_hex"), SuggestionRecordWriter.hex(writer.encodeHeaderForTest(h)))
            }
            if (c.has("slot_hex") && c.has("slot_line")) {
                val slot = writer.encodeSlot(c.getString("slot_line"))
                assertEquals(name, c.getString("slot_hex"), SuggestionRecordWriter.hex(slot))
                val (st, rec) = writer.decodeSlot(slot, c.getInt("slot_index"), kid)
                assertEquals(1, st)
                assertNotNull(rec)
            }
            if (c.has("torn_slot_hex")) {
                val torn = SuggestionRecordWriter.unhex(c.getString("torn_slot_hex"))!!
                val (st, _) = writer.decodeSlot(torn, c.getInt("slot_index"), kid)
                assertEquals(-1, st)
            }
            if (name.contains("both-headers-fail-recovery")) {
                val dir = tempDir("suggestion-recovery")
                try {
                    val ring = File(dir, SuggestionRecordWriter.RING_FILE)
                    RandomAccessFile(ring, "rw").use { raf ->
                        raf.setLength(SuggestionRecordWriter.FILE_BYTES.toLong())
                        val bad = SuggestionRecordWriter.unhex(c.getString("header_hex"))!!
                        val slot = SuggestionRecordWriter.unhex(c.getString("slot_hex"))!!
                        raf.seek(0); raf.write(bad)
                        raf.seek(128); raf.write(bad)
                        raf.seek(256L + c.getInt("slot_index") * 1024L); raf.write(slot)
                    }
                    val lr = writer.loadRingForTest(dir, kid)
                    assertNotNull(lr)
                    assertTrue(lr!!.recovered)
                    assertEquals(c.get("recovery_write_seq").toString().toULong(), lr.header.writeSeq)
                    assertEquals(c.get("recovery_ingest_seq").toString().toULong(), lr.header.ingestSeq)
                    assertEquals(c.getLong("recovery_dropped_corrupt"), lr.header.droppedCorrupt)
                } finally {
                    dir.deleteRecursively()
                }
            }
        }
    }

    private fun tempDir(prefix: String): File {
        val d = File(System.getProperty("java.io.tmpdir"), "$prefix-${System.nanoTime()}")
        d.mkdirs()
        return d
    }

    private fun freshInput(
        sid: ULong = 1u, rk: Int = 0, on: Int = 1, t: ULong = 100u,
        wt: ULong = System.currentTimeMillis().toULong(), shown: Int = 1,
    ) = SuggestionInput(
        s = "2026-12-20T12:00:00Z",
        wt = wt,
        t = t,
        lat = 800u,
        mv = "rules-1",
        sf = "physical",
        fe = "android",
        lay = "dubeolsik",
        mode = "hangul",
        ok = "completion",
        cause = "none",
        eu = "none",
        ei = 255,
        ep = "none",
        ew = 0,
        ed = 0,
        rk = rk,
        on = on,
        sid = sid,
        shown = shown,
        suggestedWord = "안녕",
        typedWord = "안녕",
    )

    private fun topHeader(writer: SuggestionRecordWriter, dir: File): SuggestionRecordWriter.Header {
        val raf = RandomAccessFile(File(dir, SuggestionRecordWriter.RING_FILE), "rw")
        try {
            val raw = Array(2) { ByteArray(128) }
            raf.seek(0); raf.readFully(raw[0])
            raf.seek(128); raf.readFully(raw[1])
            val h0 = writer.decodeHeaderForTest(raw[0]).second
            val h1 = writer.decodeHeaderForTest(raw[1]).second
            return when {
                h0 == null && h1 == null -> throw AssertionError("no valid header")
                h0 == null -> h1!!
                h1 == null -> h0
                h1.generation > h0.generation -> h1
                else -> h0
            }
        } finally { raf.close() }
    }

    @Test fun optOutAndSecureWriteNothing() {
        TraceSession.end()
        val dirDisabled = tempDir("suggestion-off").let { it.deleteRecursively(); it }
        val wOff = SuggestionRecordWriter(dirDisabled, false)
        assertFalse(wOff.write(freshInput()).ok)
        assertFalse(dirDisabled.exists())

        val dirSecure = tempDir("suggestion-secure").let { it.deleteRecursively(); it }
        val wSec = SuggestionRecordWriter(dirSecure, true)
        wSec.setSecure(true)
        assertFalse(wSec.write(freshInput()).ok)
        assertFalse(dirSecure.exists())

        // Returning to a non-secure field allows writing; secure entry itself
        // never created files.
        wSec.setSecure(false)
        val r = wSec.write(freshInput())
        assertTrue(r.ok)
        assertTrue(dirSecure.exists())
        assertEquals(32, File(dirSecure, SuggestionRecordWriter.KEY_FILE).length().toInt())
        assertEquals(SuggestionRecordWriter.FILE_BYTES.toLong(), File(dirSecure, SuggestionRecordWriter.RING_FILE).length())
    }

    @Test fun selectedUncommittedStaysPendingAndStaleSettleDoesNotOverwrite() {
        TraceSession.begin()
        val dir = tempDir("suggestion-life")
        try {
            val w = SuggestionRecordWriter(dir, true)
            val r = w.write(freshInput())
            assertTrue(r.ok)
            assertEquals(1uL, r.seq)
            val rounds = ArrayList<List<SuggestionRecord>>()
            val sink = { recs: List<SuggestionRecord> -> rounds.add(recs); true }
            assertEquals(0, w.ingest(sink))
            assertEquals(0, rounds.size)
            assertEquals(0, w.select(r.seq, 50u))
            assertEquals(0, w.ingest(sink))
            assertEquals(0, rounds.size)
            assertEquals(0, w.settle(r.seq, "kept", 200u, 50u, null))
            assertEquals(0, w.ingest(sink))
            assertEquals(1, rounds.size)
            val rec = rounds[0][0]
            assertEquals("kept", rec.oc)
            assertEquals(200uL, rec.dt)
            assertEquals(50uL, rec.sd)
            val before = File(dir, SuggestionRecordWriter.RING_FILE).readBytes()
            assertEquals(1, w.settle(r.seq, "backspace-undone", 10u, 50u, null))
            assertArrayEquals(before, File(dir, SuggestionRecordWriter.RING_FILE).readBytes())
            assertEquals(0, w.ingest(sink))
            assertEquals(1, rounds.size)
        } finally {
            dir.deleteRecursively()
            TraceSession.end()
        }
    }

    @Test fun multiCandidateRoundWaitsForAllMembersAndNotChosenIsNotDismissed() {
        TraceSession.begin()
        val dir = tempDir("suggestion-multi")
        try {
            val w = SuggestionRecordWriter(dir, true)
            val a = w.write(freshInput(sid = 7u, rk = 0, on = 2, t = 10u))
            val b = w.write(freshInput(sid = 7u, rk = 1, on = 2, t = 10u))
            assertTrue(a.ok && b.ok)
            val rounds = ArrayList<List<SuggestionRecord>>()
            val sink = { recs: List<SuggestionRecord> -> rounds.add(recs); true }
            assertEquals(0, w.select(a.seq, 30u))
            // select settles the other shown member as not-chosen automatically
            assertEquals(1, w.settle(b.seq, "not-chosen", 30u, null, null))
            val bRec = w.readSlotForTest(b.seq)
            assertNotNull(bRec)
            assertEquals("not-chosen", bRec!!.oc)
            assertEquals(0, w.ingest(sink))
            assertEquals(0, rounds.size)
            assertEquals(0, w.settle(a.seq, "kept", 100u, 30u, null))
            assertEquals(0, w.ingest(sink))
            assertEquals(1, rounds.size)
            assertEquals(2, rounds[0].size)
            assertTrue(rounds[0].any { it.oc == "not-chosen" })
            assertTrue(rounds[0].any { it.oc == "kept" })
        } finally {
            dir.deleteRecursively()
            TraceSession.end()
        }
    }

    @Test fun overflowExpiryTornAndReset() {
        TraceSession.begin()
        val dir = tempDir("suggestion-ring")
        try {
            val w = SuggestionRecordWriter(dir, true)
            val key = File(dir, SuggestionRecordWriter.KEY_FILE)
            val r = w.write(freshInput(wt = (System.currentTimeMillis() - 2 * 3600_000L).toULong()))
            assertTrue(r.ok)
            // Fake a ring that already has write_seq=SLOT_COUNT so the next seq
            // wraps onto slot 0 (seq 1) and counts one overflow.
            val kid = SuggestionRecordWriter.keyIdBytes(File(dir, SuggestionRecordWriter.KEY_FILE).readBytes())
            val h = SuggestionRecordWriter.Header(
                generation = 3, writeSeq = SuggestionRecordWriter.SLOT_COUNT.toULong(),
                ingestSeq = 0u, keyId = kid,
                lastWallMs = System.currentTimeMillis().toULong(),
            )
            RandomAccessFile(File(dir, SuggestionRecordWriter.RING_FILE), "rw").use { raf ->
                raf.seek(128); raf.write(w.encodeHeaderForTest(h))
            }
            val r2 = w.write(freshInput(sid = 2u))
            assertTrue(r2.ok)
            assertEquals((SuggestionRecordWriter.SLOT_COUNT + 1).toULong(), r2.seq)
            val hdr = topHeader(w, dir)
            assertEquals((SuggestionRecordWriter.SLOT_COUNT + 1).toULong(), hdr.writeSeq)
            assertEquals(1L, hdr.droppedOverflow)
            assertEquals(1uL, hdr.ingestSeq)

            // Reset removes key, ring and snapshots.
            assertTrue(w.reset())
            assertFalse(File(dir, SuggestionRecordWriter.KEY_FILE).exists())
            assertFalse(File(dir, SuggestionRecordWriter.RING_FILE).exists())
            assertFalse(File(dir, SuggestionRecordWriter.STATE_A).exists())
            assertFalse(File(dir, SuggestionRecordWriter.STATE_B).exists())
        } finally {
            dir.deleteRecursively()
            TraceSession.end()
        }
        // Expired pending round and torn slot.
        TraceSession.begin()
        val d2 = tempDir("suggestion-exp")
        try {
            val w = SuggestionRecordWriter(d2, true)
            val oldWall = (System.currentTimeMillis() - 2 * 3600_000L).toULong()
            val old = w.write(freshInput(), suggestionUs = 0uL, wallMs = oldWall)
            assertTrue(old.ok)
            val rounds = ArrayList<List<SuggestionRecord>>()
            assertEquals(0, w.ingest { recs -> rounds.add(recs); true })
            assertEquals(0, rounds.size)
            assertTrue(topHeader(w, d2).droppedExpired >= 1L)

            val torn = w.write(freshInput(sid = 3u))
            assertTrue(torn.ok)
            val ringFile = File(d2, SuggestionRecordWriter.RING_FILE)
            RandomAccessFile(ringFile, "rw").use { raf ->
                val idx = ((torn.seq - 1u) % SuggestionRecordWriter.SLOT_COUNT.toULong()).toInt()
                raf.seek(256L + idx * 1024L + 5L)
                val b = raf.read()
                raf.seek(256L + idx * 1024L + 5L)
                raf.write(b xor 0x5A)
            }
            val beforeHeader = topHeader(w, d2)
            assertEquals(0, w.ingest { recs -> rounds.add(recs); true })
            assertEquals(0, rounds.size)
            assertTrue(topHeader(w, d2).droppedCorrupt > beforeHeader.droppedCorrupt)
        } finally {
            d2.deleteRecursively()
            TraceSession.end()
        }
    }
    @Test fun secureEntrySettlesSelectedUncommittedAsUnknownPreservingSd() {
        TraceSession.begin()
        val dir = tempDir("suggestion-secure-sel")
        try {
            val w = SuggestionRecordWriter(dir, true)
            val r = w.write(freshInput())
            assertTrue(r.ok)
            assertEquals(0, w.select(r.seq, 50u))
            w.setSecure(true)
            val rec = w.readSlotForTest(r.seq)
            assertNotNull(rec)
            assertEquals("unknown", rec!!.oc)
            assertEquals(50uL, rec.sd)
            assertFalse(w.write(freshInput(sid = 2u)).ok)
            assertEquals(r.seq, w.readSlotForTest(r.seq)!!.seq)
            w.setSecure(false)
            val r2 = w.write(freshInput(sid = 3u))
            assertTrue(r2.ok)
            assertEquals(2uL, r2.seq)
        } finally {
            dir.deleteRecursively()
            TraceSession.end()
        }
    }

    @Test fun newRoundBoundarySettlesPreviousPending() {
        TraceSession.begin()
        val dir = tempDir("suggestion-boundary")
        try {
            val w = SuggestionRecordWriter(dir, true)
            val a = w.write(freshInput(sid = 11u))
            assertTrue(a.ok)
            assertEquals(0, w.select(a.seq, 20u))
            val b = w.write(freshInput(sid = 12u))
            assertTrue(b.ok)
            val aRec = w.readSlotForTest(a.seq)
            assertNotNull(aRec)
            assertEquals("unknown", aRec!!.oc)
            assertEquals(20uL, aRec.sd)
            assertEquals("pending", w.readSlotForTest(b.seq)!!.oc)
            val rounds = ArrayList<List<SuggestionRecord>>()
            assertEquals(0, w.ingest { recs -> rounds.add(recs); true })
            assertEquals(1, rounds.size)
            assertEquals("unknown", rounds[0][0].oc)
        } finally {
            dir.deleteRecursively()
            TraceSession.end()
        }
    }

    @Test fun roundBoundaryUsesFinalWordForDismissedVersusRetyped() {
        TraceSession.begin()
        val dir = tempDir("suggestion-boundary-fw")
        try {
            val w = SuggestionRecordWriter(dir, true)
            val a = w.write(freshInput(sid = 21u))
            val b = w.write(freshInput(sid = 22u))
            assertTrue(a.ok && b.ok)
            assertEquals("unknown", w.readSlotForTest(a.seq)!!.oc)
            val c = w.write(freshInput(sid = 23u))
            assertTrue(c.ok)
            assertEquals("unknown", w.readSlotForTest(b.seq)!!.oc)
            val d = w.write(freshInput(sid = 24u))
            assertTrue(d.ok)
            assertEquals("unknown", w.readSlotForTest(c.seq)!!.oc)
            assertEquals(0, w.roundBoundary("다른말"))
            assertEquals("retyped", w.readSlotForTest(d.seq)!!.oc)
        } finally {
            dir.deleteRecursively()
            TraceSession.end()
        }
    }

    @Test fun sinkRejectionIsTransactionalAndNotShownIsFiltered() {
        TraceSession.begin()
        val dir = tempDir("suggestion-txn")
        try {
            val w = SuggestionRecordWriter(dir, true)
            val a = w.write(freshInput(sid = 31u))
            val b = w.write(freshInput(sid = 32u))
            assertTrue(a.ok && b.ok)
            // a was settled unknown at the new-suggestion boundary (no final word).
            assertEquals("unknown", w.readSlotForTest(a.seq)!!.oc)
            assertEquals(0, w.settle(b.seq, "dismissed", 10u, null, null))
            var calls = 0
            assertEquals(-1, w.ingest { _ -> calls++; calls != 2 })
            assertEquals(2, calls)
            val seen = ArrayList<String>()
            assertEquals(0, w.ingest { recs -> recs.forEach { seen.add(it.oc) }; true })
            assertEquals(2, seen.size)
            assertTrue(seen.contains("unknown"))
            assertTrue(seen.contains("dismissed"))
            val ns = w.write(freshInput(sid = 33u, shown = 0))
            assertTrue(ns.ok)
            var nsCalls = 0
            assertEquals(0, w.ingest { _ -> nsCalls++; true })
            assertEquals(0, nsCalls)
        } finally {
            dir.deleteRecursively()
            TraceSession.end()
        }
    }

    @Test fun shutdownSettlesPendingSuggestionsForNextSession() {
        TraceSession.begin()
        val dir = tempDir("suggestion-shutdown")
        try {
            val w = SuggestionRecordWriter(dir, true)
            val a = w.write(freshInput(sid = 41u))
            assertTrue(a.ok)
            assertEquals(0, w.select(a.seq, 25u))
            val b = w.write(freshInput(sid = 42u))
            assertTrue(b.ok)
            // a became unknown at the new-suggestion boundary; b is pending unselected.
            assertEquals("unknown", w.readSlotForTest(a.seq)!!.oc)
            w.shutdown()
            val w2 = SuggestionRecordWriter(dir, true)
            val rounds = ArrayList<List<SuggestionRecord>>()
            assertEquals(0, w2.ingest { recs -> rounds.add(recs); true })
            assertEquals(2, rounds.size)
            val ocs = rounds.flatten().map { it.oc }.toSet()
            assertTrue(!ocs.contains("kept"))
            assertTrue(ocs.contains("unknown"))
            w2.shutdown()
        } finally {
            dir.deleteRecursively()
            TraceSession.end()
        }
    }

    @Test fun secureEditorFlagAndDefaultBuildGate() {
        assertEquals(
            true,
            HunminInputMethodService.isSecureEditorInfo(
                0, HunminInputMethodService.FLAG_NO_PERSONALIZED_LEARNING
            )
        )
        assertEquals(false, HunminInputMethodService.isSecureEditorInfo(0, 0))
        assertEquals(15_000L, HunminInputMethodService.SUGGESTION_INGEST_TIMER_MS)
        assertEquals(true, HunminInputMethodService.shouldSuggestionTimerRun(true, false))
        assertEquals(false, HunminInputMethodService.shouldSuggestionTimerRun(true, true))
        assertEquals(false, HunminInputMethodService.shouldSuggestionTimerRun(false, false))
        // FE27 E7: a hidden window never keeps the 15 s ingest timer running.
        assertEquals(false, HunminInputMethodService.shouldSuggestionTimerRun(true, false, windowVisible = false))
        assertEquals(true, HunminInputMethodService.shouldSuggestionTimerRun(true, false, windowVisible = true))
        val d = File(System.getProperty("java.io.tmpdir"), "suggestion-gate-${System.nanoTime()}")
        try {
            val integration = createSuggestionRecordIntegration(d, true)
            if (HunminSuggestionBuildFlag.ENABLED) {
                assertNotNull(integration)
                integration?.shutdown(0uL)
            } else {
                assertNull(integration)
            }
            assertFalse(d.exists())
        } finally {
            d.deleteRecursively()
        }
    }

    @Test fun fixturePinsNfVectorsAndNfdRecordPair() {
        val f = fixture()
        val key = SuggestionRecordWriter.unhex(f.getString("test_key_hex"))!!
        val nf = f.getJSONArray("nf_vectors")
        for (i in 0 until nf.length()) {
            val v = nf.getJSONObject(i)
            val input = SuggestionRecordWriter.unhex(v.getString("input_hex"))!!
            val expected = SuggestionRecordWriter.unhex(v.getString("expected_hex"))!!
            val got = SuggestionRecordWriter.nfBytes(input)
            assertArrayEquals("nf vector ${v.getString("name")}", expected, got)
            assertArrayEquals("nf idempotent ${v.getString("name")}", expected,
                SuggestionRecordWriter.nfBytes(expected))
        }
        val pair = f.getJSONObject("nf_record_pair")
        val cases = f.getJSONArray("cases")
        var nfc: String? = null
        var nfd: String? = null
        for (i in 0 until cases.length()) {
            val c = cases.getJSONObject(i)
            if (c.getString("name") == pair.getString("nfc_case")) nfc = c.getString("expect")
            if (c.getString("name") == pair.getString("nfd_case")) nfd = c.getString("expect")
        }
        assertNotNull(nfc)
        assertEquals(nfc, nfd)
    }

    @Test fun sameWordRetypedRejectedAndRoundBoundarySameDismissed() {
        TraceSession.begin()
        val dir = tempDir("suggestion-retyped-domain")
        try {
            val w = SuggestionRecordWriter(dir, true)
            val a = w.write(freshInput(sid = 51u))
            assertTrue(a.ok)
            // same word in RETYPED is rejected and leaves the slot pending
            val before = File(dir, SuggestionRecordWriter.RING_FILE).readBytes()
            assertEquals(-1, w.settle(a.seq, "retyped", 10u, null, "안녕"))
            assertArrayEquals(before, File(dir, SuggestionRecordWriter.RING_FILE).readBytes())
            assertEquals("pending", w.readSlotForTest(a.seq)!!.oc)
            assertEquals(0, w.roundBoundary("안녕"))
            val rec = w.readSlotForTest(a.seq)!!
            assertEquals("dismissed", rec.oc)
            assertNull(rec.fh)
        } finally {
            dir.deleteRecursively()
            TraceSession.end()
        }
    }

    @Test fun timestampedWriteSelectBoundaryAndEpoch() {
        val dir = tempDir("suggestion-ts")
        try {
            val w = SuggestionRecordWriter(dir, true)
            assertEquals(1uL, w.epoch)
            val r1 = w.write(freshInput(sid = 61u, t = 0u), suggestionUs = 5_000_000uL,
                wallMs = 1_797_768_000_000uL)
            assertTrue(r1.ok)
            assertEquals(1uL, r1.epoch)
            assertEquals(5_000uL, w.readSlotForTest(r1.seq)!!.t)
            assertEquals(0, w.select(r1.seq, null, 5_050_000uL))
            assertEquals(50uL, w.readSlotForTest(r1.seq)!!.sd)
            // implicit new-round boundary uses new suggestion_us for previous dt
            val r2 = w.write(freshInput(sid = 62u, t = 0u), suggestionUs = 5_250_000uL,
                wallMs = 1_797_768_001_000uL)
            assertTrue(r2.ok)
            val prev = w.readSlotForTest(r1.seq)!!
            assertEquals("unknown", prev.oc)
            assertEquals(50uL, prev.sd)
            assertEquals(250uL, prev.dt)
            // explicit round_boundary_at: same typed word -> dismissed, dt from eventUs
            assertEquals(0, w.roundBoundary("안녕", 5_300_000uL))
            val cur = w.readSlotForTest(r2.seq)!!
            assertEquals("dismissed", cur.oc)
            assertEquals(50uL, cur.dt)
            // setEnabled(false) settles pending unknown preserving sd, keeps files,
            // advances epoch; enable true/duplicate disable do not advance.
            val r3 = w.write(freshInput(sid = 63u, t = 0u), suggestionUs = 5_400_000uL,
                wallMs = 1_797_768_002_000uL)
            assertTrue(r3.ok)
            assertEquals(0, w.select(r3.seq, null, 5_410_000uL))
            w.setEnabled(false, 5_500_000uL)
            assertEquals(2uL, w.epoch)
            assertTrue(File(dir, SuggestionRecordWriter.KEY_FILE).exists())
            val sel = w.readSlotForTest(r3.seq)!!
            assertEquals("unknown", sel.oc)
            assertEquals(10uL, sel.sd)
            assertFalse(w.write(freshInput(sid = 64u)).ok)
            w.setEnabled(true, 5_600_000uL)
            assertEquals(2uL, w.epoch)
            w.setEnabled(false, 5_700_000uL)
            assertEquals(3uL, w.epoch)
            w.setEnabled(false, 5_800_000uL)
            assertEquals(3uL, w.epoch)
            assertTrue(w.reset(5_900_000uL))
            assertEquals(4uL, w.epoch)
            assertTrue(w.reset(5_950_000uL))
            assertEquals(5uL, w.epoch)
        } finally {
            dir.deleteRecursively()
            TraceSession.end()
        }
    }

    @Test fun legacySchema1RingIsDroppedByWriterButKeptByIngest() {
        val f = fixture()
        val dir = tempDir("suggestion-legacy")
        try {
            val w = SuggestionRecordWriter(dir, true)
            val seed = w.write(freshInput(sid = 71u))
            assertTrue(seed.ok)
            val key = File(dir, SuggestionRecordWriter.KEY_FILE).readBytes()
            val kid = SuggestionRecordWriter.keyIdBytes(key)
            // keep a state snapshot to prove the legacy drop preserves it
            File(dir, SuggestionRecordWriter.STATE_A).writeBytes(byteArrayOf(0x5A))
            File(dir, SuggestionRecordWriter.RING_FILE).delete()
            var legacyHex: String? = null
            val rc = f.getJSONArray("ring_cases")
            for (i in 0 until rc.length()) {
                val c = rc.getJSONObject(i)
                if (c.getString("name") == "legacy-schema1-ring") legacyHex = c.getString("header_hex")
            }
            assertNotNull(legacyHex)
            val hdr = SuggestionRecordWriter.unhex(legacyHex!!)!!
            val img = ByteArray(SuggestionRecordWriter.LEGACY_FILE_BYTES)
            System.arraycopy(hdr, 0, img, 0, 128)
            System.arraycopy(hdr, 0, img, 128, 128)
            File(dir, SuggestionRecordWriter.RING_FILE).writeBytes(img)
            var calls = 0
            assertEquals(0, w.ingest { _ -> calls++; true })
            assertEquals(0, calls)
            assertEquals(SuggestionRecordWriter.LEGACY_FILE_BYTES.toLong(),
                File(dir, SuggestionRecordWriter.RING_FILE).length())
            val r = w.write(freshInput(sid = 72u))
            assertTrue(r.ok)
            assertEquals(SuggestionRecordWriter.FILE_BYTES.toLong(),
                File(dir, SuggestionRecordWriter.RING_FILE).length())
            val h = topHeader(w, dir)
            assertEquals(SuggestionRecordWriter.RING_SCHEMA, h.schema)
            assertEquals(1L, h.droppedOldSchema)
            assertEquals(1uL, h.writeSeq)
            assertTrue(File(dir, SuggestionRecordWriter.STATE_A).exists())
            assertEquals(1L, File(dir, SuggestionRecordWriter.STATE_A).length())
            assertFalse(File(dir, SuggestionRecordWriter.STATE_A).readBytes().contentEquals(ByteArray(0)))
        } finally {
            dir.deleteRecursively()
            TraceSession.end()
        }
    }

    @Test fun producerGuardMappingUsesRecordBitsOnly() {
        val cases = listOf(
            Triple(0, 0, 0), Triple(0, 1, 1), Triple(2, 0, 1),
            Triple(2, 1, 1), Triple(0, 4, 2), Triple(0, 5, 3),
            Triple(2, 4, 3), Triple(0xFF, 0xFF, 3),
            Triple(4, 0, 0), Triple(4, 4, 2), Triple(6, 0, 1), Triple(6, 4, 3),
        )
        for ((eg, lg, want) in cases) {
            val got = SuggestionRecordWriter.mapGuardBits(eg, lg)
            assertEquals("guard $eg/$lg", want, got)
            assertEquals(0, got and 0x0003.inv())
        }
    }

    private class ManualExecutor : java.util.concurrent.Executor {
        private val queue = ArrayDeque<Runnable>()
        override fun execute(command: Runnable) { queue.addLast(command) }
        fun runNext() { queue.removeFirst().run() }
        fun drain() { while (queue.isNotEmpty()) queue.removeFirst().run() }
        fun size(): Int = queue.size
    }

    private fun completionInput(sid: ULong = 1uL) = SuggestionInput(
        s = "2026-12-20T12:00:00Z", wt = 1_797_768_000_000uL, t = 0uL,
        lat = 800uL, mv = "rules-1", sf = "physical", fe = "android",
        lay = "dubeolsik", mode = "hangul", ok = "completion",
        cause = "none", eu = "none", ei = 255, ep = "none", ew = 0, ed = 0,
        mr = 4294967295u, kr = 4294967295u, rk = 0, on = 1, sid = sid,
        shown = 1, suggestedWord = "안녕", typedWord = "안녕",
    )

    @Test fun replaceShownRoundReplacesPendingSameSidAndRejectsSelected() {
        val dir = tempDir("suggestion-replace-round")
        try {
            val w = SuggestionRecordWriter(dir, true)
            fun v2Row(sid: ULong, rk: Int, on: Int, ck: String, text: String) =
                completionInput(sid).copy(
                    v = 2, mode = "latin", lay = "sin3-p2-basic",
                    llay = "us-qwerty", rk = rk, on = on, sid = sid,
                    suggestedWord = text, typedWord = "samplejgs",
                    cl = "latin", co = 0, ck = ck, cf = 100,
                    cv = SuggestionRecordWriter.CONFIDENCE_FORMULA, mc = "none",
                )
            val old = listOf(
                v2Row(7uL, 0, 2, "dictionary", "samplejgs"),
                v2Row(7uL, 1, 2, "mixed", "sample은"),
            )
            val h = RoundHandle(7uL, 1_000_000uL, 1uL, 2)
            for ((i, inp) in old.withIndex()) {
                val r = w.write(inp, 1_000_000uL, 1_797_768_000_000uL)
                assertTrue("write old $i", r.ok)
                h.seqs[i] = r.seq.toLong()
            }
            val fresh = listOf(
                v2Row(7uL, 0, 2, "mixed", "sample은"),
                v2Row(7uL, 1, 2, "dictionary", "samplejgs"),
            )
            assertTrue(w.replaceShownRoundAtV2(h, fresh, 2, 1_250_000uL))
            val r0 = w.readSlotForTest(h.seqs[0].toULong())!!
            val r1 = w.readSlotForTest(h.seqs[1].toULong())!!
            assertEquals(7uL, r0.sid)
            assertEquals(250_000uL, r0.lat)
            assertEquals("mixed", r0.ck)
            assertEquals("dictionary", r1.ck)
            assertEquals(h.seqs[0], 1L)
            assertEquals(h.seqs[1], 2L)
            // Selecting a member makes a later replacement fail closed.
            assertEquals(0, w.select(h.seqs[0].toULong(), null, 1_300_000uL))
            assertFalse(w.replaceShownRoundAtV2(h, fresh, 2, 1_400_000uL))
            val still = w.readSlotForTest(1uL)!!
            assertEquals(7uL, still.sid)
            assertEquals("mixed", still.ck)
        } finally {
            dir.deleteRecursively()
            TraceSession.end()
        }
    }

    @Test fun replaceShownRoundRejectsChangedEwShrinksAndLeavesNoTemp() {
        val dir = tempDir("suggestion-replace-ew")
        try {
            val w = SuggestionRecordWriter(dir, true)
            fun typoRow(sid: ULong, rk: Int, on: Int, ew: Int, text: String) =
                completionInput(sid).copy(
                    v = 2, mode = "latin", lay = "sin3-p2-basic",
                    llay = "us-qwerty", ok = "typo", cause = "omission",
                    eu = "key", ei = 0, ew = ew, ep = "start", ed = 1,
                    rk = rk, on = on, sid = sid, suggestedWord = text,
                    typedWord = "samplejgs", cl = "latin", co = 0,
                    ck = "dictionary", cf = 100,
                    cv = SuggestionRecordWriter.CONFIDENCE_FORMULA, mc = "none",
                )
            val old = listOf(
                typoRow(8uL, 0, 2, 7, "samplejgs"),
                typoRow(8uL, 1, 2, 7, "sample은"),
            )
            val h = RoundHandle(8uL, 1_000_000uL, 1uL, 2)
            for ((i, inp) in old.withIndex()) {
                val r = w.write(inp, 1_000_000uL, 1_797_768_000_000uL)
                assertTrue("write old $i", r.ok)
                h.seqs[i] = r.seq.toLong()
            }
            val mismatch = listOf(
                typoRow(8uL, 0, 2, 8, "sample은"),
                typoRow(8uL, 1, 2, 8, "samplejgs"),
            )
            assertFalse("changed ew must fail closed",
                w.replaceShownRoundAtV2(h, mismatch, 2, 1_200_000uL))
            assertEquals(7, w.readSlotForTest(h.seqs[1].toULong())!!.ew)
            val fresh = listOf(
                typoRow(8uL, 0, 1, 7, "sample은"),
            )
            assertTrue(w.replaceShownRoundAtV2(h, fresh, 1, 1_250_000uL))
            assertEquals(1, h.on)
            assertEquals(1L, h.seqs[0])
            assertEquals(0L, h.seqs[1])
            val r0 = w.readSlotForTest(h.seqs[0].toULong())!!
            assertEquals(7, r0.ew)
            assertEquals(250_000uL, r0.lat)
            assertEquals(1, r0.on)
            assertNull(w.readSlotForTest(2uL))
            assertFalse("atomic replacement temp file cleaned",
                File(dir, SuggestionRecordWriter.RING_FILE + ".tmp").exists())
        } finally {
            dir.deleteRecursively()
            TraceSession.end()
        }
    }

    @Test fun queueSyncReplaceIsFailClosedAndSessionNewRoundLatUsesEventSpan() {
        val dir = tempDir("suggestion-queue-sync")
        val exec = java.util.concurrent.Executors.newSingleThreadExecutor()
        try {
            val w = SuggestionRecordWriter(dir, true)
            val q = SuggestionCommandQueue(w, exec)
            val input = completionInput(11uL).copy(
                v = 2, mode = "latin", lay = "sin3-p2-basic",
                llay = "us-qwerty", suggestedWord = "sample은",
                typedWord = "samplejgs", cl = "latin", co = 0, ck = "mixed",
                cf = 100, cv = SuggestionRecordWriter.CONFIDENCE_FORMULA,
                mc = "none",
            )
            val h = q.suggestionRound(11uL, 1_000_000uL,
                1_797_768_000_000uL, listOf(input))
            assertNotNull(h)
            val fresh = listOf(input.copy(suggestedWord = "sample은!"))
            assertTrue("sync replacement waits for FIFO write and returns writer result",
                q.replaceShownRoundAtV2(h!!, fresh, 1, 1_150_000uL))
            assertEquals(150_000uL, w.readSlotForTest(h.seqs[0].toULong())!!.lat)
            assertEquals(0, w.select(h.seqs[0].toULong(), null, 1_200_000uL))
            assertFalse("writer rejection propagates synchronously",
                q.replaceShownRoundAtV2(h, fresh, 1, 1_300_000uL))
        } finally {
            exec.shutdownNow()
            dir.deleteRecursively()
            TraceSession.end()
        }
        val dir2 = tempDir("suggestion-newround-lat")
        try {
            TraceSession.begin()
            val sess = SuggestionRecordSession(dir2, true, installIngestSink = false)
            try {
                val entry = CandidateOfferEntry(
                    rank = 0, engineIndex = 0, text = "sample은",
                    kind = "completion", cause = "none", firstError = -1,
                    guard = 0, listGuard = 0, typedKeyCount = 8, score = 0.0,
                    frequency = 0.0, recent = 0.0, context = 0.0,
                    editCost = 0.0, distance0 = 0.0, language = "latin",
                    sourceKind = "mixed", confidencePct = 100,
                    modeChange = "none",
                )
                val round = CandidateOfferRound(
                    sid = 5uL, modelVersion = "fixture/1",
                    typedWord = "samplejgs", prevWord = null,
                    latUs = 777_777uL, /* deliberately wrong refresh-like lat */
                    entries = listOf(entry), shownCount = 1,
                    layout = "dubeolsik", latinLayout = "us-qwerty",
                    mode = "latin",
                )
                val h = sess.precommitNewRoundAtV2(
                    round, offerUs = 1_000_000uL,
                    wallMs = 1_797_768_000_000uL, eventUs = 1_250_000uL)
                assertNotNull(h)
                val reader = SuggestionRecordWriter(dir2, true)
                val rec = reader.readSlotForTest(h!!.seqs[0].toULong())!!
                assertEquals("new-round lat is eventUs-offerUs, not round.latUs",
                    250_000uL, rec.lat)
                val round2 = round.copy(
                    entries = listOf(entry.copy(text = "sample은!")),
                    latUs = 123uL)
                assertTrue(sess.precommitReplaceShownRoundAtV2(
                    h, round2, 1_400_000uL))
                val rec2 = reader.readSlotForTest(h.seqs[0].toULong())!!
                assertEquals(400_000uL, rec2.lat)
            } finally {
                sess.shutdown(3_000_000uL)
            }
        } finally {
            dir2.deleteRecursively()
            TraceSession.end()
        }
    }

    @Test fun replaceMoveFailureKeepsOldRingByteForByteAndCleansTemp() {
        val dir = tempDir("suggestion-replace-fail")
        try {
            val w = SuggestionRecordWriter(dir, true)
            val row = completionInput(12uL).copy(
                v = 2, mode = "latin", lay = "sin3-p2-basic",
                llay = "us-qwerty", suggestedWord = "sample은",
                typedWord = "samplejgs", cl = "latin", co = 0, ck = "mixed",
                cf = 100, cv = SuggestionRecordWriter.CONFIDENCE_FORMULA,
                mc = "none",
            )
            val h = RoundHandle(12uL, 1_000_000uL, 1uL, 1)
            val wr = w.write(row, 1_000_000uL, 1_797_768_000_000uL)
            assertTrue(wr.ok)
            h.seqs[0] = wr.seq.toLong()
            val ring = File(dir, SuggestionRecordWriter.RING_FILE)
            val before = ring.readBytes()
            SuggestionRecordWriter.testAtomicMoveOverride = { _, _ -> false }
            try {
                assertFalse("failed atomic move is not silently non-atomic",
                    w.replaceShownRoundAtV2(h, listOf(row.copy(
                        suggestedWord = "sample은!")), 1, 1_250_000uL))
            } finally {
                SuggestionRecordWriter.testAtomicMoveOverride = null
            }
            assertTrue("original ring bytes preserved",
                before.contentEquals(ring.readBytes()))
            assertFalse("sibling temp cleaned on failed move",
                File(dir, SuggestionRecordWriter.RING_FILE + ".tmp").exists())
            assertNotNull(w.readSlotForTest(wr.seq))
        } finally {
            SuggestionRecordWriter.testAtomicMoveOverride = null
            dir.deleteRecursively()
            TraceSession.end()
        }
    }

    @Test fun writerBytecodeHasNoApi26JavaNioFileClassReferences() {
        val bytes = SuggestionRecordWriter::class.java
            .getResourceAsStream("SuggestionRecordWriter.class")!!
            .use { it.readBytes() }
        val raw = String(bytes, Charsets.ISO_8859_1)
        assertFalse("minSdk 24 APK class must not reference java.nio.file types",
            raw.contains("java/nio/file/"))
    }

    @Test fun queuedTapBehindWriteRoundSettlesKeptWithDelayedExecutor() {
        val dir = tempDir("suggestion-queue-tap")
        try {
            val manual = ManualExecutor()
            val w = SuggestionRecordWriter(dir, true)
            val q = SuggestionCommandQueue(w, manual)
            assertEquals(1uL, q.serviceEpoch)
            val h = q.suggestionRound(1uL, 1_000_000uL, 1_797_768_000_000uL,
                listOf(completionInput()))
            assertNotNull(h)
            assertTrue(q.select(h!!, 0, null, 1_050_000uL))
            assertTrue(q.roundBoundary(h, "안녕", 1_200_000uL))
            // Forced executor delay: nothing has run yet.
            assertFalse(File(dir, SuggestionRecordWriter.KEY_FILE).exists())
            assertEquals(3, manual.size())
            manual.drain()
            assertEquals(0, q.staleIgnored)
            assertEquals(0, q.failedCommands)
            val rec = w.readSlotForTest(h.seqs[0].toULong())
            assertNotNull(rec)
            assertEquals("kept", rec!!.oc)
            assertEquals(200uL, rec.dt)
            assertEquals(50uL, rec.sd)
            assertEquals(1uL, w.epoch)
            assertEquals(1uL, q.executorEpoch)
        } finally {
            dir.deleteRecursively()
            TraceSession.end()
        }
    }

    @Test fun resetRequestAdvancesServiceEpochAndFiltersStaleCommands() {
        val dir = tempDir("suggestion-queue-reset")
        try {
            val manual = ManualExecutor()
            val w = SuggestionRecordWriter(dir, true)
            val q = SuggestionCommandQueue(w, manual)
            val hA = q.suggestionRound(1uL, 1_000_000uL, 1_797_768_000_000uL,
                listOf(completionInput(1uL)))
            assertNotNull(hA)
            q.reset(5_000_000uL)
            assertEquals(2uL, q.serviceEpoch) // synchronous advance before return
            val hB = q.suggestionRound(2uL, 2_000_000uL, 1_797_768_001_000uL,
                listOf(completionInput(2uL)))
            assertNotNull(hB)
            assertEquals(2uL, hB!!.epoch)
            // Stale old-epoch WriteRound and normal command queued after reset
            val staleHandle = RoundHandle(99uL, 1_500_000uL, 1uL, 1)
            q.enqueueWriteRoundForTest(staleHandle, listOf(completionInput(99uL)),
                1_500_000uL, 1_797_768_000_000uL, 1uL)
            var staleActionRan = false
            q.enqueueNormalForTest(1uL) { staleActionRan = true }
            manual.drain()
            assertFalse(staleActionRan)
            assertEquals(0L, staleHandle.seqs[0])
            assertTrue(q.staleIgnored >= 2)
            assertEquals(2uL, q.executorEpoch)
            assertEquals(2uL, w.epoch)
            // Reset deleted hA's files; hB wrote the fresh ring afterwards.
            val slot = w.readSlotForTest(hB.seqs[0].toULong())
            assertNotNull(slot)
            assertEquals(2uL, slot!!.sid)
            assertEquals(1uL, slot.seq)
        } finally {
            dir.deleteRecursively()
            TraceSession.end()
        }
    }

    @Test fun setEnabledFalseAdvancesEpochAndQueuedCommandsCarryNewEpoch() {
        val dir = tempDir("suggestion-queue-enable")
        try {
            val manual = ManualExecutor()
            val w = SuggestionRecordWriter(dir, true)
            val q = SuggestionCommandQueue(w, manual)
            val hA = q.suggestionRound(1uL, 1_000_000uL, 1_797_768_000_000uL,
                listOf(completionInput(1uL)))
            assertNotNull(hA)
            assertTrue(q.select(hA!!, 0, null, 1_050_000uL))
            q.setEnabled(false, 2_000_000uL)
            assertEquals(2uL, q.serviceEpoch)
            assertFalse(q.localEnabled)
            assertNull(q.suggestionRound(3uL, 2_100_000uL, 1_797_768_002_000uL,
                listOf(completionInput(3uL))))
            // Duplicate disable does not advance the epoch.
            q.setEnabled(false, 2_200_000uL)
            assertEquals(2uL, q.serviceEpoch)
            q.setEnabled(true, 2_300_000uL)
            assertEquals(2uL, q.serviceEpoch)
            assertTrue(q.localEnabled)
            val hB = q.suggestionRound(2uL, 2_400_000uL, 1_797_768_003_000uL,
                listOf(completionInput(2uL)))
            assertNotNull(hB)
            assertEquals(2uL, hB!!.epoch)
            manual.drain()
            assertEquals(2uL, q.executorEpoch)
            assertEquals(2uL, w.epoch)
            val old = w.readSlotForTest(hA.seqs[0].toULong())
            assertNotNull(old)
            assertEquals("unknown", old!!.oc)
            assertEquals(50uL, old.sd)
            assertEquals(1_000uL, old.dt)
            assertTrue(File(dir, SuggestionRecordWriter.KEY_FILE).exists())
            val fresh = w.readSlotForTest(hB.seqs[0].toULong())
            assertNotNull(fresh)
            assertEquals(2uL, fresh!!.seq)
            assertEquals("pending", fresh.oc)
        } finally {
            dir.deleteRecursively()
            TraceSession.end()
        }
    }

    @Test fun staleBoundaryCommandsAreIgnoredAndNextEpochAccepted() {
        val dir = tempDir("suggestion-queue-boundary")
        try {
            val manual = ManualExecutor()
            val w = SuggestionRecordWriter(dir, true)
            val q = SuggestionCommandQueue(w, manual)
            q.reset(1_000uL) // service/executor 1 -> 2
            manual.drain()
            assertEquals(2uL, q.executorEpoch)
            var ranOld = false
            q.enqueueBoundaryForTest(2uL) { ranOld = true } // duplicate/old
            var ranGap = false
            q.enqueueBoundaryForTest(4uL) { ranGap = true } // gap (not e+1)
            manual.drain()
            assertFalse(ranOld)
            assertFalse(ranGap)
            assertEquals(2uL, q.executorEpoch)
            assertEquals(2, q.staleIgnored)
            var ranNext = false
            q.enqueueBoundaryForTest(3uL) { ranNext = true }
            manual.drain()
            assertTrue(ranNext)
            assertEquals(3uL, q.executorEpoch)
        } finally {
            dir.deleteRecursively()
            TraceSession.end()
        }
    }

    @Test fun keyVaultIsAvailableToSinkBeforeAnyWriteInThisProcess() {
        TraceSession.begin()
        val dir = tempDir("suggestion-key-before-write")
        try {
            val w1 = SuggestionRecordWriter(dir, true)
            val r = w1.write(freshInput(sid = 81u))
            assertTrue(r.ok)
            assertEquals(0, w1.select(r.seq, 20u))
            assertEquals(0, w1.settle(r.seq, "kept", 100u, 20u, null))
            // A fresh writer instance has never called write() but has a key
            // and a final ring left by the previous process; the sink reads it
            // through the vault, not a transient key copy.
            val w2 = SuggestionRecordWriter(dir, true)
            var delivered = 0
            var keyPresent = false
            assertEquals(0, w2.ingest { recs ->
                delivered += recs.size
                keyPresent = w2.vault.hasKey()
                true
            })
            assertTrue(keyPresent)
            assertTrue(delivered > 0)
            w2.vault.retire()
            assertFalse(w2.vault.hasKey())
        } finally {
            dir.deleteRecursively()
            TraceSession.end()
        }
    }

    @Test fun queueChecksWriterResultEpochConsistency() {
        val dir = tempDir("suggestion-epoch-mismatch")
        try {
            val manual = ManualExecutor()
            val w = SuggestionRecordWriter(dir, true)
            val q = SuggestionCommandQueue(w, manual)
            val h = q.suggestionRound(91uL, 1_000_000uL, 1_797_768_000_000uL,
                listOf(completionInput(91uL)))
            assertNotNull(h)
            // A direct reset advances the writer epoch behind the queue's back.
            assertTrue(w.reset(0uL))
            manual.drain()
            assertTrue(h!!.failed)
            assertEquals(0L, h.seqs[0])
            assertTrue(q.failedCommands >= 1)
        } finally {
            dir.deleteRecursively()
            TraceSession.end()
        }
    }

    @Test fun ingestModelVersionComesFromSettledRecordMv() {
        val key = ByteArray(32) { (it * 3 + 1).toByte() }
        val rec = SuggestionRecordWriter.buildRecord(key,
            freshInput().copy(seq = 1uL, mv = "rules-9", sid = 99uL,
                dt = ULong.MAX_VALUE))
        assertEquals("rules-9", ingestModelVersion(listOf(rec)))
        assertEquals("", ingestModelVersion(emptyList()))
    }

    @Test fun baseModelVersionStripsOnlyPresentationSuffix() {
        assertEquals("fixture/1", SuggestionModel.baseModelVersion("fixture/1"))
        assertEquals("fixture/1", SuggestionModel.baseModelVersion("fixture/1/none"))
        assertEquals("fixture/1", SuggestionModel.baseModelVersion("fixture/1/fe25-personal/1"))
        assertEquals("a/b", SuggestionModel.baseModelVersion("a/b/fe25-personal/2"))
        assertNull(SuggestionModel.baseModelVersion("a/fe25-personal/"))
        assertNull(SuggestionModel.baseModelVersion(""))
        assertNull(SuggestionModel.baseModelVersion("/none"))
    }

    @Test fun keyVaultGenerationZeroizeAndBalancedLease() {
        val vault = SuggestionKeyVault()
        assertNull(vault.acquire())
        val first = ByteArray(32) { (it + 1).toByte() }
        vault.install(first)
        val g1 = vault.currentGeneration()
        assertTrue(vault.hasKey())
        val lease = vault.acquire()
        assertNotNull(lease)
        assertArrayEquals(first, lease!!.key)
        vault.release(lease)
        assertTrue(lease.key.all { it == 0.toByte() })
        vault.install(first)
        assertEquals(g1, vault.currentGeneration())
        val rotated = ByteArray(32) { (it + 9).toByte() }
        vault.install(rotated)
        assertTrue(vault.currentGeneration() != g1)
        vault.retire()
        assertFalse(vault.hasKey())
        assertNull(vault.acquire())
        val removed = "keyFor" + "Ingest"
        assertFalse(SuggestionRecordWriter::class.java.methods.any { it.name == removed })
    }

    @Test fun recordConstructorDefaultsAndValidatesV() {
        val key = ByteArray(32) { (it * 3 + 1).toByte() }
        val rec = SuggestionRecordWriter.buildRecord(key, freshInput().copy(seq = 1uL,
            mv = "rules-1", sid = 99uL, dt = ULong.MAX_VALUE))
        assertEquals(1, rec.v)
        assertEquals(40, rec.toIngestFields().size)
        var rejected = false
        try {
            rec.copy(v = 2)
        } catch (e: IllegalArgumentException) {
            rejected = true
        }
        assertTrue(rejected)
        // v2 record exports the unchanged 40 fields plus cl/co/ck/cf/cv/mc.
        val v2 = SuggestionRecordWriter.buildRecord(key, freshInput().copy(
            seq = 1uL, mv = "rules-1", sid = 99uL, dt = ULong.MAX_VALUE,
            mode = "latin", llay = "us-qwerty",
            v = 2, cl = "hangul", co = 1, ck = "lexicon", cf = 75,
            cv = SuggestionRecordWriter.CONFIDENCE_FORMULA, mc = "none",
            suggestedWord = "안녕", typedWord = "dkssud",
        ))
        assertEquals(2, v2.v)
        val f2 = v2.toIngestFieldsV2()
        assertEquals(46, f2.size)
        assertEquals(listOf("hangul", "1", "lexicon", "75",
            SuggestionRecordWriter.CONFIDENCE_FORMULA, "none"), f2.takeLast(6))
    }

    @Test fun writerTransactionalSinkIsLazyAndFlushesZeroAcceptedRounds() {
        TraceSession.begin()
        val dir = tempDir("suggestion-sink-tx")
        try {
            val w = SuggestionRecordWriter(dir, true)
            val pending = w.write(freshInput(sid = 66u))
            assertTrue(pending.ok)
            class Counts : SuggestionIngestSink {
                var begin = 0; var round = 0; var finish = 0; var flush = 0
                override fun begin(): Int { begin++; return SuggestionIngestResult.OK }
                override fun round(records: List<SuggestionRecord>): Int { round++; return SuggestionIngestResult.OK }
                override fun finish(): Int { finish++; return SuggestionIngestResult.OK }
                override fun flush(): Int { flush++; return SuggestionIngestResult.OK }
            }
            val c = Counts()
            assertEquals(0, w.ingest(c as SuggestionIngestSink?))
            assertEquals(0, c.begin)
            assertEquals(0, c.round)
            assertEquals(0, c.finish)
            assertEquals(1, c.flush)
            w.shutdown()
        } finally {
            dir.deleteRecursively()
            TraceSession.end()
        }
    }

    @Test fun sessionRoundResetAndShutdownFreeHandleWithoutDeadlock() {
        if (HunminSuggestionBuildFlag.ENABLED == false) return
        val shim = System.getenv("HUNMIN_JNI_LIB")
        if (shim.isNullOrEmpty()) return
        TraceSession.begin()
        val dir = tempDir("suggestion-session-life")
        try {
            HunminNativeBridge.nativeCtxFree(0L)
            val sess = SuggestionRecordSession(dir, true)
            val h = sess.suggestionRound(1uL, 1_000_000uL,
                1_797_768_000_000uL, listOf(completionInput()))
            assertNotNull(h)
            assertTrue(sess.select(h!!, 0, null, 1_050_000uL))
            assertTrue(sess.roundBoundary(h, "안녕", 1_100_000uL))
            // Wait for the FIFO to write the round, then reset frees the native
            // handle and deletes key/ring/state on the executor.
            val deadline = System.currentTimeMillis() + 5_000
            while (!File(dir, SuggestionRecordWriter.KEY_FILE).exists() &&
                   System.currentTimeMillis() < deadline) Thread.sleep(10)
            assertTrue(File(dir, SuggestionRecordWriter.KEY_FILE).exists())
            sess.reset(2_000_000uL)
            val goneBy = System.currentTimeMillis() + 5_000
            while ((File(dir, SuggestionRecordWriter.RING_FILE).exists() ||
                    File(dir, SuggestionRecordWriter.KEY_FILE).exists()) &&
                   System.currentTimeMillis() < goneBy) Thread.sleep(10)
            assertFalse(File(dir, SuggestionRecordWriter.RING_FILE).exists())
            assertFalse(File(dir, SuggestionRecordWriter.KEY_FILE).exists())
            sess.shutdown(3_000_000uL)
        } finally {
            dir.deleteRecursively()
            TraceSession.end()
        }
    }

    @Test fun nativeIngestRoundSetsV1AndAcceptsAndroidRecord() {
        // Host shim is built with HUNMIN_SUGGESTION_RECORD only for flagged
        // runs; the default-build gate is asserted by secureEditorFlag test.
        if (HunminSuggestionBuildFlag.ENABLED == false) return
        val shim = System.getenv("HUNMIN_JNI_LIB")
        if (shim.isNullOrEmpty()) return
        val dir = tempDir("suggestion-jni-round")
        try {
            HunminNativeBridge.nativeCtxFree(0L)
            val vault = SuggestionKeyVault()
            val key = ByteArray(32) { (it * 5 + 2).toByte() }
            vault.install(key)
            val rec = SuggestionRecordWriter.buildRecord(key,
                freshInput(sid = 71u).copy(seq = 1uL, mv = "rules-1",
                    dt = ULong.MAX_VALUE, oc = "pending"))
            val settled = rec.copy(oc = "kept", sd = 10uL, dt = 0uL)
            val h = SuggestionIngestJni.open(dir.absolutePath, "rules-1", vault)
            assertTrue(h != 0L)
            assertEquals(SuggestionIngestResult.OK, SuggestionIngestJni.load(h, 1000uL))
            assertEquals(SuggestionIngestResult.OK,
                SuggestionIngestJni.round(h, arrayOf(settled)))
            assertEquals(SuggestionIngestResult.OK, SuggestionIngestJni.commit(h, 1000uL))
            assertEquals(1uL, SuggestionIngestJni.consumedSeq(h))
            SuggestionIngestJni.free(h)
            vault.retire()
        } finally {
            dir.deleteRecursively()
        }
    }

    @Test fun nativeIngestRoundV2AcceptsAndroidV2Record() {
        if (HunminSuggestionBuildFlag.ENABLED == false) return
        val shim = System.getenv("HUNMIN_JNI_LIB")
        if (shim.isNullOrEmpty()) return
        val dir = tempDir("suggestion-jni-round-v2")
        try {
            HunminNativeBridge.nativeCtxFree(0L)
            val vault = SuggestionKeyVault()
            val key = ByteArray(32) { (it * 5 + 2).toByte() }
            vault.install(key)
            val pending = SuggestionRecordWriter.buildRecord(key, freshInput(sid = 72u).copy(
                seq = 1uL, mv = "rules-1", dt = ULong.MAX_VALUE, oc = "pending",
                mode = "latin", llay = "us-qwerty",
                v = 2, cl = "hangul", co = 1, ck = "lexicon", cf = 100,
                cv = SuggestionRecordWriter.CONFIDENCE_FORMULA, mc = "none",
                suggestedWord = "안녕", typedWord = "dkssud",
            ))
            val settled = pending.copy(oc = "kept", sd = 10uL, dt = 0uL, mc = "hangul")
            val h = SuggestionIngestJni.open(dir.absolutePath, "rules-1", vault)
            assertTrue(h != 0L)
            assertEquals(SuggestionIngestResult.OK, SuggestionIngestJni.load(h, 1000uL))
            // Explicit v2 entry and the version-dispatching round wrapper both
            // reach hunmin_suggestion_ingest_round_v2 (v1 stays compatible).
            assertEquals(SuggestionIngestResult.OK,
                SuggestionIngestJni.roundV2(h, arrayOf(settled)))
            // The version-dispatching wrapper routes pure-v2 rounds to v2 too.
            assertEquals(SuggestionIngestResult.OK,
                SuggestionIngestJni.round(h, arrayOf(settled.copy(seq = 2uL))))
            assertEquals(SuggestionIngestResult.OK, SuggestionIngestJni.commit(h, 1000uL))
            assertEquals(2uL, SuggestionIngestJni.consumedSeq(h))
            // A mixed-version list fails closed rather than misreading v2 as v1.
            val v1 = SuggestionRecordWriter.buildRecord(key,
                freshInput(sid = 73u).copy(seq = 2uL, mv = "rules-1",
                    dt = ULong.MAX_VALUE, oc = "pending"))
            assertEquals(SuggestionIngestResult.RETRY,
                SuggestionIngestJni.round(h, arrayOf(settled, v1)))
            SuggestionIngestJni.free(h)
            vault.retire()
        } finally {
            dir.deleteRecursively()
        }
    }

    @Test fun jniKeyAdapterReleasesVaultLockOnLeaseError() {
        if (HunminSuggestionBuildFlag.ENABLED == false) return
        val shim = System.getenv("HUNMIN_JNI_LIB")
        if (shim.isNullOrEmpty()) return
        val dir = tempDir("suggestion-jni-lease-error")
        try {
            HunminNativeBridge.nativeCtxFree(0L)
            val vault = SuggestionKeyVault()
            vault.install(ByteArray(32) { (it * 7 + 3).toByte() })
            val keyField = SuggestionKeyVault::class.java.getDeclaredField("key")
            keyField.isAccessible = true
            keyField.set(vault, ByteArray(16)) // invalid lease length
            val h = SuggestionIngestJni.open(dir.absolutePath, "rules-1", vault)
            assertTrue(h != 0L)
            assertTrue(SuggestionIngestJni.load(h, 1000uL) < 0)
            val guardField = SuggestionKeyVault::class.java.getDeclaredField("guard")
            guardField.isAccessible = true
            val guard = guardField.get(vault) as java.util.concurrent.locks.ReentrantLock
            assertFalse("vault guard leaked after adapter acquire error", guard.isLocked)
            SuggestionIngestJni.free(h)
            vault.retire()
        } finally {
            dir.deleteRecursively()
        }
    }

    @Test fun integrationInterfaceExposesContractAndModeSwitched() {
        if (HunminSuggestionBuildFlag.ENABLED == false) return
        val shim = System.getenv("HUNMIN_JNI_LIB")
        if (shim.isNullOrEmpty()) return
        TraceSession.begin()
        val dir = tempDir("suggestion-integration-interface")
        try {
            HunminNativeBridge.nativeCtxFree(0L)
            val integ: SuggestionRecordIntegration =
                createSuggestionRecordIntegration(dir, true)!!
            val h = integ.suggestionRound(1uL, 1_000_000uL,
                1_797_768_000_000uL, listOf(completionInput()))
            assertNotNull(h)
            val deadline = System.currentTimeMillis() + 5_000
            val reader0 = SuggestionRecordWriter(dir, true)
            while (reader0.readSlotForTest(1uL) == null &&
                   System.currentTimeMillis() < deadline) Thread.sleep(10)
            assertNotNull(reader0.readSlotForTest(1uL))
            assertTrue(integ.ingestHandle() != 0L)
            var prc = -1
            while (prc != 0 && System.currentTimeMillis() < deadline) {
                prc = integ.prepareLayout("dubeolsik")
                if (prc != 0) Thread.sleep(10)
            }
            assertEquals(SuggestionIngestResult.OK, prc)
            assertEquals(SuggestionIngestResult.OK, integ.liveKey("dubeolsik", 0x72))
            assertTrue(integ.select(h!!, 0, null, 1_050_000uL))
            assertTrue(integ.roundBoundary(h, "안녕", 1_100_000uL))
            integ.modeSwitched(h, 1_120_000uL)
            val stateBy = System.currentTimeMillis() + 5_000
            while (!File(dir, SuggestionRecordWriter.STATE_A).exists() &&
                   !File(dir, SuggestionRecordWriter.STATE_B).exists() &&
                   System.currentTimeMillis() < stateBy) Thread.sleep(10)
            assertTrue(File(dir, SuggestionRecordWriter.STATE_A).exists() ||
                File(dir, SuggestionRecordWriter.STATE_B).exists())
            integ.flush(1_150_000uL)
            val repoRoot = File(System.getenv("HUNMIN_REPO_ROOT") ?: "../../../..").canonicalFile
            val ctx = HunminNativeBridge.nativeCtxNew(File(repoRoot, "libhunmin/data").absolutePath)
            assertTrue(ctx != 0L)
            val layer = HunminNativeBridge.nativeLayerNew(ctx, "dubeolsik", null, "word")
            assertTrue(layer != 0L)
            assertEquals(0, integ.attachLayer(layer))
            integ.reset(2_000_000uL)
            val goneBy = System.currentTimeMillis() + 5_000
            while ((File(dir, SuggestionRecordWriter.KEY_FILE).exists() ||
                    File(dir, SuggestionRecordWriter.RING_FILE).exists()) &&
                   System.currentTimeMillis() < goneBy) Thread.sleep(10)
            assertFalse(File(dir, SuggestionRecordWriter.KEY_FILE).exists())
            // Fresh seq-1 after reset.
            val h2 = integ.suggestionRound(2uL, 2_100_000uL,
                1_797_768_002_000uL, listOf(completionInput(2uL)))
            assertNotNull(h2)
            val writeBy = System.currentTimeMillis() + 5_000
            val reader = SuggestionRecordWriter(dir, true)
            var rec: SuggestionRecord? = null
            while (System.currentTimeMillis() < writeBy) {
                rec = reader.readSlotForTest(1uL)
                if (rec != null) break
                Thread.sleep(10)
            }
            assertNotNull(rec)
            assertEquals(1uL, rec!!.seq)
            assertEquals(2uL, rec.sid)
            // Layer free after executor reset must see no dangling detach hook.
            HunminNativeBridge.nativeLayerFree(layer)
            HunminNativeBridge.nativeCtxFree(ctx)
            integ.shutdown(3_000_000uL)
        } finally {
            dir.deleteRecursively()
            TraceSession.end()
        }
    }

    @Test fun integrationBaseModelVersionAndOffSecureCreateNoFiles() {
        val dir = File(System.getProperty("java.io.tmpdir"),
            "suggestion-integration-off-${System.nanoTime()}")
        try {
            val integ = SuggestionRecordSession(dir, false, installIngestSink = false)
            assertEquals("fixture/1", integ.baseModelVersion("fixture/1"))
            assertEquals("fixture/1", integ.baseModelVersion("fixture/1/none"))
            assertEquals("fixture/1", integ.baseModelVersion("fixture/1/fe25-personal/1"))
            assertEquals("", integ.baseModelVersion(""))
            // OFF/secure surface probes stay inert: no directory, key, ring,
            // state snapshot or timer-visible file is created.
            assertEquals(SuggestionIngestResult.OK, integ.liveKey("dubeolsik", 0x72))
            assertEquals(SuggestionIngestResult.OK, integ.liveKey("us-qwerty", 0x71))
            integ.setSecureField(true, 1_000uL)
            integ.setSecureField(false, 1_001uL)
            integ.setEnabled(false, 1_002uL)
            integ.shutdown(2_000uL)
            assertFalse("OFF/secure integration created its state directory", dir.exists())
        } finally {
            dir.deleteRecursively()
        }
    }

    @Test fun stalePendingFromPreviousSessionReconcilesUnknownAndDoesNotBlock() {
        TraceSession.begin()
        val dir = tempDir("suggestion-stale-pending")
        try {
            val old = SuggestionRecordWriter(dir, true)
            val oldInput = freshInput(sid = 7u).copy(s = "2026-12-20T11:59:59Z")
            val rOld = old.write(oldInput)
            assertTrue(rOld.ok)
            assertEquals(0, old.select(rOld.seq, 25u))

            val fresh = SuggestionRecordWriter(dir, true)
            val rNew = fresh.write(freshInput(sid = 8u))
            assertTrue(rNew.ok)
            assertEquals(2uL, rNew.seq)
            val rec = fresh.readSlotForTest(rOld.seq)
            assertNotNull(rec)
            assertEquals("unknown", rec!!.oc)
            assertEquals(25uL, rec.sd)
            assertEquals(ULong.MAX_VALUE, rec.dt)
            assertNull(rec.fh)
            assertEquals("2026-12-20T11:59:59Z", rec.s)
            assertEquals("pending", fresh.readSlotForTest(rNew.seq)!!.oc)
            // The reconciled row is final: a later settle cannot overwrite it.
            assertEquals(1, fresh.settle(rOld.seq, "kept", 10u, 25u, null))
            assertEquals("unknown", fresh.readSlotForTest(rOld.seq)!!.oc)
            assertEquals(0, fresh.settle(rNew.seq, "dismissed", 15u, null, null))
            val rounds = ArrayList<List<SuggestionRecord>>()
            assertEquals(0, fresh.ingest { recs -> rounds.add(recs); true })
            assertEquals(2, rounds.size)
            assertEquals(2, rounds.flatten().size)
            val staleRec = rounds.first().first()
            assertEquals("unknown", staleRec.oc)
            assertEquals(25uL, staleRec.sd)
            assertEquals(ULong.MAX_VALUE, staleRec.dt)
            assertTrue(rounds.any { r -> r.any { it.oc == "dismissed" } })
            fresh.shutdown()
            old.shutdown()
        } finally {
            dir.deleteRecursively()
            TraceSession.end()
        }
    }

    @Test fun ingestOnlyOpenReconcilesStalePendingWithoutBlocking() {
        TraceSession.begin()
        val dir = tempDir("suggestion-stale-ingest")
        try {
            val old = SuggestionRecordWriter(dir, true)
            val rOld = old.write(freshInput(sid = 31u)
                .copy(s = "2026-12-20T11:00:00Z"))
            assertTrue(rOld.ok)
            assertEquals(0, old.select(rOld.seq, 12u))
            val fresh = SuggestionRecordWriter(dir, true)
            val rounds = ArrayList<List<SuggestionRecord>>()
            assertEquals(0, fresh.ingest { recs -> rounds.add(recs); true })
            assertEquals(1, rounds.size)
            val rec = rounds.first().single()
            assertEquals("unknown", rec.oc)
            assertEquals(12uL, rec.sd)
            assertEquals(1uL, topHeader(fresh, dir).ingestSeq)
            fresh.shutdown()
            old.shutdown()
        } finally {
            dir.deleteRecursively()
            TraceSession.end()
        }
    }

    @Test fun crashedSelectionReconcilesMultiRoundIngestValid() {
        TraceSession.begin()
        val dir = tempDir("suggestion-stale-multi")
        try {
            val old = SuggestionRecordWriter(dir, true)
            val oldS = "2026-12-20T11:58:00Z"
            val a = old.write(freshInput(sid = 22u, rk = 0, on = 2, t = 10u)
                .copy(s = oldS))
            val b = old.write(freshInput(sid = 22u, rk = 1, on = 2, t = 10u)
                .copy(s = oldS))
            assertTrue(a.ok && b.ok)
            // Simulate crash after selected sd was written but before the
            // sibling was settled not-chosen: select() settles siblings in the
            // normal path, so write sd directly through the slot codec.
            val kid = SuggestionRecordWriter.keyIdBytes(
                File(dir, SuggestionRecordWriter.KEY_FILE).readBytes())
            val raf = RandomAccessFile(File(dir, SuggestionRecordWriter.RING_FILE), "rw")
            try {
                val idx = ((a.seq - 1uL) % SuggestionRecordWriter.SLOT_COUNT.toULong()).toInt()
                val slot = ByteArray(SuggestionRecordWriter.SLOT_BYTES)
                raf.seek(256L + idx * 1024L); raf.readFully(slot)
                val (st, rec0) = old.decodeSlot(slot, idx, kid)
                assertEquals(1, st)
                val sel = rec0!!.copy(sd = 40uL)
                raf.seek(256L + idx * 1024L)
                raf.write(old.encodeSlot(SuggestionRecordWriter.renderRecord(sel)))
            } finally { raf.close() }

            val fresh = SuggestionRecordWriter(dir, true)
            val rNew = fresh.write(freshInput(sid = 23u))
            assertTrue(rNew.ok)
            val r0 = fresh.readSlotForTest(a.seq)!!
            val r1 = fresh.readSlotForTest(b.seq)!!
            assertEquals("unknown", r0.oc)
            assertEquals(40uL, r0.sd)
            assertEquals("not-chosen", r1.oc)
            assertNull(r1.sd)
            assertEquals(40uL, r1.dt)
            assertEquals(0, fresh.settle(rNew.seq, "dismissed", 5u, null, null))
            val rounds = ArrayList<List<SuggestionRecord>>()
            assertEquals(0, fresh.ingest { recs -> rounds.add(recs); true })
            assertEquals(2, rounds.size)
            assertEquals(3, rounds.flatten().size)
            fresh.shutdown()
            old.shutdown()
        } finally {
            dir.deleteRecursively()
            TraceSession.end()
        }
    }

    @Test fun wallClockJumpDoesNotDistortDurationsAndLockUsesMonotonicTimeout() {
        TraceSession.begin()
        val dir = tempDir("suggestion-walljump")
        try {
            val w = SuggestionRecordWriter(dir, true)
            val r1 = w.write(freshInput(sid = 61u), suggestionUs = 1_000_000uL,
                wallMs = 2_000_000_000_000uL)
            assertTrue(r1.ok)
            assertEquals(0, w.select(r1.seq, null, 1_250_000uL))
            assertEquals(250uL, w.readSlotForTest(r1.seq)!!.sd)
            // Backward wall jump on the next suggestion; dt is still the
            // monotonic event difference, never a wall-clock difference.
            val r2 = w.write(freshInput(sid = 62u), suggestionUs = 3_000_000uL,
                wallMs = 1_000uL)
            assertTrue(r2.ok)
            val prev = w.readSlotForTest(r1.seq)!!
            assertEquals("unknown", prev.oc)
            assertEquals(2000uL, prev.dt)
            assertEquals(250uL, prev.sd)
            w.shutdown()
        } finally {
            dir.deleteRecursively()
            TraceSession.end()
        }

        // Lock timeout wait uses the monotonic clock path and still caps a
        // contended lock (small injected timeout keeps the test cheap).
        val ldir = tempDir("suggestion-lock-timeout")
        try {
            val w = SuggestionRecordWriter(ldir, true, lockTimeoutMs = 40)
            val lockRaf = RandomAccessFile(File(ldir, SuggestionRecordWriter.LOCK_FILE), "rw")
            val held = lockRaf.channel.lock()
            try {
                val t0 = System.nanoTime()
                val r = w.write(freshInput(sid = 63u))
                val elapsedMs = (System.nanoTime() - t0) / 1_000_000L
                assertFalse("contended lock skips the write", r.ok)
                assertTrue("waited near the configured timeout: $elapsedMs ms",
                    elapsedMs >= 20L)
                assertEquals(1, w.skippedLocked)
            } finally {
                held.release()
                lockRaf.close()
            }
        } finally {
            ldir.deleteRecursively()
        }
    }

    @Test fun jniFieldExportNameAndProguardKeepAreStable() {
        val method = SuggestionRecord::class.java.methods.firstOrNull {
            it.name == "toIngestFields"
        }
        assertNotNull(method)
        assertTrue(method!!.returnType == Array<String>::class.java)
        val methodV2 = SuggestionRecord::class.java.methods.firstOrNull {
            it.name == "toIngestFieldsV2"
        }
        assertNotNull(methodV2)
        assertTrue(methodV2!!.returnType == Array<String>::class.java)
        assertTrue(SuggestionRecord::class.java.methods.none {
            it.name.startsWith("toIngestFields\$")
        })
        val root = System.getenv("HUNMIN_REPO_ROOT") ?: "../../../.."
        val rules = File(root, "frontends/android/app/proguard-rules.pro").readText()
        assertTrue(rules.contains("-keep class org.hunmin.ime.SuggestionRecord"))
    }

    @Test fun ownerScopedRoundsDoNotCrossSettle() {
        TraceSession.begin()
        val dir = tempDir("suggestion-owner")
        try {
            val w = SuggestionRecordWriter(dir, true)
            val wall = System.currentTimeMillis().toULong()
            val a = w.write(
                freshInput(sid = 101u).copy(
                    suggestedWord = "\uC548\uB155", typedWord = "\uC548\uB155",
                ),
                1_000_000uL, wall, owner = 11uL,
            )
            val b = w.write(
                freshInput(sid = 202u).copy(
                    suggestedWord = "\uAC00\uB098", typedWord = "\uAC00\uB098",
                ),
                2_000_000uL, wall, owner = 22uL,
            )
            assertTrue(a.ok && b.ok)
            assertEquals("pending", w.readSlotForTest(a.seq)!!.oc)
            assertEquals("pending", w.readSlotForTest(b.seq)!!.oc)
            assertEquals(0, w.roundBoundary("\uAC00\uB098", 2_500_000uL, 202uL))
            val rb = w.readSlotForTest(b.seq)!!
            assertEquals("dismissed", rb.oc)
            assertNull(rb.fh)
            assertEquals("pending", w.readSlotForTest(a.seq)!!.oc)
            // Unknown round token settles nothing (never another owner's round).
            assertEquals(0, w.roundBoundary("\uAC00\uB098", 2_600_000uL, 999uL))
            assertEquals("pending", w.readSlotForTest(a.seq)!!.oc)
            assertEquals(0, w.roundBoundary("\uB2E4\uB978", 3_000_000uL, 101uL))
            val ra = w.readSlotForTest(a.seq)!!
            assertEquals("retyped", ra.oc)
            assertNotNull(ra.fh)
            assertEquals("dismissed", w.readSlotForTest(b.seq)!!.oc)
            val rounds = ArrayList<List<SuggestionRecord>>()
            assertEquals(0, w.ingest { recs -> rounds.add(recs); true })
            assertEquals(2, rounds.size)
        } finally {
            dir.deleteRecursively()
            TraceSession.end()
        }
    }

    @Test fun selectSettlesOnlySameOwnerRoundMembers() {
        TraceSession.begin()
        val dir = tempDir("suggestion-owner-select")
        try {
            val w = SuggestionRecordWriter(dir, true)
            val wall = System.currentTimeMillis().toULong()
            val a0 = w.write(
                freshInput(sid = 303u, rk = 0, on = 2).copy(
                    suggestedWord = "\uC548\uB155", typedWord = "\uC548\uB155",
                ),
                1_000_000uL, wall, owner = 33uL,
            )
            val a1 = w.write(
                freshInput(sid = 303u, rk = 1, on = 2).copy(
                    suggestedWord = "\uC548\uB155", typedWord = "\uC548\uB155",
                ),
                1_000_000uL, wall, owner = 33uL,
            )
            val c = w.write(
                freshInput(sid = 404u).copy(
                    suggestedWord = "\uAC00\uB098", typedWord = "\uAC00\uB098",
                ),
                2_000_000uL, wall, owner = 44uL,
            )
            assertTrue(a0.ok && a1.ok && c.ok)
            assertEquals(0, w.select(a0.seq, 50uL, 1_300_000uL))
            assertEquals("not-chosen", w.readSlotForTest(a1.seq)!!.oc)
            assertEquals("pending", w.readSlotForTest(c.seq)!!.oc)
            assertEquals(0, w.settle(a0.seq, "kept", 300uL, 50uL, null))
            assertEquals("pending", w.readSlotForTest(c.seq)!!.oc)
            assertEquals(0, w.roundBoundary("\uAC00\uB098", 2_600_000uL, 404uL))
            assertEquals("dismissed", w.readSlotForTest(c.seq)!!.oc)
        } finally {
            dir.deleteRecursively()
            TraceSession.end()
        }
    }

    @Test fun queueBoundarySettlesOwnHandleOnly() {
        TraceSession.begin()
        val dir = tempDir("suggestion-queue-owner")
        try {
            val manual = ManualExecutor()
            val w = SuggestionRecordWriter(dir, true)
            val q = SuggestionCommandQueue(w, manual)
            val hA = q.suggestionRound(
                1uL, 1_000_000uL, 1_797_768_000_000uL, listOf(completionInput(1uL)),
            )
            val hB = q.suggestionRound(
                2uL, 2_000_000uL, 1_797_768_001_000uL, listOf(completionInput(2uL)),
            )
            assertNotNull(hA)
            assertNotNull(hB)
            manual.drain()
            assertEquals("pending", w.readSlotForTest(hA!!.seqs[0].toULong())!!.oc)
            assertEquals("pending", w.readSlotForTest(hB!!.seqs[0].toULong())!!.oc)
            assertTrue(q.roundBoundary(hB, "\uAC00\uB098", 2_500_000uL))
            manual.drain()
            assertEquals("retyped", w.readSlotForTest(hB.seqs[0].toULong())!!.oc)
            assertEquals("pending", w.readSlotForTest(hA.seqs[0].toULong())!!.oc)
            q.finishInput(3_000_000uL)
            manual.drain()
            assertEquals("unknown", w.readSlotForTest(hA.seqs[0].toULong())!!.oc)
            assertEquals("retyped", w.readSlotForTest(hB.seqs[0].toULong())!!.oc)
        } finally {
            dir.deleteRecursively()
            TraceSession.end()
        }
    }

}
