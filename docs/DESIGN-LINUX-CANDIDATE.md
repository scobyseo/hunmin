# DESIGN-LINUX-CANDIDATE — candidate offers on fcitx5 and IBus (issue #462)

Status: **design proposal for #462; no code and no requirement or shared design change.** It designs the
Linux frontend side of FE24 (`docs/SPEC-FRONTEND.md`, one candidate model presented by every frontend) and
FE25 (the shared offer record) on fcitx5 and IBus. Requirement text stays in `docs/SPEC-FRONTEND.md`; the
engine model is `docs/DESIGN-CANDIDATE-MODEL.md` (#456, merged) and the record/writer is
`docs/DESIGN-OFFER-RECORD.md` (#428, merged). Show/select policy is #308 and stays open; Hanja/FE21
coexistence (#286) and the thin-adapter budget (FE11) constrain the design.

## 1. What exists, and the budget fact

The engine core (#456) exposes layer-scoped `hunmin_buffered_preedit_candidate_*` (`prepare`, `refresh`,
`count`, `text`, `kind`, `cause`, `first_error`, `guard`, `list_guard`, `feature`, `score`, `margin`,
`model_version`, `choose`, `context_clear`, `suspend`, `set_personal_state`) and classifier action
`HUNMIN_KEY_CANDIDATE_SELECT` (value 5). `candidate_text` is the commitment normal form (NFD conjoining
jamo); frontends already render/commit through `hunmin_text_precompose`. The offer system (#428) owns one
writer/ring/key/session/timer/secure hook in `frontends/common/offer/`; fcitx5 and IBus already call the
hook for secure fields, shutdown and the 60 s timer, but write no records yet, and the hook has no opt-in
setter or reset entry.

Both frontends present only Hanja today (fcitx5 `CommonCandidateList` + `HunminCandidateWord`; IBus
`IBusLookupTable` via `hunmin_state`'s sink and `candidate_clicked`/cursor vfuncs). **FE11 budget is
saturated (measured 2026-12-20 by `tools/check-frontend-invariants.py`): fcitx5 is 992/1000 code LOC, IBus
1000/1000.** New shared logic cannot live in either adapter.

## 2. Shared frontend seam (thin adapters, logic in engine)

Add one shared C module, proposed at `frontends/common/candidate/` (`candidate_frontend.h/.c`), compiled
into both frontends and treated like `frontends/common/offer` and `frontends/common/session` — outside the
adapter-owned files counted by FE11. It owns only frontend glue; ranking, guards, edit search, key rules
and replacement span stay in `libhunmin`.

- **Always compiled (no offer markers):** per-layer/context view state — engine layer pointer, effective
  options, copied precomposed display rows (text + index), selected index, open/closed state, previous
  committed word (FE25 `ph`), typed-key counter (FE25 `ew`), and a host callback table (deliver commit,
  publish/clear candidate window, report frontend id/surface/layout/latin-layout/mode).
- **Under `#ifdef HUNMIN_OFFER_RECORD`:** round bookkeeping and calls to the existing writer through the
  hook session: `oid`, per-candidate `seq[]`, offer time/typed word, `select`/`settle`/`round_boundary`,
  latency, opt-in/reset. The default build carries no offer markers and FE24 presentation still works
  without the FE25 build flag.
- **Adapter call surface (C functions, internal, not ABI):** configure options on layer build/change;
  `prepare` once off the key path; `after_feed`/`refresh`/`present`; `select(index)`;
  `dismiss(outcome, final_word)`; `suspend(1/0)`; `context_clear`; `secure`; `reset`; view accessors.
  Adapters keep only event mapping, candidate-surface rendering and key-action dispatch.

If implementation finds a missing engine field (§6.2), prefer a tiny append-only `libhunmin` accessor over
a second copy of word logic in an adapter.

## 3. Presentation, coexistence, keys and provisional policy

### 3.1 fcitx5

Reuse the one existing surface: `ic_->inputPanel().setCandidateList(std::make_unique<CommonCandidateList>())`
and `HunminCandidateWord`. Give `HunminState` one candidate owner enum (`none`/`hanja`/`fe24`); never two
lists, never a second panel. FE24 list: vertical, page at most `kMaxCandidatePageSize` (10), cursor 0,
text = precomposed candidate word, empty comment/detail; clear `auxDown` when FE24 is active so a Hanja
gloss cannot remain, and keep the <5.1.9 gloss branch Hanja-only. `HunminCandidateWord::select` routes by
origin: Hanja keeps `commitCandidate`/FE21/FE22; FE24 calls shared `select(index)` -> `candidate_choose` ->
commits `out.commit` through the existing commit point and clears list/preedit. `openCandidates()`/
`closeCandidates()` keep their FE21/FE22 behaviour and gain only the suspend calls in §3.3.

### 3.2 IBus

Generalize `hunmin_state`'s one candidate view (`cand` rows) with the same owner enum; `sink_candidates`
still builds one `IBusLookupTable` (page size 9, the host ceiling) from the existing accessors, so the host
panel is the only window. FE24 rows carry empty detail and clear the auxiliary text (`""`, invisible) so a
Hanja gloss does not persist. `hunmin_state_candidate_commit` and `hunmin_candidate_clicked` route by
origin: Hanja uses `hunmin_conversion_select`/FE22; FE24 uses shared `select(index)`. Host cursor/page
vfuncs continue through `hunmin_state_key`/the classifier; FE24 navigation is handled there. Key
translation stays IBus's (`hunmin_ibus_translate_key`); the Hanja trigger is `Hangul_Hanja`/`Control_R`
(F9 belongs to the client), unlike fcitx5's F9.

### 3.3 Hanja/FE21 coexistence and suspend

One window owner at a time. Opening any Hanja session (fcitx5 F9; IBus `Hangul_Hanja`/`Control_R`,
including FE22 reverse) first settles/closes any FE24 round (`dismissed` if the typed word is unchanged)
and calls `hunmin_buffered_preedit_candidate_suspend(l, 1)`. The engine immediately clears the cached
list/count (generation advances) and ignores the FE24 selection key, so no stale list survives into the
Hanja window. On Hanja close/finish/cancel, call `candidate_suspend(l, 0)`; FE24 refresh resumes on the
next key only, so closing Hanja does not pop a second window. FE21 span/step/cancel and FE22 reverse
semantics are untouched; a new layer or reset clears the flag; no frame carries both lists.

### 3.4 Key precedence, acceptance and provisional show policy

The shared classifier owns precedence; adapters obey it: (1) language key; (2)
`HUNMIN_KEY_CANDIDATE_SELECT` when an FE24 list is current/open and the configured select binding matches;
(3) `HUNMIN_KEY_CANDIDATE` for the open list's keys; (4) chord; (5) unmapped; (6) feed.

- **Selection action (`HUNMIN_KEY_CANDIDATE_SELECT`):** implement the handler now so #308 needs only an
  option value, but keep `candidate_select_key=0` (provisional default => classifier never returns it).
  Handler: choose the presented highlighted index (default 0); on success deliver `out.commit`, settle
  `kept`, clear the list; on `candidate_choose` returning 0 (stale) close/dismiss and re-run the normal key
  path without committing.
- **Existing list keys (`HUNMIN_KEY_CANDIDATE`) on an FE24 list:** Enter chooses the highlighted candidate
  (provisional existing candidate-window accept key); Escape closes/dismisses and keeps typed text;
  Up/Down/PageUp/PageDown move/no-op and stay open; Left/Right close/dismiss and decline to the client so
  the editor keeps its caret. Hanja list routing is unchanged (Left/Right step match length, etc.).
  Tap/click calls shared `select(index)`. Never auto-apply: only explicit tap/click or key selection
  replaces text.
- **Other keys:** a language key with an FE24 list settles `mode-switched` and closes before the switch;
  chord/unmapped/boundary closes and settles before the existing boundary flush; a feed key
  closes/settles the superseded round and feeds normally. Space stays the ordinary boundary when
  `candidate_select_key=0`, so declining keeps typed text.
- **Provisional options per layer until #308 rules:** `candidate_surface=0` (physical), `candidate_max=1`,
  `candidate_min_margin_milli=0`, `candidate_guard_dist0=1`, `candidate_guard_suppress_valid=0`,
  `candidate_edit_radius=1`, `candidate_select_key=0`. The frontend passes its configured values into
  these options and renders at most the returned list (clamped to 1..8 for the FE25 `on` bound); it does
  not re-rank or hide the engine's distance-0 exact entry (hiding it and pulling the next rank needs
  `candidate_max>=2` and is a #308 show-policy question).
- **Config surface per frontend:** fcitx5 `HunminConfig` rows (proposed) `CandidateEnabled` default true,
  `CandidateMax` default 1 (1..8), `CandidateMinMarginMilli` default 0, `OfferRecord` default false; IBus
  GSettings keys `candidate-enabled`, `candidate-max`, `candidate-min-margin-milli`, `offer-record`,
  exposed in the settings window. Defaults live only in config.h / the .gschema.xml; changes apply live
  and close a stale candidate window. No selection-key row until #308; FE17's five-row vocabulary is
  unchanged. Exact labels/wording and whether a disable toggle defaults on/off are open.

## 4. Refresh, invalidation, display and commit

### 4.1 Per-key and per-word flow

1. **Prepare once** per layer creation/rebuild, off the key path (context creation or background).
   Absent/malformed data returns 0 and is cached by the engine; no per-key load or repeated IO.
2. **On a successful FEED key:** settle any previous open FE24 round with the now-current observed word
   (or `mode-switched` on a language change; or boundary outcome on a boundary), then call
   `candidate_refresh`, timing only the refresh call on the shared monotonic µs clock, read rows through
   the engine accessors into the shared view (precompose for display), and present or close. A non-empty
   result replaces the existing list/window; 0 closes it. Empty results write no FE25 record (§5.2).
3. **Invalidation:** the engine invalidates its list on process_key, boundary commit, reset, external
   text, layout/mode change, context clear, option change and personal-state change. Adapters never cache
   candidate text across a key: every key/boundary/focus refreshes or closes the view. `candidate_choose`
   returns 0 for a stale index and changes nothing; the frontend closes/dismisses and does not commit.
4. **Display/commit:** composing text remains the layer's existing display (preedit); FE24 does not
   rewrite it. Choosing replaces the eligible layer-held span through `candidate_choose` and returns the
   replacement in `out.commit` (FE4 one delivery per word; FE5/FE18 span rules inside the engine). Word
   mode replaces the whole word and clears composition; syllable mode keeps earlier delivered syllables as
   `client_prefix`, filters at syllable boundaries and returns only the remaining suffix (possibly empty),
   so the client keeps the delivered prefix. The frontend delivers `out.commit` once through its existing
   commit point and clears preedit/list. After FE18 Backspace, `refresh` returns 0, so the window closes
   and the round settles from the changed word.
5. **Focus/context change (FE23):** fcitx5 `HunminAdapter::reset`/activate/deactivate and IBus
   `focus_out`/`reset` keep their flush/reset contract, then settle/close the FE24 round from the observed
   flushed word (or `unknown` if unobserved), call
   `hunmin_buffered_preedit_candidate_context_clear(l)` to drop the engine's previous-word ring, and clear
   the helper's previous word so no note crosses documents. Secure fields run the hook secure transition
   first (settles pending `unknown` preserving `sd`, suppresses writes), then reset; no FE24 record or
   window is created there.
6. **Layout/mode/config change:** settle `mode-switched` on a language change, otherwise dismiss; the
   rebuilt layer gets prepare/options again and a cleared previous-word ring.

### 4.2 Differences between fcitx5 and IBus

| dimension | fcitx5 | IBus |
|---|---|---|
| candidate window | adapter owns `CommonCandidateList`; page <=10 | host panel owns `IBusLookupTable`; page 9 |
| key source | `Key`/keysym -> `hunmin_key_event` | keyval/state via `hunmin_ibus_translate_key` |
| Hanja trigger | F9 | `Hangul_Hanja` / `Control_R` (F9 not ours) |
| preedit channel | client preedit or panel preedit branch | one `UpdatePreeditText` channel |
| window-open flag | `candidateActive()` true for Hanja or FE24 | `hunmin_state_candidates_open()` true for Hanja or FE24 |
| click/select | `HunminCandidateWord::select` | `candidate_clicked` vfunc |
| focus/reset hook | per-input-context `HunminAdapter::reset` | engine `focus_out`/`reset` |
| detail/aux | FE24 empty comment/auxDown | FE24 empty aux text, empty detail |

Semantics, classifier precedence, engine options, FE25 fields and outcomes are shared; only `fe`
(`fcitx5`/`ibus`) and the host differences above differ.

## 5. FE25 record integration

### 5.1 One writer, no raw text, opt-in/reset

- Only the shared helper calls the existing writer (`hunmin_offer_write`, `hunmin_offer_select`,
  `hunmin_offer_settle`, `hunmin_offer_session_round_boundary`, `hunmin_offer_session_reset`) through
  `hunmin_offer_frontend_session()`. Adapters never encode records, touch the ring/key/lock or duplicate
  the writer. Raw words are passed transiently for HMAC in `hunmin_offer_input` and never stored or
  logged by the helper; helper buffers clear at settle/secure/reset/shutdown.
- **Normal form:** engine candidate text and layer display are NFD jamo; the data files, display and
  client text are precomposed. FE25 hashing expects precomposed UTF-8 and `retyped` compares `fh` with
  `th`, so the helper precomposes offered/typed/previous/final words with `hunmin_text_precompose` before
  passing them transiently. Other normalisation/case folding is forbidden. Pin this with a vector test.
- **Clock/session:** use the shared session (`hunmin_session_started`, `now_ms`, `now_us`, `wall_ms`):
  offer `t`/`wt` at offer, `sd`/`dt` in ms, `lat` in µs around only the engine refresh. `oid` is
  monotonic per process session. The writer keeps one pending round (one `oid`, up to eight seqs), so
  focus/context change settles the old round before another context offers; never interleave rounds from
  two input contexts.
- **Opt-in:** `HUNMIN_OFFER_RECORD` must be compiled in and both the stored per-frontend switch
  (`OfferRecord`/`offer-record`, default false) and the runtime gate must be on; preserve
  `HUNMIN_OFFER_ENABLED` as the test/harness override (`0` forces OFF, `1` enables in tests). Extend the
  shared hook with `hunmin_offer_frontend_set_opt_in(int)` and `hunmin_offer_frontend_reset()` (common C,
  not libhunmin ABI): reset calls `hunmin_offer_session_reset` and clears helper local round/previous
  word; reachable from the IBus settings window and a documented fcitx5 row/action (exact UI wording
  open). OFF/secure creates no directory/key/ring/timer; the default-build marker scan (`offer-optout`)
  stays green. Keep the existing 60 s timer hook; registering an engine state sink remains the #456 seam
  (no sink => final records stay in the ring for the reader/later ingest; never a second writer).

### 5.2 Field mapping and the gaps that need explicit mapping

| FE25 field | source / mapping |
|---|---|
| `fe`,`sf`,`lay`,`mode` | `"fcitx5"`/`"ibus"`, `"physical"`, active layout id from layer, `"hangul"` |
| `llay` | frontend's configured Latin layout id, omitted if none |
| `s`,`wt`,`t`,`oid`,`rk`,`on`,`shown` | shared session/helper; provisional `on=1`, `rk=0`, `shown=1`; display max set as engine `candidate_max` so no `not-shown` row is needed |
| `ok` | engine `completion` -> `completion`; `correction` -> `typo` |
| `cause` | `none`->`none`; `substitution`->`physical-neighbour` (or `onscreen-neighbour` on screen); `transposition`->`transposition-rollover`; `rare_key_recall`->`rare-key-recall`; `omission`->`omission`; `doubling`->`doubling`; engine `insertion` has **no schema-1 value** -> provisional `unknown`; other -> `unknown` |
| `eu`,`ei`,`ep`,`ew`,`ed` | completion: `none`,255,`none`,0,0. Typo known cause: `eu=key`, `ei=candidate_first_error`, `ew=typed key count` counted by the helper since word start (reset on boundary/choose/context clear; refresh already fails closed after Backspace), `ep` derived (`ei==0` start; `ei==ew-1 && ew>1` late; else middle), `ed=1` (live radius 1; 255 only if unknown/position unavailable) |
| `gm` | **map engine guard bits, do not OR them:** distance-0-first (`guard(i)&2` or `list_guard&1`) -> `0x0001`; suppress-valid (`(guard(i)\|list_guard)&4`) -> `0x0002`. Engine bits are 1/2/4 and FE25 rejects bit 4 |
| `fm`,`fq`,`cx`,`ec`,`mr`,`kf`,`kr`,`kh`,`sc` | `frequency`->`0x0001`, `fq=round(x*1e6)`; `context`->`0x0004`, `cx`; `edit_cost`->`0x0008`, `ec=round(x*1000)`; `sc=round(score*1e6)`, saturating to int32/uint32. Engine `recent` is a 0/1 flag, not MRU age: keep MRU bit clear with `mr=UINT32_MAX` until the engine/provider supplies age. `distance0` has no `fm` bit (it is in `gm`). Key freq/recency `0x0010`/`0x0020` are not exposed by the current candidate API: bits clear, `kf=0`, `kr=UINT32_MAX`, no `kh` |
| `mv` | `candidate_model_version` (non-empty when data loaded), verified allowed ASCII/48 cap |
| `oh`,`th`,`ph`,`fh` | offered candidate precomposed; typed composing word precomposed; `ph` last committed word observed by the helper in the same document, cleared on focus/context/reset; `fh` observed final word when retyped/reverted |

**Cross-design gaps, recorded not hidden:** (a) engine cause `insertion` has no FE25 schema value —
provisional `cause=unknown, eu=key, ed=1` keeps position fields usable; adding `"insertion"` belongs to a
#428 schema revision. (b) `DESIGN-CANDIDATE-MODEL.md` §6.2 promises a list-level suppressed-valid event
with guard bit 4 and no offered hash, but schema-1 has no such row and the writer accepts only per-offer
pending/not-shown: this design writes nothing for an empty list and leaves that event to #428. (c) engine
`candidate_guard` values differ from FE25 `gm` bit meanings — the table above is the required translation
and must be pinned by a test.

### 5.3 Outcomes and latency

- **Offer:** each shown candidate is written `pending` under one new `oid`; the previous open round is
  settled first via round boundary so its outcome is `dismissed` (same typed word), `retyped` with `fh`
  (changed word) or `mode-switched`.
- **Selection:** on a successful `candidate_choose`, call `hunmin_offer_select(seq, sd)` then settle
  `kept` with `dt` at the same event. On these frontends the chosen replacement commits and clears
  composition immediately (FE24), so there is no selected-uncommitted window: `dt` is the delivery time
  and `sd` is preserved; `backspace-undone` is not observable after the commit (a later BackSpace is a
  new event), an explicit Linux difference from the Android/TSF pending model. Other shown members become
  `not-chosen` through the writer's select.
- **Dismiss/close:** Escape, Hanja key, window close without edit, or space boundary with unchanged typed
  word -> `dismissed`; typing on/Backspace word change -> `retyped` with observed final word; secure
  entry -> existing hook settles `unknown` preserving `sd`; shutdown/session end -> existing hook settles
  selected `kept` / unselected `unknown`. The helper never writes a second settlement after the hook;
  stale settles are writer no-ops.
- **Latency:** `lat` is the measured `candidate_refresh` duration in µs on the shared monotonic clock;
  writer lock/ring IO is outside `lat`. Report `hunmin_offer_session_skipped_locked` separately; if
  writer key-path cost matters, measure it separately rather than inflating `lat`.

## 6. Data, licence and failure fallback

No `libhunmin/data/candidate/` artifact is committed, installed or packaged (the B11 licence/AI-Hub
ruling is open; FE14 requires terms/provenance to travel with any future data). Frontends embed no data,
parser, path or per-layout branch (FE12): the engine already searches `hm_data_dirs` (`HUNMIN_DATA_PATH`
colon-separated plus the installed data dir) for `candidate/lexicon.bin` and layout/surface files. Tests
and live probes use the synthetic fixture under `libhunmin/tests/fixtures/candidate` as a second data
dir, or an out-of-tree directory supplied by `HUNMIN_DATA_PATH`. Missing/malformed/newer data means
`candidate_prepare=0`, `refresh=0`, no candidate window and no FE25 record; typing, Hanja/FE21 and FE23
behaviour are unchanged, and absent data is a normal cached state (no per-key retry/log spam). A
layout/surface without data (including shipped default `sin3-p2` and physical `dubeolsik` until key
indexes exist) offers nothing; `sin3-p2-basic` is the served physical layout.

## 7. Tests, verification and live measurement

### 7.1 Test plan

- **Engine/record baseline (existing):** `engine-candidate-model`, `candidate-fixture-check`,
  `engine-key-rule`, `offer-record-vector`, `offer-ring-test`, `offer-state-selfcheck`, `offer-hook-test`,
  `offer-record-selfcheck`, `offer-optout` stay green.
- **New shared glue test (no frontend host, synthetic fixture, writer compiled in unconditionally):**
  option mapping, prepare/refresh, choose span in word and syllable modes, suspend against Hanja,
  context clear on focus/secure, FE25 field mapping (cause/guard/feature/unit/NFC hashing), round outcomes
  (`pending`/`kept`/`dismissed`/`retyped`/`mode-switched`/`unknown`), no raw word bytes in ring/report,
  OFF/secure creating no files. Register tier-A after `tools/ci-time-budget.sh build`; expected
  sub-second, not a slow registration.
- **fcitx5 D2 (`engine-d2-ui`):** with fixture via `HUNMIN_DATA_PATH` and layout `sin3-p2-basic`, assert
  the FE24 window is the existing `candidateList` with one entry, tap/Enter replaces once and clears
  preedit/list, Escape/decline keeps typed text, F9 suspends/replaces/reopens with Hanja, word vs
  syllable span, FE18 Backspace closes, focus/reset clears context, secure field creates no window/record,
  and a layout without data opens nothing. Offer-record assertions run in an offer-enabled build or a test
  target compiled with the writer; default addon build still tests presentation.
- **IBus D1/D2 (`engine-d1-ibus`, `engine-d2-ibus-ui`):** same cases at the sink/view level and over the
  private bus: one `IBusLookupTable` with page 9, click/Return/Down/Escape,
  `Hangul_Hanja`/`Control_R` suspend and reopen, `focus_out`/`reset`, `set_content_type(PASSWORD)`
  suppression, and (flag-on build) schema-valid ring records via the shared writer. Keep the bus test cost
  bounded; do not add a slow D3 registration unless measurement justifies the budget.
- **Structural/doc gates:** `PYTHONUTF8=1 python3 tools/check-frontend-invariants.py` (both adapters
  <=1000; update anchors only for a real move, never shave tests), `tools/check-offer-optout.py` on the
  default build, `docs-lint.py`, `req-map`.

### 7.2 Paired Linux verification and live measurement

Host **`lancolga-remote`** (measured 2026-12-15 per workspace notes: Ubuntu x86_64, 12 cores, cmake 4.4.4,
gcc 15.2, Fcitx5Core 5.1.19, Xvfb and `dbus-run-session` present, **Ninja missing** — use
`-G "Unix Makefiles"`). Check IBus availability first (`pkg-config --modversion ibus-1.0; command -v
ibus-daemon`); if absent there, run the IBus half in the repo's `ibus-jammy` CI job (Ubuntu 22.04, IBus
1.5.26) or on `Bonkeun-Desktop`, naming that host with the figure.

```sh
cmake -S . -B build-462 -G "Unix Makefiles" -DHUNMIN_OFFER_RECORD=ON
cmake --build build-462 -j12
ctest --test-dir build-462 -j12 -LE slow --output-on-failure
ctest --test-dir build-462 -j12 \
  -R 'engine-candidate-model|candidate-fixture-check|offer-|engine-d2-ui|engine-d2-ibus-ui' \
  --output-on-failure
```

- **Xvfb/dbus smoke:** reuse the D3 harness shape (`tests/e2e/run-d3.sh` with
  `HUNMIN_D3_CLIENT=candidate` / `HUNMIN_D3_HOST=ibus`) or a small probe script following
  `tools/repro-f9-candidates.sh`/`tools/ibus-gloss-probe.sh` (private Xvfb + `dbus-run-session` + fixture
  `HUNMIN_DATA_PATH`), driving the real fcitx5 addon and IBus engine: assert the existing window/list
  opens, selection commits expected text, Escape/decline keeps text, Hanja still opens after suspend.
  Planned as a tool procedure, not a new slow ctest registration unless the budget measures and allows it.
- **Live counts (host named, no text):** with the flag-on build, `HUNMIN_OFFER_ENABLED=1` and a scratch
  `XDG_STATE_HOME`, run the probe keys through both frontends (fixture first; an out-of-tree
  licence-cleared artifact when the maintainer supplies one), then `PYTHONUTF8=1 python3
  tools/offer-record.py --ring <state>/hunmin/offer-ring --out <outdir>`. Report host, model version,
  artifact kind, `lat` quantiles, rounds shown/selected/kept/dismissed/retyped, offer rate and
  `skipped_locked`; the reader never prints text. Real-desktop latency/acceptance remain `[person]`
  pending a licence-approved real artifact and maintainer live use.
- **CI budget:** run `tools/ci-time-budget.sh build` before adding any ctest registration (inner loop
  `-LE slow` 30 s, slow `-L slow` 60 s); if the new glue test pushes a budget, trim cases rather than
  dropping coverage, and do not add slow D3 lanes without a fresh measurement.

## 8. Risks, limits and what remains open

1. **FE11 budget:** both adapters are at the ceiling (992/1000, 1000/1000); the shared C module and
   minimal call sites are required. If wiring still exceeds 1000, options are moving more shared
   presentation glue out of the adapter files (a real refactor, not shaving tests) or a maintained
   ruling; not silently hiding code.
2. **#308 show/select policy:** one-candidate default, margin default 0, Enter/tap provisional acceptance,
   no auto-apply and no selection-key row are provisional; final counts, thresholds, hiding the
   distance-0 entry and the selecting key remain the maintainer's ruling.
3. **Licence/provenance gate:** no candidate artifact ships until the B11 ruling; real-data
   latency/acceptance and installed defaults wait on it. Fixture/out-of-tree probes prove wiring, not
   model quality.
4. **Engine API gaps:** `ew`/typed word/previous word/MRU age/key features are not all exposed by the
   current candidate API; the design uses a shared helper counter and observed last word and leaves
   MRU/key-feature bits clear. `insertion` cause and list-level suppressed-valid event have no schema-1
   representation; these cross-design gaps need validation/#428/#456 agreement before implementation
   freezes fields.
5. **Linux outcome difference:** selected candidates commit immediately, so `backspace-undone` is not
   observable; `kept` settles at the choose event with `dt`/`sd`. Confirm acceptable to FE25 semantics.
6. **Performance/IO:** refresh latency is on the key path; `prepare` must run off it to avoid a cold
   first-key hit; writer lock/ring IO on offer is outside `lat` and must be measured separately; multiple
   fcitx5 input contexts share one process pending round and must settle on focus change.
7. **Other layouts/English:** only data-served pairs offer candidates; no frontend code should branch on
   layout; English completion is out of scope until measured and ruled.
