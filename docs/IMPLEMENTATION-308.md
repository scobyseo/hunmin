# Implementation record — provisional UI/display trial for #308

Status: trial implementation on branch `task/308-confidence-trial`
(2026-12-21), refs #308, #456. **This is a provisional default/display trial
offered to the maintainer to use and report on how recommendations feel; it is
not a #308 ruling and decides no show/select policy.** No layout data, shared
FE25 record schema, ring schema, requirement text or maintainer verdict is
changed. No raw text, personal log or corpus is added; the only new fixture is
the synthetic numeric confidence vector table.

## Defaults (trial, not a ruling)

- Engine `candidate_shown_max` default is 2 (range remains 1..8):
  `libhunmin/src/candidate.c`, documented in `libhunmin/include/hunmin.h` and
  `docs/DESIGN-CANDIDATE-MODEL.md` §11.2.
- TSF `HUNMIN_TSF_CANDIDATE_DISPLAY_MAX` / `display_max` default is 2
  (`frontends/tsf/src/tsf.cpp`, fallback in `candidates.cpp`).
- fcitx5 `CandidateMax` default is 2 (`frontends/fcitx5/src/config.h`); IBus
  GSettings `candidate-max` default is 2
  (`frontends/ibus/schema/org.freedesktop.ibus.engine.hunmin.gschema.xml`) and
  the state fallback matches (`frontends/ibus/src/hunmin_state.c`); the shared
  candidate frontend fallback max is 2
  (`frontends/common/candidate/candidate_frontend.c`).
- Android `HunminAdapter.candidateShownMax()` fallback is 2
  (`frontends/android/app/src/main/java/org/hunmin/ime/HunminAdapter.kt`).
- `candidate_show_exact` remains 0; margins, selection key, no-auto-apply and
  all other provisional policy values are unchanged.

## Provisional relative confidence (definition, display and trace)

Honest label: **relative confidence among the shown candidates** for this
round. It is uncalibrated, not a probability, and computed only for display;
it never ranks, guards `candidate_choose`, changes outcomes or filters entries.
Exact formula (identical C/C++, Kotlin and Python implementations; shared
vectors in `tests/suggestion/confidence-vectors.json`):

1. `sc_i = round_half_away_from_zero(score_i * 1000000)` saturated int32 —
   the same integer micro-unit scalar already written to FE25 `sc` (the scalar
   conversion in TSF/Android was aligned to round half away from zero).
2. Stable softmax over the shown candidates only, using those integers:
   `e_i = exp((sc_i - max(sc)) / 1000000)`, `p_i = e_i / sum_j e_j`.
3. `pct_i = clamp(round_half_away_from_zero(p_i * 100), 0, 100)` followed by
   `%`. Independent rounding may make the shown percentages sum to 99/100/101.
4. With fewer than two shown candidates (single row or empty/suppressed list)
   no percentage is shown. Non-finite scores fail closed to no percentage.

Where it is shown:

- **TSF candidate window:** each suggestion row appends ` NN%` after the word
  (e.g. `1. 가나 73%`); the row click still matches the bare candidate word and
  `HunminCandWindow` measures the full line for width. Snapshot adds
  `suggestConfidencePct` and `suggestDisplayRows` for tests.
- **fcitx5/IBus shared candidate view:** FE24 row `detail` is `NN%` (empty
  when fewer than two shown); fcitx5 comment and IBus auxiliary detail surface
  it as before. Hanja gloss rows are unchanged.
- **Android:** `ShownCandidate` carries `confidencePct: Int?`; the chip text
  and content description are `word NN%` (or `word` when null).
- **Trace/report:** FE25 record schema v1 is unchanged — the ring still stores
  per-candidate `sc` only (no schema bump; no raw text). `tools/suggestion-record.py`
  (`TOOL_VERSION` 3) derives the same percentage from each shown round's
  recorded `sc` and emits count-only `confidence_stats` in `report.json` and
  `meta.json` (and a p50 in the human summary): `formula`
  `relative-shown-softmax-v1`, round counts, `candidates_scored`, buckets
  `candidate_pct`, `top1_pct`, `selected_pct` and `by_outcome`, each
  `{count,min,p50,p90,p99,max,mean}` (or `{count}` when empty). Existing report
  keys are preserved; schema/reader tests validate the new allowlist shapes.

## Files

- Shared C helper: `frontends/common/candidate/candidate_confidence.h`.
- Engine: `libhunmin/src/candidate.c`, `libhunmin/include/hunmin.h`,
  `libhunmin/tests/candidate-model-test.cpp`.
- Linux common/frontends: `frontends/common/candidate/candidate_frontend.c`,
  `frontends/fcitx5/src/config.h`, `frontends/ibus/src/hunmin_state.c`,
  IBus schema, related tests (`libhunmin/tests/candidate-frontend-test.c`,
  fcitx5/IBus tests).
- TSF: `frontends/tsf/src/candidates.cpp`, `frontends/tsf/src/tsf.cpp`,
  `frontends/tsf/src/tsf.h`, `frontends/tsf/test/tsf-suggestion-test.cpp`.
- Android: `CandidateSurface.kt`, `KeypadView.kt`, `HunminAdapter.kt`,
  `SuggestionMapping.kt`, `CandidateSurfaceTest.kt`, `SuggestionMappingTest.kt`.
- Reader/schema: `tools/suggestion-record.py`, `tools/suggestion_schema.py`.
- Fixture/tests: `tests/suggestion/confidence-vectors.json`,
  `cmake/HunminSuggestionTests.cmake` (cJSON added to the existing
  `candidate-frontend-test` target; no new ctest registration).
- Docs: `DESIGN-CANDIDATE-MODEL.md` §6.1/§11.2, `DESIGN-TSF-CANDIDATE.md`,
  `DESIGN-LINUX-CANDIDATE.md`, `DESIGN-ANDROID-CANDIDATE.md`,
  `DESIGN-SUGGESTION-RECORD.md`, `WINDOWS-TSF-CONFIG.md`, `REQ-MAP.md` (KP27
  status wording only), this record.

## Verification measured on this Windows host

- Engine + tests (llvm-mingw `build-mingw`, `-DHUNMIN_SUGGESTION_RECORD=ON`):
  build passed; `ctest --test-dir build-mingw -j16 -LE slow` **133/133 passed**
  (7 environment-gated skips: candidate-public-reproduction, keymap-fixture,
  android-goldens, android-e2e, align-16k, builds-fcitx5-addon,
  modes-corpus-selfcheck), including `engine-candidate-model`,
  `candidate-frontend`, `suggestion-record-selfcheck`,
  `suggestion-record-vector`, `schema-contract`, `req-map`,
  `candidate-fixture-check`, `frontend-invariants`.
- Android tier E1 (`HUNMIN_BUILD_DIR` absolute `build-mingw`,
  `bash tools/android-unit.sh`): **325/325 passed** (includes shared
  confidence vectors and `SuggestionMappingTest` negative-half rounding).
- TSF tier F1 (MSVC, static engine, `HUNMIN_SUGGESTION_RECORD=ON`):
  **26/26 passed**; default OFF build also **26/26 passed** and
  `tools/check-suggestion-optout.py` on the OFF DLL reported clean.
- Static/selfchecks: `pyright tools/suggestion-record.py tools/suggestion_schema.py`
  **0 errors**; `tools/docs-lint.py` 0 errors (8 pre-existing warnings);
  `tools/wiki-lint.py` 0 errors; `tools/req-map-check.py` all 115 rows resolve;
  `tools/doctor.py libhunmin/data` 0 errors (11 pre-existing duplicate warnings);
  `tools/suggestion-record.py --selfcheck`, `tools/tsf-candidate-latency.py
  --selfcheck`, `tools/touch-geometry.py --selfcheck`,
  `tools/check-frontend-invariants.py` passed; `py_compile` passed.

## Deviations / not measured here

- fcitx5/IBus binaries cannot be built on this Windows host (no Linux
  toolchain/Fcitx5Core/IBus here), so the Linux source and test edits were not
  compiled or run locally; the shared C header and frontend logic are compiled
  by the `candidate-frontend` test, and the paired Linux environment remains
  the place to build/run `engine-d2-ui`/`engine-d1-ibus`/`engine-d2-ibus-ui`.
- Direct `tools/android-e2e.sh` / `android-golden-check.sh` were not run (per
  task). The full `ctest --test-dir build-mingw -j16 -LE slow` run did execute
  the already-registered `engine-android-espresso` entry automatically (it
  passed, 83 s); the AVD process it started was cleaned up afterwards. Chip
  rendering on a device and popup width in a live TSF host remain
  `[device]`/`[person]` observations.
- The percentages are provisional and uncalibrated; calibrating them from live
  FE25 records remains future work. The exact displayed values can change if
  `candidate_show_exact`/shown count changes because the softmax is over the
  shown set only (not over the full engine list).
