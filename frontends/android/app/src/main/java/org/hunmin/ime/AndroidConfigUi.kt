/*
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * AndroidConfigUi — the one renderer/editor for the shared Android config row
 * list used by both OverlayActivity and SettingsActivity (#498/FE26).
 */
package org.hunmin.ime

import android.Manifest
import android.content.Context
import android.content.pm.PackageManager
import android.graphics.Typeface
import android.speech.SpeechRecognizer
import android.text.InputType
import android.view.View
import android.view.ViewGroup
import android.widget.EditText
import android.widget.LinearLayout
import android.widget.TextView
import android.widget.Toast
import androidx.appcompat.app.AlertDialog
import androidx.appcompat.app.AppCompatActivity
import android.content.res.Configuration

internal object AndroidConfigUi {
    data class ContextInfo(
        val snapshot: ConfigSnapshot,
        val store: ConfigStore,
        val liveValues: Map<String, String> = emptyMap(),
    )

    fun voiceCapability(context: Context): Int {
        if (!SpeechRecognizer.isRecognitionAvailable(context)) return 0
        val granted = context.checkSelfPermission(Manifest.permission.RECORD_AUDIO) ==
            PackageManager.PERMISSION_GRANTED
        return if (granted) 1 else 2 // ungranted is prompt-on-use, not unavailable
    }

    fun keypadVisible(context: Context): Boolean =
        context.resources.configuration.hardKeyboardHidden !=
            Configuration.HARDKEYBOARDHIDDEN_NO

    fun contextInfo(context: Context, liveConnected: Boolean): ContextInfo {
        val store = PrefsConfigStore(context)
        val dir = HunminDataInstaller.install(context)
        var ctx = 0L
        if (dir != null) ctx = HunminNativeBridge.nativeCtxNew(dir.absolutePath)
        val liveValues = LinkedHashMap<String, String>()
        if (liveConnected) {
            for (d in FrontendConfig.androidDescriptors()) {
                ImeSettings.liveConfigValue(d.id)?.let { liveValues[d.id] = it }
            }
        }
        val liveAutoStatus = if (liveConnected && ImeSettings.autoSwitchValue() != null)
            ImeSettings.autoSwitchDataStatus() else null
        val snap = if (ctx != 0L) {
            AndroidConfigRows.snapshotFromCtx(
                ctx, store,
                selectionSurface = false,
                voiceCapability = voiceCapability(context),
                keypadVisible = keypadVisible(context),
                liveHostStateKnown = liveConnected,
                autoswitchStatusOverride = liveAutoStatus,
            ).also { HunminNativeBridge.nativeCtxFree(ctx) }
        } else {
            ConfigSnapshot(
                voiceCapability = voiceCapability(context),
                keypadVisible = keypadVisible(context),
                liveHostStateKnown = liveConnected,
                recordBuild = HunminSuggestionBuildFlag.ENABLED,
                autoswitchStatus = liveAutoStatus ?: AutoSwitchSettings.DATA_ERROR,
            )
        }
        return ContextInfo(snap, store, liveValues)
    }

    fun renderRows(
        activity: AppCompatActivity,
        container: LinearLayout,
        rows: List<AndroidConfigRow>,
        palette: HudTheme.Colors,
        onSelect: (AndroidConfigRow) -> Unit,
    ) {
        val dp = { v: Int -> (v * activity.resources.displayMetrics.density).toInt() }
        rows.forEachIndexed { index, item ->
            val row = LinearLayout(activity).apply {
                orientation = LinearLayout.HORIZONTAL
                gravity = android.view.Gravity.CENTER_VERTICAL
                minimumHeight = dp(44)
                setPadding(dp(8), dp(4), dp(8), dp(4))
                isClickable = item.enabled
                if (item.enabled) setOnClickListener { onSelect(item) }
            }
            val texts = LinearLayout(activity).apply {
                orientation = LinearLayout.VERTICAL
                layoutParams = LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f)
            }
            texts.addView(TextView(activity).apply {
                text = item.title
                textSize = 15f
                setTypeface(Typeface.DEFAULT_BOLD)
                setTextColor(if (item.enabled) palette.textPrimary else palette.textSecondary)
            })
            val why = listOf(item.reason, item.note).filter { it.isNotEmpty() }
            if (why.isNotEmpty()) {
                texts.addView(TextView(activity).apply {
                    text = why.joinToString(" · ")
                    textSize = 11f
                    setTextColor(palette.textSecondary)
                })
            }
            val badge = TextView(activity).apply {
                text = item.badge
                textSize = 13f
                setTypeface(Typeface.MONOSPACE, Typeface.BOLD)
                setTextColor(if (item.enabled) palette.accent else palette.textSecondary)
                setPadding(dp(8), dp(4), dp(8), dp(4))
            }
            row.addView(texts)
            row.addView(badge)
            container.addView(row)
            if (index < rows.lastIndex) {
                container.addView(View(activity).apply {
                    setBackgroundColor(palette.divider)
                    layoutParams = LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, dp(1))
                })
            }
        }
    }

    private fun stringChoices(id: String, snapshot: ConfigSnapshot): List<Pair<String, String>>? =
        when (id) {
            ConfigIds.HANGUL_LAYOUT -> snapshot.hangulLayouts.map { it to it }
            ConfigIds.LATIN_LAYOUT -> snapshot.latinLayouts.map { it to it }
            ConfigIds.COMMIT_UNIT -> listOf("word" to "단어 단위", "syllable" to "음절 단위")
            ConfigIds.TOOLBAR_STYLE -> listOf("one_line" to "한줄 모드", "two_line" to "두줄 모드")
            ConfigIds.KEYPAD_DELETE_UNIT -> listOf("key" to "키", "syllable" to "음절",
                "word" to "단어", "all" to "전체")
            ConfigIds.SPECIAL_AUTOSWITCH_MOD, ConfigIds.SPECIAL_VOICE_MOD ->
                listOf("" to "엔진 기본", "ctrl" to "Ctrl", "alt" to "Alt",
                    "shift" to "Shift", "ctrl+alt" to "Ctrl+Alt", "super" to "Win")
            else -> null
        }

    private fun intChoices(id: String): List<Int>? = when (id) {
        ConfigIds.CANDIDATE_SHOWN_MAX -> (1..8).toList()
        ConfigIds.CANDIDATE_MAX -> (1..16).toList()
        ConfigIds.CANDIDATE_MIN_MARGIN_MILLI -> listOf(0, 500, 1000, 2000, 5000)
        ConfigIds.KEYPAD_EDGE_MARGIN -> listOf(0, 1, 2, 3, 5, 8)
        ConfigIds.KEYPAD_LONG_PRESS_TIMEOUT -> listOf(100, 150, 200, 300, 400, 500)
        else -> null
    }

    fun openRowEditor(
        activity: AppCompatActivity,
        descriptor: OptionDescriptor,
        row: AndroidConfigRow,
        info: ContextInfo,
        palette: HudTheme.Colors,
        onChanged: () -> Unit,
    ) {
        val id = row.id
        val liveApply: (String, Int, String) -> Unit = { rid, iv, sv ->
            if (rid == ConfigIds.SUGGESTION_RECORD_RESET && !ImeSettings.connected) {
                resetSuggestionRecordFiles(activity.filesDir)
            } else {
                ImeSettings.onConfigRowChosen(rid, iv, sv)
            }
        }
        val commit: (Int, String?) -> Unit = { newInt, newStr ->
            val ev = AndroidConfigRows.apply(info.store, descriptor, newInt, newStr,
                info.snapshot, liveApply)
            if (!ev.accepted || ev.status == ConfigStatus.STORE_FAILED) {
                Toast.makeText(activity,
                    "저장하지 못했습니다: " + AndroidConfigRows.reasonText(ev.reason),
                    Toast.LENGTH_SHORT).show()
            }
            onChanged()
        }
        val reset: () -> Unit = {
            val rev = AndroidConfigRows.resetResult(info.store, descriptor,
                info.snapshot, liveApply)
            if (rev.status == ConfigStatus.STORE_FAILED) {
                Toast.makeText(activity,
                    "초기화하지 못했습니다: " + AndroidConfigRows.reasonText(rev.reason),
                    Toast.LENGTH_SHORT).show()
            }
            onChanged()
        }

        if (descriptor.kind == FrontendConfig.KIND_ACTION) {
            AlertDialog.Builder(activity)
                .setTitle(row.title)
                .setMessage(if (id == ConfigIds.RESET_ALL)
                    "모든 설정을 기본값으로 되돌릴까요?" else "실행할까요?")
                .setPositiveButton("실행") { _, _ -> commit(0, null) }
                .setNegativeButton("취소", null)
                .show()
            return
        }
        val choices = stringChoices(id, info.snapshot)
        if (choices != null) {
            val labels = choices.map { it.second }.toTypedArray()
            val current = if (descriptor.type == FrontendConfig.TYPE_STRING ||
                descriptor.type == FrontendConfig.TYPE_ENUM ||
                descriptor.type == FrontendConfig.TYPE_KEYLIST) row.strValue
            else row.intValue.toString()
            val checked = choices.indexOfFirst { it.first == current }
            AlertDialog.Builder(activity)
                .setTitle(row.title)
                .setSingleChoiceItems(labels, checked) { d, which ->
                    d.dismiss()
                    commit(0, choices[which].first)
                }
                .setNeutralButton("기본값") { _, _ -> reset() }
                .setNegativeButton("취소", null)
                .show()
            return
        }
        if (descriptor.type == FrontendConfig.TYPE_BOOL) {
            commit(if (row.intValue == 1) 0 else 1, null)
            return
        }
        val ints = intChoices(id)
        if (ints != null) {
            val labels = ints.map { v ->
                when (id) {
                    ConfigIds.CANDIDATE_MIN_MARGIN_MILLI -> "$v ms"
                    ConfigIds.KEYPAD_EDGE_MARGIN -> "$v%"
                    ConfigIds.KEYPAD_LONG_PRESS_TIMEOUT -> "${v}ms"
                    else -> v.toString()
                }
            }.toTypedArray()
            ExplainDialog(activity, row.title, labels,
                ints.indexOf(row.intValue),
                onPick = { which -> commit(ints[which], null) },
                onReset = reset)
            return
        }
        if (descriptor.type == FrontendConfig.TYPE_INT) {
            val edit = EditText(activity).apply {
                inputType = InputType.TYPE_CLASS_NUMBER or InputType.TYPE_NUMBER_FLAG_SIGNED
                setText(row.intValue.toString())
            }
            AlertDialog.Builder(activity)
                .setTitle(row.title)
                .setView(edit)
                .setPositiveButton("적용") { _, _ ->
                    commit(edit.text.toString().toIntOrNull() ?: row.intValue, null)
                }
                .setNeutralButton("기본값") { _, _ -> reset() }
                .setNegativeButton("취소", null)
                .show()
            return
        }
        // String/key rows: validated v1 binding or empty(default), plus reset.
        val edit = EditText(activity).apply {
            setText(row.strValue)
            hint = "v1:<keyCode>:<mods> (비우면 기본값)"
        }
        AlertDialog.Builder(activity)
            .setTitle(row.title)
            .setView(edit)
            .setPositiveButton("적용") { _, _ -> commit(0, edit.text.toString().trim()) }
            .setNeutralButton("기본값") { _, _ -> reset() }
            .setNegativeButton("취소", null)
            .show()
    }

    private fun ExplainDialog(
        activity: AppCompatActivity,
        title: String,
        labels: Array<String>,
        checked: Int,
        onPick: (Int) -> Unit,
        onReset: () -> Unit,
    ) {
        AlertDialog.Builder(activity)
            .setTitle(title)
            .setSingleChoiceItems(labels, checked) { d, which ->
                d.dismiss()
                onPick(which)
            }
            .setNeutralButton("기본값") { _, _ -> onReset() }
            .setNegativeButton("취소", null)
            .show()
    }

    /** Full shared row list dialog used by OverlayActivity's settings surface. */
    fun showAllRows(
        activity: AppCompatActivity,
        title: String,
        palette: HudTheme.Colors,
        onDismiss: () -> Unit,
    ) {
        val dp = { v: Int -> (v * activity.resources.displayMetrics.density).toInt() }
        val container = LinearLayout(activity).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(dp(14), dp(10), dp(14), dp(10))
        }
        lateinit var dialog: AlertDialog
        fun render() {
            container.removeAllViews()
            val info = contextInfo(activity, ImeSettings.connected)
            val current = AndroidConfigRows.buildRows(info.store, info.snapshot,
                liveValues = info.liveValues)
            val descriptors = FrontendConfig.androidDescriptors().associateBy { it.id }
            renderRows(activity, container, current, palette) { row ->
                val desc = descriptors[row.id] ?: return@renderRows
                openRowEditor(activity, desc, row, info, palette) {
                    dialog.dismiss()
                    showAllRows(activity, title, palette, onDismiss)
                }
            }
        }
        render()
        dialog = AlertDialog.Builder(activity)
            .setTitle(title)
            .setView(android.widget.ScrollView(activity).apply { addView(container) })
            .setNegativeButton("닫기") { _, _ -> onDismiss() }
            .setOnCancelListener { onDismiss() }
            .show()
    }
}
