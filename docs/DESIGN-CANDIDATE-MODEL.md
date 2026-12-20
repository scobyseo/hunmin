# DESIGN-CANDIDATE-MODEL — shared engine candidate model for completion and typo correction

Status: **design proposal for #456, no implementation.** It designs the engine side of
FE24 (`docs/SPEC-FRONTEND.md`: one candidate model for word completion and typo
correction, presented by every frontend) and its Android on-screen application KP27
(`docs/SPEC-ANDROID-KEYPAD.md`). The measurement record is `docs/CANDIDATE-MODEL.md`
(Rounds 1–5 and prior art); figures quoted here are `engine-measured` on this PC unless
marked otherwise, and device latency and phone memory stay `unverifiable-here`
(`[device]` pending). Evidence grades follow `docs/MODES-MEASUREMENT.md` §5 rule 7.

It serves two surfaces and layouts first: the physical keyboard with primary layout
`sin3-p2-basic`, and the on-screen keypad with `dubeolsik` (KP17's on-screen layout).
Another layout becomes available by adding data, never code. It does **not** decide
the show/select policy (#308), FE25 record storage/writer (#428), any personalisation
algorithm, English completion, or automatic correction. FE2 (one key rule in the
engine), FE3 (no frontend word buffer), FE4 (one delivery per word at a boundary), FE5
(commit unit), FE18 (Backspace edits the composing word), FE15 (append-only ABI) and
FE14 (data terms travel with the data) constrain it.

## 1. Decisions at a glance

| area | choice | main alternative and why not |
|---|---|---|
| API | layer-scoped candidate list (`hunmin_buffered_preedit_candidate_*`), ctx-cached data loaded through `hm_data_dirs` | extend `hunmin_suggest_*` with `"completion"`: it is a stateless Hanja/idiom buffer lookup with no composing-word key sequence, cannot mutate the layer on selection, and its prefix/step session entangles two meanings |
| key sequence | one byte per layout key press (`key_id` with shift bit), canonical per layout and replay-verified; runtime search uses a sorted key index and variant lookup, replay is the build/test oracle | runtime replay of edited sequences: measured C replay ≤1 p90 up to 1.98 ms and ≤2 hundreds of ms, while key-string and replay sets differ under 0.7 pp top-1 (Round 5) |
| lexicon | one shared word/frequency/context store plus one sorted key index per layout from public training documents; binary packed files under `libhunmin/data/candidate/` | per-layout copies duplicate words/context; JSON is larger and needs whole-file parse at load |
| error model | data files per surface+layout (`error-<surface>-<layout>.json`), generic loader; classes, costs, priors, adjacency and key frequencies in data | adding error fields to generated layout JSON: upstream-generated files, one layout serves two surfaces |
| ranking | one log-linear score over M1 (word trigram/bigram context), frequency, weighted edit cost and optional recency, with distance-0-first and suppress-valid guards as parameters | typo-only logistic reranker (Round 4 M3) over-corrects valid words and is weak on completion; n-gram/neural rankers are weaker at partial prefixes |
| edits | key-time radius 1 with transposition as one edit and rare-key recall distance-independent; radius 2 only in the bounded idle window | startup ≤2 deletion index: measured 425–429 MB for two indexes and 18–20 % false-offer rise on correct words; runtime ≤2 replay: seconds |
| personalisation | optional state slots (`recent use`, `personal frequency`, `personal confusion/key recency`) read when present; absent means public-only | requiring #428 state now blocks implementation and leaves cold-start behaviour undefined |

## 2. API and ABI

### 2.1 Where candidates live

Candidates belong to the composing word the layer holds: the layer already owns the
word buffer, engine state, `(base, shift)` key slots and boundary rule (FE2/FE3). The
list is attached to `hunmin_buffered_preedit`; read-only data loads once per
`hunmin_ctx` through `hm_data_dirs` and is shared by its layers. Loading is lazy; a
missing directory is normal and fail-closed (count 0), like the English/modes gates.
Existing `hunmin_suggest_*` symbols stay for Hanja/idiom/word lookup. Candidate symbols
are new and append-only (FE15); accepting them updates `libhunmin/tests/abi/symbols.txt`
deliberately at implementation, per AGENTS.md. Names below are implementation proposals.

### 2.2 Proposed symbols and contract

| symbol | contract |
|---|---|
| `int hunmin_buffered_preedit_candidate_refresh(hunmin_buffered_preedit *l)` | Decode the current composing word for the active layout and configured surface. Fills the layer's list and returns its size (0 when no composing word, no data, unreliable keys or below threshold); does not change composing text, engine state or delivered text. Cached until the next state-changing layer call; `hunmin_buffered_preedit_candidate_count(l)` reads the same size without recomputing. |
| `const char *hunmin_buffered_preedit_candidate_text(const hunmin_buffered_preedit *l, int i)` | Word in the engine's commitment normal form (conjoining jamo); frontends apply `hunmin_text_precompose` as for commit text, so FE1 holds. Layer string lifetime rule. |
| `const char *hunmin_buffered_preedit_candidate_kind(const hunmin_buffered_preedit *l, int i)` | `"completion"` (typed key sequence is a prefix of the candidate) or `"correction"` (differs) — the FE25 offer kind. One entry per word; a candidate meeting both keeps the completion reading. |
| `const char *hunmin_buffered_preedit_candidate_cause(const hunmin_buffered_preedit *l, int i)` | Primary typo cause for FE25: `"none"` (completion), `"substitution"`, `"omission"`, `"doubling"`, `"transposition"`, `"rare_key_recall"`, `"boundary_literal"`; with two edits, the first edit's class. |
| `int hunmin_buffered_preedit_candidate_first_error(const hunmin_buffered_preedit *l, int i)` | 0-based key position of the first error in the typed sequence, or -1 when not applicable. |
| `int hunmin_buffered_preedit_candidate_guard(const hunmin_buffered_preedit *l, int i)` | Bits for guards that affected this offer: distance-0-first, suppress-valid, idle/deferred result, or 0. Frontends copy bits to FE25; they never interpret ranking rules. |
| `double hunmin_buffered_preedit_candidate_feature(const hunmin_buffered_preedit *l, int i, const char *name)` | Numeric feature used in the score by stable name: `"edit_cost"`, `"log_frequency"`, `"context_logp"`, `"recent"`, `"distance0"`. Unknown names return `NAN`. |
| `const char *hunmin_buffered_preedit_candidate_model_version(const hunmin_buffered_preedit *l)` | Model/rule version from the loaded `meta.json` (stable for the process), for FE25. |
| `int hunmin_buffered_preedit_candidate_choose(hunmin_buffered_preedit *l, int i, hunmin_key_result *out)` | Replace the layer-held span with candidate `i`, clear composing/engine/pending-restore state, invalidate the list and fill `out` (`consumed=1`, `commit` = replacement text, `preedit=""`). Returns 1 on success; 0 for a stale/out-of-range index, leaving state unchanged. |

Declining or dismissing needs no engine call: the frontend records the outcome through
FE25 and the next layer call or `refresh` replaces the list. The engine stores no raw
text for FE25; the writer hashes the offered text with the per-installation key.

### 2.3 Parameters, kinds and limits

Show/select policy and thresholds remain #308's ruling; FE24 requires them exposed as
per-surface parameters with provisional defaults, on the layer's existing integer
option vocabulary (`hunmin_buffered_preedit_set_option`/`get_option`):

| option | values / provisional default | owner |
|---|---|---|
| `"candidate_surface"` | 0 = physical (default), 1 = on-screen; frontend states its surface | surfaces (#461–#463) |
| `"candidate_max"` | 1..16, default 5; hard cap 16 | engine limit; show count is #308 |
| `"candidate_edit_radius"` | 0, 1 (default); 2 only via idle path | engine; #308 may expose |
| `"candidate_idle_edit_radius"` | 1 (default, idle radius-2 off) or 2 | engine/#308 |
| `"candidate_min_margin_milli"` | confidence margin in milli-score units; default 0 (no suppression) | #308 / #464 calibration |
| `"candidate_guard_dist0"` | 0/1, default 1 (distance-0-first) | engine; measured necessity |
| `"candidate_guard_suppress_valid"` | 0/1, default 0 (suppress corrections when typed sequence is a valid lexicon word) | #308; measured trade in §6 |

Kinds are the two FE25 values, `completion` and `correction`. Lists are deduplicated by
word and sorted by score; ties break on higher frequency, shorter key sequence,
lexicographic key bytes, then word bytes. The exact typed word appears only as the
distance-0-first guard entry when it is a valid lexicon word; frontends may hide it.
Only a bounded list (default 5, hard cap 16) is materialised; search never returns the
whole prefix range.

### 2.4 Selection and replacement (FE24, FE5, FE18)

- **Word-unit commit (`HUNMIN_COMMIT_AT_BOUNDARY`):** the layer holds the whole word
  (finished syllables plus the in-flight syllable). Choosing candidate `i` replaces
  it; `out.commit` is the candidate text, `out.preedit` is empty, and engine/word/key
  state is cleared so the next key starts a new word. The frontend delivers
  `out.commit` once (FE4) and never adds typed text.
- **Syllable-unit commit (`HUNMIN_COMMIT_PER_SYLLABLE`, FE5):** earlier syllables are
  already in the client and cannot be reopened. The decoder builds the pool from the
  current word's key sequence, but only candidates whose rendered prefix equals the
  delivered text are eligible; one that changes an earlier syllable is omitted rather
  than applied to the wrong span. Choosing replaces only the layer-held in-flight
  span and delivers only its replacement suffix. The layer records the key index
  where the uncommitted span starts when the engine commits a syllable; that index and
  delivered key prefix implement the filter without a frontend word buffer (FE3).
- **After Backspace / FE18 state:** when a Backspace deleted into the word the key log
  no longer describes the displayed text (`keys_unreliable`); `refresh` abstains
  (returns 0), like the modes readings, rather than offering candidates for text not
  on screen. A lazy `pending_restore` resolves as the next key's normal path does, and
  choosing a candidate clears it.
- **Stale lists and boundaries:** any key changing composing word, layout, mode, reset
  or boundary invalidates the cached list; `choose` checks the generation and returns
  0 for an old index. A declined key (space, punctuation, unmapped digit) is a boundary
  (FE2/FE4), so the composing word is delivered before a candidate can replace it; the
  on-screen shapes ㅠ→space and ㅂ→1 cross that boundary (data/evaluation exist, live
  recovery is open, §8).

### 2.5 No per-layout code

The core selects data by the active layout's string id and the layer's surface option,
never branching on a layout name/number (AGENTS.md "The one idea", FE12). A layout
without a key index or error model for the current surface yields an empty list.

## 3. Key-sequence representation, replay and search

### 3.1 Canonical key sequence

The layer records each consumed key as a `(base, shift)` slot for the word in flight.
The candidate model uses the same information: one byte per key press, the layout
key-id byte (`docs/SPEC-SCHEMA.md` "Key ids": lowercase letter, digit or punctuation
id) with bit 7 set for the shifted row. `space`, `enter` and `backspace` are not word
keys; the error model has an explicit typed-literal class for boundary shapes.

The lexicon key index is built offline from the layout's own data and the engine, not a
hand-written jamo map:

- `dubeolsik` maps a syllable's NFD jamo deterministically to plain or shifted keys;
  the builder derives the sequence from `layouts/dubeolsik.json` and verifies it by
  engine replay.
- `sin3-p2-basic` key output depends on filled slots and `case` expressions
  (state-dependent P2, `docs/SPEC-P2.md`), so no static jamo→key table exists. The
  slot probe (`tools/jamo-keytable.py` style, as in Round 4) or automaton search
  (`tools/sin3p2-ksgen.py`) produces the sequence; Rounds 4–5 verified every lexicon
  word and held-out form replays through the engine to its NFD text with 0 mismatches.
- The builder rejects words without a verifiable canonical sequence, records the count
  in `meta.json`, stores only replay-verified sequences, and the engine test lane
  re-verifies the shipped artifact through `hunmin-sim --batch`.

### 3.2 Runtime search instead of per-keystroke replay

Round 5 showed key-string search and full replay of edited sequences produce almost
the same candidate sets (fanout and top-1 within about 0.7 pp), while C replay ≤1 has
a p90 tail up to 1.98 ms and ≤2 takes hundreds of milliseconds. At runtime the engine
searches a sorted key index in key-byte space; replay through the layout automaton is
the offline build verifier, the test oracle, and the source of rendered text/prefix
when needed (syllable-mode filter). The index is derived from layout data and verified
against the state-dependent automaton.

### 3.3 Candidate pool and edit operators

For typed key sequence `T` (length `L`), the pool is the union of: **prefix
completions** (lexicon keys starting with `T`, including exact `T`; cost is remaining
key length times extra-key cost); **word-context predictions** (top words from the M1
word trigram/bigram model for preceding public words, at every prefix including empty,
at non-empty prefixes restricted to words matching `T` or reached by edits, so empty
prefix does not scan the lexicon); and **corrections** (lexicon words reachable by the
bounded edit operators below with weighted cost at or below the error-model threshold,
provisional 1.0, equal-cost ties by frequency then key bytes). Every match is verified
by its lexicon key entry; no per-variant re-rendering.

| operator | one-edit definition | cost / prior source and default |
|---|---|---|
| adjacency substitution | replace one layout key token by a key the error model marks adjacent for this surface; shift kept as the model says | physical: QWERTY key-centre distance / 1.25 (measured best, Round 2/4); on-screen: keycap-grid adjacency from the error model (horizontal neighbours, vertical overlap ≥25 %, including number row and space) |
| transposition | swap two adjacent typed keys | one edit at cost ≤ 1.0 (provisional 1.0); must not split into two substitutions, which measured near-zero recovery |
| omission / insertion | delete one typed key, or insert one layout key into `T` | each one edit at cost 1.0 (measured weighted distance); direction recorded as cause for FE25 |
| doubling | insert/delete one key where the adjacent key is the same key | one edit with its own cause and data prior; provisional cost 1.0 until measured |
| rare-key recall | substitute one typed key with a rare key of the layout (lowest ceil(25 % of the layout alphabet) by key frequency, from the error model's training-split key-frequency table), weighted by key-frequency distribution | cost independent of physical distance (provisional 1.0); scoring uses frequency/context, matching Round 5's finding that physical distance wrongly rejects forgotten rare keys |
| on-screen boundary literal | typed token is a digit or space the on-screen error model marks as a neighbour of a layout key (including `1`↔`q`/ㅂ and `space`↔`b`/ㅠ); replace/delete it back to the layout key | one edit at cost ≤ 1.0, cause `boundary_literal`; data lists allowed external tokens and edges; live boundary caveat in §2.4 |

The shift bit is part of the key token; the error model decides whether a shift variant
is a zero-cost same-keycap substitution or a different key. Rare-key recall and
on-screen grid substitution are data rows, so a future layout's error model can
enable, disable or re-cost them without core changes.

### 3.4 Bounds that keep a key inside the per-keystroke budget

- **Radius:** `candidate_edit_radius=1` during key processing, idle radius-2 off by
  default. Radius 2 is only deferred/idle, never on the key path: measured ≤2 sets rise
  to 17–58 average candidates (6–23 weighted), raise correct-word false offers from
  about 7–10 % to 19–21 %, and C ≤2 replay is hundreds of milliseconds while a full ≤2
  index costs hundreds of megabytes. Transposition is already one edit, removing the
  main shape that needed two. An idle search is bounded by a beam and result cap,
  cancels on word-state change, and marks results with the idle guard bit.
- **Prefix range:** the index is sorted by key bytes and binary-searched. Short
  prefixes (zero, one, two keys) have the largest ranges; the artifact stores
  precomputed top-`M` static lists (`M` default 64), and empty prefix uses the context
  model's top words plus that list. Longer prefixes traverse the range with a bounded
  top-`N` heap (`N` = `candidate_max` plus a small buffer) and a configurable scan cap;
  if a range exceeds the cap the engine falls back to the precomputed shorter-prefix
  list. Lists and caps are data parameters, not hardcoded search-loop numbers.
- **Edit enumeration and caching:** 1-edit variants are generated from `T` only
  (bounded by layout alphabet and error-model adjacency/rare-key lists) and looked up
  in the key index's exact map. Round-2/4 C kernels measured single-edit retrieval at
  0.004–0.013 ms median on this PC; the design removes the 425–429 MB deletion index.
  One refresh per key/word state, list cached and reused by accessors: no per-key
  replay, no full-lexicon scan, no radius-2 work on the path.

## 4. Lexicon and data

### 4.1 Source, licence and provenance

The training lexicon aggregates Hangul word counts from the public training documents
of the round-6 document split (seed 451, proportion 0.2; Round 1 §2 and
`docs/INTENT-RANKING.md` §3.1): 214,493 entries measured, held-out documents excluded
and verified by the split rule, no personal text, mail or log read. Public sources and
their stated terms are in `docs/INTENT-RANKING.md` §3.1 (Korean Wikipedia CC BY-SA
4.0/GFDL; AI Hub sets training-only approval; National Institute of Korean Language
2003 frequency survey KOGL Type 1; tldr CC-BY 4.0; man pages mixed licences;
permissive code/doc corpora). Only aggregate word and word-context counts are
derived; raw sentences, bulk corpora and per-source token lists stay outside the
repository (AGENTS.md "Bulk corpora live outside this repository").

**Licence ruling is open.** Derived counts from CC-BY-SA and gated sources may carry
attribution/ShareAlike or approval conditions; the artifact is isolated in
`libhunmin/data/candidate/` with its own `LICENSE.md` and `meta.json` (FE14), separate
from LGPL data, leaving whether it may ship and under which notice to the
maintainer/licence decision (§8). The builder takes source paths as arguments.

### 4.2 Artifact shape

One shared word/frequency/context store plus one key index per layout, so words and
context counts are not duplicated between `sin3-p2-basic` and `dubeolsik`:

| file (under `libhunmin/data/candidate/`) | content | size driver (measured/planned) |
|---|---|---|
| `lexicon.bin` | header (magic/version/counts); 214,493 word forms as UTF-8 (NFC; engine converts to conjoining-jamo output); uint32 frequency per word; compact sparse M1 word bigram/trigram counts keyed by word id | word text ~2.5 MB, frequencies <1 MB, context a few MB packed (Round-4 JSON 15.8 MB; exact sparse layout/pruning open) |
| `keys-<layout>.bin` | per supported layout (`sin3-p2-basic`, `dubeolsik` initially): sorted canonical key-sequence bytes, offsets, word ids; precomputed short-prefix top lists | key bytes ~2.1 MB/layout; offsets/ids and top lists a few MB |
| `error-<surface>-<layout>.json` | error model of §5, one per served surface+layout (`physical-sin3-p2-basic`, `onscreen-dubeolsik` initially) | kilobytes |
| `ranking.json` | per-surface provisional score weights, guards, candidate bounds and margin defaults (§6 as data) | kilobytes |
| `meta.json`, `LICENSE.md` | provenance, generator, source hashes/URLs, method, counts, exclusions, split identity, exclusions/non-representation, licence/attribution | required by `tools/doctor.py` |

Binary packing is chosen for load time and device memory; a JSON/JSONL lexicon would
be larger and slower at every context creation. File names and magic/version are the
schema; the implementation adds a generator (`tools/build-candidate-lexicon.py` or an
extension of the existing lexicon builder) that writes deterministically, verifies
every key sequence through the engine, and writes `meta.json` itself (an artefact
without retrievable provenance is not evidence).

### 4.3 Stored organisation and checks

- Keys are sorted in unsigned byte order and unique per layout; the index supports
  prefix binary search and exact lookup. A sequence not replaying to its word is
  rejected at build time and fails the data gate. Word ids index the shared word
  table; context entries reference those ids, so adding a layout needs only a key
  index and error file.
- Doctor/schema gate: add `candidate` to `DATA_DIRS` and `check_terms` in
  `tools/doctor.py` (meta/licence provenance like other dirs) and validate
  mechanically: magic/version, sorted/unique key bytes, key tokens in the layout's key
  alphabet, NFC Hangul words, positive frequencies/counts, context ids in range,
  error-model layout id exists and surface is `physical`/`onscreen`, non-negative
  costs/priors, symmetric adjacency costs, rare-key entries valid, finite weights.
  `docs/SPEC-SCHEMA.md` is updated by the implementation task.
- Packaging: CMake install and `debian/copyright` need a stanza/attribution; the
  Android installer's data list and asset sync must include it for on-screen use
  (today `krdict` is excluded; artifact size and any pruned Android subset are a
  packaging decision, §8). The artifact carries the shared lexicon and both layout
  indexes; no personal data or per-person cache.

## 5. Error-model data per surface and layout

Each `error-<surface>-<layout>.json` is loaded generically for the active layout and
surface; no layout id appears in code. Fields:

- **identity and adjacency:** `schema`, `surface` (`physical` or `onscreen`), `layout`
  (must exist in `data/layouts/`). For `physical`, key-id coordinates/stagger derive
  substitution costs (Round-2 key-centre model extended to the punctuation keys
  `sin3-p2-basic` uses) and threshold/normaliser; for `onscreen`, the keycap grid from
  the KP13 keypad picture (`KeypadModel.textRows`/key weights: number row, letter rows,
  bottom row with space) derives adjacency rows. Explicit key-pair cost rows over key
  tokens (including shifted variants) are stored, so the engine reads a table, not
  geometry code; the number row and space keycap make `1`↔`q` (ㅂ) and `space`↔`b` (ㅠ)
  data edges.
- **error classes and priors:** one record per class (`substitution`, `transposition`,
  `omission`, `doubling`, `rare_key_recall`, `boundary_literal`) with one-edit cost,
  class prior and enabled flag. Provisional costs: physical substitution = key-centre
  distance / 1.25 (Round-2 normaliser), insertion/deletion = 1.0, transposition and
  doubling = 1.0 pending measurement, rare-key recall = 1.0 independent of distance,
  on-screen boundary literal = 1.0. Priors encode Round-5 public generation assumptions
  as data, tuned by #464, never hardcoded.
- **rare-key recall:** training-split key-frequency table over layout key tokens, the
  derived rare-key list (lowest ceil(25 %) by frequency, as Round 5 defined) and
  replacement weights (frequency-weighted over other layout keys by default; a
  uniform variant can be selected in data). Recency is an optional personal overlay:
  the base supplies frequency only; with #428 state, a per-key time-since-use
  multiplier can reduce cost or raise the prior for a forgotten rare key without
  changing the operator set.
- **on-screen specifics and personalisation:** grid rows/weights, external typed
  tokens (digits, space, punctuation) with literal/boundary edge rows, shift-keeping
  per edge, and the two named shapes as labelled rows for FE25 cause and separate
  evaluation reporting. Two-finger/offset touch spread is not modelled (KP26,
  `docs/TOUCH-GEOMETRY.md`). Every tunable value is a named number in this file or
  `ranking.json`; optional #428 personal state supplies only overlays (candidate
  recent-use, personal frequency, observed key-confusion/key-recency counts,
  accepted-correction calibration). Without personal state every overlay is zero/absent
  and the public base runs unchanged; the engine never reads personal text.

## 6. Ranking, guards and record features

### 6.1 Score

One linear log-score serves completion and correction, so they are not two models:

`score(c) = a * log P_M1(c | previous two words) + b * log1p(frequency(c)) + g * log P_err(T | c, surface, layout) + d * recent(c) + h * distance0(c)`

- `log P_M1` is the word trigram backed off to bigram then unigram (unigram prior =
  lexicon frequency), the strongest partial-typing signal in both layouts in Round 4;
  it also produces empty-prefix context candidates. `log1p(frequency)` keeps the public
  frequency signal the Round-3 ablation showed matters; `recent` is the MRU/public-
  recency feature from the bounded personal ring (#428), zero without personal state.
  `log P_err(T | c)` is the noisy-channel edit likelihood from the error model (class
  prior plus insertion-deletion/substitution cost); for prefix completion the edit
  term is extra-key cost. `distance0` is 1 when the candidate key sequence equals `T`.
- Provisional defaults (data in `ranking.json`, not a ruling): `a=1.0`, `b=0.25`,
  `g=1.0`, `d=1.0` when personal recency exists; `distance0` is enforced by the
  distance-0-first guard, not only a soft weight. Round-4 combined logistic weights
  were fitted on typos only (they distrusted valid typed words), so they seed #464
  calibration instead of being defaults, with the public held-out reproduction and
  live FE25 precision/acceptance by surface.
- **Distance-0-first guard (default on):** if `T` is a valid lexicon key sequence, that
  exact word ranks before any correction, restoring the correct-word false-offer
  baseline measured in Rounds 1–5 (unguarded corrections produced 37–62 % false offers
  on correctly typed words); otherwise corrections can lead.
- **Suppress-valid-word guard (default off, exposed):** when `T` is a valid lexicon
  word, offer no correction candidates. It removes in-lexicon false offers but
  measured offered only 6.9–8.7 % of correct forms (OOV ones), where every remaining
  offer was wrong; whether that trade is wanted is policy, so it is a parameter.
- **Confidence / margin:** `candidate_min_margin_milli` compares top score against the
  runner-up and suppresses a list with a smaller lead; `0` (no policy suppression) is
  provisional default. An absolute threshold, if #308 wants one, is the same kind of
  per-surface parameter; the engine exposes scores and margin, not a display decision.
- **Whole word and named shapes:** exact/prefix completion and distance-0-first restore
  the in-lexicon exact-word ceiling; rare-key recall has a flat weighted-cost term so
  frequency/context decide; on-screen boundary shapes bring digit/space substitution
  into the same pool via their data edge.

### 6.2 Record features FE25 needs

The engine supplies offer facts; the frontend supplies session identity, monotonic
time, surface/layout/mode, outcome and latency; #428's writer owns hashing, storage,
the bounded ring and the reader.

| FE25 field | engine source |
|---|---|
| offer kind, cause class, first-error position | `candidate_kind` (`completion`/`correction`), `candidate_cause`, `candidate_first_error` |
| guard applied | `candidate_guard` bitmask |
| features used by score | `candidate_feature`: `frequency`, `recent`, `context`, `edit_cost`, `distance0` |
| model/rule version | `candidate_model_version` |
| offered reading | `candidate_text` (FE25 writer hashes it with the per-installation key; raw text is not stored) |
| outcome and latency | frontend boundary state (choosing calls `candidate_choose`; dismissing/typing on leaves the list unused), timing around `refresh`/`choose`; engine embeds no clock |

No display/selection policy is fixed here: how many are shown, when the window opens
and which key/tap selects remain #308's ruling; frontend tasks (#461–#463) use at most
one candidate above the margin parameter as provisional default, never auto-apply,
and never compute ranking or guards themselves (FE2, ReqMode3 — the engine's one
judgement/ranking rule).

## 7. Cost, failure modes, testing and dependencies

### 7.1 Performance and memory budget

Standing reference: about 1–2 ms per decision (within-word inter-key gap measured at
median 109 ms / p90 203 ms on this PC); device latency and phone memory are
`unverifiable-here` until #463/#464 measure them. The key path is binary-search prefix
lookup, bounded top-`N` heap, context table lookup and 1-edit variant lookup; measured
PC baselines are in `docs/CANDIDATE-MODEL.md` (single-edit retrieval ≤0.04 ms p90; C
completion kernels <0.25 ms at every prefix; context-table C kernel not built in the
measurement rounds). Targets for implementation, checked on this PC then device:
p50 ≤ 0.5 ms and p95 ≤ 2 ms per key for refresh, with no radius-2 work on the key path;
an idle search may take longer and must never block a key. Memory: shared lexicon state is 3.7–3.9 MB per layout for keys+frequencies, context
a few MB packed, no ≤2 deletion index (425–429 MB measured at startup); the artifact
loads lazily once per context and is shared by layers (the Python peak ~101 MiB is not
the target runtime). `meta.json` records the shipped artifact's measured sizes.

### 7.2 Failure modes (all fail closed, typing unaffected)

- data missing/unreadable/malformed or newer version: refresh returns 0 (diagnostic
  through the context/data gate), never a crash or composition change; a layout with
  no key index/error model for the surface or no composing word/Hangul text, word cap
  reached, or `keys_unreliable` after FE18 Backspace: empty list;
- syllable commit with delivered prefix no candidate shares: empty list, never a
  wrong-span replacement; unverified candidate text rejected at build/data gate;
- allocation failure/OOM on optional cache/idle result: drop it, keep typed text;
- personal state absent/corrupt/rolled back: fall back to public base; stale list
  selected after word change: `choose` returns 0 and changes nothing.

### 7.3 Testing plan

- **Engine fixture tests (ctest, fast inner loop):** a small deterministic lexicon
  and error files covering prefix search, exact lookup, every edit operator (adjacency,
  transposition as one edit, omission/insertion, doubling, rare-key recall, on-screen
  grid including `1`/ㅂ, `ㅠ`/space and number row/space), score terms and feature
  accessors, guards, candidate_max/dedupe/order, stale-list refusal, missing/malformed
  data fail-closed, and no per-layout branches (synthetic layout id with its own files).
  Add layout-replay goldens for both target layouts through `hunmin-sim --batch`.
- **Selection tests:** word-mode replacement delivers the candidate once and clears
  state; syllable-mode replacement filters the delivered prefix and delivers only the
  held span; FE18 pending-restore/`keys_unreliable` yields no candidate; FE1 text
  equality after `hunmin_text_precompose` on frontends.
- **Public held-out reproduction (Round 1–5 baselines):** a tool drives the engine over
  the public held-out word list and reports completion top-1/top-3 by prefix, each typo
  class (including transposition, doubling, rare-key and named on-screen shapes) and
  false offers on correctly typed words, beside the published tables in
  `docs/CANDIDATE-MODEL.md`. The corpus/list are bulk public data outside the repo, so
  this is an on-demand/opt-in test with the path passed as an argument (like the
  libhangul oracle check), not default ctest; a checksummed fixture subset guards the
  tool. Acceptance is reproduction of published baselines within stated rounding.
- **FE25, device and CI budget:** engine exposes the fields above; the shared C writer
  and Kotlin writer are pinned to one schema fixture and opt-out writes nothing (#428
  owns the fixture; #456 supplies the engine field test). #463 measures p50/p90
  latency and memory on emulator/device and names the host/device; until then the
  budget claim stays `[device]` pending. Run `tools/ci-time-budget.sh build` before
  adding any ctest registration; fixture tests stay in the cheap inner loop and
  unrelated tests do not load the full artifact.

### 7.4 Dependencies

| task | dependency on this design / this design on it |
|---|---|
| #428 / FE25 | optional personal state (recent-use ring, personal counts/confusion/key recency, reset/rollback) and offer record writer/reader; engine parameters/feature accessors are the handoff; FE24 works without it, public-only |
| #461 (TSF physical), #462 (fcitx5/IBus) | set `candidate_surface=physical`, present the list on their existing surfaces, call `candidate_choose`, write FE25 with the C writer; no ranking in adapters; Hanja `hunmin_suggest_*` unchanged |
| #463 (Android on-screen) | sets on-screen surface, uses KP13 keycap-grid error-model data, presents the keypad candidate surface, writes FE25 with Kotlin writer, measures device latency/memory |
| #464 (live evaluation/tuning) | reads FE25 records, re-runs the public held-out reproduction, proposes data/weight/threshold changes to `ranking.json`/error files and validates before/after |

## 8. What remains open (maintainer or requirement decisions)

1. **#308 show/select policy:** when to show, how many, absolute/margin thresholds and
   the selecting key; this design exposes parameters and provisional defaults only.
2. **Licence and redistribution:** whether derived aggregate counts from CC-BY-SA/KOGL/
   AI-Hub sources may ship, under which attribution/ShareAlike or approval terms, and
   whether the full 214k-entry artifact and context table or a pruned/Android subset
   ships; the design isolates the directory and writes provenance, the ruling is not
   the agent's.
3. **Boundary-inserted shapes (ㅠ→space, ㅂ→1):** the layer treats space/digit as a
   boundary, so live recovery needs pre-boundary interception or an undo/surrounding-
   text path across FE2/FE4/FE5/FE18 and the frontend tasks; data/evaluation exist,
   the live path is open for #308/#461–#463.
4. **Context table/pruning, weights, device latency and radius-2:** M1 counts are the
   largest variable data component; sparse layout, pruning/top-N, provisional weights
   and margin need #464's public reproduction and live calibration (no public model
   reached the 90 % acceptance bar). Device latency/memory stay `[device]` pending
   (#463/#464); radius-2 idle search enablement and bounds belong to #308/#464, key
   path at radius 1.
5. **Other layouts, English and personal-state ABI:** only `sin3-p2-basic` (physical)
   and `dubeolsik` (on-screen) have key indexes/error models first; other Hangul
   layouts return no candidates until data is added; English completion was not
   measured or included (`us-qwerty` has no composition). Personal-state provider shape
   and keyed-hash access belong to #428's schema/security ruling; overlay slots stay
   optional.
