# DESIGN-ANDROID-INPUT-HINTS — the soft keypad follows the editor's input hint

Status: **analysis for issue #333, not a ruling.** Every design choice below is
priced and left open; the ruling questions are §9, and no REQ entry, SPEC change
or REQ-MAP row is written here (AGENTS.md requirement-traceability: those follow
a ruling). Requirements context: Track 3 (`docs/MILESTONES.md`), the keypad
criteria `docs/SPEC-ANDROID-KEYPAD.md` (KP1–KP18), the decided picture
`docs/DESIGN-ANDROID-KEYPAD.md`. The maintainer's two starting cases (2026-11-27,
the issue's words):

> "Numeric-only editor: provide a numeric input pad optimized for digits,
> mathematical symbols such as `+ - / * =`, and delimiters such as
> `. , : ; ( ) [ ]`. Decide which symbols are included and where they live."

> "Password editor: force English input. Do not apply Hangul/word judgement to a
> password field; the raw Latin characters must reach the editor. Decide whether
> Hangul keys are hidden, disabled, or simply never judged."

Evidence grades follow `docs/MODES-MEASUREMENT.md` §5 rule 7:
`engine-measured` (measured against this tree/engine), `readable-prior-art`
(read from upstream sources, semantics only, nothing copied), `reported`
(closed-source, unverifiable here), `unverifiable-here`.

## 1. Scope, and the boundary against the domain-mode idea

This document is about **editor-provided input hints** — facts the editor
reports about itself when a session starts (`EditorInfo.inputType`,
`EditorInfo.imeOptions`). It is not about #307's **user-selected working
modes** (shell / C++ / Python domain modes). The two share only the word
"mode":

| | editor hint (#333, this doc) | domain mode (#307) |
|---|---|---|
| who states it | the editor, via `EditorInfo` | the person, via a shortcut |
| when it is read | every `onStartInput`, per field | chosen, carried across fields |
| what it governs | the key surface + pass-through policy | the judgement's evidence model |
| what it prices against | KP1–KP18, ReqMode3 only as a constraint | ReqMode2/3/8/13, the ABI |

#307's analysis warned that a third mode value collides with the binary
`hangul|latin` invariant. Nothing here needs a third mode value: every hint
mode below is either a **page of the soft keypad** (a presentation state) or a
**pass-through policy** (which keys the engine never sees). The engine's
language state is untouched by all of them.

## 2. What Android reports, and how much to trust

`EditorInfo` arrives at every `onStartInput` (already consumed by
`HunminInputMethodService#onStartInput` for the secure-editor guard). What it
carries, and what an IME may build on it:

| Field | What it is | Trust | Grade |
|---|---|---|---|
| `inputType` class | `TYPE_CLASS_NUMBER`, `TYPE_CLASS_PHONE`, `TYPE_CLASS_DATETIME`, `TYPE_CLASS_TEXT` | set by `TextView`/`WebView` from `android:inputType`; the platform's own widgets set it honestly | readable-prior-art (AOSP `TextView`/`InputType` docs + the guard's own javap verification) |
| `inputType` variation | text: `NORMAL`, `URI`, `EMAIL_ADDRESS`, `PASSWORD`, `VISIBLE_PASSWORD`, `WEB_PASSWORD`, `WEB_EMAIL_ADDRESS`, `FILTER`, `PERSON_NAME`, `PHONETIC`, …; number: `PASSWORD`; datetime: `DATE`, `TIME`, `NORMAL` | same source as the class; WebView form fields report the `WEB_*` variants | same |
| `inputType` flags | text: `NO_SUGGESTIONS`, `MULTI_LINE`, `AUTO_CORRECT`, `CAP_*`; number: `SIGNED`, `DECIMAL` | advisory bits, cheap to read, never load-bearing alone | same |
| `imeOptions` action | `IME_ACTION_GO/SEARCH/SEND/NEXT/DONE/NONE` + `actionLabel` | the app's request; the IME may honour or fall back | readable-prior-art |
| `imeOptions` flags | `IME_FLAG_NO_PERSONALIZED_LEARNING`, `NO_ENTER_ACTION`, … | reliable, meant for the IME | same |
| `initialCapsMode` | the field's current caps state | informational; a starting-shift hint | same |
| `TYPE_NULL` | `inputType == 0` | the app declares "no IME state"; raw editor | same |
| `autofillHints` | for autofill services, not the IME | **not an IME contract** — ignore | readable-prior-art (AOSP docs) |
| `privateImeOptions` | app-chosen strings | app-specific; AOSP defined its own (e.g. a force-ASCII option the AOSP lineage reads) | readable-prior-art (measured: `LatinIME.java` reads a private force-ASCII option) |

The one rule this table implies: **nothing validates an app's bits.** A mode
policy keyed on `inputType` must degrade to plain text on unknown or
contradictory bits — the same fail-open principle the existing secure-editor
guard documents ("guessing at those produces a plain editor that silently stops
composing, which is a worse failure than the one being fixed").

## 3. What the surveyed IMEs do with the hint (measured)

Method as `docs/ANDROID-KOREAN-IME-SURVEY.md`: read upstream sources for
semantics, copy nothing. Licences there; HeliBoard is GPL-3, FlorisBoard
Apache-2.0, fcitx5-android LGPL-2.1.

### 3.1 HeliBoard (the AOSP/OpenBoard lineage)

`readable-prior-art`:

- **Number and datetime classes** → a dedicated **number keyboard**
  (`KeyboardLayoutSet#getKeyboardMode`: `TYPE_CLASS_NUMBER` and every
  `TYPE_CLASS_DATETIME` variation map to the number element; the layout set's
  `getKeyboard` then selects the number rows). The number keyboard is
  **variation-adapted**: its rows switch per mode — the measured
  `rows_number_normal` layout puts `-` (with a `+` popup) beside `1 2 3`, and
  the `date` case swaps in `/` and `:` delimiters.
- **A passworded number field gets a digits-only number keyboard**
  (`rows_number.xml` switches on `passwordInput` to
  `rows_number_password`, which is digits and an action key only, no
  symbols).
- **Phone class** → a phone pad element with its own phone-symbols page.
- **Text with email/URI variation** → a text keyboard MODE (`MODE_EMAIL`,
  `MODE_URL`) — the AOSP email/URL keyboards tweak the bottom row (domain
  shortcut keys).
- **Password (text)** → `InputAttributes`: suggestions suppressed, voice key
  off, no learning (`mShouldShowSuggestions`, `mNoLearning`); the keyboard
  **stays the alphabet** — no layout forcing, no composing suppression.
- `TYPE_NULL`: logged with a TODO to honour it — **not honoured**.

### 3.2 FlorisBoard (v0.5.2)

`readable-prior-art` (`ime/editor/EditorInstance.kt#handleStartInputView`):

- `TYPE_CLASS_NUMBER` → `KeyboardMode.NUMERIC`; `TYPE_CLASS_PHONE` →
  `KeyboardMode.PHONE`; everything else → `CHARACTERS`. **`TYPE_CLASS_DATETIME`
  gets the normal character keyboard** — no datetime surface.
- Text variations set a `KeyVariation` (`EMAIL_ADDRESS`, `PASSWORD`,
  `VISIBLE_PASSWORD`, `WEB_PASSWORD`, `URI`) on the character keyboard.
- **Composing is disabled for NUMERIC, PHONE and every password variation**
  (`isComposingEnabled`): the suggestion/composition pipeline never runs on
  those fields — the closest prior art to the owner's "never judged" case.
- Incognito follows `IME_FLAG_NO_PERSONALIZED_LEARNING`.
- The numeric layout asset (`layouts/numeric/western_arabic.json`) is a 4-column
  grid: `1 2 3 -` / `4 5 6 space` / `7 8 9 delete` / `, 0(+ popup) . enter`.

### 3.3 fcitx5-android (the closest architectural peer)

`readable-prior-art`:

- `KeyboardWindow#onStartInput`: `TYPE_CLASS_NUMBER` and `TYPE_CLASS_PHONE`
  both switch to a **NumberKeyboard** — a calculator-form pad, the shape
  closest to the owner's numeric case:

```
+  1  2  3  /
-  4  5  6  (mini space)
*  7  8  9  (backspace)
ABC  ,  !?#  0  =  .  (return)
```

  The switch is **automatic and per-editor** (`remember = false`); the `ABC`
  key returns to the text keyboard; digits are sent as NUMPAD keycodes, so
  they deliver themselves with no composition involvement.
- `TYPE_NULL` → **raw keys**: `FcitxInputMethodService` sends down/up key
  events for delete/enter/arrows when the class is `TYPE_NULL`.
- No inputType-password reaction was found in these files (the class reaction
  only) — password behaviour not measured there, and not claimed.

### 3.4 Closed-source IMEs

`reported`, `unverifiable-here`: Gboard and Samsung Keyboard are reported to
switch to a Latin keyboard on secure fields. No verdict rests on it; the
measured open-source set already spans both policies (keep alphabet vs disable
composing).

### 3.5 What the prior art settles

1. **Automatic switching on the numeric/phone classes is universal** in the
   surveyed set (HeliBoard, FlorisBoard, fcitx5-android all switch at
   `onStartInput`); nobody makes the person open the pad by hand.
2. **The numeric pad is a page, not a layout** — every implementation draws it
   beside the character keyboard and provides an explicit return key.
3. **Password has two separable halves**: the delivery policy (no composing /
   no suggestions / no learning) is uniform; the surface policy (keep alphabet /
   force Latin) is where the surveyed set disagrees, and the closed-source
   `reported` behaviour is the forcing one.
4. **DATETIME is nobody's priority**: fcitx5-android and FlorisBoard give it
   the text keyboard; only HeliBoard adapts the number keyboard's delimiters
   per variation.

## 4. What hunmin already does (measured) — and the gaps

`engine-measured`, against this tree:

- **The delivery half of the password case exists and is green.**
  `isSecureEditorInputType` (a pure JVM-testable function, `SecureEditorTest`,
  issue #13) matches the text `PASSWORD`/`VISIBLE_PASSWORD` variations with the
  0xff0 mask; a secure editor gets **no composition at all** — touch keys are
  forwarded raw (`HunminInputMethodService#dispatchTouchKey` →
  `forwardTouchToApp`), hardware keys pass through (`onKeyDown`'s secure
  branch). The raw Latin characters reach the editor; no judgement runs. The
  owner's second sentence is satisfied on the delivery side.
- **Gap 1 — the guard is narrower than the platform's password report.**
  `TYPE_TEXT_VARIATION_WEB_PASSWORD` (0xe0) and the number-class password
  (`TYPE_NUMBER_VARIATION_PASSWORD`, 0x10) are not matched
  (`engine-measured`: the guard's constants vs the javap-verified variation
  table — SecureEditorTest's own method). A WebView login form is the common
  password editor on a phone; today hunmin composes Hangul in one.
- **Gap 2 — the surface lies.** In a secure editor the keypad still shows
  whatever page it was on: in Hangul mode the keycaps read ㅂㅈㄷ and deliver
  raw Latin `q w e`. The surface and the delivered text disagree — the owner's
  "force English" case, precisely.
- **Gap 3 — no hint reaches the keypad at all.** Numeric, phone and datetime
  fields get the full Hangul/English keypad; the hint is unread except for the
  secure guard.
- **Risk finding — the trace recorders do not consult the guard.** The Bluetooth-keyboard tier
  and UI trace recorders (`HunminTraceRecorder`, `UiTraceRecorder`) log what
  is typed when a trace is enabled, and neither checks `isSecureEditor`
  (`engine-measured`: no secure reference in either file). An evaluation
  session that walks through a login field writes the password to `filesDir`.
  The recorders are opt-in evaluation features, so this is a guard to add with
  the password work, not an emergency.

## 5. The mode model, and the coverage matrix

The design shape: **one pure function, one surface decision.**
`EditorInfo.inputType` → a `HintMode`, classified in `onStartInput` beside the
existing secure check — the same JVM-testable shape as
`isSecureEditorInputType`, extended from one bit to a small enum. The mode
then answers exactly three questions, all frontend-local:

1. **Which page does the soft keypad show** (`KeypadState`'s page set gains
   nothing new unless a numeric page is ruled in — §6)?
2. **Which keys does the engine never see** (the existing raw-forward seam)?
3. **What does the strip indicate**, and what does the 한/영 key do?

| mode | detection signal | key surface | composition / autoswitch | indicator | return path | engine involvement | tests (§11) | other frontends |
|---|---|---|---|---|---|---|---|---|
| plain text | class TEXT, benign variation | the decided picture (KP13) | full; autoswitch per the engine's own state | today's strip | — | full | today's tiers | n/a (baseline) |
| numeric | class NUMBER (any variation/flag) | the numeric pad (§6, open ruling HINT-numeric-surface) | none on the pad — keys commit directly (KP11 seam) | strip unchanged; pad is its own indication | the mode-slot key (KP9 slot), like fcitx5-android's `ABC` | none (open HINT-engine-role: an engine mode flag would need a ruling) | unit tier policy table; E2E numeric round | fcitx5 `CapabilityFlag::Digit/Number` exists (§12) |
| phone | class PHONE | the numeric pad reused (open HINT-numeric-surface: vs a telpad) | none | as numeric | as numeric | none | unit tier; E2E | fcitx5: no phone capability bit measured |
| datetime | class DATETIME (3 variations) | the numeric pad, delimiter emphasis per variation (HeliBoard's measured adaptation) — or plain text (open HINT-numeric-key-set) | none on the pad | as numeric | as numeric | none | unit tier; E2E | none found |
| password | text 0x80/0x90 **and (open HINT-password-surface) web 0xe0, number 0x10** | the English QWERTY page, 한/영 inert — §7 | none: keys forward raw (already true); no judgement runs (the engine never sees a key) | the strip must show the forced state (open HINT-forced-mode-indicator) | the next field; no in-field return (the editor asked for it) | none beyond today's guard | SecureEditorTest extension; E2E secure round | fcitx5 `CapabilityFlag::Password`; TSF `InputScope` |
| email | text 0x20 / web 0xd0 | text keypad; optional domain-key tweak (AOSP precedent, open) | full, judgement open (HINT-email-uri-judgement) | today's | — | unchanged | E2E optional | fcitx5: no measured bit |
| URI | text 0x10 | text keypad | full, judgement open (HINT-email-uri-judgement) | today's | — | unchanged | E2E optional | as email |
| raw editor | `TYPE_NULL` | text keypad (open HINT-type-null: raw keys?) | today: composes; fcitx5-android measured: raw | today's | — | today's | E2E probe round (open) | fcitx5 honours raw on desktop? unmeasured |
| other text variations (`PERSON_NAME`, `FILTER`, `PHONETIC`, …) | variation bits | the text keypad — no distinct surface; listed so the matrix is closed | full | today's | — | unchanged | none | n/a |

The matrix's central claim, priced once and not per row: **the engine is
involved in none of these modes.** Every distinct behavior is a page of the
app-drawn keypad (KP11's app-read pattern) or a pass-through policy that
already exists. ReqMode3 is untouched by construction — a judgement that
never runs cannot be a second judgement rule.

## 6. The numeric pad

### 6.1 The key set

The owner's set, verbatim: digits; the math symbols `+ - / * =`; the
delimiters `. , : ; ( ) [ ]`. Prior-art shapes measured in §3: fcitx5-android's
calculator form carries `+ - * / = , .` plus digits; FlorisBoard's numeric
asset carries `- . ,` with `+` as a popup; HeliBoard's number keyboard carries
`- . , / :` adapted per datetime variation. Hunmin's set is a superset of all
three — the differentiating content is `* = ( ) [ ] ;` on-key rather than
behind a gesture, which follows the owner's stated case, not a surveyed
convention.

### 6.2 Where the pad lives — the four options

| option | what the person feels | cost | forecloses |
|---|---|---|---|
| **A — a dedicated page, rows in code** (`KeypadModel.numericRows`, a new `KeypadState` page) | identical to B on screen | rows live in Kotlin; every symbol change is a code change — the opposite of "layout behaviour is data" | nothing B has |
| **B — an app-read data file, the KP11 pattern** (`keypad/numeric.json`, the `symbols.json` contract, checker-pinned) | identical to A on screen | one data file + a checker row; the KP11 home is already ruled for exactly this shape ("앱이 데이터 파일로 그리기. 엔진은 관여 안함.") | nothing A has; a desktop frontend could not reuse the file as-is (app asset), same as today's symbol pages |
| **C — a temporary overlay over the text keypad** | the pad floats over the picture; geometry drifts from the KP13 grid | a second layout system to maintain | KP9 positional consistency (the return/backspace slots move) |
| **D — generated from the engine's layout data** (`us-qwerty`'s digit/symbol keys) | a number row like the text keypad's | the set is too narrow — `us-qwerty` cannot yield the owner's delimiter set without a per-layout mapping table, i.e. hidden per-layout code (FE12's smell) | the owner's key set |

**B, and the deciding fact is a ruling already made**: KP11 settled the symbol
screen's home as app-read data with the engine uninvolved, and a numeric pad
is the same kind of content — characters committed directly, no composition,
no judgement. Option A would put in code what KP11 ruled into data; C and D
break ruled principles (KP9 consistency; FE12's no-per-layout rule). The data
shape: the `symbols.json` shape verbatim (`rows` of `kind: symbols/function`,
`source` provenance line, `x-notes` contract note), digits and math symbols as
`symbols` rows that commit through the flush-then-commit seam
(`commitSymbolFromTouch`), backspace/enter/navigation as `function` rows, the
mode-slot key as `function` `language-toggle` (KP9: the same slots as every
mode).

### 6.3 Two concrete key-surface shapes (provisional, for HINT-numeric-surface/HINT-numeric-key-set)

Both draw the owner's full set; they differ in geometry ancestry.

**N1 — the calculator form** (fcitx5-android's measured shape, digits
ascending the left column, symbols in the flanking columns):

```
+   1  2  3   /
-   4  5  6   ( )
*   7  8  9   [ ]
=   ,  .  0   : ;
                    ← mode row: [한/영→text] [⌫] [⏎] (KP9 slots)
```

Delimiters beyond the grid (`: ;` vs `( ) [ ]` — the row budget) go to the
gesture alternates as **open cells** (KP7's exception table: a numeric key has
no shift row, so its long-press/swipe-up meaning is undefined today and earns
one by ruling, not by inheritance).

**N2 — the picture's 10-column form** (KP13's own row width, digits in the
familiar number-row order):

```
1  2  3  4  5  6  7  8  9  0          (10)
(  )  [  ]  +  -  *  /  =  :          (10)
[텍스트]  ,  .  ;  [⌫]  [⏎]           (mode row, KP15-ish)
```

Deciding facts, stated not ruled: N1 matches the only measured prior art
shaped like the owner's case and gives the digits a 3×3 block (muscle memory
from phone pads and calculators); N2 keeps the KP13 geometry grammar and the
KP9 slots exactly, at the cost of 10 narrow symbol targets (~30 dp, the
density KP6 already accepted for the symbol page). The recommendation is N1
with the N2 mode row, because the pad is a different task (math and delimiters,
not typing words) and its geometry ancestor should be the calculator, not the
text picture — but this is exactly what HINT-numeric-surface asks.

**Numeric `0` placement survey (#429, recorded 2026-12-24; proposal, not a
ruling).** The shipped `keypad/numeric.json` (the #333 provisional N1 layout)
has bottom row `, . : ; 0`, putting `0` at the far right (verified from the
committed asset: rows are `+123/=`, `-456()`, `*789[]`, `,.:;0`). The survey
proposal is to move `0` to the bottom-row middle: `, . 0 : ;` (recommended),
with `, 0 . : ;` as the alternative; the current far-right arrangement is the
third option. No key is added or removed — the owned inventory and
`RULED_NUMERIC_ROWS` stay unchanged. This is left open for the maintainer's
ruling; `numeric.json` and `tools/symbol-data-check.py` are untouched until
ruled.

### 6.4 Entry, return, and what the engine never sees

- **Entry is automatic** (all three surveyed IMEs switch at `onStartInput`;
  §3.5). The classification (§5) sets the page; `onStartInput` already runs
  per editor.
- **Return is explicit and positional** (KP9): the 한/영 slot becomes the
  pad's return-to-text key (fcitx5-android's `ABC` is the same pattern), and
  the next `onStartInput` restores whatever the next field asks for — no
  persistence, no settings row, nothing survives the field. A raw editor
  policy question this raises: if the person returns to text and types letters
  into a NUMBER field, the classifier's boundary-and-pass delivers them
  verbatim — the same behavior a hardware keyboard gives that field, and the
  correct one.
- **Digits and symbols commit directly** through the flush-then-commit seam
  (`commitSymbolFromTouch`, the #299/#297 path): the pending word is delivered
  first, then the character. No composition, no judgement, no new ABI, no
  engine tier. The hardware path is untouched (KP17's independence), so a
  physical keyboard on a NUMBER field keeps its existing behavior.
- **Space**: none on the pad (numbers need none; HeliBoard's number keyboard
  has no space, fcitx5-android keeps a mini one — open, listed for HINT-numeric-surface).

## 7. Password

### 7.1 What exists and stays

The delivery half is built and green (§4): raw forwarding on both surfaces,
no composition, no judgement. **No design here changes the delivery.** What is
missing is the surface (Gap 2) and two guard bits (Gap 1).

### 7.2 The surface — the owner's "hidden, disabled, or never judged" trilemma

| option | what the person feels | cost | forecloses |
|---|---|---|---|
| **hide the Hangul keys** | the QWERTY page with empty/gap cells where jamo keys were | breaks the KP13 grid — cells vanish, the picture's proportions collapse | the decided picture |
| **show the English page, 한/영 inert (greyed)** | the full QWERTY keypad, one visibly disabled key; nothing visibly disappears | one visual state (a disabled keycap tint) + the strip showing the forced mode | nothing measured; the person cannot force Hangul in this field (which is the owner's case: passwords are Latin) |
| **status quo (show, never judged)** | jamo labels deliver raw Latin — the surface lies (Gap 2) | none | trust in the keypad |

Recommendation: the second — force the English QWERTY page in a secure editor,
grey the 한/영 key (a disabled state, not a hidden one, so the KP13 picture and
KP9 slots survive), and let the strip show the forced state. The jamo labels
are the mode's own keycaps either way (KP17: the soft pair's us-qwerty half),
so "force English" is a page switch, not a new layout. The Korean password
user who wants Hangul in a password field loses that option per-field — but
the owner's case states the requirement: "force English input."

### 7.3 Where the forcing lives — the issue's three strategies

| strategy | what it is | price | verdict-shape |
|---|---|---|---|
| **adapter boundary (frontend-only)** | `onStartInput` sets the page + raw-forward policy; the engine never learns the field is secure | none beyond today's code; every mode in §5 composes from the same two seams | recommended; no ABI, no schema, no ReqMode contact |
| **shared-layer mode flag (engine option)** | an `hunmin_ic` option, e.g. `"secure"`, that suppresses composition engine-side | a new ABI value + a composition-path change in the engine; it is NOT a judgement rule (a suppressed pipeline judges nothing), but it is an engine behavior shaped by a frontend hint — the class of change AGENTS.md's hard rules want justified in a SPEC first | ruled only if a cross-frontend contract is wanted (HINT-engine-role); the fcitx5/TSF signals exist (§12) so the want is real but not measured |
| **raw pass unchanged, no surface forcing** | Gap 2 stays | none | the thing the owner's case asks to end |

### 7.4 The guard bits (with the strategy above, both are one-line findings)

- Widen to `WEB_PASSWORD` (0xe0): a WebView login form is the common case on a
  phone. The widening keeps the guard's fail-open design (match named
  variations only).
- The number-class password (0x10): with a numeric pad (§6) the point is
  mostly moot — the pad has no composition anyway — but the **secure trace
  finding** (§4) needs the guard to see PIN fields too, so the widening covers
  it.
- `TYPE_NULL` stays **out** of the secure guard — the guard's own comment
  records why (a wrong guess kills a plain editor), and TYPE_NULL is HINT-type-null's own
  question, not a password one.

### 7.5 The password-specific risks

- **Autofill / password managers** fill out-of-band; when they type, they use
  `commitText`, which must never compose — that is FE8's rule
  (`hunmin_buffered_preedit_external_text`, `docs/SPEC-FRONTEND.md#§FE8`),
  already the design for out-of-band text. The IME's own hint modes do not
  need to interact with autofill at all (§2: `autofillHints` is not an IME
  contract).
- **`IME_FLAG_NO_PERSONALIZED_LEARNING`** must be honoured where it applies
  (FlorisBoard's measured pattern); for hunmin the concrete instance is the
  trace finding (§4): a secure editor must not be traced, and the guard
  belongs with the password work.
- **Judgement never runs by construction** — not as a second rule, but as no
  rule: the engine never receives a key, so ReqMode3's single rule is
  untouched. This is the answer to the issue's constraint "Do not add a second
  judgement rule to the engine": no path was added.

## 8. The remaining modes

- **Phone**: reuse the numeric pad (recommended: fewer surfaces, KP9's
  consistency, and a phone number is digits plus `-` which the pad carries) vs
  a dedicated telpad (HeliBoard's precedent, its own symbols page). HINT-numeric-surface.
- **Datetime**: fcitx5-android and FlorisBoard give it the text keyboard;
  HeliBoard adapts the number keyboard's delimiters (`/` for date, `:` for
  time — measured). Cheapest honest option: the numeric pad with the
  variation's delimiter emphasized (KP3's emphasis, not repositioning). HINT-numeric-key-set.
- **Email / URI**: keep the text keypad. Two open sub-questions: (a) does the
  judgement/autoswitch stay on (an email is Latin in practice, but the
  judgement exists precisely so the person does not toggle — HINT-email-uri-judgement); (b) an
  optional AOSP-style domain-key tweak (the `.com` on the comma slot,
  `MODE_EMAIL`'s measured precedent) — presentation sugar, listed for
  completeness.
- **`TYPE_NULL`**: fcitx5-android honours it as raw (measured, §3.3); hunmin
  today composes in such editors (the guard's deliberate exclusion). Terminal
  emulators and games set it; composing Hangul in a terminal is usually RIGHT
  (the terminal is a text editor), which is why the guard's comment chose
  fail-open. HINT-type-null exists because the two readings are both defensible and the
  choice is the maintainer's.
- **Caps flags** (`CAP_CHARACTERS/WORDS/SENTENCES`, `initialCapsMode`): could
  arm the one-shot shift at session start. Small, optional, listed so it is
  not lost; no recommendation until the numeric/password work is ruled.

Status note (2026-11-29): the maintainer ruled **HINT-engine-role = A1** — the frontend
owns the modes, and the DECISION LOGIC is shared as pure code across
frontends; no engine mode flag, no ABI change. HINT-numeric-surface, HINT-numeric-key-set, HINT-password-surface–HINT-enter-keycap-and-caps stay open.

## 9. Ruling questions (the maintainer decides; the findings above are inputs)

These are recorded open questions in the issue's analysis-first contract. No
option is picked here.

- **HINT-numeric-surface — the numeric surface**: adopt a numeric pad (N1 or N2, §6.3)? and do
  phone fields share it (recommended shape) or get a telpad?
- **HINT-numeric-key-set — the numeric key set**: which of the owner's `+ - / * =` and
  `. , : ; ( ) [ ]` sit on keys (and where, per §6.3) vs gesture alternates
  (KP7's open exception cells)? and does datetime emphasize its delimiter?
- **HINT-engine-role — the engine's role — RULED A1 (2026-11-29)**: the maintainer chose
  the frontend-local design and, on the cost question, chose to **increase
  shared code**: each frontend reads its own signal and maps it to a common
  `EditorHint` value, then a SINGLE pure policy function (shared header,
  engine ABI untouched) answers "bypass composition/judgement?"; the
  mechanism that bypasses (raw key delivery, TSF composition purge, IBus
  signal lifecycle) stays platform-local. Ruled OUT: an engine option / SPEC
  entry / ABI symbol for the mode (the old B strategy). The ruling applies to
  #343 (fcitx5/IBus) and #344 (TSF), which share the policy function.
- **HINT-password-surface — the password surface**: English page + inert 한/영 (§7.2's
  recommendation), hidden keys, or status quo? and do the guard widenings
  (`WEB_PASSWORD`, number-password) land?
- **HINT-email-uri-judgement — judgement in email/URI fields**: stay on (the judgement's own
  reason) or force English there too?
- **HINT-forced-mode-indicator — the forced-mode indicator**: what the strip shows while a hint
  forces a state (so a dead 한/영 tap is explained, not mysterious).
- **HINT-type-null — `TYPE_NULL`**: compose (today, fail-open) or raw (fcitx5-android's
  measured choice)?
- **HINT-enter-keycap-and-caps — optional, noted for completeness**: the enter keycap label following
  `imeOptions`' action (완료/이동/검색…), and caps-flag auto-arm. No
  recommendation; neither blocks anything above.

## 10. Risks

- **Apps that misreport** (§2): the policy degrades to plain text on unknown
  bits; no mode is keyed on a single unverified flag.
- **Autofill and out-of-band text** (§7.5): FE8's seam; hint modes do not
  touch it.
- **Decimal separator and locale**: the pad is data (`numeric.json`), so a
  locale-specific delimiter emphasis is a data-file change, not code. Korean
  uses `.`; no change needed for the first ship.
- **Negative numbers / exponents**: `TYPE_NUMBER_FLAG_SIGNED` exists; the
  design answer is placement, not a mode branch — N1 carries `-` on the
  flanking column where the measured prior art puts it.
- **Cursor / navigation keys**: the pad keeps the KP6 nav-row precedent
  (editing a phone number needs cursor placement); N1's mode row carries
  ⌫ and ⏎, the nav cluster is an open cell the data file can fill.
- **Accessibility**: keycaps carry stable content-desc ids
  (`KeypadKey#contentDesc`'s pattern — the E2E tier already taps by id, never
  by label), so a new page needs new ids, checked by the same tier.
- **Landscape** (`#296`): the numeric pad's rows must survive the landscape
  re-layout; that lane owns the geometry answer for every page, this one
  included.
- **The trace finding** (§4): the recorders must skip secure editors when the
  password work lands; it is a measured gap in an evaluation feature, not a
  product path.

## 11. Test plan

Per mode, the lane that asserts it — the issue's deliverable asks for this
mapping, and the design's no-engine claim is itself the thing to pin:

| what | where | shape |
|---|---|---|
| the inputType→mode classification (all modes, the constants asserted) | unit tier (JVM) | the SecureEditorTest method: javap-verified constants, pure-function decision table, planted regressions per mode |
| the page policy (secure→English page, numeric→pad, KP9 return memory) | unit tier | `KeypadState`/pure-model decision tests, the `KeypadModelTest` family |
| the numeric data contract (`numeric.json`: shape, provenance, id vocabulary) | ctest data check | the `tools/symbol-data-check.py` family, one row per asset |
| numeric round: pad auto-shows in a NUMBER field, digits and symbols land, return key works | tier E2E | the fixture editor `org.hunmin.testeditor` already has `numberEditor`; the existing uiautomator round shape |
| secure round: English page forced, raw Latin in the editor, 한/영 inert, trace skipped | tier E2E | the existing Espresso/E2E secure round extended |
| the engine's non-involvement | tier B/A | `abi` and `schema-contract` unchanged — the negative assertion is the design's claim; the ABI symbol list and the engine data dir gain nothing |
| email/URI/TYPE_NULL once ruled | E2E or the unit tier | per the ruling; TYPE_NULL is a device probe |

Nothing here adds an engine test, an ABI symbol, or a layout-data schema
change — if implementation discovers it needs one of those, that is a finding
against this design, to be reported before the code lands.

## 12. Frontend-local vs cross-frontend

The issue asks which behaviors are frontend-local. The answer this design
measures: **all of them, for the first ship.**

- **Android** is the only frontend with the rich signal (`EditorInfo`).
- **fcitx5** has an equivalent seam: `CapabilityFlags`
  (`src/lib/fcitx-utils/capabilityflags.h` in fcitx5) carries `Password`,
  `Digit`, `Number`, `Alpha`, `Uppercase`/`Lowercase`,
  `PasswordOrSensitive` — `readable-prior-art`, read from the fcitx5 source.
  The bits are populated by the client toolkit's IM module, so their
  reliability varies by client (GTK/Qt set them; a bare X11 client may not) —
  a measurement, not an assumption, before any desktop adoption.
- **Windows TSF** has `InputScope` (`IS_PASSWORD`, `IS_DIGITS`, `IS_NUMBER`,
  `IS_TELEPHONE`, …) — the documented TSF input-scope API,
  `readable-prior-art` at the API-contract level.
- The Android modes above are a **page + pass-through policy**, both already
  frontend-owned; if a ruling later wants the same suppression on the desktop,
  each frontend reads its own signal and applies the same two policies, with
  no shared code forced by it (FE10's corpus already carries the cross-
  frontend equivalence where it matters). Only HINT-engine-role's cross-frontend mode
  contract would move any of this into the engine — and that is priced in
  §7.3, not chosen here.

**Tracking (split ruled 2026-11-29, for parallel development and
per-platform evaluation):** the Linux half — fcitx5 `CapabilityFlags` AND the
IBus `set-content-type` channel (GTK clients only; Qt declares the pipe but
never sets it) — is #343; the Windows half — TSF `GUID_PROP_INPUTSCOPE`, the
same GetProperty pipeline `displayattr.cpp` already uses — is #344. The
per-platform measurement tables live in those issues, not here.

## 13. Android implementation record (2026-11-29, issue #333)

The maintainer asked to finish #333's Android half; the desktop halves stay
with #343/#344 (the parallel-work split above). Choices marked PROVISIONAL
below are the analysis's recommendations, implemented on that instruction —
they are **not** recorded as maintainer rulings. HINT-numeric-surface, HINT-numeric-key-set, HINT-password-surface–HINT-enter-keycap-and-caps remain open;
HINT-engine-role is ruled A1.

| What | Where | State |
|---|---|---|
| Shared hint vocabulary + the one bypass decision | `frontends/android/app/src/main/java/org/hunmin/ime/EditorHintPolicy.kt` (`EditorHint`, `bypassComposition`) | HINT-engine-role ruled; Kotlin is this frontend's copy of the shared contract (see the porting note below) |
| `EditorInfo.inputType` → `EditorHint` | `HunminInputMethodService#hintForInputType` | implemented; fail-open `PLAIN` for unknown bits |
| Secure guard goes through the shared decision | `HunminInputMethodService#isSecureEditorInputType` | implemented; widened to `textWebPassword` (0xe0) and `numberPassword` (0x10) — Gap 1 closed |
| Trace never opens in a bypassed editor | `HunminInputMethodService#openTrace`, `#resumeTraceIfEnabled` | implemented — the risk finding closed; the key trace also cannot fire because a bypassed key never reaches `HunminAdapter#onKey` |
| Password surface | `KeypadView#setHint`, `#tap` | PROVISIONAL HINT-password-surface: English QWERTY page, 한/영 inert (not hidden — KP13 slots survive) |
| Numeric pad, data home | `assets/keypad/numeric.json`, `tools/symbol-data-check.py#validate_numeric`, `KeypadModel#numericRows` | PROVISIONAL HINT-numeric-surface/N1 + HINT-numeric-key-set: the owner's 23 keys in calculator geometry; app-read data (KP11), engine uninvolved; ctest `keypad-symbol-data` pins the inventory |
| Automatic entry / positional return | `HunminInputMethodService#refreshKeypad`, `KeypadState#enterNumeric` | implemented: NUMBER/PHONE/DATETIME editors open the pad; the mode-slot key restores the original mode (KP9) |
| Gestures on the pad | `KeypadView#fireGesture` | deliberately NONE (other than KP14's swipe-left): the pad has no shift row and no symbol-set cycle |

Verification measured 2026-11-29: `python3 tools/symbol-data-check.py` clean
(23 numeric symbols + negative selfcheck fixtures); the unit tier
(`bash tools/android-unit.sh`, build dir `build-mingw`) **225/225 passed** —
the new tests are `EditorHintPolicyTest` (the shared decision table), two
`SecureEditorTest` cases (the widened guard, the full classifier) and two
`KeypadModelTest` cases (numeric inventory and its KP9 return memory).
`docs-lint`/`req-map`/`wiki-lint` remain as recorded above (one pre-existing
board error, unrelated).

**Device E2E measured 2026-11-29.** `tools/android-e2e.sh x86_64` PASS
includes two new rounds: a NUMBER field shows the pad, commits digits (`12`),
and its mode slot returns to the text keypad; a password field shows the
English page with an inert 한/영 and receives a keystroke. The end-to-end tier requires an
accelerated AVD and the tier skips by design when no device is available;
per-host accelerator state belongs in the host fact file, not here.

Three device findings, recorded rather than hidden:

1. The first numeric round read `''`: `commitSymbolFromTouch` validated the
   key against every symbol page except the new numeric one. Fixed; E2E then
   read the field's own text. The unit tier could not catch this — the seam is a service
   method, not a pure model — which is why the device round was worth running.
2. A `TYPE_CLASS_NUMBER` EditText's own `NumberKeyListener` filters `+` out
   of committed text (measured: `1` where the pad sent `1+`). The pad still
   offers the owner's math set for fields that accept it; the E2E assertion
   therefore uses digits, and the editor filter is a risk (§10), not a bug to
   silently work around.
3. A `textPassword` EditText masks its text to `•` in uiautomator's hierarchy,
   so E2E asserts the surface and that a keystroke arrived; the raw Latin
   identity stays the unit tier's `SecureEditorTest` contract. An MSYS bash bracketed
   Hangul range matches `•` too (measured) — no byte-range assertion was kept.

`field_text()` in the E2E harness was also changed to read the FOCUSED
EditText: with three fixture fields the old "first EditText" reading silently
reported the wrong field.

**Porting note (HINT-engine-role=A1, consolidated).** The decision is one core-owned pure
contract: `libhunmin/include/hunmin/editor_hint.h` defines the closed
`hunmin_editor_hint` vocabulary and `hunmin_editor_hint_should_bypass_engine()`.
Android maps `EditorInfo.inputType` into that vocabulary and this Kotlin file
is its implementation, pinned by `EditorHintPolicyTest`; fcitx5/IBus/TSF map
their own signals into the same enum. The two C headers that #343/#344 had
introduced are now one, with the frontend→libhunmin direction restored
(`docs/architecture.md#§2a`). `PRIVATE` and `SENSITIVE` remain separate values:
TSF's `IS_PRIVATE` is reported but does not bypass (#344's measured behavior),
while fcitx5's `Sensitive` does; merging them would be a maintainer ruling.
No engine ABI, layout schema or judgement rule was added by this work.
