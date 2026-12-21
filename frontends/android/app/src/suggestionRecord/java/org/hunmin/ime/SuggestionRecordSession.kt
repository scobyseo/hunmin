/*
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * SuggestionRecordSession — the flag-gated implementation of the service-facing
 * SuggestionRecordIntegration (#463 §5.1/§5.4): one writer, one FIFO queue and
 * one single-thread executor owned by the session. The generated wiring
 * constructs this only when HUNMIN_SUGGESTION_RECORD is ON; default builds
 * carry neither this class nor its markers.
 */
package org.hunmin.ime

import java.io.File
import java.util.concurrent.Callable
import java.util.concurrent.Executors

internal class SuggestionRecordSession(
    private val dir: File,
    enabled: Boolean,
    private val installIngestSink: Boolean = true,
) : SuggestionRecordIntegration {
    private val writer = SuggestionRecordWriter(dir, false)
    private val queue = SuggestionCommandQueue(writer)
    private var closed = false
    private val ingestExecutor = Executors.newSingleThreadExecutor()
    private val ingestHandle = LongArray(1)
    private var ingestModel = ""

    private val ingestSink: (List<SuggestionRecord>) -> Boolean = { records ->
        val task = Callable<Boolean> {
            val model = ingestModelVersion(records)
            if (model.isEmpty()) return@Callable false
            if (ingestHandle[0] != 0L && ingestModel != model) {
                SuggestionIngestJni.free(ingestHandle[0])
                ingestHandle[0] = 0L
            }
            if (ingestHandle[0] == 0L) {
                val key = writer.keyForIngest() ?: return@Callable false
                try {
                    ingestHandle[0] = SuggestionIngestJni.open(dir.absolutePath, model, key)
                } finally {
                    key.fill(0)
                }
                if (ingestHandle[0] == 0L) return@Callable false
                if (SuggestionIngestJni.load(ingestHandle[0], System.currentTimeMillis().toULong()) < 0)
                    return@Callable false
                ingestModel = model
            }
            if (SuggestionIngestJni.round(ingestHandle[0], records.toTypedArray()) != 0)
                return@Callable false
            SuggestionIngestJni.commit(ingestHandle[0], System.currentTimeMillis().toULong()) == 0
        }
        try {
            ingestExecutor.submit(task).get()
        } catch (e: Exception) {
            false
        }
    }

    init {
        if (installIngestSink) writer.setSink(ingestSink)
        if (enabled) {
            TraceSession.begin()
            queue.setEnabled(true, TraceSession.nowUs().coerceAtLeast(0L).toULong())
        }
    }

    override fun offerRound(round: CandidateOfferRound, offerUs: ULong, wallMs: ULong): RoundHandle? {
        if (closed) return null
        val mapped = SuggestionMapping.mapRound(round)
        if (mapped.diagnostics.isNotEmpty()) {
            android.util.Log.w("HunminSuggestion", "FE25 mapping: ${mapped.diagnostics.joinToString("; ")}")
        }
        if (mapped.inputs.isEmpty()) return null
        return queue.suggestionRound(round.sid, offerUs, wallMs, mapped.inputs)
    }

    override fun tap(handle: RoundHandle, rk: Int, tapUs: ULong) {
        queue.tap(handle, rk, tapUs)
    }

    override fun select(handle: RoundHandle, rk: Int, sdMs: ULong?, eventUs: ULong): Boolean =
        queue.select(handle, rk, sdMs, eventUs)

    override fun roundBoundary(handle: RoundHandle, finalWord: String?, eventUs: ULong): Boolean =
        queue.roundBoundary(handle, finalWord, eventUs)

    override fun modeSwitched(handle: RoundHandle, eventUs: ULong) =
        queue.modeSwitched(handle, eventUs)

    override fun setSecureField(secure: Boolean, eventUs: ULong) =
        queue.setSecureField(secure, eventUs)

    override fun finishInput(eventUs: ULong) = queue.finishInput(eventUs)

    override fun setEnabled(on: Boolean, eventUs: ULong) {
        if (on) {
            TraceSession.begin()
            queue.setEnabled(true, eventUs)
        } else {
            queue.setEnabled(false, eventUs)
        }
    }

    override fun ingest(eventUs: ULong) = queue.ingest(eventUs)

    override fun timerTick(eventUs: ULong) = queue.timerTick(eventUs)

    override fun reset(eventUs: ULong) = queue.reset(eventUs)

    override fun shutdown(eventUs: ULong) {
        if (closed) return
        closed = true
        queue.shutdownAndJoin(eventUs)
        if (installIngestSink) {
            try {
                ingestExecutor.submit {
                    if (ingestHandle[0] != 0L) {
                        SuggestionIngestJni.free(ingestHandle[0])
                        ingestHandle[0] = 0L
                    }
                }.get()
            } catch (_: Exception) {}
        }
        ingestExecutor.shutdown()
        var interrupted = false
        while (true) {
            try {
                if (ingestExecutor.isTerminated ||
                    ingestExecutor.awaitTermination(100, java.util.concurrent.TimeUnit.MILLISECONDS)
                ) break
            } catch (_: InterruptedException) {
                interrupted = true
            }
        }
        if (interrupted) Thread.currentThread().interrupt()
    }
}

/** Flag-only reset for the settings screen when no service/writer is connected
 *  (#463 §5.4): deletes the same files the writer owns, with no live writer. */
internal object SuggestionRecordFiles {
    fun reset(dir: File): Boolean {
        if (!dir.exists()) return true
        dir.listFiles()?.forEach { f ->
            val n = f.name
            if (n == SuggestionRecordWriter.KEY_FILE || n.startsWith("${SuggestionRecordWriter.KEY_FILE}.tmp") ||
                n == SuggestionRecordWriter.RING_FILE ||
                n == SuggestionRecordWriter.STATE_A || n == SuggestionRecordWriter.STATE_B) {
                f.delete()
            }
        }
        return true
    }
}
