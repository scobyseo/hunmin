# hunmin layout data contract (schemaVersion 1..2)

Files: `libhunmin/data/layouts/*.json` (one per keyboard layout) and
`libhunmin/data/compose/*.json` (jamo combination tables). Layouts are **discovered at
runtime** from configured directories; adding a layout never touches code.
All files are UTF-8 JSON, deterministically ordered, and validated mechanically
(the map's verified column names the check).

## Layout file

| field | meaning |
|---|---|
| `schemaVersion` | int; loaders reject values newer than supported |
| `id` | canonical string id, `[a-z0-9.-]+`, must equal filename; **never numeric in ABI** |
| `name` | `{"en":..., "ko":...}` display names |
| `aliases` | legacy ids (e.g. libhangul `"2"`, `"39"`) |
| `engine` | `"std"` (libhangul-portable jamo composition), `"h3"` (std + `case` expression values, 날개셋 semantics), or `"romaja"` (sequence engine, P1+) |
| `mode` | `"hangul"` or `"latin"` — which half of the two-mode IME this layout belongs to. **Required.** Read by the engine and exposed as `hunmin_ctx_layout_mode(ctx, i)`; the Android settings window splits its layout list on it (issue #12). Absent or unrecognised means `"hangul"` in the engine so a typo costs one mis-filed row rather than the layout — the data gate is what makes the typo fail instead. `romaja` is `hangul`: it is typed in Latin but composes Hangul, and the mode says what the layout *produces*. |
| `libhangulType` | provenance for std engines: `jamo`, `jamo-yet`, `jaso`, `jaso-yet` — selects the exact algorithm ported from libhangul (defaults to `jaso` when absent) |
| `source` | provenance string (normative origin of the arrangement) |
| `compose` | ordered ids of `data/compose/` tables this layout uses |
| `flags` | optional per-layout bools, extended only via new primitive (see PLAN.md) |
| `keys` | map key-id → modifier map (subset of `plain`, `shift`, ctrl/alt reserved) |

**No field declares whether the modes judgement can run on a layout.** That is
derived from the file's own `keys` and `compose` tables at load time
and answered by
`hunmin_ctx_layout_autoswitch_capable` / `hunmin_ctx_layout_old_hangul`: a layout
whose keys emit no jamo composes no Hangul, and one that emits a jamo outside the
modern 19/21/28 needs `hunmin_hangul_valid_old()`. The derivation is deliberate —
a declared field is one more thing a new layout can forget, and it can contradict
the tables it sits beside. `docs/SPEC-MODES.md` §ReqMode8 is the requirement.

### Key ids
Single characters are physical positions in the US layout **named by their unshifted
char**: base ids `a`–`z`, `0`–`9`, and the 21 punctuation chars `` ` - = [ ] \ ; ' , . / ``.
A shifted letter/digit/punct is the same base id with `"shift"` — e.g. `Q` becomes
`q.shift`. Special names: `space`, `enter`, `backspace` (shift column on these is legal).
Frontends map platform events (XKB keysym / Android keycode / Windows VK) to
`(base id, modifier)`; those tables are tier-C tested, not data.

### Values
- `null` or absent key/mod → **unmapped** (libhangul "null entry" semantics:
  flushes any composition, key not consumed, nothing committed; frontends pass it
  through). Distinct from `null`-vs-literal is critical: `"=a"` etc. commit the char.
- `"=c"` → literal char `c` committed directly (`"=="` = the char `=`). Any non-jamo
  codepoint (incl. symbols like `“`, `✳`, `※`) must use this form — the loader must
  not range-reject literals by codepoint.
- one **jamo char string** → slot inferred from Unicode block: cho `U+1100–115E`;
  jung `U+1161–11A7`, `U+A960–A97C`, `U+D7B0–D7C6` (Jamo Ext-A/B, 옛한글);
  jong `U+11A8–11FF`, `U+D7CB–D7FB`. Fillers `U+115F/U+1160` are illegal in data.
- `{"j": jamo, "compose": false}` → jamo that never absorbs a following vowel
  (P2's right-side pure jung, `$vowel` in kime notation).
- `{"amb": [j1, j2], "first": j}` → dual-slot key; slots must differ; resolution rules in
  `docs/SPEC-P2.md` (kime-verified semantics).
- `{"case": {"if": expr, "then": <value>, "else": <value>}}` (schemaVersion 2) →
  condition-resolved value. `expr` is the lifted 날개셋 expression grammar over engine
  predicates: identifiers `D` (cho slot occupied — content codepoint), `E` (jung slot
  codepoint), `F` (jong slot occupied — codepoint); operators `!`, `&&`, `||`, `==`,
  `!=`, `>=`, `<=`, `>`, `<`, parentheses; numeric literals are Unicode codepoints
  (converter rewrites 날개셋 virtual IDs 501-504 to the unified vowels ᅩᅮᅳᅠ).
  `then`/`else` are any value form (no nesting limit beyond engine support).
  Semantics per `docs/SPEC-P2.md`; engine evaluates with the current buffer state
  before dispatching to the composition machine. `engine` field must be `"h3"`.
- `{"seq": ...}` → reserved for symbol-tier sequences (j + k/l/;); doctor warns until the
  engine implements it (P2 tiers arrive with the symbols ist conversion).

## Compose file
```json
{"schemaVersion":1,"id":"modern","source":"...","items":[{"a":"ᄅ","b":"ᄀ","r":"ᆰ"}]}
```
Jamo-pair → result rules; `(a,b)` may appear more than once when two tables give
results in different jamo slots (sin3-p2-yet's mix/ohi `(ᄇ,ᄉ)` -> `ᆹ` and `ᄡ`).
The engine keeps every row and selects the result whose slot matches the slot
being filled (choseong/jungseong/jongseong); within one slot, table order is the
precedence (issue #239). Bundled v0:
`modern` (libhangul default), `modern-full` (libhangul yetgeul set),
`ahn`, `romaja` (extracted from libhangul's C arrays — upstream ships no XML for them).

## Hanja files (`data/hanja/`, `data/krdict/`, `data/idioms/`)

Three separate schemas, each `{"version":…,"schema":"hunmin.<name>/…","entries":…,
"meta":{…}}`. They are **not** layout or compose files. Each carries its own licence, so each is
its own directory; merging them would drag CC-BY-SA 2.0 KR (`krdict`) under the LGPL
parts of the project.

Consumed by `hunmin_suggest_count()` and friends, which
binary-searches each table. **The sort order of every file is therefore load-bearing:**
it must be sorted by the field the engine searches — `entries` key for `hanja`, `ko`
for `krdict`, `reading` for `idioms`, all in UTF-8 byte order. `idioms` was first
generated sorted by `hanja`, which left every idiom lookup silently missing until a
tier-A test caught it. Each converter now sorts by its own search key and the
ordering is asserted by the candidate-tables test (the map names it).

Candidate order returned to a caller: idioms, then words, then bare syllable
candidates. Glossed senses therefore lead a lookup. `krdict` is not length-gated —
it has 527 one-character entries (`壽` "a long life", `手` "a game of go" for `수`)
and they are real words.

| dir | schema | keyed by | licence |
|---|---|---|---|
| `hanja/` | `hunmin.hanja/2` | single syllable → ordered candidate objects | BSD-3 (Korean gloss) + Unicode v3 (English gloss, tags) |
| `krdict/` | `hunmin.krdict/1` | whole word/phrase → Hanja + meaning | CC-BY-SA 2.0 KR |
| `idioms/` | `hunmin.idioms/1` | four-character idiom → reading + meaning | MIT |

### `hunmin.hanja/2` (was `/1`)

Version 2 changed the candidate value from a bare Hanja string to an object so the
gloss that libhangul already carried (and the converter used to drop) is shipped,
plus an English gloss and a conservative usage tag from Unihan 18.0.0:

```json
{"한":[{"v":"韓","ko":"나라 이름 한, 한나라 한","en":"fence; surname; Korea"},
       {"v":"仮","ko":"假의 略字","en":"falsehood","jp":true}, …]}
```

- `v` — the Hanja (required, single char).
- `ko` — Korean gloss, from libhangul `hanja.txt` (may be `""`).
- `en` — English gloss, from Unihan `kDefinition` (may be `""`).
- `jp` / `cn` — usage tag, present only when the converter could assign it without
  a false positive: `jp` = Japanese shinjitai (no variant fields + Joyo/Jinmeiyo +
  not used in Korean); `cn` = simplified Chinese (`kTraditionalVariant` names
  another Hanja + not used in Korean at all). `家`/`脚` are never tagged; `价`/`国`
  /`学` are missed (Korea uses them in personal names) rather than mislabelled.
  A wrong tag is worse than a missing one.

`load_hanja` builds `detail` as `"ko | en [tag]"`,
dropping empty halves and the bar, so a frontend renders it verbatim with no new
ABI symbol. The candidate `entries` key is still the sort key and upstream
frequency order is unchanged. Coverage (top-64 window): 39% Korean gloss,
+42% English-only, ≈80% any gloss, up from 39%. Provenance (`input_sha256`, licence,
Unihan version) is pinned in `meta`; see `docs/HANJA-GLOSS-DESIGN.md` for the
measurement that chose this design and the options rejected.

Order is meaningful in all three: it is upstream frequency order, reproduced rather than
re-derived (`hanja/` reimplements libhangul's merge; see Provenance below).
⚠️ The data gate lints `hanja/`, `krdict/`, `idioms/` and `modes/` (`check_hanja` /
`check_krdict` / `check_idioms` / `check_modes`), so the CI data gate reaches
them. **This list is the one home for "which directories are linted":** a new data
directory without a check here is data the gate does not reach.

## English word list (`data/modes/`)

The data behind SPEC-MODES ReqMode8's `english_valid` (ruling 2026-11-01:
hunspell `en_US` + a user dictionary; the ruling and its record are
`wiki/decisions/2026-11-01-the-english-source-is-hunspell-en-us-plus-a-user-dictionary.md`).

`data/modes/en-US.json` — a JSON **array of strings**, lowercase, sorted,
`[a-z]` plus an internal `'` or `-`. Generated by the data converter from
hunspell `en_US.dic` + `.aff` with one level of affix expansion; never
hand-edited. An object form `{"words": [...]}` is accepted by the loader so a
later schema can carry metadata beside the words.

`data/modes/meta.json` — written by the same run: input SHA-256s, the declared
SCOWL version, the expansion method, the counts (stems → expanded → shipped,
plus what was dropped and why), and what the list does **not** represent
(capitalisation, inflections past one affix level, compounds, the Korean-typed
latin strings recorded in MODES-MEASUREMENT.md §6).

`data/modes/LICENSE.md` — SCOWL's permission notice and the `.aff`'s BSD, with
the attribution the notice requires. This directory is **not** ShareAlike like
`krdict/`; it ships apart from the base engine data because the ruling that
created the feature makes its data a separate distribution (B3). Which
mechanism carries that today, per surface, is
`docs/DESIGN-BUILD.md` (the `data` / `modes-data` split) and
`docs/SPEC-MODES.md` §ReqMode8.

### What the artefact stores, and what it deliberately does not

An entry is a **word form and nothing else**: no part of speech, no frequency,
no level, no per-word annotation of any kind, and no ordering beyond the sort
above. The question SPEC-MODES ReqMode8's `english_valid` asks is membership of
one finished buffer, and a field nothing reads is a field a later session adds
and then starts trusting.

The two questions the removed `docs/MODES-DATA.md` §3 left open — whether the list stores
pos/frequency/level, and whether josa (조사, particle)/eomi (어미, ending)
attachment is modelled — were questions about a **Hangul** word list. Under
ReqMode8 the Hangul side is judged by composition and needs no list, so they do
not apply to this artefact and are not deferred to a later schema revision.

That makes the object form's extension point narrow, and it is worth saying how
narrow: it may carry metadata only together with the code that reads it. A fact
*about* the list — provenance, method, counts, exclusions — belongs in
`meta.json`; the word array carries words.

### What the lookup does, and what it does not

The lookup's policy belongs to this section, not to the loader's implementation:
the loader may only do what is written here.

| question | rule |
|---|---|
| case | the artefact is lowercase, and the lookup folds ASCII `A`–`Z` before comparing, so a buffer reading `DON'T` matches `don't` |
| `'` and `-` | **part of the word.** Nothing strips them, nothing splits on them, and nothing normalises one to the other, so `dont` is not `don't` and `ice-cream` is not `ice cream` |
| shape | `^[a-z]+(?:['-][a-z]+)*$` — a leading or trailing `'`/`-`, a capital, a digit or any other character is outside the schema |
| length | no cap anywhere — not in this schema, not in the loader, not in the lookup |
| sort | strictly ascending UTF-8 byte order, unique. The lookup is a hash set, so order is not needed for correctness — it is needed for determinism and a readable diff |

**Loading is found, not named.** `hunmin_buffered_preedit_load_english_shipped(l)`
resolves `modes/en-US.json` through the same data-dir search the `hanja`/`krdict`/
`idioms` tables use (the context's dirs, else `HUNMIN_DATA_PATH`, else the build
default), so no frontend assembles a path itself;
`hunmin_buffered_preedit_load_english(l, path)` stays for a caller that already
has one. Both answer the same three states, and **every lookup fails closed**:

| return | meaning | `hunmin_buffered_preedit_english_valid` answers |
|---|---|---|
| `1` | loaded | membership |
| `-1` | no searched directory holds the file | `0` — absent data is B3's normal state: the feature is off, not "everything is English" |
| `0` | the file is found and does not parse | `0` — an installed-but-broken dictionary is an error, never an empty dictionary |

⚙️ The data gate's `check_modes` is this section mechanically: word shape and
lowercase, strictly sorted and unique, `meta.json`'s required groups and nested
keys, `method.word_shape` equal to the pattern the check enforces (so the
declared policy and the checked one are one string), `counts.shipped` equal to
the array's length, and `LICENSE.md` present. ctest `schema-contract` runs it, so
a hand-edited artefact fails the commit gate rather than a lookup at runtime.

### A file that parses but holds words the schema forbids

**It is loaded, and the loader says so on stderr** — ruled by the maintainer
2026-11-01 on issue #173: *"중간 수준인 일단 해석은 하되 경고를 출력하는 방식으로
가자."* The reason is the choice of degradation: a damaged *installed* file
degrades to a smaller dictionary rather than to no feature, and the words it does
hold keep working. Silence is the failure this replaces — `["computer", 3]` used
to load as `1` with the `3` dropped and nothing said, which is a truncated list
that reads as complete.

| element | what the loader does | stderr |
|---|---|---|
| a string inside the shape | added | — |
| a string outside the shape (uppercase, a digit, a space, any other character) | **added** — the lookup already folds case, so `Computer` is found; a digit-bearing word is not, and that is what the warning is for | `warn: <path>: element <n> '<word>' is outside the schema's word shape -- loaded anyway` |
| not a string at all (number, object, `null`), or `""` | **skipped** | `warn: <path>: element <n> is not a word string -- skipped` |

The load still answers `1` and sets the ready flag. At most 8 bad elements are
named per load, then one line carries the total, so a wholly corrupt file is one
fact rather than 118k lines of stderr.

**The gate above is the refusing half of the same rule.** `check_modes` errors
on every shape in the table, so a file that ships never warns at runtime; this
half exists for the file that arrived by another road — a damaged download, a
hand-merged list, a repackaging distro. The tree stays strict, the runtime
degrades loudly, and the word-set test asserts the runtime half:
a schema-violating file loads `1`, keeps its good words, and names the bad ones.

**The user dictionary is not in this directory.** It is a plain text file the
person owns — one entry per line, `#` starts a comment, blank lines and a UTF-8
BOM tolerated, format/caps and extension to Hangul/Latin/command forms in
§Shared recognition data below — passed at runtime to
`hunmin_buffered_preedit_load_user_words`. The engine merges it with the shipped
list at lookup time and never writes back; `hunmin_buffered_preedit_add_user_word`
is an in-memory load for the current session, and the initial #482 scope wires
only the read-only platform-path load (a user-visible add/edit/learn action is
not provided yet).

## Candidate model data (`data/candidate/`, FE24)

The shared candidate model consumes an isolated data directory,
`libhunmin/data/candidate/` (docs/DESIGN-CANDIDATE-MODEL.md §4; FE24). **Its
artifact may be committed, installed and packaged with source attribution:
the AI Hub part of B11 is resolved by the maintainer ruling of 2026-12-21
(`docs/DESIGN-CANDIDATE-MODEL.md` §4.1): with source attribution AI Hub data
may be used for non-profit research/development and derivative works — the
aggregate counts and candidate data artifact — may be distributed; raw
originals must not be redistributed, committed or packaged.** Every source's
attribution and terms (CC-BY-SA/KOGL/CC-BY attribution, ShareAlike isolation)
must be recorded in the artifact's own `LICENSE.md`/`meta.json`; no raw
corpora, sentences or personal text belong in it. The derived artifact is
committed under `libhunmin/data/candidate/`; its two source inputs (training
sentences for M1 contexts and the training token count table for authoritative
frequencies), provenance, counts (214,493 lexical entries), sizes and served
layouts (`physical:sin3-p2`, `physical:sin3-p2-basic`, `onscreen:dubeolsik`)
are recorded in `docs/IMPLEMENTATION-456.md` and `meta.json`. Engine code
and tests may also run against an out-of-tree directory passed through
`hunmin_ctx_new` (the synthetic test fixture is held outside `data/`). The
doctor/check contract below is active whenever the directory exists, so a
shipped artifact is gated by `schema-contract` and `candidate-fixture-check`.

Files:

| file | format and checks |
|---|---|
| `lexicon.bin` | magic `HMLEX001`, version, counts, total frequency; UTF-8 NFC Hangul words sorted/unique with positive frequencies; unigram top list; sparse bigram/trigram M1 word-context counts with in-range ids, positive counts, sorted contexts and pairs |
| `keys-<layout>.bin` | magic `HMKEY001`, version, layout id equal to filename; canonical key token bytes, word ids, sorted/unique; short-prefix lists (lengths 0..`short_prefix_keys`) referencing entries with matching prefixes |
| `error-<surface>-<layout>.json` | `schema: hunmin.candidate-error/1`; identity surface (`physical`/`onscreen`), layout id existing in `data/layouts/`, model version, threshold, normaliser; canonical token alphabet; the six error-class records (`substitution`, `transposition`, `omission`, `doubling`, `rare_key_recall`, `boundary_literal`); rare-key list and counts (`replacement_weights` is evaluation/profile data; the live score uses the class cost per the design §6.1); explicit symmetric live adjacency rows with finite non-negative costs; evaluation-only boundary rows marked `live:false` |
| `ranking.json` | `schema: hunmin.candidate-ranking/2`; profiles keyed by `(surface, layout, kind)` where kind is `completion`/`correction`; finite `weights` and `provider_weights`, bounds for `candidate_max_word_keys` (1..64, design maximum), `candidate_max_variants`, `short_prefix_keys`, `prefix_top_m`, `prefix_heap_extra`, `prefix_scan_cap`, `context_top_k`, `correction_pool_cap`, `extra_key_cost` with finite ranges enforced by the loader and doctor; every served `(surface, layout)` has both kinds. A correction profile may carry builder-written `seed_provenance` when its weights are inherited provisionally or use builder defaults (the engine ignores it; extra keys are allowed) |
| `meta.json`, `LICENSE.md` | FE14 provenance and terms, written by the candidate lexicon builder; `meta.model_version`, source input hashes, method, counts, licence/redistributability and `verification.replay_verified` are required; non-direct correction seeds also have `meta.method.correction_seed_provenance` |

**Canonical key token:** one byte per key press: low 7 bits are the US base key
id (`docs/SPEC-SCHEMA.md` "Key ids": `a-z`, `0-9`, 21 punctuation ids), bit 7 is
the shifted row. The textual spelling is `base` or `base.shift` (e.g.
`q.shift`); frontend `(base, shift)`, uppercase-already-resolved and
shifted-punctuation inputs map to the same byte through the one canonicalizer
(§3.1 of the design). Key sequences are derived from layout data and the engine
by the candidate lexicon builder and replay-verified before writing; no
hand-written jamo→key map exists.

The data doctor validates the candidate directory mechanically without scoring
or full replay (`check_candidate`); `docs/REQ-MAP.md` FE24 records the
implementation and verification pointers.

## Shared recognition data (2026-12-21, issue #482)

The shared word-recognition model behind ReqMode8's two reading validities and
FE24's candidate model extends the candidate data contract below. The English
dictionary remains the separate `libhunmin/data/modes/` artefact (hunspell
`en_US`; SCOWL/BSD terms in its `LICENSE.md`/`meta.json`, B3 distribution); the
new recognition sources live in the isolated `libhunmin/data/candidate/`
directory with its own `LICENSE.md` and `meta.json` (FE14). AI Hub-derived data
follows the maintainer ruling of 2026-12-21: derived counts/forms may be
committed and packaged with source attribution, raw originals are not
redistributed, committed or packaged. Any CC-BY-SA-derived table (for example
from `libhunmin/data/krdict/`) stays attributed and isolated with its
ShareAlike terms recorded; no raw corpora, sentences, per-source token lists or
personal text belong in the directory.

**Mixed stem+particle rules and data (2026-12-26, issue #339; revised for
validation).** The mixed Latin stem + Korean particle candidate of FE24
(2026-12-26 amendment) uses the existing recognition files and layout data; it
adds no corpus, word list or particle-list file and no raw text. The committed
candidate artifact is **`candidate/2`** (regenerated through the updated
builder with `--model-version candidate/2`, no hand edits): its
`recognize-rules.json` carries the `mixed` object, `ranking.json` carries
finite `mixed_weight`/`mixed_bias` on every profile, and `meta.json` carries
`counts.recognition.ko_particles`/`ko_verbal_endings`,
`method.recognition.mixed` with file hashes, and `model_version=candidate/2`
(equality across meta/ranking/error/recognition file metadata); changed and
byte-identical files with hashes are recorded in `docs/IMPLEMENTATION-456.md`.
The earlier `candidate/1` artifact lacked those #339 fields; absent `mixed`
rules/fields remain disabled/default 0.0 for backward-compatible older data and
readers. The initial builder values named below (class list, bounds, weights)
are the maintainer-approved provisional measurement-gated initial data values
(2026-12-26 ruling, option A; `docs/DESIGN-MIXED-STEM-PARTICLE.md`
§Settled decisions and verification), tunable by measured data without a new
requirement ruling.

- `recognize-rules.json` optional `mixed` object (absent = disabled,
  backward-compatible for older data; present in the committed `candidate/2`
  artifact):
  - `particle_attachment_classes` is a non-empty list of distinct names from
    the declared Korean attachment-class vocabulary with fixed bit values:
    `nominal` = 0x01, `verb` = 0x02, `adjective` = 0x04, `adverb` = 0x08,
    `other` = 0x10 (the builder's class bits). The declared set ORs into a
    non-zero mask `M`; unknown names, duplicates and an empty list are invalid.
  - **Exact particle-row predicate.** The search covers only the ending/particle
    rows of `recognize-ko.bin` section (a) (`ko_end`), never the stem/word form
    table of section (b) (`ko_form`). A row matches when `row.allow != 0` and
    `(row.allow & ~M) == 0` (the row's assigned class set is a subset of the
    declared mask — not a non-empty-intersection test and not literal equality
    of the whole mask), and its NFC text equals the replayed particle form
    exactly. Current committed data has particle rows `allow=1`, verbal ending
    rows `allow=6` and derivational suffix rows `allow=9`: with the initial
    `["nominal"]` (M=1) only `allow=1` rows match (not 6 or 9); a declaration
    `["nominal","adverb"]` (M=9) matches `allow=1` and `allow=9`; M=7 matches
    `allow=1` and `allow=6`; M=6 matches `allow=6` only. The row's condition id
    is validated against the declared vocabulary but is **not** evaluated
    against the Latin stem. When several matching rows share the same text,
    the deterministic choice is highest `count`, then lowest condition id, then
    lowest `allow` mask; that row supplies the frequency count.
  - `stem_sources` is a non-empty list of distinct values from `dictionary`,
    `command`, `compound`, `user` naming the shared Latin recognition sources
    accepted as the stem. `command` includes symbol-prefixed command forms
    whose shared-recognizer source kind is `command`; this is the
    maintainer-approved initial data choice (2026-12-26 ruling, option A), and
    narrowing the data list later by measurement is a data edit without a
    requirement change.
  - Bounds: `min_stem_len` in [1,48] (initial 2), `max_splits` in [1,64]
    (initial 8), `max_suffix_keys` in [1,32] (initial 12), `max_candidates` in
    [1,8] (initial 2), all finite integers (booleans rejected);
    `suppress_when_whole_recognized` is a boolean (initial true).
    `max_splits` bounds **evaluated split indices**: the loop considers suffix
    key lengths `1..min(max_suffix_keys, N-1)` in ascending order and increments
    the evaluated count before any skip or recognition, stopping at
    `max_splits`; worst case is
    `min(max_splits, max_suffix_keys, N-1)` evaluated indices (initial 8, hard
    bound 32 because `N <= 64`), each bounded to one prefix replay, one suffix
    replay, one shared Latin recognition call and one particle-row lookup, with
    no corpus scan.
  - `mixed` is optional for backward-compatible/older data: absent means
    disabled (the base synthetic fixture keeps it absent and is accepted). When
    `mixed` is present, or when `recognize-ko.bin` has any ending/particle rows,
    the doctor requires the `meta.json` fields below and rejects
    malformed/unknown/duplicate/empty classes or sources, out-of-range/non-
    integer bounds, non-boolean flags, a declaration with no matching particle
    rows in `recognize-ko.bin`, or ending/particle rows with unexpected allow
    masks. Committed data must carry the full #339 fields (also enforced by the
    committed-data fixture check). Absent/malformed `mixed` rules fail closed
    for mixed candidates only, without disabling existing recognition,
    candidates or the autoswitch judgement.
- `recognize-ko.bin` keeps its existing format. The builder classification is
  part of the contract: rows from `kfreq-particles` carry `allow=0x01`
  (nominal-only particle rows), rows from `kfreq-endings` carry `allow=0x06`
  (verb|adjective verbal endings), and derivational suffix rows from `krdict`
  `pos=접사` carry `allow=0x09` (nominal|adverb). The doctor and fixture check
  require every ending/particle row `allow` to be one of {1,6,9}; when rows are
  present (or `mixed` is present), the metadata counts are required and must
  match: `counts.recognition.ko_particles` = `allow==1` rows,
  `counts.recognition.ko_verbal_endings` = `allow==6` rows,
  `counts.recognition.ko_suffixes` = `allow==9` rows, and
  `counts.recognition.ko_endings` = their sum. The zero-row base synthetic
  fixture passes without the new counts; a fixture row with any other allow
  mask (for example 0x03 or 0x0f) fails the doctor classification check closed.
  This preserves the builder classification contract so a future builder change
  cannot silently make mixed selection admit derivational or verbal ending rows.
- `meta.json` exact shapes: `counts.recognition` gains integer `ko_particles`
  (defined as the number of `allow==1` ending/particle rows derived from
  `kfreq-particles`; committed `candidate/2` count 155 — not the source form
  count and not the count selected by a runtime mask) and integer
  `ko_verbal_endings` (committed count 521), alongside the existing
  `ko_endings` (committed 825) and `ko_suffixes` (committed 149). `method.recognition.mixed` is an object with exactly
  the five string fields `rules`, `particle_rows`, `key_mapping`,
  `rules_sha256`, `ranking_sha256`: the builder writes the exact deterministic
  constants (each a single string, no newlines):
  `rules` = `recognize-rules.json mixed group; kfreq-particles particle rows allow=nominal (1); subset class match; exact NFC form; condition not evaluated on Latin stem`,
  `particle_rows` = `recognize-ko.bin ending/particle rows from kfreq-particles (allow=1)`,
  `key_mapping` = `runtime replay through active layouts; no stored particle key map`,
  plus lowercase 64-hex `rules_sha256`/`ranking_sha256` equal to the SHA-256 of
  the written `recognize-rules.json` and `ranking.json` bytes in the same
  builder run. The doctor validates presence, exact key set, exact constant strings,
  hex hashes matching the files, and counts matching `recognize-ko.bin`. The
  committed artifact was regenerated from `candidate/1` to `candidate/2` using
  the builder's `--model-version candidate/2` (the builder passes that value
  into the error models, ranking, metadata and recognition file records): FE25
  `mv`/base-model grouping separates pre-#339 `candidate/1` rounds from #339
  `candidate/2` rounds (old records stay `candidate/1`). The doctor/metadata
  rule is equality across all four places: `meta.model_version` ==
  `ranking.json` `model_version` == every `error-*.json`
  `identity.model_version` == every `meta.method.recognition.files[*].model_version`
  (all `candidate/2` on the committed artifact). Each `error-*.json` changed
  only its `identity.model_version` string (to `candidate/2`); its schema,
  threshold, alphabet, classes, adjacency, rare keys and evaluation rows stay
  identical in content but the file hash changed because of that string.
  `ranking.json` changed `model_version` to `candidate/2` in addition to its
  new mixed weight fields. The existing `kfreq`/`krdict` attribution terms
  (KOGL Type 1; CC-BY-SA 2.0 KR) cover the particle/ending rows; no new source
  or licence term was added. `LICENSE.md` is byte-identical; the builder is
  deterministic given the same approved external public inputs (whose logical
  ids/SHA-256 hashes are in `meta.json`), external-input paths stay outside the
  repository, and no committed artifact field is hand-edited. The regeneration
  hashes, counts, changed and unchanged files are recorded in
  `docs/IMPLEMENTATION-456.md` (the #339 implementation record).
- `ranking.json` profiles carry optional finite `mixed_weight` and `mixed_bias`
  numbers; the builder writes initial values (0.0 unless measured otherwise)
  into every profile (present as 0.0 in the committed `candidate/2` artifact),
  absent means 0.0 for older readers, schema/version stays
  `hunmin.candidate-ranking/2` and existing `source_weights`/`source_biases`
  maps are unchanged. The doctor validates both as finite numbers when present
  and requires them in the committed data (negative fixture cases reject
  non-numeric or non-finite values). They score mixed candidates in the active composing
  layer's completion profile; a mixed candidate has no Korean global word id,
  uses the data-declared neutral context and recent backoff, and frequency is
  the data-derived combined stem/particle evidence weight recorded by the
  engine (no a priori word frequency is asserted).
- **Layout-derived keys.** No particle key map is stored. The split is derived
  at runtime from the raw key run by replaying the prefix keys on the active
  Latin layout and the suffix keys on the active Hangul layout through the
  layout files in `libhunmin/data/layouts/`; a key absent from the relevant
  layout or a suffix that does not read as a complete modern Hangul particle
  form fails closed for that split. Layouts remain the single home for key
  mappings (FE12).
- **Committed-data regeneration (performed; no hand edits).** The committed
  artifact was deterministically regenerated through the updated builder with
  `--model-version candidate/2`: `recognize-rules.json` (`mixed` object),
  `ranking.json` (`mixed_weight`/`mixed_bias` per profile and `model_version`
  `candidate/2`), `meta.json` (`ko_particles`, `ko_verbal_endings`,
  `method.recognition.mixed` with hashes, `model_version` `candidate/2`, file
  entries and artifacts), and every `error-*.json` (`identity.model_version`
  changed only to `candidate/2`; all other JSON values stayed identical, hashes
  changed). `lexicon.bin`, `recognize-ko.bin`, `derived-ko.bin`,
  `recognize-latin.bin`, the three `keys-*.bin` indexes and `LICENSE.md` were
  verified byte-identical with hashes; changed/unchanged files and the rebuild
  command are recorded in `docs/IMPLEMENTATION-456.md`. Because the approved
  kfreq/krdict/sentence/count/Latin inputs live outside the repository, a fresh
  regeneration run is environment-bound; the doctor and fixture checks stay
  runnable without those inputs.

**Admissible sources and exclusions for the first recognition artefact.**
Every source used is recorded with a logical source identifier and its input
SHA-256 in `meta.json` and attributed with its terms in `LICENSE.md`; raw
inputs stay outside the repository and packages.

- Korean: the existing committed candidate lexicon (sources and terms in
  `docs/IMPLEMENTATION-456.md` / `meta.json`); `kfreq-particles` and
  `kfreq-endings` forms (National Institute of Korean Language, 국립국어원,
  2003 usage-frequency survey, KOGL Type 1 attribution); and stem-class /
  part-of-speech data derived from the public `krdict` dump of the National
  Institute of Korean Language Korean Basic Dictionary (CC-BY-SA 2.0 KR), with
  attribution and ShareAlike terms recorded in the candidate artifact's
  `LICENSE.md`/`meta.json`. Krdict-derived Hangul word forms and their classes
  are part of `recognize-ko.bin`; no krdict XML or raw dictionary dump is
  committed.
- Latin command vocabulary and Latin source counts: tldr-pages content
  (CC-BY 4.0, scripts MIT); `mathiasbynens/dotfiles` (MIT); Python
  documentation module index (PSF License 2; examples 0BSD); Rust standard
  library documentation (Apache-2.0 OR MIT); `psf/requests` (Apache-2.0);
  `pallets/flask` (BSD-3-Clause). Excluded from the first artefact: AI Hub 119
  mixed-English list;
  man-pages 6.20 (mixed per-page terms, not audited per token); the Stack
  Exchange sample (CC BY-SA 4.0 mixed vintage, not needed for the command
  source); KLDP, package metadata, OpenJDK and Wikimedia edit histories as in
  `docs/INTENT-RANKING.md` §3.1.
- `modes/en-US.json` remains the English dictionary membership source;
  `opencode` is not in it and is recognised by the data-declared compound rule
  from `open` + `code` (both dictionary forms) when it is absent from the
  command table; the committed `recognize-latin.bin` also carries `opencode`
  from tldr command tokens, and the design §4.1 source precedence
  (user > command > ending > compound > dictionary) therefore reports source
  kind `command` for that form. `quit`, `hello`, `open` and `code` are in it.
  `/quit` is recognised as a command form by the data-declared `/` prefix rule
  (source kind `command`); no specific word is hardcoded in engine code.

Additional files under `libhunmin/data/candidate/`:

| file | format and checks |
|---|---|
| `recognize-rules.json` | `schema: hunmin.candidate-recognize-rules/1`; data-driven recognition rules: Latin word/command token shapes, the symbol-prefix list for command forms (initial `/`) and its allowed suffix classes/minimum length, compound/composition bounds (minimum part length, maximum parts, maximum length), and Korean ending/particle composition attachment classes plus generic allomorph/phonological condition ids and bounds. Optional backward-compatible `korean.contractions` declares contraction rule ids (initial `coda_n`: strip a final coda ㄴ when the stripped form is an exact standalone lexicon/`ko_form`/user word) and `korean.segmentation` declares bounded multi-word segmentation (`max_segments` in [2,8], `min_segment_len` in [1,16], `min_total_len` in [2,128], `max_work` in [1,10000]); absent means disabled. Optional backward-compatible `mixed` declares the mixed Latin stem + Korean particle candidate rules (2026-12-26, issue #339; fields below); absent means disabled. All bounds finite and non-negative, required groups present, condition/contraction ids in the declared vocabulary, no word list hardcoded in engine code; a newer schema fails closed |
| `recognize-latin.bin` | magic/version; header counts and size caps; sorted/unique lowercase ASCII Latin forms within the declared word/command shapes, with positive counts and source/class tags (`word`, `command`, symbol-prefixed form class data); derived from the admissible sources above; used together with `modes/en-US.json` and the user dictionary; no raw corpus text |
| `recognize-ko.bin` | magic/version; header counts and size caps; sorted/unique NFC Hangul entries: (a) ending/particle forms with attachment classes and counts, including derivational suffix rows derived from `krdict` `pos=접사` leading-hyphen entries (stripped form, allow nominal|adverb, condition any, lexicon-frequency count; bounded length). Particle rows derived from `kfreq-particles` carry the nominal attachment class only, verbal endings from `kfreq-endings` carry verb|adjective, and derivational suffix rows carry nominal|adverb; the `mixed` rules select particle rows by their declared attachment-class set and add no separate particle list; (b) stem-class/part-of-speech and Korean word-form table with classes (from `krdict`/public sources); derived from the admissible sources above; the frequency/context lexical body remains `lexicon.bin`, and words only in this table are recognition forms (not candidate-index entries); suffix rows are not materialised into `derived-ko.bin` but are used by dynamic decomposition; no raw corpus text |
| `derived-ko.bin` | magic/version; header counts and size caps; sorted/unique NFC derived Korean candidate forms (stem + ending/particle) with their **global word id** (base lexicon ids 0..N_base-1, derived ids N_base..N_total-1), text NFC, source tag `ending`, stem word id (for M1 context link only), data frequency/prior and per-layout canonical key sequences/replay hash; initial cap at most 30,000 derived forms; no raw corpus text. `keys-<layout>.bin` is updated to a versioned format carrying global word ids including derived entries (sorted/unique, every sequence replay-verified, cap ≤250,000 entries / ≤10 MiB per layout index); the merged word table is the single identity for candidate text, features, FE25 hashing and the personal-provider map |
| `meta.json`, `LICENSE.md` | updated by the builder run: `meta.json` records each new file's schema/model version, **logical source identifiers + SHA-256 hashes** for every input (never machine-local absolute paths), method, counts, exclusions, licences/attribution and what the artefact does not represent; `LICENSE.md` carries every source's attribution and terms; previous required groups remain. The schema rejects machine-local paths (`[A-Za-z]:[\\/]`, `/Users/`, `/home/`, backslash paths) in provenance; the committed `candidate/2` `meta.json`/`LICENSE.md` contain only logical source identifiers/hashes and pass this check |
| `ranking.json` | candidate ranking profiles gain the candidate language/source-kind dimensions (same-language Hangul/Latin, opposite-language, command, compound, ending-composition) plus source weights and no-context frequency backoff values so weights, bounds and guards are data. Both composing layers are served: Latin string-pool profiles are keyed by `(surface, script, kind)` (layout-independent, since Latin candidates are searched on the reading string) and Korean key-index/derived profiles by `(surface, layout, kind)` for the active Hangul layout — the same Hangul layout index serves same-language Korean in the Hangul layer and opposite-language Korean from Latin keys; every surface has both Latin and Hangul profiles with finite weights and in-range bounds. Versioned schema; older profiles are rejected or explicitly migrated, never reinterpreted. Context/compute features for sources without Korean M1 counts use the data-declared neutral backoff; personal provider overlays apply only to candidates carrying a public Korean lexicon word id. Optional `mixed_weight` and `mixed_bias` finite numbers (2026-12-26, issue #339) carry the mixed stem+particle source weight/bias per profile (present as 0.0 in the committed `candidate/2` profiles); absent defaults to `0.0` for older data/readers and the schema/version is unchanged |
| `error-*.json` | error models may carry versioned Latin reading-edit class parameters for opposite-language/command candidates; existing per-surface/layout Korean key models remain valid and doctor-checked; `identity.model_version` must equal `meta.model_version` (and equals `ranking.json` `model_version`); the committed #339 regeneration changed only that string to `candidate/2` and updated hashes |

Rules that apply to all recognition data:

- **Data, not code lists.** Specific words such as `opencode`, `quit` or
  `/quit` are derived forms or composition results from the data files and
  rules, never hardcoded strings in engine code. Loading is through the same
  data-dir discovery as the other tables; missing, malformed or newer data
  fails closed, with that source contributing no recognition.
- **Autoswitch data gate and install components.** ReqMode13's B3 gate requires
  both the separate English dictionary component (`modes/en-US.json`, the
  unrelated package `hunmin-en-us`) and the recognition files in the candidate
  data component (`hunmin-data`: `lexicon.bin`, `recognize-rules.json`,
  `recognize-latin.bin`, `recognize-ko.bin`, `derived-ko.bin`) to be present and
  minimally valid.
  A missing or broken component leaves autoswitch off and judgement abstaining
  (never "everything is recognized") and reports which component is missing to
  the settings surfaces; no package dependency between the components is added.
  The combined presence/status answer is cached once per context (a context
  rebuild sees a newly installed package, as before).
- **User dictionary (including learned entries) is outside the data
  directories.** The person-owned plain-text user dictionary remains outside
  `libhunmin/data/` and packages: UTF-8, one entry per line, trailing ASCII
  spaces trimmed, blank lines and UTF-8 BOM tolerated, `#` starts a comment,
  Hangul/Latin/command-form entries; lines outside the declared forms are
  skipped with a warning. Added and learned entries share this one file and
  have no tag: every loaded entry is source kind `user` (there is no separate
  `learned` data file or FE25 source kind). Caps: line ≤256 bytes, file ≤1 MiB,
  ≤20,000 entries; exceeding the file or entry cap fails closed (no user words
  loaded, warning), which also bounds per-key prefix scans. The frontends load
  the file read-only from their platform path through
  `hunmin_buffered_preedit_load_user_words`; the engine never writes it, and
  reset/delete is a separate user-dictionary operation, not the FE25 record
  reset. The initial implementation scope is this file load wiring only:
  user-visible add/edit/learn actions are deferred (no frontend call site/action
  exists today) and are not claimed; learned words are entries later written to
  the same file by that future path. FE25 records and personal state keep keyed
  hashes/counts only.
- **Both composing layers use the same candidate data when autoswitch is ON.**
  The Latin candidate layer applies only in autoswitch ON mode (maintainer
  clarification recorded in `docs/SPEC-MODES.md` §ReqMode8); with autoswitch OFF
  no Latin candidate buffer/UI/round exists and ReqMode5/14 OFF behavior is
  unchanged. Under ON, in the Hangul layer the active Hangul layout's key index
  (`keys-<layout>.bin`, `HMKEY002`) and error/ranking profiles serve Korean
  candidates, while the Latin reading serves Latin candidates from the sorted
  `modes/en-US.json` + `recognize-latin.bin` + user words. In the Latin layer
  the active Latin layout's reading serves same-language Latin candidates from
  the same sorted arrays, and the raw word keys replayed on the active Hangul
  layout serve opposite-language Korean candidates from that Hangul layout's
  key index/derived table; if a raw key is not in the active Hangul layout's key
  map, the Korean opposite source fails closed for that word while the Latin
  layer's Latin candidates remain available.
  Candidate key capture records one reliable key token per word key press in
  both layers (the Latin layout's canonical physical token in Latin mode); FE25
  `ew` is the word key count in both layers and Latin word hashes use the same
  NF/HMAC (Latin text unchanged by NF). No new data directory or key index is
  required for Latin strings.
- **Doctor gate.** The data doctor extends its candidate checks to validate
  the new files mechanically (schemas/versions, required provenance/licence
  fields, logical source ids and hashes, no machine-local paths, shapes,
  sort/unique, bounds/ranges, counts, size caps, cross-file references and
  absence of raw-text fields), so `schema-contract` gates committed data. The
  validation stays bounded (header/shape/fixture checks, not full inference or
  corpus replay).

## Reference trace format (goldens / tier C)
JSONL: line 1 `{"meta":{...}}`; then one line per event
`{"in":{"ch":"q"}|{"key":"backspace"},"commit":"…","preedit":"…"}`
read after each engine step — exactly how frontends consume an IME. The `ref-*`
reference corpora are libhangul transcripts: the libhangul oracle harness reproduces them,
and that harness is built **only** under `-DHUNMIN_LIBHANGUL_ORACLE=ON` — the default
configure neither finds libhangul nor registers a test that needs it. The committed
`ref-*.jsonl` are frozen, and ctest `golden-integrity` guards them against an accidental
edit through the golden checksums. Re-derivation
against a libhangul is the on-demand oracle check, run at a release/milestone boundary
and on a composition-path
change — the procedure and its cadence are `docs/TESTING.md` "Tier A".
(`ref-dvorak.jsonl` and `ref-colemak.jsonl` are the exception: hunmin's own Latin-layout
transcripts, not libhangul output, because libhangul's keyboard set — frozen at 0.2.0 —
has no id for either. The golden checksums carry the same note.)

A shifted key has two spellings and both are legal: the resolved character (`"X"` for
Shift+x, `"!"` for Shift+1 — the convention every family uses) or the base character with
`"shift": true`, which is what `hunmin-sim --trace` records when a key is driven with an
explicit modifier and what tier A may carry without resolving it. `hunmin-sim --check` and
The
conformance generator must treat them as the same key: an event that ignores the
field replays the base key and measures the wrong row (ctest `engine-golden-shift-field`
is the fixture that fails when they do).

BackSpace likewise has two spellings, and they are the same key: `{"key":"backspace"}`
(what the libhangul-derived reference corpora write) and `{"ch":"\u0008"}`, which is what
`hunmin-sim --trace` records — a golden the engine's own writer produced never contains
the word "backspace". A converter that knows only one refuses the other outright: measured
2026-11-03, the conformance generator answered `no X11 keysym known for '\x08'` and
refused a whole golden whose only unusual key was an empty-buffer BackSpace (issue #229).

### Projection corpora (`meta.assert = "projection"`)

A designed corpus may assert **`visible` instead of the commit/preedit split**:

```
{"meta": {"layout": "dubeolsik", "assert": "projection"}}
{"in": {"ch": "r"}, "visible": "ㄱ"}
{"in": {"ch": "\b"}, "visible": ""}
```

`visible` is the text a person ends up with: every commit the engine has delivered
that still survives, the in-flight preedit on top, and — because the engine never
sees it — the CLIENT's own edit for a key the driver DECLINES (a BackSpace removes
the last code point, a printable key is inserted). It is the one quantity that does
not depend on the commit unit (docs/DESIGN-FRONTEND.md §5.2), which is why tier A
asserts it per key. The two implementations are the simulator's checker and
the projection helper, so a generator and a checker cannot silently agree on a
wrong rule.

A line carries `visible` **or** `commit`/`preedit`, never both: an assertion that
offers two answers leaves the reader unsure which one is the contract. Under
`assert: projection` a line without `visible` is an error, not a fallback.

The per-key `commit`/`preedit`/`consumed` split is still asserted — by tier C
(`docs/trace-spec.md`), whose traces are generated from the engine
rather than copied from a projection corpus,
and cross-checked against that corpus's `visible`. A corpus that keeps the split
(ref-*, patim's `mode: "total"`, the judgement corpus) is unchanged; `total` is
NOT `visible`: it is patim's per-step composing-else-commit, not the cumulative
user text.

## Provenance / licensing
`data-orig/libhangul/` vendors libhangul 0.2.0's kbd/combination XML + `hangulkeyboard.h`
(LGPL-2.1+, © Choe Hwanjin et al.) as converter inputs. Keyboard **arrangements** are
functional data; each layout's `source` field records its normative origin for review.

`data-orig/hanja/` vendors libhangul 0.2.0's hanja dictionary — **BSD-3-Clause**, not
LGPL — together with the frequency and compatibility tables and the upstream `merge.py`
whose sorting algorithm the hanja converter reimplements. The shipped `hanja.txt` is
unsorted because upstream sorts at build time, so candidate order is reproduced here.
See `libhunmin/data/hanja/LICENSE.md`.
