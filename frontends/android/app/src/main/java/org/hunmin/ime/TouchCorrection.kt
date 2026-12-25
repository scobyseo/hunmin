/*
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * TouchCorrection — KP28's learned per-key touch offset and invisible hit-area
 * adjustment, pure Kotlin so tier E1 can assert every decision on a plain JVM.
 *
 * The measurement that motivated it is docs/TOUCH-GEOMETRY.md (KP26): every
 * press records where inside the keycap it landed, normalised by the keycap's
 * size. This file turns repeated presses into one aggregate per layout/page and
 * key id (never raw points, never typed text), clamps the learned offset, and
 * resolves a touch point against the shifted hit rects. KeypadView is only the
 * Android dispatch seam and the trace callback.
 */
package org.hunmin.ime

import org.json.JSONObject
import kotlin.math.hypot
import kotlin.math.max
import kotlin.math.min
import kotlin.math.roundToInt

/** One normalised per-key offset from the keycap centre, in keycap widths. */
data class TouchOffset(val u: Float, val v: Float) {
    val isZero: Boolean get() = u == 0f && v == 0f

    companion object {
        val ZERO = TouchOffset(0f, 0f)
    }
}

/** Aggregate press statistics for one key: count + running mean of (u, v). */
data class TouchStats(val n: Int, val meanU: Double, val meanV: Double) {
    fun add(u: Double, v: Double): TouchStats {
        val nextN = min(n + 1, TouchCorrection.MAX_SAMPLES)
        require(nextN > 0) { "sample count must be positive" }
        return TouchStats(
            n = nextN,
            meanU = meanU + (u - meanU) / nextN,
            meanV = meanV + (v - meanV) / nextN,
        )
    }
}

/** One keycap press observation offered to the learner. */
data class TouchSample(
    val u: Double,
    val v: Double,
    val outcome: String,
    val pointers: Int?,
    val pressure: Float?,
    val size: Float?,
    val w: Int,
    val h: Int,
)

/**
 * The pure learning/offset rules (KP28). Constants are PROVISIONAL tuning
 * values for the [device] before/after comparison, not rulings.
 */
object TouchCorrection {
    /** Below this many eligible presses a key keeps its static hit rect. */
    const val MIN_SAMPLES = 8

    /** Bounded running-mean history: after this the mean is an exponential one. */
    const val MAX_SAMPLES = 256

    /** Every key's learned shift is radially clamped to this share of its size. */
    const val MAX_OFFSET_FRACTION = 0.20f

    /** A contact larger than this multiple of the larger keycap side is a palm. */
    const val MAX_CONTACT_RATIO = 1.5f

    /** Corrected seam points may lie slightly outside the static keycap. */
    const val POSITION_SLACK = 0.50

    /** Max distinct buckets/keys decoded from local storage (bounded corruption). */
    const val MAX_MODEL_BUCKETS = 64
    const val MAX_MODEL_KEYS = 512

    /** Is this press usable as a learning sample (additive fields as gates)? */
    fun eligible(sample: TouchSample): Boolean {
        if (sample.outcome == "none") return false
        if (sample.w <= 0 || sample.h <= 0) return false
        if (!sample.u.isFinite() || !sample.v.isFinite()) return false
        if (sample.u !in -POSITION_SLACK..(1.0 + POSITION_SLACK)) return false
        if (sample.v !in -POSITION_SLACK..(1.0 + POSITION_SLACK)) return false
        if (sample.pointers != null && sample.pointers > 1) return false
        sample.pressure?.let {
            if (!it.isFinite() || it < 0f) return false
        }
        sample.size?.let {
            if (!it.isFinite() || it <= 0f) return false
            if (it > max(sample.w, sample.h) * MAX_CONTACT_RATIO) return false
        }
        return true
    }

    /** The clamped offset for one key's aggregate, or null before MIN_SAMPLES. */
    fun offsetFor(stats: TouchStats?): TouchOffset? {
        if (stats == null || stats.n < MIN_SAMPLES) return null
        if (!stats.meanU.isFinite() || !stats.meanV.isFinite()) return null
        return clampOffset(stats.meanU - 0.5, stats.meanV - 0.5)
    }

    /** Radial clamp, so a diagonal offset is also no larger than its bound. */
    fun clampOffset(du: Double, dv: Double): TouchOffset {
        if (!du.isFinite() || !dv.isFinite()) return TouchOffset.ZERO
        val mag = hypot(du, dv)
        val limit = MAX_OFFSET_FRACTION.toDouble()
        val scale = if (mag > limit) limit / mag else 1.0
        return TouchOffset((du * scale).toFloat(), (dv * scale).toFloat())
    }

    /**
     * Bucket identity: TEXT is split by the layout data id (so `dubeolsik` and
     * `us-qwerty` never share offsets); other pages use their screen data id.
     */
    fun bucket(page: KeypadState.Page, dataId: String): String =
        if (dataId.isEmpty()) "" else "${page.name}:$dataId"
}

/** The local aggregate model; immutable so serialisation cannot race an update. */
data class TouchCorrectionModel(
    val buckets: Map<String, Map<String, TouchStats>> = emptyMap(),
) {
    fun observe(bucket: String, keyId: String, u: Double, v: Double): TouchCorrectionModel {
        if (bucket.isEmpty() || keyId.isEmpty()) return this
        val byKey = buckets[bucket] ?: if (buckets.size >= TouchCorrection.MAX_MODEL_BUCKETS) {
            return this
        } else emptyMap()
        val existing = byKey[keyId]
        if (existing == null && countKeys() >= TouchCorrection.MAX_MODEL_KEYS) return this
        val next = (existing ?: TouchStats(0, 0.5, 0.5)).add(u, v)
        val nextBucket = HashMap(byKey).apply { put(keyId, next) }
        return copy(buckets = HashMap(buckets).apply { put(bucket, nextBucket) })
    }

    fun stats(bucket: String, keyId: String): TouchStats? = buckets[bucket]?.get(keyId)

    fun offset(bucket: String, keyId: String): TouchOffset =
        TouchCorrection.offsetFor(stats(bucket, keyId)) ?: TouchOffset.ZERO

    private fun countKeys(): Int = buckets.values.sumOf { it.size }

    /** Schema-versioned local JSON: aggregate numbers only, never points/text. */
    fun encode(): String {
        val root = JSONObject()
        root.put("schema", 1)
        val out = JSONObject()
        for ((bucket, byKey) in buckets) {
            val obj = JSONObject()
            for ((keyId, stats) in byKey) {
                obj.put(
                    keyId,
                    org.json.JSONArray()
                        .put(stats.n)
                        .put(stats.meanU)
                        .put(stats.meanV),
                )
            }
            out.put(bucket, obj)
        }
        root.put("buckets", out)
        return root.toString()
    }

    companion object {
        fun decode(text: String?): TouchCorrectionModel {
            if (text.isNullOrBlank()) return TouchCorrectionModel()
            return try {
                val root = JSONObject(text)
                if (root.optInt("schema", -1) != 1) return TouchCorrectionModel()
                val raw = root.optJSONObject("buckets") ?: return TouchCorrectionModel()
                val buckets = HashMap<String, Map<String, TouchStats>>()
                var totalKeys = 0
                for (bucket in raw.keys()) {
                    if (buckets.size >= TouchCorrection.MAX_MODEL_BUCKETS) break
                    if (bucket.isEmpty()) continue
                    val byKeyObj = raw.optJSONObject(bucket) ?: continue
                    val byKey = HashMap<String, TouchStats>()
                    for (keyId in byKeyObj.keys()) {
                        if (totalKeys >= TouchCorrection.MAX_MODEL_KEYS) break
                        if (keyId.isEmpty()) continue
                        val arr = byKeyObj.optJSONArray(keyId) ?: continue
                        if (arr.length() < 3) continue
                        val n = arr.optInt(0, -1)
                        if (n < 0 || n > TouchCorrection.MAX_SAMPLES) continue
                        val meanU = arr.optDouble(1, Double.NaN)
                        val meanV = arr.optDouble(2, Double.NaN)
                        if (!meanU.isFinite() || !meanV.isFinite()) continue
                        byKey[keyId] = TouchStats(n, meanU, meanV)
                        totalKeys += 1
                    }
                    if (byKey.isNotEmpty()) buckets[bucket] = byKey
                }
                TouchCorrectionModel(buckets)
            } catch (e: Exception) {
                TouchCorrectionModel()
            }
        }
    }
}

/**
 * Enabled state + model: the pure part of the store. Off stops both learning
 * and application; reset returns the fresh zero-offset state.
 */
class TouchCorrectionState(
    var enabled: Boolean = true,
    private var model: TouchCorrectionModel = TouchCorrectionModel(),
) {
    fun offset(bucket: String, keyId: String): TouchOffset =
        if (!enabled || bucket.isEmpty() || keyId.isEmpty()) TouchOffset.ZERO
        else model.offset(bucket, keyId)

    /** Returns true when the sample changed the model (the caller persists it). */
    fun observe(bucket: String, keyId: String, sample: TouchSample): Boolean {
        if (!enabled || bucket.isEmpty() || keyId.isEmpty()) return false
        if (!TouchCorrection.eligible(sample)) return false
        model = model.observe(bucket, keyId, sample.u, sample.v)
        return true
    }

    fun setCorrectionEnabled(value: Boolean) {
        enabled = value
    }

    fun reset() {
        model = TouchCorrectionModel()
    }

    fun model(): TouchCorrectionModel = model
    fun encode(): String = model.encode()

    companion object {
        fun decode(enabled: Boolean, text: String?): TouchCorrectionState =
            TouchCorrectionState(enabled, TouchCorrectionModel.decode(text))
    }
}

/** Axis-aligned rectangle in one coordinate space (pixels or normalised). */
data class TouchRect(
    val left: Float,
    val top: Float,
    val right: Float,
    val bottom: Float,
) {
    val width: Float get() = right - left
    val height: Float get() = bottom - top
    val centerX: Float get() = (left + right) / 2f
    val centerY: Float get() = (top + bottom) / 2f
    val isEmpty: Boolean get() = right <= left || bottom <= top

    fun contains(x: Float, y: Float): Boolean =
        x >= left && x <= right && y >= top && y <= bottom

    fun intersect(other: TouchRect): TouchRect? {
        val l = max(left, other.left)
        val t = max(top, other.top)
        val r = min(right, other.right)
        val b = min(bottom, other.bottom)
        if (r <= l || b <= t) return null
        return TouchRect(l, t, r, b)
    }
}

/**
 * One interactive keycap view as the hit test sees it. [offset] is the learned
 * shift; [bounds] is the key's allowed band (row side horizontally, grid
 * vertically), so palm margins/gaps/candidate strips cannot be claimed.
 */
data class HitTarget(
    val keyId: String,
    val rect: TouchRect,
    val offset: TouchOffset = TouchOffset.ZERO,
    val bounds: TouchRect? = null,
)

data class HitOutcome(
    val index: Int,
    val staticIndex: Int?,
    val offset: TouchOffset,
    val changed: Boolean,
)

/**
 * The invisible hit-area adjustment: shift each key's rect by its clamped
 * offset, pick the shifted rect containing the point (nearest shifted centre
 * when shifted rects overlap), and fall back to the static rect when no shifted
 * rect contains it. Below-threshold/zero offsets make this identical to static
 * hit-testing.
 */
object KeypadHitTest {
    fun shiftedRect(target: HitTarget): TouchRect? {
        val r = target.rect
        val dx = target.offset.u * r.width
        val dy = target.offset.v * r.height
        var shifted = TouchRect(r.left + dx, r.top + dy, r.right + dx, r.bottom + dy)
        target.bounds?.let { bounds ->
            shifted = shifted.intersect(bounds) ?: return null
        }
        return shifted.takeUnless { it.isEmpty }
    }

    fun resolve(x: Float, y: Float, targets: List<HitTarget>): HitOutcome? {
        if (targets.isEmpty()) return null
        var staticIndex: Int? = null
        var staticBest = Float.MAX_VALUE
        for ((i, target) in targets.withIndex()) {
            if (!target.rect.contains(x, y)) continue
            val dx = x - target.rect.centerX
            val dy = y - target.rect.centerY
            val d = dx * dx + dy * dy
            if (d < staticBest) {
                staticBest = d
                staticIndex = i
            }
        }
        var bestIndex = -1
        var bestDist = Float.MAX_VALUE
        for ((i, target) in targets.withIndex()) {
            val shifted = shiftedRect(target) ?: continue
            if (!shifted.contains(x, y)) continue
            val dx = x - shifted.centerX
            val dy = y - shifted.centerY
            val d = dx * dx + dy * dy
            if (d < bestDist) {
                bestDist = d
                bestIndex = i
            }
        }
        if (bestIndex >= 0) {
            return HitOutcome(
                index = bestIndex,
                staticIndex = staticIndex,
                offset = targets[bestIndex].offset,
                changed = staticIndex != bestIndex,
            )
        }
        if (staticIndex != null) {
            return HitOutcome(
                index = staticIndex,
                staticIndex = staticIndex,
                offset = targets[staticIndex].offset,
                changed = false,
            )
        }
        return null
    }
}

/** One soft keycap press seen by the final-text correction tracker. */
data class TouchPressObservation(
    val bucket: String,
    val keyId: String,
    val kind: KeypadKey.Kind,
    val outcome: String,
    val sample: TouchSample,
    val commit: String = "",
    val preedit: String = "",
    val rootX: Float = 0f,
    val rootY: Float = 0f,
    val keyRect: TouchRect? = null,
    val generation: Long = 0L,
    val timeMs: Long = 0L,
)

/** A sample released for local model learning after final-text filtering. */
data class LearnedTouchSample(
    val bucket: String,
    val keyId: String,
    val sample: TouchSample,
)

/**
 * KP28 final-text filter and correction transfer.
 *
 * A text press is NOT learned when the tap completes. It is held as a pending
 * press with the composition/commit state it produced, and only released to
 * the offset model once its output has survived the tracked output (the IME's
 * own commits, preedits and deletes — no surrounding-text read, I9). A press
 * whose output is removed by a delete is excluded from the wrong key and, if it
 * is immediately replaced by a retype of a different character key and its
 * original point is within reach of the retyped key, its point is transferred
 * to the retyped key as evidence for the intended key. This is the "final text
 * 기준" filter: corrected presses neither reinforce the wrong key's centroid
 * nor remain only a loss; the retype pair supplies the intended-key offset.
 *
 * Everything here is in-memory and bounded; the model still persists only
 * per-key counts/running means. Pending/deleted text is bounded to
 * [Options] and never written to the trace, store or any report.
 */
class TouchCorrectionTracker(
    private val options: Options = Options(),
) {
    data class Options(
        /** How many later text presses keep a deleted press available to match a retype. */
        val retypeWindowPresses: Int = 5,
        /** Wall-clock retype window when timestamps are supplied. */
        val retypeWindowMs: Long = 3000L,
        /** Segments kept pending before a boundary settles older text. */
        val keepSegments: Int = 2,
        val maxPendingPresses: Int = 256,
        val maxCommittedChars: Int = 256,
        val maxPreeditSnapshots: Int = 128,
        val maxSuspects: Int = 32,
    )

    private data class PendingPress(
        val id: Long,
        val obs: TouchPressObservation,
        val segment: Int,
        val transferable: Boolean,
        var learned: Boolean = false,
    )

    private data class OwnedChar(val ch: Char, val owners: List<Long>)

    private data class PreeditSnapshot(
        val text: String,
        val owners: List<List<Long>>,
        val pressIds: List<Long>,
    )

    private data class Suspect(
        val obs: TouchPressObservation,
        val deletedAtOrdinal: Long,
        val timeMs: Long,
    )

    private val pending = LinkedHashMap<Long, PendingPress>()
    private val committed = ArrayList<OwnedChar>()
    private val snapshots = ArrayList<PreeditSnapshot>()
    private val suspects = ArrayDeque<Suspect>()

    private var nextPressId = 0L
    private var textPressOrdinal = 0L
    private var segment = 0
    private var currentPreedit = ""
    private var currentOwners: List<List<Long>> = emptyList()

    init {
        snapshots.add(PreeditSnapshot("", emptyList(), emptyList()))
    }

    /**
     * A text-producing press (CHARACTER/DIGIT/SYMBOL, or the space bar). A
     * retype match consumes at most one suspect from the immediately preceding
     * delete run and can release its converted sample for the new key.
     */
    fun onPress(obs: TouchPressObservation): List<LearnedTouchSample> {
        val out = ArrayList<LearnedTouchSample>()
        if (obs.bucket.isEmpty()) return out
        textPressOrdinal += 1
        val isSpace = obs.kind == KeypadKey.Kind.FUNCTION && obs.keyId == "space"
        val isCharacter = obs.kind == KeypadKey.Kind.CHARACTER ||
            obs.kind == KeypadKey.Kind.DIGIT || obs.kind == KeypadKey.Kind.SYMBOL
        if (isSpace) {
            suspects.clear()
        } else if (isCharacter) {
            expireSuspects(obs.timeMs)
            transferFirstSuspect(obs, out)
        } else {
            suspects.clear()
        }

        val id = ++nextPressId
        processTextOutput(obs, id)
        val p = PendingPress(id, obs, segment, transferable = isCharacter)
        pending[id] = p
        trimPending(out)
        return out
    }

    /**
     * A service delete action, with its preedit after the action. Exact
     * composition reversals pop the produced press snapshots; committed-text
     * deletes pop the tracked committed characters. Removed presses are
     * excluded from learning and queued for possible retype transfer.
     */
    fun onDelete(
        unit: String,
        path: String,
        charsBefore: Int,
        charsAfter: Int,
        delsSent: Int,
        preeditAfter: String,
        timeMs: Long = 0L,
    ): List<LearnedTouchSample> {
        if (unit == "all") {
            val owners = committed.flatMap { it.owners }.distinct()
            committed.clear()
            val remaining = pending.keys.toList()
            markDeleted(owners + remaining, allowTransfer = false, timeMs)
            suspects.clear()
            resetPreedit()
            return emptyList()
        }
        if (currentPreedit.isNotEmpty() || snapshots.size > 1) {
            val idx = findSnapshot(preeditAfter)
            if (idx >= 0 && (idx < snapshots.lastIndex ||
                    snapshots.last().text != preeditAfter)) {
                val last = snapshots.last()
                val prefixLen = snapshots[idx].pressIds.size
                val undone = last.pressIds.drop(prefixLen)
                val snap = snapshots[idx]
                currentPreedit = snap.text
                currentOwners = snap.owners
                while (snapshots.size > idx + 1) snapshots.removeAt(snapshots.size - 1)
                val allowTransfer = undone.size == 1 && (unit == "key" || unit == "syllable")
                markDeleted(undone, allowTransfer, timeMs)
                return emptyList()
            }
        }
        if (unit == "word" && charsBefore == 0) {
            val owners = mutableListOf<Long>()
            while (committed.isNotEmpty() && committed.last().ch.isWhitespace()) {
                owners += committed.removeAt(committed.size - 1).owners
            }
            while (committed.isNotEmpty() && !committed.last().ch.isWhitespace()) {
                owners += committed.removeAt(committed.size - 1).owners
            }
            if (owners.isEmpty() && committed.isNotEmpty()) {
                owners += committed.removeAt(committed.size - 1).owners
            }
            markDeleted(owners.distinct(), allowTransfer = false, timeMs)
            return emptyList()
        }
        if (currentPreedit.isNotEmpty()) {
            // A composition delete whose state did not match a snapshot: mark
            // the most recent produced press conservatively.
            val last = snapshots.lastOrNull()
            val id = last?.pressIds?.lastOrNull()
            if (id != null) {
                markDeleted(listOf(id), allowTransfer = false, timeMs)
                val prevPressIds = last.pressIds.dropLast(1)
                snapshots[snapshots.lastIndex] = last.copy(pressIds = prevPressIds)
            }
            return emptyList()
        }
        val count = if (delsSent > 0) delsSent else maxOf(1, charsBefore - charsAfter)
        val owners = mutableListOf<Long>()
        var popped = 0
        repeat(count) {
            if (committed.isEmpty()) return@repeat
            popped += 1
            owners += committed.removeAt(committed.size - 1).owners
        }
        val distinct = owners.distinct()
        val allowTransfer = popped == 1 && distinct.size == 1 &&
            (unit == "key" || unit == "syllable")
        markDeleted(distinct, allowTransfer, timeMs)
        return emptyList()
    }

    /**
     * A word/editor boundary: optionally commit the composing text, clear the
     * pending retype window, and settle segments older than [Options.keepSegments].
     */
    fun onBoundary(flushPreedit: Boolean, timeMs: Long): List<LearnedTouchSample> {
        val out = ArrayList<LearnedTouchSample>()
        if (flushPreedit) {
            if (currentPreedit.isNotEmpty()) appendCommitted(currentPreedit, currentOwners)
            resetPreedit()
        } else if (currentPreedit.isEmpty()) {
            resetPreedit()
        }
        suspects.clear()
        segment += 1
        val cutoff = segment - options.keepSegments
        for (p in pending.values.sortedBy { it.id }) {
            if (p.segment <= cutoff) settle(p, out)
        }
        return out
    }

    /** Editor finish/focus loss: the remaining pending text is final; release it. */
    fun onFlush(timeMs: Long): List<LearnedTouchSample> {
        val out = ArrayList<LearnedTouchSample>()
        for (p in pending.values.sortedBy { it.id }) settle(p, out)
        pending.clear()
        committed.clear()
        suspects.clear()
        resetPreedit()
        segment = 0
        textPressOrdinal = 0
        return out
    }

    /** Visible for tests: number of still-pending presses. */
    internal fun pendingCount(): Int = pending.size

    private fun transferFirstSuspect(obs: TouchPressObservation, out: MutableList<LearnedTouchSample>) {
        while (suspects.isNotEmpty()) {
            val s = suspects.first()
            val tooMany = textPressOrdinal - s.deletedAtOrdinal >
                options.retypeWindowPresses.toLong()
            val tooLate = s.timeMs > 0 && obs.timeMs > 0 &&
                obs.timeMs - s.timeMs > options.retypeWindowMs
            if (tooMany || tooLate) {
                suspects.removeFirst()
                continue
            }
            suspects.removeFirst()
            if (s.obs.bucket != obs.bucket) return
            if (s.obs.keyId == obs.keyId) return
            if (s.obs.generation != obs.generation) return
            val converted = convert(s.obs, obs) ?: return
            out += LearnedTouchSample(obs.bucket, obs.keyId, converted)
            return
        }
    }

    private fun expireSuspects(nowMs: Long) {
        while (suspects.isNotEmpty()) {
            val s = suspects.first()
            val tooMany = textPressOrdinal - s.deletedAtOrdinal >
                options.retypeWindowPresses.toLong()
            val tooLate = s.timeMs > 0 && nowMs > 0 && nowMs - s.timeMs > options.retypeWindowMs
            if (!tooMany && !tooLate) break
            suspects.removeFirst()
        }
    }

    private fun convert(original: TouchPressObservation, retype: TouchPressObservation): TouchSample? {
        if (original.keyRect == null || retype.keyRect == null) return null
        val rect = retype.keyRect
        if (rect.width <= 0f || rect.height <= 0f) return null
        val reach = TouchCorrection.MAX_OFFSET_FRACTION.toDouble()
        val u = (original.rootX - rect.left) / rect.width
        val v = (original.rootY - rect.top) / rect.height
        if (u !in -reach..(1.0 + reach) || v !in -reach..(1.0 + reach)) return null
        val sample = original.sample.copy(
            u = u.toDouble(),
            v = v.toDouble(),
            w = rect.width.roundToInt().coerceAtLeast(1),
            h = rect.height.roundToInt().coerceAtLeast(1),
        )
        return if (TouchCorrection.eligible(sample)) sample else null
    }

    private fun markDeleted(
        pressIds: List<Long>,
        allowTransfer: Boolean,
        timeMs: Long,
    ) {
        for (id in pressIds.distinct()) {
            val p = pending.remove(id) ?: continue
            p.learned = true
            if (allowTransfer && p.transferable && TouchCorrection.eligible(p.obs.sample)) {
                suspects.addLast(
                    Suspect(
                        obs = p.obs,
                        deletedAtOrdinal = textPressOrdinal,
                        timeMs = timeMs,
                    ),
                )
                while (suspects.size > options.maxSuspects) suspects.removeFirst()
            }
        }
    }

    private fun settle(p: PendingPress, out: MutableList<LearnedTouchSample>) {
        if (p.learned) return
        p.learned = true
        if (pending.remove(p.id) == null) return
        if (TouchCorrection.eligible(p.obs.sample)) {
            out += LearnedTouchSample(p.obs.bucket, p.obs.keyId, p.obs.sample)
        }
    }

    private fun trimPending(out: MutableList<LearnedTouchSample>) {
        if (pending.size <= options.maxPendingPresses) return
        for (p in pending.values.sortedBy { it.id }) {
            if (pending.size <= options.maxPendingPresses) break
            settle(p, out)
        }
    }

    private fun processTextOutput(obs: TouchPressObservation, pressId: Long) {
        val commit = obs.commit
        val newText = obs.preedit
        val oldText = currentPreedit
        val oldOwners = currentOwners
        val directCommit = obs.kind == KeypadKey.Kind.SYMBOL ||
            (obs.outcome == "ui" && commit.isNotEmpty())
        if (directCommit && commit.isNotEmpty()) {
            if (oldText.isNotEmpty()) appendCommitted(oldText, oldOwners)
            for (ch in commit) appendCommittedChar(ch, listOf(pressId))
            resetPreedit()
            return
        }
        if (commit.isNotEmpty()) {
            if (oldText.isNotEmpty() && commit.startsWith(oldText)) {
                for (i in oldText.indices) {
                    appendCommittedChar(commit[i], oldOwners.getOrElse(i) { listOf(pressId) })
                }
                for (i in oldText.length until commit.length) {
                    appendCommittedChar(commit[i], listOf(pressId))
                }
            } else {
                val all = (oldOwners.flatten() + pressId).distinct()
                for (ch in commit) appendCommittedChar(ch, all)
            }
            resetPreedit()
            if (newText.isNotEmpty()) {
                addPreeditSnapshot(
                    newText,
                    List(newText.length) { listOf(pressId) },
                    pressId,
                    emptyList(),
                )
            }
            return
        }
        if (newText == oldText) return
        if (newText.isEmpty()) {
            resetPreedit()
            return
        }
        val prefix = commonPrefix(oldText, newText)
        val newOwners = ArrayList<List<Long>>(newText.length)
        for (i in 0 until prefix) newOwners.add(oldOwners.getOrElse(i) { emptyList() })
        val oldSuffixOwners = oldOwners.drop(prefix).flatten().distinct()
        for (i in prefix until newText.length) {
            newOwners.add((oldSuffixOwners + pressId).distinct())
        }
        val prevPressIds = snapshots.lastOrNull()?.pressIds ?: emptyList()
        addPreeditSnapshot(newText, newOwners, pressId, prevPressIds)
        while (snapshots.size > options.maxPreeditSnapshots) {
            if (snapshots.size <= 2) break
            snapshots.removeAt(1)
        }
    }

    private fun addPreeditSnapshot(
        text: String,
        owners: List<List<Long>>,
        pressId: Long,
        previousPressIds: List<Long>,
    ) {
        currentPreedit = text
        currentOwners = owners
        snapshots.add(
            PreeditSnapshot(
                text = text,
                owners = owners,
                pressIds = previousPressIds + pressId,
            ),
        )
    }

    private fun appendCommitted(text: String, owners: List<List<Long>>) {
        for (i in text.indices) {
            appendCommittedChar(text[i], owners.getOrElse(i) { emptyList() })
        }
    }

    private fun appendCommittedChar(ch: Char, owners: List<Long>) {
        committed.add(OwnedChar(ch, owners))
        while (committed.size > options.maxCommittedChars) committed.removeAt(0)
    }

    private fun resetPreedit() {
        currentPreedit = ""
        currentOwners = emptyList()
        snapshots.clear()
        snapshots.add(PreeditSnapshot("", emptyList(), emptyList()))
    }

    private fun findSnapshot(text: String): Int {
        for (i in snapshots.indices.reversed()) {
            if (snapshots[i].text == text) return i
        }
        return -1
    }

    private fun commonPrefix(a: String, b: String): Int {
        var i = 0
        val n = min(a.length, b.length)
        while (i < n && a[i] == b[i]) i++
        return i
    }
}
