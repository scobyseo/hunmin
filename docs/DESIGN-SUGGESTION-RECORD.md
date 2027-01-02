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
| `lat` | number | uint64 µs | candidate computation latency (see §1.3; for deferred-publish replacement, suggestion→FE25 precommit) |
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

**2026-12-26 (#339 deferred-publish round replacement, design addition; no
schema/field/ring-version change).** When a deferred mixed candidate publish
would replace the candidate list shown for the same key event before any
selection, frontends use an append-only session/writer operation
`replace_shown_round_at_v2(session, round_handle, new_inputs, on, event_us)`
(C and Kotlin mirror) as a **pre-commit step before the new list is published**
(never after engine apply): it requires every existing member of that round to
be `pending` and unselected; under the writer lock/transaction it atomically
replaces the pending shown set with the staged new shown rows under the
**same `sid`** and same suggestion timestamp/typed-word prefix hash `th` and
`ew` (typed key log unchanged), updating `rk`/`on`, candidate fields and `lat`
(elapsed from key suggestion to FE25 precommit), and returns the row seqs
for the handle (reusing overlapping slots/seqs, appending fresh seqs for extra
rows). It never writes a second round/`sid`, duplicate
outcome rows or a second ingest unit; implementation stages the complete new ring image
in a sibling temp file under the writer lock, fsyncs it, and atomically renames it over
the ring (failure deletes the temp, leaving the original untouched; on Android API 24+
`android.system.Os.rename` performs the atomic same-directory replace with no non-atomic
fallback and no `java.nio.file`/API-26 dependency), so crash safety leaves either the old or
new complete pending round readable, never both. If any member is already selected/final,
the lock/write is unavailable or the replacement otherwise fails, the whole
deferred publish is aborted fail-closed **before** engine publish/UI update:
the previously shown list and epoch stay current and no new rows are displayed
unrecorded. If there was no prior shown round, the new shown list is written
once as one pending round in the same precommit step (failure aborts publish).
A row not shown after replacement is discarded as pending (not a final
outcome), and a pre-publish selection carrying an old list generation/epoch
fails stale before this path. `lat` is the single FE25 latency value from key
suggestion to final publish precommit, not key-refresh latency. Record schema
v2, fields, order, ring layout and outcome enums are unchanged.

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
unknown if a platform cannot measure. For the #339 deferred-publish replacement
above, the single `lat` value is measured from the key-event suggestion
(`suggestion_us`) to the FE25 precommit point (the last measured event) and is
reported separately from key-path refresh latency; the subsequent infallible
`mixed_commit_publish` and preallocated view swap are not included in `lat`
and are measured separately; `t`/`wt`/`th`/`ew` remain tied to the key event.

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
(2) explicit reset or fresh/different document change (temporary focus switch preserves work); (3) explicit candidate-window close; (4) mode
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

> **Superseded 2026-12-26 (issue #509):** the `Backspace edits and empty word`
> rule below (candidate key log `keys_unreliable`, refresh abstains, whole-layer
> delete-all clear) and the matching validation-table row are the pre-#509
> mechanism, retained as measurement history/digest provenance. Current
> mechanism and exact FE25 post-Backspace order/open policy are in
> `docs/DESIGN-BACKSPACE-SNAPSHOT.md` §5.2; requirement is
> `docs/SPEC-FRONTEND.md#§FE18` (2026-12-26 amendment).

The merged writer's automatic settlement and the frontend designs disagreed on
what focus loss, session end and delivery refusal do to a selected-uncommitted
record. The contract is event-based and identical for the C session
(`frontends/common/suggestion/suggestion.c`) and Kotlin `SuggestionRecordWriter`:

| event | selected-uncommitted pending | unselected pending |
|---|---|---|
| word boundary reached with delivery/commit (word commit/space, focus flush that delivers the word, immediate candidate commit where the frontend defines that commit as the boundary) — `round_boundary(observed_final_word)` | `kept`, `dt=suggestion→boundary`, `sd` preserved | `dismissed` if observed final word hashes equal to `th`, else `retyped` with `fh` (requires observed final word; hash uses NF) |
| newer suggestion round written without explicit settle (writer fallback `round_boundary(NULL)`) | **`unknown`** with `sd` preserved — automatic fallback is not an asserted boundary; `kept` requires an explicit boundary call | `unknown` (not `dismissed`) |
| explicit `round_boundary(NULL)` with an unselected round | `kept` | `unknown` |
| temporary focus/app switch (FE23) | no settlement; the pending/selected-uncommitted state stays preserved with the editor/document | no settlement; preserved with the editor/document |
| explicit reset/document close/different-document teardown with observed word | `kept` only via explicit `round_boundary(observed)` after accepted delivery/boundary; otherwise `unknown` with `sd` preserved | `dismissed`/`retyped` from observed final word; `unknown` if unobserved |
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
- **Temporary focus/app switch and explicit teardown (FE23):** temporary
  focus loss (`focus_out`/`InputContextFocusOut`, TSF parked document/thread
  focus loss) preserves the pending round, selected-uncommitted state and
  observed word with the editor/document; it neither flushes, settles nor resets.
  On explicit reset/document close/deactivation the frontend copies the observed
  final word via `candidate_typed_word_copy` into a caller-owned buffer before
  the layer/reset clears it (DESIGN-CANDIDATE-MODEL §11.1), settles through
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
- **Backspace edits and empty word (pre-#509 rule; superseded 2026-12-26 by `docs/DESIGN-BACKSPACE-SNAPSHOT.md`):** an FE18 Backspace makes the candidate key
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

**2027-01-01 FE25 amendment — owner-scoped pending rounds (implementation; no
schema/field/ring/version change).** An open round has one owner and one round token
(`sid`). The C writer keeps a bounded table (8 owners, up to 8 seqs each) of pending
rounds keyed by owner; `hunmin_suggestion_write_at_v2_owner`,
`hunmin_suggestion_write_round_at_v2_owner`,
`hunmin_suggestion_round_boundary_at_v2_owner` and
`hunmin_suggestion_round_boundary_v2_owner` act only on the named owner/round. The
legacy owner-less C calls (`write_at`/`write_at_v2`/`write_round_at_v2`/`round_boundary`)
remain single-owner wrappers using owner 0. The implicit new-round boundary above is
per-owner: another owner's pending round is never settled or merged; the owner's
previous round settles `unknown` preserving `sd` before its new round writes. Selection
settles only the other members of that same round as `not-chosen`. A new owner when the
table is full evicts the oldest owner's round as `unknown`; session end, secure entry
and disable still settle every pending round `unknown` preserving `sd`. On Kotlin,
`write(input, suggestionUs, wallMs, owner = 0uL)` and
`roundBoundary(finalWord, eventUs, sid = null)` add the same scoping (null `sid` keeps the
legacy owner-0 wrapper); `select` settles only same-round members; the command queue
writes with `owner = handle.sid`, passes `handle.sid` to `roundBoundary`/`tap`, and
`finishInput` settles the most recently opened owner round only (another service hook
is required to name a parked editor's round explicitly).

Kotlin (`frontends/android/app/src/suggestionRecord/java/org/hunmin/ime/SuggestionRecordWriter.kt`):
```kotlin
data class WriteResult(val seq: ULong, val ok: Boolean, val status: Int = 0,
                       val epoch: ULong = 0uL)
fun write(input: SuggestionInput, suggestionUs: ULong, wallMs: ULong, owner: ULong = 0uL): WriteResult
fun select(seq: ULong, sdMs: ULong?, eventUs: ULong): Int
fun roundBoundary(finalWord: String?, eventUs: ULong, sid: ULong? = null): Int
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
   selecting key and UI; this design supplies shared options and trial
   provisional defaults (shown 2, exact hidden 0, margin 0, none/tap, with
   provisional relative-confidence display) only — none of these is a ruling.
2. **Candidate artifact packaging/attribution (AI Hub part of B11 resolved
   2026-12-21)** — the maintainer ruling in `docs/DESIGN-CANDIDATE-MODEL.md`
   §4.1 permits derived candidate data to be committed, installed and packaged
   with source attribution, while raw originals must not be redistributed. The
   derived artifact is committed under `libhunmin/data/candidate/`
   (`docs/IMPLEMENTATION-456.md`); this design keeps out-of-tree/fixture routes
   for tests.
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
| **BLOCKING 1 — Backspace delete-all / accessor reliability (pre-#509 rule; superseded 2026-12-26 by `docs/DESIGN-BACKSPACE-SNAPSHOT.md`)** | `DESIGN-CANDIDATE-MODEL.md` §11.1/§11.3 now define the whole-layer clear when the whole composing word is empty (word mode `word_clear`+raw `keys_clear`+`keys_unreliable=false`+`pending_restore=false`+candidate prefix/nwkeys/keys_bad+judged reset; empty-prefix syllable mode prefix/preedit/candidate state), make `typed_key_count` 0 on either `keys_bad` or `keys_unreliable`, and add delete-all → new-word typo correction + valid FE25 record tests in both modes; `suggestion` §467.2/§467.4 point to it. |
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

Status: **design for #468, revision 3 (2026-12-20, after re-validation of
`03755ca`); no requirement text and no ruling is changed here.** It
is written against `master` `372cf4f` (which includes #467's renamed shared
writer, ring schema 2, engine state, opt-in ingest API, sink adapter, provider
bridge and Android/Kotlin linkage). **Implementation note (2026-12-21, branch
`task/468-offer-ingest`):** the shared contracts in `FE25-INGEST-*` below are
implemented and covered by the existing test ids — key-source lease and session
key source, shared result enum, transactional sink begin/finish/flush, lazy
begin and expiry-before-pending ring walk, whole-round validation matrix,
derive-on-first-round/fixed model behavior, header-probe dirty retry/reload,
one refcounted provider view published off the key path with anchor-only decay
and pending attach detach hook, lock-free live-key queue, runtime config,
rollback/latch/consumed-seq, shared hook bind/sync/detach/reset/flush/disable,
Android `SuggestionKeyVault`/`SuggestionModel`/session/JNI `v=1`, 16-symbol
`symbols-suggestion.txt` and default/flagged opt-out scan. Validation hardening
(2026-12-21) fixed the implementation-review findings: Android key zeroization
and header-fsync ordering, immutable refcounted provider maps with locked
provider snapshots/retired contexts exercised under concurrent
callback/commit/load/detach stress, interface contract/modeSwitched, rollback
restoring the previous decay anchor, ring-less hook/session flush with sync,
derive pre-model keyless flush no-op, seq_cst session rwlock plus retire/reload
race test, and JNI lease-error lock release; the Android session now opens the
base model when known and uses internal begin/finish transaction ordering.
Frontend designs #461–#463 rebase on this code in their own PRs (TSF #461 is
merged on master); #308/#464 formulas and device rounds remain as listed in
`FE25-INGEST-RULINGS`. **Frontend wiring note (2026-12-22, branch
`task/468-fe25-ingest-wiring`):** the production frontends now call the shared
contracts: fcitx5/IBus shared glue (`frontends/common/candidate/candidate_frontend.c`)
and TSF (`tsf.cpp`/`candidates.cpp`/`keydispatch.cpp`) bind/sync the engine sink
with `hunmin_suggestion_base_model_version`, attach/detach their candidate layer,
prepare active layouts and queue live keys, fire the eight ingest triggers and
their 15 s timer where owned, and write base `mv`; Android
`HunminInputMethodService` attaches/detaches the touch candidate layer to the
single `SuggestionRecordSession` handle on the main thread before retirement,
prepares layouts, queues live keys, fires the triggers/timer and uses
`SuggestionModel.baseModelVersion`. OFF/secure still creates no files/state/timer
and no provider overlay; #308/#464 formulas remain default OFF/identity and
issue #468 remains open for maintainer verification. Pre-wiring statements in
the `EVAL-*` capture notes and historical review responses remain history.
Where §1–§5 or §467 conflicts with this
section, this section governs; earlier review responses remain history.
Descriptive subsection names below are handles used in review, not requirement
ids. FE24/FE25 text stays in `docs/SPEC-FRONTEND.md`, and
`docs/DESIGN-CANDIDATE-MODEL.md` stays the home of the core provider
struct/features and ranking weights.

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
  functions and the 15 s constant; the #462 worktree additionally carries
  `set_opt_in`/`reset`/`reset_files_only`), Android writer/JNI/FIFO classes
  and `SuggestionRecordIntegration`, and tests `suggestion-state-selfcheck`,
  `suggestion-ingest-test`, `suggestion-hook-test`, `suggestion-ring-test`.
- Still open in the merged code and designed below: engine key access across
  the libhunmin/frontend/Android boundary (currently a raw pointer in
  `hunmin_suggestion_ingest_new` and a copied `h->key` in `hunmin-jni.c`);
  pending keyless `attach_layer` detach-hook registration; Android JNI
  `v`-field fill; one public/sink result-code table; derive-on-first-round
  before-model behavior; one-commit key drain in `finish_ingest`; expiry-
  before-pending ordering; round validation incl. valid selected-then-
  mode-switched/unknown shapes and enum/ordering rules; provider publication
  off key path with concurrent lifecycle, MRU presence and anchor-only decay;
  corrected per-artifact privacy scans; base model-version helper/linkage;
  public config/rollback/live-key/layout-prepare/flush APIs; rollback
  preserving `consumed_seq`; rollback-latch semantics; and the frontend
  #461–#463 contract/doc-renaming updates below.

Nothing here changes FE24/FE25 requirement text, adds a requirement, or opens
an issue.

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
bound engine sink, or without an existing key/ring is a no-op and creates no
directory/key/ring/state/timer. Each trigger runs the ring ingest transaction
and then the pending-key flush (`FE25-INGEST-KEY-LIFECYCLE`); `finish_ingest`
drains live keys into its one commit when rounds were accepted, so a trigger
never writes two snapshots (`FE25-INGEST-SINK`).

**Shared hook contract for TSF/fcitx5/IBus.** The hook owns one engine sink
binding and exposes these internal functions/macros (adopting the #462 branch
names where already added):

- `HUNMIN_SUGGESTION_HOOK_INGEST()` /
  `hunmin_suggestion_frontend_ingest()` at triggers 1–5 and after the explicit
  secure-entry settlement; it syncs the engine sink first (no key/file
  creation), runs `hunmin_suggestion_ingest` when bound, then runs
  `hunmin_suggestion_frontend_flush_state()` (idempotent when finish already
  drained keys);
- `HUNMIN_SUGGESTION_HOOK_TIMER_TICK()` from the frontend's 15 s timer; the
  timer is scheduled only when `hunmin_suggestion_frontend_enabled()` and not
  secure, and cancelled on secure, disable, reset and shutdown;
- `HUNMIN_SUGGESTION_HOOK_SECURE(1)` before any key is delivered in a secure
  field (settles the previous field's pending round `unknown`, ingests/flushes
  earlier settled rounds and pending live keys once, then suppresses), and
  `SECURE(0)` on leave;
- `HUNMIN_SUGGESTION_HOOK_SHUTDOWN()` at process/session end (settles pending
  `unknown` preserving `sd`, runs ingest/flush once, detaches the engine sink,
  frees the session, and sets a terminal shutdown guard: accessors do not
  resurrect it, `reset()` returns -1, and timer/secure/ingest are no-ops); a
  later process/service begins with `HUNMIN_SUGGESTION_HOOK_START()` /
  `hunmin_suggestion_frontend_start()` or an explicit config apply
  (`set_opt_in` / `bind_engine_sink`), as TSF `Activate`, fcitx5 addon/timer
  init and multi-engine IBus last-engine teardown use;
- `HUNMIN_SUGGESTION_HOOK_SET_OPT_IN(v)` /
  `hunmin_suggestion_frontend_set_opt_in(int stored)` (existing #462 hook
  addition; truth table `HUNMIN_SUGGESTION_ENABLED=0` forces OFF, non-empty
  not `"0"` forces ON, unset/empty uses stored opt-in; OFF creates no
  file/directory);
- `HUNMIN_SUGGESTION_HOOK_RESET()` / `hunmin_suggestion_frontend_reset()`
  (clear caller/registry helper state without writes, detach/unbind the engine
  sink, then session reset deletes key/ring/state under the lock and
  increments epoch; works while OFF and secure);
  `hunmin_suggestion_frontend_reset_files_only()` for another process without
  a session (#462); `reset()` returns -1 while terminally shut down and works
  while OFF/secure once a live process/session exists;
- shared sink helpers (implemented in #468):
  `int hunmin_suggestion_frontend_bind_engine_sink(const char *base_model_version)`,
  `int hunmin_suggestion_frontend_sync_engine_sink(void)`,
  `hunmin_suggestion_ingest_state *hunmin_suggestion_frontend_ingest_handle(void)`,
  `void hunmin_suggestion_frontend_detach_engine_sink(void)`,
  `int hunmin_suggestion_frontend_flush_state(void)`, and
  `int hunmin_suggestion_frontend_set_enabled(int enabled)`. `bind_engine_sink`
  is an explicit config/startup apply (clears the terminal shutdown guard),
  records the desired base model, creates no file and returns 0 while
  waiting for a key. `sync_engine_sink` binds only if a key already exists/is
  loaded (never creates), loads state off the key path under the installation
  lock, and returns 1 bound / 0 waiting / -1 error. The hook calls
  `sync_engine_sink` before every ingest, timer, flush and provider use;
  frontends also call it after the first successful non-secure write (which
  creates the key) and after an active layout change. The low-level
  `hunmin_suggestion_frontend_set_sink()` remains for tests/custom adapters
  and must follow the same single-handle/key-source lifecycle.

**Android trigger calls.** The service keeps one `SuggestionRecordIntegration`
and drives one FIFO queue. It calls ingest at explicit teardown (`onDestroy`/eviction), secure-field
entry (after settlement), disable (`setEnabled(false)`), shutdown
(`shutdown()`), and the 15 s handler tick (`timerTick()`), plus a
`flush(eventUs)` command on the same triggers for live keys when no ring
transaction accepted rounds. `reset` from the settings/reset action goes
through FIFO `reset(eventUs)`, never directly against the writer from another
thread. All commands carry the service epoch as §467.2 defines; stale epoch
commands (including ingest/timer ticks queued around reset/disable) are
ignored. No nested executor submission may occur inside a sink callback
(`FE25-INGEST-SINK`).

**Boundary-ingest latency (measurement).** Boundary/timer ingest performs the
state snapshot write/fsync once per trigger after composition/delivery commit,
never between key feed and preedit. Frontends measure `ingest_us` (ring walk +
state apply + one snapshot write + provider view publish + drained keys)
alongside refresh latency in #461–#463/#464 reports and compare it with the
frontend key-latency budget before claiming FE25 ready. If synchronous boundary
ingest violates that frontend's key-latency budget, the frontend may move all
writer calls (write/settle/ingest/flush/reset/disable) to its single FIFO
worker as Android does (§467.2) — never a separate ingest worker racing
writes — and must keep the key path free of file I/O and writer locks. No
latency number is asserted until measured.

**Secure fields and OFF.** OFF creates no directory/key/ring/state/timer and
the engine provider is absent/base-only; OFF alone deletes nothing. In a
secure field no record, outcome, timer ingest, key recency update, state
update, key creation or state load is performed; entering a secure field is
the only transition that settles the previous non-secure round and
ingests/flushes already-settled earlier work. Leaving it does not
retroactively record the field. Each frontend keeps its existing unit test
that types in a secure field and asserts zero new ring records, state writes,
key files, key-recency increments and timer activity.

### FE25-INGEST-KEY-LIFECYCLE

**Engine key source across the boundary.** The engine handle never receives
or stores a raw 32-byte key pointer. Add to the opt-in public header
`libhunmin/include/hunmin_suggestion_ingest.h` an engine-visible key-source
interface:

```c
typedef struct hunmin_suggestion_key_lease {
    const uint8_t *key;   /* borrowed 32 bytes, valid only until release */
    uint64_t generation;  /* >0; changes on bind/retire/rotate */
} hunmin_suggestion_key_lease;

typedef struct hunmin_suggestion_key_source {
    void *user;
    /* Acquire the owner's shared key guard and return a borrowed key pointer
     * plus generation. 0 ok; nonzero absent/disabled/retired/error. Never
     * called from a key-path callback. */
    int (*acquire)(void *user, hunmin_suggestion_key_lease *out);
    void (*release)(void *user, const hunmin_suggestion_key_lease *lease);
} hunmin_suggestion_key_source;

/* Production constructor: the engine copies only the callback struct; the
 * source object and its user live at least as long as the handle. */
HUNMIN_EXPORT hunmin_suggestion_ingest_state *
hunmin_suggestion_ingest_new_with_key_source(const char *private_dir,
        const char *model_version, const hunmin_suggestion_key_source *source);
```

`hunmin_suggestion_ingest_new(dir, model, const uint8_t key[32])` remains only
as a test/standalone single-thread convenience wrapping a static source
(generation 1, no lock); production C frontends and Android use
`new_with_key_source`. The engine handle stores only the callback copy,
generation seen at bind, and derived digests — never a persistent key pointer
or byte copy. Engine operations that need key bytes (`load` digest mismatch,
provider lexicon HMAC map build, `prepare_layout`, `ingest_flush` digest
refresh if needed) call `acquire`, verify `generation` is non-zero/current,
use the bytes, and call `release` before file I/O; `round` validation/apply,
`commit` snapshot encode, provider callbacks and `live_key` never call
`acquire`. If `acquire` fails or the generation changed, the operation returns
`RETRY`/falls back public-only without reading retired bytes. Internal
`suggestion_state` no longer stores a key pointer: the ingest handle computes
expected `key_id`/`model_digest` under a lease and passes digests to state
functions; `suggestion_state_live_key` takes a precomputed layout digest.

**C session key source and lock order.** `hunmin_suggestion_session` owns the
32-byte key, a platform rwlock/SRWLOCK and monotonic `key_generation`, and
implements `hunmin_suggestion_key_source` (`acquire` takes the shared lock and
returns the key pointer+generation; `release` unlocks). Internal writer
functions: `hunmin_suggestion_session_key_load_existing` (1 loaded, 0 absent,
-1 error; never creates; under installation lock), `hunmin_suggestion_
session_key_source(s, &source)` (returns the borrowed source struct),
`hunmin_suggestion_session_key_retire` (exclusive lock, generation++,
zeroize, after sink unbind/detach), and `hunmin_suggestion_flush_state(session,
sink)`. Lock order is `suggestion.lock` then key lock; no path takes key lock
then `suggestion.lock`. The hook/sink pass the session key source to the
engine sink context (`hunmin_suggestion_engine_sink_new(dir, model, source)`
replaces the raw-key parameter; the sink ctx stores the source copy). The
frontend sink/flow is the same single owner: `reset`/`setEnabled(false)`/
`shutdown` stop new key-path work, mark sink inactive/unbind engine handle
(clear layout cache/queue), then retire the key (exclusive guard, generation++,
zeroize), then delete/keep files.

**Android key vault and JNI adapter (no out-of-guard copy).** Kotlin owns the
Android key in one flag-gated `SuggestionKeyVault` class
(`frontends/android/app/src/suggestionRecord/java/org/hunmin/ime/
SuggestionKeyVault.kt`): it holds the 32-byte key, a synchronized lock and a
`generation: ULong`; `acquire(): Lease?` returns a transient copy under the
synchronized lock (or the native adapter copies while the lock is held),
`release(lease)` zeroizes the transient bytes and unlocks, `install`/`retire`
mutate under the synchronized write lock and increment generation; the writer
uses the vault for its key load/create/HMAC/zeroize operations instead of a
free raw key, and `keyForIngest()` copy is removed. `hunmin-jni.c` implements
`hunmin_suggestion_key_source` with a per-handle adapter context: global ref
to the vault + `JavaVM*` + a transient 32-byte lease buffer; every native
ingest wrapper sets a thread-local `JNIEnv*` on entry/clears on exit; the
adapter `acquire` upcalls the vault's synchronized acquire, copies the 32 bytes
into its transient buffer, returns buffer+generation; `release` zeroizes the
buffer and upcalls unlock. No persistent key bytes exist in the JNI handle;
the native handle is opened with `nativeSuggestionIngestOpen(dir, model,
vault)` (no `jbyteArray key`), and callback upcalls happen only inside the
JNI-invoked wrappers on the executor thread. JNI reset/disable marks the
engine inactive/unbinds, retires the vault under its write lock after the
main-thread layer-detach handshake, and frees the global ref/handle; provider
callbacks hold no key. Tests: open takes a vault not a byte array; acquire/
release balanced; transient buffer zeroized; generation changes on
rotate/reset; ingest after reset returns RETRY/neutral; no `h->key` copy or
`keyForIngest` remains.

**Enabled startup with no key yet.** Opt-in ON must not create a key until the
first non-secure record write. `bind_engine_sink(base_model_version)` records
a pending binding without touching files; `sync_engine_sink` only loads an
existing key (never creates one). If no key exists: `sync_engine_sink` returns
0, hook stays unbound, `attach_layer` records the layer as pending **and
immediately registers the layer detach hook** (`hm_cand_set_provider_detach(l,
on_layer_detach, st)`) without installing the provider (layer stays
public-only, model version `/none`), `live_key`/`flush`/ingest are no-ops, and
no directory/key/ring/state exists. The hook is registered before any key or
provider exists, so `hunmin_buffered_preedit_reset/free` before sync invokes
`on_layer_detach` and removes the pending entry; the engine free/detach path
clears both the provider and detach hook on every entry before freeing. The
writer's first non-secure write creates/loads the key; the frontend/hook calls
`sync_engine_sink`, which acquires the key lease, loads state off the key path
under the installation lock, builds maps/view, and installs the provider on
still-live pending layers (or leaves public-only if state newer/corrupt/OFF).
Tests: enabled startup without key creates nothing and offers public-base
candidates; attach-before-sync then layer reset/free removes pending entry and
leaves no dangling pointer; first write creates key; sync binds; second
suggestion sees provider; secure startup creates nothing.

### FE25-INGEST-SINK

**One engine handle per process/session.** A process has one
`hunmin_suggestion_ingest_state` behind its shared sink, not one for ingest
and another for provider attachment. Add the internal frontend accessor
`hunmin_suggestion_ingest_state *hunmin_suggestion_engine_sink_ingest(
hunmin_suggestion_engine_sink_ctx *ctx)` (borrowed; valid until sink reset/
detach/free) and use it for attach/detach/live-key/flush/prepare-layout.
Android exposes the same single JNI handle (see `FE25-INGEST-FRONTEND-
CONTRACT`). Provider attachment therefore observes the same handle the sink
commits, with no double state load and no key copy.

**One result-code table (public API, sink callbacks, Kotlin).** All opt-in
ingest entry points and sink callbacks use this single `int` table
(`hunmin_suggestion_ingest_result` in `hunmin_suggestion_ingest.h`, mirrored
by Kotlin `SuggestionIngestResult`):

| constant | value | meaning |
|---|---|---|
| `HUNMIN_SUGGESTION_INGEST_OK` | `0` | accepted / committed / loaded ok or fresh / nothing to do |
| `HUNMIN_SUGGESTION_INGEST_DROP` | `1` | **permanent** invalid/unsupported round (only `round`/sink `round`); no state/`consumed_seq` mutation |
| `HUNMIN_SUGGESTION_INGEST_RETRY` | `-1` | transient/ephemeral failure or error (I/O, lock, probe, missing/retired key lease, invalid NULL API args); ring untouched, retry later |
| `HUNMIN_SUGGESTION_INGEST_DISABLED_NEWER` | `2` | newer ring/state schema refusal; ring/state untouched, personalization disabled until explicit reset |

Mapping is explicit and replaces the merged ambiguity: `load` returns `0`
ok/fresh, **`2` newer schema (not `1`)**, `-1` error — update the header
comment and tests; `round` returns `0` accepted/idempotent skip, `1`
permanent malformed/unsupported round, `2` newer schema, `-1` transient/
caller error; `commit`/`flush` return `0`, `-1` transient, `2` newer schema
(never `1`); `begin_ingest`/`finish_ingest`/`flush_state` return `0`, `-1`,
`2` (never `1`); internal `suggestion_state_load`'s
`HUNMIN_SUGGESTION_STATE_NEWER_SCHEMA = 1` is translated to public `2` in
`hunmin_suggestion_ingest.c`, and internal state errors map to `-1` except
round-validation failures mapped to `1`. Kotlin `SuggestionIngestSink`
`begin()/round()/finish()/flush()` return these same ints; `nativeSuggestion
IngestLoad/Round/Commit/FlushState` pass them through unchanged. Ring and
tests use the same constants with no per-layer translation.

**Sink transaction contract (C and Kotlin).** Append optional transaction
callbacks to `hunmin_suggestion_engine_sink` (append-only; existing aggregate
initializers zero them):

```c
typedef struct hunmin_suggestion_engine_sink {
    void *user;
    int (*ingest_round)(void *user, const hunmin_suggestion_record *records,
                        int count);
    int (*begin_ingest)(void *user);   /* start one ring transaction */
    int (*finish_ingest)(void *user);  /* commit accepted rounds + live keys once */
    int (*flush_state)(void *user);    /* flush live keys/dirty state when no rounds */
} hunmin_suggestion_engine_sink;
```

`hunmin_suggestion_ingest` (C writer) and Kotlin
`SuggestionRecordWriter.ingest` wrap one ring walk as **one transaction**:

1. Under `suggestion.lock`, after key/enabled/secure/header validation, walk
   live slots. `begin_ingest` is called lazily **once before passing the
   first complete final shown round**; a walk with no such round (empty ring,
   only pending/expired/not-shown/gap/drop units) never calls
   `begin_ingest` or `finish_ingest`. `begin_ingest` `0` proceeds; `-1` aborts
   with ring untouched; `2` aborts and disables; `1` never returned.
2. For each complete final round call `ingest_round` once with its shown
   members in `rk` order. `0` counts accepted; `1` drops that round
   permanently (no state mutation) and continues; `-1` aborts with ring
   untouched; `2` aborts and disables.
3. `finish_ingest` is called **only when at least one round was accepted in
   this transaction**. Before committing its one snapshot, `finish_ingest`
   **drains the pending live-key queue into the transaction state** under
   `suggestion.lock` and applies decay; commit writes one snapshot and
   publishes one provider view. `0` commits once; `-1` leaves the ring
   untouched and keeps dirty in-memory state (including drained key updates);
   `2` aborts and disables. With zero accepted rounds in the ring walk there
   is no `finish_ingest` call; after the walk the writer calls
   `sink->flush_state` if present (and the hook/writer session flush path does
   likewise when no ring exists), which drains live keys and commits at most
   one snapshot only if keys/dirty state changed. Thus one trigger writes at
   most one snapshot even when both rounds and live keys are present.
4. On success the ring writes its alternating header with new `ingest_seq`/
   counters (durable fsync), then zeroes processed slots (best effort, flush).
   Header advance is the ring commit point. Crash after `finish_ingest` before
   header replays; state `consumed_seq` skips committed rounds. Crash after
   header before zero leaves `seq <= ingest_seq` slots that ingest and reader
   ignore and next append overwrites; never counted corrupt. Aborted/failed
   transaction writes no header/slots, so dropped counters are not
   double-counted. Custom/test sinks with NULL callbacks keep per-round
   durable callback behavior; shipped engine sink sets all callbacks.

**Engine sink begin/retry/reload/body-corrupt ordering (pinned).**
`begin_ingest`/`flush_state` on the engine sink adapter (under
`suggestion.lock`, off key path):

1. Check enabled/bound/key source lease; if unbound/disabled/acquire fails
   return `-1` (ring untouched) or `2` if newer schema already known.
2. Probe the two snapshot **headers only** (256 bytes each: magic/schema/
   header_bytes/header CRC/version/key_id/model_digest/window bounds; no body
   CRC, no table copy). Newer schema -> `2`. The probe's claimed version is
   only a reload hint; no body bytes are trusted yet.
3. If dirty in-memory accepted state exists from a failed `finish_ingest`
   (including drained live keys): if disk header version is **equal** to
   `dirty_base_version`, verify the current snapshot's body CRC before
   retrying: valid body -> retry `commit` of dirty state first (failure `-1`,
   success clears dirty); **corrupt body** -> do not overwrite it with dirty
   state: discard dirty uncommitted rounds (ring still holds rounds), re-queue
   dirty drained live-key events into the bounded key queue (overflow counted/
   watermark as live_key), then continue with normal corrupt-state load; disk
   version newer -> discard dirty rounds, re-queue drained live keys, reload
   newer state; probe/compare/body-read error -> `-1` (never blindly commit
   dirty over newer or corrupt disk state).
4. If not dirty: reload when never loaded or disk `state_version` is newer
   than cached; actual load validates full header+body CRC/reserved fields and
   applies key/model/corrupt rules (corrupt current rolls previous forward as
   new version; corrupt previous keeps current; both corrupt fresh; key
   mismatch rules in `FE25-INGEST-STATE`); if loaded version is newer than
   dirty base discard/re-queue as above; load failure `-1`.
5. Only then accept rounds; `finish_ingest` drains live keys once and commits
   once. `flush_state` follows steps 1–4, drains live keys, commits only if
   dirty/keys changed, never touches ring.

**Derive-on-first-round model behavior (fixed vs derived).** Record `mv` and
state model use the **base** candidate model version from model data `meta`
(e.g. `fixture/1`), never the provider-suffixed string
`hunmin_buffered_preedit_candidate_model_version` returns. Add shared C helper
`int hunmin_suggestion_base_model_version(const char *candidate_model_version,
char out[49])` in `frontends/common/suggestion/suggestion_model.{h,c}`: strip
final `/none`, else strip from the last `/fe25-personal/` followed by non-empty
schema ASCII; validate 1..48 schema ASCII; idempotent base pass-through; return
0 invalid. Kotlin mirror `fun baseModelVersion(raw: String): String?` in
`frontends/android/app/src/suggestionRecord/java/org/hunmin/ime/SuggestionMod
el.kt`. C helper linkage: add `suggestion_model.c` to
`HUNMIN_SUGGESTION_COMMON_SOURCES` in `cmake/HunminSuggestionTests.cmake`,
`suggestion-ingest-test`, `suggestion-hook-test` (flagged block also), and
flagged source blocks of `frontends/fcitx5/src/CMakeLists.txt`,
`frontends/ibus/CMakeLists.txt` (`hunmin_ibus_state`),
`frontends/tsf/CMakeLists.txt`, plus flagged test targets in
`frontends/fcitx5/test/CMakeLists.txt`,
`frontends/ibus/test/CMakeLists.txt`, `frontends/tsf/test/CMakeLists.txt`
wherever suggestion sources are listed. Frontends pass the base to
`hunmin_suggestion_engine_sink_new`/`bind_engine_sink` and
`hunmin_suggestion_input.mv`.

`hunmin_suggestion_engine_sink_new(dir, model_version, const
hunmin_suggestion_key_source *source)` treats non-empty `model_version` as the
**fixed active base** (normalized by helper; invalid -> error/NULL): existing
state can load/attach provider and `flush_state` can commit live keys (creating
a fresh snapshot with that fixed model) before any suggestion round. NULL/`""`
selects **derive-on-first-round** mode with these pinned pre-model rules:
`begin_ingest` is a no-op preparation (checks key source/generation/enabled,
does no state load/open/I/O); `load` returns `0` no-op without file I/O;
`commit`/`flush_state` return `0` no-op without file I/O and leave any queued
live-key events intact (no guessed model, no state/key/directory creation);
provider `attach_layer` records pending with the detach hook registered and
leaves the layer public-only; `live_key` queues under the bounded queue (no
persistence). The first `ingest_round` that is **not** a permanent drop (`1`)
validates the round, derives its base `mv` (invalid/mixed -> `1`), opens the
state handle with that base (normal load/model-mismatch fresh rules; newer
schema -> `2`, load error -> `-1`), then applies the round. If all rounds are
dropped, no model/state is opened. After the first successful
`finish_ingest` commit (or later successful load/rollback) the handle sets its
model, publishes the provider view, builds lexicon maps, and installs the
provider on still-live pending layers off the key path; until then layers stay
public-only. Later rounds with a different base in derive mode reopen the
state for the new model under the model-mismatch fresh-state rule, discarding
uncommitted old-model rounds (and re-queuing drained keys as above) as the
ring advances past them on success. Fixed mode treats other-model rounds as
old/foreign consumed without applying; frontends recreate/re-bind the sink
when their active base changes. Each round must be homogeneous in `mv`; mixed
`mv` is permanently invalid (`1`). Tests pin helper vectors, fixed flush
before rounds, derive no-round no-op/no-files, first valid round opens model
and commits queued keys, first dropped round does not set model, derive model
change, fixed old-model skip.

**Android JNI valid-round mapping (`v` field).** Merged
`SuggestionRecord.toIngestFields()` omits `v` and `hunmin-jni.c`
`nativeSuggestionIngestRound` zero-fills `hunmin_suggestion_record` before
copying those 40 fields, which would leave `r->v == 0` and make every Android
round permanently dropped under the `v == 1` validation below. Fix contract:
JNI sets `r->v = 1` explicitly for every record after `memset` (the Kotlin
`SuggestionRecord` constructor validates/defaults `v = 1`, and
`SuggestionMapping` only maps records with `v == 1`; any future added field
must keep this explicit assignment; `toIngestFields` remains the 40-field
mapping or includes v with both sides updated together). Add a C valid-round
test with a record shaped exactly like Android's filled record (`v=1`,
identity/secondary metadata) accepted, negative `v=0`/`v=2` rejected (`1`),
and Android unit/instrumentation test asserting a mapped Android round reaches
`nativeSuggestionIngestRound` with `v=1` and is accepted (and direct Kotlin
`toIngestFields`/mapping test).

**Round grouping and validation.** `hunmin_suggestion_ingest_round` accepts
exactly one settled round: `1 <= count <= 8`, every record `shown == 1`, `v
== 1`, `sf` in `physical|onscreen`, `ok` in `completion|typo`, `mv` one
non-empty valid schema string, same non-empty `s` (20-char UTC session id),
same `ki` (16 lowercase hex), same `sid`, `on == count`, and for index `i`:
`rk == i` and `seq == records[0].seq + i` with `seq >= 1`. Enum/consistency:
`oc` in the final set (`kept`, `dismissed`, `retyped`, `backspace-undone`,
`not-chosen`, `mode-switched`, `unknown`; no `pending`/`not-shown`); `cause`
in schema enum; completion has `cause=none, eu=none, ei=255, ep=none, ew=0,
ed=0`; typo follows §1.3/§467.1 cause/unit/position/`ei <= ew` (including
`ei==ew` only for omission/doubling) and `ed` 1–2 or 255 for unknown; `sh`/
`th` 32 lowercase hex; `fh` presence/value by outcome (`retyped` requires
valid `fh`; `backspace-undone` optional valid `fh`; others must not carry
`fh`); selected carrier `has_sd` follows the matrix below.

**Valid round outcome matrix** (selected carrier = unique record with
`has_sd`):

| round shape | required records | rules |
|---|---|---|
| unselected dismissed | all `dismissed` | no `has_sd`, no `not-chosen`, no `fh` |
| unselected retyped | all `retyped` | no `has_sd`, no `not-chosen`, every record has valid `fh` |
| unselected mode-switched/unknown | all `mode-switched` or all `unknown` | no `has_sd`, no `not-chosen`, no `fh`; mixed outcomes rejected |
| selected kept | exactly one `kept`, rest `not-chosen` | `kept` has `has_sd`, no `fh`; rest no `has_sd`/`fh` |
| selected backspace-undone | exactly one `backspace-undone`, rest `not-chosen` | selected has `has_sd`; optional valid `fh` on selected; rest no `has_sd`/`fh` |
| selected then mode-switched/unknown | exactly one `mode-switched` or `unknown` with `has_sd`, rest `not-chosen` | selected has `has_sd`, no `fh`; rest no `has_sd`/`fh`; valid selected-then-switch/unknown round |

Any other combination is permanently invalid (`1`): mixed outcomes in one
round, `not-chosen` without a selected carrier, two `has_sd` records,
`kept`/`backspace-undone` without `has_sd`, selected `kept` with `fh`, or
shape disagreement. Validation runs over the whole round **before** any table
mutation/`consumed_seq` advance; `1` guarantees no state mutation. Reject
`count > 8` as `1`, remove the fixed `fresh[8]` truncation. Records with
`seq <= consumed_seq` are idempotent skips; all consumed returns 0 without
applying. Existing state tests using incomplete synthetic records update to
valid shapes (`has_sd` on selected+`not-chosen` rounds) and add valid
selected-then-mode-switched/unknown plus all invalid cases.

**Ring walk, expiry/pending ordering, drops and clearing.** Walk uses
monotonicised header wall clock `effective_now = max(h.last_wall_ms,
current_wall_ms)`, `age = (effective_now >= wt) ? effective_now - wt : 0`;
expired iff `age > SUGGESTION_RING_MAX_AGE_MS` (strictly older than 1 h;
exactly 1 h fresh; backward wall jump never expires). Counters count candidate
records; each live-range slot is accounted at most once:

- Missing/torn/wrong-key/wrong-index/unused slot at cursor: zero it, count
  `dropped_corrupt += 1` per slot, advance.
- Standalone `not-shown` (`shown=0, oc=not-shown, rk=0, on=1`, own `sid`):
  drop without sink; expired -> `dropped_expired += 1`, else no counter; zero
  and advance. Never stalls/drops a shown round. A `not-shown` row sharing a
  shown round's `sid`/`on` is malformed: consume/zero corrupt.
- Round starts at `rk == 0`; scan contiguous same-`sid` slots until `on`
  members, different `sid`, or gap/torn. If head overwritten (`rk != 0` at
  cursor), scan/zero contiguous same-`sid` members, count `dropped_corrupt`
  once per remaining record, advance; overwritten head already counted in
  `dropped_overflow` at append, never recounted.
- Partial round (head `rk=0`, fewer than `on` contiguous members before gap/
  other sid): never waits for pending. Zero present members; each expired
  present member counts `dropped_expired`, each remaining present counts
  `dropped_corrupt`; advance past present; missing seq slots count
  `dropped_corrupt` when reached as gaps.
- Complete round (all `on` members present, contiguous `rk`): **expiry is
  checked before pending**. If any member — `pending` or final — has `age >
  1 h`, drop the entire round: zero all `on`, count `dropped_expired += on`,
  advance and continue with later rounds. An abandoned expired pending round
  never stalls FIFO ingest. Only if none expired: any `pending` member stops
  the walk **before the round's first seq**; nothing in this or later rounds
  is consumed this transaction; a fresh pending waits until settled or until
  its next trigger after 1 h, when the expiry rule drops it and later rounds
  proceed. Otherwise pass shown members (not-shown filtered) to sink per the
  transaction contract: `1` drop counts `dropped_corrupt += on` (zero
  members) and continues; `0` accepted; `-1`/`2` abort with no header/slot
  writes.
- `dropped_overflow` counts records overwritten at append; `dropped_expired`/
  `dropped_corrupt` count candidate records dropped by the rules above
  (missing gap slots once); `dropped_encode` writer-side; `dropped_old_schema`
  one-time schema-1 drop. Counters write only with successful header advance,
  so transient failure/replay recounts nothing twice.

**Liveness tests:** fresh pending stops walk and later final round waits;
wall advance >1 h (+1 ms) expires pending head (`dropped_expired += on`) and
consumes later final round in same transaction; exactly 1 h fresh; backward
jump no expiry; abandoned pending overwritten/partial no stall; expired pending
alone drops; all-expired/zero-accepted writes header/counters without
`finish_ingest`; permanent invalid round dropped while later valid rounds
commit; transient `-1` leaves header/slots untouched and retries.

**Epochs, reset and no double ingest.** Lock serialisation sequences processes/
threads; sink probes/reloads newer `state_version` before applying or retrying
dirty state, so a stale handle never clobbers another frontend's commit.
State commit then header failure/crash replays idempotently by `consumed_seq`;
header advance then slot-zero failure never re-ingests. Key-mismatch handling
never unlinks an open ring inside a transaction (see `FE25-INGEST-STATE`).
`hunmin_suggestion_engine_sink_reset(ctx)` runs after successful writer reset
deletes key/ring/state: mark inactive/unbind key, detach pending/attached
layers on the layer-owning thread, drop/free cached handle and rebuild fresh on
next `sync_engine_sink` (fresh seq-1 not skipped), clear queue/layout cache/
dirty. Disable (`setEnabled(false)`) settles pending `unknown`, runs one
ingest/flush while bound and non-secure (transient leaves it for next enable),
then detaches/unbinds/frees handle and retires key keeping files. Reset
deletes key first, then ring and both snapshots, increments session epoch on
every request (§467.2), writes no stale settlement. Timer/boundary after reset
sees no key/ring and creates nothing.

### FE25-INGEST-STATE

**State update table (state schema stays 1, 265,616 bytes/snapshot).** Ingest
applies one validated round (all members final, homogeneous current `mv`)
before commit. Magnitudes are Q16.16 weights saturating at `INT32_MIN`/
`INT32_MAX`; labels/bounds stay merged state behavior:

| outcome | words | prefixes | MRU / word event | calibration | window |
|---|---|---|---|---|---|
| `kept` | `sh` `+65536`; `word_event_seq++` and `last_seq=seq` | `th` `+65536` (`last_seq=seq`) | insert/move `sh` at `seq` | shown `+65536`, kept `+65536` | one code `1` per round |
| `dismissed` | `sh` `-16384` | none | none | shown `+65536` | one code `3` per round |
| `retyped` | `sh` `-32768`; if `fh` present `fh` `+65536` with `word_event_seq++`/`last_seq` | none | positive `fh` does not enter MRU | shown `+65536` | one code `4` per round |
| `backspace-undone` | `sh` `-32768`; if `fh` present `fh` `+65536` with `word_event_seq++`/`last_seq` | none | positive `fh` does not enter MRU | shown `+65536`, undo `+65536` | one code `2` per round |
| `not-chosen` | none | none | none | shown `+65536` (if shown candidate) | no entry |
| `mode-switched`, `unknown`, `not-shown` | none | none | none | shown only for shown candidate (`not-shown` excluded) | no entry |

One multi-candidate round adds one window entry and at most one selected
outcome; calibration increments only for records whose `mv` equals loaded state
model; old-model records consumed without applying labels/calibration.
`not-shown` never reaches sink; direct engine call carrying it is rejected.
50-entry window stores one byte code per decided round (`1` kept, `2`
selected-undone, `3` dismissed, `4` retyped), circular via `win_head/win_count`;
ambiguous/mode-switched/unknown/not-chosen/not-shown do not enter. Accepted
precision is `rounds_kept / rounds_selected` with `selected = kept +
backspace-undone`; accepted share is count-only reader metric, never rollback
trigger.

**Bounds, decay and recency.** Caps words 4096, prefixes 4096, MRU 512, keys
256, calibration 64, window 50; snapshot layout/offsets/CRCs unchanged (state
schema 1, 265,616 bytes; two snapshots + ring schema 2 = 1,580,064 bytes).
Eviction chooses smallest decayed-at-commit weight, tie lexicographically
smallest hash; keys tie layout digest then key code; MRU evicts smallest
`last_seq`; hits saturate 65535; seq fields u64. Decay is global at commit with
7-day half-life: `Δ = now_wall - updated_wall_ms` clamped at 0 for backward
jump (anchor then `now_wall`), every occupied table/calibration weight
multiplied by `2^(-Δ/7d)` in integer Q16.16 half-away-from-zero; read-only
queries apply same decay to query wall without mutating. `mr = word_event_seq -
last_seq` only inside 500-word window (`age < 500`, else sentinel
`4294967295`); `kr = key_press_seq - last_seq` saturated at `4294967294`.
Half-life/magnitudes/caps are provisional model parameters (#464/#308).

**Live key recency (key-path safe, public opt-in API).** Add to
`libhunmin/include/hunmin_suggestion_ingest.h` (opt-in only):

```c
/* Cache layout digest off key path under the key lease (no file I/O). */
int hunmin_suggestion_ingest_prepare_layout(hunmin_suggestion_ingest_state *st,
                                            const char *layout);
/* Queue one non-secure text-key press for next commit; no key access, no file
 * I/O, no writer lock wait. Returns 0 accepted/ignored, -1 invalid args. */
int hunmin_suggestion_ingest_live_key(hunmin_suggestion_ingest_state *st,
                                      const char *layout, uint16_t key_code);
/* Flush pending live keys/dirty state without touching the ring (same result
 * enum): 0 committed/nothing, -1 retry, 2 disabled-newer. */
int hunmin_suggestion_ingest_flush(hunmin_suggestion_ingest_state *st,
                                   uint64_t now_wall_ms);
/* Atomic dropped-event diagnostic count since handle bind/reset. */
uint64_t hunmin_suggestion_ingest_dropped_keys(const hunmin_suggestion_ingest_state *st);
```

The handle keeps up to 8 volatile `(layout id, 8-byte digest, generation)`
entries; `prepare_layout` acquires the key source lease under the lifecycle/
writer serialization, computes `suggestion1:layout` first 8 bytes, caches it
and releases (no I/O); cache invalidates on unbind/retire/generation change/
reset. `live_key` never hashes or touches key bytes: lookup only; miss/inactive/
unbound returns 0 ignored. Frontends call `prepare_layout` for active Hangul/
Latin (and keypad) layouts at bind/sync and on layout/language change off the
key path; `attach_layer` also prepares the layer's active layout when bound.

Pending queue is a bounded lock-free ring of 4096 entries `(layout_digest[8],
key_code u16, event_seq u64)` using C11 atomics/platform atomic wrapper (`<std
atomic.h>` or Windows intrinsics) with explicit memory ordering: fields are
`atomic_int accepting` (store 0 release on reset/disable, store 1 release on
bind), `atomic_uint inflight` (producer increments acquire after checking
`accepting`, rechecks accepting, decrements release), `atomic_uint_fast64_t
claim_seq` (`fetch_add(relaxed)+1`), `atomic_uint_fast64_t dropped_watermark`
(atomic max via CAS acq_rel), `atomic_uint64_t key_dropped` (fetch_add
relaxed), `atomic_uint32_t head/tail` (CAS loops acquire on reserve/publish),
and per-slot `atomic_uint state` (0 empty, 1 writing, 2 ready, 3 draining):
producer reserves tail slot, writes digest/code/seq relaxed, stores state ready
release; single writer-side drainer loads state acquire, copies, stores state
empty release, advances head release; consumer checks head acquire/tail
acquire. Every accepted call claims `event_seq = fetch_add(claim_seq,1)+1`;
with room it publishes and returns 0; when full it increments `key_dropped`,
raises `dropped_watermark = max(watermark, event_seq)`, returns 0 (no wait/
allocation/growth); dropped getter reads `key_dropped` acquire. The key path
is lock-free (CAS retry loop only; no mutex/condvar/syscall; uncontended single
producer wait-free). Writer drain at `commit`/`finish_ingest`/`flush`: apply
each queued event (`weight += 65536`, `last_seq = max(last_seq, event_seq)`,
same 256 cap/eviction), then `key_press_seq = max(key_press_seq, max drained
event_seq, dropped_watermark)`; dropped events add no weight/`last_seq` but
advance recency. Multiple producers safe; drain each committed entry once.
Reset/disable stores `accepting=0` release, waits (bounded spin/yield on writer
thread) for `inflight==0` acquire, then clears queue/watermarks/counters/
layout cache without racing producers, invalidates cache; handle free requires
no frontend live_key callers (owner-thread hook/Android detach handshake).
`finish_ingest` drains keys into its transaction before one commit; only a
successful commit discards drained entries; failed commit keeps them in dirty
state without double-applying; if dirty is discarded because disk version is
newer/corrupt, drained entries are re-queued ahead of new events under the same
bounded capacity/watermark. `key_press_seq` semantics: every accepted/observed
key claims sequence; dropped keys advance recency counter but not weight.
`suggestion_state_live_key` remains internal merge helper. Tests: cache-miss no
key lease, prepare_layout, event sequence/drop/watermark, overflow diagnostic,
concurrent producers/drain with atomics stress, flush persistence with no
rounds, commit failure retry/requeue no double weight, reset race clearing,
persistence one snapshot per trigger.

**Snapshots, rollback, latch, reset, key-mismatch and config.**

- Two alternating snapshots `suggestion-state-a`/`b`; valid higher
  `state_version` current, other valid previous; commit decays, increments
  version, writes other slot atomically (temp/fsync/rename/dir fsync or
  `MoveFileEx(WRITE_THROUGH)`), 0700 dir/0600 files, `O_NOFOLLOW` where
  implemented. Newer `state_schema` untouched, disables ingest/commit/provider
  until explicit reset. Key mismatch: **state load deletes only both state
  snapshots** and returns fresh; it never deletes `suggestion-ring` (state load
  runs inside an open ring transaction or provider attach; writer owns the ring
  epoch). The writer open path (`open_ring_epoch`) deletes/replaces a stale
  ring on key_id mismatch before any transaction; session reset/hook reset
  deletes ring after key. Thus a key mismatch inside a writer transaction
  cannot unlink the open ring under its handle; after key change the next
  writer open drops the stale ring fresh, while state load starts fresh.
  Model mismatch replaces both snapshots with one fresh snapshot for new model
  (old version+1, no rollback across models). Corrupt current rolls valid
  previous forward as new version; corrupt previous with valid current loads
  current; both corrupt fresh while keeping ring under matching key; full
  header+body CRC/reserved validation fails closed.
- **Conflicting-process reload/header-body probe:** begin/flush probes headers
  only (256 bytes, CRC/version/key/model/window bounds) as a reload hint; actual
  decode validates body CRC/reserved fields. If dirty retry is considered,
  verify current snapshot body CRC first: valid -> retry commit; corrupt ->
  discard dirty/requeue keys and follow normal corrupt load; newer header/body
  version -> discard dirty/requeue keys and reload; probe/body read error ->
  retry. A stale process never clobbers newer/corrupt disk state.
- **Rollback preserves ring consumption:** manual and automatic rollback
  restore previous tables/window/anchors as new monotonic `state_version` with
  `rolled_back_from = old_version` (automatic sets latch=1), but keep current
  `consumed_seq` (or larger of current/restored) so consumed rounds never
  replay/double-apply after crash. Tests update old lower-consumed expectations.
  Manual rollback requires valid previous snapshot matching schema/key/model/
  CRC; otherwise nonzero/no change; does not clear restored window.
- **Rollback latch semantics:** persisted diagnostic `rollback_latch` (0 never
  automatic in lineage, 1 automatic occurred), set on any automatic rollback
  including no-previous fresh fallback, preserved by manual rollback/restored
  snapshots, cleared only by key/model/reset fresh state; it does not block a
  later automatic rollback — the loop guard is cleared window + fresh full 50
  decided + minimum selected sample (one-step depth). Tests cover two cycles
  and manual.
- **Automatic rollback configuration:** defaults remain OFF
  (`automatic_rollback=0`, `min_selected_rounds=20`,
  `precision_limit_permille=900`, `undo_limit=0`); values are maintainer
  ruling. Public opt-in config struct/API:

```c
typedef struct hunmin_suggestion_personal_config {
    int automatic_rollback;            /* default 0; valid 0 or 1 only */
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

  Configure validates `automatic_rollback` is exactly `0` or `1` (reject 2/-1
  with -1 and unchanged config), `min_selected_rounds` 1..50,
  `precision_limit_permille` 1..1000, `undo_limit` 0..50; NULL handle/config
  -1. **Config is runtime-only/non-persisted:** lives only in handle memory;
  not in state header/tables/snapshots; defaults applied every new handle/
  process; frontends do not tune it; tests recreate handle and assert
  defaults/absence from bytes. Trigger when enabled, window 50 decided,
  `selected >= min_selected_rounds`, precision `kept*1000 < limit_permille*
  selected` or `undo > undo_limit`; restore one-step previous valid snapshot
  (or fresh tables with latch if none), clear window, set latch, keep
  `consumed_seq`, require fresh full window+minimum sample before next. Manual
  rollback allowed regardless latch.
- **Reset/OFF:** reset deletes key first, then ring and both snapshots
  (writer/hook/Kotlin ordering); engine reset deletes only snapshots, never
  key/ring; OFF stops writing/reading, reverts base without deleting files;
  reset returns base/enabled-fresh and resets cached ingest handle/sink so new
  seq-1 records ingest. Pending key queue/layout cache/dirty/provider view
  cleared/zeroized on reset/OFF/free; key lease/bytes retired by owner.

**Privacy invariants (corrected per-artifact contract).** Raw **word text**
(suggested/typed/previous/final words) exists only transiently inside the
writer hash step; it never enters the engine ingest API
(`hunmin_suggestion_record` has hashes/metadata only), ring slots, state
snapshot, provider view or reader output. Ring slots intentionally carry
layout/model/session metadata (`lay`/`llay`, `mv`, `s`, `fe`, `sf`, etc.);
state snapshots carry keyed digests only; provider exposes ids/numbers only;
reader report/meta are counts/allowlisted aggregates. Per-artifact tests:

- **Ring slots** intentionally contain canonical ASCII metadata (`v`, `ki` =
  16 lowercase hex key-id, `seq`, `sid`, `s` session id, `wt`/`t`/`dt`/`sd`,
  `mv`, `sf`, `fe`, `lay`/`llay`, `mode`, `ok`, `cause`, `eu`/`ei`/`ep`/`ew`/
  `ed`, `gm`/`fm`, numeric features) and keyed hash fields `sh`/`th`/`ph`/
  `fh`/`kh` as 32 lowercase hex tokens. Tests assert: no raw synthetic word
  (NFC or NFD bytes), no raw 32-byte/HMAC key bytes or 64-hex key string in
  any slot; `ki` equals header key_id hex; hash fields are deterministic keyed
  HMACs changing with a different key; after ingest consumed slots are zeroed
  or ignored via `seq <= ingest_seq`. Do not assert absence of layout/version/
  session ids or 32-hex tokens in ring bytes — they are intentional schema
  metadata/hashes.
- **State snapshots** intentionally contain fixed header/tables: 16-byte
  binary HMAC hashes, 8-byte binary key_id/model_digest/layout digests,
  numeric weights/sequences/counters; no raw synthetic words (NFC/NFD), no raw
  layout/model/session/path strings, no raw key bytes or 64-hex key, no ASCII
  hex encoding of hashed fields (assert expected binary 16-byte hash present
  and its 32-hex string absent). Do not scan intended 8-byte binary digests as
  forbidden.
- **Provider outputs** expose only public lexicon word ids, numeric recent/
  personal/key/calibration values, booleans and presentation model version
  string (`<public base>/<provider schema>`); no raw text/hashes/key/paths/
  session/time. **Reader report/meta** remain count-only under §4 allowlist
  (aggregate `by_version`/`by_layout` keys allowed; no raw words, 32-hex
  tokens, session ids, paths, key ids, key bytes); selfcheck forbidden scan
  stays. Flagged-build opt-out scan is defined in `FE25-INGEST-VERIFY`.
  OFF/secure tests assert zero new files/key/records/state/key-recency events;
  reset deletes key first then ring/snapshots.

### FE25-INGEST-PROVIDER

**Seam and ownership.** Core seam is existing append-only
`hunmin_candidate_personal_state` (`HUNMIN_CANDIDATE_PERSONAL_SCHEMA =
"fe25-personal/1"`) in `libhunmin/include/hunmin.h`; no core struct field/
signature change. Engine adapter `libhunmin/src/suggestion_ingest.c` owns only
provider implementation (`word_metrics`, `recent_word_ids`, `key_recency`,
`calibration`). Frontends only attach/detach through
`hunmin_suggestion_ingest_attach_layer/detach_layer`; never compute features/
hashes/frequencies/decay/multipliers, never read state files, never call the
writer from a provider callback. Callbacks are read-only: never mutate state,
acquire `suggestion.lock`/key lock, call writer, allocate unbounded memory, or
expose raw text/hashes/key material. `candidate.c` fail-closed rule remains:
absent/disabled/corrupt/newer-schema/key-mismatched state -> empty overlay/
public base; schema mismatch ignores provider; callback nonzero/non-finite/
negative personal count/`multiplier <= 0` makes that refresh public-only;
composition/typing never fail. Provider mode suffix in `candidate_model_version`
is presentation only.

**Publication only off the key path.** Handle publishes an immutable,
refcounted provider view with occupied word entries (hash -> anchor weight,
`last_seq`), MRU hashes/resolved recent ids, key-table entries, calibration
values. View is built/swapped **off key path only** at successful `load`,
transaction `commit`/`finish_ingest`, `flush` commit, `rollback`, or initial
`attach_layer` after sync/model/load — **never per round** inside a transaction
and never during candidate refresh. While transaction applies in memory,
provider callbacks read last committed view; new view appears once after
durable commit. `attach_layer` may build lexicon word-id HMAC maps only off key
path at startup/prepare (uses key source lease transiently under writer/lock
serialization), never inside key callback/refresh. In derive-before-model mode
provider stays pending/public-only until first model commit/load then builds
maps/view and installs on still-live pending layers. Tests: provider values
unchanged after `round` before `commit`; change once after commit; one
transaction with multiple rounds + live keys makes at most one commit/view
publication.

**Thread-safe lifecycle and pending attach hook.** Handle has small lifecycle
lock protecting active/unbound flag, attached/pending layer list and view
pointer. Provider callbacks run on layer-owning/input thread: acquire view ref
under lock (short, no writer/key lock/file I/O), O(1)/O(recent) lookup outside
lock, release; view swap frees old view when refs drop. Inactive/unbound
callbacks return neutral values (`recent=0`, `personal_count=0`, no recent ids,
`multiplier=1.0`, scale `1.0`/margin `0.0`) with 0 (public base); no state/key
memory touched. `attach_layer` on layer-owning thread:
- if handle has bound key/model (or fixed model): build/publish provider under
  lock and set it on layer;
- if unbound/keyless/derive-before-first-model: add to pending list and
  **immediately call `hm_cand_set_provider_detach(l, on_layer_detach, st)`**
  without setting provider; layer reset/free invokes `on_layer_detach` and
  removes the pending entry safely; sync/first commit later moves still-live
  entries to provider-bound only; never writes to freed layer.
`detach_layer` clears layer provider + detach hook, removes attached or pending
entry. `hunmin_suggestion_ingest_free` marks inactive under lifecycle lock,
clears provider + detach hook on every attached/pending layer, frees contexts
and views; caller must obey layer-owning thread rule or detach on owner thread
first. Public mutating calls run writer thread under `suggestion.lock`; Android
input thread may read views concurrently with executor commit safely; provider
never reads key/writer lock. Key retire/reset safe: views/maps hold no key,
callbacks don't read key, live_key doesn't use key. Tests: attach before sync,
layer reset/free removes pending hook with no dangling pointer, free/detach
stress with concurrent callback/swap, inactive neutral responses.

**Exact callback mappings.**

- `word_metrics(user, word_id, &recent, &personal_count)`: precomputed
  `word_id -> 16-byte word-domain HMAC hash` map for active lexicon; absent/
  unknown id/state returns `recent=0.0`, `personal_count=0.0`. Word table
  presence = occupied flag; `personal_count = max(0.0, anchor_decayed_weight_
  q16/65536.0)` (negative/zero yields 0; eviction/negative weight does not
  erase MRU presence). `recent = 1.0` iff word hash is **present in MRU table**
  (occupied: `last_seq != 0` and non-zero hash), `word_event_seq >= last_seq`,
  and `age = word_event_seq - last_seq < 500` (0..499 recent; 500 not; absent
  sentinel clear), independent of word-table presence. **Anchor-only decay:**
  provider values decayed to state commit anchor `updated_wall_ms` and fixed
  until next load/commit/flush/rollback; no wall decay between commits and no
  clock read on key path; state query APIs retain exact query-time decay.
  Tests: wall advance without commit unchanged; commit at advanced time one
  half-life decay; age 499/500 boundary; MRU present despite word eviction.
- `recent_word_ids(user, emit, ctx)`: emit up to 512 MRU entries satisfying
  occupied/age<500 rule, descending `last_seq`, resolved via precomputed
  reverse map to public lexicon ids; dedupe; ignore absent ids; retain no raw
  text. Inactive/unbound -> emit nothing, return 0. Maps rebuild attach/sync,
  data reload (detach/attach), key change, reset, state load.
- `key_recency(user, layout, key_token, &multiplier)`: resolve layout digest,
  map canonical token to state key code, query anchor-decayed key weight/
  recency `kr`, return multiplier. **Physical mapping now:** `key_code = token
  & 0x7f`. **On-screen mapping deferred until #463 shared keypad definition
  data/helper exists:** callback has no surface arg; adapter reads attached
  layer `candidate_surface` (O(1)); onscreen returns identity `1.0` until
  then (no guessed keycap index). Until #308/#464 rule recency formula, adapter
  leaves callback NULL (identity 1.0); absent entry/unmapped token/unavailable
  data returns `1.0` never fails refresh; genuine query error nonzero/fail
  closed. Formula ownership `suggestion_ingest.c`; tests raw key table,
  physical mapping, default/deferred onscreen identity.
- `calibration(user, surface, &score_scale, &margin_offset)`: state stores raw
  per-surface×kind×cause shown/kept/undo weights (incl. insertion slots
  40..43); `cb_calibration` in `suggestion_ingest.c` is single home converting
  calibration/window evidence to per-surface scale/margin. Until #464/#308
  rule pass `NULL` (1.0/0.0); no frontend formula; state entries queryable.
- **Prefix frequency is state-owned and internal.** Prefixes table updated on
  `kept` (`th +65536`, decayed/evicted/queryable through internal
  `suggestion_state_prefix_weight`), reconciling #468 word/prefix wording:
  provider exposes word frequency (`word_metrics`) + recent/MRU; core scoring
  inputs (`DESIGN-CANDIDATE-MODEL.md` §6.1) are context, word frequency,
  recent, edit cost; no prefix callback in `hunmin_candidate_personal_state`.
  Prefix frequency remains internal for future append-only core/provider
  design; frontends never read it; tests cover update/decay/eviction/query.

**ABI/build contract.** Default builds (`HUNMIN_SUGGESTION_RECORD=OFF`) compile
no suggestion code, export no suggestion symbol; `hunmin.h` and
`libhunmin/tests/abi/symbols.txt` unchanged. Flagged build exports only opt-in
symbols: existing eight `hunmin_suggestion_ingest_*` plus new
`hunmin_suggestion_ingest_new_with_key_source`, `_configure`, `_get_config`,
`_rollback`, `_live_key`, `_prepare_layout`, `_flush`, `_dropped_keys` (sixteen
total), sorted in `libhunmin/tests/abi/symbols-suggestion.txt` and checked by
`abi-suggestion`; no `suggestion_state_*`/provider helper leaks as `hunmin_*`.
Sink-struct callbacks/fields and Kotlin/JNI additions flagged only. Flagged
frontend builds link engine built with `HUNMIN_SUGGESTION_RECORD=ON` (root
CMake propagates/validates for frontend subdirs; TSF standalone configure
checks selected static archive was built ON and documents matching
`-DHUNMIN_SUGGESTION_RECORD=ON` core build). Opt-out scan definition in
`FE25-INGEST-VERIFY`.

**Provider fallback/feature tests.** Absent/detached/disabled provider -> public
base; any callback failure -> public only refresh; schema mismatch ignored;
corrupt/newer/key-mismatched state -> fresh/empty no crash; recent 499/500 and
MRU presence independent eviction/negative; anchor-only decay; fixed recent/
frequency/context/edit-cost/calibration fallbacks; attach before/after
prepare; reload detach/attach; no scan/HMAC/key lease on key path; O(1) lookup
large synthetic table; concurrent callback/swap/detach stress no UAF; inactive
neutral; physical/deferred onscreen mapping; no hashes/raw words/keys/paths/
session/time in outputs.

### FE25-INGEST-FRONTEND-CONTRACT

The shared writer/engine/hook code above is #468's deliverable; frontend
tasks #461 (TSF physical), #462 (fcitx5/IBus physical), #463 (Android
on-screen) must call it and must not reimplement ranking/features/state/
hashing/decay/rollback/calibration.

**Required calls (all frontends):**

- Base model: call `hunmin_suggestion_base_model_version(
  hunmin_buffered_preedit_candidate_model_version(l), out)` for record `mv` and
  `bind_engine_sink(out)`/sink constructor; never provider-suffixed string.
  Android uses `SuggestionModel.baseModelVersion`.
- Key/engine binding: C hook/session owns `hunmin_suggestion_key_source`;
  frontends never pass raw key to engine sink/ingest constructor. At enabled
  startup (non-secure) call `hunmin_suggestion_frontend_bind_engine_sink(
  base_mv)`; call `hunmin_suggestion_frontend_sync_engine_sink()` after first
  successful non-secure write (key creation), on non-secure focus/enable and
  before layer attach; attach layers off key path with
  `hunmin_suggestion_ingest_attach_layer(handle, l)` (handle from
  `hunmin_suggestion_frontend_ingest_handle()`), detach on layer owner thread.
- Triggers: at word commit/space/focus/document change/window close/mode
  switch/selection call `HUNMIN_SUGGESTION_HOOK_INGEST()` (or Android FIFO
  `ingest(eventUs)`), which runs ring ingest then flush; secure entry
  `HUNMIN_SUGGESTION_HOOK_SECURE(1)` before field keys, leave `SECURE(0)`;
  disable `SET_OPT_IN(0)`/`setEnabled(false,eventUs)` (settle pending `unknown`,
  one ingest/flush, detach/unbind/free handle, retire key, keep files); reset
  `RESET()`/Android FIFO `reset(eventUs)` (no stale write; main-thread detach,
  delete key then ring/state, epoch++); session end `SHUTDOWN()`/`shutdown(
  eventUs)` (settle pending `unknown`, ingest/flush once, detach/free, shut
  executor).
- Live keys: off key path call
  `hunmin_suggestion_ingest_prepare_layout(handle, layout)` for active Hangul/
  Latin/keypad layouts at bind/layout change; on each non-secure enabled Hangul
  text key call `hunmin_suggestion_ingest_live_key(handle, layout, key_code)`
  (Android JNI `nativeSuggestionIngestLiveKey(handle, layout, keyCode)` on
  input thread only; no secure/OFF calls).
- Timers: only fcitx5/IBus event loop and Android service handler, 15,000 ms
  (`HUNMIN_SUGGESTION_FRONTEND_TIMER_MS = 15000`), active only enabled and
  non-secure, calling `HUNMIN_SUGGESTION_HOOK_TIMER_TICK()` /
  `timerTick(eventUs)`; TSF has no timer and relies on triggers 1–7.
- Android exact wiring: one `SuggestionRecordIntegration`/one native handle,
  one FIFO executor owns writer/state mutations. Replace `keyForIngest()` copy
  with `SuggestionKeyVault`; `SuggestionIngestJni` adds
  `nativeSuggestionIngestOpen(dir, model, vault)`,
  `nativeSuggestionIngestPrepareLayout(handle, layout)`,
  `nativeSuggestionIngestLiveKey(handle, layout, keyCode)`,
  `nativeSuggestionIngestFlushState(handle, nowWallMs)` and keeps
  load/round/commit/consumedSeq/free/attachLayer/detachLayer; JNI wrappers
  return the shared result ints and `nativeSuggestionIngestRound` sets `v=1`.
  `SuggestionRecordIntegration` exposes
  `suggestionRound(round, suggestionUs, wallMs): RoundHandle?`, `select`,
  `settle`, `roundBoundary`, `modeSwitched`, `finishInput`, `setSecureField`,
  `setEnabled`, `ingest`, `timerTick`, `flush`, `reset`, `shutdown`, and
  internal `ingestHandle(): Long`, `prepareLayout`, `liveKey`, `attachLayer`,
  `detachLayer`; no nested executor deadlock, sink `begin/round/finish/flush`
  call JNI synchronously on executor; main-thread detach handshake before
  executor frees handle/retires vault; one handle serves attach/live-key/
  ingest; no Kotlin state logic.

**Frontend design/branch updates required (stale after #467 rename/withdrawn
partial-ingest scope):**

- **#461 / `docs/DESIGN-TSF-CANDIDATE.md`** on `task/461-tsf-candidate-offer`:
  §0 replace `HUNMIN_OFFER_*`/`offer-*`/`PREREQ-ring-cadence`/`PREREQ-ingest-
  provider` with `HUNMIN_SUGGESTION_RECORD`/`suggestion-*`, schema-2 1024-slot
  ring, 15 s timer statement for frontends that own one (TSF boundary-only),
  this section as ingest/provider contract; §4 `candidate_shown_max`/
  `candidate_show_exact`; §5.1 replace `offer_hook.h`/`frontends/common/offer/
  offer.c`/`hunmin_offer_frontend_set_sink`/60 s with `suggestion_hook.h`/
  `frontends/common/suggestion/suggestion.c`, bind/sync key source lifecycle,
  startup keyless behavior, reset/shutdown; §5.2 `mv` base helper; §5.3/§5.4
  `hunmin_suggestion_settle/select_at/session_round_boundary_at` and valid
  selected-then-mode-switched/unknown; §5.5 ring capacity wired; §7.1/§7.2
  build/opt-out (`HUNMIN_SUGGESTION_RECORD`, `tools/check-suggestion-optout.py`,
  `suggestion-*` tests, 15 s); §7.3/§8 remove old sink/provider/512 blockers,
  record base helper, keyless startup/sync, live-key prepare/calls, flush,
  reset/disable, ingest latency.
- **#462 / `docs/DESIGN-LINUX-CANDIDATE.md`** on
  `task/462-linux-candidate-offer`: §1 `frontends/common/offer/` ->
  `frontends/common/suggestion/`, 15 s not 60 s, `DESIGN-OFFER-RECORD.md` ->
  `DESIGN-SUGGESTION-RECORD.md`; §2.1/§2.2 `hunmin_offer_*` ->
  `hunmin_suggestion_*`; §5.1–§5.3 names + #462 hook additions
  (`effective/set_opt_in/reset/reset_files_only`) plus key source bind/sync/
  detach/flush; §5.4 base `mv`; §5.6 replace producer-only/no-sink with this
  contract (single handle provider attach, triggers, flush, reset/detach) and
  note `candidate_frontend.c` WIP must use base helper/sync/key source/
  live-key; §7/§8 tests, 15 s timer, schema-2 ring, `suggestion-*` names,
  remove partial blockers.
- **#463 / `docs/DESIGN-ANDROID-CANDIDATE.md`** on
  `task/463-android-candidate-offer`: §1 `OfferRecordIntegration` ->
  `SuggestionRecordIntegration`, `offerRound` -> `suggestionRound`,
  `OfferRecordWriter` -> `SuggestionRecordWriter`, 15 s, JNI single handle,
  `SuggestionKeyVault`; §5.1 sink transaction `SuggestionIngestSink`
  begin/round/finish/flush sync on executor, no nested executor deadlock,
  reset/disable detach handshake/handle free, key vault no `keyForIngest`;
  §5.2 base `mv`, #467 insertion/end-position clauses landed, live-key JNI/
  prepare_layout, JNI `v=1`; §5.3/§5.4 replace `offer-key`/`offer-ring`/
  `HUNMIN_OFFER_RECORD`/`src/offerRecordUi` with `suggestion-*`/
  `HUNMIN_SUGGESTION_RECORD`/`src/suggestionRecord*` as in renamed tree and
  replace partial FE25/null ingestSink/512-slot with wired sink/provider/key
  vault/reset-disable lifecycle; §8.1/§8.3 update tests/blockers, device
  latency/memory remains `[device]`.

Current tree/#467 names are authoritative over stale offer-era names; frontend
branches rebase on renamed shared code and update cited sections in their PRs
(no compatibility aliases).

### FE25-INGEST-VERIFY

**Tests, placement and linkage (no new ctest registration).** Expand existing
targets; measure `tools/ci-time-budget.sh build` before/after expansions and
before pushing. `suggestion-ingest-test` builds only under
`HUNMIN_SUGGESTION_RECORD=ON`; default checks include `suggestion-optout`/
`suggestion-optout-android`.

- **`suggestion-state-selfcheck` (`suggestion-state-test`)**: stays state-
  table only with existing `suggestion_state.c` + `suggestion_crypto.c`; do
  not put handle/queue/flush tests there (no libhunmin link). Covers state
  update table/shapes via internal state functions, all rollback/latch/
  consumed_seq/config validation (`automatic_rollback` 0/1 etc.)/decay/evict/
  caps/window/calibration/snapshot header+config/privacy state scan/key-
  mismatch state-only discard. Live-key queue/prepare_layout/flush tests move
  to `suggestion-ingest-test`.
- **`suggestion-ingest-test`** (flagged only, links flagged `hunmin`): keep
  sources plus add `frontends/common/suggestion/suggestion_model.c` (and
  session/crypto already listed; `suggestion_engine_sink.c` already). Covers
  end-to-end ring->engine sink->state->header/slot drop; key-source
  acquire/release/generation (fake + C session source), Android-shaped v=1
  valid round test plus v=0/2 reject, result enum mapping load=2/round 1/
  retry/disabled, sink transaction begin/lazy/zero-round/no-finish/drop/
  retry/finish-drains-keys one snapshot per trigger, derive-before-first-round
  no-ops/no-files/first-round model open, fixed flush before rounds, header/
  body corrupt probe/dirty retry/requeue, key-mismatch no ring unlink inside
  transaction, expiry-before-pending/liveness/counters, validation matrix,
  config/manual rollback, live-key prepare/queue memory order/drop diagnostic/
  flush/persistence, provider view/publication/anchor decay/MRU presence/
  pending attach detach hook/concurrent stress, corrected per-artifact privacy
  scans, OFF/secure no files. Add `nativeSuggestionIngest*` contract tests in
  Android host/emulator tier where native lib loads; C v=1 test always.
- **`suggestion-ring-test`**: transaction callbacks/results, begin/finish
  failure leaves header/slots untouched, zero-round, header-first clear,
  counters, not-shown standalone, pending expiry/FIFO liveness, overwrite/
  stale equilibrium, missing-slot accounting.
- **`suggestion-hook-test`**: keep built in default build with common sources
  and custom capture sink; **in `if(HUNMIN_SUGGESTION_RECORD)` add
  `frontends/common/suggestion/suggestion_engine_sink.c` and
  `suggestion_model.c` to its sources, link `hunmin` (flagged engine exports
  ingest API), and set a test compile definition (e.g.
  `HUNMIN_SUGGESTION_ENGINE_TEST=1`) gating engine-sink/hook lifecycle cases.**
  Covers bind/sync keyless startup, first-write sync, session key source
  acquire/release, pending attach detach hook, flush/one commit, timer 15 s/
  OFF/secure, secure entry settle+ingest/flush, shutdown, reset/disable
  unbind/free before key retire, #462 opt-in/reset; default build compiles
  hook without engine linkage.
- **`candidate-model-test`**: provider callbacks/fallback/feature values;
  identity key_recency/calibration defaults; anchor-only decay/MRU presence;
  no provider read blocking.
- Android `SuggestionRecordWriterTest`/instrumentation: FIFO/epoch ingest
  stale filtering, sink transaction results, reset clears/free JNI handle/fresh
  seq-1, no nested executor deadlock, main-thread detach before executor free/
  vault retire, `SuggestionKeyVault` generation/zeroize/no keyForIngest, JNI
  `v=1` valid round accepted, base helper vectors, secure/disable timer/live-
  key suppression; device secure/OFF `[device]`.
- **Flagged-build opt-out scan definition:** `tools/check-suggestion-optout.py`
  keeps default-build scan: default `libhunmin`/frontends/Android
  classes/APK must contain none of the marker strings (`HUNMIN_SUGGESTION_
  RECORD`, `suggestion-key`, `suggestion-ring`, `HUNSUG01`,
  `hunmin_suggestion_ingest`, `SuggestionIngestJni`, `SuggestionKeyVault`,
  `SuggestionModel`); candidate data assets are public/attribution-bearing
  when a committed artifact exists and are not a forbidden personal-data asset.
  For a flagged build
  (`HUNMIN_SUGGESTION_RECORD=ON`) markers are expected: scan asserts no
  personal data files/keys/rings/state snapshots are staged in build/install
  outputs or embedded in APK, only ABI-listed
  suggestion symbols exported (`abi-suggestion` exact diff), and default
  (non-flagged) classes/APK remain marker-free; runtime OFF/secure no-file
  behavior is asserted by hook/ring/ingest tests. Document script flags
  `--build-dir <default> --flagged-build-dir <flagged> --android-classes ...
  --flagged-apk-dir ...` and expected assets.
- `suggestion-record.py --selfcheck`/vector: reader ignores `seq <=
  ingest_seq` stale after header-first zero crash; selfcheck forbidden scan
  remains report/meta scoped. Ingest latency microbench/report `ingest_us`
  field; no pass threshold asserted until #464.

**Docs and REQ-MAP plan.** Implementation updates `docs/REQ-MAP.md` honestly
without requirement text change: FE25 implementation/verified-by cells point to
new symbols (`hunmin_suggestion_engine_sink_ingest`, sink transaction callbacks
incl. `flush_state`, `hunmin_suggestion_ingest_new_with_key_source/live_key/
prepare_layout/configure/get_config/rollback/flush/dropped_keys`,
`hunmin_suggestion_base_model_version`, hook bind/sync/detach/flush/reset
helpers, Kotlin sink transaction/key vault/reset/JNI), existing test ids
(`suggestion-ingest-test`, `suggestion-state-selfcheck`, `suggestion-ring-test`,
`suggestion-hook-test`, Android unit) and updated design sections; FE24 points
to provider view/fallback contract/tests where applicable. Update design
status/implementation note, `docs/architecture.md` only if old per-round sink
named, run docs-lint --build-dir, req-map-check, wiki-lint, doctor,
check-suggestion-optout, ci-time-budget. No requirement text/layout data/
candidate artifact/B11 packaging change (the AI Hub part of B11 was resolved
later, 2026-12-21, `docs/DESIGN-CANDIDATE-MODEL.md` §4.1).

### FE25-INGEST-RULINGS

**What remains a maintainer ruling or another issue.** (1) #308 show/select
policy: shown count, exact-entry visibility, margin threshold, selecting key,
UI; FE24/FE25 defaults provisional. (2) Candidate artifact packaging:
the AI Hub part of B11 is resolved by the maintainer ruling of 2026-12-21
(`docs/DESIGN-CANDIDATE-MODEL.md` §4.1: derived candidate data distributable
with source attribution, raw originals not). The derived artifact is committed
under `libhunmin/data/candidate/` (`docs/IMPLEMENTATION-456.md`), and every
source's attribution/terms travel in its `LICENSE.md`/`meta.json`. (3)
Calibration formulas and key-recency multiplier parameters, plus automatic-
rollback precision proxy/limit/minimum-selected/undo thresholds enabled by
config: default OFF/identity until ruled; #464 owns measurement/fitting,
#308 policy; adapter locations fixed here. (4) Android secure-field/opt-out
device rounds remain `[device]`; frontend presentation/surface wiring/tests
belong to #461–#463; #468 owns shared engine/state/sink/provider/hook
contracts/shared tests.

## Design review response (issue #468; revision 3 after `03755ca` validation)

Revision 3 above resolves all seven must-fix contract gaps and the
recommendations. No item is disputed. The changes are in the named
`FE25-INGEST-*` subsections, with the corresponding tests/CMake linkage listed
in `FE25-INGEST-VERIFY`. No code, SPEC, or frontend branch file is changed in
this commit.

| review item | resolution in this revision |
|---|---|
| **FE25-REVIEW-KEY-SOURCE-BOUNDARY (must-fix)** — engine key-guard API undefined; handle gets raw pointer, cannot use session lock/generation; Android JNI copies key outside guard | New `FE25-INGEST-KEY-LIFECYCLE` defines the public opt-in `hunmin_suggestion_key_source` (`acquire` returns borrowed `const uint8_t *key` + `generation`, `release`) and `hunmin_suggestion_ingest_new_with_key_source`; engine handle stores only callback copy/generation/derived digests, never a key pointer/copy, uses leases transiently only in `load` digest check/provider map build/`prepare_layout`, never in `round`/`commit`/provider callbacks/`live_key`, and internal `suggestion_state` stores no key pointer (digests passed in). C session implements the source with its rwlock/generation and lock order; reset/disable unbind → retire key → delete/keep. The raw-key `hunmin_suggestion_ingest_new` is marked test/standalone only. Android replaces `keyForIngest()` and JNI `h->key` copy with flag-gated `SuggestionKeyVault` (synchronized key byte array + generation; acquire returns transient lease bytes, release zeroizes/unlocks) and a JNI key-source adapter holding only vault global ref/JavaVM/transient buffer; `nativeSuggestionIngestOpen(dir, model, vault)` takes no byte array, thread-local JNIEnv is set around wrappers, no persistent key bytes in handle. Tests cover lease/generation/zeroize/balanced calls/reset race. |
| **FE25-REVIEW-PENDING-ATTACH (must-fix)** — keyless attach_layer must register detach hook immediately or layer free leaves dangling pointer | `FE25-INGEST-KEY-LIFECYCLE` (startup) and `FE25-INGEST-PROVIDER` (lifecycle) require pending/unbound `attach_layer` to immediately call `hm_cand_set_provider_detach(l, on_layer_detach, st)` without setting the provider; layer reset/free invokes the hook and removes the pending entry; sync/first model commit installs provider only on still-live entries; `detach_layer` clears both provider and detach hook; `free` clears both on every attached/pending layer. Tests attach-before-sync then layer reset/free leaves no dangling pointer. |
| **FE25-REVIEW-ANDROID-V (must-fix)** — `v==1` validation conflicts with JNI zero-filled records/toIngestFields omitting v | `FE25-INGEST-SINK` "Android JNI valid-round mapping" pins that `nativeSuggestionIngestRound` sets `r->v = 1` after `memset` for every record (Kotlin `SuggestionRecord` defaults/validates `v=1`, mapping rejects others; future field additions keep this assignment in sync), adds C valid-round test with Android-shaped `v=1` record accepted and `v=0`/`v=2` rejected (`1`), plus Android unit/instrumentation test that mapped round reaches JNI with `v=1` accepted. |
| **FE25-REVIEW-RESULT-CODES (must-fix)** — public ingest return codes vs sink 0/1/-1/2 ambiguous; load documents 1=newer schema | `FE25-INGEST-SINK` defines one `hunmin_suggestion_ingest_result` enum for all public calls, sink callbacks and Kotlin: `OK=0`, `DROP=1` (permanent invalid round only), `RETRY=-1`, `DISABLED_NEWER=2`. Explicit per-function mapping: `load` returns `2` (not `1`) on newer schema (header/tests updated), `round` returns `0/1/2/-1`, `commit`/`flush`/`begin`/`finish`/`flush_state` return `0/-1/2` (never 1); internal state `NEWER_SCHEMA=1` is translated to public `2` in `suggestion_ingest.c`; Kotlin/JNI pass these ints unchanged. |
| **FE25-REVIEW-TEST-LINKAGE (must-fix)** — state selfcheck cannot link live-key/flush tests; hook test lacks engine sink/libhunmin | `FE25-INGEST-VERIFY` pins target split/CMake: `suggestion-state-test` stays state-table only (`suggestion_state.c`+crypto) and handle/queue/flush tests move to flagged `suggestion-ingest-test` (links flagged `hunmin`, adds `suggestion_model.c`, tests key source/v=1/result enum/flush/etc.); `suggestion-hook-test` stays built in default config with custom sink, while `if(HUNMIN_SUGGESTION_RECORD)` adds `suggestion_engine_sink.c` + `suggestion_model.c` to its sources, links flagged `hunmin`, and defines `HUNMIN_SUGGESTION_ENGINE_TEST=1` gating engine-sink/hook lifecycle cases. |
| **FE25-REVIEW-DERIVE-PRE-MODEL (must-fix)** — derive-on-first-round undefined before first round | `FE25-INGEST-SINK` pins fixed vs derived behavior: fixed model loads state/attaches provider/flushes live keys (creating fresh snapshot with fixed model) before rounds; derived mode has `begin_ingest` as no-op preparation (no state I/O), `load`/`commit`/`flush_state` return `0` no-op without files, queued live keys remain intact, pending attach layers stay public-only, first non-dropped round validates and derives base `mv` to open/load model then applies; all-dropped rounds never open model; first successful finish commit publishes provider/builds maps/installs pending layers off key path; later model change reopens fresh/discards uncommitted old rounds. Tests cover every pre-model case. |
| **FE25-REVIEW-FINISH-DRAINS-KEYS (must-fix)** — `finish_ingest` must drain live keys before commit so one trigger writes one snapshot | `FE25-INGEST-SINK` pins `finish_ingest` drains pending live-key queue into transaction state under `suggestion.lock` before its one commit; `flush_state` is called after ring ingest/walk only for zero accepted rounds and writes at most one snapshot if keys/dirty changed, otherwise no-op; only successful commit discards drained entries, failed commit keeps them in dirty state without double apply, and newer/corrupt dirty discard re-queues drained entries bounded. Tests assert one `state_version` increment/snapshot write per trigger for rounds+keys, keys-only, no-work, and failure/requeue no double count. |
| **Recommendation — privacy opening sentence** | `FE25-INGEST-STATE` opening now says raw **word text** never enters ring/state/provider/reader; ring slots intentionally carry layout/model/session metadata (`lay`/`llay`, `mv`, `s`, etc.), state stores keyed digests only, provider ids/numbers, reader counts/allowlisted aggregates; `FE25-INGEST-PROVIDER` repeats provider boundary. |
| **Recommendation — lock-free queue ordering/diagnostics** | `FE25-INGEST-STATE` pins C11/platform atomics and memory orders for `accepting` (release/acquire), `inflight` (acquire/recheck/release), `claim_seq` relaxed fetch_add, slot state write/ready-release, consumer acquire/empty-release, head/tail acquire/release, watermark CAS acq_rel, `key_dropped` relaxed fetch_add with acquire getter; reset waits `inflight==0` before clearing to avoid racing producers; drop semantics/watermark preserved; added `hunmin_suggestion_ingest_dropped_keys` diagnostic getter; tests include stress. |
| **Recommendation — header probe/body-corrupt** | `FE25-INGEST-SINK` begin/flush ordering and `FE25-INGEST-STATE` snapshots pin header-only probe (256 bytes; no body trust) as reload hint, full body CRC/reserved validation only during actual load; dirty retry verifies current snapshot body CRC first, and corrupt body discards dirty/requeues keys then applies normal corrupt roll-forward/fresh rules; loaded version/dirty compare re-applied after actual load; tests for header-valid/body-corrupt current, both corrupt, dirty retry with corrupt body. |
| **Recommendation — key-mismatch ring deletion inside open transaction** | `FE25-INGEST-STATE` pins state load on key mismatch deletes only both state snapshots, never `suggestion-ring`; writer open path/reset owns stale ring deletion/replacement before any transaction, so an open ring file is never unlinked under its handle; tests key-mismatch state discard + writer open fresh ring. |
| **Recommendation — exact Android JNI names** | `FE25-INGEST-FRONTEND-CONTRACT` lists exact wrappers: `nativeSuggestionIngestOpen(dir, model, vault)`, `nativeSuggestionIngestLoad/Round/Commit/ConsumedSeq/Free`, `nativeSuggestionIngestAttachLayer/DetachLayer`, `nativeSuggestionIngestPrepareLayout(handle, layout)`, `nativeSuggestionIngestLiveKey(handle, layout, keyCode)`, `nativeSuggestionIngestFlushState(handle, nowWallMs)`; `SuggestionRecordIntegration` exposes `ingestHandle(): Long`, `prepareLayout`, `liveKey`, `attachLayer`, `detachLayer`, plus `flush(eventUs)`; `SuggestionIngestResult` shared values. |
| **Recommendation — automatic_rollback 0/1 validation** | `FE25-INGEST-STATE` config contract validates `automatic_rollback` is exactly `0` or `1` (reject 2/-1 and any other int with -1/no change) plus existing range checks; tests cover invalid values unchanged. |
| **Recommendation — flagged-build opt-out scan definition** | `FE25-INGEST-VERIFY` defines default-build marker scan and flagged-build scan separately: default binaries/classes/APK contain none of the updated marker list (`HUNMIN_SUGGESTION_RECORD`, `suggestion-key`, `suggestion-ring`, `HUNSUG01`, `hunmin_suggestion_ingest`, `SuggestionIngestJni`, `SuggestionKeyVault`, `SuggestionModel`); candidate data assets are public/attribution-bearing when a committed artifact exists and are not forbidden; flagged build allows markers but asserts no personal data files/keys/rings/state snapshots staged/embedded, only ABI-listed suggestion symbols (`abi-suggestion`), default classes still clean; runtime OFF/secure no-file tests remain. |
| **Unresolved maintainer rulings** | Unchanged in `FE25-INGEST-RULINGS`: #308 show/select policy, calibration/key-recency formulas and automatic-rollback thresholds (defaults OFF/identity), device `[device]`, frontend wiring #461–#463; the AI Hub part of B11 was resolved by the 2026-12-21 ruling (`docs/DESIGN-CANDIDATE-MODEL.md` §4.1). |

## Issue #464 candidate-offer live evaluation and tuning loop

Status: **design proposal for #464, revision 5 (2026-12-21, after
re-validation of 07daca5; revision 2/3/4 responses below remain history);
implemented 2026-12-21 — see `docs/IMPLEMENTATION-464.md` and the
implementation-status subsection at the end of this section; refs #456, #461,
#462, #463, #468; no requirement text or ruling is changed here.** FE24 is the shared candidate
model (`docs/DESIGN-CANDIDATE-MODEL.md`); FE25 is the shared suggestion record
and reader (`docs/SPEC-FRONTEND.md#§FE25`, this document §1–§5, §467,
FE25-INGEST); FE11 is the frontend ownership requirement (amended 2026-12-24,
issue #490). Figures marked *measured* are
this-PC results from the commands named beside them (Python 3.13.14,
2026-12-21), not device figures; reader/meta/proposal figures are for the
pre-extension tool baseline and must be re-measured after implementation. The AI Hub part of the licence/AI-Hub provenance gate called B11 in
`docs/DESIGN-CANDIDATE-MODEL.md` §4.1 is resolved by the maintainer ruling of
2026-12-21: derived candidate data may be distributed with source attribution,
while raw originals must not be redistributed. This design task committed no bulk corpus, public held-out text or candidate
artifact; the derived artifact is committed separately under
`libhunmin/data/candidate/` (`docs/IMPLEMENTATION-456.md`) with source
attribution/terms in its `LICENSE.md`/`meta.json`. `tools/suggestion-record.py`
remains the one reader/report home.

### EVAL-PREMISE

**What exists.** Schema v1, schema-2 ring (1024 slots, 1 MiB, legacy schema-1
read), C/Kotlin writers, engine state/ingest sink/provider and the TSF (#461),
fcitx5/IBus (#462) and Android (#463) producers are merged. Android binds the
shared ingest sink (15 s timer/boundary ingest); TSF and Linux are producer-only
in the pre-wiring tree, and this paragraph and the capture matrix below are
historical until the 2026-12-22 frontend wiring note above (all three production
frontends now bind/sync, attach the candidate layer, prepare layouts and queue
live keys; `mv` is written as the base model). Before that wiring note no merged
frontend called provider attach, `prepare_layout` or `live_key`, so no provider
overlay, personal key-recency bits or calibration were active in those
producers; the earlier bound Android sink consumed records into state snapshots
while candidates remained on the public base. Merged producers write the raw
`hunmin_buffered_preedit_candidate_model_version` string into `mv` (TSF
`candidates.cpp`, Linux `candidate_frontend.c`, Android `SuggestionMapping.kt`),
not the base version; only ingest/writer normalisation paths call the base
helpers (`hunmin_suggestion_base_model_version` / Kotlin
`SuggestionModel.baseModelVersion`), so a record `mv` may carry a provider
suffix or `/none`. There is no
public state-version accessor: the state header holds `state_version`, but the
only exported identity is the snapshot file itself (`state_sha256` digest). In
a bound frontend, ingest advances `ingest_seq`, zeroes processed slots, and the
reader ignores `seq <= ingest_seq`, so a ring read after stop contains only the
unconsumed interval, not the whole session.
`tools/suggestion-record.py` reads a ring and optional key log count-only;
`tools/tsf-candidate-latency.py` parses the strict TSF latency log;
`tools/touch-geometry.py --offer-ring` joins Android press geometry;
`tools/personal-log-words.py`/`tools/input-cost.py` read the personal key log;
`tools/candidate-eval.py` and `libhunmin/tests/fixtures/candidate/` hold the
held-out comparison profiles.

**Gaps closed here.** The reader lacks feature/candidate/round breakdowns by
kind/cause/position/guard/surface/layout/model version, false offers,
backspaces-saved evidence, net key-log strokes/time, per-dimension latency and
an embedded TSF latency section; public held-out coverage has no
provably reproduced profile yet, only documented R5-2 per-class partial
references and mapped/different-shaped gaps below. The loop is passive: no
supplied prompt text, no upload, no auto-tuning and no verdict in an issue or
document.

### EVAL-ARMS

**Measurement arms (frontend contract, no schema change).** Ring consumption is
the central measurement boundary:

- **`unbound-capture` (evaluation arm):** frontend writer opt-in stays ON while
  the engine ingest sink is left unbound (no ingest/state/provider update); the
  ring retains all finalized rounds to its bounded capacity and the reader can
  see the whole captured slice. Production wiring binds the sink by default
  (#468); the shared C hook (fcitx5/IBus/TSF) supports the explicit bounded
  measurement mode with `HUNMIN_SUGGESTION_INGEST=0` (writer stays enabled,
  engine sink unbound; covered by `suggestion-hook-test` and used by
  `tools/linux-candidate-live.py`). Android still needs its own equivalent
  switch (or detaches the sink before the measured session). This arm is
  required for full-session reports and for any slice that must never be fed to
  ingest. Record `ingest_binding: unbound` and `arm` in the run meta.
- **`bound-ingest` (product arm):** normal ingest applies boundary/15 s
  consumption; a reader snapshot sees only the last unconsumed interval
  (`ingest_binding: bound`, reported as interval-only). A
  full-session bound report requires a concrete frontend measurement export
  (copy the ring under the writer lock at each trigger before ingest); until
  that export exists, bound-arm reports are interval-only and never presented
  as a whole session. No second ring schema is added.

**Records excluded from ingest.** In `unbound-capture`, later-slice rounds are
excluded from ingest by construction: `time_split.records_excluded_from_ingest`
counts shown records (and `rounds_excluded_from_ingest` rounds) in the later
slice when `ingest_binding == unbound`. In `bound-ingest` the field is `null`
with `ingest_controlled: false`; the report cannot verify exclusion from a
bound ring (ingest already consumed earlier work) and must not claim it. An
implementation that consumes a ring after the fact cannot satisfy the
no-training-on-evaluation rule.

**State and arm identity (one run meta per ring/report).** Ring records carry
no state snapshot identity, arm, ingest binding or provider-active flag. The
raw `mv` is whatever the producer wrote (possibly base + `/none` or base +
`/fe25-personal/<schema>`); the report exposes both raw `model_version` and
derived `base_model_version`/`provider_schema` using the same rule as
`hunmin_suggestion_base_model_version` / Kotlin `SuggestionModel.baseModelVersion`
(strip `/none` or `/fe25-personal/<schema>`). That suffix is schema
presentation only, never state identity; the producers' raw-`mv` vs base helper
discrepancy is recorded for the frontend owners. Run-level identity is supplied
out of band in one optional `--run-meta` for the entire invocation: no
run-meta segments and no per-record run schema. Multiple arms, runs or state
snapshots therefore require separate ring copies and separate reports, each
with its own one run meta (or none); a ring mixing arms/states cannot be
described by one run meta. If run meta is absent, `session_count` differs from
`sessions.distinct`, or `provider`/`ingest_binding`/`arm` is `unknown`, the
report sets
`identity_ambiguous: true` and claims no arm/state attribution or ON/OFF
comparison. State identity is the snapshot file digest `state_sha256` (optional
`state_version` is informational only because there is no public accessor and
is never required or inferred). Null digests are defined: `state_sha256: null`
is valid and does **not** by itself set `identity_ambiguous` when
`provider: absent` and `ingest_binding`/`arm` are known (producer-only
TSF/Linux runs, opt-in OFF or no snapshot file present); for `provider:
attached` or any per-state/personalization comparison a non-null
`state_sha256` is required, otherwise `identity_ambiguous: true` and no state
attribution is claimed. `artifact_sha256: null` means no artifact identity was
identified (e.g. failed/missing data); it allows counts but sets
`identity_ambiguous: true` for cross-artifact comparison or weight/prior
proposals and is never fabricated. `inputs[].sha256` is always 64 lowercase hex
for an actual input file. `provider` (`attached`/`absent`/`unknown`) is a
run-meta claim from frontend configuration, never inferred from the ring; for
merged producers it is `absent` until owner wiring lands. Android's
`meta.settings.candidate_arm` exists only in `ui.trace` and is not a
`trace_schema.META_FIELDS` entry; `input-cost.py` does not group arms today, so
a pair of ON/OFF arms is two separate bounded runs/rings/reports labelled by
their run metas (arm from an explicit future `ui.trace` join too), never
inferred from a key log; without a label `arm: unknown`.

### EVAL-READER-REPORT

**One tool.** Extend `tools/suggestion-record.py` (bump `TOOL_VERSION`; keep
every existing report key shape, including existing `_quantiles` fields
`count,min,p50,p90,p99,max`; keep helpers imported by `tools/touch-geometry.py`):

```sh
python3 tools/suggestion-record.py --ring <path> \
    [--key-log <personal-key.jsonl>]... \
    [--tsf-latency-log <tsf-candidate-lat.log>]... \
    [--run-meta <run-meta.json>] [--eval-result <candidate-eval-summary.json>]... \
    [--split-cutoff-wt <uint64-ms>] \
    [--json] [--out <report-dir>] [--proposals-out <proposals.json>] [--selfcheck]
```

`--out` writes `report.json` and tool-written `meta.json`; inputs are never
modified. The issue's "offer" is a shown suggestion round/candidate
(`rounds_shown`, `candidates.shown`). `--run-meta` is one optional file for
this invocation (mixed runs use separate rings/reports); the other optional
inputs may repeat. Human-readable stdout and `--json` output obey the same
no-text allowlist.

**Definitions (counts only).** A decided round is `selected + dismissed +
retyped`, `selected = kept + backspace-undone` (§1.2, current reader);
`mode-switched`, `unknown`, `ambiguous` and `pending` are reported separately.

- `accepted_share = selected / decided`;
  `accepted_precision = kept / selected`.
- `false_offers = {count: dismissed + retyped, denominator: decided, value}`;
  `accepted_wrong = backspace-undone / selected`; `kept_share = kept / decided`.
- Add `rounds.backspace_undone`, `rounds.false_offers`,
  `backspaces_saved_lower_bound` (sum of `ed` over `kept` typo rounds, `ed`
  1–2; `ed=255` counted `ed_unknown`), keeping every existing field meaning.

**Round and candidate statistics.** Add `round_stats` keyed by `offer_kind`
(`ok`), `error_cause` (`cause`), `first_error_unit` (`eu`),
`first_error_index` (`ei`), `first_error_place` (`ep`), `guard` (`gm` as
`"0"`..`"3"`), `surface` (`sf`), `layout` (`lay`), `latin_layout` (`llay`, with
an explicit `"absent"` bucket when omitted), raw `model_version` (`mv`),
derived `base_model_version` and `provider_schema` (using the
`hunmin_suggestion_base_model_version` rule; `provider_schema` is `none` for a
bare or `/none` version, else the `fe25-personal/<schema>` suffix, or
`unparsed` for a nonconforming version), `frontend` (`fe`), `mode`, `edit_ops`
(`ed`). A round is attributed to its
**carrier** (unique record with `sd`, else `rk=0`); each value has the carrier
outcome counts `shown`, `selected`, `kept`, `undone`, `dismissed`, `retyped`,
`mode_switched`, `unknown`, `ambiguous`, `decided`, `mixed_attribute_rounds`,
the ratio objects `accepted_share`, `accepted_precision`, `false_offers`, and
the existing `_quantiles` shape for `latency_us`/`dt_ms`/`sd_ms`. Carrier
counts never represent a dismissed/retyped multi-candidate round as every
candidate's outcome; `mixed_attribute_rounds` flags rounds whose shown members
differ on that dimension.

Add a separate **`candidate_stats`** keyed by the same dimensions plus
`feature_mask` (`fm`) and `guard`; every shown record is attributed
independently: `shown_total`, `completion`/`typo` counts, outcome counts
`kept`, `dismissed`, `retyped`, `backspace-undone`, `not-chosen`,
`mode-switched`, `unknown`, `pending`, plus `not-shown` records in a separate
`not_shown` block (excluded from outcome/decision shares). Keep existing
candidate `by_kind`/`by_cause`/`by_surface`/`by_layout`/`by_version` objects
and add `by_frontend`, `by_guard`, `by_latin_layout`, `by_base_version`,
`by_provider_schema`; existing keys are not removed or renamed.

**Feature and field shapes.** Add `feature_stats` covering every FE25 feature
field: `fm_bits` counts for the six bits (freq, MRU, context, edit cost, key
freq, key recency), `feature_values` for `fq`, `mr`, `cx`, `ec`, `kf`, `kr`
and `sc` as `{count,min,p50,p90,p99,max}` (for `mr`/`kr`/`ec`/`fq`/`cx`/`kf`
counts only records with the bit set, with canonical zeros and `UINT32_MAX`
sentinels tallied under `canonical_zero`/`sentinel`), `kh_present` count,
`ew_stats` (`zero`, nonzero, `_quantiles` and `eu=none` counts), and `ed_stats`
(0/1/2/255 counts). Values are aggregates/quantiles, never per-record dumps.
`lat` quantiles cover the recorded candidate-computation latency field: for
ordinary key-path records this is the synchronous model refresh; for a #339
deferred-publish replacement, `lat` is suggestion→FE25-precommit (worker
compute + worker→owner post + owner staging + FE25 precommit/replacement,
ending at the precommit point; the subsequent infallible
`mixed_commit_publish` and view swap are not included in `lat` and are
measured separately in the publish benchmark). Per-dimension latency uses the
carrier's `lat` and the round's `dt`/`sd`; report deferred `lat` separately
from key-refresh latency and do not label it refresh-only.

**Provisional relative confidence (`confidence_stats`, #308 trial — not a
ruling).** FE25 record schema stays v1: each shown record already carries
per-candidate `sc` (`round_half_away_from_zero(score*1e6)` saturated int32).
The reader derives the same display percentage from each shown round's recorded
`sc` values (`docs/DESIGN-CANDIDATE-MODEL.md` §11.2; exact shared vectors in
`tests/suggestion/confidence-vectors.json`): for rounds with at least two shown
candidates, stable softmax `exp((sc_i - max(sc))/1e6) / sum_j exp((sc_j -
max(sc))/1e6)`, then `round_half_away_from_zero(p_i*100)` clamped 0..100; rounds
with fewer than two shown contribute no percentage. Report and meta add exact
top-level `confidence_stats` with keys `formula` (`relative-shown-softmax-v1`),
`rounds_shown`, `rounds_with_confidence`, `rounds_without_confidence`,
`candidates_scored`, and buckets `candidate_pct` (every shown candidate in a
scored round), `top1_pct` (rank 0 per scored round), `selected_pct` (selected
candidate per selected round) and `by_outcome` (candidate percentages keyed by
the round outcome `kept`/`backspace-undone`/`dismissed`/`retyped`/
`mode-switched`/`unknown`/`ambiguous`). A bucket is `{count}` when empty or
`{count,min,p50,p90,p99,max,mean}` otherwise. Values are count-only aggregates
(no text), relative among shown candidates and explicitly uncalibrated; the
writer-side display formula is carried in `candidate_confidence.h` (C/C++) and
`CandidateConfidence` (Kotlin) with the same vectors pinned in C/Kotlin/Python.

**Coverage, on, duration, run config and digests.** Add report top-level
`coverage` with exact keys `on_counts` (`"1"`..`"8"` shown rounds by `on`),
`duration_ms` (`_quantiles` of each session's `t` span, no absolute
timestamps), `sessions_with_records`, `sessions_missing_started`,
`rounds_shown`, `records_valid`, `records_torn`, `records_stale_ignored`, and
`dropped_overflow`/`dropped_expired`/`dropped_encode`/`dropped_corrupt`/
`dropped_old_schema`. Add report and meta top-level `run_config` with exact keys
`provided`, `run_label`, `setup`, `build` (ASCII build id/hash cap 64),
`artifact_sha256` (64 lowercase hex or `null` when no artifact identity is
available), `state_sha256` (64 lowercase hex or `null` when no snapshot
exists/applies), `state_version` (optional informational
integer or null; no public accessor, never inferred), `layout`, `surface`,
`frontend`, `session_count`, `options` (current set: `candidate_shown_max`,
`candidate_show_exact`, `candidate_min_margin_milli`, `candidate_select_keys`,
`option_source` in `env|registry|settings|ui|default`; see the 2026-12-25 option
vocabulary note below), `switch`
(`on|off|unknown`), `ingest_binding` (`unbound|bound|unknown`), `arm`
(`on|off|unknown`), `provider` (`attached|absent|unknown`). Meta `inputs` is a
list of `{role, index, sha256, bytes}`; file digests are allowed only at those
`inputs[].sha256` (always 64 lowercase hex), `run_config.artifact_sha256` and
`run_config.state_sha256` (64 lowercase hex or `null`), and the legacy meta
input digest alias `meta.input_sha256` (64 lowercase hex, equal to the ring
input file digest; `meta.input_bytes` its byte count), never as record hashes.
**Option vocabulary after #308 (2026-12-25).** `candidate_digit_select` is
removed from the current option vocabulary: new reports/meta/`--run-meta` use
the exact current five-key set `candidate_shown_max`, `candidate_show_exact`,
`candidate_min_margin_milli`, `candidate_select_keys`, `option_source`, where
`candidate_select_keys` is the canonical eight-slot displayed-rank binding list
(`F1,F2,,,,,,` default; grammar, explicit comma-safe validator, explicit
digit/Space printable tokens allowed when configured under ruling B, e.g.
`U+0031,U+0020,,,,,,`, and 103-char / 104-byte cap in
`docs/DESIGN-CANDIDATE-MODEL.md` §2.7) and no digit-selection option exists. The legacy exact six-key set (`candidate_shown_max`,
`candidate_show_exact`, `candidate_min_margin_milli`, `candidate_select_key`,
`candidate_digit_select`, `option_source`) remains a defined
readable/validated shape in current readers and validators for existing reports,
meta, fixtures and `--run-meta`; a legacy input keeps its legacy set on output
and is not reinterpreted as a current binding. It is a reader compatibility
shape only: the engine's legacy cursor option is deprecated internal/test
compatibility per resolved decision 2 with no user-facing row, while the
user-facing mechanism is `candidate_select_keys` (default F1/F2). Mixing current and legacy option
keys, or missing a required key of either set, fails closed; old readers fail
closed on the current set (unknown `candidate_select_keys`/missing
`candidate_digit_select`). `default_run_config`/`normalize_run_meta`/
`check_run_config`/`check_meta`/evidence validation share one shape validator;
partial `--run-meta` input preserves existing merging by shape (decision 4
resolved as A: legacy-only keys -> legacy; presence of `candidate_select_keys`
-> current; common-only -> current; mixed -> reject; missing keys fill from the
selected shape's defaults; existing selfcheck `rm_omitted` remains compatible and
shape tests cover all cases). Ring record v1/v2 slots do not contain options,
no C/Kotlin option writer exists, and the ring schema is unchanged. Run metadata
is produced by the live-stack run-meta producer (`tools/linux-candidate-live.py`;
mapping updated to current `candidate_select_keys`, legacy cursor experiments
emit the legacy set) and validated by the Python schema/reader/proposal tools;
the C/shared codec parses frontend configuration only. Fixture representation is
pinned: `default_run_config()` current shape has `candidate_select_keys: null`,
while a producer-provided defaults path writes `"F1,F2,,,,,,"`; partial run-meta
omitting the key keeps `null`. Proposals handle both shapes,
and the shared schema fixture/selfcheck covers current, legacy (including
`candidate_digit_select` validation in every path), partial shapes including the
existing `rm_omitted` expectation and added legacy-only/current/common-only/mixed
cases (decision 4 A), and explicit digit/Space tokens in current
`candidate_select_keys` (ruling B, e.g. `U+0031,U+0020,,,,,,`). Requirement: `docs/SPEC-FRONTEND.md` §FE25.


**Key-log join (net strokes/time, backspaces-saved proxy).** Reuse
`tools/trace_schema.py`: call `analyze(records)` for press/release/declined
counts and `event_records(records)` plus the `slots_of` model of
`tools/personal-log-words.py` for slots, not a second parser. Keep the existing
`key_log` keys `provided`, `events`, `presses`, `sessions_seen`, `matched`
(press = real press per `trace_schema.analyze`, with `release_echoes` counted
separately and excluded from presses — the current raw line counter must stop
counting echoes as presses). Add `declined`, `no_consumed`, `release_echoes`,
`missing_started`, `missing_t`, `slots`, `keys`, `deletes`, `lang_keys`,
`keys_per_slot` and `time_to_boundary_ms` quantiles, `backspaces_per_100_keys`,
`matched_rounds` and `matched_rounds_by_outcome`. A slot's time starts at the
slot's first key event `t` (`start=t`, never invented) and ends at the
boundary event `t`; if `meta.started` is missing or a slot's events lack `t`,
timing is omitted and counted in `missing_started`/`missing_t`. `matched`
stays the existing distinct matched-session count; `matched_rounds` is the
count of shown suggestion rounds whose `s` is in that matched-session set, and
`matched_rounds_by_outcome` counts those rounds by the reader's round outcomes
(`selected`, `kept`, `backspace_undone`, `dismissed`, `retyped`,
`mode_switched`, `unknown`, `ambiguous`); no id or session timestamp is
emitted. No word,
commit, preedit, text or per-event value enters report/meta. Arm is
not read from personal-key logs (`candidate_arm` is Android `ui.trace`-only and
`input-cost.py` does not group arms today); arm comes only from `--run-meta`
or a future explicit `ui.trace` join, else `unknown`. Press geometry/pass joins
stay in `tools/touch-geometry.py --offer-ring` and `tools/input-cost.py`.

**TSF latency log.** `--tsf-latency-log` imports `tools/tsf-candidate-latency.py`
and embeds each log's parser output **verbatim** under `tsf_latency.logs[]`
(including `tool_version`, `source`, `handled`, `ignored_lines`, `capped`,
`modes.{native,interim}.{handled,shown,not_shown,reasons,attributed.{shown,not_shown}.{handled,<metric quantiles>}}`).
Do not respecify its shape. Multi-log order is CLI order; `tsf_latency.aggregate`
merges counts only (`handled`, `ignored_lines`, `capped` = any log capped,
per-mode handled/shown/not_shown/reasons) and carries no merged quantiles
(quantiles stay per log, because the parser exposes only per-log quantiles).
It is separate from ring `lat`. Android FE25 records are the same schema
written by the Kotlin writer and read by the same command; Android press/arm
joins stay in the existing Android tools. No raw TSF or key-log lines are
carried.

**Schema, session, reset and opt-in.** Keep schema-2/legacy reads, newer-schema
refusal without modification, both-header recovery, `ki` matching and all drop
counters. Stale `seq <= ingest_seq` records are ignored (consumed in a bound
ring); a foreign-`ki` slot cannot be distinguished from corruption and counts
`torn`. Round identity is pinned to contiguous `seq` runs that start at `rk=0`
and match `(s, sid, on)` with consecutive members; `(s, wt, t)` is used only
for session ordering/joining, never as an exact unique key. Same-second
sessions and reused `sid` are separated by contiguous runs/rk reset (existing
selfcheck); overlapping `(s, sid)` runs stay separate. Add
`sessions.distinct` (no ids); do not add `key_ids_seen` (the reader validates
one header key_id per ring, so the count is at most 1). Reset deletes key/ring/
snapshots and returns fresh seq 1; no old-epoch record survives in a fresh ring
and there is no old-epoch ignore rule. A missing path, zero-byte or wrong-size
ring exits nonzero with a clear message and writes no report (this is the
opt-in-OFF state: no ring file exists). A valid schema-2/1 ring whose header
has `write_seq=0` and zero valid records exits 0 and emits a zero-count report.
Default-build marker scans are unchanged.

**Privacy and exact allowlists.** Distinguish record-derived hashes from file
digests: forbid every record hash/token/key id (`sh`, `th`, `ph`, `fh`, `kh`
32-hex, `ki`/key id 16-hex), words/text, raw session ids, paths, key bytes and
raw log lines; permit only explicitly named tool input file digests
(`meta.input_sha256` legacy ring digest, `inputs[].sha256`,
`run_config.artifact_sha256`/`run_config.state_sha256` 64-hex or `null` as
defined above; `meta.input_bytes` is its integer byte count) with the exact
keys defined above; no other 64-hex digest is allowed. Replace the permissive
`_forbidden_scan` fallback regex with exact top-level and nested key sets in
`tools/suggestion_schema.py`. Note the merged `REPORT_KEYS` is stale relative to
the emitted report: it lists `latency_ms` while the reader emits `latency_us`,
and it omits `time_split` and `key_log`; implementation replaces it with the
exact set of emitted keys (`schema, tool_version, records, rounds, outcomes,
candidates, overflow, expired, torn, dropped_encode, dropped_corrupt,
dropped_old_schema, accepted_share, accepted_precision, latency_us, dt_ms,
sd_ms, by_version, by_surface, by_layout, by_kind, by_cause, time_split,
key_log`) plus (`by_frontend, by_guard, by_latin_layout, by_base_version,
by_provider_schema, round_stats, candidate_stats, feature_stats, ew_stats,
ed_stats, confidence_stats, false_offers, backspaces_saved_lower_bound, sessions,
tsf_latency, coverage, run_config, ingest_binding, ingest_controlled,
identity_ambiguous`);
stale `latency_ms` is not emitted and is removed from the allowlist.
`META_KEYS` is the existing `make_meta` set (`schema, tool_version, sources,
input_sha256, input_bytes, schema_in, records, rounds, outcomes, candidates,
overflow, expired, torn, dropped_encode, dropped_corrupt, dropped_old_schema,
accepted_share, accepted_precision, latency_us, dt_ms, sd_ms, by_version,
by_surface, by_layout, by_kind, by_cause, time_split`) plus (`inputs, flags,
split_method, coverage, run_config, ingest_binding, ingest_controlled,
identity_ambiguous, tsf_latency, key_log, confidence_stats`), where `input_sha256`/`input_bytes`
are explicitly retained as the legacy single-ring input digest alias (64-hex /
integer) and `inputs` is the authoritative multi-input list; `PROPOSAL_KEYS`/
`RUN_META_KEYS`/`EVAL_RESULT_KEYS` are the exact key sets listed below. Only documented bucket
maps (`by_*`, `round_stats`/`candidate_stats` value maps) accept constrained
keys: schema enums, numeric strings for `gm`/`ei`/`ed`, `"absent"` for
`latin_layout`, and schema-validated layout/model/run-label schemas, never an
arbitrary `[A-Za-z0-9._:/%+-]` fallback. Scan `report.json`, `meta.json`,
`proposals.json` and stdout/summary output in the selfcheck. `meta.json`
records source, method, exclusions, limits, deterministic `inputs` ordered by
fixed role (`ring`, then `key_log` CLI order, `tsf_latency_log` CLI order,
`eval_result` CLI order, `run_meta`) with role/index/sha256/bytes (no paths),
schema_in, tool/version, flags, counters, `split_method`, `run_config` summary
and `ingest_binding`/`arm` (or `identity_ambiguous`); identical
inputs/flags produce identical bytes.

**Run-meta and evaluation-result inputs.** `--run-meta` is one optional file per
invocation (no segments) and accepts only `RUN_META_KEYS`: `run_label`,
`setup`, `build`, `artifact_sha256`, `state_sha256`, optional `state_version`,
`layout`, `surface`, `frontend`, `session_count`, `options` (the five exact
current option keys above, or the legacy option set defined above), `switch`,
`ingest_binding`, `arm`, `provider`; paths/text are rejected. It supplies the observed option/arm/provider/state identity that
the ring does not carry, and `session_count` is compared with
`sessions.distinct` for `identity_ambiguous`. Omitting `artifact_sha256` or
`state_sha256` (or `state_version`) from run meta normalises to explicit
`null` in `run_config`/meta (never omitted from output and never fabricated);
an explicit `null` value is equivalent to omission. `--eval-result` accepts only
candidate-eval aggregate fields (`profile`, `layout`, `surface`, `ranker`,
`operators`, `guards`, `metrics`, `by_class`, `by_prefix`, `comparison`,
optional `candidate_set_sha256`); a file containing `queries` or any other
field is rejected. `candidate_set_sha256` is used only as an input validation
check for expected profile comparison: it is **never emitted** into
`report.json`, `meta.json`, `proposals.json` or stdout, so the output 64-hex
scan cannot collide with it; only the input file digest appears in
`meta.inputs[].sha256`. Candidate-eval adds a `--summary-out` aggregate-only
file for this input; full `--out` with query rows stays local/out-of-tree and
is never passed here or committed.

**Selfcheck and synthetic fixtures.** Extend existing `--selfcheck` (no new
file): synthesize rings from all 42 cases in `tests/suggestion/vector.json`
covering every `FIELD_ORDER` field present/absent, every feature bit and
canonical zero/sentinel, `ew` 0/nonzero/`eu=none`, `llay` present/absent,
`kh` present/absent, every outcome/cause/unit/position/guard mask 0..3 and
`mixed_attribute_rounds`, plus multi-candidate rounds for `candidate_stats`
and `not-chosen`/`not-shown`. Add cases for schema 2/legacy 1, drop counters,
torn slot, both-header recovery, same-second/colliding sessions, foreign-`ki`
slot, valid zero-record ring vs missing/0-byte/wrong-size ring, reset fresh
seq 1, synthetic key log with release echoes and missing `started`/`t`, and
multiple synthetic TSF latency logs including a capped log, raw vs suffixed
`mv` (base/provider_schema derivation), and `matched_rounds` definitions. Add
cases for `coverage` (`on_counts`, `duration_ms`, counters, missing started),
`run_config` (`build`, `artifact_sha256`, `state_sha256`, options, provider,
session_count), report/meta/proposal allowlist scans (forbidden words/tokens/
session ids/paths/key ids/record hashes; file digests allowed only in
`meta.input_sha256`, `inputs[].sha256` and `run_config.artifact_sha256`/
`state_sha256` (or their `null` values); `candidate_set_sha256` from
`--eval-result` is input-only and never emitted/absent from output),
deterministic multi-input meta order, identity ambiguity (absent run meta,
mismatched session_count, unknown provider/state; null `state_sha256` is
accepted for `provider: absent` and ambiguous for `provider: attached`, run-meta
omission normalising to `null`), proposal no-auto-apply/`insufficient_sample`/
invalid input rejection, time-split explicit cutoff/`records_excluded_from_ingest`,
human-readable stdout no-text scan, and zero-record valid ring report. Assert
exact counts/ratios/quantiles; the existing `suggestion-record-selfcheck` ctest
covers it.

### EVAL-HELDOUT-REPRODUCTION

**Data and evaluation rule.** The committed fixture stays synthetic and
redistributable. Raw source corpora, public held-out lists and training sentences
stay out of tree and are passed by path to `tools/candidate-eval.py`; a derived
candidate artifact may be committed/installed/packaged with source attribution
(maintainer ruling 2026-12-21, `docs/DESIGN-CANDIDATE-MODEL.md` §4.1: raw
originals must not be redistributed). No restricted or personal data is
committed, copied into the fixture or packaged. Public
runs use public inputs only; full `candidate-eval` output (including `queries`
with public words/typed keys) stays local/out-of-tree, is never committed,
pasted into issues or fed to the report tool; only an aggregate summary
(`--summary-out`) may be passed to `--eval-result`. Public runs write
provenance beside the result: input hashes, seed-451/0.2 split identity, layout
hashes, artifact generator/counts, source licences and exclusions; the
maintainer key log/mail is never an input.

**Comparison and tolerance.** `tools/candidate-eval.py --expected <json>`:
all expected files must carry provenance and denominator identity; a profile is
**equality-eligible** only when its expected file pins the source table,
query total and per-class/per-prefix `total`/`suggested` denominators,
`candidate_set_sha256` from an external documented run, and matches accuracy
rows (`top1_acc`/`top3_acc`, overall and `by_class`) within **0.05 percentage
points absolute** after identical denominator and rounding. `compare_expected`
validates `candidate_set_sha256` exactly when present and checks `total`,
`suggested`, per-class `total` and per-prefix `total` whenever the expected
file supplies them, so a different query subset cannot silently pass; an
expected file that lacks source table or denominators is classified
`unverified`, never equality-eligible, and `candidate-fixture-check` validates
this rule rather than requiring a 64-hex hash on every file. **Reproduced**
means all of those identities match within tolerance; **partially reproduced**
means only documented per-class rows are comparable (report deltas, no
equality or candidate-set claim); **not reproduced** means the published
method/profile is absent or different-shaped. Per-profile status is pinned in
fixture data `libhunmin/tests/fixtures/candidate/profile-status.json` (no bulk
data: status `unverified|partial|different-shaped|absent|reproduced`, source
table, expected file, tolerance, partial flag, optional hash/denominator
expectations); the file and its `candidate-fixture-check` assertions were
added with the #464 implementation (`docs/IMPLEMENTATION-464.md`).

**Existing expected-public file and documented sources.** There is no
published Round-5 R5-4 typo class/overall table; R5-4 holds correctly-typed
word rows and named-shape rows only. The committed
`expected-public-r5-key-dubeolsik.json` (overall 0.5441/0.5976 plus class
rows and a hash, no denominators) is therefore an **undocumented, unverified
legacy snapshot**, not a published baseline; it is marked `unverified`
in `profile-status.json` and is not equality-eligible. The documented per-class
references are the R5-2 table (a)/(b) `D0` columns: dubeolsik (b) on-screen
grid substitution 57.73/66.80, transposition 1.47/1.47, rare-key primary
51.62/58.63, rare-key uniform 52.50/59.50, omission 46.13/63.13, doubling
68.47/69.93; sin3-p2-basic (a) neighbour substitution 57.47/67.80,
transposition 0.47/0.47, rare-key primary 59.25/66.50, rare-key uniform
60.75/66.62, omission 48.07/64.13, doubling 68.87/70.20. Neither layout has a
documented overall aggregate or query-set hash, and R5-2 class denominators
differ per class, so both are **partial per-class references** only while
denominators match; no public profile is equality-eligible from committed data
until an external documented run supplies source table, query totals,
denominators and hash from provenance (regenerate/replace the legacy expected
file then).

| profile / ranker | layouts | status and gap |
|---|---|---|
| `baseline-r5-key` + `lexfreq` | dubeolsik, sin3-p2-basic (both partial/unverified) | committed dubeolsik expected-public is `unverified` (undocumented R5-4 attribution, missing denominators); sin3 has no expected overall/hash; both may compare only R5-2 table (a)/(b) D0 per-class rows after denominator identity is recorded. No equality claim from committed data; no published class/overall R5-4 table exists |
| `baseline-r5-replay` | both | candidate set via `hunmin-sim --batch`; replay query/operator profile and expected rows must be pinned before equality; mapped/approximate pending fresh measurement |
| `baseline-r1-r4` + `lexfreq`/`m1`/`d_combined` | both | gap: tool emits 25/50/75 % and 2/4/6-key queries, not empty prefix, whole word, per-length 0–13+ rows, unweighted Round-1 `U_F` vs weighted `U_W`/`W_W`, or M4/M5; only explicitly matched rows are comparable, otherwise partial/fresh measurement |
| `charlm` | both | different-shaped: `word_score(candidate, [])` is called with no sentence context, not the published char n-gram conditioned on sentence prefix; not reproduced until fixed/renamed |
| `hybrid` | both | different-shaped: current formula is `0.5*raw_charlm_logprob + 0.5*log(1+freq)`, not the published 0.5/0.5 softmax mixture; not reproduced until fixed/renamed |
| `m2`, `m3` | both | compatibility aliases map `m2` to the M1 context model and `m3` to the combined logistic score, not the published M2 noisy-channel / M3 17-feature reranker; not reproduced under those names |
| `m4`, `m5` | both | syllable/neural methods are not implemented in the evaluation tool; not reproduced; future fresh measurement required if claimed |
| `live` profile | both | no equality gate; record top-1/top-3, false suggestions, candidate-set hash and costs afresh; transposition, doubling, rare-key, on-screen grid and unified live score are new-shape measurements only |

**Evidence boundary and opt-in gate.** `candidate-fixture-check` (existing
ctest) checks the synthetic fixture, doctor, tool selfcheck and comparison
machinery; it now also checks `profile-status.json`, provenance and
denominator rules — that is the `[ctest]` evidence and it cannot prove a
public corpus reproduction (which needs an external documented run). The opt-in ctest
`candidate-public-reproduction` (`tools/candidate-public-reproduction.py`) is
gated on external path env vars (`HUNMIN_CANDIDATE_HELDOUT`,
`HUNMIN_CANDIDATE_DATA`, `HUNMIN_CANDIDATE_EXPECTED_DUBEOLSIK`,
`HUNMIN_CANDIDATE_EXPECTED_SIN3_P2_BASIC`, `HUNMIN_CANDIDATE_OUT` optional,
`HUNMIN_CANDIDATE_LAYOUT_DATA` optional) that returns 77 (SKIP) when unset
and runs `--expected` on both layouts when set; it is registered and measured
as an instant skip (`docs/IMPLEMENTATION-464.md`). A failed comparison exits
nonzero and writes the failure list. Command shape:

```sh
python3 tools/candidate-eval.py --profile baseline-r5-key --ranker lexfreq \
    --layout dubeolsik --heldout <heldout.jsonl> --data <out-of-tree-candidate> \
    --expected <documented-expected.json> \
    --out <local-result-dir>/eval.json --summary-out <result-dir>/summary.json
```

Run both layouts with recorded layout-data and artifact provenance; no public
profile is equality-eligible from committed data today, and the committed
`expected-public-r5-key-dubeolsik.json` is an unverified legacy snapshot not
used as a pass gate until replaced with provenance. `profile-status.json`,
the `candidate-fixture-check` provenance rules and
`candidate-public-reproduction` were added with the #464 implementation
(`docs/IMPLEMENTATION-464.md`).

### EVAL-LIVE-COLLECTION

**Collection matrix (named host, no supplied prompt text).** Passive natural
use only; no prompt sheet or supplied text. Synthetic-fixture mechanism smoke
is separate and labelled wiring-only. Record the measurement arm
(`unbound-capture` vs `bound-ingest`), effective option values and their source,
`provider`, and state snapshot digest in run meta for every run. Merged
frontends have no provider-attach/live-key wiring: records carry raw `mv`
(possibly base, `/none` or provider-suffixed) and have `fm` key-recency bits
clear; current runs are public-base (`provider: absent`) and personalization
attribution waits on the owner wiring listed in open items.

- **TSF Windows installed flagged build:** build the engine static library with
  `HUNMIN_SUGGESTION_RECORD=ON` and the standalone TSF with
  `-DHUNMIN_SUGGESTION_RECORD=ON` (it fails closed when the linked engine
  archive lacks the suggestion symbols) as a measurement build, never the
  default install payload; stage one combined data directory (`libhunmin/data`
  minus `candidate` plus the out-of-tree public artifact) and set
  `HUNMIN_DATA_DIR`, `HUNMIN_TSF_HANGUL_LAYOUT=sin3-p2-basic` (or the served
  default `sin3-p2`), runtime `HUNMIN_SUGGESTION_ENABLED=1`; latency log
  is the separate bounded ASCII file `<HUNMIN_TSF_LOG_DIR>/tsf-candidate-lat.log`
  (or module dir if unset), enabled only when `HUNMIN_TSF_CANDIDATE_LAT=1`,
  never the existing debug log. Optional key log needs a `HUNMIN_TRACE=ON`
  build and its own `HUNMIN_TRACE_OUT` path; it is a separate switch from the
  suggestion record. Deactivate/close the host so the writer is quiesced
  before copying `%LOCALAPPDATA%\hunmin\suggestion-ring`; report build/data
  hashes, layout, options and source, switch, provider (absent in merged #461)
  and counters. TSF #461 is producer-only (no sink binding, no provider
  attach/live-key calls); state snapshots `suggestion-state-a`/`-b` may exist
  from another frontend, so hash the intended snapshot file for run-meta
  `state_sha256` if identifying frozen state (no public `state_version`
  accessor); when bound, use the unbound-capture arm or label interval-only
  coverage.
- **Android emulator/device:** `hunmin-e2e` AVD (API 35, x86_64) for wiring and
  Samsung SM-F971N (API 37) when available; build with
  `-PhunminSuggestionRecord=1` or `HUNMIN_SUGGESTION_RECORD=1` (writes the ON
  engine under `build-android-suggestion/<abi>` and compiles the
  suggestion-record source set); fixture for wiring only, out-of-tree public
  artifact for real data pushed under `filesDir/hunmin-candidate/candidate/`
  (debug only; release never reads that root; committed candidate data may be
  packaged in a release/debug APK when the artifact with attribution exists, but
  this measurement path sideloads its out-of-tree artifact). Force-stop the
  service (`adb shell am force-stop org.hunmin.ime`)
  before pulling `filesDir/suggestion-ring` via `run-as`/adb; keep
  `e3.trace`/`ui.trace` for `touch-geometry.py --offer-ring` and
  `input-cost.py`; `candidate_arm` exists only in `ui.trace`
  `meta.settings.candidate_arm` (not a personal-key meta field and not grouped
  by `input-cost.py` today), so ON/OFF arms are labelled in run meta or via a
  listed future `ui.trace` join. Report `lat` and separate device
  memory/cold-warm/secure/opt-in/reset measurements `[device]`; emulator and
  phone numbers are named separately. Android binds the sink (state snapshots
  exist under `filesDir/suggestion-state-a`/`-b`; hash the current file for
  run-meta `state_sha256`) but the service does not call attachLayer/
  prepareLayout/liveKey and has no provider attach/live-key wiring, so
  candidates stay on the public base (`provider: absent`, `fm` key bits clear).
  Its normal ring is interval-only after ingest; use the unbound-capture
  measurement mode (frontend requirement) for a whole-session evaluation.
- **fcitx5/IBus real stack:** paired Linux hosts run default/flag builds and
  synthetic-fixture reader checks; real-stack D3 is unavailable there (no
  fcitx5 CLI; IBus D3 fails before keys). A real desktop round needs a host
  with that stack, host named; Linux #462 is producer-only. Ring path
  `$XDG_STATE_HOME/hunmin/suggestion-ring`; key log uses its own
  `HUNMIN_TRACE_OUT`; real-artifact acceptance/latency remain `[person]`.

**Session/ring cadence and overflow policy.** Schema 2 holds 1024 records
(1 MiB). Under the #428/#467 planning assumptions (~95 % suggestion rate,
~5,000 keys/hour — measured on public/design data, not live measured; each run
must report actual rounds/hour and `on`) it holds about 12.9 min at `on=1` and
about 97 s at `on=8` (about 6.5 min / 48.5 s at 2x burst) with no consumer.
Bound a producer-only/unbound session to expected records <= ~800 (about
10 min at `on=1`, about 77 s at `on=8`) or stop sooner for high
`display_max`; recheck the bound from the measured rate. With the shared sink
bound, boundary/15-second timer ingest consumes finalized rounds and only the
unconsumed interval is readable (TSF is boundary-only, no timer). Read after
the writer is quiesced, not from a live ring: the reader takes no
`suggestion.lock`, so a concurrent write can produce torn/partial slots counted
`torn`/ignored; a live read is a snapshot with that race, not a corruption
finding. Report `coverage.dropped_overflow`/`expired`/`encode`/`corrupt`/
`old_schema`, `coverage.on_counts`, `coverage.duration_ms`,
`coverage.sessions_missing_started` and the legacy top-level counters.
Overflow is coverage loss, not a clean sample;
shorten future sessions or reduce shown count rather than sampling (sampling
biases share/precision and adaptation). Records older than 1 h expire;
OFF/secure creates no ring/key/timer.

**Privacy, opt-in, reset.** Default OFF at build and runtime; OFF stops
writing/reading without deleting unless reset is requested. Reset deletes key
first, then ring and both snapshots, increments the session epoch and returns
the engine to the public base; the key log has its own switch/reset and is
never cleared by suggestion reset. Secure fields write nothing and settle
pending rounds per FE25-INGEST. Reports stay local (no upload/export); the
reader prints no text, tokens, record hashes, session ids, paths, key ids or
raw events. `run_config` carries switch, `build`, `artifact_sha256`,
`state_sha256`, options and `option_source`, `provider`, `arm`,
`ingest_binding` and `session_count`; meta `inputs` carries role/index/sha256/
bytes; no account/document identity.

### EVAL-TIME-SPLIT

**Data protocol and procedure.** The existing personal key log remains
reference/evaluation material; it is never training/adaptation input and is
never read by ingest. Training uses public data and new data collected from
now on. New FE25 records are personalization data; evaluation uses a later
`wt` slice separated before any training or adaptation, re-drawn as data
accumulates, and never fed to state ingest, fitting or calibration.

Replace the count-only `time_split` with a `wt`-sorted split at an explicit
`--split-cutoff-wt` or deterministic midpoint (`split_method` in meta; no
absolute timestamps emitted): report earlier/later `rounds_shown`,
selected/kept/undone/dismissed/retyped, share/precision, false offers, per
version/surface/layout/kind/cause counts and latency quantiles, plus
`records_excluded_from_ingest`/`rounds_excluded_from_ingest` as defined in
EVAL-ARMS. A controlled later-input comparison uses **separate rings and
reports, one run meta each** (no run-meta segments): run A is `bound-ingest`
(earlier slice builds a state snapshot whose file digest is recorded as
`state_sha256` in run B's meta); run B is a separate `unbound-capture` run
with that frozen state loaded (only if provider wiring exists; otherwise mark
`provider: absent` and claim no personalization effect) and one run meta
(`ingest_binding: unbound`, `state_sha256`, `session_count`, `arm`, `provider`).
Run B's ring may be split by `wt` into earlier/later evaluation slices; both
are un-ingested and the later slice is never ingested by construction. Never
combine run A's bound ring and run B's unbound ring in one report or meta. If
a frontend export/dump-before-ingest path exists instead, its copy must be
marked `ingest_controlled`. Otherwise label the result observational, set
`ingest_controlled: false`, and name confounds; a bound ring cannot claim
later-slice exclusion. Compare per separate run/model/state identity (state
identity only from run meta `state_sha256`, never inferred from raw or derived
`mv`) against OFF, the previous version and the majority baseline on accepted
precision, show rate, share shown that would have been right, dismissal/undo
cost, wrong-mode recall, correction cost and net time to final text. Report a
regression with slice and denominators; rollback stays configurable (automatic
OFF until ruled). No improvement claim before the later slice exists.

### EVAL-TUNING-PROPOSALS

**Proposal output, never auto-apply.** With `--proposals-out <path>` the same
tool writes `proposals.json` from report counts, any `--run-meta` config and
any `--eval-result` aggregate summaries; it never edits `ranking.json`,
`error-*.json`, engine options or frontend settings. `proposals.json` uses the
exact `PROPOSAL_KEYS` allowlist (`schema`, `tool_version`, `source`, `inputs`,
`proposals`) and is scanned like report/meta; each entry carries `target_kind`
(`show_policy`, `guard`, `ranking_weight`, `error_cost`, `error_prior`,
`calibration_formula`, `key_recency_formula`, `rollback_threshold`,
`frontend_surface`), `target` (named file/option, no path), `current_value`,
`proposed_value` or `direction`, `evidence` (exact keys: `counts`,
`denominators`, `slice`, `surface`, `layout`, `kind`, `cause`, `position`,
`guard`, `model_version`, `base_model_version`, `provider_schema`,
`run_label`, `run_config`, `coverage`), `sample_size`, `meets_min_sample`,
`expected_effect_metric`, `required_ruling`, `owner_task` and
`auto_applied: false`. A minimum cell sample (proposal:
>= 200 decided rounds and >= 50 selected; a named threshold, not a ruling)
gates proposals; below it the entry is `insufficient_sample`. Missing
observation inputs yield `insufficient_evidence` for that target, never an
invented proposal. No confidence or significance claim is invented.

**What maps to what.**

- **Show policy (#308):** `candidate_shown_max`, `candidate_show_exact`,
  `candidate_min_margin_milli` and selecting key/UI use per-kind/cause/
  position/guard precision, false offers, undo share and latency; shown-count
  or option proposals require observed settings/arms from `--run-meta` (or an
  explicit `ui.trace` arm join), otherwise `insufficient_evidence`. Defaults
  stay provisional (one shown, exact hidden, margin 0, tap only) until ruled.
- **Guards:** distance-0-first (on) and suppress-when-valid (off) use
  completion/typo kept/dismissed/retyped and `gm` counts; a change needs fresh
  held-out and live measurement.
- **Weights and error costs/priors:** `ranking.json` per
  `(surface, layout, kind)` and `error-<surface>-<layout>.json` costs/priors
  are proposed from public training-split calibration and held-out comparison
  (`--eval-result` aggregate) first; live aggregate cause/feature counts (`fm`,
  `ec`, `sc`) may support a bounded direction proposal, but an evaluation
  slice is never training input. Priors default 1.0; `live:false` rows stay
  evaluation-only; new shapes need fresh measurement.
- **Calibration/key-recency:** default OFF/identity until measured and ruled
  (`calibration` NULL = score scale 1.0/margin offset 0.0; `key_recency` NULL =
  multiplier 1.0; physical token mapping is defined in FE25-INGEST-PROVIDER,
  on-screen keycap mapping deferred). Their formula adoption and implementation
  location remain open (owner/maintainer ruling), not a prerequisite assumed
  in `suggestion_ingest.c`; the report only carries aggregate outcome/feature
  evidence and a `formula_status: "open"` note. Proposals need sufficient
  per-surface/kind/cause outcomes and live key-recent evidence (`fm`); merged
  frontends have no provider attach/live-key wiring, so `fm` key-recent evidence
  is absent and these targets stay `insufficient_evidence` until owner wiring.
- **Automatic rollback:** default OFF (50-round window, minimum-selected,
  precision/undo limits); propose thresholds only after later-slice
  measurements; enabling/changing them is a maintainer ruling.
- **Frontend surfaces:** presentation/placement evidence is reported for
  #461–#463/#429 owners; the report changes no frontend/config.

**Who rules.** #308 remains show/select policy; source attribution/terms for
any candidate artifact follow the maintainer ruling of 2026-12-21
(`docs/DESIGN-CANDIDATE-MODEL.md` §4.1), and packaging/subset choices remain
maintainer/owner decisions; calibration/key-recency formula adoption
and automatic rollback thresholds are maintainer rulings
(FE25-INGEST-RULINGS). Implementation owners: #456 core/weights/provider
adapter where applicable, #461 TSF, #462 Linux, #463 Android, #468 shared
sink/provider contracts (provider attach/live-key/prepare wiring is open on
all frontends; merged producers write raw `mv` and only ingest/writer
normalisation paths convert it, recorded for owners); #464 measures and
proposes. No verdict is written in an
issue or design document.

### EVAL-COST

**Measured on this PC (2026-12-21; not device figures).** The first rows are
pre-extension baseline functions; the post-extension rows below them were
re-measured after the #464 implementation (`docs/IMPLEMENTATION-464.md`).

| measurement | result | method/provenance |
|---|---|---|
| schema-2 ring, 1024 mixed records (1,048,832 bytes) | analyze 61.3 ms, meta 0.5 ms | current `suggestion-record.py` functions on a synthetic ring |
| key-log join, 10,000 lines | 20.6 ms | current raw line counter; ring+keylog+meta ~99.9 ms |
| selfchecks (medians of 3, pre-extension) | suggestion-record 102.6 ms, candidate-eval 94.2 ms, tsf-candidate-latency 74.8 ms, touch-geometry 117.0 ms | subprocess timing |
| extended reader/meta/proposals (post-extension + re-validation fixes, 2026-12-21) | schema-2 ring 1024 mixed records: analyze 89.4 ms, meta 1.6 ms, proposals 0.8 ms; key-log join 10,000 lines 122.3 ms | Python 3.13.14, `tools/suggestion-record.py` functions over a synthetic ring / synthetic key log |
| extended selfchecks (medians of 3, post-extension + re-validation fixes, 2026-12-21) | suggestion-record 352.1 ms, candidate-eval 120.1 ms, tsf-candidate-latency 75.6 ms, touch-geometry 120.5 ms, candidate-fixture-check 414.8 ms | subprocess timing on this PC |
| engine refresh, warm (default unoptimized build, llvm-mingw) | sin3-p2-basic p50 74 / p90 135 / p95 159 / p99 271 µs, max 1.06 ms (n=2,561); dubeolsik p50 80 / p90 148 / p95 174 / p99 281 µs, max 1.09 ms (n=2,556) | `candidate_refresh` via ctypes, 400 held-out public words/layout, 86,942-word out-of-tree public artifact (14,062,198 bytes; built from public train sentences; not committed) |
| first key/load | first key per fresh layer p50 35–40 µs, p95 43–48 µs; first artifact load max 32.4 ms (sin3; dubeolsik 5.1 ms after the shared lexicon was warm) | fresh layer per word, n=400; load motivates prepare off key path |
| state snapshot write+fsync (265,616 bytes) | p50 0.82 ms, p90 0.99 ms, max 1.95 ms (n=15) | local write+fsync only; apply/ring walk/provider publish excluded |

Device targets remain `[device]` pending: warm p95 <= 2 ms, no key > 5 ms, cold
<= 10 ms with prepare off key path, RSS delta/peak and artifact size on the
named emulator/phone (`docs/DESIGN-CANDIDATE-MODEL.md` §7.1). TSF
installed-build total/handler/drain/refresh/record latency is `[person]`
pending the latency log; ring `lat` is model refresh for ordinary key-path
records and suggestion→precommit for deferred-publish replacement records (the
infallible commit/view swap after precommit is excluded and measured
separately). Ingest overhead
(`ingest_us`: ring walk + state apply + one snapshot write + provider publish
+ drained keys) is not yet a record field; measure it by the C sink/hook
benchmark and frontend path against the key-latency budget before any
FE25-ready claim; no number asserted here. Ring append is one fixed 1 KiB slot
write; the reader scans a bounded 1024-slot image and streams key logs; the
report adds no key-path work.

### EVAL-VERIFY

- **Reader/report selfcheck `[ctest]`:** extend `suggestion-record.py --selfcheck`
  (existing `suggestion-record-selfcheck`) with the full outcome/cause/
  position/guard/feature/candidate/round matrix, multi-candidate mixed rounds,
  time-split cutoff/`records_excluded_from_ingest`, multi-log TSF, zero-record
  vs missing/0-byte/wrong-size ring, key-log release echoes/missing started/t,
  raw vs suffixed `mv` base/provider derivation, `matched_rounds` counts,
  `coverage`/`run_config` and digest-field allowlists, identity ambiguity,
  proposal no-auto-apply/`insufficient_sample`/invalid input, exact allowlist
  scans of report/meta/proposals/stdout and deterministic multi-input meta; no
  new registration. `candidate-eval` output with `queries` is rejected from
  `--eval-result`. Keep `tsf-candidate-latency.py --selfcheck`,
  `touch-geometry.py --selfcheck` and `suggestion-record-vector` green.
- **Public baseline `[ctest]` + external measurement:** `candidate-fixture-check`
  keeps the synthetic fixture selfcheck/comparison machinery green and checks
  `profile-status.json`, provenance and denominator rules (added with the #464
  implementation); the actual public run is on-demand or opt-in ctest
  `candidate-public-reproduction` gated on external paths and a documented
  expected JSON (registered; returns 77 when unset and measured as an instant
  skip). Without an external documented run the
  public-baseline `[ctest]` verification item cannot be met; it is relabelled
  fixture `[ctest]` + external `engine-measured`/opt-in skip. No public profile
  is equality-eligible from committed data: the existing dubeolsik
  expected-public file is an undocumented unverified legacy snapshot; both
  layouts are partial per-class R5-2 D0 references only until an external
  documented run supplies source table, query totals, denominators and
  provenance hash.
- **First live report:** the reader path over TSF-shaped and Android-shaped
  synthetic rings is asserted in `suggestion-record-selfcheck`; the first real
  TSF report is passive `[person]` installed-build measurement and Android is
  `[device]`. Live figures are not claimed from ctest; no supplied text. The
  synthetic TSF-shaped case is the `[ctest]` path check, not a live report.
- **Budget:** run `tools/ci-time-budget.sh build` before adding any new ctest
  registration (including opt-in skip gate); prefer extending existing
  `suggestion-record-selfcheck` / `candidate-fixture-check` and measure after
  expansion; trim generated cases, not asserted legs.
- **Docs/REQ-MAP on implementation:** update `docs/REQ-MAP.md` FE24/FE25
  implementation and `verified by` cells with added tool functions, report
  keys, profile statuses and existing test ids once implemented; update this
  status only with measured facts; run `tools/docs-lint.py --build-dir <build>`,
  `tools/req-map-check.py`, `tools/wiki-lint.py`, `tools/doctor.py libhunmin/data`
  and `tools/check-suggestion-optout.py`; no requirement text, layout data,
  candidate packaging or verdict changes.
- **Open items:** device/person latency, memory and acceptance figures (TSF
  installed build, Android emulator/phone, real fcitx5/IBus stack); real-stack
  D3 unavailable on paired Linux hosts; #308; the derived candidate artifact is
  committed under `libhunmin/data/candidate/` (`docs/IMPLEMENTATION-456.md`, AI
  Hub part of B11 resolved 2026-12-21, source attribution/terms in its
  `LICENSE.md`/`meta.json`);
  calibration/key-recency formula adoption and rollback thresholds default
  OFF/identity; unbound-capture measurement mode (frontend engine-sink/live-key
  wiring and base `mv` landed in the 2026-12-22 frontend wiring note above); no
  public state-version accessor (state identity via snapshot `state_sha256`
  digest only); `input-cost.py`/arm grouping and record effective options; ingest
  microbench and device secure/opt-in rounds; documented public expected
  tables/denominators/hashes (both dubeolsik legacy snapshot and sin3 partial
  R5-2 D0 only), mapped/different-shaped rows (`charlm`/`hybrid`, `m2`/`m3`
  aliases, `m4`/`m5` absent, Round 1–4 completion rows) until separately
  measured; no training on the evaluation slice.

### Design review response (issue #464; revision 2 after 233a07c validation)

Revision 2 resolves all eight must-fix items and the recommendations; no item
is disputed. Changes are confined to this #464 section and this response; no
code, requirement text or ruling is changed.

| validation item | resolution in this revision |
|---|---|
| **1. Ingest/reader/time-split contradiction and evaluation arm** | Added `EVAL-ARMS`: `unbound-capture` (writer ON, engine sink unbound; frontend requirement for Android and TSF/Linux once bound) vs `bound-ingest` (ring read sees only unconsumed interval; full-session bound report requires an export/dump-before-ingest hook, else interval-only). `records_excluded_from_ingest` defined only for unbound arm (count of later-slice shown records/rounds); bound arm is `null`/`ingest_controlled: false`. Personalization state identity is run-meta only (`run_label`, `ingest_binding`, `arm`, `state_version`/file digest; `mv` is base model only); mixed/unknown sets marked `identity_ambiguous`; paired ON/OFF arms are separate runs or run-meta segments, not inferred from key logs. |
| **2. Feature and candidate-level report coverage** | Added `candidate_stats` (independent per-record attribution incl. `not-chosen`/`not-shown`, mixed counts), `feature_stats` (`fm` bits, `fq/mr/cx/ec/kf/kr/sc` quantiles/canonical zeros/sentinels, `kh_present`), `ew_stats`, `ed_stats`, `llay` `"absent"` bucket, `by_frontend`/`by_guard`/`by_latin_layout`; carrier misattribution limited to `round_stats` with `mixed_attribute_rounds`; existing report keys and `_quantiles` shapes preserved; selfcheck extends all 42 vector fields plus generated optional/feature/llay cases. |
| **3. Held-out reproduction** | Corrected sin3 source to R5-2 table (a) D0 per-class rows, no sin3 overall/hash until external run; sin3 expected file is partial with optional hash; `profile-status.json` pins per-profile status; `compare_expected` validates denominator/query totals; `candidate-eval` full output stays local, aggregate `--summary-out`/`--eval-result` only in report, no personal inputs. `charlm` (no sentence context) and `hybrid` (raw logprob+freq, not softmax mixture) marked different-shaped/not reproduced; m2/m3 aliases and m4/m5 absent retained. Public-baseline `[ctest]` relabelled fixture `[ctest]` + external `engine-measured`, with optional `candidate-public-reproduction` ctest returning 77 when external paths are unset; only dubeolsik R5-key equality claimed. |
| **4. Key-log arm grouping and press semantics** | Removed arm grouping from personal-key logs; `candidate_arm` is Android `ui.trace` only (not `trace_schema.META_FIELDS`) and `input-cost.py` does not group arms, so arm comes only from run meta or a listed future `ui.trace` join. Key-log reader uses `trace_schema.analyze`/`event_records` (release echoes excluded from presses) and `personal-log-words.py` slots; existing `key_log` keys preserved; missing `started`/`t` counted and slot timing omitted; `time_to_boundary` starts at slot first event `t`; no invented time. |
| **5. Report/meta/proposal allowlists and identity rules** | Added exact top-level/nested allowlist sets (`REPORT_KEYS`, `META_KEYS`, `PROPOSAL_KEYS`, `RUN_META_KEYS`, `EVAL_RESULT_KEYS`), removed permissive regex fallback, scan report/meta/proposals/stdout, and define dynamic bucket keys explicitly. Clarified record hashes/tokens/key ids are forbidden while `inputs[].sha256` file digests are permitted in meta; multi-input roles ordered deterministically. Dropped `sessions.key_ids_seen` (valid ring has one header key_id; foreign-`ki` slots count torn). Pinned round identity to contiguous `seq` runs starting at `rk=0` with `(s,sid,on)`, not `(s,wt,t)`; reset produces fresh ring and no old-epoch ignore rule. Added `--run-meta` and `--eval-result` contracts (with candidate-eval `--summary-out`) so observed options/arms and public aggregates have a defined input; eval files containing `queries` are rejected. |
| **6. TSF embedding shape** | `tsf_latency.logs[]` embeds `tools/tsf-candidate-latency.py` parser output verbatim per log (including `modes.*.attributed.{shown,not_shown}.{handled,<metric quantiles>}`); multi-log order is CLI order and `tsf_latency.aggregate` sums counts/reasons and `capped=any` without merged quantiles (quantiles stay per log). |
| **7. State identity and calibration formula prerequisite** | `EVAL-ARMS`/`EVAL-TIME-SPLIT` require run-meta state/arm identity and reject per-round inference; `EVAL-TUNING-PROPOSALS` removes any assumption that calibration/key-recency formulas live in `suggestion_ingest.c`; formula adoption/location and rollback thresholds stay open proposals/rulings, with defaults OFF/identity and report evidence only. |
| **8. Live collection env/staging/empty-ring specifics** | TSF requires engine and TSF both built `HUNMIN_SUGGESTION_RECORD=ON` (fail-closed link), staged combined data dir, separate `tsf-candidate-lat.log`, key log `HUNMIN_TRACE=ON` + `HUNMIN_TRACE_OUT`, quiesce before copy. Android uses `-PhunminSuggestionRecord=1`/`HUNMIN_SUGGESTION_RECORD=1`, debug-only `filesDir/hunmin-candidate/candidate/` staging, `am force-stop org.hunmin.ime` before pull; `candidate_arm` only in `ui.trace`, run-meta option source. Cadence marked as #428/#467 planning assumptions (report actual rate); reader takes no `suggestion.lock`, so live reads can show torn slots and stable reads follow quiesce. Empty/missing ring defined: missing/0-byte/wrong-size nonzero no output; valid zero-record ring exits 0 with zero-count report. |
| **Recommendations** | Profile statuses pinned in fixture data file; opt-in SKIP 77 ctest gate added; record-hash vs file-digest wording clarified; only dubeolsik R5-key equality claimed from committed data; selfcheck adds proposals no-auto-apply/insufficient/forbidden scan, time-split cutoff/excluded-ingest, feature/candidate/mixed stats, multi-log TSF, zero-record/missing ring, missing arm/t, human-readable no-text; real-first-live is `[person]`/`[device]` while synthetic TSF ring is the `[ctest]` path check; measured reader/meta rows labelled pre-extension and re-measurement required after implementation. |

### Design review response (issue #464; revision 3 after c2472b9 re-validation)

Revision 3 resolves the three remaining must-fix defects and the additional
concrete findings; no item is disputed. The revision 2 response above remains
as history, and its claims that dubeolsik R5-key was equality-eligible, that
record `mv` is always the base version, and that paired arms could use
run-meta segments are superseded by this revision. No code, requirement text
or ruling is changed.

| re-validation item | resolution in this revision |
|---|---|
| **Item 1 — mixed-arm / run-meta contradiction** | `EVAL-ARMS` now pins **one optional `--run-meta` per ring/report**, no run-meta segments and no per-record run schema; multiple arms/runs/state snapshots require separate ring copies and separate reports, each with its own one run meta or none. `session_count` in run meta is compared with `sessions.distinct`; absent meta, mismatched count or unknown provider/state sets `identity_ambiguous: true` and claims no arm/state attribution or ON/OFF comparison. `EVAL-TIME-SPLIT` uses separate runs/reports (run A bound builds state; run B separate `unbound-capture` loads frozen state only if provider wiring exists) and never combines a bound and an unbound ring; if provider wiring is absent run B is labelled `provider: absent` with no personalization claim. |
| **Item 2 — dubeolsik provenance overclaim** | Removed the claim that an R5-4 class/overall table or published dubeolsik baseline exists. R5-4 has correctly-typed and named-shape rows only; the committed `expected-public-r5-key-dubeolsik.json` (overall 0.5441/0.5976, class rows, hash, no denominators) is marked `unverified` legacy snapshot and is not equality-eligible. Only R5-2 table (a)/(b) `D0` per-class rows are documented partial references, and both layouts are `partial` only while denominators match; no public profile is equality-eligible from committed data until an external documented run supplies source table, query totals/denominators and provenance hash. `profile-status.json`, `compare_expected` denominator checks, fixture-check provenance rules, opt-in `candidate-public-reproduction` gate and evidence wording all reflect this; the command example uses a documented expected file, not the legacy snapshot as a pass gate. |
| **Item 3 — allowlist homes for coverage/on/duration/digests** | Added exact `coverage` keys (`on_counts` `"1"`..`"8"`, `duration_ms` `_quantiles`, sessions/record/torn/stale/drop counters), `run_config` exact keys in both report and meta (`provided`, `run_label`, `setup`, `build`, `artifact_sha256`, `state_sha256`, `state_version`, `layout`, `surface`, `frontend`, `session_count`, `options` incl. `option_source`, `switch`, `ingest_binding`, `arm`, `provider`), and allowed those keys in `REPORT_KEYS`/`META_KEYS`. Digest allowances are now exact (`inputs[].sha256`, `run_config.artifact_sha256`, `run_config.state_sha256`) while record hashes/tokens/key ids remain banned; `base_model_version`/`provider_schema` buckets were added to report/stats/proposal evidence; live/verify prose names the exact fields; selfcheck covers them. |
| **Merged producers write raw/suffixed `mv`** | `EVAL-PREMISE` and `EVAL-ARMS` now state that merged producers write the raw `hunmin_buffered_preedit_candidate_model_version` string into `mv` (TSF `candidates.cpp`, Linux `candidate_frontend.c` `build_suggestion_inputs`, Android `SuggestionMapping.kt`), and only ingest/writer normalisation paths call `hunmin_suggestion_base_model_version`/Kotlin `SuggestionModel.baseModelVersion`. The report keeps raw `model_version` and adds derived `base_model_version`/`provider_schema` buckets (plus `by_base_version`/`by_provider_schema`); the suffix is presentation schema only, never state identity; the raw-vs-base producer discrepancy is recorded for frontend owners. |
| **No frontend provider attach/live-key wiring and no public state version** | Checked merged code: Android service calls none of `attachLayer`/`prepareLayout`/`liveKey` (only interface/session/JNI wrappers exist), TSF/Linux have no sink binding or provider calls; `hunmin_suggestion_ingest.h` exports no state-version getter (only internal `suggestion_state_state_version`). `EVAL-PREMISE`, live collection, tuning and open items now state no provider overlays/key-recency bits/calibration are active (`provider: absent`, `fm` key bits clear for current runs), personalization attribution waits on owner wiring, and state identity uses the snapshot file digest `state_sha256` (optional `state_version` informational only, never required or inferred). |
| **`matched_rounds` contradiction** | Key-log join now defines `matched` (existing distinct matched key-log session count), `matched_rounds` (shown suggestion rounds whose `s` is in the matched-session set) and `matched_rounds_by_outcome` (those rounds counted by reader outcome: selected/kept/backspace_undone/dismissed/retyped/mode_switched/unknown/ambiguous); `matched_rounds` no longer claims to count sessions. |
| **Recommendations** | Profile statuses pinned in `profile-status.json` including `unverified` for the legacy dubeolsik snapshot; opt-in SKIP 77 ctest gate requires a documented expected file; record-hash vs file-digest wording and exact digest keys clarified; no equality claim from committed data; selfcheck adds coverage/run_config/digest allowlists, raw/suffixed `mv` derivation, `matched_rounds`, identity ambiguity and the prior proposal/time-split/feature/candidate/TSF/ring/key-log/human-readable no-text cases; real-first-live stays `[person]`/`[device]` with synthetic TSF ring as the `[ctest]` path check; measured rows are labelled pre-extension and reader/meta/proposal re-measurement is required after implementation. |

### Design review response (issue #464; revision 4 after a666a32 re-validation)

Revision 4 resolves the remaining must-fix allowlist/digest inconsistency and
the concrete recommendations; no item is disputed. No code, requirement text
or ruling is changed. Revision 2/3 responses remain as history.

| re-validation item | resolution in this revision |
|---|---|
| **Item 3 must-fix — meta digest vs exact digest allowance** | `meta.input_sha256`/`meta.input_bytes` are now explicitly allowed in the digest rule and in `META_KEYS` as the retained legacy single-ring input digest alias (64 lowercase hex ring digest / integer bytes), with `inputs[]` authoritative for multi-input runs; allowed 64-hex locations are exactly `meta.input_sha256`, `inputs[].sha256` (always 64-hex), `run_config.artifact_sha256` and `run_config.state_sha256` (64-hex or `null`), and no other 64-hex digest is allowed. Absent/null values are defined: `artifact_sha256: null` means no artifact identity was identified (counts still emitted, sets `identity_ambiguous` for cross-artifact comparison or weight/prior proposals, never fabricated); `state_sha256: null` means no snapshot exists/applies (valid for `provider: absent` with known `ingest_binding`/`arm`, including snapshot-less TSF/Linux runs, and does **not** by itself set `identity_ambiguous`); for `provider: attached` or per-state/personalization comparison a non-null `state_sha256` is required or `identity_ambiguous: true` and no state attribution is claimed. `run_config` exact key text and `RUN_META_KEYS` allow the same keys. |
| **Recommendation — stale revision-2 status header** | Section status header updated to revision 4 (after re-validation of a666a32), noting revision 2/3 responses remain history. |
| **Recommendation — pending profile-status / fixture-check additions** | `profile-status.json`, its `candidate-fixture-check` provenance/denominator/status assertions, and the `candidate-public-reproduction` registration are now explicitly marked pending implementation (not committed files) in comparison wording, the expected-public paragraph, evidence boundary and verification list; the existing committed `expected-public-r5-key-dubeolsik.json` remains unverified legacy data only. |
| **Recommendation — merged `REPORT_KEYS` differs** | Clarified that merged `tools/suggestion_schema.py` `REPORT_KEYS` is stale against the emitted report: it lists `latency_ms` while the reader emits `latency_us`, and omits `time_split`/`key_log`. The design allowlist is the exact emitted-key set (`latency_us`, `time_split`, `key_log` included) plus new keys; stale `latency_ms` is not emitted and is removed from the allowlist. `META_KEYS` retains the legacy `input_sha256`/`input_bytes` alias explicitly and adds the new exact keys. |
| **Recommendation — does null `state_sha256` avoid `identity_ambiguous`?** | Defined in `EVAL-ARMS` and the digest paragraph: yes for `provider: absent` with known `ingest_binding`/`arm` (null is valid, not ambiguous); no for `provider: attached` or state/personalization comparison (null makes `identity_ambiguous: true` and no state attribution). Unknown `provider`/`arm`/`ingest_binding`, absent run meta or `session_count` mismatch still set `identity_ambiguous: true`. |

### Design review response (issue #464; revision 5 after 07daca5 validation)

Revision 5 resolves the remaining must-fix selfcheck digest-allowance wording
and both clarifying recommendations; no item is disputed. No code, requirement
text or ruling is changed. Revisions 2-4 responses remain as history.

| re-validation item | resolution in this revision |
|---|---|
| **Must-fix — selfcheck digest locations omitted `meta.input_sha256`** | The selfcheck case now states the exact allowed file-digest locations: `meta.input_sha256`, `inputs[].sha256`, and `run_config.artifact_sha256`/`state_sha256` (including explicit `null` values); record hashes/tokens/key ids remain forbidden, and `meta.input_bytes` is the matching integer count. |
| **Recommendation — omitted run-meta digests normalize to null** | `EVAL-READER-REPORT` run-meta input section now states that omitting `artifact_sha256`, `state_sha256` or `state_version` from run meta normalises to explicit `null` in `run_config`/meta (never omitted and never fabricated), and that explicit `null` is equivalent to omission; the provider-absent/attached ambiguity rule applies to the resulting `null`. Selfcheck covers the normalization. |
| **Recommendation — `candidate_set_sha256` input-only collision** | `--eval-result` paragraph now states that `candidate_set_sha256` is accepted only as an input validation field for expected-profile comparison and is never emitted into `report.json`, `meta.json`, `proposals.json` or stdout; only the eval-result input file digest appears in `meta.inputs[].sha256`, so the output 64-hex allowlist/scan cannot collide with it. Selfcheck asserts its absence from all output. |
| **Status header** | Section status updated to revision 5 after re-validation of 07daca5; revision 2/3/4 responses remain history. |


### Implementation status (issue #464; 2026-12-21)

Implemented on branch `task/464-live-eval` (refs #464; no requirement text,
layout data, candidate packaging or ruling changed). Details, deviations and
test results are in `docs/IMPLEMENTATION-464.md`.

- `tools/suggestion-record.py` (`TOOL_VERSION` 2) emits the exact report keys
  and fixes the stale `REPORT_KEYS` allowlist (`latency_ms` removed,
  `latency_us`/`time_split`/`key_log` and the new stats/coverage/run-config
  keys included); adds `round_stats`, `candidate_stats`, `feature_stats`,
  `ew_stats`, `ed_stats`, false offers, backspaces-saved lower bound, key-log
  join through `tools/trace_schema.py`/`tools/personal-log-words.py`, verbatim
  multi-log TSF latency embedding with counts-only aggregate, `--run-meta`,
  `--eval-result`, `--split-cutoff-wt`, `--proposals-out`, strict digest/key
  scans and the synthetic selfcheck matrix.
- `tools/suggestion_schema.py` holds the exact `REPORT_KEYS`/`META_KEYS`/
  `PROPOSAL_KEYS`/`RUN_META_KEYS`/`EVAL_RESULT_KEYS` sets, nested shapes,
  model-version derivation and digest/privacy scans; the permissive fallback
  regex is gone.
- **Provisional #308 trial reader extension (2026-12-21):** `TOOL_VERSION` 3
  adds top-level `confidence_stats` to report/meta (exact `CONFIDENCE_STATS_KEYS`
  shapes validated by `check_report`/`check_meta`) derived from recorded `sc`
  with the shared formula; existing report keys are unchanged and the record
  schema/ring schema stay v1/2. See `docs/IMPLEMENTATION-308.md`.
- `tools/candidate-eval.py` adds `--summary-out`, denominator-exact
  `compare_expected`, equality-eligibility classification and `by_prefix`
  comparison; `tools/candidate-fixture-check.py` checks
  `libhunmin/tests/fixtures/candidate/profile-status.json` and provenance
  rules; `tools/candidate-public-reproduction.py` is registered as the opt-in
  skip-77 ctest (default 0.13 s skip on this PC; no public profile is
  equality-eligible from committed data).
- Pending: the actual public reproduction run with external documented data;
  real TSF/Android/Linux live reports (`[person]`/`[device]`); provider
  wiring, formula adoption and rollback thresholds remain open items.

## Issue #482 extension — Latin-layer rounds (2026-12-21, design revision 5)

This addendum extends the record contract for the FE24/FE25 Latin composing layer described in `docs/DESIGN-AUTOSWITCH-CANDIDATES.md` §6/§13; it does not change v1 records. Latin-layer rounds exist only while autoswitch is ON (maintainer clarification recorded in `docs/SPEC-MODES.md` §ReqMode8); autoswitch OFF keeps existing behavior and writes no Latin-layer rounds.

- **v2 fields:** `cl` candidate language (`hangul`|`latin`; for a mixed-script candidate it is the active composing-layer language, `latin` in the Latin layer, while `ck=mixed` marks the mixed script — no third `cl` value in the approved convention), `co` opposite-language flag (`co == (cl != mode ? 1 : 0)`), `ck` candidate source kind (`lexicon`/`dictionary`/`command`/`compound`/`ending`/`user`/`mixed`/`other`; added and learned entries are `user`; `mixed` is the 2026-12-26 #339 Latin-layer Latin stem + Korean particle candidate), `cf` displayed relative confidence percent (0..100 for `shown=1`, 255 only for `shown=0`/`oc=not-shown`), `cv` confidence formula id (closed known set; initial `relative-shown-softmax-v2`; unknown id fails closed), `mc` mode-switch result (`none`|`hangul`|`latin`|`unknown`; `mc=none` for `oc=pending`). `sc` is the existing score unchanged. Record v2 stays in ring schema 2; readers accept v1/v2 in mixed rings and old readers fail closed on v2.
- **Mixed stem+particle candidates (2026-12-26 #339, maintainer-ruled additive record v2 representation):** a `ck=mixed` record requires `mode=latin`, `cl=latin`, `co=0`, `ok=completion` with `cause=none, eu=none, ei=255, ep=none, ew=0, ed=0`. For `mc`/`oc`: `oc=kept`, `pending`, `not-chosen`, `not-shown`, `dismissed`, `retyped` and `backspace-undone` require `mc=none`; `oc=unknown` allows `mc=none` or `mc=unknown` (never `mc=hangul`/`latin`); `oc=mode-switched` keeps the existing `mc=hangul`/`latin`/`unknown` matrix only for an unrelated mode change before settlement and is never caused by mixed selection (`mc=unknown` is therefore allowed on `oc=unknown` or `oc=mode-switched` only). Inconsistent combinations (`mode=hangul`, `cl=hangul`, `co=1`, `ok=typo`, contradictory metadata, `mc=hangul`/`latin` on any outcome other than the unrelated `oc=mode-switched` matrix case, or `mc=unknown` on an outcome other than `oc=unknown` or `oc=mode-switched`) are rejected fail closed by all C/Kotlin/Python validators, writers and readers. Existing v2 readers without `mixed` reject the unknown `ck` fail closed; the record layout/version and ring are unchanged in the approved additive-v2 option (maintainer ruling 2026-12-26 recorded in `docs/SPEC-FRONTEND.md` §FE24), with the settled decisions and full invariants in `docs/DESIGN-MIXED-STEM-PARTICLE.md` §Settled decisions and verification.
- **Layout fields (`lay`/`llay`):** `lay` keeps its existing contract — Hangul layout id on physical surfaces; on-screen it is the keypad definition id (FE20), never a desktop id and never replaced by a Latin layout in Latin rounds. `llay` is the optional Latin layout id; it is **required when `mode=latin`** (the active Latin layout id, e.g. `us-qwerty`), is not a duplicate of `lay` (on-screen `lay` stays the FE20 keypad definition id), and remains optional for Hangul rounds. Key identity/HMAC `suggestion1:layout` and the key-code namespace continue to use `lay`; `by_layout`/reader groups also record `mode`/`llay` so Latin-round reports are distinguishable. Latin rounds have no personal key-feature fields (`fm` key-frequency/key-recency bits clear, `kh` absent), so the key-code namespace is unchanged.
- **Latin typo metadata:**
  - A Latin completion keeps the existing completion consistency: `ok=completion`, `cause=none`, `eu=none`, `ei=255`, `ep=none`, `ew=0`, `ed=0` (e.g. `opencod`->`opencode`, `/qu`->`/quit`).
  - A Latin correction/typo uses `ok=typo`, `eu=key`, `ei` the 0-based index in the typed key/character sequence (one key per Latin character, including `/`), `ew` the typed whole-word key count (`candidate_typed_key_count`: `helo`=4, `/qiot`=5), `ep` derived as existing, and `ed` the edit count (live radius 1 emits `ed=1`; valid 1–2 or 255 for unknown). Causes use the same closed enum and mapping: adjacency key substitutions -> `physical-neighbour` (physical) / `onscreen-neighbour` (onscreen); adjacent swap -> `transposition-rollover` with `ei` the lower index (e.g. `/qiot`->`/quit`: `ei=2`, `ew=5`, `ep=middle`, `ed=1`); missing intended key -> `omission` with `ei` the insertion position 0..`ew` (e.g. `helo`->`hello`: `ei=3`, `ew=4`, `ep=late`, `ed=1`); extra typed key -> `insertion`; repeated key -> `doubling`; low-frequency layout key -> `rare-key-recall`; unclassifiable -> `unknown` (with `eu=none` if unobserved). `digit-in-word`/`space-in-word`/`eu=syllable` remain the Korean dubeolsik word-split cases and are not emitted for Latin corrections. C, Kotlin and Python writers/readers and the fixture pin the same mapping and consistency rules; the reader report uses the same `by_cause`/`ew_stats`/`ed_stats` dimensions.
- **Hashing/mode:** Latin word hashes use the same NF/HMAC (`NF` leaves Latin bytes unchanged); `th` is the typed Latin word at suggestion, `sh` the candidate, `fh` final observed word. `rk`/`on` are the displayed rank/count; `mc` records Latin<->Hangul switches in both directions, `none` for same-language selection and pending rounds. Latin typed boundaries/chosen words do not enter the Korean M1 context ring.


## FE27 E9/E11 exception fixes (2027-01-01)

**Stale pending rows after process death (E9/E7).** Record schema v1/v2, field
order and ring layout are unchanged. A pending row is owned by the session whose
process wrote it; the shared C session (`frontends/common/suggestion/suggestion.c`)
and the Android writer (`SuggestionRecordWriter`) track the current process's
owned pending seqs in memory. On the first write of a new session/writer, and
when ingest reads the ring, any pending row not in that in-memory set whose
session id `s` differs from the current session id (or whose `wt` predates this
process/session start within the same-second `s` collision) is a dead/previous
session's row: it is settled `unknown` with `dt = UINT64_MAX` (sentinel, no
wall-clock duration is invented), preserving `sd` for a selected-uncommitted
carrier. Pending siblings of a selected carrier in a recovered multi-candidate
round settle `not-chosen` with `dt` equal to the carrier's `sd` so the round
remains ingest-valid; an unselected multi-candidate stale round settles every
pending member `unknown`. Expired rows are left to the existing expiry walk so
`dropped_expired` keeps its documented `wt`/`last_wall_ms` basis. Recovered rows
are final, so a later settle/select from another session is rejected stale and
cannot attribute that editor's final word to them; the stale round no longer
blocks ingest of later rounds. Writer-owned pending rows are untouched.

**Monotonic durations versus wall timestamps (E11).** Record `t`/`dt`/`sd` and
`lat` are durations and use the shared session's monotonic clock only: C
`hunmin_session_now_us` (`CLOCK_MONOTONIC` / Windows QPC) and Android
`TraceSession.nowUs` (`System.nanoTime`). Explicit `suggestion_us`/`event_us`
differences are used everywhere without reading a clock. Wall-clock ms is
reserved for schema timestamps and anchors: `s` (session id), `wt`,
ring-header `last_wall_ms` expiry (monotonicised with `max`), and state
`updated_wall_ms` decay. The Kotlin writer lock wait now measures its deadline
with `System.nanoTime`, so a wall-clock step during contention cannot lengthen or
shorten the timeout; the C lock wait is already monotonic. Regression tests:
`suggestion-ring-test` (`test_stale_pending_startup_reconciliation`,
`test_durations_ignore_wall_clock_jumps`) and
`SuggestionRecordWriterTest` (`stalePendingFromPreviousSessionReconcilesUnknownAndDoesNotBlock`,
`ingestOnlyOpenReconcilesStalePendingWithoutBlocking`,
`crashedSelectionReconcilesMultiRoundIngestValid`,
`wallClockJumpDoesNotDistortDurationsAndLockUsesMonotonicTimeout`).
