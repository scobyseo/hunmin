/*
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * OfferRecordWriterTest — pins the Kotlin writer to tests/offer/vector.json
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

class OfferRecordWriterTest {

    private fun fixtureFile(): File {
        val root = System.getenv("HUNMIN_REPO_ROOT") ?: "../../../.."
        return File(root, "tests/offer/vector.json")
    }

    private fun fixture(): JSONObject = JSONObject(fixtureFile().readText(Charsets.UTF_8))

    private fun jstr(o: JSONObject, k: String): String? =
        if (o.has(k) && !o.isNull(k)) o.getString(k) else null

    private fun ju64(o: JSONObject, k: String): ULong = o.get(k).toString().toULong()

    private fun inputFromJson(o: JSONObject): OfferInput {
        fun s(k: String) = jstr(o, k)
        fun i(k: String, d: Int) = if (o.has(k)) o.getInt(k) else d
        return OfferInput(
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
            oid = if (o.has("oid")) ju64(o, "oid") else 0u,
            shown = i("shown", 0),
            oc = s("oc"),
            offeredWord = s("offered_word"),
            typedWord = s("typed_word"),
            prevWord = s("prev_word"),
            finalWord = s("final_word"),
        )
    }

    @Test fun fixturePinsFieldOrderAndKeyId() {
        val f = fixture()
        val key = OfferRecordWriter.unhex(f.getString("test_key_hex"))!!
        assertEquals(32, key.size)
        assertEquals(f.getString("key_id_hex"), OfferRecordWriter.keyIdHex(key))
    }

    @Test fun fixturePinsHmacVectors() {
        val f = fixture()
        val key = OfferRecordWriter.unhex(f.getString("test_key_hex"))!!
        val hv = f.getJSONArray("hmac_vectors")
        for (i in 0 until hv.length()) {
            val o = hv.getJSONObject(i)
            val domain = o.getString("domain")
            val payload = if (o.has("payload_hex"))
                OfferRecordWriter.unhex(o.getString("payload_hex"))!!
            else o.getString("payload").toByteArray(Charsets.UTF_8)
            assertEquals(
                "hmac $domain",
                o.getString("tag"),
                OfferRecordWriter.hmac16Hex(key, domain, payload),
            )
        }
        val rv = f.getJSONArray("hmac_raw_vectors")
        for (i in 0 until rv.length()) {
            val o = rv.getJSONObject(i)
            val k = OfferRecordWriter.unhex(o.getString("key_hex"))!!
            val m = OfferRecordWriter.unhex(o.getString("message_hex"))!!
            assertEquals(o.getString("tag"), OfferRecordWriter.hex(OfferRecordWriter.hmac16Raw(k, m)))
        }
    }

    @Test fun fixturePinsCanonicalRecordBytes() {
        val f = fixture()
        val key = OfferRecordWriter.unhex(f.getString("test_key_hex"))!!
        val cases = f.getJSONArray("cases")
        var maxLen = 0
        for (i in 0 until cases.length()) {
            val c = cases.getJSONObject(i)
            val inp = inputFromJson(c.getJSONObject("input"))
            val rec = OfferRecordWriter.buildRecord(key, inp)
            val line = OfferRecordWriter.renderRecord(rec)
            assertEquals("case ${c.getString("name")}", c.getString("expect"), line)
            val parsed = OfferRecordWriter.parseLine(line.toByteArray(Charsets.US_ASCII))
            assertEquals(line, OfferRecordWriter.renderRecord(parsed))
            maxLen = maxOf(maxLen, line.length)
        }
        assertEquals(f.getInt("max_line_bytes"), maxLen)
        assertTrue(maxLen <= OfferRecordWriter.MAX_LINE)
    }

    @Test fun fixturePinsNegativeRejections() {
        val f = fixture()
        val neg = f.getJSONArray("negative_cases")
        for (i in 0 until neg.length()) {
            val c = neg.getJSONObject(i)
            val line = c.getString("line").toByteArray(Charsets.UTF_8)
            var rejected = false
            try {
                OfferRecordWriter.parseLine(line)
            } catch (e: Exception) {
                rejected = true
            }
            assertTrue("negative case ${c.getString("name")} was accepted", rejected)
        }
    }

    @Test fun fixturePinsRingBytesAndRecovery() {
        val f = fixture()
        val key = OfferRecordWriter.unhex(f.getString("test_key_hex"))!!
        val kid = OfferRecordWriter.keyIdBytes(key)
        val writer = OfferRecordWriter(null, false)
        val rc = f.getJSONArray("ring_cases")
        for (i in 0 until rc.length()) {
            val c = rc.getJSONObject(i)
            val name = c.getString("name")
            if (name.contains("header-generation")) {
                val hf = c.getJSONObject("header_fields")
                val h = OfferRecordWriter.Header(
                    schema = 1,
                    generation = hf.getLong("generation"),
                    writeSeq = hf.get("write_seq").toString().toULong(),
                    ingestSeq = hf.get("ingest_seq").toString().toULong(),
                    droppedOverflow = hf.getLong("dropped_overflow"),
                    droppedExpired = hf.getLong("dropped_expired"),
                    droppedEncode = hf.getLong("dropped_encode"),
                    droppedCorrupt = hf.getLong("dropped_corrupt"),
                    keyId = OfferRecordWriter.unhex(hf.getString("key_id"))!!,
                    lastWallMs = hf.get("last_wall_ms").toString().toULong(),
                )
                assertEquals(name, c.getString("header_hex"), OfferRecordWriter.hex(writer.encodeHeaderForTest(h)))
            }
            if (c.has("slot_hex") && c.has("slot_line")) {
                val slot = writer.encodeSlot(c.getString("slot_line"))
                assertEquals(name, c.getString("slot_hex"), OfferRecordWriter.hex(slot))
                val (st, rec) = writer.decodeSlot(slot, c.getInt("slot_index"), kid)
                assertEquals(1, st)
                assertNotNull(rec)
            }
            if (c.has("torn_slot_hex")) {
                val torn = OfferRecordWriter.unhex(c.getString("torn_slot_hex"))!!
                val (st, _) = writer.decodeSlot(torn, c.getInt("slot_index"), kid)
                assertEquals(-1, st)
            }
            if (name.contains("both-headers-fail-recovery")) {
                val dir = tempDir("offer-recovery")
                try {
                    val ring = File(dir, OfferRecordWriter.RING_FILE)
                    RandomAccessFile(ring, "rw").use { raf ->
                        raf.setLength(OfferRecordWriter.FILE_BYTES.toLong())
                        val bad = OfferRecordWriter.unhex(c.getString("header_hex"))!!
                        val slot = OfferRecordWriter.unhex(c.getString("slot_hex"))!!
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
        oid: ULong = 1u, rk: Int = 0, on: Int = 1, t: ULong = 100u,
        wt: ULong = System.currentTimeMillis().toULong(), shown: Int = 1,
    ) = OfferInput(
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
        oid = oid,
        shown = shown,
        offeredWord = "안녕",
        typedWord = "안녕",
    )

    private fun topHeader(writer: OfferRecordWriter, dir: File): OfferRecordWriter.Header {
        val raf = RandomAccessFile(File(dir, OfferRecordWriter.RING_FILE), "rw")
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
        val dirDisabled = tempDir("offer-off").let { it.deleteRecursively(); it }
        val wOff = OfferRecordWriter(dirDisabled, false)
        assertFalse(wOff.write(freshInput()).ok)
        assertFalse(dirDisabled.exists())

        val dirSecure = tempDir("offer-secure").let { it.deleteRecursively(); it }
        val wSec = OfferRecordWriter(dirSecure, true)
        wSec.setSecure(true)
        assertFalse(wSec.write(freshInput()).ok)
        assertFalse(dirSecure.exists())

        // Returning to a non-secure field allows writing; secure entry itself
        // never created files.
        wSec.setSecure(false)
        val r = wSec.write(freshInput())
        assertTrue(r.ok)
        assertTrue(dirSecure.exists())
        assertEquals(32, File(dirSecure, OfferRecordWriter.KEY_FILE).length().toInt())
        assertEquals(OfferRecordWriter.FILE_BYTES.toLong(), File(dirSecure, OfferRecordWriter.RING_FILE).length())
    }

    @Test fun selectedUncommittedStaysPendingAndStaleSettleDoesNotOverwrite() {
        TraceSession.begin()
        val dir = tempDir("offer-life")
        try {
            val w = OfferRecordWriter(dir, true)
            val r = w.write(freshInput())
            assertTrue(r.ok)
            assertEquals(1uL, r.seq)
            val rounds = ArrayList<List<OfferRecord>>()
            val sink = { recs: List<OfferRecord> -> rounds.add(recs); true }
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
            val before = File(dir, OfferRecordWriter.RING_FILE).readBytes()
            assertEquals(1, w.settle(r.seq, "backspace-undone", 10u, 50u, null))
            assertArrayEquals(before, File(dir, OfferRecordWriter.RING_FILE).readBytes())
            assertEquals(0, w.ingest(sink))
            assertEquals(1, rounds.size)
        } finally {
            dir.deleteRecursively()
            TraceSession.end()
        }
    }

    @Test fun multiCandidateRoundWaitsForAllMembersAndNotChosenIsNotDismissed() {
        TraceSession.begin()
        val dir = tempDir("offer-multi")
        try {
            val w = OfferRecordWriter(dir, true)
            val a = w.write(freshInput(oid = 7u, rk = 0, on = 2, t = 10u))
            val b = w.write(freshInput(oid = 7u, rk = 1, on = 2, t = 10u))
            assertTrue(a.ok && b.ok)
            val rounds = ArrayList<List<OfferRecord>>()
            val sink = { recs: List<OfferRecord> -> rounds.add(recs); true }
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
        val dir = tempDir("offer-ring")
        try {
            val w = OfferRecordWriter(dir, true)
            val key = File(dir, OfferRecordWriter.KEY_FILE)
            val r = w.write(freshInput(wt = (System.currentTimeMillis() - 2 * 3600_000L).toULong()))
            assertTrue(r.ok)
            // Fake a ring that already has write_seq=512 so the next seq wraps
            // onto slot 0 (seq 1) and counts one overflow.
            val kid = OfferRecordWriter.keyIdBytes(File(dir, OfferRecordWriter.KEY_FILE).readBytes())
            val h = OfferRecordWriter.Header(
                generation = 3, writeSeq = 512u, ingestSeq = 0u, keyId = kid,
                lastWallMs = System.currentTimeMillis().toULong(),
            )
            RandomAccessFile(File(dir, OfferRecordWriter.RING_FILE), "rw").use { raf ->
                raf.seek(128); raf.write(w.encodeHeaderForTest(h))
            }
            val r2 = w.write(freshInput(oid = 2u))
            assertTrue(r2.ok)
            assertEquals(513uL, r2.seq)
            val hdr = topHeader(w, dir)
            assertEquals(513uL, hdr.writeSeq)
            assertEquals(1L, hdr.droppedOverflow)
            assertEquals(1uL, hdr.ingestSeq)

            // Reset removes key, ring and snapshots.
            assertTrue(w.reset())
            assertFalse(File(dir, OfferRecordWriter.KEY_FILE).exists())
            assertFalse(File(dir, OfferRecordWriter.RING_FILE).exists())
            assertFalse(File(dir, OfferRecordWriter.STATE_A).exists())
            assertFalse(File(dir, OfferRecordWriter.STATE_B).exists())
        } finally {
            dir.deleteRecursively()
            TraceSession.end()
        }
        // Expired pending round and torn slot.
        TraceSession.begin()
        val d2 = tempDir("offer-exp")
        try {
            val w = OfferRecordWriter(d2, true)
            val old = w.write(freshInput(wt = (System.currentTimeMillis() - 2 * 3600_000L).toULong()))
            assertTrue(old.ok)
            val rounds = ArrayList<List<OfferRecord>>()
            assertEquals(0, w.ingest { recs -> rounds.add(recs); true })
            assertEquals(0, rounds.size)
            assertTrue(topHeader(w, d2).droppedExpired >= 1L)

            val torn = w.write(freshInput(oid = 3u))
            assertTrue(torn.ok)
            val ringFile = File(d2, OfferRecordWriter.RING_FILE)
            RandomAccessFile(ringFile, "rw").use { raf ->
                val idx = ((torn.seq - 1u) % 512u).toInt()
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
        val dir = tempDir("offer-secure-sel")
        try {
            val w = OfferRecordWriter(dir, true)
            val r = w.write(freshInput())
            assertTrue(r.ok)
            assertEquals(0, w.select(r.seq, 50u))
            w.setSecure(true)
            val rec = w.readSlotForTest(r.seq)
            assertNotNull(rec)
            assertEquals("unknown", rec!!.oc)
            assertEquals(50uL, rec.sd)
            assertFalse(w.write(freshInput(oid = 2u)).ok)
            assertEquals(r.seq, w.readSlotForTest(r.seq)!!.seq)
            w.setSecure(false)
            val r2 = w.write(freshInput(oid = 3u))
            assertTrue(r2.ok)
            assertEquals(2uL, r2.seq)
        } finally {
            dir.deleteRecursively()
            TraceSession.end()
        }
    }

    @Test fun newRoundBoundarySettlesPreviousPending() {
        TraceSession.begin()
        val dir = tempDir("offer-boundary")
        try {
            val w = OfferRecordWriter(dir, true)
            val a = w.write(freshInput(oid = 11u))
            assertTrue(a.ok)
            assertEquals(0, w.select(a.seq, 20u))
            val b = w.write(freshInput(oid = 12u))
            assertTrue(b.ok)
            val aRec = w.readSlotForTest(a.seq)
            assertNotNull(aRec)
            assertEquals("kept", aRec!!.oc)
            assertEquals(20uL, aRec.sd)
            assertEquals("pending", w.readSlotForTest(b.seq)!!.oc)
            val rounds = ArrayList<List<OfferRecord>>()
            assertEquals(0, w.ingest { recs -> rounds.add(recs); true })
            assertEquals(1, rounds.size)
            assertEquals("kept", rounds[0][0].oc)
        } finally {
            dir.deleteRecursively()
            TraceSession.end()
        }
    }

    @Test fun roundBoundaryUsesFinalWordForDismissedVersusRetyped() {
        TraceSession.begin()
        val dir = tempDir("offer-boundary-fw")
        try {
            val w = OfferRecordWriter(dir, true)
            val a = w.write(freshInput(oid = 21u))
            val b = w.write(freshInput(oid = 22u))
            assertTrue(a.ok && b.ok)
            assertEquals("unknown", w.readSlotForTest(a.seq)!!.oc)
            val c = w.write(freshInput(oid = 23u))
            assertTrue(c.ok)
            assertEquals("unknown", w.readSlotForTest(b.seq)!!.oc)
            val d = w.write(freshInput(oid = 24u))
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
        val dir = tempDir("offer-txn")
        try {
            val w = OfferRecordWriter(dir, true)
            val a = w.write(freshInput(oid = 31u))
            val b = w.write(freshInput(oid = 32u))
            assertTrue(a.ok && b.ok)
            // a was settled unknown at the new-offer boundary (no final word).
            assertEquals("unknown", w.readSlotForTest(a.seq)!!.oc)
            assertEquals(0, w.settle(b.seq, "dismissed", 10u, null, null))
            var calls = 0
            assertEquals(1, w.ingest { _ -> calls++; calls != 2 })
            assertEquals(2, calls)
            val seen = ArrayList<String>()
            assertEquals(0, w.ingest { recs -> recs.forEach { seen.add(it.oc) }; true })
            assertEquals(2, seen.size)
            assertTrue(seen.contains("unknown"))
            assertTrue(seen.contains("dismissed"))
            val ns = w.write(freshInput(oid = 33u, shown = 0))
            assertTrue(ns.ok)
            var nsCalls = 0
            assertEquals(0, w.ingest { _ -> nsCalls++; true })
            assertEquals(0, nsCalls)
        } finally {
            dir.deleteRecursively()
            TraceSession.end()
        }
    }

    @Test fun shutdownSettlesPendingOffersForNextSession() {
        TraceSession.begin()
        val dir = tempDir("offer-shutdown")
        try {
            val w = OfferRecordWriter(dir, true)
            val a = w.write(freshInput(oid = 41u))
            assertTrue(a.ok)
            assertEquals(0, w.select(a.seq, 25u))
            val b = w.write(freshInput(oid = 42u))
            assertTrue(b.ok)
            // a became kept at the new-offer boundary; b is pending unselected.
            assertEquals("kept", w.readSlotForTest(a.seq)!!.oc)
            w.shutdown()
            val w2 = OfferRecordWriter(dir, true)
            val rounds = ArrayList<List<OfferRecord>>()
            assertEquals(0, w2.ingest { recs -> rounds.add(recs); true })
            assertEquals(2, rounds.size)
            val ocs = rounds.flatten().map { it.oc }.toSet()
            assertTrue(ocs.contains("kept"))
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
        assertEquals(60_000L, HunminInputMethodService.OFFER_INGEST_TIMER_MS)
        assertEquals(true, HunminInputMethodService.shouldOfferTimerRun(true, false))
        assertEquals(false, HunminInputMethodService.shouldOfferTimerRun(true, true))
        assertEquals(false, HunminInputMethodService.shouldOfferTimerRun(false, false))
        val d = File(System.getProperty("java.io.tmpdir"), "offer-gate-${System.nanoTime()}")
        try {
            val integration = createOfferRecordIntegration(d, true)
            if (HunminOfferBuildFlag.ENABLED) {
                assertNotNull(integration)
                integration?.shutdown()
            } else {
                assertNull(integration)
            }
            assertFalse(d.exists())
        } finally {
            d.deleteRecursively()
        }
    }

}
