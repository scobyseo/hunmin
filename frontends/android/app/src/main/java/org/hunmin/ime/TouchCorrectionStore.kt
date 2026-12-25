/*
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * TouchCorrectionStore — Android's app-private persistence for KP28.
 *
 * One SharedPreferences file (the IME's existing HunminPrefs.FILE) holds the
 * schema-versioned aggregate model and the opt-out switch. The model contains
 * only per-key counts and running means; no raw touch point, typed text,
 * candidate or personal identifier is written here. A corrupt/unknown model
 * decodes to the fresh empty model, never a crash before the first key.
 */
package org.hunmin.ime

import android.content.SharedPreferences
import android.util.Log

class TouchCorrectionStore(private val prefs: SharedPreferences) {

    private val state: TouchCorrectionState = TouchCorrectionState(
        enabled = try {
            prefs.getBoolean(HunminPrefs.TOUCH_CORRECTION_ENABLED, true)
        } catch (e: Exception) {
            true
        },
        model = try {
            TouchCorrectionModel.decode(prefs.getString(HunminPrefs.TOUCH_CORRECTION_MODEL, null))
        } catch (e: Exception) {
            Log.w(TAG, "hunmin: touch correction model unreadable; starting fresh", e)
            TouchCorrectionModel()
        },
    )

    fun offset(bucket: String, keyId: String): TouchOffset = state.offset(bucket, keyId)

    /** Record one eligible press sample; persists the aggregate model. */
    fun observe(bucket: String, keyId: String, sample: TouchSample): Boolean {
        val changed = state.observe(bucket, keyId, sample)
        if (changed) persistModel()
        return changed
    }

    fun setEnabled(value: Boolean) {
        if (state.enabled == value) return
        state.setCorrectionEnabled(value)
        try {
            prefs.edit().putBoolean(HunminPrefs.TOUCH_CORRECTION_ENABLED, value).apply()
        } catch (e: Exception) {
            Log.w(TAG, "hunmin: could not persist touch correction opt-out", e)
        }
    }

    fun isEnabled(): Boolean = state.enabled

    fun reset() {
        state.reset()
        try {
            prefs.edit().remove(HunminPrefs.TOUCH_CORRECTION_MODEL).apply()
        } catch (e: Exception) {
            Log.w(TAG, "hunmin: could not clear touch correction model", e)
        }
    }

    private fun persistModel() {
        try {
            prefs.edit()
                .putString(HunminPrefs.TOUCH_CORRECTION_MODEL, state.encode())
                .apply()
        } catch (e: Exception) {
            Log.w(TAG, "hunmin: could not persist touch correction model", e)
        }
    }

    private companion object {
        const val TAG = "TouchCorrectionStore"
    }
}
