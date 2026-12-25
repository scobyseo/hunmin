/*
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * AndroidConfigRows — one shared row model for both Android settings surfaces
 * (OverlayActivity and SettingsActivity), driven by the shared C option
 * evaluator through FrontendConfig. No dependency predicate lives here: the
 * model supplies the snapshot answers and renders the evaluator's result.
 */
package org.hunmin.ime

internal data class AndroidConfigRow(
    val id: String,
    val title: String,
    val badge: String,
    val enabled: Boolean,
    val reason: String,
    val note: String,
    val type: Int,
    val kind: Int,
    val intValue: Int,
    val strValue: String,
    val action: Boolean = false,
    val liveValue: String? = null,
)

internal object AndroidConfigRows {
    const val TITLE_PREFIX = ""

    fun title(id: String): String = when (id) {
        ConfigIds.HANGUL_LAYOUT -> "한글 배열"
        ConfigIds.LATIN_LAYOUT -> "영문 배열"
        ConfigIds.COMMIT_UNIT -> "커밋 단위"
        ConfigIds.AUTOSWITCH -> "자동 한/영 전환"
        ConfigIds.LANGUAGE_KEYS -> "한/영 키"
        ConfigIds.HANJA_KEY -> "한자 키"
        ConfigIds.CANDIDATE_SHOWN_MAX -> "후보 표시 개수"
        ConfigIds.CANDIDATE_MAX -> "후보 목록 상한"
        ConfigIds.CANDIDATE_SHOW_EXACT -> "입력 원문 후보 표시"
        ConfigIds.CANDIDATE_MIN_MARGIN_MILLI -> "후보 최소 마진"
        ConfigIds.CANDIDATE_GUARD_DIST0 -> "거리 0 가드"
        ConfigIds.CANDIDATE_GUARD_SUPPRESS_VALID -> "유효 후보 억제 가드"
        ConfigIds.CANDIDATE_EDIT_RADIUS -> "편집 반경 1"
        ConfigIds.SPECIAL_AUTOSWITCH_MOD -> "자동 전환 수정자"
        ConfigIds.SPECIAL_VOICE_MOD -> "음성 입력 수정자"
        ConfigIds.SUGGESTION_RECORD_ENABLED -> "제안 기록"
        ConfigIds.SUGGESTION_RECORD_RESET -> "제안 기록 초기화"
        ConfigIds.TOOLBAR_STYLE -> "창 스타일"
        ConfigIds.KEYPAD_DELETE_UNIT -> "스와이프 삭제 단위"
        ConfigIds.KEYPAD_EDGE_MARGIN -> "가장자리 여백"
        ConfigIds.KEYPAD_LONG_PRESS_TIMEOUT -> "길게 누르기 대기 시간"
        ConfigIds.KEY_BINDING_VOICE -> "음성 입력 키"
        ConfigIds.KEY_BINDING_AUTO_TOGGLE -> "자동 한/영 토글 키"
        ConfigIds.RESET_ALL -> "기본값으로 되돌리기"
        else -> id
    }

    fun reasonText(reason: Int): String = when (reason) {
        ConfigReason.DATA_MISSING, ConfigReason.CANDIDATE_DATA_MISSING -> "데이터 없음"
        ConfigReason.DATA_BROKEN, ConfigReason.CANDIDATE_DATA_BROKEN -> "데이터 손상"
        ConfigReason.LAYOUT_UNSUPPORTED -> "지원하지 않는 배열"
        ConfigReason.LAYOUT_WRONG_MODE -> "모드가 다른 배열"
        ConfigReason.DOMAIN_INVALID -> "허용 범위를 벗어난 값"
        ConfigReason.AUTOSWITCH_DATA_MISSING -> "자동 전환 사전 없음"
        ConfigReason.AUTOSWITCH_DATA_BROKEN -> "자동 전환 데이터 손상"
        ConfigReason.AUTOSWITCH_DATA_ERROR -> "자동 전환 데이터 오류"
        ConfigReason.SYLLABLE_COMMIT -> "음절 커밋 단위에서는 쓸 수 없음"
        ConfigReason.CANDIDATE_SURFACE_UNSUPPORTED -> "후보 화면 없음"
        ConfigReason.SELECTION_SURFACE_UNSUPPORTED -> "탭 선택만 지원"
        ConfigReason.HOST_UNSUPPORTED -> "이 기기에서 지원하지 않음"
        ConfigReason.FEATURE_ABSENT -> "기능 없음"
        ConfigReason.BUILD_ABSENT -> "기본 빌드에 없음"
        ConfigReason.ENV_OVERRIDE -> "환경 변수가 값을 덮어씀"
        ConfigReason.STORE_FAILED -> "저장 실패"
        ConfigReason.NO_LIVE_HOST, ConfigReason.STALE_HOST,
        ConfigReason.HOST_DISAGREEMENT -> "실행 중인 입력기 상태를 알 수 없음"
        ConfigReason.KEY_GRAMMAR_INVALID -> "키 형식이 올바르지 않음"
        ConfigReason.KEY_CONFLICT -> "다른 동작과 충돌"
        ConfigReason.OWNER_REFUSED -> "엔진이 거부함"
        else -> ""
    }

    fun noteText(note: Int): String = when (note) {
        ConfigNote.VOICE_PERMISSION_PROMPT -> "사용 시 마이크 권한을 요청합니다"
        ConfigNote.KEYPAD_HIDDEN_FOR_EDITOR -> "이 편집기에서는 키패드가 숨겨져 있습니다"
        ConfigNote.INTERIM_DELIVERY -> "지원 앱에서만 적용됩니다"
        ConfigNote.MASKED_BY_ENV -> "환경 변수가 적용 중입니다"
        ConfigNote.RESOLVED_DEFAULT -> "기본값으로 해석됨"
        else -> ""
    }

    /** Build layout lists + resolved ids from an engine context (local or live). */
    fun snapshotFromCtx(
        ctx: Long,
        store: ConfigStore,
        commitSyllableOverride: Boolean? = null,
        selectionSurface: Boolean = false,
        voiceCapability: Int = 2,
        keypadVisible: Boolean = true,
        liveHostStateKnown: Boolean = false,
        hostStale: Boolean = false,
        hostDisagreement: Boolean = false,
        autoswitchStatusOverride: Int? = null,
    ): ConfigSnapshot {
        val hangul = ArrayList<String>()
        val latin = ArrayList<String>()
        if (ctx != 0L) {
            val n = HunminNativeBridge.nativeLayoutCount(ctx)
            for (i in 0 until n) {
                if (!HunminNativeBridge.nativeLayoutSupported(ctx, i)) continue
                val id = HunminNativeBridge.nativeLayoutId(ctx, i)
                val mode = HunminNativeBridge.nativeLayoutMode(ctx, i)
                if (id.isEmpty()) continue
                if (mode == "latin") latin.add(id) else hangul.add(id)
            }
        }
        val hStored = AndroidConfigStore.read(store, ConfigIds.HANGUL_LAYOUT, FrontendConfig.TYPE_STRING).strValue
        val lStored = AndroidConfigStore.read(store, ConfigIds.LATIN_LAYOUT, FrontendConfig.TYPE_STRING).strValue
        val resolvedH = if (hStored.isNotEmpty() && hangul.contains(hStored)) hStored
        else hangul.firstOrNull { it == HunminInputMethodService.DEFAULT_LAYOUT }
            ?: hangul.firstOrNull() ?: HunminInputMethodService.DEFAULT_LAYOUT
        val resolvedL = if (lStored.isNotEmpty() && latin.contains(lStored)) lStored
        else latin.firstOrNull { it == HunminInputMethodService.DEFAULT_LATIN_LAYOUT }
            ?: latin.firstOrNull() ?: HunminInputMethodService.DEFAULT_LATIN_LAYOUT
        val commit = AndroidConfigStore.read(store, ConfigIds.COMMIT_UNIT, FrontendConfig.TYPE_STRING).strValue
        val envRecord = System.getenv("HUNMIN_SUGGESTION_ENABLED")
            ?.takeIf { it.isNotEmpty() }?.let { if (it == "0") 0 else 1 } ?: -1
        return ConfigSnapshot(
            autoswitchStatus = autoswitchStatusOverride ?: if (ctx != 0L)
                HunminNativeBridge.nativeCtxAutoswitchDataStatus(ctx)
            else AutoSwitchSettings.DATA_ERROR,
            candidateStatus = if (ctx != 0L) {
                // Android candidate presentation exists on the on-screen surface
                // with the fixed soft pair; hardware data is also accepted when
                // the on-screen profile is absent. READY if either supports it.
                val soft = HunminNativeBridge.nativeCtxCandidateDataStatus(
                    ctx, "onscreen", KeypadModel.SOFT_HANGUL_LAYOUT)
                val physical = HunminNativeBridge.nativeCtxCandidateDataStatus(
                    ctx, "physical", resolvedH)
                if (soft == 0 || physical == 0) 0 else soft
            } else AutoSwitchSettings.DATA_ERROR,
            candidateSurfacePresent = true,
            selectionSurface = selectionSurface,
            commitSyllable = commitSyllableOverride ?: FrontendConfig.commitUnitToSyllable(commit),
            voiceCapability = voiceCapability,
            recordBuild = HunminSuggestionBuildFlag.ENABLED,
            keypadFeaturePresent = true,
            keypadVisible = keypadVisible,
            liveHostStateKnown = liveHostStateKnown,
            hostStateStale = hostStale,
            hostStateDisagreement = hostDisagreement,
            envRecordOverride = envRecord,
            hangulLayouts = hangul,
            latinLayouts = latin,
            resolvedHangul = resolvedH,
            resolvedLatin = resolvedL,
        )
    }

    private fun bindingValid(id: String, value: String): Boolean {
        if (id != ConfigIds.LANGUAGE_KEYS && id != ConfigIds.HANJA_KEY &&
            id != ConfigIds.KEY_BINDING_VOICE && id != ConfigIds.KEY_BINDING_AUTO_TOGGLE)
            return true
        if (value.isEmpty()) return true
        return KeyBinding.decode(value) != null
    }

    fun evaluateRow(
        store: ConfigStore,
        descriptor: OptionDescriptor,
        snapshot: ConfigSnapshot,
    ): Pair<ConfigEvaluation, ConfigReadWrite> {
        val id = descriptor.id
        val rw = AndroidConfigStore.read(store, id, descriptor.type)
        val bindingOk = bindingValid(id, rw.strValue)
        val snap = snapshot.copy(bindingValid = bindingOk)
        var desiredInt = rw.intValue
        if (descriptor.kind == FrontendConfig.KIND_ACTION) {
            desiredInt = 0
        } else if (id == ConfigIds.CANDIDATE_MAX && rw.intValue == 0) {
            val shown = AndroidConfigStore.read(store, ConfigIds.CANDIDATE_SHOWN_MAX,
                FrontendConfig.TYPE_INT).intValue
            desiredInt = FrontendConfig.candidateListMaxEffective(false, 0, shown)
        }
        val ev = FrontendConfig.evaluate(id, desiredInt, rw.strValue, snap)
        return ev to rw
    }

    fun buildRows(
        store: ConfigStore,
        snapshot: ConfigSnapshot,
        descriptors: List<OptionDescriptor> = FrontendConfig.androidDescriptors(),
        liveValues: Map<String, String> = emptyMap(),
    ): List<AndroidConfigRow> {
        val out = ArrayList<AndroidConfigRow>()
        for (d in descriptors) {
            if (!HunminNativeBridge.nativeConfigOptionOffered(d.index, ConfigIds.FRONTEND_ANDROID)) continue
            if (!HunminSuggestionBuildFlag.ENABLED &&
                (d.id == ConfigIds.SUGGESTION_RECORD_ENABLED || d.id == ConfigIds.SUGGESTION_RECORD_RESET))
                continue
            val (ev, rw) = evaluateRow(store, d, snapshot)
            val absentListMax = d.id == ConfigIds.CANDIDATE_MAX && rw.intValue == 0
            val storedBadge = if (absentListMax) {
                "자동 (${ev.effectiveInt})"
            } else if (d.id == ConfigIds.CANDIDATE_SHOWN_MAX || d.id == ConfigIds.CANDIDATE_MAX ||
                d.id == ConfigIds.KEYPAD_EDGE_MARGIN || d.id == ConfigIds.KEYPAD_LONG_PRESS_TIMEOUT) {
                AndroidConfigDefaults.badge(d.id, ev.effectiveInt, rw.strValue)
            } else if (d.type == FrontendConfig.TYPE_STRING || d.type == FrontendConfig.TYPE_ENUM ||
                d.type == FrontendConfig.TYPE_KEYLIST) {
                val sv = if (d.id == ConfigIds.HANGUL_LAYOUT || d.id == ConfigIds.LATIN_LAYOUT)
                    ev.effectiveStr else rw.strValue
                AndroidConfigDefaults.badge(d.id, rw.intValue, sv)
            } else {
                AndroidConfigDefaults.badge(d.id, ev.effectiveInt, rw.strValue)
            }
            val live = liveValues[d.id]
            val liveDiffers = when {
                live == null -> false
                d.type == FrontendConfig.TYPE_INT || d.type == FrontendConfig.TYPE_BOOL ->
                    live.toIntOrNull() != ev.effectiveInt
                else -> live != ev.effectiveStr.ifEmpty { rw.strValue }
            }
            val liveBadge = if (liveDiffers && live != null) {
                if (d.type == FrontendConfig.TYPE_INT || d.type == FrontendConfig.TYPE_BOOL)
                    AndroidConfigDefaults.badge(d.id, live.toIntOrNull() ?: 0, rw.strValue)
                else
                    AndroidConfigDefaults.badge(d.id, rw.intValue, live)
            } else storedBadge
            val badge = if (liveDiffers) "저장 $storedBadge · 실제 $liveBadge" else storedBadge
            val reason = reasonText(ev.reason)
            val note = noteText(ev.note)
            // Invalid/refused stored rows stay reachable so the person can edit
            // or reset them; unavailable/unknown dependency rows are disabled.
            val editable = ev.status == ConfigStatus.OK || ev.status == ConfigStatus.MASKED ||
                ev.status == ConfigStatus.CLAMPED || ev.status == ConfigStatus.INVALID ||
                ev.status == ConfigStatus.REFUSED || ev.status == ConfigStatus.STORE_FAILED
            val enabled = d.kind == FrontendConfig.KIND_ACTION || editable
            out.add(AndroidConfigRow(
                id = d.id,
                title = title(d.id),
                badge = badge,
                enabled = enabled,
                reason = if (ev.status != ConfigStatus.OK || ev.status == ConfigStatus.MASKED) reason else "",
                note = note,
                type = d.type,
                kind = d.kind,
                intValue = rw.intValue,
                strValue = rw.strValue,
                action = d.kind == FrontendConfig.KIND_ACTION,
                liveValue = live,
            ))
        }
        return out
    }

    /**
     * Apply one row request through the shared evaluator + store. Returns the
     * evaluator result; store write failure is store_failed and leaves the
     * previous value visible. `liveApply` is the service/live-layer hook.
     */
    fun apply(
        store: ConfigStore,
        descriptor: OptionDescriptor,
        newInt: Int,
        newStr: String?,
        snapshot: ConfigSnapshot,
        liveApply: ((String, Int, String) -> Unit)? = null,
    ): ConfigEvaluation {
        val id = descriptor.id
        if (descriptor.kind == FrontendConfig.KIND_ACTION) {
            if (id == ConfigIds.RESET_ALL) {
                var failed = false
                for (d in FrontendConfig.androidDescriptors()) {
                    if (d.kind == FrontendConfig.KIND_ACTION) continue
                    if (d.id == ConfigIds.CANDIDATE_SELECT_KEYS || d.id == ConfigIds.CANDIDATE_ENABLED) continue
                    val rr = resetResult(store, d, snapshot, liveApply)
                    if (rr.status == ConfigStatus.STORE_FAILED) failed = true
                }
                if (failed) {
                    return ConfigEvaluation(ConfigStatus.STORE_FAILED, ConfigReason.STORE_FAILED,
                        ConfigNote.NONE, false, 0, "")
                }
                liveApply?.invoke(id, 0, "")
                return ConfigEvaluation(ConfigStatus.OK, ConfigReason.NONE, ConfigNote.NONE, true, 0, "")
            }
            val ev = FrontendConfig.evaluate(id, 0, null, snapshot)
            if (ev.unavailable || !ev.accepted) return ev
            liveApply?.invoke(id, 0, "")
            return ev
        }
        val rw = AndroidConfigStore.read(store, id, descriptor.type)
        val prevInt = rw.intValue
        val prevStr = rw.strValue
        val bindingOk = bindingValid(id, newStr ?: prevStr)
        val snap = snapshot.copy(bindingValid = bindingOk)
        val desiredInt = if (descriptor.type == FrontendConfig.TYPE_BOOL || descriptor.type == FrontendConfig.TYPE_INT)
            newInt else desiredIntFrom(descriptor, rw, newStr)
        val desiredStr = when (descriptor.type) {
            FrontendConfig.TYPE_STRING, FrontendConfig.TYPE_ENUM, FrontendConfig.TYPE_KEYLIST ->
                newStr ?: prevStr
            else -> null
        }
        val ev = FrontendConfig.evaluate(id, desiredInt, desiredStr, snap)
        if (!ev.accepted || !ev.writable) return ev
        // Syllable-masked autoswitch stores the effective 0, never an impossible ON.
        val writeInt = if (ev.status == ConfigStatus.MASKED &&
            ev.reason == ConfigReason.SYLLABLE_COMMIT) ev.effectiveInt else desiredInt
        val writeStr = desiredStr ?: ""
        val ok = AndroidConfigStore.write(store, id, descriptor.type, writeInt, writeStr)
        if (!ok) {
            return ConfigEvaluation(ConfigStatus.STORE_FAILED, ConfigReason.STORE_FAILED,
                ConfigNote.NONE, false, prevInt, prevStr)
        }
        // Read-back verification: a store that did not retain the effective
        // value is reported store_failed and the previous value stays visible.
        val rb = AndroidConfigStore.read(store, id, descriptor.type)
        val storedMatch = when (descriptor.type) {
            FrontendConfig.TYPE_INT, FrontendConfig.TYPE_BOOL -> rb.intValue == writeInt
            else -> writeStr.isEmpty() || rb.strValue == writeStr
        }
        if (!storedMatch) {
            return ConfigEvaluation(ConfigStatus.STORE_FAILED, ConfigReason.STORE_FAILED,
                ConfigNote.NONE, false, prevInt, prevStr)
        }
        val rbSnap = snapshot.copy(bindingValid = bindingValid(id, rb.strValue))
        val rbDesiredInt = if (descriptor.type == FrontendConfig.TYPE_INT || descriptor.type == FrontendConfig.TYPE_BOOL)
            rb.intValue else 0
        val rbEv = FrontendConfig.evaluate(id, rbDesiredInt,
            if (descriptor.type == FrontendConfig.TYPE_INT || descriptor.type == FrontendConfig.TYPE_BOOL)
                null else rb.strValue, rbSnap)
        liveApply?.invoke(id, rb.intValue, rb.strValue)
        val effStr = if (descriptor.type == FrontendConfig.TYPE_STRING ||
            descriptor.type == FrontendConfig.TYPE_ENUM || descriptor.type == FrontendConfig.TYPE_KEYLIST)
            rbEv.effectiveStr.ifEmpty { rb.strValue } else rbEv.effectiveStr
        return ConfigEvaluation(rbEv.status, rbEv.reason, rbEv.note, true,
            rbEv.effectiveInt, effStr)
    }

    private fun desiredIntFrom(descriptor: OptionDescriptor, rw: ConfigReadWrite, newStr: String?): Int {
        if (descriptor.type == FrontendConfig.TYPE_STRING || descriptor.type == FrontendConfig.TYPE_ENUM ||
            descriptor.type == FrontendConfig.TYPE_KEYLIST) {
            if (descriptor.id == ConfigIds.CANDIDATE_MAX && rw.intValue == 0) return 0
            return 0
        }
        return rw.intValue
    }

    /** Reset one value row through evaluate/reset/read-back/apply. */
    fun resetResult(
        store: ConfigStore,
        descriptor: OptionDescriptor,
        snapshot: ConfigSnapshot,
        liveApply: ((String, Int, String) -> Unit)? = null,
    ): ConfigEvaluation {
        if (descriptor.kind == FrontendConfig.KIND_ACTION) {
            return ConfigEvaluation(ConfigStatus.INVALID, ConfigReason.DOMAIN_INVALID,
                ConfigNote.NONE, false, 0, "")
        }
        val id = descriptor.id
        val prev = AndroidConfigStore.read(store, id, descriptor.type)
        if (!AndroidConfigStore.reset(store, id, descriptor.type)) {
            return ConfigEvaluation(ConfigStatus.STORE_FAILED, ConfigReason.STORE_FAILED,
                ConfigNote.NONE, false, prev.intValue, prev.strValue)
        }
        val rw = AndroidConfigStore.read(store, id, descriptor.type)
        // Verify the reset actually took effect (default is what AndroidConfigStore
        // read returns for a cleared preference).
        val expectedDefaultMatches = when (descriptor.type) {
            FrontendConfig.TYPE_INT, FrontendConfig.TYPE_BOOL ->
                rw.intValue == AndroidConfigDefaults.defaultInt(id)
            else -> rw.strValue == AndroidConfigDefaults.defaultString(id)
        }
        if (!expectedDefaultMatches) {
            return ConfigEvaluation(ConfigStatus.STORE_FAILED, ConfigReason.STORE_FAILED,
                ConfigNote.NONE, false, rw.intValue, rw.strValue)
        }
        val desiredInt = if (id == ConfigIds.CANDIDATE_MAX && rw.intValue == 0) {
            val shown = AndroidConfigStore.read(store, ConfigIds.CANDIDATE_SHOWN_MAX,
                FrontendConfig.TYPE_INT).intValue
            FrontendConfig.candidateListMaxEffective(false, 0, shown)
        } else rw.intValue
        val ev = FrontendConfig.evaluate(id, desiredInt,
            if (descriptor.type == FrontendConfig.TYPE_STRING ||
                descriptor.type == FrontendConfig.TYPE_ENUM ||
                descriptor.type == FrontendConfig.TYPE_KEYLIST) rw.strValue else null,
            snapshot.copy(bindingValid = bindingValid(id, rw.strValue)))
        liveApply?.invoke(id, rw.intValue, rw.strValue)
        return ev
    }

    /** Reset one value row to its Android store default through the same path. */
    fun reset(
        store: ConfigStore,
        descriptor: OptionDescriptor,
        snapshot: ConfigSnapshot,
        liveApply: ((String, Int, String) -> Unit)? = null,
    ): Boolean {
        val ev = resetResult(store, descriptor, snapshot, liveApply)
        return ev.status != ConfigStatus.STORE_FAILED && (ev.accepted || ev.unavailable)
    }
}
