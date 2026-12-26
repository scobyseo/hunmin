# DESIGN-MIXED-STEM-PARTICLE — mixed Latin stem + Korean particle candidates (issue #339)

Status: **design record, revised 2026-12-26 after the maintainer's direction on
ranked competition, atomic command tokens and input latency; design and
documentation only.** The previously implemented state on
`scobyseo/task/339-mixed-stem-particle` is the committed `candidate/2` artifact
and its code/tests/measurements, recorded historically in
`docs/IMPLEMENTATION-456.md`. This revision changes the design and the target
data contract and requires a later implementation/regeneration; it does not
edit engine code, data files or tests, and the committed `candidate/2`
artifact is untouched. Requirement text lives in `docs/SPEC-FRONTEND.md` §FE24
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
`meta.json` records `ko_forms=37523`, `ko_endings=825`, and after the #339
implementation regeneration `ko_particles=155`, `ko_verbal_endings=521`,
`ko_suffixes=149`, `method.recognition.mixed`, and `model_version="candidate/2"`;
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

Earlier maintainer direction still applies: command/abbreviation words are
already composed/abbreviated and must not be compounded this way; genuine
particle/ending ↔ English dictionary collisions cannot be eliminated and need
ranking/context, not blanket suppression.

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
  Hanja/FE21 suspension, FE23 settlement, Android physical-keyboard candidate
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

### Split search (bounded, data-driven, off the key path)

Let `N` be the raw word-key count (`<= candidate_max_word_keys`, default 64).
The key path builds the normal same-language and opposite-language pools and
never runs the mixed split pass. When the cheap gate passes it records an
immutable pending snapshot; a later off-key-path deferred pass evaluates the
bounded split indices for that snapshot. **`mixed.max_splits` counts evaluated
split indices**, not accepted candidates and not only fully valid attempts;
the evaluated count increments before any layout/recognition skip:

```
# key path (hunmin_buffered_preedit_candidate_refresh):
if !autoswitch_on or !latin_layer or keys_bad or keys_unreliable: no mixed snapshot
if mixed rules absent/malformed or recognize-ko data unavailable:
    no mixed snapshot (fail closed; existing pools continue)
if N <= 0 or N > candidate_max_word_keys: no mixed snapshot
if N < mixed.min_typed_keys: no mixed snapshot   # initial 3; maintainer accepted later response
mark pending snapshot {generation, layout ids, keys copy, latin reading,
                       delivered prefix};   # O(1); no replay/recognition here
return existing (non-mixed) candidate list

# deferred off-key-path pass (generation-matched; never called from key processing
# or the synchronous per-key refresh):
if legacy rules carry suppress_when_whole_recognized=true and
   (hm_recog_latin(whole_latin_reading) or hm_recog_korean(whole_korean_reading)):
    skip mixed for this snapshot   # compatibility only for legacy candidate/2 data;
                                   # candidate/3 omits the field and ranks competitors
evaluated = 0
budget = min(mixed.deferred_max_splits_per_call, remaining)  # initial 4
max_suffix = min(mixed.max_suffix_keys, N - 1)
for suffix_len = 1 .. max_suffix:            # shortest suffix first (longest stem)
    if evaluated >= min(mixed.max_splits, budget): break
    k = N - suffix_len                        # split: prefix keys [0,k), suffix keys [k,N)
    evaluated += 1                            # every evaluated index counts toward max_splits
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
    emit candidate record (text, source_kind=stem_info.source_kind,
                           stem_count, particle_count=row.count, split)
```

The prefix/suffix replay uses the existing layout replay mechanism
(`hunmin_ic_new` shadow on the requested layout; no state carries across the
split because the prefix is the Latin stem and the suffix starts a fresh Hangul
composition). The loop's worst case per snapshot is
`min(mixed.max_splits, mixed.max_suffix_keys, N-1)` evaluated indices: with the
initial data values (`max_splits=8`, `max_suffix_keys=12`, `N <= 64`) at most 8
indices; with the schema hard bounds (`max_splits <= 64`, `max_suffix_keys <=
32`, `N <= 64`) at most 32. Each evaluated index does at most one prefix replay
of at most `N` keys, one suffix replay of at most `max_suffix_keys` keys, one
`hm_recog_latin(stem_reading)` call (dictionary/command binary searches or
bounded compound DP under the existing recognition bounds) and one
ending/particle row lookup (binary search over sorted `ko_end` rows plus the
contiguous exact-text range); there is no corpus scan. One deferred invocation
performs at most `mixed.deferred_max_splits_per_call` evaluated indices and is
rescheduled only while the pending snapshot generation is still current.
Whole-reading recognition is not a gate for new data: in ranked competition
each interpretation is a candidate and no whole-reading guard call is needed.
An implementation may replay the prefix incrementally to reduce work, but must
preserve this semantics, the evaluated-index bound and the key-path invariant
(`## Input-latency protection`).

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
  tokens that are **not** present in the committed English dictionary
  (`libhunmin/data/modes/en-US.json`, loaded by the builder from its approved
  input/hash); tokens present in en-US are not atomic and remain combinable by
  their dictionary eligibility even when also seen in a command/code source.
  User words remain combinable at runtime by their user-dictionary eligibility,
  regardless of any recognition row marker. Under the current committed inputs
  this policy would mark the measured 22,474 of 26,890 `recognize-latin` rows
  that are absent from en-US (the 4,416 en-US-coincident rows stay combinable);
  this is a proposed builder policy for the next regeneration, not data changed
  here.
- Existing source/class bits keep their meaning (`0x01` dictionary vocabulary,
  `0x02` command); the atomic bit is orthogonal. `dms` keeps its current row
  (count 8, class 1) plus the atomic bit in the new format (class `0x05`), and
  remains present in recognition data. `opencode` keeps its command/dictionary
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
  `dms` remains recognized for exact/prefix/command use and `aws dms` remains
  valid vocabulary; `sample`+`dms` compound decomposition is rejected because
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
  earlier `candidate/2` artifact remains valid v1 data until regenerated.
- `recognize-rules.json` schema/version stays
  `hunmin.candidate-recognize-rules/1`; the new `mixed` fields below are
  additive optional fields and no token list is stored in rules. A rules file
  for `candidate/3` omits legacy `suppress_when_whole_recognized`; old engines
  parse the base rules but fail their legacy `mixed` parser (mixed disabled)
  when it is absent. The artifact `model_version` bumps `candidate/2` ->
  `candidate/3` so FE25 `mv`/base-model grouping separates old and new
  recognition/ranking behavior; error models/ranking/meta recognition metadata
  carry `candidate/3` equality.
- Doctor/fixture negative checks: v2 row with classes `0x04` only, unknown bit
  `0x08`, zero count, unsorted/duplicate; v1/v2 header/version mismatch; meta
  `recognize-latin.bin` version not matching file; atomic row that is also in
  en-US (unless a later explicit policy allows; current builder policy forbids);
  atomic count mismatch; a declared marker file/dictionary missing; legacy
  field non-boolean. Fixture includes a v1 legacy root (compounds unchanged),
  a v2 valid root, and malformed marker roots that fail doctor closed. Builder
  regeneration is deterministic and regenerates the file (no hand edits);
  fixtures may stage synthetic v1/v2 rows.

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
    identity (Korean lexicon/derived candidates); Latin/mixed candidates have
    no Korean word id and use the data-declared neutral backoff until an
    opt-in generic history feature exists — no raw text/history is invented.
    Personal signals remain opt-in, counts-only and never determine validity;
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

### Display threshold and confidence measurement

The existing provisional relative confidence (`cf`,
`relative-shown-softmax-v2`) is relative among shown candidates and explicitly
uncalibrated; it is display-only and is **not** used as a threshold. The
display/ranking threshold for mixed candidates is defined and measured as
follows:

- **Measured quantity.** Calibrate a score floor against held-out acceptance:
  for each valid mixed interpretation competing with whole-reading/other
  candidates, collect the engine score/margin and features (source kinds,
  exactness, frequency, context/recent when present) and the outcome
  (kept/selected vs not-chosen/dismissed/retyped; on public data, intended
  reading from raw public dump tokens/context labels). Compute shown-candidate
  acceptance (selected/shown), false-offer rate (mixed shown when the intended
  reading is another candidate), top-1 recommendation precision and a
  calibration curve (predicted vs observed acceptance) per layout/surface and
  split. Calibration parameters/threshold fit on the public training split
  only and are evaluated on held-out public cases and opt-in device/FE25
  rounds; denominators and missing cases are reported, never assumed.
- **Data field.** Each `(surface, layout, kind)` profile in `ranking.json` may
  carry optional finite `mixed_display_min_score` (score floor; absent means no
  extra per-source floor, the legacy default). `mixed_weight`/`mixed_bias` and
  source weights position mixed in the shared ranking; the floor suppresses
  only mixed candidates whose score is below it. Initial `candidate/3` data
  omits the floor until measured (no claim of calibration); doctor validates
  presence/finite number when present and rejects non-numeric/non-finite
  values. `candidate_min_margin_milli` continues to apply to the whole list
  when configured; `candidate_shown_max`/`candidate_show_exact` and selection
  keys are unchanged.
- **What happens below threshold.** A mixed candidate below the display floor
  is not shown (omitted from the shown list after ranking/guards, before the
  `candidate_shown_max` cap consumes it); it remains valid recognition data and
  never auto-applies. No FE25 suggestion record is written for a row that was
  not shown, following the existing hidden/unshown rules; other valid
  candidates are unaffected and keep their ranking. If no mixed candidate
  passes, the existing whole-reading/other candidates display or hide exactly
  as before; selection keys never select an unshown row. A stale list from a
  previous refresh still fails choose per the existing generation rule.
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

**Mechanism (deterministic, synchronous-engine compatible).**

1. **No mixed work on the key path.** Key processing and the synchronous
   `hunmin_buffered_preedit_candidate_refresh` build only the existing
   same-language/opposite-language pools. Their work is unchanged; they add
   only an O(1) eligibility gate and, when eligible, a bounded pending snapshot
   copy (generation, layout ids, raw key bytes up to the existing
   `candidate_max_word_keys`, typed Latin reading, delivered prefix). No layout
   replay, stem recognition, Korean recognition, particle lookup or whole-
   reading check runs there. Moving the same synchronous cost to a later key
   (e.g. key 3) is explicitly not done because it would still block that key's
   input.
2. **Key-count gate defines the earliest response, not where work runs.** The
   snapshot is created only when `N >= mixed.min_typed_keys` (initial 3, data
   in `recognize-rules.json`, hard bound 1..64). Before that no mixed snapshot
   or candidate exists; after that the deferred pass may run. The key count is
   a response-latency allowance, while off-key-path execution is the input-
   latency guarantee.
3. **Deferred pass, bounded and resumable.** Proposed append-only engine API
   (names for implementation; existing signatures unchanged):
   `hunmin_buffered_preedit_candidate_mixed_pending(l)` (cheap query) and
   `hunmin_buffered_preedit_candidate_mixed_refresh(l, max_splits)` invoked by
   the frontend **after** the key event has returned to the client, from its
   existing idle/timer or background scheduling point (Linux GLib idle/worker
   hook in shared candidate frontend; TSF existing post-key timer/thread with
   owner-thread publish; Android background executor followed by main-thread
   publish). The shared candidate frontend owns a scheduling hook; no frontend
   gets script/word logic. Each invocation evaluates at most
   `min(max_splits, mixed.deferred_max_splits_per_call)` split indices
   (initial 4, data; deterministic count, no wall-clock branching) in the same
   deterministic split order. If the snapshot is unfinished and still current,
   the frontend may schedule another idle turn; if the word changes, boundary /
   Backspace / mode toggle / Hanja suspend / secure-field change / focus change
   occurs, the snapshot generation is invalidated and the in-flight result is
   discarded without publishing. If the platform has no safe off-key-path hook
   or the scheduler never gets an idle turn, the mixed candidate is simply not
   offered for that word (accepted best-effort behavior); typing is never
   delayed or blocked.
4. **Publish, staleness and FE25.** A completed deferred result is published
   only when the layer generation and key snapshot still match, the layer is
   active Latin with autoswitch ON (not suspended/OFF/secure), and the rules/
   ranking are ready; otherwise it is dropped. On publish, mixed entries enter
   the shared `cand_vec`/ranking/dedupe/shown mapping as normal; frontends
   refresh their view with the new shown list/ranks. Selection keys still
   select only the currently displayed row; a stale choose after any
   invalidation returns 0/no-op per the existing rule; a boundary commits per
   ReqMode8 and discards pending mixed work (never auto-applies). FE25 records
   only rows actually displayed with the shown `rk`/`on`: while the deferred
   pass is pending the existing rows display/record normally; when a publish
   replaces the shown list, the existing round/refresh settlement handles the
   previous rows and records the new shown rows (`ck=mixed` only when actually
   shown), with no duplicate/mixed raw text and no record for skipped or stale
   mixed candidates. Hash consistency: the deferred publish changes only the
   shown candidate list (never the typed key/word log or `ew`); shown/selected
   mixed text uses the same per-installation keyed source/target word hash path
   and `llay`/`lay` fields as any other Latin candidate; a stale or unpublished
   result is never hashed or recorded, and `rk`/`on` always match the actually
   displayed list at record time. Secure fields suppress both display and
   recording as today.
5. **Worst-case limit and skip.** Snapshot work remains bounded by
   `max_splits`/`max_suffix_keys`/`N` and by the per-call deferred budget; the
   key path's mixed work is zero regardless of these values. A frontend/device
   whose deferred invocation cannot meet its own idle/background budget drops
   the pending result/feature for that word; the feature is allowed to be
   absent, never to delay keys.

**Measurable latency targets.**

- Key-path latency with the feature enabled under the worst staged data must
  stay within `docs/DESIGN-CANDIDATE-MODEL.md` §7.1: PC p50 ≤0.5 ms, p95 ≤2 ms,
  no single key >5 ms; device p95 ≤2 ms, no single key >5 ms warm, cold first
  key ≤10 ms with `candidate_prepare` off the key path. Measure
  `process_key` + synchronous `candidate_refresh` with mixed rules/data enabled
  and the staged hard dictionary/compound/user/command roots (the prior hard
  cases are the comparison baseline), and assert the mixed split path is not
  entered. Record the exact configuration/measurement; no new corpus scan.
- Deferred-pass latency: measure each bounded deferred invocation separately
  (p50/p95/max of one invocation at `deferred_max_splits_per_call` and at the
  hard `max_splits=32`), and report total time to publish when multiple idle
  turns are used. The deferred call is off the key path and may be slower than
  the key target; it still must not be run synchronously in a key event. Report
  the measurements for PC and `[device]` separately; current numbers are
  baselines, not a verified pass for the revised mechanism. No claim is made
  that every word will complete within a given number of idle turns; a skip
  is valid when scheduling cannot finish.

## Data contract changes

All exact files, fields, bounds, provenance and doctor checks are recorded in
`docs/SPEC-SCHEMA.md` §Shared recognition data (2026-12-26 revision). **The
committed artifact on this branch is still `candidate/2`**, from the earlier
#339 implementation (rules/mixed, ranking mixed weights, meta counts/method,
`model_version=candidate/2`; hashes and builder command in
`docs/IMPLEMENTATION-456.md`). It is preserved as a historical, still-valid
artifact; **this revision does not edit generated data** and defines the next
regeneration target `candidate/3`. The initial data values below remain
provisional measurement-gated values (six-decision option A for the prior
fields; new fields are initial values gated by measurement) and are tunable by
measured data without a new requirement ruling:

| file | target change for `candidate/3` (next implementation; current tree remains `candidate/2`) |
|---|---|
| `recognize-latin.bin` | Format version bump `HMLAT001` version 1 -> 2 with the same per-entry layout; classes add `0x04` atomic/non-combinable. Builder sets `0x04` on command/code tokens absent from `modes/en-US.json` (current inputs: 22,474 of 26,890 rows; en-US-coincident rows stay combinable); whole exact/prefix/command/mixed-stem eligibility is unchanged, compound-part eligibility excludes atomic rows. Loader/doctor accept v1 legacy (no atomic) and v2; v2 classes must have at least one of `0x01`/`0x02` and no bits outside `0x07`; bit `0x04` alone/unknown bits fail closed. Old engines reject v2 fail closed; package engine+data together. |
| `recognize-rules.json` | Schema string/version stay `hunmin.candidate-recognize-rules/1` and `1`. `mixed` adds `min_typed_keys` integer in [1,64] (initial 3) and `deferred_max_splits_per_call` integer in [1,64] (initial 4); existing fields `particle_attachment_classes`, `stem_sources`, `min_stem_len`, `max_splits`, `max_suffix_keys`, `max_candidates` keep their contracts. `suppress_when_whole_recognized` becomes optional legacy-only: accepted as boolean for `candidate/2` data (engine honors true/false), omitted in committed `candidate/3` (absence = ranked competition). No suppression field is written by the new builder. Doctor validates exact class vocabulary, uniqueness/non-empty lists, finite in-range integer bounds (booleans rejected), matching particle rows by the subset predicate, classification counts, legacy field boolean if present, and absence in committed `candidate/3`. |
| `recognize-ko.bin` | No format change and no new file. Builder classification stays: particle rows `allow=1`, verbal endings `allow=6`, derivational suffixes `allow=9`; doctor/fixture check requires every ending/particle row allow in {1,6,9} and counts matching `meta.json` (`ko_particles=155`, `ko_verbal_endings=521`, `ko_suffixes=149`, sum `ko_endings=825` on the current inputs). |
| `ranking.json` | Existing finite `mixed_weight`/`mixed_bias` on every profile (initial 0.0, provisional; absent defaults 0.0 for older data/readers); adds optional finite `mixed_display_min_score` per profile (absent = no extra per-source floor; initial `candidate/3` omits it until measured). Schema/version and existing `source_weights`/`source_biases` maps unchanged. Doctor rejects non-numeric/non-finite values when present; committed `candidate/3` `model_version` becomes `candidate/3`. |
| `meta.json` | Keeps `counts.recognition.ko_particles`, `ko_verbal_endings`, `ko_suffixes`, `ko_endings`; adds integer `counts.recognition.latin_entries` (expected 26,890 on current inputs) and `counts.recognition.latin_atomic_entries` (expected 22,474 under the proposed en-US-absence policy; builder-computed and doctor-checked against the file). Bumps `model_version` to `candidate/3`; `method.recognition.files["recognize-latin.bin"]` records schema `HMLAT001` version 2 while other recognition file versions stay; `method.recognition.mixed` keeps deterministic strings/hashes and updates `rules` to the ranked/deferred/atomic contract (the exact new constants are fixed in SPEC-SCHEMA when implemented; doctor/fixture pin them). Equality across `meta.model_version`, `ranking.json` `model_version`, every `error-*.json` `identity.model_version`, and every `method.recognition.files[*].model_version` remains required. |
| `error-*.json` | `identity.model_version` changes only to `candidate/3` via the same builder flag (`--model-version candidate/3`); schema, threshold, alphabet, classes, adjacency, rare keys and evaluation rows stay identical, hashes change because of that string. |
| `LICENSE.md` | Expected unchanged; existing `kfreq`/`krdict` attribution covers Korean rows and existing source terms cover command/code tokens. Implementation verifies byte-identical; deletion policy adds no new source. |
| layout data (`libhunmin/data/layouts/`) | Unchanged. Particle key mapping remains runtime replay over active layout data; no per-layout map stored or hand-edited. |

`model_version` consequence: the next artifact regeneration uses the builder's
`--model-version candidate/3`; FE25 `mv`/base-model grouping separates
`candidate/2` rounds (legacy suppression/synchronous behavior) from
`candidate/3` rounds (atomic marker/ranked competition/deferred pass). Old
`candidate/1`/`candidate/2` records stay under their old model versions and are
never grouped into `candidate/3`. `candidate/2` data loaded by the updated
engine remains supported with v1 `recognize-latin` (no atomic tokens), legacy
`suppress_when_whole_recognized` honored, and default latency fields
(`min_typed_keys` absent -> 3, `deferred_max_splits_per_call` absent -> 4).
New data loaded by an old engine is not advertised as compatible: v2
`recognize-latin` version mismatch fails the data gate closed, and rules
without the legacy mixed field fail old mixed parsing closed; this is why the
next implementation ships engine and data together and records both changed
hashes and old-file compatibility checks.

Regeneration for `candidate/3` remains a deterministic builder run (no hand
edits) and **environment-bound** because the approved
kfreq/krdict/sentence/count/Latin inputs live outside the repository. The
builder must load the approved en-US dictionary (or its approved input hash)
to set the atomic marker, preserve logical source ids/SHA-256 in `meta.json`,
verify byte-identical unchanged files (`lexicon.bin`, `recognize-ko.bin`,
`derived-ko.bin`, the three `keys-*.bin` indexes, `LICENSE.md`), verify the
three `error-*.json` files differ only in `identity.model_version`, and record
counts, hashes, changed/unchanged files and the builder command in
`docs/IMPLEMENTATION-456.md`. Deletion of a token is allowed only through a
recorded builder/provenance policy as in `## Atomic source tokens and
non-combinable marker`; none is planned in this revision.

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
delivered prefix and, on choose, returns only the remainder after that prefix;
it is applied unchanged to the mixed text (the mixed text starts with the Latin
stem). The tests must pin both boundary cases:

- delivered prefix `sample` (first six keys already in the client, remainder
  keys `jgs` still held): candidate `sample은` is eligible; choosing it returns
  the suffix `은` (engine NFD; frontend precomposes to `은`) and commits only
  that remainder, so the client's delivered `sample` survives unchanged and the
  resulting text is `sample은`;
- delivered prefix `samplej` (seven keys already delivered): candidate
  `sample은` does not start with `samplej`, so it is filtered out at refresh
  (not shown; `candidate_choose` returns 0 if selected from a stale list) and no
  delivered text is rewritten; with no replaceable layer-held span no mixed
  candidate is shown.

Choosing a mixed candidate with no delivered prefix commits the whole
`sample은` once. In all cases the candidate's `language` equals the active Latin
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

**Allowlists and code contract names to update at implementation** (design
phase names them, does not edit code):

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
  Hanja/FE21 suspends/hides and resumes; FE23 focus changes settle/clear; data
  absent/broken disables only the mixed offer; autoswitch OFF disables the
  entire Latin candidate path (ReqMode5/14 unchanged); no new config row,
  asset, user-word write or raw-text storage is added. `FE11` ownership and the
  existing `check-frontend-invariants.py` checks apply; adapter changes are
  limited to the candidate frontend/shared mapping/tests, not script/word
  logic.

## Tests, fixtures, measurements and budget

No tests, builder or data are changed by this design phase; implementation
extends existing targets rather than registering new ctest ids where possible,
so the per-test time budget impact is only added cases inside existing binaries.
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
    the atomic part); `dms` exact recognition and `dm` -> `dms` prefix/command
    completion still work; `aws dms` tokens remain recognized/unchanged
    (`aws` en-US word + `dms` command/code token).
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
- `max_splits`/deferred budget cases: stage a run where the first suffix-length
  index is skipped/fails and a later one is valid; with `max_splits=1` no
  mixed candidate is produced (skipped index counts), with `max_splits=2` the
  later split is evaluated and produced once within the deferred budget; verify
  `deferred_max_splits_per_call` bounds evaluated indices per invocation,
  resuming on a later invocation produces the same candidate, and hard bounds
  (`max_suffix_keys`, `min_stem_len`, `max_candidates`) truncate as declared.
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
- Latency/off-key-path tests: with staged hard N=64 data and a valid mixed
  candidate, synchronous `candidate_refresh` on a key never evaluates the mixed
  split (no mixed entry in its list/pending query set, no layout replay/extra
  recognition), and the key path cost matches the no-mixed baseline; before
  `min_typed_keys=3` no snapshot/mixed exists; at/after 3 keys the snapshot is
  pending; deferred `candidate_mixed_refresh` computes within its split budget
  and publishes only when generation/layout/layer still match; a key change,
  Backspace, boundary, mode toggle, Hanja suspend, secure-field or focus change
  invalidates the pending snapshot/result and stale choose returns 0; publish
  refreshes shown rows/ranks/FE25 only for actually displayed rows; when the
  frontend does not schedule the deferred call, mixed is absent and all other
  candidates/key handling are unchanged. The ABI test list adds only proposed
  append-only symbols at implementation (no existing signature change).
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
  bounds, legacy boolean if present and absence in committed `candidate/3`;
  `ranking` mixed weights/threshold numeric/finite; `meta` counts (including
  `latin_entries`/`latin_atomic_entries`), `method.recognition.mixed`,
  `recognize-latin.bin` schema version 2 and `model_version` equality;
  `recognize-ko.bin` allow classification; `recognize-latin.bin` v2 class bits
  and en-US consistency for atomic rows. Add negative fixture cases for
  malformed/missing mixed rules, unknown/duplicate/empty classes/sources,
  out-of-range/non-integer bounds, non-boolean legacy flag/stale presence in
  committed `candidate/3`, non-finite/non-numeric mixed weights/threshold,
  meta/ranking/error/file `model_version` mismatches, mixed rules with no
  matching particle rows, unexpected ending allow masks, meta count mismatches,
  plus marker negatives: v2 classes `0x04` alone, unknown bit `0x08`, bad
  header version, row marked atomic while present in en-US, missing/mismatched
  atomic count, and v1/v2 legacy compatibility roots. `candidate-eval.py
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
  previous-round settlement on refresh replacement; `SuggestionMappingTest`/
  `CandidateSurfaceTest` cover Android source-kind mapping, unknown-source skip
  for old mapping, record fields.

**Frontend shared paths:**

- `candidate-frontend` (Linux shared glue + fcitx5/IBus through `engine-d2-ui`,
  `engine-d1-ibus`, `engine-d2-ibus-ui`): mixed row shows precomposed
  `sample은`, configured selection/tap commits mixed text with no mode change,
  FE25 `ck=mixed`/`mc=none`, secure/OFF paths suppress, delivered-prefix cases,
  deferred scheduling hook (idle/off-key-path) publishes without blocking key
  feed, stale snapshot after next key/backspace/boundary is dropped; Linux
  tiers remain environment-bound to the paired Linux environments on this host
  (`Bonkeun-Desktop`/`lancolga-remote`), not measured here.
- `tsf-test`: ON candidate window shows/selects mixed through the normal shared
  path, accepted/queued/interim deliver mixed without mode switch (including
  delivered prefix cases), OFF passthrough identity, data-absent path, secure
  suppression, deferred post-key scheduling generation check; live installed
  TSF trial `[person]` remains environment-bound.
- `engine-android-e1` (unit JNI/candidate surface) covers shared strip
  presentation, tap commit/no mode change, source kind/record mapping, secure/
  PASSWORD/RAW/`!hintForcedEnglish` and autoswitch ON/OFF gates, and the
  deferred executor/apply generation check; emulator (`engine-android-e2e`) and
  physical-device rounds remain `[AVD]`/`[device]` environment-bound.

**Measurements, latency, budget and evaluation plan:**

- Reproduce the required cases and count coverage/false offers on public
  held-out conflicts as specified in `## Ranking competition, collision
  evidence and display threshold` (raw public dump counts/tokens as external
  paths; the 9,180-sentence held-out file has 0 mixed-script tokens and no
  mixed denominator; fixed acceptance cases for positive evidence; no raw
  corpus committed). Report evidence grades on issue #339.
- Latency targets to cite and measure: `docs/DESIGN-CANDIDATE-MODEL.md` §7.1
  PC targets **p50 ≤0.5 ms, p95 ≤2 ms per key refresh with no single key
  >5 ms**; device targets **p95 ≤2 ms per key refresh, no single key >5 ms
  warm**, cold first-key **≤10 ms** with `candidate_prepare` off the key path;
  `docs/DESIGN-AUTOSWITCH-CANDIDATES.md` §2.6/§7 also record PC p50/p95 targets
  and pending device numbers. Measure the key path with mixed rules/data
  enabled under staged worst-case N=64 dictionary/compound/user/command roots
  and assert zero mixed split work; measure deferred invocations separately at
  initial/hard `max_splits` and `deferred_max_splits_per_call` budgets; the
  prior run measured hard-user refresh p50 0.6207–0.6837 ms >0.5 ms (p95
  0.6502, max 2.0264) and is the evidence for the off-key-path rule. No new
  corpus scan or unbounded work is allowed; measure PC and `[device]`
  separately and do not claim unmeasured passes. Run `tools/ci-time-budget.sh
  build` before and after extending tests and keep `ctest --test-dir build -j16
  -LE slow` green at implementation; the design phase runs only docs checks.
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

`model_version` `candidate/2` remains the committed artifact on this branch
(historical implementation record); the later 2026-12-26 direction requires the
next regeneration to bump to `candidate/3` with equality across meta, ranking,
error models and recognition file metadata as described in `## Data contract
changes`. The six decisions above remain ruled; the later direction adds no new
requirement id and leaves these verification items after implementation (not
open decisions): public conflict measurement and threshold calibration,
coverage/false-offer rates, key-path vs deferred latency on this PC and
`[device]`, #308 final show/select policy (trial defaults apply; no new rule is
added here), environment-bound `[person]`/`[device]`/paired-Linux frontend
checks, external-input `candidate/3` regeneration and the updated
`docs/IMPLEMENTATION-456.md` regeneration record. Any token deletion proposal
or requirement-wording change beyond the quoted maintainer direction remains
for the maintainer rather than this design record. No raw corpus or personal
log is used or committed in this design.
