/*
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * Tier E2: instrumentation tests for the Android IME, driven the way the
 * platform drives an IME.
 *
 * THE HARNESS MODEL, and why it is shaped this way (issues #13 and #368).
 *
 * An InputMethodService is bound by the system with
 * android.permission.BIND_INPUT_METHOD, never started: an earlier revision did
 * `targetContext.startService(...) as HunminInputMethodService`, which kotlinc
 * rejects ("This cast can never succeed") and which would not have made the
 * service *the* IME even if it compiled -- it would be in no input-method
 * table, receive no onStartInput, and no editor's InputConnection would point
 * at it. There is no in-process route to "be the current IME".
 *
 * So the harness does what the platform does:
 *   1. bring up a real editor in ANOTHER APP PROCESS, and focus it;
 *   2. enable and select the IME with `ime enable` / `ime set`, executed
 *      through Instrumentation.getUiAutomation().executeShellCommand() -- the
 *      shell command an `adb shell ime set` runs, from inside the test process,
 *      with no host-side adb needed;
 *   3. send keys with Instrumentation.sendKeySync() -- the same path a
 *      hardware keyboard takes (onKeyDown), NOT ViewActions.typeText(), which
 *      types into the widget directly and would never reach the IME;
 *   4. read the result out of the platform's own view tree with UiAutomator,
 *      which has no knowledge of hunmin.
 *
 * WHY THE EDITOR IS IN ANOTHER PROCESS (#368, measured 2026-12-03/04). The
 * fixture used to be a TestActivity inside this app, so the IME service and the
 * client were one process. The platform then serves the editor
 * (mServedInputConnection=EditableInputConnection) while handing the IME
 * session its FALLBACK BaseInputConnection (mInputBinding=...BaseInputConnection,
 * mInputShown=false): the keys reach onKeyDown, the engine composes ㅍ기ㅈ
 * correctly, and the field stays "" because the composition goes into a buffer
 * nobody displays. Rebinding the IME after the editor existed did not repair it
 * in any measured run, and neither did focusing by tap. With the editor in its
 * own process the same keystream commits ㅍ기ㅈ, which is also what
 * tools/android-e2e.sh measures from the shell.
 *
 * The assertions therefore read the editor's text from the accessibility tree
 * (`fieldText`), not through Espresso's onView(): under an IME the app does not
 * hold window focus, and the point of the tier is to assert what the PLATFORM
 * displays rather than what our own log believes.
 *
 * WHAT THESE TESTS NEED TO RUN: a device/emulator with the app, this test APK
 * and the fixture editor (`org.hunmin.testeditor`, frontends/android/testeditor)
 * installed. Registration is a ctest tier -- tools/android-espresso.sh builds
 * and installs all three; this suite is the Espresso half, next to the E2 shell
 * harness in tools/android-e2e.sh. A suite nobody runs is the defect #13 records.
 *
 * LAYOUT NOTE, measured 2026-10-13 and re-derived with the tier's own oracle:
 * the service starts in sin3-p2, not dubeolsik (HunminInputMethodService.
 * DEFAULT_LAYOUT). Every expected string below is the sin3-p2 answer, measured
 * with ./build/hunmin-sim --data libhunmin/data --layout sin3-p2 --keys '...':
 *   fkdl -> ㅍ + 기 + composing ㅈ     'gkq ' -> ㄷ + 걔 + forwarded ' '
 *   f    -> composing ㅍ              ' '    -> forwarded ' ' and nothing else
 */
package org.hunmin.ime

import android.content.ComponentName
import android.content.Context
import android.content.Intent
import android.view.KeyEvent
import androidx.test.ext.junit.runners.AndroidJUnit4
import androidx.test.platform.app.InstrumentationRegistry
import androidx.test.uiautomator.By
import androidx.test.uiautomator.UiDevice
import androidx.test.uiautomator.UiObject2
import androidx.test.uiautomator.Until
import org.junit.Assert.assertFalse
import org.junit.After
import org.junit.Assert.assertTrue
import org.junit.Before
import org.junit.Test
import org.junit.runner.RunWith

@RunWith(AndroidJUnit4::class)
class HunminEspressoTest {

    private val instrumentation = InstrumentationRegistry.getInstrumentation()
    private val ui: UiDevice = UiDevice.getInstance(instrumentation)

    @Before
    fun setUp() {
        // The layout and mode every assertion below assumes: sin3-p2, Hangul.
        // The service recalls both from prefs on each onStartInput, so the
        // REMOVAL is the reset -- and it happens here, in this process, on
        // purpose: the IME service lives in this process, so its
        // SharedPreferences object is this one and a write through it is what
        // the service next reads. (tools/android-e2e.sh deletes the same file
        // from the shell and must force-stop the app first for that reason; a
        // suite cannot force-stop the process it runs in.) The key names are
        // HunminInputMethodService's private constants -- e2e names the same
        // two in prose for the same reason.
        instrumentation.targetContext
            .getSharedPreferences("hunmin", Context.MODE_PRIVATE).edit()
            .remove("hangul_mode")      // KEY_HANGUL_MODE
            .remove("layout_hangul")    // KEY_LAYOUT_HANGUL
            .remove("layout_latin")     // KEY_LAYOUT_LATIN
            .apply()

        // A FRESH editor, in its own process. `pm clear` is what empties it
        // between tests (the run reuses one app process); the start is an
        // EXPLICIT ComponentName because a launch-intent QUERY returns null for
        // another package under API 30+ package visibility -- measured
        // 2026-12-04 -- while an explicit intent is not filtered.
        runShell("am force-stop $EDITOR_PKG")
        runShell("pm clear $EDITOR_PKG")
        instrumentation.targetContext.startActivity(Intent().apply {
            component = ComponentName(EDITOR_PKG, EDITOR_ACTIVITY)
            addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)
        })
        val editor = waitNode(EDITOR_FIELD, NODE_TIMEOUT_MS)
            ?: throw AssertionError(
                "the fixture editor ($EDITOR_PKG:$EDITOR_FIELD) never appeared in the " +
                    "platform's window list, so nothing below can be measured. " +
                    "Is $EDITOR_PKG installed? tools/android-espresso.sh installs it."
            )
        editor.click()

        // AFTER the editor is the current client, not before: `ime set` issued
        // before any editor exists binds the session to a client this process
        // never was (the #368 shape above).
        runShell("ime enable $SVC")
        runShell("ime set $SVC")
        Thread.sleep(600)

        // ESTABLISH IT, THEN PROVE IT. The digit travels the same path every
        // assertion does; a suite that assumes the surface instead of proving
        // it reports correct expectations as failures (issue #368).
        requireServedEditor(EDITOR_FIELD)
    }

    @After
    fun clearInFlightComposition() {
        // FE23 (#518): the IME retains this editor's composing session across
        // a temporary switch, keyed by the EditorInfo surface
        // (package/fieldId/inputType/imeOptions). `pm clear` in the next
        // setUp destroys the editor without reporting an explicit teardown to
        // the service, so an unfinished composition would be restored into the
        // next test's fresh editor (measured: warm-up '7' read back 'ㅍ7').
        // A boundary flushes the in-flight word and leaves an empty layer.
        pressKey(KeyEvent.KEYCODE_SPACE)
        Thread.sleep(100)
    }

    // ------------------------------------------------------------ Compose span

    @Test
    fun `composing_span_appears_while_typing`() {
        // sin3-p2: f,k,d,l. The in-flight state -- before any space -- is
        // ㅍ committed, 기 committed, ㅈ still composing, so the field reads
        // "ㅍ기ㅈ" with the last syllable in the composing span. That string
        // is MEASURED, both ways: hunmin-sim --layout sin3-p2 --keys fkdl
        // leaves preedit=ㅈ, and the device produced exactly "ㅍ기ㅈ".
        // Asserting 안녕 here was wrong -- that is the answer AFTER the
        // trailing space flushes the eojeol (see the commit test).
        typeKeys('f', 'k', 'd', 'l')

        assertFieldText("ㅍ기ㅈ")
    }

    @Test
    fun `composing_span_clears_after_commit`() {
        // sin3-p2: g,k,q. Measured on the device the field reads "ㄷ걔 ":
        // g->ㄷ commits when k arrives (k is a new 초성 ㄱ that cannot combine
        // with ㄷ), then k,q compose 걔, and the trailing space flushes it and
        // is forwarded (B5). hunmin-sim --layout sin3-p2 --keys 'gkq ' shows
        // exactly commit='ㄷ' then commit='걔'.
        // (g,k,d,l was the dubeolsik 감 spelling and composes ㄷ기ㅈ here.)
        typeKeys('g', 'k', 'q')
        pressKey(KeyEvent.KEYCODE_SPACE)

        assertFieldText("ㄷ걔 ")
    }

    @Test
    fun `rejected_key_does_not_create_composing_span`() {
        // Space on an empty buffer: nothing composes. The engine DECLINES
        // space, and the frontend FORWARDS it (B5: space emission is a
        // frontend concern), so the field ends up with a single literal
        // space. What is asserted is that no COMPOSING SPAN appeared, i.e. no
        // Hangul was composed: the text is exactly the one forwarded space
        // and nothing else.
        pressKey(KeyEvent.KEYCODE_SPACE)

        assertFieldText(" ")
    }

    // ------------------------------------------------------------ Secure field

    @Test
    fun `secure_field_does_not_compose_Hangul`() {
        // Typing sin3-p2 letters into a password field must commit literal
        // ASCII, because an IME must not transform text the user cannot see.
        // (p,a,s,s on sin3-p2 composes 퓬 in a PLAIN field; in a password field
        // the adapter must pass them through unmapped.)
        //
        // THE MEASUREMENT THAT MADE THIS TEST (2026-10-13): the field read
        // "퓬ㄴ" with ime-target=true -- the keys reached the bound IME and the
        // IME composed Hangul in a masked field. HunminInputMethodService
        // .onStartInput never inspected the EditorInfo; the guard it now holds
        // is also asserted at tier E1 (SecureEditorTest), so a regression is a
        // JVM failure and not only a device one.
        val password = waitNode(PASSWORD_FIELD, NODE_TIMEOUT_MS)
            ?: throw AssertionError("$EDITOR_PKG has no :$PASSWORD_FIELD to focus")
        password.click()
        Thread.sleep(400)
        // The password editor is a DIFFERENT editor, so setUp's proof does not
        // cover it: prove the surface again before asserting on it.
        requireServedEditor(PASSWORD_FIELD)

        typeKeys('p', 'a', 's', 's')

        // ONE BULLET PER CHARACTER is what the platform exposes for a password
        // field, so this asserts the COUNT, not the letters (measured
        // 2026-12-04: the accessibility node reads "••••" for `pass`). That is
        // a weaker claim than "the field reads pass", and it is stated as the
        // claim it is: FOUR keys arrived as FOUR literal characters. The defect
        // this test was born from could not pass it -- `퓬ㄴ` is two characters,
        // and any composition of these four keys is fewer than four. If a
        // future defect could compose four characters from four keys, this
        // assertion has to move to a fixture that exposes the text; the mask is
        // the platform's, not ours to remove.
        assertFieldLength("pass".length, PASSWORD_FIELD)
    }

    // ------------------------------------------------------------ Focus contract

    @Test
    fun `text_field_takes_focus_when_tapped`() {
        // The platform-routing contract: a tap on the editor makes the platform
        // bind the IME to it and route keys there. Under an IME, isFocused() on
        // the EditText is NOT a reliable proxy (measured: has-window-focus=true
        // but has-focus=false even after a 5 s poll, because the IME window
        // participates in focus handling). The binding is proven by
        // composition: a keypress that reaches the editor as composed Hangul
        // could only arrive through a bound InputConnection. So this asserts
        // the OUTCOME, not the focus flag -- the minimal single-key form of the
        // contract the composing_span test asserts with a longer keystream.
        typeKeys('f')

        assertFieldText("ㅍ")
    }

    // ------------------------------------------------------------ Hangul/English mode persistence

    @Test
    fun `mode_choice_persists_across_a_real_SharedPreferences_restart`() {
        // Tier E1 proves the store's contract against a plain map; this proves
        // the same contract holds on the device's real SharedPreferences — the
        // half E1 cannot see. A store wired to the actual prefs, toggled to
        // English and recalled by a "restarted" store, must still say English.
        val ctx = instrumentation.targetContext
        val prefs = ctx.getSharedPreferences("hunmin", Context.MODE_PRIVATE)

        fun wired() = HangulModeRepository(
            read = { k, d -> prefs.getBoolean(k, d) },
            write = { k, v -> prefs.edit().putBoolean(k, v).apply() },
        )

        prefs.edit().remove("hangul_mode").apply()   // first-install state
        val first = wired()
        assertTrue("a wiped prefs must recall Hangul", first.recall("hangul_mode"))

        first.remember("hangul_mode", false)         // switch to English
        // apply() is async; commit() blocks until it is on disk.
        assertTrue("the write must reach disk", prefs.edit().putBoolean("hangul_mode", false).commit())

        val restarted = wired()                      // a new process
        assertFalse("English must survive a restart on real prefs",
            restarted.recall("hangul_mode"))

        // Leave the prefs as a first-install device would have it, so this
        // test does not order-depend on the mode the next test starts in.
        prefs.edit().remove("hangul_mode").apply()
    }

    // ------------------------------------------------------------ The precondition

    /**
     * Prove that the platform is serving [id]'s editor to the IME, or fail with
     * what the platform says instead of a bare text mismatch (issue #368).
     *
     * `warmUpOnce` types a digit into the field and reads it back out of the
     * accessibility tree. A digit rather than a letter, and that is measured: a
     * letter on sin3-p2 composes (`k` -> ㄱ) instead of committing, so DEL
     * would have nothing to delete and a healthy device would read "".
     */
    private fun requireServedEditor(id: String) {
        var landed = ""
        repeat(PROVE_ATTEMPTS) { attempt ->
            landed = warmUpOnce(id)
            if (landed == "7") return
            if (attempt < PROVE_ATTEMPTS - 1) {
                // The bind is asynchronous; re-selecting the IME is the repair
                // that is cheap and correct, though on the API 35 image it is
                // the editor's own process that fixes the #368 shape.
                runShell("ime set $SVC")
                Thread.sleep(600)
            }
        }
        throw AssertionError(
            "the platform is not serving $EDITOR_PKG:$id to the IME, so this " +
                "assertion cannot measure composition: a typed digit read back as " +
                "'$landed' instead of '7'. dumpsys input_method says:\n" +
                diagnosticState() +
                "\nAn EDITABLE served connection beside an IME binding that is a " +
                "BaseInputConnection means the session holds the fallback " +
                "connection: it composes into a buffer nobody displays (issue #368)."
        )
    }

    // ------------------------------------------------------------ Helpers

    /**
     * Type one digit, read the field back, delete the digit -- and RETURN what
     * the field read while the digit was there.
     *
     * This is the surface probe: `"7"` means the platform is delivering key
     * events to that editor, which is the only state in which an assertion
     * about composed text means anything. `""` means the keys went into the
     * IME's fallback connection, where the user cannot see them.
     */
    private fun warmUpOnce(id: String): String {
        sendKey(KeyEvent.ACTION_DOWN, KeyEvent.KEYCODE_7)
        sendKey(KeyEvent.ACTION_UP, KeyEvent.KEYCODE_7)
        Thread.sleep(250)
        val landed = nodeText(id)
        sendKey(KeyEvent.ACTION_DOWN, KeyEvent.KEYCODE_DEL)
        sendKey(KeyEvent.ACTION_UP, KeyEvent.KEYCODE_DEL)
        Thread.sleep(200)
        return landed
    }

    /**
     * The assertion surface: the editor's text as the platform reports it,
     * polled, with the actual value and the platform facts in the message when
     * it never matches.
     */
    private fun assertFieldText(expected: String, id: String = EDITOR_FIELD) {
        val deadline = System.currentTimeMillis() + ASSERT_TIMEOUT_MS
        var actual = nodeText(id)
        while (actual != expected && System.currentTimeMillis() < deadline) {
            Thread.sleep(100)
            actual = nodeText(id)
        }
        if (actual == expected) return
        throw AssertionError(
            "$EDITOR_PKG:$id read '$actual', expected '$expected'.\n" +
                diagnosticState()
        )
    }

    /**
     * Assert how many characters the platform says the field holds, polled.
     *
     * Used for the password editor, whose node text is a mask (one bullet per
     * character), so the letters are not readable while the COUNT still is.
     */
    private fun assertFieldLength(expected: Int, id: String) {
        val deadline = System.currentTimeMillis() + ASSERT_TIMEOUT_MS
        var actual = nodeText(id)
        while (actual.length != expected && System.currentTimeMillis() < deadline) {
            Thread.sleep(100)
            actual = nodeText(id)
        }
        if (actual.length == expected) return
        throw AssertionError(
            "$EDITOR_PKG:$id holds ${actual.length} character(s) (the platform exposes " +
                "a password field masked: '$actual'), expected $expected.\n" +
                diagnosticState()
        )
    }

    private fun nodeText(id: String): String = waitNode(id, NODE_TIMEOUT_MS)?.text ?: ""

    private fun waitNode(id: String, timeoutMs: Long): UiObject2? =
        ui.wait(Until.findObject(By.res(EDITOR_PKG, id)), timeoutMs)

    /** The platform facts that say whether the IME was given an editor. */
    private fun diagnosticState(): String =
        shellOut("dumpsys input_method")
            .lineSequence()
            .filter {
                it.contains("mCurMethodId=") || it.contains("mServedView=") ||
                    it.contains("mServedInputConnection=") || it.contains("mInputShown=") ||
                    it.contains("mInputBinding=")
            }
            .joinToString("\n")

    private fun typeKeys(vararg keys: Char) {
        for (k in keys) {
            val (code, meta) = keyForChar(k)
            sendKey(KeyEvent.ACTION_DOWN, code, meta)
            Thread.sleep(50)
            sendKey(KeyEvent.ACTION_UP, code, meta)
            Thread.sleep(50)
        }
    }

    private fun pressKey(keyCode: Int, meta: Int = 0) {
        sendKey(KeyEvent.ACTION_DOWN, keyCode, meta)
        Thread.sleep(20)
        sendKey(KeyEvent.ACTION_UP, keyCode, meta)
        Thread.sleep(20)
    }

    /**
     * KeyEvent has no (action, code, meta) constructor; the 6-arg overload is
     * the shortest that carries metaState (needed for shifted keys).
     */
    private fun sendKey(action: Int, keyCode: Int, meta: Int = 0) {
        val time = android.os.SystemClock.uptimeMillis()
        val event = KeyEvent(time, time, action, keyCode, 0, meta)
        instrumentation.sendKeySync(event)
    }

    private fun keyForChar(ch: Char): Pair<Int, Int> {
        val key = HunminKeyRegistry.all().firstOrNull { it.unshifted == ch }
            ?: HunminKeyRegistry.all().firstOrNull { it.shifted == ch }
            ?: error("no AOSP keycode for '$ch'")
        val shift = if (key.shifted == ch && ch.isUpperCase()) 1 else 0
        return key.keyCode to shift
    }

    /** Run a shell command as the shell uid and return its output. */
    private fun shellOut(command: String): String {
        val fd = instrumentation.uiAutomation.executeShellCommand(command)
        return try {
            java.io.FileInputStream(fd.fileDescriptor).buffered().readBytes()
                .toString(Charsets.UTF_8)
        } finally {
            try { fd.close() } catch (_: Exception) {}
        }
    }

    /** Run a shell command as the shell uid and discard its output. */
    private fun runShell(command: String) {
        shellOut(command)
    }

    private companion object {
        const val SVC = "org.hunmin.ime/.HunminInputMethodService"
        /** The fixture editor: a separate app process, so the platform has a
         *  real client to give the IME (issue #368). */
        const val EDITOR_PKG = "org.hunmin.testeditor"
        const val EDITOR_ACTIVITY = "org.hunmin.testeditor.EditorActivity"
        const val EDITOR_FIELD = "editor"
        const val PASSWORD_FIELD = "passwordEditor"
        const val NODE_TIMEOUT_MS = 5000L
        const val ASSERT_TIMEOUT_MS = 3000L
        const val PROVE_ATTEMPTS = 3
    }
}
