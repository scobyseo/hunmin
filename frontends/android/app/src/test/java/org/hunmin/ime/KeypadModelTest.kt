/*
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * Tier E1, the soft keypad's decisions (issue #299, TRACK-android-keypads-3).
 *
 * No JNI, no engine, no Android runtime: KeypadModel/KeypadState/KeypadVisibility
 * are pure Kotlin, so every decision the view renders is asserted here on a
 * plain JVM. What this lane proves:
 *
 *  - keycap labels are DERIVED from the real layout files (the same JSON the
 *    engine loads), jamo displayed as compatibility forms, literals unmarked;
 *  - every key of every shipped layout is touch-reachable exactly once in the
 *    generic grid — including sin3-p2, with no per-layout code (FE12);
 *  - the symbol page is the shipped asset verbatim, function ids wired to the
 *    javap-verified AOSP keycodes;
 *  - one-shot shift and the symbol-page return memory (KP9) behave as ruled;
 *  - KP12's visibility table: auto-show only without a physical keyboard.
 *
 * The view itself (pixels, tap dispatch) is tier E2's subject —
 * tools/android-e2e.sh's touch round taps these keycaps on a device.
 */
package org.hunmin.ime

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotEquals
import org.junit.Assert.assertNull
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test
import java.io.File

class KeypadModelTest {

    private val repoRoot: File by lazy {
        System.getenv("HUNMIN_REPO_ROOT")?.let { File(it) } ?: File("../..").canonicalFile
    }
    private val layouts: File by lazy { File(repoRoot, "libhunmin/data/layouts") }
    private val symbolAsset: File by lazy {
        File(repoRoot, "frontends/android/app/src/main/assets/keypad/symbols.json")
    }

    private fun caps(id: String): KeypadKeycaps =
        KeypadKeycaps.parse(File(layouts, "$id.json").readText())

    /** The engine-path key ids of a grid (CHARACTER + DIGIT), in order. */
    private fun characterIds(rows: List<List<KeypadKey>>): List<String> =
        rows.flatten()
            .filter { it.kind == KeypadKey.Kind.CHARACTER || it.kind == KeypadKey.Kind.DIGIT }
            .map { it.id }

    // ------------------------------------------------------------ labels

    @Test
    fun `dubeolsik keycaps are the layout's jamo in display form`() {
        val c = caps("dubeolsik")
        // The layout's raw values are conjoining jamo (q = U+1102); the keycap
        // shows the compatibility form. Derived via NFD, not transcribed.
        assertEquals("ㅂ", c.label("q", shift = false))
        assertEquals("ㅃ", c.label("q", shift = true))
        assertEquals("ㄷ", c.label("e", shift = false))
        assertEquals("ㄸ", c.label("e", shift = true))
        assertEquals("ㅗ", c.label("h", shift = false))
    }

    @Test
    fun `qwerty keycaps are the literal characters, shift is the upper row`() {
        val c = caps("us-qwerty")
        assertEquals("a", c.label("a", shift = false))
        assertEquals("A", c.label("a", shift = true))
        assertEquals("1", c.label("1", shift = false))
        assertEquals("!", c.label("1", shift = true))
        assertEquals("[", c.label("[", shift = false))
        assertEquals("{", c.label("[", shift = true))
    }

    @Test
    fun `display covers every jamo of the Track 3 layouts`() {
        // The NFKD + name-match table must cover dubeolsik, us-qwerty and
        // sin3-p2 fully — a missing entry would render a blank/positional
        // keycap on a device no JVM test can see. The yet/old-Hangul layouts
        // carry rare letters with no compatibility form; those display raw
        // (the fallback), so only "does not throw" is asserted for them.
        fun values(f: File): List<String> {
            val keys = org.json.JSONObject(f.readText()).getJSONObject("keys")
            fun default(v: Any?): String? = when (v) {
                is String -> v
                is org.json.JSONObject -> {
                    val case = v.optJSONObject("case")
                    if (case == null) null else default(case.opt("else")) ?: default(case.opt("then"))
                }
                else -> null
            }
            return keys.keys().asSequence().flatMap { id ->
                val k = keys.getJSONObject(id)
                listOfNotNull(default(k.opt("plain")), default(k.opt("shift")))
            }.toList()
        }
        for (id in listOf("dubeolsik", "us-qwerty", "sin3-p2")) {
            for (value in values(File(layouts, "$id.json"))) {
                if (value.startsWith("=")) continue
                for (ch in value) {
                    if (ch.code in 0x1100..0x11FF) {
                        val shown = KeypadKeycaps.display(ch.toString())
                        assertTrue(
                            "$id: jamo U+${ch.code.toString(16)} has no display form",
                            shown.length == 1 && shown[0].code in 0x3131..0x318E,
                        )
                    }
                }
            }
        }
        // Jongseong specifically: it has NO decomposition (the compat letter
        // decomposes to the choseong), so this pins the name-match pass.
        assertEquals("ㄱ", KeypadKeycaps.display("\u11A8"))
        assertEquals("ㄹ", KeypadKeycaps.display("\u11AF"))
        assertEquals("ㅎ", KeypadKeycaps.display("\u11C2"))
        for (f in layouts.listFiles { f -> f.name.endsWith(".json") && f.name != "meta.json" }.orEmpty()) {
            for (value in values(f)) {
                if (!value.startsWith("=")) KeypadKeycaps.display(value)
            }
        }
    }

    @Test
    fun `a case-primitive key shows its default branch`() {
        // sin3-p2's tier keys are condition-resolved values (SPEC-SCHEMA).
        // The keycap at rest shows what the key types with no tier state:
        // the else branch. Measured from sin3-p2.json: ' plain else-chain ᄐ,
        // ' shift else-chain =/, , plain else-chain =,.
        val c = caps("sin3-p2")
        assertEquals("ㅌ", c.label("'", shift = false))
        assertEquals("/", c.label("'", shift = true))
        assertEquals(",", c.label(",", shift = false))
    }

    // ------------------------------------------------------------ reachability

    @Test
    fun `the dubeolsik grid is the decided picture, key for key`() {
        // KP13: the mockup HTML is the decided UI. The 두벌식 screen is the
        // picture's number row + 10/9/7 letter rows + ⇧/⌫ + the bottom row —
        // every dubeolsik key reachable exactly once, nothing extra.
        val c = caps("dubeolsik")
        val rows = KeypadModel.textRows(c, shift = false)
        val ids = characterIds(rows)
        for (id in c.ids) assertEquals("key '$id' reachable exactly once", 1, ids.count { it == id })
        for (d in '0'..'9') assertTrue("digit $d", d.toString() in ids)
        assertTrue("," in ids && "." in ids)
        assertEquals("five rows, as the picture draws", 5, rows.size)
        assertEquals("number row: 10 digits", 10, rows[0].size)
        assertTrue(rows[0].all { it.kind == KeypadKey.Kind.DIGIT })
        assertEquals(listOf(10, 9, 7), rows.drop(1).take(3).map { r -> r.count { it.kind == KeypadKey.Kind.CHARACTER } })
        // ⇧ leads the third row, ⌫ trails it (KP2, the picture).
        assertEquals(KeypadKey.Kind.SHIFT, rows[3].first().kind)
        assertEquals("backspace", rows[3].last().id)
        // The bottom row, in the picture's order.
        assertEquals(
            listOf("language-toggle", "symbols-page", ",", "space", ".", "enter"),
            rows[4].map { it.id },
        )
        // The picture's hints and sublabels.
        assertEquals("!", rows[0].first { it.id == "1" }.hint)
        assertEquals(")", rows[0].first { it.id == "0" }.hint)
        assertEquals("⇪", rows[3].first().hint)
        assertEquals("?", rows[4].first { it.id == "," }.hint)
        assertEquals("\"", rows[4].first { it.id == "." }.hint)
        assertEquals("ㅃ", rows[1].first { it.id == "q" }.sub)
        assertEquals("ㅖ", rows[1].first { it.id == "p" }.sub)
        assertNull("ㅛ has no shifted form, no sublabel", rows[1].first { it.id == "y" }.sub)
    }

    @Test
    fun `the qwerty grid is the picture and its punctuation lives on the symbol page`() {
        // KP13: the English screen is the picture's 10/9/7 letter rows — no
        // extension cells. us-qwerty's 32 punctuation keys are KP1 Tier 1,
        // reachable on the symbol page (the picture's 기호 mode), not the grid.
        val c = caps("us-qwerty")
        val rows = KeypadModel.textRows(c, shift = false)
        val ids = characterIds(rows)
        val letters = c.ids.filter { it[0].isLetter() }
        assertEquals(26, letters.size)
        for (id in letters) assertEquals("letter '$id' reachable exactly once", 1, ids.count { it == id })
        assertEquals(1, ids.count { it == "," })
        assertEquals(1, ids.count { it == "." })
        // No extension cells: the picture's rows carry letters and digits only.
        assertTrue("no [ ] \\ ; ' / ` - = cells in the picture's grid",
            ids.none { it in listOf("[", "]", "\\", ";", "'", "/", "`", "-", "=") })
        // Every punctuation key the grid omits is on the symbol page.
        val screen = SymbolScreen.parse(symbolAsset.readText())
        val omitted = c.ids - ids.toSet()
        assertTrue("omitted keys are exactly the symbol page's inventory: $omitted",
            omitted.all { it in screen.symbols })
        // The English screen draws no shifted-letter sublabels (the picture).
        assertNull(rows[2].first { it.id == "a" }.sub)
    }

    @Test
    fun `sin3-p2 draws the picture geometry and its extra keys are a recorded consequence`() {
        // KP13 fixes the geometry to the picture (두벌식/QWERTY form). sin3-p2's
        // letter keys draw at their positions; its punctuation keys fall outside
        // the picture's cells and are NOT touch-reachable through this geometry.
        // That is the decided picture's consequence, recorded in SPEC KP13 —
        // not a licence to add extension cells back (the overturned deviation).
        val c = caps("sin3-p2")
        val rows = KeypadModel.textRows(c, shift = false)
        val ids = characterIds(rows)
        val letters = c.ids.filter { it[0].isLetter() }
        for (id in letters) assertEquals("letter '$id' reachable exactly once", 1, ids.count { it == id })
        assertEquals(listOf(10, 9, 7), rows.drop(1).take(3).map { r -> r.count { it.kind == KeypadKey.Kind.CHARACTER } })
        assertTrue("sin3-p2's punctuation is outside the picture's cells",
            (c.ids - ids.toSet()).containsAll(listOf(";", "'", "[", "]")))
        // , . still drawn in the bottom row (KP4): they ARE layout keys here.
        assertTrue("," in ids && "." in ids)
    }

    @Test
    fun `shift changes labels, not positions`() {
        val c = caps("dubeolsik")
        val plain = KeypadModel.textRows(c, shift = false)
        val shifted = KeypadModel.textRows(c, shift = true)
        assertEquals(plain.map { r -> r.map { it.id } }, shifted.map { r -> r.map { it.id } })
        assertEquals("ㅃ", shifted.flatten().first { it.id == "q" }.label)
    }

    // ------------------------------------------------------------ keycodes

    @Test
    fun `character keycodes are the registry's, not a second table`() {
        for (id in listOf("a", "z", "0", "9", ",", ".", ";", "'", "[", "]", "\\", "`", "-", "=", "/")) {
            val want = HunminKeyRegistry.all().first { it.unshifted == id[0] }.keyCode
            assertEquals("keycode for '$id'", want, KeypadModel.keyCodeFor(id))
        }
    }

    @Test
    fun `function keycodes are the javap-verified AOSP constants`() {
        // javap -constants against android.jar (API 35, 2026-11-22).
        assertEquals(61, KeypadModel.functionKeyCode("tab"))
        assertEquals(122, KeypadModel.functionKeyCode("home"))
        assertEquals(92, KeypadModel.functionKeyCode("page-up"))
        assertEquals(93, KeypadModel.functionKeyCode("page-down"))
        assertEquals(123, KeypadModel.functionKeyCode("end"))
        assertEquals(67, KeypadModel.functionKeyCode("backspace"))
        assertEquals(21, KeypadModel.functionKeyCode("left"))
        assertEquals(19, KeypadModel.functionKeyCode("up"))
        assertEquals(20, KeypadModel.functionKeyCode("down"))
        assertEquals(22, KeypadModel.functionKeyCode("right"))
        assertEquals(62, KeypadModel.functionKeyCode("space"))
        assertEquals(66, KeypadModel.functionKeyCode("enter"))
        // 한/영 is a mode action, not a key event.
        assertNull(KeypadModel.functionKeyCode("language-toggle"))
    }

    @Test
    fun `the shift bit agrees with the registry's own reader`() {
        // One vocabulary: the bit the keypad arms is the bit the adapter reads.
        assertTrue(HunminKeyRegistry.isShiftOn(KeypadModel.META_SHIFT_ON))
        assertFalse(HunminKeyRegistry.isShiftOn(0))
    }

    @Test
    fun `key kinds carry keycodes exactly when they are key events`() {
        val rows = KeypadModel.textRows(caps("us-qwerty"), shift = false) +
            KeypadModel.symbolRows(SymbolScreen.parse(symbolAsset.readText()))
        for (key in rows.flatten()) {
            when (key.kind) {
                KeypadKey.Kind.CHARACTER, KeypadKey.Kind.DIGIT, KeypadKey.Kind.FUNCTION ->
                    assertTrue("${key.id} is a key event", key.keyCode >= 0)
                KeypadKey.Kind.SHIFT, KeypadKey.Kind.MODE,
                KeypadKey.Kind.SYMBOLS_PAGE, KeypadKey.Kind.SYMBOL ->
                    assertEquals("${key.id} is not a key event", -1, key.keyCode)
            }
        }
    }

    // ------------------------------------------------------------ symbol page

    @Test
    fun `the symbol page is the shipped asset verbatim`() {
        val screen = SymbolScreen.parse(symbolAsset.readText())
        val rows = KeypadModel.symbolRows(screen)
        assertEquals(screen.rows.map { it.keys }, rows.map { r -> r.map { it.id } })
        // Symbol keys are direct commits (KP11); the nav row is key events;
        // 한/영 is the return action (KP9).
        val symbols = rows.flatten().filter { it.kind == KeypadKey.Kind.SYMBOL }
        assertEquals(32, symbols.size)
        val mode = rows.flatten().filter { it.kind == KeypadKey.Kind.MODE }
        assertEquals(listOf("language-toggle"), mode.map { it.id })
        // KP6: no shift on the symbol page.
        assertTrue(rows.flatten().none { it.kind == KeypadKey.Kind.SHIFT })
    }

    // ------------------------------------------------------------ KP20 / KP21 / KP22 (#296)

    @Test
    fun `the numeric pad is the #333 inventory, directly committed`() {
        val screen = SymbolScreen.parse(File(repoRoot,
            "frontends/android/app/src/main/assets/keypad/numeric.json").readText())
        val rows = KeypadModel.numericRows(screen)
        assertEquals(screen.rows.map { it.keys }, rows.map { r -> r.map { it.id } })
        val symbols = rows.flatten().filter { it.kind == KeypadKey.Kind.SYMBOL }
        // digits 0-9 + the five math symbols + the eight delimiters.
        assertEquals(23, symbols.size)
        assertEquals(
            setOf("+", "-", "*", "/", "=", ",", ".", ":", ";", "(", ")", "[", "]"),
            symbols.map { it.id }.toSet() - ('0'..'9').map { it.toString() }.toSet(),
        )
        // No composing: a numeric key is a direct commit, not an engine key.
        assertTrue(symbols.none { it.keyCode >= 0 })
        // The mode-key slot survives (KP9) to return to the text keypad.
        assertEquals(listOf("language-toggle"),
            rows.flatten().filter { it.kind == KeypadKey.Kind.MODE }.map { it.id })
    }

    @Test
    fun `the numeric pad remembers the mode to restore`() {
        val s = KeypadState()
        s.enterNumeric(hangulMode = false)
        assertEquals(KeypadState.Page.NUMERIC, s.page)
        assertFalse("KP9: return the original mode, not a toggle", s.returnToText())
        assertEquals(KeypadState.Page.TEXT, s.page)
        s.enterNumeric(hangulMode = true)
        s.modeChanged(hangulMode = false)
        assertEquals("a mode drift invalidates the return memory", KeypadState.Page.TEXT, s.page)
    }

    @Test
    fun `test ids name identities, not labels`() {
        // The identity is what the device tier selects a keycap by. It is NOT
        // the announced name: the view puts it on the node's view-id resource
        // name, which a screen reader never speaks, and puts the label / action
        // name in the contentDescription. (Upstream's KP18 is the kaomoji page;
        // this requirement is renumbered — see docs/SPEC-ANDROID-KEYPAD.md.)
        val rows = KeypadModel.textRows(caps("dubeolsik"), shift = false)
        val q = rows.flatten().first { it.id == "q" }
        assertEquals("key:q", q.testId)
        assertEquals("ㅂ", q.label)
        val symbol = KeypadModel.symbolRows(SymbolScreen.parse(symbolAsset.readText()))
            .flatten().first { it.kind == KeypadKey.Kind.SYMBOL }
        assertEquals("symbol:${symbol.id}", symbol.testId)
    }

    @Test
    fun `every functional key has an identity that is not its label`() {
        // KP20's premise, pinned without a view: the identity tokens are
        // machine strings (`fn:space`), so announcing them is the defect
        // #296 fixes. A functional key's label is a glyph or a word, never
        // equal to the id — the view must therefore build its own name.
        val rows = KeypadModel.textRows(caps("dubeolsik"), shift = false)
        val functional = rows.flatten().filter {
            it.kind == KeypadKey.Kind.FUNCTION || it.kind == KeypadKey.Kind.SHIFT ||
                it.kind == KeypadKey.Kind.MODE || it.kind == KeypadKey.Kind.SYMBOLS_PAGE
        }
        assertTrue("the picture has functional keys", functional.isNotEmpty())
        for (key in functional) {
            assertTrue("${key.id} has an identity", key.testId.isNotEmpty())
            assertNotEquals("${key.id} announces its identity", key.id, key.testId)
            assertTrue(
                "${key.id} identity is machine-shaped",
                key.testId.startsWith("fn:") || key.testId.startsWith("key:"),
            )
        }
    }

    @Test
    fun `landscape rows keep the grid within half the display`() {
        // KP22. Measured AVD 2026-11-23: 411 dp of landscape height, 5 rows of
        // 46 dp + gaps = 250 dp, i.e. 61% of the display — the editor above the
        // keyboard is squeezed. The rule: at most MAX_SCREEN_FRACTION.
        val gridDp = { h: Int -> KeypadGeometry.ROWS * h + KeypadGeometry.ROW_GAP_DP * KeypadGeometry.ROWS }
        for (screen in listOf(411, 480, 640, 914)) {
            val h = KeypadGeometry.rowHeightDp(landscape = true, screenHeightDp = screen)
            assertTrue("row height $h on ${screen}dp is usable", h >= KeypadGeometry.MIN_ROW_DP)
            assertTrue(
                "grid ${gridDp(h)}dp on ${screen}dp stays within half",
                gridDp(h) <= screen * KeypadGeometry.MAX_SCREEN_FRACTION,
            )
        }
        // Portrait is the picture's 46 dp, whatever the height.
        for (screen in listOf(411, 914)) {
            assertEquals(46, KeypadGeometry.rowHeightDp(landscape = false, screenHeightDp = screen))
        }
        // The floor wins over the share on a screen too short for both: a row
        // below MIN_ROW_DP stops being a touch target, and the target wins.
        val tiny = 240
        val h = KeypadGeometry.rowHeightDp(landscape = true, screenHeightDp = tiny)
        assertEquals(KeypadGeometry.MIN_ROW_DP, h)
    }

    // ------------------------------------------------------------ KP23 split (#296)

    @Test
    fun `only a tablet-class landscape display splits`() {
        // KP23: landscape only (the maintainer's words name landscape), and only
        // where the SHORT side is tablet-sized (Android's sw600dp breakpoint).
        // Measured 2026-11-26: Gboard on this AVD does NOT split on a
        // 975x610 dp landscape display, so its trigger is not a width — ours is
        // the platform's tablet class, which is also what "매우 큰 장치" means.
        assertTrue("a 975x610 dp tablet in landscape",
            KeypadGeometry.shouldSplit(landscape = true, shortSideDp = 610))
        assertTrue(KeypadGeometry.shouldSplit(landscape = true, shortSideDp = 600))
        assertFalse("a phone in landscape (411 dp short side) must not split",
            KeypadGeometry.shouldSplit(landscape = true, shortSideDp = 411))
        assertFalse("one dp under the breakpoint",
            KeypadGeometry.shouldSplit(landscape = true, shortSideDp = 599))
        assertFalse("portrait never splits, however wide the short side",
            KeypadGeometry.shouldSplit(landscape = false, shortSideDp = 1200))
    }

    @Test
    fun `the landscape key band is 60 percent of the display width`() {
        // Maintainer direction 2026-12-24 (#429, verbatim): "가로모드에서 키가
        // 보이는 영역이 너무 커. 전체 폭의 60%를 사용하는 게 좋을 것 같아."
        // Applies to every landscape; portrait stays the KP13 picture.
        assertEquals(60, KeypadGeometry.LANDSCAPE_KEY_AREA_PERCENT)
        assertEquals(585, KeypadGeometry.landscapeKeyAreaWidthDp(975))
        assertEquals(548, KeypadGeometry.landscapeKeyAreaWidthDp(914))
        assertEquals(360, KeypadGeometry.landscapeKeyAreaWidthDp(600))
        // Split: KP24's palm margin stays at the edge and the centre gap
        // absorbs everything left after the 60% visible key area and the two
        // halves' outer key margins (ROW_GAP_DP each).
        assertEquals(342, KeypadGeometry.splitGapDp(975))
        assertEquals(206, KeypadGeometry.splitGapDp(600))
        // A user-chosen larger palm margin shrinks the gap so keys stay 60%.
        assertEquals(224, KeypadGeometry.splitGapDp(975, EdgeMargin.EIGHT.percent))
        for (width in listOf(600, 800, 914, 1024, 1280)) {
            val inset = KeypadGeometry.edgeInsetDp(EdgeMargin.DEFAULT.percent, width)
            val keyArea = KeypadGeometry.landscapeKeyAreaWidthDp(width)
            assertEquals("the split halves share the 60% band on $width dp",
                width - 2 * inset - KeypadGeometry.splitGapDp(width),
                keyArea + 2 * KeypadGeometry.ROW_GAP_DP)
            assertTrue("a $width dp display leaves a half of ${keyArea / 2} dp",
                keyArea / 2 >= 180)
        }
        // Unsplit phone landscape: same 60% band, centred; the side gutter
        // absorbs the rest (20% per side by default) and holds the vertical
        // candidate list. KP24's setting remains the margin mechanism.
        assertEquals(180, KeypadGeometry.landscapeSideGutterDp(914))
        val visibleUnsplit = 914 - 2 * KeypadGeometry.landscapeSideGutterDp(914) -
            KeypadGeometry.ROW_GAP_DP
        assertTrue("visible key span is 60% within a dp of rounding",
            kotlin.math.abs(visibleUnsplit - 548) <= 1)
        // Actual content width after 128 px cutout padding (~865 dp) keeps the
        // 60% band and widens the gutters.
        assertEquals(156, KeypadGeometry.landscapeSideGutterDp(914, contentWidthDp = 865))
        assertEquals("KP24's setting still drives the split's outer margin",
            78, KeypadGeometry.edgeInsetDp(EdgeMargin.EIGHT.percent, 975))
    }

    @Test
    fun `an odd row's middle key alternates sides, so the centre is distributed`() {
        // KP23, the maintainer's rule: "가운데 있는 키는 양쪽에 분산되어 있는 게 더
        // 효율적이야". Even counts halve; odd counts give the middle key to the
        // left on an even row index and to the right on an odd one.
        assertEquals(5, KeypadSplit.leftCount(10, rowIndex = 1))
        assertEquals(6, KeypadSplit.leftCount(12, rowIndex = 1))
        assertEquals(3, KeypadSplit.leftCount(6, rowIndex = 3))
        // The picture's odd rows: row 2 (…g h…) -> g on the LEFT, row 3
        // (…b n…) -> b on the RIGHT, row 4 (the bottom row, 5 after the shared
        // space) -> the comma on the LEFT.
        assertEquals(5, KeypadSplit.leftCount(9, rowIndex = 2))
        assertEquals(4, KeypadSplit.leftCount(9, rowIndex = 3))
        assertEquals(3, KeypadSplit.leftCount(5, rowIndex = 4))
    }

    @Test
    fun `the space bar is drawn on both sides and nothing else is duplicated`() {
        val rows = KeypadModel.textRows(caps("dubeolsik"), shift = false)
        val bottom = rows[4]
        val (left, right) = KeypadSplit.split(4, bottom)
        assertEquals("one space per thumb", 1, left.count { it.id == "space" })
        assertEquals(1, right.count { it.id == "space" })
        assertEquals(
            "the bottom row divides 한/영 기호 , | . ⏎ around the shared space",
            listOf("language-toggle", "symbols-page", ",", "space"),
            left.map { it.id },
        )
        assertEquals(listOf("space", ".", "enter"), right.map { it.id })
        // Nothing else is duplicated, and every key survives.
        for ((index, row) in rows.withIndex()) {
            val (l, r) = KeypadSplit.split(index, row)
            val original = row.map { it.id }
            val rebuilt = (l + r).map { it.id }.toSet()
            assertEquals("row $index keeps its key set", original.toSet(), rebuilt)
            val duplicated = (l.map { it.id } + r.map { it.id })
                .groupingBy { it }.eachCount().filterValues { it > 1 }.keys
            assertEquals(
                "row $index duplicates only the space",
                if ("space" in original) setOf("space") else emptySet<String>(),
                duplicated,
            )
        }
    }

    @Test
    fun `the picture's middle keys land on the sides the rule names`() {
        val rows = KeypadModel.textRows(caps("dubeolsik"), shift = false)
        // Row 2 is q..p (10, no centre key); row 3 is a..l (9, middle g).
        val (homeLeft, homeRight) = KeypadSplit.split(2, rows[2])
        assertEquals(listOf("a", "s", "d", "f", "g"), homeLeft.map { it.id })
        assertEquals(listOf("h", "j", "k", "l"), homeRight.map { it.id })
        // Row 4 draws ⇧ + z..m + ⌫ (9); the middle LETTER is b.
        val (bottomLeft, bottomRight) = KeypadSplit.split(3, rows[3])
        assertEquals(listOf("z", "x", "c"),
            bottomLeft.filter { it.kind == KeypadKey.Kind.CHARACTER }.map { it.id })
        assertEquals(listOf("v", "b", "n", "m"),
            bottomRight.filter { it.kind == KeypadKey.Kind.CHARACTER }.map { it.id })
        assertEquals("the shift and backspace split with the row",
            listOf("shift", "backspace"),
            listOf(bottomLeft.first().id, bottomRight.last().id))
    }

    @Test
    fun `the symbol page splits by the same rule`() {
        val screen = SymbolScreen.parse(symbolAsset.readText())
        val rows = KeypadModel.symbolRows(screen)
        for ((index, row) in rows.withIndex()) {
            val (left, right) = KeypadSplit.split(index, row)
            assertTrue("row $index has a left half", left.isNotEmpty())
            assertTrue("row $index has a right half", right.isNotEmpty())
            assertEquals("row $index keeps every symbol",
                row.map { it.id }.toSet(), (left + right).map { it.id }.toSet())
        }
        // The last symbol row is 5 keys (한/영 arrows): its middle (up) goes
        // left, so the arrows are 3/2.
        assertEquals(3, KeypadSplit.leftCount(5, rowIndex = 4))
    }

    @Test
    fun `the palm margin is a setting, and its percentages are what they say`() {
        // KP24. Two first values were rejected by the maintainer — "24dp는 너무
        // 커", then "2%만 되어도 충분히 큰 것 같고, 설정할 수 있게 만들면 다양하게
        // 실험해 보고 최적을 찾을 수 있을 거야" — so the number is a store-backed
        // percentage, and the grid reads it in every layout and both orientations.
        assertEquals(EdgeMargin.TWO, EdgeMargin.DEFAULT)
        // A store value round-trips; anything unknown is the default rather than
        // a crash (a store from a future version).
        for (m in EdgeMargin.entries) assertEquals(m, EdgeMargin.of(m.percent))
        assertEquals(EdgeMargin.DEFAULT, EdgeMargin.of(null))
        assertEquals(EdgeMargin.DEFAULT, EdgeMargin.of(99))
        assertEquals("0 % is a legal choice: the picture's edge-to-edge grid", 0, EdgeMargin.NONE.percent)
        // Percent of the display width, and nothing else: no floor, no cap, no
        // device-class branch — the person's choice is the whole rule.
        assertEquals(0, KeypadGeometry.edgeInsetDp(EdgeMargin.NONE.percent, 411))
        assertEquals(4, KeypadGeometry.edgeInsetDp(EdgeMargin.ONE.percent, 411))
        assertEquals(8, KeypadGeometry.edgeInsetDp(EdgeMargin.TWO.percent, 411))
        assertEquals(12, KeypadGeometry.edgeInsetDp(EdgeMargin.THREE.percent, 411))
        assertEquals(19, KeypadGeometry.edgeInsetDp(EdgeMargin.TWO.percent, 975))
        assertEquals(78, KeypadGeometry.edgeInsetDp(EdgeMargin.EIGHT.percent, 975))
        // What each choice costs on a 411 dp phone's 10-across row: the key
        // width the picture drew, minus twice the margin. The table is the
        // experiment the maintainer asked to be able to run.
        val keyAt = { percent: Int -> (411 - 2 * KeypadGeometry.edgeInsetDp(percent, 411)) / 10f - 5 }
        assertTrue("no margin keeps the picture's 35.7 dp", keyAt(0) >= 35.6f)
        assertTrue("2% keeps 94% of it: ${keyAt(2)} dp", keyAt(2) >= 34f)
        assertTrue("8% costs a fifth of the key: ${keyAt(8)} dp", keyAt(8) <= 30f)
    }

    @Test
    fun `the keyboard-vibration switch gates the call, the public switch gates the effect`() {
        // KP21. Measured on the AVD 2026-11-23 with the app's gate bypassed and
        // the platform's own vibration record read back: the platform plays the
        // effect with keyboard_vibration_enabled=0 (so the IME must gate the
        // call), and records `ignored_for_settings` with
        // haptic_feedback_enabled=0 (so the platform gates the effect). This
        // table is the IME's half.
        assertTrue(KeypadHaptics.enabled(keyboardVibration = 1, hapticFeedback = 1))
        assertFalse(KeypadHaptics.enabled(keyboardVibration = 0, hapticFeedback = 1))
        assertTrue("the keyboard switch decides the call; the platform still filters the effect",
            KeypadHaptics.enabled(keyboardVibration = 1, hapticFeedback = 0))
        assertFalse(KeypadHaptics.enabled(keyboardVibration = 0, hapticFeedback = 0))
        // No keyboard switch on this platform: the public switch decides.
        assertTrue(KeypadHaptics.enabled(KeypadHaptics.UNSET, hapticFeedback = 1))
        assertFalse(KeypadHaptics.enabled(KeypadHaptics.UNSET, hapticFeedback = 0))
        assertEquals("keyboard_vibration_enabled", KeypadHaptics.KEYBOARD_VIBRATION_ENABLED)
    }

    // ------------------------------------------------------------ state

    @Test
    fun `shift is one-shot`() {
        val s = KeypadState()
        assertEquals(0, s.shiftMeta())
        s.tapShift()
        assertTrue(s.shiftArmed)
        assertEquals(KeypadModel.META_SHIFT_ON, s.shiftMeta())
        assertFalse("consumed by the character tap", s.shiftArmed)
        assertEquals(0, s.shiftMeta())
    }

    @Test
    fun `a second shift tap cancels`() {
        val s = KeypadState()
        s.tapShift()
        s.tapShift()
        assertFalse(s.shiftArmed)
        assertEquals(0, s.shiftMeta())
    }

    @Test
    fun `the symbol page remembers the mode it was entered from`() {
        val s = KeypadState()
        s.enterSymbols(hangulMode = false)
        assertEquals(KeypadState.Page.SYMBOLS, s.page)
        // KP9: return to the ORIGINAL mode, not a toggle.
        assertFalse(s.returnToText())
        assertEquals(KeypadState.Page.TEXT, s.page)
        s.enterSymbols(hangulMode = true)
        assertTrue(s.returnToText())
    }

    @Test
    fun `entering the symbol page disarms shift`() {
        val s = KeypadState()
        s.tapShift()
        s.enterSymbols(hangulMode = true)
        assertFalse(s.shiftArmed)
    }

    @Test
    fun `a mode change under the symbol page returns to text`() {
        val s = KeypadState()
        s.enterSymbols(hangulMode = true)
        s.modeChanged(hangulMode = true)
        assertEquals("same mode: the page stays", KeypadState.Page.SYMBOLS, s.page)
        s.modeChanged(hangulMode = false)
        assertEquals("drifted mode: the return memory would be stale", KeypadState.Page.TEXT, s.page)
    }

    @Test
    fun `resetForEditor clears the shared keypad transient state`() {
        val s = KeypadState()
        s.tapShift()
        assertTrue(s.shiftArmed)
        s.capsLock()
        assertTrue(s.capsLocked)
        s.enterSymbols(hangulMode = false)
        assertEquals(KeypadState.Page.SYMBOLS, s.page)
        s.resetForEditor()
        assertEquals(KeypadState.Page.TEXT, s.page)
        assertFalse(s.shiftArmed)
        assertFalse(s.capsLocked)
        assertFalse(s.shiftActive)
        // The return-to-original-mode memory is back to its default true.
        assertTrue(s.returnToText())
    }

    // ------------------------------------------------------------ KP17 soft surface

    @Test
    fun `the soft surface is the Track 3 goal layouts, fixed`() {
        // KP17: the soft keyboard supports 두벌식/qwerty only ("일단은"),
        // independent of the hardware setting. The constants name real data.
        assertEquals("dubeolsik", KeypadModel.SOFT_HANGUL_LAYOUT)
        assertEquals("us-qwerty", KeypadModel.SOFT_LATIN_LAYOUT)
        assertTrue(File(layouts, "${KeypadModel.SOFT_HANGUL_LAYOUT}.json").isFile)
        assertTrue(File(layouts, "${KeypadModel.SOFT_LATIN_LAYOUT}.json").isFile)
    }

    // ------------------------------------------------------------ KP16 shift alternate

    @Test
    fun `the frequent keys shift alternate is their hint, not the physical shift`() {
        val screen = SymbolScreen.parse(symbolAsset.readText())
        val rows = KeypadModel.textRows(caps("dubeolsik"), shift = false)
        val comma = rows.flatten().first { it.id == "," }
        val period = rows.flatten().first { it.id == "." }
        assertEquals("?", KeypadModel.shiftedFrequentAlternate(comma, screen))
        assertEquals("\"", KeypadModel.shiftedFrequentAlternate(period, screen))
        val q = rows.flatten().first { it.id == "q" }
        assertNull("letters keep the engine's shift row", KeypadModel.shiftedFrequentAlternate(q, screen))
        assertNull("no symbol page: fall back to the key path",
            KeypadModel.shiftedFrequentAlternate(comma, null))
        // The armed keycap folds the hint into its label (hint=null) — the
        // decision must still answer ? (measured bug: it read key.hint).
        val armedComma = KeypadModel.textRows(caps("dubeolsik"), shift = true)
            .flatten().first { it.id == "," }
        assertNull(armedComma.hint)
        assertEquals("?", KeypadModel.shiftedFrequentAlternate(armedComma, screen))
        // KP16 display rule: armed shift shows the alternate on the keycap.
        val armed = KeypadModel.textRows(caps("dubeolsik"), shift = true).flatten()
        assertEquals("?", armed.first { it.id == "," }.label)
        assertEquals("\"", armed.first { it.id == "." }.label)
        assertNull("hint folded into the label while armed", armed.first { it.id == "," }.hint)
        assertEquals("!", armed.first { it.id == "1" }.label)
        assertEquals("ㅃ", armed.first { it.id == "q" }.label)
        val plain = KeypadModel.textRows(caps("dubeolsik"), shift = false).flatten()
        assertEquals(",", plain.first { it.id == "," }.label)
        assertEquals("?", plain.first { it.id == "," }.hint)
    }

    // ------------------------------------------------------------ KP14 gesture

    @Test
    fun `swipe-left deletes only when long and horizontally dominant`() {
        val t = 100f
        assertTrue(KeypadModel.isSwipeLeftDelete(-150f, 0f, t))
        assertTrue("some vertical drift is still a swipe", KeypadModel.isSwipeLeftDelete(-150f, 40f, t))
        assertFalse("too diagonal: a drifting tap, not a swipe (KP5)", KeypadModel.isSwipeLeftDelete(-150f, 90f, t))
        assertFalse("short drift stays a tap", KeypadModel.isSwipeLeftDelete(-99f, 0f, t))
        assertFalse("rightward is not delete", KeypadModel.isSwipeLeftDelete(150f, 0f, t))
        assertFalse("upward is not delete", KeypadModel.isSwipeLeftDelete(0f, -150f, t))
        assertFalse("no movement is a tap", KeypadModel.isSwipeLeftDelete(0f, 0f, t))
    }

    @Test
    fun `delete units round-trip through their stored values`() {
        assertEquals(4, DeleteUnit.entries.size)
        for (u in DeleteUnit.entries) assertEquals(u, DeleteUnit.of(u.pref))
        assertEquals("the provisional default is the least destructive", DeleteUnit.KEY, DeleteUnit.of(null))
        assertEquals(DeleteUnit.KEY, DeleteUnit.of("bogus"))
    }

    @Test
    fun `syllable delete crosses a trailing bare consonant into the preceding syllable`() {
        // #400 ruling (2026-12-19, B): the measured 한ㄴ shape is a complete
        // syllable followed by a bare consonant jamo. One SYLLABLE action
        // removes both; an ordinary syllable still loses only itself.
        assertEquals("", DeleteUnit.syllableDeleteTarget("한ㄴ"))
        assertEquals("대", DeleteUnit.syllableDeleteTarget("대한ㄴ"))
        assertEquals("안", DeleteUnit.syllableDeleteTarget("안녕"))
        assertEquals("", DeleteUnit.syllableDeleteTarget("한"))
        assertEquals("", DeleteUnit.syllableDeleteTarget("ㄴ"))
        assertEquals("a", DeleteUnit.syllableDeleteTarget("aㄴ"))
        assertEquals("", DeleteUnit.syllableDeleteTarget("한ㄴㄱ"))
        // conjoining jamo in the same role (the pattern the engine emits when
        // a preedit is decomposed) crosses too; a trailing non-consonant does not.
        assertEquals("", DeleteUnit.syllableDeleteTarget("한\u1102"))
        assertEquals("한", DeleteUnit.syllableDeleteTarget("한ㅏ"))
        assertEquals(1, DeleteUnit.lastCharJamoCount("한ㄴ"))
        assertEquals(3, DeleteUnit.lastCharJamoCount("안녕"))
        // #509: each DEL pops one input-key snapshot; the bound is an input-key
        // estimate (NFD jamo + composition margin), not the rendered char count.
        assertEquals(6, DeleteUnit.syllableDeleteDelBound("한ㄴ"))
        assertEquals(5, DeleteUnit.syllableDeleteDelBound("안녕"))
        assertTrue(DeleteUnit.syllableDeleteDelBound("과") >= 3)
    }

    // ------------------------------------------------------------ KP12 visibility

    @Test
    fun `the grid auto-shows only without a physical keyboard`() {
        // Configuration constants, javap -constants android.jar API 35
        // (2026-11-22): KEYBOARD_NOKEYS=1, KEYBOARD_QWERTY=2, KEYBOARD_12KEY=3,
        // HARDKEYBOARDHIDDEN_UNDEFINED=0, NO=1, YES=2.
        val nokeys = 1; val qwerty = 2; val twelve = 3
        val undefined = 0; val exposed = 1; val hidden = 2
        // No physical keyboard: auto-shown, whatever the hidden field says.
        assertTrue(KeypadVisibility.autoShown(nokeys, undefined, false))
        assertTrue(KeypadVisibility.autoShown(nokeys, exposed, false))
        // Physical keyboard exposed: hidden. THIS is KP12's requirement.
        assertFalse(KeypadVisibility.autoShown(qwerty, exposed, false))
        assertFalse(KeypadVisibility.autoShown(twelve, exposed, false))
        // Keyboard present but hidden (lid closed / slider): shown again.
        assertTrue(KeypadVisibility.autoShown(qwerty, hidden, false))
        assertTrue(KeypadVisibility.autoShown(qwerty, undefined, false))
        // The platform's explicit user opt-in is not an automatic appearance,
        // and it shows the grid even with a keyboard exposed.
        assertTrue(KeypadVisibility.autoShown(qwerty, exposed, true))
        assertTrue(KeypadVisibility.autoShown(nokeys, exposed, true))
    }
}