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
| `cause` | string | see §1.3 | typo cause class; `none` for completion |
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
member is `pending`. At the word boundary (word commit/space/focus change/session
end) a selected-uncommitted record becomes `kept` with `dt` = offer→word boundary
and `sd` preserved; an unselected pending round is settled `dismissed` or
`retyped` from the observed final word hash. If BackSpace removes/reverts a
selected-uncommitted candidate before the word boundary, the pending record
becomes `backspace-undone` with `dt` = offer→undo press and `sd` preserved;
`not-chosen` records stay `not-chosen`. A mode switch before settlement settles
selected-uncommitted as `mode-switched` with `sd` preserved and unselected
`pending` as `mode-switched`; a secure-field transition settles the pending record
from the previous field (selected or not) as `unknown` with `sd` preserved if a
selection had occurred and no `fh`, then suppresses recording. A newer offer round
is a boundary for the previous round: it settles it first (selected-uncommitted
becomes `kept` at that boundary) using the current word state. Selection followed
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
`onscreen-neighbour`, `digit-in-word`, `space-in-word`, `unknown`. Precedence:
`digit-in-word` and `space-in-word` win over neighbour classes when a digit or a
space splits the word on dubeolsik; otherwise the surface's neighbour class
applies; any unclassifiable typo is `unknown`. `ed` counts edit operations in the
winning candidate (replacement, insertion, omission, duplication or adjacent swap
each cost one; `transposition-rollover` is `ed=1`).

**Unit rules**: `physical-neighbour`, `transposition-rollover`, `rare-key-recall`,
`omission`, `doubling`, `onscreen-neighbour`, `digit-in-word` use `eu=key` with
`ei` the 0-based index in the typed key/cap sequence of the word and `ew` the
typed key count (for `space-in-word` the space counts as a boundary, not a key
index). `space-in-word` uses `eu=syllable`, `ei` the 0-based syllable index at
which the boundary split the word and `ew` the intended word's syllable count.
`cause=unknown` may use either unit or `eu=none`; a known typo cause never has
`eu=none`. `ep` derived: `ei==0` ⇒ `start`; `ei==ew-1` and `ei>0` ⇒ `late`;
otherwise `middle`; one unit is `start`. Consistency rules, all reader-rejected:
`ok=completion` ⇒ `cause=none, eu=none, ei=255, ep=none, ew=0, ed=0`;
`ok=typo` ⇒ `cause` in the typo set (not `none`), `ed` 1–2 or 255, `ew>0` when
`eu!=none`, `ei<ew`, `ep` equal to the derived value; `eu=none` ⇒ `ei=255,
ew=0, ep=none`; `typo` with known cause ⇒ `eu!=none` and `ed` 1–2. `gm` is
allowed on completion and typo alike (the guard applied is recorded whatever
the offer kind; 0 means no guard); `gm`/`fm` unknown bits rejected.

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

**Byte layout (little-endian throughout).** File = two 128-byte headers at
offsets 0 and 128, then `RING_SLOTS = 512` slots of `SLOT_BYTES = 1024` starting
at offset 256; total 256 + 524,288 = 524,544 bytes (512.25 KiB). Header A is the
primary slot; headers alternate positions with increasing `generation`. Exact
header bytes (identical layout at offset 0 and 128):

| offset | size | type | field |
|---:|---:|---|---|
| 0 | 8 | ASCII | magic `HUNROF01` |
| 8 | 2 | u16 | schema = 1 |
| 10 | 2 | u16 | header_bytes = 128 |
| 12 | 2 | u16 | slot_count = 512 |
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
| 68 | 56 | bytes | reserved zero |
| 124 | 4 | u32 | header_crc32 over bytes 0..123 |

**Slot framing.** Slot index is `(seq-1) % 512`. Bytes 0..1022 hold the canonical
line (ASCII, max 1023 bytes) right-padded with ASCII space (`0x20`); byte 1023 is
`\n` (`0x0A`). An unused slot is 1024 zero bytes. A valid slot requires: first
byte `{`; valid canonical JSON/CRC per §1.1; `seq` in range; slot index matches
`(seq-1) % 512`; `ki` equals the 16 lowercase hex chars of header `key_id`. Otherwise it is torn/stale/foreign
and ignored, incrementing `dropped_corrupt` when a header update is next possible.
Padding is outside CRC coverage and stripped before canonical round-trip.

**Size justification (multi-candidate corrected).** Sizing counts **candidate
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
60 s timer while the runtime is alive (fcitx5/IBus timer, Android service handler;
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

**Migration.** Schema 1 is the only accepted ring schema. Encountering a newer
schema leaves the file untouched, disables writer, ingest and personalization
until an explicit reset removes it; an older schema is dropped at open and
counted. `key_id` mismatch discards stale ring/state and starts a fresh epoch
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
| calibration | 264,448 | 64 × 12 | three int32 Q16.16 weights (shown, kept, undo); index `surface*20 + kind*10 + cause` (surface 0 physical,1 onscreen; kind 0 completion,1 typo; cause in §1.3 order 0..9); slots 40..63 zero |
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

1. **Live offer-rate sizing (N8).** With #461–#464 producers, record offer
   rounds/hour, candidates per round (`on`), boundary gaps (especially TSF) and
   timer firing rates; use those to fix ring size (currently 512 slots proposal),
   1 h age bound and 60 s timer. Until then 1-candidate default is conservative.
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
