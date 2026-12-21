/*
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * SuggestionRecordSettingsUi — the opt-in toggle and reset rows for the FE25
 * suggestion record (#463 §5.4). Compiled only when HUNMIN_SUGGESTION_RECORD is
 * ON, so default APKs contain neither these labels nor this class. Every
 * action goes through ImeSettings, whose service implementation enqueues the
 * FIFO setEnabled/reset commands with a captured event time; with no connected
 * service the same preference/reset files are touched directly.
 */
package org.hunmin.ime

import android.content.Context

internal object SuggestionRecordSettingsUi {
    fun rows(context: Context, refresh: () -> Unit): List<SuggestionRecordSettingRow> {
        val connected = ImeSettings.connected
        val on = if (connected) ImeSettings.offerRecordEnabled()
        else context.getSharedPreferences(HunminPrefs.FILE, Context.MODE_PRIVATE)
            .getBoolean(HunminPrefs.SUGGESTION_RECORD_ENABLED, false)
        return listOf(
            SuggestionRecordSettingRow(
                title = "입력 제안 기록",
                badge = if (on) "켜짐" else "꺼짐",
                enabled = true,
                onClick = {
                    if (connected) {
                        ImeSettings.onOfferRecordEnabledChosen(!on)
                    } else {
                        context.getSharedPreferences(HunminPrefs.FILE, Context.MODE_PRIVATE)
                            .edit()
                            .putBoolean(HunminPrefs.SUGGESTION_RECORD_ENABLED, !on)
                            .apply()
                    }
                    refresh()
                },
            ),
            SuggestionRecordSettingRow(
                title = "입력 제안 기록 지우기",
                badge = "초기화",
                enabled = true,
                onClick = {
                    if (connected) ImeSettings.resetOfferRecord()
                    else resetSuggestionRecordFiles(context.filesDir)
                    refresh()
                },
            ),
        )
    }
}
