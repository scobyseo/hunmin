# DESIGN-BACKSPACE-SNAPSHOT — per-key state snapshot pop for FE18 BackSpace (issue #509)

Status: **design for issue #509, updated 2026-12-26 with maintainer rulings ("권고대로 진행.").** This
is the mechanism home for the shared-layer snapshot stack. Normative behavior is
in `docs/SPEC-FRONTEND.md` §FE18 (2026-12-26 amendment), linked from
`docs/SPEC-FRONTEND.md` §FE24/§FE25 and `docs/SPEC-MODES.md` §ReqMode8; this document
records the mechanism, bounds, interaction rules, tests and the ruled decisions in §8, not
a second home for requirement prose. No runtime code, tests, data, ABI symbol
lists or goldens are changed in this design phase. Implementation record and
measured desktop values: `docs/IMPLEMENTATION-509.md` (Android AVD/SM-S938N
cap measurement remains the environment-bound gate).

Superseded design statements are marked at their clauses in
`docs/DESIGN-CANDIDATE-MODEL.md` §2.4/§7.2/§7.3/§11.1/§11.3/§12,
`docs/DESIGN-FRONTEND.md` §5.2, `docs/DESIGN-AUTOSWITCH-CANDIDATES.md`
§3.1/§4.1/§11, `docs/DESIGN-LINUX-CANDIDATE.md` §2.2/§4.2/§4.3/§7.1/§9/§10,
`docs/DESIGN-TSF-CANDIDATE.md` §3.3/§5.3/§7.2,
`docs/DESIGN-ANDROID-CANDIDATE.md` §2.4/§4 and
`docs/DESIGN-SUGGESTION-RECORD.md` §467.2/validation response table. Their text
and measurements stay as history; current mechanism is this document.
Maintainer ruling 2026-12-26: these older documents remain historical evidence
with their dated superseded pointers (no rewrite; §8.4).

## 1. Scope, oracle and preserved limits

The mechanism lives in the shared composing layer (`hunmin_buffered_preedit`
and its candidate layer), the object TSF, fcitx5, IBus and Android (physical
and on-screen) already call. No adapter owns an undo stack, a deleted-key flag,
a candidate-state copy or a second BackSpace rule (`FE2`, `FE11`, `FE3`).

For a restorable input key `K` the mechanism provides this oracle:

```
state(prefix P, key K, BackSpace) == state(prefix P)
```

for display/preedit, held word, typed word and typed key count, candidate list
(recomputed under the same data and options), pending judgement and per-key
judged display, followed by `Q` behaving as `P Q`. The BackSpace key returns no
commit and is not recorded as a word key.

The limits are fixed by the requirement and `FE5`/`FE18`, and are recorded here
as mechanism constraints:

- **Delivery checkpoints fix the delivered prefix, not the still-held
  composition.** Text moved to the client by a delivery (syllable-unit commit,
  TSF interim `take_word`, `word_cap` half flush, boundary/commit, candidate
  choose, external text), or state moved out by a reset/layout/mode change, is
  outside the layer's replacement span and no snapshot can remove or rewrite
  it. A key that delivers text **and** leaves new in-flight/held composition
  does not become a sticky-abstention checkpoint: the layer synthesizes a
  post-delivery baseline (fixed delivered prefix and its key/judgement frame)
  plus a restorable frame for the still-held new composition (§4.3), so an
  immediate BackSpace pops that new-composition frame without un-delivering or
  resurrecting client text. An empty `take_word()` (nothing moved) is not a
  checkpoint. Delivered-text history before the checkpoint is not restorable.
- **Unrecoverable history is fail-closed for the affected word.** Only loss of
  history that cannot be synthesized or kept — snapshot-bound eviction or an
  allocation failure storing a record/baseline frame — leaves layer-held text
  without a restorable frame. Then a BackSpace falls back to the existing
  deletion path and marks candidate `keys_bad` and layer `keys_unreliable` for
  the rest of that word. A successful snapshot pop, including a synthesized
  post-delivery baseline frame, never sets either flag.
- **Whole-word delete-all is the only cleanup gate.** The existing whole-layer
  empty-word cleanup runs only when the whole composing word is empty,
  including candidate delivered `prefix` (`word_layer_is_empty` with
  `hm_cand_prefix_empty`). A non-empty delivered prefix is never cleared by a
  BackSpace; it stays a fixed prefix for candidates, key count and FE25
  observation.
- **Peek and process agree.** `hunmin_buffered_preedit_peek_key` predicts the
  same consumption answer as `process_key` for both a successful pop and the
  fallback path. TSF's test phase uses this agreement for `VK_BACK` instead of
  testing display emptiness.
- **No new ABI symbol or user option.** Snapshots are internal to the opaque
  layer; the existing append-only API is used. Snapshot caps are internal
  engineering limits.

## 2. Snapshot stack: state, copy and ownership

The layer owns a stack `snap[0..depth)` ordered oldest to newest. Depth counts
only restorable frame records; the generation baseline is the saved state of
the bottom frame when `depth > 0`, or the live state when `depth == 0`. There is
**no extra non-poppable baseline entry counted in depth**: after a delivery
that leaves still-held composition/tail, the bottom synthesized frame's saved
state is the fixed-prefix baseline, so the first BackSpace pops to `depth == 0`
and the next BackSpace declines/passes (for example peek returns `1` then `0`).
Before a non-BackSpace consumed composition key is processed, the layer saves a
record of the current state. A BackSpace pops the newest record whenever
`depth > 0`, **independent of whether any visible preedit/word text is currently
held** (a zero-output or tier key still has a record and is still poppable).
BackSpace never pushes a record.

### 2.1 What one snapshot contains

The record stores persistent **key-composition state**; derived buffers and
append-only byte contents are not duplicated:

| group | fields saved before the key | restore rule |
|---|---|---|
| engine composition | `ic->b` (`hm_buf_t`: `cho`, `jung`, `jong`, `jvar`, `stack[12]`, `index`) and `ic->T` | copy back; rebuild the rendered preedit from `b` without replaying keys |
| held word | `wordlen`, `nstates` only (no syllable-state values copied) | truncate the append-only `word` and `states` arrays to `wordlen`/`nstates`; states before the cut are unchanged within a generation by the append-only invariant below |
| raw/judgement key log | `keylen`, `keys_unreliable` | truncate append-only raw `keys` pairs to `keylen`; restore the flag |
| judgement/display | `judged` (pending boundary output), `judge_run`, `judge_verdict`, `judge_shown`, `judge_epoch` | `judged` is restored independently of display options; display counters are copied only when the snapshot's epoch equals the current epoch; on mismatch restore word/key/engine/candidate state and apply the current option's display-counter reset (see §4.4) |
| candidate word/key state | `cand->nwkeys`, `cand->keys_bad`, `cand->prefix_len`, `cand->prefix_valid` | truncate append-only `wkeys` to `nwkeys`; restore keys_bad/prefix lengths; `prefix` bytes inside the span are immutable while the record lives |

The snapshot record is fixed-size POD: scalar lengths/counters plus `hm_buf_t`,
with no copied string/state array and no `history_lost` field. `history_lost` is
a layer-level monotonic marker (§2.2), not per-record state. The
`word`/`states` byte contents are append-only for a generation; a key never
rewrites bytes before the saved cut, and any operation that can move or rewrite
them takes a checkpoint/clear instead.

Not stored, deliberately:

- **Options/context identity:** layout ids, `commit_policy`, `autoswitch`,
  capability/secure flags, `word_cap`, `judge_timing`/`judge_hold`, candidate
  display/selection options and `candidate_suspend`. They are current state or
  their own gate; layout/mode toggle clears the stack, while option changes use
  the rules in §4.4. A BackSpace restores word/keys under current options.
- **Derived outputs/readings:** `preedit_out`, `commit_out`, `typed_buf`,
  `judged_out`, `latin_out`, `hangul_out`, candidate `entries`, `list_gen`,
  `gen`, margins, confidence and selection target. Readings are rebuilt from
  the restored word/keys; `latin_out`/`hangul_out` only change at a
  boundary/checkpoint which clears or rebinds the stack; candidates are
  invalidated and recomputed by refresh.
- **Context ring and provider/model state:** candidate context words, FE25
  suggestion record ring/model and provider calibration are outside the
  per-key composition state. Context words change only at boundary/choose/
  flush checkpoints (which clear/rebind the stack) or through the explicit
  `candidate_context_clear` call classified in §4.4; FE25/model state is never
  rewound by BackSpace.
- **`candidate_suspend`/`suspended` gate:** a candidate-session gate, not a
  word key state; see §4.4.

### 2.2 Copy, ownership and history-marker invariants

`word`, `wkeys`, raw `keys`, `states` and candidate `prefix` are append-only
within one stack generation. A consumed key appends to them, or a delivery/
boundary checkpoint clears/rebinds the stack. Restoring truncates to saved
lengths; bytes beyond the cut are ignored until overwritten by the next append.
Every operation that moves, shifts, truncates or rewrites those buffers must
clear/rebind the stack before it can be popped: `word_flush_half`, `take_word`,
word-boundary/commit flush, symbol split, candidate choose, reset, layout/mode
toggle, external text, delivery checkpoint, and fallback deletion without a
snapshot. That is the ownership rule: snapshots never point into a mutable
buffer, and the stack array is owned by the layer and freed with it.

Invariants for capacity/history marker (checked by tests and assertions):

- `depth <= effective_max_entries`; `snap` is lazy and its capacity is capped
  at `effective_max_entries` (see §3). Entries beyond `depth` are ignored.
- `history_lost` is a **layer-level** monotonic marker for the current
  generation, never stored in or restored from a snapshot record. It is set
  true only when older history is actually lost (eviction or allocation failure
  storing a record or baseline frame); a pop never clears it. It is reset to
  false only by a clean generation clear/rebind that establishes a complete
  baseline (fresh word/empty state or a synthesized post-delivery baseline with
  all retained layer-held frames represented).
- When `history_lost == false`, every layer-held key/tail frame in the current
  generation has a record, and the bottom record restores the generation
  baseline. When `history_lost == true`, the bottom has layer-held state that no
  record can restore; a BackSpace that reaches `depth == 0` with layer-held
  word/preedit takes the unrecoverable fallback in §4.2, never a claimed exact
  restore.
- A successful pop decrements `depth`; when `depth` reaches `0` with
  `history_lost == false` and no layer-held word/preedit remains, the layer is
  at the clean empty baseline (cleanup runs only if candidate delivered prefix
  is also empty). Clearing/rebinding resets `depth = 0` and sets the marker
  according to whether the new generation baseline is complete; it does not
  free or mutate live text buffers. Storage is reused up to the cap and freed
  with the layer.
- Eviction/pop test: fill past the effective cap, pop to the bottom retained
  record, verify the next BackSpace takes the fallback with `keys_bad`/
  `keys_unreliable` set for the remaining word and no false restore; verify a
  clean clear/rebind resets `history_lost` false.

### 2.3 What is pushed, kept or discarded

- Push before every feed key that is consumed as composition input and can
  alter layer state, including composition keys, tier keys with no visible
  output, symbol keys whose result remains a restorable word, and keys that
  change only `ic->T`/a jamo state. The current state is copied before the key.
- Update/keep the record only if the key did not take a delivery or boundary
  checkpoint. If the key clears the word (boundary, choose, reset, layout/mode
  toggle, external text) or delivers text (non-empty delivery checkpoint), the
  pre-key record is discarded and the post-key state is handled by §4.3 (which
  synthesizes a baseline and restorable still-held frame(s) where needed).
- Do not push for BackSpace or for a declined key (declined is a boundary).
- A push allocation failure sets the layer-level `history_lost` for current
  layer-held text without altering the typed text and without setting an
  abstention flag; only a later BackSpace that cannot pop marks the word
  unreliable.

## 3. Bounds, memory and time

Bounds are internal and independent of `word_cap` (which may be 0) and candidate
caps:

- **Entry cap:** `SNAPSHOT_MAX_ENTRIES = 512` records per layer (provisional,
  measurement-gated by the 2026-12-26 ruling in §8.3).
- **Byte cap:** `SNAPSHOT_MAX_BYTES = 96 KiB` per layer including the array
  allocation/header and any auxiliary fixed storage (provisional,
  measurement-gated as above).
- **Effective limit:** `effective_max_entries = min(SNAPSHOT_MAX_ENTRIES,
  floor((SNAPSHOT_MAX_BYTES - array_header_bytes) / sizeof(snapshot_record)))`.
  The implementation records the exact `sizeof(snapshot_record)`, the derived
  effective limit and a static assertion that a non-zero limit exists. A field
  that pushes `sizeof` past the byte cap lowers the effective entry count
  instead of exceeding the memory cap. The current design estimate is about
  120–160 bytes per record (including the display epoch and pending-judged
  scalar); the measured `sizeof` is recorded before locking constants.
- Entries grow lazily from zero; capacity growth uses
  `new_cap = min(next_pow2(old_cap + 1), effective_max_entries)` (or the
  equivalent exact cap) so capacity never exceeds `effective_max_entries`.
  Allocation size is `new_cap * sizeof(record) + header`, within the byte cap;
  the **realloc transient** (old plus new allocation during growth) is included
  in the memory measurement/acceptance target, not hidden as steady-state
  memory. An idle or short word holds only used records (a typical 6-key word
  is under 1 KiB). Storage is reused within a layer and freed on reset/free.
- **Measurement target hosts:** exact `sizeof`, effective limit, capacity
  growth/realloc peak, push/pop timing and high-water memory are measured on a
  desktop host, the named Android AVD and the SM-S938N phone before locking
  `512` entries / `96 KiB` (or changing them); each host and measured value is
  recorded in the implementation record. Until then both caps remain
  provisional.
- **Eviction:** at the effective limit the oldest records are evicted, the
  newest `effective_max_entries` remain poppable, and `history_lost` is set
  for any layer-held state below the bottom retained record. A BackSpace past
  the retained history uses the fail-closed fallback in §4.2; it never
  pretends an evicted state was restored.
- **Zero-output keys** (tier keys and similar) are bounded by the entry cap,
  not by `word_cap`; their fixed records count against both caps.

**Time:** push is one fixed-size record copy after growth (no per-key heap
allocation, no replay, no string copy); pop is one fixed-size restore plus
candidate-list invalidation and render (`advance=false`, §4.1); candidate
refresh after the BackSpace is the existing refresh cost bounded by existing
candidate caps; display/readings are rebuilt from restored state. Clear/rebind
is O(1); freeing storage is O(depth) only at reset/free. The implementation
records push/pop timing and high-water memory, and runs
`tools/ci-time-budget.sh build` before/after expanding or registering tests.
No latency number is claimed before that measurement.

Existing bounds interactions: `word_cap` is a delivery bound (half flush
checkpoint); candidate `max_word_keys`/token caps bound the restored candidate
key log and are not raised; candidate shown/guard options are read at refresh
time so restored candidates are shown under current options; `word_cap = 0`
still has the fixed snapshot caps; `judge_hold`/`judge_timing` use the display
epoch rule in §4.4.

## 4. Lifecycle interactions

### 4.1 Restorable BackSpace pop and delete-all

When `base == 0x08` and `depth > 0`:

1. Pop the top record and restore §2.1 fields into layer/candidate state.
   Rebuild engine preedit from restored `b`; do not replay keys.
2. Invalidate cached candidate entries and bump generation so stale choose/
   selection fails; do not set candidate `keys_bad` or `keys_unreliable`.
3. Set `out.commit = ""`, clear the layer's delivered/commit slot, mark
   consumed, and render the restored display using **`advance = false`** (`build_preedit_adv(l, false)` / `judged_display(...,
   false)`), so the BackSpace does not advance `judge_run`/`judge_shown` or the
   verdict and the shown reading equals the pre-key state. A `judge_hold > 0`
   regression test must show the same held display before/after the pop.
   Pending `judged` is restored independently of display options; on a
   `judge_epoch` mismatch only the display counters adopt §4.4's
   current-option reset (pending `judged` is preserved).
4. The pop is independent of visible preedit/word text: a zero-output/tier-key
   record is popped normally, and if its restore returns to an empty whole
   word the cleanup in step 5 runs.
5. **Delete-all cleanup** runs only when the whole composing word is empty:
   `word_layer_is_empty` must see its existing checks plus candidate
   `prefix_len == 0` (`hm_cand_prefix_empty`) and no held word/preedit. Then
   `clear_empty_word_state` clears word/raw keys/candidate word state/
   `keys_unreliable`/pending state and display counters for a fresh word. If
   the restored state still has a non-empty candidate delivered prefix, do
   **not** run total cleanup: keep the prefix, candidate key log and raw key
   state for the whole word; candidates refresh from whatever layer-held text
   remains (usually 0 when in-flight empty) and BackSpace follows the existing
   client/decline path when no layer-held text remains. Ruled 2026-12-26
   (§8.1, option (a)): whole-word-empty pop applies this fresh-word cleanup
   (delivered prefix is never cleared); it does not carry pending pre-key
   judgement/display fields into the empty word.
6. `hunmin_buffered_preedit_peek_key` mirrors steps 1–5 read-only for any
   BackSpace: `depth > 0` predicts consumed; `depth == 0` predicts the
   decline/pass or fallback result below without mutating state. There is no
   hidden baseline pop: after the last frame is popped, the next peek/process
   answers decline/pass (or fallback only when `history_lost` and layer-held
   text exists).

### 4.2 Repeated BackSpace, boundary, fallback and peek agreement

- **Repeated BackSpace** pops successive records (per input key, including
  zero-output/tier keys). At `depth == 0` with clean `history_lost == false`
  and empty whole word, a further BackSpace reaches the existing decline/pass
  path. If history was evicted or an allocation failure lost records/baseline
  frames (`history_lost == true`) while layer-held text exists, the next
  BackSpace is the unrecoverable fallback. Add the eviction → pop-to-bottom →
  BackSpace fallback test from §2.2.
- **Boundary/declined key** (space, Enter, symbol split, unmapped key, chord,
  `commit_word`, boundary commit) ends the word and clears the stack; a
  BackSpace afterwards never restores across the boundary.
- **Clean-empty BackSpace decline (#515):** a declined BackSpace at clean depth
  0 is pass-through, not a boundary, and it must report no commit: the early
  return clears the layer's `commit_out`/delivered slot as well as
  `out.commit` (before #515 it cleared only `out.commit`, so an adapter reading
  `hunmin_buffered_preedit_delivered()` saw the previous boundary's word and
  re-inserted it before forwarding the delete). The Android adapter also skips
  `layerDelivered()` on a declined BackSpace as a defensive guard; other
  declined keys are boundaries and still deliver their boundary word. The
  `ui: press` record for a forwarded touch key carries this key's actual
  delivered text in `commit` and the remaining display in `preedit` (not
  preedit in the commit slot), so a stale re-commit is visible in `ui.trace`.
- **Unrecoverable fallback** (stack empty, layer-level `history_lost == true`,
  and layer-held word/preedit exists): retain the existing engine/layer
  deletion behavior (`backspace_deletes_word`/engine edit), set candidate
  `keys_bad` and layer `keys_unreliable` for the remainder of the word,
  invalidate candidates and abstain from judgement/display until the next
  boundary/reset/delete-all. This is only for evicted/allocation-failed
  history, not for a synthesized post-delivery baseline. If no layer-held
  word/preedit exists (for example only a delivered prefix remains), fallback
  is not taken; the key declines/passes to the client. Every non-committing
  BackSpace path here and on the decline branch clears the layer's
  `commit_out`/delivered slot (#515), so a frontend reading
  `hunmin_buffered_preedit_delivered()` never sees a stale earlier word.
- **Peek agreement:** `peek_key` must return `1` for a successful pop and for
  the fallback when it would consume layer-held text, and `0` for the
  empty-layer decline/pass (including only-delivered-prefix cases). It copies
  the state for the fallback prediction just as the old engine peek did, and
  never mutates the stack. TSF `OnTestKeyDown`/`OnKeyDown` for `VK_BACK` must
  ask this shared peek/decision instead of `legacyMode_ && display empty`;
  test-phase and down-phase must agree for both pop and fallback cases. Add
  explicit peek/process agreement tests covering: clean pop, zero-output/tier
  pop, evicted/allocation-failed fallback with layer-held text, boundary
  fallback with no held text, and only-delivered-prefix decline.

### 4.3 Delivery checkpoints (syllable unit, TSF interim, word cap)

A checkpoint is triggered **only when non-empty text is actually delivered**.
It fixes the delivered prefix but does not leave still-held new composition in
sticky abstention. The layer synthesizes a **post-delivery baseline**:

1. **Exact baseline/pop count/peek:** after every delivery form, the fixed
   prefix is the depth-0 baseline (not a poppable no-op record). A delivery
   that leaves new in-flight/held composition/tail has frame records whose
   bottom saved state is that baseline; the first BackSpace pops the top
   new-composition/tail frame, successive pops walk any retained frames until
   `depth == 0` at the fixed-prefix baseline, and the next BackSpace's
   peek/process declines/passes with only the delivered prefix remaining. Tests
   assert exact pop counts and peek (`1` per retained frame then `0`; for a
   single new-composition frame `1` then `0`) and unchanged delivered prefix.
2. **Exact baseline key/judgement state (ReqMode4/ReqMode10 safe):** freeze
   the delivered text and candidate `prefix`; freeze the candidate whole-word
   `wkeys` key log through the delivered prefix (no keys for still-held
   composition are deleted from the whole-word log; frames restore their
   held suffix). Clear the raw MODES `l->keys` log (`keylen = 0`) at the
   baseline so a later boundary judgement/reading never replays delivered or
   flushed text; held-tail/new-composition frames record only raw keys whose
   output remains layer-held, or leave the raw log empty when the delivery
   split is not separable (fail-closed for that held tail's reading, never
   replaying delivered text). Set baseline `judged = -1` (no judgement is
   manufactured for delivered text) and rebase display counters/epoch to the
   live post-delivery state; frames restore pending `judged`/display state for
   still-held composition under §4.4's epoch rule. Preserve candidate
   `keys_bad` only for the still-held frame's actual invalid key, never for
   the delivered prefix.

3. **Allocation failure:** if baseline/frame synthesis allocation fails,
   `history_lost` is set and that failure uses §4.2 fallback (allocation
   failure, not a normal delivery policy).

Per delivery form:

- **Syllable-unit (`HUNMIN_COMMIT_PER_SYLLABLE`)**: a consumed key can commit a
  syllable to `out.commit` and still leave the new in-flight syllable in the
  engine (`hunmin_ic_preedit`) plus candidate `prefix` growth. Freeze the
  delivered syllable in candidate `prefix`/whole-word `wkeys` (its canonical
  keys stay in the candidate whole-word log for FE24/`ew`), clear raw MODES
  `keys` (`keylen=0`) and set baseline `judged=-1`/display epoch to post-delivery
  live state; synthesize the bottom frame whose saved state is the
  fixed-prefix baseline (engine/held part without the new in-flight
  contribution), preserving engine `b`/`T`, word/state arrays, candidate
  `nwkeys`/`keys_bad` for the held frame. Immediate BackSpace pops that one
  frame -> fixed-prefix baseline (`depth=0`, no sticky abstention); next
  BackSpace/peek declines/passes. A key that delivers nothing is not a
  checkpoint.
- **TSF interim `take_word()`**: if `take_word` moves a non-empty word, freeze
  it in candidate `prefix` (whole-word `wkeys` retains the delivered word's
  keys for candidate search/`ew`), clear raw MODES `keys` for the delivered
  word (preserve raw keys only for still-held engine preedit when separable),
  set baseline `judged=-1` and current display epoch, and preserve any engine
  in-flight/new composition (and candidate held key suffix) as restorable
  frame(s) whose bottom saved state is the fixed-prefix baseline. If `take_word`
  moves nothing (**empty `take_word()`**), it is a true no-op: it returns `""`
  and does not clear/rebind the stack, word/key/candidate state, `nwkeys`,
  `prefix`, or candidate cache/generation (test asserts those unchanged across
  the empty call; it is not a checkpoint).
- **`word_cap` half flush**: only a flush that actually moves a non-empty half
  checkpoints. Freeze the delivered half in candidate `prefix` and its
  whole-word `wkeys` prefix keys; keep the retained word tail, its adjusted
  syllable-state records, current key's in-flight engine state and candidate
  held key suffix as rebased restorable frame(s) over the fixed-prefix
  baseline. Per ReqMode4/ReqMode10 the flushed half is never judged or
  reassembled: raw MODES `keys` are cleared at the baseline (matching
  `keys_clear`), baseline `judged=-1`/display epoch rebased, and boundary
  judgement after the checkpoint reads only keys/output from the held/current
  composition (never replaying flushed text); a later boundary does not
  re-deliver or judge the flushed half. If the key did not flush (under cap,
  OOM leaves word whole / no half moved), it is a normal key with its snapshot
  retained.
- **Boundary/commit/choose/external/reset/layout-mode toggle**: clear the stack
  and follow existing state clear/transition; no live state is preserved as
  restorable from before that event.
- Tests required: **exact pop count/peek after each delivery form** —
  immediate BackSpace after syllable-mode delivery key (pops new in-flight frame,
  A prefix/candidate key log unchanged, no `keys_bad`/`keys_unreliable`, peek
  `1` then next BackSpace/peek `0` declining/passing); TSF `take_word` delivering
  a finished word while in-flight syllable remains (same `1` then `0`, raw keys
  do not include delivered word); empty `take_word()` true no-op assertions
  (`nwkeys`/`prefix`/raw `keylen`/generation/stack unchanged); `word_cap` flush
  retaining tail/in-flight (same pop count, flushed half never judged or
  reassembled); **boundary-judgement tests after each delivery checkpoint**
  (ReqMode4/ReqMode10: delivered/flushed half absent from later boundary
  judgement/readings even when still-held tail is present; candidate window
  still uses whole-word `wkeys`/prefix span); exact post-delivery baseline
  equality for preserved in-flight state; no delivered text resurrected;
  delete-all does not clear a delivered prefix.

### 4.4 Candidate context clear, suspend, display options and secure gates

- **`hunmin_buffered_preedit_candidate_context_clear`** is public ABI: it
  clears the two-word context ring and invalidates the candidate list, and
  changes no composition/word/key state. It is not a delivery or word-history
  checkpoint: it leaves the snapshot stack intact. Because the context ring is
  not in a snapshot, a later pop restores word/keys/candidates but does not
  resurrect the cleared context ring. Test: type with context, clear context
  mid-word, BackSpace pops key/word and candidates recompute against the
  cleared ring (no old context).
- **`hunmin_buffered_preedit_candidate_suspend`/`suspended`** is a candidate
  session gate (FE21 Hanja coexistence), not composition state: it
  invalidates/hides the list and blocks refresh/choose while set, and does not
  clear the snapshot stack or alter word/key history. A BackSpace routed to the
  layer while suspended restores composition/keys; resume recomputes the
  restored list under the current gate. Test suspend mid-word, BackSpace pop,
  resume/refresh.
- **`judge_timing`/`judge_hold` option changes** use an explicit display epoch.
  Current setters reset only `judge_run`/`judge_verdict`/`judge_shown` for the
  new policy and leave pending `judged` unchanged; the layer increments
  `judge_epoch` there (it does not attribute a `judged=-1` reset to the
  existing setter). Every snapshot records its epoch. On pop, word/engine/key/
  candidate state and pending `judged` are always restored; display counters
  `judge_run`/`judge_verdict`/`judge_shown` are restored only when epochs match.
  On mismatch, the current option's intentional display-counter reset applies
  (`judge_run=0`, `judge_verdict=-1`, `judge_shown=0`) while pending `judged`
  stays as restored, and display is rebuilt under the current option with
  `advance=false`; old display runs are not resurrected. Option setters do not
  clear the word stack. Test: `judge_hold > 0` mid-word change, BackSpace
  restores composition/keys and pending `judged` (if any), display counters are
  reset (not old votes) and display follows the new hold; `judge_hold` pop
  regression without option change keeps held display.
- Other candidate options (`candidate_max`, surface/guard/radius/margin/shown/
  select keys) are not snapshotted; restored candidates are recomputed under
  current values. `word_cap` changes do not checkpoint immediately; the next
  key's actual flush is the checkpoint.
- **Secure fields/component gates:** existing secure bypass/reset and editor
  hint gates are unchanged; entering/resetting a secure field clears the stack
  and live word, and no snapshot survives a reset/secure transition. Candidate
  data/build-capability gates keep refresh closed without blocking restored
  composition/judgement; no new storage is created for snapshots beyond the
  layer-owned bounded array.
- **FE21 Hanja conversion:** frontend owns the conversion/session state and
  suspend/resume hooks; BackSpace routed to Hanja selection/editor keeps that
  precedence. If routed to the layer, only composition state is snapshotted;
  candidate list remains subject to suspend.

### 4.5 Android delete units

- `DeleteUnit.KEY` sends one DEL through the shared layer, so it pops one key
  snapshot (or uses fallback).
- `DeleteUnit.SYLLABLE`: if display is empty, dispatch one DEL (existing
  empty-display branch); otherwise compute `target`/`max` from the display and
  dispatch DEL in a loop until `cur == target` (bounded by `max`). Each DEL now
  pops one input key snapshot; because key count per syllable depends on layout/
  composition (state-dependent P2/compound keys), validate/update
  `syllableDeleteDelBound` so the bound is at least the input-key count needed
  to reach the target, and test that the loop stops at the target without
  popping into a delivered prefix or over-deleting (including sin3-p2 basic).
- `DeleteUnit.WORD` has two branches: when layer preedit is non-empty, clear
  chip, capture `preeditBefore`, settle the FE25 round with that observed word
  via `settleDeleteUnit`/`roundBoundary`, call `reset` (silently clears layer
  and snapshot stack), `delsSent=0`; when preedit is empty, **forward Ctrl+DEL
  to the app** (`dispatchTouchKey(KEYCODE_DEL, metaCtrlOn)`, `delsSent=1`) with
  no reset and no FE25 settle.
- `DeleteUnit.ALL` clears chip, captures `preeditBefore`, settles the FE25
  round with that observed word, calls `reset` (clears layer/stack), then
  dispatches Ctrl+A and a DEL key event to the app (`delsSent=0`); it does not
  rely on layer DEL pop.
- Add/adjust Android unit tests for all branches above (KEY, SYLLABLE target
  bound, WORD non-empty/empty, ALL) and verify no `keys_bad` reliance.

### 4.6 Focus changes preserve the snapshot stack

FE23 preserves the layer object and its snapshot stack when focus temporarily
leaves an editor/document (including another app's input in between):

- **Android** keeps each editor's adapters/layer in `EditorSessionStore`; the
  active same-editor `restarting=true` path keeps the layer, `onFinishInput`
  parks the session without resetting it, a different editor gets a fresh layer,
  and returning restores the layer so BackSpace continues popping the parked
  stack. Eviction/destroy closes the layer (and its stack) once.
- **TSF** parks the per-document `DocState` (including the layer and candidate
  flow) keyed by document manager; switching documents or temporarily losing
  focus does not reset the layer, so returning continues the snapshot pop. TSF
  also parks pending interim delivery/candidate drains and candidate mixed work
  with the document. Explicit `Deactivate`, config apply, secure bypass and
  document uninit reset/discard the stack as before.
- **fcitx5/IBus** preserve the per-InputContext/per-engine layer on temporary
  `focus_out`/`InputContextFocusOut` and republish presentation on focus return;
  explicit reset, secure transition and deactivation still flush/reset the layer
  and clear its stack. Other contexts/engines have independent layers.
- A focus change to a different document/editor never shares or mutates the
  preserved layer's stack; the per-editor parking structures above own the
  state, and the shared built-in legacy Hanja suggest list/session is isolated
  per editor/context through `hunmin_suggest_state_save/restore/free`.

## 5. Candidate window, autoswitch and FE25 ordering

### 5.1 Candidate window and autoswitch

- Restoring `nwkeys`, the pre-key candidate `keys_bad`, candidate word/prefix
  state and engine/word text makes `hunmin_buffered_preedit_candidate_refresh`
  compute the same pool, guards, ordering, confidence, margin and shown ranks
  as `state(P)`, under current options (§4.4). Cached list is invalidated at
  pop and a stale choose returns 0. Frontends call their existing refresh
  after the key path: fcitx5/IBus `hunmin_candidate_frontend_after_feed` ->
  `hunmin_candidate_frontend_refresh`, TSF `RefreshSuggestion`, Android
  `refreshCandidates`/JNI. No per-frontend candidate logic is added.
- Restored pending `judged` and display counters `judge_run`/`judge_verdict`/
  `judge_shown` (display counters subject to display epoch; pending `judged`
  preserved), cleared `keys_unreliable`, restored word/keys and candidate
  state make per-key display and boundary judgement evaluate the restored
  state as FE18/ReqMode8 state. Rendering the pop uses `advance=false` and does
  not advance the stability run. Boundary judgement uses restored keys and
  word with ReqMode9/data/secure/keep-current-mode guards unchanged. Candidate
  pending judgement/choose effects behave as §4.1/§4.4 and stale-choose rules.

### 5.2 FE25 post-BackSpace order and record sequence

The layer itself writes no FE25 record on a pop or fallback. With the current
shared/frontend paths the mechanical post-key order is:

1. `process_key` restores (or fallback-edits) the layer state and returns
   `consumed`, no commit, restored preedit.
2. Frontend observes the final typed word from the **post-key restored state**
   using the existing shared accessors (`candidate_typed_word`; empty string is
   a valid observed final word for a whole-word delete-all; a delivered
   prefix with no held/preedit is the observed typed word, not `""`).
   **Android change required:** `refreshCandidates` currently calls
   `normalizeWord(observedWord ?: e.preedit())`, which maps an observed empty
   word to `null`/unobserved and therefore writes `unknown` instead of
   `retyped` with the empty-word digest; it must preserve the distinction
   `null = unobserved` vs `"" = observed empty` (use
   `candidate_typed_word`/explicit observed word and pass `""` to Kotlin
   `roundBoundary` on delete-all). Android's hardware `onKeyDown` path does not
   call `refreshCandidates`; the hardware candidate surface/FE25 refresh is
   out of scope per FE24 (KP27), while the shared layer still gives it
   composition/autoswitch restoration and no Android candidate record is
   written there.
3. The existing open FE25 round (if any) is settled before any new offer,
   through the existing shared/frontend round-boundary call with that restored
   observed word (retyped/dismissed/kept outcomes follow existing settlement
   rules; no schema change). A queued-selected-candidate `backspace-undone`
   path keeps its existing precedence before the layer feed.
4. The frontend refreshes/restores the candidate list on the restored state and
   renders the restored candidates through the existing candidate surface.
   **Ruled 2026-12-26 (§8.2, option (a)):** a BackSpace-only refresh does not
   write a new pending suggestion round. The shared candidate refresh/entry
   reason carries a post-Backspace/restore-only marker (a refresh-reason flag or
   dedicated read-only candidate refresh path), and TSF/Linux/Android settle the
   old round and render `candidate_shown_*`/rows without calling the FE25
   writer. The restored list is a restored view of the existing suggestion set,
   not a new suggestion offer; FE25's wording is reconciled by the 2026-12-26
   FE25 amendment. If the restored whole word is empty, no list is shown and no
   new round is written; the old round has already been settled with observed
   `""`.
5. Delete-all therefore observes `""`, settles the old round, refreshes to 0
   and writes no new round (existing TSF `BackspaceDeleteAllRetyped...` and
   candidate-model delete-all FE25 expectations remain the anchor). Partial
   BackSpace with restored candidates follows steps 1–4: the old round settles
   with the restored observed word and the restored candidate list is shown
   without a new pending round; the next typed key (or any other genuine offer
   trigger) resumes normal FE25 recording. A BackSpace that empties only the
   held/in-flight part after syllable-unit or TSF interim delivery is **not**
   delete-all: the delivered prefix remains, the observed typed word is that
   non-empty prefix, the old round settles against it, the prefix/candidate key
   log is preserved and refresh returns 0 because no held/preedit text remains
   (no new round).

## 6. Functions, shared frontends and tests affected

### 6.1 Shared implementation surface (next phase, design only)

No public signature/ABI change; the layer object is opaque (`FE15`).

- `libhunmin/src/buffered_preedit.c`: snapshot record/array (fixed-size record,
  capacity capped at the effective limit) and push/pop/history-clear helpers,
  with layer-level `history_lost` not stored in records; exact restore in
  `hunmin_buffered_preedit_process_key` BackSpace pop; post-delivery baseline
  synthesis/rebinding with restorable new-composition/tail frames and
  baseline raw-key/judgement rules for syllable unit, TSF `take_word` (empty
  call is a true no-op preserving stack/state/cache generation) and
  `word_flush_half` (ReqMode4/10: flushed half never judged/reassembled);
  render with `advance=false` on
  pop; remove/replace lazy `pending_restore`/`restore_last_word_syllable`;
  `peek_key` mirrors pop and fallback; `word_layer_is_empty`/delete-all gate
  checks candidate prefix; clear/rebind calls at boundary/commit/choose/reset/
  external/toggle/layout; `judge_epoch` increments in judge option setters and
  saved in snapshots; context_clear/suspend do not clear stack.
- `libhunmin/src/candidate.c` (internal `hm_cand_layer`): do not mark
  `keys_bad` on successful restore; invalidate entries/generation on pop;
  restore candidate key/prefix/keys_bad; add the ruled §5.2 BackSpace/restore
  refresh reason/read-only restore-refresh surface so callers can distinguish
  BackSpace-only refresh from a genuine new offer (and expose/decide the
  suppression contract consistently to TSF/Linux/Android); keep
  `candidate_context_clear`, `candidate_suspend` gate semantics (§4.4); ensure
  state-clear hooks rebind/clear the layer history; preserve existing
  caps/guards/show-select/writer schema behavior.
- Frontend adapters: TSF `OnTestKeyDown`/`keydispatch` for `VK_BACK` use the
  shared peek/decision agreement rather than display emptiness; all adapters
  use existing `process_key` result and existing candidate refresh path.
  Android `refreshCandidates` must preserve observed empty `""` vs unobserved
  `null` (use `candidate_typed_word`/explicit observed word for delete-all
  FE25 settlement) and, per ruled §5.2, skip writing a new pending round on a
  BackSpace-only restore refresh while rendering the restored list; TSF
  `RefreshSuggestion` and Linux `after_feed`/`candidate_frontend_refresh` use
  the same restore-refresh reason to suppress the new round. Android hardware
  `onKeyDown` keeps shared composition/autoswitch restoration but no Android
  candidate refresh/FE25 recording per FE24/KP27. Android `DeleteUnit` rules in
  §4.5 (WORD empty forwards Ctrl+DEL, ALL resets then dispatches Ctrl+A/DEL,
  SYLLABLE bound checked); no per-frontend undo/candidate logic (`FE11`).

### 6.2 Existing tests needing changed expectations (design review)

Update existing targets/classes rather than duplicating per frontend:

- `engine-buffered-preedit` (`buffered-preedit-test.cpp`): #332 walk and #458
  `pending_restore` lazy-restore cases become per-key snapshot-pop cases,
  including zero-output/tier-key BackSpace and the `judge_hold > 0` display
  regression; keep FE18 no-commit and FE5 delivered-text assertions; add
  delivery checkpoint/baseline cases (immediate BackSpace after syllable-mode
  delivery key, TSF `take_word` non-empty and empty, `word_cap` half flush
  while tail/in-flight remains; delivered prefix unchanged, new composition
  restored/removed with no `keys_bad`/`keys_unreliable`, no delivered text
  resurrected, exact pop count/peek `1` then `0` declining/passing, boundary
  judgement after each checkpoint never replays delivered/flushed text per
  ReqMode4/10, empty `take_word()` leaves `nwkeys`/`prefix`/raw `keylen`/
  generation/stack unchanged) and peek/process agreement cases for pop and
  fallback.
- `engine-candidate-model` (`candidate-model-test.cpp`): replace
  `BackspaceMakesKeyLogUnreliable` with restored-state candidates/accessors;
  partial-delete `BackspaceDeleteAll...` now restores candidates where the
  restored word has them; keep whole-word delete-all fresh word and delivered
  prefix cases; add candidate context_clear/suspend/resume, judge-option
  display epoch and pending `judged` preservation, snapshot `sizeof`/capacity
  cap/realloc peak/eviction/pop-to-bottom fallback, allocation failure, stale
  choose and delete-all gated on whole layer including prefix tests.
- `engine-wordset`/judgement regressions and `engine-golden-judgement`: #398
  deleted-key expectations use restored state (`P K BackSpace == P`), existing
  guards remain.
- TSF: `tsf-judgement-test`, `tsf-hoststate-test`, `tsf-suggestion-test` — Backspace
  settlement/visibility expectations per ruled §5.2: old round settles from
  restored observed word, restored popup/list is shown without a new pending
  FE25 round, and the next typed key writes a new round; plus test-phase `VK_BACK`
  agreement tests for pop and fallback.
- fcitx5/IBus: `testjudgement`, `testhunminui`, candidate-frontend/UI tests
  asserting old abstention/hidden list on partial BackSpace; `candidate-frontend`
  FE25 expectations per ruled §5.2 (old round settled, restored list shown without
  new pending round, next typed key resumes recording) and at most one pending
  round in the process session.
- Android: `AutoSwitchTest`, `CandidateSurfaceTest`, `HunminAdapterTest`,
  touch/keypad delete-unit tests (KEY/SYLLABLE/WORD/ALL) and pending-round
  tests per ruled §5.2 (BackSpace-only refresh settles old handle from restored
  observed word and shows restored list without new pending round; next typed
  key offers); add delete-all FE25 observed-empty record test (`retyped` with
  empty `fh` rather than `unknown`), hardware composition/autoswitch
  restoration test with no Android candidate/FE25 record (FE24 scope), WORD
  non-empty vs preedit-empty Ctrl+DEL branch and ALL reset+Ctrl+A/DEL branch
  tests, SYLLABLE bound/target tests; `DeleteUnit.SYLLABLE` expectations change
  from old deletion walk to per-key pop loop (validate bound for
  state-dependent layouts); `WORD`/`ALL` reset stack rather than pop.
- Preserve/expand tests for FE5 delivered text, TSF interim delivered prefix,
  `word_cap` flush, secure/builder gates, choose/reset/layout/mode boundaries,
  context clear, suspend/resume and FE25 schema/fixture unchanged; add
  checkpoint-baseline, eviction/history-marker, judge-option judged behavior
  and Android `""` FE25 tests from the validation list.

### 6.3 Verification commands and environment-bound checks

Design-phase checks (this change; no `build/` in this worktree, so the ctest
half of req-map-check and docs-lint's ctest-count check skip/warn as
documented):

```sh
git log --oneline -3
git diff --stat master...HEAD
PYTHONUTF8=1 python3 tools/req-map-check.py --build-dir build
PYTHONUTF8=1 python3 tools/docs-lint.py --build-dir build
PYTHONUTF8=1 python3 tools/wiki-lint.py
```

Implementation-phase verification plan (after design acceptance):

```sh
# configure/build and targeted shared tests
cmake -B build
cmake --build build
ctest --test-dir build -R 'engine-buffered-preedit|engine-candidate-model|engine-golden-judgement|engine-wordset' --output-on-failure
# inner and slow tiers; budget before/after test expansion/registration
ctest --test-dir build -j16 -LE slow
ctest --test-dir build -j16 -L slow
tools/ci-time-budget.sh build
# TSF default (Windows/MSVC host) and flagged standalone sequence
ctest --test-dir build -R 'tsf-test|suggestion' --output-on-failure
ROOT="$(cygpath -m "$PWD")"
cmake -B build-msvc -G "Visual Studio 17 2022" -A x64 \
  -DHUNMIN_MSVC_STATIC_RUNTIME=ON -DHUNMIN_SUGGESTION_RECORD=ON
cmake --build build-msvc --config Release
cmake -B frontends/tsf/build-msvc -S frontends/tsf -G "Visual Studio 17 2022" -A x64 \
  -DHUNMIN_MSVC_STATIC_RUNTIME=ON -DHUNMIN_SUGGESTION_RECORD=ON \
  -DHUNMIN_STATIC_LIB="$ROOT/build-msvc/Release/hunmin_static.lib"
cmake --build frontends/tsf/build-msvc --config Release
ctest --test-dir frontends/tsf/build-msvc -C Release -L tier-F1 --output-on-failure
# Android unit tier: configure build-mingw with the workspace LLVM-MinGW compiler
# first (e.g. -DCMAKE_C_COMPILER=<llvm-mingw>/bin/gcc.exe), then pass its explicit
# C:/ path to android-unit.sh (HUNMIN_BUILD_DIR must be the worktree build, absolute C:/).
WORKTREE_WIN="$(cygpath -m "$PWD")"
HUNMIN_BUILD_DIR="$WORKTREE_WIN/build-mingw" bash tools/android-unit.sh
# paired Linux (run on lancolga-remote or Bonkeun-Desktop; names from tools/agent-brief)
ctest --test-dir build -j12 -LE slow
ctest --test-dir build -j12 -R '^(engine-d1-fcitx5|engine-d1-judgement|engine-d2-ui|engine-d1-ibus|engine-d2-ibus-ui|candidate-frontend)$' --output-on-failure
```

Environment-bound / not measured in this design phase: TSF live-host/interim
behavior on a matching Windows host, Android emulator E2E (`bash
tools/android-e2e.sh x86_64`, AVD `hunmin-e2e`) and SM-S938N device
latency/memory, fcitx5/IBus paired Linux runs. The implementation record must
name each actually run, the host, and exact result; no unmeasured check is
reported as passing.

## 7. Summary of cost/ownership decisions

- Per-key push is one bounded fixed-size record copy (lengths/counters only,
  no state-array/string copies); pop is one bounded copy plus existing
  candidate refresh; no key replay or per-key heap allocation after growth.
- Stack storage is layer-owned, reused, capacity capped at the effective limit
  (`min(512, byte-cap/sizeof(record))`) and freed with the layer; realloc peak
  and layer-level `history_lost` invariants in §2.2/§3 keep baseline/eviction
  clean; baseline synthesis frames make mid-key delivery still-held
  composition restorable without sticky abstention.
- Candidate context clear/suspend/display options are classified in §4.4;
  secure gates/reset clear the stack; Android delete units including WORD
  empty/ALL branches are classified in §4.5; Android observed-empty FE25/edge
  and hardware candidate scope are in §5.2/§6.1.
- Requirements stay in the SPEC; this document records mechanism and tests.

## 8. Maintainer rulings (2026-12-26, issue #509)

Maintainer ruling (2026-12-26, verbatim):

> "권고대로 진행."

All four recommendations below were approved as recommended (option A each);
they are settled design direction, not open decisions. The measurement gates
recorded under item 3 remain implementation measurement obligations before
locking the provisional constants.

1. **Delete-all exact-state exception — ruled option (a): fresh-word reset for
   the empty whole word.** When a pop restores the empty whole composing word
   (including candidate delivered `prefix == 0` and no held word/preedit), the
   layer applies the fresh-word cleanup in §4.1: failsafe word/raw-key/candidate/
   display/judgement state is reset for a new word, and a non-empty delivered
   prefix is never cleared. The layer does not carry a pending pre-key
   judgement/display from before the emptied word into the fresh state. FE18's
   2026-12-26 wording ("deleting the last composing key clears the layer state
   for a fresh word") already states this; tests pin it.
2. **FE25 statistical policy for restored candidates — ruled option (a):
   suppress a new pending suggestion round on a BackSpace-only refresh.** The old
   open FE25 round is settled before any refresh with the **restored observed
   word** (including `""` for whole-word delete-all; retyped/dismissed as the
   existing settle rules decide); the restored candidate list is then rendered
   from the restored state **without writing a new pending FE25 round** until the
   next typed key or other genuine offer trigger. The restored list is a restored
   view of the existing suggestion set, not a new suggestion offer; the FE25
   2026-12-26 amendment records this reconciliation of "every suggestion" wording.
   §5.2/§6.1 define the refresh-reason/restore-only surface required in the
   shared candidate layer and each frontend; existing TSF/Linux/Android
   suggestion tests are pinned to this ruling.
3. **Snapshot caps and baseline direction — ruled: adopt the synthesized
   post-delivery baseline/depth-0 model and keep `512` entries / `96 KiB` per
   layer provisional, measurement-gated.** The baseline/depth-0 model in §2/§4.3
   is adopted; the alternative of adding mid-key delivery checkpointed history
   to FE18's unrecoverable-history exception is not chosen. `512`/`96 KiB`
   remain provisional until the implementation measures exact `sizeof`, derived
   effective limit, capacity growth/realloc peak, push/pop timing and high-water
   memory on a desktop host, the named Android AVD and the SM-S938N phone, and
   records those values; constants are locked only after that measurement gate.
   Evicted/allocation-failed history keeps the §4.2 fail-closed fallback; any
   future change to that fallback or to the caps is a separate requirement
   decision, not part of this ruling.
4. **Historical design records — ruled: keep the dated superseded pointers and
   records as historical evidence.** The older design documents/sections listed
   in the preamble keep their original measurements and wording as historical
   evidence of pre-#509 behavior, with the dated superseded pointers added; no
   rewrite is performed. The requirement and current mechanism live in
   `docs/SPEC-FRONTEND.md` §FE18/FE24/FE25 and this design record.

### 2026-12-26 addendum — per-syllable delivery-checkpoint exception (off identity)

After the §8 ruling, the maintainer ruled on the per-syllable off-identity
conflict (2026-12-26, verbatim):

> "2 -> A 이미 비슷한 이야기를 전에 했는데, 단어 버퍼를 쓰겠다는 건 다른 불편을 감수하고 작은 변환 같은 기능을 쓰겠다는 거거든. 그러니까 이런 것들은 예외로 처리를 해야지."

This confirms that the §4.3/FE18 delivered-prefix exception applies to
per-syllable delivery checkpoints as well: text already delivered to the client
by a syllable-unit commit is outside the layer's reach, so a BackSpace over
delivered text keeps the existing client/path behavior while the layer restores
its own snapshot state. FE5/FE18 delivery policy is unchanged beyond recording
this ruling. `docs/SPEC-MODES.md#§ReqMode14` and `docs/TESTING.md` record the
`engine-off-identity` oracle: the engine corpus and per-syllable layer remain
byte-for-byte with the engine where no delivered-prefix checkpoint is involved
(including non-checkpoint BackSpace cases), while after a delivery-checkpoint
BackSpace the per-syllable OFF layer is compared against the same per-syllable
layer with the autoswitch feature absent, matching the boundary-layer comparison
(`docs/IMPLEMENTATION-509.md` records the resolved conflict and measurements).
