/*
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * SuggestionRecordWriter — the Android half of the shared candidate suggestion record
 * (FE25 / #428, docs/DESIGN-SUGGESTION-RECORD.md).
 *
 * One implementation in Kotlin, pinned to the same tests/suggestion/vector.json as
 * the shared C writer: canonical record bytes, CRC-32, HMAC-SHA-256 domains,
 * ring header/slot layout, key lifecycle and stale-safe settlement. It owns no
 * model logic: ingest only enumerates/validates settled rounds and hands them
 * to the engine through the callback (JNI in the shipped app).
 */
package org.hunmin.ime

import android.os.Build
import android.system.Os
import java.io.File
import java.io.FileOutputStream
import java.io.RandomAccessFile
import java.nio.channels.FileLock
import java.security.SecureRandom
import java.util.zip.CRC32
import javax.crypto.Mac
import javax.crypto.spec.SecretKeySpec

internal class SuggestionFormatException(message: String) : Exception(message)

internal data class SuggestionRecord(
    val v: Int = 1,
    val ki: String,
    val seq: ULong,
    val s: String,
    val wt: ULong,
    val t: ULong,
    val dt: ULong,
    val sd: ULong?,
    val lat: ULong,
    val mv: String,
    val sf: String,
    val fe: String,
    val lay: String,
    val llay: String?,
    val mode: String,
    val ok: String,
    val cause: String,
    val eu: String,
    val ei: Int,
    val ep: String,
    val ew: Int,
    val ed: Int,
    val gm: Int,
    val fm: Int,
    val fq: Int,
    val mr: UInt,
    val cx: Int,
    val ec: UInt,
    val kf: Int,
    val kr: UInt,
    val kh: String?,
    val sc: Int,
    val rk: Int,
    val on: Int,
    val sid: ULong,
    val shown: Int,
    val sh: String,
    val th: String,
    val ph: String?,
    val fh: String?,
    val oc: String,
    /* v2 appended FE25 fields (#482); null for v1 records. */
    val cl: String? = null,
    val co: Int? = null,
    val ck: String? = null,
    val cf: Int? = null,
    val cv: String? = null,
    val mc: String? = null,
) {
    init {
        require(v == 1 || v == 2) { "v" }
        if (v == 2) {
            require(cl != null && co != null && ck != null && cf != null &&
                    cv != null && mc != null) { "v2 fields" }
        }
    }

    /* Mechanical field export for the JNI ingest wrapper (no model logic).
     * Public (not Kotlin internal) so the JVM method name is exactly
     * `toIngestFields`, which hunmin-jni.c looks up by name; the R8 keep rule
     * anchors it for release builds. */
    fun toIngestFields(): Array<String> = arrayOf(
        seq.toString(), s, ki, wt.toString(), t.toString(), dt.toString(),
        sd?.toString() ?: "", lat.toString(), mv, sf, fe, lay, llay ?: "",
        mode, ok, cause, eu, ei.toString(), ep, ew.toString(), ed.toString(),
        gm.toString(), fm.toString(), fq.toString(), mr.toString(),
        cx.toString(), ec.toString(), kf.toString(), kr.toString(),
        kh ?: "", sc.toString(), rk.toString(), on.toString(), sid.toString(),
        shown.toString(), sh, th, ph ?: "", fh ?: "", oc,
    )

    /* v2 field export (#482): unchanged v1 fields followed by cl/co/ck/cf/cv/mc. */
    fun toIngestFieldsV2(): Array<String> =
        toIngestFields() + arrayOf(
            cl ?: "", (co ?: 0).toString(), ck ?: "", (cf ?: 255).toString(),
            cv ?: "", mc ?: "",
        )
}

internal class SuggestionRecordWriter(
    private val dir: File?,
    var enabled: Boolean = false,
    private val lockTimeoutMs: Int = 500,
) {
    companion object {
        const val SCHEMA_VERSION = 1
        const val SCHEMA_VERSION_V2 = 2
        const val MAX_LINE = 1023
        const val CONFIDENCE_FORMULA = "relative-shown-softmax-v2"
        const val RING_SCHEMA = 2
        const val HEADER_BYTES = 128
        const val SLOT_COUNT = 1024
        const val SLOT_BYTES = 1024
        const val SLOT_DATA = 1023
        const val FILE_BYTES = 256 + 1024 * 1024
        const val LEGACY_SCHEMA = 1
        const val LEGACY_SLOT_COUNT = 512
        const val LEGACY_FILE_BYTES = 524544
        const val MAX_PENDING_ROUNDS = 8
        const val GM_BITS = 0x0003
        const val MAX_AGE_MS = 3_600_000UL
        const val KEY_BYTES = 32
        const val KEY_FILE = "suggestion-key"
        const val RING_FILE = "suggestion-ring"
        const val LOCK_FILE = "suggestion.lock"
        const val STATE_A = "suggestion-state-a"
        const val STATE_B = "suggestion-state-b"

        // Parsed by tools/suggestion_schema.py; keep in canonical JSON order.
        private val SUGGESTION_FIELD_ORDER = listOf(
            "crc", "v", "ki", "seq", "s", "wt", "t", "dt", "sd", "lat", "mv",
            "sf", "fe", "lay", "llay", "mode", "ok", "cause", "eu", "ei", "ep",
            "ew", "ed", "gm", "fm", "fq", "mr", "cx", "ec", "kf", "kr", "kh",
            "sc", "rk", "on", "sid", "shown", "sh", "th", "ph", "fh", "oc"
        );
        private val SUGGESTION_FIELD_ORDER_V2 = listOf(
            "crc", "v", "ki", "seq", "s", "wt", "t", "dt", "sd", "lat", "mv",
            "sf", "fe", "lay", "llay", "mode", "ok", "cause", "eu", "ei", "ep",
            "ew", "ed", "gm", "fm", "fq", "mr", "cx", "ec", "kf", "kr", "kh",
            "sc", "rk", "on", "sid", "shown", "sh", "th", "ph", "fh", "oc",
            "cl", "co", "ck", "cf", "cv", "mc"
        );

        private val OPTIONAL = setOf("sd", "llay", "kh", "ph", "fh")
        private val STRING_RE = Regex("^[A-Za-z0-9._:/%+-]+$")
        private val HEX_RE = Regex("^[0-9a-f]+$")
        private val SESSION_RE = Regex("^[0-9]{4}-[0-9]{2}-[0-9]{2}T[0-9]{2}:[0-9]{2}:[0-9]{2}Z$")
        private const val UINT32_MAX = 4294967295UL
        private const val UINT64_MAX = ULong.MAX_VALUE

        /** Test-only failure injection for the staged-replace rename (API 24
         *  devices use android.system.Os.rename; desktop JVM tests use a
         *  reflective ATOMIC_MOVE host path). */
        @Volatile internal var testAtomicMoveOverride: ((File, File) -> Boolean)? = null

        private val ENUMS = mapOf(
            "sf" to setOf("physical", "onscreen"),
            "fe" to setOf("tsf", "fcitx5", "ibus", "android"),
            "mode" to setOf("hangul", "latin"),
            "ok" to setOf("completion", "typo"),
            "cause" to setOf(
                "none", "physical-neighbour", "transposition-rollover",
                "rare-key-recall", "omission", "doubling", "onscreen-neighbour",
                "digit-in-word", "space-in-word", "unknown", "insertion"
            ),
            "eu" to setOf("none", "key", "syllable"),
            "ep" to setOf("none", "start", "middle", "late"),
            "oc" to setOf(
                "pending", "kept", "dismissed", "retyped", "backspace-undone",
                "not-chosen", "mode-switched", "unknown", "not-shown"
            ),
        )
        private val CL_VALUES = setOf("hangul", "latin")
        private val CK_VALUES = setOf(
            "lexicon", "dictionary", "command", "compound", "ending", "user",
            "mixed", "other"
        )
        private val MC_VALUES = setOf("none", "hangul", "latin", "unknown")
        private val CV_VALUES = setOf(CONFIDENCE_FORMULA)
        private val KNOWN_TYPO_CAUSES = setOf(
            "physical-neighbour", "transposition-rollover", "rare-key-recall",
            "omission", "doubling", "onscreen-neighbour", "digit-in-word",
            "space-in-word", "insertion"
        )

        fun hex(bytes: ByteArray): String {
            val sb = StringBuilder(bytes.size * 2)
            for (b in bytes) sb.append(String.format("%02x", b.toInt() and 0xFF))
            return sb.toString()
        }

        fun unhex(s: String): ByteArray? {
            if (s.length % 2 != 0) return null
            val out = ByteArray(s.length / 2)
            for (i in out.indices) {
                val hi = Character.digit(s[i * 2], 16)
                val lo = Character.digit(s[i * 2 + 1], 16)
                if (hi < 0 || lo < 0) return null
                out[i] = ((hi shl 4) or lo).toByte()
            }
            return out
        }

        fun crc32(data: ByteArray): UInt {
            val c = CRC32()
            c.update(data)
            return c.value.toUInt()
        }

        fun zeroize(b: ByteArray) {
            for (i in b.indices) b[i] = 0
        }

        fun ctEqual(a: ByteArray, b: ByteArray): Boolean {
            if (a.size != b.size) return false
            var d = 0
            for (i in a.indices) d = d or (a[i].toInt() xor b[i].toInt())
            return d == 0
        }

        fun ctEqualText(a: String, b: String): Boolean {
            if (a.length != b.length) return false
            var d = 0
            for (i in a.indices) d = d or (a[i].code xor b[i].code)
            return d == 0
        }

        fun hmacSha256(key: ByteArray, message: ByteArray): ByteArray {
            val mac = Mac.getInstance("HmacSHA256")
            mac.init(SecretKeySpec(key, "HmacSHA256"))
            return mac.doFinal(message)
        }

        fun hmac16Raw(key: ByteArray, message: ByteArray): ByteArray =
            hmacSha256(key, message).copyOfRange(0, 16)

        fun hmac16(key: ByteArray, domain: String, payload: ByteArray): ByteArray {
            val label = domain.toByteArray(Charsets.US_ASCII)
            val msg = ByteArray(label.size + 1 + payload.size)
            System.arraycopy(label, 0, msg, 0, label.size)
            msg[label.size] = 0
            System.arraycopy(payload, 0, msg, label.size + 1, payload.size)
            return hmac16Raw(key, msg)
        }

        fun hmac16Hex(key: ByteArray, domain: String, payload: ByteArray): String =
            hex(hmac16(key, domain, payload))

        fun keyIdBytes(key: ByteArray): ByteArray = hmac16(key, "suggestion1:key-id", ByteArray(0)).copyOfRange(0, 8)
        fun keyIdHex(key: ByteArray): String = hex(keyIdBytes(key))
        /* Raw HMAC primitives (never normalize; tests pin them). */
        fun hashWord(key: ByteArray, word: String): String =
            hmac16Hex(key, "suggestion1:word", word.toByteArray(Charsets.UTF_8))
        fun hashPrefix(key: ByteArray, word: String): String =
            hmac16Hex(key, "suggestion1:prefix", word.toByteArray(Charsets.UTF_8))

        /* The single Kotlin NF implementation (§467.1): compose complete
         * modern L+V(+T) jamo, copy everything else/malformed bytes unchanged. */
        private fun nfDecode(data: ByteArray, i: Int): Pair<Int, Int>? {
            val b = data[i].toInt() and 0xFF
            if (b < 0x80) return Pair(b, 1)
            val n: Int
            var v: Int
            when {
                (b and 0xE0) == 0xC0 -> { n = 2; v = b and 0x1F }
                (b and 0xF0) == 0xE0 -> { n = 3; v = b and 0x0F }
                (b and 0xF8) == 0xF0 -> { n = 4; v = b and 0x07 }
                else -> return null
            }
            if (i + n > data.size) return null
            for (k in 1 until n) {
                val c = data[i + k].toInt() and 0xFF
                if ((c and 0xC0) != 0x80) return null
                v = (v shl 6) or (c and 0x3F)
            }
            if (n == 2 && v < 0x80) return null
            if (n == 3 && v < 0x800) return null
            if (n == 4 && v < 0x10000) return null
            if (v > 0x10FFFF || (v in 0xD800..0xDFFF)) return null
            return Pair(v, n)
        }

        internal fun nfBytes(data: ByteArray): ByteArray {
            val out = ArrayList<Byte>(data.size)
            var p = 0
            while (p < data.size) {
                val dec = nfDecode(data, p)
                if (dec == null) {
                    out.add(data[p]); p++; continue
                }
                val c = dec.first
                val n = dec.second
                if (c in 0x1100..0x1112 && p + n < data.size) {
                    val dv = nfDecode(data, p + n)
                    if (dv != null && dv.first in 0x1161..0x1175) {
                        val v = dv.first
                        var composed = 0xAC00 + ((c - 0x1100) * 21 + (v - 0x1161)) * 28
                        var skip = n + dv.second
                        if (p + skip < data.size) {
                            val dt = nfDecode(data, p + skip)
                            if (dt != null && dt.first in 0x11A8..0x11C2) {
                                composed += dt.first - 0x11A7
                                skip += dt.second
                            }
                        }
                        for (b in String(Character.toChars(composed)).toByteArray(Charsets.UTF_8))
                            out.add(b)
                        p += skip
                        continue
                    }
                }
                for (k in 0 until n) out.add(data[p + k])
                p += n
            }
            return out.toByteArray()
        }

        private fun nf(s: String): ByteArray = nfBytes(s.toByteArray(Charsets.UTF_8))
        private fun hashWordNf(key: ByteArray, word: String): String =
            hmac16Hex(key, "suggestion1:word", nf(word))
        private fun hashPrefixNf(key: ByteArray, word: String): String =
            hmac16Hex(key, "suggestion1:prefix", nf(word))
        fun hashKey(key: ByteArray, layout: String, code: Int): String {
            val l = layout.toByteArray(Charsets.UTF_8)
            val payload = ByteArray(l.size + 3)
            System.arraycopy(l, 0, payload, 0, l.size)
            payload[l.size] = 0
            payload[l.size + 1] = (code and 0xFF).toByte()
            payload[l.size + 2] = ((code shr 8) and 0xFF).toByte()
            return hmac16Hex(key, "suggestion1:key", payload)
        }
        fun hashLayout(key: ByteArray, layout: String): ByteArray =
            hmac16(key, "suggestion1:layout", layout.toByteArray(Charsets.UTF_8)).copyOfRange(0, 8)
        fun hashModel(key: ByteArray, model: String): ByteArray =
            hmac16(key, "suggestion1:model", model.toByteArray(Charsets.UTF_8)).copyOfRange(0, 8)

        /* Producer guard mapping: engine bits 1/2/4 map to record gm 0x1/0x2;
         * raw engine bits are never copied (bit 4 is not a legal gm bit). */
        fun mapGuardBits(entryGuard: Int, listGuard: Int): Int {
            var gm = 0
            if ((entryGuard and 2) != 0 || (listGuard and 1) != 0) gm = gm or 0x0001
            if ((listGuard and 4) != 0) gm = gm or 0x0002
            return gm
        }

        private fun derivedEp(ei: Int, ew: Int): String = when {
            ei == 0 -> "start"
            ei > 0 && (ew == 0 || ei >= ew - 1) -> "late"
            else -> "middle"
        }

        private fun allowedString(s: String, max: Int): Boolean =
            s.isNotEmpty() && s.length <= max && STRING_RE.matches(s)
        private fun hexLower(s: String, len: Int): Boolean =
            s.length == len && HEX_RE.matches(s)

        fun validateRecord(r: SuggestionRecord): String? {
            if (r.v != 1 && r.v != 2) return "v"
            if (r.v == 1 && (r.cl != null || r.co != null || r.ck != null ||
                    r.cf != null || r.cv != null || r.mc != null)) return "v1-v2-fields"
            if (!hexLower(r.ki, 16)) return "ki"
            if (r.seq == 0UL) return "seq"
            if (!SESSION_RE.matches(r.s)) return "s"
            if (!allowedString(r.mv, 48)) return "mv"
            if (!allowedString(r.lay, 31)) return "lay"
            if (r.llay != null && !allowedString(r.llay, 31)) return "llay"
            for ((name, values) in ENUMS) {
                val v = when (name) {
                    "sf" -> r.sf; "fe" -> r.fe; "mode" -> r.mode; "ok" -> r.ok
                    "cause" -> r.cause; "eu" -> r.eu; "ep" -> r.ep; else -> r.oc
                }
                if (v !in values) return name
            }
            if (r.ei !in 0..255 || r.ew !in 0..255 || r.ed !in 0..255) return "error-int"
            if ((r.gm and GM_BITS.inv()) != 0) return "gm"
            if ((r.fm and (0x003F).inv()) != 0) return "fm"
            if ((r.fm and 0x0001) == 0 && r.fq != 0) return "fq"
            if ((r.fm and 0x0004) == 0 && r.cx != 0) return "cx"
            if ((r.fm and 0x0008) == 0 && r.ec != 0u) return "ec"
            if ((r.fm and 0x0010) == 0 && r.kf != 0) return "kf"
            if ((r.fm and 0x0002) == 0) {
                if (r.mr.toULong() != UINT32_MAX) return "mr"
            } else if (r.mr > 499u) return "mr"
            if ((r.fm and 0x0020) == 0) {
                if (r.kr.toULong() != UINT32_MAX) return "kr"
            } else if (r.kr.toULong() > 4294967294UL) return "kr"
            if (((r.fm and 0x0030) != 0) != (r.kh != null)) return "kh"
            if (r.kh != null && !hexLower(r.kh, 32)) return "kh"
            if (r.ph != null && !hexLower(r.ph, 32)) return "ph"
            if (r.fh != null && !hexLower(r.fh, 32)) return "fh"
            if (!hexLower(r.sh, 32) || !hexLower(r.th, 32)) return "word-hash"
            if (r.rk !in 0..7 || r.on !in 1..8 || r.rk >= r.on) return "rank"
            if (r.shown !in 0..1) return "shown"
            if (r.ok == "completion") {
                if (r.cause != "none" || r.eu != "none" || r.ei != 255 ||
                    r.ep != "none" || r.ew != 0 || r.ed != 0) return "completion"
            } else {
                if (r.cause == "none") return "cause"
                if (r.ed !in setOf(1, 2, 255)) return "ed"
                val endOk = r.cause == "omission" || r.cause == "doubling"
                if (r.eu == "none") {
                    if (r.ei != 255 || r.ew != 0 || r.ep != "none") return "unit"
                } else {
                    if (r.ew == 0 || r.ei > 254 || r.ei > r.ew) return "unit"
                    if (r.ei == r.ew && (!endOk || r.ew > 254)) return "unit"
                    if (r.ep != derivedEp(r.ei, r.ew)) return "unit"
                }
                if (r.cause in KNOWN_TYPO_CAUSES) {
                    if (r.eu == "none" || r.ed !in setOf(1, 2)) return "known-typo"
                }
                if (r.cause == "space-in-word" && r.eu != "syllable") return "space-unit"
                if (r.cause in setOf(
                        "physical-neighbour", "transposition-rollover",
                        "rare-key-recall", "omission", "doubling",
                        "onscreen-neighbour", "digit-in-word", "insertion"
                    ) && r.eu != "key") return "key-unit"
            }
            when (r.oc) {
                "not-shown" -> if (r.shown != 0 || r.dt != 0UL || r.sd != null || r.fh != null)
                    return "not-shown"
                else -> {
                    if (r.shown == 0) return "shown-zero"
                    when (r.oc) {
                        "pending" -> if (r.dt != UINT64_MAX || r.fh != null) return "pending"
                        "kept" -> if (r.dt == UINT64_MAX || r.sd == null || r.fh != null) return "kept"
                        "dismissed" -> if (r.dt == UINT64_MAX || r.sd != null || r.fh != null)
                            return "dismissed"
                        "retyped" -> if (r.dt == UINT64_MAX || r.sd != null || r.fh == null ||
                            r.fh == r.th) return "retyped"
                        "backspace-undone" -> if (r.dt == UINT64_MAX || r.sd == null)
                            return "backspace-undone"
                        "not-chosen" -> if (r.dt == UINT64_MAX || r.sd != null || r.fh != null)
                            return "not-chosen"
                        "mode-switched" -> if (r.dt == UINT64_MAX || r.fh != null) return "mode-switched"
                        "unknown" -> if (r.fh != null) return "unknown"
                        else -> return "oc"
                    }
                }
            }
            if (r.v == 2) {
                val cl = r.cl ?: return "cl"
                val co = r.co ?: return "co"
                val ck = r.ck ?: return "ck"
                val cf = r.cf ?: return "cf"
                val cv = r.cv ?: return "cv"
                val mc = r.mc ?: return "mc"
                if (!allowedString(cl, 15) || cl !in CL_VALUES) return "cl"
                if (co !in 0..1) return "co"
                if (!allowedString(ck, 23) || ck !in CK_VALUES) return "ck"
                if (cf !in 0..255) return "cf"
                if (!allowedString(cv, 32) || cv !in CV_VALUES) return "cv"
                if (!allowedString(mc, 15) || mc !in MC_VALUES) return "mc"
                if (r.mode == "latin" && (r.llay == null || r.llay == r.lay))
                    return "latin-layout"
                if (co != (if (cl != r.mode) 1 else 0)) return "co"
                if (r.shown == 1) {
                    if (cf !in 0..100) return "cf"
                } else if (cf != 255) return "cf"
                when (r.oc) {
                    "pending" -> if (mc != "none") return "mc"
                    "kept" -> if (mc != (if (co == 1) cl else "none")) return "mc"
                    "backspace-undone", "dismissed", "retyped",
                    "not-chosen", "not-shown" -> if (mc != "none") return "mc"
                    "mode-switched" -> if (mc !in setOf("hangul", "latin", "unknown"))
                        return "mc"
                    "unknown" -> if (mc !in setOf("none", "unknown")) return "mc"
                    else -> return "oc"
                }
                if (r.mode == "latin" && r.ok == "typo" &&
                    (r.cause in setOf("digit-in-word", "space-in-word") ||
                        r.eu == "syllable")) return "latin-typo"
                if (ck == "mixed") {
                    // FE25 2026-12-26 (#339): mixed stem+particle correlations.
                    if (r.mode != "latin") return "mixed-mode"
                    if (cl != "latin") return "mixed-cl"
                    if (co != 0) return "mixed-co"
                    if (r.ok != "completion") return "mixed-ok"
                    if (r.cause != "none" || r.eu != "none" || r.ei != 255 ||
                        r.ep != "none" || r.ew != 0 || r.ed != 0) return "mixed-meta"
                    when (r.oc) {
                        "mode-switched" -> if (mc !in setOf("hangul", "latin", "unknown"))
                            return "mixed-mc"
                        "unknown" -> if (mc !in setOf("none", "unknown"))
                            return "mixed-mc"
                        else -> if (mc != "none") return "mixed-mc"
                    }
                }
            }
            return null
        }

        fun renderRecord(r: SuggestionRecord): String {
            val err = validateRecord(r)
            if (err != null) throw SuggestionFormatException(err)
            val parts = ArrayList<String>()
            fun s(n: String, v: String) { parts.add("\"$n\":\"$v\"") }
            fun n(n: String, v: String) { parts.add("\"$n\":$v") }
            n("v", r.v.toString())
            s("ki", r.ki)
            n("seq", r.seq.toString())
            s("s", r.s)
            n("wt", r.wt.toString())
            n("t", r.t.toString())
            n("dt", r.dt.toString())
            if (r.sd != null) n("sd", r.sd.toString())
            n("lat", r.lat.toString())
            s("mv", r.mv)
            s("sf", r.sf)
            s("fe", r.fe)
            s("lay", r.lay)
            if (r.llay != null) s("llay", r.llay)
            s("mode", r.mode)
            s("ok", r.ok)
            s("cause", r.cause)
            s("eu", r.eu)
            n("ei", r.ei.toString())
            s("ep", r.ep)
            n("ew", r.ew.toString())
            n("ed", r.ed.toString())
            n("gm", r.gm.toString())
            n("fm", r.fm.toString())
            n("fq", r.fq.toString())
            n("mr", r.mr.toString())
            n("cx", r.cx.toString())
            n("ec", r.ec.toString())
            n("kf", r.kf.toString())
            n("kr", r.kr.toString())
            if (r.kh != null) s("kh", r.kh)
            n("sc", r.sc.toString())
            n("rk", r.rk.toString())
            n("on", r.on.toString())
            n("sid", r.sid.toString())
            n("shown", r.shown.toString())
            s("sh", r.sh)
            s("th", r.th)
            if (r.ph != null) s("ph", r.ph)
            if (r.fh != null) s("fh", r.fh)
            s("oc", r.oc)
            if (r.v == 2) {
                s("cl", r.cl!!)
                n("co", r.co!!.toString())
                s("ck", r.ck!!)
                n("cf", r.cf!!.toString())
                s("cv", r.cv!!)
                s("mc", r.mc!!)
            }
            val body = parts.joinToString(",")
            val crc = crc32(",$body}".toByteArray(Charsets.US_ASCII))
            val line = "{\"crc\":\"%08x\",%s}".format(crc.toLong(), body)
            if (line.length > MAX_LINE) throw SuggestionFormatException("line too long")
            return line
        }

        fun buildRecord(key: ByteArray, input: SuggestionInput, started: String? = null): SuggestionRecord {
            if (input.v == 2) return buildRecordV2(key, input, started)
            val oc = input.oc ?: if (input.shown != 0) "pending" else "not-shown"
            val ki = keyIdHex(key)
            val suggested = input.suggestedWord ?: throw SuggestionFormatException("suggested_word")
            val typed = input.typedWord ?: throw SuggestionFormatException("typed_word")
            val rec = SuggestionRecord(
                v = 1, ki = ki, seq = input.seq,
                s = input.s ?: started ?: throw SuggestionFormatException("session"),
                wt = input.wt, t = input.t,
                dt = input.dt ?: 0u, sd = input.sd, lat = input.lat,
                mv = input.mv, sf = input.sf, fe = input.fe, lay = input.lay,
                llay = input.llay, mode = input.mode, ok = input.ok,
                cause = input.cause, eu = input.eu, ei = input.ei, ep = input.ep,
                ew = input.ew, ed = input.ed, gm = input.gm, fm = input.fm,
                fq = input.fq, mr = input.mr, cx = input.cx, ec = input.ec,
                kf = input.kf, kr = input.kr,
                kh = if ((input.fm and 0x0030) != 0)
                    hashKey(key, input.keyLayout ?: input.lay, input.keyCode) else null,
                sc = input.sc, rk = input.rk, on = input.on, sid = input.sid,
                shown = input.shown,
                sh = hashWordNf(key, suggested), th = hashPrefixNf(key, typed),
                ph = input.prevWord?.let { hashWordNf(key, it) },
                fh = input.finalWord?.let { hashWordNf(key, it) },
                oc = oc,
            )
            val err = validateRecord(rec)
            if (err != null) throw SuggestionFormatException(err)
            return rec
        }

        fun buildRecordV2(key: ByteArray, input: SuggestionInput, started: String? = null): SuggestionRecord {
            val oc = input.oc ?: if (input.shown != 0) "pending" else "not-shown"
            val ki = keyIdHex(key)
            val suggested = input.suggestedWord ?: throw SuggestionFormatException("suggested_word")
            val typed = input.typedWord ?: throw SuggestionFormatException("typed_word")
            val cl = input.cl ?: input.mode
            val co = input.co ?: (if (cl != input.mode) 1 else 0)
            val ck = input.ck ?: "lexicon"
            val cf = input.cf ?: (if (input.shown == 0) 255 else 0)
            val cv = input.cv ?: CONFIDENCE_FORMULA
            val mc = if (oc == "pending" || oc == "not-shown") "none"
                     else (input.mc ?: "none")
            val rec = SuggestionRecord(
                v = 2, ki = ki, seq = input.seq,
                s = input.s ?: started ?: throw SuggestionFormatException("session"),
                wt = input.wt, t = input.t,
                dt = input.dt ?: 0u, sd = input.sd, lat = input.lat,
                mv = input.mv, sf = input.sf, fe = input.fe, lay = input.lay,
                llay = input.llay, mode = input.mode, ok = input.ok,
                cause = input.cause, eu = input.eu, ei = input.ei, ep = input.ep,
                ew = input.ew, ed = input.ed, gm = input.gm, fm = input.fm,
                fq = input.fq, mr = input.mr, cx = input.cx, ec = input.ec,
                kf = input.kf, kr = input.kr,
                kh = if ((input.fm and 0x0030) != 0)
                    hashKey(key, input.keyLayout ?: input.lay, input.keyCode) else null,
                sc = input.sc, rk = input.rk, on = input.on, sid = input.sid,
                shown = input.shown,
                sh = hashWordNf(key, suggested), th = hashPrefixNf(key, typed),
                ph = input.prevWord?.let { hashWordNf(key, it) },
                fh = input.finalWord?.let { hashWordNf(key, it) },
                oc = oc, cl = cl, co = co, ck = ck, cf = cf, cv = cv, mc = mc,
            )
            val err = validateRecord(rec)
            if (err != null) throw SuggestionFormatException(err)
            return rec
        }

        private fun parseUnsigned(tok: String, max: ULong, name: String): ULong {
            if (tok.isEmpty() || tok[0] == '+' || tok[0] == '-') throw SuggestionFormatException("$name number")
            if (tok.length > 1 && tok[0] == '0') throw SuggestionFormatException("$name leading zero")
            if (!tok.all { it in '0'..'9' }) throw SuggestionFormatException("$name number")
            val v = tok.toULongOrNull() ?: throw SuggestionFormatException("$name range")
            if (v > max) throw SuggestionFormatException("$name range")
            return v
        }

        private fun parseSigned(tok: String, name: String): Int {
            if (tok.isEmpty() || tok[0] == '+') throw SuggestionFormatException("$name number")
            if (tok == "-0") throw SuggestionFormatException("$name negative zero")
            val neg = tok[0] == '-'
            val digits = if (neg) tok.substring(1) else tok
            if (digits.isEmpty() || !digits.all { it in '0'..'9' }) throw SuggestionFormatException("$name number")
            if (digits.length > 1 && digits[0] == '0') throw SuggestionFormatException("$name leading zero")
            val mag = digits.toLongOrNull() ?: throw SuggestionFormatException("$name range")
            if (neg) {
                if (mag > 2147483648L) throw SuggestionFormatException("$name range")
                return (-mag).toInt()
            }
            if (mag > 2147483647L) throw SuggestionFormatException("$name range")
            return mag.toInt()
        }

        private fun setString(map: MutableMap<String, String>, name: String, value: String) {
            if (!STRING_RE.matches(value) && value.isNotEmpty()) throw SuggestionFormatException("charset")
            map[name] = value
        }

        fun parseLine(raw: ByteArray): SuggestionRecord {
            for (b in raw) if ((b.toInt() and 0xFF) > 127) throw SuggestionFormatException("non-ascii")
            var end = raw.size
            while (end > 0 && raw[end - 1] == ' '.code.toByte()) end--
            if (end < 2 || end > MAX_LINE) throw SuggestionFormatException("length")
            val text = String(raw, 0, end, Charsets.US_ASCII)
            if (text[0] != '{' || text[end - 1] != '}') throw SuggestionFormatException("object")
            val vals = HashMap<String, Any>()
            var pos = 1
            var lastIdx = -1
            var crcTail = -1
            val stringFields = setOf(
                "crc", "ki", "s", "mv", "sf", "fe", "lay", "llay", "mode",
                "ok", "cause", "eu", "ep", "kh", "sh", "th", "ph", "fh", "oc",
                "cl", "ck", "cv", "mc"
            )
            while (pos < end - 1) {
                if (text[pos] != '"') throw SuggestionFormatException("name")
                pos++
                val ns = pos
                while (pos < end - 1 && text[pos] != '"') pos++
                if (pos >= end - 1) throw SuggestionFormatException("name end")
                val name = text.substring(ns, pos)
                val idx = SUGGESTION_FIELD_ORDER_V2.indexOf(name)
                if (idx < 0) throw SuggestionFormatException("unknown field")
                // Enforce strict order against field index.
                if (idx <= lastIdx) throw SuggestionFormatException("order")
                if (vals.containsKey(name)) throw SuggestionFormatException("duplicate")
                lastIdx = idx
                pos++
                if (pos >= end - 1 || text[pos] != ':') throw SuggestionFormatException("colon")
                pos++
                if (pos >= end - 1) throw SuggestionFormatException("value")
                if (name in stringFields) {
                    if (text[pos] != '"') throw SuggestionFormatException("string")
                    pos++
                    val vs = pos
                    while (pos < end - 1 && text[pos] != '"') {
                        val c = text[pos]
                        if (c == '\\' || c == '"') throw SuggestionFormatException("escape")
                        pos++
                    }
                    if (pos >= end - 1) throw SuggestionFormatException("string end")
                    val value = text.substring(vs, pos)
                    if (value.isEmpty() || !STRING_RE.matches(value))
                        throw SuggestionFormatException("charset")
                    vals[name] = value
                    pos++
                } else {
                    val vs = pos
                    while (pos < end - 1 && text[pos] != ',' && text[pos] != '}') pos++
                    vals[name] = text.substring(vs, pos)
                }
                if (pos < end - 1) {
                    if (text[pos] != ',') throw SuggestionFormatException("comma")
                    if (name == "crc") crcTail = pos
                    pos++
                }
            }
            if (!vals.containsKey("crc") || crcTail < 0) throw SuggestionFormatException("crc")
            fun str(k: String): String = vals[k] as? String ?: throw SuggestionFormatException(k)
            fun us(k: String, max: ULong): ULong = parseUnsigned(vals[k] as? String
                ?: throw SuggestionFormatException(k), max, k)
            fun ui(k: String, max: UInt): UInt {
                val v = us(k, max.toULong())
                return v.toUInt()
            }
            fun si(k: String): Int = parseSigned(vals[k] as? String
                ?: throw SuggestionFormatException(k), k)
            val version = us("v", 65535UL).toInt()
            val order = if (version == 2) SUGGESTION_FIELD_ORDER_V2 else SUGGESTION_FIELD_ORDER
            for (f in order) {
                if (f !in OPTIONAL && !vals.containsKey(f)) throw SuggestionFormatException("missing $f")
            }
            val crc = str("crc")
            if (!hexLower(crc, 8)) throw SuggestionFormatException("crc hex")
            val rec = SuggestionRecord(
                v = version,
                ki = str("ki"),
                seq = us("seq", UINT64_MAX),
                s = str("s"),
                wt = us("wt", UINT64_MAX),
                t = us("t", UINT64_MAX),
                dt = us("dt", UINT64_MAX),
                sd = if (vals.containsKey("sd")) us("sd", UINT64_MAX) else null,
                lat = us("lat", UINT64_MAX),
                mv = str("mv"), sf = str("sf"), fe = str("fe"), lay = str("lay"),
                llay = if (vals.containsKey("llay")) str("llay") else null,
                mode = str("mode"), ok = str("ok"), cause = str("cause"),
                eu = str("eu"), ei = us("ei", 65535UL).toInt(),
                ep = str("ep"), ew = us("ew", 65535UL).toInt(),
                ed = us("ed", 65535UL).toInt(),
                gm = us("gm", 65535UL).toInt(), fm = us("fm", 65535UL).toInt(),
                fq = si("fq"), mr = ui("mr", UInt.MAX_VALUE),
                cx = si("cx"), ec = ui("ec", UInt.MAX_VALUE),
                kf = si("kf"), kr = ui("kr", UInt.MAX_VALUE),
                kh = if (vals.containsKey("kh")) str("kh") else null,
                sc = si("sc"), rk = us("rk", 255UL).toInt(),
                on = us("on", 255UL).toInt(),
                sid = us("sid", UINT64_MAX), shown = us("shown", 1UL).toInt(),
                sh = str("sh"), th = str("th"),
                ph = if (vals.containsKey("ph")) str("ph") else null,
                fh = if (vals.containsKey("fh")) str("fh") else null,
                oc = str("oc"),
                cl = if (vals.containsKey("cl")) str("cl") else null,
                co = if (vals.containsKey("co")) us("co", 1UL).toInt() else null,
                ck = if (vals.containsKey("ck")) str("ck") else null,
                cf = if (vals.containsKey("cf")) us("cf", 255UL).toInt() else null,
                cv = if (vals.containsKey("cv")) str("cv") else null,
                mc = if (vals.containsKey("mc")) str("mc") else null,
            )
            val err = validateRecord(rec)
            if (err != null) throw SuggestionFormatException(err)
            val tail = text.substring(crcTail).toByteArray(Charsets.US_ASCII)
            if ("%08x".format(crc32(tail).toLong()) != crc) throw SuggestionFormatException("crc mismatch")
            if (renderRecord(rec) != text) throw SuggestionFormatException("non-canonical")
            return rec
        }

    }

    // --- ring/key state ----------------------------------------------------
    data class Header(
        var schema: Int = RING_SCHEMA,
        var generation: Long = 0,
        var writeSeq: ULong = 0u,
        var ingestSeq: ULong = 0u,
        var droppedOverflow: Long = 0,
        var droppedExpired: Long = 0,
        var droppedEncode: Long = 0,
        var droppedCorrupt: Long = 0,
        var keyId: ByteArray = ByteArray(8),
        var lastWallMs: ULong = 0u,
        var droppedOldSchema: Long = 0,
    ) {
        override fun equals(other: Any?): Boolean = other is Header &&
            schema == other.schema && generation == other.generation &&
            writeSeq == other.writeSeq && ingestSeq == other.ingestSeq &&
            droppedOverflow == other.droppedOverflow &&
            droppedExpired == other.droppedExpired &&
            droppedEncode == other.droppedEncode &&
            droppedCorrupt == other.droppedCorrupt &&
            keyId.contentEquals(other.keyId) && lastWallMs == other.lastWallMs &&
            droppedOldSchema == other.droppedOldSchema
        override fun hashCode(): Int = writeSeq.hashCode()
    }

    @Volatile var secureActive: Boolean = false
    @Volatile var newerSchema: Boolean = false
    @Volatile var skippedLocked: Int = 0
    @Volatile private var writerEpoch: ULong = 1uL
    val epoch: ULong get() = writerEpoch
    /* One flag-gated owner of the 32-byte key (no free raw key field). */
    internal val vault = SuggestionKeyVault()
    @Volatile internal var lastBaseModel: String? = null
    private var keyId: ByteArray? = null
    private data class PendingSuggestion(
        val seq: ULong, val suggestionUs: ULong, var selected: Boolean = false, var sd: ULong = 0uL,
    )
    /* FE25 2027-01-01 amendment: pending rounds are owner-scoped. Each owner
     * (frontend editor/context/round handle) holds at most one open round;
     * concurrent owners are bounded and never settle or merge each other. */
    private class PendingRound(
        val owner: ULong,
        var sid: ULong,
        val entries: ArrayList<PendingSuggestion> = ArrayList(),
    )
    private val pendingRounds = ArrayList<PendingRound>()

    private fun findPendingRound(owner: ULong): PendingRound? =
        pendingRounds.firstOrNull { it.owner == owner }

    private fun findPendingRoundBySid(sid: ULong): PendingRound? =
        pendingRounds.firstOrNull { it.sid == sid }

    private fun findPendingRoundBySeq(seq: ULong): PendingRound? =
        pendingRounds.firstOrNull { r -> r.entries.any { it.seq == seq } }

    private fun allPendingEntries(): List<PendingSuggestion> =
        pendingRounds.flatMap { it.entries.toList() }

    private fun clearAllPending() {
        pendingRounds.clear()
    }
    private var lastSessionId: String? = null
    private var startupReconciled = false
    /* Wall-clock ms at writer creation, used only for the same-second process
     * restart fallback in stale-pending detection (FE27 E9); never a duration. */
    private val writerStartedWallMs: ULong = System.currentTimeMillis().toULong()
    internal var ingestSink: SuggestionIngestSink? = null

    fun setSink(sink: SuggestionIngestSink?) { ingestSink = sink }
    fun setSink(legacy: ((List<SuggestionRecord>) -> Boolean)?) {
        ingestSink = if (legacy == null) null else object : SuggestionIngestSink {
            override fun begin(): Int = SuggestionIngestResult.OK
            override fun round(records: List<SuggestionRecord>): Int =
                if (legacy(records)) SuggestionIngestResult.OK else SuggestionIngestResult.RETRY
            override fun finish(): Int = SuggestionIngestResult.OK
            override fun flush(): Int = SuggestionIngestResult.OK
        }
    }

    private fun curUs(): ULong = try {
        TraceSession.nowUs().coerceAtLeast(0L).toULong()
    } catch (e: Exception) { 0uL }

    fun shutdown() = shutdown(curUs())

    fun shutdown(eventUs: ULong) {
        if (enabled && !newerSchema) {
            val copy = allPendingEntries()
            val wasSecure = secureActive
            secureActive = false
            for (p in copy) {
                val dt = if (eventUs >= p.suggestionUs) (eventUs - p.suggestionUs) / 1000uL else 0uL
                /* Session end is not a word boundary: selected-uncommitted is
                 * unknown with sd preserved (never kept). */
                if (p.selected) settle(p.seq, "unknown", dt, p.sd, null)
                else settle(p.seq, "unknown", dt, null, null)
            }
            clearAllPending()
            secureActive = wasSecure
            ingestSink?.let { ingest(it) }
        }
        enabled = false
        vault.retire()
        keyId?.let { zeroize(it) }
        keyId = null
        clearAllPending()
        ingestSink = null
    }

    fun setSecure(value: Boolean) { setSecureField(value, curUs()) }

    private fun ensureDir(): File? {
        val d = dir ?: return null
        if (!d.exists()) {
            if (!d.mkdirs() && !d.isDirectory) return null
        }
        return if (d.isDirectory) d else null
    }

    private fun withLock(exclusive: Boolean, timeoutMs: Int = lockTimeoutMs, body: () -> Unit): Boolean {
        val d = ensureDir() ?: return false
        val lockFile = File(d, LOCK_FILE)
        var raf: RandomAccessFile? = null
        var lock: FileLock? = null
        try {
            raf = RandomAccessFile(lockFile, "rw")
            /* Monotonic deadline (E11): a wall-clock sleep/NTP jump must not
             * lengthen or shorten the lock wait. */
            val deadlineNanos = System.nanoTime() + timeoutMs.toLong() * 1_000_000L
            while (lock == null) {
                try {
                    lock = raf.channel.tryLock(0L, Long.MAX_VALUE, !exclusive)
                } catch (e: Exception) {
                    lock = null
                }
                if (lock == null) {
                    if (System.nanoTime() >= deadlineNanos) {
                        skippedLocked++
                        return false
                    }
                    Thread.sleep(5)
                }
            }
            body()
            return true
        } catch (e: Exception) {
            return false
        } finally {
            try { lock?.release() } catch (_: Exception) {}
            try { raf?.close() } catch (_: Exception) {}
        }
    }

    private fun loadKey(d: File): ByteArray? {
        val f = File(d, KEY_FILE)
        if (!f.isFile) return null
        try {
            val b = f.readBytes()
            if (b.size != KEY_BYTES || b.all { it == 0.toByte() }) return null
            f.setReadable(true, true); f.setWritable(true, true)
            return b
        } catch (e: Exception) {
            return null
        }
    }

    /** Load an existing key file and install it into the vault (never creates). */
    private fun installExistingKeyFromDisk(d: File): Boolean {
        val k = loadKey(d) ?: return false
        vault.install(k)
        keyId?.let { zeroize(it) }
        keyId = keyIdBytes(k)
        zeroize(k)
        return true
    }

    /** Create/load the key and return a balanced vault lease for the operation. */
    private fun ensureKeyLeaseLocked(d: File): SuggestionKeyVault.Lease? {
        if (installExistingKeyFromDisk(d)) return vault.acquire()
        val fresh = ByteArray(KEY_BYTES)
        val rnd = SecureRandom()
        do { rnd.nextBytes(fresh) } while (fresh.all { it == 0.toByte() })
        val target = File(d, KEY_FILE)
        val temp = File(d, "$KEY_FILE.tmp.${System.nanoTime()}")
        try {
            FileOutputStream(temp).use { out ->
                out.write(fresh)
                out.flush()
                out.fd.sync()
            }
            temp.setReadable(true, true); temp.setWritable(true, true)
            if (!temp.renameTo(target)) {
                if (target.exists() && !target.delete()) { temp.delete(); zeroize(fresh); return null }
                if (!temp.renameTo(target)) { temp.delete(); zeroize(fresh); return null }
            }
            removeRingAndState(d)
            // If another process somehow made a valid key, use it instead.
            val existing = loadKey(d) ?: fresh
            val sameAsFresh = existing.contentEquals(fresh)
            vault.install(existing)
            keyId?.let { zeroize(it) }
            keyId = keyIdBytes(existing)
            zeroize(fresh)
            if (existing !== fresh) zeroize(existing)
            if (!sameAsFresh) removeRingAndState(d)
            return vault.acquire()
        } catch (e: Exception) {
            try { temp.delete() } catch (_: Exception) {}
            zeroize(fresh)
            return null
        }
    }

    private fun removeRingAndState(d: File) {
        File(d, RING_FILE).delete()
        File(d, "$RING_FILE.tmp").delete()
        File(d, STATE_A).delete()
        File(d, STATE_B).delete()
    }

    private fun encodeHeader(h: Header): ByteArray {
        val b = ByteArray(HEADER_BYTES)
        System.arraycopy("HUNSUG01".toByteArray(Charsets.US_ASCII), 0, b, 0, 8)
        put16(b, 8, h.schema)
        put16(b, 10, HEADER_BYTES)
        put16(b, 12, if (h.schema == LEGACY_SCHEMA) LEGACY_SLOT_COUNT else SLOT_COUNT)
        put16(b, 14, SLOT_BYTES)
        put32(b, 16, h.generation)
        put64(b, 20, h.writeSeq)
        put64(b, 28, h.ingestSeq)
        put32(b, 36, h.droppedOverflow)
        put32(b, 40, h.droppedExpired)
        put32(b, 44, h.droppedEncode)
        put32(b, 48, h.droppedCorrupt)
        System.arraycopy(h.keyId, 0, b, 52, 8)
        put64(b, 60, h.lastWallMs)
        if (h.schema >= RING_SCHEMA) put32(b, 68, h.droppedOldSchema)
        put32(b, 124, crc32(b.copyOfRange(0, 124)).toLong())
        return b
    }

    private fun decodeHeader(b: ByteArray): Pair<Int, Header?> {
        if (b.size != HEADER_BYTES) return Pair(-1, null)
        if (String(b, 0, 8, Charsets.US_ASCII) != "HUNSUG01") return Pair(-1, null)
        if (get32(b, 124) != crc32(b.copyOfRange(0, 124)).toLong()) return Pair(-1, null)
        val schema = get16(b, 8)
        if (schema > RING_SCHEMA) return Pair(1, null)
        if (schema < RING_SCHEMA) return Pair(-2, null)
        if (get16(b, 10) != HEADER_BYTES || get16(b, 12) != SLOT_COUNT ||
            get16(b, 14) != SLOT_BYTES) return Pair(-1, null)
        val h = Header(
            schema = schema,
            generation = get32(b, 16),
            writeSeq = get64u(b, 20),
            ingestSeq = get64u(b, 28),
            droppedOverflow = get32(b, 36),
            droppedExpired = get32(b, 40),
            droppedEncode = get32(b, 44),
            droppedCorrupt = get32(b, 48),
            keyId = b.copyOfRange(52, 60),
            lastWallMs = get64u(b, 60),
            droppedOldSchema = if (schema >= RING_SCHEMA) get32(b, 68) else 0,
        )
        return Pair(0, h)
    }

    private fun put16(b: ByteArray, o: Int, v: Int) {
        b[o] = (v and 0xFF).toByte(); b[o + 1] = ((v shr 8) and 0xFF).toByte()
    }
    private fun put32(b: ByteArray, o: Int, v: Long) {
        for (i in 0 until 4) b[o + i] = ((v shr (8 * i)) and 0xFF).toByte()
    }
    private fun put32(b: ByteArray, o: Int, v: Int) = put32(b, o, v.toLong())
    private fun put64(b: ByteArray, o: Int, v: ULong) {
        for (i in 0 until 8) b[o + i] = ((v shr (8 * i)) and 0xFFu).toByte()
    }
    private fun get16(b: ByteArray, o: Int): Int =
        (b[o].toInt() and 0xFF) or ((b[o + 1].toInt() and 0xFF) shl 8)
    private fun get32(b: ByteArray, o: Int): Long {
        var v = 0L
        for (i in 0 until 4) v = v or ((b[o + i].toLong() and 0xFF) shl (8 * i))
        return v
    }
    private fun get64u(b: ByteArray, o: Int): ULong {
        var v = 0uL
        for (i in 0 until 8) v = v or ((b[o + i].toULong() and 0xFFuL) shl (8 * i))
        return v
    }

    fun encodeHeaderForTest(h: Header): ByteArray = encodeHeader(h)
    fun decodeHeaderForTest(b: ByteArray): Pair<Int, Header?> = decodeHeader(b)
    fun readSlotForTest(seq: ULong): SuggestionRecord? = readSlotRecord(seq)

    fun loadRingForTest(d: File, kid: ByteArray): LoadedRing? {
        val raf = try { RandomAccessFile(File(d, RING_FILE), "rw") } catch (e: Exception) { return null }
        return try {
            val r = loadRing(raf, kid)
            if (r.first == 0) r.second else null
        } finally { raf.close() }
    }

    fun encodeSlot(line: String): ByteArray {
        val raw = line.toByteArray(Charsets.US_ASCII)
        require(raw.size <= SLOT_DATA)
        val b = ByteArray(SLOT_BYTES) { 0x20 }
        System.arraycopy(raw, 0, b, 0, raw.size)
        b[SLOT_DATA] = 0x0A
        return b
    }

    fun decodeSlot(b: ByteArray, index: Int, kid: ByteArray): Pair<Int, SuggestionRecord?> {
        if (b.size != SLOT_BYTES) return Pair(-1, null)
        if (b.all { it == 0.toByte() }) return Pair(0, null)
        if (b[0] != '{'.code.toByte() || b[SLOT_DATA] != 0x0A.toByte()) return Pair(-1, null)
        return try {
            val rec = parseLine(b.copyOfRange(0, SLOT_DATA))
            if (!ctEqualText(rec.ki, hex(kid))) return Pair(-1, null)
            if (rec.seq == 0uL || ((rec.seq - 1u) % SLOT_COUNT.toULong()).toInt() != index)
                return Pair(-1, null)
            val line = renderRecord(rec)
            val raw = line.toByteArray(Charsets.US_ASCII)
            if (raw.size > SLOT_DATA) return Pair(-1, null)
            if (!b.copyOfRange(0, raw.size).contentEquals(raw)) return Pair(-1, null)
            for (i in raw.size until SLOT_DATA) if (b[i] != 0x20.toByte()) return Pair(-1, null)
            Pair(1, rec)
        } catch (e: Exception) {
            Pair(-1, null)
        }
    }

    private fun openRingFile(d: File): RandomAccessFile? {
        return try {
            val f = File(d, RING_FILE)
            if (!f.exists()) return null
            val raf = RandomAccessFile(f, "rw")
            if (raf.length() == 0L) raf.setLength(FILE_BYTES.toLong())
            if (raf.length() < 256L) { raf.close(); return null }
            raf
        } catch (e: Exception) { null }
    }

    private fun createRingFile(d: File): RandomAccessFile? {
        return try {
            val f = File(d, RING_FILE)
            val raf = RandomAccessFile(f, "rw")
            if (raf.length() == 0L) raf.setLength(FILE_BYTES.toLong())
            if (raf.length() < 256L) { raf.close(); return null }
            raf
        } catch (e: Exception) { null }
    }

    private fun legacyHeader(b: ByteArray): Boolean {
        if (b.size != HEADER_BYTES) return false
        if (String(b, 0, 8, Charsets.US_ASCII) != "HUNSUG01") return false
        return get16(b, 8) == LEGACY_SCHEMA && get16(b, 10) == HEADER_BYTES &&
            get16(b, 12) == LEGACY_SLOT_COUNT && get16(b, 14) == SLOT_BYTES
    }

    private fun readAt(raf: RandomAccessFile, off: Long, buf: ByteArray) {
        raf.seek(off); raf.readFully(buf)
    }
    private fun writeAt(raf: RandomAccessFile, off: Long, buf: ByteArray) {
        raf.seek(off); raf.write(buf)
    }

    private fun writeHeader(raf: RandomAccessFile, h: Header, pos: Int) {
        writeAt(raf, pos.toLong() * HEADER_BYTES, encodeHeader(h))
    }

    data class LoadedRing(val header: Header, var primaryPos: Int, val recovered: Boolean)

    private fun loadRing(raf: RandomAccessFile, kid: ByteArray): Pair<Int, LoadedRing?> {
        val raw = Array(2) { ByteArray(HEADER_BYTES) }
        val fileLen = raf.length()
        if (fileLen == LEGACY_FILE_BYTES.toLong()) {
            var legacy = false
            for (i in 0..1) {
                readAt(raf, i.toLong() * HEADER_BYTES, raw[i])
                if (legacyHeader(raw[i])) legacy = true
            }
            if (legacy) return Pair(-3, null)
        }
        var newer = false
        var sawOld = false
        val valid = BooleanArray(2)
        val hdrs = arrayOfNulls<Header>(2)
        for (i in 0..1) {
            readAt(raf, i.toLong() * HEADER_BYTES, raw[i])
            val (rc, h) = decodeHeader(raw[i])
            if (rc == 1) newer = true
            else if (rc == -2) sawOld = true
            else if (rc == 0 && h != null) { valid[i] = true; hdrs[i] = h }
        }
        if (newer) return Pair(1, null)
        var win = -1
        if (valid[0] && valid[1]) win = if (hdrs[1]!!.generation > hdrs[0]!!.generation) 1 else 0
        else if (valid[0]) win = 0 else if (valid[1]) win = 1
        if (win >= 0) {
            val h = hdrs[win]!!
            if (!ctEqual(h.keyId, kid)) return Pair(2, LoadedRing(h, win, false))
            return Pair(0, LoadedRing(h, win, false))
        }
        val fresh = raw[0].all { it == 0.toByte() } && raw[1].all { it == 0.toByte() }
        var anySlot = false
        var maxSeq = 0uL
        val slot = ByteArray(SLOT_BYTES)
        val scanCount = minOf(SLOT_COUNT.toLong(),
            if (fileLen > 256L) (fileLen - 256L) / SLOT_BYTES else 0L).toInt()
        for (i in 0 until scanCount) {
            readAt(raf, 256L + i.toLong() * SLOT_BYTES, slot)
            if (slot.all { it == 0.toByte() }) continue
            anySlot = true
            val (st, rec) = decodeSlot(slot, i, kid)
            if (st == 1 && rec != null && rec.seq > maxSeq) maxSeq = rec.seq
        }
        if (fileLen != FILE_BYTES.toLong()) raf.setLength(FILE_BYTES.toLong())
        val h = Header(keyId = kid.copyOf(), generation = 1)
        if (fresh && !anySlot) {
            h.droppedCorrupt = 0
        } else {
            h.writeSeq = maxSeq
            h.ingestSeq = if (maxSeq > SLOT_COUNT.toULong()) maxSeq - SLOT_COUNT.toULong() else 0uL
            h.droppedCorrupt = if (sawOld) 2 else 1
        }
        writeHeader(raf, h, 0)
        raf.fd.sync()
        return Pair(0, LoadedRing(h, 0, !(fresh && !anySlot)))
    }

    private fun sessionStarted(): String = try { TraceSession.begin() } catch (e: Exception) { "" }
    private fun wallMs(): ULong = System.currentTimeMillis().toULong()

    /* FE27 E9: a pending row not owned by this writer's in-memory pending set
     * and carrying another session id (or a same-second process restart) is a
     * dead/previous session's row. Expired rows stay for the expiry walk so
     * dropped_expired keeps its documented basis. */
    private fun isStalePending(
        rec: SuggestionRecord, currentSession: String, effectiveNow: ULong,
    ): Boolean {
        if (rec.oc != "pending") return false
        if (findPendingRoundBySeq(rec.seq) != null) return false
        if (effectiveNow >= rec.wt && effectiveNow - rec.wt > MAX_AGE_MS) return false
        if (rec.s != currentSession) return true
        val proc = sessionStarted()
        if (proc.isNotEmpty() && currentSession == proc && rec.s == proc &&
            rec.wt < writerStartedWallMs) return true
        return false
    }

    /* Settle stale pending rows as unknown (sd preserved for a selected carrier,
     * unselected siblings of that carrier as not-chosen) so a recovered round
     * stays ingest-valid and never blocks later rounds. */
    private fun reconcileStalePendingLocked(
        raf: RandomAccessFile, h: Header, kid: ByteArray,
        currentSession: String, effectiveNow: ULong,
    ) {
        var cursor = h.ingestSeq + 1uL
        while (cursor <= h.writeSeq) {
            val idx = ((cursor - 1uL) % SLOT_COUNT.toULong()).toInt()
            val slot = ByteArray(SLOT_BYTES)
            readAt(raf, 256L + idx.toLong() * SLOT_BYTES, slot)
            val (st, first) = decodeSlot(slot, idx, kid)
            if (st != 1 || first == null || first.seq != cursor || first.oc != "pending") {
                cursor += 1uL
                continue
            }
            if (first.rk == 0 && first.on in 1..8) {
                val members = ArrayList<SuggestionRecord>()
                val memberSeqs = ArrayList<ULong>()
                var scan = cursor
                while (scan <= h.writeSeq && members.size < first.on) {
                    val i2 = ((scan - 1uL) % SLOT_COUNT.toULong()).toInt()
                    val sl2 = ByteArray(SLOT_BYTES)
                    readAt(raf, 256L + i2.toLong() * SLOT_BYTES, sl2)
                    val (st2, m) = decodeSlot(sl2, i2, kid)
                    if (st2 != 1 || m == null || m.sid != first.sid ||
                        m.on != first.on || m.rk != members.size || m.v != first.v) break
                    if (m.shown == 0 || m.oc == "not-shown") break
                    members.add(m)
                    memberSeqs.add(scan)
                    scan += 1uL
                }
                val pendingIdx = members.indices.filter { members[it].oc == "pending" }
                if (pendingIdx.isNotEmpty()) {
                    val stale = pendingIdx.all {
                        isStalePending(members[it], currentSession, effectiveNow)
                    }
                    if (!stale) {
                        cursor = memberSeqs.last() + 1uL
                        continue
                    }
                    val carrier = members.firstOrNull { it.sd != null }
                    for (i in pendingIdx) {
                        val m = members[i]
                        val outcome: String
                        val dt: ULong
                        if (carrier != null && m.sd == null) {
                            outcome = "not-chosen"
                            dt = carrier.sd ?: 0uL
                        } else {
                            outcome = "unknown"
                            dt = ULong.MAX_VALUE
                        }
                        val base = m.copy(oc = outcome, dt = dt, sd = m.sd, fh = null)
                        val upd = if (m.v == 2) base.copy(mc = "none") else base
                        if (validateRecord(upd) != null)
                            throw SuggestionFormatException("stale")
                        val mi = ((memberSeqs[i] - 1uL) % SLOT_COUNT.toULong()).toInt()
                        writeAt(raf, 256L + mi.toLong() * SLOT_BYTES,
                            encodeSlot(renderRecord(upd)))
                    }
                    cursor = memberSeqs.last() + 1uL
                    continue
                }
                if (members.isNotEmpty()) {
                    cursor = memberSeqs.last() + 1uL
                    continue
                }
            } else if (isStalePending(first, currentSession, effectiveNow)) {
                val base = first.copy(oc = "unknown", dt = ULong.MAX_VALUE,
                    sd = first.sd, fh = null)
                val upd = if (first.v == 2) base.copy(mc = "none") else base
                if (validateRecord(upd) != null) throw SuggestionFormatException("stale")
                writeAt(raf, 256L + idx.toLong() * SLOT_BYTES,
                    encodeSlot(renderRecord(upd)))
            }
            cursor += 1uL
        }
    }

    class WriteResult(val seq: ULong, val ok: Boolean, val status: Int = 0,
                      val epoch: ULong = 0uL)

    fun write(input: SuggestionInput): WriteResult = write(input, curUs(), wallMs())

    fun write(
        input: SuggestionInput, suggestionUs: ULong, wallMs: ULong, owner: ULong = 0uL,
    ): WriteResult {
        if (!enabled || secureActive || newerSchema)
            return WriteResult(0u, false, 0, writerEpoch)
        val ownerRound = findPendingRound(owner)
        if (ownerRound != null && ownerRound.sid != input.sid) {
            val brc = implicitBoundary(suggestionUs, owner)
            if (brc < 0) return WriteResult(0u, false, brc, writerEpoch)
        }
        if (findPendingRound(owner) == null) {
            while (pendingRounds.size >= MAX_PENDING_ROUNDS) {
                val oldest = pendingRounds.firstOrNull() ?: break
                val eo = oldest.owner
                val brc = implicitBoundary(suggestionUs, eo)
                if (brc < 0) return WriteResult(0u, false, brc, writerEpoch)
                if (pendingRounds.isNotEmpty() && pendingRounds[0].owner == eo)
                    pendingRounds.removeAt(0)
            }
        }
        val d = ensureDir() ?: return WriteResult(0u, false, -1, writerEpoch)
        var result = WriteResult(0u, false, -1, writerEpoch)
        withLock(true) {
            val lease = ensureKeyLeaseLocked(d) ?: return@withLock
            val k = lease.key
            val kid = keyId ?: keyIdBytes(k).also { keyId = it }
            try {
            var raf: RandomAccessFile? = null
            try {
                raf = createRingFile(d) ?: return@withLock
                var loaded = loadRing(raf, kid)
                if (loaded.first == -3) {
                    /* Legacy schema-1 ring: drop/replace it under the lock,
                     * keep the schema-1 state snapshots, count the loss. */
                    raf.close(); raf = null
                    File(d, RING_FILE).delete()
                    raf = createRingFile(d) ?: return@withLock
                    val fresh = Header(
                        schema = RING_SCHEMA, generation = 1,
                        keyId = kid.copyOf(), droppedOldSchema = 1,
                    )
                    writeHeader(raf, fresh, 0)
                    raf.fd.sync()
                    loaded = Pair(0, LoadedRing(fresh, 0, false))
                }
                if (loaded.first == 1) { newerSchema = true; result = WriteResult(0u, false, 1, writerEpoch); return@withLock }
                if (loaded.first == 2) {
                    raf.close(); removeRingAndState(d); raf = createRingFile(d) ?: return@withLock
                    loaded = loadRing(raf, kid)
                }
                if (loaded.first != 0 || loaded.second == null) return@withLock
                val lr = loaded.second!!
                val h = lr.header
                val effectiveSession = input.s ?: sessionStarted()
                if (!startupReconciled) {
                    reconcileStalePendingLocked(
                        raf, h, kid, effectiveSession, maxOf(h.lastWallMs, wallMs),
                    )
                    startupReconciled = true
                }
                val oc = input.oc ?: if (input.shown != 0) "pending" else "not-shown"
                if (oc != "pending" && oc != "not-shown") return@withLock
                val local = input.copy(
                    seq = h.writeSeq + 1uL, s = effectiveSession,
                    t = suggestionUs / 1000uL, wt = wallMs,
                    dt = if (oc == "pending") ULong.MAX_VALUE else 0uL,
                    sd = null, finalWord = null, oc = oc,
                )
                val rec = buildRecord(k, local)
                SuggestionModel.baseModelVersion(local.mv)?.let { lastBaseModel = it }
                val seq = h.writeSeq + 1uL
                val withSeq = rec.copy(seq = seq, ki = hex(kid))
                val line = renderRecord(withSeq)
                val raw = line.toByteArray(Charsets.US_ASCII)
                if (raw.size > SLOT_DATA) {
                    h.droppedEncode++
                    val np = if (lr.primaryPos == 0) 1 else 0
                    h.generation++
                    if (h.generation == 0L) h.generation = 1
                    writeHeader(raf, h, np)
                    lr.primaryPos = np
                    return@withLock
                }
                val index = ((seq - 1u) % SLOT_COUNT.toULong()).toInt()
                val off = 256L + index.toLong() * SLOT_BYTES
                val existing = ByteArray(SLOT_BYTES)
                readAt(raf, off, existing)
                if (!existing.all { it == 0.toByte() }) {
                    val (st, old) = decodeSlot(existing, index, kid)
                    if (st == 1 && old != null) {
                        val expected = if (seq > SLOT_COUNT.toULong()) seq - SLOT_COUNT.toULong() else 0uL
                        if (old.seq == expected && old.seq > h.ingestSeq) {
                            h.droppedOverflow++
                            h.ingestSeq = old.seq
                        }
                    } else {
                        h.droppedCorrupt++
                    }
                }
                writeAt(raf, off, encodeSlot(line))
                h.writeSeq = seq
                if (wallMs > h.lastWallMs) h.lastWallMs = wallMs
                val newPos = if (lr.primaryPos < 0) 0 else 1 - lr.primaryPos
                h.generation++
                if (h.generation == 0L) h.generation = 1
                writeHeader(raf, h, newPos)
                lr.primaryPos = newPos
                lastSessionId = effectiveSession
                result = WriteResult(seq, true, 0, writerEpoch)
                if (oc == "pending") {
                    var r = findPendingRound(owner)
                    if (r == null) {
                        r = PendingRound(owner, input.sid)
                        pendingRounds.add(r)
                    } else if (r.sid != input.sid) {
                        r.sid = input.sid
                        r.entries.clear()
                    }
                    if (r.entries.size < 8)
                        r.entries.add(PendingSuggestion(seq, suggestionUs))
                }
            } catch (e: Exception) {
                result = WriteResult(0u, false, -1, writerEpoch)
            } finally {
                try { raf?.close() } catch (_: Exception) {}
            }
            } finally { vault.release(lease) }
        }
        return result
    }

    /** #339 deferred-publish FE25 precommit: atomically replace a pending,
     *  unselected round with staged rows under the same sid/suggestion time/
     *  typed-word hash (new rk/on/candidate fields, lat suggestion->precommit).
     *  On any validation/write failure the previous pending round stays
     *  readable and no partial new round is left; returns true on success. */
    private fun replaceRingTempMove(temp: File, target: File): Boolean {
        val override = testAtomicMoveOverride
        if (override != null) {
            return try { override(temp, target) } catch (_: Throwable) { false }
        }
        return platformAtomicMove(temp, target)
    }

    /** Same-directory atomic rename that replaces an existing ring image.
     *  Android minSdk 24 always has android.system.Os.rename (API 21+, POSIX
     *  rename(2)), so no java.nio.file (API 26) reference exists in the APK
     *  bytecode path. On the desktop JVM unit-test host only (SDK_INT 0 in
     *  the stubbed test runtime) reflection requires ATOMIC_MOVE; there is no
     *  silent non-atomic fallback: any failure returns false so the caller
     *  deletes the sibling temp and keeps the old ring untouched. */
    internal fun platformAtomicMove(temp: File, target: File): Boolean {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.LOLLIPOP) {
            return try {
                Os.rename(temp.absolutePath, target.absolutePath)
                true
            } catch (_: Throwable) {
                false
            }
        }
        return hostAtomicMoveViaReflection(temp, target)
    }

    private fun hostAtomicMoveViaReflection(temp: File, target: File): Boolean {
        return try {
            val files = Class.forName("java.nio.file.Files")
            val path = Class.forName("java.nio.file.Path")
            val copyOption = Class.forName("java.nio.file.CopyOption")
            val stdCopy = Class.forName("java.nio.file.StandardCopyOption")
            val opts = java.lang.reflect.Array.newInstance(copyOption, 2)
            val replace = stdCopy.getMethod("valueOf", String::class.java)
                .invoke(null, "REPLACE_EXISTING")
            val atomic = stdCopy.getMethod("valueOf", String::class.java)
                .invoke(null, "ATOMIC_MOVE")
            java.lang.reflect.Array.set(opts, 0, replace)
            java.lang.reflect.Array.set(opts, 1, atomic)
            val toPath = File::class.java.getMethod("toPath")
            val move = files.getMethod(
                "move", path, path, opts.javaClass,
            )
            move.invoke(null, toPath.invoke(temp), toPath.invoke(target), opts)
            true
        } catch (_: Throwable) {
            false
        }
    }

    fun replaceShownRoundAtV2(
        handle: RoundHandle,
        newInputs: List<SuggestionInput>,
        on: Int,
        eventUs: ULong,
    ): Boolean {
        if (!enabled || secureActive || newerSchema) return false
        if (on !in 1..8 || handle.on !in 1..8 || newInputs.size < on) return false
        if (handle.failed) return false
        val d = dir ?: return false
        if (!d.isDirectory) return false
        val roundOwner = findPendingRoundBySeq(handle.seqs[0].toULong())?.owner
            ?: pendingRounds.firstOrNull { it.sid == handle.sid }?.owner
            ?: handle.sid
        if (findPendingRound(roundOwner) == null &&
            pendingRounds.size >= MAX_PENDING_ROUNDS) {
            val oldest = pendingRounds.firstOrNull()
            if (oldest != null) {
                implicitBoundary(eventUs, oldest.owner)
                if (pendingRounds.isNotEmpty() && pendingRounds[0].owner == oldest.owner)
                    pendingRounds.removeAt(0)
            }
        }
        var ok = false
        withLock(true) {
            if (!installExistingKeyFromDisk(d)) return@withLock
            val kid = keyId ?: return@withLock
            val lease = vault.acquire() ?: return@withLock
            val k = lease.key
            try {
                val (lr, raf) = readHeaderAndRing(d, kid)
                if (lr == null || raf == null) return@withLock
                val temp = File(d, "$RING_FILE.tmp")
                var moved = false
                try {
                    val h = lr.header
                    val nold = handle.on
                    val oldrecs = Array(nold) { _ -> null as SuggestionRecord? }
                    for (i in 0 until nold) {
                        val seq = handle.seqs[i].toULong()
                        if (seq == 0uL || seq <= h.ingestSeq || seq > h.writeSeq)
                            return@withLock
                        val index = ((seq - 1u) % SLOT_COUNT.toULong()).toInt()
                        val off = 256L + index.toLong() * SLOT_BYTES
                        val slot = ByteArray(SLOT_BYTES)
                        readAt(raf, off, slot)
                        val (st, rec) = decodeSlot(slot, index, kid)
                        if (st != 1 || rec == null || rec.seq != seq ||
                            rec.oc != "pending" || rec.sd != null || rec.sid != handle.sid)
                            return@withLock
                        oldrecs[i] = rec
                    }
                    val t0 = oldrecs[0] ?: return@withLock
                    var oldMaxSeq = 0uL
                    for (i in 1 until nold) {
                        val r = oldrecs[i] ?: return@withLock
                        if (r.sid != t0.sid || r.th != t0.th || r.t != t0.t ||
                            r.ew != t0.ew || r.mv != t0.mv || r.mode != t0.mode ||
                            r.lay != t0.lay)
                            return@withLock
                    }
                    for (i in 0 until nold) {
                        val s = handle.seqs[i].toULong()
                        if (s > oldMaxSeq) oldMaxSeq = s
                    }
                    /* Pending round is the ring tail; shrinking writeSeq is
                     * safe only when no unrelated newer row follows it. */
                    if (oldMaxSeq != h.writeSeq) return@withLock
                    val newrecs = ArrayList<SuggestionRecord>(on)
                    for (i in 0 until on) {
                        val inp = newInputs[i]
                        val local = inp.copy(
                            seq = (i + 1).toULong(), s = t0.s, wt = t0.wt, t = t0.t,
                            dt = ULong.MAX_VALUE, sd = null, finalWord = null,
                            oc = "pending", shown = 1, rk = i, on = on,
                            lat = if (eventUs >= handle.suggestionUs)
                                eventUs - handle.suggestionUs else 0uL,
                            mc = "none",
                        )
                        val rec = buildRecord(k, local)
                        if (rec.th != t0.th || rec.ew != t0.ew ||
                            rec.sid != t0.sid || rec.mv != t0.mv ||
                            rec.mode != t0.mode || rec.lay != t0.lay)
                            return@withLock
                        newrecs.add(rec)
                    }
                    val reuse = minOf(nold, on)
                    val newseqs = ULongArray(on)
                    val lines = ArrayList<String>(on)
                    for (i in 0 until on) {
                        if (i < reuse) {
                            newseqs[i] = handle.seqs[i].toULong()
                            val rec = newrecs[i].copy(
                                seq = newseqs[i], ki = hex(kid))
                            lines.add(renderRecord(rec))
                        } else {
                            newseqs[i] = h.writeSeq + (i - reuse + 1).toULong()
                            val rec = newrecs[i].copy(
                                seq = newseqs[i], ki = hex(kid))
                            lines.add(renderRecord(rec))
                        }
                    }
                    val headerChanged = on != nold
                    // Stage the complete new ring image in a sibling temp file;
                    // the original stays untouched until one atomic rename.
                    val srcLen = raf.length()
                    val image = ByteArray(FILE_BYTES)
                    var copied = 0
                    raf.seek(0)
                    while (copied < srcLen && copied < FILE_BYTES) {
                        val n = raf.read(image, copied,
                            minOf(srcLen.toInt() - copied, FILE_BYTES - copied))
                        if (n <= 0) break
                        copied += n
                    }
                    for (i in 0 until reuse) {
                        val seq = newseqs[i]
                        val idx = ((seq - 1u) % SLOT_COUNT.toULong()).toInt()
                        val enc = encodeSlot(lines[i])
                        System.arraycopy(enc, 0, image,
                            256 + idx * SLOT_BYTES, SLOT_BYTES)
                    }
                    for (i in reuse until on) {
                        val seq = newseqs[i]
                        val idx = ((seq - 1u) % SLOT_COUNT.toULong()).toInt()
                        val off = 256 + idx * SLOT_BYTES
                        // Do not leave a superseded old pending row in range.
                        if (off + SLOT_BYTES <= image.size) {
                            for (j in 0 until SLOT_BYTES) image[off + j] = 0
                        }
                        val enc = encodeSlot(lines[i])
                        System.arraycopy(enc, 0, image,
                            off, SLOT_BYTES)
                    }
                    if (on < nold) {
                        for (i in on until nold) {
                            val seq = handle.seqs[i].toULong()
                            val idx = ((seq - 1u) % SLOT_COUNT.toULong()).toInt()
                            val off = 256 + idx * SLOT_BYTES
                            for (j in 0 until SLOT_BYTES) image[off + j] = 0
                        }
                    }
                    if (headerChanged) {
                        h.writeSeq = newseqs[on - 1]
                        h.generation++
                        if (h.generation == 0L) h.generation = 1L
                        val newPos = 1 - lr.primaryPos
                        val hb = encodeHeader(h)
                        System.arraycopy(hb, 0, image, newPos * HEADER_BYTES, HEADER_BYTES)
                        lr.primaryPos = newPos
                    }
                    RandomAccessFile(temp, "rw").use { traf ->
                        traf.setLength(FILE_BYTES.toLong())
                        traf.seek(0)
                        traf.write(image)
                        traf.fd.sync()
                    }
                    raf.close()
                    // Original file is now closed; only a successful atomic
                    // rename exposes the complete replacement.
                    if (!replaceRingTempMove(temp, File(d, RING_FILE))) {
                        temp.delete()
                        return@withLock
                    }
                    moved = true
                    for (i in 0 until nold) forgetPending(handle.seqs[i].toULong())
                    var pr = findPendingRound(roundOwner)
                    if (pr == null) {
                        pr = PendingRound(roundOwner, handle.sid)
                        pendingRounds.add(pr)
                    } else {
                        pr.sid = handle.sid
                        pr.entries.clear()
                    }
                    for (i in 0 until on) {
                        if (pr.entries.size < 8)
                            pr.entries.add(PendingSuggestion(newseqs[i], handle.suggestionUs))
                        handle.seqs[i] = newseqs[i].toLong()
                    }
                    for (i in on until 8) handle.seqs[i] = 0L
                    handle.on = on
                    ok = true
                } catch (_: Exception) {
                    ok = false
                } finally {
                    if (!moved) temp.delete()
                    try { raf.close() } catch (_: Exception) {}
                }
            } catch (_: Exception) {
                ok = false
            } finally { vault.release(lease) }
        }
        return ok
    }
    /* Implicit new-round boundary: selected-uncommitted becomes unknown with
     * sd preserved (never kept); unselected becomes unknown. dt is derived
     * from the new suggestion's explicit suggestionUs for each pending member. */
    private fun implicitBoundary(eventUs: ULong, owner: ULong = 0uL): Int {
        if (!enabled || secureActive || newerSchema) return 0
        val target = findPendingRound(owner) ?: return 0
        val copy = target.entries.toList()
        var rc = 0
        for (p in copy) {
            val dt = if (eventUs >= p.suggestionUs) (eventUs - p.suggestionUs) / 1000uL else 0uL
            val sd = if (p.selected) p.sd else null
            val r = settle(p.seq, "unknown", dt, sd, null)
            if (r < 0) rc = r
        }
        return rc
    }

    private fun readHeaderAndRing(d: File, kid: ByteArray): Pair<LoadedRing?, RandomAccessFile?> {
        val raf = openRingFile(d) ?: return Pair(null, null)
        val loaded = loadRing(raf, kid)
        if (loaded.first != 0 || loaded.second == null) { raf.close(); return Pair(null, null) }
        return Pair(loaded.second, raf)
    }

    private fun forgetPending(seq: ULong) {
        val it = pendingRounds.iterator()
        while (it.hasNext()) {
            val r = it.next()
            val ei = r.entries.iterator()
            while (ei.hasNext()) if (ei.next().seq == seq) ei.remove()
            if (r.entries.isEmpty()) it.remove()
        }
    }

    fun select(seq: ULong, sdMs: ULong): Int = select(seq, sdMs, curUs())

    fun select(seq: ULong, sdMs: ULong?, eventUs: ULong): Int {
        if (!enabled || secureActive || newerSchema) return 0
        val d = dir ?: return -1
        if (!d.isDirectory) return 1
        var rc = 1
        val others = ArrayList<Pair<ULong, ULong>>()
        withLock(true) {
            try {
                if (!installExistingKeyFromDisk(d)) return@withLock
                val kid = keyId ?: return@withLock
                val (lr, raf) = readHeaderAndRing(d, kid)
                if (lr == null || raf == null) return@withLock
                try {
                    val h = lr.header
                    if (seq < 1uL || seq <= h.ingestSeq || seq > h.writeSeq) {
                        rc = 1; return@withLock
                    }
                    val index = ((seq - 1u) % SLOT_COUNT.toULong()).toInt()
                    val off = 256L + index.toLong() * SLOT_BYTES
                    val slot = ByteArray(SLOT_BYTES)
                    readAt(raf, off, slot)
                    val (st, rec) = decodeSlot(slot, index, kid)
                    if (st != 1 || rec == null || rec.seq != seq || rec.oc != "pending" || rec.shown != 1) {
                        rc = 1; return@withLock
                    }
                    val curSession = lastSessionId ?: sessionStarted()
                    if (isStalePending(rec, curSession, maxOf(h.lastWallMs, wallMs()))) {
                        rc = 1; return@withLock
                    }
                    val targetRound = findPendingRoundBySeq(seq)
                    val pend = targetRound?.entries?.firstOrNull { it.seq == seq }
                    val suggestionUs = pend?.suggestionUs ?: (rec.t * 1000uL)
                    val effSd = sdMs ?: if (eventUs >= suggestionUs)
                        (eventUs - suggestionUs) / 1000uL else 0uL
                    val updated = rec.copy(sd = effSd)
                    writeAt(raf, off, encodeSlot(renderRecord(updated)))
                    raf.fd.sync()
                    if (targetRound != null) {
                        for (p in targetRound.entries) {
                            if (p.seq == seq) { p.selected = true; p.sd = effSd }
                            else {
                                val dt = if (eventUs >= p.suggestionUs)
                                    (eventUs - p.suggestionUs) / 1000uL else 0uL
                                others.add(Pair(p.seq, dt))
                            }
                        }
                    }
                    rc = 0
                } finally { raf.close() }
            } catch (e: Exception) { rc = -1 }
        }
        if (rc == 0) {
            /* Design §1.2: every other shown member becomes not-chosen at
             * selection (dt = event->selection). */
            for ((other, dt) in others)
                settle(other, "not-chosen", dt, null, null)
        }
        return rc
    }

    fun settle(
        seq: ULong, outcome: String, dtMs: ULong, sdMs: ULong?, finalWord: String?,
        mc: String? = null,
    ): Int {
        if (!enabled || secureActive || newerSchema) return 0
        val d = dir ?: return -1
        if (!d.isDirectory) return 1
        var rc = 1
        withLock(true) {
            try {
                if (!installExistingKeyFromDisk(d)) return@withLock
                val kid = keyId ?: return@withLock
                val lease = vault.acquire() ?: return@withLock
                val k = lease.key
                try {
                val (lr, raf) = readHeaderAndRing(d, kid)
                if (lr == null || raf == null) return@withLock
                try {
                    val h = lr.header
                    if (seq < 1uL || seq <= h.ingestSeq || seq > h.writeSeq) {
                        rc = 1; return@withLock
                    }
                    val index = ((seq - 1u) % SLOT_COUNT.toULong()).toInt()
                    val off = 256L + index.toLong() * SLOT_BYTES
                    val slot = ByteArray(SLOT_BYTES)
                    readAt(raf, off, slot)
                    val (st, rec) = decodeSlot(slot, index, kid)
                    if (st != 1 || rec == null || rec.seq != seq || rec.oc != "pending") {
                        rc = 1; return@withLock
                    }
                    val curSession = lastSessionId ?: sessionStarted()
                    if (isStalePending(rec, curSession, maxOf(h.lastWallMs, wallMs()))) {
                        rc = 1; return@withLock
                    }
                    val selected = rec.sd != null
                    val allowed = if (selected) setOf(
                        "kept", "backspace-undone", "mode-switched", "unknown"
                    ) else setOf(
                        "dismissed", "retyped", "not-chosen", "mode-switched", "unknown"
                    )
                    if (outcome !in allowed) { rc = -1; return@withLock }
                    var updated = rec.copy(
                        oc = outcome, dt = dtMs, sd = null, fh = null,
                    )
                    if (rec.v == 2) {
                        val newMc = when (outcome) {
                            "kept" -> if (rec.cl != rec.mode) rec.cl else "none"
                            "backspace-undone", "dismissed", "retyped",
                            "not-chosen", "not-shown" -> "none"
                            "mode-switched" -> when (mc) {
                                "hangul", "latin" -> mc
                                else -> "unknown"
                            }
                            "unknown" -> when (mc) {
                                "hangul", "latin", "unknown" -> mc
                                else -> "none"
                            }
                            else -> "none"
                        }
                        updated = updated.copy(mc = newMc)
                    }
                    when (outcome) {
                        "kept" -> updated = updated.copy(sd = sdMs ?: rec.sd)
                        "backspace-undone" -> updated = updated.copy(
                            sd = sdMs ?: rec.sd,
                            fh = finalWord?.let { hashWordNf(k, it) },
                        )
                        "retyped" -> {
                            if (finalWord == null) { rc = -1; return@withLock }
                            /* Same-word check is prefix-domain (th), never the
                             * word-domain fh compared against th (§467.2). */
                            if (ctEqualText(hashPrefixNf(k, finalWord), rec.th)) {
                                rc = -1; return@withLock
                            }
                            updated = updated.copy(fh = hashWordNf(k, finalWord))
                        }
                        "mode-switched", "unknown" -> if (selected)
                            updated = updated.copy(sd = sdMs ?: rec.sd)
                    }
                    if (validateRecord(updated) != null) { rc = -1; return@withLock }
                    writeAt(raf, off, encodeSlot(renderRecord(updated)))
                    raf.fd.sync()
                    forgetPending(seq)
                    rc = 0
                } finally { raf.close() }
                } finally { vault.release(lease) }
            } catch (e: Exception) { rc = -1 }
        }
        return rc
    }

    private fun readSlotRecord(seq: ULong): SuggestionRecord? {
        val d = dir ?: return null
        if (!d.isDirectory) return null
        if (!installExistingKeyFromDisk(d)) return null
        val kid = keyId ?: return null
        val raf = openRingFile(d) ?: return null
        try {
            val loaded = loadRing(raf, kid)
            if (loaded.first != 0 || loaded.second == null) return null
            val index = ((seq - 1u) % SLOT_COUNT.toULong()).toInt()
            val slot = ByteArray(SLOT_BYTES)
            readAt(raf, 256L + index.toLong() * SLOT_BYTES, slot)
            val (st, rec) = decodeSlot(slot, index, kid)
            return if (st == 1) rec else null
        } catch (e: Exception) { return null } finally { raf.close() }
    }

    /** Explicit word-boundary helper: selected-uncommitted is kept (sd
     * preserved), unselected is dismissed when the observed final word's
     * prefix hash equals th, else retyped with word-domain fh; NULL yields
     * unknown. Wrapper captures one now; timestamped variant reads no clock. */
    fun roundBoundary(finalWord: String?): Int = roundBoundary(finalWord, curUs())

    /** Owner/round-scoped boundary (FE25 2027-01-01 amendment): [sid] selects
     *  one round token; null keeps the legacy owner-0 wrapper used by direct
     *  writer callers. Other owners' pending rounds are never touched. */
    fun roundBoundary(finalWord: String?, eventUs: ULong, sid: ULong? = null): Int {
        if (!enabled || secureActive || newerSchema) return 0
        val target = if (sid != null) (findPendingRoundBySid(sid) ?: return 0)
                     else (findPendingRound(0uL) ?: return 0)
        if (target.entries.isEmpty()) return 0
        val d = dir
        val haveKey = d != null && installExistingKeyFromDisk(d)
        val lease = if (haveKey) vault.acquire() else null
        val k = lease?.key
        val copy = target.entries.toList()
        var rc = 0
        try {
        for (p in copy) {
            val dt = if (eventUs >= p.suggestionUs)
                (eventUs - p.suggestionUs) / 1000uL else 0uL
            var oc = "unknown"
            var sd: ULong? = null
            var fw: String? = null
            if (p.selected) {
                oc = "kept"; sd = p.sd
            } else if (finalWord != null && k != null) {
                val rec = readSlotRecord(p.seq)
                val same = rec != null &&
                    ctEqualText(hashPrefixNf(k, finalWord), rec.th)
                oc = if (same) "dismissed" else "retyped"
                if (!same) fw = finalWord
            }
            val r = settle(p.seq, oc, dt, sd, fw)
            if (r < 0) rc = r
        }
        if (target.entries.isEmpty()) pendingRounds.remove(target)
        return rc
        } finally { vault.release(lease) }
    }

    /** finishInput settles the most recently opened owner round only (the
     *  active editor's round); older parked rounds are never cross-settled. */
    fun finishInput(eventUs: ULong): Int {
        val active = pendingRounds.lastOrNull() ?: return 0
        return roundBoundary(null, eventUs, active.sid)
    }

    fun setSecureField(value: Boolean) = setSecureField(value, curUs())

    fun setSecureField(value: Boolean, eventUs: ULong) {
        if (value && enabled) {
            val copy = allPendingEntries()
            for (p in copy) {
                val dt = if (eventUs >= p.suggestionUs)
                    (eventUs - p.suggestionUs) / 1000uL else 0uL
                val sd = if (p.selected) p.sd else null
                settle(p.seq, "unknown", dt, sd, null)
            }
            clearAllPending()
            /* Trigger (6): secure entry ingests earlier settled rounds. */
            ingestSink?.let { ingest(it) }
        }
        secureActive = value
    }

    fun setEnabled(value: Boolean, eventUs: ULong) {
        if (value) { enabled = true; return }
        if (!enabled) return
        val copy = allPendingEntries()
        for (p in copy) {
            val dt = if (eventUs >= p.suggestionUs)
                (eventUs - p.suggestionUs) / 1000uL else 0uL
            val sd = if (p.selected) p.sd else null
            settle(p.seq, "unknown", dt, sd, null)
        }
        clearAllPending()
        /* Disable: one ingest/flush while still bound and non-secure, then
         * retire the key (keep files); the wiring frees the native handle. */
        val wasSecure = secureActive
        if (!wasSecure) ingestSink?.let { ingest(it) }
        enabled = false
        vault.retire()
        keyId?.let { zeroize(it) }
        keyId = null
        writerEpoch++
        if (writerEpoch == 0uL) writerEpoch = 1uL
    }

    /** Live-key/dirty-state flush without a ring walk (FE25-INGEST-SINK). */
    fun flushState(): Int {
        if (!enabled || secureActive || newerSchema) return 0
        val d = dir ?: return 0
        if (!d.isDirectory) return 0
        if (!installExistingKeyFromDisk(d)) return 0
        val sink = ingestSink ?: return 0
        return sink.flush()
    }

    fun ingest(): Int = ingestTransactional(ingestSink)

    fun ingest(legacy: ((List<SuggestionRecord>) -> Boolean)?): Int =
        ingestTransactional(legacy?.let { cb ->
            object : SuggestionIngestSink {
                override fun begin(): Int = SuggestionIngestResult.OK
                override fun round(records: List<SuggestionRecord>): Int =
                    if (cb(records)) SuggestionIngestResult.OK
                    else SuggestionIngestResult.RETRY
                override fun finish(): Int = SuggestionIngestResult.OK
                override fun flush(): Int = SuggestionIngestResult.OK
            }
        })

    fun ingest(sink: SuggestionIngestSink?): Int = ingestTransactional(sink)

    private fun ingestTransactional(sink: SuggestionIngestSink?): Int {
        if (!enabled || secureActive || newerSchema) return 0
        if (sink == null) return 0
        val d = dir ?: return 0
        if (!d.isDirectory) return 0
        if (!installExistingKeyFromDisk(d)) return 0
        val kid0 = keyId ?: return 0
        var rc = 0
        var disableNewer = false
        withLock(true) {
            try {
                val raf = openRingFile(d) ?: return@withLock
                try {
                    val loaded = loadRing(raf, kid0)
                    if (loaded.first == 1) {
                        newerSchema = true
                        rc = SuggestionIngestResult.DISABLED_NEWER
                        return@withLock
                    }
                    if (loaded.first == -3) { rc = 0; return@withLock }
                    if (loaded.first != 0 || loaded.second == null) {
                        rc = SuggestionIngestResult.RETRY
                        return@withLock
                    }
                    val lr = loaded.second!!
                    val h = lr.header
                    val effectiveNow = maxOf(h.lastWallMs, wallMs())
                    val curSession = lastSessionId ?: sessionStarted()
                    var changed = effectiveNow != h.lastWallMs
                    h.lastWallMs = effectiveNow
                    var cursor = h.ingestSeq + 1uL
                    var lastProcessed = h.ingestSeq
                    val zeroSeqs = ArrayList<ULong>()
                    var accepted = 0
                    var begun = false
                    fun beginOnce(): Int {
                        if (begun) return 0
                        val br = sink.begin()
                        if (br == 0) begun = true
                        return br
                    }
                    while (cursor <= h.writeSeq) {
                        val idx = ((cursor - 1u) % SLOT_COUNT.toULong()).toInt()
                        val slot = ByteArray(SLOT_BYTES)
                        readAt(raf, 256L + idx.toLong() * SLOT_BYTES, slot)
                        val (st, first) = decodeSlot(slot, idx, kid0)
                        if (st != 1 || first == null) {
                            h.droppedCorrupt++
                            zeroSeqs.add(cursor)
                            lastProcessed = cursor; cursor += 1uL; changed = true
                            continue
                        }
                        if (first.oc == "not-shown") {
                            if (first.shown == 0 && first.rk == 0 && first.on == 1) {
                                val age = if (effectiveNow >= first.wt)
                                    effectiveNow - first.wt else 0uL
                                if (age > MAX_AGE_MS) h.droppedExpired++
                                zeroSeqs.add(cursor)
                                lastProcessed = cursor; cursor += 1uL; changed = true
                                continue
                            }
                            h.droppedCorrupt++
                            zeroSeqs.add(cursor)
                            lastProcessed = cursor; cursor += 1uL; changed = true
                            continue
                        }
                        if (first.rk != 0) {
                            /* Remaining members of a round whose head was
                             * overwritten: count corrupt per remaining record. */
                            h.droppedCorrupt++
                            zeroSeqs.add(cursor)
                            var end = cursor
                            var s2 = cursor + 1uL
                            while (s2 <= h.writeSeq) {
                                val i2 = ((s2 - 1u) % SLOT_COUNT.toULong()).toInt()
                                val sl2 = ByteArray(SLOT_BYTES)
                                readAt(raf, 256L + i2.toLong() * SLOT_BYTES, sl2)
                                val (st2, m2) = decodeSlot(sl2, i2, kid0)
                                if (st2 != 1 || m2 == null || m2.sid != first.sid) break
                                h.droppedCorrupt++
                                zeroSeqs.add(s2)
                                end = s2
                                if (m2.rk + 1 >= m2.on) break
                                s2 += 1uL
                            }
                            lastProcessed = end; cursor = end + 1uL; changed = true
                            continue
                        }
                        val members = ArrayList<SuggestionRecord>()
                        val seqs = ArrayList<ULong>()
                        val wanted = first.on
                        var scan = cursor
                        while (scan <= h.writeSeq && members.size < wanted) {
                            val i2 = ((scan - 1u) % SLOT_COUNT.toULong()).toInt()
                            val sl2 = ByteArray(SLOT_BYTES)
                            readAt(raf, 256L + i2.toLong() * SLOT_BYTES, sl2)
                            val (st2, m) = decodeSlot(sl2, i2, kid0)
                            if (st2 != 1 || m == null || m.sid != first.sid) break
                            if (m.on != wanted) break
                            if (members.isNotEmpty() && m.rk != members.size) break
                            if (m.shown == 0 || m.oc == "not-shown") break
                            members.add(m); seqs.add(scan); scan += 1uL
                        }
                        val anyExpired = members.any {
                            val age = if (effectiveNow >= it.wt) effectiveNow - it.wt else 0uL
                            age > MAX_AGE_MS
                        }
                        if (members.size != wanted) {
                            /* Partial round: never waits for pending. */
                            for (i in members.indices) {
                                val age = if (effectiveNow >= members[i].wt)
                                    effectiveNow - members[i].wt else 0uL
                                if (age > MAX_AGE_MS) h.droppedExpired++
                                else h.droppedCorrupt++
                                zeroSeqs.add(seqs[i])
                            }
                            if (seqs.isNotEmpty()) {
                                lastProcessed = seqs.last()
                                cursor = lastProcessed + 1uL
                                changed = true
                            } else {
                                lastProcessed = cursor; cursor += 1uL; changed = true
                            }
                            continue
                        }
                        if (anyExpired) {
                            /* Expiry before pending: drop the whole round. */
                            zeroSeqs.addAll(seqs)
                            h.droppedExpired += wanted
                            lastProcessed = seqs.last()
                            cursor = lastProcessed + 1uL
                            changed = true
                            continue
                        }
                        val pendingIdx = members.indices.filter { members[it].oc == "pending" }
                        if (pendingIdx.isNotEmpty()) {
                            if (pendingIdx.any {
                                    !isStalePending(members[it], curSession, effectiveNow)
                                }) break
                            val carrier = members.firstOrNull { it.sd != null }
                            for (i in pendingIdx) {
                                val m = members[i]
                                val outcome: String
                                val dt: ULong
                                if (carrier != null && m.sd == null) {
                                    outcome = "not-chosen"
                                    dt = carrier.sd ?: 0uL
                                } else {
                                    outcome = "unknown"
                                    dt = ULong.MAX_VALUE
                                }
                                val base = m.copy(oc = outcome, dt = dt, sd = m.sd, fh = null)
                                val upd = if (m.v == 2) base.copy(mc = "none") else base
                                if (validateRecord(upd) != null) {
                                    rc = SuggestionIngestResult.RETRY
                                    return@withLock
                                }
                                val mi = ((seqs[i] - 1uL) % SLOT_COUNT.toULong()).toInt()
                                writeAt(raf, 256L + mi.toLong() * SLOT_BYTES,
                                    encodeSlot(renderRecord(upd)))
                                members[i] = upd
                            }
                        }
                        SuggestionModel.baseModelVersion(members.first().mv)?.let {
                            lastBaseModel = it
                        }
                        val br = beginOnce()
                        if (br == SuggestionIngestResult.DISABLED_NEWER) {
                            disableNewer = true; rc = br; return@withLock
                        }
                        if (br != 0) { rc = br; return@withLock }
                        val rr = sink.round(members)
                        if (rr == SuggestionIngestResult.OK) {
                            accepted++
                            zeroSeqs.addAll(seqs)
                            lastProcessed = seqs.last()
                            cursor = lastProcessed + 1uL
                            changed = true
                            continue
                        }
                        if (rr == SuggestionIngestResult.DROP) {
                            h.droppedCorrupt += wanted
                            zeroSeqs.addAll(seqs)
                            lastProcessed = seqs.last()
                            cursor = lastProcessed + 1uL
                            changed = true
                            continue
                        }
                        if (rr == SuggestionIngestResult.DISABLED_NEWER) {
                            disableNewer = true; rc = rr; return@withLock
                        }
                        rc = rr; return@withLock
                    }
                    if (accepted > 0) {
                        val fr = sink.finish()
                        if (fr == SuggestionIngestResult.DISABLED_NEWER) {
                            disableNewer = true; rc = fr; return@withLock
                        }
                        if (fr != 0) { rc = fr; return@withLock }
                    } else {
                        val fr = sink.flush()
                        if (fr == SuggestionIngestResult.DISABLED_NEWER) {
                            disableNewer = true; rc = fr; return@withLock
                        }
                        if (fr != 0) { rc = fr; return@withLock }
                    }
                    if (lastProcessed > h.ingestSeq) { h.ingestSeq = lastProcessed; changed = true }
                    if (changed) {
                        val newPos = if (lr.primaryPos < 0) 0 else 1 - lr.primaryPos
                        h.generation++
                        if (h.generation == 0L) h.generation = 1
                        /* Header advance + fsync is the ring commit point;
                         * clear slots only after it is durable. */
                        writeHeader(raf, h, newPos)
                        raf.fd.sync()
                        lr.primaryPos = newPos
                        for (s in zeroSeqs) {
                            val ix = ((s - 1u) % SLOT_COUNT.toULong()).toInt()
                            writeAt(raf, 256L + ix.toLong() * SLOT_BYTES, ByteArray(SLOT_BYTES))
                        }
                        try { raf.fd.sync() } catch (_: Exception) {}
                    }
                    rc = 0
                } finally { raf.close() }
            } catch (e: Exception) { rc = SuggestionIngestResult.RETRY }
        }
        if (disableNewer) newerSchema = true
        return rc
    }

    fun reset(): Boolean = reset(curUs())

    @Suppress("UNUSED_PARAMETER")
    fun reset(eventUs: ULong): Boolean {
        writerEpoch++
        if (writerEpoch == 0uL) writerEpoch = 1uL
        val d = dir
        if (d == null) return false
        if (!d.exists()) {
            vault.retire()
            keyId?.let { zeroize(it) }
            keyId = null
            clearAllPending(); newerSchema = false
            return true
        }
        var ok = false
        val locked = withLock(true) {
            /* Delete the key file first, then ring and both snapshots. */
            d.listFiles()?.forEach { f ->
                val n = f.name
                if (n == KEY_FILE || n.startsWith("$KEY_FILE.tmp")) f.delete()
            }
            d.listFiles()?.forEach { f ->
                val n = f.name
                if (n == RING_FILE || n == "$RING_FILE.tmp" ||
                    n == STATE_A || n == STATE_B) f.delete()
            }
            ok = true
        }
        vault.retire()
        keyId?.let { zeroize(it) }
        keyId = null
        clearAllPending(); newerSchema = false
        return locked && ok
    }

}
