# DESIGN-OFFER-RECORD — shared candidate offer record and personal state

Status: **design proposal for FE25 / issue #428, revision 3, 2026-12-20. No code,
no requirement text and no ruling is changed here.** Requirement text lives once in
`docs/SPEC-FRONTEND.md` §FE25 (`docs/REQ-MAP.md` row FE25); this document is the
mechanism: one record/ring/key/session format, its C and Kotlin writers, its
reader, and the engine-owned personal state the ring feeds. The candidate model
is FE24 / #456, its show/select policy is #308, press geometry/records belong to
#367/KP26. Numbers marked *proposal* are design choices, not measurements.

## 1. One record schema

A record describes **one shown candidate** in one offer round. A round showing
`on` candidates (1..8) writes `on` records sharing `oid`, differing in `rk`. A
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
| `ki` | string(16) | lowercase hex | key_id (first 8 bytes of HMAC `offer1:key-id`), so an archived line names its key epoch |
| `seq` | number | uint64 ≥1 | ring-assigned monotonic record sequence |
| `s` | string(20) | `YYYY-MM-DDTHH:MM:SSZ` | session id, exactly the key log's `meta.started` |
| `wt` | number | uint64 ms | wall clock UTC at offer (expiry/time-split basis) |
| `t` | number | uint64 ms | monotonic ms since the shared session origin at offer |
| `dt` | number | uint64 ms | offer→final outcome event (word boundary for `kept`/`dismissed`/`retyped`, undo press, switch, or close); `18446744073709551615` while pending or unknown-time |
| `sd` | number | optional uint64 ms | offer→selection (ms); present iff a selection occurred, including a selected-uncommitted `pending` record |
| `lat` | number | uint64 µs | candidate computation latency (see §1.3) |
| `mv` | string(1–48) | ASCII | model/rules version identifier |
| `sf` | string | `physical` \| `onscreen` | surface |
| `fe` | string | `tsf` \| `fcitx5` \| `ibus` \| `android` | producing frontend |
| `lay` | string(1–31) | layout id | Hangul layout id; on screen it is the keypad definition id (FE20), never a desktop id substituted for it |
| `llay` | string(1–31) | optional | Latin layout id; omitted when none |
| `mode` | string | `hangul` \| `latin` | logged mode at offer |
| `ok` | string | `completion` \| `typo` | offer kind |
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
| `rk` | number | uint8 0..7 | candidate rank in the offered round |
| `on` | number | uint8 1..8 | candidates shown in the round |
| `oid` | number | uint64 | offer-round id, monotonic per session |
| `shown` | number | 0 \| 1 | 1 rendered; 0 computed-but-suppressed (`oc=not-shown`) |
| `oh` | string(32) | lowercase hex | HMAC keyed hash of offered candidate word (`offer1:word`) |
| `th` | string(32) | lowercase hex | HMAC keyed hash of the layer's composing typed word at offer (`offer1:prefix`) |
| `ph` | string(32) | optional | HMAC keyed hash of preceding committed word (`offer1:word`) |
| `fh` | string(32) | optional | HMAC keyed hash of final word at outcome (`offer1:word`) |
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
| `pending` | written at offer, `shown=1`, unsettled. `sd` absent = open unselected; `sd` present = selected-uncommitted (a candidate was chosen, word still composing) | sentinel | absent (unselected) or offer→selection (selected) | absent | excluded from state and round counts; its whole round is not ingested until settled; expired after 1 h |
| `kept` | selected and the word boundary was reached without undo | offer→word boundary | offer→selection | absent (= `oh`) | intended label `oh`; positive update |
| `dismissed` | round closed without selection and typed word did not change (`final hash == th` when observed, or explicit window close without edit) | offer→close | absent | absent | `oh` negative; no final-word claim |
| `retyped` | no selection and final observed word hash != `th` (including typed-to-`oh`) | offer→boundary | absent | final word hash | `fh` intended, `oh` not intended; negative `oh`, positive `fh` |
| `backspace-undone` | selected-uncommitted candidate was removed/reverted by BackSpace before the word boundary | offer→undo press | offer→selection | reverted typed word if observed, else omitted | `oh` not intended; `fh` intended if present; negative `oh`, positive `fh` if present |
| `not-chosen` | non-selected candidate in a round where another candidate was selected (settled at selection) | offer→selection | absent | absent | no training; counted as a shown non-selection, not a dismissal |
| `mode-switched` | language mode changed before a clear outcome | offer→switch | offer→selection if selected before switch, else absent | absent | no labels, no training |
| `unknown` | no boundary observed (session end, process loss, entering a secure field, unobservable final word) | offer→last known time or sentinel | offer→selection if selected before transition, else absent | absent | no labels, no training |
| `not-shown` | `shown=0` suppressed candidate; written immediately final | `0` | absent | absent | excluded from all outcome/round/state counts |

**Lifecycle.** At offer each shown candidate is a `pending` record with
`shown=1` and no `sd`. Selection is **not** a final settlement and does not write
`kept`: the chosen record stays `pending` with `sd` set to offer→selection
(selected-uncommitted), and the round's other records become `not-chosen` with
`dt` = offer→selection. The whole round remains unconsumed by ingest while any
member is `pending`. At a reached word boundary (word commit/space, or a focus
change that flushes/delivers the word) a selected-uncommitted record becomes
`kept` with `dt` = offer→word boundary and `sd` preserved; an unselected pending
round is settled `dismissed` or `retyped` from the observed final word hash
(`unknown` when the final word was not observed). **Session end/process loss is
not a word boundary:** a still-pending record (selected or unselected) settles
`unknown` with `sd` preserved if selected (§467.2). If BackSpace removes/reverts a
selected-uncommitted candidate before the word boundary, the pending record
becomes `backspace-undone` with `dt` = offer→undo press and `sd` preserved;
`not-chosen` records stay `not-chosen`. A mode switch before settlement settles
selected-uncommitted as `mode-switched` with `sd` preserved and unselected
`pending` as `mode-switched`; a secure-field transition settles the pending record
from the previous field (selected or not) as `unknown` with `sd` preserved if a
selection had occurred and no `fh`, then suppresses recording. A newer offer round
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
counts by `oc`, and round counts by `oid` (`rounds_shown`, `rounds_selected` =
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
`ep` equal to the derived value; `eu=none` ⇒ `ei=255, ew=0, ep=none`; `typo`
with known cause ⇒ `eu!=none` and `ed` 1–2. `gm` is allowed on completion and
typo alike (the guard applied is recorded whatever the offer kind; 0 means no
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
byte strings `offer1:word`, `offer1:prefix`, `offer1:key`, `offer1:layout`,
`offer1:key-id`, `offer1:model` (no trailing NUL in the label) and the payload
may be empty. Payloads: word/prefix = exact UTF-8 of the
engine's string (precomposed Hangul in the data files) with no normalisation or
case folding; `th` hashes the layer's composing word at offer (finished prefix
plus in-flight preedit as the engine renders it) under `offer1:prefix`;
`offer1:key` = layout id UTF-8 || 0x00 || key code uint16 little-endian;
`offer1:layout` = layout id UTF-8 (first 8 bytes used as digest);
`offer1:key-id` = empty payload (first 8 bytes = `key_id`);
`offer1:model` = `mv` ASCII (first 8 bytes = model digest). The reader and both
writers implement the same tags; fixture vectors include standard HMAC-SHA-256
vectors and test-key token vectors.

**Key identity and key-code namespace.** `key_id` everywhere (ring header raw
bytes at offset 52, record `ki` as its 16 lowercase hex chars, state header
offset 48, fixtures) is the first 8 bytes of `HMAC-SHA-256(key,
"offer1:key-id\0")` — never a raw key prefix. The uint16 key code used in
`offer1:key`, `kh` and the state `keys` table lives in one namespace per `lay`:
for physical surfaces it is the low 16 bits of the shared `hunmin_key_event.base`
for text key events only (`id == HUNMIN_KEY_TEXT`, `base <= 0xFFFF`; non-text keys
are excluded); for `onscreen` it is the 0-based keycap index in that keypad
definition's row-major cell order (`KeypadModel` order; keys with no character or
jamo output excluded). The state `keys` layout digest is the first 8 bytes of
`offer1:layout` over `lay` UTF-8.

## 2. Keyed hashing, security and threat model

**Security boundary stated plainly.** The key and the hashed data live in the same
private directory. Hashing protects a leaked ring, state snapshot or report that
does not include `offer-key`; it does **not** protect against a same-account or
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
32 bytes, `fsync`, rename to `offer-key` (POSIX; `O_CREAT|O_EXCL` temp plus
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
only the offer files (the shared `~/.local/state/hunmin` dir may remain for the
key log); Windows uninstall removes the offer files under `%LOCALAPPDATA%\hunmin`.
Key buffers are zeroized on close/reset; key-id/header checks compare in constant
time.

**Private directories and opt-in.** Linux `$XDG_STATE_HOME/hunmin` (default
`~/.local/state/hunmin`), Windows `%LOCALAPPDATA%\hunmin`, Android
`context.filesDir`. Two gates default off: build flag `HUNMIN_OFFER_RECORD`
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
files. Entering a secure field first settles any pending non-secure offer
(selected-uncommitted, preserving `sd`, or unselected) as `unknown` with no
`fh`, then suppresses. Leaving it does not retroactively log the field. Each
frontend has a unit test that types in a secure field and asserts zero new
records/state/key.

**What validation must attack.** (1) A ring from known synthetic words contains
none of those UTF-8 bytes, and no word length beyond bounded metadata. (2) One
changed token byte or another key changes all 128 bits and fails key/state
compatibility. (3) Default build contains no marker strings (`HUNMIN_OFFER_RECORD`,
`offer-key`, `offer-ring`, `HUNROF01`); flagged build with switch off creates no
file/key/timer. (4) Report/meta contain counts only (allowlist in §4). (5) Key
creation race across two Linux processes and Windows multi-process TSF leaves one
key and one consistent ring. (6) Secure-field suppression on all four frontends.
(7) Permissions 0700/0600 on Linux and ACL/path behaviour on Windows/Android;
Android `allowBackup="false"` regression.

## 3. Bounded ring: layout, sizing, ingest and crash safety

**Size/timer revision (issue #467, §467.3).** The merged code uses `RING_SLOTS =
512` and `INGEST_TIMER_MS = 60000`; §467.3 changes the ring to schema 2 with
`RING_SLOTS = 1024` (1,048,832 bytes = 1.0 MiB ring, ~1.51 MiB with state) and
the timer to 15,000 ms after measuring the ~95 % offer rate. Every formula below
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
| 0 | 8 | ASCII | magic `HUNROF01` |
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
| 52 | 8 | bytes | key_id = first 8 bytes of HMAC `offer1:key-id` (same bytes as record `ki` hex and state `key_id`) |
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

**Size justification (schema 1, superseded by §467.3).** Sizing counts **candidate
records**, not rounds. At the measured public proxy (0.16 %–5.2 % of keystrokes,
`engine-measured` in `docs/INTENT-RANKING.md` §5) 5,000 keys/hour × 5.2 % ≈ 260
rounds/hour (~4.3/min); with worst-case `on=8` that is 2,080 records/hour
(~34.7/min), so 512 slots hold ~14.8 min continuously at `on=8`, or ~118 min at
`on=1`, and absorb a 2× burst for ~7 min. With a 1-candidate conservative default
until #308 rules, capacity is ~118 min of heavy input; TSF boundary-only ingest
still needs a boundary gap under ~14 min at `on=8` not to lose records. These are
*proposals*; the measurement question (§8) fixes them after real offers exist.
`RING_MAX_AGE_MS = 3,600,000` (1 h) and `INGEST_TIMER_MS = 60,000` (60 s) remain
proposal constants.

**Expiry basis.** Expiry uses `wt` (wall UTC ms at offer) and the header's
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
`(seq-1) % 512`: if the slot holds a valid live record `seq_old = seq - 512` (the
oldest live record), it is overwritten, `dropped_overflow++`, and `ingest_seq`
is raised to `seq_old` so the gap is visible and never re-read; a pending record
overwritten there is dropped. Outcome rewrites keep the same `seq`/slot. Rounds
are written consecutively (`oid` contiguous, `rk` 0..on-1). Ingest under lock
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

**Stale settle.** `settle(seq, ...)` reads the slot at `(seq-1) % 512` under lock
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
header with `write_seq` advanced (and `fsync` on boundary/ingest, not per offer).
A crash between leaves a slot with `seq > header.write_seq` that is uncommitted:
on open it is ignored (and overwritten when that slot is next used), so at most
the last offer is lost and no committed record is referenced by a missing header.
Headers are written alternately: choose the old-other position, increment
`generation`, write, so a torn header leaves the previous valid generation. On
open the valid header with the highest generation wins; if both fail CRC, scan
valid slots (CRC/seq/index/key checks), set `write_seq` to the highest valid seq,
cursor from it, `ingest_seq` to `max(0, write_seq - 512)` and count a corrupt
header, preserving all recoverable records and counters as far as possible. A
slot write is one fixed-size write; torn slot fails JSON/CRC and is ignored, never
misread. Ingest ordering: engine state commit (temp file write + fsync + rename +
dir fsync / `MoveFileEx` write-through) first, then ring header `ingest_seq` and
slot zeroing; state carries `consumed_seq` and re-ingest skips sequences already
applied, so a crash between cannot double-apply or lose an update.

**Locking.** One lock file `offer.lock` in the private directory serializes key
creation/reset, ring append/settle/ingest and state load/commit/rollback across
all processes on the host: POSIX `flock`/`fcntl` exclusive; Windows `LockFileEx`
with timeout. State ingest/commit happens under the same lock (the ring is read
and state advanced without releasing it). Reader takes a shared lock for a
consistent snapshot (POSIX shared flock, Windows shared `LockFileEx`), retrying
briefly; on failure it reports the error, never partial counts. If a writer
cannot get the lock within a short timeout, it skips that offer write and returns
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
monotonic µs origin. `trace_session` (when compiled in) and `offer_session`
adopt this one object; if the key log opens later it uses the already-created id
and origin, and if the key log is off the offer path still has the same id/clock
shape. Android `TraceSession` already provides this and the Kotlin writer uses
it. If a process restarts within the same wall-clock second, `started` repeats;
readers disambiguate sessions by `(s, wt, t)` and do not claim `s` alone is
globally unique (trace-spec keeps the 20-char format). The origin is 64-bit
monotonic **µs**; record ms fields are floor-divided from µs differences:
`t = (now_us - origin_us)/1000`, `dt = (event_us - offer_us)/1000`,
`sd = (selection_us - offer_us)/1000`; `lat = end_us - start_us` stays µs; the
personal key log's `t` stays ms from the same origin (divide by 1000, floor). `wt`
is UTC wall ms at offer. Timers are runtime owned: fcitx5/IBus event-loop timers,
Android handler while the service is alive, TSF boundary-only (no timer); OFF or
secure suppresses the timer. The ingest triggers are listed in §3.

**Shared C writer (`frontends/common/offer/`).** Compiled under
`HUNMIN_OFFER_RECORD`. One implementation owns record/ring/key/session encoding
only: `offer_schema` (canonical renderer, CRC-32, HMAC), `offer_ring` (byte
layout, lock, slot write, settle, ingest enumeration), `offer_key` (CSPRNG, atomic
create/load, 32-byte validation, zeroize), `offer_session` (wrapping the shared
session). The frontend supplies surface, frontend, layout ids, mode and the
engine-computed offer/feature fields; raw words are passed only transiently for
hashing and never written. Proposed internal surface (not ABI):

```c
int  hunmin_offer_write(hunmin_offer_session *s, const hunmin_offer_input *in,
                        uint64_t *out_seq);
int  hunmin_offer_settle(hunmin_offer_session *s, uint64_t seq, int outcome,
                         uint64_t dt_ms, uint64_t sd_ms, const char *final_word_utf8);
int  hunmin_offer_ingest(hunmin_offer_session *s, const hunmin_offer_engine_sink *sink);
int  hunmin_offer_hash(const uint8_t key[32], const char *domain,
                       const char *utf8, uint8_t out[16]);
```

Errors (`ENOSPC`, read-only dir, corrupt/foreign key, lock timeout, encode failure,
invalid input) return nonzero, bump the relevant header diagnostic (when the lock
was held) or the per-process skipped counter, and never break input; no exception
crosses the Android input path. Ingestion calls the engine sink for model/state
updates; the shared C code does **not** implement table updates, decay, eviction
or rollback.

**Kotlin writer.** `OfferRecordWriter` in `org.hunmin.ime` implements identical
canonical bytes, CRC, HMAC (`javax.crypto.Mac`), ring header/slot layout, key
atomic create/load, lock (`FileChannel.lock` or lock file), and
`write/settle/ingest` semantics, using `TraceSession` for id/clock. It owns no
model logic: ingest enumerates/validates records and calls the engine through
JNI; state tables/decay/rollback live only in `libhunmin`. Every file/JSON
operation is wrapped so failures disable recording rather than crash the IME.

**Fixture.** `tests/offer/vector.json` pins the schema and both implementations:

```json
{"schema":1,"test_key_hex":"…32 bytes…",
 "hmac_vectors":[{"domain":"offer1:word","payload":"…","tag":"…"}],
 "cases":[{"name":"…","input":{…logical fields plus raw offered/typed/prev/final words…},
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
(may use cJSON on the test side) and Android `OfferRecordWriterTest` both parse
this file and must reproduce the canonical lines, ring header/slot bytes and the
rejections exactly. The production writer never reads the fixture.

**Reader.** `tools/offer-record.py` is the one reader; `tools/offer_schema.py`
holds the field/table contract and parses the C/Kotlin writer field lists.
Usage: `tools/offer-record.py --ring <path> [--key-log <path>] [--json]
[--out <dir>] [--selfcheck]`. It is count-only: it never prints text, tokens,
session ids, paths, timestamps (beyond quantiles), or key ids. Optional
`--key-log` joins by `s == meta.started` and reports counts only; press-stream
geometry joins belong to #367's own tools, not this reader. `--out <dir>` writes
`report.json` and tool-written `meta.json`: allowlist exactly schema/tool
versions, input sha256 and byte sizes, method, source (`tools/offer-record.py`),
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
alternating snapshots `offer-state-a` and `offer-state-b`; the valid snapshot with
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
| 56 | 8 | bytes | model_digest (`offer1:model`, first 8 bytes) |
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

One snapshot is 265,616 bytes; two snapshots plus the 524,544-byte ring total
1,055,776 bytes (~1.01 MiB). `win_head` is the next write index modulo 50;
`win_count` is min(50, decided rounds recorded since reset/rollback). Each newly
ingested decided **round** writes one entry (one per `oid`, not per candidate):
selected-and-kept ⇒ 1, selected-undone ⇒ 2, dismissed ⇒ 3, retyped ⇒ 4;
`not-chosen`, `not-shown`, ambiguous/mode-switched/unknown rounds do not enter.
Writing overwrites the oldest entry when `win_count==50` and increments
`win_head = (win_head+1)%50`. The window is the source for the accepted-precision
trigger; its counts are scanned from the 50 entries on demand, not stored as
aggregates. Weights are **signed** int32 Q16.16 (1.0 = 65536),
saturating at `INT32_MIN`/`INT32_MAX`; proposed update magnitudes (engine model
parameters, not format): `kept` +1.0, `dismissed` -0.25, `retyped`/`backspace-undone`
-0.5 on `oh`, +1.0 on the final word when labelled. Rounding on decay is half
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
final); word/prefix/MRU updates use §1.2 labels: `kept` increments `words[oh]`,
`prefixes[th]`, pushes `oh` into MRU (`word_event_seq++`); `dismissed` applies
negative `words[oh]`; `retyped`/`backspace-undone` negative `oh` and positive `fh`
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
disable offer path and personalization until explicit reset (never overwrite a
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
inside the captured keycap. FE25 supplies labels at word/offer level: an accepted
correction (`oc=kept`) gives `oh` as the intended-word label; `retyped`/
`backspace-undone` give `fh` when observed; `cause` + `eu`/`ei`/`ep` + `gm` +
surface/layout give error class/position to count wrong-key-captured shapes
(neighbour, ㅂ→1, ㅠ→space) apart from omission or engine no-answer. Joining by
session `s` and `t`/`wt` with the key log and press stream gives time-to-outcome,
glance/selection latency and recovery cost; that press-stream join belongs to
#367's tools, not to the offer reader.

FE25 adds **no per-press fields**. Pointer count/ids, press duration, pressure,
contact size/shape and any intended-key marker belong to the press-record schema
(#367/KP26), not the offer record. Per-key neighbour confusion still needs a
press-level intended label or an on-device aggregation that stores no plaintext;
the offer record gives word-level labels and class/position counts, not
`P(recorded neighbour | intended key)`. That boundary is recorded so neither
issue creates a second home.

## 7. Verification plan (for implementation)

All tests are cheap Python/C/Kotlin units; run `tools/ci-time-budget.sh build`
before adding any ctest registration. After implementation, update the FE25
REQ-MAP implementation/verified-by cells (currently `none`).

| check | tree fact | registration |
|---|---|---|
| schema/writer bytes | C writer reproduces `tests/offer/vector.json`: all record cases, max-length line, HMAC vectors, ring headers/slots, both header generations, torn slot/header recovery, negative cases; Android `OfferRecordWriterTest` reproduces the same bytes/rejections | ctest `offer-record-vector` (tier-A, Python + C target); Android tier E1 |
| ring/key crash and concurrency | torn slot ignored, alternating-header recovery, stale settle never overwrites, full/overflow/gap/`ingest_seq` advancement, expired pending, two Linux processes share lock/key/ring; key missing/partial/corrupt recovery; permissions 0700/0600 | ctest `offer-ring-test` (tier-A) + Linux process test; Windows/Android path tests where runnable |
| reader selfcheck | `tools/offer-record.py --selfcheck`: every outcome including pending/mode-switched/unknown/not-chosen/not-shown, round vs candidate share/precision, overflow/expired/torn, newer-schema refusal, report/meta allowlist scan (no words, any 32-hex token, session id, path, key id) | ctest `offer-record-selfcheck` (tier-G) |
| opt-out/security | default build marker scan (`HUNMIN_OFFER_RECORD`, `offer-key`, `offer-ring`, `HUNROF01`) for fcitx5, IBus, TSF/Windows, Android release; flagged build with switch off creates no dir/key/ring/state/timer; secure-field suppression on all four frontends; Android `allowBackup=false` regression; reset deletes key+ring+state and returns engine to base | ctest `offer-optout` (tier-C) + Android unit |
| state format and owner | state byte layout/decay/eviction/calibration/window vector test in `libhunmin` (no Kotlin state writer); C-written state consumed by engine; Android/JNI engine consumption test; window ring slide/evict/full/min-selected/rollback-latch cases; bounds/eviction/reset/rollback/newer-schema/key-mismatch/corrupt-previous cases; state file confirms no raw words/layout strings | ctest `offer-state-selfcheck` (tier-G) + Android/JNI unit |
| semantics | multi-candidate selected/not-chosen/dismissed, selected-uncommitted stays `pending` and is not ingested/trained before the word boundary, `kept` `dt`=boundary and `sd`=selection, selection then BackSpace undo timing (`dt`/`sd`/`fh`), round waits in ingest, `shown=0/not-shown`, expiry across process restart/new session, intent-label combinations, accepted precision proxy trigger off by default/latch | covered in reader/ring/state tests |
| adaptive/time-split data protocol | reader/state selfcheck asserts split by `wt`, later slice never fed to adaptation/training, existing key log never read by ingest; real adaptive improvement measurement on later time-separated input is `[person]`/pending once data accumulates, per §5 metrics | part of `offer-record-selfcheck`/`offer-state-selfcheck`; measurement outside repo |
| budget | measure `tools/ci-time-budget.sh build` before registering; if a registration pushes the inner loop, trim cases rather than dropping coverage | manual + CI timing |

## 8. Open questions

1. **Live offer-rate sizing (N8; resolved by #467 §467.3, measurement remains).**
   The measured ~95 % offer rate makes 512 slots fill in ~6.5 min at 5,000 keys/h
   and `on=1`; §467.3 chooses ring schema 2 with 1024 slots (1.0 MiB), a 15 s
   timer, and the FE25 ingest sink/provider contract. Live producer runs still
   record offer rounds/hour, `on`, boundary gaps and timer firing rates for #464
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
5. **Key hardening.** Whether Windows/Android wrap `offer-key` with DPAPI/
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
| **B4** shared session/locking | §4 adds `frontends/common/session/` shared C session/clock independent of `HUNMIN_TRACE` with exact 20-char `started` (Android `TraceSession` parity, same-second limitation named); §3 adds one `offer.lock` covering key/ring/state, Windows `LockFileEx`, shared reader lock, stale-settle rules and durable write ordering/fsync. |
| **B5** state format/owner | §5 makes `libhunmin` the single state owner (no Kotlin state logic, JNI/engine callback seam), gives exact fixed-byte layout/offsets/CRC, signed int32 Q16.16 weights, u64 `last_seq`, global decay model and calibration index mapping, eviction/MRU/key order, live key recency persistence/reset/OFF/secure behaviour, invalid-state/model/key cases, and defers extra model tables explicitly to #456 under a state schema bump. |
| **B6** schema/format completeness | §1.1/§1.3 pin canonical charset/round-trip validation, CRC-32/IEEE exact coverage, all enum/consistency rules, cause precedence, `ed` semantics, error-unit rules, feature scales/sentinels, HMAC message/domains/truncation/key-id/layout/model/key hashes; §3 gives the byte-level ring header/slot table, slot framing/padding, header recovery and stale-settle validation; §5 gives state byte layout; the fixture includes positive/negative/HMAC/ring/header-recovery vectors. |
| **B7** ring capacity | §3 resizes to 512 slots × 1024 bytes (512.25 KiB ring) and recomputes capacity by candidate record at `on=8` (~14.8 min continuous, ~7 min at 2× burst, ~118 min at `on=1`), states the 1-candidate conservative default, and fully specifies full/overwrite/gap/`ingest_seq`/pending-walk/stale-settle behaviour. |
| **N1–N8** | `lat` start/end and µs/uint64 saturation (§1.3), u64 `t`/`dt`/`sd`/`oid` sums, state size updated for u64 seq (~1.01 MiB total), `kh` rare-key identity and per-record `ki` key-id added, exact 20-char `started` with collision note, reader allowlist and provenance source/method/exclusions/limits plus count-only/press-tool split, Windows/Android/TSF opt-out and permission tests, ingest error/exception isolation and off-key-path state loading, and concrete offer-rate measurement items in §8. |


## Design review response (2026-12-20, revision 3)

All three remaining blocking items and the FE25 data-protocol gap were accepted;
no blocking disagreement remains.

| item | change in revision 3 |
|---|---|
| **B1** selected-uncommitted / ingest triggers | §1.2 now leaves a selected candidate `pending` with `sd` set (selected-uncommitted) until the word boundary; `kept` is written only at the boundary with `dt = offer→word boundary` and `sd = offer→selection`; BackSpace/mode-switch/secure/unknown transitions act on the `pending` record. `not-chosen` is settled at selection, but §3 ingest consumes a round only when every member is final, so the selected-uncommitted round cannot be ingested or trained early and undo cannot go stale. §3 restores the explicit eight-trigger ingest list (word commit/space, focus change, window close, mode switch, selection of earlier settled rounds, secure-field entry, session end, 60 s timer; TSF boundary-only, OFF/secure suppress timer). `not-chosen`/`backspace-undone` stale-settle transitions updated. |
| **B5** sliding window | §5 replaces the aggregate `win_*` counters with a fixed 50-entry window table at offset 265,216 (50 × 8 bytes, outcome code per decided round) plus `win_head`/`win_count`; one entry per decided `oid` round, update/overwrite/eviction rules defined, state size updated to 265,616 bytes (~1.01 MiB total with ring). Rollback trigger now reconciles the window wording: 50 decided rounds, minimum 20 selected rounds (proposal), precision = kept/selected and undo count scanned from the window; rollback clears the window/latch. |
| **B6** key_id contradiction and clarifications | §3 ring header offset 52 now defines `key_id` as the first 8 bytes of HMAC `offer1:key-id`, identical to record `ki` hex and state header offset 48; fixture requires all three to agree. `gm` is allowed on completion records too (no forced zero); `mr` outside the 500-word window is canonically bit-clear + `4294967295` (no larger-age representation); key-code namespace defined per `lay` (physical: low 16 bits of `hunmin_key_event.base` for text keys; onscreen: 0-based keycap index in keypad model order). |
| **FE25 data protocol / time split** | §5 restores the data-protocol and Correction 2 statement: ring/state are personalization data, not training/evaluation data; existing key log is reference/evaluation only, never training and never read by ingest; training on public/new data; evaluation on a `wt`-separated later slice never trained on; adaptive improvement measured per version against OFF/previous/majority with the named metrics and rollback; §7 adds an adaptive/time-split verification row. |
| **Non-blocking notes** | Windows `MoveFileEx` replace only after lock confirms no valid key; canonical ISO/µs→ms floor conversion stated and key-log `t` stays ms; append slot-before-header crash loss bounded to the last uncommitted offer; all records older than 1 h (pending or final) expire and are never ingested; backward-clock expression uses `effective_now = max(last_wall_ms, current_wall_ms)`; IBus password marker noted for exact-constant verification; ingest/semantics/state test rows updated for selected-uncommitted, round wait, window and time split. |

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
old snapshots decode with the same meaning, `offer_state_calibration(st, surface,
kind, cause, ...)` keeps 0..9 and accepts 10 for insertion (with the mapping
above), and `cause_index` maps `insertion` to 10. Tests pin: old snapshot bytes
decode and query unchanged; an ingested `insertion` record increments only slot
41 (physical typo) or 43 (onscreen typo); slots 40/42 and 44..63 stay zero;
old indices 0..39 are not written by insertion.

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
- C (`offer_schema.c`), Python (`tools/offer_schema.py`), Kotlin
  (`OfferRecordWriter.kt`), reader validation, and fixtures implement the same
  branch. No engine `first_error` contract change is needed; `candidate_first_error`
  keeps 0..len(T).

**Guard field `gm` (resolves docs-vs-writer mismatch).** The FE25 record field is
the mapped record mask, not the engine guard value:

- FE25 `gm` accepts only `0x0001` (distance-0-first applied) and `0x0002`
  (suppress-when-valid applied); other bits rejected (`GM_BITS = 0x0003` in C and
  Python, same in Kotlin/fixture).
- Engine values are a different namespace: `HUNMIN_CANDIDATE_GUARD_DIST0_FIRST_ACTIVE
  = 1`, `DIST0_FIRST_ENTRY = 2`, `SUPPRESS_VALID_ACTIVE = 4`.
- Mapping for an offered row: `gm = 0; if ((candidate_guard(i) & 2) ||
  (candidate_list_guard(l) & 1)) gm |= 0x0001; if (candidate_list_guard(l) & 4)
  gm |= 0x0002;`. Never OR/copy raw engine bits (bit 4 would fail validation).
  With the current engine, list bit 1 marks all offered rows of a guarded round
  with `0x0001`; `0x0002` can appear on a row only if a producer marks
  suppress-valid on an offered candidate (the current suppress-valid refresh is
  empty and writes no row, below). Completion and typo rows both allow `gm`.
- `docs/DESIGN-CANDIDATE-MODEL.md` §2.2/§6.2 is corrected to this mapping;
  fixture/vector and C/Python/Kotlin tests pin `gm=0`, `0x0001`, `0x0002`,
  `0x0003`, and rejection of bit `0x0004`.

**Suppressed-valid list-level event (resolves core promise vs writer).** Schema 1
has one row shape per shown candidate and requires `ok`, `cause`/`eu`/`ei`/`ep`/
`ew`/`ed`, `oh`, `rk`, `on`, `shown=1`; a list-level suppressed event with no
offered candidate cannot be encoded, and the merged writer has no entry point for
one. Resolution: **schema 1 records nothing for a suppressed-valid empty list.**
When `refresh` returns 0 with `SUPPRESS_VALID_ACTIVE` set, the frontend hides its
surface and writes no row; it may keep a process-local diagnostic count
(`refresh==0 && (list_guard & 4)`) reported beside, not inside, the ring report,
for coverage. The earlier promise in DESIGN-CANDIDATE-MODEL §6.2 of a list-level
row carrying guard bit 4 is withdrawn (bit 4 is not a valid `gm` value). `gm`
bit `0x0002` remains accepted for a future row-level/future-schema use; logging
suppressed-valid events in the record would need a schema revision (new shape or
`oc`/row kind) with fixture/C/Kotlin/reader updates and is not part of #467.

**Canonical hash normal form `NF`.** The merged design said "exact UTF-8 of the
engine's string with no normalisation" while the fixture words are precomposed
and engine `candidate_text`/`typed_word`/layer text is NFD conjoining jamo. Pin
one normal form for all four word hash payloads (`oh`, `th`, `ph`, `fh`):

- `NF(s) = hunmin_text_precompose(s)` (C) and the same modern-jamo composition in
  Kotlin: complete modern L+V(+T) conjoining jamo become precomposed Hangul
  syllables (NFC for Hangul); incomplete trailing L/V jamo, archaic jamo,
  compatibility jamo, fillers, non-Hangul and malformed bytes are copied
  unchanged; no case folding; `NF(NFC) = NFC`; `NF` is idempotent. `NF` never
  decomposes; it only composes modern jamo.
- Compute `payload = NF(raw_utf8)` before HMAC `label || 0x00 || payload` for the
  domains `offer1:word` (`oh`, `ph`, `fh`) and `offer1:prefix` (`th`). The C
  writer applies `NF` inside `hunmin_offer_make_record` and in the `final_word`
  hashing of `hunmin_offer_session_round_boundary`/`settle`; the Kotlin writer
  applies the identical function in `buildRecord`/`settle`/`roundBoundary`.
  Frontends pass the accessor's NFD string (or observed final word) unchanged;
  no frontend-private normalisation and no double NF. `offer_hash_key/layout/
  model` are unchanged.
- Existing fixture words are already NFC and are fixed points of `NF`, so all
  existing positive canonical lines, CRCs and HMAC vectors stay byte-identical.
  Add fixture vectors with an NFD/NFC pair asserting equal `oh`/`th`/`fh`
  tokens and canonical line as the NFC case, plus an incomplete trailing jamo
  (kept unchanged) and a mixed non-Hangul/incomplete case; C, Kotlin and Python
  tests reproduce them. This also makes `th` comparison in `round_boundary`
  correct when a typed word and final word are presented in different forms.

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
- **Fixture (`tests/offer/vector.json`):** existing 38 positive cases stay
  byte-identical. The existing negative `ei-not-less-ew` (cause `omission`, `ei=2`,
  `ew=2`) becomes valid under the new rule, so replace it with `ei-beyond-ew`
  (`omission`, `ei=3`, `ew=2`) and add `substitution-at-ew` (`ei=2`, `ew=2`
  rejected). Add positive cases: `typo-insertion-key-middle` (`cause=insertion`,
  `eu=key`, `ei=1`, `ew=3`, `ep=middle`, `ed=1`), `typo-omission-key-end`
  (`ei=2`, `ew=2`, `ep=late`), `typo-doubling-key-end` (`ei=2`, `ew=2`,
  `ep=late`), a `gm=0x0002` row and a `gm=0x0003` row (guard-both analogue);
  add negatives: insertion with `eu=syllable`, insertion with `eu=none`,
  omission `ei=3, ew=2` ep mismatch, `ei=ew` for `physical-neighbour`, and
  `gm=0x0004`. Add NF vectors (NFD=NFC, incomplete jamo, non-Hangul). Regenerate
  `ring_cases` for schema 2 (and add a legacy schema-1 ring image case).
- **Implementation change list:** `frontends/common/offer/offer_schema.c/.h`
  (`CAUSE_VALUES`, known-cause/unit/position validation, `derived_ep`, `gm` docs),
  `tools/offer_schema.py` (`ENUMS`, `KNOWN_TYPO_CAUSES`, `CAUSE_INDEX`,
  `_derived_ep`, validator, `GM_BITS` unchanged), `tools/offer-record.py` (uses
  schema constants; `by_cause` and selfcheck accept `insertion`, end omission;
  no schema reimplementation), Kotlin `OfferRecordWriter.kt` (`ENUMS`,
  `KNOWN_TYPO_CAUSES`, `derivedEp`, validation, NF hashing) and
  `OfferRecordWriterTest.kt`, `libhunmin/tests/offer-record-vector.c`,
  `tests/offer/vector.json`, `libhunmin/src/offer_state.c` (cause_index,
  calibration mapping), `libhunmin/tests/offer-state-test.c`, docs/tables in
  §1.3/§5/§467.1.

### 467.2 Selected-pending lifecycle and outcome contract

The merged writer's automatic settlement and the frontend designs disagreed on
what focus loss, session end and delivery refusal do to a selected-uncommitted
record. The contract is event-based and identical for the C session
(`frontends/common/offer/offer.c`) and Kotlin `OfferRecordWriter`:

| event | selected-uncommitted pending | unselected pending |
|---|---|---|
| word boundary reached with delivery/commit (word commit/space, focus flush that delivers the word, immediate candidate commit where the frontend defines that commit as the boundary) — `round_boundary(observed_final_word)` | `kept`, `dt=offer→boundary`, `sd` preserved | `dismissed` if observed final word hashes equal to `th`, else `retyped` with `fh` (requires observed final word; hash uses NF) |
| newer offer round written without explicit settle (writer fallback `round_boundary(NULL)`) | **`unknown`** with `sd` preserved — automatic fallback is not an asserted boundary; `kept` requires an explicit boundary call | `unknown` (not `dismissed`) |
| explicit `round_boundary(NULL)` with an unselected round | `kept` | `unknown` |
| focus loss / document change with word delivered or observed final word | `kept` only via explicit `round_boundary(observed)` after accepted delivery/boundary; otherwise `unknown` with `sd` preserved | `dismissed`/`retyped` from observed final word; `unknown` if unobserved |
| session end / process shutdown (`session_end`/`shutdown`) | **`unknown`**, `sd` preserved — session end is not a word boundary | `unknown` |
| entering a secure field (hook) | `unknown`, `sd` preserved, then suppress | `unknown`, then suppress |
| delivery refusal / absent document span / host rejected candidate text | **`unknown`** via explicit `hunmin_offer_settle(seq, UNKNOWN, dt, sd, NULL)` with `sd` preserved; never `round_boundary`, never `kept` | `unknown` via explicit settle or round boundary |
| language/mode switch | `mode-switched`, `sd` preserved | `mode-switched` |
| Backspace removing/reverting a selected-uncommitted candidate before boundary | `backspace-undone`, `sd` preserved, optional `fh` | not applicable |
| stale/already-final/ingested seq | no write; return stale (1); never overwrite | same |

**API semantics and merged-code corrections.**

- `hunmin_offer_select(s, seq, sd_ms)` records the selection (`sd` in the slot),
  keeps the selected member `pending`, and settles the round's other shown members
  `not-chosen` at selection time. A stale/out-of-range/not-shown seq returns
  stale without writing.
- `hunmin_offer_settle(s, seq, outcome, dt_ms, sd_ms, final_word)` is the explicit
  per-record settlement API. It settles only a `pending` slot (`seq > ingest_seq`
  and matching slot/key); returns 0 on success, 1 stale (nothing written), -1
  invalid transition/encode error, -2 lock skipped (diagnostic counted). Allowed
  transitions: selected-uncommitted (`has_sd`) → `kept`, `backspace-undone`,
  `mode-switched`, `unknown`; unselected → `dismissed`, `retyped`, `not-chosen`,
  `mode-switched`, `unknown`. `sd_ms == UINT64_MAX` preserves the stored `sd` for
  `kept`/`backspace-undone`/`mode-switched`/`unknown` on a selected record; a
  non-sentinel replaces it. `retyped` requires a non-NULL `final_word` whose NF
  hash differs from `th` (same hash → rejected; use `dismissed` only after
  comparing observed word to `th`, normally via `round_boundary`).
  `backspace-undone` hashes optional final word with NF into `fh`. A final record
  is never rewritten.
- `hunmin_offer_session_round_boundary(s, final_word_utf8)` is the word-boundary
  helper: selected-uncommitted → `kept` (sd preserved, dt now); unselected with
  non-NULL `final_word_utf8` → `dismissed` if `NF(final_word)` hash equals `th`,
  else `retyped` with `fh`; with NULL → **`unknown`**. Fix the `offer.h` comment
  that says NULL treats unobserved edits as dismissed; NULL yields `unknown`, and
  frontends pass the observed final word (including `""` for a word emptied by
  Backspace) explicitly before writing a new round so outcomes are classified.
  **Automatic fallback in `hunmin_offer_write`/Kotlin `write`:** when a new
  `oid` arrives while an old round is still pending, the implicit
  `round_boundary(NULL)` must settle selected-uncommitted as **`unknown`** with
  `sd` preserved (not `kept`) and unselected as `unknown`; only an explicit
  frontend `round_boundary`/`settle` asserts a reached boundary and can write
  `kept`. Both C and Kotlin writers implement the same fallback table.
- **`session_end` / shutdown must change to `unknown` for selected-uncommitted**
  in both C (`hunmin_offer_session_end`, used by `hunmin_offer_frontend_shutdown`)
  and Kotlin (`OfferRecordWriter.shutdown()`): both currently settle selected as
  `kept`, contradicting the lifecycle table and mislabelling undelivered/aborted
  selections as accepted. Preserve `sd`; unselected remains `unknown`. With a
  sink, session end then ingests; without a sink, final records stay in the ring
  for the next process/reader.
- **Focus loss (FE23):** the frontend captures the observed final word before the
  layer/reset clears it (`candidate_typed_word`, DESIGN-CANDIDATE-MODEL §11.1),
  settles through `round_boundary(observed)` if a word boundary was reached
  (delivery accepted), or calls explicit `settle(..., unknown, ...)` per pending
  seq if the word was abandoned/unobserved, then resets. It must not call
  `round_boundary` after a secure-field hook already settled pending to `unknown`.
- **Delivery refusal:** the frontend reports refusal from its delivery path
  (including empty-remainder delivery that still clears preedit, and interim
  posted drains); it settles the selected record `unknown` with `sd` preserved
  via `hunmin_offer_settle` before clearing the round. `kept` is written only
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
  of committed text (new event/round if an offer follows). Frontend designs must
  state this reachability explicitly and test the chosen outcome path.
- **Backspace edits and empty word:** an FE18 Backspace makes the candidate key
  log unreliable (`refresh` abstains) and an unselected pending round settles with
  the observed post-edit word (including `""` when the word was emptied). When
  Backspace empties the composing word, the merged candidate layer must clear its
  word/bad-key state so the next fresh word can offer again (core fix in
  DESIGN-CANDIDATE-MODEL §11.3; test in candidate-model and frontend tests).

### 467.3 Ring capacity, schema 2 and FE25 ingest sink/provider

**Measured arithmetic.** The merged ring is 512 slots (`schema 1`, 512.25 KiB).
At the measured ~95 % offer rate (non-empty prefixes; #456 measurement) and 5,000
keys/hour, offers arrive at ~4,750 rounds/hour = ~79.2 rounds/min. Since each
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

1. **Resize the ring to `RING_SLOTS = 1024` with ring schema 2** (owner: #428
   record code, shared changes in #467). File size = 256 + 1024 × 1024 =
   **1,048,832 bytes (1.0 MiB)**; with the two 265,616-byte state snapshots total
   **1,580,064 bytes (~1.51 MiB)**, +0.5 MiB over the merged 1.01 MiB. Header
   fields stay at offsets 0..127; schema = 2, slot_count = 1024. Reuse header
   offset 68 (formerly reserved) as u32 `dropped_old_schema` in schema 2; bytes
   72..123 remain reserved zero. Capacity at the measured rate is ~12.9 min at
   `on=1` and ~97 s at `on=8` without ingest; a maximum 64-key word at `on=8`
   writes at most 512 records between TSF boundaries, fitting twice in 1024.
   Cost: one extra 1024-byte slot write per offer is unchanged (O(1)), file
   footprint +0.5 MiB only when opt-in is on, reader scan up to 1024 slots.
2. **FE25 ingest sink/provider contract** (owner: #456 engine state/public seam,
   #428 shared C sink, #461–#463 frontend registration/timer, #464 measurement).
   This is required for FE25's "ingested into the model state at the next
   boundary or on a timer and then dropped"; today no shipped frontend registers
   a sink, `offer_state.h` is internal, and the hook timer is a no-op without a
   sink. Add a feature-gated (`HUNMIN_OFFER_RECORD`, marker-free in default
   builds) append-only engine ingest seam, declared in a new opt-in header
   `libhunmin/include/hunmin_offer_ingest.h` (not in default `hunmin.h` ABI;
   default `symbols.txt` unchanged; flag-build symbol acceptance checked in the
   offer build):

```c
typedef struct hunmin_offer_ingest hunmin_offer_ingest;
typedef struct hunmin_offer_ingest_record {
    const char *mv, *sf, *ok, *cause, *oc; /* validated ASCII/domain fields */
    uint8_t shown;
    const char *oh, *th, *fh; /* 32 lowercase hex hashes, or NULL */
} hunmin_offer_ingest_record;

hunmin_offer_ingest *hunmin_offer_ingest_new(const char *private_dir,
    const char *model_version, const uint8_t key[32]); /* key borrowed */
int hunmin_offer_ingest_load(hunmin_offer_ingest *st, uint64_t now_wall_ms);
int hunmin_offer_ingest_round(hunmin_offer_ingest *st,
    const hunmin_offer_ingest_record *records, int count);
int hunmin_offer_ingest_commit(hunmin_offer_ingest *st, uint64_t now_wall_ms);
uint64_t hunmin_offer_ingest_consumed_seq(const hunmin_offer_ingest *st);
void hunmin_offer_ingest_free(hunmin_offer_ingest *st);
```

   Ownership/lifetime: the 32-byte key is borrowed from the platform writer and
   must outlive the handle; the engine never copies or persists a second key
   (§5). The handle owns only state tables; calls run under the writer's
   `offer.lock` (already held by `hunmin_offer_ingest` when it invokes the sink),
   load/commit off the key path, records contain hashes/metadata only (no raw
   text), `ingest_round` applies §5 labels/decay/eviction/calibration/window and
   returns nonzero to reject so the ring prefix is not advanced; `commit` writes
   the alternating snapshot atomically and the sink reports consumed seq to the
   writer, which then advances `ingest_seq` and zeroes consumed slots.
   `hunmin_offer_ingest_free` zeroizes handle state on reset/OFF. A shared C sink
   adapter `frontends/common/offer/offer_engine_sink.{h,c}` implements
   `hunmin_offer_engine_sink.ingest_round` over these calls; frontends register
   it via `hunmin_offer_frontend_set_sink` at enabled startup and detach/free on
   reset/OFF/shutdown. Add `hunmin_offer_frontend_ingest(void)` (and
   `HUNMIN_OFFER_HOOK_INGEST()`) so frontends call ingest at triggers 1–7
   (boundary/space, focus, close, mode switch, selection of earlier settled
   rounds, secure entry, session end); TSF is boundary-only and calls it at those
   boundaries. Android implements the same ingest by JNI to the same functions
   from its Kotlin writer's `ingestSink` callback on the background executor; no
   Kotlin model logic.
   **Provider side:** the same loaded state backs the engine query/provider seam
   for ranking (`hunmin_candidate_personal_state`, version
   `HUNMIN_CANDIDATE_PERSONAL_SCHEMA` = `fe25-personal/1`), owned by #456: a
   shared adapter maps `word_metrics` (recent flag when MRU age is inside the
   window, personal count from the decayed word weight), `recent_word_ids` (MRU
   window entries), `key_recency` (key weight/recency) and `calibration`
   (calibration weights/score scale and margin offset) to read-only queries over
   the committed state view; no callback writes state or exposes raw text. The
   view is refreshed off the key path after a state commit (`state_version`
   change), attached to each layer with `candidate_set_personal_state` before the
   next refresh, and a failing/mismatched callback falls back to public-only for
   that refresh; reset/OFF/shutdown frees the state handle and detaches the
   provider.
3. **Timer cadence 15 s** (owner: #461/#462/#463 timers, #428 constant). Change
   `HUNMIN_OFFER_FRONTEND_TIMER_MS`/`INGEST_TIMER_MS` from 60,000 to **15,000**
   ms (proposal constant, no format change; update `offer-hook-test` which pins
   60000). At 5,000 keys/hour and `on=8`, 15 s is ~20.8 keys × 8 ≈ 166 records
   per tick (~333 at 2× burst), 3–6× below the 1024-slot ring even if one tick
   is missed; at `on=1` it is ~21 records. TSF has no timer and relies on
   boundary ingest; with a 64-key maximum word, one boundary interval writes
   at most 512 records at `on=8`. OFF or a secure field suppresses timer/ingest.
   Cost: one timer callback per 15 s per opted-in live frontend process; no
   files created when OFF/secure or when no live finalized rounds exist.

**Sampling rejected.** Recording only a fraction of offers would bias accepted
share/precision and adaptive labels and would require a policy/schema ruling; the
fix above keeps every offer record and reports overflow instead.

**Migration and compatibility (ring schema 2).**

- New writers/readers use schema 2 / 1024 slots. A schema-1 ring file (524,544
  bytes, header schema 1, slot_count 512) encountered by the schema-2 writer is
  dropped at open and replaced with a fresh schema-2 ring; the one-time drop is
  counted in `dropped_old_schema` (header offset 68) and reported, not silently
  hidden. No record conversion is needed (record schema stays v1).
- `tools/offer-record.py` accepts both schema-1 (512-slot, 524,544-byte) and
  schema-2 (1024-slot, 1,048,832-byte) ring images for count-only reporting; a
  newer (schema >2) ring is refused without modification, as today.
- An old schema-1 reader/writer meeting a schema-2 ring sees a newer schema and
  leaves it untouched, disabling writing/ingest/personalization until reset.
- Fixture `ring_cases` regenerate header/slot/ring bytes for schema 2 and add a
  legacy schema-1 ring image case read by the reader and dropped/counted by the
  writer; C `offer-ring-test`, Kotlin `OfferRecordWriterTest`, and Python
  selfcheck cover both sizes/refusals. `RING_SLOTS` is a compile-time constant in
  C/Kotlin/Python; header validation rejects mismatched slot counts.
- Capacity/overflow reporting: reader `report.json`/`meta.json` already expose
  `dropped_overflow`/records seen; measurement runs must report overflow and
  skipped-locked coverage alongside offer counts, and shorten sessions or reduce
  display count if overflow occurs before ingest is wired.

### 467.4 Merged code/test changes and remaining rulings

Record/core changes required (design task does not implement them):

- Schema/fixture/tests from §467.1: `frontends/common/offer/offer_schema.c/.h`,
  `tools/offer_schema.py`, `tools/offer-record.py` (constants/selfcheck),
  Kotlin `OfferRecordWriter.kt` + `OfferRecordWriterTest.kt`,
  `tests/offer/vector.json`, `libhunmin/tests/offer-record-vector.c`,
  `libhunmin/tests/offer-state-test.c`, `libhunmin/src/offer_state.c`
  (cause_index/calibration map), and the doc edits in §1.3/§5/§467.1.
- Lifecycle from §467.2: `frontends/common/offer/offer.c` (`session_end` selected
  -> unknown; implicit new-round `write` boundary selected -> unknown; keep
  explicit settle/round_boundary semantics), `offer.h` comment (NULL -> unknown),
  `offer_hook.c/.h` (ingest function, timer constant 15 s,
  shutdown semantics, sink register/unregister), Kotlin `OfferRecordWriter.kt`
  (`shutdown` selected -> unknown; settle/roundBoundary same table),
  `libhunmin/tests/offer-ring-test.c` (session-end/unknown, selected-preserving-sd,
  delivery-refusal/stale/round-boundary NULL cases), `offer-hook-test.c`
  (selected unknown at secure/shutdown, timer 15 s, ingest registration).
- Ring/ingest from §467.3: `offer_ring.h/.c` (schema 2, 1024 slots, offset 68
  `dropped_old_schema`, schema-1 drop), `tools/offer_schema.py` (ring constants/
  header pack/unpack, legacy size), Kotlin writer ring constants/header/migration,
  reader legacy ring support, `offer.c`/`offer_hook` ingest calls, new
  `hunmin_offer_ingest.h`/implementation and
  `frontends/common/offer/offer_engine_sink.{h,c}` plus CMake sources under
  `HUNMIN_OFFER_RECORD`, `offer-optout` marker scan unchanged, ring/vector/hook
  tests and fixture regeneration, `tools/ci-time-budget.sh build` before adding
  any new ctest registration.
- Core candidate changes from DESIGN-CANDIDATE-MODEL §11.3 (typed-word/key-count
  accessors, ABI symbols acceptance, display options, margin comment, Backspace
  delete-all `keys_bad` clear, tests) are required before frontends fill `th`/
  `ew`/`ep`/display count/outcomes; frontend implementations (#461/#462/#463)
  then consume them and update their own designs/tests (they are out of this
  design task).
- Existing merged tests that must change: `offer-hook-test` timer constant
  (60000 -> 15000); `offer-record-vector` negative `ei-not-less-ew` and ring
  cases; `offer-ring-test` session-end selected expectation (kept -> unknown) if
  it asserts the old behaviour; Kotlin fixture/ring/timer tests; candidate-model
  tests for margin/display/accessors.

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
   suppressed-valid event (not required by FE25's "each candidate it offers") is
   a separate schema/task decision if measurement wants it.
4. **Optional `ph` / `candidate_prev_word`** — omitted here as optional; a later
   append-only design can expose it if evaluation needs preceding-word hashes.
5. **Radius-2 idle search and boundary-inserted shapes** — unchanged open items
   from DESIGN-CANDIDATE-MODEL §8; #467 adds no live path.
