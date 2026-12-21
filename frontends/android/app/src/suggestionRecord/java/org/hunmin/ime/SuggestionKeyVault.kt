/*
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * SuggestionKeyVault - the one owner of the Android suggestion key bytes
 * (FE25-INGEST-KEY-LIFECYCLE / #468). It holds the 32-byte key behind a
 * generation-stamped guard; readers acquire a transient copied lease and must
 * release it, which zeroizes the transient bytes and unlocks. install/retire
 * mutate under the write guard and advance generation; the writer uses the
 * vault instead of keeping a raw key field.
 */
package org.hunmin.ime

import java.util.concurrent.locks.ReentrantLock
import kotlin.concurrent.withLock

class SuggestionKeyVault {
    /** Transient borrowed copy; release() zeroizes key and unlocks the guard. */
    class Lease internal constructor(
        @JvmField val key: ByteArray,
        @JvmField val generation: Long,
    )

    private val guard = ReentrantLock()
    private var key: ByteArray? = null
    private var generation: Long = 1L

    @Volatile private var retired: Boolean = false

    /** Take the shared guard and return a transient copy of the key. */
    fun acquire(): Lease? {
        guard.lock()
        val k = key
        if (k == null || retired) {
            guard.unlock()
            return null
        }
        return Lease(k.copyOf(), generation)
    }

    /** Zeroize the transient lease copy and release the shared guard. */
    fun release(lease: Lease?) {
        if (lease == null) return
        SuggestionRecordWriter.zeroize(lease.key)
        if (guard.isHeldByCurrentThread) guard.unlock()
    }

    fun hasKey(): Boolean = guard.withLock { key != null && !retired }

    fun currentGeneration(): Long = guard.withLock { generation }

    /** Install/create/rotate the key under the write guard. */
    fun install(bytes: ByteArray) {
        require(bytes.size == SuggestionRecordWriter.KEY_BYTES) { "key must be 32 bytes" }
        guard.withLock {
            val old = key
            if (old == null || !old.contentEquals(bytes)) {
                old?.let { SuggestionRecordWriter.zeroize(it) }
                key = bytes.copyOf()
                bumpGenerationLocked()
            }
            retired = false
        }
    }

    /** Retire the key: zeroize stored bytes, clear, and advance generation. */
    fun retire() {
        guard.withLock {
            key?.let { SuggestionRecordWriter.zeroize(it) }
            key = null
            retired = true
            bumpGenerationLocked()
        }
    }

    private fun bumpGenerationLocked() {
        generation += 1L
        if (generation == 0L) generation = 1L
    }

    fun keyIdBytes(): ByteArray? {
        val lease = acquire() ?: return null
        try {
            return SuggestionRecordWriter.keyIdBytes(lease.key)
        } finally {
            release(lease)
        }
    }
}
