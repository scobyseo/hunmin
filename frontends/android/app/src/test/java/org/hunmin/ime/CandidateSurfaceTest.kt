/*
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * Tier E1: the Android on-screen candidate surface (#463, FE24/KP27).
 * Pure presenter/geometry decisions plus the real engine through JNI with the
 * redistributable synthetic fixture passed as a second data root.
 */
package org.hunmin.ime

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertTrue
import org.junit.Assume.assumeTrue
import org.junit.Before
import org.junit.Test
import org.json.JSONObject
import java.io.File

class CandidateSurfaceTest {
    private val repoRoot: File by lazy {
        System.getenv("HUNMIN_REPO_ROOT")?.let { File(it) } ?: File("../..").canonicalFile
    }
    private val dataDir: File by lazy { File(repoRoot, "libhunmin/data").canonicalFile }
    private val fixtureRoot: File by lazy {
        File(repoRoot, "libhunmin/tests/fixtures/candidate").canonicalFile
    }
    private val confidenceFixture: File by lazy {
        File(repoRoot, "tests/suggestion/confidence-vectors.json").canonicalFile
    }

    private var ctx: Long = 0

    @Before
    fun setUp() {
        val shim = System.getenv("HUNMIN_JNI_LIB")
        assumeTrue("HUNMIN_JNI_LIB unset; run tools/android-unit.sh", !shim.isNullOrEmpty())
        assumeTrue("host JNI shim missing at $shim", File(shim!!).isFile)
        assumeTrue("data dir missing $dataDir", dataDir.isDirectory)
        assumeTrue("fixture missing $fixtureRoot", fixtureRoot.isDirectory)
        // Fixture first so the committed libhunmin/data/candidate artifact
        // cannot shadow the synthetic candidate fixture this test pins.
        ctx = HunminNativeBridge.nativeCtxNewWithExtra(fixtureRoot.absolutePath, dataDir.absolutePath)
        assertTrue("ctx with fixture root", ctx != 0L)
    }

    private fun key(ch: Char): Int = HunminKeyRegistry.all().first { it.unshifted == ch }.keyCode

    private fun entry(
        index: Int, text: String, guard: Int = 0, kind: String = "completion",
        cause: String = "none", firstError: Int = -1, typed: Int = 2,
        score: Double = -1.0, freq: Double = 0.1, recent: Double = 0.0,
        ctxFeature: Double = 0.2, editCost: Double = 0.0, dist0: Double = 0.0,
    ) = CandidateEntry(index, text, kind, cause, firstError, guard, score, 0.5,
        freq, recent, ctxFeature, editCost, dist0)

    @Test
    fun confidenceFormulaMatchesSharedVectors() {
        assertTrue("confidence fixture missing $confidenceFixture", confidenceFixture.isFile)
        val root = JSONObject(confidenceFixture.readText())
        assertEquals(CandidateConfidence.FORMULA, root.getString("formula"))
        val cases = root.getJSONArray("cases")
        assertTrue(cases.length() >= 8)
        for (i in 0 until cases.length()) {
            val c = cases.getJSONObject(i)
            val name = c.getString("name")
            val scores = c.getJSONArray("scores").let { a ->
                (0 until a.length()).map { a.getDouble(it) }
            }
            val wantSc = c.getJSONArray("sc").let { a ->
                (0 until a.length()).map { a.getInt(it) }
            }
            assertEquals("$name sc", wantSc, scores.map { CandidateConfidence.scoreToSc(it) })
            val wantPct: List<Int>? =
                if (c.isNull("pct")) null
                else c.getJSONArray("pct").let { a ->
                    (0 until a.length()).map { a.getInt(it) }
                }
            assertEquals("$name pct from sc", wantPct,
                CandidateConfidence.relativePctFromSc(wantSc))
            assertEquals("$name pct from scores", wantPct,
                CandidateConfidence.relativePct(scores))
        }
    }

    @Test
    fun presenterSkipsExactByGuardBitAndMapsEngineIndex() {
        val entries = listOf(
            entry(0, "가나", guard = CandidatePresenter.GUARD_DIST0_FIRST_ENTRY),
            entry(1, "가나", guard = 0),       // same text but NOT guarded -> shown
            entry(2, "가다", guard = 0),
            entry(3, "가각", guard = 0),
        )
        val hiddenExact = CandidatePresenter.shown(entries, shownMax = 2, showExact = 0)
        assertEquals(listOf(1, 2), hiddenExact.map { it.engineIndex })
        assertEquals(listOf(0, 1), hiddenExact.map { it.rank })
        val shownExact = CandidatePresenter.shown(entries, shownMax = 2, showExact = 1)
        assertEquals(listOf(0, 1), shownExact.map { it.engineIndex })
        assertEquals(3, CandidatePresenter.effectiveShownMax(8, 3))
        assertEquals(2, CandidatePresenter.effectiveShownMax(2, 4))
        assertEquals(4, CandidatePresenter.shown(entries, 8, 1).size)
        // all-filtered exact-only list is empty, and no index is invented
        val onlyExact = listOf(entry(0, "가", guard = CandidatePresenter.GUARD_DIST0_FIRST_ENTRY))
        assertTrue(CandidatePresenter.shown(onlyExact, 1, 0).isEmpty())
        assertEquals(listOf(0), CandidatePresenter.shown(onlyExact, 1, 1).map { it.engineIndex })
        // confidence is relative among the shown candidates; single shown = 100
        val scored = listOf(entry(0, "가나", score = 0.0), entry(1, "가다", score = -1.0))
        assertEquals(listOf(73, 27), CandidatePresenter.shown(scored, 2, 0).map { it.confidencePct })
        assertEquals(listOf(100), CandidatePresenter.shown(scored.take(1), 2, 0).map { it.confidencePct })
    }

    @Test
    fun geometryReservesStableStripWithinHalfDisplay() {
        // portrait 255 + 44 = 299 (LayoutPicker excluded)
        assertEquals(44, KeypadGeometry.stripHeightDp(false, 800, false, true))
        assertEquals(0, KeypadGeometry.stripHeightDp(false, 800, false, false))
        assertEquals(299, KeypadGeometry.keypadHeightDp(false, 800, candidateReady = true))
        // phone landscape 914x411 ready: strip 30, row 30, grid 175, keypad 205 <= 205
        assertEquals(30, KeypadGeometry.stripHeightDp(true, 411, false, true))
        assertEquals(30, KeypadGeometry.rowHeightDp(true, 411, candidateReady = true, split = false))
        assertEquals(175, KeypadGeometry.gridHeightDp(
            KeypadGeometry.rowHeightDp(true, 411, candidateReady = true, split = false)))
        assertEquals(205, KeypadGeometry.keypadHeightDp(
            true, 411, candidateReady = true, split = false, screenWidthDp = 914))
        // without candidate data: row returns to 36, grid/keypad 205, strip 0
        assertEquals(36, KeypadGeometry.rowHeightDp(true, 411, candidateReady = false, split = false))
        assertEquals(0, KeypadGeometry.stripHeightDp(true, 411, false, false))
        assertEquals(205, KeypadGeometry.keypadHeightDp(
            true, 411, candidateReady = false, split = false, screenWidthDp = 914))
        // tablet split 975x610: strip in gap, no vertical charge, rows stay 46
        assertEquals(0, KeypadGeometry.stripHeightDp(true, 610, true, true))
        assertEquals(46, KeypadGeometry.rowHeightDp(true, 610, candidateReady = true, split = true))
        assertEquals(255, KeypadGeometry.keypadHeightDp(
            true, 610, candidateReady = true, split = true, screenWidthDp = 975))
        assertTrue(KeypadGeometry.keypadHeightDp(
            true, 610, candidateReady = true, split = true, screenWidthDp = 975) <= 305)
        assertTrue(KeypadGeometry.splitCandidateAvailable(975))
        assertEquals(130, KeypadGeometry.splitCandidateWidthDp(975))
        assertFalse(KeypadGeometry.splitCandidateAvailable(411))
        // low headroom hides the unsplit strip instead of breaking KP22
        assertEquals(0, KeypadGeometry.stripHeightDp(true, 320, false, true))
        assertEquals(0, KeypadGeometry.stripHeightDp(true, 359, false, true))
        assertEquals(0, KeypadGeometry.stripHeightDp(true, 409, false, true))
        assertEquals(30, KeypadGeometry.stripHeightDp(true, 410, false, true))
    }

    @Test
    fun keypadStripPlacementRotationSplitAccessibilityAndEllipsis() {
        val portrait = CandidateStripModel.placement(
            landscape = false, screenWidthDp = 411, screenHeightDp = 914,
            candidateReady = true, pageActive = true)
        assertEquals(CandidateStripPlacement.Mode.ABOVE_GRID, portrait.mode)
        assertEquals(44, portrait.verticalHeightDp)
        assertTrue("strip precedes the key grid in traversal", portrait.stripBeforeKeys)
        assertEquals("single line", 1, portrait.maxLines)
        assertTrue("long word ellipsizes in narrow width", portrait.ellipsizeEnd)
        // Phone landscape reserves 30 dp above the grid; rotation recomputes it.
        val landscape = CandidateStripModel.placement(
            landscape = true, screenWidthDp = 914, screenHeightDp = 411,
            candidateReady = true, pageActive = true)
        assertEquals(CandidateStripPlacement.Mode.ABOVE_GRID, landscape.mode)
        assertEquals(30, landscape.verticalHeightDp)
        assertTrue("strip placement only changes on rotation/readiness, not chip show/hide",
            landscape != portrait)
        // Low-headroom unsplit orientation: unavailable (no strip, no refresh).
        assertEquals(CandidateStripPlacement.Mode.NONE, CandidateStripModel.placement(
            landscape = true, screenWidthDp = 914, screenHeightDp = 320,
            candidateReady = true, pageActive = true).mode)
        assertFalse(KeypadGeometry.candidateSurfaceAvailable(
            landscape = true, screenWidthDp = 914, screenHeightDp = 320, ready = true))
        assertTrue(KeypadGeometry.candidateSurfaceAvailable(
            landscape = false, screenWidthDp = 411, screenHeightDp = 914, ready = true))
        assertFalse(KeypadGeometry.candidateSurfaceAvailable(
            landscape = false, screenWidthDp = 411, screenHeightDp = 914, ready = false))
        // Tablet split: chip in the centre gap, no vertical charge, bounded width.
        val split = CandidateStripModel.placement(
            landscape = true, screenWidthDp = 975, screenHeightDp = 610,
            candidateReady = true, pageActive = true)
        assertEquals(CandidateStripPlacement.Mode.SPLIT_GAP, split.mode)
        assertEquals(0, split.verticalHeightDp)
        assertEquals(130, split.slotWidthDp)
        assertTrue(KeypadGeometry.candidateSurfaceAvailable(
            landscape = true, screenWidthDp = 975, screenHeightDp = 610, ready = true))
        // Non-active page/mode hides the strip without changing row geometry.
        assertEquals(CandidateStripPlacement.Mode.NONE, CandidateStripModel.placement(
            landscape = false, screenWidthDp = 411, screenHeightDp = 914,
            candidateReady = true, pageActive = false).mode)
        // Accessibility: full word announced, engine index in view id (not rank).
        assertEquals("org.hunmin.ime:id/candidate:3",
            CandidateStripModel.accessibilityViewId("org.hunmin.ime", 3))
        assertEquals("가나다라마", CandidateStripModel.contentDescription("가나다라마"))
        assertEquals("가나 73%", CandidateStripModel.chipText("가나", 73))
        assertEquals("가나 73%", CandidateStripModel.contentDescription("가나", 73))
        assertEquals("가나", CandidateStripModel.chipText("가나", null))
        // Chip show/hide does not alter row height; readiness does.
        assertEquals(46, KeypadGeometry.rowHeightDp(false, 914, candidateReady = true))
        assertEquals(30, KeypadGeometry.rowHeightDp(true, 411, candidateReady = true))
        assertEquals(36, KeypadGeometry.rowHeightDp(true, 411, candidateReady = false))
    }

    @Test
    fun contextRingClearsAcrossEditorLayers() {
        fun textScore(a: HunminAdapter, text: String): Double {
            for (i in 0 until a.candidateCount())
                if (a.candidateText(i) == text) return a.candidateScore(i)
            error("candidate $text missing from fixture list")
        }
        val a = HunminAdapter(ctx, "dubeolsik", "us-qwerty", "word", candidateSurface = true)
        assertTrue(a.prepareContextCandidates("onscreen", "dubeolsik"))
        val ic = RecordingInputConnection()
        a.onKey(key('r'), 0, ic); a.onKey(key('k'), 0, ic)
        assertTrue(a.candidateRefresh() > 0)
        val baseline = textScore(a, "가나")
        // Boundary commit adds 가 to the context ring; next word scores differ.
        assertEquals("가", a.commitWord(ic))
        a.onKey(key('r'), 0, ic); a.onKey(key('k'), 0, ic)
        assertTrue(a.candidateRefresh() > 0)
        assertTrue("context ring changed the score", textScore(a, "가나") != baseline)
        // FE23 clear on selection abandon/finish: invalidates list and baseline returns.
        a.candidateContextClear()
        assertEquals(0, a.candidateCount())
        assertTrue(a.candidateRefresh() > 0)
        assertEquals(baseline, textScore(a, "가나"), 1e-9)
        // A fresh editor layer starts without the previous editor's context.
        val b = HunminAdapter(ctx, "dubeolsik", "us-qwerty", "word", candidateSurface = true)
        assertTrue(b.prepareContextCandidates("onscreen", "dubeolsik"))
        val ic2 = RecordingInputConnection()
        b.onKey(key('r'), 0, ic2); b.onKey(key('k'), 0, ic2)
        assertTrue(b.candidateRefresh() > 0)
        assertEquals(baseline, textScore(b, "가나"), 1e-9)
        a.close(); b.close()
    }

    @Test
    fun extraCandidateRootOnlyForDebuggableExistingDir() {
        val d = File(System.getProperty("java.io.tmpdir"), "hunmin-extra-${System.nanoTime()}")
        try {
            d.mkdirs()
            assertEquals(null, HunminInputMethodService.extraCandidateRootFor(d, debuggable = false, exists = true))
            assertEquals(null, HunminInputMethodService.extraCandidateRootFor(d, debuggable = true, exists = false))
            assertEquals(File(d, "hunmin-candidate"),
                HunminInputMethodService.extraCandidateRootFor(d, debuggable = true, exists = true))
        } finally {
            d.deleteRecursively()
        }
    }

    @Test
    fun jniContextPrepareAndTouchLayerWiring() {
        val adapter = HunminAdapter(
            ctx, KeypadModel.SOFT_HANGUL_LAYOUT, KeypadModel.SOFT_LATIN_LAYOUT, "word",
            candidateSurface = true,
        )
        assertTrue(adapter.isUsable)
        assertEquals(1, adapter.getOption("candidate_surface"))
        assertEquals(2, adapter.candidateShownMax())
        assertEquals(0, adapter.candidateShowExact())
        assertTrue(adapter.prepareContextCandidates(CandidateSurfaceIds.SURFACE_NAME, CandidateSurfaceIds.LAYOUT_ID))
        assertFalse(adapter.prepareContextCandidates("bogus", CandidateSurfaceIds.LAYOUT_ID))
        val ic = RecordingInputConnection()
        adapter.onKey(key('r'), 0, ic)
        adapter.onKey(key('k'), 0, ic)
        assertTrue("typed 가 composes", adapter.preedit().isNotEmpty())
        assertTrue(adapter.candidateRefresh() > 0)
        assertTrue(adapter.candidateCount() > 0)
        assertTrue(adapter.candidateModelVersion().startsWith("fixture/1"))
        assertTrue(adapter.candidateTypedKeyCount() == 2)
        assertTrue(adapter.candidateText(0).isNotEmpty())
        assertTrue(adapter.candidateScore(0).isFinite())
        assertEquals("completion", adapter.candidateKind(0))
        // display policy parameters change the PRESENTATION, not the engine list
        val entries = (0 until adapter.candidateCount()).map { i ->
            CandidateEntry(
                i, adapter.candidateText(i), adapter.candidateKind(i),
                adapter.candidateCause(i), adapter.candidateFirstError(i),
                adapter.candidateGuard(i), adapter.candidateScore(i),
                adapter.candidateMargin(), adapter.candidateFeature(i, "frequency"),
                adapter.candidateFeature(i, "recent"), adapter.candidateFeature(i, "context"),
                adapter.candidateFeature(i, "edit_cost"), adapter.candidateFeature(i, "distance0"),
            )
        }
        val before = adapter.candidateCount()
        assertTrue(adapter.setOption("candidate_shown_max", 2))
        assertTrue(adapter.setOption("candidate_show_exact", 1))
        assertEquals(before, adapter.candidateCount())
        assertEquals(2, adapter.candidateShownMax())
        assertEquals(1, adapter.candidateShowExact())
        val shown = CandidatePresenter.shown(entries, adapter.candidateShownMax(), adapter.candidateShowExact())
        assertTrue(shown.size <= 2)
        assertTrue(shown.all { it.engineIndex < before })
        adapter.close()
    }

    @Test
    fun chooseWordModeDeliversCandidateOnceAndStaleChangesNothing() {
        val adapter = HunminAdapter(
            ctx, "dubeolsik", "us-qwerty", "word", candidateSurface = true,
        )
        assertTrue(adapter.prepareContextCandidates("onscreen", "dubeolsik"))
        val ic = RecordingInputConnection()
        adapter.onKey(key('r'), 0, ic)
        adapter.onKey(key('k'), 0, ic)
        assertTrue(adapter.candidateRefresh() > 0)
        val n = adapter.candidateCount()
        var target = -1
        for (i in 0 until n) if (adapter.candidateText(i) == "가나") { target = i; break }
        assertTrue("fixture candidate 가나", target >= 0)
        assertFalse("stale choose changes nothing", adapter.chooseCandidateDeliver(99, ic))
        assertTrue("stale choose keeps list", adapter.candidateCount() > 0)
        assertTrue(adapter.chooseCandidateDeliver(target, ic))
        assertEquals("가나", ic.commits.last())
        assertFalse("choose clears the list", adapter.candidateCount() > 0)
        assertFalse(adapter.fe24ListOpen)
        adapter.close()
    }

    @Test
    fun chooseSyllableModeReplacesOnlyHeldRemainderAndEmptySuffixDoesNotCommitEmpty() {
        // dubeolsik syllable mode: 가 delivered, 나 held; choosing 가나 delivers 나 only
        val adapter = HunminAdapter(
            ctx, "dubeolsik", "us-qwerty", "syllable", candidateSurface = true,
        )
        assertTrue(adapter.prepareContextCandidates("onscreen", "dubeolsik"))
        val ic = RecordingInputConnection()
        adapter.onKey(key('r'), 0, ic)
        adapter.onKey(key('k'), 0, ic)
        adapter.onKey(key('s'), 0, ic)
        adapter.onKey(key('k'), 0, ic)
        assertTrue(adapter.candidateRefresh() > 0)
        var gi = -1
        for (i in 0 until adapter.candidateCount())
            if (adapter.candidateText(i) == "가나") { gi = i; break }
        assertTrue(gi >= 0)
        val commitsBefore = ic.commits.size
        assertTrue(adapter.chooseCandidateDeliver(gi, ic))
        assertEquals("only the held remainder is replaced", "나", ic.commits.last())
        assertEquals(commitsBefore + 1, ic.commits.size)
        adapter.close()

        // sin3-p2-basic physical fixture: 가 delivered, ᄂ held; candidate 가 has empty suffix
        val physical = HunminAdapter(
            ctx, "sin3-p2-basic", null, "syllable", candidateSurface = false,
        )
        assertTrue(physical.isUsable)
        physical.setOption("candidate_surface", 0)
        assertTrue(physical.prepareContextCandidates("physical", "sin3-p2-basic"))
        val ic2 = RecordingInputConnection()
        for (ch in "kfh") physical.onKey(key(ch), 0, ic2)
        assertTrue(physical.candidateRefresh() > 0)
        var emptyIdx = -1
        for (i in 0 until physical.candidateCount())
            if (physical.candidateText(i) == "가") { emptyIdx = i; break }
        assertTrue("candidate 가 with empty suffix", emptyIdx >= 0)
        val commits2 = ic2.commits.size
        assertTrue(physical.chooseCandidateDeliver(emptyIdx, ic2))
        assertEquals("valid empty remainder calls no commitText", commits2, ic2.commits.size)
        assertEquals("", ic2.composing())
        physical.close()
    }

    @Test
    fun missingDataBackspaceSuspendAndOptionsFailClosed() {
        // Missing candidate data: libhunmin/data now carries the committed
        // artifact, so stage a layouts+compose root without candidate/.
        val bare = File(System.getProperty("java.io.tmpdir"), "hunmin-nocand-${System.nanoTime()}")
        try {
            bare.mkdirs()
            for (sub in listOf("layouts", "compose")) {
                File(dataDir, sub).copyRecursively(File(bare, sub), overwrite = true)
            }
            val noCand = HunminNativeBridge.nativeCtxNew(bare.absolutePath)
            assertTrue(noCand != 0L)
            val adapter = HunminAdapter(noCand, "dubeolsik", "us-qwerty", "word", candidateSurface = true)
            assertFalse(adapter.prepareContextCandidates("onscreen", "dubeolsik"))
            adapter.onKey(key('r'), 0, RecordingInputConnection())
            assertEquals(0, adapter.candidateRefresh())
            assertEquals(0, adapter.candidateCount())
            adapter.close()
            HunminNativeBridge.nativeCtxFree(noCand)
        } finally {
            bare.deleteRecursively()
        }

        // backspace makes the key log unreliable; suspend clears; context clear works
        val a = HunminAdapter(ctx, "dubeolsik", "us-qwerty", "word", candidateSurface = true)
        assertTrue(a.prepareContextCandidates("onscreen", "dubeolsik"))
        val ic = RecordingInputConnection()
        a.onKey(key('r'), 0, ic)
        a.onKey(key('k'), 0, ic)
        assertTrue(a.candidateRefresh() > 0)
        a.onKey(67, 0, ic) // KEYCODE_DEL: backspace makes the key log unreliable
        assertEquals(0, a.candidateRefresh())
        // fresh word then suspend
        val b = HunminAdapter(ctx, "dubeolsik", "us-qwerty", "word", candidateSurface = true)
        assertTrue(b.prepareContextCandidates("onscreen", "dubeolsik"))
        val ic2 = RecordingInputConnection()
        b.onKey(key('r'), 0, ic2); b.onKey(key('k'), 0, ic2)
        assertTrue(b.candidateRefresh() > 0)
        b.candidateSuspend(true)
        assertEquals(0, b.candidateCount())
        assertEquals(0, b.candidateRefresh())
        b.candidateSuspend(false)
        assertTrue(b.candidateRefresh() > 0)
        b.candidateContextClear()
        assertEquals(0, b.candidateCount())
        b.close()
        a.close()
    }

    @Test
    fun classifierCandidateSelectPathUsesCallbackAndEngineIndex() {
        val adapter = HunminAdapter(ctx, "dubeolsik", "us-qwerty", "word", candidateSurface = true)
        assertTrue(adapter.prepareContextCandidates("onscreen", "dubeolsik"))
        val ic = RecordingInputConnection()
        adapter.onKey(key('r'), 0, ic)
        adapter.onKey(key('k'), 0, ic)
        val selectKey = key('q')
        assertTrue(adapter.setOption("candidate_select_key", 'q'.code))
        assertTrue(adapter.candidateRefresh() > 0)
        adapter.setFe24ListState(true, 0)
        var callback = false
        val handled = adapter.onKey(selectKey, 0, ic, candidatesOpen = true,
            onCandidateSelect = { callback = true; true })
        assertTrue("selection key consumed", handled)
        assertTrue("classifier routed to callback", callback)
        adapter.close()
    }
}
