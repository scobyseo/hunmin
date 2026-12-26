/*
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * CandidateSurface — the Android on-screen candidate presentation (#463,
 * FE24/FE25/KP27). Pure Kotlin over values the engine returns: no ranking,
 * scoring, thresholding, cause classification, neighbour or shown-filter logic
 * here (ReqMode3/FE2). The engine's candidate_shown_count/index and
 * candidate_confidence are the single shown-list/confidence source (#482 §4.4/
 * §5.2); every entry keeps its ENGINE INDEX so a tap maps through
 * candidate_choose even when the exact entry is hidden.
 */
package org.hunmin.ime

/** One engine candidate list entry, snapshot for presentation/FE25 mapping. */
data class CandidateEntry(
    val engineIndex: Int,
    val text: String,
    val kind: String,
    val cause: String,
    val firstError: Int,
    val guard: Int,
    val score: Double,
    val margin: Double,
    val frequency: Double,
    val recent: Double,
    val context: Double,
    val editCost: Double,
    val distance0: Double,
    /* Candidate axes (#482 FE24), read from the engine shown list. */
    val language: String = "hangul",
    val sourceKind: String = "lexicon",
    val opposite: Int = 0,
)

/** One chip the strip draws: [rank] is the engine's shown rank, [engineIndex]
 *  the engine list index (`candidate:<engineIndex>` view id). [confidencePct]
 *  is the engine's provisional relative-shown-softmax-v2 percentage (0..100),
 *  including 100 for a single shown candidate. */
data class ShownCandidate(
    val rank: Int,
    val engineIndex: Int,
    val text: String,
    val kind: String,
    val confidencePct: Int? = null,
    /** Engine display epoch captured with this displayed row (#339). */
    val listGeneration: ULong = 0uL,
)

/**
 * Provisional relative shown-candidate confidence (relative-shown-softmax-v2,
 * FE25 `cv`; not a calibrated probability, not a ruling). A single shown
 * candidate is 100; zero shown is unavailable. Mirrors
 * frontends/common/candidate/candidate_confidence.h and tools/suggestion-record.py:
 *   sc_i  = round_half_away_from_zero(score_i * 1e6) saturated int32
 *   p_i   = exp((sc_i - max sc)/1e6) / sum_j exp((sc_j - max sc)/1e6)
 *   pct_i = round_half_away_from_zero(p_i * 100) clamped 0..100
 * Percentages are relative among the shown candidates only and may not sum
 * to exactly 100.
 */
object CandidateConfidence {
    const val FORMULA = "relative-shown-softmax-v2"
    private const val INT32_MIN = Int.MIN_VALUE
    private const val INT32_MAX = Int.MAX_VALUE

    /** Same scalar as FE25 `sc`; non-finite input maps to 0. */
    fun scoreToSc(score: Double): Int {
        if (!score.isFinite()) return 0
        val x = score * 1_000_000.0
        if (x >= 2_147_483_646.5) return INT32_MAX
        if (x <= -2_147_483_647.5) return INT32_MIN
        val r = if (x >= 0.0) Math.floor(x + 0.5) else Math.ceil(x - 0.5)
        return r.toInt()
    }

    /** Stable softmax percentages over already-quantised `sc` values; a single
     *  shown candidate is 100, null for zero or more than eight shown. */
    fun relativePctFromSc(scoresSc: List<Int>): List<Int>? {
        if (scoresSc.isEmpty() || scoresSc.size > 8) return null
        if (scoresSc.size == 1) return listOf(100)
        val mx = scoresSc.max()
        val exps = scoresSc.map { sc ->
            val d = (sc.toLong() - mx.toLong()).toDouble()
            Math.exp(d / 1_000_000.0)
        }
        val sum = exps.sum()
        if (!sum.isFinite() || sum <= 0.0) return null
        return exps.map { e ->
            val p = e / sum
            Math.floor(p * 100.0 + 0.5).toInt().coerceIn(0, 100)
        }
    }

    /** Relative percentages directly from engine score doubles; single = 100,
     *  null when zero or more than eight shown or any score is non-finite. */
    fun relativePct(scores: List<Double>): List<Int>? {
        if (scores.isEmpty() || scores.size > 8) return null
        if (scores.any { !it.isFinite() }) return null
        return relativePctFromSc(scores.map { scoreToSc(it) })
    }
}

/** A refreshed shown list plus the engine values FE25 needs for the round. */
data class CandidateSnapshot(
    val entries: List<CandidateEntry>,
    val listGuard: Int,
    val typedWord: String,
    val typedKeyCount: Int,
    val modelVersion: String,
    val shownMax: Int,
    val showExact: Int,
    val shown: List<ShownCandidate>,
    val listGeneration: ULong = 0uL,
)

object CandidatePresenter {
    /** Engine guard bit: the entry matches the typed word exactly. */
    const val GUARD_DIST0_FIRST_ENTRY = 2

    /** Round the engine's relative-shown-softmax-v2 percentage to the record's
     *  0..100 integer domain; non-finite stays null (invalid). */
    fun confidencePct(confidence: Double): Int? {
        if (!confidence.isFinite() || confidence < 0.0 || confidence > 100.0) return null
        return Math.floor(confidence + 0.5).toInt().coerceIn(0, 100)
    }

    /** Build chips from the engine's shown mapping only (#482 M7): the caller
     *  supplies engine shown indices in rank order and the engine confidence
     *  per index. No guard/option filtering or local confidence here. */
    fun fromEngine(
        engineIndices: List<Int>,
        entries: Map<Int, CandidateEntry>,
        confidence: (Int) -> Double,
    ): List<ShownCandidate> = engineIndices.mapIndexedNotNull { rank, ei ->
        val e = entries[ei] ?: return@mapIndexedNotNull null
        ShownCandidate(rank, ei, e.text, e.kind, confidencePct(confidence(ei)))
    }
}

/** FE24 candidate surface lifecycle (#463 §3.2). */
enum class CandidateState { IDLE, PREPARING, READY, ABSENT, CLOSED }

/** Neutral FE25 round description passed from the service to the flag-gated
 *  writer wiring; the Android mapping to schema fields lives in the
 *  suggestionRecord source set so default builds compile none of it. */
data class CandidateOfferEntry(
    val rank: Int,
    val engineIndex: Int,
    val text: String,
    val kind: String,
    val cause: String,
    val firstError: Int,
    val guard: Int,
    val listGuard: Int,
    val typedKeyCount: Int,
    val score: Double,
    val frequency: Double,
    val recent: Double,
    val context: Double,
    val editCost: Double,
    val distance0: Double,
    /* v2 FE25 fields (#482); defaults keep phase-1 callers source compatible. */
    val language: String = "hangul",
    val sourceKind: String = "lexicon",
    val confidencePct: Int? = null,
    val modeChange: String = "none",
)

data class CandidateOfferRound(
    val sid: ULong,
    val modelVersion: String,
    val typedWord: String,
    val prevWord: String?,
    val latUs: ULong,
    val entries: List<CandidateOfferEntry>,
    val shownCount: Int,
    val surface: String = CandidateSurfaceIds.SURFACE_NAME,
    val fe: String = CandidateSurfaceIds.FRONTEND_NAME,
    val layout: String = CandidateSurfaceIds.LAYOUT_ID,
    val latinLayout: String = CandidateSurfaceIds.LATIN_LAYOUT_ID,
    val mode: String = CandidateSurfaceIds.MODE,
)

/** FE20/FE25 Android on-screen ids (#463 §5.2). These are DATA ids, not
 *  layout branches: the keypad is the fixed dubeolsik/us-qwerty pair (KP17). */
object CandidateSurfaceIds {
    const val SURFACE_NAME = "onscreen"
    const val SURFACE_VALUE = 1
    const val FRONTEND_NAME = "android"
    const val LAYOUT_ID = KeypadModel.SOFT_HANGUL_LAYOUT
    const val LATIN_LAYOUT_ID = KeypadModel.SOFT_LATIN_LAYOUT
    const val MODE = "hangul"
}

/** Where the #463 strip goes for the current orientation/page. Pure so tier E1
 *  can assert portrait/landscape/rotation/split without a View. Landscape uses
 *  a vertical list in the horizontal space freed by the 60% key band: the KP23
 *  centre gap (split) or the centred band's side gutter (unsplit). Portrait
 *  keeps the horizontal strip above the grid. */
data class CandidateStripPlacement(
    val mode: Mode,
    val verticalHeightDp: Int,
    val slotWidthDp: Int,
    val maxLines: Int,
    val ellipsizeEnd: Boolean,
    val stripBeforeKeys: Boolean,
    /** Stacked vertically (landscape) rather than side by side (portrait). */
    val verticalList: Boolean = false,
) {
    enum class Mode { NONE, ABOVE_GRID, SPLIT_GAP, SIDE_GUTTER }
}

/**
 * Pure presentation decisions for the candidate strip (#463 §2.1/§2.2, #429):
 * placement, list orientation, one accessible node per chip with the engine
 * index in the view id, and single-line end ellipsis where the slot is narrow.
 * KeypadView renders these values; it holds no separate geometry/policy of its
 * own.
 */
object CandidateStripModel {
    const val MAX_LINES = 1
    const val ELLIPSIZE_END = true
    const val STRIP_BEFORE_KEYS = true

    /** KP27/FE24 page gate on the on-screen keypad (#482 §5.2/§13 M3):
     *  candidate strip only on TEXT pages, hidden on forced-English secure
     *  hints, and the English page only while autoswitch is ON. */
    fun pageActive(
        candidateReady: Boolean,
        textPage: Boolean,
        hangulMode: Boolean,
        autoswitchOn: Boolean,
        hintForcedEnglish: Boolean,
    ): Boolean = candidateReady && textPage && !hintForcedEnglish &&
        (hangulMode || autoswitchOn)

    fun placement(
        landscape: Boolean,
        screenWidthDp: Int,
        screenHeightDp: Int,
        candidateReady: Boolean,
        pageActive: Boolean,
        edgePercent: Int = EdgeMargin.DEFAULT.percent,
        contentWidthDp: Int = screenWidthDp,
    ): CandidateStripPlacement {
        if (!candidateReady || !pageActive)
            return CandidateStripPlacement(
                CandidateStripPlacement.Mode.NONE, 0, 0, MAX_LINES, ELLIPSIZE_END,
                STRIP_BEFORE_KEYS,
            )
        val shortSide = minOf(screenWidthDp, screenHeightDp)
        val split = KeypadGeometry.shouldSplit(landscape, shortSide)
        if (split) {
            if (!KeypadGeometry.splitCandidateAvailable(screenWidthDp, edgePercent))
                return CandidateStripPlacement(
                    CandidateStripPlacement.Mode.NONE, 0, 0, MAX_LINES, ELLIPSIZE_END,
                    STRIP_BEFORE_KEYS,
                )
            return CandidateStripPlacement(
                CandidateStripPlacement.Mode.SPLIT_GAP, 0,
                KeypadGeometry.splitCandidateWidthDp(screenWidthDp, edgePercent, contentWidthDp),
                MAX_LINES, ELLIPSIZE_END, STRIP_BEFORE_KEYS, verticalList = true,
            )
        }
        if (landscape) {
            if (!KeypadGeometry.unsplitCandidateAvailable(screenWidthDp, edgePercent, contentWidthDp))
                return CandidateStripPlacement(
                    CandidateStripPlacement.Mode.NONE, 0, 0, MAX_LINES, ELLIPSIZE_END,
                    STRIP_BEFORE_KEYS,
                )
            return CandidateStripPlacement(
                CandidateStripPlacement.Mode.SIDE_GUTTER, 0,
                KeypadGeometry.unsplitCandidateWidthDp(screenWidthDp, edgePercent, contentWidthDp),
                MAX_LINES, ELLIPSIZE_END, STRIP_BEFORE_KEYS, verticalList = true,
            )
        }
        val vertical = KeypadGeometry.stripHeightDp(landscape = false, screenHeightDp, split = false, ready = true)
        return CandidateStripPlacement(
            CandidateStripPlacement.Mode.ABOVE_GRID, vertical, 0,
            MAX_LINES, ELLIPSIZE_END, STRIP_BEFORE_KEYS, verticalList = false,
        )
    }

    fun accessibilityViewId(packageName: String, engineIndex: Int): String =
        "$packageName:id/candidate:$engineIndex"

    /** Visible chip label: the word plus the confidence percentage when shown. */
    fun chipText(word: String, confidencePct: Int? = null): String =
        if (confidencePct != null) "$word ${confidencePct}%" else word

    fun contentDescription(word: String, confidencePct: Int? = null): String =
        if (confidencePct != null) "$word ${confidencePct}%" else word
}
