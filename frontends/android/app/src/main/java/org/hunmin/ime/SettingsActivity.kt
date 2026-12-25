/*
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * SettingsActivity — surface B of ReqMode13 and the system IME settings entry.
 *
 * #498/FE26: both this screen and OverlayActivity render the SAME shared row
 * list (AndroidConfigRows, driven by the shared C option evaluator). Offline
 * it builds a local engine context to answer installed-data/layout/capability
 * questions; only genuinely live host state is unknown. Writes go through the
 * shared evaluator/store path and the live service when connected.
 */
package org.hunmin.ime

import android.graphics.Typeface
import android.os.Bundle
import android.view.ViewGroup
import android.widget.LinearLayout
import android.widget.ScrollView
import android.widget.TextView
import androidx.appcompat.app.AppCompatActivity

class SettingsActivity : AppCompatActivity() {
    private var container: LinearLayout? = null

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        val palette = HudTheme.of(this)
        val root = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(dp(18), dp(16), dp(18), dp(20))
        }
        root.addView(TextView(this).apply {
            text = getString(R.string.settings_title)
            textSize = 22f
            setTypeface(Typeface.DEFAULT_BOLD)
            setTextColor(palette.textPrimary)
        })
        root.addView(TextView(this).apply {
            text = "모든 설정은 공유 옵션 모델로 평가되며, 불가능한 조합은 이유와 함께 사용할 수 없습니다."
            textSize = 12f
            setTextColor(palette.textSecondary)
            setPadding(0, dp(6), 0, dp(8))
        })
        container = LinearLayout(this).apply { orientation = LinearLayout.VERTICAL }
        root.addView(container)
        setContentView(ScrollView(this).apply { addView(root) })
        render()
    }

    override fun onResume() {
        super.onResume()
        render()
    }

    private fun render() {
        val target = container ?: return
        target.removeAllViews()
        val palette = HudTheme.of(this)
        val info = AndroidConfigUi.contextInfo(this, ImeSettings.connected)
        val rows = AndroidConfigRows.buildRows(info.store, info.snapshot, liveValues = info.liveValues)
        val descriptors = FrontendConfig.androidDescriptors().associateBy { it.id }
        AndroidConfigUi.renderRows(this, target, rows, palette) { row ->
            val desc = descriptors[row.id] ?: return@renderRows
            AndroidConfigUi.openRowEditor(this, desc, row, info, palette) { render() }
        }
    }

    private fun dp(v: Int): Int = (v * resources.displayMetrics.density).toInt()
}
