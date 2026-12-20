# DESIGN-ANDROID-CANDIDATE — the Android on-screen candidate surface (FE24/FE25, KP27)

Status: **design proposal for issue #463, revision 2 (2026-12-20), revised after design
validation of rev 1 (commit 1bcdba2). No code, no requirement text and no ruling is
changed here.** Requirement text lives in `docs/SPEC-FRONTEND.md` (`FE24`, `FE25`) and
`docs/SPEC-ANDROID-KEYPAD.md` (`KP27`); the engine model is
`docs/DESIGN-CANDIDATE-MODEL.md` (#456), the offer record schema and Kotlin writer are
`docs/DESIGN-OFFER-RECORD.md` / `OfferRecordWriter.kt` (#428), and press geometry is
`docs/TOUCH-GEOMETRY.md` (#367). This document is the Android wiring only: the on-screen
`dubeolsik` keypad (`KP17`), its candidate surface, the Kotlin FE25 seam, the press-record
extension and the device measurement plan. Hardware Android (#461) and fcitx5/IBus (#462)
are out of scope. "Provisional" means a default for this implementation, not a ruling.
Core/FE25 interface additions needed are named as blockers for the owning task in §8.3,
not worked around in Kotlin.

## 1. Decisions at a glance

| area | proposal | main alternative and why not |
|---|---|---|
| candidate surface | one slot **inside `KeypadView`**, in the existing IME window; no new Window/Activity and no `onCreateCandidatesView()` | platform candidates view is a second surface to size/dismiss; `OverlayActivity` is the modal FE21 Hanja dialog and stays for Hanja only |
| placement | provisional proposal awaiting #285/#429: portrait/unsplit strip above row 0; split tablet landscape inside the KP23 centre gap; all geometry in `KeypadGeometry` | #429 is analysis-only with no ruling/findings and #285 leaves the shape open; placement must not be described as decided |
| height stability | strip height is stable per orientation while on TEXT Hangul and candidate data is prepared; key row heights never depend on candidate visibility | dynamic "while shown" row height reflows keycaps under the finger and breaks KP22; see §2.2 |
| engine wiring | `touchEngine` (`dubeolsik` + `us-qwerty`, KP17) gets `candidate_surface=1`; a single-thread executor runs candidate-data prepare off the key path behind a READY gate; JNI marshals existing/new append-only accessors | a Kotlin ranker/filter is candidate logic (FE2, `ReqMode3`); an unguarded background prepare races refresh/close and lets the first key load data synchronously |
| provisional display | parameterized: `candidate_shown_max` default `1`, `candidate_show_exact` default `0`; margin obeyed from engine (default `0`); tap selects; `candidate_select_key=0`; never auto-apply | hardcoded Kotlin count/hide branch would force a code change on a #308 ruling; count and exact-entry visibility are parameters |
| Hanja coexistence | FE21 `OverlayActivity` dialog unchanged; opening suspends the engine FE24 list and hides the strip; `suspend(0)` on every exit path | two candidate sessions for one layer; source-layer mismatch stays a named issue (§2.4, §8.3) |
| FE25 writer | extend `OfferRecordIntegration` with offer/select/settle hooks over generated `OfferRecordWriter` wiring, executed on a dedicated executor off the key path; machine field mapping in §5.2; opt-in/reset UI in a flag-only generated/source set | calling the writer from the view/service duplicates the seam, adds I/O to the key path and breaks the default-build gate |
| tap boundary | a candidate tap's `commitText` **is** the word boundary: `select(seq, sdMs)` then immediate `roundBoundary(null)` (`kept`); a later Backspace is an ordinary edit, not `backspace-undone` | deferring settlement until an unrelated later boundary records `kept` late and mislabels Backspace on committed text as undo |
| press record | additive optional numeric `dur_ms`, `pointers` (max over gesture), `pid`, `pressure`, `size` on `ui: press`; additive `ui: candidate` action record with no text; intended labels stay in FE25 | an intended-key field or copying FE25 fields into `ui.trace` creates a second home; no raw text is added |
| candidate data | no restricted `candidate/**` in any APK (debug or release) before the #456 licence/AI-Hub ruling; synthetic fixture for tests and `run-as` sideload into an app-private out-of-tree dir for device work | snapshotting a supplied directory into APK assets is still packaging the restricted artifact under B11; see §7 |

## 2. Candidate surface, placement and window behaviour (#285, #429)

### 2.1 One surface in the IME input view

`HunminInputMethodService.onCreateInputView()` builds one vertical root: the
`LayoutPicker` strip (B1) above `KeypadView` (plus an optional strip slot owned by
`KeypadView`). The candidate surface is a child of `KeypadView`, above its key rows (or
inside the centre gap in split landscape, §2.2). It is not a `PopupWindow`, a second
`Window`, or the platform candidates view: no focus change and no window hide/reposition
on show. `onCreateCandidatesView()` stays null and `onEvaluateFullscreenMode()` stays
false (KP22). `onWindowHidden`/`onFinishInput` hide the strip and settle pending FE25
rounds (§2.4, §5.2).

The strip is drawn only while the keypad is `VISIBLE` (KP12), page `TEXT`, language Hangul
(`dubeolsik`, KP17), editor not secure, candidate data is READY, and a non-empty shown
list exists. Symbol, numeric and English pages hide it; because row height is independent
of candidate visibility (§2.2) showing/hiding a chip does not rebuild the grid or resize
the window during typing. Returning to TEXT redraws from the cached engine list. A chip is
one accessible node (KP20): announced name is the full candidate word; device-tier
identity is the view-id resource name `org.hunmin.ime:id/candidate:<engineIndex>` (the
engine list index, not the shown rank); it is not a keycap and carries no shift state. In
the narrow split gap the chip ellipsizes visually (max one line, full word in
`contentDescription`) and shrinks to the reserved strip height; traversal order places the
strip before the key grid (portrait) or at its gap position (split); system cutout/inset
padding still comes from the root insets listener.

### 2.2 Stable placement geometry (#285, #429 open)

Placement is pure data in `KeypadGeometry`/`KeypadModel`, asserted by tier E1. **Rule:
key row heights never depend on candidate visibility; strip height is fixed per orientation
and page while candidate data is READY.** Concretely:

- **Portrait:** existing portrait rows (46 dp, KP13) are unchanged. On TEXT Hangul with
  candidate data READY the strip reserves `CANDIDATE_STRIP_DP = 44` dp above row 0; it
  stays reserved while the page is TEXT Hangul even when no chip is shown, so a chip
  appearing/disappearing does not resize the IME window or move keys. With candidate data
  absent (`prepare` 0, fail-closed) the strip takes 0 dp.
- **Landscape:** reserve the strip **before** dividing the row budget, once per
  orientation (never per chip show/hide). With `half = floor(screenHeightDp × 0.5)` and
  the KP22 5 dp gaps (`ROWS × ROW_GAP_DP = 25`), first compute the headroom above the
  30 dp row floor: `stripDp = clamp(half − 25 − 5×30, 0, 44)` (so `30` on the 411 dp
  tall phone, `44` on the 610 dp tablet, `0` on a shorter display). Then
  `rowHeightDp = clamp((half − 25 − stripDp) / 5, 30, 46)` and
  `gridHeightDp = 5×rowHeightDp + 25`. On the measured 914×411 dp phone landscape
  (`half=205`): `stripDp=30`, `rowHeight=30`, grid 175 dp, total 205 dp = exactly the
  half bound with no KP22 exception (rows are 30 dp rather than today's 36 dp only while
  candidate data is READY). On the 975×610 dp tablet landscape (`half=305`): `stripDp=44`,
  `rowHeight=46`, grid 255 dp, total 299 dp < 305 dp. If `stripDp < CANDIDATE_STRIP_MIN_DP
  = 30` (provisional) the candidate surface is unavailable on that orientation instead of
  exceeding KP22; an overlay or explicit KP22 exception needs a ruling. Rows do not change
  when a chip appears or disappears; only rotation or candidate-data readiness changes
  them.
- **Split tablet landscape (KP23):** the slot is in the centre gap column (`splitGapDp`,
  15 % clamped 48–180 dp), padded 8 dp, width ≤ gap − 16 dp, at the top of the gap column;
  a long word ellipsizes (§2.1). Split rows are wrapped in a container owning the gap
  column once instead of a per-row spacer; key layout per half is unchanged.
- **Geometry verification:** add pure helpers for `stripHeightDp(...)` and
  `totalImeHeightDp = gridHeightDp + stripHeightDp`, and tests for portrait, phone
  landscape (914×411 dp: 175+30=205 ≤205) and tablet landscape split (255+44=299 ≤305).
  `tools/keypad-geometry-check.py` keeps its keycap-only check and gains a total-IME-height
  assertion including the strip bounds; `keypad-split-check.py` gains strip placement.
  Rotation (`onConfigurationChanged` → `KeypadView.rebuild()`) recomputes the fixed
  geometry and redraws the chip from the cached engine list without calling refresh.

**Premise correction (B9):** #429 is open with no comments, findings or rulings; its own
scope makes candidate-window placement, numeric-pad `0` and split-width changes
analysis-only before a maintainer ruling. The current `assets/keypad/numeric.json` still
puts `0` at the far right; #463 changes neither the numeric pad nor split width/gap/KP13
rows. The placement above is a **provisional proposal awaiting #285's shape decision and
#429's placement ruling**. Behaviour-changing implementation of the placement requires the
maintainer checkpoint/ruling; if implementation proceeds provisionally, that decision and
the measurement gate (strip total height, usable editor area, touch reach, overlap) are
recorded before code changes.

### 2.3 Relation to the Hanja dialog

FE21 Hanja keeps `OverlayActivity.ACTION_SHOW_HANJA` (`showHanjaDialog`): glosses,
short/long steps, reverse selection and modal choice. Opening any Hanja session calls
`hunmin_buffered_preedit_candidate_suspend(touchLayer, 1)` through the adapter/JNI and
hides the strip; stale FE24 indices become invalid (count 0, generation advances).
`suspend(0)` is called on **every exit path**: selection, step/reopen, cancel/Back,
Activity destroy/dismiss, window hidden and finish input (state tracked so it is never
left suspended). Only one candidate session owns the layer at a time. Existing gap
recorded, not silently fixed: `openHanjaWindow()` reads the hardware `engine` layer while
on-screen composition lives in `touchEngine`; #463 suspends/hides the FE24 owner only, and
reconciling the Hanja source layer is a named issue (§8.3).

### 2.4 Service paths that must call the candidate hooks

All service paths — not only `touchEngine.onKey` — go through one boundary/invalidation
helper. For every path below the chip is cleared/re-rendered, the FE25 round is settled
where stated, and the context ring cleared where stated. `layerDisplay` is captured
**before** `commitWord`/`reset` destroys the composing word.

| path | chip/refresh | FE25 settlement | context |
|---|---|---|---|
| touch character/digit/function key (`dispatchTouchKeyRaw`, `onKey`) | clear before key; refresh after if READY | new round on shown chip; previous unselected round settled with the observed final word before writing | engine mainline |
| **space** (`dispatchTouchKeyRaw` special case, never `onKey`) | capture `e.preedit()` first, clear chip | `roundBoundary(preeditBefore)` before `commitWord`; then space | ring updated by boundary inside engine |
| symbol commit (`commitSymbolFromTouch`) | clear chip | `roundBoundary(preeditBefore)` before `commitWord` | engine boundary |
| language toggle (`toggleHangulEnglish`, UI/hardware/judgement) | clear chip | `modeSwitched()`; selected settling already at tap | clear in engine |
| delete unit / swipe-left / long-press (`deleteByUnit`, `deleteBySwipeUnit`) | clear chip | Backspace after boundary is an ordinary edit; an unselected pending round settles at next boundary with observed word | engine keys-unreliable resets candidates |
| voice/external text (`commitExternalText`) | clear chip | `roundBoundary(preeditBefore)` before text | engine `external_text` clears ring |
| layout switch (`setLayout`) | clear chip | settle unselected pending with observed word / `modeSwitched` as applicable | engine clears |
| selection move (`onUpdateSelection` abandoning composition) | clear chip | unselected pending → `roundBoundary(observed)` or `unknown` if word unobservable | `candidate_context_clear` |
| `onFinishInput` / `onWindowHidden` / `onDestroy` | hide strip | §5.2 finish-input/secure/shutdown calls | `candidate_context_clear` |
| Hanja open/dialog close (`openHanjaWindow`, receiver/dialog exit) | hide and suspend / resume | no FE25 round from Hanja | untouched |
| keypad visibility/page/secure change | hide on non-TEXT/non-Hangul/secure/hidden; no refresh in secure | secure entry `setSecureField(true)` | secure/selection clear |
| offer round replacement by a new refresh | clear old chip before render | **explicit** `roundBoundary(observedLayerWord)` before writing the new round (never rely on writer's automatic `roundBoundary(null)`, which yields `unknown`) | unchanged |

## 3. Engine and layer wiring (FE2, FE24, KP13/KP17)

### 3.1 Surface and JNI pass-through

`touchEngine` is built per editor from the fixed soft pair (`dubeolsik`, `us-qwerty`,
KP17); at creation the adapter sets `candidate_surface=1` and reads the display-policy
options (§4). The hardware pair keeps its physical surface and is untouched. `hunmin-jni.c`
gains only mechanical pass-throughs exposed through `HunminNativeBridge` and
`HunminAdapter.NativeOps` (so tier E1 can fake them): `candidate_prepare`,
`candidate_refresh`, `candidate_count`, `candidate_text` (precomposed through the same
helper as `nativeLayerDelivered`), `candidate_kind`, `candidate_cause`,
`candidate_first_error`, `candidate_guard`, `candidate_list_guard`,
`candidate_feature(name)`, `candidate_score`, `candidate_margin`,
`candidate_model_version`, `candidate_choose(layer, i)` (returns `Int`; replacement stays
in the layer's delivered string, read through existing `nativeLayerDelivered`, keeping the
valid empty-remainder syllable case distinct from stale `0`), `candidate_context_clear`,
`candidate_suspend`. **Required append-only engine additions (owner #456, ABI acceptance
needed before implementation; §8.3):** `hunmin_buffered_preedit_candidate_typed_key_count`
for FE25 `ew`; display-policy options/accessors `candidate_shown_max` and
`candidate_show_exact`; and the context-level prepare in §3.2. Kotlin carries engine
strings/values for rendering and the FE25 mapping only; it never ranks, scores,
thresholds, classifies a cause or computes neighbours.

### 3.2 Prepare, refresh, invalidation and data

- **Serialized, gated prepare (B1):** candidate.c has no locks, and both `prepare` and
  `refresh` can call `cand_data_ensure(ctx)`. The design requires a context-level
  prepare owned by #456 (`hunmin_ctx_candidate_prepare(ctx, "onscreen", "dubeolsik")` —
  no layer pointer; loads and validates the immutable ctx tables). The service calls it on
  one dedicated single-thread executor before/at layer creation and tracks
  `candidateState = IDLE | PREPARING | READY | ABSENT | CLOSED`. **While not READY,
  `candidate_refresh` is never called on the key path** (no synchronous multi-MB load):
  the key path only processes keys and hides the strip; on READY the main thread marks
  the fresh layer ready and the next key refreshes. If #456 does not add the context-level
  prepare, prepare/refresh/choose must all run on the same per-layer worker with join on
  close; the context-level path is preferred because a background prepare holding a layer
  pointer can race free. On adapter close/`onFinishInput`/`onDestroy`, pending tasks are
  cancelled and the executor joined **before** freeing layers or `ctx`; `onDestroy` shuts
  down the offer executor and joins before `hunminCtxFree`. Tests cover a cold first key
  before prepare completes (no load, no strip, latency bounded) and close while prepare is
  in flight.
- **Refresh timing (one definition):** for every touch key reaching `touchEngine`
  (including boundary, delete and mode keys), once READY, the service times
  `candidate_refresh()` from immediately before the call through the final accessor read
  needed to build the shown list (`lat_us = end_us − start_us`); prepare/load, UI rendering
  and the FE25 writer are excluded. Skip in a secure editor and when no layer exists. It
  clears the chip immediately on any invalidating action (key down, boundary, reset,
  language/layout change, suspend, choose), so a stale index can never be tapped;
  `candidate_choose` returning 0 re-renders and commits nothing.
- **Error model / surface/layout (data facts):** the engine selects data by surface
  (`onscreen`) and layout id (`dubeolsik`): `keys-dubeolsik.bin`,
  `error-onscreen-dubeolsik.json`, `ranking.json`, `lexicon.bin`, `meta.json`,
  `LICENSE.md` under `<dataDir>/candidate/`. The on-screen error file's live `adjacency`
  table is the KP13 keycap-grid adjacency (horizontal immediate neighbour; vertical
  adjacent row overlapping ≥25 % of the narrower keycap). The `1`↔`ㅂ` (`1`↔`q`) and
  `space`↔`ㅠ` (`space`↔`b`) boundary rows are stored only in `evaluation_only` with
  `live:false`; **the runtime loader skips `live:false` rows, so live adjacency does not
  contain them**. Per merged #456 the live word-key log treats space/digit as a boundary
  (FE2/FE4/FE5/FE18); #463 satisfies the "including 1/ㅂ and ㅠ/space" scope only as
  evaluation-only data, not live recovery; live recovery needs the boundary ruling
  (§8.3). A fixture/doctor test asserts the rows exist and are not loaded live. No
  neighbour table is written in Kotlin.
- **Adapter/classifier names:** `HunminAdapter.candidatesOpen()` already means the FE21
  conversion session; the FE24 state gets a distinct name (`fe24ListOpen`/`fe24ShownEngineIndex`).
  `onKey` passes `candidates_open = fe24ListOpen` and the event's base/id (not hardcoded
  `false`/`HUNMIN_KEY_TEXT`) only for the touch layer; hardware remains physical/unaffected.
  The classifier's `HUNMIN_KEY_CANDIDATE_SELECT` maps the **engine index** (not the shown
  rank, which differs when the exact entry is hidden) through `candidate_choose`. With
  provisional `candidate_select_key=0` no key is claimed, so Space stays the boundary.

### 3.3 FE23 context ring and focus

The engine updates its two-word context ring on same-document boundary commits and on a
chosen candidate that ends the word. Android has no document identity (I9), and
`onStartInput` creates a fresh layer (old context already gone), so the "same-document may
keep" exception is not exercised: call `candidate_context_clear` on the fresh touch layer
at `onStartInput`/`onFinishInput`, on a composition abandoned by `onUpdateSelection`, on a
secure-editor transition and on external text. The engine also clears on layout, language,
reset and external text; the frontend does not duplicate those rules. No note crosses
documents (FE23); focus change closes the old word without delivering (Android
convention).

## 4. Display policy, selection and replacement (FE24, FE5, FE18)

- **Parameterized display policy (B6):** `candidate_shown_max` (1..8, provisional default
  `1`) and `candidate_show_exact` (0/1, provisional default `0`) are per-surface
  parameters exposed through the layer option surface (owner #456; distinct from engine
  `candidate_max`, the list cap default 5). The Kotlin presenter reads them (fail-safe
  defaults only if the engine lacks the option) and is a pure function: given engine list
  entries (with index, guard bit `DIST0_FIRST_ENTRY`, text/kind/cause/features), it skips
  exact-typed entries only when `candidate_show_exact == 0` (by engine guard bit, never by
  text comparison) and shows up to `candidate_shown_max` entries, passing each entry's
  **engine index** to `candidate_choose`. A #308 ruling of count or exact visibility
  changes options/data, not Kotlin candidate logic. `candidate_min_margin_milli` stays at
  the engine default 0 (no policy suppression) and is exposed for #308/#464; selection key
  options stay 0. No timeout or key auto-applies. Declining (typing on, boundary,
  backspace, focus loss) keeps typed text. When no entry remains shown the strip hides
  (height still reserved per §2.2) and no offer record is written.
- **Tap selection and boundary (B4):** tapping the chip calls
  `commitCandidate(shownEntry.engineIndex)`: (1) `candidate_choose(layer, index)`; on 0
  (stale) change nothing, clear the chip and refresh on the next key; (2) on 1 read
  `nativeLayerDelivered(layer)` (precomposed). If non-empty, deliver with `commitText` and
  clear the composing flag with the existing `updatePreedit` sequence (same pair
  `commitWord` uses). If it is validly empty (syllable-mode remainder `""`), do **not**
  call `commitText("")`; clear the composing region through `updatePreedit` so the
  delivered prefix stays (test `가` delivered + `나` held, candidate `가`). Word-unit mode
  replaces the whole composing word once (FE4); syllable-unit mode replaces only the
  held span (FE5; `DESIGN-CANDIDATE-MODEL.md` §2.4). (3) **The tap's commit is Android's
  word boundary**: call the FE25 hook `select(seq, sdMs)` then immediately
  `roundBoundary(null)` (§5.2), so the record settles `kept` with
  `dt = offer→tap = sd`. The layer/word is no longer composing; a later Backspace edits
  committed text normally and is **not** `backspace-undone`. This surface does not
  produce `backspace-undone` (only a future frontend that intentionally keeps the chosen
  text composing could); no schema wording is changed here. (4) clear the chip; `choose`
  updates the context ring with the chosen word.
- **Backspace (FE18):** a Backspace that edits the word makes the engine key log
  unreliable; `candidate_refresh` returns 0, the chip hides and no candidate is offered
  until a new word. Backspace after selection is an ordinary edit (§5.2).
- **Secure editors:** no candidate display, refresh, record or offer; keys are forwarded
  literally as today (issue #13).

## 5. FE25 Kotlin writer integration

### 5.1 Seam, clock and off-key-path execution

`OfferRecordIntegration` is always compiled; generated wiring returns a writer-backed
implementation only when `HUNMIN_OFFER_RECORD` is on in the Gradle build, otherwise null.
#463 extends the interface and generated wiring (default build contains no writer class or
marker strings): `offerRound(round): OfferHandle?` (writes one `pending` record per shown
candidate with `oid`, `rk`, `on`, `shown=1`, transient words), `select(seq, sdMs)`,
`roundBoundary(finalWord)`, `setSecureField(secure)`, `finishInput()`, `setEnabled(on)`,
`ingest()`, `timerTick()`, `shutdown()`, `reset()`. All record encode/HMAC/file I/O runs on
a dedicated single-thread executor owned by the service (events carry timestamps captured
on the service path); the key path performs no writer I/O, key creation or HMAC. `lat`,
`sd`, `dt`, `t` are therefore measured on the UI/service path independent of writer time;
writer work is measured separately in measurement (§8.2). Shutdown/finish-input joins or
drains the executor before ingest/close.

**Clock and units (B3):** `TraceSession.begin()` is called when the offer build flag is
armed/opt-in is enabled (not only when a trace sink opens) and `TraceSession.end()` when
both trace sinks and the offer writer are off/destroyed; the writer's own `sessionStarted()`
fallback is not relied on. `s` = that 20-char `started`; `t = floor((nowUs − originUs)/1000)`
ms; `wt` = UTC wall ms at offer; `sd = floor((selectionUs − offerUs)/1000)` ms;
`dt = floor((boundaryUs − offerUs)/1000)` ms; `lat` is the µs refresh interval defined in
§3.2. A unit test with opt-in on and tracing off asserts valid `s`, `t`, `lat`, `sd`,
`dt` (no -1/underflow). Selection tap calls `select` and immediately `roundBoundary(null)`
in the same boundary event, giving `kept` with `dt = sd = offer→tap`; no pending selected
round survives a tap.

### 5.2 Field mapping (Android on-screen)

| field | value / source |
|---|---|
| `v`, `ki`, `crc`, `seq` | writer-owned (schema version, key id, CRC, ring seq) |
| `s`, `t`, `wt`, `lat` | clock above; `lat` = refresh µs interval (§3.2), not prepare/load/render/writer |
| `mv` | `candidate_model_version(layer)`; must be 1–48 chars from the schema ASCII allowlist or **skip the record** with a diagnostic (never throw/drop silently); empty ⇒ skip |
| `sf`/`fe`/`lay`/`llay`/`mode` | `onscreen`/`android`/`dubeolsik` (keypad definition id, FE20)/`us-qwerty`/`hangul` (never hardware layout id; `latin` has no composition) |
| `ok` | engine kind `completion`→`completion`, `correction`→`typo`; `""`/unknown kind ⇒ skip record with diagnostic |
| `cause` | schema-boundary map: `none`→`none`; `substitution`→`onscreen-neighbour`; `transposition`→`transposition-rollover`; `rare_key_recall`→`rare-key-recall`; `omission`→`omission`; `doubling`→`doubling`; engine `insertion` has no FE25 value ⇒ valid fallback `cause=unknown`, `eu=key`, `ei=clamp(first_error)`, `ew=typed key count`, `ed=1`, `ep` derived (§8.3); any other/empty correction cause ⇒ `unknown` fallback; never write an invalid record |
| `eu`/`ei`/`ep`/`ew`/`ed` | completion: `none`/255/`none`/0/0. Typo: `eu=key`, `ew=candidate_typed_key_count(layer)` (required append-only engine accessor, §8.3), `ei=min(first_error, ew-1)` when the engine reports `first_error == ew` (missing final key; FE25 rejects `ei >= ew`), otherwise `first_error`; if still invalid/negative use `cause=unknown`, `eu=none`, `ei=255`, `ew=0`, `ep=none`, `ed=255`; `ep`: `ei==0 ⇒ start`, `ei==ew-1 && ei>0 ⇒ late`, else `middle`; `ed=1` (live radius 1). Missing-final-key clamping is an interim valid mapping; exact `ei==ew` needs an #428 schema ruling (§8.3) |
| `gm` | engine `list_guard`: bit 1 (`DIST0_FIRST_ACTIVE`)→`0x0001`; bit 4 (`SUPPRESS_VALID_ACTIVE`)→`0x0002`; per-entry bit 2 (`DIST0_FIRST_ENTRY`) is the hidden exact entry and has no FE25 bit (schema allows `0x0003` only); test both bits and the empty suppress-valid case (no row) |
| `fm` and values | engine features copied: `frequency`→`fq=round(frequency×1e6)` (`0x0001`), `context`→`cx=round(context×1e6)` (`0x0004`), `edit_cost`→`ec=round(edit_cost×1000)` (`0x0008`), `sc=round(score×1e6)`. Any non-finite/NaN feature clears its bit and writes canonical zero; `fq/cx/sc` round then saturate at int32 bounds; `ec` rounds, clamps uint32. `recent` is binary while FE25 `mr` requires MRU age 0..499, and Android has no personal provider: bit `0x0002`/`mr` and key-frequency/recency bits are omitted with canonical sentinels (`mr=kr=UINT32_MAX`); `sc` must be finite or the record is skipped; this is a named partial FE25 coverage until §8.3's personal-state seam exists |
| `rk`/`on`/`oid`/`shown` | shown rank 0.., shown count (`on`), per-session round id, `shown=1`; no `not-shown` rows under the provisional surface |
| `oh`/`th`/`ph`/`fh`/`oc` | writer hashes `offeredWord`/`typedWord` transiently (`ph` omitted until the engine exposes preceding word; `fh` only when observed); `oc=pending` at write |

### 5.3 Outcomes and settlement

- **Offer/new round:** each refresh yielding a shown chip writes a new round. If an older
  unselected round is still pending, the service **explicitly** calls
  `roundBoundary(observedLayerWord)` first (observed layer display after the key that
  triggered the new round; for boundary paths display before commit). `dismissed` if its
  hash equals old `th`, else `retyped` with `fh`; if the word is empty/unobservable pass
  `null` → `unknown`. Never leave settlement to the writer's automatic
  `roundBoundary(null)`.
- **Selected:** tap boundary (§4) calls `select(seq, sdMs)` then `roundBoundary(null)` in
  one event ⇒ `kept`, `dt = offer→tap`, `sd = offer→tap`; later Backspace is an ordinary
  edit. A mode switch after the tap is a new event, not a round transition.
- **Mode switch:** settle any unselected pending round `mode-switched` (selected already
  settled at tap) then ingest earlier settled rounds.
- **Secure field:** existing writer `setSecureField(true)` settles pending (unselected)
  `unknown` and suppresses writes, key creation, state and timer ingest; leaving secure
  calls `setSecureField(false)`.
- **Finish input / window hide / destroy:** `finishInput()` settles any unselected pending
  round `unknown`, drains the executor and ingests (no selected pending exists because tap
  settles immediately); `onDestroy` calls `shutdown()` (existing writer behavior settles
  selected `kept`/unselected `unknown` as a fallback and zeroizes the cached key). This
  reconciles `finishInput` with `shutdown()` explicitly rather than conflating them.
  Automatic rollback stays engine-owned and off by default (#428).

### 5.4 Opt-in, reset, build gate and partial FE25 state (B8)

- **Settings bus and reset while opt-in is OFF:** `HunminPrefs.OFFER_RECORD_ENABLED`
  exists but the settings UI has no toggle/reset. Add explicit `ImeSettings` fields and
  callbacks: `offerRecordEnabled`, `onOfferRecordEnabledChosen(on)`,
  `resetOfferRecord()`; `installSettingsBus` wires them to the service. When the build
  flag is ON, the service constructs the integration **once** and keeps it alive while
  opt-in is OFF (not null), calling `setEnabled(false)` (stops writes/timer and zeroizes
  cached key/pending, keeps files); this needs a small `OfferRecordWriter.setEnabled`
  method distinct from `shutdown()` (which settles pending and nulls `ingestSink`). Reset
  calls `OfferRecordIntegration.reset()` → `writer.reset()` which deletes `offer-key`,
  `offer-ring`, both state snapshots and clears pending/key even when `enabled=false`
  (new epoch on next opt-in). If the service
  is not connected, the generated flag-only helper `resetOfferRecordFiles(filesDir)`
  performs the same file reset with no live writer. Turning opt-in off stops
  writing/ingesting without deleting until reset.
- **Build gate / no UI in default builds:** the offer-record settings section, its labels
  and row construction live in an added source set (`src/offerRecordUi/java`, or generated
  code) compiled only when `HUNMIN_OFFER_RECORD` is ON; generated wiring exposes
  `createOfferRecordSettings()` returning null when OFF, and the main settings list adds
  the row only when non-null. Default APKs therefore contain no offer-record UI classes or
  labels. Extend `tools/check-offer-optout.py`/`offer-optout-android` to scan default
  classes/dex for the new UI markers and assert no `assets/data/candidate` entry exists;
  test reset with opt-in OFF and an opt-in-without-tracing clock test.
- **Partial FE25 state:** with `ingestSink` null the writer refuses to consume
  (`OfferRecordWriter.ingest()` no-ops and leaves `ingest_seq`); the bounded 512-slot ring
  is overwritten on overflow and `offer-record.py` can read counts, but records are not
  "ingested and then dropped" and adaptive/rollback state cannot be demonstrated on
  Android until the engine personal-state JNI seam exists (no Kotlin state logic, #428
  §5). This is stated as a known partial FE25 outcome and an open dependency, not complete
  FE25.

## 6. Press-record fields from #367/#397

`ui: press` today carries `t, page, key, kind, x, y, w, h, outcome, consumed, commit,
preedit` (`UiTraceRecorder.press`, KP27). #367 measured that one-finger vs two-finger /
left-vs-right thumb offsets and press timing cannot be separated from it, and #397
measured that intended-key labels are absent. Decision for #463:

- **Needed now, optional numeric fields on `ui: press` only:** `dur_ms` (UP eventTime −
  DOWN eventTime); `pointers` (the **maximum** number of simultaneously active pointers on
  the IME window during this keycap press, tracked by pointer id in the input-view root's
  `dispatchTouchEvent` from DOWN through UP/CANCEL, so a second finger landing after DOWN
  is counted); `pid` (the pointer id that hit the keycap at DOWN); `pressure` and `size`
  (raw `MotionEvent` pressure and contact size at DOWN, floats: `pressure=getPressure()`;
  `size=max(getTouchMajor(), getTouchMinor())` px; both emitted only for
  `TOOL_TYPE_FINGER` with `size > 0`, omitted with absent semantics otherwise). They are
  omitted when no real touch produced the record (accessibility click) or the platform
  reports no value — the same absence rule as `x/y/w/h`. No raw text field is added.
- **Candidate taps in `ui.trace`:** candidate acceptance is not a keycap press and today
  would be invisible to KP25. Add an additive `ui: candidate` event with numeric/enum
  fields only, no text: `action` (`shown`/`accepted`/`dismissed`), `rank`, `engine_index`,
  `kind`, `shown_count`; `input-cost.py` counts acceptances separately and does not treat
  them as keycap strokes (reconstructed text scoring is unchanged; FE25 is authoritative
  for offers/outcomes). Also add the between-arm `candidate_arm` (`on`/`off`) to
  `UiTraceRecorder.setSessionMeta`'s `settings` so natural-session OFF vs ON captures can be
  grouped without guessing.
- **Compatibility and opt-in:** `ui.trace` is the separate UI dialect (not the normative
  engine trace), JSON with permissive readers; additive optional fields leave old captures
  readable and old readers ignore unknown keys. Implementation updates
  `tools/touch-geometry.py` (aggregate by key/config/pointer-count, report field coverage)
  and `docs/TOUCH-GEOMETRY.md`; a synthetic old/new fixture pins both shapes; tier E1
  asserts emission/omission. They ride the existing `ui.trace` switch (debug build,
  explicit start/resume, off default, secure never traced); no second flag. Existing
  `commit`/`preedit` stay under that switch; new fields are numbers/enums only.
- **Intended labels are not a press field:** #463 relies on FE25 accepted-correction
  labels (`kept`/`retyped`/`backspace-undone` with `oh`/`fh`, cause/position/guard) joined
  by `s` and `t`/`wt`. Name the join consumer: extend `tools/touch-geometry.py` with
  `--offer-ring <path>` (count-only join by session `s` and `t`/`wt`, reporting accepted /
  dismissed / retyped counts per key, cause and position against pointer/geometry counts;
  never printing text/tokens). FE25 adds no per-press fields and `ui.trace` does not copy
  FE25 fields.

## 7. Candidate data on Android (FE14, #456 B11 gate)

The engine loads candidate data lazily through `hm_data_dirs` from
`<dataDir>/candidate/{lexicon.bin, keys-dubeolsik.bin, error-onscreen-dubeolsik.json,
ranking.json, meta.json, LICENSE.md}`. Today `libhunmin/data/candidate/` does not exist
(the B11 licence/AI-Hub gate), `frontends/android/app/build.gradle.kts` excludes
`candidate/**` from the asset sync, and `CMakeLists.txt` excludes it from install.

- **No candidate data in any APK before the ruling (B7):** remove the rev-1
  `-PhunminCandidateAssetsDir` APK asset-sync proposal entirely. No restricted candidate
  data enters debug or release APKs; release/default builds keep the exclusion and a
  check asserts no APK (release or debug) contains `assets/data/candidate`. The synthetic
  fixture is redistributable, but is also kept out of APK assets to keep the rule and check
  simple.
- **Out-of-APK development/device path:** Android unit tests build a temp directory
  combining `libhunmin/data` plus the redistributable synthetic fixture
  `libhunmin/tests/fixtures/candidate/candidate` and pass it to `nativeCtxNew` (one
  directory; `nativeCtxNew(dataDir)` takes one path, so copy/symlink into one temp root,
  or use the optional second directory in the next bullet). For emulator/device debug
  measurement, `adb shell run-as org.hunmin.ime` (debug APK only; release is not
  debuggable) pushes a supplied candidate tree into an app-private sideload root, e.g.
  `filesDir/hunmin-candidate/candidate/`. Extend the JNI context creation to accept an
  optional second data root (`nativeCtxNew(dataDir, extraDataDir?)`, passing both to
  `hunmin_ctx_new` in order); `HunminDataInstaller` extracts shipped data into
  `filesDir/hunmin-data`, never touches `filesDir/hunmin-candidate`, and uses only the
  shipped root by default. For E2E, `tools/android-e2e.sh` pushes the synthetic fixture
  into that sideload root via `run-as` after installing the ordinary debug APK. No
  hardcoded path or Gradle property in the repository.
- **Missing/malformed data and installer details:** missing data is normal:
  `prepare` returns ABSENT/0, refresh is never called, strip height is 0, no offer record
  is written, typing is unchanged (`prepare` logs once). When the ruling allows
  packaging, `HunminDataInstaller` treats `candidate/` as optional: extract only if
  `assets/data/candidate` exists, copy all files (`.bin`, `.json`, `LICENSE.md`,
  `meta.json`), not only `*.json`; include the optional candidate names in `digest()`;
  remove stale extracted candidate files when the asset is absent; keep `complete()` keyed
  to the required existing subdirs. After the ruling: commit the sanctioned artifact under
  `libhunmin/data/candidate/` with `LICENSE.md`/`meta.json`, remove the exclusion, apply
  the installer rule, confirm `tools/doctor.py` `check_candidate`/`candidate-fixture-check`,
  and record APK size/memory cost (FE14 terms travel with the data).

## 8. Verification, measurement and what remains open

### 8.1 Unit and tier E1 (`tools/android-unit.sh`, `engine-android-e1`)

Extend existing tests rather than adding registrations; measure `tools/ci-time-budget.sh
build` for the added E1/E2 work, not only new registrations (inner loop ≤30 s, slow ≤60 s;
local ≠ CI because tier E1 registers only with `ANDROID_HOME`). Cases:

- **Prepare/close race (B1):** cold first key before prepare completes does not load data,
  shows no strip and stays within a bounded time; prepare ABSENT/0 hides strip; adapter
  close/`onFinishInput`/`onDestroy` while prepare is in flight frees safely (no
  use-after-free); refresh is never called before READY.
- **Engine wiring (host shim + synthetic fixture):** touch layer `candidate_surface=1`;
  dubeolsik keys produce fixture candidates; parameterized `candidate_shown_max` (e.g. 2)
  and `candidate_show_exact` (1) change the displayed list without Kotlin changes; hidden
  exact entry maps the chip to the **engine index** (not shown rank); word-mode choose
  replaces once; syllable-mode choose replaces only the held remainder (`가`/`가나`, empty
  remainder) leaving the delivered prefix; empty-remainder delivery calls no `commitText`;
  stale choose changes nothing; missing data gives count 0/no strip; backspace makes
  refresh 0; mode/language/layout change clears; suspend clears list and Hanja open/close
  `suspend(0)` on every exit path; context clear at `onStartInput`/`onFinishInput`/
  selection-abandon with two editor sessions; no candidate/refresh/record in a secure
  editor; fixture/doctor test that `evaluation_only` rows exist and are not in live
  adjacency.
- **Geometry (B2/B9):** candidate strip reserved stable height per orientation; phone
  landscape 914×411 dp total IME 205 ≤205; tablet landscape split 255+44=299 ≤305;
  low-headroom orientation hides strip instead of exceeding KP22; rotation rebuild; no
  row-height change on chip show/hide; no-overlap; accessibility name/id and traversal;
  long-word ellipsis in narrow gap; Hanja hides strip; numeric pad/split unchanged.
- **Kotlin writer seam (B3/B4/B5/B6/B8):** offer/select/settle reaches `kept` at tap
  (`dt=sd=offer→tap`) and `dismissed`/`retyped` with explicit observed final word;
  mode-switched/unknown/secure/finish-input/shutdown transitions; `sd`/`dt`/`t` ms
  floor-divided and `lat` µs interval; opt-in-without-tracing has valid `s/t/lat/sd/dt`;
  fixture mapping tests for completion, 1-key typo, insertion fallback, omission at end
  (`first_error == ew` clamp), known causes, unknown/empty kind/cause, NaN/inf features,
  `sc` saturation, invalid/too-long `mv` skips record, guard bits and suppress-valid empty
  list; writer runs off the key path (key handler returns without file I/O); secure
  suppression; opt-in off creates no files/key/timer; opt-in off reset still deletes
  key+ring+state; ring bytes contain no synthetic words; `offer-optout-android` scans
  actual default APK classes/dex for markers/UI labels and asserts no
  `assets/data/candidate`.
- **Press/candidate UI records:** old/new fixture and reader tolerance; emission/omission
  of `dur_ms`/`pointers` (max-over-gesture including a later second finger)/`pid`/
  `pressure`/`size`; accessibility click omits; `ui: candidate` action record has no
  text; `meta.settings.candidate_arm`; `touch-geometry.py --offer-ring` count-only join
  fixture; no FE25 fields copied into `ui.trace`.
- **Owner seam:** `candidate-model-test` already covers refresh/guards/choose/suspend/FE23
  in C; new append-only engine accessors/options/context prepare need C tests plus tier E1
  pass-through cases; ABI symbol list updated deliberately at implementation.

### 8.2 Device and emulator measurement [device], [person]

Run on the named emulator **`hunmin-e2e` AVD, API 35, x86_64** (existing E2 tier) and the
real phone **Samsung SM-F971N, API 37, serial R5KL808WBPN** when available (the #367/#397
device). Use direct `bash tools/android-unit.sh` and `bash tools/android-e2e.sh` on this
host where ctest shell registrations die at spawn; keep `builds-android` green. No
supplied prompt text: natural usage only; reports print counts, keys and latency
quantiles, never typed text.

- **Emulator E2E:** ordinary debug APK (no candidate assets); `adb shell run-as` pushes the
  synthetic fixture into `filesDir/hunmin-candidate/candidate`; type a fixture word,
  assert the chip in the platform hierarchy and `org.hunmin.ime:id/candidate:<engineIndex>`,
  tap it and assert the candidate text in the testeditor (hierarchy, not logs); rotate
  portrait→landscape→portrait and assert strip geometry/IME total height; open Hanja and
  assert strip hides and resumes after cancel/back/destroy; numeric/symbol pages draw no
  strip; KP22/KP23 checks stay green.
- **Latency:** record `lat` per refresh (one definition, §3.2) in FE25 plus a debug
  histogram; report warm p50/p90/p95, worst single key, cold first-key separately, and
  writer work separately (offer encode/HMAC/file I/O on its executor). Targets
  (`DESIGN-CANDIDATE-MODEL.md` §7.1): warm p95 ≤2 ms, no key >5 ms, cold ≤10 ms with
  prepare off the key path. Emulator numbers are named as emulator numbers and never
  substituted for phone numbers.
- **Memory:** on the phone measure `/proc/<pid>/status` `VmRSS` before prepare, after load
  and steady state, plus `VmHWM`/sampled peak during load; report RSS delta, peak, artifact
  bytes and APK delta. Emulator RSS is reported with its host named.
- **Offer outcomes (counts only):** read the ring through
  `tools/offer-record.py --ring <path> --json` and report `rounds_shown` (denominator for
  offered rounds), candidates shown, accepted share, accepted precision
  (`rounds_kept/rounds_selected`), false offers (dismissed+retyped rounds /
  `rounds_shown`, with the reader's definitions), backspace-undone,
  mode-switched/unknown, pending, `dropped_overflow`/`dropped_expired`/`dropped_encode`/
  `dropped_corrupt`, and latency quantiles. "Backspaces saved" is a between-arm count
  comparison (surface ON vs OFF, grouped by `meta.settings.candidate_arm`, same
  device/config, natural sessions): delete actions per 100 words/committed characters, a
  count ratio without claiming a per-offer counterfactual. Rotation/landscape/split states
  group separately (`meta.settings`), never pooled.
- **Live report [person]:** the maintainer's natural-use report stays a person item; this
  design fixes what is read and that it contains no text.

### 8.3 Blockers, required rulings and open questions

**Engine/FE25 interface blockers (owners #456/#428; must be resolved before implementation
or the stated approach is not implementable):**

1. **Engine append-only additions for #456 owner + ABI approval:** (a) typed-key count
   accessor `hunmin_buffered_preedit_candidate_typed_key_count(const
   hunmin_buffered_preedit*)` returning the current list's typed key count (`c->nwkeys`)
   for FE25 `ew`; without it valid typo records cannot be produced. (b) context-level
   prepare `hunmin_ctx_candidate_prepare(ctx, surface, layout)` (or engine locking) for
   B1's race/key-path-load fix. (c) display-policy options `candidate_shown_max` (1..8,
   default 1) and `candidate_show_exact` (0/1, default 0) in the layer option surface (or
   equivalent per-surface data parameters), distinct from `candidate_max`.
2. **FE25 schema gaps (#428 is closed; changing schema/fixture needs a maintainer
   ruling):** (a) `first_error == ew` for omitted-final-key corrections is rejected by
   `tools/offer_schema.py`; the design's interim clamp `ei=min(first_error, ew-1)` is
   valid but loses the exact after-last position — exactness needs schema extension or a
   ruling; (b) engine `insertion` has no FE25 cause value; fallback `cause=unknown` is
   valid but lossy — adding `insertion` needs a ruling; (c) FE25 `mr` wants MRU age 0..499
   while the engine exposes only a binary `recent` flag and Android has no personal
   provider; (d) engine guard bits (1/2/4) vs FE25 `gm` bits (0x0001/0x0002); the
   exact-entry bit has no schema bit; (e) #456's design describes a list-level
   suppressed-valid FE25 event with no row shape in #428's schema/fixture/writer — #463
   writes nothing for an empty list and raises the missing row shape; (f) `ph` preceding
   word is not exposed by the engine context ring (omitted until an accessor exists).
3. **#308 show/select policy:** count, margin threshold, selecting key, exact-entry
   visibility. Exposed as options with provisional defaults (one candidate, exact hidden,
   margin 0, tap only, never auto-apply).
4. **#285/#429 open (analysis-only #429):** candidate-window shape and placement are
   provisional proposals awaiting rulings; #429's numeric-pad/split analysis is unruled;
   behaviour-changing implementation of placement needs a checkpoint/ruling (B9).
5. **Boundary shapes `1`↔`ㅂ` and `space`↔`ㅠ`:** `evaluation_only` rows with
   `live:false`; runtime adjacency does not load them; live recovery would change the
   FE2/FE4/FE5/FE18 boundary rule and needs a requirement ruling. Offline evaluation keeps
   measuring them; #463 claims only grid-neighbour corrections among layout keys.
6. **Personal-state seam on Android:** JNI personal-state ingest/provider is not wired;
   `ingestSink` null means the ring is not consumed/dropped, overflow overwrites, and
   adaptive/rollback cannot be demonstrated; no Kotlin state logic is added. This belongs
   to the #428/#456 seam and must precede adaptive figures.
7. **Hanja source layer on-screen:** `openHanjaWindow()` addresses the hardware `engine`
   while touch composition is in `touchEngine`; #463 guarantees suspend/hide and
   `suspend(0)` on every exit path but does not reconcile the source layer. Existing gap,
   splittable to its own issue.
8. **Data licence/provenance ruling:** no `libhunmin/data/candidate/` artifact is
   committed, installed or packaged in any APK until the maintainer rules on
   CC-BY-SA/KOGL/AI-Hub provenance (#456 §4.1); sideload and synthetic-fixture paths are
   development-only and no candidate assets are packaged.
9. **Device latency/memory and live report:** `[device]`/`[person]` pending (§8.2); no
   budget is claimed until the `hunmin-e2e` and Samsung SM-F971N measurements exist.

## 9. Design review response (2026-12-20)

| item | change in this revision |
|---|---|
| **B1 prepare/refresh race** | §3.2 adds a `candidateState` READY gate: refresh is never called before prepare returns READY, a context-level `hunmin_ctx_candidate_prepare(ctx, surface, layout)` (owner #456) replaces layer-pointer background prepare; fallback serialization/join on close is specified, executor is joined before layers/ctx free, and cold-key/close tests are listed (§8.1). |
| **B2 KP22 geometry** | §2.2 removes "rowHeight includes strip while shown": row heights never depend on visibility; landscape strip gets only the leftover within half display (`clamp(half − gridHeight, 0, 44)`); phone landscape 175+30=205 = bound, tablet 255+44=299 <305; below 30 dp leftover the surface hides rather than exceeding KP22; total-IME-height helper/tests and strip assertions added (§8.1). |
| **B3 clock/units** | §5.1 fixes `sd`/`dt`/`t` as floor-divided **ms**, `lat` as the µs refresh interval, `TraceSession.begin()` is called when the offer writer is armed (not only when tracing opens), `end()` when both off, and an opt-in-without-tracing test is added (§8.1). |
| **B4 tap boundary / undo** | §4 and §5.3 make the tap `commitText` the word boundary: `select(seq, sdMs)` then immediate `roundBoundary(null)` ⇒ `kept` with `dt=sd=offer→tap`; later Backspace is ordinary edit, `backspace-undone` is not produced on this surface; explicit final-word argument before a new round is specified, and finish-input (`finishInput()` unselected→unknown + ingest) is separated from `setSecureField` and `shutdown`. |
| **B5 mapping/validation** | §5.2 adds the required `candidate_typed_key_count` accessor (blocker §8.3), precise `ep` derivation, `ei=min(first_error, ew-1)` rule for omitted-final-key, `insertion`→valid `unknown` fallback, empty/unknown kind/cause, NaN/inf feature clearing with canonical zero and int32/uint32 saturation, `mv` 1–48 ASCII validation that skips invalid records, and fixture tests for every case (§8.1). |
| **B6 show policy parameterization** | §4 adds `candidate_shown_max` (1..8 default 1) and `candidate_show_exact` (0/1 default 0) as per-surface parameters (owner #456 blocker §8.3), distinct from `candidate_max`; presenter is a pure function reading them and skips exact entries by engine guard bit; exact-entry test + option-change test added. |
| **B7 debug asset packaging** | §7 removes the Gradle APK asset-sync property; no candidate data enters any APK before the ruling (check asserts no `assets/data/candidate` in debug/release); device/emulator testing uses `adb shell run-as` sideload into an app-private root passed as an optional second `hunmin_ctx_new` dir; tests combine fixture + data in one temp dir. |
| **B8 reset/build gate** | §5.4 keeps the integration alive with `setEnabled(false)` while opt-in is OFF, defines service-backed `ImeSettings` toggle/reset callbacks plus offline generated `resetOfferRecordFiles`, moves UI/section into a flag-only source set/generated hook (default builds compile no UI classes/labels), extends marker/APK scan checks, and adds opt-in-off reset tests. |
| **B9 #429 premise** | §2.2 drops "no change to #429 findings/ruled" and states #429 is open/analysis-only with no comments/findings and numeric `0` still far right; placement is a provisional proposal awaiting #285/#429, no numeric/split geometry changed, and behaviour-changing placement needs a checkpoint/ruling (or recorded provisional proceed + measurement gate). |
| **Non-blocking** | §2.4 enumerates all service bypass paths (space special case, symbol, mode, delete/swipe/long-press, voice, layout, selection, finish/window, Hanja, visibility/page/secure, round replacement) with chip/FE25/context hooks and pre-word capture; §2.1 adds long-word ellipsis/accessibility/inset; §3.1/3.2 fixes `candidate_text` precompose, distinct FE24 flag names, engine-index mapping, single-dir vs optional-second-dir context; §5.1 moves writer I/O off the key path and measures it; §5.4 records null `ingestSink` partial FE25; §6 defines max-over-gesture `pointers`, pressure/size semantics, adds `ui: candidate` and `candidate_arm` meta, names `touch-geometry.py --offer-ring` as the #397 join consumer; §7 adds installer digest/cleanup details; §8.1/8.2 add cold-race, schema-mapping, APK-asset, geometry, accessibility, writer-latency, `VmHWM`, direct-script and E2E sideload checks and `rounds_shown`/drop counts; §3.2 clarifies `evaluation_only` rows are not loaded live. |
