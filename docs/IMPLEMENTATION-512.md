# Implementation record — TSF focus/window-switch discard and interim pending cleanup (#512)

Status: implementation on branch `task/512-tsf-focus-window-cleanup`, worktree
`C:/Workspace/worktrees/hunmin/task-512-tsf-focus-window-cleanup`, based on master
`9d340b5b`. Implementation commits: `2b5ef691`
(`tsf: discard in-flight word and pending interim state on focus loss (Refs #512)`)
and `f7f6a7a3`
(`tsf: guard dispatch focus and cancel interim state on context switch (Refs #512)`).
No requirement text, engine/ABI/layout/data/golden files, Android, Linux
frontends, installer or installed TSF files were changed; no push/merge/issue
closure was performed.

Requirement basis: `docs/SPEC-FRONTEND.md` §FE23 (the temporary-focus-loss
discard behavior recorded here was superseded by issue #518 on 2026-12-29;
current implementation is `docs/IMPLEMENTATION-518.md`). Mechanism/design
records: `docs/DESIGN-TSF-CANDIDATE.md` §3.1/§3.3 and
`docs/WINDOWS-TSF-BUFFERING.md` (the 2026-12-27 record, marked superseded). Design/record updates: docs commit `b542cd1b` and this follow-up
record update after `f7f6a7a3`.

## Premise check

`PYTHONUTF8=1 bash tools/agent-brief.sh 512` ran first in the clean worktree.
It reported issue #512 open, all named paths present, no commits on
`origin/master` since filing, no prior work for #512 on the branch, and a clean
tree at `9d340b5b`. The issue premises matched the tree at that commit:

- `CTextService::OnSetFocus(ITfDocumentMgr *, ITfDocumentMgr *)` only acted
  when `pdmFocus` was non-null; null focus loss did nothing.
- `DiscardInFlightWord()` reset the layer and called only
  `CancelPendingCandidateDrain()`, leaving regular interim
  `kPendingWrite`/`kPendingDrain` timers, `pendingReplacement_`,
  `pendingDeadCopy_`, `preStart_`/`preLen_` and cached `interimHwnd_`
  untouched on focus loss.
- Existing #420 tests covered `ITfKeyEventSink::OnSetFocus(FALSE)` and
  unfocused keys; there was no test for null thread-manager focus loss or
  interim pending write/drain cancellation. Nothing invalidated the issue.

## Implementation

- `frontends/tsf/src/tsf.cpp`: `CTextService::OnSetFocus(ITfDocumentMgr *,
  ITfDocumentMgr *)` now handles null `pdmFocus` (window switch to another
  app/thread) by calling `DiscardInFlightWord()`. Non-null focus still goes
  through `ApplyContextChange` with the existing FE23 ordering/same-document
  behavior. `lastCtx_` is deliberately retained so a later different document
  still runs `ApplyContextChange`'s different-document settlement and context
  ring clear, while the discard already cleared the layer, notes and pending
  state so a same-context return starts fresh.
- `frontends/tsf/src/keydispatch.cpp`: `DiscardInFlightWord()` now calls
  `Delivery::DiscardPendingState()` before settling/hiding suggestion state,
  ending the composition empty, clearing notes and resetting the layer. Added
  the two `TsfCore` focus hooks (`DeliveryHasFocus`, `OnDeliveryFocusLost`)
  used by the posted interim path. Follow-up: `ApplyContextChange(pic)` calls
  `Delivery::DiscardPendingState()` before the suggestion/context settlement and
  `lastCtx_` update, so a non-null document/context switch also cancels regular
  pending interim `kPendingWrite`/`kPendingDrain` state; the same/different-
  document FE23 branches still govern layer/ring/fused-copy preservation.
- `frontends/tsf/src/candidates.cpp`: follow-up for validation
  recommendation 5 — in `OnCandidateDrainResult(false, seq)`, when a queued
  drain refuses after a failed `select` (`pendingSelected_`/`pendingSelectedValid_`
  false, seq 0) and the original `pendingRound_` still exists,
  `SettleAllExplicit(HUNMIN_SUGGESTION_OUTCOME_UNKNOWN)` settles the original
  pending round's rows explicitly UNKNOWN instead of `ClearPendingRecordState()`
  dropping tracking while the ring rows stay pending. The selected case keeps
  its existing selected-seq UNKNOWN settlement.
- `frontends/tsf/src/tsf.h`: `TsfCore` gained `DeliveryHasFocus()` /
  `OnDeliveryFocusLost()`; `Delivery` gained the default-no-op
  `DiscardPendingState()` focus-loss cleanup contract (now used by both
  focus-loss paths and document/context switches), with the existing
  `CancelPendingCandidateDrain()` kept for Deactivate/secure call sites.
- `frontends/tsf/src/delivery.cpp`: `InterimDelivery::DiscardPendingState()`
  cancels and resets every pending operation/timer (`kPendingWrite`,
  `kPendingDrain`, `kPendingCandidateDrain`), clears `pendingReplacement_`,
  `pendingDeadCopy_`, candidate text/has/seq, `preStart_`, `preLen_` and cached
  `interimHwnd_`. A cancelled candidate drain still calls
  `OnCandidateDrainResult(false, seq)` exactly once so the selected FE25 round
  settles explicit UNKNOWN preserving `sd`. `Dispatch()` checks
  `DeliveryHasFocus()` before writing/refreshing and otherwise triggers the
  shell focus-loss cleanup; `ResolveControl()` refuses a known destroyed cached
  control instead of re-resolving `GetFocus()` to an unrelated window, and
  validates fresh handles with `IsWindow()`.
- No new test seam was needed: existing mock TSF/edit-control harnesses drive
  both the thread-manager sink, the key-sink/InterimDelivery paths and the real
  EDIT host for dead-copy/replacement effects.

## Regression tests added (tier F1, `tsf-test`)

`frontends/tsf/test/tsf-passthrough-test.cpp`:

- `ThreadMgrNullFocusLossDiscardsInFlightWordWithoutWriting` — null TM focus
  loss on a live composition/word: no document write/insertion, composition
  ended empty once, display/layer cleared, repeated null and key-sink
  `OnSetFocus(FALSE)` are idempotent, unfocused keys still pass through.
- `ThreadMgrNullFocusLossThenSameContextStartsFreshComposition` — same-context
  return starts one fresh character with no earlier buffer released.
- `ThreadMgrNullFocusLossClearsFusedNoteOnSameContextReturn` — host-fused note
  is cleared at focus loss, so the same-context return appends after the old
  document text instead of rewriting it.

`frontends/tsf/test/tsf-suggestion-test.cpp`:

- `NullThreadFocusLossDiscardsAndCleansSuggestionState` — suggestion pending
  round settles UNKNOWN, display/composition/layer cleaned, no write, repeat
  focus loss is a no-op.
- `NullThreadFocusLossClosesHanjaCandidateWindow` — live Hanja candidate
  window/conversion state closes and composition ends empty.
- `NullThreadFocusLossStopsPendingMixedPublish` — deferred mixed pass does not
  publish a late popup after focus loss; `FlushPending`/`PollMixed` stays quiet.
- `FocusLossThenDifferentDocumentDoesNotInheritContextRing` — old context ring
  has no effect on the next suggestion in a new document after null focus loss.
- `NullThreadFocusLossSettlesSelectedInterimPendingUnknownPreservingSd` —
  queued interim candidate drain cancelled by null focus loss, UNKNOWN
  preserving `sd`, refusal reported exactly once across repeated focus loss.
- `InterimPendingWriteAndDrainCancelledOnFocusLoss` — pending consumed-key
  write (`kPendingWrite`), boundary drain (`kPendingDrain`) and key-sink
  focus-loss variant never alter the old or a new control document on later
  `FlushPendingDocWrites()`.

Follow-up regression tests (coordinator review):

- `DispatchFocusGuardCleansPendingInterimWrite` — queue `kPendingWrite`, drop
  `ITfThreadMgr::GetFocus` to null with `tm->SetFocus(nullptr)` and no
  `OnSetFocus` callback, call `FlushPendingDocWrites()`: the
  `DeliveryHasFocus()==false -> OnDeliveryFocusLost()` branch runs cleanup,
  writes nothing to the old control or a freshly reset control, and clears the
  layer.
- `DispatchFocusGuardCleansPendingInterimDrain` — same direct guard for a
  queued `kPendingDrain`.
- `DispatchFocusGuardCancelsPendingCandidateDrain` — same direct guard cancels
  a queued candidate drain, settles the selected FE25 round UNKNOWN preserving
  `sd` exactly once, and leaves both the old control and a freshly reset
  control untouched.
- `DifferentDocumentSwitchCancelsPendingInterimWrites` — non-null
  `OnSetFocus(ITfDocumentMgr*)` to another document cancels pending
  `kPendingWrite` and `kPendingDrain`; neither old nor new control receives a
  stale write, and the different-document layer clear is preserved.
- `SameDocumentSwitchCancelsPendingInterimWritesAndPreservesLayer` — the
  same-document view switch (`SettleOldDocumentNotes`) cancels pending
  `kPendingWrite`/`kPendingDrain` with no old/new-control write while keeping
  the same-document layer/ring branch (display not reset).
- `StaleSelectQueuedDrainFocusCleanupSettlesOriginalPendingRound` (record-ON) —
  holds the suggestion key file so `select` fails while the ring stays intact,
  restores the key, then focus-loss cleanup refuses the seq-0 queued drain and
  asserts the original round's rows are `unknown` rather than left `pending`.
- `FocusGuardCleanupClearsPendingDeadCopy` (LegacyTest, real EDIT host) —
  host-termination dead-copy write cancelled by the Dispatch guard; after
  resetting the control to a new document, a new key preserves the new
  document's text instead of deleting it as a stale dead copy.
- `FocusGuardCleanupClearsPendingReplacement` (LegacyTest, real EDIT host) —
  Hanja replacement drain cancelled by the Dispatch guard; a later boundary
  drain in a new document does not write the old Hanja over the new word.

## Validation recommendation 5 finding (record-ON)

Directly reachable in the #512 focus-loss/candidate-drain cleanup path and
fixed tightly: after a failed selection record write (`select` nonzero),
`ChooseSuggestion` queues the interim candidate drain with `selectedSeq = 0`
and `pendingSelected_ = false`. Focus loss/context-switch cleanup then calls
`DiscardPendingState` -> `OnCandidateDrainResult(false, 0)`; before the fix the
refusal branch only settled when `pendingSelected_ && pendingSelectedValid_`,
then called `ClearPendingRecordState()`, leaving the original pending round
rows in the ring. The focused test above proves the failed-select/seq-0 path
settles the original round UNKNOWN. Native or already-refused stale-select
paths outside the queued interim drain were not expanded here; the design rule
"do not settle an unrelated seq" is preserved for stale select on a successful
delivery.

## Verification commands and results

Evidence tags follow `docs/TESTING.md`: `[ctest]` for the mock harness,
`[person]` for a live host replay.

1. Build setup from the fresh worktree:
   - `cmake --preset windows-vs2022` and
     `cmake --build build-msvc --config Release --target hunmin_static` —
     passed [build].
   - `cd frontends/tsf && cmake --preset tsf-windows-vs2022` and
     `cmake --build build-msvc --config Release` (and incremental follow-up
     rebuild) — passed [build].
   - Record build: root `cmake --preset windows-vs2022 -B build-msvc-record
     -DHUNMIN_SUGGESTION_RECORD=ON -DHUNMIN_FCITX5=OFF -DHUNMIN_IBUS=OFF
     -DBUILD_TESTING=OFF` + `--target hunmin_static`, then TSF
     `cmake --preset tsf-windows-vs2022 -B build-msvc-record
     -DHUNMIN_SUGGESTION_RECORD=ON
     -DHUNMIN_STATIC_LIB=C:/Workspace/worktrees/hunmin/task-512-tsf-focus-window-cleanup/build-msvc-record/Release/hunmin_static.lib`
     and `cmake --build build-msvc-record --config Release` (and incremental
     follow-up rebuild) — passed [build]. The record-ON TSF configure fails
     closed unless the engine archive was built with
     `-DHUNMIN_SUGGESTION_RECORD=ON`, so the separate record engine archive was
     built first.
2. `ctest --test-dir frontends/tsf/build-msvc -C Release -L tier-F1
   --output-on-failure` — 26/26 passed [ctest] (initial and follow-up runs).
3. `frontends/tsf/build-msvc/test/Release/tsf-test.exe` — 186 ran, 176 passed,
   10 record-only tests skipped (exit 0) [ctest].
4. `ctest --test-dir frontends/tsf/build-msvc-record -C Release -L tier-F1
   --output-on-failure` — 26/26 passed [ctest] (initial and follow-up runs).
5. `frontends/tsf/build-msvc-record/test/Release/tsf-test.exe` — 186 ran, 186
   passed, 0 skipped (exit 0) [ctest].
6. `PYTHONUTF8=1 python3 tools/docs-lint.py --build-dir build-msvc` — 0 errors,
   8 pre-existing glossary warnings (93 documents, 118 wiki files).
   `PYTHONUTF8=1 python3 tools/wiki-lint.py` — 115 pages, 0 errors, 83
   advisory findings. (`python3 tools/wiki-lint.py` without `PYTHONUTF8=1`
   aborts while printing an advisory em dash on this host's CP949 console; the
   harness result is 0 errors under UTF-8.) `PYTHONUTF8=1 python3
   tools/req-map-check.py --build-dir build-msvc` — all 117 rows resolve,
   every SPEC requirement id has a row. `git diff --check` — exit 0 (no
   whitespace errors); `git status --short` shows a clean tree after the docs
   commit.

## Skipped / environment-bound and out of scope

- Live TSF host/window-switch replay (switching to another app/thread and back
  in a real TSF host) was not run on this machine: `[person]`, environment-bound.
  Tier-F1 mock evidence is `[ctest]`.
- No installed `C:/Program Files` TSF files were touched or deployed.
- Engine/ABI/layout/data/golden files, Android, Linux fcitx5/IBus, installer and
  SPEC requirement text were not modified; no new requirement/REQ id was added.
- The record-ON build's additional `tsf-test` cases are run under that build;
  counts above are the measured outputs of both builds in this follow-up run,
  not inferred from the default build.
- Validation recommendation 5 was fixed in the reachable queued-drain refusal
  path; the pre-existing native/already-refused stale-select tracking path is
  outside the #512 cleanup path and was left unchanged (recorded above).
