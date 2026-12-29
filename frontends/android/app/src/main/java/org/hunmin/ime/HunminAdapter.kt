/*
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * HunminAdapter — the Android adapter, and nothing else.
 *
 * Same shape as frontends/fcitx5/src/hunminadapter.cpp: map platform key events to the
 * engine's US-QWERTY base character plus the shift bit, feed
 * hunmin_ic_process_key, present the preedit and the commit. No composition
 * logic, no per-layout knowledge, no jamo handling — PLAN.md rule #4. The JNI
 * layer (hunmin-jni.c) is thinner still: handle conversion and UTF-8
 * marshalling only.
 *
 * What is deliberately absent, and why each is not an oversight:
 *
 *  - No keyboard view. P5 is a hardware-keyboard IME; a soft keyboard is
 *    later work (docs/DESIGN-FRONTEND.md Part B). See HunminInputMethodService for
 *    why that is a real design constraint rather than a simplification.
 *  - No F9 / Hanja window. F9 has no AOSP keycode at all — on Android the
 *    function row is a modifier combination — so the trigger has to be chosen
 *    per-device or deferred to P3's own decision. tools/keymap-fixture.py
 *    declares F9 in ANDROID_UNREACHABLE for exactly this reason.
 *  - No surrounding text on the forward path. Invariant I9: many Android
 *    clients implement getTextBeforeCursor badly or not at all. FE22's reverse
 *    Hanja selection is the one capability-scoped exception: it reads
 *    getSelectedText() only when the Hanja key is pressed with no composition
 *    and replaces the selection only when the client supplied one.
 *
 * This class holds the hunmin_ic, one per InputConnection, and nothing else
 * does. Two visible editors must not share a composition buffer.
 */
package org.hunmin.ime

import android.os.Handler
import android.os.Looper
import android.view.inputmethod.InputConnection
import android.view.inputmethod.EditorInfo
import java.util.concurrent.TimeUnit

/* HUNMIN_LANGUAGE_* is declared once, in HunminInputMethodService.kt: the
 * judgement, the adapter read-back and the service's adoption of it are one
 * vocabulary, and a second copy in this file was a second home for it. */


/**
 * One editing session's engine state.
 *
 * Not a singleton and not a service-wide field: [HunminInputMethodService]
 * creates one per `onStartInput`, which is what makes two visible editors
 * independent. The fcitx5 addon attaches the same thing to a per-InputContext
 * property for the same reason (DESIGN-FRONTEND.md Part B §2).
 *
 * @param native the engine surface, injectable so tier E1 can drive the voice
 *   path with no device; production is [JniOps].
 */
private object FrontendConfigCandidate {
    fun clampShown(v: Int): Int = minOf(8, maxOf(1, v))
}

/** #498/FE26: canonical candidate display option set applied to an Android layer. */
data class CandidateDisplayOptions(
    val shownMax: Int = 2,
    val hasListMax: Boolean = false,
    val listMax: Int = 0,
    val showExact: Int = 0,
    val minMarginMilli: Int = 0,
    val guardDist0: Int = 1,
    val guardSuppressValid: Int = 0,
    val editRadius: Int = 1,
) {
    val effectiveListMax: Int
        get() = FrontendConfig.candidateListMaxEffective(hasListMax, listMax, shownMax)

    companion object {
        val DEFAULT = CandidateDisplayOptions()
        fun fromStore(store: ConfigStore): CandidateDisplayOptions {
            val shown = AndroidConfigStore.read(store, ConfigIds.CANDIDATE_SHOWN_MAX,
                FrontendConfig.TYPE_INT).intValue
            val list = AndroidConfigStore.read(store, ConfigIds.CANDIDATE_MAX,
                FrontendConfig.TYPE_INT).intValue
            return CandidateDisplayOptions(
                shownMax = shown,
                hasListMax = list > 0,
                listMax = list,
                showExact = AndroidConfigStore.read(store, ConfigIds.CANDIDATE_SHOW_EXACT,
                    FrontendConfig.TYPE_INT).intValue,
                minMarginMilli = AndroidConfigStore.read(store, ConfigIds.CANDIDATE_MIN_MARGIN_MILLI,
                    FrontendConfig.TYPE_INT).intValue,
                guardDist0 = AndroidConfigStore.read(store, ConfigIds.CANDIDATE_GUARD_DIST0,
                    FrontendConfig.TYPE_INT).intValue,
                guardSuppressValid = AndroidConfigStore.read(store, ConfigIds.CANDIDATE_GUARD_SUPPRESS_VALID,
                    FrontendConfig.TYPE_INT).intValue,
                editRadius = AndroidConfigStore.read(store, ConfigIds.CANDIDATE_EDIT_RADIUS,
                    FrontendConfig.TYPE_INT).intValue,
            )
        }
    }
}

class HunminAdapter(
    private val ctx: Long,
    layoutId: String,
    /** The latin slot (FE7). When present the layer owns BOTH slots and the
     *  language action is `toggleLanguage()`; when absent the adapter is a
     *  one-language frontend and the caller performs the switch. */
    private val latinLayoutId: String? = null,
    /** The commit unit (issue #128): "word" buffers until the word boundary,
     *  "syllable" delivers each syllable as the engine finalises it. Both
     *  produce the same text; the choice is the user's (setting `commit_behavior`). */
    private val commitBehavior: String = "word",
    /** FE24: the soft on-screen pair sets `candidate_surface=1` at creation (#463
     *  §3.1); the hardware pair keeps its physical surface and is untouched. */
    private val candidateSurface: Boolean = false,
    private var candidateOptions: CandidateDisplayOptions = CandidateDisplayOptions.DEFAULT,
    private val native: NativeOps = JniOps,
) : AutoCloseable {

    /** The native surface, narrowed to what this class calls. */
    interface NativeOps {
        /* The shared buffered/syllable layer (issue #128): one object answers
         * consumption, commit and preedit for every frontend, so this adapter
         * keeps no buffer of its own. */
        fun layerNew(ctx: Long, hangul: String, latin: String?, behavior: String): Long
        fun layerClassify(layer: Long, base: Int, shift: Int, mods: Int, id: Int, candidatesOpen: Boolean, languageKey: Boolean): Int
        fun layerFree(layer: Long)
        fun layerKey(layer: Long, base: Int, shift: Int): Boolean
        fun layerDelivered(layer: Long): String
        fun layerDisplay(layer: Long): String
        fun layerCommitWord(layer: Long): String
        fun layerExternalText(layer: Long, text: String): String
        fun layerReset(layer: Long)
        fun layerLoadUserWords(layer: Long, path: String): Int
        fun layerSetOption(layer: Long, name: String, value: Int): Boolean
        /** ReqMode13's read half: the engine's answer, null for an unknown name. */
        fun layerGetOption(layer: Long, name: String): IntArray?
        /** B3's data gate (issue #169): whether this install carries the list. */
        fun ctxAutoswitchDataPresent(ctx: Long): Boolean
        /** Combined autoswitch data status (#482): HUNMIN_AUTOSWITCH_DATA_* value. */
        fun ctxAutoswitchDataStatus(ctx: Long): Int
        /* FE24 shared candidate model pass-throughs (#463 §3.1). */
        fun ctxCandidatePrepare(ctx: Long, surface: String, layout: String): Boolean
        fun candidatePrepare(layer: Long): Int
        fun candidateRefresh(layer: Long): Int
        fun candidateCount(layer: Long): Int
        fun candidateText(layer: Long, i: Int): String
        fun candidateKind(layer: Long, i: Int): String
        fun candidateCause(layer: Long, i: Int): String
        fun candidateFirstError(layer: Long, i: Int): Int
        fun candidateGuard(layer: Long, i: Int): Int
        fun candidateListGuard(layer: Long): Int
        fun candidateLanguage(layer: Long, i: Int): String
        fun candidateSourceKind(layer: Long, i: Int): String
        fun candidateOpposite(layer: Long, i: Int): Int
        fun candidateShownCount(layer: Long): Int
        fun candidateShownIndex(layer: Long, rank: Int): Int
        fun candidateConfidence(layer: Long, i: Int): Double
        fun candidateFeature(layer: Long, i: Int, name: String): Double
        fun candidateScore(layer: Long, i: Int): Double
        fun candidateMargin(layer: Long): Double
        fun candidateModelVersion(layer: Long): String
        fun candidateTypedKeyCount(layer: Long): Int
        fun candidateTypedWord(layer: Long): String
        fun candidateChoose(layer: Long, i: Int): Int
        fun candidateChooseAt(layer: Long, i: Int, expectedGeneration: Long): Int
        fun candidateListGeneration(layer: Long): Long
        fun candidateMixedPending(layer: Long): Int
        fun candidateMixedRequestNew(layer: Long): Long
        fun candidateMixedRequestCompute(req: Long, maxSplits: Int): Int
        fun candidateMixedRequestRelease(req: Long)
        fun candidateMixedRequestCancel(req: Long) {}
        fun candidateMixedDiscard(layer: Long) {}
        fun candidateMixedPreparePublish(layer: Long, req: Long): Long
        fun candidateMixedCommitPublish(layer: Long, staged: Long): Long
        fun candidateMixedStageDiscard(staged: Long)
        fun candidateMixedStageListGeneration(staged: Long): Long = 0L
        fun candidateMixedStageCount(staged: Long): Int = 0
        fun candidateMixedStageShownCount(staged: Long): Int = 0
        fun candidateMixedStageShownIndex(staged: Long, rank: Int): Int = -1
        fun candidateMixedStageText(staged: Long, i: Int): String = ""
        fun candidateMixedStageKind(staged: Long, i: Int): String = ""
        fun candidateMixedStageCause(staged: Long, i: Int): String = ""
        fun candidateMixedStageFirstError(staged: Long, i: Int): Int = -1
        fun candidateMixedStageGuard(staged: Long, i: Int): Int = 0
        fun candidateMixedStageListGuard(staged: Long): Int = 0
        fun candidateMixedStageLanguage(staged: Long, i: Int): String = ""
        fun candidateMixedStageSourceKind(staged: Long, i: Int): String = ""
        fun candidateMixedStageOpposite(staged: Long, i: Int): Int = -1
        fun candidateMixedStageFrequency(staged: Long, i: Int): Double = Double.NaN
        fun candidateMixedStageContext(staged: Long, i: Int): Double = Double.NaN
        fun candidateMixedStageEditCost(staged: Long, i: Int): Double = Double.NaN
        fun candidateMixedStageScore(staged: Long, i: Int): Double = Double.NaN
        fun candidateMixedStageConfidence(staged: Long, i: Int): Double = Double.NaN
        fun candidateContextClear(layer: Long)
        fun candidateSuspend(layer: Long, suspended: Boolean)
        /** The layer's language action (FE7); true when it switched. */
        fun layerToggleLanguage(layer: Long): Boolean
        /** HUNMIN_LANGUAGE_* as the layer reports it. */
        fun layerLanguage(layer: Long): Int
        /** ReqMode8's judgement: the mode to adopt now, or -1 (ruled 2026-11-01, #164). */
        fun layerTakeJudgement(layer: Long): Int
        /* The special-function host and resolver (hunmin.h): the engine owns
         * which chord means which function, this adapter only carries it. */
        fun layerSpecialHost(layer: Long, host: HunminSpecialHost?)
        fun layerSpecial(layer: Long, base: Int, shift: Int, mods: Int): Int
        fun layerSpecialPeek(layer: Long, base: Int, shift: Int, mods: Int): Int
        fun layerSpecialBind(layer: Long, fn: Int, mods: Int): Boolean
        fun layerSpecialChord(layer: Long, fn: Int): Int
        // Hanja candidates (P3)
        fun suggestCount(ctx: Long, hangul: String): Int
        fun suggestReverse(ctx: Long, hanja: String): Int
        fun suggestText(ctx: Long, i: Int): String
        fun suggestDetail(ctx: Long, i: Int): String
        fun suggestKind(ctx: Long, i: Int): String
        // FE21's prefix round (issue #303)
        fun suggestPrefix(ctx: Long, hangul: String): Int
        fun suggestStep(ctx: Long, delta: Int): Int
        fun suggestConsumed(ctx: Long, i: Int): Int
        fun suggestCancel(ctx: Long): Int
        // FE21's conversion session (issue #303)
        fun conversionNew(ctx: Long): Long
        fun conversionFree(conv: Long)
        fun conversionBegin(conv: Long, buffer: String): Int
        fun conversionSelect(conv: Long, text: String, consumed: Int): Int
        fun conversionFinish(conv: Long): String
        fun conversionCancel(conv: Long)
        fun conversionActive(conv: Long): Boolean
        fun conversionDisplay(conv: Long): String
        fun conversionRound(conv: Long): String
    }

    /** Owner-thread FE25/UI host for a deferred mixed publish (#339). Called
     *  in order: [precommitMixed] before engine publish (false aborts
     *  fail-closed), then [mixedPublished] after commit, or
     *  [mixedPublishFailed] on a failed/aborted publish. */
    interface MixedPublishHost {
        fun precommitMixed(staged: CandidateSnapshot): Boolean
        fun mixedPublished(epoch: Long) {}
        fun mixedPublishFailed(afterPrecommit: Boolean) {}
    }

    private val mixedExecutor = java.util.concurrent.Executors.newSingleThreadExecutor { r ->
        Thread(r, "hunmin-mixed").apply { isDaemon = true }
    }
    private val mixedLock = Any()
    @Volatile private var mixedClosed: Boolean = false
    private var closed: Boolean = false
    /** True after [close]; tier E1 uses this to prove a replaced layer was
     *  closed exactly once. */
    internal val isClosed: Boolean get() = closed
    private var mixedJobSeq: Long = 0L
    private var mixedLatestReq: Long = 0L
    private var mixedCurrentJob: Long = 0L
    private val mixedCancelled = HashSet<Long>()
    private var mixedReadyReq: Long = 0L
    private var mixedReadyJob: Long = 0L
    /** Optional production host (service FE25 precommit + present).
     *  Set by [HunminInputMethodService] for the touch engine. */
    @Volatile var mixedHost: MixedPublishHost? = null
    /** Owner callback fired from the worker thread when a result is ready;
     *  assigned in [init] to post through the main-looper Handler. */
    @Volatile var mixedNotify: (() -> Unit)? = null

    init {
        mixedNotify = { scheduleMixedOwnerDrain() }
    }

    private fun scheduleMixedOwnerDrain() {
        try {
            val handler = Handler(Looper.getMainLooper())
            handler.post { drainMixedOnOwner() }
        } catch (_: Throwable) {
            /* Unit-test JVM stub / no looper: the owner drains explicitly. */
        }
    }

    /** Host cancel hook (#339): mark the job cancelled so the worker stops
     *  before queued compute and never posts a stale owner completion. */
    private fun cancelMixedJob(job: Long) {
        if (job == 0L) return
        synchronized(mixedLock) { mixedCancelled.add(job) }
    }

    /** Host post_owner hook (#339): worker transfers the scheduler request ref
     *  to the owner ready slot; the counted owner drain calls complete/release.
     *  Returns false when closed/superseded/cancelled (worker releases ref). */
    private fun postMixedOwner(job: Long, req: Long): Boolean {
        val oldReady: Long
        synchronized(mixedLock) {
            if (mixedClosed || mixedJobSeq != job || mixedLatestReq != req ||
                mixedCancelled.remove(job)) return false
            oldReady = if (mixedReadyReq == req) 0L else mixedReadyReq
            mixedReadyReq = req
            mixedReadyJob = job
            if (mixedLatestReq == req) mixedLatestReq = 0L
            if (mixedCurrentJob == job) mixedCurrentJob = 0L
        }
        if (oldReady != 0L) native.candidateMixedRequestRelease(oldReady)
        return true
    }

    /** Production owner-thread drain (also the tier-E1 deterministic seam). */
    fun drainMixedOnOwner(): Boolean = applyMixedReadyOnOwner()
    internal fun isMixedReady(): Boolean = synchronized(mixedLock) {
        mixedReadyReq != 0L
    }

    private object JniOps : NativeOps {
        override fun layerNew(ctx: Long, hangul: String, latin: String?, behavior: String) =
            HunminNativeBridge.nativeLayerNew(ctx, hangul, latin, behavior)
        override fun layerFree(layer: Long) = HunminNativeBridge.nativeLayerFree(layer)
        override fun layerClassify(
            layer: Long, base: Int, shift: Int, mods: Int, id: Int,
            candidatesOpen: Boolean, languageKey: Boolean,
        ) = HunminNativeBridge.nativeLayerClassify(layer, base, shift, mods, id, candidatesOpen, languageKey)
        override fun layerKey(layer: Long, base: Int, shift: Int) =
            HunminNativeBridge.nativeLayerKey(layer, base, shift)
        override fun layerDelivered(layer: Long) = HunminNativeBridge.nativeLayerDelivered(layer)
        override fun layerDisplay(layer: Long) = HunminNativeBridge.nativeLayerDisplay(layer)
        override fun layerCommitWord(layer: Long) = HunminNativeBridge.nativeLayerCommitWord(layer)
        override fun layerExternalText(layer: Long, text: String) =
            HunminNativeBridge.nativeLayerExternalText(layer, text)
        override fun layerReset(layer: Long) = HunminNativeBridge.nativeLayerReset(layer)
        override fun layerLoadUserWords(layer: Long, path: String) =
            HunminNativeBridge.nativeLayerLoadUserWords(layer, path)
        override fun layerSetOption(layer: Long, name: String, value: Int) =
            HunminNativeBridge.nativeLayerSetOption(layer, name, value)
        override fun layerGetOption(layer: Long, name: String): IntArray? =
            HunminNativeBridge.nativeLayerGetOption(layer, name)
        override fun ctxAutoswitchDataPresent(ctx: Long) =
            HunminNativeBridge.nativeCtxAutoswitchDataPresent(ctx)
        override fun ctxAutoswitchDataStatus(ctx: Long) =
            HunminNativeBridge.nativeCtxAutoswitchDataStatus(ctx)
        override fun ctxCandidatePrepare(ctx: Long, surface: String, layout: String) =
            HunminNativeBridge.nativeCtxCandidatePrepare(ctx, surface, layout)
        override fun candidatePrepare(layer: Long) = HunminNativeBridge.nativeCandidatePrepare(layer)
        override fun candidateRefresh(layer: Long) = HunminNativeBridge.nativeCandidateRefresh(layer)
        override fun candidateCount(layer: Long) = HunminNativeBridge.nativeCandidateCount(layer)
        override fun candidateText(layer: Long, i: Int) = HunminNativeBridge.nativeCandidateText(layer, i)
        override fun candidateKind(layer: Long, i: Int) = HunminNativeBridge.nativeCandidateKind(layer, i)
        override fun candidateCause(layer: Long, i: Int) = HunminNativeBridge.nativeCandidateCause(layer, i)
        override fun candidateFirstError(layer: Long, i: Int) = HunminNativeBridge.nativeCandidateFirstError(layer, i)
        override fun candidateGuard(layer: Long, i: Int) = HunminNativeBridge.nativeCandidateGuard(layer, i)
        override fun candidateListGuard(layer: Long) = HunminNativeBridge.nativeCandidateListGuard(layer)
        override fun candidateLanguage(layer: Long, i: Int) = HunminNativeBridge.nativeCandidateLanguage(layer, i)
        override fun candidateSourceKind(layer: Long, i: Int) = HunminNativeBridge.nativeCandidateSourceKind(layer, i)
        override fun candidateOpposite(layer: Long, i: Int) = HunminNativeBridge.nativeCandidateOpposite(layer, i)
        override fun candidateShownCount(layer: Long) = HunminNativeBridge.nativeCandidateShownCount(layer)
        override fun candidateShownIndex(layer: Long, rank: Int) = HunminNativeBridge.nativeCandidateShownIndex(layer, rank)
        override fun candidateConfidence(layer: Long, i: Int) = HunminNativeBridge.nativeCandidateConfidence(layer, i)
        override fun candidateFeature(layer: Long, i: Int, name: String) = HunminNativeBridge.nativeCandidateFeature(layer, i, name)
        override fun candidateScore(layer: Long, i: Int) = HunminNativeBridge.nativeCandidateScore(layer, i)
        override fun candidateMargin(layer: Long) = HunminNativeBridge.nativeCandidateMargin(layer)
        override fun candidateModelVersion(layer: Long) = HunminNativeBridge.nativeCandidateModelVersion(layer)
        override fun candidateTypedKeyCount(layer: Long) = HunminNativeBridge.nativeCandidateTypedKeyCount(layer)
        override fun candidateTypedWord(layer: Long) = HunminNativeBridge.nativeCandidateTypedWord(layer)
        override fun candidateChoose(layer: Long, i: Int) = HunminNativeBridge.nativeCandidateChoose(layer, i)
        override fun candidateChooseAt(layer: Long, i: Int, expectedGeneration: Long) =
            HunminNativeBridge.nativeCandidateChooseAt(layer, i, expectedGeneration)
        override fun candidateListGeneration(layer: Long) =
            HunminNativeBridge.nativeCandidateListGeneration(layer)
        override fun candidateMixedPending(layer: Long) =
            HunminNativeBridge.nativeCandidateMixedPending(layer)
        override fun candidateMixedRequestNew(layer: Long) =
            HunminNativeBridge.nativeCandidateMixedRequestNew(layer)
        override fun candidateMixedRequestCompute(req: Long, maxSplits: Int) =
            HunminNativeBridge.nativeCandidateMixedRequestCompute(req, maxSplits)
        override fun candidateMixedRequestRelease(req: Long) =
            HunminNativeBridge.nativeCandidateMixedRequestRelease(req)
        override fun candidateMixedRequestCancel(req: Long) =
            HunminNativeBridge.nativeCandidateMixedRequestCancel(req)
        override fun candidateMixedDiscard(layer: Long) =
            HunminNativeBridge.nativeCandidateMixedDiscard(layer)
        override fun candidateMixedPreparePublish(layer: Long, req: Long) =
            HunminNativeBridge.nativeCandidateMixedPreparePublish(layer, req)
        override fun candidateMixedCommitPublish(layer: Long, staged: Long) =
            HunminNativeBridge.nativeCandidateMixedCommitPublish(layer, staged)
        override fun candidateMixedStageDiscard(staged: Long) =
            HunminNativeBridge.nativeCandidateMixedStageDiscard(staged)
        override fun candidateMixedStageListGeneration(staged: Long) =
            HunminNativeBridge.nativeCandidateMixedStageListGeneration(staged)
        override fun candidateMixedStageCount(staged: Long) =
            HunminNativeBridge.nativeCandidateMixedStageCount(staged)
        override fun candidateMixedStageShownCount(staged: Long) =
            HunminNativeBridge.nativeCandidateMixedStageShownCount(staged)
        override fun candidateMixedStageShownIndex(staged: Long, rank: Int) =
            HunminNativeBridge.nativeCandidateMixedStageShownIndex(staged, rank)
        override fun candidateMixedStageText(staged: Long, i: Int) =
            HunminNativeBridge.nativeCandidateMixedStageText(staged, i)
        override fun candidateMixedStageKind(staged: Long, i: Int) =
            HunminNativeBridge.nativeCandidateMixedStageKind(staged, i)
        override fun candidateMixedStageCause(staged: Long, i: Int) =
            HunminNativeBridge.nativeCandidateMixedStageCause(staged, i)
        override fun candidateMixedStageFirstError(staged: Long, i: Int) =
            HunminNativeBridge.nativeCandidateMixedStageFirstError(staged, i)
        override fun candidateMixedStageGuard(staged: Long, i: Int) =
            HunminNativeBridge.nativeCandidateMixedStageGuard(staged, i)
        override fun candidateMixedStageListGuard(staged: Long) =
            HunminNativeBridge.nativeCandidateMixedStageListGuard(staged)
        override fun candidateMixedStageLanguage(staged: Long, i: Int) =
            HunminNativeBridge.nativeCandidateMixedStageLanguage(staged, i)
        override fun candidateMixedStageSourceKind(staged: Long, i: Int) =
            HunminNativeBridge.nativeCandidateMixedStageSourceKind(staged, i)
        override fun candidateMixedStageOpposite(staged: Long, i: Int) =
            HunminNativeBridge.nativeCandidateMixedStageOpposite(staged, i)
        override fun candidateMixedStageFrequency(staged: Long, i: Int) =
            HunminNativeBridge.nativeCandidateMixedStageFrequency(staged, i)
        override fun candidateMixedStageContext(staged: Long, i: Int) =
            HunminNativeBridge.nativeCandidateMixedStageContext(staged, i)
        override fun candidateMixedStageEditCost(staged: Long, i: Int) =
            HunminNativeBridge.nativeCandidateMixedStageEditCost(staged, i)
        override fun candidateMixedStageScore(staged: Long, i: Int) =
            HunminNativeBridge.nativeCandidateMixedStageScore(staged, i)
        override fun candidateMixedStageConfidence(staged: Long, i: Int) =
            HunminNativeBridge.nativeCandidateMixedStageConfidence(staged, i)
        override fun candidateContextClear(layer: Long) = HunminNativeBridge.nativeCandidateContextClear(layer)
        override fun candidateSuspend(layer: Long, suspended: Boolean) = HunminNativeBridge.nativeCandidateSuspend(layer, suspended)
        override fun layerToggleLanguage(layer: Long) =
            HunminNativeBridge.nativeLayerToggleLanguage(layer) != 0
        override fun layerLanguage(layer: Long) = HunminNativeBridge.nativeLayerLanguage(layer)
        override fun layerTakeJudgement(layer: Long) =
            HunminNativeBridge.nativeLayerTakeJudgement(layer)
        override fun layerSpecialHost(layer: Long, host: HunminSpecialHost?) =
            HunminNativeBridge.nativeLayerSpecialHost(layer, host)
        override fun layerSpecial(layer: Long, base: Int, shift: Int, mods: Int) =
            HunminNativeBridge.nativeLayerSpecial(layer, base, shift, mods)
        override fun layerSpecialPeek(layer: Long, base: Int, shift: Int, mods: Int) =
            HunminNativeBridge.nativeLayerSpecialPeek(layer, base, shift, mods)
        override fun layerSpecialBind(layer: Long, fn: Int, mods: Int) =
            HunminNativeBridge.nativeLayerSpecialBind(layer, fn, mods)
        override fun layerSpecialChord(layer: Long, fn: Int) =
            HunminNativeBridge.nativeLayerSpecialChord(layer, fn)
        // Hanja candidates (P3)
        override fun suggestCount(ctx: Long, hangul: String) = HunminNativeBridge.nativeSuggestCount(ctx, hangul)
        override fun suggestReverse(ctx: Long, hanja: String) = HunminNativeBridge.nativeSuggestReverse(ctx, hanja)
        override fun suggestText(ctx: Long, i: Int) = HunminNativeBridge.nativeSuggestText(ctx, i)
        override fun suggestDetail(ctx: Long, i: Int) = HunminNativeBridge.nativeSuggestDetail(ctx, i)
        override fun suggestKind(ctx: Long, i: Int) = HunminNativeBridge.nativeSuggestKind(ctx, i)
        override fun suggestPrefix(ctx: Long, hangul: String) = HunminNativeBridge.nativeSuggestPrefix(ctx, hangul)
        override fun suggestStep(ctx: Long, delta: Int) = HunminNativeBridge.nativeSuggestStep(ctx, delta)
        override fun suggestConsumed(ctx: Long, i: Int) = HunminNativeBridge.nativeSuggestConsumed(ctx, i)
        override fun suggestCancel(ctx: Long) = HunminNativeBridge.nativeSuggestCancel(ctx)
        override fun conversionNew(ctx: Long) = HunminNativeBridge.nativeConversionNew(ctx)
        override fun conversionFree(conv: Long) = HunminNativeBridge.nativeConversionFree(conv)
        override fun conversionBegin(conv: Long, buffer: String) = HunminNativeBridge.nativeConversionBegin(conv, buffer)
        override fun conversionSelect(conv: Long, text: String, consumed: Int) = HunminNativeBridge.nativeConversionSelect(conv, text, consumed)
        override fun conversionFinish(conv: Long) = HunminNativeBridge.nativeConversionFinish(conv)
        override fun conversionCancel(conv: Long) = HunminNativeBridge.nativeConversionCancel(conv)
        override fun conversionActive(conv: Long) = HunminNativeBridge.nativeConversionActive(conv)
        override fun conversionDisplay(conv: Long) = HunminNativeBridge.nativeConversionDisplay(conv)
        override fun conversionRound(conv: Long) = HunminNativeBridge.nativeConversionRound(conv)
    }

    /** 0 when the layout id is unknown or unsupported — the engine declines. */
    /* TWO slots, so the language action is the layer's (FE7): the layer holds
     * both ids and switches between them, which is what lets the three
     * frontends share one definition of a mode change. Until 2026-10-25 this
     * passed `null` for the latin slot and the service did the switch. */
    private var layer: Long = native.layerNew(ctx, layoutId, latinLayoutId, commitBehavior)
        .also {
            if (it != 0L) {
                /* #308: every Android layer (touch and hardware) keeps all
                 * displayed-rank selection bindings unbound; selection stays
                 * tap/gesture only and hardware keys never select candidates. */
                clearCandidateSelectionBindings(it)
                applyCandidateOptions(it)
            }
        }

    private fun clearCandidateSelectionBindings(l: Long) {
        for (rank in 0..7) {
            native.layerSetOption(l, "candidate_select_key_$rank", 0)
            native.layerSetOption(l, "candidate_select_shift_$rank", 0)
        }
        native.layerSetOption(l, "candidate_select_key", 0)
        native.layerSetOption(l, "candidate_select_shift", 0)
    }

    /** #498/FE26: stored/effective candidate display options (#482 §4.4/§5.2 for
     *  the touch surface: surface=1; hardware keeps its physical surface). The
     *  absent candidate_max row uses the shared min(16,max(5,shown)) fallback.
     *  Selection stays tap-only on Android (#482; rank bindings zeroed above). */
    private fun applyCandidateOptions(l: Long) {
        val o = candidateOptions
        native.layerSetOption(l, "candidate_surface", if (candidateSurface) 1 else 0)
        native.layerSetOption(l, "candidate_shown_max",
            FrontendConfigCandidate.clampShown(o.shownMax))
        native.layerSetOption(l, "candidate_show_exact", if (o.showExact != 0) 1 else 0)
        native.layerSetOption(l, "candidate_max", o.effectiveListMax)
        native.layerSetOption(l, "candidate_min_margin_milli", maxOf(0, o.minMarginMilli))
        native.layerSetOption(l, "candidate_guard_dist0", if (o.guardDist0 != 0) 1 else 0)
        native.layerSetOption(l, "candidate_guard_suppress_valid",
            if (o.guardSuppressValid != 0) 1 else 0)
        native.layerSetOption(l, "candidate_edit_radius", if (o.editRadius != 0) 1 else 0)
    }

    /** #498/FE26: live-apply stored candidate display options to this layer. */
    fun applyCandidateDisplayOptions(options: CandidateDisplayOptions) {
        candidateOptions = options
        if (layer != 0L) applyCandidateOptions(layer)
    }

    /** The layer holds both slots, so it can perform the language action. */
    val ownsLanguageAction: Boolean get() = layer != 0L && latinLayoutId != null

    /** The native layer handle for the FE25 provider attach/detach seam. */
    fun layerHandle(): Long = layer

    /** Active layout id for the current language (Hangul or Latin slot). */
    fun activeLayoutId(): String =
        if (isHangulLanguage()) layout else (latinLayoutId ?: layout)

    /**
     * The language action (FE7): boundary, switch and other-slot attach, done
     * by the layer. False means this adapter is one-language.
     *
     * [ic_] is where the boundary's word goes. The layer puts what the switch
     * finished into its delivered slot and the other two frontends insert it
     * (tsf.cpp ToggleModeCore, hunminadapter.cpp applyJudgement); passing null
     * here is only correct for a caller that has already committed the word
     * itself, because the layer has cleared it either way.
     */
    fun toggleLanguage(ic_: InputConnection? = null): Boolean {
        if (layer == 0L || latinLayoutId == null) return false
        val switched = native.layerToggleLanguage(layer)
        /* Dropping this was a real data-loss defect, not a theoretical one: the
         * layer's boundary runs on every switch, so the word being composed at
         * the moment of 한/영 went into the delivered slot and the next key
         * overwrote it. Tier E1's `mode toggle is a boundary that flushes the
         * word` is what it looks like when the delivery is missing. */
        if (ic_ != null) {
            val word = native.layerDelivered(layer)
            if (word.isNotEmpty()) ic_.commitText(word, 1)
            updatePreedit(ic_)
        }
        return switched
    }

    /** True when the layer is in Hangul; meaningful only with both slots. */
    fun isHangulLanguage(): Boolean =
        layer != 0L && native.layerLanguage(layer) == HUNMIN_LANGUAGE_HANGUL

    /**
     * ReqMode8's judgement for the key just processed (ruled 2026-11-01, issue #164).
     *
     * The ENGINE judged the finished word and has ALREADY delivered it in the
     * judged language -- `layerDelivered` carried it -- so this is the MODE half
     * only: HUNMIN_LANGUAGE_* is the mode to adopt now, -1 means the engine
     * judged nothing (the switch is off, the word was shorter than ReqMode9's guard,
     * both readings agreed, or this layer cannot be judged at all).
     *
     * Consuming, so it is read exactly once per key, right after the layer
     * processed it.
     */
    fun takeJudgement(): Int = if (layer == 0L) -1 else native.layerTakeJudgement(layer)

    /** The layout this layer was built for; a mismatch forces a rebuild. */
    val layout: String = if (layer != 0L) layoutId else ""

    val isUsable: Boolean get() = layer != 0L

    // ---------------------------------------------------------------- keys

    /**
     * Feed one key event. Returns true when the engine consumed it.
     *
     * The structure is the fcitx5 adapter's, and for the same reasons:
     *
     *  1. Ctrl/Alt/Super/Meta chords flush and pass through. Shift is *not* in
     *     that set — it is a layout row, not a modifier (invariant 4).
     *  2. The key reaches the engine as its UNSHIFTED base plus the AOSP
     *     shift bit, verbatim (hunmin_ic_process_key), and CapsLock as the
     *     `caps` option: the CapsLock×Shift case endpoint is the engine's,
     *     not this adapter's (invariant 5 of §5; DESIGN-FRONTEND.md Part B §3 A3',
     *     SPEC-P2 "IC input entry points").
     *  3. An unmapped key flushes and passes through. That is how space and
     *     friends reach the client.
     *  4. hunmin_ic_commit is read **or** hunmin_ic_flush is called, never both.
     *     Both are destructive reads of overlapping state and doing both emits
     *     the same text twice.
     *
     * Release events must be filtered by the caller, not here: see
     * [HunminInputMethodService.onKeyDown], which is the only place that knows
     * whether the platform has already delivered a matching `up`.
     */
    /**
     * Register the special-function host (the ruling of 2026-10-31). Null
     * unregisters. The host asks this frontend whether it can service a function
     * before the engine performs it, and a "no" leaves the chord unconsumed.
     */
    fun registerSpecialHost(host: HunminSpecialHost?) {
        if (layer != 0L) native.layerSpecialHost(layer, host)
    }

    /**
     * Ask the ENGINE what this modifier + 한/영 press means.
     *
     * >0  a function was performed by the host
     * -1  bound, but this frontend refused (or no host) -- the key is NOT a
     *     toggle and the caller passes it through
     *  0  not a compound press: the single press, which the caller treats as the
     *     한/영 toggle
     *
     * base is 0 because a language key has no character; the flag is what the
     * engine reads.
     */
    fun special(base: Int, shift: Int, mods: Int): Int =
        if (layer == 0L) 0 else native.layerSpecial(layer, base, shift, mods)

    /** The same answer without performing anything (a platform "test" phase). */
    fun specialPeek(base: Int, shift: Int, mods: Int): Int =
        if (layer == 0L) 0 else native.layerSpecialPeek(layer, base, shift, mods)

    /** The chord a function holds right now; 0 when unbound. Reads the engine's
     *  table, which is what the settings window must display. */
    fun specialChord(fn: Int): Int = if (layer == 0L) 0 else native.layerSpecialChord(layer, fn)

    // ------------------------------------------------- ReqMode13's one value

    /**
     * The engine's automatic-switch value: 1 on, 0 off, null when this layer
     * cannot answer at all (freed, or an engine without the option).
     *
     * Read, never cached (docs/SPEC-MODES.md §ReqMode13): the key chord, the
     * settings row and the judgement all address this one field, so a frontend
     * that remembered it would be the second copy the requirement forbids. A
     * null is reported as null rather than as 0 because "off" and "cannot say"
     * are different things to a settings row.
     */
    fun autoswitch(): Int? =
        if (layer == 0L) null else native.layerGetOption(layer, "autoswitch")?.firstOrNull()

    /** #498/FE26: read any engine layer option for live read-back (settings). */
    fun readOption(name: String): Int? =
        if (layer == 0L) null else native.layerGetOption(layer, name)?.firstOrNull()

    internal fun configuredCommitBehavior(): String = commitBehavior

    /**
     * Write the value, then return what the ENGINE answered -- deliberately not
     * what was asked for.
     *
     * `set_option` refuses ON when the modes data is absent (B3's gate, issue
     * #169) and coerces any non-zero to 1, so the caller must store the
     * read-back rather than its own intent; the same rule makes the value the
     * settings row shows the value the judgement will read. Null when the layer
     * could not answer after the write.
     */
    fun setAutoswitch(on: Boolean): Int? {
        if (layer == 0L) return null
        native.layerSetOption(layer, "autoswitch", if (on) 1 else 0)
        return autoswitch()
    }

    /** Whether the automatic switch can be enabled on THIS install (B3's data
     *  gate). The frontend asks; it does not run a presence test of its own. */
    fun autoswitchDataPresent(): Boolean = native.ctxAutoswitchDataPresent(ctx)

    /** Combined data status (#482 §5.4): HUNMIN_AUTOSWITCH_DATA_* for the
     *  settings row's specific missing/broken reason. */
    fun autoswitchDataStatus(): Int = native.ctxAutoswitchDataStatus(ctx)

    /** Load the read-only person-owned user dictionary (#482 §2.4). Returns 1
     *  loaded, -1 absent (normal), 0 malformed/caps error. */
    fun loadUserWords(path: String): Int =
        if (layer == 0L) -1 else native.layerLoadUserWords(layer, path)

    /** Seed or override one function's chord, the dialog's write path. */
    fun specialBind(fn: Int, mods: Int): Boolean =
        layer != 0L && native.layerSpecialBind(layer, fn, mods)

    /** FE24 list open on THIS layer (distinct from FE21 [candidatesOpen]). */
    var fe24ListOpen: Boolean = false
        private set

    /** Engine index of the chip shown at rank 0, or -1 (#463 §3.2). */
    var fe24ShownEngineIndex: Int = -1
        private set

    fun setFe24ListState(open: Boolean, shownEngineIndex: Int = -1) {
        fe24ListOpen = open
        fe24ShownEngineIndex = if (open) shownEngineIndex else -1
    }

    fun onKey(
        keyCode: Int,
        metaState: Int,
        ic_: InputConnection,
        keyId: Int = HUNMIN_KEY_TEXT,
        candidatesOpen: Boolean = false,
        onCandidateSelect: ((InputConnection) -> Boolean)? = null,
        onTextKey: ((keyBase: Int, layout: String) -> Unit)? = null,
    ): Boolean {
        if (layer == 0L) return false
        /* This key's delivered answer starts empty. An early return below that
         * commits directly records what it actually sent; a declined key must
         * never leak a previous key's [delivered] into the trace. */
        delivered = ""

        /* The key's MEANING is the layer's answer (issue #128, decision C): the
         * adapter maps the platform key into the shared vocabulary -- unshifted
         * base, shift bit, chord bits; candidates_open reports whether THIS
         * frontend's FE24 list is open -- and the precedence (chord, unmapped,
         * feed) is asserted once in tier A's engine-key-rule instead of here. */
        val base0 = HunminKeyRegistry.engineBase(keyCode)
        val action = native.layerClassify(
            layer,
            base0?.code ?: 0,
            if (HunminKeyRegistry.isShiftOn(metaState)) 1 else 0,
            if (HunminKeyRegistry.isModifierChord(metaState)) HUNMIN_MOD_CHORD else 0,
            keyId,
            candidatesOpen || fe24ListOpen,
            false,
        )
        if (action == HUNMIN_KEY_CANDIDATE_SELECT) {
            /* FE24 (#456 classification, #463 §4): the configured selection
             * key. The service's callback runs the same commitCandidate /
             * select + roundBoundary settlement as a chip tap; the key is the
             * engine's candidate path, not a second outcome path. */
            onCandidateSelect?.invoke(ic_)
            return true
        }
        if (action == HUNMIN_KEY_BOUNDARY_PASS) {
            // A chord or an unmapped key cannot compose: it is a word boundary
            // AND a pass-through, and the key then reaches the client.
            delivered = commitWord(ic_)
            return false
        }

        val caps = (metaState and android.view.KeyEvent.META_CAPS_LOCK_ON) != 0
        // Issue #112 (ruling "wire and make it common to all platform"): the
        // option is fed 1/0 PER EVENT, the fcitx5 shape (hunminadapter.cpp:327).
        // The earlier set-1-only feed left ic->caps sticky-on for the ic's
        // lifetime -- after the first CapsLock use every later key kept
        // resolving the P=1 tier. 0 is also a feed, not an absence.
        native.layerSetOption(layer, "caps", if (caps) 1 else 0)

        val base = base0
        if (base == null) {
            // Unmapped key: word boundary first, then pass through -- space,
            // Enter, punctuation reach the client AFTER the word lands. The
            // classifier already answered the same way above; this keeps the
            // non-null type for the mapping below.
            delivered = commitWord(ic_)
            return false
        }

        val tracing = HunminTraceRecorder.isEnabled
        // What the ADAPTER decided this key means, for the tier E3 trace: the
        // unshifted base, the modifier bits travelling verbatim in [metaState].
        // The layer a device quirk actually shows up in is the adapter's
        // mapping, not the engine's response to it.
        val tracedChar = if (tracing) base else null

        // The case endpoint is the ENGINE's (issue #105): unshifted base +
        // shift bit + the caps option above. hunmin_ic_process_key resolves
        // the row from the loader's own US-QWERTY map, so CapsLock×Shift is
        // no longer re-derived here -- the site of the earlier wrong-case
        // defect (DESIGN-FRONTEND.md Part B §3 A3') is deleted, not rewritten. The
        // bit passes verbatim, so CapsLock+Shift now composes the shifted
        // row; that delta is recorded in A3' and reversing it would be a
        // one-line change here awaiting a ruling.
        val liveHangul = isHangulLanguage()
        val liveLayout = activeLayoutId()
        val used = native.layerKey(
            layer, base.code, if (HunminKeyRegistry.isShiftOn(metaState)) 1 else 0)
        if (onTextKey != null && liveHangul && used)
            onTextKey.invoke(base.code, liveLayout)
        /* One delivery point: whatever the layer decided to hand the client
         * belongs in the client, in the unit the user chose (word at the
         * boundary, or per syllable). A declined key is a boundary the layer
         * has ALREADY delivered, so there is no second path here -- the shape
         * the three adapters used to spell out separately.
         *
         * FE18 exception (#515): a declined BackSpace is NOT a boundary -- it
         * passes through to the client. Never read the delivered slot on that
         * path, because a stale slot there would re-commit the previous word
         * and the forwarded delete would truncate it. The shared layer clears
         * the slot too; this guard keeps the adapter safe if it ever regresses. */
        delivered = if (!used && base.code == 0x08) "" else native.layerDelivered(layer)
        if (delivered.isNotEmpty()) ic_.commitText(delivered, 1)
        updatePreedit(ic_)
        if (tracing) {
            /* Recorded, not written: the service writes the line AFTER it takes
             * the engine's judgement, so `judged` and the mode the switch
             * adopted are in it -- the order IBus, fcitx5 and TSF have (issue
             * #374). This adapter is the only place that knows what the key
             * MEANT; the service is the only place that knows the judgement. */
            lastKeyTrace = KeyTrace(
                base = base.code,
                shift = if (HunminKeyRegistry.isShiftOn(metaState)) 1 else 0,
                mods = if (HunminKeyRegistry.isModifierChord(metaState)) HUNMIN_MOD_CHORD else 0,
                id = keyId,
                char = tracedChar,
                commit = delivered,
                preedit = preedit(),
                consumed = used)
        }
        return used
    }

    /** What the last onKey delivered to the client, for the trace. */
    private var delivered: String = ""

    /** What the last [onKey] delivered — the press record's `commit` field
     *  (KP27). Empty until a key delivers something. */
    fun lastDelivered(): String = delivered

    /**
     * What the adapter decided the last key meant, for the tier E3 trace: the
     * unshifted base, the modifier bits travelling verbatim, and what the key
     * produced. Set only while tracing; the service clears it once the line is
     * written (issue #374).
     */
    data class KeyTrace(
        val base: Int,
        val shift: Int,
        val mods: Int,
        val id: Int,
        val char: Char?,
        val commit: String,
        val preedit: String,
        val consumed: Boolean,
    )

    var lastKeyTrace: KeyTrace? = null

    /** Hand the pending trace to the service, exactly once. */
    fun takeKeyTrace(): KeyTrace? {
        val t = lastKeyTrace
        lastKeyTrace = null
        return t
    }

    /**
     * Commit the word-so-far to the client and clear the buffer.
     *
     * Named for what it now DOES rather than inherited from raw ABI naming:
     * hunmin_ic_flush only ends the engine's composition; this joins that
     * remainder with the word and hands the WHOLE word to the client in one
     * commitText. It is the word boundary primitive of issue #75 -- a call
     * site needs it when the word in progress is done because a key that is
     * not a layout key arrived, the user switched mode or layout, or the
     * client is about to act on its own (the service's Space handler).
     *
     * @return what reached the client ("" when there was nothing).
     */
    fun commitWord(ic_: InputConnection): String {
        if (layer == 0L) return ""
        val word = native.layerCommitWord(layer)
        if (word.isNotEmpty()) ic_.commitText(word, 1)
        // The commit replaces the composing region's text one-for-one -- the
        // client was shown exactly [word] as composing text -- but the region
        // itself still carries our composing flag, so a clear must follow the
        // commit or a stale syllable stays on screen over the committed word
        // (measured per the preedit test in HunminAdapterTest).
        updatePreedit(ic_)
        return word
    }

    /**
     * Whether the client is currently showing a composing region THIS engine put
     * there. Per-session, because the service builds one engine per editor and
     * closes it in onFinishInput, so it cannot leak across two visible editors.
     */
    private var composing = false

    /**
     * Replace the in-flight composition with a Hanja chosen by the user.
     *
     * NOT [commitExternalText]: that one is invariant 5's pass-through for text
     * from outside the keyboard (voice), and its contract is deliberately
     * "the typed text followed by the spoken text". A Hanja conversion is the
     * opposite -- the Hangul being composed IS the thing being converted, so it
     * must be discarded, not committed before the Hanja. Flushing first and then
     * committing produced "가恨" instead of "恨", which is what the
     * composition-replacement test in HunminAdapterTest asserts against; reset()
     * drops the syllable without committing it, so only the Hanja lands.
     */
    fun commitHanja(ic_: InputConnection, hanja: String) {
        if (layer == 0L) return
        // The buffered word is part of the composition being replaced: the
        // Hanja lands ONE FOR ONE for word + in-flight, never after it.
        // reset() also drops any conversion session state.
        reset(ic_)
        ic_.commitText(hanja, 1)
    }

    /**
     * FE22: the client's currently selected text, or "" when this client does
     * not provide one (getSelectedText returns null or throws). No surrounding
     * text is read here — only the selection, on the Hanja-key path.
     */
    fun selectedText(ic_: InputConnection): String =
        try {
            ic_.getSelectedText(0)?.toString().orEmpty()
        } catch (_: Exception) {
            ""
        }

    /**
     * FE22: replace the current selection with [text]. Returns false and makes
     * no commit when the client has no readable/selected text, so a platform
     * that cannot replace the selection leaves the document untouched.
     */
    fun replaceSelection(ic_: InputConnection, text: String): Boolean {
        if (text.isEmpty()) return false
        if (selectedText(ic_).isEmpty()) return false
        return try {
            ic_.commitText(text, 1)
        } catch (_: Exception) {
            false
        }
    }

    /**
     * Invariant 5: commit text that came from outside the keyboard.
     *
     * Voice input lands here and nowhere else. The whole point is that this
     * does NOT go through [onKey]: feeding spoken syllables to hunmin_ic_process
     * would compose them a second time. hunmin_ic_commit_text commits any
     * in-flight composition first, so the result is the typed text followed by
     * the spoken text, in the order the user produced them.
     */
    fun commitExternalText(ic_: InputConnection, text: String) {
        if (layer == 0L) return
        // The layer delivers the typed word first, then the engine appends the
        // spoken text, so the committed order stays "typed, then spoken".
        val out = native.layerExternalText(layer, text)
        if (out.isNotEmpty()) ic_.commitText(out, 1)
        // The preedit the client was showing is now stale -- either committed
        // by the pass-through or dropped with it -- so it must be cleared
        // explicitly. updatePreedit reads a non-destructive preedit that the
        // commit_text call did not clear for us.
        updatePreedit(ic_)
    }

    /** Drop the composition silently, as on focus change. */
    fun reset(ic_: InputConnection) {
        if (layer == 0L) return
        // A conversion session is a composition too: dropping the layer means
        // dropping its session and engine list with it.
        if (conv != 0L) native.conversionCancel(conv) else native.suggestCancel(ctx)
        // The word is the layer's now, so dropping it is one call: leaving it
        // would show a word the engine has already forgotten.
        native.layerReset(layer)
        sawComposingRegion = false
        updatePreedit(ic_)
    }

    /** Whether this adapter currently has a composition in the client.
     *  The selection reconciliation below is the region's, and the region is
     *  shared by every layer on this editor, so the service asks first. */
    fun isComposing(): Boolean = composing

    /**
     * Set once a client has reported our composing region back to us. It is
     * what tells "the editor dropped the region" apart from "this editor
     * never reports regions", which look identical in `onUpdateSelection`
     * (both arrive as candidatesStart/End = -1) and must not be treated alike.
     */
    private var sawComposingRegion = false

    /**
     * Reconcile the engine buffer with a selection change the CLIENT reports
     * (issue #399, `InputMethodService.onUpdateSelection`).
     *
     * The composition on screen is ours only while the cursor sits at its
     * end. When the user taps elsewhere -- or inside the composing word -- the
     * editor moves the cursor and the engine buffer no longer describes the
     * text in front of it: the next `setComposingText` would insert the old
     * word at the new position (the syllable appears twice) or drag the cursor
     * back to the old composing end (the touch "does not work").
     *
     * This reads the selection and composing range the client reports. It
     * does NOT read surrounding text (invariant I9): no getTextBeforeCursor,
     * no getSurroundingText. Those positions are the client's own report of
     * its state, not a query for text.
     *
     * @return true when a composition was ended by this call.
     */
    fun onSelectionUpdate(
        ic_: InputConnection,
        newSelStart: Int,
        newSelEnd: Int,
        candidatesStart: Int,
        candidatesEnd: Int,
    ): Boolean {
        if (layer == 0L || !composing) return false
        /* The client still reports our composing region and the cursor is at
         * its end: exactly the state every key of ours leaves behind, so the
         * composition stands. */
        if (candidatesStart >= 0 && candidatesEnd >= 0 &&
            newSelStart == candidatesEnd && newSelEnd == candidatesEnd
        ) {
            sawComposingRegion = true
            return false
        }
        /* A reported region with the cursor elsewhere is the user moving
         * inside it; no region at all after we saw one means the editor has
         * already ended it (a tap outside does that in most editors). An
         * editor that never reports the region looks like the second case on
         * every callback, so the latch keeps us from ending a composition the
         * client simply does not describe. */
        if (candidatesEnd < 0 && !sawComposingRegion) return false
        abandonComposition(ic_)
        return true
    }

    /**
     * End the composition where the client put it: the text stays as ordinary
     * committed text, the engine buffer is dropped, and no composing update is
     * emitted at the new cursor -- `setComposingText("", 1)` there would edit
     * the character before the cursor, the defect [updatePreedit] documents.
     */
    fun abandonComposition(ic_: InputConnection) {
        if (layer == 0L) return
        if (conv != 0L) native.conversionCancel(conv) else native.suggestCancel(ctx)
        native.layerReset(layer)
        if (composing) {
            ic_.finishComposingText()
            composing = false
        }
        sawComposingRegion = false
    }

    /** Drop this layer's buffer without touching the client. Used when another
     *  layer already ended the one composing region they share. */
    fun dropComposition() {
        if (layer == 0L) return
        if (conv != 0L) native.conversionCancel(conv) else native.suggestCancel(ctx)
        native.layerReset(layer)
        composing = false
        sawComposingRegion = false
    }

    // ------------------------------------------------------------ FE24 candidates

    /** Generic layer option write (tests / display-policy parameters). */
    fun setOption(name: String, value: Int): Boolean =
        layer != 0L && native.layerSetOption(layer, name, value)

    fun getOption(name: String): Int? =
        if (layer != 0L) native.layerGetOption(layer, name)?.firstOrNull() else null

    /** Context-level prepare for one surface/layout pair (#463 §3.2). */
    fun prepareContextCandidates(surface: String, layout: String): Boolean =
        ctx != 0L && native.ctxCandidatePrepare(ctx, surface, layout)

    /** Per-layer prepare (engine API; tests drive it directly). */
    fun prepareCandidates(): Boolean = layer != 0L && native.candidatePrepare(layer) != 0

    /** Owner-thread deferred mixed apply (#339): prepare -> host FE25
     *  precommit -> commit publish -> host present. Any failure aborts
     *  fail-closed before commit (old engine list/epoch stays visible). */
    fun applyMixedReadyOnOwner(): Boolean {
        if (layer == 0L) return false
        val req = synchronized(mixedLock) {
            val r = mixedReadyReq
            mixedReadyReq = 0L
            mixedReadyJob = 0L
            r
        }
        if (req == 0L) return false
        var ok = false
        try {
            val staged = native.candidateMixedPreparePublish(layer, req)
            if (staged != 0L) {
                val snapshot = snapshotMixedStage(staged)
                if (snapshot == null) {
                    native.candidateMixedStageDiscard(staged)
                } else {
                    val host = mixedHost
                    var allowed = true
                    if (host != null) {
                        allowed = try {
                            host.precommitMixed(snapshot)
                        } catch (_: Throwable) {
                            false
                        }
                    }
                    val afterPrecommit = allowed
                    if (allowed) {
                        val epoch = native.candidateMixedCommitPublish(layer, staged)
                        if (epoch != 0L) {
                            ok = true
                            try { host?.mixedPublished(epoch) } catch (_: Throwable) {}
                        } else {
                            native.candidateMixedStageDiscard(staged)
                            native.candidateMixedDiscard(layer)
                            try { host?.mixedPublishFailed(afterPrecommit) } catch (_: Throwable) {}
                        }
                    } else {
                        native.candidateMixedStageDiscard(staged)
                        native.candidateMixedDiscard(layer)
                        try { host?.mixedPublishFailed(afterPrecommit) } catch (_: Throwable) {}
                    }
                }
            } else {
                native.candidateMixedDiscard(layer)
            }
        } catch (_: Throwable) {
            ok = false
        } finally {
            native.candidateMixedRequestRelease(req)
        }
        return ok
    }

    private fun snapshotMixedStage(staged: Long): CandidateSnapshot? {
        val count = native.candidateMixedStageCount(staged)
        val shownCount = native.candidateMixedStageShownCount(staged)
        if (count <= 0 || shownCount <= 0) return null
        val entries = ArrayList<CandidateEntry>(count)
        for (i in 0 until count) {
            val text = native.candidateMixedStageText(staged, i)
            val kind = native.candidateMixedStageKind(staged, i)
            val cause = native.candidateMixedStageCause(staged, i)
            val firstError = native.candidateMixedStageFirstError(staged, i)
            val guard = native.candidateMixedStageGuard(staged, i)
            val score = native.candidateMixedStageScore(staged, i)
            val freq = native.candidateMixedStageFrequency(staged, i)
            val ctx = native.candidateMixedStageContext(staged, i)
            val editCost = native.candidateMixedStageEditCost(staged, i)
            val language = native.candidateMixedStageLanguage(staged, i)
            val sourceKind = native.candidateMixedStageSourceKind(staged, i)
            val opposite = native.candidateMixedStageOpposite(staged, i)
            entries.add(CandidateEntry(
                engineIndex = i, text = text, kind = kind, cause = cause,
                firstError = firstError, guard = guard, score = score,
                margin = 0.0, frequency = freq, recent = 0.0,
                context = ctx, editCost = editCost, distance0 = 0.0,
                language = language, sourceKind = sourceKind, opposite = opposite,
            ))
        }
        val generation = native.candidateMixedStageListGeneration(staged).toULong()
        val shown = ArrayList<ShownCandidate>(shownCount)
        for (rank in 0 until shownCount) {
            val ei = native.candidateMixedStageShownIndex(staged, rank)
            if (ei < 0 || ei >= count) return null
            val text = native.candidateMixedStageText(staged, ei)
            val kind = native.candidateMixedStageKind(staged, ei)
            val conf = native.candidateMixedStageConfidence(staged, ei)
            shown.add(ShownCandidate(
                rank = rank, engineIndex = ei, text = text, kind = kind,
                confidencePct = CandidatePresenter.confidencePct(conf),
                listGeneration = generation,
            ))
        }
        return CandidateSnapshot(
            entries = entries,
            listGuard = native.candidateMixedStageListGuard(staged),
            typedWord = native.candidateTypedWord(layer),
            typedKeyCount = native.candidateTypedKeyCount(layer),
            modelVersion = native.candidateModelVersion(layer),
            shownMax = candidateShownMax(),
            showExact = candidateShowExact(),
            shown = shown,
            listGeneration = generation,
        )
    }

    private fun invalidateMixed() {
        val latest: Long
        val ready: Long
        val oldJob: Long
        synchronized(mixedLock) {
            mixedJobSeq++
            oldJob = mixedCurrentJob
            mixedCurrentJob = 0L
            if (oldJob != 0L) mixedCancelled.add(oldJob)
            latest = mixedLatestReq
            mixedLatestReq = 0L
            ready = mixedReadyReq
            mixedReadyReq = 0L
            mixedReadyJob = 0L
        }
        if (oldJob != 0L) cancelMixedJob(oldJob)
        if (latest != 0L) native.candidateMixedRequestCancel(latest)
        if (ready != 0L) native.candidateMixedRequestRelease(ready)
        if (layer != 0L) native.candidateMixedDiscard(layer)
    }

    private fun scheduleMixedAfterRefresh() {
        if (layer == 0L || mixedClosed) return
        val req = native.candidateMixedRequestNew(layer)
        if (req == 0L) return
        val job: Long
        val replaced: Long
        synchronized(mixedLock) {
            replaced = mixedLatestReq
            mixedJobSeq++
            job = mixedJobSeq
            mixedLatestReq = req
            mixedCurrentJob = job
        }
        if (replaced != 0L && replaced != req)
            native.candidateMixedRequestCancel(replaced)
        try {
            mixedExecutor.execute {
                var rc = 1
                var calls = 0
                while (rc == 1 && calls < 128) {
                    val current = synchronized(mixedLock) {
                        !mixedClosed && mixedJobSeq == job &&
                            mixedLatestReq == req && !mixedCancelled.contains(job)
                    }
                    if (!current) break
                    rc = native.candidateMixedRequestCompute(req, 64)
                    calls++
                }
                var transferred = false
                if (rc == 2) {
                    if (postMixedOwner(job, req)) {
                        transferred = true
                        try { mixedNotify?.invoke() } catch (_: Throwable) {}
                    }
                }
                if (!transferred) {
                    synchronized(mixedLock) {
                        mixedCancelled.remove(job)
                        if (mixedLatestReq == req) mixedLatestReq = 0L
                        if (mixedCurrentJob == job) mixedCurrentJob = 0L
                        if (mixedReadyReq == req) {
                            mixedReadyReq = 0L; mixedReadyJob = 0L
                        }
                    }
                    native.candidateMixedRequestRelease(req)
                }
            }
        } catch (_: Throwable) {
            synchronized(mixedLock) {
                mixedCancelled.remove(job)
                if (mixedLatestReq == req) mixedLatestReq = 0L
                if (mixedCurrentJob == job) mixedCurrentJob = 0L
                if (mixedReadyReq == req) { mixedReadyReq = 0L; mixedReadyJob = 0L }
            }
            native.candidateMixedRequestRelease(req)
        }
    }

    /** Park this layer while another editor is active (FE23): stop its
     *  deferred mixed work from reaching the owner with stale callbacks but
     *  keep the layer, its snapshot stack and candidate data alive for the
     *  editor's return. The service reattaches [mixedHost] on restore. */
    fun parkMixedWork() {
        mixedHost = null
        invalidateMixed()
    }

    /** Test helper retained for compatibility; production uses the owner
     *  Handler callback [drainMixedOnOwner] / [mixedNotify]. */
    internal fun awaitMixedReady(maxMs: Long = 500L): Boolean {
        val deadline = System.currentTimeMillis() + maxMs
        while (System.currentTimeMillis() <= deadline) {
            if (drainMixedOnOwner()) return true
            try { Thread.sleep(2) } catch (_: InterruptedException) { break }
        }
        return false
    }

    fun candidateRefresh(): Int {
        if (layer == 0L) return 0
        invalidateMixed()
        val n = native.candidateRefresh(layer)
        scheduleMixedAfterRefresh()
        return n
    }

    fun candidateCount(): Int {
        if (layer == 0L) return 0
        return native.candidateCount(layer)
    }
    fun candidateText(i: Int): String = if (layer != 0L) native.candidateText(layer, i) else ""
    fun candidateKind(i: Int): String = if (layer != 0L) native.candidateKind(layer, i) else ""
    fun candidateCause(i: Int): String = if (layer != 0L) native.candidateCause(layer, i) else ""
    fun candidateFirstError(i: Int): Int = if (layer != 0L) native.candidateFirstError(layer, i) else -1
    fun candidateGuard(i: Int): Int = if (layer != 0L) native.candidateGuard(layer, i) else 0
    fun candidateListGuard(): Int = if (layer != 0L) native.candidateListGuard(layer) else 0
    fun candidateLanguage(i: Int): String =
        if (layer != 0L) native.candidateLanguage(layer, i) else ""
    fun candidateSourceKind(i: Int): String =
        if (layer != 0L) native.candidateSourceKind(layer, i) else ""
    fun candidateOpposite(i: Int): Int =
        if (layer != 0L) native.candidateOpposite(layer, i) else -1
    /** Engine's single shown mapping (#482 §4.1/§5.2): displayed rank/count. */
    fun candidateShownCount(): Int = if (layer != 0L) native.candidateShownCount(layer) else 0
    fun candidateShownIndex(rank: Int): Int =
        if (layer != 0L) native.candidateShownIndex(layer, rank) else -1
    fun candidateConfidence(i: Int): Double =
        if (layer != 0L) native.candidateConfidence(layer, i) else Double.NaN
    fun candidateFeature(i: Int, name: String): Double =
        if (layer != 0L) native.candidateFeature(layer, i, name) else Double.NaN
    fun candidateScore(i: Int): Double = if (layer != 0L) native.candidateScore(layer, i) else Double.NaN
    fun candidateMargin(): Double = if (layer != 0L) native.candidateMargin(layer) else Double.NaN
    fun candidateModelVersion(): String =
        if (layer != 0L) native.candidateModelVersion(layer) else ""
    fun candidateTypedKeyCount(): Int =
        if (layer != 0L) native.candidateTypedKeyCount(layer) else 0
    fun candidateTypedWord(): String =
        if (layer != 0L) native.candidateTypedWord(layer) else ""

    /** Display-policy options read from the engine option surface; fail-safe
     *  defaults only if the engine lacks them (#463 §4). The fallback 2 is the
     *  #308 trial provisional default (not a ruling). */
    fun candidateShownMax(): Int =
        if (layer != 0L) native.layerGetOption(layer, "candidate_shown_max")?.firstOrNull() ?: 2 else 2
    fun candidateShowExact(): Int =
        if (layer != 0L) native.layerGetOption(layer, "candidate_show_exact")?.firstOrNull() ?: 0 else 0

    fun candidateSuspend(suspended: Boolean) {
        if (layer != 0L) native.candidateSuspend(layer, suspended)
        setFe24ListState(false)
    }

    fun candidateContextClear() {
        if (layer != 0L) native.candidateContextClear(layer)
    }

    data class CandidateChoice(val judgement: Int, val text: String)

    fun candidateListGeneration(): Long =
        if (layer != 0L) native.candidateListGeneration(layer) else 0L

    /** Choose one engine index and immediately drain the engine judgement into
     *  the local pending choice (#482 §3.3/§5.2). Null means stale/failed
     *  choose (nothing changes; no local judgement). Delivery is a separate
     *  step so a commit exception can be distinguished from a choose failure. */
    fun chooseCandidate(engineIndex: Int): CandidateChoice? {
        if (layer == 0L) return null
        if (native.candidateChoose(layer, engineIndex) == 0) {
            setFe24ListState(false)
            return null
        }
        val judged = native.layerTakeJudgement(layer)
        val out = native.layerDelivered(layer)
        delivered = out
        setFe24ListState(false)
        return CandidateChoice(judged, out)
    }

    /** Versioned choose_at (#339): rejects a stale displayed epoch before any
     *  text/list change and still clears the engine's prior pending judgement. */
    fun chooseCandidateAt(engineIndex: Int, expectedGeneration: Long): CandidateChoice? {
        if (layer == 0L) return null
        if (native.candidateChooseAt(layer, engineIndex, expectedGeneration) == 0) {
            // Entry-clear contract: consume any stale judgement (must be -1).
            native.layerTakeJudgement(layer)
            setFe24ListState(false)
            return null
        }
        val judged = native.layerTakeJudgement(layer)
        val out = native.layerDelivered(layer)
        delivered = out
        setFe24ListState(false)
        return CandidateChoice(judged, out)
    }

    /** Commit the chosen replacement text once. The engine's FE24 choose
     *  already includes the trailing ASCII space (including an empty syllable
     *  remainder -> " ", #514); empty text is skipped defensively and
     *  updatePreedit clears the composing region. */
    fun deliverCandidateText(ic_: InputConnection, text: String) {
        if (text.isNotEmpty()) ic_.commitText(text, 1)
        updatePreedit(ic_)
    }

    /**
     * Tap/candidate-select path (#463 §4): candidate_choose(i); on success the
     * replacement (candidate/remainder plus one trailing ASCII space, FE24
     * 2026-12-27 #514) stays in the layer's delivered string, which is
     * delivered once. Returns false for a stale index (nothing changes,
     * commits nothing including no space).
     */
    fun chooseCandidateDeliver(engineIndex: Int, ic_: InputConnection): Boolean {
        val choice = chooseCandidate(engineIndex) ?: return false
        deliverCandidateText(ic_, choice.text)
        return true
    }

    fun chooseCandidateDeliverAt(
        engineIndex: Int, expectedGeneration: Long, ic_: InputConnection,
    ): Boolean {
        val choice = chooseCandidateAt(engineIndex, expectedGeneration) ?: return false
        deliverCandidateText(ic_, choice.text)
        return true
    }

    // ------------------------------------------------------------ Hanja (P3)

    /** Get the number of Hanja candidates for the given Hangul text. */
    fun suggestCount(hangul: String): Int = native.suggestCount(ctx, hangul)

    /** FE22: get the Hangul reading candidates for selected Hanja text. */
    fun suggestReverse(hanja: String): Int = native.suggestReverse(ctx, hanja)

    /** Get the Hanja candidate text at index [i]. */
    fun suggestText(i: Int): String = native.suggestText(ctx, i)

    /** Get the detail (meaning/pronunciation) for candidate [i]. */
    fun suggestDetail(i: Int): String = native.suggestDetail(ctx, i)

    /** Get the kind ("hanja" | "idiom" | "word") for candidate [i]. */
    fun suggestKind(i: Int): String = native.suggestKind(ctx, i)

    /* --- FE21 partial conversion (issue #303) ---
     *
     * The core session owns the split, the accumulated prefixes and the
     * finish/cancel decisions; this adapter only carries the handle and the
     * host delivery. The service owns the dialog. */
    private var conv: Long = 0L

    /**
     * Start a round on [hangul] and return its candidate count (0: none).
     * Candidate 0 is the round's buffer as Hangul; the match follows.
     */
    fun beginCandidates(hangul: String): Int {
        if (layer == 0L) return 0
        if (conv == 0L) conv = native.conversionNew(ctx)
        if (conv == 0L) return 0
        return native.conversionBegin(conv, hangul)
    }

    /** True while a dialog round exists (a step control may act). */
    fun candidatesOpen(): Boolean = conv != 0L && native.conversionRound(conv).isNotEmpty()

    /** Step the round's match one shorter (-1) or longer (+1). */
    fun stepCandidates(delta: Int): Int =
        if (layer != 0L && candidatesOpen()) native.suggestStep(ctx, delta) else 0

    /** UTF-8 bytes of the round's buffer candidate [i] covers. */
    fun candidateConsumed(i: Int): Int = if (layer != 0L) native.suggestConsumed(ctx, i) else 0

    /** True while at least one round has been chosen. */
    fun conversionActive(): Boolean = conv != 0L && native.conversionActive(conv)

    /** What the client should show while the session is live. */
    fun conversionDisplay(): String = if (conv != 0L) native.conversionDisplay(conv) else ""

    /** The current round's uncovered Hangul. */
    fun conversionRound(): String = if (conv != 0L) native.conversionRound(conv) else ""

    /**
     * Apply the candidate at [index] to the current round.
     *
     * @return the next round's candidate count (> 0: re-open on [conversionRound]),
     *         0 when the session finished and the shown text was delivered,
     *         -1 when there was nothing to convert.
     */
    fun chooseCandidate(ic_: InputConnection, index: Int): Int {
        if (layer == 0L || conv == 0L) return -1
        val text = native.suggestText(ctx, index)
        if (text.isEmpty()) return -1
        val consumed = native.suggestConsumed(ctx, index)
        val n = native.conversionSelect(conv, text, consumed)
        if (n < 0) return -1
        if (n == 0) {
            val shown = native.conversionDisplay(conv)
            native.layerReset(layer)
            if (shown.isNotEmpty()) ic_.commitText(shown, 1)
            updatePreedit(ic_)
            return 0
        }
        return n
    }

    /** The Hanja key during a session: undo every round in one gesture. */
    fun cancelConversion(ic_: InputConnection) {
        if (conv == 0L) return
        val wasActive = native.conversionActive(conv)
        native.conversionCancel(conv)
        if (!wasActive) return
        // The layer never left the original buffer, so its display is the
        // restored composition; no text was delivered to take back.
        updatePreedit(ic_)
    }

    /** Get the current preedit text for this engine's input context. */
    fun preedit(): String = if (layer != 0L) native.layerDisplay(layer) else ""

    /**
     * Push the current preedit to the client.
     *
     * setComposingText with an empty string is what CLEARS the composing region:
     * there is no "clear preedit" call, and an IME that stops updating leaves
     * its last composition on screen forever. Called after every state change,
     * not only after a commit, because the preedit is the composition and the
     * composition changes on every keystroke.
     *
     * BUT it is only safe when there is a composing region of OURS to replace.
     * `setComposingText("", 1)` against a field that has text and no composition
     * is the editor being told "the composing text is now the empty string, one
     * position from here", and with nothing of ours there to replace, editors
     * read it as "delete the character before the cursor" -- the last character
     * of the text, disappearing the moment the field is focused. Reported by the
     * maintainer against R5KL808WBPN (2026-10-12); the cause was read off this
     * code path rather than measured, and the fix was verified on that device.
     * The guard is held by tier E1, not by a device test.
     */
    fun updatePreedit(ic_: InputConnection) {
        if (layer == 0L) return
        // What the user reads: the conversion session's display while one is
        // live (the converted prefix + the uncovered remainder), otherwise
        // the layer's display string.
        val shown = if (conversionActive()) conversionDisplay() else native.layerDisplay(layer)
        if (shown.isEmpty() && !composing) return
        ic_.setComposingText(shown, 1)
        composing = shown.isNotEmpty()
        // A composition that just ended starts over next time: the region the
        // client reported belonged to the one that is gone (see
        // [sawComposingRegion]).
        if (!composing) sawComposingRegion = false
    }

    override fun close() {
        if (closed) return
        closed = true
        mixedHost = null
        val latest: Long
        val ready: Long
        synchronized(mixedLock) {
            mixedClosed = true
            mixedJobSeq++
            if (mixedCurrentJob != 0L) mixedCancelled.add(mixedCurrentJob)
            mixedCurrentJob = 0L
            latest = mixedLatestReq
            mixedLatestReq = 0L
            ready = mixedReadyReq
            mixedReadyReq = 0L
            mixedReadyJob = 0L
        }
        if (latest != 0L) native.candidateMixedRequestCancel(latest)
        mixedExecutor.shutdownNow()
        try {
            mixedExecutor.awaitTermination(2, TimeUnit.SECONDS)
        } catch (_: InterruptedException) {
            Thread.currentThread().interrupt()
        }
        synchronized(mixedLock) { mixedCancelled.clear() }
        if (ready != 0L) native.candidateMixedRequestRelease(ready)
        if (layer != 0L) native.candidateMixedDiscard(layer)
        if (conv != 0L) {
            native.conversionFree(conv)
            conv = 0L
        }
        if (layer != 0L) {
            native.layerFree(layer)
            layer = 0L
        }
    }

    companion object {
        /* The shared key vocabulary (hunmin.h). Literals rather than a JNI call
         * per constant: they are contract values, and tier A's engine-key-rule
         * is what pins their meaning. */
        private const val HUNMIN_MOD_CHORD = 0x07 /* CTRL | ALT | GUI */
        const val HUNMIN_KEY_TEXT = 0
        private const val HUNMIN_KEY_BOUNDARY_PASS = 1
        private const val HUNMIN_KEY_CANDIDATE_SELECT = 5

        /** Editor info hint: we do our own composition, so say so. */
        const val IME_FLAG_NO_PERSONALIZED_LEARNING: Int =
            EditorInfo.IME_FLAG_NO_PERSONALIZED_LEARNING
    }
}
