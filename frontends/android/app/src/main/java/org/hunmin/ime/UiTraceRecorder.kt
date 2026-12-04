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
 */
package org.hunmin.ime

import android.util.Log
import java.io.File

object UiTraceRecorder {

    private const val TAG = "UiTraceRecorder"

    @Volatile private var sink: File? = null
    @Volatile private var open = false

    /** Extra meta fields the caller wants on the next `meta` line (KP27). */
    @Volatile var metaExtras: String = ""

    /**
     * KP27's meta block: the session, the surface, the settings in force and the
     * device. Structured here rather than assembled in the service, because a
     * JSON fragment built by string concatenation is exactly the kind of thing
     * that breaks silently (measured: the first attempt produced invalid JSON and
     * the app did not compile).
     */
    fun setSessionMeta(sessionId: Long, marginPercent: Int, split: Boolean, device: String) {
        metaExtras =
            "\"session\": $sessionId, " +
            "\"surface\": \"touch+hardware\", " +
            "\"settings\": {\"edge_margin_percent\": $marginPercent, \"split\": $split}, " +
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
            val meta = StringBuilder(160)
            meta.append("{\"meta\": {\"platform\": \"android-ui\", \"case\": \"")
            meta.append(HunminTraceRecorder.escape(caseLabel)).append('"')
            if (resume) meta.append(", \"resumed\": true")
            /* KP27: the session and the configuration in force, on the meta line.
             * A cost number without them cannot be grouped ("margin 2 % vs 8 %",
             * "split vs not", two devices), and meta is free: the tier-C
             * conformance checker skips meta records entirely. */
            if (metaExtras.isNotEmpty()) meta.append(", ").append(metaExtras)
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
     * so everything has to be inferred from the record — and three files that
     * describe one press are three things that can disagree. Measured on the
     * first real session (2026-12-04): 1,142 presses should have reached the
     * adapter, 1,035 did, and the 107 difference could not be attributed because
     * nothing in the record says what happened to a press. This line does:
     *
     *   outcome = engine    the touch engine took the key; [consumed] is its
     *                       answer and [commit]/[preedit] its effect
     *   outcome = forwarded the key was declined (or the editor is secure) and
     *                       went to the app as a key event
     *   outcome = none      nothing was sent: no input connection, or no engine
     *   outcome = ui        a UI action with no key event (symbol commit, mode,
     *                       page, shift)
     *
     * [x]/[y] are the press point in the keycap's own pixels and [w]/[h] its size
     * at press time, so a density or geometry change cannot move yesterday's
     * points. Nothing here needs a clock: the press and its answer are one line.
     *
     * The point is captured on ACTION_DOWN by the caller and held until dispatch;
     * a press that becomes a gesture is recorded by [gesture] instead.
     */
    fun press(
        page: String, key: String, kind: String,
        x: Float, y: Float, w: Int, h: Int,
        outcome: String, consumed: Boolean, commit: String, preedit: String,
    ) {
        if (!open) return
        write(
            """{"ui": "press", "page": "${HunminTraceRecorder.escape(page)}", """ +
                """"key": "${HunminTraceRecorder.escape(key)}", "kind": "$kind", """ +
                """"x": ${"%.1f".format(x)}, "y": ${"%.1f".format(y)}, "w": $w, "h": $h, """ +
                """"outcome": "$outcome", "consumed": $consumed, """ +
                """"commit": "${HunminTraceRecorder.escape(commit)}", """ +
                """"preedit": "${HunminTraceRecorder.escape(preedit)}"}"""
        )
    }

    /**
     * A keycap TAP — the input side, before the engine answers.
     *
     * WHY THIS EXISTS. `e3.trace` records what the ADAPTER decided, so a press
     * that never reached it (no input connection, a declined dispatch, a tap on
     * a key whose callback is not wired) left no record at all — and an
     * evaluation of typing cost cannot tell "I typed it and nothing happened"
     * from "I never typed it". This line makes every press visible; the engine's
     * answer is the `e3.trace` event that follows (or the absence of one).
     *
     * [keyCode]/[meta] are what the tap resolved to, so a wrong-key analysis can
     * compare the keycap the person hit with the character the engine produced.
     */
    fun tap(page: String, key: String, kind: String, keyCode: Int, meta: Int) {
        if (!open) return
        write(
            """{"ui": "tap", "page": "${HunminTraceRecorder.escape(page)}", """ +
                """"key": "${HunminTraceRecorder.escape(key)}", "kind": "$kind", """ +
                """"keycode": $keyCode, "meta": $meta}"""
        )
    }

    /**
     * WHERE inside the keycap the finger landed — the touch geometry (KP26).
     *
     * WHY. The four-way cost classification says a stroke was wasted; it cannot
     * say whether the finger was in the middle of the key or on the seam between
     * two, which is the difference between "key too small" and "hit area
     * misplaced". [x]/[y] are the press point in the keycap's own coordinate
     * system and [w]/[h] its size at press time, so a reader can compute the
     * normalised position (x/w, y/h) and the distance to the nearest edge — and,
     * across many presses of one key, the centroid and spread of where that key
     * is actually touched (docs/TOUCH-GEOMETRY.md).
     *
     * Raw device pixels, deliberately: the keycap's own size is logged with the
     * point, so a density or a geometry change cannot make yesterday's points
     * look like today's.
     */
    fun touch(page: String, key: String, kind: String, x: Float, y: Float, w: Int, h: Int) {
        if (!open) return
        write(
            """{"ui": "touch", "page": "${HunminTraceRecorder.escape(page)}", """ +
                """"key": "${HunminTraceRecorder.escape(key)}", "kind": "$kind", """ +
                """"x": ${"%.1f".format(x)}, "y": ${"%.1f".format(y)}, """ +
                """"w": $w, "h": $h}"""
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

    /** A free-form marker, so a session can be annotated at the moment of interest. */
    fun mark(label: String) {
        if (!open) return
        write("""{"ui": "mark", "label": "${HunminTraceRecorder.escape(label)}"}""")
    }

    private fun write(line: String) {
        val f = sink ?: return
        try {
            f.appendText(line + "\n")
        } catch (e: Exception) {
            Log.w(TAG, "ui trace write failed; disabling", e)
            disable()
        }
    }
}