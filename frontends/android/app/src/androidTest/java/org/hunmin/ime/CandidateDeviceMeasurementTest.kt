/*
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * Tier E2 measurement harness for #456: cold/warm candidate-model latency,
 * artifact load cost and process RSS on a named emulator/device.
 *
 * This is deliberately not part of the routine Espresso tier: the host script
 * tools/android-candidate-measure.py runs the two methods explicitly, and
 * tools/android-espresso.sh excludes @DeviceMeasurementOnly via
 * -e notAnnotation. Results contain counts and timings only, never typed or
 * candidate text (docs/DESIGN-ANDROID-CANDIDATE.md §8.2).
 */
package org.hunmin.ime

import android.util.Log
import androidx.test.ext.junit.runners.AndroidJUnit4
import androidx.test.platform.app.InstrumentationRegistry
import org.json.JSONArray
import org.json.JSONObject
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test
import org.junit.runner.RunWith
import java.io.File
import java.util.Random
import java.util.concurrent.atomic.AtomicBoolean
import java.util.concurrent.atomic.AtomicLong

@Retention(AnnotationRetention.RUNTIME)
@Target(AnnotationTarget.CLASS, AnnotationTarget.FUNCTION)
annotation class DeviceMeasurementOnly

@RunWith(AndroidJUnit4::class)
@DeviceMeasurementOnly
class CandidateDeviceMeasurementTest {

    private val instrumentation = InstrumentationRegistry.getInstrumentation()
    private val context = instrumentation.targetContext

    private companion object {
        const val SURFACE = "onscreen"
        const val LAYOUT = "dubeolsik"
        const val LATIN_LAYOUT = "us-qwerty"
        const val RESULT_NAME = "candidate-measurement.json"
        const val TARGET_Q50_US = 500L
        const val TARGET_Q95_US = 2000L
        const val TARGET_MAX_US = 5000L
        const val TARGET_COLD_US = 10000L
        const val WARMUP_WORDS = 40
        const val WORKLOAD_WORDS = 400
        const val WORKLOAD_SEED = 451L
        const val CONSONANTS = "rsefaqtdwczxvg"
        const val VOWELS = "koijpuhynbml"
    }

    /** Fresh-process preparation: extract the shipped assets once, so the
     *  measurement process starts with the artifact already on disk. */
    @Test
    fun prepareData() {
        val dataDir = HunminDataInstaller.install(context)
            ?: throw AssertionError("HunminDataInstaller returned null")
        val candidate = File(dataDir, "candidate")
        assertTrue("candidate/lexicon.bin missing", File(candidate, "lexicon.bin").isFile)
        assertTrue(
            "candidate/keys-$LAYOUT.bin missing",
            File(candidate, "keys-$LAYOUT.bin").isFile,
        )
        assertTrue(
            "candidate/error-$SURFACE-$LAYOUT.json missing",
            File(candidate, "error-$SURFACE-$LAYOUT.json").isFile,
        )
    }

    @Test
    fun measureCandidateModel() {
        val dataDir = File(context.filesDir, "hunmin-data")
        val candidateDir = File(dataDir, "candidate")
        assertTrue(
            "run prepareData before measureCandidateModel; candidate dir absent at $candidateDir",
            candidateDir.isDirectory,
        )
        val files = candidateDir.listFiles { f -> f.isFile }?.sortedBy { it.name }.orEmpty()
        assertTrue("candidate artifact is empty", files.isNotEmpty())
        val artifactBytes = files.sumOf { it.length() }

        val ctx = HunminNativeBridge.nativeCtxNew(dataDir.absolutePath)
        assertTrue("nativeCtxNew failed", ctx != 0L)
        val adapter = HunminAdapter(ctx, LAYOUT, LATIN_LAYOUT, candidateSurface = true)
        try {
            val layer = adapter.layerHandle()
            assertTrue("candidate touch layer creation failed", layer != 0L)

            val before = readStatus()
            val sampler = RssSampler().apply { start() }
            val prepareStart = System.nanoTime()
            val prepared = adapter.prepareContextCandidates(SURFACE, LAYOUT)
            val prepareUs = usSince(prepareStart)
            val sampledPeak = sampler.stop()
            assertTrue("context candidate prepare failed", prepared)
            val afterLoad = readStatus()
            val peakDuringLoad = maxOf(sampledPeak, afterLoad.rssBytes)

            val cold = feedAndRefresh(adapter, layer, 'g'.code)
            val coldFirstKey = JSONObject()
                .put("refreshUs", cold.refreshUs)
                .put("keyPathUs", cold.keyPathUs)
                .put("candidates", cold.result.count)
                .put("shown", cold.result.shown)
                .put("roundHasCompletion", cold.result.hasCompletion)
                .put("roundHasCorrection", cold.result.hasCorrection)

            var modelVersion = cold.result.modelVersion
            val rng = Random(WORKLOAD_SEED)

            val warmup = runWords(adapter, layer, rng, WARMUP_WORDS, recordSamples = false)
            val workload = runWords(adapter, layer, rng, WORKLOAD_WORDS, recordSamples = true)
            if (modelVersion.isEmpty()) modelVersion = workload.lastModelVersion

            val steady = readStatus()
            val result = JSONObject()
                .put("schema", 1)
                .put("surface", SURFACE)
                .put("layout", LAYOUT)
                .put("latinLayout", LATIN_LAYOUT)
                .put("modelVersion", modelVersion)
                .put("artifactFiles", files.size)
                .put("artifactBytes", artifactBytes)
                .put("prepare", JSONObject()
                    .put("ok", prepared)
                    .put("elapsedUs", prepareUs)
                    .put("rssBeforeBytes", before.rssBytes)
                    .put("rssAfterBytes", afterLoad.rssBytes)
                    .put("rssDeltaBytes", afterLoad.rssBytes - before.rssBytes)
                    .put("vmHwmBeforeBytes", before.hwmBytes)
                    .put("vmHwmAfterBytes", afterLoad.hwmBytes)
                    .put("vmHwmDeltaBytes", afterLoad.hwmBytes - before.hwmBytes)
                    .put("sampledPeakRssBytes", sampledPeak)
                    .put("peakDuringLoadBytes", peakDuringLoad))
                .put("coldFirstKey", coldFirstKey)
                .put("warmup", JSONObject()
                    .put("keys", warmup.keys)
                    .put("roundsWithCandidates", warmup.roundsWithCandidates)
                    .put("shownRounds", warmup.shownRounds)
                    .put("completionRounds", warmup.completionRounds)
                    .put("correctionRounds", warmup.correctionRounds))
                .put("workload", JSONObject()
                    .put("seed", WORKLOAD_SEED)
                    .put("keys", workload.keys)
                    .put("words", WORKLOAD_WORDS)
                    .put("roundsWithCandidates", workload.roundsWithCandidates)
                    .put("shownRounds", workload.shownRounds)
                    .put("completionRounds", workload.completionRounds)
                    .put("correctionRounds", workload.correctionRounds)
                    .put("zeroRounds", workload.zeroRounds)
                    .put("refreshSamplesUs", JSONArray(workload.refreshSamplesUs))
                    .put("keyPathSamplesUs", JSONArray(workload.keyPathSamplesUs)))
                .put("steady", JSONObject()
                    .put("rssBytes", steady.rssBytes)
                    .put("vmHwmBytes", steady.hwmBytes)
                    .put("rssDeltaFromBeforeBytes", steady.rssBytes - before.rssBytes))
                .put("targets", JSONObject()
                    .put("warmP50Us", TARGET_Q50_US)
                    .put("warmP95Us", TARGET_Q95_US)
                    .put("warmMaxUs", TARGET_MAX_US)
                    .put("coldFirstKeyUs", TARGET_COLD_US))

            val out = File(context.filesDir, RESULT_NAME)
            out.writeText(result.toString())
            Log.i("HunminMeasure", "wrote $RESULT_NAME (${artifactBytes} bytes artifact)")
            assertEquals("workload must record every key", workload.keys, workload.refreshSamplesUs.size)
        } finally {
            adapter.close()
            HunminNativeBridge.nativeCtxFree(ctx)
        }
    }

    private data class RefreshResult(
        val count: Int,
        val shown: Int,
        val hasCompletion: Boolean,
        val hasCorrection: Boolean,
        val modelVersion: String,
    )

    private data class KeyMeasurement(
        val refreshUs: Long,
        val keyPathUs: Long,
        val result: RefreshResult,
    )

    private data class WorkloadStats(
        val keys: Int,
        val roundsWithCandidates: Int,
        val shownRounds: Int,
        val completionRounds: Int,
        val correctionRounds: Int,
        val zeroRounds: Int,
        val refreshSamplesUs: List<Long>,
        val keyPathSamplesUs: List<Long>,
        val lastModelVersion: String,
    )

    private fun runWords(
        adapter: HunminAdapter,
        layer: Long,
        rng: Random,
        words: Int,
        recordSamples: Boolean,
    ): WorkloadStats {
        var keys = 0
        var roundsWithCandidates = 0
        var shownRounds = 0
        var completionRounds = 0
        var correctionRounds = 0
        var zeroRounds = 0
        var lastModelVersion = ""
        val refreshSamples = ArrayList<Long>(if (recordSamples) words * 8 else 0)
        val keyPathSamples = ArrayList<Long>(if (recordSamples) words * 8 else 0)

        repeat(words) {
            val syllables = 1 + rng.nextInt(4)
            val wordKeys = ArrayList<Int>(syllables * 2 + 1)
            for (i in 0 until syllables) {
                wordKeys.add(CONSONANTS[rng.nextInt(CONSONANTS.length)].code)
                wordKeys.add(VOWELS[rng.nextInt(VOWELS.length)].code)
                if (rng.nextInt(3) == 0)
                    wordKeys.add(CONSONANTS[rng.nextInt(CONSONANTS.length)].code)
            }
            for (key in wordKeys) {
                val m = feedAndRefresh(adapter, layer, key)
                keys++
                if (m.result.modelVersion.isNotEmpty()) lastModelVersion = m.result.modelVersion
                if (m.result.count > 0) {
                    roundsWithCandidates++
                    if (m.result.shown > 0) shownRounds++
                    if (m.result.hasCompletion) completionRounds++
                    if (m.result.hasCorrection) correctionRounds++
                } else {
                    zeroRounds++
                }
                if (recordSamples) {
                    refreshSamples.add(m.refreshUs)
                    keyPathSamples.add(m.keyPathUs)
                }
            }
            /* Word boundary updates the context ring and clears the word
             * state, exactly as the service's boundary path does. The returned
             * text is intentionally discarded: no typed text is recorded. */
            HunminNativeBridge.nativeLayerCommitWord(layer)
        }
        return WorkloadStats(
            keys = keys,
            roundsWithCandidates = roundsWithCandidates,
            shownRounds = shownRounds,
            completionRounds = completionRounds,
            correctionRounds = correctionRounds,
            zeroRounds = zeroRounds,
            refreshSamplesUs = refreshSamples,
            keyPathSamplesUs = keyPathSamples,
            lastModelVersion = lastModelVersion,
        )
    }

    private fun feedAndRefresh(adapter: HunminAdapter, layer: Long, base: Int): KeyMeasurement {
        val keyStart = System.nanoTime()
        HunminNativeBridge.nativeLayerKey(layer, base, 0)
        val refreshStart = System.nanoTime()
        val result = refreshAndSnapshot(adapter)
        val end = System.nanoTime()
        return KeyMeasurement(
            refreshUs = (end - refreshStart) / 1000L,
            keyPathUs = (end - keyStart) / 1000L,
            result = result,
        )
    }

    /** Mirrors the service's refresh window (DESIGN-ANDROID-CANDIDATE §3.2):
     *  from candidate_refresh() through every accessor read used to build the
     *  shown list/snapshot. Text is read through the real JNI accessors and
     *  discarded; nothing textual enters the result file. */
    private fun refreshAndSnapshot(adapter: HunminAdapter): RefreshResult {
        val refreshed = adapter.candidateRefresh()
        if (refreshed <= 0)
            return RefreshResult(0, 0, false, false, "")
        val count = adapter.candidateCount()
        var hasCompletion = false
        var hasCorrection = false
        for (i in 0 until count) {
            val kind = adapter.candidateKind(i)
            if (kind == "completion") hasCompletion = true
            if (kind == "correction") hasCorrection = true
            adapter.candidateText(i)
            adapter.candidateCause(i)
            adapter.candidateFirstError(i)
            adapter.candidateGuard(i)
            adapter.candidateScore(i)
            adapter.candidateMargin()
            adapter.candidateFeature(i, "frequency")
            adapter.candidateFeature(i, "recent")
            adapter.candidateFeature(i, "context")
            adapter.candidateFeature(i, "edit_cost")
            adapter.candidateFeature(i, "distance0")
            adapter.candidateLanguage(i)
            adapter.candidateSourceKind(i)
            adapter.candidateOpposite(i)
        }
        adapter.candidateShownMax()
        adapter.candidateShowExact()
        val shownCount = adapter.candidateShownCount().coerceIn(0, 8)
        for (rank in 0 until shownCount) {
            val ei = adapter.candidateShownIndex(rank)
            if (ei in 0 until count) adapter.candidateConfidence(ei)
        }
        adapter.candidateListGuard()
        adapter.candidateTypedWord()
        adapter.candidateTypedKeyCount()
        val modelVersion = adapter.candidateModelVersion()
        return RefreshResult(count, shownCount, hasCompletion, hasCorrection, modelVersion)
    }

    private data class ProcStatus(val rssBytes: Long, val hwmBytes: Long)

    private fun readStatus(): ProcStatus {
        var rss = 0L
        var hwm = 0L
        File("/proc/self/status").forEachLine { line ->
            if (line.startsWith("VmRSS:")) rss = parseKb(line)
            else if (line.startsWith("VmHWM:")) hwm = parseKb(line)
        }
        return ProcStatus(rss, hwm)
    }

    private fun parseKb(line: String): Long {
        val parts = line.trim().split(Regex("\\s+"))
        val kb = parts.getOrNull(1)?.toLongOrNull() ?: 0L
        return kb * 1024L
    }

    /** Samples VmRSS during the synchronous artifact load; VmHWM after the
     *  load is also recorded because it catches a short peak between samples. */
    private inner class RssSampler {
        private val running = AtomicBoolean(false)
        private val maxRss = AtomicLong(0L)
        private val thread = Thread {
            while (running.get()) {
                try {
                    val rss = readStatus().rssBytes
                    maxRss.updateAndGet { old -> if (rss > old) rss else old }
                } catch (_: Exception) {
                }
                try {
                    Thread.sleep(2)
                } catch (_: InterruptedException) {
                    return@Thread
                }
            }
        }

        fun start() {
            running.set(true)
            thread.start()
        }

        fun stop(): Long {
            running.set(false)
            thread.join(2000)
            return maxRss.get()
        }
    }

    private fun usSince(startNs: Long): Long =
        ((System.nanoTime() - startNs) / 1000L).coerceAtLeast(0L)
}
