/*
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * SuggestionRecordIntegration — the tiny always-compiled seam between the IME
 * service and the FE25 suggestion-record writer. The writer source set is compiled
 * into the main app only when HUNMIN_SUGGESTION_RECORD is ON; the generated wiring
 * returns either a writer-backed implementation or null, so default builds
 * contain no writer class or marker strings.
 */
package org.hunmin.ime

internal interface SuggestionRecordIntegration {
    fun setSecureField(secure: Boolean)
    fun ingest()
    fun timerTick()
    fun shutdown()
    /* #468 shared wiring surfaces (defaults keep narrow legacy test doubles
     * compiling; the flagged SuggestionRecordSession overrides them). */
    fun setSecureField(secure: Boolean, eventUs: ULong) = setSecureField(secure)
    fun ingest(eventUs: ULong) = ingest()
    fun timerTick(eventUs: ULong) = timerTick()
    fun shutdown(eventUs: ULong) = shutdown()
    fun finishInput(eventUs: ULong) = ingest()
    fun modeSwitched(eventUs: ULong) {}
    fun setEnabled(enabled: Boolean) {
        if (enabled) ingest() else shutdown()
    }
    fun setEnabled(enabled: Boolean, eventUs: ULong) = setEnabled(enabled)
    fun flush() {}
    fun flush(eventUs: ULong) = flush()
    fun reset() = shutdown()
    fun reset(eventUs: ULong) = reset()
}
