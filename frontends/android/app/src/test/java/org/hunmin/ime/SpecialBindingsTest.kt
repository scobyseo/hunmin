/*
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * Tier E1: the stored function->modifier overrides (issue #375, SPEC-MODES
 * §MODES-key-assignment amended 2026-12-06) through the REAL JNI shim and the real engine.
 *
 * What this pins:
 *  - the store is only the override: with nothing stored the engine's ruled
 *    defaults (AUTOSWITCH = Ctrl, VOICE = Alt) are what a fresh layer answers;
 *  - a stored override, applied the way the service applies it, is what the
 *    layer resolves AND what the settings row reads back;
 *  - the configured language key is recognised under modifiers, and the plain
 *    press is still the toggle the engineered classifier answers.
 */
package org.hunmin.ime

import android.view.KeyEvent
import org.junit.After
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Assume.assumeTrue
import org.junit.Before
import org.junit.Test
import java.io.File

private class SpecialMapStore : KeyBindingRepository {
    val values = mutableMapOf<String, String>()
    override fun read(key: String): String? = values[key]
    override fun write(key: String, value: String) {
        values[key] = value
    }
}

class SpecialBindingsTest {

    private var ctx: Long = 0
    private var layer: Long = 0

    private val repoRoot: File by lazy {
        System.getenv("HUNMIN_REPO_ROOT")?.let { File(it) } ?: File("../..").canonicalFile
    }
    private val dataDir: File by lazy { File(repoRoot, "libhunmin/data").canonicalFile }

    @Before
    fun setUp() {
        val shim = System.getenv("HUNMIN_JNI_LIB")
        assumeTrue(
            "HUNMIN_JNI_LIB is unset; run tools/android-unit.sh, which builds and " +
                "points at the host JNI shim (got '$shim')",
            !shim.isNullOrEmpty() && File(shim).isFile,
        )
        assumeTrue("libhunmin data tables missing at $dataDir", dataDir.isDirectory)
        ctx = HunminNativeBridge.nativeCtxNew(dataDir.absolutePath)
        assertTrue("hunmin_ctx_new found no layout", ctx != 0L)
        layer = HunminNativeBridge.nativeLayerNew(ctx, "sin3-p2", "qwerty", "word")
        assertTrue("the layer could not be created", layer != 0L)
    }

    @After
    fun tearDown() {
        if (layer != 0L) HunminNativeBridge.nativeLayerFree(layer)
        if (ctx != 0L) HunminNativeBridge.nativeCtxFree(ctx)
    }

    @Test
    fun `the store keeps only parseable v1 entries and round trips`() {
        assertEquals(emptyMap<Int, Int>(), SpecialBindings.parse(null))
        assertEquals(emptyMap<Int, Int>(), SpecialBindings.parse(""))
        assertEquals(emptyMap<Int, Int>(), SpecialBindings.parse("garbage;v1:x:1;v1:2"))

        val parsed = SpecialBindings.parse("v1:2:4;v1:1:2")
        assertEquals(mapOf(2 to 4, 1 to 2), parsed)
        assertEquals("v1:1:2;v1:2:4", SpecialBindings.encode(parsed))
    }

    @Test
    fun `stored reads and clears one function without touching the other`() {
        val store = SpecialMapStore()
        assertNull(SpecialBindings.stored(store, SpecialFunction.AUTOSWITCH))

        SpecialBindings.set(store, SpecialFunction.AUTOSWITCH, SpecialFunction.MOD_SHIFT)
        SpecialBindings.set(store, SpecialFunction.VOICE, SpecialFunction.MOD_CTRL)
        assertEquals(SpecialFunction.MOD_SHIFT, SpecialBindings.stored(store, SpecialFunction.AUTOSWITCH))
        assertEquals(SpecialFunction.MOD_CTRL, SpecialBindings.stored(store, SpecialFunction.VOICE))

        SpecialBindings.set(store, SpecialFunction.AUTOSWITCH, null)
        assertNull(SpecialBindings.stored(store, SpecialFunction.AUTOSWITCH))
        assertEquals(SpecialFunction.MOD_CTRL, SpecialBindings.stored(store, SpecialFunction.VOICE))
    }

    @Test
    fun `an empty store leaves the engine's ruled defaults in force`() {
        assertEquals(
            SpecialFunction.MOD_CTRL,
            HunminNativeBridge.nativeLayerSpecialChord(layer, SpecialFunction.AUTOSWITCH),
        )
        assertEquals(
            SpecialFunction.MOD_ALT,
            HunminNativeBridge.nativeLayerSpecialChord(layer, SpecialFunction.VOICE),
        )
    }

    @Test
    fun `a stored override wins on a fresh adapter and the default chord stops resolving`() {
        val store = SpecialMapStore()
        SpecialBindings.set(store, SpecialFunction.AUTOSWITCH, SpecialFunction.MOD_GUI)

        val adapter = HunminAdapter(ctx, "sin3-p2", "qwerty", "word")
        assertTrue("the adapter layer must be usable", adapter.isUsable)
        SpecialBindings.apply(adapter, store)

        assertEquals(
            "the dialog reads back the engine's bound value",
            SpecialFunction.MOD_GUI,
            adapter.specialChord(SpecialFunction.AUTOSWITCH),
        )
        assertEquals(
            "the ruled default was replaced",
            0,
            adapter.special(0, 0, SpecialFunction.MOD_CTRL),
        )
        assertEquals(
            "the new chord is bound (no host registered -> refused, not 'not ours')",
            -1,
            adapter.special(0, 0, SpecialFunction.MOD_GUI),
        )
        adapter.close()
    }

    @Test
    fun `the configured language key is recognized under modifiers and a plain press is the toggle`() {
        val store = SpecialMapStore()
        KeyBindings.set(store, KeyAction.HANGUL_ENG, KeyCombo(KeyEvent.KEYCODE_F12, 0))
        assertTrue(
            "a configured key that is not a platform alternate is still the language key",
            KeyBindings.isLanguageKey(store, KeyEvent.KEYCODE_F12),
        )
        assertFalse(
            "an unrelated key is not the language key",
            KeyBindings.isLanguageKey(store, KeyEvent.KEYCODE_F1),
        )

        /* The engine classifier: language_key + a bound chord is CHORD (4),
         * language_key alone is TOGGLE (2) whatever modifiers are held. */
        assertEquals(
            4,
            HunminNativeBridge.nativeLayerClassify(
                layer, 0, 0, SpecialFunction.MOD_CTRL, 0, false, true,
            ),
        )
        assertEquals(
            2,
            HunminNativeBridge.nativeLayerClassify(layer, 0, 0, 0, 0, false, true),
        )
    }
}
