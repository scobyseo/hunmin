/*
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * SuggestionMapping — the Android on-screen FE25 field mapping (#463 §5.2,
 * updated for the merged #467 schema: insertion cause, exact end-position
 * omission/doubling, guard mapping). Mechanical mapping of engine strings and
 * values only; it ranks nothing and drops no schema-invalid record silently
 * (every skip records a diagnostic).
 */
package org.hunmin.ime

internal object SuggestionMapping {
    private val STRING_RE = Regex("^[A-Za-z0-9._:/%+-]+$")
    private const val UINT32_MAX = 4294967295UL
    private const val INT32_MIN = Int.MIN_VALUE
    private const val INT32_MAX = Int.MAX_VALUE

    data class Outcome(val inputs: List<SuggestionInput>, val diagnostics: List<String>)

    private fun validModelVersion(s: String): Boolean =
        s.isNotEmpty() && s.length <= 48 && STRING_RE.matches(s)

    private fun finiteOrBit(v: Double, bit: Int, fm: Int): Pair<Int, Boolean> =
        if (v.isFinite()) Pair(fm or bit, true) else Pair(fm and bit.inv(), false)

    private fun scaledInt32(v: Double, scale: Double): Int {
        if (!v.isFinite()) return 0
        val x = v * scale
        if (!x.isFinite()) return if (x > 0.0) INT32_MAX else INT32_MIN
        if (x >= 2_147_483_646.5) return INT32_MAX
        if (x <= -2_147_483_647.5) return INT32_MIN
        // round half away from zero, matching FE25 sc and CandidateConfidence
        val r = if (x >= 0.0) Math.floor(x + 0.5) else Math.ceil(x - 0.5)
        return r.toInt()
    }

    private fun scaledUInt32(v: Double, scale: Double): UInt {
        val x = v * scale
        if (!x.isFinite()) return if (x > 0.0) UInt.MAX_VALUE else 0u
        if (x <= 0.0) return 0u
        if (x >= 4_294_967_294.5) return UInt.MAX_VALUE
        // round half away from zero (non-negative here), matching C round_u32_sat
        return Math.floor(x + 0.5).toLong().toUInt()
    }

    private fun mapCause(engine: String): String = when (engine) {
        "substitution" -> "onscreen-neighbour"
        "transposition" -> "transposition-rollover"
        "rare_key_recall" -> "rare-key-recall"
        "omission" -> "omission"
        "doubling" -> "doubling"
        "insertion" -> "insertion"
        else -> "unknown"
    }

    private fun derivedEp(ei: Int, ew: Int): String = when {
        ei == 0 -> "start"
        ei > 0 && (ew == 0 || ei >= ew - 1) -> "late"
        else -> "middle"
    }

    private data class TypoFields(
        val cause: String, val eu: String, val ei: Int, val ep: String,
        val ew: Int, val ed: Int,
    )

    /** Schema-valid typo fields, or the canonical unknown fallback. Uses the
     *  merged #467 exact end position (ei == ew) for omission/doubling. */
    private fun typoFields(mappedCause: String, firstError: Int, typedKeys: Int): TypoFields {
        val ew = typedKeys.coerceIn(0, 255)
        val known = mappedCause in setOf(
            "onscreen-neighbour", "transposition-rollover", "rare-key-recall",
            "omission", "doubling", "insertion",
        )
        val cause = if (known) mappedCause else "unknown"
        val endOk = cause == "omission" || cause == "doubling"
        if (ew > 0 && firstError in 0..254) {
            val ei = when {
                endOk && firstError == ew && ew <= 254 -> firstError
                firstError < ew -> firstError
                endOk -> minOf(firstError, ew - 1)
                else -> -1
            }
            if (ei >= 0) {
                return TypoFields(
                    cause = cause, eu = "key", ei = ei,
                    ep = derivedEp(ei, ew), ew = ew, ed = 1,
                )
            }
        }
        // Invalid/unobserved fields: canonical unknown fallback (schema-valid
        // for both known and unknown causes; known causes require eu != none so
        // the cause degrades to unknown).
        return TypoFields(
            cause = "unknown", eu = "none", ei = 255, ep = "none", ew = 0, ed = 255,
        )
    }

    fun mapRound(round: CandidateOfferRound): Outcome {
        val diagnostics = ArrayList<String>()
        if (!validModelVersion(round.modelVersion)) {
            diagnostics.add("skip round: invalid model_version")
            return Outcome(emptyList(), diagnostics)
        }
        if (round.entries.isEmpty()) return Outcome(emptyList(), diagnostics)
        val on = round.shownCount.coerceIn(1, 8)
        val orderedEntries = round.entries.sortedBy { it.rank }
        val pcts = if (round.entries.size == on)
            CandidateConfidence.relativePct(orderedEntries.map { it.score })
        else null
        val inputs = ArrayList<SuggestionInput>()
        for (e in round.entries) {
            // #463 validation: one bad entry skips the WHOLE round rather than
            // leaving a partial written list whose ranks the queue renumbers
            // inconsistently with the shown chip/handle (partial-skip finding).
            if (e.rank !in 0..7 || e.rank >= on) {
                diagnostics.add("skip round: entry rank out of range")
                return Outcome(emptyList(), diagnostics)
            }
            if (!e.score.isFinite()) {
                diagnostics.add("skip round: non-finite score")
                return Outcome(emptyList(), diagnostics)
            }
            val candidateLanguage = e.language
            if (candidateLanguage !in setOf("hangul", "latin")) {
                diagnostics.add("skip round: invalid candidate language")
                return Outcome(emptyList(), diagnostics)
            }
            val candidateKind = e.sourceKind
            if (candidateKind !in setOf(
                    "lexicon", "dictionary", "command", "compound",
                    "ending", "user", "mixed", "other")) {
                diagnostics.add("skip round: invalid candidate source kind")
                return Outcome(emptyList(), diagnostics)
            }
            if (candidateKind == "mixed" && candidateLanguage != "latin") {
                diagnostics.add("skip round: mixed candidate requires latin language")
                return Outcome(emptyList(), diagnostics)
            }
            if (candidateKind == "mixed" && round.mode != "latin") {
                diagnostics.add("skip round: mixed candidate requires latin mode round")
                return Outcome(emptyList(), diagnostics)
            }
            val kind = e.kind
            if (candidateKind == "mixed" && kind != "completion") {
                diagnostics.add("skip round: mixed candidate requires completion kind")
                return Outcome(emptyList(), diagnostics)
            }
            val ok: String
            var cause = "none"
            var eu = "none"
            var ei = 255
            var ep = "none"
            var ew = 0
            var ed = 0
            when (kind) {
                "completion" -> ok = "completion"
                "correction" -> {
                    ok = "typo"
                    val mapped = mapCause(e.cause)
                    val tf = typoFields(mapped, e.firstError, e.typedKeyCount)
                    cause = tf.cause
                    eu = tf.eu
                    ei = tf.ei
                    ep = tf.ep
                    ew = tf.ew
                    ed = tf.ed
                }
                else -> {
                    diagnostics.add("skip round: unknown kind '$kind'")
                    return Outcome(emptyList(), diagnostics)
                }
            }
            var fm = 0
            var fq = 0
            val freqBit = finiteOrBit(e.frequency, 0x0001, fm)
            fm = freqBit.first
            if (freqBit.second) fq = scaledInt32(e.frequency, 1_000_000.0)
            var cx = 0
            // Context (fm 0x0004) is M1 Korean lexicon/ending context only;
            // dictionary/command/compound/user/Latin sources carry no Korean
            // word id and record the canonical zero with the bit clear.
            val koreanSource = candidateKind == "lexicon" || candidateKind == "ending"
            val ctxBit = if (koreanSource) finiteOrBit(e.context, 0x0004, fm)
                         else Pair(fm and 0x0004.inv(), false)
            fm = ctxBit.first
            if (ctxBit.second) cx = scaledInt32(e.context, 1_000_000.0)
            var ec = 0u
            val ecBit = finiteOrBit(e.editCost, 0x0008, fm)
            fm = ecBit.first
            if (ecBit.second) ec = scaledUInt32(e.editCost, 1_000.0)
            val sc = scaledInt32(e.score, 1_000_000.0)
            inputs.add(
                SuggestionInput(
                    s = null,
                    wt = 0u,
                    t = 0u,
                    dt = null,
                    sd = null,
                    lat = round.latUs,
                    mv = round.modelVersion,
                    sf = round.surface,
                    fe = round.fe,
                    lay = round.layout,
                    llay = round.latinLayout,
                    mode = round.mode,
                    ok = ok,
                    cause = cause,
                    eu = eu,
                    ei = ei,
                    ep = ep,
                    ew = ew,
                    ed = ed,
                    gm = SuggestionRecordWriter.mapGuardBits(e.guard, e.listGuard),
                    fm = fm,
                    fq = fq,
                    mr = UINT32_MAX.toUInt(),
                    cx = cx,
                    ec = ec,
                    kf = 0,
                    kr = UINT32_MAX.toUInt(),
                    keyLayout = null,
                    keyCode = 0,
                    sc = sc,
                    rk = e.rank,
                    on = on,
                    sid = round.sid,
                    shown = 1,
                    oc = null,
                    suggestedWord = e.text,
                    typedWord = round.typedWord,
                    prevWord = round.prevWord,
                    finalWord = null,
                    v = 2,
                    cl = candidateLanguage,
                    co = if (candidateLanguage != round.mode) 1 else 0,
                    ck = candidateKind,
                    cf = e.confidencePct ?: pcts?.getOrNull(e.rank) ?: 0,
                    cv = CandidateConfidence.FORMULA,
                    mc = "none",
                ),
            )
        }
        return Outcome(inputs, diagnostics)
    }
}
