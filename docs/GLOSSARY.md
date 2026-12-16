# Glossary

Terms whose meaning is not guessable and that this project uses across several
documents. A term belongs here when **the wrong reading would produce a wrong
measurement**, not merely when it is jargon.

Related: `SPEC-SCHEMA.md` (data contracts), `SPEC-P2.md` (the layout
specification), `MODES-MEASUREMENT.md` (corpus sources and licences).

**Conventions.** The Korean form is authoritative; the English is a gloss, not a
substitute. Where a term has no settled English rendering, say so rather than
inventing one — that is how this list came to exist.

## Hangul structure

| Korean | English | note |
|---|---|---|
| 초성 | choseong | initial consonant |
| 중성 | jungseong | vowel |
| 종성 | jongseong | final consonant (**받침** when attached) |
| 겹모음 | — | compound vowel; no settled English one-liner |
| 겹받침 | — | compound final consonant, e.g. ㄳ ㄵ ㄶ |
| 한자 | hanja | Sino-Korean character; **the feature's own subject matter**, so it may appear literally where the data is discussed |
| 낫개 | — | final cluster written as two separate jamo |

## Morphology

| Korean | English | note |
|---|---|---|
| 어절 | eojeol | **space-delimited word.** The unit the hangul/latin judgement operates on. Not "word" — a Korean sentence's word boundaries are not recoverable from the text without a morphology step. |
| 조사 | josa | postposition particle. Attaches to a noun: 이·가, 은·는, 을·를, 에·에서. **Phonologically identical to the copula 이**, which is why a surface-form test cannot separate them. |
| 어미 | eomi | verbal/adnominal ending: 다, 는, 었, 며, ㅂ니다. Attaches to a verb stem. |
| 어간 | eomgan | verb stem — the form an ending attaches to. Distinct from the dictionary form (`가다` → `가`). |
| 활용 | — | inflection. **The source of the ~85% gap between a dictionary and a corpus.** |
| 동일본존사 | — | subject-position copula: 이다/이에요/예요. Not a josa, despite being spelled like one. |
| 오모르프 | allomorph | one morpheme, several surface shapes. Relevant here because NIKE writes endings in the 받침-led form (`ㅂ니다` = ㅂ+니다), so a naive suffix stripper silently drops 121 of the 722 entries. |

## Romanisation and layout

| term | note |
|---|---|
| romaja | the romanised layout (`gksrmfd` → 한글), derived from libhangul's tables |
| 신세벌식 | the flagship layout, from [pat.im/1136](https://pat.im/1136)'s 날개셋 `ist.xml` |
| 옛한글 | `yethangul`; archaic forms, converted from `yethangul.xml` |
| 날개셋 | the source compilation behind the P2 layout; its predicates D/E/F were lifted verbatim into `h3` expressions |
| hanja conversion | 표기 → 한자 lookup; `hunmin_suggest_*` |

## External sources and tools

Full names, per the maintainer's instruction to use no invented abbreviations
(2026-10-04). The repository has been inconsistent on this; these are the forms
to use.

| write | not | what it is |
|---|---|---|
| **국립국어원** (National Institute of Korean Language) | ~~NIKL~~, ~~NIKE~~ | the government language authority. **It has no standard short form.** Both `NIKE` and `NIKL` circulate in this repo and neither is correct; the upstream dump path happens to be `spellcheck-ko/korean-dict-nikl`, which is where `NIKL` came from. |
| NIKE Korea | — | the retail label used on commercial dictionaries. **A different thing**, and not the institute. |
| libhangul | — | the upstream Korean input library (BSD-3), the engine's parity oracle. **Frozen** (issue #31): never patch the system copy. |
| kime | — | the Rust IME, read for semantics only (GPL-3). |
| AIHub | — | the Korean AI data portal. Datasets **624** (웹데이터) and **119** (국가기록물) are measurement instruments: use-and-training permitted, redistribution not. |

## Terms this project uses that are NOT Korean grammar

| term | meaning |
|---|---|
| **eojeol buffer** | does not exist yet. The engine has no word-level buffer: `hunmin_ic_preedit` returns the composition buffer, which is syllable-level. Do not write as if it does. |
| **tier** | a verification level, A–G. See `docs/TESTING.md`. Not a priority. |
| **register** | a text variety: encyclopedia prose, web text, official documents. The three corpora are three registers and a figure measured on one does not transfer to another. |
| **accept** (an ABI symbol) | to widen `libhunmin/tests/abi/symbols.txt`. Deliberate, never automatic. |

## Words this project deliberately does not use

| avoid | use | why |
|---|---|---|
| "word" for 어절 | **eojeol** | the distinction IS the problem (see above) |
| "끝이다"/"끝" as a standalone noun | **eomi (어미)** | 끝이다 is a verb; the noun needs the Hangul |
| "suffix" / "ending" interchangeably | **josa** / **eomi** | different categories; a josa attaches to a noun, an eomi to a verb stem |
| ~~NIKL~~ / ~~NIKE~~ for 국립국어원 | **국립국어원** | no such abbreviation |
| "stakeholder" / "synergy" | — | general, but this repo has been bitten by jargon once already (the glossary itself) |
## Renamed identifiers

A letter plus a number means nothing by itself and collided across documents —
`E6` was a SPEC-MODES item, an Android test tier and a 0.4 plan experiment at
the same time. Every such id now carries its area and a slug (the rule is in
`AGENTS.md`, "A new id is `<AREA>-<descriptive-slug>`"). This table is how an
**older text stays readable**: `wiki/raw/` session records are dated and are
never rewritten, so a page that says `E6` is resolved here.

Renamed 2026-12-17 (issue #394). Requirement ids that `docs/REQ-MAP.md` checks
by number (`ReqMode*`, `KP*`, `FE*`, `REL*`, `TSF*`) were **not** renamed; the
old `R9`/`R11`/`R12` shorthand for them was exported as `ReqMode9`/`ReqMode11`/
`ReqMode12`.

| old id | new id | where it lives |
|---|---|---|
| E1 | `MODES-symmetric-rule` | `docs/SPEC-MODES.md` §2 — does the symmetric rule hold |
| E2 | `MODES-buffer-cap` | `docs/SPEC-MODES.md` §2 — buffer extension cap |
| E3 | `MODES-short-word-threshold` | `docs/SPEC-MODES.md` §2 — short-word threshold |
| E4 | `MODES-metric-pass-line` | `docs/SPEC-MODES.md` §2 — metric pass line |
| E5 (SPEC-MODES §2) | `MODES-key-assignment` | `docs/SPEC-MODES.md` §2 — assignment of the Hangul/English key |
| E5 (OPTIONS-MEASURED §) | `KEY-ASSIGN` | `docs/OPTIONS-MEASURED.md` — the 한/영 key: what each single-press / compound-press assignment costs |
| E5-0 … E5-7 (OPTIONS-MEASURED §) | `KEY-ASSIGN-0` … `KEY-ASSIGN-7` | same doc — the seven subsections: premises, frontends, collision map, options, ruling inputs, summary, shared rule, provenance |
| E6 | `MODES-display-flicker` | `docs/SPEC-MODES.md` §2 — display method, the flicker (도깨비) |
| E7 | `MODES-android-windows-identity` | `docs/SPEC-MODES.md` §2 — identical behaviour on Android/Windows |
| E8 | `MODES-compound-marker` | `docs/SPEC-MODES.md` §2 — a Sino-Korean compound marker is not a delimiter |
| E0 | `engine-on-device tier` | `docs/TESTING.md` Tier E — the tier-A goldens replayed through libhunmin on the device; ctest label `tier-E0` |
| E1 | `unit tier` | same — JVM unit tests over the adapter and the real engine; ctest label `tier-E1` |
| E2 | `end-to-end tier` | same — the emulator e2e and Espresso instrumentation suites; ctest label `tier-E2` |
| E3 | `Bluetooth-keyboard tier` | same — the physical BT-keyboard manual matrix; manual, no ctest label |
| E4 | `voice tier` | same — the voice check with a person in the loop, plus the nightly soak; manual, no ctest label |
| D5 | `DECISION-more-data-meaning` | `wiki/decisions/the-outstanding-decisions.md` — what "more data" means |
| D6 | `DECISION-first-prototype` | same page — which design is prototyped first |
| D7 | `DECISION-user-dictionary-lever` | same page — whether the user dictionary is a lever |
| D8 | `DECISION-295-display-role` | same page — what #295 is from now on |
| D9 | `DECISION-session-logging` | same page — whether a live session may be logged |
| R1 (input hints) | `HINT-numeric-surface` | `docs/DESIGN-ANDROID-INPUT-HINTS.md` §9 — the numeric surface |
| R2 (input hints) | `HINT-numeric-key-set` | same doc — the numeric key set |
| R3 (input hints) | `HINT-engine-role` | same doc — the engine's role (ruled A1, 2026-11-29) |
| R4 (input hints) | `HINT-password-surface` | same doc — the password surface |
| R5 (input hints) | `HINT-email-uri-judgement` | same doc — judgement in email/URI fields |
| R6 (input hints) | `HINT-forced-mode-indicator` | same doc — the forced-mode indicator |
| R7 (input hints) | `HINT-type-null` | same doc — `TYPE_NULL`: compose or raw |
| R8 (input hints) | `HINT-enter-keycap-and-caps` | same doc — enter keycap label, caps-flag auto-arm |
| T1 (0.4 track) | `TRACK-linux-standalone-ime` | `docs/MILESTONES.md` §0.4 — Linux stand-alone IME |
| T2 (0.4 track) | `TRACK-autoswitch-improvement` | same section — auto-switch improvement |
| T3 (0.4 track) | `TRACK-android-keypads` | same section — Android virtual keypads |
| T4 (0.4 track) | `TRACK-partial-match-hanja` | same section — partial-match Hanja |
| T1 (metric shape) | `METRIC-zero-toggles-per-sentence` | `docs/MODES-MEASUREMENT.md` §2.3 — the ②b shape "zero toggles per sentence" |
| T2 (metric shape) | `METRIC-rate-cap` | same doc — the ②b shape "rate cap", e.g. ≤1 per 10 sentences |
| T3 (metric shape) | `METRIC-ratio-to-manual-baseline` | same doc — the ②b shape "ratio to the manual baseline", `u ≤ X%` |
| G0 (auto-switch indicator) | `INDICATOR-baseline-reproduce` | `docs/MODES-GATES.md` — reproduce the recorded baseline (retired 2026-11-21) |
| G1 (auto-switch indicator) | `INDICATOR-no-net-loss` | same doc — autoswitch costs no more keys than pressing 한/영 |
| G2 (auto-switch indicator) | `INDICATOR-pool-capture` | same doc — how many transitions are captured |
| G3 (auto-switch indicator) | `INDICATOR-expectability` | same doc — mid-word display flips at an equal pool size |
| G4 (auto-switch indicator) | `INDICATOR-latency` | same doc — per-keystroke wall time of the display path |
| G1 (symbol curation) | `SYMBOL-font-renderable` | `docs/DESIGN-ANDROID-SYMBOL-GESTURES.md` §5 — device-verified font render, no tofu |
| G2 (symbol curation) | `SYMBOL-licence-provenance` | same doc — shippable licence terms, source and date recorded beside the artefact |
| G3 (symbol curation) | `SYMBOL-geometry-budget` | same doc — 10 per row (KP9), page height against the narrow-screen target (KP2) |
| R1 (symbol criteria) | `SYMBOL-measured-usage` | same doc — measured usage: the kowiki reading (`tools/symbol-frequency.py`) |
| R2 (symbol criteria) | `SYMBOL-use-case-necessity` | same doc — use-case necessity: registers prose understates, chat/notes |
| R3 (symbol criteria) | `SYMBOL-reference-commonness` | same doc — reference commonness: symbl collections and IME pages |

**Track sub-units** keep their index under the new prefix: `T1-3` →
`TRACK-linux-standalone-ime-3`, and likewise `T1-4`, `T2-1`, `T2-3`, `T3-1`,
`T3-2`, `T3-3`, `T3-4`, `T4-1`, `T4-2`, `T4-3`.

**Retired, with no replacement id.** `U1`-`U10` (the 0.4 usability collection
indicators) were withdrawn by the 2026-12-06 plan revision, which replaced the
collection table with the named diagnostic table in
`docs/USABILITY-0.4-PLAN.md` §2.2. They have no home and no slug; the two
leftover mentions in that document's change table name the *withdrawn*
artefact.

**Android device tier names and ctest labels.** The tiers are called by their
word name in prose and by the ctest label — the command form — in commands:

| word name | ctest label (command form) | what it runs |
|---|---|---|
| engine-on-device tier | `tier-E0` | `engine-android-goldens` — the tier-A goldens replayed through libhunmin on the device |
| unit tier | `tier-E1` | `engine-android-e1` — the JVM unit tests over the adapter and the real engine |
| end-to-end tier | `tier-E2` | `engine-android-e2e` and `engine-android-espresso` — the emulator e2e and Espresso instrumentation suites |
| Bluetooth-keyboard tier | — (manual; no ctest label) | `tests/manual-checklists/tier-e3-bt-keyboard.md` |
| voice tier | — (manual; no ctest label) | `tools/android-voice-check.sh`, `tests/manual-checklists/tier-e4-voice.md` |

The label is the command form: `ctest -LE tier-E1` excludes the unit tier, and
`-L tier-E` selects the three labelled tiers. The Bluetooth-keyboard tier and
the voice tier are manual and have no ctest label.

**Kept ids.** These are not old ids under another meaning: the board ids
`B1`-`B9`, `M1`-`M5`, and the plan row ids `P05-…`. They were never part of a
colliding letter-plus-number family.
