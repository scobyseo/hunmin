# DESIGN-CANDIDATE-MODEL — shared engine candidate model for completion and typo correction

Status: **design proposal for #456, revised 2026-12-20 after design validation;
amended 2026-12-25 (§2.7 configurable candidate selection keys, issue #308);
implementation landed on #456 and the derived candidate artifact is committed
under `libhunmin/data/candidate/` (provenance, counts, sizes and verification:
`docs/IMPLEMENTATION-456.md`).** It designs the engine side of FE24 (`docs/SPEC-FRONTEND.md`: one
candidate model for word completion and typo correction, presented by every frontend)
and its Android on-screen application KP27 (`docs/SPEC-ANDROID-KEYPAD.md`). The
measurement record is `docs/CANDIDATE-MODEL.md` (Rounds 1–5 and prior art); figures
quoted here are `engine-measured` on this PC unless marked otherwise; the
named-emulator and physical-phone (Samsung SM-S938N) device measurements are
recorded in `docs/IMPLEMENTATION-456.md` § Device measurement; the design-named
SM-F971N phone was not attached and remains unmeasured. Evidence grades follow
`docs/MODES-MEASUREMENT.md` §5 rule 7.

It serves the physical keyboard with primary layouts `sin3-p2-basic` and `sin3-p2`
(the maintainer's daily layout; added by `PREREQ-sin3-p2-data` in the committed
artifact), and the on-screen keypad with `dubeolsik` (KP17's on-screen layout).
Another layout becomes available by adding data, never code. It does **not** decide the
show/select policy (#308), FE25 record storage/writer (#428), any personalisation
algorithm, or English completion. FE2 (one key rule in the engine), FE3 (no frontend
word buffer), FE4 (one delivery per word at a boundary), FE5 (commit unit), FE8
(external text is not composed), FE14 (data terms travel with the data), FE15
(append-only ABI), FE18 (Backspace edits the composing word), FE21 (Hanja selection
converts its span) and FE23 (focus changes preserve each editor's work; no note
crosses documents) constrain it.

## 1. Decisions at a glance

| area | choice | main alternative and why not |
|---|---|---|
| API | layer-scoped candidate list (`hunmin_buffered_preedit_candidate_*`), ctx-cached data loaded through `hm_data_dirs`; optional personal-state provider from #428 | extend `hunmin_suggest_*` with `"completion"`: stateless Hanja/idiom lookup with no composing-word key sequence, cannot mutate the layer on selection, and its prefix/step session entangles two meanings |
| key sequence | one canonical key byte per press (`key_id` + shift bit) produced by one engine canonicalizer from `(base, shift)`; lexicon key index built and replay-verified offline; runtime search uses the index and 1-edit variant lookup | replay edited sequences at runtime: measured C replay ≤1 p90 up to 1.98 ms, while key-string and replay sets differ under 0.7 pp top-1 (Round 5) |
| lexicon | one shared word/frequency/context store plus one sorted key index per layout from public training documents; binary packed files under `libhunmin/data/candidate/` (commit/packaging gated, §4.1) | per-layout copies duplicate words/context; JSON is larger and needs whole-file parse at load |
| error model | data files per surface+layout (`error-<surface>-<layout>.json`), generic loader; classes, costs, priors, adjacency and key frequencies in data | adding fields to generated layout JSON: upstream-generated files, one layout serves two surfaces |
| ranking | one score form for both kinds with per-kind weights: M1 word context, frequency, edit cost, optional recency; distance-0-first and suppress-valid guards as parameters | typo-only logistic reranker (Round 4 M3) over-corrects valid words and is weak on completion; n-gram/neural rankers are weaker at partial prefixes and add a model to ship |
| edits | key-time radius 1: adjacency/grid substitution, transposition as one edit, omission/insertion, doubling, rare-key recall independent of physical distance; radius 2 not part of this implementation (§3.4) | startup ≤2 deletion index: 425–429 MB and 18–20 % false-suggestion rise; runtime ≤2 replay: seconds; no callable idle cancellation protocol exists yet |
| personalisation | optional provider handle supplying recent/personal frequency/recency/calibration; absent or failing provider means public-only behaviour | requiring #428 state now blocks implementation and leaves cold-start undefined |
| boundary shapes | ㅠ→space and ㅂ→1 stay **evaluation-only data**; not a live API, cause or test until a ruling changes FE2/FE4 (§3.3, §8) | an engine-held pending boundary token changes "declined key is boundary" (FE2/FE4/FE5/FE18) and needs maintainer/requirement decision |

## 2. API and ABI

### 2.1 Where candidates live

Candidates belong to the composing word the layer holds. The layer already owns the
word buffer, engine state, `(base, shift)` key slots and boundary rule (FE2/FE3). The
list is attached to `hunmin_buffered_preedit`; read-only data loads once per
`hunmin_ctx` through `hm_data_dirs` and is shared by its layers. Loading is lazy; a
missing directory is normal and fail-closed (count 0), like the English/modes gates.
Frontends may call `hunmin_buffered_preedit_candidate_prepare(l)` (or load at context
creation/background) off the key path so the first key does not pay a multi-MB load.

The layer also owns one bounded, in-memory **context ring**: the last two Hangul words
committed at a boundary by this layer, used only for M1 ranking (never persisted,
never written to FE25, never read from client text). It is updated on a same-document
boundary commit, and a chosen candidate that ends the word updates it with the chosen
word (so the next word sees it); it is cleared by `hunmin_buffered_preedit_reset`,
`hunmin_buffered_preedit_candidate_context_clear(l)` (frontends call it on an
explicit reset or a fresh/different document/editor per FE23, while temporary
focus loss preserves the ring and a same-document context may keep it), layout or
language/mode change, `hunmin_buffered_preedit_external_text` (FE8), and word-cap
flush/reset. Word text in the ring is bounded by `word_cap`/a fixed byte cap; no
candidate is suggested at an empty prefix (§2.2).

Existing `hunmin_suggest_*` symbols stay exactly as they are for Hanja/idiom/word
lookup. Candidate symbols are new and append-only (FE15); accepting them updates
`libhunmin/tests/abi/symbols.txt` deliberately at implementation. Names below are
proposals for the implementation task.

### 2.2 Proposed symbols and contract

| symbol | contract |
|---|---|
| `int hunmin_buffered_preedit_candidate_prepare(hunmin_buffered_preedit *l)` | Load/prepare the candidate data and models for the active layout/surface if present; returns 1 ready, 0 absent/failed; changes no composing state and never runs on the key path unless called there. |
| `int hunmin_buffered_preedit_candidate_refresh(hunmin_buffered_preedit *l)` | Decode the current composing word from the recorded reliable keys and the active layout/surface. Fills the layer list and returns its size: 0 when no composing key, no data, `keys_unreliable`, invalid key log, active Hanja/FE21 session, or suppressed. Does not change composing text, engine state or delivered text. Cached until the next invalidating call. |
| `int hunmin_buffered_preedit_candidate_count(const hunmin_buffered_preedit *l)` | Size of the last refreshed list; 0 before refresh or after an invalidating call. |
| `const char *hunmin_buffered_preedit_candidate_text(const hunmin_buffered_preedit *l, int i)` | Word from the stored lexicon text converted to the engine's commitment normal form (conjoining jamo), never a per-candidate replay; frontends apply `hunmin_text_precompose` as for commit text, so FE1 holds. Layer string lifetime rule. |
| `const char *hunmin_buffered_preedit_candidate_kind(const hunmin_buffered_preedit *l, int i)` | `"completion"` (typed key sequence is a prefix of the candidate) or `"correction"` (differs) — the FE25 suggestion kind. One entry per word; a word in both pools keeps the completion reading. |
| `const char *hunmin_buffered_preedit_candidate_cause(const hunmin_buffered_preedit *l, int i)` | Primary live cause for FE25: `"none"` (completion), `"substitution"`, `"omission"`, `"insertion"`, `"doubling"`, `"transposition"`, `"rare_key_recall"`. With one edit, that class; no multi-edit live cause (radius 2 not implemented). |
| `int hunmin_buffered_preedit_candidate_first_error(const hunmin_buffered_preedit *l, int i)` | 0-based position in the typed sequence for the first edit: substitution/deletion/insertion-extra/doubling/transposition (lower index)/rare-key = index of the affected typed key; omitted intended key = index where the missing key belongs (0..`len(T)`); -1 for completion/not applicable. |
| `unsigned hunmin_buffered_preedit_candidate_guard(const hunmin_buffered_preedit *l, int i)` | Per-suggestion guard bits using the frozen values: bit 1 (2) `DIST0_FIRST_ENTRY` — this suggestion is the exact typed word kept first by the guard; 0 otherwise. |
| `unsigned hunmin_buffered_preedit_candidate_list_guard(const hunmin_buffered_preedit *l)` | List-level guard state from the last refresh: bit 0 (1) `DIST0_FIRST_ACTIVE` (typed `T` was a valid lexicon word and guard was applied), bit 2 (4) `SUPPRESS_VALID_ACTIVE` (suppress-valid parameter on and `T` valid; list empty). These are engine bits; the FE25 `gm` field uses the mapped record bits 0x0001/0x0002 defined in `docs/DESIGN-SUGGESTION-RECORD.md` §467.1 and summarized in §6.2, never these raw values. |
| `double hunmin_buffered_preedit_candidate_feature(const hunmin_buffered_preedit *l, int i, const char *name)` | The five canonical score/record feature names: `"edit_cost"`, `"frequency"`, `"recent"`, `"context"`, `"distance0"` (values defined in §6.1); plus the #339 diagnostic mixed-row names `"mixed_row_allow"` and `"mixed_row_cond"` returning the selected `recognize-ko.bin` ending/particle row's `allow` mask and condition id for a mixed candidate (`0` outside a mixed candidate; recorded in `libhunmin/include/hunmin.h` and `docs/IMPLEMENTATION-456.md`). Any other unknown name or an invalid index returns `NAN`. |
| `double hunmin_buffered_preedit_candidate_score(const hunmin_buffered_preedit *l, int i)` | Score of candidate `i`; `NAN` for invalid index. |
| `double hunmin_buffered_preedit_candidate_margin(const hunmin_buffered_preedit *l)` | Score difference top-1 minus runner-up over the full non-empty post-guard, pre-truncation live list: `+INFINITY` only when exactly one live candidate exists before `candidate_max` truncation, finite when two or more exist even if `candidate_max=1` returns one entry, `NAN` when empty/suppressed (corrected in §11.2). |
| `const char *hunmin_buffered_preedit_candidate_model_version(const hunmin_buffered_preedit *l)` | Public model/rule version from `meta.json`, plus `/<personal schema version>` or `/none`; `""` when no data is loaded, never NULL. |
| `int hunmin_buffered_preedit_candidate_choose(hunmin_buffered_preedit *l, int i, hunmin_key_result *out)` | Replace the eligible layer-held span with candidate `i`, clear composing/engine/pending-restore state and the candidate list, fill `out` (`consumed=1`, `commit` = replacement text followed by exactly one ASCII space, `preedit=""`) and set the layer's `delivered` string to `out.commit` (so JNI can read `hunmin_buffered_preedit_delivered` without a struct return). The trailing space is delivered text only (FE24 2026-12-27 amendment, #514): candidate identity/rank/FE25 full-word text stay unsuffixed; empty remainder commits one space. Returns 1; 0 for stale/out-of-range index or ineligible candidate, changing nothing (including no space) and clearing the delivered string so an earlier commit cannot be replayed (#515). |
| `void hunmin_buffered_preedit_candidate_context_clear(hunmin_buffered_preedit *l)` | Clear the in-memory previous-word ring (explicit reset or fresh/different document/editor, FE23; temporary focus loss preserves it). Also cleared by `reset`, layout/mode/language change, and `external_text`. |
| `void hunmin_buffered_preedit_candidate_suspend(hunmin_buffered_preedit *l, int suspended)` | Engine-visible FE21 Hanja-session flag: `suspended != 0` immediately invalidates the cached FE24 list (count 0, generation advances), makes `refresh` return 0, and makes the classifier ignore the FE24 selection key; `0` re-enables FE24 refresh on the next call. Frontends call it when a Hanja suggestion/conversion session opens and closes. |
| `void hunmin_buffered_preedit_candidate_set_personal_state(hunmin_buffered_preedit *l, const hunmin_candidate_personal_state *state)` | Optional #428 provider handle (§5); NULL detaches. State may be changed between refreshes; a failing/mismatched provider falls back to public-only for that refresh. |

Accessor bounds: for invalid `i`, string accessors return `""`, numeric accessors
return `NAN`, guard/first-error return 0/-1. `candidate_choose` clears the judged
display state as a boundary would and updates the layer's delivered string. Declining
or dismissing needs no engine call: the frontend records the FE25 outcome and the next
layer call/refresh replaces the list; the engine stores no raw text for FE25.

**Invalidation list** (generation counter; any of these makes indices stale and
`choose` return 0): `process_key`, `commit_word`, `take_word`, `reset`,
`external_text`, `toggle_language`, layout or mode change, `candidate_context_clear`,
personal-state change, and option changes affecting the model (`candidate_surface`,
`candidate_max`, `candidate_edit_radius`, `candidate_min_margin_milli`,
`candidate_guard_dist0`, `candidate_guard_suppress_valid`). Selection-key options
(`candidate_select_key_0..7`, `candidate_select_shift_0..7`, legacy
`candidate_select_key`/`candidate_select_shift`, and the removed
`candidate_digit_select`) are routing-only and return before invalidation (§2.7).
`refresh` replaces the list for the current generation. A successful candidate
selection (`candidate_choose`/`candidate_choose_at`) also clears/consumes the
word state and cancels any pending #339 mixed request via the shared job
sequence (the deferred mixed contract in `docs/DESIGN-MIXED-STEM-PARTICLE.md`
§Input-latency protection); `candidate_choose_at` clears any prior pending
judgement and the delivered string at entry on stale/version-mismatch failure
exactly as §3.3/`candidate_choose` (#515).

### 2.3 Parameters, kinds and limits

Show/select policy and thresholds remain #308's ruling; FE24 requires them exposed as
per-surface parameters with provisional defaults, on the layer's existing integer
option vocabulary (`hunmin_buffered_preedit_set_option`/`get_option`):

| option | values / provisional default | owner |
|---|---|---|
| `"candidate_surface"` | 0 = physical (default), 1 = on-screen; frontend states its surface | surfaces (#461–#463) |
| `"candidate_max"` | 1..16, default 5; hard cap 16; engine list cap, not shown count | engine limit; shown count/options are §11.2/#308 |
| `"candidate_edit_radius"` | 0 or 1 (default 1); values >1 rejected | engine; radius 2 out of scope |
| `"candidate_min_margin_milli"` | minimum top1−runner-up margin in milli-score units; default 0 (no policy suppression) | #308 / #464 calibration |
| `"candidate_guard_dist0"` | 0/1, default 1 (distance-0-first) | engine; measured necessity |
| `"candidate_guard_suppress_valid"` | 0/1, default 0 (suppress corrections when `T` is a valid lexicon word) | #308; measured trade in §6 |
| `"candidate_select_key"` | legacy cursor binding: 0 (default) or US base key code (0..0x7F); compatibility only, not exposed in settings | §2.7; routed by the shared classifier |
| `"candidate_select_shift"` | 0/1, default 0; row of the legacy `candidate_select_key` | §2.7 |
| `"candidate_select_key_0"` .. `"candidate_select_key_7"` | binding code per displayed rank; defaults F1 (rank 0), F2 (rank 1), ranks 2..7 unbound | §2.7 (#308); routed by the shared classifier |
| `"candidate_select_shift_0"` .. `"candidate_select_shift_7"` | 0/1 per rank, default 0; exact Shift match for that rank binding | §2.7 (#308) |
| `"candidate_digit_select"` | removed (not accepted or read; no digit-selection option; explicit digit/Space bindings are ordinary configured rank/legacy bindings per ruling B) | §2.7 (#308) |

Every selection-key option above is routing-only and non-invalidating: `set_option`
returns before `hm_cand_invalidate`, and `get_option` reads back the accepted value
(§2.7). The internal `digit_select` field/default/calls are removed at
implementation.

Shown count and exact-entry visibility are separate display options (`candidate_shown_max`, default 2 as the #308 trial provisional default, range 1..8; `candidate_show_exact`, default 0) defined in §11.2; they do not change the engine list or its `candidate_max` cap. A provisional relative-confidence percentage may be shown beside each candidate when two or more are shown (formula and display rules in §11.2); it is a presentation-only trial for #308, not a calibrated probability or a ruling.

Kinds are the two FE25 values, `completion` and `correction`. Lists are deduplicated by
word and sorted by score; ties break on higher frequency, shorter key sequence,
lexicographic key bytes, then word bytes. The exact typed word appears only as the
distance-0-first guard entry when it is a valid lexicon word; frontends may hide it.
Only a bounded list (default 5, hard cap 16) is materialised. Radius-2 (`<=2` edits) is
**not part of this implementation**: no idle option, API, cancellation protocol or
guard bit; a future design must define an explicit start/result/cancel contract. The
task's justification: transposition is now a one-edit operation, and measured ≤2 sets
raise fanout to 17–58 (6–23 weighted), raise correct-word false suggestions to 19–21 %, and
cost hundreds of milliseconds.

### 2.4 Replacement, syllable commit and TSF interim (FE24, FE5, FE18, FE23)

> **Superseded 2026-12-26 (issue #509):** The Backspace/`keys_unreliable`/
> `pending_restore` clause below is the pre-#509 rule and is retained as
> measurement history. Current mechanism: `docs/DESIGN-BACKSPACE-SNAPSHOT.md`;
> requirement: `docs/SPEC-FRONTEND.md#§FE18` (2026-12-26 amendment).

The layer separates three pieces of word state. (a) The **search key sequence**
`word_keys` is the full reliable canonical key-token sequence of the word from word
start to now, including the keys whose output is already in `client_prefix`;
candidate generation, prefix/edit search, kind classification (`T`) and scoring always
use this whole-word sequence, never only the layer-held remainder. (b)
`client_prefix` is the text already handed to the client/document since the word
started, normalised on both sides to complete Hangul syllable tokens (layer text is
NFD jamo; it is grouped into syllables before comparison, and candidate words come
from the stored lexicon text in the same normalisation). (c) `held_from_key` is the
key-slot index where the layer-held span starts, used **only** to bound the
replacement span on `choose`; it does not limit the search key sequence. Every path
that moves text out of the layer records `client_prefix` and advances
`held_from_key`: `PER_SYLLABLE` syllable commits (`FE5`),
`HUNMIN_COMMIT_AT_BOUNDARY` `take_word()` calls (TSF interim delivery), and a
`word_cap` half-flush. The state is cleared at a word boundary, `reset`,
focus/document change, layout/mode/language change or `external_text`.

- **Word-unit commit (`HUNMIN_COMMIT_AT_BOUNDARY`) with no client-delivered text:**
  the layer holds the whole word; choosing candidate `i` replaces the whole word,
  clears state, and returns the candidate followed by exactly one ASCII space as
  `out.commit` once (FE4; FE24 2026-12-27 amendment, #514). The space is delivered
  text only, not part of the candidate identity or FE25 full-word text.
- **Syllable-unit commit (`HUNMIN_COMMIT_PER_SYLLABLE`, FE5) and any word with a
  non-empty `client_prefix` (TSF interim `take_word`, `word_cap` flush):** earlier
  text is already in the client and cannot be reopened. Eligibility is at **complete
  Hangul syllable boundaries**, not byte/jamo prefix: normalise the candidate's
  rendered word to Hangul syllable tokens and require `client_prefix` to be a whole
  sequence of delivered syllables (never ending mid-syllable/mid-jamo; if a split cap
  left a partial syllable, return empty list) and require the candidate's syllable
  sequence to begin with exactly that sequence. A candidate differing in or shorter
  than a delivered syllable is omitted (so `가` delivered, candidate `각` is rejected,
  and `가` delivered with held `나`, candidate `가` is eligible with empty suffix).
  Search still uses `word_keys` for the whole word (`가`+`나` keys), so candidates for
  `가나…` are found and filtered by the `가` syllable prefix; searching only the `나`
  remainder would find nothing matching `가`. When eligible, the candidate's
  remainder after `client_prefix` replaces only the layer-held span (from
  `held_from_key` through the in-flight syllable) and returned as `out.commit`
  followed by exactly one ASCII space (FE24 2026-12-27 #514); an empty remainder is
  valid: `out.commit=" "` (the single delivered space), the in-flight preedit is
  cleared, and the client keeps the delivered prefix. The layer stores the syllable boundary/key index
  when each syllable is delivered so the filter needs no frontend buffer (FE3).
- **TSF interim:** `take_word()` is still word-unit policy, but it moves finished
  syllables into the document; the layer records them in `client_prefix` and advances
  `held_from_key` for the replacement span, while `word_keys` remains the whole-word
  sequence. Refresh therefore searches the whole word (so `가` delivered + `나` held
  searches `가나` keys), filters candidates at the `가` syllable boundary, and
  `choose` replaces only the layer-held remainder, appends the FE24 2026-12-27
  delivery space, and never rewrites document text.
  If everything is delivered and the engine holds nothing, refresh returns 0.
- **After Backspace / FE18 (pre-#509 rule; superseded 2026-12-26 by `docs/DESIGN-BACKSPACE-SNAPSHOT.md` and the FE18 amendment):** if a Backspace deleted into the word, `keys_unreliable`
  is set; refresh abstains (0) rather than suggesting candidates for text not on screen.
  A lazy `pending_restore` resolves as the next key's normal path does; choosing a
  candidate clears it.
- **Boundaries:** a declined key (space, punctuation, unmapped digit) remains a
  boundary (FE2/FE4); the composing word is delivered before a candidate can replace
  it.

### 2.5 Shared key rule, selection key and Hanja coexistence (FE2, FE21)

The shared classifier (`hunmin_buffered_preedit_classify`) owns routing; frontends
only map platform keys to `hunmin_key_event` and obey the answer. Append-only
additions and the configurable selection-key contract (2026-12-25, #308) are in
§2.7; the earlier single-key `candidate_select_key` is retained there as a
legacy cursor binding.

- `hunmin_key_action` value `HUNMIN_KEY_CANDIDATE_SELECT = 5`: the event is a
  bound FE24 selection key while a FE24 list is open and current.
- Precedence, in order: (1) language key; (2) FE24 selection target (§2.7)
  when the FE24 list is current (`candidate_count>0`, `ev.candidates_open`
  true, and `candidate_suspend` is false), no chord modifier, and a rank binding
  or legacy cursor binding matches → `HUNMIN_KEY_CANDIDATE_SELECT`; (3) the
  open candidate list's existing navigation/enter/escape keys →
  `HUNMIN_KEY_CANDIDATE`; (4) chord; (5) unmapped/named key; (6) feed. This is
  the engine classifier order inside §2.7's combined dispatch order (language
  trigger -> Hanja trigger/list routing -> FE24 selection -> open-list keys ->
  chord/named/unmapped/feed). Default rank bindings are F1 (rank 0) and F2
  (rank 1); no digit or Space key is bound by default (explicit digit/Space
  bindings per ruling B are ordinary configured bindings), and unclaimed keys
  follow the normal host/typing rule.
- On `CANDIDATE_SELECT` the frontend resolves the engine target from §2.7
  (displayed rank or legacy cursor row), calls `candidate_choose` for that
  item, delivers `out.commit`, and resets the list; on a stale `0` it
  reclassifies the key. Taps call `candidate_choose` directly. This keeps
  precedence/binding in the engine while cursor/highlight presentation stays in
  the frontend for the legacy cursor binding (ReqMode3, FE2).
- **Coexistence with FE21 Hanja conversion:** only one candidate session owns the
  layer/window at a time. Because the engine's existing suggest table is process-wide
  in `candidate_tables.c` and conversion state is frontend-owned, the layer exposes an
  explicit engine-visible flag: `hunmin_buffered_preedit_candidate_suspend(l, 1)` is
  called by the frontend when the Hanja key/F9 opens a suggestion/conversion session
  and `(l, 0)` when it closes. `suspended != 0` immediately clears the cached FE24
  list (count 0, generation advances) and forces `refresh` to 0, so a stale list with
  `candidate_count > 0` cannot survive into the Hanja window; the classifier checks
  the flag before the FE24 selection binding and therefore leaves FE21 keys to the
  open Hanja list (`HUNMIN_KEY_CANDIDATE`) or the normal key rule. Closing Hanja
  clears the flag and FE24 refresh resumes on the next key. Existing
  `hunmin_suggest_*`/`hunmin_conversion_*` span/step/cancel semantics are unchanged,
  and no frame carries both lists.

### 2.6 No per-layout code

The core selects data by the active layout's string id and the layer's surface option,
never branching on a layout name/number (AGENTS.md "The one idea", FE12). A layout
without a key index or error model for the current surface yields an empty list.

### 2.7 Configurable candidate selection keys (issue #308)

Implements the 2026-12-25 FE24 amendment (`docs/SPEC-FRONTEND.md` §FE24) and
FE25 option-vocabulary amendment (`docs/SPEC-FRONTEND.md` §FE25), and integrates
with the dependency-aware configuration requirement FE26 (`docs/SPEC-FRONTEND.md`
on `task/498-frontend-config`, branch tip `a3d2f40`, not yet on master; issue #498).
Requirement text lives only in the SPECs. This section defines the engine
vocabulary, canonical key representation, classifier/target contract, frontend
configuration and persistence, FE25 option shapes, resolved decisions and test
plan.
It supersedes the trial plain-digit `1`/`2` selection and the
`candidate_digit_select` option in this document and in
`docs/DESIGN-AUTOSWITCH-CANDIDATES.md`; earlier passages remain historical unless
updated. Validation of this revision is recorded in §14 below.

**Maintainer decision 1 (resolved 2026-12-25) — ruling B.** Explicit digit
and Space bindings are allowed when the user explicitly configures them; defaults
remain F1/F2. No digit or Space key is claimed for candidate selection by default
or through the removed `candidate_digit_select` option. Engine option validation,
the shared canonical codec and frontend capture/validation accept digits
(`0`..`9`) and Space (`0x20`) as printable character bindings; while the FE24 list
is current, open and the bound displayed rank exists, an explicitly bound digit or
Space selects the bound candidate, and otherwise digits and Space keep their
normal layout/literal/boundary/ReqMode6 behaviour. Uppercase letters and
non-US/non-ASCII characters remain outside the binding grammar. Defaults remain
F1 for rank 0, F2 for rank 1, ranks 2..7 unbound.

**Maintainer decision 2 (resolved 2026-12-25) — recommendation A.** Keep
`candidate_select_key`/`candidate_select_shift` and the TSF legacy environment
overrides (`HUNMIN_TSF_CANDIDATE_SELECT_KEY`/`_SHIFT`) only as deprecated
internal/test compatibility, with no user-facing configuration row. The
user-facing configurable mechanism is `candidate_select_keys` (default F1/F2),
mapped to the per-rank engine options `candidate_select_key_0..7` /
`candidate_select_shift_0..7`. The retained legacy cursor option accepts the same
canonical printable set (including digits and Space under ruling B) and `0` to
unbind; it is checked after rank bindings and never exposed in settings.

**Maintainer decision 3 (resolved 2026-12-25) — recommendation A (role split).**
#308 owns the engine options/defaults, key representation and classification,
the shared canonical binding codec and event normalization in
`frontends/common`, and candidate selection-key persistence/config actions.
#498/FE26 owns the shared configuration framework — option inventory,
dependency evaluation and row availability, and full settings surfaces —
integrating #308's candidate selection options without duplicating option
definitions. Coordinate shared frontend files and branches accordingly: #308
supplies the option descriptor/persistence/config actions and #498 builds the
dependency-aware full settings surfaces around them; no private per-frontend
dependency model or duplicate option storage is added by #308.

**Maintainer decision 4 (resolved 2026-12-25) — recommendation A (preserve
partial run-meta merge compatibility).** `normalize_run_meta` keeps accepting
partial option objects and fills missing keys from the selected shape's defaults;
shape detection is: any legacy-only key (`candidate_select_key`,
`candidate_digit_select`) -> legacy; presence of `candidate_select_keys` ->
current; common-only keys -> current; mixed legacy/current keys -> reject.
Missing keys normalize to the shape defaults (current `candidate_select_keys`
remains `null`; producer-provided defaults path writes `"F1,F2,,,,,,"`). The
existing selfcheck `rm_omitted` stays compatible, with added shape tests. All
four §2.7 maintainer decisions are now resolved; no open decision remains here.

**Engine option vocabulary and defaults.** All selection options are per-layer
integer options on `hunmin_buffered_preedit_set_option`/`get_option`. Every
selection option, including the legacy cursor options, is **routing-only**:
`set_option` returns true/false for accepted/invalid values and **returns before
`hm_cand_invalidate`**, so the candidate list and generation are unchanged;
`get_option` reads back the accepted value. Implementation removes the internal
`digit_select` field and its default and every `candidate_digit_select` call
(`tsf.cpp`, `candidate_frontend.c` `apply_options`/`warm_probe`, Android
`applyCandidateTrialOptions` and tests).

| option | values / default | meaning |
|---|---|---|
| `"candidate_select_key_0"` .. `"candidate_select_key_7"` | binding code below; defaults: rank 0 = F1, rank 1 = F2, ranks 2..7 = 0 (unbound) | selection key for displayed candidate rank `r` (0-based `rk`) |
| `"candidate_select_shift_0"` .. `"candidate_select_shift_7"` | 0/1; default 0 | whether that rank binding requires Shift held (exact shift match) |
| `"candidate_select_key"`, `"candidate_select_shift"` | legacy cursor binding: 0 or a canonical printable US base key code (including digits and Space under ruling B); shift 0/1; default 0/0 | deprecated internal/test compatibility per resolved decision 2: when non-zero, selects the frontend's highlighted/cursor displayed row (`HUNMIN_CANDIDATE_SELECT_CURSOR`); no user-facing configuration row; checked after all rank bindings |
| `"candidate_digit_select"` | removed | `set_option` returns false, `get_option` returns false, and no option value claims a digit |

Binding code encoding for `candidate_select_key_r`:

- `0` — unbound.
- Printable US-QWERTY base keycap in the canonical set below (matched only on
  `ev->id == HUNMIN_KEY_TEXT`); shift compared by the single predicate
  `shift_held(ev) = ev->shift != 0 || (ev->mods & HUNMIN_MOD_SHIFT) != 0`.
- `0x100 + hunmin_key_id` for named function keys `HUNMIN_KEY_F1` ..
  `HUNMIN_KEY_F12` only (F1 = `0x100 + HUNMIN_KEY_F1`). Matched **by `id`
  only**: `ev->id == HUNMIN_KEY_Fr`, the configured shift predicate, and no
  chord modifiers; `ev->base` is ignored for named matching. Named list keys
  (Enter/Escape/arrows/PageUp/PageDown) and every other value are rejected by
  `set_option` (returns false). A character/legacy binding requires an explicit
  `ev->id == HUNMIN_KEY_TEXT` guard: a named F-key event with a non-zero base
  (for example TSF's current `VkToBase(0x70)` returning `'p'`) can never match a
  character or legacy cursor binding.

`hunmin_key_id` gains append-only values `HUNMIN_KEY_F1 = 9` through
`HUNMIN_KEY_F12 = 20` after `HUNMIN_KEY_ESCAPE = 8`; `hunmin_key_event` keeps its
layout (`id` is the named key, `base` is `0` by adapter construction, `shift` and
`mods` carry state). No exported symbol is removed or changed:
`hunmin_buffered_preedit_candidate_select_target` and
`HUNMIN_KEY_CANDIDATE_SELECT` carry the new rank targets;
`HUNMIN_CANDIDATE_SELECT_CURSOR (-2)` remains for the legacy cursor binding.

**Canonical key representation for printable bindings across physical
frontends.** Selection matching uses one canonical `(base, shift)` pair, the
same representation the layout schema already uses: `base` is the **unshifted
US-QWERTY base keycap** over lowercase letters `a-z`, digits `0-9`, US
punctuation `` ` - = [ ] \ ; ' , . / ``, and Space `0x20`; uppercase letters
and non-US/non-ASCII characters are outside the printable binding grammar.
Digits and Space are valid explicit bindings under maintainer ruling B (never
created by default and never claimed through the removed digit option);
`shift` is 0/1. Frontends must normalise platform printable
keys to this canonical pair once, in one shared helper in `frontends/common`
(FE11), rather than comparing shifted symbols in each adapter:

- TSF's `VkToBase` already yields the unshifted base and carries Shift in
  `ev.shift`; keep that mapping.
- fcitx5 and IBus already lowercase uppercase letters into base+shift; they
  must also map shifted US punctuation symbols to their unshifted base with
  `shift = 1` (and unshifted punctuation to base with `shift = 0`), using the
  shared US shifted-key table (for example `!`->`1`, `@`->`2`, `:`->`;`,
  `"`->`'`, `<`->`,`, `>`->`.`, `?`->`/`, `~`->`` ` ``, `_`->`-`, `+`->`=`,
  `{`->`[`, `}`->`]`, `|`->`\`, `)`->`0`; uppercase `A`-`Z` ->
  lowercase+shift). A symbol outside the US printable set never matches a
  printable selection binding. Layout/composition feeding uses the same
  canonical event, so the three frontends agree on `(base, shift)` for shifted
  punctuation (cross-frontend translation vectors in the test plan).
- Non-printable function keys map to named ids: TSF in `MakeKeyEvent`/`VkToKeyId`
  must **explicitly force `ev.base = 0`** for `VK_F1`..`VK_F12` (because
  `VkToBase` currently falls through and returns `0x70`..`0x7B` for them);
  fcitx5 maps `FcitxKey_F1`..`F12` in `kSymKeyIds`; IBus maps
  `IBUS_KEY_F1`..`F12` in `hunmin_ibus_translate_key`. Unclaimed F keys remain
  keys of passage / boundary-pass, never composition input; TSF's F-key
  drain/pass shortcut runs only after Hanja and the classifier decline the key.

**Canonical binding list string (shared by configuration and FE25).** One ASCII
string encodes eight slots for displayed ranks 0..7, comma-separated, each slot:
empty (unbound), `F1`..`F12`, or `U+XXXX` (four uppercase hex digits of a
canonical printable base keycap), each optionally prefixed `Shift+`. Grammar is
explicit: no whitespace, no uppercase base characters, no non-US chars, no
duplicate bindings across slots, exactly seven commas/eight slots. The default is
`F1,F2,,,,,,`. Worst-case token length is 12 (`Shift+U+XXXX`); worst-case total
is `8*12 + 7 = 103` ASCII characters; with NUL the maximum storage is 104 bytes.
Codecs and validators cap the string at **103 chars / 104 bytes including NUL**
and reject longer input or truncation. Digits (`U+0030`..`U+0039`) and Space (`U+0020`) are valid explicit
tokens under ruling B; for example `U+0031,U+0020,,,,,,` binds displayed rank 0
to digit `1` and rank 1 to Space, and `Shift+U+0031,F1,,,,,,` binds Shift+digit
`1` and F1. The default remains `F1,F2,,,,,,`; the length bound is unchanged
(103 ASCII characters / 104 bytes including NUL, worst-case token still
`Shift+U+XXXX`). Uppercase base characters (`U+0041`..`U+005A`), non-US and
non-ASCII tokens, duplicates and overflow are rejected by the shared codec,
which is the single definition of the persisted string, the frontend option
values and the FE25 `candidate_select_keys` value; engine options remain integer
codes.

**Selection target, classifier precedence and legacy row semantics.**
`hunmin_buffered_preedit_candidate_select_target(l, ev, &shown_rank_out)` is the
single engine matcher used by `classify` and the select handlers:

1. Returns `-1` unless `l` and `ev` are non-NULL, no Hanja/FE21 session is
   suspended, `ev->candidates_open != 0`, the list is current and non-empty
   (`candidate_count > 0`, `list_gen == gen`), no chord modifier
   (`ev->mods & HUNMIN_MOD_CHORD`) is held, and `ev->id` is either
   `HUNMIN_KEY_TEXT` or `HUNMIN_KEY_F1`..`HUNMIN_KEY_F12`. Closed, empty, stale,
   suspended or disallowed-event states return `-1` and mutate nothing.
2. Checks rank bindings in ascending rank `0..min(7, shown_count-1)` for
   displayed ranks. A character binding matches only when
   `ev->id == HUNMIN_KEY_TEXT && ev->base == key` and `shift_held(ev)` equals the
   configured shift; a named binding matches only when `ev->id` equals the
   configured function-key id and `shift_held(ev)` equals its shift (base
   ignored). A match returns `candidate_shown_index(l, rank)` and writes
   `*shown_rank_out = rank`. Bindings for ranks `>= shown_count` do not match;
   duplicate keys resolve to the lowest rank.
3. Only if no rank binding matches, the legacy
   `candidate_select_key`/`_shift` binding is checked with an explicit
   `ev->id == HUNMIN_KEY_TEXT` guard, `ev->base == select_key`, and
   `shift_held(ev)` equal to `candidate_select_shift`; a match returns
   `HUNMIN_CANDIDATE_SELECT_CURSOR (-2)` with `*shown_rank_out = -1`. A TSF F1
   event with non-zero base can never satisfy this guard.
4. Otherwise returns `-1` (unclaimed; the key follows the normal rule).

`hunmin_buffered_preedit_classify` returns `HUNMIN_KEY_CANDIDATE_SELECT` exactly
when the target returns a rank index or the cursor sentinel. **Engine classifier
order:** (1) `ev->language_key` -> toggle/chord; (2) FE24 selection target;
(3) open-list navigation/Enter/Escape when `ev->candidates_open` ->
`HUNMIN_KEY_CANDIDATE`; (4) application chords -> `HUNMIN_KEY_BOUNDARY_PASS`;
(5) named/unmapped key -> `HUNMIN_KEY_BOUNDARY_PASS`; (6) feed. **Combined
dispatch order with frontend checks:** language trigger (host/frontend or engine
language-key flag) -> Hanja trigger and active Hanja `ListKey`/`EatsListKey`
routing (FE21; FE24 is suspended while Hanja is active) -> engine classifier
(selection, then open-list keys, then chord/named/unmapped/feed). Thus a binding
colliding with the language trigger or Hanja trigger/list never overrides it;
the FE26/#498 dependency check should also reject or warn on such collisions.
Unclaimed bindings — hidden/closed/stale/empty/suspended list, unavailable display
(see below), rank not displayed, wrong shift, chord modifier, or unconfigured
key — pass to the host; function keys stay keys of passage. An explicitly bound
digit or Space matches like any character binding (`id == HUNMIN_KEY_TEXT`,
canonical base, shift predicate) and selects its displayed rank only while the
list is current/open; absent such an explicit binding (the default!), or when
unclaimed, digits and Space keep their normal layout/literal/boundary/ReqMode6
meaning.

On `HUNMIN_KEY_CANDIDATE_SELECT`, frontends use the existing choose/settle
contract (`docs/DESIGN-AUTOSWITCH-CANDIDATES.md` §5.2): a rank target selects the
mapped engine index through `candidate_choose`; the cursor sentinel resolves the
frontend's highlighted displayed row — TSF has no cursor and treats `-2` as
shown rank 0, while the shared Linux candidate frontend uses its view cursor
(default row 0) via `handle_select_key`. Stale `candidate_choose == 0`
reclassifies without writing a selection; success drains judgement once, delivers
and settles the candidate, then applies the mode rule.

**Additional ranks, unavailable display and frontend contract.** Ranks 2..7
default unbound: a third or later shown candidate is key-selected only with a
configured binding for that rank. `candidate_shown_max` (default 2, trial) governs
displayed count; raising it activates configured bindings for new ranks and
lowering it leaves higher bindings stored but dormant. The selection target sees
only layer/list state (`suspended`, `candidates_open`, count/generation), not
secure-field state, frontend presentation filters or CandidateEnabled; therefore
**frontends must set `ev.candidates_open = 0` whenever the candidate surface is
not actually visible with a non-empty current shown list**, and must hide/clear
or suspend the layer view at the same time. Concretely:

- `CandidateEnabled=false` (fcitx5/IBus) or candidate display disabled: config
  change clears/hides the FE24 view, `candidates_open` callback reports 0;
  F1/F2 are unclaimed.
- Secure field (TSF19, Android secure editor, fcitx5/IBus secure detection):
  secure handling hides/clears/suspends and reports `candidates_open = 0` (TSF's
  `HintBypass` routes the key before the classifier); F1/F2 are unclaimed.
- TSF interim or non-replaceable filtering (FE5/FE18 delivered-prefix filtering,
  hidden exact rows, empty shown list): `suggestActive_` and the window are false
  /hidden when shown rows are 0 and `candidates_open` is reported 0; F1/F2 are
  unclaimed and follow keys-of-passage/host behaviour.
- Hanja active/suspended, closed, stale or empty FE24 list: target returns -1;
  the frontend passes the key normally (Hanja list routing first while active).
- Android has no runtime candidate surface on hardware layers and all Android
  layers have selection bindings zeroed (below); its touch layer never receives
  hardware F-key events.

Frontends must not fake `candidates_open=1` while presentation is suppressed; the
engine additionally enforces non-empty current list and rank < shown_count. Tests
assert F1/F2 unclaimed in every state above.

**Per-frontend configuration, persistence and #498/FE26 integration (decision 3
resolved as role split A).** #308 owns engine options/defaults, key
representation/classification, the shared canonical binding codec and event
normalization, and candidate selection-key persistence/config actions (including
persisted config fields/loaders, apply and reset actions). #498/FE26 owns the
shared configuration framework: option inventory, dependency evaluation/row
availability, and full settings surfaces, integrating #308's candidate selection
options without duplicating option definitions. Coordinate shared frontend files
and branches accordingly: #308 provides the option descriptor/persistence/config
actions and #498 builds the dependency-aware full settings surfaces around them;
no private per-frontend dependency model or duplicate option storage is added by
#308. For #498/FE26 dependency rows the option inventory entry is `candidate_select_keys`
(one option, eight slots), owned by the engine vocabulary/shared codec; default
and reset restore `F1,F2,,,,,,`; row dependency rules: candidate presentation
data ready on that frontend (see read-back seam), rank `r < candidate_shown_max`,
and conflict warnings/rejections for Hanja trigger or language-key collisions.
**Coordinated implementation item with #498/FE26:** reconcile the #498
descriptor table (branch tip `a3d2f40`) so `candidate_select_keys` maps to the
engine options `candidate_select_key_0..7`/`candidate_select_shift_0..7` and
records legacy cursor handling, rather than defining a duplicate option or a
private frontend parser.

**Read-back/status seam.** Selection binding values and `candidate_shown_max`/
`candidate_show_exact` are read back via `hunmin_buffered_preedit_get_option`.
Candidate-data availability has **no presence/status query in `hunmin.h` today**;
`hunmin_ctx_autoswitch_data_status` is not equivalent (it is the combined
autoswitch gate requiring `modes/en-US.json` plus recognition data, while the
Hangul candidate model can serve with only candidate core data, and it does not
take `surface`/`layout`). The recommended append-only addition (accepted into
`libhunmin/tests/abi/symbols.txt` at implementation under FE15) is the
**proposed** symbol
`int hunmin_ctx_candidate_data_status(const hunmin_ctx *ctx, const char *surface,
const char *layout)` (same proposed name to be recorded identically in #308 and
#498/FE26 descriptors) returning a closed enum (ready; core missing/broken; pair
index/error missing/broken; error for NULL/bad args), checked with the same
bounded header/shape probes as `hunmin_ctx_candidate_prepare` and cached per ctx.
Until that query exists, FE26 dependency rows may only read cached frontend
prepare state already present per implementation (Android `CandidateLifecycle`
state, TSF layer `candidate_prepare` result, Linux shared candidate prepare/warm
probe result); they must not present an unverified availability claim. The path
must not do heavy data loading on the UI/key path.

| frontend | #308: persisted config and config actions | #498/FE26: full settings surface and dependency rows | test/measurement seam only |
|---|---|---|---|
| TSF | registry `HKCU\Software\Hunmin\TSF` `REG_SZ` value `CandidateSelectKeys`; new `HunminTsfConfig` field `candidateSelectKeys` and dedicated cap `HUNMIN_TSF_CANDIDATE_SELECT_KEYS_CAP 128` (buffer includes NUL; canonical max 103 chars/104 bytes); **dedicated loader/saver like `loadSpecialMods`**, never `loadSlot`'s 64-byte layout buffer. Precedence: non-empty env `HUNMIN_TSF_CANDIDATE_SELECT_KEYS` > non-empty registry value > default `F1,F2,,,,,,`; empty env/absent or empty registry -> default; invalid/over-cap value fails closed to default with a log line; save validates NUL-termination/canonical grammar/cap and returns FALSE instead of truncating; empty-string registry value or reset restores default (reset writes default or deletes the value; loader yields default either way). | Both WinUI settings exe and interim Win32 dialog expose per-rank capture rows for ranks 0..7 in parity (TSF15; #498 full settings surface using #308 persistence/config actions), e.g. label "Candidate selection key (rank N)", capture control and reset-to-default per row or shared reset; #498/FE26 disables/explains rows when rank >= shown_max or candidate presentation unavailable; invalid/duplicate/forbidden capture rejected with a message; labels/widget wording implementation choice recorded in #498 implementation note; **no user-facing row for any legacy cursor option**. | Legacy `HUNMIN_TSF_CANDIDATE_SELECT_KEY`/`_SHIFT` remain deprecated internal/test-only cursor override per resolved decision 2, never persisted/settings; `_KEYS` is a test-only canonical-list override; `candidate_digit_select` removed. |
| fcitx5 | `HunminConfig` `Option<std::string> CandidateSelectKeys` persisted in addon config; codec validation on load/apply, apply/config action to bound layers; invalid stored value rejected/logged with default fallback. | #498/FE26 full config UI row(s) exposing the binding setting with key capture/reset and dependency-disabled reasons; implementation choice recorded by #498: preferred custom per-rank key-capture widget, else a validated text-entry row showing the token grammar/help with invalid input rejected (no silent acceptance), plus reset to default. | Direct engine options/config object in tests; no env-only user path; legacy cursor option not exposed (deprecated internal/test-only per resolved decision 2). |
| IBus | GSettings key `candidate-select-keys` (type `s`) in the existing schema; codec validation on store/apply, apply/config action and reset semantics. | #498/FE26 full settings window rows with key capture per displayed rank, reset to default and dependency/disabled reasons; invalid input rejected. | GSettings test backend/direct engine options; legacy cursor option not exposed (deprecated internal/test-only per resolved decision 2). |
| Android | None. No selection-key persistence/config. **All Android layers** (touch and hardware, not only the `candidateSurface=true` touch layer) set `candidate_select_key_0..7 = 0` and shifts 0; remove internal digit option call. | #498/FE26 adds no selection-key row/surface; on-screen remains tap/gesture only; hardware candidate surface and selection keys out of scope (KP27). | Engine/tap paths and tier-E1 tests; update/remove existing assertions in `CandidateSurfaceTest.kt` (lines/assertions for `candidate_digit_select` and the classifier `candidate_select_key` test), `candidate-frontend-test.c` (digit-trial assertion), `candidate-model-test.cpp` (digit/F-key selection cases), TSF `tsf-suggestion-test.cpp` digit/select-key cases, and add Android hardware-layer unbound assertion. |

FE11 placement: key normalization, #308 canonical codec and config parsing/
persistence helpers live in `frontends/common`, not adapters; #498/FE26 full
settings-surface/dependency integration also follows FE26/FE11 and coordinates
shared frontend edits with #308. Current measured advisory baseline with
`PYTHONUTF8=1 python3 tools/check-frontend-invariants.py` is fcitx5 **968** code
LOC and IBus **998** code LOC (not the earlier 930/917); implementation records
the measured adapter delta and keeps shared parsing/config outside adapters.
(LOC is advisory only under FE11 amended 2026-12-24.)

**FE25 option vocabulary, shapes and producer.** Suggestion ring records v1/v2
have no option fields; no C or Kotlin run-meta/option writer exists. Run metadata
is produced by the live-stack run-meta producer (`tools/linux-candidate-live.py`)
and validated by the Python schema/reader/proposal tools
(`tools/suggestion_schema.py`, `tools/suggestion-record.py`); the C/shared codec
parses frontend configuration only. Exact option sets:

- **Current five-key set:** `candidate_shown_max`, `candidate_show_exact`,
  `candidate_min_margin_milli`, `candidate_select_keys`, `option_source`.
  `candidate_select_keys` uses the 103-char canonical grammar above and an
  explicit validator (it cannot use `_no_path_string`, whose character class
  forbids commas); explicit digit and Space bindings are valid tokens per ruling
  B (e.g. `U+0031,U+0020,,,,,,`), while the default remains `F1,F2,,,,,,`. Exact
  expected representations so fixtures assert one output:
  `default_run_config()` returns the current shape with
  `candidate_select_keys: null` (all five option values null except
  `option_source: "default"`, `provided: false`); a producer-provided
  defaults path / explicit run metadata recording effective engine defaults
  writes the canonical codec string `candidate_select_keys: "F1,F2,,,,,,"`
  (with `candidate_shown_max: 2`, `candidate_show_exact: 0`,
  `candidate_min_margin_milli: 0`, `option_source: "default"`). A partial
  run-meta object omitting `candidate_select_keys` keeps `null` in the
  normalized current shape; it is not silently replaced by the codec string.
- **Legacy six-key set:** `candidate_shown_max`, `candidate_show_exact`,
  `candidate_min_margin_milli`, `candidate_select_key`,
  `candidate_digit_select`, `option_source`. Current readers/validators accept
  it unchanged for existing reports/meta/fixtures/`--run-meta`; legacy input
  stays legacy on output (no fabricated mapping to rank bindings). Provide an
  explicit legacy default shape for normalization. This FE25 legacy shape is a
  reader compatibility format only; the engine legacy cursor option is
  deprecated internal/test compatibility per resolved decision 2 with no
  user-facing row.
- **Shape consistency:** `normalize_run_meta`, `check_run_config`,
  `check_meta` (including evidence `run_config`) and proposal option code share
  one shape validator: complete current or complete legacy set for output; mixed
  current+legacy keys, unknown keys or missing required keys fail closed. The
  current inconsistency (legacy `candidate_select_key` validated in some paths,
  `candidate_digit_select` not in the evidence check) is resolved by that shared
  validator; current reports never write `candidate_digit_select`.
- **Partial `--run-meta` behavior (decision 4 resolved as A):** preserve partial
  merge. Shape is detected from legacy-only keys (`candidate_select_key`/
  `candidate_digit_select` -> legacy) or `candidate_select_keys` (current);
  only common keys -> current. Both legacy-only and current-only keys -> reject.
  Omitted keys of the detected shape fill from its default shape; the existing
  selfcheck `rm_omitted` expectation is preserved and shape tests cover
  legacy-only, current, common-only and mixed rejection.
- **Legacy fixtures/readers:** existing legacy records/reports read as before;
  old readers encountering the current set fail closed (unknown
  `candidate_select_keys`/missing `candidate_digit_select`). Ring schema stays
  unchanged; tool version bumps at implementation. The schema fixture/selfcheck
  covers current, legacy (including `candidate_digit_select` validation in
  report/meta/evidence), mixed rejection, partial shapes and producer output.
- **`tools/linux-candidate-live.py`:** its run_meta mapping changes from legacy
  `candidate_select_key: "tap"` / `candidate_digit_select: 1` to the current set
  with `candidate_select_keys: "F1,F2,,,,,,"` (plus shown max 2, show exact 0,
  margin 0, option_source "default"). A non-zero legacy cursor binding is not a
  rank binding and cannot be represented in `candidate_select_keys`; a legacy
  cursor experiment emits the legacy option set with `candidate_select_key`
  (test/measurement seam only), never a fabricated rank slot.

**FE11/measurement and release/ABI implications.** Append-only
`HUNMIN_KEY_F1`..`F12` enum values keep existing values; no exported symbol is
removed; `candidate_select_keys` options are new string option names.
Old-frontend/new-library compatibility: an old frontend calling
`candidate_digit_select` gets false and **loses the digit trial selection** under
the new library (digits are no longer consumed as selection); its legacy cursor
binding still works; F-key pass-through behaviour is unchanged (old frontends
never send named F-key ids, so rank bindings do not fire there). New frontends
require the matching library for the new option names and named ids; the release
ships library and frontends together. Release notes record the FE24/FE25 change
(trial digit selection gone; default F1/F2 while candidate window open; keys
persisted per frontend; FE25 option vocabulary legacy accepted). No code, tests
or data are changed by this design task; test-suite budget is checked before
implementation.

**Test plan (implementation phase; budget check first).** No test registration
in this design task. Run `tools/ci-time-budget.sh build` before adding/extending
tests and prefer existing targets (`engine-key-rule`, `candidate-model-test`,
`candidate-frontend`, `tsf-test`, `engine-d2-ui`, `engine-d1-ibus`,
`engine-d2-ibus-ui`, `engine-android-e1`, `suggestion-record-selfcheck`/vector);
record measured delta and explicit existing test updates (digit/select-key
assertions named above).

- **Engine/options/classifier:** defaults F1/F2/ranks 2..7 unbound;
  `candidate_digit_select` set/get false; internal digit field/calls absent;
  every selection option (rank and legacy) set/get does not invalidate the list
  or generation; invalid binding values rejected; input range/grammar per
  ruling B (digits and Space accepted as explicit bindings; uppercase/non-US/
  non-ASCII rejected); legacy cursor options accepted only as deprecated
  internal/test compatibility per resolved decision 2 (no user-facing row; JSON
  legacy shape still readable); rank/legacy shift predicate unified (event `shift` and
  `mods & HUNMIN_MOD_SHIFT` both); rank binding order/duplicate lowest-rank;
  absent rank/>shown_max dormant; hidden-exact/shown mapping; legacy cursor still
  returns -2 and works in TSF (`-2` -> rank 0) and shared frontend (view cursor);
  legacy cursor non-match for named F1 event with TSF-like nonzero base; named
  F-key matching is id-only; character/legacy matching requires
  `ev->id == HUNMIN_KEY_TEXT`; closed/stale/empty/suspended/Hanja states return
  -1; default digits/Space keep layout/literal/ReqMode6 behaviour in both Hangul
  and Latin layers (including sin3-p2 digit run and incomplete jamo) and are not
  claimed; an explicitly bound digit/Space binding selects its displayed rank
  only while the list is current/open/displayed and otherwise passes normally;
  Hangul-layer selection under autoswitch OFF (FE24 Hangul list exists with OFF)
  and both layouts/layers under ON; selection commits and applies mode rule.
- **Translation parity/adapters:** cross-frontend printable/shifted binding
  translation vectors for TSF/fcitx5/IBus (uppercase, shifted punctuation, space,
  digits, non-US symbols); canonical `(base, shift)` equivalence and no text
  drift in composition; TSF `VK_F1`/`VK_F2` event has `id` named and `base=0`
  (MakeKeyEvent), unclaimed F keys pass as keys of passage; fcitx5/IBus F-key
  id mapping; Android hardware and touch layers all have rank bindings 0 and no
  hardware selection.
- **Unavailable states:** `CandidateEnabled=false`, secure field, TSF
  interim/non-replaceable delivered-prefix filtering, hidden exact rows/zero
  shown rows, closed/stale/Hanja, Android no surface — F1/F2 and any explicitly
  configured digit/Space binding are unclaimed and reach the normal host/typing
  path; tests in shared glue and each frontend.
- **Frontend config/persistence (decision 3 split):** #308 tests TSF dedicated
  loader precedence env > registry > default, empty/reset semantics, max-length
  103-char round-trip and >103 rejection/no truncation, save validation; fcitx5
  config apply/validation/default/reset; IBus GSettings default/persist/reset;
  legacy env test seam; #498/FE26 tests its shared inventory, full settings
  surfaces, WinUI/interim row parity, key capture/validated entry and
  dependency/disabled reasons using #308 config actions and the read-back seam
  (proposed ctx status query if accepted, else cached prepare state).
- **FE25/producers:** current five-key and legacy six-key shapes across
  `default_run_config`/`normalize_run_meta`/`check_report`/`check_meta`/evidence
  validation; legacy `candidate_digit_select` validation in every path;
  partial run-meta current/legacy/common-only shapes and mixed rejection,
  existing selfcheck `rm_omitted` compatibility plus added shape tests (decision
  4 A); canonical `candidate_select_keys` grammar/cap/validator including explicit
  digit/Space tokens (`U+0020`/`U+0030`..`U+0039`) and uppercase/non-US rejection;
  `linux-candidate-live` run_meta producer output current shape and legacy cursor
  case; existing v1/v2 fixtures/ring schema unchanged; old-reader fail-closed.


## 3. Key-sequence representation, replay and search

### 3.1 Canonical key sequence and canonicalization

One engine function canonicalizes every key press from the layout and the layer's
`(base, shift)` into a **canonical token byte**: low 7 bits = US key-id byte
(`docs/SPEC-SCHEMA.md` "Key ids": `a-z`, `0-9`, 21 punctuation ids), bit 7 (0x80) set
when the shifted row was used. The same function and spelling are used by the layer's
word key log, `keys-<layout>.bin`, `error-*.json`, goldens, builder and doctor:

- base is a schema base key id in the layout's `keys`: token = base, shifted =
  shift!=0;
- base is `A-Z`: token = lowercase(base) with shift=1 (the engine's already-resolved
  key path, SPEC-P2 "IC input entry points"; shift is idempotent);
- base is an already-resolved shifted punctuation/symbol: resolve through the
  loader's US-QWERTY shift map to its base key id + shift=1; if it has no base mapping
  or the layout has no such key, the token is invalid and the word's key log is marked
  unreliable so `refresh` abstains (fail-closed);
- P2 state-dependent keys (`case` expressions) are still physical tokens; the layout
  automaton resolves the output during replay/probe, not the token.

Textual spelling in JSON/data/goldens is the base id or `base + ".shift"` (e.g.
`"q.shift"` for dubeolsik ㅃ/Shift+q; the Round-5 uppercase tokens `Q`,`W`,`E`,`R`,`O`
map to `q.shift` etc. through the same function); binary files store the byte. Tests
cover every frontend key shape: uppercase letter, lowercase+shift, shifted
punctuation, digits, and P2 state-dependent keys, asserting one token byte.

The layer keeps its existing raw `(base, shift)` log for the modes readings and
derives the candidate canonical token sequence from it with the same function; any
invalid token marks the word's candidate key log unreliable. `space`, `enter` and
`backspace` are not word keys. The lexicon key index for a layout is built offline
from the layout's own data and the engine, never a hand-written jamo map:

- `dubeolsik` derives each syllable's sequence from `layouts/dubeolsik.json` and
  verifies it by engine replay.
- `sin3-p2-basic` has no static jamo→key table (state-dependent P2, `docs/SPEC-P2.md`);
  the slot probe (`tools/jamo-keytable.py` style) or automaton search
  (`tools/sin3p2-ksgen.py`) produces the sequence. Rounds 4–5 verified every lexicon
  word and held-out form replays through the engine to its NFD text with 0 mismatches.
- The builder picks one deterministic canonical sequence per word (prefer fewer
  shifted keys, then fewer keys, then lexicographic token bytes, as the probe does),
  rejects a word with no verifiable sequence and records the rejected count in
  `meta.json`. A key sequence that replays to a different word than its entry is
  rejected at build/doctor time.

### 3.2 Runtime search instead of per-keystroke replay

Round 5 showed key-string search and full replay of edited sequences produce almost
the same candidate sets (fanout and top-1 within about 0.7 pp), while C replay ≤1 has
a p90 tail up to 1.98 ms. At runtime the engine searches the sorted key index; replay
through the layout automaton is the offline build verifier and test oracle only. The
syllable-mode/TSF client-prefix filter compares stored lexicon word text (converted to
Hangul syllable tokens) with the layer's `client_prefix`, never per-candidate replay,
so no hidden replay cost is on the key path.

### 3.3 Candidate pool and edit operators

For typed key sequence `T` (length `L`; maximum word key length
`candidate_max_word_keys=64`, beyond which refresh returns 0), the pool is the
deduplicated union of four sources — the first three are **never dropped by bounds**
(§3.4):

1. **Exact entry:** the lexicon word whose canonical key sequence equals `T` (if any),
   always included before ranking and guard.
2. **M1 context candidates:** top `context_top_k` words (default 32) predicted by the
   M1 word trigram/bigram model for the previous two context words, filtered to words
   matching `T` or reachable by edits; selected at every non-empty prefix. (Live
   empty-prefix suggests are not made: `refresh` returns 0 with no composing key; the
   offline evaluation tool may still report the measured empty-prefix M1 figure. #308
   may later ask for word-start prediction.)
3. **Recent/personal candidates:** every word in the optional provider's recent window
   that matches `T` or is reachable by edits (bounded by #428's ring size; checked
   unconditionally, not only via static top lists).
4. **Bounded search results:** prefix-range completions from the precomputed short
   list or bounded heap (§3.4) plus correction candidates reachable by the edit
   operators below with weighted cost at or below the error-model threshold
   (provisional 1.0; equal-cost ties by frequency then key bytes).

| live operator | one-edit definition | cost / prior source and default |
|---|---|---|
| adjacency substitution | replace one layout key token by an error-model-adjacent key; shift kept as the model says | physical: QWERTY key-centre distance / 1.25 (measured best, Round 2/4); on-screen: keycap-grid adjacency from the error model (horizontal neighbours, vertical overlap ≥25 %, including number row and space) |
| transposition | swap two adjacent typed keys | one edit at cost 1.0 (provisional; excluded from baseline-reproduction claims until a fresh held-out measurement); must not split into two substitutions |
| omission / insertion | delete one typed key (typed extra key → `"insertion"` cause), or insert one layout key into `T` (omitted intended key → `"omission"` cause) | each one edit at cost 1.0 (measured weighted distance) |
| doubling | insert/delete one key where the adjacent key is the same key | one edit, cause `"doubling"`, provisional cost 1.0 until measured |
| rare-key recall | substitute one typed key with a rare key of the layout (lowest ceil(25 % of the layout alphabet) by training-split key frequency, from the error model), weighted by key-frequency distribution | cost 1.0 independent of physical distance; personal key-recency multiplier from the provider may scale it |

The shift bit is part of the key token; the error model decides whether a shift
variant is a zero-cost same-keycap substitution or a different key. **Evaluation-only
shapes:** the on-screen `1`↔`q`/ㅂ and `space`↔`b`/ㅠ edges and the
`boundary_literal` class remain in the error-model data and offline evaluation tool
(where the Round-5 replay included typed digits/space), but the live API does not
record boundary keys in the word key log, has no `boundary_literal` cause, and does
not test live recovery. Designing a live path would change the declined-key boundary
rule (FE2/FE4/FE5/FE18) and is a maintainer/requirement decision (§8).

### 3.4 Bounds that keep a key inside the per-keystroke budget

Bounds are data in the per-`(surface, layout, kind)` `ranking.json` profiles with the
defaults below; they never remove the exact entry, eligible context candidates or
recent candidates from §3.3. Data-default names (not layer options):
`candidate_max_word_keys=64`, `candidate_max_variants=4096`, `short_prefix_keys=2`,
`prefix_top_m=64`, `prefix_heap_extra=8`, `prefix_scan_cap=4096`, `context_top_k=32`,
`correction_pool_cap=1024`, `extra_key_cost=1.0`.

- **Prefix range:** the index is sorted by token bytes and binary-searched. Short
  prefixes (zero, one, two keys) use precomputed top-`prefix_top_m` static lists
  (`prefix_top_m=64`, by frequency then key bytes) and the artifact stores them for
  key lengths 0..`short_prefix_keys=2`. Longer prefixes traverse the range with a
  bounded top-`N` heap (`N = candidate_max + prefix_heap_extra`, `prefix_heap_extra=8`)
  and `prefix_scan_cap=4096` entries; if exceeded, the bounded search falls back to
  the precomputed shorter-prefix list for that path (sources 1–3 still unioned).
  `context_top_k=32`; correction candidate matches are capped at
  `correction_pool_cap=1024` by cost/frequency only after exact/context/recent are
  kept. The offline baseline profile may set caps to full-range (`prefix_scan_cap=0`
  meaning unbounded) to reproduce published tables (§7.3).
- **Edit enumeration and worst-case bound:** 1-edit variants are generated from `T`
  only (no word scan) and looked up in the index's exact map. Per position at most
  `layout neighbours + rare keys` substitutions, one deletion, one transposition, one
  doubling; insertions over the layout alphabet `|A|` (`T` length+1); with
  `L≤64`, `|A|≤30`, neighbour+rare ≤18, the worst case is on the order of
  `64*(18) + 64 + 2*64 + 65*30 ≈ 3.3k` exact-map lookups per refresh; a
  `candidate_max_variants=4096` guard aborts only the correction search if exceeded
  (prefix/context/exact unaffected). The measured PC kernels measured single-edit
  retrieval ≤0.04 ms p90 and completion kernels <0.25 ms, but the combined refresh
  (context lookup + full scoring + guards + artifact load) has not been measured yet:
  the p50/p95 targets in §7.1 are hypotheses until the real implementation is timed.
- **Caching and async:** one refresh per key/generation; list cached and reused by
  accessors; no runtime replay, no full-lexicon scan, no radius-2 work. There is no
  asynchronous/idle search API in this implementation (radius 2 disabled).
- **2026-12-26 later #339 revision (mixed pass off the key path, owner/worker
  split):** the mixed Latin stem + particle split pass is not part of the
  synchronous per-key refresh budget. The key path only performs an O(1) gate
  and records a bounded pending snapshot when `N >= mixed.min_typed_keys`
  (initial 3). Owner-thread state/list/context remain owner-thread-only: an
  append-only request snapshot + refcounted prepared-data view is created on
  the owner thread, a pure read-only `request_compute` runs on a host worker
  with a resumable cursor (`next_suffix_len`/`evaluated_total`), and an
  owner-thread `mixed_prepare_publish` stages after a generation match, FE25
  precommits (or fails closed aborting publish), `mixed_commit_publish`
  advances the layer/list generation (display epoch), and the owner thread
  rebuilds the view atomically.
  Frontends register explicit worker/owner-post/UI-refresh hooks
  (`hunmin_candidate_mixed_hooks` in `docs/DESIGN-MIXED-STEM-PARTICLE.md`
  §Input-latency protection); no compute runs on the owner event loop, and a
  frontend without a worker hook skips the feature. Selection uses versioned
  `candidate_choose_at` so pre-publish indices fail stale; FE25 uses the
  single-round atomic replacement path. Moving the same synchronous cost to a
  later key is not allowed; key handling latency is the constraint.

## 4. Lexicon and data

### 4.1 Source, licence, provenance and implementation gate

The training lexicon aggregates Hangul word counts from the public training documents
of the round-6 document split (seed 451, proportion 0.2; Round 1 §2 and
`docs/INTENT-RANKING.md` §3.1): 214,493 entries measured, held-out documents excluded
and verified by the split rule, no personal text, mail or log read. Public sources and
stated terms are in `docs/INTENT-RANKING.md` §3.1 (Korean Wikipedia CC BY-SA 4.0/GFDL;
AI Hub under the maintainer ruling below; National Institute of Korean Language 2003
frequency survey KOGL Type 1; tldr CC-BY 4.0; man pages mixed licences; permissive
code/doc corpora). Only aggregate word and word-context counts are derived; raw
sentences, bulk corpora and per-source token lists stay outside the repository
(AGENTS.md "Bulk corpora live outside this repository"). The rejected-word count in
`meta.json` records words with no verified canonical sequence (the in-lexicon ceiling
and OOV figures remain those measured in `docs/CANDIDATE-MODEL.md`). The committed
artifact uses the training token count table
(`ranker-base-split-2026-12-20/train/tokens.tsv`, class `hangul`, 214,493 unique
forms, duplicate source rows summed) as its authoritative frequency input and
`sentences-train.jsonl` for M1 context counts; both inputs and hashes are recorded
in `meta.json` `source.inputs`, and counts/sizes are in
`docs/IMPLEMENTATION-456.md`.

**AI Hub licence/provenance ruling (maintainer, 2026-12-21).** The maintainer
ruled, exact words:

> "내가 누누히 말하지만, https://aihub.or.kr/intrcn/guid/usagepolicy.do?currMenu=151&topMenu=105 에 따르면, 출처를 밝히면 AI Hub 데이터로 비영리적 연구, 개발에 쓸 수 있고, 이렇게 만들어진 2차 저작물은 배포할 수 있어. 원본을 그대로 배포하면 안될 뿐이야."

Implication recorded for this design: with source attribution, AI Hub data may be
used for non-profit research and development, and derivative works made from it —
here the aggregate word/frequency/context counts and the candidate data artifact
built from them — may be distributed. Only raw original AI Hub data/corpora must
not be redistributed, committed or packaged. **This resolves the AI Hub part of the
B11 licence/AI-Hub provenance gate that previously blocked committing, installing or
packaging `libhunmin/data/candidate/`.** The derived artifact is committed under
`libhunmin/data/candidate/` (2026-12-21); its source input/hash, source split,
source attribution/terms, layout hashes, counts, sizes and served layouts
(`physical:sin3-p2`, `physical:sin3-p2-basic`, `onscreen:dubeolsik`) are recorded
in `docs/IMPLEMENTATION-456.md`. Other conditions remain:

- the artifact is isolated in `libhunmin/data/candidate/` with its own `LICENSE.md`
  and `meta.json` (FE14), separate from LGPL data, recording attribution and terms
  for every source (including CC-BY-SA/KOGL/CC-BY attribution and ShareAlike
  isolation where applicable);
- no raw corpora, sentences, per-source token lists or personal text in the
  repository or packages, and no restricted/personal data; the builder always takes
  source paths as arguments and never hardcodes a personal/external path;
- public evaluation equality rules are unchanged (no committed profile becomes
  equality-eligible without a documented external run carrying source table, query
  totals/denominators and provenance hash; see §7.3);
- engine code and tests may still run against a small synthetic fixture and an
  out-of-tree data directory passed to `hunmin_ctx_new` / `hm_data_dirs` (the
  existing context-directory mechanism), with `refresh` returning 0 when absent;
  absence remains a normal fail-closed state.

### 4.2 Artifact shape

One shared word/frequency/context store plus one key index per layout, so words and
context counts are not duplicated between layouts:

| file (under `libhunmin/data/candidate/`, terms/provenance per §4.1) | content | size driver (measured in `docs/IMPLEMENTATION-456.md`) |
|---|---|---|
| `lexicon.bin` | header (magic/version/counts); UTF-8 NFC Hangul word forms (engine converts to conjoining-jamo output); uint32 frequency per word; compact sparse M1 word bigram/trigram counts keyed by word id | word text, frequencies and sparse context packed |
| `keys-<layout>.bin` | per served layout (`sin3-p2`, `sin3-p2-basic`, `dubeolsik`): sorted canonical token bytes, offsets, word ids; precomputed short-prefix top lists | key bytes plus offsets/ids and top lists |
| `error-<surface>-<layout>.json` | error model of §5 for `physical-sin3-p2`, `physical-sin3-p2-basic` and `onscreen-dubeolsik` | kilobytes |
| `ranking.json` | profiles keyed by `(surface, layout, kind)`: weights, guards, candidate bounds, margin and context params (§6 as data); each served layout has both kinds in its profile; non-direct correction seeds carry builder-written `seed_provenance` | kilobytes |
| `meta.json`, `LICENSE.md` | provenance, generator, input hashes/URLs, method, counts (incl. rejected words and artifact sizes), exclusions, split identity, what the artifact does not represent; licence/attribution | required by `tools/doctor.py` |

Binary packing is chosen for load time and device memory; a JSON/JSONL lexicon would
be larger and slower at every context creation. The committed artifact has 214,493
lexical entries (0 rejected; exact file sizes/hashes in
`docs/IMPLEMENTATION-456.md`). File names and magic/version are the
schema; a generator (`tools/build-candidate-lexicon.py`) writes deterministically,
verifies every key sequence through the engine, and writes `meta.json` itself (an
artefact without retrievable provenance is not evidence). Measured file sizes and
entry counts are recorded once in `docs/IMPLEMENTATION-456.md`; Android asset
inclusion and any pruned subset follow the attribution and terms requirements of
§4.1.

### 4.3 Stored organisation and checks

- Keys are sorted in unsigned token-byte order and unique per layout; duplicate key
  sequence for different words is a build/doctor error (a key sequence replays to one
  rendered word under a layout). One canonical sequence per word is chosen by §3.1's
  deterministic preference. Word ids index the shared word table; context entries
  reference those ids; adding a layout needs only a key index, error model and its
  `ranking.json` profiles.
- Doctor/schema gate: add `candidate` to `DATA_DIRS` and `check_terms` in
  `tools/doctor.py` (meta/licence provenance like other dirs) and validate
  mechanically without scoring: magic/version, sorted/unique key bytes, every token
  accepted by the canonicalizer and present in the layout's key map, NFC Hangul words,
  positive frequencies/counts, context word ids in range, error-model layout id
  exists and surface is `physical`/`onscreen`, schema fields/required lists present,
  non-negative costs/priors, symmetric adjacency costs, rare-key entries valid,
  ranking profiles keyed by `(surface, layout, kind)` reference an existing layout and
  every served `(surface, layout)` has both `completion` and `correction` profiles
  with finite weights and bounds in range. `docs/SPEC-SCHEMA.md` is updated by the
  implementation task, not this design. CI/doctor cost is bounded by format/header
  checks and a fixture, not full-inference or full replay of 214k entries.
- Packaging: once an artifact exists under `libhunmin/data/candidate/`, CMake
  install and `debian/copyright` carry the data and a stanza/attribution, and the
  Android installer's data list and asset sync include the data for on-screen use
  when present (today `krdict` is excluded). The artifact carries the shared lexicon
  and both layout indexes; no personal data or per-person cache. The AI Hub
  licence/provenance question is resolved by the 2026-12-21 ruling in §4.1; before
  any artifact is added or packaged, confirm the `tools/doctor.py` `DATA_DIRS` gate
  and CI cost with a small fixture, and record every source's attribution/terms in
  `LICENSE.md`/`meta.json`.

## 5. Error-model data per surface and layout

Each `error-<surface>-<layout>.json` is loaded generically for the active layout and
surface; no layout id appears in code. Schema fields (pinned by the implementation's
doctor/schema doc and fixture):

- **identity:** `schema` (versioned), `surface` (`physical` or `onscreen`), `layout`
  (string id existing in `data/layouts/`), `model_version`.
- **geometry/adjacency:** for `physical`, the US key-id coordinate rows/stagger used
  to derive substitution costs (Round-2 key-centre model extended to the punctuation
  keys `sin3-p2-basic` uses; `"threshold":1.0`, `"normaliser":1.25`) and for
  `onscreen`, the KP13 keypad picture's rows/weights/spacing (`KeypadModel.textRows` /
  key weights: number row, letter rows, bottom row with space) and derived adjacency
  rows (horizontal neighbours; vertical overlap ≥25 % of narrower key). The JSON
  stores explicit symmetric key-pair cost rows keyed by canonical token spelling
  (`"a"`, `"q.shift"`, `"'"`, etc.), so the engine reads a table, not geometry code;
  the grid includes the number row and space keycap, giving the measured edges
  `"1"`↔`"q"` (ㅂ) and `"space"`↔`"b"` (ㅠ) as evaluation-only boundary rows (§3.3).
- **error classes:** one record per class (`substitution`, `transposition`,
  `omission`, `doubling`, `rare_key_recall`, plus evaluation-only
  `boundary_literal`) with `enabled`, `cost`, `prior`, and any per-surface rules
  (shift-keeping, grid vs physical selection). Initial values: physical substitution
  = key-centre distance / 1.25; insertion/deletion = 1.0; transposition and doubling =
  1.0 (provisional, excluded from baseline-reproduction equality until freshly
  measured); rare-key recall = 1.0 independent of physical distance; boundary literal
  = 1.0 (evaluation only). `prior` defaults to 1.0 for every class (neutral penalty
  0); values are data tuned by #464, never hardcoded.
- **rare-key recall:** the training-split key-frequency counts over layout key tokens,
  the derived rare-key list (lowest ceil(25 % of the layout's used word-key alphabet)
  by frequency, as Round 5 defined), replacement weights (frequency-weighted over
  other layout keys by default; uniform sensitivity selectable), and the canonical
  token spelling. Personal key-recency is an optional provider overlay
  (`key_recency(layout, token) -> multiplier`, default 1.0) multiplying the rare-key
  cost; no personal data is required for the base model.
- **definition record:** counts/exclusions for the frequency table and priors, source
  split, and doctor checks (all keys parse via the canonicalizer and exist in the
  layout, costs finite/non-negative, prior >0, adjacency symmetric and complete for
  enabled classes, rare quantile consistent with the stored list).
- **evaluation-only shapes:** `boundary_literal` rows and the digit/space edges are
  marked `live:false`; the runtime loader never emits them, and only the offline
  held-out evaluation tool uses them.
- **personal provider overlays:** every tunable value is a named number in this file
  or `ranking.json`. The optional provider is an append-only callback table (its
  storage/schema belongs to #428; the callback ABI may be finalized with #428, but the
  seam names are fixed here):

```c
typedef struct hunmin_candidate_personal_state {
    void *user;
    const char *schema_version;      /* e.g. "fe25-personal/1" */
    /* recent flag (0/1) and personal word count for a public lexicon word id */
    int (*word_metrics)(void *user, uint32_t word_id,
                        double *recent, double *personal_count);
    /* emit public lexicon word ids in the bounded recent window for §3.3(3) */
    int (*recent_word_ids)(void *user,
                           void (*emit)(void *ctx, uint32_t word_id), void *ctx);
    /* multiplier for rare-key recall cost (default 1.0) */
    int (*key_recency)(void *user, const char *layout,
                       uint8_t key_token, double *multiplier);
    /* per-surface score scale and margin offset (default 1.0 / 0.0) */
    int (*calibration)(void *user, const char *surface,
                       double *score_scale, double *margin_offset);
} hunmin_candidate_personal_state;
```

  Callbacks return 0 on success and nonzero when unavailable. `schema_version`
  mismatch or any callback failure makes that refresh proceed with zero overlays
  (public baseline); the engine keeps no personal state to reset or roll back —
  #428's provider owns persistence/reset/rollback and swapping the provider/version
  takes effect on the next refresh. `candidate_set_personal_state` copies the struct
  by value (including the opaque `user` pointer); the caller owns `user` and must
  keep it alive until it detaches/replaces the provider, and the engine never frees or
  dereferences it after replacement. The engine never reads or persists personal text.

## 6. Ranking, guards and record features

### 6.1 Score, feature transforms, defaults and guards

One score form serves both kinds; `ranking.json` holds ranking profiles keyed by
`(surface, layout, kind)` — distinct weights for `sin3-p2-basic` and `dubeolsik`, and
for another layout added later as data only (the doctor validates that every key
index/error-model `(surface, layout)` has both kind profiles and that referenced
layout ids exist).

`score(c) = a * context(c) + b * frequency(c) + d * recent(c) - g * edit_cost(c)`

Exact feature transforms: `context(c)` = natural log P_M1(c | previous two context
words) from the word trigram (absolute discounting D=0.75, backed off to bigram then
unigram = frequency/total; with no prior words it equals the unigram log probability).
`frequency(c)` = ln(1 + public_count(c) + personal_count(c)), personal_count 0 without
a provider. `recent(c)` = 1.0 when the candidate is in the provider's recent window,
else 0.0. `edit_cost(c)`: for a correction, the sum over edits of the error-model cost
(`Σ_e cost_model(e) - ln(prior_class(e))`, priors 1.0 by default) including the
rare-key recency multiplier; for a completion whose key sequence starts with `T`,
`extra_key_cost * (|K(c)| - |T|)` with `extra_key_cost=1.0` by default; 0 for the exact
word. `distance0(c)` = 1.0 when `K(c)==T`, used by the guard and record, not the score
(there is no `h` term). Provider calibration scales the final score (`score_scale`,
default 1.0) and adds a margin offset (`margin_offset`, default 0.0) to
`candidate_margin` only; the per-feature values stay unscaled and are recorded raw.

Provisional defaults (data, not a ruling):

- **completion:** per layout profile initial values `a=1.0`, `b=0.0`, `g=0.0`,
  `d=0.0` without a provider — this is the measured M1 ranking (whose backoff already
  uses frequency), with the guard; with a provider `d=1.0` (binary recent flag; the
  Round-3 MRU probe used last-seen order and remains a reference, not an exact
  equality claim).
- **correction:** seeded from the measured Round-4 D_combined raw coefficients per
  layout: `sin3-p2-basic`: `a=0.5292`, `b=-0.3983`, `d=-5.4090`, `g=3.0807`;
  `dubeolsik`: `a=0.5295`, `b=-0.3954`, `d=-5.2474`, `g=2.6818`. The fitted
  `distance0` term (about −5.77/−5.21) is replaced by the distance-0-first guard.
  The negative `b`/`d` values are the measured typo-fit signs (collinearity between
  frequency/context/recent in typo-only training); they are provisional seeds for
  public/provider-absent baseline reproduction, to be calibrated (sign-constrained)
  on the public training split by #464. With a personal provider present, live
  correction weights use sign-constrained calibrated values, or provisional `b=0`,
  `d=0` until #464 calibration, so personal frequency/recent never lower a correction
  score (completion's provisional `b=0` already ignores personal frequency). On-screen
  dubeolsik uses grid costs that differ from the Round-4 physical-weight table, so
  that correction set is a new measurement, not a reproduction. The rare-key class
  measured best under M1_guard (frequency/context) in Round 5; with the flat cost
  term the provisional weights are not claimed to equal that table until freshly
  measured (the prior-neutral defaults let context/frequency decide as M1 does).

Guards: **distance-0-first** (default on) always ranks a valid exact typed word first
and sets the DIST0_FIRST guard bit; **suppress-valid-word** (default off, exposed)
yields an empty correction list when `T` is a valid lexicon word and sets the
SUPPRESS_VALID_ACTIVE list bit. The measured false-suggestion figures (Rounds 1–5) are the
share of suggestions whose top-1 entry is wrong; lower-ranked list entries can still be
wrong when suppress-valid is off. **Margin:** `candidate_min_margin_milli` suppresses
the list when the pre-truncation top1−runner-up margin (over the full live list of
two or more candidates, before `candidate_max` truncation) is below the threshold;
default 0 (no policy suppression). The engine exposes score/margin; how many are
shown and which key/tap selects remains #308, with the shared display options in
§11.2. Frontend provisional default (the #308 trial, not a ruling): show at most
`candidate_shown_max=2` entries from the returned list and hide the guarded exact typed
entry (`candidate_show_exact=0`), never auto-apply, and never compute ranking or guards
(FE2, ReqMode3). When two or more entries are shown, each frontend also shows the
provisional relative-confidence percentage defined in §11.2; fewer than two shown shows
no percentage.

**2026-12-26 later #339 revision (ranked competition, mixed display floor):**
for new data (`candidate/3`) the blanket whole-reading suppression is replaced
by ranked competition: valid mixed and whole-reading/other interpretations stay
in the same ranked list, ordered most likely first by the shared score,
source weights, `mixed_weight`/`mixed_bias` and available features/context,
with no auto-apply. The exact typed-word guard still hides the exact typed entry
when `candidate_show_exact=0` (it does not suppress mixed or other
interpretations); with `candidate_show_exact=1` the exact typed entry keeps its
existing exact-first order and mixed remains in the shown list. Each profile
may carry optional finite `mixed_display_min_score`: a mixed candidate below
that score floor is omitted from the shown list and produces no FE25 suggestion
row, while other candidates are unaffected. The relative confidence formula
(`relative-shown-softmax-v2`) is display-only and is not a threshold; threshold
calibration and below-threshold behavior are defined in
`docs/DESIGN-MIXED-STEM-PARTICLE.md` §Ranking competition, collision evidence
and display threshold. Legacy `candidate/2` `suppress_when_whole_recognized`
remains honored by the updated engine. Numeric acceptance/precision/false-offer
targets, minimum denominators, splits and who decides a measured candidate
passes are specified there (provisional proposal pending maintainer ruling;
`mixed_display_min_score` stays absent until approved/measured). Mixed and
Latin candidates use neutral context/recent (no Korean word id), so competition
currently relies on shared source weights/frequency/exactness and the other
candidates' context/personal signals; generic opt-in Latin/mixed history is
future work.

### 6.2 Record features FE25 needs

The engine supplies suggestion facts; the frontend supplies session identity, monotonic
time, surface/layout/mode, outcome and latency; #428's writer owns hashing, storage,
the bounded ring and the reader. Canonical names are frozen once for API and fixture:

| FE25 field | engine source |
|---|---|
| suggestion kind, cause class, first-error position | `candidate_kind` (`completion`/`correction`), `candidate_cause` (live enum in §2.2), `candidate_first_error` |
| guard applied | mapped FE25 `gm` bits 0x0001/0x0002 from the engine guard/list bits (mapping summarized here and defined in `docs/DESIGN-SUGGESTION-RECORD.md` §467.1); the engine bits 1/2/4 are not copied raw and bit 4 is rejected by the record |
| score features | `candidate_feature`: canonical score/record names exactly `frequency`, `recent`, `context`, `edit_cost`, `distance0` (no alternate spellings); the #339 diagnostic names `mixed_row_allow`/`mixed_row_cond` are recognized for mixed-row inspection only (not FE25 score features; §2.2); unknown names return `NAN`; plus `candidate_score` and `candidate_margin` available for tuning |
| model/rule version | `candidate_model_version` (empty `""` when no model loaded) |
| suggested reading | `candidate_text` (FE25 writer hashes it with the per-installation key; raw text is not stored) |
| outcome and latency | frontend boundary state (choosing calls `candidate_choose`; dismissing/typing on leaves the list unused), timing around `refresh`/`choose`; engine embeds no clock |

**Suppressed-valid empty list in FE25 (reconciled in §467.1 of the suggestion design):**
an empty list has no per-candidate suggestion row. When `refresh` returns 0 with
`SUPPRESS_VALID_ACTIVE` set in `candidate_list_guard`, schema-1 records no row and
the frontend writes nothing (no suggested candidate, no `sh`/`ok`/`rk`/`on` to fill);
the state is observable only in memory as a diagnostic count. The earlier promise of
a list-level suppressed event with guard bit 4 is withdrawn: `gm` accepts only
0x0003, where suppress-when-valid is bit 0x0002 on an suggested row, and no such row
is produced by the current engine's empty suppress-valid list. Other empty results
(no composing key, no data, stale/suspended) write no suggestion record either. A future
list-level event would be a schema revision, not silent frontend invention.

## 7. Cost, failure modes, testing and dependencies

### 7.1 Performance, memory and device acceptance

Standing reference: about 1–2 ms per decision (within-word inter-key gap measured at
median 109 ms / p90 203 ms on this PC); the named-emulator device measurement is
recorded in `docs/IMPLEMENTATION-456.md` § Device measurement, together with
the physical-phone measurement on Samsung SM-S938N (SM-F971N was not attached).
The key path is binary-search prefix lookup, bounded top-`N` heap,
context table lookup and 1-edit exact-map lookup; measured PC baselines are in
`docs/CANDIDATE-MODEL.md` (single-edit retrieval ≤0.04 ms p90; C completion kernels
<0.25 ms at every prefix; context-table C kernel and combined refresh not built in
the measurement rounds). Implementation targets to verify: PC p50 ≤0.5 ms, p95 ≤2 ms
per key refresh, worst-case bound per §3.4. **Device acceptance (to be measured on a
named emulator/device by #463/#464): p95 ≤2 ms per key refresh, no single key >5 ms
in the warm steady state, cold first-key ≤10 ms with `candidate_prepare` called off
the key path (or data loaded at context creation/background); measure warm and cold
load separately, and report RSS delta of the loaded artifact and peak during load.**
The emulator and SM-S938N phone numbers exist in `docs/IMPLEMENTATION-456.md`;
the design-named SM-F971N remains unmeasured.

**2026-12-26 later #339 revision (mixed input-latency target):** the key-path
targets above apply to `process_key` + synchronous `candidate_refresh` with
the mixed feature enabled under worst-case staged data, and the mixed split
pass contributes zero work there. The earlier synchronous hard-user mixed run
measured p50 0.6207–0.6837 ms (>0.5 ms p50 target), p95 0.6502 ms, max 2.0264 ms
(`docs/IMPLEMENTATION-456.md`), which is why the mixed pass is deferred off the
key path (`docs/DESIGN-MIXED-STEM-PARTICLE.md` §Input-latency protection). The
worker compute call, worker→owner post, owner-thread prepare + FE25 precommit
+ commit + atomic view rebuild and total publish delay are measured
separately on PC and `[device]`; they are not key-refresh latency, and the
feature may be skipped when its bounded deferred budget cannot run safely.

Memory: shared lexicon state is 3.7–3.9 MB per layout for keys+frequencies, context a
few MB packed (actual size to measure), error/ranking files small, no ≤2 deletion
index (425–429 MB measured at startup); the artifact loads lazily once per context and
is shared by layers (the Python peak ~101 MiB is not the target runtime). `meta.json`
records the shipped artifact's measured sizes.

### 7.2 Failure modes (all fail closed, typing unaffected)

> **Partially superseded 2026-12-26 (issue #509):** the `keys_unreliable`/
> deleted-key Backspace abstention entry below is the pre-#509 rule; see
> `docs/DESIGN-BACKSPACE-SNAPSHOT.md`. Other fail-closed entries remain.

- data missing/unreadable/malformed or newer version: refresh returns 0 (diagnostic
  through the context/data gate), never a crash or composition change; a layout with
  no key index/error model for the surface, no composing key, non-Hangul text, word cap
  reached, invalid key token log, or `keys_unreliable` after FE18 Backspace: empty list;
- active Hanja suggestion/conversion session: refresh 0; syllable/TSF client-prefix
  mismatch or mid-syllable delivered prefix: empty list, never a wrong-span
  replacement; unverified candidate text rejected at build/doctor gate;
- allocation failure/OOM on optional cache: drop the list, keep typed text;
- personal provider absent/corrupt/failing/version-mismatched: zero overlays/public
  base, never an error to typing; stale list selected after word change: `choose`
  returns 0, commits nothing and clears the delivered string (#515); option
  change invalidates the list.

### 7.3 Testing plan

> **Superseded 2026-12-26 (issue #509):** the `pending_restore`/
> `keys_unreliable` selection-test clause in this section is the pre-#509 rule,
> retained as measurement history. Current mechanism/tests are in
> `docs/DESIGN-BACKSPACE-SNAPSHOT.md` §6.2; requirement is
> `docs/SPEC-FRONTEND.md#§FE18` (2026-12-26 amendment).

- **Engine fixture tests (ctest, fast inner loop):** small deterministic lexicon and
  error files covering prefix search, exact lookup, every live edit operator
  (adjacency/grid, transposition as one edit, omission and insertion directions,
  doubling, rare-key recall), canonical token normalization across frontend key shapes
  (uppercase letter, lowercase+shift, shifted punctuation, digit, P2 state key),
  score features/transforms and accessors, guard bits/list bits, candidate_max/dedupe
  /ordering, exact/context/recent never dropped by bounds (including a forced scan-cap
  fallback), stale generation and option invalidation, missing/malformed/newer data
  fail-closed, and no per-layout branches (synthetic layout id with its own files).
  Add layout-replay goldens for both target layouts through `hunmin-sim --batch`.
- **Selection tests:** word-mode replacement delivers once and clears state;
  syllable-mode and TSF-interim/word_cap client-prefix replacement at syllable
  boundaries (`가`/`각`, `가`/`가나`, candidate ending at delivered prefix with empty
  suffix, in-flight-empty, and the whole-word search case `가` delivered + `나` held
  found through the full `가나` key sequence and replaced only from the `나` span);
  `pending_restore`/`keys_unreliable` (pre-#509 rule; superseded 2026-12-26 by `docs/DESIGN-BACKSPACE-SNAPSHOT.md`); FE1 text equality after
  `hunmin_text_precompose`; JNI delivered-string read after `choose`; chosen word
  updates the context ring.
- **Key-rule/coexistence tests:** classifier precedence with FE24 list open/closed,
  default F1/F2 rank bindings and configured higher-rank bindings (§2.7), legacy
  `candidate_select_key` cursor compatibility, no default digit/Space selection and
  no theft (explicit digit/Space bindings allowed when configured per ruling B;
  `candidate_digit_select` rejected), closed/named function-key pass-through, tap
  path, stale choose; a stale non-empty FE24 list followed by `candidate_suspend(l,1)`
  must clear `candidate_count` to 0 and leave the Hanja navigation/enter keys routing
  to `HUNMIN_KEY_CANDIDATE` (no FE24 select capture); `suspend(l,0)` resumes refresh;
  no two lists open.
- **Context/FE23 tests:** context ring updates on same-document boundary commits only;
  cleared on `context_clear`, `reset`, fresh/different document/editor, layout/mode/language
  change and external text, while temporary focus loss preserves the same editor's ring;
  never crosses documents; empty-prefix refresh returns 0;
  provider absence/failure/corruption/rollback falls back to public base.
- **Public held-out reproduction:** the tool exposes the measured comparison set
  (`--ranker {lexfreq, charlm, hybrid, m1, m2, m3, d_combined}` and
  `--operators {r1_r4, live}`) and profiles. `baseline-r1-r4` disables all bounds
  (`prefix_scan_cap=0`, short-prefix truncation off, context/recent caps off), uses
  the measured operator set without the new transposition op and the physical weighted
  cost for rounds as measured, and reproduces published Round 1–4 tables for matching
  rankers/guards; `baseline-r5-key`/`baseline-r5-replay` reproduce Round-5
  key-string/replay candidate sets where the operator profile matches; `live` adds
  the design operators (explicit transposition as one edit, grid cost, rare-key,
  context, unified score) beside them. **New operator/shape rows (transposition,
  doubling, rare-key, on-screen grid/named shapes, on-screen correction, live score
  defaults) require a fresh held-out measurement and are not asserted equal to
  published tables.** Acceptance for matching baselines: candidate sets identical on
  the fixed query set and aggregate percentages within 0.05 percentage points absolute
  of the published value after identical denominator/rounding; the live profile has
  no pass/fail equality gate, only recorded numbers. Offline-profile-only rankers
  (`charlm`, `hybrid`, M2, M3) live strictly in the evaluation tool and add no
  alternative ranking branches to the core; the core implements only the §6 score
  form. The held-out word list/sentences are bulk public data outside the repo, so this is an on-demand/opt-in
  test with paths passed as arguments and a checksummed small fixture subset guarding
  the tool. Command shape:
  `python3 tools/candidate-eval.py --profile <name> --layout <id> --heldout <path> --out <json>`.
- **FE25 record, CI and device:** engine field names/guard bits/cause enum pinned by
  one shared fixture (C writer + Kotlin writer, #428), opt-out writes nothing;
  provider fallback and corrupt-state tests; run `tools/ci-time-budget.sh build`
  before adding any ctest registration; fixture tests stay in the cheap inner loop and
  full artifact loading is not in unrelated tests; #463 measures device latency,
  cold/warm load and memory (see §7.1).

### 7.4 Dependencies

| task | dependency on this design / this design on it |
|---|---|
| #428 / FE25 | optional personal-state provider (recent/personal frequency/recent word ids/key recency/calibration, bounded state, reset/rollback) and suggestion record writer/reader; engine provider handle/params/features are the two-way seam; FE24 works without it, public-only |
| #461 (TSF physical), #462 (fcitx5/IBus) | set `candidate_surface=physical`, present the list on their existing surfaces, call `candidate_choose`, write FE25 with the C writer, handle TSF interim `take_word`/fresh-document FE23 context clear, and call `candidate_suspend(1/0)` around the Hanja session; no ranking in adapters; Hanja `hunmin_suggest_*` unchanged |
| #463 (Android on-screen) | sets on-screen surface, uses the KP13 keycap-grid error-model data, presents the keypad candidate surface, writes FE25 with Kotlin writer, measures device latency/memory |
| #464 (live evaluation/tuning) | reads FE25 records, re-runs the public held-out reproduction, calibrates `ranking.json` weights (training split only) and error-file costs on both layouts, reports live profile results and validates before/after |

## 8. What remains open (maintainer or requirement decisions)

1. **#308 show/select policy:** when to show, how many, and absolute/margin
   thresholds remain the ruling of issue #308; this design exposes parameters and
   provisional display defaults only. The selection-key part was amended by the
   maintainer direction of 2026-12-25 and is designed in §2.7 (configurable keys,
   defaults F1/F2 for ranks 0/1, no default digit/Space stealing; maintainer
   ruling B resolved explicit digit/Space bindings as allowed when explicitly
   configured). Legacy cursor retention is resolved as recommendation A
   (deprecated internal/test compatibility only, no user-facing row; user
   mechanism is `candidate_select_keys`, default F1/F2). Decision 3 is resolved
   as role split A: #308 owns engine options/defaults/key classification/codec
   and candidate selection-key persistence/config actions; #498/FE26 owns the
   shared configuration framework (inventory, dependency evaluation/row
   availability, full settings surfaces), integrating #308's options without
   duplicate definitions, with shared frontend files/branches coordinated.
   Decision 4 is resolved as recommendation A: `normalize_run_meta` keeps
   accepting partial option objects and fills missing keys from defaults;
   legacy-only keys -> legacy, `candidate_select_keys` -> current, common-only
   -> current, mixed legacy/current -> reject; `rm_omitted` stays compatible and
   shape tests are added. All four §2.7 maintainer decisions are resolved. Final
   shown count/thresholds/margin also remain open.
2. **Source attribution/terms and artifact composition (§4.1):** the maintainer's
   2026-12-21 ruling resolves the AI Hub part of B11: with source attribution, AI Hub
   data may be used for non-profit research/development and derivative works (the
   aggregate counts and candidate data artifact) may be distributed; only raw
   originals must not. Committing, installing and packaging a derived
   `libhunmin/data/candidate/` artifact with attribution is therefore allowed.
   The derived artifact is committed under `libhunmin/data/candidate/` (2026-12-21);
   its provenance, attribution/terms, counts, sizes and verification are in
   `docs/IMPLEMENTATION-456.md`. Raw corpora/sentences/per-source token lists/
   personal text stay outside the repository and packages; deciding the full
   committed artifact versus any pruned/Android subset from measured sizes remains
   open, as do the recorded source caveats (`kfreq.zip` notice and the licence
   ruling on weights derived from CC-BY-SA sources, `unverifiable-here`). Public
   evaluation equality rules are unchanged.
3. **Boundary-inserted shapes (ㅠ→space, ㅂ→1):** live recovery is not designed or
   promised because the layer treats space/digit as a boundary; a live path needs a
   ruling on FE2/FE4/FE5/FE18 semantics (pre-boundary interception or an undo/
   surrounding-text path). Data and offline evaluation keep them; the decision belongs
   to #308/#461–#463 or the maintainer.
4. **Context table size/pruning, weights and measurements:** M1 counts are the largest
   variable data component; sparse layout/pruning, actual artifact sizes, training-split
   calibration of provisional weights, and fresh held-out measurements for
   transposition/doubling/rare-key/on-screen grid and live score defaults are needed
   (no public model reached the 90 % acceptance bar).
5. **Device latency/memory:** emulator and Samsung SM-S938N physical-phone
   measurements are recorded 2026-12-24 (`docs/IMPLEMENTATION-456.md`
   § Device measurement); the design-named SM-F971N was not attached, and
   natural-use FE25 outcomes remain `[person]`.
6. **Other layouts and English:** only `sin3-p2-basic` (physical) and `dubeolsik`
   (on-screen) are served first; physical dubeolsik (a shipped layout) and other
   Hangul layouts return no candidates until key-index, error-model and ranking-profile
   data is added as a data task (not code); English completion was not measured or included
   (`us-qwerty` has no composition).
7. **Personal-state ABI and hashing:** the provider handle/callback shape and keyed
   hash handling are proposed and must be finalized with #428's schema/security
   ruling; overlay slots remain optional and the public API stays functional without
   them.
8. **Radius-2 idle search:** disabled and out of this implementation; enabling it
   requires a new design with an explicit start/result/cancel API, bounds and fresh
   measurements.

## 9. Design review response (2026-12-20)

All 12 blocking items were accepted and resolved in this revision; no disagreement
remains.

| item | resolution in this revision |
|---|---|
| B1 syllable-boundary filter | §2.4 defines `client_prefix` + `held_from_key`, complete-syllable eligibility (candidate begins with exact delivered syllable sequence; `가`/`각` rejected, `가`/`가나` remainder replaces held span, empty remainder delivers one ASCII space and clears preedit), mid-syllable prefix rejected, and explicit tests. |
| B2 TSF interim | §2.4 tracks client-delivered text from `take_word()`, `word_cap` flush and syllable commits; search uses the whole-word `word_keys` sequence while `client_prefix` filters eligibility and `held_from_key` bounds the replacement span only; `choose` never rewrites document text; no-held-text returns empty list; tests added. |
| B3 boundary-literal shapes | §3.3, §5 and §2.2 remove `boundary_literal` from live API/cause/tests; the digit/space grid edges stay evaluation-only data marked `live:false`; live recovery requires a maintainer/requirement ruling listed in §8. |
| B4 M1 context, empty prefix, FE23 | §2.1 defines a bounded in-memory last-two-word ring updated on same-document boundary commits and cleared by reset, `candidate_context_clear`, layout/mode/language change, external text, explicit teardown and a fresh/different document/editor per FE23, while temporary focus loss preserves it; §2.2 adds `candidate_context_clear`; §3.3/§7.3 make live empty-prefix suggests return 0 and keep empty-prefix evaluation offline only; context tests added. |
| B5 API/record contradictions | §2.2/§6 freeze one feature vocabulary (`frequency`, `recent`, `context`, `edit_cost`, `distance0`), add `candidate_score`/`candidate_margin`, define one disjoint guard-bit set (`DIST0_FIRST_ACTIVE=1`, `DIST0_FIRST_ENTRY=2`, `SUPPRESS_VALID_ACTIVE=4`), define cause enum with `insertion`, define first-error positions, remove `h`, define model_version/out-of-range behaviour and the full invalidation list. |
| B6 canonical key bytes | §3.1 defines one canonicalizer for base ids, uppercase/already-resolved keys and shifted punctuation, one token byte (base + shift bit) and one JSON spelling (`base.shift`), used by layer log, artifact, error files, goldens and doctor; P2 state keys stay physical; frontend key-shape tests added. |
| B7 bounded-search drops | §3.3–§3.4 always union exact lookup, M1 context top-k, recent-provider candidates and bounded search before ranking/guards; defaults for M/N/scan cap/context k/correction cap are data; full-range evaluation profile and tests that exact/context/recent are never dropped. |
| B8 idle radius-2 API | §1/§2.3/§3.4/§8 remove radius-2 options, guard bit and promises; radius 2 is disabled/out of scope until a separate design defines start/result/cancel; justification recorded. |
| B9 #428 state seam | §2.2/§5 define the optional `hunmin_candidate_personal_state` provider handle with `set_personal_state`, schema version, recent/personal frequency/recent word ids/key-recency/calibration callbacks and explicit fallback/version/rollback contract; no engine-persisted personal state. |
| B10 score/reproduction | §6.1 gives exact transforms, error-cost formula, class priors, per-kind weights (M1 for completion, Round-4 D_combined raw seeds for correction including signed values), recent/rare-key handling; §7.3 defines evaluation profiles, separate new-measurement rows for transposition/doubling/rare-key/on-screen grid and live defaults, and the 0.05 pp / identical-set tolerance; fresh measurements required. |
| B11 licence/AI Hub gate | §4.1 originally made no-commit/no-install/no-packaging an explicit implementation gate until the maintainer licence and AI Hub provenance ruling; the 2026-12-21 maintainer ruling (§4.1) resolves the AI Hub part — derived candidate data may be committed/installed/packaged with source attribution, raw originals must not be redistributed. Out-of-tree/fixture routes remain for tests; other source attribution/ShareAlike terms and sizes/Android subset stay conditional. |
| B12 selection key/Hanja coexistence | §2.5 adds `HUNMIN_KEY_CANDIDATE_SELECT`, `candidate_select_key`/`_shift` options, full classifier precedence (default none = current boundary behaviour), tap/highlight contract, and single-session FE21 coexistence rules; tests added. |

Non-blocking items were incorporated where concrete: device acceptance criteria and
cold/warm load (N1, §7.1), worst-case refresh bound and real-refresh measurement
caveat (N2, §3.4), false-suggestion metric and margin/frontend wording (N3, §6.1),
JNI delivered string, accessor bounds, invalidation, canonical duplicates and
stored-text (no per-candidate replay) details (N4, §2.2/§2.4/§3.1/§3.2/§4.3), pinned
error schema/priors/canonical tokens and evaluation-only marking (N5, §5), two-pair
scope and physical-dubeolsik as a later data task (N6, §8), measured-size gate,
doctor/CI cost and rejected-word count (N7, §4.1–§4.3), and the expanded test list
(N8, §7.3).

## 10. Design review response (2026-12-20, revision 3)

Revalidated revision 3 resolves the three remaining blocking defects and the concrete
non-blocking notes; no disagreement remains.

| item | resolution in this revision |
|---|---|
| B1/B2 whole-word search vs replacement span | §2.4 now separates `word_keys` (full canonical token sequence from word start, including keys represented in `client_prefix`) from `client_prefix` (client-delivered text normalised to complete Hangul syllable tokens on both layer and lexicon sides) and `held_from_key` (used only to bound the replacement span). Search, kind classification and scoring always use `word_keys`; `client_prefix` only filters eligibility; TSF `take_word` no longer says "decodes only the layer-held remainder". The `가` delivered + `나` held case is in §2.4 and §7.3: search uses the full `가나` key sequence, filters at `가`, and replaces only from the `나` span. |
| B10 per-surface ranking schema | §4.2, §4.3, §6.1 and §7.3 key `ranking.json` profiles by `(surface, layout, kind)`; doctor validates layout/model references and that every served `(surface, layout)` has both kind profiles; completion defaults remain per layout profile and layout additions stay data-only. |
| B12 Hanja-session suspend/clear | §2.2 adds append-only `hunmin_buffered_preedit_candidate_suspend(l, suspended)`; §2.5 specifies `suspended != 0` immediately clears the cached FE24 list (count 0, generation advances), forces `refresh` to 0, is checked before the FE24 selection binding, and leaves FE21 keys to the Hanja list; frontends call it when Hanja/F9 opens and closes; §7.3 adds the stale-FE24-list + Hanja test. |

Non-blocking notes incorporated: (1) `candidate_choose` ending the word updates the
context ring with the chosen word (§2.1, test §7.3); (2) data-default names
`candidate_max_word_keys=64` and `candidate_max_variants=4096` are in the §3.4 named
defaults list with the other bounds; (3) the negative correction `b`/`d` seeds are for
provider-absent baseline reproduction only, and with a personal provider live
correction uses sign-constrained calibration or `b=0,d=0` so personal frequency/recent
cannot hurt the score (§6.1); (4) `charlm`/`hybrid`/M2/M3 rankers are strictly offline
evaluation-tool models with no core branches (§7.3); (5) a suppressed-valid empty list
was recorded as one list-level FE25 event with guard bit 4 and no suggested hash/outcome
(§6.2) — **withdrawn by §11/§467.1: schema 1 writes no row for an empty suppressed
list, and FE25 `gm` accepts only mapped bits 0x0001/0x0002**; (6) `candidate_text` comes
from stored lexicon text converted to output normal form, not replay (§2.2, §3.2);
(7) the AI Hub part of the licence/provenance decision was resolved by the
maintainer ruling of 2026-12-21 (§4.1): derived candidate data may be
committed/installed/packaged with source attribution, raw originals stay out; the
`DATA_DIRS`/doctor gate remains for when an artifact is present and is confirmed
with a small fixture (§4.3). Provider calibration semantics and struct copy/lifetime
are stated in §5/§6.1.

## 11. Frontend interface extensions (issue #467)

Status: **design for #467 (shared FE24/FE25 interface gaps), 2026-12-20; no code,
no requirement text and no ruling is changed here.** It is written against the
merged core (#456) and record (#428) code at merge base `a024b80`. Record/schema,
selected-pending, ring and ingest extensions live in
`docs/DESIGN-SUGGESTION-RECORD.md` §"Issue #467 interface extensions"; this section is
the single home for the core candidate-model extensions and corrects the earlier
§2.2/§2.3/§6.1/§6.2 claims where they disagreed with the merged implementation.
Where an earlier normative sentence conflicts with this section, this section
governs; the historical review-response tables (§9, §10) remain as history.

### 11.1 Whole typed word and typed key count (append-only core accessors)

> **Superseded 2026-12-26 (issue #509):** the Backspace/delete-all/
> `keys_bad`/`keys_unreliable` clauses in this section (including the accessor
> table row, the FE18 Backspace and delete-all bullets, and test bullet
> `after Backspace`) describe the pre-#509 rule. Current mechanism is
> `docs/DESIGN-BACKSPACE-SNAPSHOT.md`; requirement is
> `docs/SPEC-FRONTEND.md#§FE18` (2026-12-26 amendment). The measurements remain
> historical.

Three append-only symbols are added to `libhunmin/include/hunmin.h` and
implemented in `libhunmin/src/candidate.c`. The names and signatures below are
final for #467:

| symbol | contract |
|---|---|
| `const char *hunmin_buffered_preedit_candidate_typed_word(const hunmin_buffered_preedit *l)` | Whole composing typed word from word start to now, in the engine's commitment normal form (NFD conjoining jamo): delivered `client_prefix` + layer-held word (word-unit mode) or in-flight engine preedit (both modes), exactly the typed text rather than the judged/autoswitch display. Returns `""`, never NULL, when `l == NULL` or there is no current word text (before the first key and after word-state clear). The string is a borrowed layer buffer; use `..._typed_word_copy` for a value that must outlive the next mutating call. |
| `int hunmin_buffered_preedit_candidate_typed_word_copy(const hunmin_buffered_preedit *l, char *out, size_t cap)` | Copy the same NFD typed-word bytes into caller-owned `out` with a NUL terminator. Returns the copied byte length excluding NUL on success; if `out == NULL`, writes nothing and returns the required buffer size **including** NUL (`len + 1`); if `cap` is smaller than that required size, returns `-1` and writes nothing. `l == NULL` is an empty word (returns 0 when `out` is non-NULL with `cap >= 1`, or 1 when `out == NULL`). The copy is independent of the layer and remains valid after any layer call; caller owns/frees/reuses it. |
| `int hunmin_buffered_preedit_candidate_typed_key_count(const hunmin_buffered_preedit *l)` | Length of the layer's whole-word canonical key log from word start (including keys whose syllables are already in `client_prefix`), the same `L` used by `candidate_refresh` and the exact FE25 `ew`. Returns 0 for `l == NULL`, no word key, or an unreliable key log: candidate `keys_bad` (FE18 Backspace visited the word, an ambiguous/uncanonicalizable key, or allocation failure) **or** layer `keys_unreliable` (the MODES reading key log cannot describe the text on screen). In Latin mode/one-language layers with no Hangul candidate key log it also returns 0 (`refresh` abstains); `typed_word` still returns the active-mode composing text (Latin text in Latin mode), and frontends must not suggest candidates or write FE25 records for a non-Hangul mode. |

**Construction and lifecycle.** The word text is the concatenation of the layer's
`prefix` (text moved to the client by syllable commits, TSF `take_word()`, or a
`word_cap` half-flush), the layer-held `word` buffer in `HUNMIN_COMMIT_AT_BOUNDARY`
mode, and `hunmin_ic_preedit(l->ic)` for the in-flight syllable. In
`HUNMIN_COMMIT_PER_SYLLABLE` the held `word` is empty and delivered syllables are
already in `prefix`; in word mode completed syllables are in `word`. It never uses
`build_preedit()`/judged display, because a judgement changes the rendered reading
but not what the person typed. It must not rely on `display()`, which in syllable
mode contains only the in-flight syllable and in word mode omits `client_prefix`.
In Latin mode/one-language layers `typed_word` returns the active-mode composing
text; `typed_key_count` returns 0 because the candidate key log is not valid there.

- `take_word()` moves the finished word from `word` into `prefix`; the accessor
  therefore still returns the whole word after it (`prefix` + remaining held text
  + preedit), and returns `prefix` when no held text remains.
- A `word_cap` half-flush moves half of `word` into `prefix`; the accessor returns
  the whole word (flushed half included), never just the flushed chunk.
- FE18 Backspace (pre-#509 rule; superseded 2026-12-26 by `docs/DESIGN-BACKSPACE-SNAPSHOT.md`): partial deletion leaves the accessors reflecting the edited text
  (prefix + remaining word + preedit); `typed_key_count` returns 0 while
  `keys_bad`/`keys_unreliable` is set and `refresh` abstains.
- **FE18 delete-all clear (whole layer word state; pre-#509 rule; superseded 2026-12-26 by `docs/DESIGN-BACKSPACE-SNAPSHOT.md`).** When a Backspace (consumed or
  layer-deleted) leaves the **whole** composing word empty — word mode: candidate
  `prefix_len == 0`, `l->wordlen == 0` and engine preedit empty; syllable mode:
  candidate `prefix_len == 0` and engine preedit empty (no held word) — the layer
  clears all word state for a fresh start in the same key event:
  `word_clear(l)` (sets `wordlen=0`, `nstates=0`, `word[0]=0`,
  `pending_restore=false`), raw `keys_clear(l)` (`keylen=0`),
  `l->keys_unreliable=false`, candidate `clear_word_state` (`nwkeys=0`,
  `keys_bad=false`, `prefix_len=0`, `prefix[0]=0`, `prefix_valid=-1`), and the
  judged/display run for the finished word (`judged=-1`, `judge_run=0`,
  `judge_verdict=-1`, `judge_shown=0`, `latin_out[0]=hangul_out[0]=judged_out[0]=0`).
  Partial deletion, or deletion that still leaves delivered prefix/held/preedit
  text, does **not** clear; `keys_bad`/`keys_unreliable` stay until the boundary
  clears them. The candidate layer must not keep `prefix` or `nwkeys` from the
  deleted old word when the whole word is empty. After this clear, a new key starts
  a new word with normal readings and candidate suggestions (word and empty-prefix
  syllable modes).
- Word state is cleared by `hm_cand_on_boundary` (called at word boundary/commit,
  declined boundary key, symbol boundary), `hm_cand_on_reset`,
  `hm_cand_on_external_text`, `hm_cand_on_layout_change` (layout/mode/language
  change) and `hm_cand_on_choose_done` (after `candidate_choose`). After any of
  those: `typed_word` returns `""`; `typed_word_copy(l, out, cap)` returns 0 when
  `out != NULL` and `cap >= 1`, and returns the required size 1 (including NUL)
  when `out == NULL`; `typed_key_count` returns 0. `take_word` and
  `word_flush_half` do not clear the whole word.

**Ownership and lifetime.** `typed_word` returns a layer-owned borrowed buffer,
valid until the next mutating layer call (`process_key`, `commit_word`,
`take_word`, `choose`, `reset`, `external_text`, `toggle_language`, layout/mode
change); it is never NULL. It must be passed transiently to the writer for hashing
or copied before a mutating call; it must never be retained across one. A
**snapshot** for final-word capture is a caller-owned copy, not a borrowed
pointer: call `typed_word_copy(l, buf, cap)` (or copy `strlen(typed_word)+1` bytes
yourself) **before** the mutating call, keep `buf` owned by the caller (C stack/heap
buffer, C++ `std::string`, Kotlin `String`), and pass that copy's bytes to
settlement/hashing after the call. The copy length is the full typed word; there is
no fixed maximum because `word_cap` may be 0 (unbounded), so size from
`typed_word_copy(l, NULL, 0)`/`strlen` before the call; on allocation failure treat
the final word as unobserved (`unknown`), never read the layer after clear.
`typed_word_copy` allocates nothing and leaves the caller's buffer independent of
the layer. Option changes that do not mutate word text do not alter the borrowed
string's content, but follow the same layer-lifetime rule. No raw text is retained
by the engine or writer after the hash.

**Canonical form for FE25 hashing.** The accessor returns the engine's commitment
normal form (NFD conjoining jamo), like `candidate_text` and layer display. The
FE25 canonical hash input is `NF(s) = hunmin_text_precompose(s)` applied to that
form: complete modern L+V(+T) sequences become precomposed NFC Hangul syllables;
incomplete trailing L/V jamo, archaic/compatibility jamo, fillers, non-Hangul and
malformed bytes are copied unchanged; `NF(NFC) = NFC` and `NF` is idempotent. The
single C implementation home is `suggestion_nf` in `frontends/common/suggestion/suggestion_nf.{h,c}`
(linked/compiled into every suggestion writer target; it implements exactly these rules
and is pinned equal to `hunmin_text_precompose` on the fixture vectors) and the
Kotlin writer carries the byte-identical function in its own source; the shared
writers apply `NF` exactly once **inside** record-building/outcome-settling
functions to every word hash payload (`sh`, `th`, `ph`, `fh`) before HMAC, while
raw low-level HMAC helpers never normalize (application point pinned in suggestion
§467.1). A frontend passes `candidate_typed_word` (NFD) or its owned snapshot
without normalising privately; no double NF. Full implementation/linkage rules,
fixture vectors and compatibility are in `docs/DESIGN-SUGGESTION-RECORD.md` §467.1.

**Final-word capture point before clear.** Because the accessors return `""` after
word-state clear, the frontend captures the observed final word **before** any
call that can clear or move the word state, and must never read it after a clear
and treat `""` as an observed empty final word:

| frontend call | capture rule (copy, not borrowed pointer) |
|---|---|
| `hunmin_buffered_preedit_commit_word(l)` | copy via `candidate_typed_word_copy(l, buf, cap)` before it; its returned commit is the delivered word in word mode but not a reliable whole-word source in syllable mode |
| `process_key` on a declined key / space / enter / symbol boundary | copy the whole typed word into a caller-owned buffer before `process_key`; pass that copy as the observed final word for FE25 settlement after the call |
| `process_key` on FE18 Backspace | after the key, copy the edited text; if the edit emptied the composing word, `""` is the observed final word and is passed explicitly (never a post-clear accessor read) |
| TSF interim `take_word()` | no pre-capture needed for the whole word (prefix grows, accessor still returns whole word); copy before a following focus `reset` |
| `word_cap` half-flush inside `process_key` | accessor after the key returns the whole word including the flushed half; copy at the boundary/claim that ends the word |
| `candidate_choose` | selection settles the chosen round `kept` through `select` plus explicit settle or `round_boundary(NULL)` (no final-word classification); the delivered `out.commit` appends one ASCII space (FE24 2026-12-27, #514) that is not part of the candidate/FE25 text; copy the typed word beforehand only if the same round can still be abandoned; `choose` clears word state |
| `reset`, `external_text`, `toggle_language`, layout/mode change | copy before; after the call text accessors are `""`/0 |

A pre-call **snapshot** in this table always means the caller-owned buffer filled by
`typed_word_copy` (or an equivalent caller allocation of `strlen+1` bytes); it is
never the borrowed `typed_word` pointer. The caller owns that buffer until
settlement finishes (or discards it on failure), so a subsequent layer call cannot
change or invalidate it.

The FE25 `ph` (preceding committed word) field remains optional and omitted: #467
adds no `candidate_prev_word` accessor (a later design can add one append-only if a
measurement needs it). The layer's existing two-word context ring is unchanged.
Engine cause-word mapping to FE25 is a frontend responsibility: `substitution` →
`physical-neighbour`/`onscreen-neighbour` by surface, `transposition` →
`transposition-rollover`, `rare_key_recall` → `rare-key-recall`, `omission`,
`doubling`, `insertion`, and unknown/empty → `unknown` (mapping table in suggestion
§467.1); the accessor itself keeps the engine names in §2.2.

**ABI acceptance.** The three new symbols are inserted in sorted position in
`libhunmin/tests/abi/symbols.txt` deliberately with #467 (FE15), after
`candidate_text` in the order `candidate_typed_key_count`,
`candidate_typed_word`, `candidate_typed_word_copy`. `tools/abi-check.sh` compares
`nm --defined-only -g` output sorted against that exact sorted list, so "append"
means update the sorted acceptance file, not blindly append lines at EOF. No
existing signature changes, no layout id appears anywhere, and no `_`/layout branch
is added.

**Tests (ctest, tier A, `candidate-model-test` plus a fixture/vector test):**
- word mode, syllable mode after delivered syllables, TSF interim `take_word`, and
  `word_cap` half-flush: `typed_word` equals the whole typed word, not `display()`;
  `typed_key_count` equals the full `word_keys` length across delivered prefix and
  held remainder (including an omitted-final-key case where `first_error == ew`);
- `typed_word_copy`: required-size query (`out == NULL`), small-cap `-1` no-write,
  exact copy + NUL, copy remains unchanged after `process_key`/`commit_word`/
  `reset`/`choose`, NULL layer case;
- after boundary/`commit_word`/`choose`/`reset`/`external_text`/`toggle_language`
  /layout change: `typed_word` returns `""`, `typed_word_copy` returns 0 for a
  valid buffer (1 for `out == NULL` size query), `typed_key_count` returns 0,
  NULL layer safe; borrowed string must not be used after a mutating call;
- Latin mode/one-language layer: `typed_word` returns active-mode composing text,
  `typed_key_count` 0, refresh 0; no suggestion/fe record;
- after Backspace (pre-#509 rule; superseded 2026-12-26 by `docs/DESIGN-BACKSPACE-SNAPSHOT.md`): partial delete keeps key count 0/refresh 0 and leaves
  `keys_unreliable` for the rest of the word; delete-all clears the **whole**
  layer state (word mode `word`/`nstates`/raw `keys`/`keys_unreliable`/
  `pending_restore`/candidate prefix+nwkeys+keys_bad; empty-prefix syllable mode
  prefix+preedit/candidate state), a following new word produces both a typo
  correction suggestion and a valid FE25 record with `ew`/status, and MODES readings
  are no longer poisoned;
- final-word capture on syllable/interim/word_cap paths using a caller-owned copy:
  a suggestion whose round ends unchanged settles `dismissed`, a changed final word
  settles `retyped` with `fh`, and the display-only fallback (which would
  hash/pass only the held span) fails;
- NF parity: `suggestion_nf` and `hunmin_text_precompose` both equal the fixture
  `nf_vectors` outputs and NFD/NFC word hashes match; incomplete trailing jamo
  unchanged; existing precomposed fixture lines unchanged.

### 11.2 Margin, maximum and display count

**Corrected `candidate_margin` contract.** In the merged implementation the
margin is computed after guard reordering and prefix filtering from the full live
list `ln` **before** `candidate_max` truncation:

- `ln == 1` → `+INFINITY`;
- `ln >= 2` → `(score[0] - score[1]) + calibration margin_offset` when a provider
  is active, otherwise `score[0] - score[1]`;
- `ln == 0`, or a margin-suppressed refresh → `NAN`.

Therefore `candidate_max = 1` does **not** make the engine margin `+INFINITY` when
two or more live candidates exist: it truncates the returned list to one entry
while the margin still measures the pre-truncation runner-up. The margin threshold
`candidate_min_margin_milli` is also evaluated on the pre-truncation list with
`ln >= 2`; with one live candidate the `+INFINITY` margin is never suppressed by
the threshold. The `hunmin.h` comment ("+INFINITY for one candidate") and the
design table in §2.2 must say "one live candidate before `candidate_max`
truncation"; the rationale "candidate_max=1 makes margin +INFINITY" must not be
used to justify keeping `candidate_max=5`.

**Engine count vs shown count.** `candidate_count(l)` remains the engine list size
after truncation (0..`candidate_max`; default 5, hard cap 16), and
`candidate_text(i)`/`candidate_kind(i)`/... index that list. Shown count is a
separate presentation parameter, exposed on the same per-layer integer option
vocabulary so all frontends and #308 agree without code changes:

| option | values / provisional default | effect |
|---|---|---|
| `"candidate_shown_max"` | 1..8, default 2; reject 0 and >8 | maximum shown candidates per round; 8 matches FE25 `on` 1..8; default 2 is the #308 trial provisional default, not a ruling |
| `"candidate_show_exact"` | 0/1, default 0 | 0 hides an entry carrying engine `DIST0_FIRST_ENTRY` (the exact typed word kept by the guard); 1 shows it |

Both options are display-only: `set_option`/`get_option` accept them, they do not
invalidate the engine list or its generation, and they do not change
`candidate_count` or `candidate_score`. A frontend may expose a per-surface config
row that writes these layer options; the effective shown list is computed once:

1. start from engine entries `0..candidate_count-1` (already sorted/guarded);
2. if `candidate_show_exact == 0`, skip entries whose `candidate_guard(i)` has
   `HUNMIN_CANDIDATE_GUARD_DIST0_FIRST_ENTRY`;
3. take the first `candidate_shown_max` remaining entries;
4. `on` = number taken (1..8; if 0, hide the surface and write no suggestion record),
   `rk` = position in this shown list (0..`on`-1), while the frontend keeps the
   shown-rank→engine-index map for `candidate_choose` and presentation ids.
   Setting `candidate_shown_max` larger than `candidate_max` simply yields the
   available entries. The hidden exact entry is not suggested and writes no record
   (optional `not-shown` recording remains schema-allowed but is not required).

The provisional defaults (shown 2, exact hidden 0) are the #308 trial and not a
ruling; #308 may change them through configuration/data/UI. `candidate_shown_max` and
`candidate_show_exact` are shared option names, not per-frontend reimplementations;
all three frontend designs read the same options (the TSF design's earlier
`display_max`/`hide_exact_typed` names are revised to these shared names with
`candidate_show_exact` as the positive of hide-exact). Merged
`hm_cand_set_option()` currently calls `hm_cand_invalidate()` unconditionally for
every option; implementation must special-case these two display options so they
change presentation only, not the cached list/generation.

**Provisional relative-confidence display (#308 trial, not a ruling).** When at least
two candidates are shown in a round, every candidate surface presents a percentage
derived only from the shown candidates' engine scores; it is explicitly **relative among
the shown candidates, uncalibrated and provisional**, never a calibrated probability and
never used for ranking, guards or outcomes (FE2/ReqMode3 unchanged). Exact definition
(one formula, mirrored by C/Kotlin/Python, with test vectors in
`tests/suggestion/confidence-vectors.json`):

1. Quantise each shown candidate's engine score to the same FE25 micro-unit scalar:
   `sc_i = round_half_away_from_zero(score_i * 1000000)`, saturated int32
   (`[-2147483648, 2147483647]`); non-finite scores fail closed (no percentage).
2. Stable softmax over the shown set using those integers:
   `e_i = exp((sc_i - max(sc)) / 1000000)`, `p_i = e_i / sum_j e_j`.
3. Display `pct_i = clamp(round_half_away_from_zero(p_i * 100), 0, 100)` followed by `%`.
   Independent rounding means displayed percentages need not sum to exactly 100.
4. With fewer than two shown candidates (including a single-row list or suppressed empty
   list) no percentage is shown. The shared C helper is
   `frontends/common/candidate/candidate_confidence.h`; Android mirrors it in
   `CandidateConfidence` (Kotlin), and `tools/suggestion-record.py` derives the same
   values from the recorded FE25 `sc` values.

Where it is shown: TSF appends ` NN%` to each suggestion row (the candidate window
measures the full line); fcitx5/IBus fill the shared candidate view's `detail` field
(`NN%`, or empty when fewer than two rows); Android exposes `confidencePct` on
`ShownCandidate` and shows `word NN%` on the chip and in its content description. The
FE25 record schema is unchanged: the record already stores per-candidate `sc`; the reader
exposes derived count-only aggregates under `confidence_stats` in `report.json`/`meta.json`
(`docs/DESIGN-SUGGESTION-RECORD.md` §EVAL-READER-REPORT) with no raw text. Calibration
from live records remains future work.

**2026-12-26 later #339 revision (threshold separate from relative confidence):**
the relative confidence percentage above remains uncalibrated and display-only;
it is never used as a display threshold. The optional profile score floor
`mixed_display_min_score` (measured from acceptance/false-offer calibration in
`docs/DESIGN-MIXED-STEM-PARTICLE.md` §Display threshold and confidence
measurement) hides only mixed candidates below the floor and gives them no
suggestion record. No FE25 field or formula changes.

**2026-12-26 later #339 validation fixes:** publish advances the layer/list
generation (display epoch); frontends capture `(engine_index, list_generation)`
and select via versioned `candidate_choose_at` so pre-publish ranks/indices fail
stale; `candidate_select_target` resolution checks the displayed epoch. The
FE25 deferred-publish path atomically replaces the pending shown set of the
same suggestion round (`sid`) with unchanged typed-word/`ew` values rather than
writing a second round. Exact shared/session API contract is in
`docs/DESIGN-MIXED-STEM-PARTICLE.md` §Input-latency protection.

**Tests:** margin with two or more live candidates is finite and identical for
`candidate_max=1` and `candidate_max=5` (truncation does not change the pre-list
top-2); one-live-candidate margin is `+INFINITY`; empty/suppressed margin is `NAN`;
margin suppression uses pre-truncation `ln`; option validation (0/9/negative
rejected), get/set, and no list invalidation for display options; shown-list
mapping with exact hidden/shown and `candidate_shown_max` values 1..8, including
the all-filtered empty presentation; engine count unchanged by display options; the
default is 2 (trial, not a ruling); shared confidence vectors across C/Kotlin/Python
including rounding half away from zero, saturation, single/empty no-percent and
percentages that do not sum to 100.

### 11.3 Merged core changes, tests and remaining rulings

> **Superseded 2026-12-26 (issue #509):** the Backspace/delete-all/partial-
> abstention test and implementation clauses in this section are the pre-#509
> rule, retained as measurement history. Current mechanism/tests are in
> `docs/DESIGN-BACKSPACE-SNAPSHOT.md`; requirement is
> `docs/SPEC-FRONTEND.md#§FE18` (2026-12-26 amendment).

Code/test changes required by this design (not implemented by the design task):

- `libhunmin/include/hunmin.h`: declare `candidate_typed_word`,
  `candidate_typed_word_copy` and `candidate_typed_key_count`; correct the
  `candidate_margin` comment to the pre-truncation contract; document the two
  display option names at the option section. No existing declaration changes.
- `libhunmin/src/candidate.c`: build/own the borrowed typed-word buffer and copy
  function from `prefix`, `word` and `ic` preedit; return `word_keys` count 0 when
  candidate `keys_bad` **or** layer `keys_unreliable`; compute/keep margin
  semantics as already implemented (no change to margin math); add
  `candidate_shown_max`/`candidate_show_exact` option parsing/getters that skip
  `hm_cand_invalidate()`; keep `candidate_max` 1..16 and existing guards; clear
  candidate word state (including `prefix`, `nwkeys`, `keys_bad`) in the delete-all
  path.
- `libhunmin/src/buffered_preedit.c`: no new word storage; the accessors read the
  existing `prefix`/`word`/preedit; implement the §11.1 whole-layer delete-all
  clear (when the whole composing word is empty: `word_clear`, raw `keys_clear`,
  `keys_unreliable=false`, `pending_restore=false`, judged/display reset, and
  candidate clear including `prefix`/`nwkeys`/`keys_bad`) in both word and
  empty-prefix syllable modes; keep partial-delete `keys_unreliable` until
  boundary; ensure the copy/capture points are reachable without changing other
  composition behaviour.
- `frontends/common/suggestion/suggestion_nf.{h,c}` (NF implementation home from suggestion
  §467.1), added to every target that compiles `suggestion_schema.c`/`suggestion.c`
  (shipped frontends and suggestion/vector/ring/hook/frontend tests) so no target needs
  to link `libhunmin`/`normalize.c`; Kotlin carries the mirrored function.
- `libhunmin/tests/abi/symbols.txt`: insert the three accessor symbols in sorted
  position after `candidate_text` (`candidate_typed_key_count`,
  `candidate_typed_word`, `candidate_typed_word_copy`) deliberately.
- `libhunmin/tests/candidate-model-test.cpp`: the §11.1/§11.2 tests above (pre-#509 Backspace expectations; superseded 2026-12-26 by `docs/DESIGN-BACKSPACE-SNAPSHOT.md` §6.2)
  (word/syllable/interim/word_cap accessor, `typed_word_copy` ownership/cap,
  Latin mode, final-word capture, margin/max, display options no-invalidation,
  Backspace delete-all in both modes with a new-word suggestion/valid FE25 record,
  NF parity against `hunmin_text_precompose`).
- `tools/ci-time-budget.sh build` measured after expanding this existing target
  as well as before registering any new test (prefer adding cases to the existing
  candidate-model test target, no new `add_test` unless required).
- Record-side changes (schema/NF/fixture/ring/ingest/timestamped API) are in
  `docs/DESIGN-SUGGESTION-RECORD.md` §467.4; frontend wiring changes remain in
  #461/#462/#463. Frontend-specific cross-report items (TSF test-phase boundary
  settlement/Hanja-state split/InterimDrain context, Linux FE11 budget/routing,
  Android prepare race/geometry/UI/asset route) are owned by those frontend
  issues, not #467; #467 owns only the shared seams above.

Remaining maintainer rulings (not decided here): **#308** show/select policy
(values of shown count, exact-entry visibility, margin threshold, selecting key
and UI); the AI Hub part of **B11** is resolved by the maintainer ruling of
2026-12-21 (§4.1: derived candidate data distributable with source attribution,
raw originals not; the derived artifact is committed under
`libhunmin/data/candidate/` with source attribution/terms in its
`LICENSE.md`/`meta.json`, see `docs/IMPLEMENTATION-456.md`);
requirement text (unchanged; #467 is mechanism); optional
`candidate_prev_word`/`ph` is not added; radius-2 remains out of scope (§8).

## 12. Design validation response (2026-12-20, issue #467; revision after fbbc520 validation)

> **Historical response table (superseded for Backspace clauses 2026-12-26, issue #509):**
> rows mentioning Backspace delete-all/accessor reliability/`keys_unreliable`/
> `keys_bad`/lazy restore in this table describe the pre-#509 rule and remain
> as validation history only. Current mechanism is
> `docs/DESIGN-BACKSPACE-SNAPSHOT.md`; requirement is
> `docs/SPEC-FRONTEND.md#§FE18` (2026-12-26 amendment).

Core-side blocking items and non-blocking corrections are resolved in §11.1–§11.3;
schema/lifecycle/timestamped-writer/ring/ingest items are in
`docs/DESIGN-SUGGESTION-RECORD.md` §467.1–§467.4 and its design-validation response.
No blocking item is disputed.

| validation item | resolution |
|---|---|
| **BLOCKING 1 — Backspace delete-all / accessor reliability** | §11.1 adds the whole-layer clear when the whole composing word is empty (word mode `word_clear`, raw `keys_clear`, `keys_unreliable=false`, `pending_restore=false`, judged reset, candidate prefix/nwkeys/keys_bad; empty-prefix syllable mode prefix/preedit/candidate state), defines `typed_key_count` 0 on `keys_bad` **or** `keys_unreliable`, and §11.1/§11.3 add word-mode and empty-prefix syllable delete-all → new-word typo-suggestion/valid FE25 record tests. |
| **BLOCKING 2 — snapshot lifetime contradiction** | §11.1 adds `hunmin_buffered_preedit_candidate_typed_word_copy(l, out, cap)` (size query/cap/return/ownership) and states every pre-call snapshot is a caller-owned copy valid after mutating calls, with no fixed bound (`word_cap=0`); borrowed `typed_word` is transient only. |
| **BLOCKING 3 — NF home/linkage** | §11.1 points to the single C implementation `frontends/common/suggestion/suggestion_nf.{h,c}` in suggestion §467.1, compiled into every suggestion target (no libhunmin link), Kotlin mirror, and shared `nf_vectors` pinning both `suggestion_nf` and `hunmin_text_precompose`; raw HMAC vectors unchanged. |
| **BLOCKING 4 — `ei=255` collision / schema** | In suggestion §467.1: `ei=255` iff `eu=none`, `eu!=none => ei<=min(ew,254)`, `ei==ew` only omission/doubling with `ew<=254`, `omission-ei-255` negative vector and fallback; `ei` consistency also updated in suggestion §1.3. |
| **Non-blocking core corrections** | Fixed `gm` cross-reference (§2.2 points to suggest §467.1/§6.2 only); ABI symbols inserted in sorted position after `candidate_text` (three symbols); documented Latin/one-language `typed_word`/`typed_key_count` behavior; cause-string mapping note; `hm_cand_set_option` display-option no-invalidation requirement; TSF shared display option names; expanded `tools/ci-time-budget.sh` measurement after test expansion and doc/REQ-MAP/doctor notes in suggestion §467.4. |

Blocking items 5–7 (RETYPED same-word domain check, timestamped shared-writer API,
ingest/provider ABI/Android mapping) and the record-side non-blocking corrections are
mapped in `docs/DESIGN-SUGGESTION-RECORD.md` §"Design validation response".


## 13. Design revalidation response (2026-12-20, issue #467; revision 3)

Re-validation of `6b31f40` confirmed blocking items 1–5 and 7 resolved; item 6
(FIFO/epoch contract) and the record-side non-blocking notes are addressed in
`docs/DESIGN-SUGGESTION-RECORD.md` §467.2–§467.3 and its revision-3 response. Core-side
notes touched here:

| note | resolution |
|---|---|
| `typed_word_copy`/clear wording | §11.1 now states after clear: `typed_word` → `""`; `typed_word_copy` → 0 for a valid buffer (1 for `out == NULL` size query); `typed_key_count` → 0, and the test bullet matches. |
| NF application point | §11.1 points to §467.1's single inside-build/settle application point; raw HMAC helpers never normalize; callers pass raw strings. |
| Test/budget list | Kept explicit `tools/ci-time-budget.sh build` measurement after expanding existing targets as well as before any new registration (§11.3/suggestion §467.4). |

All other re-validation items (FIFO/epoch synchronous advancement and `WriteRound`
filtering, 2×-burst arithmetic, MRU iterator/precomputed hash map, attachment
lifetime, ingest-only legacy ring path, owner bookkeeping) are mapped in
`docs/DESIGN-SUGGESTION-RECORD.md` §"Design revalidation response". No item is
disputed.

## 14. Design validation response (2026-12-25, issue #308 selection keys)

Independent validation of commits `fbb5e2a` + `da506b8` returned 11 must-fix
items; item 1 was pending a maintainer decision during validation and is now
resolved as ruling B in §2.7. Items 2–11 and the non-blocking notes are resolved
in the revised §2.7 as follows.

| validation item | resolution |
|---|---|
| 1. Explicit digit/Space binding ruling | **Resolved 2026-12-25 as ruling B:** explicit user-configured digit and Space bindings are allowed and validated/captured as printable key bindings; defaults remain F1/F2, and no digit/Space is claimed by default or through the removed `candidate_digit_select`. §2.7 and FE24/FE25 wording updated; decision 1 no longer open. |
| 2. Named F keys / legacy cursor guard | TSF forces `base=0` for VK_F1..F12 in MakeKeyEvent; named binding match is id-only (base ignored); character/legacy matching requires `ev->id == HUNMIN_KEY_TEXT`; both tested (including TSF F1 nonzero-base legacy non-match). |
| 3. Printable binding portability | One canonical `(base, shift)` unshifted US keycap representation, grammar and US shifted-punctuation normalization table in `frontends/common`; TSF/fcitx5/IBus adapted/normalized; cross-frontend vectors added. |
| 4. FE25 option precision | Explicit `candidate_select_keys` validator (not `_no_path_string`), exact 103-char/104-byte cap from 8×12+7, partial `--run-meta` policy defined and resolved as decision 4 A (preserve partial merge with shape detection and default fill), exact current 5-key vs legacy 6-key sets, shared `default_run_config`/`normalize_run_meta`/`check_run_config`/`check_meta`/evidence validator; existing inconsistencies named. |
| 5. FE25 producer/claims | Requirement/design corrected: ring writers C/Kotlin do not write options; Python schema/reader/proposal tools and `tools/linux-candidate-live.py` produce/validate run meta; live mapping updated to `candidate_select_keys` and legacy cursor mapping defined. |
| 6. #498/FE26 integration | §2.7 cites FE26 (parallel branch `task/498-frontend-config` branch tip `a3d2f40`, not yet master) and records decision 3 resolved as role split A: #308 owns engine options/defaults/key classification/codec and candidate selection-key persistence/config actions; #498/FE26 owns the shared configuration framework (inventory, dependency evaluation/row availability, full settings surfaces), integrating #308 options without duplicate definitions and coordinating shared frontend files/branches. It also specifies the missing candidate-data status seam (`hunmin_ctx_candidate_data_status` proposed append-only; cached prepare state until then) instead of claiming a nonexistent API or using autoswitch status. |
| 7. Unavailable display states | Frontend contract requires `candidates_open=0` plus hidden/cleared/suspended view whenever hidden/filtered/disabled/secure; explicit cases and F1/F2-unclaimed tests for CandidateEnabled=false, secure, TSF interim/non-replaceable filtering, hidden exact/zero shown; engine rank/list checks restated. |
| 8. TSF config capacity | Dedicated `candidateSelectKeys` field, cap 128 buffer/104 max canonical bytes, dedicated loader (`loadSpecialMods`-style) with env > registry > default precedence, empty/invalid/reset semantics, save validation and max-length round-trip tests; never `loadSlot`'s 64-byte buffer. |
| 9. Android binding seam/tests | All Android layers (touch and hardware) zero all eight rank bindings, not only `applyCandidateTrialOptions`; internal digit field/calls removed; existing Android/C/Kotlin/TSF tests to update named explicitly. |
| 10. Requirement/document consistency | SPEC-ANDROID-KEYPAD §KP27 and REQ-MAP KP27 updated; stale async/TSF/Linux passages fixed; old-frontend release claim corrected (loses digit trial, F-key pass-through unchanged); current FE11 advisory baseline 968/998 recorded with codec/config placed in common. |
| 11. Test-plan additions | §2.7 test plan adds cross-frontend translation parity, TSF F-key base=0 and legacy non-match, partial run-meta/legacy validation, live producer output, TSF max-length config round-trip, unavailable/secure/disabled/filtered states, Hangul-layer selection under autoswitch OFF, and existing digit/select-key test updates. |
| Non-blocking notes | Unified shift predicate; explicit codec grammar/U+ cap and digit/Space acceptance under ruling B; all selection option setter paths non-invalidating; TSF/common legacy cursor row semantics; internal digit removal; TSF/fcitx5 UI choices recorded; precedence wording unified in §2.7 (combined order language -> Hanja -> selection -> nav -> chord/host -> feed). |

**Re-validation follow-up (2026-12-26):** wording contradictions around the
explicit digit/Space decision were qualified in the companion design docs and
then resolved by maintainer ruling B on 2026-12-25 (explicit digit/Space
bindings allowed when configured; defaults F1/F2; no default/removed-option
claim); Space and digits are inside the printable grammar as explicit tokens
(non-US/non-ASCII excluded), the #498/FE26 reference
is updated to branch tip `a3d2f40` with the descriptor-table reconciliation
recorded as a coordinated implementation item, FE25 wording now says run-meta is
produced by the live-stack producer and validated by the Python
schema/reader/proposal tools, the proposed status symbol
`hunmin_ctx_candidate_data_status` is named consistently as proposed, and the
exact `default_run_config()` (`candidate_select_keys: null`) vs
producer-provided defaults (`"F1,F2,,,,,,"`) representations are pinned for
fixtures. Decision 2 is resolved as recommendation A (legacy cursor option and
TSF legacy env kept only as deprecated internal/test compatibility with no
user-facing row; user-facing mechanism is `candidate_select_keys` default F1/F2),
and decision 1 is resolved as B. Decision 3 is resolved as A (role split: #308
owns engine options/defaults/key classification/codec and candidate selection-key
persistence/config actions; #498/FE26 owns the shared configuration framework,
inventory, dependency evaluation/row availability and full settings surfaces,
integrating #308's options without duplicate definitions; shared frontend
files/branches coordinated). Decision 4 is resolved as A (preserve partial
`--run-meta` merge compatibility; shape detection legacy-only -> legacy,
`candidate_select_keys` -> current, common-only -> current, mixed -> reject;
missing keys fill from shape defaults; existing `rm_omitted` preserved and shape
tests added). All four §2.7 maintainer decisions are now resolved; no open
maintainer decision remains in §2.7.
