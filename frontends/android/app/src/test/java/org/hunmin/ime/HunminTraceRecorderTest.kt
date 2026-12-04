/*
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * Tier E1, issue #374: the personal key log names the build that wrote it.
 *
 * A log is analysed days later next to another log from another build. Until
 * meta.engine existed, nothing in either file said which was which. The value
 * comes from the same build-time task that writes HunminBuildId for the APK,
 * so the assertion is against that generated object, not a literal.
 */
package org.hunmin.ime

import org.json.JSONObject
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test
import java.io.File

class HunminTraceRecorderTest {

    private fun metaOf(append: Boolean = false): JSONObject {
        val file = File.createTempFile("hunmin-trace-test", ".jsonl")
        try {
            HunminTraceRecorder.enable(file, "dubeolsik", append = append)
            HunminTraceRecorder.disable()
            val first = file.readLines().first { it.isNotBlank() }
            return JSONObject(first).getJSONObject("meta")
        } finally {
            file.delete()
        }
    }

    @Test
    fun metaNamesTheBuildThatWroteIt() {
        val meta = metaOf()
        assertEquals(HunminBuildId.VALUE, meta.getString("engine"))
        // The spelling is a contract (docs/trace-spec.md): a sha, <sha>-dirty,
        // or unknown. An empty value would read as "cannot judge" without
        // saying so.
        assertTrue(
            "engine must be a sha, <sha>-dirty, or unknown: ${meta.getString("engine")}",
            meta.getString("engine") == "unknown" ||
                meta.getString("engine").endsWith("-dirty") ||
                meta.getString("engine").length >= 7
        )
    }

    @Test
    fun aResumedLogStillNamesTheBuild() {
        // enable(append = true) writes a second meta line so a session killed
        // and recreated keeps its earlier lines; the seam must be attributable
        // too, or the first half of the capture loses its producer.
        val meta = metaOf(append = true)
        assertEquals(HunminBuildId.VALUE, meta.getString("engine"))
        assertTrue(meta.optBoolean("resumed"))
    }
}
