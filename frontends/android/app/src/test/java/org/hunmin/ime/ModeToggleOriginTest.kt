/*
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * Tier E1, issue #352 (KP19): the origin-to-feedback table is data, so the
 * policy can be asserted on a plain JVM without an IME window or a device.
 * The service wiring is a tree fact (docs/REMAINING-WORK.md's 352-* rows) and
 * the focus-rebind consequence is tier E2's device round.
 */
package org.hunmin.ime

import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

class ModeToggleOriginTest {

    @Test
    fun `UI toggles suppress the mode toast and the other origins keep it`() {
        assertFalse(ModeToggleOrigin.UI.showModeToast)
        assertFalse(ModeToggleOrigin.CANDIDATE_SELECTION.showModeToast)
        assertTrue(ModeToggleOrigin.HARDWARE_KEY.showModeToast)
        assertTrue(ModeToggleOrigin.AUTOMATIC_JUDGEMENT.showModeToast)
    }
}
