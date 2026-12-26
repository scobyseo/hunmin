# Implementation record — FE18 per-key snapshot BackSpace restore (#509)

Status: implementation on branch `task/509-backspace-restore`, built on the
approved design and maintainer ruling "권고대로 진행." recorded in
`docs/DESIGN-BACKSPACE-SNAPSHOT.md` §8 and `docs/SPEC-FRONTEND.md`
§FE18/FE24/FE25. The 2026-12-26 per-syllable delivery-checkpoint ruling
(§8 addendum) is implemented in `engine-off-identity` and recorded in
`docs/SPEC-MODES.md#§ReqMode14` and `docs/TESTING.md`. No merge, push, issue
closure or requirement change was made.
The snapshot entry cap (512) and byte cap (96 KiB) stay provisional until the
measurement gate below is completed on the Android AVD and SM-S938N phone.

## Shared composing layer

- `libhunmin/src/buffered_preedit.c`: fixed-size POD `hm_snapshot` stack
  (`SNAPSHOT_MAX_ENTRIES = 512`, `SNAPSHOT_MAX_BYTES = 96 KiB`,
  `SNAPSHOT_ARRAY_HEADER_BYTES = 32`, compile-time fit assertion). Lazy growth
  uses `min(next_pow2(old_cap + 1), effective_max_entries)`, evicts the oldest
  frame at the cap, and sets layer-level monotonic `history_lost` on eviction or
  allocation failure. Storage is reused and freed with the layer.
- Records store only lengths/counters, engine `hm_buf_t`/`T`, pending
  `judged`, display counters + explicit `judge_epoch`, and candidate
  `nwkeys`/`keys_bad`/`prefix_len`/`prefix_valid`; bytes of the append-only
  word/state/key/prefix arrays are never copied. Pop truncates those arrays,
  restores pending `judged` independently of display options, adopts the
  current option display reset on epoch mismatch, rebuilds preedit from `b`/`T`
  without key replay, invalidates candidates/generation, and renders with
  `advance = false`.
- A consumed non-BackSpace composition key pushes its pre-key record; declined
  keys and boundaries clear/rebind the stack; zero-output/tier keys remain
  poppable. Delete-all cleanup runs only when the whole layer word is empty
  including candidate delivered prefix, applying the fresh-word reset; a
  non-empty delivered prefix is preserved. At clean depth 0 a further BackSpace
  declines/passes without boundary or candidate wipe; the unrecoverable-history
  fallback keeps the old deletion behavior and sets `keys_bad`/
  `keys_unreliable`.
- Delivery checkpoints reintroduced for syllable-unit commit, TSF interim
  `take_word()` and `word_cap` half flush: fixed delivered prefix, raw MODES
  key log cleared at baseline, pending `judged = -1`, display epoch current,
  depth-0 baseline and rebased restorable held frames, with `word_cap` flushed
  half never reassembled/judged. Empty `take_word()` is a true no-op preserving
  state/cache/stack. `candidate_context_clear` and `candidate_suspend` do not
  clear the stack; layout/mode/reset/external/choose/secure paths do.
  `judge_timing`/`judge_hold` setters increment `judge_epoch`, reset only
  display counters and preserve pending judged.
- `libhunmin/src/ic.c`: `hm_ic_restore_composition` restores `b`/`T` and
  rebuilds preedit.

## Candidate, frontend and FE25 hooks

- `libhunmin/src/candidate.c`: snapshot save/restore helpers for candidate word
  state; successful pops restore without `keys_bad`; fallback still marks it
  unreliable; candidate refresh recomputes restored state under current options.
- Shared candidate frontend (`frontends/common/candidate/candidate_frontend.{h,c}`):
  refresh-reason enum/API (`HUNMIN_CANDIDATE_REFRESH_RESTORED`,
  `hunmin_candidate_frontend_refresh_reason`,
  `hunmin_candidate_frontend_after_feed_reason`) suppresses writing a new
  pending FE25 round on a BackSpace-only refresh while settling the old round
  from the restored observed word and rendering the restored list.
- fcitx5 (`hunminadapter.cpp`) and IBus (`hunmin_state.c`) route consumed
  BackSpace `after_feed` through the restored reason; TSF routes
  `OnKeyDeliverySettled`/`RefreshSuggestion` with a restore flag, and
  `OnTestKeyDown`/`OnKeyDown` for `VK_BACK` use the shared
  `hunmin_buffered_preedit_peek_key` decision. TSF test-phase agreement tests
  cover pop, empty decline and unrecoverable fallback.
- Android `HunminInputMethodService.refreshCandidates` uses
  `candidateTypedWord()` (preserving observed `""` vs unobserved null), passes
  the restored observed word to FE25 settlement, skips a new offer round on a
  BackSpace-only touch refresh, and `CandidateLifecycle.settleDeleteUnit`
  preserves observed empty; `DeleteUnit` KEY/SYLLABLE/WORD/ALL branches match
  §4.5 and `syllableDeleteDelBound` is an input-key estimate (NFD jamo plus
  composition margin).
- TSF conformance harness: `trace-emit` models FE18 BackSpace snapshot pop and
  `trace-check.py` supports mode-specific `*.trace.<mode>.in/.gold` pairs for
  `dubeolsik-seosi` (native word composition vs interim `take_word` fixed
  prefix split), preserving per-mode expectations while keeping the shared
  input trace.

## Tests and fixtures updated/added

- `engine-buffered-preedit`: exact snapshot pop, zero-output/tier key pop,
  eviction/history_lost fail-closed fallback + clean reset, syllable delivery
  checkpoint, take_word checkpoint + empty no-op, judge_hold pop display,
  judge-option pending preservation; old FE18 lazy-restore walk becomes
  snapshot walk; WordSet syllable delivered-text reading expectation updated.
- `engine-candidate-model`: restored-state candidates, delete-all fresh word,
  context clear/suspend stack preservation, delivery/take_word/word_cap
  checkpoints preserving delivered prefix, FE25-observed tests update.
- `candidate-frontend`: restored candidate view, old-round settlement, no new
  round on BackSpace-only refresh, next key resumes recording.
- TSF `tsf-test` (flagged `HUNMIN_SUGGESTION_RECORD=ON` and default OFF
  standalone builds): BackSpace snapshot walk, test-phase VK_BACK agreement,
  FE25 settle-without-new-round + next-key offer, delete-all observed empty;
  win32 conformance traces updated for FE18 snapshot restore with per-delivery
  seosi expectations.
- Android tier E1: restored BackSpace candidate state, delete-unit observed
  empty, input-key delete bound, JNI engine snapshot tests.
- `ReqMode8`/`ReqMode10`: restored-state judgement tests and existing guards.
- `engine-off-identity` (`tools/sim.c --off-check`): added the feature-absent
  per-syllable driver; after a BackSpace over a syllable delivery checkpoint the
  OFF per-syllable layer is compared against that feature-absent per-syllable
  layer, while engine byte-for-byte identity is retained through keys before the
  delivery-checkpoint BackSpace and in non-checkpoint cases.

## Measurements (provisional cap gate)

Host: Windows x86-64, LLVM-MinGW Clang 23.1.3, `build-mingw`, C11. Probe:
`tools/backspace-snapshot-measure.c` against `build-mingw/libhunmin_static.a`
(`cc -O2 -Ilibhunmin/include -Ilibhunmin/src -Ithird_party/cJSON
tools/backspace-snapshot-measure.c build-mingw/libhunmin_static.a -lstdc++`).

```text
sizeof(hm_snapshot)=152
effective_max_entries=512
snapshot_array_bytes_at_cap=77824
sizeof(hunmin_buffered_preedit)=328
cap_growth 256 -> 512 alloc=77856 transient=116800
after_513 depth=512 snapcap=512 history_lost=1 live_snapshot_bytes=77824 peak_alloc=77856 peak_realloc_transient=116800
push_avg_us_per_key=2.3952
pop_avg_us_per_key=0.1347
```

The byte cap's derived limit is 645 entries, so the entry cap 512 binds;
steady-state array at cap is 77,824 B (within 96 KiB including 32 B header),
and the last doubling realloc transient is 116,800 B (measured, not hidden as
steady-state). The average process_key push includes engine/word work on a
512-key no-cap word; pop is a single snapshot restore plus layer invalidation.

**Not measured / environment-bound gate:** Android AVD (`hunmin-e2e`,
x86_64) and Samsung SM-S938N device snapshot sizeof/cap/timing/high-water
measurement — no device attached (`adb devices` empty) and the AVD was not
booted in this session; the caps remain provisional until those hosts are
measured. Also not run here: paired Linux fcitx5/IBus tiers
(`engine-d1-fcitx5`, `engine-d1-ibus`, UI tiers), live TSF host/Notepad rounds,
and emulator E2E/Espresso (ctest registrations spawn-fail on this host
baseline). Android JVM tier E1 uses the host JNI shim and passed; it does not
measure device memory.

## Commands run and results

- `cmake -S . -B build-mingw -G Ninja -DCMAKE_C_COMPILER=C:/llvm-mingw-20261006-msvcrt-x86_64/bin/gcc.exe
  -DCMAKE_CXX_COMPILER=C:/llvm-mingw-20261006-msvcrt-x86_64/bin/g++.exe`
  + `cmake --build build-mingw` — pass (LLVM-MinGW Clang 23.1.3).
- `ctest --test-dir build-mingw -j16 -LE slow -E
  'engine-android-e2e|engine-android-espresso' --output-on-failure` —
  133/133 pass. The two excluded E2 registrations are the documented host
  baseline failures (ctest E2 spawn/boot environment). A full `-LE slow` run
  reaches the same two environment-bound tests and hangs/baseline-fails on
  this host; it is not claimed as green.
- Targeted: `ctest --test-dir build-mingw -R
  'engine-buffered-preedit|engine-candidate-model|engine-golden-judgement|engine-wordset'`
  — 4/4 pass.
- `./build-mingw/candidate-frontend-test.exe` — `candidate-frontend-test: ok`.
- TSF standalone (MSVC 19.44, `build-msvc` static lib):
  flagged `HUNMIN_SUGGESTION_RECORD=ON` and default OFF builds, `ctest -L
  tier-F1` — 26/26 pass each (conformance native/interim, trace writer,
  `tsf-test`, including the new test-phase VK_BACK pop/decline/fallback
  agreement test).
- Android E1: `eval "$(hunmin-sdk-env)"; HUNMIN_BUILD_DIR=<worktree>/build-mingw
  bash tools/android-unit.sh` — `PASS: 368/368 tier E1 tests ran and passed`.
- `PYTHONUTF8=1 python3 tools/req-map-check.py --build-dir build-mingw` —
  `all 117 row(s) resolve`; `tools/docs-lint.py --build-dir build-mingw` —
  0 errors (8 pre-existing glossary warnings); `tools/wiki-lint.py` — 0 errors;
  `tools/doctor.py libhunmin/data` — 0 errors; `tools/golden-checksums.py
  --check` — 11/11 ref-*.jsonl match; `tools/check-frontend-invariants.py` —
  all invariants hold.
- 2026-12-26 resume after the per-syllable ruling: incremental
  `cmake --build build-mingw` pass; direct
  `./build-mingw/hunmin-sim.exe --data libhunmin/data --off-check
  tests/golden/*.jsonl tests/conformance/x11/*.trace.in` — 83/83 files, 12075
  keys, 38554 comparisons, exit 0; focused
  `ctest --test-dir build-mingw -R
  'engine-off-identity|engine-golden-case-dubeolsik|engine-buffered-preedit|engine-candidate-model|engine-golden-judgement|engine-wordset'
  --output-on-failure` — 6/6 pass; `req-map-check.py --build-dir build-mingw` —
  all 117 rows resolve; `docs-lint.py --build-dir build-mingw` — 0 errors (8
  pre-existing warnings); `wiki-lint.py` — 0 errors (83 advisory).
- Budget measurement (manual equivalent because `tools/ci-time-budget.sh`
  includes the environment-bound E2 registration): inner loop
  `ctest -j16 -LE slow -E 'engine-android-e2e|engine-android-espresso'` —
  29.76 s (budget 30 s; includes the new tests); slow tier excluding the
  host-blocked Android mutation/E1 registrations — docs-lint 8.36 s etc.
  `tools/ci-time-budget.sh build-mingw` itself was not completed because the
  E2 registration blocks the inner-loop ctest on this host.
- **Prior conflict (recorded before the 2026-12-26 ruling; resolved below):**
  slow-tier `engine-off-identity` failed on `tests/golden/case-dubeolsik.jsonl`
  lines 106-110 at the per-syllable policy BackSpace: the approved FE18
  2026-12-26 syllable delivery checkpoint fixes the delivered prefix, so the
  layer differs from the engine jamo-deletion path (`../가` vs `../가ㄱ`), while
  `docs/SPEC-MODES.md` ReqMode14 still said the per-syllable policy stays the
  exact engine oracle. At that point ReqMode14 and the off-identity verification
  were left unmodified.
- **x11/IBus conformance trace (2026-12-26 CI follow-up):** the per-syllable
  `tests/conformance/x11/case-dubeolsik.trace.in`/`.trace.gold` pair was updated at
  the `rkrk` delivery-checkpoint BackSpace to the layer's ruled behavior (empty
  preedit after popping the new in-flight frame, then declined/passed); it records
  the FE18 delivered-prefix exception instead of the engine-only `ㄱ` deletion path.
  `docs/trace-spec.md` records the same exception.
- **Resolved 2026-12-26 by maintainer ruling:** the maintainer ruled that the
  delivered-prefix exception applies to per-syllable delivery checkpoints too
  (verbatim: "2 -> A 이미 비슷한 이야기를 전에 했는데, 단어 버퍼를 쓰겠다는 건 다른
  불편을 감수하고 작은 변환 같은 기능을 쓰겠다는 거거든. 그러니까 이런 것들은
  예외로 처리를 해야지."). `docs/SPEC-MODES.md#§ReqMode14` and
  `docs/TESTING.md` now record the ruling; `tools/sim.c` compares the
  per-syllable OFF layer against its feature-absent layer after a
  delivery-checkpoint BackSpace while retaining engine byte-for-byte identity
  through pre-checkpoint keys and non-checkpoint cases. Focused results:
  `ctest --test-dir build-mingw -R '^engine-off-identity$' --output-on-failure`
  passed (1/1; `case-dubeolsik` reported OK, 107 keys) and
  `ctest --test-dir build-mingw -R
  'engine-golden-case-dubeolsik|engine-buffered-preedit|engine-candidate-model|engine-golden-judgement|engine-wordset'`
  passed (see final command record below).

## Environment / toolchain notes

The worktree started without build directories. MinGW core configured with
LLVM-MinGW 23.1.3 at `C:/llvm-mingw-20261006-msvcrt-x86_64`; TSF built with
Visual Studio 2022 Build Tools and `HUNMIN_STATIC_LIB` pointing at the
worktree's `build-msvc/Release/hunmin_static.lib` (root configure initially
did not find the static lib before it was built, so TSF was built standalone as
the design documented). Android E1 needed `eval "$(hunmin-sdk-env)"` and an
absolute `C:/...` `HUNMIN_BUILD_DIR`.
