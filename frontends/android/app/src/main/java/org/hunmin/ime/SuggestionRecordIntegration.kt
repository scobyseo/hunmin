/*
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * SuggestionRecordIntegration — the tiny always-compiled seam between the IME
 * service and the FE25 suggestion-record writer (#428/#467/#463). The writer
 * source set is compiled into the main app only when HUNMIN_SUGGESTION_RECORD is
 * ON; the generated wiring returns either a writer-backed implementation or
 * null, so default builds contain no writer class or marker strings.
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
    val on: Int,
) {
    internal val seqs = LongArray(on) // 0 = not written yet / failed
    @Volatile internal var failed: Boolean = false
}

internal interface SuggestionRecordIntegration {
    /** Synchronous: enqueue the round write and return its handle (null when
     *  opt-in is off / build disabled). */
    fun offerRound(round: CandidateOfferRound, offerUs: ULong, wallMs: ULong): RoundHandle?

    /** One candidate tap: enqueue select(handle, rk, tapUs) then
     *  roundBoundary(handle, null, tapUs) in one FIFO event (#463 §4/§5.3). */
    fun tap(handle: RoundHandle, rk: Int, tapUs: ULong)

    fun select(handle: RoundHandle, rk: Int, sdMs: ULong?, eventUs: ULong): Boolean
    fun roundBoundary(handle: RoundHandle, finalWord: String?, eventUs: ULong): Boolean
    fun modeSwitched(handle: RoundHandle, eventUs: ULong)
    fun setSecureField(secure: Boolean, eventUs: ULong)
    fun finishInput(eventUs: ULong)
    fun setEnabled(on: Boolean, eventUs: ULong)
    fun ingest(eventUs: ULong)
    fun timerTick(eventUs: ULong)
    fun reset(eventUs: ULong)
    fun shutdown(eventUs: ULong)
}
