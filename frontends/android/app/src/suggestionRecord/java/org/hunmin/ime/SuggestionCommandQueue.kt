/*
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * SuggestionCommandQueue - the shared writer-side FIFO/round-handle/epoch contract
 * of docs/DESIGN-SUGGESTION-RECORD.md §467.2. The service owns one single-thread
 * executor; round handles and every FIFO command are stamped with the
 * synchronous service_epoch before any I/O, so a tap queued before or behind
 * its WriteRound resolves in FIFO order without reading a clock. Boundary
 * commands (Reset/SetEnabled(false)) advance executor_epoch and normal
 * commands -- including WriteRound -- run only on the matching epoch.
 */
package org.hunmin.ime

import java.util.concurrent.Executor
import java.util.concurrent.Executors

@Suppress("UNUSED_PARAMETER")
internal class SuggestionCommandQueue(
    private val writer: SuggestionRecordWriter,
    private val executor: Executor = Executors.newSingleThreadExecutor(),
) {
    @Volatile var serviceEpoch: ULong = 1uL
        private set
    @Volatile var executorEpoch: ULong = 1uL
        private set
    @Volatile var staleIgnored: Int = 0
        private set
    @Volatile var failedCommands: Int = 0
        private set
    @Volatile var localEnabled: Boolean = writer.enabled
        private set

    private data class Cmd(
        val epoch: ULong,
        val boundaryNewEpoch: ULong?,
        val action: () -> Unit,
    )

    private fun submit(cmd: Cmd) {
        executor.execute {
            if (cmd.boundaryNewEpoch != null) {
                if (cmd.boundaryNewEpoch == executorEpoch + 1uL) {
                    executorEpoch = cmd.boundaryNewEpoch
                    cmd.action()
                } else {
                    staleIgnored++
                }
            } else if (cmd.epoch == executorEpoch) {
                cmd.action()
            } else {
                staleIgnored++
            }
        }
    }

    private fun runWriteRound(
        handle: RoundHandle, inputs: List<SuggestionInput>, wallMs: ULong, epoch: ULong,
    ) {
        if (handle.failed) { failedCommands++; return }
        for ((i, inp) in inputs.withIndex()) {
            val r = writer.write(inp.copy(sid = handle.sid, rk = i, on = inputs.size),
                handle.suggestionUs, wallMs)
            if (!r.ok || r.seq == 0uL || r.epoch != handle.epoch || r.epoch != epoch) {
                handle.failed = true
                failedCommands++
                return
            }
            handle.seqs[i] = r.seq.toLong()
        }
    }

    fun suggestionRound(
        sid: ULong, suggestionUs: ULong, wallMs: ULong, inputs: List<SuggestionInput>,
    ): RoundHandle? {
        if (!localEnabled) return null
        val h = RoundHandle(sid, suggestionUs, serviceEpoch, inputs.size)
        val epoch = serviceEpoch
        submit(Cmd(epoch, null, { runWriteRound(h, inputs, wallMs, epoch) }))
        return h
    }

    private fun handleUsable(h: RoundHandle, epoch: ULong): Boolean {
        if (h.failed || h.epoch != epoch) {
            failedCommands++
            return false
        }
        return true
    }

    fun select(handle: RoundHandle, rk: Int, sdMs: ULong?, eventUs: ULong): Boolean {
        if (!localEnabled) return false
        val epoch = serviceEpoch
        submit(Cmd(epoch, null, {
            if (handleUsable(handle, epoch) && rk in 0 until handle.on) {
                val seq = handle.seqs[rk]
                if (seq <= 0L) failedCommands++
                else writer.select(seq.toULong(), sdMs, eventUs)
            } else failedCommands++
        }))
        return true
    }

    fun settle(
        handle: RoundHandle, rk: Int, outcome: String, dtMs: ULong,
        sdMs: ULong?, finalWord: String?,
    ): Boolean {
        if (!localEnabled) return false
        val epoch = serviceEpoch
        submit(Cmd(epoch, null, {
            if (handleUsable(handle, epoch) && rk in 0 until handle.on) {
                val seq = handle.seqs[rk]
                if (seq <= 0L) failedCommands++
                else writer.settle(seq.toULong(), outcome, dtMs, sdMs, finalWord)
            } else failedCommands++
        }))
        return true
    }

    /** One tap event (#463 §4/§5.3): select then roundBoundary in one FIFO
     *  command, with the same service-captured tapUs so dt == sd. */
    fun tap(handle: RoundHandle, rk: Int, tapUs: ULong): Boolean {
        if (!localEnabled) return false
        val epoch = serviceEpoch
        submit(Cmd(epoch, null, {
            if (handleUsable(handle, epoch) && rk in 0 until handle.on) {
                val seq = handle.seqs[rk]
                if (seq <= 0L) failedCommands++
                else {
                    writer.select(seq.toULong(), null, tapUs)
                    writer.roundBoundary(null, tapUs)
                }
            } else failedCommands++
        }))
        return true
    }

    fun roundBoundary(handle: RoundHandle, finalWord: String?, eventUs: ULong): Boolean {
        if (!localEnabled) return false
        val epoch = serviceEpoch
        submit(Cmd(epoch, null, {
            if (handleUsable(handle, epoch)) writer.roundBoundary(finalWord, eventUs)
            else failedCommands++
        }))
        return true
    }

    fun setSecureField(value: Boolean, eventUs: ULong) {
        val epoch = serviceEpoch
        submit(Cmd(epoch, null, { writer.setSecureField(value, eventUs) }))
    }

    fun secureField(value: Boolean, eventUs: ULong) = setSecureField(value, eventUs)

    /** Mode switch (#463 §5.3): settle this handle's rows mode-switched at
     *  eventUs (dt derived from the handle's offer time). */
    fun modeSwitched(handle: RoundHandle, eventUs: ULong) {
        if (!localEnabled) return
        val epoch = serviceEpoch
        submit(Cmd(epoch, null, {
            if (handleUsable(handle, epoch)) {
                for (seq in handle.seqs) {
                    if (seq <= 0L) continue
                    val dt = if (eventUs >= handle.suggestionUs)
                        (eventUs - handle.suggestionUs) / 1000uL else 0uL
                    writer.settle(seq.toULong(), "mode-switched", dt, null, null)
                }
            }
        }))
    }

    /** Finish-input (#463 §5.3): settle pending unselected unknown at eventUs,
     *  then ingest, in FIFO order behind every earlier command. */
    fun finishInput(eventUs: ULong) {
        val epoch = serviceEpoch
        submit(Cmd(epoch, null, {
            writer.roundBoundary(null, eventUs)
            writer.ingest(writer.ingestSink)
        }))
    }

    fun setEnabled(value: Boolean, eventUs: ULong) {
        if (value) {
            localEnabled = true
            val epoch = serviceEpoch
            submit(Cmd(epoch, null, { writer.setEnabled(true, eventUs) }))
            return
        }
        if (!localEnabled) return
        localEnabled = false
        serviceEpoch++
        if (serviceEpoch == 0uL) serviceEpoch = 1uL
        val ne = serviceEpoch
        submit(Cmd(ne, ne, { writer.setEnabled(false, eventUs) }))
    }

    fun reset(eventUs: ULong) {
        serviceEpoch++
        if (serviceEpoch == 0uL) serviceEpoch = 1uL
        val ne = serviceEpoch
        submit(Cmd(ne, ne, { writer.reset(eventUs) }))
    }

    fun ingest(eventUs: ULong) {
        val epoch = serviceEpoch
        submit(Cmd(epoch, null, { writer.ingest(writer.ingestSink) }))
    }

    fun timerTick(eventUs: ULong) {
        val epoch = serviceEpoch
        submit(Cmd(epoch, null, { writer.ingest(writer.ingestSink) }))
    }

    fun shutdown(eventUs: ULong) {
        val epoch = serviceEpoch
        submit(Cmd(epoch, null, { writer.shutdown(eventUs) }))
    }

    /** Shutdown and join the owned single-thread executor (#463 §5.3/§3.2). */
    fun shutdownAndJoin(eventUs: ULong) {
        val epoch = serviceEpoch
        val svc = executor as? java.util.concurrent.ExecutorService
        submit(Cmd(epoch, null, { writer.shutdown(eventUs) }))
        if (svc != null) {
            svc.shutdown()
            var interrupted = false
            while (true) {
                try {
                    if (svc.isTerminated ||
                        svc.awaitTermination(100, java.util.concurrent.TimeUnit.MILLISECONDS)
                    ) break
                } catch (_: InterruptedException) {
                    interrupted = true
                }
            }
            if (interrupted) Thread.currentThread().interrupt()
        }
    }

    /* Test hooks for stale-epoch commands and FIFO order; never used by the
     * service path (the service always stamps the synchronous epoch above). */
    internal fun enqueueWriteRoundForTest(
        handle: RoundHandle, inputs: List<SuggestionInput>, suggestionUs: ULong,
        wallMs: ULong, epoch: ULong,
    ) {
        submit(Cmd(epoch, null, { runWriteRound(handle, inputs, wallMs, epoch) }))
    }

    internal fun enqueueNormalForTest(epoch: ULong, action: () -> Unit) {
        submit(Cmd(epoch, null, action))
    }

    internal fun enqueueBoundaryForTest(newEpoch: ULong, action: () -> Unit) {
        submit(Cmd(newEpoch, newEpoch, action))
    }
}
