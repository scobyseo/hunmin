/*
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * EditorSessionStore — the pure editor-session retention decisions for FE23
 * (FE23, issue #518). No Android types here: tier E1 drives
 * the same store the service uses.
 *
 * A temporary app/window switch must preserve the same editor's composing
 * state (composition, BackSpace snapshot history, candidate/context state) and
 * keep input in another app isolated. A different editor gets a fresh session
 * while the original remains retained for a later return. Explicit teardown
 * and bounded eviction return the sessions the caller must close exactly once.
 */
package org.hunmin.ime

/** Stable identity for one host editor. Android gives no document id (I9);
 *  this is the EditorInfo surface the framework exposes. Two editors that
 *  share every field here are indistinguishable at this layer. */
internal data class EditorKey(
    val packageName: String,
    val fieldId: Int,
    val inputType: Int,
    val imeOptions: Int,
) {
    companion object {
        fun of(
            packageName: String?,
            fieldId: Int,
            inputType: Int,
            imeOptions: Int,
        ): EditorKey = EditorKey(packageName ?: "", fieldId, inputType, imeOptions)
    }
}

internal enum class StartInputAction { KEEP_ACTIVE, RESTORE_RETAINED, NEW_EDITOR }

internal data class StartInputDecision<S>(
    val action: StartInputAction,
    val session: S,
    val retired: List<S>,
)

/**
 * Bounded editor-session retention.
 *
 * - `restarting=true` with an active session keeps that exact session
 *   (AOSP same-editor restart; no onFinishInput preceded it).
 * - `restarting=false` parks the current session under its key (unless it is
 *   a non-restarting replacement of the same key or `discardActive` is set for
 *   secure teardown, which retire it) and either restores a retained session
 *   for the new key or creates a fresh one.
 * - `finishInput()` parks the active session for a possible return; it does
 *   not close it. `finishInput(retain = false)` discards it instead and
 *   returns it for closing (secure-field reset / teardown).
 * - `closeAll()` returns every live session exactly once for teardown.
 */
internal class EditorSessionStore<S>(
    private val maxRetained: Int = DEFAULT_MAX_RETAINED,
) {
    companion object {
        const val DEFAULT_MAX_RETAINED = 4
    }

    private val retained = LinkedHashMap<EditorKey, S>()

    var active: S? = null
        private set
    var activeKey: EditorKey? = null
        private set

    val retainedCount: Int get() = retained.size
    fun retainedKeys(): List<EditorKey> = retained.keys.toList()

    /** Read a parked session without removing it (FE23 identity gate). */
    fun peekRetained(key: EditorKey): S? = retained[key]

    /** Remove and return a parked session the caller must close exactly once. */
    fun discardRetained(key: EditorKey): S? = retained.remove(key)

    fun startInput(
        key: EditorKey,
        restarting: Boolean = false,
        discardActive: Boolean = false,
        create: () -> S,
    ): StartInputDecision<S> {
        val retired = ArrayList<S>()
        if (restarting && active != null) {
            // AOSP restarts the same live editor, sometimes with a changed
            // EditorInfo tuple (e.g. a password visibility toggle changes
            // inputType). Keep the live session and adopt the new key, but if a
            // parked session already exists under that key it is a stale alias
            // for a different editor: retire it instead of leaving two sessions
            // reachable through one key (the next finishInput would otherwise
            // overwrite and leak the displaced session).
            if (activeKey != key) {
                retained.remove(key)?.let { retired.add(it) }
            }
            activeKey = key
            return StartInputDecision(StartInputAction.KEEP_ACTIVE, active!!, retired)
        }

        val old = active
        val oldKey = activeKey
        active = null
        activeKey = null
        if (old != null) {
            if (!restarting && oldKey == key) {
                // A non-restarting start on the same key is a new session, not
                // the retained one; the old active session is replaced.
                retired.add(old)
            } else if (discardActive) {
                // FE23 secure-field reset / explicit teardown: discard the old
                // session instead of parking it.
                retired.add(old)
            } else if (oldKey != null) {
                retained[oldKey] = old
            } else {
                retired.add(old)
            }
        }

        val restored = retained.remove(key)
        trimToCapacity(retired)
        val session = restored ?: create()
        active = session
        activeKey = key
        return StartInputDecision(
            if (restored != null) StartInputAction.RESTORE_RETAINED else StartInputAction.NEW_EDITOR,
            session,
            retired,
        )
    }

    /**
     * Park the active session for a possible return (FE23 retention), or with
     * [retain] false discard it without parking (FE23 secure-field reset /
     * explicit teardown: preserved state is discarded, never restored).
     * Returns the sessions the caller must close exactly once.
     */
    fun finishInput(retain: Boolean = true): List<S> {
        val retired = ArrayList<S>()
        val old = active
        val oldKey = activeKey
        active = null
        activeKey = null
        if (old != null) {
            when {
                !retain -> retired.add(old)
                oldKey != null -> retained[oldKey] = old
                else -> retired.add(old)
            }
        }
        trimToCapacity(retired)
        return retired
    }

    /** Every live/retained session, cleared from the store. */
    fun closeAll(): List<S> {
        val all = ArrayList<S>()
        active?.let { all.add(it) }
        all.addAll(retained.values)
        active = null
        activeKey = null
        retained.clear()
        return all
    }

    private fun trimToCapacity(retired: MutableList<S>) {
        if (maxRetained < 0) return
        while (retained.size > maxRetained) {
            val eldest = retained.entries.iterator().next()
            retired.add(eldest.value)
            retained.remove(eldest.key)
        }
    }
}
