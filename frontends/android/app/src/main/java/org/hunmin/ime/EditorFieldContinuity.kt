/*
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * EditorFieldContinuity — best-effort same-document check for FE23 session
 * restore (2027-01-01 identity amendment).
 *
 * Android exposes no stable document id (the I9 invariant), and a reused view
 * resource id can belong to a different document: one chat input layout is
 * reused for every conversation, one note editor for every note, one WebView
 * host id for every HTML field. The bounded host text immediately before the
 * cursor is the continuity signal available without a document id. The check
 * is tri-state: a positive mismatch proves a different document and blocks
 * restore; missing platform data stays unknown and the caller keeps the prior
 * key-based behaviour rather than discarding on unavailable data.
 */
package org.hunmin.ime

internal data class FieldTextFingerprint(
    val textBeforeCursorTail: String,
) {
    companion object {
        /** Last code units kept; enough to identify the same field point without storing a document. */
        const val TAIL_CHARS = 64
    }
}

internal object EditorFieldContinuity {
    /** Bounded suffix of the host text before the cursor; null when the host supplies none. */
    fun tail(
        textBeforeCursor: CharSequence?,
        max: Int = FieldTextFingerprint.TAIL_CHARS,
    ): String? {
        if (textBeforeCursor == null) return null
        val s = textBeforeCursor.toString()
        if (s.isEmpty()) return ""
        return if (s.length <= max) s else s.substring(s.length - max)
    }

    fun fingerprint(textBeforeCursor: CharSequence?): FieldTextFingerprint? =
        tail(textBeforeCursor)?.let { FieldTextFingerprint(it) }

    /**
     * Whether a parked session's host field is the same document point as the
     * connection requesting restore.
     *
     * @return true only when both fingerprints exist and their bounded suffixes
     *   match; false when both exist but differ (a different document is in front
     *   of the same field id); null when either side is unavailable, so the
     *   caller does not treat missing platform data as a mismatch.
     */
    fun sameDocument(
        parked: FieldTextFingerprint?,
        currentTail: String?,
    ): Boolean? {
        val a = parked?.textBeforeCursorTail ?: return null
        val b = currentTail ?: return null
        return a == b
    }
}
