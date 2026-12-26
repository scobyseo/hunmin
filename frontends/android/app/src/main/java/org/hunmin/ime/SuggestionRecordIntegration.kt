/*
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * SuggestionRecordIntegration — the tiny always-compiled seam between the IME
 * service and the FE25 suggestion-record writer (#428/#467/#463/#468). The
 * writer source set is compiled into the main app only when
 * HUNMIN_SUGGESTION_RECORD is ON; the generated wiring returns either a
 * writer-backed implementation or null, so default builds contain no writer
 * class or marker strings.
 *
 * The synchronous handle contract (#463 §5.1): offerRound returns a RoundHandle
 * immediately (never a writer seq, never file I/O on the service thread); every
 * later command addresses that handle and carries a service-captured eventUs.
 */
package org.hunmin.ime

/** Synchronous round handle (#463 §5.1): created on the service thread before
 *  any writer I/O; the executor resolves seqs after WriteRound runs. */
internal class RoundHandle(
    val sid: ULong,
    val suggestionUs: ULong,
    val epoch: ULong,
    var on: Int,
) {
    internal val seqs = LongArray(8) // 0 = not written yet / failed
    @Volatile internal var failed: Boolean = false
}

internal data class SuggestionInput(
    val seq: ULong = 0u,
    val s: String? = null,
    val wt: ULong = 0u,
    val t: ULong = 0u,
    val dt: ULong? = null,
    val sd: ULong? = null,
    val lat: ULong = 0u,
    val mv: String = "",
    val sf: String = "physical",
    val fe: String = "android",
    val lay: String = "dubeolsik",
    val llay: String? = null,
    val mode: String = "hangul",
    val ok: String = "completion",
    val cause: String = "none",
    val eu: String = "none",
    val ei: Int = 255,
    val ep: String = "none",
    val ew: Int = 0,
    val ed: Int = 0,
    val gm: Int = 0,
    val fm: Int = 0,
    val fq: Int = 0,
    val mr: UInt = 4294967295u,
    val cx: Int = 0,
    val ec: UInt = 0u,
    val kf: Int = 0,
    val kr: UInt = 4294967295u,
    val keyLayout: String? = null,
    val keyCode: Int = 0,
    val sc: Int = 0,
    val rk: Int = 0,
    val on: Int = 1,
    val sid: ULong = 0u,
    val shown: Int = 1,
    val oc: String? = null,
    val suggestedWord: String? = null,
    val typedWord: String? = null,
    val prevWord: String? = null,
    val finalWord: String? = null,
    val v: Int = 1,
    val cl: String? = null,
    val co: Int? = null,
    val ck: String? = null,
    val cf: Int? = null,
    val cv: String? = null,
    val mc: String? = null,
)

internal interface SuggestionRecordIntegration {
    /** Synchronous (#463 §5.1): map and enqueue the round write, returning its
     *  handle immediately (null when opt-in is off / build disabled / invalid). */
    fun offerRound(round: CandidateOfferRound, offerUs: ULong, wallMs: ULong): RoundHandle? = null

    fun setSecureField(secure: Boolean)
    fun ingest()
    fun timerTick()
    fun shutdown()
    /* #468 shared wiring surfaces (FE25-INGEST-FRONTEND-CONTRACT). Defaults
     * keep narrow legacy test doubles compiling; SuggestionRecordSession
     * overrides the real implementations. */
    fun setSecureField(secure: Boolean, eventUs: ULong) = setSecureField(secure)
    fun ingest(eventUs: ULong) = ingest()
    fun timerTick(eventUs: ULong) = timerTick()
    fun shutdown(eventUs: ULong) = shutdown()
    fun finishInput(eventUs: ULong) = ingest()
    fun flush() {}
    fun flush(eventUs: ULong) = flush()
    fun reset() = shutdown()
    fun reset(eventUs: ULong) = reset()
    fun setEnabled(enabled: Boolean) {
        if (enabled) ingest() else shutdown()
    }
    fun setEnabled(enabled: Boolean, eventUs: ULong) = setEnabled(enabled)
    fun suggestionRound(
        sid: ULong, suggestionUs: ULong, wallMs: ULong, inputs: List<SuggestionInput>,
    ): RoundHandle? = null
    /* #339 deferred-publish FE25 precommit: atomically replace the pending
     * shown round with the staged rows (same sid/t/th, new rk/on/fields/lat). */
    fun replaceShownRoundAtV2(
        handle: RoundHandle, newInputs: List<SuggestionInput>, on: Int, eventUs: ULong,
    ): Boolean = false
    /** Fail-closed synchronous FE25 precommit (#339): map [round] and replace
     *  the existing pending shown round (same sid/t/th/ew) before engine
     *  publish. False leaves the old pending round readable and aborts. */
    fun precommitReplaceShownRoundAtV2(
        handle: RoundHandle, round: CandidateOfferRound, eventUs: ULong,
    ): Boolean = false
    /** Fail-closed synchronous FE25 precommit for a pre-publish empty list:
     *  write one new pending round, returning its handle only when complete. */
    fun precommitNewRoundAtV2(
        round: CandidateOfferRound, offerUs: ULong, wallMs: ULong, eventUs: ULong,
    ): RoundHandle? = null
    fun select(handle: RoundHandle, rk: Int, sdMs: ULong?, eventUs: ULong): Boolean = false
    fun settle(
        handle: RoundHandle, rk: Int, outcome: String, dtMs: ULong,
        sdMs: ULong?, finalWord: String?,
    ): Boolean = true
    fun roundBoundary(handle: RoundHandle, finalWord: String?, eventUs: ULong): Boolean = true
    fun tap(handle: RoundHandle, rk: Int, tapUs: ULong) {}
    fun modeSwitched(handle: RoundHandle, eventUs: ULong) {}
    fun modeSwitched(eventUs: ULong) = ingest(eventUs)
    fun ingestHandle(): Long = 0L
    /** Base candidate model version (never the provider-suffixed string). */
    fun baseModelVersion(raw: String): String = raw
    fun prepareLayout(layout: String): Int = 0
    fun liveKey(layout: String, keyCode: Int): Int = 0
    fun attachLayer(layer: Long): Int = 0
    fun detachLayer(layer: Long) {}
}
