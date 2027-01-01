/*
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * KeypadView — the soft keypad's pixels (issue #299, TRACK-android-keypads-3).
 *
 * THE UI IS THE DECIDED MOCKUP PICTURE (KP13, maintainer 2026-11-22:
 * "docs/android-keypad-mockup.html 로 정했잖아?"). Palette, proportions, corner
 * hints and sublabels below are transcribed from that artefact — it is the
 * requirement's picture, so its values are the spec, not a theme choice. The
 * first implementation used the HUD palette and a generic grid; that deviation
 * is overturned and recorded in docs/DESIGN-ANDROID-KEYPAD.md.
 *
 * Rendering and tap dispatch ONLY: every decision (labels, rows, keycodes,
 * shift/page state, visibility) is KeypadModel's / KeypadVisibility's, and every
 * tap leaves through one of four callbacks into the service's existing paths.
 * Touch is hardware (design §1): a character tap is the (keyCode, metaState) a
 * physical key delivers, entering the SAME onKeyDown; a symbol tap is KP11's
 * direct commit, flushed first by the service.
 *
 * Accessible names, the device-tier identity channel, haptic feedback and the
 * landscape row height are THIS file's (KP20/KP21/KP22, issue #296) — they are
 * presentation, and none of them is a composition decision.
 */
package org.hunmin.ime

import android.content.Context
import android.content.res.Configuration
import android.graphics.Color
import android.graphics.Rect
import android.graphics.drawable.GradientDrawable
import android.provider.Settings
import android.util.TypedValue
import android.view.Gravity
import android.view.HapticFeedbackConstants
import android.view.View
import android.view.accessibility.AccessibilityNodeInfo
import android.widget.FrameLayout
import android.widget.LinearLayout
import android.widget.PopupWindow
import android.widget.ScrollView
import android.widget.TextView

class KeypadView(context: Context) : LinearLayout(context) {

    /** A character/function keycap tap: the shared key path's two arguments.
     *  Its answer is returned so the press record can carry the outcome (KP27);
     *  `null` means the callback was not wired, i.e. nothing was sent. */
    var onCharacterKey: ((keyCode: Int, metaState: Int) -> TouchOutcome?)? = null

    /** A symbol-page character tap: KP11's direct commit (service flushes first). */
    var onSymbol: ((String) -> Unit)? = null

    /** 한/영 on the TEXT page: the language toggle, as the strip's mode key. */
    var onToggleLanguage: (() -> Unit)? = null

    /** 한/영 on the SYMBOL page: return to the mode the page was entered from (KP9). */
    var onReturnToText: ((hangul: Boolean) -> Unit)? = null

    /** KP14: a long swipe-left from any keycap — delete, not type. */
    var onSwipeLeftDelete: (() -> Unit)? = null

    /** Swipe-left on the SPACE bar: move the cursor one step left (#312). */
    var onCursorLeft: (() -> Unit)? = null

    /** KP14/KP7: one WORD-unit delete tick (backspace long-press repeat). */
    var onWordDelete: (() -> Unit)? = null

    /** #312: the long-press hold timeout, set by the service from the setting
     *  (default [KeypadModel.LONG_PRESS_TIMEOUT_MS], provisional 200 ms). */
    var longPressTimeoutMs: Long = KeypadModel.LONG_PRESS_TIMEOUT_MS

    /** FE24 #463: a candidate chip tap; the service commits that engine index. */
    var onCandidateSelected: ((ShownCandidate) -> Unit)? = null

    /** #463 §6: the input-view root tracking max simultaneous pointers. */
    var pointerTracker: PointerTrackingRoot? = null

    /** KP28: the learned offset for one current page bucket and key id. */
    var touchOffsetProvider: ((bucket: String, keyId: String) -> TouchOffset)? = null

    /** KP28: one eligible press sample for local offset learning. */
    var onTouchSample: ((bucket: String, keyId: String, sample: TouchSample) -> Unit)? = null

    private data class KeyTarget(val view: View, val keyId: String, val bandKey: Any)
    private val keyTargets = mutableListOf<KeyTarget>()
    private var activeTouchTarget: View? = null
    private var currentBucket: String = ""
    private var geometryGeneration: Long = 0L
    private val correctionTracker = TouchCorrectionTracker()

    private var candidateReady = false
    private var candidateShown: List<ShownCandidate> = emptyList()
    private var candidateStripHolder: android.widget.LinearLayout? = null
    private var candidateStripContainer: View? = null
    private var candidateStripIsOverlay = false
    private var candidateStripVertical = false
    private var autoswitchOn = false
    /** KeypadView width the current grid was laid out from; -1 before first
     *  layout. Root system-bar padding can make it narrower than the display. */
    private var geometryWidthPx = -1


    /* Gesture timing lives here (the view owns the pointer); every DECISION
     * is KeypadModel's pure table. One handler for all keycaps; rebuild()
     * drops pending callbacks so a removed keycap never fires. */
    private val handler = android.os.Handler(android.os.Looper.getMainLooper())

    private val state = KeypadState()
    private var hangulCaps: KeypadKeycaps? = null
    private var latinCaps: KeypadKeycaps? = null
    private var symbols: SymbolScreen? = null
    private var extended: SymbolScreen? = null
    private var math: SymbolScreen? = null
    private var emoji: SymbolScreen? = null
    private var kaomoji: SymbolScreen? = null
    private var numeric: SymbolScreen? = null
    private var hangulMode = true
    /** #333/HINT-password-surface: a secure editor forces the English page; 한/영 is inert. */
    private var hintForcedEnglish = false

    /* The mockup's palette (docs/android-keypad-mockup.html :root). The picture
     * draws a light theme; night-mode adaptation is not drawn and stays open
     * (KP13 scope notes). */
    private val bg = Color.parseColor("#f4f5f7")
    private val keyBg = Color.parseColor("#ffffff")
    private val keyBorder = Color.parseColor("#d7dae0")
    private val ink = Color.parseColor("#1a1c20")        // 진하게: primary characters
    private val faint = Color.parseColor("#9aa0ab")      // 연하게: numbers
    private val hintInk = Color.parseColor("#b6bbc4")    // corner hints / sublabels
    private val fnBg = Color.parseColor("#eef0f3")
    private val fnInk = Color.parseColor("#6b7280")
    private val accent = Color.parseColor("#2f6df6")     // 한/영 · ⏎
    private val accentInk = Color.parseColor("#ffffff")
    private val spaceBg = Color.parseColor("#e9edf5")

    init {
        orientation = VERTICAL
        setBackgroundColor(bg)
        // The platform's key-click sound is the hardware keyboard's feedback;
        // a soft keypad that plays it double-clicks against the app's own.
        // Haptics is the feedback this surface DOES give (KP21) — see the
        // ACTION_DOWN branch below.
        isSoundEffectsEnabled = false
    }

    /** The active layouts' keycaps, read by the service from the engine's data. */
    fun setKeycaps(hangul: KeypadKeycaps?, latin: KeypadKeycaps?) {
        hangulCaps = hangul
        latinCaps = latin
        rebuild()
    }

    fun setSymbols(screen: SymbolScreen?) {
        symbols = screen
        rebuild()
    }

    /** KP10's symbol pages (#312): extended / math / emoji / kaomoji. */
    fun setExtended(screen: SymbolScreen?) { extended = screen; rebuild() }
    fun setMath(screen: SymbolScreen?) { math = screen; rebuild() }
    fun setEmoji(screen: SymbolScreen?) { emoji = screen; rebuild() }
    fun setKaomoji(screen: SymbolScreen?) { kaomoji = screen; rebuild() }

    /** Issue #333's numeric pad, from the app-read keypad/numeric.json. */
    fun setNumeric(screen: SymbolScreen?) { numeric = screen; rebuild() }

    /**
     * The current editor's shared hint (#333, HINT-engine-role=A1). The decision itself
     * comes from [bypassComposition] in the service; the view only presents
     * it: a secure editor shows the English QWERTY page with an inert 한/영
     * key (HINT-password-surface), a numeric/phone/datetime editor shows the numeric pad, and
     * plain text keeps the decided picture.
     */
    fun setHint(hint: EditorHint, hangul: Boolean) {
        hintForcedEnglish = hint == EditorHint.PASSWORD || hint == EditorHint.RAW
        when (hint) {
            EditorHint.NUMERIC, EditorHint.PHONE, EditorHint.DATETIME ->
                state.enterNumeric(hangul)
            else -> if (state.page == KeypadState.Page.NUMERIC) {
                val from = state.page
                state.returnToText()
                logPage(from, "hint")
            }
        }
        rebuild()
    }

    /** The symbol sets that have data — the picker lists and cycle order. */
    private fun availableSets(): List<KeypadState.Page> = buildList {
        add(KeypadState.Page.SYMBOLS)
        if (extended != null) add(KeypadState.Page.EXTENDED)
        if (math != null) add(KeypadState.Page.MATH)
        if (emoji != null) add(KeypadState.Page.EMOJI)
        if (kaomoji != null) add(KeypadState.Page.KAOMOJI)
    }

    /** The service's mode changed (toggle, judgement, new editor). */
    fun setMode(hangul: Boolean) {
        hangulMode = hangul
        state.modeChanged(hangul)
        rebuild()
    }

    private var lastShiftLogged: Pair<Boolean, Boolean>? = null

    /** #312 evaluation: page transitions with their trigger (one place per change). */
    private fun logPage(from: KeypadState.Page, trigger: String) {
        if (state.page != from) UiTraceRecorder.page(from.name, state.page.name, trigger)
    }

    /**
     * FE23 session switch / reattach: transient keypad state (symbol page,
     * shift, caps, an in-flight press) belongs to the previous editor. Drop
     * pending gesture callbacks, clear the press point and return to the text
     * page with shift released before the new editor is drawn.
     */
    fun resetForEditor() {
        handler.removeCallbacksAndMessages(null)
        clearPress()
        activeTouchTarget = null
        state.resetForEditor()
        rebuild()
    }

    /**
     * FE27 E7 / FE23 implicit teardown: hide or finish cancels pending
     * long-press/gesture runnables and discards the in-flight press without
     * changing the retained page/shift state.
     */
    fun cancelPendingGestures() {
        handler.removeCallbacksAndMessages(null)
        clearPress()
        activeTouchTarget = null
    }

    /** KP24's setting in force; the service keeps it in step with the store. */
    private var edgeMargin: EdgeMargin = EdgeMargin.DEFAULT

    /* KP27 + #463 §6: where the finger landed on the keycap, captured on
     * ACTION_DOWN, plus the additive touch fields (duration, max pointers,
     * pointer id, pressure, size). A press left over from the previous press is
     * never bundled with a new outcome — [takePress] hands it out once and
     * clears it. */
    private data class PressData(
        val x: Float, val y: Float, val w: Int, val h: Int,
        val downTime: Long, val upTime: Long, val pid: Int,
        val pressure: Float?, val size: Float?,
        val corrU: Float?, val corrV: Float?, val staticKey: String?,
        val bucket: String,
        val rootX: Float, val rootY: Float, val keyRect: TouchRect?, val generation: Long,
    )

    private var pressX = -1f
    private var pressY = -1f
    private var pressW = 0
    private var pressH = 0
    private var pressDownTime = -1L
    private var pressUpTime = -1L
    private var pressPid = -1
    private var pressPressure: Float? = null
    private var pressSize: Float? = null
    private var pressCorrU: Float? = null
    private var pressCorrV: Float? = null
    private var pressStaticKey: String? = null
    private var pressBucket: String = ""
    private var pressRootX = 0f
    private var pressRootY = 0f
    private var pressKeyRect: TouchRect? = null
    private var pressGeneration = 0L

    private fun clearPressCorrection() {
        pressCorrU = null; pressCorrV = null; pressStaticKey = null; pressBucket = ""
        pressRootX = 0f; pressRootY = 0f; pressKeyRect = null; pressGeneration = 0L
    }

    private fun clearPress() {
        pressX = -1f; pressY = -1f; pressW = 0; pressH = 0
        pressDownTime = -1L; pressUpTime = -1L; pressPid = -1
        pressPressure = null; pressSize = null
        clearPressCorrection()
    }

    private fun takePress(): PressData {
        val taken = PressData(
            pressX, pressY, pressW, pressH, pressDownTime, pressUpTime,
            pressPid, pressPressure, pressSize, pressCorrU, pressCorrV, pressStaticKey,
            pressBucket, pressRootX, pressRootY, pressKeyRect, pressGeneration,
        )
        clearPress()
        return taken
    }

    /** FE24 #463 §3.2/§4: candidate data readiness and the shown chip list.
     *  Readiness changes the reserved strip height (and landscape row height);
     *  a chip show/hide NEVER rebuilds the grid or resizes the window. */
    fun setCandidateReady(ready: Boolean) {
        if (candidateReady == ready) return
        candidateReady = ready
        rebuild()
    }

    fun setCandidates(shown: List<ShownCandidate>) {
        candidateShown = shown
        updateCandidateStrip()
    }

    /** Engine autoswitch state (#482 §5.2): the English TEXT page shows the
     *  candidate strip only while ON; Hangul page unchanged, OFF identity. */
    fun setAutoswitch(on: Boolean) {
        if (autoswitchOn == on) return
        autoswitchOn = on
        rebuild()
    }

    /** True while the strip is drawn on the current page/mode/editor. */
    fun isCandidatePageActive(): Boolean = candidatePageActive()

    private fun candidatePageActive(): Boolean =
        CandidateStripModel.pageActive(
            candidateReady = candidateReady,
            textPage = state.page == KeypadState.Page.TEXT,
            hangulMode = hangulMode,
            autoswitchOn = autoswitchOn,
            hintForcedEnglish = hintForcedEnglish,
        )

    private fun updateCandidateStrip() {
        val holder = candidateStripHolder ?: return
        holder.removeAllViews()
        val shown = candidateShown
        if (shown.isEmpty()) {
            if (candidateStripIsOverlay) {
                holder.visibility = View.GONE
                candidateStripContainer?.let { if (it !== holder) it.visibility = View.GONE }
            }
            return
        }
        if (candidateStripIsOverlay) {
            holder.visibility = View.VISIBLE
            candidateStripContainer?.let { if (it !== holder) it.visibility = View.VISIBLE }
        }
        for ((index, c) in shown.withIndex()) {
            val chip = TextView(context)
            chip.text = CandidateStripModel.chipText(c.text, c.confidencePct)
            chip.contentDescription = CandidateStripModel.contentDescription(c.text, c.confidencePct)
            chip.maxLines = CandidateStripModel.MAX_LINES
            chip.ellipsize = if (CandidateStripModel.ELLIPSIZE_END)
                android.text.TextUtils.TruncateAt.END else null
            chip.gravity = Gravity.CENTER
            chip.setTextColor(ink)
            chip.setTextSize(TypedValue.COMPLEX_UNIT_SP, 15f)
            chip.paint.isFakeBoldText = true
            chip.isClickable = true
            chip.isFocusable = true
            /* KP20 pattern: announced name is the full candidate word;
             * device-tier identity is the engine list index, not the shown
             * rank and not a keycap. */
            chip.accessibilityDelegate = object : View.AccessibilityDelegate() {
                override fun onInitializeAccessibilityNodeInfo(host: View, info: AccessibilityNodeInfo) {
                    super.onInitializeAccessibilityNodeInfo(host, info)
                    info.viewIdResourceName = CandidateStripModel.accessibilityViewId(
                        context.packageName, c.engineIndex,
                    )
                }
            }
            chip.background = GradientDrawable().apply {
                cornerRadius = dp(8).toFloat()
                setColor(keyBg)
                setStroke(dp(1), keyBorder)
            }
            chip.setPadding(dp(10), 0, dp(10), 0)
            chip.setOnClickListener { onCandidateSelected?.invoke(c) }
            val lp = if (candidateStripVertical) {
                // Landscape: stacked vertically in the 60% key band's freed
                // horizontal space; one 44 dp touch target per chip.
                LinearLayout.LayoutParams(
                    LinearLayout.LayoutParams.MATCH_PARENT,
                    dp(KeypadGeometry.CANDIDATE_STRIP_DP),
                ).apply {
                    bottomMargin = if (index < shown.lastIndex) dp(4) else 0
                }
            } else if (shown.size == 1) {
                LinearLayout.LayoutParams(
                    LinearLayout.LayoutParams.MATCH_PARENT,
                    LinearLayout.LayoutParams.MATCH_PARENT,
                )
            } else {
                LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.MATCH_PARENT, 1f)
            }
            chip.layoutParams = lp
            holder.addView(chip)
        }
    }

    private fun candidateHolder(vertical: Boolean): android.widget.LinearLayout =
        android.widget.LinearLayout(context).apply {
            orientation = if (vertical) android.widget.LinearLayout.VERTICAL
            else android.widget.LinearLayout.HORIZONTAL
            gravity = if (vertical) Gravity.TOP else Gravity.CENTER_VERTICAL
            if (vertical) setPadding(0, dp(2), 0, dp(2))
            else setPadding(dp(2), 0, dp(2), 0)
            importantForAccessibility = View.IMPORTANT_FOR_ACCESSIBILITY_YES
        }

    override fun onSizeChanged(w: Int, h: Int, oldw: Int, oldh: Int) {
        super.onSizeChanged(w, h, oldw, oldh)
        // #429 landscape geometry is measured against the full display width,
        // but root system-bar padding can make this view narrower (measured
        // phone landscape: 128 px cutout padding). Re-layout once the actual
        // content width is known so the visible 60% band holds.
        if (w > 0 && w != geometryWidthPx) {
            post { if (width > 0 && width != geometryWidthPx) rebuild() }
        }
    }

    private fun contentWidthDp(): Int {
        val config = context.resources.configuration
        if (width <= 0) return config.screenWidthDp
        return (width / resources.displayMetrics.density + 0.5f).toInt()
    }

    /** The landscape vertical candidate list scrolls inside the grid-height
     *  overlay if more candidates are shown than fit. */
    private fun verticalCandidateScroll(holder: LinearLayout): ScrollView =
        ScrollView(context).apply {
            isFillViewport = false
            isVerticalScrollBarEnabled = false
            addView(holder, android.widget.FrameLayout.LayoutParams(
                android.widget.FrameLayout.LayoutParams.MATCH_PARENT,
                android.widget.FrameLayout.LayoutParams.WRAP_CONTENT,
            ))
        }

    /**
     * KP24: the palm margin choice. Re-lays the grid out immediately, so a
     * change made in the settings window over the keyboard is visible behind
     * it.
     */
    fun setEdgeMargin(margin: EdgeMargin) {
        if (margin == edgeMargin) return
        edgeMargin = margin
        rebuild()
    }

    /**
     * Rebuild the grid.
     *
     * Public because the SERVICE calls it: a configuration change (a rotation)
     * must pick up the landscape row height — the rows read it in [rowView], so
     * nothing else has to know the orientation changed.
     */
    fun rebuild() {
        handler.removeCallbacksAndMessages(null)
        keyTargets.clear()
        activeTouchTarget = null
        geometryGeneration += 1L
        currentBucket = pageBucket()
        val sh = state.shiftArmed to state.capsLocked
        if (sh != lastShiftLogged) {
            UiTraceRecorder.shift(sh.first, sh.second)
            lastShiftLogged = sh
        }
        removeAllViews()
        candidateStripHolder = null
        candidateStripContainer = null
        candidateStripIsOverlay = false
        candidateStripVertical = false
        // KP23/KP24: one geometry and one type scale for the whole page; the
        // kaomoji branch needs them too, so they are read before the switch.
        val geometry = gridGeometry()
        val rows: List<List<KeypadKey>> = when (state.page) {
            KeypadState.Page.TEXT -> {
                val caps = if (hangulMode && !hintForcedEnglish) hangulCaps else latinCaps
                if (caps == null) emptyList() else KeypadModel.textRows(caps, state.shiftActive)
            }
            KeypadState.Page.NUMERIC ->
                numeric?.let { KeypadModel.numericRows(it) } ?: emptyList()
            KeypadState.Page.SYMBOLS ->
                symbols?.let { KeypadModel.symbolRows(it) } ?: emptyList()
            KeypadState.Page.EXTENDED ->
                extended?.let { KeypadModel.symbolRows(it) } ?: emptyList()
            KeypadState.Page.MATH ->
                math?.let { KeypadModel.symbolRows(it) } ?: emptyList()
            KeypadState.Page.EMOJI ->
                emoji?.let { KeypadModel.symbolRows(it) } ?: emptyList()
            KeypadState.Page.KAOMOJI -> {
                // KP18: a scrollable full-width LIST (a kaomoji is wider than
                // a grid key); a 5-row viewport keeps the IME window bounded.
                val scr = kaomoji
                if (scr != null) {
                    val all = KeypadModel.kaomojiRows(scr)
                    val inner = LinearLayout(context)
                    inner.orientation = VERTICAL
                    val kmScale = narrowestKeyDp(all, geometry)
                    all.filter { r -> r.any { it.kind == KeypadKey.Kind.SYMBOL } }
                        .forEachIndexed { i, row -> inner.addView(rowView(i, row, geometry, kmScale)) }
                    val scroll = ScrollView(context)
                    scroll.addView(inner, LayoutParams(LayoutParams.MATCH_PARENT, LayoutParams.WRAP_CONTENT))
                    addView(scroll, LayoutParams(LayoutParams.MATCH_PARENT, dp(255)))
                    all.filter { r -> r.none { it.kind == KeypadKey.Kind.SYMBOL } }
                        .forEachIndexed { i, row -> addView(rowView(i, row, geometry, kmScale)) }
                }
                emptyList()   // the scroll view + fixed mode row carry the page
            }
        }
        val narrowestKeyDp = narrowestKeyDp(rows, geometry)
        val config = context.resources.configuration
        val stripPage = candidatePageActive()
        val stripPlacement = CandidateStripModel.placement(
            landscape = config.orientation == Configuration.ORIENTATION_LANDSCAPE,
            screenWidthDp = config.screenWidthDp,
            screenHeightDp = config.screenHeightDp,
            candidateReady = candidateReady,
            pageActive = stripPage,
            edgePercent = edgeMargin.percent,
            contentWidthDp = contentWidthDp(),
        )
        when (stripPlacement.mode) {
            CandidateStripPlacement.Mode.SPLIT_GAP -> {
                /* KP23/#429: vertical candidate list in the wide centre gap
                 * column, no vertical charge; rows are wrapped once. */
                val frame = FrameLayout(context)
                val inner = LinearLayout(context)
                inner.orientation = VERTICAL
                for ((index, row) in rows.withIndex()) {
                    inner.addView(rowView(index, row, geometry, narrowestKeyDp))
                }
                frame.addView(inner, FrameLayout.LayoutParams(
                    FrameLayout.LayoutParams.MATCH_PARENT,
                    FrameLayout.LayoutParams.WRAP_CONTENT,
                ))
                val holder = candidateHolder(vertical = true)
                holder.visibility = if (candidateShown.isEmpty()) View.GONE else View.VISIBLE
                val scroll = verticalCandidateScroll(holder)
                scroll.visibility = holder.visibility
                candidateStripHolder = holder
                candidateStripContainer = scroll
                candidateStripIsOverlay = true
                candidateStripVertical = true
                frame.addView(scroll, FrameLayout.LayoutParams(
                    dp(stripPlacement.slotWidthDp), geometry.gridHeightPx,
                    Gravity.TOP or Gravity.CENTER_HORIZONTAL,
                ))
                addView(frame, LayoutParams(LayoutParams.MATCH_PARENT, LayoutParams.WRAP_CONTENT))
            }
            CandidateStripPlacement.Mode.SIDE_GUTTER -> {
                /* #429 unsplit landscape: the centred 60% key band leaves side
                 * gutters; the vertical candidate list sits in the right one
                 * with no vertical charge to the key grid. */
                val frame = FrameLayout(context)
                val inner = LinearLayout(context)
                inner.orientation = VERTICAL
                for ((index, row) in rows.withIndex()) {
                    inner.addView(rowView(index, row, geometry, narrowestKeyDp))
                }
                frame.addView(inner, FrameLayout.LayoutParams(
                    FrameLayout.LayoutParams.MATCH_PARENT,
                    FrameLayout.LayoutParams.WRAP_CONTENT,
                ))
                val holder = candidateHolder(vertical = true)
                holder.visibility = if (candidateShown.isEmpty()) View.GONE else View.VISIBLE
                val scroll = verticalCandidateScroll(holder)
                scroll.visibility = holder.visibility
                candidateStripHolder = holder
                candidateStripContainer = scroll
                candidateStripIsOverlay = true
                candidateStripVertical = true
                frame.addView(scroll, FrameLayout.LayoutParams(
                    dp(stripPlacement.slotWidthDp), geometry.gridHeightPx,
                    Gravity.TOP or Gravity.END,
                ).apply {
                    rightMargin = dp(KeypadGeometry.SPLIT_CANDIDATE_PADDING_DP)
                })
                addView(frame, LayoutParams(LayoutParams.MATCH_PARENT, LayoutParams.WRAP_CONTENT))
            }
            CandidateStripPlacement.Mode.ABOVE_GRID -> {
                val holder = candidateHolder(vertical = false)
                candidateStripHolder = holder
                candidateStripContainer = holder
                candidateStripIsOverlay = false
                candidateStripVertical = false
                addView(holder, LayoutParams(
                    LayoutParams.MATCH_PARENT, dp(stripPlacement.verticalHeightDp)))
                for ((index, row) in rows.withIndex())
                    addView(rowView(index, row, geometry, narrowestKeyDp))
            }
            CandidateStripPlacement.Mode.NONE -> {
                for ((index, row) in rows.withIndex())
                    addView(rowView(index, row, geometry, narrowestKeyDp))
            }
        }
        updateCandidateStrip()
    }

    /**
     * The narrowest regular key on the page, in dp: the widest row divides the
     * usable width (display minus palm margins), and in a split each half
     * divides its own share. This is what the label, hint and sublabel sizes
     * scale from (KP24).
     */
    private fun narrowestKeyDp(rows: List<List<KeypadKey>>, geometry: GridGeometry): Float {
        val config = context.resources.configuration
        val landscape = config.orientation == Configuration.ORIENTATION_LANDSCAPE
        val inset = KeypadGeometry.edgeInsetDp(edgeMargin.percent, config.screenWidthDp)
        val keyArea = KeypadGeometry.landscapeKeyAreaWidthDp(config.screenWidthDp)
        val sideWidth = when {
            geometry.split -> (keyArea + 2 * KeypadGeometry.ROW_GAP_DP) / 2f
            landscape -> (keyArea + KeypadGeometry.ROW_GAP_DP).toFloat()
            else -> (config.screenWidthDp - 2 * inset).toFloat()
        }
        var narrowest = Float.MAX_VALUE
        for (row in rows) {
            val sides = if (geometry.split) KeypadSplit.split(rows.indexOf(row), row).toList() else listOf(row)
            for (side in sides) {
                if (side.isEmpty()) continue
                val width = sideWidth / side.size - KeypadGeometry.ROW_GAP_DP
                if (width < narrowest) narrowest = width
            }
        }
        return if (narrowest == Float.MAX_VALUE) 36f else narrowest
    }

    /** The picture's ratio: 19 sp on the 36.2 dp key of a 360 dp-wide drawing. */
    private fun labelSp(narrowestKeyDp: Float): Float =
        (19f * narrowestKeyDp / 36.2f).coerceIn(14f, 19f)

    private fun hintSp(narrowestKeyDp: Float): Float =
        (10f * narrowestKeyDp / 36.2f).coerceIn(8f, 10f)

    private fun subSp(narrowestKeyDp: Float): Float =
        (9f * narrowestKeyDp / 36.2f).coerceIn(7f, 9f)

    /** KP23's decisions read once per rebuild, from the platform's configuration. */
    private class GridGeometry(
        val rowHeightPx: Int,
        val gridHeightPx: Int,
        val split: Boolean,
        val gapPx: Int,
        /** Effective outer inset: KP24's margin in portrait/split, or the
         *  centred 60% band's side gutter in unsplit landscape (#429). */
        val edgePx: Int,
    )

    private fun gridGeometry(): GridGeometry {
        val config = context.resources.configuration
        val landscape = config.orientation == Configuration.ORIENTATION_LANDSCAPE
        val shortSide = minOf(config.screenWidthDp, config.screenHeightDp)
        if (width > 0) geometryWidthPx = width
        val contentWidthDp = contentWidthDp()
        // KP23: landscape on a tablet-class display (short side >= 600 dp)
        // splits; the short side is what decides, so a phone in landscape never
        // splits. #429: in landscape the visible key band is 60% of the full
        // display width; split gap absorbs the remainder after KP24 margins
        // and the halves' outer key margins, unsplit is a centred 60% band
        // whose side gutters hold the vertical candidate list (KP24's setting
        // remains the margin mechanism).
        val split = KeypadGeometry.shouldSplit(landscape, shortSide)
        val edgeDp = when {
            !landscape || split -> KeypadGeometry.edgeInsetDp(edgeMargin.percent, config.screenWidthDp)
            else -> KeypadGeometry.landscapeSideGutterDp(
                config.screenWidthDp, edgeMargin.percent, contentWidthDp,
            )
        }
        val rowDp = KeypadGeometry.rowHeightDp(
            landscape, config.screenHeightDp, candidateReady = candidateReady, split = split,
        )
        return GridGeometry(
            // The picture: 46px keys, 5px gaps, at a 360px phone — dp for dp. In
            // landscape the row shrinks so the grid does not eat the editor
            // (KP22, KeypadGeometry); the gaps and margins stay the picture's.
            rowHeightPx = dp(rowDp),
            gridHeightPx = dp(KeypadGeometry.gridHeightDp(rowDp)),
            split = split,
            gapPx = if (split) dp(KeypadGeometry.splitGapDp(
                config.screenWidthDp, edgeMargin.percent, contentWidthDp,
            )) else 0,
            edgePx = dp(edgeDp),
        )
    }

    private fun rowView(
        index: Int,
        row: List<KeypadKey>,
        geometry: GridGeometry,
        narrowestKeyDp: Float,
    ): View {
        val line = LinearLayout(context)
        line.orientation = HORIZONTAL
        val half = dp(5) / 2f
        val sides: List<List<KeypadKey>> = if (geometry.split) {
            KeypadSplit.split(index, row).toList()
        } else {
            listOf(row)
        }
        for ((sideIndex, side) in sides.withIndex()) {
            if (sideIndex > 0) {
                // The centre gap: a fixed width, so the two halves take the
                // remaining space at equal weight and the gap stays centred.
                line.addView(View(context), LayoutParams(geometry.gapPx, geometry.rowHeightPx))
            } else if (geometry.edgePx > 0) {
                // KP23 palm margin, left edge: the outermost key is not at the
                // display edge the hand rests on.
                line.addView(View(context), LayoutParams(geometry.edgePx, geometry.rowHeightPx))
            }
            /* Each side normalises its own weights to WEIGHT_SCALE, so equal
             * half-widths are equal halves: 5 keys and 4 keys then divide their
             * own half, which is what makes them two thumb keyboards (KP23). */
            val total = side.sumOf { keyWeight(it).toDouble() }
            val bandKey = Any()
            for (key in side) {
                val lp = LayoutParams(
                    0,
                    geometry.rowHeightPx,
                    (keyWeight(key) / total * WEIGHT_SCALE).toFloat(),
                )
                lp.setMargins(half.toInt(), 0, (dp(5) - half.toInt()), dp(5))
                val keyView = keycap(key, narrowestKeyDp)
                keyTargets += KeyTarget(keyView, key.id, bandKey)
                line.addView(keyView, lp)
            }
        }
        if (geometry.edgePx > 0) {
            // The right palm margin, the mirror of the left.
            line.addView(View(context), LayoutParams(geometry.edgePx, geometry.rowHeightPx))
        }
        return line
    }

    /** A key's share of its row (or of its half, in a split — see [rowView]). */
    private fun keyWeight(key: KeypadKey): Float = when {
        key.kind == KeypadKey.Kind.FUNCTION && key.id == "space" -> 4f
        key.id == "backspace" || key.kind == KeypadKey.Kind.SHIFT -> 1.4f
        else -> 1f
    }

    private fun keycap(key: KeypadKey, narrowestKeyDp: Float): View {
        val frame = FrameLayout(context)
        // KP20: the frame carries the ANNOUNCED name; the identity the device
        // tier taps by rides the node's resource id (below), which a screen
        // reader never speaks.
        frame.contentDescription = accessibleName(key)
        frame.isClickable = true
        frame.isFocusable = true
        // Shift is the one keycap with a state; TalkBack announces it as
        // selected, and the device tier reads `selected="true"` from the node.
        frame.isSelected =
            key.kind == KeypadKey.Kind.SHIFT && state.shiftArmed
        frame.accessibilityDelegate = object : View.AccessibilityDelegate() {
            override fun onInitializeAccessibilityNodeInfo(host: View, info: AccessibilityNodeInfo) {
                super.onInitializeAccessibilityNodeInfo(host, info)
                /* The device tier's seam (KP20): the key's stable identity as
                 * the node's view-id resource name. Measured on the AVD
                 * 2026-11-23: uiautomator prints it as `resource-id` and
                 * AccessibilityNodeInfo never announces it, so the tap contract
                 * and the announced name stop being the same string. */
                info.viewIdResourceName = "${context.packageName}:id/${key.testId}"
            }
        }

        val armedShift = key.kind == KeypadKey.Kind.SHIFT && state.shiftActive
        val background = when {
            armedShift -> accent
            key.kind == KeypadKey.Kind.MODE -> accent
            key.kind == KeypadKey.Kind.FUNCTION && key.id == "enter" -> accent
            key.kind == KeypadKey.Kind.FUNCTION && key.id == "space" -> spaceBg
            key.kind == KeypadKey.Kind.FUNCTION || key.kind == KeypadKey.Kind.SHIFT ||
                key.kind == KeypadKey.Kind.SYMBOLS_PAGE -> fnBg
            else -> keyBg
        }
        val foreground = when {
            armedShift || key.kind == KeypadKey.Kind.MODE ||
                (key.kind == KeypadKey.Kind.FUNCTION && key.id == "enter") -> accentInk
            key.kind == KeypadKey.Kind.DIGIT -> faint
            key.kind == KeypadKey.Kind.FUNCTION || key.kind == KeypadKey.Kind.SHIFT ||
                key.kind == KeypadKey.Kind.SYMBOLS_PAGE -> fnInk
            else -> ink
        }
        val textSize = when (key.kind) {
            KeypadKey.Kind.CHARACTER, KeypadKey.Kind.DIGIT, KeypadKey.Kind.SYMBOL ->
                labelSp(narrowestKeyDp)
            KeypadKey.Kind.MODE, KeypadKey.Kind.SYMBOLS_PAGE -> 13f
            KeypadKey.Kind.FUNCTION -> if (key.id == "space") 13f else 14f
            KeypadKey.Kind.SHIFT -> 14f
        }
        frame.background = GradientDrawable().apply {
            cornerRadius = dp(8).toFloat()
            setColor(background)
            setStroke(dp(1), keyBorder)
        }

        val main = TextView(context)
        main.text = key.label
        main.gravity = Gravity.CENTER
        main.setTextColor(foreground)
        main.setTextSize(TypedValue.COMPLEX_UNIT_SP, textSize)
        main.paint.isFakeBoldText = true   // the picture: font-weight 700
        // WRAP_CONTENT + center: the view's bounds are the text box, so the
        // no-overlap condition (maintainer: "글자가 겹치지만 않는다면") is
        // measurable from the platform hierarchy (tools/keypad-overlap-check.py).
        frame.addView(
            main,
            FrameLayout.LayoutParams(
                FrameLayout.LayoutParams.WRAP_CONTENT,
                FrameLayout.LayoutParams.WRAP_CONTENT,
                Gravity.CENTER,
            ).apply {
                /* KP24: with the palm margin the keys are narrower, and a centred
                 * label whose glyph is wide reaches into the sublabel's
                 * bottom-left box — measured 2026-11-26: key:q 'ㅃ' [80,1829]-[98,1859]
                 * vs 'ㅂ' [90,1767]-[130,1830], a 1 px overlap. Lift the label off
                 * the sublabel's strip; the maintainer's condition is "글자가
                 * 겹치지만 않는다면", and the sublabel stays where it was ruled to
                 * stay (bottom-left, "현행 유지"). */
                bottomMargin = if (key.sub != null) dp(8) else 0
            },
        )

        // Corner hint, top-right (the picture's .hint: 11px, 롱프레스/swipe-up).
        // Decorative for a screen reader: the keycap frame above is the one
        // announced node, and the hint is a gesture affordance (#312), not the
        // key's name.
        key.hint?.let { h ->
            val tv = TextView(context)
            tv.text = h
            tv.importantForAccessibility = View.IMPORTANT_FOR_ACCESSIBILITY_NO
            tv.setTextColor(hintInk)
            // 10sp (mockup 11px): measured overlap with the 19sp main label
            // at 11sp — the no-overlap condition wins (keypad-overlap-check).
            tv.setTextSize(TypedValue.COMPLEX_UNIT_SP, hintSp(narrowestKeyDp))
            tv.paint.isFakeBoldText = true
            frame.addView(tv, FrameLayout.LayoutParams(FrameLayout.LayoutParams.WRAP_CONTENT, FrameLayout.LayoutParams.WRAP_CONTENT, Gravity.TOP or Gravity.END).apply {
                setMargins(0, dp(1), dp(3), 0)
            })
        }
        // Sublabel, bottom-left (the picture's .sub: 10px, shifted jamo).
        // Placement KEPT AS-IS by the maintainer (2026-11-22: "현행 유지"),
        // after a top-corner move was applied and reverted the same day.
        // Non-overlap with the main label is measured from the hierarchy
        // bounds (the maintainer's condition: "글자가 겹치지만 않는다면").
        key.sub?.let { s ->
            val tv = TextView(context)
            tv.text = s
            tv.importantForAccessibility = View.IMPORTANT_FOR_ACCESSIBILITY_NO
            tv.setTextColor(hintInk)
            tv.setTextSize(TypedValue.COMPLEX_UNIT_SP, subSp(narrowestKeyDp))
            frame.addView(tv, FrameLayout.LayoutParams(FrameLayout.LayoutParams.WRAP_CONTENT, FrameLayout.LayoutParams.WRAP_CONTENT, Gravity.BOTTOM or Gravity.START).apply {
                setMargins(dp(4), 0, 0, 0)
            })
        }
        frame.setOnClickListener { tap(key) }
        /* The gesture state machine (#312, KP5/KP7/KP14). One pointer, three
         * outcomes, separated by moved-vs-held-vs-released:
         *  - swipe-LEFT deletes on MOVE once long enough (KP14, immediate);
         *  - swipe-UP ARMS on MOVE past the gate, commits on UP, and a return
         *    to the origin cancels it back to a tap (KP5's layered defences);
         *  - a still hold past the system long-press timeout fires the SAME
         *    action as swipe-up (KP7's general equivalence) — except the
         *    recorded per-key exceptions (KeypadModel.gestureAction): the
         *    기호 key opens the picker, backspace repeats WORD deletion at
         *    ~0.2 s until release. Movement past jitter cancels the hold.
         * The tap fires on UP only when no gesture fired, so a key is never
         * typed AND gestured. Thresholds are provisional (KP14's shared
         * 60dp; jitter/return radii below), the decision shape is the
         * requirement. */
        var downX = 0f
        var downY = 0f
        /* Whether THIS keycap owns a live pointer. A rebuild (shift arm, page
         * move) makes the platform CANCEL the detached keycap's stream, and
         * that CANCEL carries a fresh MotionEvent — eventTime == downTime and
         * coordinates unrelated to the original touch. MEASURED 2026-11-26 in
         * the first UI trace: phantom "cancel dx=-174 dy=-60 0ms" rows after
         * every capslock/page change, which would read as failed gestures
         * during the usability evaluation. Only a live pointer's cancel is
         * an event. */
        var pointerDown = false
        var gestureFired = false
        var armed: GestureKind? = null   // SWIPE_UP / SWIPE_DOWN, commit on UP
        var wordRepeat: Runnable? = null
        val threshold = dp(60).toFloat()   // provisional (KP14); ~two key widths
        val jitter = dp(10).toFloat()      // provisional: hold-cancelling movement
        val returnRadius = dp(12).toFloat() // provisional: return-to-cancel radius
        // Configurable hunmin tuning (default 200 ms, maintainer 2026-11-26),
        // NOT the system value — see KeypadModel.LONG_PRESS_TIMEOUT_MS.
        val longPressTimeout = longPressTimeoutMs
        fun stopWordRepeat() {
            wordRepeat?.let { handler.removeCallbacks(it) }
            wordRepeat = null
        }
        val longPress = Runnable {
            if (gestureFired || armed != null || !frame.isAttachedToWindow) return@Runnable
            val lpAction = KeypadModel.gestureAction(key.kind, key.id, GestureKind.LONG_PRESS)
            UiTraceRecorder.gesture(state.page.name, key.id, key.kind.name,
                0f, 0f, longPressTimeout, "long_press", lpAction.name,
                threshold, jitter, returnRadius)
            if (lpAction == GestureAction.WORD_DELETE_REPEAT) {
                gestureFired = true
                onWordDelete?.invoke()   // first tick at the timeout
                val tick = object : Runnable {
                    override fun run() {
                        if (!frame.isAttachedToWindow) return
                        onWordDelete?.invoke()
                        handler.postDelayed(this, KeypadModel.WORD_REPEAT_INTERVAL_MS)
                    }
                }
                wordRepeat = tick
                handler.postDelayed(tick, KeypadModel.WORD_REPEAT_INTERVAL_MS)
            } else if (lpAction != GestureAction.NONE) {
                gestureFired = true
                fireGesture(key, GestureKind.LONG_PRESS, frame)
            }
        }
        frame.setOnTouchListener { v, ev ->
            when (ev.actionMasked) {
                android.view.MotionEvent.ACTION_DOWN -> {
                    /* One keyboard tap per press. The IME gates it itself
                     * because the platform ignores the KEYBOARD switch
                     * (measured: the effect still played with
                     * keyboard_vibration_enabled=0; only the deprecated
                     * haptic_feedback_enabled stops it — see KeypadHaptics).
                     * Read per press, so a change in Settings applies to the
                     * next key. The press vibrates even if the key is then
                     * swiped or declined: the touch happened, as on hardware. */
                    if (keypressHaptics()) {
                        v.performHapticFeedback(HapticFeedbackConstants.KEYBOARD_TAP)
                    }
                    /* KP27: the press point is captured here and written WITH
                     * its outcome in tap() — one line per press, after the
                     * engine answered, instead of a `ui: touch` on DOWN that a
                     * reader had to pair and a `ui: tap` that guessed. */
                    pressX = ev.x; pressY = ev.y; pressW = v.width; pressH = v.height
                    pressDownTime = ev.eventTime
                    pressUpTime = -1L
                    pressPid = ev.getPointerId(ev.actionIndex)
                    pressPressure = null; pressSize = null
                    pressBucket = currentBucket
                    val kr = Rect()
                    offsetDescendantRectToMyCoords(v, kr)
                    pressRootX = kr.left + ev.x
                    pressRootY = kr.top + ev.y
                    pressKeyRect = TouchRect(
                        kr.left.toFloat(), kr.top.toFloat(), kr.right.toFloat(), kr.bottom.toFloat(),
                    )
                    pressGeneration = geometryGeneration
                    val off = touchOffsetProvider?.invoke(currentBucket, key.id)
                    if (off != null && !off.isZero) {
                        pressCorrU = off.u; pressCorrV = off.v
                    } else {
                        pressCorrU = null; pressCorrV = null
                    }
                    if (ev.getToolType(ev.actionIndex) == android.view.MotionEvent.TOOL_TYPE_FINGER) {
                        val sz = maxOf(ev.getTouchMajor(ev.actionIndex), ev.getTouchMinor(ev.actionIndex))
                        if (sz > 0f) {
                            pressPressure = ev.getPressure(ev.actionIndex)
                            pressSize = sz
                        }
                    }
                    downX = ev.x; downY = ev.y
                    pointerDown = true
                    gestureFired = false; armed = null
                    handler.postDelayed(longPress, longPressTimeout)
                    true
                }
                android.view.MotionEvent.ACTION_MOVE -> {
                    val dx = ev.x - downX; val dy = ev.y - downY
                    if (!gestureFired) {
                        if (KeypadModel.isSwipeLeftDelete(dx, dy, threshold)) {
                            gestureFired = true
                            handler.removeCallbacks(longPress)
                            val action = KeypadModel.swipeLeftAction(key.kind, key.id)
                            UiTraceRecorder.gesture(state.page.name, key.id, key.kind.name,
                                dx, dy, ev.eventTime - ev.downTime, "swipe_left", action.name,
                                threshold, jitter, returnRadius)
                            if (action == GestureAction.CURSOR_LEFT) onCursorLeft?.invoke()
                            else onSwipeLeftDelete?.invoke()
                        } else if (KeypadModel.isSwipeUp(dx, dy, threshold)) {
                            if (armed == null) handler.removeCallbacks(longPress)
                            armed = GestureKind.SWIPE_UP   // commit on UP (KP5)
                        } else if (KeypadModel.isSwipeDown(dx, dy, threshold)) {
                            if (armed == null) handler.removeCallbacks(longPress)
                            armed = GestureKind.SWIPE_DOWN
                        } else if (armed != null && KeypadModel.returnedToOrigin(dx, dy, returnRadius)) {
                            armed = null      // aborted: back to a tap
                        }
                        if (kotlin.math.abs(dx) > jitter || kotlin.math.abs(dy) > jitter) {
                            handler.removeCallbacks(longPress)   // moved, not held
                        }
                    }
                    true
                }
                android.view.MotionEvent.ACTION_UP -> {
                    handler.removeCallbacks(longPress)
                    stopWordRepeat()
                    pointerDown = false
                    pressUpTime = ev.eventTime
                    val a = armed
                    if (!gestureFired) {
                        // #312 evaluation: the pointer outcome with its trajectory
                        // and gates — "my swipe-up became a tap" is reconstructable.
                        val dx = ev.x - downX; val dy = ev.y - downY
                        UiTraceRecorder.gesture(state.page.name, key.id, key.kind.name,
                            dx, dy, ev.eventTime - ev.downTime,
                            a?.name?.lowercase() ?: "tap",
                            if (a != null) KeypadModel.gestureAction(key.kind, key.id, a).name else "TAP",
                            threshold, jitter, returnRadius)
                        if (a != null) {
                            fireGesture(key, a, frame)
                            clearPress()
                        } else {
                            v.performClick()
                        }
                    } else {
                        // A swipe/long-press consumed the gesture: no tap record,
                        // and clear the press point so a later accessibility
                        // click cannot inherit it (#463 validation hygiene).
                        clearPress()
                    }
                    true
                }
                else -> {   // CANCEL: neither type nor gesture
                    handler.removeCallbacks(longPress)
                    stopWordRepeat()
                    if (pointerDown) {
                        UiTraceRecorder.gesture(state.page.name, key.id, key.kind.name,
                            ev.x - downX, ev.y - downY, ev.eventTime - ev.downTime,
                            "cancel", "NONE", threshold, jitter, returnRadius)
                    }
                    pointerDown = false
                    clearPress()
                    true
                }
            }
        }
        return frame
    }

    /**
     * The exception table's action for a recognised gesture (KP7/KP10).
     * WORD_DELETE_REPEAT is handled by the long-press timer, not here; NONE
     * cells are open questions, not verdicts.
     */
    private fun fireGesture(key: KeypadKey, gesture: GestureKind, anchor: View) {
        // #333: the numeric pad has no shift row and no symbol-set cycle —
        // its gestures (other than KP14's swipe-left, dispatched separately)
        // are deliberately NONE, not inherited from the text/symbol pages.
        val action = if (state.page == KeypadState.Page.NUMERIC) GestureAction.NONE
            else KeypadModel.gestureAction(key.kind, key.id, gesture)
        when (action) {
            GestureAction.SHIFTED_KEY -> fireShifted(key)
            GestureAction.SYMBOL_PICKER -> showPicker(anchor)
            GestureAction.CAPSLOCK -> { state.capsLock(); rebuild() }
            GestureAction.NEXT_SYMBOL_SET -> {
                val from = state.page
                state.cycleSymbolSet(forward = true, available = availableSets())
                logPage(from, "cycle")
                rebuild()
            }
            GestureAction.PREV_SYMBOL_SET -> {
                val from = state.page
                state.cycleSymbolSet(forward = false, available = availableSets())
                logPage(from, "cycle")
                rebuild()
            }
            else -> Unit
        }
    }

    /**
     * KP7's gesture result: the shifted form, as a PER-EVENT shift bit — the
     * one-shot state is untouched (the gesture is shift+key, not the soft
     * arming). The frequent keys' alternate is their hint (? "), the same
     * KP16 rule a shifted tap follows, committed through the symbol path.
     */
    private fun fireShifted(key: KeypadKey) {
        val alternate = KeypadModel.shiftedFrequentAlternate(key, symbols)
            ?: KeypadModel.shiftedDigitAlternate(key)
        if (alternate != null) {
            onSymbol?.invoke(alternate)
        } else {
            onCharacterKey?.invoke(key.keyCode, KeypadModel.META_SHIFT_ON)
        }
    }

    private fun tap(key: KeypadKey) {
        /* KP27: ONE line per press, after the outcome is known. For a character
         * key the outcome is the service's answer (engine / forwarded / none);
         * for a UI key it is the action itself. The point captured on
         * ACTION_DOWN rides the same line, so the cost and the geometry
         * analyses read one record each. See docs/INPUT-COST.md. */
        fun record(outcome: String, consumed: Boolean = false, commit: String = "", preedit: String = "") {
            val p = takePress()
            val touch = p.w > 0 && p.h > 0
            val dur = if (touch && p.downTime >= 0 && p.upTime >= p.downTime)
                p.upTime - p.downTime else null
            val pointers = if (touch) pointerTracker?.gestureMaxPointers?.takeIf { it > 0 } else null
            val pid = if (touch) p.pid.takeIf { it >= 0 } else null
            UiTraceRecorder.press(
                state.page.name, key.id, key.kind.name,
                p.x, p.y, p.w, p.h,
                outcome, consumed, commit, preedit,
                durMs = dur, pointers = pointers, pid = pid,
                pressure = if (touch) p.pressure else null,
                size = if (touch) p.size else null,
                corrU = if (touch) p.corrU else null,
                corrV = if (touch) p.corrV else null,
                staticKey = if (touch) p.staticKey else null,
            )
            val sample = if (touch) {
                TouchSample(
                    u = (p.x / p.w).toDouble(), v = (p.y / p.h).toDouble(),
                    outcome = outcome, pointers = pointers, pressure = p.pressure,
                    size = p.size, w = p.w, h = p.h,
                )
            } else {
                // Accessibility click (or any key action without a finger point):
                // ineligible as a geometry sample, but it still changes the
                // tracked output text so later delete/ownership mapping stays
                // aligned (w/h = 0 is rejected by eligibility).
                TouchSample(0.5, 0.5, outcome, pointers, p.pressure, p.size, 0, 0)
            }
            val isTextKey = key.kind == KeypadKey.Kind.CHARACTER ||
                key.kind == KeypadKey.Kind.DIGIT || key.kind == KeypadKey.Kind.SYMBOL ||
                (key.kind == KeypadKey.Kind.FUNCTION && key.id == "space")
            val routeBucket = p.bucket.ifEmpty { currentBucket }
            val nowMs = if (p.downTime >= 0L) p.downTime else android.os.SystemClock.uptimeMillis()
            if (isTextKey && routeBucket.isNotEmpty()) {
                val obs = TouchPressObservation(
                    bucket = routeBucket,
                    keyId = key.id,
                    kind = key.kind,
                    outcome = outcome,
                    sample = sample,
                    commit = commit,
                    preedit = preedit,
                    rootX = p.rootX,
                    rootY = p.rootY,
                    keyRect = p.keyRect,
                    generation = p.generation,
                    timeMs = nowMs,
                )
                emitTouchSamples(correctionTracker.onPress(obs))
                if (key.kind == KeypadKey.Kind.FUNCTION && key.id == "space") {
                    emitTouchSamples(correctionTracker.onBoundary(flushPreedit = false, timeMs = nowMs))
                }
            } else if (touch && p.bucket.isNotEmpty()) {
                val boundary = key.kind == KeypadKey.Kind.MODE ||
                    key.kind == KeypadKey.Kind.SYMBOLS_PAGE ||
                    (key.kind == KeypadKey.Kind.FUNCTION &&
                        key.id != "backspace" && key.id != "space")
                if (boundary) {
                    val flush = key.kind == KeypadKey.Kind.MODE ||
                        key.kind == KeypadKey.Kind.FUNCTION
                    emitTouchSamples(correctionTracker.onBoundary(flushPreedit = flush, timeMs = nowMs))
                }
                onTouchSample?.invoke(p.bucket, key.id, sample)
            } else if (!touch && (key.kind == KeypadKey.Kind.MODE ||
                    key.kind == KeypadKey.Kind.SYMBOLS_PAGE ||
                    key.kind == KeypadKey.Kind.FUNCTION)) {
                // Accessibility/UI activation without a touch point can still be
                // a word/edit boundary (enter, mode/page, navigation).
                val boundary = key.kind == KeypadKey.Kind.MODE ||
                    key.kind == KeypadKey.Kind.SYMBOLS_PAGE ||
                    (key.kind == KeypadKey.Kind.FUNCTION &&
                        key.id != "backspace" && key.id != "space")
                if (boundary) {
                    val flush = key.kind == KeypadKey.Kind.MODE ||
                        key.kind == KeypadKey.Kind.FUNCTION
                    emitTouchSamples(correctionTracker.onBoundary(flushPreedit = flush, timeMs = nowMs))
                }
            }
        }
        fun recordAnswer(answer: TouchOutcome?) {
            record(
                answer?.outcome ?: "none", answer?.consumed ?: false,
                answer?.commit ?: "", answer?.preedit ?: "",
            )
        }
        when (key.kind) {
            KeypadKey.Kind.CHARACTER, KeypadKey.Kind.DIGIT -> {
                // The one-shot shift rides the metaState, exactly as a hardware
                // Shift+key does; consuming it re-renders the plain labels.
                val meta = state.shiftMeta()
                val alternate = if (meta != 0) {
                    KeypadModel.shiftedFrequentAlternate(key, symbols)
                        ?: KeypadModel.shiftedDigitAlternate(key)
                } else null
                if (alternate != null) {
                    // The frequent keys' shift alternate is their hint (? "),
                    // not the app keymap's physical shift (< >) — measured bug.
                    onSymbol?.invoke(alternate)
                    record("ui", commit = alternate)
                } else {
                    recordAnswer(onCharacterKey?.invoke(key.keyCode, meta))
                }
                if (meta != 0) rebuild()
            }
            KeypadKey.Kind.FUNCTION ->
                // Function keys do not consume the one-shot (design §4).
                recordAnswer(onCharacterKey?.invoke(key.keyCode, 0))
            KeypadKey.Kind.SHIFT -> {
                state.tapShift()
                record("ui", commit = if (state.shiftActive) "shift-on" else "shift-off")
                rebuild()
            }
            KeypadKey.Kind.MODE ->
                if (state.page != KeypadState.Page.TEXT) {
                    // 한/영 on a symbol page or the numeric pad: return to the
                    // mode the page was entered from (KP9).
                    val from = state.page
                    val hangul = state.returnToText()
                    logPage(from, "tap")
                    onReturnToText?.invoke(hangul)
                    record("ui", commit = "return-to-text")
                    rebuild()
                } else if (!hintForcedEnglish) {
                    // #333 HINT-password-surface: a password editor's 한/영 is inert, not hidden
                    // — the KP13 grid and KP9 slots survive the forced page.
                    onToggleLanguage?.invoke()
                    record("ui", commit = "language-toggle")
                } else {
                    record("ui", commit = "language-inert")
                }
            KeypadKey.Kind.SYMBOLS_PAGE -> when (state.page) {
                KeypadState.Page.TEXT -> {
                    if (symbols == null) {
                        record("ui")   // no asset: the page cannot be drawn
                        return
                    }
                    val from = state.page
                    state.enterSymbols(hangulMode)
                    logPage(from, "tap")
                    record("ui", commit = "symbols-page")
                    rebuild()
                }
                // 기호 on its own page: the tap intentionally does nothing (the
                // gesture opens the picker) — recorded so every press is
                // counted, with no key event claimed.
                KeypadState.Page.SYMBOLS -> record("ui")
                // 기호 1 on any other symbol page: back to Tier 1 (KP9's mode row).
                else -> {
                    val from = state.page
                    state.returnToSymbols()
                    logPage(from, "tap")
                    record("ui", commit = "symbols-page-1")
                    rebuild()
                }
            }
            KeypadKey.Kind.SYMBOL -> {
                onSymbol?.invoke(key.id)
                record("ui", commit = key.id)
            }
        }
    }

    /**
     * KP10's page picker (DECIDED 2026-11-23: "페이지 선택은 기호 키 위에
     * 팝업하자"): a popup ABOVE the 기호 key, one labelled item per page that
     * has data. Data-driven — the math/emoji/kaomoji items appear when their
     * inventories are ruled and shipped, not as disabled placeholders. Tap an
     * item to open its page; tap outside to dismiss (non-focusable popup,
     * outside-touch interceptor — KP5's abort path; a focusable popup would
     * steal the IME's input focus and reset the mode, measured).
     */
    private fun showPicker(anchor: View) {
        fun openPage(target: KeypadState.Page) {
            val from = state.page
            state.enterSymbolPage(target, hangulMode)
            logPage(from, "picker")
            rebuild()
        }
        val pages = buildList {
            if (extended != null) add("확장 기호" to { openPage(KeypadState.Page.EXTENDED) })
            if (math != null) add("수식 기호" to { openPage(KeypadState.Page.MATH) })
            if (emoji != null) add("이모지" to { openPage(KeypadState.Page.EMOJI) })
            if (kaomoji != null) add("카모지" to { openPage(KeypadState.Page.KAOMOJI) })
        }
        if (pages.isEmpty()) return
        val list = LinearLayout(context)
        list.orientation = VERTICAL
        list.background = GradientDrawable().apply {
            cornerRadius = dp(8).toFloat()
            setColor(keyBg)
            setStroke(dp(1), keyBorder)
        }
        /* NON-focusable, the standard IME popup pattern: a focusable popup
         * steals the IME window's focus and can restart the input session.
         * (The mode bug measured in the picker round was the stale entry
         * memory in KeypadState.enterExtended, not this — recorded so the
         * two are not confused.) Outside touches dismiss via the interceptor
         * — KP5's abort path. */
        val popup = PopupWindow(list, kotlin.math.max(dp(160), anchor.width),
            LinearLayout.LayoutParams.WRAP_CONTENT, false)
        popup.isOutsideTouchable = true
        popup.setBackgroundDrawable(android.graphics.drawable.ColorDrawable(Color.TRANSPARENT))
        popup.elevation = dp(8).toFloat()
        popup.setTouchInterceptor { _, ev ->
            if (ev.actionMasked == android.view.MotionEvent.ACTION_OUTSIDE) {
                popup.dismiss(); true
            } else false
        }
        for ((label, open) in pages) {
            val item = TextView(context)
            item.text = label
            item.setTextColor(ink)
            item.setTextSize(TypedValue.COMPLEX_UNIT_SP, 15f)
            item.paint.isFakeBoldText = true
            item.gravity = Gravity.CENTER
            item.setPadding(dp(16), dp(12), dp(16), dp(12))
            item.setOnClickListener { popup.dismiss(); open() }
            list.addView(item, LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT))
        }
        list.measure(
            View.MeasureSpec.makeMeasureSpec(popup.width, View.MeasureSpec.EXACTLY),
            View.MeasureSpec.makeMeasureSpec(0, View.MeasureSpec.UNSPECIFIED))
        // Above the anchor: the 기호 key sits on the bottom row, so the popup
        // opens upward over the row above (its known, recorded cost).
        popup.showAsDropDown(anchor, 0, -(anchor.height + list.measuredHeight))
    }

    /**
     * KP20: what a screen reader says for a keycap — what the key DOES or types,
     * never [KeypadKey.testId].
     *
     * A character key's name is its label: the label is what the key types
     * (KP16 folds the armed alternate into it, so shift+`1` is announced `!`).
     * A functional key's glyph is not a name — `⇧` is not spoken as "shift" — so
     * it gets its action from the resource strings, which is also the only
     * localisable home for it.
     */
    internal fun accessibleName(key: KeypadKey): String = when (key.kind) {
        KeypadKey.Kind.CHARACTER, KeypadKey.Kind.DIGIT, KeypadKey.Kind.SYMBOL -> key.label
        KeypadKey.Kind.SHIFT -> context.getString(R.string.keypad_shift)
        KeypadKey.Kind.SYMBOLS_PAGE -> context.getString(R.string.keypad_symbols)
        KeypadKey.Kind.MODE -> context.getString(
            if (state.page == KeypadState.Page.SYMBOLS) R.string.keypad_return_to_mode
            else R.string.keypad_language_toggle,
        )
        KeypadKey.Kind.FUNCTION ->
            context.getString(functionNameRes(key.id), key.label)
    }

    /** The action name for a functional key; an unmapped id keeps its label. */
    private fun functionNameRes(id: String): Int = when (id) {
        "space" -> R.string.keypad_space
        "enter" -> R.string.keypad_enter
        "backspace" -> R.string.keypad_backspace
        "tab" -> R.string.keypad_tab
        "home" -> R.string.keypad_home
        "end" -> R.string.keypad_end
        "page-up" -> R.string.keypad_page_up
        "page-down" -> R.string.keypad_page_down
        "left" -> R.string.keypad_left
        "up" -> R.string.keypad_up
        "down" -> R.string.keypad_down
        "right" -> R.string.keypad_right
        /* Not reachable from the picture's rows or the symbol asset today; a
         * new functional key announces its own label rather than crash the IME
         * or invent a name. */
        else -> R.string.keypad_key
    }

    /**
     * KP21: the two settings a key press consults, in [KeypadHaptics]' order.
     * The hidden keyboard switch is read by NAME — it has no public constant
     * (measured: absent from api-versions.xml) — and a missing key is [UNSET],
     * which falls back to the public switch.
     */
    private fun keypressHaptics(): Boolean {
        fun read(name: String, fallback: Int): Int = try {
            Settings.System.getInt(context.contentResolver, name, fallback)
        } catch (e: Exception) {
            fallback
        }
        return KeypadHaptics.enabled(
            keyboardVibration = read(KeypadHaptics.KEYBOARD_VIBRATION_ENABLED, KeypadHaptics.UNSET),
            hapticFeedback = read(Settings.System.HAPTIC_FEEDBACK_ENABLED, 1),
        )
    }

    private fun emitTouchSamples(samples: List<LearnedTouchSample>) {
        if (samples.isEmpty()) return
        for (s in samples) onTouchSample?.invoke(s.bucket, s.keyId, s.sample)
    }

    /** KP28: one service delete action, for final-text filtering and retype transfer. */
    fun onSoftDelete(
        unit: String,
        path: String,
        charsBefore: Int,
        charsAfter: Int,
        delsSent: Int,
        preeditAfter: String,
    ) {
        emitTouchSamples(
            correctionTracker.onDelete(
                unit, path, charsBefore, charsAfter, delsSent, preeditAfter,
                android.os.SystemClock.uptimeMillis(),
            ),
        )
    }

    /** KP28: editor finish/focus loss — pending text is now final. */
    fun flushTouchCorrection() {
        emitTouchSamples(correctionTracker.onFlush(android.os.SystemClock.uptimeMillis()))
    }

    /** KP28: the current page/layout bucket identity (layout data id). */
    private fun pageBucket(): String {
        val dataId = when (state.page) {
            KeypadState.Page.TEXT -> {
                val caps = if (hangulMode && !hintForcedEnglish) hangulCaps else latinCaps
                caps?.id ?: ""
            }
            KeypadState.Page.SYMBOLS -> symbols?.id ?: ""
            KeypadState.Page.EXTENDED -> extended?.id ?: ""
            KeypadState.Page.MATH -> math?.id ?: ""
            KeypadState.Page.EMOJI -> emoji?.id ?: ""
            KeypadState.Page.KAOMOJI -> kaomoji?.id ?: ""
            KeypadState.Page.NUMERIC -> numeric?.id ?: ""
        }
        return TouchCorrection.bucket(state.page, dataId)
    }

    private class CorrectedChoice(
        val view: View,
        val offset: TouchOffset,
        val staticKey: String?,
    )

    /**
     * KP28: intercept only when the corrected hit rect selects a DIFFERENT key
     * from the static rect. Unchanged targets keep Android's normal dispatch
     * (multi-pointer splitting, accessibility, candidate views untouched); the
     * keycap's own DOWN captures its applied offset for the press record.
     */
    override fun dispatchTouchEvent(ev: android.view.MotionEvent): Boolean {
        val action = ev.actionMasked
        if (action == android.view.MotionEvent.ACTION_DOWN) {
            clearPressCorrection()
            activeTouchTarget = null
            val choice = correctedTarget(ev.x, ev.y)
            if (choice != null) {
                activeTouchTarget = choice.view
                pressStaticKey = choice.staticKey
                pressCorrU = choice.offset.u
                pressCorrV = choice.offset.v
                return deliverToKey(choice.view, ev)
            }
            return super.dispatchTouchEvent(ev)
        }
        val target = activeTouchTarget
        if (target != null) {
            val handled = deliverToKey(target, ev)
            if (action == android.view.MotionEvent.ACTION_UP ||
                action == android.view.MotionEvent.ACTION_CANCEL) {
                activeTouchTarget = null
            }
            return handled
        }
        return super.dispatchTouchEvent(ev)
    }

    private fun correctedTarget(x: Float, y: Float): CorrectedChoice? {
        if (keyTargets.isEmpty() || currentBucket.isEmpty()) return null
        if (insideCandidateSurface(x, y)) return null
        val provider = touchOffsetProvider ?: return null
        class Entry(
            val target: KeyTarget,
            val rect: TouchRect,
            val visible: TouchRect,
            val offset: TouchOffset,
        )
        val entries = ArrayList<Entry>()
        for (kt in keyTargets) {
            val v = kt.view
            if (v.width <= 0 || v.height <= 0 || v.visibility != View.VISIBLE) continue
            val full = rectInKeypad(v) ?: continue
            val visible = visibleRectInKeypad(v) ?: continue
            entries += Entry(kt, full, visible, provider(currentBucket, kt.keyId))
        }
        if (entries.isEmpty()) return null
        val bands = HashMap<Any, Pair<Float, Float>>()
        for (e in entries) {
            val cur = bands[e.target.bandKey]
            bands[e.target.bandKey] = if (cur == null) {
                e.rect.left to e.rect.right
            } else {
                minOf(cur.first, e.rect.left) to maxOf(cur.second, e.rect.right)
            }
        }
        val gridTop = entries.minOf { it.visible.top }
        val gridBottom = entries.maxOf { it.visible.bottom }
        val targets = entries.map { e ->
            val band = bands.getValue(e.target.bandKey)
            HitTarget(
                keyId = e.target.keyId,
                rect = e.rect,
                offset = e.offset,
                bounds = TouchRect(band.first, gridTop, band.second, gridBottom),
            )
        }
        val hit = KeypadHitTest.resolve(x, y, targets) ?: return null
        val chosen = entries[hit.index]
        val staticKeyId = hit.staticIndex?.let { entries[it].target.keyId }
        if (staticKeyId == chosen.target.keyId) return null
        return CorrectedChoice(
            chosen.target.view,
            hit.offset,
            staticKeyId ?: "",
        )
    }

    private fun rectInKeypad(view: View): TouchRect? {
        val r = Rect()
        offsetDescendantRectToMyCoords(view, r)
        if (r.right <= r.left || r.bottom <= r.top) return null
        return TouchRect(r.left.toFloat(), r.top.toFloat(), r.right.toFloat(), r.bottom.toFloat())
    }

    /** Clip a descendant's rect to its visible ancestors and this keypad. */
    private fun visibleRectInKeypad(view: View): TouchRect? {
        val r = Rect()
        offsetDescendantRectToMyCoords(view, r)
        if (!r.intersect(0, 0, width, height)) return null
        var p = view.parent
        while (p != null && p !== this) {
            if (p is View) {
                val ar = Rect()
                offsetDescendantRectToMyCoords(p, ar)
                if (!r.intersect(ar)) return null
            }
            p = p.parent
        }
        if (r.right <= r.left || r.bottom <= r.top) return null
        return TouchRect(r.left.toFloat(), r.top.toFloat(), r.right.toFloat(), r.bottom.toFloat())
    }

    private fun insideCandidateSurface(x: Float, y: Float): Boolean {
        val c = candidateStripContainer ?: return false
        if (c.visibility != View.VISIBLE || c.width <= 0 || c.height <= 0) return false
        val r = Rect()
        offsetDescendantRectToMyCoords(c, r)
        return x >= r.left && x <= r.right && y >= r.top && y <= r.bottom
    }

    private fun deliverToKey(view: View, ev: android.view.MotionEvent): Boolean {
        val r = Rect()
        offsetDescendantRectToMyCoords(view, r)
        val copy = android.view.MotionEvent.obtain(ev)
        copy.offsetLocation(-r.left.toFloat(), -r.top.toFloat())
        try {
            return view.dispatchTouchEvent(copy)
        } finally {
            copy.recycle()
        }
    }

    private fun dp(v: Int): Int =
        (v * resources.displayMetrics.density + 0.5f).toInt()

    private companion object {
        /** Weights are relative; each side sums to this so both halves match. */
        const val WEIGHT_SCALE = 1000f
    }
}