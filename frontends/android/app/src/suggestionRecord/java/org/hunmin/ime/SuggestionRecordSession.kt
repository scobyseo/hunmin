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
    private val installIngestSink: Boolean = true,
) : SuggestionRecordIntegration {

    private val writer = SuggestionRecordWriter(dir, false)
    @Volatile private var closed = false
    private val executor = Executors.newSingleThreadExecutor()
    private val handleLock = Any()
    private var nativeHandle: Long = 0L
    private var handleModel: String? = null
    private val layers: MutableSet<Long> = Collections.synchronizedSet(HashSet())

    /* State snapshots anchor decay to wall-clock ms (schema §5), never to a
     * duration; suggestion timing uses TraceSession monotonic microseconds. */
    private fun wallMs(): ULong = System.currentTimeMillis().toULong()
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
            val arr = records.toTypedArray()
            // #482: new rounds are v2; old pending/round v1 stays supported.
            return when {
                records.all { it.v == 2 } -> SuggestionIngestJni.roundV2(h, arr)
                records.all { it.v == 1 } -> SuggestionIngestJni.round(h, arr)
                else -> SuggestionIngestResult.RETRY
            }
        }
        override fun finish(): Int {
            val h = ensureHandle(writer.lastBaseModel)
            if (h == 0L) return SuggestionIngestResult.RETRY
            return SuggestionIngestJni.finish(h, wallMs())
        }
        override fun flush(): Int {
            val h = ensureHandle(writer.lastBaseModel)
            if (h == 0L) return SuggestionIngestResult.RETRY
            return SuggestionIngestJni.flushState(h, wallMs())
        }
    }

    private val queue = SuggestionCommandQueue(
        writer, executor,
        afterReset = { freeHandle() },
        afterDisable = { freeHandle() },
        afterShutdown = { freeHandle() },
    )

    init {
        if (installIngestSink) writer.setSink(nativeSink)
        if (enabled) queue.setEnabled(true, nowUs())
    }

    /** Synchronous #463 offer contract: map the engine round and enqueue the
     *  writer commands immediately, returning its handle before any I/O. */
    override fun offerRound(
        round: CandidateOfferRound, offerUs: ULong, wallMs: ULong,
    ): RoundHandle? {
        if (closed) return null
        val mapped = SuggestionMapping.mapRound(round)
        if (mapped.diagnostics.isNotEmpty()) {
            android.util.Log.w(
                "HunminSuggestion",
                "FE25 mapping: ${mapped.diagnostics.joinToString("; ")}",
            )
        }
        if (mapped.inputs.isEmpty()) return null
        return queue.suggestionRound(round.sid, offerUs, wallMs, mapped.inputs)
    }

    /** Detach every attached layer on the calling (main) thread first. */
    private fun detachAllLayers() {
        val copy = synchronized(layers) { layers.toList() }
        for (l in copy) {
            synchronized(handleLock) {
                val h = nativeHandle
                if (h != 0L) SuggestionIngestJni.detachLayer(h, l)
            }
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

    private fun joinExecutor() {
        executor.shutdown()
        var interrupted = false
        while (true) {
            try {
                if (executor.isTerminated ||
                    executor.awaitTermination(100, java.util.concurrent.TimeUnit.MILLISECONDS)
                ) break
            } catch (_: InterruptedException) {
                interrupted = true
            }
        }
        if (interrupted) Thread.currentThread().interrupt()
    }

    override fun shutdown() {
        if (closed) return
        closed = true
        detachAllLayers()
        queue.shutdownAndJoin(nowUs())
        joinExecutor()
    }
    override fun shutdown(eventUs: ULong) {
        if (closed) return
        closed = true
        detachAllLayers()
        queue.shutdownAndJoin(eventUs)
        joinExecutor()
    }

    /* --- #468 shared-wiring surfaces consumed by #461-#463 adapters --- */
    override fun ingestHandle(): Long = ensureHandle(writer.lastBaseModel)
    override fun baseModelVersion(raw: String): String =
        SuggestionModel.baseModelVersion(raw) ?: ""
    override fun prepareLayout(layout: String): Int = synchronized(handleLock) {
        val h = ensureHandle(writer.lastBaseModel)
        if (h == 0L) SuggestionIngestResult.RETRY
        else SuggestionIngestJni.prepareLayout(h, layout)
    }
    override fun liveKey(layout: String, keyCode: Int): Int = synchronized(handleLock) {
        val h = nativeHandle
        if (h == 0L) SuggestionIngestResult.OK
        else SuggestionIngestJni.liveKey(h, layout, keyCode)
    }
    override fun attachLayer(layer: Long): Int = synchronized(handleLock) {
        val h = ensureHandle(writer.lastBaseModel)
        if (h == 0L) {
            SuggestionIngestResult.RETRY
        } else {
            val rc = SuggestionIngestJni.attachLayer(h, layer)
            if (rc == 0) layers.add(layer)
            rc
        }
    }
    override fun detachLayer(layer: Long) {
        layers.remove(layer)
        synchronized(handleLock) {
            val h = nativeHandle
            if (h != 0L) SuggestionIngestJni.detachLayer(h, layer)
        }
    }

    override fun suggestionRound(
        sid: ULong, suggestionUs: ULong, wallMs: ULong, inputs: List<SuggestionInput>,
    ): RoundHandle? = queue.suggestionRound(sid, suggestionUs, wallMs, inputs)
    override fun replaceShownRoundAtV2(
        handle: RoundHandle, newInputs: List<SuggestionInput>, on: Int, eventUs: ULong,
    ): Boolean = queue.replaceShownRoundAtV2(handle, newInputs, on, eventUs)
    override fun precommitReplaceShownRoundAtV2(
        handle: RoundHandle, round: CandidateOfferRound, eventUs: ULong,
    ): Boolean {
        if (closed) return false
        val mapped = SuggestionMapping.mapRound(round)
        if (mapped.inputs.isEmpty()) return false
        return queue.replaceShownRoundAtV2(
            handle, mapped.inputs, mapped.inputs.size, eventUs,
        )
    }
    override fun precommitNewRoundAtV2(
        round: CandidateOfferRound, offerUs: ULong, wallMs: ULong, eventUs: ULong,
    ): RoundHandle? {
        if (closed) return null
        val mapped = SuggestionMapping.mapRound(round)
        if (mapped.inputs.isEmpty()) return null
        /* lat is the suggestion-to-precommit span, not key-refresh latency. */
        val lat = if (eventUs >= offerUs) eventUs - offerUs else 0uL
        val inputs = mapped.inputs.map { it.copy(lat = lat) }
        return queue.suggestionRoundSync(round.sid, offerUs, wallMs, inputs)
    }
    override fun select(handle: RoundHandle, rk: Int, sdMs: ULong?, eventUs: ULong): Boolean =
        queue.select(handle, rk, sdMs, eventUs)
    override fun settle(
        handle: RoundHandle, rk: Int, outcome: String, dtMs: ULong,
        sdMs: ULong?, finalWord: String?,
    ): Boolean = queue.settle(handle, rk, outcome, dtMs, sdMs, finalWord)
    override fun roundBoundary(handle: RoundHandle, finalWord: String?, eventUs: ULong): Boolean =
        queue.roundBoundary(handle, finalWord, eventUs)
    override fun tap(handle: RoundHandle, rk: Int, tapUs: ULong) {
        queue.tap(handle, rk, tapUs)
    }
}

/** Flag-only reset for the settings screen when no service/writer is connected
 *  (#463 §5.4): deletes the same files the writer owns, with no live writer. */
internal object SuggestionRecordFiles {
    fun reset(dir: File): Boolean {
        if (!dir.exists()) return true
        dir.listFiles()?.forEach { f ->
            val n = f.name
            if (n == SuggestionRecordWriter.KEY_FILE ||
                n.startsWith("${SuggestionRecordWriter.KEY_FILE}.tmp") ||
                n == SuggestionRecordWriter.RING_FILE ||
                n == SuggestionRecordWriter.RING_FILE + ".tmp" ||
                n == SuggestionRecordWriter.STATE_A ||
                n == SuggestionRecordWriter.STATE_B
            ) {
                f.delete()
            }
        }
        return true
    }
}
