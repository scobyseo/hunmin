# DESIGN-BACKSPACE-SNAPSHOT — per-key state snapshot pop for FE18 BackSpace (issue #509)

Status: **design for issue #509, 2026-12-26.** This is the design home for the
shared-layer mechanism; the requirement text lives in
`docs/SPEC-FRONTEND.md` §FE18 (2026-12-26 amendment), with the linked pointer in
`docs/SPEC-FRONTEND.md` §FE24 and the judgement rule in `docs/SPEC-MODES.md`
§ReqMode8. No runtime code, tests, data, ABI symbol lists or goldens are changed
in this design phase.

Superseded historical design statements: the Backspace abstention clauses in
`docs/DESIGN-CANDIDATE-MODEL.md` §2.4 and §11.1 (`keys_unreliable` / candidate
`keys_bad` after a partial delete), the lazy `pending_restore` mechanism in
`docs/DESIGN-FRONTEND.md` §5.2 (issue #458), and the `hm_cand_on_backspace`
key-log sentence in `docs/DESIGN-AUTOSWITCH-CANDIDATES.md` §11 describe the
pre-#509 behaviour. This document is the mechanism home for the replacement;
the earlier documents remain as the record of what they measured.

## 1. Scope, oracle and preserved limits

The mechanism is in the shared composing layer (`hunmin_buffered_preedit` and
its candidate layer), the same object TSF, fcitx5, IBus and Android (physical
and on-screen) already call. No frontend owns an undo stack, a deleted-key flag,
a candidate-state copy or a second BackSpace rule (`FE2`, `FE11`, `FE3`). The
candidate layer is part of the same snapshot entry, not refreshed by a separate
frontend rule.

The observable oracle for a restorable input key `K` is:

```
state(prefix P, key K, BackSpace) == state(prefix P)
```

for display/preedit, held word, typed word and typed key count, candidate list
(recomputed under the same data and options), pending judgement and per-key
judged display. A following key `Q` behaves as if the sequence were `P Q`. The
BackSpace itself delivers no commit (FE18), reaches no client when consumed and
is not recorded as a word key.

The limits are explicit and are not removed by this design:

- **Text already delivered to the client is outside the layer.** Syllable-unit
  delivery (`HUNMIN_COMMIT_PER_SYLLABLE`), TSF interim `take_word()`, a
  `word_cap` half flush, a word-boundary commit, a chosen candidate and external
  text move text or state out of the layer's replacement span (`FE5`, `FE18`).
  Those events are delivery checkpoints: the snapshot stack is cleared and
  rebound to the post-delivery state, so a BackSpace cannot rewrite delivered
  text. Delivered text remains the client's or the existing decline/pass path's
  responsibility.
- **The fail-closed rule remains for unrecoverable history.** When no snapshot
  can be used (the retained history was evicted by the snapshot bound, or a
  snapshot could not be stored because of allocation failure), a BackSpace that
  edits layer-held text falls back to the existing deletion path and marks the
  word unreliable for the remainder of that word, so candidates and judgement do
  not act on a state whose key history cannot be reconstructed. This is not a
  deleted-key abstention for a key that was successfully popped: a successful
  pop restores the pre-key state without `keys_unreliable` or candidate
  `keys_bad`.
- **The delivery-policy difference remains (`FE5`).** In word mode the earlier
  syllable is still in the layer's word and is restorable; in syllable mode it
  was already delivered and is not. BackSpace over delivered text keeps the
  existing client-edit path.
- **No new requirement id, ABI symbol or user-facing option is needed.** The
  snapshots are internal to the opaque layer object; new behavior uses the
  existing append-only API. Snapshot bounds are internal engineering limits, not
  settings exposed to the person.

BackSpace still edits the composing word and never commits it (FE18). If no
layer-held text exists (or all held history is unrecoverable and the word is
empty), the key declines and the existing frontend/client behavior applies.

## 2. Snapshot stack: state, copy and ownership

The layer holds a stack of fixed-size snapshot records, one record for each
restorable input key since the last fresh-word/delivery checkpoint. Before a
non-BackSpace key that may mutate composing state, the layer saves the current
state into a new top record; after the key returns, the record is kept only if
the key left a restorable composing state and did not take a delivery/boundary
checkpoint. A BackSpace never pushes a record; it pops the top record.

### 2.1 What one snapshot contains

The record stores the **persistent key-composition state**, not derived output
buffers or duplicate copies of append-only strings:

| group | fields saved before the key | why |
|---|---|---|
| engine composition | `ic->b` (`hm_buf_t`: `cho`, `jung`, `jong`, `jvar`, `stack[12]`, `index`) and `ic->T` | restores the exact jamo stack, variant flag and single-shot symbol tier; the rendered preedit is rebuilt from `b` on restore |
| held word | `wordlen` and `nstates` (the append-only `word` buffer and its syllable-state array are truncated to these lengths; their content before those lengths is not rewritten by a consumed key) | restores the finished syllables and the state records used by the old `#458` restoration |
| raw/judgement key log | `keylen`, `keys_unreliable` | restores the keys used by MODES readings and the key-count guard; keys before `keylen` are append-only |
| judgement/display | `judged`, `judge_run`, `judge_verdict`, `judge_shown` | restores pending judgement and the per-key display/hold counters exactly; displayed reading text is derived from the restored state |
| candidate word/key state | `cand->nwkeys`, `cand->keys_bad`, `cand->prefix_len`, `cand->prefix_valid` | restores the whole-word canonical key log, failure flag and delivered-prefix span; `wkeys` and `prefix` bytes before those lengths/at that span are unchanged within a stack generation |
| history marker | a flag for whether older entries exist / were evicted | lets the bottom of the retained stack distinguish a clean fresh-word base from a truncated history |

Explicitly **not** in a snapshot, because they are not per-key composition
state or because they are derivable/rebuilt:

- **Options and context identity:** layout ids, `commit_policy`, `autoswitch`,
  capability/secure flags, caps, candidate display/selection options, `judge_timing`
  and `judge_hold`. These are changed by their own setters or by a layout/mode
  change; a layout/mode change is a boundary and clears the stack. A BackSpace
  restores the word under the current options, not an old option value.
- **Derived output/readings:** `preedit_out`, `commit_out`, `typed_buf`,
  `judged_out`, candidate `entries`, `list_gen`, `gen`, margins and confidence.
  Readings are rebuilt by the existing reading/display path from restored word
  and keys; candidate entries are invalidated and recomputed by the existing
  refresh path. `latin_out` and `hangul_out` are not changed by a consumed key
  within a stack generation (they change at a boundary/reading checkpoint, which
  clears the stack), so their lifetime is already the checkpoint's.
- **Persistent/model effects:** candidate provider/calibration state, the FE25
  suggestion record ring/model, and the two-word context ring. The context ring
  changes only at boundary/choose/flush checkpoints, which clear the stack;
  FE25 state is append-only history outside this feature and is never rewound
  by BackSpace.

### 2.2 Copy and ownership rule

`word`, `wkeys`, raw `keys`, `states` and candidate `prefix` are append-only
within one stack generation: a consumed key appends or, at a delivery/boundary
checkpoint, the stack is cleared/rebound. Therefore a snapshot stores lengths
(or prefix spans) rather than duplicating those buffers; restoring truncates to
the pre-key length and leaves later bytes ignored until overwritten by the next
append. Any operation that moves, shifts, truncates or rewrites those buffers
(`word_flush_half`, `take_word`, a word-boundary flush, symbol split, candidate
choose, reset, layout/mode toggle, external text, or a fallback deletion without
a snapshot) **must clear or rebind the stack before it can be popped**. This
invariant is the ownership rule: no snapshot points into a buffer whose bytes
can change, and no buffer is freed while a snapshot still needs it.

The stack array is owned by the layer and freed with the layer; clearing marks
the depth zero and releases no borrowed pointer. `ic->b` and the small fixed
fields are copied by value. The record is approximately `sizeof(hm_buf_t)` plus
length/counter fields (design estimate about 120–140 bytes per entry on a
64-bit target; the implementation records the exact `sizeof` and static-asserts
the cap arithmetic).

### 2.3 What is pushed, and when

- Push before a feed key that is consumed as composition input while the layer
  can hold/continue a composing word, including a key that changes an in-flight
  syllable, a tier key, a composing key or a symbol key whose result remains a
  restorable word. The record is discarded if the key ends a word, takes a
  boundary/delivery checkpoint, chooses a candidate, resets, changes mode/layout,
  or otherwise makes the state non-restorable.
- Do not push for BackSpace. Do not push for a declined key (it is a boundary).
- `hunmin_buffered_preedit_reset`, `external_text`, candidate choose, language
  toggle/layout change, `word_cap` flush, TSF `take_word`/interim delivery,
  syllable-unit delivery, boundary commit and delete-all clear/rebind the stack.
- A push allocation failure clears/disables the stack for the current word
  without altering the text the person is typing and without setting an
  abstention flag; only a later BackSpace that cannot pop marks the word
  unreliable through the fallback rule.

## 3. Bounds, memory and time

The stack is bounded independently of `word_cap` (which may be 0/unbounded) and
of candidate caps:

- **Entry cap:** `SNAPSHOT_MAX_ENTRIES = 512` records per layer (provisional
  design value; covers a 256-byte default word with realistic multi-key
  syllables and bounds zero-output key runs such as repeated tier keys).
- **Byte cap:** `SNAPSHOT_MAX_BYTES = 96 KiB` per layer including any array
  header/auxiliary fixed storage (provisional; the entry cap is checked first
  and the byte cap is the hard ceiling if a future record grows).
- Entries are allocated lazily in a geometrically grown owned array; an idle or
  short-word layer holds only the records it has used (a typical 6-key word is
  under 1 KiB). The array is reused within the layer and cleared at reset/free;
  the worst case is bounded by the smaller of the two caps.
- **Eviction:** when a cap is reached, the oldest records are evicted and the
  bottom retained record is marked history-truncated. The most recent keys keep
  exact pop; a BackSpace beyond the retained history uses the fail-closed
  fallback in §4 and does not pretend to restore an evicted state.
- **Zero-output keys** (tier keys that consume without adding text) are limited
  by the entry cap, not by `word_cap`; the byte cap bounds their fixed records.

**Time:** pushing one snapshot is a fixed-size copy of the record (no heap
allocation per key after growth, no key replay, no string copy after the append
buffers); popping is a fixed-size restore plus candidate-list invalidation, and
display/readings are rebuilt from the restored state. Candidate refresh after
the BackSpace is the same existing refresh cost as typing the restored state
(bounded by the existing candidate caps); no extra replay is added. Clearing
walks the array once (`O(depth)`) only at word end/reset/checkpoint. The design
target is that push/pop stays well below the per-key refresh budget; the
implementation records the exact push/pop timing and memory high-water mark and
runs `tools/ci-time-budget.sh build` before and after registering or expanding
tests. No unmeasured latency claim is made here.

**Interaction with existing bounds:** `word_cap` is a delivery bound, not a
snapshot bound: a half flush clears/rebinds the stack, and the delivered half is
outside FE18 restoration. Candidate `candidate_max_word_keys`/token caps already
bound the restored candidate key log; snapshots do not raise them. Candidate
`shown_max`/`show_exact`/guard options are read at refresh time, so a restored
state is shown under current options. `word_cap = 0` still has the fixed
snapshot caps.

## 4. BackSpace pop and lifecycle interactions

### 4.1 A restorable BackSpace

For `base == 0x08` (BackSpace) when the stack is non-empty and the layer holds
the composing word:

1. Pop the top record and restore the §2 fields into the layer and candidate
   layer (engine `b`/`T`, word lengths, key-log length, judgement/display
   counters, candidate key/prefix/keys_bad state). Rebuild the engine's preedit
   rendering from the restored `b`; do not replay keys.
2. Clear/invalidate the cached candidate entries and bump the candidate
   generation so a stale `candidate_choose` fails and a new read/selection
   target is computed after refresh. Do **not** set candidate `keys_bad` or
   `keys_unreliable`.
3. Deliver no commit (`out.commit = ""`), mark the key consumed, and return the
   restored display/preedit. This BackSpace is an undo, not a new typing key:
   the restored judgement/display counters are not advanced by it (so
   `judge_run`/`judge_shown` and the shown reading equal the pre-key state).
4. If the restored state has no whole composing word left (the restored
   pre-key state was empty, i.e. the whole word delete-all), run the existing
   whole-layer empty-word cleanup (word/raw-key/candidate word state clean,
   `keys_unreliable=false`, `judge` display reset as for a fresh word, no
   pending restore). A following fresh key starts a normal word with normal
   candidates, judgement and FE25 observation.

`hunmin_buffered_preedit_peek_key` mirrors this decision read-only: a BackSpace
with a non-empty stack predicts consumed without mutating the stack, so TSF's
test-phase predicate and every frontend's test/down agreement stay one decision.

### 4.2 Repeated BackSpace, delete-all and boundary

- **Repeated BackSpace** pops successive records, walking back through the
  per-key states (for example, the state after every key in the typed prefix,
  not a syllable-granularity approximation). When the stack is emptied by
  popping the last record, the layer is at the fresh-word baseline; a further
  BackSpace reaches the existing decline/pass path because no layer-held key
  remains.
- **Delete-all** is the pop that restores the empty whole-word state (all
  composing text emptied). It clears the candidate prefix/key log/keys_bad and
  display state as above; a new word afterwards works normally. If the retained
  history is truncated before the true word start, the bottom pop restores the
  oldest retained state and the next BackSpace is the unrecoverable fallback;
  it never claims a false exact pre-key state.
- **Boundary/declined key** (space, Enter, symbol split, unmapped key, chord,
  `commit_word`, boundary commit) ends the word and clears the stack. A
  BackSpace after a boundary belongs to the new empty word and passes through as
  before; it never commits or restores across the boundary.
- **Unrecoverable fallback:** when a BackSpace cannot pop (no stack entry due
  to eviction/allocation failure while layer-held text exists), retain the old
  deletion behavior (`backspace_deletes_word` / engine edit) and set the word's
  fail-closed abstention so candidate refresh returns 0 and judgement/display
  abstain for the rest of that word. The flag is cleared at the next
  reset/boundary/delete-all as before; it is never set by a successful pop.

### 4.3 Delivery, syllable mode, TSF interim and word cap

- **Word-boundary / commit delivery** clears the stack; the delivered word is
  outside the layer's reach.
- **Syllable-unit (`HUNMIN_COMMIT_PER_SYLLABLE`)** delivery is a checkpoint: the
  delivered syllable is in the client and cannot be reopened. The stack only
  covers keys whose output is still layer-held/in-flight; BackSpace over the
  layer-held part pops within that span, while BackSpace over delivered text
  follows the existing client/decline path and the FE5 word/syllable divergence
  remains.
- **TSF interim `take_word()`** moves finished syllables into the document and
  appends them to the candidate `client_prefix`; it clears/rebinds the stack to
  the post-delivery state (including the fixed delivered prefix and its key
  count), so later BackSpace restores only keys after delivery and candidate
  filtering still respects the delivered prefix. No snapshot can remove
  document text.
- **`word_cap` half flush** moves the first half to `client_prefix` and clears/
  rebinds the stack for the same reason; the retained tail can be restored only
  from its own post-delivery records.
- **External text, focus/reset, mode/language toggle, layout change, candidate
  choose, secure transition:** all take the boundary/checkpoint path (or reset)
  and clear the stack before/after the existing transition. No restoration
  crosses these events. Candidate choose also clears pending choose judgement
  and context state exactly as it does today.

### 4.4 Candidate gates, secure fields, Hanja and FE25

- **Candidate data/component gates** are unchanged: missing/unreadable candidate
  data still fails refresh closed; a missing suggestion-record build capability
  writes no record; a screen/component without candidate data restores
  composition and autoswitch judgement from the snapshot but shows no candidates.
- **FE21 Hanja coexist/suspend:** the frontend still owns the Hanja session and
  calls the existing suspend/resume hooks. Suspension invalidates/hides the
  candidate list, not the layer's composition snapshot; while suspended the
  layer does not show or choose FE24 candidates. A BackSpace routed to the
  Hanja/editor decision keeps that existing precedence; if the frontend routes
  BackSpace into the layer, the layer snapshots only its own composition state.
- **Secure fields:** the existing bypass/reset policy is unchanged. A secure
  field resets or bypasses the layer before composition, which clears the stack
  and frees/clears its records; no snapshot survives a reset into a secure
  context, no candidate refresh/selection or FE25 write occurs there, and no new
  storage is created. The same gate applies to editor hints that bypass the
  engine.
- **FE25 suggestion records:** snapshot pop does not rewind model/ring records
  already written and does not change the schema. Restored candidates can be
  refreshed and observed as a new round under the existing frontend settlement
  rules; deleted-all still observes the empty final word per the existing
  final-word capture rule. No FE24/FE25 selection-key, schema, show-count or
  record-field change is part of this design.

## 5. Candidate window and autoswitch semantics on the restored state

- **Candidate recompute:** restoring `nwkeys`, the pre-key candidate
  `keys_bad` (false for a normal restored word), the candidate word/prefix state
  and the engine/word text makes the existing
  `hunmin_buffered_preedit_candidate_refresh` compute the same candidate pool,
  guards, ordering, confidence, margin and shown ranks as the state before the
  key. The cached list is invalidated at pop, so the candidate window is older
  only until the existing post-key refresh runs; stale choose/selection returns
  stale and does not deliver. Frontends call the same shared refresh path after
  a key (fcitx5/IBus `hunmin_candidate_frontend_refresh`, TSF
  `RefreshSuggestion`, Android service refresh/JNI) and need no candidate-layer
  undo logic.
- **Autoswitch judgement and display:** the restored `judged`/`judge_run`/
  `judge_verdict`/`judge_shown`, removed `keys_unreliable`, restored `word`/
  `keys` and restored candidate key state make the existing per-key judged
  display and boundary judgement evaluate the restored state. A BackSpace does
  not itself advance the stability run, so a display that was shown before the
  key stays shown after the pop. A following boundary uses the restored word
  and key log (including ReqMode9's key guard and both-valid/both-invalid
  keep-current-mode rule); it does not abstain merely because a key was
  deleted. Existing data gates, secure/external rules and mode-toggle boundary
  rules are unchanged.
- **Stale state/choice:** a candidate-choice result or pending judgement from
  before a BackSpace belongs to a list that was invalidated; the existing
  generation/list checks reject a stale choose. If a candidate was already
  chosen, choose cleared the stack and its word/language effects are not
  rewound by a later BackSpace. Pending judgement from a boundary before the key
  is restored as part of the exact state only while it belongs to the current
  checkpoint; it is not manufactured for a prior committed word.

## 6. Functions, shared frontends and tests affected

### 6.1 Shared implementation surface (design for the next phase)

No public signature changes and no new ABI symbol are required; the layer
object is opaque (`FE15`). The implementation is concentrated in:

- `libhunmin/src/buffered_preedit.c`: snapshot array and push/pop/clear helpers;
  the BackSpace branch of `hunmin_buffered_preedit_process_key`; read-only
  prediction in `hunmin_buffered_preedit_peek_key`; removal/replacement of the
  lazy `pending_restore` / `restore_last_word_syllable` path by exact snapshot
  pop; clear/rebind calls at boundary, commit, take_word, word flush, reset,
  external text, toggle/layout and choose; delete-all empty-word cleanup.
- `libhunmin/src/candidate.c` (internal `hm_cand_layer` state): stop marking
  candidate `keys_bad` on a successfully restored BackSpace; invalidate cached
  entries/generation on pop; keep restored candidate key/prefix state readable
  by refresh and accessors; ensure `choose`, `on_boundary`, `on_word_flush_half`,
  `on_take_word`, `on_reset`, `on_external_text`, `on_layout_change` and
  delete-all clear/rebind the layer stack through the shared hook. Existing
  candidate guards, caps, show/select policy and FE25 writer calls are not
  changed.
- Frontend adapters: consume the existing `hunmin_buffered_preedit_process_key`
  result and call the existing candidate refresh trigger after BackSpace. TSF
  test-phase BackSpace uses the updated `peek_key`; fcitx5/IBus shared candidate
  glue and Android JNI/Kotlin keep their existing passthrough and refresh
  wiring. No undo, candidate-list recompute, or `keys_bad` workaround is added
  to any adapter (`FE11`).

### 6.2 Existing tests whose assumptions change

The following existing classes of assertions encode the old abstention or
lazy/syllable-granularity restore and must be updated to the §1 oracle, not
duplicated per frontend:

- `engine-buffered-preedit` (`libhunmin/tests/buffered-preedit-test.cpp`):
  the #332 BackSpace walk and #458 `pending_restore`/lazy-restore cases become
  per-key snapshot-pop cases; keep the FE18 no-commit and FE5 delivered-text
  assertions. Verify the tier-A projection equality against the engine for
  pure BackSpace walks and record any necessary expectation update (the
  restore is now per input key, not per completed word syllable).
- `engine-candidate-model` (`libhunmin/tests/candidate-model-test.cpp`):
  `BackspaceMakesKeyLogUnreliable` and the partial-delete half of the
  delete-all test now expect restored candidates/`typed_key_count` where the
  restored word has candidates, and clean delete-all at the empty baseline;
  add candidate/flags/autoswitch/stale-choose/snapshot-bound cases.
- `engine-wordset`/judgement regressions and `engine-golden-judgement`: the
  #398 deleted-key cases expect the restored pre-key reading and state (e.g.
  `P K BackSpace` equals `P`), not abstention; the existing mode/veto guards
  remain.
- Frontend tests that currently assert abstention or a hidden popup after
  BackSpace: TSF `tsf-judgement-test`, `tsf-hoststate-test`,
  `tsf-suggestion-test` (Backspace settlement/visibility), fcitx5
  `testjudgement`/`testhunminui`, IBus candidate/judgement cases, Android
  `AutoSwitchTest`, `CandidateSurfaceTest`, `HunminAdapterTest` and
  on-screen/touch test paths. Update their expectations to restored state and
  verify they exercise the shared layer, not a duplicate frontend rule.
- Preserve and extend tests for FE5 syllable-unit delivered text, TSF interim
  delivered prefix, `word_cap` half flush, secure/builder gates, choose/reset/
  layout/mode boundaries and delete-all fresh-word behavior. Suggestion-record
  tests remain schema-identical; only assertions that expected an abstained
  candidate refresh after BackSpace change to restored-candidate observations.

### 6.3 Test plan and acceptance commands

Design-phase acceptance (this change):

```sh
git log --oneline -3
git diff --stat master...HEAD
PYTHONUTF8=1 python3 tools/req-map-check.py --build-dir build
PYTHONUTF8=1 python3 tools/docs-lint.py --build-dir build
```

This worktree has no configured `build/`, so the ctest half of `req-map-check`
and the ctest-count check of `docs-lint` report their documented skip/warning;
all pointer, anchor, SPEC coverage and document checks still run.

Implementation-phase verification plan (after this design is accepted):

1. **Oracle/state tests (fast inner loop):** in the existing
   `engine-buffered-preedit` and `engine-candidate-model` targets, assert
   `state(P K BackSpace) == state(P)` for preedit, held/typed word, typed key
   count, candidate list/guards/confidence/margin, pending judgement and display;
   repeated BackSpace walks back through successive key states; delete-all
   returns the empty baseline and a new word works; boundaries/choose/reset/
   layout/mode/external text/secure clear or rebind the stack; syllable-unit and
   TSF interim/word-cap delivery cannot restore delivered text; stack caps evict
   oldest and fall back fail-closed; allocation failure is safe; stale choose
   after pop fails; no `keys_unreliable`/`keys_bad` remains after a successful
   pop; `peek_key` matches consumption without mutation.
2. **Autoswitch/candidate tests:** restored state produces the same candidate
   window and judged display as before the key; boundary judgement uses the
   restored word/key log (including ReqMode9 guards); judge_hold state is not
   advanced by the pop; candidate data/secure/Hanja gates remain closed where
   already specified; FE25 record behavior matches existing settlement rules.
3. **Frontend coverage:** existing TSF, fcitx5, IBus and Android test suites
   updated in §6.2 exercise the shared path and assert no per-frontend undo
   logic; keep tier-C/golden checks under `golden-checksums.py` rules without
   changing data/goldens unless a later measured requirement needs it.
4. **Time/memory measurement:** record exact `sizeof`/cap arithmetic and a
   high-water memory check; run `tools/ci-time-budget.sh build` before adding or
   registering tests, then measure the light and slow tiers and record the
   push/pop cost in the implementation record. Exact commands:

```sh
cmake -B build
cmake --build build
ctest --test-dir build -R 'engine-buffered-preedit|engine-candidate-model|engine-golden-judgement|engine-wordset' --output-on-failure
ctest --test-dir build -j16 -LE slow
ctest --test-dir build -j16 -L slow
tools/ci-time-budget.sh build
```

Environment-bound checks (stated honestly): TSF live-host/interim behavior on
a matching Windows host, Android emulator E2E/device latency and SM-S938N phone
measurements, and fcitx5/IBus paired Linux runs are not measured in this design
phase; the implementation record must name each such check and its host.

## 7. Open questions and provisional design parameters

These are parameters or coordination questions for implementation validation,
not rulings in this design:

- **Snapshot caps (provisional values in §3):** `512` entries and `96 KiB`
  per layer are design estimates chosen to cover the default `word_cap` and
  bound zero-output key runs. They must be measured on the target devices and
  confirmed before locking the implementation constants; if a lower memory
  ceiling is preferred, the entry/byte caps change without changing the
  mechanism.
- **Delete-all pending display/judgement fields:** §4.1 restores the exact
  pre-key state, then applies the existing empty-word cleanup when the whole
  word is empty. If a frontend is expected to read a boundary pending judgement
  from the empty baseline after the pop, the test oracle should pin whether that
  boundary value is part of the restored state or the cleanup; this is a test
  expectation to settle during implementation against the existing
  `take_judgement` contract.
- **Snapshot fallback visibility:** the design keeps the existing fail-closed
  abstention only for evicted/allocation-failure history, with no user-facing
  warning. No new UI or option is proposed; if the maintainer wants the bound
  enforced at a different tradeoff, that is a separate requirement decision.
- **Suggestion round semantics on restored candidate refresh:** the design
  keeps FE25's existing round settlement and schema; the exact new-round timing
  when a frontend refreshes candidates immediately after BackSpace should be
  covered by the existing suggestion tests and recorded in the implementation
  record rather than changing FE25 in this design.
