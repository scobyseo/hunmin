/*
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * SuggestionIngestJni - external declarations for the flagged JNI ingest wrappers
 * in hunmin-jni.c (HUNMIN_SUGGESTION_RECORD=ON only). Compiled only into the
 * opt-in suggestionRecord source set, so default builds contain no ingest class.
 */
package org.hunmin.ime

internal fun ingestModelVersion(records: List<SuggestionRecord>): String =
    SuggestionModel.baseModelVersion(records.firstOrNull()?.mv ?: "") ?: ""

internal object SuggestionIngestResult {
    const val OK = 0
    const val DROP = 1
    const val DISABLED_NEWER = 2
    const val RETRY = -1
}

/** Shared transactional sink contract (FE25-INGEST-SINK): begin/round/finish/flush. */
internal interface SuggestionIngestSink {
    fun begin(): Int
    fun round(records: List<SuggestionRecord>): Int
    fun finish(): Int
    fun flush(): Int
}

internal object SuggestionIngestJni {
    @JvmStatic external fun nativeSuggestionIngestOpen(
        dir: String, model: String?, vault: SuggestionKeyVault,
    ): Long
    @JvmStatic external fun nativeSuggestionIngestBegin(handle: Long): Int
    @JvmStatic external fun nativeSuggestionIngestFinish(handle: Long, nowWallMs: Long): Int
    @JvmStatic external fun nativeSuggestionIngestLoad(handle: Long, nowWallMs: Long): Int
    @JvmStatic external fun nativeSuggestionIngestRound(handle: Long, records: Array<SuggestionRecord>): Int
    @JvmStatic external fun nativeSuggestionIngestRoundV2(handle: Long, records: Array<SuggestionRecord>): Int
    @JvmStatic external fun nativeSuggestionIngestCommit(handle: Long, nowWallMs: Long): Int
    @JvmStatic external fun nativeSuggestionIngestConsumedSeq(handle: Long): Long
    @JvmStatic external fun nativeSuggestionIngestFree(handle: Long)
    @JvmStatic external fun nativeSuggestionIngestAttachLayer(handle: Long, layer: Long): Int
    @JvmStatic external fun nativeSuggestionIngestDetachLayer(handle: Long, layer: Long)
    @JvmStatic external fun nativeSuggestionIngestPrepareLayout(handle: Long, layout: String): Int
    @JvmStatic external fun nativeSuggestionIngestLiveKey(handle: Long, layout: String, keyCode: Int): Int
    @JvmStatic external fun nativeSuggestionIngestFlushState(handle: Long, nowWallMs: Long): Int

    fun open(dir: String, model: String?, vault: SuggestionKeyVault): Long =
        nativeSuggestionIngestOpen(dir, model, vault)
    fun begin(handle: Long): Int = nativeSuggestionIngestBegin(handle)
    fun finish(handle: Long, nowWallMs: ULong): Int =
        nativeSuggestionIngestFinish(handle, nowWallMs.toLong())
    fun load(handle: Long, nowWallMs: ULong): Int =
        nativeSuggestionIngestLoad(handle, nowWallMs.toLong())
    fun round(handle: Long, records: Array<SuggestionRecord>): Int = when {
        records.all { it.v == 2 } -> roundV2(handle, records)
        records.all { it.v == 1 } -> nativeSuggestionIngestRound(handle, records)
        else -> SuggestionIngestResult.RETRY
    }
    fun roundV2(handle: Long, records: Array<SuggestionRecord>): Int =
        nativeSuggestionIngestRoundV2(handle, records)
    fun commit(handle: Long, nowWallMs: ULong): Int =
        nativeSuggestionIngestCommit(handle, nowWallMs.toLong())
    fun consumedSeq(handle: Long): ULong =
        nativeSuggestionIngestConsumedSeq(handle).toULong()
    fun free(handle: Long) = nativeSuggestionIngestFree(handle)
    fun attachLayer(handle: Long, layer: Long): Int =
        nativeSuggestionIngestAttachLayer(handle, layer)
    fun detachLayer(handle: Long, layer: Long) =
        nativeSuggestionIngestDetachLayer(handle, layer)
    fun prepareLayout(handle: Long, layout: String): Int =
        nativeSuggestionIngestPrepareLayout(handle, layout)
    fun liveKey(handle: Long, layout: String, keyCode: Int): Int =
        nativeSuggestionIngestLiveKey(handle, layout, keyCode)
    fun flushState(handle: Long, nowWallMs: ULong): Int =
        nativeSuggestionIngestFlushState(handle, nowWallMs.toLong())
}
