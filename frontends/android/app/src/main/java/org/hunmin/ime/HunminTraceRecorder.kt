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

    /** Monotonic start of the session, for the event's `t` field. System.nanoTime
     *  is monotonic and JVM-visible, so the tier E1 unit test can exercise the
     *  field without an Android runtime. -1 until [enable], so a line can never
     *  carry a clock that started before the log did. */
    @Volatile private var startedMs: Long = -1L

    /** Optional provenance: the tier A case this replays. */
    @Volatile var source: String = ""

    /**
     * Start writing to [file]; a no-op when null or unwritable.
     *
     * Tracing must never be the reason an IME misbehaves, so every failure here
     * ends with tracing off rather than an exception.
     */
    fun enable(file: File?, layout: String, platform: String = "android",
               append: Boolean = false, data: String? = null) {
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
            startedMs = System.nanoTime() / 1_000_000
            /* The field set and its order are the dialect's, one table for every
             * frontend (docs/trace-spec.md, issue #374):
             *   platform, layout, data, case, dialect, started, engine,
             *   source, resumed
             * `engine` names the build (HunminBuildId is generated at build
             * time); `started` is the wall clock at the first line, so a log
             * lines up against a session or a journal. A field that is unknown
             * is OMITTED, not written empty: an absent value is honest. */
            val started = java.text.SimpleDateFormat(
                "yyyy-MM-dd'T'HH:mm:ss'Z'", java.util.Locale.US
            ).apply {
                timeZone = java.util.TimeZone.getTimeZone("UTC")
            }.format(java.util.Date())
            val fields = mutableListOf(
                """"platform": ${quote(platform)}""",
                """"layout": ${quote(layout)}""",
            )
            if (!data.isNullOrEmpty()) fields += """"data": ${quote(data)}"""
            fields += """"case": ${quote(caseLabel)}"""
            fields += """"dialect": "personal-key""""
            fields += """"started": ${quote(started)}"""
            fields += """"engine": ${quote(HunminBuildId.VALUE)}"""
            if (source.isNotEmpty()) fields += """"source": ${quote(source)}"""
            if (append) fields += """"resumed": true"""
            write("""{"meta": {""" + fields.joinToString(", ") + "}}")
        } catch (e: Exception) {
            Log.w(TAG, "cannot open a trace at $file; continuing without it", e)
            disable()
        }
    }

    fun disable() {
        open = false
        sink = null
        startedMs = -1L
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
        /* Milliseconds since the log opened: "noticed and stopped" is only
         * visible with a clock. Absent, never faked, before [enable]. */
        if (startedMs >= 0L) parts += """"t": ${System.nanoTime() / 1_000_000 - startedMs}"""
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
