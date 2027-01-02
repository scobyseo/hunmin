# DESIGN-ANDROID-CANDIDATE — the Android on-screen candidate surface (FE24/FE25, KP27)

**2026-12-25 #308 update:** candidate selection keys are configurable on desktop frontends with default F1/F2 for displayed ranks 0/1 and additional ranks unbound (`docs/DESIGN-CANDIDATE-MODEL.md` §2.7); `candidate_digit_select` is removed and no digit or Space key is claimed by default or through that removed option; explicit digit/Space selection bindings are allowed when the user configures them on desktop frontends (maintainer ruling B in §2.7). Independently, every Android layer keeps all selection bindings unbound and exposes no selection-key configuration, so Android claims no digit/Space/key candidate selection. Android on-screen candidate selection remains tap/gesture only, no selection-key setting is exposed, the Android layers keep all rank bindings unbound, and the physical-keyboard candidate surface remains out of scope per KP27. Earlier passages naming `candidate_select_key=0` or later #308 binding describe the pre-amendment provisional state.

Status: **design proposal for issue #463, revision 3 (2026-12-20), revised after
re-validation of rev 2 (commit 0f2bb57). No code, no requirement text and no ruling is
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
| placement | portrait: horizontal strip above row 0; landscape (2026-12-24 #429 direction): vertical stack in the KP23 centre gap (split tablet) or in the right side gutter of the centred 60 % key band (phone unsplit); all geometry in `KeypadGeometry` | #285 candidate-window shape remains open; #429's maintainer direction settles landscape width/vertical-list placement but not the numeric `0` placement or top-strip controls |
| height stability | strip height is stable per orientation while on TEXT Hangul and candidate data is prepared; key row heights never depend on candidate visibility | dynamic "while shown" row height reflows keycaps under the finger and breaks KP22; see §2.2 |
| engine wiring | `touchEngine` (`dubeolsik` + `us-qwerty`, KP17) gets `candidate_surface=1`; a single-thread executor runs candidate-data prepare off the key path behind a READY gate; JNI marshals existing/new append-only accessors | a Kotlin ranker/filter is candidate logic (FE2, `ReqMode3`); an unguarded background prepare races refresh/close and lets the first key load data synchronously |
| provisional display | parameterized: `candidate_shown_max` default `2` (the #308 trial provisional default, not a ruling), `candidate_show_exact` default `0`; margin obeyed from engine (default `0`); tap selects; on-screen touch engine is tap/gesture-only with all selection-key bindings unbound (`docs/DESIGN-CANDIDATE-MODEL.md` §2.7; Android physical-keyboard candidate surface and selection keys out of scope per KP27); never auto-apply; with >=2 shown, each chip also shows provisional relative confidence | hardcoded Kotlin count/hide branch would force a code change on a #308 ruling; count and exact-entry visibility are parameters |
| Hanja coexistence | FE21 `OverlayActivity` dialog unchanged; opening suspends the engine FE24 list and hides the strip; `suspend(0)` on every exit path | two candidate sessions for one layer; source-layer mismatch stays a named issue (§2.4, §8.3) |
| FE25 writer | extend `OfferRecordIntegration` with a FIFO executor contract: `offerRound` returns a `RoundHandle` synchronously, all settlement/reset/toggle commands carry service-captured µs event times and target the handle; shared writer timestamped API is a named #467/#428 prerequisite; machine mapping §5.2; opt-in/reset UI flag-only | returning a writer `seq` synchronously would put file I/O on the key path; letting the writer call `nowMs()` on a worker mis-times `dt` and races reset/toggle |
| tap boundary | a candidate tap's `commitText` **is** the word boundary: enqueue `select(handle, tapUs)` then `roundBoundary(handle, null, tapUs)` (`kept`); a later Backspace is an ordinary edit, not `backspace-undone` | deferring settlement until an unrelated later boundary records `kept` late and mislabels Backspace on committed text as undo |
| press record | additive optional numeric `dur_ms`, `pointers` (max over gesture), `pid`, `pressure`, `size` on `ui: press`; additive `ui: candidate` action record with no text; intended labels stay in FE25; `commit`/`preedit` carry what that press actually delivered/displayed (including forwarded keys, #515) | an intended-key field or copying FE25 fields into `ui.trace` creates a second home; no raw text is added |
| candidate data | derived `candidate/**` may be packaged in an APK (debug or release) when a committed artifact carries its `LICENSE.md`/`meta.json` attribution and terms (maintainer ruling 2026-12-21, `docs/DESIGN-CANDIDATE-MODEL.md` §4.1); the artifact is committed (`docs/IMPLEMENTATION-456.md`) and packaged; synthetic fixture for tests and `run-as` sideload into an app-private out-of-tree dir for device work | raw original AI Hub data/corpora may not be redistributed; derived counts and the candidate artifact may, with source attribution; see §7 |

## 2. Candidate surface, placement and window behaviour (#285, #429)

### 2.1 One surface in the IME input view

`HunminInputMethodService.onCreateInputView()` builds one vertical root: the
`LayoutPicker` strip (B1) above `KeypadView` (plus an optional strip slot owned by
`KeypadView`). The candidate surface is a child of `KeypadView`, above its key rows (or
inside the centre gap in split landscape, §2.2). It is not a `PopupWindow`, a second
`Window`, or the platform candidates view: no focus change and no window hide/reposition
on show. `onCreateCandidatesView()` stays null and `onEvaluateFullscreenMode()` stays
false (KP22). `onWindowHidden`/`onFinishInput` park the editor's session (including
the candidate strip/lifecycle state and pending FE25 round) for a possible return
rather than settling/clearing it; a secure session is purged and discarded on
finish/field loss instead, and window hide cancels pending timers/gesture
runnables without settling the parked round. `onDestroy`, eviction and explicit
teardown settle/close it (§2.4, §5.2, §3.3).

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

### 2.2 Stable placement geometry (#285; #429 direction 2026-12-24)

Placement is pure data in `KeypadGeometry`/`KeypadModel`/`CandidateStripModel`,
asserted by tier E1. **Rule: key row heights never depend on candidate visibility;
strip height is fixed per orientation and page while candidate data is READY.** The
maintainer direction of 2026-12-24 (issue #429, verbatim) — "가로모드에서 키가 보이는
영역이 너무 커. 전체 폭의 60%를 사용하는 게 좋을 것 같아." and "그리고 그것 때문에
후보창의 항목이 거의 안보이는데, 가로모드의 후보창은 후보를 세로로 나열하는 게 공간
효율에 좋을 것 같아." — supersedes the earlier landscape strip-vertical proposal:

- **Portrait (unchanged):** portrait rows (46 dp, KP13) are unchanged. On TEXT Hangul
  with candidate data READY the strip reserves `CANDIDATE_STRIP_DP = 44` dp above row 0;
  it stays reserved while the page is TEXT Hangul even when no chip is shown, so a chip
  appearing/disappearing does not resize the IME window or move keys. With candidate
  data absent (`prepare` 0, fail-closed) the strip takes 0 dp. Chips stay side by side
  in one horizontal strip (measured 2 chips each 203.8×44.2 dp on the phone).
- **Landscape width rule (#429):** the visible key area is **60 % of the full display
  width** in every landscape; portrait is unchanged. Split keeps KP23's trigger (short
  side ≥ 600 dp), equal halves, distributed centre keys and per-half space bar; KP24's
  edge inset stays at the display edge and the gap absorbs the width removed from the
  halves. Unsplit (phone) landscape centres the 60 % band and its side gutters absorb
  the rest (20 % per side at default). The layout measures the actual content width
  after root system-bar padding (re-layout once on size change), so the visible span
  holds at 60 % even though `Configuration.screenWidthDp` is the full display width.
- **Landscape vertical candidate list:** both landscape placements stack chips
  **vertically** in the horizontal space freed by the 60 % band, and reserve **zero
  vertical height** (`stripHeightDp` = 0 in landscape); a chip appearing/disappearing
  never changes `rowHeightDp`, which is now just `clamp((floor(screenHeightDp × 0.5) −
  25) / 5, 30, 46)` in landscape (36 dp on the 914×411 dp phone, 46 dp on the 975×610
  dp tablet). Each chip is `CANDIDATE_STRIP_DP = 44` dp high with a 4 dp gap, full width
  of the slot, inside a scroll view bounded to the grid height (so >2 shown scrolls
  rather than growing the IME window).
  - **Split tablet landscape:** the column is the KP23 centre gap column, padded 8 dp
    each side: `slotWidth = splitGapDp − 16`. The gap is derived, not fixed:
    `splitGapDp = contentWidth − 2×edgeInset − 60 %×screenWidth − 2×ROW_GAP_DP`, where
    the extra 5 dp per half compensates the outer key margin so the two visible key
    groups total exactly 60 %. At default 2 % on a 975 dp display with no root inset:
    gap 342 dp, slot 326 dp (measured 326.1 dp chips); a larger KP24 margin shrinks the
    gap (8 % → gap 224 dp, slot 208 dp). Availability needs `slotWidth ≥ 48 dp`
    (provisional). Split rows are wrapped once in a container; key layout per half is
    unchanged.
  - **Unsplit phone landscape:** the right side gutter of the centred 60 % band holds
    the vertical column, 8 dp padding from the gutter edges: `sideGutter =
    max(edgeInset, (contentWidth − (60 %×screenWidth + ROW_GAP_DP)) / 2)` and
    `slotWidth = sideGutter − 16`. On the measured phone the 128 px cutout padding
    makes content width ≈ 865 dp: gutter 156 dp, slot 140 dp (measured 140.2 dp chips),
    while the visible key span is 548.2 dp = 60.0 % of the 914.3 dp display.
- **Unavailable slot:** if the landscape slot is narrower than the 48 dp usable-chip
  minimum, or portrait is not READY, the candidate surface is unavailable and the
  service does not refresh/offer chips no `KeypadView` can draw. No vertical strip is
  ever charged in landscape.
- **Height name and measurement:** the helpers are `stripHeightDp(...)`,
  `gridHeightDp(...)` and `keypadHeightDp = gridHeightDp + stripVertical` (**not** total
  IME/root height: the `LayoutPicker` toolbar above `KeypadView` is outside this bound
  and is measured separately if needed). Tests: portrait 255+44=299 reserved; phone
  landscape 914×411 dp ready or not 205+0=205 ≤205 (rows 36 dp); tablet split 610 dp
  255+0=255 ≤305 with the vertical gap list; unavailable narrow slot hides the surface.
  `tools/keypad-geometry-check.py` accepts the candidate above the grid or
  beside/in the gap without overlap (rejecting overlap/below-grid) and reports vertical
  candidate dimensions; `tools/keypad-split-check.py` checks the chip group's bounding
  centre (not each chip centre separately), gap-column containment, width bound and no
  vertical charge. Rotation (`onConfigurationChanged` → `KeypadView.rebuild()`) and the
  one size-change re-layout recompute the geometry and redraw the cached list without
  calling refresh.

**Direction record (B9 update):** #429's maintainer direction of 2026-12-24 is now the
basis for the landscape 60 % key area and vertical candidate list above; it is recorded
with the measured AVD values in `docs/DESIGN-ANDROID-KEYPAD.md` §17.7 and
`docs/SPEC-ANDROID-KEYPAD.md` §KP23. Still awaiting a maintainer ruling: the numeric-pad
`0` placement survey proposal (`docs/DESIGN-ANDROID-INPUT-HINTS.md` §6.3;
`assets/keypad/numeric.json` and its `0` at the far right are unchanged), moving top-strip
controls into the centre gap (#429's 2026-12-19 direction), and #285's candidate-window
shape. No candidate logic was added to Kotlin; chips keep their engine-index view id,
accessible name, tap selection, no-auto-apply, secure/OFF suppression and the provisional
#308 display defaults.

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

> **Superseded 2026-12-26 (issue #509):** the delete-unit/Backspace
> `keys_unreliable` and FE18 abstention clauses in this section are the
> pre-#509 rule, retained as measurement history. Current mechanism is
> `docs/DESIGN-BACKSPACE-SNAPSHOT.md` (Android delete units §4.5, FE25 order
> §5.2); requirement is `docs/SPEC-FRONTEND.md#§FE18` (2026-12-26 amendment).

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
| delete unit / swipe-left / long-press (`deleteByUnit`, `deleteBySwipeUnit`) | clear chip | Backspace after boundary is an ordinary edit; an unselected pending round settles at next boundary with observed word | engine keys-unreliable resets candidates (pre-#509 rule; superseded 2026-12-26 by `docs/DESIGN-BACKSPACE-SNAPSHOT.md`) |
| voice/external text (`commitExternalText`) | clear chip | `roundBoundary(preeditBefore)` before text | engine `external_text` clears ring |
| layout switch (`setLayout`) | clear chip | settle unselected pending with observed word / `modeSwitched` as applicable | engine clears |
| selection move (`onUpdateSelection` abandoning composition) | clear chip | unselected pending → `roundBoundary(observed)` or `unknown` if word unobservable | `candidate_context_clear` |
| `onFinishInput` / `onWindowHidden` | hide strip while inactive; session parked (secure session discarded on finish) | retain pending FE25 round and context, cancel ingest timer/gesture runnables on hide; explicit finish-at-destroy/eviction settles | retained (restored layer keeps its ring) |
| `onDestroy` / eviction | hide strip | §5.2 secure/shutdown/eviction settlement; parked round settled `unknown` via `roundBoundary(handle, null, us)` + `ingest(us)` before close; `candidate_context_clear` on new-editor layers | `candidate_context_clear` on new-editor layer only |
| Hanja open/dialog close (`openHanjaWindow`, receiver/dialog exit) | hide and suspend / resume | no FE25 round from Hanja | untouched |
| keypad visibility/page/secure change | hide on non-TEXT/non-Hangul/secure/hidden; no refresh in secure | secure entry `setSecureField(true)` | secure/selection clear |
| offer round replacement by a new refresh | clear old chip before render | **explicit** `roundBoundary(oldHandle, observedLayerWord, boundaryUs)` before writing the new round (never rely on writer's automatic `roundBoundary(null)`, which yields `unknown`) | unchanged |

The classifier's `HUNMIN_KEY_CANDIDATE_SELECT` path (defined for desktop hardware frontends in `docs/DESIGN-CANDIDATE-MODEL.md` §2.7; Android on-screen stays tap/gesture-only and hardware candidate selection stays out of scope per KP27) runs the same `commitCandidate`/`select`+`roundBoundary` settlement as a chip tap (§4, §5.3) where a frontend routes it; it is not a second outcome path.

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
valid empty-remainder syllable case distinct from stale `0`; FE24 2026-12-27 delivers the one-space suffix), `candidate_context_clear`,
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
  no layer pointer; must load and validate **all** per-pair tables `pair_ready` uses:
  `lexicon.bin`, `ranking.json`, `meta.json`, `keys-dubeolsik.bin` and
  `error-onscreen-dubeolsik.json`, so the first refresh performs no lazy key-index or
  error-model file I/O; return 1 only when all five are loaded/valid). The service calls it on
  one dedicated single-thread executor before/at layer creation and tracks
  `candidateState = IDLE | PREPARING | READY | ABSENT | CLOSED`. **While not READY,
  `candidate_refresh` is never called on the key path** (no synchronous multi-MB load):
  the key path only processes keys and hides the strip; on READY the main thread marks
  the fresh layer ready and the next key refreshes. If #456 does not add the context-level
  prepare, prepare/refresh/choose must all run on the same per-layer worker with join on
  close; the context-level path is preferred because a background prepare holding a layer
  pointer can race free. On adapter close/eviction/`onDestroy` (not on `onFinishInput`,
  which parks the session), pending tasks are cancelled and the executor joined
  **before** freeing layers or `ctx`; `onDestroy` shuts down the offer executor and
  joins before `hunminCtxFree`. Tests cover a cold first key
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
  `onKey` passes `candidates_open = fe24ListOpen && visibleRows > 0` and the event's base/id (not
  hardcoded `false`/`HUNMIN_KEY_TEXT`) only for the touch layer; hardware remains
  physical/unaffected. The classifier's `HUNMIN_KEY_CANDIDATE_SELECT` maps the **engine index**
  (not the shown rank, which differs when the exact entry is hidden) through `candidate_choose`.
  **Every Android layer** (touch and hardware, not only the `candidateSurface=true` touch layer)
  zeroes `candidate_select_key_0..7` and `candidate_select_shift_0..7` at layer creation in a
  common unbind helper; `applyCandidateTrialOptions` is not the only place and the internal
  `candidate_digit_select` call is removed. Android on-screen remains tap/gesture-only and routes
  no hardware selection keys (KP27), so Space stays the boundary and tap/gesture is the only
  selection path. Tests to update: `CandidateSurfaceTest.kt` assertions on
  `candidate_digit_select` and `candidate_select_key` (replace with all-rank-unbound assertions on
  touch and hardware layers and F-key-not-select), `candidate-frontend-test.c` digit-trial assertion,
  `candidate-model-test.cpp` digit/legacy-select-key cases (new F1/F2/legacy-cursor cases per
  `DESIGN-CANDIDATE-MODEL.md` §2.7), and `tsf-suggestion-test.cpp` digit/select-key cases.

### 3.3 FE23 context ring and focus

The engine updates its two-word context ring on same-document boundary commits and on a
chosen candidate that ends the word. Android keys an editor session by
`EditorKey(packageName, fieldId, inputType, imeOptions)` through `EditorSessionStore`:

- `onStartInput(restarting=true)` (AOSP same-editor restart, no `onFinishInput`) keeps the
  active session's touch/hardware layers, #509 BackSpace snapshots, candidate lifecycle
  and editor fields; it does not recreate or overwrite a layer. Hint/secure changes are
  applied safely (secure entry purges the session).
- `onFinishInput` parks the active session without closing it and without the base
  `finishComposingText`; a temporary app/window switch preserves its composition,
  snapshots and candidate/context state. `onWindowHidden` likewise retains state
  while cancelling the ingest timer and keypad gesture runnables. A secure
  session is purged and discarded instead of parked (FE23).
- A different editor gets fresh isolated state (fresh layer, fresh candidate lifecycle,
  cleared touch-layer context ring, no notes/state from the previous editor). Returning
  to a retained editor restores its session, candidate snapshot and ring and
  republishes preedit/candidate UI to the current connection.
- `candidate_context_clear` is therefore called on a fresh touch layer, on a composition
  abandoned by `onUpdateSelection`, on a secure-editor transition and on external text;
  restored editors keep their ring. The engine also clears on layout, language, reset and
  external text; the frontend does not duplicate those rules.
- Retired/evicted sessions and `onDestroy` close adapters exactly once; parked layers stop
  their deferred mixed work (`parkMixedWork`) and are reattached on restore. Before a
  retired/evicted session's layer is freed, its parked open FE25 round is settled as
  `unknown` through the existing `roundBoundary(handle, null, us)` + `ingest(us)` writer
  API (`settleRetiredEditorState`). The retained map is bounded
  (`EditorSessionStore.DEFAULT_MAX_RETAINED = 4`).

## 4. Display policy, selection and replacement (FE24, FE5, FE18)

> **Superseded 2026-12-26 (issue #509):** the Backspace bullet's candidate-key
> unreliable/refresh-0/hide rule is pre-#509, retained as measurement history.
> Current mechanism is `docs/DESIGN-BACKSPACE-SNAPSHOT.md` (§4.5, §5.2, §6.1);
> shared composition/autoswitch restoration applies on hardware, while Android
> hardware candidate surface/FE25 remains out of scope per FE24/KP27.

- **Parameterized display policy (B6):** `candidate_shown_max` (1..8, provisional
  default `2` — the #308 trial, not a ruling) and `candidate_show_exact` (0/1, provisional default `0`) are per-surface
  parameters exposed through the layer option surface (owner #456; distinct from engine
  `candidate_max`, the list cap default 5). The Kotlin presenter reads them (fail-safe
  defaults only if the engine lacks the option) and is a pure function: given engine list
  entries (with index, guard bit `DIST0_FIRST_ENTRY`, text/kind/cause/features), it skips
  exact-typed entries only when `candidate_show_exact == 0` (by engine guard bit, never by
  text comparison) and shows up to `candidate_shown_max` entries, passing each entry's
  **engine index** to `candidate_choose`. If `candidate_shown_max` exceeds the engine
  list cap `candidate_max`, the effective shown count is bounded by the returned list
  size (the presenter shows `min(shown_max, list.size)`); raising the cap is a separate
  `candidate_max` option change, not a presenter decision. Options live on the engine
  option surface so the default build carries no duplicate policy constants. A #308
  ruling of count or exact visibility changes options/data, not Kotlin candidate logic.
  `candidate_min_margin_milli` stays at
  the engine default 0 (no policy suppression) and is exposed for #308/#464; selection key
  options stay 0. No timeout or key auto-applies. Declining (typing on, boundary,
  backspace, focus loss) keeps typed text. When no entry remains shown the strip hides
  (height still reserved per §2.2) and no offer record is written.
- **Provisional relative confidence (#308 trial, not a ruling):** `ShownCandidate`
  carries `confidencePct: Int?`; `CandidateConfidence` mirrors the shared formula in
  `docs/DESIGN-CANDIDATE-MODEL.md` §11.2 / `candidate_confidence.h` (FE25 `sc =
  round_half_away_from_zero(score*1e6)`, stable softmax over the shown entries' `sc`,
  round half away from zero clamped 0..100) and `CandidatePresenter` computes it over
  exactly the shown list. `KeypadView` renders `word NN%` on the chip and in its
  content description (ellipsizing in the narrow split gap as before); with fewer than
  two shown candidates `confidencePct` is null and no percentage is shown. Presentation
  only: ranking, guards, engine index, tap choice and FE25 mapping are unchanged; the
  FE25 record keeps per-candidate `sc`, and `tools/suggestion-record.py` derives
  count-only `confidence_stats` from recorded `sc`. It is uncalibrated and relative
  among the shown entries, not a calibrated probability.
- **Tap selection and boundary (B4):** tapping the chip calls
  `commitCandidate(shownEntry.engineIndex)`: (1) `candidate_choose(layer, index)`; on 0
  (stale) change nothing, clear the chip and refresh on the next key; (2) on 1 read
  `nativeLayerDelivered(layer)` (precomposed). FE24 2026-12-27 (#514) already makes the
  engine include exactly one trailing ASCII space (including an empty syllable remainder,
  which delivers `" "`); deliver any non-empty text with `commitText` and clear the
  composing flag with the existing `updatePreedit` sequence (same pair `commitWord` uses),
  while defensively not calling `commitText("")` if text is empty. The delivered prefix
  stays when only the space is committed (test `가` delivered + `나` held, candidate `가`).
  Word-unit mode replaces the whole composing word once (FE4); syllable-unit mode replaces
  only the held span (FE5; `DESIGN-CANDIDATE-MODEL.md` §2.4). (3) **The tap's commit is Android's
  word boundary**: with one service-captured `tapUs`, enqueue FE25 `select(handle,
  tapUs)` then `roundBoundary(handle, null, tapUs)` (§5.1/§5.3), so the record settles
  `kept` with `dt = sd = offer→tap` (floor-divided ms from the same `tapUs`). The
  layer/word is no longer composing; a later Backspace edits committed text normally and
  is **not** `backspace-undone`. This surface does not produce `backspace-undone` (only
  a future frontend that intentionally keeps the chosen text composing could); no schema
  wording is changed here. The classifier `HUNMIN_KEY_CANDIDATE_SELECT` path calls this
  same `commitCandidate`/`select`+`roundBoundary` sequence, not a second settlement path.
  (4) clear the chip; `choose` updates the context ring with the chosen word.
- **Backspace (FE18; pre-#509 rule, superseded 2026-12-26 by `docs/DESIGN-BACKSPACE-SNAPSHOT.md`):** a Backspace that edits the word makes the engine key log
  unreliable; `candidate_refresh` returns 0, the chip hides and no candidate is offered
  until a new word. Backspace after selection is an ordinary edit (§5.2).
- **Secure editors:** no candidate display, refresh, record or offer; keys are forwarded
  literally as today (issue #13).

## 5. FE25 Kotlin writer integration

### 5.1 Seam, clock and off-key-path execution

`OfferRecordIntegration` is always compiled; generated wiring returns a writer-backed
implementation only when `HUNMIN_OFFER_RECORD` is on in the Gradle build, otherwise null.
All writer commands go through one **FIFO single-thread executor** owned by the service.
The service thread captures event times (`eventUs = TraceSession.nowUs()`, wall ms at
offer) and enqueues immutable commands; it never performs writer I/O, key creation or
HMAC, and never waits for a writer `seq`.

**Synchronous handle contract:** `offerRound(round, offerUs, offerWallMs): RoundHandle?`
returns **immediately** with a `RoundHandle(oid, offerUs, epoch)` (null when build/opt-in
off); no writer `seq` is returned or needed on the service thread. It enqueues a
`WriteRound(handle, entries)` command containing the shown candidates (`rk`, `on`,
`shown=1`, offered/typed/previous words transiently for hashing). On the executor,
`OfferRecordWriter.write` completes, assigns `seq`s and the executor stores them on the
handle's internal resolution record. Later commands address the **handle**, not a raw
`seq`: `tap(handle, tapUs)` enqueues `Select(handle, tapUs)` then
`RoundBoundary(handle, null, tapUs)`; a new round enqueues
`RoundBoundary(oldHandle, observedWord, boundaryUs)` before `WriteRound(newHandle)`;
`modeSwitched(handle, eventUs)`, `secureField(value, eventUs)`,
`finishInput(eventUs)`, `setEnabled(on, eventUs)`, `ingest(eventUs)`,
`timerTick(eventUs)`, `reset(eventUs)`, `shutdown(eventUs)` are commands on the same
FIFO. Because `WriteRound(handle)` is earlier in FIFO order, a tap queued before the
write completes still resolves the assigned `seq` when its command runs; if the write
failed/returned no seq, later commands for that handle are no-ops with a diagnostic.
A reset increments the writer epoch; commands carrying an older handle/epoch are ignored
(no old-epoch write after reset).

**Timestamped shared-writer API prerequisite (owner #467/#428 FE25 writer; interface
change must be accepted before implementation):** the merged `OfferRecordWriter` derives
`dt` and `not-chosen`/unknown times internally with `nowMs()` (`select`,
`roundBoundary`, `setSecureField`, `shutdown`), which is wrong when the command runs
later on the executor. The shared writer API therefore needs timestamped variants that
take service-captured event time and the offer time in monotonic µs, e.g.
`write(input, offerUs, wallMs)` (returns `WriteResult` with assigned seqs; stores
`offerUs` and wall ms for pending/expiry), `select(seq, sdMs, eventUs)`,
`roundBoundary(finalWord, eventUs)`, `setSecureField(value, eventUs)`,
`shutdown(eventUs)`, plus `setEnabled(value, eventUs)` and `reset(eventUs)`; existing
`settle(seq, outcome, dtMs, sdMs, finalWord)` already takes explicit `dtMs` and is
unchanged. For every derived time the writer computes `dt = floor((eventUs − offerUs)/1000)`
ms and `sd = floor((selectionUs − offerUs)/1000)` ms from the passed µs/offer-time,
never `nowMs()`/`nowUs()` internally; `offerUs` is kept only in memory for pending
records (the on-disk schema still stores `t`/`wt`/`dt`/`sd` in ms). If the owner supplies
different method names, the contract is the same: event µs in, floor-divided ms out,
no internal clock on the worker. `lat` is the service-side refresh µs interval (§3.2).

**Clock and units (B3):** `TraceSession.begin()` is called when the offer build flag is
armed/opt-in is enabled (not only when a trace sink opens) and `TraceSession.end()` when
both trace sinks and the offer writer are off/destroyed; the writer's own `sessionStarted()`
fallback is not relied on. `s` = that 20-char `started`; `t = floor((offerUs − originUs)/1000)`
ms; `wt` = UTC wall ms captured at offer; `sd = floor((selectionUs − offerUs)/1000)` ms;
`dt = floor((eventUs − offerUs)/1000)` ms; `lat` is the refresh µs interval (§3.2). A tap
captures one `tapUs` used for both `select` and `roundBoundary`, so `sd` and `dt` are
both `floor((tapUs − offerUs)/1000)` and `kept` has `dt = sd = offer→tap` even when the
executor is delayed. A unit test with opt-in on and tracing off asserts valid `s`, `t`,
`lat`, `sd`, `dt` (no -1/underflow), and writer-delay tests assert queued timing
independence. Shutdown/finish-input commands drain the FIFO (and shutdown joins the
executor) before ingest/close.

### 5.2 Field mapping (Android on-screen)

| field | value / source |
|---|---|
| `v`, `ki`, `crc`, `seq` | writer-owned (schema version, key id, CRC, ring seq) |
| `s`, `t`, `wt`, `lat` | clock above; `lat` = refresh µs interval (§3.2), not prepare/load/render/writer |
| `mv` | `candidate_model_version(layer)`; must be 1–48 chars from the schema ASCII allowlist or **skip the record** with a diagnostic (never throw/drop silently); empty ⇒ skip |
| `sf`/`fe`/`lay`/`llay`/`mode` | `onscreen`/`android`/`dubeolsik` (keypad definition id, FE20)/`us-qwerty`/`hangul` (never hardware layout id; `latin` has no composition) |
| `ok` | engine kind `completion`→`completion`, `correction`→`typo`; `""`/unknown kind ⇒ skip record with diagnostic. For `ok=typo` with engine cause `none`/empty (schema rejects `typo`+`none`), map the cause to `unknown` and fill the typo fields from `first_error`/`ew` when valid, else `cause=unknown, eu=none, ei=255, ew=0, ep=none, ed=255` |
| `cause` | schema-boundary map: `none` (completion only)→`none`; `substitution`→`onscreen-neighbour`; `transposition`→`transposition-rollover`; `rare_key_recall`→`rare-key-recall`; `omission`→`omission`; `doubling`→`doubling`; engine `insertion` has no FE25 value ⇒ valid fallback `cause=unknown`, `eu=key`, `ei=clamp(first_error)`, `ew=typed key count`, `ed=1`, `ep` derived (§8.3); any other/empty correction cause ⇒ `unknown` fallback; the mapped record is validated against the schema rules before writing (writer validation remains the backstop) and never silently dropped by an exception |
| `eu`/`ei`/`ep`/`ew`/`ed` | completion: `none`/255/`none`/0/0. Typo: `eu=key`, `ew=candidate_typed_key_count(layer)` (required append-only engine accessor, §8.3), `ei=min(first_error, ew-1)` when the engine reports `first_error == ew` (missing final key; FE25 rejects `ei >= ew`), otherwise `first_error`; if still invalid/negative use `cause=unknown`, `eu=none`, `ei=255`, `ew=0`, `ep=none`, `ed=255`; `ep`: `ei==0 ⇒ start`, `ei==ew-1 && ei>0 ⇒ late`, else `middle`; `ed=1` (live radius 1). Missing-final-key clamping is an interim valid mapping; exact `ei==ew` needs an #428 schema ruling (§8.3) |
| `gm` | **Superseded by merged #467 §467.1:** engine per-entry bit 2 (`DIST0_FIRST_ENTRY`) and list bit 1 (`DIST0_FIRST_ACTIVE`) both map to `gm 0x0001`; list bit 4 (`SUPPRESS_VALID_ACTIVE`) maps to `0x0002`; raw engine bits are never copied (schema allows `0x0003` only). Test both mapped bits and the empty suppress-valid case (no row) |
| `fm` and values | engine features copied: `frequency`→`fq=round_half_away_from_zero(frequency×1e6)` (`0x0001`), `context`→`cx=round_half_away_from_zero(context×1e6)` (`0x0004`), `edit_cost`→`ec=round_half_away_from_zero(edit_cost×1000)` (`0x0008`), `sc=round_half_away_from_zero(score×1e6)`. Any non-finite/NaN feature clears its bit and writes canonical zero; `fq/cx/sc` round then saturate at int32 bounds; `ec` rounds, clamps uint32. `recent` is binary while FE25 `mr` requires MRU age 0..499, and Android has no personal provider: bit `0x0002`/`mr` and key-frequency/recency bits are omitted with canonical sentinels (`mr=kr=UINT32_MAX`, `kf=0`, and `kh` absent whenever those bits are clear); `sc` must be finite or the record is skipped; this is a named partial FE25 coverage until §8.3's personal-state seam exists |
| `rk`/`on`/`oid`/`shown` | shown rank 0.., shown count (`on`), per-session round id, `shown=1`; no `not-shown` rows under the provisional surface |
| `oh`/`th`/`ph`/`fh`/`oc` | writer hashes `offeredWord`/`typedWord` transiently (`ph` omitted until the engine exposes preceding word; `fh` only when observed); `oc=pending` at write |

### 5.3 Outcomes and settlement

All commands below are enqueued on the service's FIFO executor with captured event µs
and target the round handle; the executor has already resolved the handle's `seq`s when
the command runs (FIFO behind `WriteRound`).

- **Offer/new round:** each refresh yielding a shown chip calls `offerRound(round,
  offerUs, offerWallMs)` and gets a handle immediately. If an older unselected round is
  still pending, the service **explicitly** enqueues
  `roundBoundary(oldHandle, observedLayerWord, boundaryUs)` first (observed layer display
  after the key that triggered the new round; for boundary paths display before commit),
  then `offerRound(new...)`. `dismissed` if its hash equals old `th`, else `retyped` with
  `fh`; if the word is empty/unobservable pass `null` → `unknown`. Never leave settlement
  to the writer's automatic `roundBoundary(null)` or internal `nowMs()`.
- **Selected:** tap boundary (§4) captures one `tapUs` and enqueues `select(handle,
  tapUs)` then `roundBoundary(handle, null, tapUs)` in one boundary event ⇒ `kept`,
  `dt = sd = floor((tapUs − offerUs)/1000)`; later Backspace is an ordinary edit. A mode
  switch after the tap is a new event, not a round transition. The classifier's
  `HUNMIN_KEY_CANDIDATE_SELECT` uses the same command pair.
- **Mode switch:** enqueue `modeSwitched(handle, eventUs)` for an unselected pending
  round (selected already settled at tap) then `ingest(eventUs)` for earlier settled
  rounds.
- **Secure field:** enqueue `secureField(true, eventUs)` which settles pending
  (unselected) `unknown` at `eventUs` and suppresses writes, key creation, state and
  timer ingest; leaving secure enqueues `secureField(false, eventUs)`.
- **Finish input / window hide / destroy:** `finishInput(eventUs)` enqueues settlement of
  any unselected pending round `unknown` at `eventUs`, then ingest, then drains; no
  selected pending exists because tap settles immediately. `onDestroy` enqueues
  `shutdown(eventUs)` (existing writer fallback settles selected `kept`/unselected
  `unknown` and zeroizes the cached key) and joins the executor. Automatic rollback stays
  engine-owned and off by default (#428).

### 5.4 Opt-in, reset, build gate and partial FE25 state (B8)

- **Settings bus and reset while opt-in is OFF:** `HunminPrefs.OFFER_RECORD_ENABLED`
  exists but the settings UI has no toggle/reset. Add explicit `ImeSettings` fields and
  callbacks: `offerRecordEnabled`, `onOfferRecordEnabledChosen(on)`,
  `resetOfferRecord()`; `installSettingsBus` wires them to the service. When the build
  flag is ON, the service constructs the integration **once** and keeps it alive while
  opt-in is OFF (not null). Toggle/reset are **commands on the same FIFO executor** with
  captured `eventUs`, never direct main-thread state mutation: `setEnabled(on, eventUs)`
  (on off: first settles any pending unselected round `unknown` at `eventUs`, then stops
  writes/timer and zeroizes cached key/pending, keeps files) and `reset(eventUs)` (runs
  after all prior queued commands, deletes `offer-key`/`offer-ring`/both state snapshots,
  clears pending/key and increments the handle epoch so queued/subsequent old-epoch
  commands are ignored; works even while `enabled=false`; new epoch starts on next
  opt-in). These require the timestamped writer variants and a `setEnabled` method
  (`OfferRecordWriter.setEnabled`) distinct from `shutdown()` (which settles pending and
  nulls `ingestSink`). If the service is not connected, the generated flag-only helper
  `resetOfferRecordFiles(filesDir)` performs the same file reset with no live writer (no
  executor exists). Turning opt-in off settles pending unselected per above, stops
  writing/ingesting without deleting until reset; reset always deletes.
- **Build gate / no UI in default builds:** the offer-record settings section, its labels
  and row construction live in an added source set (`src/offerRecordUi/java`, or generated
  code) compiled only when `HUNMIN_OFFER_RECORD` is ON; generated wiring exposes
  `createOfferRecordSettings()` returning null when OFF, and the main settings list adds
  the row only when non-null. Default APKs therefore contain no offer-record UI classes or
  labels. Extend `tools/check-offer-optout.py`/`offer-optout-android` to scan default
  classes/dex for the new UI markers and personal-data files; candidate data assets
  are public/attribution-bearing when present and are not a forbidden asset; test
  reset with opt-in OFF and an opt-in-without-tracing clock test.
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

## 7. Candidate data on Android (FE14, #456; AI Hub ruling 2026-12-21)

The engine loads candidate data lazily through `hm_data_dirs` from
`<dataDir>/candidate/{lexicon.bin, keys-dubeolsik.bin, error-onscreen-dubeolsik.json,
ranking.json, meta.json, LICENSE.md}`. `libhunmin/data/candidate/` is now committed (`docs/IMPLEMENTATION-456.md`); the
AI Hub part of B11 is resolved by the maintainer ruling of 2026-12-21
(`docs/DESIGN-CANDIDATE-MODEL.md` §4.1: with source attribution AI Hub data may be
used for non-profit research/development and derivative works may be distributed,
while raw originals must not). `frontends/android/app/build.gradle.kts` includes
`candidate/**` in the asset sync, and CMake install includes it; if an out-of-tree
build lacks the artifact the asset sync stages no candidate files and the candidate
surface stays disabled.

- **Candidate assets when present (B7, refined 2026-12-21):** remove the rev-1
  `-PhunminCandidateAssetsDir` Gradle property; asset sync comes only from
  `libhunmin/data/`. When a committed `candidate/` directory is present it is packaged
  like the other data (with its `LICENSE.md`/`meta.json` attribution); no raw corpora or
  personal data enter any APK. The synthetic fixture stays out of APK assets because the
  artifact path is the committed data directory; checks treat candidate data as public,
  not as forbidden personal/restricted data.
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
  shipped root by default. Discovery is explicit: in `onCreate` the service passes
  `extraDataDir = File(filesDir, "hunmin-candidate")` only when the app is debuggable
  (`ApplicationInfo.FLAG_DEBUGGABLE`) and that directory exists; **release builds always
  pass null/one root**, so release data discovery is unchanged. Test both branches. For
  E2E, `tools/android-e2e.sh` pushes the synthetic fixture into that sideload root via
  `run-as` after installing the ordinary debug APK. No hardcoded path or Gradle property
  in the repository.
- **Missing/malformed data and installer details:** missing data is normal:
  `prepare` returns ABSENT/0, refresh is never called, strip height is 0, no offer record
  is written, typing is unchanged (`prepare` logs once). With the AI Hub ruling resolved
  (2026-12-21), `HunminDataInstaller` treats `candidate/` as optional: extract only if
  `assets/data/candidate` exists, copy all files (`.bin`, `.json`, `LICENSE.md`,
  `meta.json`), not only `*.json`; include the optional candidate names in `digest()`;
  remove stale extracted candidate files when the asset is absent; keep `complete()` keyed
  to the required existing subdirs. The derived artifact is committed under
  `libhunmin/data/candidate/` with its `LICENSE.md`/`meta.json` attribution
  (`docs/IMPLEMENTATION-456.md`); the installer rule and its unit test are applied,
  and `tools/doctor.py` `check_candidate`/`candidate-fixture-check` validate the
  committed artifact. The named-emulator and physical-phone (Samsung SM-S938N)
  APK size/memory/latency measurements are recorded in `docs/IMPLEMENTATION-456.md`
  § Device measurement; the design-named SM-F971N was not attached.

## 8. Verification, measurement and what remains open

### 8.1 Unit and tier E1 (`tools/android-unit.sh`, `engine-android-e1`)

Extend existing tests rather than adding registrations; measure `tools/ci-time-budget.sh
build` for the added E1/E2 work, not only new registrations (inner loop ≤30 s, slow ≤60 s;
local ≠ CI because tier E1 registers only with `ANDROID_HOME`). Cases:

- **Prepare/close race (B1):** cold first key before prepare completes does not load data,
  shows no strip and stays within a bounded time; prepare ABSENT/0 hides strip; context
  prepare test proves all five per-pair tables (`lexicon.bin`, `ranking.json`,
  `meta.json`, `keys-dubeolsik.bin`, `error-onscreen-dubeolsik.json`) are loaded before
  READY and that the first refresh performs no lazy file I/O; adapter
  close/eviction/`onDestroy` while prepare is in flight frees safely (no
  use-after-free); refresh is never called before READY; release context creation passes
  only the shipped root while debug reaches `filesDir/hunmin-candidate` only when the
  dir exists.
- **Engine wiring (host shim + synthetic fixture):** touch layer `candidate_surface=1`;
  dubeolsik keys produce fixture candidates; default trial shown count is 2; shared
  confidence vectors agree in Kotlin/C/Python and chips carry `confidencePct`/`NN%`
  (null/empty when fewer than two shown); parameterized `candidate_shown_max` (e.g. 2)
  and `candidate_show_exact` (1) change the displayed list without Kotlin changes; hidden
  exact entry maps the chip to the **engine index** (not shown rank); word-mode choose
  replaces once; syllable-mode choose replaces only the held remainder (`가`/`가나`, empty
  remainder) leaving the delivered prefix, with exactly one trailing ASCII space including the
  empty-remainder case delivering `" "`;
  stale choose changes nothing; missing data gives count 0/no strip; backspace makes
  refresh 0; mode/language/layout change clears; suspend clears list and Hanja open/close
  `suspend(0)` on every exit path; context clear on fresh-editor selection-abandon with
  two editor sessions, while a parked/restored editor keeps its context ring and candidate
  state across an app switch; no candidate/refresh/record in a secure editor;
  fixture/doctor test that `evaluation_only` rows exist and are not in live adjacency.
- **Geometry (B2/B9 + #429 2026-12-24):** candidate strip reserved stable height in
  portrait; landscape list vertical in the horizontal space freed by the 60 % key band
  and reserves zero vertical height. `keypadHeightDp` (excluding `LayoutPicker`, named
  explicitly): portrait 255+44=299; phone landscape 914×411 dp (ready or not) rows 36 dp,
  grid 205 dp, strip 0 → 205 ≤205; tablet split 610 dp rows 46 dp, 255+0=255 ≤305, gap
  derived from the 60 % key area (default 2 %: gap 342 dp, slot 326 dp); unsplit phone
  landscape content-width side gutter (measured 156 dp gutter / 140 dp slot) centres the
  60 % key span; unavailable narrow slot hides the surface (no strip height to subtract);
  rotation and one size-change re-layout; no row-height change on chip show/hide;
  no-overlap; vertical candidates guarded by group centre/gap containment; accessibility
  name/id and traversal; long-word ellipsis; Hanja hides strip; numeric pad rows unchanged
  except the 60 % landscape width.
- **Kotlin writer seam (B3/B4/B5/B6/B8 + async contract):** `offerRound` returns a
  handle before any I/O; a tap queued immediately behind/ before the offer write
  completes resolves the assigned `seq` in FIFO order and settles `kept` with
  `dt=sd=offer→tap`; forced executor delay does not change `dt`/`sd`/not-chosen times
  (writer timestamp API test); `dismissed`/`retyped` use explicit observed final word and
  event time; mode-switched/unknown/secure/finish-input/shutdown transitions; reset and
  setEnabled run on the same FIFO (reset racing a queued write deletes only after the
  write, stale-epoch commands ignored; setEnabled(false) settles pending unselected
  `unknown`); `sd`/`dt`/`t` ms floor-divided and `lat` µs interval; opt-in-without-tracing
  has valid `s/t/lat/sd/dt`; fixture mapping tests for completion, 1-key typo, insertion
  fallback, omission at end (`first_error == ew` clamp), `typo`+`cause=none` fallback,
  known causes, unknown/empty kind/cause, NaN/inf features, `sc` saturation, omitted bits
  emit `kf=0`/no `kh`, invalid/too-long `mv` skips record, guard bits and suppress-valid
  empty list; writer runs off the key path (key handler returns without file I/O); secure
  suppression; opt-in off creates no files/key/timer; opt-in off reset still deletes
  key+ring+state; ring bytes contain no synthetic words; `suggestion-optout-android`
  scans actual default APK classes/dex for markers/UI labels and personal data;
  candidate data assets are allowed when the committed artifact is present (with its
  attribution) and are not a forbidden marker.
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
real phone when available. The design-named **Samsung SM-F971N, API 37, serial
R5KL808WBPN** was not attached for the 2026-12-24 run; the attached phone was
**Samsung SM-S938N** (serial `R3CY10VJD7E`), recorded in
`docs/IMPLEMENTATION-456.md` § Device measurement. Use direct
`bash tools/android-unit.sh` and `bash tools/android-e2e.sh` on this
host where ctest shell registrations die at spawn; keep `builds-android` green. No
supplied prompt text: natural usage only; reports print counts, keys and latency
quantiles, never typed text.

- **Emulator E2E:** ordinary debug APK (the committed candidate artifact is packaged); `adb shell run-as` pushes the
  synthetic fixture into `filesDir/hunmin-candidate/candidate`; type the fixture word,
  assert the chip in the platform hierarchy and `org.hunmin.ime:id/candidate:<engineIndex>`,
  tap it and assert the candidate text in the testeditor (hierarchy, not logs); rotate
  portrait→landscape→portrait and assert strip geometry/keypad height; open Hanja and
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
- **Recorded emulator run (2026-12-24):** `tools/android-candidate-measure.py` runs
  `CandidateDeviceMeasurementTest#prepareData` and `#measureCandidateModel` in
  separate fresh app processes on the named `hunmin-e2e` AVD (API 35, x86_64); the
  artifact/APK, prepare, cold/warm refresh, RSS/VmHWM and sampled-peak numbers are
  recorded in `docs/IMPLEMENTATION-456.md` § Device measurement. The test class is
  annotated `@DeviceMeasurementOnly` and excluded from the routine Espresso tier by
  `tools/android-espresso.sh`. The physical-phone run (Samsung SM-S938N, serial
  `R3CY10VJD7E`) is also recorded there; this synthetic refresh benchmark did not
  measure the FE25 writer or natural-use offer outcomes.
- **Live report [person]:** the maintainer's natural-use report stays a person item; this
  design fixes what is read and that it contains no text.

### 8.3 Blockers, required rulings and open questions

**Engine/FE25 interface blockers (owners #456/#467/#428; must be resolved before
implementation or the stated approach is not implementable):**

1. **Engine append-only additions for #456 owner + ABI approval:** (a) typed-key count
   accessor `hunmin_buffered_preedit_candidate_typed_key_count(const
   hunmin_buffered_preedit*)` returning the current list's typed key count (`c->nwkeys`)
   for FE25 `ew`; without it valid typo records cannot be produced. (b) context-level
   prepare `hunmin_ctx_candidate_prepare(ctx, surface, layout)` (or engine locking) for
   B1's race/key-path-load fix, loading all five per-pair tables (`lexicon.bin`,
   `ranking.json`, `meta.json`, `keys-dubeolsik.bin`, `error-onscreen-dubeolsik.json`)
   before returning ready so the first refresh does no file I/O. (c) display-policy options
   `candidate_shown_max` (1..8, trial default 2, not a ruling) and `candidate_show_exact`
   (0/1, default 0) in the layer option surface (or equivalent per-surface data
   parameters), distinct from `candidate_max`.
2. **FE25 shared-writer timestamped-event API prerequisite (owner #467/#428):** the merged
   `OfferRecordWriter` must accept service-captured event times and monotonic µs offer
   time instead of computing `dt`/`not-chosen`/`unknown` with its internal `nowMs()`:
   timestamped `write(input, offerUs, wallMs)`, `select(seq, sdMs, eventUs)`,
   `roundBoundary(finalWord, eventUs)`, `setSecureField(value, eventUs)`,
   `shutdown(eventUs)`, plus `setEnabled(value, eventUs)` and `reset(eventUs)` (equivalent
   names/contract acceptable if the owner specifies them); derived times are
   `floor((eventUs − offerUs)/1000)` ms, with pending `offerUs` kept in memory. Without
   this API the FIFO executor cannot preserve tap/not-chosen timing and the implementer
   would be forced back to writer I/O on the key path.
3. **FE25 schema gaps (#428 is closed; changing schema/fixture needs a maintainer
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
4. **#308 show/select policy:** count, margin threshold, selecting key, exact-entry
   visibility. Exposed as options with provisional defaults (one candidate, exact hidden,
   margin 0, tap only, never auto-apply).
5. **#285/#429 — split status:** #429's 2026-12-24 maintainer direction settles the
   landscape 60 % key area and vertical candidate list (implemented and measured on the
   emulator in `DESIGN-ANDROID-KEYPAD.md` §17.7). #285's candidate-window shape remains
   open; #429's numeric-pad `0` proposal and centre-gap top-strip controls remain
   unruled/pending.
6. **Boundary shapes `1`↔`ㅂ` and `space`↔`ㅠ`:** `evaluation_only` rows with
   `live:false`; runtime adjacency does not load them; live recovery would change the
   FE2/FE4/FE5/FE18 boundary rule and needs a requirement ruling. Offline evaluation keeps
   measuring them; #463 claims only grid-neighbour corrections among layout keys.
7. **Personal-state seam on Android:** the JNI personal-state ingest/provider seam
   and service layer attach/live-key wiring landed in the 2026-12-22 #468 frontend
   branch; pre-wiring text recorded the null `ingestSink` partial behavior, and device
   secure/opt-out measurement rounds remain `[device]`.
8. **Hanja source layer on-screen:** `openHanjaWindow()` addresses the hardware `engine`
   while touch composition is in `touchEngine`; #463 guarantees suspend/hide and
   `suspend(0)` on every exit path but does not reconcile the source layer. Existing gap,
   splittable to its own issue.
9. **Data licence/provenance ruling:** the AI Hub part of B11 is resolved by the
   maintainer ruling of 2026-12-21 (`docs/DESIGN-CANDIDATE-MODEL.md` §4.1): with source
   attribution, AI Hub data may be used for non-profit research/development and
   derivative candidate data may be distributed; raw originals must not. The artifact
   is committed under `libhunmin/data/candidate/` (`docs/IMPLEMENTATION-456.md`) with
   source attribution/terms in its `LICENSE.md`/`meta.json`; sideload and
   synthetic-fixture paths remain development/test routes.
10. **Device latency/memory and live report:** the `hunmin-e2e` emulator and
    Samsung SM-S938N phone latency/memory measurements are recorded in
    `docs/IMPLEMENTATION-456.md` § Device measurement (2026-12-24); the
    design-named SM-F971N was not attached, and the live `[person]` report
    remains pending (§8.2).

## 9. Design review response (revision 2, 2026-12-20)

*Historical record; §2.2 and the 2026-12-24 bullet in §11 supersede its landscape strip geometry.*

| item | change in this revision |
|---|---|
| **B1 prepare/refresh race** | §3.2 adds a `candidateState` READY gate: refresh is never called before prepare returns READY, a context-level `hunmin_ctx_candidate_prepare(ctx, surface, layout)` (owner #456) replaces layer-pointer background prepare; fallback serialization/join on close is specified, executor is joined before layers/ctx free, and cold-key/close tests are listed (§8.1). |
| **B2 KP22 geometry** | §2.2 removes "rowHeight includes strip while shown": row heights never depend on visibility; landscape strip gets only the leftover within half display (`clamp(half − gridHeight, 0, 44)`); phone landscape 175+30=205 = bound, tablet 255+44=299 <305; below 30 dp leftover the surface hides rather than exceeding KP22; total-IME-height helper/tests and strip assertions added (§8.1). |
| **B3 clock/units** | §5.1 fixes `sd`/`dt`/`t` as floor-divided **ms**, `lat` as the µs refresh interval, `TraceSession.begin()` is called when the offer writer is armed (not only when tracing opens), `end()` when both off, and an opt-in-without-tracing test is added (§8.1). |
| **B4 tap boundary / undo** | §4 and §5.3 make the tap `commitText` the word boundary: `select(seq, sdMs)` then immediate `roundBoundary(null)` ⇒ `kept` with `dt=sd=offer→tap`; later Backspace is ordinary edit, `backspace-undone` is not produced on this surface; explicit final-word argument before a new round is specified, and finish-input (`finishInput()` unselected→unknown + ingest) is separated from `setSecureField` and `shutdown`. |
| **B5 mapping/validation** | §5.2 adds the required `candidate_typed_key_count` accessor (blocker §8.3), precise `ep` derivation, `ei=min(first_error, ew-1)` rule for omitted-final-key, `insertion`→valid `unknown` fallback, empty/unknown kind/cause, NaN/inf feature clearing with canonical zero and int32/uint32 saturation, `mv` 1–48 ASCII validation that skips invalid records, and fixture tests for every case (§8.1). |
| **B6 show policy parameterization** | §4 adds `candidate_shown_max` (1..8; trial default 2, not a ruling) and `candidate_show_exact` (0/1 default 0) as per-surface parameters (owner #456 blocker §8.3), distinct from `candidate_max`; presenter is a pure function reading them and skips exact entries by engine guard bit; exact-entry test + option-change test added. |
| **B7 debug asset packaging** | §7 removes the `-PhunminCandidateAssetsDir` Gradle property; before the 2026-12-21 ruling no candidate data entered any APK, and after it derived candidate data with attribution may be packaged when committed under `libhunmin/data/candidate/` (checks treat candidate data as public, not forbidden); device/emulator testing uses `adb shell run-as` sideload into an app-private root passed as an optional second `hunmin_ctx_new` dir; tests combine fixture + data in one temp dir. |
| **B8 reset/build gate** | §5.4 keeps the integration alive with `setEnabled(false)` while opt-in is OFF, defines service-backed `ImeSettings` toggle/reset callbacks plus offline generated `resetOfferRecordFiles`, moves UI/section into a flag-only source set/generated hook (default builds compile no UI classes/labels), extends marker/APK scan checks, and adds opt-in-off reset tests. |
| **B9 #429 premise** | §2.2 drops "no change to #429 findings/ruled" and states #429 is open/analysis-only with no comments/findings and numeric `0` still far right; placement is a provisional proposal awaiting #285/#429, no numeric/split geometry changed, and behaviour-changing placement needs a checkpoint/ruling (or recorded provisional proceed + measurement gate). |
| **Non-blocking** | §2.4 enumerates all service bypass paths (space special case, symbol, mode, delete/swipe/long-press, voice, layout, selection, finish/window, Hanja, visibility/page/secure, round replacement) with chip/FE25/context hooks and pre-word capture; §2.1 adds long-word ellipsis/accessibility/inset; §3.1/3.2 fixes `candidate_text` precompose, distinct FE24 flag names, engine-index mapping, single-dir vs optional-second-dir context; §5.1 moves writer I/O off the key path and measures it; §5.4 records null `ingestSink` partial FE25; §6 defines max-over-gesture `pointers`, pressure/size semantics, adds `ui: candidate` and `candidate_arm` meta, names `touch-geometry.py --offer-ring` as the #397 join consumer; §7 adds installer digest/cleanup details; §8.1/8.2 add cold-race, schema-mapping, APK-asset, geometry, accessibility, writer-latency, `VmHWM`, direct-script and E2E sideload checks and `rounds_shown`/drop counts; §3.2 clarifies `evaluation_only` rows are not loaded live. |

## 10. Design review response (revision 3, 2026-12-20)

*Historical record; §2.2 and the 2026-12-24 bullet in §11 supersede its landscape strip geometry.*

| item | change in this revision |
|---|---|
| **Async FE25 writer contract (blocking)** | §5.1 replaces `offerRound: OfferHandle?`/raw-`seq` returns with a synchronous `RoundHandle(oid, offerUs, epoch)` returned before any I/O; all commands (`tap`, `select`, `roundBoundary`, `modeSwitched`, `secureField`, `finishInput`, `setEnabled`, `reset`, `shutdown`, `ingest`) are immutable FIFO commands on one executor addressing the handle; the handle's writer `seq`s are resolved by the executor after `WriteRound` and a queued tap before completion works in order. §5.1/§5.3 pass service-captured `eventUs`/`tapUs`/`offerUs` and require the timestamped shared-writer API (`write(input, offerUs, wallMs)`, `select(seq, sdMs, eventUs)`, `roundBoundary(finalWord, eventUs)`, `setSecureField(value, eventUs)`, `shutdown(eventUs)`, plus `setEnabled`/`reset(eventUs)`) as a named #467/#428 interface prerequisite (§8.3 item 2), with `dt`/`sd` floor-divided from µs and no `nowMs()` on the worker. §5.4 puts reset/toggle/setEnabled on the same FIFO with a writer epoch; stale-epoch commands are ignored. §8.1 adds queued-tap-before-write, forced-delay timestamp, and reset-racing-write tests. |
| **B1 non-blocking tables** | §3.2 and §8.3.1(b) require context prepare to load all five per-pair tables (`lexicon.bin`, `ranking.json`, `meta.json`, `keys-dubeolsik.bin`, `error-onscreen-dubeolsik.json`) so the first refresh does no lazy file I/O; §8.1 tests it. |
| **B2 non-blocking geometry** | §2.2 renames the helper to `keypadHeightDp` explicitly excluding the `LayoutPicker` toolbar; split tablet landscape charges no vertical space (`stripVertical=0`, strip in the centre gap with a minimum usable gap width); an unavailable unsplit strip sets `stripVertical=0` rather than subtracting a sub-minimum value; the READY 36→30 dp phone-landscape trade-off is recorded and measured (§8.1/§8.2). |
| **B4 classifier path** | §2.4 and §4 state `HUNMIN_KEY_CANDIDATE_SELECT` runs the same `commitCandidate`/`select`+`roundBoundary` tap settlement; Android's lack of `backspace-undone` is a documented coverage choice. |
| **B5 non-blocking mapping** | §5.2 adds the deterministic `ok=typo` with engine `cause=none`/empty fallback (never `typo`+`none`), states omitted feature bits also emit canonical `kf=0` and absent `kh` alongside `mr=kr=UINT32_MAX`, and validates the mapped record against schema rules before writing. |
| **B6 non-blocking interaction** | §4 states effective shown count is `min(candidate_shown_max, returned list size)`; `candidate_shown_max > candidate_max` does not widen the engine list and raising `candidate_max` is a separate option; options stay on the engine option surface; the trial default is 2 with relative-confidence display, not a ruling. |
| **B7 debug discovery** | §7 specifies `onCreate` passes `extraDataDir = filesDir/hunmin-candidate` only when the app is debuggable and the directory exists; release always passes null/one shipped root; both branches tested. |
| **B8 non-blocking reset/toggle** | §5.4 specifies `setEnabled(false, eventUs)` settles any pending unselected round `unknown` at the event time before clearing state (never abandons a pending record), and reset/setEnabled/toggle are FIFO-ordered with reset incrementing the epoch; partial FE25 (`ingestSink` null) remains explicit. |
| **No disagreements** | All revision-2 findings and non-blocking notes are accepted; remaining items are the owning-task interface prerequisites in §8.3 and the maintainer gates (#308, #285/#429). The AI Hub part of B11 was resolved by the 2026-12-21 ruling, §7, and the derived candidate artifact is committed with source attribution/terms in its `LICENSE.md`/`meta.json` (`docs/IMPLEMENTATION-456.md`). |

## 11. Implementation note (2026-12-21, issue #463)

- **2026-12-24 #429 direction implemented.** Landscape (split and phone-unsplit) now
  spends 60 % of the full display width on the visible key area; split gap is derived
  (default 2 % on 975 dp: 342 dp layout gap, 326 dp candidate slot) and unsplit phone
  landscape centres the 60 % band (measured 548.2 dp = 60.0 % of the display) with the
  vertical candidate list in the right side gutter (measured slot 140.2 dp). Landscape
  candidate lists are vertical (`CandidateStripPlacement.verticalList`), 44 dp chips
  with 4 dp gaps, inside a grid-height scroll overlay with no vertical charge; portrait
  keeps the horizontal 44 dp strip. `KeypadView` re-lays out once on size change because
  root system-bar padding narrows the content width below the display width (the first
  measurement read 54.1 % on phone landscape before that correction). Measured AVD
  figures, numeric-pad rows, tool checks and the remaining pending items (numeric `0`,
  top-strip controls, #285 shape) are recorded in `DESIGN-ANDROID-KEYPAD.md` §17.7 and
  `DESIGN-ANDROID-INPUT-HINTS.md` §6.3.

This section records what the implementation shipped and where it departed from
the design text because a named prerequisite merged first; it changes no
requirement or ruling.

- **Merged #467 interfaces used.** The merged tree supplies `candidate_typed_key_count`,
  the display options `candidate_shown_max`/`candidate_show_exact`, the
  timestamped Kotlin writer/epoch/FIFO queue and `RoundHandle`. The §5.2 guard
  mapping and two interim rules were superseded by the merged schema (#467
  §467.1): engine per-entry guard bit 2 (`DIST0_FIRST_ENTRY`) maps to
  `gm 0x0001` together with list bit 1, engine `insertion` maps to the schema
  `insertion` cause, and omission/doubling at the end map the exact `ei == ew`
  position instead of clamping to `ew - 1`; invalid fields still fall back to
  the canonical `cause=unknown, eu=none` record.
- **Context prepare added append-only.** `hunmin_ctx_candidate_prepare(ctx,
  surface, layout)` was not in #467; it is added to `libhunmin/include/hunmin.h`,
  `libhunmin/src/candidate.c` and the ABI symbol list, loads all five per-pair
  tables, and is asserted in `engine-candidate-model` (five files removed after
  prepare and a refresh still succeeds).
- **Android wiring.** `KeypadModel`/`KeypadView` own the in-window strip and the
  stable geometry, with `CandidateStripModel` providing the pure placement,
  accessibility view-id and ellipsis values the view renders;
  `CandidateLifecycle`/`CandidatePrepareExecutor` hold the service READY gate,
  secure/Hanja suppression, boundary normalisation and joined close;
  `CandidateSurface.kt` holds the pure presenter and neutral FE25 round types;
  `HunminInputMethodService` delegates candidate lifecycle hooks and FE25
  offer/settlement calls to them; `hunmin-jni.c`/`HunminAdapter` carry the
  append-only pass-throughs. `SuggestionMapping.kt`, `SuggestionRecordSession.kt`,
  `SuggestionCommandQueue.kt` and the flag-gated `SuggestionRecordSettingsUi.kt`
  stay compiled out of default builds (checked by `suggestion-optout-android`).
- **Merged #468 ingest session.** `SuggestionRecordSession` keeps the #468
  key-vault/native-sink/layer-detach lifecycle while implementing #463's
  `offerRound` handle mapping and FIFO commands; `SuggestionRecordIntegration`
  carries both the #468 shared wiring/ingest surfaces and the #463
  offer/tap/boundary contract; `tools/check-suggestion-optout.py` combines the
  #468 flagged/personal-data scans with the #463 markers. Both append-only ABI
  lists (`symbols.txt` and `symbols-suggestion.txt`) include
  `hunmin_ctx_candidate_prepare`.
- **Validation fixes (re-validation of `56c1ef0`).** WORD/ALL delete now clears
  the stale chip and settles the pre-reset word (empty -> null/`unknown`); every
  `ACTION_HANJA_STEP` exit path resumes the FE24 suspension; the prepare executor
  close joins the worker before layers/`ctx` are freed (bounded uninterruptible
  wait, cancellation token before the native call); strip geometry availability
  gates service refresh/offer; `SuggestionMapping` skips the whole round on any
  invalid entry; `tools/touch-geometry.py --offer-ring` selfcheck builds real
  schema-2/schema-1 rings and uses file geometry for legacy 512-slot slot count;
  `tools/keypad-geometry-check.py` rejects a chip below/overlapping the grid and
  `tools/keypad-split-check.py` checks symmetric gap placement/width (and the
  2026-12-24 #429 update checks the chip-group centre, since the split now draws
  full-width vertically stacked chips). E2E #463
  allocates its own temp file (runnable under `HUNMIN_E2E_SKIP_TO_GESTURE=1`),
  cleans the sideloaded `files/hunmin-candidate` tree, retries the cold-prepare
  race and checks secure-editor suppression. On this emulator the test editor
  activity relaunches on rotation (the IME session restarts and drops the old
  composition on a same-editor restart; the check types the fixture word again for the
  landscape round and asserts the landscape strip/keypad geometry; the chip is not assumed
  to survive a fresh editor/rotation relaunch.
- **Production wiring (2026-12-22, branch `task/468-fe25-ingest-wiring`).**
  `HunminInputMethodService` now attaches the production touch candidate layer
  to the single `SuggestionRecordSession` handle, detaches it on the main
  thread before replacing/closing/resetting the layer or retiring the handle,
  prepares active layouts and queues non-secure enabled Hangul text keys from
  `HunminAdapter.onKey`, fires the ingest triggers at boundary/focus/window
  close/mode switch/selection/secure/finish/destroy/15 s timer, and passes the
  base model version via `SuggestionModel.baseModelVersion`. OFF/secure keeps
  the layer detached, creates no directory/key/ring/state/timer and suppresses
  live-key calls. The 2026-12-24 emulator and physical-phone (SM-S938N)
  latency/memory measurements are recorded in `docs/IMPLEMENTATION-456.md`
  § Device measurement; device secure/opt-out rounds remain `[device]`
  (SM-F971N not attached); #308/#464 formulas/rollback thresholds remain
  default OFF/identity.
- **Still pending/gated.** The derived candidate artifact is committed and packaged
  (AI Hub part of B11 resolved 2026-12-21; `docs/IMPLEMENTATION-456.md`); the
  named-emulator and SM-S938N phone latency/memory/APK measurements are
  recorded in `docs/IMPLEMENTATION-456.md` § Device measurement (the design-named
  SM-F971N was not attached); debug/emulator
  work can still use the synthetic fixture sideload via the optional second context
  root;
  #308 show/select defaults are provisional options; #285's candidate-window shape and
  #429's numeric `0` placement / top-strip control proposal remain pending; the FE25
  ingest-sink follow-up is #468; E2 Hanja hide/resume
  remains pending because on-screen composition lives in `touchEngine` while
  `openHanjaWindow()` reads the hardware `engine` layer (§8.3 item 8); the #429
  landscape 60 % key area and vertical candidate list were measured on the emulator
  2026-12-24 (`DESIGN-ANDROID-KEYPAD.md` §17.7), including the 2560x1600 tablet override
  split (no longer only tier-E1 model-tested); the emulator and SM-S938N phone
  latency/memory measurements are recorded 2026-12-24
  (`docs/IMPLEMENTATION-456.md`), while natural-session readings and the
  design-named SM-F971N remain `[person]`/untested as §8.2 states.
