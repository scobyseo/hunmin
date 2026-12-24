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

# Selection-key implementation record (issue #308)

Status: implemented 2026-12-25 on `task/308-candidate-select-keys` (on top of
the approved requirement/design commits through `aabf561`). This record covers
the configurable candidate selection-key contract in
`docs/DESIGN-CANDIDATE-MODEL.md` §2.7 and the 2026-12-25 FE24/FE25 amendments;
the earlier trial-display section above remains the record of that provisional
trial. Ring records v1/v2 are unchanged and still carry no option fields.

## Implemented

- **Engine (`libhunmin/`):**
  - `candidate_digit_select` removed: `set_option`/`get_option` return false,
    the internal `digit_select` field/default/calls are gone, and no digit or
    Space key is claimed by default.
  - Per-rank routing-only options `candidate_select_key_0..7` /
    `candidate_select_shift_0..7` with defaults F1/F2 for displayed ranks 0/1
    and ranks 2..7 unbound; canonical printable US base validation (including
    explicit digits and Space per ruling B), F1..F12 named codes
    (`0x100 + hunmin_key_id`), exact Shift predicate (`ev->shift` or
    `mods & HUNMIN_MOD_SHIFT`), duplicate lowest-rank resolution and rank /
    shown-list gating. Every selection option, including the deprecated legacy
    cursor `candidate_select_key`/`candidate_select_shift`, returns before
    `hm_cand_invalidate` and reads back with `get_option`.
  - `HUNMIN_KEY_F1 = 9` .. `HUNMIN_KEY_F12 = 20` appended to `hunmin_key_id`
    (ABI append-only); named matching is by id only with `ev->base` ignored.
  - `hunmin_buffered_preedit_candidate_select_target` enforces the current,
    non-empty, open/non-suspended, non-chord, TEXT-or-named-F event gates,
    checks rank bindings before the legacy cursor sentinel
    `HUNMIN_CANDIDATE_SELECT_CURSOR (-2)` (TEXT guard for character/legacy
    bindings), and reads only displayed ranks.
  - Append-only `hunmin_ctx_candidate_data_status(ctx, surface, layout)` added
    with closed `HUNMIN_CANDIDATE_DATA_*` enum (READY / core missing-broken /
    pair missing-broken / error), cached per context with bounded probes;
    recorded in both ABI symbol lists.
- **Shared key representation/config (`frontends/common/candidate/`):**
  `candidate_select_keys.{h,c}` provides the canonical US printable
  `(base, shift)` normalizer (uppercase and shifted punctuation table),
  eight-slot canonical list parser/validator/formatter (max 103 chars / 104
  bytes including NUL, `Shift+` support, no uppercase/non-US/non-ASCII,
  duplicate or overflow), default `F1,F2,,,,,,`, and layer apply helper.
  - `candidate_frontend` gained
    `hunmin_candidate_frontend_set_select_keys`/`_select_keys`; valid values map
    to the bound layer's rank options, invalid/empty values fall closed to the
    default. `apply_options` no longer sets the removed digit option.
- **TSF:** `HunminTsfConfig.candidateSelectKeys[128]` dedicated loader/saver
  (`CandidateSelectKeys` registry value; `HUNMIN_TSF_CANDIDATE_SELECT_KEYS` env
  > registry > default; empty/invalid/over-cap fallback; save validates
  NUL/canonical cap and returns FALSE rather than truncating); dedicated
  `candidate_select_keys_` field reapplied in `RebuildLayer`; `VkToKeyId` maps
  VK_F1..F12 and `MakeKeyEvent`/`VkToBase` force `base=0` for them; legacy env
  overrides remain internal/test compatibility.
- **fcitx5:** `HunminConfig` option `CandidateSelectKeys` (default
  `F1,F2,,,,,,`), validated through the shared codec on apply with warning and
  default fallback; F1..F12 sym mapping; shared printable normalization;
  legacy cursor option not exposed.
- **IBus:** GSettings key `candidate-select-keys` (type `s`, default
  `F1,F2,,,,,,`), store validation/rejection + default fallback, state
  `hunmin_state_set_candidate_select_keys`/`_select_keys` apply action, F1..F12
  translation and shared printable normalization; legacy cursor option not
  exposed. `--print` exposes the row; full settings-window rows remain #498.
- **Android:** all layers (touch and hardware) zero all eight rank bindings and
  shifts and no longer set `candidate_digit_select`; no selection-key
  persistence/config or hardware selection surface (KP27).
- **FE25 tools:** `tools/suggestion_schema.py` now distinguishes the current
  five-key option shape (`candidate_shown_max`, `candidate_show_exact`,
  `candidate_min_margin_milli`, `candidate_select_keys`, `option_source`) from
  the legacy six-key shape (`candidate_select_key`, `candidate_digit_select`),
  validates legacy `candidate_digit_select` in report/meta/evidence paths,
  shares one complete-shape validator, detects/normalizes partial `--run-meta`
  objects (legacy-only -> legacy, current key -> current, common-only ->
  current, mixed -> reject; missing keys filled from shape defaults; current
  `candidate_select_keys` stays null while producer defaults use
  `F1,F2,,,,,,`), and rejects unknown/invalid grammars/over-cap values.
  `tools/suggestion-record.py` `TOOL_VERSION` bumped to 4, proposal options use
  the report's shape (current reports never target `candidate_digit_select`),
  and selfcheck covers shapes/grammar/partial merge; `linux-candidate-live.py`
  emits the current options with `candidate_select_keys: "F1,F2,,,,,,"`.

## Tests added/updated

- `engine-candidate-model`: option defaults/validation, removed digit option,
  codec/normalization vectors and 103-char cap, non-invalidating selection
  options, state-gated selection target (defaults F1/F2, explicit digit/Space,
  Shift, duplicate lowest-rank, dormant ranks, closed/stale/suspended/hidden,
  legacy cursor, named base ignored, Hangul OFF selection), and candidate-data
  status probes.
- `candidate-frontend`: shared setter/list mapping and invalid fallback,
  default F1/F2 event selection, explicit digit/Space selection, disabled and
  suspended unavailability; removed digit-trial assertions.
- TSF tier F1: config default/env/registry/invalid/empty/max-length/save-reject
  tests, default F1/F2 selection, configured digit/Space list, legacy env
  compatibility and named-F base guard, digit-unclaimed/boundary tests, secure
  F1/F2 unclaimed. Existing suggestion tests run under the documented
  `HUNMIN_SUGGESTION_INGEST=0` unbound-capture fixture environment so the ring
  retains the records they assert after choose/boundary.
- fcitx5/IBus: config option/GSettings round trip, rejection/default,
  translation vectors (uppercase, shifted punctuation, Space, digits, non-US,
  F1/F2 named ids), and D1/D2 selection plus legacy cursor/normalization tests
  (Linux source; not built on this Windows host).
- Android tier E1: `CandidateSurfaceTest.kt` asserts the removed digit option,
  zeroed rank bindings/shift on touch and hardware layers, and no callback on
  unbound digits/characters.

## Verification measured on this Windows host

- `cmake -S . -B build-mingw -G Ninja` (llvm-mingw) + `cmake --build build-mingw`:
  passed. Focused ctest (`engine-candidate-model`, `candidate-frontend`,
  `engine-key-rule`, `suggestion-record-selfcheck`,
  `suggestion-record-vector`, `schema-contract`, `req-map`): 7/7 passed.
  `sh tools/abi-check.sh build-mingw/libhunmin.dll libhunmin/tests/abi/symbols.txt`:
  `abi ok` (the ABI guard is not registered on a Windows configure).
- Full `ctest --test-dir build-mingw -j8 -LE slow`: **134/134 passed**, with
  7 environment-gated skips (`candidate-public-reproduction`, `keymap-fixture`,
  `engine-android-goldens`, `engine-android-e2e`, `align-16k`,
  `builds-fcitx5-addon`, `modes-corpus-selfcheck`). `engine-android-espresso`
  ran and passed; the earlier emulator package
  signature mismatch was cleared by uninstalling the stale test package on
  `emulator-5554`.
- `PYTHONUTF8=1 python3 tools/suggestion-record.py --selfcheck`: passed
  (including the expanded option shape/selection-key codec matrix).
- `HUNMIN_BUILD_DIR=<abs build-mingw> bash tools/android-unit.sh`:
  **336/336** tier E1 tests ran and passed.
- TSF MSVC tier F1 (`build-msvc` Release, `-DHUNMIN_SUGGESTION_RECORD=ON`):
  `ctest --test-dir build-msvc -C Release -j4 -R '^tsf'`: **26/26 passed**
  (24 mock-trace tests, `tsf-trace-writer`, and the merged `tsf-test`
  executable with all 161 cases). `tsf-trace-emit` was built as well.
- `pyright tools/`: 0 errors (2 pre-existing warnings).
  `tools/req-map-check.py` all 115 rows resolve; `tools/doctor.py
  libhunmin/data` 0 errors (11 pre-existing duplicate warnings);
  `tools/docs-lint.py --build-dir build-mingw` 0 errors;
  `tools/wiki-lint.py` 0 errors.
- `tools/ci-time-budget.sh build-mingw` on this Windows host reports
  **over budget** locally (inner loop 80.3 s vs 30 s, slow 360.0 s vs 60 s;
  suite -LE mutation 86.1 s). This host registers Android tier E1 and appears
  in the local slow/E2 counts that the script itself says differ from the
  runner; the added assertions extended existing targets (no new ctest
  registration) and the local overspend is dominated by host/emulator tiers
  not present on the Linux runner, not by a new target.
- fcitx5/IBus binaries and tests are not buildable on this Windows host (no
  Fcitx5Core/IBus toolchain); source edits and tests are present for the
  paired Linux environment. The live #498/FE26 framework/UI rows are
  intentionally not implemented here; `candidate_select_keys` descriptor
  mapping, dependency rows and full TSF/IBus/fcitx5 settings surfaces are the
  #498 handoff using the persistence/apply actions and read-back seam in this
  branch.
