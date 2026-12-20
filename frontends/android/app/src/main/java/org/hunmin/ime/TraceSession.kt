/*
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * TraceSession — the identity and the clock the two Android sinks share (KP27).
 *
 * WHY IT EXISTS. `e3.trace` (the engine sink, HunminTraceRecorder) and
 * `ui.trace` (UiTraceRecorder) describe one session from two surfaces: the key
 * path and the on-screen decisions. Until KP27 each wrote its own meta line and
 * its own clock origin, so a reader could not say which on-screen press
 * belonged to which physical session, and no time could be attributed across
 * the two (measured 2026-12-04: 107 of 1,142 presses, 9.4 %, could not be
 * paired with an engine answer at all).
 *
 * WHAT IS SHARED, AND WHY `started` IS THE ID. One wall clock, generated once
 * when the sinks open, so both metas carry the SAME value — and that value IS
 * the session id. The personal-key dialect already has it: `started`, "the
 * wall clock at the log's first line" (docs/trace-spec.md). Sharing that field
 * needs no new field in a contract four frontends share; a separate `session`
 * field would be a format change for every producer, not only for the one
 * platform that has two sinks. The monotonic origin is shared too: `t` on a ui
 * record and `t` on an engine event are milliseconds from the same instant, so
 * one reader can interleave the two files.
 *
 * LIFECYCLE. The caller that opens the sinks calls [begin]; the caller that
 * closes them calls [end]. A service restart resumes the same session (the
 * process survived and the sinks re-open with `resumed: true`); a fresh enable
 * after a disable starts a new one. Each recorder also begins a session on its
 * own, so a standalone sink (tier E1, tier E3 with no ui sink) still has a
 * clock — which is what makes the two callers below a convenience rather than
 * a correctness requirement.
 */
package org.hunmin.ime

import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale
import java.util.TimeZone

object TraceSession {

    /** Monotonic origin of the session; -1 while closed. */
    @Volatile private var originNanos: Long = -1L

    /** The `started` value both metas carry; also the session id. */
    @Volatile private var started: String = ""

    /**
     * Begin the session, or join the one already open. Returns the session id —
     * the `started` value the two meta lines both carry.
     *
     * Synchronized because the two sinks are opened from the service path and
     * from the broadcast path, and a session with two ids would be worse than
     * no id at all.
     */
    @Synchronized
    fun begin(): String {
        if (originNanos < 0L) {
            originNanos = System.nanoTime()
            started = SimpleDateFormat("yyyy-MM-dd'T'HH:mm:ss'Z'", Locale.US).apply {
                timeZone = TimeZone.getTimeZone("UTC")
            }.format(Date())
        }
        return started
    }

    /** Close the session; the next [begin] starts a new one. */
    @Synchronized
    fun end() {
        originNanos = -1L
        started = ""
    }

    /** The session id for a meta line, beginning the session if none is open. */
    fun id(): String = begin()

    /**
     * Milliseconds since the session opened, monotonic — the `t` field. -1 when
     * no session is open, in which case the field is omitted rather than faked.
     */
    fun nowMs(): Long {
        val origin = originNanos
        return if (origin < 0L) -1L else (System.nanoTime() - origin) / 1_000_000
    }

    /** Microseconds since the session opened (the suggestion record's 64-bit
     *  monotonic origin; floor-divided to ms where a record needs ms). */
    fun nowUs(): Long {
        val origin = originNanos
        return if (origin < 0L) -1L else (System.nanoTime() - origin) / 1_000
    }
}
