# DESIGN-AUTOSWITCH-CANDIDATES — shared word recognition, autoswitch linkage and cross-script candidates (issue #482)

Status: **design revision 2 (2026-12-21), after design validation of commits `ea5f416` + `6774bb6`; no code, data file or ruling is changed by this document.** Requirement text lives only in the SPECs: `docs/SPEC-MODES.md` §ReqMode8 (maintainer direction, validity and autoswitch/candidate link), `docs/SPEC-FRONTEND.md` §FE24 (candidate model, scope, display, confidence, selection trial) and §FE25 (record schema extension), `docs/SPEC-SCHEMA.md` §Shared recognition data (data contract), and `docs/SPEC-ANDROID-KEYPAD.md` §KP27 (Android application). This document is the mechanism and the validation-response record. The existing candidate engine design is `docs/DESIGN-CANDIDATE-MODEL.md` (§11 covers the merged #456/#467 interface); the record design is `docs/DESIGN-SUGGESTION-RECORD.md`; the measurement record behind script/intent ranking is `docs/INTENT-RANKING.md` (#424, #445).

Evidence grades follow `docs/MODES-MEASUREMENT.md` §5 rule 7. The issue #482 premise records `engine-measured` readings on the current engine on `sin3-p2`: `opencode` reads `찹세칩` (NFD `ᄎᆞᆸ세칩`), `hello` reads `내쭈`, `/quit` reads `컈듴`. This revision also checked the committed data directly (`engine-measured` on this tree): `libhunmin/data/modes/en-US.json` has 118,150 sorted unique forms and contains `hello`, `open`, `code`, `quit`, `help`, `cd`, `ls`, `git`, but not `opencode` or `/quit`; the `/` key exists in `sin3-p2`, `sin3-p2-basic` and `us-qwerty` (sin3-p2 emits a jamo; us-qwerty emits `/`) and is absent from `dubeolsik`. Numbers marked *estimate* or *measure to fill* are design targets, not measurements.

## 1. Scope, invariants and out of scope

The requirement and its wording are in the SPECs listed above, not restated here. This design implements:

- one engine-owned **shared word-recognition model** used by ReqMode8's two reading validities (both language directions) and by the FE24 candidate model;
- **ReqMode8 validity and candidate-choice mode linkage** at the existing boundary/choose seams;
- **FE24 candidate-window extensions** on the existing Hangul composing layer (`sin3-p2`, `sin3-p2-basic`, physical; `dubeolsik`, on-screen): same-language completion/typo, opposite-language (Latin), command, Korean ending/particle-composed, compound, user/learned candidates, default display, confidence and the `1`/`2` selection trial;
- **FE25 record/ABI extension** for candidate language/source/confidence/result and the ordered frontend settlement/mode-switch contract.

**Scope decision (resolves validation B1).** Core cases (`opencode`, `/quit`, `hello`, and Korean words with endings) are typed in **Hangul mode**. Candidate generation, display and selection in this issue are served only when the active layer is composing Hangul; the existing engine behavior is explicit in `candidate.c`: `hm_cand_on_key` rejects a non-Hangul layer (`keys_bad`), `candidate_refresh` returns 0 when `!l->hangul_mode`, `pair_ready` returns false when `!l->hangul_mode`, and `candidate_typed_key_count` returns 0 in Latin layers. This design does **not** extend the candidate key log, composing word, replacement span, FE25 `ew` or candidate window to Latin mode. A **Latin-mode candidate window and Android English-page candidate strip are explicitly out of scope** for #482; they are not an open design question. ReqMode8's symmetric reading validity still runs in both directions, and Latin-mode keys still switch to Hangul at a boundary through the shared recogniser (no candidate window there).

Constraints and invariants: `ReqMode3`/`FE2` (one key rule/engine ownership), `FE3` (no frontend word buffer), `FE4`/`FE5`/`FE18` (one delivery, commit units, Backspace edits), `FE14` (data terms travel with data), `FE15` (append-only ABI), `FE21` (Hanja coexistence), `FE23` (focus clears per-document state), `FE25` (record security/bounded ring), `FE11` (thin adapters), `ReqMode7` (symmetry), `ReqMode9` (three-key guard), `ReqMode10` (no retroactive switch), `ReqMode13` (engine-owned autoswitch state/data gate), `ReqMode14` (OFF identity), `ReqMode15` (switch costs no word).

Out of scope: silent replacement of typed text except ReqMode8's clear one-sided boundary decision; `#308` final policy beyond the recorded trial defaults; Latin-mode candidate UI; unrelated layouts/UI redesign; sub-issues; raw corpora/personal text; per-layout branches in core code.

**Secure fields.** Existing editor-hint/secure-field rules (TSF19, Android secure editor handling, FE25) suppress autoswitch recognition/judgement, candidate display, FE25 recording and learned/user-word addition. Secure fields never feed the recogniser, write user words or hash recording tokens.

## 2. Shared word recognition: model, data and algorithms

### 2.1 Model, loading, cache and recognition result

Recognition is an engine-owned, context-cached service in `libhunmin`, loaded through `hm_data_dirs`. One read-only parsed cache per `hunmin_ctx` is shared by its layers: `lexicon.bin`, the new recognition files, and the sorted `modes/en-US.json` word array are parsed once per ctx and referenced by layers (not re-parsed per layer); per-layer state keeps only the person-owned user words and the optional personal overlay handle. Existing `hm_cand_data` (`ctx->cand`) is the single candidate/lexicon cache home; recognition data is attached there or in one sibling ctx cache with the same lifecycle, freed on `hunmin_ctx_free`. Lazy loading is prepared off the key path (`candidate_prepare`/recognition prepare); missing/malformed/newer data fails closed per source. `hm_modes_data_present` remains a bounded probe (no full parse) and its cached answer is combined with the recognition presence probe once per ctx (§5.4).

The query returns:

```
recognition result:
  recognized  bool                 -- this reading is a word/form under loaded data
  sources     enum set             -- dictionary, lexicon, command, symbol-command,
                                      compound, ending/particle, user, learned
  parts       optional decomposition -- compound/stem+ending split for tests/diagnostics
```

The same query answers ReqMode8's two validities and supplies candidate pools; no frontend carries a recogniser. It changes no composition state and does no I/O on the key path.

### 2.2 Data sources, terms and isolation (concrete)

Sources are recorded with **logical source identifiers + SHA-256 hashes** (no machine-local paths; §2.5). Raw corpora/dictionaries stay outside the repository and packages.

| source | what is used | terms / isolation |
|---|---|---|
| `libhunmin/data/modes/en-US.json` + user dictionary | English dictionary (`en_US`, existing SCOWL/BSD artefact, 118,150 forms measured) + person-owned user words | separate `modes/` data component (`hunmin-en-us`, B3); `LICENSE.md`/`meta.json` |
| `libhunmin/data/candidate/lexicon.bin` | 214,493 existing Korean lexical forms/frequencies + M1 contexts | candidate artifact `LICENSE.md`/`meta.json` (public round-6 training split: Korean Wikipedia CC BY-SA 4.0/GFDL, AI Hub under the 2026-12-21 ruling, National Institute of Korean Language 2003 survey KOGL Type 1, tldr CC-BY 4.0); derived data only |
| `libhunmin/data/candidate/recognize-ko.bin` (new) | (a) ending/particle forms from `kfreq-particles` (155 rows) and `kfreq-endings` (521 rows); (b) stem-class/part-of-speech table and Hangul word forms derived from the public `krdict` dump of the National Institute of Korean Language Korean Basic Dictionary (56,555 entries, 33,184 Hanja-origin in-tree; the source dump is fetched by the existing fetch procedure, never committed); (c) bounded derived candidate forms (stem + ending/particle) selected by data caps | KOGL Type 1 for kfreq; CC-BY-SA 2.0 KR for krdict-derived tables, attribution and ShareAlike terms recorded in the candidate artifact's `LICENSE.md`/`meta.json`; raw XML/dump and corpora excluded. Builder extracts POS/classes, filters valid Hangul forms, records rejected counts and hashes |
| `libhunmin/data/candidate/recognize-latin.bin` (new) | command vocabulary + Latin word/command counts: tldr-pages (content CC-BY 4.0, scripts MIT), `mathiasbynens/dotfiles` (MIT), Python documentation module index (PSF License 2; examples 0BSD), Rust standard library documentation (Apache-2.0 OR MIT), `psf/requests` (Apache-2.0), `pallets/flask` (BSD-3-Clause). AI Hub 119 mixed-English list is not used in the first `recognize-latin.bin` (already attributable under the ruling if added later). | attribution/terms per source in candidate `LICENSE.md`/`meta.json`; derived token counts/forms only, raw corpora outside. **Excluded from the first artefact:** man-pages 6.20 (mixed per-page terms, not audited per token), Stack Exchange sample (CC BY-SA 4.0 mixed vintage; not needed for command vocabulary), KLDP, package metadata, OpenJDK, Wikimedia edit histories |
| `libhunmin/data/candidate/recognize-rules.json` (new) | shapes, symbol-prefix list (`/`), allowed suffix classes/min length, compound bounds, Korean attachment/allomorph condition vocabulary | builder-written method/rules with provenance in `meta.json`; doctor-checked |
| person-owned user dictionary / learned store | explicit/opt-in Hangul/Latin/command forms | outside repo/packages; frontend writes, engine reads; separate reset from FE25 (§2.4) |

**Concrete word paths (no hardcoded lists).** `hello` is in `modes/en-US.json` (measured). `opencode` is absent from `en-US`; it is recognised by the data-declared compound DP from `open` + `code` (both in `en-US`). `/quit` is absent from `en-US` as a whole and `/` is in the data-declared symbol-prefix list; `quit` is in `en-US` (measured), so the symbol-prefix rule recognises `/quit` with source kind `command`. `quit` also enters command vocabulary/completions from public command-corpus tokens where present; the `/quit` recognition does not depend on a hardcoded `quit` string in code. `/` is a key of `sin3-p2`/`sin3-p2-basic` (emits ㅋ/ᅩ), so physical `/quit` keys compose Korean `컈듴` while the Latin reading is `/quit`; `dubeolsik` has no `/` key, so `/` is a boundary there and `/quit` command-form composition applies on layouts whose key map includes `/` (`sin3-p2`, `sin3-p2-basic`; `us-qwerty` has `/` for Latin layout reading).

### 2.3 Latin and Korean recognition, ending/particle composition and old-Hangul carve-out

The Latin reading is the engine's existing replay of the raw word keys on the active Latin layout. It works in both language modes for validity; the candidate key log stays Hangul-mode only (§1, §4.1). Rules in `recognize-rules.json`:

- **Word shape:** lowercase ASCII letters with internal `'`/`-` (the existing `en-US` shape); lookup folds ASCII case. Covers `hello` and dictionary/user words.
- **Command token shape:** data-defined, initial candidate `[a-z][a-z0-9._+-]*`; command vocabulary/completions in `recognize-latin.bin`.
- **Symbol-prefixed command forms:** a declared prefix (initial `/`) + suffix meeting the data minimum and recognized by a data-declared allowed class set (initial: command vocabulary, English dictionary, user/learned). Source kind is `command` for the symbol-prefixed form (so `/quit` is `ck=command`, `co=1` in Hangul mode). `/xyzzy` fails closed; a `/`-form whose suffix class is not allowed fails closed.
- **Compound/composed words:** if exact lookup fails, a bounded DP over the reading tries 2..`compound.max_parts` parts, each at least `compound.min_part_len` (initial 3) and total at most `compound.max_len` (initial 32), each part recognized by dictionary/command/user/learned words (no recursive compound beyond the bound). `opencode` -> `open`+`code` with source `compound`; a whole form in the user dictionary recognizes directly with source `user`/`learned`.
- **User/learned words:** exact match from the person-owned store (§2.4). FE25 hashed personal state is not a raw-word source.

**Korean recognition and ending/particle composition.** The Korean reading is the engine's replay on the active Hangul layout (NFD conjoining jamo, compared NFC/composed against data). The Korean lexicon is `lexicon.bin` ∪ Hangul word forms in `recognize-ko.bin` ∪ user/learned words.

1. Exact lookup (lexicon, derived dictionary forms, user, learned) -> recognized.
2. Otherwise data-driven suffix decomposition using `recognize-ko.bin` forms/classes and `recognize-rules.json` generic condition vocabulary (final consonant present/absent, stem class, irregular class, vowel harmony, contraction) and bounds (`max_ending_len` initial 6, `max_attachments` initial 2). A matching suffix sequence must leave a stem in a recognized Korean lexicon/user/learned form whose class accepts the ending/particle and whose allomorph condition holds. The engine implements only the generic predicate evaluator; ending/particle forms, classes and allowed combinations are data. Example `학교에서` decomposes with lexicon `학교` (noun class) + particle `에서`; `찹세칩`/`컈듴`/`내쭈` have no valid decomposition in data and are not recognised unless data/measurement later proves one. Initial rules cover particles, regular endings and data-declared irregular classes; coverage is measured (§2.6), not assumed.
3. **Old-Hangul explicit carve-out (resolved).** If the active Hangul layout's load-time `old_hangul` capability is true **and** the reading contains a jamo outside the modern 19/21/28 sets, Korean validity for that reading is the existing `hunmin_hangul_valid_old` widened structural rule (the 2026-11-01 layout-derived 옛한글 option), not lexical recognition. Every other reading — all modern readings on every layout, and all readings on a layout without `old_hangul` — uses lexical/ending recognition only. There is no open interaction left. No other structural-syllable validity remains.

### 2.4 User dictionary, learned words, personal state: writer, format, ownership, reset

This resolves the requirement-fidelity contradiction between recognition from added/learned words and FE25's hashed state:

- **One person-owned store.** User-added words and learned words live in the same plain-text user dictionary file outside `libhunmin/data/` and packages: UTF-8, one entry per line, trailing ASCII spaces trimmed, blank lines and UTF-8 BOM tolerated, `#` starts a comment; entries are Hangul syllables (normalized NFC for lookup), Latin words (the `en-US` shape) or command forms (the declared command/symbol shapes); lines outside the declared shapes are skipped with a warning; bounded line length (data/doctor cap, e.g. 256 bytes) so the file cannot be abused. The frontend's existing per-person store owns persistence and the explicit user-visible editor/add action; the engine only loads/reads it (`load_user_words` / recognition user source) and **never writes it**. `add_user_word` remains an in-memory load into the current layer/session; persistence is the frontend store's write.
- **Learned words.** Learning a new raw word (one not in public lexicon/data or the user dictionary) happens only through the frontend's opt-in user-visible learned-word path, which writes the word into the person-owned user dictionary store above (secure fields suppress it). It is never written into public data, the FE25 ring or a hashed state that cannot supply raw validity. A choice of an existing public/user word may update FE25 personal-state counts; that is calibration/frequency, not new raw vocabulary.
- **FE25 personal state is an overlay only.** Hashed FE25 records/personal state supply personal frequency/recency and confidence calibration for words already recognized by public data or the user dictionary. It cannot make an unknown raw word valid; no raw text is stored in the ring or state.
- **Format/ownership/reset summary:** format as above; frontend store owns write/persistence, engine read-only; the user-dictionary reset/delete is a separate user action from the FE25 suggestion-record reset (`hunmin_suggestion_session_reset`/FE25 reset does not delete user words; clearing user words does not clear FE25 state). Existing plain-text user dictionary behavior is extended from English-only to the three forms.

### 2.5 Provenance, logical source ids, doctor, existing-artifact migration, size/cache limits

- **Logical provenance.** Every new builder records `source.inputs[]` entries with a logical source id, SHA-256, format, split/method role and source terms reference — never a machine-local absolute path. CLI arguments pass host paths only for reading; the builder writes only the logical id/hash. `meta.json` and `LICENSE.md` generated by the builder follow this rule.
- **Existing artifact violation (B8).** The committed `libhunmin/data/candidate/meta.json` and `LICENSE.md` currently contain `C:/Users/pc/...` paths from the #456 builder. They are not hand-edited here. The implementation task updates the builder to accept logical source ids (`logical_id=path` mapping) and regenerates `meta.json`/`LICENSE.md` through the builder (preserving artifact bytes for the data files and recording the logical ids/hashes; any differing counts are recorded by the builder). The doctor gains a machine-path rejection check (patterns for drive-letter paths, `/Users/`, `/home/`, backslashes) and is only enforced after that builder regeneration; the check then applies to every data directory's provenance. No silent hand rewrite of generated files.
- **Doctor checks.** `check_candidate` validates the new files: schema/version, required meta/licence fields, logical ids/hashes and no machine-local paths, shapes/sort/unique, finite bounded rules/caps, cross-file references (layout ids exist, layout data hash), counts, no raw-text fields, file-size/entry caps. `schema-contract` and `candidate-fixture-check` gate it; bounded header/shape/fixture validation (no full inference/replay).
- **Size/memory/load caps (measured baseline + design targets).** Existing committed candidate artifact: 23,745,428 bytes across its 10 files (measured `docs/IMPLEMENTATION-456.md`); existing `modes/en-US.json`: 1,493,294 bytes / 118,150 sorted unique forms (measured this tree). New files are estimated, not measured: `recognize-latin.bin` target ≤ 2 MiB / ≤ 300,000 entries; `recognize-ko.bin` target ≤ 4 MiB / ≤ 250,000 entries including derived forms; caps recorded in each file header/meta and enforced by loader/doctor (initial limits 8 MiB per recognition file, 500,000 entries per file, 512 KiB per rules JSON; exceeding a cap fails closed). One parsed cache per ctx; target total parsed recognition delta ≤ 12 MiB over the existing candidate artifact, loaded lazily/prepared off the key path; actual sizes/memory/load time are *measure to fill* in §2.6.

### 2.6 Recognition measurements (to run at implementation/measurement)

Public data only (round-6 document-level held-out split seed 451 proportion 0.2; command/code corpora §2.2; no maintainer log/mail). Corpus paths are arguments; raw corpora are never committed. Measure and record:

1. Korean lexical/ending recall on held-out words/inflected forms; Latin dictionary/command/compound recall; user/learned recall; `opencode`, `/quit`, `hello`, `안녕`, `학교에서` fixed cases.
2. Wrong-mode false-valid and both/neither rates on held-out tokens/readings per layout/direction (`sin3-p2`, `sin3-p2-basic`, `dubeolsik` where applicable); tune data rules/bounds from data, never code word lists.
3. Recognition query p50/p95 µs, candidate refresh p50/p95 ms against existing PC targets (p50 ≤0.5 ms, p95 ≤2 ms), size/memory/load deltas; device numbers `[device]` pending.
4. Record measured values with evidence grade; the findings of `docs/INTENT-RANKING.md` (#424/#445: public held-out script/intent ranker numbers, maintainer-log reference figures, no row reached the 90% accept bar; show and accept separate) motivate confidence calibration/ranking but are not validity evidence. `tools/ci-time-budget.sh` is run before test registrations.

## 3. ReqMode8 validity algorithm and event ordering

The requirement is `docs/SPEC-MODES.md` §ReqMode8 (including the explicit old-Hangul carve-out and user/learned semantics). Mechanism:

### 3.1 Validity and switch

At the boundary the engine already has both readings (`latin_out` from replaying keys on the Latin layout; the Korean reading from the layer word/`hangul_out`). Replace the old predicates:

```
english_valid = recognize_latin(latin_reading, user_words)        # data sources §2.3
hangul_valid  = recognize_korean(korean_reading, user_words)      # data rules §2.3; old-Hangul carve-out
if active mode == Hangul:
    if english_valid and not hangul_valid: deliver Latin; judge = LATIN
    else: deliver Korean; judge = -1
if active mode == Latin:
    if hangul_valid and not english_valid: deliver Korean; judge = HANGUL
    else: deliver Latin; judge = -1
```

Gates stay in order: `autoswitch` ON, `latin_id` present, ReqMode9 `JUDGE_MIN_KEYS` (3 key inputs), data readiness/gate, `keys_unreliable`/FE18 abstain, secure-field bypass, `judge_timing`/`judge_hold` display uses the same validities (display only). Missing data fails closed; no recognition means not valid, never switch. The old `/` key physical mapping on `sin3-p2` is naturally in the raw key log; `opencode`/`hello`/`/quit` in Hangul mode have recognised Latin readings and unrecognised Hangul readings -> one-sided boundary switches to Latin; if Korean and Latin are both valid or both invalid, no switch occurs and the candidate window presents alternatives.

### 3.2 Boundary ordering

1. The shared classifier runs first; selection keys are handled before feed (no boundary). On a boundary key, `boundary()` flushes the in-flight syllable, takes both readings before `keys_clear`, runs recognition, evaluates the formula, clears keys/word, invalidates the candidate list, commits the judged/current-mode word once, and records the pending judgement.
2. Frontend delivers the commit, consumes `take_judgement()` and applies the mode change for later keys (ReqMode3/ReqMode10).
3. Candidate window is for the composing word before the boundary; boundary invalidates it. A boundary key is never a selection and never silently applies a candidate. Candidate selection is explicit; the candidate choice mode switch follows §3.3.

### 3.3 Candidate choice, pending judgement and context ring

`candidate_choose(l, engine_index, out)` keeps the replacement/span rules; on success it clears composing state and updates context ring with the chosen word (existing `hm_cand_on_choose_done`), then sets the pending judgement:

- **Success + candidate language differs from active layer language:** pending judgement = candidate language (`HUNMIN_LANGUAGE_HANGUL`/`LATIN`).
- **Success + same language:** pending judgement = none (`-1`).
- **Failure / stale index / out-of-range / suspended / invalid candidate:** returns 0, changes no text/list/judgement; no pending judgement is set. Existing stale-round settlement behavior remains (unselected outcome at the next boundary/refresh), no mode switch occurs.
- **Precedence/clear:** selection is a swallowed key, so a boundary judgement cannot be produced in the same event. `candidate_choose` overwrites any stale pending judgement with its result (none or language); reset, language toggle, external text and a non-judging boundary clear it; `take_judgement` consumes and clears once. Frontends call it once per event (after boundary or after candidate selection). `take_judgement` is not called while a selection is still pending delivery (TSF queued path waits for drain; §5.2).

**Context ring ordering:** `candidate_choose` adds the chosen word to the candidate context ring first; then the frontend settles FE25 and applies the mode switch. A mode switch clears the candidate context ring (`hm_cand_on_layout_change`), so an opposite-language chosen word does not leak into the next Korean word's context; FE25 already captured suggestion-time features/hashes, so clearing does not lose the record. Same-language choice leaves the chosen word in the ring as today.

## 4. Candidate engine extension (Hangul composing layer)

### 4.1 Types, accessors, guard contract and Latin-mode boundary

Candidate entries gain orthogonal axes while keeping existing relation kind/cause:

- `language`: `hangul` | `latin`;
- `source_kind`: `lexicon` | `dictionary` | `command` | `compound` | `ending` | `user` | `learned` | `other` (precedence when several: learned > user > command > ending > compound > dictionary/lexicon);
- `opposite`: `1` iff candidate language differs from active composing language;
- existing `candidate_kind(i)` stays `completion`/`correction`; exact same-script or opposite exact form has distance 0, `completion`, cause `none`, `ed=0`.

**Proposed append-only symbols** (names finalised at implementation with `libhunmin/tests/abi/symbols.txt` acceptance; no existing signature changed):

| symbol | contract |
|---|---|
| `candidate_language(l, i)` | `"hangul"` / `"latin"`, `""` invalid |
| `candidate_source_kind(l, i)` | source enum above, `""` invalid |
| `candidate_opposite(l, i)` | 1/0, -1 invalid |
| `candidate_shown_count(l)` | displayed count after `candidate_show_exact`/`candidate_shown_max` (0..8) |
| `candidate_shown_index(l, shown_rank)` | engine index of displayed rank, -1 out of range |
| `candidate_select_target(l, ev, &shown_rank)` | see §4.5 |
| `candidate_confidence(l, i)` | provisional relative confidence percent 0..100 for a shown candidate, `NAN` invalid |

Existing `candidate_typed_key_count` keeps its contract (0 in Latin/one-language layers; candidate key log remains Hangul-only); `candidate_refresh`/`pair_ready` remain Hangul-mode-only. This is the explicit B1 scope.

**Exact-entry guard contract (resolves B2).** Keep the existing option/accessor bit contract used by all frontends and tests:

- `HUNMIN_CANDIDATE_GUARD_DIST0_FIRST_ENTRY` marks **only the exact typed word in the active composing script** (same-language exact candidate, key sequence == typed `T` and text == typed current-script reading); `candidate_show_exact=0` continues to hide any entry carrying that bit, `1` shows it. No frontend filtering code changes.
- An **opposite-language exact candidate** (candidate language != active composing language) does **not** carry `DIST0_FIRST_ENTRY`; it remains display-eligible under `candidate_show_exact=0`. It still has `distance0=1` and is ranked first by the engine's distance-0 ordering/source score when no same-script exact entry hides it.
- When **both readings are exact** (same-script candidate and opposite exact candidate exist), the engine orders the same-script exact entry first with `DIST0_FIRST_ENTRY` (hidden if `show_exact=0`), then the opposite exact entry (display-eligible, no guard bit). If the same-script exact entry is shown (`show_exact=1`), both are display-eligible; the exact guard still ranks same-script first and sets the mapped `gm` guard bit only for that entry.
- `candidate_list_guard` `DIST0_FIRST_ACTIVE` is set when the same-script exact guard applied; FE25 `gm` mapping remains 0x0001/0x0002 only. Clarify the `hunmin.h`/DESIGN-CANDIDATE-MODEL wording to "exact typed word in the active composing script; opposite-language exact candidates are not marked". Tests cover same-script exact alone, opposite exact alone, both readings exact, and `show_exact=0/1`.

### 4.2 Candidate pools (concrete, bounded, no hidden index)

All candidate generation is in the engine. Caps/parameters are data (`ranking.json`, `recognize-rules.json`, error models) with doctor-checked ranges; candidates never mutate text until `choose`.

1. **Same-language Hangul (existing):** lexicon key-index prefix completions + one-edit corrections; existing ranking/guards/bounds; exact written word guard per §4.1.
2. **Korean ending/particle-composed candidates:** the builder materialises a bounded **derived candidate table** into `recognize-ko.bin` (or a sibling derived file under `candidate/`): high-frequency stem+ending forms selected by data cap (initial ≤ 50,000 derived forms total; top per-stem/ending caps by data), each with NFC text, stem lexicon word id, data frequency/prior, source tag `ending`, and per-layout canonical key sequences generated/verified offline by the same engine replay the builder already uses. The existing per-layout key indexes gain these derived entries (data only; doctor checks sorted/unique/replay verification). Recognition rules still decompose arbitrary forms for validity beyond the materialised cap; those unmaterialised forms are not candidate completions but their exact same-script typed text is valid and needs no replacement. `학교에서` is recognized by rules; it is offered/matched as a candidate only if within the materialised derived table (measure coverage/size). No runtime layout replay to synthesize key sequences.
3. **Latin dictionary/command/user candidates from the Latin reading (opposite-language in Hangul mode):**
   - Reading `R` is replayed from the same keys on the Latin layout (existing `latin_reading`); no candidate key log is needed for Latin strings.
   - **Exact:** if `R` is recognised (dictionary/command/symbol-command/compound/user/learned), include it as an opposite-language candidate with source kind (for `/quit`, `command`; for `opencode`, `compound`; for `hello`, `dictionary`) and `co=1`.
   - **Completion:** `modes/en-US.json` is a sorted unique array (measured on this tree) and `recognize-latin.bin` is sorted/unique, so a bounded binary-search prefix range over the loaded arrays yields dictionary/command completions; user/learned words are checked by prefix scan bounded by user-dictionary size/line caps. Prefix range scan bounded by data caps (`prefix_top_m`/`prefix_scan_cap`, `candidate_max_variants`); ties by data frequency/source. For a declared symbol prefix `/`, strip the prefix, prefix-search command vocabulary plus allowed suffix classes (dictionary/user/learned/command as declared) and prepend `/`, producing command candidates `/quit` from prefix `/qu`; source `command`. For a compound prefix (`openco`), a bounded **prefix decomposition** over 2..`compound.max_parts` recognized part splits of `R`, where the last part is a prefix matched by the same sorted dictionary/command range, concatenates parts until the compound length cap (e.g. `open`+`co` -> `open`+`code` = `opencode`), source `compound`; caps `compound_prefix_splits`/`compound_prefix_candidates` in data. Full exact compounds are handled by recognition.
   - **Corrections:** one-edit variants of the Latin reading over the data-declared Latin edit alphabet (substitution/insertion/deletion/transposition/doubling) are generated and looked up in the sorted arrays by binary search (same bounded edit enumeration as existing pool, bounded by `candidate_max_variants`/`correction_pool_cap`); symbol-prefixed forms edit the suffix only and keep the prefix; no precomputed deletion/compound index. Compound/ending corrections are not promised beyond what exact/completion rules produce; measure.
4. **Existing M1/context and personal provider:** only Korean lexicon candidates and materialised derived Korean forms carry a public Korean lexicon `word_id` (derived forms carry their stem id for metrics/context); Latin/command/compound/user/learned candidates have no M1 context/personal word id (§4.3).

Hanja/FE21 suspend still clears/invalidates FE24; stale generation makes `choose` return 0.

### 4.3 Scoring, features, backoff, identity and personal-provider scope

Keep the existing score form plus data-driven source weights/biases in `ranking.json` (schema versioned; profiles keyed by `(surface, layout, script, kind/source)`):

```
score(c) = a*context(c) + b*frequency(c) + d*recent(c) - g*edit_cost(c)
           + source_weight[source_kind, language] + source_bias[source_kind]
```

Feature values, backoff and FE25 `fm` recording by candidate identity:

| candidate source | identity / word id | context (`fm` 0x0004) | frequency (`fm` 0x0001) | recent/MRU (`fm` 0x0002) | edit_cost (`fm` 0x0008) |
|---|---|---|---|---|---|
| lexicon | `lexicon.bin` word id | M1 log P (existing) | `ln(1+pub_freq+personal)` | provider recent flag | existing |
| ending (materialised) | stem's lexicon word id | stem M1 context + data ending prior | stem frequency + data ending prior + personal count via stem id | provider recent for stem id (derived `mr` age from id) | data |
| dictionary / command / compound / user / learned | no Korean word id; `(lang, source, form index/hash)` identity in pool | data neutral backoff (initial 0.0); `fm` context bit clear, `cx=0` canonical | data count from `recognize-latin.bin` or user/learned data prior (e.g. `ln(1+pseudo_count)`); if source has no count, bit clear `fq=0` | unavailable: bit clear, `mr=4294967295` canonical | Latin reading edit cost from versioned error data (0 for exact) |

- `fq/cx/kf`: micro-units int32 copied from engine; when the corresponding `fm` bit is clear the field is canonical zero as existing schema requires; `mr`/`kr` sentinel rules unchanged. `fm` bits are only set for values actually used; every non-lexicon source still records `sc` (combined score) and `ck`/`cl`/`co`, so cross-source scores are comparable via calibrated `sc` and grouped by source/language. `distance0` is recorded as `1` in the engine feature accessor/guard (`guard`/`sc`/`rk`); the v1/v2 `fm` bit vocabulary is unchanged (no new feature bits promised; if calibration later needs one it is a schema/model revision).
- **Personal provider scope:** `hunmin_candidate_personal_state` callbacks keyed by public Korean lexicon word id (`word_metrics`, `recent_word_ids`) are consulted only for candidates carrying such an id (§2.4/table); Latin/command/compound/user/learned never match those callbacks and use public/user data priors. The provider's `calibration` callback (score scale/margin offset per surface) applies to all candidates as today. `key_recency` applies to Korean key tokens; Latin/opposite edit costs use versioned Latin edit data. Ending-derived candidates inherit their stem id for `word_metrics`/recent matching and record source `ending`.
- **Guards:** distance-0-first ordering/guard per §4.1; suppress-valid unchanged default off; `candidate_min_margin_milli` engine default 0 (trial alignment: TSF's current 250 default is explicitly changed to 0 in this issue; env override remains; fcitx5/IBus/Android already 0); data rules/caps finite and doctor-checked.
- **FE25 `rk`/`on`:** both refer to the **displayed list**: `rk` = displayed rank (0..shown_count-1, after exact hiding and `candidate_shown_max` cap), `on` = displayed count (1..8), across all languages/sources. Engine index is internal and maps through `candidate_shown_index`; never write engine index as `rk`.

### 4.4 Default display, trial, confidence

- Trigger: whenever `candidate_refresh` returns non-empty shown list, the candidate window presents it by default; no new opt-in beyond existing candidate availability/data and existing candidate-enable preference (defaults on); FE25 recording remains a separate opt-in. Missing data/empty shown list hides the surface.
- Trial defaults (2026-12-21, not #308 ruling): `candidate_shown_max=2`; `candidate_max=5` hard cap 16; `candidate_show_exact=0`; `candidate_min_margin_milli=0` (uniform across frontends; TSF changes from 250); tap/click always selects; `candidate_digit_select=1`; `candidate_select_key=0`.
- **Confidence formula version 2:** provisional relative confidence = stable softmax over the shown candidates' quantised scores as existing, now defined for **every shown candidate including a single shown candidate = 100%**: call this formula `relative-shown-softmax-v2` in the shared helper (`candidate_confidence.h`), Kotlin mirror, Python reader and report `confidence_stats.formula`. Model/rule version `mv` identifies the formula/model version (or candidate model version includes the confidence formula suffix). Update `tests/suggestion/confidence-vectors.json`, C/Kotlin/Python vectors and reader expectations together. Confidence is display/record only; never ranks, guards, filters or auto-applies.

### 4.5 Selection target API, shown mapping and conflict rules (resolves B4)

Proposed signature:

```c
int hunmin_buffered_preedit_candidate_select_target(
    const hunmin_buffered_preedit *l, const hunmin_key_event *ev,
    int *shown_rank_out);
```

Return values:

- `>= 0`: engine index of the claimed displayed candidate. `*shown_rank_out` = 0-based displayed rank (0..shown_count-1); caller may call `candidate_choose(l, returned_engine_index, out)`.
- `HUNMIN_CANDIDATE_SELECT_CURSOR` (`-2`): the event is claimed by the configured single-key binding (`candidate_select_key`/`_shift`), whose target is the frontend's highlighted/cursor displayed row (presentation state as today); `*shown_rank_out = -1`; frontend resolves cursor rank through `candidate_shown_index(l, cursor)` (or 0 default) then chooses.
- `-1`: event not claimed; caller falls through to normal classifier result.

Validity/stale rules: requires non-NULL `l`, non-suspended FE24 list, current fresh list (`count>0`, `list_gen==gen`), `ev->candidates_open != 0`, `ev->id == HUNMIN_KEY_TEXT`, no chord mods, and no Hanja active (suspended). A stale/empty/closed/suspended state returns -1 (not claimed) and does not mutate anything. Event match:

1. Configured `candidate_select_key`/`_shift` is checked first; if it matches, return `-2` (cursor semantics). If the configured key is itself plain `1`/`2`, it wins over the digit trial.
2. Otherwise, if `candidate_digit_select != 0`, trial digits: plain base `'1'`/`'2'`, no Shift, no chord mods; rank = base - `'1'` (0 or 1); claimed only if `rank < candidate_shown_count(l)`; return engine index via `candidate_shown_index(l, rank)` and set `*shown_rank_out=rank`. If the rank is absent (e.g., `2` with one shown), return -1 (unclaimed: normal typing/boundary, window closes as for any key).
3. Closed list (`candidates_open=0`), empty list, stale list or Hanja session: -1; digits keep normal typing/boundary including ReqMode6 digit runs on `sin3-p2` and dubeolsik digits.

`hunmin_buffered_preedit_classify` returns `HUNMIN_KEY_CANDIDATE_SELECT` iff `candidate_select_target(...) != -1`. Frontends call the target API to get the engine index/rank; taps use `candidate_shown_index` for the tapped displayed row. No frontend duplicates digit/language/source logic.

## 5. Selection key rule, frontends and data gate

### 5.1 Shared classification and Hanja/Android rules

Precedence remains: language key -> FE24 selection binding (only current open FE24 list, not suspended, via §4.5) -> open-list navigation keys -> application chords -> named/unmapped boundary -> feed. Hanja/FE21 active or suspended keeps Hanja list keys (including digits) first; TSF's Hanja `EatsListKey` ordering stays first; no two lists coexist. Digits closed behave as normal layout keys/boundaries (including sin3-p2 ReqMode6 and dubeolsik literal digits). Android on-screen keypad has no digit selection keys on text pages (tap/click remains); hardware digit key events on a physical keyboard use the same classifier/target when the candidate window is open. The Android candidate strip stays on the Hangul TEXT page only (§1).

### 5.2 Pending-judgement ordering across frontends (resolves B6)

Common event contract for a candidate selection:

1. Selection key/tap is intercepted before feed/boundary; resolve engine index via §4.5/`candidate_shown_index`; call `candidate_choose`.
2. On success, deliver the chosen commit text through that frontend's delivery path (immediate commit, or TSF interim queue/drain).
3. Settle FE25 for the selection before applying the mode switch:
   - Immediate/confirmed delivery: the selection is an explicit word boundary; settle selected candidate `kept` at the selection event/boundary with `sd` preserved and `mc = candidate language` if it differs from logged `mode`, else `none`; record `cl/co/ck/cf` captured at suggestion time. Then apply mode switch.
   - TSF queued/interim (`ApplyChosenCandidate` returns `Queued`): keep selected-uncommitted `pending` with `sd`; settle `kept` only when the interim drain confirms accepted delivery, then apply mode switch; if drain refuses/focus is lost before settlement, existing settlement (`unknown`/`mode-switched`) applies, no mode switch, `mc` = `unknown`/`none` as observed; if Backspace removes before settlement, `backspace-undone` with `mc=none` (no mode switch because not yet applied).
   - Delivery refused/failed after choose: settle selected candidate `unknown` (existing), do not apply mode switch (`mc=none` if known no switch, else `unknown`).
   - Stale/failed `candidate_choose`: no selection record write, no mode switch; pending round is settled by normal boundary/refresh settlement (existing behavior), mode-switch result `none` if it settles unselected/unknown.
4. Apply the pending judgement: call `hunmin_buffered_preedit_take_judgement()` once immediately after step 3. If it returns a language different from the current layer language, call the frontend's existing mode-switch path (which performs `toggle_language`/adopts the slot) after the commit text is delivered; the chosen word is already committed in the chosen script and the next key uses the new mode (ReqMode10). If same/no judgement, do nothing. A mode switch clears the candidate context ring as existing layout/mode change; chosen word ring insertion occurred inside `candidate_choose` before that (§3.3).

Per frontend changes (implementation task; adapters stay thin):

- **fcitx5:** `hunminadapter.cpp` candidate-select branch currently calls `hunmin_candidate_frontend_handle_select_key` and returns without `applyJudgement`; update it to let shared glue call choose/deliver/settle, then call existing `applyJudgement()` before updating UI/accepting. Shared `candidate_frontend` returns whether a judgement needs reading or adapter calls `take_judgement` after select success; use one path for configured/trial/tap. Candidate view detail shows confidence for every shown row. Settings/autoswitch status reads combined data status and shows missing component (English vs recognition) message. FE25 writer gets v2 fields.
- **IBus:** `hunmin_state_key` CANDIDATE_SELECT branch currently returns after `handle_select_key`; update to call shared select, then `apply_judgement(s, &switched)` / adopt mode after kept settlement, emit preedit/commit/UI and record `judged_pending/language`; tap path similarly. GSettings defaults unchanged trial; view detail confidence every shown.
- **TSF:** `ChooseSuggestion` already `candidate_choose` -> `select_at` -> `ApplyChosenCandidate`; add mode-switch call after confirmed delivery (`ApplyJudgement(pic)` after accepted-now, or after queued drain accepted, before clearing pending record state/mode) and ensure `take_judgement` is not consumed early by key/test paths while selection is queued. `mc`/`cl`/`co`/`ck`/`cf` written; accepted-now settled kept before switch; queued kept at drain then switch; refused unknown no switch. Rows show confidence every shown. Candidate strip/suggestion state unchanged on Hanja precedence; TSF margin default changed 250 -> 0 (explicit config change, test updated).
- **Android:** tap `commitCandidate` calls `chooseCandidateDeliver` (commit) then settle selected `kept` (existing tap writer call; keep ordering before mode switch), then adopt pending judgement via a new `ModeToggleOrigin.CANDIDATE_SELECTION` origin: add enum value, show mode toast (explicit candidate-driven language change), update KP19 origin tests/table; `toggleHangulEnglish(CANDIDATE_SELECTION)` toggles engine/touchEngine/language slot; ensure the selected round is already settled kept so `settleCandidateModeSwitch` does not convert it to `mode-switched` (it still clears candidate context ring/UI). Hardware digit select keys use the same path. Candidate strip stays Hangul TEXT page; English page unchanged. `SuggestionMapping`/writer v2; JNI pass-throughs new accessors/status; user dictionary/learning store wiring opt-in and reset-separate.
- **Common glue:** `candidate_frontend` owns shown mapping/confidence/selection target handling and post-choose callback hook for mode switch; no adapter ranking/script logic.

### 5.3 FE11 budget placement (resolved)

Measured on this tree with `PYTHONUTF8=1 python3 tools/check-frontend-invariants.py`: fcitx5 **930/1000** (numerical headroom 70), IBus **917/1000** (headroom 83), both below the pre-existing ≥100 target; the earlier draft's 927 was stale. Placement decision for #482: all new selection/confidence/source mapping, engine callbacks and mode-switch glue live in `libhunmin` and `frontends/common/candidate` (outside the FE11-counted adapter files, like the existing shared glue/suggestion modules); adapters only call shared helpers at existing call sites and re-use existing `applyJudgement`/mode paths, so no new adapter logic is added and no test is shaved. The pre-existing FE11 ≥100 ruling remains with its existing owner/lane, not an open #482 design question; if a concrete adapter addition cannot fit, a shared move is made before merge.

### 5.4 Data gate, install components, settings messages and staging (resolves B7)

- Components stay separate: `modes/en-US.json` in `hunmin-en-us` (modes-data component; frontends Recommend it per B3 ruling); `candidate/` recognition files in `hunmin-data` (data component; frontends depend on it). No new package dependency or merged component.
- Combined gate: `hunmin_ctx_autoswitch_data_present(ctx)` returns true only when both the English dictionary probe (existing parsed-word-list probe) and candidate recognition data probe succeed: `lexicon.bin` present/valid header, `recognize-rules.json` parses/schema, `recognize-latin.bin`/`recognize-ko.bin` present with valid magic/version/caps. Probes are bounded (header/schema/first parse only, no full 13 MB lexicon load) and the combined answer is cached once per ctx (existing caching rule: newly installed package is seen after context rebuild). Missing/corrupt component returns false; autoswitch option ON/chord refusal unchanged, judgement abstains (never all recognised).
- Append-only status query for settings rows: `int hunmin_ctx_autoswitch_data_status(const hunmin_ctx *ctx)` returning an enum (`0 ready`, `1 modes missing`, `2 modes broken`, `3 recognition missing`, `4 recognition broken`; exact names final at ABI acceptance). Existing bool API returns `status == ready`; old frontends see false when either component absent (documented behavior/availability change; both components installed on normal installs). Settings rows in fcitx5/IBus/TSF/Android read status and show the specific missing/broken component reason rather than a silent/generic disabled state; tests cover all states.
- Staging: Windows installer copy of `libhunmin/data` already includes candidate+modes; TSF staging includes `libhunmin/data` (verify candidate/modes included); Android asset sync from `libhunmin/data` includes candidate artifact and `modes/en-US.json`; `hunmin-data` install includes candidate recognition files. Implementation tests assert staging contains both components; `hunmin-en-us` stays Recommends so a missing English package gives a working IME with autoswitch disabled and explicit reason, not a failed install.

## 6. FE25 record schema extension and ABI

### 6.1 Record v2 fields

Existing v1 record (`docs/DESIGN-SUGGESTION-RECORD.md` §1) stays valid and byte-identical; v2 adds fields appended after `oc`:

| field | JSON type | domain | meaning |
|---|---|---|---|
| `cl` | string | `hangul` \| `latin` | candidate language/script |
| `co` | number | `0` \| `1` | opposite-language flag, validation requires `co == (cl != mode ? 1 : 0)` |
| `ck` | string | `lexicon` \| `dictionary` \| `command` \| `compound` \| `ending` \| `user` \| `learned` \| `other` | primary candidate source kind (`command` is the command kind; opposite-language is `co=1`); `other` generic/fixture |
| `cf` | number | uint8 | displayed relative confidence percent (`relative-shown-softmax-v2`): **0..100 for every `shown=1` record** (single shown = 100), **255 only for `shown=0`/`oc=not-shown`**; non-finite/unshown cannot carry 0..100 |
| `mc` | string | `none` \| `hangul` \| `latin` \| `unknown` | mode-switch result: selected candidate language when selection switched mode to that language; `none` when no switch; `unknown` unobserved |

`ok` stays completion/typo relation; `cause`/`eu`/`ei`/`ep`/`ew`/`ed` unchanged. **Score is unchanged:** existing `sc` is the score; `cf` is the new displayed relative confidence, no implication `sc` is new. v1 required set = existing 42 fields/optional five; v2 requires all five new fields plus existing 42 (optional fields unchanged). `mc`/`oc` consistency:

- `oc=kept` (selected, confirmed delivery): `mc=cl` if `cl != mode`, else `none`; mode switch performed after kept settlement does **not** convert it to `mode-switched`.
- `oc=backspace-undone` (selected-uncommitted before settlement): `mc=none` (switch deferred until confirmed delivery).
- `oc=not-chosen`, `oc=not-shown`, `oc=dismissed`, `oc=retyped`: `mc=none` unless a mode switch is the settlement event (then `mode-switched` below).
- `oc=mode-switched`: `mc` = the new language if observed (`hangul`/`latin`), else `unknown`.
- `oc=unknown`: `mc=none` when no switch occurred and observed, else `unknown`.
- `shown=1` requires `cf` 0..100; `shown=0` requires `oc=not-shown` and `cf=255`.
- `rk` = displayed rank (0..on-1), `on` = displayed count (1..8) across all candidates; engine index never stored.

### 6.2 Versioning, ring, ABI and writers (resolves B5)

- **Record version:** `v=2`; new readers accept v1 and v2; v1 records decode unchanged (existing fixture positive cases byte-identical); old readers reject v2 (unknown fields/version) rather than misread them.
- **Ring schema stays 2** (resolves B5a): ring geometry/layout (1024×1024 slots, 128-byte headers, 1,048,832 bytes) is unchanged and record `v` versions slot contents. No schema-3 bump, no `dropped_old_schema` behavior change, no ≤1 h ring loss/rollback disablement for existing schema-2 rings. New writer writes v2 records into schema-2 rings; old reader parsing a v2 slot fails closed (treats slot invalid/corrupt; drops/counts per existing corrupt-slot handling, never misreads). Reader tool keeps `RING_LAYOUTS` for schema 2 and legacy schema 1 readable; no schema-3 layout; `dropped_old_schema` stays for legacy schema-1 headers only (existing path).
- **ABI append-only (resolves B5b):** `libhunmin/include/hunmin_suggestion_types.h` installs the v1 header type. Do **not** change `hunmin_suggestion_record`, `HUNMIN_SUGGESTION_FIELD_COUNT` (42), `HUNMIN_SUGGESTION_SCHEMA_VERSION` (1), the existing field-order enum, or any v1 ingest/writer symbols. Append a parallel v2 declaration in the header:
  - `HUNMIN_SUGGESTION_SCHEMA_VERSION_V2 2`, `HUNMIN_SUGGESTION_FIELD_COUNT_V2 47`;
  - `typedef struct hunmin_suggestion_record_v2 { hunmin_suggestion_record v1; char cl[16]; uint8_t co; char ck[24]; uint8_t cf; char mc[16]; } hunmin_suggestion_record_v2;` with field-bit enum continuation 42..46 and a v2 field-order list;
  - new **append-only** libhunmin ingest symbols (accepted in sorted `libhunmin/tests/abi/symbols-suggestion.txt` at implementation): `hunmin_suggestion_ingest_round_v2(st, const hunmin_suggestion_record_v2 *records, int count)` (and any v2 engine-sink entry point) while `hunmin_suggestion_ingest_round` keeps accepting v1 only. Old callers compiled against the v1 struct/API keep working; v2 callers use the new symbols/struct. `hunmin_suggestion_engine_sink` v1 struct is not resized; frontend common adds a v2 sink/ingest path internally (compiled into frontends) calling the new libhunmin v2 symbol, preserving old frontend build compatibility.
  - Internal frontend writer: keep `hunmin_suggestion_make_record`/`write` v1 behavior; add v2 builders/write path (`hunmin_suggestion_input` internal may gain v2 fields or a parallel input struct; old v1 tests unchanged), schema v2 validate/render/parse (`suggestion_validate_record_v2`, `suggestion_parse_record_any` accepting v1/v2; old v1 validate/render/parse still accepted unchanged); Kotlin adds `SuggestionRecordV2`/v2 field order/validation and v2 writer methods; JNI `toIngestFieldsV2`/native v2 ingest bridge; Python schema/reader accept v1/v2 in schema-2/legacy rings; report `confidence_stats.formula = relative-shown-softmax-v2`.
- **State schema:** state schema 1 unchanged; existing calibration slots 0..43 keep meaning; new calibration dimensions use reserved slots 44..63 only when a later measurement/formula defines them, never reinterpreting old snapshots.
- **Fixture:** keep existing v1 positive/negative cases and add v2 positive/negative cases (every enum, `co` mismatch, `cf` shown/not-shown, `mc`/`oc` matrix, required fields, max line under 1023 bytes, v2 record in schema-2 ring, old v1 parser rejection of v2), updated confidence vectors for single shown 100% and formula v2; no new raw text beyond existing synthetic fixture words.
- **Security/reset:** hashes/NF unchanged; no raw text; private dir; opt-in; bounded ring; reset/secure suppression unchanged; FE25 reset separate from user-dictionary reset; secure fields suppress recording and learned-word writes.

## 7. Verification, tests, budget and pending measurements

Tests use synthetic fixtures/selfchecks; corpus paths are arguments and stay outside the repo. Run `tools/ci-time-budget.sh build` before registering new tests; prefer extending existing targets (`engine-wordset`, `engine-golden-judgement`, `candidate-model-test`, `candidate-frontend`, `suggestion-record-vector`, `suggestion-record-selfcheck`, `tsf-test`, Android E1, D1/D2). ABI acceptance: add new libhunmin symbols to `symbols.txt`/`symbols-suggestion.txt` deliberately; existing v1 suggestion symbols unchanged.

- **Recognition/data:** synthetic fixture plus fixed data checks: `hello` dictionary, `opencode` compound (`open`+`code`, no hardcoded list), `/quit` symbol-command (`ck=command`), `/xyzzy` invalid; Korean `학교에서` ending/particle and invalid attachments; old-Hangul layout carve-out (`old_hangul` + archaic reading uses widened rule; modern/other layout does not); user dictionary Hangul/Latin/command parse + learned-store write path + separate reset; missing/malformed/newer source fail closed; combined data gate statuses (modes missing/broken, recognition missing/broken, ready) and settings reason strings; builder logical source ids/hashes, machine-path rejection, size/entry caps, provenance/licence/meta checks; existing artifact regeneration check (builder only).
- **Autoswitch/validity:** one-sided switches both directions; both/neither keep mode and clear judgement; ReqMode9/10/14; secure-field suppression; `opencode`/`/quit`/`hello`/`안녕` readings; provider overlay only known ids; no silent replacement.
- **Candidate model:** language/source/opposite/accessors; exact guard contract cases (same-script exact alone hidden/shown, opposite exact alone display-eligible, both exact ordering, `gm` mapping); compound/command prefix index `/qu`->`/quit`, `opencode` completion from `openco` and exact; ending-derived materialised candidate/index and `학교에서` recognition; scoring/feature backoff/`fm` canonical values/source weights; provider scope (Korean id only; calibration applies globally); candidate_select_target signature/return codes/stale/closed/configured-vs-digit conflict/absent rank; `candidate_shown_count/index` and FE25 `rk`/`on` displayed mapping; confidence formula v2 including single shown 100%; max 2 trial; TSF margin 0; no auto-apply.
- **Frontends/mode switch/FE25:** digit `1`/`2` open/closed both layouts, Hanja precedence, Android tap+hardware digits, Android strip Hangul page only; candidate choice ordering per frontend (commit -> FE25 kept -> mode switch; TSF queued/interim accepted/refused/backspace; fcitx5/IBus apply judgement after select; Android `CANDIDATE_SELECTION` toast/status and no `mode-switched` conversion of kept); context ring cleared after opposite selection while FE25 kept preserved; FE25 v1/v2 schema/fixture/parity C/Kotlin/Python; schema-2 ring v2 write/read, old reader v2 rejection, legacy ring schema1 readable; report allowlist/confidence formula/class stats/no raw text; privacy/optout/secure scans; FE11 check (`930/917` baseline, net-neutral adapters).
- **Static/contracts:** `docs-lint`, `req-map-check`, `wiki-lint`, `doctor libhunmin/data`, `schema-contract`, `candidate-fixture-check`, `frontend-invariants`, `golden-integrity` if goldens change, ABI symbol checks, `tools/ci-time-budget.sh build`.
- **Live/device procedure:** TSF installed live `[person]` with autoswitch ON and both data components staged: type `opencode`, `/quit`, `hello`; record default candidate/confidence, boundary autoswitch, `1`/`2` selection and mode after selection, closed-window digits; record build sha/data version on issue #482. Android `[device]`: soft keypad tap, confidence, hardware digits if physical keyboard, Hangul-page-only strip, secure suppression, latency/memory. Linux paired environment for fcitx5/IBus tests, host named.
- **Measured vs pending:** current premise readings and data checks above are `engine-measured`; new coverage/false-valid/latency/memory, #308 final policy, live `[person]`/`[device]` and calibration remain pending (§8).

## 8. Open items and rulings still needed

Only these remain open (resolved design questions from validation are in §10):

- **#308 final policy:** final shown count, confidence/margin thresholds, final selection-key policy beyond the recorded trial defaults, exact-entry display, UI indicator. Trial defaults are recorded, not a ruling.
- **Coverage/false-valid/calibration/ranking measurements:** §2.6 coverage/false-valid/latency/memory values; confidence calibration from FE25 outcomes; ranking/source-weight tuning; the 90% acceptance question remains a measurement target from #424/#445.
- **Device/live:** TSF installed live trial `[person]`, Android `[device]` latency/memory/secure/hardware rounds, Linux live smoke.

Resolved design decisions (not open): candidate-window scope is Hangul composing layer only and Latin-mode/Android English page are out of scope (§1); data sources/stem classes/man-pages exclusion/logical provenance (§2.2, §2.5); user dictionary/learned-store writer/format/ownership/reset and personal-overlay scope (§2.4); FE25 record v2/ring schema 2/ABI append-only plan and confidence formula v2 (§6); `take_judgement`/mode-switch/ordering/context-ring contract (§3.3, §5.2); FE11 placement and TSF margin alignment (§4.3, §5.3).

## 9. Design review checklist (updated decisions to verify)

| # | decision (revised) | risk / check | open evidence |
|---:|---|---|---|
| 1 | Korean recognition = lexicon/derived forms + data-driven josa/eomi; krdict-derived stem classes; explicit old-Hangul carve-out only for `old_hangul` + archaic reading | source coverage/morphology correctness; false-valid; licence/ShareAlike recorded | coverage/false-valid measurements open §2.6 |
| 2 | Latin recognition = en-US + user/learned, command vocabulary from named cleared sources, `/`-prefixed command forms with data classes/min length (source `command`), compound DP bounds; man-pages/StackExchange excluded first artifact | over-recognition/precision; command source coverage; terms recorded | measurements open; source set re-check if coverage insufficient |
| 3 | Recognition data in candidate artifact + modes separate; one parsed ctx cache; size/entry caps; logical provenance/no machine paths; doctor gate; existing artifact regenerated by builder | package split/status messages; staging; existing artifact path fix | measured sizes/limits at implementation |
| 4 | Autoswitch formula same, shared recogniser both directions; both/neither keeps mode + candidate alternatives; Hangul-mode candidate window only | misclassification; boundary/candidate ordering; secure fields | false-switch measurements open |
| 5 | Candidate axes language/source/opposite; exact guard only same-script exact hidden, opposite exact display-eligible; ordering/ties; source scoring/backoff; provider Korean-id scope; FE25 rk/on displayed | ranking can hide desired `opencode`/`/quit` in trial 2; feature comparability | fixture ranking tests; calibration later |
| 6 | Default display no new opt-in; trial max 2; confidence formula v2 every shown including single 100%; TSF margin 0; exact contract | single 100% display honesty; TSF default change tests | display usability #308 open |
| 7 | Selection trial digits 1/2 via engine target API; configured key vs digits precedence; unclaimed absent rank; closed digits/Hanja/Android rules | layout digit runs; Hanja coexistence; Android hardware/soft | frontend tests; #308 final |
| 8 | take_judgement after choose: set/clear/failure/stale, commit -> FE25 settle -> mode switch, TSF queued, Android origin CANDIDATE_SELECTION, context-ring clear order | frontend ordering consistency; existing paths | frontend contract tests/live |
| 9 | FE25 v2 fields (`cl/co/ck/cf/mc`, `sc` unchanged); ring schema 2 unchanged; v1/v2 readers; new v2 struct/ingest symbols append-only; confidence formula v2 | old-reader/corrupt-slot behavior; max line <1023; privacy scans | fixture/C-Kotlin-Python tests |
| 10 | Scope resolved: Hangul composing layer only; no Latin-mode candidate key log/window/Android English page; ReqMode8 validity still both directions | requirement expectation vs scope | validation confirms decision |
| 11 | User dictionary/learned store format/ownership/write/reset; FE25 hashed overlay cannot add raw validity; reset separate | frontend store wiring; secure suppression | implementation tests/validation |
| 12 | Data gate combined status/component messages; FE11 placement in engine/common (930/917 baseline); no adapter growth; no unrelated UI/docs | packaging/settings regressions; existing FE11 headroom | staging/status tests; pre-existing FE11 lane |

## 10. Design review response (2026-12-21, validation of ea5f416 + 6774bb6)

Every returned item is resolved in this revision; no unresolved disagreement remains. The only open items are the measurement/policy items in §8.

| validation item | resolution (where fixed / choice) |
|---|---|
| **Requirement-fidelity: old-Hangul structural fallback** | **Resolved.** `docs/SPEC-MODES.md` §ReqMode8 now makes the 옛한글 carve-out explicit: `old_hangul` layout + archaic reading outside modern 19/21/28 uses the existing widened structural rule `hunmin_hangul_valid_old`; modern readings and layouts without `old_hangul` use lexical/ending recognition only. Design §2.3 states the exact algorithm; §8 removed it from open items; §9 item 1 updated. |
| **Requirement-fidelity: added/learned words, user dictionary and FE25 personal state** | **Resolved.** SPEC-MODES §ReqMode8 and SPEC-SCHEMA §Shared recognition data now define one person-owned plain-text user dictionary/learned store (outside repo, frontend write via explicit/opt-in path, engine read-only, separate reset from FE25) and state that FE25 hashed personal state is only a frequency/recency/confidence overlay for already-recognized words, never raw-word validity. Design §2.4 defines format/ownership/writer/learned path/reset; §4.3/§5.2 define provider scope and frontend wiring. |
| **Requirement-fidelity: duplicated requirement prose (FE24/ReqMode8, design §1, architecture §3, REQ-MAP titles)** | **Resolved.** Maintainer direction quote and source list live once in `docs/SPEC-MODES.md` §ReqMode8; FE24 cites it and keeps only candidate-specific scope/display/selection text; design §1 cites SPECs and states mechanism/scope only (no duplicated requirement prose/quote); architecture §3 replaced the list with a pointer; REQ-MAP row labels shortened to labels and status notes point to SPEC text. Design §2 source table is data-feasibility data, not requirement prose. |
| **Requirement-fidelity: FE25 "confidence and score" implies new score** | **Resolved.** SPEC-FRONTEND §FE25 explicitly states existing `sc` score is unchanged (not new) and the new field records displayed relative/provisional confidence with formula/version; design §6.1 names `sc` unchanged and `cf` new; §6.2 bumps confidence formula to `relative-shown-softmax-v2`. |
| **B1 Latin-mode candidate scope contradiction** | **Resolved by explicit scope decision.** Candidate window/generation/selection is Hangul composing layer only (`sin3-p2`, `sin3-p2-basic`, `dubeolsik`); Latin-mode key log/composing word/replacement span/FE25 `ew`/candidate display and Android English-page strip are explicitly out of scope (SPEC-FRONTEND §FE24 Scope; design §1, §4.1, §5.1, §8, §9 item 10). Design §2.3/§4.1 acknowledge current code behavior (`hm_cand_on_key` keys_bad, `candidate_refresh`/`pair_ready` 0, `typed_key_count` 0 in Latin layers) instead of claiming Latin key log support. ReqMode8 validity remains both directions. |
| **B2 `candidate_show_exact` / DIST0_FIRST_ENTRY cross-script contract** | **Resolved.** One contract: `DIST0_FIRST_ENTRY` marks only the exact typed word in the active composing script (and `list_guard` active); frontends keep skipping that bit when `show_exact=0`; opposite-language exact candidates never carry the bit and remain display-eligible; with both readings exact the same-script exact entry is guarded/ordered first and opposite exact follows as display-eligible; `show_exact=1` shows both. Engine ordering/guard rule and tests in §4.1/§7; `hunmin.h`/DESIGN-CANDIDATE-MODEL comment clarification listed for implementation; no frontend filtering code change. |
| **B3 data feasibility/licence: stem classes, named sources, terms, reproducible builder, `/quit` path** | **Resolved.** SPEC-SCHEMA §Shared recognition data and design §2.2/§2.5 name concrete admissible sources: Korean stem classes/POS from public `krdict` dump (CC-BY-SA 2.0 KR) + `kfreq` particles/endings (KOGL Type 1), with attribution/ShareAlike recorded and raw dump excluded; Latin sources tldr (CC-BY 4.0/MIT), dotfiles (MIT), Python docs (PSF-2/0BSD), Rust std (Apache/MIT), requests (Apache-2.0), flask (BSD-3), AI Hub 119 excluded from first artifact; man-pages and Stack Exchange excluded from first artifact; logical ids/hashes/builder/doctor checks. `/quit` path concrete: `/` key in sin3-p2/sin3-p2-basic, `quit` in measured en-US, data prefix rule, source kind `command`; `opencode` = open+code compound; `hello` en-US; no hardcoded lists. |
| **B4 pool/scoring/identity/backoff/provider/select-target** | **Resolved.** Design §4.2 replaces vague Latin index with sorted-array binary-search prefix/edit lookup plus bounded compound prefix decomposition and symbol-prefix command completion; Korean ending candidates use builder-materialised bounded derived table with offline key sequences/replay verification (recognition rules still cover arbitrary validity forms; `학교에서`/`opencode` paths stated); §4.3 defines source identity, feature backoff, `fm` bit/canonical values, `rk`/`on` as displayed rank/count, and personal provider scope (Korean lexicon ids only, derived ending inherits stem id; global calibration applies; others no provider word metrics). §4.5 defines `candidate_select_target(l, ev, &shown_rank)` return codes including cursor sentinel, stale/failure behavior, configured-key-wins-over-digits, absent rank unclaimed, shown mapping. |
| **B5 FE25 v2/ring/ABI/migration and `cf`/`mc`** | **Resolved.** Ring schema stays 2 (no schema-3 bump/loss/rollback disablement; record `v=2` versions slots; old readers fail closed on v2; reader keeps legacy schema 1 readable; `dropped_old_schema` unchanged for schema 1 only). ABI append-only plan in §6.2: v1 `hunmin_suggestion_record`/FIELD_COUNT 42/SCHEMA_VERSION 1 and v1 functions untouched; new `hunmin_suggestion_record_v2` (47 fields), `_V2` constants, new ingest `..._round_v2` symbol appended/added to symbols-suggestion.txt, v1 sink struct unchanged, new internal v2 path/JNI/Kotlin/C/Python updates. `cf` clarified: 0..100 for every `shown=1` (single shown 100), 255 only for `shown=0/oc=not-shown`; v1/v2 required-field validation and `mc`/`oc` matrix defined (kept selection with switch `mc=cl`, no mode-switched conversion; mode-switched outcome only before clear outcome; unknown semantics). Confidence formula bumped to `relative-shown-softmax-v2` with C/Kotlin/Python/vector/report updates. |
| **B6 `take_judgement` candidate-choice ordering** | **Resolved.** Design §3.3/§5.2 define engine pending set/clear rules (success differing language sets, same language clears, failure/stale leaves untouched/no switch, reset/toggle/boundary clears, consuming once, selection/boundary mutually exclusive); event ordering commit -> FE25 selected outcome settlement -> mode switch; TSF accepted-now vs queued/interim drain/refused/backspace cases; fcitx5/IBus explicit post-select `applyJudgement`/mode adoption (existing early returns identified); Android tap kept-before-switch and new `ModeToggleOrigin.CANDIDATE_SELECTION` toast/status path with no conversion to mode-switched; context ring chosen-word insert then mode-switch clear order while FE25 kept preserved. |
| **B7 data gate/components/FE11/margin** | **Resolved.** SPEC-SCHEMA/design §5.4 keep `hunmin-en-us` separate/dependent components; combined gate requires modes + candidate recognition files; bounded probes cached once per ctx; append-only status enum gives settings rows specific missing/broken component messages; no silent regression; staging (TSF/Android/Windows/deb) includes both components. FE11 measured actual baseline fcitx5 930/1000, IBus 917/1000 and concrete placement in engine/common with net-neutral adapters documented §5.3 (not an open #482 item; pre-existing ≥100 ruling stays with its lane). TSF `candidate_min_margin_milli` trial default explicitly changed 250 -> 0 with tests (§4.3/§4.4, §5.2). |
| **B8 machine-local provenance paths** | **Resolved.** SPEC-SCHEMA §Shared recognition data and design §2.5 require logical source ids + SHA-256 only; builder consumes paths as arguments and writes logical ids/hashes; doctor rejects machine-local path patterns; existing `libhunmin/data/candidate/{meta.json,LICENSE.md}` `C:/Users/pc/...` violation is recorded and fixed by regenerating via the builder (no hand edit), with the doctor check enforced after that regeneration. |
| **Recommendations: verify strings, `/quit` command source, sizes/caps/cache, secure fields, user dict reset** | **Addressed.** Measured `en-US` membership (`hello/open/code/quit` present, `opencode`/`/quit` absent, 118,150 sorted forms) and `/` key layout presence in design preamble/§2.2; `/quit` source kind `command` and `/`-prefix candidate completion `/qu`->`/quit` defined §2.2/§4.2/§7; sizes/memory/load caps + one parsed ctx cache in §2.1/§2.5; secure suppression in §1/§2.4/§6.2; user-dictionary reset separate from FE25 reset in §2.4/§5.2/§6.2. |
