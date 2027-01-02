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

import java.util.concurrent.CompletableFuture
import java.util.concurrent.Executor
import java.util.concurrent.Executors

internal class SuggestionCommandQueue(
    private val writer: SuggestionRecordWriter,
    private val executor: Executor = Executors.newSingleThreadExecutor(),
    private val afterReset: () -> Unit = {},
    private val afterDisable: () -> Unit = {},
    private val afterShutdown: () -> Unit = {},
) {
    private val ownedExecutor: Executor = executor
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
        val onSkip: (() -> Unit)? = null,
    )

    private fun submit(cmd: Cmd) {
        executor.execute {
            if (cmd.boundaryNewEpoch != null) {
                if (cmd.boundaryNewEpoch == executorEpoch + 1uL) {
                    executorEpoch = cmd.boundaryNewEpoch
                    cmd.action()
                } else {
                    staleIgnored++
                    cmd.onSkip?.invoke()
                }
            } else if (cmd.epoch == executorEpoch) {
                cmd.action()
            } else {
                staleIgnored++
                cmd.onSkip?.invoke()
            }
        }
    }

    private fun runWriteRound(
        handle: RoundHandle, inputs: List<SuggestionInput>, wallMs: ULong, epoch: ULong,
    ) {
        if (handle.failed) { failedCommands++; return }
        for ((i, inp) in inputs.withIndex()) {
            /* FE25 owner-scoped round: one handle/round token per owner, so
             * another editor's pending round is never implicitly settled. */
            val r = writer.write(inp.copy(sid = handle.sid, rk = i, on = inputs.size),
                handle.suggestionUs, wallMs, owner = handle.sid)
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

    fun replaceShownRoundAtV2(
        handle: RoundHandle, newInputs: List<SuggestionInput>, on: Int, eventUs: ULong,
    ): Boolean {
        if (!localEnabled) return false
        val epoch = serviceEpoch
        val done = CompletableFuture<Boolean>()
        try {
            submit(Cmd(epoch, null, {
                var ok = false
                if (handleUsable(handle, epoch)) {
                    ok = writer.replaceShownRoundAtV2(handle, newInputs, on, eventUs)
                    if (!ok) failedCommands++
                } else failedCommands++
                done.complete(ok)
            }, onSkip = { done.complete(false) }))
        } catch (_: Throwable) {
            return false
        }
        return try { done.get() } catch (_: Throwable) { false }
    }

    /** Synchronous single-round write for the pre-publish empty-list mixed
     *  precommit (#339): returns the handle only after all rows wrote in FIFO
     *  order; null on failure/epoch skip (caller aborts fail-closed). */
    fun suggestionRoundSync(
        sid: ULong, suggestionUs: ULong, wallMs: ULong, inputs: List<SuggestionInput>,
    ): RoundHandle? {
        if (!localEnabled || inputs.isEmpty() || inputs.size > 8) return null
        val epoch = serviceEpoch
        val h = RoundHandle(sid, suggestionUs, epoch, inputs.size)
        val done = CompletableFuture<Boolean>()
        try {
            submit(Cmd(epoch, null, {
                runWriteRound(h, inputs, wallMs, epoch)
                val ok = !h.failed && (0 until inputs.size).all { h.seqs[it] != 0L }
                done.complete(ok)
            }, onSkip = { done.complete(false) }))
        } catch (_: Throwable) {
            return null
        }
        val ok = try { done.get() } catch (_: Throwable) { false }
        return if (ok && !h.failed) h else null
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

    fun roundBoundary(handle: RoundHandle, finalWord: String?, eventUs: ULong): Boolean {
        if (!localEnabled) return false
        val epoch = serviceEpoch
        submit(Cmd(epoch, null, {
            if (handleUsable(handle, epoch))
                writer.roundBoundary(finalWord, eventUs, handle.sid)
            else failedCommands++
        }))
        return true
    }

    fun setSecureField(value: Boolean, eventUs: ULong) {
        val epoch = serviceEpoch
        submit(Cmd(epoch, null, { writer.setSecureField(value, eventUs) }))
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
        submit(Cmd(ne, ne, { writer.setEnabled(false, eventUs); afterDisable() }))
    }

    fun reset(eventUs: ULong) {
        serviceEpoch++
        if (serviceEpoch == 0uL) serviceEpoch = 1uL
        val ne = serviceEpoch
        submit(Cmd(ne, ne, { writer.reset(eventUs); afterReset() }))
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
        submit(Cmd(epoch, null, { writer.shutdown(eventUs); afterShutdown() }))
    }

    /** Run the shutdown boundary and wait for it; false on timeout/error/stale. */
    fun shutdownAndJoin(eventUs: ULong): Boolean {
        val epoch = serviceEpoch
        val done = java.util.concurrent.CountDownLatch(1)
        val error = java.util.concurrent.atomic.AtomicReference<Throwable?>()
        submit(Cmd(epoch, null, {
            try {
                writer.shutdown(eventUs)
                afterShutdown()
            } catch (t: Throwable) {
                error.set(t)
            } finally {
                done.countDown()
            }
        }))
        val finished = try {
            done.await(5, java.util.concurrent.TimeUnit.SECONDS)
        } catch (e: InterruptedException) {
            Thread.currentThread().interrupt()
            false
        }
        if (error.get() != null) throw RuntimeException(error.get())
        return finished
    }

    fun modeSwitched(handle: RoundHandle, eventUs: ULong) {
        val epoch = serviceEpoch
        submit(Cmd(epoch, null, {
            if (handleUsable(handle, epoch)) {
                val dt = if (eventUs >= handle.suggestionUs)
                    (eventUs - handle.suggestionUs) / 1000uL else 0uL
                for (seq in handle.seqs) {
                    if (seq > 0L) writer.settle(seq.toULong(), "mode-switched", dt, null, null)
                }
                writer.ingest(writer.ingestSink)
            } else failedCommands++
        }))
    }

    fun finishInput(eventUs: ULong) {
        val epoch = serviceEpoch
        submit(Cmd(epoch, null, {
            writer.finishInput(eventUs)
            writer.ingest(writer.ingestSink)
        }))
    }

    fun flush(eventUs: ULong) {
        val epoch = serviceEpoch
        submit(Cmd(epoch, null, { writer.flushState() }))
    }

    /** One tap event (#463 §4/§5.3): select then roundBoundary in one FIFO
     *  command with the same service-captured tapUs, so dt == sd and the
     *  outcome is kept (never dt=0 via a separate settle). */
    fun tap(handle: RoundHandle, rk: Int, tapUs: ULong): Boolean {
        if (!localEnabled) return false
        val epoch = serviceEpoch
        submit(Cmd(epoch, null, {
            if (handleUsable(handle, epoch) && rk in 0 until handle.on) {
                val seq = handle.seqs[rk]
                if (seq <= 0L) failedCommands++
                else {
                    writer.select(seq.toULong(), null, tapUs)
                    writer.roundBoundary(null, tapUs, handle.sid)
                }
            } else failedCommands++
        }))
        return true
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
