# DESIGN-ANDROID-KEYPAD — the soft keyboard UI (issue #299, TRACK-android-keypads-3)

Status: **implementation design for issue #299**, the soft-keyboard UI sub-issue
of Track 3 (#285). The rulings that govern it are KP11 (symbol screen data home,
`docs/SPEC-ANDROID-KEYPAD.md#§KP11`) and the Track 3 scope boundary (두벌식 +
QWERTY grids, no 세벌식 ergonomics block, gestures are #312). Requirement text
is cited by id, never restated. The provisional geometry it draws from is
`docs/ANDROID-KEYPAD-MOCKUP.md`; the symbol data contract is
`docs/DESIGN-ANDROID-SYMBOLS.md` (Implementation section, issue #297).

## 1. The shape: three seams, one key path

The frontend keeps its FE11 host-integration boundary by splitting the keypad
into what is data, what is state, and what is pixels:

| seam | file | what it owns |
|---|---|---|
| `KeypadKeycaps` / `KeypadModel` / `KeypadState` | `KeypadModel.kt` | pure Kotlin: layout JSON → keycap labels and rows; key id → AOSP keycode; one-shot shift and page state. No Android view classes, so the unit tier drives it on a plain JVM. |
| `KeypadView` | `KeypadView.kt` | rendering and tap dispatch only: rows of keycaps, HudTheme colours, content-desc for the device tier. |
| service wiring | `HunminInputMethodService.onCreateInputView` | four callbacks into methods the hardware path already uses. |

**Touch is hardware.** A character or function keycap tap synthesizes the same
`(keyCode, metaState)` a physical key delivers and enters through the service's
`onKeyDown` — the ONE key path. Everything the hardware path owns therefore
applies to touch unchanged: the space boundary and judgement adoption
(ReqMode8), the secure-editor pass-through (issue #13), key capture, the
classifier's chord/unmapped/feed precedence. A second key path for touch would
be a second home for every one of those policies.

The symbol page is the deliberate exception KP11 rules: its symbol keys commit
directly (`SymbolScreen.commitSymbol`), engine uninvolved. The wiring flushes
the pending word FIRST (`HunminAdapter.commitWord`) so the symbol never lands
ahead of the buffered composition (`docs/DESIGN-ANDROID-SYMBOLS.md` §4,
FE1/FE2), and takes the judgement at that boundary exactly as the space branch
does. **Known consequence, measured not assumed:** a direct symbol commit does
not enter the autoswitch key log (ReqMode4 records `(base, shift)` of key
events); this is the trade-off §1.4 of the symbols design recorded when KP11
chose the direct path over the mode-toggle path.

## 2. Keycap labels are the layout's own data

The grid draws the ACTIVE layout's keys from the same JSON the engine loads
(`libhunmin/data/layouts/<id>.json`, installed to `filesDir/hunmin-data/` by
`HunminDataInstaller`). The app reads it for presentation only; the engine's
composition is untouched and no ABI symbol is added. This is the touch-key data
source question of #285 answered with **runtime JSON, no codegen, no new JNI** —
the file is already packaged and extracted, so a second copy would be drift.

- A literal value `=x` displays as `x`.
- A conjoining jamo (U+1100 block) displays as its compatibility form (ㅂ, ㅗ,
  ㄱ…) because conjoining jamo render as invisible or positional forms in most
  fonts. The mapping is **derived, not transcribed**, from the Unicode data the
  JDK carries, in two passes: compatibility jamo U+3131–U+318E decompose under
  **NFKD** to their choseong/jungseong source; jongseong has **no decomposition**
  (ㄱ decomposes to the choseong ᄀ, not the jongseong ᆨ), so it is matched by
  Unicode letter name (`HANGUL JONGSEONG GIEOK` ↔ `HANGUL LETTER GIEOK`).
  **Recorded mistake:** the first draft used NFD — the decomposition is
  `<compat>`, which only NFKD applies, so an NFD-built table is empty; measured
  before shipping, and the jongseong gap was measured the same way. A jamo with
  no compatibility form at all (rare old-Hangul letters in the yet layouts)
  displays raw; the Track 3 layouts are measured fully covered
  (`KeypadModelTest`). It is Unicode, not layout behaviour — same for every
  layout.
- A `case` value (SPEC-SCHEMA's condition-resolved primitive — sin3-p2's tier
  keys) displays its **default branch** (`else`, falling back to `then`): what
  the key types with no tier state active is what a keycap at rest should show.
  The engine still resolves the real value per keystroke; this is presentation,
  and it is generic over the schema, not a sin3-p2 branch.
- No per-layout branch anywhere (FE12): the grid is one generic geometry, and
  which cells appear is answered by the layout's own key set.

## 3. Geometry — the decided picture (KP13), and the overturned deviation

**Decided (KP13, maintainer 2026-11-22, verbatim: "docs/android-keypad-mockup.html
로 정했잖아?"):** the UI is `docs/android-keypad-mockup.html` AS DRAWN. The grid
is the picture's: a 10-key number row (digits only, shifted-symbol corner
hints), 10/9/7 letter rows, one ⇧ (⇪ hint) and ⌫ on the third row, and the
bottom row `[한/영] [기호] ,<?> [space] .<"> [⏎]` (KP15: comma left of space). The Hangul screen is 두벌식,
the English screen QWERTY — Track 3's goal layouts. Labels still come from the
layout's own JSON (§2); the GEOMETRY is the picture's, and the view transcribes
the picture's palette and proportions (white keys, #f4f5f7 panel, accent
한/영/⏎, 연하게 digits and functional keys, 46 dp keys, 8 dp corners, 11 sp
corner hints, 10 sp shifted-jamo sublabels). The picture draws a light theme;
night-mode adaptation is not drawn and stays open.

**Overturned — the first implementation's generic grid.** Before KP13 was
recorded, this doc proposed a generic physical-position grid: a cell drawn
wherever the active layout defines a key, extension cells ([ ] \ ; ' / ` - =)
included, so every layout (sin3-p2 among them) was fully touch-reachable. The
maintainer rejected it — "T3-1에서 정한 UI가 아닌데?", "왜 그 mockup 대로
구현하지 않았지?" The deviation's cause is recorded so it is not repeated: the
mockup document's header said "provisional, not a ruling", and the work read
that as permission to design a different geometry instead of asking. When a
document's status and the maintainer's intent disagree, ASK; do not pick.

Consequences of the decided picture, recorded rather than smoothed over:

- **sin3-p2's punctuation keys are not touch-reachable** through the picture's
  cells (its ; ' [ ] \ ` - = keys fall outside the 두벌식/QWERTY form). The
  letter keys draw at their positions; , . keep their bottom-row slots (they
  ARE layout keys there). Whether the keypad should offer other layouts, or
  force 두벌식 regardless of the setting, is OPEN (§7) — the picture fixes the
  form, not the layout-setting interaction.
- **The corner hints are drawn; the gestures are #312.** The digit hints and
  shifted-jamo sublabels are reachable today through the one-shot shift; the
  ,→? / .→" / ⇧→⇪ affordances advertise KP5/KP7 gestures that do not exist yet.
  The picture draws them, so they are drawn (KP13); the gap is recorded here.
- Digits are always drawn (an unmapped digit is the classifier's
  boundary-and-pass, inserting itself exactly as the hardware key does).
- `,` and `.` live in the bottom row in EVERY text mode (KP4/KP9): when the
  layout defines them, the bottom-row key IS that layout key — one key, one
  position, every mode.

## 4. Shift, pages, and the symbol page's return key

- **Shift is one-shot** (#285's minimum): tap arms it, the next CHARACTER key
  consumes it (the tap carries `META_SHIFT_ON`), function keys do not consume
  it, a second tap cancels. No capslock, no double-tap lock — the shift state
  machine beyond one-shot is open (KP7). While armed, keycaps show the layout's
  shift row (ㅃ, Q, sin3-p2's symbol tier): the row is data, the display follows.
- **기호** enters the symbol page from either text mode; the page is the shipped
  `assets/keypad/symbols.json` (KP6's three ruled rows, navigation row, KP9
  bottom row), parsed by `SymbolScreen` (#297). No shift on the page (KP6);
  every shifted variant is its own key, as the data already holds.
- **The symbol page's 한/영 key returns to the original mode** — KP9's words:
  "남은 공간에 원래 모드로 (이걸 한/영이라고 표시해도 헷갈리지 않을 것 같고)". The
  mode at entry is remembered; the return key restores it (a language toggle
  only if the mode drifted while the page was up, e.g. by a hardware 한/영
  press). It is a return, not a toggle; the text page's 한/영 key toggles as
  before.
- Navigation ids (`tab home page-up page-down end left up down right backspace`)
  are wired to their AOSP keycodes through the same `onKeyDown` path; the
  engine declines them (no layout keys them), so they reach the app as
  boundary-then-pass — identical to the hardware keys. The Tier 2 slot is
  absent by KP10/#312, as the data file records.

## 5. Candidate window — unchanged, and the open alternative

The issue names two shapes: `onCreateCandidatesView()` or preedit-only + the
existing Hanja dialog. **This implementation changes nothing here**: the
preedit is presented as before and the Hanja dialog (strip button,
`OverlayActivity`) is reused. That is the status quo, not a ruling — the
candidate-window decision is listed among #285's open decisions and stays the
maintainer's. The measured cost of the alternative, for the ruling:
`onCreateCandidatesView` adds a second platform surface (a candidates view the
service must populate, size and dismiss) and a second presentation of the same
Hanja list the dialog already renders; the dialog path reuses a surface the end-to-end tier
already exercises. No engine or ABI change is needed by either.

## 6. Verification

- **Unit tier, `KeypadModelTest`** (no JNI): labels derived from the real layout
  files; every key of dubeolsik / us-qwerty / sin3-p2 reachable exactly once in
  the grid; symbol rows equal the shipped asset; function keycodes equal the
  javap-verified AOSP constants; one-shot shift and page state semantics.
- **Unit tier, `KeypadTouchGoldenTest`** (real engine via the host JNI shim):
  replays `tests/golden/cultural-pangram-us-qwerty.jsonl` — the tier A corpus —
  through BOTH touch surfaces: letters/digits via the text grid (keycap id +
  one-shot shift → keycode + meta → `HunminAdapter.onKey`), punctuation via the
  symbol page's KP11 direct commit (flush first), since KP13's picture has no
  punctuation cells. Per-case totals must equal the golden text. This is the
  issue's golden: the Latin commit path survives touch. A second case pins the
  flush seam: a pending dubeolsik word is delivered BEFORE a symbol-page
  commit, in one order, with no I9 violation.
- **End-to-end tier, `tools/android-e2e.sh` touch round**: taps the real keycaps on the
  emulator (by content-desc, bounds from the platform's own hierarchy) — an
  English word with a shifted letter and a space, a symbol from the symbol
  page, the return key, and a Hangul word on the default layout — and reads the
  committed text back out of the EditText, the same assertion surface the
  hardware round uses.

## 7. What stays open (not decided here)

- Candidate window shape (§5) — #285 decision, maintainer's.
- The frequent-symbol set beyond `, .` and the number-row default (KP4, mockup
  OPEN items); gesture variants and the Tier 2 mapping (#312, KP10).
- Capslock / shift state machine beyond one-shot (KP7), swipe defences (KP5).
- The keypad ↔ layout-setting interaction: the picture's Hangul screen is
  두벌식, but the service default is sin3-p2 (hardware parity with fcitx5).
  Today the keypad draws the ACTIVE layout in the picture's geometry, so the
  두벌식 screen appears when 두벌식 is chosen (settings → 한글 배열). Whether
  the keypad should force 두벌식, or the default should change, is the
  maintainer's — not decided here.
- Night-mode palette (the picture draws light only).
- Numeric-pad `0` placement (#429): the survey proposal is recorded in
  `docs/DESIGN-ANDROID-INPUT-HINTS.md` §6.3; `numeric.json` and the ruled
  inventory are unchanged pending the maintainer's ruling.
- **Built 2026-11-23/26 (#296)** and no longer open: the accessible names, the
  haptics, the landscape row geometry, the landscape split and the palm margin
  (KP20-KP24) — §14-§17. What #296 still leaves open is narrower and is listed
  in §17.6 and in KP22/KP23/KP24's provisional notes: the landscape half/30 dp
  numbers, the split's alternation side, which palm-margin percentage is the
  optimum, a split toggle below the tablet breakpoint, portrait tablets, a
  per-layout centre assignment, and whether TalkBack speaks the label child
  text as well as the frame's name (needs a person with speech output;
  `tests/manual-checklists/android-keypad-accessibility.md`). The landscape
  width/candidate direction of 2026-12-24 is recorded in §17.7; the gap ratio
  is derived from the 60 % key area, no longer provisional.
- Long-press backspace = repeated WORD-unit delete at a reasonable interval
  (maintainer request 2026-11-22, verbatim in #312's comment): added to #312's
  scope; the WORD unit of KP14 is the reusable seam. The prior-art premise
  ("다른 ime는 그런 기능을 제공할 거야") is unverified in the survey — a
  design-analysis item there.
- KP3 frequency-based placement/emphasis beyond the provisional colour
  hierarchy — needs the frequency source the symbols design names.

## 8. Visibility — auto-show only without a physical keyboard (KP12)

The maintainer's requirement (2026-11-22, verbatim): "이 UI는 물리 키보드가 없을 때만
자동으로 뜨는 거야." Recorded as `docs/SPEC-ANDROID-KEYPAD.md#§KP12`.

The decision is a pure function, `KeypadVisibility.autoShown(keyboard,
hardKeyboardHidden, showImeWithHardKeyboard)`, so the unit tier pins the whole table
without a device:

- a physical keyboard is PRESENT AND EXPOSED when `keyboard != KEYBOARD_NOKEYS`
  and `hardKeyboardHidden == HARDKEYBOARDHIDDEN_NO`;
- the grid auto-shows exactly when that is false;
- `show_ime_with_hard_keyboard` (the platform's standard user opt-in, read from
  `Settings.Secure`) is an explicit request, not an automatic appearance, and
  shows the grid even with a keyboard exposed.

Constants are javap-verified against android.jar (API 35, 2026-11-22):
`KEYBOARD_NOKEYS = 1`, `HARDKEYBOARDHIDDEN_NO = 1` — NOT 0; guessing these is
the recorded failure mode of the modifier bits in HunminKeyRegistry.

The service applies it in `onCreateInputView` and re-applies on
`onConfigurationChanged` (a keyboard attached or a lid opened mid-session is a
configuration change). **Only the grid's visibility changes** — the strip, and
therefore the IME window hardware keys arrive through (B1), is never hidden:
the requirement protects the hardware path, and hiding the whole input view
would break it. With the grid gone the input view is byte-for-byte the
pre-keypad surface, so the hardware round of the end-to-end tier is unaffected.

Measurement (updated 2026-11-23): the RUNNING `hunmin-e2e` AVD reports
`keyboard=2` (QWERTY) exposed with `show_ime_with_hard_keyboard=1` — so E2E
measures BOTH KP12 paths on it: opt-in 0 hides the grid (strip stays, B1),
opt-in 1 shows it. The earlier "environment-bound, needs hw.keyboard=yes"
note was wrong about this instance — measured, not assumed. A genuine
NOKEYS device (a phone) exercises the auto-show arm; the maintainer's device
confirmed it.

## 9. Measured defects found by the device round (recorded so they are not repeated)

- **The keypad's bottom row sat under the platform's IME navigation bar.**
  The platform draws `input_method_navigation_bar_view` (with a Back button)
  over the bottom of the IME window; measured bounds on the AVD: strip
  `[0,2274][1080,2400]`, Back `[71,2274][254,2400]`, and the `기호` keycap
  `[166,2274][323,2400]` overlapped it. A tap on `기호` was delivered as
  KEYCODE_BACK and HID the IME (`HIDE_SOFT_INPUT_BY_BACK_KEY` in ImeTracker)
  instead of opening the symbol page. No JVM tier can see this: it is the
  platform's window composition, not our logic. Fix: the input view pads itself
  by the system-bar insets (`ViewCompat.setOnApplyWindowInsetsListener` in
  `onCreateInputView`); re-measured, the bottom row ends exactly at the strip's
  top (2274) and the tap opens the page. The E2E touch round is what caught it.
- **The E2E sequence expected a space it never tapped** (`hello W ` after
  typing `hello`, shift, `w`, space). The IME was right; the test was wrong.
  Recorded because the failure read like a shift defect for one run.


## 10. The reported bugs and their fixes (2026-11-22, maintainer device test)

The maintainer tested on the physical device and reported three functional
bugs. Each was reproduced on the AVD with real taps, fixed, and pinned by an
E2E assertion:

1. **한/영 toggled the engine but not the grid.** `toggleHangulEnglish()`
   refreshed the strip only; the keypad never heard the mode change, so the
   labels stayed Hangul while English composed. Fix: `refreshKeypad()` in both
   toggle paths. E2E asserts the q keycap's label reads `q` in English mode.
2. **Backspace did nothing in most scenarios.** MEASURED: the engine correctly
   declined the synthesized DEL (`consumed=false` in logcat) and the platform's
   default `onKeyDown` forwarding DROPPED the synthesized event — hardware
   events carry a keyboard source and flags, ours did not. Fix: a declined
   touch key is forwarded explicitly via `InputConnection.sendKeyEvent`
   (down+up); `passThrough()` suppresses the super fallback during touch
   dispatch so the key lands exactly once. This also fixes every other
   pass-through key (navigation, punctuation the layout declines).
3. **Enter did nothing.** Same forwarding drop, plus the fixture was
   single-line. Fix: the explicit forwarding, and Enter tries
   `sendDefaultEditorAction(true)` first (Done/Go/Send/Next), falling back to
   the key event (a newline in a multi-line editor). The test editor is now
   `textMultiLine` so the newline is assertable.

## 11. KP14 — long swipe-left delete, configurable unit

The maintainer's request (2026-11-22, verbatim in
`docs/SPEC-ANDROID-KEYPAD.md#§KP14`): a long swipe-left from any keycap is
backspace, configurable 키/음절/단어/전체.

- **Gesture**: `KeypadModel.isSwipeLeftDelete(dx, dy, threshold)` — leftward
  distance ≥ threshold (provisional 60 dp ≈ two key widths) AND horizontally
  dominant (≥ 2× the vertical drift). Recognised on MOVE once long enough; the
  tap fires on UP only if no gesture fired, so a key is never typed AND
  deleted. A short drift stays a tap (KP5 protection). Long-press and swipe-up
  remain #312 — the maintainer measured them absent ("long-press도 swipe-up도
  동작하지 않아"), recorded in KP14's entry; the hints KP13 draws advertise
  gestures that are not wired yet.
- **Units** (service `deleteBySwipeUnit`, all through the tap machinery or
  platform actions, no surrounding-text read — I9):
  - KEY: the backspace key's own path.
  - SYLLABLE: jamo-by-jamo DEL against the composing display, STOPPING when
    the target is gone (measured: ㅎ곈디 → ㅎ곈ㄷ → ㅎ곈). `DeleteUnit.syllableDeleteTarget`
    is the pure decision: a trailing bare consonant jamo after a complete
    syllable (`한ㄴ`, the #400 representative shape) takes that jamo and the
    preceding complete syllable together in one action; otherwise one display
    character is removed as before (KP14). The jamo bound is the NFD sum of the
    removed characters; the stop condition is the display reaching that target.
    One DEL too many used to commit the buffered word and delete into it; since
    FE18 (#332, docs/SPEC-FRONTEND.md §FE18) that DEL edits the layer's word
    instead, so the guard is no longer load-bearing — it stays because SYLLABLE
    must remove one syllable, not the whole word.
  - WORD: `reset()` drops the buffered word when composing; else Ctrl+DEL to
    the app (its own word-delete).
  - ALL: `reset()` + Ctrl+A + DEL as key events through the same queue.
    MEASURED: `performContextMenuAction(selectAll)` did not select before the
    delete arrived (only the trailing space was deleted); the key-event pair
    orders itself. No length is read from the client (I9).
- **Setting**: settings window → 키패드 section, four choices; stored in
  `hunmin.xml` (`swipe_left_delete`), read by the gesture and shown by the
  window through the same `ImeSettings` bus as the other rows. Default KEY
  (least destructive) — provisional.
- **Verification**: the unit tier pins the gesture decision table, the unit
  vocabulary and the #400 SYLLABLE target (한ㄴ → empty, 안녕 → 안); E2E swipes a
  real keycap per unit (KEY: ㅎ곈디 → ㅎ곈ㄷ; SYLLABLE: 한ㄴ → empty and 안녕 → 안;
  WORD: the composing word dropped; ALL: a committed field cleared) and asserts
  the settings row and its four choices. The `ui: delete` record carries
  `unit`, `path`, `chars_before`, `chars_after`, `dels_sent` and
  `last_char_jamo`; `tools/time-attribution.py` reports `delete_actions` per
  unit/path (crossed vs stopped after a bare-consonant state) so a real
  SYLLABLE capture can answer whether B resolved the pattern.

## 12. KP16 — the hint is a promise about the shift result

The maintainer tried shift+, and shift+. following the drawn hints and got
`<` `>` ("comma 위에 ?, period 위에 "를 적어서 시프트 입력을 해보려고 했는데,
<>가 각각 입력되네?"). Measured cause: an unmapped shifted key passes to the
app, whose US KeyCharacterMap resolves Shift+, as `<`. The ruling: "시프트를
사용해도 동일한 결과가 나와야지." — shift on the frequent keys yields the
hinted alternate (? "), committed through the symbol path (flush first), in
every mode and layout; digits and the hardware path unchanged.

Display rule (endorsed the same day): while shift is armed the keycaps SHOW
the alternate they will type — ? " on the frequent keys, ! @ # … on digits,
ㅃ on jamo (already the engine's shift row). The corner hint folds into the
label while armed. One bug found by the E2E assertion: the armed keycap's
`hint` is null (folded), so the alternate decision must read a constant map
(`FREQUENT_HINTS`), not the keycap's current hint — fixed and pinned.

Placement: a top-corner move of the jamo sublabel was applied and REVERTED the
same day — "현행 유지": the sublabel stays bottom-left as the picture draws.

The no-overlap condition ("글자가 겹치지만 않는다면") is MEASURED, not assumed:
the main label is WRAP_CONTENT-centered so its hierarchy bounds are the text
box, and `tools/keypad-overlap-check.py` asserts pairwise disjoint text bounds
per keycap, run by E2E in both plain and armed states. It caught a real overlap
(digit `2` vs hint `@` at the mockup's 11px hint size); the corner texts are
10sp/9sp with tightened margins — a recorded deviation from the picture's
11px/10px, forced by the condition. 44 keycaps, 13 text pairs plain / 1 armed,
no overlap.

Harness hardening from measured flakes: `mode_is` retries until the IME window
is in the dump (a surface restore can lag it); `field_text` handles
uiautomator's single-quoted text attribute (it switches delimiter when the
value contains `"` — measured with `?"`).

## 13. KP17 — two independent surfaces

The maintainer's rulings (2026-11-22/23, verbatim in
`docs/SPEC-ANDROID-KEYPAD.md#§KP17`): the soft keyboard uses 두벌식/qwerty only
("소프트 키보드는 두벌식만 쓸건데?", "일단은"), the two implementations must
have no relation ("소프트 키보드와 물리 키보드 구현은 전혀 관계가 없어야
하는데..."), and the reason: their UX characteristics are OPPOSITE — hardware
has no gestures but easy repeat, soft the reverse — so each is optimized for
its own ("이런 서로 다른 특성을 최대한 맞추어서 최적화해야 해").

Architecture:

- **Soft surface**: its own `HunminAdapter` pair (`touchEngine`), built per
  editor from the fixed constants `SOFT_HANGUL_LAYOUT=dubeolsik` /
  `SOFT_LATIN_LAYOUT=us-qwerty`. `dispatchTouchKey` is its own path: secure
  editor pass-through, its own space boundary + judgement adoption, explicit
  forwarding of declined keys (the platform drops synthesized events —
  measured). It never enters `onKeyDown` and never reads `layoutId`.
- **Hardware surface**: unchanged — `onKeyDown`, the configured layouts, the
  settings window's choice. The E2E hardware round still measures sin3-p2
  (ㅎ곈디) on the same AVD where the touch round measures 두벌식 (안녕).
- **Shared, and only this**: the editor (InputConnection), the user's single
  mode indication (한/영 toggles both pairs' language), and editor hygiene at
  a surface switch — the other pair's word in flight is delivered before the
  active surface composes, because the editor has ONE composing region. That
  is text order in the shared editor, not a coupling of layouts or state.
- KP12 visibility is presentation only; no engine rebuild on surface change.

Overturned drafts, recorded: (1) "touch is hardware" — one shared onKeyDown
path; (2) the visibility-tied layout switch with engine rebuilds. Both coupled
the surfaces; the rulings rejected them. The first draft of THIS section's
mechanism also tied layout to visibility — superseded before shipping.

The 두벌식/qwerty-only scope is provisional ("일단은"); expansion is a data
and feature change on the soft surface, not a rewrite of the hardware path.

## 14 Accessibility names and the identity channel (KP20)

Requirement: `docs/SPEC-ANDROID-KEYPAD.md#§KP20`. Scope: issue #296.

**The defect, measured before it was fixed.** The keycap frame carried the
device tier's tap identity as its `contentDescription` — `key:q`, `fn:shift`,
`symbol:!` — and uiautomator read it from the accessibility tree, which is the
same tree an assistive service reads. So a screen reader announced `key:q`
(measured 2026-11-23 on the AVD: `content-desc="key:q"`, `resource-id=""`).
The tap identity was a test hook that had leaked into the user's ear because
there was no other channel to put it in.

**Two channels now, and neither is a second home for the other's meaning.**

| who reads it | where it lives | value | spoken? |
|---|---|---|---|
| the device tier (uiautomator, UiSelector/`By.res`) | the node's **view-id resource name** | `org.hunmin.ime:id/key:q` | no — resource ids are selector metadata |
| a screen reader | the node's **contentDescription** | the key's name (below) | yes |

The resource name is set from the accessibility delegate
(`onInitializeAccessibilityNodeInfo` → `setViewIdResourceName`, public API 18);
measured: uiautomator prints it as `resource-id`, `tap_key` in
`tools/android-e2e.sh` selects by it, and the value is `KeypadKey.testId` — the
identity, unchanged, so key ids stay the vocabulary the device tier types in.

**The name is what the key does.**

- A character, digit or symbol key announces **its label** — what it types. The
  label is the layout's data shown in display form (KP13 §2), and KP16 folds
  the armed alternate into the label, so an armed `1` announces `!` and an
  armed `,` announces `?`. One source, so the name cannot drift from the
  result.
- A functional key announces its **action**, from `res/values/strings.xml`
  (`쉬프트`, `지우기`, `스페이스`, `엔터`, `한/영 전환`, `기호`, and the
  symbol page's navigation keys). A glyph is not a name: `⇧` is read as an
  arrow, `⌫` as an erase symbol. The symbol page's 한/영 announces the return
  action there (`원래 모드로 돌아가기`, KP9), not the text page's toggle.
- **State is state, not name.** The one-shot shift reports `selected` while
  armed (measured: `selected="true"`), which TalkBack speaks as its selection
  state; renaming the key would describe a different key rather than the same
  key in a different state.
- The corner hint and the shifted-jamo sublabel are marked
  `importantForAccessibility = NO`: they duplicate information the keycap
  already carries (the alternate is in the name when armed) or advertise #312
  gestures that do not exist yet. The main label stays in the tree because the
  device tier measures its bounds for the no-overlap condition (KP16) and reads
  it for the label-follows-mode regression; whether TalkBack speaks that child
  text in addition to the frame's name is **not measurable on this host** (no
  speech output), and it is recorded as open rather than asserted.

Verification: `tools/keycap-accessibility-check.py` over a uiautomator dump
(every keycap has a name, no name is an identity, no empty name), the specific
functional names and the armed-state assertion in `tools/android-e2e.sh`, and
`KeypadModelTest` for the identity/label distinction. The overlap checker was
moved to the resource-id channel for the same reason (`content-desc` is no
longer an identity).

## 15 Haptic feedback (KP21)

Requirement: `docs/SPEC-ANDROID-KEYPAD.md#§KP21`. Scope: issue #296.

**One feedback event per press, at the press.** The keycap's touch listener
fires `performHapticFeedback(HapticFeedbackConstants.KEYBOARD_TAP)` on
ACTION_DOWN — before the tap is resolved, so a swipe-left delete (KP14) and a
declined key also acknowledge the touch, exactly as a hardware key does. The
platform's key-click *sound* stays off (`isSoundEffectsEnabled = false`, §1):
the sound is the hardware keyboard's feedback and would double-click against
the app's own.

**Why the IME gates it, and what the platform does and does not do.** The first
reading of this was wrong, and the correction is the interesting part. With no
gate of our own, the platform's vibration record was:

| keyboard_vibration_enabled | haptic_feedback_enabled | `dumpsys vibrator_manager` |
|---|---|---|
| 1 | 1 | `finished`, 105 ms |
| 0 | 1 | `finished`, 103 ms |
| 1 | 0 | `ignored_for_settings`, 0 ms |

and, measured a week later with the IME gate open (kbvib=1, haptic=1) and only
the remaining switches varying — the arms the first round left out:

| arm | `dumpsys vibrator_manager` |
|---|---|
| baseline, DND off, `vibrate_on=1` | `finished`, 105 ms |
| **DND on** | `finished`, 102 ms — **DND does not mute a key press** |
| **`vibrate_on=0`** | `ignored_for_settings`, 0 ms — the global switch does |

`dumpsys vibrator_manager` lists *attempts*, not only played vibrations — which
is why an earlier arm-count of records read as "the platform did not gate this".
It gates the effect on the deprecated, public `HAPTIC_FEEDBACK_ENABLED` and
ignores `keyboard_vibration_enabled`, the hidden key the platform's Settings
app writes (`keyboardVibrationOn` in the same dump). Gboard — same
measurement, installed on the AVD — does the mirror image: with the keyboard
switch off it does not even call (no record at all), and with the public switch
off it calls and lets the platform ignore it. So the keyboard switch is the
IME's to enforce, and the touch-feedback switch is enforced for us; the net
rule is *vibrate iff the keyboard switch allows and touch haptics are not off*.

Consequences in code:

- `KeypadHaptics.enabled(keyboardVibration, hapticFeedback)` is the pure
  decision (unit tier), with `UNSET` for a platform that has no keyboard switch — a
  pre-Android-13 device falls back to the public switch, which on such a device
  is the switch the Settings app writes.
- `KeypadView.keypressHaptics()` reads both settings **per press**: a change in
  Settings applies to the next key without restarting the IME, and the read is
  a cached provider lookup, not a binder round trip per key.
- Nothing is forced: no `FLAG_IGNORE_GLOBAL_SETTING` anywhere, so the platform
  keeps its own filter on top.

Verification is the platform's own record, never a log line of ours: the end-to-end tier
asserts a `finished` `category=KEYBOARD` record whose reason is
`performHapticFeedback` with the keyboard switch on, **no record at all** with
it off (the signature of our gate, since the platform records every attempt),
and that the probe key still types in both arms. The settings are restored
afterwards; the tier writes only the AVD's own system settings.

## 16 Landscape (KP22)

Requirement: `docs/SPEC-ANDROID-KEYPAD.md#§KP22`. Scope: issue #296.

The picture's 46 dp rows (§3) are a portrait measurement. In landscape the same
five rows plus gaps are ~250 dp, which on the measured AVD (411 dp of landscape
height) is **61 %** of the display, and this service disables the platform's
fullscreen-editor fallback (`onEvaluateFullscreenMode() = false`, a correct
hardware-keyboard choice recorded in `docs/ANDROID-IME-REVIEW.md` F9), so
nothing else protects the editor. Before #296 the grid simply stayed 46 dp in
landscape — the picture was transcribed into an orientation it was never drawn
for.

`KeypadGeometry.rowHeightDp(landscape, screenHeightDp)`:

- portrait → the picture's 46 dp, forever;
- landscape → `(screenHeightDp × 0.5 − 5 × 5) / 5`, clamped to `[30, 46]` dp.

The floor is deliberate and the conflict is recorded: below 30 dp a row is no
longer a reliable touch target, so on a screen too short for both the target
wins over the half-display share. Both numbers are provisional; the maintainer
has not chosen a landscape geometry, and this is the smallest change that stops
the grid eating the editor.

Mechanics: the height is read in `KeypadView.rowView` from
`resources.configuration` (orientation and `screenHeightDp` — the configuration
is the platform's own answer and also covers multi-window), and
`HunminInputMethodService.onConfigurationChanged` calls `keypad.rebuild()`
next to the KP12 visibility update, so a rotation re-lays out the grid and
nothing else. Measured on the AVD 2026-11-23 after a real `user_rotation=1`:

```
portrait:  44 keycaps, 5 rows, row 121 px, grid 657 px = 27.4% of 2400 px
landscape: 44 keycaps, 5 rows, row  95 px, grid 527 px = 48.8% of 1080 px
```

with the accessible names intact and a tap still composing (`d`,`k` → 아).
`tools/keypad-geometry-check.py` is the measurement; the end-to-end tier asserts portrait,
the rotation, the landscape bound, rows strictly shorter than portrait, the
names, and the tap.

**What KP24 cost, measured (2026-11-26).** The palm margin (KP24 — and it is not
a split-only value, §17) narrows every row, and in portrait that is the tightest
case. The maintainer rejected two constants before the value became a setting
("24dp는 너무 커", then "2%만 되어도 충분히 큰 것 같고, 설정할 수 있게 만들면
다양하게 실험해 보고 최적을 찾을 수 있을 거야"), so what follows is the
experiment table the setting exists to make possible — a 411 dp phone's 10-across
row, from the picture's 35.7 dp key:

| 가장자리 여백 | per side | key width | vs the picture |
|---|---|---|---|
| 여백 없음 (0 %) | 0 dp | 35.7 dp | 100 % — the picture's edge-to-edge grid (KP13) |
| 1 % | 4 dp | 34.9 dp | 98 % |
| **2 % (default)** | 8 dp | **34.1 dp** | 96 % |
| 3 % | 12 dp | 33.3 dp | 93 % |
| 5 % | 20 dp | 31.7 dp | 89 % |
| 8 % | 32 dp | 29.3 dp | 82 % |

The type scale is derived from the page's narrowest regular key
(`narrowestKeyDp`, ratios of the picture's 19/10/9 sp at 36.2 dp, clamped to
14/8/7 sp) because with fixed sizes the label and the corner hint **overlapped**
once the margin narrowed the keys — measured with the overlap guard, and exactly
the condition the maintainer attached to the display ("글자가 겹치지만
않는다면", KP16). A sublabelled key also lifts its main label 8 dp so the
shifted-jamo sublabel keeps its ruled bottom-left corner.

What this does **not** decide: the night palette (the picture draws light only —
still open, §7), whether the platform's fullscreen editor fallback should ever
be re-enabled for a soft keypad session, and whether the palm margin's 6 % is
the right share given the key width it costs (KP24). Landscape width is decided
separately by the 2026-12-24 direction in §17.7 (60 % of the display width in
every landscape; portrait is unchanged).

## 17 The landscape split (KP23)

Requirement: `docs/SPEC-ANDROID-KEYPAD.md#§KP23`; requested by the maintainer
2026-11-23 in the same session as KP20–KP22. The request: a centre gap in
landscape, on very large devices, following the conventional split-keyboard
arrangement, with the middle keys *distributed* on both sides because Korean and
American preferences differ.

### 17.1 The survey — what this host can honestly say

Two kinds of evidence, kept apart.

**Measured here (2026-11-26).** Gboard is installed on the AVD. On a 975×610 dp
landscape display it draws **one keyboard across the centre**: 0 px of
background between any two keys of a row (the ordinary 5 dp gap), measured from
a screenshot by column density and from the platform's own hierarchy. So the
conventional product does *not* split merely because the display is wide: its
trigger is a tablet classification and/or a user setting, not a width we can
copy. This is the single prior-art datum that is evidence, and it is what moved
our trigger to the platform's own tablet class (§17.2).

**Recorded knowledge, NOT evidence — no vendor page was fetched in this
session** (the pages tried either did not carry the topic or were rate-limited;
`support.google.com` returned 200 without the string, Apple's guide 429,
Samsung's URL 404). From prior knowledge of the products, the conventional
arrangements are:

| product | when it splits | centre arrangement |
|---|---|---|
| Gboard | a "split keyboard" setting, offered/promoted on tablets in landscape | two halves, a centre gap; the space bar is available on both sides |
| Samsung Keyboard | landscape on tablets, plus a user toggle on phones | two halves; both halves carry a space bar |
| SwiftKey | a floating/split layout option | two draggable halves with their own space bars |
| Apple iPad | a user toggle, and the keyboard can be undocked/split | two floating halves, each with its own space and return |
| AOSP LatinIME / FlorisBoard / HeliBoard | split as an explicit input-view mode | two halves, centre gap, per-half space |

What the survey settles: **the shape** (two halves, centre gap, per-half space
bar) is conventional, and **the trigger is a device/user decision, never a bare
width**. What it does not settle, and therefore is recorded as open: the exact
gap size a person prefers, whether a user toggle should exist below the
tablet breakpoint, and whether the halves should be draggable.

### 17.2 The trigger: the platform's own tablet class

`KeypadGeometry.shouldSplit(landscape, shortSideDp)` = `landscape &&
shortSideDp >= 600`. 600 dp is Android's `sw600dp` breakpoint — the platform's
definition of a tablet — chosen instead of a guessed width because the first
draft used *width* ≥ 600 dp and would have split **every phone in landscape**
(a 914×411 dp phone has a 914 dp width). The maintainer's words are "매우 큰
장치", so the short side is the honest measure: a phone in landscape is 411 dp
short-side, a 10-inch tablet is 610–800 dp.

### 17.3 Why the middle keys are distributed, in the layout's own data

The centre of the picture's grid is 2–3 keys wide depending on the row. What
those keys *are* differs by language — measured from the layout JSON, with the
Unicode names of the layout's own values (not a hand-derived jamo map):

| centre key | 두벌식 (`dubeolsik.json`) | QWERTY (`us-qwerty.json`) |
|---|---|---|
| `t` (row 2, left of centre) | HANGUL CHOSEONG SIOS (ㅅ) | `t` |
| `y` (row 2, right of centre) | HANGUL JUNGSEONG YO (ㅛ) | `y` |
| `g` (row 3, middle) | HANGUL CHOSEONG HIEUH (ㅎ) | `g` |
| `b` (row 4, middle) | HANGUL JUNGSEONG YU (ㅠ) | `b` |
| bottom row's centre | the space bar (`,`/`.` are not layout keys: boundary-and-pass) | the space bar, and `,`/`.` are layout keys |

So in Korean the centre column is two **consonants** (ㅅ, ㅎ) and two **vowels**
(ㅛ, ㅠ) — and in 두벌식 the same physical keys are the jongseong as well as the
choseong, so the thumb that owns them owns both jobs. In English the centre
column is `t` (one of the most frequent letters), `y`, `g`, `b` — whole letters.
A straight column cut therefore hands one thumb all of the centre *work*, and in
Korean that work is syllable edges that combine with keys on the other side
(ㅅ from the left + ㅗ from the right = 소). The maintainer's rule — distribute,
do not own — is the conclusion the data supports, and the space bar is its most
concrete case: a single space bar on one half makes the other thumb cross the
gap for the most frequent key of all.

### 17.4 The rules

`KeypadSplit` (pure, unit tier):

1. **Even rows halve**: 10 → 5/5, 12 → 6/6, 6 → 3/3.
2. **An odd row's middle key alternates by row index**, starting on the left:
   `g` (row 2) → left, `b` (row 3) → right, the comma (row 4) → left. This is
   "distribute, do not own" as a rule; *which* side starts is provisional.
3. **The space bar is duplicated** (`DUPLICATED_ON_BOTH_SIDES`): one per thumb.
   Every other key appears exactly once — pinned by a property test over both
   pages.
4. **Each display edge keeps a palm margin** — but this turned out not to be a
   split rule at all: the maintainer reported the same edge contact everywhere
   (*"it does in every layout"*, *"not just a problem of split keyboard"*), so it
   is its own requirement, **KP24** (`docs/SPEC-ANDROID-KEYPAD.md#§KP24`), applied
   to every page in both orientations. The split simply inherits it: the
   outermost key of each half sits the chosen percentage of the width inside the
   edge (2 % by default, a user setting), and with the centre gap the two halves
   become a band the hand rests around.
   The value is KP24's user setting (2 % of the width by default), not a split
   constant: on a tablet a person will likely want a larger percentage than on a
   phone, and the setting is theirs to move — §16's table is what each step
   costs. In unsplit landscape the 60 % key band's gutter is already 20 % per
   side (§17.7), so the shipped 0–8 % settings sit inside that gutter; the
   setting still drives portrait and the split's outer inset.

`KeypadView` lays a row out as: left half, a fixed-width gap view, right half,
where each half normalises its own key weights so the two halves are **equal
width**. That is why a 5-key half and a 4-key half do not share key widths — the
point of a split is two thumb keyboards, not one grid with a hole. Since the
2026-12-24 direction (§17.7), the two visible halves together take **60 % of the
full display width** and the gap absorbs the remainder after KP24's edge inset
and the halves' outer key margins (default 2 % on 975 dp: layout gap 342 dp,
each visible half 292.5 dp).

### 17.5 Measured (before the 2026-12-24 direction)

`tools/keypad-split-check.py` over the platform hierarchy, AVD, 2026-11-26:

```
tablet display 2560x1600 px = 975x610 dp, landscape
  row 1: gap 396px  key:5 | key:6
  row 2: gap 396px  key:t | key:y
  row 3: gap 396px  key:g | key:h        <- g on the LEFT
  row 4: gap 396px  key:c | key:v        <- b on the RIGHT
  row 5: gap 396px  fn:space | fn:space  <- one space bar per thumb
  keypad-split: 45 keycaps, 5 rows, 5 split row(s), 2 space bar(s)

typing: left d + right k + left space -> "아 "; then the RIGHT space + s -> "아  ㄴ"

phone display 1080x2400 px = 914x411 dp, landscape
  every row: no centre gap (widest 13px = the ordinary 5 dp key gap)
  keypad-split: 44 keycaps, 0 split row(s), 1 space bar
```

396 px at 2.625 density is 151 dp — the 146 dp gap plus the adjacent keys' half
margins. The palm margins on the same dump are **158 px left / 159 px right**
(≈60 dp = the 58.5 dp inset plus the 2 dp key margin, KP24); before either
requirement the outermost key sat at the picture's 2.3 dp (6 px) and was the key
the maintainer's palm hit. Accessible names are unchanged across the
split (45 keycaps, every one named), the no-overlap condition holds (20 text
pairs), and the phone's own landscape keeps the unsplit grid — measured there:
no centre gap, one space bar, left margin 134 px from the platform's own inset
padding (the landscape cutout side) and 7 px on the right, i.e. no added palm
margin where the thumbs hold the edges.

### 17.6 What stays open (not decided here)

- Which side starts the middle-key alternation — provisional, measured, not
  ruled.
- Which palm-margin percentage is the optimum (KP24). It is a setting now
  (여백 없음/1/2/3/5/8 %, default 2 %), so this is a measurement a person makes
  per device rather than a value this document can choose; §16 carries what each
  step costs in key width. Whether the setting should be per display class
  rather than global is a separate question, and nothing has measured a reason
  for it yet. In unsplit landscape the 60 % band's 20 % side gutter subsumes the
  shipped choices; whether a separate unsplit-landscape margin control is wanted
  is open.
- Whether a user toggle should force the split below the tablet breakpoint (the
  conventional products offer one; this implementation is automatic only on
tablet-class displays, which is the literal request).
- Portrait tablets: the request names landscape, so portrait does not split even
  on a tablet. A portrait split is a separate proposal.
- Korean-specific centre assignment: the rule distributes by row, not by the
  meaning of the key in each layout. If the maintainer wants the side chosen per
  layout (e.g. all Korean vowels on one side), that is a rule change in
  `KeypadSplit`, and the data in §17.3 is what it would be decided against.
- Draggable halves and a per-half 한/영 (conventional in SwiftKey/Apple), and the
  night palette the picture does not draw.
- Numeric-pad `0` placement (#429): the survey proposal is recorded in
  `docs/DESIGN-ANDROID-INPUT-HINTS.md` §6.3; the ruled inventory and
  `numeric.json` are unchanged pending the maintainer's ruling.
- Top-strip controls moved into the split centre gap (#429 direction of
  2026-12-19) are not implemented here; no strip function was removed and the
  placement/decision remains for the maintainer.

### 17.7 The 2026-12-24 direction: 60 % landscape key area and vertical candidates

Maintainer direction (issue #429, 2026-12-24, verbatim):

> "가로모드에서 키가 보이는 영역이 너무 커. 전체 폭의 60%를 사용하는 게 좋을 것 같아."
> "그리고 그것 때문에 후보창의 항목이 거의 안보이는데, 가로모드의 후보창은 후보를 세로로 나열하는 게 공간 효율에 좋을 것 같아."

**Rule.** In every landscape the visible key area (outermost keycap of each
contiguous half/grid, excluding the centre gap or side gutters) is **60 % of
the full display width**; portrait is unchanged. Split keeps KP23's trigger,
equal halves, distributed centre keys and per-half space bar. KP24's edge inset
stays at the display edge, and the gap absorbs the width removed from the key
halves. Unsplit (phone) landscape centres the same 60 % band; its side gutters
absorb the remaining 40 % (20 % per side by default). Candidate lists in
landscape are **vertical**: chips stacked in the split's centre gap or in the
unsplit band's right side gutter, each 44 dp high, with no vertical charge to
KP22's half-display bound. Portrait keeps the horizontal 44 dp strip above the
grid. Chip accessibility ids, selection, no-auto-apply, secure/OFF suppression
and #308's provisional defaults are unchanged; no candidate logic moved into
Kotlin.

Implementation notes: the layout measures the actual content width (`KeypadView`
width after root system-bar padding, refreshed once on size change) while the
60 % target uses `Configuration.screenWidthDp` (full display width). A first
measurement on the phone landscape was 54.1 % because root cutout padding
narrowed the content while the gutters were computed from the full width; the
content-width correction brought the measured span to 60.0 %. Keys are assigned
one `ROW_GAP_DP` less than the layout group width by their own horizontal
margins, so `splitGapDp` and `landscapeSideGutterDp` compensate one 5 dp margin
per contiguous group.

**Measured on the AVD (`hunmin-e2e`, API 35, 420 dpi; 2026-12-24), final build:**

| surface | visible key area | rows / key size | IME & editor region | candidate list |
|---|---|---|---|---|
| portrait text (no chip / 2 chips) | 390.5 dp = 94.9 % (unchanged) | row 121 px = 46.1 dp; keys 34.3–35.8 dp (space 162.7 dp) | IME starts at y=486.9 dp (grid 657 px = 27.4 % of 2400 px); editor field visible 45.0 dp / 47.2 dp | horizontal strip 44.2 dp high; 2 chips each 203.8x44.2 dp above grid |
| phone landscape text (unsplit) | 548.2 dp / 1439 px = **60.0 %** of 914.3 dp display | row 95 px = 36.2 dp; non-space keys 50.3–56.8 dp (space 232.8 dp); grid 527 px = 48.8 % of 1080 px | screen above IME 85.7 dp = 20.8 % of display; editor field visible 45.0–47.2 dp | vertical stack in right side gutter: 2 chips each 140.2x44.2 dp, total height 92.6 dp, x=2011..2379 (key band ends 1983) |
| tablet split text 2560x1600 | 2 groups total 1536 px = 585.1 dp = **60.0 %** of 975.2 dp display; gap between keycaps 911 px = 347.0 dp | row 121 px = 46.1 dp; 5-key row keys 54.5 dp median, bottom non-space min 40.0 dp; grid 657 px = 41.1 % of 1600 px | screen above IME 226.3 dp = 37.1 % of display; editor field visible 47.2 dp; palm margin 56/57 px (21.3/21.7 dp) | vertical stack in centre gap: 2 chips each 326.1x44.2 dp, total height 92.6 dp, x=852..1708 in gap column 816..1741 |
| portrait numeric | 390.5 dp = 94.9 % | rows 6/6/6/5/3; 6-key rows 60.6–61.3 dp, bottom row 73.9–74.3 dp, height 46.1 dp | IME starts at y=531.0 dp; no candidate strip (numeric page) | none |
| phone landscape numeric | 548.2 dp = **60.0 %** | rows 6/6/6/5/3; 6-key rows 86.9–87.6 dp, 5-key row 105.5–105.9 dp, function row 158.1/221.7/158.5 dp; height 36.2 dp | screen above IME 85.7 dp = 20.8 % | none |
| tablet split numeric | 2 groups total 1535–1536 px = **60.0 %** | rows split 3/3, 3/3, 3/3, 2/3, 2/1; 3-key row keys 94.1–95.2 dp, 2-key row 142.5 dp, function 120.8/169.1/289.9 dp; height 46.1 dp; `0` remains far right | screen above IME 226.3 dp = 37.1 % | none |

Phone landscape margins are physically asymmetric (left 544 px = 207.2 dp,
right 417 px = 158.9 dp) because the platform's 128 px left cutout/nav inset
narrows the content area by 128 px; the 60 % band is centred inside that content,
not on the full glass. The tablet split has no such inset (56/57 px edges).
`tools/keypad-split-check.py` (including the corrected two-chip group-centre
check), `tools/keypad-geometry-check.py` and `tools/keypad-symbol-data` pass on
these dumps; numeric `0` placement stays as the survey proposal (pending ruling).

## 18 Touch-position correction (KP28)

Maintainer direction (2026-12-25, verbatim): "3을 거쳐서 2로 가려는 거야."
The requirement is `docs/SPEC-ANDROID-KEYPAD.md#§KP28`; the measurement
contract it acts on is `docs/TOUCH-GEOMETRY.md` (KP26). The final-text filter
uses no prompt sheet and no surrounding-text read: it compares the IME's own
delivered/preedit output and delete actions, which keeps I9 intact.

### 18.1 What is learned, and where it lives

- **Unit of learning.** Every eligible touch tap on a keycap contributes its
  press point normalised by the keycap's own size (`u = x / w`, `v = y / h`) to
  a per-key aggregate. The aggregate stores only `(n, mean_u, mean_v)` —
  never raw points, never taps, never text. The mean is updated incrementally
  with `n` capped at 256 (a bounded exponential mean after the cap), so storage
  and work are O(keys) and cannot grow with session length.
- **Eligibility (additive fields are quality gates).** A sample is ignored when
  there is no finger point (`w <= 0` or `h <= 0`), when `outcome == "none"` (the
  press reached nothing), when the gesture recorded more than one pointer
  (`pointers > 1`), or when a touch `size` is larger than 1.5 × the larger
  keycap side (palm/whole-hand contact). Accessibility clicks have no point and
  therefore never learn or apply. Gesture records are not presses and never
  learn.
- **Final-text filter and correction transfer.** A text press is held as a
  pending press with the composition/commit state it produced, not learned
  immediately. `TouchCorrectionTracker` mirrors only the IME's own tracked
  output (preedit snapshots, own commits and delete actions — never a
  surrounding-text read, I9) and releases a press to the model only when its
  output survives. A preedit delete matches the prior composition state and
  pops exactly the press(es) it undid; committed-text deletes pop the
  per-character owner entries the IME committed. A removed press is excluded
  from the wrong key's statistics. If a retype of a different character key
  follows in the same bucket/generation within the provisional retype window
  (5 text presses / 3 s) and the original finger point lies within the target's
  correction reach (`-0.20..1.20` normalised from its static rect), that point
  is converted into the retyped key's local coordinates and emitted as a
  sample for the intended key. Otherwise the deleted press is only excluded.
  The tracked output is transient, in memory and bounded (last two boundary
  segments, at most 256 pending presses / committed characters, 32 suspects);
  only aggregate count/mean survives in the local model. Word/editor boundaries
  clear the retype window and settle older segments; editor finish/focus loss
  flushes the remaining surviving presses as final.
- **Local storage.** One app-private `SharedPreferences` entry holds the model
  (`TouchCorrectionModel` serialised as schema-versioned JSON; malformed or
  unknown-version data degrades to the empty model), and one boolean holds the
  opt-out switch. Nothing leaves the device and no network path exists.
- **Keying and layout changes.** Buckets are `page + data id`: `TEXT:<layout id>`
  (the layout id parsed from the layout JSON — `dubeolsik` for Hangul, `us-qwerty`
  for Latin) and each symbol/numeric page's own `SymbolScreen.id`. A layout or
  page change therefore reads its own bucket and never applies another
  layout's offsets; an unknown bucket starts at zero. Because `u`/`v` are
  normalised to the keycap, the same bucket transfers across density, edge
  margin, orientation and split without re-learning.
- **Initialisation.** A fresh install has an empty model and correction is
  enabled by default; until a key has at least `MIN_SAMPLES = 8` eligible
  samples its offset is zero and hit-testing is byte-for-byte the static path.
  Both constants are provisional tuning values for the [device] comparison,
  not rulings.
- **Opt-out and reset.** The keypad settings section has a `터치 위치 보정`
  on/off choice and a `학습한 위치 보정 지우기` reset action. Off stops both
  learning and applying (static hit boxes are restored immediately); reset
  clears the model and writes the empty model.

### 18.2 Offset, clamping and hit-area mapping

For a key with statistics `n >= MIN_SAMPLES`, the raw offset is
`(mean_u - 0.5, mean_v - 0.5)`. It is clamped radially to
`MAX_OFFSET_FRACTION = 0.20` in normalised units (at most 20 % of the key's
size in any direction). The hit rect is the key's static measured rect shifted
by `(offset_u * width, offset_v * height)` and then clipped to the key's
contiguous band bounds: horizontally its row side's key band (so it can never
enter the palm margin, the split gap, or a side gutter), vertically the
current page's key grid (so it can never enter a candidate strip). Keys stay
where they are visually; only the accepted touch assignment moves.

`KeypadHitTest.resolve` picks the shifted rect containing the point (nearest
shifted centre if several overlap), falling back to the static rect containing
the point when no shifted rect contains it. Candidate target views are checked
before the keypad hit test so candidate chips keep their own clicks; when no
correction applies for the page (or the resulting offset is zero and the
target unchanged) `KeypadView.dispatchTouchEvent` delegates to the normal
view dispatch unchanged. A chosen key receives the original event stream
translated into that keycap's local coordinates, so gestures, long presses,
multi-pointer tracking in `PointerTrackingRoot`, and accessibility
`performClick` paths are unchanged; the view keeps the same key listener and
the same tap/gesture decision code.

### 18.3 Trace fields and count-only reporting

`ui: press` gains optional additive fields emitted only for a touch press whose
page has a correction offset for its key:

- `corr_u`, `corr_v`: normalised offset applied to the target key's hit rect
  (`-0.20..0.20`), omitted when the target's offset is zero/absent.
- `static_key`: present only when the corrected hit test chose a different key
  from the static hit test; its value is the key id the static rects would have
  chosen, or `""` when the point was in a gap/margin. Key ids are identifiers,
  never typed text.

`tools/touch-geometry.py` accepts corrected points slightly outside the static
keycap (up to 0.5 normalised, the seam tolerance) and reports field coverage
plus a count-only `correction` summary (presses with an applied offset,
reassigned presses, and per-key applied-offset means/reassignment counts). The
existing `by_key` centroids and KP25 `tools/input-cost.py --reconstruct` cost
remain the before/after measures; raw commits/preedits stay in the existing
fields and are never added by this feature.

### 18.4 Verification and open device items

Tier E1 `TouchCorrectionTest` covers eligibility, minimum samples, aggregation
and storage round-trip, clamping and bounds, hit-rect mapping and tie/fallback
behaviour, per-layout/page buckets, opt-out/reset, and unchanged static
behaviour below threshold. `touch-geometry-selfcheck` covers the new trace
fields and count-only report shape. The [device] lane still owes a natural-use
before/after capture on the named phone (per-key placement, missing-input
counts, KP25 cost) and the rollback comparison; the rollback path itself is the
opt-out/reset pair above, already covered by tier E1.
