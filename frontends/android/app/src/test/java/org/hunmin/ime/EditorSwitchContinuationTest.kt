/*
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * Tier E1: FE23 (issue #518) service-lifecycle harness.
 *
 * The Android service cannot be instantiated in a JVM test, so this harness
 * drives the same components the service uses — EditorSessionStore, the
 * CandidateLifecycle editor snapshot, and a real HunminAdapter layer over the
 * host JNI shim — through same-editor restart, temporary app switch with input
 * in the other app, return, BackSpace/typing/candidate continuation, editor
 * isolation and old-layer retirement.
 */
package org.hunmin.ime

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotEquals
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertSame
import org.junit.Assert.assertTrue
import org.junit.Assume.assumeTrue
import org.junit.Before
import org.junit.Test
import java.io.File

class EditorSwitchContinuationTest {
    private val repoRoot: File by lazy {
        System.getenv("HUNMIN_REPO_ROOT")?.let { File(it) } ?: File("../..").canonicalFile
    }
    private val dataDir: File by lazy { File(repoRoot, "libhunmin/data").canonicalFile }
    private val fixtureRoot: File by lazy {
        File(repoRoot, "libhunmin/tests/fixtures/candidate").canonicalFile
    }
    private var ctx: Long = 0
    private val opened = ArrayList<HunminAdapter>()

    @Before
    fun setUp() {
        val shim = System.getenv("HUNMIN_JNI_LIB")
        assumeTrue("HUNMIN_JNI_LIB unset; run tools/android-unit.sh", !shim.isNullOrEmpty())
        assumeTrue("host JNI shim missing at $shim", File(shim!!).isFile)
        assumeTrue("data dir missing $dataDir", dataDir.isDirectory)
        assumeTrue("fixture missing $fixtureRoot", fixtureRoot.isDirectory)
        ctx = HunminNativeBridge.nativeCtxNewWithExtra(fixtureRoot.absolutePath, dataDir.absolutePath)
        assertTrue("ctx", ctx != 0L)
    }

    private class Session(val adapter: HunminAdapter, val ic: RecordingInputConnection) {
        var candidate: CandidateEditorState = CandidateEditorState()
        var closeCount: Int = 0
    }

    private fun key(ch: Char): Int =
        HunminKeyRegistry.all().first { it.unshifted == ch }.keyCode

    private fun newSession(): Session {
        val adapter = HunminAdapter(
            ctx, KeypadModel.SOFT_HANGUL_LAYOUT, KeypadModel.SOFT_LATIN_LAYOUT, "word",
            candidateSurface = true,
        )
        opened.add(adapter)
        return Session(adapter, RecordingInputConnection())
    }

    private fun type(session: Session, keys: String) {
        for (ch in keys) session.adapter.onKey(key(ch), 0, session.ic)
    }

    private fun backspace(session: Session): Boolean =
        session.adapter.onKey(67 /* KEYCODE_DEL */, 0, session.ic)

    /** The service's session switch sequence over the shared components. */
    private class Harness {
        val store = EditorSessionStore<Session>()
        val lifecycle = CandidateLifecycle().also {
            val gen = it.beginPrepare()
            check(it.applyPrepare(gen, true))
        }
        val closed = ArrayList<Session>()

        fun retire(sessions: List<Session>) {
            for (s in sessions) {
                if (s.closeCount == 0) {
                    s.adapter.close()
                    s.closeCount++
                    closed.add(s)
                }
            }
        }

        fun start(key: EditorKey, restarting: Boolean = false, create: () -> Session): StartInputDecision<Session> {
            if (!(restarting && store.active != null)) {
                store.active?.let {
                    it.candidate = lifecycle.snapshotEditor()
                    it.adapter.parkMixedWork()
                }
            }
            val decision = store.startInput(key, restarting = restarting, create = create)
            retire(decision.retired)
            when (decision.action) {
                StartInputAction.KEEP_ACTIVE -> Unit
                StartInputAction.RESTORE_RETAINED -> lifecycle.restoreEditor(decision.session.candidate)
                StartInputAction.NEW_EDITOR -> lifecycle.resetEditorState()
            }
            return decision
        }

        fun finishInput() {
            val active = store.active ?: return
            active.candidate = lifecycle.snapshotEditor()
            active.adapter.parkMixedWork()
            val retired = store.finishInput()
            retire(retired)
            lifecycle.resetEditorState()
        }

        fun closeAll() {
            retire(store.closeAll())
        }
    }

    private fun key(
        pkg: String = "dev.orca.app",
        field: Int = 1,
        inputType: Int = 1,
        imeOptions: Int = 0,
    ) = EditorKey.of(pkg, field, inputType, imeOptions)

    @Test
    fun sameEditorRestartKeepsLayerAndSnapshotForBackspaceContinuation() {
        val h = Harness()
        val a = h.start(key(), restarting = false) { newSession() }
        assertEquals(StartInputAction.NEW_EDITOR, a.action)
        val session = a.session
        val layer = session.adapter.layerHandle()
        type(session, "rk")
        assertEquals("가", session.adapter.preedit())

        // AOSP restarting=true (same editor, no onFinishInput): the layer and
        // its snapshot stack stay live; no replacement/leak occurs.
        val restart = h.start(key(), restarting = true) { error("must keep active session") }
        assertEquals(StartInputAction.KEEP_ACTIVE, restart.action)
        assertSame(session, restart.session)
        assertSame(session.adapter, restart.session.adapter)
        assertEquals(layer, restart.session.adapter.layerHandle())
        assertEquals("가", session.adapter.preedit())

        // BackSpace pops the prior key (-k) instead of passing through.
        assertTrue(backspace(session))
        assertEquals("ㄱ", session.adapter.preedit())
        assertTrue("declined BackSpace would forward; consumed pop did not", session.ic.sentEvents.isEmpty())
        assertTrue(typeConsumes(session, 'k'))
        assertEquals("가", session.adapter.preedit())
        h.closeAll()
    }

    private fun typeConsumes(session: Session, ch: Char): Boolean =
        session.adapter.onKey(key(ch), 0, session.ic)

    @Test
    fun appSwitchOtherAppInputAndReturnContinuePreviousWork() {
        val h = Harness()
        val a = h.start(key(field = 1)) { newSession() }.session
        type(a, "rks")
        assertEquals("간", a.adapter.preedit())

        // Switch away: A's session is parked, not reset or closed.
        h.finishInput()
        val aSnapshotComposings = a.ic.composings.toList()
        val b = h.start(key(pkg = "other.app", field = 2)) { newSession() }
        assertEquals(StartInputAction.NEW_EDITOR, b.action)
        val sessionB = b.session
        type(sessionB, "dkssud")
        assertEquals("안녕", sessionB.adapter.preedit())
        assertNotEquals(sessionB.adapter.layerHandle(), a.adapter.layerHandle())
        // Other-app input must not touch A's connection or layer state.
        assertEquals(aSnapshotComposings, a.ic.composings)
        assertFalse(a.adapter.isClosed)

        // Return to A: same layer, same composing word, continuable.
        h.finishInput()
        val back = h.start(key(field = 1)) { error("must restore A") }
        assertEquals(StartInputAction.RESTORE_RETAINED, back.action)
        assertSame(a, back.session)
        assertEquals("간", a.adapter.preedit())
        assertSame(a.adapter, back.session.adapter)
        // BackSpace pops the last key (s) from the preserved snapshot stack.
        assertTrue(backspace(a))
        assertEquals("가", a.adapter.preedit())
        assertTrue(typeConsumes(a, 's'))
        assertEquals("간", a.adapter.preedit())
        // Space is the boundary: the preserved word is delivered once.
        a.adapter.onKey(62 /* KEYCODE_SPACE */, 0, a.ic)
        // onKey is declined by the engine; the service would commitWord + space.
        // Here the layer's delivered slot already carries the committed word.
        assertTrue(a.adapter.preedit().isEmpty())

        // B also remains retained and isolated for its own return (A can be
        // replaced directly by B; the store parks A, not retires it).
        val backB = h.start(key(pkg = "other.app", field = 2)) { error("must restore B") }
        assertEquals(StartInputAction.RESTORE_RETAINED, backB.action)
        assertSame(sessionB, backB.session)
        assertEquals("안녕", sessionB.adapter.preedit())
        h.closeAll()
    }

    @Test
    fun candidateStateAndLayerCandidateDataSurviveReturn() {
        val h = Harness()
        val a = h.start(key(field = 1)) { newSession() }.session
        assertTrue(a.adapter.prepareContextCandidates("onscreen", "dubeolsik"))
        type(a, "rk")
        assertTrue(a.adapter.candidateRefresh() > 0)
        val shown = (0 until a.adapter.candidateShownCount()).map { rank ->
            val ei = a.adapter.candidateShownIndex(rank)
            ShownCandidate(rank, ei, a.adapter.candidateText(ei), a.adapter.candidateKind(ei), 100)
        }
        h.lifecycle.show(shown)
        val handle = RoundHandle(42uL, 100uL, 1uL, shown.size)
        h.lifecycle.setHandle(handle)

        h.finishInput()
        val b = h.start(key(pkg = "other.app", field = 9)) { newSession() }
        assertEquals(StartInputAction.NEW_EDITOR, b.action)
        assertTrue("fresh editor starts with no candidate state", h.lifecycle.shown.isEmpty())
        assertEquals(null, h.lifecycle.pendingHandle)
        type(b.session, "r")
        assertTrue(h.lifecycle.shown.isEmpty())

        h.finishInput()
        val back = h.start(key(field = 1)) { error("must restore A") }
        assertEquals(StartInputAction.RESTORE_RETAINED, back.action)
        assertEquals(shown, h.lifecycle.shown)
        assertSame(handle, h.lifecycle.pendingHandle)
        assertEquals("가", back.session.adapter.preedit())
        // The layer's engine candidate list was preserved too: refresh and a
        // valid choose remain available after the switch.
        assertTrue(back.session.adapter.candidateRefresh() > 0)
        val choice = back.session.adapter.chooseCandidate(shown.firstOrNull()?.engineIndex ?: 0)
        assertNotNull("restored layer can still choose its candidate", choice)
        val before = back.session.ic.commits.size
        back.session.adapter.deliverCandidateText(back.session.ic, choice!!.text)
        assertEquals(before + 1, back.session.ic.commits.size)
        h.closeAll()
    }

    @Test
    fun differentEditorGetsFreshLayerAndBothSessionsRemainIndependent() {
        val h = Harness()
        val a = h.start(key(field = 1, inputType = 1)) { newSession() }.session
        type(a, "rk")
        assertEquals("가", a.adapter.preedit())

        // A different editor in the same package gets a fresh layer, not A's.
        h.finishInput()
        val b = h.start(key(field = 2, inputType = 1)) { newSession() }.session
        assertNotEquals(a.adapter.layerHandle(), b.adapter.layerHandle())
        assertEquals("", b.adapter.preedit())
        assertTrue(b.adapter.preedit().isEmpty())
        type(b, "dks")
        assertEquals("안", b.adapter.preedit())

        h.finishInput()
        val backA = h.start(key(field = 1, inputType = 1)) { error("restore A") }.session
        assertSame(a, backA)
        assertEquals("가", a.adapter.preedit())
        h.finishInput()
        val backB = h.start(key(field = 2, inputType = 1)) { error("restore B") }.session
        assertSame(b, backB)
        assertEquals("안", b.adapter.preedit())
        h.closeAll()
    }

    @Test
    fun nonRestartingReplacementRetiresOldLayerOnceAndParkKeepsSnapshot() {
        val h = Harness()
        val old = h.start(key(), restarting = false) { newSession() }.session
        type(old, "rk")
        val oldLayer = old.adapter.layerHandle()
        old.adapter.parkMixedWork()
        assertEquals(oldLayer, old.adapter.layerHandle())
        assertTrue(backspace(old))
        assertEquals("ㄱ", old.adapter.preedit())
        type(old, "k")

        // A non-restarting same-key start replaces the active layer; the old
        // adapter is retired and closed exactly once.
        val fresh = h.start(key(), restarting = false) { newSession() }
        assertEquals(StartInputAction.NEW_EDITOR, fresh.action)
        assertEquals(listOf(old), fresh.retired)
        assertTrue(old.adapter.isClosed)
        assertEquals(1, old.closeCount)
        assertNotEquals(oldLayer, fresh.session.adapter.layerHandle())
        assertEquals("", fresh.session.adapter.preedit())
        // double close is a no-op and cannot retire a second time
        old.adapter.close()
        assertEquals(1, old.closeCount)
        h.closeAll()
        assertTrue(fresh.session.adapter.isClosed)
        assertEquals(1, fresh.session.closeCount)
    }
}
