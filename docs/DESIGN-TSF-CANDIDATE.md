# DESIGN-TSF-CANDIDATE — TSF physical-keyboard candidate offers (FE24, FE25, #461)

Status: **design proposal for issue #461, revision 2 (2026-12-20, after design validation); no code,
requirement text or ruling is changed here.** Designs the Windows TSF half of FE24 (shared candidate
model for word completion and typo correction, presented by every frontend) and its FE25 record
production (`docs/SPEC-FRONTEND.md`). Engine model/API: `docs/DESIGN-CANDIDATE-MODEL.md` (#456);
record schema/writer/ring/opt-in: `docs/DESIGN-OFFER-RECORD.md` (#428); TSF seams:
`frontends/tsf/src/tsf.h`.

Ids at first use: FE2 = one key rule in the engine; FE3 = no frontend word buffer; FE4 = one delivery
per word at a boundary; FE5 = commit unit (`word` or `syllable`); FE14 = data terms travel with the
data; FE15 = append-only ABI; FE17 = the five settings rows; FE18 = Backspace edits the composing
word; FE21 = Hanja selection converts its span; FE23 = focus change settles the word; FE24 = shared
candidate model; FE25 = shared offer record; TSF9 = candidate window and key; TSF11 = interim Hanja
candidate is one character; TSF13 = one data directory wins; TSF19 = secure field never composes;
TSF20 = unfocused keys pass through.

## 0. Shared prerequisites (separate owning tasks; not worked around here)

These are interface defects outside TSF. #461 implementation may build against the current core for
FE24 presentation, but **FE25 completeness / verification must not be claimed until they land**:

- **P1 — Core FE25 accessors (owning task: separate shared core task, blocking FE25):** add append-only
  `const char *hunmin_buffered_preedit_candidate_typed_word(const hunmin_buffered_preedit *l)`
  (whole typed word, precomposed normal form matching `th`) and
  `int hunmin_buffered_preedit_candidate_typed_key_count(const hunmin_buffered_preedit *l)` (current
  word canonical key count). Update `libhunmin/include/hunmin.h`, `libhunmin/src/candidate.c`,
  `libhunmin/tests/abi/symbols.txt` (deliberate FE15 acceptance) and add core tests on FE5
  syllable-commit, interim `take_word` and `word_cap`. The layer-display fallback corrupts `th` and
  `retyped`/`dismissed`; it is rejected, not used. Also clarify the `candidate_margin` header/impl
  contract: merged `candidate.c` computes margin over the ranked live list **before** `candidate_max`
  truncation and applies margin suppression before truncation, while `hunmin.h` says "current list
  (+INFINITY for one candidate)" — make header and implementation agree (see §4).
- **P2 — FE25 schema/enum/interface changes (owning task: separate shared FE25 task, blocking FE25 fidelity):** add the
  missing `insertion` cause to the FE25 enum across `offer_schema.c/.h`, `tools/offer_schema.py`,
  Kotlin `OfferRecordWriter`, `tests/offer/vector.json`, reader, docs; resolve the state-calibration
  cause index (`surface*20+kind*10+cause` currently has ten cause slots; an eleventh needs an explicit
  schema/index decision or state schema bump); allow `ei == ew` for `cause=omission` (end-of-word
  omitted intended key) in C/Python/Kotlin validators, reader and fixtures (or obtain a ruling on the
  lossy fallback). Reconcile `gm`: merged writer allows `gm & 0x0003` (bit 0 distance-0-first, bit 1
  suppress-when-valid) and the TSF mapping matches it, while `DESIGN-CANDIDATE-MODEL.md` §6.2 says
  raw engine bits 1/2/4; correct the shared document/interface deliberately. Reconcile the
  list-level suppressed-valid event promised in `DESIGN-CANDIDATE-MODEL.md` §6.2 with the merged
  writer, which has no entry point. Until P2 lands, TSF records remain schema-valid but lossy for
  these cases (explicit diagnostic counters) and are **not** called FE25-complete.
- **P3 — Ring/sink cadence (owner #428/#464, shared):** the merged 512-slot ring and TSF's
  boundary-only/no-timer shape hold only minutes at the measured ~95 % offer rate (§5.5). TSF
  measurement uses a bounded session (§7.3); ring resize, boundary ingest sink or record-sampling
  policy is an open #428/#464 decision, not duplicated in TSF.
- **P4 — Ingest sink/personal provider (owner #428/#456, shared):** TSF writes the ring but does not
  wire `hunmin_offer_frontend_set_sink` or `candidate_set_personal_state`; FE25's ingest-into-state
  requirement remains open at the shared layer, tracked as this dependency.
- **P5 — Optional data-only layout task:** #461 live measurement uses `sin3-p2-basic` explicitly
  (§7.3). Adding `keys-sin3-p2.bin`, `error-physical-sin3-p2.json` and ranking profiles for `sin3-p2`
  is a data-only follow-up (builder/doctor/licence gate), not required for this implementation.
- **P6 — Flagged-ON tier-F1 run:** the nightly `windows-tsf` job currently configures
  `HUNMIN_OFFER_RECORD=OFF`. Add/run an explicit second configure/build with
  `-DHUNMIN_OFFER_RECORD=ON` and `ctest -L tier-F1` so the `#ifdef` FE25 cases are actually exercised
  (§7.1); this is a CI/implementation-task change.

## 1. Choices at a glance

| area | choice | alternative and why not |
|---|---|---|
| surface | existing `HunminCandWindow` owned by one flow in `candidates.cpp`, with separate Hanja and suggestion state (`Active()` remains Hanja-only) | sharing `candActive_`/`EatsListKey` makes the suggestion claim Enter/arrows/digits and makes the Hanja key close the suggestion instead of opening Hanja |
| refresh | once per consumed key **after delivery settles**: native after `process_key`+`Consumed`; interim inside `InterimWrite` after `TakeFinishedWord`; no refresh/computation in `OnTestKeyDown` | refresh before the interim drain uses a stale `client_prefix`; refusing to settle in test-phase boundary paths leaves pending rounds on default-sink hosts |
| choose | `candidate_choose` plus `Delivery::ApplyChosenCandidate` replacing the held span (including empty) **without** `ComposeReset`/`commit_word`, returning an accepted/refused status | reset after choose wipes the context ring `candidate_choose` updated; claiming `kept` before delivery acceptance records text the document did not receive |
| policy | engine options plus a TSF display-count parameter (`display_max`, default 1, 1..8); engine `candidate_max` kept at 5; provisional 250 milli margin; tap-only accept (`candidate_select_key=0`); hide exact typed word by default; never auto-apply | hardcoded one-row display needs code changes for a #308 N>1 ruling; showing the exact typed word records an offer for unchanged text; margin does not require `candidate_max>=2` in merged `candidate.c` (pre-truncation margin) |
| record | shared C writer via `offer_hook` under `HUNMIN_OFFER_RECORD`; TSF supplies fields/times and settles every round with explicit settle calls where `kept` is not intended | relying on `round_boundary(NULL)`/`session_end` marks selected pending `kept`; a TSF-local record duplicates #428 |
| data | candidate files only in an out-of-tree/staged copy of full `libhunmin/data` minus `candidate` plus the candidate dir; missing data fails closed | layouts+compose alone omits Hanja/autoswitch data; bundling blocked by the B11 licence/AI-Hub gate |

## 2. Presentation and coexistence

### 2.1 One surface, one owner

`HunminCandWindow` stays pure presentation (topmost, no-activate popup under the caret). The single
`HunminCandidates` flow owns that instance and keeps **separate state**:

- **Hanja state (existing):** `candActive_`, `candCount_`, cursor/page, conversion session;
  `Active()`, `EatsListKey()`, `ListKey()`, `Toggle()` and `HunminTsfSnapshot::candActive` remain Hanja
  only. Hanja list keys (digits/arrows/Enter/Esc/pages) stay routed to `ListKey`.
- **Suggestion state (new):** `suggestActive_`, engine count, shown count, copied precomposed
  suggestion text, kind/cause/margin/oid/recorded; predicates `SuggestActive()`,
  `SuggestShownCount()`, `CloseSuggestion()`, `ChooseSuggestion(pic, row)`,
  `UpdateSuggestion(pic)`. `EatsSuggestionKey(ev)` is true only for a configured
  `HUNMIN_KEY_CANDIDATE_SELECT` match; with `candidate_select_key=0` it claims no key (no digits,
  arrows, Enter, Space or Esc). Opening either kind closes the other; only one popup instance exists.
  The popup never changes composition text, never sets the FE21 conversion override, and never takes
  focus.
- `HunminTsfSnapshot` gains: `suggestActive`, `suggestEngineCount`, `suggestShownCount`,
  `suggestText` (UTF-8, precomposed, copied immediately after refresh), `suggestKind`,
  `suggestCause`, `suggestMarginValid`, `suggestMarginInfinite`, `suggestMarginMilli` (finite value
  only when valid; `INFINITY` represented by the separate flag, `NAN` by valid=false),
  `suggestOid`, `suggestRecorded`.

A mouse tap on the suggestion row is the provisional acceptance gesture. `HunminCandWindow` gains an
opt-in row-click path (subclass or `SS_NOTIFY`, stored row rects, click row 0) reporting to the flow;
the flow retains/AddRefs the live `ITfContext` used for the suggestion. On click,
`ChooseSuggestion` first flushes pending document writes, refreshes/snapshots, and matches the
clicked row text to the current offered candidate; a stale row is a no-op. Hanja mouse selection is
not added. The same method is the test seam because the tier-F1 mock has no geometry and never
creates the HWND. Live click delivery on `WS_EX_NOACTIVATE` remains a measured-live item.

### 2.2 FE21 Hanja coexistence and key precedence

- The existing Hanja flow is unchanged (configured Hanja key, FE21 conversion/span/step/cancel, FE22
  reverse selection, TSF11 one-character interim refusal).
- **Hanja hit while a suggestion is visible:** the Hanja binding is checked before suggestion
  selection; TSF closes and settles the suggestion (`dismissed`: typed word unchanged, no selection),
  then runs the Hanja lookup. If the lookup finds candidates, Hanja opens and calls
  `hunmin_buffered_preedit_candidate_suspend(layer, 1)`; the key is consumed (`pfEat=TRUE`). **Hanja
  miss:** the suggestion stays closed and settled, no suspend flag is set/left set (suspend is
  applied only when Hanja actually opens), Hanja stays closed and the key passes uneaten in both
  phases (the existing zero-candidate rule). Hanja close (cancel, finish, context switch) calls
  `suspend(layer, 0)`; closing Hanja re-enables refresh on the next key. No frame carries both
  lists.
- Key order: language key, mode toggle, configured Hanja key, shared classifier for FE24
  selection/list keys, English passthrough, keys of passage, feed. FE24 never claims the Hanja key:
  the Hanja binding is checked first and the engine selection binding matches only
  `HUNMIN_KEY_TEXT` events.
- TSF fills `hunmin_key_event` (`base`, `shift`, `mods`, `id`, `candidates_open`), true while the
  surface shows a current FE24 list (or the Hanja list). The classifier returns
  `HUNMIN_KEY_CANDIDATE_SELECT` only when the FE24 list is current, not suspended and
  `candidate_select_key` is set. With provisional `candidate_select_key=0` it never claims a key:
  Space stays boundary and Enter/arrows stay host keys. If only FE24 owns the surface and the
  classifier answers `HUNMIN_KEY_CANDIDATE` for a navigation key, TSF does not consume it: it closes
  the suggestion, reclassifies with `candidates_open=0`, and obeys the boundary/feed answer (FE2).
  On `HUNMIN_KEY_CANDIDATE_SELECT` TSF calls `candidate_choose` on highlighted row 0 (or the clicked
  row); on stale `0` it reclassifies the key. `OnTestKeyDown` and `OnKeyDown` share one
  classification predicate so no key is consumed twice. Hanja suspend makes a stale FE24 list
  impossible to route `HUNMIN_KEY_CANDIDATE_SELECT`; Hanja list keys keep routing to `ListKey`.

### 2.3 #295 / #339 hint path

#295's `judge_hold`/`judge_timing` change only the composition display of the auto-switch reading;
FE24 must not read, set or reset them, and its popup is not a judgement display. The #339 `hint` arm,
if adopted, would offer the other reading as a candidate on the same single surface. This design
reserves one-owner arbitration (a T2 hint would take the surface over a suggestion and FE24 would not
present underneath); the concrete owner-state/priority API for that arm is an open interface decision
for #339, as is whether both coexist in one list. No second window.

## 3. Refresh, spans, keys and boundaries

### 3.1 Where refresh runs, and test-phase boundaries

**No candidate refresh/computation runs in `OnTestKeyDown`.** Presentation close and pending-round
settlement DO run on every boundary path, including test-phase paths, so a default-sink host that
never calls `OnKeyDown` cannot leave a round pending. Capture the whole typed word before any call
that clears layer state:

- **Native word commit unit (FE5 default):** `process_key` → deliver any `out.commit` →
  `delivery_->Consumed(pic)` (`CompositionWrite`) → `OnDeliverySettled` refresh/snapshot/popup.
- **Native syllable commit unit (FE5):** each finalised syllable arrives as `out.commit` and
  `InsertText` ends the composition with it; the layer records `client_prefix` and advances the held
  span. Refresh runs after delivery, searches whole-word `word_keys`, and the engine filters at
  complete delivered syllables; `choose` returns only the remainder after `client_prefix`.
- **Interim:** `process_key` → `InsertText` for `out.commit` if any → `Consumed(pic)` posts
  `InterimWrite`. `InterimWrite` calls `TakeFinishedWord` (invalidating candidates via `take_word`),
  rewrites the in-flight span, then calls `TsfCore::OnDeliverySettled(nullptr)` (shell uses
  `lastCtx_`/caret) to refresh and update the popup. Refreshing before that drain uses a stale
  `client_prefix`. The timer path checks focus/context before refreshing; focus loss closes/hides.
- **`word_cap` half-flush:** `process_key` returns the flushed half as `out.commit`; the layer
  records it in `client_prefix` and clears the context ring. TSF delivers it, refreshes after
  delivery settles; `choose` replaces only the remaining held span; if nothing is held refresh
  returns 0 and the popup hides.
- **Boundary paths (both phases):** `OnTestKeyDown` `IsKeyOfPassage` → `BoundaryFlush` (Space, Enter,
  arrows/edit keys); `OnTestKeyDown` declined feed → `FeedEngineKey`; `OnKeyDown`
  `BoundaryFlush`/`DrainAndPass`/`ApplyModeToggle`/`ToggleModeCore`/`ApplyLanguageKeyPress`/
  `HintBypass`; Hanja `Toggle`. Each hides the suggestion and settles the pending round using the
  captured whole typed word (or explicit unknown when no word is observable). No refresh runs on a
  declined key/boundary.
- On every next key that changes the composing word, TSF captures the new whole typed word (after
  refresh or before processing) and settles the previous pending round with it; hidden/abstained
  refreshes (margin, FE18, no data, Hanja) still settle the pending round.

Seams added: `TsfCore::OnDeliverySettled(ITfContext *pic)`,
`Delivery::ApplyChosenCandidate(ITfContext *pic, const std::wstring &text, bool *accepted)`, and an
interim candidate-drain result callback to the shell (accepted/refused plus seq).

### 3.2 Choosing, delivery status and context-ring preservation

Choose copies index/text, calls `hunmin_buffered_preedit_candidate_choose(layer, index, &out)`
(which updates the engine context ring with the chosen word), then delivers `out.commit` through
`Delivery::ApplyChosenCandidate(pic, text, &accepted)`:

- Native with a live composition: end the composition with `text` using a status-returning edit
  session (`CompositionEndWithStatus`); empty `text` ends the composition empty, clearing the held
  preedit. Without a composition, flush-insert a non-empty `text` through a status-returning session
  and report acceptance from the session result; empty with no held composition is accepted cleanup.
  Do **not** use the early-returning `InsertText` path for candidate replacement.
- Interim: queue a posted **candidate drain** distinct from `InterimDrain`, storing the replacement
  text plus a has-replacement flag (empty is valid). It replaces the in-flight span with `text`,
  including removing the span for empty text, and reports acceptance only if `ResolveControl` finds
  the control and the span replacement succeeded; an absent hwnd/span is refusal. Drained at the
  next key entry's `FlushPendingDocWrites()` before classifying that key.
- Neither path calls `ComposeReset`/`commit_word` after a successful `candidate_choose`: the engine
  already cleared the word and engine state and added the chosen word to the context ring. Audit
  `OnCompositionTerminated`'s `endingSelf_` branch: add an `endingForCandidate_` flag so our own
  candidate-ending composition does not call `ComposeReset` (which clears the ring); ordinary
  boundary ends keep their existing reset. The ordinary `InterimDrain` boundary path is separate
  from and must not be entered by `ApplyChosenCandidate`.
- Outcome: `hunmin_offer_select(seq, sd_ms)` at selection start; on **accepted** delivery call
  `round_boundary` for the selected round (kept: `sd` plus `dt`). On **refused** delivery call
  `hunmin_offer_settle(session, seq, HUNMIN_OFFER_OUTCOME_UNKNOWN, dt_ms, sd_ms, NULL)` explicitly
  (preserving `sd`) — never `round_boundary(NULL)`/`session_end` for a refusal. For interim, kept is
  settled only when the posted drain reports acceptance; a refusal before drain settles explicit
  unknown.
- FE1 holds because TSF applies `hunmin_text_precompose` to the engine's normal-form candidate text.
  A context-ring retention test covers native and interim: choose `A`, then a new word whose offer
  reflects `A` as previous context.

### 3.3 Invalidation, final-word capture and FE23 call sites

The engine invalidates on `process_key`, `commit_word`, `take_word`, `reset`, `external_text`,
language/layout change, `candidate_context_clear`, `candidate_suspend`, personal/option changes, and
Backspace (`keys_unreliable`, FE18). TSF closes the suggestion and settles the pending round when
the layer resets or the word ends. **Final-word capture** uses
`hunmin_buffered_preedit_candidate_typed_word(layer)` (P1) precomposed, captured **before**
`BoundaryFlush`/`InsertBufferedWord`/`commit_word`/`take_word`/`ComposeReset`/`DiscardInFlightWord`/
`ToggleModeCore`/`OnSetFocus` clears layer state; it is passed to `round_boundary` for
`dismissed`/`retyped` and is never rebuilt from the display. If no word is observable (abandoned
focus loss, purge), outcome is explicit unknown (below).

FE23 exact call sites:

- `CTextService::SettleOldDocumentNotes(pic)` (`keydispatch.cpp`): remove the early return on empty
  `hostFusedCopy_`; whenever `lastCtx_ && lastCtx_ != pic`, compute `oldDoc`/`newDoc`, close the
  suggestion and settle the pending round from the captured final typed word. If `!sameDocument`
  call `hunmin_buffered_preedit_candidate_context_clear(preedit_)` and clear host notes; if
  `sameDocument` keep the context ring (no clear), close only the suggestion.
- `CTextService::TrackKeyContext(pic)` calls `SettleOldDocumentNotes(pic)`, updates `lastCtx_`, and
  detaches a composition in another context as today.
- `CTextService::OnSetFocus(ITfDocumentMgr *pdmFocus, pdmPrevFocus)` (`tsf.cpp`): on a different
  document manager (or `pdmFocus` change), close suggestion, settle pending from captured final word
  (explicit unknown if unobserved), clear context ring for a document change; tests call it through
  the mock.
- `CTextService::OnSetFocus(BOOL fFocus)` (`tsf.cpp`): false → `DiscardInFlightWord()` first closes
  the suggestion and explicitly settles pending rounds `UNKNOWN` preserving any `sd`, then ends the
  composition empty, clears notes and resets the layer; no stale choice survives.
- `HintBypass` (`keydispatch.cpp`): call `hunmin_offer_frontend_set_secure(1)` first (the hook
  settles pending `UNKNOWN` preserving `sd` and suppresses); then hide/close the suggestion
  presentation **without re-settling or overwriting** the record, then `PurgeHintComposition`.
- `Deactivate` (`tsf.cpp`): reorder to close the suggestion and explicitly settle pending
  (`UNKNOWN`) **before** `hunmin_offer_frontend_shutdown()`.
- `ApplyConfigStore`/`ToggleModeCore`/`OnCompositionTerminated`: close/settle before the boundary
  rebuild; mode switch uses explicit `MODE_SWITCHED` (5.3).
- On stale `candidate_choose` (`0`), change nothing, log a numeric stale counter, and reclassify or
  refresh through the normal path.

## 4. Provisional show/select policy until #308 rules

Policy is #308's open ruling. TSF applies engine options plus a TSF display-count parameter on every
layer build (`RebuildLayer`, also reached by `ApplyConfigStore`):

| parameter | engine / TSF default | TSF provisional | reason |
|---|---|---|---|
| engine `candidate_surface` | 0 physical | 0 | TSF is the physical surface |
| engine `candidate_max` | 5 | 5 (or `max(5, display_max)` up to 8) | keeps a full ranked list available; margin is computed pre-truncation |
| engine `candidate_edit_radius` | 1 | 1 | radius 1 only |
| engine `candidate_guard_dist0`/`_suppress_valid` | 1/0 | 1/0 | engine-owned; #308/#464 trade |
| engine `candidate_min_margin_milli` | 0 | **250 (proposal, unmeasured)** | applied by engine over the pre-truncation list when >=2 live candidates; #464 calibrates |
| engine `candidate_select_key`/`_shift` | 0/0 | 0/0 | no key stolen; tap only |
| TSF `display_max` | — | **1** (1..8) | shown = min(display_max, engine count, 8); #308 can change 1..N by parameter, no code change |
| TSF `hide_exact_typed` | — | **1** | if the top candidate equals the whole typed word and carries `DIST0_FIRST_ENTRY`, show nothing for that round (no offer record); #308 open item |

**Margin contract correction:** merged `candidate.c` computes `margin` from the sorted live list
before `max_n` truncation and suppresses before truncation, so `candidate_max=1` does **not** force
`+INFINITY` when another live candidate exists; the `hunmin.h` comment ("current list (+INFINITY for
one candidate)") disagrees with that and is P1. TSF relies on the engine's margin suppression
(`candidate_min_margin_milli`), not a second frontend threshold, and treats `suggestMarginValid` /
`suggestMarginInfinite` per snapshot. The 250 milli-score (0.25 score unit) threshold has no measured
basis in #456 and is explicitly provisional; the effective options are recorded in the live report
`meta.json`.

TSF calls `candidate_prepare` once in `RebuildLayer` off the key path (shared per context). The
provisional acceptance gesture is tap/click on the shown row (2.1). A configured
`candidate_select_key` is future #308 policy using the existing engine option and classifier action;
TSF adds no key table. Nothing auto-applies on Space, Enter, timeout, refresh or boundary. Declining
is typing on, a boundary, opening Hanja, or a mode switch; typed text is unchanged. The exact
typed-word display (hide vs show) is surfaced to #308 with the default above; the
`guard_dist0`/`suppress_valid` one-row consequence is recorded for #308.

For measurement only, process environment variables (read in `RebuildLayer`; env-first over the
provisional constants; invalid values logged and fall back; never written to registry/settings) are:
`HUNMIN_TSF_CANDIDATE_DISPLAY_MAX` (1..8), `HUNMIN_TSF_CANDIDATE_MIN_MARGIN_MILLI` (>=0),
`HUNMIN_TSF_CANDIDATE_SELECT_KEY` (0 or US base 0..0x7F), `HUNMIN_TSF_CANDIDATE_SELECT_SHIFT` (0/1),
`HUNMIN_TSF_CANDIDATE_GUARD_SUPPRESS_VALID` (0/1), `HUNMIN_TSF_CANDIDATE_HIDE_EXACT` (0/1). Layout
scope fails closed: served physical pair is `(physical, sin3-p2-basic)`, while TSF's stored layout
default is `sin3-p2` (a different layout), so an unserved layout yields no offers. Open for #308:
show trigger, count (1..N), absolute/margin thresholds, accept key, exact-typed-word display,
separate completion/correction thresholds, dismiss gesture, and whether a settings row exposes them.

## 5. FE25 record integration

### 5.1 Shared writer, opt-in/reset procedure and secure/Deactivate order

Under `HUNMIN_OFFER_RECORD` TSF includes `offer_hook.h` and uses the shared C writer
(`frontends/common/offer/offer.c`) and session (`frontends/common/session`). No TSF writer, schema,
ring, timer or raw-text store exists. Runtime switch remains `HUNMIN_OFFER_ENABLED` (default off) via
the hook; OFF creates no `%LOCALAPPDATA%\hunmin` key, ring or state. TSF stays boundary-only with no
60 s timer; ingest runs at boundaries only when an engine sink is registered via
`hunmin_offer_frontend_set_sink` (shared P4, not wired here; with no sink the ring is left for the
reader). `Deactivate` closes/settles before `hunmin_offer_frontend_shutdown()`; in a secure field
the hook settles pending `UNKNOWN` preserving `sd`; `HintBypass` hides presentation after the hook
without re-settling; writer errors never break typing (numeric error counter only).

**Opt-in procedure (TSF, no settings row until a #308/FE17 ruling):** build with
`-DHUNMIN_OFFER_RECORD=ON`; set `HUNMIN_OFFER_ENABLED=1` in the host process environment (launch the
host from a script/diagnostic run with the variable set, or set it for the user environment and
restart the host); verify the ring appears under `%LOCALAPPDATA%\hunmin`. **Reset procedure:** close
hosts using the TSF, delete `%LOCALAPPDATA%\hunmin\offer-key` first, then `offer-ring`,
`offer.lock`, `offer-state-a`, `offer-state-b` (matching #428 reset ordering), or invoke
`hunmin_offer_session_reset` from a diagnostic/tool; OFF alone stops writing without deleting; a
test calls the session reset and asserts all offer files are gone and the engine returns to base.
No TSF UI/reset row is added in this issue; the operator procedure and test are the documented path.

### 5.2 Fields TSF supplies

| FE25 field | TSF/engine source |
|---|---|
| `s`, `wt`, `t`, `lat` | writer default shared session `started`; `wt = hunmin_session_wall_ms()`; **`t = hunmin_session_now_ms(NULL)` at offer (ms from the shared session origin, never "from offer start")**; `dt`/`sd` from shared `hunmin_session_now_us()` differences (writer uses the same clock); `lat` = QPC µs around `refresh` + snapshot reads only (model latency, not total key time) |
| `mv`, `sf`, `fe`, `lay`, `llay`, `mode` | `candidate_model_version` (ASCII, ≤48 else skip with diagnostic count; builder should keep it ≤48); `physical`; `tsf`; active Hangul layout id (`sin3-p2-basic` when served); resolved Latin id or omitted; layer language |
| `ok` | engine `completion`→`completion`; engine `correction`→`typo` (schema word) |
| `cause`, `eu`, `ei`, `ep`, `ew`, `ed` | completion: `cause=none, eu=none, ei=255, ep=none, ew=0, ed=0`. Correction: `cause` mapping `none`→`none`, `substitution`→`physical-neighbour`, `transposition`→`transposition-rollover`, `rare_key_recall`→`rare-key-recall`, `omission`→`omission`, `doubling`→`doubling`; `eu=key`, `ei=candidate_first_error`, `ew=candidate_typed_key_count` (P1), `ep` derived, `ed=1` (radius 1). P2 unresolved cases: engine `insertion` and end-of-word omission (`ei >= ew`) cannot be represented; until P2 lands TSF records `cause=unknown, eu=none, ei=255, ew=0, ep=none, ed=1` with a diagnostic counter and marks the report incomplete for those classes — not FE25-complete |
| `gm` | merged writer mapping: engine guard bits 1/2 → `0x0001` distance-0-first; list bit 4 → `0x0002` suppress-when-valid; only bits `0x0003` (P2 reconciles `DESIGN-CANDIDATE-MODEL.md` §6.2 wording) |
| `fm`, `fq`, `cx`, `ec`, `sc` | bits only for finite engine features: `frequency`→`0x0001` (`fq=round(v*1e6)`), `context`→`0x0004` (`cx`), `edit_cost`→`0x0008` (`ec=round(v*1000)`); `sc=round(score*1e6)` clamped int32. MRU (`0x0002`), key frequency (`0x0010`), key recency (`0x0020`) stay clear with canonical sentinels (`mr=kr=4294967295`, `kf=0`, no `kh`); no personal provider is wired. If a provider is attached later, the engine exposes only binary `recent`, not MRU age or per-candidate key features; a new accessor is required before setting those bits, otherwise they stay clear and reports note the omission |
| `rk`, `on`, `oid`, `shown`, `oc` | `rk=0..shown-1`, `on=shown` (provisional 1; up to 8 under `display_max`), `shown=1` for shown rows; `oid` monotonic per TSF session; `oc` omitted on write → `pending`; transitions via `select`/`settle`/`round_boundary` (5.3) |
| `oh`, `th`, `fh` | raw words passed transiently for HMAC only: `oh` = precomposed offered candidate; `th` = precomposed whole typed word from P1 accessor at offer; `fh` = final observed word captured before boundary clear (5.3). Never stored/logged/reported; `ph` omitted (engine exposes no previous word to TSF) |

`offer_validate_record` enforces the schema; nonzero writer results are skipped records, not typing
errors. A suppressed-valid empty list has no offered candidate, so TSF writes no fabricated
`not-shown` row; the list-level suppressed event is P2. Until P1/P2 land, TSF records are
schema-valid but incomplete for `th`/`ew`/`ep`/outcomes on FE5/interim paths (P1) and the lossy
cause/position cases (P2); the report must carry that limitation.

### 5.3 Round lifecycle and selected-pending outcomes

A shown suggestion opens one round with a new `oid`; before writing it TSF settles any pending
previous round with `hunmin_offer_session_round_boundary(session, current_typed_word)`
(`dismissed` if the final hash equals `th`, `retyped` with `fh` otherwise). TSF settles the pending
round whenever the composing word changes or the suggestion hides, even if no new offer is written
(margin suppression, FE18, no data, Hanja open, boundary). Because merged `round_boundary(NULL)` and
`session_end` settle a **selected** pending as `kept`, TSF uses explicit settle calls whenever
`unknown` is intended:

- **chosen (tap or `HUNMIN_KEY_CANDIDATE_SELECT`):** `hunmin_offer_select(session, seq, sd_ms)` sets
  `sd` and marks other shown members `not-chosen`; choose and deliver; on acceptance call
  `round_boundary` for the selected round (or explicit `hunmin_offer_settle(seq, KEPT, dt, sd, NULL)`)
  — chosen candidate ends the word in TSF, so `dt` is this boundary. On refusal settle explicitly
  `hunmin_offer_settle(seq, UNKNOWN, dt, sd, NULL)`. For interim, selection stays pending until the
  posted drain reports acceptance/refusal (selected-uncommitted); if focus loss/Deactivate occurs
  before the drain, explicitly settle `UNKNOWN` preserving `sd` before shutdown.
- **declined by typing on/boundary:** round boundary with the captured final typed word
  (`retyped` if changed, `dismissed` if unchanged); typed word delivered once (FE4). After a consumed
  Backspace refresh abstains; hide popup, capture final typed word and settle the pending round
  (`retyped`/`dismissed`) as above.
- **mode toggle/language switch:** settle pending seqs explicitly with
  `HUNMIN_OFFER_OUTCOME_MODE_SWITCHED` (`dt` to switch; preserve `sd` if selected), no selection.
- **Hanja opened:** close suggestion, settle pending as `dismissed` (typed word unchanged, no
  selection), then suspend FE24 (2.2). Hanja miss keeps the suggestion closed/settled and passes the
  key.
- **focus loss/abandoned word/session end:** explicitly settle each pending seq
  `HUNMIN_OFFER_OUTCOME_UNKNOWN` (dt now, `sd` preserved if selected, no `fh`) via
  `hunmin_offer_settle`; do not rely on `round_boundary(NULL)`/`session_end` for selected pending.
- **secure field:** the hook settles pending `UNKNOWN` preserving `sd`, then suppresses; TSF hides
  presentation without re-settling; no offer is written while secure.

**`backspace-undone` reachability:** unreachable in TSF under this design. Native choice reaches its
word boundary synchronously; interim choice queues a posted drain that `FlushPendingDocWrites()`
runs at the next key entry before any Backspace is classified; a Backspace after a candidate boundary
is a new word/event. No TSF path writes `backspace-undone`; a future deferred-commit selection UI
would need explicit reachability and a test. `oid` increments only when a round shows a candidate.

### 5.4 Core accessors and final-word contract (P1)

The merged candidate API lacks the whole typed word and typed key count on FE5 syllable-commit,
interim `take_word` and `word_cap` paths. TSF does **not** add a second word buffer or key counter
(FE3). Required P1 changes: the two append-only accessors above (engine-rendered/precomposed whole
word including delivered `client_prefix` plus held text; canonical current word key count), ABI
symbols acceptance, core tests, and the margin header/implementation clarification. TSF's
**final-word capture point** (3.3) is: read the whole typed word accessor immediately before any
boundary/clear call (before `BoundaryFlush`/`InsertBufferedWord`/`commit_word`/`take_word`/
`ComposeReset`/`DiscardInFlightWord`/`ToggleModeCore`/`OnSetFocus`), use that string for `fh` and
`retyped`/`dismissed` comparison; on a next key it is read after the new key for settling the
previous round. If P1 has not landed in the build, TSF withholds `th`/`fh`-dependent FE25
verification and does not claim FE25 completeness (implementation can be staged behind the
prerequisite; no display-derived fallback).

### 5.5 Ring capacity finding

Merged #428 sized 512 slots for ~5.2 % of keystrokes producing offers (~260 rounds/hour, ~118 min at
one candidate). #456 measured offers on ~95 % of non-empty prefixes; one record per shown candidate
(one-candidate display still writes one record per round) fills 512 slots in ~6.5 minutes at ~5,000
keys/hour. This is a policy/ring/sink gap, not a writer bug. TSF is boundary-only with no timer and
the shared ingest sink/provider is not wired (P3/P4). #461 measurement therefore uses a bounded
session and immediate read (§7.3) and reports `dropped_overflow`/coverage; ring resize (e.g. 4096
slots ≈4 MiB), boundary sink cadence or record-sampling policy belongs to #428/#464 and is tracked
as P3, not changed in TSF. `on=1` does not reduce records per multi-candidate round.

## 6. Candidate data and lexicon loading

The artifact is licence-gated (B11, `docs/DESIGN-CANDIDATE-MODEL.md` §4.1): no file is committed
under `libhunmin/data/candidate/`, installed by CMake, packaged by the Windows installer or staged
beside the DLL (existing TSF post-build/installer steps remove `data/candidate`; FE14 terms travel
with the data). The engine searches `<data dir>/candidate/lexicon.bin` via `hm_data_dirs`. TSF13
means one data directory wins (`HUNMIN_DATA_DIR`, else `<module>\data`, else checkout climb); no
additive chain.

**Staging rule:** always stage a copy of the full `libhunmin/data` tree with `candidate/` removed,
then add the candidate directory under that same data dir (single directory, TSF13). Staging only
`layouts/`+`compose/` is insufficient: tier-F1 Hanja coexistence needs `hanja/`/`krdict/` and live
typing/autoswitch needs `modes/`/English data. For live measurement with public data built by
`tools/build-candidate-lexicon.py` (public sources and recorded licence only), the operator stages
that out-of-tree combined directory, sets `HUNMIN_DATA_DIR` for the measured host process, and
removes it afterwards. For tier-F1 tests the setup builds a temporary combined directory from the
repository data minus candidate plus the synthetic fixture at
`libhunmin/tests/fixtures/candidate/candidate/`. Missing, unreadable, malformed or newer data, an
unserved layout, or no composing key makes `prepare`/`refresh` return 0: no popup, no offer record,
composition unchanged (fail-closed).

## 7. Tests, build and live measurement

### 7.1 MSVC build, opt-out detection and flagged-ON CI

Use the workspace MSVC recipe: engine `hunmin_static` from the top-level Visual Studio 2022 x64
Release configure with `HUNMIN_MSVC_STATIC_RUNTIME=ON`, then standalone TSF configure with
`-DHUNMIN_STATIC_LIB=<build>/Release/hunmin_static.lib`. Default configure
(`HUNMIN_OFFER_RECORD=OFF`) must leave the TSF DLL free of offer markers:
`python3 tools/check-offer-optout.py --build-dir <tsf-build> <path>/hunmin-tsf.dll` — the extra DLL
argument is mandatory because the script's glob is top-level only — and scan the engine build
separately; the TIP imports no dynamic VC runtime (`dumpbin /DEPENDENTS`). The flagged configure adds
`-DHUNMIN_OFFER_RECORD=ON`, compiles the shared writer, and its runtime-switch OFF still creates no
directory/key/ring/state. **CI gap (P6):** the nightly `windows-tsf` job configures only OFF; the
implementation/verification must run an explicit second standalone configure/build with
`-DHUNMIN_OFFER_RECORD=ON` and `ctest -L tier-F1` (and add that step to the nightly job) so
`#ifdef` FE25 cases execute; record its wall time. The flagged build is a measurement build, not the
default install payload.

### 7.2 Tier-F1 tests

New GTest cases join the existing `tsf-test` executable/registration (no new `add_test`), using the
staged combined data dir and mock TSF document; FE25 cases compile under `HUNMIN_OFFER_RECORD` like
the existing secure-field test. Cases:

1. `sin3-p2-basic` physical completion: one shown candidate, kind `completion`, no composition
   change/no insert until chosen; margin-suppressed refresh shows nothing; `display_max` override
   shows N rows (engine count vs shown count); exact-typed-word hidden by default (no record), shown
   when `hide_exact=0`.
2. typo correction: kind/cause/position/guard mapping; choosing delivers corrected word once, clears
   layer/composition, records `kept`; P2-unrepresentable classes hit the documented lossy fallback
   with diagnostic counters (not claimed complete).
3. tap (`ChooseSuggestion`), configured `HUNMIN_KEY_CANDIDATE_SELECT` (including a normally-passage
   key if configured), default `select_key=0` leaves Space/Enter/arrows unclaimed; stale `choose` 0
   reclassifies; no test/down double consume.
4. **Test-phase boundaries:** Space/Enter/edit key/declined key processed only by `OnTestKeyDown`
   settles the pending round and hides the popup; no candidate refresh/computation occurs in test
   phase.
5. Hanja coexistence: separate `Active()`/`SuggestActive()`; suggestion does not set `candActive`
   or claim digits/arrows/Enter; Hanja hit while suggestion visible closes/settles suggestion, opens
   Hanja, suspends FE24; Hanja miss closes/settles suggestion, passes key, no suspend left; closing
   Hanja resumes offers; selection key never chooses FE24 while Hanja is open.
6. FE18 Backspace after offer: popup hidden, refresh 0, pending round settles `retyped`/`dismissed`
   from captured final word; FE23 same-document vs different-document context switch through
   `OnSetFocus`/`SettleOldDocumentNotes`/`TrackKeyContext` (context kept vs `candidate_context_clear`);
   focus loss/Deactivate settles explicit unknown; secure field typing creates no key/ring/record and
   secure entry settles pending unknown preserving sd.
7. FE5 syllable commit, TSF interim and `word_cap`: final-word capture before boundary clear,
   `retyped` vs `dismissed`; `th`/`ew`/`ep` equal whole-word/key-count values from P1; choose replaces
   only held span (multi-syllable or empty remainder), document prefix never rewritten; word_cap uses
   the same prefix filter; context ring retained after choose in native and interim.
8. Delivery refusal: absent hwnd/span or failed native edit session → explicit settle `UNKNOWN`
   preserving `sd`, not `kept`; native empty remainder ends composition empty without early-return
   `InsertText`; interim posted drain confirmation before kept.
9. Mode toggle/autoswitch ordering vs pending round (`mode-switched` vs boundary outcome); no round
   stays `pending` across new round/boundary; `backspace-undone` never written.
10. Missing data/unserved layout (`sin3-p2` vs `sin3-p2-basic`) gives no offers/unchanged typing;
    default build has no marker strings; reset procedure deletes key+ring+state; `HUNMIN_OFFER_ENABLED=0`
    creates no file; raw-word scan over the full ring bytes and latency file finds no fixture words.
11. FE25 record integration under flagged build: ring `fe=tsf`, `sf=physical`, layout
    `sin3-p2-basic`, kind/cause/guard/feature fields, positive `lat`, correct `t`/`wt` clock,
    kept/dismissed/retyped outcomes, `dropped_overflow` reported; snapshot sentinel tests for
    `suggestMarginValid`/`Infinite` and engine-vs-shown counts.

Existing engine/record gates remain `engine-candidate-model`, `engine-key-rule`,
`candidate-fixture-check` and `offer-*`. Run tier F1 in both delivery modes where the fixture selects
the mode (`ctest --test-dir <tsf-build> -C Release -L tier-F1`), and the flagged-ON build too (P6).
No new registration is planned; if one is added, measure `tools/ci-time-budget.sh build` first; even
inside the existing registration measure wall time before pushing. Update `symbols.txt` deliberately
when P1 lands.

### 7.3 Live measurement without supplied prompt text

The usability round is passive: the maintainer runs the flagged TSF build with
`HUNMIN_OFFER_ENABLED=1`, the staged public candidate data, and **`sin3-p2-basic` explicitly
configured as the active Hangul layout** (`HUNMIN_TSF_HANGUL_LAYOUT=sin3-p2-basic` or the registry
`hangulLayout` setting) because the default `sin3-p2` is unserved (§4); a smoke step verifies offers
appear and the report names the layout actually used. They type their own normal work for a bounded
session, turn the switch off, and run the count-only reader over
`%LOCALAPPDATA%\hunmin\offer-ring` (plus `--key-log` when enabled):

```sh
python3 tools/offer-record.py --ring "$LOCALAPPDATA/hunmin/offer-ring" \
    --key-log <key-log.jsonl> --out <report-dir>
```

No supplied text is required or requested, and no prompt sheet is used. The mechanism smoke is
separate and uses synthetic fixture words only: tier-F1 `tsf-test`, or
`tools/tsf-devhost-round.py`/`ime-probe` on a staged build with known keys. `tools/tsf-sandbox.ps1`
is the same mechanism smoke when the sandbox feature is healthy on this host; it is not a maintainer
prompt and not a substitute for the installed-build round.

**Latency definitions and numeric reader:** record `lat` is model refresh + snapshot only. TSF also
writes, only when `HUNMIN_TSF_CANDIDATE_LAT=1` and the record build/runtime opt-in is on, a separate
bounded ASCII file `<HUNMIN_TSF_LOG_DIR>/tsf-candidate-lat.log` (or module dir if unset), never
mixed with the existing debug log (which can contain Hanja source text). One line per handled key,
written at the end of the phase that handled it (test-phase feed/boundary or `OnKeyDown`):
`t_us=<u64> total_us=<u64> refresh_us=<u64> record_us=<u64> shown=<0|1> reason=<id>` — no words,
hashes, session ids or key ids; the file stops at 1 MiB with one `cap=1` marker. `total_us` is from
handler entry to return including pending-write flush, key processing, delivery/composition writes,
refresh/snapshot, popup update and offer record write; `refresh_us` is model refresh+snapshot;
`record_us` is the shared writer call. A separate count-only tool `tools/tsf-candidate-latency.py`
(added with implementation, with `--selfcheck`) parses only that strict line format, rejects/ignores
other lines, and reports counts and p50/p90/p95 for `total_us`, `refresh_us`, `record_us`, separately
for shown and non-shown keys with handled-key denominators and per `reason`; it never prints raw
lines. Report `meta.json` records build, public data-set hash, layout actually used, effective
candidate options, opt-in state, limits and the overflow/coverage count.

**Ring bound/cadence (P3):** at ~95 % offer rate and ~5,000 keys/hour, 512 slots hold ~6.5 minutes;
the #461 measurement procedure therefore caps a session at **≤5 minutes of continuous typing**, reads
the ring immediately after stopping, and reports `dropped_overflow` and valid/seen coverage. Any
overflow is reported as coverage loss; longer sessions require the #428/#464 ring/sink/sampling
decision (P3). **Backspaces saved** is an observational proxy: key-log backspace counts across
sessions/segments with and without kept offers are confounded by document/style; prefer a
within-session paired comparison and report the deterministic `ed=1` bound for kept corrections,
with the confounding limits recorded in `meta.json`. No latency/acceptance result is claimed before
the live round.

## 8. Risks, limits and open items

- **P1/P2 prerequisites (blocking FE25):** missing whole-word/key-count accessors and margin contract
  mismatch; `insertion`/end-omission schema gaps; `gm` shared-document mismatch; absent list-level
  suppressed-valid event. No FE25 completeness claim until they land.
- **B11 licence/AI-Hub provenance:** no candidate artifact may be committed, installed or packaged
  until the maintainer rules; live measurement needs a separately staged full-data-plus-candidate
  directory from public sources with recorded licence; no restricted data in reports/tests.
- **#308 policy:** one-candidate default, 250 milli marginal proposal, tap-only acceptance,
  `hide_exact_typed` default, thresholds, accept key and any settings row are provisional/unruled;
  the #339 one-owner priority API remains open.
- **Layout mismatch:** TSF default `sin3-p2` is unserved; measurement configures `sin3-p2-basic`;
  adding `sin3-p2` data is P5; do not change the cross-frontend default silently.
- **Ring capacity/sink:** 512 slots overflow in minutes at ~95 % offer rate; bounded session used
  for #461, shared #428/#464 (P3) owns ring size/sink/sampling; ingest-into-state (P4) open.
- **Interim timing/tap:** interim popup updates after the posted write (timer/next key), none inside
  the key callback for that write; fast tap flushes/refreshes and matches row text before choosing;
  `HunminCandWindow` click delivery on `WS_EX_NOACTIVATE` is unmeasured live; tier-F1 covers the
  seam, not Win32 hit-testing.
- **Personal provider:** no provider/sink wired; MRU/key-frequency/key-recency bits remain clear;
  attaching a provider later needs engine accessors for values beyond binary `recent`.
- **Live latency:** tier-F1 measures logic only; installed-build total/model latency and interaction
  are `[person]`/device measurements pending the live round, plus flagged-ON tier-F1 CI (P6).

## Design review response (2026-12-20)

No disagreement with the validation findings; the previous `candidate_max=1 -> +INFINITY` rationale
and the `t` wording were factual errors and are corrected. Mapping of every item:

| validation item | resolution in this revision |
|---|---|
| 1. Core FE25 accessors + final-word capture | §0 P1, §3.3, §5.2, §5.4: required append-only `candidate_typed_word` and `candidate_typed_key_count` with ABI/core tests, margin header/impl clarification; display fallback rejected; final word captured before every boundary/clear site and used for `th`/`fh`/outcomes |
| 2. FE25 cause/position/gm/suppressed-list gaps | §0 P2, §5.2: required shared FE25 schema/state/validator/fixture/Kotlin/reader changes for `insertion`, `ei == ew` omission, calibration index, `gm` 0x0003 reconciliation and list-level event; lossy fallback explicitly marked incomplete; no FE25-completeness claim |
| 3. TSF flow/key/context integration | §2.1 separate Hanja/suggestion state and Hanja hit/miss; §2.2 precedence; §3.1 no refresh in test phase but settle/hide on every test/down boundary; §3.2 delivery status/refusal, no `ComposeReset`/`commit_word` after choose, interim candidate drain, context-ring preservation; §3.3 exact FE23 call sites (`SettleOldDocumentNotes`, `TrackKeyContext`, both `OnSetFocus`, `DiscardInFlightWord`, `HintBypass`, `Deactivate`) and tests; snapshot sentinel/copy fields; named seams |
| 4. Selected-uncommitted vs merged writer | §5.3: explicit `hunmin_offer_settle(... UNKNOWN ..., sd preserved)` on refusal/focus loss/abandon/session end; kept only after accepted delivery; interim selected-uncommitted until drain; Deactivate/secure ordering; `backspace-undone` stated unreachable with test |
| 5. Show-count parameterisation + margin rationale | §4: TSF `display_max` parameter (1..8, default 1), engine count vs shown count, env override names/read timing, `hide_exact_typed` surfaced to #308; corrected pre-truncation margin facts and P1 header/impl contract; effective options in report `meta.json` |
| 6. Live measurement/verification procedure | §6 full-data-minus-candidate + candidate staging; §7.1 flagged-ON configure/CI step and opt-out scan args; §7.2 expanded test list (test-phase boundaries, Hanja hit/miss, ring retention, refusal, FE23, clock/sentinel, raw-word/reset scan); §7.3 explicit `sin3-p2-basic` config, latency log format/reader/total-handler vs model definition, ≤5 min ring bound with overflow report, backspaces-saved proxy limits; §5.1 reset/opt-in procedure; P3/P5/P6 |
| Non-blocking items | `t` corrected to shared-origin `hunmin_session_now_ms()`; exact-typed-word policy added; env vars named/validated; snapshot sentinels defined; `mv` cap diagnostic; recent/MRU provider limit; reset/secure order tests; numeric latency tool spec; p95 added; proxy limits; `DESIGN-CANDIDATE-MODEL` corrections listed as P2 shared prerequisites (not edited here) |
