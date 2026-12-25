/*
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * UiTraceRecorder — the gesture/symbol-layer trace sink (#312 usability
 * evaluation).
 *
 * WHY A SECOND SINK. The engine trace (HunminTraceRecorder, docs/trace-spec.md)
 * records key events and composition — but the failures the maintainer wants
 * to study ("입력이 기대대로 안되는 경우") happen ABOVE the engine: a swipe
 * recognised as a tap, a symbol committed from the wrong page, a mode that
 * drifted. Those layers never reach the engine trace (symbol commits are
 * KP11 direct commits, engine uninvolved). This sink records the UI decisions
 * with their inputs — the pointer trajectory and the gate values — so an
 * expectation mismatch can be reconstructed: what the finger did, what the
 * recognizer decided, what the app delivered.
 *
 * SEPARATE FILE, SEPARATE FORMAT. The engine trace format is normative
 * (trace-spec.md, tier C conformance); UI events go to ui.trace in their own
 * JSONL dialect and never mix into it. Same lifecycle: OFF unless enabled by
 * the same debuggable-guarded broadcast (tools/e3-trace.sh), one Boolean
 * check per event when off, every failure ends with tracing off.
 *
 * ONE SESSION WITH THE ENGINE SINK (KP27). `meta.started` and every record's
 * `t` come from `TraceSession`, so a ui record and an engine event name the
 * same session and count from the same monotonic origin. The meta line also
 * carries the surface, the settings in force and the device, and every press
 * carries its outcome — the measured reason (2026-12-04): 107 of 1,142 presses
 * (9.4 %) could not be paired with an engine answer, and no time could be
 * attributed to anything on this surface.
 */
package org.hunmin.ime

import android.util.Log
import java.io.File

object UiTraceRecorder {

    private const val TAG = "UiTraceRecorder"

    @Volatile private var sink: File? = null
    @Volatile private var open = false

    /** The session block the caller wants on the next `meta` line (KP27).
     *  Structured as JSON *fields* here, never as a fragment glued in by the
     *  caller: a hand-assembled fragment is what produced invalid JSON once
     *  already. */
    @Volatile private var sessionFields: String = ""

    /**
     * KP27's meta block: the surface, the settings in force and the device.
     * The session id and the clock are NOT passed in — they come from
     * [TraceSession], which the engine sink reads too, so the two metas cannot
     * disagree about which session they belong to.
     *
     * A cost number without the settings cannot be compared (2 % vs 8 % edge
     * margin, split or not, on two devices), and `meta` is free: the tier-C
     * conformance checker skips meta records entirely, so this is not a
     * per-event contract change.
     */
    fun setSessionMeta(
        marginPercent: Int, split: Boolean, device: String,
        deleteUnit: String = "",
        candidateArm: String = "",
    ) {
        /* The delete unit in force (#400): without it a capture cannot say
         * whether a run of deletes was the key, syllable or word unit. Empty
         * omits the field, the dialect's rule for an absent value. */
        val unit = if (deleteUnit.isNotEmpty())
            ", \"delete_unit\": \"${HunminTraceRecorder.escape(deleteUnit)}\"" else ""
        val arm = if (candidateArm.isNotEmpty())
            ", \"candidate_arm\": \"${HunminTraceRecorder.escape(candidateArm)}\"" else ""
        sessionFields =
            "\"surface\": \"touch+hardware\", " +
            "\"settings\": {\"edge_margin_percent\": $marginPercent, \"split\": $split$unit$arm}, " +
            "\"device\": \"${HunminTraceRecorder.escape(device)}\""
    }

    fun enable(file: File?, caseLabel: String, resume: Boolean = false) {
        disable()
        if (file == null) return
        try {
            file.parentFile?.mkdirs()
            /* resume=true continues a session after an IME-service restart
             * (#312 evaluation) instead of truncating it — see the engine
             * sink's enable() for the measurement. */
            if (!resume) file.writeText("")
            sink = file
            open = true
            val meta = StringBuilder(320)
            meta.append("{\"meta\": {\"platform\": \"android-ui\", \"case\": \"")
            meta.append(HunminTraceRecorder.escape(caseLabel)).append('"')
            /* KP27: the session id both sinks carry (`started`) and the clock
             * origin `t` counts from. Beginning here as well as in the engine
             * sink is harmless: TraceSession joins a session that is already
             * open. */
            meta.append(", \"started\": \"")
            meta.append(HunminTraceRecorder.escape(TraceSession.begin())).append('"')
            if (resume) meta.append(", \"resumed\": true")
            if (sessionFields.isNotEmpty()) meta.append(", ").append(sessionFields)
            meta.append("}}")
            write(meta.toString())
        } catch (e: Exception) {
            Log.w(TAG, "cannot open a ui trace at $file; continuing without it", e)
            disable()
        }
    }

    fun disable() {
        open = false
        sink = null
    }

    val isEnabled: Boolean get() = open

    /**
     * One pointer outcome on a keycap: the trajectory ([dx]/[dy] from DOWN,
     * [durMs]), what the recognizer decided ([recognized]: tap / swipe_up /
     * swipe_down / swipe_left / long_press / cancel), the action it fired
     * ([action]), and the gate values it was judged against — enough to tell
     * "my swipe-up was under the threshold" from "the gesture fired but the
     * action was wrong".
     */
    fun gesture(
        page: String, key: String, kind: String,
        dx: Float, dy: Float, durMs: Long,
        recognized: String, action: String,
        thresholdPx: Float, jitterPx: Float, returnPx: Float,
    ) {
        if (!open) return
        write(
            """{"ui": "gesture", "page": "${HunminTraceRecorder.escape(page)}", """ +
                """"key": "${HunminTraceRecorder.escape(key)}", "kind": "$kind", """ +
                """"dx": $dx, "dy": $dy, "dur_ms": $durMs, """ +
                """"recognized": "$recognized", "action": "${HunminTraceRecorder.escape(action)}", """ +
                """"gates": {"threshold_px": $thresholdPx, "jitter_px": $jitterPx, "return_px": $returnPx}}"""
        )
    }

    /**
     * ONE RECORD PER PRESS, written after the outcome is known (KP27).
     *
     * WHY THIS REPLACED THE PAIR (`ui: tap` + `ui: touch` + a matching engine
     * event). Natural-usage evaluation cannot ask the person to type a prompt,
     * so everything has to be inferred from the record — and two files that
     * describe one press are two things that can disagree. Measured on the
     * first real session (2026-12-04): 1,142 presses should have reached the
     * adapter, 1,035 did, and the 107 difference could not be attributed
     * because nothing in the record says what happened to a press. This line
     * does:
     *
     *   outcome = engine    the touch engine took the key; [consumed] is its
     *                       answer and [commit]/[preedit] its effect
     *   outcome = forwarded the key was declined (or the editor is secure) and
     *                       went to the app as a key event
     *   outcome = none      nothing was sent: no input connection, or no engine
     *   outcome = ui        a UI action with no key event (symbol commit, mode,
     *                       page, shift)
     *
     * [x]/[y] are the press point in the keycap's own pixels and [w]/[h] its
     * size at press time, so a density or geometry change cannot move
     * yesterday's points; they are omitted when no finger position exists (an
     * accessibility click), never fabricated. The clock is the session's
     * ([write] stamps `t`), so this press and the engine's answer are comparable.
     *
     * The point is captured on ACTION_DOWN by the caller and held until
     * dispatch; a press that becomes a gesture is recorded by [gesture]
     * instead, because a gesture is a pointer decision, not a key outcome.
     *
     * KP28: [corrU]/[corrV] carry the normalised learned offset applied to
     * the target key's hit rect, and [staticKey] is present only when the
     * corrected hit test selected a different key from the static rects (an
     * empty string means the point was in a gap/margin). They are additive,
     * count-only measurement fields: no typed or candidate text is added.
     */
    fun press(
        page: String, key: String, kind: String,
        x: Float, y: Float, w: Int, h: Int,
        outcome: String, consumed: Boolean, commit: String, preedit: String,
        durMs: Long? = null, pointers: Int? = null, pid: Int? = null,
        pressure: Float? = null, size: Float? = null,
        corrU: Float? = null, corrV: Float? = null, staticKey: String? = null,
    ) {
        if (!open) return
        val parts = mutableListOf<String>()
        parts += "\"ui\": \"press\""
        parts += "\"page\": \"" + HunminTraceRecorder.escape(page) + "\""
        parts += "\"key\": \"" + HunminTraceRecorder.escape(key) + "\", \"kind\": \"" + kind + "\""
        /* The point is written only when a finger produced it. An accessibility
         * click reaches tap() without a DOWN, and a fabricated centre would be
         * a measurement nobody took — the field is omitted instead, the same
         * rule the dialect has for every absent value. */
        if (w > 0 && h > 0) {
            parts += "\"x\": " + String.format(java.util.Locale.US, "%.1f", x)
            parts += "\"y\": " + String.format(java.util.Locale.US, "%.1f", y)
            parts += "\"w\": " + w + ", \"h\": " + h
        }
        if (w > 0 && h > 0) {
            if (durMs != null) parts += "\"dur_ms\": " + durMs
            if (pointers != null) parts += "\"pointers\": " + pointers
            if (pid != null) parts += "\"pid\": " + pid
            if (pressure != null && pressure.isFinite())
                parts += "\"pressure\": " + String.format(java.util.Locale.US, "%.3f", pressure)
            if (size != null && size.isFinite())
                parts += "\"size\": " + String.format(java.util.Locale.US, "%.2f", size)
            if (corrU != null && corrV != null && corrU.isFinite() && corrV.isFinite()) {
                parts += "\"corr_u\": " + String.format(java.util.Locale.US, "%.4f", corrU)
                parts += "\"corr_v\": " + String.format(java.util.Locale.US, "%.4f", corrV)
            }
            if (staticKey != null)
                parts += "\"static_key\": \"" + HunminTraceRecorder.escape(staticKey) + "\""
        }
        parts += "\"outcome\": \"" + outcome + "\", \"consumed\": " + consumed
        parts += "\"commit\": \"" + HunminTraceRecorder.escape(commit) + "\""
        parts += "\"preedit\": \"" + HunminTraceRecorder.escape(preedit) + "\""
        write("{" + parts.joinToString(", ") + "}")
    }

    /** Additive candidate UI event (#463 §6): numbers/enums only, NEVER text. */
    fun candidate(action: String, rank: Int, engineIndex: Int, kind: String, shownCount: Int) {
        if (!open) return
        write(
            """{"ui": "candidate", "action": "$action", "rank": $rank, """ +
                """"engine_index": $engineIndex, "kind": "${HunminTraceRecorder.escape(kind)}", """ +
                """"shown_count": $shownCount}"""
        )
    }

    /** A direct symbol commit (KP11): the page it came from, the whole entry. */
    fun symbol(page: String, entry: String) {
        if (!open) return
        write(
            """{"ui": "symbol", "page": "${HunminTraceRecorder.escape(page)}", """ +
                """"entry": "${HunminTraceRecorder.escape(entry)}"}"""
        )
    }

    /** A page transition and what triggered it (tap / picker / cycle / return). */
    fun page(from: String, to: String, trigger: String) {
        if (!open) return
        write("""{"ui": "page", "from": "$from", "to": "$to", "trigger": "$trigger"}""")
    }

    /** The shift state after a change: one-shot armed, capslock locked. */
    fun shift(armed: Boolean, locked: Boolean) {
        if (!open) return
        write("""{"ui": "shift", "armed": $armed, "locked": $locked}""")
    }

    /**
     * #399: the editor's selection moved somewhere other than the end of the
     * composition while a word was composing. Written only for that case, so
     * the per-key selection updates the IME itself causes stay out of the log.
     * The values are the editor's selection and composing-range indices, which
     * `onUpdateSelection` hands the service; no surrounding text is read (I9).
     */
    fun selection(
        composingChars: Int, candidatesStart: Int, candidatesEnd: Int,
        oldStart: Int, oldEnd: Int, newStart: Int, newEnd: Int,
    ) {
        if (!open) return
        write(
            """{"ui": "selection", "composing": $composingChars, """ +
                """"cand_start": $candidatesStart, "cand_end": $candidatesEnd, """ +
                """"old_start": $oldStart, "old_end": $oldEnd, """ +
                """"new_start": $newStart, "new_end": $newEnd}"""
        )
    }

    /**
     * #400: one delete ACTION, in the unit that was in force. The backspace
     * tap is one key event in the key unit; the swipe-left and the long-press
     * paths are the configured unit and may send several DELs (syllable) or
     * none (word: the layer drops the word). [charsBefore] and [charsAfter]
     * are the composing display's LENGTHS, never its text.
     */
    fun delete(
        unit: String, path: String, charsBefore: Int, charsAfter: Int,
        delsSent: Int, lastCharJamo: Int,
    ) {
        if (!open) return
        write(
            """{"ui": "delete", "unit": "$unit", "path": "$path", """ +
                """"chars_before": $charsBefore, "chars_after": $charsAfter, """ +
                """"dels_sent": $delsSent, "last_char_jamo": $lastCharJamo}"""
        )
    }

    /** A free-form marker, so a session can be annotated at the moment of interest. */
    fun mark(label: String) {
        if (!open) return
        write("""{"ui": "mark", "label": "${HunminTraceRecorder.escape(label)}"}""")
    }

    private fun write(line: String) {
        val f = sink ?: return
        try {
            /* Every EVENT line carries the session clock (KP27), stamped here
             * rather than in each builder so a new record type cannot forget
             * it. The meta line is first and is not an event: `t` on it would
             * be 0 by definition and the dialect's meta has `started` instead. */
            val t = TraceSession.nowMs()
            val stamped = if (t >= 0L && !line.startsWith("{\"meta\""))
                "{\"t\": $t, " + line.substring(1) else line
            f.appendText(stamped + "\n")
        } catch (e: Exception) {
            Log.w(TAG, "ui trace write failed; disabling", e)
            disable()
        }
    }
}