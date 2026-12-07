/*
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * HunminTraceRecorder — the shipped IME's key trace sink, for tier E3.
 *
 * WHY THIS IS IN THE SHIPPED APP AND NOT ONLY IN A TEST BUILD. docs/TESTING.md
 * tier E3 says every manual session on a physical keyboard records a tier-C
 * trace "so device quirks become regression data". That is only true if the IME
 * a person is holding can produce one. A sink that existed only in a test build
 * would capture a different adapter than the one that shipped, which is the
 * mistake docs/DESIGN-FRONTEND.md Part B §3 already records once for fcitx5.
 *
 * OFF UNLESS TURNED ON. Inert unless [enable] is called, which tier E3 does
 * explicitly. A released IME does not write files, and the cost when off is one
 * Boolean check per keystroke.
 *
 * The format is docs/trace-spec.md, the Android dialect: one
 * `{"in": {"keycode": N, "mods": M}, ...}` object per event, `meta` first. `mods`
 * is the platform bitfield verbatim -- including CapsLock as
 * META_CAPS_LOCK_ON -- because "an adapter that cannot see CapsLock cannot be
 * tested for it, and that is the point of the tier".
 */
package org.hunmin.ime

import android.util.Log
import java.io.File

object HunminTraceRecorder {

    private const val TAG = "HunminTraceRecorder"

    @Volatile private var sink: File? = null

    /** True while writing. Read on every key, so it must stay a field read. */
    @Volatile private var open = false

    /** Free-form label tying this session to a checklist step. */
    @Volatile var caseLabel: String = "manual"

    /* The clock and the session id are NOT this sink's (KP27): `TraceSession`
     * owns one wall clock (`started`, the session id both Android sinks carry)
     * and one monotonic origin (`t`), so a ui record and an engine event are on
     * the same timeline. A second origin here is exactly what made the two
     * files unpairable (measured 2026-12-04). */

    /* The meta line is written LAZILY, on the first event -- the shape every
     * C/C++ session has (frontends/common/trace/trace_session.c). Android has
     * two ways in: the service resolves the layout slots, and the tier E3
     * broadcast opens the file before the service has. An eager meta line wrote
     * the BROADCAST's guess instead of the engine's answer, so a device capture
     * measured 2026-12-05 carried no `latin_layout` at all. The service now sets
     * the ids between enable() and the first key (#374). */
    @Volatile private var pendingPlatform: String = "android"
    @Volatile private var pendingLayout: String? = null
    @Volatile private var pendingLatinLayout: String? = null
    @Volatile private var pendingData: String? = null
    @Volatile private var pendingAppend: Boolean = false
    @Volatile private var metaWritten: Boolean = false

    /** Both slots the SERVICE resolved, so a capture that switched languages is
     *  replayable. Called after enable(), before the first key. */
    fun setLayouts(hangul: String?, latin: String?) {
        pendingLayout = hangul
        pendingLatinLayout = latin
    }

    /** Optional provenance: the tier A case this replays. */
    @Volatile var source: String = ""

    /**
     * Start writing to [file]; a no-op when null or unwritable.
     *
     * Tracing must never be the reason an IME misbehaves, so every failure here
     * ends with tracing off rather than an exception.
     */
    fun enable(file: File?, layout: String?, platform: String = "android",
               append: Boolean = false, data: String? = null, latinLayout: String? = null) {
        disable()
        if (file == null) return
        try {
            file.parentFile?.mkdirs()
            /* append=true is the RESUMED case (#312 evaluation): the IME
             * service is killed and recreated often, and a truncating re-open
             * threw away the session so far (measured: 21 hours of a day's
             * typing lost when the sink closed with the service). A resumed
             * trace keeps the earlier lines and marks the seam. */
            if (!append) file.writeText("")
            sink = file
            open = true
            pendingPlatform = platform
            /* The layout slots belong to the ENGINE: the service resolves them
             * and calls setLayouts(). An enable() with no ids (the tier E3
             * broadcast has no engine) must not wipe them -- measured
             * 2026-12-05: the broadcast's enable() cleared the ids the service
             * had just set, and the capture carried no layout at all. */
            if (layout != null) pendingLayout = layout
            if (latinLayout != null) pendingLatinLayout = latinLayout
            pendingData = data
            pendingAppend = append
            metaWritten = false
        } catch (e: Exception) {
            Log.w(TAG, "cannot open a trace at $file; continuing without it", e)
            disable()
        }
    }

    /**
     * The meta line, once, on the first event (docs/trace-spec.md, issue #374).
     *
     * It is NOT written by [enable]: the layout slots belong to the engine --
     * the service resolves them against what this build can open -- and the
     * tier E3 broadcast opens the file before the service has answered. Writing
     * it eagerly put the broadcast's guess on line 1 and left `latin_layout`
     * out of a measured device capture (2026-12-05). The field set and its
     * order are the dialect's, one table for every frontend:
     *   platform, layout, latin_layout, data, case, dialect, started, engine,
     *   source, resumed
     * A field that is unknown is OMITTED, not written empty: an absent value is
     * honest. `started` comes from `TraceSession`, so the ui sink's meta names
     * the same session and the same origin (KP27) — a resumed segment keeps
     * the id, and `resumed: true` marks the seam.
     */
    private fun writeMeta() {
        if (!open || metaWritten) return
        metaWritten = true
        val started = TraceSession.begin()
        /* Copied to locals: the pending fields are @Volatile, so the compiler
         * cannot smart-cast them across the null checks. */
        val layout = pendingLayout
        val latin = pendingLatinLayout
        val data = pendingData
        val fields = mutableListOf(""""platform": ${quote(pendingPlatform)}""")
        /* Both slots (maintainer ruling 2026-12-05): `mode` says which one
         * produced each key, so a capture that switched languages needs both. */
        if (!layout.isNullOrEmpty()) fields += """"layout": ${quote(layout)}"""
        if (!latin.isNullOrEmpty()) fields += """"latin_layout": ${quote(latin)}"""
        if (!data.isNullOrEmpty()) fields += """"data": ${quote(data)}"""
        fields += """"case": ${quote(caseLabel)}"""
        fields += """"dialect": "personal-key""""
        fields += """"started": ${quote(started)}"""
        fields += """"engine": ${quote(HunminBuildId.VALUE)}"""
        if (source.isNotEmpty()) fields += """"source": ${quote(source)}"""
        if (pendingAppend) fields += """"resumed": true"""
        write("""{"meta": {""" + fields.joinToString(", ") + "}}")
    }

    fun disable() {
        open = false
        sink = null
        metaWritten = false
        /* The layout slots survive: they are what the engine resolved, not what
         * this log opened with. */
        pendingData = null
    }

    val isEnabled: Boolean get() = open

    /**
     * One event: the native key, what the adapter made of it, and what the
     * client received.
     *
     * [consumed] is the adapter's decision, not the engine's: a key the engine
     * declined and the frontend passed through is the interesting case on a
     * device whose keyboard delivers keys X11 never would.
     *
     * Every field is escaped. The trace is JSON, and a key that produced a quote
     * or a backslash -- a symbol tier, or a literal like `"=a"` -- would
     * otherwise produce a file no runner can parse, i.e. the trace would be
     * silently lost exactly when a device quirk produced one.
     */
    fun event(
        base: Int,
        shift: Int,
        mods: Int,
        id: Int,
        engineChar: Char?,
        commit: String,
        preedit: String,
        consumed: Boolean,
        judged: String? = null,
        mode: String? = null,
    ) {
        if (!open) return
        writeMeta()
        val parts = mutableListOf<String>()
        parts += """"in": {"base": $base, "shift": $shift, "mods": $mods, "id": $id}"""
        /* `char` only when the adapter chose one: the C/C++ writer OMITS the
         * field otherwise, and one spelling is the contract's (issue #374). A
         * JSON `null` here was a fourth shape of the same absence. */
        if (engineChar != null) parts += """"char": ${quote(engineChar.toString())}"""
        parts += """"commit": ${quote(commit)}"""
        parts += """"preedit": ${quote(preedit)}"""
        /* The engine's judgement for this key and the layer's language AFTER
         * it (docs/trace-spec.md): with `commit` alone a log cannot tell a
         * person typing Latin from the engine rewriting the word. */
        if (judged != null) parts += """"judged": ${quote(judged)}"""
        if (mode != null) parts += """"mode": ${quote(mode)}"""
        /* Milliseconds since the session opened (TraceSession's origin, shared
         * with the ui sink): "noticed and stopped" is only visible with a
         * clock, and a time is only comparable when the other surface counts
         * from the same instant (KP27). */
        val t = TraceSession.nowMs()
        if (t >= 0L) parts += """"t": $t"""
        parts += """"consumed": $consumed"""
        write("{" + parts.joinToString(", ") + "}")
    }

    fun close() = disable()

    private fun write(line: String) {
        val f = sink ?: return
        try {
            f.appendText(line + "\n")
        } catch (e: Exception) {
            // A failing trace must not take the IME down; stop trying instead.
            Log.w(TAG, "trace write failed; disabling", e)
            disable()
        }
    }

    /** A JSON string literal, quotes included -- the one place a value is quoted. */
    private fun quote(s: String): String = "\u0022" + escape(s) + "\u0022"

    /** JSON string escaping, for the text fields. Shared with [UiTraceRecorder]. */
    internal fun escape(s: String): String {
        val sb = StringBuilder(s.length + 8)
        for (c in s) {
            when (c) {
                '"' -> sb.append("\\\"")
                '\\' -> sb.append("\\\\")
                '\n' -> sb.append("\\n")
                '\r' -> sb.append("\\r")
                '\t' -> sb.append("\\t")
                else ->
                    if (c < ' ' || c == '\u2028' || c == '\u2029') {
                        sb.append(String.format("\\u%04x", c.code))
                    } else {
                        sb.append(c)
                    }
            }
        }
        return sb.toString()
    }
}
