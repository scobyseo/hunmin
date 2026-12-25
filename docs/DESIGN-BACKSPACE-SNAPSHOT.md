# DESIGN-BACKSPACE-SNAPSHOT — per-key state snapshot pop for FE18 BackSpace (issue #509)

Status: **design for issue #509, revised 2026-12-26 after design validation.** This
is the mechanism home for the shared-layer snapshot stack. Normative behavior is
in `docs/SPEC-FRONTEND.md` §FE18 (2026-12-26 amendment), linked from
`docs/SPEC-FRONTEND.md` §FE24 and `docs/SPEC-MODES.md` §ReqMode8; this document
records the mechanism, bounds, interaction rules, tests and open decisions, not
a second home for requirement prose. No runtime code, tests, data, ABI symbol
lists or goldens are changed in this design phase.

Superseded design statements are marked at their clauses in
`docs/DESIGN-CANDIDATE-MODEL.md` §2.4/§7.2/§11.1, `docs/DESIGN-FRONTEND.md`
§5.2, `docs/DESIGN-AUTOSWITCH-CANDIDATES.md` §11,
`docs/DESIGN-LINUX-CANDIDATE.md` §2.2/§4.2 and
`docs/DESIGN-TSF-CANDIDATE.md` §3.3/§5.3/§7.2. Their text and measurements stay
as history; current mechanism is this document. Confirmation that those older
documents remain historical rather than being rewritten is a coordinator item
listed in §8.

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

- **Delivery checkpoints are one-way.** Text moved to the client by a delivery
  (syllable-unit commit, TSF interim `take_word`, `word_cap` half flush,
  boundary/commit, candidate choose, external text), or state moved out by a
  reset/layout/mode change, is outside the layer's replacement span. A
  delivery checkpoint clears the snapshot stack and rebinds the base to the
  live post-delivery state; no snapshot can remove or rewrite delivered text.
  A key that delivers text **and** leaves new in-flight/held state preserves
  that live post-key state exactly; it is not cleared merely because the key
  delivered something. An empty `take_word()` (nothing moved) is not a
  checkpoint.
- **Unrecoverable history is fail-closed for the affected word.** When the
  stack is empty but layer-held text remains at a checkpointed/evicted/
  allocation-failed history, a BackSpace falls back to the existing deletion
  path and marks candidate `keys_bad` and layer `keys_unreliable` for the rest
  of that word. A successful snapshot pop never sets either flag.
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

The layer owns a stack `snap[0..depth)` ordered oldest to newest. Before a
non-BackSpace consumed composition key is processed, the layer saves a record
of the current state. A BackSpace pops the newest record whenever `depth > 0`,
**independent of whether any visible preedit/word text is currently held** (a
zero-output or tier key still has a record and is still poppable). BackSpace
never pushes a record.

### 2.1 What one snapshot contains

The record stores persistent **key-composition state**; derived buffers and
append-only byte contents are not duplicated:

| group | fields saved before the key | restore rule |
|---|---|---|
| engine composition | `ic->b` (`hm_buf_t`: `cho`, `jung`, `jong`, `jvar`, `stack[12]`, `index`) and `ic->T` | copy back; rebuild the rendered preedit from `b` without replaying keys |
| held word | `wordlen`, `nstates`, and the existing syllable-state record values through those counts | truncate the append-only `word` and `states` arrays to the saved lengths; state records before the cut are unchanged within a generation |
| raw/judgement key log | `keylen`, `keys_unreliable` | truncate append-only raw `keys` pairs to `keylen`; restore the flag |
| judgement/display | `judged`, `judge_run`, `judge_verdict`, `judge_shown`, `judge_epoch` | copy counters only if the snapshot's display epoch equals the current epoch; on an epoch mismatch restore word/key/engine/candidate state but apply the current option's display reset (see §4.4) |
| candidate word/key state | `cand->nwkeys`, `cand->keys_bad`, `cand->prefix_len`, `cand->prefix_valid` | truncate append-only `wkeys` to `nwkeys`; restore keys_bad/prefix lengths; `prefix` bytes inside the span are immutable while the record lives |
| stack base marker | `history_lost` (see §2.2) and the entry's index/generation identity | distinguishes a clean fresh-word baseline from a checkpointed/evicted baseline with layer-held state |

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

Invariants for the cap/history marker (checked by tests and assertions):

- `depth <= effective_max_entries`; `snap` is newly grown lazily and entries
  beyond `depth` are ignored.
- `history_lost == false` means the bottom of the stack is the true
  fresh-word/state baseline: every layer-held key since the last clean empty
  state is represented by one entry. `history_lost == true` means the bottom
  has layer-held state that no record can restore (delivery checkpoint left
  layer-held state, eviction of oldest records, allocation failure, or an
  explicit state reset that kept text).
- A successful pop decrements `depth`; when `depth` reaches `0` with
  `history_lost == false` and no layer-held word/preedit remains, the layer is
  at the clean empty baseline and applies the delete-all cleanup only if the
  candidate delivered prefix is also empty. If layer-held text remains after a
  pop to `depth == 0`, the next BackSpace uses the unrecoverable fallback,
  never a claimed exact restore.
- Clearing/rebinding (`history_clear` then optional `history_lost` set for a
  delivery that leaves layer-held text) is O(1) on the marker and resets
  `depth = 0`; it does not free or mutate live text buffers. Actual array
  storage is reused up to the cap and released with the layer.

### 2.3 What is pushed, kept or discarded

- Push before every feed key that is consumed as composition input and can
  alter layer state, including composition keys, tier keys with no visible
  output, symbol keys whose result remains a restorable word, and keys that
  change only `ic->T`/a jamo state. The current state is copied before the key.
- Update/keep the record only if the key did not take a delivery or boundary
  checkpoint. If the key clears the word (boundary, choose, reset, layout/mode
  toggle, external text) or delivers text (non-empty delivery checkpoint), the
  pre-key record is discarded and the post-key state is handled by §4.3.
- Do not push for BackSpace or for a declined key (declined is a boundary).
- A push allocation failure clears the stack and sets `history_lost` for any
  layer-held text, without altering the typed text and without setting an
  abstention flag; only a later BackSpace that cannot pop marks the word
  unreliable.

## 3. Bounds, memory and time

Bounds are internal and independent of `word_cap` (which may be 0) and candidate
caps:

- **Entry cap:** `SNAPSHOT_MAX_ENTRIES = 512` records per layer (provisional).
- **Byte cap:** `SNAPSHOT_MAX_BYTES = 96 KiB` per layer including the array
  allocation/header and any auxiliary fixed storage (provisional).
- **Effective limit:** `effective_max_entries = min(SNAPSHOT_MAX_ENTRIES,
  floor(SNAPSHOT_MAX_BYTES / sizeof(snapshot_record)))`, with any array header
  subtracted from the byte budget before the division. The implementation
  records the exact `sizeof(snapshot_record)`, the derived effective limit and
  a static assertion that a non-zero limit exists. A future field that pushes
  `sizeof` past the byte cap lowers the effective entry count instead of
  exceeding the memory cap. The current design estimate is roughly 120–150
  bytes per record (including the display epoch), so the 96 KiB cap leaves the
  512-entry cap as the binding entry limit; the measured value is recorded
  before locking constants.
- Entries grow lazily (geometric owned array); an idle or short word holds only
  the used records (a typical 6-key word is under 1 KiB). Storage is reused
  within a layer and freed with the layer/reset; worst case is bounded by the
  effective limit or byte cap. A high-water memory measurement is required on
  the named Android/desktop targets before locking these provisional caps.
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
3. Set `out.commit = ""`, mark consumed, and render the restored display using
   **`advance = false`** (`build_preedit_adv(l, false)` / `judged_display(...,
   false)`), so the BackSpace does not advance `judge_run`/`judge_shown` or the
   verdict and the shown reading equals the pre-key state. A `judge_hold > 0`
   regression test must show the same held display before/after the pop.
   On a `judge_epoch` mismatch, apply §4.4's display reset instead of restoring
   old counters.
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
   client/decline path when no layer-held text remains.
6. `hunmin_buffered_preedit_peek_key` mirrors steps 1–5 read-only for any
   BackSpace: non-empty stack predicts consumed; empty stack predicts the
   fallback result below without mutating state.

### 4.2 Repeated BackSpace, boundary, fallback and peek agreement

- **Repeated BackSpace** pops successive records (per input key, including
  zero-output/tier keys). At `depth == 0` with clean `history_lost == false`
  and empty whole word, a further BackSpace reaches the existing decline/pass
  path. If history was evicted or checkpointed leaving layer-held text, the
  next BackSpace is the unrecoverable fallback.
- **Boundary/declined key** (space, Enter, symbol split, unmapped key, chord,
  `commit_word`, boundary commit) ends the word and clears the stack; a
  BackSpace afterwards never restores across the boundary.
- **Unrecoverable fallback** (stack empty, `history_lost == true`, and
  layer-held word/preedit exists): retain the existing engine/layer deletion
  behavior (`backspace_deletes_word`/engine edit), set candidate `keys_bad` and
  layer `keys_unreliable` for the remainder of the word, invalidate candidates
  and abstain from judgement/display until the next boundary/reset/delete-all.
  If no layer-held word/preedit exists (for example only a delivered prefix
  remains), fallback is not taken; the key declines/passes to the client.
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

A checkpoint is triggered **only when non-empty text is actually delivered**
and it **rebinds** the base to the post-key state rather than clearing live
state:

- **Syllable-unit (`HUNMIN_COMMIT_PER_SYLLABLE`)**: a consumed key can commit a
  syllable to `out.commit` and still leave the new in-flight syllable in the
  engine (`hunmin_ic_preedit`) plus candidate `prefix` growth. The key's
  pre-key snapshot is discarded (no record can un-deliver the syllable). After
  the key completes, preserve the live post-key engine `b`/`T`, word/state
  arrays, raw key log, candidate prefix (including the new text), candidate
  key log and `keys_bad`; set `depth = 0` and `history_lost = true` if any
  layer-held word/preedit/prefix remains. The delivered prefix is immutable;
  later keys push new records from this baseline. A BackSpace on the new
  in-flight syllable at `depth == 0` is the §4.2 fallback (it edits the
  in-flight part and marks the word unreliable; it cannot un-deliver the
  prefix). A second BackSpace after the in-flight part is gone declines/passes
  to the client while the prefix remains.
- **TSF interim `take_word()`**: if `take_word` moves a non-empty word, it
  appends it to candidate `client_prefix`, clears the held word as existing,
  and checkpoints/rebinds (`depth = 0`; `history_lost = true` if engine
  preedit or other layer-held state remains; delivered prefix immutable).
  The new in-flight engine syllable is preserved. An **empty `take_word()`**
  delivers nothing and is not a checkpoint: it must not clear or rebind the
  stack, the word/key state or candidate state.
- **`word_cap` half flush**: only a flush that actually moves a non-empty half
  checkpoints. Preserve the retained word tail, its adjusted syllable-state
  records, the current key's in-flight engine state and candidate state; clear
  the pre-key record and set `depth = 0`, `history_lost = true` for the
  retained tail. If the key did not flush (under cap, OOM leaves word whole,
  no half), it is a normal key with its snapshot retained. The delivered half
  is outside FE18 restoration; the retained tail is still editable and later
  keys build new records.
- **Boundary/commit/choose/external/reset/layout-mode toggle**: clear the stack
  and follow existing state clear/transition; no live state is preserved as
  restorable from before that event.
- Tests required: syllable-mode key that delivers syllable A and starts
  in-flight B (BackSpace edits B via fallback/restore, never resurrects A;
  delete-all does not clear A's prefix); TSF `take_word` delivering a finished
  word while in-flight syllable remains; empty `take_word()` preserving a
  prior stack and BackSpace pop; `word_cap` flush while retaining tail and
  in-flight syllable; exact post-delivery baseline equality for preserved
  in-flight state and candidate prefix/key count; no delivered text resurrected.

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
  The existing setters reset `judge_run`/`judge_verdict`/`judge_shown` for the
  new policy; the layer increments `judge_epoch` there. Every snapshot records
  its epoch. On pop, word/engine/key/candidate state is always restored; judge
  counters are restored only when epochs match. On mismatch, the current
  option's intentional reset applies (`judged=-1`, `judge_run=0`,
  `judge_verdict=-1`, `judge_shown=0`) and the display is rebuilt under the
  current option with `advance=false`; old display runs are not resurrected.
  Option setters do not clear the word stack. Test: `judge_hold > 0` mid-word
  change, BackSpace restores composition/keys, counters are reset (not old
  votes) and display follows the new hold; `judge_hold` pop regression without
  option change keeps held display.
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
- `DeleteUnit.SYLLABLE` dispatches repeated DEL key events while the display is
  not at its syllable target. Each DEL pops one key snapshot; because pops are
  per input key rather than per completed syllable, tests must assert the loop
  terminates at the target and does not pop into a delivered prefix.
- `DeleteUnit.WORD` and `DeleteUnit.ALL` do **not** feed repeated DELs: they
  capture `preeditBefore`, settle the FE25 round with that observed word, and
  call `reset` silently clearing the layer and snapshot stack. Add/adjust
  Android unit tests for all four units and verify no `keys_bad` reliance.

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
- Restored `judged`/`judge_run`/`judge_verdict`/`judge_shown` (subject to
  display epoch), cleared `keys_unreliable`, restored word/keys and candidate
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
3. The existing open FE25 round (if any) is settled before any new offer,
   through the existing shared/frontend round-boundary call with that restored
   observed word (retyped/dismissed/kept outcomes follow existing settlement
   rules; no schema change). A queued-selected-candidate `backspace-undone`
   path keeps its existing precedence before the layer feed.
4. The frontend calls its existing candidate refresh on the restored state.
   If the restored word/list is non-empty and the candidate path is enabled,
   the existing frontend code writes a new pending suggestion round for the
   refreshed list (TSF `RefreshSuggestion` after delivery settlement; Linux
   `after_feed` -> `candidate_frontend_refresh`; Android `refreshCandidates`
   settling the old handle then offering). If the restored whole word is
   empty, no list is shown and no new round is written; the old round has
   already been settled with observed `""`.
5. Delete-all therefore observes `""`, settles old round, refreshes to 0 and
   writes no new round (existing TSF `BackspaceDeleteAllRetyped...` and
   candidate-model delete-all FE25 expectations remain the anchor). Partial
   BackSpace with restored candidates follows steps 1–4 and, under existing
   frontend code, writes a new pending round for the restored candidate list.
   A BackSpace that empties only the held/in-flight part after syllable-unit or
   TSF interim delivery is **not** delete-all: the delivered prefix remains,
   the observed typed word is that non-empty prefix, the old round settles
   against it, the prefix/candidate key log is preserved and refresh returns 0
   because no held/preedit text remains (no new round).

**Open decision issue (do not treat as ruled):** whether a restored candidate
list should be recorded as a **new FE25 suggestion round** on every BackSpace
(as the current mechanical frontend path would do) or displayed without a new
round until the next typed key is a statistical policy choice for the
coordinator/maintainer. It is recorded in §8, not decided here, and tests
affected by it are listed in §6.2. Until ruled, implementation must not bake a
silent policy; the design's test expectation follows the chosen decision.

## 6. Functions, shared frontends and tests affected

### 6.1 Shared implementation surface (next phase, design only)

No public signature/ABI change; the layer object is opaque (`FE15`).

- `libhunmin/src/buffered_preedit.c`: snapshot record/array and
  push/pop/history-clear helpers; exact restore/rebind in
  `hunmin_buffered_preedit_process_key` (BackSpace pop branch and delivery
  checkpoints for syllable unit, TSF `take_word`, `word_flush_half`); render
  with `advance=false` on pop; remove/replace the lazy `pending_restore` /
  `restore_last_word_syllable` path; `peek_key` mirrors pop and fallback;
  `word_layer_is_empty`/delete-all gate checks candidate prefix; clear/rebind
  calls at boundary/commit/choose/reset/external/toggle/layout; `judge_epoch`
  increments in judge option setters and saved in snapshots; context_clear/
  suspend do not clear stack.
- `libhunmin/src/candidate.c` (internal `hm_cand_layer`): do not mark
  `keys_bad` on successful restore; invalidate entries/generation on pop;
  restore candidate key/prefix/keys_bad; keep `candidate_context_clear`,
  `candidate_suspend` gate semantics (§4.4); ensure state-clear hooks rebind/
  clear the layer history; preserve existing caps/guards/show-select/FE25
  writer behavior.
- Frontend adapters: TSF `OnTestKeyDown`/`keydispatch` for `VK_BACK` use the
  shared peek/decision agreement rather than display emptiness; all adapters
  use existing `process_key` result and existing candidate refresh path.
  Android `DeleteUnit` rules in §4.5; no per-frontend undo/candidate logic
  (`FE11`).

### 6.2 Existing tests needing changed expectations (design review)

Update existing targets/classes rather than duplicating per frontend:

- `engine-buffered-preedit` (`buffered-preedit-test.cpp`): #332 walk and #458
  `pending_restore` lazy-restore cases become per-key snapshot-pop cases,
  including zero-output/tier-key BackSpace and the `judge_hold > 0` display
  regression; keep FE18 no-commit and FE5 delivered-text assertions; add
  delivery checkpoint/rebind cases (syllable mode, TSF `take_word` non-empty
  and empty, `word_cap` half flush while tail/in-flight remains) and
  peek/process agreement cases for pop and fallback.
- `engine-candidate-model` (`candidate-model-test.cpp`): replace
  `BackspaceMakesKeyLogUnreliable` with restored-state candidates/accessors;
  partial-delete `BackspaceDeleteAll...` now restores candidates where the
  restored word has them; keep whole-word delete-all fresh word and delivered
  prefix cases; add candidate context_clear/suspend/resume, judge-option
  display epoch, snapshot cap/eviction/allocation-failure, stale choose and
  delete-all gated on whole layer including prefix tests.
- `engine-wordset`/judgement regressions and `engine-golden-judgement`: #398
  deleted-key expectations use restored state (`P K BackSpace == P`), existing
  guards remain.
- TSF: `tsf-judgement-test`, `tsf-hoststate-test`, `tsf-suggestion-test`
  (Backspace settlement/visibility expectations depend on §5.2/FE25 decision),
  plus test-phase `VK_BACK` agreement tests for pop and fallback.
- fcitx5/IBus: `testjudgement`, `testhunminui`, candidate-frontend/UI tests
  asserting old abstention/hidden list on partial BackSpace; `candidate-frontend`
  FE25 round expectations depend on §5.2.
- Android: `AutoSwitchTest`, `CandidateSurfaceTest`, `HunminAdapterTest`,
  touch/keypad delete-unit tests (KEY/SYLLABLE/WORD/ALL) and pending-round
  tests; `DeleteUnit.SYLLABLE` expectations change from old deletion walk to
  per-key pop loop; `WORD`/`ALL` remain reset-based.
- Preserve/expand tests for FE5 delivered text, TSF interim delivered prefix,
  `word_cap` flush, secure/builder gates, choose/reset/layout/mode boundaries,
  context clear, suspend/resume and FE25 schema/fixture unchanged.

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
# TSF default and suggestion-record-flag build
ctest --test-dir build -R 'tsf-test|suggestion' --output-on-failure
cmake -B build-tsf-record -DHUNMIN_SUGGESTION_RECORD=ON
cmake --build build-tsf-record
ctest --test-dir build-tsf-record -R '^tsf-test$' --output-on-failure
# Android unit tier (host absolute build path; use a configured Android build)
HUNMIN_BUILD_DIR=<absolute C:/ path to the configured worktree build dir> bash tools/android-unit.sh
# paired Linux (run on lancolga-remote or Bonkeun-Desktop; names from tools/agent-brief)
ctest --test-dir build -j12 -LE slow
ctest --test-dir build -L 'engine-d1-fcitx5|engine-d1-judgement|engine-d2-ui|engine-d1-ibus|engine-d2-ibus-ui|candidate-frontend'
```

Environment-bound / not measured in this design phase: TSF live-host/interim
behavior on a matching Windows host, Android emulator E2E (`bash
tools/android-e2e.sh x86_64`, AVD `hunmin-e2e`) and SM-S938N device
latency/memory, fcitx5/IBus paired Linux runs. The implementation record must
name each actually run, the host, and exact result; no unmeasured check is
reported as passing.

## 7. Summary of cost/ownership decisions

- Per-key push is one bounded fixed-size record copy; pop is one bounded copy
  plus existing candidate refresh; no key replay or per-key heap allocation
  after growth.
- Stack storage is layer-owned, reused, bounded by the effective limit
  (`min(512, byte-cap/sizeof(record))`) and freed with the layer; history
  marker invariants in §2.2 keep baseline/eviction clean.
- Candidate context clear/suspend/display options are classified in §4.4;
  secure gates/reset clear the stack; Android delete units are classified in
  §4.5.
- Requirements stay in the SPEC; this document records mechanism and tests.

## 8. Open decisions for coordinator/maintainer (not ruled here)

1. **Delete-all exact-state exception.** When a pop restores the empty whole
   word, should the layer restore every pre-key field (including a pending
   judgement/display from an earlier boundary) or apply the existing fresh-word
   cleanup that resets word/candidate/display/pending fields? Recommended:
   fresh-word reset for the empty whole word (no word on screen to judge, and
   existing delete-all/fresh-word tests expect clean state; delivered prefix
   is still never cleared); flip if frontends require a pre-key pending
   judgement to survive a delete-all. The tests in §6.2 pin the chosen rule.
2. **FE25 statistical policy for restored candidates.** Current frontend paths
   would write a new pending suggestion round for the restored candidate list
   after BackSpace refresh, after settling the old round with the restored
   observed word. Should restored candidates be recorded as a new round, or
   displayed/refreshed without a new FE25 offer until the next typed key?
   Recommended: suppress a new pending round on a BackSpace-only refresh (still
   settle the old round and show restored list) to avoid double-offering the
   same candidate and biasing outcome/backspaces-saved statistics; flip if the
   trial requires every visible candidate offer to be recorded. §5.2 gives the
   exact order once chosen; existing TSF/Linux/Android suggestion tests need
   their expectations pinned to that choice.
3. **Provisional snapshot caps and silent fail-closed tradeoff.** Confirm or
   revise `512` entries / `96 KiB` per layer after target measurement. The
   design keeps silent fail-closed abstention only for evicted/allocation-
   failed history; recommended: keep provisional caps and fallback, measure
   high-water memory/latency, and record the numbers before locking constants.
   Changing this tradeoff (e.g., no abstention or a user-visible indicator)
   would be a separate requirement decision.
4. **Confirmation of historical design records.** Dated superseded pointers
   were added at the old Backspace clauses in the five design documents listed
   at the top. Confirm those records remain historical (measurements preserved)
   rather than rewriting their text; recommended: keep history with pointers,
   as the design records are the evidence of pre-#509 behavior.
