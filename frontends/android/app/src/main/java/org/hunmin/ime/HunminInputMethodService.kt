/*
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * HunminInputMethodService — the Android IME entry point.
 *
 * Lifecycle, per docs/TESTING.md tier E:
 *
 *   onCreate      extract the tables, build the ctx, remember the active layout
 *   onStartInput  build a fresh HunminAdapter for THIS editor  (two editors must
 *                 not share a composition buffer)
 *   onKeyDown     map the keycode, feed the engine, present commit + preedit
 *   onStartInputView  show a minimal status view -- see onEvaluateInputViewShown
 *
 * The hardware-keyboard path is the whole product. InputMethodService routes
 * key events to an IME through the IME's window token, and whether that routing
 * happens at all depends on the window being present: this is the single most
 * important thing to verify on a device, and it is verified rather than assumed
 * (see tools/android-e2e.sh and docs/DESIGN-FRONTEND.md Part B §3, B1).
 */
package org.hunmin.ime

import android.content.BroadcastReceiver
import android.content.Context
import android.content.Intent
import android.content.IntentFilter
import android.content.pm.ApplicationInfo
import android.content.res.Configuration
import android.inputmethodservice.InputMethodService
import android.os.SystemClock
import android.provider.Settings
import android.util.Log
import android.view.KeyEvent
import android.view.View
import android.view.inputmethod.EditorInfo
import android.view.inputmethod.InputConnection
import android.widget.LinearLayout
import androidx.core.view.ViewCompat
import androidx.core.view.WindowInsetsCompat
import java.io.File

/** hunmin.h's HUNMIN_LANGUAGE_*: the value the judgement reports and the mode
 *  the service adopts. File-level rather than companion-private so the decision
 *  below can be a pure function tier E1 drives without a service instance. */
internal const val HUNMIN_LANGUAGE_HANGUL = 0
internal const val HUNMIN_LANGUAGE_LATIN = 1

/**
 * Whether ReqMode8's judgement asks for a mode change.
 *
 * The engine answers the language the finished word was in (`take_judgement`,
 * consuming, -1 when it judged nothing); the frontend's job is to adopt it.
 * Testing "judged LATIN and we are in Hangul" instead — the form this replaced
 * — consumes the other direction and drops it, which is why E1's symmetric gate
 * line could not pass on this frontend: the second half of the sentence, typed
 * after the first switch, was judged HANGUL and lost.
 */
/** The dialect's word for a HUNMIN_LANGUAGE_*, or null for "no judgement".
 *  One spelling for `judged` and `mode` (docs/trace-spec.md, issue #374). */
internal fun languageWord(language: Int): String? = when (language) {
    HUNMIN_LANGUAGE_HANGUL -> "hangul"
    HUNMIN_LANGUAGE_LATIN -> "latin"
    else -> null
}

internal fun judgedModeDiffers(judged: Int, isHangulMode: Boolean): Boolean {
    if (judged < 0) return false
    val current = if (isHangulMode) HUNMIN_LANGUAGE_HANGUL else HUNMIN_LANGUAGE_LATIN
    return judged != current
}

class HunminInputMethodService : InputMethodService() {

    companion object {
        /** #498/FE26: FE7 two-slot pair for the hardware key path. */
        internal fun buildEnginePair(ctx: Long, hangulLayoutId: String,
            latinLayoutId: String, commitBehavior: String,
            candidateOptions: CandidateDisplayOptions): HunminAdapter =
            HunminAdapter(ctx, hangulLayoutId, latinLayoutId, commitBehavior,
                candidateOptions = candidateOptions)

        /** #498/FE26: one-slot direct Latin adapter (voice/latin paths). */
        internal fun buildLatinEngine(ctx: Long, latinLayoutId: String,
            commitBehavior: String,
            candidateOptions: CandidateDisplayOptions): HunminAdapter =
            HunminAdapter(ctx, latinLayoutId, null, commitBehavior,
                candidateOptions = candidateOptions)

        /** KP27/#515: a forwarded touch key's press record carries the text THIS
         *  key actually delivered and the layer's remaining preedit. Recording
         *  preedit as `commit` hid a stale re-commit in ui.trace. */
        internal fun forwardedTouchOutcome(delivered: String, preedit: String): TouchOutcome =
            TouchOutcome("forwarded", false, delivered, preedit)

        /** SharedPreferences key for the commit unit; values [COMMIT_WORD] / [COMMIT_SYLLABLE]. */
        const val KEY_COMMIT_BEHAVIOR = "commit_behavior"
        const val COMMIT_WORD = "word"
        const val COMMIT_SYLLABLE = "syllable"

        private const val TAG = "HunminIme"

        /**
         * Classify an EditorInfo's inputType into the SHARED [EditorHint]
         * vocabulary, then let [bypassComposition] answer the raw-delivery
         * question. Extracted from onStartInput as pure functions for two
         * reasons. They are the whole secure-editor policy in one place, and
         * they are testable from a plain JVM: an InputMethodService cannot be
         * constructed there, so an inline check in onStartInput could only
         * ever be exercised on a device.
         *
         * TYPE_NULL and TYPE_CLASS_TEXT with a password *class* are
         * deliberately NOT matched. Guessing at those produces a plain editor
         * that silently stops composing, which is a worse failure than the one
         * being fixed; the variations below are what the platform actually
         * sets for a password field.
         *
         * The constants are spelled out because android.view.inputmethod
         * .EditorInfo cannot be touched from a unit test without a device
         * runtime, and the values are fixed by the framework. Verified with
         * `javap -p -v -constants` against android.jar (API 35, 2026-10-13):
         *   TYPE_MASK_VARIATION                    = 4080   (0xff0)
         *   TYPE_TEXT_VARIATION_PASSWORD           = 128    (0x80)
         *   TYPE_TEXT_VARIATION_VISIBLE_PASSWORD   = 144    (0x90)
         *   TYPE_TEXT_VARIATION_WEB_PASSWORD       = 224    (0xe0)
         *   TYPE_NUMBER_VARIATION_PASSWORD         = 16     (0x10)
         *
         * NOTE THE MASK IS 0xff0, NOT 0xfff. The variation field occupies bits
         * 4..11 and the mask covers exactly those; a 0xfff mask also takes bit
         * 3. Writing 0xfff here was measured wrong: SecureEditorTest failed on
         * "0x80 must survive the mask", and the production guard would have
         * mis-read a password editor as plain in the field.
         */
        private const val TYPE_MASK_VARIATION = 0xff0
        private const val TYPE_MASK_CLASS = 0xf
        private const val VARIATION_PASSWORD = 0x80
        private const val VARIATION_VISIBLE_PASSWORD = 0x90
        private const val VARIATION_WEB_PASSWORD = 0xe0
        private const val CLASS_TEXT = 0x1
        private const val CLASS_NUMBER = 0x2
        private const val CLASS_PHONE = 0x3
        private const val CLASS_DATETIME = 0x4
        private const val VARIATION_NUMBER_PASSWORD = 0x10
        private const val VARIATION_EMAIL_ADDRESS = 0x20
        private const val VARIATION_WEB_EMAIL_ADDRESS = 0xd0
        private const val VARIATION_URI = 0x10

        /**
         * The platform signal -> the shared [EditorHint] vocabulary (HINT-engine-role=A1).
         * Pure over an int so it is JVM-testable; no EditorInfo in a unit test.
         * Plain text is the fail-open default — an unmapped variation must
         * leave composition alone.
         */
        internal fun hintForInputType(inputType: Int): EditorHint {
            val cls = inputType and TYPE_MASK_CLASS
            val variation = inputType and TYPE_MASK_VARIATION
            return when {
                // A class-NUMBER password is a PIN field: the field masks its
                // content and the trace must not record it (#333's risk).
                cls == CLASS_NUMBER && variation == VARIATION_NUMBER_PASSWORD ->
                    EditorHint.PASSWORD
                cls == CLASS_TEXT && variation in setOf(
                    VARIATION_PASSWORD, VARIATION_VISIBLE_PASSWORD, VARIATION_WEB_PASSWORD
                ) -> EditorHint.PASSWORD
                // TYPE_NULL (inputType == 0): keep hunmin's measured fail-open
                // reading (compose, HINT-type-null open) — it is a RAW candidate only where
                // the maintainer rules otherwise.
                inputType == 0 -> EditorHint.PLAIN
                cls == CLASS_NUMBER -> EditorHint.NUMERIC
                cls == CLASS_PHONE -> EditorHint.PHONE
                cls == CLASS_DATETIME -> EditorHint.DATETIME
                cls == CLASS_TEXT && variation in setOf(
                    VARIATION_EMAIL_ADDRESS, VARIATION_WEB_EMAIL_ADDRESS
                ) -> EditorHint.EMAIL
                cls == CLASS_TEXT && variation == VARIATION_URI -> EditorHint.URI
                else -> EditorHint.PLAIN
            }
        }

        internal fun isSecureEditorInputType(inputType: Int): Boolean =
            bypassComposition(hintForInputType(inputType))

        /** EditorInfo.IME_FLAG_NO_PERSONALIZED_LEARNING (API 24+); spelled as
         *  an int so the pure decision is JVM-testable (FE25 secure fields). */
        const val FLAG_NO_PERSONALIZED_LEARNING = 0x01000000

        /** FE25 15 s ingest timer while the runtime is alive (service handler). */
        const val SUGGESTION_INGEST_TIMER_MS = 15_000L

        internal fun shouldSuggestionTimerRun(
            enabled: Boolean,
            secureEditor: Boolean,
            windowVisible: Boolean = true,
        ): Boolean = enabled && !secureEditor && windowVisible

        /** #463 §7: debug builds discover a sideloaded candidate tree in
         *  filesDir/hunmin-candidate only when the app is debuggable AND the
         *  directory exists; release builds always pass null/one shipped root. */
        internal fun extraCandidateRootFor(
            filesDir: File, debuggable: Boolean,
            exists: Boolean = File(filesDir, "hunmin-candidate").exists(),
        ): File? = if (debuggable && exists) File(filesDir, "hunmin-candidate") else null

        /** hunmin.h HUNMIN_KEY_* for the touch key cap's key id (#463 §3.2):
         *  characters are TEXT; named navigation/enter keys carry their id. */
        internal fun touchEngineKeyId(keyCode: Int): Int = when (keyCode) {
            19 -> 1  // HUNMIN_KEY_UP
            20 -> 2  // HUNMIN_KEY_DOWN
            21 -> 3  // HUNMIN_KEY_LEFT
            22 -> 4  // HUNMIN_KEY_RIGHT
            92 -> 5  // HUNMIN_KEY_PAGE_UP
            93 -> 6  // HUNMIN_KEY_PAGE_DOWN
            66 -> 7  // HUNMIN_KEY_ENTER
            111 -> 8 // HUNMIN_KEY_ESCAPE
            else -> 0 // HUNMIN_KEY_TEXT
        }

        internal fun isSecureEditorInfo(inputType: Int, imeOptions: Int): Boolean =
            isSecureEditorInputType(inputType) ||
                (imeOptions and FLAG_NO_PERSONALIZED_LEARNING) != 0

        /**
         * The layout to start in. Matches the fcitx5 addon's default so the two
         * frontends agree on what an unconfigured install types.
         */
        const val DEFAULT_LAYOUT = "sin3-p2"

        /**
         * The Latin half's default. The only latin layout today
         * (`docs/SPEC-SCHEMA.md`'s `mode` field), and what the service used to
         * hardcode for `latinEngine`.
         */
        const val DEFAULT_LATIN_LAYOUT = "us-qwerty"

        /** Broadcast action that toggles the tier E3 trace sink. */
        const val ACTION_TRACE = "org.hunmin.ime.TRACE"

        /** Where the trace is written, inside filesDir so `run-as` can read it. */
        const val TRACE_FILE = "e3.trace"

        /** The UI-layer trace (#312 evaluation): gestures, symbols, pages. */
        const val UI_TRACE_FILE = "ui.trace"

        /** Remembered while a trace is wanted, so a recreated service resumes it. */
        const val TRACE_PREF_CASE = "trace_case"
        const val TRACE_PREF_SOURCE = "trace_source"

        /** Shared prefs file: also read by TraceToggleReceiver (#312). */
        const val PREFS = HunminPrefs.FILE
        /**
         * The pre-two-mode key. Read once for migration and never written
         * again: a device that stored `layout = sin3-p2-yet` under the old
         * single-layout scheme must not lose that choice to an upgrade.
         */
        private const val KEY_LAYOUT = "layout"
        private const val KEY_LAYOUT_HANGUL = "layout_hangul"
        private const val KEY_LAYOUT_LATIN = "layout_latin"
        private const val KEY_TOOLBAR_STYLE = "input_view_style"
        private const val KEY_HANGUL_MODE = "hangul_mode"

        /**
         * The platform's persistence for a value the ENGINE owns
         * (docs/SPEC-MODES.md §ReqMode13): the layer is rebuilt per editor and its
         * ic starts OFF, so this is what carries the choice to the next one.
         * Only the read-back is written here, never the request.
         */
        private const val KEY_AUTOSWITCH = HunminPrefs.AUTOSWITCH
    }

    /** Per-editor session retained across a temporary app/window switch
     *  (FE23, issue #518). The active editor's fields
     *  are the service's properties below; parked sessions keep their own
     *  layers, snapshots and candidate state until restored or retired. */
    private class EditorSession(val token: Long) {
        var engine: HunminAdapter? = null
        var latinEngine: HunminAdapter? = null
        var touchEngine: HunminAdapter? = null
        var candidate: CandidateEditorState = CandidateEditorState()
        var hint: EditorHint = EditorHint.PLAIN
        var secure: Boolean = false
        var hangulMode: Boolean = true
        var closed: Boolean = false

        /** Bounded host-text fingerprint captured when this session is parked;
         *  used by the FE23 same-document continuity gate on restore. */
        var hostFingerprint: FieldTextFingerprint? = null
    }

    private val editorSessions = EditorSessionStore<EditorSession>()
    private val activeEditor: EditorSession? get() = editorSessions.active
    /** Monotonic live-session identity for origin binding (FE8/FE23). */
    private var nextEditorToken: Long = 0L
    /** FE27 E7: a hidden IME window must not keep reposting the ingest timer. */
    private var windowHidden: Boolean = false

    /** One engine per InputConnection; rebuilt for a fresh editor. */
    private var engine: HunminAdapter?
        get() = activeEditor?.engine
        set(value) { activeEditor?.engine = value }

    /** FE25 shared suggestion-record hook (#463 §5.4): when the build flag is
     *  ON the integration is constructed once and kept alive while opt-in is
     *  OFF (setEnabled controls writes); the generated wiring is null when the
     *  flag is OFF, so default builds carry no writer class/markers. */
    private var suggestionWriter: SuggestionRecordIntegration? = null
    private var suggestionEnabledApplied: Boolean = false
    /* #339 deferred mixed owner-thread FE25 precommit context. */
    private var mixedLastOfferUs: ULong = 0uL
    private var mixedLastWallMs: ULong = 0uL
    private var suggestionSecureApplied: Boolean? = null
    private var attachedSuggestionLayer: Long = 0L
    private var suggestionLayoutsPrepared: Boolean = false
    private val suggestionHandler = android.os.Handler(android.os.Looper.getMainLooper())
    private val suggestionTimer = object : Runnable {
        override fun run() {
            suggestionWriter?.timerTick(nowUs())
            if (!windowHidden &&
                shouldSuggestionTimerRun(suggestionEnabledApplied, isSecureEditor))
                suggestionHandler.postDelayed(this, SUGGESTION_INGEST_TIMER_MS)
        }
    }

    private fun nowUs(): ULong = TraceSession.nowUs().coerceAtLeast(0L).toULong()

    private fun suggestionOptInPref(): Boolean = try {
        getSharedPreferences(PREFS, MODE_PRIVATE)
            .getBoolean(HunminPrefs.SUGGESTION_RECORD_ENABLED, false)
    } catch (e: Exception) {
        false
    }

    /** Build-flag-gated integration, constructed once and kept alive while
     *  opt-in is OFF (#463 §5.4). Null in default builds. */
    private fun ensureSuggestionIntegration(): SuggestionRecordIntegration? {
        if (!HunminSuggestionBuildFlag.ENABLED) return null
        suggestionWriter?.let { return it }
        TraceSession.begin()
        return createSuggestionRecordIntegration(filesDir, false)?.also { suggestionWriter = it }
    }

    /** Keep the shared session alive while either trace sink OR the FE25
     *  writer is armed (#463 §5.1, B3): TraceSession.begin() when the build
     *  flag is armed/opt-in enabled, end() when both are off/destroyed. */
    private fun syncTraceSessionAlive() {
        if (HunminTraceRecorder.isEnabled || UiTraceRecorder.isEnabled ||
            suggestionEnabledApplied || (HunminSuggestionBuildFlag.ENABLED && suggestionWriter != null)) {
            TraceSession.begin()
        } else {
            TraceSession.end()
        }
    }

    /** Detach the production touch candidate layer on the main thread before
     *  any executor/handle retirement or layer free (#468). */
    private fun detachSuggestionLayer() {
        val integ = suggestionWriter
        val layer = attachedSuggestionLayer
        if (integ != null && layer != 0L) {
            integ.detachLayer(layer)
        }
        attachedSuggestionLayer = 0L
        suggestionLayoutsPrepared = false
    }

    /** Prepare active Hangul/Latin/keypad layout digests off the key path. */
    private fun prepareSuggestionLayouts() {
        if (!suggestionEnabledApplied || isSecureEditor) return
        val integ = suggestionWriter ?: return
        val layouts = linkedSetOf(
            KeypadModel.SOFT_HANGUL_LAYOUT,
            KeypadModel.SOFT_LATIN_LAYOUT,
            layoutId,
            latinLayoutId,
        )
        var ok = true
        for (layout in layouts) {
            if (layout.isNotEmpty() && integ.prepareLayout(layout) != 0) ok = false
        }
        suggestionLayoutsPrepared = ok
    }

    /** Attach the production touch candidate layer to the single ingest handle
     *  and prepare its layouts; OFF/secure keeps the provider detached. */
    private fun attachSuggestionLayer() {
        if (!suggestionEnabledApplied || isSecureEditor) {
            detachSuggestionLayer()
            return
        }
        val integ = suggestionWriter ?: return
        val layer = touchEngine?.layerHandle() ?: 0L
        if (layer == 0L) return
        if (attachedSuggestionLayer != 0L && attachedSuggestionLayer != layer)
            detachSuggestionLayer()
        if (attachedSuggestionLayer != layer) {
            if (integ.attachLayer(layer) == 0) attachedSuggestionLayer = layer
        }
        if (!suggestionLayoutsPrepared) prepareSuggestionLayouts()
    }

    /** Queue one non-secure enabled Hangul text key press on the input thread. */
    private fun noteSuggestionLiveKey(keyBase: Int, layout: String) {
        if (!suggestionEnabledApplied || isSecureEditor) return
        if (keyBase == 0 || layout.isEmpty()) return
        suggestionWriter?.liveKey(layout, keyBase)
    }

    /** Secure-field transition and 15 s timer for the suggestion record. */
    private fun syncSuggestionRecordHook() {
        suggestionHandler.removeCallbacks(suggestionTimer)
        val integ = ensureSuggestionIntegration() ?: return
        val optIn = suggestionOptInPref()
        if (optIn != suggestionEnabledApplied) {
            if (!optIn) detachSuggestionLayer()
            if (optIn) TraceSession.begin()
            integ.setEnabled(optIn, nowUs())
            suggestionEnabledApplied = optIn
        }
        val us = nowUs()
        if (suggestionSecureApplied != isSecureEditor) {
            if (isSecureEditor) detachSuggestionLayer()
            integ.setSecureField(isSecureEditor, us)
            suggestionSecureApplied = isSecureEditor
        }
        if (suggestionEnabledApplied && !isSecureEditor) {
            attachSuggestionLayer()
        } else {
            detachSuggestionLayer()
        }
        if (!windowHidden &&
            shouldSuggestionTimerRun(suggestionEnabledApplied, isSecureEditor))
            suggestionHandler.postDelayed(suggestionTimer, SUGGESTION_INGEST_TIMER_MS)
        syncTraceSessionAlive()
    }

    /** Settings bus (#463 §5.4): the opt-in toggle and reset path. */
    private fun setSuggestionOptIn(on: Boolean) {
        getSharedPreferences(PREFS, MODE_PRIVATE).edit()
            .putBoolean(HunminPrefs.SUGGESTION_RECORD_ENABLED, on).apply()
        if (on) TraceSession.begin()
        syncSuggestionRecordHook()
        if (!on) syncTraceSessionAlive()
    }

    private fun resetSuggestionRecord() {
        val integ = ensureSuggestionIntegration()
        detachSuggestionLayer()
        if (integ != null) {
            integ.reset(nowUs())
        } else {
            resetSuggestionRecordFiles(filesDir)
        }
    }

    // ---------------------------------------------------- FE24 candidate surface

    /** Read-only person-owned user dictionary path (#482 §2.4): app-private
     *  filesDir/user-words.txt, never an asset. Missing file is normal. */
    private fun userWordsFile(): File = File(filesDir, "user-words.txt")

    private fun loadUserWords(adapter: HunminAdapter?) {
        val a = adapter ?: return
        when (val rc = a.loadUserWords(userWordsFile().absolutePath)) {
            1 -> Log.d(TAG, "hunmin: user-words.txt loaded")
            -1 -> Unit // absent is the normal initial state (#482 §2.4)
            else -> Log.w(TAG, "hunmin: user-words.txt malformed or over cap; user words ignored")
        }
    }

    private fun candidateSurfaceAvailableNow(): Boolean {
        val cfg = resources.configuration
        return KeypadGeometry.candidateSurfaceAvailable(
            landscape = cfg.orientation == Configuration.ORIENTATION_LANDSCAPE,
            screenWidthDp = cfg.screenWidthDp,
            screenHeightDp = cfg.screenHeightDp,
            ready = candidateLifecycle.state == CandidateState.READY,
        )
    }

    private fun startCandidatePrepare() {
        val c = ctx
        if (c == 0L) {
            candidateLifecycle.markAbsent()
            keypad?.setCandidateReady(false)
            return
        }
        val gen = candidateLifecycle.beginPrepare()
        if (gen == 0) return
        candidatePrepareExecutor.submit {
            if (candidatePrepareExecutor.isClosed) return@submit
            val ok = HunminNativeBridge.nativeCtxCandidatePrepare(
                c, CandidateSurfaceIds.SURFACE_NAME, CandidateSurfaceIds.LAYOUT_ID,
            )
            candidateHandler.post {
                if (!candidateLifecycle.applyPrepare(gen, ok)) return@post
                if (!ok) Log.i(TAG, "hunmin: candidate data absent; candidate surface disabled")
                keypad?.setCandidateReady(
                    candidateLifecycle.state == CandidateState.READY && !isSecureEditor &&
                        candidateSurfaceAvailableNow(),
                )
                touchEngine?.setFe24ListState(false)
            }
        }
    }

    /** Cancel pending prepare and join the executor before layers/ctx free. */
    private fun closeCandidateExecutor() {
        candidateLifecycle.cancelPrepare()
        candidatePrepareExecutor.close()
    }

    private fun candidateActive(): Boolean =
        !isSecureEditor && keypad?.isCandidatePageActive() == true &&
            candidateLifecycle.canRefresh(
                layerUsable = touchEngine?.isUsable == true,
                surfaceAvailable = candidateSurfaceAvailableNow(),
            )

    private fun traceDismissed(prev: List<ShownCandidate>) {
        if (prev.isEmpty()) return
        for (c in prev)
            UiTraceRecorder.candidate("dismissed", c.rank, c.engineIndex, c.kind, prev.size)
    }

    private fun clearChipOnly(emitDismissed: Boolean = true) {
        val prev = candidateLifecycle.takeShown()
        if (emitDismissed) traceDismissed(prev)
        keypad?.setCandidates(emptyList())
        touchEngine?.setFe24ListState(false)
    }

    private fun presentCandidates(shown: List<ShownCandidate>) {
        candidateLifecycle.show(shown)
        keypad?.setCandidates(shown)
        touchEngine?.setFe24ListState(shown.isNotEmpty(), shown.firstOrNull()?.engineIndex ?: -1)
        for (c in shown)
            UiTraceRecorder.candidate("shown", c.rank, c.engineIndex, c.kind, shown.size)
    }

    private fun snapshotCandidates(e: HunminAdapter): CandidateSnapshot {
        val count = e.candidateCount()
        val entries = ArrayList<CandidateEntry>(count.coerceAtLeast(0))
        for (i in 0 until count) {
            entries.add(
                CandidateEntry(
                    engineIndex = i,
                    text = e.candidateText(i),
                    kind = e.candidateKind(i),
                    cause = e.candidateCause(i),
                    firstError = e.candidateFirstError(i),
                    guard = e.candidateGuard(i),
                    score = e.candidateScore(i),
                    margin = e.candidateMargin(),
                    frequency = e.candidateFeature(i, "frequency"),
                    recent = e.candidateFeature(i, "recent"),
                    context = e.candidateFeature(i, "context"),
                    editCost = e.candidateFeature(i, "edit_cost"),
                    distance0 = e.candidateFeature(i, "distance0"),
                    language = e.candidateLanguage(i),
                    sourceKind = e.candidateSourceKind(i),
                    opposite = e.candidateOpposite(i),
                ),
            )
        }
        val shownMax = e.candidateShownMax()
        val showExact = e.candidateShowExact()
        // #482 M7: the engine shown mapping is the single source of truth for
        // rows, ranks and confidence; no frontend-side guard/option filter.
        val shownCount = e.candidateShownCount().coerceIn(0, 8)
        val indices = ArrayList<Int>(shownCount)
        for (rank in 0 until shownCount) {
            val ei = e.candidateShownIndex(rank)
            if (ei < 0 || ei >= count) break
            indices.add(ei)
        }
        val byIndex = entries.associateBy { it.engineIndex }
        val listGeneration = e.candidateListGeneration().toULong()
        val shown = CandidatePresenter.fromEngine(indices, byIndex) { i ->
            e.candidateConfidence(i)
        }.map { it.copy(listGeneration = listGeneration) }
        return CandidateSnapshot(
            entries = entries,
            listGuard = e.candidateListGuard(),
            typedWord = e.candidateTypedWord(),
            typedKeyCount = e.candidateTypedKeyCount(),
            modelVersion = e.candidateModelVersion(),
            shownMax = shownMax,
            showExact = showExact,
            shown = shown,
            listGeneration = listGeneration,
        )
    }

    /** #339: the touch engine's deferred mixed publish calls this on the
     *  owner thread before engine commit (FE25 precommit, fail-closed) and
     *  after commit (present). */
    private val touchMixedHost = object : HunminAdapter.MixedPublishHost {
        override fun precommitMixed(staged: CandidateSnapshot): Boolean {
            if (!suggestionEnabledApplied || isSecureEditor) return true
            val integ = suggestionWriter ?: return true
            val e = touchEngine ?: return false
            if (staged.shown.isEmpty()) return false
            val byIndex = staged.entries.associateBy { it.engineIndex }
            val entries = ArrayList<CandidateOfferEntry>(staged.shown.size)
            for (sc in staged.shown) {
                val ent = byIndex[sc.engineIndex] ?: return false
                entries.add(CandidateOfferEntry(
                    rank = sc.rank, engineIndex = sc.engineIndex, text = sc.text,
                    kind = ent.kind, cause = ent.cause, firstError = ent.firstError,
                    guard = ent.guard, listGuard = staged.listGuard,
                    typedKeyCount = staged.typedKeyCount, score = ent.score,
                    frequency = ent.frequency, recent = ent.recent,
                    context = ent.context, editCost = ent.editCost,
                    distance0 = ent.distance0, language = ent.language,
                    sourceKind = ent.sourceKind, confidencePct = sc.confidencePct,
                    modeChange = "none",
                ))
            }
            val baseModel = integ.baseModelVersion(staged.modelVersion)
            if (baseModel.isEmpty()) return false
            val mode = if (e.isHangulLanguage()) "hangul" else "latin"
            val handle = candidateLifecycle.pendingHandle
            val sid = handle?.sid ?: candidateLifecycle.nextRoundId()
            val eventUs = nowUs()
            val suggestionUs = handle?.suggestionUs ?: mixedLastOfferUs
            val elapsedLatUs =
                if (suggestionUs != 0uL && eventUs >= suggestionUs)
                    eventUs - suggestionUs else 0uL
            val round = CandidateOfferRound(
                sid = sid, modelVersion = baseModel, typedWord = staged.typedWord,
                prevWord = null, latUs = elapsedLatUs, entries = entries,
                shownCount = entries.size,
                layout = CandidateSurfaceIds.LAYOUT_ID,
                latinLayout = CandidateSurfaceIds.LATIN_LAYOUT_ID,
                mode = mode,
            )
            if (handle != null) {
                return integ.precommitReplaceShownRoundAtV2(handle, round, eventUs)
            }
            val created = integ.precommitNewRoundAtV2(
                round, mixedLastOfferUs, mixedLastWallMs, eventUs,
            ) ?: return false
            candidateLifecycle.setHandle(created)
            return true
        }

        override fun mixedPublished(epoch: Long) {
            val e = touchEngine ?: return
            if (!candidateActive()) {
                clearChipOnly()
                return
            }
            val snap = snapshotCandidates(e)
            if (snap.shown.isEmpty()) {
                clearChipOnly()
                return
            }
            presentCandidates(snap.shown)
        }

        override fun mixedPublishFailed(afterPrecommit: Boolean) {
            if (!afterPrecommit) return
            if (!suggestionEnabledApplied || isSecureEditor) return
            val integ = suggestionWriter ?: return
            val h = candidateLifecycle.takeHandle() ?: return
            val us = nowUs()
            val dt = if (us >= h.suggestionUs) (us - h.suggestionUs) / 1000uL else 0uL
            for (rk in 0 until h.on) integ.settle(h, rk, "unknown", dt, null, null)
            clearChipOnly()
        }
    }

    private fun attachTouchMixedHost() {
        touchEngine?.mixedHost = touchMixedHost
    }

    /** Refresh after a touch key once READY (#463 §3.2/§5.3). Timing covers
     *  candidate_refresh through the final accessor read; prepare/UI/writer are
     *  excluded. */
    private fun refreshCandidates(observedWord: String? = null, restoreOnly: Boolean = false) {
        val e = touchEngine
        if (e == null || !candidateActive()) {
            clearChipOnly()
            return
        }
        val refreshOfferUs = nowUs()
        val refreshWallMs = System.currentTimeMillis().toULong()
        val startNs = System.nanoTime()
        val refreshed = e.candidateRefresh()
        val snap = if (refreshed > 0) snapshotCandidates(e) else null
        val latUs = ((System.nanoTime() - startNs) / 1000L).coerceAtLeast(0L).toULong()
        mixedLastOfferUs = refreshOfferUs
        mixedLastWallMs = refreshWallMs
        /* #509: observed final typed word from the restored state. An observed
         * empty word is "" (valid for delete-all FE25 record), never null. */
        val observed = observedWord ?: e.candidateTypedWord()
        if (refreshed <= 0 || snap == null || snap.shown.isEmpty()) {
            val boundaryUs = nowUs()
            val old = candidateLifecycle.takeHandle()
            if (old != null) suggestionWriter?.roundBoundary(old, observed, boundaryUs)
            clearChipOnly()
            return
        }
        clearChipOnly()
        val boundaryUs = nowUs()
        val old = candidateLifecycle.takeHandle()
        val integ = suggestionWriter
        if (old != null && integ != null) {
            integ.roundBoundary(old, observed, boundaryUs)
            integ.ingest(boundaryUs)
        }
        val shown = snap.shown
        val byIndex = snap.entries.associateBy { it.engineIndex }
        val offerEntries = shown.map { sc ->
            val ent = byIndex.getValue(sc.engineIndex)
            CandidateOfferEntry(
                rank = sc.rank, engineIndex = sc.engineIndex, text = sc.text,
                kind = ent.kind, cause = ent.cause, firstError = ent.firstError,
                guard = ent.guard, listGuard = snap.listGuard,
                typedKeyCount = snap.typedKeyCount, score = ent.score,
                frequency = ent.frequency, recent = ent.recent,
                context = ent.context, editCost = ent.editCost,
                distance0 = ent.distance0,
                language = ent.language,
                sourceKind = ent.sourceKind,
                confidencePct = sc.confidencePct,
                modeChange = "none",
            )
        }
        val offerUs = nowUs()
        val wallMs = System.currentTimeMillis().toULong()
        val touchMode = if (e.isHangulLanguage()) "hangul" else "latin"
        val baseModel = integ?.baseModelVersion(snap.modelVersion) ?: snap.modelVersion
        val round = CandidateOfferRound(
            sid = candidateLifecycle.nextRoundId(),
            modelVersion = baseModel,
            typedWord = snap.typedWord,
            prevWord = null,
            latUs = latUs,
            entries = offerEntries,
            shownCount = shown.size,
            layout = CandidateSurfaceIds.LAYOUT_ID,
            latinLayout = CandidateSurfaceIds.LATIN_LAYOUT_ID,
            mode = touchMode,
        )
        if (!restoreOnly && integ != null && suggestionEnabledApplied)
            candidateLifecycle.setHandle(integ.offerRound(round, offerUs, wallMs))
        if (!suggestionLayoutsPrepared && suggestionEnabledApplied) {
            candidateHandler.post { if (!suggestionLayoutsPrepared) prepareSuggestionLayouts() }
        }
        presentCandidates(shown)
    }

    /** Explicit boundary settlement (#463 §2.4/§5.3): observed word before the
     *  commit/reset destroyed composition. */
    private fun settleCandidateBoundary(word: String?, eventUs: ULong, clearUi: Boolean = true) {
        val r = candidateLifecycle.settleBoundary(word)
        if (clearUi) traceDismissed(r.dismissed)
        keypad?.setCandidates(emptyList())
        touchEngine?.setFe24ListState(false)
        if (r.handle != null) suggestionWriter?.roundBoundary(r.handle, r.word, eventUs)
        suggestionWriter?.ingest(eventUs)
    }

    private fun settleCandidateModeSwitch(eventUs: ULong) {
        val r = candidateLifecycle.settleModeSwitch()
        traceDismissed(r.dismissed)
        keypad?.setCandidates(emptyList())
        touchEngine?.setFe24ListState(false)
        val integ = suggestionWriter
        if (r.handle != null && integ != null) integ.modeSwitched(r.handle, eventUs)
        else integ?.modeSwitched(eventUs)
        touchEngine?.candidateContextClear()
    }

    private fun settleCandidateForFinish(eventUs: ULong) {
        val r = candidateLifecycle.settleFinish()
        traceDismissed(r.dismissed)
        keypad?.setCandidates(emptyList())
        touchEngine?.setFe24ListState(false)
        suggestionWriter?.finishInput(eventUs)
    }

    private fun commitCandidate(
        sc: ShownCandidate,
        shownCount: Int = candidateLifecycle.shown.size,
    ) {
        val ic = currentInputConnection
        val e = touchEngine
        if (ic == null || e == null || !candidateActive()) {
            clearChipOnly()
            return
        }
        val tapUs = nowUs()
        val choice = try {
            if (sc.listGeneration != 0uL)
                e.chooseCandidateAt(sc.engineIndex, sc.listGeneration.toLong())
            else
                e.chooseCandidate(sc.engineIndex)
        } catch (ex: UnsatisfiedLinkError) {
            Log.e(TAG, "hunmin: native candidate choose unavailable", ex)
            clearChipOnly()
            null
        } catch (ex: Exception) {
            Log.e(TAG, "hunmin: candidate choose failed", ex)
            clearChipOnly()
            null
        }
        if (choice == null) {
            // Stale/failed choose: discard local judgement, write no selection,
            // no mode switch; pending round settles at the normal boundary.
            clearChipOnly()
            val r = candidateLifecycle.settleBoundary(e.preedit())
            if (r.handle != null) suggestionWriter?.roundBoundary(r.handle, r.word, tapUs)
            suggestionWriter?.ingest(tapUs)
            return
        }
        val deliverOk = try {
            e.deliverCandidateText(ic, choice.text)
            true
        } catch (ex: Exception) {
            Log.e(TAG, "hunmin: candidate delivery failed", ex)
            false
        }
        if (!deliverOk) {
            // Selected but delivery failed: settle selected UNKNOWN preserving
            // sd; discard the local judgement and do not switch mode.
            clearChipOnly()
            val h = candidateLifecycle.takeHandle()
            val integ = suggestionWriter
            if (h != null && integ != null) {
                val eventUs = nowUs()
                integ.select(h, sc.rank, null, eventUs)
                integ.settle(h, sc.rank, "unknown", 0uL, null, null)
                integ.ingest(eventUs)
            }
            return
        }
        UiTraceRecorder.candidate("accepted", sc.rank, sc.engineIndex, sc.kind, shownCount)
        val h = candidateLifecycle.takeHandle()
        val integ = suggestionWriter
        if (h != null && integ != null) {
            integ.tap(h, sc.rank, tapUs)
            integ.ingest(tapUs)
        }
        clearChipOnly(emitDismissed = false)
        val currentLang =
            if (e.isHangulLanguage()) HUNMIN_LANGUAGE_HANGUL else HUNMIN_LANGUAGE_LATIN
        if (choice.judgement >= 0 && choice.judgement != currentLang)
            toggleHangulEnglish(ModeToggleOrigin.CANDIDATE_SELECTION)
    }

    private fun handleCandidateSelectKey(): Boolean {
        val target = candidateLifecycle.shown.firstOrNull() ?: return false
        commitCandidate(target)
        return true
    }

    private fun suspendCandidatesForHanja() {
        if (!candidateLifecycle.suspendForHanja()) return
        touchEngine?.candidateSuspend(true)
        clearChipOnly(emitDismissed = false)
    }

    private fun resumeCandidatesAfterHanja() {
        if (!candidateLifecycle.resumeAfterHanja()) return
        touchEngine?.candidateSuspend(false)
    }

    /**
     * The soft keypad (issue #299), or null before onCreateInputView. Its
     * visibility is KP12's: auto-shown only without a physical keyboard.
     */
    private var keypad: KeypadView? = null

    /**
     * The SOFT keyboard's own engine pair (KP17): dubeolsik + us-qwerty, fixed.
     * Independent of the hardware pair ([engine]/[latinEngine]) and the layout
     * setting — "소프트 키보드와 물리 키보드 구현은 전혀 관계가 없어야 하는데..."
     * (maintainer 2026-11-22). Touch keys dispatch here; hardware keys keep
     * [onKeyDown] and the configured layouts. The two share only the editor
     * and the user's mode indication.
     */
    private var touchEngine: HunminAdapter?
        get() = activeEditor?.touchEngine
        set(value) { activeEditor?.touchEngine = value }

    /* FE24 #463 candidate surface state: context-level prepare runs off the
     * key path on one dedicated executor behind a READY gate; refresh is never
     * called before READY. The state machine is CandidateLifecycle (pure Kotlin,
     * tier E1 tested); closeCandidateExecutor joins before layers/ctx free. */
    private val candidateLifecycle = CandidateLifecycle()
    private val candidatePrepareExecutor = CandidatePrepareExecutor()
    private var candidateExtraRoot: File? = null
    private val candidateHandler = android.os.Handler(android.os.Looper.getMainLooper())

    /** The app-read symbol screen (KP11, #297), parsed once from the asset. */
    private var symbolScreen: SymbolScreen? = null
    private var extendedScreen: SymbolScreen? = null
    private var mathScreen: SymbolScreen? = null
    private var emojiScreen: SymbolScreen? = null
    private var kaomojiScreen: SymbolScreen? = null

    /** #333: the app-read numeric pad (KP11 data home, engine uninvolved). */
    private var numericScreen: SymbolScreen? = null

    /** Where HunminDataInstaller extracted the engine's tables; the keypad
     *  reads the SAME layout files for keycap labels (design §2). */
    private var dataDir: File? = null

    /**
     * The IME's input view, held so its selection survives a view recreation.
     *
     * A fresh picker would come up showing row 0 while the engine was on some
     * other layout, and the two would disagree until the next keystroke.
     */
    private var picker: LayoutPicker? = null

    /** Non-null exactly while a voice attempt is in flight. */
    private var voiceSession: VoiceSession? = null

    /**
     * Origin of the in-flight voice attempt: the live session token, EditorKey
     * and exact InputConnection it started on (FE8 2027-01-01 amendment).
     */
    private var voiceOrigin: VoiceOrigin? = null

    /** The engine context; 0 until hunmin_ctx_new succeeds. */
    private var ctx: Long = 0

    /** Layout picker state survives engine rebuilds; it is a service field. */
    private var layoutId: String = DEFAULT_LAYOUT

    /**
     * The layout English mode composes with, chosen independently of [layoutId].
     *
     * Separate because the two are separate: a user who types 신세벌식 in Korean
     * may type qwerty (or dvorak, once it exists) in English, and the old single
     * `layoutId` forced one answer for both.
     */
    private var latinLayoutId: String = DEFAULT_LATIN_LAYOUT

    /** Hangul/English mode. True = Hangul, False = English (Latin). */
    private var isHangulMode: Boolean
        get() = activeEditor?.hangulMode ?: true
        set(value) { activeEditor?.hangulMode = value }

    /** Latin layout engine for English mode. */
    private var latinEngine: HunminAdapter?
        get() = activeEditor?.latinEngine
        set(value) { activeEditor?.latinEngine = value }

    /**
     * True when the current editor is a password field.
     *
     * An IME must not compose into an editor the user cannot see: a password
     * field renders dots, so a composing span is invisible and the Hangul the
     * engine would produce is unrecoverable text. Measured 2026-10-13 on the
     * AVD (issue #13): with no guard, `p,a,s,s` on sin3-p2 in a password
     * EditText composed 퓬ㄴ instead of committing `pass`.
     *
     * Set per-editor in [onStartInput] from the EditorInfo, not once at
     * startup: the same IME session serves a plain editor and a password one
     * in turn, and the mode follows the editor.
     */
    private var isSecureEditor: Boolean
        get() = activeEditor?.secure ?: false
        set(value) { activeEditor?.secure = value }

    /**
     * The current editor's shared hint (#333, HINT-engine-role=A1). Read in onStartInput
     * from EditorInfo.inputType; the keypad draws it, and [isSecureEditor]
     * is the shared policy's raw-delivery answer.
     */
    private var currentHint: EditorHint
        get() = activeEditor?.hint ?: EditorHint.PLAIN
        set(value) { activeEditor?.hint = value }

    /**
     * Where the Hangul/English mode choice is remembered across process
     * restarts. `by lazy` for the same reason as [keyBindings]: the service
     * context is not usable before `onCreate`, and `onStartInput` is the
     * first place that reads it back.
     */
    /**
     * The commit unit (issue #128): `word` buffers the whole word and delivers
     * it at the boundary, `syllable` delivers each syllable as the engine
     * finalises it. The TEXT is identical; only the point it reaches the client
     * changes, which is why this is a preference and not a behaviour fork.
     *
     * Read at construction time, like the layout ids: a change takes effect on
     * the next input session, and the layer is rebuilt because the policy is
     * part of its identity.
     */
    private val commitBehavior: String
        get() = getSharedPreferences(PREFS, MODE_PRIVATE).getString(KEY_COMMIT_BEHAVIOR, COMMIT_WORD) ?: COMMIT_WORD

    /** #498/FE26: the stored candidate display/guard option set for every layer. */
    private fun candidateDisplayOptions(): CandidateDisplayOptions =
        CandidateDisplayOptions.fromStore(PrefsConfigStore(this))

    private val modeStore: HangulModeRepository by lazy {
        val prefs = getSharedPreferences(PREFS, MODE_PRIVATE)
        HangulModeRepository(
            read = { key, default -> prefs.getBoolean(key, default) },
            write = { key, value -> prefs.edit().putBoolean(key, value).apply() },
        )
    }

    /**
     * The configurable key bindings, read from the window that writes them.
     *
     * One store for the process: `getSharedPreferences` caches its map, so this
     * is a lookup per key event and not a disk read. It is a `by lazy` because
     * the service context is not usable before `onCreate`.
     */
    private val keyBindings: KeyBindingRepository by lazy { KeyBindings.from(this) }

    /** KP28: app-private learned per-key offset aggregates and opt-out. */
    private val touchCorrection: TouchCorrectionStore by lazy {
        TouchCorrectionStore(getSharedPreferences(PREFS, MODE_PRIVATE))
    }

    /** Does this event fire [action]? Shorthand for the four checks below. */
    private fun fires(action: KeyAction, keyCode: Int, metaState: Int): Boolean =
        KeyBindings.matches(keyBindings, action, keyCode, metaState)

    /**
     * What this frontend can do with the engine's special functions, and how.
     *
     * The engine asks [supports] before it performs anything; false is the
     * refusal the ruling allows ("if the feature is not supported at the
     * platform, it can just refuse to service"). On Android both are supported:
     *
     *  - VOICE drives the platform recogniser ([startVoiceInput]) and asks for
     *    RECORD_AUDIO itself, so the chord is consumed and the user gets the
     *    permission prompt (or the session) instead of a key that silently
     *    reaches the editor.
     *  - AUTOSWITCH was REFUSED until it was implemented here (issue #174); the
     *    2026-10-12 inert-shipping ruling it implemented (#2) is superseded by
     *    the engine feature landing (issues #164/#165/#169). The engine flips
     *    its own value in `hunmin_buffered_preedit_special()` and REFUSES the
     *    press itself when the modes data is absent (B3's gate), so this host
     *    says yes and does only the platform half: making the other layer and
     *    the stored preference agree, and telling the user.
     *
     * The object handed over is [HunminSpecialHost]: JNI looks its two methods up
     * by name, which is why the callbacks live there and not here.
     */
    private val specialServices = object : SpecialServices {
        override fun supports(fn: Int): Boolean = when (fn) {
            SpecialFunction.VOICE -> true
            SpecialFunction.AUTOSWITCH -> true
            else -> false
        }

        override fun perform(fn: Int) {
            when (fn) {
                SpecialFunction.VOICE -> startVoiceInput()
                SpecialFunction.AUTOSWITCH -> {
                    /* The ENGINE already flipped the value (ruled 2026-11-01,
                     * #165) -- reading it back rather than inverting it again is
                     * what keeps this from being a second copy. The platform
                     * half: the other layer holds its own ic, and the next
                     * editor's layer starts OFF, so both follow the answer.
                     *
                     * This runs INSIDE hunmin_buffered_preedit_special(), so the
                     * get/set calls below re-enter the layer that is mid-call.
                     * That is bounded and safe by construction: the option pair
                     * touches one field (`ic->autoswitch`), the engine has
                     * already finished reading its own host struct, and the
                     * remaining frame only returns the function number. Nothing
                     * here feeds a key, so no composition state is re-entered. */
                    val v = autoswitchValue() ?: return
                    applyAutoswitch(v == 1)
                    announceAutoswitch(v, wanted = v == 1)
                }
            }
        }
    }

    private val specialHost = HunminSpecialHost(specialServices)

    override fun onCreate() {
        super.onCreate()
        registerHanjaReceiver()
        val dataDir = HunminDataInstaller.install(this)
        if (dataDir == null) {
            // Without tables there is no layout and no Korean at all. Failing
            // here (rather than per keystroke) keeps the symptom one log line
            // instead of a stream of silent no-ops.
            Log.e(TAG, "hunmin: no layout tables extracted; IME is inert")
            return
        }
        this.dataDir = dataDir
        /* The symbol screen is app-read data (KP11): parsed once here, drawn
         * by the keypad, never loaded by the engine. A corrupt asset fails
         * loudly at parse; the IME keeps typing without a symbol page. */
        symbolScreen = try {
            SymbolScreen.parse(assets.open("keypad/symbols.json").readBytes().toString(Charsets.UTF_8))
        } catch (e: Exception) {
            Log.e(TAG, "hunmin: keypad/symbols.json unusable; symbol page disabled", e)
            null
        }
        /* KP10's extended page (#312): the designed Tier 2 panel, same app-read
         * pattern. The picker lists it only when it parsed. */
        extendedScreen = try {
            SymbolScreen.parse(assets.open("keypad/symbols-extended.json").readBytes().toString(Charsets.UTF_8))
        } catch (e: Exception) {
            Log.e(TAG, "hunmin: keypad/symbols-extended.json unusable; extended page disabled", e)
            null
        }
        /* #312's provisional pages (2026-11-23 '일단 구현' direction): math,
         * emoji (strings: U+FE0F), kaomoji (strings). Same app-read pattern;
         * each disables itself loudly at parse, the picker lists what loaded. */
        mathScreen = try {
            SymbolScreen.parse(assets.open("keypad/symbols-math.json").readBytes().toString(Charsets.UTF_8))
        } catch (e: Exception) {
            Log.e(TAG, "hunmin: keypad/symbols-math.json unusable; math page disabled", e)
            null
        }
        emojiScreen = try {
            SymbolScreen.parse(assets.open("keypad/symbols-emoji.json").readBytes().toString(Charsets.UTF_8), multiChar = true)
        } catch (e: Exception) {
            Log.e(TAG, "hunmin: keypad/symbols-emoji.json unusable; emoji page disabled", e)
            null
        }
        kaomojiScreen = try {
            SymbolScreen.parse(assets.open("keypad/kaomoji.json").readBytes().toString(Charsets.UTF_8), multiChar = true)
        } catch (e: Exception) {
            Log.e(TAG, "hunmin: keypad/kaomoji.json unusable; kaomoji page disabled", e)
            null
        }
        /* #333: the numeric pad, same app-read pattern (KP11). */
        numericScreen = try {
            SymbolScreen.parse(assets.open("keypad/numeric.json").readBytes().toString(Charsets.UTF_8))
        } catch (e: Exception) {
            Log.e(TAG, "hunmin: keypad/numeric.json unusable; numeric pad disabled", e)
            null
        }
        /* #463 §7: debug builds discover a sideloaded candidate tree only when
         * the app is debuggable and filesDir/hunmin-candidate exists; release
         * always passes one shipped root. */
        val debuggable = (applicationInfo.flags and ApplicationInfo.FLAG_DEBUGGABLE) != 0
        val extraRoot = extraCandidateRootFor(filesDir, debuggable)
        candidateExtraRoot = extraRoot
        ctx = if (extraRoot != null) {
            HunminNativeBridge.nativeCtxNewWithExtra(
                dataDir.absolutePath, extraRoot.absolutePath,
            )
        } else {
            HunminNativeBridge.nativeCtxNew(dataDir.absolutePath)
        }
        if (ctx == 0L) {
            Log.e(TAG, "hunmin: hunmin_ctx_new found no layout in ${dataDir.absolutePath}")
            return
        }
        /* FE25: the build flag arms the shared session even before opt-in
         * (TraceSession.begin when armed/enabled; #463 §5.1 B3). */
        if (HunminSuggestionBuildFlag.ENABLED) TraceSession.begin()
        startCandidatePrepare()
        // The stored choice wins over the default, but pickLayout() validates
        // it: a preference naming a layout this build cannot run must degrade to
        // the default rather than leave the IME with no engine.
        installSettingsBus()
        // Two layouts, one per mode, each resolved against what THIS build can
        // open. LayoutRegistry owns the fallback chain so it is testable without
        // an engine -- see its KDoc for why the mode check is not optional.
        val catalog = LayoutRegistry.sorted(availableLayouts())
        layoutId = LayoutRegistry.resolve(
            catalog, LayoutMode.HANGUL,
            readStoredLayout(LayoutMode.HANGUL), DEFAULT_LAYOUT,
        )
        latinLayoutId = LayoutRegistry.resolve(
            catalog, LayoutMode.LATIN,
            readStoredLayout(LayoutMode.LATIN), DEFAULT_LATIN_LAYOUT,
        )
        Log.i(
            TAG,
            "hunmin: ${HunminNativeBridge.nativeLayoutCount(ctx)} layouts, " +
                "using $layoutId (한글) and $latinLayoutId (영문)",
        )
        /* The trace's meta names what the ENGINE resolved, not what a caller
         * asked for (issue #374). Set here, after the slots are resolved and
         * before the first key, so a trace the broadcast opened picks them up;
         * the meta line is written on the first event for exactly this. */
        HunminTraceRecorder.setLayouts(layoutId, latinLayoutId)
    }

    override fun onDestroy() {
        cancelVoiceSession()
        hanjaOrigin = null
        keypad?.cancelPendingGestures()
        keypad?.flushTouchCorrection()
        suggestionHandler.removeCallbacks(suggestionTimer)
        detachSuggestionLayer()
        val us = nowUs()
        activeEditor?.let { it.candidate = candidateLifecycle.snapshotEditor() }
        settleCandidateForFinish(us)
        // The active round was settled by settleCandidateForFinish; clear the
        // snapshot copy so closeSessions settles only parked/retired rounds.
        activeEditor?.let {
            it.candidate = it.candidate.copy(shown = emptyList(), handle = null)
        }
        // Cancel/join candidate prepare before layers/ctx free (#463 §3.2).
        closeCandidateExecutor()
        candidateHandler.removeCallbacksAndMessages(null)
        resumeCandidatesAfterHanja()
        runCatching { unregisterReceiver(hanjaReceiver) }
        // Close/retire every session while the suggestion writer is still
        // alive so parked/evicted FE25 rounds settle before writer shutdown.
        closeSessions(editorSessions.closeAll())
        val integ = suggestionWriter
        if (integ != null) {
            integ.shutdown(us)
        }
        suggestionWriter = null
        suggestionEnabledApplied = false
        suggestionSecureApplied = null
        // Close both sinks before anything else. A trace the person still wants
        // is not lost: TraceToggleReceiver stored the case label, so the next
        // service creation resumes it (appending) — see resumeTraceIfEnabled().
        closeTrace()
        if (ctx != 0L) {
            HunminNativeBridge.nativeCtxFree(ctx)
            ctx = 0
        }
        candidateLifecycle.markClosed()
        TraceSession.end()
        super.onDestroy()
    }

    override fun onWindowHidden() {
        keypad?.cancelPendingGestures()
        keypad?.flushTouchCorrection()
        // FE27 E7 / FE23 implicit teardown: cancel the 15 s ingest timer while
        // hidden so it cannot keep reposting with no active editor, and cancel
        // voice capture (FE8: capture is cancelled on field loss/teardown).
        suggestionHandler.removeCallbacks(suggestionTimer)
        windowHidden = true
        cancelVoiceSession()
        // Only an active editor decides the writer secure gate. After
        // onFinishInput has nulled the active session, leave the last gate
        // value alone: flipping it to false here would open a parked secure
        // session's writer gate.
        val integ = suggestionWriter
        if (integ != null) {
            activeEditor?.let {
                val us = nowUs()
                integ.setSecureField(it.secure, us)
                suggestionSecureApplied = it.secure
            }
        }
        // FE23 (#518): hiding the window for a temporary
        // app switch keeps the editor's composition, BackSpace snapshot
        // history, candidate round and context ring. Do not settle/finish the
        // pending round or clear the context here; an explicit teardown
        // (onDestroy / eviction) settles/closes instead.
        resumeCandidatesAfterHanja()
        super.onWindowHidden()
    }

    override fun onWindowShown() {
        super.onWindowShown()
        windowHidden = false
        // Re-arm the ingest timer (and re-sync the writer gate/layer) when the
        // window returns; FE23 retention keeps the pending round untouched.
        syncSuggestionRecordHook()
    }

    private fun classifyEditor(session: EditorSession, info: EditorInfo?) {
        session.hint = hintForInputType(info?.inputType ?: 0)
        session.secure = isSecureEditorInfo(info?.inputType ?: 0, info?.imeOptions ?: 0)
    }

    private fun closeSessions(sessions: List<EditorSession>) {
        val us = nowUs()
        val integ = suggestionWriter
        val writerActive = integ != null && suggestionEnabledApplied
        for (session in sessions) {
            if (session.closed) continue
            session.closed = true
            // FE23 implicit teardown / FE25 one-owner: before freeing a retired
            // or evicted session, settle its parked open suggestion round as
            // UNKNOWN (no final word is available) when the writer is active,
            // then clear the handle so it cannot outlive the layer.
            session.candidate = settleRetiredEditorState(
                session.candidate,
                writerActive = writerActive,
                eventUs = us,
                roundBoundary = { h, word, eventUs -> integ?.roundBoundary(h, word, eventUs) },
                ingest = { eventUs -> integ?.ingest(eventUs) },
            )
            session.engine?.close()
            session.latinEngine?.close()
            session.touchEngine?.close()
            session.engine = null
            session.latinEngine = null
            session.touchEngine = null
        }
    }

    private fun purgeSecureSession(session: EditorSession) {
        val conn = currentInputConnection
        if (conn != null) {
            session.touchEngine?.reset(conn)
            session.engine?.reset(conn)
            session.latinEngine?.reset(conn)
        } else {
            session.touchEngine?.dropComposition()
            session.engine?.dropComposition()
            session.latinEngine?.dropComposition()
        }
        session.touchEngine?.candidateContextClear()
        session.touchEngine?.setFe24ListState(false)
        candidateLifecycle.resetEditorState(secure = true)
        session.candidate = CandidateEditorState(secure = true)
        keypad?.setCandidates(emptyList())
        detachSuggestionLayer()
    }

    private fun configureFreshSession(session: EditorSession) {
        val candOpts = candidateDisplayOptions()
        session.engine = if (ctx == 0L) null else HunminAdapter(ctx, layoutId, latinLayoutId, commitBehavior,
            candidateOptions = candOpts)
        /* The latin adapter is ONE-language on purpose: it is addressed directly
         * by the voice/latin paths, and the pair lives on `engine` (FE7). */
        session.latinEngine = if (ctx == 0L) null else HunminAdapter(ctx, latinLayoutId, null, commitBehavior,
            candidateOptions = candOpts)
        /* KP17: the soft surface's pair, built from the fixed goal layouts —
         * never from layoutId/latinLayoutId. Independent of the hardware pair. */
        session.touchEngine = if (ctx == 0L) null else HunminAdapter(
            ctx, KeypadModel.SOFT_HANGUL_LAYOUT, KeypadModel.SOFT_LATIN_LAYOUT, commitBehavior,
            candidateSurface = true, candidateOptions = candOpts)
        attachTouchMixedHost()
        /* The person's function->modifier overrides (#375) are seeded onto every
         * fresh layer before anything can ask it which chord a function holds:
         * the key hook and the settings row must read the same bound value. */
        engine?.let { SpecialBindings.apply(it, keyBindings) }
        latinEngine?.let { SpecialBindings.apply(it, keyBindings) }
        touchEngine?.let { SpecialBindings.apply(it, keyBindings) }
        /* #482 §2.4: load the read-only app-private user dictionary at layer
         * creation/rebuild (no per-key stat/read, no editor UI). */
        loadUserWords(engine)
        loadUserWords(latinEngine)
        loadUserWords(touchEngine)
        /* The special-function host (ruled 2026-10-31) is registered on BOTH
         * layers: the chord is resolved by whichever engine is composing, and a
         * host on only the hangul one would make Alt+한/영 dead in English mode. */
        engine?.registerSpecialHost(specialHost)
        latinEngine?.registerSpecialHost(specialHost)
        touchEngine?.registerSpecialHost(specialHost)
        /* Both layers are new, so the engine's option is at its default (OFF,
         * B3) whatever the person chose before. The preference is the platform's
         * persistence for a value the ENGINE owns (ReqMode13), and a refusal --
         * the data gate -- is stored as the engine's answer rather than as the
         * request. */
        restoreAutoswitch()
        /* A trace the last session left on resumes here, appending: the service
         * is recreated often, and truncating on the re-open lost a day of an
         * evaluation session (measured 2026-11-27). */
        resumeTraceIfEnabled()
        if (engine?.isUsable != true) {
            Log.e(TAG, "hunmin: layout '$layoutId' unsupported; keys will pass through")
        }
        /* The pair is BUILT in the Hangul language, and `isHangulMode` is the
         * person's remembered mode -- nothing was making the two agree. A
         * session started in English therefore had a service that believed
         * English and a layer that composed Hangul: the judgement ran the Hangul
         * branch, so a Latin word could switch *out* of Hangul but the E1 line
         * (Latin -> Hangul, "jgz" -> 음) could never fire, because the layer was
         * already Hangul and correctly abstained there. Measured 2026-11-07:
         * `judged=1 (latin)` for `test` while hangulMode=false, then `judged=-1`
         * for `jgz`. The layer follows the mode, not the other way round: the
         * mode is what the person last chose. Ordered AFTER the recall on
         * purpose -- reading the mode first and syncing after is the difference
         * between a switch and a silent no-op, because the recall overwrites the
         * field this compares against. */
        val pair = engine
        if (pair != null && pair.isHangulLanguage() != isHangulMode) {
            val synced = pair.toggleLanguage(null)
            Log.i(TAG, "hunmin: layer language synced to mode=$isHangulMode (toggled=$synced, now=${pair.isHangulLanguage()})")
        }
        // The soft pair follows the same recalled mode (one mode indication).
        val soft = touchEngine
        if (soft != null && soft.isHangulLanguage() != isHangulMode) {
            soft.toggleLanguage(null)
        }
        touchEngine?.candidateContextClear()
        touchEngine?.setFe24ListState(false)
        if (isSecureEditor) {
            candidateLifecycle.resetEditorState(secure = true)
            clearChipOnly(emitDismissed = false)
        }
    }

    private fun reattachSession(session: EditorSession) {
        // FE23: the shared KeypadView's transient page/shift/gesture state
        // belongs to the previous editor; reset it before re-presenting this one.
        keypad?.resetForEditor()
        candidateLifecycle.setSecure(session.secure)
        attachTouchMixedHost()
        suggestionSecureApplied = null
        syncSuggestionRecordHook()
        attachSuggestionLayer()
        val conn = currentInputConnection
        if (conn != null) {
            session.touchEngine?.updatePreedit(conn)
            session.engine?.updatePreedit(conn)
        }
        val shown = candidateLifecycle.shown
        session.touchEngine?.setFe24ListState(
            shown.isNotEmpty(), shown.firstOrNull()?.engineIndex ?: -1,
        )
        keypad?.setCandidates(shown)
        refreshStrip()
    }

    /** A new editor gets a new engine; the original editor's session is retained
     *  per FE23 so returning to it continues its work.
     *  Same-editor `restarting=true` keeps the active session untouched. */
    override fun onStartInput(info: EditorInfo?, restarting: Boolean) {
        super.onStartInput(info, restarting)
        // KP28: the previous editor's pending text is final; release it before
        // the old composition is parked or dropped.
        keypad?.flushTouchCorrection()
        val key = EditorKey.of(
            info?.packageName, info?.fieldId ?: 0,
            info?.inputType ?: 0, info?.imeOptions ?: 0,
        )
        val hadActive = editorSessions.active != null
        // FE8/FE23: any editor switch/restart with a changed identity cancels
        // voice capture and invalidates an in-flight Hanja conversation.
        val sameLiveEditorRestart =
            restarting && hadActive && editorSessions.activeKey == key
        if (!sameLiveEditorRestart) {
            cancelVoiceSession()
            hanjaOrigin = null
        }
        val decision: StartInputDecision<EditorSession>
        if (restarting && hadActive) {
            decision = editorSessions.startInput(key, restarting = true) {
                error("restarting with an active editor must keep it")
            }
        } else {
            // FE23 identity amendment: a reused field id can belong to a
            // different document (one chat/note/WebView layout reused for many
            // documents). If the parked session's host text does not match the
            // new connection, close it instead of restoring its composition
            // into the new document. Missing fingerprints stay unknown and keep
            // the prior key-based restore behaviour.
            editorSessions.peekRetained(key)?.let { parked ->
                val currentTail = EditorFieldContinuity.tail(
                    currentInputConnection?.getTextBeforeCursor(
                        FieldTextFingerprint.TAIL_CHARS, 0,
                    ),
                )
                if (EditorFieldContinuity.sameDocument(parked.hostFingerprint, currentTail) == false) {
                    editorSessions.discardRetained(key)?.let { closeSessions(listOf(it)) }
                }
            }
            // Park the active session's live candidate state before the store
            // switches away, and stop its deferred mixed worker from posting
            // into whichever editor becomes active next.
            activeEditor?.let {
                it.candidate = candidateLifecycle.snapshotEditor()
                it.touchEngine?.parkMixedWork()
            }
            // FE23: a secure field's session is discarded on field loss, not
            // parked for a later restore.
            val discardActive = activeEditor?.secure == true
            detachSuggestionLayer()
            decision = editorSessions.startInput(
                key, restarting = false, discardActive = discardActive,
            ) {
                EditorSession(++nextEditorToken).also {
                    it.hangulMode = modeStore.recall(KEY_HANGUL_MODE)
                }
            }
            closeSessions(decision.retired)
        }
        val session = decision.session
        when (decision.action) {
            StartInputAction.KEEP_ACTIVE -> {
                // A changed EditorInfo tuple on restart can retire a stale
                // parked alias under the new key; close it exactly once.
                closeSessions(decision.retired)
                // Same-editor AOSP restart: preserve layer/snapshot/candidate
                // state; only the editor hint/secure classification refreshes.
                val wasSecure = session.secure
                classifyEditor(session, info)
                candidateLifecycle.setSecure(session.secure)
                if (session.secure) {
                    if (!wasSecure || session.touchEngine?.preedit()?.isNotEmpty() == true ||
                        candidateLifecycle.shown.isNotEmpty() || candidateLifecycle.pendingHandle != null) {
                        purgeSecureSession(session)
                    }
                }
                if (session.secure != wasSecure) {
                    Log.i(TAG, "hunmin: hint=${session.hint} secure editor=${session.secure}")
                }
                reattachSession(session)
            }
            StartInputAction.RESTORE_RETAINED -> {
                // Returning to an editor retained across an app/window switch:
                // restore its layer/snapshot/candidate state and re-present it
                // to the editor's current connection without changing layers.
                candidateLifecycle.restoreEditor(session.candidate)
                classifyEditor(session, info)
                candidateLifecycle.setSecure(session.secure)
                if (session.secure) purgeSecureSession(session)
                // FE23: returning to a parked editor writes its mode back to
                // the remembered preference, so process death after the return
                // does not lose the mode this session kept while parked.
                modeStore.remember(KEY_HANGUL_MODE, session.hangulMode)
                reattachSession(session)
            }
            StartInputAction.NEW_EDITOR -> {
                classifyEditor(session, info)
                candidateLifecycle.resetEditorState(secure = session.secure)
                session.candidate = CandidateEditorState(secure = session.secure)
                suggestionSecureApplied = null
                configureFreshSession(session)
                reattachSession(session)
            }
        }
    }

    override fun onFinishInput() {
        cancelVoiceSession()
        hanjaOrigin = null
        keypad?.cancelPendingGestures()
        keypad?.flushTouchCorrection()
        suggestionHandler.removeCallbacks(suggestionTimer)
        val active = editorSessions.active
        if (active == null) {
            super.onFinishInput()
            return
        }
        val us = nowUs()
        // FE23 (#518): temporary app/window switch parks
        // the same editor's session instead of closing it. The base
        // implementation calls finishComposingText on the old connection, which
        // would commit the composing region and duplicate it on return, so it
        // is deliberately not called while the session is retained.
        active.candidate = candidateLifecycle.snapshotEditor()
        val retain = !active.secure
        if (retain) {
            // A dead client (force-stop / process death) leaves the connection
            // object non-null but getTextBeforeCursor() returning null. The
            // composing region is still in the engine, and it is the tail of
            // the host text, so use it as the parked fingerprint instead of
            // leaving the gate "unknown" and restoring across documents.
            val livePreedit = listOfNotNull(engine?.preedit(), touchEngine?.preedit())
                .firstOrNull { it.isNotEmpty() }
            active.hostFingerprint = EditorFieldContinuity.fingerprint(
                currentInputConnection?.getTextBeforeCursor(FieldTextFingerprint.TAIL_CHARS, 0),
            ) ?: livePreedit?.let { EditorFieldContinuity.fingerprint(it) }
            active.touchEngine?.parkMixedWork()
        } else {
            // FE23: secure-field reset is explicit teardown, not retention.
            // Purge the secure session and discard it instead of parking it.
            // Keep the writer secure gate fail-closed before the active slot
            // is cleared (isSecureEditor becomes false once active is null).
            val integ = suggestionWriter
            if (integ != null) {
                integ.setSecureField(true, us)
                suggestionSecureApplied = true
            }
            purgeSecureSession(active)
            active.candidate = CandidateEditorState(secure = true)
        }
        detachSuggestionLayer()
        closeSessions(editorSessions.finishInput(retain = retain))
        candidateLifecycle.resetEditorState(secure = false)
        keypad?.setCandidates(emptyList())
    }

    /**
     * The editor reports a new cursor position or selection (issue #399).
     *
     * While a composition is in flight, the composing region belongs to the
     * IME: a cursor that moved off its end means the user tapped or navigated
     * somewhere else, and the engine buffer no longer matches the text in
     * front of it. Ending the composition there -- text kept, buffer dropped --
     * is what lets the next key start at the new cursor instead of re-inserting
     * the old word over it or pulling the cursor back.
     *
     * The values are the client's own report of its selection and composing
     * range; nothing here reads surrounding text (I9). The composing region is
     * shared by the three layers below (the soft pair, the hardware pair, the
     * latin one), so the first layer holding a composition decides and the rest
     * drop their buffers with it.
     *
     * #367/#399 trace: while a word composes, a selection anywhere other than
     * the end of the IME's own composing region is written to the ui trace so
     * a capture can show that a cursor move happened during composition and
     * what the next key did (indices only; no surrounding text is read, I9).
     */
    override fun onUpdateSelection(
        oldSelStart: Int, oldSelEnd: Int,
        newSelStart: Int, newSelEnd: Int,
        candidatesStart: Int, candidatesEnd: Int,
    ) {
        super.onUpdateSelection(
            oldSelStart, oldSelEnd, newSelStart, newSelEnd, candidatesStart, candidatesEnd)
        val composing = touchEngine?.preedit()?.length ?: 0
        if (composing > 0) {
            val ownCursor = candidatesStart >= 0 && candidatesEnd == candidatesStart + composing &&
                newSelStart == candidatesEnd && newSelEnd == candidatesEnd
            if (!ownCursor) {
                UiTraceRecorder.selection(composing, candidatesStart, candidatesEnd,
                    oldSelStart, oldSelEnd, newSelStart, newSelEnd)
            }
        }
        val target = currentInputConnection ?: return
        val layers = listOfNotNull(engine, latinEngine, touchEngine)
        val owner = layers.firstOrNull { it.isComposing() } ?: return
        val observedWord = touchEngine?.preedit()?.takeIf { it.isNotEmpty() }
        if (!owner.onSelectionUpdate(
                target, newSelStart, newSelEnd, candidatesStart, candidatesEnd)) {
            return
        }
        /* FE23/#463 §2.4: the composition was abandoned; settle an unselected
         * candidate round with the observed word (null -> unknown) and clear
         * the engine context ring. */
        clearChipOnly()
        val r = candidateLifecycle.settleSelection(observedWord)
        val us = nowUs()
        if (r.handle != null) suggestionWriter?.roundBoundary(r.handle, r.word, us)
        suggestionWriter?.ingest(us)
        touchEngine?.candidateContextClear()
        layers.forEach { if (it !== owner) it.dropComposition() }
        Log.d(TAG, "onUpdateSelection: composition ended at selection $newSelStart..$newSelEnd " +
            "(candidates $candidatesStart..$candidatesEnd)")
    }

    /**
     * Keep the picker in step with the engine.
     *
     * `setLayout` changes the engine from outside the picker (the service
     * restores a stored choice, and a future key chord could switch layouts), so
     * without this the spinner and the engine could disagree. Cheap, and it only
     * writes when the index actually differs.
     */
    /**
     * Put the engine's layout list and the active one into the strip.
     *
     * The strip no longer CHOOSES (that is the settings window's job), so this is
     * one-way: list in, label out.
     */
    private fun refreshStrip() {
        picker?.applyStyle(toolbarStyle())
        // The strip follows the active session's mode (FE23: a parked session
        // keeps its own mode and a restored session writes it back to the
        // preference and republishes it here), so a strip that only ever heard
        // about toggles would disagree with the active editor.
        picker?.setMode(isHangulMode)
        picker?.setLayouts(LayoutRegistry.sorted(availableLayouts()))
        // The indicator shows the layout that is composing right now, so it is
        // the English one in English mode — a strip that said "sin3-p2" while
        // qwerty was composing would be showing the wrong name.
        picker?.setActiveLayout(currentLayout())
        refreshKeypad()
    }

    /**
     * Put the active layouts' keycaps and the mode into the keypad (issue #299).
     *
     * The labels come from the SAME layout JSON the engine loads — the app
     * reads it for presentation only (design §2), so a layout change through
     * settings refreshes the grid with no second copy of the data. An
     * unreadable file leaves that mode's grid empty rather than crashing the
     * IME; the strip and the hardware path are unaffected.
     */
    private fun refreshKeypad() {
        val pad = keypad ?: return
        fun caps(id: String): KeypadKeycaps? {
            val dir = dataDir ?: return null
            return try {
                KeypadKeycaps.parse(File(dir, "layouts/$id.json").readText())
            } catch (e: Exception) {
                Log.w(TAG, "hunmin: keycaps for '$id' unreadable; grid empty", e)
                null
            }
        }
        pad.setKeycaps(caps(KeypadModel.SOFT_HANGUL_LAYOUT), caps(KeypadModel.SOFT_LATIN_LAYOUT))
        pad.setEdgeMargin(readEdgeMargin())
        pad.setAutoswitch(autoswitchValue() == 1)
        pad.setMode(isHangulMode)
        pad.setHint(currentHint, isHangulMode)
        pad.setCandidateReady(
            candidateLifecycle.state == CandidateState.READY && !isSecureEditor &&
                candidateSurfaceAvailableNow(),
        )
        pad.setCandidates(candidateLifecycle.shown)
    }

/**
     * Feed one key. Returns true when the engine consumed it.
     *
     * Two details that are easy to get wrong and produce a "the IME eats some
     * keys" bug:
     *
     *  - Release events are dropped by the ACTION check, not by keyCode. A
     *    key that goes down under one IME and up under another would otherwise
     *    compose twice.
     *  - The engine's decision, not the keycode table's, decides consumption.
     *    Space, unmapped keys and modifier chords must reach the application;
     *    swallowing them would break every shortcut behind the IME.
     */
    override fun onKeyDown(keyCode: Int, event: KeyEvent): Boolean {
        if (event.action != KeyEvent.ACTION_DOWN) return super.onKeyDown(keyCode, event)

        // A key the settings window is capturing comes here first and nowhere
        // else: while an IME is the current input method, hardware keys are
        // dispatched to the IME window, so the activity on top of it never sees
        // them. Checked before the space handling and the four bindings, or a
        // chord being captured would also compose and fire its action.
        if (KeyCaptureSession.feed(KeyEvent.ACTION_DOWN, keyCode, event.metaState)) return true

        /* Modifier + 한/영 is the special-function NAMESPACE (ruled 2026-10-31):
         * the engine owns which chord means which function, this service
         * implements it or refuses. Placed above the four configurable actions
         * because the table is the engine's -- a stored KeyAction chord must not
         * pre-empt the ruled assignment -- and above the toggle because the
         * single press is what falls through here.
         *
         *  >0  performed, consume the key
         *  -1  bound but refused: NOT a toggle, and the key passes to the app
         *      (silently turning it into a toggle is how Shift+한/영 would start
         *      switching modes on a platform that cannot service the function)
         *   0  not a compound press: fall through to the toggle below */
        if (KeyBindings.isLanguageKey(keyBindings, keyCode)) {
            val chordEngine = if (isHangulMode) engine else latinEngine
            val mods = HunminKeyRegistry.engineMods(event.metaState)
            val shift = if (event.isShiftPressed) 1 else 0
            if (chordEngine != null && (mods != 0 || shift != 0)) {
                val fn = chordEngine.special(0, shift, mods)
                if (fn > 0) return true
                if (fn < 0) return super.onKeyDown(keyCode, event)
            }
        }

        // Debug logging for keycodes. metaState is printed raw because the
        // binding layer normalises it -- seeing the delivered bits is the point.
        Log.d(TAG, "onKeyDown: keyCode=$keyCode, metaState=${event.metaState}")

        /* Space during composition: commit syllable AND forward space
         * This is a frontend responsibility (engine declines space during composition).
         * Not in a password editor: there is no composition to flush, and the
         * secure-editor guard below would return the key anyway -- handled here
         * first so the branch reads as one policy rather than two.
         *
         * BOTH modes, not just Hangul: the space is the word boundary, and ReqMode8's
         * judgement only happens at a boundary. Gating this on `isHangulMode`
         * meant a word typed in English mode never reached the layer's boundary
         * at all, so `jgz` stayed `jgz` instead of being judged 음 and switching
         * back (measured on a device 2026-11-07). The commit is also where the
         * judgement is TAKEN -- this branch returns before the general path, so
         * leaving it pending deferred the switch to the next keystroke. */
        // Editor hygiene at a surface switch (see dispatchTouchKey): deliver
        // the soft pair's word in flight before the hardware surface composes.
        if (touchEngine?.preedit()?.isNotEmpty() == true) {
            val pre = touchEngine?.preedit()
            clearChipOnly()
            settleCandidateBoundary(pre, nowUs(), clearUi = false)
            currentInputConnection?.let { touchEngine?.commitWord(it) }
        } else if (candidateLifecycle.shown.isNotEmpty() || candidateLifecycle.pendingHandle != null) {
            clearChipOnly()
        }

        if (keyCode == KeyEvent.KEYCODE_SPACE && !isSecureEditor) {
            val e = engine ?: return super.onKeyDown(keyCode, event)
            val target: InputConnection = currentInputConnection
                ?: return super.onKeyDown(keyCode, event)
            // Space is a boundary key: the WORD accumulated so far is delivered
            // once through commitWord (issue #75), then the space itself is
            // forwarded -- the space does not go through the engine. Not in a
            // password editor: no composition, the guard below returns the key.
            val word = e.commitWord(target)
            target.commitText(" ", 1)
            suggestionWriter?.ingest(nowUs())
            val judged = adoptJudgement(e)
            /* This branch returns before HunminAdapter.onKey, so without this
             * the ONE key every judgement happens on produced no line at all
             * (issue #374). The space is the boundary: the word it delivered is
             * the line's `commit`, and the engine declined the key itself
             * (`consumed: false`), which is what the other three log too. */
            if (HunminTraceRecorder.isEnabled) {
                HunminTraceRecorder.event(
                    ' '.code, 0, 0, 0 /* HUNMIN_KEY_TEXT: the engine's id, not the keycode */,
                    null, word, "", false,
                    judged = languageWord(judged),
                    mode = languageWord(if (isHangulMode) HUNMIN_LANGUAGE_HANGUL else HUNMIN_LANGUAGE_LATIN))
            }
            return true
        }

        // The four configurable triggers, in KeyAction's declared precedence
        // order. It is a loop, not four `if`s, because the order is also what the
        // conflict warning reports: if two actions end up sharing a chord, the
        // first one here is the one that keeps working, and saying otherwise
        // would be a lie told by two files that disagree.
        for (action in KeyAction.byPrecedence()) {
            /* AUTO_TOGGLE is LIVE again (issue #174): the 2026-10-12 ruling
             * (#2) skipped it because the handler was a log-only stub, and the
             * engine feature has since landed (#164/#165/#169), so the press now
             * flips the engine's own `autoswitch` value -- and is refused by the
             * engine, with the key still consumed, on an install without the
             * modes data. Its default chord stays unbound (that part of the
             * ruling is untouched): the ruled assignment is the engine's
             * Ctrl+한/영 chord, and a stored binding from an older build is an
             * extra surface on the same state, not a second assignment. */
            if (!fires(action, keyCode, event.metaState)) continue
            when (action) {
                KeyAction.HANGUL_ENG -> {
                    Log.i(TAG, "Hangul/English toggle triggered by keyCode=$keyCode")
                    // #352: the physical key keeps its toast (KP19).
                    toggleHangulEnglish(ModeToggleOrigin.HARDWARE_KEY)
                }
                KeyAction.VOICE -> startVoiceInput()
                KeyAction.AUTO_TOGGLE -> toggleAutoHangulEnglish()
                KeyAction.HANJA -> openHanjaWindow()
            }
            return true
        }

        // Modifier keys on their own (Alt, Ctrl, Meta/Super) must not reach the
        // engine. A physical keyboard delivers the modifier as its own
        // ACTION_DOWN before the chord key (Alt alone arrives first when the
        // user presses the Hanja chord's Shift). Feeding a bare modifier to the engine
        // makes HunminAdapter.onKey take its isModifierChord path and flush the
        // in-flight syllable -- which is exactly what left the Hanja lookup
        // with an empty preedit. Handled shortcuts above have already returned;
        // anything reaching here is an unhandled modifier, so pass it through
        // without touching the composition.
        if (keyCode == KeyEvent.KEYCODE_ALT_LEFT
            || keyCode == KeyEvent.KEYCODE_ALT_RIGHT
            || keyCode == KeyEvent.KEYCODE_CTRL_LEFT
            || keyCode == KeyEvent.KEYCODE_CTRL_RIGHT
            || keyCode == KeyEvent.KEYCODE_META_LEFT
            || keyCode == KeyEvent.KEYCODE_META_RIGHT) {
            return super.onKeyDown(keyCode, event)
        }

        // Route to correct engine based on mode.
        //
        // A password editor bypasses both engines entirely: every key falls
        // through to super.onKeyDown(), which is the platform's own
        // insertion path, so the field receives the literal character. An IME
        // composing Hangul into a masked field produces text the user cannot
        // read (measured 2026-10-13, issue #13). Checked before the engines
        // rather than inside them: HunminAdapter is layout-agnostic core code
        // with no notion of an editor, and the policy belongs to the adapter.
        if (isSecureEditor) return super.onKeyDown(keyCode, event)

        /* ONE layer takes every key: the PAIR (FE7). Routing by mode sent
         * Latin-mode keys to `latinEngine`, a one-language layer that has no
         * Hangul slot — so the judgement could never answer HANGUL there and
         * the reverse direction of the gate line was unreachable (measured on a
         * device 2026-11-07: Hangul->English switched, English->Hangul never).
         * The pair owns the language action and the layout slots; `latinEngine`
         * survives for the paths that address the latin slot directly (voice,
         * the switch's commit), not for key input. */
        val e = engine ?: latinEngine
        val target: InputConnection = currentInputConnection
            ?: return super.onKeyDown(keyCode, event)

        val consumed = try {
            e?.onKey(
                keyCode, event.metaState, target,
                onTextKey = { base, layout -> noteSuggestionLiveKey(base, layout) },
            ) ?: false
        } catch (ex: UnsatisfiedLinkError) {
            Log.e(TAG, "hunmin: native library unavailable", ex)
            engine = null
            latinEngine = null
            false
        }
        /* ReqMode8's automatic switch (ruled 2026-11-01, issue #164): the engine judged
         * the finished word and has already delivered it in the judged language,
         * so what is left is the MODE half -- and here the mode is which adapter
         * receives the next key, which only this service knows. Taken on every
         * key because the judgement fires on the boundary key, which is usually
         * one the engine declined (space).
         *
         * The answer is a MODE, not a direction: the engine says which language
         * the word was in, and the frontend adopts it. The earlier form tested
         * `judged == LATIN && isHangulMode` only, so a word judged HANGUL while
         * the Latin slot was active was TAKEN and dropped -- take_judgement is
         * consuming -- and the E1 gate's symmetric line ("typed in one stream,
         * both directions") could never pass on this frontend. */
        val judged = adoptJudgement(e)
        /* The trace line goes AFTER the judgement (issue #374): `judged` and the
         * mode the switch adopted belong to this key's line, the order IBus,
         * fcitx5 and TSF have. The adapter recorded what it decided; the
         * judgement is only here. */
        e?.takeKeyTrace()?.let { tr ->
            HunminTraceRecorder.event(
                tr.base, tr.shift, tr.mods, tr.id, tr.char, tr.commit, tr.preedit, tr.consumed,
                judged = languageWord(judged),
                mode = languageWord(if (isHangulMode) HUNMIN_LANGUAGE_HANGUL else HUNMIN_LANGUAGE_LATIN))
        }
        return if (consumed) true else super.onKeyDown(keyCode, event)
    }

    /**
     * Take the engine's judgement and adopt it as the mode (ReqMode8).
     *
     * The answer is a MODE, not a direction: the engine says which language the
     * finished word was in, and the frontend adopts it. Called from BOTH places a
     * boundary can happen — the general key path and the space branch, which
     * returns early — because `takeJudgement` is consuming: a judgement left
     * pending on one path is a switch that never fires.
     */
    private fun adoptJudgement(e: HunminAdapter?): Int {
        val judged = e?.takeJudgement() ?: -1
        /* Logged because the judgement is invisible otherwise: it is a value the
         * engine produces once per boundary and the frontend consumes, so "the
         * switch did not happen" cannot be told apart from "the engine did not
         * judge" without it. -1 means no judgement; 0/1 is the language. */
        Log.d(TAG, "judgement: judged=$judged hangulMode=$isHangulMode layerHangul=${e?.isHangulLanguage()} autoswitch=${e?.autoswitch()}")
        if (judgedModeDiffers(judged, isHangulMode)) {
            // #352: automatic judgement still reports the mode it adopted.
            toggleHangulEnglish(ModeToggleOrigin.AUTOMATIC_JUDGEMENT)
        }
        return judged
    }

    /**
     * Key *release*, fed to a waiting capture for one reason only: binding a bare
     * modifier (Right Alt on its own) can only be decided on the release, because
     * while the modifier is down the service cannot yet know whether a chord is
     * coming. Everything else passes straight through.
     */
    override fun onKeyUp(keyCode: Int, event: KeyEvent): Boolean {
        if (KeyCaptureSession.feed(KeyEvent.ACTION_UP, keyCode, event.metaState)) return true
        return super.onKeyUp(keyCode, event)
    }

    /** Toggle between Hangul and English (Latin) mode. */
    private fun toggleHangulEnglish(origin: ModeToggleOrigin) {
        /* #463 §2.4: clear the chip and settle an unselected pending round as
         * mode-switched (a tap already settled kept at tap). */
        settleCandidateModeSwitch(nowUs())
        /* The layer's action first (FE7): it commits the pending word at the
         * boundary, switches language and attaches the other slot's layout, in
         * the same place every frontend does it. Only a one-language adapter
         * falls through to the hand-rolled swap below. */
        val target0 = currentInputConnection
        val eng = engine
        if (eng != null && eng.toggleLanguage(target0)) {
            // One mode indication: the soft pair follows the toggle (KP17 —
            // the surfaces are independent in layout, not in the user's mode).
            touchEngine?.toggleLanguage(target0)
            isHangulMode = eng.isHangulLanguage()
            modeStore.remember(KEY_HANGUL_MODE, isHangulMode)
            if (target0 != null) eng.updatePreedit(target0)
            Log.i(TAG, "hunmin: language action by the layer -> ${if (isHangulMode) "한글" else "English"}")
            reportMode(origin, if (isHangulMode) "한글" else "English")
            picker?.setMicState(if (isHangulMode) VoiceState.IDLE else VoiceState.ERROR)
            picker?.setMode(isHangulMode)
            picker?.setActiveLayout(currentLayout())
            // The keypad follows the mode too (issue #299 bug 1: the toggle
            // updated the strip only, so the grid stayed Hangul while the
            // engine composed English).
            refreshKeypad()
            return
        }
        isHangulMode = !isHangulMode
        modeStore.remember(KEY_HANGUL_MODE, isHangulMode)
        val target = currentInputConnection ?: return
        touchEngine?.toggleLanguage(target)

        if (isHangulMode) {
            // Switching to Hangul: commit the Latin word first (boundary)
            latinEngine?.commitWord(target)
            engine?.updatePreedit(target)
            Log.i(TAG, "hunmin: switched to Hangul mode ($layoutId)")
            reportMode(origin, "한글")
        } else {
            // Switching to English: commit the Hangul word first (boundary)
            engine?.commitWord(target)
            latinEngine?.updatePreedit(target)
            Log.i(TAG, "hunmin: switched to English mode ($latinLayoutId)")
            reportMode(origin, "English")
        }
        picker?.setMicState(
            if (isHangulMode) VoiceState.IDLE
            else VoiceState.ERROR
        )
        picker?.setMode(isHangulMode)
        // The name follows the mode: 한 shows the 한글 array, 영 the 영문 one.
        picker?.setActiveLayout(currentLayout())
        refreshKeypad()
    }

    /** Show transient mode indicator (like Samsung's toast). */
    private fun showModeToast(mode: String) {
        showIndicator("($mode)")
    }

    /** #352 (KP19): feedback depends on who asked for the toggle. */
    private fun reportMode(origin: ModeToggleOrigin, mode: String) {
        if (origin.showModeToast) showModeToast(mode)
    }

    /**
     * The transient one-line indicator OverlayActivity renders.
     *
     * Separate from [showModeToast] because the parenthesised form is the MODE
     * indicator's convention; a sentence like "자동 한/영: 꺼짐 (사전 없음)"
     * already carries its own punctuation and would read as a nesting of two
     * conventions if it were wrapped.
     */
    private fun showIndicator(text: String) {
        // Use OverlayActivity for Toast since IME Service can't show Toast directly
        val intent = android.content.Intent(this, OverlayActivity::class.java).apply {
            action = OverlayActivity.ACTION_SHOW_TOAST
            putExtra(OverlayActivity.EXTRA_TOAST_TEXT, text)
            addFlags(android.content.Intent.FLAG_ACTIVITY_NEW_TASK)
        }
        startActivity(intent)
    }

    /** Toggle the engine's automatic Hangul/English switch on/off. */
    private fun toggleAutoHangulEnglish() {
        /* ReqMode13: the state is ONE value the engine owns. This binding reads
         * it, asks for the inverse, and then reports what the engine ANSWERED --
         * ON is refused when the modes data is absent (B3's gate, issue #169),
         * so echoing the request would show a state the judgement cannot use. */
        val current = autoswitchValue()
        if (current == null) {
            Log.w(TAG, "hunmin: autoswitch requested but no engine can answer")
            return
        }
        val wanted = current == 0
        val answer = applyAutoswitch(wanted)
        Log.i(TAG, "hunmin: autoswitch requested=$wanted engine=$answer")
        announceAutoswitch(answer, wanted)
    }

    /**
     * The engine's automatic-switch value, or null when no live layer can answer
     * (not started, or the engine has no such option).
     *
     * The pair layer is asked first because it is the one the judgement runs on;
     * `latinEngine` is the same engine seen one-language, and it answers the
     * same unless the pair is gone.
     */
    private fun autoswitchValue(): Int? =
        engine?.autoswitch() ?: latinEngine?.autoswitch()

    /**
     * Write [on] to every live layer and record what the ENGINE answered.
     *
     * Two things this is not allowed to be. It is not a per-frontend copy of the
     * value: what it stores is the read-back, so a gate refusal is stored as
     * OFF rather than as the request (ReqMode13, issue #169). And it is not
     * editor-scoped: the layer is rebuilt per editor and its ic starts OFF, so
     * the platform's prefs are what carry the preference to the next editor,
     * re-applied in [onStartInput].
     *
     * @return the engine's answer (0/1), or null when no layer answered.
     */
    private fun applyAutoswitch(on: Boolean): Int? {
        val previous = autoswitchValue()
        var answer: Int? = null
        for (layer in listOfNotNull(engine, latinEngine, touchEngine)) {
            val v = layer.setAutoswitch(on)
            if (v != null) answer = v
        }
        if (answer != null) {
            getSharedPreferences(PREFS, MODE_PRIVATE).edit()
                .putBoolean(KEY_AUTOSWITCH, answer == 1).apply()
            if (previous != answer) {
                /* #482 §5.2: a state change is a candidate boundary; clear
                 * stale Latin chips/round so OFF has no Latin UI or FE25 carry-over. */
                settleCandidateBoundary(touchEngine?.preedit(), nowUs())
            }
            /* #482 §5.2: the English TEXT strip follows autoswitch ON/OFF. */
            keypad?.setAutoswitch(answer == 1)
        }
        return answer
    }

    /**
     * Re-apply the stored preference to freshly built layers.
     *
     * Called from [onStartInput], where both adapters are new and their layers
     * therefore start from the engine's default (OFF, B3). Without this the
     * feature would turn itself off on every field change -- the "saved, reloaded,
     * did nothing" defect class.
     */
    private fun restoreAutoswitch() {
        val prefs = getSharedPreferences(PREFS, MODE_PRIVATE)
        if (!prefs.getBoolean(KEY_AUTOSWITCH, false)) return
        val answer = applyAutoswitch(true) ?: return
        if (answer != 1) {
            Log.i(TAG, "hunmin: stored autoswitch=on refused by the engine; stored OFF")
        }
    }

    /** Tell the user what happened, in the same transient indicator the mode
     *  switches use: a state change with no feedback reads as a dead key. */
    private fun announceAutoswitch(answer: Int?, wanted: Boolean) {
        val text = when {
            answer == null -> "자동 한/영: 사용할 수 없음"
            answer == 1 -> "자동 한/영: 켜짐"
            wanted -> "자동 한/영: 꺼짐 (사전 없음)"
            else -> "자동 한/영: 꺼짐"
        }
        showIndicator(text)
    }

    /**
     * Open the Hanja candidate window for the current preedit, or (FE22) for
     * the client's selected Hanja text when there is no composition.
     */
    private fun openHanjaWindow() {
        val e = engine
        if (e == null) {
            Log.w(TAG, "hunmin: Hanja window requested but engine is null")
            return
        }
        // FE21: during a conversion the Hanja key is the one-gesture cancel.
        if (e.conversionActive()) {
            hanjaOrigin = null
            resumeCandidatesAfterHanja()
            currentInputConnection?.let { e.cancelConversion(it) }
            return
        }
        val preedit = e.preedit()
        val reverse = preedit.isEmpty()
        val source = if (reverse) {
            val target = currentInputConnection
            if (target == null) {
                Log.i(TAG, "hunmin: no input connection for Hanja selection lookup")
                return
            }
            val selected = e.selectedText(target)
            if (selected.isEmpty()) {
                Log.i(TAG, "hunmin: no preedit or selected Hanja for Hanja lookup")
                return
            }
            selected
        } else {
            preedit
        }
        val count = if (reverse) e.suggestReverse(source) else e.beginCandidates(preedit)
        if (count == 0) {
            Log.i(TAG, "hunmin: no Hanja candidates for '$source'")
            return
        }
        /* FE21/24 (#463 §2.3): opening Hanja suspends the FE24 list on the
         * touch owner and hides the strip; every exit path calls suspend(0). */
        suspendCandidatesForHanja()
        val origin = HanjaOrigin(activeEditor?.token ?: 0L, ++nextHanjaRoundToken)
        hanjaOrigin = origin
        launchHanjaList(preedit, count, reverse, origin)
    }

    /**
     * Show the engine's current candidate list for [round].
     *
     * The list is read here and shipped in the intent because the dialog is a
     * separate Activity; the conversion session itself stays in the adapter.
     * detail is the engine's "ko | en [tag]" gloss (hunmin.hanja/2); the kind
     * label (hanja/word/idiom) is dropped — the gloss itself says what the
     * candidate is, and a "hanja:" prefix in front of an already-glossed
     * candidate was pure noise.
     */
    private fun launchHanjaList(
        round: String,
        count: Int,
        reverse: Boolean = false,
        origin: HanjaOrigin? = null,
    ) {
        val e = engine ?: return
        val token = origin ?: hanjaOrigin ?: return
        val candidates = mutableListOf<String>()
        val details = mutableListOf<String>()
        for (i in 0 until count) {
            candidates.add(e.suggestText(i))
            details.add(e.suggestDetail(i))
        }
        // The title shows what is on screen (converted prefix + remainder) while
        // a session is live; the list itself is the remainder's round. A reverse
        // list (FE22) is for the selected Hanja text.
        val shown = if (!reverse && e.conversionActive()) e.conversionDisplay() else round
        val intent = android.content.Intent(this, OverlayActivity::class.java).apply {
            action = OverlayActivity.ACTION_SHOW_HANJA
            putExtra(OverlayActivity.EXTRA_HANJA_PREEDIT, shown)
            putExtra(OverlayActivity.EXTRA_HANJA_CANDIDATES, candidates.toTypedArray())
            putExtra(OverlayActivity.EXTRA_HANJA_DETAILS, details.toTypedArray())
            putExtra(OverlayActivity.EXTRA_HANJA_REVERSE, reverse)
            putExtra(OverlayActivity.EXTRA_HANJA_ORIGIN_EDITOR, token.editorToken)
            putExtra(OverlayActivity.EXTRA_HANJA_ORIGIN_ROUND, token.roundToken)
            addFlags(android.content.Intent.FLAG_ACTIVITY_NEW_TASK)
        }
        startActivity(intent)
    }


    /** The stored case label while a trace is wanted; absent = off. */
    private fun storedTraceCase(): String? =
        getSharedPreferences(PREFS, MODE_PRIVATE).getString(TRACE_PREF_CASE, null)

    /**
     * Open both sinks (engine key trace + the #312 UI trace). [resume] appends
     * instead of truncating, for a service restart inside one session.
     */
    private fun openTrace(case: String, source: String, resume: Boolean) {
        // #333's risk finding: an evaluation trace must not write the keys of
        // a password/PIN editor into filesDir. The guard is the same shared
        // policy the key paths use.
        if (isSecureEditor) {
            Log.i(TAG, "hunmin: trace not opened in a secure editor")
            return
        }
        /* KP27: one session for both sinks — the same `started`, and the same
         * monotonic origin for every `t`. Both metas name it, so the physical
         * and the on-screen record of one session can be read together; before
         * this they carried different markers (measured 2026-12-04). */
        TraceSession.begin()
        /* The configuration in force rides the ui meta (free: the conformance
         * checker skips meta). Without it a cost number cannot say whether it
         * was the 2 % margin or the 8 %, split or not, on which device. */
        val cfg = resources.configuration
        val split = KeypadGeometry.shouldSplit(
            cfg.orientation == android.content.res.Configuration.ORIENTATION_LANDSCAPE,
            minOf(cfg.screenWidthDp, cfg.screenHeightDp),
        )
        UiTraceRecorder.setSessionMeta(
            marginPercent = readEdgeMargin().percent,
            split = split,
            device = "${android.os.Build.MANUFACTURER} ${android.os.Build.MODEL} " +
                "API ${android.os.Build.VERSION.SDK_INT}",
            deleteUnit = readSwipeUnit().pref,
            candidateArm = candidateArmLabel(),
        )
        HunminTraceRecorder.caseLabel = case
        HunminTraceRecorder.source = source
        HunminTraceRecorder.enable(java.io.File(filesDir, TRACE_FILE), layoutId, append = resume,
            data = dataDir?.absolutePath, latinLayout = latinLayoutId)
        // #312 evaluation: the UI-layer sink (gestures, symbol commits, pages,
        // shift) rides the same toggle, its own file.
        UiTraceRecorder.enable(java.io.File(filesDir, UI_TRACE_FILE), case, resume = resume)
    }

    private fun closeTrace() {
        HunminTraceRecorder.close()
        UiTraceRecorder.disable()
        /* The session ends with the last sink (KP27) unless the FE25 writer is
         * still armed (#463 §5.1); the next enable starts a new `started`. */
        syncTraceSessionAlive()
    }

    /** #463 §6/§8.2: the candidate arm is data presence on the shipped or
     *  debug-sideloaded root (ON vs OFF natural-session grouping). */
    private fun candidateArmLabel(): String {
        val roots = listOfNotNull(dataDir, candidateExtraRoot)
        val present = roots.any { File(it, "candidate/lexicon.bin").isFile }
        return if (present) "on" else "off"
    }

    /**
     * Re-open a trace the last session left on (only where tracing is allowed
     * at all: a released IME has no receiver, so the pref is never set).
     */
    private fun resumeTraceIfEnabled() {
        if (isSecureEditor) return
        val debuggable = (applicationInfo.flags and ApplicationInfo.FLAG_DEBUGGABLE) != 0
        if (!debuggable) return
        val case = storedTraceCase() ?: return
        val source = getSharedPreferences(PREFS, MODE_PRIVATE)
            .getString(TRACE_PREF_SOURCE, "") ?: ""
        openTrace(case, source, resume = true)
        Log.i(TAG, "hunmin: trace resumed after a service restart (case=$case)")
    }

    /** Origin of the current Hanja overlay conversation (FE23/FE27). */
    private var hanjaOrigin: HanjaOrigin? = null
    private var nextHanjaRoundToken: Long = 0L

    private fun endHanjaConversation() {
        hanjaOrigin = null
        resumeCandidatesAfterHanja()
    }

    /**
     * Receive the Hanja picked in OverlayActivity and commit it.
     *
     * OverlayActivity is started with startActivity (not startActivityForResult)
     * and an IME is a Service, not an Activity, so it can never receive an
     * activity result. The dialog therefore broadcasts the choice back; this
     * receiver commits it through [HunminAdapter.commitHanja], which flushes the
     * composing Hangul first so the Hanja REPLACES it. commitExternalText would
     * append after it ("한恨"), because that path is invariant 5's voice
     * pass-through, not a conversion. Explicit-package broadcast, so only this
     * app hears it. Every broadcast must carry the active editor/round origin
     * token or it is dropped (FE23/FE27 E5).
     */
    private val hanjaReceiver = object : BroadcastReceiver() {
        override fun onReceive(context: Context?, intent: Intent?) {
            val action = intent?.action
            val hanjaAction = action == OverlayActivity.ACTION_HANJA_SELECTED ||
                action == OverlayActivity.ACTION_HANJA_CANCELLED ||
                action == OverlayActivity.ACTION_HANJA_STEP
            val expected = hanjaOrigin
            if (hanjaAction) {
                val inEditor = intent?.getLongExtra(
                    OverlayActivity.EXTRA_HANJA_ORIGIN_EDITOR, 0L,
                ) ?: 0L
                val inRound = intent?.getLongExtra(
                    OverlayActivity.EXTRA_HANJA_ORIGIN_ROUND, 0L,
                ) ?: 0L
                if (!hanjaOriginMatches(expected, inEditor, inRound, activeEditor?.token)) {
                    Log.i(TAG, "hunmin: dropped stale Hanja broadcast action=$action")
                    return
                }
            }
            val target = currentInputConnection
            val e = engine
            if (action == OverlayActivity.ACTION_HANJA_SELECTED) {
                val selected = intent.getStringExtra(OverlayActivity.EXTRA_SELECTED_HANJA)
                val reverse = intent.getBooleanExtra(OverlayActivity.EXTRA_HANJA_REVERSE, false)
                val index = intent.getIntExtra(OverlayActivity.EXTRA_SELECTED_INDEX, -1)
                if (target == null) { endHanjaConversation(); return }
                if (reverse) {
                    // FE22: replace the selected Hanja with the chosen Hangul reading.
                    if (!selected.isNullOrEmpty()) {
                        val ok = e?.replaceSelection(target, selected) ?: false
                        Log.i(TAG, "hunmin: Hanja selected '$selected' reverse=true committed=$ok")
                    }
                    endHanjaConversation()
                    return
                }
                if (e != null && index >= 0) {
                    // FE21: a selection converts its span; a non-empty remainder
                    // keeps composing and re-opens the dialog on it, while an
                    // empty one delivers the whole session.
                    val next = e.chooseCandidate(target, index)
                    if (next > 0) {
                        e.updatePreedit(target)
                        launchHanjaList(e.conversionRound(), next, origin = expected)
                    } else {
                        e.updatePreedit(target)
                        endHanjaConversation()
                    }
                    Log.i(TAG, "hunmin: Hanja index=$index next=$next")
                } else if (!selected.isNullOrEmpty()) {
                    // Pre-#303 callers send the text only.
                    e?.commitHanja(target, selected)
                    endHanjaConversation()
                    Log.i(TAG, "hunmin: Hanja selected '$selected' committed")
                } else {
                    endHanjaConversation()
                }
                return
            }
            when (action) {
                OverlayActivity.ACTION_HANJA_CANCELLED -> {
                    // Back/cancel in the dialog is the one-gesture cancel (FE21):
                    // the whole session is undone, nothing was delivered. A no-op
                    // when no round was chosen (and for a reverse list).
                    if (target != null) e?.cancelConversion(target)
                    endHanjaConversation()
                }
                OverlayActivity.ACTION_HANJA_STEP -> {
                    val delta = intent.getIntExtra(OverlayActivity.EXTRA_HANJA_STEP, 0)
                    // Stepping is legal on the first round too (FE21: the match
                    // can be stepped before anything is chosen). Every exit path
                    // resumes the FE24 suspension — invalid/closed/failed/empty
                    // step included, because the dialog already finished without
                    // ACTION_HANJA_CANCELLED (#463 §2.3).
                    val decision = planHanjaStep(
                        enginePresent = e != null,
                        candidatesOpen = e?.candidatesOpen() == true,
                        delta = delta,
                    ) { e!!.stepCandidates(delta) }
                    if (decision.resume) {
                        endHanjaConversation()
                    } else if (e != null) {
                        launchHanjaList(e.conversionRound(), decision.nextCount, origin = expected)
                    }
                }
            }
        }
    }

    private fun registerHanjaReceiver() {
        val filter = IntentFilter().apply {
            addAction(OverlayActivity.ACTION_HANJA_SELECTED)
            addAction(OverlayActivity.ACTION_HANJA_CANCELLED)
            addAction(OverlayActivity.ACTION_HANJA_STEP)
        }
        @Suppress("DEPRECATION")
        if (android.os.Build.VERSION.SDK_INT >= 33) {
            registerReceiver(hanjaReceiver, filter, Context.RECEIVER_EXPORTED)
        } else {
            registerReceiver(hanjaReceiver, filter)
        }
    }


    /**
     * Ask for speech, then commit whatever comes back verbatim.
     *
     * The whole point of routing this through [HunminAdapter.commitExternalText]
     * and never through `onKey` is invariant 5: spoken Hangul fed to
     * hunmin_ic_process would be composed a second time. Every failure below
     * therefore leaves the IME typing and reports itself, because a voice
     * attempt that throws into the key path takes the whole keyboard with it.
     */
    private fun cancelVoiceSession() {
        val session = voiceSession ?: return
        voiceSession = null
        voiceOrigin = null
        // Drop late callbacks from a cancelled capture (FE8: cancellation
        // discards the result rather than delivering it later).
        session.onResult = null
        session.stop()
        picker?.setMicState(VoiceState.IDLE)
    }

    fun startVoiceInput() {
        Log.i(TAG, "voice: startVoiceInput (hangul=$isHangulMode, inFlight=${voiceSession != null})")
        if (voiceSession != null) {
            // Already listening; a second tap cancels, which is what a mic
            // button that toggles is expected to do.
            cancelVoiceSession()
            return
        }
        // FE8 2027-01-01: capture the originating session, EditorKey and
        // InputConnection; a result is delivered only to that same live editor.
        val origin = VoiceOrigin(
            sessionToken = activeEditor?.token ?: 0L,
            key = editorSessions.activeKey,
            connection = currentInputConnection,
        )
        // Determine language based on current mode
        val language = if (isHangulMode) "ko-KR" else "en-US"
        val session = VoiceSession(
            this,
            recognizerFactory = { PlatformRecognizer(this, language) },
            permissionGate = AndroidPermissionGate(this)
        )
        // Show listening state (blue)
        picker?.setMicState(VoiceState.LISTENING)
        session.onResult = { result ->
            if (voiceSession !== session) {
                Log.i(TAG, "hunmin: cancelled voice session reported; dropped")
            } else {
                voiceSession = null
                voiceOrigin = null
                picker?.setMicState(VoiceState.IDLE)
                when (result) {
                    is VoiceResult.Got -> {
                        // Verify the service is still on the same editor and
                        // input connection before committing: the user can
                        // switch fields mid-utterance, and committing into the
                        // wrong one is worse than dropping it.
                        if (origin.matches(
                                activeEditor?.token,
                                editorSessions.activeKey,
                                currentInputConnection,
                            )
                        ) {
                            commitExternalText(result.text)
                        } else {
                            Log.i(TAG, "hunmin: the editor changed during dictation; dropped")
                        }
                    }
                    is VoiceResult.Failed ->
                        Log.w(TAG, "hunmin: voice failed (${result.reason})")
                    VoiceResult.NothingHeard -> Log.i(TAG, "hunmin: nothing heard")

                    // The prompt is up and nothing else happened. Not a failure
                    // and not [PermissionDenied]: no answer exists yet, and the
                    // IME cannot receive one (B5). Tapping the mic again after
                    // the dialog closes re-reads checkSelfPermission and either
                    // starts the recogniser or reports the denial.
                    VoiceResult.PermissionAsked ->
                        Log.i(TAG, "hunmin: asked for RECORD_AUDIO; tap the mic again " +
                            "once the dialog is done")

                    // Not granted, and nobody asked or the user said no. A real
                    // outcome, not an error to retry: the keyboard keeps typing
                    // and says where the switch is, because on this path there
                    // is no settings surface of ours to send the user to.
                    VoiceResult.PermissionDenied ->
                        Log.w(TAG, "hunmin: RECORD_AUDIO not granted; grant it in " +
                            "Settings > Apps > Default keyboard apps. The keyboard " +
                            "itself is unaffected.")

                    VoiceResult.Unavailable ->
                        Log.w(TAG, "hunmin: no speech path on this device; IME unaffected")
                }
            }
        }
        voiceOrigin = origin
        voiceSession = session
        session.start()
    }

    /**
     * Invariant 5's front door: text from outside the keyboard.
     *
     * The voice launcher (P5's remaining half) calls this with recognised text
     * and never touches hunmin_ic_process. Kept as a public method rather than
     * inlined into a future RecognizerIntent handler so tier E1 can drive it
     * with a mocked InputConnection and no recogniser at all -- recognition is
     * an external service and is deliberately untested, but the *path* into the
     * engine is ours and is testable.
     */
    fun commitExternalText(text: String): Boolean {
        val e = engine ?: return false
        val target = currentInputConnection ?: return false
        val preeditBefore = touchEngine?.preedit()
        clearChipOnly()
        settleCandidateBoundary(preeditBefore, nowUs(), clearUi = false)
        touchEngine?.candidateContextClear()
        e.commitExternalText(target, text)
        return true
    }

    /**
     * The IME's only on-screen surface: the active layout, tappable to change it.
     *
     * This is not decoration. A hardware-key IME still needs an input view,
     * because key events reach an IME through the IME window and a service that
     * shows no view has nowhere for them to arrive (DESIGN-FRONTEND.md Part B B1) --
     * verified on the emulator, where one `input keyevent KEYCODE_K` alone puts
     * ㄱ in the field. The picker now occupies that view; a soft keyboard would
     * replace its body, not its existence.
     */
    override fun onCreateInputView(): View {
        val view = LayoutPicker(this)
        view.applyStyle(toolbarStyle())
        view.setLayouts(LayoutRegistry.sorted(availableLayouts()))
        view.setActiveLayout(currentLayout())
        // The indicator opens the settings window AT the layout section rather
        // than showing a dropdown: choosing a layout is a setting, and a second
        // place to choose it would be a second source of truth for which one is
        // active.
        view.onLayoutClicked = { OverlayActivity.startSettings(this, OverlayActivity.SECTION_LAYOUT_HANGUL) }
        view.onSettingsClicked = { OverlayActivity.startSettings(this) }
        view.onMicClicked = { startVoiceInput() }
        view.onHanjaClicked = { openHanjaWindow() }
        // #352: the strip already shows the mode; no focus-stealing toast.
        view.onModeClicked = { toggleHangulEnglish(ModeToggleOrigin.UI) }
        // Assigned last: `picker` is a mutable property, so Kotlin cannot smart-
        // cast it for the bind() call above. Binding before the field is set also
        // means the picker's first onItemSelected -- which Spinner fires as soon as
        // it has an adapter -- cannot reach a half-built service.
        picker = view

        /* The soft keypad (issue #299) sits UNDER the strip, never instead of
         * it: the strip is the IME window hardware keys arrive through (B1),
         * and KP12 hides only the grid when a physical keyboard is exposed.
         * Each callback into a path the hardware side already uses —
         * touch is hardware (design §1). */
        val pad = KeypadView(this)
        pad.setSymbols(symbolScreen)
        pad.setExtended(extendedScreen)
        pad.setMath(mathScreen)
        pad.setEmoji(emojiScreen)
        pad.setKaomoji(kaomojiScreen)
        pad.setNumeric(numericScreen)
        pad.onCharacterKey = { keyCode, metaState -> dispatchTouchKey(keyCode, metaState) }
        pad.onSymbol = { ch -> commitSymbolFromTouch(ch) }
        // #352: the keypad's keycaps already show the mode; suppress the toast.
        pad.onToggleLanguage = { toggleHangulEnglish(ModeToggleOrigin.UI) }
        pad.onReturnToText = { hangul ->
            // KP9: return to the mode the symbol page was entered from. A
            // toggle only if the mode drifted while the page was up.
            // #352: this is a UI-initiated correction, so no toast either.
            if (isHangulMode != hangul) toggleHangulEnglish(ModeToggleOrigin.UI)
        }
        pad.onCandidateSelected = { c -> commitCandidate(c) }
        pad.onSwipeLeftDelete = { deleteBySwipeUnit() }
        // Space's swipe-left moves the cursor instead of deleting (2026-11-26
        // usability evaluation: the drag other IMEs use for the cursor was
        // deleting text here). A key event through the same path, so the
        // boundary rule applies — the composing word lands first, then the
        // cursor moves in the client.
        pad.onCursorLeft = { dispatchTouchKey(KeyEvent.KEYCODE_DPAD_LEFT, 0) }
        // KP14/KP7: backspace long-press repeats WORD deletion (~0.2 s, the
        // view owns the timer); the unit is the ruling's, not the setting's.
        pad.onWordDelete = { deleteByUnit(DeleteUnit.WORD, "long_press") }
        pad.longPressTimeoutMs = readLongPressTimeout()
        pad.touchOffsetProvider = { bucket, keyId -> touchCorrection.offset(bucket, keyId) }
        pad.onTouchSample = { bucket, keyId, sample ->
            touchCorrection.observe(bucket, keyId, sample)
        }
        keypad = pad
        refreshKeypad()
        updateKeypadVisibility()

        val root = PointerTrackingRoot(this)
        root.orientation = LinearLayout.VERTICAL
        pad.pointerTracker = root
        root.addView(view, LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT))
        root.addView(pad, LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT))
        /* The platform draws a navigation-bar strip OVER the bottom of the IME
         * window (input_method_navigation_bar_view, with a Back button).
         * Measured on the AVD: without this padding the keypad's bottom row
         * sat under it, and a tap on 기호 landed on Back — KEYCODE_BACK hid
         * the IME instead of opening the symbol page. Pad by the system-bar
         * insets so every keycap is above the strip and tappable. */
        ViewCompat.setOnApplyWindowInsetsListener(root) { v, insets ->
            val bars = insets.getInsets(WindowInsetsCompat.Type.systemBars())
            v.setPadding(bars.left, bars.top, bars.right, bars.bottom)
            insets
        }
        return root
    }

    /**
     * A keycap tap enters the SOFT surface's own key path (KP17): the touch
     * engine pair (dubeolsik + us-qwerty, fixed), independent of the hardware
     * path and the layout setting — the two surfaces' UX characteristics are
     * opposite (maintainer: hardware has no gestures but easy repeat, soft the
     * reverse), so each is optimized separately. The policies here mirror the
     * hardware ones because they are about the EDITOR (space boundary,
     * judgement, secure editor), not because the surfaces share an engine.
     * A declined key is forwarded explicitly (synthesized events are dropped
     * by the platform's default forwarding — measured, bugs 2/3).
     *
     * Returns WHAT HAPPENED as [TouchOutcome] (KP27): the press record is
     * written after this answer is known, so a press that never reached the
     * adapter is visible as `none`/`forwarded` instead of being unaccounted for
     * (measured 2026-12-04: 107 of 1,142 presses, 9.4 %, had no answer).
     */
    /** True while [deleteByUnit] sends its own DELs, so the tap record below
     *  is not written for them as well. */
    private var inUnitDelete = false

    private fun dispatchTouchKey(keyCode: Int, metaState: Int): TouchOutcome {
        /* #400: a backspace tap is one delete action in the key unit. Written
         * once the outcome is known, like the press record; the unit paths send
         * their DELs through here too, and [inUnitDelete] keeps their record
         * apart from the tap's. */
        val tapDelete = keyCode == KeyEvent.KEYCODE_DEL && !inUnitDelete
        val before = if (tapDelete) touchEngine?.preedit()?.length ?: 0 else 0
        val out = dispatchTouchKeyRaw(keyCode, metaState)
        if (tapDelete) {
            val afterPreedit = touchEngine?.preedit() ?: ""
            UiTraceRecorder.delete(
                DeleteUnit.KEY.pref, "tap", before, afterPreedit.length, 1, 0,
            )
            keypad?.onSoftDelete(
                DeleteUnit.KEY.pref, "tap", before, afterPreedit.length, 1, afterPreedit,
            )
        }
        return out
    }

    private fun dispatchTouchKeyRaw(keyCode: Int, metaState: Int): TouchOutcome {
        val target = currentInputConnection
            ?: return TouchOutcome("none", false, "", "")
        val now = SystemClock.uptimeMillis()
        val down = KeyEvent(now, now, KeyEvent.ACTION_DOWN, keyCode, 0, metaState)
        /* Editor policy, shared because it is about the EDITOR, not a surface:
         * a password field gets literal keys, no composition (issue #13). */
        if (isSecureEditor) {
            forwardTouchToApp(target, down, keyCode, metaState)
            return TouchOutcome("forwarded", false, "", "")
        }
        val e = touchEngine
        if (e == null) {
            forwardTouchToApp(target, down, keyCode, metaState)
            return TouchOutcome("forwarded", false, "", "")
        }
        /* Editor hygiene at a surface switch: the hardware pair may hold a
         * word in flight, and the editor has ONE composing region. Deliver it
         * before the soft surface composes (the same boundary primitive the
         * mode toggle uses). This is text order in the shared editor, not a
         * coupling of the two implementations' layouts or state. */
        if (engine?.preedit()?.isNotEmpty() == true) engine?.commitWord(target)
        val preeditBefore = e.preedit()
        val shownBefore = candidateLifecycle.shown
        /* #463 §2.4: clear the chip before the key so a stale index can never
         * be tapped; the classification below still knows a list was open. */
        clearChipOnly()
        if (keyCode == KeyEvent.KEYCODE_SPACE) {
            // The soft surface's own boundary: word delivered, then the space.
            val word = e.preedit()
            settleCandidateBoundary(preeditBefore, nowUs(), clearUi = false)
            e.commitWord(target)
            target.commitText(" ", 1)
            adoptJudgement(e)
            return TouchOutcome("engine", true, word + " ", "")
        }
        var candidateSelected = false
        val consumed = try {
            e.onKey(
                keyCode, metaState, target,
                keyId = touchEngineKeyId(keyCode),
                candidatesOpen = shownBefore.isNotEmpty(),
                onTextKey = { base, layout -> noteSuggestionLiveKey(base, layout) },
                onCandidateSelect = {
                    val targetCandidate = shownBefore.firstOrNull()
                    if (targetCandidate != null) {
                        commitCandidate(targetCandidate, shownBefore.size)
                        candidateSelected = true
                    }
                    true
                },
            )
        } catch (ex: UnsatisfiedLinkError) {
            Log.e(TAG, "hunmin: native library unavailable (touch)", ex)
            touchEngine = null
            false
        }
        adoptJudgement(e)
        if (!candidateSelected && candidateActive())
            refreshCandidates(restoreOnly = consumed && keyCode == KeyEvent.KEYCODE_DEL)
        if (!consumed) {
            /* MEASURED (issue #299, bugs 2/3): the platform's default key
             * forwarding does NOT deliver a SYNTHESIZED KeyEvent to the app —
             * hardware events carry a keyboard source, ours do not. A declined
             * touch key is forwarded EXPLICITLY, down and up.
             *
             * The press record's `commit` is what THIS key actually delivered
             * (empty for a clean declined BackSpace), and `preedit` is the
             * layer's remaining display. Recording preedit as commit hid a
             * stale re-commit like #515 from ui.trace. */
            forwardTouchToApp(target, down, keyCode, metaState)
            return forwardedTouchOutcome(e.lastDelivered(), e.preedit())
        }
        return TouchOutcome("engine", true, e.lastDelivered(), e.preedit())
    }

    /** Explicit pass-through of a declined touch key; Enter is the editor's
     *  action first (Done/Go/Send/Next), a newline key when there is none. */
    private fun forwardTouchToApp(ic: InputConnection, down: KeyEvent, keyCode: Int, metaState: Int) {
        if (keyCode == KeyEvent.KEYCODE_ENTER && sendDefaultEditorAction(true)) return
        ic.sendKeyEvent(down)
        ic.sendKeyEvent(KeyEvent(down.downTime, SystemClock.uptimeMillis(), KeyEvent.ACTION_UP, keyCode, 0, metaState))
    }

    /** AOSP META_CTRL_ON, javap -constants android.jar (API 35) — the same
     *  value HunminAdapterTest pins. Ctrl+DEL is the app's own word-delete. */
    private val metaCtrlOn = 0x00001000

    /** KP14's stored delete unit; KEY is the provisional default. */
    /** KP24: the palm margin the grid lays out with (EdgeMargin.percent). */
    private fun readEdgeMargin(): EdgeMargin =
        EdgeMargin.of(
            try {
                getSharedPreferences(PREFS, MODE_PRIVATE)
                    .getInt(HunminPrefs.KEYPAD_EDGE_MARGIN, EdgeMargin.DEFAULT.percent)
            } catch (e: Exception) {
                EdgeMargin.DEFAULT.percent
            },
        )

    private fun readSwipeUnit(): DeleteUnit =
        DeleteUnit.of(
            try {
                getSharedPreferences(PREFS, MODE_PRIVATE).getString(HunminPrefs.SWIPE_LEFT_DELETE, null)
            } catch (e: Exception) {
                null
            },
        )

    /**
     * KP14: the long swipe-left delete, in the configured unit. Every path
     * goes through the same key machinery as a tap (dispatchTouchKey) or a
     * platform action — no surrounding-text read anywhere (I9).
     */
    /** #312: the stored long-press timeout, defaulting to the provisional 200 ms. */
    private fun readLongPressTimeout(): Long =
        try {
            getSharedPreferences(PREFS, MODE_PRIVATE)
                .getLong(HunminPrefs.LONG_PRESS_TIMEOUT, KeypadModel.LONG_PRESS_TIMEOUT_MS)
        } catch (e: Exception) {
            KeypadModel.LONG_PRESS_TIMEOUT_MS
        }

    private fun deleteBySwipeUnit() = deleteByUnit(readSwipeUnit(), "swipe_left")

    /** One delete in [unit]; the swipe-left setting and the backspace
     *  long-press ruling (WORD, KP14) share this machinery. */
    private fun deleteByUnit(unit: DeleteUnit, path: String) {
        val e = touchEngine
        val ic = currentInputConnection ?: return
        val preeditBefore = e?.preedit()
        val charsBefore = preeditBefore?.length ?: 0
        var delsSent = 0
        inUnitDelete = true
        try {
        when (unit) {
            DeleteUnit.KEY ->
                // The backspace key's own path: engine edits the composition,
                // or the app deletes one character.
                { dispatchTouchKey(KeyEvent.KEYCODE_DEL, 0); delsSent = 1 }
            DeleteUnit.SYLLABLE -> {
                // Remove one syllable of the composing display, jamo by jamo,
                // STOPPING when its target is gone: one DEL too many would
                // commit the buffered word and delete into it (measured on the
                // AVD: ㅎ곈디 -> ㅎ곈ㄷ -> ㅎ곈, and a third DEL eats 곈).
                // #400 ruling (2026-12-19, B): when the last unit is a bare
                // consonant jamo after a complete syllable (the measured `한ㄴ`
                // shape), the target also removes that preceding syllable, so
                // one action clears both. The jamo bound comes from NFD, not a
                // guess; chars_before - chars_after in the trace tells the
                // analysis whether one action crossed the syllable boundary.
                val display = e?.preedit() ?: ""
                if (display.isEmpty()) {
                    dispatchTouchKey(KeyEvent.KEYCODE_DEL, 0)
                    UiTraceRecorder.delete(unit.pref, path, 0, e?.preedit()?.length ?: 0, 1, 0)
                    delsSent = 1
                } else {
                    val target = DeleteUnit.syllableDeleteTarget(display)
                    val max = DeleteUnit.syllableDeleteDelBound(display)
                    val lastJamo = DeleteUnit.lastCharJamoCount(display)
                    var cur = display
                    var i = 0
                    while (i < max && cur.isNotEmpty() && cur != target) {
                        dispatchTouchKey(KeyEvent.KEYCODE_DEL, 0)
                        cur = e?.preedit() ?: ""
                        i++
                    }
                    delsSent = i
                    UiTraceRecorder.delete(unit.pref, path, charsBefore, cur.length, i, lastJamo)
                }
            }
            DeleteUnit.WORD ->
                if (e != null && e.preedit().isNotEmpty()) {
                    // The word is the layer's: drop it silently and clear the
                    // composing region (reset does both). Clear/render the chip
                    // and settle the pending FE25 round with the observed word
                    // BEFORE reset invalidates the engine list (#463 §2.4).
                    clearChipOnly()
                    val r = candidateLifecycle.settleDeleteUnit(preeditBefore)
                    if (r.handle != null)
                        suggestionWriter?.roundBoundary(r.handle, r.word, nowUs())
                    e.reset(ic)
                    UiTraceRecorder.delete(unit.pref, path, charsBefore, 0, 0, 0)
                    delsSent = 0
                } else {
                    // Nothing composing: the app's own word-delete, Ctrl+DEL.
                    dispatchTouchKey(KeyEvent.KEYCODE_DEL, metaCtrlOn)
                    UiTraceRecorder.delete(unit.pref, path, 0, 0, 1, 0)
                    delsSent = 1
                }
            DeleteUnit.ALL -> {
                clearChipOnly()
                val r = candidateLifecycle.settleDeleteUnit(preeditBefore)
                if (r.handle != null)
                    suggestionWriter?.roundBoundary(r.handle, r.word, nowUs())
                e?.reset(ic)
                UiTraceRecorder.delete(unit.pref, path, charsBefore, e?.preedit()?.length ?: 0, 0, 0)
                // Select-all + delete as KEY EVENTS through the same queue,
                // so the selection exists before the delete arrives. MEASURED:
                // performContextMenuAction(selectAll) did not select (only the
                // trailing space was deleted) — the action and the key event
                // did not order as assumed. Ctrl+A is the app's own select-all.
                // No length is read from the client anywhere (I9).
                dispatchTouchKey(KeyEvent.KEYCODE_A, metaCtrlOn)
                dispatchTouchKey(KeyEvent.KEYCODE_DEL, 0)
                delsSent = 0
            }
        }
        val afterPreedit = touchEngine?.preedit() ?: ""
        keypad?.onSoftDelete(
            unit.pref, path, charsBefore, afterPreedit.length, delsSent, afterPreedit,
        )
        } finally {
            inUnitDelete = false
        }
    }

    /**
     * A symbol-page tap: KP11's direct commit, engine uninvolved — but the
     * pending word is flushed FIRST (design §1, DESIGN-ANDROID-SYMBOLS §4),
     * so the symbol never lands ahead of the buffered composition, and the
     * judgement is taken at that boundary exactly as the space branch does.
     */
    private fun commitSymbolFromTouch(ch: String) {
        val target = currentInputConnection ?: return
        // KP11: validate against the page the key belongs to — Tier 1 or the
        // extended panel (#312) or the #333 numeric pad. A character in none
        // of them is a caller bug, not something to silently type. MEASURED:
        // validating against Tier 1 only rejected the extended panel's own
        // symbols (the picker round read ''), and the device E2E round found
        // the same shape for the numeric pad (it read '' until added here).
        val screen = listOfNotNull(symbolScreen, extendedScreen, mathScreen,
            emojiScreen, kaomojiScreen, numericScreen)
            .firstOrNull { ch in it.symbols } ?: return
        val preeditBefore = touchEngine?.preedit()
        clearChipOnly()
        settleCandidateBoundary(preeditBefore, nowUs(), clearUi = false)
        touchEngine?.commitWord(target)
        adoptJudgement(touchEngine)
        screen.commitSymbol(ch, target)
        UiTraceRecorder.symbol(screen.id, ch)
    }

    /**
     * KP12: the grid auto-shows only without a physical keyboard. The strip
     * stays in every case (B1). Re-applied on configuration changes: a keyboard
     * attached or a lid opened mid-session is one.
     */
    private fun updateKeypadVisibility() {
        val pad = keypad ?: return
        val config = resources.configuration
        val optIn = try {
            Settings.Secure.getInt(contentResolver, "show_ime_with_hard_keyboard", 0) != 0
        } catch (e: Exception) {
            false
        }
        val shown = KeypadVisibility.autoShown(config.keyboard, config.hardKeyboardHidden, optIn)
        Log.d(TAG, "keypad visibility: keyboard=${config.keyboard} hidden=${config.hardKeyboardHidden} optIn=$optIn shown=$shown")
        pad.visibility = if (shown) View.VISIBLE else View.GONE
    }

    override fun onConfigurationChanged(newConfig: Configuration) {
        super.onConfigurationChanged(newConfig)
        updateKeypadVisibility()
        /* A rotation changes the grid's row height (KP22): the landscape rows
         * are shorter so the grid does not eat the editor. KP12's visibility
         * is not the only thing a configuration change moves. */
        keypad?.rebuild()
    }

    override fun onCreateExtractTextView(): View? = null

    override fun onEvaluateInputViewShown(): Boolean = true

    override fun onEvaluateFullscreenMode(): Boolean = false

    /**
     * Every layout this build can actually open, as (id, Korean label) pairs.
     *
     * Mirrors fcitx5's `refreshLayoutList()` exactly, and the two filters matter
     * for the same reason in both: an unsupported engine kind would be a row in
     * the list that fails at keystroke time, which is worse than not suggesting
     * it. `hunmin_ctx_layout_supported` is the authority for that, not our own
     * knowledge of which engines exist.
     *
     * The Korean name is the label because every layout carries one in its JSON
     * (SPEC-SCHEMA.md) and `hunmin-doctor` warns when it is missing; the id is
     * the fallback so a layout with no name is still selectable rather than
     * blank.
     */
    fun availableLayouts(): List<LayoutEntry> {
        if (ctx == 0L) return emptyList()
        val out = mutableListOf<LayoutEntry>()
        val n = HunminNativeBridge.nativeLayoutCount(ctx)
        for (i in 0 until n) {
            if (!HunminNativeBridge.nativeLayoutSupported(ctx, i)) continue
            val id = HunminNativeBridge.nativeLayoutId(ctx, i)
            if (id.isEmpty()) continue
            val ko = HunminNativeBridge.nativeLayoutName(ctx, i, "ko")
            val mode = LayoutMode.of(HunminNativeBridge.nativeLayoutMode(ctx, i))
            out.add(LayoutEntry(id, ko.ifEmpty { id }, mode))
        }
        return out
    }

    /**
     * Switch layouts, keeping any composition out of the new engine.
     *
     * The in-flight composition is FLUSHED, not dropped: the user typed it and
     * it should reach the app. This is the same call the fcitx5 addon's
     * `ensureIc` makes when the layout changes mid-composition.
     */
    /**
     * Switch one half of the IME to [id].
     *
     * The other half is untouched: switching the 한글 layout while in English
     * mode must not silently change what English mode composes with. The engine
     * that is not being switched is left alone even when it is the live one.
     */
    fun setLayout(mode: LayoutMode, id: String) {
        settleCandidateModeSwitch(nowUs())
        val current = if (mode == LayoutMode.LATIN) latinEngine else engine
        if (current == null) {
            if (mode == LayoutMode.LATIN) latinLayoutId = id else layoutId = id
            return
        }
        /* Flush both live hardware layers before replacing them: the pair owns
         * key-path composition in either mode while latinEngine is addressed
         * directly by the Latin/voice paths (FE7). */
        currentInputConnection?.let { conn ->
            engine?.commitWord(conn)
            latinEngine?.commitWord(conn)
        }
        val opts = candidateDisplayOptions()
        val nextHangul = if (mode == LayoutMode.HANGUL) id else layoutId
        val nextLatin = if (mode == LayoutMode.LATIN) id else latinLayoutId
        val oldPair = engine
        val oldLatin = latinEngine
        val nextPair = if (ctx == 0L) null else buildEnginePair(
            ctx, nextHangul, nextLatin, commitBehavior, opts)
        val nextLatinEngine = if (mode == LayoutMode.LATIN) {
            if (ctx == 0L) null else buildLatinEngine(ctx, nextLatin, commitBehavior, opts)
        } else oldLatin
        if (nextPair == null || !nextPair.isUsable ||
            (mode == LayoutMode.LATIN && nextLatinEngine?.isUsable != true)) {
            Log.e(TAG, "hunmin: refusing to switch to unsupported layout '$id'")
            nextPair?.close()
            if (mode == LayoutMode.LATIN) nextLatinEngine?.close()
            return
        }
        fun seed(adapter: HunminAdapter) {
            adapter.registerSpecialHost(specialHost)
            SpecialBindings.apply(adapter, keyBindings)
            loadUserWords(adapter)
        }
        seed(nextPair)
        if (mode == LayoutMode.LATIN && nextLatinEngine != null && nextLatinEngine !== oldLatin)
            seed(nextLatinEngine)
        /* Close replaced adapters only after the new pair is usable. */
        oldPair?.close()
        if (mode == LayoutMode.LATIN && oldLatin != null && oldLatin !== nextLatinEngine)
            oldLatin.close()
        if (mode == LayoutMode.LATIN) {
            latinLayoutId = id
            latinEngine = nextLatinEngine
        } else {
            layoutId = id
        }
        engine = nextPair
        /* Preserve the current language/mode on the fresh pair (the pair is
         * built in Hangul; a session in English must stay Latin). */
        if (!isHangulMode && nextPair.isHangulLanguage()) {
            val synced = nextPair.toggleLanguage(null)
            Log.i(TAG, "hunmin: layout change synced pair language to Latin (toggled=$synced)")
        }
        restoreAutoswitch()
        persistLayout(mode, id)
        suggestionLayoutsPrepared = false
        prepareSuggestionLayouts()
        refreshStrip()
        picker?.setActiveLayout(currentLayout())
        currentInputConnection?.let { nextPair.updatePreedit(it) }
    }

    /** The active layout id, for the picker UI and for tier E assertions. */
    /**
     * Let the settings window read and write what only this service knows.
     *
     * The layout list comes from the engine's context, which lives here and
     * nowhere else; the strip style is stored here so the strip and the window
     * cannot read different values. One writer, one notification path.
     */
    private fun installSettingsBus() {
        ImeSettings.layoutsProvider = {
            if (ctx == 0L) null else LayoutRegistry.sorted(availableLayouts())
        }
        ImeSettings.layoutChoice = { mode ->
            when (mode) {
                LayoutMode.LATIN -> if (ctx != 0L) latinLayoutId else null
                LayoutMode.HANGUL -> if (ctx != 0L) layoutId else null
            }
        }
        ImeSettings.onLayoutChosen = { mode, id -> setLayout(mode, id) }
        ImeSettings.toolbarStyle = { readToolbarStyle() }
        ImeSettings.onToolbarStyleChosen = { style ->
            runCatching {
                getSharedPreferences(PREFS, MODE_PRIVATE).edit()
                    .putString(KEY_TOOLBAR_STYLE, style.key).apply()
            }.onFailure { Log.w(TAG, "hunmin: could not persist the input view style", it) }
            // Re-render the strip now: a style the user just picked should not
            // need a field change to appear.
            picker?.applyStyle(style)
        }
        /* KP14's setting: the window reads and writes the stored unit; the
         * gesture reads the same store, so there is one value, not two. */
        ImeSettings.edgeMargin = { readEdgeMargin() }
        ImeSettings.onEdgeMarginChosen = { margin ->
            runCatching {
                getSharedPreferences(PREFS, MODE_PRIVATE).edit()
                    .putInt(HunminPrefs.KEYPAD_EDGE_MARGIN, margin.percent).apply()
            }.onFailure { Log.w(TAG, "hunmin: could not persist the keypad edge margin", it) }
            // The grid is already drawn: re-lay it out so the new margin is
            // visible before the person closes the window behind them.
            keypad?.setEdgeMargin(margin)
        }
        ImeSettings.swipeLeftDelete = { readSwipeUnit() }
        ImeSettings.onSwipeLeftDeleteChosen = { unit ->
            runCatching {
                getSharedPreferences(PREFS, MODE_PRIVATE).edit()
                    .putString(HunminPrefs.SWIPE_LEFT_DELETE, unit.pref).apply()
            }.onFailure { Log.w(TAG, "hunmin: could not persist the swipe-left delete unit", it) }
        }
        /* #312's setting (maintainer 2026-11-26: "설정할 수 있게 하는 게 제일
         * 좋아"): the window reads/writes the stored timeout; the view reads
         * the same value — one value, not two. Applies immediately. */
        ImeSettings.longPressTimeoutMs = { readLongPressTimeout() }
        ImeSettings.onLongPressTimeoutChosen = { ms ->
            runCatching {
                getSharedPreferences(PREFS, MODE_PRIVATE).edit()
                    .putLong(HunminPrefs.LONG_PRESS_TIMEOUT, ms).apply()
            }.onFailure { Log.w(TAG, "hunmin: could not persist the long-press timeout", it) }
            keypad?.longPressTimeoutMs = ms
        }
        /* ReqMode13's surface B: the settings window reads the value and the key
         * from the engine, and writes through the same option the chord writes.
         * Every accessor answers null when no layer is live, which the window
         * renders as "not running" rather than as OFF. */
        ImeSettings.autoSwitchValue = { autoswitchValue() }
        ImeSettings.autoSwitchChord = {
            (engine ?: latinEngine)?.specialChord(SpecialFunction.AUTOSWITCH)
        }
        ImeSettings.specialChord = { fn -> (engine ?: latinEngine)?.specialChord(fn) }
        ImeSettings.applySpecialBindings = {
            listOfNotNull(engine, latinEngine, touchEngine).forEach {
                SpecialBindings.apply(it, keyBindings)
            }
        }
        ImeSettings.autoSwitchDataPresent = {
            (engine ?: latinEngine)?.autoswitchDataPresent() ?: false
        }
        ImeSettings.autoSwitchDataStatus = {
            (engine ?: latinEngine)?.autoswitchDataStatus() ?: 5
        }
        ImeSettings.onAutoSwitchChosen = { on -> applyAutoswitch(on) }
        /* #463 §5.4: FE25 opt-in toggle and reset rows (flag-gated UI). */
        ImeSettings.offerRecordEnabled = {
            HunminSuggestionBuildFlag.ENABLED && suggestionOptInPref()
        }
        ImeSettings.onOfferRecordEnabledChosen = { on -> setSuggestionOptIn(on) }
        ImeSettings.resetOfferRecord = { resetSuggestionRecord() }
        /* KP28: the keypad reads the store live, so opt-out/reset take effect on
         * the next press without rebuilding the grid or moving any keycap. */
        ImeSettings.touchCorrectionEnabled = { touchCorrection.isEnabled() }
        ImeSettings.onTouchCorrectionEnabledChosen = { on -> touchCorrection.setEnabled(on) }
        ImeSettings.resetTouchCorrection = { touchCorrection.reset() }
        ImeSettings.onConfigRowChosen = { id, iv, sv -> applyConfigRowLive(id, iv, sv) }
        ImeSettings.liveConfigValue = { id -> liveConfigValue(id) }
    }

    /** #498/FE26: live owner read-back when connected (stored vs effective). */
    private fun liveConfigValue(id: String): String? {
        if (ctx == 0L) return null
        return when (id) {
            ConfigIds.HANGUL_LAYOUT -> layoutId
            ConfigIds.LATIN_LAYOUT -> latinLayoutId
            ConfigIds.COMMIT_UNIT -> commitBehavior
            ConfigIds.AUTOSWITCH -> autoswitchValue()?.toString()
            ConfigIds.CANDIDATE_SHOWN_MAX -> (touchEngine ?: engine)?.readOption("candidate_shown_max")?.toString()
            ConfigIds.CANDIDATE_MAX -> (touchEngine ?: engine)?.readOption("candidate_max")?.toString()
            ConfigIds.CANDIDATE_SHOW_EXACT -> (touchEngine ?: engine)?.readOption("candidate_show_exact")?.toString()
            ConfigIds.CANDIDATE_MIN_MARGIN_MILLI ->
                (touchEngine ?: engine)?.readOption("candidate_min_margin_milli")?.toString()
            ConfigIds.CANDIDATE_GUARD_DIST0 -> (touchEngine ?: engine)?.readOption("candidate_guard_dist0")?.toString()
            ConfigIds.CANDIDATE_GUARD_SUPPRESS_VALID ->
                (touchEngine ?: engine)?.readOption("candidate_guard_suppress_valid")?.toString()
            ConfigIds.CANDIDATE_EDIT_RADIUS -> (touchEngine ?: engine)?.readOption("candidate_edit_radius")?.toString()
            ConfigIds.TOOLBAR_STYLE -> readToolbarStyle().key
            ConfigIds.KEYPAD_DELETE_UNIT -> readSwipeUnit().pref
            ConfigIds.KEYPAD_EDGE_MARGIN -> readEdgeMargin().percent.toString()
            ConfigIds.KEYPAD_LONG_PRESS_TIMEOUT -> readLongPressTimeout().toString()
            else -> null
        }
    }

    /** #498/FE26: rebuild live layers after commit/layout/reset changes. */
    private fun rebuildLiveEngines() {
        if (ctx == 0L) return
        currentInputConnection?.let { conn ->
            engine?.commitWord(conn)
            touchEngine?.commitWord(conn)
        }
        detachSuggestionLayer()
        engine?.close()
        latinEngine?.close()
        touchEngine?.close()
        val candOpts = candidateDisplayOptions()
        engine = HunminAdapter(ctx, layoutId, latinLayoutId, commitBehavior,
            candidateOptions = candOpts)
        latinEngine = HunminAdapter(ctx, latinLayoutId, null, commitBehavior,
            candidateOptions = candOpts)
        touchEngine = HunminAdapter(ctx, KeypadModel.SOFT_HANGUL_LAYOUT,
            KeypadModel.SOFT_LATIN_LAYOUT, commitBehavior,
            candidateSurface = true, candidateOptions = candOpts)
        attachTouchMixedHost()
        val layers = listOfNotNull(engine, latinEngine, touchEngine)
        for (next in layers) {
            next.registerSpecialHost(specialHost)
            SpecialBindings.apply(next, keyBindings)
            loadUserWords(next)
        }
        restoreAutoswitch()
        syncSuggestionRecordHook()
        refreshStrip()
        attachSuggestionLayer()
    }

    /** #498/FE26: live apply for a row whose persistence already succeeded. */
    private fun applyConfigRowLive(id: String, iv: Int, sv: String) {
        when {
            id == ConfigIds.AUTOSWITCH -> {
                applyAutoswitch(iv != 0)
            }
            id == ConfigIds.HANGUL_LAYOUT -> {
                if (sv.isNotEmpty()) setLayout(LayoutMode.HANGUL, sv)
            }
            id == ConfigIds.LATIN_LAYOUT -> {
                if (sv.isNotEmpty()) setLayout(LayoutMode.LATIN, sv)
            }
            id == ConfigIds.COMMIT_UNIT -> rebuildLiveEngines()
            id == ConfigIds.TOOLBAR_STYLE -> {
                picker?.applyStyle(ToolbarStyle.of(sv))
                refreshStrip()
            }
            id == ConfigIds.KEYPAD_EDGE_MARGIN -> {
                keypad?.setEdgeMargin(EdgeMargin.of(sv.toIntOrNull()))
            }
            id == ConfigIds.KEYPAD_DELETE_UNIT -> {
                /* gesture reads readSwipeUnit() from the store at use time */
            }
            id == ConfigIds.KEYPAD_LONG_PRESS_TIMEOUT -> {
                keypad?.longPressTimeoutMs = sv.toLongOrNull()
                    ?: KeypadModel.LONG_PRESS_TIMEOUT_MS
            }
            id == ConfigIds.SUGGESTION_RECORD_RESET -> resetSuggestionRecord()
            id == ConfigIds.SUGGESTION_RECORD_ENABLED -> syncSuggestionRecordHook()
            id == ConfigIds.SPECIAL_AUTOSWITCH_MOD || id == ConfigIds.SPECIAL_VOICE_MOD ||
                id == ConfigIds.LANGUAGE_KEYS || id == ConfigIds.HANJA_KEY ||
                id == ConfigIds.KEY_BINDING_VOICE || id == ConfigIds.KEY_BINDING_AUTO_TOGGLE -> {
                listOfNotNull(engine, latinEngine, touchEngine).forEach {
                    SpecialBindings.apply(it, keyBindings)
                }
            }
            id == ConfigIds.RESET_ALL -> {
                /* Reset-all also reset layout prefs: re-read and rebuild live. */
                val catalog = LayoutRegistry.sorted(availableLayouts())
                layoutId = LayoutRegistry.resolve(catalog, LayoutMode.HANGUL,
                    readStoredLayout(LayoutMode.HANGUL), DEFAULT_LAYOUT)
                latinLayoutId = LayoutRegistry.resolve(catalog, LayoutMode.LATIN,
                    readStoredLayout(LayoutMode.LATIN), DEFAULT_LATIN_LAYOUT)
                picker?.applyStyle(readToolbarStyle())
                keypad?.setEdgeMargin(readEdgeMargin())
                keypad?.longPressTimeoutMs = readLongPressTimeout()
                rebuildLiveEngines()
            }
            id.startsWith("candidate_") -> {
                val opts = CandidateDisplayOptions.fromStore(PrefsConfigStore(this))
                engine?.applyCandidateDisplayOptions(opts)
                latinEngine?.applyCandidateDisplayOptions(opts)
                touchEngine?.applyCandidateDisplayOptions(opts)
            }
        }
    }

    /** The strip style in force, defaulting to the compact one row. */
    fun toolbarStyle(): ToolbarStyle =
        ToolbarStyle.of(readToolbarStyleRaw())

    private fun readToolbarStyleRaw(): String? = try {
        getSharedPreferences(PREFS, MODE_PRIVATE).getString(KEY_TOOLBAR_STYLE, null)
    } catch (e: Exception) {
        null
    }

    private fun readToolbarStyle(): ToolbarStyle = ToolbarStyle.of(readToolbarStyleRaw())

    /** The layout the IME is composing with RIGHT NOW, whichever mode that is. */
    fun currentLayout(): String = if (isHangulMode) layoutId else latinLayoutId

    /** The 한글 layout, whether or not it is the one composing at this moment. */
    fun hangulLayoutId(): String = layoutId

    /** The 영문 layout. */
    fun latinLayoutId(): String = latinLayoutId

    /**
     * Remember the chosen layout across process death.
     *
     * Without this the IME silently returns to sin3-p2 every time the service is
     * recreated, which on Android is frequent -- it is killed whenever the
     * process is trimmed. `apply()` rather than `commit()` because the IME is
     * killed without warning and a synchronous disk write on the UI thread is
     * not worth the durability.
     */
    private fun persistLayout(mode: LayoutMode, id: String) {
        val key = if (mode == LayoutMode.LATIN) KEY_LAYOUT_LATIN else KEY_LAYOUT_HANGUL
        try {
            getSharedPreferences(PREFS, MODE_PRIVATE).edit()
                .putString(key, id).apply()
        } catch (e: Exception) {
            // A preference that cannot be written is a lost preference, not a
            // broken IME. Losing it means falling back to the default, which is
            // exactly what pickLayout() already handles.
            Log.w(TAG, "hunmin: could not persist the layout choice", e)
        }
    }

    /**
     * The stored layout for [mode], or null when there is nothing usable.
     *
     * The 한글 row falls back to the pre-two-mode `layout` key once, so an
     * upgrade keeps the layout the device already had instead of silently
     * reverting to the default. That old key is never written again.
     */
    private fun readStoredLayout(mode: LayoutMode): String? = try {
        val prefs = getSharedPreferences(PREFS, MODE_PRIVATE)
        if (mode == LayoutMode.LATIN) {
            prefs.getString(KEY_LAYOUT_LATIN, null)
        } else {
            prefs.getString(KEY_LAYOUT_HANGUL, null)
                ?: prefs.getString(KEY_LAYOUT, null)
        }
    } catch (e: Exception) {
        null
    }

    

    /**
     * The preference document note that used to sit here: a stored layout this
     * build cannot run must degrade rather than brick the IME, because "I
     * downgraded and now I can't type" is the worst failure this code can
     * produce. That is LayoutRegistry.resolve()'s fallback chain now, and it has
     * tier E1 tests where this loop had none.
     */
}
