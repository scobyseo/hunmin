/*
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * SuggestionIngestJni - external declarations for the flagged JNI ingest wrappers
 * in hunmin-jni.c (HUNMIN_SUGGESTION_RECORD=ON only). Compiled only into the
 * opt-in suggestionRecord source set, so default builds contain no ingest class.
 */
package org.hunmin.ime

internal fun ingestModelVersion(records: List<SuggestionRecord>): String =
    records.firstOrNull()?.mv ?: ""

internal object SuggestionIngestJni {
    @JvmStatic external fun nativeSuggestionIngestOpen(
        dir: String, model: String?, key: ByteArray,
    ): Long
    @JvmStatic external fun nativeSuggestionIngestLoad(handle: Long, nowWallMs: Long): Int
    @JvmStatic external fun nativeSuggestionIngestRound(handle: Long, records: Array<SuggestionRecord>): Int
    @JvmStatic external fun nativeSuggestionIngestCommit(handle: Long, nowWallMs: Long): Int
    @JvmStatic external fun nativeSuggestionIngestConsumedSeq(handle: Long): Long
    @JvmStatic external fun nativeSuggestionIngestFree(handle: Long)
    @JvmStatic external fun nativeSuggestionIngestAttachLayer(handle: Long, layer: Long): Int
    @JvmStatic external fun nativeSuggestionIngestDetachLayer(handle: Long, layer: Long)

    fun open(dir: String, model: String?, key: ByteArray): Long =
        nativeSuggestionIngestOpen(dir, model, key)
    fun load(handle: Long, nowWallMs: ULong): Int =
        nativeSuggestionIngestLoad(handle, nowWallMs.toLong())
    fun round(handle: Long, records: Array<SuggestionRecord>): Int =
        nativeSuggestionIngestRound(handle, records)
    fun commit(handle: Long, nowWallMs: ULong): Int =
        nativeSuggestionIngestCommit(handle, nowWallMs.toLong())
    fun consumedSeq(handle: Long): ULong =
        nativeSuggestionIngestConsumedSeq(handle).toULong()
    fun free(handle: Long) = nativeSuggestionIngestFree(handle)
    fun attachLayer(handle: Long, layer: Long): Int =
        nativeSuggestionIngestAttachLayer(handle, layer)
    fun detachLayer(handle: Long, layer: Long) =
        nativeSuggestionIngestDetachLayer(handle, layer)
}
