# DESIGN-AUTOSWITCH-CANDIDATES — shared word recognition, autoswitch linkage and cross-script candidates (issue #482)

Status: **design proposal for issue #482, 2026-12-21; this revision is written before
design validation and changes no code, data file or ruling.** Requirement text lives
only in the SPECs: `docs/SPEC-MODES.md` §ReqMode8 (validity and autoswitch/candidate
link), `docs/SPEC-FRONTEND.md` §FE24 (shared candidate model, cross-script/command
candidates, default display, confidence, selection trial) and §FE25 (record schema
extension), `docs/SPEC-SCHEMA.md` §Shared recognition data (data contract), and
`docs/SPEC-ANDROID-KEYPAD.md` §KP27 (Android presentation). This document is the
mechanism for all of those. The existing candidate engine design is
`docs/DESIGN-CANDIDATE-MODEL.md` (§11 covers the merged #456/#467 interface); the
record design is `docs/DESIGN-SUGGESTION-RECORD.md`; the measurement record behind
script/intent ranking is `docs/INTENT-RANKING.md` (#424, #445).

Evidence grades follow `docs/MODES-MEASUREMENT.md` §5 rule 7 (`engine-measured`,
`readable-prior-art`, `reported`, `unverifiable-here`). The issue #482 premise
records `engine-measured` readings on the current engine — on `sin3-p2`,
`opencode` reads `찹세칩` (NFD `ᄎᆞᆸ세칩`), `hello` reads `내쭈`, `/quit` reads
`컈듴`; they were not re-run by this design task because this worktree has no build
recording them. Numbers marked *measure to fill* are design targets, not measurements.

## 1. Scope, invariants and out of scope

The requirement is the maintainer direction of 2026-12-21 quoted in
`docs/SPEC-MODES.md` §ReqMode8 and `docs/SPEC-FRONTEND.md` §FE24: link Korean/Latin
automatic switching (`ReqMode8`) with the candidate window; show plausible
expressions by default, including typo corrections and opposite-language candidates
with confidence; recognise `opencode`, `/quit` and ordinary words from public data;
compose Korean endings/particles; select with digits `1`/`2` while the candidate
window is open. The recorded gap is that `hangul_valid` is structural only, the
English source is `en_US` alone, and the candidate data is Korean-only, so well-formed
Hangul readings never switch and `opencode`/`/quit` are unrecognised.

This design is constrained by `ReqMode3`/`FE2` (one rule in the engine; frontends
obey the classifier), `FE3` (no frontend word buffer), `FE4`/`FE5`/`FE18` (one
delivery per word, commit units, Backspace edits the word), `FE14` (data terms travel
with data), `FE15` (append-only ABI), `FE21` (Hanja coexistence), `FE23` (focus clears
per-document state), `FE25` (suggestion-record security and bounded storage), and
`FE11` (thin frontends). `ReqMode7` (symmetric ambiguity rule), `ReqMode9` (three-key
guard), `ReqMode10` (no retroactive switching), `ReqMode13` (engine-owned autoswitch
state and data gate), `ReqMode14` (OFF identity) and `ReqMode15` (switch costs no
word) remain in force.

Out of scope for this design: silently replacing typed text other than ReqMode8's
clear one-sided boundary decision; the final `#308` display/selection policy beyond
the recorded trial defaults; unrelated layouts or UI redesign; splitting the issue;
shipping raw corpora or personal text; any per-layout branch in core code.

## 2. Shared word recognition: model, data and algorithms

### 2.1 One recognition model for both readings and candidates

Recognition is an engine-owned, context-cached service (`libhunmin`), loaded through
the same data-directory discovery (`hm_data_dirs`) as the candidate and Hanja tables.
It is queried with a reading string and the layer's user words. It returns:

```
recognition result:
  recognized  bool                 -- "this reading is a word/form under the data"
  sources     bit/enum set         -- dictionary, lexicon, command, symbol-command,
                                      compound, ending/particle, user, learned
  parts       optional decomposition -- stemming/compound/ending split for tests/diagnostics
```

There is no per-frontend copy of the recogniser. The same query answers `ReqMode8`'s
two validities and supplies the candidate model's candidate pools. Data is loaded
lazily per `hunmin_ctx` and prepared off the key path (same lifetime as candidate
data); a missing, malformed or newer source fails closed (that source contributes no
recognition; a required source missing disables autoswitch through the existing B3
data gate). The recogniser does not change composing state and performs no I/O on
the key path.

Data sources are split by licence as required by `FE14` and the 2026-12-21 AI Hub
ruling recorded in `docs/DESIGN-CANDIDATE-MODEL.md` §4.1:

| source | what recognition uses | terms / isolation |
|---|---|---|
| `libhunmin/data/modes/en-US.json` + runtime user dictionary | English dictionary (`en_US`, existing SCOWL/BSD artefact; user words person-owned) | already separate distribution (B3), `LICENSE.md`/`meta.json` in `modes/` |
| `libhunmin/data/candidate/lexicon.bin` | 214,493 Korean lexical forms (existing committed artefact, public training split) | candidate artifact's `LICENSE.md`/`meta.json`, attribution for Korean Wikipedia (CC BY-SA 4.0/GFDL), AI Hub (2026-12-21 ruling), National Institute of Korean Language 2003 survey (KOGL Type 1), tldr (CC-BY 4.0); derived counts/forms only, raw corpora excluded |
| `libhunmin/data/candidate/recognize-latin.bin` (new) | Linux command vocabulary and public Latin source/frequency forms; dictionary membership stays in `modes/en-US.json` | derived from public corpora in `docs/INTENT-RANKING.md` §3.1 (tldr clear CC-BY 4.0/MIT; permissive code/doc corpora; AI Hub under the same ruling; man-pages synopsis tokens only after per-source terms are recorded); no raw corpora |
| `libhunmin/data/candidate/recognize-ko.bin` (new) | Korean ending/particle forms and stem-class/allomorph rules, derived from public Korean sources (`kfreq-particles`/`kfreq-endings` rows in the existing training counts; `krdict` part-of-speech/forms if the derivation ships; public Korean aggregate counts for coverage) | KOGL Type 1 / CC-BY-SA 2.0 KR terms recorded in the candidate artifact's `LICENSE.md`/`meta.json`; CC-BY-SA-derived tables stay isolated with attribution and ShareAlike notice; raw dictionary XML/corpora stay outside the repository |
| `libhunmin/data/candidate/recognize-rules.json` (new) | shapes, symbol-prefix list, compound bounds, Korean attachment/allomorph rules | ruled/method data written by the builder; provenance in `meta.json`; doctor-validated |
| person-owned user dictionary / learned word store | added or learned words, Hangul/Latin/command forms | outside the repository and packages; never written by the engine; reset clears; not in FE25 ring |

The existing `krdict` extraction is Hanja-origin only (33,184 entries with POS,
meanings and categories; CC-BY-SA 2.0 KR in `libhunmin/data/krdict/`). The source dump
also contains Korean-origin entries; any POS/stem-class table derived from it is
CC-BY-SA and must keep attribution/ShareAlike terms recorded. The first feasible data
set can use the existing Korean lexicon plus `kfreq`-derived particles/endings; a
POS-class expansion from `krdict` is added only if the coverage measurement (§2.5)
shows it buys recognition recall, and its derivation is recorded in `meta.json`.
This is a data-source/coverage decision to validate before implementation.

### 2.2 Latin reading recognition

The Latin reading is the engine's existing replay of the word keys on the active
Latin layout. The canonical key log keeps physical tokens, so on `sin3-p2` the
physical `/` key is a layout key that emits the jamo `ᄏ` (or its variant) while its
US-QWERTY reading is `/`; `q u i t` then give the Latin reading `/quit` and the
Hangul reading `컈듴`. The candidate key log already accepts keys present in the
layout's key map (`docs/SPEC-SCHEMA.md` "Canonical key token"); the Latin reading is
therefore a string, not a per-layout lookup, for recognition and Latin candidate
search.

Latin shapes and rules are data in `recognize-rules.json`:

- **Word shape:** lowercase ASCII letters with internal `'`/`-`, matching the
  existing English dictionary shape; lookup folds ASCII case. This covers `hello`
  and dictionary/user words.
- **Command token shape:** `[a-z][a-z0-9._+-]*` (data-defined in rules; doctor
  checks the regex/grammar and the data file's forms). The command vocabulary in
  `recognize-latin.bin` carries command/word forms and counts from public sources.
- **Symbol-prefixed command forms:** a prefix in the data-declared symbol-prefix
  list (initial `[/]`) followed by a suffix whose length meets a data-declared
  minimum and whose suffix is recognised by one of the data-declared allowed classes
  (initial: command vocabulary, English dictionary, user/learned words). `/quit` is
  therefore recognised because the data declares `/` and recognises `quit`; there is
  no `quit` or `/quit` string in engine code. `/xyzzy` fails closed. The bounds are
  measured for false-recognition on wrong-mode readings (§2.5).
- **Compound/composed words:** if exact lookup fails, a bounded dynamic-programming
  segmentation over the reading tries 2..`compound.max_parts` parts, each at least
  `compound.min_part_len` characters, total at most `compound.max_len`, each part
  recognised by dictionary, command vocabulary, user or learned words (not a nested
  compound beyond the bound). `opencode` is recognised from `open` + `code` (both
  dictionary forms) with no code list; a whole form added to the user dictionary is
  recognised directly and records `user`.
- **User/learned words:** the person-owned user dictionary (existing plain-text
  path/API extended to Hangul, Latin and command forms) and learned forms persisted
  only in the person's own store are exact recognition sources. FE25 personal state
  is hashed and holds no raw text, so it does not by itself make an unknown raw word
  valid; it supplies recency/frequency and confidence calibration for words already
  present in public/user data. Any learned new word must be materialised into the
  user word store first (explicit or opt-in path); the FE25 ring remains hash-only.

Recognition checks are ordered by cost: shape check, user/learned exact, dictionary
hash lookup, command sorted lookup, symbol-prefix rule, then bounded compound DP.
Fail-closed rules apply to every source independently.

### 2.3 Korean reading recognition and ending/particle composition

The Korean reading is the engine's replay of the keys on the active Hangul layout
(NFD conjoining jamo, compared in NFC/composed form against data). The Korean
lexicon (`lexicon.bin`, optionally augmented by a measured `krdict`-derived form
list in data) is the lexical base.

- **Exact lexical lookup:** any lexicon form, user word or learned Korean word is
  recognised (`lexicon`/`user`/`learned`).
- **Ending/particle (josa/eomi) composition:** if exact lookup fails, the reading is
  decomposed with data rules from `recognize-ko.bin` + `recognize-rules.json`.
  `recognize-ko.bin` stores ending/particle forms with attachment classes, counts
  and generic condition/class identifiers; `recognize-rules.json` stores the
  generic condition vocabulary (final-consonant present/absent, stem class,
  irregular class, vowel harmony, contraction) and bounds (`max_ending_len`,
  `max_attachments`). The engine implements the generic predicate evaluator only;
  forms and allowed class combinations are data. For a candidate suffix match of at
  most the bounded length, the remaining stem must be a recognised Korean lexicon/
  user/learned word whose class accepts that ending/particle, and the allomorph rule
  must hold; at most `max_attachments` suffixes are tried. This recognizes e.g.
  `학교에서` (stem + particle) and inflected forms the data covers, while rejecting a
  syntactically well-formed but lexically unknown syllable string such as the
  current `찹세칩`/`컈듴` readings unless the data really contains a decomposition.
- **First data feasibility:** `kfreq-particles` (155) and `kfreq-endings` (521) forms
  already exist in the training counts; they seed the data tables. Stems need
  attachment class/POS for ending attachment; the existing lexicon has no POS in
  `lexicon.bin`. The builder derives a stem-class table from public dictionary/POS
  data (krdict if used, with CC-BY-SA terms recorded) or conservatively restricts
  ending attachment to classes the data can prove; coverage and false-valid rate are
  measured before claiming coverage. Full irregular conjugation is not assumed; it
  is added as data rules only where measured.
- **옛한글 layouts:** the existing layout-derived widened shape rule remains the
  fallback for readings containing archaic jamo on a layout with `old_hangul` set;
  modern readings still go through lexical/ending recognition. This preserves the
  2026-11-01 old-Hangul option without making structural syllables the modern rule.

### 2.4 Recognition data contract, provenance and doctor

The data files and their schema requirements are in `docs/SPEC-SCHEMA.md`
§Shared recognition data. The builder (a new tool; path chosen by implementation)
reads source paths passed as arguments, computes and records input SHA-256s,
method, counts, rejected/excluded counts and what the artefact does not represent,
writes deterministic sorted files and writes `meta.json` and `LICENSE.md` itself; an
artefact without retrievable provenance is not evidence. Raw corpora, sentences,
per-source token lists and personal text stay outside the repository and packages.
The data doctor extends `check_candidate` to validate schemas/versions, required
meta/licence keys, shapes, sorted/unique keys, bounds/ranges, cross-file references
and absence of raw-text fields; `schema-contract` and `candidate-fixture-check` gate
it. Missing/malformed/newer data fails closed; the autoswitch data gate requires the
required recognition sources to be present before `autoswitch` can be enabled
(ReqMode13/B3). User dictionary files remain outside `libhunmin/data/`.

### 2.5 Recognition measurements

All corpus paths are arguments and raw corpora are not committed. Measurements use
the existing public round-6 held-out split (document-level, seed 451, proportion
0.2) and public command/code corpora from `docs/INTENT-RANKING.md` §3.1, never the
maintainer's personal log or mail (that log remains evaluation-only for script
ranking, not training here):

1. **Coverage by source:** Korean lexical recall on held-out Korean word forms,
   recall after ending/particle composition on held-out inflected forms, English
   dictionary recall on held-out English words, command recall on held-out tldr
   command names/synopsis tokens, compound recall on concatenated dictionary pairs
   (including `opencode` controlled fixture), and user/learned-word recall.
2. **Wrong-mode false recognition (ambiguity measure):** run the recogniser on the
   opposite-layout reading of held-out tokens in both directions (`sin3-p2`,
   `sin3-p2-basic`, `dubeolsik` where applicable): Hangul readings of Latin tokens
   and Latin readings of Korean tokens. Report false-valid rate and both/neither
   rate; this is the quantity that determines misfires under ReqMode8 and candidate
   overload. A high false-valid rate for a rule (for example a too-permissive
   `/`+word or compound bound) moves the bound in data, not a code list.
3. **Fixed reproduction:** `opencode` → Latin recognised (compound/user), Hangul
   reading `찹세칩` not recognised; `/quit` → Latin recognised (symbol-command),
   `컈듴` not; `hello` → dictionary recognised, `내쭈` not; Korean `안녕` → Korean
   recognised, `dkssud` not; both-valid and neither-valid control cases. Run through
   the engine/simulator and tool selfcheck, not a Python reimplementation.
4. **Performance/size:** recognition query p50/p95 µs per boundary; candidate
   refresh p50/p95 ms per key against the existing PC targets (p50 ≤0.5 ms,
   p95 ≤2 ms) and data load/memory delta; device numbers are `[device]` pending.
   Budgets in `tools/ci-time-budget.sh` are measured before registering new tests.

The measured values and commands are recorded in a measurement section of this
document (or `docs/MODES-MEASUREMENT.md` if the measurement is a modes measurement)
when the implementation/measurement task runs.

## 3. ReqMode8 validity algorithm and autoswitch/candidate event ordering

### 3.1 Validity and switch rule

At the boundary the engine already has both readings (`latin_out` from replaying
the key log on the Latin layout; the Hangul reading is the layer word/`hangul_out`
for the symmetric line). Replace the old predicates with the shared recogniser:

```
english_valid = recognize_latin(latin_reading, layer_user_words, personal_state)
hangul_valid  = recognize_korean(korean_reading, layer_user_words, personal_state)

if active mode == Hangul:
    if english_valid and not hangul_valid: deliver latin_reading; judge = LATIN
    else:                                   deliver korean_reading; judge = -1 (stays Hangul)
if active mode == Latin:
    if hangul_valid and not english_valid: deliver korean_reading; judge = HANGUL
    else:                                   deliver latin_reading; judge = -1 (stays Latin)
```

`both valid` and `both invalid` therefore keep the current mode and deliver its
reading, exactly ReqMode7/ReqMode8's "no silent change" half. The candidate window
is the presentation of alternatives in those cases (§4); selecting one is the
explicit choice. The existing gates stay in the same order:

- `autoswitch` must be ON, `latin_id` present, ReqMode9's `JUDGE_MIN_KEYS`
  (three key inputs) applies before either validity, and `hm_wordset_ready` /
  recognition data readiness gates; missing data fails closed (never switch, never
  call everything recognised).
- `keys_unreliable`/FE18 Backspace abstains for the rest of the edited word.
- `judge_timing`/`judge_hold` per-key display uses the same recognition validities
  and the same one-sided condition; display never changes delivered text or mode
  (ReqMode10).
- ReqMode14 off identity and ReqMode15 remain: the switch only changes delivery and
  mode; OFF/disabled paths do not call recognition.

### 3.2 Boundary event ordering

The existing layer order is kept, with recognition queries where the wordset lookups
were:

1. key is classified (shared classifier; selection keys are handled before feed —
   §5). If the key is a boundary key, `boundary()` flushes the in-flight syllable,
   takes both readings before `keys_clear`, queries recognition, evaluates the
   formula, clears keys/word, invalidates the candidate list, commits the judged or
   current-mode text once, and records the pending judgement.
2. The frontend delivers the committed text, reads `take_judgement()` and performs
   the engine-requested mode switch for later keys (ReqMode3/ReqMode10).
3. The candidate list is for the composing word before its boundary; the boundary
   closes/invalidate it. A boundary key is never itself a candidate selection and
   never silently applies a candidate.
4. `opencode`/`hello`/`/quit` typed in Hangul mode on `sin3-p2`: while composing,
   the Latin reading is recognised and the candidate model may offer the Latin form;
   at the boundary, one-sided recognition commits the Latin form and switches mode
   even without a selection (the ruled clear one-sided decision). If the person
   selects the opposite-language candidate before the boundary, `choose` commits the
   same candidate text and sets the pending language judgement, so the next key is
   in Latin mode; if both readings were recognised, no boundary switch occurs and
   the candidate choice decides explicitly.

### 3.3 Choosing a candidate and the mode

`candidate_choose` keeps its existing replacement/spans contract (FE4/FE5/FE18/FE23)
and gains one rule: if the chosen candidate's language differs from the layer's
active language, it records the candidate's language as the pending judgement (the
same `take_judgement` channel the boundary uses; same-language choice clears it).
The frontend delivers the chosen commit text and applies the pending judgement
through its existing mode-change path after delivery, so the text is delivered in
the chosen script and the next key uses the chosen language (ReqMode10). Candidate
selection is explicit; it is not the silent replacement out-of-scope case.

## 4. Candidate engine extension

### 4.1 Types, kinds, sources and accessors

The existing candidate entry (`cand_entry`) gains two orthogonal axes while
preserving the existing relation kind and typo cause fields:

- **language/script** `hangul` | `latin` — the script of the offered candidate
  text (`candidate_language(i)`).
- **source kind** `lexicon` | `dictionary` | `command` | `compound` | `ending` |
  `user` | `learned` — primary evidence origin (`candidate_source_kind(i)`), with
  precedence learned > user > command > ending > compound > dictionary/lexicon when
  several apply.
- **opposite** `1` iff candidate language differs from the active composing
  language (`candidate_opposite(i)`); the `opposite-language` kind requested in
  FE25 is this flag plus the language field.
- Existing `candidate_kind(i)` remains `completion`/`correction` relation (exact
  recognised candidate has distance 0, completion relation, cause `none`, `ed=0`);
  existing `cause`, `first_error`, `guard`, `feature`, `score`, `margin`, `text`
  stay. New source/script priors are scoring data (§4.3), not new cause enums.

Proposed append-only ABI additions (names are design proposals; accepting them
updates `libhunmin/tests/abi/symbols.txt` deliberately under FE15 at
implementation):

| symbol | contract |
|---|---|
| `candidate_language(l, i)` | `"hangul"`/`"latin"`, `""` invalid |
| `candidate_source_kind(l, i)` | source enum above, `""` invalid |
| `candidate_opposite(l, i)` | 1/0, -1 invalid |
| `candidate_shown_count(l)` | number shown after `candidate_show_exact`/`candidate_shown_max` (0..8) |
| `candidate_shown_index(l, shown_rank)` | engine index of displayed rank, -1 out of range |
| `candidate_select_target(l, ev)` | engine index selected by a key event, or -1 when the event is not a FE24 selection; classifier and frontends use this one mapping |
| `candidate_confidence(l, i)` | provisional relative confidence percent 0..100 for a shown candidate; `NAN` invalid |

Existing `hunmin_buffered_preedit_take_judgement` is used after candidate choice
(§3.3). Existing accessors are unchanged in meaning; frontends move presented-count
and rank mapping into the shared layer so no adapter duplicates it (FE2).

### 4.2 Candidate pools

For the active composing word, the engine builds the candidate pool from the shared
recogniser and existing key index:

1. **Same-language Hangul:** existing lexicon key-index completions/corrections;
   plus derived Korean ending/particle candidates from data-bounded stem+ending
   composition (source `ending`), bounded by the data parameters and edited by the
   existing one-edit operators; exact same-script forms are guarded as before.
2. **Same-language Latin:** Latin reading dictionary/command/compound/user/learned
   completions and corrections. Latin candidate lookup uses a sorted text index
   (prefix range + bounded one-edit generation over the Latin reading alphabet
   defined in `recognize-rules.json`); the active Latin layout only produces the
   reading, so no Latin-specific code branch is needed. Available in both modes
   when a composing word exists.
3. **Opposite-language:** the other reading (replay of the same keys on the other
   layout) is passed through the shared recogniser; exact recognised forms
   (`opencode`, `/quit`, `hello` in Hangul mode; a Hangul word in Latin mode) are
   offered as opposite-language candidates with their source kind. Bounded
   completions/corrections of that opposite reading are also offered through the
   same recogniser/index. An opposite-language exact candidate is **not** hidden by
   `candidate_show_exact=0` (it differs from the typed script); the same-script exact
   entry remains hideable.

Candidates are deduplicated by text+language and bounded by the existing
`candidate_max` (default 5, hard cap 16); the shown policy applies afterwards
(trial default at most 2 shown, §4.4). `candidate_max_word_keys` and the existing
bounds apply to Latin reading length too (data values; doctor checked). Hanja/FE21
sessions suspend/invalidate FE24 as before; stale generations still make `choose`
return 0.

### 4.3 Scoring, guards, thresholds and ranking data

The existing engine score form is kept and extended with data-driven source/script
weights and priors in `ranking.json` (new schema profiles keyed by surface, layout,
script/source kind):

```
score(c) = a*context(c) + b*frequency(c) + d*recent(c) - g*edit_cost(c)
           + source_weight(source_kind(c), language(c))
```

`edit_cost` for Latin/opposite-language candidates is computed on the reading
string with data-defined substitution/omission/insertion/doubling/transposition
costs in the versioned error data; Korean key edits keep the existing per-layout
key error models. Frequency/context for Latin/command/compound come from the
recognition data where available (en-US-only words have a data-defined backoff);
user/learned words get data-defined priors; ending-composed forms combine stem
frequency/context with ending prior data. All weights/bounds are finite data values
validated by the doctor; no per-layout or per-word branch is added to C.

Guards and thresholds:

- Distance-0-first (existing default on) ranks an exact same-script or
  opposite-language recognised form first and sets the guard bit; its `gm` mapping
  to FE25 is unchanged (record bits 0x0001/0x0002 only).
- Suppress-valid (existing optional) applies when the typed reading is a valid word;
  default remains off.
- `candidate_min_margin_milli` remains engine parameter default 0; the final
  threshold is #308.
- `candidate_show_exact=0` hides only the guard entry whose language equals the
  active composing language **and** whose text is the typed word; it must never hide
  `opencode`/`/quit` opposite-language candidates.
- “Offered, never applied”: candidates never mutate composing text; only
  `candidate_choose` with explicit selection/tap commits.

### 4.4 Default display, trial two-shown policy and confidence

- **Trigger:** whenever `candidate_refresh` returns a non-empty list, the candidate
  window presents the shown list by default. No new opt-in is added beyond existing
  candidate availability/data (`CandidateEnabled`-style existing preference defaults
  to enabled) and existing FE25 recording opt-in (recording is separate from
  showing). Missing data returns an empty list and the surface stays hidden.
- **Trial defaults (2026-12-21, not #308 ruling):** `candidate_shown_max=2`
  (engine option already default 2, range 1..8); `candidate_max=5`, hard cap 16;
  `candidate_show_exact=0`; `candidate_min_margin_milli=0`; tap/click always
  selects. The final shown count, thresholds, margin and key policy are #308's
  ruling.
- **Confidence:** each shown candidate has a provisional relative confidence from
  the existing shared formula (`round_half_away_from_zero(score*1e6)` → stable softmax
  over the shown set → percent), now computed/displayed for every shown candidate
  including a single shown candidate (`100%` relative among shown). It is relative
  and uncalibrated, used only for display and recording, never for ranking,
  guards, `choose` eligibility or outcomes. Calibration from FE25 outcomes replaces
  the provisional status later; `mv`/model version identifies the formula.

## 5. Selection key rule and frontends

### 5.1 Shared classifier and the 1/2 trial

`hunmin_buffered_preedit_classify` keeps its precedence: language key → FE24
selection binding (only while a current, non-suspended FE24 list is open and the
event is not a chord) → open list navigation keys (`HUNMIN_KEY_CANDIDATE`) →
application chords → unmapped/named boundary keys → feed. The trial adds one
selection binding implemented in the engine:

- Option `candidate_digit_select` (integer 0/1, trial default 1, presentation/
  selection-only): when enabled and a FE24 list is current/open, unmodified plain
  digit keys `1` and `2` (base `'1'`/`'2'`, no Shift, no chord mods) are selection
  events; the engine target accessor maps `1` to displayed rank 0 and `2` to
  displayed rank 1. If the requested displayed rank does not exist (for example only
  one candidate is shown and `2` is pressed), the event is **not** claimed: it falls
  through to normal typing/boundary and the candidate window closes as for any new
  key. `candidate_select_key`/`candidate_select_shift` remain for a #308-selected
  single key; the configured key is checked before trial digits, and the trial
  digits are disabled when `candidate_digit_select=0`.
- When the window is closed (or `ev.candidates_open` false, list stale/empty, or
  Hanja suspended), digits are never selection events: they keep normal typing or
  boundary behaviour (including ReqMode6 digit runs on `sin3-p2`).
- Shifted digits (`!`/`@`), chords and digit keys that the layout maps to jamo are
  not claimed as selection while closed; while open only plain base `1`/`2` are
  claimed. On Android the soft keypad has no digit selection keys on text pages
  (tap remains); hardware digit key events use the same classifier/target when the
  candidate window is open.
- Hanja coexistence: while a Hanja/FE21 session owns the list/suspended flag, Hanja
  list keys (including digits) retain Hanja navigation/selection precedence; FE24
  digits only apply when FE24 is the owner. TSF's Hanja `EatsListKey` ordering stays
  first; no frame carries two lists.

Every frontend maps platform keys to `hunmin_key_event` and calls the classifier;
on `HUNMIN_KEY_CANDIDATE_SELECT` it asks the engine target for the engine index,
commits via `candidate_choose`, applies the pending mode judgement, and records the
FE25 result. Taps/click call the same shared select path using `candidate_shown_index`.
No frontend hardcodes digit 1/2, candidate language or script logic.

### 5.2 Frontend changes and budget

Shared glue `frontends/common/candidate` owns row building from engine shown
accessors, confidence display (`word NN%` for every shown row), selection target
handling, mode-switch callback after choose and FE25 field mapping. Adapter changes
stay thin under FE11 (`tools/check-frontend-invariants.py`; current measured
headroom fcitx5 927/1000, IBus 917/1000 is below the ≥100 target and a maintainer
FE11 ruling remains open — any adapter growth must move shared logic or obtain that
ruling; no test-shaving):

- **TSF:** `HunminCandidates` suggestion state displays every shown row with
  `word NN%` (already the trial format; now includes single shown); extends
  `EatsSuggestionKey`/key dispatch to the classifier's digit target while suggestion
  is open (Hanja active still first); after `candidate_choose`, reads
  `take_judgement` and applies the existing TSF mode switch after delivery; FE25
  writer fills `cl/co/ck/cf/mc`; existing candidate-enabled/config defaults and
  reset/opt-out/FE23 paths preserved. TSF interim/syllable commit keeps existing
  replacement-span rules.
- **fcitx5:** shared `candidate_frontend` routes `CANDIDATE_SELECT` target/digits and
  taps; candidate row `detail` presents confidence for every shown row; after choose
  applies the engine's pending judgement via the existing `applyJudgement` path;
  C FE25 writer receives new fields; config exposes trial options with defaults (no
  new opt-in required); existing reset/suspend/secure handling untouched.
- **IBus:** same shared glue; `IBusLookupTable` auxiliary detail shows confidence;
  after choose applies mode switch through its language path; C FE25 writer; GSettings
  schema/store defaults follow the trial defaults without adding an opt-in; reset
  and secure suppression preserved.
- **Android:** shared JNI pass-throughs for the new accessors/option; candidate strip
  is shown on both Hangul and English TEXT pages when candidate data is ready and the
  list is non-empty (strip geometry/placement from KP27 stays; symbol/numeric/secure/
  Hanja-hidden rules stay), tap selects, hardware digit key events route through the
  shared classifier/target, after choose applies the mode switch via the existing
  language-slot path (KP19 toast-origin classification updated if a candidate choice
  is a new automatic origin; decide in implementation/device validation); Kotlin
  `SuggestionMapping`/writer fills new FE25 fields; device latency/memory/secure
  rounds remain `[device]`. Physical Android hardware path uses the same engine
  layer/classifier; its candidate surface visibility is measured on device.
- **Common:** no new frontend settings for display opt-in; existing candidate enable
  preferences remain defaults-on. User dictionary load/add calls pass through to the
  shared recogniser; frontend stores remain the owners of raw user words.

## 6. FE25 record schema extension

### 6.1 Record v2 fields

The existing v1 record (`docs/DESIGN-SUGGESTION-RECORD.md` §1, `v=1`, canonical
field order, CRC/HMAC, ASCII strings) is extended as version **`v=2`**. All existing
fields, order among them, meanings, outcome lifecycle, hashing (NF/HMAC keyed
hashes), security (private dir, opt-in, reset, no raw text, never uploaded/exported,
secure suppression) and bounded ring semantics stay; new fields are appended after
`oc`:

| field | JSON type | domain | meaning |
|---|---|---|---|
| `cl` | string | `hangul` \| `latin` | candidate language/script |
| `co` | number | `0` \| `1` | opposite-language flag: `1` iff `cl != mode` |
| `ck` | string | `lexicon` \| `dictionary` \| `command` \| `compound` \| `ending` \| `user` \| `learned` \| `other` | primary candidate source kind (`command` is the command kind; opposite-language is `co=1`); `other` only for generic producers/fixtures |
| `cf` | number | uint8 `0..100` or `255` | displayed provisional relative confidence percent at suggestion; `255` iff not computed/not shown (shown rows always 0..100, including single shown `100`) |
| `mc` | string | `none` \| `hangul` \| `latin` \| `unknown` | mode-switch result: `hangul`/`latin` when this suggestion's selection switched the input mode to that language, `none` when mode did not switch, `unknown` when unobserved (for `oc=mode-switched`, new mode if observed else `unknown`; non-selected/`not-chosen` rows `none`) |

`ok` remains `completion`/`typo` relation kind (exact recognised candidate:
`ok=completion`, `cause=none`, `eu=none`, `ei=255`, `ep=none`, `ew=0`, `ed=0`), and
`cause`/`eu`/`ei`/`ep`/`ew`/`ed` rules are unchanged. Reader validation enforces:
`cl`/`co`/`ck`/`cf`/`mc` domains; `co == (cl != mode ? 1 : 0)`; `cf=255` iff
`shown=0` or confidence unavailable (with `shown=1`, `0..100`); `mc` consistency
with `oc` (`kept`/`backspace-undone` on opposite-language selection may carry the
candidate language; `not-chosen`/`not-shown` carry `none`); `shown=0` still only
`oc=not-shown`; unknown fields/bits rejected. The canonical line max length is
re-measured into the fixture (estimated from the current 875-byte maximum plus the
five short fields, still below the 1023-byte slot limit; doctor/selfcheck asserts).

### 6.2 Versioning, compatibility and ring

- **Record version:** v2. New readers accept v1 and v2 records; v1 records decode
  unchanged (old fixture positive cases stay byte-identical). Old readers reject v2
  records (unknown fields/version) rather than misreading them.
- **Ring schema:** bump to **3** (same 1024 slots × 1024-byte slots and 128-byte
  headers, schema field changes to 3; total file size unchanged). Following the
  #467 precedent: a new writer opening a schema-2 ring drops/rebuilds it and counts
  `dropped_old_schema` (one-time bounded ring loss, ≤3,600 s of recent records);
  a newer schema is left untouched and writer/ingest disabled until explicit reset;
  the reader tool accepts schema 2 (v1) and schema 3 (v2) images, refuses newer.
- **State schema:** state schema 1 stays unchanged; existing calibration/slots
  (including insertion slots 40..43) keep their meaning; calibration dimensions for
  the new fields are deferred and use reserved slots 44..63 only under a later
  measurement/ruling, never reinterpreting old snapshots. Confidence calibration
  consumes the new count-only report dimensions later.
- **Output/report:** reader `tools/suggestion-record.py`/`suggestion_schema.py`
  allowlists add count-only dimensions (`by_candidate_language`, `by_candidate_kind`,
  `by_opposite`, `by_mode_change`, confidence stats by class) and keep no raw text;
  `OPTION_KEYS`/run-config add `candidate_digit_select`; privacy/negative scans
  updated. Reports remain counts only.
- **Writers/fixtures:** C writer (`frontends/common/suggestion/suggestion*.c/.h`,
  schema, ring, hook) and Kotlin writer (`SuggestionRecordWriter.kt`,
  `SuggestionMapping.kt`) gain the five fields and v2 validation; Python schema and
  reader mirror them; `tests/suggestion/vector.json` adds v2 positive/negative
  cases, max-line, ring schema-3 cases, legacy schema-2 ring image and retains v1
  cases. `tests/suggestion/confidence-vectors.json` updates single-shown confidence
  and the new display rule. No raw words are added to fixtures beyond existing
  synthetic fixture words/tokens.

## 7. Verification, tests and measurements

All new tests use synthetic fixtures/selfchecks; corpus measurements take paths as
arguments and stay outside the repository. Before registering any new ctest, run
`tools/ci-time-budget.sh build` and record the delta; prefer adding cases to
existing targets (`engine-wordset`, `engine-golden-judgement`,
`candidate-model-test`, `candidate-frontend`, `suggestion-record-vector`,
`suggestion-record-selfcheck`, `tsf-test`, Android tier E1, D1/D2 tiers) over new
registrations.

### 7.1 Engine, fixtures and tool tests

- **Recognition fixtures/selfcheck:** synthetic recogniser fixture with dictionary,
  Korean lexicon, ending/particle data, command vocabulary, symbol-prefix rule,
  compound bounds, user/learned words: `opencode` compound, `/quit` symbol-command,
  `hello` dictionary, Korean stem+particle/ending (positive and invalid
  attachments), ambiguous both-valid, neither-valid, `/xyzzy` invalid, missing/
  malformed/newer data fail closed; on `sin3-p2` and `sin3-p2-basic`/`dubeolsik`
  where applicable; fixed `opencode`/`hello`/`/quit` engine key sequences and
  readings via simulator replay; doctor/schema fixture checks for new data
  files and provenance.
- **Autoswitch decision:** one-sided recognition switches both directions; both/
  neither keeps mode and clears judgement (no silent change); ReqMode9 guard,
  ReqMode10 no retroactive, ReqMode14 off identity, data gate/refusal, old-hangul
  layout behavior; boundary vs candidate-choice ordering; `opencode`/`/quit`/
  `hello` cases.
- **Candidate model:** language/source/opposite accessors; opposite-language and
  command candidates; ending/compound/user/learned candidates; ranking/guards with
  source/data profiles; default display trigger; trial max 2 shown; same-script exact
  hidden vs opposite-language exact shown; confidence for two shown and single shown
  (formula vectors C/Kotlin/Python); no auto-apply; stale generation/invalidation;
  Latin/opposite candidate bounds/perf.
- **Selection trial:** classifier target mapping `1`/`2` while open; `2` absent
  unclaimed; closed digits normal typing/boundary (including `sin3-p2` ReqMode6
  digit run and `dubeolsik`); shift/chord not selection; Hanja active digits remain
  Hanja; tap/click; stale choose; opposite-language selection sets pending judgement,
  same-language keeps mode; mode applies next key; FE25 `mc`/source/confidence
  fields.
- **FE25:** C/Kotlin/Python schema parity v2, old v1 positive cases unchanged, new
  negative cases (`co`/`cl` mismatch, invalid `ck`/`mc`, `cf` range, unknown field,
  raw-text/privacy scans), ring schema 3 open/write/read/drop-old/newer refusal,
  legacy schema-2 reader, state snapshot compatibility, report allowlist/no raw
  text/confidence and class stats, opt-out/reset/secure suppression.
- **Frontends:** TSF tier F1 mock tests for rows/confidence/digit/tap/closed digits/
  mode switch/Hanja precedence/FE25 fields; `candidate-frontend` shared C tests;
  fcitx5/IBus D1/D2 tests (Linux paired environments); Android tier E1 unit tests
  (`CandidateSurface`, `SuggestionMapping`, key routing/digits, mode switch,
  English-page strip if changed, FE25 writer) and `[device]`/E2E measurement for
  touch/hardware/latency; `tools/check-frontend-invariants.py` FE11 budget check.
- **Static/contract:** `docs-lint`, `req-map-check`, `wiki-lint`, `doctor`,
  `schema-contract`, `candidate-fixture-check`, ABI `abi`/symbol check updated
  deliberately if new symbols are accepted, `golden-integrity` if goldens change,
  `tools/ci-time-budget.sh build`.
- **ABI:** append-only; new candidate/recognition symbols are declared and added
  to `libhunmin/tests/abi/symbols.txt` deliberately at implementation; no existing
  signature removed or redefined (the `take_judgement` choice use and
  `candidate_typed_key_count` Latin-mode contract are explicitly called out for
  design validation before acceptance).

### 7.2 Coverage, ambiguity and performance measurement

Run the recognition measurement harness (§2.5) on public held-out data and record:
Korean lexical/ending coverage, English dictionary/command/compound coverage,
wrong-mode false-valid and both/neither rates per layout/direction, fixed
`opencode`/`/quit`/`hello`/`안녕` outcomes, and recognition/candidate latency/memory.
Cite `docs/INTENT-RANKING.md` for #424/#445 findings (public held-out script/intent
ranker numbers, maintainer-log reference figures; no model reached the 90% accept
bar; show and accept are separate bars). Those findings motivate confidence
calibration and candidate ranking; they are not validity evidence and do not
replace the recognition measurements. All measured vs pending items are reported
with evidence grade; device latency/memory and live usability remain `[device]`/
`[person]` pending until measured.

### 7.3 Live/device `[person]` and `[device]` procedure

1. **TSF live trial `[person]`:** build/install the TSF TIP with autoswitch ON and
   recognition/candidate data staged (record build sha, data version, layout
   `sin3-p2`/`sin3-p2-basic`, options `candidate_shown_max=2`, `candidate_digit_select=1`).
   Type `opencode`, `/quit`, `hello` with candidate window open; observe default
   candidate display, relative confidence, boundary autoswitch result (expected Latin
   text committed and Latin mode), selecting with `1`/`2` before boundary and the
   mode/commit after selection, and that digits typed with the window closed behave
   normally (including space/boundary). Record results on issue #482; keep
   personal text out of the repository.
2. **Android device `[device]`:** on-screen `dubeolsik` tap selection and
   confidence display, English-page strip if changed, hardware digit keys if a
   physical keyboard is attached, secure-field suppression, mode after candidate
   selection, latency p95/memory; label separately from TSF live results.
3. **Linux paired environment:** build/run fcitx5/IBus tests on the paired Linux
   environment when available; report host name with any Linux figure.

## 8. Open items and rulings still needed

- **#308 final policy:** final shown count beyond trial 2, confidence/margin
  thresholds, selection key policy beyond trial digits `1`/`2`, exact-entry
  visibility, UI indicator of opposite-language candidates. Trial defaults are
  recorded and not a ruling.
- **Data source/coverage choices:** Korean ending/particle source and whether a
  `krdict`-derived POS/stem-class table ships (CC-BY-SA attribution/ShareAlike
  isolation and extraction method); man-pages per-token terms audit; command
  vocabulary coverage and `/`-form allowed suffix classes/min length; compound bounds
  and false-recognition measurement; user dictionary format extension for Hangul/
  command entries; learned-word persistence path (person-owned store).
- **Confidence calibration:** calibrating relative confidence from FE25 outcomes
  (and state schema slots/model if needed), plus ranking weight calibration from
  measurement; relative confidence stays provisional until then.
- **Old-Hangul / other layouts:** lexical recognition interaction with the widened
  old-Hangul rule; data coverage for physical `dubeolsik` and other layouts;
  English/Latin-mode candidate display and Android English-page strip measurement.
- **Device/live measurements:** TSF installed live trial `[person]`; Android
  `[device]` latency/memory/secure/hardware/soft-keypad rounds; Linux live smoke.
- **FE11 budget:** fcitx5/IBus measured headroom below the ≥100 target; shared
  logic placement and any adapter growth need the existing FE11 ruling or further
  shared move before merge.
- **ABI/contract details to confirm at validation:** proposed new accessor names/
  signatures, `take_judgement` after candidate choice, `candidate_typed_key_count`
  Latin-mode behavior if candidate display in Latin mode is validated (see §9 item
  10), and schema v2/ring 3 migration/drop policy.

## 9. Design review checklist (decisions to validate)

Validate each item's assumption, risk, contract gap and default; a failed item is
resolved in this document before implementation.

| # | decision to validate | main risk / contract question | what would change it |
|---:|---|---|---|
| 1 | Korean recognition = lexicon exact + data-driven josa/eomi composition (not structural-only); old-Hangul widened shape remains layout option | overgeneration/false-valid on wrong-mode readings; Korean morphology coverage and irregular classes; krdict CC-BY-SA derivation isolation | held-out false-valid rate or coverage measurement; alternative data source/ruling |
| 2 | Latin recognition = existing en-US + user words, command vocabulary, `/`-prefixed command forms with data classes/min length, compound DP bounds, learned/user words | `/`+word and compound rules may over-recognise; command vocabulary licence/terms; shape alphabet | measured wrong-mode false-valid/precision; data-source audit; maintainer ruling |
| 3 | Recognition data under `candidate/` + `modes/en-US`, rules/provenance/doctor; autoswitch B3 gate requires all required sources present | packaging/data split and Android subset; doctor/load cost; missing-source behavior | measured sizes/build budget; distribution/B3 ruling |
| 4 | Autoswitch formula unchanged except validity source; both/neither keeps mode and candidate window carries alternatives; exact one-sided switch remains only silent replacement | misclassification risk; ordering with boundary and candidate window; display `judge_timing` coherence | false-switch measurements; requirement/design validation |
| 5 | Candidate model axes: language, source kind, opposite flag, relation kind retained; source weights in ranking data; score/guards; same-script exact hidden but opposite exact offered | scoring can still hide `opencode`/`/quit` within trial max 2; feature/mask compatibility; guard semantics | fixture case failures/measurements; design validation |
| 6 | Default display with no new opt-in; trial max 2 shown; confidence displayed for every shown candidate (single shown 100% relative); provisional not calibrated | single-candidate percentage could look misleading; existing trial said <2 no percentage; #308 final policy | maintainer/#308 ruling; display usability measurement |
| 7 | Selection trial: plain digits 1/2 via engine target accessor while list open; unclaimed when rank absent; closed digits unchanged; `candidate_digit_select` default 1 | interaction with ReqMode6 digit runs, Hanja digits, chords/shift, Android soft/hardware keys, `candidate_select_key` conflict | tests on both layouts/frontends; #308 ruling |
| 8 | Mode switch on candidate choice via `take_judgement` after choose; same-language keeps mode; commit then switch; `mc` recorded | existing frontends/old callers of `take_judgement`; TSF interim/syllable replacement; Android toast origin | frontend contract tests/live validation |
| 9 | FE25 v2 fields (`cl`,`co`,`ck`,`cf`,`mc`), record v2 + ring schema 3 (drop schema 2 at open/count), readers v1/v2, state schema unchanged | ring loss on upgrade, old reader behavior, calib dimensions, 1023-byte slot/max line, privacy scans | measured max line; schema/fixture validation; maintainer compatibility preference |
| 10 | Candidate window works in both active modes where a composing word exists; Android strip extended to English TEXT page; `candidate_typed_key_count`/accessors updated if needed | scope/UI growth, FE11 headroom, Latin-mode key log/Replacement span, device measurement | design validation/scope ruling; latency/device measurement |
| 11 | User dictionary extended to Hangul/Latin/command forms and person-owned; learned new words require person-owned store; FE25 hashed state only supplies calibration/recency | path/format/persistence ownership; reset/rollback; no raw text in ring | security/data review; design validation |
| 12 | Out-of-scope guardrails: no silent replacement beyond ReqMode8, final `#308` untouched, no unrelated layouts/UI, no sub-issues, raw corpora/personal data absent | scope creep; requirements vs design boundaries | maintainer ruling / validation |
