/*
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * OfferIngestJni - external declarations for the flagged JNI ingest wrappers
 * in hunmin-jni.c (HUNMIN_OFFER_RECORD=ON only). Compiled only into the
 * opt-in offerRecord source set, so default builds contain no ingest class.
 */
package org.hunmin.ime

internal fun ingestModelVersion(records: List<OfferRecord>): String =
    records.firstOrNull()?.mv ?: ""

internal object OfferIngestJni {
    @JvmStatic external fun nativeOfferIngestOpen(
        dir: String, model: String?, key: ByteArray,
    ): Long
    @JvmStatic external fun nativeOfferIngestLoad(handle: Long, nowWallMs: Long): Int
    @JvmStatic external fun nativeOfferIngestRound(handle: Long, records: Array<OfferRecord>): Int
    @JvmStatic external fun nativeOfferIngestCommit(handle: Long, nowWallMs: Long): Int
    @JvmStatic external fun nativeOfferIngestConsumedSeq(handle: Long): Long
    @JvmStatic external fun nativeOfferIngestFree(handle: Long)
    @JvmStatic external fun nativeOfferIngestAttachLayer(handle: Long, layer: Long): Int
    @JvmStatic external fun nativeOfferIngestDetachLayer(handle: Long, layer: Long)

    fun open(dir: String, model: String?, key: ByteArray): Long =
        nativeOfferIngestOpen(dir, model, key)
    fun load(handle: Long, nowWallMs: ULong): Int =
        nativeOfferIngestLoad(handle, nowWallMs.toLong())
    fun round(handle: Long, records: Array<OfferRecord>): Int =
        nativeOfferIngestRound(handle, records)
    fun commit(handle: Long, nowWallMs: ULong): Int =
        nativeOfferIngestCommit(handle, nowWallMs.toLong())
    fun consumedSeq(handle: Long): ULong =
        nativeOfferIngestConsumedSeq(handle).toULong()
    fun free(handle: Long) = nativeOfferIngestFree(handle)
    fun attachLayer(handle: Long, layer: Long): Int =
        nativeOfferIngestAttachLayer(handle, layer)
    fun detachLayer(handle: Long, layer: Long) =
        nativeOfferIngestDetachLayer(handle, layer)
}
