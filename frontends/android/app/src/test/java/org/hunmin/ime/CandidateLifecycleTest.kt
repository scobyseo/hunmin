/*
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * Tier E1: the pure service-level candidate lifecycle (#463 validation #1-#3,
 * #6). These paths used to live only inside HunminInputMethodService, which a
 * plain JVM cannot instantiate; CandidateLifecycle and CandidatePrepareExecutor
 * are the extracted decisions the service delegates to.
 */
package org.hunmin.ime

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Assert.assertSame
import org.junit.Assert.assertTrue
import org.junit.Test
import java.util.concurrent.CountDownLatch
import java.util.concurrent.TimeUnit
import java.util.concurrent.atomic.AtomicBoolean
import java.util.concurrent.atomic.AtomicInteger

class CandidateLifecycleTest {
    private val shown = listOf(
        ShownCandidate(0, 2, "가나", "completion"),
        ShownCandidate(1, 3, "가다", "completion"),
    )
    private fun handle(sid: ULong = 1uL) = RoundHandle(sid, 1_000uL, 1uL, 1)

    private fun ready(): CandidateLifecycle = CandidateLifecycle().also {
        val gen = it.beginPrepare()
        assertTrue(it.applyPrepare(gen, true))
    }

    @Test
    fun coldFirstKeyBeforePrepareReadyNeverRefreshesAndGateIsFailClosed() {
        val lc = CandidateLifecycle()
        assertEquals(CandidateState.IDLE, lc.state)
        assertFalse("IDLE cannot refresh", lc.canRefresh(layerUsable = true))
        val gen = lc.beginPrepare()
        assertTrue(gen > 0)
        assertEquals(CandidateState.PREPARING, lc.state)
        assertFalse("cold PREPARING key must not refresh/load", lc.canRefresh(true))
        assertFalse(lc.active(true))
        assertTrue("generation applies", lc.applyPrepare(gen, false))
        assertEquals(CandidateState.ABSENT, lc.state)
        assertFalse("absent candidate data hides the surface", lc.canRefresh(true))
        // A fresh prepare can become READY, then refresh is allowed; the older
        // generation's late result is ignored.
        val gen2 = lc.beginPrepare()
        assertFalse("stale prepare result ignored", lc.applyPrepare(gen, true))
        assertTrue(lc.applyPrepare(gen2, true))
        assertEquals(CandidateState.READY, lc.state)
        assertTrue(lc.canRefresh(true))
        // close/closed ignores any late result and cancels the generation.
        lc.markClosed()
        assertFalse("closed state never refreshes", lc.canRefresh(true))
        assertFalse("late prepare after closed ignored", lc.applyPrepare(gen2, true))
        assertEquals(CandidateState.CLOSED, lc.state)
    }

    @Test
    fun refreshIsGateControlledBySecureLayerAndStripAvailability() {
        val lc = ready()
        assertTrue(lc.canRefresh(layerUsable = true, surfaceAvailable = true))
        assertFalse("no layer", lc.canRefresh(layerUsable = false, surfaceAvailable = true))
        assertFalse("geometry unavailable (low headroom/bad split gap)",
            lc.canRefresh(layerUsable = true, surfaceAvailable = false))
        // Secure editor transition suppresses refresh and presentation.
        assertTrue(lc.setSecure(true))
        assertFalse(lc.active(true))
        assertFalse(lc.canRefresh(true))
        assertFalse("setting same value is inert", lc.setSecure(true))
        assertTrue(lc.setSecure(false))
        assertTrue(lc.canRefresh(true))
        // Hanja suspension suppresses while suspended, resumes on exit.
        assertTrue(lc.suspendForHanja())
        assertFalse(lc.suspendForHanja())
        assertFalse(lc.canRefresh(true))
        assertTrue(lc.resumeAfterHanja())
        assertFalse(lc.resumeAfterHanja())
        assertTrue(lc.canRefresh(true))
    }

    @Test
    fun hanjaStepResumesOnEveryExitPath() {
        val called = AtomicInteger()
        fun decision(engine: Boolean, open: Boolean, delta: Int, n: Int): HanjaStepDecision =
            planHanjaStep(engine, open, delta) { called.incrementAndGet(); n }

        assertEquals(HanjaStepDecision(true, 0), decision(false, true, 1, 3))
        assertEquals(HanjaStepDecision(true, 0), decision(true, false, 1, 3))
        assertEquals(HanjaStepDecision(true, 0), decision(true, true, 0, 3))
        assertEquals("invalid/zero paths do not step the engine", 0, called.get())
        assertEquals("engine closed/failed step resumes", HanjaStepDecision(true, 0),
            decision(true, true, 1, 0))
        assertEquals("negative step count resumes", HanjaStepDecision(true, 0),
            decision(true, true, -1, -1))
        assertEquals("failed/negative steps did call the engine", 2, called.get())
        assertEquals("reopen keeps suspension", HanjaStepDecision(false, 4),
            decision(true, true, 1, 4))
        assertEquals(3, called.get())

        // Full open/close exit: suspend -> failed step -> resume leaves active.
        val lc = ready()
        lc.show(shown)
        assertTrue(lc.suspendForHanja())
        lc.takeShown() // suspend hides strip
        assertFalse(lc.canRefresh(true))
        val failed = planHanjaStep(true, true, 1) { 0 }
        if (failed.resume) lc.resumeAfterHanja()
        assertTrue("failed step exit resumes FE24", lc.canRefresh(true))
        // Cancel/back exit, window hidden and new editor also resume.
        assertTrue(lc.suspendForHanja())
        lc.resumeAfterHanja()
        assertTrue(lc.canRefresh(true))
        assertTrue(lc.suspendForHanja())
        lc.settleNewEditor()
        assertFalse(lc.hanjaSuspended)
        assertTrue(lc.canRefresh(true))
    }

    @Test
    fun wordDeleteClearsStaleChipAndSettlesObservedWordBeforeReset() {
        // Both long-press (DeleteUnit.WORD) and swipe-left WORD share this hook;
        // the service calls settleDeleteUnit(preeditBefore) before e.reset(ic).
        val lc = ready()
        lc.show(shown)
        lc.setHandle(handle())
        val r = lc.settleDeleteUnit("가나")
        assertEquals("observed pre-reset word", "가나", r.word)
        assertEquals("chip cleared so no stale index is tappable", emptyList<ShownCandidate>(), lc.shown)
        assertEquals(2, r.dismissed.size)
        assertNotNull("pending round settles", r.handle)
        assertNull("handle taken once", lc.pendingHandle)

        // Observed empty preedit is the valid delete-all word "" (FE25 retyped
        // with empty-word fh), never null/unknown.
        val empty = ready()
        empty.show(shown)
        empty.setHandle(handle(2uL))
        val er = empty.settleDeleteUnit("")
        assertEquals("observed empty preserved for delete-all", "", er.word)
        assertNotNull(er.handle)
        assertEquals("", empty.settleDeleteUnit("").word)
    }

    @Test
    fun everyServiceBoundaryPathUsesTheSameClearAndSettleNormalization() {
        // Space / symbol / external text boundary keeps the observed word.
        val lc = ready(); lc.show(shown); lc.setHandle(handle())
        val b = lc.settleBoundary("가나")
        assertEquals("가나", b.word); assertTrue(lc.shown.isEmpty()); assertNotNull(b.handle)
        // Empty observed word -> null.
        lc.show(shown); lc.setHandle(handle(2uL))
        assertNull(lc.settleBoundary("").word)
        // Mode switch (language toggle / layout switch) clears and takes handle.
        lc.show(shown); lc.setHandle(handle(3uL))
        val m = lc.settleModeSwitch()
        assertNull("mode switch carries no observed word", m.word)
        assertTrue(lc.shown.isEmpty()); assertNotNull(m.handle)
        // Selection abandoned: observed word kept, empty -> null.
        lc.show(shown); lc.setHandle(handle(4uL))
        val s = lc.settleSelection("가")
        assertEquals("가", s.word); assertTrue(lc.shown.isEmpty()); assertNotNull(s.handle)
        lc.show(shown); lc.setHandle(handle(5uL))
        assertNull(lc.settleSelection(null).word)
        // Finish/hide/destroy clears chip and takes handle.
        lc.show(shown); lc.setHandle(handle(6uL))
        val f = lc.settleFinish()
        assertNull(f.word); assertTrue(lc.shown.isEmpty()); assertNotNull(f.handle)
        // New editor (FE23): clears chip/handle and clears Hanja suspension.
        lc.show(shown); lc.setHandle(handle(7uL)); lc.suspendForHanja()
        val n = lc.settleNewEditor()
        assertTrue(lc.shown.isEmpty()); assertNotNull(n.handle)
        assertFalse("new editor starts un-suspended", lc.hanjaSuspended)
        // Round handle replacement: old handle is taken before a new round.
        lc.show(shown); lc.setHandle(handle(8uL))
        assertNotNull(lc.takeHandle()); assertNull(lc.pendingHandle)
        // Round ids are monotonic per service instance.
        assertEquals(1uL, CandidateLifecycle().nextRoundId())
        assertEquals(2uL, run {
            val x = CandidateLifecycle(); x.nextRoundId(); x.nextRoundId()
        })
    }

    @Test
    fun editorSnapshotSurvivesParkAndRestoreAndFreshEditorResetsOnlyEditorState() {
        val lc = ready()
        lc.show(shown)
        val h = handle(11uL)
        lc.setHandle(h)
        lc.setSecure(false)
        lc.suspendForHanja()
        val saved = lc.snapshotEditor()

        // Another editor's fresh state must not inherit the parked editor.
        lc.resetEditorState(secure = true)
        assertEquals(CandidateState.READY, lc.state) // prepare state is service-wide
        assertTrue(lc.secure)
        assertFalse(lc.hanjaSuspended)
        assertTrue(lc.shown.isEmpty())
        assertNull(lc.pendingHandle)

        // Returning to the original editor restores its candidate state.
        lc.restoreEditor(saved)
        assertEquals(false, lc.secure)
        assertTrue(lc.hanjaSuspended)
        assertEquals(shown, lc.shown)
        assertSame(h, lc.pendingHandle)
        assertEquals(CandidateState.READY, lc.state)
        assertFalse("restored Hanja suspension gates refresh", lc.canRefresh(true))
        lc.resumeAfterHanja()
        assertTrue(lc.canRefresh(true))
    }

    @Test
    fun retiredSessionSettlesItsParkedRoundAsUnknownBeforeClearingTheHandle() {
        val h = handle(21uL)
        val state = CandidateEditorState(
            secure = false, hanjaSuspended = false, shown = shown, handle = h,
        )
        val boundaries = ArrayList<Triple<RoundHandle, String?, ULong>>()
        val ingests = ArrayList<ULong>()
        val cleared = settleRetiredEditorState(
            state,
            writerActive = true,
            eventUs = 4_200uL,
            roundBoundary = { h2, word, us -> boundaries.add(Triple(h2, word, us)) },
            ingest = { us -> ingests.add(us) },
        )
        // FE23 implicit teardown / FE25 owner settlement: roundBoundary(handle,
        // null, us) + ingest(us), then the handle and chip list are cleared.
        assertEquals(1, boundaries.size)
        assertSame(h, boundaries[0].first)
        assertEquals(null, boundaries[0].second)
        assertEquals(4_200uL, boundaries[0].third)
        assertEquals(listOf(4_200uL), ingests)
        assertNull("handle cleared", cleared.handle)
        assertTrue("shown list cleared", cleared.shown.isEmpty())

        // Writer inactive (flag OFF/opt-in OFF): no command issued, handle
        // still cleared so it cannot outlive the layer.
        val inactiveBoundaries = ArrayList<RoundHandle>()
        val inactiveIngests = ArrayList<ULong>()
        val inactive = settleRetiredEditorState(
            state,
            writerActive = false,
            eventUs = 4_300uL,
            roundBoundary = { h2, _, _ -> inactiveBoundaries.add(h2) },
            ingest = { us -> inactiveIngests.add(us) },
        )
        assertTrue(inactiveBoundaries.isEmpty())
        assertTrue(inactiveIngests.isEmpty())
        assertNull(inactive.handle)

        // No open round: no writer calls.
        val none = settleRetiredEditorState(
            CandidateEditorState(shown = shown, handle = null),
            writerActive = true,
            eventUs = 4_400uL,
            roundBoundary = { _, _, _ -> error("no handle to settle") },
            ingest = { error("no handle to ingest") },
        )
        assertTrue(none.shown.isEmpty())
        assertNull(none.handle)
    }

    @Test
    fun closeJoinsAnInFlightPrepareBeforeCtxCanBeFreed() {
        val exec = CandidatePrepareExecutor()
        val started = CountDownLatch(1)
        val release = CountDownLatch(1)
        val finished = AtomicBoolean(false)
        val closeReturned = CountDownLatch(1)
        val freed = AtomicBoolean(false)
        assertNotNull(exec.submit {
            started.countDown()
            // Simulate an uninterruptible synchronous native prepare: close()
            // must wait for completion, not rely on interrupt alone.
            while (true) {
                try {
                    if (release.await(5, TimeUnit.SECONDS)) break
                } catch (_: InterruptedException) {
                    // keep waiting like hunmin_ctx_candidate_prepare
                }
            }
            finished.set(true)
        })
        assertTrue("worker started", started.await(2, TimeUnit.SECONDS))
        val closer = Thread {
            exec.close()
            // Set before releasing the waiter so the assertion below cannot
            // race the closer thread between countDown and the flag write.
            freed.set(true)
            // Service frees layers/ctx only after close returns.
            closeReturned.countDown()
        }
        closer.start()
        // close() must wait for the in-flight task, not time out and return.
        assertFalse("close returned while prepare still in flight",
            closeReturned.await(200, TimeUnit.MILLISECONDS))
        assertFalse("ctx must not be freed before prepare ends", freed.get())
        release.countDown()
        assertTrue("close eventually returns", closeReturned.await(5, TimeUnit.SECONDS))
        assertTrue("prepare task completed before close returned", finished.get())
        assertTrue("ctx freed only after join", freed.get())
        assertTrue(exec.isClosed)
        assertNull("no new prepare accepted after close", exec.submit { error("must not run") })
        // close is idempotent.
        exec.close()
    }

    @Test
    fun closedExecutorCancelsQueuedTaskBeforeItRuns() {
        val exec = CandidatePrepareExecutor()
        val started = CountDownLatch(1)
        val release = CountDownLatch(1)
        val queuedRan = AtomicBoolean(false)
        exec.submit {
            started.countDown()
            while (true) {
                try {
                    if (release.await(5, TimeUnit.SECONDS)) break
                } catch (_: InterruptedException) {
                    // persist until released
                }
            }
        }
        assertTrue(started.await(2, TimeUnit.SECONDS))
        exec.submit { queuedRan.set(true) }
        val closer = Thread { exec.close() }
        closer.start()
        // Give close time to enter shutdown; queued task must not run.
        Thread.sleep(100)
        assertFalse("queued prepare cancelled, not run", queuedRan.get())
        release.countDown()
        closer.join(5000)
        assertFalse(queuedRan.get())
    }
}
