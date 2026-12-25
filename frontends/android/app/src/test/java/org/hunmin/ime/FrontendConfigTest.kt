/*
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * Tier E1 tests for the Android side of #498/FE26: the shared C configuration
 * evaluator through the JNI bridge, Android's store defaults/failures, row
 * model/dependency transitions, offline local context and adapter candidate
 * option application.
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

private class MapConfigStore : ConfigStore {
    val data = HashMap<String, Any>()
    var failWrites = false
    var ignoreWrites = false
    private fun k(file: String, key: String) = "$file/$key"
    override fun getString(file: String, key: String): String? = data[k(file, key)] as? String
    override fun getInt(file: String, key: String, default: Int): Int =
        data[k(file, key)] as? Int ?: default
    override fun getBoolean(file: String, key: String, default: Boolean): Boolean =
        data[k(file, key)] as? Boolean ?: default
    override fun putString(file: String, key: String, value: String): Boolean {
        if (failWrites) return false
        if (!ignoreWrites) data[k(file, key)] = value
        return true
    }
    override fun putInt(file: String, key: String, value: Int): Boolean {
        if (failWrites) return false
        if (!ignoreWrites) data[k(file, key)] = value
        return true
    }
    override fun putBoolean(file: String, key: String, value: Boolean): Boolean {
        if (failWrites) return false
        if (!ignoreWrites) data[k(file, key)] = value
        return true
    }
    override fun remove(file: String, key: String): Boolean {
        if (failWrites) return false
        if (!ignoreWrites) data.remove(k(file, key))
        return true
    }
}

class FrontendConfigTest {
    private val repoRoot: File by lazy {
        System.getenv("HUNMIN_REPO_ROOT")?.let { File(it) } ?: File("../..").canonicalFile
    }
    private val dataDir: File by lazy { File(repoRoot, "libhunmin/data").canonicalFile }

    @Before
    fun setUp() {
        val shim = System.getenv("HUNMIN_JNI_LIB")
        assumeTrue("HUNMIN_JNI_LIB unset; run tools/android-unit.sh",
            !shim.isNullOrEmpty() && File(shim).isFile)
        assumeTrue("libhunmin data missing at $dataDir", dataDir.isDirectory)
    }

    @Test
    fun inventoryExposesEveryAndroidOptionOnceAndOmitsExceptions() {
        val descriptors = FrontendConfig.androidDescriptors()
        val ids = descriptors.map { it.id }
        assertEquals(ids.size, ids.toSet().size)
        val expected = setOf(
            ConfigIds.HANGUL_LAYOUT, ConfigIds.LATIN_LAYOUT, ConfigIds.COMMIT_UNIT,
            ConfigIds.AUTOSWITCH, ConfigIds.LANGUAGE_KEYS, ConfigIds.HANJA_KEY,
            ConfigIds.CANDIDATE_SHOWN_MAX, ConfigIds.CANDIDATE_MAX,
            ConfigIds.CANDIDATE_SHOW_EXACT, ConfigIds.CANDIDATE_MIN_MARGIN_MILLI,
            ConfigIds.CANDIDATE_GUARD_DIST0, ConfigIds.CANDIDATE_GUARD_SUPPRESS_VALID,
            ConfigIds.CANDIDATE_EDIT_RADIUS, ConfigIds.SPECIAL_AUTOSWITCH_MOD,
            ConfigIds.SPECIAL_VOICE_MOD, ConfigIds.TOOLBAR_STYLE,
            ConfigIds.KEYPAD_DELETE_UNIT, ConfigIds.KEYPAD_EDGE_MARGIN,
            ConfigIds.KEYPAD_LONG_PRESS_TIMEOUT, ConfigIds.KEY_BINDING_VOICE,
            ConfigIds.KEY_BINDING_AUTO_TOGGLE, ConfigIds.RESET_ALL,
        )
        assertTrue("missing options: ${expected - ids.toSet()}", ids.containsAll(expected))
        // No candidate-enable preference and no selection-key row on Android (#482).
        assertFalse(ids.contains(ConfigIds.CANDIDATE_ENABLED))
        assertFalse(ids.contains(ConfigIds.CANDIDATE_SELECT_KEYS))
        if (!HunminSuggestionBuildFlag.ENABLED) {
            assertFalse(ids.contains(ConfigIds.SUGGESTION_RECORD_ENABLED))
            assertFalse(ids.contains(ConfigIds.SUGGESTION_RECORD_RESET))
        }
        // Native mapping is unique and non-empty for every exposed persisted row.
        val natives = descriptors.mapNotNull { it.nativeName.takeIf { n -> n.isNotEmpty() } }
        assertEquals(natives.size, natives.toSet().size)
    }

    @Test
    fun dependencyEvaluatorTransitionsAcrossOwnerAnswers() {
        val ready = ConfigSnapshot(
            autoswitchStatus = AutoSwitchSettings.DATA_READY,
            candidateStatus = 0,
            candidateSurfacePresent = true,
            selectionSurface = false,
            commitSyllable = false,
            voiceCapability = 2,
            recordBuild = true,
            keypadFeaturePresent = true,
            keypadVisible = false,
        )
        // autoswitch ready -> OK; syllable -> masked effective 0.
        var ev = FrontendConfig.evaluate(ConfigIds.AUTOSWITCH, 1, null, ready)
        assertEquals(ConfigStatus.OK, ev.status)
        ev = FrontendConfig.evaluate(ConfigIds.AUTOSWITCH, 1, null,
            ready.copy(commitSyllable = true))
        assertEquals(ConfigStatus.MASKED, ev.status)
        assertEquals(ConfigReason.SYLLABLE_COMMIT, ev.reason)
        assertEquals(0, ev.effectiveInt)
        assertTrue(ev.writable)
        // autoswitch data absent -> unavailable with specific reason.
        ev = FrontendConfig.evaluate(ConfigIds.AUTOSWITCH, 1, null,
            ready.copy(autoswitchStatus = AutoSwitchSettings.DATA_RECOGNITION_MISSING))
        assertEquals(ConfigStatus.UNAVAILABLE, ev.status)
        assertEquals(ConfigReason.AUTOSWITCH_DATA_MISSING, ev.reason)
        // special auto follows autoswitch; special voice is capability/permission.
        ev = FrontendConfig.evaluate(ConfigIds.SPECIAL_AUTOSWITCH_MOD, 0, "alt",
            ready.copy(commitSyllable = true))
        assertEquals(ConfigStatus.UNAVAILABLE, ev.status)
        ev = FrontendConfig.evaluate(ConfigIds.SPECIAL_VOICE_MOD, 0, "alt", ready)
        assertEquals(ConfigStatus.OK, ev.status)
        assertEquals(ConfigNote.VOICE_PERMISSION_PROMPT, ev.note)
        ev = FrontendConfig.evaluate(ConfigIds.SPECIAL_VOICE_MOD, 0, "alt",
            ready.copy(voiceCapability = 0))
        assertEquals(ConfigStatus.UNAVAILABLE, ev.status)
        assertEquals(ConfigReason.HOST_UNSUPPORTED, ev.reason)
        // candidate rows unavailable on data missing/broken, invalid domain rejected.
        ev = FrontendConfig.evaluate(ConfigIds.CANDIDATE_SHOWN_MAX, 3, null,
            ready.copy(candidateStatus = 1))
        assertEquals(ConfigStatus.UNAVAILABLE, ev.status)
        ev = FrontendConfig.evaluate(ConfigIds.CANDIDATE_SHOWN_MAX, 9, null, ready)
        assertEquals(ConfigStatus.INVALID, ev.status)
        // selection keys tap-only surface unavailable on Android.
        ev = FrontendConfig.evaluate(ConfigIds.CANDIDATE_SELECT_KEYS, 0, "F1,F2,,,,,,",
            ready.copy(selectionSurface = false))
        assertEquals(ConfigStatus.UNAVAILABLE, ev.status)
        assertEquals(ConfigReason.SELECTION_SURFACE_UNSUPPORTED, ev.reason)
        // keypad rows depend on feature existence, not visibility.
        ev = FrontendConfig.evaluate(ConfigIds.KEYPAD_EDGE_MARGIN, 2, null, ready)
        assertEquals(ConfigStatus.OK, ev.status)
        assertEquals(ConfigNote.KEYPAD_HIDDEN_FOR_EDITOR, ev.note)
        ev = FrontendConfig.evaluate(ConfigIds.KEYPAD_EDGE_MARGIN, 2, null,
            ready.copy(keypadFeaturePresent = false))
        assertEquals(ConfigStatus.UNAVAILABLE, ev.status)
        // suggestion record build/env semantics.
        ev = FrontendConfig.evaluate(ConfigIds.SUGGESTION_RECORD_ENABLED, 1, null,
            ready.copy(recordBuild = false))
        assertEquals(ConfigReason.BUILD_ABSENT, ev.reason)
        ev = FrontendConfig.evaluate(ConfigIds.SUGGESTION_RECORD_ENABLED, 1, null,
            ready.copy(envRecordOverride = 0))
        assertEquals(ConfigStatus.MASKED, ev.status)
        assertEquals(0, ev.effectiveInt)
    }

    @Test
    fun storeFailuresAndWriteGuardsLeavePreviousValueVisible() {
        val store = MapConfigStore()
        val snap = ConfigSnapshot(candidateStatus = 0, voiceCapability = 2,
            recordBuild = true)
        val shownDesc = FrontendConfig.descriptor(ConfigIds.CANDIDATE_SHOWN_MAX)!!
        val autoswitchDesc = FrontendConfig.descriptor(ConfigIds.AUTOSWITCH)!!
        // write then read back
        var ev = AndroidConfigRows.apply(store, shownDesc, 4, null, snap)
        assertEquals(ConfigStatus.OK, ev.status)
        assertEquals(4, AndroidConfigStore.read(store, ConfigIds.CANDIDATE_SHOWN_MAX,
            FrontendConfig.TYPE_INT).intValue)
        // invalid value refused and store untouched
        ev = AndroidConfigRows.apply(store, shownDesc, 9, null, snap)
        assertEquals(ConfigStatus.INVALID, ev.status)
        assertEquals(4, AndroidConfigStore.read(store, ConfigIds.CANDIDATE_SHOWN_MAX,
            FrontendConfig.TYPE_INT).intValue)
        // syllable commit masks autoswitch and stores effective 0
        ev = AndroidConfigRows.apply(store, autoswitchDesc, 1, null,
            snap.copy(commitSyllable = true))
        assertEquals(ConfigStatus.MASKED, ev.status)
        assertEquals(0, AndroidConfigStore.read(store, ConfigIds.AUTOSWITCH,
            FrontendConfig.TYPE_BOOL).intValue)
        // store failure yields store_failed and keeps previous visible.
        store.failWrites = true
        ev = AndroidConfigRows.apply(store, shownDesc, 6, null, snap)
        assertEquals(ConfigStatus.STORE_FAILED, ev.status)
        assertEquals(ConfigReason.STORE_FAILED, ev.reason)
        assertEquals(4, ev.effectiveInt)
        store.failWrites = false
        // reset returns the row to its default.
        assertTrue(AndroidConfigRows.reset(store, shownDesc, snap))
        assertEquals(2, AndroidConfigStore.read(store, ConfigIds.CANDIDATE_SHOWN_MAX,
            FrontendConfig.TYPE_INT).intValue)
    }

    @Test
    fun absentCandidateMaxUsesSharedTopologyFallbackAndRowsCarryStates() {
        val store = MapConfigStore()
        val snap = ConfigSnapshot(candidateStatus = 0, voiceCapability = 2,
            keypadFeaturePresent = true, keypadVisible = false)
        val desc = FrontendConfig.descriptor(ConfigIds.CANDIDATE_MAX)!!
        val ev = AndroidConfigRows.apply(store, desc, 0, null, snap)
        assertEquals(ConfigStatus.INVALID, ev.status) // 0 is not an explicit stored value
        val rows = AndroidConfigRows.buildRows(store, snap)
        val maxRow = rows.first { it.id == ConfigIds.CANDIDATE_MAX }
        assertEquals("자동 (5)", maxRow.badge)
        val keypadRow = rows.first { it.id == ConfigIds.KEYPAD_EDGE_MARGIN }
        assertTrue(keypadRow.note.contains("숨겨"))
        val voiceRow = rows.first { it.id == ConfigIds.SPECIAL_VOICE_MOD }
        assertTrue(voiceRow.note.contains("권한"))
        assertEquals(5, FrontendConfig.candidateListMaxEffective(false, 0, 2))
        assertEquals(8, FrontendConfig.candidateListMaxEffective(false, 0, 8))
        assertEquals(12, FrontendConfig.candidateListMaxEffective(true, 12, 2))
    }

    @Test
    fun localContextEvaluationIsNotUnknownHostStateOffline() {
        val ctx = HunminNativeBridge.nativeCtxNew(dataDir.absolutePath)
        assumeTrue("ctx unavailable", ctx != 0L)
        try {
            val store = MapConfigStore()
            val snap = AndroidConfigRows.snapshotFromCtx(
                ctx, store,
                voiceCapability = 2,
                keypadVisible = true,
                liveHostStateKnown = false, // offline: no live service
            )
            assertTrue(snap.hangulLayouts.isNotEmpty())
            assertTrue(snap.latinLayouts.isNotEmpty())
            val rows = AndroidConfigRows.buildRows(store, snap)
            val shown = rows.first { it.id == ConfigIds.CANDIDATE_SHOWN_MAX }
            assertTrue("offline rows evaluate installed data, not unknown-host-state",
                shown.enabled && shown.reason.isEmpty())
            val commit = rows.first { it.id == ConfigIds.COMMIT_UNIT }
            assertTrue(commit.enabled)
            val layout = rows.first { it.id == ConfigIds.HANGUL_LAYOUT }
            assertTrue(layout.enabled)
        } finally {
            HunminNativeBridge.nativeCtxFree(ctx)
        }
    }

    @Test
    fun adapterAppliesStoredCandidateDisplayOptionsToLayer() {
        val ctx = HunminNativeBridge.nativeCtxNew(dataDir.absolutePath)
        assumeTrue("ctx unavailable", ctx != 0L)
        val adapter = try {
            HunminAdapter(ctx, "dubeolsik", "us-qwerty", "word",
                candidateSurface = true,
                candidateOptions = CandidateDisplayOptions(
                    shownMax = 4, hasListMax = true, listMax = 12,
                    showExact = 1, minMarginMilli = 300,
                    guardDist0 = 0, guardSuppressValid = 1, editRadius = 0))
        } finally {
            HunminNativeBridge.nativeCtxFree(ctx)
        }
        try {
            val l = adapter.layerHandle()
            assertTrue(l != 0L)
            assertEquals(4, HunminNativeBridge.nativeLayerGetOption(l, "candidate_shown_max")!![0])
            assertEquals(12, HunminNativeBridge.nativeLayerGetOption(l, "candidate_max")!![0])
            assertEquals(1, HunminNativeBridge.nativeLayerGetOption(l, "candidate_show_exact")!![0])
            assertEquals(300, HunminNativeBridge.nativeLayerGetOption(l, "candidate_min_margin_milli")!![0])
            assertEquals(0, HunminNativeBridge.nativeLayerGetOption(l, "candidate_guard_dist0")!![0])
            assertEquals(1, HunminNativeBridge.nativeLayerGetOption(l, "candidate_guard_suppress_valid")!![0])
            assertEquals(0, HunminNativeBridge.nativeLayerGetOption(l, "candidate_edit_radius")!![0])
            // absent candidate_max fallback applied live
            adapter.applyCandidateDisplayOptions(CandidateDisplayOptions(
                shownMax = 6, hasListMax = false, listMax = 0))
            assertEquals(6, HunminNativeBridge.nativeLayerGetOption(l, "candidate_max")!![0])
            adapter.applyCandidateDisplayOptions(CandidateDisplayOptions(
                shownMax = 2, hasListMax = false, listMax = 0))
            assertEquals(5, HunminNativeBridge.nativeLayerGetOption(l, "candidate_max")!![0])
        } finally {
            adapter.close()
        }
    }

    @Test
    fun invalidStoredRowsStayEditableAndResettableAndLiveValuesAreSeparate() {
        val store = MapConfigStore()
        val ctx = HunminNativeBridge.nativeCtxNew(dataDir.absolutePath)
        assumeTrue("ctx unavailable", ctx != 0L)
        try {
            store.putString(AndroidConfigDefaults.FILE, "layout_hangul", "no-such-layout")
            store.putString(AndroidConfigDefaults.KEYS_FILE, "hanja", "garbage-binding")
            val snap = AndroidConfigRows.snapshotFromCtx(ctx, store, voiceCapability = 2)
            val rows = AndroidConfigRows.buildRows(store, snap)
            val layout = rows.first { it.id == ConfigIds.HANGUL_LAYOUT }
            assertTrue("invalid stored layout must still be reachable", layout.enabled)
            assertTrue("reason must explain invalid stored value", layout.reason.isNotEmpty())
            val hanja = rows.first { it.id == ConfigIds.HANJA_KEY }
            assertTrue("invalid stored binding must still be reachable", hanja.enabled)
            // editing the invalid row to a valid layout succeeds and reads back
            val layoutDesc = FrontendConfig.descriptor(ConfigIds.HANGUL_LAYOUT)!!
            val ev = AndroidConfigRows.apply(store, layoutDesc, 0, "dubeolsik", snap)
            assertEquals(ConfigStatus.OK, ev.status)
            assertEquals("dubeolsik", AndroidConfigStore.read(store, ConfigIds.HANGUL_LAYOUT,
                FrontendConfig.TYPE_STRING).strValue)
            // reset restores the store default
            assertTrue(AndroidConfigRows.reset(store, layoutDesc, snap))
            assertEquals(AndroidConfigDefaults.defaultString(ConfigIds.HANGUL_LAYOUT),
                AndroidConfigStore.read(store, ConfigIds.HANGUL_LAYOUT,
                    FrontendConfig.TYPE_STRING).strValue)
            // live engine value is shown separately from the stored preference
            val rowsLive = AndroidConfigRows.buildRows(store, snap,
                liveValues = mapOf(ConfigIds.CANDIDATE_SHOWN_MAX to "5",
                    ConfigIds.HANGUL_LAYOUT to "dubeolsik",
                    ConfigIds.KEYPAD_EDGE_MARGIN to "2",
                    ConfigIds.KEYPAD_LONG_PRESS_TIMEOUT to "200"))
            val shownRow = rowsLive.first { it.id == ConfigIds.CANDIDATE_SHOWN_MAX }
            assertEquals(2, shownRow.intValue)
            assertEquals("5", shownRow.liveValue)
            assertTrue(shownRow.badge.contains("실제 5"))
            val layoutLive = rowsLive.first { it.id == ConfigIds.HANGUL_LAYOUT }
            assertTrue(layoutLive.badge.contains("실제 dubeolsik"))
            // normalized equal values (2% / 200ms) must not show as differing
            assertFalse(rowsLive.first { it.id == ConfigIds.KEYPAD_EDGE_MARGIN }.badge.contains("저장"))
            assertFalse(rowsLive.first { it.id == ConfigIds.KEYPAD_LONG_PRESS_TIMEOUT }.badge.contains("저장"))
        } finally {
            HunminNativeBridge.nativeCtxFree(ctx)
        }
    }

    @Test
    fun applyReadsBackAndResetAllDrivesEveryRowLiveApply() {
        val store = MapConfigStore()
        val snap = ConfigSnapshot(candidateStatus = 0, voiceCapability = 2,
            recordBuild = true, keypadFeaturePresent = true)
        val shownDesc = FrontendConfig.descriptor(ConfigIds.CANDIDATE_SHOWN_MAX)!!
        // write claims success but does not persist -> read-back store_failed
        store.ignoreWrites = true
        var ev = AndroidConfigRows.apply(store, shownDesc, 5, null, snap)
        assertEquals(ConfigStatus.STORE_FAILED, ev.status)
        assertEquals(ConfigReason.STORE_FAILED, ev.reason)
        store.ignoreWrites = false
        // reset invokes live apply with default and evaluates the readback
        val live = ArrayList<String>()
        assertTrue(AndroidConfigRows.reset(store, shownDesc, snap) { id, _, _ -> live.add(id) })
        assertEquals(listOf(ConfigIds.CANDIDATE_SHOWN_MAX), live)
        assertEquals(2, AndroidConfigStore.read(store, ConfigIds.CANDIDATE_SHOWN_MAX,
            FrontendConfig.TYPE_INT).intValue)
        // reset read-back mismatch (store claims success but keeps old value)
        store.putInt(AndroidConfigDefaults.FILE, "candidate_shown_max", 5)
        store.ignoreWrites = true
        var rr = AndroidConfigRows.resetResult(store, shownDesc, snap)
        assertEquals(ConfigStatus.STORE_FAILED, rr.status)
        assertEquals(5, rr.effectiveInt)
        assertFalse(AndroidConfigRows.reset(store, shownDesc, snap))
        // RESET_ALL surfaces any row reset failure as store_failed
        store.ignoreWrites = false
        store.putInt(AndroidConfigDefaults.FILE, "candidate_shown_max", 6)
        store.ignoreWrites = true
        val resetDesc0 = FrontendConfig.descriptor(ConfigIds.RESET_ALL)!!
        rr = AndroidConfigRows.apply(store, resetDesc0, 0, null, snap)
        assertEquals(ConfigStatus.STORE_FAILED, rr.status)
        assertEquals(ConfigReason.STORE_FAILED, rr.reason)
        store.ignoreWrites = false
        store.putInt(AndroidConfigDefaults.FILE, "candidate_shown_max", 2)
        AndroidConfigRows.reset(store, shownDesc, snap)
        store.putInt(AndroidConfigDefaults.FILE, "candidate_shown_max", 5)
        // reset_all resets every value row and live-applies each one
        store.putInt(AndroidConfigDefaults.FILE, "candidate_shown_max", 6)
        store.putString(AndroidConfigDefaults.FILE, "commit_behavior", "syllable")
        store.putString(AndroidConfigDefaults.FILE, "layout_hangul", "dubeolsik")
        val resetDesc = FrontendConfig.descriptor(ConfigIds.RESET_ALL)!!
        val applied = ArrayList<String>()
        ev = AndroidConfigRows.apply(store, resetDesc, 0, null, snap) { id, _, _ -> applied.add(id) }
        assertEquals(ConfigStatus.OK, ev.status)
        assertEquals(2, AndroidConfigStore.read(store, ConfigIds.CANDIDATE_SHOWN_MAX,
            FrontendConfig.TYPE_INT).intValue)
        assertEquals("word", AndroidConfigStore.read(store, ConfigIds.COMMIT_UNIT,
            FrontendConfig.TYPE_STRING).strValue)
        assertEquals(AndroidConfigDefaults.defaultString(ConfigIds.HANGUL_LAYOUT),
            AndroidConfigStore.read(store, ConfigIds.HANGUL_LAYOUT,
                FrontendConfig.TYPE_STRING).strValue)
        assertTrue(applied.contains(ConfigIds.COMMIT_UNIT))
        assertTrue(applied.contains(ConfigIds.HANGUL_LAYOUT))
        assertTrue(applied.contains(ConfigIds.CANDIDATE_SHOWN_MAX))
        assertTrue(applied.contains(ConfigIds.RESET_ALL))
    }

    @Test
    fun liveLayoutApplyPreservesTwoSlotPairAndCandidateOptions() {
        val ctx = HunminNativeBridge.nativeCtxNew(dataDir.absolutePath)
        assumeTrue("ctx unavailable", ctx != 0L)
        val opts = CandidateDisplayOptions(shownMax = 4, hasListMax = true, listMax = 12,
            showExact = 1, minMarginMilli = 300, guardDist0 = 0,
            guardSuppressValid = 1, editRadius = 0)
        try {
            /* Initial pair + moded layout changes: Hangul change keeps the
             * Latin slot and a two-slot pair; Latin change updates both the
             * pair's Latin slot and the one-slot Latin adapter. */
            val initial = HunminInputMethodService.buildEnginePair(
                ctx, "dubeolsik", "us-qwerty", "syllable", opts)
            try {
                assertTrue("pair must be usable", initial.isUsable)
                assertTrue("pair owns the language action (FE7)", initial.ownsLanguageAction)
                assertEquals("syllable", initial.configuredCommitBehavior())
                assertEquals("dubeolsik", initial.activeLayoutId())
                assertTrue("pair starts Hangul", initial.isHangulLanguage())
                assertTrue(initial.toggleLanguage(null))
                assertFalse("toggle switches to Latin slot", initial.isHangulLanguage())
                assertEquals("us-qwerty", initial.activeLayoutId())
                assertTrue(initial.toggleLanguage(null))
                assertEquals("dubeolsik", initial.activeLayoutId())

                /* Hangul layout change: new pair keeps Latin slot and is still
                 * two-slot; Latin mode follow-up works with the old Latin id. */
                val hangulChanged = HunminInputMethodService.buildEnginePair(
                    ctx, "sin3-p2", "us-qwerty", "syllable", opts)
                try {
                    assertTrue(hangulChanged.ownsLanguageAction)
                    assertEquals("sin3-p2", hangulChanged.activeLayoutId())
                    assertTrue(hangulChanged.toggleLanguage(null))
                    assertEquals("us-qwerty", hangulChanged.activeLayoutId())
                    assertTrue(hangulChanged.toggleLanguage(null))
                    assertEquals("sin3-p2", hangulChanged.activeLayoutId())
                    val l = hangulChanged.layerHandle()
                    assertEquals(4, HunminNativeBridge.nativeLayerGetOption(l, "candidate_shown_max")!![0])
                    assertEquals(12, HunminNativeBridge.nativeLayerGetOption(l, "candidate_max")!![0])
                    assertEquals(1, HunminNativeBridge.nativeLayerGetOption(l, "candidate_show_exact")!![0])
                    assertEquals(300, HunminNativeBridge.nativeLayerGetOption(l, "candidate_min_margin_milli")!![0])
                    assertEquals(0, HunminNativeBridge.nativeLayerGetOption(l, "candidate_guard_dist0")!![0])
                    assertEquals(1, HunminNativeBridge.nativeLayerGetOption(l, "candidate_guard_suppress_valid")!![0])
                    assertEquals(0, HunminNativeBridge.nativeLayerGetOption(l, "candidate_edit_radius")!![0])
                } finally {
                    hangulChanged.close()
                }

                /* Latin layout change: pair's Latin slot is the new layout,
                 * and the rebuilt one-slot Latin adapter targets the new id. */
                val latinChangedPair = HunminInputMethodService.buildEnginePair(
                    ctx, "dubeolsik", "dvorak", "syllable", opts)
                val latinChangedOne = HunminInputMethodService.buildLatinEngine(
                    ctx, "dvorak", "syllable", opts)
                try {
                    assertTrue(latinChangedPair.ownsLanguageAction)
                    assertTrue(latinChangedPair.toggleLanguage(null))
                    assertEquals("dvorak", latinChangedPair.activeLayoutId())
                    assertTrue(latinChangedOne.isUsable)
                    assertFalse(latinChangedOne.ownsLanguageAction)
                    assertEquals("dvorak", latinChangedOne.activeLayoutId())
                    assertEquals("syllable", latinChangedOne.configuredCommitBehavior())
                } finally {
                    latinChangedPair.close()
                    latinChangedOne.close()
                }
            } finally {
                initial.close()
            }
        } finally {
            HunminNativeBridge.nativeCtxFree(ctx)
        }
    }

    @Test
    fun keyRowsUseStoredGrammarAndSpecialModsEncodeRoundTrip() {
        val store = MapConfigStore()
        val snap = ConfigSnapshot(candidateStatus = 0, voiceCapability = 2,
            keypadFeaturePresent = true)
        val desc = FrontendConfig.descriptor(ConfigIds.SPECIAL_AUTOSWITCH_MOD)!!
        var ev = AndroidConfigRows.apply(store, desc, 0, "alt", snap)
        assertEquals(ConfigStatus.OK, ev.status)
        assertEquals("alt", AndroidConfigStore.read(store, ConfigIds.SPECIAL_AUTOSWITCH_MOD,
            FrontendConfig.TYPE_ENUM).strValue)
        // invalid grammar refused
        ev = AndroidConfigRows.apply(store, desc, 0, "hyper", snap)
        assertEquals(ConfigStatus.INVALID, ev.status)
        assertEquals("alt", AndroidConfigStore.read(store, ConfigIds.SPECIAL_AUTOSWITCH_MOD,
            FrontendConfig.TYPE_ENUM).strValue)
        // binding grammar: invalid stored key rejected by host validator
        val hanjaDesc = FrontendConfig.descriptor(ConfigIds.HANJA_KEY)!!
        ev = AndroidConfigRows.apply(store, hanjaDesc, 0, "not-a-binding", snap)
        assertEquals(ConfigStatus.REFUSED, ev.status)
        ev = AndroidConfigRows.apply(store, hanjaDesc, 0, "v1:212:0", snap)
        assertEquals(ConfigStatus.OK, ev.status)
        // reset clears the stored override back to default
        assertTrue(AndroidConfigRows.reset(store, desc, snap))
        assertEquals("", AndroidConfigStore.read(store, ConfigIds.SPECIAL_AUTOSWITCH_MOD,
            FrontendConfig.TYPE_ENUM).strValue)
    }
}
