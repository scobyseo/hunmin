/*
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * SuggestionModel - base candidate model version helper (FE25-INGEST-SINK / #468).
 * Mirrors frontends/common/suggestion/suggestion_model.c so record `mv` and
 * the native ingest handle use the base model (fixture/1), never the
 * provider-suffixed presentation version (fixture/1/fe25-personal/1).
 */
package org.hunmin.ime

internal object SuggestionModel {
    private val SCHEMA_RE = Regex("^[A-Za-z0-9._:/%+-]+$")

    private fun validBase(s: String): Boolean =
        s.isNotEmpty() && s.length <= 48 && SCHEMA_RE.matches(s)

    /** Returns the 1..48-char base model version, or null when invalid. */
    fun baseModelVersion(raw: String): String? {
        if (raw.isEmpty() || raw.length > 192) return null
        var cut = raw.length
        if (raw.endsWith("/none")) {
            cut = raw.length - 5
        } else {
            val tag = "/fe25-personal/"
            val last = raw.lastIndexOf(tag)
            if (last >= 0) {
                val schema = raw.substring(last + tag.length)
                if (schema.isEmpty() || !validBase(schema)) return null
                cut = last
            }
        }
        if (cut !in 1..48) return null
        val base = raw.substring(0, cut)
        return if (validBase(base)) base else null
    }
}
