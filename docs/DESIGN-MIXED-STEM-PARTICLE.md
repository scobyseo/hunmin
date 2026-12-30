# DESIGN-MIXED-STEM-PARTICLE — mixed Latin stem + Korean particle candidates (issue #339)

Status: **design record, revised 2026-12-26 after the maintainer's direction on
ranked competition, atomic command tokens and input latency; implemented
2026-12-26 on `scobyseo/task/339-mixed-stem-particle` as `candidate/3` data and
the deferred mixed/API/FE25 changes, recorded in `docs/IMPLEMENTATION-456.md`.**
The earlier implemented state was the `candidate/2` artifact, kept
historically in `docs/IMPLEMENTATION-456.md`. Requirement text lives in `docs/SPEC-FRONTEND.md` §FE24
and §FE25 (2026-12-26 amendments; FE24 carries the earlier maintainer words,
the six-decision ruling and the later direction quoted below), with the data
contract in `docs/SPEC-SCHEMA.md` §Shared recognition data and the boundary
pointer in `docs/SPEC-MODES.md` §ReqMode8. The shared candidate engine and
recognition mechanism are `docs/DESIGN-CANDIDATE-MODEL.md` and
`docs/DESIGN-AUTOSWITCH-CANDIDATES.md`; this record adds the mixed
stem+particle mechanism, its data additions, FE25 representation and
verification plan, and cites those documents for unchanged machinery. The six
decisions in `## Settled decisions and verification` were ruled by the
maintainer on 2026-12-26 (ruling recorded in `docs/SPEC-FRONTEND.md` §FE24):
option A of each remains authoritative; the later direction in `## Maintainer
direction for this revision` adds the ranking, atomic-token and latency rules
without opening a new requirement id.

Evidence grades follow `docs/MODES-MEASUREMENT.md` §5 rule 7. Facts checked on
this tree for this design (`engine-measured`, 2026-12-26, read-only): the
committed `libhunmin/data/modes/en-US.json` is a sorted 118,150-form array
containing `sample` and not `samplejgs`; the committed
`libhunmin/data/candidate/recognize-ko.bin` has 37,523 form rows and 825
ending/particle rows with allow-mask distribution **allow=1: 155** (particles),
**allow=6: 521** (verbal endings), **allow=9: 149** (derivational suffixes);
`meta.json` records `ko_forms=37523`, `ko_endings=825`, and the committed
`candidate/3` regeneration records `ko_particles=155`, `ko_verbal_endings=521`,
`ko_suffixes=149`, `method.recognition.mixed`, and `model_version="candidate/3"`;
the committed `recognize-rules.json` carries the `mixed` object and
`ranking.json` carries `mixed_weight`/`mixed_bias` (0.0) on every profile. The
layout data carries the physical keys for the required cases. The population
record in `docs/MODES-MEASUREMENT.md` §1.5 is `engine-measured` on 2026-11-27 on
a 300-page dump window: 1,241 stem+particle tokens, 0.27% of words, 1,045 with
the particle on the stem, 1,103 sentences (2.8%), and five particles covering
92% of occurrences; the raw dump is outside the repository and is not read or
committed here. The required examples (`samplejgs` -> `sample은` on
`sin3-p2-basic`/`sin3-p2`; `dms` -> `은` on `dubeolsik`) are the task's
acceptance cases and are `engine-measured` by the earlier implementation
tests recorded in `docs/IMPLEMENTATION-456.md`.

Additional `engine-measured` facts for this revision (2026-12-26, read-only;
method recorded below):

- `recognize-latin.bin` has 26,890 rows: 21,339 class 1 (`dictionary`) and
  5,551 class 3 (`dictionary|command`); **22,474 are not in `modes/en-US.json`**
  and 4,416 are; `dms` is present with count 8 and class 1 and is absent from
  en-US; `opencode` is count 103 class 3 and absent from en-US while `open` and
  `code` are class 3 and present; `aws` is class 3 and present.
- `tldr-main/pages/common/aws-dms.md` has 8 `aws dms ...` example lines (the
  title and the prose description line are not example lines), matching the
  `dms` count 8; `sampledms` and `sample dms` occur 0 times in the 4,836
  `pages/common/` English pages (and 0 times in all 7,758 English pages).
- Collisions between `recognize-ko.bin` ending/particle rows and
  `modes/en-US.json` on the same keys: with particle rows only (`allow=1`),
  **17 unique forms on `dubeolsik`, 12 on `sin3-p2` and 12 on
  `sin3-p2-basic`**; including ending/suffix rows (`allow=6`/`9`), **58 unique
  forms on `dubeolsik` and 53 on `sin3-p2`/`sin3-p2-basic`**. Details and
  examples are in `## Ranking competition, collision evidence and display
  threshold`.
- The earlier PC latency run recorded the staged hard-max user-stem scenario
  at **p50 0.6207 ms** (repeat observations 0.6231 ms and 0.6837 ms; all above
  the 0.5 ms p50 target), p95 0.6502 ms and max 2.0264 ms; the earlier public
  held-out sentence file has 9,180 sentences and **0** mixed-script tokens
  (sentence filtering drops them), so that file has no mixed denominator.

## Maintainer direction for this revision

Recorded 2026-12-26 (verbatim; the same quotes are carried in
`docs/SPEC-FRONTEND.md` §FE24):

> "아예 없으면 좋겠지만, 있는 건 어쩔 수 없고, 그렇다면, 후보 순위를 잘 매기고, 가장 가능성이 높은 것을 잘 추천해야겠네."

> "명령행이나 프로그래밍 언어에서 나온 단어들은 조합을 할 수 없는 단어들이니까, 조합하면 안된다는 표시를 붙이는 방식으로 진행하는 게 어때?"

> "삭제할 이유가 있으면 삭제해도 돼."

> "최악 성능 조건으로 도저히 시간을 못 맞출 것 같으면 기능이 항상 동작하지 않아도 되거든. 예를 들어서 키 세 개 입력 이후에 반응을 해도 상관없어. 가장 큰 문제는 이 기능이 동작하기 때문에 입력이 지연되는 거야. 그런 문제가 없다면 반응이 늦게 나오는 건 큰 문제가 아니야."

Earlier maintainer direction for this revision — **2026-12-26 #339 design-revision
dispatch record, a paraphrase rather than a verbatim quote; no Korean original
was captured in this tree**: the dispatch summary stated that command/abbreviation
words are already composed/abbreviated and must not be compounded this way, and
that genuine particle/ending ↔ English dictionary collisions cannot be eliminated
and need ranking/context, not blanket suppression. This is a secondary pointer,
not a primary quote; see issue #339's maintainer-direction comment and
`wiki/raw/sessions/2026-11-27-t2-direction-and-the-three-proposals.md` for the
separate verbatim mixed stem+particle direction. The two statements are distinct:
`AWS는`/`sample은` are mixed Latin stem + Korean particle candidates (not English
compounding), while command/code tokens are excluded only from `compound`
decomposition parts.

## Scope and invariants

The requirement is authoritative in `docs/SPEC-FRONTEND.md` §FE24 (2026-12-26
amendments, maintainer-ruled); this section fixes the mechanism's scope and
non-goals. The maintainer approved option A of all six issue #339 decisions on
2026-12-26 (ruling recorded in FE24): the work is the shared candidate layer
under autoswitch ON in the Latin composing layer only, candidate-only, with
symbol-prefixed command stems allowed via the `command` source initially,
provisional measurement-gated initial data values, the additive FE25 v2
representation, and the approved `cl`/`co`/`mc` convention; see `## Settled
decisions and verification`. The later direction above changes three mechanism
rules: atomic/non-combinable recognition tokens, ranked competition instead of
blanket whole-reading suppression, and a mixed pass that never delays key
handling.

- **Active layer and feature gate.** Mixed candidates are generated and offered
  in the **Latin composing layer** under **autoswitch ON**, where the raw key
  run already has a Latin reading and the Latin candidate layer exists
  (ReqMode5/ReqMode14 OFF behaviour is unchanged; the Hangul composing layer
  does not add mixed stem+particle offers — maintainer-approved decision 3,
  option A). With autoswitch OFF there is no Latin candidate buffer, no mixed
  generation, no display and no FE25 round.
- **Candidate-only.** The mixed string is never auto-applied at the boundary or
  by ReqMode8. `samplejgs` typed and followed by a boundary still follows the
  existing boundary rule; the mixed candidate is an offered replacement the
  person chooses. The maintainer approved candidate-only boundary handling
  (decision 5, option A): no ReqMode8 formula change and no boundary-time
  mixed delivery.
- **Selection does not change mode.** Choosing the mixed candidate commits the
  mixed text in the active Latin layer and leaves the input mode unchanged; the
  next key is still Latin. This follows the existing candidate mechanism
  because the candidate carries the active layer language (`latin`) as its
  language and no opposite flag (`opposite = 0`), so `candidate_choose` sets no
  pending language judgement (`take_judgement()` stays `-1`).
- **Atomic source tokens are preserved, not deleted.** Command-line and
  programming-language source tokens remain in recognition data with an
  atomic/non-combinable marker; the marker excludes a token from English
  `compound` decomposition parts. English dictionary words in `modes/en-US.json`
  and user words remain combinable by their dictionary/user eligibility even
  when also seen in a command/code source. Deletion is allowed only with a
  recorded reason/provenance policy and is never a hand edit of generated data.
- **Ranked competition, no blanket suppression.** Genuine English
  dictionary/ending collisions are not removed and are not hidden by a blanket
  whole-word guard. Valid interpretations (mixed stem+particle, whole Latin
  reading/completion/compound/command, opposite Korean, etc.) compete in the
  shared candidate model with its existing ranking features and context,
  showing the most likely first; nothing is auto-applied, and configurable
  selection keys/limits are preserved.
- **The key path never waits for the mixed pass.** No mixed split replay,
  recognition or particle lookup runs on key processing or the synchronous
  per-key candidate refresh. The mixed pass is deferred off the key path, may
  respond after the declared minimum key count (initial 3), and is skipped when
  the bounded work cannot be completed safely; key handling latency is the
  constraint, not the candidate response time.
- **Shared model owns everything.** Segmentation, recognition, particle lookup,
  ranking, guards, confidence and selection target live in the engine/shared
  code; frontends present the shown list and commit the chosen text through
  their existing shared candidate surfaces and delivery paths (FE11, ReqMode3,
  FE2), with only the per-frontend off-key-path scheduling hook. No frontend
  gets script logic or a word/particle list.
- **Data, not code lists.** Particle forms come from the existing recognition
  data; Latin stems come from the existing shared recognizer; key slices are
  replayed through the active layout data. No Korean particle, English word,
  example string (`sample`, `은`) or key map is hardcoded in engine code. The
  atomic marker is per-token recognition data written by the builder, never a
  code word list.
- **Bounds and privacy.** The split scan is bounded by declared data rules and
  the existing word-key cap; missing/broken `mixed` data fails closed for mixed
  candidates without disabling existing recognition/candidates or autoswitch.
  No raw corpora, personal text, user logs or FE25 raw text enter candidate or
  recognition data; secure-field suppression of candidates and FE25 recording is
  unchanged.
- **Unchanged scope.** No new setting row (FE17/FE26 unchanged; FE24 trial
  display/selection defaults and #308 show/select policy remain), no change to
  ReqMode8's formula, ReqMode9's guard, ReqMode10, ReqMode13's data gate,
  Hanja/FE21 suspension, FE23 focus retention/teardown, Android physical-keyboard candidate
  surface (still out of scope per KP27). The existing candidate
  `language`/`source_kind`/`opposite` accessors are extended with a new
  source-kind string value; no existing signature changes. The deferred mixed
  pass requires append-only API addition(s) at implementation (FE15); the
  existing ABI symbol list is not changed by this design record.

## Segmentation and candidate generation

### Inputs

Candidate refresh in the Latin layer already has:

- the reliable whole-word raw key log (`l->keys`, base/shift pairs from word
  start, including keys whose text was already delivered as `client_prefix`);
  `keys_bad`/`keys_unreliable` fail closed as today;
- the active Latin layout id (`l->latin_id`) and active Hangul layout id
  (`l->hangul_id`), both resolved from layout data (FE12; no layout id branch);
- the active Latin typed reading (`candidate_typed_word`, lower-cased for
  recognition), the shared Latin recognizer (`hm_recog_latin`), the shared
  Korean recognition tables, the `recognize-rules.json` rules, and the existing
  candidate data cache;
- the existing prefix/delivered-span state (`client_prefix`) and the existing
  Latin candidate pool (completion/typo/command/compound/opposite Korean).

### Split search (bounded, data-driven, resumable cursor, off the key path)

Let `N` be the raw word-key count (`<= candidate_max_word_keys`, default 64).
The key path builds the normal same-language and opposite-language pools and
never runs the mixed split pass. When the cheap gate passes it creates an
immutable pending snapshot (request) with its own resumable cursor; a later
off-key-path worker evaluates the bounded split indices for that snapshot.
**`mixed.max_splits` counts cumulative evaluated split indices across the
snapshot's lifetime**, not accepted candidates and not only fully valid
attempts; the evaluated count increments and the cursor advances before any
layout/recognition skip.

Snapshot/cursor fields captured on the owner thread (no layer/context pointer
survives into the worker; see `## Input-latency protection`):

```
request_seq            # frontend/layer job sequence that owns this snapshot
layer_generation       # candidate layer generation at capture
N, keys[N]             # copy of raw key tokens, <= candidate_max_word_keys
latin_id, hangul_id    # copied layout ids + immutable prepared data view ref
latin_reading, prefix  # copies of typed Latin reading and delivered prefix
max_suffix_len = min(mixed.max_suffix_keys, N - 1)
max_evals      = min(mixed.max_splits, max_suffix_len)
next_suffix_len = 1            # resumable cursor: next suffix length to evaluate
evaluated_total = 0            # cumulative evaluated split indices
completed = 0                  # terminal: evaluated_total == max_evals or
                               #           next_suffix_len > max_suffix_len
cancelled = 0                  # atomic cancel flag
accumulated_candidates         # valid splits retained across calls
```

Key-path gate and worker cursor contract:

```
# key path (owner thread, hunmin_buffered_preedit_candidate_refresh):
if !autoswitch_on or !latin_layer or keys_bad or keys_unreliable: no snapshot
if mixed rules absent/malformed or recognize-ko data unavailable/not prepared:
    no snapshot (fail closed; existing pools continue; no lazy load on worker)
if N <= 0 or N > candidate_max_word_keys: no snapshot
if N < mixed.min_typed_keys: no snapshot   # initial 3; response allowance
if a worker hook is not registered: no snapshot (feature skipped)
create pending snapshot/request with fields above (generation-matched copy)
return existing (non-mixed) candidate list

# deferred worker compute (pure read-only on request + immutable data view;
# no layer/context access, no candidate-list mutation; any thread):
if cancelled: return cancelled
if completed: return completed
if legacy rules carry suppress_when_whole_recognized=true and
   (hm_recog_latin(whole_latin_reading) or hm_recog_korean(whole_korean_reading)):
    mark completed (no mixed candidates)   # compatibility only for candidate/2 data;
                                           # candidate/3 omits the field and ranks competitors
call_budget = min(mixed.deferred_max_splits_per_call,
                  max_evals - evaluated_total)   # initial 4; deterministic count
this_call = 0
while !cancelled and !completed and this_call < call_budget:
    suffix_len = next_suffix_len
    next_suffix_len += 1          # advance before skipping: skipped index is evaluated once
    evaluated_total += 1          # cumulative toward mixed.max_splits
    this_call += 1
    k = N - suffix_len            # split: prefix keys [0,k), suffix keys [k,N)
    if any prefix key not in latin layout or any suffix key not in hangul layout:
        skip this split (fail closed for that split only)
    stem_reading = replay(prefix keys, latin_id) lower-cased
    if stem length < mixed.min_stem_len: skip
    stem_info = hm_recog_latin(stem_reading)
    if !stem_info.recognized: skip
    if stem_info.source_kind not in mixed.stem_sources: skip
    particle_reading = replay(suffix keys, hangul_id)
    particle_nfc = normalize NFC; require non-empty complete modern Hangul
                    syllables only (reject incomplete jamo or non-Hangul output)
    if particle syllable length > korean.max_ending_len: skip
    row = find_particle_row(particle_nfc, mixed.particle_attachment_classes)
    # ko_end rows only; match row.allow != 0 && (row.allow & ~M) == 0;
    # exact NFC form; condition ignored; tie highest count/lowest cond/lowest allow
    if no row: skip
    candidate = stem_reading + particle_nfc   # stored ASCII + NFD Hangul
    append candidate record (text, source_kind=stem_info.source_kind,
                             stem_count, particle_count=row.count, split)
    if next_suffix_len > max_suffix_len or evaluated_total >= max_evals:
        completed = 1
if next_suffix_len > max_suffix_len or evaluated_total >= max_evals:
    completed = 1
return completed ? completed : progress
```

The cursor persists in the snapshot across deferred calls: with `max_splits=8`
and `deferred_max_splits_per_call=4`, call 1 evaluates suffix lengths 1..4
(`next_suffix_len=5`, `evaluated_total=4`), call 2 evaluates 5..8
(`next_suffix_len=9`, `evaluated_total=8`) and marks completed; it never
restarts at 1. With `max_splits=1` (or `max_evals=1`) the first evaluated index
(valid or skipped) reaches completion. With `max_suffix_len < max_splits`,
completion occurs when `next_suffix_len > max_suffix_len`. `accumulated_candidates`
from earlier calls are retained; nothing is published until the snapshot is
completed and the owner-thread FE25 precommit + commit publish succeeds; a
cancelled/stale snapshot is
discarded without publishing (partial results are never shown).

The prefix/suffix replay uses the existing layout replay mechanism
(`hunmin_ic_new` shadow on the requested layout; no state carries across the
split because the prefix is the Latin stem and the suffix starts a fresh Hangul
composition). The loop's worst case per snapshot is `max_evals` evaluated
indices: with the initial data values (`max_splits=8`, `max_suffix_keys=12`,
`N <= 64`) at most 8 indices; with the schema hard bounds (`max_splits <= 64`,
`max_suffix_keys <= 32`, `N <= 64`) at most 32. Each evaluated index does at
most one prefix replay of at most `N` keys, one suffix replay of at most
`max_suffix_keys` keys, one `hm_recog_latin(stem_reading)` call
(dictionary/command binary searches or bounded compound DP under the existing
recognition bounds) and one ending/particle row lookup (binary search over
sorted `ko_end` rows plus the contiguous exact-text range); there is no corpus
scan. One deferred invocation performs at most
`mixed.deferred_max_splits_per_call` evaluated indices and returns progress;
the worker/scheduler resumes with the same cursor only while the request is
current and uncancelled. Whole-reading recognition is not a gate for new data:
in ranked competition each interpretation is a candidate and no whole-reading
guard call is needed. An implementation may replay the prefix incrementally to
reduce work, but must preserve this semantics, the cumulative evaluated-index
bound, the per-call cursor, and the key-path invariant (`## Input-latency
protection`).

### Particle-row matching predicate, search table and tie-break

The search table is `recognize-ko.bin` section (a), the sorted ending/particle
rows (`ko_end`), never the stem/word form table of section (b) (`ko_form`).
The declared class vocabulary has fixed bit values matching the builder
constants:

| name | bit | `allow` numeric |
|---|---:|---:|
| `nominal` | 0x01 | 1 |
| `verb` | 0x02 | 2 |
| `adjective` | 0x04 | 4 |
| `adverb` | 0x08 | 8 |
| `other` | 0x10 | 16 |

`particle_attachment_classes` is a non-empty list of distinct names; its
classes OR into a non-zero mask `M`. A row matches iff `row.allow != 0` **and
`(row.allow & ~M) == 0`** — the row's assigned class set must be a **subset**
of the declared mask (not a non-empty-intersection test and not literal equality
of the whole mask) — and the row's NFC text equals the replayed particle form
exactly. Examples with the current masks:

| declared classes (M) | matching current `allow` rows | excluded |
|---|---|---|
| `["nominal"]` (1, initial) | particle rows allow=1 only | allow=6 endings, allow=9 derivational suffixes |
| `["nominal","adverb"]` (9) | allow=1 particles and allow=9 suffixes | allow=6 endings |
| `["nominal","verb","adjective"]` (7) | allow=1 particles and allow=6 endings | allow=9 suffixes |
| `["verb","adjective"]` (6) | allow=6 endings only | allow=1, allow=9 |

Thus a suffix/ending row with a nominal bit (`allow=9` or `allow=6`) does not
match the initial nominal-only declaration; it can match only when the data
explicitly declares the row's full class set. The row's condition id is
validated against the declared condition vocabulary but is **not** evaluated
against the Latin stem: Latin orthography has no Korean coda class, and the
person already typed the keys that read as the intended particle form (`은` for
`jgs`). When several matching rows share the same form, the deterministic
choice is highest `count`, then lowest condition id, then lowest `allow` mask;
that row supplies `particle_count`. The data classification contract is
preserved by the builder, doctor and fixture check: particle rows from
`kfreq-particles` are `allow=1`, verbal endings from `kfreq-endings` are
`allow=6`, derivational suffix rows from `krdict` `pos=접사` are `allow=9`;
row counts must match `meta.json` (`ko_particles=155`,
`ko_verbal_endings=521`, `ko_suffixes=149`, total `ko_endings=825` in the target
regenerated artifact), so a future builder change cannot silently make mixed
selection admit derivational or verbal ending rows.

Allowed stem sources are the shared recognizer's source kinds in
`mixed.stem_sources`: `dictionary` (`modes/en-US.json`), `command` (command
vocabulary and symbol-prefixed command forms whose source kind is `command`),
`compound` (data-declared compounds), and `user` (person-owned user dictionary).
The initial data list includes all four; allowing symbol-prefixed command forms
(`/quitjgs` -> `/quit은`) via the `command` source is the maintainer-approved
initial data decision 4, and narrowing the data list later by measurement is a
data edit, not an engine or requirement change.

### Ambiguity, multiple splits, and candidate guards

- **Multiple valid splits.** A raw run can yield more than one valid
  `stem + particle` split. Each valid split yields a candidate; results are
  deduplicated by candidate text (keeping the higher-precedence/higher-score
  record), sorted by the normal candidate score, and truncated to
  `mixed.max_candidates` before merging into the candidate vector. The shared
  sort then orders the merged list by score, frequency, edit cost and text
  exactly as today. No split is preferred by code; data weights, stem source
  precedence (`user > command > ending > compound > dictionary/lexicon > mixed
  > other` for identical-text dedupe only) and bounds decide.
- **Candidate guards.** A mixed candidate is a composition candidate, not a
  typo: `kind = completion`, `cause = none`, `first_error = -1`,
  `edit_cost = 0`, `distance0 = 0`, no
  `HUNMIN_CANDIDATE_GUARD_DIST0_FIRST_ENTRY` bit (so it is display-eligible
  under `candidate_show_exact=0`), `opposite = 0`, `language = latin`. Existing
  `candidate_guard_suppress_valid`, `candidate_min_margin_milli`, shown mapping
  (`candidate_shown_count/index`), configurable selection keys
  (`candidate_select_keys`, defaults F1/F2), and caps (`candidate_max`,
  `candidate_shown_max`) operate on the merged list unchanged. No blanket
  whole-reading guard suppresses the mixed candidate for new data; the legacy
  `suppress_when_whole_recognized` field is handled only as described in
  `## Ranking competition, collision evidence and display threshold`.
- **Integration placement.** Existing-pool generation and the synchronous
  `candidate_refresh` stay on the key path and never call the mixed pass. When
  the cheap gate matches, the key path records a pending snapshot. The deferred
  off-key-path pass produces mixed entries; on publish, generation-matched
  entries merge into the same `cand_vec` after `latin_pool_build` and **before**
  the shared delivered-prefix filter and `latin_finish_items` scoring.
  `latin_finish_items`/`latin_item_score` recognize `SRCK_MIXED` and apply the
  profile's finite `mixed_weight`/`mixed_bias` (no separate scoring or ranking
  path). Duplicate-text dedupe (higher source precedence/higher score kept) is
  applied in that shared merge before the existing opposite-Korean pool merges
  into the same vector, and all entries reach `cand_vec_finish` for the shared
  sort/truncation. A test pins merged ordering and dedupe with a mixed
  candidate competing against a same-language Latin completion, an
  opposite-language Korean candidate and a duplicate-text case, using
  `mixed_weight`/`mixed_bias` to show the shared score path.
- **Compatibility with existing pools.** The mixed pool is additive to the
  existing Latin completion/typo/command/compound and opposite-language Korean
  pools from `docs/DESIGN-AUTOSWITCH-CANDIDATES.md` §4.2; it does not replace or
  rewrite them. It uses the same list cap (`candidate_max`), shown mapping
  (`candidate_shown_count/index`), confidence formula and selection target.
  With autoswitch ON and Latin layer, absent/blocked `mixed` data adds no mixed
  entries and leaves all existing Latin/opposite candidates unchanged. With
  autoswitch OFF, none of this runs.
- **Ranking and features.** Mixed candidates are scored in the active Latin
  layer's completion profile using the existing score form
  `a*context + b*frequency + d*recent - g*edit_cost` with the profile's finite
  `mixed_weight` and `mixed_bias` (absent = 0.0) added as the source
  adjustment; `context = 0`, `recent = 0`, `edit_cost = 0` (data-declared
  neutral backoff, no personal/Korean word id), and
  `frequency = ln(1 + sqrt(stem_count * particle_count))` where `stem_count` is
  the shared Latin source count (existing token count or 1 when the source has
  no count) and `particle_count` is the selected particle row's data count.
  This is a provisional data feature, not a claimed corpus probability; the
  `frequency` feature bit is set with that value and canonical zero/clear bits
  follow the existing feature contract
  (`docs/DESIGN-AUTOSWITCH-CANDIDATES.md` §4.3). The existing
  `relative-shown-softmax-v2` confidence formula is used unchanged over the
  shown candidates. Mixed candidates have no Korean global word id and do not
  enter the personal-provider Korean-word map; they compete by the shared score
  and data weights described in `## Ranking competition, collision evidence
  and display threshold`.

## Atomic source tokens and non-combinable marker

The maintainer direction is to mark words from command-line/programming-
language sources as non-combinable rather than deleting them. Command/code
tokens are valid recognition vocabulary (`aws dms`, `opencode`, identifiers,
module names), but they are not English word-formation parts for `compound`
decomposition. They stay in `recognize-latin.bin` with a per-token marker: no
separate word list, no hardcoded token name in engine code.

**Builder assignment policy.**

- Every `recognize-latin.bin` row comes from the approved command/code sources
  (tldr titles/examples, dotfiles, Python/Rust docs, requests/flask). The builder
  computes the atomic bit (`0x04`, "non-combinable as a compound part") for
  tokens that are **not** present in the English dictionary
  `modes/en-US.json`; tokens present in en-US are not atomic and remain
  combinable by their dictionary eligibility even when also seen in a
  command/code source. User words remain combinable at runtime by their
  user-dictionary eligibility, regardless of any recognition row marker. Under
  the committed inputs the builder marked the measured 22,474 of 26,890
  `recognize-latin` rows that are absent from en-US (the 4,416 en-US-coincident
  rows stay combinable), and this is the committed `candidate/3` artifact.
  Whether all 22,474 en-US-absent command/code tokens remain or some subset is
  reviewed/deleted under a recorded policy remains for the maintainer; the
  committed artifact preserves all tokens (no deletion).
- **Builder en-US input and provenance (required for `candidate/3`).** The
  builder now requires an explicit en-US input argument
  (`--english-dict hunmin-en-us=libhunmin/data/modes/en-US.json`, with
  `logical_id=path` parsing matching the existing source arguments) and loads
  that file to build the en-US membership set (validate sorted/unique lowercase
  ASCII strings, fail closed on malformed input). The builder writes a
  `meta.source.inputs[]` entry for it: logical `source` id
  `hunmin-en-us`, input file SHA-256, `format` (the committed JSON string
  array), and `role` (`English dictionary membership for the atomic marker:
  command/code tokens absent from en-US are marked atomic; en-US-coincident
  tokens stay combinable`), with attribution/terms pointing to the existing
  `modes/en-US.json` `LICENSE.md`/`meta.json` (SCOWL/BSD terms; no new source
  or licence). The doctor verifies the entry exists with that role/format and
  logical id, its SHA-256 matches the committed `modes/en-US.json` bytes used
  by the doctor, and no machine-local path appears; fixture negative cases
  cover a missing/wrong-role entry, wrong hash and malformed dictionary. The
  input hash is therefore retrievable/reproducible from `meta.json`, not an
  unspecified "approved input hash".
- Existing source/class bits keep their meaning (`0x01` dictionary vocabulary,
  `0x02` command); the atomic bit is orthogonal. `dms` keeps its current row
  (count 8, class 1 = dictionary vocabulary; it does not carry the `0x02`
  command bit in the current data) plus the atomic bit in the new format
  (class `0x05`), and remains present in recognition data; it stays valid for
  exact recognition and prefix completion (`dm` -> `dms`) without being a
  command-class row. `opencode` keeps its command/dictionary
  row plus the atomic bit (`0x07`); `open` and `code` are en-US words and keep
  combinable classes (`0x03`). Existing engine class precedence/source kind for
  whole-token recognition is not changed by the marker.
- **Deletion policy.** No token is deleted in this revision. The only
  automatic skips are the builder's existing declared shape/length/source
  exclusions, which are counted and recorded in `meta.json` provenance. A
  future deletion requires a recorded reason and provenance policy (what
  criterion, which source, counts/exclusions, and why no legitimate use
  remains), is implemented in the builder, and regenerates the artifact; hand
  editing generated data is forbidden. Deletion is never used merely because a
  token collides with English or because it is non-combinable.

**Engine semantics for the marker (design contract).**

- The marker affects **only** whether a token may be one of the parts in the
  Latin `compound` decomposition (`latin_compound_dp`/`latin_exact_simple` part
  eligibility). A part is combinable iff it is a user-dictionary word, an exact
  en-US dictionary word (`modes/en-US.json`), or a `recognize-latin.bin` row
  that has a recognition class (`dictionary` or `command`) and **does not** carry
  the atomic bit. Precedence among eligible sources for `compound` stays as
  today.
- Whole-token exact recognition, prefix/command completion
  (`dm` -> `dms`, `/qu` -> `/quit`), symbol-prefixed forms, and the mixed
  Latin stem + Korean particle path are **not** disabled by the atomic bit.
  `dms` remains recognized for exact/prefix use (class 1 dictionary vocabulary,
  not command-class in current data) and `aws dms` remains valid vocabulary; `sample`+`dms` compound decomposition is rejected because
  `dms` is atomic. `opencode` remains recognized exactly/command and
  `open`+`code` remains a valid dictionary compound because both parts are
  en-US words. Command stems may remain eligible for the mixed path (`AWS는`)
  under the existing approved `stem_sources` list; no conflict with the atomic
  rule was found because the marker gates compound parts only. If measurement
  later finds a conflict, narrowing `stem_sources` is a data edit, not a new
  engine branch.
- Compact semantics table:

| token case | whole exact/prefix/command | compound part | mixed stem |
|---|---|---|---|
| en-US word also seen in command/code source (`open`, `code`, `aws`) | yes | yes | yes if source allowed |
| command/code token absent from en-US, atomic (`dms`, `opencode`, identifiers) | yes | **no** | yes if source allowed |
| user dictionary word | yes | yes | yes |
| token in legacy v1 `recognize-latin.bin` (no atomic bit) | yes | yes | yes |

**Format/version contract and compatibility.**

- `recognize-latin.bin` keeps magic `HMLAT001`, bumps header version from `1` to
  `2` in the next generated artifact, and keeps the per-entry layout
  (`u16 len`, ASCII token, `u32 count`, `u8 classes`). Version 2 class bits:
  `0x01 dictionary`, `0x02 command`, `0x04 atomic/non-combinable`; valid classes
  have at least one of `0x01`/`0x02` and no bits outside `0x07` (so `0x04`
  alone and unknown bits are rejected). Loader/doctor accept v1 legacy rows
  (classes `1..3`, no atomic bit) and v2 rows; new engine reads v1 as
  "no atomic tokens" (old compound behavior). Old engines/readers expect
  `HMLAT001` version 1 and reject v2 fail closed (data status becomes
  recognition-broken, not silently old behavior), so the engine/data package
  order updates them together; a rollback pairs old engine with old data. The
  earlier `candidate/2` artifact remains valid historical v1 data; the
  committed artifact on this branch is `candidate/3`.
- `recognize-rules.json` schema/version stays
  `hunmin.candidate-recognize-rules/1`; the new `mixed` fields below are
  additive optional fields and no token list is stored in rules. A rules file
  for `candidate/3` omits legacy `suppress_when_whole_recognized`; old engines
  parse the base rules but fail their legacy `mixed` parser (mixed disabled)
  when it is absent. The artifact `model_version` bumps `candidate/2` ->
  `candidate/3` so FE25 `mv`/base-model grouping separates old and new
  recognition/ranking behavior; error models/ranking/meta recognition metadata
  carry `candidate/3` equality.
- **Version/shape dispatch by declared `model_version`.** Doctor and fixture
  checks select the accepted shape from the artifact's declared
  `meta.model_version` (and each staged root's declared version), not from a
  single global expectation:
  - legacy `candidate/2`/staged `fixture/2` (and the base `fixture/1`, which
    keeps mixed absent and zero ending rows): `recognize-latin.bin` version 1,
    no atomic bit required, optional legacy `suppress_when_whole_recognized`,
    legacy five-field `method.recognition.mixed` when present, and existing
    counts (the historical `candidate/2` has `latin_entries=26890`; it has
    no `latin_atomic_entries`). Unknown/newer model versions fail closed rather
    than being guessed.
  - target `candidate/3`: `recognize-latin.bin` version 2, atomic rows/count,
    six-field `method.recognition.mixed` including `atomic_rows`, new mixed
    fields, no legacy suppression field, en-US source provenance entry; the
    committed-data fixture check requires this shape and the committed
    `candidate/3` artifact passes it. Legacy staged `fixture/2` roots remain
    accepted under their declared legacy shape; staged `fixture/3` roots
    declare their version and are validated as `candidate/3` shape.
  - Doctor/fixture negative checks: v2 row with classes `0x04` only, unknown
    bit `0x08`, zero count, unsorted/duplicate; v1/v2 header/version mismatch;
    declared-model version vs file version mismatch; atomic row that is also
    in en-US (unless a later explicit policy allows; current builder policy
    forbids); atomic count mismatch; missing/wrong en-US provenance entry/hash;
    malformed marker dictionary; legacy field non-boolean or stale presence in
    `candidate/3`. Fixture includes a v1 legacy root (compounds unchanged), a
    v2 valid root, and malformed marker/version roots that fail doctor closed.
    Builder regeneration is deterministic and regenerates the file (no hand
    edits); fixtures may stage synthetic v1/v2 rows.

## Ranking competition, collision evidence and display threshold

### Measured collision evidence

`engine-measured` on this tree (2026-12-26, read-only): parsed the committed
`recognize-ko.bin` ending rows (`allow=1` particles; `allow=6` verbal endings;
`allow=9` derivational suffixes), derived each form's canonical keystrokes on
that Hangul layout from layout data (dubeolsik reverse keymap/compose;
sin3-p2/sin3-p2-basic via the jamo-keytable/engine probe), replayed the same
keys as lowercase Latin on `us-qwerty`, and checked membership in committed
`modes/en-US.json` (118,150 forms). Counts are unique forms (rows with
different allow masks can share a form):

| layout | particle rows (`allow=1`) matching an en-US word | ending+particle+suffix rows (`allow=1,6,9`) matching an en-US word |
|---|---:|---:|
| `dubeolsik` | 17 | 58 |
| `sin3-p2` | 12 | 53 |
| `sin3-p2-basic` | 12 | 53 |

Concrete collision examples (form, keys typed on that Hangul layout, same keys
read as Latin on `us-qwerty`, in en-US):

| layout | form | keys / Latin reading |
|---|---|---|
| `sin3-p2`, `sin3-p2-basic` | `며` | `it` -> `it` |
| `sin3-p2`, `sin3-p2-basic` | `만` | `ifs` -> `ifs` |
| `sin3-p2`, `sin3-p2-basic` | `이` | `jd` -> `jd` |
| `sin3-p2`, `sin3-p2-basic` | `엔` | `jcs` -> `jcs` |
| `sin3-p2`, `sin3-p2-basic` | `게` | `kc` -> `kc` |
| `dubeolsik` | `며` | `au` -> `au` |
| `dubeolsik` | `나` | `sk` -> `sk` |
| `dubeolsik` | `에` | `dp` -> `dp` |
| `dubeolsik` | `들` | `emf` -> `emf` |
| `dubeolsik` | `든` | `ems` -> `ems` |

Most of these en-US entries are short abbreviations, not common prose words;
the count is a collision inventory, not a frequency claim. It counts
ending/particle-form key strings that are also en-US words; a whole-word false
offer needs the preceding keys to be a recognized Latin stem too, so the whole
mixed-vs-Latin collision surface is measured in the evaluation plan below, not
inferred from these suffix counts.

### Ranked competition (replaces the blanket whole-reading suppression)

The earlier design skipped the mixed pool whenever either whole reading was
recognized (`suppress_when_whole_recognized`). That decision is replaced for
new data: genuine particle/ending ↔ English collisions cannot be removed, so all
valid interpretations enter the same candidate model and compete in one ranked
list, showing the most likely first.

- **All interpretations stay candidates.** Mixed stem+particle candidates,
  recognized whole Latin readings (exact dictionary, command, compound, user),
  Latin prefix/completion/correction candidates and opposite-Korean candidates
  are in the same `cand_vec` and sorted/truncated by the shared candidate sort,
  shown mapping, caps and selection keys. No blanket whole-reading block,
  Korean or Latin, removes the mixed candidate for new data.
- **Shared ranking features and context.** Ranking uses the existing score
  form and data profiles (`docs/DESIGN-AUTOSWITCH-CANDIDATES.md` §4.3,
  `docs/DESIGN-CANDIDATE-MODEL.md` §6.1):
  `a*context + b*frequency + d*recent - g*edit_cost` plus source weights/biases
  and the mixed source adjustment. Features available without new machinery:
  - language/layer and source kind (`dictionary`, `command`, `compound`,
    `user`, `mixed`, `lexicon`, `ending`) are recorded and weighted by data;
  - exactness: a whole exact Latin reading has `distance0 = 1` / exact guard
    eligibility; compound decomposition has `compound` source weight (e.g.
    0.25) and exact dictionary/command words have their source weight/bias;
    mixed has its own data weight/bias; no per-word or per-layout branch;
  - frequency: whole Latin token count vs mixed `ln(1+sqrt(stem_count *
    particle_count))` (both existing transforms); edit cost 0 for exact/mixed;
  - context/history: M1 context (`context`) and opt-in FE25 personal provider
    (`recent`/personal frequency) apply where the candidate has a Korean word
    identity (Korean lexicon/derived candidates); Latin and mixed candidates
    have no Korean word id and therefore use the data-declared neutral
    `context=0`/`recent=0` backoff. The mixed-vs-whole competition consequently
    relies on the shared source weights, frequency/exactness and the **other**
    candidates' context/personal signals (Korean candidates), not on mixed's
    own history. Generic opt-in Latin/mixed history is future work and is not
    assumed here; no raw text/history is invented. Personal signals remain
    opt-in, counts-only and never determine validity;
  - the competition weights are calibrated in `ranking.json` data
    (`mixed_weight`, `mixed_bias`, existing source weights/weights), not code
    heuristics; the initial data values stay provisional and
    measurement-gated.
- **Exact typed-word guard.** Existing FE24 exact behavior is unchanged: the
  exact typed same-language word keeps `HUNMIN_CANDIDATE_GUARD_DIST0_FIRST_ENTRY`
  and is hidden when `candidate_show_exact=0` (default). Hiding the exact typed
  entry does not hide other interpretations: mixed and other non-exact
  candidates remain display-eligible and are ordered by the shared score. With
  `candidate_show_exact=1`, the exact typed word keeps its existing exact-first
  ordering and mixed appears in the same shown list among the other candidates.
  Nothing is auto-applied; the person chooses by the configured selection keys
  or tap.
- **Legacy `suppress_when_whole_recognized` compatibility.** The field stays
  accepted as an optional legacy boolean in
  `hunmin.candidate-recognize-rules/1` for `candidate/2` data: the updated
  engine honors `true` (old suppression) and `false` (ranked competition) when
  present, preserving old-data behavior. New committed `candidate/3` data omits
  the field; absence means ranked competition (no suppression) in the updated
  engine. Old engines require the field in their legacy mixed parser, so old
  engine + `candidate/3` rules fails closed for mixed only (and v2
  `recognize-latin.bin` fails the data gate as above). No new
  `recognize-rules.json` schema version is needed for these optional fields;
  the artifact `model_version` bump to `candidate/3` is required because the
  recognition data and ranking semantics change, and FE25 `mv`/base-model
  grouping carries it. Doctor validates the field as boolean when present and
  requires committed `candidate/3` to omit it; negative fixtures cover a
  non-boolean value and stale presence in new committed data.

### Display threshold, evaluation plan and provisional numeric targets

The existing provisional relative confidence (`cf`,
`relative-shown-softmax-v2`) is relative among shown candidates and explicitly
uncalibrated; it is display-only and is **not** used as a threshold. The
display/ranking threshold for mixed candidates is defined and measured as
follows:

- **Measured metrics (definitions fixed).** For each valid mixed candidate
  competing with whole-reading/other candidates collect engine score/margin and
  features (source kinds, exactness, frequency, context/recent when present)
  and the labeled intent/outcome:
  - `offer_acceptance` = selected mixed rows / mixed rows shown (row-level);
    report round-level selected-mixed rounds / mixed-shown rounds separately;
  - `false_offer_rate` = mixed-shown cases whose intended reading is not mixed
    / all mixed-shown cases (public labeled conflicts; device/FE25 negatives
    are `not-chosen`/`dismissed`/`retyped` reported separately);
  - `top1_precision` = top-1 shown candidate equals intended reading / rounds
    with a shown top-1;
  - calibration error `ECE` over 10 equal-frequency predicted-acceptance bins
    (predicted vs observed acceptance on held-out data).
  Every metric reports numerator/denominator and 95% Wilson interval; missing
  denominators are reported as insufficient, never as zero or success.
- **Data splits and minimum denominators.** Fit calibration (including any
  `mixed_display_min_score` floor) only on the public training split:
  document-level split of the raw public dump by document identity using the
  round-6 split seed 451 proportion 0.2 held-out (same split protocol as the
  candidate corpus; raw dump tokens before sentence filtering); evaluation uses
  the disjoint held-out documents only. Minimum denominators **per layout**
  (`sin3-p2` and `dubeolsik`; report `sin3-p2-basic` separately if measured):
  at least **200 mixed-intended tokens** and **500 English-word false-offer
  cases** on the held-out split. If fewer, the result is "insufficient
  denominator": report the counts and do not fit or enable a threshold.
  Device/personal opt-in rounds use a separate time split (first/second half of
  the same opt-in session, no pooling with public data) and require at least
  **100 shown mixed rounds** and **1,000 shown rounds** before reporting an
  acceptance/calibration estimate; no opt-in means no personal rounds.
- **Provisional numeric pass targets (proposal; the maintainer decides).**
  Before a measured floor may be enabled, the maintainer sets/confirms the
  acceptance bar; the design's proposed starting targets are, on public
  held-out: `false_offer_rate <= 5%` (95% Wilson upper bound <= 8%),
  `offer_acceptance >= 20%` (95% Wilson lower bound >= 15%),
  `top1_precision >= 75%` (95% Wilson lower bound >= 70%), and `ECE <= 0.05`.
  Device/opt-in rounds must not show a materially worse false-offer point
  estimate than the held-out public bar (report exact numbers and CI; no device
  number is claimed here). These numbers are a measurement proposal, not a
  maintainer ruling; **who decides**: the maintainer (#308/measurement ruling)
  after reviewing the agent's counts-only report with evidence grades. Until
  both the maintainer confirms the bar and the held-out fit passes,
  `mixed_display_min_score` remains **absent** (no threshold enabled) and no
  threshold claim is made.
- **Data field.** Each `(surface, layout, kind)` profile in `ranking.json` may
  carry optional finite `mixed_display_min_score` (score floor; absent means no
  extra per-source floor, the legacy default). `mixed_weight`/`mixed_bias` and
  source weights position mixed in the shared ranking; the floor suppresses
  only mixed candidates whose score is below it. Initial `candidate/3` data
  omits the floor until measured and approved (no claim of calibration); doctor
  validates presence/finite number when present and rejects non-numeric/
  non-finite values. `candidate_min_margin_milli` continues to apply to the
  whole list when configured; `candidate_shown_max`/`candidate_show_exact` and
  selection keys are unchanged.
- **What happens below threshold.** A mixed candidate below the display floor
  is not shown (omitted from the shown list after ranking/guards, before the
  `candidate_shown_max` cap consumes it); it remains valid recognition data and
  never auto-applies. No FE25 suggestion record is written for a row that was
  not shown, following the existing hidden/unshown rules; other valid
  candidates are unaffected and keep their ranking. If no mixed candidate
  passes, the existing whole-reading/other candidates display or hide exactly
  as before; selection keys never select an unshown row. A stale list from a
  previous refresh still fails choose per the existing generation/epoch rule.
- **Evaluation plan.**
  - Public conflict cases: the prior 9,180-sentence held-out file has 0
    mixed-script tokens because its sentence filter drops them; it cannot
    supply a mixed denominator and must not be reported as 0% or 100% failure.
    Use raw public dump counts/tokens (external path argument; never committed;
    `tools/modes-mixed-tokens.py` is the reference population probe) and
    public English/Korean word lists to build labeled conflicts: mixed-script
    stem+particle tokens from the raw dump are positive mixed cases; English
    words whose key run can also split into a recognized stem+particle (using
    the measured collision rows and a recognized preceding stem) are false-offer
    test cases when typed as English. Report raw token/sentence denominators,
    exclusions and the difference from sentence-level splits.
  - Device/personal opt-in rounds: count shown mixed candidates, selections,
    non-selections and retypes from opt-in FE25 records on a named device in a
    maintainer session; report per-round denominators and latencies separately;
    no raw text leaves the device, and un-opted-in/default sessions are not
    silently logged.
  - Measure both before/after threshold calibration and both candidate orderings
    (`mixed` vs whole reading) against kept/selected outcomes; calibrate only
    on the training split and report held-out generalization. Do not claim
    unmeasured acceptance or false-offer rates.

## Input-latency protection

The maintainer direction (quoted in full above) makes input latency the hard
constraint: the mixed feature may respond later (for example after 3 keys) or
not always work when worst-case timing cannot be met, but it must not delay key
input. The measured hard-user worst case (p50 0.6207–0.6837 ms > 0.5 ms) is the
evidence that the existing synchronous refresh cannot host the mixed pass
inside the key-path budget.

**Mechanism (owner-thread state, off-thread read-only compute, owner-thread
publish).**

1. **No mixed work on the key path.** Key processing and the synchronous
   `hunmin_buffered_preedit_candidate_refresh` build only the existing
   same-language/opposite-language pools. Their work is unchanged; they add
   only an O(1) eligibility gate and, when eligible, a bounded pending snapshot
   copy (generation, layout ids, raw key bytes up to the existing
   `candidate_max_word_keys`, typed Latin reading, delivered prefix, cursor
   fields from `### Split search`). No layout replay, stem recognition, Korean
   recognition, particle lookup or whole-reading check runs there. Moving the
   same synchronous cost to a later key (e.g. key 3) is explicitly not done
   because it would still block that key's input.
2. **Key-count gate defines the earliest response, not where work runs.** The
   snapshot is created only when `N >= mixed.min_typed_keys` (initial 3, data
   in `recognize-rules.json`, hard bound 1..64). Before that no mixed snapshot
   or candidate exists; after that the deferred pass may run. The key count is
   a response-latency allowance, while off-key-path execution is the input-
   latency guarantee.
3. **Ownership: layer/list/context stay owner-thread-only.** Existing engine
   candidate state, entry lists, key log, context ring and lazy data loaders
   are owned by the layer's owner thread (the same assumption as the existing
   personal-provider snapshot being the only locked off-thread exception). No
   worker thread may touch `hunmin_buffered_preedit`, `hm_cand_layer`, candidate
   entries, context/layer state, or call any lazy data loader. The only
   off-thread inputs are an immutable request snapshot and an immutable
   refcounted prepared-data view; the only owner-thread publish is the
   explicit staged prepare/FE25-precommit/commit sequence. This is why a
   single `mixed_refresh(l)` is not run on a worker:
   it would race key processing/refresh.
4. **Concrete engine API/data ownership (proposed append-only symbols; existing
   signatures unchanged):**
   - `uint64_t hunmin_buffered_preedit_candidate_list_generation(const l)` —
     returns the current valid list generation/display epoch of `l` (0 when no
     valid current list); used by versioned selection below.
   - `int hunmin_buffered_preedit_candidate_mixed_pending(const l)` — cheap
     owner-thread query: returns 1 iff `l` has a live mixed snapshot for the
     current layer generation that is queued, being computed, or completed and
     awaiting owner-thread precommit/publish commit (it returns 0 before the
     gate/min_typed_keys, after commit/abort, after cancellation/invalidation,
     after a skipped or
     completed-empty result is discarded, and for OFF/Hangul/suspended/secure
     states). It never starts work or loads data.
   - `int hunmin_buffered_preedit_candidate_mixed_request_new(const l,
     hunmin_mixed_request **out)` — owner-thread only; checks the cheap gate,
     requires candidate/recognition data already prepared (never lazily loads
     on a worker), copies bounded keys/layout ids/reading/prefix and retains a
     refcounted immutable prepared-data view (rules, ranking, recognition
     tables, layout definitions). Returns 1 with a new request owned by caller
     or 0 (no request/feature skipped). The request carries the cursor fields
     and cumulative candidate buffer from `### Split search`.
   - `int hunmin_buffered_preedit_candidate_mixed_request_compute(
     hunmin_mixed_request *req, int max_splits)` — callable on any thread;
     **pure read-only** over `req` + its immutable data view: no `l`/ctx
     pointer, no lazy load, no candidate-list mutation, no callbacks. It
     evaluates at most
     `min(max_splits, req.max_evals - req.evaluated_total)` split indices in
     the deterministic cursor order, advances `next_suffix_len` and
     `evaluated_total` before skipping, appends valid candidates to the
     request buffer, checks the atomic `cancelled` flag between split indices,
     and returns `0` cancelled, `1` progress, `2` completed. Deterministic
     count only; no wall-clock branching.
   - `void hunmin_buffered_preedit_candidate_mixed_request_cancel(
     hunmin_mixed_request *req)` — callable any thread; sets atomic cancel.
     Request has a refcount (retained/released by owner/worker/scheduler);
     memory is freed when the last ref drops. No raw pointer into `l`, ctx
     buffers or layer-owned data survives in the request.
   - `int hunmin_buffered_preedit_candidate_mixed_prepare_publish(
     hunmin_buffered_preedit *l, hunmin_mixed_request *req,
     hunmin_mixed_stage **out_staged)` — owner-thread only; succeeds only if
     `req` is completed, uncancelled, still the layer's current request,
     `req.layer_generation` and key snapshot still match `l`, and the layer is
     active Latin + autoswitch ON (not suspended/OFF/secure/Hanja/focus-
     cleared). It merges the accumulated mixed candidates with the current
     existing pools through the shared ranking/dedupe/filter/shown path and
     allocates an immutable staged list/row inputs + prospective next epoch
     **without mutating the layer, current list, generation or UI**; returns 1
     or 0 (nothing to publish/stale). All fallible allocations happen here.
   - `uint64_t hunmin_buffered_preedit_candidate_mixed_commit_publish(
     hunmin_buffered_preedit *l, hunmin_mixed_stage *staged)` — owner-thread
     only, called after any FE25 precommit below succeeds. The stage was
     validated on this owner thread and has no allocation/failure path left:
     commit atomically advances the layer generation, installs the staged list
     (`list_gen = new_generation`, installed list = new epoch), consumes the
     stage and returns the new epoch. Any fallible FE25 precommit (below) has
     already succeeded before commit; no fallible allocation/writer operation
     and no user-visible publish occurs inside commit, and if prepare or FE25
     precommit fails, commit is never called.
   - **Lazy-data/context ownership and teardown:** data preparation/refcount
     publish happens on the owner thread (`candidate_prepare`/first layer
     use); if data is not prepared, no request is created and the feature is
     skipped for that word (no worker-triggered lazy load). A request retains
     the prepared data view; layer/ctx teardown calls `cancel` and releases the
     layer reference, while an in-flight worker keeps its own request/data
     refs alive until compute returns; the worker never calls prepare/commit
     publish and never dereferences `l`. The owner thread ignores/drops later
     completion callbacks after teardown; prepare/commit publish can only run
     while the layer is alive on its owner thread. No lock guards candidate
     lists because no off-thread code touches them.
5. **Frontend scheduler hook API, teardown/cancellation and UI refresh.**
   The shared candidate frontend owns the job sequence and request lifetime; a
   host adapter supplies an off-thread worker + owner-thread post mechanism via
   an explicit hook table (proposed append-only/shared API):
   ```
   typedef struct hunmin_candidate_mixed_hooks {
     void *user;
     int  (*submit)(void *user, uint64_t job_seq, hunmin_mixed_request *req);
     void (*cancel)(void *user, uint64_t job_seq);
     int  (*post_owner)(void *user, uint64_t job_seq, hunmin_mixed_request *req);
     void (*ui_refresh)(void *user, uint64_t list_generation);
   } hunmin_candidate_mixed_hooks;
   ```
   - Shared glue creates the request and calls `submit` on the owner thread.
     Return 1 accepts it: the worker owns the scheduler request ref, calls
     `..._request_compute` with the declared per-call budget looping while
     progress until completed/cancelled, and on completion calls the shared
     bridge `hunmin_candidate_frontend_mixed_post_owner(cf, job_seq, req)` from
     the worker thread (return 2 is the inline-completion compatibility path
     where the glue invokes the hook itself). The bridge checks the registry
     under the shared lock and invokes the registered `post_owner` hook, which
     enqueues an owner-thread callback and returns 1 with ownership of the
     scheduler ref transferred to that callback (return 0 makes the worker
     release the ref and drops fail-closed). The owner callback calls
     `hunmin_candidate_frontend_mixed_complete(cf, job_seq, req)` and then
     releases the scheduler ref; the complete callback checks job sequence +
     layer generation + active state and runs the ordered precommit sequence: (1) `mixed_prepare_publish` builds the
     staged list/rows without changing the layer, and shared glue preallocates
     and fills the next `cf->view`/shown-mapping buffers from the staged rows
     (row text/detail copies, engine indices/ranks, new epoch) in scratch
     storage; any allocation failure here aborts the publish fail-closed before
     FE25 write or commit, leaving the old list/epoch/view unchanged; (2) FE25
     precommit (below) writes/replaces the pending round for those staged rows,
     or fails closed aborting the publish while the old list/epoch remains;
     (3) only after a successful FE25 precommit (or FE25 disabled)
     `mixed_commit_publish` installs the list and advances the epoch; (4) the
     owner thread swaps the preallocated view/mapping buffers into `cf->view`
     (an infallible pointer/field swap, no allocation) and invokes
     `ui_refresh`/the existing view/window notification so the adapter repaints
     on the owner thread (notification is best-effort host UI work and cannot
     fail the publish). No adapter writes engine/list state, and no worker
     calls a UI or engine-list function.
   - **Per-frontend hook implementations:** Linux fcitx5/IBus shared glue uses
     an existing worker pool/task (e.g. GTask/GThreadPool) with owner-thread
     owner-context post (`g_main_context_invoke`); TSF uses its existing
     worker/thread pool plus owner-thread post/message dispatch; Android uses
     its background executor plus main-looper `Handler.post`. The **owner event
     loop itself is never used for compute** (GLib idle/single-loop work still
     delays queued key events); if a frontend has no safe worker + owner-post
     primitive, `submit` returns 0/no hook is registered and the mixed feature
     is skipped for that word. Key input is therefore never blocked by mixed
     compute.
   - **Invalidation/cancellation:** every key (`process_key`), Backspace,
     boundary/commit, **candidate selection (`candidate_choose`/
     `candidate_choose_at`)**, `candidate_context_clear`, mode/language toggle,
     layout change, Hanja suspend, secure-field transition, explicit reset/teardown (temporary focus change parks without cancelling), option change
     affecting the model/list, layer unbind or teardown increments the shared
     `job_seq` and the layer generation, calls `cancel` on the outstanding
     request (if any), which marks the job cancelled so the worker skips queued
     compute/post and clears the owner reference. A worker stops at the
     next split-index check; `post_owner`/completion arriving later is ignored
     by job_seq/generation mismatch and its request ref is released. Teardown
     detaches, hooks are not invoked after `hunmin_candidate_frontend`
     destruction, and pending `post_owner` callbacks must be drop-safe in the
     host; the immutable data-view ref keeps shared tables alive until workers
     finish.
6. **Publish epoch, selection staleness and atomic UI mapping.** Replacing a
   shown list is an invalidation of the previous displayed indices, not an
   in-place list update. `mixed_commit_publish` advances the layer generation
   and sets a new `list_generation`/display epoch (returned by commit and
   readable through `candidate_list_generation`); engine entries/indices from
   before publish are no longer current. Frontends capture `(shown_rank,
   engine_index, list_generation)` for every displayed row and store that epoch
   with the UI mapping. Selection keys/taps/choose must use the append-only
   versioned selection API
   `int hunmin_buffered_preedit_candidate_choose_at(hunmin_buffered_preedit *l,
   int i, uint64_t expected_list_generation, hunmin_key_result *out)` (existing
   `candidate_choose(l, i)` remains for legacy callers and is insufficient for
   a list that can be published; FE24 frontends with deferred mixed migrate all
   FE24 row selection/taps to `choose_at`, and selection-key target resolution
   checks the displayed epoch against `candidate_list_generation(l)` before
   acting). **`choose_at` has the same §3.3 entry-clear contract as
   `candidate_choose`:** at entry it clears any prior pending judgement to `-1`
   even on failure; when `expected_list_generation` does not equal the current
   valid list generation, the list is invalid/suspended/stale, or `i` is not a
   current entry, it returns 0 after changing no text/list/replacement state
   and setting no new pending judgement; it never re-resolves to another row.
   On publish the owner thread stages/precommits, commits the list, rebuilds
   the view mapping, updates the epoch and repaints before processing further
   selection events; old UI elements/taps/queued selections carrying the
   pre-publish epoch fail stale (no commit, no mode change, entry clears any
   prior pending judgement to `-1`, no new pending judgement), and new rows are
   created with the new epoch. If a selection happened before publish
   (word/state changed), prepare already fails the generation check, FE25
   precommit is not attempted and no list changes.
7. **FE25 settlement on deferred publish (one round, unchanged typed log).**
   FE25 records are tied to key-event suggestion rounds; a deferred publish
   must not create a second round for the same typed word/key event. The shared
   frontend/writer contract adds an append-only session operation (C and
   Kotlin mirror; no new record field, schema version or ring layout change):
   `replace_shown_round_at_v2(session, round_handle, new_inputs, on,
   event_us)` and the single-round write path for a pre-publish empty list.
   **Ordering is FE25 precommit before engine publish, not after:**
   - The owner-thread completion callback
     (`hunmin_candidate_frontend_mixed_complete`) first calls
     `mixed_prepare_publish` to build the staged list/rows without changing the
     layer. It then attempts the FE25 precommit for the staged rows — never
     from a key event and never via `hunmin_candidate_frontend_refresh`/
     `after_feed`:
     - If FE25 is enabled and a pre-publish round exists for the same key
       event, all members must still be `pending` and unselected. Under the
       writer lock/transaction `replace_shown_round_at_v2` atomically replaces
       that pending shown set in the ring with the staged rows (same `sid`,
       same `suggestion_us`/`t`/`wt`, same typed-word hash `th` and `ew`, same
       model/layout/mode/language, new `rk` `0..on-1`, new `on`, updated
       candidate fields, `lat` = elapsed from the key-event suggestion to final
       publish) and returns the row seqs for the handle (reusing overlapping
       slots/seqs, appending fresh seqs for extra rows). The C/Kotlin
       implementation stages the complete new ring image in a sibling temp
       file under the writer lock, fsyncs it, then atomically renames it over
       the ring, so a crash leaves the old or new complete pending round, never
       a mixed/partial image. Android uses API-21+
       `android.system.Os.rename` (minSdk 24; no API-26 `java.nio.file` class reference in APK
       bytecode) and desktop JVM tests use an atomic-move reflection host path; there is no
       non-atomic fallback, and failure deletes the temp/cancels as described. If replacement returns failure,
       the lock is unavailable, or any member was selected/final/changed, the
       **publish is aborted fail-closed: staged list is discarded, engine list/
       generation/epoch and UI stay old, and no new rows are shown or
       recorded** (no published-but-unrecorded rows; old pending round stays
       as previously shown). There is no record-only post-publish fallback.
     - If FE25 is enabled and there was no pre-publish shown list/round, the
       staged rows are written once as one new pending round through the normal
       single-round writer under the same precommit step; failure aborts the
       publish the same way.
     - If FE25 is disabled/opt-in off, no writer precommit is needed.
   - On successful precommit (or FE25 disabled), `mixed_commit_publish`
     (prevalidated, no allocation/failure path) installs the staged list,
     advances the generation/epoch, then the owner thread atomically swaps the
     preallocated view/mapping buffers (no allocation/failure path; all view
     row copies were prepared before FE25 precommit) and invokes
     `ui_refresh`/window notification. The staged shown rows therefore already
     have their FE25 records before they can be displayed or selected, and the
     post-commit `cf->view` rebuild cannot fail after precommit. Crash ordering: after a successful writer
     lock replacement the ring holds one new pending round (never duplicates);
     if the process dies before engine commit/display, that pending round
     expires `unknown` by the existing rules on the next process, never
     mis-recorded `kept`. The logical round count stays one (one `sid`), no
     second suggestion round or `not-chosen`/`dismissed` twin is written, and
     ingest sees one coherent round. Old pending slots superseded by the new
     shown set are discarded as pending (not final outcomes), and the new rows
     become the only selectable seqs. `ew`/typed word are unchanged because
     publish does not mutate the typed key log or composing text; `ck=mixed`
     rows appear only when actually shown. If FE25 is disabled/opt-in off or
     the deferred result is skipped, no writer call happens. The frontend's
     opaque round handle owns the returned seqs; replacement does not advance
     ingest/round counters twice.
   - **lat semantics:** `lat` is the single FE25 computation-latency value for
     the final shown list, measured on the shared monotonic clock from the
     key-event suggestion (`suggestion_us`, unchanged `t`) to the **FE25
     precommit point** (`lat = precommit_event_us - suggestion_us`); it includes
     deferred worker compute, worker-to-owner post, owner staging/preallocation
     and FE25 precommit/replacement, and is not the synchronous key-path refresh
     latency. The subsequent infallible `mixed_commit_publish` list/epoch swap
     and preallocated `cf->view` swap (and host repaint notification) occur
     after that measured point and are **not included in `lat`**; they are
     measured separately in the publish benchmark. Key-path measurements and
     deferred `lat` are reported separately; `suggestion_us`/`t`/`wt`/`th`/`ew`
     stay tied to the key event.
   - Hash consistency: the deferred publish changes only the shown candidate
     list (never the typed key/word log, `ew`, or typed-word hash); shown or
     selected mixed text uses the same per-installation keyed source/target
     word hash path and `llay`/`lay` fields as any other Latin candidate; a
     stale, aborted or unpublished result is never hashed or recorded;
     `rk`/`on` match the actually displayed list at record time. Secure fields
     suppress display and recording as today.
8. **Worst-case limit and skip.** Snapshot work remains bounded by
   `max_splits`/`max_suffix_keys`/`N` and by the per-call compute budget; the
   key path's mixed work is zero regardless of these values. A frontend/device
   whose worker/post path or deferred budget cannot run safely drops the
   pending request/feature for that word; the feature is allowed to be absent,
   never to delay keys.

**Measurable latency targets.**

- Key-path latency with the feature enabled under the worst staged data must
  stay within `docs/DESIGN-CANDIDATE-MODEL.md` §7.1: PC p50 ≤0.5 ms, p95 ≤2 ms,
  no single key >5 ms; device p95 ≤2 ms, no single key >5 ms warm, cold first
  key ≤10 ms with `candidate_prepare` off the key path. Measure
  `process_key` + synchronous `candidate_refresh` with mixed rules/data enabled
  and the staged hard dictionary/compound/user/command roots (the prior hard
  cases are the comparison baseline), and assert the mixed split path is not
  entered. Record the exact configuration/measurement; no new corpus scan.
- Deferred compute/publish latency: measure (a) one bounded
  `request_compute` call at `deferred_max_splits_per_call` and the cumulative
  run through completion at hard `max_splits=32`, (b) worker-to-owner
  completion post delay, (c) owner-thread `mixed_prepare_publish` + FE25
  precommit (`replace_shown_round_at_v2` or single-round write) +
  `mixed_commit_publish` + preallocated swap/view refresh (measured separately
  from key processing), and (d) two distinct spans: the FE25 `lat` span from
  key-event suggestion to FE25 precommit (the measured point stored in `lat`),
  and the total suggestion-to-display span including the infallible commit/view
  swap/host notification; report both separately from key-refresh latency, on
  PC and `[device]`. These are off the key
  path and may be slower than the key targets; they must not run on an owner
  event loop that handles key events. Report measurements for PC and `[device]`
  separately; PC key-path (`final process_key + candidate_refresh`) and
  off-key-path compute/prepare/commit numbers are recorded in
  `docs/IMPLEMENTATION-456.md`, while worker-to-owner post/display and
  `[device]` numbers remain unmeasured. No claim is made that every word
  completes; a skip is valid when scheduling cannot finish.

## Data contract changes

All exact files, fields, bounds, provenance and doctor checks are recorded in
`docs/SPEC-SCHEMA.md` §Shared recognition data (2026-12-26 revision). **The
committed artifact on this branch is `candidate/3`**, regenerated
deterministically by the builder from the approved public inputs (hashes,
counts, builder command and verification in `docs/IMPLEMENTATION-456.md`). The
earlier `candidate/2` artifact remains a historical, still-valid legacy shape
accepted by doctor/fixture checks and by the updated engine fail-closed
compatibility. The initial data values below remain provisional
measurement-gated values (six-decision option A for the prior fields; new
fields are initial values gated by measurement) and are tunable by measured
data without a new requirement ruling:

| file | `candidate/3` change (implemented 2026-12-26) |
|---|---|
| `recognize-latin.bin` | Format version bump `HMLAT001` version 1 -> 2 with the same per-entry layout; classes add `0x04` atomic/non-combinable. Builder sets `0x04` on command/code tokens absent from `modes/en-US.json` (current inputs: 22,474 of 26,890 rows; en-US-coincident rows stay combinable); whole exact/prefix/command/mixed-stem eligibility is unchanged, compound-part eligibility excludes atomic rows. Loader/doctor accept v1 legacy (no atomic) and v2; v2 classes must have at least one of `0x01`/`0x02` and no bits outside `0x07`; bit `0x04` alone/unknown bits fail closed. Old engines reject v2 fail closed; package engine+data together. |
| `recognize-rules.json` | Schema string/version stay `hunmin.candidate-recognize-rules/1` and `1`. `mixed` adds `min_typed_keys` integer in [1,64] (initial 3) and `deferred_max_splits_per_call` integer in [1,64] (initial 4); existing fields `particle_attachment_classes`, `stem_sources`, `min_stem_len`, `max_splits`, `max_suffix_keys`, `max_candidates` keep their contracts. `suppress_when_whole_recognized` becomes optional legacy-only: accepted as boolean for `candidate/2` data (engine honors true/false), omitted in committed `candidate/3` (absence = ranked competition). No suppression field is written by the new builder. Doctor validates exact class vocabulary, uniqueness/non-empty lists, finite in-range integer bounds (booleans rejected), matching particle rows by the subset predicate, classification counts, legacy field boolean if present, and absence in committed `candidate/3`. |
| `recognize-ko.bin` | No format change and no new file. Builder classification stays: particle rows `allow=1`, verbal endings `allow=6`, derivational suffixes `allow=9`; doctor/fixture check requires every ending/particle row allow in {1,6,9} and counts matching `meta.json` (`ko_particles=155`, `ko_verbal_endings=521`, `ko_suffixes=149`, sum `ko_endings=825` on the current inputs). |
| `ranking.json` | Existing finite `mixed_weight`/`mixed_bias` on every profile (initial 0.0, provisional; absent defaults 0.0 for older data/readers); adds optional finite `mixed_display_min_score` per profile (absent = no extra per-source floor; initial `candidate/3` omits it until measured). Schema/version and existing `source_weights`/`source_biases` maps unchanged. Doctor rejects non-numeric/non-finite values when present; committed `candidate/3` `model_version` becomes `candidate/3`. |
| `meta.json` | Keeps existing `counts.recognition.ko_particles`/`ko_verbal_endings`/`ko_suffixes`/`ko_endings` and `latin_entries` (already 26,890 in `candidate/2`); adds integer `counts.recognition.latin_atomic_entries` (expected 22,474 under the proposed en-US-absence policy; builder-computed and doctor-checked against the file). Adds `meta.source.inputs[]` entry for the builder's explicit `hunmin-en-us` input (SHA-256, format, role, attribution pointer to `modes/en-US.json`; see `## Atomic source tokens and non-combinable marker`). Bumps `model_version` to `candidate/3`; `method.recognition.files["recognize-latin.bin"]` records schema `HMLAT001` version 2 while other recognition file versions stay; `method.recognition.mixed` gains the six-field deterministic shape described in SPEC-SCHEMA (updated `rules` + `atomic_rows` + hashes). Equality across `meta.model_version`, `ranking.json` `model_version`, every `error-*.json` `identity.model_version`, and every `method.recognition.files[*].model_version` remains required. |
| `error-*.json` | `identity.model_version` changes only to `candidate/3` via the same builder flag (`--model-version candidate/3`); schema, threshold, alphabet, classes, adjacency, rare keys and evaluation rows stay identical, hashes change because of that string. |
| `LICENSE.md` | Expected unchanged; existing `kfreq`/`krdict` attribution covers Korean rows and existing source terms cover command/code tokens. Implementation verifies byte-identical; deletion policy adds no new source. |
| layout data (`libhunmin/data/layouts/`) | Unchanged. Particle key mapping remains runtime replay over active layout data; no per-layout map stored or hand-edited. |

`model_version` consequence: the committed artifact was regenerated with the
builder's `--model-version candidate/3`; FE25 `mv`/base-model grouping separates
`candidate/2` rounds (legacy suppression/synchronous behavior) from
`candidate/3` rounds (atomic marker/ranked competition/deferred pass). Old
`candidate/1`/`candidate/2` records stay under their old model versions and are
never grouped into `candidate/3`. `candidate/2` data loaded by the updated
engine remains supported with v1 `recognize-latin` (no atomic tokens), legacy
`suppress_when_whole_recognized` honored, and default latency fields
(`min_typed_keys` absent -> 3, `deferred_max_splits_per_call` absent -> 4).
New data loaded by an old engine is not advertised as compatible: v2
`recognize-latin` version mismatch fails the data gate closed, and rules
without the legacy mixed field fail old mixed parsing closed; the engine and
data ship together, with changed hashes and old-file compatibility checks in
`docs/IMPLEMENTATION-456.md`.

Regeneration for `candidate/3` is a deterministic builder run (no hand edits)
and re-running it is **environment-bound** because the approved
kfreq/krdict/sentence/count/Latin inputs live outside the repository (the
English dictionary `modes/en-US.json` is in-tree; the builder reads it through
the explicit `--english-dict` input described in `## Atomic source tokens
and non-combinable marker`). The builder must load that explicit en-US input to
set the atomic marker, write its logical id/SHA-256/format/role/attribution
entry into `meta.source.inputs[]` (and its license pointer), preserve all
source logical ids/SHA-256 in `meta.json`, verify byte-identical unchanged files
(`lexicon.bin`, `recognize-ko.bin`, `derived-ko.bin`, the three `keys-*.bin`
indexes, `LICENSE.md`), verify the three `error-*.json` files differ only in
`identity.model_version`, and record counts, hashes, changed/unchanged files
and the builder command in `docs/IMPLEMENTATION-456.md`. Deletion of a token is
allowed only through a recorded builder/provenance policy as in `## Atomic
source tokens and non-combinable marker`; none is planned in this revision.

## Candidate metadata, FE25 and replacement span

Map the mixed candidate onto the existing candidate entry and API surface
without a new ABI symbol:

| property | value / mechanism |
|---|---|
| text | canonical lower-case Latin stem (as recognition returns it) + Hangul particle in the engine's NFD commitment normal form. `candidate_text` returns that representation; the existing frontend `hunmin_text_precompose` display/commit paths compose the Hangul suffix while leaving the Latin prefix unchanged (`sample은`). |
| `language` | `"latin"` (the active composing-layer language; this is what keeps selection in the current mode, consistent with the approved FE25 `cl` convention). |
| `source_kind` | `"mixed"` (new closed value; `candidate_source_kind` returns it; existing values unchanged). |
| `opposite` | `0` (not an opposite-language candidate; active language equals layer language). |
| `kind` / `cause` / `first_error` | `completion` / `none` / `-1`; `ed=0`, `ew=0` completion metadata as FE25 requires. |
| guard | `0` (no `DIST0_FIRST_ENTRY`; display-eligible by default); `distance0=0`. |
| features / score | `frequency=ln(1+sqrt(stem_count*particle_count))` (bit set), `context=0`, `recent=0`, `edit_cost=0`, profile `mixed_weight`/`mixed_bias`; confidence uses unchanged `relative-shown-softmax-v2`. |
| identity | virtual candidate identity `(language=latin, source=mixed, text hash/bytes)`, no Korean global word id, no personal-provider word map entry. |
| context ring | not inserted (Latin layer; existing `hm_cand_on_choose_done` adds only in Hangul layer; mixed chosen text is also not Korean context). |

**Replacement span and delivery.** In the Latin layer, the layer holds the
whole Latin composing word in word-unit/native delivery and `client_prefix` may
hold delivered characters under TSF interim/partial delivery. The existing
UTF-8 code-point prefix rule filters candidates that do not begin with the
delivered prefix and, on choose, returns only the remainder after that prefix
(plus the FE24 2026-12-27 one-ASCII-space delivery suffix, #514); it is applied
unchanged to the mixed text (the mixed text starts with the Latin stem). The
tests must pin both boundary cases:

- delivered prefix `sample` (first six keys already in the client, remainder
  keys `jgs` still held): candidate `sample은` is eligible; choosing it returns
  the suffix `은` (engine NFD; frontend precomposes to `은`) plus the trailing
  ASCII space and commits only that remainder, so the client's delivered
  `sample` survives unchanged and the resulting text is `sample은 `;
- delivered prefix `samplej` (seven keys already delivered): candidate
  `sample은` does not start with `samplej`, so it is filtered out at refresh
  (not shown; `candidate_choose` returns 0 if selected from a stale list) and no
  delivered text is rewritten; with no replaceable layer-held span no mixed
  candidate is shown.

Choosing a mixed candidate with no delivered prefix commits the whole
`sample은` plus one ASCII space once. In all cases the candidate's `language` equals the active Latin
layer, so `candidate_choose` clears state, adds nothing to the Korean context
ring, sets no pending judgement, and the frontend's existing delivery/precompose
path commits the text in the current mode (FE5/FE18/FE23 unchanged).

**FE25 representation (maintainer-approved: additive v2 and the `cl` convention
— decisions 1 and 2).** Record v2 and the ring layout stay unchanged; the only
schema extension is the closed `ck` source-kind value `mixed` (FE25 2026-12-26
amendment, ruled 2026-12-26). The additive-v2 option was approved over a v3
bump; old v2 readers reject unknown `ck=mixed` fail closed. `cl` is the
candidate language for the existing mode-switch/opposite rule
(`co == (cl != mode ? 1 : 0)`); for mixed candidates it is the active
composing-layer language `latin`, while `ck=mixed` is the mixed-script marker;
there is no third `cl` language value and the existing `co`/`mc` matrix
(including valid `oc=unknown` and unrelated `oc=mode-switched` rows) is
unchanged.

Required mixed-record field correlations, enforced identically by all
validators/ingest/readers:

- `ck=mixed` requires `mode=latin`, `cl=latin`, `co=0`, `ok=completion`,
  `cause=none`, `eu=none`, `ei=255`, `ep=none`, `ew=0`, `ed=0`; the normal
  confidence (`cf`/`cv` = `relative-shown-softmax-v2`), shown-rank/count
  (`rk`/`on`), layout (`lay`/`llay`) and hashing rules apply.
- For `mc`/`oc`, the identical rule in FE25 and DESIGN-SUGGESTION-RECORD
  applies: `oc=kept`, `pending`, `not-chosen`, `not-shown`, `dismissed`,
  `retyped` and `backspace-undone` require `mc=none`; `oc=unknown` allows
  `mc=none` or `mc=unknown` (never `mc=hangul`/`latin`); `oc=mode-switched`
  keeps the existing `mc=hangul`/`latin`/`unknown` matrix only for an unrelated
  mode change before settlement and is never caused by choosing the mixed
  candidate. Thus `mc=unknown` is allowed only on `oc=unknown` or
  `oc=mode-switched`.
- Reject any record with `ck=mixed` and contradictory values, including
  `mode=hangul`, `cl=hangul`, `co=1`, `ok=typo`, a non-canonical completion
  metadata field, `mc=hangul`/`mc=latin` on any outcome other than the
  unrelated `oc=mode-switched` matrix case, or `mc=unknown` on an outcome
  other than `oc=unknown` or `oc=mode-switched`. The C, Kotlin and Python
  validators, writers and readers all reject such records fail closed rather
  than misreading them.

**Implemented in the earlier candidate/2 series (historical record; this
revision changes no FE25 schema/allowlist/source-kind value).** The items below
were completed in the previous #339 implementation and recorded in
`docs/IMPLEMENTATION-456.md`; they are listed as the existing contract, not as
future work. The new deferred-publish writer operation
(`replace_shown_round_at_v2`) and versioned selection API are the only new
additions in this revision (contract in `## Input-latency protection`):

- `tools/suggestion_schema.py`: add `"mixed"` to `CANDIDATE_KINDS` (drives
  `ck` validation and report dimensions), update report/meta allowlists and
  `by_candidate_kind` handling, add mixed invariant checks and positive/negative
  vectors.
- `frontends/common/suggestion/suggestion_schema.c`: add `"mixed"` to
  `CK_VALUES`; extend v2 validation (`suggestion_validate_record_v2`/parse/
  render) with the mixed correlations above.
- `libhunmin/src/suggestion_ingest.c`: add `"mixed"` to `INGEST_CK`; extend v2
  ingest validation (`validate_one_final_v2`/round validation) with the mixed
  correlations.
- Kotlin `frontends/android/app/src/suggestionRecord/java/org/hunmin/ime/SuggestionRecordWriter.kt`:
  add `"mixed"` to `CK_VALUES`; add the mixed correlation/invariant validation
  so inconsistent records are rejected.
- Kotlin `frontends/android/app/src/suggestionRecord/java/org/hunmin/ime/SuggestionMapping.kt`:
  update the source-kind allowlist/validation so `mixed` is accepted and mapped
  with `cl=latin`, `co=0`, `mc=none`, canonical completion metadata; keep the
  existing unknown-source-kind skip/drop-round fail-closed behavior for old
  mappings.
- **HARD implementation gate before code/ABI acceptance (satisfied in implementation):**
  the `libhunmin/include/hunmin.h` comment above
  `hunmin_buffered_preedit_candidate_source_kind` now includes `mixed` (mixed
  Latin stem + Korean particle candidate, FE25 2026-12-26 convention), and
  the source-kind/diagnostic comments plus `symbols.txt`/`symbols-suggestion.txt`
  were checked with no ABI symbol change; recorded in
  `docs/IMPLEMENTATION-456.md`. The C/Kotlin/Python allowlists, validators and
  vectors were updated in the same implementation series.
- Shared schema fixture and vectors (`tests/suggestion/vector.json` and the C/
  Kotlin/Python record tests), plus `docs/SPEC-FRONTEND.md` §FE24/§FE25,
  `docs/DESIGN-SUGGESTION-RECORD.md` Issue #482 extension,
  `docs/DESIGN-AUTOSWITCH-CANDIDATES.md` §4.1/§6.1 and this design record.

**Old/new reader and writer behavior, package ordering.** Old C/Kotlin/Python
validators and readers have a closed `ck` allowlist without `mixed`: they reject
unknown `ck=mixed` fail closed (record validation failure, drop/skip the
mixed round or slot, never misread it as another source kind). Old FE25 writers
cannot emit `ck=mixed`; old `SuggestionMapping` skips an unknown source kind
with its existing "skip round" diagnostic. Frontends still present mixed
candidates from a new engine/data because candidate display/presentation uses
the shown candidate text and does not branch on source kind; selecting one
commits the mixed text without a mode change because the engine returns
language `latin`, opposite `0`, and no pending judgement. Only the deferred
scheduling hook (off-key-path API call) and FE25 recording of mixed rows require
updated frontend/shared code.

Recommended release/package order with `candidate/3`: **engine and candidate
data ship together** (same release/package), because `recognize-latin.bin`
version 2 is rejected fail closed by old engines (their data gate reports
recognition broken; old parser also rejects `recognize-rules.json` without the
legacy field for mixed). The updated engine still accepts `candidate/2` v1 data
with legacy field/defaults during a data-lag window. Frontend FE25 allowlists
and the deferred scheduling hook ship with the engine (or a frontend upgrade
ahead of engine/data degrades only mixed recording/scheduling fail closed, not
existing display/commit). New engine/new data writes `candidate/3` in `mv`;
`candidate/1` and `candidate/2` records remain valid and keep their own
base-model grouping.

## ReqMode8 interaction and mode-switch rules

- **No formula amendment, candidate-only.** ReqMode8's boundary formula
  (`english_valid`/`hangul_valid` from whole-reading recognition) is unchanged.
  A mixed split is not a reading passed to that formula; `samplejgs` is not
  converted at a boundary and is not automatically delivered as `sample은`.
  `docs/SPEC-MODES.md` §ReqMode8 carries only the pointer to the FE24 amendment;
  the requirement text has one home in FE24. The maintainer approved
  candidate-only boundary handling on 2026-12-26 (decision 5, option A): the
  boundary keeps the existing one-sided switch, no-silent-replacement and
  ReqMode10 guarantees, and no boundary-time mixed-delivery path or ReqMode8
  amendment is introduced.
- **Boundary and selection ordering.** When a boundary key arrives while the
  mixed candidate is showing, the normal boundary path commits the typed word
  per ReqMode8/current mode and clears the candidate list; a boundary key never
  selects a candidate. Selection keys/tap follow the existing FE24 selected
  path: choose (returns mixed commit text and no pending judgement) -> deliver
  -> FE25 kept settlement with `mc=none`; no mode switch, no `take_judgement`
  value, and the next key uses the same Latin mode (ReqMode10 is not triggered).
  Backspace makes the key log unreliable and suppresses the candidate as today;
  stale/suspended/Hanja states follow existing FE24 behavior.
- **Guards unchanged.** ReqMode9 (three-key guard for automatic switching),
  ReqMode10 (non-retroactivity), ReqMode13 (one engine-owned ON state and data
  gate) and ReqMode14 (OFF identity) are untouched. The mixed pool is gated by
  autoswitch ON in the Latin layer exactly as the rest of the Latin candidate
  layer; missing/malformed `mixed` rules do not turn autoswitch off, only the
  mixed offer fails closed. If a person chooses a mixed candidate, the typed
  Latin text is replaced only by that explicit choice; declining leaves it.

## Frontend presentation and security

The shared candidate front end and delivery paths already consume candidate
text/source/language/opposite and the engine's shown mapping; the mixed
candidate adds no new UI surface or per-frontend logic:

- **Common presentation (fcitx5, IBus, TSF shared glue):** the candidate text
  is precomposed by the existing frontend precompose helper, so `sample은`
  renders in the existing candidate lists/windows; `source_kind="mixed"` and the
  completion kind cause no special frontend branch (display does not branch on
  source kind, so old frontends also show it). Selection via the configured FE24
  keys (default F1/F2 for displayed ranks 0/1, tap/click) calls
  `candidate_choose`, delivers the mixed text through the existing
  commit/precompose path, records FE25 with the v2 `mixed` mapping when the
  frontend allows it, and leaves mode/layout unchanged. No mode-switch toast or
  toggle path is invoked because the engine returns no pending judgement.
- **TSF:** the existing ON candidate path (data present/prepared) displays the
  mixed row in the existing suggestion window; `ChooseSuggestion` and the
  accepted/queued/interim paths use `candidate_choose` and deliver the mixed
  text with the existing span rules; the OFF English passthrough remains
  untouched and no mixed candidate/FE25 exists with autoswitch OFF.
- **Android:** the on-screen keypad's shared candidate strip on the English
  TEXT page with autoswitch ON displays and taps the mixed candidate; tap
  commits the mixed text and stays on the English page (no language toggle, no
  toast); `CandidateSurface`/`SuggestionMapping` carry the `mixed` source-kind
  string and v2 record fields after the allowlist update above; the
  physical-keyboard candidate surface and hardware selection keys remain out of
  scope (KP27); secure/PASSWORD/RAW and `!hintForcedEnglish` suppression remain
  in the existing candidate active/refresh/choose paths; OFF English page
  remains unchanged.
- **Security and disabled paths:** secure fields suppress candidate display,
  mixed generation/choose and FE25 recording exactly as for other candidates;
  Hanja/FE21 suspends/hides and resumes; FE23 temporary focus changes preserve and republish, explicit teardown settles/clears; data
  absent/broken disables only the mixed offer; autoswitch OFF disables the
  entire Latin candidate path (ReqMode5/14 unchanged); no new config row,
  asset, user-word write or raw-text storage is added. `FE11` ownership and the
  existing `check-frontend-invariants.py` checks apply; adapter changes are
  limited to the candidate frontend/shared mapping/tests, not script/word
  logic.

## Tests, fixtures, measurements and budget

The tests, builder and data for this revision are implemented and recorded in
`docs/IMPLEMENTATION-456.md` (including post-teardown guard, worker cancel +
teardown, production frontend hooks, Android owner/FE25 precommit, TSF deferred
flow and measurement results); existing targets are extended rather than new
ctest ids registered where possible, so the per-test time budget impact is
only added cases inside existing binaries.
Run `tools/ci-time-budget.sh build` before and after extending tests on a
configured build tree and record deltas. The design phase runs only docs checks
(`tools/docs-lint.py`, `tools/wiki-lint.py`, `tools/req-map-check.py`) and no
build/test measurement; commands below are the implementation plan.

**Engine/unit (`engine-candidate-model` — extend `candidate-model-test.cpp`):**

- Required mixed cases: `samplejgs` in the Latin layer on `sin3-p2-basic` and
  `sin3-p2` (layout pair with `us-qwerty`) yields a candidate whose precomposed
  text is `sample은`, `source_kind=="mixed"`, `language=="latin"`,
  `opposite==0`, `kind=="completion"`, `cause=="none"`, no `DIST0` guard; on
  `dubeolsik`, raw `sampledms` yields `sample은` (`dms` keys read `은`), while
  `sample`+`dms` **compound recognition is rejected** because `dms` is atomic.
  Do not use `sampledms` as a whole-recognized Latin compound guard case: that
  old premise disappears with the atomic marker. Verify with a staged layout
  test that altering a scratch layout's key row changes the split
  (layout-derived keys, no hardcoded map).
- Atomic/non-combinable marker cases:
  - `sample`+`dms` is not recognized as a Latin `compound` (compound DP rejects
    the atomic part); `dms` exact recognition and `dm` -> `dms` prefix
    completion still work (class 1 dictionary vocabulary, no command bit in
    current data); `aws dms` tokens remain recognized/unchanged (`aws` en-US
    word + `dms` command/code-sourced dictionary token).
  - `opencode` exact/command recognition remains and `open`+`code` dictionary
    compound remains recognized (both en-US words, no atomic bit); a token
    present in `modes/en-US.json` and also seen in a tldr/command source is not
    marked atomic and remains combinable.
  - `AWS는` (and command-stem mixed cases) remain available as mixed candidates
    under the approved `stem_sources`; atomic bits do not remove mixed-stem
    eligibility. A v1 legacy root (no atomic bits) keeps old compound behavior;
    a v2 root excludes marked parts; an atomic part with a user dictionary
    match still combines via user eligibility.
  - Doctor/fixture negative cases below cover malformed marker/version.
- Exact particle predicate/search-table cases (unchanged from prior contract):
  `가` rows allow=1/6/9 with initial `["nominal"]` selects only allow=1; a
  staged fixture with only allow=9 (or only allow=6) yields no mixed candidate;
  `["nominal","adverb"]` matches allow=1 and allow=9; `["nominal","verb",
  "adjective"]` matches allow=1 and allow=6; `ko_form` entries are never
  selected; highest-count/lowest-condition/lowest-allow tie-break.
- `max_splits`/deferred cursor cases: stage a run where the first suffix-length
  index is skipped/fails and a later one is valid; with `max_splits=1` no
  mixed candidate is produced (skipped index counts), with `max_splits=2` the
  later split is evaluated and produced once within the deferred budget. Pin
  the resumable cursor explicitly: `max_splits=8`,
  `deferred_max_splits_per_call=4` evaluates suffix lengths 1..4 on call 1 and
  5..8 on call 2 (`next_suffix_len=5` then 9, `evaluated_total=4` then 8,
  completed after call 2) — never restarting at 1; `max_splits=1` completes
  after the first evaluated index; a skipped first index with `max_splits=2`
  still advances the cursor and evaluates index 2; `max_suffix_len <
  max_splits` completes at `next_suffix_len > max_suffix_len`; partial
  candidates from call 1 are retained and only published after successful
  FE25 precommit + `mixed_commit_publish`; cancelled/stale calls publish
  nothing. Verify `mixed_pending` is 1 while a snapshot is live
  (queued/computing/completed-uncommitted), 0 before gate/
  `min_typed_keys`, after commit/abort, after cancel/invalidation and after a
  skipped/completed-empty discard; hard bounds (`max_suffix_keys`,
  `min_stem_len`, `max_candidates`) truncate as declared.
- Ranking/competition tests (new data): no blanket whole-reading suppression —
  with both a valid whole Latin reading (exact/compound/dictionary) and a valid
  mixed split, both entries are present in the candidate vector and ranked by
  the shared score (`mixed_weight`/`mixed_bias`/source weights move the order);
  with `show_exact=0` the exact typed word is hidden but the mixed candidate
  remains eligible/ordered; with `show_exact=1` exact keeps its existing
  exact-first order and mixed remains in the shown list; legacy
  `suppress_when_whole_recognized=true` retains old suppression while `false`
  and absence (new data) rank both interpretations. `mixed_display_min_score`
  above `mixed` score omits mixed from shown list (no suggestion row), below
  retains it, and other candidates are unaffected; invalid threshold fails
  closed for mixed display only. Multiple splits dedupe/truncation and merged
  order with Latin completion/opposite Korean/duplicate text still pass.
- Latency/off-key-path/ownership tests: with staged hard N=64 data and a valid
  mixed candidate, synchronous `candidate_refresh` on a key never evaluates the
  mixed split (no mixed entry/pending snapshot, no layout replay/extra
  recognition), and key-path cost matches the no-mixed baseline; before
  `min_typed_keys=3` no snapshot/mixed exists; at/after 3 keys `mixed_pending`
  is 1; a synthetic worker-thread test asserts `request_compute` touches only
  the request/immutable data view (no layer/list/context mutation or lazy
  load) and `request_new`/`mixed_prepare_publish`/`mixed_commit_publish` are
  owner-thread only; `mixed_prepare_publish` builds a staged list without
  mutating layer/list/epoch and `mixed_commit_publish` installs it only after
  the ordered precommit checks; prepare publishes only when job/request
  sequence, layer generation, key snapshot, active Latin/autoswitch and not
  suspended/secure/Hanja/focus state all match; cancellation at any split
  boundary stops progress and stale/post-teardown completion produces no
  publish/UI update; teardown cancels and drops refs with no use-after-free;
  when no worker hook is registered, `submit` is skipped, mixed is absent and
  all other candidates/key handling are unchanged.
  Publish advances the layer/list generation and returns the new epoch; a
  pre-publish `(engine_index, list_generation)` pair/tap fed to
  `candidate_choose_at` returns 0 even if the old index is in bounds in the
  new list, **clearing any prior pending judgement at entry to `-1` (same
  §3.3/M6 rule as `candidate_choose`), changing no text/list and setting no
  new pending judgement**; pre-publish selection keys/target and queued
  TSF/Android taps fail stale, while post-refresh mapping with the new epoch
  selects only its own row; `candidate_choose_at` on stale/out-of-range/
  version-mismatch/invalid list follows the same entry-clear contract. FE25
  tests pin the precommit-before-publish sequence: a pending round is replaced
  (`replace_shown_round_at_v2`) or a pre-publish-empty new round written once
  **before** `mixed_commit_publish`; any replacement/write failure (lock,
  selected/final/changed round) aborts fail-closed with the old list/epoch
  unchanged and no new rows displayed or unrecorded; success gives same
  `sid`/typed hash/`ew`, crash-safe old-or-new pending round, one round per key
  event, no duplicate ingest/not-chosen/dismissed twin, and rows visible only
  after precommit succeeded.
  The ABI test list adds only proposed append-only symbols at implementation
  (no existing signature change).
- Other negative/bounds: unknown Latin stem, suffix not on Hangul layout key
  map, incomplete jamo suffix, absent/malformed `mixed` rules (existing
  candidates still work), older data without `mixed`/ranking mixed fields
  (disabled/default 0; legacy v1/v2 compatibility as above), missing
  `recognize-ko.bin` fail-closed; no hardcoded word/particle/marker list check
  through staged custom rules/recognition data where the particle form/class
  or atomic row changes and behavior follows the data.
- Selection and replacement span: full-word choose returns precomposed
  `sample은`, `take_judgement()==-1`, layer language stays Latin, context ring
  has no inserted mixed word, next key still Latin; boundary without selection
  does not auto-convert `samplejgs` to `sample은`; autoswitch OFF produces no
  mixed candidate and keeps ReqMode5/ReqMode14 identity; delivered prefix
  `sample` -> candidate eligible and choose returns suffix `은` with delivered
  `sample` surviving (result `sample은`); delivered prefix `samplej` ->
  candidate filtered out (not shown; stale choose returns 0; no delivered text
  rewrite); deferred publish with delivered prefix respects the same filter.

**Data/doctor/fixtures:**

- Real checks after implementation: `schema-contract`
  (`PYTHONUTF8=1 python3 tools/doctor.py libhunmin/data`) and
  `candidate-fixture-check` (`PYTHONUTF8=1 python3 tools/candidate-fixture-check.py`;
  it invokes `tools/candidate-eval.py --selfcheck`), with doctor/fixture
  extensions for: `mixed` rules schema/classes/sources/bounds, new latency
  bounds, legacy boolean if present and absence for declared `candidate/3`;
  `ranking` mixed weights/threshold numeric/finite; `meta` counts (including
  existing `latin_entries` and new `latin_atomic_entries`), `meta.source.inputs`
  en-US provenance entry (logical id, SHA-256 matching the committed
  `modes/en-US.json`, format, role, attribution pointer, no machine path),
  `method.recognition.mixed`, `recognize-latin.bin` schema version 2 for
  declared `candidate/3`, and `model_version` equality; `recognize-ko.bin`
  allow classification; `recognize-latin.bin` v2 class bits and en-US
  consistency for atomic rows. Doctor/fixture dispatch the expected shape by
  declared `meta.model_version` (legacy `candidate/2`/`fixture/2` and base
  `fixture/1` accepted with v1/legacy shape; committed `candidate/3` required
  once regenerated;
  `fixture/3` staged root validated as new shape; unknown/newer fails closed).
  Add negative fixture cases for malformed/missing mixed rules,
  unknown/duplicate/empty classes/sources, out-of-range/non-integer bounds,
  non-boolean legacy flag/stale presence in `candidate/3`,
  non-finite/non-numeric mixed weights/threshold, meta/ranking/error/file
  `model_version` mismatches, mixed rules with no matching particle rows,
  unexpected ending allow masks, meta count mismatches, plus marker negatives:
  v2 classes `0x04` alone, unknown bit `0x08`, bad header version,
  declared-model/file version mismatch, row marked atomic while present in
  en-US, missing/mismatched atomic count, missing/wrong-role/wrong-hash en-US
  provenance entry, malformed dictionary, and v1/v2 legacy compatibility roots. `candidate-eval.py
  --selfcheck` remains the evaluation-tool selfcheck; **the builder currently
  has no `--selfcheck` CLI**. Do not claim one exists; either add an explicit
  builder selfcheck as an implementation deliverable or verify deterministic
  rebuild by re-running the builder with the same external approved inputs
  (hashes in `meta.json`) and comparing bytes/hashes; that rebuild is
  environment-bound.
- **Synthetic fixture layout (base fixture stays mixed-absent; mixed only in
  staged roots).** The committed base fixture
  `libhunmin/tests/fixtures/candidate/` keeps `recognize-ko.bin` with 0 forms
  and 0 ending rows, `meta.counts.recognition.ko_endings=0` (no
  `ko_particles`/`ko_verbal_endings`/`method.recognition.mixed`),
  `recognize-rules.json` without `mixed`, `ranking.json` without
  `mixed_weight`/`mixed_bias`/`mixed_display_min_score`, and
  `model_version="fixture/1"` as before; existing base-fixture candidate tests
  remain unchanged. Staged mixed roots:
  - a legacy `candidate/2`-like root (v1 `recognize-latin`, `mixed` with
    `suppress_when_whole_recognized=true/false`, no new latency fields) to pin
    old-data compatibility (suppression honored true; ranked false; default
    latency fields 3/4);
  - a new valid root with v2 `recognize-latin` rows (en-US word non-atomic;
    command/code token absent from en-US atomic), `mixed` with
    `min_typed_keys`/`deferred_max_splits_per_call`, no legacy suppression
    field, `mixed_display_min_score` optional, model `fixture/3` across meta/
    ranking/error/recognition metadata;
  - multi-class/row-kind roots and negative doctor roots (a) rules with no
    matching particle rows, (b) unexpected ending allow masks, (c) malformed
    mixed rules/bounds/weights/threshold/legacy flag, metadata mismatches, and
    (d) malformed marker/version/atomic counts/en-US-atomic contradiction.
    Fixture doctor/eval selfcheck stays green on base fixture and valid staged
    roots.

**FE25/schema (`suggestion-record-vector`, `suggestion-record-selfcheck`,
Android unit tests):**

- Positive `ck=mixed` vectors for C/Kotlin/Python writers/validators/readers
  (`mode=latin`, `cl=latin`, `co=0`, `ck=mixed`, `mc=none` on kept/pending/
  non-switch outcomes, `oc=unknown` with accepted `mc=none` and `mc=unknown`,
  `oc=mode-switched` with accepted `mc=unknown`, `mc=hangul` and `mc=latin`
  for the unrelated-mode-switch matrix, completion fields,
  `by_candidate_kind.mixed` count-only report); negative vectors rejecting
  inconsistent mixed records and old-v2-allowlist fail-closed behavior. Keep
  ring schema/record version, privacy/no-raw-text/opt-out checks green; add
  deferred-publish tests asserting records only for actually shown rows and
  including the precommit-before-publish order (replacement failure aborts the
  publish with old list/records unchanged; no row displayed unrecorded), atomic
  single-round replacement (`replace_shown_round_at_v2`) under same `sid`/
  typed hash/`ew`, no duplicate round/ingest, lock/transaction crash safety,
  stale/selected-round rejection, `lat` recorded once from suggestion to
  publish precommit, and unchanged schema fields/ring version; `SuggestionMappingTest`/`CandidateSurfaceTest` cover Android
  source-kind mapping, unknown-source skip for old mapping, record fields, and
  Android epoch-stale taps after deferred publish.

**Frontend shared paths:**

- `candidate-frontend` (Linux shared glue + fcitx5/IBus through `engine-d2-ui`,
  `engine-d1-ibus`, `engine-d2-ibus-ui`): mixed row shows precomposed
  `sample은`, configured selection/tap commits mixed text with no mode change,
  FE25 `ck=mixed`/`mc=none`, secure/OFF paths suppress, delivered-prefix cases,
  worker-compute + owner-post scheduler hook (`hunmin_candidate_mixed_hooks`)
  publishes without running on the GLib owner loop, atomic view/epoch refresh
  invalidates pre-publish taps, cancellation on key/boundary/teardown and
  no-worker skip; Linux tiers remain environment-bound to the paired Linux
  environments on this host (`Bonkeun-Desktop`/`lancolga-remote`), not measured
  here.
- `tsf-test`: ON candidate window shows/selects mixed through the normal shared
  path, accepted/queued/interim deliver mixed without mode switch (including
  delivered prefix cases), OFF passthrough identity, data-absent path, secure
  suppression, owner-post worker completion/job-seq generation check, queued
  selection with stale pre-publish epoch fails, single FE25 round replacement;
  live installed TSF trial `[person]` remains environment-bound.
- `engine-android-e1` (unit JNI/candidate surface) covers shared strip
  presentation, tap commit/no mode change, source kind/record mapping, secure/
  PASSWORD/RAW/`!hintForcedEnglish` and autoswitch ON/OFF gates, background
  executor + main-thread completion/epoch check, stale chip tap after publish
  fails; emulator (`engine-android-e2e`) and physical-device rounds remain
  `[AVD]`/`[device]` environment-bound.

**Measurements, latency, budget and evaluation plan:**

- Reproduce the required cases and count coverage/false offers on public
  held-out conflicts as specified in `## Ranking competition, collision
  evidence and display threshold` (raw public dump counts/tokens as external
  paths; the 9,180-sentence held-out file has 0 mixed-script tokens and no
  mixed denominator; fixed acceptance cases for positive evidence; no raw
  corpus committed). Report evidence grades on issue #339. **Read-only
  reproduction tool (future implementation, not added here):** a committed
  deterministic script (proposed `tools/mixed-evidence.py`, arguments `--data
  libhunmin/data` and optional `--tldr <tar.gz>`; never writes/stages repo
  data) that recalculates and prints/JSON-emits `latin_entries` (26,890),
  `latin_atomic_entries`/not-in-en-US (22,474), en-US-coincident count (4,416),
  `dms` row fields and en-US membership, optional tldr `aws-dms.md` example-line
  count (8) and `sampledms`/`sample dms` hits (0), and the ending-row collision
  counts (17/12/12 and 58/53/53 unique forms) by replaying ending forms through
  layout data/engine built during the check; add a synthetic fixture/selftest
  for the parser/keystroke derivation and report the exact script revision on
  issue #339. Without `--tldr` it reports only committed-data counts (no
  network, no downloaded data).
- Latency targets to cite and measure: `docs/DESIGN-CANDIDATE-MODEL.md` §7.1
  PC targets **p50 ≤0.5 ms, p95 ≤2 ms per key refresh with no single key
  >5 ms**; device targets **p95 ≤2 ms per key refresh, no single key >5 ms
  warm**, cold first-key **≤10 ms** with `candidate_prepare` off the key path;
  `docs/DESIGN-AUTOSWITCH-CANDIDATES.md` §2.6/§7 also record PC p50/p95 targets
  and pending device numbers. Measure the key path with mixed rules/data
  enabled under staged worst-case N=64 dictionary/compound/user/command roots
  and assert zero mixed split work; measure deferred `request_compute` per
  call at `deferred_max_splits_per_call` and cumulative hard `max_splits=32`,
  worker-to-owner post, owner-thread prepare + FE25 precommit + commit +
  atomic view rebuild, and total suggestion-to-publish delay separately; the prior run
  measured hard-user refresh p50 0.6207–0.6837 ms >0.5 ms (p95 0.6502, max
  2.0264) and is the evidence for the off-key-path rule. No new corpus scan or
  unbounded work is allowed; measure PC and `[device]` separately and do not
  claim unmeasured passes. Run `tools/ci-time-budget.sh build` before and after
  extending tests and keep `ctest --test-dir build -j16 -LE slow` green at
  implementation; the design phase runs only docs checks.
- Environment-bound after implementation: paired-Linux fcitx5/IBus tiers, TSF
  live `[person]`, Android emulator (`[AVD]`) and device `[device]` latency/
  memory/secure cycles, external-input deterministic data regeneration, and
  opt-in personal FE25 rounds. Honest status: none of these has run in this
  design phase; no performance or acceptance figure is claimed for the revised
  mechanism yet.

## Settled decisions and verification

All six decisions were ruled by the maintainer on 2026-12-26
("권고대로 진행."; ruling recorded in `docs/SPEC-FRONTEND.md` §FE24). Option A
of each is authoritative; there are no open maintainer decisions. The table
records the ruled choice and its evidence/implementation consequence; the
remaining verification items below are implementation and environment-bound
work, not open decisions.

| # | decision | ruled choice (option A, 2026-12-26) | evidence / implementation consequence |
|---:|---|---|---|
| 1 | FE25 representation for `mixed` | **Additive closed `ck=mixed` value under record v2**; no field/order/ring change; old v2 validators reject unknown `ck` fail closed | Maintainer ruling 2026-12-26 recorded in FE24. Existing closed-enum validation in C/Kotlin/Python rejects unknown `ck` fail closed; v2 record layout/fields/ring stay unchanged and the additive closed-enum precedent (v1 kept when v2 added) is followed; evidence: `suggestion_schema.c`/`suggestion_schema.py`/`SuggestionRecordWriter.kt` closed sets and FE25 mixed v1/v2 ring policy. Implementation updates all validators/allowlists and vectors named in this record; no v3 bump is made. |
| 2 | `cl` convention for mixed candidates | **`cl=latin`, `co=0`, `ck=mixed`** with the existing `cl`/`co`/`mc` matrix unchanged (including valid `oc=unknown` with `mc=none` or `mc=unknown` and the unrelated `oc=mode-switched` matrix with `mc=hangul`/`latin`/`unknown`; `mc=unknown` only on `oc=unknown` or `oc=mode-switched`) | Maintainer ruling 2026-12-26 recorded in FE24. Keeps `co == (cl != mode ? 1 : 0)`, `candidate_choose` language/opposite no-mode-change logic and the existing FE25 validation matrix; `ck=mixed` carries composition identity (`language=latin`, opposite=0); evidence: FE25 field matrix and candidate_choose. No `cl=mixed` value or mode/opposite rule change is introduced. |
| 3 | Scope: Latin layer only vs also Hangul layer | **Latin composing layer only under autoswitch ON**; no Hangul-layer mixed offers | Maintainer ruling 2026-12-26 recorded in FE24. Issue #339 scope names the Latin candidate layer; the example is a Latin key run; the Hangul layer would add replacement-span/syllable-commit and no-mode-change complexity. |
| 4 | Symbol-prefixed command stems (`/quitjgs` -> `/quit은`) | **Allow via `command` in `stem_sources` initially** (data-driven; can narrow later by measured data without a requirement ruling) | Maintainer ruling 2026-12-26 recorded in FE24. The shared recognizer already assigns source kind `command` to symbol-prefixed command forms and the design adds no special case; the initial `stem_sources` includes all four (`dictionary`, `command`, `compound`, `user`); evidence: `hm_recog_latin` source kind `command` for `/quit`. Narrowing `stem_sources`/rules later is a data/measurement edit, not code. |
| 5 | Boundary-time mixed delivery | **Candidate-only under autoswitch ON**; mixed split is never auto-applied; no ReqMode8 formula/boundary-delivery change | Maintainer ruling 2026-12-26 recorded in FE24. Preserves the existing ReqMode8 one-sided switch/no-silent-replacement rule and ReqMode10; boundary-time mixed delivery is not part of this feature and no ReqMode8 amendment is made. |
| 6 | Initial data tuning values (`particle_attachment_classes=["nominal"]`, bounds 2/8/12/2, weights 0, all `stem_sources` enabled; legacy `suppress_when_whole_recognized=true` in `candidate/2`) | **Provisional measurement-gated initial data values**; tunable by measured data without a new requirement ruling | Maintainer ruling 2026-12-26 recorded in FE24. Existing #482 recognition bounds/weights are data in `recognize-rules.json`/`ranking.json`; these are approved initial values to tune from the fixed cases and public measurement; evidence: current data-driven bounds/ranking pattern and measured population §1.5. Under the later 2026-12-26 direction (`## Maintainer direction for this revision`) the blanket suppression field is legacy-only for `candidate/2`; new `candidate/3` fields (`min_typed_keys` initial 3, `deferred_max_splits_per_call` initial 4, optional `mixed_display_min_score` absent until calibrated) and the atomic marker are initial data values tuned by measurement, not new requirement ids. Builder/data regeneration and tests update when measured data selects other values. |

`model_version` `candidate/3` is the committed artifact on this branch, with
equality across meta, ranking, error models and recognition file metadata as
described in `## Data contract changes`; the builder regeneration and
verification are recorded in `docs/IMPLEMENTATION-456.md`. The six decisions
above remain ruled; the later direction adds no new requirement id. Implemented
and recorded: candidate/3 data regeneration, atomic marker/ranked competition,
deferred mixed engine API, shared frontend hook wiring in fcitx5/IBus/TSF/
Android with owner-thread FE25 precommit/replacement and fail-closed failure,
ongoing tests, and the PC key-path measurement. Verification items that remain
open (not decisions): public conflict measurement and threshold calibration
(`mixed_display_min_score` remains absent), coverage/false-offer rates,
`[device]` deferred/publish latency, #308 final show/select policy (trial
defaults apply; no new rule is added here), environment-bound
`[person]`/`[device]`/paired-Linux frontend checks, and any token deletion
proposal. Any requirement-wording change beyond the quoted maintainer
direction remains for the maintainer rather than this design record. No raw
corpus or personal log is used or committed in this design.
