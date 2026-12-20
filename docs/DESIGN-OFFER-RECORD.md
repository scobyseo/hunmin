# DESIGN-OFFER-RECORD — shared candidate offer record and personal state

Status: **design proposal for FE25 / issue #428, 2026-12-20. No code, no
requirement text and no ruling is changed here.** Requirement text lives once in
`docs/SPEC-FRONTEND.md` §FE25 (`docs/REQ-MAP.md` row FE25); this document is the
mechanism: one schema, one ring, its writers and reader, the personal state it
feeds, and the engine-facing contract. The candidate model is FE24 / #456, its
show/select policy is #308, press geometry/records belong to #367/KP26; numbers
marked *proposal* are design choices, measured inputs keep their grades.

## 1. One record schema

A record describes **one offered candidate** in one offer round. A round showing
`on` candidates writes `on` records sharing `oid` and differing in `rk`; a
one-candidate round writes one record. The canonical form is one UTF-8 JSON object
per line in the field order below, no insignificant whitespace, decimal integers
only (no floats), ASCII strings. The fixture pins these canonical bytes.

| field | JSON type | logical type / domain | meaning |
|---|---|---|---|
| `crc` | string(8) | lowercase hex | CRC-32 (IEEE) of bytes from the comma after `crc` through `}` |
| `v` | number | uint16 = 1 | schema version |
| `seq` | number | uint64 | ring-assigned monotonic record sequence per installation |
| `s` | string | UTC ISO-8601 20–24 chars | session identity, same value as key log `meta.started` |
| `t` | number | uint32 ms | monotonic time since session open at offer |
| `dt` | number | uint32 ms | offer→outcome boundary; `4294967295` while pending/unknown |
| `lat` | number | uint32 µs | candidate computation latency |
| `mv` | string(1–31) | ASCII | model/rules version (`<model>/<rules>`) |
| `sf` | string | `physical` \| `onscreen` | surface |
| `fe` | string | `tsf` \| `fcitx5` \| `ibus` \| `android` | producing frontend |
| `lay` | string(1–31) | layout id | Hangul slot layout id |
| `llay` | string(1–31) | optional | Latin slot layout id; omitted when none |
| `mode` | string | `hangul` \| `latin` | logged mode at offer |
| `ok` | string | `completion` \| `typo` | offer kind |
| `cause` | string | see §1.1 | typo cause class; `none` for completion |
| `eu` | string | `none` \| `key` \| `syllable` | unit of first-error position |
| `ei` | number | uint8; `255` if `eu=none` | 0-based first-error index |
| `ep` | string | `none` \| `start` \| `middle` \| `late` | first-error place |
| `ew` | number | uint8; `0` if `eu=none` | word length in `eu` units |
| `ed` | number | uint8 | edit count (0 completion; 1–2 typo; `255` unknown) |
| `gm` | number | uint16 mask | guards: 0x0001 distance-0-first, 0x0002 suppress-when-valid |
| `fm` | number | uint16 mask | feature bits below; unset = not scored |
| `fq` | number | int32 micro-score | frequency feature (bit 0x0001) |
| `mr` | number | uint32 word-age; sentinel `4294967295` | MRU age in words; in-window when bit 0x0002 set |
| `cx` | number | int32 micro-score | preceding-word context feature (bit 0x0004) |
| `ec` | number | uint32 milli-cost | weighted edit cost ×1000, 0 exact (bit 0x0008) |
| `kf` | number | int32 micro-score | key-frequency feature for rare-key recall (bit 0x0010) |
| `kr` | number | uint32 key-age; sentinel `4294967295` | intervening presses since key last used (bit 0x0020) |
| `sc` | number | int32 micro-score | final combined score ordering the round |
| `rk` | number | uint8 0..7 | candidate rank in the offered round |
| `on` | number | uint8 1..8 | candidates shown in the round |
| `oid` | number | uint32 | offer-round id, monotonic per session |
| `shown` | number | 0 \| 1 | rendered (1) or computed-but-suppressed (0) |
| `oh` | string(32) | lowercase hex | keyed hash of offered candidate word (`word` domain) |
| `th` | string(32) | lowercase hex | keyed hash of typed prefix/word at offer (`prefix` domain) |
| `ph` | string(32) | optional | keyed hash of preceding committed word (`word` domain) |
| `fh` | string(32) | optional | keyed hash of final word at outcome boundary (`word` domain) |
| `oc` | string | see §1.2 | outcome at next boundary |

### 1.1 Cause, position and guard vocabulary

`cause`: `none`, `physical-neighbour`, `transposition-rollover`,
`rare-key-recall`, `omission`, `doubling`, `onscreen-neighbour`, `digit-in-word`,
`space-in-word`, `unknown` — the classes of `docs/CANDIDATE-MODEL.md` Round 5
(R5-1), with `unknown` when the engine cannot classify. A two-edit candidate
records the first edit's class in `cause` and `ed=2`, not a combined class.

`ep` is derived: with `eu` a unit and `ew > 0`, `ei == 0` ⇒ `start`; `ei == ew-1`
and `ei > 0` ⇒ `late`; otherwise `middle`; a one-unit word is `start`. Writers
must satisfy `ei < ew` when `eu != none`; readers reject violations. The index is
in the typed word at offer time; `eu=key` is used for physical-key causes and
`eu=syllable` where the engine reports syllable positions.

### 1.2 Outcome and the intended-word label

`oc`: `pending`, `kept`, `dismissed`, `retyped`, `backspace-undone`,
`mode-switched`, `unknown`. The next boundary is the first of: selection, word
commit/space/focus change, mode switch, or the next offer round (which settles
the previous round first).

- `kept` — the offered candidate was chosen; `fh` may be omitted (equals `oh`).
- `dismissed` — the round closed or the typed word committed unchanged; `fh`
  equals `th` when known.
- `retyped` — the typed word was edited to a word neither `th` nor `oh`; `fh` is
  the final word hash when observed.
- `backspace-undone` — a chosen candidate was removed/reverted by BackSpace
  before the boundary; `fh` is the reverted word or omitted.
- `mode-switched` — language mode changed before a clear outcome.
- `unknown` — no boundary observed (session end, process loss, ambiguity).

`mode-switched` and `unknown` never train state. **Intended-label attribution
lives here**, derived at ingest/read time and nowhere else: `kept` labels `oh` as
intended; `retyped`/`backspace-undone` with `fh` labels `fh` as intended and `oh`
as not intended; `dismissed` labels `oh` as not intended and leaves `th`
unlabelled; ambiguous outcomes yield no label. Labels are token hashes, never text.

## 2. Keyed hashing and privacy

Tokens use **HMAC-SHA-256 truncated to 128 bits** (16 bytes, 32 lowercase hex
chars) under a 256-bit per-installation key, with NUL-terminated domain labels:
`offer1:word` (candidate/context/final words), `offer1:prefix` (typed prefixes),
`offer1:key-id` (public 8-hex-char key identifier in headers, first 4 bytes).
Token bytes are the exact UTF-8 the engine returns for the word (precomposed
Hangul spelling in the data files); writers do not normalize. A 128-bit tag makes
accidental collisions negligible and, without the key, records cannot be read
back into words even by dictionary guessing. C and Kotlin use the same primitive;
fixed test-key vectors in the fixture keep the two implementations aligned.

**Key lifecycle.** 32 bytes from the OS CSPRNG (`getrandom`/`/dev/urandom`,
`BCryptGenRandom`, Android `SecureRandom`), generated lazily on the first write
after opt-in, stored as `offer-key` (raw 32 bytes, mode 0600) in the private
directory, never logged/exported/rotated automatically. One key per installation
so TSF, fcitx5 and IBus on one Linux account produce comparable hashes; Android
has its own. A missing key is regenerated and stale ring/state cleared (old
hashes unusable). Reset deletes the key, starting an unlinkable epoch; `key_id`
detects ring/state written under a different key.

**Private directories.** Linux `$XDG_STATE_HOME/hunmin` (default
`~/.local/state/hunmin`, dir 0700, files 0600 — the key log's private root, but a
separate store and switch); Windows TSF `%LOCALAPPDATA%\hunmin`; Android
`context.filesDir`. No code path uploads, syncs or exports; no network call; the
reader only reads local path arguments.

**Opt-in and reset.** Two gates, both default off: build flag
`HUNMIN_OFFER_RECORD` (compiles the writer, key code and ring magic out, like
`HUNMIN_TRACE`) and a per-frontend runtime switch in each settings surface. With
either off no directory, key, ring or state is created and the engine uses the
base model. A "reset personalization" action removes ring, both state snapshots
and the key; OFF alone stops writing/reading without deleting. The key log keeps
its own switch/reset and is not cleared.

**What validation must attack.** (1) A ring written from known synthetic words
contains none of those UTF-8 bytes and no word length beyond bounded metadata.
(2) Changing one token byte or using another key changes all 128 hash bits and
fails key/state compatibility. (3) A default build has no marker strings; a
flagged build with the switch off creates no file or key. (4) Report/meta contain
counts only, no token hashes or text. (5) Residual leakage is named, not hidden:
timing, layout, mode, latency, word length, counts and file existence remain
visible to someone already reading the private directory; the threat model is a
leaked file or aggregate output.

## 3. Bounded ring: size, time, ingest and crash safety

**Shape and size.** One installation file `offer-ring`: two 128-byte alternating
headers (256 bytes) then `RING_SLOTS = 128` fixed slots of `SLOT_BYTES = 1024`,
total 131,328 bytes (128.25 KiB). A slot holds one canonical line (at most 1023
bytes) right-padded with spaces and `\n` at byte 1023; unwritten slots are zero.
Field caps keep a record under 800 bytes; the writer never truncates — an overlong
line is dropped and counted in `dropped_encode`. *Justification (proposal):* an
offer occurs only when the model chooses to offer, and boundary ingest drains at
every word/selection/mode boundary. Using measured offline offer rates as an
upper proxy (0.16 %–5.2 % of keystrokes, `engine-measured` in
`docs/INTENT-RANKING.md` §5 / `docs/CANDIDATE-MODEL.md`), a heavy 5,000
keystrokes/hour at 5 % is ~250 offers/hour while boundaries fall far more often;
128 slots absorb >25× a worst-minute burst at 1024 bytes max per slot.

**Time bound and ingest.** `RING_MAX_AGE_MS = 3,600,000` (1 hour),
`INGEST_TIMER_MS = 60,000` (60 seconds). Frontends ingest at the next boundary
(space/commit, focus change, selection, mode switch, session end) and on the
timer while alive; TSF without a timer still ingests at every boundary. Ingest
reads valid records in `seq` order from `ingest_seq+1`, applies clear-label
outcomes to personal state, commits the state snapshot, advances `ingest_seq`,
then zeroes consumed slots. Records older than the age bound, or still `pending`
after it, are dropped and counted, never ingested. A pending record is settled at
a boundary before any new offer is written, so it does not block the head.

**Overflow, crash safety, concurrency.** When full, the writer overwrites the
oldest slot, increments `dropped_overflow`, and ingest skips missing sequences and
reports the gap. Each header holds magic `HUNROF01`, schema, sizes, generation,
`write_seq`, `ingest_seq`, `dropped_overflow`, `dropped_expired`,
`dropped_encode`, `dropped_corrupt`, `key_id`, reserved bytes and a CRC-32.
Headers alternate positions with increasing generation; on open the valid header
with the highest generation wins, and if both fail CRC `write_seq`/cursor is
rebuilt from CRC-checked slot `seq`s. A slot is written in one fixed-size write
at `256 + (seq % 128) * 1024`; a torn slot fails JSON or CRC and is ignored and
counted. An outcome rewrite replaces the same slot/`seq` with a new CRC; a crash
leaves either `pending` or the outcome, both valid. State is committed before
slots are wiped and `ingest_seq` advanced, and state stores `consumed_seq`, so a
crash between the two cannot double-apply or lose an update. Linux frontends
share one ring under an advisory lock (`offer-ring.lock`); failure to get it
within a short timeout skips the offer write and increments a counter rather than
blocking input. Android is single-process.

**Migration.** Schema 1 is the only accepted version. A reader/writer meeting a
newer schema leaves the file untouched and disables the offer path until reset
(never guesses). An older ring schema is dropped at open and counted. State has
its own schema and model-version digest; an incompatible state is ignored and
re-seeded only after explicit reset. No migration converts hashes across key
epochs.

## 4. Writers, fixture and reader

**Shared C writer (`frontends/common/offer/`).** C/C++ frontends compile one
implementation under `HUNMIN_OFFER_RECORD`, parallel to `frontends/common/trace/`:
`offer_schema` (field order, enums, canonical renderer, CRC-32, HMAC), `offer_ring`
(headers, lock, slot writes, outcome rewrite, ingest callback), `offer_session`
(session id/clock from the runtime's existing session identity). Frontends supply
session, surface, frontend, layout ids, mode and the engine's offer/feature values;
the writer accepts raw words only transiently to hash them and never writes them.
Proposed internal surface (not ABI):

```c
int hunmin_offer_write(hunmin_offer_session *s, const hunmin_offer_input *in,
                       uint64_t *out_seq);
int hunmin_offer_settle(hunmin_offer_session *s, uint64_t seq, int outcome,
                        uint32_t dt_ms, const char *final_word_utf8);
int hunmin_offer_ingest(hunmin_offer_session *s, const hunmin_offer_state_sink *sink);
int hunmin_offer_hash(const uint8_t key[32], const char *domain,
                      const char *utf8, uint8_t out[16]);
```

`hunmin_offer_input` carries §1 fields logically plus raw UTF-8 candidate/typed/
previous words. Failure returns nonzero and bumps a counter; input is never
broken. Kotlin's `OfferRecordWriter` (Android, pinned to `TraceSession`'s session
id and clock) produces identical canonical bytes, CRC, HMAC (`javax.crypto.Mac`)
and ring layout; it is the one Kotlin writer, like `HunminTraceRecorder`.

**Fixture.** `tests/offer/vector.json` is one JSON document:
`{"schema":1,"test_key_hex":"…32 bytes…","cases":[{"name":"…","input":{…logical
fields plus raw offered/typed/prev/final words…},"expect":"<canonical line>"},…],
"ring":{"header_hex":"…","slot_hex":"…"}}`. Test key and synthetic words are
test-only. Cases cover every `ok`/`cause`/`eu`/`ep`/`gm`/`fm`/`oc`, optional
absence (`llay`, `ph`, `fh`), max-length `mv`/`lay`, numeric boundaries, intended-
label combinations, one ring header and one padded slot. The C test target (test
side may use the tree's cJSON) and Android `OfferRecordWriterTest` both read this
file and must produce the expected bytes exactly. The production writer never
reads it.

**Reader.** `tools/offer-record.py` is the one reader; its field table lives in
`tools/offer_schema.py` (mirror of `tools/trace_schema.py`, which also parses the
C writer's field list). Usage: `tools/offer-record.py --ring <path> [--key-log
<path>] [--json] [--out <dir>] [--selfcheck]`. It validates header/CRC/schema/
bounds, ignores torn slots, and counts shown offers, `kept`, `dismissed`,
`retyped`, `backspace-undone`, `mode-switched`, `unknown`/`pending`, overflow/
expired gaps, accepted share (`kept / (kept+dismissed+retyped+backspace-undone)`;
ambiguous excluded and reported), per version/surface/layout/kind/cause, plus
latency and `dt` quantiles. Optional `--key-log` joins by `s == meta.started`
under the existing key-log rules and reports counts only. `--out <dir>` writes
`report.json` and tool-written `meta.json` beside it: tool/schema versions, input
sha256, counts, method, and what is absent (no tokens, no raw text, no personal
path hardcoded in the tool). `--selfcheck` synthesises a ring with every outcome,
overflow, a torn slot, expired pending and a newer-schema file; it asserts counts,
deterministic meta, newer-schema refusal, and that report/meta contain neither
the synthetic words nor any token hex.

## 5. Personal state

State is bounded, holds counts/weights and keyed hashes only (no raw text), and is
written by the engine/state module proposed for #456 (`libhunmin` owns the model;
the formats here are the ring–engine contract). Current and previous snapshots
live in the private directory as `offer-state-a`/`offer-state-b` (atomic temp +
rename, fixed size). One snapshot is ~224 KiB; two plus the ring stay under
~0.6 MiB, comparable to the 240 KiB bounded local state measured in
`docs/INTENT-RANKING.md` §5 (round 7, `engine-measured`). Under the data-protocol
ruling the ring and state are personalization data, not ranker training or
evaluation data: the existing key log is never fed to ingest, and improvement is
measured on later input with a time-separated holdout.

| table | cap | entry | purpose |
|---|---:|---|---|
| words | 4096 | 16-byte hash, uint32 weight Q16.16, uint32 last_seq, uint16 hits, uint16 flags | word frequency + acceptance evidence |
| prefixes | 4096 | 16-byte hash, uint32 weight Q16.16, uint32 last_seq | prefix frequency / completion prior |
| MRU | 512 | 16-byte hash, uint32 last_seq | recent-use age; window 500 (round 3 K=100–2000 differed ≤0.6 pp, `engine-measured`) |
| keys | 256 | 8-byte layout digest, uint16 key code, uint16 flags, uint32 weight, uint32 last_seq | per-layout key frequency/recency for rare-key recall |
| calibration | 64 | surface×kind×cause counters (shown, kept, undo) | bounded acceptance calibration, no text |

Header: schema, `state_version` (uint64 monotonic), `consumed_seq`, `key_id`, base
model-version digest, rolling window (`win_shown`, `win_kept`, `win_undo`,
`win_decided`), update clock, CRC-32. The file contains no strings.

**Ingest.** Word/prefix/MRU updates come from ring ingest only, using §1.2 labels:
`kept` increments `words[oh]`, `prefixes[th]`, pushes `oh` to MRU; `dismissed`
applies small negative weight to `words[oh]`; `retyped`/`backspace-undone` applies
negative weight to `oh` and positive to `fh` when present, and records undo;
ambiguous outcomes update nothing. Weights saturate; new entries evict the
smallest decayed weight with a hash-byte tie-break; MRU overwrites its oldest;
keys evict least-recently-used entries. Key recency/frequency is **also updated
live on the key path** (layout digest + key code + time, no text), because offers
are too sparse to measure key use. If #456 requires state only from the ring, the
alternative is a key-event record kind and a larger schema/ring — recorded as open.

**Decay, reset, rollback.** Weights decay with a 7-day half-life (proposal),
applied lazily from elapsed time: `w' = round(w * 2^(-Δt / 7 days))` in
fixed-point, so recent interests dominate and old topics fade. `state_version`
increments on every snapshot and the previous snapshot is kept. Automatic
rollback is available when the rolling window has ≥50 decided offers and either
accepted share <0.90 or `win_undo` exceeds the configured limit; these thresholds
are provisional parameters, not a ruling, and the undo limit needs a maintainer
decision. Rollback loads the previous snapshot and writes it as a new monotonic
version; reset deletes both snapshots, ring and key and returns to base; OFF
returns to base without deleting unless reset is requested.

**Engine contract (with #456; not blocking).** The core engine computes offers,
features, guards, cause/position and score (FE24: ranking and guards in the
engine) and hands a struct to the writer; the frontend records the outcome it can
see. On consumption the engine reads a decoded read-only snapshot through a small
query view: word weight + MRU age, prefix weight, key frequency + recency,
calibration counters; absent/off/key-mismatched state yields an empty view and
the base model only. Hashing uses shared `hunmin_offer_hash` so engine and writers
agree byte-for-byte. #456 owns symbol placement and any public ABI addition; this
design fixes only formats, hash scheme and field semantics, so writer/ring/reader
can land before the engine consumes them.

## 6. What #397 and #367 need, and what belongs to press records

`#397`/`#367` (2026-12-20 comments) showed existing KP26/press records cannot
identify intent: `outcome` describes keys actually received and `x/w`/`y/h` stay
inside the captured keycap. FE25 supplies labels at word/offer level: an accepted
correction (`oc=kept`) gives `oh` as the intended-word label; `retyped`/
`backspace-undone` give `fh` when observed; `cause` + `eu`/`ei`/`ep` + `gm` +
surface/layout give error class/position to count wrong-key-captured shapes
(neighbour, ㅂ→1, ㅠ→space) apart from omission or engine no-answer. Joining by
session `s` and `t` with the key log and press stream adds time-to-outcome,
glance/selection latency and recovery cost.

FE25 adds **no per-press fields**. Pointer count/ids, press duration, pressure,
contact size/shape and any intended-key marker belong to the press-record schema
(#367/KP26), not the offer record. Per-key neighbour confusion still needs a
press-level intended label or an on-device aggregation that stores no plaintext;
the offer record gives word-level labels and class/position counts, not
`P(recorded neighbour | intended key)`. That boundary is recorded so neither
issue creates a second home.

## 7. Verification plan (for implementation)

All tests are cheap Python/C/Kotlin units; run `tools/ci-time-budget.sh build`
before adding any ctest registration.

| check | tree fact | registration |
|---|---|---|
| schema and writer bytes | C writer renders `tests/offer/vector.json` cases, header and slot byte-for-byte; Android `OfferRecordWriterTest` renders the same fixture | ctest `offer-record-vector` (tier-A, Python + small C target); Android tier E1 |
| reader selfcheck | `tools/offer-record.py --selfcheck` passes: all outcome counts, accepted share, overflow/expired/torn, newer-schema refusal, no words/token hex in output/meta | ctest `offer-record-selfcheck` (tier-G) |
| opt-out | default build has no offer markers; flagged build with switch off creates no directory/key/ring/state (C test and Android test) | ctest `offer-optout` (tier-C) + Android unit |
| ring crash safety | torn slot ignored, alternating-header recovery, overflow gap counted, ingest skips `consumed_seq`, lock skip counted | ctest `offer-ring-test` (tier-A) |
| state bounds | caps never exceeded, decay/eviction deterministic, live key recency bounded, reset/rollback version monotonic, state file has no raw words/layout strings | ctest `offer-state-selfcheck` (tier-G) |
| key and privacy | fixed test-key vectors match both languages; ring/state from synthetic words scanned for raw UTF-8 and token leakage | part of fixture and state tests |

The requirement row already exists (`docs/REQ-MAP.md` FE25); this design changes no SPEC or requirement text.

## 8. Open questions

1. **Live offer rate and bursts.** Ring size (128), time bound (1 h), timer (60 s) are proposals; no live offer stream exists yet. Measure when #456/#308 ship a producer before fixing them.
2. **Show/select policy (#308).** How many candidates a round shows and whether multi-candidate rounds have one shared outcome or per-candidate settlement; the schema supports 1..8 but multi-item outcome semantics need the ruling.
3. **Engine seam (#456).** Where the state loader/query lives (`libhunmin` versus shared module), exact feature scale/normalization, model version string, and whether key recency is live or ring-ingested (a key-event record grows the schema).
4. **Rollback trigger.** The 90 % accepted-share and undo-limit thresholds and whether rollback is automatic or maintainer-controlled; the 50-offer window is a proposal.
5. **Private storage hardening.** Whether Windows/Android wrap the key with DPAPI/Keystore rather than a 0600 private file, and the exact config/UI text for opt-in and reset on all four frontends.
6. **Press-level intent.** True neighbour confusion and pointer count/duration/contact need a press-record schema change (#367/KP26), separate from FE25.
