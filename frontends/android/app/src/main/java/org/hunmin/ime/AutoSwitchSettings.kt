/*
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * AutoSwitchSettings — the engine's automatic-switch state, for a settings
 * screen that may be open while no IME engine is live.
 *
 * The Android IME keeps its engine per editor and throws it away between
 * fields, so the system settings screen can be reached with no layer in the
 * process. It still has to show the value the engine holds, the key the engine
 * names, and B3's data answer (docs/SPEC-MODES.md §ReqMode13). This class builds
 * the same kind of layer the IME builds, hands it the stored read-back, and
 * reports what the ENGINE settled on -- a refused ON reads as 0, never as the
 * request.
 *
 * The stored boolean is a cache of the engine's read-back, not a second
 * setting: it is written from [write]'s answer, and the value shown always
 * comes back through `hunmin_buffered_preedit_get_option` after the layer has
 * had its say.
 *
 * It takes plain files and lambdas rather than an Android Context so tier E1
 * can drive it on a JVM with the host JNI shim, the same way AutoSwitchTest
 * drives the adapter.
 */
package org.hunmin.ime

import java.io.File

internal class AutoSwitchSettings(
    dataDir: File,
    private val readStored: () -> Boolean,
    private val writeStored: (Boolean) -> Unit,
    /* The platform's name for the key the person configured as 한/영
     * (docs/SPEC-MODES.md §MODES-key-assignment, ruled 2026-12-13, issue #375). The lambda keeps the
     * store out of this class -- it only needs the word, and the default is what
     * an install with nothing configured shows. */
    private val languageKeyName: () -> String = { "한/영" },
    /** The stored function->modifier overrides (#375): an offline probe layer
     *  has to be seeded the way the IME's layer is, or the row would name the
     *  engine default while the live IME honours the person's choice. */
    private val readBindings: () -> Map<Int, Int> = { emptyMap() },
) : AutoCloseable {

    private var ctx: Long = 0
    private var layer: Long = 0

    init {
        ctx = HunminNativeBridge.nativeCtxNew(dataDir.absolutePath)
        if (ctx != 0L) {
            layer = HunminNativeBridge.nativeLayerNew(
                ctx,
                HunminInputMethodService.DEFAULT_LAYOUT,
                HunminInputMethodService.DEFAULT_LATIN_LAYOUT,
                "word",
            )
        }
        if (layer != 0L) {
            for ((fn, mods) in readBindings()) {
                HunminNativeBridge.nativeLayerSpecialBind(layer, fn, mods)
            }
            /* Seed the fresh layer with the last answer and record what the
             * engine made of it. A stored ON on an install that lost its modes
             * data is refused here, exactly as the service's restore path
             * refuses it, so the row cannot promise a state the judgement will
             * not use. */
            HunminNativeBridge.nativeLayerSetOption(
                layer,
                OPTION,
                if (readStored()) 1 else 0,
            )
            writeStored(option() == 1)
        }
    }

    /** The four facts ReqMode13's surface B has to display; dataStatus is the
     *  combined #482 status enum naming the specific missing/broken component. */
    data class State(
        val on: Int?,
        val key: String,
        val dataPresent: Boolean,
        val dataStatus: Int = 0,
    ) {
        val usable: Boolean get() = on != null && dataPresent
    }

    /** Read-only: the layer already carries the stored value since [init]. */
    fun state(): State {
        if (layer == 0L) return State(null, "", false, DATA_ERROR)
        val status = HunminNativeBridge.nativeCtxAutoswitchDataStatus(ctx)
        return State(
            on = option(),
            key = SpecialFunction.chordLabel(
                HunminNativeBridge.nativeLayerSpecialChord(
                    layer,
                    SpecialFunction.AUTOSWITCH,
                ),
                languageKeyName(),
            ),
            dataPresent = HunminNativeBridge.nativeCtxAutoswitchDataPresent(ctx),
            dataStatus = status,
        )
    }

    /**
     * Ask for [on] and return the engine's answer. The request is never
     * echoed: B3's gate can refuse ON, and the value stored is the read-back.
     */
    fun write(on: Boolean): State {
        if (layer == 0L) return state()
        HunminNativeBridge.nativeLayerSetOption(layer, OPTION, if (on) 1 else 0)
        writeStored(option() == 1)
        return state()
    }

    private fun option(): Int? =
        if (layer == 0L) null
        else HunminNativeBridge.nativeLayerGetOption(layer, OPTION)?.firstOrNull()

    override fun close() {
        if (layer != 0L) HunminNativeBridge.nativeLayerFree(layer)
        if (ctx != 0L) HunminNativeBridge.nativeCtxFree(ctx)
        layer = 0
        ctx = 0
    }

    companion object {
        const val OPTION = "autoswitch"
        const val DATA_READY = 0
        const val DATA_MODES_MISSING = 1
        const val DATA_MODES_BROKEN = 2
        const val DATA_RECOGNITION_MISSING = 3
        const val DATA_RECOGNITION_BROKEN = 4
        const val DATA_ERROR = 5
    }
}
