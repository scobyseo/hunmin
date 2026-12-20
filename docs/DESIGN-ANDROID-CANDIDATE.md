# DESIGN-ANDROID-CANDIDATE — the Android on-screen candidate surface (FE24/FE25, KP27)

Status: **design proposal for issue #463, revision 1. No code, no requirement text and no
ruling is changed here.** Requirement text lives in `docs/SPEC-FRONTEND.md` (`FE24`,
`FE25`) and `docs/SPEC-ANDROID-KEYPAD.md` (`KP27`); the engine model is
`docs/DESIGN-CANDIDATE-MODEL.md` (#456), the offer record schema and Kotlin writer are
`docs/DESIGN-OFFER-RECORD.md` / `OfferRecordWriter.kt` (#428), and press geometry is
`docs/TOUCH-GEOMETRY.md` (#367). This document is the Android wiring only: the on-screen
`dubeolsik` keypad (`KP17`), its candidate surface, the Kotlin FE25 seam, the press-record
extension and the device measurement plan. Hardware Android (#461) and fcitx5/IBus (#462)
are out of scope. "Provisional" means a default for this implementation, not a ruling.

## 1. Decisions at a glance
| area | proposal | main alternative and why not |
|---|---|---|
| candidate surface | one slot **inside `KeypadView`**, in the existing IME window; no new Window/Activity and no `onCreateCandidatesView()` | platform candidates view is a second surface to size/dismiss; `OverlayActivity` is the modal FE21 Hanja dialog and stays for Hanja only |
| placement | portrait/unsplit: strip above row 0; split tablet landscape: inside KP23 centre gap; pure `KeypadGeometry` data | a global overlay covers keys/editor; #429 can change geometry without touching candidate logic |
| engine wiring | `touchEngine` (`dubeolsik` + `us-qwerty`, KP17) gets `candidate_surface=1`; `candidate_prepare()` off the key path; JNI only marshals existing `candidate.c` accessors | a Kotlin ranker/filter is candidate logic (FE2, `ReqMode3`); the engine owns ranking, guards, causes and the key log |
| provisional display | at most **one** candidate, skipping the engine's exact-typed entry (`DIST0_FIRST_ENTRY`); margin obeyed from the engine (default `0`, no policy suppression); tap selects; `candidate_select_key=0`; never auto-apply; declining keeps typed text | thresholds, count and key binding are #308's ruling; they are engine options, not Kotlin constants |
| Hanja coexistence | FE21 `OverlayActivity` dialog unchanged; opening it suspends the engine FE24 list and hides the strip; closing resumes on the next key | two candidate sessions for one layer; the engine already has `candidate_suspend` |
| FE25 writer | extend `OfferRecordIntegration` with offer/select/settle hooks over the generated `OfferRecordWriter` wiring; Kotlin maps engine fields mechanically; missing opt-in/reset UI added | calling the writer from the view/service duplicates the seam and breaks the default-build marker gate |
| press record | additive optional numeric fields on `ui: press`: `dur_ms`, `pointers`, `pid`, `pressure`, `size`; intended labels stay in FE25, joined by session and time | an intended-key field or copying FE25 fields into `ui.trace` creates a second home; no raw text is added |
| candidate data | keep `candidate/**` out of release assets/install until the #456 licence/AI-Hub ruling; synthetic fixture for tests, debug out-of-tree property for device measurement; absent data fails closed | committing/packaging the restricted artifact before the ruling violates B11 and FE14 |

## 2. Candidate surface, placement and window behaviour (#285, #429)
### 2.1 One surface in the IME input view
`HunminInputMethodService.onCreateInputView()` builds one vertical root: the
`LayoutPicker` strip (B1) above `KeypadView`. The candidate surface is a child view owned
by `KeypadView`, above its key rows (or over the centre gap in split landscape, §2.2). It
is not a `PopupWindow`, a second `Window`, or the platform candidates view: no focus
change and no window hide/reposition on show; the IME window resizes with its input view
as it already does. `onCreateCandidatesView()` stays null and `onEvaluateFullscreenMode()`
stays false (KP22); `onWindowHidden`/`onFinishInput` hide the strip and settle pending
offers (§5). The strip is drawn only while the keypad is `VISIBLE` (KP12), page `TEXT`,
language Hangul (`dubeolsik`, KP17), editor not secure, and a non-empty shown list
exists. Symbol, numeric and English pages hide it without touching composition; returning
to the text page redraws from the cached engine list. A chip is one accessible node
(KP20): announced name is the candidate word; device-tier identity is the view-id
resource name `org.hunmin.ime:id/candidate:<rank>`; it is not a keycap and carries no
shift state.
### 2.2 Placement geometry (#429)
Placement is pure data in `KeypadGeometry`/`KeypadModel`, asserted by tier E1:

- **Portrait/unsplit landscape:** full-width strip aligned to KP24 usable width
  (`edgeInsetDp` left/right), height `CANDIDATE_STRIP_DP = 44` provisional, above row 0.
  KP22's `rowHeightDp` includes the strip height while shown, so grid + strip stay within
  half the display; the 30 dp row floor still wins on a short display.
- **Split tablet landscape (KP23):** slot in the centre gap column (`splitGapDp`, 15 %
  clamped 48–180 dp), padded 8 dp, top-aligned or vertically centred, width ≤ gap − 2×8 dp.
  One candidate fits as one chip; if #308 later shows several, the gap holds a bounded
  vertical list (or #429 chooses another shape). Split rows are wrapped in a container
  owning the gap column once instead of a per-row spacer; key layout per half is unchanged.
- **No change to #429's numeric/space findings:** the slot is hidden on numeric and symbol
  pages; KP13 number row and `ㅠ`/space geometry stay as ruled/drawn.
  `tools/keypad-geometry-check.py`/`keypad-split-check.py` remain the checks and gain
  strip-bounds assertions. Rotation calls `KeypadView.rebuild()`, which rebuilds
  placement/accessibility from the cached engine list (no refresh, no word loss).
### 2.3 Relation to the Hanja dialog
FE21 Hanja keeps `OverlayActivity.ACTION_SHOW_HANJA` (`showHanjaDialog`) — it needs
glosses, short/long steps, reverse selection and modal choice. Opening any Hanja session
calls `hunmin_buffered_preedit_candidate_suspend(touchLayer, 1)` through the adapter/JNI;
the strip hides and stale FE24 indices become invalid (count 0, generation advances). On
selection/cancel/dismiss it calls `suspend(0)`; FE24 refresh resumes on the next key. Only
one candidate session owns the layer at a time. Existing gap recorded: `openHanjaWindow()`
reads the hardware `engine` layer while on-screen composition lives in `touchEngine`;
#463 only suspends/hides the FE24 owner and does not reconcile the Hanja source layer (§8).

## 3. Engine and layer wiring (FE2, FE24, KP13/KP17)
### 3.1 Surface and JNI pass-through
`touchEngine` is built per editor from the fixed soft pair (`dubeolsik`, `us-qwerty`,
KP17); at creation the adapter sets `candidate_surface=1` (other options stay at engine
defaults unless §4 names them). The hardware pair keeps its physical surface and is
untouched. `hunmin-jni.c` gains only mechanical pass-throughs exposed through
`HunminNativeBridge` and `HunminAdapter.NativeOps` (so tier E1 can fake them):
`candidate_prepare`, `candidate_refresh`, `candidate_count`, `candidate_text`
(precomposed), `candidate_kind`, `candidate_cause`, `candidate_first_error`,
`candidate_guard`, `candidate_list_guard`, `candidate_feature(name)`, `candidate_score`,
`candidate_margin`, `candidate_model_version`, `candidate_choose(layer, i)` (returns
`Int`; replacement stays in the layer's delivered string, read through existing
`nativeLayerDelivered`, keeping the valid empty-remainder syllable case distinct from
stale `0`), `candidate_context_clear`, `candidate_suspend`. Kotlin carries engine
strings/values for rendering and the FE25 mapping in §5; it does not rank, score,
threshold, classify a cause or compute neighbours.
### 3.2 Prepare, refresh, invalidation and data
- **Prepare off the key path:** after the touch layer is created the service submits
  `candidate_prepare()` to a background executor (once per layer; data caches per
  `hunmin_ctx`), so the first key never pays the multi-MB load. Cold first-key ≤10 ms is
  claimed only with prepare off the key path (`DESIGN-CANDIDATE-MODEL.md` §7.1).
- **Refresh:** for every touch key reaching `touchEngine` (including boundary, delete and
  mode keys) the service times `candidate_refresh()` from just before the call until the
  list/accessors are read (monotonic µs, `lat`) and renders at most the shown limit; skip
  in a secure editor and when no touch layer exists. It clears the chip immediately on
  any invalidating action (key down, boundary, reset, language/layout change, suspend,
  choose), so a stale index can never be tapped; `candidate_choose` returning 0
  re-renders and commits nothing.
- **Error model / surface/layout:** the engine selects data by surface (`onscreen`) and
  layout id (`dubeolsik`): `keys-dubeolsik.bin`, `error-onscreen-dubeolsik.json`,
  `ranking.json`, `lexicon.bin` under `<dataDir>/candidate/`. The on-screen error file
  carries KP13 keycap-grid adjacency (horizontal immediate neighbour; vertical adjacent
  row overlapping ≥25 % of the narrower keycap, number row and space included), including
  the `1`↔`ㅂ` (`1`↔`q`) and `space`↔`ㅠ` (`space`↔`b`) boundary rows. Per #456 those two
  shapes and the digit/space class are `live:false` evaluation rows; the live word-key
  log treats space/digit as a boundary (FE2/FE4/FE5/FE18), so #463 claims grid-neighbour
  corrections among layout keys and does not claim live ㅂ→1/ㅠ→space recovery. No
  neighbour table is written in Kotlin.
- **Selection key:** the adapter currently passes `candidates_open=false` to
  `hunmin_buffered_preedit_classify`. #463 passes the UI open state and acts on
  `HUNMIN_KEY_CANDIDATE_SELECT` by choosing the highlighted index (presentation default
  0) through the same `candidate_choose` path; with provisional `candidate_select_key=0`
  no key is claimed, so Space remains the ordinary boundary. A later #308 key ruling is
  then an option change, not new Kotlin precedence.
### 3.3 FE23 context ring and focus
The engine updates its two-word context ring on same-document boundary commits and on a
chosen candidate ending the word. Android calls `candidate_context_clear(touchLayer)` at
`onStartInput` and `onFinishInput`, on a composition abandoned by a selection move
(`onUpdateSelection`), and on a secure-editor transition. Safe rule: clear on each new
input session; keep the permitted same-document exception only for `restarting=true` with
the same `EditorInfo.fieldId` and field. Layout, language, reset and external text are
cleared inside the engine; the frontend does not duplicate those rules. No note crosses
documents (FE23), and focus change closes the old word without delivering (Android
convention).

## 4. Display policy, selection and replacement (FE24, FE5, FE18)
- **Shown list (provisional until #308):** `SHOWN_LIMIT = 1`. The engine list is taken in
  its own order; an entry whose per-offer guard includes
  `HUNMIN_CANDIDATE_GUARD_DIST0_FIRST_ENTRY` is the already-typed word and is not shown
  (FE24 permits hiding it; the engine still marked it). The next eligible entry (index 1,
  if any) is shown as rank 0; if none remains the strip hides and no offer is recorded.
  Thresholds are engine options: `candidate_min_margin_milli` stays at the engine default
  0 (no policy suppression) and is exposed for #308/#464; `candidate_select_key`/
  `candidate_select_shift` stay 0. No timeout or key auto-applies a candidate. Declining
  (typing on, boundary, backspace, focus loss) keeps typed text.
- **Tap selection:** tapping the chip calls the adapter's `commitCandidate(index)`:
  (1) `candidate_choose(layer, index)`; on 0 (stale) change nothing, clear the chip and
  refresh on the next key; (2) on 1 read `nativeLayerDelivered(layer)` (precomposed),
  deliver with `commitText`, and clear the composing flag with the existing
  `updatePreedit` sequence (same delivery/clear pair `commitWord` uses). Word-unit mode
  replaces the whole composing word once (FE4); syllable-unit mode leaves the client's
  delivered prefix and the engine returns only the eligible remainder — that suffix
  replaces the layer-held span, and an empty suffix clears the in-flight preedit leaving
  delivered text untouched (FE5; `DESIGN-CANDIDATE-MODEL.md` §2.4); (3) clear the chip.
  `choose` clears layer/engine/pending-restore/list state and updates the context ring.
- **Backspace (FE18):** a Backspace that edits the word marks the key log unreliable;
  `candidate_refresh` returns 0, the chip hides and no candidate is offered for that word.
  Backspace after a selection before the word boundary is the FE25 `backspace-undone`
  transition (§5), not a new offer.
- **Secure editors:** no candidate display, refresh result, record or offer; keys are
  forwarded literally as today (issue #13).

## 5. FE25 Kotlin writer integration
### 5.1 Seam and hooks
`OfferRecordIntegration` is always compiled; generated wiring returns a writer-backed
implementation only when `HUNMIN_OFFER_RECORD` is on in the Gradle build, otherwise null.
Today it has only `setSecureField/ingest/timerTick/shutdown`; #463 extends the interface
and the generated wiring forwards it to `OfferRecordWriter` (no writer class or marker
strings in default builds):

- `offerRound(round): OfferHandle?` — writes one `pending` record per shown candidate
  (one under the provisional limit) with `oid`, `rk`, `on`, `shown=1`, offered/typed/
  previous words passed transiently for hashing; returns writer `seq`s and offer time.
- `select(seq, sdMs)` — on tap, keeps selected-uncommitted (`pending` with `sd`) and marks
  other members `not-chosen` (the writer's `select` already does this).
- `roundBoundary(finalWord: String?)` — explicit boundary (space, punctuation, enter,
  symbol commit, new round): selected→`kept` (`dt` = offer→boundary); unselected→
  `dismissed` when the observed final word matches `th`, else `retyped` with `fh`.
- `settleBackspaceUndone(seq, dtMs, sdMs, finalWord?)`, `modeSwitched()`, `finishInput()`,
  `setSecureField(secure)`, `ingest()`, `timerTick()`, `shutdown()`, `reset()`.

The service calls these hooks around its existing state changes; it keeps no candidate
list or word buffer in Kotlin (FE3). When the seam returns null (build flag off or opt-in
off) the candidate surface still works; no files, key or timer exist.
### 5.2 Field mapping (Android on-screen)
| field | value / source |
|---|---|
| `v`, `ki`, `crc`, `seq` | writer-owned (schema version, key id, CRC, ring seq) |
| `s`, `t`, `wt`, `lat` | `TraceSession` 20-char `started`; monotonic ms from the shared origin; UTC wall ms at offer; `lat` = monotonic µs around `candidate_refresh` only (not prepare/load) |
| `mv`/`sf`/`fe` | `candidate_model_version(layer)` (empty ⇒ no record); `onscreen`/`android` |
| `lay`/`llay`/`mode` | `dubeolsik` (keypad definition id, FE20)/`us-qwerty`/`hangul` (never the hardware layout id; `latin` has no composition) |
| `ok` | engine kind `completion`→`completion`, `correction`→`typo` |
| `cause` | schema-boundary map: `none`→`none`; `substitution`→`onscreen-neighbour`; `transposition`→`transposition-rollover`; `rare_key_recall`→`rare-key-recall`; `omission`→`omission`; `doubling`→`doubling`; `insertion` has no FE25 value (§8) |
| `eu`/`ei`/`ep`/`ew`/`ed` | completion: `none`/255/`none`/0/0. Typo: `eu=key`, `ei=candidate_first_error`, `ew` typed key count (engine accessor needed, §8), `ep` derived start/middle/late per schema, `ed=1` (live radius is 1). If a typo fact is unavailable: `cause=unknown`, `eu=none`, `ei=255`, `ep=none`, `ew=0`, `ed=255` rather than inventing a position |
| `gm` | engine `list_guard`: bit 1 (`DIST0_FIRST_ACTIVE`)→`0x0001`; bit 4 (`SUPPRESS_VALID_ACTIVE`)→`0x0002`; per-entry bit 2 (`DIST0_FIRST_ENTRY`) is the hidden exact entry and has no FE25 bit (schema allows only `0x0003`) |
| `fm` and values | engine features copied: `frequency`→`fq=round(frequency×1e6)` (`0x0001`), `context`→`cx=round(context×1e6)` (`0x0004`), `edit_cost`→`ec=round(edit_cost×1000)` (`0x0008`), `sc=round(score×1e6)`. `recent` is binary while FE25 `mr` requires MRU age 0..499, and Android has no personal provider: bit `0x0002`/`mr` and key-frequency/recency bits are omitted with canonical sentinels until §8 resolves the age seam |
| `rk`/`on`/`oid`/`shown` | shown order 0.., shown count (1 provisional), per-session round id, `shown=1`; suppressed `not-shown` rows are not produced under the provisional surface |
| `oh`/`th`/`ph`/`fh`/`oc` | writer hashes `offeredWord`/`typedWord` transiently (`ph` omitted until engine exposes it; `fh` only when observed); `oc=pending` at write |

**Outcomes:** each refresh yielding a shown chip writes a round (settling any older pending
round first); `sd = tap µs − offer µs`. A tap calls `select` and leaves the round pending;
at the next explicit boundary it becomes `kept` (`dt` = offer→boundary, `sd` preserved,
no `fh`), the chosen text already delivered once. If the next key after selection is
Backspace before any boundary, settle `backspace-undone` (`dt` = offer→undo press, `sd`
preserved, `fh` only if observed); Backspace after the boundary does not rewrite `kept`.
With no selection, pass the observed final word at a boundary (layer display before
commit/flush): `dismissed` if it hashes to `th`, else `retyped` with `fh`; unobservable →
`unknown`. A mode switch settles pending `mode-switched` (preserving `sd` if selected).
Secure field/finish input uses the existing writer `setSecureField(true)` (settles pending
`unknown`, suppresses writes/key/state/timer); `onFinishInput` settles `unknown` and
ingests. Automatic rollback stays engine-owned and off by default (#428).
### 5.3 Opt-in, reset and secure path (missing today)
`HunminPrefs.OFFER_RECORD_ENABLED` exists but nothing in the settings UI writes it, and
`OfferRecordWriter.reset()` has no UI entry. #463 adds a settings section reachable from
the settings list, visible only when `HunminOfferBuildFlag.ENABLED` (default builds compile
no entry/marker): a default-OFF opt-in switch with a one-line statement that the record is
local, hashed, bounded and never uploaded/exported, and a reset action calling
`OfferRecordIntegration.reset()` (writer deletes `offer-key`, `offer-ring`, state
snapshots and pending rounds; a new epoch starts on the next opt-in). Toggling re-syncs
the service hook via the existing `ImeSettings` bus; off stops writing/ingesting without
deleting until reset. `ingestSink` stays null until the engine personal-state JNI seam
exists (no Kotlin state logic, #428 §5); records stay readable by `tools/offer-record.py`.

## 6. Press-record fields from #367/#397
`ui: press` today carries `t, page, key, kind, x, y, w, h, outcome, consumed, commit,
preedit` (`UiTraceRecorder.press`, KP27). #367 measured that one-finger vs two-finger /
left-vs-right thumb offsets and press timing cannot be separated from it, and #397
measured that intended-key labels are absent. Decision for #463:

- **Needed now, optional numeric fields on `ui: press` only:** `dur_ms` (UP eventTime −
  DOWN eventTime), `pointers` (active pointers on the IME window at DOWN, tracked at the
  input-view root so a second finger elsewhere is counted), `pid` (pointer id that hit the
  keycap), `pressure`/`size` (`MotionEvent` pressure and contact size at DOWN). Omitted
  when no real touch produced the record (accessibility click) or the platform reports no
  value — the same absence rule as `x/y/w/h`. No raw text field is added.
- **Compatibility and opt-in:** `ui.trace` is the separate UI dialect (not the normative
  engine trace), JSON with permissive readers; additive optional fields leave old captures
  readable and old readers ignore unknown keys. Implementation updates
  `tools/touch-geometry.py` (aggregate by key/config/pointer count, coverage) and
  `docs/TOUCH-GEOMETRY.md`; synthetic old/new fixture pins both shapes; tier E1 asserts
  emission/omission. They ride the existing `ui.trace` switch (debug build, explicit
  start/resume, off default, secure never traced); no second flag. Existing
  `commit`/`preedit` stay under that switch; new fields are numbers only.
- **Intended labels are not a press field:** #463 relies on FE25 accepted-correction
  labels (`kept`/`retyped`/`backspace-undone` with `oh`/`fh`, cause/position/guard) joined
  by `s` and `t`/`wt`; `tools/offer-record.py` remains count-only and the join belongs to
  existing #367 tools. FE25 adds no per-press fields and `ui.trace` does not copy FE25.

## 7. Candidate data on Android (FE14, #456 B11 gate)
The engine loads candidate data lazily through `hm_data_dirs` from
`<dataDir>/candidate/{lexicon.bin, keys-dubeolsik.bin, error-onscreen-dubeolsik.json,
ranking.json, meta.json, LICENSE.md}`. Today `libhunmin/data/candidate/` does not exist
(the B11 licence/AI-Hub gate), `frontends/android/app/build.gradle.kts` excludes
`candidate/**` from the asset sync, and `CMakeLists.txt` excludes it from install.

- **Until the ruling:** keep the release exclusion. `HunminDataInstaller` treats
  `candidate/` as optional: extract only if the APK's `assets/data/candidate` exists,
  copy all its files (`.bin`, `.json`, `LICENSE.md`, `meta.json`), not only `*.json`, and
  keep the digest/`complete()` keyed to the required existing subdirs. Missing or
  malformed data is normal: `candidate_prepare` 0, refresh 0, strip hidden and zero
  height, no offer record, typing unchanged (`prepare` logs once) — the fail-closed
  default.
- **Before the ruling (tests/device):** the multi-directory `hunmin_ctx_new` mechanism is
  the out-of-tree route. Unit tests build a temp dir from `libhunmin/data` plus the
  redistributable synthetic fixture `libhunmin/tests/fixtures/candidate/candidate` and
  pass it to `nativeCtxNew`. For an emulator/device debug APK, a build-time Gradle
  property (`-PhunminCandidateAssetsDir=<path>`, unset default; no hardcoded path in the
  repository) syncs a supplied directory into `assets/data/candidate` for debug builds
  only; release/default builds always exclude it. The fixture exercises
  `error-onscreen-dubeolsik.json` (including `evaluation_only` `1`↔`q` and `space`↔`b`
  rows) so wiring is testable before the real artifact may ship.
- **After the ruling:** commit the sanctioned artifact under `libhunmin/data/candidate/`
  with `LICENSE.md`/`meta.json`, remove the exclusion, apply the installer copy rule,
  confirm `tools/doctor.py` `check_candidate`/`candidate-fixture-check`, and record APK
  size/memory cost (FE14 terms travel with the data).

## 8. Verification, measurement and what remains open
### 8.1 Unit and tier E1 (`tools/android-unit.sh`, `engine-android-e1`)
Extend existing tests rather than adding registrations; run `tools/ci-time-budget.sh
build` before any new registration (inner loop ≤30 s, slow ≤60 s; local ≠ CI because tier
E1 registers only with `ANDROID_HOME`). Cases:

- **Engine wiring (host shim + synthetic fixture):** touch layer `candidate_surface=1`;
  dubeolsik keys produce fixture candidates; shown-list skips the exact guard entry;
  word-mode choose replaces once; syllable-mode choose replaces only the held remainder
  (`가`/`가나`, empty remainder) leaving the delivered prefix; stale choose changes
  nothing; missing data gives count 0/no strip; backspace makes refresh 0; mode/language/
  layout change clears; suspend clears list and Hanja open/close resumes; context clear at
  `onStartInput`/`onFinishInput`/selection-abandon with two editor sessions; no candidate/
  refresh/record in a secure editor.
- **Pure presentation/geometry:** candidate slot for portrait, phone landscape (unsplit),
  tablet landscape (centre gap, split), margins, KP22 grid+strip share, rotation rebuild,
  no-overlap, accessibility name/id, Hanja hides strip.
- **Kotlin writer seam:** offer→select→kept/dismissed/retyped/backspace-undone/
  mode-switched/unknown timing and fields; `lat`/`sd`/`dt` conversion; `fm`/`gm` masks and
  canonical sentinels; cause/kind/unit mapping; secure suppression; opt-in off creates no
  files/key/timer; reset deletes key+ring+state; ring bytes contain no synthetic words.
  Extend `OfferRecordWriterTest` and add a presenter/adapter test on the same fixture;
  `offer-optout-android` stays clean.
- **Press record:** old/new fixture and reader tolerance; emission/omission of
  `dur_ms`/`pointers`/`pid`/`pressure`/`size`; no text fields; secure editor no trace.
- **Owner seam:** `candidate-model-test` already covers refresh/guards/choose/suspend/FE23
  in C; JNI additions are pass-through and get the same tier E1 cases through the shim.
### 8.2 Device and emulator measurement [device], [person]
Run on the named emulator **`hunmin-e2e` AVD, API 35, x86_64** (existing E2 tier) and the
real phone **Samsung SM-F971N, API 37, serial R5KL808WBPN** when available (the #367/#397
device). No supplied prompt text: natural usage only; reports print counts, keys and
latency quantiles, never typed text.

- **Emulator E2E (extend `tools/android-e2e.sh`):** debug APK with synthetic fixture as
  `assets/data/candidate`; type a fixture word, assert the chip in the platform hierarchy,
  tap it and assert the candidate text in the testeditor (hierarchy, not logs); rotate
  portrait→landscape→portrait and assert strip geometry; open Hanja and assert the strip
  hides; numeric/symbol pages draw no strip; KP22/KP23 checks stay green.
- **Latency:** record `lat` per refresh in FE25 plus a debug histogram; report warm
  p50/p90/p95, worst single key, and cold first-key separately. Targets
  (`DESIGN-CANDIDATE-MODEL.md` §7.1): warm p95 ≤2 ms, no key >5 ms, cold ≤10 ms with
  prepare off the key path. Emulator numbers are named and never substituted for phone.
- **Memory:** on the phone measure `/proc/<pid>/status` `VmRSS` before prepare, after load
  and steady state, plus peak during load; report RSS delta, artifact bytes, APK delta.
- **Offer outcomes (counts only):** read the ring with `tools/offer-record.py --ring <path>
  --json` and report rounds offered, candidates shown, accepted share, accepted precision
  (`rounds_kept/rounds_selected`), false offers (dismissed+retyped rounds / offered rounds
  using the reader's definitions), backspace-undone, mode-switched/unknown and latency
  quantiles. "Backspaces saved" is a between-arm count comparison (surface ON vs OFF, same
  device/config, natural sessions): delete actions per 100 words/committed characters, a
  count ratio without claiming a per-offer counterfactual. Rotation/landscape/split states
  group separately (`meta.settings`), never pooled.
- **Live report [person]:** the maintainer's natural-use report stays a person item; this
  design fixes what is read and that it contains no text.
### 8.3 Open questions and seams to resolve before/with implementation
1. **#308 show/select policy:** count, margin threshold, selecting key, and whether an
   exact typed word is shown; this design uses engine options with provisional defaults
   (one candidate, margin 0, tap only, never auto-apply).
2. **#285/#429 shape and placement:** the in-keypad strip and centre-gap slot are proposals
   awaiting those rulings; geometry stays isolated in `KeypadGeometry`.
3. **Boundary shapes `1`↔`ㅂ` and `space`↔`ㅠ`:** `live:false` evaluation rows; live recovery
   would change the FE2/FE4/FE5/FE18 boundary rule and needs a ruling; offline evaluation
   keeps measuring them.
4. **FE25 schema ↔ engine gaps:** (a) engine `insertion` cause has no FE25 enum value
   (`tools/offer_schema.py`) — extend #428 or accept a lossy `unknown` map; (b) FE25 `ew`
   typed key count has no engine accessor — add an append-only accessor (e.g.
   `hunmin_buffered_preedit_candidate_typed_key_count`); (c) FE25 `mr` wants MRU age 0..499
   while the engine exposes only a binary `recent` flag and Android has no personal
   provider; (d) engine guard bits (1/2/4) differ from FE25 `gm` bits (0x0001/0x0002) and
   the exact-entry bit has no schema bit; (e) #456 describes a list-level suppressed-valid
   FE25 event with no row shape in #428's schema/fixture/writer — #463 writes nothing for
   an empty list and flags it; (f) `ph` preceding word is not exposed by the context ring
   (omitted until an accessor exists).
5. **Personal-state seam on Android:** JNI personal-state ingest/provider is not wired;
   `OfferRecordWriter.ingestSink` stays null so the ring retains records; no Kotlin state
   logic is added. State consumption/reset belongs to the #428/#456 seam and must precede
   personalisation/adaptive figures.
6. **Hanja source layer on-screen:** `openHanjaWindow()` addresses the hardware `engine`
   while touch composition is in `touchEngine`; #463 suspends/hides FE24 on the touch
   layer only. Existing gap, splittable to its own issue.
7. **Data licence/provenance ruling:** no `libhunmin/data/candidate/` artifact is
   committed, installed or packaged until the maintainer rules on CC-BY-SA/KOGL/AI-Hub
   provenance (#456 §4.1); missing data is the fail-closed default and the out-of-tree
   property/synthetic fixture are development paths only.
8. **Device latency/memory and live report:** `[device]`/`[person]` pending (§8.2); no
   budget is claimed until the `hunmin-e2e` and Samsung SM-F971N measurements exist.
