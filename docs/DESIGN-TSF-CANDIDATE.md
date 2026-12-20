# DESIGN-TSF-CANDIDATE — TSF physical-keyboard candidate offers (FE24, FE25, #461)

Status: **design proposal for issue #461; no code, requirement text or ruling is changed here.** Designs
the Windows TSF half of FE24 (shared candidate model for word completion and typo correction, presented by
every frontend) and its FE25 record production (`docs/SPEC-FRONTEND.md`). Engine model/API:
`docs/DESIGN-CANDIDATE-MODEL.md` (#456); record schema/writer/ring/opt-in: `docs/DESIGN-OFFER-RECORD.md`
(#428); TSF seams: `frontends/tsf/src/tsf.h`.

Ids at first use: FE2 = one key rule in the engine; FE3 = no frontend word buffer; FE4 = one delivery per
word at a boundary; FE5 = commit unit (`word` or `syllable`); FE14 = data terms travel with the data;
FE15 = append-only ABI; FE17 = the five settings rows; FE18 = Backspace edits the composing word; FE21 =
Hanja selection converts its span; FE23 = focus change settles the word; FE24 = shared candidate model;
FE25 = shared offer record; TSF9 = candidate window and key; TSF11 = interim Hanja candidate is one
character; TSF13 = one data directory wins; TSF19 = secure field never composes; TSF20 = unfocused keys
pass through.

## 1. Choices at a glance

| area | choice | alternative and why not |
|---|---|---|
| surface | existing `HunminCandWindow` owned by one flow in `candidates.cpp`, with two list kinds (Hanja, suggestion) and one owner | a second popup/flow creates two windows and precedence rules (#461 forbids it) |
| refresh | once per consumed key **after delivery settles**: native after `process_key`+`Consumed`; interim inside `InterimWrite` after `TakeFinishedWord`; never in `OnTestKeyDown` | before the interim drain the layer holds the finished syllable and `client_prefix` is stale |
| choose | `candidate_choose` plus a TSF delivery method replacing the held span with the returned remainder, including **empty** and multi-syllable remainders | `Candidates::Commit`/TSF11 one-char check; TSF11 governs Hanja only |
| policy | engine options per layer: display count 1, `candidate_max` kept at 5 (margin needs a runner-up), provisional positive margin threshold, `candidate_select_key=0` (tap only), never auto-apply | `candidate_max=1` makes the engine margin `+INFINITY`, disabling the threshold |
| record | shared C writer via `offer_hook` under `HUNMIN_OFFER_RECORD`; TSF supplies fields/latency and settles every round; no second writer/timer | a TSF-local record duplicates #428 and breaks the one-reader rule |
| data | candidate files only in an out-of-tree/staged data dir; missing data fails closed; nothing committed under `libhunmin/data/candidate/` | bundling blocked by the B11 licence/AI-Hub provenance gate |

## 2. Presentation and coexistence

### 2.1 One surface, one owner

`HunminCandWindow` stays pure presentation (topmost, no-activate popup under the caret). The single
`HunminCandidates` flow owns that instance and gains a list kind, `Hanja` or `Suggestion`; opening one
closes the other. The suggestion view shows the provisional single row `1. <word>`; Hanja rows keep
`>> 1. ...` and paging. The popup never changes composition text, never sets the FE21 conversion override,
and never takes focus. `HunminTsfSnapshot` gains read-only suggestion fields (`suggestActive`,
`suggestCount`, `suggestText`, `suggestKind`, `suggestCause`, `suggestMarginMilli`, `suggestOid`,
`suggestRecorded`) for tier F1.

A mouse tap on the suggestion row is the provisional acceptance gesture. `HunminCandWindow` gains an
opt-in row-click path for suggestion rows (subclass or `SS_NOTIFY`; hit-test row 0 from the drawn rect)
calling the flow's `ChooseSuggestion(pic, row)`; Hanja mouse selection is not added. The same method is
the test seam because the tier-F1 mock has no geometry and never creates the HWND.

### 2.2 FE21 Hanja coexistence and key precedence

- The existing Hanja flow is unchanged (configured Hanja key, FE21 conversion/span/step/cancel, FE22
  reverse selection, TSF11 one-character interim refusal).
- When Hanja actually opens a list/session it calls `hunmin_buffered_preedit_candidate_suspend(layer, 1)`;
  a failed lookup that opens nothing does not suspend. Closing Hanja (cancel, finish, context switch)
  calls `suspend(layer, 0)`. Suspension empties the FE24 list and hides the suggestion; closing Hanja
  re-enables refresh on the next key. No frame carries both lists.
- Key order: language key, mode toggle, configured Hanja key (opens/cancels Hanja; a live suggestion
  closes and is recorded), shared classifier for FE24 selection/list keys, English passthrough, keys of
  passage, feed. FE24 never claims the Hanja key: the Hanja binding is checked first and the engine
  selection binding matches only `HUNMIN_KEY_TEXT` events.
- TSF fills `hunmin_key_event` (`base`, `shift`, `mods`, `id`, `candidates_open`), true while the surface
  shows a current FE24 list (or the Hanja list). The classifier returns `HUNMIN_KEY_CANDIDATE_SELECT`
  only when the FE24 list is current, not suspended and `candidate_select_key` is set. With provisional
  `candidate_select_key=0` it never claims a key: Space stays boundary and Enter/arrows stay host keys.
  If only FE24 owns the surface and the classifier answers `HUNMIN_KEY_CANDIDATE` for a navigation key,
  TSF does not consume it: it closes the suggestion, reclassifies with `candidates_open=0`, and obeys the
  boundary/feed answer (FE2). On `HUNMIN_KEY_CANDIDATE_SELECT` TSF calls `candidate_choose` on highlighted
  row 0; on stale `0` it reclassifies the key. `OnTestKeyDown` and `OnKeyDown` share one classification
  predicate. Hanja suspend makes a stale FE24 list impossible to route `HUNMIN_KEY_CANDIDATE_SELECT`;
  Hanja list keys keep routing to `ListKey`.

### 2.3 #295 / #339 hint path

#295's `judge_hold`/`judge_timing` change only the composition display of the auto-switch reading; FE24
must not read, set or reset them, and its popup is not a judgement display. The #339 `hint` arm, if
adopted, would offer the other reading as a candidate on the same single surface. This design reserves
one-owner arbitration (a T2 hint would take the surface over a suggestion and FE24 would not present
underneath); which offer wins, or whether both coexist in one list, remains #339/#308. No second window.

## 3. Refresh, spans, keys and boundaries

### 3.1 Where refresh runs

TSF calls no candidate function in `OnTestKeyDown`. For a key that feeds the layer:

- **Native word commit unit (FE5 default):** `process_key` → deliver any `out.commit` → `delivery_->Consumed(pic)` (`CompositionWrite`) → refresh and popup update; the layer holds the whole word (`client_prefix` empty).
- **Native syllable commit unit (FE5):** each finalised syllable arrives as `out.commit` and `InsertText` ends the composition with it; the layer records `client_prefix` and advances the held span. Refresh runs after delivery, searches whole-word `word_keys`, and the engine filters candidates at complete delivered syllables; `choose` returns only the remainder after `client_prefix`.
- **Interim:** `process_key` → `InsertText` for `out.commit` if any → `Consumed(pic)` posts `InterimWrite`. `InterimWrite` calls `TakeFinishedWord` (moving the finished word to the document and invalidating candidates via `take_word`), rewrites the in-flight span, then asks the shell to refresh and update the popup. Refreshing before that drain uses a stale `client_prefix`; the popup shows the post-drain state. No candidate refresh runs inside the TSF key callback for that posted write.
- **`word_cap` half-flush:** `process_key` returns the flushed half as `out.commit`; the layer records it in `client_prefix` and clears the context ring. TSF delivers it, refreshes after delivery settles, and `choose` replaces only the remaining held span; if no held text remains, refresh returns 0 and the popup hides.
- **Boundaries/declined keys:** declined key, Space, Enter, edit key, chord, mode toggle or focus change settles the word; TSF does not refresh, hides the suggestion and settles the pending FE25 round (5.3).

TSF snapshots everything needed immediately after `refresh` and before any other engine call: count, top
candidate text (precomposed), kind, cause, first-error, guards, features, score, margin, model version,
whole typed word and typed-key count (5.4), and latency in µs. Access follows the layer lifetime.

### 3.2 Choosing and replacement

Choose copies the index/text, calls `hunmin_buffered_preedit_candidate_choose(layer, index, &out)` and
delivers `out.commit` via a new `Delivery::ApplyChosenCandidate(pic, text)` that replaces only the
layer-held span and accepts an empty remainder:

- Native with a live composition: end the composition with `text` (empty ends it empty, clearing held
  preedit); without a composition use the existing flush insert when `text` is non-empty.
- Interim: queue a posted candidate drain replacing the in-flight span with `text`, including empty
  `text` removing the span (EM_* writes stay posted, never inline in a TSF callback); drained at the next
  key entry's `FlushPendingDocWrites()` before classifying that key. A separate pending flag distinguishes
  an empty replacement from "no pending candidate".

`candidate_choose` clears the layer's word, engine/pending-restore/judged state and list, and updates the
engine context ring with the chosen word. TSF does not call `compose_reset`/`commit_word` afterwards and
never re-inserts surrounding text (FE4, FE24). FE1 holds because TSF applies `hunmin_text_precompose` to
the engine's normal-form candidate text.

### 3.3 Invalidation and clearing

The engine invalidates on `process_key`, `commit_word`, `take_word`, `reset`, `external_text`,
language/layout change, `candidate_context_clear`, `candidate_suspend`, personal/option changes, and
Backspace (`keys_unreliable`, FE18). TSF additionally:

- closes the suggestion and settles the pending round when the layer resets or the word ends (boundary,
  declined key, chord, mode toggle, choice, Deactivate, hint bypass);
- closes on focus/document change per FE23: keyboard focus loss (`DiscardInFlightWord`) closes the flow,
  hides the popup and resets the layer (clearing the context ring). On a context switch TSF closes the
  suggestion; when the new context is a different document manager it calls
  `candidate_context_clear(layer)` so no prior-word context crosses documents; a second view of the same
  document may keep it;
- on a mode switch closes the suggestion before the boundary and records the pending round
  `mode-switched` (5.3);
- on a hint bypass (TSF19) closes the suggestion and records nothing in the secure field.

On stale `candidate_choose` (`0`), TSF changes nothing, logs a numeric stale counter, and lets the normal
path reclassify or refresh.

## 4. Provisional show/select policy until #308 rules

Policy is #308's open ruling. TSF applies engine options on every layer build (`RebuildLayer`, also
reached by `ApplyConfigStore`) as provisional constants, not user settings (a sixth settings row would be
a #308/FE17 ruling):

| engine option | engine default | TSF provisional | reason |
|---|---|---|---|
| `candidate_surface` | 0 physical | 0 | TSF is the physical surface |
| `candidate_max` | 5 | 5 (kept) | margin needs a runner-up |
| `candidate_edit_radius` | 1 | 1 | radius 1 only |
| `candidate_guard_dist0`/`_suppress_valid` | 1/0 | 1/0 | engine-owned; #308/#464 trade |
| `candidate_min_margin_milli` | 0 | **250 (proposal, unmeasured)** | rejects near-ties; #464 calibrates |
| `candidate_select_key`/`_shift` | 0/0 | 0/0 | no key stolen; tap only |

Displayed count is one (`min(1, count)` after engine margin suppression). The 250 milli-score threshold
(0.25 score units) has **no measured basis in #456** and is calibratable. TSF calls `candidate_prepare`
once in `RebuildLayer` off the key path (shared per context).

The provisional acceptance gesture is tap/click on the row (2.1). A configured `candidate_select_key` is
future #308 policy using the existing engine option and classifier action; TSF adds no key table. Nothing
auto-applies on Space, Enter, timeout, refresh or boundary. Declining is typing on, a boundary, opening
Hanja, or a mode switch; typed text is unchanged. Layout scope fails closed: the served physical pair is
`(physical, sin3-p2-basic)`, while TSF's stored layout default is `sin3-p2` (a different layout), so an
unserved layout yields no offers until a data task adds its key index/error model/profile.

For measurement only, process environment variables (same env-first `HUNMIN_TSF_*` seam) may override
provisional options; invalid values fall back to the default, and nothing enters the registry or settings
surface. Open for #308: show trigger, count (1..N), absolute/margin thresholds, accept key, separate
completion/correction thresholds, dismiss gesture, and whether a settings row exposes them.

## 5. FE25 record integration

### 5.1 Shared writer only

Under `HUNMIN_OFFER_RECORD` TSF includes `offer_hook.h` and uses the shared C writer
(`frontends/common/offer/offer.c`) and session (`frontends/common/session`). No TSF writer, schema, ring,
timer or raw-text store exists. The runtime switch remains `HUNMIN_OFFER_ENABLED` (default off); OFF
creates no `%LOCALAPPDATA%\hunmin` key, ring or state. Reset is the existing #428 path
(`hunmin_offer_session_reset`/offer-file removal), deleting key, ring and state; OFF alone stops writing
without deleting. TSF stays boundary-only with no 60 s timer; ingest runs at boundaries only when an
engine sink is registered via `hunmin_offer_frontend_set_sink` (the shared provider adapter is not wired
here; with no sink the ring is left for the reader). `Deactivate` closes the candidate flow and settles
the pending round **before** `hunmin_offer_frontend_shutdown()`. In a secure field (TSF19) the existing
`hunmin_offer_frontend_set_secure(1)` suppresses offers; the popup hides and no write occurs. Writer
errors never break typing (numeric error counter only).

### 5.2 Fields TSF supplies

| FE25 field | TSF/engine source |
|---|---|
| `s`, `wt`, `t`, `lat` | shared session `started` (writer default); wall ms; session monotonic ms from offer start; `lat` = QPC µs around `refresh` + snapshot reads (excludes popup draw and record I/O) |
| `mv`, `sf`, `fe`, `lay`, `llay`, `mode` | `candidate_model_version` (ASCII, ≤48 else skip); `physical`; `tsf`; active Hangul layout id; resolved Latin id or omitted; layer language |
| `ok` | engine `completion`→`completion`; engine `correction`→`typo` (schema word) |
| `cause` | `none`→`none`; `substitution`→`physical-neighbour`; `transposition`→`transposition-rollover`; `rare_key_recall`→`rare-key-recall`; `omission`→`omission`; `doubling`→`doubling`; engine `insertion` (extra typed key) has no FE25 enum → `unknown` preserving position fields |
| `eu`, `ei`, `ep`, `ew`, `ed` | completion: `eu=none, ei=255, ep=none, ew=0, ed=0`; correction: `eu=key, ei=candidate_first_error, ew=typed key count` (5.4), `ep` derived, `ed=1` (radius 1). End-of-word omission with `ei >= ew` cannot pass `ei < ew`; falls back to `cause=unknown, eu=none` with a diagnostic counter |
| `gm` | engine guard bits 1/2 → `0x0001` distance-0-first; list bit 4 → `0x0002` suppress-when-valid |
| `fm`, `fq`, `cx`, `ec`, `sc` | bits only for finite engine features: `frequency`→`0x0001` (`fq=round(v*1e6)`), `context`→`0x0004` (`cx`), `edit_cost`→`0x0008` (`ec=round(v*1000)`); `sc=round(score*1e6)` clamped int32. MRU (`0x0002`), key frequency (`0x0010`), key recency (`0x0020`) stay clear with canonical sentinels (`mr=kr=4294967295`, `kf=0`, no `kh`); the engine exposes no MRU age or per-candidate key features (`distance0` is recorded via the guard) |
| `rk`, `on`, `oid`, `shown`, `oc` | provisional `rk=0, on=1, shown=1`; `oid` monotonic per TSF session; `oc` omitted on write → `pending`; transitions via settle/round-boundary |
| `oh`, `th`, `fh` | raw words passed transiently for HMAC only: `oh` = precomposed offered candidate; `th` = precomposed whole typed word; `fh` = final observed word on `retyped`. Never stored/logged/reported; `ph` omitted (engine exposes no previous word to TSF) |

`offer_validate_record` enforces the schema; nonzero writer results are skipped records, not typing
errors. A suppressed-valid empty list has no offered candidate, so TSF writes no fabricated `not-shown`
row; the list-level suppressed event has no writer entry point in #428 and remains open.

### 5.3 Round lifecycle and outcomes

A shown suggestion opens one round with a new `oid`. Before writing it, TSF settles any pending previous
round with `hunmin_offer_session_round_boundary(session, current_typed_word)` so the writer classifies
`dismissed` (hash equals `th`) or `retyped` (`fh` set) rather than `unknown`. TSF settles the pending
round whenever the composing word changes or the suggestion hides, even if no new offer is written
(margin suppression, FE18 abstain, no data, Hanja open, boundary). Outcomes:

- **chosen (tap or `HUNMIN_KEY_CANDIDATE_SELECT`):** `hunmin_offer_select` sets `sd` and marks other
  shown members `not-chosen`; `candidate_choose` replaces the held span; delivery is attempted; on
  acceptance TSF calls `round_boundary` immediately — the chosen candidate ends the word in TSF, so this
  is the boundary and the record becomes `kept` (`sd` and `dt`). On host delivery refusal TSF logs and
  settles `unknown` (never `kept` for text the document did not receive).
- **declined by typing on/boundary:** round boundary with the final typed word (`retyped` or `dismissed`);
  the typed word is delivered once by the normal path (FE4).
- **mode toggle/language switch:** settle pending seqs with `HUNMIN_OFFER_OUTCOME_MODE_SWITCHED` (`dt`
  to switch), no selection.
- **Hanja opened:** close suggestion, settle pending as `dismissed` (typed word unchanged, no selection),
  then suspend FE24 (2.2).
- **focus loss/abandoned/session end:** unsettled pending goes to `unknown` (`round_boundary(NULL)` or
  writer end); no `fh` is invented.
- **secure field:** the hook settles pending `unknown` preserving any `sd`, then suppresses; no offer is
  written while secure.

`oid` increments only when a round shows a candidate; hidden/abstained refreshes create no record or
`oid`.

### 5.4 Engine read-only accessors needed for FE25 completeness

The implemented candidate API lacks values needed by the schema and would be wrong on FE5 syllable-commit,
interim `take_word` and `word_cap` paths if reconstructed from the display: (1) the **whole typed word at
offer** for `th` and `retyped` comparison (the layer holds only the tail after `take_word`/syllable
commit); (2) the **typed key count** for `ew`/derived `ep` (physical causes use key units, not syllable
counts); (3) the whole-word text for `fh` at the final boundary. TSF must not add a second word buffer
(FE3). The design requires small append-only read-only accessors accepted in
`libhunmin/tests/abi/symbols.txt` (FE15), e.g. `hunmin_buffered_preedit_candidate_typed_word(l)`
(precomposed, empty unless a word exists) and `hunmin_buffered_preedit_candidate_typed_key_count(l)`. If
#461 is ruled not to touch the shared core, the fallback hashes only the layer display and counts TSF
keys, recorded as an incomplete FE25 field limitation on FE5/interim paths.

### 5.5 Ring capacity finding

#428 sized the 512-slot ring for ~5.2 % of keystrokes producing offers (~260 rounds/hour, ~118 min at one
candidate). #456 measured offers on ~95 % of non-empty prefixes; provisional one-candidate display writes
one record per offered key, so at ~5,000 keys/hour 512 slots hold only minutes of continuous typing. TSF
is boundary-only with no timer (#428), so without a sink or prompt reading the oldest records overwrite.
#461 live measurement must keep sessions short and read promptly or use an ingest sink when the shared
state adapter exists; the ring size/timer/offer sampling is #428/#464's decision and is recorded as a
risk, not changed.

## 6. Candidate data and lexicon loading

The artifact is licence-gated (B11, `docs/DESIGN-CANDIDATE-MODEL.md` §4.1): no file is committed under
`libhunmin/data/candidate/`, installed by CMake, packaged by the Windows installer, or staged beside the
DLL (existing TSF post-build/installer steps remove `data/candidate`; FE14 terms travel with the data).
The engine searches `<data dir>/candidate/lexicon.bin` under the active `hunmin_ctx` directory via
`hm_data_dirs`. TSF13 means one data directory wins (`HUNMIN_DATA_DIR`, else `<module>\data`, else
checkout climb); there is no additive chain.

For live measurement with public data built by `tools/build-candidate-lexicon.py` (public training
sources and a recorded licence only), the operator stages an out-of-tree data directory containing the
repository layouts/compose data plus the generated `candidate/` directory, sets `HUNMIN_DATA_DIR` for the
measured host process, and removes the staged data afterwards. For tier-F1 tests the setup builds a
temporary data directory from repository `layouts/` + `compose/` plus the synthetic fixture at
`libhunmin/tests/fixtures/candidate/candidate/`; the test binary's existing data staging keeps no
`candidate/`. Missing, unreadable, malformed or newer data, an unserved layout, or no composing key makes
`prepare`/`refresh` return 0: no popup, no offer record, composition unchanged (fail-closed).

## 7. Tests, build and live measurement

### 7.1 MSVC build and opt-out detection

Use the workspace MSVC recipe: engine `hunmin_static` from the top-level Visual Studio 2022 x64 Release
configure with `HUNMIN_MSVC_STATIC_RUNTIME=ON`, then standalone TSF configure with
`-DHUNMIN_STATIC_LIB=<build>/Release/hunmin_static.lib`. Default configure (`HUNMIN_OFFER_RECORD=OFF`)
must leave the TSF DLL free of offer markers:
`python3 tools/check-offer-optout.py --build-dir <tsf-build> <path>/hunmin-tsf.dll` plus the engine build;
the flagged configure adds `-DHUNMIN_OFFER_RECORD=ON`, compiles the shared writer, and its runtime-switch
OFF still creates no directory/key/ring/state; the TIP imports no dynamic VC runtime (`dumpbin
/DEPENDENTS`). The flagged build is a measurement build, not the default install payload.

### 7.2 Tier-F1 tests

New GTest cases join the existing `tsf-test` executable/registration (no new `add_test`), using staged
synthetic fixture data and the mock TSF document; FE25 cases compile under `HUNMIN_OFFER_RECORD` like the
existing secure-field offer test. Cases:

1. `sin3-p2-basic` physical completion: one shown candidate after keys, kind `completion`, no composition change/no insert until chosen; margin-suppressed refresh shows nothing.
2. typo correction: kind/cause/position/guard mapping; choosing delivers the corrected word once, clears layer/composition, records `kept`.
3. tap (`ChooseSuggestion`) and configured `HUNMIN_KEY_CANDIDATE_SELECT` choose; default `select_key=0` leaves Space/Enter/arrows unclaimed and Space delivers typed word once (FE4).
4. decline by another key settles previous round `retyped` with a different final word; boundary with unchanged typed word settles `dismissed`; no round stays `pending` across a new round/boundary.
5. Hanja coexistence: suggestion → Hanja key hides it, suspends FE24 (`candidate_count==0`), Hanja list keys/selection unchanged; closing Hanja resumes offers; selection key never chooses FE24 while Hanja is open.
6. FE18 Backspace after offer edits word, refresh abstains, no stale popup; FE23 context/document switch closes suggestion, clears context across documents, keeps it within a same-document view; focus loss/Deactivate settles; secure field writes nothing.
7. FE5 syllable commit and TSF interim: `take_word` moves finished syllables, offer matches delivered prefix, choose replaces only the in-flight span with multi-syllable or empty remainder, document prefix never rewritten; `word_cap` flush uses the same prefix filter.
8. missing data/unserved layout (`sin3-p2` vs `sin3-p2-basic`) gives no offers and unchanged typing; default build has no marker strings.
9. FE25 record integration under the flagged build: ring has `fe=tsf`, `sf=physical`, layout, kind/cause mapping, length/position/guard/feature fields, positive `lat`, no raw word bytes, kept/dismissed/retyped outcomes; `HUNMIN_OFFER_ENABLED=0` creates no file.

Existing engine/record gates remain `engine-candidate-model`, `engine-key-rule`,
`candidate-fixture-check` and `offer-*`. Run tier F1 in both delivery modes where the fixture selects the
mode (`ctest --test-dir <tsf-build> -C Release -L tier-F1`). No new registration is planned; if one is
added, measure `tools/ci-time-budget.sh build` first; even inside the existing registration measure the
wall time before pushing.

### 7.3 Live measurement without supplied prompt text

The usability round is passive: the maintainer runs the flagged TSF build with `HUNMIN_OFFER_ENABLED=1`
(and staged public candidate data), types their own normal work for a bounded session, turns the switch
off, and runs the count-only reader over `%LOCALAPPDATA%\hunmin\offer-ring` (plus the personal key log via
`--key-log` when enabled):

```sh
python3 tools/offer-record.py --ring "$LOCALAPPDATA/hunmin/offer-ring" \
    --key-log <key-log.jsonl> --out <report-dir>
```

No supplied text is required or requested, and no prompt sheet is used. The mechanism smoke is separate
and uses synthetic fixture words only: tier-F1 `tsf-test`, or `tools/tsf-devhost-round.py`/`ime-probe` on
a staged build with known keys. `tools/tsf-sandbox.ps1` is the same mechanism smoke when the sandbox
feature is healthy on this host; it is not a maintainer prompt and not a substitute for the
installed-build round.

The shared reader's report contains counts only (no words, hashes, session ids, paths or key ids). Record
`lat` gives offer-latency p50/p90; TSF also writes one numeric-only diagnostic line per consumed key to
the existing debug log (refresh µs, shown flag, reason code) so per-keystroke p50/p90 includes non-offer
keys; the report extracts only those numeric fields and never copies log text. Offer rate is shown rounds
per key (key-log join or numeric key count); accepted precision is `rounds_kept / rounds_selected`;
false-offer proxy is dismissed/retyped share among decided rounds by kind/guard/layout; backspaces saved
uses key-log backspace counts across sessions with/without kept offers (and `ed=1` on kept corrections as
the key-level bound). Report `meta.json` records build, public data-set hash, opt-in state and limits; no
personal text is exported or committed.

## 8. Risks, limits and open items

- **B11 licence/AI-Hub provenance:** no candidate artifact may be committed, installed or packaged until
  the maintainer rules; live measurement needs a separately staged public-data artifact; no restricted
  data in reports/tests.
- **#308 policy:** one-candidate display, the 250 milli marginal proposal, tap-only acceptance,
  thresholds, accept key and any settings row are provisional and unruled.
- **Layout mismatch:** TSF's default is `sin3-p2`, the served physical model is `sin3-p2-basic`; offers
  stay empty on the default until the layout is changed or a data task adds `sin3-p2`.
- **Missing engine fields:** whole typed word and typed key count (5.4) are required for correct
  `th`/`ew`/`ep`; without append-only accessors FE5/interim fields are incomplete.
- **Schema/enum gaps:** engine `insertion` and end-of-word omission cannot fit FE25 cause/position enums;
  they map to valid but lossy `unknown` fields until #428/#464 rule. The list-level suppressed-valid
  event has no writer entry point; MRU/key-frequency/key-recency bits stay clear (no engine values).
- **Ring capacity:** measured offer rates (~95 % of prefixes) versus #428's sizing can overwrite 512
  slots within minutes without a sink/timer; short measurement/read timing or shared sizing/timer work by
  #428/#464 is needed.
- **Interim timing/tap:** interim popup updates after the posted write (timer/next key), not during the
  key callback; a fast tap flushes pending writes, refreshes and matches row text before choosing, so a
  stale row is a no-op. `HunminCandWindow` click delivery on `WS_EX_NOACTIVATE` is unmeasured live;
  tier-F1 covers the choice path, not Win32 hit-testing.
- **Personal provider/sink:** TSF writes the ring; attaching the #428 engine state provider/sink
  (`hunmin_offer_frontend_set_sink`, `candidate_set_personal_state`) is outside this issue; public-only
  remains the baseline.
- **Live latency:** tier-F1 measures logic only; installed-build p50/p90 and interaction latency are
  `[person]`/device measurements pending the live round, and no result is claimed before it runs.
