/*
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * SuggestionRecordSession - flag-gated writer/executor/native-handle wiring for
 * FE25 ingest (docs/DESIGN-SUGGESTION-RECORD.md FE25-INGEST-SINK /
 * FE25-INGEST-FRONTEND-CONTRACT / #468). One writer, one FIFO executor and one
 * native ingest handle; sink callbacks run synchronously on the executor
 * (never a nested submission), the main thread detaches layers before the
 * executor frees the handle and the vault retires the key.
 */
package org.hunmin.ime

import java.io.File
import java.util.Collections
import java.util.concurrent.Executors

internal class SuggestionRecordSession(
    private val dir: File,
    enabled: Boolean,
) : SuggestionRecordIntegration {

    private val writer = SuggestionRecordWriter(dir, false)
    private val executor = Executors.newSingleThreadExecutor()
    private val handleLock = Any()
    private var nativeHandle: Long = 0L
    private var handleModel: String? = null
    private val layers: MutableSet<Long> = Collections.synchronizedSet(HashSet())

    private fun nowMs(): ULong = System.currentTimeMillis().toULong()
    private fun nowUs(): ULong = try {
        TraceSession.nowUs().coerceAtLeast(0L).toULong()
    } catch (_: Exception) { 0UL }

    private fun ensureHandle(model: String? = null): Long = synchronized(handleLock) {
        if (nativeHandle == 0L) {
            val base = model ?: writer.lastBaseModel
            nativeHandle = SuggestionIngestJni.open(
                dir.absolutePath, base, writer.vault,
            )
            handleModel = base
        }
        nativeHandle
    }

    private fun freeHandle() = synchronized(handleLock) {
        if (nativeHandle != 0L) {
            SuggestionIngestJni.free(nativeHandle)
            nativeHandle = 0L
            handleModel = null
        }
    }

    private val nativeSink = object : SuggestionIngestSink {
        override fun begin(): Int {
            val h = ensureHandle(writer.lastBaseModel)
            if (h == 0L) return SuggestionIngestResult.RETRY
            return SuggestionIngestJni.begin(h)
        }
        override fun round(records: List<SuggestionRecord>): Int {
            val h = ensureHandle(writer.lastBaseModel)
            if (h == 0L) return SuggestionIngestResult.RETRY
            return SuggestionIngestJni.round(h, records.toTypedArray())
        }
        override fun finish(): Int {
            val h = ensureHandle(writer.lastBaseModel)
            if (h == 0L) return SuggestionIngestResult.RETRY
            return SuggestionIngestJni.finish(h, nowMs())
        }
        override fun flush(): Int {
            val h = ensureHandle(writer.lastBaseModel)
            if (h == 0L) return SuggestionIngestResult.RETRY
            return SuggestionIngestJni.flushState(h, nowMs())
        }
    }

    private val queue = SuggestionCommandQueue(
        writer, executor,
        afterReset = { freeHandle() },
        afterDisable = { freeHandle() },
        afterShutdown = { freeHandle() },
    )

    init {
        writer.setSink(nativeSink)
        if (enabled) queue.setEnabled(true, nowUs())
    }

    /** Detach every attached layer on the calling (main) thread first. */
    private fun detachAllLayers() {
        val copy = synchronized(layers) { layers.toList() }
        for (l in copy) {
            val h = synchronized(handleLock) { nativeHandle }
            if (h != 0L) SuggestionIngestJni.detachLayer(h, l)
        }
        layers.clear()
    }

    override fun setSecureField(secure: Boolean) { writer.setSecureField(secure, nowUs()) }
    override fun setSecureField(secure: Boolean, eventUs: ULong) { queue.setSecureField(secure, eventUs) }
    override fun ingest() { queue.ingest(nowUs()) }
    override fun ingest(eventUs: ULong) = queue.ingest(eventUs)
    override fun timerTick() { queue.timerTick(nowUs()) }
    override fun timerTick(eventUs: ULong) = queue.timerTick(eventUs)
    override fun flush() { queue.flush(nowUs()) }
    override fun flush(eventUs: ULong) = queue.flush(eventUs)
    override fun finishInput(eventUs: ULong) = queue.finishInput(eventUs)
    override fun modeSwitched(eventUs: ULong) = queue.ingest(eventUs)
    override fun modeSwitched(handle: RoundHandle, eventUs: ULong) =
        queue.modeSwitched(handle, eventUs)

    override fun setEnabled(enabled: Boolean) {
        if (!enabled) detachAllLayers()
        queue.setEnabled(enabled, nowUs())
    }
    override fun setEnabled(enabled: Boolean, eventUs: ULong) {
        if (!enabled) detachAllLayers()
        queue.setEnabled(enabled, eventUs)
    }

    override fun reset() {
        detachAllLayers()
        queue.reset(nowUs())
    }
    override fun reset(eventUs: ULong) {
        detachAllLayers()
        queue.reset(eventUs)
    }

    override fun shutdown() {
        detachAllLayers()
        if (queue.shutdownAndJoin(nowUs())) executor.shutdown()
    }
    override fun shutdown(eventUs: ULong) {
        detachAllLayers()
        if (queue.shutdownAndJoin(eventUs)) executor.shutdown()
    }

    /* --- #468 shared-wiring surfaces consumed by #461-#463 adapters --- */
    override fun ingestHandle(): Long = ensureHandle(writer.lastBaseModel)
    override fun prepareLayout(layout: String): Int {
        val h = ensureHandle(writer.lastBaseModel)
        return if (h == 0L) SuggestionIngestResult.RETRY
        else SuggestionIngestJni.prepareLayout(h, layout)
    }
    override fun liveKey(layout: String, keyCode: Int): Int {
        val h = synchronized(handleLock) { nativeHandle }
        if (h == 0L) return SuggestionIngestResult.OK
        return SuggestionIngestJni.liveKey(h, layout, keyCode)
    }
    override fun attachLayer(layer: Long): Int {
        val h = ensureHandle(writer.lastBaseModel)
        if (h == 0L) return SuggestionIngestResult.RETRY
        val rc = SuggestionIngestJni.attachLayer(h, layer)
        if (rc == 0) layers.add(layer)
        return rc
    }
    override fun detachLayer(layer: Long) {
        layers.remove(layer)
        val h = synchronized(handleLock) { nativeHandle }
        if (h != 0L) SuggestionIngestJni.detachLayer(h, layer)
    }

    override fun suggestionRound(
        sid: ULong, suggestionUs: ULong, wallMs: ULong, inputs: List<SuggestionInput>,
    ): RoundHandle? = queue.suggestionRound(sid, suggestionUs, wallMs, inputs)
    override fun select(handle: RoundHandle, rk: Int, sdMs: ULong?, eventUs: ULong): Boolean =
        queue.select(handle, rk, sdMs, eventUs)
    override fun settle(
        handle: RoundHandle, rk: Int, outcome: String, dtMs: ULong,
        sdMs: ULong?, finalWord: String?,
    ): Boolean = queue.settle(handle, rk, outcome, dtMs, sdMs, finalWord)
    override fun roundBoundary(handle: RoundHandle, finalWord: String?, eventUs: ULong): Boolean =
        queue.roundBoundary(handle, finalWord, eventUs)
    override fun tap(handle: RoundHandle, rk: Int, tapUs: ULong) =
        queue.tap(handle, rk, tapUs)
}
