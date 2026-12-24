/*
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * FrontendConfig — Android's thin adapter over the shared frontend
 * configuration model (frontends/common/config, FE11/FE26, issue #498).
 *
 * The canonical option inventory, owners, native mappings and dependency rules
 * live once in the shared C table; this file carries only Android's store
 * defaults, SharedPreferences access (commit() + read-back verification for
 * store_failed) and row presentation data. No dependency predicate is written
 * in Kotlin.
 */
package org.hunmin.ime

import android.content.Context
import android.content.SharedPreferences

internal object ConfigIds {
    const val FRONTEND_ANDROID = 3

    const val HANGUL_LAYOUT = "hangul_layout"
    const val LATIN_LAYOUT = "latin_layout"
    const val COMMIT_UNIT = "commit_unit"
    const val AUTOSWITCH = "autoswitch"
    const val LANGUAGE_KEYS = "language_keys"
    const val HANJA_KEY = "hanja_key"
    const val CANDIDATE_ENABLED = "candidate_enabled"
    const val CANDIDATE_SHOWN_MAX = "candidate_shown_max"
    const val CANDIDATE_MAX = "candidate_max"
    const val CANDIDATE_SHOW_EXACT = "candidate_show_exact"
    const val CANDIDATE_MIN_MARGIN_MILLI = "candidate_min_margin_milli"
    const val CANDIDATE_GUARD_DIST0 = "candidate_guard_dist0"
    const val CANDIDATE_GUARD_SUPPRESS_VALID = "candidate_guard_suppress_valid"
    const val CANDIDATE_EDIT_RADIUS = "candidate_edit_radius"
    const val CANDIDATE_SELECT_KEYS = "candidate_select_keys"
    const val SPECIAL_AUTOSWITCH_MOD = "special_autoswitch_mod"
    const val SPECIAL_VOICE_MOD = "special_voice_mod"
    const val SUGGESTION_RECORD_ENABLED = "suggestion_record_enabled"
    const val SUGGESTION_RECORD_RESET = "suggestion_record_reset"
    const val TOOLBAR_STYLE = "toolbar_style"
    const val KEYPAD_DELETE_UNIT = "keypad_delete_unit"
    const val KEYPAD_EDGE_MARGIN = "keypad_edge_margin"
    const val KEYPAD_LONG_PRESS_TIMEOUT = "keypad_long_press_timeout"
    const val KEY_BINDING_VOICE = "key_binding_voice"
    const val KEY_BINDING_AUTO_TOGGLE = "key_binding_auto_toggle"
    const val RESET_ALL = "reset_all"
}

internal object ConfigStatus {
    const val OK = 0
    const val UNAVAILABLE = 1
    const val INVALID = 2
    const val REFUSED = 3
    const val CLAMPED = 4
    const val MASKED = 5
    const val STORE_FAILED = 6
    const val UNKNOWN_HOST = 7

    fun name(s: Int): String = when (s) {
        OK -> "ok"
        UNAVAILABLE -> "unavailable"
        INVALID -> "invalid"
        REFUSED -> "refused"
        CLAMPED -> "clamped"
        MASKED -> "masked"
        STORE_FAILED -> "store_failed"
        UNKNOWN_HOST -> "unknown-host-state"
        else -> "unknown"
    }
}

internal object ConfigReason {
    const val NONE = 0
    const val DATA_MISSING = 1
    const val DATA_BROKEN = 2
    const val LAYOUT_UNSUPPORTED = 3
    const val LAYOUT_WRONG_MODE = 4
    const val DOMAIN_INVALID = 5
    const val AUTOSWITCH_DATA_MISSING = 6
    const val AUTOSWITCH_DATA_BROKEN = 7
    const val AUTOSWITCH_DATA_ERROR = 8
    const val SYLLABLE_COMMIT = 9
    const val CANDIDATE_DATA_MISSING = 10
    const val CANDIDATE_DATA_BROKEN = 11
    const val CANDIDATE_SURFACE_UNSUPPORTED = 12
    const val SELECTION_SURFACE_UNSUPPORTED = 13
    const val HOST_UNSUPPORTED = 14
    const val FEATURE_ABSENT = 15
    const val BUILD_ABSENT = 16
    const val ENV_OVERRIDE = 17
    const val STORE_FAILED = 18
    const val NO_LIVE_HOST = 19
    const val STALE_HOST = 20
    const val HOST_DISAGREEMENT = 21
    const val KEY_GRAMMAR_INVALID = 22
    const val KEY_CONFLICT = 23
    const val OWNER_REFUSED = 24
}

internal object ConfigNote {
    const val NONE = 0
    const val VOICE_PERMISSION_PROMPT = 1
    const val KEYPAD_HIDDEN_FOR_EDITOR = 2
    const val INTERIM_DELIVERY = 3
    const val RESOLVED_DEFAULT = 4
    const val MASKED_BY_ENV = 5
}

internal data class ConfigSnapshot(
    val autoswitchStatus: Int = 0,
    val candidateStatus: Int = 0,
    val candidateSurfacePresent: Boolean = true,
    val selectionSurface: Boolean = false,
    val commitSyllable: Boolean = false,
    val voiceCapability: Int = 0,
    val recordBuild: Boolean = HunminSuggestionBuildFlag.ENABLED,
    val keypadFeaturePresent: Boolean = true,
    val keypadVisible: Boolean = true,
    val liveHostStateKnown: Boolean = true,
    val hostStateStale: Boolean = false,
    val hostStateDisagreement: Boolean = false,
    val selectionConflict: Boolean = false,
    val envRecordOverride: Int = -1,
    val envAutoswitch: Int = -1,
    val envOverrideMask: Int = 0,
    val bindingValid: Boolean = true,
    val hangulLayouts: List<String> = emptyList(),
    val latinLayouts: List<String> = emptyList(),
    val resolvedHangul: String = "sin3-p2",
    val resolvedLatin: String = "us-qwerty",
    val envHangul: String? = null,
    val envLatin: String? = null,
)

internal data class ConfigEvaluation(
    val status: Int,
    val reason: Int,
    val note: Int,
    val writable: Boolean,
    val effectiveInt: Int,
    val effectiveStr: String,
) {
    val accepted: Boolean get() = status == ConfigStatus.OK || status == ConfigStatus.MASKED
    val unavailable: Boolean
        get() = status == ConfigStatus.UNAVAILABLE || status == ConfigStatus.UNKNOWN_HOST
}

internal data class OptionDescriptor(
    val index: Int,
    val id: String,
    val nativeName: String,
    val type: Int,
    val kind: Int,
)

internal object FrontendConfig {
    const val TYPE_STRING = 0
    const val TYPE_INT = 1
    const val TYPE_BOOL = 2
    const val TYPE_ENUM = 3
    const val TYPE_KEYLIST = 4
    const val TYPE_ACTION = 5
    const val KIND_VALUE = 0
    const val KIND_ACTION = 1

    val descriptors: List<OptionDescriptor> by lazy {
        val n = HunminNativeBridge.nativeConfigOptionCount()
        (0 until n).map { i ->
            OptionDescriptor(
                index = i,
                id = HunminNativeBridge.nativeConfigOptionId(i),
                nativeName = HunminNativeBridge.nativeConfigOptionNativeName(i, ConfigIds.FRONTEND_ANDROID),
                type = HunminNativeBridge.nativeConfigOptionType(i),
                kind = HunminNativeBridge.nativeConfigOptionKind(i),
            )
        }
    }

    private val byId: Map<String, OptionDescriptor> by lazy { descriptors.associateBy { it.id } }

    fun descriptor(id: String): OptionDescriptor? = byId[id]
    fun optionIndex(id: String): Int = byId[id]?.index ?: -1

    /** Android-offered canonical rows: the shared table's Android entries. */
    fun androidDescriptors(): List<OptionDescriptor> = descriptors.filter { d ->
        val offered = HunminNativeBridge.nativeConfigOptionOffered(d.index, ConfigIds.FRONTEND_ANDROID)
        if (!offered) return@filter false
        // Build-capability exception (FE26): default builds omit record rows.
        if (!HunminSuggestionBuildFlag.ENABLED &&
            (d.id == ConfigIds.SUGGESTION_RECORD_ENABLED || d.id == ConfigIds.SUGGESTION_RECORD_RESET))
            return@filter false
        d.nativeName.isNotEmpty() || d.id == ConfigIds.RESET_ALL
    }

    fun evaluate(
        optionId: String,
        desiredInt: Int,
        desiredStr: String?,
        snapshot: ConfigSnapshot,
    ): ConfigEvaluation {
        val index = optionIndex(optionId)
        if (index < 0) {
            return ConfigEvaluation(ConfigStatus.INVALID, ConfigReason.DOMAIN_INVALID, ConfigNote.NONE, false, 0, "")
        }
        val flags = intArrayOf(
            snapshot.autoswitchStatus,
            snapshot.candidateStatus,
            if (snapshot.candidateSurfacePresent) 1 else 0,
            if (snapshot.selectionSurface) 1 else 0,
            if (snapshot.commitSyllable) 1 else 0,
            snapshot.voiceCapability,
            if (snapshot.recordBuild) 1 else 0,
            if (snapshot.keypadFeaturePresent) 1 else 0,
            if (snapshot.keypadVisible) 1 else 0,
            if (snapshot.liveHostStateKnown) 1 else 0,
            if (snapshot.hostStateStale) 1 else 0,
            if (snapshot.hostStateDisagreement) 1 else 0,
            if (snapshot.selectionConflict) 1 else 0,
            snapshot.envRecordOverride,
            snapshot.envAutoswitch,
            snapshot.envOverrideMask,
            if (snapshot.bindingValid) 1 else 0,
            0, 0, 0,
        )
        val raw = HunminNativeBridge.nativeConfigEvaluate(
            index, desiredInt, desiredStr, flags,
            snapshot.hangulLayouts.joinToString(","),
            snapshot.latinLayouts.joinToString(","),
            snapshot.resolvedHangul, snapshot.resolvedLatin,
            snapshot.envHangul, snapshot.envLatin,
        )
        val parts = raw.split('\u001f')
        if (parts.size < 6) {
            return ConfigEvaluation(ConfigStatus.INVALID, ConfigReason.DOMAIN_INVALID, ConfigNote.NONE, false, 0, "")
        }
        return ConfigEvaluation(
            status = parts[0].toIntOrNull() ?: ConfigStatus.INVALID,
            reason = parts[1].toIntOrNull() ?: ConfigReason.DOMAIN_INVALID,
            note = parts[2].toIntOrNull() ?: ConfigNote.NONE,
            writable = parts[3] == "1",
            effectiveInt = parts[4].toIntOrNull() ?: 0,
            effectiveStr = parts.getOrElse(5) { "" },
        )
    }

    /** Effective list cap when the candidate_max row is absent (#498 fallback). */
    fun candidateListMaxEffective(hasRow: Boolean, stored: Int, shown: Int): Int {
        if (hasRow && stored in 1..16) return stored
        return minOf(16, maxOf(5, if (shown < 1) 1 else shown))
    }

    fun commitUnitToSyllable(unit: String): Boolean = unit == "syllable"
}

/**
 * Android's persistence store abstraction so tier E1 can test failed writes
 * without a device. Production uses [PrefsConfigStore], whose write confirms
 * with commit() and a follow-up read-back (apply() has no failure signal).
 */
interface ConfigStore {
    fun getString(file: String, key: String): String?
    fun getInt(file: String, key: String, default: Int): Int
    fun getBoolean(file: String, key: String, default: Boolean): Boolean
    fun putString(file: String, key: String, value: String): Boolean
    fun putInt(file: String, key: String, value: Int): Boolean
    fun putBoolean(file: String, key: String, value: Boolean): Boolean
    fun remove(file: String, key: String): Boolean
}

internal class PrefsConfigStore(private val context: Context) : ConfigStore {
    private fun prefs(file: String): SharedPreferences =
        context.getSharedPreferences(file, Context.MODE_PRIVATE)

    override fun getString(file: String, key: String): String? =
        try { prefs(file).getString(key, null) } catch (_: Exception) { null }

    override fun getInt(file: String, key: String, default: Int): Int =
        try { prefs(file).getInt(key, default) } catch (_: Exception) { default }

    override fun getBoolean(file: String, key: String, default: Boolean): Boolean =
        try { prefs(file).getBoolean(key, default) } catch (_: Exception) { default }

    private fun verified(file: String, key: String, expected: Any?, readBack: () -> Any?): Boolean {
        val ok = prefs(file).edit()?.also { e ->
            when (expected) {
                null -> e.remove(key)
                is String -> e.putString(key, expected)
                is Int -> e.putInt(key, expected)
                is Boolean -> e.putBoolean(key, expected)
            }
        }?.commit() ?: false
        return ok && readBack() == expected
    }

    override fun putString(file: String, key: String, value: String): Boolean =
        verified(file, key, value) { getString(file, key) }
    override fun putInt(file: String, key: String, value: Int): Boolean =
        verified(file, key, value) { getInt(file, key, Int.MIN_VALUE) }
    override fun putBoolean(file: String, key: String, value: Boolean): Boolean =
        verified(file, key, value) { getBoolean(file, key, !value) }
    override fun remove(file: String, key: String): Boolean =
        verified(file, key, null) { getString(file, key) }
}

/** Android store defaults: the one home for the adapter's default values. */
internal object AndroidConfigDefaults {
    const val FILE = HunminPrefs.FILE
    const val KEYS_FILE = KeyBindings.PREFS_NAME

    fun defaultInt(id: String): Int = when (id) {
        ConfigIds.CANDIDATE_SHOWN_MAX -> 2
        ConfigIds.CANDIDATE_MAX -> 0 // absent row -> shared min(16,max(5,shown)) fallback
        ConfigIds.CANDIDATE_SHOW_EXACT -> 0
        ConfigIds.CANDIDATE_MIN_MARGIN_MILLI -> 0
        ConfigIds.CANDIDATE_GUARD_DIST0 -> 1
        ConfigIds.CANDIDATE_GUARD_SUPPRESS_VALID -> 0
        ConfigIds.CANDIDATE_EDIT_RADIUS -> 1
        ConfigIds.AUTOSWITCH -> 0
        ConfigIds.SUGGESTION_RECORD_ENABLED -> 0
        ConfigIds.KEYPAD_EDGE_MARGIN -> 2
        ConfigIds.KEYPAD_LONG_PRESS_TIMEOUT -> 200
        else -> 0
    }

    fun defaultString(id: String): String = when (id) {
        ConfigIds.HANGUL_LAYOUT -> HunminInputMethodService.DEFAULT_LAYOUT
        ConfigIds.LATIN_LAYOUT -> HunminInputMethodService.DEFAULT_LATIN_LAYOUT
        ConfigIds.COMMIT_UNIT -> "word"
        ConfigIds.TOOLBAR_STYLE -> "one_line"
        ConfigIds.KEYPAD_DELETE_UNIT -> "key"
        else -> ""
    }

    fun badge(id: String, iv: Int, sv: String): String = when (id) {
        ConfigIds.HANGUL_LAYOUT, ConfigIds.LATIN_LAYOUT -> sv.ifEmpty { "—" }
        ConfigIds.COMMIT_UNIT -> if (sv == "syllable") "음절 단위" else "단어 단위"
        ConfigIds.AUTOSWITCH -> if (iv == 1) "켜짐" else "꺼짐"
        ConfigIds.CANDIDATE_SHOWN_MAX -> iv.toString()
        ConfigIds.CANDIDATE_MAX -> if (iv == 0) "자동" else iv.toString()
        ConfigIds.CANDIDATE_SHOW_EXACT, ConfigIds.CANDIDATE_GUARD_DIST0,
        ConfigIds.CANDIDATE_GUARD_SUPPRESS_VALID, ConfigIds.CANDIDATE_EDIT_RADIUS,
        ConfigIds.SUGGESTION_RECORD_ENABLED -> if (iv == 1) "켜짐" else "꺼짐"
        ConfigIds.CANDIDATE_MIN_MARGIN_MILLI -> "$iv ms"
        ConfigIds.SPECIAL_AUTOSWITCH_MOD, ConfigIds.SPECIAL_VOICE_MOD ->
            if (sv.isEmpty()) "엔진 기본" else sv
        ConfigIds.TOOLBAR_STYLE -> if (sv == "two_line") "두줄 모드" else "한줄 모드"
        ConfigIds.KEYPAD_DELETE_UNIT -> when (sv) {
            "syllable" -> "음절"; "word" -> "단어"; "all" -> "전체"; else -> "키"
        }
        ConfigIds.KEYPAD_EDGE_MARGIN -> "$iv%"
        ConfigIds.KEYPAD_LONG_PRESS_TIMEOUT -> "${iv}ms"
        ConfigIds.LANGUAGE_KEYS, ConfigIds.HANJA_KEY, ConfigIds.KEY_BINDING_VOICE,
        ConfigIds.KEY_BINDING_AUTO_TOGGLE -> if (sv.isEmpty()) "기본" else sv
        ConfigIds.SUGGESTION_RECORD_RESET, ConfigIds.RESET_ALL -> "실행"
        else -> sv.ifEmpty { iv.toString() }
    }
}

internal data class ConfigReadWrite(
    val intValue: Int,
    val strValue: String,
)

/** Read/write one canonical Android option through its single store home. */
internal object AndroidConfigStore {
    fun storeLocation(id: String): Pair<String, String>? = when (id) {
        ConfigIds.HANGUL_LAYOUT -> AndroidConfigDefaults.FILE to "layout_hangul"
        ConfigIds.LATIN_LAYOUT -> AndroidConfigDefaults.FILE to "layout_latin"
        ConfigIds.COMMIT_UNIT -> AndroidConfigDefaults.FILE to "commit_behavior"
        ConfigIds.AUTOSWITCH -> AndroidConfigDefaults.FILE to HunminPrefs.AUTOSWITCH
        ConfigIds.LANGUAGE_KEYS -> AndroidConfigDefaults.KEYS_FILE to "hangul_eng"
        ConfigIds.HANJA_KEY -> AndroidConfigDefaults.KEYS_FILE to "hanja"
        ConfigIds.CANDIDATE_SHOWN_MAX -> AndroidConfigDefaults.FILE to "candidate_shown_max"
        ConfigIds.CANDIDATE_MAX -> AndroidConfigDefaults.FILE to "candidate_max"
        ConfigIds.CANDIDATE_SHOW_EXACT -> AndroidConfigDefaults.FILE to "candidate_show_exact"
        ConfigIds.CANDIDATE_MIN_MARGIN_MILLI -> AndroidConfigDefaults.FILE to "candidate_min_margin_milli"
        ConfigIds.CANDIDATE_GUARD_DIST0 -> AndroidConfigDefaults.FILE to "candidate_guard_dist0"
        ConfigIds.CANDIDATE_GUARD_SUPPRESS_VALID -> AndroidConfigDefaults.FILE to "candidate_guard_suppress_valid"
        ConfigIds.CANDIDATE_EDIT_RADIUS -> AndroidConfigDefaults.FILE to "candidate_edit_radius"
        ConfigIds.SUGGESTION_RECORD_ENABLED -> AndroidConfigDefaults.FILE to HunminPrefs.SUGGESTION_RECORD_ENABLED
        ConfigIds.TOOLBAR_STYLE -> AndroidConfigDefaults.FILE to "input_view_style"
        ConfigIds.KEYPAD_DELETE_UNIT -> AndroidConfigDefaults.FILE to HunminPrefs.SWIPE_LEFT_DELETE
        ConfigIds.KEYPAD_EDGE_MARGIN -> AndroidConfigDefaults.FILE to HunminPrefs.KEYPAD_EDGE_MARGIN
        ConfigIds.KEYPAD_LONG_PRESS_TIMEOUT -> AndroidConfigDefaults.FILE to HunminPrefs.LONG_PRESS_TIMEOUT
        ConfigIds.KEY_BINDING_VOICE -> AndroidConfigDefaults.KEYS_FILE to "voice"
        ConfigIds.KEY_BINDING_AUTO_TOGGLE -> AndroidConfigDefaults.KEYS_FILE to "auto_toggle"
        ConfigIds.SPECIAL_AUTOSWITCH_MOD, ConfigIds.SPECIAL_VOICE_MOD ->
            AndroidConfigDefaults.KEYS_FILE to SpecialBindings.PREF_KEY
        else -> null
    }

    private fun specialFn(id: String): Int? = when (id) {
        ConfigIds.SPECIAL_AUTOSWITCH_MOD -> SpecialFunction.AUTOSWITCH
        ConfigIds.SPECIAL_VOICE_MOD -> SpecialFunction.VOICE
        else -> null
    }

    private fun modsName(mods: Int): String = when (mods) {
        SpecialFunction.MOD_CTRL -> "ctrl"
        SpecialFunction.MOD_ALT -> "alt"
        SpecialFunction.MOD_SHIFT -> "shift"
        SpecialFunction.MOD_CTRL or SpecialFunction.MOD_ALT -> "ctrl+alt"
        SpecialFunction.MOD_GUI -> "super"
        else -> ""
    }

    private fun nameMods(name: String): Int = when (name) {
        "ctrl" -> SpecialFunction.MOD_CTRL
        "alt" -> SpecialFunction.MOD_ALT
        "shift" -> SpecialFunction.MOD_SHIFT
        "ctrl+alt" -> SpecialFunction.MOD_CTRL or SpecialFunction.MOD_ALT
        "super" -> SpecialFunction.MOD_GUI
        else -> 0
    }

    fun read(store: ConfigStore, id: String, type: Int): ConfigReadWrite {
        val fn = specialFn(id)
        if (fn != null) {
            val raw = store.getString(AndroidConfigDefaults.KEYS_FILE, SpecialBindings.PREF_KEY)
            val mods = SpecialBindings.parse(raw)[fn] ?: 0
            return ConfigReadWrite(mods, modsName(mods))
        }
        val loc = storeLocation(id)
        if (loc == null) {
            return ConfigReadWrite(AndroidConfigDefaults.defaultInt(id),
                AndroidConfigDefaults.defaultString(id))
        }
        val (file, key) = loc
        return when (type) {
            FrontendConfig.TYPE_INT -> ConfigReadWrite(store.getInt(file, key, AndroidConfigDefaults.defaultInt(id)), "")
            FrontendConfig.TYPE_BOOL -> {
                val def = AndroidConfigDefaults.defaultInt(id) != 0
                ConfigReadWrite(if (store.getBoolean(file, key, def)) 1 else 0, "")
            }
            else -> {
                var v = store.getString(file, key) ?: AndroidConfigDefaults.defaultString(id)
                if (id == ConfigIds.HANGUL_LAYOUT && v.isEmpty()) {
                    // legacy single-layout key migration read (same home rule as service)
                    v = store.getString(file, "layout") ?: ""
                }
                ConfigReadWrite(0, v)
            }
        }
    }

    /** Write through the store; returns false on store_failed (commit/read-back). */
    fun write(store: ConfigStore, id: String, type: Int, iv: Int, sv: String): Boolean {
        val fn = specialFn(id)
        if (fn != null) {
            val raw = store.getString(AndroidConfigDefaults.KEYS_FILE, SpecialBindings.PREF_KEY)
            val map = SpecialBindings.parse(raw).toMutableMap()
            val mods = nameMods(sv)
            if (mods == 0) map.remove(fn) else map[fn] = mods
            return store.putString(AndroidConfigDefaults.KEYS_FILE, SpecialBindings.PREF_KEY,
                SpecialBindings.encode(map))
        }
        val loc = storeLocation(id) ?: return false
        val (file, key) = loc
        return when (type) {
            FrontendConfig.TYPE_INT -> store.putInt(file, key, iv)
            FrontendConfig.TYPE_BOOL -> store.putBoolean(file, key, iv != 0)
            else -> if (sv.isEmpty()) store.remove(file, key) else store.putString(file, key, sv)
        }
    }

    fun reset(store: ConfigStore, id: String, type: Int): Boolean {
        val fn = specialFn(id)
        if (fn != null) return write(store, id, type, 0, "")
        val loc = storeLocation(id) ?: return false
        val (file, key) = loc
        return store.remove(file, key)
    }
}
