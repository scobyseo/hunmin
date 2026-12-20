/*
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * PointerTrackingRoot — the input-view root that counts simultaneously active
 * pointers during one keycap gesture (#463 §6, #367). A second finger landing
 * after the keycap's DOWN is counted because the root's dispatchTouchEvent
 * sees every pointer before the child listener does.
 */
package org.hunmin.ime

import android.content.Context
import android.view.MotionEvent
import android.widget.LinearLayout

class PointerTrackingRoot(context: Context) : LinearLayout(context) {
    var gestureDownEventTime: Long = -1L
        private set
    var gestureMaxPointers: Int = 0
        private set
    var downPointerId: Int = -1
        private set
    var downPressure: Float? = null
        private set
    var downSize: Float? = null
        private set

    private val active = HashSet<Int>()

    override fun dispatchTouchEvent(ev: MotionEvent): Boolean {
        when (ev.actionMasked) {
            MotionEvent.ACTION_DOWN -> {
                active.clear()
                active.add(ev.getPointerId(0))
                gestureDownEventTime = ev.eventTime
                gestureMaxPointers = 1
                downPointerId = ev.getPointerId(0)
                val tool = ev.getToolType(0)
                if (tool == MotionEvent.TOOL_TYPE_FINGER) {
                    val size = maxOf(ev.getTouchMajor(0), ev.getTouchMinor(0))
                    if (size > 0f) {
                        downPressure = ev.getPressure(0)
                        downSize = size
                    } else {
                        downPressure = null
                        downSize = null
                    }
                } else {
                    downPressure = null
                    downSize = null
                }
            }
            MotionEvent.ACTION_POINTER_DOWN -> {
                val idx = ev.actionIndex
                active.add(ev.getPointerId(idx))
                if (active.size > gestureMaxPointers) gestureMaxPointers = active.size
            }
        }
        val handled = super.dispatchTouchEvent(ev)
        when (ev.actionMasked) {
            MotionEvent.ACTION_POINTER_UP -> {
                active.remove(ev.getPointerId(ev.actionIndex))
            }
            MotionEvent.ACTION_UP, MotionEvent.ACTION_CANCEL -> {
                active.clear()
            }
        }
        return handled
    }
}
