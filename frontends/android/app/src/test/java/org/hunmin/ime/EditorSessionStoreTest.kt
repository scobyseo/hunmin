/*
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * Tier E1: the pure editor-session retention decisions for FE23 (issue #518). These are the same decisions the service uses when
 * Android calls onStartInput(onFinishInput) around an app/window switch.
 */
package org.hunmin.ime

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotSame
import org.junit.Assert.assertSame
import org.junit.Assert.assertTrue
import org.junit.Test

class EditorSessionStoreTest {
    private class Payload(val name: String)

    private fun key(
        pkg: String = "app",
        field: Int = 1,
        inputType: Int = 1,
        imeOptions: Int = 0,
    ) = EditorKey.of(pkg, field, inputType, imeOptions)

    @Test
    fun sameEditorRestartKeepsTheActiveSessionAndRetiresNothing() {
        val store = EditorSessionStore<Payload>()
        val first = store.startInput(key(), restarting = false) { Payload("A") }
        assertEquals(StartInputAction.NEW_EDITOR, first.action)
        val active = first.session
        val restart = store.startInput(key(), restarting = true) { error("must not create") }
        assertEquals(StartInputAction.KEEP_ACTIVE, restart.action)
        assertSame(active, restart.session)
        assertTrue(restart.retired.isEmpty())
    }

    @Test
    fun finishThenReturnSameEditorRestoresTheSameSession() {
        val store = EditorSessionStore<Payload>()
        val created = ArrayList<Payload>()
        val first = store.startInput(key()) { Payload("A").also { created.add(it) } }
        assertEquals(StartInputAction.NEW_EDITOR, first.action)
        val a = first.session
        // A temporary app switch: onFinishInput parks A; B is another app.
        assertTrue(store.finishInput().isEmpty())
        assertEquals(1, store.retainedCount)
        val bDecision = store.startInput(key(pkg = "other", field = 7)) {
            Payload("B").also { created.add(it) }
        }
        assertEquals(StartInputAction.NEW_EDITOR, bDecision.action)
        assertNotSame(a, bDecision.session)
        assertEquals("A keeps its own object while B is active", 1, store.retainedCount)
        // Returning to A restores the exact retained session, not a new one.
        assertTrue(store.finishInput().isEmpty())
        val back = store.startInput(key()) { error("must restore A, not create") }
        assertEquals(StartInputAction.RESTORE_RETAINED, back.action)
        assertSame(a, back.session)
        assertEquals(2, created.size)
    }

    @Test
    fun nonRestartingSameKeyReplacesAndRetiresTheOldActiveSession() {
        val store = EditorSessionStore<Payload>()
        val old = store.startInput(key()) { Payload("old") }.session
        val fresh = store.startInput(key(), restarting = false) { Payload("fresh") }
        assertEquals(StartInputAction.NEW_EDITOR, fresh.action)
        assertNotSame(old, fresh.session)
        assertEquals(listOf(old), fresh.retired)
        // The retired old session is not also retained for a later restore.
        assertEquals(0, store.retainedCount)
    }

    @Test
    fun boundedRetentionEvictsOldestSessionsExactlyOnce() {
        val store = EditorSessionStore<Payload>(maxRetained = 2)
        fun start(name: String): StartInputDecision<Payload> =
            store.startInput(key(pkg = name)) { Payload(name) }
        val a = start("A").session
        store.finishInput()
        val b = start("B").session
        store.finishInput()
        val c = start("C")
        assertEquals(StartInputAction.NEW_EDITOR, c.action)
        assertTrue(c.retired.isEmpty())
        assertEquals(2, store.retainedCount) // A and B, C active
        // Park C: retained A, B, C exceeds 2, so the oldest (A) is retired.
        assertEquals(listOf(a), store.finishInput())
        assertEquals(2, store.retainedCount)
        val d = start("D")
        assertTrue(d.retired.isEmpty())
        assertEquals(2, store.retainedCount) // B and C; D active
        // closeAll returns the remaining live/retained sessions once.
        val all = store.closeAll()
        assertEquals(3, all.size) // B, C, D
        assertEquals(3, all.toSet().size)
        assertFalse(all.contains(a))
        assertTrue(all.contains(b))
        assertTrue(all.contains(d.session))
        assertTrue(store.closeAll().isEmpty())
    }

    @Test
    fun editorKeyUsesAllEditorInfoIdentityFields() {
        val a = key(pkg = "app", field = 1, inputType = 1, imeOptions = 0)
        assertNotSame(a, key(pkg = "app", field = 2, inputType = 1, imeOptions = 0))
        assertNotSame(a, key(pkg = "app", field = 1, inputType = 2, imeOptions = 0))
        assertNotSame(a, key(pkg = "app", field = 1, inputType = 1, imeOptions = 1))
        assertNotSame(a, key(pkg = "other", field = 1, inputType = 1, imeOptions = 0))
        assertEquals(a, key(pkg = "app", field = 1, inputType = 1, imeOptions = 0))
        assertEquals(EditorKey.of(null, 0, 0, 0), EditorKey.of("", 0, 0, 0))
    }

    @Test
    fun peekRetainedReturnsTheParkedSessionWithoutRemovingIt() {
        val store = EditorSessionStore<Payload>()
        val a = store.startInput(key()) { Payload("A") }.session
        store.finishInput()
        assertSame(a, store.peekRetained(key()))
        assertEquals(1, store.retainedCount)
    }

    @Test
    fun discardRetainedRemovesAndReturnsTheSessionForClosing() {
        val store = EditorSessionStore<Payload>()
        val a = store.startInput(key()) { Payload("A") }.session
        store.finishInput()
        assertSame(a, store.discardRetained(key()))
        assertEquals(0, store.retainedCount)
        // A second discard is a no-op, not a second close.
        assertEquals(null, store.discardRetained(key()))
    }

    @Test
    fun discardOnFinishRetiresTheActiveSessionWithoutParkingIt() {
        val store = EditorSessionStore<Payload>()
        val secure = store.startInput(key()) { Payload("secure") }.session
        // FE23 secure-field reset / explicit teardown: finish with retain=false
        // returns the session for closing and leaves nothing parked.
        assertEquals(listOf(secure), store.finishInput(retain = false))
        assertEquals(0, store.retainedCount)
        assertEquals(null, store.peekRetained(key()))
        assertTrue(store.closeAll().isEmpty())
        // The discarded editor is not restored on the next start of the key.
        val next = store.startInput(key()) { Payload("fresh") }
        assertEquals(StartInputAction.NEW_EDITOR, next.action)
        assertNotSame(secure, next.session)
    }

    @Test
    fun discardActiveOnSwitchRetiresTheOldSessionInsteadOfParkingIt() {
        val store = EditorSessionStore<Payload>()
        val secure = store.startInput(key()) { Payload("secure") }.session
        val other = store.startInput(key(pkg = "other"), discardActive = true) { Payload("other") }
        assertEquals(StartInputAction.NEW_EDITOR, other.action)
        assertEquals(listOf(secure), other.retired)
        assertEquals(0, store.retainedCount)
        assertEquals(null, store.peekRetained(key()))
    }

    @Test
    fun restartWithChangedKeyKeepsTheLiveSessionAndDropsTheStaleParkedAlias() {
        val store = EditorSessionStore<Payload>()
        // An earlier editor that used inputType=2 was parked under that key.
        val stale = store.startInput(key(inputType = 2)) { Payload("stale") }.session
        store.finishInput()
        // The live editor currently runs under inputType=1.
        val live = store.startInput(key(inputType = 1)) { Payload("live") }.session
        // AOSP restarts the SAME live editor with a changed tuple (e.g. password
        // visibility toggle) that collides with the old parked key.
        val restart = store.startInput(key(inputType = 2), restarting = true) {
            error("restart must keep the live session")
        }
        assertEquals(StartInputAction.KEEP_ACTIVE, restart.action)
        assertSame(live, restart.session)
        assertEquals(listOf(stale), restart.retired)
        // The stale alias is removed; the live session is re-keyed, not parked.
        assertEquals(0, store.retainedCount)
    }
}
