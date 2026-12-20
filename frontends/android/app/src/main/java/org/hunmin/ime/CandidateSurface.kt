/*
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * CandidateSurface — the Android on-screen candidate presentation decisions
 * (#463, FE24/FE25/KP27). Pure Kotlin over values the engine returns: no
 * ranking, scoring, thresholding, cause classification or neighbour logic here
 * (ReqMode3/FE2). The engine list is copied for presentation and the display
 * policy options (candidate_shown_max / candidate_show_exact) decide which
 * entries the strip shows; every entry keeps its ENGINE INDEX so a tap maps
 * through candidate_choose even when the exact entry is hidden.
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
)

/** One chip the strip draws: [rank] is the shown rank, [engineIndex] the
 *  engine list index (`candidate:<engineIndex>` view id). */
data class ShownCandidate(
    val rank: Int,
    val engineIndex: Int,
    val text: String,
    val kind: String,
)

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
)

object CandidatePresenter {
    /** Engine guard bit: the entry matches the typed word exactly. */
    const val GUARD_DIST0_FIRST_ENTRY = 2

    /** Pure display policy (#463 §4): skip exact entries only when
     *  showExact == 0, by engine guard bit (never text comparison); show up
     *  to min(shownMax, list size). The effective list never exceeds the
     *  engine's returned list (raising candidate_max is a separate option). */
    fun shown(entries: List<CandidateEntry>, shownMax: Int, showExact: Int): List<ShownCandidate> {
        val max = shownMax.coerceIn(1, 8)
        val out = ArrayList<ShownCandidate>(minOf(max, entries.size))
        for (e in entries) {
            if (showExact == 0 && (e.guard and GUARD_DIST0_FIRST_ENTRY) != 0) continue
            out.add(ShownCandidate(out.size, e.engineIndex, e.text, e.kind))
            if (out.size >= max) break
        }
        return out
    }

    /** Effective shown count: min(option, returned engine list size). */
    fun effectiveShownMax(shownMax: Int, listSize: Int): Int =
        shownMax.coerceIn(1, 8).coerceAtMost(listSize.coerceAtLeast(0))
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
