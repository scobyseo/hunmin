# DESIGN-MIXED-STEM-PARTICLE — mixed Latin stem + Korean particle candidates (issue #339)

Status: **design record, 2026-12-26. Design and requirement docs only; no code,
data file, test, ABI symbol list or golden changes are made by this record.**
Requirement text lives in `docs/SPEC-FRONTEND.md` §FE24 and §FE25 (2026-12-26
amendments; the FE24 amendment carries the maintainer direction and earlier
maintainer words), with the data contract in `docs/SPEC-SCHEMA.md` §Shared
recognition data and the boundary pointer in `docs/SPEC-MODES.md` §ReqMode8.
The shared candidate engine and recognition mechanism are
`docs/DESIGN-CANDIDATE-MODEL.md` and `docs/DESIGN-AUTOSWITCH-CANDIDATES.md`;
this record adds the mixed stem+particle mechanism, the data additions, the
FE25 representation and the verification plan, and cites those documents for
unchanged machinery instead of restating it.

Evidence grades follow `docs/MODES-MEASUREMENT.md` §5 rule 7. Facts checked on
this tree for this design (`engine-measured`, 2026-12-26): the committed
`libhunmin/data/modes/en-US.json` is a sorted 118,150-form array containing
`sample` and not `samplejgs`; `libhunmin/data/candidate/recognize-ko.bin` has
37,523 form rows and 825 ending/particle rows (`meta.json` counts); the layout
data carries the physical keys used by the required cases. The population
record in `docs/MODES-MEASUREMENT.md` §1.5 is `engine-measured` on 2026-11-27 on
a 300-page dump window: 1,241 stem+particle tokens, 0.27% of words, 1,045 with
the particle on the stem, 1,103 sentences (2.8%), and five particles covering
92% of occurrences; the raw dump is outside the repository and is not read or
committed here. The required examples (`samplejgs` -> `sample은` on
`sin3-p2-basic`/`sin3-p2`; `dms` -> `은` on `dubeolsik`) are the task's
acceptance cases and become `engine-measured` when the implementation tests
run; this record does not claim they have run yet.

## Scope and invariants

The requirement is in `docs/SPEC-FRONTEND.md` §FE24 (2026-12-26 amendment);
this section fixes the mechanism's scope and the non-goals.

- **Active layer and feature gate.** Mixed candidates are generated and offered
  in the **Latin composing layer** under **autoswitch ON**, where the raw key
  run already has a Latin reading and the Latin candidate layer exists
  (ReqMode5/ReqMode14 OFF behaviour is unchanged; the Hangul composing layer
  does not add mixed stem+particle offers in this design — the issue scope
  names the Latin candidate layer). With autoswitch OFF there is no Latin
  candidate buffer, no mixed generation, no display and no FE25 round.
- **Candidate-only.** The mixed string is never auto-applied at the boundary
  or by ReqMode8. `samplejgs` typed and followed by a boundary still follows
  the existing boundary rule; the mixed candidate is an offered replacement
  the person chooses, exactly like the other FE24 candidates.
- **Selection does not change mode.** Choosing the mixed candidate commits the
  mixed text in the active Latin layer and leaves the input mode unchanged;
  the next key is still Latin. This follows the existing candidate mechanism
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
  recognition data; secure-field suppression of candidates and FE25 recording
  is unchanged.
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

Let `N` be the raw word-key count (`<= candidate_max_word_keys`, default 64)
and `K` be the number of keys in the log. The Latin layer builds its normal
same-language and opposite-language pools first, then, if the mixed rules are
loaded and present, runs one bounded split pass over the same raw key log:

```
if !autoswitch_on or !latin_layer or keys_bad or keys_unreliable: no mixed pool
if mixed rules absent/malformed or recognize-ko/particle data unavailable:
    no mixed pool (fail closed; existing pools continue)
if suppress_when_whole_recognized and (hm_recog_latin(whole_latin_reading)
        or hm_recog_korean(whole_korean_reading)):
    no mixed pool
for suffix_len = 1 .. min(mixed.max_suffix_keys, N-1)   # shortest suffix first
    k = N - suffix_len                                  # split index (prefix keys [0,k), suffix [k,N))
    if evaluated_splits >= mixed.max_splits: stop
    # prefix must be usable on the active Latin layout; suffix on active Hangul layout
    if any prefix key not in latin layout or any suffix key not in hangul layout:
        skip this split (fail closed for that split only)
    stem_reading = replay(prefix keys, latin_id) lower-cased
    if stem length < mixed.min_stem_len: skip
    stem_info = hm_recog_latin(stem_reading)
    if !stem_info.recognized: skip
    if stem_info.source_kind not in mixed.stem_sources: skip
    particle_reading = replay(suffix keys, hangul_id)
    particle_nfc = normalize to complete modern Hangul syllables (NFC)
    if replay produced any non-Hangul output, incomplete syllable, or no output: skip
    if particle syllable length > korean.max_ending_len: skip
    row = find_particle_row(particle_nfc, mixed.particle_attachment_classes)
    if no row: skip
    evaluated_splits++
    candidate = stem_reading + particle_nfc          # stored ASCII + NFD Hangul
    record (candidate, stem_info.source_kind, stem_count, row.count,
            split_index, suffix_len)
```

The prefix/suffix replay uses the existing layout replay mechanism
(`hunmin_ic_new` shadow on the requested layout; no state carries across the
split because the prefix is the Latin stem and the suffix starts a fresh
Hangul composition). The initial `particle_attachment_classes` is
`["nominal"]`: in `recognize-ko.bin` particle rows from `kfreq-particles`
carry nominal-only attachment classes, verbal endings carry
verb|adjective, and derivational suffix rows carry nominal|adverb, so a
declared nominal-only class set selects particle rows without a second stored
particle list. A row's recorded Korean allomorph condition is **not** evaluated
against the Latin stem: Latin orthography has no Korean coda class, and the
person already typed the keys that read as the intended particle form (`은`
for `jgs`, not an automatically chosen allomorph). The Korean condition data
remains authoritative for Korean recognition; this clause only records why it
is not applied to a Latin stem. The same data rules bound `min_stem_len`,
`max_splits`, `max_suffix_keys`, `max_candidates` and
`suppress_when_whole_recognized` (`recognize-rules.json` `mixed`; exact fields
in `docs/SPEC-SCHEMA.md` §Shared recognition data). Initial data values are
`min_stem_len=2`, `max_splits=8`, `max_suffix_keys=12`, `max_candidates=2` and
`suppress_when_whole_recognized=true`; if several matching particle rows share
a form, the highest data count is used deterministically.

Allowed stem sources are the shared recognizer's source kinds:
`dictionary` (`modes/en-US.json`), `command` (including command vocabulary and
deprecated symbol-prefixed command forms if present in the data),
`compound` (data-declared compounds such as `opencod` + ...), and `user`
(person-owned user dictionary). The data list is authoritative; narrowing it
(e.g. excluding symbol-prefixed commands) is a data edit, not an engine edit.

### Ambiguity, multiple splits, ranking and guards

- **Multiple valid splits.** A raw run can yield more than one valid
  `stem + particle` split (e.g. a shorter Latin stem with a longer particle
  form and a longer stem with a shorter particle form). Each valid split
  yields a candidate; results are deduplicated by candidate text (keeping the
  higher-precedence/higher-score record), sorted by the normal candidate score,
  and truncated to `mixed.max_candidates` before merging into the candidate
  vector. The shared sort then orders the merged list by score, frequency,
  edit cost and text exactly as today. No split is preferred by code; data
  weights, stem source precedence (`user > command > ending > compound >
  dictionary/lexicon > mixed > other` for identical-text dedupe only) and
  bounds decide.
- **Whole-reading guard.** When `suppress_when_whole_recognized` is true, the
  mixed pool is skipped when either whole reading of the raw run is already
  recognized by the shared recognizer (the active Latin reading or the
  opposite Korean reading). This avoids adding mixed offers to a run that is
  already a recognized word in either script; it is data-tunable for future
  measurement.
- **Candidate guards.** A mixed candidate is a composition candidate, not a
  typo: `kind = completion`, `cause = none`, `first_error = -1`,
  `edit_cost = 0`, `distance0 = 0`, no
  `HUNMIN_CANDIDATE_GUARD_DIST0_FIRST_ENTRY` bit (so it is display-eligible
  under `candidate_show_exact=0`), `opposite = 0`, `language = latin`. Existing
  `candidate_guard_suppress_valid` and `candidate_min_margin_milli` guards
  operate on the merged list unchanged.
- **Compatibility with existing pools.** The mixed pool is additive to the
  existing Latin completion/typo/command/compound and opposite-language Korean
  pools from `docs/DESIGN-AUTOSWITCH-CANDIDATES.md` §4.2; it does not replace or
  rewrite them. It uses the same list cap (`candidate_max`), shown mapping
  (`candidate_shown_count/index`), confidence formula and selection target.
  If the whole Latin reading is an exact same-language word, that entry keeps
  its `DIST0_FIRST` ordering/guard and the mixed candidate can still be
  offered only when the data guard allows it; with the default
  `suppress_when_whole_recognized=true` it is not offered for that word.
  With autoswitch ON and Latin layer, absent/blocked `mixed` data simply adds
  no mixed entries and leaves all existing Latin/opposite candidates unchanged.
  With autoswitch OFF, none of this runs.
- **Ranking and features.** Mixed candidates are scored in the active Latin
  layer's completion profile using the existing score form
  `a*context + b*frequency + d*recent - g*edit_cost` with the profile's new
  finite `mixed_weight` and `mixed_bias` (absent = 0.0) added as the source
  adjustment; `context = 0`, `recent = 0`, `edit_cost = 0` (data-declared
  neutral backoff, no personal/Korean word id), and
  `frequency = ln(1 + sqrt(stem_count * particle_count))` where
  `stem_count` is the shared Latin source count (the existing token count or 1
  when the source has no count) and `particle_count` is the particle row's
  data count. This is a provisional data feature, not a claimed corpus
  probability; the `frequency` feature bit is set with that value and
  canonical zero/clear bits follow the existing feature contract
  (`docs/DESIGN-AUTOSWITCH-CANDIDATES.md` §4.3). The existing
  `relative-shown-softmax-v2` confidence formula is used unchanged over the
  shown candidates. Mixed candidates have no Korean global word id and do not
  enter the personal-provider Korean-word map.

## Data contract changes

All exact files, fields, bounds, provenance and doctor checks are recorded in
`docs/SPEC-SCHEMA.md` §Shared recognition data (2026-12-26 mixed rules
paragraph). Summary of what changes in `libhunmin/data/candidate/`:

| file | change in this design |
|---|---|
| `recognize-rules.json` | Add optional `mixed` object: `particle_attachment_classes`, `stem_sources`, `min_stem_len` (initial 2), `max_splits` (8), `max_suffix_keys` (12), `max_candidates` (2), `suppress_when_whole_recognized` (true). Schema string/version stay `hunmin.candidate-recognize-rules/1` and `1`; absent means disabled. Builder writes it; doctor validates classes/sources, finite in-range bounds, booleans, and that matching particle rows exist in `recognize-ko.bin`. |
| `recognize-ko.bin` | No format change and no new file. The contract now states what the builder already writes: particle rows from `kfreq-particles` carry nominal-only attachment classes, verbal endings carry verb\|adjective, derivational suffix rows carry nominal\|adverb; mixed rules select particle rows by declared attachment-class set. `meta.json` records the derived particle-row count and mixed rules under the same logical sources/hashes. No new corpus, source or licence term. |
| `ranking.json` | Add optional finite `mixed_weight` and `mixed_bias` numbers to every profile; builder writes initial values (0.0 unless measured otherwise); absent defaults to 0.0 for older data/readers. Schema/version and existing `source_weights`/`source_biases` maps are unchanged (no `source_weights["mixed"]` key, so an old engine/doctor reading rebuilt data does not reject the file). |
| `meta.json` / `LICENSE.md` | Builder regenerates provenance: existing logical source ids/hashes, mixed rule fields and particle-row count; no machine-local paths, no raw text. Licence terms unchanged (kfreq/KOGL Type 1 already recorded). |
| layout data (`libhunmin/data/layouts/`) | Unchanged. The mixed split's particle key mapping is derived at runtime by replaying suffix keys on the active Hangul layout; no per-layout particle key map is stored or hand-edited. |

Cap and compatibility rules:

- `recognize-rules.json` stays under the existing 512 KiB cap; mixed forms are
  not stored in the rules file. `recognize-ko.bin` stays under the existing
  8 MiB / 500,000-entry caps; no recognized/derived artifact grows. The
  builder does not add any word or particle list; existing metadata counts gain
  the derived particle count only.
- Older data with no `mixed` object: new engine disables mixed candidates for
  that data (existing recognition/candidates continue); committed data must
  carry `mixed` after the builder run and doctor requires it for the committed
  candidate directory. New data with the optional rules/ranking fields: older
  engine/doctor ignores the unknown optional fields (no `source_weights` key
  change), so no forced package-order break; only the new engine generates
  mixed candidates.
- Malformed/absent `mixed` fields fail closed for mixed candidates (the
  rules group is parsed as optional and treated as disabled on any invalid
  value); the doctor rejects malformed committed data. A missing/broken
  `recognize-ko.bin` or recognition rules still follows the existing
  per-source fail-closed/data-gate rules; nothing here weakens them.

## Candidate metadata, FE25 and replacement span

Map the mixed candidate onto the existing candidate entry and API surface
without a new ABI symbol:

| property | value / mechanism |
|---|---|
| text | canonical lower-case Latin stem (as recognition returns it) + Hangul particle in the engine's NFD commitment normal form. `candidate_text` returns that representation; the existing frontend `hunmin_text_precompose` display/commit paths compose the Hangul suffix while leaving the Latin prefix unchanged (`sample은`). |
| `language` | `"latin"` (the active composing-layer language; this is what keeps selection in the current mode, consistent with the FE25 `cl` convention below). |
| `source_kind` | `"mixed"` (new closed value; `candidate_source_kind` returns it; existing values unchanged). |
| `opposite` | `0` (not an opposite-language candidate; active language equals layer language). |
| `kind` / `cause` / `first_error` | `completion` / `none` / `-1`; `ed=0`, `ew=0` completion metadata as FE25 requires. |
| guard | `0` (no `DIST0_FIRST_ENTRY`; display-eligible by default); `distance0=0`. |
| features / score | `frequency=ln(1+sqrt(stem_count*particle_count))` (bit set), `context=0`, `recent=0`, `edit_cost=0`, profile `mixed_weight`/`mixed_bias`; confidence uses unchanged `relative-shown-softmax-v2`. |
| identity | virtual candidate identity `(language=latin, source=mixed, text hash/bytes)`, no Korean global word id, no personal-provider word map entry. |
| context ring | not inserted (Latin layer; existing `hm_cand_on_choose_done` adds only in Hangul layer; mixed chosen text is also not Korean context). |

**Replacement span and delivery.** In the Latin layer, the layer holds the
whole Latin composing word in word-unit/native delivery and `client_prefix`
may hold delivered characters under TSF interim/partial delivery. The existing
UTF-8 code-point prefix rule filters candidates that do not begin with the
delivered prefix and, on choose, returns only the remainder after that prefix;
it is applied unchanged to the mixed text (the mixed text starts with the
Latin stem, so a delivered prefix that reaches into the particle keys filters
the candidate out and no delivered text is rewritten). With no replaceable
layer-held span, no mixed candidate is shown, the same FE24 replacement-span
limitation as all other candidates. On choose, the mixed candidate's
`language` equals the active Latin layer, so `candidate_choose` clears state,
commits the mixed text, adds nothing to the Korean context ring, sets no
pending judgement, and the frontend's membership/delivery path commits the
text in the current mode (FE5/FE18/FE23 unchanged). No rewrite of delivered
text occurs.

**FE25 representation.** Record v2 and the ring layout stay unchanged; the
only schema extension is the closed `ck` source-kind value `mixed` (FE25
2026-12-26 amendment):

- `mode=latin` (the Latin layer), `cl=latin`, `co=0`, `ck=mixed`,
  `mc=none`; `oc=kept` on selection with `cl == mode` already requires
  `mc=none`. `lay` keeps the existing Hangul-layout/keypad-definition contract
  and `llay` remains the required Latin layout id in Latin rounds.
  `ok=completion`, `cause=none`, `eu=none`, `ei=255`, `ep=none`, `ew=0`,
  `ed=0`; confidence `cf`/`cv` and shown-rank/count mapping unchanged.
- `th`/`sh`/`fh` hash the typed/mixed/final text with the existing NF/HMAC
  (normalisation composes Hangul, leaves Latin; no raw text stored);
  outcomes (`kept`, `dismissed`, `retyped`, `not-chosen`, `mode-switched`,
  `unknown`, `not-shown`) follow the existing state machine. A mixed selection
  never produces `mc=hangul`/`latin` and is never recorded as a mode-switched
  switch.
- All C, Kotlin and Python writers/validators/readers plus the one shared
  schema fixture gain `mixed` in their candidate-kind allowlists together and
  tests pin byte-identical render/parse. Old v2 readers reject the unknown
  `ck=mixed` value (fail closed) rather than misread the record; record layout
  and version stay v2 because no field is added/reordered and `mixed` is a
  closed-enum extension. Count-only reporting accepts the `mixed` bucket in
  `by_candidate_kind`; no raw text or new privacy surface is added.

## ReqMode8 interaction and mode-switch rules

- **No formula amendment, candidate-only.** ReqMode8's boundary formula
  (`english_valid`/`hangul_valid` from whole-reading recognition) is unchanged.
  A mixed split is not a reading passed to that formula; `samplejgs` is not
  converted at a boundary and is not automatically delivered as `sample은`.
  `docs/SPEC-MODES.md` §ReqMode8 carries only the pointer to the FE24 amendment;
  the requirement text has one home in FE24. The boundary decision remains the
  existing one-sided switch and no-silent-replacement rule; the mixed candidate
  appears only in the Latin layer's candidate window while composing.
- **Boundary and selection ordering.** When a boundary key arrives while the
  mixed candidate is showing, the normal boundary path commits the typed word
  per ReqMode8/current mode and clears the candidate list; a boundary key never
  selects a candidate. Selection keys/tap follow the existing FE24 selected
  path: choose (returns mixed commit text and no pending judgement) -> deliver
  -> FE25 kept settlement with `mc=none`; no mode switch, no `take_judgement`
  value, and the next key uses the same Latin mode (ReqMode10 is not triggered).
  Backspace makes the key log unreliable and suppresses the candidate as
  today; stale/suspended/Hanja states follow existing FE24 behavior.
- **Guards unchanged.** ReqMode9 (three-key guard for automatic switching),
  ReqMode10 (non-retroactivity), ReqMode13 (one engine-owned ON state and data
  gate) and ReqMode14 (OFF identity) are untouched. The mixed pool is gated by
  autoswitch ON in the Latin layer exactly as the rest of the Latin candidate
  layer; missing/malformed `mixed` rules do not turn autoswitch off, only the
  mixed offer fails closed. If a person chooses a mixed candidate, the typed
  Latin text is replaced only by that explicit choice; declining leaves it.
- **No maintainer ruling is required for this design's boundary choice**
  because the maintainer direction recorded in FE24 and the issue scope place
  this work in the shared candidate layer (candidate-only, no auto-apply, no
  mode change). Whether the maintainer later wants boundary-time mixed delivery
  would be a separate ReqMode8 ruling and is out of scope here.

## Frontend presentation and security

The shared candidate front end and delivery paths already consume candidate
text/source/language/opposite and the engine's shown mapping; the mixed
candidate adds no new UI surface or per-frontend logic:

- **Common presentation (fcitx5, IBus, TSF shared glue):** the candidate text
  is precomposed by the existing frontend precompose helper, so `sample은`
  renders in the existing candidate lists/windows; `source_kind="mixed"` and
  the completion kind cause no special frontend branch. Selection via the
  configured FE24 keys (default F1/F2 for displayed ranks 0/1, tap/click)
  calls `candidate_choose`, delivers the mixed text through the existing
  commit/precompose path, records FE25 with the v2 `mixed` mapping, and leaves
  mode/layout unchanged. No mode-switch toast or toggle path is invoked
  because the engine returns no pending judgement.
- **TSF:** the existing ON candidate path (data present/prepared) displays the
  mixed row in the existing suggestion window; `ChooseSuggestion` and the
  accepted/queued/interim paths use `candidate_choose` and deliver the mixed
  text with the existing span rules; the OFF English passthrough remains
  untouched and no mixed candidate/FE25 exists with autoswitch OFF.
- **Android:** the on-screen keypad's shared candidate strip on the English
  TEXT page with autoswitch ON displays and taps the mixed candidate; tap
  commits the mixed text and stays on the English page (no language toggle, no
  toast); `CandidateSurface`/`SuggestionMapping` carry the `mixed` source-kind
  string and v2 record fields; the physical-keyboard candidate surface and
  hardware selection keys remain out of scope (KP27); secure/PASSWORD/RAW and
  `!hintForcedEnglish` suppression remain in the existing candidate
  active/refresh/choose paths; OFF English page remains unchanged.
- **Security and disabled paths:** secure fields suppress candidate display,
  mixed generation/choose and FE25 recording exactly as for other candidates;
  Hanja/FE21 suspends/hides and resumes; FE23 focus changes settle/clear; data
  absent/broken disables only the mixed offer; autoswitch OFF disables the
  entire Latin candidate path (ReqMode5/14 unchanged); no new config row,
  asset, user-word write or raw-text storage is added. `FE11` ownership and the
  existing `check-frontend-invariants.py` checks apply; adapter changes are
  limited to the candidate frontend/shared mapping and tests, not script/word
  logic.

## Tests, fixtures, measurements and budget

No tests are added by this design phase; the implementation extends existing
targets rather than registering new ctest ids, so the per-test time budget
impact is only added cases inside existing binaries. Before registering any
new test, run `tools/ci-time-budget.sh build` on a configured build tree and
record the before/after; the design phase has no build directory (`build/`
absent), so the build/test commands below are the implementation plan, not
measurements made here.

**Engine/unit (`engine-candidate-model` — `libhunmin/tests/candidate-model-test.cpp`; extend existing targets):**

- Required cases: `samplejgs` in the Latin layer on `sin3-p2-basic` and
  `sin3-p2` (layout pair with `us-qwerty`) yields a candidate whose
  precomposed text is `sample은`, `source_kind=="mixed"`, `language=="latin"`,
  `opposite==0`, `kind=="completion"`, `cause=="none"`, no `DIST0` guard; the
  `sampledms` case on `dubeolsik` yields `sample은` (`dms` reads `은` on
  `dubeolsik`). Verify with a fixture/staged layout test that the key mapping is
  derived from layout data (alter a scratch layout's key row and observe the
  split changes; no hardcoded key map).
- Negative/bounds: unknown Latin stem (`zzzqjgs` or staged empty dictionary),
  suffix that is an ending/derivation rather than a particle-class row, bare
  suffix with no recognized stem, suffix not on the Hangul layout key map,
  suffix with incomplete jamo, whole-reading recognized guard,
  `suppress_when_whole_recognized` true/false, `min_stem_len`, `max_splits`,
  `max_suffix_keys`, `max_candidates`, absent/malformed `mixed` rules
  (existing candidates still work), older data without `mixed`/ranking mixed
  fields (disabled/default 0), missing `recognize-ko.bin` fail-closed; no
  hardcoded word/particle list check through a staged custom
  `recognize-rules.json`/`recognize-ko.bin` where the particle form/class is
  changed and the candidate follows the data.
- Selection: `candidate_choose` on the mixed candidate returns the precomposed
  mixed commit text, `take_judgement()==-1`, layer language remains Latin,
  context ring has no inserted mixed word, next key still Latin; a boundary
  without selection does not auto-convert `samplejgs` to `sample은`; autoswitch
  OFF produces no mixed candidate and keeps ReqMode5/ReqMode14 identity.
- Metadata/scoring: ranked with existing Latin/opposite candidates, shown
  mapping/confidence unchanged, `mixed_weight`/`mixed_bias` applied and absent
  default 0.0, source-kind precedence/dedupe for multiple splits, caps.

**Data/doctor/fixtures:**

- `schema-contract` (`PYTHONUTF8=1 python3 tools/doctor.py libhunmin/data`)
  and `candidate-fixture-check` (`PYTHONUTF8=1 python3 tools/candidate-fixture-check.py`)
  updated to validate the `mixed` rules object/bounds/class+source vocabulary,
  ranking `mixed_weight`/`mixed_bias`, derived particle-row count/meta and the
  existing no-machine-path/no-raw-text rules; builder selfcheck covers mixed
  rules emission and deterministic rebuild (no new source, no artifact size
  growth beyond metadata/rules).
- Synthetic fixture `libhunmin/tests/fixtures/candidate/` updated with the
  mixed rules/fields (and a disabled fixture for absent behavior) and kept
  outside `libhunmin/data/`.

**FE25/schema (`suggestion-record-vector`, `suggestion-record-selfcheck`,
Android unit tests):**

- Add positive `ck=mixed` record fixture vectors for C/Kotlin/Python writers/
  validators/readers (`cl=latin`, `co=0`, `ck=mixed`, `mc=none`, completion
  fields, `by_candidate_kind.mixed` count-only report); negative unknown-`ck`
  and old-v2-reader fail-closed assertions; verify no field/version/ring layout
  change and privacy/scan/opt-out checks remain green. `SuggestionMappingTest`
  and `CandidateSurfaceTest` cover Android source-kind/record field mapping.

**Frontend shared paths:**

- `candidate-frontend` (Linux shared glue + fcitx5/IBus through their existing
  tests `engine-d2-ui`, `engine-d1-ibus`, `engine-d2-ibus-ui`): mixed row shows
  precomposed `sample은`, F1/F2/configured selection or tap commits mixed text
  with no mode change, FE25 `ck=mixed`/`mc=none`, secure and OFF paths suppress;
  Linux tiers are environment-bound to the paired Linux environments on this
  host (`Bonkeun-Desktop`/`lancolga-remote`), not measured here.
- `tsf-test`: ON candidate window shows/selects the mixed row through the
  normal shared path, accepted/queued/interim deliver mixed text without mode
  switch, OFF passthrough identity, data-absent path, secure suppression; live
  installed TSF trial `[person]` remains environment-bound.
- `engine-android-e1` (unit JNI/candidate surface) covers shared strip
  presentation, tap commit/no mode change, source kind/record mapping,
  secure/PASSWORD/RAW/`!hintForcedEnglish` and autoswitch ON/OFF gates; the
  emulator round (`engine-android-e2e`) and any physical-device round are
  environment-bound `[AVD]`/`[device]` and reported as pending/measured
  separately.

**Measurements and budget:**

- Reproduce the required cases and count coverage/false offers on public
  held-out text with external corpus paths only (the §1.5 dump window is
  outside the repository; `tools/modes-mixed-tokens.py` is the reference
  population probe), plus the fixed acceptance cases; report counts with
  evidence grades on issue #339. Measure candidate refresh p50/p95 latency
  before/after the added split pass on this PC and on a device `[device]`;
  the target remains the existing per-keystroke budget (no new key-path
  workload outside bounded split enumeration). Run
  `tools/ci-time-budget.sh build` before registering tests and
  `ctest --test-dir build -j16 -LE slow` green at implementation; the design
  phase runs only the docs checks (`tools/req-map-check.py` and
  `tools/docs-lint.py`) because no build tree exists.

## Open items and validation

Design validation before implementation is requested for these points; none
blocks writing the design record, and the issue scope already fixes the main
boundary choice:

1. **FE25 enum extension shape.** The record keeps `v=2` and adds the closed
   `ck=mixed` value (no field/layout change; old v2 readers fail closed on the
   unknown value). Confirm this is preferred over a record schema `v=3` bump
   by the FE25/schema owner; if a v3 is required, the same value moves into
   that version without changing this design's fields.
2. **Mixed `cl` convention.** `cl=latin`, `co=0`, `mc=none` ties the mixed
   record to the active composing layer so the existing mode-switch validation
   and no-mode-change rule hold. Confirm the FE25 owner accepts this
   convention (a future `cl=mixed` would require its own mode/opposite rule and
   a schema change).
3. **Scope of layers.** This design offers mixed candidates in the Latin
   composing layer only, matching the issue's parenthetical "(Latin candidate
   layer)". If the maintainer also wants them offered while composing in the
   Hangul layer, that is a follow-up extension (selection would then need an
   explicit no-mode-change review).
4. **Stem-source list.** Initial data allows `dictionary`, `command`, `compound`
   and `user`, including symbol-prefixed command forms if their source kind is
   `command`; whether symbol-prefixed forms should be excluded is a data list
   edit/tuning decision, not a code change.
5. **Measurements still open after implementation:** coverage/false-offer rates
   and latency on this PC and `[device]`, the existing #308 final show/select
   policy (trial defaults apply; no new rule is added here), and the
   environment-bound `[person]`/`[device]`/paired-Linux frontend checks listed
   above. No raw corpus or personal log is used or committed in this design.
