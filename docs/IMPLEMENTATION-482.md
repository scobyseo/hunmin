# IMPLEMENTATION-482 — frontends for shared candidates (phase 2A)

Implementation record for issue #482, phase 2A: Linux shared glue, fcitx5, IBus
and Windows TSF. Design authority is `docs/DESIGN-AUTOSWITCH-CANDIDATES.md`
revision 6 (§5/§6/§13); requirements are `docs/SPEC-FRONTEND.md` FE24/FE25 and
`docs/SPEC-MODES.md` ReqMode8. Android/JNI is phase 2B and is not implemented
here.

## Shared glue (`frontends/common/candidate`, `frontends/common/suggestion`)

- `candidate_frontend.c` uses the engine shown accessors
  (`candidate_shown_count`/`candidate_shown_index`) as the single display/tap/
  rank mapping. It applies `candidate_shown_max` from the display row,
  `candidate_show_exact=0`, `candidate_max=max(5, shown_max)` (up to 8) and
  `candidate_digit_select=1`, and no longer maps the display cap to
  `candidate_max`.
- View rows and FE25 `rk`/`on` are built only from shown rows; every shown row
  carries confidence detail from `candidate_confidence` (single shown = 100%,
  `relative-shown-softmax-v2`).
- Selection: tap/click maps through the view's engine index; event selection
  uses `candidate_select_target` (digits 1/2 and configured key cursor
  sentinel). `candidate_choose` is followed by one immediate
  `take_judgement()` drain into a local pending choice; delivery precedes
  FE25 `kept` settlement, then the local judgement is applied through the new
  host `apply_language` callback. Every failed/stale/abandoned path clears the
  local choice.
- FE25 writes v2 records (`hunmin_suggestion_input_v2`,
  `hunmin_suggestion_write_at_v2`) with `mode`, `lay` (Hangul id),
  `llay` (Latin id; required in Latin rounds), `cl/co/ck/cf/cv/mc`, Latin typo
  metadata and `ew` from `candidate_typed_key_count`; settlement/select use
  the v2-aware session calls.
- Linux user dictionary helper resolves `HUNMIN_USER_DICT` or
  `${XDG_CONFIG_HOME:-$HOME/.config}/hunmin/user-words.txt` and loads it
  read-only at layer bind/prepare.
- `suggestion_hook.c` routes the engine-sink lifecycle through the v2 sink
  interface (`ingest_round_v2`, v2 end/ingest/flush/secure) while preserving
  the custom v1 sink path used by tests.

## Frontends

- **fcitx5**: shared select/event path, local judgement applied via the
  existing mode-switch path, hangul/latin layout ids passed to the glue,
  autoswitch annotation reports the combined
  `hunmin_ctx_autoswitch_data_status` reason (specific missing/broken
  component). Trial defaults were already `CandidateMax=2`, margin 0.
- **IBus**: event-aware selection, local judgement applied through the state
  mode path (`judged_pending`/`judged_language` recorded), candidate click
  republishes the mode property, hangul/latin layout ids passed to the glue,
  settings UI uses the combined status reason. GSettings defaults remain
  shown max 2, margin 0.
- **TSF**: shared shown mapping replaces the local `showExact`/`shownMax`
  filter; confidence is shown for every shown row (single = 100%); trial
  margin default changes 250 → 0; `candidate_digit_select=1`; digits 1/2
  select displayed ranks while the list is open and closed digits keep normal
  behaviour; choose drains `take_judgement` into a local pending judgement
  applied only after kept settlement (queued drain holds it until acceptance,
  refusal/focus/session/Backspace/reset discard it). Backspace before a queued
  selected candidate settles `backspace-undone` with `mc=none` and drops the
  drain. User dictionary loads `HUNMIN_USER_DICT` or
  `%APPDATA%\hunmin\user-words.txt` read-only at layer creation/rebuild.
  FE25 v2 records include `mode=latin`, `lay`/`llay`, `cl/co/ck/cf/cv/mc` and
  Latin typo fields. The OFF English passthrough
  (`!hangulMode_ && !AutoswitchOn()`) is untouched; under ON Latin candidates
  display when data is present. Settings row reports the specific combined
  data status reason.

## Engine finding fixed during frontend integration

`merge_entries_with_vec` in `libhunmin/src/candidate.c` used `c->count` after
zeroing it as the insertion offset for extra entries, leaving null text slots
when the engine list cap was greater than the merged extra count. The offset
is now captured before zeroing (`base_count`), which is required for the
trial `candidate_max=max(5, shown_max)` behaviour.

## Adapter LOC deltas (measured)

`PYTHONUTF8=1 python3 tools/check-frontend-invariants.py`:

| adapter | baseline | after | delta |
|---|---:|---:|---:|
| fcitx5 (`src/hunminadapter.cpp`, `hunminadapter.h`, `config.h`) | 930 | 977 | +47 |
| IBus (`src/hunmin_engine.c`, `hunmin_state.c`, `main.c`, `hunmin_engine.h`, `hunmin_state.h`) | 917 | 934 | +17 |

Both remain under the 1000-line limit. TSF is not under that script's budget;
measured `frontends/tsf/src` diff against the phase-2A baseline is +254/−80
(net +174) across the adapter files. Android Kotlin was not modified (phase
2B).

## Verification (Windows host)

- `ctest --test-dir build-mingw-sug -j8` (record ON): 137 tests, 136 passed;
  the only failure is `engine-android-e1`, which requires the Android unit
  harness build directory (`HUNMIN_BUILD_DIR`) and is not a phase-2A target.
  All tier-A candidate/suggestion tests, `candidate-frontend`,
  `suggestion-hook-test`, `suggestion-ingest-test`, `candidate-model-test`,
  docs-lint, req-map and frontend-invariants passed.
- `ctest --test-dir build-mingw -j8 -LE slow` (default record OFF): 134/134
  passed (expected skips only).
- TSF MSVC tier-F1: `tsf-test` rebuilt with the current worktree engine static
  lib, both `HUNMIN_SUGGESTION_RECORD=ON` (156 tests, all passed) and `OFF`
  (155 tests, 146 passed and the 9 record-only tests skipped); both `tsf-test`
  registrations passed, including the new v2/Latin/digit/user-dict/backspace
  suggestion tests and the existing Hanja, judgement and legacy suites.
- Python/data gates after documentation updates: `docs-lint.py --build-dir
  build-mingw-sug` 0 errors, `req-map-check.py` passed, `wiki-lint.py` 0
  errors (83 pre-existing advisories), `doctor.py libhunmin/data` 0 errors
  (11 pre-existing duplicate warnings), `candidate-fixture-check.py`,
  `suggestion-record.py --selfcheck`, `candidate-frontend`,
  `suggestion-hook-test`, `suggestion-ingest-test` and
  `check-frontend-invariants.py` passed.

## Pending / not measured here

- Linux fcitx5 and IBus compilation and tests (D1/D2) could not run on this
  Windows host; they rely on the paired Linux environment/CI. The edits are
  syntax-checked where possible (`hunmin_state.c` compiled cleanly with the
  MinGW C compiler) and all shared selection/v2 behaviour is covered by
  `candidate-frontend`.
- Android/JNI phase 2B (candidate strip English page, tap selection, mode
  switch, JNI pass-throughs, user dictionary path) remains to be implemented.
- Live TSF `[person]` and Android `[device]` measurements remain open per
  design §8.
