# DESIGN-TSF-CANDIDATE — TSF physical-keyboard candidate suggestions (FE24, FE25, #461)

Status: **design at revision 3 for issue #461, implemented (FE24/FE25 TSF); the shared prerequisites (`PREREQ-core-fe25-accessors`, `PREREQ-fe25-schema`, shared display options, timestamped writer API, offer→suggestion rename) merged in master at 372cf4f / #467. The shared #468 ingest sink/personal-provider contracts merged in master #474 and their TSF production wiring (bind/sync, layer attach, layout prepare/live-key, ingest triggers, base `mv`) landed in the 2026-12-22 #468 frontend wiring branch; open gates: ring cadence (#428/#464), nightly flagged-ON tier-F1 CI (`PREREQ-flagged-tier-f1`), and live/device measurement; the AI Hub part of B11 was resolved by the maintainer ruling of 2026-12-21 (`docs/DESIGN-CANDIDATE-MODEL.md` §4.1: derived candidate data distributable with source attribution, raw originals not); the derived artifact is committed under `libhunmin/data/candidate/` (`docs/IMPLEMENTATION-456.md`), serving physical `sin3-p2` (the TSF default) and `sin3-p2-basic`, and on-screen `dubeolsik`.** No requirement text or ruling is changed here. Designs the Windows TSF half of FE24 (shared candidate model for word completion and typo correction, presented by every frontend) and its FE25 record production (`docs/SPEC-FRONTEND.md`). Engine model/API: `docs/DESIGN-CANDIDATE-MODEL.md` (#456); record schema/writer/ring/opt-in: `docs/DESIGN-SUGGESTION-RECORD.md` (#428); TSF seams: `frontends/tsf/src/tsf.h`.

**#482 phase 2A update:** the shared shown mapping, relative-shown-softmax-v2 confidence (including single shown), margin trial default alignment, Latin ON candidates, user-dictionary read path and FE25 v2 record fields are implemented per `docs/DESIGN-AUTOSWITCH-CANDIDATES.md` revision 6 and recorded in `docs/IMPLEMENTATION-482.md`; where this #461 record names earlier provisional defaults (margin, confidence below two rows), the #482 record/design supersedes them. **#308 update (2026-12-25):** configurable candidate selection keys (`docs/DESIGN-CANDIDATE-MODEL.md` §2.7) supersede the trial digit selection and the `candidate_select_key=0` default: defaults are F1 (displayed rank 0) and F2 (rank 1), other ranks unbound unless configured, `candidate_digit_select` is removed; under resolved decision 3 A #308 persists `CandidateSelectKeys` via the config action, while #498/FE26 owns the full settings-surface rows on both TSF surfaces integrating that option without duplicate definitions. The provisional rows below are retained as history where they name the earlier policy.

Ids at first use: FE2 = one key rule in the engine; FE3 = no frontend word buffer; FE4 = one delivery
per word at a boundary; FE5 = commit unit (`word` or `syllable`); FE14 = data terms travel with the
data; FE15 = append-only ABI; FE17 = the five settings rows; FE18 = Backspace edits the composing
word; FE21 = Hanja selection converts its span; FE23 = focus changes preserve each editor's working
state, no note crosses documents, and unfocused keys pass through untouched; FE24 = shared
candidate model; FE25 = shared suggestion record; TSF9 = candidate window and key; TSF11 = interim Hanja
candidate is one character; TSF13 = one data directory wins; TSF19 = secure field never composes.

## 0. Shared prerequisites (separate owning tasks; not worked around here)

The first two blocking shared prerequisites (`PREREQ-core-fe25-accessors` and
`PREREQ-fe25-schema`), the shared display options, the timestamped writer API and the
offer→suggestion rename merged in master at 372cf4f (#467); the #461 implementation consumes them
and runs the `th`/`ew`/`ep`/outcome-dependent FE25 tests under the flagged build. The remaining
dependencies below (`PREREQ-ring-cadence`, `PREREQ-ingest-provider`,
`PREREQ-flagged-tier-f1`) stay open and are not worked around here;
`PREREQ-sin3-p2-data` is resolved by the committed artifact.

- **PREREQ-core-fe25-accessors — Core FE25 accessors (merged #467):** add append-only
  `const char *hunmin_buffered_preedit_candidate_typed_word(const hunmin_buffered_preedit *l)` and
  `int hunmin_buffered_preedit_candidate_typed_key_count(const hunmin_buffered_preedit *l)` (current
  word canonical key count). **Normal form is pinned:** the string accessor returns the engine
  commitment normal form (NFD conjoining jamo) exactly as `candidate_text` does, including delivered
  `client_prefix` plus held text; TSF calls `hunmin_text_precompose` exactly once and uses that
  precomposed UTF-8 for display, `th`/`fh` hashing payloads and the hide-exact comparison. The shared
  core task adds fixture vectors for `typed_word`/`th`/`fh` bytes and precompose parity, updates
  `hunmin.h`, `candidate.c`, `libhunmin/tests/abi/symbols.txt` (deliberate FE15 acceptance), and tests
  FE5 syllable-commit, interim `take_word` and `word_cap`; the layer-display fallback corrupts `th`
  and `retyped`/`dismissed` and is rejected. It also clarifies the `candidate_margin` header/impl
  contract: merged `candidate.c` computes margin over the ranked live list **before** `candidate_max`
  truncation and applies margin suppression before truncation, while `hunmin.h` says "current list
  (+INFINITY for one candidate)"; make header and implementation agree while keeping the
  pre-truncation runner-up semantics TSF relies on (see §4). `PREREQ-core-fe25-accessors` and
  `PREREQ-ingest-provider` core changes keep Android/JNI tests pinned.
- **PREREQ-fe25-schema — FE25 schema/enum/interface changes (merged #467):** add the
  missing `insertion` cause to the FE25 enum across `suggestion_schema.c/.h`, `tools/suggestion_schema.py`,
  Kotlin `SuggestionRecordWriter` (and Android tests), `tests/suggestion/vector.json`, reader and docs; resolve
  the state-calibration cause index (`surface*20+kind*10+cause` currently has ten cause slots; an
  eleventh needs an explicit schema/index decision or state schema bump). Allow `ei == ew` for
  `cause=omission` (end-of-word omitted intended key) **together with the derived `ep` rule**: for
  `cause=omission`, `eu=key`, `ew>0`, `ei <= ew`, and `ep` treats `ei >= ew-1 && ei > 0` as `late`
  (or an equivalent explicit rule), updating C `derived_ep`, Python `_derived_ep`, Kotlin
  writer/validator, reader, docs and fixtures together so an end-of-word omission is `late`, not
  `middle` (or obtain a ruling on the lossy fallback). Reconcile `gm`: merged writer allows
  `gm & 0x0003` (bit 0 distance-0-first, bit 1 suppress-when-valid) and the TSF mapping matches it,
  while `DESIGN-CANDIDATE-MODEL.md` §6.2 says raw engine bits 1/2/4; correct the shared document/
  interface deliberately. Reconcile the list-level suppressed-valid event promised in
  `DESIGN-CANDIDATE-MODEL.md` §6.2 with the merged writer, which has no entry point. This task has
  cross-frontend impact (Kotlin writer/Android tests, fixture vectors, reader and state calibration
  index), all named above. The merged schema now carries `insertion`, end-of-word omission/doubling
  and the derived `ep` rule; TSF records are FE25-complete for the engine's radius-1 classes, with
  the lossy `cause=unknown, eu=none` fallback and diagnostic counter only for an out-of-range
  position that the schema still cannot represent.
- **PREREQ-ring-cadence — Ring/sink cadence (owner #428/#464, shared):** the merged schema-2 1024-slot ring and TSF's
  boundary-only/no-timer shape hold only minutes at the measured ~95 % suggestion rate (§5.5). TSF
  measurement uses a bounded session (§7.3); ring resize, boundary ingest sink or record-sampling
  policy is an open #428/#464 decision, not duplicated in TSF.
- **PREREQ-ingest-provider — Ingest sink/personal provider (owner #428/#456, shared):** TSF writes the ring but does not
  wire `hunmin_suggestion_frontend_set_sink` or `candidate_set_personal_state`; FE25's ingest-into-state
  requirement remains open at the shared layer, tracked as this dependency.
- **PREREQ-sin3-p2-data — Resolved (2026-12-21):** the committed artifact adds
  `keys-sin3-p2.bin`, `error-physical-sin3-p2.json` and both ranking profiles for
  `sin3-p2` alongside `sin3-p2-basic` and on-screen `dubeolsik`; its correction seed is
  provisional-inherited from `sin3-p2-basic` because all derived key sequences match
  (recorded in `ranking.json`/`meta.json`; `docs/IMPLEMENTATION-456.md`). #461 live
  measurement may still configure `sin3-p2-basic` explicitly for comparability with
  earlier rounds; `sin3-p2` is now served for the maintainer's daily TSF trial.
- **PREREQ-flagged-tier-f1 — Flagged-ON tier-F1 run:** the nightly `windows-tsf` job currently configures
  `HUNMIN_SUGGESTION_RECORD=OFF`. Add/run an explicit second configure/build with
  `-DHUNMIN_SUGGESTION_RECORD=ON` and `ctest -L tier-F1` so the `#ifdef` FE25 cases are actually exercised
  (§7.1); this is a CI/implementation-task change.

## 1. Choices at a glance

| area | choice | alternative and why not |
|---|---|---|
| surface | existing `HunminCandWindow` owned by one flow in `candidates.cpp`, with separate Hanja and suggestion state (`Active()` remains Hanja-only) | sharing `candActive_`/`EatsListKey` makes the suggestion claim Enter/arrows/digits and makes the Hanja key close the suggestion instead of opening Hanja |
| refresh | once per consumed key **after delivery settles**: native after `process_key`+`Consumed`; interim inside `InterimWrite` after `TakeFinishedWord`; no refresh/computation in `OnTestKeyDown` | refresh before the interim drain uses a stale `client_prefix`; refusing to settle in test-phase boundary paths leaves pending rounds on default-sink hosts |
| choose | `candidate_choose` first, then `Delivery::ApplyChosenCandidate` returning a three-state `CandidateDeliveryResult` (accepted-now / queued / refused), replacing the held span (including empty) **without** `ComposeReset`/`commit_word` | reset after choose wipes the context ring `candidate_choose` updated; a two-state accepted/refused signature cannot express deferred interim acceptance and would settle `kept` before the posted drain confirms it |
| policy | engine options including the shared display options (`candidate_shown_max` default 2 as the #308 trial provisional default, not a ruling, 1..8; `candidate_show_exact` default 0, i.e. hide exact typed entry); engine `candidate_max` kept at 5 (or `max(5, display_max)` up to 8); provisional 250 milli margin; configurable selection keys (§2.7: default F1/F2 for displayed ranks 0/1, other ranks unbound unless configured) plus legacy cursor option; never auto-apply | hardcoded one-row display needs code changes for a #308 N>1 ruling; showing the exact typed word records a suggestion for unchanged text; margin does not require `candidate_max>=2` in merged `candidate.c` (pre-truncation margin) |
| record | shared C writer via `suggestion_hook` under `HUNMIN_SUGGESTION_RECORD`; TSF supplies fields/times and settles every round with explicit settle calls where `kept` is not intended | relying on `round_boundary(NULL)`/`session_end` marks selected pending `kept`; a TSF-local record duplicates #428 |
| data | candidate files in a staged copy of full `libhunmin/data`; when the committed `candidate/` artifact is present it is staged with its `LICENSE.md`/`meta.json` attribution, tests still run against the synthetic fixture; missing data fails closed | layouts+compose alone omits Hanja/autoswitch data; raw AI Hub originals stay out, derived candidate data with source attribution is distributable (maintainer ruling 2026-12-21, `docs/DESIGN-CANDIDATE-MODEL.md` §4.1) |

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
  `HUNMIN_KEY_CANDIDATE_SELECT` match for a configured selection binding (`HUNMIN_KEY_F1`..`F12`
  named keys or a configured printable key; §2.7). With the default bindings F1/F2 it claims
  only those function keys while the list is open/current and their displayed rank exists.
  It never claims arrows, Enter or Esc; a digit or Space is claimed only when the user
  explicitly configures it as a selection binding (ruling B, §2.7) while the list is
  open/current and its bound rank exists. Opening either kind closes the other; only one popup instance exists.
  The popup never changes composition text, never sets the FE21 conversion override, and never takes
  focus.
- `HunminTsfSnapshot` gains: `suggestActive`, `suggestEngineCount`, `suggestShownCount`,
  `suggestText` (UTF-8, precomposed, copied immediately after refresh), `suggestKind`,
  `suggestCause`, `suggestMarginValid`, `suggestMarginInfinite`, `suggestMarginMilli` (finite value
  only when valid; `INFINITY` represented by the separate flag, `NAN` by valid=false),
  `suggestOid`, `suggestRecorded`.

A mouse tap on the suggestion row is the provisional acceptance gesture. `HunminCandWindow` gains an
opt-in row-click path (window-proc subclass with `SS_NOTIFY`, tracked row geometry, click row 0)
reporting to the flow;
the flow retains/AddRefs the live `ITfContext` used for the suggestion. On click,
`ChooseSuggestion` first flushes pending document writes, refreshes/snapshots, and matches the
clicked row text to the current suggested candidate; a stale row is a no-op. Hanja mouse selection is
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
- Key order: language key, mode toggle, configured Hanja key; **while Hanja is active, Hanja
  `ListKey`/`EatsListKey` routing precedes the shared classifier** — Hanja list keys (digits,
  arrows, pages, Enter, Esc) go to `ListKey` in both test and down phases and are never fed to the
  engine, preserving the existing Hanja tests; otherwise the shared classifier handles FE24
  selection/list keys, then English passthrough, keys of passage, feed. FE24 never claims the Hanja
  key: the Hanja binding is checked first and the engine selection binding matches only
  `HUNMIN_KEY_TEXT` events while Hanja is not active (suspend also blocks it).
- TSF fills `hunmin_key_event` (`base`, `shift`, `mods`, `id`, `candidates_open`), true while the
  surface shows a current FE24 list (or the Hanja list). The classifier returns
  `HUNMIN_KEY_CANDIDATE_SELECT` only when the FE24 list is current, not suspended and a
  displayed-rank binding or legacy cursor binding matches (§2.7). Default bindings F1/F2 claim
  only their displayed ranks; without an explicit digit/Space binding Space stays boundary and
  digits keep normal typing/boundary meaning, while an explicitly configured digit/Space
  selects its bound rank only while the list is open/current/displayed; Enter/arrows stay host keys. If only FE24 owns the surface and the
  classifier answers `HUNMIN_KEY_CANDIDATE` for a navigation key, TSF does not consume it: it closes
  the suggestion, reclassifies with `candidates_open=0`, and obeys the boundary/feed answer (FE2).
  On `HUNMIN_KEY_CANDIDATE_SELECT` TSF calls `candidate_choose` on highlighted row 0 (or the clicked
  row); on stale `0` it reclassifies the key. `OnTestKeyDown` and `OnKeyDown` share one
  classification predicate so no key is consumed twice. Hanja suspend makes a stale FE24 list
  impossible to route `HUNMIN_KEY_CANDIDATE_SELECT`; while Hanja is active, Hanja `ListKey` routing
  is checked before the classifier so Hanja digits/arrows select Hanja candidates and
  selection bindings (including the legacy `candidate_select_key` cursor option) cannot fire on them.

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
  complete delivered syllables; `choose` returns only the remainder after `client_prefix` plus the
  FE24 2026-12-27 one-ASCII-space delivery suffix (delivered text only; FE25 selection settlement
  passes a NULL final word and never parses the delivered string).
- **Interim:** `process_key` → `InsertText` for `out.commit` if any → `Consumed(pic)` posts
  `InterimWrite`. `InterimWrite` calls `TakeFinishedWord` (invalidating candidates via `take_word`),
  rewrites the in-flight span, then calls `TsfCore::OnDeliverySettled(nullptr)` (shell uses
  `lastCtx_`/caret) to refresh and update the popup. Refreshing before that drain uses a stale
  `client_prefix`. The timer/`FlushPending` path checks focus/context (`TsfCore::DeliveryHasFocus`)
  before writing or refreshing. A temporary focus loss (null focused document / keystroke focus
  loss) parks the pending interim operation (`DeliveryFocusIsTemporaryLoss()` → no timer run); the
  returned document's `OnSetFocus`/`ApplyContextChange` re-arms it with `Delivery::ResumePending`,
  directly covered by the tier-F1 tests that drop `ITfThreadMgr::GetFocus` to null and call
  `FlushPendingDocWrites()` without any `OnSetFocus` callback, then restore focus and flush. A
  genuine different-context focus move without a callback runs `OnDeliveryFocusLost`, which fetches
  the new document and switches to it instead of discarding the old document's state. `ResolveControl`
  refuses a cached destroyed control rather than re-resolving `GetFocus()` to an unrelated window. A
  document/context transition (`ApplyContextChange`) parks the active document's `DocState` (layer,
  BackSpace snapshot stack, candidate flow, composition, notes, `hangulMode` and `DeliveryState` in
  `DocState`/`Delivery::SaveState`) under its `ITfDocumentMgr`; a new document gets fresh isolated
  state, and returning loads the parked `DocState` and republishes it. Explicit teardown
  (`Deactivate`, secure bypass, config apply, `OnUninitDocumentMgr`) still discards/settles as
  before. `ApplyConfigStore` settles pending rounds as `mode-switched` **before** silently dropping
  any queued interim candidate drain (`DropPendingCandidateDrain`), ends the active composition and
  clears active delivery state before rebuilding the layer. `Deactivate` cancels/drops pending
  delivery and rejects a queued candidate drain as `UNKNOWN` preserving `sd` before shutting down
  the shared suggestion session; `DiscardInFlightWord`'s `Delivery::DiscardPendingState` remains
  the explicit cleanup path (pending timers, `pendingReplacement_`, `pendingDeadCopy_`, candidate
  drain fields, span `preStart_`/`preLen_` and `interimHwnd_`). A same-document view switch keeps
  the document's layer/ring/fused-copy note and cancels the old control's pending operations as
  before. The per-document snapshot also carries the candidate object's parked mixed state:
  `Candidates::ParkForInactive` hides windows and parks pending mixed work without settling,
  invalidating or clearing the candidate view/round, and `ResumeFromInactive` re-enables it on
  return. `DocState` also carries the document's legacy/host-class mode and delivery state
  (swapped with the active flow in `ExchangeActiveDoc`); `HunminCandidates::SaveLegacyState`/
  `RestoreLegacyState` swap the shared legacy Hanja list/session so parked teardown cannot clear
  the active document's list, and a temporarily unfocused candidate flow keeps its snapshot across
  exchanges until `ResumeFromInactive` actually unparks on focus return. `Close()` cancels the
  process-global legacy list/session even without an allocated conversion, so config reset clears
  legacy state before retained-document disposal and cannot re-capture stale prefix/list state.
  `DeliveryState` also carries the pending write's #509 restore-only bit with
  that write (no service-global flag), so a consumed BackSpace parked across a
  document switch keeps its own settlement bit and the next document's
  settlement cannot consume it. Retention-cap eviction is implicit teardown:
  the evicted document's parked composition is ended empty and its word
  discarded instead of being committed into a possibly-dead context, while its
  open FE25 round settles `UNKNOWN`. `HunminCandidates` drops its cached
  suggestion context (`suggestPic_`) on park and context change and revalidates
  it against `LastCtx()` on refresh, window update and choose. The interim
  write timer is instance-owned (a per-delivery message-only window), not a
  process-global writer pointer and thread timer id.
- **`word_cap` half-flush:** `process_key` returns the flushed half as `out.commit`; the layer
  records it in `client_prefix` and clears the context ring. TSF delivers it, refreshes after
  delivery settles; `choose` replaces only the remaining held span; if nothing is held refresh
  returns 0 and the popup hides.
- **Boundary paths (both phases):** `OnTestKeyDown` `IsKeyOfPassage` → `BoundaryFlush` (Space, Enter,
  arrows/edit keys); `OnTestKeyDown` declined feed → `FeedEngineKey`; `OnKeyDown`
  `BoundaryFlush`/`DrainAndPass`/`ApplyModeToggle`/`ToggleModeCore`/`ApplyLanguageKeyPress`/
  `HintBypass`; Hanja `Toggle`. At every word boundary the order is: capture the whole typed word →
  hide the suggestion and settle the pending round from that final word (`dismissed`/`retyped`) →
  deliver the boundary word → only then `ApplyJudgement`/auto-switch or the mode action. No refresh
  runs on a declined key/boundary. A manual mode switch before any clear boundary outcome settles
  `mode-switched` (5.3).
- On every next key that changes the composing word, TSF captures the new whole typed word (after
  refresh or before processing) and settles the previous pending round with it; hidden/abstained
  refreshes (margin, FE18, no data, Hanja) still settle the pending round.

Seams added: `TsfCore::OnDeliverySettled(ITfContext *pic)`,
`TsfCore::OnCandidateDrainResult(bool accepted, uint64_t seq)`,
`TsfCore::ApplyCandidateText(ITfContext *pic, const std::wstring &text)` and
`Delivery::ApplyChosenCandidate(ITfContext *pic, const std::wstring &text, uint64_t seq,
CandidateDeliveryResult *result)` (three states `accepted-now` / `queued` / `refused`).

### 3.2 Choosing, delivery status and context-ring preservation

Exact order and failure handling (stale `choose` must not mutate/settle an unrelated round):

1. Copy index/text and the chosen round's seq. Call
   `hunmin_buffered_preedit_candidate_choose(layer, index, &out)` **first** (it updates the engine
   context ring with the chosen word).
2. If `choose` returns `0` (stale/out-of-range/ineligible): do **not** call
   `hunmin_suggestion_select`, do not write or settle any round, do not deliver; hide the stale
   suggestion, log a numeric stale counter, and reclassify the key or leave the pending round to
   the normal boundary/next-refresh settlement path. Test that a stale choose leaves the ring/round
   untouched.
3. If `choose` succeeds: call `hunmin_suggestion_select(session, chosen_seq, sd_ms)` with the selection
   timing; if `select` reports stale/nonzero (record overwritten/ingested), still deliver the chosen
   text the user asked for, log `record_stale_select`, and do **not** settle an unrelated seq; if
   `select` returns `0`, proceed with the outcome below.
4. Deliver `out.commit` (which includes the FE24 2026-12-27 one-ASCII-space delivery suffix)
   through `Delivery::ApplyChosenCandidate(pic, text, &CandidateDeliveryResult)` with a three-state
   contract; the FE25 `round_boundary` call for the selected round passes a NULL final word (no
   frontend parses or strips the delivery space):
   - **accepted-now** (native edit session succeeded): call `round_boundary(NULL)` for the selected
     round (kept with `sd` and `dt`, no `fh`).
   - **queued** (interim posted candidate drain): keep the selected round pending
     (selected-uncommitted, `sd` preserved); do not call `round_boundary`/kept yet. On
     `TsfCore::OnCandidateDrainResult(true, seq)` call `round_boundary`/kept at that drain boundary;
     on `refused` call `hunmin_suggestion_settle(session, seq, HUNMIN_SUGGESTION_OUTCOME_UNKNOWN, dt_ms,
     sd_ms, NULL)`. Focus loss/context switch/Deactivate cancel the posted drain before it can write
     the old span and settle explicit `UNKNOWN` preserving `sd`. If the selection record write failed
     (`select` nonzero), the queued drain carries seq 0 and no row is selected; a refusal/abandon
     still settles the original pending round's rows explicit `UNKNOWN` instead of dropping tracking
     with the round left pending (no unrelated seq is settled).
   - **refused** (absent hwnd/span or failed native edit session): explicit
     `hunmin_suggestion_settle(session, seq, HUNMIN_SUGGESTION_OUTCOME_UNKNOWN, dt_ms, sd_ms, NULL)` preserving
     `sd`; never `round_boundary(NULL)`/`session_end` for a refusal.
5. Native with a live composition: end the composition with `text` using a status-returning edit
   session (`CompositionEndWithStatus`); empty `text` ends the composition empty, clearing the held
   preedit. Without a composition, flush-insert a non-empty `text` through a status-returning session
   and report accepted-now/refused from the session result; empty with nothing held is accepted-now
   cleanup. Do **not** use the early-returning `InsertText` path for candidate replacement.
6. Interim: queue a posted **candidate drain** distinct from `InterimDrain`, storing replacement text
   plus a has-replacement flag (empty is valid). It replaces the in-flight span with `text` (empty
   removes the span) and completes with accepted only if `ResolveControl` finds the control and the
   span replacement succeeded; absent hwnd/span is refused. It is drained at the next key entry's
   `FlushPendingDocWrites()` before classifying that key, or by the timer; the result is delivered
   through `OnCandidateDrainResult`.
7. Neither path calls `ComposeReset`/`commit_word` after a successful `candidate_choose`: the engine
   already cleared the word and engine state and added the chosen word to the context ring. Audit
   `OnCompositionTerminated`'s `endingSelf_` branch: add an `endingForCandidate_` flag so our own
   candidate-ending composition does not call `ComposeReset` (which clears the ring); ordinary
   boundary ends keep their existing reset. The ordinary `InterimDrain` boundary path is separate
   from and must not be entered by `ApplyChosenCandidate`.

FE1 holds because TSF applies `hunmin_text_precompose` to the engine's normal-form candidate text.
A context-ring retention test covers native and interim: choose `A`, then a new word whose
suggestion reflects `A` as previous context.

### 3.3 Invalidation, final-word capture and FE23 call sites

> **Backspace clauses superseded 2026-12-26 (issue #509):** the Backspace
> `keys_unreliable`/`keys_bad` invalidation and abstain clauses in this section
> (and the related Stage-5/7.2 Backspace expectations below) are the pre-#509
> rule, retained as measurement history. Current mechanism is
> `docs/DESIGN-BACKSPACE-SNAPSHOT.md`; requirement is
> `docs/SPEC-FRONTEND.md#§FE18` (2026-12-26 amendment).

The engine invalidates on `process_key`, `commit_word`, `take_word`, `reset`, `external_text`,
language/layout change, `candidate_context_clear`, `candidate_suspend`, personal/option changes, and
Backspace (`keys_unreliable`, FE18 — pre-#509 rule; superseded 2026-12-26 by `docs/DESIGN-BACKSPACE-SNAPSHOT.md`). TSF closes the suggestion and settles the pending round when
the layer resets or the word ends. **Final-word capture** uses
`hunmin_buffered_preedit_candidate_typed_word(layer)` (PREREQ-core-fe25-accessors) precomposed, captured **before**
`BoundaryFlush`/`InsertBufferedWord`/`commit_word`/`take_word`/`ComposeReset`/`DiscardInFlightWord`/
`ToggleModeCore`/`OnSetFocus` clears layer state; it is passed to `round_boundary` for
`dismissed`/`retyped` and is never rebuilt from the display. If no word is observable (abandoned
focus loss, purge), outcome is explicit unknown (below).

FE23 exact call sites (a same-document context transition still calls
`Delivery::DiscardPendingState()` before updating `lastCtx_`; a different document parks/restores
per-document `DocState` instead of settling, while the same-document branch keeps layer/ring/notes):

- `CTextService::SettleOldDocumentNotes(pic)` / `TrackKeyContext(pic)` (`keydispatch.cpp`) call
  `ApplyContextChange(pic)`. Same-document context changes keep the layer, context ring and
  fused-copy note, close/settle the suggestion from the captured final word, cancel the old view's
  pending interim operations, and detach the old composition preserving the ring. A different
  `ITfDocumentMgr` calls `SwitchDocumentContext(pic)`: the active document's fields (layer,
  candidate flow, composition/context/compText, conversion display, fused/paste notes,
  `hangulMode`, saved `DeliveryState`) are parked in a `DocState` keyed by the old document manager
  with `cand_->ParkForInactive()`, and the new document's retained `DocState` is loaded or a fresh
  one is built (`BuildLayer`, fresh candidate flow, fresh delivery state). The old document's
  candidate round/context ring/snapshots stay with it; the new document cannot see them, and
  returning restores them (`LoadDocState` + `cand_->ResumeFromInactive`).
- `CTextService::OnSetFocus(ITfDocumentMgr *pdmFocus, pdmPrevFocus)` (`tsf.cpp`): null `pdmFocus`
  (temporary window/app switch) is a no-op that preserves the active document's state; non-null
  focus goes through `ApplyContextChange` (artificial different-document switch parks/restores,
  same-document keeps layer/ring/notes). Unfocused TSF key pass-through is enforced by
  `HasEditContextFocus`: both key phases pass unclaimed, feed nothing and start no composition.
- `CTextService::OnSetFocus(BOOL fFocus)` (`tsf.cpp`): keystroke focus loss/return only toggles
  `keyFocus_` (return calls `ResumePending`); it does not discard the same editor's layer,
  snapshot history, composition, candidate flow or notes.
- `CTextService::OnUninitDocumentMgr` disposes an active or retained `DocState` for a destroyed
  document; `ApplyConfigStore` ends active composition/pending delivery and disposes retained
  states as explicit teardown boundaries; `Deactivate` disposes active then retained state and
  cancels pending delivery before the shared suggestion session shuts down.
- `CTextService::OnDeliveryFocusLost` (`keydispatch.cpp`) handles a focus move detected by the
  posted-delivery guard without an `OnSetFocus` callback by switching to the focused document
  (parking the old one); only with no focused context does it fall back to `DiscardInFlightWord`.
- `HintBypass` (`keydispatch.cpp`): call `hunmin_suggestion_frontend_set_secure(1)` first (the hook
  settles pending `UNKNOWN` preserving `sd` and suppresses); then hide/close the suggestion
  presentation **without re-settling or overwriting** the record, then `PurgeHintComposition`.
- `Deactivate` (`tsf.cpp`): reorder to close the suggestion and explicitly settle pending
  (`UNKNOWN`) **before** `hunmin_suggestion_frontend_shutdown()`.
- `ApplyConfigStore`/`ToggleModeCore`/`OnCompositionTerminated` (including a host-driven mid-word
  termination): close/settle before the boundary or recovery. A manual mode switch before a clear
  boundary outcome settles pending rounds explicitly `MODE_SWITCHED` (5.3), then drops any queued
  interim candidate drain silently; if a boundary word outcome is observed, settle
  `dismissed`/`retyped` first.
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
| engine selection bindings (§2.7) | `candidate_select_key_0`/`_1` = F1/F2, ranks 2..7 unbound; legacy `candidate_select_key`/`_shift` 0/0 | same | default F1/F2 select displayed ranks 0/1 while open; other ranks unbound; legacy cursor unset (deprecated internal/test compat, no UI row per resolved decision 2); no default digit/Space binding, explicit digit/Space allowed when configured per ruling B |
| shared `candidate_shown_max` (TSF env `HUNMIN_TSF_CANDIDATE_DISPLAY_MAX`) | 2 (trial) | **2** (1..8) | #308 trial provisional default, not a ruling: shown = min(shown_max, engine count, 8); #308 can change 1..N by parameter, no code change |
| shared `candidate_show_exact` (TSF env `HUNMIN_TSF_CANDIDATE_HIDE_EXACT`=1 maps to 0) | 0 | **0** (exact typed entry hidden) | shared display mapping (§11.2 of DESIGN-CANDIDATE-MODEL): skip entries carrying `DIST0_FIRST_ENTRY`, then take the first `candidate_shown_max` remaining entries; the hidden exact entry writes no suggestion record. With `display_max>1` this shows lower completions/corrections instead of dropping them (the earlier whole-round-hide consequence is superseded by the merged shared display mapping, recorded for #308) |

**Margin contract correction:** merged `candidate.c` computes `margin` from the sorted live list
before `max_n` truncation and suppresses before truncation, so `candidate_max=1` does **not** force
`+INFINITY` when another live candidate exists; the `hunmin.h` comment now agrees with that
(PREREQ-core-fe25-accessors merged #467). TSF relies on the engine's margin suppression
(`candidate_min_margin_milli`), not a second frontend threshold, and treats `suggestMarginValid` /
`suggestMarginInfinite` per snapshot. The 250 milli-score (0.25 score unit) threshold has no measured
basis in #456 and is explicitly provisional; the effective options are recorded in the live report
`meta.json`.

TSF calls `candidate_prepare` once in `RebuildLayer` off the key path (shared per context). The
provisional acceptance gesture is tap/click on the shown row (2.1). The configurable
selection-key contract is `docs/DESIGN-CANDIDATE-MODEL.md` §2.7; under decision 3 A TSF
persists `CandidateSelectKeys` (canonical 8-slot list, default `F1,F2,,,,,,`) through the
#308 config action, while #498/FE26 owns its full settings-surface rows on both TSF
surfaces (key capture/dependency rows); TSF also maps `VK_F1`..`VK_F12` to named key ids; it adds no key table and no digit-selection option, while explicit digit/Space bindings are accepted as ordinary configured selection bindings per ruling B (§2.7). The legacy cursor option/TSF env remains deprecated internal/test compatibility only (resolved decision 2), with no user-facing row. Nothing
auto-applies on Space, Enter, timeout, refresh or boundary. Declining
is typing on, a boundary, opening Hanja, or a mode switch; typed text is unchanged. The exact
typed-word display (hide vs show) is surfaced to #308 through the shared `candidate_show_exact`
(default 0); the hidden exact entry (`DIST0_FIRST_ENTRY`) is skipped before taking
`candidate_shown_max` rows; the trial default `display_max=2` therefore shows two rows; this
shared mapping consequence and the `guard_dist0`/`suppress_valid` effect are recorded for
#308.

**Provisional relative-confidence display (#308 trial, not a ruling):** when at least two
rows are shown, each TSF suggestion row appends ` NN%` after the candidate text, computed
from the shown rows' engine scores with the shared formula in
`docs/DESIGN-CANDIDATE-MODEL.md` §11.2 (`frontends/common/candidate/candidate_confidence.h`:
FE25 `sc = round_half_away_from_zero(score*1e6)`, stable softmax over shown `sc`, percentage
rounded half away from zero and clamped 0..100). It is relative among the shown rows,
uncalibrated and presentation-only: no ranking/guard/outcome or row-click matching changes
(click matching still compares the bare candidate word), and fewer than two shown rows
show no percentage (`suggestConfidencePct` is -1). `HunminCandWindow` measures the full
line including the suffix, so popup width follows it. The FE25 record schema is unchanged
and still stores per-candidate `sc`; `tools/suggestion-record.py` derives `confidence_stats`
from the recorded `sc` (count-only report/meta, no raw text).

For measurement only, process environment variables (read in `RebuildLayer`; env-first over the
provisional constants; invalid values logged and fall back; never written to registry/settings) are:
`HUNMIN_TSF_CANDIDATE_DISPLAY_MAX` (1..8), `HUNMIN_TSF_CANDIDATE_MIN_MARGIN_MILLI` (>=0),
`HUNMIN_TSF_CANDIDATE_SELECT_KEY` (0 or US base 0..0x7F; deprecated internal/test-only compatibility
per resolved decision 2, never user settings), `HUNMIN_TSF_CANDIDATE_SELECT_SHIFT` (0/1),
`HUNMIN_TSF_CANDIDATE_GUARD_SUPPRESS_VALID` (0/1), `HUNMIN_TSF_CANDIDATE_HIDE_EXACT` (0/1). The env
default for `HUNMIN_TSF_CANDIDATE_DISPLAY_MAX` is 2 (the #308 trial provisional default, not a
ruling); relative-confidence display follows the trial formula below. Layout
scope fails closed: the served physical pairs are `(physical, sin3-p2)` and
`(physical, sin3-p2-basic)`, and TSF's stored layout default `sin3-p2` is now served; an unserved
layout yields no suggestions. **Product state:** with the committed artifact installed, an
unmodified TSF install has candidate data for its default `sin3-p2` layout (previously absent until
`PREREQ-sin3-p2-data`); the trial default shows two candidates with relative confidence and #308 is
still open. Open for #308:
show trigger, count (1..N), absolute/margin thresholds, accept key, exact-typed-word display,
separate completion/correction thresholds and dismiss gesture; selection keys and their persistence/config actions are defined in `docs/DESIGN-CANDIDATE-MODEL.md` §2.7 (#308), with full settings-surface rows owned by #498/FE26 (decision 3 A).

## 5. FE25 record integration

### 5.1 Shared writer, opt-in/reset procedure and secure/Deactivate order

Under `HUNMIN_SUGGESTION_RECORD` TSF includes `suggestion_hook.h` and uses the shared C writer
(`frontends/common/suggestion/suggestion.c`) and session (`frontends/common/session`). No TSF writer, schema,
ring, timer or raw-text store exists. Runtime switch remains `HUNMIN_SUGGESTION_ENABLED` (default off) via
the hook; OFF creates no `%LOCALAPPDATA%\hunmin` key, ring or state. TSF stays boundary-only with no
15 s timer; the 2026-12-22 #468 frontend wiring binds/syncs the shared engine sink from
`SyncSuggestionEngine` (base `mv` via `hunmin_suggestion_base_model_version`), attaches the layer,
prepares layouts/queues live keys and fires the ingest triggers at word/boundary, focus/document,
window-close, mode-switch, selection and secure/session-end paths. The low-level
`hunmin_suggestion_frontend_set_sink` remains for tests/custom adapters. `Activate` calls `hunmin_suggestion_frontend_start()` so a service restarted
after `Deactivate` gets a fresh process session; `Deactivate` closes/settles before
`hunmin_suggestion_frontend_shutdown()`; in a secure field
the hook settles pending `UNKNOWN` preserving `sd`; `HintBypass` hides presentation after the hook
without re-settling; writer errors never break typing (numeric error counter only).

**Opt-in procedure (TSF: no FE25 recording row exposed yet; selection keys are a separate #308 persistence/config action integrated into #498/FE26 settings-surface rows per `docs/DESIGN-CANDIDATE-MODEL.md` §2.7):** build with
`-DHUNMIN_SUGGESTION_RECORD=ON`; set `HUNMIN_SUGGESTION_ENABLED=1` in the host process environment (launch the
host from a script/diagnostic run with the variable set, or set it for the user environment and
restart the host); verify the ring appears under `%LOCALAPPDATA%\hunmin`. **Reset procedure:** close
hosts using the TSF, delete `%LOCALAPPDATA%\hunmin\suggestion-key` first, then `suggestion-ring`,
`suggestion-state-a`, `suggestion-state-b` (matching #428 reset ordering), or invoke
`hunmin_suggestion_session_reset` from a diagnostic/tool. Merged `suggestion_reset_directory` deletes the key
(rotated/deleted), temp key files (`suggestion-key.tmp*`/`.deleted`), `suggestion-ring`, `suggestion-state-a` and
`suggestion-state-b`, but **not** `suggestion.lock` (the reset holds that lock file while running; it carries
no personal data). The test asserts key, temp key files, ring and both snapshots are absent and the
engine returns to base; it does **not** assert `suggestion.lock` removal. Removing `suggestion.lock` is an
optional manual cleanup only with all hosts closed (not part of the merged reset contract; if the
contract should include it, that is a shared #428 change). OFF alone stops writing without deleting.
No TSF UI/reset row is added in this issue; the operator procedure and test are the documented path.

### 5.2 Fields TSF supplies

| FE25 field | TSF/engine source |
|---|---|
| `s`, `wt`, `t`, `lat` | writer default shared session `started`; `wt = hunmin_session_wall_ms()`; **`t = hunmin_session_now_ms(NULL)` at suggestion (ms from the shared session origin, never "from suggestion start")**; `dt`/`sd` from shared `hunmin_session_now_us()` differences (writer uses the same clock); `lat` = QPC µs around `refresh` + snapshot reads only (model latency, not total key time) |
| `mv`, `sf`, `fe`, `lay`, `llay`, `mode` | `candidate_model_version` (ASCII, ≤48 else skip with diagnostic count; builder should keep it ≤48); `physical`; `tsf`; active Hangul layout id (`sin3-p2-basic` when served); resolved Latin id or omitted; layer language |
| `ok` | engine `completion`→`completion`; engine `correction`→`typo` (schema word) |
| `cause`, `eu`, `ei`, `ep`, `ew`, `ed` | completion: `cause=none, eu=none, ei=255, ep=none, ew=0, ed=0`. Correction: `cause` mapping `none`→`none`, `substitution`→`physical-neighbour`, `transposition`→`transposition-rollover`, `rare_key_recall`→`rare-key-recall`, `omission`→`omission`, `insertion`→`insertion`, `doubling`→`doubling`; `eu=key`, `ei=candidate_first_error`, `ew=candidate_typed_key_count`, `ep` derived per the shared rule (`ei == ew` for omission/doubling derives `late`), `ed=1` (radius 1). The merged schema carries all engine radius-1 causes including `insertion` and end-of-word omission; only an out-of-range position that the schema cannot represent falls back to `cause=unknown, eu=none, ei=255, ew=0, ep=none, ed=1` with a diagnostic counter |
| `gm` | merged writer mapping: engine guard bits 1/2 → `0x0001` distance-0-first; list bit 4 → `0x0002` suppress-when-valid; only bits `0x0003` (PREREQ-fe25-schema reconciles `DESIGN-CANDIDATE-MODEL.md` §6.2 wording) |
| `fm`, `fq`, `cx`, `ec`, `sc` | bits only for finite engine features: `frequency`→`0x0001` (`fq=round(v*1e6)`), `context`→`0x0004` (`cx`), `edit_cost`→`0x0008` (`ec=round(v*1000)`); `sc=round(score*1e6)` clamped int32. MRU (`0x0002`), key frequency (`0x0010`), key recency (`0x0020`) stay clear with canonical sentinels (`mr=kr=4294967295`, `kf=0`, no `kh`); no personal provider is wired. If a provider is attached later, the engine exposes only binary `recent`, not MRU age or per-candidate key features; a new accessor is required before setting those bits, otherwise they stay clear and reports note the omission |
| `rk`, `on`, `oid`, `shown`, `oc` | `rk=0..shown-1`, `on=shown` (trial provisional default 2; up to 8 under `display_max`), `shown=1` for shown rows; `oid` monotonic per TSF session; `oc` omitted on write → `pending`; transitions via `select`/`settle`/`round_boundary` (5.3) |
| `oh`, `th`, `fh` | raw words passed transiently for HMAC only, all in **precomposed NFC UTF-8** after exactly one `hunmin_text_precompose` call: `oh` = precomposed suggested candidate; `th` = precomposed whole typed word from PREREQ-core-fe25-accessors accessor at suggestion (accessor returns engine NFD normal form); `fh` = captured final observed word precomposed the same way. Hide-exact compares the same precomposed forms. Never stored/logged/reported; `ph` omitted (engine exposes no previous word to TSF) |

`suggestion_validate_record` enforces the schema; nonzero writer results are skipped records, not
typing errors. A suppressed-valid empty list has no suggested candidate, so TSF writes no fabricated
`not-shown` row; the list-level suppressed event remains a shared open item. The merged accessors
supply `th`/`ew`/`ep` on FE5 syllable-commit, interim and `word_cap` paths; TSF records are
schema-valid and FE25-complete for the engine's radius-1 classes, while the report still notes the
absence of a personal provider/sink and the lossy fallback counter.

### 5.3 Round lifecycle and selected-pending outcomes

> **Backspace settlement clauses superseded 2026-12-26 (issue #509):** the
> statement below that refresh abstains after a consumed Backspace and the
> related Backspace test expectations are pre-#509. Current FE25 ordering and
> open restored-candidate policy are in `docs/DESIGN-BACKSPACE-SNAPSHOT.md`.

A shown suggestion opens one round with a new `oid`; before writing it TSF settles any pending
previous round with `hunmin_suggestion_session_round_boundary(session, current_typed_word)`
(`dismissed` if the final hash equals `th`, `retyped` with `fh` otherwise). TSF settles the pending
round whenever the composing word changes or the suggestion hides, even if no new suggestion is written
(margin suppression, FE18, no data, Hanja open, boundary). Because merged `round_boundary(NULL)` and
`session_end` settle a **selected** pending as `kept`, TSF uses explicit settle calls whenever
`unknown` is intended:

- **chosen (tap or `HUNMIN_KEY_CANDIDATE_SELECT`):** exact order is in §3.2 — call
  `candidate_choose` first; a stale `0` does not call `select` or settle anything. On success call
  `hunmin_suggestion_select(session, chosen_seq, sd_ms)` (sets `sd`, marks other shown members
  `not-chosen`), then deliver with the three-state `CandidateDeliveryResult`: accepted-now →
  `round_boundary(NULL)`/kept; queued (interim) → keep selected-uncommitted pending and settle kept
  only on `OnCandidateDrainResult(true, seq)` via `round_boundary(NULL)`, explicit `UNKNOWN`
  preserving `sd` on drain refusal or focus-loss/Deactivate before drain; refused → explicit
  `hunmin_suggestion_settle(seq, UNKNOWN, dt, sd, NULL)`. If `select` is stale/nonzero after a
  successful choose, deliver the user's chosen text, log `record_stale_select`, and do not settle an
  unrelated seq.
- **declined by typing on/boundary:** settle the pending round from the captured final typed word
  (`retyped` if changed, `dismissed` if unchanged) **before** delivering the word and before
  `ApplyJudgement`/auto-switch; typed word delivered once (FE4). At a boundary where auto-switch fires
  (`ApplyJudgement`), the outcome is `retyped`/`dismissed`, not `mode-switched`. After a consumed
  Backspace (pre-#509 rule; superseded 2026-12-26 by `docs/DESIGN-BACKSPACE-SNAPSHOT.md`) refresh abstains; hide popup, capture final typed word and settle the pending round
  (`retyped`/`dismissed`) as above.
- **mode switch ordering:** a manual language/mode switch that occurs **before** any clear boundary
  outcome settles pending seqs explicitly with `HUNMIN_SUGGESTION_OUTCOME_MODE_SWITCHED` (`dt` to switch;
  preserve `sd` if selected), no selection; if the boundary word was delivered/observed first, the
  boundary outcome above applies and the mode switch follows. Tests cover both ordering paths.
- **Hanja opened:** close suggestion, settle pending as `dismissed` (typed word unchanged, no
  selection), then suspend FE24 (2.2). Hanja miss keeps the suggestion closed/settled and passes the
  key.
- **temporary focus loss:** keep the pending round and candidate flow with the document's
  `DocState`; a queued interim candidate drain is parked and completes (`kept`) on return, and no
  settlement/write occurs while unfocused. **Deactivate, abandoned word and session end:**
  explicitly settle each pending seq `HUNMIN_SUGGESTION_OUTCOME_UNKNOWN` (dt now, `sd` preserved
  if selected, no `fh`) via `hunmin_suggestion_settle`; do not rely on
  `round_boundary(NULL)`/`session_end` for selected pending. A different-document switch parks
  the old document's pending round with that document (it does not settle it); returning may
  complete it, and `Deactivate` disposes the active and parked state (settling UNKNOWN), and
  session end cancels that remaining state.

- **secure field:** the hook settles pending `UNKNOWN` preserving `sd`, then suppresses; TSF hides
  presentation without re-settling; no suggestion is written while secure.

**`backspace-undone` reachability:** unreachable in TSF under this design. Native choice reaches its
word boundary synchronously; interim choice queues a posted drain that `FlushPendingDocWrites()`
runs at the next key entry before any Backspace is classified; a Backspace after a candidate boundary
is a new word/event. No TSF path writes `backspace-undone`; a future deferred-commit selection UI
would need explicit reachability and a test. `oid` increments only when a round shows a candidate.

### 5.4 Core accessors and final-word contract (PREREQ-core-fe25-accessors)

PREREQ-core-fe25-accessors merged (#467) the whole typed word and typed key count on FE5
syllable-commit, interim `take_word` and `word_cap` paths. TSF does **not** add a second word buffer
or key counter (FE3). The accessors return the engine commitment normal form (NFD conjoining jamo,
whole word including delivered `client_prefix` plus held text; canonical current word key count)
with precomposed-once contract, `th`/`fh` fixture vectors, ABI acceptance and core tests. TSF's
**final-word capture point** (3.3) is: read the whole typed word accessor immediately before any
boundary/clear call (before `BoundaryFlush`/`InsertBufferedWord`/`commit_word`/`take_word`/
`ComposeReset`/`DiscardInFlightWord`/`ToggleModeCore`/`OnSetFocus`), use that string for `fh` and
`retyped`/`dismissed` comparison; on a next key it is read after the new key for settling the
previous round. Both prerequisites are merged, so the flagged build runs the
`th`/`fh`/outcome-dependent FE25 tests; no display-derived fallback exists.

### 5.5 Ring capacity finding

Merged #428 sized 512 slots for ~5.2 % of keystrokes producing suggestions (~260 rounds/hour, ~118 min at
two candidates). #456 measured suggestions on ~95 % of non-empty prefixes; one record per shown candidate
fills schema-2's 1024 slots in ~6.5 minutes at the trial default `on=2` and ~5,000 keys/hour
(~12.9 minutes at `on=1`). This is a policy/ring/sink gap, not a writer bug. TSF is boundary-only with no timer and
the shared ingest sink/provider is wired by the 2026-12-22 #468 frontend branch
(PREREQ-ingest-provider), while ring cadence (`PREREQ-ring-cadence`) remains open. Pre-wiring #461 measurement uses a bounded
session and immediate read (§7.3) and reports `dropped_overflow`/coverage; ring resize (e.g. 4096
slots ≈4 MiB), boundary sink cadence or record-sampling policy belongs to #428/#464 and is tracked
as PREREQ-ring-cadence, not changed in TSF.

## 6. Candidate data and lexicon loading

The AI Hub part of B11 is resolved by the maintainer ruling of 2026-12-21
(`docs/DESIGN-CANDIDATE-MODEL.md` §4.1): with source attribution, derivative candidate data may be
committed, installed, packaged and staged, while raw originals must not be redistributed. The
derived artifact is committed under `libhunmin/data/candidate/` (`docs/IMPLEMENTATION-456.md`);
CMake install, the Windows installer and the TSF post-build staging include it (FE14 terms travel
with the data). The engine searches `<data dir>/candidate/lexicon.bin` via `hm_data_dirs`. TSF13
means one data directory wins (`HUNMIN_DATA_DIR`, else `<module>\data`, else checkout climb); no
additive chain.

**Staging rule:** stage a copy of the full `libhunmin/data` tree, then ensure the candidate
directory under that same data dir is the one under test (single directory, TSF13): the committed
`candidate/` when present for installed/packaged use, or the synthetic fixture at
`libhunmin/tests/fixtures/candidate/candidate/` for tests; an out-of-tree artifact built by
`tools/build-candidate-lexicon.py` (public sources and recorded attribution only) for live
measurement. Staging only `layouts/`+`compose/` is insufficient: tier-F1 Hanja coexistence needs
`hanja/`/`krdict/` and live typing/autoswitch needs `modes/`/English data. For live measurement the
operator stages the combined directory from the public artifact, sets `HUNMIN_DATA_DIR` for the
measured host process, and removes it afterwards; raw corpora/sentences/personal text never enter
the repository or package. Missing, unreadable, malformed or newer data, an unserved layout, or no
composing key makes `prepare`/`refresh` return 0: no popup, no suggestion record, composition
unchanged (fail-closed).

## 7. Tests, build and live measurement

### 7.1 MSVC build, opt-out detection and flagged-ON CI

Use the workspace MSVC recipe: engine `hunmin_static` from the top-level Visual Studio 2022 x64
Release configure with `HUNMIN_MSVC_STATIC_RUNTIME=ON`, then standalone TSF configure with
`-DHUNMIN_STATIC_LIB=<build>/Release/hunmin_static.lib`. Default configure
(`HUNMIN_SUGGESTION_RECORD=OFF`) must leave the TSF DLL free of suggestion markers:
`python3 tools/check-suggestion-optout.py --build-dir <tsf-build> <tsf-build>/Release/hunmin-tsf.dll
<engine-build>/Release/hunmin_static.lib` — extra paths are mandatory because the script's glob is
top-level only and the engine static library lives under `Release/`; alternatively make the script
recursive. Scan the engine build separately and check the TIP imports no dynamic VC runtime
(`dumpbin /DEPENDENTS`). The flagged configure adds
`-DHUNMIN_SUGGESTION_RECORD=ON`, compiles the shared writer, and its runtime-switch OFF still creates no
directory/key/ring/state. **CI gap (PREREQ-flagged-tier-f1):** the nightly `windows-tsf` job configures only OFF; the
implementation/verification must run an explicit second standalone configure/build with
`-DHUNMIN_SUGGESTION_RECORD=ON` and `ctest -L tier-F1` (and add that step to the nightly job) so
`#ifdef` FE25 cases execute; record its wall time. The flagged build is a measurement build, not the
default install payload.

### 7.2 Tier-F1 tests

> **Backspace test item superseded 2026-12-26 (issue #509):** item 6's
> "refresh 0" Backspace expectation is pre-#509; the restored-state/round
> order and changed expectation are in `docs/DESIGN-BACKSPACE-SNAPSHOT.md`.

New GTest cases join the existing `tsf-test` executable/registration (no new `add_test`), using the
staged combined data dir and mock TSF document; FE25 cases compile under `HUNMIN_SUGGESTION_RECORD` like
the existing secure-field test. Cases:

1. `sin3-p2-basic` physical completion: one shown candidate, kind `completion`, no composition
   change/no insert until chosen; margin-suppressed refresh shows nothing; `display_max` override
   shows N rows (engine count vs shown count); exact-typed-word hidden by precomposed comparison by
   default (no record), shown when `hide_exact=0`; with `display_max>1`, the shared
   `candidate_show_exact=0` mapping skips the exact row and shows lower rows (supersedes the earlier
   whole-round-hide wording; documented shared consequence).
2. typo correction: kind/cause/position/guard mapping; choosing delivers corrected word once, clears
   layer/composition, records `kept`; PREREQ-fe25-schema-unrepresentable classes hit the documented
   lossy fallback with diagnostic counters (not claimed complete).
3. Selection order: tap (`ChooseSuggestion`), direct window-proc click callback/geometry and the
   flow's row-text-matched click seam, configured `HUNMIN_KEY_CANDIDATE_SELECT` (including a
   normally-passage key if configured), default rank bindings F1/F2 claim only displayed ranks 0/1 while the list is open/current, leaving Space/Enter/arrows and unclaimed F keys unclaimed; legacy `candidate_select_key` cursor is a test/compat seam;
   **stale `choose` 0 does not call `select` or write/settle any round**; stale `select` after a
   successful choose still delivers the chosen text, logs `record_stale_select`, and touches no
   unrelated round; no test/down double consume.
4. **Test-phase boundaries:** Space/Enter/edit key/declined key processed only by `OnTestKeyDown`
   settles the pending round and hides the popup; no candidate refresh/computation occurs in test
   phase.
5. Hanja coexistence: separate `Active()`/`SuggestActive()`; suggestion does not set `candActive`
   or claim arrows/Enter by default (digits/Space are claimed only when explicitly configured as selection bindings per §2.7); **Hanja digits/arrows/pages/Enter/Esc route to `ListKey` before the
   shared classifier in both phases and are never fed to the engine**; Hanja hit while suggestion
   visible closes/settles suggestion, opens Hanja, suspends FE24; Hanja miss closes/settles
   suggestion, passes key, no suspend left; closing Hanja resumes suggestions; selection key never
   chooses FE24 while Hanja is open.
6. FE18 Backspace after suggestion (pre-#509 rule; superseded 2026-12-26 by `docs/DESIGN-BACKSPACE-SNAPSHOT.md`): popup hidden, refresh 0, pending round settles `retyped`/`dismissed`
   from captured final word; FE23 same-document vs different-document context switch through
   `OnSetFocus`/`SettleOldDocumentNotes`/`TrackKeyContext`: same-document keeps context; different
   document parks the old `DocState` (layer, snapshots, candidate flow/round, notes) and gives the
   new document fresh state, and a test asserts **an old-word context score has no effect on the next
   suggestion in the new document** and that returning restores/continues the old work; temporary
   focus loss preserves the same document and keeps its pending drain; Deactivate disposes active and parked
   pending state as explicit unknown; Deactivate→Activate restarts the process session
   (`hunmin_suggestion_frontend_start`) and later keys record again; secure field typing creates no key/ring/record and
   secure entry settles pending unknown preserving sd.
7. FE5 syllable commit, TSF interim and `word_cap`: final-word capture before boundary clear,
   `retyped` vs `dismissed`; `th`/`ew`/`ep` equal whole-word/key-count values from
   PREREQ-core-fe25-accessors with precomposed-once normal form and `th`/`fh` fixture vectors; choose
   replaces only held span (multi-syllable or empty remainder) and delivers the FE24 2026-12-27
   trailing ASCII space, document prefix never rewritten;
   word_cap uses the same prefix filter; context ring retained after choose in native and interim.
8. Delivery contract: three-state `accepted-now`/`queued`/`refused`; queued interim does **not**
   trigger `round_boundary`/kept until `OnCandidateDrainResult(true)`; temporary focus loss/
   different-document switch parks a queued interim candidate drain with its document (resumes on
   return), while `Deactivate`/explicit context teardown cancels it before it can write the old span;
   absent hwnd/span or failed native/interim drain → explicit settle `UNKNOWN` preserving `sd`, not
   `kept`; native empty remainder delivers the single trailing ASCII space (FE24 2026-12-27, #514)
   without early-return `InsertText`; selected `kept` has `sd`/`dt` and no `fh`, other shown rows are
   `not-chosen` with no `sd`/`fh`, and stale/failed choose commits nothing (no space).
9. Mode/autoswitch ordering: at a word boundary with real autoswitch (`ApplyJudgement`), pending
   settles from captured final word (`dismissed`/`retyped`) before the switch, not `mode-switched`;
   a real `ToggleModeCore` press settles its captured word boundary outcome before switching, while
   a manual config switch before a clear boundary outcome settles `mode-switched`; test all paths;
   no round stays `pending` across new round/boundary; `backspace-undone` never written.
10. Missing data/unserved layout (staged no-candidate root or an unserved layout on the synthetic fixture, which serves only `sin3-p2-basic`) gives no suggestions/unchanged typing;
    default build has no marker strings; reset test asserts `suggestion-key`, temp key files, `suggestion-ring`,
    `suggestion-state-a`, `suggestion-state-b` absent and engine fresh, without asserting `suggestion.lock` absent;
    `HUNMIN_SUGGESTION_ENABLED=0` creates no file; raw-word scan over full ring bytes and latency file
    finds no fixture words.
11. FE25 record integration under flagged build: ring `fe=tsf`, `sf=physical`, layout
    `sin3-p2-basic`, kind/cause/guard/feature fields, positive `lat`, correct `t`/`wt` clock,
    kept/dismissed/retyped outcomes, `dropped_overflow` reported; snapshot sentinel tests for
    `suggestMarginValid`/`Infinite` and engine-vs-shown counts; latency lines emitted and attributed
    in both native and interim delivery modes.

Existing engine/record gates remain `engine-candidate-model`, `engine-key-rule`,
`candidate-fixture-check` and `suggestion-*`. Run tier F1 in both delivery modes where the fixture selects
the mode (`ctest --test-dir <tsf-build> -C Release -L tier-F1`), and the flagged-ON build too (PREREQ-flagged-tier-f1).
No new registration is planned; if one is added, measure `tools/ci-time-budget.sh build` first; even
inside the existing registration measure wall time before pushing. Update `symbols.txt` deliberately
when PREREQ-core-fe25-accessors lands.

### 7.3 Live measurement without supplied prompt text

The usability round is passive: the maintainer runs the flagged TSF build with
`HUNMIN_SUGGESTION_ENABLED=1`, the installed/staged public candidate data, and the active layout
recorded — `sin3-p2-basic` explicitly (`HUNMIN_TSF_HANGUL_LAYOUT=sin3-p2-basic` or the registry
`HangulLayout` value; `LatinLayout` is the Latin counterpart) when comparing with the earlier
measurement, or the TSF default `sin3-p2`, which the committed artifact now serves (§4); a smoke
step verifies suggestions appear and the report names the layout actually used. They type their own
normal work for a bounded session, turn the switch off, and run the count-only reader over
`%LOCALAPPDATA%\hunmin\suggestion-ring` (plus `--key-log` when enabled):

```sh
python3 tools/suggestion-record.py --ring "$LOCALAPPDATA/hunmin/suggestion-ring" \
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
emitted when that key's work is complete, with **interim drain attribution**: the handler that posts
`InterimWrite` stores the originating key's start time and handler time; the drain line is emitted
when `InterimWrite` completes (timer or next key-entry drain before the next key starts), so
`TakeFinishedWord`/refresh/popup/record work is attributed to the originating key. If a pending
drain is abandoned by focus loss/close, its line is emitted with `drain_us` so far and
`reason=abandoned`. Fields: `t_us=<u64> total_us=<u64> handler_us=<u64> drain_us=<u64>
refresh_us=<u64> record_us=<u64> mode=<native|interim> shown=<0|1> reason=<id>` — no words, hashes,
session ids or key ids; the file stops at 1 MiB with one `cap=1` marker. `total_us = handler_us +
drain_us` spans handler entry to completion including pending-write flush, key processing,
delivery/composition writes, take_word/refresh/snapshot, popup update and suggestion record write;
`refresh_us` is model refresh+snapshot; `record_us` is the shared writer call; native has
`drain_us=0`. A separate count-only tool `tools/tsf-candidate-latency.py` (added with
implementation, with `--selfcheck`) parses only that strict line format, rejects/ignores other
lines, and reports counts and p50/p90/p95 for `total_us`, `handler_us`, `drain_us`, `refresh_us` and
`record_us`, separately per delivery mode and shown/non-shown keys with handled-key denominators
and per `reason`; it never prints raw lines. Tests cover both delivery modes. Report `meta.json`
records build, public data-set hash, layout actually used, effective candidate options, opt-in
state, limits and the overflow/coverage count.

**Ring bound/cadence (PREREQ-ring-cadence):** at ~95 % suggestion rate and ~5,000 keys/hour,
schema-2's 1024 slots hold ~12.9 minutes at `on=1` and ~6.5 minutes at the trial default
`display_max=2` (`on=2`). The bound scales with shown candidates: expected records ≈ handled keys
× 0.95 × average `on`; keep expected records ≤ ~400. The trial default `display_max=2` allows
≤~2.5 minutes of continuous typing; with `display_max=k` cap the session at about `5/k` minutes
(≈38 s at `on=8`) or stop earlier. The procedure reads the ring immediately after stopping
and reports `dropped_overflow`, valid/seen coverage and average `on`; any overflow is coverage loss.
Longer sessions or high `display_max` require the #428/#464 ring/sink/sampling decision
(PREREQ-ring-cadence). **Backspaces saved** is an observational proxy: key-log backspace counts across
sessions/segments with and without kept suggestions are confounded by document/style; prefer a
within-session paired comparison and report the deterministic `ed=1` bound for kept corrections,
with the confounding limits recorded in `meta.json`. No latency/acceptance result is claimed before
the live round.

## 8. Risks, limits and open items

- **Shared prerequisites (merged #467):** `PREREQ-core-fe25-accessors` and `PREREQ-fe25-schema`
  landed in master at 372cf4f: the append-only whole typed-word/copy/key-count accessors, the
  precomposed-once `th`/`fh` contract, pre-truncation margin, `insertion` cause, end-of-word
  omission/doubling, derived `ep`, `gm` `0x0003` mapping and shared display options are available.
  TSF records are FE25-complete for the engine's radius-1 classes; only an out-of-range position the
  schema still cannot represent uses the lossy `cause=unknown, eu=none` fallback with a diagnostic
  counter. No blocking shared prerequisite remains.
- **B11 licence/AI-Hub provenance (AI Hub part resolved 2026-12-21):** the maintainer ruling
  (`docs/DESIGN-CANDIDATE-MODEL.md` §4.1) permits derived candidate data to be committed,
  installed and packaged with source attribution; raw original AI Hub data/corpora must not be
  redistributed, and no restricted/personal data enters reports/tests. The derived artifact is
  committed under `libhunmin/data/candidate/` (`docs/IMPLEMENTATION-456.md`) with recorded
  attribution/terms in its `LICENSE.md`/`meta.json`; live measurement uses the committed
  artifact (or a separately staged copy with the same attribution).
- **#308 policy:** the trial default is two shown candidates with a provisional relative
  confidence percentage; 250 milli marginal proposal, tap-only acceptance,
  `candidate_show_exact=0` (hide-exact) default, thresholds, final shown count and dismissal remain provisional/unruled; selection keys follow the 2026-12-25 #308 amendment, ruling B and decision 3 A in `docs/DESIGN-CANDIDATE-MODEL.md` §2.7 (TSF persists `CandidateSelectKeys` via #308 config action, #498/FE26 owns full settings-surface rows on both TSF surfaces; default F1/F2, no default digit/Space binding, explicit digit/Space binding allowed when configured); the #339 one-owner priority API remains open.
- **Layout coverage:** the committed artifact serves both physical `sin3-p2` (TSF default) and
  `sin3-p2-basic`, plus on-screen `dubeolsik`; `PREREQ-sin3-p2-data` is resolved. Measurement may
  still name `sin3-p2-basic` explicitly for comparability; do not change the cross-frontend default
  silently. Product state: an unmodified TSF install has FE24 candidate data for its default
  `sin3-p2` layout (trial display defaults; #308 open).
- **Ring capacity/sink and #468 ingest:** schema-2 1024 slots overflow in minutes (~12.9 min at `on=1`, ~6.5 min at the trial default `on=2`; the bounded #461 session cap is ~2.5 min at `on=2`, §5.5
  bounded session used for #461, shared #428/#464 (PREREQ-ring-cadence) owns ring size/sink/sampling;
  the shared #468 ingest sink/personal-state provider contracts are merged in master #474
  (PREREQ-ingest-provider); TSF engine-sink/live-key wiring landed in the 2026-12-22 #468 frontend
  branch, while ring cadence and live Windows/device measurement remain open.
- **Interim timing/tap:** interim popup updates after the posted write (timer/next key), none inside
  the key callback for that write; fast tap flushes/refreshes and matches row text before choosing;
  `HunminCandWindow` installs its window proc/geometry and tier-F1 exercises the click callback and
  flow seam, while live click delivery on `WS_EX_NOACTIVATE` remains unmeasured live.
- **Personal provider:** no provider/sink wired here (#468 contracts merged in master #474); MRU/key-frequency/key-recency bits remain
  clear; attaching a provider later needs engine accessors for values beyond binary `recent`.
- **Live latency/device:** tier-F1 measures logic only; installed-build total/model latency and
  interaction are `[person]`/device measurements pending the live round. The nightly `windows-tsf`
  job still configures `HUNMIN_SUGGESTION_RECORD=OFF`; the flagged-ON tier-F1 CI step
  (PREREQ-flagged-tier-f1) remains open.

## Design review response (2026-12-20)

No disagreement with the validation findings; the previous `candidate_max=1 -> +INFINITY` rationale
and the `t` wording were factual errors and are corrected. Mapping of every item:

| validation item | resolution in this revision |
|---|---|
| 1. Core FE25 accessors + final-word capture | §0 PREREQ-core-fe25-accessors, §3.3, §5.2, §5.4: required append-only `candidate_typed_word` and `candidate_typed_key_count` with ABI/core tests, margin header/impl clarification; display fallback rejected; final word captured before every boundary/clear site and used for `th`/`fh`/outcomes |
| 2. FE25 cause/position/gm/suppressed-list gaps | §0 PREREQ-fe25-schema, §5.2: required shared FE25 schema/state/validator/fixture/Kotlin/reader changes for `insertion`, `ei == ew` omission, calibration index, `gm` 0x0003 reconciliation and list-level event; lossy fallback explicitly marked incomplete; no FE25-completeness claim |
| 3. TSF flow/key/context integration | §2.1 separate Hanja/suggestion state and Hanja hit/miss; §2.2 precedence; §3.1 no refresh in test phase but settle/hide on every test/down boundary; §3.2 delivery status/refusal, no `ComposeReset`/`commit_word` after choose, interim candidate drain, context-ring preservation; §3.3 exact FE23 call sites (`SettleOldDocumentNotes`, `TrackKeyContext`, both `OnSetFocus`, `DiscardInFlightWord`, `HintBypass`, `Deactivate`) and tests; snapshot sentinel/copy fields; named seams |
| 4. Selected-uncommitted vs merged writer | §5.3: explicit `hunmin_suggestion_settle(... UNKNOWN ..., sd preserved)` on refusal/focus loss/abandon/session end; kept only after accepted delivery; interim selected-uncommitted until drain; Deactivate/secure ordering; `backspace-undone` stated unreachable with test |
| 5. Show-count parameterisation + margin rationale | §4: TSF `display_max` parameter (1..8; trial default 2, not a ruling), engine count vs shown count, env override names/read timing, `hide_exact_typed` surfaced to #308; corrected pre-truncation margin facts and PREREQ-core-fe25-accessors header/impl contract; effective options in report `meta.json` |
| 6. Live measurement/verification procedure | §6 full-data-minus-candidate + candidate staging; §7.1 flagged-ON configure/CI step and opt-out scan args; §7.2 expanded test list (test-phase boundaries, Hanja hit/miss, ring retention, refusal, FE23, clock/sentinel, raw-word/reset scan); §7.3 explicit `sin3-p2-basic` config, latency log format/reader/total-handler vs model definition, ≤5 min ring bound with overflow report, backspaces-saved proxy limits; §5.1 reset/opt-in procedure; PREREQ-ring-cadence/PREREQ-sin3-p2-data/PREREQ-flagged-tier-f1 |
| Non-blocking items | `t` corrected to shared-origin `hunmin_session_now_ms()`; exact-typed-word policy added; env vars named/validated; snapshot sentinels defined; `mv` cap diagnostic; recent/MRU provider limit; reset/secure order tests; numeric latency tool spec; p95 added; proxy limits; `DESIGN-CANDIDATE-MODEL` corrections listed as PREREQ-fe25-schema shared prerequisites (not edited here) |

## Design review response (revision 3, 2026-12-20)

No disagreements with the re-validation findings. All six remaining concrete defects and the
`PREREQ-fe25-schema` derived `ep` defect are fixed in the text:

| re-validation item | resolution |
|---|---|
| Category 3.1 FE23 context-clear ordering | §3.3: `SettleOldDocumentNotes`/`TrackKeyContext`/`OnSetFocus(ITfDocumentMgr)` capture/settle first, detach/commit the old composition with context-ring insertion suppressed (`DetachCompositionForDocumentChange`), then clear the ring **after** detach; same-document view keeps the ring; test asserts old-word context score has no effect in new document |
| Category 3.2 Hanja list keys vs classifier | §2.2: while Hanja is active, Hanja `ListKey`/`EatsListKey` routing precedes the shared classifier in both phases (digits/arrows/pages/Enter/Esc never fed); `candidate_select_key` binding blocked while Hanja active; existing Hanja tests preserved |
| Category 3.3 deferred interim acceptance | §1, §3.2: `CandidateDeliveryResult` three-state `accepted-now`/`queued`/`refused`; queued keeps selected-uncommitted pending, no `round_boundary`/kept until `OnCandidateDrainResult(true, seq)`; drain refusal/focus loss explicit `UNKNOWN` preserving `sd` |
| Category 3.4 stale choose vs select order | §3.2, §5.3: `candidate_choose` first; stale `0` does not call `select`, write, or settle; on success `select`; stale `select` delivers chosen text, logs `record_stale_select`, touches no unrelated round; tests for both |
| Category 3.5 mode/auto-switch order | §3.1, §5.3: word boundary settles pending from captured final word (`dismissed`/`retyped`) before delivering/`ApplyJudgement`; only a manual switch before a clear boundary outcome records `mode-switched`; tests for both paths |
| Category 6.1 interim latency attribution | §7.3: originating key carries start/handler time; line emitted when its posted drain completes (or abandon), with `handler_us`/`drain_us`/`mode`/`total_us`; reader reports separately per mode and shown/non-shown; tests both modes |
| Category 6.2 reset vs merged reset | §5.1, §7.2: reset deletes key/temp key files/ring/state A/B but not `suggestion.lock` (held during reset, no personal data); test asserts those absent without asserting `suggestion.lock` removal; manual lock cleanup only with hosts closed |
| Category 6.3 minor measurement/build | §7.3 registry values `HangulLayout`/`LatinLayout`; ring bound scales `5/k` minutes with `display_max=k` (≈40 s at `on=8`) with expected records ≤400; §7.1 opt-out command passes `Release/hunmin-tsf.dll` and `Release/hunmin_static.lib` (or script made recursive) |
| `PREREQ-fe25-schema` `ei == ew` derived `ep` defect | §0 PREREQ-fe25-schema, §5.2: omission `eu=key`, `ew>0`, `ei <= ew`, `ep` treats `ei >= ew-1 && ei > 0` as `late` (and `ei==0` start) together across C/Python/Kotlin validators, reader, docs, fixtures; end-of-word omission is `late`, not `middle` |
| Non-blocking items | Descriptive prerequisite ids replace the former letter-number labels everywhere; `PREREQ-core-fe25-accessors` normal form pinned to engine NFD accessor + TSF precompose once + `th`/`fh` fixture vectors; hide-exact precomposed comparison and `display_max>1` whole-round consequence recorded for #308; cross-frontend Kotlin/Android/fixture/state-calibration impact named for `PREREQ-core-fe25-accessors`/`PREREQ-fe25-schema`; unmodified TSF default `sin3-p2` product state recorded; sequencing stated: FE24 presentation may build earlier, but FE25 tests are parked/failed and completeness is not claimed until `PREREQ-core-fe25-accessors` and `PREREQ-fe25-schema` land |
