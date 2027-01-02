# DESIGN-LINUX-CANDIDATE — candidate suggestions on fcitx5 and IBus (issue #462)

Status: **design revision 3 (2026-12-20) implemented on task branch `task/462-linux-candidate-offer`
(shared C glue under `frontends/common/candidate`, fcitx5 and IBus adapters/config/GSettings/UI,
tests; no requirement or shared design change); branch merged master #473 (`#461` TSF, #467
interfaces).** Merged #467/#473 provides the append-only core accessors, delete-all fix, schema-2
suggestion record contract and the NF/omission/insertion schema decisions; `candidate_prev_word` was
not added, so optional `ph` is omitted (schema-valid). The one-line `hm_cand_on_reset` suspended-clear
core fix is **carried on this branch only** (not yet in merged master #467/#473; scope to confirm with
the core owner). **FE11 (amended 2026-12-24, #490):** design ownership is the constraint
(`docs/SPEC-FRONTEND.md` FE11, `docs/DESIGN-FRONTEND.md` §11): adapters own host integration only,
shared behaviour has one home in `libhunmin` or `frontends/common`, and adapter code LOC is an
advisory review signal rather than a pass/fail budget. The earlier >=100 headroom target is therefore
retired; no FE11 ruling is outstanding. It designs the Linux frontend side of FE24
(`docs/SPEC-FRONTEND.md`, one candidate model presented by every frontend) and FE25 (the shared
suggestion record) on fcitx5 and IBus. Requirement text stays in `docs/SPEC-FRONTEND.md`; the engine
model is `docs/DESIGN-CANDIDATE-MODEL.md` (#456, merged), the TSF side is
`docs/DESIGN-TSF-CANDIDATE.md` (#461, merged #473) and the record/writer is
`docs/DESIGN-SUGGESTION-RECORD.md` (#428, merged). **Current gates:** #308 show/select policy
(provisional defaults only), #468 FE25-INGEST contracts merged in
master #474; production engine-sink/live-key wiring landed in the 2026-12-22 #468 frontend wiring branch (shared candidate glue now binds/syncs the sink, attaches the layer, prepares layouts, queues live keys, fires ingest triggers and writes base `mv`). The **2026-12-24 live real-stack measurement** on `scoby-Swift-SFE16-43` (fcitx5 5.1.19 + IBus 1.5.34, private Xvfb/D-Bus, committed artifact, `HUNMIN_SUGGESTION_INGEST=0` unbound capture) is recorded in `docs/IMPLEMENTATION-462.md`; the earlier paired-host unavailability below is historical. TSF #461 is merged (#473); Android #463 remains open. The AI Hub part
of B11 is resolved by the maintainer ruling of 2026-12-21 (`docs/DESIGN-CANDIDATE-MODEL.md` §4.1:
derived candidate data distributable with source attribution, raw originals not; the derived
artifact is committed under `libhunmin/data/candidate/` with `LICENSE.md`/`meta.json` attribution
(`docs/IMPLEMENTATION-456.md`)).

## 1. What exists, and the budget fact

The engine core (#456, merged with the #467 accessor fixes) exposes layer-scoped
`hunmin_buffered_preedit_candidate_*` (`prepare`, `refresh`, `count`, `text`, `kind`, `cause`,
`first_error`, `guard`, `list_guard`, `feature`, `score`, `margin`, `model_version`, `choose`,
`context_clear`, `suspend`, `set_personal_state`, plus `candidate_typed_word` and
`candidate_typed_key_count`) and classifier action `HUNMIN_KEY_CANDIDATE_SELECT` (value 5).
`candidate_text`, layer display and `choose` commit output are NFD conjoining jamo; frontends
render/commit through `hunmin_text_precompose`. The merged core does not expose the previous
context-ring word (`candidate_prev_word` was not added), so optional FE25 `ph` is omitted. The
suggestion record system (#428/#467) owns one writer/ring/key/session/timer/secure hook in
`frontends/common/suggestion/` with opt-in, reset, secure and sink seams; #462 Linux glue records
schema-valid rounds and the 2026-12-22 #468 frontend wiring now binds/syncs the production engine
sink from that shared glue, attaches the layer, prepares layouts, queues live keys and fires the
ingest triggers and 15 s timer.

Both frontends present Hanja and FE24 through their existing surfaces (fcitx5 `CommonCandidateList` +
`HunminCandidateWord`; IBus `IBusLookupTable` via `hunmin_state`'s sink and
`candidate_clicked`/cursor vfuncs). **Before #462 the FE11 budget was saturated (measured 2026-12-20
by `tools/check-frontend-invariants.py`): fcitx5 992/1000 code LOC, IBus 1000/1000.**
`check-frontend-invariants.py` now reports fcitx5 **968** code LOC and IBus **998** code LOC (2026-12-25 advisory; the earlier 927/917 figures are historical);
those figures still include 59 excluded `trace/` LOC on each side plus
compaction, so removing the trace relocation leaves even less. FE11 is therefore an open maintainer
ruling, not a settled acceptance gate.

## 2. Shared seam, FE11 budget plan and core accessor blockers

### 2.1 Shared module and FE11 structural plan (BLOCK-1; approved and implemented)

Add one shared C module, proposed at `frontends/common/candidate/` (`candidate_view.h/.c`,
`candidate_frontend.h/.c`), compiled into both frontends, outside the adapter-owned files counted by
FE11 (like `frontends/common/suggestion` and `frontends/common/session`). It owns only frontend glue; ranking,
guards, edit search, key rules and replacement span stay in `libhunmin`.

- **Always compiled (no suggestion-record markers):** one authoritative candidate view per layer/context: owner enum
  (`none`/`hanja`/`fe24`), row list (text + candidate index) and cursor, open/closed state, suspend
  bookkeeping, Hanja/FE24 key-action routing helpers, and host callbacks (deliver commit, publish/clear
  candidate window, report frontend id/surface/layout/latin-layout/mode). **It stores no raw word copies,
  no typed-word buffer and no typed-key counter**; those come from the engine (§2.2).
- **Under `#ifdef HUNMIN_SUGGESTION_RECORD`:** round bookkeeping and calls to the existing writer through the
  hook session: `oid`, per-candidate `seq[]`, suggestion time, `select`/settle/round-boundary, latency,
  opt-in/reset. The default build carries no suggestion-record markers; FE24 presentation still works with the FE25
  build flag off.
- **Adapter call surface (C functions, internal, not ABI):** configure options; `prepare` off the key
  path; `after_event`/`refresh`/`present`; `select(index)`; `dismiss`; `suspend(1/0)`; `context_clear`;
  `secure`; `reset`; view accessors. Adapters keep only event mapping, native candidate-widget
  construction and key-action dispatch.

**The structural move was approved and implemented on this branch.** Plan:
1. Move shared candidate ownership/rows/cursor/key routing out of both adapters into
   `frontends/common/candidate`: IBus `hunmin_state.c`'s `cand_row`/`candidates_clear|fill|notify|close`/
   `candidates_close_if_open`/`handle_candidate_key`/`hunmin_state_candidate_*`/open-flag logic and
   fcitx5 `HunminState`'s owner/cursor/FE24 row and suspend routing. IBus keeps only engine/context/secure/
   focus glue; fcitx5 keeps `HunminCandidateWord`, `CommonCandidateList` construction and capability-gated
   FE22 surrounding-text calls. The engine-owned `hunmin_conversion *` conversion session and FE22
   selection metadata (selected text/offset/nchars, platform surrounding-text capability) stay
   adapter-owned; the shared view stores owner/rows/cursor and reaches them through host callbacks, so the
   headroom estimate stands. One view store removes IBus's duplicate `cand` rows and frees well over 100
   IBus code LOC and an estimated 40-60 fcitx5 code LOC.
2. Move IBus settings schema reading/application for the new rows (and existing row application
   helpers/declarations) into `frontends/ibus/store/`, which is already deliberately outside counted
   `src/`; the counted adapter holds no settings implementation. This was approved and implemented.
3. Keep the five fcitx5 candidate/suggestion config rows (`CandidateEnabled`, `CandidateMax`,
   `CandidateMinMarginMilli`, `SuggestionRecord`, `SuggestionReset`) in `config.h` as compact one-line `Option` rows.
4. Acceptance before FE24 functional code merges: `PYTHONUTF8=1 python3
   tools/check-frontend-invariants.py` reports both adapters <=1000 with measured headroom for the
   planned call sites (target >=100 code LOC headroom each; if not met, propose a further shared move
   or obtain a maintainer FE11 ruling rather than shaving tests or splitting hidden files).
   **Measured on this branch (2026-12-25): fcitx5 968 code LOC (headroom 32), IBus 998 code LOC (headroom 2) — NOT accepted as settled (below the >=100 target); earlier 927/917 figures are historical.** Those figures include 59 code LOC in each
   new `trace/` unit (`frontends/fcitx5/src/trace/fcitx_trace.cpp`, `frontends/ibus/src/trace/diag.c`,
   both compiled only under HUNMIN_TRACE) and line compaction; excluding the trace relocation leaves
   less headroom still. Shared candidate helpers (`precompose_dup`,
   config apply, Hanja begin/select/step) moved into `frontends/common/candidate`, IBus settings
   surface/implementation into `frontends/ibus/store/`, and the dead `closeCandidates`/candidate-word
   branches were removed (structural anchors updated only for those real moves); I2/I3 (one
   `commitString` in the feed block, one feed, boundary from classifier), I8 (LOC) and I9 (no forward
   surrounding-text access) keep their meaning. The FE24 select path commits through a `HunminState`
   method defined outside the `hunmin_key_event ev{}`..`void reset()` anchor block (like
   `commitCandidate`), so no second `commitString` enters the anchored region. **Outstanding: a
   maintainer FE11 ruling on whether the trace-unit exclusion/compaction is accepted, or a further
   genuinely shared move before merge.**

### 2.2 Core seam items CORE-1 (BLOCK-2 and BLOCK-5 core half; owner #456/core; merged #467)

> **Superseded 2026-12-26 (issue #509):** the delete-all/`keys_unreliable`/
> candidate `keys_bad` and partial-Backspace abstention rules in this section
> are the pre-#509 mechanism, retained as measurement history. Current
> mechanism is `docs/DESIGN-BACKSPACE-SNAPSHOT.md`; requirement is
> `docs/SPEC-FRONTEND.md#§FE18` (2026-12-26 amendment).

The #467 prerequisite merged the append-only `libhunmin` accessors (with `symbols.txt` acceptance)
that #462 uses to fill FE25 word facts without violating FE3 ("no frontend holds a word buffer");
`candidate_prev_word` was not added, so optional `ph` stays omitted:

| proposed symbol | contract |
|---|---|
| `const char *hunmin_buffered_preedit_candidate_typed_word(const hunmin_buffered_preedit *l)` | **raw composing typed word** in commitment normal form (NFD): `client_prefix` delivered syllables plus the layer-held word/in-flight preedit — not `display()`, which may apply `judged_display`/autoswitch substitution; `""` when no word/composing key. Layer lifetime; frontend passes borrowed pointer transiently for FE25 hashing only. Covers `th` in word and syllable modes. |
| `int hunmin_buffered_preedit_candidate_typed_key_count(const hunmin_buffered_preedit *l)` | length of the engine's reliable whole-word canonical `word_keys` sequence (including keys whose syllables are in `client_prefix`); **0 when there is no word or the key log is unreliable** (candidate `keys_bad`, layer `keys_unreliable`, or an invalid key token). After the delete-all fix below, a new word starts with a reliable nonzero count. Covers FE25 `ew` without a frontend counter. |
| `candidate_prev_word` (optional, **not added by #467; `ph` omitted**) | most recent word in the engine's context ring converted to the same commitment normal form as `candidate_typed_word` (the ring stores NFC internally; the accessor supplies the NFD form), or `""`; lifetime layer. Covers optional FE25 `ph`; clearing follows the ring's existing rules (reset, `context_clear`, layout/mode/language, external text, word-cap flush, boundary updates, choose updates). Using the ring for hashed `ph` conflicts with `DESIGN-CANDIDATE-MODEL.md` §2.1's sentence "never written to FE25"; #456/#428 must amend that shared sentence to permit an optional HMAC hash of the last context word while the ring itself is never persisted or written raw. |
| `int hunmin_buffered_preedit_candidate_edit_ops(const hunmin_buffered_preedit *l, int i)` (future-proofing; optional under radius 1) | edit count for candidate `i`; `ed=1` for live radius-1 typo candidates, 0 completion. Needed only when radius >1 ever ships. |

Core fixes: **(a) `hm_cand_on_reset` clears `suspended` (see §3.3) is carried on this branch only
(`libhunmin/src/candidate.c`) and is not in merged master #467/#473 yet — merge/confirm with the core
owner.** (b, merged #467; **pre-#509 Backspace/delete-all rule, superseded 2026-12-26 by `docs/DESIGN-BACKSPACE-SNAPSHOT.md` and the FE18 amendment, retained as history**) **FE18 Backspace emptying the whole composing word must clear the whole layer word state** — in word
mode when `word_pop_char()` leaves the buffered word and engine preedit empty, and in syllable mode when
the in-flight preedit becomes empty while candidate `client_prefix`/prefix length is also zero. The fix
clears `word_clear` (`wordlen`/`nstates`/`pending_restore`), raw reading log via `keys_clear`
(`l->keylen = 0`), `l->keys_unreliable = false`, and candidate `clear_word_state` (`nwkeys = 0`,
`keys_bad = false`, `prefix_len = 0`, held-span/prefix state), then invalidates the candidate list. Partial
Backspace (composing word still non-empty; pre-#509 rule, superseded 2026-12-26 by `docs/DESIGN-BACKSPACE-SNAPSHOT.md`) keeps `keys_unreliable`/candidate `keys_bad` and abstains until
a boundary. Without the raw-log clear, `candidate_typed_key_count` returns 0 for the new word while typo
suggestions exist (`ew=0` invalid for `eu=key`) and MODES readings abstain on deleted-word keys; add the
delete-all -> new-word typo-correction + FE25 record test. If the maintainer declines the accessors, the
design cannot claim FE3 compliance: the only fallbacks are omitting optional `ph`, or an explicit FE3
exception for a bounded zeroized raw buffer with proved equivalence for `th`/`ew`; both require a ruling,
so they are not silently designed around.

## 3. Presentation, coexistence, keys and provisional policy

### 3.1 fcitx5

Reuse the one existing surface: `ic_->inputPanel().setCandidateList(std::make_unique<CommonCandidateList>())`
and `HunminCandidateWord`. `HunminState` uses the shared view's owner enum (`none`/`hanja`/`fe24`), rows
and cursor; `updateCandidateList()` builds the list from the shared view for FE24 (text precomposed,
empty comment/detail) while Hanja keeps its conversion rows. `HunminCandidateWord` carries only the
shared view row index (`row_`); `select()` routes Hanja to `commitCandidateRow`/FE21/FE22 and FE24 to
a `HunminState` select method (outside the invariant anchor block) that resolves the candidate index
and consumed bytes from the shared view at select time, calls shared `select(index)` ->
`candidate_choose` -> delivers `out.commit` once -> clears list/preedit. `openCandidates()` keeps FE21/FE22 behaviour and `cancelConversion`/`reset` cancel active
conversions; the suspend calls in §3.3 stay explicit. FE24 list: vertical,
page <=10, cursor 0, clear `auxDown` so no Hanja gloss remains; <5.1.9 gloss branch stays Hanja-only.

### 3.2 IBus

The shared view is the single authoritative row/cursor store for both Hanja and FE24; `hunmin_state`'s
candidate accessors and open flag delegate to it (no second `cand_row` store or cursor). `sink_candidates`
still builds one `IBusLookupTable` (page 9, host ceiling); FE24 rows carry empty detail and clear the
auxiliary text so no Hanja gloss persists. `hunmin_state_candidate_commit` and `hunmin_candidate_clicked`
route by owner: Hanja uses `hunmin_conversion_select`/FE22; FE24 uses shared `select(index)`. Host
cursor/page vfuncs and `handle_candidate_key` route through the same view/owner branch. **Closing the FE24
view must not cancel an active Hanja conversion and closing Hanja must not clear FE24 state**; owner
checks in the close helper replace the current unconditional `hunmin_conversion_cancel`. On FE24 Left/
Right the engine returns 0 (declined) after closing/dismissing, never 1; fcitx5 must not
`filterAndAccept()` for that key. `ev.candidates_open` is true only while the owner view is active and
current: Hanja conversion/list open, or FE24 row present with engine `candidate_count>0` and
`!suspended`; recompute after invalidation/close before classification. IBus key translation and Hanja
trigger (`Hangul_Hanja`/`Control_R`, F9 not ours) are unchanged.

### 3.3 Hanja/FE21 coexistence and suspend (BLOCK-8)

One window owner at a time. Opening any Hanja session (fcitx5 F9; IBus `Hangul_Hanja`/`Control_R`,
including FE22 reverse) while an FE24 list is open: settle/close the FE24 round (`dismissed` if typed word
unchanged), call `hunmin_buffered_preedit_candidate_suspend(l, 1)` (engine immediately clears list/count
and ignores FE24 select), then attempt the Hanja open on the current preedit/selection. If Hanja opens,
only the Hanja list is shown and the key is consumed. **If Hanja open fails** (`openCandidates()`/
toggle false), call `candidate_suspend(l, 0)` immediately, leave FE24 closed, and consume the key as the
close gesture (today's close-on-F9 behaviour when no Hanja candidates exist); FE24 refresh resumes on the
next key. If no FE24 list was open and Hanja open fails, existing pass-through behaviour is unchanged.
On every Hanja close/finish/cancel/reset path call `candidate_suspend(l, 0)` explicitly; the
`hm_cand_on_reset` suspended-clear fix is carried on this branch (not merged master #467/#473), and the
adapters still call `suspend(0)` on reset/focus/rebuild so no path relies on one mechanism. A new layer
starts unsuspended. Test: open Hanja, focus reset without normal close, type a new word and see FE24
suggestions again; Hanja open failure does not leave FE24 suspended.

### 3.4 Key precedence, acceptance and provisional show policy

Classifier precedence (FE2, engine-owned; see `docs/DESIGN-CANDIDATE-MODEL.md` §2.7 for the 2026-12-25 #308 selection-key contract): (1) language key; (2) `HUNMIN_KEY_CANDIDATE_SELECT` when an FE24 list is current/open and a displayed-rank binding or legacy cursor binding matches (`HUNMIN_KEY_TEXT` printable base codes or named `HUNMIN_KEY_F1`..`F12`; Enter/Escape/arrows/pages are never bindable); (3) `HUNMIN_KEY_CANDIDATE` for the open list's keys; (4) chord; (5) unmapped; (6) feed. Adapters obey the answer.

- **`HUNMIN_KEY_CANDIDATE_SELECT`:** handler resolves the engine target (§2.7): a displayed rank binding
  chooses that shown rank/engine index, and the legacy cursor binding (if explicitly configured) chooses the
  highlighted index (default 0). Defaults are F1 for displayed rank 0 and F2 for rank 1, other ranks unbound;
  `candidate_digit_select` is removed and no digit or Space key is claimed by default
  or through that removed option. Explicit digit and Space bindings are allowed when
  the user configures them (ruling B, `docs/DESIGN-CANDIDATE-MODEL.md` §2.7) and are
  validated/captured as printable key bindings; while the FE24 list is current, open
  and the bound rank is displayed, an explicitly bound digit or Space selects that
  candidate. On success deliver `out.commit`, settle
  `kept`, clear view; on `candidate_choose` returning 0 (stale) close/dismiss without committing and re-run
  the classifier for the same event with updated `candidates_open` (never bypass the classifier).
- **`HUNMIN_KEY_CANDIDATE` on FE24:** Enter chooses highlighted; Escape closes/dismisses keeping typed
  text; Up/Down/PageUp/PageDown move/no-op and stay open; Left/Right close/dismiss and decline to client
  (fcitx5 no filter/accept, IBus returns 0). Hanja routing unchanged. Tap/click calls shared `select`.
  Never auto-apply.
- **Other keys:** language key with FE24 open settles `mode-switched` and closes before switching;
  chord/unmapped/boundary closes/settles before boundary flush; feed closes/settles with the exact order
  in §4.2. With no explicit digit/Space binding (the default), Space remains the ordinary
  boundary and digits keep their normal layout/literal/boundary meaning; an explicitly
  configured digit or Space binding is claimed only while the list is current/open and its
  bound rank is displayed, otherwise it passes normally.
- **Provisional options per layer:** `candidate_surface=0` (physical), `candidate_max=1`,
  `candidate_min_margin_milli=0`, `candidate_guard_dist0=1`, `candidate_guard_suppress_valid=0`,
  `candidate_edit_radius=1`, selection bindings per §2.7 (default F1/F2 for displayed ranks 0/1, other
  ranks unbound; legacy cursor option not exposed). Frontend passes configured values (max clamped
  1..8 so FE25 `on` matches) and renders up to the returned list without re-ranking or hiding the
  distance-0 exact entry (hiding/pulling next rank needs max>=2 and is #308).
- **Config surface:** the user-facing mechanism is `CandidateSelectKeys` (default F1/F2); the legacy `candidate_select_key`/`_shift` cursor option is deprecated internal/test compatibility only (resolved decision 2) with no user-facing row. fcitx5 `HunminConfig` rows `CandidateEnabled` (default true), `CandidateMax`
  (default 2 — the #308 trial provisional default, not a ruling; 1..8), `CandidateMinMarginMilli` (default 0), `SuggestionRecord` (default false), `SuggestionReset`
  (one-shot false, §5.3), and `CandidateSelectKeys` (canonical 8-slot selection list, default
  `F1,F2,,,,,,`; decision 3 A: #308 owns its persistence/config action, while #498/FE26 owns
  the full settings-surface key-capture row and dependency rows per `docs/DESIGN-CANDIDATE-MODEL.md` §2.7); IBus GSettings keys `candidate-enabled`, `candidate-max` (default 2, trial),
  `candidate-min-margin-milli`, `candidate-select-keys` (default `F1,F2,,,,,,`), `suggestion-record`,
  `suggestion-reset-nonce` (§5.3), exposed in the settings window. Defaults live only in
  config.h/.gschema.xml. `CandidateEnabled=false` skips prepare/refresh/display/FE25 suggestions entirely
  and closes a stale FE24 window while leaving Hanja/FE21 unaffected. Live changes apply to live layers,
  close stale windows, and resync opt-in/timer (§5.3). Exact labels and whether the enable toggle defaults
  on/off stay open; FE17's five-row vocabulary is unchanged.

## 4. Refresh, invalidation, display and commit

### 4.1 Prepare off the key path

- fcitx5 currently creates its layer lazily inside `keyEvent` -> `ensureIc()`. Add an eager warm probe
  layer in `HunminAdapter` constructor/reloadConfig and per-entry `activate` using the resolved layout and
  options, calling `candidate_prepare`; config/layout change warms the new pair off the key path.
  `ensureIc()` still calls `prepare` as a cheap already-warm fallback.
- IBus currently builds its layer lazily inside `ensure_layer()` unless settings apply ran. In
  `hunmin_ibus_engine_init` (after settings apply) and `settings_changed` (off key path) build/warm a
  probe layer for the configured layouts and call `candidate_prepare`; `ensure_layer()` re-applies
  options/prepare as the cheap fallback.
- Absent/malformed data caches as 0 (engine `cand_data_ensure` keeps state -1, so no per-key IO/retry);
  first-key cold load is measured by tests/live probes.

### 4.2 Exact per-key ordering and settlement (BLOCK-5)

> **Backspace row superseded 2026-12-26 (issue #509):** the Backspace
> `keys_bad`/`keys_unreliable`/abstain-until-boundary ordering and its FE25
> expectations in this section are the pre-#509 rule, retained as measurement
> history. Current mechanism is `docs/DESIGN-BACKSPACE-SNAPSHOT.md` (including
> the exact post-Backspace FE25 order and open restored-candidate policy);
> requirement is `docs/SPEC-FRONTEND.md#§FE18` (2026-12-26 amendment).

One pending suggestion round per process session (writer stores one `oid`); at most one input context records
at a time. Explicit reset/teardown and a genuine context/document change settle the old round before another
context can record; a temporary focus/app switch preserves the context's helper/round with its layer instead. The helper never
settles a round before the key/event that determines its outcome:

| event | exact order |
|---|---|
| **Feed key (normal text and space)** | Space classifies as `HUNMIN_KEY_FEED` (`id=TEXT`, `base=0x20`), not `BOUNDARY_PASS`; handle it on this row: `process_key` may decline/deliver the word and the frontend passes the key if `used=false`. (1) keep/hide old window but do **not** settle yet; (2) feed key via existing engine path (`process_key`, judgement, commit delivery, `updateUI`); (3) observe new state: if language mode changed by judgement/toggle -> settle old round `mode-switched` (explicit settle per seq, no `fh`); else take the observed final word: delivered commit if the word ended (including space boundary), else engine `candidate_typed_word` (empty string if word is now empty); settle old round through `hunmin_suggestion_session_round_boundary(observed_final_word)` (writer compares stored `th`: same -> `dismissed`, changed -> `retyped` with `fh`); (4) if word ended/no composing word -> clear view, no refresh; else refresh/present new round (new `oid` written only after old round settled). |
| **Backspace (pre-#509 rule; superseded 2026-12-26 by `docs/DESIGN-BACKSPACE-SNAPSHOT.md`)** | (1) feed through `process_key` (engine sets `keys_bad` / `keys_unreliable` and deletes); (2) observe resulting word: if FE18 emptied the whole composing word (word mode word+preedit empty; syllable mode preedit empty and `client_prefix` empty), observed final word is `""` and core fix §2.2 clears the whole layer word state (candidate `word_keys`/`keys_bad`/prefix, layer raw `l->keys`/`keylen`, `keys_unreliable`); (3) settle old round via round boundary with that observed word (`retyped` with empty-word `fh` if changed; `dismissed` if unchanged/declined Backspace); (4) refresh returns 0 because the word is empty or a partial edit is unreliable, so close view; a new word after delete-all has a reliable key log, suggests typo corrections, and yields a valid FE25 `ew` (core test). Partial Backspace keeps abstain-until-boundary. |
| **Selection (tap/click/Enter/select key)** | call `candidate_choose` first; if 0 (stale) close/dismiss without committing (and reclassify for a key); if 1, `select(seq, sd)` + settle `kept` with `sd` and `dt` at this delivery/word boundary, deliver `out.commit` once, which now includes the FE24 2026-12-27 one-ASCII-space delivery suffix (empty syllable remainder commits that single space and still clears preedit/list), update engine ring via choose, clear view. Never call boundary flush again. |
| **Escape / close / Hanja key** | settle open round with observed current word via round boundary (`dismissed` when unchanged, `retyped` if somehow changed), then close view; Hanja key continues §3.3. |
| **Boundary/flush (`HUNMIN_KEY_BOUNDARY_PASS`: chord, unmapped)** | Space is FEED above, not this action. Capture observed current typed word (unchanged by boundary key), settle old round via round boundary (same `th` -> `dismissed`), close view, then existing flush commits the word once and the key passes to the client. |
| **Language key/switch** | settle open round `mode-switched` (explicit per seq; `sd` preserved if ever selected; no `fh`), close view/clear helper round, then existing toggle; engine clears context ring on language change. |
| **Temporary focus/app switch FE23** | fcitx5 `InputContextFocusOut`/`IBus focus_out` suspends the context without flushing, settling, closing the helper view/round, clearing the context ring or resetting the layer. Only the published preedit/candidate/aux presentation is cleared; `focusResume`/`focus_in` republishes it from the preserved state and restores the per-context legacy suggest snapshot. Other InputContexts/engines remain isolated. |
| **Explicit reset / teardown FE23** | capture the observed flushed/delivered word **before** reset clears the layer, settle open round via round boundary (observed; `unknown` if unobserved), close view, call `candidate_context_clear(l)`, then reset layer; IBus `hunmin_state_flush` must capture the committed word before `candidates_close` drops helper state. fcitx5 explicit `reset`/non-FocusOut deactivate and IBus `reset` use this path. |
| **Secure entry** | existing hook `secure(1)` first (settles pending `unknown` preserving `sd`, suppresses writes), then clear helper local round/view without writing, then silent reset; no window/record. `reset` must not call `HOOK_SECURE(0)` while the field is still secure and must not re-enable recording before secure state is discarded. |

Outcomes use `round_boundary(observed_word)` for observed dismissed/retyped because it compares stored
`th`; explicit per-seq `mode-switched`/`unknown` settlements are only for those outcomes. Writer
`stale`/`skipped_locked`/disabled returns are ignored without affecting typing.

### 4.3 Display, commit, FE18/FE5/FE23 and frontend differences

Composing text remains the layer display; FE24 does not rewrite it. Word mode: choose replaces whole word
and clears composition; syllable mode: engine `client_prefix` filter replaces only held span and returns
the remaining suffix plus the FE24 2026-12-27 one-ASCII-space delivery suffix (possibly just that space when the suffix is empty; empty suffix clears in-flight preedit and commits the space). After
FE18 Backspace (pre-#509 rule; superseded 2026-12-26 by `docs/DESIGN-BACKSPACE-SNAPSHOT.md`) refresh returns 0 and view closes. `candidate_choose` returns 0 for stale index and changes
nothing. Invalidation is engine-owned (process_key, boundary, reset, external, layout/mode, context clear,
option, personal state); adapters never cache candidate text across a key and close/refresh on every
event. FE23/secure ordering as table. Focus/rebuild explicitly calls `suspend(l,0)` too (§3.3).

| dimension | fcitx5 | IBus |
|---|---|---|
| candidate window | adapter owns `CommonCandidateList`; page <=10 | host panel owns `IBusLookupTable`; page 9 |
| key source | `Key`/keysym -> `hunmin_key_event` | keyval/state via `hunmin_ibus_translate_key` |
| Hanja trigger | F9 | `Hangul_Hanja` / `Control_R` (F9 not ours) |
| preedit channel | client preedit or panel preedit branch | one `UpdatePreeditText` channel |
| click/select | `HunminCandidateWord::select` -> state method | `candidate_clicked` vfunc |
| focus/reset hook | per-context `HunminAdapter::activate/deactivate`: `InputContextFocusIn`/`FocusOut` use `HunminState::focusResume/focusSuspend`; explicit `reset` uses `focusChange` flush+reset | engine `focus_in`/`focus_out` preserve/republish; explicit `reset` flushes+resets |
| detail/aux | FE24 comment carries the provisional relative-confidence percentage (`NN%`) when >=2 rows are shown, else empty; auxDown stays Hanja-gloss only | FE24 detail/aux text carries `NN%` when >=2 rows are shown (fewer than two -> empty); Hanja gloss unchanged |

Semantics, classifier precedence, options, FE25 fields and outcomes are shared; only `fe` and host
differences differ. **Provisional relative-confidence display (#308 trial, not a ruling):** the shared view
fills each FE24 row's `detail` with the percentage from the shared formula
(`docs/DESIGN-CANDIDATE-MODEL.md` §11.2; `frontends/common/candidate/candidate_confidence.h`) over
the shown rows' engine scores; fewer than two shown rows leave detail empty. This is presentation
only (no ranking/guard/outcome change), relative among shown rows and uncalibrated; the FE25
record schema is unchanged (`sc` per candidate) and `tools/suggestion-record.py` derives
`confidence_stats` from recorded `sc`.

## 5. FE25 record integration

### 5.1 One writer, hash normal form and no frontend word buffers (BLOCK-2/BLOCK-4)

Only the shared helper calls the existing writer (`hunmin_suggestion_write`,
`hunmin_suggestion_select`, `hunmin_suggestion_settle`,
`hunmin_suggestion_session_round_boundary`, `hunmin_suggestion_session_reset`) through
`hunmin_suggestion_frontend_session()`. Adapters never encode records, touch ring/key/lock or duplicate
the writer. Raw words are obtained only as borrowed engine pointers from §2.2 and passed transiently
for HMAC in `hunmin_suggestion_input`; the helper stores no raw word buffers, prev-word copies or
typed-word counter. No FE3 exception is used.

**BLOCK-4 (NF-1, owner #428/#467, resolved):** the merged `DESIGN-SUGGESTION-RECORD.md` pins the
canonical hash input inside the C and Kotlin writers: `NF(s)` (NFC over complete syllables with
trailing incomplete conjoining jamo unchanged, malformed bytes copied unchanged) is applied by
`suggestion_nf` inside `hunmin_suggestion_make_record` for `sh/th/ph/fh`, and `tests/suggestion/vector.json`
pins positive and incomplete-prefix vectors for both writers. #462 passes engine commitment normal
form (NFD) strings unchanged; no one-sided Linux normalisation exists.

### 5.2 Clock, session and owner-scoped pending rounds

Use the shared session (`hunmin_session_started/now_ms/now_us/wall_ms`): suggestion `t`/`wt` at suggestion, `sd`/
`dt` ms, `lat` µs around only engine refresh. `oid` monotonic per process session. Per the FE25 2027-01-01
amendment ("a suggestion round has one owner"), each frontend context has its own owner token and its
round token `sid`; the shared writer holds a bounded table (8 owners, up to 8 seqs each) of owner-scoped
pending rounds. Boundary, selection and settlement calls act only on the named owner/round's sequences:
another context's new round never implicitly settles, merges or attributes its final word to an open
round, and explicit reset/teardown settles only that context's round. If the table is full a new owner
evicts the oldest owner's round as `unknown` before opening its own; session shutdown/disable/secure
entry settles all still-pending rounds `unknown` preserving `sd`. A temporary focus switch preserves the
context's helper/pending round owner-scoped; the legacy owner-less writer/boundary APIs remain
single-owner wrappers (owner 0) used by older tests. Helper tracks `seq[]` and uses selected sd only on
choose; no selection pending across events on Linux (§5.5).

### 5.3 Opt-in, timer sync and reset in the live engine process (BLOCK-6)

Runtime switch truth table (build flag `HUNMIN_SUGGESTION_RECORD` off => compiled out, no files/timer,
stored rows inert): with flag on, effective enabled = `HUNMIN_SUGGESTION_ENABLED=0` -> OFF (force off);
`HUNMIN_SUGGESTION_ENABLED=<nonempty not "0">` -> ON (test/harness override, preserves existing tests);
unset/empty -> stored per-frontend switch (`SuggestionRecord`/`suggestion-record`, default false). Hook additions
(common C, not libhunmin ABI): `hunmin_suggestion_frontend_set_opt_in(int stored)` recomputes effective and
session enabled without creating files while off; `hunmin_suggestion_frontend_reset(void)` runs in-process
reset (clears helper state via caller/registry, then calls `hunmin_suggestion_session_reset`, deleting key/
ring/state under lock); `hunmin_suggestion_frontend_reset_files_only(void)` callable from another process under the
same lock. Exact ordering in each engine/addon process: on startup and every config/GSettings change:
(1) handle live OFF transition if effective is becoming OFF — while the writer is still enabled, close
the FE24 view and settle any open round via round boundary with the current observed word so it becomes
`dismissed`/`retyped` (or if no open round do nothing); clear helper round/view/prev state; then call
`set_opt_in(stored)` which disables writes and creates no files; if OFF was forced at startup there is no
round to settle; (2) close stale candidate window per policy; (3) resync timer with
`hunmin_suggestion_frontend_enabled() && !secure`; secure transitions call `secure(v)` before timer sync.
Leaving secure must use effective enabled (not unconditional true). OFF/secure creates no dir/key/ring/
timer; default-build marker scan (`suggestion-optout`) and new helper's default binary stay marker-free.
Existing `suggestion-hook-test` env behaviour stays green; add truth-table and live-OFF tests.

**Reset paths and ordering:** reset is an explicit action and must not write a stale settlement. In the
live engine/addon process, reset order is: (1) clear every live helper view/round/prev word and close any
open FE24 window without writing or settling; for every live layer call
`hunmin_buffered_preedit_candidate_context_clear(l)` so `ph` has no stale context; (2) call
`hunmin_suggestion_frontend_reset()` -> `hunmin_suggestion_session_reset` deletes key/ring/state under lock (this
works while effective enabled is OFF and while secure; build flag off hides the control because no suggestion
files are created by that build); (3) update the one-shot/nonce state; (4) resync timer using effective
enabled (reset does not change opt-in). fcitx5 adds one-shot `SuggestionReset` boolean in `HunminConfig` handled
in addon process `setConfig`/`reloadConfig`: when true, reset once over **all** live contexts via the
input-context manager (each `HunminState` helper cleared) plus hook reset, save option back to false.
IBus uses GSettings `suggestion-reset-nonce` (uint incremented by settings window button): a process-level
reset coordinator in the shared module keeps a registry of **every live `hunmin_state`/helper instance in
the engine process** (register on create, unregister on free) and the last handled nonce; at first engine
init it records the current nonce as baseline (so a reset performed while no engine ran does not trigger a
second action), and on any `settings_changed`/enable observing a newer nonce it executes one process-wide
reset over **all registered live states** (view/round/prev state + context clear), calls hook reset/files
reset, then updates the process-level last-handled nonce so multiple engine objects do not repeat it. The
settings process also calls `hunmin_suggestion_frontend_reset_files_only()` under lock so reset works
with no engine running; lock serialises both. The settings window hides the suggestion-record/reset
rows in builds where `HUNMIN_SUGGESTION_RECORD` is OFF (no record files exist there). Exact UI wording
remains open.

**Process/engine teardown ordering:** the suggestion session and hook are process-wide, while IBus can
hold more than one live engine object sharing them. Each engine's dispose frees its own
`hunmin_state`/candidate frontend first (which settles that state's pending round while the session is
live); only the **last** live candidate frontend in the process (`hunmin_candidate_process_live_count()
== 0`) calls `HUNMIN_SUGGESTION_HOOK_SHUTDOWN()` and stops the process timer. fcitx5's `HunminAdapter`
destructor (addon/process teardown) explicitly calls `HUNMIN_SUGGESTION_HOOK_SHUTDOWN()` after stopping
its timer. `hunmin_suggestion_frontend_shutdown()` settles pending rounds unknown preserving `sd` and
sets a terminated guard: session accessors/secure/doc writes cannot resurrect a session
(`ensure_session` returns without creating one); an explicit `hunmin_suggestion_frontend_start()` or
opt-in/config apply starts a fresh lifecycle when a new engine/addon begins. This keeps multi-engine
IBus secure/session state alive across disposing a non-last engine and prevents `frontend_free` from
re-creating a session after process shutdown.

### 5.4 Field mapping, blockers and accepted losses

| FE25 field | source / mapping |
|---|---|
| `fe`,`sf`,`lay`,`mode` | `"fcitx5"`/`"ibus"`, `"physical"`, active layout id from layer, `"hangul"` |
| `llay` | frontend's configured Latin layout id, omitted if none |
| `s`,`wt`,`t`,`oid`,`rk`,`on`,`shown` | shared session/helper; `on=N` shown candidates (`N` = returned count; trial default 2, not a ruling; clamp 1..8), `rk=0..N-1`, `shown=1`; display max equals engine `candidate_max` so no `not-shown` row |
| `ok` | engine `completion` -> `completion`; `correction` -> `typo` |
| `cause` | `none`->`none`; `substitution`->`physical-neighbour` (or `onscreen-neighbour` on screen); `transposition`->`transposition-rollover`; `rare_key_recall`->`rare-key-recall`; `omission`->`omission`; `doubling`->`doubling`; `insertion`->`insertion`; other -> `unknown` |
| `eu`,`ei`,`ep`,`ew`,`ed` | completion `none`,255,`none`,0,0. Typo known cause: `eu=key`, `ei=candidate_first_error`, `ew=candidate_typed_key_count(l)` (engine key log, not helper counter; must be >0), `ep` exactly validator rule (`ei==0` start; `ew>0 && ei==ew-1` late; else middle; plus omission-end rule below), `ed=1` radius-1; **`ed=255` only for `cause=unknown` when position/ops are unavailable** (known cause requires 1 or 2). If `ew==0` or `ei>ew` outside the #467 omission/doubling end rule, fail closed: write no FE25 record for that round rather than an invalid one |
| `gm` | translate engine bits, never OR raw: distance-0-first (`guard(i)&2` or `list_guard&1`) -> `0x0001`; suppress-valid (`list_guard&4`, the shared #467.1 mapping; entry bit 4 is ignored) -> `0x0002`; engine bits 1/2/4, FE25 rejects bit 4. Under current engine suppress-valid is an empty list, so no suggestion row carries bit 2; only a future #428 event could |
| `fm`,`fq`,`cx`,`ec`,`mr`,`kf`,`kr`,`kh`,`sc` | record the engine features the score form evaluated: `frequency`->`0x0001`, `fq=round(x*1e6)`; `context`->`0x0004`, `cx`; `edit_cost`->`0x0008`, `ec=round(x*1000)`; `sc=round(score*1e6)`, round half away from zero, saturate int32/uint32; non-finite -> fail closed (no record). Weight-zero profile features still set their bit because value is part of the model record (if FE25 means nonzero-weight only, that needs an engine weight accessor; open). `recent` is a 0/1 flag not MRU age -> MRU bit clear, `mr=UINT32_MAX`; key freq/recency unavailable -> bits clear, `kf=0`, `kr=UINT32_MAX`, no `kh`; canonical zeros when bits clear |
| `mv` | `candidate_model_version`; validate allowed ASCII/48 cap at prepare/suggestion; empty or invalid -> fail closed for the FE25 record only (no record for that round; the candidate window itself is unchanged). `lay` must pass layout-id schema allowlist/31 cap (invalid -> no record); `llay` is omitted when empty or outside the allowlist |
| `oh`,`th`,`ph`,`fh` | `oh` candidate text, `th` `candidate_typed_word` (raw typed word, excludes judged-display override), `ph` `candidate_prev_word` (optional, engine-cleared), `fh` observed final word; callers pass commitment NFD and the writer applies `NF()` internally (OFF-1) before transient HMAC; no helper retention |

**Blockers and cross-design gaps:** (a) **OMISSION-END (owner #428/#467): resolved.** The merged
schema/validator permits `ei == ew` for `omission` and `doubling` with `ep=late`, and the C/Kotlin
writers/reader/fixtures implement it; glue maps the engine's `first_error` through that rule and
still fails closed for any other `ei > ew` or `ew == 0`. (b) **`insertion` cause (owner #428/#467):
resolved.** Schema-1 now includes `insertion`; glue maps it to `cause=insertion`, `eu=key`, the
engine `first_error`/`typed_key_count` and `ed=1`, pinned by `candidate-frontend`. (c)
`DESIGN-CANDIDATE-MODEL.md` §6.2's list-level suppressed-valid event/guard bit 4 still conflicts with
the schema (no row, validator rejects bit 4, FE25 bits are 0x0001/0x0002): #462 writes nothing for an
empty list; #428/#456 must reconcile the shared docs before freezing, using FE25 bit 0x0002 if such an
event is added. (d) `candidate_guard` engine values differ from FE25 `gm`; the mapping table above is
pinned by test. (e) Optional `ph` is omitted as recorded; tracking an engine `candidate_prev_word`
accessor is not part of #462.

### 5.5 Outcomes and latency

- **Suggestion:** shown candidates written `pending` under one new `oid`; previous open round settled first as
  in §4.2 so outcomes are correct before the new round.
- **Selection:** choose succeeds -> `hunmin_suggestion_select(seq, sd)` then settle `kept` with `dt` at the
  same event; `sd` preserved; other shown members become `not-chosen` via writer select. On Linux the
  chosen replacement commits and clears composition immediately (FE24), so there is no selected-
  uncommitted window; `backspace-undone` is not observable after commit (later BackSpace is a new event;
  documented Linux difference from Android/TSF pending model, consistent with FE25 word-boundary rule).
- **Dismiss/retyped/mode/secure/shutdown:** exactly per §4.2 table; observed final word passed to
  `round_boundary` (empty string is a valid observed final word for delete-all); secure entry settles
  `unknown` preserving `sd` via hook; shutdown/session end settles both selected-uncommitted and
  unselected pending records as `unknown` preserving `sd` where selected (**never `kept`**, per merged
  #467.2 / `hunmin_suggestion_session_end`); helper never writes a second settlement after hook;
  stale/skipped returns ignored.
- **Latency:** `lat` is `candidate_refresh` duration in µs on shared monotonic clock; writer lock/ring IO
  outside `lat`; report `hunmin_suggestion_session_skipped_locked` separately.

### 5.6 FE25 ingest scope and follow-up (#468, merged in master #474)

The shared **#468 (FE25-INGEST)** contracts are now in merged master #474: an append-only public
engine ingest seam, shared C frontend sink under `frontends/common/suggestion/`, hook bind/sync/
detach/flush/disable lifecycle and engine-state reset path. **#462 originally landed producer-only**
and wrote schema-valid records through the shared hook without binding the engine sink; the
2026-12-22 #468 frontend wiring branch now wires the same shared Linux glue to
`hunmin_suggestion_frontend_bind_engine_sink`/`sync_engine_sink`, provider attach/detach,
`prepare_layout`/`live_key`, the ingest triggers and the 15 s timer (base `mv`, no provider-suffixed
string). Calibration/key-recency formula parameters and rollback thresholds remain deferred
(`#464/#308`, defaults OFF/identity); live `[person]` measurements remain open. #462 tests still
assert ring records and now also assert the production glue's engine-sink ingest/state/provider
wiring under the flagged build.

## 6. Data, licence and failure fallback

The AI Hub part of B11 is resolved by the maintainer ruling of 2026-12-21
(`docs/DESIGN-CANDIDATE-MODEL.md` §4.1): with source attribution, derived candidate data may be
committed, installed and packaged, while raw originals must not be redistributed. The derived
artifact is committed under `libhunmin/data/candidate/` (`docs/IMPLEMENTATION-456.md`) and carries
its own `LICENSE.md`/`meta.json` attribution and terms (FE14 travel with the data); no raw corpora,
sentences or personal text enter the repository or packages. Frontends embed no
data/parser/path/per-layout branch (FE12); engine searches `hm_data_dirs` (`HUNMIN_DATA_PATH`
colon-separated plus installed data dir) for `candidate/` and layout/surface files. Tests/live probes use synthetic fixture
`libhunmin/tests/fixtures/candidate` as a second data dir or an out-of-tree dir via `HUNMIN_DATA_PATH`.
Missing/malformed/newer data => `prepare=0`, `refresh=0`, no window/record; typing/Hanja/FE21/FE23
unchanged; absent state cached (no per-key retry/log spam). The committed artifact serves physical
`sin3-p2` and `sin3-p2-basic` (plus on-screen `dubeolsik`); physical `dubeolsik` remains unserved and
must fail closed.

## 7. Tests, verification and live measurement

### 7.1 Test plan

> **Superseded 2026-12-26 (issue #509):** the prerequisite-test clauses below
> about Backspace delete-all/`keys_unreliable`/partial abstention and the
> related Backspace test expectations are the pre-#509 rule, retained as
> measurement history. Current mechanism/tests are in
> `docs/DESIGN-BACKSPACE-SNAPSHOT.md` §6.2; requirement is
> `docs/SPEC-FRONTEND.md#§FE18` (2026-12-26 amendment).

- **Existing baseline:** `engine-candidate-model`, `candidate-fixture-check`, `engine-key-rule`,
  `suggestion-record-vector`, `suggestion-ring-test`, `suggestion-state-selfcheck`, `suggestion-hook-test`,
  `suggestion-record-selfcheck`, `suggestion-optout` stay green.
- **Prerequisite tests (before FE24 code):** core accessor tests (`typed_word` in word/syllable/
  client_prefix and excluding judged-display override, `typed_key_count` reliable/unreliable contract,
  `prev_word` clearing on word-cap/external/layout/mode/choose/reset/context_clear, no FE3 buffer); core
  fixes (`hm_cand_on_reset` clears suspend; delete-all Backspace clears candidate word state AND layer
  `keys_unreliable`/raw `l->keys`, then a new typo word suggests corrections and yields a valid FE25 record
  with `ew>0`, tested in word mode and in syllable mode when prefix+in-flight are both empty) — pre-#509 Backspace rule, superseded 2026-12-26 by `docs/DESIGN-BACKSPACE-SNAPSHOT.md`; #428 OFF-1
  NF hash vectors including incomplete trailing jamo checked by both C and Kotlin fixture paths (C writer
  test links `hunmin_text_precompose`); #428 OFF-2 omission-at-end (`ei==ew`, `ep=late`)
  vector/validator/C/Kotlin/reader; guard-bit translation, feature rounding/saturation, `mv`/`lay`/`llay`
  invalid fail-closed vectors.
- **New shared glue test (no frontend host, fixture, writer compiled unconditionally):** option mapping,
  prepare/refresh, word vs syllable choose span, empty suffix delivers one trailing ASCII space and clears preedit, suspend and
  Hanja clear, context clear on explicit reset/secure (temporary focus retains), field mapping, `on=N/rk` with multiple candidates, outcomes
  order (feed changes word -> `retyped` with new final word; boundary unchanged -> `dismissed`; Backspace
  changed -> `retyped` incl. empty word; language -> `mode-switched`; secure -> `unknown` preserving sd;
  shutdown), judged-display `th` test (autoswitch/judged display differs, `th` hashes raw typed word),
  delete-all -> new-word typo correction + valid FE25 record, writer stale/skipped_locked/opt-out
  handled, opt-in truth table, live OFF with an open round settles it before disabling and creates no new
  files, reset while `HUNMIN_SUGGESTION_ENABLED=0` deletes files and reset order writes no stale settlement,
  no raw words in ring/report, default build no markers. Register tier-A after
  `tools/ci-time-budget.sh build`; sub-second expected.
- **fcitx5 D2 (`engine-d2-ui`):** fixture via `HUNMIN_DATA_PATH` + layout `sin3-p2-basic`; FE24 one
  existing `candidateList` entry (multi candidate when max>1), tap/Enter commits once, stale choose no
  commit; F9 with FE24 open settles/suspends/opens Hanja and unsuspends on open failure; F9 close/reset
  does not leave suspended; Left/Right closes and declines (not accepted), Up/Down/Page stay open;
  Escape/decline keeps text; word vs syllable span and empty suffix delivering one trailing space; FE18 Backspace closes and delete-all
  then new word suggests; temporary focus switch preserves per-context layer/snapshots/candidate/context and explicit reset clears context/prev word; secure open round -> unknown/no record;
  `CandidateEnabled=false` no window; no-data layout no window; two contexts hold interleaved open rounds
  owner-scoped (each boundary/teardown settles only its own round; another context's write or boundary
  never cross-settles), while temporary focus preserves the first context; default-build presentation still
  works; flag-on suggestion assertions. The shared glue/layer test (and IBus D1 state test) drives a non-default
  selection bindings (§2.7, including the legacy `candidate_select_key` compatibility path and default F1/F2 rank bindings), checks stale choose, and re-runs the normal classifier path.
- **IBus D1/D2 (`engine-d1-ibus`, `engine-d2-ibus-ui`):** same at sink/bus level: one lookup table page
  9, click/Return/Down/Escape, Left/Right returns 0, Hanja/FE24 owner close isolation, Hanja open
  failure unsuspends, temporary focus_out/in retention and explicit reset/context, PASSWORD suppression with open round, new GSettings rows/UI
  reset nonce with startup baseline (no duplicate reset after an offline reset), reset clearing **all**
  live state instances/contexts in the process (two-context test: both helpers/rounds cleared, no stale
  settle/write), reset while `HUNMIN_SUGGESTION_ENABLED=0`, live opt-in/timer resync, flag-on schema-valid
  ring via shared writer; bounded bus cost; no new slow D3 unless measured.
- **Structural/doc gates:** `check-frontend-invariants.py` (<=1000 with the §2.1 move; FE11 >=100
  target not settled — see §2.1 ruling), `check-suggestion-optout.py` on default build (new common
  helper marker-free), `docs-lint.py`, `req-map`, and a `-DHUNMIN_TRACE=ON` build+test check; run
  `tools/ci-time-budget.sh build` before registering any new test.

### 7.2 Paired Linux verification and live measurement

Host **`lancolga-remote`** (workspace measured 2026-12-15: Ubuntu x86_64, 12 cores, cmake 4.4.4, gcc
15.2, Fcitx5Core 5.1.19, Xvfb and `dbus-run-session` present, **Ninja missing** — use
`-G "Unix Makefiles"`). Confirm IBus first (`pkg-config --modversion ibus-1.0; command -v ibus-daemon`);
if absent, run IBus half in repo's `ibus-jammy` CI (Ubuntu 22.04, IBus 1.5.26) or `Bonkeun-Desktop`,
naming that host with the figure. State layout `sin3-p2-basic` explicitly.

```sh
cmake -S . -B build-462 -G "Unix Makefiles" -DHUNMIN_SUGGESTION_RECORD=ON
cmake --build build-462 -j12
ctest --test-dir build-462 -j12 -LE slow --output-on-failure
ctest --test-dir build-462 -j12 \
  -R 'engine-candidate-model|candidate-fixture-check|suggestion-|engine-d2-ui|engine-d2-ibus-ui' \
  --output-on-failure
```

- **Paired-host status (historical):** `lancolga-remote` / `Bonkeun-Desktop` run the default and
  `HUNMIN_SUGGESTION_RECORD=ON` builds and ctests; D3/live smoke was unavailable there because
  `fcitx5` CLI was absent and IBus D3 failed at `ibus engine hunmin` before keys. This is no longer
  the only status: the 2026-12-24 run on `scoby-Swift-SFE16-43` passed both D3 candidate lanes and
  produced the live measurement in `docs/IMPLEMENTATION-462.md`.
- **Xvfb/dbus smoke:** reuse D3 harness shape (`tests/e2e/run-d3.sh` with `HUNMIN_D3_CLIENT=candidate` /
  `HUNMIN_D3_HOST=ibus`) or a probe script following `repro-f9-candidates.sh`/`ibus-gloss-probe.sh`
  (private Xvfb + `dbus-run-session` + fixture `HUNMIN_DATA_PATH`), driving real fcitx5 addon and IBus
  engine: existing window/list opens, selection commits expected text, Escape/decline keeps text, Hanja
  still opens after suspend/open-failure unsuspend; tool procedure, not a new slow ctest registration
  unless budget measures and allows.
- **Live counts (host named, no text):** flag-on build, `HUNMIN_SUGGESTION_ENABLED=1`, scratch
  `XDG_STATE_HOME`, and `HUNMIN_SUGGESTION_INGEST=0` for the `unbound-capture` evaluation arm
  (writer ON, engine sink unbound; default/non-zero keeps #468 production ingest binding). Use the
  committed `libhunmin/data/candidate/` artifact (fixture only for wiring tests), then
  `PYTHONUTF8=1 python3 tools/suggestion-record.py --ring <state>/hunmin/suggestion-ring --run-meta <run-meta.json> --out <outdir>`.
  `tools/linux-candidate-live.py --build-dir <build> --out <dir>` automates the isolated
  fcitx5+IBus real-stack run and writes both frontends' reports plus provenance `meta.json`.
  The 2026-12-24 host run (synthetic prefix/action workload; not a maintainer natural-use session)
  is recorded in `docs/IMPLEMENTATION-462.md`; the maintainer's natural-use `[person]` session
  remains separate. #462 does not claim ingest/adaptive metrics beyond the 2026-12-22 #468
  frontend wiring (which binds/syncs the engine sink, attaches layers, prepares layouts/live keys
  and fires triggers; calibration/recency formulas remain #464/#308 deferred).
- **CI budget:** run `tools/ci-time-budget.sh build` before adding any ctest registration (inner `-LE slow`
  30 s, slow `-L slow` 60 s); trim cases if needed, not coverage; no slow D3 without fresh measurement.

## 8. Risks, limits and what remains open

1. **FE11 (resolved by #490, 2026-12-24):** design ownership is the requirement (adapters own host
   integration; shared behaviour has one home in `libhunmin` or `frontends/common`), and adapter code
   LOC is advisory. The earlier >=100 headroom plan in §2.1 is historical; structural invariants
   I1–I11 still apply.
2. **#308 show/select policy:** trial default two candidates (not a ruling) with provisional relative-confidence display, margin 0, no auto-apply. Selection keys are amended by the 2026-12-25 #308 ruling and designed in `docs/DESIGN-CANDIDATE-MODEL.md` §2.7 (configurable `CandidateSelectKeys`, default F1/F2 for displayed ranks 0/1, additional ranks unbound, no default digit/Space stealing; explicit digit/Space bindings allowed when configured per ruling B; legacy `candidate_select_key` cursor compatibility not exposed in UI). Final shown counts, thresholds and distance-0 hiding remain the maintainer's ruling; opening `Hint`/hint path stays open.
3. **B11 licence/AI-Hub (AI Hub part resolved 2026-12-21):** the maintainer ruling
   (`docs/DESIGN-CANDIDATE-MODEL.md` §4.1) permits derived candidate data to ship with source
   attribution and forbids redistributing raw originals; the derived artifact is committed under
   `libhunmin/data/candidate/` (`docs/IMPLEMENTATION-456.md`). The 2026-12-24 live-stack run uses
   the committed artifact (not a fixture) and is recorded in `docs/IMPLEMENTATION-462.md`; installed
   default packaging remains separate. Source attribution/terms travel in the artifact's
   `LICENSE.md`/`meta.json`.
4. **Named cross-task items:** merged #467/#473 provides CORE-1 accessors, delete-all fix, NF-1 hash
   contract, OMISSION-END/insertion schema and TSF #461; the branch carries the one-line
   `hm_cand_on_reset` suspended-clear fix on top of master (needs core-owner merge/confirmation).
   The real-stack latency/offer/accept measurement for the now-wired shared glue (2026-12-22 #468
   sync/attach/live-key/timer wiring) is recorded in `docs/IMPLEMENTATION-462.md`; the maintainer's
   natural-use `[person]` session remains separate. Still open: Android #463 device rounds, optional
   `ph` omission (no `candidate_prev_word` accessor), and shared-doc reconciliation for the
   suppressed-valid event/guard bit 4. None is silently worked around.
5. **Linux outcome difference:** selected candidates commit immediately, so `backspace-undone` is not
   observable; `kept` settles at choose with `dt`/`sd`; consistent with FE25 word-boundary rule.
6. **Performance/IO:** prepare must be warmed off the key path at the named init/config sites; refresh
   latency on key path; writer lock/ring IO outside `lat` measured separately; bounded owner-scoped pending
   rounds (one per live context, oldest evicted `unknown` at capacity), per-context settlement on explicit
   reset/context teardown, with temporary focus retention.
7. **Other layouts/English:** only data-served pairs serve; no frontend layout branch; English completion
   not included until measured and ruled.

## 9. Design review response (2026-12-20)

> **Historical response tables (superseded for Backspace clauses 2026-12-26,
> issue #509):** Backspace/delete-all/`keys_unreliable`/`keys_bad`/
> abstention rows in this and the §10 response tables describe the pre-#509
> rule and remain as validation history. Current mechanism is
> `docs/DESIGN-BACKSPACE-SNAPSHOT.md`; requirement is
> `docs/SPEC-FRONTEND.md#§FE18` (2026-12-26 amendment).

Accepted every BLOCKING item and non-blocking clarification; no disagreement remains. The prerequisite
blockers are recorded as owning-task items, not worked around.

| item | change in this revision |
|---|---|
| **BLOCK-1 FE11 budget** | §2.1 adds a concrete structural plan with named moves: shared owner/rows/cursor/key-routing into `frontends/common/candidate` (removes IBus duplicate `cand` rows and fcitx5 candidate routing), IBus settings application into `frontends/ibus/store/`, compact fcitx5 config rows, measured headroom acceptance gate, approval requirement, and I2/I3/I9 anchor handling (FE24 commit via out-of-block method). |
| **BLOCK-2 FE25/FE3 typed word, ew, ph** | §2.2 names append-only `libhunmin` accessors (`candidate_typed_word`, `candidate_typed_key_count`, `candidate_prev_word`; optional edit ops) and core fixes as prerequisite blocker; removes helper raw-word/prev-word/typed-counter storage; §5.1 states no FE3 exception and no FE25 word fields without the accessors. |
| **BLOCK-3 omission-at-end** | §5.4 names OMISSION-END blocker for #428/#456; recommends allowing `ei==ew` for omission with `ep=late` and updating validator/fixture/C/Kotlin/reader/docs; mapping table and tests use revised rule; glue emits no invalid record. |
| **BLOCK-4 NFD/NFC hash contract** | §5.1 names NF-1 blocker for #428; proposes canonical `NF(s)=hunmin_text_precompose` over commitment normal form with trailing incomplete jamo unchanged, fixture vector incl. incomplete prefix, and cross-writer (C/Kotlin/TSF/Android) alignment; #462 adoption blocked on it. |
| **BLOCK-5 settlement/Backspace keys_bad** | §4.2 gives exact ordering table (feed/Backspace first then observe word and settle via `round_boundary`; boundary/close; mode-switch; focus capture before reset; secure hook first), `ew` from engine, and names #456 fix + test for Backspace delete-all clearing candidate word state; §5.5 aligns kept/dismissed/retyped. |
| **BLOCK-6 cross-process opt-in/reset** | §5.3 adds env-vs-stored truth table, hook `set_opt_in`/`reset`/`reset_files_only`, timer resync ordering, concrete fcitx5 one-shot `SuggestionReset` row handled in addon process, IBus `suggestion-reset-nonce` handled by live engine plus settings-process file reset under lock, and secure/timer ordering. |
| **BLOCK-7 FE25 ingest** | §5.6 explicitly scopes #462 to producer-only and names FE25-INGEST follow-up (owner #456/#428): public append-only ingest seam + shared C sink, timer/boundary triggers, engine state reset; no claim of ingest/adaptive completion. |
| **BLOCK-8 suspend/F9 reset** | §3.3 defines FE24-open Hanja key behavior (settle/suspend/try Hanja; open failure unsuspends), explicit suspend(0) on all Hanja close/cancel/reset paths, names core reset fix, and adds test for reset without close; §3.4/§7 reinforce. |
| **Non-blocking** | §5.4 fixes `on=N/rk=0..N-1` multi-candidate, `fm` zero-weight semantics + rounding/saturation + `mv` fail-closed; §4.1 names off-key-path warm probe sites; §3.2 makes shared view single row/cursor store and IBus close isolation/Left-Right decline; §5.1 removes `ph` helper copy; §5.4 records suppressed-valid/insertion reconciliations; §7 adds select-key, CandidateEnabled=false, multi-context, default-build marker, engine↔writer vectors, settlement, reset/truth-table, sink-scope and layout `sin3-p2-basic` measurement tests. |

## 10. Design review response (revision 3, 2026-12-20)

> **Historical response table:** Backspace/delete-all entries in the §10
> table are pre-#509 validation history; current mechanism is
> `docs/DESIGN-BACKSPACE-SNAPSHOT.md` and FE18 2026-12-26 amendment.

Accepted both remaining BLOCKING items and every reasonable non-blocking note; no disagreement remains.
Prerequisites remain named on their owning tasks and no shared doc/SPEC was edited here.

| item | change in this revision |
|---|---|
| **BLOCK-5 narrowed: CORE-1 Backspace delete-all** | §2.2 fix (b) now requires clearing the **whole layer word state** on a truly empty whole word (word mode word+preedit empty; syllable mode preedit empty and `client_prefix` empty): `word_clear`, raw reading log `keys_clear`/`keylen=0`, `keys_unreliable=false`, candidate `clear_word_state` (`nwkeys`/`keys_bad`/`prefix_len`/held-span), invalidation; partial edits still abstain. Accessor reliability now defines `typed_key_count=0` on `keys_bad`/`keys_unreliable`/invalid tokens; §4.2 Backspace row and §5.4 placement reference it; tests add delete-all -> new-word typo correction + valid FE25 record and MODES/raw-log check in word and empty syllable modes. |
| **BLOCK-6 narrowed: IBus reset all live states** | §5.3 adds a process-level reset coordinator/registry of **every live `hunmin_state`/helper in the engine process**, resetting all of them (view/round/prev state/context clear) plus hook file reset, not only the observing state; records current `suggestion-reset-nonce` as startup baseline so an offline reset causes no duplicate action; defines exact reset order, works while `HUNMIN_SUGGESTION_ENABLED=0` and secure; adds two-context reset test. |
| **Non-blocking: FE11 config/Hanja metadata** | §2.1 corrects the count to five fcitx5 config rows and states `hunmin_conversion *` session/FE22 selection metadata stay adapter-owned behind host callbacks; shared view owns owner/rows/cursor/key routing. |
| **Non-blocking: CORE-1 contracts / shared-doc amendments** | §2.2 pins `candidate_typed_word` as raw typed word excluding `judged_display`/autoswitch substitute, defines `typed_key_count` reliability, and notes the required `DESIGN-CANDIDATE-MODEL.md` §2.1 amendment for hashed `ph`; §5.4/§8 track that and §6.2 suppressed-valid/bit-4 amendments on #456/#428. |
| **Non-blocking: OFF-1 normalization boundary** | §5.1 pins `NF` inside the C and Kotlin writers as the single home; callers pass commitment NFD; C writer links/calls `hunmin_text_precompose` (test target links `hunmin`), Kotlin implements the same transform; incomplete-prefix vector covers both fixture paths. |
| **Non-blocking: space action / live OFF / reset order** | §4.2 relabels the feed row to include space (`HUNMIN_KEY_FEED`, `process_key` decline/deliver) and corrects `BOUNDARY_PASS` to chord/unmapped; §5.3 specifies live ON->OFF settles/closes an open round before disabling and creates no files, and gives exact reset order (clear helpers/context without writes, then hook file reset, then nonce/timer sync). |
| **Non-blocking: field edges / FM** | §5.4 states `ed=255` only for `cause=unknown` (known cause 1..2), invalid `mv`/`lay` fail closed only for the FE25 record, `llay` omitted when empty/invalid against schema; zero-weight `fm` interpretation remains explicitly open. |
| **Non-blocking: FE25-INGEST / tests** | §5.6 requires opening/tracking the actual FE25-INGEST issue before implementation and including MRU/key-frequency/recency accessors before any provider attaches; §7 adds judged-display `th`, live OFF/reset while OFF, two-context IBus reset, startup nonce baseline, incomplete-prefix C/Kotlin vectors, delete-all typo FE25 record, and `tools/ci-time-budget.sh` before registration. |
