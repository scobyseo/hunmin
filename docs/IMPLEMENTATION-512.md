# Implementation record — TSF focus/window-switch discard and interim pending cleanup (#512)

Status: implementation on branch `task/512-tsf-focus-window-cleanup`, worktree
`C:/Workspace/worktrees/hunmin/task-512-tsf-focus-window-cleanup`, based on master
`9d340b5b`. Implementation commit: `2b5ef691`
(`tsf: discard in-flight word and pending interim state on focus loss (Refs #512)`).
No requirement text, engine/ABI/layout/data/golden files, Android, Linux
frontends, installer or installed TSF files were changed; no push/merge/issue
closure was performed.

Requirement basis (unchanged): `docs/SPEC-TSF.md` §TSF20 and
`docs/SPEC-FRONTEND.md` §FE23. Mechanism/design records:
`docs/DESIGN-TSF-CANDIDATE.md` §3.1/§3.3 and `docs/WINDOWS-TSF-BUFFERING.md`
(the dated 2026-12-27 record). Design/record updates: docs commit following
`2b5ef691`.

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
  used by the posted interim path.
- `frontends/tsf/src/tsf.h`: `TsfCore` gained `DeliveryHasFocus()` /
  `OnDeliveryFocusLost()`; `Delivery` gained the default-no-op
  `DiscardPendingState()` focus-loss cleanup contract, with the existing
  `CancelPendingCandidateDrain()` kept for context-switch/Deactivate/secure
  call sites.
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
  both the thread-manager sink and the key-sink/InterimDelivery paths.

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

## Verification commands and results

Evidence tags follow `docs/TESTING.md`: `[ctest]` for the mock harness,
`[person]` for a live host replay.

1. Build setup from the fresh worktree:
   - `cmake --preset windows-vs2022` and
     `cmake --build build-msvc --config Release --target hunmin_static` —
     passed [build].
   - `cd frontends/tsf && cmake --preset tsf-windows-vs2022` and
     `cmake --build build-msvc --config Release` — passed [build].
   - Record build: root `cmake --preset windows-vs2022 -B build-msvc-record
     -DHUNMIN_SUGGESTION_RECORD=ON -DHUNMIN_FCITX5=OFF -DHUNMIN_IBUS=OFF
     -DBUILD_TESTING=OFF` + `--target hunmin_static`, then TSF
     `cmake --preset tsf-windows-vs2022 -B build-msvc-record
     -DHUNMIN_SUGGESTION_RECORD=ON
     -DHUNMIN_STATIC_LIB=C:/Workspace/worktrees/hunmin/task-512-tsf-focus-window-cleanup/build-msvc-record/Release/hunmin_static.lib`
     and `cmake --build build-msvc-record --config Release` — passed [build].
     The record-ON TSF configure fails closed unless the engine archive was
     built with `-DHUNMIN_SUGGESTION_RECORD=ON`, so the separate record engine
     archive was built first.
2. `ctest --test-dir frontends/tsf/build-msvc -C Release -L tier-F1
   --output-on-failure` — 26/26 passed [ctest].
3. `frontends/tsf/build-msvc/test/Release/tsf-test.exe` — 178 ran, 169 passed,
   9 record-only tests skipped (exit 0) [ctest].
4. `ctest --test-dir frontends/tsf/build-msvc-record -C Release -L tier-F1
   --output-on-failure` — 26/26 passed [ctest].
5. `frontends/tsf/build-msvc-record/test/Release/tsf-test.exe` — 178 ran, 178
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
  final ctest/tool outputs are reported by the task run, not inferred from the
  default build.
