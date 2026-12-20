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
}
