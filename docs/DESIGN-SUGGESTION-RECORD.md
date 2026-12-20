# DESIGN-SUGGESTION-RECORD — shared candidate suggestion record and personal state

Status: **design proposal for FE25 / issue #428, revision 3, 2026-12-20. No code,
no requirement text and no ruling is changed here.** Requirement text lives once in
`docs/SPEC-FRONTEND.md` §FE25 (`docs/REQ-MAP.md` row FE25); this document is the
mechanism: one record/ring/key/session format, its C and Kotlin writers, its
reader, and the engine-owned personal state the ring feeds. The candidate model
is FE24 / #456, its show/select policy is #308, press geometry/records belong to
#367/KP26. Numbers marked *proposal* are design choices, not measurements.

## 1. One record schema

A record describes **one shown candidate** in one suggestion round. A round showing
`on` candidates (1..8) writes `on` records sharing `sid`, differing in `rk`. A
suppressed candidate (`shown=0`) may be written only with `oc=not-shown`; it is
excluded from every outcome, round and state count (see §1.2). The canonical form
is one UTF-8 JSON object per line in the field order below, no insignificant
whitespace, decimal integers only, no floats. Every string field is restricted to
the ASCII set `[A-Za-z0-9._:/%+-]` (no quote, backslash, control character,
brace or comma), so no string escaping exists; any other byte is rejected. The
fixture pins canonical bytes, field caps and the measured maximum line length.

| field | JSON type | logical type / domain | meaning |
|---|---|---|---|
| `crc` | string(8) | lowercase hex | CRC-32/IEEE (zlib poly 0xEDB88320, init/xorout all-ones) of bytes from the comma after `crc` through `}` |
| `v` | number | uint16 = 1 | record schema version |
| `ki` | string(16) | lowercase hex | key_id (first 8 bytes of HMAC `suggestion1:key-id`), so an archived line names its key epoch |
| `seq` | number | uint64 ≥1 | ring-assigned monotonic record sequence |
| `s` | string(20) | `YYYY-MM-DDTHH:MM:SSZ` | session id, exactly the key log's `meta.started` |
| `wt` | number | uint64 ms | wall clock UTC at suggestion (expiry/time-split basis) |
| `t` | number | uint64 ms | monotonic ms since the shared session origin at suggestion |
| `dt` | number | uint64 ms | suggestion→final outcome event (word boundary for `kept`/`dismissed`/`retyped`, undo press, switch, or close); `18446744073709551615` while pending or unknown-time |
| `sd` | number | optional uint64 ms | suggestion→selection (ms); present iff a selection occurred, including a selected-uncommitted `pending` record |
| `lat` | number | uint64 µs | candidate computation latency (see §1.3) |
| `mv` | string(1–48) | ASCII | model/rules version identifier |
| `sf` | string | `physical` \| `onscreen` | surface |
| `fe` | string | `tsf` \| `fcitx5` \| `ibus` \| `android` | producing frontend |
| `lay` | string(1–31) | layout id | Hangul layout id; on screen it is the keypad definition id (FE20), never a desktop id substituted for it |
| `llay` | string(1–31) | optional | Latin layout id; omitted when none |
| `mode` | string | `hangul` \| `latin` | logged mode at suggestion |
| `ok` | string | `completion` \| `typo` | suggestion kind |
| `cause` | string | see §1.3 | typo cause class (`insertion` added by §467.1); `none` for completion |
| `eu` | string | `none` \| `key` \| `syllable` | first-error position unit |
| `ei` | number | uint8 0..254; `255` iff `eu=none` | 0-based first-error index |
| `ep` | string | `none` \| `start` \| `middle` \| `late` | derived first-error place (§1.3) |
| `ew` | number | uint8; `0` iff `eu=none` | word length in `eu` units |
| `ed` | number | uint8 | edit operations in winning candidate (0 completion; typo 1–2 or `255`) |
| `gm` | number | uint16 mask | guards: 0x0001 distance-0-first, 0x0002 suppress-when-valid; other bits rejected |
| `fm` | number | uint16 mask | features: 0x0001 freq, 0x0002 MRU, 0x0004 context, 0x0008 edit cost, 0x0010 key freq, 0x0020 key recency; other bits rejected |
| `fq` | number | int32 | frequency micro-score (bit 0x0001) |
| `mr` | number | uint32 | MRU age in word updates when bit 0x0002 is set (`0..499`); bit clear always `4294967295` (outside window or unseen) |
| `cx` | number | int32 | preceding-word context micro-score (bit 0x0004) |
| `ec` | number | uint32 | weighted edit cost milli-units, 0 exact (bit 0x0008) |
| `kf` | number | int32 | key-frequency micro-score (bit 0x0010) |
| `kr` | number | uint32 | intervening key presses since key last used; `4294967295` = unseen (bit 0x0020) |
| `kh` | string(32) | optional | keyed hash of layout+key identity; present iff bit 0x0010 or 0x0020 is set |
| `sc` | number | int32 | final combined model score micro-units |
| `rk` | number | uint8 0..7 | candidate rank in the suggested round |
| `on` | number | uint8 1..8 | candidates shown in the round |
| `sid` | number | uint64 | suggestion-round id, monotonic per session |
| `shown` | number | 0 \| 1 | 1 rendered; 0 computed-but-suppressed (`oc=not-shown`) |
| `sh` | string(32) | lowercase hex | HMAC keyed hash of suggested candidate word (`suggestion1:word`) |
| `th` | string(32) | lowercase hex | HMAC keyed hash of the layer's composing typed word at suggestion (`suggestion1:prefix`) |
| `ph` | string(32) | optional | HMAC keyed hash of preceding committed word (`suggestion1:word`) |
| `fh` | string(32) | optional | HMAC keyed hash of final word at outcome (`suggestion1:word`) |
| `oc` | string | see §1.2 | outcome at settlement |

### 1.1 Canonical framing and validation

The reader splits a slot at the `\n` framing of §3, strips only trailing ASCII
spaces, parses JSON, rebuilds the canonical bytes from the parsed fields and
requires byte equality: unknown fields, duplicate fields, wrong field order,
leading zeros/`+`, floats, wrong types, out-of-domain enums, unknown mask bits and
any value that is not canonical for its mask are rejected. `crc` must be 8
lowercase hex and match. All strings are validated against the allowed ASCII
set and caps above; no other escaping is permitted.

### 1.2 Outcome state machine, suppression and multi-candidate rounds

`oc` values and required fields:

| `oc` | meaning and when settled | `dt` | `sd` | `fh` | counts / state |
|---|---|---|---|---|---|
| `pending` | written at suggestion, `shown=1`, unsettled. `sd` absent = open unselected; `sd` present = selected-uncommitted (a candidate was chosen, word still composing) | sentinel | absent (unselected) or suggestion→selection (selected) | absent | excluded from state and round counts; its whole round is not ingested until settled; expired after 1 h |
| `kept` | selected and the word boundary was reached without undo | suggestion→word boundary | suggestion→selection | absent (= `sh`) | intended label `sh`; positive update |
| `dismissed` | round closed without selection and typed word did not change (`final hash == th` when observed, or explicit window close without edit) | suggestion→close | absent | absent | `sh` negative; no final-word claim |
| `retyped` | no selection and final observed word hash != `th` (including typed-to-`sh`) | suggestion→boundary | absent | final word hash | `fh` intended, `sh` not intended; negative `sh`, positive `fh` |
| `backspace-undone` | selected-uncommitted candidate was removed/reverted by BackSpace before the word boundary | suggestion→undo press | suggestion→selection | reverted typed word if observed, else omitted | `sh` not intended; `fh` intended if present; negative `sh`, positive `fh` if present |
| `not-chosen` | non-selected candidate in a round where another candidate was selected (settled at selection) | suggestion→selection | absent | absent | no training; counted as a shown non-selection, not a dismissal |
| `mode-switched` | language mode changed before a clear outcome | suggestion→switch | suggestion→selection if selected before switch, else absent | absent | no labels, no training |
| `unknown` | no boundary observed (session end, process loss, entering a secure field, unobservable final word) | suggestion→last known time or sentinel | suggestion→selection if selected before transition, else absent | absent | no labels, no training |
| `not-shown` | `shown=0` suppressed candidate; written immediately final | `0` | absent | absent | excluded from all outcome/round/state counts |

**Lifecycle.** At suggestion each shown candidate is a `pending` record with
`shown=1` and no `sd`. Selection is **not** a final settlement and does not write
`kept`: the chosen record stays `pending` with `sd` set to suggest→selection
(selected-uncommitted), and the round's other records become `not-chosen` with
`dt` = suggestion→selection. The whole round remains unconsumed by ingest while any
member is `pending`. At a reached word boundary (word commit/space, or a focus
change that flushes/delivers the word) a selected-uncommitted record becomes
`kept` with `dt` = suggestion→word boundary and `sd` preserved; an unselected pending
round is settled `dismissed` or `retyped` from the observed final word hash
(`unknown` when the final word was not observed). **Session end/process loss is
not a word boundary:** a still-pending record (selected or unselected) settles
`unknown` with `sd` preserved if selected (§467.2). If BackSpace removes/reverts a
selected-uncommitted candidate before the word boundary, the pending record
becomes `backspace-undone` with `dt` = suggestion→undo press and `sd` preserved;
`not-chosen` records stay `not-chosen`. A mode switch before settlement settles
selected-uncommitted as `mode-switched` with `sd` preserved and unselected
`pending` as `mode-switched`; a secure-field transition settles the pending record
from the previous field (selected or not) as `unknown` with `sd` preserved if a
selection had occurred and no `fh`, then suppresses recording. A newer suggestion round
is a boundary for the previous round: it settles it first using the current word
state, and frontends pass an observed final word explicitly before writing so the
outcome is `dismissed`/`retyped` rather than `unknown` (§467.2). Selection followed
by BackSpace *after* the word boundary committed the word is a new round/event,
not an undo of the settled `kept` record. `dt` is final-outcome latency (to word
boundary for `kept`); `sd` is selection latency; ingest must not train `kept`
until the word boundary has made the record final.

**Suppression.** Producers write records only for shown candidates; if a producer
records a computed-but-not-shown candidate it writes `shown=0, oc=not-shown` and
nothing counts or trains it. Readers reject `shown=0` with any other outcome and
reject `oc=not-shown` with `shown=1`.

**Round-level and candidate-level counts.** The reader reports both: candidate
counts by `oc`, and round counts by `sid` (`rounds_shown`, `rounds_selected` =
round with `kept` or `backspace-undone`, `rounds_kept`, `rounds_dismissed`,
`rounds_retyped`, `rounds_ambiguous`). Accepted share (acceptance rate) is
`rounds_selected / rounds_decided`, where decided = selected + dismissed +
retyped (ambiguous/mode-switched/unknown excluded and reported); accepted
precision proxy is `rounds_kept / rounds_selected` (§5). A selected multi-candidate
round contributes one selected round, not one dismissed candidate; `not-chosen`
never enters dismissed/negative state.

### 1.3 Enums, scales, consistency and hashing

**Cause/position `cause`**: `none`, `physical-neighbour`,
`transposition-rollover`, `rare-key-recall`, `omission`, `doubling`,
`onscreen-neighbour`, `digit-in-word`, `space-in-word`, `unknown`, `insertion`
(extended by #467, §467.1; appended last so existing calibration indices 0..9 do
not move). Precedence: `digit-in-word` and `space-in-word` win over neighbour
classes when a digit or a space splits the word on dubeolsik; otherwise the
surface's neighbour class applies; any unclassifiable typo is `unknown`. `ed`
counts edit operations in the winning candidate (replacement, insertion, omission,
duplication or adjacent swap each cost one; `transposition-rollover` is `ed=1`).

**Unit rules**: `physical-neighbour`, `transposition-rollover`, `rare-key-recall`,
`omission`, `doubling`, `onscreen-neighbour`, `digit-in-word`, `insertion` use
`eu=key` with `ei` the 0-based index in the typed key/cap sequence of the word and
`ew` the typed key count (for `space-in-word` the space counts as a boundary, not
a key index). `space-in-word` uses `eu=syllable`, `ei` the 0-based syllable index
at which the boundary split the word and `ew` the intended word's syllable count.
`cause=unknown` may use either unit or `eu=none`; a known typo cause never has
`eu=none`. `ep` derived: `ei==0` ⇒ `start`; `ei>=ew-1` and `ei>0` ⇒ `late`;
otherwise `middle`; one unit is `start`. End-of-word omission/doubling positions
defined by #467 (§467.1): for `cause=omission` or `cause=doubling`, `ei` may
equal `ew` (the omitted/duplicated key belongs after the last typed key), with
`ep=late`; every other cause keeps `ei<ew`. Consistency rules, all
reader-rejected: `ok=completion` ⇒ `cause=none, eu=none, ei=255, ep=none, ew=0,
ed=0`; `ok=typo` ⇒ `cause` in the typo set (not `none`), `ed` 1–2 or 255, `ew>0`
when `eu!=none`, `ei<=ew` only for `omission`/`doubling` and `ei<ew` otherwise,
`ei=255` iff `eu=none` (so with `eu!=none`, `ei<=254`; see §467.1), `ep` equal
to the derived value; `eu=none` ⇒ `ei=255, ew=0, ep=none`; `typo`
with known cause ⇒ `eu!=none` and `ed` 1–2. `gm` is allowed on completion and
typo alike (the guard applied is recorded whatever the suggestion kind; 0 means no
guard), uses the mapped record bits defined in §467.1, and `gm`/`fm` unknown bits
are rejected.

**Feature scales and sentinels.** `fq/cx/kf/sc` are signed int32 in micro-units
(1,000,000 = 1.0; range ±2147.483648) copied verbatim from the engine; `ec` is
uint32 in 1/1000 cost units; exact normalisation belongs to the model version
`mv`. `sc` is always present; when a feature bit in `fm` is unset its value
field (`fq`, `cx`, `ec`, `kf`) must be canonical zero (`mr` and `kr` must be
`4294967295`). The MRU feature is reported only for hits inside the 500-word
window: when bit 0x0002 is set, `mr` is the age in state word updates since last
use (`0..499`); when the entry is outside the window or unseen the bit is clear
and `mr` is canonically `4294967295` (no larger-age representation). `kr` is
intervening key presses since the key was last pressed, saturated at 4294967294;
bit 0x0020 means present in the key table. `kh` is present iff bit 0x0010 or
0x0020 is set. `lat` starts immediately before
the engine's candidate computation for a key/boundary and ends when the list is
ready, on the same monotonic µs clock; saturation is `UINT64_MAX`, reserved for
unknown if a platform cannot measure.

**Hashing (RFC 4231 HMAC-SHA-256, first 16 bytes, lowercase hex).** Each HMAC
message is `label || 0x00 || payload`, where `label` is one of the literal ASCII
byte strings `suggestion1:word`, `suggestion1:prefix`, `suggestion1:key`, `suggestion1:layout`,
`suggestion1:key-id`, `suggestion1:model` (no trailing NUL in the label) and the payload
may be empty. Payloads: word/prefix = the hash normal form `NF` of the engine's
UTF-8 string, defined once in §467.1 (complete modern L+V(+T) jamo composed to
precomposed syllables; incomplete/archaic/compatibility jamo, fillers,
non-Hangul and malformed bytes unchanged; no case folding). Writers apply `NF`
exactly once inside record-building and outcome-settling; raw HMAC helpers never
normalise. `th` hashes the layer's composing word at suggestion (finished prefix
plus in-flight preedit as the engine renders it) under `suggestion1:prefix`;
`suggestion1:key` = layout id UTF-8 || 0x00 || key code uint16 little-endian;
`suggestion1:layout` = layout id UTF-8 (first 8 bytes used as digest);
`suggestion1:key-id` = empty payload (first 8 bytes = `key_id`);
`suggestion1:model` = `mv` ASCII (first 8 bytes = model digest). The reader and both
writers implement the same tags; fixture vectors include standard HMAC-SHA-256
vectors and test-key token vectors.

**Key identity and key-code namespace.** `key_id` everywhere (ring header raw
bytes at offset 52, record `ki` as its 16 lowercase hex chars, state header
offset 48, fixtures) is the first 8 bytes of `HMAC-SHA-256(key,
"suggestion1:key-id\0")` — never a raw key prefix. The uint16 key code used in
`suggestion1:key`, `kh` and the state `keys` table lives in one namespace per `lay`:
for physical surfaces it is the low 16 bits of the shared `hunmin_key_event.base`
for text key events only (`id == HUNMIN_KEY_TEXT`, `base <= 0xFFFF`; non-text keys
are excluded); for `onscreen` it is the 0-based keycap index in that keypad
definition's row-major cell order (`KeypadModel` order; keys with no character or
jamo output excluded). The state `keys` layout digest is the first 8 bytes of
`suggestion1:layout` over `lay` UTF-8.

## 2. Keyed hashing, security and threat model

**Security boundary stated plainly.** The key and the hashed data live in the same
private directory. Hashing protects a leaked ring, state snapshot or report that
does not include `suggestion-key`; it does **not** protect against a same-account or
whole-directory leak, which yields both key and data and allows dictionary checks
against the public lexicon. That compromise is out of scope, guarded only by OS
user isolation: Linux dir 0700/file 0600 with `O_NOFOLLOW`; Windows
`%LOCALAPPDATA%\hunmin` inheriting the user-profile ACL (no 0600 emulation; files
created under that ACL, `FILE_ATTRIBUTE_HIDDEN` not used for security); Android
app-private `context.filesDir` with `allowBackup="false"`. Key wrapping with
DPAPI/Keystore is an open hardening question (§8), not claimed here.

**Residual leakage (named, not hidden).** Even with the key unavailable: timing,
layout, mode, surface, latency, first-error positions, word length, counts,
session wall times (`wt`/`s`), key-id stability, file existence and sizes, token
equality/repetition across sessions, and vocabulary size/frequency profiles are
visible. **Cross-log correlation**: when the personal key log is also enabled,
joining by `s == meta.started` and `t`/`wt` can map ring hashes to the raw text the
key log records; this is the intended measurement correlation and is explicitly
in the residual list. The two switches are independent; enabling one does not
enable the other; ingest never reads the key log.

**Key lifecycle and races.** 32 random bytes from the OS CSPRNG, generated lazily
on the first record write after opt-in under the installation lock (§4). Creation
is atomic: under the lock, if a valid 32-byte key already exists it is used as
is; otherwise write a temp file in the private dir with mode 0600, write exactly
32 bytes, `fsync`, rename to `suggestion-key` (POSIX; `O_CREAT|O_EXCL` temp plus
rename) or, on Windows, replace a confirmed-missing-invalid target with temp +
`MoveFileEx(..., MOVEFILE_REPLACE_EXISTING|WRITE_THROUGH)`; fsync parent dir on
POSIX. `MOVEFILE_REPLACE_EXISTING` is reached only after the lock has confirmed
no valid key exists, never to overwrite a good key. A key file must be exactly 32 bytes; a
zero/partial/short/long key is invalid and is treated as missing, discarding
stale ring/state. Permissions are checked and repaired to 0700 dir/0600 file on
every open; symlinks are refused (`O_NOFOLLOW`). Ordering: key durable before the
first record. Reset/delete ordering: delete/rotate the key first (rename to a
deleted name, fsync, unlink), then delete ring and both snapshots, so a crash
between leaves a missing key and stale files are discarded on next open. Reset
and uninstall: Android clear/app uninstall removes `filesDir`; Linux reset removes
only the suggestion files (the shared `~/.local/state/hunmin` dir may remain for the
key log); Windows uninstall removes the suggestion files under `%LOCALAPPDATA%\hunmin`.
Key buffers are zeroized on close/reset; key-id/header checks compare in constant
time.

**Private directories and opt-in.** Linux `$XDG_STATE_HOME/hunmin` (default
`~/.local/state/hunmin`), Windows `%LOCALAPPDATA%\hunmin`, Android
`context.filesDir`. Two gates default off: build flag `HUNMIN_SUGGESTION_RECORD`
(compiles writer/key/ring code and markers out, like `HUNMIN_TRACE`) and a
per-frontend runtime switch. Either off creates no directory, key, ring, state or
timer, and the engine uses the base model. A reset action removes ring, snapshots
and key; OFF alone stops writing/reading without deleting. The key log keeps its
own switch/reset and is not cleared.

**Secure fields (must be suppressed on every frontend).** Reuse the shared
`EditorHintPolicy` and platform secure markers: Android `PASSWORD`/`RAW`/
`IME_FLAG_NO_PERSONALIZED_LEARNING` and secure editors, TSF password InputScopes
(TSF19), fcitx5 password-capability flag, and the IBus content-type purpose hint
for a password/sensitive field (exact IBus purpose constant verified in the
implementation). In a secure field: no ring record, no outcome, no state update
(including live key recency), no key creation, no timer ingest that would create
files. Entering a secure field first settles any pending non-secure suggestion
(selected-uncommitted, preserving `sd`, or unselected) as `unknown` with no
`fh`, then suppresses. Leaving it does not retroactively log the field. Each
frontend has a unit test that types in a secure field and asserts zero new
records/state/key.

**What validation must attack.** (1) A ring from known synthetic words contains
none of those UTF-8 bytes, and no word length beyond bounded metadata. (2) One
changed token byte or another key changes all 128 bits and fails key/state
compatibility. (3) Default build contains no marker strings (`HUNMIN_SUGGESTION_RECORD`,
`suggestion-key`, `suggestion-ring`, `HUNSUG01`); flagged build with switch off creates no
file/key/timer. (4) Report/meta contain counts only (allowlist in §4). (5) Key
creation race across two Linux processes and Windows multi-process TSF leaves one
key and one consistent ring. (6) Secure-field suppression on all four frontends.
(7) Permissions 0700/0600 on Linux and ACL/path behaviour on Windows/Android;
Android `allowBackup="false"` regression.

## 3. Bounded ring: layout, sizing, ingest and crash safety

**Size/timer revision (issue #467, §467.3).** The merged code uses `RING_SLOTS =
512` and `INGEST_TIMER_MS = 60000`; §467.3 changes the ring to schema 2 with
`RING_SLOTS = 1024` (1,048,832 bytes = 1.0 MiB ring, ~1.51 MiB with state) and
the timer to 15,000 ms after measuring the ~95 % suggestion rate. Every formula below
reads `RING_SLOTS`/`INGEST_TIMER_MS`; the concrete 512/60 s numbers in this
section describe schema 1 and are superseded by §467.3. Header offsets 0..127 are
unchanged except offset 68 is used in schema 2 for `dropped_old_schema` (see
§467.3).

**Byte layout (little-endian throughout).** File = two 128-byte headers at
offsets 0 and 128, then `RING_SLOTS` slots of `SLOT_BYTES = 1024` starting at
offset 256. In schema 1 (merged) `RING_SLOTS = 512`, total 256 + 524,288 =
524,544 bytes (512.25 KiB); in schema 2 (#467) `RING_SLOTS = 1024`, total
1,048,832 bytes (1.0 MiB). Header A is the primary slot; headers alternate
positions with increasing `generation`. Exact header bytes (identical layout at
offset 0 and 128):

| offset | size | type | field |
|---:|---:|---|---|
| 0 | 8 | ASCII | magic `HUNSUG01` |
| 8 | 2 | u16 | schema = 2 (schema 1 legacy) |
| 10 | 2 | u16 | header_bytes = 128 |
| 12 | 2 | u16 | slot_count = 1024 (schema 1: 512) |
| 14 | 2 | u16 | slot_bytes = 1024 |
| 16 | 4 | u32 | generation (incremented on every header write) |
| 20 | 8 | u64 | write_seq (highest allocated seq; 0 = empty) |
| 28 | 8 | u64 | ingest_seq (highest consumed/dropped seq; 0 = none) |
| 36 | 4 | u32 | dropped_overflow |
| 40 | 4 | u32 | dropped_expired |
| 44 | 4 | u32 | dropped_encode |
| 48 | 4 | u32 | dropped_corrupt |
| 52 | 8 | bytes | key_id = first 8 bytes of HMAC `suggestion1:key-id` (same bytes as record `ki` hex and state `key_id`) |
| 60 | 8 | u64 | last_wall_ms (max wall time seen; clamp for expiry/decay) |
| 68 | 4 | u32 | dropped_old_schema (schema 2; reserved zero in schema 1; §467.3) |
| 72 | 52 | bytes | reserved zero |
| 124 | 4 | u32 | header_crc32 over bytes 0..123 |

**Slot framing.** Slot index is `(seq-1) % RING_SLOTS` (1024 in schema 2; 512 in
legacy schema 1). Bytes 0..1022 hold the canonical line (ASCII, max 1023 bytes)
right-padded with ASCII space (`0x20`); byte 1023 is `\n` (`0x0A`). An unused slot
is 1024 zero bytes. A valid slot requires: first byte `{`; valid canonical
JSON/CRC per §1.1; `seq` in range; slot index matches `(seq-1) % RING_SLOTS`;
`ki` equals the 16 lowercase hex chars of header `key_id`. Otherwise it is torn/stale/foreign
and ignored, incrementing `dropped_corrupt` when a header update is next possible.
Padding is outside CRC coverage and stripped before canonical round-trip.

**Size/timer constants (schema 2, §467.3).** Sizing counts **candidate records**,
not rounds, at the measured ~95 % suggestion rate (5,000 keys/hour × 95 % = 4,750
rounds/hour ≈ 79.2/min): schema 2's 1024 slots hold ~12.9 min at `on=1` and
~97 s at `on=8` (~6.5 min and ~48.5 s at 2× burst), while schema 1's legacy 512
slots held ~6.5 min / ~48.5 s. `RING_MAX_AGE_MS = 3,600,000` (1 h) and
`INGEST_TIMER_MS = 15,000` (15 s) are the current constants; the full evaluation
is in §467.3.

**Expiry basis.** Expiry uses `wt` (wall UTC ms at suggestion) and the header's
monotonicised wall clock. Under lock let `last_wall_ms = max(previous
last_wall_ms, current_wall_ms)` and `effective_now = last_wall_ms`; a record's
age is `age = effective_now - wt` when `effective_now >= wt`, else `0` (a
backward wall-clock jump never yields negative age; `last_wall_ms` only moves
forward). All records older than `RING_MAX_AGE_MS` (1 h) — `pending` or final —
are dropped and counted in `dropped_expired`, never ingested; final records that
survived a long downtime are therefore deliberately lost after 1 h, while forward
wall jumps beyond 1 h drop them as expired. Expiry is reproducible across process
death, new sessions and other frontends sharing the ring. `s`+`t` is used only
for same-session ordering/join; `wt` is the expiry/time-split basis.

**Full/overwrite/gap/ingest.** Live records are valid slots with
`ingest_seq < seq ≤ write_seq`. On append `seq = write_seq+1`, slot
`(seq-1) % RING_SLOTS` (1024 in schema 2; 512 in legacy schema 1): if the slot
holds a valid live record `seq_old = seq - RING_SLOTS` (the oldest live record),
it is overwritten, `dropped_overflow++`, and `ingest_seq`
is raised to `seq_old` so the gap is visible and never re-read; a pending record
overwritten there is dropped. Outcome rewrites keep the same `seq`/slot. Rounds
are written consecutively (`sid` contiguous, `rk` 0..on-1). Ingest under lock
walks `seq` from `ingest_seq+1` to `write_seq`: gaps are counted and skipped; a
round is consumed **only when every member is final** — a round with any `pending`
member (unselected open or selected-uncommitted) stops the walk before the round's
first `seq` and waits; an expired round member drops the whole pending round
(`dropped_expired++`) and lets the walk continue; final rounds are passed to the
engine state sink as one round group; on success `ingest_seq` advances through the
contiguous processed prefix and processed slots are zeroed. A gap does not advance
past an unsettled round without accounting for it.

**Ingest triggers (explicit).** Ingest is attempted at: (1) word commit or space;
(2) focus change / document change; (3) explicit candidate-window close; (4) mode
switch; (5) selection (it ingests earlier settled rounds; the
selected-uncommitted round itself waits for its word boundary); (6) secure-field
entry (settle pending to `unknown`, then ingest); (7) session end/unload; (8) the
timer while the runtime is alive (§467.3: 15 s) (fcitx5/IBus timer, Android service handler;
TSF is boundary-only and has no timer). OFF or a secure field suppresses timer
ingest; TSF relies on triggers 1–7.

**Stale settle.** `settle(seq, ...)` reads the slot at `(seq-1) % RING_SLOTS` under lock
and verifies: valid slot, stored `seq == seq`, `ki` equals header `key_id` hex,
stored `oc` is `pending`, and `seq > ingest_seq`. Allowed settle transitions are
from `pending`: selected-uncommitted → `kept` (word boundary), → `backspace-undone`,
→ `mode-switched`, → `unknown`; unselected pending → `dismissed`, `retyped`,
`not-chosen` (selection), `mode-switched`, `unknown`. A final record is never
rewritten (so `kept` never becomes `backspace-undone`; selection stayed pending
until the boundary). If the slot now holds a newer seq, another key/session, an
already-final record, or an ingested seq, settle returns `stale` and writes
nothing. It never overwrites another record.

**Header recovery, crash safety, concurrency.** Append order is slot first, then
header: write the new slot with `seq = write_seq+1`, then write the alternating
header with `write_seq` advanced (and `fsync` on boundary/ingest, not per suggestion).
A crash between leaves a slot with `seq > header.write_seq` that is uncommitted:
on open it is ignored (and overwritten when that slot is next used), so at most
the last suggestion is lost and no committed record is referenced by a missing header.
Headers are written alternately: choose the old-other position, increment
`generation`, write, so a torn header leaves the previous valid generation. On
open the valid header with the highest generation wins; if both fail CRC, scan
valid slots (CRC/seq/index/key checks), set `write_seq` to the highest valid seq,
cursor from it, `ingest_seq` to `max(0, write_seq - RING_SLOTS)` and count a
corrupt header, preserving all recoverable records and counters as far as
possible (the schema-1 drop path never reaches this scan on a 512-slot file;
§467.3). A
slot write is one fixed-size write; torn slot fails JSON/CRC and is ignored, never
misread. Ingest ordering: engine state commit (temp file write + fsync + rename +
dir fsync / `MoveFileEx` write-through) first, then ring header `ingest_seq` and
slot zeroing; state carries `consumed_seq` and re-ingest skips sequences already
applied, so a crash between cannot double-apply or lose an update.

**Locking.** One lock file `suggestion.lock` in the private directory serializes key
creation/reset, ring append/settle/ingest and state load/commit/rollback across
all processes on the host: POSIX `flock`/`fcntl` exclusive; Windows `LockFileEx`
with timeout. State ingest/commit happens under the same lock (the ring is read
and state advanced without releasing it). Reader takes a shared lock for a
consistent snapshot (POSIX shared flock, Windows shared `LockFileEx`), retrying
briefly; on failure it reports the error, never partial counts. If a writer
cannot get the lock within a short timeout, it skips that suggestion write and returns
a per-process diagnostic counter (`skipped_locked` in the writer's API, not in the
locked header); a visibly shown candidate skipped this way is a recorded-coverage
loss and is reported as a process diagnostic, not silently called zero.
State version conflicts cannot occur under the lock; a cached engine query view
is refreshed when the on-disk `state_version` changes (off key path).

**Migration.** Schema 1 was the only accepted ring schema before #467; §467.3
introduces schema 2 (1024 slots) and defines the exact schema-1 handling: a newer
schema leaves the file untouched and disables writer, ingest and personalization
until an explicit reset removes it; an older schema is dropped at open and counted
(`dropped_old_schema`); the reader tool still accepts a schema-1 ring image for
reporting. `key_id` mismatch discards stale ring/state and starts a fresh epoch
under the current key. No migration converts hashes across key epochs.

## 4. Shared session, writers, fixture and reader

**Shared runtime session (C parity with Android).** A new shared C module
`frontends/common/session/` owns one session per process, independent of
`HUNMIN_TRACE`: a 20-char UTC `started` id (`YYYY-MM-DDTHH:MM:SSZ`) and a 64-bit
monotonic µs origin. `trace_session` (when compiled in) and `suggestion_session`
adopt this one object; if the key log opens later it uses the already-created id
and origin, and if the key log is off the suggestion path still has the same id/clock
shape. Android `TraceSession` already provides this and the Kotlin writer uses
it. If a process restarts within the same wall-clock second, `started` repeats;
readers disambiguate sessions by `(s, wt, t)` and do not claim `s` alone is
globally unique (trace-spec keeps the 20-char format). The origin is 64-bit
monotonic **µs**; record ms fields are floor-divided from µs differences:
`t = (now_us - origin_us)/1000`, `dt = (event_us - suggestion_us)/1000`,
`sd = (selection_us - suggestion_us)/1000`; `lat = end_us - start_us` stays µs; the
personal key log's `t` stays ms from the same origin (divide by 1000, floor). `wt`
is UTC wall ms at suggestion. Timers are runtime owned: fcitx5/IBus event-loop timers,
Android handler while the service is alive, TSF boundary-only (no timer); OFF or
secure suppresses the timer. The ingest triggers are listed in §3.

**Shared C writer (`frontends/common/suggestion/`).** Compiled under
`HUNMIN_SUGGESTION_RECORD`. One implementation owns record/ring/key/session encoding
only: `suggestion_schema` (canonical renderer, CRC-32, HMAC), `suggestion_ring` (byte
layout, lock, slot write, settle, ingest enumeration), `suggestion_key` (CSPRNG, atomic
create/load, 32-byte validation, zeroize), `suggestion_session` (wrapping the shared
session). The frontend supplies surface, frontend, layout ids, mode and the
engine-computed suggestion/feature fields; raw words are passed only transiently for
hashing and never written. Proposed internal surface (not ABI):

```c
int  hunmin_suggestion_write(hunmin_suggestion_session *s, const hunmin_suggestion_input *in,
                        uint64_t *out_seq);
int  hunmin_suggestion_settle(hunmin_suggestion_session *s, uint64_t seq, int outcome,
                         uint64_t dt_ms, uint64_t sd_ms, const char *final_word_utf8);
int  hunmin_suggestion_ingest(hunmin_suggestion_session *s, const hunmin_suggestion_engine_sink *sink);
int  hunmin_suggestion_hash(const uint8_t key[32], const char *domain,
                       const char *utf8, uint8_t out[16]);
```

Errors (`ENOSPC`, read-only dir, corrupt/foreign key, lock timeout, encode failure,
invalid input) return nonzero, bump the relevant header diagnostic (when the lock
was held) or the per-process skipped counter, and never break input; no exception
crosses the Android input path. Ingestion calls the engine sink for model/state
updates; the shared C code does **not** implement table updates, decay, eviction
or rollback.

**Kotlin writer.** `SuggestionRecordWriter` in `org.hunmin.ime` implements identical
canonical bytes, CRC, HMAC (`javax.crypto.Mac`), ring header/slot layout, key
atomic create/load, lock (`FileChannel.lock` or lock file), and
`write/settle/ingest` semantics, using `TraceSession` for id/clock. It owns no
model logic: ingest enumerates/validates records and calls the engine through
JNI; state tables/decay/rollback live only in `libhunmin`. Every file/JSON
operation is wrapped so failures disable recording rather than crash the IME.

**Fixture.** `tests/suggestion/vector.json` pins the schema and both implementations:

```json
{"schema":1,"test_key_hex":"…32 bytes…",
 "hmac_vectors":[{"domain":"suggestion1:word","payload":"…","tag":"…"}],
 "cases":[{"name":"…","input":{…logical fields plus raw suggested/typed/prev/final words…},
           "expect":"<canonical line bytes>"}],
 "ring_cases":[{"name":"…","header_hex":"…","slot_hex":"…","slot_index":0}],
 "negative_cases":[{"name":"…","line":"…","error":"…"}]}
```

Cases cover every enum/value, `shown=0/not-shown`, every outcome, optional
absence, max-length `mv`/`lay`/`llay` and the measured max line (which must fit
in 1023 bytes), feature mask canonical zeros, every cause/unit/place combination,
CRC/hex lowercasing, both header positions, alternating generations, a padded
slot, a torn slot and both-headers-fail recovery. `negative_cases` pin rejection
of unknown/duplicate fields, bad CRC, out-of-order fields, non-canonical numbers,
wrong mask bits, invalid enum combinations and trailing junk. The C test target
(may use cJSON on the test side) and Android `SuggestionRecordWriterTest` both parse
this file and must reproduce the canonical lines, ring header/slot bytes and the
rejections exactly. The production writer never reads the fixture.

**Reader.** `tools/suggestion-record.py` is the one reader; `tools/suggestion_schema.py`
holds the field/table contract and parses the C/Kotlin writer field lists.
Usage: `tools/suggestion-record.py --ring <path> [--key-log <path>] [--json]
[--out <dir>] [--selfcheck]`. It is count-only: it never prints text, tokens,
session ids, paths, timestamps (beyond quantiles), or key ids. Optional
`--key-log` joins by `s == meta.started` and reports counts only; press-stream
geometry joins belong to #367's own tools, not this reader. `--out <dir>` writes
`report.json` and tool-written `meta.json`: allowlist exactly schema/tool
versions, input sha256 and byte sizes, method, source (`tools/suggestion-record.py`),
exclusions, limits, record/round/outcome/overflow/expired/torn counts, accepted
share and accepted precision (with denominators), latency/`dt` quantiles, and
per version/surface/layout/kind/cause aggregates. `--selfcheck` synthesises a
ring with every outcome (including pending/mode-switched/unknown/not-chosen/
not-shown), overflow, expired pending, torn slot, stale settle attempt, newer
schema, both-header recovery and a multi-candidate round; it asserts counts,
round vs candidate accepted share/precision, deterministic meta, newer-schema
refusal without modification, and scans report/meta for the synthetic words,
any 32-hex token, session ids, paths and key ids. `meta.json` includes provenance
source/method/exclusions/limits per the repository artefact rule.

## 5. Personal state (engine-owned; #456 contract)

**Single owner.** `libhunmin` (engine, #456) owns state tables, ingest update
rules, decay, eviction, rollback, snapshot I/O and all model logic; C frontends
and Kotlin only encode records/ring/key/session and pass engine-computed fields
and observed outcomes. The engine receives a read-only key handle/callback from
the platform writer module (C shared key module for TSF/fcitx5/IBus, Kotlin
key store for Android) at session init; the engine never re-reads or stores a
second copy of the key. Snapshot loading/decoding (265 KiB) and state commits
happen off the key path (session start, boundary, idle/timer); the key path uses
an immutable in-memory view refreshed when `state_version` changes. If #456
implements state in C only and Android reaches it via JNI, that satisfies this
contract; no Kotlin table logic is written.

The table list below is the **state schema-1 proposal owned by #456**; the record
and ring/key formats (§1–§4) are what #428 freezes. #456 must add or explicitly
rule the missing context (bigram/trigram), key-confusion and accepted-correction
tables named in `docs/CANDIDATE-MODEL.md` round 2 before freezing engine state
consumption; a state schema bump covers those additions. This section specifies
the exact state file layout so C and any reader cannot drift.

**State file bytes (little-endian, fixed 265,616 bytes = 259.4 KiB).** Two
alternating snapshots `suggestion-state-a` and `suggestion-state-b`; the valid snapshot with
the higher `state_version` is current, the other is previous. Header (256 bytes):

| offset | size | type | field |
|---:|---:|---|---|
| 0 | 8 | ASCII | magic `HUNST001` |
| 8 | 2 | u16 | state_schema = 1 |
| 10 | 2 | u16 | header_bytes = 256 |
| 12 | 4 | u32 | flags (0) |
| 16 | 8 | u64 | state_version (monotonic) |
| 24 | 8 | u64 | consumed_seq (ring seq baked into this snapshot) |
| 32 | 8 | u64 | word_event_seq |
| 40 | 8 | u64 | key_press_seq |
| 48 | 8 | bytes | key_id |
| 56 | 8 | bytes | model_digest (`suggestion1:model`, first 8 bytes) |
| 64 | 8 | u64 | updated_wall_ms (decay anchor) |
| 72 | 4 | u32 | win_head (next window slot 0..49) |
| 76 | 4 | u32 | win_count (valid entries 0..50) |
| 80 | 12 | bytes | reserved zero |
| 92 | 4 | u32 | rollback_latch (0 none, 1 automatic rollback used) |
| 96 | 8 | u64 | rolled_back_from (0 or prior version) |
| 104 | 4 | u32 | body_crc32 over bytes 256..end |
| 108 | 144 | bytes | reserved zero |
| 252 | 4 | u32 | header_crc32 over bytes 0..251 |

Tables start at 256, in this order:

| table | offset | count × stride | entry fields |
|---|---:|---|---|
| words | 256 | 4096 × 32 | 16-byte hash, int32 weight Q16.16, u64 last_seq (word_event_seq), u16 hits (sat 65535), u16 flags (bit0 occupied) |
| prefixes | 131,328 | 4096 × 28 | 16-byte hash, int32 weight Q16.16, u64 last_seq |
| MRU | 246,016 | 512 × 24 | 16-byte hash, u64 last_seq (ordered by last_seq; older = smaller) |
| keys | 258,304 | 256 × 24 | 8-byte layout digest, u16 key code, u16 flags (bit0 occupied), int32 weight Q16.16, u64 last_seq (key_press_seq) |
| calibration | 264,448 | 64 × 12 | three int32 Q16.16 weights (shown, kept, undo); causes 0..9 keep index `surface*20 + kind*10 + cause` (surface 0 physical,1 onscreen; kind 0 completion,1 typo; cause in §1.3 order); `insertion` (index 10, §467.1) uses slots `40 + surface*2 + kind` (40..43); slots 44..63 zero |
| window | 265,216 | 50 × 8 | byte 0 outcome code (0 empty, 1 kept, 2 selected-undone, 3 dismissed, 4 retyped), bytes 1..7 zero; circular history of the last 50 decided rounds |

One snapshot is 265,616 bytes; with the schema-2 1,048,832-byte ring (1024
slots) two snapshots plus ring total **1,580,064 bytes (~1.51 MiB)**; the legacy
schema-1 524,544-byte ring totaled 1,055,776 bytes (~1.01 MiB). `win_head` is
the next write index modulo 50;
`win_count` is min(50, decided rounds recorded since reset/rollback). Each newly
ingested decided **round** writes one entry (one per `sid`, not per candidate):
selected-and-kept ⇒ 1, selected-undone ⇒ 2, dismissed ⇒ 3, retyped ⇒ 4;
`not-chosen`, `not-shown`, ambiguous/mode-switched/unknown rounds do not enter.
Writing overwrites the oldest entry when `win_count==50` and increments
`win_head = (win_head+1)%50`. The window is the source for the accepted-precision
trigger; its counts are scanned from the 50 entries on demand, not stored as
aggregates. Weights are **signed** int32 Q16.16 (1.0 = 65536),
saturating at `INT32_MIN`/`INT32_MAX`; proposed update magnitudes (engine model
parameters, not format): `kept` +1.0, `dismissed` -0.25, `retyped`/`backspace-undone`
-0.5 on `sh`, +1.0 on the final word when labelled. Rounding on decay is half
away from zero. `last_seq` is u64 everywhere to match the record seq. Eviction on
insert into a full table: scan the table, choose the entry with the smallest
decayed weight, tie-break by the lexicographically smallest hash bytes (keys:
layout digest then key code); MRU overwrites its smallest `last_seq`; hits
saturate. `mr` = `word_event_seq - entry.last_seq` capped at 4294967294;
`kr` = `key_press_seq - entry.last_seq` capped likewise.

**Decay/time model.** Decay is global, not per-entry: on each state snapshot
commit compute `Δ = max(0, now_wall - updated_wall_ms)` (if wall jumped backward,
Δ=0 and reset anchor), multiply every table weight and calibration weight by
`round(weight * 2^(-Δ / 7 days))` in fixed-point and set `updated_wall_ms = now`.
Engine queries may apply the same formula from `updated_wall_ms` to query time
without mutating state. 7-day half-life, 4096/4096/512/256 caps and update
magnitudes are *proposals* with no measured personal basis (the 240 KiB round-7
state was a prototype bound, `engine-measured`); they are configuration/decision
inputs, and 4096 words may be small for Korean vocabulary — provisional, not a
ruling.

**Ingest and live key recency.** Ingest passes settled rounds (all members
final); word/prefix/MRU updates use §1.2 labels: `kept` increments `words[sh]`,
`prefixes[th]`, pushes `sh` into MRU (`word_event_seq++`); `dismissed` applies
negative `words[sh]`; `retyped`/`backspace-undone` negative `sh` and positive `fh`
when present; `not-chosen`, `not-shown`, ambiguous outcomes update nothing. Each
decided round also appends one window entry (§ table). Key frequency/
recency is updated **live on the non-secure
key path** by the engine: each key increments `key_press_seq`, and the matching
`keys` entry weight/last_seq updates; it is persisted only in the next snapshot
commit (boundary/ingest/reset), never per key and never with text. OFF or secure
fields stop live updates; rollback restores the keys table with the snapshot. If
#456 rules state must come only from the ring, a key-event record kind would be
required and the schema/ring revisited — open (§8); no second copy is written.

**Invalid state and rollback.** Normal open: validate header/body CRC, schema,
key_id and model digest under lock. Newer `state_schema` >1: leave untouched,
disable suggestion path and personalization until explicit reset (never overwrite a
future format). `key_id` mismatch: discard both snapshots and ring (stale epoch),
start fresh. Corrupt current: try previous snapshot; if previous valid, roll it
forward as a new version; if previous missing or corrupt, start fresh (version =
max readable+1, ring retained under matching key; a missing previous simply
removes manual/automatic rollback as an option). Model-digest mismatch: start a fresh state for
the new model (old snapshots replaced by one fresh snapshot; no explicit reset
needed; rollback across a model change is invalid). Manual rollback loads the
previous snapshot when its schema/key/model/CRC validate and writes its contents
as a new monotonic `state_version` (previous becomes the rolled-back-from
current). **Accepted precision and automatic rollback (B2):** accepted share is
not precision. The measurable proxy from records is `accepted_precision =
rounds_kept / rounds_selected`, where selected = round with `kept` or
`backspace-undone`; its limit is a maintainer decision. The 50-entry window stores
the last 50 **decided** rounds (selected + dismissed + retyped); `win_count==50`
means the window is full, and the trigger additionally needs a configured minimum
number of selected rounds in that window (proposal: 20 selected rounds) so
dismissals alone cannot trigger or starve precision. Automatic rollback is **OFF
by default** until the maintainer rules the proxy, minimum sample and limit; when
enabled, on a full window it computes precision = window kept / window selected
and undo = window selected-undone count, triggers below the configured precision
limit or above the undo limit, prefers a valid previous snapshot, sets
`rollback_latch=1`, clears the window (`win_head=0`, `win_count=0`), and requires
a fresh full 50-round window plus minimum selected sample before another
automatic rollback (no rollback loop); one-step depth only. Reset deletes
snapshots, ring and key and returns to base; OFF returns to base without deleting
unless reset is requested.

**Data protocol and adaptive measurement (FE25).** Under the #428 data-protocol
ruling and its Correction 2: the ring and personal state are personalization
data, not ranker training or evaluation data. The existing personal key log
(Windows trace and Android captures) remains reference material for reading
failure kinds and, for now, the evaluation set whose figures are reported to the
maintainer; it is never training data and is never fed to ingest. Training uses
public data and data collected from now on. Evaluation uses the maintainer's
existing sessions where applicable and, as new data accumulates, a
time-separated later slice of the new personal data separated before
training/adaptation and never trained on (re-drawn as data accumulates); the
split is by `wt` (the field's time-split purpose). Adaptive improvement is
measured per model/state version on that later slice against OFF, the previous
version and the majority baseline: accepted precision, show rate, share shown
that would have been right, dismissal/undo cost, wrong-mode recall, correction
cost and net time to final accepted text; a regression rolls back per §5.

**Engine query interface (proposed for #456, non-blocking).** Read-only immutable
view: word weight + MRU age by 16-byte hash, prefix weight, key weight + recency
by layout digest + key code, calibration weights; absent/OFF/key-mismatched state
yields an empty view and the base model only. The engine hashes its words through
the shared HMAC helper with the key handle it received; state never contains raw
text or layout strings (only hashes/digests). No file I/O or snapshot decode on
the key path.

## 6. What #397 and #367 need, and the boundary with press records

`#397`/`#367` (2026-12-20 comments) showed existing KP26/press records cannot
identify intent: `outcome` describes keys actually received and `x/w`/`y/h` stay
inside the captured keycap. FE25 supplies labels at word/suggestion level: an accepted
correction (`oc=kept`) gives `sh` as the intended-word label; `retyped`/
`backspace-undone` give `fh` when observed; `cause` + `eu`/`ei`/`ep` + `gm` +
surface/layout give error class/position to count wrong-key-captured shapes
(neighbour, ㅂ→1, ㅠ→space) apart from omission or engine no-answer. Joining by
session `s` and `t`/`wt` with the key log and press stream gives time-to-outcome,
glance/selection latency and recovery cost; that press-stream join belongs to
#367's tools, not to the suggestion reader.

FE25 adds **no per-press fields**. Pointer count/ids, press duration, pressure,
contact size/shape and any intended-key marker belong to the press-record schema
(#367/KP26), not the suggestion record. Per-key neighbour confusion still needs a
press-level intended label or an on-device aggregation that stores no plaintext;
the suggestion record gives word-level labels and class/position counts, not
`P(recorded neighbour | intended key)`. That boundary is recorded so neither
issue creates a second home.

## 7. Verification plan (for implementation)

All tests are cheap Python/C/Kotlin units; run `tools/ci-time-budget.sh build`
before adding any ctest registration. After implementation, update the FE25
REQ-MAP implementation/verified-by cells (currently `none`).

| check | tree fact | registration |
|---|---|---|
| schema/writer bytes | C writer reproduces `tests/suggestion/vector.json`: all record cases, max-length line, HMAC vectors, ring headers/slots, both header generations, torn slot/header recovery, negative cases; Android `SuggestionRecordWriterTest` reproduces the same bytes/rejections | ctest `suggestion-record-vector` (tier-A, Python + C target); Android tier E1 |
| ring/key crash and concurrency | torn slot ignored, alternating-header recovery, stale settle never overwrites, full/overflow/gap/`ingest_seq` advancement, expired pending, two Linux processes share lock/key/ring; key missing/partial/corrupt recovery; permissions 0700/0600 | ctest `suggestion-ring-test` (tier-A) + Linux process test; Windows/Android path tests where runnable |
| reader selfcheck | `tools/suggestion-record.py --selfcheck`: every outcome including pending/mode-switched/unknown/not-chosen/not-shown, round vs candidate share/precision, overflow/expired/torn, newer-schema refusal, report/meta allowlist scan (no words, any 32-hex token, session id, path, key id) | ctest `suggestion-record-selfcheck` (tier-G) |
| opt-out/security | default build marker scan (`HUNMIN_SUGGESTION_RECORD`, `suggestion-key`, `suggestion-ring`, `HUNSUG01`) for fcitx5, IBus, TSF/Windows, Android release; flagged build with switch off creates no dir/key/ring/state/timer; secure-field suppression on all four frontends; Android `allowBackup=false` regression; reset deletes key+ring+state and returns engine to base | ctest `suggestion-optout` (tier-C) + Android unit |
| state format and owner | state byte layout/decay/eviction/calibration/window vector test in `libhunmin` (no Kotlin state writer); C-written state consumed by engine; Android/JNI engine consumption test; window ring slide/evict/full/min-selected/rollback-latch cases; bounds/eviction/reset/rollback/newer-schema/key-mismatch/corrupt-previous cases; state file confirms no raw words/layout strings | ctest `suggestion-state-selfcheck` (tier-G) + Android/JNI unit |
| semantics | multi-candidate selected/not-chosen/dismissed, selected-uncommitted stays `pending` and is not ingested/trained before the word boundary, `kept` `dt`=boundary and `sd`=selection, selection then BackSpace undo timing (`dt`/`sd`/`fh`), round waits in ingest, `shown=0/not-shown`, expiry across process restart/new session, intent-label combinations, accepted precision proxy trigger off by default/latch | covered in reader/ring/state tests |
| adaptive/time-split data protocol | reader/state selfcheck asserts split by `wt`, later slice never fed to adaptation/training, existing key log never read by ingest; real adaptive improvement measurement on later time-separated input is `[person]`/pending once data accumulates, per §5 metrics | part of `suggestion-record-selfcheck`/`suggestion-state-selfcheck`; measurement outside repo |
| budget | measure `tools/ci-time-budget.sh build` before registering; if a registration pushes the inner loop, trim cases rather than dropping coverage | manual + CI timing |

## 8. Open questions

1. **Live suggestion-rate sizing (N8; resolved by #467 §467.3, measurement remains).**
   The measured ~95 % suggestion rate makes 512 slots fill in ~6.5 min at 5,000 keys/h
   and `on=1`; §467.3 chooses ring schema 2 with 1024 slots (1.0 MiB), a 15 s
   timer, and the FE25 ingest sink/provider contract. Live producer runs still
   record suggestion rounds/hour, `on`, boundary gaps and timer firing rates for #464
   to challenge the sizing, 1 h age bound and timer if measurements differ.
2. **Show/select policy (#308).** Whether a round shows 1..8 candidates and
   whether multi-candidate settlement is per-round or per-candidate; the schema
   uses the conservative round protocol of §1.2 pending that ruling.
3. **Engine seam (#456).** Exact symbol placement for state/ingest, feature
   normalisation formulas, model version vocabulary, state schema additions
   (context bigram/trigram, key-confusion, accepted-correction, syllable pairs),
   and whether key recency stays live-on-key-path or becomes a ring record kind.
4. **Rollback metric.** The accepted-precision proxy definition, precision
   threshold (90 % is the maintainer's target, not yet a ruled trigger), undo
   limit, minimum selected sample and whether automatic rollback is enabled at
   all; the 50-entry decided-round window and 20-selected minimum are proposals.
5. **Key hardening.** Whether Windows/Android wrap `suggestion-key` with DPAPI/
   Keystore instead of relying on user-private directory ACL/app sandbox, and the
   exact config/UI wording for opt-in/reset on all four frontends.
6. **Press-level intent.** True neighbour confusion and pointer count/duration/
   contact need a press-record schema change (#367/KP26), separate from FE25.

## Design review response (2026-12-20, revision 2; superseded by revision 3 below)

All blocking items B1–B7 were accepted; no blocking disagreement remains at revision 2.

| item | change in this revision |
|---|---|
| **B1** outcomes/suppression/multi-candidate | §1.2 rewritten as an explicit state machine: `not-shown` is non-training/excluded; selection settles `kept`/`not-chosen` with `sd` and `dt`, later BackSpace rewrites to `backspace-undone` before the word boundary; `dismissed` omits `fh`; round vs candidate counts and accepted share/precision defined; selection is not the final boundary. |
| **B2** rollback metric | §5 uses accepted precision proxy `rounds_kept/rounds_selected`, not accepted share; automatic rollback is OFF by default pending a maintainer ruling on proxy/limit; 50-round window, one-step depth, latch and reset described. |
| **B3** security | §2 adds secure-field suppression on all four frontends (§2 and §7), explicit key+data co-location threat boundary, cross-log `s`+`t` correlation and full residual-leakage list, atomic key creation/reset/permissions/uninstall/zeroize/constant-time, `wt` wall-clock expiry basis with clock-jump clamp, and lock-failure diagnostic counted per process rather than in the locked header. |
| **B4** shared session/locking | §4 adds `frontends/common/session/` shared C session/clock independent of `HUNMIN_TRACE` with exact 20-char `started` (Android `TraceSession` parity, same-second limitation named); §3 adds one `suggestion.lock` covering key/ring/state, Windows `LockFileEx`, shared reader lock, stale-settle rules and durable write ordering/fsync. |
| **B5** state format/owner | §5 makes `libhunmin` the single state owner (no Kotlin state logic, JNI/engine callback seam), gives exact fixed-byte layout/offsets/CRC, signed int32 Q16.16 weights, u64 `last_seq`, global decay model and calibration index mapping, eviction/MRU/key order, live key recency persistence/reset/OFF/secure behaviour, invalid-state/model/key cases, and defers extra model tables explicitly to #456 under a state schema bump. |
| **B6** schema/format completeness | §1.1/§1.3 pin canonical charset/round-trip validation, CRC-32/IEEE exact coverage, all enum/consistency rules, cause precedence, `ed` semantics, error-unit rules, feature scales/sentinels, HMAC message/domains/truncation/key-id/layout/model/key hashes; §3 gives the byte-level ring header/slot table, slot framing/padding, header recovery and stale-settle validation; §5 gives state byte layout; the fixture includes positive/negative/HMAC/ring/header-recovery vectors. |
| **B7** ring capacity | §3 resizes to 512 slots × 1024 bytes (512.25 KiB ring) and recomputes capacity by candidate record at `on=8` (~14.8 min continuous, ~7 min at 2× burst, ~118 min at `on=1`), states the 1-candidate conservative default, and fully specifies full/overwrite/gap/`ingest_seq`/pending-walk/stale-settle behaviour. |
| **N1–N8** | `lat` start/end and µs/uint64 saturation (§1.3), u64 `t`/`dt`/`sd`/`sid` sums, state size updated for u64 seq (~1.01 MiB total), `kh` rare-key identity and per-record `ki` key-id added, exact 20-char `started` with collision note, reader allowlist and provenance source/method/exclusions/limits plus count-only/press-tool split, Windows/Android/TSF opt-out and permission tests, ingest error/exception isolation and off-key-path state loading, and concrete suggestion-rate measurement items in §8. |


## Design review response (2026-12-20, revision 3)

All three remaining blocking items and the FE25 data-protocol gap were accepted;
no blocking disagreement remains.

| item | change in revision 3 |
|---|---|
| **B1** selected-uncommitted / ingest triggers | §1.2 now leaves a selected candidate `pending` with `sd` set (selected-uncommitted) until the word boundary; `kept` is written only at the boundary with `dt = suggestion→word boundary` and `sd = suggestion→selection`; BackSpace/mode-switch/secure/unknown transitions act on the `pending` record. `not-chosen` is settled at selection, but §3 ingest consumes a round only when every member is final, so the selected-uncommitted round cannot be ingested or trained early and undo cannot go stale. §3 restores the explicit eight-trigger ingest list (word commit/space, focus change, window close, mode switch, selection of earlier settled rounds, secure-field entry, session end, 60 s timer; TSF boundary-only, OFF/secure suppress timer). `not-chosen`/`backspace-undone` stale-settle transitions updated. |
| **B5** sliding window | §5 replaces the aggregate `win_*` counters with a fixed 50-entry window table at offset 265,216 (50 × 8 bytes, outcome code per decided round) plus `win_head`/`win_count`; one entry per decided `sid` round, update/overwrite/eviction rules defined, state size updated to 265,616 bytes (~1.01 MiB total with ring). Rollback trigger now reconciles the window wording: 50 decided rounds, minimum 20 selected rounds (proposal), precision = kept/selected and undo count scanned from the window; rollback clears the window/latch. |
| **B6** key_id contradiction and clarifications | §3 ring header offset 52 now defines `key_id` as the first 8 bytes of HMAC `suggestion1:key-id`, identical to record `ki` hex and state header offset 48; fixture requires all three to agree. `gm` is allowed on completion records too (no forced zero); `mr` outside the 500-word window is canonically bit-clear + `4294967295` (no larger-age representation); key-code namespace defined per `lay` (physical: low 16 bits of `hunmin_key_event.base` for text keys; onscreen: 0-based keycap index in keypad model order). |
| **FE25 data protocol / time split** | §5 restores the data-protocol and Correction 2 statement: ring/state are personalization data, not training/evaluation data; existing key log is reference/evaluation only, never training and never read by ingest; training on public/new data; evaluation on a `wt`-separated later slice never trained on; adaptive improvement measured per version against OFF/previous/majority with the named metrics and rollback; §7 adds an adaptive/time-split verification row. |
| **Non-blocking notes** | Windows `MoveFileEx` replace only after lock confirms no valid key; canonical ISO/µs→ms floor conversion stated and key-log `t` stays ms; append slot-before-header crash loss bounded to the last uncommitted suggestion; all records older than 1 h (pending or final) expire and are never ingested; backward-clock expression uses `effective_now = max(last_wall_ms, current_wall_ms)`; IBus password marker noted for exact-constant verification; ingest/semantics/state test rows updated for selected-uncommitted, round wait, window and time split. |

## Issue #467 interface extensions (schema, lifecycle, ring and ingest)

Status: **design for #467 (shared FE24/FE25 interface gaps), 2026-12-20; no code,
no requirement text and no ruling is changed here.** It is written against the
merged record code (#428) and core (#456) at merge base `a024b80`; the core
candidate-model contract (typed-word/key-count accessors, margin/max, shared
display options) lives in `docs/DESIGN-CANDIDATE-MODEL.md` §11. Where §1.2, §1.3,
§3, §4 or §5 conflicts with this section, this section governs; the earlier
review-response tables remain as history.

### 467.1 FE25 schema extension: `insertion`, end position, `gm`, suppressed-valid, NF

**Cause enum (`cause`) and calibration index.** Add one live typo cause,
`insertion` (an extra typed key was deleted to reach the candidate), appended
**last** in the enum order so the existing ten cause indices do not move:

| index | cause word |
|---:|---|
| 0 | `none` |
| 1 | `physical-neighbour` |
| 2 | `transposition-rollover` |
| 3 | `rare-key-recall` |
| 4 | `omission` |
| 5 | `doubling` |
| 6 | `onscreen-neighbour` |
| 7 | `digit-in-word` |
| 8 | `space-in-word` |
| 9 | `unknown` |
| 10 | `insertion` |

`insertion` is a known typo cause: `ok=typo`, `eu=key` (like the other key-unit
causes), `ei` = 0-based index of the removed/extra typed key in `T` (`0 <= ei <
ew`; an extra typed key always exists), `ew` = typed key count, `ed` 1–2 (live
radius 1 emits `ed=1`), `ep` derived by the normal rule. It never uses
`eu=syllable` or `eu=none`. Cause precedence and `ed` wording stay as §1.3.

**State calibration index implication.** The fixed 64-entry calibration table
(offset 264,448, 265,616-byte state schema 1) must not reinterpret existing
snapshots. Keep the old index for causes 0..9 unchanged
(`surface*20 + kind*10 + cause`, covering slots 0..39) and map the new cause 10
to the formerly unused tail: `index = 40 + surface*2 + kind` (40 physical
completion, 41 physical typo, 42 onscreen completion, 43 onscreen typo). Slots
44..63 remain zero. Thus state schema stays 1, no snapshot migration is needed,
old snapshots decode with the same meaning, `suggestion_state_calibration(st, surface,
kind, cause, ...)` keeps 0..9 and accepts 10 for insertion (with the mapping
above), and `cause_index` maps `insertion` to 10. Tests pin: old snapshot bytes
decode and query unchanged; an ingested `insertion` record increments only slot
41 (physical typo) or 43 (onscreen typo); slots 40/42 and 44..63 stay zero; a
valid `insertion` record always has `ok=typo`, so slots 40/42 (completion+insertion)
are structurally unreachable for valid records but the formula keeps the mapping
uniform; old indices 0..39 are not written by insertion.

**End-of-word omission/doubling position (`ei == ew`).** The engine's live
`candidate_first_error` for an omitted intended key is the insertion point
0..`len(T)`, and the doubling variant (an omitted intended key identical to a
neighbouring key) has the same insertion-point range. With `ew = typed key count`
(`candidate_typed_key_count`, DESIGN-CANDIDATE-MODEL §11.1), an omitted final key
has `ei == ew`, which the merged `ei < ew` rule rejected. New precise rule:

- `cause=omission` and `cause=doubling` with `eu=key` may have `ei == ew`, meaning
  the missing/duplicated key belongs after the last typed key (no key index
  exists; `ew` stays the typed key count, not the intended length).
- `ep` derivation becomes: `ei == 0` ⇒ `start`; else `ei >= ew - 1` and `ei > 0`
  ⇒ `late`; otherwise `middle`. So `ei == ew` (and `ei == ew-1`) is `late`; `ew=1`
  and `ei=1` is `late`; one unit with `ei=0` is `start`.
- All other causes (including `unknown` with `eu=key`, `substitution`,
  `transposition-rollover`, `rare-key-recall`, `onscreen-neighbour`,
  `digit-in-word`, `insertion`) keep `0 <= ei < ew`. `ei > ew` is rejected for
  every cause.
- **Sentinel bound (`ei` collision with `255`):** `ei` is a uint8 with sentinel
  `255` **iff** `eu=none`; it is never a key position. Therefore for `eu!=none`:
  `0 <= ei <= min(ew, 254)`, and `ei == ew` is allowed only for
  `omission`/`doubling` and only when `ew <= 254`; `ei=255` with `eu!=none` is
  explicitly rejected by C/Python/Kotlin validators even when `ew=255`. `ew`
  remains uint8 0..255 but live suggestions have `ew<=64` (`candidate_max_word_keys`);
  a generic producer with `ew=255` and an end-position omission that would need
  `ei=255` has no representable key position and must use the canonical
  `cause=unknown, eu=none` fallback (or omit the record), never emit `ei=255` with
  `eu=key`. Add negative vector `omission-ei-255` (`eu=key, ei=255, ew=255,
  cause=omission`) and test rejection in C/Python/Kotlin.
- C (`suggestion_schema.c`), Python (`tools/suggestion_schema.py`), Kotlin
  (`SuggestionRecordWriter.kt`), reader validation, and fixtures implement the same
  branch. No engine `first_error` contract change is needed; `candidate_first_error`
  keeps 0..len(T). Engine→record cause spelling is mapped by the frontend/glue:
  `substitution`→`physical-neighbour`/`onscreen-neighbour`, `transposition`→
  `transposition-rollover`, `rare_key_recall`→`rare-key-recall`, `omission`,
  `doubling`, `insertion` own spellings, unknown/empty→`unknown`.

**Guard field `gm` (resolves docs-vs-writer mismatch).** The FE25 record field is
the mapped record mask, not the engine guard value:

- FE25 `gm` accepts only `0x0001` (distance-0-first applied) and `0x0002`
  (suppress-when-valid applied); other bits rejected (`GM_BITS = 0x0003` in C and
  Python, same in Kotlin/fixture).
- Engine values are a different namespace: `HUNMIN_CANDIDATE_GUARD_DIST0_FIRST_ACTIVE
  = 1`, `DIST0_FIRST_ENTRY = 2`, `SUPPRESS_VALID_ACTIVE = 4`.
- Mapping for an suggested row: `gm = 0; if ((candidate_guard(i) & 2) ||
  (candidate_list_guard(l) & 1)) gm |= 0x0001; if (candidate_list_guard(l) & 4)
  gm |= 0x0002;`. Never OR/copy raw engine bits (bit 4 would fail validation).
  With the current engine, list bit 1 marks all suggested rows of a guarded round
  with `0x0001`; `0x0002` can appear on a row only if a producer marks
  suppress-valid on an suggested candidate (the current suppress-valid refresh is
  empty and writes no row, below). Completion and typo rows both allow `gm`.
- `docs/DESIGN-CANDIDATE-MODEL.md` §2.2/§6.2 is corrected to this mapping. The
  existing fixture already has positive `gm=0/1/2/3` rows and the
  `unknown-gm-bit` (`gm=4`) negative; keep those rows and add producer-mapping
  tests in C/Python/Kotlin (engine bits 1/2/4 → record 0/1/2/3, never raw bit 4)
  rather than duplicating fixture cases.

**Suppressed-valid list-level event (resolves core promise vs writer).** Schema 1
has one row shape per shown candidate and requires `ok`, `cause`/`eu`/`ei`/`ep`/
`ew`/`ed`, `sh`, `rk`, `on`, `shown=1`; a list-level suppressed event with no
suggested candidate cannot be encoded, and the merged writer has no entry point for
one. Resolution: **schema 1 records nothing for a suppressed-valid empty list.**
When `refresh` returns 0 with `SUPPRESS_VALID_ACTIVE` set, the frontend hides its
surface and writes no row; it may keep a process-local diagnostic count
(`refresh==0 && (list_guard & 4)`) reported beside, not inside, the ring report,
for coverage. The earlier promise in DESIGN-CANDIDATE-MODEL §6.2 of a list-level
row carrying guard bit 4 is withdrawn (bit 4 is not a valid `gm` value). `gm`
bit `0x0002` remains accepted for a future row-level/future-schema use; logging
suppressed-valid events in the record would need a schema revision (new shape or
`oc`/row kind) with fixture/C/Kotlin/reader updates and is not part of #467.

**Canonical hash normal form `NF` and its implementation home.** The merged
design said "exact UTF-8 of the engine's string with no normalisation" while the
fixture words are precomposed and engine `candidate_text`/`typed_word`/layer text
is NFD conjoining jamo. Pin one normal form for all four word hash payloads
(`sh`, `th`, `ph`, `fh`) and one implementation home:

- `NF(s)` applies modern-jamo composition: complete modern L+V(+T) conjoining
  jamo become precomposed Hangul syllables (NFC for Hangul); incomplete trailing
  L/V jamo, archaic jamo, compatibility jamo, fillers, non-Hangul and malformed
  bytes are copied unchanged; no case folding; `NF(NFC) = NFC`; `NF` is
  idempotent; output is never longer than input with modern jamo, so
  `cap = strlen(in)+1` always fits. `NF` never decomposes; it only composes modern
  jamo.
- **Single C home:** `frontends/common/suggestion/suggestion_nf.h` / `suggestion_nf.c` provides
  `int suggestion_nf(const char *in, char *out, size_t cap);` (same return contract as
  `hunmin_text_precompose`: output bytes or -1 if cap too small/NULL) with the
  exact rules above. It lives in the shared suggestion module, is not a public ABI
  symbol, and is added to **every** target that compiles `suggestion_schema.c` or
  `suggestion.c`: shipped fcitx5/IBus/TSF suggestion builds, `suggestion-record-vector-test`,
  `suggestion-ring-test`, `suggestion-hook-test`, fcitx5/IBus/TSF test targets. Suggestion test
  targets therefore need no link to `libhunmin`/`normalize.c`; the C writer calls
  `suggestion_nf` exactly once per payload and never calls `hunmin_text_precompose`
  directly (no double normalization).
- **Pin against core:** `hunmin_text_precompose` (in `libhunmin/src/normalize.c`)
  stays unchanged as the core composition helper. The fixture's `nf_vectors`
  list (input NFD, input NFC, expected NF bytes, plus incomplete/non-Hangul)
  is asserted by `suggestion-record-vector` against `suggestion_nf` and by
  `candidate-model-test` against `hunmin_text_precompose`, so the two
  implementations cannot drift.
- **Kotlin mirror:** `SuggestionRecordWriter` carries one private `nf(s)` function in
  the suggestionRecord source set implementing the same rules; `SuggestionRecordWriterTest`
  reproduces the same `nf_vectors`. Frontends never normalize: they pass the
  accessor's NFD string or their owned snapshot unchanged.
- **Single NF application point:** `suggestion_nf` is called **inside** the record
  builder (`hunmin_suggestion_make_record` for `suggested_word`/`typed_word`/`prev_word`/
  `final_word`; Kotlin `buildRecord`) and **inside** the outcome settling
  functions (`suggestion_ring_settle` and `hunmin_suggestion_session_round_boundary` before
  both the prefix-domain comparison and the word-domain `fh`; Kotlin
  `settle`/`roundBoundary` and all `_at`/timestamped variants). Callers always
  pass raw UTF-8 strings; `suggestion_hash_word`/`suggestion_hash_prefix`/`hunmin_suggestion_hash`
  and the Kotlin `hashWord`/`hashPrefix` primitives remain raw and **never**
  normalize. Direct tests of `suggestion_ring_settle` and Kotlin `settle` therefore
  get exactly one `NF`, and a frontend must not pre-normalize. Compute
  `payload = NF(raw_utf8)` before HMAC `label || 0x00 || payload` for the domains
  `suggestion1:word` (`sh`, `ph`, `fh`) and `suggestion1:prefix` (`th`); in the
  `settle`/`retyped` same-word check, both `th` and the comparison of `final_word`
  use the prefix domain with `NF` (§467.2). `suggestion_hash_key/layout/model` are
  unchanged.
- **Raw HMAC vectors unchanged:** `hmac_vectors`/`hmac_raw_vectors` in the
  fixture continue to exercise the raw HMAC primitive on exactly their payload
  bytes with no `NF`; only record-building and outcome word hashing apply `NF`.
  Keep their expected tags byte-identical.
- Existing fixture words are already NFC and are fixed points of `NF`, so all
  existing positive canonical lines, CRCs and HMAC vectors stay byte-identical.
  Add fixture `nf_vectors` plus an NFD/NFC record case asserting equal
  `sh`/`th`/`fh` tokens and canonical line as the NFC case, an incomplete
  trailing jamo (kept unchanged), a mixed non-Hangul/incomplete case and a
  malformed-byte case (copied byte-for-byte); C, Kotlin and Python tests
  reproduce them. This also makes `th` comparison in
  `round_boundary`/`settle` correct when typed and final words are presented in
  different forms.

**Compatibility and migration.**

- **Record version stays `v = 1`.** The field set, order, types and canonical
  bytes are unchanged; the extension adds one enum value and relaxes one
  position bound. New readers accept all old records unchanged (old cases are a
  strict subset). Old readers fail closed on a new record (unknown `cause` or
  `ep` mismatch rejected by their validator; no silent misread), and the ring
  schema bump (§467.3) prevents an old reader from opening a new ring at all
  (newer-schema refusal leaves it untouched). No field is renamed or reindexed;
  no dual-version reader is needed. A maintainer may prefer an explicit record
  version bump later; that would require accepting v1/v2 in readers and a fixture
  migration, and is not needed for this additive extension.
- **Calibration state:** schema 1 unchanged, old snapshots valid unchanged (see
  above); no state file migration or state schema bump.
- **Ring:** schema 2 in §467.3; old schema-1 ring is dropped/counted by the
  writer (one-time bounded loss) and still readable by the reader tool; old
  reader refuses schema 2 as newer.
- **Fixture (`tests/suggestion/vector.json`):** existing 38 positive cases stay
  byte-identical. The existing negative `ei-not-less-ew` (cause `omission`,
  `eu=key, ei=2, ew=2, ep=late`) becomes a valid end-of-word omission under the
  new rule; replace that negative with `ei-beyond-ew` (`omission`, `ei=3`, `ew=2`,
  `ep=late` — beyond `ew`, not merely equal) and `substitution-at-ew`
  (`physical-neighbour`, `ei=2`, `ew=2`, rejected); remove the duplicate
  "omission ei=3, ew=2 ep mismatch" wording (covered by `ei-beyond-ew`). Add
  positives: `typo-insertion-key-middle` (`cause=insertion`, `eu=key`, `ei=1`,
  `ew=3`, `ep=middle`, `ed=1`), `typo-omission-key-end` (`ei=2`, `ew=2`,
  `ep=late`), `typo-doubling-key-end` (`ei=2`, `ew=2`, `ep=late`). Add negatives:
  insertion with `eu=syllable`, insertion with `eu=none`, `ei=ew` for
  `physical-neighbour`, and `omission-ei-255` (`eu=key, ei=255, ew=255`).
  Existing `gm=0/1/2/3` positives and `unknown-gm-bit` (`gm=4`) stay as they are
  (no duplicate gm rows). Add `nf_vectors` (NFD/NFC pair, incomplete jamo,
  non-Hangul) and a normalized NFD record case. Regenerate `ring_cases` for
  schema 2 and add a legacy schema-1 ring image case; update the newer-schema
  fixture from schema 2 to schema 3 in C/Kotlin/Python tests.
- **Implementation change list:** `frontends/common/suggestion/suggestion_schema.c/.h`
  (`CAUSE_VALUES`, known-cause/unit/position validation, `derived_ep`, sentinel
  `eu!=none => ei<=254`, `gm` docs), new `frontends/common/suggestion/suggestion_nf.{h,c}`
  added to the CMake source lists of all suggestion targets, `tools/suggestion_schema.py`
  (`ENUMS`, `KNOWN_TYPO_CAUSES`, `CAUSE_INDEX`, `_derived_ep`, validator,
  `GM_BITS` unchanged, NF reference), `tools/suggestion-record.py` (uses schema
  constants; `by_cause` and selfcheck accept `insertion`, end omission; no
  schema reimplementation), Kotlin `SuggestionRecordWriter.kt` (`ENUMS`,
  `KNOWN_TYPO_CAUSES`, `derivedEp`, validation, sentinel check, NF function) and
  `SuggestionRecordWriterTest.kt`, `libhunmin/tests/suggestion-record-vector.c`,
  `tests/suggestion/vector.json`, `libhunmin/src/suggestion_state.c` (cause_index,
  calibration mapping), `libhunmin/tests/suggestion-state-test.c`, docs/tables in
  §1.3/§5/§467.1. Add a schema-constant parity check (Python parses/compares
  cause order, `GM_BITS`, and ring schema/slot constants from `suggestion_schema.c`
  and Kotlin `SuggestionRecordWriter.kt` against `tools/suggestion_schema.py`, beyond the
  existing field-order parser).

### 467.2 Selected-pending lifecycle and outcome contract

The merged writer's automatic settlement and the frontend designs disagreed on
what focus loss, session end and delivery refusal do to a selected-uncommitted
record. The contract is event-based and identical for the C session
(`frontends/common/suggestion/suggestion.c`) and Kotlin `SuggestionRecordWriter`:

| event | selected-uncommitted pending | unselected pending |
|---|---|---|
| word boundary reached with delivery/commit (word commit/space, focus flush that delivers the word, immediate candidate commit where the frontend defines that commit as the boundary) — `round_boundary(observed_final_word)` | `kept`, `dt=suggestion→boundary`, `sd` preserved | `dismissed` if observed final word hashes equal to `th`, else `retyped` with `fh` (requires observed final word; hash uses NF) |
| newer suggestion round written without explicit settle (writer fallback `round_boundary(NULL)`) | **`unknown`** with `sd` preserved — automatic fallback is not an asserted boundary; `kept` requires an explicit boundary call | `unknown` (not `dismissed`) |
| explicit `round_boundary(NULL)` with an unselected round | `kept` | `unknown` |
| focus loss / document change with word delivered or observed final word | `kept` only via explicit `round_boundary(observed)` after accepted delivery/boundary; otherwise `unknown` with `sd` preserved | `dismissed`/`retyped` from observed final word; `unknown` if unobserved |
| session end / process shutdown (`session_end`/`shutdown`) | **`unknown`**, `sd` preserved — session end is not a word boundary | `unknown` |
| entering a secure field (hook) | `unknown`, `sd` preserved, then suppress | `unknown`, then suppress |
| delivery refusal / absent document span / host rejected candidate text | **`unknown`** via explicit `hunmin_suggestion_settle(seq, UNKNOWN, dt, sd, NULL)` with `sd` preserved; never `round_boundary`, never `kept` | `unknown` via explicit settle or round boundary |
| language/mode switch | `mode-switched`, `sd` preserved | `mode-switched` |
| Backspace removing/reverting a selected-uncommitted candidate before boundary | `backspace-undone`, `sd` preserved, optional `fh` | not applicable |
| stale/already-final/ingested seq | no write; return stale (1); never overwrite | same |

**API semantics and merged-code corrections.**

- `hunmin_suggestion_select(s, seq, sd_ms)` records the selection (`sd` in the slot),
  keeps the selected member `pending`, and settles the round's other shown members
  `not-chosen` at selection time. A stale/out-of-range/not-shown seq returns
  stale without writing.
- `hunmin_suggestion_settle(s, seq, outcome, dt_ms, sd_ms, final_word)` is the explicit
  per-record settlement API. It settles only a `pending` slot (`seq > ingest_seq`
  and matching slot/key); returns 0 on success, 1 stale (nothing written), -1
  invalid transition/encode error, -2 lock skipped (diagnostic counted). Allowed
  transitions: selected-uncommitted (`has_sd`) → `kept`, `backspace-undone`,
  `mode-switched`, `unknown`; unselected → `dismissed`, `retyped`, `not-chosen`,
  `mode-switched`, `unknown`. `sd_ms == UINT64_MAX` preserves the stored `sd` for
  `kept`/`backspace-undone`/`mode-switched`/`unknown` on a selected record; a
  non-sentinel replaces it. `retyped` requires a non-NULL `final_word` whose
  **prefix-domain** hash differs from `th` (same word → rejected; use `dismissed`
  only after comparing observed word to `th`, normally via `round_boundary`).
  `backspace-undone` hashes optional final word with NF into `fh`. A final record
  is never rewritten.
- **Domain-correct `retyped` same-word check (C and Kotlin).** `th` is
  `HMAC(key, "suggestion1:prefix\0" || NF(typed_word))`; `fh` is
  `HMAC(key, "suggestion1:word\0" || NF(final_word))`. Comparing a word-domain `fh`
  to a prefix-domain `th` is always unequal and is the merged bug in
  `suggestion_ring_settle` (C stores word-domain `fh`, then `strcmp(rec.fh, rec.th)`)
  and Kotlin `settle` (`hashWord(finalWord) == rec.th`); `suggestion_validate_record`'s
  `fh == th` string test is likewise not a semantic same-word check (the existing
  `retyped-fh-equals-th` negative may stay as a canonical sanity rejection, but it
  must not be relied on). Define one check used by both `round_boundary` and
  explicit `settle(RETYPED)` in C and Kotlin: compute
  `prefix_hash = suggestion_hash_prefix(key, NF(final_word))` and reject `RETYPED`
  (return -1, write nothing) when `prefix_hash == rec.th`; otherwise store
  `fh = suggestion_hash_word(key, NF(final_word))` (word domain). `round_boundary`
  does the same comparison and maps equal → `dismissed`, unequal → `retyped`.
  Add direct negative tests in both writers: `settle(seq, RETYPED, ..., final_word
  == suggested typed word)` is rejected and the slot remains pending/unchanged;
  `round_boundary(same_word)` writes `dismissed` with no `fh`.
- `hunmin_suggestion_session_round_boundary(s, final_word_utf8)` is the word-boundary
  helper: selected-uncommitted → `kept` (sd preserved, dt now); unselected with
  non-NULL `final_word_utf8` → `dismissed` if `suggestion_hash_prefix(key,
  NF(final_word))` equals `th`, else `retyped` with word-domain `fh`; with NULL →
  **`unknown`**. Fix the `suggestion.h` comment that says NULL treats unobserved edits
  as dismissed; NULL yields `unknown`, and frontends pass the observed final word
  (including `""` for a word emptied by Backspace) explicitly before writing a new
  round so outcomes are classified.
  **Automatic fallback in `hunmin_suggestion_write`/Kotlin `write`:** when a new
  `sid` arrives while an old round is still pending, the implicit
  `round_boundary(NULL)` must settle selected-uncommitted as **`unknown`** with
  `sd` preserved (not `kept`) and unselected as `unknown`; only an explicit
  frontend `round_boundary`/`settle` asserts a reached boundary and can write
  `kept`. Both C and Kotlin writers implement the same fallback table.
- **`session_end` / shutdown must change to `unknown` for selected-uncommitted**
  in both C (`hunmin_suggestion_session_end`, used by `hunmin_suggestion_frontend_shutdown`)
  and Kotlin (`SuggestionRecordWriter.shutdown()`): both currently settle selected as
  `kept`, contradicting the lifecycle table and mislabelling undelivered/aborted
  selections as accepted. Preserve `sd`; unselected remains `unknown`. With a
  sink, session end then ingests; without a sink, final records stay in the ring
  for the next process/reader.
- **Focus loss (FE23):** the frontend copies the observed final word via
  `candidate_typed_word_copy` into a caller-owned buffer before the layer/reset
  clears it (DESIGN-CANDIDATE-MODEL §11.1), settles through
  `round_boundary(observed_copy)` if a word boundary was reached (delivery
  accepted), or calls explicit `settle(..., unknown, ...)` per pending seq if the
  word was abandoned/unobserved, then resets. It must not retain the borrowed
  `typed_word` pointer across reset or call `round_boundary` after a secure-field
  hook already settled pending to `unknown`.
- **Delivery refusal:** the frontend reports refusal from its delivery path
  (including empty-remainder delivery that still clears preedit, and interim
  posted drains); it settles the selected record `unknown` with `sd` preserved
  via `hunmin_suggestion_settle` before clearing the round. `kept` is written only
  after the delivery/host acceptance is observed. A `candidate_choose` returning 0
  (stale) is not a selection; close/dismiss the presentation and settle the
  previous pending round by the normal observed-word rule.
- **Backspace-undone reachability:** `backspace-undone` is reachable only on a
  frontend that leaves a selected candidate **uncommitted/composing** across
  further keys and observes Backspace revert/remove it before the word boundary;
  the writer keeps and tests that transition (selected pending -> backspace-undone,
  never from a final `kept`). The three planned frontends commit the chosen
  candidate at selection time (Linux/Android immediate commit; TSF replaces the
  span at selection), so they never leave a selected-uncommitted record and do
  not emit `backspace-undone`; a Backspace after that commit is an ordinary edit
  of committed text (new event/round if a suggestion follows). Frontend designs must
  state this reachability explicitly and test the chosen outcome path.
- **Backspace edits and empty word:** an FE18 Backspace makes the candidate key
  log unreliable (`refresh` abstains) and an unselected pending round settles with
  the observed post-edit word (including `""` when the word was emptied). When
  Backspace empties the **whole** composing word, the layer clears the whole layer
  word state (DESIGN-CANDIDATE-MODEL §11.1/§11.3: `word_clear`, raw `keys_clear`,
  `keys_unreliable=false`, `pending_restore=false`, judged reset, candidate
  prefix/nwkeys/keys_bad) so the next fresh word has normal readings and candidate
  suggestions in word and empty-prefix syllable modes; `typed_key_count` is 0 on either
  `keys_bad` or `keys_unreliable`. Test delete-all → new-word typo correction and
  a valid FE25 record in both modes.

**Timestamped shared-writer API and FIFO/round-handle contract (#463 prerequisite).**
The merged C and Kotlin writers derive event times internally with
`hunmin_session_now_ms()`/`nowMs()`, which is wrong when a frontend queues a
writer command behind file I/O on an executor (the command runs later than the
event). Every derived time must come from a service-captured **shared-session
monotonic microsecond** timestamp (`event_us`/`suggestion_us` in the coordinate returned
by `hunmin_session_now_us()` or Android `TraceSession.nowUs()`, i.e. already
relative to the session origin) and the suggestion's UTC wall ms; the writer never calls
a clock inside a timestamped method. Add these methods/fields (existing signatures
stay as wrappers that capture one now/wall at entry and delegate):

C (`frontends/common/suggestion/suggestion.h`; internal writer surface, no engine ABI change):
```c
typedef struct hunmin_suggestion_write_result {
    int rc;                 /* 0 ok, 1 stale/newer, -1 error, -2 lock skipped */
    uint64_t seq;           /* assigned seq when rc==0, else 0 */
    uint64_t epoch;         /* session epoch at write */
} hunmin_suggestion_write_result;

int hunmin_suggestion_write_at(hunmin_suggestion_session *s, const hunmin_suggestion_input *in,
                          uint64_t suggestion_us, uint64_t wall_ms,
                          hunmin_suggestion_write_result *out);
int hunmin_suggestion_select_at(hunmin_suggestion_session *s, uint64_t seq,
                           uint64_t sd_ms, uint64_t event_us);
int hunmin_suggestion_session_round_boundary_at(hunmin_suggestion_session *s,
                           const char *final_word_utf8, uint64_t event_us);
int hunmin_suggestion_session_end_at(hunmin_suggestion_session *s,
                           const hunmin_suggestion_engine_sink *sink, uint64_t event_us);
int hunmin_suggestion_session_enter_secure_at(hunmin_suggestion_session *s,
                           const hunmin_suggestion_engine_sink *sink, uint64_t event_us);
int hunmin_suggestion_session_set_enabled_at(hunmin_suggestion_session *s, int enabled,
                           uint64_t event_us);
int hunmin_suggestion_session_reset_at(hunmin_suggestion_session *s, uint64_t event_us);
uint64_t hunmin_suggestion_session_epoch(const hunmin_suggestion_session *s);
```
`hunmin_suggestion_settle` is already explicit (`dt_ms`, `sd_ms`, `final_word`) and is
unchanged. C `write_at` sets `t = floor(suggestion_us/1000)`, `wt = wall_ms`, ignores
`in->t`/`in->wt`, stores `suggestion_us` in the in-memory pending entry for each written
record, and returns the assigned `seq` plus current `epoch`; the legacy
`hunmin_suggestion_write` keeps `in->t`/`in->wt` and records `suggestion_us = t*1000`
(millisecond fallback). **Implicit new-round boundary time:** when `write_at`
(Kotlin `write(input, suggestionUs, wallMs)`) sees a new `sid` while a previous round
is still pending, its automatic boundary fallback (selected/unselected -> `unknown`
with `sd` preserved, §467.2) computes the previous round's `dt` from the **new
suggestion's explicit `suggestion_us`** minus the previous pending entry's stored `suggestion_us`
(or its `t*1000` fallback), never from a clock; the previous round's own ignored
fields are not used for timing. `select_at`: if `sd_ms == UINT64_MAX`, derive
`sd = floor((event_us - suggestion_us)/1000)` from the pending record's stored
`suggestion_us`; otherwise use the supplied `sd_ms`; settle other `not-chosen` members
with `dt = floor((event_us - suggestion_us)/1000)` each. `round_boundary_at` derives
`dt` for every pending member at `event_us`; `end_at`/`enter_secure_at`/
`set_enabled_at` derive `unknown` settlement `dt` at `event_us`
(`set_enabled_at(0)` first settles all still-pending records `unknown` preserving
`sd`, then stops writes/zeroizes in-memory key/pending, keeps files, increments
epoch). `reset_at` executes under the lock after prior calls, deletes
key/ring/state files, clears pending/key, zeroizes, increments epoch (returns 0/-1).
If a pending record has no in-memory `suggestion_us` (legacy-path write or recovery),
fallback is `suggestion_us = stored_t*1000` (1 ms precision, deterministic, no clock
call); a timestamp earlier than `suggestion_us` clamps `dt`/`sd` to 0.

Kotlin (`frontends/android/app/src/suggestionRecord/java/org/hunmin/ime/SuggestionRecordWriter.kt`):
```kotlin
data class WriteResult(val seq: ULong, val ok: Boolean, val status: Int = 0,
                       val epoch: ULong = 0uL)
fun write(input: SuggestionInput, suggestionUs: ULong, wallMs: ULong): WriteResult
fun select(seq: ULong, sdMs: ULong?, eventUs: ULong): Int
fun roundBoundary(finalWord: String?, eventUs: ULong): Int
fun setSecureField(value: Boolean, eventUs: ULong)
fun setEnabled(value: Boolean, eventUs: ULong)
fun shutdown(eventUs: ULong)
fun reset(eventUs: ULong): Boolean
val epoch: ULong
```
Kotlin `write` computes `t = floor(suggestionUs/1000)`, sets `wt = wallMs`, stores
`suggestionUs` with pending suggestions, returns seq/status/epoch; `select` with `sdMs ==
null` derives `sd` from `eventUs` and stored `suggestionUs` (non-null uses that value),
others `dt` from `eventUs`; `roundBoundary`/`setSecureField`/`setEnabled`/
`shutdown` derive `dt` at `eventUs`; `setEnabled(false, eventUs)` settles pending
unknown preserving `sd`, clears pending/key cache, keeps files and increments
epoch; `reset(eventUs)` deletes key/ring/state, clears pending/key, increments
epoch. Legacy `write(input)`, `select(seq, sdMs)`, `roundBoundary(finalWord)`,
`setSecureField(value)`, `shutdown()`, `reset()` remain wrappers capturing one
`TraceSession.nowUs()`/wall value at entry and delegating. `settle` is unchanged
(explicit `dtMs`). `ingest` is unchanged: wall-clock expiry uses the current UTC
wall at call; the FIFO command's `eventUs` is for ordering only (deterministic
tests inject the wall/header as before).

**FIFO/round-handle/epoch contract (Android integration; shared writer side).**
The shared writer does not own a thread; each call is atomic under `suggestion.lock`,
and the executor's FIFO ordering gives the event order. Android's service owns one
single-thread executor and a synchronous `RoundHandle(sid, suggestionUs, epoch)`
returned before any I/O: `suggestionRound` enqueues one `WriteRound(handle, shown
entries)` command that calls `writer.write(input, suggestionUs, wallMs)` once per
shown candidate in `rk` order and stores the returned seqs on the handle (if any
write fails/returns no seq, later commands for that handle are no-ops with a
diagnostic). All subsequent commands (`select`/tap, `roundBoundary`,
`modeSwitched` via explicit `settle(summary dt)`, `secureField`, `finishInput`,
`setEnabled`, `ingest`, `timerTick`, `reset`, `shutdown`) are immutable FIFO
commands carrying the handle/`eventUs`; they resolve to the handle's seqs when
they run, so a tap queued immediately behind or before its `WriteRound` completes
in FIFO order and settles `kept` with `dt=sd=suggestion→tap` even if the executor is
delayed.

**Epoch source and synchronous advancement.** The authoritative order epoch is
the frontend integration's **service-local** `service_epoch` (uint64; initialized
to **1** when the integration/executor is created; 0 never used). It is read and
updated on the service thread in the same lock/order as enqueue: reset/setEnabled
requests update it synchronously before returning, so every subsequently created
`RoundHandle` and every FIFO command is stamped with the current service epoch.
`RoundHandle` is created with that synchronous `service_epoch` (it does **not**
wait for or copy `WriteResult.epoch`, which is produced only when the executor
runs the write). The shared writer keeps its own monotonic `writer_epoch`
(initialized 1, returned by `hunmin_suggestion_session_epoch`/Kotlin `val epoch` and
`WriteResult.epoch`/`write_result.epoch`), advancing on its own reset or
enabled→disabled call; the executor compares `WriteResult.epoch` with the command
epoch and treats a mismatch as a stale/diagnostic failure (normal FIFO operation
keeps them equal).

Advance/acceptance rules:

- **Reset request** (regardless of opt-in state): synchronously increment
  `service_epoch` by exactly 1 on the service thread and enqueue `Reset` stamped
  with `new_epoch = old + 1`; the reset command deletes key/ring/state, clears
  pending/key, zeroizes, and increments `writer_epoch`. Every reset request
  advances even if files are missing or disabled so stale handles can never alias
  a later epoch.
- **`setEnabled(false, eventUs)` request:** on an enabled→disabled transition,
  synchronously increment `service_epoch` by 1, mark local enabled=false
  immediately (new `suggestionRound` returns no handle while disabled), and enqueue
  `SetEnabled(false)` stamped `new_epoch = old + 1`; when executed it first
  settles all pending records `unknown` at `eventUs` preserving `sd`, then clears
  pending/key cache, stops writes/timer, keeps files and advances `writer_epoch`.
  A duplicate disable while already disabled does not advance the epoch.
  **`setEnabled(true, eventUs)` never advances the epoch**; it is a normal command
  stamped with the current service epoch (after a disable, the same new epoch),
  marks local enabled=true at request time, and re-arms lazy key loading so later
  suggestions queue behind it with that same epoch.
- **Executor dispatch:** the executor owns `executor_epoch`, initialized 1.
  Normal commands — including `WriteRound` — execute only when
  `cmd.epoch == executor_epoch`; otherwise they are ignored as stale with a
  diagnostic counter. Boundary commands `Reset(new_epoch)` and
  `SetEnabled(false, new_epoch)` are processed in FIFO order whenever
  `new_epoch == executor_epoch + 1` (older/duplicate boundary commands are
  ignored), and set `executor_epoch = new_epoch` as part of execution (set even
  if file deletion/IO reports an error, so old-epoch commands cannot resume after
  a reset attempt).
- **Consequences (deterministic ordering):** pre-reset commands queued before
  `Reset(e+1)` still carry epoch e, run while `executor_epoch == e` (so a queued
  write before reset executes first, then reset deletes its files), and any
  stale-epoch command queued after the reset carries e != `executor_epoch == e+1`
  and is ignored — `WriteRound` participates, so no old-epoch write/settle can
  occur after reset. A new suggestion created immediately after a queued reset request
  is stamped e+1 and queued behind `Reset(e+1)`, so it executes after reset with
  the new epoch. After `SetEnabled(false)` request, commands carry e+1 and are
  accepted only after the boundary command sets executor epoch e+1; commands
  created while disabled also carry e+1; `setEnabled(true)` leaves e+1 and new
  suggestions queue behind it with e+1. A second reset/disable request advances again
  (e+2), so pre-reset writes with e+1 queued after it are ignored.
- **Shared writer vs service epoch:** direct synchronous C frontends (no
  executor) call `_at` in event order and can read `writer_epoch`/result epoch;
  FIFO frontends use `service_epoch` for handle/command filtering and check
  `WriteResult.epoch` consistency. The writer never advances the service-local
  epoch, and the service never uses a late `WriteResult.epoch` to retroactively
  re-stamp handles.

Tests: initial epoch 1 and reset request synchronously advances service epoch
before returning; pre-reset queued write executes then reset deletes files; a
stale old-epoch command queued after reset (including `WriteRound` and settle)
is ignored; a new suggestion immediately after a queued reset gets epoch+1 and
executes after reset; `setEnabled(false)` request advances epoch and settles
pending `unknown`, commands while disabled carry the new epoch, `setEnabled(true)`
does not advance and new suggestions after it carry the same epoch; stale boundary
commands with old `new_epoch` are ignored; queued tap behind a suggestion write
settles kept with expected `dt`/`sd`; forced executor delay does not change
`dt`/`sd`/`not-chosen` times; `write_at`/`write` implicit new-round boundary uses
the new suggestion's `suggestion_us` for previous-round `dt`; writer/service epoch
consistency check; legacy wrapper tests still pass.

### 467.3 Ring capacity, schema 2 and FE25 ingest sink/provider

**Measured arithmetic.** The merged ring is 512 slots (`schema 1`, 512.25 KiB).
At the measured ~95 % suggestion rate (non-empty prefixes; #456 measurement) and 5,000
keys/hour, suggestions arrive at ~4,750 rounds/hour = ~79.2 rounds/min. Since each
round writes one record per shown candidate (`on`):

| `on` | records/hour | 512 slots fill in | 1024 slots fill in (schema 2) |
|---:|---:|---:|---:|
| 1 | 4,750 | ~6.5 min | ~12.9 min |
| 8 | 38,000 | ~48.5 s | ~97 s |
| 8 at 2× burst | 76,000 | ~24.2 s | ~48.5 s |

The ~5.2 % proxy used in §3 gave ~118 min at `on=1`; it is superseded by the
~95 % live measurement. Without a sink the ring is only read (never consumed), so
overflow is not an implementation bug but a retention/ingest gap; with a sink,
word-boundary ingest consumes finalized rounds and the ring only holds the
current pending round plus rounds since the last ingest.

**Decision (concrete fix).** Implement all three parts together; each is owned:

1. **Resize the ring to `RING_SLOTS = 1024` with ring schema 2** (owner: #467
   implementation; #456 owns engine state/provider seam; #468 (`FE25-INGEST`)
   is open for separate tracking; #428 is closed). File size = 256 + 1024 × 1024 =
   **1,048,832 bytes (1.0 MiB)**; with the two 265,616-byte state snapshots total
   **1,580,064 bytes (~1.51 MiB)**, +0.5 MiB over the merged 1.01 MiB. Header
   fields stay at offsets 0..127; schema = 2, slot_count = 1024. Reuse header
   offset 68 (formerly reserved) as u32 `dropped_old_schema` in schema 2; bytes
   72..123 remain reserved zero. Capacity at the measured rate is ~12.9 min at
   `on=1` and ~97 s at `on=8` without ingest; a maximum 64-key word at `on=8`
   writes at most 512 records between TSF boundaries, fitting twice in 1024.
   Cost: the per-suggestion work is still one fixed-size 1024-byte slot write (O(1));
   file footprint +0.5 MiB only when opt-in is on; reader scan grows from 512
   to 1024 slots.
2. **FE25 ingest sink/provider contract** (owner bookkeeping: **#467
   implementation** owns the shared record/sink/ring changes in this document;
   **#456** (open) owns the engine state/provider seam and MRU/word-id adapter;
   **#461–#463** own frontend registration/timer/JNI wiring; **#464** owns
   measurement; **#468** (`FE25-INGEST`) is the open follow-up issue for
   separate sink/provider tracking. #428 is closed and not reopened.)
   This is required for FE25's "ingested into the model state at the next
   boundary or on a timer and then dropped"; today no shipped frontend registers
   a sink, `suggestion_state.h` is internal, and the hook timer is a no-op without a
   sink.

   **One record type.** Do not introduce a parallel ingest record struct. Extract
   the existing plain `hunmin_suggestion_record` struct, outcome enum (`HUNMIN_SUGGESTION_OUTCOME_*`),
   field-order enum/SUGGESTION_BIT macro and `HUNMIN_SUGGESTION_FIELD_COUNT`/`HUNMIN_SUGGESTION_MAX_LINE`
   constants from `frontends/common/suggestion/suggestion_schema.h` into a shared opt-in
   header `libhunmin/include/hunmin_suggestion_types.h` (no parser/lock/OS code);
   `suggestion_schema.h`, `suggestion_state.h` and the new ingest header all include it.
   The shared `hunmin_suggestion_engine_sink` callback struct also lives in that
   header so `suggestion_engine_sink.h` does not include `suggestion.h` (its public
   headers compile together).
   The record already carries `seq` and every field `suggestion_state_ingest_round`
   consumes; merged `hunmin_suggestion_engine_sink.ingest_round` already delivers
   `const hunmin_suggestion_record *records, int count` under `suggestion.lock`.

   **Public opt-in engine ingest API** (`libhunmin/include/hunmin_suggestion_ingest.h`,
   implemented in `libhunmin/src/suggestion_ingest.c` wrapping the internal
   `suggestion_state`, compiled into `hunmin` and `hunmin_static` only when
   `HUNMIN_SUGGESTION_RECORD=ON`; `HUNMIN_EXPORT` on its eight symbols only in that
   build; no change to default `hunmin.h`):
```c
typedef struct hunmin_suggestion_ingest_state hunmin_suggestion_ingest_state;
hunmin_suggestion_ingest_state *hunmin_suggestion_ingest_new(const char *private_dir,
    const char *model_version, const uint8_t key[32]); /* key borrowed */
int hunmin_suggestion_ingest_load(hunmin_suggestion_ingest_state *st, uint64_t now_wall_ms);
int hunmin_suggestion_ingest_round(hunmin_suggestion_ingest_state *st,
    const hunmin_suggestion_record *records, int count); /* records[i].seq required */
int hunmin_suggestion_ingest_commit(hunmin_suggestion_ingest_state *st, uint64_t now_wall_ms);
uint64_t hunmin_suggestion_ingest_consumed_seq(const hunmin_suggestion_ingest_state *st);
void hunmin_suggestion_ingest_free(hunmin_suggestion_ingest_state *st);
/* Engine-owned provider bridge for ranking (DESIGN-CANDIDATE-MODEL §11.1/§5). */
int hunmin_suggestion_ingest_attach_layer(hunmin_suggestion_ingest_state *st,
    hunmin_buffered_preedit *l); /* header includes/forwards hunmin_buffered_preedit */
void hunmin_suggestion_ingest_detach_layer(hunmin_suggestion_ingest_state *st,
    hunmin_buffered_preedit *l);
```
   Ownership/lifetime: the 32-byte key is borrowed from the platform writer and
   must outlive the handle; the engine never copies or persists a second key
   (§5). The handle owns only state tables; calls run under the writer's
   `suggestion.lock` (already held by `hunmin_suggestion_ingest`/Kotlin `ingest` when it
   invokes the sink callback); state load/commit are off the key path; records
   contain hashed/metadata fields only (no raw text). The handle type is
   `hunmin_suggestion_ingest_state` (renamed from an earlier typedef that collided
   with the writer function `hunmin_suggestion_ingest`), so `suggestion.h` and
   `hunmin_suggestion_ingest.h` compile together in C and C++. `ingest_round` requires each
   record's `seq > consumed_seq` for fresh application, applies §5 labels/decay/
   eviction/calibration/window, advances in-memory `consumed_seq`, and returns
   nonzero on invalid record; `commit` writes the alternating snapshot atomically
   and updates `state_version`. `hunmin_suggestion_ingest_free` zeroizes state on
   reset/OFF.

   **Sink adapter durable-commit/retry contract.** The shared C sink
   `frontends/common/suggestion/suggestion_engine_sink.{h,c}` implements
   `hunmin_suggestion_engine_sink.ingest_round` directly over
   `(const hunmin_suggestion_record *, count)` (no conversion duplication). Per round
   group it: (1) `ingest_load` once on first use or after reset (with wall time),
   (2) `ingest_round(records, count)`, (3) `ingest_commit(now_wall_ms)`; return 0
   only if load, round and **snapshot commit all succeed**. On commit failure
   return nonzero so the ring leaves `ingest_seq`/slots untouched; keep the
   in-memory dirty state and retry `commit` at the start of the next callback
   before ingesting more (re-ingesting a round already in `consumed_seq` is an
   idempotent skip). If the process dies after an uncommitted apply, the ring
   still holds the records and the next process reloads the last committed
   snapshot and replays them deterministically; no double apply or lost update.
   The sink context exposes `hunmin_suggestion_engine_sink_reset(ctx)`: a session
   reset drops the cached handle so the next callback reloads from disk and a
   fresh seq-1 ring is not skipped as already consumed.
   Frontends register the sink via `hunmin_suggestion_frontend_set_sink` at enabled
   startup and detach/free on reset/OFF/shutdown. Add
   `hunmin_suggestion_frontend_ingest(void)` and `HUNMIN_SUGGESTION_HOOK_INGEST()` so
   frontends attempt ingest at triggers 1–7 (boundary/space, focus, close, mode
   switch, selection of earlier settled rounds, secure entry, session end); TSF
   is boundary-only and calls it at those boundaries.

   **Provider mapping and explicit deferrals (owner #456 engine adapter).**
   `hunmin_suggestion_ingest_attach_layer(st, l)` binds the engine-owned read-only
   provider (`hunmin_candidate_personal_state`, version `fe25-personal/1`) to the
   layer using the layer's active loaded lexicon and the state handle's borrowed
   key; detach/free/layer-free/reset removes it and reverts to public-only.
   Precompute at attach/prepare (off key path) both maps over the active layout's
   loaded lexicon: `word_id -> 16-byte word-domain HMAC hash` and its reverse
   `16-byte hash -> word_id`; invalidate both on data reload, key change, reset or
   attach replacement. `word_metrics` is then an O(1) indexed lookup with no
   per-candidate HMAC on the key path. Exact mappings:
   - `word_metrics(user, word_id, recent, personal_count)`: index the precomputed
     hash for `word_id`, query `suggestion_state_word_weight`/MRU by that hash;
     `recent = 1.0` when present with MRU age < 500 (the §5 window) else 0.0;
     `personal_count = max(0.0, decayed_weight_q16 / 65536.0)` (provisional
     positive-weight mapping; #464 may calibrate, not a requirement ruling).
     Missing/absent entry or unknown word id returns 0,0; a failed query makes
     that refresh fall back to public-only.
   - `recent_word_ids`: the merged `suggestion_state.h` exposes per-hash
     `suggestion_state_word_weight(..., mru_age)` but no MRU iterator; add a read-only
     internal enumeration API (`suggestion_state_mru_count(const suggestion_state *)` and
     `suggestion_state_mru_at(const suggestion_state *, uint32_t i, uint8_t hash[16],
     uint64_t *last_seq)`, or equivalent, owner #456). The adapter iterates at
     most 512 MRU entries off the keyboard path, resolves each hash via the
     precomputed reverse map and emits ids present in the active lexicon; ignored
     ids are not in the lexicon; no lexicon scan and no raw text retained.
   - `key_recency`: **explicitly deferred** — return default multiplier 1.0 (or
     pass NULL) in #467. Merged `suggestion_state_live_key` has no shipped caller, so
     the state keys table is empty unless a frontend wires per-key updates;
     mapping canonical token byte → key code (physical token low7 = base key id,
     onscreen token → keycap index) and any recency→multiplier formula need a
     named follow-up with #464/#462/#463, not invented here.
   - `calibration`: **explicitly deferred** — pass NULL so the engine uses score
     scale 1.0 / margin offset 0.0. `hunmin_candidate_personal_state.calibration`
     takes only `(surface, score_scale, margin_offset)` while state stores
     per-surface×kind×cause weights (shown/kept/undo); converting those weights
     into score scale/margin offset is a #464/#308 calibration ruling. State
     calibration entries are still ingested/stored/queryable by
     `suggestion_state_calibration`; no formula is assumed here.
   - The view is refreshed off the key path after a state commit
     (`state_version` change) and before the next refresh; no callback writes
     state or exposes raw text.
   - **Attachment lifetime/order:** attach requires both layer and ingest handle
     alive. The handle tracks every attached layer pointer; `detach_layer`
     removes the binding and calls `candidate_set_personal_state(l, NULL)` before
     freeing the provider context. Required teardown order is detach layer(s) →
     free ingest handle/provider (or layer reset/free), and
     `hunmin_suggestion_ingest_free` defensively clears the provider on every still-
     attached layer and frees the context before freeing the handle; layer
     `free`/reset also calls the detach hook when bound. Frontends must detach on
     focus/reset/OFF/shutdown before freeing layer/context. Tests: attach → layer
     reset/free/OFF/handle free leaves no callback with a dangling
     `user` pointer.

   **Build/ABI/Android linkage (concrete).** Default build (`HUNMIN_SUGGESTION_RECORD=OFF`)
   compiles no `suggestion_ingest.c`/state/suggestion code; `libhunmin/tests/abi/symbols.txt`
   is unchanged and the default `abi` test passes with no extra symbols. Flagged
   build (`-DHUNMIN_SUGGESTION_RECORD=ON`) adds exactly the eight
   `hunmin_suggestion_ingest_*` symbols (plus existing default symbols); add
   `libhunmin/tests/abi/symbols-suggestion.txt` = sorted default list + those eight and
   register an `abi-suggestion` check (same `tools/abi-check.sh` exact diff) only when
   `HUNMIN_SUGGESTION_RECORD=ON` in CMake; run it in the flagged verification build.
   `tools/check-suggestion-optout.py` still scans the default `hunmin` and frontends
   for markers; flagged builds are additionally marker-scanned for the new sink
   only in the opt-in build. Android: `tools/build-android.sh` learns
   `HUNMIN_SUGGESTION_RECORD=1` (env or flag) to pass `-DHUNMIN_SUGGESTION_RECORD=ON` to
   the top-level cmake and write the ON engine to a separate directory
   (`build-android-suggestion/<abi>`) so default OFF artifacts are never mixed;
   Gradle's `hunminSuggestionRecordEnabled` sets that flag and the JNI shim compiles
   `hunmin-jni.c` with the matching `HUNMIN_SUGGESTION_RECORD` define, includes
   `hunmin_suggestion_ingest.h`, and exposes JNI wrappers
   (`open/load/round/commit/consumedSeq/free/attachLayer/detachLayer`) taking
   Kotlin `SuggestionRecord` fields (including `seq`) and building a
   `hunmin_suggestion_record` per call. Kotlin `SuggestionRecordIntegration` registers its
   executor-backed `ingestSink` that calls those JNI wrappers on the background
   thread; no Kotlin state/model logic. Default OFF APK links the OFF
   `libhunmin.so`, contains no ingest JNI symbols/markers; `check-suggestion-optout.py`
   scans both `libhunmin.so` and `libhunjni.so`/APK classes and asserts no
   candidate data assets.
3. **Timer cadence 15 s** (owner: #467 implementation constant and #461–#463
   frontend timers; #428 is closed). Change
   `HUNMIN_SUGGESTION_FRONTEND_TIMER_MS`/`INGEST_TIMER_MS` from 60,000 to **15,000**
   ms (proposal constant, no format change; update `suggestion-hook-test` which pins
   60000). At 5,000 keys/hour and `on=8`, 15 s is ~20.8 keys × 8 ≈ 166 records
   per tick (~333 at 2× burst), 3–6× below the 1024-slot ring even if one tick
   is missed; at `on=1` it is ~21 records. TSF has no timer and relies on
   boundary ingest; with a 64-key maximum word, one boundary interval writes
   at most 512 records at `on=8`. OFF or a secure field suppresses timer/ingest.
   Cost: one timer callback per 15 s per opted-in live frontend process; no
   files created when OFF/secure or when no live finalized rounds exist.

**Sampling rejected.** Recording only a fraction of suggestions would bias accepted
share/precision and adaptive labels and would require a policy/schema ruling; the
fix above keeps every suggestion record and reports overflow instead.

**Migration and compatibility (ring schema 2).**

- New writers/readers use schema 2 / 1024 slots. **Explicit old-schema drop
  path:** before any slot scan, the writer/open path checks the existing ring
  file size and header magic: a `524,544`-byte file with `HUNSUG01` magic and
  header schema 1 / header_bytes 128 / slot_count 512 / slot_bytes 1024 (at
  either header position; CRC valid or not, since a torn schema-1 header still
  names a legacy file) is returned by `suggestion_ring_load`/open as a distinct
  legacy-schema result (e.g. `-3`), **not** as "both headers failed" — it never
  enters the schema-2 recovery scan over a 512-slot file and never reads past
  524,544 bytes. Under `suggestion.lock` the writer closes/removes that legacy file
  and creates a fresh schema-2 ring (1,048,832 bytes, initialised header with the
  current key_id, `generation=1`, `write_seq=ingest_seq=0`,
  `dropped_old_schema=1`, other drop counters 0); state snapshots (schema 1) are
  kept untouched. A size that is neither the legacy size nor the schema-2 size is
  treated as corrupt/new file per existing recovery, bounded to the file's
  actual size. No record conversion is needed (record schema stays v1).
- `tools/suggestion-record.py` accepts both schema-1 (512-slot, 524,544-byte) and
  schema-2 (1024-slot, 1,048,832-byte) ring images for count-only reporting; the
  report/meta `schema` field reports the image's actual schema (1 or 2, not the
  hardcoded 1), slot modulo uses that image's slot count (512/1024), and the
  report/meta include `dropped_old_schema` (0 for schema 1). A newer
  (schema >2) ring is refused without modification, as today.
- An old schema-1 reader/writer meeting a schema-2 ring refuses by file
  size/schema before reading slots (fail-closed, even if its message is
  size/schema rather than "newer schema"), leaves it untouched and disables
  writing/ingest/personalization until reset.
- **Ingest-only path and legacy ring:** `hunmin_suggestion_ingest` is ring-agnostic —
  it only reads/writes state snapshots (state schema 1) and never opens,
  replaces or deletes `suggestion-ring`. A legacy schema-1 ring stays until the writer
  open path performs the drop/replacement above; a direct ingest call before the
  writer (normally no records passed) returns 0 and leaves the ring untouched;
  legacy ring records are never ingested because the writer drops the schema-1
  ring before any sink callback is invoked.
- `tools/suggestion_schema.py` exposes current `RING_SCHEMA=2`, `RING_SLOTS=1024`,
  `RING_FILE_BYTES=1,048,832` plus explicit legacy schema-1 constants/helpers;
  `pack_header`/`unpack_header` take schema/slot_count (default current) and
  validate both (schema1/512 and schema2/1024) instead of hardcoding 512.
  Kotlin `SuggestionRecordWriter` uses schema 2 / 1024 / 1,048,832, offset 68
  `droppedOldSchema` in header encode/decode/equality, and the same legacy
  size/header check; its `SuggestionRecordWriterTest` updates pinned header schema
  1→2 and newer-schema fixtures 2→3; C `suggestion-ring-test` updates newer-schema
  fixture schema 2→3. Add C/Python/Kotlin ring-constant parity checks
  (schema, slots, slot bytes, file bytes, header bytes) to the schema parity
  test.
- Fixture `ring_cases` regenerate header/slot/ring bytes for schema 2 and add a
  legacy schema-1 ring image case read by the reader and dropped/counted by the
  writer; C `suggestion-ring-test`, Kotlin `SuggestionRecordWriterTest`, and Python
  selfcheck cover both sizes/refusals, the legacy drop path (header
  `dropped_old_schema=1`, state kept) and schema-3 mutation from schema 2.
- Capacity/overflow reporting: reader `report.json`/`meta.json` already expose
  `dropped_overflow`/records seen; add `dropped_old_schema` and actual `schema`
  to report/meta, and measurement runs must report overflow and skipped-locked
  coverage alongside suggestion counts, and shorten sessions or reduce display count
  if overflow occurs before ingest is wired.

### 467.4 Merged code/test changes and remaining rulings

Record/core changes required (design task does not implement them):

- Schema/fixture/NF/tests from §467.1: `frontends/common/suggestion/suggestion_schema.c/.h`,
  new `frontends/common/suggestion/suggestion_nf.{h,c}` added to all suggestion target CMake
  source lists, `tools/suggestion_schema.py`, `tools/suggestion-record.py`
  (constants/selfcheck), Kotlin `SuggestionRecordWriter.kt` +
  `SuggestionRecordWriterTest.kt`, `tests/suggestion/vector.json`,
  `libhunmin/tests/suggestion-record-vector.c`, `libhunmin/tests/suggestion-state-test.c`,
  `libhunmin/src/suggestion_state.c` (cause_index/calibration map), schema/ring
  constant parity check, and doc edits in §1.3/§5/§467.1.
- Lifecycle/timestamped API from §467.2:
  `frontends/common/suggestion/suggestion.c` (`session_end` selected -> unknown; implicit
  new-round `write` boundary selected -> unknown via distinct fallback path;
  timestamped `_at` methods, stored pending `suggestion_us`, session epoch),
  `suggestion.h` signatures/comments (NULL -> unknown), `suggestion_hook.c/.h` (ingest
  function, timer constant 15 s, shutdown semantics, sink register/unregister),
  Kotlin `SuggestionRecordWriter.kt` (shutdown selected -> unknown; same fallback;
  timestamped methods/epoch; RETYPED prefix-domain check; NF), and fix the
  same-word RETYPED bug in both C `suggestion_ring_settle` and Kotlin `settle`.
- Ring/ingest from §467.3: `suggestion_ring.h/.c` (schema 2, 1024 slots, offset 68
  `dropped_old_schema`, distinct legacy-schema return/drop path before
  recovery), `tools/suggestion_schema.py` (ring constants/pack/unpack + legacy +
  dropped_old_schema), `tools/suggestion-record.py` (actual schema/legacy size/512 or
  1024 modulo/dropped_old_schema in report/meta), Kotlin writer ring
  constants/header/legacy drop/migration, C `suggestion.c`/`suggestion_hook` ingest calls,
  new `libhunmin/include/hunmin_suggestion_types.h` (extracted record types),
  `libhunmin/include/hunmin_suggestion_ingest.h` + `libhunmin/src/suggestion_ingest.c`,
  `frontends/common/suggestion/suggestion_engine_sink.{h,c}`, `tools/build-android.sh`
  flag/separate build output, JNI shim/JNI wrappers and Kotlin sink wiring,
  CMake sources/definitions under `HUNMIN_SUGGESTION_RECORD`, `symbols-suggestion.txt` +
  `abi-suggestion` check under flag, `check-suggestion-optout.py` scans on new flag
  binaries/APK classes, ring/vector/hook tests and fixture regeneration.
- Core candidate changes from DESIGN-CANDIDATE-MODEL §11.3 (typed-word/copy/key-
  count accessors, ABI symbols sorted acceptance, display options, margin
  comment, whole-layer Backspace delete-all clear, Latin-mode behavior, tests)
  are required before frontends fill `th`/`ew`/`ep`/display count/outcomes;
  frontend implementations (#461/#462/#463) then consume them and update their
  own designs/tests (out of this design task). Frontend-specific cross-report
  items (TSF test-phase boundary settlement/Hanja-state separation/InterimDrain
  context/delivery refusal/secure ordering; Linux FE11 budget/refactor/adapter
  routing; Android prepare race/keypad geometry/UI/asset route/reset UI/device
  measurement) are owned by the respective frontend issues or named follow-ups,
  not by #467; #467 owns only the shared seams in these two design documents.
- Existing merged tests that must change: `suggestion-hook-test` timer constant
  (60000 -> 15000), selected-kept-at-shutdown expectation -> unknown and ingest
  registration; `suggestion-record-vector` negative `ei-not-less-ew`/new vectors/NF
  vectors/ring cases + `nf_vectors`; `suggestion-ring-test` session-end and new-sid
  boundary selected expectation (kept -> unknown), newer-schema fixture
  `h.schema = 2` -> 3, legacy schema-1 drop test, same-word RETYPED settle
  negative; Kotlin `SuggestionRecordWriterTest`
  (`newRoundBoundarySettlesPreviousPending` and
  `shutdownSettlesPendingSuggestionsForNextSession` expect unknown; ring header schema
  2 and newer-schema fixture 3; timestamped API/FIFO/reset-race/retry tests;
  same-word RETYPED negative; NF vectors); Python `suggestion_schema.py`/`suggestion-record.py`
  selfcheck; `candidate-model-test` for margin/display/accessors/copy/Backspace.
- Verification procedure: update `docs/REQ-MAP.md` FE24/FE25 implementation and
  `verified by` rows when implementation lands, and run
  `tools/docs-lint.py --build-dir build`, `tools/req-map-check.py`,
  `tools/wiki-lint.py`, and `tools/check-suggestion-optout.py` on default and
  flag-built binaries; `tools/doctor.py`/candidate-data checks are unaffected
  (no candidate data is added); measure `tools/ci-time-budget.sh build` after
  expanding existing test targets as well as before any new `add_test`
  registration.

**What remains a maintainer ruling (not decided here):**

1. **#308 show/select policy** — shown count (`candidate_shown_max` value),
   exact-entry visibility (`candidate_show_exact` value), margin threshold,
   selecting key and UI; this design supplies shared options and provisional
   defaults (1, 0, 0, none/tap) only.
2. **B11 licence/AI-Hub provenance** — no candidate artifact committed,
   installed or packaged until the maintainer records the licence/AI-Hub ruling;
   this design changes no data packaging and keeps out-of-tree/fixture routes.
3. **Requirement text** — unchanged. FE24/FE25 text in `docs/SPEC-FRONTEND.md`
   is not edited; whether a future schema revision should record a list-level
   suppressed-valid event (not required by FE25's "each candidate it suggests") is
   a separate schema/task decision conditional on a maintainer ruling if
   measurement wants it.
4. **Optional `ph` / `candidate_prev_word`** — omitted here as optional; a later
   append-only design can expose it if evaluation needs preceding-word hashes.
5. **Radius-2 idle search and boundary-inserted shapes** — unchanged open items
   from DESIGN-CANDIDATE-MODEL §8; #467 adds no live path.
6. **Calibration / key-recency provider formulas** — state calibration weights
   and live key recency are stored/queryable, but mapping them to
   score-scale/margin-offset or a rare-key multiplier is deferred to #464/#308
   (implementation defaults 1.0/0.0 and multiplier 1.0 until ruled).
   Owner bookkeeping: #467 owns shared sink/ring/record changes and #456
   (open) owns engine state/provider seam; #468 (`FE25-INGEST`) is the open
   follow-up issue for separate tracking (closed #428 is not reopened).

## Design validation response (2026-12-20, issue #467; revision after fbbc520 validation)

All seven blocking items are resolved in the two design documents; no item is
disputed. Core-side changes are in `docs/DESIGN-CANDIDATE-MODEL.md` §11 (and its
§12 response); record-side changes are above.

| validation item | resolution |
|---|---|
| **BLOCKING 1 — Backspace delete-all / accessor reliability** | `DESIGN-CANDIDATE-MODEL.md` §11.1/§11.3 now define the whole-layer clear when the whole composing word is empty (word mode `word_clear`+raw `keys_clear`+`keys_unreliable=false`+`pending_restore=false`+candidate prefix/nwkeys/keys_bad+judged reset; empty-prefix syllable mode prefix/preedit/candidate state), make `typed_key_count` 0 on either `keys_bad` or `keys_unreliable`, and add delete-all → new-word typo correction + valid FE25 record tests in both modes; `suggestion` §467.2/§467.4 point to it. |
| **BLOCKING 2 — snapshot lifetime contradiction** | Added append-only `hunmin_buffered_preedit_candidate_typed_word_copy` (exact size query/cap/return contract) in §11.1; final-word "snapshot" is explicitly a caller-owned copy valid after mutation, with no fixed max (`word_cap=0` allowed), and all capture-table rows use it; ownership/lifetime text rewritten. |
| **BLOCKING 3 — NF implementation home/linkage** | §467.1 pins the single C source `frontends/common/suggestion/suggestion_nf.{h,c}` compiled into every target that compiles suggestion code (shipped frontends + vector/ring/hook/frontend tests; no libhunmin link), Kotlin mirror in `SuggestionRecordWriter`, core `hunmin_text_precompose` pinned equal via shared `nf_vectors` asserted by both `suggestion-record-vector` and `candidate-model-test`, and raw `hmac_vectors`/`hmac_raw_vectors` semantics unchanged. |
| **BLOCKING 4 — `ei=255` sentinel collision** | §467.1 explicitly enforces `ei=255` iff `eu=none` (with `eu!=none`: `0<=ei<=min(ew,254)`, `ei==ew` only omission/doubling with `ew<=254`), rejects `ei=255, ew=255, eu=key`, defines the `cause=unknown, eu=none` fallback for unrepresentable end positions, and adds negative vector `omission-ei-255` in C/Python/Kotlin. |
| **BLOCKING 5 — RETYPED same-word cross-domain bug** | §467.2 defines the fix: compare `suggestion_hash_prefix(key, NF(final_word)) == th` before storing word-domain `fh`; applies to C `suggestion_ring_settle`/`round_boundary` and Kotlin `settle`/`roundBoundary`; `suggestion_validate_record`'s `fh==th` string test is documented as structural only; direct same-word `settle(RETYPED)` negative and `round_boundary(same)->dismissed` tests in both writers. |
| **BLOCKING 6 — missing #463 timestamped shared-writer API** | §467.2 adds exact C `_at` signatures (`write_at`, `select_at`, `round_boundary_at`, `session_end_at`, `session_enter_secure_at`, `set_enabled_at`, `reset_at`, epoch getter, `write_result`) and Kotlin signatures (`write(input,suggestionUs,wallMs)`, `select(seq,sdMs,eventUs)`, `roundBoundary(finalWord,eventUs)`, `setSecureField/setEnabled/shutdown/reset(eventUs)`, `WriteResult.epoch`), explicit µs/wall/floor rules, pending `suggestion_us` storage/fallback, legacy wrappers, FIFO `RoundHandle` resolution/epoch rules, and queued-tap/delay/reset-race tests. |
| **BLOCKING 7 — ingest/provider record/ABI/Android gaps** | §467.3 now reuses the existing `hunmin_suggestion_record` (incl. `seq`) extracted to `libhunmin/include/hunmin_suggestion_types.h`, makes `hunmin_suggestion_ingest_round` take that array matching merged sink/state, defines durable commit+failure retry/idempotency, concrete ABI plan (`symbols.txt` unchanged OFF, `symbols-suggestion.txt` + `abi-suggestion` ON), Android build flag/separate output/JNI/sink wiring, and provider mapping/deferrals (`word_id→lexicon NFC word→HMAC`; MRU reverse map; calibration and key recency explicitly deferred with owner/formula ruling #464/#308 and live-key follow-up); owner issue `FE25-INGEST` named since #428 is closed. |
| **Non-blocking corrections** | Corrected `gm` cross-ref and removed duplicate fixture instructions (existing gm rows stay; producer mapping tests added); cleaned stale ring prose and §5 total (1,580,064/schema 2); added explicit old-schema drop path and reader/meta schema/dropped fields; updated Kotlin/C lifecycle test expectations and newer-schema fixture 2→3; ABI symbols inserted in sorted position; named owner issues and REQ-MAP/docs-lint/wiki-lint/opt-out/budget/doctor steps; added schema/ring constant parity checks; stated Latin-mode accessor behavior, slots 40/42 unreachable; fixed stale timestamp/backspace cross-refs. |


## Design revalidation response (2026-12-20, issue #467; revision 3)

Re-validation of `6b31f40` resolved six of seven blocking items; this revision
resolves the remaining FIFO/epoch contract and all non-blocking notes. No item is
disputed.

| re-validation item | resolution |
|---|---|
| **BLOCKING 6 — FIFO/epoch source/timing inconsistency** | §467.2 "FIFO/round-handle/epoch contract" now defines the authoritative service-local `service_epoch` (initialized 1, advanced synchronously on the service thread at reset and enabled→disabled request time in the same step as enqueue, reset each request, duplicate disable no advance, `setEnabled(true)` never advances), stamps `RoundHandle` and every FIFO command with that synchronous epoch before I/O (never copies late `WriteResult.epoch`; writer epoch/result checked for consistency), defines executor `executor_epoch` (normal commands including `WriteRound` require `cmd.epoch == executor_epoch`, boundary Reset/SetEnabled(false) with `new_epoch == executor_epoch+1` execute in FIFO order then set executor epoch even on file error), and gives the ordering consequences/tests (pre-reset queued write runs then reset deletes; post-reset old-epoch `WriteRound`/settle ignored; new suggestion after queued reset gets epoch+1 and runs after reset; commands while disabled, enable true same epoch, stale boundary commands ignored). Also states `write_at`/Kotlin `write` implicit new-round boundary uses the new suggestion's explicit `suggestion_us` for previous-round `dt`. |
| **Arithmetic error in §3 prose** | Corrected to schema-2 1024 slots ~12.9 min at `on=1`, ~97 s at `on=8`, and **~6.5 min / ~48.5 s at 2× burst** (matches §467.3 table). |
| **Provider `recent_word_ids` MRU enumeration / per-candidate HMAC** | §467.3 adds a read-only internal `suggestion_state_mru_count`/`suggestion_state_mru_at` enumeration API (owner #456), precomputes both `word_id→16-byte hash` and reverse `hash→word_id` maps off the key path at prepare/attach, invalidated on data/key/reset reload; `word_metrics` becomes O(1) with no per-candidate HMAC. |
| **Provider attachment lifetime** | §467.3 defines handle-tracked attached layers, required detach-before-free order, `hunmin_suggestion_ingest_free` defensively clearing provider on attached layers before freeing, layer reset/free detach hook, and tests for no dangling `user`. |
| **NF application point** | §467.1 pins that `suggestion_nf` is called inside `hunmin_suggestion_make_record`, `suggestion_ring_settle`/`round_boundary` (and Kotlin `buildRecord`/`settle`/`roundBoundary` + timestamped variants); callers pass raw strings and raw hash primitives never normalize; direct `suggestion_ring_settle` tests are covered; malformed-byte vector added to `nf_vectors`. |
| **`typed_word_copy` clear wording** | `DESIGN-CANDIDATE-MODEL.md` §11.1 now specifies `typed_word`→`""`, `typed_word_copy`→0 (or 1 with `out==NULL`), `typed_key_count`→0 after clear. |
| **Owner bookkeeping** | §467.3/§467.4 now state #467 owns shared sink/ring/record changes, #456 (open) owns engine state/provider seam, #461–#463 wiring, #464 measurement; `FE25-INGEST` is the named follow-up issue to open before implementation (closed #428 not reopened). |
| **Ingest-only legacy ring path** | §467.3 migration specifies `hunmin_suggestion_ingest` is ring-agnostic (reads/writes state snapshots only, never opens/replaces ring); a direct ingest with no records returns 0 and leaves a legacy schema-1 ring untouched; the writer open path drops/replaces it before any sink callback, so legacy records are never ingested. |
| **Test/budget list** | §467.4 retains explicit `tools/ci-time-budget.sh build` measurement after expanding existing test targets as well as before new registrations; FIFO/epoch and write_at boundary timing tests retained in §467.2. |

## Issue #468 FE25 ingest sink and personal-state provider

Status: **design for #468, 2026-12-20; no code, no requirement text and no
ruling is changed here.** It is written against `master` `372cf4f` (which
includes #467's renamed shared writer, ring schema 2, engine state, opt-in
ingest API, sink adapter, provider bridge and Android/Kotlin linkage). Where
§1–§5 or §467 conflicts with this section, this section governs; the earlier
review responses remain history. Descriptive subsection names below are the
handles used in review; they are not requirement ids. FE24/FE25 text stays in
`docs/SPEC-FRONTEND.md`, and `docs/DESIGN-CANDIDATE-MODEL.md` stays the home
of the core provider struct/features and ranking weights.

### FE25-INGEST-PREMISE

**What #467 already merged.** A premise check against `372cf4f` finds the
items the #468 issue body listed as missing partly present under the renamed
paths and partly still open:

- Present: `libhunmin/include/hunmin_suggestion_types.h`,
  `libhunmin/include/hunmin_suggestion_ingest.h`,
  `libhunmin/src/suggestion_state.c` (state tables, decay, eviction, window,
  snapshot I/O, manual/automatic rollback, live key table,
  `suggestion_state_mru_snapshot`), `libhunmin/src/suggestion_ingest.c`
  (handle, provider maps, `fe25-personal/1` callbacks for word metrics/MRU),
  `frontends/common/suggestion/suggestion_engine_sink.{h,c}`,
  `frontends/common/suggestion/suggestion_hook.{h,c}` (ingest/timer/secure
  functions and the 15 s constant), Android writer/JNI/FIFO classes and the
  `SuggestionRecordIntegration` seam, and tests `suggestion-state-selfcheck`,
  `suggestion-ingest-test`, `suggestion-hook-test`, `suggestion-ring-test`.
- Still open in the merged code and designed below: one durable commit per
  ring ingestion transaction instead of per round; full round/transaction
  validation and atomic reject; safe slot-clearing order after the header
  advance; single-handle sink/provider ownership with key/reset/OFF lifecycle;
  Android nested-executor deadlock and reset-cached-handle handling; live key
  recency writer API, bounded queue and thread-safe provider view; public
  config/rollback APIs and rollback preserving ring `consumed_seq`; O(1)
  provider word lookup instead of a table scan per candidate; state reload
  before commit when another process advanced `state_version`; base
  model-version derivation; and the FE24 row/REQ-MAP/documentation updates.

Nothing in this design changes FE24 or FE25 requirement text, adds a
requirement, or opens a new issue.

### FE25-INGEST-TRIGGERS

**When ingest runs.** The eight trigger classes remain §3/§467.3's list, with
one shared trigger function per frontend path and no trigger that creates a
file: (1) word commit or space, (2) focus/document change, (3) explicit
candidate-window close, (4) mode/language switch, (5) selection of an earlier
settled round (the selected-uncommitted round itself waits for its boundary),
(6) secure-field entry after pending settlement, (7) session end/unload, and
(8) a 15 s runtime timer while enabled and non-secure. TSF is boundary-only
(triggers 1–7, no timer); fcitx5/IBus own an event-loop timer; Android owns a
service handler timer. A timer tick when OFF, secure, disabled, without a
registered sink, or without an existing key/ring is a no-op and creates no
directory/key/ring/state/timer.

**Shared hook contract for TSF/fcitx5/IBus.** Frontends call the existing
macros/functions for the trigger and lifecycle events:

- `HUNMIN_SUGGESTION_HOOK_INGEST()` / `hunmin_suggestion_frontend_ingest()`
  at triggers 1–5 and after the explicit secure-entry settlement;
- `HUNMIN_SUGGESTION_HOOK_TIMER_TICK()` from the frontend's 15 s timer; a
  timer may be scheduled only when `hunmin_suggestion_frontend_enabled()` and
  not secure, and is cancelled/disabled on secure, disable, reset and
  shutdown;
- `HUNMIN_SUGGESTION_HOOK_SECURE(1)` before any key is delivered in a secure
  field (the hook settles the previous field's pending round `unknown`, ingests
  earlier settled rounds once, then suppresses), and `SECURE(0)` on leave;
- `HUNMIN_SUGGESTION_HOOK_SHUTDOWN()` at process/session end (settles pending
  `unknown`, ingests earlier/final rounds once, frees the hook sink and
  session);
- the shared engine sink is attached through the hook so the frontend does not
  own a second ingest handle (next subsection): planned internal hook helpers
  `int hunmin_suggestion_frontend_attach_engine_sink(const char *base_model_version)`,
  `void hunmin_suggestion_frontend_detach_engine_sink(void)`,
  `hunmin_suggestion_ingest_state *hunmin_suggestion_frontend_ingest_handle(void)`,
  `int hunmin_suggestion_frontend_reset(void)` and
  `int hunmin_suggestion_frontend_set_enabled(int enabled)`. The low-level
  `hunmin_suggestion_frontend_set_sink()` remains for tests/custom adapters.
  The hook owns the engine sink context; `detach_engine_sink` frees it (which
  defensively clears provider bindings on every attached layer) before the
  session key is zeroized.

**Android trigger calls.** The service keeps one `SuggestionRecordIntegration`.
It calls `suggestionWriter?.ingest()` at finish/focus change, before/at
secure-field entry (after `setSecureField(true)` settles pending and requests
the entry ingest, or through the queue's immutable FIFO commands), at disable
(`setEnabled(false)`), at shutdown (`shutdown()`), and at the 15 s handler
tick (`timerTick()`). `reset` from the settings/reset action goes through the
FIFO `reset` command, never directly against the writer from another thread.
All commands are timestamped with the service epoch as §467.2 defines; stale
epoch commands (including ingest/timer ticks queued around reset/disable) are
ignored. No nested executor submission may occur inside a sink callback (see
`FE25-INGEST-SINK`).

**Secure fields and OFF.** OFF creates no directory/key/ring/state/timer and
the engine provider is absent/base-only; OFF alone deletes nothing. In a
secure field no record, outcome, timer ingest, key recency update, state
update, key creation or state load is performed; entering a secure field is
the only transition that settles the previous non-secure round and ingests
already-settled earlier rounds. Leaving it does not retroactively record the
field. Each frontend keeps its existing unit test that types in a secure field
and asserts zero new ring records, state writes, key files, key-recency
increments and timer activity.

### FE25-INGEST-SINK

**One engine handle per process/session.** A process has one
`hunmin_suggestion_ingest_state` behind its shared sink, not one for ingest
and another for provider attachment. Add the internal frontend accessor
`hunmin_suggestion_ingest_state *hunmin_suggestion_engine_sink_ingest(
hunmin_suggestion_engine_sink_ctx *ctx)` (borrowed; valid until sink reset/free)
and use it for `hunmin_suggestion_ingest_attach_layer/detach_layer` and
`hunmin_suggestion_ingest_live_key`. Android exposes the same single JNI
handle to `SuggestionRecordIntegration` for layer attach/detach and live key
calls. Provider attachment therefore observes the same handle the sink
commits, with no double state load and no second key copy.

**Sink transaction contract (C).** Append two optional callbacks to
`hunmin_suggestion_engine_sink` (append-only; existing aggregate initializers
zero them):

```c
typedef struct hunmin_suggestion_engine_sink {
    void *user;
    int (*ingest_round)(void *user, const hunmin_suggestion_record *records,
                        int count);
    int (*begin_ingest)(void *user);   /* optional: start one ring transaction */
    int (*finish_ingest)(void *user);  /* optional: commit the transaction */
} hunmin_suggestion_engine_sink;
```

`hunmin_suggestion_ingest` (C writer) and Kotlin `SuggestionRecordWriter.ingest`
wrap one ingestion walk as **one transaction**:

1. Under `suggestion.lock`, after key/header validation and the disable/secure/
   newer-schema checks, call `begin_ingest` once if present; nonzero aborts
   before any callback, slot zeroing or header write. The engine sink adapter's
   `begin_ingest` loads state if needed (reloading when disk `state_version`
   advanced; see `FE25-INGEST-STATE`), and retries a previously failed
   `finish_ingest` commit before accepting new rounds; if that retry fails it
   aborts, leaving the ring untouched.
2. Walk live slots from `ingest_seq + 1` to `write_seq`, validating/gathering
   whole rounds as below. For each complete, final, non-`not-shown` round call
   `ingest_round` once with its shown members in `rk` order. Callback return
   nonzero aborts the transaction; no ring header advance and no slot clearing
   happens. The public engine `hunmin_suggestion_ingest_round` still applies
   one round in memory; `finish_ingest` is the single durable commit for the
   whole transaction.
3. After the walk finishes (pending round stops it; gaps/expired/overwritten
   units may be dropped), call `finish_ingest` once if present. Nonzero leaves
   the ring untouched; the adapter keeps its dirty in-memory state and retries
   the commit at the next `begin_ingest`. On success the ring consumes the
   contiguous processed prefix: write the alternating ring header with the new
   `ingest_seq` and drop counters (durable, fsync), then zero the processed
   slots (best effort, then ring flush). The header advance is the ring's
   commit point. A crash after `finish_ingest` and before the header write
   leaves the old header, so the ring replays; the state's `consumed_seq` makes
   every already-committed round an idempotent skip. A crash after the header
   write and before slot zeroing leaves logically consumed slots with
   `seq <= ingest_seq`; ingest and the reader ignore them, the next append
   overwrites them, and they are never counted as `dropped_corrupt`.
4. Custom/test sinks that leave `begin_ingest`/`finish_ingest` NULL keep the
   simple per-round callback behavior (durability is then the callback's
   responsibility); the shipped engine sink adapter must set both.

Kotlin mirrors the same transaction with an explicit
`SuggestionIngestSink { fun begin(): Boolean; fun round(records:
List<SuggestionRecord>): Boolean; fun finish(): Boolean }` (a lambda adapter
may remain for existing tests). Its `begin/round/finish` call the JNI
load/round/commit wrappers **synchronously on the executor thread while the
writer holds `suggestion.lock`**; the current generated integration that
submits a Callable to the same single-thread executor and awaits `.get()`
inside the sink callback is a self-deadlock and must be replaced. There is no
second lock acquisition and no thread hop inside a sink callback.

**Model version source.** Record `mv` and the engine state's `model_digest`
use the **base** candidate model/rules version from the model data `meta`
(e.g. `fixture/1`), without the provider suffix that
`hunmin_buffered_preedit_candidate_model_version` carries (`/none` or
`/fe25-personal/1`). Add one shared C helper in
`frontends/common/suggestion/suggestion_model.{h,c}` and the Kotlin mirror
that strips the final `/fe25-personal/<...>` or `/none` suffix; frontends pass
that base string to `hunmin_suggestion_input.mv` and the C sink constructor.
The sink adapter may also derive an empty/NULL constructor model from the
first settled round's `mv`. Every round passed to the engine must have one
homogeneous `mv`; mixed `mv` inside a round is invalid. A round whose `mv`
differs from the loaded state model is consumed as an old-model round without
applying labels or calibration to the new model; changing to a new model
triggers the state model-mismatch fresh-snapshot rule, never a cross-model
migration.

**Round grouping and validation.** The engine ingest API accepts exactly one
settled round per `hunmin_suggestion_ingest_round` call: `1 <= count <= 8`
shown records, all final (`kept`, `dismissed`, `retyped`, `backspace-undone`,
`not-chosen`, `mode-switched`, `unknown`), no `pending` and no `not-shown`,
same `sid`, distinct increasing `seq >= 1`, same `on` in `1..8` with valid
`rk`, 32 lowercase hex `sh`/`th` and optional `fh`, valid outcome/outcome-shape
consistency (at most one selected outcome: `kept` or `backspace-undone`,
which must be the selected member; `not-chosen` only alongside a selected
member; no selected member twice), and one homogeneous `mv`. Validation runs
on the whole round **before** any table mutation or `consumed_seq` advance;
any failure returns nonzero and leaves in-memory and on-disk state unchanged.
Remove the merged fixed-size 8-record `fresh[8]` truncation that could apply
the first records and advance `consumed_seq` past dropped ones: since a round
is at most 8, validate all `count <= 8` and reject larger counts. A record
with `seq <= consumed_seq` is an idempotent skip; if all round records are
already consumed the call returns 0 without applying.

**Ring walk, drops and clearing.** Define the walk/counters in candidate-record
units and keep them consistent between C, Kotlin and reader tests:

- Missing/torn/wrong-key/wrong-index slot at the cursor: zero it, count
  `dropped_corrupt += 1` per slot, advance.
- A `not-shown` record is standalone (`shown=0`, `oc=not-shown`, `rk=0`,
  `on=1`, its own `sid`); ingest drops it without calling the sink. Age > 1 h
  counts `dropped_expired += 1`, otherwise it is simply dropped. It never
  stalls or drops a shown round; a `not-shown` row sharing a shown round's
  `sid`/`on` is malformed and counted corrupt.
- A round starts at `rk == 0`. Scan contiguous slots with the same `sid` until
  `on` members are found or a different `sid`/gap appears. A round whose head
  was overwritten (`rk != 0` at cursor): scan/zero its contiguous same-`sid`
  members, count `dropped_corrupt` once per remaining member, advance past
  them (the overwritten head was counted in `dropped_overflow` at append).
- If fewer than `on` members are present and none is still `pending`, the
  partial round is a gap/corruption loss: zero present members, count
  `dropped_expired` for any present member older than 1 h and
  `dropped_corrupt` for the rest (including each missing seq as it is walked
  as a gap slot), advance past the present members.
- If all `on` members are present: any `pending` member stops the walk
  **before the round's first seq**; nothing from this round or later rounds is
  consumed in this transaction (FIFO). Otherwise, if any member (shown or
  not-shown) is older than `SUGGESTION_RING_MAX_AGE_MS` (1 h) under the
  monotonicised header wall clock, drop the entire round, zero all members,
  count `dropped_expired += on`, and continue. Otherwise pass the shown
  members (not-shown filtered out) to the sink and, on transaction success,
  zero all members.
- `dropped_overflow` counts records overwritten by append; `dropped_expired`,
  `dropped_corrupt` count candidate records dropped as above; `dropped_encode`
  is writer-side; `dropped_old_schema` is the one-time schema-1 file drop.
  Counters are written only with the header advance that commits the
  transaction, so a failed `finish_ingest`/aborted walk recounts nothing twice.
- Stale/overwritten outcomes: `suggestion_ring_settle` still refuses
  `seq <= ingest_seq`, wrong key or an overwritten slot and never rewrites a
  final record; an overwritten pending record is simply lost (covered by
  `dropped_overflow` on the overwritten slot and the partial-round rule for
  its remaining members).

**Epochs, reset and no double ingest.** Lock serialisation makes two processes/
threads ingest sequentially; the second reads the first's committed header,
and the engine sink reloads a newer `state_version` before applying more. A
state commit followed by a ring-header failure/crash replays idempotently by
`consumed_seq`; a ring header advance followed by slot-zero failure does not
re-ingest. `hunmin_suggestion_engine_sink_reset(ctx)` must run after a
successful writer reset deletes key/ring/state: drop the cached ingest handle
(build a fresh one so a new `seq=1` ring is not skipped), clear pending
key-queue/dirty state and reattach provider bindings on subsequent
`attach_layer`. Disable (`setEnabled(false)`) settles pending `unknown`, stops
writes/timers and frees/resets the sink handle's in-memory state while keeping
files; re-enable reloads/re-attaches. Reset ordering remains key delete first,
then ring and both state snapshots; the writer/session epoch advances on every
reset/disable request per §467.2, and the Android FIFO/executor and C callers
never allow an old-epoch ingest to run after reset. A timer/boundary ingest
after reset sees no key/ring and creates nothing.

### FE25-INGEST-STATE

**State update table (state schema stays 1, 265,616 bytes/snapshot).** Ingest
applies one validated round (all members final, homogeneous current `mv`)
before commit. Magnitudes are Q16.16 weights, saturating at
`INT32_MIN`/`INT32_MAX`; the update labels and bounds stay the merged state
behavior, pinned here so implementation/tests do not drift:

| outcome | words | prefixes | MRU / word event | calibration | window |
|---|---|---|---|---|---|
| `kept` | `sh` `+65536`; `word_event_seq++` and `last_seq=seq` | `th` `+65536` (`last_seq=seq`) | insert/move `sh` at `seq` | shown `+65536`, kept `+65536` | one code `1` per round |
| `dismissed` | `sh` `-16384` | none | none | shown `+65536` | one code `3` per round |
| `retyped` | `sh` `-32768`; if `fh` present `fh` `+65536` with `word_event_seq++`/`last_seq` | none | positive `fh` does not enter MRU | shown `+65536` | one code `4` per round |
| `backspace-undone` | `sh` `-32768`; if `fh` present `fh` `+65536` with `word_event_seq++`/`last_seq` | none | positive `fh` does not enter MRU | shown `+65536`, undo `+65536` | one code `2` per round |
| `not-chosen` | none | none | none | shown `+65536` (if shown candidate) | no entry |
| `mode-switched`, `unknown`, `not-shown` | none | none | none | shown only for shown candidate (`not-shown` excluded) | no entry |

A multi-candidate round adds **one** window entry and at most one selected
outcome; one round never contributes multiple window entries even if malformed
input is rejected instead. Calibration increments only for records whose `mv`
equals the loaded state model; old-model records are consumed without applying
labels/calibration. `not-shown` never reaches the engine sink (filtered by the
ring), and a direct engine call carrying it is rejected. The 50-entry window
stores one byte code per decided round (`1` kept, `2` selected-undone, `3`
dismissed, `4` retyped), circular via `win_head/win_count`; ambiguous/
mode-switched/unknown/not-chosen/not-shown do not enter. Accepted precision is
always `rounds_kept / rounds_selected` with `selected = kept +
backspace-undone` scanned from the 50 entries; accepted share is a count-only
reader metric, never used as a rollback trigger.

**Bounds, decay and recency.** Caps remain words 4096, prefixes 4096, MRU 512,
keys 256, calibration 64, window 50; state snapshot layout/offsets/CRCs are
unchanged (state schema 1, 265,616 bytes; two snapshots + ring schema 2 =
1,580,064 bytes / ~1.51 MiB). Eviction inserts into a full table by choosing
the smallest (decayed-at-commit) weight with lexicographically smallest hash
tie-break; keys tie-break layout digest then key code; MRU evicts smallest
`last_seq`; hits saturate at 65535; `last_seq`/`word_event_seq`/`key_press_seq`
are u64. Decay is global at snapshot commit with a 7-day half-life:
`Δ = now_wall - updated_wall_ms` clamped at 0 for a backward wall jump (anchor
is then set to `now_wall`), every occupied table/calibration weight multiplied
by `2^(-Δ/7d)` in integer Q16.16 with half-away-from-zero rounding; read-only
queries apply the same formula from `updated_wall_ms` to the query wall time
without mutating. `mr = word_event_seq - last_seq` only inside the 500-word
window (`age < 500`, else bit-clear sentinel `4294967295`); `kr =
key_press_seq - last_seq` saturated at `4294967294`. The 7-day half-life,
event magnitudes and caps are provisional model parameters (the session
decision belongs to #464/#308), not requirement text.

**Live key recency (now public, key-path safe).** Add to
`libhunmin/include/hunmin_suggestion_ingest.h` (opt-in build only):

```c
/* Queue one non-secure text-key press for the next state commit.
 * layout is the active layout id; key_code is the §1.3 key namespace
 * (physical: low 16 bits of hunmin_key_event.base for HUNMIN_KEY_TEXT;
 * onscreen: 0-based keycap index in keypad row-major order).
 * In-memory only: never locks, reads/writes files, or blocks on the writer.
 * Returns 0 on accepted/ignored (not loaded, newer schema, disabled), -1 on
 * invalid arguments. */
int hunmin_suggestion_ingest_live_key(hunmin_suggestion_ingest_state *st,
                                      const char *layout, uint16_t key_code);
```

Frontends call it from the non-secure/enabled Hangul text-key path only (TSF
`keydispatch`, fcitx5/IBus key handler, Android hardware/on-screen key path),
after they have passed the OFF/secure gate; non-text keys and Latin/one-mode
keys are excluded. The handle must have been loaded/attached at startup; if
not loaded the call is a no-op and no file is created. The handle keeps a
bounded lock-free pending queue of `(layout digest, key_code, event_seq)`
(4096 events; overflow drops the newest with an internal diagnostic and does
not grow memory). Layout digest is `suggestion1:layout` first 8 bytes with
the borrowed key; the digest, not the layout string, is queued. At the next
`hunmin_suggestion_ingest_round/commit` on the writer thread under
`suggestion.lock`, drain the queue in order into the keys table: each event
increments `key_press_seq`, updates `weight += 65536` and `last_seq =
event_seq`, and uses the same 256-entry cap/eviction/tie-break as the table;
persist only the snapshot (never per key, never text). Rollback/reset/disable/
free clears the pending queue and zeroizes memory; OFF/secure produces no
queued events. The current table has no shipped caller; this API is the
caller contract, and `suggestion_state_live_key` remains the internal merge
function. The provider key-recency formula is still deferred (below); key
recency updates/tests are required now.

**Snapshots, rollback and reset.**

- Two alternating snapshots `suggestion-state-a`/`b`; valid higher
  `state_version` is current, other valid is previous; commit decays, increments
  version and writes the other slot atomically (temp, fsync, rename, dir
  fsync / `MoveFileEx(WRITE_THROUGH)`), with permissions 0700 dir/0600 files
  and `O_NOFOLLOW` on POSIX where implemented. Newer `state_schema` is left
  untouched and disables ingest/commit/provider (no personalization, explicit
  reset required). Key mismatch discards both snapshots and the ring (fresh
  epoch, fresh version 0/seq 0); model mismatch replaces both with one fresh
  snapshot for the new model (old version + 1, no rollback across models). A
  corrupt current snapshot rolls the valid previous forward as a new version;
  a corrupt previous with valid current loads current; both corrupt start fresh
  while keeping the ring under the matching key; slots/CRC/header validation
  fail closed.
- **Conflicting-process reload:** at `begin_ingest` (and before a manual
  rollback/provider attach that writes) the sink probes the two snapshot
  headers off the key path/under the lock; if disk `state_version` is newer
  than the cached handle's version, reload the newer valid state before
  applying rounds. A stale process never clobbers a newer commit from another
  frontend/process. The probe reads only headers/CRC, not the 265 KiB body
  unless reloading.
- **Rollback preserves ring consumption:** both manual and automatic rollback
  restore the previous snapshot's tables, window/history and anchors as a new
  monotonic `state_version` with `rolled_back_from = old_version` (and
  `rollback_latch=1` for automatic), **but keep the current `consumed_seq`
  (or the larger of current/restored)** so rounds already consumed from the
  ring are never re-applied after a crash/replay. Existing tests that expected
  the previous snapshot's lower `consumed_seq` update to this invariant.
  Manual rollback (`hunmin_suggestion_ingest_rollback`) requires a valid
  previous snapshot with matching schema/key/model/CRC; otherwise return
  nonzero and change nothing; it does not clear the window beyond what the
  restored snapshot carries.
- **Automatic rollback configuration:** defaults remain OFF
  (`automatic_rollback=0`, `min_selected_rounds=20`,
  `precision_limit_permille=900`, `undo_limit=0`); values are a maintainer
  ruling not decided here. Add public opt-in configuration:

```c
typedef struct hunmin_suggestion_personal_config {
    int automatic_rollback;            /* 0 default (OFF) */
    uint32_t min_selected_rounds;      /* 1..50, default 20 */
    uint32_t precision_limit_permille; /* 1..1000, default 900 */
    uint32_t undo_limit;               /* 0..50, default 0 */
} hunmin_suggestion_personal_config;

int hunmin_suggestion_ingest_configure(hunmin_suggestion_ingest_state *st,
                                       const hunmin_suggestion_personal_config *cfg);
int hunmin_suggestion_ingest_get_config(const hunmin_suggestion_ingest_state *st,
                                        hunmin_suggestion_personal_config *out);
int hunmin_suggestion_ingest_rollback(hunmin_suggestion_ingest_state *st,
                                      uint64_t now_wall_ms);
```

  Configure validates ranges (returns -1 and leaves config unchanged on
  invalid values); frontends do not tune these; tests/future rulings use the
  API. When enabled, trigger only when the window has 50 decided rounds,
  `selected >= min_selected_rounds`, and either precision below the limit
  (`kept * 1000 < limit_permille * selected`) or `undo > undo_limit`; restore
  one-step previous valid snapshot (or fresh tables with latch if none), clear
  the window, set latch, keep `consumed_seq`, and require a fresh full window +
  minimum sample before another automatic rollback (no rollback loop, one-step
  depth). Manual rollback is allowed regardless of automatic latch.
- **Reset/OFF:** reset deletes key first, then ring and both snapshots
  (writer/hook/Kotlin ordering); engine reset deletes only the snapshots, never
  key/ring; OFF stops writing/reading and reverts to base model without
  deleting files; reset returns to base/enabled-fresh and resets the cached
  ingest handle/sink so new seq-1 records ingest. Pending key queue, dirty
  state and provider view are cleared/zeroized on reset/OFF/free; key bytes are
  zeroized by the owner.

**Privacy invariants (checked mechanically).** Raw suggested/typed/previous/
final words and layout strings exist only transiently inside the writer hash
step; they never enter the engine ingest API (`hunmin_suggestion_record` has
hashes/metadata only), the ring slots (hashes only, canonical ASCII metadata
such as layout id/version), the state snapshot (16-byte keyed hashes, 8-byte
layout/model/key-id digests and numeric weights/sequences only), the provider
view (word ids/numbers only) or reader output (counts only). The state file
contains no raw word, layout id, model string, session id, path, key bytes or
key-id hex; the provider returns no hash, raw text, key or file path; ingest
never reads the personal key log and no network or export path exists. Tests
scan ring slots, both snapshots, provider outputs and reader report/meta for
synthetic words, layout/model strings, session ids, paths, 32-hex tokens, key
bytes and key ids; OFF/secure tests assert zero new files/key/records/state/
key-recency events; reset deletes key first then ring and snapshots.

### FE25-INGEST-PROVIDER

**Seam and ownership.** The core seam is the existing append-only
`hunmin_candidate_personal_state` (`HUNMIN_CANDIDATE_PERSONAL_SCHEMA =
"fe25-personal/1"`), defined in `libhunmin/include/hunmin.h` and read by
`candidate.c`; no core struct field/signature change is needed. The engine
adapter in `libhunmin/src/suggestion_ingest.c` owns the only provider
implementation (`word_metrics`, `recent_word_ids`, `key_recency`,
`calibration`). Frontends only attach/detach the provider through
`hunmin_suggestion_ingest_attach_layer/detach_layer`; they never compute
features, hashes, frequencies, decay or multipliers, never read state files,
and never call the state writer from a provider callback. Provider callbacks
are read-only: they never mutate state, acquire `suggestion.lock`, call the
writer, allocate unbounded memory, or expose raw text/hashes/key material.
`candidate.c`'s existing fail-closed rule remains: absent/disabled/corrupt/
newer-schema/key-mismatched state yields an empty overlay/public base; schema
mismatch ignores the provider; any callback nonzero/non-finite/negative
personal count/`multiplier <= 0` makes that refresh public-only; composition
and typing never fail. Provider mode suffix in `candidate_model_version` is
presentation only; record `mv`/state model use the base version
(`FE25-INGEST-SINK`).

**O(1) immutable view and threading.** A handle publishes an immutable,
heap-owned provider view containing the occupied word entries (hash → decayed
weight, `last_seq`), MRU recent ids resolved through the per-layer lexicon
reverse map, key-table entries and calibration values. The view is rebuilt
**off the key path** after `load`, `round`, `commit`, `rollback` and construct
/ lexicons reload, then swapped into the handle under a short per-handle
read/write lock that is held only for pointer access/callback lookup — never
across file I/O, state encoding or `suggestion.lock` waits. Provider callbacks
read the current view (O(1) open-addressed/sorted lookup for word metrics and
key weight; O(number of remembered MRU ids) for recent emission) with no
per-candidate HMAC, no 4096-entry table scan, no file access and no writer
lock. `live_key` queues events without the lock; the writer thread drains them
at the next state apply/commit and republishes the key view. Android's input
thread may call provider callbacks concurrently with the executor's writer
commit; it reads only the published view, while mutations/commits run on the
executor under `suggestion.lock`. On `reset`/`OFF`/`shutdown` the hook frees
the sink handle only after settled ingest and before key zeroization;
`hunmin_suggestion_ingest_free` defensively detaches every attached layer and
clears the provider pointer before freeing its context (no dangling `user`).

**Exact callback mappings.**

- `word_metrics(user, word_id, &recent, &personal_count)`: look up the
  precomputed `word_id -> 16-byte word-domain HMAC hash` map for the active
  lexicon; absent/unknown id/state returns `recent=0.0`,
  `personal_count=0.0`. `recent = 1.0` when the word is present with MRU age
  `< 500` word events, else `0.0`; `personal_count = max(0.0, weight_q16 /
  65536.0)` using the view's decayed weight (already decayed at the last
  commit anchor; no clock/I/O on the key path). The merged `present` word scan
  is replaced by this view lookup; queries with a wall time use the state
  query APIs.
- `recent_word_ids(user, emit, ctx)`: emit up to 512 MRU hashes with age `<
  500`, most recent first, resolved by the precomputed reverse `hash -> word_id`
  map to ids present in the active lexicon; deduplicate; ignore hashes not in
  the lexicon; retain no raw text. Maps rebuild at attach, after data reload,
  key change, reset or state load; a data reload requires detach/attach.
- `key_recency(user, layout, key_token, &multiplier)`: resolve the layout
  digest (same `suggestion1:layout` first 8 bytes), map the canonical token
  byte to the state key code (physical: `token & 0x7f`; onscreen: keycap index
  from the active keypad definition's row-major map), query the key table
  weight/recency `kr`, and return the multiplier. The mapping/recency formula
  lives in `suggestion_ingest.c` only; the on-screen keycap-index source is the
  shared keypad definition data owned by #463. Until #308/#464 rule the
  formula, the adapter leaves `key_recency` NULL (or returns identity `1.0`);
  absent entry, unmapped keycap or unavailable keypad data returns `1.0`
  (never fails the refresh); a genuine query failure sets the callback error
  and fails closed. Tests pin raw key-table updates, token→key-code mapping
  and the default identity; calibrated multiplier values are #464/#308 work.
- `calibration(user, surface, &score_scale, &margin_offset)`: the state stores
  raw per-surface×kind×cause `shown`/`kept`/`undo` weights (including
  `insertion` slots 40..43); the adapter's `cb_calibration` is the single home
  for turning state calibration/window evidence into a per-surface
  `score_scale` and `margin_offset`. Until #464/#308 rule the conversion, pass
  `NULL` so the engine uses scale `1.0` and margin offset `0.0`; do not invent
  a path-dependent formula in a frontend. State entries remain
  ingested/stored/queryable for the future ruling and tests.
- **Prefix frequency is state-owned and currently internal.** The prefixes
  table is updated on `kept` (`th +65536`, decayed/evicted/queryable through
  the internal `suggestion_state_prefix_weight`), but the core candidate
  scoring inputs (`DESIGN-CANDIDATE-MODEL.md` §6.1) are context, word
  frequency, recent and edit cost; `hunmin_candidate_personal_state` has no
  prefix callback and this design does not add a public struct field or a new
  scoring feature. Prefix frequency therefore remains an engine-internal
  state table for a future append-only core/provider extension and ruling;
  frontends never read it. Tests cover its update/decay/eviction/query and
  absence in provider fallback; a future consumer requires its own
  `DESIGN-CANDIDATE-MODEL.md` design step, not a frontend-side lookup.

**ABI/build contract.** Default builds (`HUNMIN_SUGGESTION_RECORD=OFF`) still
compile no suggestion code and export no suggestion symbol;
`libhunmin/include/hunmin.h` and `libhunmin/tests/abi/symbols.txt` stay
unchanged. The flagged build exports only the opt-in symbols: the existing
eight `hunmin_suggestion_ingest_*` plus the four new
`hunmin_suggestion_ingest_configure/get_config/rollback/live_key`, listed in
sorted position in `libhunmin/tests/abi/symbols-suggestion.txt` and checked by
`abi-suggestion`; no `suggestion_state_*` or provider helper leaks as a
`hunmin_*` symbol. The sink-struct callback fields and Kotlin/JNI additions
are flagged-build only; the default-build opt-out marker scan covers
`libhunmin.so`, frontends and Android classes/APK as before.

**Provider fallback/feature tests.** Unit tests cover: absent provider/state
and detached layer → public base; provider failure on any callback → public
only for that refresh; schema mismatch ignored; corrupt/newer/key-mismatched
state → fresh/empty overlay with no crash; recent window boundary at 500;
fixed recent/frequency/context/edit-cost/calibration fallback values; attach
before/after `candidate_prepare`; lexicon reload requires detach/attach; no
scan/HMAC on key path (timing/behavior); token→key mapping both surfaces;
O(1) lookup against a large synthetic table; and no provider callback returns
hashes, raw words, keys, file paths or session/time metadata.

### FE25-INGEST-FRONTEND-CONTRACT

The shared writer/engine/hook code above is #468's deliverable; the following
is what frontend tasks #461 (TSF physical), #462 (fcitx5/IBus physical) and
#463 (Android on-screen) must call. They must not reimplement any ranking,
feature, state table, hashing, decay, rollback or calibration logic.

| event / lifecycle | TSF #461 | fcitx5/IBus #462 | Android #463 |
|---|---|---|---|
| enabled startup | load session; attach engine sink/provider off key path; no timer | same; register 15 s event-loop timer only while enabled/non-secure | integration created from flag+pref; attach JNI ingest handle/provider off input path; 15 s service handler while enabled/non-secure |
| suggestion shown | write FE25 via shared C writer with base `mv`, trigger-selected fields/hashes | same | Kotlin `SuggestionRecordWriter.write`/FIFO `write` with base `mv` |
| boundary/space/focus/close/mode switch/selection | settle via `round_boundary`/`settle`, then `HUNMIN_SUGGESTION_HOOK_INGEST()`; no timer | same, plus timer tick calls `HUNMIN_SUGGESTION_HOOK_TIMER_TICK()` | settle + `ingest()`/`timerTick()` FIFO commands; `onFinishInput` ingest |
| secure entry/leave | call `HUNMIN_SUGGESTION_HOOK_SECURE(1)` before field text, `SECURE(0)` on leave; timer absent/suppressed | same; cancel/resume event-loop timer on secure | `setSecureField(true/false)` FIFO; cancel/resume handler timer; no live key in secure |
| live key recency | call `hunmin_suggestion_ingest_live_key(handle, layout, key_code)` on non-secure text keys only | same | JNI live-key wrapper on input thread, non-secure text keys only |
| reset / disable / OFF | session reset + `hunmin_suggestion_frontend_reset()` / detach sink; reset deletes files; OFF keeps files and returns base | same | FIFO `reset` (also frees JNI handle/clears model) / `setEnabled(false)` (settles, zeroizes in-memory, keeps files, frees JNI handle); reset UI uses it |
| session end | `HUNMIN_SUGGESTION_HOOK_SHUTDOWN()` settles pending `unknown` and ingests once | same | FIFO `shutdown()` settles pending `unknown`, ingests, frees handle, shuts executor |

Frontends keep candidate presentation/selection policy per #308; ingest is
never called from the composition key path before the boundary/delivery rules
of §467.2, and provider reads never block on the C/Kotlin writer. The Android
JNI additions needed for #463 are wrappers over the public ingest API
(`attachLayer`, `detachLayer`, `liveKey`) plus the single handle accessor;
default-OFF APK classes still contain no ingest/writer markers.

### FE25-INGEST-VERIFY

**Tests and placement (no new ctest registration).** Expand the existing
targets; measure `tools/ci-time-budget.sh build` before and after the
expansions and before pushing (budget is a required check; no new `add_test`
is needed, so the inner-loop/slow budgets should move only by the expanded
case time). The `suggestion-ingest-test` target is built only under
`HUNMIN_SUGGESTION_RECORD=ON`; default-build `suggestion-optout` and
`suggestion-optout-android` stay the marker guards.

- `suggestion-state-selfcheck`: update rollback tests to assert preserved
  `consumed_seq` on manual/automatic/no-previous rollback; add config
  validation/defaults, window/precision trigger limits and latch/no-loop,
  live-key queue drain/cap/eviction/ordering and no I/O, decay half-life and
  backward jump, eviction/caps/window/calibration insertion slots, snapshot
  newer/key/model/corrupt paths, and a state-snapshot scan for raw synthetic
  words, layout/model strings, session ids, paths, key bytes and tokens.
- `suggestion-ingest-test`: end-to-end ring→engine sink→state→header/slot drop
  through the shared writer/session with real engine sink adapter; one
  `state_version` increment per multi-round transaction; failed
  `finish_ingest`/retry, crash-after-finish-before-header replay, header
  advance-before-zero no-reingest; partial/overwritten/expired/not-shown/
  pending-round walk and counters; invalid round atomic reject (no state or
  consumed_seq change); stale/reset/disable/re-enable/model-change handling;
  multi-process reload/merge and no double ingest; config/manual rollback;
  key-recency queue and provider token mapping; provider O(1)/fallback,
  attach/detach lifetime, no dangling user, no raw text in state/provider;
  and OFF/secure no file/key/state creation.
- `suggestion-ring-test`: transaction begin/finish callbacks, abort/commit
  failure leaves header/slots untouched, header-first clear ordering, drop
  counter semantics, `not-shown` standalone handling, pending FIFO, overwrite/
  stale equilibrium.
- `suggestion-hook-test`: engine-sink attach/reset/detach lifecycle, timer 15 s
  and suppression in OFF/secure, secure-entry settle+single ingest, session
  end settle+ingest, reset/disable freeing sink before key zeroize, live-key
  gate; provider handle exposure.
- `candidate-model-test`: provider callback fallback/feature values and
  attach/refresh behavior pinned against the adapter contract (existing fake
  provider tests remain; identity key_recency/calibration defaults; no
  blocking/regression on provider reads).
- Android `SuggestionRecordWriterTest` (existing Android unit tier) and
  instrumentation where available: FIFO/epoch ingest stale filtering, reset
  frees/clears JNI handle and fresh seq-1 ingests, generated sink calls JNI
  synchronously without nested executor deadlock (inline/direct executor test),
  secure/disable timer and live-key suppression; device secure-field/OFF
  round stays `[device]`.
- `suggestion-record.py --selfcheck` / `suggestion-record-vector`: update
  reader expectation that slots with `seq <= ingest_seq` are stale after a
  header-first zero crash; add no new fixture fields unless a schema change is
  ruled (none here). `tools/check-suggestion-optout.py` scans default builds,
  flagged build marker cleanliness, and Android default classes/APK.

**Docs and REQ-MAP plan.** Implementation updates `docs/REQ-MAP.md` honestly
without changing requirement text: FE25's implementation/verified-by cells
point to the new symbols (`hunmin_suggestion_engine_sink_ingest`,
`hunmin_suggestion_engine_sink_*` transaction callbacks,
`hunmin_suggestion_ingest_live_key/configure/get_config/rollback`, hook
attach/reset helpers, Kotlin sink transaction/reset/JNI), the existing test
ids (`suggestion-ingest-test`, `suggestion-state-selfcheck`,
`suggestion-ring-test`, `suggestion-hook-test`, Android unit) and the updated
design sections; FE24's implementation/verified-by points to the provider
view/fallback contract and tests where applicable. Update the design doc's
status/implementation note, `docs/architecture.md` only if its seam description
names the old per-round sink, and run `tools/docs-lint.py --build-dir build`,
`tools/req-map-check.py`, `tools/wiki-lint.py`, `tools/doctor.py libhunmin/data`,
`tools/check-suggestion-optout.py` and `tools/ci-time-budget.sh build` before
pushing. No requirement text, layout data, candidate artifact or B11 packaging
changes.

**What remains a maintainer ruling or another issue.** (1) #308 show/select
policy: shown count, exact-entry visibility, margin threshold, selecting key
and UI; FE24/FE25 defaults remain provisional. (2) B11 licence/AI-Hub
provenance and artifact packaging: no candidate data asset committed/installed
until ruled. (3) Calibration formulas and key-recency multiplier parameters,
plus the automatic-rollback precision proxy/limit/minimum-selected/undo
thresholds enabled by the new config API: default remains OFF/identity until
the maintainer rules; #464 owns measurement/fitting on public training data and
#308 owns policy; the adapter locations are fixed here. (4) Device secure-field
and opt-out rounds on Android remain `[device]`, and frontend presentation/
surface wiring and tests belong to #461–#463; #468 owns only the shared
engine/state/sink/provider/hook contracts and shared tests.
