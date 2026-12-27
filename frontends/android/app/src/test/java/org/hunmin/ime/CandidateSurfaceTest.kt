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
import org.junit.Assert.assertNull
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
    fun engineShownMappingIsSingleSourceForChipsAndConfidence() {
        val adapter = HunminAdapter(
            ctx, "dubeolsik", "us-qwerty", "word", candidateSurface = true,
        )
        assertTrue(adapter.prepareContextCandidates("onscreen", "dubeolsik"))
        val ic = RecordingInputConnection()
        adapter.onKey(key('r'), 0, ic)
        adapter.onKey(key('k'), 0, ic)
        assertTrue(adapter.candidateRefresh() > 0)
        val count = adapter.candidateCount()
        assertTrue(count > 0)
        fun shownIndices(): List<Int> = (0 until adapter.candidateShownCount())
            .map { adapter.candidateShownIndex(it) }
        fun assertShownMatchesEngine() {
            val indices = shownIndices()
            assertTrue("engine shown count keeps 1..2 trial rows", indices.size in 1..2)
            assertTrue(indices.all { it in 0 until count })
            val entries = (0 until count).associate { i ->
                i to CandidateEntry(
                    i, adapter.candidateText(i), adapter.candidateKind(i),
                    adapter.candidateCause(i), adapter.candidateFirstError(i),
                    adapter.candidateGuard(i), adapter.candidateScore(i),
                    adapter.candidateMargin(), adapter.candidateFeature(i, "frequency"),
                    adapter.candidateFeature(i, "recent"), adapter.candidateFeature(i, "context"),
                    adapter.candidateFeature(i, "edit_cost"), adapter.candidateFeature(i, "distance0"),
                    language = adapter.candidateLanguage(i),
                    sourceKind = adapter.candidateSourceKind(i),
                    opposite = adapter.candidateOpposite(i),
                )
            }
            val shown = CandidatePresenter.fromEngine(indices, entries) {
                adapter.candidateConfidence(it)
            }
            assertEquals(indices.indices.toList(), shown.map { it.rank })
            assertEquals(indices, shown.map { it.engineIndex })
            assertEquals(indices.map { adapter.candidateText(it) }, shown.map { it.text })
            val enginePct = indices.map {
                val c = adapter.candidateConfidence(it)
                assertTrue("finite engine confidence", c.isFinite() && c in 0.0..100.0)
                CandidatePresenter.confidencePct(c)!!
            }
            assertEquals(enginePct, shown.map { it.confidencePct })
            if (indices.size == 1) assertEquals(listOf(100), enginePct)
            else {
                val want = CandidateConfidence.relativePct(indices.map { adapter.candidateScore(it) })
                assertEquals("engine matches Kotlin confidence vectors", want, enginePct)
            }
        }
        assertShownMatchesEngine()
        // Display options are applied inside the engine's shown mapping; the
        // Kotlin side has no filtering copy.
        assertTrue(adapter.setOption("candidate_show_exact", 1))
        assertTrue(adapter.candidateRefresh() > 0)
        assertShownMatchesEngine()
        assertTrue(adapter.setOption("candidate_shown_max", 1))
        assertTrue(adapter.candidateRefresh() > 0)
        assertEquals(1, adapter.candidateShownCount())
        assertShownMatchesEngine()
        // Android soft strip is tap-only (#482 §5.2 / #308): the digit option is
        // removed and every rank selection binding is zeroed on Android layers.
        assertNull(adapter.getOption("candidate_digit_select"))
        for (r in 0..7) {
            assertEquals(0, adapter.getOption("candidate_select_key_$r"))
            assertEquals(0, adapter.getOption("candidate_select_shift_$r"))
        }
        adapter.setFe24ListState(true, shownIndices().firstOrNull() ?: -1)
        var selected = false
        adapter.onKey(
            key('1'), 0, ic, candidatesOpen = true,
            onCandidateSelect = { selected = true; true },
        )
        assertFalse("digit tap never selects a candidate on Android", selected)
        adapter.close()
    }

    @Test
    fun geometryReservesStableStripWithinHalfDisplay() {
        // portrait 255 + 44 = 299 (LayoutPicker excluded)
        assertEquals(44, KeypadGeometry.stripHeightDp(false, 800, false, true))
        assertEquals(0, KeypadGeometry.stripHeightDp(false, 800, false, false))
        assertEquals(299, KeypadGeometry.keypadHeightDp(false, 800, candidateReady = true))
        // landscape #429: vertical candidate list uses freed horizontal space and
        // reserves 0 vertical height; phone rows 36, grid/keypad 205 <= 205.
        assertEquals(0, KeypadGeometry.stripHeightDp(true, 411, false, true))
        assertEquals(36, KeypadGeometry.rowHeightDp(true, 411, candidateReady = true, split = false))
        assertEquals(205, KeypadGeometry.gridHeightDp(
            KeypadGeometry.rowHeightDp(true, 411, candidateReady = true, split = false)))
        assertEquals(205, KeypadGeometry.keypadHeightDp(
            true, 411, candidateReady = true, split = false, screenWidthDp = 914))
        // readiness does not change a landscape row height
        assertEquals(36, KeypadGeometry.rowHeightDp(true, 411, candidateReady = false, split = false))
        assertEquals(0, KeypadGeometry.stripHeightDp(true, 411, false, false))
        assertEquals(205, KeypadGeometry.keypadHeightDp(
            true, 411, candidateReady = false, split = false, screenWidthDp = 914))
        // tablet split 975x610: strip in the 342 dp centre gap, no vertical
        // charge, rows stay 46; gap slot = 342 - 2*8 = 326 dp.
        assertEquals(0, KeypadGeometry.stripHeightDp(true, 610, true, true))
        assertEquals(46, KeypadGeometry.rowHeightDp(true, 610, candidateReady = true, split = true))
        assertEquals(255, KeypadGeometry.keypadHeightDp(
            true, 610, candidateReady = true, split = true, screenWidthDp = 975))
        assertTrue(KeypadGeometry.keypadHeightDp(
            true, 610, candidateReady = true, split = true, screenWidthDp = 975) <= 305)
        assertTrue(KeypadGeometry.splitCandidateAvailable(975))
        assertEquals(326, KeypadGeometry.splitCandidateWidthDp(975))
        assertEquals(224, KeypadGeometry.splitGapDp(975, EdgeMargin.EIGHT.percent))
        assertEquals(208, KeypadGeometry.splitCandidateWidthDp(975, EdgeMargin.EIGHT.percent))
        assertFalse(KeypadGeometry.splitCandidateAvailable(150))
        assertTrue(KeypadGeometry.unsplitCandidateAvailable(914))
        assertEquals(164, KeypadGeometry.unsplitCandidateWidthDp(914))
        assertEquals(140, KeypadGeometry.unsplitCandidateWidthDp(914, contentWidthDp = 865))
        assertFalse(KeypadGeometry.unsplitCandidateAvailable(250))
        // low headroom no longer hides the landscape side-gutter list
        assertEquals(0, KeypadGeometry.stripHeightDp(true, 320, false, true))
        assertTrue(KeypadGeometry.candidateSurfaceAvailable(
            landscape = true, screenWidthDp = 914, screenHeightDp = 320, ready = true))
    }

    @Test
    fun keypadStripPlacementRotationSplitAccessibilityAndEllipsis() {
        val portrait = CandidateStripModel.placement(
            landscape = false, screenWidthDp = 411, screenHeightDp = 914,
            candidateReady = true, pageActive = true)
        assertEquals(CandidateStripPlacement.Mode.ABOVE_GRID, portrait.mode)
        assertEquals(44, portrait.verticalHeightDp)
        assertFalse(portrait.verticalList)
        assertTrue("strip precedes the key grid in traversal", portrait.stripBeforeKeys)
        assertEquals("single line", 1, portrait.maxLines)
        assertTrue("long word ellipsizes in narrow width", portrait.ellipsizeEnd)
        // Phone landscape now uses the 60% band's right side gutter, vertical.
        val landscape = CandidateStripModel.placement(
            landscape = true, screenWidthDp = 914, screenHeightDp = 411,
            candidateReady = true, pageActive = true)
        assertEquals(CandidateStripPlacement.Mode.SIDE_GUTTER, landscape.mode)
        assertEquals(0, landscape.verticalHeightDp)
        assertEquals(164, landscape.slotWidthDp)
        assertTrue("landscape lists candidates vertically", landscape.verticalList)
        // Actual phone content width after 128 px cutout padding (~865 dp).
        assertEquals(140, CandidateStripModel.placement(
            landscape = true, screenWidthDp = 914, screenHeightDp = 411,
            candidateReady = true, pageActive = true, contentWidthDp = 865).slotWidthDp)
        assertTrue("strip placement only changes on rotation/readiness, not chip show/hide",
            landscape != portrait)
        // Narrow landscape: no usable slot, so unavailable (no refresh).
        assertEquals(CandidateStripPlacement.Mode.NONE, CandidateStripModel.placement(
            landscape = true, screenWidthDp = 250, screenHeightDp = 200,
            candidateReady = true, pageActive = true).mode)
        assertFalse(KeypadGeometry.candidateSurfaceAvailable(
            landscape = true, screenWidthDp = 250, screenHeightDp = 200, ready = true))
        assertTrue(KeypadGeometry.candidateSurfaceAvailable(
            landscape = false, screenWidthDp = 411, screenHeightDp = 914, ready = true))
        assertFalse(KeypadGeometry.candidateSurfaceAvailable(
            landscape = false, screenWidthDp = 411, screenHeightDp = 914, ready = false))
        // Tablet split: vertical list in the wider centre gap, no vertical charge.
        val split = CandidateStripModel.placement(
            landscape = true, screenWidthDp = 975, screenHeightDp = 610,
            candidateReady = true, pageActive = true)
        assertEquals(CandidateStripPlacement.Mode.SPLIT_GAP, split.mode)
        assertEquals(0, split.verticalHeightDp)
        assertEquals(326, split.slotWidthDp)
        assertTrue(split.verticalList)
        assertTrue(KeypadGeometry.candidateSurfaceAvailable(
            landscape = true, screenWidthDp = 975, screenHeightDp = 610, ready = true))
        // A larger KP24 margin shrinks the gap slot, still in the 60% band.
        val splitWideMargin = CandidateStripModel.placement(
            landscape = true, screenWidthDp = 975, screenHeightDp = 610,
            candidateReady = true, pageActive = true, edgePercent = EdgeMargin.EIGHT.percent)
        assertEquals(208, splitWideMargin.slotWidthDp)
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
        // Landscape row height does not depend on candidate readiness (#429).
        assertEquals(46, KeypadGeometry.rowHeightDp(false, 914, candidateReady = true))
        assertEquals(36, KeypadGeometry.rowHeightDp(true, 411, candidateReady = true))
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
        // display policy parameters change the ENGINE shown mapping, not the
        // engine list
        val before = adapter.candidateCount()
        assertTrue(adapter.setOption("candidate_shown_max", 2))
        assertTrue(adapter.setOption("candidate_show_exact", 1))
        assertEquals(before, adapter.candidateCount())
        assertEquals(2, adapter.candidateShownMax())
        assertEquals(1, adapter.candidateShowExact())
        val shownCount = adapter.candidateShownCount()
        assertTrue(shownCount <= 2)
        val shown = (0 until shownCount).map { rank ->
            val ei = adapter.candidateShownIndex(rank)
            assertTrue("engine shown index < count", ei in 0 until before)
            val conf = adapter.candidateConfidence(ei)
            assertTrue("shown confidence finite", conf.isFinite() && conf in 0.0..100.0)
            ShownCandidate(rank, ei, adapter.candidateText(ei), adapter.candidateKind(ei),
                CandidatePresenter.confidencePct(conf))
        }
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
        assertEquals("가나 ", ic.commits.last())
        assertFalse("choose clears the list", adapter.candidateCount() > 0)
        assertFalse(adapter.fe24ListOpen)
        adapter.close()
    }

    @Test
    fun chooseSyllableModeReplacesOnlyHeldRemainderAndEmptySuffixDeliversSpace() {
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
        assertEquals("only the held remainder plus trailing space is delivered", "나 ", ic.commits.last())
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
        assertEquals("empty remainder delivers one trailing space", commits2 + 1, ic2.commits.size)
        assertEquals(" ", ic2.commits.last())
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
        a.onKey(67, 0, ic) // KEYCODE_DEL #509: snapshot pop restores the r state
        assertTrue("restored r state has candidates", a.candidateRefresh() > 0)
        assertEquals("restored typed key log", 1, a.candidateTypedKeyCount())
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
    fun candidatePageActiveIsOnOnlyEnglishAndSecureSuppressed() {
        // Hangul TEXT page: strip remains as before regardless of autoswitch.
        assertTrue(CandidateStripModel.pageActive(true, true, true, false, false))
        assertTrue(CandidateStripModel.pageActive(true, true, true, true, false))
        // English TEXT page: only under autoswitch ON (#482 §5.2/§13 M3).
        assertTrue(CandidateStripModel.pageActive(true, true, false, true, false))
        assertFalse(CandidateStripModel.pageActive(true, true, false, false, false))
        // Secure/PASSWORD/RAW forced-English hint suppresses both pages.
        assertFalse(CandidateStripModel.pageActive(true, true, true, true, true))
        assertFalse(CandidateStripModel.pageActive(true, true, false, true, true))
        // Non-TEXT pages and not-ready data hide the strip.
        assertFalse(CandidateStripModel.pageActive(true, false, true, true, false))
        assertFalse(CandidateStripModel.pageActive(false, true, true, true, false))
    }

    private fun typeWord(adapter: HunminAdapter, ic: RecordingInputConnection, text: String) {
        for (ch in text) adapter.onKey(key(ch), 0, ic)
    }

    private fun findCandidate(adapter: HunminAdapter, text: String): Int {
        for (i in 0 until adapter.candidateCount())
            if (adapter.candidateText(i) == text) return i
        return -1
    }

    /** Wait on the worker's owner notification and drain via the production
     *  owner entry (drainMixedOnOwner), never a test-only native bypass. */
    private fun drainMixedOnOwnerWhenReady(adapter: HunminAdapter, maxMs: Long = 1500L): Boolean {
        val deadline = System.currentTimeMillis() + maxMs
        while (System.currentTimeMillis() <= deadline) {
            if (adapter.drainMixedOnOwner()) return true
            Thread.sleep(2)
        }
        return adapter.drainMixedOnOwner()
    }

    @Test
    fun candidateAxesOppositeLanguagesAndSelectionModeSwitchBothDirections() {
        val shipped = HunminNativeBridge.nativeCtxNew(dataDir.absolutePath)
        assertTrue("shipped data context", shipped != 0L)
        val adapter = HunminAdapter(
            shipped, "dubeolsik", "us-qwerty", "word", candidateSurface = true,
        )
        try {
            assertEquals(1, adapter.setAutoswitch(true))
            assertTrue(adapter.prepareContextCandidates("onscreen", "dubeolsik"))
            val ic = RecordingInputConnection()
            // Hangul layer: opposite Latin command-class candidate (hello is in
            // the committed recognize-latin.bin command table, #482 §4.1).
            typeWord(adapter, ic, "hello")
            assertTrue(adapter.candidateRefresh() > 0)
            val hello = findCandidate(adapter, "hello")
            assertTrue("Hangul layer offers opposite hello", hello >= 0)
            assertEquals("latin", adapter.candidateLanguage(hello))
            assertEquals("command", adapter.candidateSourceKind(hello))
            assertEquals(1, adapter.candidateOpposite(hello))
            val toLatin = adapter.chooseCandidate(hello)
            assertTrue(toLatin != null)
            assertEquals("hello ", toLatin!!.text)
            assertEquals(HUNMIN_LANGUAGE_LATIN, toLatin.judgement)
            assertEquals("choose drains engine judgement", -1, adapter.takeJudgement())
            assertTrue(adapter.toggleLanguage(ic))
            assertFalse("Hangul -> Latin switch", adapter.isHangulLanguage())

            // Latin layer: opposite Korean candidate (dkssud -> 안녕).
            adapter.reset(ic)
            typeWord(adapter, ic, "dkssud")
            assertTrue(adapter.candidateRefresh() > 0)
            val annyeong = findCandidate(adapter, "안녕")
            assertTrue("Latin layer offers opposite 안녕", annyeong >= 0)
            assertEquals("hangul", adapter.candidateLanguage(annyeong))
            assertEquals("lexicon", adapter.candidateSourceKind(annyeong))
            assertEquals(1, adapter.candidateOpposite(annyeong))
            assertEquals(0, adapter.candidateGuard(annyeong) and CandidatePresenter.GUARD_DIST0_FIRST_ENTRY)
            val toHangul = adapter.chooseCandidate(annyeong)
            assertTrue(toHangul != null)
            assertEquals("안녕 ", toHangul!!.text)
            assertEquals(HUNMIN_LANGUAGE_HANGUL, toHangul.judgement)
            assertTrue(adapter.toggleLanguage(ic))
            assertTrue("Latin -> Hangul switch", adapter.isHangulLanguage())

            // Same-language choice leaves no mode judgement.
            adapter.reset(ic)
            assertTrue(adapter.toggleLanguage(ic))
            adapter.reset(ic)
            typeWord(adapter, ic, "helo")
            assertTrue(adapter.candidateRefresh() > 0)
            val typo = findCandidate(adapter, "hello")
            assertTrue("Latin typo hello offered", typo >= 0)
            assertEquals("correction", adapter.candidateKind(typo))
            assertEquals("latin", adapter.candidateLanguage(typo))
            assertEquals(0, adapter.candidateOpposite(typo))
            val same = adapter.chooseCandidate(typo)
            assertTrue(same != null)
            assertEquals(-1, same!!.judgement)
        } finally {
            adapter.close()
            HunminNativeBridge.nativeCtxFree(shipped)
        }
    }

    @Test
    fun readOnlyUserDictionaryLoadsAndFailCapsClosed() {
        val shipped = HunminNativeBridge.nativeCtxNew(dataDir.absolutePath)
        assertTrue(shipped != 0L)
        val dir = File(System.getProperty("java.io.tmpdir"), "hunmin-userdict-${System.nanoTime()}")
        try {
            dir.mkdirs()
            val adapter = HunminAdapter(
                shipped, "dubeolsik", "us-qwerty", "word", candidateSurface = true,
            )
            try {
                assertEquals("missing file is normal", -1,
                    adapter.loadUserWords(File(dir, "missing.txt").absolutePath))
                val words = File(dir, "user-words.txt")
                words.writeText("mycustomword\n", Charsets.UTF_8)
                assertEquals(1, adapter.loadUserWords(words.absolutePath))
                assertEquals(1, adapter.setAutoswitch(true))
                assertTrue(adapter.prepareContextCandidates("onscreen", "dubeolsik"))
                val ic = RecordingInputConnection()
                assertTrue(adapter.toggleLanguage(ic))
                typeWord(adapter, ic, "mycustomwor")
                assertTrue(adapter.candidateRefresh() > 0)
                val idx = findCandidate(adapter, "mycustomword")
                assertTrue("user word offered as completion", idx >= 0)
                assertEquals("latin", adapter.candidateLanguage(idx))
                assertEquals("user", adapter.candidateSourceKind(idx))
                // File cap > 1 MiB fails closed (0), not a user-word load.
                val big = File(dir, "big.txt")
                big.writeBytes(ByteArray(1_048_577) { 'a'.code.toByte() })
                assertEquals(0, adapter.loadUserWords(big.absolutePath))
            } finally {
                adapter.close()
            }
        } finally {
            dir.deleteRecursively()
            HunminNativeBridge.nativeCtxFree(shipped)
        }
    }

    @Test
    fun androidHardwareAndTouchLayersKeepSelectionBindingsUnbound() {
        // #308: all Android layers (touch and hardware) zero every displayed-
        // rank selection binding and its shift; no hardware selection exists.
        val touch = HunminAdapter(ctx, "dubeolsik", "us-qwerty", "word", candidateSurface = true)
        val hardware = HunminAdapter(ctx, "dubeolsik", "us-qwerty", "word", candidateSurface = false)
        try {
            for (adapter in listOf(touch, hardware)) {
                for (r in 0..7) {
                    assertEquals("rank $r key", 0, adapter.getOption("candidate_select_key_$r"))
                    assertEquals("rank $r shift", 0, adapter.getOption("candidate_select_shift_$r"))
                }
                assertNull(adapter.getOption("candidate_digit_select"))
                assertEquals(0, adapter.getOption("candidate_select_key"))
            }
            assertTrue(touch.prepareContextCandidates("onscreen", "dubeolsik"))
            val ic = RecordingInputConnection()
            touch.onKey(key('r'), 0, ic)
            touch.onKey(key('k'), 0, ic)
            assertTrue(touch.candidateRefresh() > 0)
            touch.setFe24ListState(true, 0)
            var callback = false
            touch.onKey(key('q'), 0, ic, candidatesOpen = true,
                onCandidateSelect = { callback = true; true })
            assertFalse("unbound q never selects a candidate", callback)
            touch.onKey(key('1'), 0, ic, candidatesOpen = true,
                onCandidateSelect = { callback = true; true })
            assertFalse("unbound digit never selects a candidate", callback)
        } finally {
            touch.close()
            hardware.close()
        }
    }
    @Test
    fun mixedStemParticleSurfaceTapCommitsWithoutModeSwitch() {
        val shipped = HunminNativeBridge.nativeCtxNew(dataDir.absolutePath)
        assertTrue("shipped data context", shipped != 0L)
        val adapter = HunminAdapter(
            shipped, "dubeolsik", "us-qwerty", "word", candidateSurface = true,
        )
        try {
            assertEquals(1, adapter.setAutoswitch(true))
            assertTrue(adapter.prepareContextCandidates("onscreen", "dubeolsik"))
            val ic = RecordingInputConnection()
            assertTrue(adapter.toggleLanguage(ic))
            var notified = 0
            val defaultNotify = adapter.mixedNotify
            assertNotNull("production mixedNotify assigned by adapter", defaultNotify)
            adapter.mixedNotify = {
                notified++
                defaultNotify!!()
            }
            typeWord(adapter, ic, "godms")
            adapter.candidateRefresh()
            val deadline = System.currentTimeMillis() + 1500L
            while (notified == 0 && System.currentTimeMillis() <= deadline) Thread.sleep(2)
            assertTrue("worker posted owner notification through mixedNotify", notified > 0)
            assertTrue("deferred mixed published on owner path",
                drainMixedOnOwnerWhenReady(adapter))
            val idx = findCandidate(adapter, "go은")
            assertTrue("mixed go은 offered on Android strip", idx >= 0)
            assertEquals("mixed", adapter.candidateSourceKind(idx))
            assertEquals("latin", adapter.candidateLanguage(idx))
            assertEquals(0, adapter.candidateOpposite(idx))
            assertEquals("completion", adapter.candidateKind(idx))
            assertEquals(0, adapter.candidateGuard(idx) and CandidatePresenter.GUARD_DIST0_FIRST_ENTRY)
            // FE25 host precommit failure aborts the publish fail-closed: the
            // committed engine list stays absent and no rows are shown.
            val failingHost = object : HunminAdapter.MixedPublishHost {
                var calls = 0
                override fun precommitMixed(staged: CandidateSnapshot): Boolean {
                    calls++
                    return false
                }
            }
            adapter.candidateSuspend(true)
            assertEquals(0, adapter.candidateRefresh())
            assertEquals(0, adapter.candidateCount())
            adapter.candidateSuspend(false)
            adapter.mixedHost = failingHost
            adapter.candidateRefresh()
            val deadline2 = System.currentTimeMillis() + 1500L
            while (!adapter.isMixedReady() && System.currentTimeMillis() <= deadline2) Thread.sleep(2)
            assertTrue("precommit host consulted on owner thread", adapter.isMixedReady())
            assertFalse("failed precommit aborts commit", adapter.drainMixedOnOwner())
            assertEquals(1, failingHost.calls)
            assertEquals(-1, findCandidate(adapter, "go은"))
            adapter.mixedHost = null
            adapter.candidateRefresh()
            assertTrue("deferred mixed resumes after suspension",
                drainMixedOnOwnerWhenReady(adapter))
            val idx2 = findCandidate(adapter, "go은")
            assertTrue("mixed candidate resumes after suspension", idx2 >= 0)
            val before = ic.commits.size
            val generation = adapter.candidateListGeneration()
            assertTrue(adapter.chooseCandidateDeliverAt(idx2, generation, ic))
            assertEquals(before + 1, ic.commits.size)
            assertEquals("go은 ", ic.commits.last())
            assertFalse("mixed selection leaves Latin active", adapter.isHangulLanguage())
            assertEquals("next key still Latin", -1, adapter.takeJudgement())

            // Android secure/PASSWORD/RAW/!hintForcedEnglish gates hide the
            // mixed candidate strip and suppress lifecycle activity.
            assertTrue(HunminInputMethodService.isSecureEditorInputType(0x81))
            assertTrue(HunminInputMethodService.isSecureEditorInputType(0x91))
            assertTrue(HunminInputMethodService.isSecureEditorInputType(0xe1))
            assertTrue(HunminInputMethodService.isSecureEditorInputType(0x12))
            assertTrue(HunminInputMethodService.isSecureEditorInfo(
                0x01, HunminInputMethodService.FLAG_NO_PERSONALIZED_LEARNING))
            for (hint in listOf(EditorHint.PASSWORD, EditorHint.RAW)) {
                assertTrue(bypassComposition(hint))
                assertFalse("forced-English hint hides mixed strip",
                    CandidateStripModel.pageActive(
                        candidateReady = true, textPage = true, hangulMode = false,
                        autoswitchOn = true,
                        hintForcedEnglish = bypassComposition(hint)))
            }
            assertFalse("!hintForcedEnglish false hides mixed English strip",
                CandidateStripModel.pageActive(
                    candidateReady = true, textPage = true, hangulMode = false,
                    autoswitchOn = true, hintForcedEnglish = true))
            val lc = CandidateLifecycle()
            val gen = lc.beginPrepare()
            assertTrue(lc.applyPrepare(gen, true))
            lc.show(listOf(ShownCandidate(0, 0, "go은", "completion")))
            assertTrue(lc.setSecure(true))
            assertFalse("secure lifecycle hides mixed active", lc.active(true))
            assertFalse("secure lifecycle blocks mixed refresh", lc.canRefresh(true))
            assertTrue(lc.setSecure(false))
            assertTrue(lc.canRefresh(true))

            // Autoswitch OFF presents no mixed candidate/count at all.
            val off = HunminAdapter(
                shipped, "dubeolsik", "us-qwerty", "word", candidateSurface = true,
            )
            try {
                assertEquals(0, off.setAutoswitch(false))
                assertTrue(off.prepareContextCandidates("onscreen", "dubeolsik"))
                val ic2 = RecordingInputConnection()
                off.toggleLanguage(ic2)
                typeWord(off, ic2, "godms")
                assertEquals(0, off.candidateRefresh())
                assertEquals(0, off.candidateCount())
                assertEquals(-1, findCandidate(off, "go은"))
            } finally {
                off.close()
            }
        } finally {
            adapter.close()
            HunminNativeBridge.nativeCtxFree(shipped)
        }
    }

    @Test
    fun chooseAtStaleDisplayEpochFailsAndClearsPriorJudgement() {
        val adapter = HunminAdapter(
            ctx, "dubeolsik", "us-qwerty", "word", candidateSurface = true,
        )
        try {
            assertTrue(adapter.prepareContextCandidates("onscreen", "dubeolsik"))
            val ic = RecordingInputConnection()
            adapter.onKey(key('r'), 0, ic)
            adapter.onKey(key('k'), 0, ic)
            assertTrue(adapter.candidateRefresh() > 0)
            val idx = findCandidate(adapter, "가나")
            assertTrue(idx >= 0)
            val gen = adapter.candidateListGeneration()
            assertTrue(gen > 0L)
            val before = ic.commits.size
            assertNull(adapter.chooseCandidateAt(idx, gen + 12345L))
            assertEquals("stale epoch commits nothing", before, ic.commits.size)
            assertEquals(-1, adapter.takeJudgement())
            val chosen = adapter.chooseCandidateAt(idx, gen)
            assertNotNull(chosen)
            assertEquals("가나 ", chosen!!.text)
            assertTrue(adapter.chooseCandidateDeliverAt(idx, gen + 999L, ic).not())
        } finally {
            adapter.close()
        }
    }

}
