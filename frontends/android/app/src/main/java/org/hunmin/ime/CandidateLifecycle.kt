/*
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * CandidateLifecycle / CandidatePrepareExecutor — pure Kotlin helpers for the
 * FE24/25 service candidate lifecycle (#463 §3.2/§8.1). They hold the READY
 * gate, chip/handle state, Hanja suspension, secure-editor suppression and
 * boundary normalisation so tier E1 can drive every service path without an
 * Android InputMethodService instance. No Android types here.
 */
package org.hunmin.ime

import java.util.concurrent.ExecutorService
import java.util.concurrent.Executors
import java.util.concurrent.Future
import java.util.concurrent.TimeUnit

/** Result of a boundary/settlement path: the observed word (empty -> null),
 *  the pending round handle (if any) and the chip list that was cleared. */
internal data class BoundarySettlement(
    val word: String?,
    val handle: RoundHandle?,
    val dismissed: List<ShownCandidate>,
)

/** Per-editor candidate state retained across a temporary app/window switch
 *  (FE23, issue #518). The context-level prepare state
 *  and monotonic round counter stay service-wide in CandidateLifecycle. */
internal data class CandidateEditorState(
    val secure: Boolean = false,
    val hanjaSuspended: Boolean = false,
    val shown: List<ShownCandidate> = emptyList(),
    val handle: RoundHandle? = null,
)

/**
 * The service-side candidate lifecycle state (#463 §3.2). Replaces scattered
 * service fields with one object whose transitions are assertable in tier E1.
 *
 * - `state = IDLE | PREPARING | READY | ABSENT | CLOSED`; refresh is allowed
 *   only in READY and never while secure, Hanja-suspended, layer-unusable or
 *   with an unavailable strip geometry.
 * - A boundary always clears the shown chip and takes the pending handle, and
 *   normalises an empty/unobservable word to `null` (design §5.3 -> `unknown`).
 */
internal class CandidateLifecycle {
    @Volatile private var stateValue: CandidateState = CandidateState.IDLE
    val state: CandidateState get() = stateValue

    var secure: Boolean = false
        private set
    var hanjaSuspended: Boolean = false
        private set
    private var prepareGen: Int = 0
    private var shownValue: List<ShownCandidate> = emptyList()
    val shown: List<ShownCandidate> get() = shownValue
    private var handle: RoundHandle? = null
    private var roundCounter: ULong = 0uL

    val prepareGeneration: Int get() = prepareGen
    val pendingHandle: RoundHandle? get() = handle

    fun markAbsent() {
        if (stateValue != CandidateState.CLOSED) stateValue = CandidateState.ABSENT
    }

    fun beginPrepare(): Int {
        if (stateValue == CandidateState.CLOSED) return 0
        stateValue = CandidateState.PREPARING
        prepareGen++
        return prepareGen
    }

    fun applyPrepare(gen: Int, ok: Boolean): Boolean {
        if (stateValue == CandidateState.CLOSED || gen != prepareGen) return false
        stateValue = if (ok) CandidateState.READY else CandidateState.ABSENT
        return true
    }

    fun cancelPrepare() {
        prepareGen++
    }

    fun markClosed() {
        prepareGen++
        stateValue = CandidateState.CLOSED
        shownValue = emptyList()
        handle = null
        hanjaSuspended = false
        secure = false
    }

    fun setSecure(value: Boolean): Boolean {
        if (secure == value) return false
        secure = value
        return true
    }

    /** Refresh/offer is allowed only after READY and while no gate is closed. */
    fun canRefresh(layerUsable: Boolean, surfaceAvailable: Boolean = true): Boolean =
        stateValue == CandidateState.READY && !secure && !hanjaSuspended &&
            layerUsable && surfaceAvailable

    /** Candidate surface is active for presentation (same gates as refresh). */
    fun active(layerUsable: Boolean, surfaceAvailable: Boolean = true): Boolean =
        canRefresh(layerUsable, surfaceAvailable)

    fun nextRoundId(): ULong = ++roundCounter

    fun show(shown: List<ShownCandidate>) {
        shownValue = shown
    }

    fun takeShown(): List<ShownCandidate> {
        val prev = shownValue
        shownValue = emptyList()
        return prev
    }

    fun setHandle(h: RoundHandle?) {
        handle = h
    }

    fun takeHandle(): RoundHandle? {
        val h = handle
        handle = null
        return h
    }

    fun normalizeWord(word: String?): String? = word?.takeIf { it.isNotEmpty() }

    private fun settle(word: String?): BoundarySettlement {
        val prev = takeShown()
        return BoundarySettlement(normalizeWord(word), takeHandle(), prev)
    }

    /** Space, symbol commit, language/layout switch, external text. */
    fun settleBoundary(preeditBefore: String?): BoundarySettlement = settle(preeditBefore)

    /** WORD/ALL delete unit: capture preedit before reset clears the layer.
     * An observed empty preedit is the valid delete-all word "", not null. */
    fun settleDeleteUnit(preeditBefore: String?): BoundarySettlement {
        val prev = takeShown()
        return BoundarySettlement(preeditBefore, takeHandle(), prev)
    }

    /** Mode switch settles an unselected pending round with no observed word. */
    fun settleModeSwitch(): BoundarySettlement = settle(null)

    /** Selection-abandoned composition settles with the observed word or null. */
    fun settleSelection(observedWord: String?): BoundarySettlement = settle(observedWord)

    /** Finish input / window hide / destroy: chip clear + handle taken. */
    fun settleFinish(): BoundarySettlement = settle(null)

    /** New editor: drop the old composition without delivery and end Hanja. */
    fun settleNewEditor(): BoundarySettlement {
        hanjaSuspended = false
        return settle(null)
    }

    /** Capture this editor's candidate state before parking it (FE23). */
    fun snapshotEditor(): CandidateEditorState = CandidateEditorState(
        secure = secure,
        hanjaSuspended = hanjaSuspended,
        shown = shownValue,
        handle = handle,
    )

    /** Restore a parked editor's candidate state without touching the shared
     *  prepare state or round-id counter. */
    fun restoreEditor(state: CandidateEditorState) {
        secure = state.secure
        hanjaSuspended = state.hanjaSuspended
        shownValue = state.shown
        handle = state.handle
    }

    /** Reset only the per-editor state for a fresh editor; prepare state and
     *  round-id monotonicity stay service-wide. */
    fun resetEditorState(secure: Boolean = false) {
        this.secure = secure
        hanjaSuspended = false
        shownValue = emptyList()
        handle = null
    }

    fun suspendForHanja(): Boolean {
        if (hanjaSuspended) return false
        hanjaSuspended = true
        return true
    }

    fun resumeAfterHanja(): Boolean {
        if (!hanjaSuspended) return false
        hanjaSuspended = false
        return true
    }
}

/**
 * FE23 implicit teardown / FE25 one-owner settlement for a session being
 * retired, evicted or closed: before its state is freed, an open parked
 * suggestion round is settled against its owner as `unknown` (no final word
 * is available on teardown) when the writer is active, then the handle is
 * cleared. Calls the writer's existing `roundBoundary(handle, null, eventUs)`
 * + `ingest(eventUs)` API; when the writer is inactive (build flag OFF,
 * opt-in OFF, secure) no writer command is issued, but the handle is still
 * cleared so it cannot be used after the layer is freed.
 */
internal fun settleRetiredEditorState(
    state: CandidateEditorState,
    writerActive: Boolean,
    eventUs: ULong,
    roundBoundary: (RoundHandle, String?, ULong) -> Unit,
    ingest: (ULong) -> Unit,
): CandidateEditorState {
    val handle = state.handle
    if (handle != null && writerActive) {
        roundBoundary(handle, null, eventUs)
        ingest(eventUs)
    }
    return state.copy(shown = emptyList(), handle = null)
}

/** Outcome of one Hanja ACTION_HANJA_STEP broadcast (#463 §2.3). */
internal data class HanjaStepDecision(val resume: Boolean, val nextCount: Int)

/**
 * Every ACTION_HANJA_STEP exit path: invalid/closed/zero-delta and an
 * empty/failed step must resume the FE24 candidate suspension because
 * OverlayActivity finishes without sending ACTION_HANJA_CANCELLED after a step.
 */
internal fun planHanjaStep(
    enginePresent: Boolean,
    candidatesOpen: Boolean,
    delta: Int,
    step: () -> Int,
): HanjaStepDecision {
    if (!enginePresent || !candidatesOpen || delta == 0)
        return HanjaStepDecision(resume = true, nextCount = 0)
    val n = step()
    return if (n > 0) HanjaStepDecision(resume = false, nextCount = n)
    else HanjaStepDecision(resume = true, nextCount = 0)
}

/**
 * One single-thread prepare executor whose close() guarantees the worker has
 * terminated before returning, so layers/ctx can be freed afterwards without a
 * use-after-free in `hunmin_ctx_candidate_prepare` (#463 §3.2, validation #3).
 */
internal class CandidatePrepareExecutor {
    @Volatile var isClosed: Boolean = false
        private set
    private val lock = Any()
    private var executor: ExecutorService? = null
    private var future: Future<*>? = null

    fun submit(task: () -> Unit): Future<*>? {
        synchronized(lock) {
            if (isClosed) return null
            val exec = executor ?: Executors.newSingleThreadExecutor().also { executor = it }
            val f = exec.submit {
                // Cancellation token checked before entering the synchronous C
                // prepare; once entered, close() still waits for it to finish.
                if (!isClosed) task()
            }
            future = f
            return f
        }
    }

    fun close() {
        val exec: ExecutorService?
        val pending: Future<*>?
        synchronized(lock) {
            if (isClosed) return
            isClosed = true
            pending = future
            future = null
            exec = executor
            executor = null
        }
        pending?.cancel(true)
        if (exec != null) {
            exec.shutdownNow()
            var interrupted = false
            while (true) {
                try {
                    if (exec.isTerminated || exec.awaitTermination(100, TimeUnit.MILLISECONDS))
                        break
                } catch (_: InterruptedException) {
                    // Do not return early: freeing ctx under a still-running
                    // prepare is the exact use-after-free this guards.
                    interrupted = true
                }
            }
            if (interrupted) Thread.currentThread().interrupt()
        }
    }
}
