/*
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * KeypadModel — the soft keypad as data and state, no pixels (issue #299).
 *
 * docs/DESIGN-ANDROID-KEYPAD.md §1: three seams keep the frontend thin (FE11).
 * This file is the two that are pure Kotlin — keycap labels/rows derived from
 * the layout's own JSON, and the one-shot shift / page state — so tier E1 can
 * drive every decision here on a plain JVM. KeypadView renders what this file
 * answers; the service wires taps into the SAME onKeyDown path hardware uses.
 *
 * What is deliberately absent:
 *  - No per-layout branch (FE12). Which cells the grid draws is answered by the
 *    layout's own key set; the geometry is the physical US positions, one for
 *    every layout. Adding a layout adds a JSON file, not code (AGENTS.md's one
 *    idea, on the presentation side).
 *  - No composition logic. A character keycap is a (keyCode, metaState) pair;
 *    what it composes is the engine's answer, exactly as for a hardware key.
 *  - No gesture variants (KP5/KP7/KP10): long-press/swipe symbol selection is
 *    #312, on the same app-read data home (KP11).
 */
package org.hunmin.ime

import org.json.JSONObject
import java.text.Normalizer

/**
 * Keycap labels for one layout, parsed from the engine's own layout JSON.
 *
 * The app reads the SAME file the engine loads (installed by
 * HunminDataInstaller) — presentation only, no second copy of the data.
 * A literal value `=x` displays as `x`; a conjoining jamo displays as its
 * compatibility form, because U+1100-block jamo render as invisible or
 * positional forms in most fonts. That display map is DERIVED, not
 * transcribed, from the Unicode data the JDK carries:
 *
 *  - choseong/jungseong: every compatibility jamo U+3131..U+318E decomposes
 *    under NFKD to its conjoining source. (NFD was the first draft's mistake,
 *    measured before shipping: the decomposition is `<compat>`, which only
 *    NFKD applies — an NFD-built table is empty.)
 *  - jongseong: NO decomposition exists — the compat letter ㄱ decomposes to
 *    the CHOSEONG ᄀ, not the jongseong ᆨ. The correspondence is the letter
 *    identity, so it is matched by Unicode character name: HANGUL JONGSEONG
 *    GIEOK ↔ HANGUL LETTER GIEOK. The same name match covers any extended
 *    jamo the NFKD pass misses.
 *
 * It is Unicode, not layout behaviour — the same for every layout. A jamo
 * with no compatibility form at all (rare old-Hangul letters) displays raw;
 * the Track 3 layouts are measured fully covered (KeypadModelTest).
 *
 * A `case` value (SPEC-SCHEMA's condition-resolved primitive, sin3-p2's tier
 * keys) displays its DEFAULT branch (`else`, falling back to `then`): what the
 * key types with no tier state active is what a keycap at rest should show.
 * The engine still resolves the real value per keystroke; this is presentation.
 */
class KeypadKeycaps private constructor(
    private val plain: Map<String, String>,
    private val shifted: Map<String, String>,
    /** The layout's `mode` (SPEC-SCHEMA): hangul or latin. Drives the picture's
     *  shifted-jamo sublabels, which the Hangul screen draws and the English
     *  screen does not. */
    val mode: String,
    /** The layout file's own id (`dubeolsik`, `us-qwerty`), used as KP28's
     *  per-layout offset bucket identity — never a second copy of layout data. */
    val id: String,
) {
    /** Every key id the layout defines. */
    val ids: Set<String> get() = plain.keys

    /** The keycap label for [id] on the given row; the id itself when unknown. */
    fun label(id: String, shift: Boolean): String {
        val raw = (if (shift) shifted[id] else plain[id]) ?: return id
        if (raw.isEmpty()) return id
        return display(raw)
    }

    companion object {
        /** Parse the `keys` object of a layout file. Throws on a malformed one. */
        fun parse(json: String): KeypadKeycaps {
            val root = JSONObject(json)
            val keys = root.optJSONObject("keys")
                ?: throw IllegalArgumentException("layout file has no keys object")
            val plain = HashMap<String, String>()
            val shifted = HashMap<String, String>()
            for (id in keys.keys()) {
                val key = keys.getJSONObject(id)
                plain[id] = defaultValue(key.opt("plain")) ?: ""
                shifted[id] = defaultValue(key.opt("shift")) ?: plain[id]!!
            }
            require(plain.isNotEmpty()) { "layout file defines no keys" }
            return KeypadKeycaps(
                plain, shifted, root.optString("mode", "hangul"), root.optString("id", ""),
            )
        }

        /**
         * The display value of a key primitive: a string as-is, a `case` tree
         * by its default branch, anything else (noop) as null — the keycap
         * then falls back to the key id.
         */
        private fun defaultValue(v: Any?): String? = when (v) {
            is String -> v
            is JSONObject -> {
                val case = v.optJSONObject("case")
                if (case == null) null
                else defaultValue(case.opt("else")) ?: defaultValue(case.opt("then"))
            }
            else -> null
        }

        private val JAMO_DISPLAY: Map<Char, Char> = buildMap {
            // Pass 1: NFKD of the compatibility block gives choseong/jungseong;
            // the letter NAMES give the jongseong correspondence pass 2 needs.
            val letters = HashMap<String, Char>()
            for (cp in 0x3131..0x318E) {
                val compat = cp.toChar()
                val nfkd = Normalizer.normalize(compat.toString(), Normalizer.Form.NFKD)
                if (nfkd.length == 1 && nfkd[0].code in 0x1100..0x11FF) put(nfkd[0], compat)
                val name = Character.getName(cp) ?: continue
                if (name.startsWith("HANGUL LETTER ")) {
                    letters[name.removePrefix("HANGUL LETTER ")] = compat
                }
            }
            // Pass 2: jongseong has no decomposition; match the letter identity
            // by Unicode name. Never overrides a pass-1 mapping.
            for (cp in 0x1100..0x11FF) {
                val ch = cp.toChar()
                if (ch in this) continue
                val name = Character.getName(cp) ?: continue
                val suffix = when {
                    name.startsWith("HANGUL JONGSEONG ") -> name.removePrefix("HANGUL JONGSEONG ")
                    name.startsWith("HANGUL CHOSEONG ") -> name.removePrefix("HANGUL CHOSEONG ")
                    name.startsWith("HANGUL JUNGSEONG ") -> name.removePrefix("HANGUL JUNGSEONG ")
                    else -> continue
                }
                letters[suffix]?.let { put(ch, it) }
            }
        }

        /** A raw layout value as a keycap label: literal marker off, jamo displayed. */
        internal fun display(raw: String): String {
            if (raw.startsWith("=")) return raw.substring(1)
            return raw.map { JAMO_DISPLAY[it] ?: it }.joinToString("")
        }
    }
}

/**
 * One keycap. [keyCode] is the AOSP keycode a tap delivers through the shared
 * key path, or -1 for the kinds that are not key events (mode toggle, page
 * switch, direct symbol commit — KP11).
 */
data class KeypadKey(
    val id: String,
    val label: String,
    val kind: Kind,
    val keyCode: Int,
    /** Corner hint, top-right (the mockup's 롱프레스/swipe-up 기호 힌트). Drawn
     *  as the picture draws it; the gestures themselves are #312 (KP13). */
    val hint: String? = null,
    /** Sublabel, bottom-left (the mockup's shifted-jamo small print). */
    val sub: String? = null,
) {
    enum class Kind {
        /** A layout key (or a frequent symbol): engine path, 진하게. */
        CHARACTER,
        /** A number-row digit: engine path, 연하게 (the picture's 숫자 연하게). */
        DIGIT,
        /** A named key the engine declines (space, enter, backspace, navigation). */
        FUNCTION,
        /** The one shift (KP2): arms the one-shot, never a key event itself. */
        SHIFT,
        /** 한/영: toggle on the text page, return-to-original-mode on the symbol page. */
        MODE,
        /** 기호: enter the symbol page. */
        SYMBOLS_PAGE,
        /** A symbol-page character: direct commit, engine uninvolved (KP11). */
        SYMBOL,
    }

    /**
     * The stable identity the device tier selects a keycap by — key IDs, not
     * labels: a label is a display choice (jamo today, something else
     * tomorrow), the id is the key's identity across modes and layouts.
     *
     * It is NOT the accessible name (KP20, issue #296). It reaches the platform
     * hierarchy as the node's view-id resource name, which selectors use and a
     * screen reader never speaks; the announced name is KeypadView's, built
     * from the label and the functional key's action. Before #296 the identity
     * was the contentDescription, so TalkBack read `key:q` (measured on the AVD
     * 2026-11-23) — a test hook leaking into the user's ear.
     */
    val testId: String
        get() = when (kind) {
            Kind.CHARACTER, Kind.DIGIT -> "key:$id"
            Kind.FUNCTION -> "fn:$id"
            Kind.SHIFT -> "fn:shift"
            Kind.MODE -> "fn:language-toggle"
            Kind.SYMBOLS_PAGE -> "fn:$id"   // symbols-page (기호) / symbols-tier1 (기호 1)
            Kind.SYMBOL -> "symbol:$id"
        }
}

/**
 * The grid and its state, pure: rows of [KeypadKey] for a text mode or the
 * symbol page, and the one-shot shift / page memory a tap consults.
 *
 * Geometry is the DECIDED mockup picture (KP13, maintainer 2026-11-22:
 * "docs/android-keypad-mockup.html 로 정했잖아?") — NOT a generic physical-position
 * grid (the first implementation's deviation, overturned). The picture draws:
 * a 10-key number row (digits only, shifted-symbol corner hints), 10/9/7 letter
 * rows, one ⇧ (⇪ hint) and ⌫ on the third, and the bottom row
 * `[한/영] [기호] ,<?> [space] .<"> [⏎]` (KP15). Labels come from the layout data;
 * the Hangul screen is 두벌식 and the English screen QWERTY (Track 3's goal
 * layouts). A layout key outside these cells (sin3-p2's punctuation) is not
 * touch-reachable through this geometry — a recorded consequence of the
 * decided picture, not a bug to silently "fix" by adding cells back.
 *
 * Digits are always drawn (an unmapped digit is the classifier's
 * boundary-and-pass, so it inserts itself exactly as the hardware key does).
 * `,` and `.` live in the bottom row in EVERY text mode (KP4/KP9): when the
 * layout defines them, the bottom-row key IS that layout key.
 */
object KeypadModel {

    /**
     * AOSP META_SHIFT_ON, the bit a shifted tap carries. javap -constants
     * against android.jar (API 35), the same verification HunminKeyRegistry
     * documents; KeypadModelTest cross-checks it against the registry's own
     * isShiftOn so the two cannot drift.
     */
    const val META_SHIFT_ON = 0x00000001

    /* The picture's rows (docs/android-keypad-mockup.html, KP13). Digits 1–0
     * in the picture's order; letters at their QWERTY positions, 10/9/7. No
     * extension cells: the picture's number row has no ` - =, its letter rows
     * no [ ] \ ; ' /. */
    private val NUMBER_ROW = listOf("1", "2", "3", "4", "5", "6", "7", "8", "9", "0")
    private val TOP_ROW = listOf("q", "w", "e", "r", "t", "y", "u", "i", "o", "p")
    private val HOME_ROW = listOf("a", "s", "d", "f", "g", "h", "j", "k", "l")
    private val BOTTOM_ROW = listOf("z", "x", "c", "v", "b", "n", "m")

    /** The frequent keys' hinted alternates (KP16): one source for the corner
     *  hint AND the shift result — the armed keycap folds the hint into its
     *  label, so the decision must not read the keycap's current hint. */
    private val FREQUENT_HINTS = mapOf("," to "?", "." to "\"")

    /** The digit's shifted-symbol corner hint, from the registry's own shift
     *  column (the picture's 1<!> … 0<)>); derived, not transcribed. */
    private val DIGIT_HINTS: Map<String, String> = buildMap {
        for (key in HunminKeyRegistry.all()) {
            if (key.unshifted.isDigit() && key.shifted != null) {
                put(key.unshifted.toString(), key.shifted.toString())
            }
        }
    }

    /**
     * AOSP keycodes for the named keys, javap -constants against android.jar
     * (API 35, verified 2026-11-23). The navigation keys are deliberately NOT
     * in HunminKeyRegistry: no layout keys them and the engine has no meaning
     * to give them, so the registry refuses them — the keypad sends them
     * through the same onKeyDown path, where the classifier's unmapped rule
     * delivers boundary-then-pass to the app, exactly as the hardware keys.
     */
    private val FUNCTION_KEYCODES = mapOf(
        "space" to 62,        // KEYCODE_SPACE
        "enter" to 66,        // KEYCODE_ENTER
        "backspace" to 67,    // KEYCODE_DEL
        "tab" to 61,          // KEYCODE_TAB
        "home" to 122,        // KEYCODE_MOVE_HOME
        "end" to 123,         // KEYCODE_MOVE_END
        "page-up" to 92,      // KEYCODE_PAGE_UP
        "page-down" to 93,    // KEYCODE_PAGE_DOWN
        "up" to 19,           // KEYCODE_DPAD_UP
        "down" to 20,         // KEYCODE_DPAD_DOWN
        "left" to 21,         // KEYCODE_DPAD_LEFT
        "right" to 22,        // KEYCODE_DPAD_RIGHT
    )

    /** The AOSP keycode for a layout key id (its unshifted US-QWERTY character). */
    fun keyCodeFor(id: String): Int {
        require(id.length == 1) { "a layout key id is one character: $id" }
        val ch = id[0]
        return HunminKeyRegistry.all().firstOrNull { it.unshifted == ch }?.keyCode
            ?: throw IllegalArgumentException("no AOSP keycode for layout key '$id'")
    }

    /** The keycode a symbol-page function id delivers, or null for 한/영 (a mode action). */
    fun functionKeyCode(id: String): Int? = FUNCTION_KEYCODES[id]

    /**
     * The shifted alternate of a FREQUENT punctuation key (`, .`): its drawn
     * hint (? and "), when the symbol page can commit it. Bug fix measured
     * 2026-11-22 (maintainer: "시프트 입력을 해보려고 했는데, <>가 각각
     * 입력되네?"): an unmapped shifted key passed to the app is resolved by
     * the app's KeyCharacterMap — US physical Shift+, is <, not the ? the
     * hint advertises. The frequent keys' touch-shift alternate is therefore
     * the hint (KP7's direction: the alternate is the same character whether
     * reached by shift or swipe), committed through the symbol path (flush
     * first). Digits keep the engine/app path: their physical shift already
     * matches the hint (! @ # …). Hardware keys are untouched.
     */
    fun shiftedFrequentAlternate(key: KeypadKey, symbols: SymbolScreen?): String? {
        val hint = FREQUENT_HINTS[key.id] ?: return null
        return if (symbols != null && hint in symbols.symbols) hint else null
    }

    /**
     * The shifted alternate of a DIGIT key: its drawn corner hint (! @ # …),
     * committed through the symbol path like the frequent keys' alternate.
     * MEASURED 2026-11-23 (#312 gesture round): in Hangul mode the soft 두벌식
     * pair has no digit keys, so the classifier's boundary-and-pass delivers
     * the bare digit and DROPS the shift bit — shift+1 typed '1', not the '!'
     * the corner hint promises (KP16's hint-is-a-promise rule). The English
     * pair's shift row already matches the hint; routing digits through the
     * hint makes both modes keep the promise. Hardware keys are untouched.
     */
    fun shiftedDigitAlternate(key: KeypadKey): String? =
        if (key.kind == KeypadKey.Kind.DIGIT) DIGIT_HINTS[key.id] else null

    /**
     * KP17 (maintainer 2026-11-22: "소프트 키보드는 두벌식만 쓸건데?"): the
     * soft keypad's Hangul mode is 두벌식 and its English mode QWERTY,
     * regardless of the layout setting — the setting governs the hardware
     * session. The soft keypad has its OWN engine pair built from these
     * constants; the two implementations are independent (maintainer:
     * "소프트 키보드와 물리 키보드 구현은 전혀 관계가 없어야 하는데...").
     */
    const val SOFT_HANGUL_LAYOUT = "dubeolsik"
    const val SOFT_LATIN_LAYOUT = "us-qwerty"

    /**
     * KP14's gesture decision, pure: a swipe-left deletes when it is LONG
     * (leftward distance at least [thresholdPx]) and horizontally dominant
     * (at least twice the vertical drift) — a tap that drifts up or down a
     * little is still a tap (KP5's accidental-gesture protection). The
     * threshold is provisional; the decision's shape is the requirement.
     */
    fun isSwipeLeftDelete(dx: Float, dy: Float, thresholdPx: Float): Boolean =
        dx <= -thresholdPx && -dx >= 2f * kotlin.math.abs(dy)

    /**
     * KP7's swipe-up gate, pure — the mirror of [isSwipeLeftDelete]: upward
     * distance at least [thresholdPx] and vertically dominant (at least twice
     * the horizontal drift). A tap that drifts sideways a little is still a
     * tap (KP5). Recognition only; the commit is on release, and a return to
     * the origin cancels ([returnedToOrigin]) — the layered defences recorded
     * in docs/ANDROID-SYMBOL-INTERACTION.md §Avoiding the accidental swipe.
     * The threshold is provisional, shared with KP14's.
     */
    fun isSwipeUp(dx: Float, dy: Float, thresholdPx: Float): Boolean =
        dy <= -thresholdPx && -dy >= 2f * kotlin.math.abs(dx)

    /** KP10's symbol-screen swipe-down gate: the mirror of [isSwipeUp]. */
    fun isSwipeDown(dx: Float, dy: Float, thresholdPx: Float): Boolean =
        dy >= thresholdPx && dy >= 2f * kotlin.math.abs(dx)

    /**
     * KP5's return-to-cancel: the pointer is back within [radiusPx] of the
     * origin key, so a begun swipe-up is aborted. Provisional radius.
     */
    fun returnedToOrigin(dx: Float, dy: Float, radiusPx: Float): Boolean =
        kotlin.math.abs(dx) <= radiusPx && kotlin.math.abs(dy) <= radiusPx

    /**
     * KP14's backspace long-press repeat interval: the maintainer's estimate
     * (2026-11-23, verbatim in SPEC KP14: "0.2초 정도 간격으로 단어 삭제를
     * 반복하면 될 것 같아") — a provisional tuning constant, not a measured
     * optimum.
     */
    const val WORD_REPEAT_INTERVAL_MS = 200L

    /**
     * The long-press hold timeout. PROVISIONAL tuning (maintainer 2026-11-26:
     * "long-press가 너무 긴데. 200ms 이하로 테스트해보고 싶어") — the system
     * value (ViewConfiguration.getLongPressTimeout(), 500 ms on the test
     * phone, 400 ms on the AVD) was too slow in use. 200 ms is the upper bound
     * the maintainer named, the starting point of the experiment.
     *
     * The trade-off to watch in the evaluation: a SLOW swipe that has not yet
     * passed the distance gate can fire long-press first (the movement-vs-time
     * race); the jitter cancel (movement > 10 dp kills the hold) is the
     * defence. If the evaluation shows slow swipes becoming shifts, the gate
     * or this timeout moves — recorded, not decided.
     */
    const val LONG_PRESS_TIMEOUT_MS = 200L

    /**
     * The settings window's choices for the hold timeout (maintainer
     * 2026-11-26: "설정할 수 있게 하는 게 제일 좋아"). Covers the "200ms 이하"
     * experiment and slower values; the default [LONG_PRESS_TIMEOUT_MS] is
     * among them.
     */
    val LONG_PRESS_CHOICES_MS = listOf(100L, 150L, 200L, 300L, 400L, 500L)

    /**
     * The per-key gesture exception table (KP7, maintainer 2026-11-23:
     * "long press와 swipe up은 일반적으로 동일하지만, 기호 키나, backspace 등
     * 일부 키에서 동작이 달라지는 거야"). The GENERAL rule is equivalence —
     * both gestures reach [GestureAction.SHIFTED_KEY] on character keys — and
     * the exceptions are recorded per-key facts: the 기호 mode key opens the
     * page picker (KP10), backspace long-press repeats word deletion (KP14).
     *
     * [GestureAction.NONE] cells are OPEN, not verdicts: shift→capslock (the
     * shift state machine is open, KP7), swipe-up on backspace (the ruling
     * names long-press), symbol-screen keys (no shift meaning, KP6), and the
     * other function keys. KP14's swipe-left delete is independent of this
     * table — it starts from any keycap.
     */
    /**
     * The swipe-LEFT sentence for a key (KP14 vs the space exception).
     *
     * KP14 makes a long left swipe delete "from any key", and the usability
     * evaluation (2026-11-26) found the SPACE bar carrying it: a leftward drag
     * on the space bar is what other IMEs use to MOVE THE CURSOR, so the same
     * gesture deleted text there. Maintainer's ruling (verbatim in SPEC KP14):
     * "발견 2 - 커서 이동으로 수정하자." So space is a recorded exception and
     * every other key keeps the delete.
     */
    fun swipeLeftAction(kind: KeypadKey.Kind, id: String): GestureAction =
        if (kind == KeypadKey.Kind.FUNCTION && id == "space") GestureAction.CURSOR_LEFT
        else GestureAction.DELETE

    fun gestureAction(kind: KeypadKey.Kind, id: String, gesture: GestureKind): GestureAction = when {
        // Swipe-DOWN on text keys and the 기호 key is UNRULED — a NONE cell,
        // not a silent copy of swipe-up (KP8: a direction earns its meaning).
        (kind == KeypadKey.Kind.CHARACTER || kind == KeypadKey.Kind.DIGIT) &&
            gesture != GestureKind.SWIPE_DOWN -> GestureAction.SHIFTED_KEY
        kind == KeypadKey.Kind.SYMBOLS_PAGE && gesture != GestureKind.SWIPE_DOWN ->
            GestureAction.SYMBOL_PICKER
        // KP7 (decided 2026-11-23): shift's gestures lock capslock; a tap
        // while locked releases it (KeypadState.tapShift).
        kind == KeypadKey.Kind.SHIFT && gesture != GestureKind.SWIPE_DOWN ->
            GestureAction.CAPSLOCK
        // KP10 (decided 2026-11-23): on the symbol screen, swipe-up/down move
        // to the next/previous symbol set; long-press follows the equivalence.
        kind == KeypadKey.Kind.SYMBOL -> when (gesture) {
            GestureKind.SWIPE_DOWN -> GestureAction.PREV_SYMBOL_SET
            else -> GestureAction.NEXT_SYMBOL_SET
        }
        kind == KeypadKey.Kind.FUNCTION && id == "backspace" &&
            gesture == GestureKind.LONG_PRESS -> GestureAction.WORD_DELETE_REPEAT
        else -> GestureAction.NONE
    }

    /**
     * The text-mode grid for [caps], as the decided picture draws it (KP13):
     * number row with corner hints, 10/9/7 letter rows (the Hangul screen's
     * shifted-jamo sublabels when the layout's mode is hangul), ⇧/⌫ on the
     * third, and the bottom row `[한/영] [기호] ,<?> [space] .<"> [⏎]` (KP15).
     */
    fun textRows(caps: KeypadKeycaps, shift: Boolean): List<List<KeypadKey>> {
        fun letter(id: String): KeypadKey {
            val plainLabel = caps.label(id, shift = false)
            val shiftLabel = caps.label(id, shift = true)
            // The picture draws the shifted jamo small print on the Hangul
            // screen only; while shift is armed the shifted form IS the label.
            val sub = if (!shift && caps.mode == "hangul" && shiftLabel != plainLabel) shiftLabel else null
            return KeypadKey(id, caps.label(id, shift), KeypadKey.Kind.CHARACTER, keyCodeFor(id), sub = sub)
        }

        val rows = mutableListOf<List<KeypadKey>>()
        rows.add(NUMBER_ROW.map { id ->
            // Armed shift shows what the tap will type (KP16 display rule):
            // the digit's symbol, with the corner hint folded into the label.
            val hint = DIGIT_HINTS[id]
            KeypadKey(id, if (shift) hint ?: id else id, KeypadKey.Kind.DIGIT,
                keyCodeFor(id), hint = if (shift) null else hint)
        })
        rows.add(TOP_ROW.mapNotNull { id -> if (id in caps.ids) letter(id) else null })
        rows.add(HOME_ROW.mapNotNull { id -> if (id in caps.ids) letter(id) else null })
        rows.add(
            listOf(KeypadKey("shift", "⇧", KeypadKey.Kind.SHIFT, -1, hint = "⇪")) +
                BOTTOM_ROW.mapNotNull { id -> if (id in caps.ids) letter(id) else null } +
                listOf(KeypadKey("backspace", "⌫", KeypadKey.Kind.FUNCTION, FUNCTION_KEYCODES.getValue("backspace")))
        )
        // , . : the layout's own key when it defines one (sin3-p2, us-qwerty),
        // else the classifier's boundary-and-pass inserts the character — the
        // same key event either way. The ? " hints are the picture's KP7
        // swipe affordances; the gestures are #312, the hints are drawn (KP13).
        // KP16 display rule: armed shift shows the alternate the tap will
        // type (? and "), the hint folded into the label — same principle as
        // the jamo keycaps showing ㅃ while armed.
        fun punct(id: String): KeypadKey {
            val hint = FREQUENT_HINTS.getValue(id)
            return KeypadKey(id, if (shift) hint else id, KeypadKey.Kind.CHARACTER,
                keyCodeFor(id), hint = if (shift) null else hint)
        }
        rows.add(
            listOf(
                KeypadKey("language-toggle", "한/영", KeypadKey.Kind.MODE, -1),
                KeypadKey("symbols-page", "기호", KeypadKey.Kind.SYMBOLS_PAGE, -1),
                // KP15: comma LEFT of space — the space sits further right.
                punct(","),
                KeypadKey("space", "space", KeypadKey.Kind.FUNCTION, FUNCTION_KEYCODES.getValue("space")),
                punct("."),
                KeypadKey("enter", "⏎", KeypadKey.Kind.FUNCTION, FUNCTION_KEYCODES.getValue("enter")),
            )
        )
        return rows
    }

    /**
     * The symbol page: the shipped app-read screen (#297), rows verbatim.
     * Symbol keys commit directly (KP11); function ids become key events,
     * except 한/영 which is the return-to-original-mode action (KP9).
     */
    fun symbolRows(screen: SymbolScreen): List<List<KeypadKey>> =
        screen.rows.map { row ->
            row.keys.map { id ->
                when (row.kind) {
                    SymbolScreen.Kind.SYMBOLS ->
                        KeypadKey(id, id, KeypadKey.Kind.SYMBOL, -1)
                    SymbolScreen.Kind.FUNCTION ->
                        when (id) {
                            "language-toggle" -> KeypadKey(id, "한/영", KeypadKey.Kind.MODE, -1)
                            // KP9's mode-key slots (#312): 기호 on the Tier 1 screen
                            // (tap stays, gesture opens the picker), 기호 1 on the
                            // extended page (tap returns to Tier 1). Page actions,
                            // not key events — the view's tap() reads the page.
                            "symbols-page" -> KeypadKey(id, "기호", KeypadKey.Kind.SYMBOLS_PAGE, -1)
                            "symbols-tier1" -> KeypadKey(id, "기호 1", KeypadKey.Kind.SYMBOLS_PAGE, -1)
                            else -> KeypadKey(
                                id, functionLabel(id), KeypadKey.Kind.FUNCTION,
                                functionKeyCode(id)
                                    ?: throw IllegalArgumentException("unknown function id: $id"),
                            )
                        }
                }
            }
        }

    /**
     * The numeric pad (issue #333): the owner's digit/math/delimiter set,
     * drawn from the app-read `numeric.json` (KP11 pattern). Symbols commit
     * directly through the flush-then-commit seam; the engine never sees them.
     */
    fun numericRows(screen: SymbolScreen): List<List<KeypadKey>> =
        screen.rows.map { row ->
            row.keys.map { id ->
                when (row.kind) {
                    SymbolScreen.Kind.SYMBOLS ->
                        KeypadKey(id, id, KeypadKey.Kind.SYMBOL, -1)
                    SymbolScreen.Kind.FUNCTION ->
                        if (id == "language-toggle") KeypadKey(id, "한/영", KeypadKey.Kind.MODE, -1)
                        else KeypadKey(
                            id, functionLabel(id), KeypadKey.Kind.FUNCTION,
                            functionKeyCode(id)
                                ?: throw IllegalArgumentException("unknown function id: $id"),
                        )
                }
            }
        }

    /**
     * KP18's kaomoji page: a full-width LIST, one string per row — a kaomoji
     * is wider than a grid key. Same Kind.SYMBOL commit path (the whole
     * string commits through the flush-then-commit seam, KP11).
     */
    fun kaomojiRows(screen: SymbolScreen): List<List<KeypadKey>> =
        screen.rows.map { row ->
            row.keys.map { id ->
                when (row.kind) {
                    SymbolScreen.Kind.SYMBOLS ->
                        KeypadKey(id, id, KeypadKey.Kind.SYMBOL, -1)
                    SymbolScreen.Kind.FUNCTION ->
                        if (id == "language-toggle") KeypadKey(id, "한/영", KeypadKey.Kind.MODE, -1)
                        else KeypadKey(id, "기호 1", KeypadKey.Kind.SYMBOLS_PAGE, -1)
                }
            }
        }

    private fun functionLabel(id: String): String = when (id) {
        "backspace" -> "⌫"
        "tab" -> "⇥"
        "home" -> "Home"
        "end" -> "End"
        "page-up" -> "PgUp"
        "page-down" -> "PgDn"
        "left" -> "←"
        "up" -> "↑"
        "down" -> "↓"
        "right" -> "→"
        else -> id
    }
}

/**
 * KP12's decision, pure: the soft grid auto-shows only without a physical
 * keyboard (maintainer, 2026-11-22: "이 UI는 물리 키보드가 없을 때만 자동으로 뜨는 거야.").
 *
 * Constants javap -constants against android.jar (API 35, 2026-11-22). Note
 * HARDKEYBOARDHIDDEN_NO is 1, not 0 — the same guess-and-measure failure the
 * modifier bits in HunminKeyRegistry record. [showImeWithHardKeyboard] is the
 * platform's standard user opt-in (Settings.Secure.show_ime_with_hard_keyboard):
 * an EXPLICIT request, not an automatic appearance, so it shows the grid even
 * with a keyboard exposed. The strip is never hidden by this decision — it is
 * the IME window hardware keys arrive through (B1); only the grid's visibility
 * is KP12's subject.
 */
object KeypadVisibility {
    private const val KEYBOARD_NOKEYS = 1          // Configuration.KEYBOARD_NOKEYS
    private const val HARDKEYBOARDHIDDEN_NO = 1    // Configuration.HARDKEYBOARDHIDDEN_NO

    fun autoShown(keyboard: Int, hardKeyboardHidden: Int, showImeWithHardKeyboard: Boolean): Boolean {
        val physicalExposed = keyboard != KEYBOARD_NOKEYS &&
            hardKeyboardHidden == HARDKEYBOARDHIDDEN_NO
        return showImeWithHardKeyboard || !physicalExposed
    }
}

/** The gestures of #312's general-equivalence rule (KP7) and KP10's sets. */
enum class GestureKind { SWIPE_UP, SWIPE_DOWN, LONG_PRESS }

/** What a gesture does on a key — see [KeypadModel.gestureAction]. */
enum class GestureAction {
    SHIFTED_KEY, SYMBOL_PICKER, WORD_DELETE_REPEAT, CAPSLOCK,
    NEXT_SYMBOL_SET, PREV_SYMBOL_SET,
    /** KP14's swipe-left delete, the default meaning of that gesture. */
    DELETE,
    /** Swipe-left on the SPACE bar: move the cursor, not delete (2026-11-26). */
    CURSOR_LEFT,
    NONE
}

/**
 * The keypad's vertical geometry (KP22, issue #296).
 *
 * The portrait row height is the mockup picture's 46 dp (KP13), transcribed dp
 * for dp. In LANDSCAPE that height is wrong: five rows at 46 dp plus the 5 dp
 * gaps is ~250 dp, which on a 411 dp-tall landscape phone (measured AVD,
 * 2026-11-23) is more than half the display — the editor above the keyboard is
 * squeezed to a sliver, and the platform's own counter-measure
 * (onEvaluateFullscreenMode) is deliberately off in this service
 * (`docs/ANDROID-IME-REVIEW.md` F9), so nothing else protects the editor.
 *
 * So landscape rows shrink to keep the grid within [MAX_SCREEN_FRACTION] of the
 * display height, down to [MIN_ROW_DP] — below that a row stops being a
 * reliable touch target, and the touch target wins over the share. Both numbers
 * are PROVISIONAL (measured against the AVD, not ruled): the maintainer has not
 * chosen a landscape geometry, and this is the smallest change that stops the
 * grid eating the editor.
 */
object KeypadGeometry {
    /** The picture's row height (KP13), portrait. */
    const val PORTRAIT_ROW_DP = 46

    /** Gap between rows, and the bottom margin of every row (KeypadView). */
    const val ROW_GAP_DP = 5

    /** Rows in the tallest page: digits + 3 letter rows + the bottom row. */
    const val ROWS = 5

    /** The share of the display height the grid may take, landscape. */
    const val MAX_SCREEN_FRACTION = 0.5f

    /** Floor: a landscape row is never shorter than this (touch target). */
    const val MIN_ROW_DP = 30

    /**
     * KP23: the shortest display side at which the grid splits. 600 dp is
     * Android's own "tablet" breakpoint (the `sw600dp` resource qualifier), used
     * instead of guessed: the maintainer's words are "매우 큰 장치" (very large
     * devices), and a phone in landscape must NOT split — its 914x411 dp
     * display has the whole grid under the thumbs already. Measured the same
     * day, this is also what the conventional split keyboards do NOT do for us:
     * Gboard on the AVD draws one keyboard across a 975 dp landscape display
     * (no split), so its trigger is a tablet/user setting, not a width — ours is
     * the platform's tablet class. PROVISIONAL: whether a user toggle should
     * exist below the breakpoint is not decided.
     */
    const val SPLIT_MIN_SHORT_SIDE_DP = 600

    /**
     * Landscape key-area share of the FULL display width (maintainer direction
     * 2026-12-24, issue #429, verbatim: "가로모드에서 키가 보이는 영역이 너무
     * 커. 전체 폭의 60%를 사용하는 게 좋을 것 같아."). It applies to split
     * and unsplit landscape; portrait is unchanged (KP13's 46 dp picture). The
     * visible key region is 60% of the display width: split halves share that
     * region equally and the centre gap absorbs the remainder left by KP24's
     * palm margins; unsplit keys are centred in the same 60% band and the
     * 20% per-side gutters absorb the rest. Integer percentage keeps the rule
     * exact without float drift.
     */
    const val LANDSCAPE_KEY_AREA_PERCENT = 60

    /** FE24 #463 §2.2: the reserved portrait candidate strip height (paper/
     *  adult); fixed per page while candidate data is READY so a chip
     *  appearing/disappearing never reflows the keycaps or resizes the window.
     *  In landscape the candidate list is vertical in the horizontal space the
     *  60% key band frees (KP23 gap / side gutter) and reserves no height. */
    const val CANDIDATE_STRIP_DP = 44

    /** Split/unsplit landscape candidate column: padding each side of the slot
     *  and minimum usable chip width (`slot >= 48`). PROVISIONAL (#463 §2.2). */
    const val SPLIT_CANDIDATE_PADDING_DP = 8
    const val SPLIT_CANDIDATE_MIN_WIDTH_DP = 48

    /**
     * The row height for the current orientation, in dp (legacy signature:
     * candidate data absent, unsplit — delegates to the full function).
     *
     * @param landscape Configuration.ORIENTATION_LANDSCAPE, not "width > height":
     *   the configuration is the platform's own answer and also covers
     *   multi-window, where the display metric is not the window's.
     * @param screenHeightDp the height the platform reports for the current
     *   orientation (Configuration.screenHeightDp).
     */
    fun rowHeightDp(landscape: Boolean, screenHeightDp: Int): Int =
        rowHeightDp(landscape, screenHeightDp, candidateReady = false, split = false)

    /**
     * Row height for the current orientation and screen height (KP22). Landscape
     * rows stay within [MAX_SCREEN_FRACTION] of the display height, down to
     * [MIN_ROW_DP]. Candidate readiness never changes a landscape row height:
     * the 2026-12-24 vertical landscape candidate list sits in the horizontal
     * space freed by the 60% key band (centre gap or side gutter), not above
     * the grid. Portrait stays the picture's 46 dp.
     */
    fun rowHeightDp(
        landscape: Boolean,
        screenHeightDp: Int,
        candidateReady: Boolean,
        split: Boolean = false,
    ): Int {
        if (!landscape) return PORTRAIT_ROW_DP
        val half = (screenHeightDp * MAX_SCREEN_FRACTION).toInt()
        val gaps = ROW_GAP_DP * ROWS
        return ((half - gaps) / ROWS).coerceIn(MIN_ROW_DP, PORTRAIT_ROW_DP)
    }

    /** Vertical candidate strip reservation in dp (#463 §2.2). Portrait reserves
     *  the full 44 while READY; landscape reserves 0 because the vertical list
     *  lives in the centre gap (split) or side gutter (unsplit) and takes no
     *  vertical height from KP22's half-display bound. */
    fun stripHeightDp(landscape: Boolean, screenHeightDp: Int, split: Boolean, ready: Boolean): Int {
        if (!ready) return 0
        return if (landscape) 0 else CANDIDATE_STRIP_DP
    }

    /** Key grid height for a row height, in dp. */
    fun gridHeightDp(rowHeightDp: Int): Int = ROWS * rowHeightDp + ROW_GAP_DP * ROWS

    /** Keypad height = grid + vertical strip reservation, in dp. Named
     *  `keypadHeightDp` explicitly excluding the LayoutPicker toolbar above. */
    fun keypadHeightDp(
        landscape: Boolean,
        screenHeightDp: Int,
        candidateReady: Boolean,
        split: Boolean = false,
        screenWidthDp: Int = 0,
    ): Int {
        val row = rowHeightDp(landscape, screenHeightDp, candidateReady, split)
        val strip = stripHeightDp(landscape, screenHeightDp, split, candidateReady)
        return gridHeightDp(row) + strip
    }

    /** Landscape key area width in dp: 60% of the full display width. This is
     *  the visible outermost-keycap span; rowView's inter-key margins shave
     *  one ROW_GAP_DP from a contiguous key group, compensated by the layout
     *  widths below. */
    fun landscapeKeyAreaWidthDp(screenWidthDp: Int): Int =
        screenWidthDp * LANDSCAPE_KEY_AREA_PERCENT / 100

    /** Unsplit landscape: the visible 60% key band is centred inside the
     *  actual content width (root system-bar padding can narrow it below
     *  Configuration.screenWidthDp), leaving this side gutter (20% of the full
     *  display by default). KP24's percentage stays the margin mechanism; the
     *  60% band's gutter is the larger effective edge inset (all shipped
     *  settings are ≤ 8% < 20%). */
    fun landscapeSideGutterDp(
        screenWidthDp: Int,
        edgePercent: Int = EdgeMargin.DEFAULT.percent,
        contentWidthDp: Int = screenWidthDp,
    ): Int {
        val layoutBand = landscapeKeyAreaWidthDp(screenWidthDp) + ROW_GAP_DP
        return maxOf(
            edgeInsetDp(edgePercent, screenWidthDp),
            (contentWidthDp - layoutBand) / 2,
        )
    }

    /** Split landscape gap slot usable width and availability (#463 §2.2).
     *  The gap absorbs what KP24's palm margins and the two halves' outer key
     *  margins leave after the 60% visible key area. */
    fun splitCandidateWidthDp(
        screenWidthDp: Int,
        edgePercent: Int = EdgeMargin.DEFAULT.percent,
        contentWidthDp: Int = screenWidthDp,
    ): Int = (splitGapDp(screenWidthDp, edgePercent, contentWidthDp) -
        2 * SPLIT_CANDIDATE_PADDING_DP).coerceAtLeast(0)

    fun splitCandidateAvailable(
        screenWidthDp: Int,
        edgePercent: Int = EdgeMargin.DEFAULT.percent,
    ): Boolean = splitCandidateWidthDp(screenWidthDp, edgePercent) >= SPLIT_CANDIDATE_MIN_WIDTH_DP

    /** Unsplit landscape side-gutter candidate column usable width (#429). */
    fun unsplitCandidateWidthDp(
        screenWidthDp: Int,
        edgePercent: Int = EdgeMargin.DEFAULT.percent,
        contentWidthDp: Int = screenWidthDp,
    ): Int = (landscapeSideGutterDp(screenWidthDp, edgePercent, contentWidthDp) -
        2 * SPLIT_CANDIDATE_PADDING_DP).coerceAtLeast(0)

    fun unsplitCandidateAvailable(
        screenWidthDp: Int,
        edgePercent: Int = EdgeMargin.DEFAULT.percent,
        contentWidthDp: Int = screenWidthDp,
    ): Boolean = unsplitCandidateWidthDp(screenWidthDp, edgePercent, contentWidthDp) >=
        SPLIT_CANDIDATE_MIN_WIDTH_DP

    /** #463 §2.2/§8.1: whether the candidate surface has usable geometry now.
     *  Portrait needs its reserved strip while READY; split landscape needs the
     *  derived centre gap; unsplit landscape needs its side gutter. */
    fun candidateSurfaceAvailable(
        landscape: Boolean,
        screenWidthDp: Int,
        screenHeightDp: Int,
        ready: Boolean,
    ): Boolean {
        if (!ready) return false
        val split = shouldSplit(landscape, minOf(screenWidthDp, screenHeightDp))
        return when {
            split -> splitCandidateAvailable(screenWidthDp)
            landscape -> unsplitCandidateAvailable(screenWidthDp)
            else -> stripHeightDp(false, screenHeightDp, split = false, ready = true) > 0
        }
    }

    /**
     * KP23: does the grid split into a left and a right half? Landscape only
     * (the maintainer's words name landscape), and only on a display whose
     * SHORT side is tablet-sized ([SPLIT_MIN_SHORT_SIDE_DP]) — a phone in
     * landscape has no unreachable centre.
     *
     * @param shortSideDp the display's shorter side in dp. In landscape that is
     *   `Configuration.screenHeightDp`; passing the short side, never the width,
     *   is what keeps a phone's landscape from splitting.
     */
    fun shouldSplit(landscape: Boolean, shortSideDp: Int): Boolean =
        landscape && shortSideDp >= SPLIT_MIN_SHORT_SIDE_DP

    /**
     * KP23's centre gap, derived from the 2026-12-24 direction: the two visible
     * key halves together take [LANDSCAPE_KEY_AREA_PERCENT] of the full display
     * width, so the gap absorbs everything left after the KP24 palm inset on
     * each edge and the two halves' outer key margins (ROW_GAP_DP each). At
     * default 2% on a 975 dp display with zero root inset: gap = 975 - 2×19 -
     * 585 - 10 = 342 dp; each half layout width 297.5 dp and visible key-spans
     * 292.5 dp each = 585 dp total. The old 15% clamped gap (48–180 dp) is
     * superseded by the 60% key-area direction.
     */
    fun splitGapDp(
        screenWidthDp: Int,
        edgePercent: Int = EdgeMargin.DEFAULT.percent,
        contentWidthDp: Int = screenWidthDp,
    ): Int = (contentWidthDp - 2 * edgeInsetDp(edgePercent, screenWidthDp) -
        landscapeKeyAreaWidthDp(screenWidthDp) - 2 * ROW_GAP_DP).coerceAtLeast(0)

    /**
     * KP24: the margin between an outermost key and the display edge, in dp, for
     * the chosen [EdgeMargin] percentage of the display width. Used by every page
     * in every orientation — it is not a split-only value.
     */
    fun edgeInsetDp(percent: Int, screenWidthDp: Int): Int =
        (screenWidthDp * percent / 100).coerceAtLeast(0)
}

/**
 * KP24's palm margin as a SETTING — the maintainer's decision after two wrong
 * first values, verbatim (2026-11-23):
 *
 * > "24dp는 너무 커."
 *
 * > "2%만 되어도 충분히 큰 것 같고, 설정할 수 있게 만들면 다양하게 실험해 보고
 * > 최적을 찾을 수 있을 거야."
 *
 * So the number is not chosen here, it is offered: the margin is a percentage of
 * the display width, every percentage is one choice in the settings window, and
 * the maintainer's "2 %만 되어도 충분히 큰 것 같고" is the default. Each choice
 * is measured on the device by `tools/keypad-split-check.py` (the e2e sets one
 * value through the window and one through the store), so the experiment the
 * maintainer asked for is repeatable rather than a matter of memory.
 */
/**
 * KP27: what a touch press did — the service's answer, carried into the press
 * record so the log cannot disagree with what happened.
 *
 * [outcome] is `engine` (the touch engine took the key; [consumed]/[commit]/
 * [preedit] are its answer), `forwarded` (declined or secure editor: the key
 * went to the app as a key event), `none` (no input connection or no engine),
 * or `ui` (a UI action with no key event: symbol commit, mode, page, shift).
 *
 * Measured reason (2026-12-04): 1,142 presses should have reached the adapter
 * and 1,035 did; without this value the 107 (9.4 %) could not be attributed to
 * anything. A record written AFTER the answer is known needs no pairing.
 */
data class TouchOutcome(
    val outcome: String,
    val consumed: Boolean,
    val commit: String,
    val preedit: String,
)

enum class EdgeMargin(val percent: Int, val label: String) {
    NONE(0, "여백 없음"),
    ONE(1, "1 %"),
    TWO(2, "2 %"),
    THREE(3, "3 %"),
    FIVE(5, "5 %"),
    EIGHT(8, "8 %"),
    ;

    companion object {
        /** The maintainer's value — "2%만 되어도 충분히 큰 것 같고". The default
         *  is provisional in the same way: a first answer, not a ruling. */
        val DEFAULT = TWO

        /** The stored value, defaulting to [DEFAULT] (an unknown value is the
         *  default too — a store from a future version must not crash a grid). */
        fun of(percent: Int?): EdgeMargin =
            entries.firstOrNull { it.percent == percent } ?: DEFAULT
    }
}

/**
 * KP23: how one row is divided between the two halves of a split landscape
 * keypad (maintainer, 2026-11-23: "가운데 있는 키는 양쪽에 분산되어 있는 게 더
 * 효율적이야").
 *
 * Three rules, all pure so tier E1 pins them without a view:
 *
 * 1. **An even row divides in half.** 10 → 5/5, 12 → 6/6, 6 → 3/3.
 * 2. **An odd row's middle key ALTERNATES sides by row index**, starting on the
 *    left at the first odd row: `g` (row 2) → left, `b` (row 3) → right, the
 *    comma (row 4) → left. This is the maintainer's distribution rule stated as
 *    a rule: the centre column is not piled onto one side, which is what a
 *    straight column cut would do. WHICH side starts is PROVISIONAL.
 * 3. **The space bar is drawn on BOTH sides** ([SPLIT_DUPLICATED]): it is the
 *    centre key, and both thumbs need it — a single space bar pinned to one
 *    half makes the other half reach across the gap. This is also what the
 *    conventional split keyboards do (docs/DESIGN-ANDROID-KEYPAD.md §17).
 *
 * The two halves are then laid out at EQUAL width, so the gap is centred; a
 * half's keys divide their own half, which is why a 5-key half and a 4-key half
 * do not have the same key width. That is what makes them two independent
 * thumb keyboards rather than one grid with a hole.
 */
object KeypadSplit {
    /** Key ids drawn on both sides of a split (rule 3). */
    val DUPLICATED_ON_BOTH_SIDES: Set<String> = setOf("space")

    /** The left half's share of a row's centre-area keys (rule 2). */
    fun leftCount(count: Int, rowIndex: Int): Int {
        val half = count / 2
        val odd = count % 2 == 1
        val middleToLeft = rowIndex % 2 == 0
        return if (odd && middleToLeft) half + 1 else half
    }

    /** Split [row] into (left, right) for a row at [rowIndex] of its page. */
    fun split(rowIndex: Int, row: List<KeypadKey>): Pair<List<KeypadKey>, List<KeypadKey>> {
        val shared = row.filter { it.id in DUPLICATED_ON_BOTH_SIDES }
        val rest = row.filterNot { it.id in DUPLICATED_ON_BOTH_SIDES }
        val left = leftCount(rest.size, rowIndex)
        return (rest.take(left) + shared) to (shared + rest.drop(left))
    }
}

/**
 * KP21's decision, pure: does a key press give haptic feedback?
 *
 * MEASURED on the AVD (API 35, 2026-11-23), and the first reading was wrong —
 * recorded so it is not repeated. `performHapticFeedback(KEYBOARD_TAP)` was
 * called with no gate of our own and the two switches were toggled one at a
 * time; the platform's own vibration record (`dumpsys vibrator_manager`) says:
 *
 * | keyboard_vibration_enabled | haptic_feedback_enabled | recorded        |
 * |---|---|---|
 * | 1 | 1 | finished, 105 ms |
 * | 0 | 1 | finished, 103 ms |
 * | 1 | 0 | ignored_for_settings, 0 ms |
 *
 * So the platform gates the EFFECT on the public, deprecated
 * `HAPTIC_FEEDBACK_ENABLED` — and does NOT look at
 * `keyboard_vibration_enabled`, the switch the platform's Settings app writes
 * and `dumpsys` reports as `keyboardVibrationOn`. Gboard, measured the same
 * way, does the mirror image: with `keyboard_vibration_enabled=0` it does not
 * even call (no record), and with `haptic_feedback_enabled=0` it calls and lets
 * the platform ignore it. An IME therefore has to enforce the KEYBOARD switch
 * itself; the touch-feedback switch is enforced for us.
 *
 * Net effect of both gates: a key press vibrates iff the keyboard-vibration
 * switch allows it AND touch haptics are not switched off.
 *
 * The keyboard switch is a hidden Settings.System key (absent from
 * api-versions.xml), read by name; [UNSET] is the pre-Android-13 platform,
 * where the public switch is the only one and the decision falls back to it.
 */
object KeypadHaptics {
    /** The platform's keyboard-vibration switch (Settings.System, hidden key). */
    const val KEYBOARD_VIBRATION_ENABLED = "keyboard_vibration_enabled"

    /** "The setting is not present on this platform." */
    const val UNSET = -1

    fun enabled(keyboardVibration: Int, hapticFeedback: Int): Boolean =
        if (keyboardVibration != UNSET) keyboardVibration != 0 else hapticFeedback != 0
}

/**
 * KP14's delete unit for the long swipe-left gesture (maintainer 2026-11-22:
 * "key단위, 음절단위, 단어단위, 전체 삭제로 설정할 수 있어도 좋겠다").
 * [pref] is the stored value, [label] the settings window's Korean row.
 */
enum class DeleteUnit(val pref: String, val label: String) {
    KEY("key", "키 단위"),
    SYLLABLE("syllable", "음절 단위"),
    WORD("word", "단어 단위"),
    ALL("all", "전체 삭제");

    companion object {
        /** The stored value, defaulting to KEY — the least destructive unit.
         *  Provisional default; the maintainer may choose another (KP14). */
        fun of(pref: String?): DeleteUnit = entries.firstOrNull { it.pref == pref } ?: KEY

        private fun isBareConsonantJamo(c: Char): Boolean =
            c in '\u3131'..'\u314E' || c in '\u1100'..'\u1112' || c in '\u11A8'..'\u11FF'

        private fun isHangulSyllable(c: Char): Boolean = c in '\uAC00'..'\uD7A3'

        /**
         * #400 ruling (maintainer 2026-12-19, candidate B): the display after
         * one SYLLABLE delete action. A trailing bare consonant jamo after a
         * complete syllable (the measured `한ㄴ` shape) takes that jamo and the
         * preceding complete syllable together; otherwise one display character
         * is removed as before (KP14).
         */
        fun syllableDeleteTarget(display: String): String {
            if (display.isEmpty()) return display
            if (!isBareConsonantJamo(display.last())) return display.dropLast(1)
            var start = display.length
            while (start > 0 && isBareConsonantJamo(display[start - 1])) start--
            if (start > 0 && isHangulSyllable(display[start - 1])) {
                return display.substring(0, start - 1)
            }
            return display.dropLast(1)
        }

        /** The trace's last_char_jamo: NFD length of a syllable, else 1. */
        fun jamoCount(c: Char): Int =
            if (isHangulSyllable(c))
                Normalizer.normalize(c.toString(), Normalizer.Form.NFD).length
            else 1

        /** Jamo count of the display's last character; 0 for an empty display. */
        fun lastCharJamoCount(display: String): Int =
            if (display.isEmpty()) 0 else jamoCount(display.last())

        /** Input keys a display character can consume on state-dependent /
         *  compound layouts: its NFD jamo count plus a composition margin
         *  (compound vowels/jong and P2 state-dependent keys need extra presses). */
        private fun estimatedDeleteKeyBound(c: Char): Int =
            if (isHangulSyllable(c)) jamoCount(c) + 2 else maxOf(1, jamoCount(c))

        /** Upper bound on DELs needed to walk [display] to [syllableDeleteTarget].
         *  Each DEL now pops one input-key snapshot (#509), so the bound is an
         *  input-key estimate, never the bare rendered character count. */
        fun syllableDeleteDelBound(display: String): Int {
            if (display.isEmpty()) return 0
            val target = syllableDeleteTarget(display)
            var n = 0
            for (i in target.length until display.length) n += estimatedDeleteKeyBound(display[i])
            return n
        }
    }
}

/**
 * The keypad's interaction state: one-shot shift and the symbol-page memory.
 * Pure so tier E1 asserts the semantics without a view; KeypadView holds one.
 *
 * Shift is ONE-SHOT (#285's minimum, KP2's single instance): tap arms, the next
 * CHARACTER tap consumes, a second tap cancels, function keys do not consume.
 * No capslock — the state machine beyond one-shot is open (KP7).
 */
class KeypadState {
    enum class Page { TEXT, SYMBOLS, EXTENDED, MATH, EMOJI, KAOMOJI, NUMERIC }

    var page: Page = Page.TEXT
        private set
    var shiftArmed: Boolean = false
        private set

    /** KP7 (decided 2026-11-23): capslock, locked by shift's gestures. */
    var capsLocked: Boolean = false
        private set

    /** What the keycaps render: one-shot armed OR capslock locked. */
    val shiftActive: Boolean get() = shiftArmed || capsLocked

    /** The mode the symbol page was entered from (KP9's return-to-original-mode). */
    var symbolsEnteredHangul: Boolean = true
        private set

    /**
     * KP7's decided state machine: a tap while LOCKED releases capslock; a
     * tap while unlocked arms/cancels the one-shot (KP2). The gestures lock
     * ([capsLock]); "다시 shift를 누르면 해제" is the tap branch.
     */
    fun tapShift() {
        if (capsLocked) {
            capsLocked = false
        } else {
            shiftArmed = !shiftArmed
        }
    }

    /** Shift's swipe-up/long-press: lock capslock (KP7, decided 2026-11-23). */
    fun capsLock() {
        capsLocked = true
        shiftArmed = false
    }

    /**
     * The metaState a CHARACTER tap carries: capslock holds the bit across
     * keys; the one-shot is consumed by the first character tap.
     */
    fun shiftMeta(): Int {
        if (capsLocked) return KeypadModel.META_SHIFT_ON
        val meta = if (shiftArmed) KeypadModel.META_SHIFT_ON else 0
        shiftArmed = false
        return meta
    }

    /**
     * KP10's symbol-screen set navigation (decided 2026-11-23: "기호 화면에서
     * swipe-up / down으로 다음 기호 조합으로 이동"). Cycles the symbol PAGES
     * that have data, wrapping; a no-op when only one set exists. The reading
     * (pages, not row-groups) is recorded in SPEC KP10 for correction.
     */
    fun cycleSymbolSet(forward: Boolean, available: List<Page>) {
        if (page == Page.TEXT || page !in available) return
        val sets = available.filter { it != Page.TEXT }
        if (sets.size < 2) return
        val i = sets.indexOf(page)
        page = sets[(i + (if (forward) 1 else sets.size - 1)) % sets.size]
    }

    fun enterSymbols(hangulMode: Boolean) {
        page = Page.SYMBOLS
        symbolsEnteredHangul = hangulMode
        shiftArmed = false
        capsLocked = false
    }

    /**
     * KP10's page picker picked the extended page (#312). From the SYMBOL
     * screen the 한/영 return memory (KP9) is kept; from TEXT (the picker on
     * the text keypad's 기호 key) this IS the entry, so the memory is set —
     * MEASURED 2026-11-23: skipping that left the stale default and the
     * return key toggled to 한 instead of restoring 영.
     */
    fun enterExtended(hangulMode: Boolean) = enterSymbolPage(Page.EXTENDED, hangulMode)

    /**
     * KP10's picker opened a symbol page (#312). From TEXT this IS the entry,
     * so the KP9 return memory is set; from a symbol page it is kept.
     */
    fun enterSymbolPage(target: Page, hangulMode: Boolean) {
        require(target != Page.TEXT) { "a symbol page, not TEXT" }
        if (page == Page.TEXT) symbolsEnteredHangul = hangulMode
        page = target
        shiftArmed = false
        capsLocked = false
    }

    /**
     * Issue #333: a NUMBER/PHONE/DATETIME editor opens the numeric pad.
     * The return memory is set exactly as for a symbol page, so the 한/영
     * slot restores the mode this field was entered from (KP9).
     */
    fun enterNumeric(hangulMode: Boolean) {
        symbolsEnteredHangul = hangulMode
        page = Page.NUMERIC
        shiftArmed = false
        capsLocked = false
    }

    /** 기호 1 on the extended page: back to the Tier 1 symbol screen. */
    fun returnToSymbols() {
        page = Page.SYMBOLS
    }

    /** Leave the symbol pages; returns the mode to restore (KP9). */
    fun returnToText(): Boolean {
        page = Page.TEXT
        return symbolsEnteredHangul
    }

    /**
     * The service's mode changed (hardware 한/영, judgement adoption, a new
     * editor). The text grid follows the mode; a symbol page stays only while
     * the mode it was entered from still holds — a mode change under it returns
     * to text, because its return-key memory would be stale.
     */
    fun modeChanged(hangulMode: Boolean) {
        shiftArmed = false
        capsLocked = false
        if (page != Page.TEXT && hangulMode != symbolsEnteredHangul) page = Page.TEXT
    }

    /**
     * Session switch / reattach reset (FE23): transient page, shift and caps
     * state belong to the editor that was active, not to the shared keypad
     * view. A fresh editor starts on the text page with shift released.
     */
    fun resetForEditor() {
        page = Page.TEXT
        shiftArmed = false
        capsLocked = false
        symbolsEnteredHangul = true
    }
}