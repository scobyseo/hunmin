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
