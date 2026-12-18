# DESIGN-MODES — Engine rules for hangul/latin inference

Requirements: `docs/SPEC-MODES.md`. This document covers **which state machine those requirements (ReqMode4,
ReqMode3, ReqMode13) are implemented as inside the engine** and its load cost.

Status: **design direction settled, no core implementation.** The load items are
pre-measurement.

> **The adapter-side detector shipped until 2026-11-01, and it was the opposite
> structural choice from §1** — the ruling below (#164) removed it. `frontends/fcitx5/src/language_detect.{h,cpp}` judged by
> holding a second `hunmin_ctx` on a Latin layout and replaying the buffered word
> when the in-flight preedit empties — not "the mode lives in `hunmin_ctx`".
> Since this section was written it gained a tier-D1 test
> (`engine-d1-language-detect`) and a documented contract. Its answer then was
> discarded by the caller, so nothing user-visible depended on it (issue #132);
> **that measurement was superseded on 2026-11-01 (#164)**, when the engine took
> over the judgement and fcitx5 began acting on
> `hunmin_buffered_preedit_take_judgement`, so the detector and its test are
> gone and the answer is now used. Which design stands is the maintainer's —
> ReqMode3's objection (two frontends answering differently) was settled by that
> ruling: one judgement in the engine, each frontend performing the switch.

---

# 1. Why engine rules (the result of ReqMode3)

If inference is left in the adapter, fcitx5 and Android each end up with their own inference engine, and
the two can give different answers. Then the fact of "the same engine" becomes false. So:

- The decision happens inside `libhunmin`.
- The frontend only (a) passes the key and (b) displays preedit/commit and
  (c) **merely relays** the on/off key combination.
- Since the rule is singular, one core golden proves the behaviour of every frontend.

## Where the mode lives

Currently `hunmin_ic` holds only **one** layout (`libhunmin/src/ic.c:19-34`). Putting the mode
in ic means one ic needs two layouts, and the 조합 버퍼 (composition buffer) becomes two as well.
The romaja layout does not use the composition buffer at all, so which one is alive becomes
unknown to ic — contamination risk.

Therefore **the mode lives in `hunmin_ctx`, and one ctx is one session.** Layout switching is
judged by the engine as a language switch and reported via preedit/commit. The frontend keeps supplying
only the layout id. Only one composition buffer exists — this structure is the premise of Plan B.

- The API is append-only. Existing symbols are not touched.
- We expect about 2 new query hooks as symbols (mode query, on/off toggle).
  `mode` is **not added** to the symbol — ABI append-only convention.
- On settling, update `libhunmin/tests/abi/symbols.txt` with the `nm` command.

## The meaning of the layout-support decision changes

fcitx5 and Android filter the layout selection UI with `hunmin_ctx_layout_supported()` (AGENTS.md).
When a mode is added, the meaning of this filter is **extended from "can this engine execute this
layout" to "does this layout belong to this mode"**. Since both frontends go through the same filter
they cannot diverge, but it is a **test target** — if only one side is fixed they diverge
immediately.

---

# 2. 조합 버퍼 (composition buffer) (the implementation of ReqMode4)

## Definition

From just after the previous delimiter to the next delimiter. **Not syllable unit.**

## The gap between the current engine and the requirement

| | Current | ReqMode4 requirement |
|---|---|---|
| commit point | immediately, per completed syllable | at the delimiter |
| preedit content | one syllable (`jaso_to_string`) | the whole buffer |
| decision point | none | at the delimiter moment, 1 time |

Measurement evidence is in SPEC-MODES ReqMode4 (`world` → `재` is finalized on the 4th key).

## The fact that the decision happens only once eliminates the ghost

SPEC-MODES §MODES-display-flicker wrote that the ghost arises **only when the decision is moved forward to the
middle**. If we decide once at the delimiter, the display does not change twice.

Therefore ghost prevention and the space-timing decision are **satisfied at the same time.** MODES-display-flicker's
mutual exclusivity of the options truly holds at the moment we decide to move the decision forward.

---

# 3. on/off key hook (ReqMode13)

`hunmin_ic_set_option()` has a precedent of accepting a preedit-string override
(`ic.c:610`). A new option is added here.

## Allocation (SPEC-MODES §MODES-key-assignment — DECIDED 2026-10-31)

The maintainer ruled (verbatim, issue #159; recorded in
`wiki/decisions/2026-10-31-han-eng-modifier-compound-special-functions.md`): a single
press is the manual switch, and **modifier + 한/영 is the special-function namespace** —
voice input, auto-mode switch — as the **default**, **selectable in the config dialog**,
**on all three frontends**.

Three consequences for this document:

- **The value is an engine option, not a layout row.** The earlier question here ("the
  key combination placement can go in as a layout row, and that fits the convention
  better") is now answered by the requirement plus a measurement: the key must behave
  identically in every layout, and no layout can name it — 15 layouts, 47 keys each,
  **0 non-printable keys** (`tools/keymap-fixture.py`). So the hook stays top-level and
  the assignment is a value the engine holds (ReqMode13), which the frontends read and the
  dialog writes.
- **It has to be readable as instructions, not computable per frontend.** The dialog
  shows the composition, so the engine owes a way to *describe* it (the ReqMode13
  "explainable" bullet), beside the value itself.
- **The per-platform physical key stays the frontend's.** The engine holds the *semantic*
  assignment (which modifier carries which function); each frontend maps it to its own
  keycode (KANA 218 / `LANGUAGE_SWITCH` / bare `ALT_RIGHT`; `VK_HANGEUL`; fcitx5's
  `FcitxKey_Hangul`, which needs the trigger-ownership answer first — collision map:
  `docs/OPTIONS-MEASURED.md` §KEY-ASSIGN-2).

Still open, and named in the ruling record: which modifier carries which function,
whether the addon may shadow fcitx5's default `Hangul` trigger, and where a changed
composition is stored when no store crosses platforms.

## Where to place it

- It must be a **top-level key hook** rather than a standalone key, so that the requirement
  "identical whichever layout it is pressed in" holds.
- This hook must be processed before inference — pressing the hangul/latin key while inference
  is on is the signal "do not do this automatically".

Both bullets are pinned by tier A `engine-key-rule`, and neither by a layout-specific case:
`KeyRuleTest.TheHookFiresInEveryLayoutTheEngineShips` drives the single press and the compound
press through every layout the engine can instantiate (a census over the shipped data, so a
new layout file fails it until it is placed), and
`KeyRuleTest.TheHookIsDecidedBeforeTheBufferIsFed` fires the hook with a syllable in flight.

The second bullet stopped being an ordering claim when ReqMode8's judgement landed (#164): the
toggle's boundary used to run it, so with `autoswitch` on and `hello` in flight a press
delivered the judged Latin reading (`hello`) *and* left `LATIN` for the frontend — one press
answered twice. The press is now a boundary that does not judge (`boundary(l, false)` in
`hunmin_buffered_preedit_toggle_language`): the word goes out in the language that was active
and `hunmin_buffered_preedit_take_judgement()` answers `-1`. The case asserts that against a
control where a KEY boundary must still judge the same word, so a dictionary that failed to
load cannot make it pass vacuously, and against the feature-off run, so "as typed" is an
equality rather than a typed string.

## The special-function dispatch (implemented 2026-10-31)

Ruled the same day, in the maintainer's words: *"each frontend can have default key code and
custom ones and provide it to engine. then engine processes them and invoke frontend side
interface which implements the feature or processes by itself. if the feature is not
supported at the platform, it can just refuse to service."* Recorded in
`wiki/decisions/2026-10-31-special-functions-engine-resolved-frontend-implemented.md`.

The split it fixes, which is what removes the three coexisting mechanisms:

| who | owns |
|---|---|
| frontend | the platform key codes (default + custom), mapping them to `hunmin_key_event` with `language_key` and `mods`, and the **implementation** of a function it alone can perform |
| engine | the binding `function → chord bits`, the resolution of one event to one function, the refusal, and the functions it can perform itself |

The seam is five append-only symbols (`hunmin.h`): `hunmin_buffered_preedit_special_bind()`
(the frontend seeds the table from its default, then its store), `..._special_chord()` (the
dialog reads what is bound), `..._special_host()` (registers `{user, supports, perform}`),
`..._special()` (resolve and service; returns the function, `0` for not-ours, `-1` for
refused) and `hunmin_special_name()` (one spelling for dialogs and logs). The classifier
stays pure: `classify()` answers `HUNMIN_KEY_LANGUAGE_CHORD` for the gesture and never runs
foreign code — `..._special()` is the one call that can, and the frontend makes it.

Two consequences worth keeping in view: the engine **ships the ruled defaults** (`VOICE = Alt`,
`AUTOSWITCH = Ctrl`, 2026-10-31) so a frontend that seeds nothing still agrees with the other
two, and a frontend that has its own store replaces one entry; and a refusal is `-1`, which the
frontend answers by passing the key through — a refusal that swallowed the press would be a
dead key.

**SHIFT is a special combination with the language key, and nothing else.** The ruling is the
maintainer's, verbatim: *"make shift to be available for special key combination. if it is used
with normal characters, work as capitalize. but with special combination such as shift + han/eng,
it should be able to do special work."* The engine does not widen `HUNMIN_MOD_CHORD` for this:
the event already carries Shift in its own field, and the language-key branch adds it —
`special_want()` = chord bits | SHIFT, called by both `classify()` and `..._special()` so the
gesture recognised and the gesture serviced cannot drift. An ordinary character therefore never
reaches a SHIFT binding (capitalize keeps working), and a chord with no binding — Shift
included — still answers the plain toggle.

### The value the `AUTOSWITCH` function flips (issue #165, 2026-11-01)

ReqMode13 says the on/off state is **one** value and the engine owns it, with a key
combination and a settings surface as two paths onto the same state. The state now
exists, and only the state: what the surfaces are wired to is listed here so the gap
is a recorded one and not a surprise.

| what | measured fact |
|---|---|
| the name | `"autoswitch"`, accepted by `hunmin_ic_set_option()` and through the layer by `hunmin_buffered_preedit_set_option()`. Value contract is the one `"caps"` already has: coerced by `!!`, so any non-zero is ON (appended to the ABI, `libhunmin/tests/abi/symbols.txt` 52 → 54) |
| the default | OFF with no option call at all — the B3 ruling of 2026-10-11 (the feature's additional data ships separately and the option is the transition lever) |
| the query | `hunmin_ic_get_option()` / `hunmin_buffered_preedit_get_option()`, returning the value through an out-parameter. An unknown name answers `false` and leaves the caller's int untouched; the `w/W/z/h/H` overrides answer `-1` for "not overridden, the layout default", which is a value and not an unknown name |
| where it lives | a field on `hunmin_ic`, and `attach_ic()` carries it across the ic re-creation a language toggle performs. Without that carry, a settings surface writes ON and the next 한/영 press silently restores OFF — measured red by `KeyRuleTest.TheAutoswitchStateSurvivesALanguageToggle` against the pre-carry code. `hunmin_ic_reset()` does **not** clear it: a preference is not input state |
| the key beside it | already the engine's, unchanged: `hunmin_buffered_preedit_special_chord(l, HUNMIN_SPECIAL_AUTOSWITCH)` answers the ruled default `Ctrl` (Table A, 2026-10-31), so a dialog that shows value + chord spells neither of them itself |
| the transition | `hunmin_buffered_preedit_special()` flips the value when it services `AUTOSWITCH` — the engine's, not each frontend's `perform` (ruled 2026-11-01, below). Only a serviced press flips; `special_peek()` never does |
| the data gate | ON is refused where the modes word list is absent: `hunmin_ic_set_option(...,1)` answers `false` and leaves the value at 0, and the chord answers `-1` from `..._special_peek()`, so the key passes through (issue #169). OFF is always accepted. The state never reads enabled on a machine that cannot judge |
| the presence query | `hunmin_ctx_autoswitch_data_present(ctx)`, resolved through `hm_data_dirs` (the same search as the hanja/krdict/idioms tables and `..._load_english_shipped()`), computed once per context. A frontend draws its row from it, so "off by choice" (value 0, present 1) and "off, data missing" (value 0, present 0) are the pair, not two stores |
| the policy off-switch | Under `HUNMIN_COMMIT_PER_SYLLABLE` autoswitch is off: `hunmin_buffered_preedit_get_option(..., "autoswitch", ...)` answers 0 whatever was stored, a fresh layer starts at 0, and `hunmin_buffered_preedit_autoswitch_reason()` names the policy (`"autoswitch off: syllable commit policy (HUNMIN_COMMIT_PER_SYLLABLE)"`) so "nothing happened" is distinguishable from "off" (issue #207). The settings-time reconcile (writing syllable commit writes autoswitch=off) is the frontend half, still pending |

**The transition is the engine's (ruled 2026-11-01, issue #165).** Verbatim:

> The engine, in hunmin_buffered_preedit_special() before the host's perform — one line,
> one home, all three frontends agree by construction

So `hunmin_buffered_preedit_special()` flips `autoswitch` beside the resolution and *then*
calls the host's `perform`, which stays the platform half (TSF records the request, Android
logs "not yet implemented"). The consequences worth keeping straight:

- **Only a serviceable press flips.** The flip sits after `special_peek()`'s `fn <= 0`
  return, so a refusal (`-1`, no host or `supports()` said no) and a not-ours event (`0`)
  leave the value alone — a platform that cannot honour the state does not move it.
- **`special_peek()` never flips.** It answers a platform "test" phase, and a test that
  changed the state would toggle twice per key press.
- **No frontend writes it from `perform`.** With the engine owning the transition, a
  frontend's `perform` writing the option again would double-flip; what a frontend does
  there is the feature work the data gate enables.
- **The B3 data gate is in the option and in the key, in one place** (issue #169). The
  feature is enable-able only where its data is present (`docs/SPEC-MODES.md` §ReqMode13,
  the default bullet), so `hunmin_ic_set_option(ic,"autoswitch",1)` answers `false` and
  leaves the value at 0 when the modes word list is not installed: a stale stored
  preference on a machine without the package cannot half-enable the switch. OFF is always
  writable, so an install that lost its data can still record the preference. The chord
  refuses the same way (`hunmin_buffered_preedit_special_peek()` answers -1, the key passes
  through, nothing flips) because the two surfaces write one value — a keyboard path that
  could turn ON what the settings row refuses would be the half-enable this gate exists to
  prevent. **Ruled 2026-11-01 (issue #169).** Asked whether the chord should refuse too,
  when the issue's own text names only the option, the maintainer answered: "유지: 지금처럼
  special_peek가 -1, 키는 통과 (같은 값에 두 표면이니 일관)" — so the chord refusal is
  confirmed rather than a latent delta.
- **The presence question has its own name, and it is not the layout answer.**
  `hunmin_ctx_autoswitch_data_present(ctx)` is the data half: it resolves `modes/en-US.json`
  through `hm_data_dirs` — the same search the hanja/krdict/idioms tables and
  `hunmin_buffered_preedit_load_english_shipped()` use — so no frontend assembles a path and
  a context built with explicit dirs (Android's sandbox) answers like a `HUNMIN_DATA_PATH`
  one. It is computed once per context and cached, so a settings row and the option writer
  cannot disagree. `hunmin_ctx_layout_autoswitch_capable()` stays the LAYOUT half (whether
  the keys emit jamo the judgement can be about, §E), which is a different question.
  "Present" means the file parses as a word list AND holds at least one usable word.
  That is the load's own acceptance after the 2026-11-01 ruling on issue #173 (a damaged
  ELEMENT is skipped with a warning and the file still loads), so an install with one bad
  entry degrades to a smaller dictionary instead of being refused here — the gate and the
  load must not disagree about a file the engine reads. What answers 0 is a file that does
  not parse, and one that parses but yields no word at all: the load would answer 1 with an
  empty set, which is the confident-zero state the gate exists to keep out.
  **Ruled 2026-11-01 (issue #169)**, on that reading being offered
  against the cheaper "the file exists": "지금대로: word list로 파싱될 때만 설치됨
  (깨진 사전 = 미설치)". The disabled row's reason is the PAIR, not a new code — value 0 with
  presence 1 is off by choice, value 0 with presence 0 is off because the data is missing.
  The answer is cached per context, so a data package installed while a context is alive is
  not seen until that context is rebuilt (an IME restart; the same liveness the word set has
  once it is loaded). **Installation is not loading:** the gate answers whether the file is
  installed, while the judgement reads the layer's own set (`hm_wordset_ready`, surfaced as
  `hunmin_buffered_preedit_english_ready()`), so a frontend must still call
  `..._load_english_shipped()` — issue #164's flow, where the judge abstains rather than
  calling every word not-English.

**The first surface that reads it is fcitx5's** (issue #176,
`frontends/fcitx5/src/config.h#AutoswitchAnnotation`): the row's label is the chord above, the
value it stores is what the engine accepts back (so "off by choice" and "off, data missing" are
the presence pair and not a second field), the addon re-applies the value when a layer is rebuilt,
and `engine-d1-fcitx5` drives all four halves. fcitx5's config protocol has no disabled widget, so
the missing-data state is text in the item's description and tooltip rather than a greyed control.
The shape the other two surfaces copy, and the four traps it cost, are `docs/MODES-SURFACE-B.md`.

Pinned by `KeyRuleTest.TheAutoswitchOptionIsOneValueTheLayerReadsBack` (default, both
writes, the `!!` coercion, the unknown-name rejection, the chord),
`KeyRuleTest.TheAutoswitchStateSurvivesALanguageToggle` (the carry, both directions, and
`reset()` leaving it alone), `KeyRuleTest.TheAutoswitchChordFlipsTheOneValue` (peek does
not flip, a serviced press flips both ways, a refusal does not, and VOICE is not a second
writer) and by the gate's own three cases: `KeyRuleTest.EnablingItWhereTheDataIsPresentIsAccepted`
(the accepted half, so "off" there is off by choice) with
`AutoswitchDataGateTest.TheDataTheSwitchNeedsIsReportedAbsent`,
`...EnablingItWhereTheDataIsAbsentIsRefused` (option refused, chord refused, value untouched)
and `...AnInstalledButBrokenDictionaryDoesNotCountAsData`. Those three build a REAL data
tree holding only `layouts/` and `compose/` and point a context at it: the run still has
`HUNMIN_DATA_PATH` on the full data dir, so a negative answer proves the context's own
search is the one consulted.

### Windows (TSF) — the second frontend on the dispatch (2026-10-31)

`frontends/tsf` wires the same five symbols. What the adapter owns and what it asks:

- **The physical key with ANY modifiers is the entry point** (`IsLanguageKeyVk`), while
  the plain toggle keeps its old exact-modifier match. The distinction is measured, not
  stylistic: the exact match is what keeps a configured `Shift+Space` binding from firing
  bare, and it is also why a `Ctrl+한/영` press never reached the layer at all until the
  bare-only lookup was added — and why that lookup matches **bare entries only** (a
  configured alias whose key is Space turned every ordinary space into the language key
  once).
- **A host is registered per layer** (`RebuildLayer`), beside the layer's construction.
  `supports()` answers per function: `AUTOSWITCH` is serviceable and the perform records
  the request (the state itself is 0.3's data-gated feature, issue #2 — the same shape
  Android's `toggleAutoHangulEnglish` has), `VOICE` **refuses** because this frontend has
  no recogniser, which is exactly the ruling's "if the feature is not supported at the
  platform, it can just refuse to service". A refusal passes the key: nothing is
  swallowed.
- **The test phase asks the engine, not a guess.** `hunmin_buffered_preedit_special_peek()`
  was added for this: TSF answers `OnTestKeyDown` before `OnKeyDown`, and a host told
  "mine" in the test that then does not receive the down drops the key (the measured
  `dkssud1` defect class). The peek runs the same resolver without calling the host, so
  test and down are one decision — the same role `hunmin_ic_peek_key()` has.
- **`HUNMIN_MOD_GUI` never reaches the engine from TSF**: `hunmin_tsf_keymods_from_state()`
  derives SHIFT/CTRL/ALT only, so a GUI chord bound in the table simply does not fire on
  Windows. Recorded, not fixed — the modifier vocabulary is the frontend's, by the ruling.

Pinned by `TsfConfigTest.TheHanEngKeyCarriesTheSpecialFunctionOnAChord` (performed /
refused / unbound-is-the-toggle, all three) and, on the engine side,
`KeyRuleTest.ThePeekAnswersWhatTheCallWouldDoAndPerformsNothing`.

## Can it be expressed as data

AGENTS.md: "Layouts are data, never code." The earlier reading here was that the key
combination placement could go in as a layout row. **MODES-key-assignment's ruling closes that off:** the
key must behave identically in every layout while the hook is the physical 한/영 key,
which no layout names (0 non-printable keys across 15 layouts), and the composition has
to be readable and changeable from the config dialog. So it is an engine-held option
whose *semantics* are data-shaped (a function→modifier table) and whose *storage* is the
existing `set_option` path — not a row in any layout file.

---

# 4. Load — pre-measurement [E]

The cost of the engine invariant change that Plan B (extending the buffer to the delimiter) requires.
**Since nothing has been measured, the following is not an estimate but a list of things to confirm.**

| Item | Why |
|---|---|
| libhangul parity | `hunmin_ic_process()` goes beyond "one key processing" to "word processing". Full re-verification of goldens needed |
| composition unit change | syllable → word. The composition boundary of every layout changes |
| `STR_CAP` 64 truncation | When the buffer overflows it is **silently truncated.** The effective ceiling of the cap (SPEC-MODES §MODES-buffer-cap) |
| preedit length | The point the user warned about directly. Editors differ in reaction (NOT MEASURED) |
| ROMAJA | The only engine that does not use the composition buffer. What does this side look at when deciding |

## How to measure

Parity becomes existing infrastructure — all of `tests/golden/` is tier A. preedit length and
truncation need real editors as targets, and Android does not have a soft keyboard yet
(AGENTS.md P5). **Do not recommend starting implementation without the numbers in this
document.**

---

# 5. Measurement and harness design (folded from MODES-METRICS, #272 D4)

<a id="4-measurement-and-harness-design-folded-from-modes-metrics-272-d4"></a>

> Folded per issue #272 (D4). Metric definitions, corpus terms and reproduction
> methods are in `docs/MODES-MEASUREMENT.md`. This section holds the design
> rationale and harness lessons that apply in multiple places. Cite measurement
> facts from their authoritative homes, not from here.

## 5.1 Harness lessons (formerly MODES-METRICS §3)

### Harnesses that were unfit (all returned "confident zeros")

| Harness | Defect |looked like |
|---|---|---|
| `count-corpus.py` | `len(obj) > 40` discards all short JSON bodies | All JSON counted as 0 |
| `count-corpus.py` | `obj.get("data", [])` discards other schemas | Records disappear |
| `metric-2-3.py` | Passes Hangul to `hunmin-sim --keys` (which requires keyboard keys) | Empty commit |
| `measure.py` | conjoining (U+1100) vs compatibility (U+3131) jamo | All None |
| `measure.py` | jungseong range ends at `JUNG+9` (actually `+20`) | Missing ㅜㅛㅠㅡㅣ |
| debug probe | `hunmin_ic_commit` is a **destructive** read; read per key | 사람 → 람 |
| `tools/modes-metrics.py`, first run 2026-11-04 | typed punctuation as its own ASCII key; sin3-p2 types `; " '` as Shift+P / Shift+K / Shift+J | 31 of 1,000 sentences "untypeable", 969 graded, −12.78% — **void**; `docs/MODES-MEASUREMENT.md` §1.2/§1.3 define the corrected measurement, and the corrected run is history (§6) |

**Every failure in this file has the same shape: a plausible-looking number
produced by a tool that cannot fail loudly.** The seventh member of that table is
this document's own harness: its first run was committed and quoted before the
literal probe existed, so those figures travelled (commit `8fc387d`, PR #254).
The correction is a probe, not a nudge — see `docs/MODES-MEASUREMENT.md` §1.3(a).

### Filter table (unusable — its numbers were declared invalid)

```
filter          runs     EFFECT    COST
raw 7.85M    7,850,834    88.7%   84.5%
len>=2       7,839,312    88.7%   84.5%   ← 2자 필터는 비용 없다
len>=3       7,653,438   100.0%   50.7%   ← 3자 필터가 COST를 반으로
len>=4       6,268,792   100.0%   21.8%
len>=2 top200k  200,000  100.0%   80.0%   ← 실용적 선택지
```

The `len>=2` cap of 200k is written as 2.5 MB, EFFECT 100%, COST 80% — but this
figure is **a re-measurement target and has no basis, because the procedure that
produced the filter table below is invalid.** It must be re-measured with the
conclusion that `len>=2 top200k` is the "practical choice" at its center.

`len>=4` dropping to COST 21.8% is the only power-saving step in the table that
points in the right direction: **length filters are the direction of the work**
(SPEC-MODES §MODES-short-word-threshold).

### Keystroke inversion rules — obtained by brute force

`hunmin_ic_process` takes US-QWERTY characters (header: "case encodes shift,
0x08 is backspace") — therefore a Hangul word must be turned back into a
keystroke sequence. Those facts were obtained by brute-forcing the engine (not
by reading a table):

```
가→rk   나→sk   사→tk                      초성/중성: 예상대로
사+t→살   사+t+T→ㄳㅆ   사+tt→삿             쌍받침은 키를 두 번
rnR→굮   rnrR→국ㄲ                        시프트는 자음 쪽
```

The inversion in `measure.py` now produces the correct keys (`사람` → `tkfka`,
verified with `hunmin-sim`), **but with ctypes the same keys return `람` while
the CLI returns `사람`.** One unexplained difference remains in the receive
path. That `hunmin_ic_commit` is a destructive read, so reading per key, was
part of that difference, and reporting "the receive path is broken" without
comparing the two paths with the same keys was mistake number 14.

**Recommendation:** do not build more new harnesses; use the **already existing
and verified X11 e2e path** (`tests/e2e/`, the dkit client) — real key input
works there and there is no inversion. If that cannot be done, add a test-only
entry point to libhunmin that receives finished text. Neither re-derives the
combination rules the engine has already implemented.

### What was built instead, and why it is not a seventh member of the table (2026-11-04)

`tools/modes-metrics.py` is a new harness, so it has to answer the recommendation
above rather than quietly become the seventh row. Three answers, each a
measurement rather than a preference:

- **It does not re-derive the combination rules.** Hangul keys come from
  `tools/jamo-keytable.py`, which probes the engine per jamo in its slot
  (`사람` → `nfyfz`, 겹받침 as two jong keys) and records which twin 중성 it chose.
  The one thing these lessons prove is fatal — a hand-derived jamo→key map — is not in the
  path.
- **The X11 e2e path cannot answer this question.** It types real key events into
  a real client, which is why it has no inversion; but MODES-metric-pass-line grades what the
  *judgement* decided per eojeol, and that answer only exists in
  `hunmin_buffered_preedit` (`take_judgement`, the delivered script). Reading it
  off a client's text afterwards cannot tell a correct switch from a lucky
  coincidence, and it needs an X session. The harness drives the same layer
  `tools/sim.c` drives, at the seam the frontends sit on.
- **The unexplained ctypes difference is now a control, not a footnote.**
  The lessons above recorded ctypes returning `람` where the CLI returned `사람`. The harness
  compares its replay against `hunmin-sim --judge` for the same key string — every
  10th sentence by default, `--cross-check-every 1` for all — and **one mismatch
  fails the whole run** with both answers printed. The 2026-11-04 run compared 99
  sentences and found 0. A run whose receive paths disagree produces no number.

Two more guards sit on the same principle, because the six failures above all returned
a confident zero: the OFF arm must deliver every eojeol as written (1,000 of
1,000 do; a sentence it could not would be counted, not averaged in), and `--selfcheck` asserts that the
comparator notices a changed sentence, that the transition count matches a hand
count, and that the two receive paths agree — registered as ctest
`modes-metrics-selfcheck`, so the guards run where a guard that cannot fail would
otherwise stay green.

---

# 6. References

- Requirements: `docs/SPEC-MODES.md` (ReqMode4, ReqMode3, ReqMode13, MODES-key-assignment; cite REQ ids)
- Engine: `libhunmin/src/ic.c`, `libhunmin/src/buffered_preedit.c`
- Measurement, corpus terms, and reproduction: `docs/MODES-MEASUREMENT.md`
- Core implementation decisions: `docs/DESIGN-CORE.md`
- Frontend design: `docs/DESIGN-FRONTEND.md` (stub paths kept for history)
