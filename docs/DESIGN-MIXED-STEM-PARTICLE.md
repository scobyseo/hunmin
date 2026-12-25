# DESIGN-MIXED-STEM-PARTICLE — mixed Latin stem + Korean particle candidates (issue #339)

Status: **design record, revised 2026-12-26 after validation; implemented
2026-12-26 on `scobyseo/task/339-mixed-stem-particle`.** The committed data
artifact is now `candidate/2`, with the #339 rules/ranking/meta fields present
and the code/tests/measurement record in `docs/IMPLEMENTATION-456.md`; the
design decisions below are unchanged. Requirement text lives in `docs/SPEC-FRONTEND.md` §FE24
and §FE25 (2026-12-26 amendments; FE24 carries the maintainer direction and
earlier maintainer words), with the data contract in
`docs/SPEC-SCHEMA.md` §Shared recognition data and the boundary pointer in
`docs/SPEC-MODES.md` §ReqMode8. The shared candidate engine and recognition
mechanism are `docs/DESIGN-CANDIDATE-MODEL.md` and
`docs/DESIGN-AUTOSWITCH-CANDIDATES.md`; this record adds the mixed
stem+particle mechanism, its data additions, FE25 representation and
verification plan, and cites those documents for unchanged machinery. The six
decisions in `## Settled decisions and verification` were ruled by the
maintainer on 2026-12-26 (ruling recorded in `docs/SPEC-FRONTEND.md` §FE24):
option A of each is authoritative, and no decision remains open.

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
`ranking.json` carries `mixed_weight`/`mixed_bias` (0.0) on every profile. The layout
data carries the physical keys for the required cases. The population record in
`docs/MODES-MEASUREMENT.md` §1.5 is `engine-measured` on 2026-11-27 on a
300-page dump window: 1,241 stem+particle tokens, 0.27% of words, 1,045 with
the particle on the stem, 1,103 sentences (2.8%), and five particles covering
92% of occurrences; the raw dump is outside the repository and is not read or
committed here. The required examples (`samplejgs` -> `sample은` on
`sin3-p2-basic`/`sin3-p2`; `dms` -> `은` on `dubeolsik`) are the task's
acceptance cases and are now `engine-measured` by the implementation tests
recorded in `docs/IMPLEMENTATION-456.md`.

## Scope and invariants

The requirement is authoritative in `docs/SPEC-FRONTEND.md` §FE24 (2026-12-26
amendment, maintainer-ruled); this section fixes the mechanism's scope and
non-goals. The maintainer approved option A of all six issue #339 decisions on
2026-12-26 (ruling recorded in FE24): the work is the shared candidate layer
under autoswitch ON in the Latin composing layer only, candidate-only, with
symbol-prefixed command stems allowed via the `command` source initially,
provisional measurement-gated initial data values, the additive FE25 v2
representation, and the approved `cl`/`co`/`mc` convention; see `## Settled
decisions and verification`.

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
- **Shared model owns everything.** Segmentation, recognition, particle lookup,
  ranking, guards, confidence and selection target live in the engine/shared
  code; frontends present the shown list and commit the chosen text through
  their existing shared candidate surfaces and delivery paths (FE11, ReqMode3,
  FE2). No frontend gets script logic or a word/particle list.
- **Data, not code lists.** Particle forms come from the existing recognition
  data; Latin stems come from the existing shared recognizer; key slices are
  replayed through the active layout data. No Korean particle, English word,
  example string (`sample`, `은`) or key map is hardcoded in engine code.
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
  surface (still out of scope per KP27), or ABI symbol list. The existing
  candidate `language`/`source_kind`/`opposite` accessors are extended with a
  new source-kind string value; no signature changes and no new symbols are
  required (FE15 append-only is not exercised).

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

### Split search (bounded, data-driven)

Let `N` be the raw word-key count (`<= candidate_max_word_keys`, default 64).
The Latin layer builds its normal same-language and opposite-language pools
first, then, if the mixed rules are loaded and present, runs one bounded split
pass over the same raw key log. **`mixed.max_splits` counts evaluated split
indices**, not accepted candidates and not only fully valid attempts; the
evaluated count increments before any layout/recognition skip:

```
if !autoswitch_on or !latin_layer or keys_bad or keys_unreliable: no mixed pool
if mixed rules absent/malformed or recognize-ko data unavailable:
    no mixed pool (fail closed; existing pools continue)
if suppress_when_whole_recognized and (hm_recog_latin(whole_latin_reading)
        or hm_recog_korean(whole_korean_reading)):
    no mixed pool
evaluated = 0
max_suffix = min(mixed.max_suffix_keys, N - 1)
for suffix_len = 1 .. max_suffix:            # shortest suffix first (longest stem)
    if evaluated >= mixed.max_splits: break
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
composition). The loop's worst case is
`min(mixed.max_splits, mixed.max_suffix_keys, N-1)` evaluated indices: with the
initial data values (`max_splits=8`, `max_suffix_keys=12`, `N <= 64`) at most 8
indices; with the schema hard bounds (`max_splits <= 64`, `max_suffix_keys <=
32`, `N <= 64`) at most 32. Each evaluated index does at most one prefix replay
of at most `N` keys, one suffix replay of at most `max_suffix_keys` keys, one
`hm_recog_latin(stem_reading)` call (dictionary/command binary searches or
bounded compound DP under the existing recognition bounds) and one
ending/particle row lookup (binary search over sorted `ko_end` rows plus the
contiguous exact-text range); there is no corpus scan. The whole-reading guard
adds at most two whole-reading recognition calls (the Korean call may use the
existing bounded segmentation with `max_work=256`). An implementation may
replay the prefix incrementally to reduce work, but must preserve this semantics
and worst-case call/replay count.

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

### Ambiguity, multiple splits, integration placement, ranking and guards

- **Multiple valid splits.** A raw run can yield more than one valid
  `stem + particle` split. Each valid split yields a candidate; results are
  deduplicated by candidate text (keeping the higher-precedence/higher-score
  record), sorted by the normal candidate score, and truncated to
  `mixed.max_candidates` before merging into the candidate vector. The shared
  sort then orders the merged list by score, frequency, edit cost and text
  exactly as today. No split is preferred by code; data weights, stem source
  precedence (`user > command > ending > compound > dictionary/lexicon > mixed
  > other` for identical-text dedupe only) and bounds decide.
- **Whole-reading guard.** When `suppress_when_whole_recognized` is true, the
  mixed pool is skipped when either whole reading of the raw run is already
  recognized by the shared recognizer (the active Latin reading or the opposite
  Korean reading). This avoids adding mixed offers to a run that is already a
  recognized word in either script; it is a data-tunable initial value.
- **Candidate guards.** A mixed candidate is a composition candidate, not a
  typo: `kind = completion`, `cause = none`, `first_error = -1`,
  `edit_cost = 0`, `distance0 = 0`, no
  `HUNMIN_CANDIDATE_GUARD_DIST0_FIRST_ENTRY` bit (so it is display-eligible
  under `candidate_show_exact=0`), `opposite = 0`, `language = latin`. Existing
  `candidate_guard_suppress_valid` and `candidate_min_margin_milli` guards
  operate on the merged list unchanged.
- **Integration placement in `refresh_latin`.** The mixed pool appends into
  the same `cand_vec` in `refresh_latin` after `latin_pool_build` and **before**
  the shared delivered-prefix filter and `latin_finish_items` scoring;
  `latin_finish_items`/`latin_item_score` recognize `SRCK_MIXED` and apply the
  profile's finite `mixed_weight`/`mixed_bias` (no separate scoring or ranking
  path). Duplicate-text dedupe (higher source precedence/higher score kept) is
  applied in that shared merge before the existing opposite-Korean pool merges
  into the same vector, and all entries reach `cand_vec_finish` for the shared
  sort/truncation. A test pins the merged ordering and dedupe with a mixed
  candidate competing against a same-language Latin completion, an
  opposite-language Korean candidate and a duplicate-text case, using
  `mixed_weight`/`mixed_bias` to show the shared score path.
- **Compatibility with existing pools.** The mixed pool is additive to the
  existing Latin completion/typo/command/compound and opposite-language Korean
  pools from `docs/DESIGN-AUTOSWITCH-CANDIDATES.md` §4.2; it does not replace or
  rewrite them. It uses the same list cap (`candidate_max`), shown mapping
  (`candidate_shown_count/index`), confidence formula and selection target. If
  the whole Latin reading is an exact same-language word, that entry keeps its
  `DIST0_FIRST` ordering/guard and the mixed candidate is not offered under the
  default `suppress_when_whole_recognized=true`. With autoswitch ON and Latin
  layer, absent/blocked `mixed` data adds no mixed entries and leaves all
  existing Latin/opposite candidates unchanged. With autoswitch OFF, none of
  this runs.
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
  enter the personal-provider Korean-word map.

## Data contract changes

All exact files, fields, bounds, provenance and doctor checks are recorded in
`docs/SPEC-SCHEMA.md` §Shared recognition data (2026-12-26 mixed rules
paragraph, revised after validation). **The #339 implementation regeneration
has been performed and committed as `candidate/2`** (no hand edits):
`recognize-rules.json` carries the `mixed` object, `ranking.json` carries
`mixed_weight`/`mixed_bias`, and `meta.json` carries
`ko_particles`/`ko_verbal_endings`/`method.recognition.mixed` with
`model_version: "candidate/2"`; changed/unchanged file hashes and the builder
command are in `docs/IMPLEMENTATION-456.md`. The table below records the
applied change and remains the regeneration contract; its initial data values
(class list, bounds, weights, flags) are the maintainer-approved provisional
measurement-gated initial data values (decision 6, option A), tunable by
measured data without a new requirement ruling:

| file | target change in this design |
|---|---|
| `recognize-rules.json` | Add optional `mixed` object: `particle_attachment_classes` (initial `["nominal"]`), `stem_sources` (initial `["dictionary","command","compound","user"]`), `min_stem_len` (2), `max_splits` (8), `max_suffix_keys` (12), `max_candidates` (2), `suppress_when_whole_recognized` (true). Schema string/version stay `hunmin.candidate-recognize-rules/1` and `1`; absent means disabled. Builder writes it; doctor validates exact class vocabulary, uniqueness/non-empty lists, finite in-range integer bounds (booleans rejected), matching particle rows by the subset predicate, and classification counts. |
| `recognize-ko.bin` | No format change and no new file. The contract states the builder classification: particle rows `allow=1`, verbal endings `allow=6`, derivational suffixes `allow=9`. Doctor/fixture check require every ending/particle row allow in {1,6,9} and counts matching `meta.json` (`ko_particles`, `ko_verbal_endings`, `ko_suffixes`, sum `ko_endings`). No new corpus, source or licence term. |
| `ranking.json` | Add finite `mixed_weight` and `mixed_bias` numbers to every profile (initial 0.0, provisional); absent defaults to 0.0 for older data/readers; `model_version` becomes `candidate/2` with the `--model-version candidate/2` regeneration. Schema/version and existing `source_weights`/`source_biases` maps unchanged (no `source_weights["mixed"]` key, so an old engine/doctor reading rebuilt data does not reject the file). |
| `meta.json` | Add `counts.recognition.ko_particles` (defined as allow=1 ending/particle rows from `kfreq-particles`; target 155, not a source-form count and not the runtime mask-selected count), `counts.recognition.ko_verbal_endings` (allow=6 rows; target 521), exact `method.recognition.mixed` object with five deterministic string fields: `rules` = `"recognize-rules.json mixed group; kfreq-particles particle rows allow=nominal (1); subset class match; exact NFC form; condition not evaluated on Latin stem"`, `particle_rows` = `"recognize-ko.bin ending/particle rows from kfreq-particles (allow=1)"`, `key_mapping` = `"runtime replay through active layouts; no stored particle key map"`, `rules_sha256` = SHA-256 of written `recognize-rules.json` bytes, `ranking_sha256` = SHA-256 of written `ranking.json` bytes; bump `model_version` `candidate/1` -> `candidate/2` and require equality of `meta.model_version` with `ranking.json` `model_version`, every `error-*.json` `identity.model_version`, and every `method.recognition.files[*].model_version`. Doctor validates shapes/counts/constants/hashes/files metadata consistency. |
| `error-*.json` | Change only `identity.model_version` to `candidate/2` (via the same builder flag); schema, threshold, alphabet, classes, adjacency, rare keys and evaluation rows keep identical content, while file hashes change because of that identity string. Doctor requires `identity.model_version == meta.model_version`; implementation records the new hashes as changed files, not byte-identical ones. |
| `LICENSE.md` | Expected unchanged; existing `kfreq` (KOGL Type 1) and `krdict` (CC-BY-SA 2.0 KR) attribution covers the existing particle/ending rows. Implementation verifies byte-identical. |
| layout data (`libhunmin/data/layouts/`) | Unchanged. The mixed split's particle key mapping is derived at runtime by replaying suffix keys on the active Hangul layout; no per-layout particle key map is stored or hand-edited. |

`model_version` consequence: the artifact bump to `candidate/2` runs through the
builder's existing `--model-version candidate/2`, which passes the value into
the error models, `ranking.json`, `meta.json` and the recognition file metadata.
FE25 `mv`/base-model grouping separates pre-#339 `candidate/1` rounds from
#339 `candidate/2` rounds; old records stay `candidate/1` and are never mixed
into the `candidate/2` base-model grouping. The doctor/metadata rule is
equality across `meta.model_version`, `ranking.json` `model_version`, every
error model `identity.model_version`, and every
`method.recognition.files[*].model_version` (`candidate/2` on the regenerated
artifact). Each `error-*.json` therefore changes its `identity.model_version`
only and its hash; its error data is unchanged. `ranking.json` changes its
`model_version` along with the new mixed weights. This is the
maintainer-approved implementation plan (2026-12-26): the regenerated artifact
uses `--model-version candidate/2` and all four metadata places remain equal;
keeping `candidate/1` was not chosen because it would group different
recognition rules/scoring under one base-model identity.

Regeneration is a deterministic builder run (no hand edits) **but remains
environment-bound for a fresh run** because the approved
kfreq/krdict/sentence/count/Latin inputs live outside the repository. The
committed regeneration ran the builder with those external inputs and
`--model-version candidate/2`, preserved their logical ids/SHA-256 in
`meta.json`, verified the unchanged files byte-for-byte (`lexicon.bin`,
`recognize-ko.bin`, `derived-ko.bin`, `recognize-latin.bin`, the three
`keys-*.bin` indexes and `LICENSE.md`) with hashes, verified the three
`error-*.json` files differ only in `identity.model_version`, and recorded
counts, hashes, changed files and unchanged files in
`docs/IMPLEMENTATION-456.md`. Older
data without the optional fields disables mixed candidates; newer data with
the optional fields is ignored by older engines/doctors (no `source_weights`
change) and does not force a package-order break for existing features.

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
with its existing "skip round" diagnostic. Old frontends still present mixed
candidates from a new engine/data because candidate display/presentation uses
the shown candidate text and does not branch on source kind; selecting one
commits the mixed text without a mode change because the engine returns
language `latin`, opposite `0`, and no pending judgement. Only FE25 recording of
mixed rows requires the updated frontend allowlists. Recommended release/package
order: update engine + candidate data together (so mixed candidates are
generated and displayed), then update frontend FE25 allowlists to record mixed
rounds; an engine/data upgrade ahead of a frontend degrades only mixed FE25
recording (fail closed), not display/commit. An old engine with new data
ignores the optional `mixed` rules/ranking fields and generates no mixed
candidates; its FE25 producer reads the artifact `model_version` (`candidate/2`)
for its ordinary records, so the absence of mixed behavior is recorded under
the new artifact version rather than falsely grouping those records with old
`candidate/1`. New engine/new data writes `candidate/2` in `mv`; pre-#339
`candidate/1` records remain valid and are grouped under their old base model.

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

No tests are added by this design phase; implementation extends existing
targets rather than registering new ctest ids, so the per-test time budget
impact is only added cases inside existing binaries. Still run
`tools/ci-time-budget.sh build` before and after extending tests on a configured
build tree and record the deltas; the design phase has no build directory
(`build/` absent), so the build/test commands below are the implementation plan,
not measurements made here.

**Engine/unit (`engine-candidate-model` — `libhunmin/tests/candidate-model-test.cpp`; extend existing targets):**

- Required cases: `samplejgs` in the Latin layer on `sin3-p2-basic` and
  `sin3-p2` (layout pair with `us-qwerty`) yields a candidate whose precomposed
  text is `sample은`, `source_kind=="mixed"`, `language=="latin"`,
  `opposite==0`, `kind=="completion"`, `cause=="none"`, no `DIST0` guard; the
  `sampledms` case on `dubeolsik` yields `sample은` (`dms` reads `은` on
  `dubeolsik`). Verify with a staged layout test that altering a scratch
  layout's key row changes the split (layout-derived keys, no hardcoded map).
- Exact particle predicate/search-table cases: with current-like fixture rows
  for `가` having allow=1, allow=6 and allow=9, initial `["nominal"]` selects
  only the allow=1 row's count; a staged fixture with only `allow=9` (or only
  `allow=6`) for the suffix form yields **no** mixed candidate; a staged
  multi-class declaration `["nominal","adverb"]` matches allow=1 and allow=9,
  and `["nominal","verb","adjective"]` matches allow=1 and allow=6; verify
  `ko_form` form-table entries with the same text are never selected (only
  ending/particle rows), and verify the highest-count/lowest-condition/
  lowest-allow tie-break with duplicate text rows. The `가` allow=9 case is the
  concrete suffix/ending negative test.
- `max_splits` observation test: stage a run where the first suffix-length
  index is skipped/fails and a later one is valid; with `max_splits=1` no
  mixed candidate is produced (the skipped index still counts), with
  `max_splits=2` the later split is evaluated and produced. Also observe
  `max_suffix_keys` (a valid split beyond the cap is not evaluated),
  `min_stem_len`, `max_candidates` truncation and the worst-case bounded call
  count from the pseudocode above.
- Other negative/bounds: unknown Latin stem, suffix not on the Hangul layout
  key map, incomplete jamo suffix, whole-reading recognized guard,
  `suppress_when_whole_recognized` true/false, absent/malformed `mixed` rules
  (existing candidates still work), older data without `mixed`/ranking mixed
  fields (disabled/default 0), missing `recognize-ko.bin` fail-closed; no
  hardcoded word/particle list check through a staged custom rules/recognition
  data where the particle form/class is changed and the candidate follows the
  data.
- Selection and replacement span: full-word choose returns precomposed
  `sample은`, `take_judgement()==-1`, layer language stays Latin, context ring
  has no inserted mixed word, next key still Latin; boundary without selection
  does not auto-convert `samplejgs` to `sample은`; autoswitch OFF produces no
  mixed candidate and keeps ReqMode5/ReqMode14 identity; delivered prefix
  `sample` -> candidate eligible and choose returns suffix `은` with delivered
  `sample` surviving (result `sample은`); delivered prefix `samplej` ->
  candidate filtered out (not shown; stale choose returns 0; no delivered text
  rewrite); merged-order test pinning mixed with Latin completion/opposite
  Korean and duplicate text through the shared `refresh_latin` filter/score/
  dedupe/`cand_vec_finish` path and `mixed_weight`/`mixed_bias`.
- Metadata/scoring: shown mapping/confidence unchanged, `mixed_weight`/bias
  applied and absent default 0.0, source-kind precedence/dedupe for multiple
  splits, caps, `candidate_source_kind` returns `"mixed"`; the header comment
  update gate above is satisfied and recorded in `docs/IMPLEMENTATION-456.md`.

**Data/doctor/fixtures:**

- Real checks after implementation: `schema-contract` (`PYTHONUTF8=1 python3
  tools/doctor.py libhunmin/data`) and `candidate-fixture-check` (`PYTHONUTF8=1
  python3 tools/candidate-fixture-check.py`; it already invokes `tools/
  candidate-eval.py --selfcheck`), with the doctor/fixture extensions for:
  `mixed` rules exact schema/classes/sources/bounds, boolean flags; `ranking`
  `mixed_weight`/`mixed_bias` numeric/finite; `meta` `ko_particles`/
  `ko_verbal_endings`/`method.recognition.mixed`/`model_version` and file
  metadata consistency; `recognize-ko.bin` classification contract (allow masks
  in {1,6,9} and row counts matching meta). Add negative fixture cases for
  malformed/missing mixed rules, unknown/duplicate/empty classes or sources,
  out-of-range/non-integer bounds, non-boolean flags, non-finite/non-numeric
  `mixed_weight`/`mixed_bias`, meta/ranking/error/file `model_version`
  mismatches, mixed rules with no matching particle rows, ending rows with
  unexpected allow masks (proof the classification check fails closed), meta
  count mismatches and classification-contract violations.
  `tools/candidate-eval.py --selfcheck` is the existing real
  evaluation-tool selfcheck; **the builder currently has no `--selfcheck` CLI**.
  Do not claim one exists; either add an explicit builder selfcheck as an
  implementation deliverable or verify deterministic rebuild by re-running the
  builder with the same external approved inputs (hashes in `meta.json`) and
  comparing bytes/hashes. That rebuild is environment-bound because the inputs
  (kfreq/krdict/sentences/counts/Latin sources) live outside the repository.
- **Synthetic fixture layout (base fixture stays mixed-absent; mixed only in
  staged roots).** The committed base fixture
  `libhunmin/tests/fixtures/candidate/` keeps `recognize-ko.bin` with 0 forms
  and 0 ending rows, `meta.counts.recognition.ko_endings=0` (no
  `ko_particles`/`ko_verbal_endings`/`method.recognition.mixed`),
  `recognize-rules.json` without `mixed`, `ranking.json` without
  `mixed_weight`/`mixed_bias`, and `model_version="fixture/1"` in meta,
  ranking, every error model and `method.recognition.files.*`; existing
  base-fixture candidate tests remain unchanged. The loader treats absent
  `mixed` as disabled; the doctor accepts absent `mixed` plus legacy metadata
  when `recognize-ko.bin` has 0 ending/particle rows and `mixed` is absent,
  while strictly validating rules/counts/classification whenever `mixed` is
  present or rows exist; the committed-data check in
  `candidate-fixture-check.py` still requires all #339 fields in
  `libhunmin/data/candidate/`.
  Mixed tests use staged fixture roots (copies/temporary roots outside
  `libhunmin/data/`, never changing the base fixture):
  - valid mixed root: `recognize-ko.bin` has one allow=1 particle row (for
    example `은`, count `35606`, condition `final_consonant_present` = 1) and
    matching meta `ko_forms=0`, `ko_endings=1`, `ko_particles=1`,
    `ko_verbal_endings=0`, `ko_suffixes=0`; `recognize-rules.json` includes
    `mixed` (`particle_attachment_classes=["nominal"]`, etc.); `ranking.json`
    includes `mixed_weight`/`mixed_bias`; the staged recognition data
    recognizes the chosen Latin stem (for example a staged `recognize-latin.bin`
    row or dictionary/user word `sample`); `meta.method.recognition.mixed` uses
    the exact five-string/hash shape; `model_version="fixture/2"` appears in
    meta, ranking, every error model's `identity.model_version` and
    `method.recognition.files.*`; the staged layout's suffix keys replay to the
    chosen row form (`은`).
  - multi-class/row-kind roots: copies of the valid root with allow=1, allow=6
    and allow=9 rows for the test form and matching meta counts
    (`ko_particles`, `ko_verbal_endings`, `ko_suffixes`, `ko_endings`); rules
    `["nominal"]` vs `["nominal","adverb"]` vs
    `["nominal","verb","adjective"]` exercise subset matching and negatives.
  - negative doctor roots: (a) rules `["nominal"]` with only allow=9 (or only
    allow=6) ending rows and matching meta counts -> doctor fails with no
    matching particle rows; (b) an ending row with an unexpected allow mask
    (for example 0x03 or 0x0f) -> doctor classification check fails closed even
    if counts sum; (c) malformed/missing mixed rules fields/bounds/classes/
    sources, non-finite/non-numeric `mixed_weight`/`mixed_bias`, meta count
    mismatches, or meta/ranking/error/file metadata `model_version` mismatch ->
    doctor/fixture check fails. Fixture doctor/eval selfcheck remains green on
    the base fixture and the valid staged root.

**FE25/schema (`suggestion-record-vector`, `suggestion-record-selfcheck`,
Android unit tests):**

- Positive `ck=mixed` vectors for C/Kotlin/Python writers/validators/readers
  (`mode=latin`, `cl=latin`, `co=0`, `ck=mixed`, `mc=none` on kept/pending/
  non-switch outcomes, `oc=unknown` with accepted `mc=none` and `mc=unknown`,
  `oc=mode-switched` with accepted `mc=unknown`, `mc=hangul` and `mc=latin`
  for the unrelated-mode-switch matrix, completion fields,
  `by_candidate_kind.mixed` count-only report); negative vectors rejecting
  inconsistent mixed records (`cl=hangul`, `mode=hangul`, `co=1`, `ok=typo`,
  non-canonical cause/eu/ei/ep/ew/ed, `mc=hangul`/`latin` on outcomes other
  than the unrelated `oc=mode-switched` case, `mc=unknown` on
  `oc=kept`/`pending`/`not-chosen`/`not-shown`/`dismissed`/`retyped`/
  `backspace-undone`, malformed
  mixed fields) and verifying old-v2-allowlist fail-closed behavior at the
  schema/validator level. Keep ring schema/record version and privacy/no-raw-
  text/opt-out checks green; `SuggestionMappingTest`/`CandidateSurfaceTest`
  cover Android source-kind mapping, unknown-source skip for old mapping, and
  record fields.

**Frontend shared paths:**

- `candidate-frontend` (Linux shared glue + fcitx5/IBus through `engine-d2-ui`,
  `engine-d1-ibus`, `engine-d2-ibus-ui`): mixed row shows precomposed
  `sample은`, F1/F2/configured selection or tap commits mixed text with no mode
  change, FE25 `ck=mixed`/`mc=none`, secure and OFF paths suppress; delivered
  prefix cases in shared glue; Linux tiers are environment-bound to the paired
  Linux environments on this host (`Bonkeun-Desktop`/`lancolga-remote`), not
  measured here.
- `tsf-test`: ON candidate window shows/selects the mixed row through the
  normal shared path, accepted/queued/interim deliver mixed text without mode
  switch (including delivered prefix `sample`/`samplej` cases), OFF passthrough
  identity, data-absent path, secure suppression; live installed TSF trial
  `[person]` remains environment-bound.
- `engine-android-e1` (unit JNI/candidate surface) covers shared strip
  presentation, tap commit/no mode change, source kind/record mapping, secure/
  PASSWORD/RAW/`!hintForcedEnglish` and autoswitch ON/OFF gates; the emulator
  round (`engine-android-e2e`) and any physical-device round are
  environment-bound `[AVD]`/`[device]` and reported separately. Old-mapping
  skip behavior is covered by unit tests.

**Measurements, latency and budget:**

- Reproduce the required cases and count coverage/false offers on public
  held-out text with external corpus paths only (the §1.5 dump window is
  outside the repository; `tools/modes-mixed-tokens.py` is the reference
  population probe), plus fixed acceptance cases; report counts with evidence
  grades on issue #339.
- Latency targets to cite and measure: `docs/DESIGN-CANDIDATE-MODEL.md` §7.1
  PC targets **p50 ≤0.5 ms, p95 ≤2 ms per key refresh with no single key
  >5 ms**, worst-case bound per §3.4; device targets **p95 ≤2 ms per key
  refresh, no single key >5 ms warm**, and cold first-key **≤10 ms** with
  `candidate_prepare` called off the key path; `docs/DESIGN-AUTOSWITCH-CANDIDATES.md` §2.6/§7 also record the PC
  p50/p95 target and pending device numbers. Measure the mixed split pass
  worst case with `N=64` keys and up to
  `min(max_splits, max_suffix_keys, N-1)` evaluated split indices (initial 8;
  hard max 32 — not 12 suffix attempts with `max_splits=8`),
  dictionary/compound/user stems (and symbol-command stems if decision 4 keeps
  them) against those targets on this PC and `[device]`; no new corpus scan or
  unbounded work is allowed. Run `tools/ci-time-budget.sh build` before
  and after extending tests and `ctest --test-dir build -j16 -LE slow` green at
  implementation; the design phase runs only docs checks (`req-map-check.py`
  and `docs-lint.py`) because no build tree exists here.
- Environment-bound after implementation: paired-Linux fcitx5/IBus tiers, TSF
  live `[person]`, Android emulator (`[AVD]`) and device `[device]` latency/
  memory/secure cycles, and external-input deterministic data regeneration.
  Honest status: none of these has run in this design phase.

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
| 6 | Initial data tuning values (`particle_attachment_classes=["nominal"]`, bounds 2/8/12/2, `suppress_when_whole_recognized=true`, weights 0, all `stem_sources` enabled) | **Provisional measurement-gated initial data values**; tunable by measured data without a new requirement ruling | Maintainer ruling 2026-12-26 recorded in FE24. Existing #482 recognition bounds/weights are data in `recognize-rules.json`/`ranking.json`; these are approved initial values to tune from the fixed cases and public measurement; evidence: current data-driven bounds/ranking pattern and measured population §1.5. Builder/data regeneration and tests update when measured data selects other values. |

`model_version` `candidate/1` -> `candidate/2` and the associated error-model
identity, `ranking.json` `model_version`, and recognition metadata consistency
are confirmed as part of the maintainer-approved implementation plan
(2026-12-26), not an open recommendation; the regeneration uses
`--model-version candidate/2` and checks equality across all four metadata
places. Remaining verification items after implementation (not open decisions):
coverage/false-offer rates and latency on this PC and `[device]`, #308 final
show/select policy (trial defaults apply; no new rule is added here),
environment-bound `[person]`/`[device]`/paired-Linux frontend checks,
external-input data regeneration and the updated
`docs/IMPLEMENTATION-456.md` regeneration record. No raw corpus or personal log
is used or committed in this design.
