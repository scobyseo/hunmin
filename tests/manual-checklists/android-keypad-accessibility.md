# Android — the soft keypad's accessibility, haptics and landscape (issue #296, TRACK-android-keypads-4)

**A device checklist for the three things a JVM tier cannot hear, feel or
rotate.** What the host and the emulator already prove: the announced name of
every keycap and the identity channel (the end-to-end tier, `tools/keycap-accessibility-check.py`),
one `KEYBOARD_TAP` per press with the platform's own vibration record read in
both switch arms, and the landscape grid's share of the display after a real
rotation (`tools/keypad-geometry-check.py`). Below is what only a person with a
screen reader and a hand can measure: **what TalkBack actually says**, whether
the vibration is perceptible, and whether landscape typing is comfortable.

Record the result as a measurement: device, Android version, TalkBack version,
date, and what happened. A step that fails is a finding, not a verdict about the
design (AGENTS.md, "Working rules").

## Setup

```sh
cd frontends/android && ./gradlew :app:assembleDebug
adb install -r -g app/build/outputs/apk/debug/hunmin-*-debug.apk
adb shell ime enable org.hunmin.ime/.HunminInputMethodService
adb shell ime set    org.hunmin.ime/.HunminInputMethodService
```

TalkBack: Settings → Accessibility → TalkBack → On. On an emulator with no
TalkBack installed, `adb install` the Accessibility Suite APK first — the AVD
image used for the end-to-end tier does ship it
(`com.google.android.marvin.talkback`), and the tier's dumps do not depend on
it being enabled.

Haptics switch: Settings → Sound & vibration → Vibration & haptics → **Keyboard
vibration** (writes `Settings.System.keyboard_vibration_enabled`). Confirm the
device's current values before starting:

```sh
adb shell settings get system keyboard_vibration_enabled   # the IME's gate
adb shell settings get system haptic_feedback_enabled      # the platform's gate
```

The soft keypad shows only without a physical keyboard (KP12), or with the
platform's own opt-in: `adb shell settings put secure show_ime_with_hard_keyboard 1`.

## Steps

### Accessibility names (KP20)

1. **Every key announces what it types.** With TalkBack on, focus (swipe right)
   the letter keys in 두벌식 mode: each says its jamo (`ㅂ`, `ㅈ`, `ㄷ`…), not a
   token such as `key:q` and not the English letter.
2. **Functional keys announce their action.** `쉬프트`, `지우기`, `스페이스`,
   `엔터`, `한/영 전환`, `기호` — never `⇧`, `⌫`, or `fn:shift`.
3. **The armed shift reports its state.** Double-tap 쉬프트: the focus lands
   back on the same key and it is announced as selected/켜짐 (TalkBack's wording
   for the node's selected state), and the character keys now announce `ㅃ`/`!`/
   `?` — the alternate they will type (KP16's promise).
4. **Activation works through the screen reader.** Double-tapping any key with
   TalkBack armed types that key (the accessibility click path reaches the same
   tap). Record which key and what landed in the field.
5. **The symbol page.** 기호 announces `기호`; the page's 한/영 announces the
   RETURN action (`원래 모드로 돌아가기`), not the text page's toggle.
6. **No double announcement.** Moving focus across one keycap should speak one
   label, not the label twice (frame name plus child text). This is the one
   item the host cannot measure — there is no speech output — so it is the
   reason this checklist exists.

### Haptics (KP21)

7. **One tap per press.** With keyboard vibration ON, tapping a key gives one
   short click; holding and sliding off still gives one (the press), and the
   swipe-left delete does not add a second.
8. **The switch is honoured without a restart.** Turn Keyboard vibration OFF in
   Settings, return to the keyboard, and type: no vibration, and the key still
   types. Turn it back ON: vibration returns at the next press (the setting is
   read per press).
9. **Touch feedback off silences it too.** With Keyboard vibration ON, switch
   the platform's touch feedback (`haptic_feedback_enabled`) OFF: presses give
   no vibration. This is the platform's own gate, not ours; record it so the
   two switches are not confused later.
10. **The key-click sound stays off.** No sound effect on a key press (the
    platform sound belongs to hardware keyboards).

### Landscape (KP22)

11. **Rotate with the keyboard up.** The grid re-lays out without restarting the
    IME, the rows are visibly shorter than in portrait, and the editor above
    the keyboard keeps the top half of the screen.
12. **Type a word in landscape.** 두벌식 `d k s s u d` still composes `안녕` (or
    record what it composed), and the bottom row is not clipped by the
    platform's IME navigation bar.
13. **TalkBack still reads the small rows.** Repeat step 1 in landscape: the
    names are unchanged at the reduced row height.
14. **A short screen.** If the device is small enough that the 30 dp floor takes
    effect (rows stop shrinking and the grid exceeds half the display), record
    the device and the share — that conflict is known and recorded in
    `docs/DESIGN-ANDROID-KEYPAD.md` §16; it should be measured, not discovered.

### The landscape split (KP23)

15. **A tablet in landscape splits; a phone does not.** On a tablet (short side
    ≥ 600 dp) rotate to landscape with the keyboard up: the grid separates into
    two halves with an empty band in the middle. On a phone in landscape the grid
    stays one piece. Record the device's dp size (`adb shell wm size` /
    `wm density`) with the result — the trigger is the short side, so a large
    phone at 600 dp short-side is expected to split.
16. **Both thumbs can reach, and both space bars work.** Type a word with one
    hand's keys only, then the other's, and press each space bar: each must
    insert a space. A space bar that only works on one side is the defect the
    second one exists to prevent.
16a. **Try the margin.** Settings window → 키패드 → 가장자리 여백: 여백 없음,
    1 %, 2 %, 3 %, 5 %, 8 %. The grid re-lays out behind the window. Find the
    smallest value that stops the palm contact on THIS device and record it
    (the default 2 % is the maintainer's first answer, not an optimum; the
    key-width cost of each step is in `docs/DESIGN-ANDROID-KEYPAD.md` §16).
16b. **The palm does not type — in EVERY layout.** Rest the whole hand on the
    device as you normally hold it: in portrait, in landscape, on the Hangul
    page, the English page and the symbol page, split or not. The edge keys
    must sit far enough in that the palm (or the base of the thumb, on a phone)
    never touches one (the request: *"edge keys tends to be unintentionally
    pressed with my palm touching there"*, then *"it does in every layout"*,
    *"not just a problem of split keyboard"*). If it still touches, record
    which page, which key (e.g. `1`/`⏎`) and roughly how many dp more it needs —
    the margin is the percentage chosen in step 16a — say which one stops the
    contact without taking too much key width.
16c. **The text still fits the narrower keys.** The margin narrows every key
    and the label/hint/sublabel sizes follow; on the narrowest device you have,
    check that no glyph touches another one (the maintainer's condition:
    "글자가 겹치지만 않는다면") — jamo plus shifted jamo, digit plus corner
    symbol, and the symbol page's 12-across row.
17. **The centre keys are distributed.** Check that the middle key of the row
    `a s d f ? h j k l` (the `g`/ㅎ key) is on the LEFT half and the middle of
    `z x c v ? n m` (the `b`/ㅠ key) is on the RIGHT — the rule that keeps one
    thumb from owning the centre column
    (`docs/DESIGN-ANDROID-KEYPAD.md` §17.4).
18. **The gap size is comfortable.** The centre band is ~15 % of the width on a
    tablet. Record whether it feels too wide or too narrow for this device; the
    percentage and its bounds are the open number. If a tablet is used in
    PORTRAIT the grid must NOT split (the request names landscape) — record if
    that feels wrong on a 12-inch device.

## Run

No physical-device run yet. The emulator measurements that this checklist
complements are in `docs/DESIGN-ANDROID-KEYPAD.md` §14–§16 and in
`docs/CI-TIMING.md`'s end-to-end tier paragraph. The AVD is booted `-no-audio` (so
TalkBack's speech cannot be heard) and its vibrator is a software HAL (so the
vibration can be recorded but not felt) — which is exactly why steps 1–4, 7–10
and 13 are listed here as unmeasured rather than claimed.