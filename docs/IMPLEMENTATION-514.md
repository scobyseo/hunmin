# IMPLEMENTATION-514 — trailing space after FE24 candidate selection

Issue: #514. Requirement: `docs/SPEC-FRONTEND.md` §FE24 (2026-12-27 amendment).

## Maintainer direction

> "후보창에서 후보를 선택하면 후보 문자열 다음에 스페이스가 붙어야 해. 지금은
> 스페이스 없이 commit되어서 스페이스를 추가로 눌러야 하는데, 이게 꽤 성가셔."

Choosing a FE24 candidate now delivers the chosen candidate text followed by exactly
one ASCII space (`U+0020`). The candidate identity, ranking, confidence and FE25
hashes/outcomes are unchanged; the space is delivered text only, not a key event.

## Layer and implementation

The failure was in the shared engine candidate-selection delivery, not in one
frontend: `hm_cand_choose_text()` computed the replacement remainder, and
`hunmin_buffered_preedit_candidate_choose()` returned that text unchanged as
`out.commit` (and set the layer's `delivered` string to it). All four frontends
commit `out.commit` directly (TSF `ChooseSuggestion`, Android
`chooseCandidate`/`deliverCandidateText`, the shared fcitx5/IBus candidate frontend and
their keystroke select paths), so appending the space at the engine boundary gives
one behavior everywhere (FE11).

`libhunmin/src/candidate.c` now builds the delivery buffer as the replacement
remainder plus one `U+0020` after `hm_cand_choose_text()` succeeds:

- ordinary word-mode choice: candidate + space (`"가나 "`);
- FE5/FE18 delivered-prefix choice: remainder + space, so the client's final text is
  the full candidate plus one space (`"가"` delivered + `"나 "` remainder);
- empty remainder after a delivered prefix: the committed text is the single space;
- stale/failed choice: returns 0 and commits nothing (including no space);
- `hm_cand_on_choose_done(l, full)` still receives the unsuffixed candidate for the
  context ring; FE25 candidate text/hashes and the selected-kept boundary behavior
  are unchanged.

TSF's `ChooseSuggestion` delivers `out.commit` (with the space) through
`ApplyChosenCandidate`, but strips that one trailing space from the FE25
`round_boundary` final-word capture so outcome settlement keeps the unsuffixed
candidate/remainder text. Android delivers `choice.text` (with the space) and
settles FE25 from the round handle/tap as before; the shared fcitx5/IBus candidate
frontend never feeds `out.commit` into FE25 settlement.

Hanja/FE21 conversion and `hunmin_suggest_*` selection remain on their separate path
and are unchanged.

## Files changed

- `libhunmin/src/candidate.c` — append one ASCII space to the `out.commit`/delivered
  replacement in `hunmin_buffered_preedit_candidate_choose`.
- `libhunmin/include/hunmin.h` — document the trailing space on `candidate_choose`.
- `docs/SPEC-FRONTEND.md` — dated FE24 amendment.
- `docs/DESIGN-CANDIDATE-MODEL.md` — API selection row and §2.4 replacement/FE25
  final-word capture records commit + trailing space.
- `docs/DESIGN-AUTOSWITCH-CANDIDATES.md`, `docs/DESIGN-LINUX-CANDIDATE.md`,
  `docs/DESIGN-TSF-CANDIDATE.md`, `docs/DESIGN-ANDROID-CANDIDATE.md`,
  `docs/DESIGN-MIXED-STEM-PARTICLE.md` — delivery/empty-remainder/FE25 capture prose
  aligned with the FE24 amendment.
- `frontends/tsf/src/candidates.cpp` — deliver the spaced text while keeping FE25
  round-boundary final-word capture unsuffixed.
- `frontends/android/app/src/main/java/org/hunmin/ime/HunminAdapter.kt` — comments
  describe the engine-delivered trailing space and stale choose committing nothing.
- Tests updated to the new contract, with explicit stale/failed no-space assertions:
  - `libhunmin/tests/candidate-model-test.cpp`
  - `libhunmin/tests/candidate-frontend-test.c`
  - `frontends/tsf/test/tsf-suggestion-test.cpp`
  - `frontends/android/app/src/test/java/org/hunmin/ime/CandidateSurfaceTest.kt`
  - `frontends/ibus/test/test_state.cpp`
  - `frontends/ibus/test/test_engine_ui.cpp`
  - `frontends/fcitx5/test/testhunminui.cpp`

## Verification

- MinGW worktree `build-mingw`:
  - `ctest -R '^(engine-candidate-model|candidate-frontend)$' --output-on-failure`:
    2/2 passed (`candidate-frontend`, `engine-candidate-model`).
  - `ctest --test-dir build-mingw -j16 -LE slow -E '^engine-android-e2e$'
    --output-on-failure`: 134/134 passed, 6 skipped
    (`candidate-public-reproduction`, `keymap-fixture`, `engine-android-goldens`,
    `align-16k`, `builds-fcitx5-addon`, `modes-corpus-selfcheck`). An unfiltered run
    reached `engine-android-e2e` and the 600 s command timeout expired without a
    result (the emulator E2E lane was not launched here).
- MSVC TSF default (`build-msvc`, Release):
  - `ctest -C Release -R '^tsf-test$' --output-on-failure`: `tsf-test` passed (33.37 s).
- MSVC TSF `HUNMIN_SUGGESTION_RECORD=ON` (`build-msvc-record`, Release):
  - `ctest -C Release -R '^tsf-test$' --output-on-failure`: `tsf-test` passed (86.07 s).
- Android E1 (`eval "$(hunmin-sdk-env)"`, `HUNMIN_BUILD_DIR=<worktree>/build-mingw`,
  `bash tools/android-unit.sh`): 376/376 passed.
- Document checks: `PYTHONUTF8=1 python3 tools/docs-lint.py --build-dir build-mingw`
  0 errors (8 pre-existing warnings); `PYTHONUTF8=1 python3 tools/req-map-check.py`
  all 117 rows resolve; `git diff --check` clean.
- fcitx5/IBus test expectations were updated in the tree; their Linux builds were not
  run on this Windows host (`builds-fcitx5-addon` skipped; CI/paired-Linux lane).

## Alternatives considered

- Append the space per frontend: rejected because four adapters would duplicate the
  same behavior and risk divergence (FE11).
- Append at input-method boundary handling instead of candidate selection: rejected
  because the requested action is specifically choosing a candidate; normal Space /
  boundary behavior must not change.
