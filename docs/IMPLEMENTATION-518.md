# IMPLEMENTATION-518 — focus changes preserve per-editor work (FE23)

Issue: #518. Requirement: `docs/SPEC-FRONTEND.md` §FE23. The former TSF-only
focus pass-through requirement is absorbed into FE23 and retired;
`docs/SPEC-TSF.md` no longer carries a separate focus-pass-through section and
`docs/REQ-MAP.md` has no separate row.

## Requirement disposition

FE23 now states the current behavior for every frontend: momentary focus loss
or an app/document switch preserves the editor's in-flight composition,
BackSpace snapshot history and candidate/selection state for that editor;
another editor or document does not inherit or alter that state; returning
continues the preserved work; unfocused keys pass through untouched; and
explicit teardown (editor/document close, deactivation, secure-field reset,
configuration reset where applicable) discards the preserved state. The
maintainer direction and the #512/#518 discussions are requirement history;
the SPEC carries only current-state text.

## Design by frontend

### Android (`EditorSessionStore`, `HunminInputMethodService`)

- Android exposes no document identity (invariant I9), so a session is keyed by
  the editor surface tuple `EditorKey(packageName, fieldId, inputType,
  imeOptions)`. `EditorSessionStore` keeps at most four parked sessions and
  returns one of `KEEP_ACTIVE`, `RESTORE_RETAINED` or `NEW_EDITOR`.
- `onStartInput(restarting=true)` with the same editor is `KEEP_ACTIVE`: the
  hardware/touch adapters, #509 BackSpace snapshots, candidate lifecycle state,
  hint/secure/mode fields and live session token stay in the active
  `EditorSession`; no new layer is created and no old context is overwritten.
- `onFinishInput` parks the active session rather than closing it; the service
  deliberately does not call `super.onFinishInput()` while retaining, because
  the base implementation calls `finishComposingText()` and would commit or
  duplicate the composition on return. `onWindowHidden` likewise retains
  composition/candidate state for a temporary switch, but cancels the FE25
  ingest timer and keypad gesture runnables while hidden (FE27 E7); the timer
  re-arms on `onWindowShown`/re-attach. Voice capture is cancelled on hide,
  finish, destroy and editor switch.
- Secure-field teardown (FE23): a secure session is purged and discarded on
  `onFinishInput` (`finishInput(retain = false)`) or when switching away from
  it, never parked; the writer secure gate is set before the active slot is
  cleared so it stays fail-closed.
- A new editor gets fresh isolated state (fresh touch layer, fresh candidate
  lifecycle, cleared touch context ring, reset keypad transient page/shift/
  gesture state). Returning to a retained editor restores its session and
  candidate snapshot, writes its `hangulMode` back to the remembered mode
  preference, and republishes preedit/candidate UI on the current connection.
  `HunminAdapter.parkMixedWork()` stops deferred mixed work while a layer is
  parked; `close()` is idempotent.
- Explicit retirement/eviction/`onDestroy`, secure entry and non-restarting
  replacement close adapters exactly once, cancel/join old touch deferred work
  and settle/clear old candidate state before freeing. A retired/evicted
  session's parked open FE25 round is settled as `unknown` through
  `roundBoundary(handle, null, eventUs)` + `ingest(eventUs)` before its handle
  is cleared (`settleRetiredEditorState`). `CandidateEditorState`
  (`snapshotEditor`/`restoreEditor`/`resetEditorState`) separates per-editor
  candidate lifecycle state from context-level prepare state.
- FE8 2027-01-01 origin binding: voice captures the live session token,
  `EditorKey` and exact `InputConnection` at start (`VoiceOrigin`) and commits
  only if all three still match; Hanja overlay intents carry the editor token
  and conversion round token, echoed on every broadcast, and mismatched or
  missing tokens drop (FE27 E5).
- Tests: `EditorSessionStoreTest`, `EditorSwitchContinuationTest`,
  `CandidateLifecycleTest`, `LifecycleGuardsTest`, `KeypadModelTest` (tier
  `engine-android-e1`).

### TSF (`DocState`, `DeliveryState`, document switching)

- `CTextService` retains per-document composing state in `DocState` keyed by
  `ITfDocumentMgr`: layer/preedit, candidate flow, composition/context/text,
  conversion display, fused-copy note, host-insert note, `hangulMode`, the
  document's `legacyMode`/host-class classification, and `DeliveryState`. A
  different document gets fresh isolated state; returning restores the parked
  state. The retained map is bounded to `kMaxRetainedDocs = 8` (oldest evicted).
  Retention-cap eviction is implicit teardown: the evicted document's parked
  composition is ended empty and its layer word discarded rather than
  force-committed into a possibly-dead context, and its open FE25 round still
  settles `UNKNOWN`.
- Legacy mode and delivery are per document: `RefreshHostClass()` records whether
  the active document's focused control is an EDIT-family window while that
  document is active; `DocState` saves it with `legacyMode`, and
  `ExchangeActiveDoc`/`LoadDocState` swap the delivery pointer and saved
  `DeliveryState` with the document. A fresh document starts native (unless
  `HUNMIN_TSF_INTERIM` forces interim) or inherits an already-detected classic
  mode only when its own focused control is EDIT-family.
- Temporary focus loss is detected before mutating state: null focused
  document, or the same context with key focus false, parks candidate
  presentation and pending mixed publication without discarding work.
  `InterimDelivery::Dispatch` parks pending write/drain timers on temporary
  focus loss; `ResumePending()` re-arms them on return. `HunminCandidates` parks
  the mixed worker without invalidating it; `ResumeFromInactive()` republishes
  only once the document has delivery focus, and `PollMixed()` refuses to
  publish while the document is unfocused/parked. `ParkActiveDoc` calls
  `ParkForInactive()` while the layer is still attached so the layer is
  available to the parked snapshot.
- Unfocused keys pass through before any state change in both key phases
  (`OnTestKeyDownImpl`/`OnKeyDownImpl` check `HasEditContextFocus` before
  candidate undo, `FlushPendingDocWrites`, scrolling or engine feed), preserving
  unfocused pass-through.
- `OnCompositionTerminated` routes by `pComposition`: a terminated parked
  composition switches to that document via `ExchangeActiveDoc` (including its
  own host class, legacy mode/delivery and delivery state), runs the normal
  termination there, then re-parks it, so it cannot corrupt the active
  document, flip its native/interim mode, or leave the parked one dead. An
  unknown composition is ignored.
- Full teardown: `OnUninitDocumentMgr` disposes the matching document only —
  the active document via `DisposeActiveDocument` or one parked document via
  `DisposeDocState`. `DisposeActiveDocument`/`DisposeDocState` end host
  compositions (explicit teardown commits the buffered word; retention-cap
  eviction passes `discardComposition` and ends it empty instead), settle
  pending FE25 rounds as `UNKNOWN` preserving `sd`,
  discard pending interim state and clear delivery state; `DisposeRetainedDocs`
  loops over all parked states on destruction, `Deactivate` and config apply.
  `ApplyConfigStore` calls `ResetActiveForRebuild(true)` to settle pending
  rounds as `mode-switched` before dropping any queued interim candidate drain
  silently, end the active composition, flush its word, clear active delivery
  and `cand_->Close()` also cancels the process-global legacy list/session even
  when no conversion object exists, before disposing retained states and
  rebuilding the layer. `Deactivate` disposes the active document first (unadvising the sinks),
  then retained documents, before shutting down the shared suggestion session;
  a retained-document disposal does not resume pending active delivery when no
  active document remains.
- Returning through a different top context of the same document reconciles
  `lastCtx_` (`ReconcileRestoredContext`): pending work for the old context is
  discarded, the word is captured, and the parked state adopts the new context.
  `HunminCandidates` clears its cached suggestion view (`suggestPic_`) on park
  and context change and revalidates it against `LastCtx()` on refresh, window
  update and choose, so a restored suggestion anchors to the reconciled view.
- `DeliveryState` saves/restores the HWND along with PID/TID; `ResolveControl`
  rejects a reused window handle whose PID/TID differs. It also carries the
  pending write's #509 restore-only settlement bit, so a consumed BackSpace
  parked across a document switch neither leaks into another document's
  settlement nor loses its own bit on return. The interim write timer is owned
  by a per-delivery hidden message window rather than a process-global writer
  pointer and thread timer id.
- Legacy Hanja candidate list/session isolation uses the shared
  `hunmin_suggest_state_save/restore/free` API (see below) for parked
  documents, because `candidate_tables.c` keeps the legacy list/session in one
  process-wide `g_list`/`g_session`. `HunminCandidates::SaveLegacyState`/
  `RestoreLegacyState` also swap that state with the active flow inside
  `ExchangeActiveDoc`, so disposing parked A restores A's own (possibly empty)
  legacy state for its teardown and then restores active B's list/session
  unchanged. If B is temporarily unfocused (`parked_` true), its snapshot is
  kept until `ResumeFromInactive` actually unparks on focus return; a parked
  flow with no snapshot cancels any stale global state on restore. `Close()`
  also ends the process-global legacy list/session (not only an allocated
  conversion), so config reset cannot let retained-document disposal re-capture
  stale prefix/list state while active B is unfocused.
- Tests: `tsf-passthrough-test.cpp`, `tsf-suggestion-test.cpp`,
  `tsf-legacy-test.cpp` (tier-F1 default and `HUNMIN_SUGGESTION_RECORD=ON`),
  including parked Hanja-list teardown/termination isolation (focused and
  temporarily unfocused, list and prefix-session step), config-reset legacy
  state clearing with focused/unfocused active B plus a retained document,
  active config-apply composition end and queued-drain `mode-switched`
  settlement, mixed classic/modern
  parked-termination isolation, active pending interim cancellation at
  Deactivate, parked restore-only settlement-bit isolation across documents
  (#509/FE23), retention-cap eviction discarding the evicted composition and
  settling its FE25 round `UNKNOWN`, and same-document view-switch suggestion
  context reconciliation, and the earlier focus/lifecycle cases.

### Shared legacy candidate state API

`libhunmin/src/candidate_tables.c` keeps the built-in legacy Hanja suggest
graph in process-global `g_list`/`g_session`; per-editor parking requires the
active editor's state not to be overwritten by another editor. New append-only
exported functions (also added to `libhunmin/tests/abi/symbols.txt` and
`symbols-suggestion.txt`):

- `hunmin_suggest_state_save(hunmin_ctx *)` — copies the ctx's legacy suggest
  list and session into an opaque owned snapshot;
- `hunmin_suggest_state_restore(hunmin_ctx *, const hunmin_suggest_state *)` —
  replaces the ctx's legacy list/session from the snapshot;
- `hunmin_suggest_state_free(hunmin_suggest_state *)`.

TSF `HunminCandidates`, fcitx5 `HunminState` and IBus `hunmin_state` save on
park/focus-out and restore (or cancel) on return; explicit reset/free releases
the snapshot. This keeps the legacy candidate list per document/context without
duplicating the table logic in adapters.

### fcitx5 (`HunminState`)

- fcitx5 core's `InputContextFocusOut` commit watcher would commit
  `clientPreedit().toStringForCommit()` unless `ClientUnfocusCommit` or the
  text carries `DontCommit`. `updateUI()` now marks the client preedit with
  `TextFormatFlag::DontCommit` when the client preedit capability is used.
- `focusSuspend()` on `InputContextFocusOut` saves the legacy suggest snapshot
  and clears only the published client/panel preedit, candidate list and
  auxDown (unless built with comment support); the layer, #509 snapshots,
  conversion/candidate state, context ring and pending round stay in the
  per-InputContext `HunminState`.
- `focusResume()` on `InputContextFocusIn` restores (or cancels) the legacy
  suggest snapshot, republishes the candidate list when open and calls
  `updateUI()` to republish preedit/aux presentation.
- Explicit `reset`/non-FocusOut deactivate still uses `focusChange()` (settle
  open round, commit word, clear context ring, reset layer) and clears the
  legacy snapshot; `activate` for non-FocusIn events resets as a fresh IM
  start. Secure bypass/teardown is unchanged.
- Tests added in `frontends/fcitx5/test/testhunmin.cpp` (D1: two contexts
  isolated, BackSpace continuation, candidate selection on return) and
  `testhunminui.cpp` (D2: preedit isolation, snapshot pop, F9 list hidden while
  unfocused and selectable after return).

### IBus (`hunmin_state`, `hunmin_engine`)

- `hunmin_focus_out` flushes the in-flight word to the outgoing client and resets
  layer/snapshots/candidate/context (`hunmin_state_flush()` then
  `hunmin_state_reset()`); `hunmin_focus_in` resets any orphaned state without
  committing it to the new client and republishes only the mode label. This is the
  safe boundary because the global engine shares one `hunmin_state` across clients
  and the IBus 1.5.26 floor has no client identity on `focus_in` (the D3 candidate
  lane measured `kfs{F9}{Return}` as `TEXT:간간` under park/restore).
- `hunmin_reset` and `hunmin_disable` (IM deactivation) share the same
  flush+reset helper as `focus_out`; secure content-type entry continues to reset
  silently without committing.
- `hunmin_ibus_engine_dispose` frees the engine state; the shared candidate
  frontend settles any open FE25 round as `unknown` before freeing, and only the
  last live engine shuts down the process suggestion hook.
- Tests updated/added in `frontends/ibus/test/test_state.cpp` and
  `test_engine_ui.cpp` (reset/disable flush+reset, focus_out/focus_in boundary,
  candidate/round isolation, dispose settlement).

## Files changed

- Android: `EditorSessionStore.kt`, `CandidateLifecycle.kt`,
  `HunminAdapter.kt`, `HunminInputMethodService.kt`, and new/updated tests under
  `frontends/android/app/src/test/java/org/hunmin/ime/`.
- TSF: `tsf.h`, `tsf.cpp`, `composition.cpp`, `keydispatch.cpp`, `candidates.cpp`,
  `delivery.cpp`, test mocks and tests in `frontends/tsf/test/`.
- Shared: `libhunmin/include/hunmin.h`, `libhunmin/src/candidate_tables.c`,
  `libhunmin/tests/abi/symbols*.txt`.
- Linux frontends: `frontends/fcitx5/src/hunminadapter.cpp` and tests;
  `frontends/ibus/src/hunmin_state.{h,c}`, `hunmin_engine.c` and tests.
- Requirements/design/docs: `docs/SPEC-FRONTEND.md` (FE23 current state),
  `docs/SPEC-TSF.md` (duplicate focus section removed), `docs/REQ-MAP.md`
  (duplicate requirement row removed, FE23 row updated), `docs/DESIGN-FRONTEND.md` §8.6, `DESIGN-ANDROID-CANDIDATE.md`
  §3.3, `DESIGN-TSF-CANDIDATE.md`, `DESIGN-LINUX-CANDIDATE.md`,
  `DESIGN-BACKSPACE-SNAPSHOT.md` §4.6, `WINDOWS-TSF-BUFFERING.md`,
  `IMPLEMENTATION-512.md`, and the remaining FE23 prose references.

## Validation and limits

Measured on this Windows host:

- MinGW `ctest --test-dir build-mingw -j16 -LE slow -E '^engine-android-e2e$'`:
  134/134 passed, 5 skipped (`candidate-public-reproduction`, `keymap-fixture`,
  `align-16k`, `builds-fcitx5-addon`, `modes-corpus-selfcheck`).
- TSF tier-F1: default 26/26 passed; `HUNMIN_SUGGESTION_RECORD=ON` 26/26 passed.
- Android tier E1 via `tools/android-unit.sh` with an absolute `HUNMIN_BUILD_DIR`:
  389/389 passed.
- `docs-lint`: 0 errors, 8 pre-existing glossary warnings; `req-map-check`: all
  116 rows resolve; `golden-checksums --check`: 11 ref golden files match;
  `git diff --check`: clean.

Not run on this Windows host (no Linux fcitx5/ibus libraries; native suites are
Linux-only):

```sh
cmake -S . -B build-518 -G "Unix Makefiles"
cmake --build build-518 -j12 --target testhunmin testhunminui testhunminibusstate testhunminibusui
cd build-518 && ctest --output-on-failure -R '^(engine-d1-fcitx5|engine-d2-ui|engine-d1-ibus|engine-d2-ibus-ui)$'

cmake -S . -B build-518-record -G "Unix Makefiles" -DHUNMIN_SUGGESTION_RECORD=ON
cmake --build build-518-record -j12 --target testhunmin testhunminui testhunminibusstate testhunminibusui
cd build-518-record && ctest --output-on-failure -R '^(engine-d1-fcitx5|engine-d2-ui|engine-d1-ibus|engine-d2-ibus-ui)$'
```

Use `xvfb-run -a dbus-run-session -- ctest ...` if the Linux host has no display
or session bus. Linux device/live host replay of real app switches remains
`[device]`/`[person]` and unverified here.
