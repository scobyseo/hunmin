/*
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * Tier E1: the Android adapter, against a mocked InputConnection.
 *
 * What this can and cannot prove, stated first because getting it wrong is how
 * a green suite means nothing:
 *
 *   CAN:  that a keycode reaches the right engine character; that the character
 *         reaches the engine; that exactly one commit or flush reaches the
 *         client per keystroke; that a declined key reaches the client; that
 *         CapsLock is handed over as an option; that spoken text bypasses the
 *         jamo pipeline (invariant 5); that the adapter never touches
 *         surrounding text (I9).
 *
 *   CANNOT:  whether the platform routes hardware keys to an IME at all. That
 *         is the service's question, not the engine's, and it is answered by
 *         tier E2 on a device (tools/android-e2e.sh). Nothing here can fail if
 *         the answer is no, which is why E2 exists and is not optional.
 *
 * The engine is REAL here — hunmin_ic_* via JNI — not a stub. A test with a
 * mocked engine would assert that the adapter forwards to a mock, which is the
 * definition of a test that cannot fail. libhunmin.so is a host .so here (the
 * JVM test loads the desktop build), so this tier needs no emulator and no
 * Android runtime; it is fast enough to run on every commit.
 *
 * The golden expectations are read from the repo's tests/golden corpus rather than typed
 * in: the same corpus tier A replays, so a divergence between the Android
 * adapter and the host adapter shows up as a test failure instead of as two
 * subtly different engines.
 */
package org.hunmin.ime

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertTrue
import org.junit.Assume.assumeTrue
import org.junit.Before
import org.junit.Test
import java.io.File

class HunminAdapterTest {

    private var ctx: Long = 0

    private val repoRoot: File by lazy {
        // HUNMIN_REPO_ROOT is set by build.gradle.kts because a Gradle test
        // JVM's working directory is the module dir, and "../../.." from there
        // is not the repo root -- it depends on which module is being built.
        System.getenv("HUNMIN_REPO_ROOT")?.let { File(it) }
            ?: File("../..").canonicalFile
    }

    private val dataDir: File by lazy {
        // The repo's own tables, the same ones tier A and tier E0 replay.
        File(repoRoot, "libhunmin/data").canonicalFile
    }

    @Before
    fun setUp() {
        // Skips (rc 77 in ctest) rather than fails when the host shim was not
        // built: tools/build-host-jni.sh needs a JDK, and CI's linux job may not
        // have one. A missing build step must not read as a passing suite, so
        // the skip is reported as a skip -- see tools/android-unit.sh.
        // Each precondition reports WHICH one failed. An earlier revision had
        // two bare assumeTrue calls and the whole suite reported "skipped" with
        // an empty message, which is how a green Gradle run came to mean
        // nothing at all -- see tools/android-unit.sh.
        val shim = System.getenv("HUNMIN_JNI_LIB")
        assumeTrue(
            "HUNMIN_JNI_LIB is unset or empty; run tools/android-unit.sh, which " +
                "sets it to the host build of the JNI shim (got '$shim')",
            !shim.isNullOrEmpty(),
        )
        assumeTrue(
            "the host JNI shim does not exist at $shim; run tools/build-host-jni.sh",
            File(shim!!).isFile,
        )
        assumeTrue("libhunmin data tables missing at $dataDir", dataDir.isDirectory)
        ctx = HunminNativeBridge.nativeCtxNew(dataDir.absolutePath)
        assertTrue("hunmin_ctx_new found no layout in ${dataDir.absolutePath}", ctx != 0L)
    }

    /** Type [keys] as keycodes through the adapter and return what the client saw. */
    private fun type(vararg keys: Char, layout: String = "sin3-p2"): RecordingInputConnection {
        val (engine, ic) = openType(*keys, layout = layout)
        engine.close()
        return ic
    }

    /**
     * Open an engine, type [keys], and return BOTH sides. The word-buffering
     * contract (issue #75) needs the live engine: a boundary check calls
     * commitWord on the SAME engine that typed, and the old `type()` dropped
     * it behind close().
     */
    private fun openType(vararg keys: Char, layout: String = "sin3-p2"):
            Pair<HunminAdapter, RecordingInputConnection> {
        val ic = RecordingInputConnection()
        val engine = HunminAdapter(ctx, layout)
        assertTrue("layout $layout is not usable", engine.isUsable)
        for (k in keys) engine.typeChar(k, ic)
        return engine to ic
    }

    /** The AOSP keycode for a character, via the adapter's own table. */
    private fun keyCodeOf(ch: Char): Int = press(ch).first

    /** Feed [ch] as a keypress would deliver it, shift bit included. */
    private fun HunminAdapter.typeChar(ch: Char, target: RecordingInputConnection): Boolean {
        val (code, meta) = press(ch)
        return onKey(code, meta, target)
    }

    // AOSP metaState bits, read out of android.jar with javap -constants
    // (2026-10-03, API 35). Hard-coded because android.view.KeyEvent cannot be
    // touched from a plain JVM. An earlier revision of THIS file guessed them and
    // got two of four wrong -- 0x2000 is META_CTRL_RIGHT_ON, not ALT, and 0x10000
    // is META_META_ON, not CapsLock -- which showed up as "Alt is not a chord"
    // and "CapsLock must not be a modifier chord" failing. Cross-check these
    // against android.jar if a modifier test starts failing.
    private val shiftOn get() = 0x00000001     // META_SHIFT_ON          = 1
    private val altOn get() = 0x00000002       // META_ALT_ON            = 2
    private val ctrlOn get() = 0x00001000      // META_CTRL_ON           = 4096
    private val metaOn get() = 0x00010000      // META_META_ON           = 65536
    private val capsOn get() = 0x00100000      // META_CAPS_LOCK_ON      = 1048576

    /**
     * A keypress for [ch], including the shift bit when [ch] is an uppercase
     * letter.
     *
     * Needed because AOSP has no KEYCODE_Q: the same physical key produces 'q'
     * and 'Q' depending on metaState, exactly as on X11. Typing Q therefore means
     * KEYCODE_Q with META_SHIFT_ON, and a test that passed metaState 0 for an
     * uppercase key was asking the adapter for the wrong character.
     */
    private fun press(ch: Char): Pair<Int, Int> {
        val key = HunminKeyRegistry.all().firstOrNull { it.unshifted == ch }
            ?: HunminKeyRegistry.all().firstOrNull { it.shifted == ch }
            ?: error("no AOSP keycode for '$ch' -- the table is missing a layout key")
        val shift = if (key.shifted == ch && ch.isUpperCase()) shiftOn else 0
        return key.keyCode to shift
    }

    // ------------------------------------------------------------ keycodes

    @Test
    fun `every layout key has a keycode`() {
        // The 47 keys libhunmin/data/layouts/*.json reference. If one has no
        // AOSP keycode the adapter would pass it through and the layout would be
        // silently unusable on Android -- a defect no host tier can see.
        val have = HunminKeyRegistry.all().flatMap { listOfNotNull(it.unshifted, it.shifted) }.toSet()
        // Scan the layouts' own "keys" arrays rather than every quoted string in
        // the file: a regex over the whole document picks up JSON syntax and
        // Korean text in compose tables, so the "keys" it reports have nothing
        // to do with the keys a layout uses.
        // meta.json is provenance, not a layout (FE14, issue #292): it has no
        // "keys" object, and scanning it threw "no keys in this layout file".
        // tools/keymap-fixture.py got this exclusion in the same commit that
        // added the file; this parallel scan did not, and was red on master
        // (measured 2026-11-22: baseline 159 tests / 1 failed, this test).
        val need = dataDir.resolve("layouts")
            .listFiles { f -> f.name.endsWith(".json") && f.name != "meta.json" }
            .orEmpty()
            .flatMap { f -> layoutKeysIn(f.readText()) }
            .toSet()
        // A layout file also quotes Hangul names and layout ids; only the ASCII
        // printables and space are keys, so the scan is narrowed to what
        // tools/keymap-fixture.py treats as the key set.
        val missing = (need - have).filter { it.isLetterOrDigit() || it in PUNCT || it == ' ' }
        assertTrue("layout keys with no AOSP keycode: $missing", missing.isEmpty())
        // 47 keys across every layout in libhunmin/data -- the number
        // tools/keymap-fixture.py reports, so a drift here is a drift there.
        // It is 47 distinct CHARACTERS; keycodes number 48 because KEYCODE_DEL
        // carries backspace, which no layout file names.
        assertEquals("the scan found an unexpected number of layout keys", 47, need.size)
    }

    @Test
    fun `keycodes are not ASCII`() {
        // The mistake this file exists to prevent, made once already: AOSP
        // numbers KEYCODE_0 at 7 and KEYCODE_A at 29, so keyCode.toChar() is
        // wrong for every single key. Assert the disagreement explicitly so a
        // future "simplification" back to ASCII fails here.
        val a = HunminKeyRegistry.all().first { it.unshifted == 'a' }
        val zero = HunminKeyRegistry.all().first { it.unshifted == '0' }
        assertEquals("KEYCODE_A", 29, a.keyCode)
        assertEquals("KEYCODE_0", 7, zero.keyCode)
        assertTrue(a.keyCode != 'a'.code)
        assertTrue(zero.keyCode != '0'.code)
    }

    @Test
    fun `shift is data not a modifier`() {
        // The adapter passes the UNSHIFTED base whatever the metaState is:
        // resolving the shifted row is hunmin_ic_process_key's job, and the
        // four-key test below proves the row still composes ('Q' arrives as
        // KEYCODE_Q + META_SHIFT_ON and must reach sin3-p2's symbol tier).
        assertEquals('k', HunminKeyRegistry.engineBase(keyCodeOf('k')))
        // The "Shift is not a chord" assertion moved to tier A's engine-key-rule
        // (issue #128, decision C): the rule is the layer's now. What stays in
        // this suite is the mapping -- base is unshifted under every metaState.
    }

    // The chord RULE moved to tier A's engine-key-rule (issue #128, decision C).
    // What stays in this suite is the adapter's own half: which of Android's
    // metaState flags become the shared chord bit. That is mapping, not rule --
    // and it is what the Android mutation `no-ctrl` plants into, measured
    // 2026-10-25: with the rule retired and no mapping assertion left, dropping
    // Ctrl from the mask survived the whole tier.
    @Test
    fun `ctrl, alt and meta map to the shared chord bit`() {
        assertTrue("META_CTRL_ON must be a chord", HunminKeyRegistry.isModifierChord(ctrlOn))
        assertTrue("META_ALT_ON must be a chord", HunminKeyRegistry.isModifierChord(altOn))
        assertTrue("META_META_ON must be a chord", HunminKeyRegistry.isModifierChord(metaOn))
        assertTrue(HunminKeyRegistry.isModifierChord(ctrlOn or altOn))
        // Shift and CapsLock are the engine's, not the app's.
        assertFalse("Shift selects a layout row", HunminKeyRegistry.isModifierChord(shiftOn))
        assertFalse("CapsLock is the caps option", HunminKeyRegistry.isModifierChord(capsOn))
    }

    @Test
    fun `capslock is not a chord and the base stays unshifted`() {
        // The base is the UNSHIFTED letter under every modifier combination:
        // the bits travel beside it (the shift bit verbatim via isShiftOn,
        // caps as the engine option), so no metaState can change what
        // engineBase returns. Which ROW the engine resolves under
        // CapsLock+Shift is tier A's engine-process-key domain; the caps
        // OPTION path is pinned end-to-end by the sin3-p2-yet test below.
        // The deleted engineChar matrix is where the CapsLock+Shift
        // wrong-case defect shipped.
        val kc = keyCodeOf('k')
        assertEquals('k', HunminKeyRegistry.engineBase(kc))
        assertFalse(HunminKeyRegistry.isShiftOn(0))
        assertFalse(HunminKeyRegistry.isShiftOn(capsOn))
        assertTrue(HunminKeyRegistry.isShiftOn(shiftOn))
        assertTrue(HunminKeyRegistry.isShiftOn(capsOn or shiftOn))
    }

    // ------------------------------------------------------------ composition

    @Test
    fun `a four-key sequence composes through the adapter`() {
        // Measured, not assumed. `kfcQ` on sin3-p2 is the case tier D3 already
        // pins (tests/e2e/cases.tsv), so this is the same expectation reached
        // through the Android key path instead of X11's. It was tempting to use
        // `dkssud` here because it is the famous "한" sequence -- but under
        // sin3-p2 it composes to 곈 with a 디 preedit, and it only becomes 한
        // under dubeolsik. Written down here so the next reader does not have to
        // rediscover it:
        //   $ hunmin-sim --layout sin3-p2 --keys dkssud   -> ㅎ곈, preedit 디
        //   $ hunmin-sim --layout dubeolsik --keys dkssud -> 한
        // hunmin-sim --layout sin3-p2 --keys kfcQ commits 각 and leaves ㅒ in the
        // preedit: Q is the shifted form of q, and uppercase Q in sin3-p2 is a
        // symbol-tier key, not a second consonant.
        val (engine, ic) = openType('k', 'f', 'c', 'Q')
        // Measured (hunmin-sim --layout sin3-p2 --keys kfcQ): the engine
        // commits 각 on Q and leaves ㅒ in flight. Under word-buffering the
        // client sees the WORD 각ㅒ as composing text and NOTHING committed
        // until a boundary; the first boundary delivers the whole word once.
        assertEquals("the word must not commit before a boundary", "", ic.text())
        assertEquals("각ㅒ", ic.composing())
        engine.commitWord(ic)
        assertEquals("각ㅒ", ic.text())
        assertEquals("", ic.composing())
        engine.close()
        // And nothing reached around the engine (I9):
        assertEquals(
            "no surrounding-text access (I9): ${ic.violations}",
            emptyList<String>(), ic.violations,
        )
    }

    @Test
    fun `the layout id decides the output, not the key sequence`() {
        // The same keys, two layouts, two answers -- which is what makes "layouts
        // are data" a claim rather than a slogan. sin3-p2 turns dkssud into 곈;
        // dubeolsik turns it into 한.
        // Same boundary semantics for both layouts. Measured finals:
        //   sin3-p2:    commits "ㅎ"+"곈", final preedit "디" -> word "ㅎ곈디"
        //   dubeolsik:  commits "안",      final preedit "녕" -> word "안녕"
        // (hunmin-sim --data libhunmin/data --layout L --trace --keys dkssud)
        val (s3, sic) = openType('d', 'k', 's', 's', 'u', 'd', layout = "sin3-p2")
        s3.commitWord(sic)
        assertEquals("ㅎ곈디", sic.text())
        s3.close()
        val (du, dic) = openType('d', 'k', 's', 's', 'u', 'd', layout = "dubeolsik")
        du.commitWord(dic)
        assertEquals("안녕", dic.text())
        du.close()
    }

    @Test
    fun `preedit is presented while composing and cleared after`() {
        val ic = RecordingInputConnection()
        val engine = HunminAdapter(ctx, "sin3-p2")
        engine.typeChar('k', ic)
        assertEquals("ㄱ", ic.composings.last())
        engine.typeChar('f', ic)
        assertEquals("가", ic.composings.last())
        // Space is what finishes a syllable in a real layout: the engine declines
        // it, which is how the composition is committed and the preedit cleared.
        // That path (engine declines -> flush -> updatePreedit) is what clears
        // the composing region; flush() on its own only commits.
        engine.onKey(62 /* KEYCODE_SPACE */, 0, ic)
        assertEquals("가", ic.text())
        assertEquals("", ic.composings.last())
        engine.close()
    }

    @Test
    fun `a selection at the end of the composing word keeps the composition`() {
        // Issue #399: a cursor at the composing end is what every key of ours
        // leaves behind, so it must not be mistaken for the user moving away.
        val ic = RecordingInputConnection()
        val engine = HunminAdapter(ctx, "dubeolsik")
        assumeTrue(engine.isUsable)
        engine.typeChar('r', ic)
        engine.typeChar('k', ic)
        assertEquals("가", ic.composing())
        val ended = engine.onSelectionUpdate(ic, 2, 2, 0, 2)
        assertFalse("the cursor is still at the composing end", ended)
        assertEquals("no composing region may be ended", 0, ic.finishedComposing)
        engine.typeChar('s', ic)
        assertEquals("간", ic.composing())
        engine.close()
    }

    @Test
    fun `a cursor moved off the composing word ends it and keeps the text`() {
        // Issue #399: the user taps elsewhere while a syllable is in flight.
        // The engine buffer must be dropped at that point, or the next key
        // re-inserts the old word at the new cursor (a duplicated syllable) or
        // drags the cursor back to the old composing end (the touch "fails").
        val ic = RecordingInputConnection()
        val engine = HunminAdapter(ctx, "dubeolsik")
        assumeTrue(engine.isUsable)
        engine.typeChar('r', ic)
        engine.typeChar('k', ic)
        assertEquals("가", ic.composing())

        val ended = engine.onSelectionUpdate(ic, 0, 0, 0, 2)
        assertTrue("a cursor outside the region ends the composition", ended)
        assertEquals("the client's composing region ends exactly once", 1, ic.finishedComposing)
        assertFalse(engine.isComposing())
        // Ending is not deleting: the typed text stays, as ordinary text.
        assertEquals("가", ic.composings.filter { it.isNotEmpty() }.last())
        assertEquals(emptyList<String>(), ic.commits)
        assertTrue("no surrounding-text access (I9): ${ic.violations}", ic.violations.isEmpty())

        // The next key starts a new composition instead of extending the old.
        engine.typeChar('r', ic)
        assertEquals("ㄱ", ic.composing())
        engine.close()
    }

    @Test
    fun `a cursor inside the composing word ends it too`() {
        // The engine composes at the end of its buffer; a cursor in the middle
        // is a position it cannot describe, so the same ending applies.
        val ic = RecordingInputConnection()
        val engine = HunminAdapter(ctx, "dubeolsik")
        assumeTrue(engine.isUsable)
        engine.typeChar('r', ic)
        engine.typeChar('k', ic)
        assertTrue(engine.onSelectionUpdate(ic, 1, 1, 0, 2))
        assertEquals(1, ic.finishedComposing)
        assertFalse(engine.isComposing())
        engine.close()
    }

    @Test
    fun `a client that never reports a composing region keeps the composition`() {
        // candidatesStart/End = -1 is also what an editor that does not report
        // the region sends on EVERY callback. Abandoning on that would break
        // typing in those editors, so the first unreported callback is ignored
        // and only a region we have seen reported can later go away.
        val ic = RecordingInputConnection()
        val engine = HunminAdapter(ctx, "dubeolsik")
        assumeTrue(engine.isUsable)
        engine.typeChar('r', ic)
        engine.typeChar('k', ic)
        assertFalse(engine.onSelectionUpdate(ic, 0, 0, -1, -1))
        assertEquals(0, ic.finishedComposing)
        assertTrue(engine.isComposing())
        engine.close()
    }

    @Test
    fun `a reported composing region that the editor then drops ends the composition`() {
        // Most editors finish the composing text themselves when the user taps
        // outside, so the callback arrives with no region at all. After one
        // reported region that is a real ending, not an unreporting client.
        val ic = RecordingInputConnection()
        val engine = HunminAdapter(ctx, "dubeolsik")
        assumeTrue(engine.isUsable)
        engine.typeChar('r', ic)
        engine.typeChar('k', ic)
        assertFalse(engine.onSelectionUpdate(ic, 2, 2, 0, 2))
        assertTrue(engine.onSelectionUpdate(ic, 0, 0, -1, -1))
        assertEquals(1, ic.finishedComposing)
        assertFalse(engine.isComposing())
        engine.close()
    }

    @Test
    fun `space is declined by the engine and reaches the client`() {
        // Invariant 3: consumption follows the ENGINE's decision, not the
        // keycode table's. Space composes nothing, so it must pass through --
        // and an IME that ate space would be unusable in every text field.
        val ic = RecordingInputConnection()
        val engine = HunminAdapter(ctx, "sin3-p2")
        engine.typeChar('k', ic)
        val consumed = engine.onKey(62 /* KEYCODE_SPACE */, 0, ic)
        assertFalse("space must not be consumed", consumed)
        engine.close()
    }

    /*
     * --- The 2026-10-11 Hangul/English and Hanja fixes, as invariants ---
     *
     * Three bugs, one shape. Every one of them lost characters the user had
     * already typed, and every one of them was invisible on the build machine:
     *
     *   1. The Hangul/English toggle (한/영 key) did not flush, so the syllable
     *      composing at the moment of the switch vanished into the engine's
     *      buffer and reappeared only after switching back. Fixed by flushing
     *      both engines in toggleHangulEnglish().
     *   2. Alt alone -- delivered as its own ACTION_DOWN before Alt+X for Hanja
     *      -- reached HunminAdapter.onKey, whose isModifierChord path flushes.
     *      The Hanja lookup then found an empty preedit. Fixed by not routing a
     *      bare modifier to the engine at all.
     *   3. The picked Hanja was never committed: OverlayActivity called
     *      setResult(), but an IME is a Service and receives no activity result.
     *      Fixed with an explicit-package broadcast the service commits.
     *
     * The shared property is what tier E1 can state, because flush() and
     * commitExternalText() are adapter-level and the service wiring is tier E2:
     *
     *      whatever interrupts a composition, the composing characters must
     *      reach the client -- either committed, or still composing, but never
     *      neither.
     *
     * Each test below breaks that property in a specific way, so a regression
     * in the flush contract fails here rather than on a device.
     */

    @Test
    fun `a flush during composition commits it instead of dropping it`() {
        // Bug 1's core. The service flushes on a language toggle; if flush did not
        // commit what was composing, the typed syllable would be lost exactly
        // as the user reported. flush() must also clear the preedit, or the
        // stale composition stays on screen over the committed text.
        val ic = RecordingInputConnection()
        val engine = HunminAdapter(ctx, "sin3-p2")
        engine.typeChar('k', ic)
        engine.typeChar('f', ic)
        assertEquals("가", ic.composings.last())

        engine.commitWord(ic)
        assertEquals("the composing syllable must reach the client", "가", ic.text())
        assertEquals("", ic.composings.last())
        engine.close()
    }

    @Test
    fun `reverse Hanja selection replaces only a readable selection`() {
        val ic = RecordingInputConnection()
        val engine = HunminAdapter(ctx, "sin3-p2")
        // FE22 via JNI: 手 -> 수 (one reading) and 根本 -> 근본 (krdict word).
        assertEquals(1, engine.suggestReverse("手"))
        assertEquals("수", engine.suggestText(0))
        assertEquals(1, engine.suggestReverse("根本"))
        assertEquals("근본", engine.suggestText(0))
        assertEquals(0, engine.suggestReverse("not hanja"))

        // A client whose getSelectedText returns null cannot be read: no commit.
        ic.selectionEnabled = true
        ic.selectedText = null
        assertEquals("", engine.selectedText(ic))
        assertFalse(engine.replaceSelection(ic, "수"))
        assertTrue(ic.commits.isEmpty())

        // A client that provides a selection is replaced with the reading.
        ic.selectedText = "水"
        assertEquals("水", engine.selectedText(ic))
        assertTrue(engine.replaceSelection(ic, "수"))
        assertEquals(listOf("수"), ic.commits)
        assertTrue("selection-capable client must not count as an I9 violation: ${ic.violations}",
            ic.violations.isEmpty())
        engine.close()
    }

    @Test
    fun `a Hanja commit replaces the composition, never appends after it`() {
        // Bug 3's core: the Hanja broadcast path commits through commitHanja.
        // If it did not take the in-flight composition first, the Hangul would
        // stay in the preedit and the Hanja would be committed after it --
        // "한恨" instead of "恨". That is what commitExternalText would do,
        // and it is why the Hanja path does not use it (see commitHanja's doc).
        val ic = RecordingInputConnection()
        val engine = HunminAdapter(ctx, "sin3-p2")
        engine.typeChar('k', ic)
        engine.typeChar('f', ic)

        engine.commitHanja(ic, "恨")
        assertEquals("the Hangul must not survive alongside the Hanja", "恨", ic.text())
        assertEquals("", ic.composings.last())
        engine.close()
    }

    @Test
    fun `a partial Hanja selection keeps the remainder composing and cancels in one gesture`() {
        // FE21 (#303): the round is the buffer, candidate 0 is that buffer as
        // Hangul, a selection converts exactly its span, the remainder keeps
        // composing, and cancelling the session restores the original text with
        // nothing delivered. The keys come from tools/jamo-keytable.py.
        val ic = RecordingInputConnection()
        val engine = HunminAdapter(ctx, "sin3-p2")
        for (k in "uemfsidskbcjid") engine.typeChar(k, ic)
        assertEquals("대한민국의", ic.composing())

        assertTrue("no prefix candidates", engine.beginCandidates("대한민국의") >= 2)
        assertTrue("the round must be open for the step control", engine.candidatesOpen())
        assertEquals("candidate 0 is the round's buffer", "대한민국의", engine.suggestText(0))
        assertEquals("the longest match follows it", "大韓民國", engine.suggestText(1))

        // The stepper moves the match shorter and longer again -- before any
        // selection, which is the first round the dialog shows.
        assertTrue(engine.stepCandidates(-1) >= 1)
        assertFalse("Left did not step to a shorter match", engine.suggestText(1) == "大韓民國")
        assertEquals(2, engine.stepCandidates(+1))
        assertEquals("大韓民國", engine.suggestText(1))

        // One round: 大韓民國 converts, 의 keeps composing, the dialog re-opens.
        val next = engine.chooseCandidate(ic, 1)
        assertTrue("the remainder did not re-open a round", next > 0)
        assertEquals("大韓民國의", engine.conversionDisplay())
        // The layer still holds the whole buffer, which is what makes cancel a
        // state drop rather than surrounding-text surgery.
        assertEquals("대한민국의", engine.preedit())
        assertEquals("의", engine.suggestText(0))
        assertTrue(engine.conversionActive())

        // The Hanja key cancels the session: original Hangul back, no commit.
        engine.cancelConversion(ic)
        assertEquals("대한민국의", ic.composing())
        assertEquals("cancel must not deliver anything", "", ic.text())
        assertFalse(engine.conversionActive())

        // A full walk delivers once: the converted prefix plus the remainder.
        assertTrue(engine.beginCandidates("대한민국의") >= 2)
        assertTrue("the match did not re-open", engine.chooseCandidate(ic, 1) > 0)
        assertEquals("choosing row 0 accepts the remainder as typed", 0, engine.chooseCandidate(ic, 0))
        assertEquals("大韓民國의", ic.text())
        assertEquals("", ic.composing())
        engine.close()
    }

    @Test
    fun `a modifier chord does not silently swallow the composition`() {
        // Bug 2's core, at the layer E1 owns. HunminAdapter.onKey flushes on a
        // modifier chord -- correct for the engine, which must not compose
        // Ctrl/Alt -- but the flush must COMMIT, not discard. The service guard
        // (do not route a bare modifier here at all) is tier E2; this asserts
        // the engine half, which is what would have lost the syllable if the
        // guard were the only change and flush were broken.
        val ic = RecordingInputConnection()
        val engine = HunminAdapter(ctx, "sin3-p2")
        engine.typeChar('k', ic)
        engine.typeChar('f', ic)

        engine.onKey(45 /* KEYCODE_X */, altOn, ic)
        assertEquals("a modifier chord must commit, not drop", "가", ic.text())
        engine.close()
    }

    @Test
    fun `backspace edits the pending composition`() {
        // TSF case 11a-c (tsf-candidate-test.cpp), mapped to Android and measured
        // through the shared layer: backspace pops ONE jamo, so 안녕 becomes
        // 안녀, then 안ㄴ, then 안 -- and the buffered word (안) is untouched the
        // whole way. An earlier revision assumed one backspace removes the
        // in-flight SYLLABLE and asserted 안 after the first press; the engine
        // deletes a jamo, and a jamo is what the contract is about.
        val ic = RecordingInputConnection()
        val engine = HunminAdapter(ctx, "dubeolsik")
        for (k in "dkssud") engine.typeChar(k, ic)
        assertEquals("안녕", ic.composing())

        assertTrue("the engine must consume a backspace it can edit",
            engine.onKey(67 /* KEYCODE_DEL */, 0, ic))
        assertEquals("안녀", ic.composing())
        assertTrue(engine.onKey(67 /* KEYCODE_DEL */, 0, ic))
        assertEquals("안ㄴ", ic.composing())
        assertTrue(engine.onKey(67 /* KEYCODE_DEL */, 0, ic))
        assertEquals("the emptied preedit leaves only the buffered word",
            "안", ic.composing())
        assertEquals("an edit inside the engine delivers nothing", emptyList<String>(), ic.commits)
        engine.close()
    }

    @Test
    fun `mode toggle is a boundary that flushes the word`() {
        // TSF case 10 mapped to Android -- and, the day this was made to run, a
        // real defect: the ACTION is the layer's (FE7), so the adapter must ask
        // a TWO-SLOT layer for it. A one-slot adapter refuses by design, which
        // is why the old revision (built with "dubeolsik" alone) never reached
        // the code under test and passed with commitWord as the only route.
        // The layer commits the pending word at the boundary, and the adapter
        // must DELIVER that commit: tsf.cpp's ToggleModeCore and fcitx5's
        // applyJudgement both insert out.commit, and this adapter was dropping
        // it, so a 한/영 press lost the word that was composing.
        val ic = RecordingInputConnection()
        val engine = HunminAdapter(ctx, "dubeolsik", "us-qwerty")
        assumeTrue(engine.isUsable)
        for (k in "dkssud") engine.typeChar(k, ic)
        assertEquals("안녕", ic.composing())
        assertTrue("the pair must own the language action", engine.toggleLanguage(ic))
        assertEquals("the toggle must commit the word", listOf("안녕"), ic.commits)
        assertEquals("the composing region must be cleared by the commit", "", ic.composing())
        engine.close()
    }

    @Test
    fun `backspace deletes the buffered word instead of committing it`() {
        // FE18 2026-12-26 (#509): each consumed key is a snapshot; a BackSpace
        // pops the exact pre-key state (state(P,K,BS) == state(P)) without
        // committing anything. dkssud -> 안녕, then 안녀 -> 안ㄴ -> 안 -> 아
        // -> ㅇ -> empty, and the next BackSpace is declined/passed through.
        val ic = RecordingInputConnection()
        val engine = HunminAdapter(ctx, "dubeolsik")
        for (k in "dkssud") engine.typeChar(k, ic)
        val expected = listOf("안녀", "안ㄴ", "안", "아", "ㅇ", "")
        for ((i, want) in expected.withIndex()) {
            assertTrue("backspace ${i + 1} must be consumed",
                engine.onKey(67 /* KEYCODE_DEL */, 0, ic))
            assertEquals("snapshot pop ${i + 1}", want, ic.composing())
            assertEquals("a snapshot pop delivers nothing",
                emptyList<String>(), ic.commits)
        }
        assertFalse("backspace past the emptied word passes through",
            engine.onKey(67 /* KEYCODE_DEL */, 0, ic))
        assertEquals("a pass-through still delivers no word", emptyList<String>(), ic.commits)
        engine.close()
    }

    @Test
    fun `declined backspace after a space does not re-deliver the previous word`() {
        // #515: the space boundary commits the buffered word; a following
        // declined BackSpace must not read that stale delivered word again
        // before the service forwards the delete to the client.
        val ic = RecordingInputConnection()
        val engine = HunminAdapter(ctx, "dubeolsik")
        for (k in "dkssud") engine.typeChar(k, ic)
        assertFalse("space is declined by the engine",
            engine.onKey(62 /* KEYCODE_SPACE */, 0, ic))
        assertEquals("word delivered at the space boundary", "안녕", ic.text())
        val afterSpace = ic.commits.size
        assertFalse("clean-empty BackSpace is declined",
            engine.onKey(67 /* KEYCODE_DEL */, 0, ic))
        assertEquals("a declined BackSpace must not call commitText again",
            afterSpace, ic.commits.size)
        assertEquals("a declined BackSpace delivers nothing", "", engine.lastDelivered())

        assertFalse("second declined BackSpace is declined too",
            engine.onKey(67 /* KEYCODE_DEL */, 0, ic))
        assertEquals("repeated BackSpace must not repeat the word",
            afterSpace, ic.commits.size)
        engine.close()
    }

    @Test
    fun `backspace on an empty buffer is a no-op`() {
        // Backspace when there is nothing to edit must not insert a character,
        // must not commit, and must not leave the composing region stuck.
        val ic = RecordingInputConnection()
        val engine = HunminAdapter(ctx, "dubeolsik")
        assertFalse("nothing to backspace over", engine.onKey(67 /* KEYCODE_DEL */, 0, ic))
        assertTrue("no commits", ic.commits.isEmpty())
        // composing(), not composings.last(): a no-op means the adapter emitted
        // NO setComposingText at all, so the list is empty and .last() is the
        // IndexOutOfBounds this test used to report. The property under test is
        // that the client's composing region is empty, which is what
        // composing() answers for both an empty list and a cleared one.
        assertEquals("composing region stayed empty", "", ic.composing())
        assertTrue("a no-op must not publish a composing region",
            ic.composings.isEmpty())
        engine.close()
    }

    @Test
    fun `F9 and Escape are not candidate keys here, so they are plain boundaries`() {
        // TSF case 21 (pick a candidate) and its Escape half do NOT map to this
        // adapter, and asserting them is one of the ways this tier read red.
        // F9 has no AOSP keycode at all -- the class header of HunminAdapter
        // says so, and tools/keymap-fixture.py holds it in ANDROID_UNREACHABLE
        // -- and the Hanja list on this platform is an OverlayActivity the
        // service opens from its own binding, so the engine never reports an
        // open candidate window. Both keys are therefore simply unmapped: the
        // layer's BOUNDARY_PASS path, where the word lands once and the key is
        // not consumed. The mapping assertions are the part worth keeping: a
        // candidate feature has to register a base for these keycodes before
        // anything else here could become true.
        assertEquals(null, HunminKeyRegistry.engineBase(63))   // KEYCODE_F9
        assertEquals(null, HunminKeyRegistry.engineBase(111))  // KEYCODE_ESCAPE
        for (code in listOf(63, 111)) {
            val ic = RecordingInputConnection()
            val engine = HunminAdapter(ctx, "sin3-p2")
            engine.typeChar('k', ic)
            engine.typeChar('f', ic)
            assertEquals("가", ic.composing())
            assertFalse("key $code must pass through", engine.onKey(code, 0, ic))
            assertEquals("key $code must deliver the word once", listOf("가"), ic.commits)
            assertEquals("key $code left a composition behind", "", ic.composing())
            engine.close()
        }
    }

    @Test
    fun `enter after a committed word is not consumed`() {
        // Shared edit-key sequence EK6 (tests/e2e/cases-edit.tsv): Enter is not a
        // layout key. On Android the pass-through IS the return value -- false
        // tells the service to hand the key to the platform through
        // super.onKeyDown(), which inserts the newline. The adapter must not
        // also send the key itself, or the newline arrives twice; that is what
        // sentEvents is asserted empty for.
        val ic = RecordingInputConnection()
        val engine = HunminAdapter(ctx, "dubeolsik")
        for (k in "dkssud") engine.typeChar(k, ic)
        engine.commitWord(ic)
        assertEquals("the word must commit first", "안녕", ic.text())
        val commitsBefore = ic.commits.size
        assertFalse("enter must pass through", engine.onKey(66 /* KEYCODE_ENTER */, 0, ic))
        assertEquals("enter must not commit anything of its own",
            commitsBefore, ic.commits.size)
        assertTrue("the adapter must not re-send the key: ${ic.sentEvents}",
            ic.sentEvents.isEmpty())
        engine.close()
    }

    @Test
    fun `enter during composition commits the word and passes through`() {
        // Maintainer's report, 2026-11-07: with a composition in flight, Enter
        // advanced the line and left the buffer untouched. Enter is a boundary
        // key with the same policy as Space (docs/ANDROID-BUFFERING.md rule 2
        // lists space, Enter, punctuation, backspace and unmapped keys), so the
        // word must reach the client FIRST and the key must then be handed to
        // the platform, which inserts the break. Nothing may stay composing.
        val ic = RecordingInputConnection()
        val engine = HunminAdapter(ctx, "dubeolsik")
        for (k in "dkssud") engine.typeChar(k, ic)
        assertEquals("setup: the word is composing", "안녕", ic.composing())
        assertFalse("enter must pass through", engine.onKey(66 /* KEYCODE_ENTER */, 0, ic))
        assertEquals("enter must deliver the word once", listOf("안녕"), ic.commits)
        assertEquals("enter left a composition behind", "", ic.composing())
        assertTrue("the adapter must not re-send the key: ${ic.sentEvents}",
            ic.sentEvents.isEmpty())
        engine.close()
    }

    @Test
    fun `comma after a word commits the word and passes through`() {
        // Shared edit-key sequence EK7: comma is declined punctuation. The word
        // lands before the comma, and the comma itself is the platform's -- the
        // adapter reports it unconsumed rather than committing anything.
        val ic = RecordingInputConnection()
        val engine = HunminAdapter(ctx, "dubeolsik")
        for (k in "dkssud") engine.typeChar(k, ic)
        engine.onKey(62 /* KEYCODE_SPACE */, 0, ic)
        assertEquals("word must commit at space boundary", "안녕", ic.text())
        val commitsBefore = ic.commits.size
        assertFalse("comma must pass through", engine.onKey(55 /* KEYCODE_COMMA */, 0, ic))
        assertEquals("comma must not commit anything of its own",
            commitsBefore, ic.commits.size)
        engine.close()
    }

    @Test
    fun `a two-syllable word composes on the client and commits once at its boundary`() {
        // Invariant 2, the one tier A cannot see. Two commitText calls for one
        // word would mean every word lands twice. DESIGN-FRONTEND.md Part B §4 records
        // that dropping the commit/flush split passes the fcitx5 D1 suite, so
        // this assertion is here for a reason that is not paranoia. Measured:
        // `hunmin-sim --layout dubeolsik --keys dkssud` commits 안 and leaves
        // 녕 in the preedit. Under word-buffering (issue #75) the client is
        // shown "안녕" as ONE composing region for the whole word, commits
        // nothing until the boundary, and the boundary delivers "안녕" once.
        val (engine, ic) = openType('d', 'k', 's', 's', 'u', 'd', layout = "dubeolsik")
        assertEquals("nothing commits while the word is composing", emptyList<String>(), ic.commits)
        assertEquals("the whole word is the client's composing text", "안녕", ic.composing())
        engine.commitWord(ic)
        assertEquals("the boundary commits the word exactly once",
            listOf("안녕"), ic.commits)
        assertEquals("", ic.composing())
        engine.close()
    }

    @Test
    fun `an unmapped key flushes and is not consumed`() {
        val ic = RecordingInputConnection()
        val engine = HunminAdapter(ctx, "sin3-p2")
        engine.typeChar('k', ic)
        val consumed = engine.onKey(9999 /* not a keycode */, 0, ic)
        assertFalse(consumed)
        // The pending composition must have been committed, not dropped.
        assertTrue("pending composition lost: ${ic.commits}", ic.commits.any { it.isNotEmpty() })
        engine.close()
    }

    // ------------------------------------------------------------ invariant 5

    @Test
    fun `external text bypasses the jamo pipeline`() {
        // PLAN.md invariant 5. The whole point: spoken Hangul must NOT be fed to
        // hunmin_ic_process, or it is composed a second time. A spoken "안녕"
        // fed as keystrokes would compose into something else entirely.
        val ic = RecordingInputConnection()
        val engine = HunminAdapter(ctx, "sin3-p2")
        engine.commitExternalText(ic, "안녕하세요")
        assertEquals("안녕하세요", ic.text())
        engine.close()
    }

    @Test
    fun `external text commits in-flight composition first`() {
        // Ordering, not just content: the user typed "가" and then spoke. The
        // result must be "가" then the speech, because that is the order they
        // produced them in.
        val ic = RecordingInputConnection()
        val engine = HunminAdapter(ctx, "sin3-p2")
        engine.typeChar('k', ic)
        engine.typeChar('f', ic)
        engine.commitExternalText(ic, "안녕")
        assertEquals("가안녕", ic.text())
        engine.close()
    }

    @Test
    fun `external text does not disturb later typing`() {
        // The tier state must survive: speaking is not a reset. If it were, the
        // 전처리수식 flags would drop and a real user's next keystroke would
        // compose under the wrong rules.
        val ic = RecordingInputConnection()
        val engine = HunminAdapter(ctx, "sin3-p2")
        engine.commitExternalText(ic, "abc")
        engine.typeChar('k', ic)
        engine.typeChar('f', ic)
        assertEquals("가", ic.composings.last())
        engine.close()
    }

    @Test
    fun `malformed external text is refused rather than committed`() {
        val ic = RecordingInputConnection()
        val engine = HunminAdapter(ctx, "sin3-p2")
        engine.commitExternalText(ic, "\uD800")   // lone surrogate
        assertEquals("malformed text must not reach the client", "", ic.text())
        engine.close()
    }

    // ------------------------------------------------------------ goldens

    @Test
    fun `adapter replays a tier A golden byte-for-byte`() {
        // The cross-platform check. If the Android adapter and the host adapter
        // ever disagree, this is where it shows -- and the expectation is the
        // SAME corpus tier A uses, not a second transcription of it.
        val golden = File(repoRoot, "tests/golden/manual-sin3-p2.jsonl")
        assumeTrue("golden corpus missing", golden.isFile)

        // Parse the tier A format properly rather than with a regex over the
        // whole line. The .jsonl lines are one JSON object each, and a regex
        // that also matched the "meta" lines would silently pick up the case
        // labels as if they were keystrokes -- a test that passes on a
        // misparse is worse than no test. Keys come from the "in"."ch" field
        // and expectations from "commit", which is exactly hunmin-sim's
        // --trace output (docs/trace-spec.md).
        // Split the corpus into CASES, not into one long keystroke stream.
        // Each {"meta":{"case":...}} line opens a case that starts from a fresh
        // engine -- hunmin-sim creates a new hunmin_ic per case, and a trailing
        // preedit never carries into the next one. Concatenating every case's
        // keys into a single ic interleaves them and compares nonsense:
        // case "k" followed by case "kf" would type "kkf" and compose 까, not 가.
        // That was measured, not theorised: an earlier revision of this test
        // reported `expected:<ㅅㄱ> but was:<까과>` for exactly this reason.
        data class Case(val name: String, val keys: MutableList<Char>, val commits: MutableList<String>, var preedit: String = "")

        val cases = mutableListOf<Case>()
        for (line in golden.readLines()) {
            if (line.isBlank()) continue
            val ch = FIELD_CH.find(line)?.groupValues?.get(1)
            if (ch == null || ch.length != 1) {
                // A "meta" line: a case boundary when it names a case.
                val name = FIELD_CASE.find(line)?.groupValues?.get(1)
                if (name != null) cases.add(Case(name, mutableListOf(), mutableListOf()))
                continue
            }
            if (cases.isEmpty()) cases.add(Case("<first>", mutableListOf(), mutableListOf()))
            cases.last().keys.add(ch[0])
            cases.last().commits.add(FIELD_COMMIT.find(line)?.groupValues?.get(1) ?: "")
            cases.last().preedit = FIELD_PREEDIT.find(line)?.groupValues?.get(1) ?: ""
        }
        assertTrue(
            "the golden parse produced no cases -- the field regexes do not " +
                "match this corpus at all, and a zero-case comparison passes " +
                "vacuously",
            cases.isNotEmpty() && cases.any { it.keys.isNotEmpty() },
        )

        // Replay each case into its OWN engine, exactly as hunmin-sim does.
        for (c in cases) {
            if (c.keys.isEmpty()) continue
            val ic = RecordingInputConnection()
            val engine = HunminAdapter(ctx, "sin3-p2")
            for (k in c.keys) engine.typeChar(k, ic)
            // The boundary closes the case the way a real user finishes a word:
            // ONE commitWord at the end. The tier-A corpus records what each
            // keystroke COMMITTED plus the preedit each left; under word-
            // buffering those syllables reach the client at the case's boundary
            // instead of per keystroke, so the comparison is the total text the
            // client eventually saw -- golden committed text joined with the
            // LAST event's preedit -- versus the adapter's end-of-word total.
            engine.commitWord(ic)
            engine.close()

            // The golden is the engine's conjoining-jamo output (issue #239);
            // the adapter is the frontend and delivers modern precomposed
            // syllables, so compare against the NFC form of the golden.
            val expectedTotal = java.text.Normalizer.normalize(
                c.commits.filter { it.isNotEmpty() }.joinToString("") + c.preedit,
                java.text.Normalizer.Form.NFC,
            )
            assertEquals(
                "case '${c.name}' (keys=${c.keys.joinToString("")}) delivered a " +
                    "different word than the tier A golden",
                expectedTotal,
                ic.text(),
            )
            assertEquals(
                "case '${c.name}' touched surrounding text (I9): ${ic.violations}",
                emptyList<String>(), ic.violations,
            )
        }
    }

    // ------------------------------------------------------------ misc

    @Test
    fun `one keystroke yields at most one commit call`() {
        // DESIGN-FRONTEND.md Part B section 5 rule 1: exactly one of commit and flush
        // per keypress.
        //
        // MEASURED LIMITATION, recorded because it is not obvious and it is the
        // same finding as DESIGN-FRONTEND.md Part B section 4's "still open" note for
        // the desktop adapter. Replacing flush() with commit() on the declined
        // path is NOT observable, and tools/android-mutations.sh confirms it:
        // the planted mutation leaves this suite green. The reason is in
        // libhunmin/src/ic.c -- every decline goes through ic_push(), which
        // clears the buffer and calls save_commit() BEFORE returning false
        // (ic.c:149-153). So by the time the adapter chooses a branch, the
        // in-flight syllable is already in the commit buffer and the preedit is
        // already empty. hunmin_ic_commit and hunmin_ic_flush therefore return
        // the same text and leave the same preedit on that path.
        //
        // The `else` is kept because it is the correct call (flush is what a
        // decline MEANS) and because the equivalence is a property of the
        // current engine, not a guarantee: a layout that declined without saving
        // would lose the syllable. Asserting commit COUNT is still worth doing,
        // because it is the property that would break first.
        //
        // The sequence is the one that forces both readers to have something:
        // "dkss" leaves 안 committed and ㄴ in the preedit, then a space makes the
        // engine decline, which is the flush path. Under the mutation the space
        // commits twice.
        val ic = RecordingInputConnection()
        val engine = HunminAdapter(ctx, "dubeolsik")
        engine.typeChar('d', ic)
        engine.typeChar('k', ic)
        engine.typeChar('s', ic)
        assertEquals("nothing commits while the syllable is still forming", 0, ic.commits.size)

        engine.typeChar('s', ic)
        // The fourth key completes 안: the syllable moves into the adapter's
        // word buffer, NOT into the client. It commits with the word.
        assertEquals("a composing key must not commit to the client",
            0, ic.commits.size)
        assertEquals("the whole word is shown composing", "안ㄴ", ic.composing())

        // Now the key the engine DECLINES. Space is the one: it finishes the
        // syllable, which means hunmin_ic_process returns false, which is the
        // only way to reach the else-branch where flush() lives. An earlier
        // revision of this test used space while the preedit was EMPTY, where
        // flush has nothing to emit and the mutation is invisible -- the suite
        // stayed green with the split deleted. The composition has to be live.
        // THE KEY INSIGHT, and the reason this mutation is hard to catch. When
        // the engine declines a key it has ALREADY put the in-flight syllable
        // into the commit buffer -- ic_push() calls save_commit() before
        // returning false (libhunmin/src/ic.c:149-153). So on this path
        // hunmin_ic_commit() and hunmin_ic_flush() return THE SAME TEXT, and the
        // concatenated output is identical either way.
        //
        // What differs is the PREEDIT: hunmin_ic_flush() sets ic->preedit[0]=0
        // before saving (ic.c:646), and hunmin_ic_commit() does not touch the
        // preedit at all. So the only observable consequence of taking the wrong
        // branch is that the composing region is left on screen holding a
        // syllable that has just been committed -- text the user sees twice.
        //
        // This is the same defect DESIGN-FRONTEND.md Part B section 4 records as passing
        // the desktop D1 suite. Asserting the commit COUNT does not catch it;
        // asserting the PREEDIT does.
        val beforeSpace = ic.commits.size
        assertFalse(
            "space must be declined by the engine",
            engine.onKey(62 /* KEYCODE_SPACE */, 0, ic),
        )
        assertEquals(
            "the boundary must add exactly one commitText call; commits are " +
                "${ic.commits}",
            beforeSpace + 1, ic.commits.size,
        )
        assertEquals("안ㄴ", ic.text())
        assertEquals(
            "after a flush the composing region must be EMPTY, not still showing " +
                "a syllable that was just committed",
            "", ic.composings.last(),
        )
        engine.close()
    }

    @Test
    fun `capslock reaches the engine as an option`() {
        // DESIGN-FRONTEND.md Part B section 5 rule 5. Only sin3-p2-yet reads `caps`
        // (SPEC-P2.md), so a test on sin3-p2 asserts nothing and the set_option
        // call can be deleted with the suite still green -- which is exactly
        // what the mutation test found. This one pins the layout to sin3-p2-yet
        // and replays its caps pair from tests/golden/manual-sin3-p2-yet.jsonl.
        val capsOn = capsOn
        val open = RecordingInputConnection()
        val blocked = HunminAdapter(ctx, "sin3-p2-yet")
        blocked.typeChar('k', open)
        assertEquals("ㄱ", open.composings.last())
        blocked.close()

        // The caps pair, straight out of tests/golden/manual-sin3-p2-yet.jsonl
        // case "k/" (caps=1): k composes ㄱ, then / commits ㄱ and composes ㅋ.
        // Taken from the corpus rather than invented, because an earlier
        // revision of this test asserted that caps makes `k` itself into ㅋ --
        // measured, that is false: without the caps option the golden's own
        // case produces ㄱ, so a test written that way would have been testing
        // a behaviour the engine does not have.
        val capped = RecordingInputConnection()
        val e2 = HunminAdapter(ctx, "sin3-p2-yet")
        val (kCode, _) = press('k')
        e2.onKey(kCode, capsOn, capped)      // k with caps held
        assertEquals("ㄱ", capped.composings.last())
        val (slashCode, _) = press('/')
        e2.onKey(slashCode, capsOn, capped)  // / with caps held -> commits ㄱ, composes ㅋ
        // The '/' commits ㄱ into the word buffer; the client's composing text
        // is the buffered word plus the new in-flight syllable.
        assertEquals("ㄱㅋ", capped.composings.last())

        // Issue #112 alignment: the option is fed 1/0 PER EVENT. The old
        // set-1-only feed left ic->caps sticky-on for the ic's lifetime, so
        // the same engine kept resolving the P=1 tier after CapsLock was
        // released. Same adapter, one boundary, then the k/ pair with caps
        // released: the manual golden's caps=0 rows must come back
        // (k -> ㄱ, / -> 고) -- not the caps=1 row (/ composes ㅋ).
        e2.onKey(62 /* KEYCODE_SPACE */, capsOn, capped) // unmapped: word lands, in-flight clears
        val (kCodeOff, _) = press('k')
        e2.onKey(kCodeOff, 0, capped)
        assertEquals("ㄱ", capped.composings.last())
        e2.onKey(slashCode, 0, capped)
        assertEquals("고", capped.composings.last())
        e2.close()
    }

    // ------------------------------------------------------------ picker

    @Test
    fun `every suggested layout can actually be instantiated`() {
        // The list the picker shows comes from hunmin_ctx_layout_supported, and
        // the invariant worth holding is that filtering on it is not
        // decorative: every id offered must produce a usable engine. A row that
        // failed at keystroke time would be worse than not offering it.
        val n = HunminNativeBridge.nativeLayoutCount(ctx)
        var suggested = 0
        for (i in 0 until n) {
            if (!HunminNativeBridge.nativeLayoutSupported(ctx, i)) continue
            val id = HunminNativeBridge.nativeLayoutId(ctx, i)
            val engine = HunminAdapter(ctx, id)
            assertTrue("the picker offers '$id' but it is not usable", engine.isUsable)
            engine.close()
            suggested++
        }
        assertTrue("no layouts offered at all -- the picker would be empty", suggested > 0)
    }

    @Test
    fun `every suggested layout has a Korean label`() {
        // The picker labels rows with hunmin_ctx_layout_name(.., "ko"). An empty
        // label renders as a blank row, so this is a UI defect the engine
        // cannot report on its own -- it returns "" happily.
        val n = HunminNativeBridge.nativeLayoutCount(ctx)
        for (i in 0 until n) {
            if (!HunminNativeBridge.nativeLayoutSupported(ctx, i)) continue
            val id = HunminNativeBridge.nativeLayoutId(ctx, i)
            val ko = HunminNativeBridge.nativeLayoutName(ctx, i, "ko")
            assertTrue("layout '$id' has no Korean name, so its picker row is blank",
                ko.isNotEmpty())
        }
    }

    @Test
    fun `switching layout flushes rather than drops the composition`() {
        // The user's typed text must reach the app even when they switch layout
        // mid-composition. Dropping it would be a data-loss bug and is the one
        // behaviour here that tier E1 can see without a picker UI at all.
        val ic = RecordingInputConnection()
        val engine = HunminAdapter(ctx, "sin3-p2")
        engine.typeChar('k', ic)
        engine.typeChar('f', ic)
        assertEquals("가", ic.composings.last())
        // What HunminInputMethodService.setLayout does, in order.
        engine.commitWord(ic)
        engine.close()
        assertTrue("the composition was lost on the layout switch: ${ic.commits}",
            ic.commits.any { it.contains("가") })
    }

    @Test
    fun `an unknown layout yields an unusable engine rather than a crash`() {
        val engine = HunminAdapter(ctx, "no-such-layout")
        assertFalse(engine.isUsable)
        val ic = RecordingInputConnection()
        // Every key must pass through, not crash on a null handle.
        assertFalse(engine.typeChar('k', ic))
        engine.updatePreedit(ic)
        engine.commitWord(ic)
        engine.commitExternalText(ic, "x")
        engine.close()
    }

@Test
    fun `an arrow key emits no text of its own and only flushes what was composing`() {
        // Issue #39, half 1. Deliberately asserts only what holds under EITHER
        // eventual ruling, because whether the IME should consume Shift+Arrow or
        // pass it through for the editor to extend the selection is not this
        // agent's call. What is not a decision is the text: a cursor key is not
        // a jamo and not a layout row, so it must contribute no commit of its
        // own. It MAY flush an in-flight syllable -- that is the documented
        // unmapped-key path ("an unmapped key flushes and passes through") and
        // is how space reaches the client -- so what is pinned is exactly that:
        // commits grow by precisely the composing text, and the composing
        // region is left empty.
        val ic = RecordingInputConnection()
        val engine = HunminAdapter(ctx, "sin3-p2")
        assumeTrue(engine.isUsable)

        for (keyCode in listOf(21, 22, 19, 20)) { // LEFT RIGHT UP DOWN
            for (meta in listOf(0, 1)) {           // META_SHIFT_ON
                // Start each step with a syllable in flight, so "emits nothing"
                // is a claim about state rather than about an empty buffer.
                engine.typeChar('k', ic)
                val composingBefore = ic.composing()
                assertEquals("test setup: no composition to flush", "ㄱ", composingBefore)
                val committedBefore = ic.text()

                engine.onKey(keyCode, meta, ic)

                assertEquals("arrow $keyCode meta $meta did not flush exactly what was composing",
                    committedBefore + composingBefore, ic.text())
                assertEquals("arrow $keyCode meta $meta left a composition behind",
                    "", ic.composing())
            }
        }
        engine.close()
    }

    @Test
    fun `an arrow keycode is not a layout key`() {
        // Why the test above holds at the mapping layer rather than by accident:
        // an arrow code has no base at all, so the adapter cannot be
        // silently reaching the jamo pipeline with a character that happens to
        // compose to nothing. The base is metaState-independent, so one
        // assertion per keycode covers every modifier combination.
        assertEquals(null, HunminKeyRegistry.engineBase(21))  // LEFT
        assertEquals(null, HunminKeyRegistry.engineBase(22))  // RIGHT
    }

    @Test
    fun `issue 39 shift+arrow over a standing selection publishes no composing region`() {
        // Issue #39's reproduction, stated as the maintainer's: the field holds
        // text, a selection is standing, and Shift+Arrow is used to extend it --
        // and "the selected text tends to be deleted".
        //
        // The mechanism turns out to be the one the issue guessed at, one layer
        // along. Not "the composition rule emits", but updatePreedit's
        // unconditional setComposingText("", 1): an arrow keycode resolves to no
        // base, so the adapter takes the unmapped-key path, which flushes,
        // and the flush ends in updatePreedit. With no composition of ours on
        // screen, setComposingText("", 1) is the editor being told "replace the
        // composing region with nothing" -- and where a selection is standing,
        // that selection is what gets replaced. Hence "with shift", which is how
        // a selection is normally extended.
        //
        // Asserted as the ABSENCE of an emit, which is the property that matters
        // and which holds under either eventual ruling on `consumed`: the adapter
        // must not publish a composing region it does not own, because that is
        // what a selection cannot survive.
        val ic = RecordingInputConnection()
        val engine = HunminAdapter(ctx, "sin3-p2")
        assumeTrue(engine.isUsable)

        val composingsBefore = ic.composings.size
        val commitsBefore = ic.commits.size

        for (keyCode in listOf(21, 22)) {   // LEFT, RIGHT
            engine.onKey(keyCode, 1, ic)     // META_SHIFT_ON
        }

        assertEquals("the adapter published a composing region it does not own",
            composingsBefore, ic.composings.size)
        assertEquals("the adapter committed text on a navigation key",
            commitsBefore, ic.commits.size)
        assertTrue("the adapter must not delete surrounding text (I9): ${ic.violations}",
            ic.violations.none { it.startsWith("deleteSurroundingText") })
        engine.close()
    }

    @Test
    fun `a fresh engine does not tell the client to compose nothing`() {
        // The bug this pins: onStartInput builds an engine and calls
        // updatePreedit immediately. With no composition of our own on screen,
        // setComposingText("", 1) is not a no-op -- it is the editor being told
        // "the composing text is now empty", and with nothing to replace, the
        // character before the cursor goes. Measured on R5KL808WBPN: focusing a
        // field that already had text ate its last character before the user
        // typed anything.
        val engine = HunminAdapter(ctx, "sin3-p2")
        assumeTrue(engine.isUsable)
        val ic = RecordingInputConnection()
        engine.updatePreedit(ic)
        assertEquals(
            "a session with no composition must not emit setComposingText at all",
            emptyList<String>(), ic.composings)
        engine.close()
    }

    @Test
    fun `the language action is the layer's, not the adapter's`() {
        // FE7 (issue #136 ruling): one abstract action, performed by the layer,
        // so this frontend and TSF and fcitx5 cannot disagree about what a mode
        // change is. The pair is what makes it the layer's business -- an
        // adapter built with one slot must REFUSE, because it has nothing to
        // switch to and the caller owns the switch then.
        val pair = HunminAdapter(ctx, "sin3-p2", "us-qwerty")
        assumeTrue(pair.isUsable)
        assertTrue("an adapter with both slots must own the action", pair.ownsLanguageAction)
        assertTrue("the layer is in Hangul before the action", pair.isHangulLanguage())
        assertTrue("the action must be the layer's to perform", pair.toggleLanguage())
        assertFalse("and it must switch the language", pair.isHangulLanguage())
        pair.close()

        val single = HunminAdapter(ctx, "sin3-p2")
        assumeTrue(single.isUsable)
        assertFalse("a one-slot adapter refuses the action", single.toggleLanguage())
        assertFalse("and it reports no pair to own", single.ownsLanguageAction)
        single.close()
    }

    @Test
    fun `a composition IS cleared afterwards, so the client is not left stale`() {
        // The other half: the guard above must not stop the engine from clearing
        // a composition it really did put there, or the last syllable stays on
        // screen forever.
        val engine = HunminAdapter(ctx, "sin3-p2")
        assumeTrue(engine.isUsable)
        val ic = RecordingInputConnection()
        assertTrue(engine.typeChar('k', ic))
        assertEquals("ㄱ", ic.composings.last())
        engine.commitWord(ic)
        assertEquals("the composing region outlived the flush", "", ic.composings.last())
        engine.close()
    }

    @Test
    fun `FE25 live-key seam exposes layer handle, active layout and text keys`() {
        val ic = RecordingInputConnection()
        val pair = HunminAdapter(ctx, "sin3-p2", "us-qwerty")
        assumeTrue(pair.isUsable)
        assertTrue("native layer handle must be visible for provider attach", pair.layerHandle() != 0L)
        assertEquals("sin3-p2", pair.activeLayoutId())
        val seen = mutableListOf<Pair<Int, String>>()
        assertTrue(pair.onKey(
            keyCodeOf('k'), 0, ic,
            onTextKey = { base, layout -> seen.add(base to layout) },
        ))
        assertEquals(listOf('k'.code to "sin3-p2"), seen)
        // Space is a boundary, not a text feed: no live-key callback.
        seen.clear()
        pair.onKey(62 /* KEYCODE_SPACE */, 0, ic) { base, layout -> seen.add(base to layout) }
        assertTrue("boundary/pass keys must not be queued as live text keys", seen.isEmpty())
        // Latin slot reports its own layout and does not queue Hangul keys.
        assertTrue(pair.toggleLanguage())
        assertEquals("us-qwerty", pair.activeLayoutId())
        seen.clear()
        pair.onKey(
            keyCodeOf('k'), 0, ic,
            onTextKey = { base, layout -> seen.add(base to layout) },
        )
        assertTrue("Latin-mode text key must not queue a Hangul live key", seen.isEmpty())
        pair.close()
    }

    private companion object {
        // Anchored to the "in" object so the "meta" lines -- which also carry
        // text -- cannot be mistaken for events.
        // Regex, not Pattern: Kotlin's Regex already exposes matcher/group.
        // NOTE the `\s*` after every colon. The .jsonl goldens are written by
        // json.dumps with default separators -- `{"in": {"ch": "k"}, ...}` --
        // so a regex written as `"ch":"` matches nothing and the test silently
        // compares zero events. It reported 17 skips rather than a failure for
        // exactly that reason.
        val FIELD_CH = Regex(""""in"\s*:\s*\{\s*"ch"\s*:\s*"(.)"""")
        val FIELD_COMMIT = Regex(""""commit"\s*:\s*"(.*?)"""")
        val FIELD_PREEDIT = Regex(""""preedit"\s*:\s*"(.*?)"""")
        val FIELD_CASE = Regex(""""case"\s*:\s*"([^"]*)"""")


        // The "keys" array of a layout file, and only that array. A regex over
        // the whole document finds 48 characters because it also matches the
        // JSON's own quotes and braces; keymap-fixture.py reads the same array
        // through json.loads and reports 47, and the two must agree.
        // Triple-quoted so the backslashes are regex escapes, not Kotlin string
        // escapes. Written as a normal string it became \s (a literal backslash
        // plus 's'), matched nothing, and the key scan reported 0 keys.
        // "keys" is a JSON OBJECT -- {"'": {"shift": ...}, ",": ...} -- not an
        // array, and each value nests three more levels. Two wrong assumptions
        // lived here first: that it was an array (found 0 keys), and then that
        // every quoted single character in it was a key (found 68, because
        // "case", "if" and "then" are strings at depth).
        //
        // So this tracks BRACE DEPTH and only accepts a key at depth 1. That is
        // the smallest thing that is correct without pulling a JSON parser into a
        // unit test, and it is cross-checked against the count
        // tools/keymap-fixture.py derives with json.loads (47 for sin3-p2).
        fun layoutKeysIn(json: String): List<Char> {
            val start = json.indexOf("\"keys\"")
            require(start >= 0) { "no \"keys\" in this layout file" }
            val open = json.indexOf('{', start)
            require(open >= 0) { "\"keys\" has no object body" }

            val keys = mutableListOf<Char>()
            var depth = 0
            var i = open
            while (i < json.length) {
                when (json[i]) {
                    '{' -> depth++
                    '}' -> {
                        depth--
                        if (depth == 0) break
                    }
                    '"' -> {
                        // Read the string, and note whether it is a key: a string
                        // at depth 1 followed by ':' is one.
                        val sb = StringBuilder()
                        var j = i + 1
                        while (j < json.length && json[j] != '"') {
                            if (json[j] == '\\' && j + 1 < json.length) j++
                            sb.append(json[j]); j++
                        }
                        var k = j + 1
                        while (k < json.length && json[k].isWhitespace()) k++
                        if (depth == 1 && k < json.length && json[k] == ':' &&
                            sb.length == 1
                        ) {
                            keys.add(sb[0])
                        }
                        i = j
                    }
                }
                i++
            }
            return keys
        }

        // The punctuation a layout key may be. Used only to narrow the scan:
        // a layout file also quotes JSON syntax and Korean names, and those are
        // not keys.
        const val PUNCT = ",-./;='[]\\\\`"
    }
}
