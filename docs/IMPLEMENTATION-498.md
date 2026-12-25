# Implementation record — complete, dependency-aware frontend configuration (#498)

Status: implementation on branch `scobyseo/task/498-frontend-config`, with the
finished #308 selection-key branch merged in as `0c526ef` (only
`docs/SPEC-FRONTEND.md` and `docs/REQ-MAP.md` conflicted; FE24/FE25 #308 rows
and FE26/#498 rows are both preserved). Design and maintainer rulings are
`docs/DESIGN-FRONTEND-CONFIG.md` revision 4 and `docs/SPEC-FRONTEND.md`
§FE17/FE26 (+ FE24/FE25 as amended by #308). No merge to master, push, issue
closure or maintainer ruling was made in this work.

## Shared model and dependency evaluator

- `frontends/common/config/hunmin_config.{h,c}` is the single shared home
  (FE11): the canonical option inventory (`hunmin_config_options`), owners,
  categories, native store mappings per frontend, FE26 exception codes,
  defaults-source names (defaults stay in each adapter's store declaration),
  the dependency evaluator (`hunmin_config_evaluate`), read-back
  reconciliation (`hunmin_config_reconcile_readback`), `store_failed`
  representation (`hunmin_config_store_failed`), reset wrapper
  (`hunmin_config_evaluate_reset`), layout resolution
  (`hunmin_config_resolve_layout`), build-capability row visibility
  (`hunmin_config_hidden_by_build`) and the legacy absent-list-cap fallback
  `candidate_max = min(16, max(5, candidate_shown_max))`
  (`hunmin_config_candidate_list_max_effective`).
- Canonical IDs cover: layouts (`hangul_layout`, `latin_layout`), input
  (`commit_unit`, `autoswitch`, `language_keys`, `hanja_key`), candidate
  (`candidate_enabled`, `candidate_shown_max`, `candidate_max`,
  `candidate_show_exact`, `candidate_min_margin_milli`,
  `candidate_guard_dist0`, `candidate_guard_suppress_valid`,
  `candidate_edit_radius`, `candidate_select_keys`), special
  (`special_autoswitch_mod`, `special_voice_mod`), suggestion
  (`suggestion_record_enabled`, `suggestion_record_reset`) and Android host UI
  (`toolbar_style`, `keypad_delete_unit`, `keypad_edge_margin`,
  `keypad_long_press_timeout`, `key_binding_voice`, `key_binding_auto_toggle`)
  plus the `reset_all` action. `candidate_digit_select` is not a row (retired
  by #308). The old per-key/shift descriptors are replaced by the canonical
  `candidate_select_keys` list; engine `candidate_select_key_0..7` /
  `candidate_select_shift_0..7` remain the storage contract from #308.
- Dependency behavior is table-driven over an adapter-supplied snapshot:
  layouts (supported/mode list, resolved default, env mask), autoswitch
  (data status, word commit, syllable mask to effective 0, env reported as
  masked with source env), special AUTOSWITCH (same prerequisites) and VOICE
  (host capability; Android `RECORD_AUDIO` ungranted is
  `permission-prompt` note, not unavailable), candidate rows (candidate data
  status/pair surface), selection keys (candidate + selection surface + shared
  #308 codec + conflict refusal), suggestion record/reset (record build
  capability, candidate feature, `HUNMIN_SUGGESTION_ENABLED` env masking),
  keypad rows (feature existence not visibility; hardware-keyboard hidden note),
  host-only rows, domain/range/choice validation, owner validator callback for
  host key/binding grammar, `unknown-host-state` for missing/stale/disagreeing
  live host answers. `candidate_digit_select` is absent from the table.
- #308 integration resolution: the #308 `candidate_select_keys_*` codec/apply
  helper is used by the shared candidate frontend; `candidate_select_keys` is
  the single canonical list option mapped to TSF `CandidateSelectKeys`, fcitx5
  `CandidateSelectKeys`, IBus `candidate-select-keys`; Android has the recorded
  `#482` tap-only exception (no row). `hunmin_ctx_candidate_data_status` is used
  as the owner answer for candidate dependency rows. No duplicate selection-key
  store or per-rank row was added.
- Shared candidate option application was extended once
  (`hunmin_candidate_options`, `hunmin_candidate_frontend_configure_options`,
  `_apply_options`, `hunmin_candidate_options_defaults`,
  `hunmin_candidate_warm_probe_options`) so the full set round-trips without
  hard-coded overwrites; existing `configure`/`apply_config`/`warm_probe`
  remain compatible wrappers. The absent `candidate_max` row uses the shared
  fallback.

## Per-frontend surface changes

### TSF

- `HunminTsfConfig` gained stored candidate display/guard rows
  (`CandidateShownMax`, `CandidateListMax`, `CandidateShowExact`,
  `CandidateMinMarginMilli`, `CandidateGuardDist0`,
  `CandidateGuardSuppressValid`, `CandidateEditRadius`), `SuggestionRecord`,
  `SuggestionReset` (nonce), `ConfigRevision`, `extended`, env override mask
  and env record override. Load uses the unchanged TSF12 order
  environment → registry → default; the legacy `HUNMIN_TSF_CANDIDATE_*`
  variables are read as overrides and reported in the mask.
- `hunmin_tsf_config_save` now validates, serializes on the per-user mutex
  `Local\HunminTsfConfigWrite`, writes changed values, increments
  `ConfigRevision` last, and rolls back on failure. Existing callers with a
  zero-initialised legacy struct keep old-slot-only writes (`extended` flag).
  `hunmin_tsf_config_save_merge` writes only fields that differ between the
  loaded base and edited snapshot (settings dialogs), and
  `hunmin_tsf_config_save_owner_string` writes a single owner field (TIP chord
  `HUNMIN_SPECIAL_AUTOSWITCH` transition and syllable normalization), bumping
  `ConfigRevision` last with rollback. `SpecialPerform` no longer saves a whole
  stale snapshot.
- `frontends/tsf/src/configchannel.{h,cpp}` implements the registry state
  channel: the TIP publishes `Software\Hunmin\TSF\HostState\<pid>` with
  `SchemaVersion=1`, `ProcessStartTime`, `ConfigRevision`, `DeliveryMode`, and
  per-row `Effective/Status/Reason/Source`, `PublishedAtUnixMs` last; it clears
  its subkey on `Deactivate`. The reader rejects stale PID/start-time/schema/
  partial generations, reports absent/stale/pending (stored revision ahead of
  live publisher)/multi-publisher disagreement, and never picks one disagreeing
  host's value as active. No engine link or native probe was added (issue #71
  kept).
- `frontends/tsf/src/tsf.cpp` applies stored candidate options in
  `RebuildLayer`, honors syllable commit normalization (autoswitch stored
  effective 0 and auto modifier unavailable), builds the shared snapshot for
  HostState publication, applies the stored suggestion opt-in and one-shot
  reset nonce under `HUNMIN_SUGGESTION_RECORD`, and publishes after
  Activate/ApplyConfigStore/rebuild. `frontends/tsf/src/keydispatch.cpp`
  publishes the owner chord transition to HostState.
- `settings-ui/MainWindow.xaml.cs` adds WinUI rows for automatic switch,
  special modifiers, candidate display/list/exact/margin/guards/radius,
  per-rank selection-key rows 0..7 with key capture, suggestion record/reset,
  restore defaults and per-row HostState effective/status/reason/source. It
  reads HostState per row (complete generation, schema, PID/start-time
  freshness, pending/refused/stale/disagreement), disables unavailable/
  unsupported rows with reasons, gates ranks on candidate_shown_max, refreshes
  on CandidateShownMax/CommitUnit edits, validates selection keys through the
  shared native codec (`hunmin-tsf-codec`, no engine link) and reports the
  actual conflict owner (`hanja_key`/`language_keys`). Every settings write,
  including CommitUnit, is serialized on `Local\HunminTsfConfigWrite`, merges
  only changed fields, bumps `ConfigRevision` last and rolls back on failure;
  no engine link or shared-codec duplication is present.
- The interim Win32 dialog (`settingsdialog.cpp`) gains dynamically created
  candidate/suggestion rows, per-rank selection-key edits and capture, shared
  evaluator/HostState status box, disabled-with-reason dependency rows,
  suggestion-reset and restore-defaults actions, syllable normalization,
  shared-codec binding validation/conflict owner, and uses
  `hunmin_tsf_config_save_merge` so unrelated/TIP-changed fields are not
  clobbered. Default-OFF builds omit the suggestion controls with a reason.
  It still renders the existing layout/toggle/Hanja/commit/autoswitch/special
  rows.

### fcitx5

- `HunminConfig` adds `HanjaKey` (default `Hangul_Hanja`; F9 is a test
  scaffold only), `CandidateListMax` (0 = absent/derived), `CandidateShowExact`,
  `CandidateGuardDist0`, `CandidateGuardSuppressValid`, `CandidateEditRadius`
  and `ResetDefaults`; suggestion rows stay visible with a build-capability
  annotation when `HUNMIN_SUGGESTION_RECORD` is OFF.
- The hook now opens Hanja on the configured keysym (`parseHanjaKeySym`:
  default `Hangul_Hanja`, explicit `F9`/other supported spellings), not a
  fixed F9. `applyCandidateConfig` and `warmCandidates` pass the full
  `hunmin_candidate_options` set through the shared frontend.
- `guardFcitxConfig` runs on `reloadConfig`/`setConfig`: shared evaluator
  pre-write guard/clamp for layouts (stale ids resolve to a *supported* default
  with resolved-default help/reason), commit, Hanja key, autoswitch (only
  syllable policy is owner-normalised to effective 0), special modifiers
  (VOICE always unavailable with reason; AUTOSWITCH unavailable under
  syllable/data missing), candidate rows, selection keys codec/conflict with
  grammar help and rejection reason, suggestion rows/build gate and
  restore-defaults action. Unavailable prerequisites preserve the stored
  preference and annotate the row reason (no silent clear/rewrite); invalid
  new writes are rejected/restored to the previous value. fcitx-configtool's
  lack of a disabled widget state is the approved exception; descriptions/
  tooltips carry the reason and help text, and read-back is written back.

### IBus

- GSettings schema adds `hanja-keys` (default `Hangul_Hanja`, `Control_R`),
  `candidate-list-max`, `candidate-show-exact`,
  `candidate-guard-dist0`, `candidate-guard-suppress-valid`,
  `candidate-edit-radius`.
- Store applies all special-modifier and candidate option rows through the
  shared evaluator (`auto-switch-mod`, `voice-mod`, candidate enabled/shown/
  list-max/exact/margin/guards/radius, selection keys codec/conflict) before
  reaching `hunmin_state_set_special_mods` / `hunmin_state_set_candidate_full_options`;
  unavailable/invalid bypass values are preserved in GSettings but not applied
  as active chords/options, and domain/grammar rejections are recorded. The
  `candidate-max` shown cap/absent list-cap fallback, syllable autoswitch
  normalization and `hanja-keys` validation/engine trigger remain as designed.
- Settings window adds candidate display/guard rows, `hanja-keys` list editor
  with capture/validation/remove, candidate selection-key validated entry +
  rank capture (gated by candidate_shown_max) + reset + conflict/invalid status,
  dependency sensitivity and reasons for autoswitch/auto-switch-mod/voice-mod/
  candidate rows via the shared evaluator, section reset action and refresh on
  GSettings `changed`/window focus; selection-key widgets disable with reason
  on UNKNOWN/UNAVAILABLE; default-build suggestion rows remain hidden under
  the existing `#ifdef`. `--print` reports the new stored rows, engine
  read-back, and shared evaluator status/effective/override output.

### Android

- `FrontendConfig.kt` bridges the shared C evaluator through new JNI
  pass-throughs (`nativeConfigOption*`, `nativeConfigEvaluate`) compiled into
  the host shim and Android JNI build; canonical inventory/native mappings are
  queried from the shared C table, never duplicated in Kotlin. Android owns
  only store defaults (`AndroidConfigDefaults`) and SharedPreferences access;
  `PrefsConfigStore` writes via `commit()` and a read-back match to report
  `store_failed`.
- `AndroidConfigRows.kt` is the one row model/controller used by both
  `OverlayActivity` and `SettingsActivity`: canonical rows, badges,
  enabled/reason/note states, local-context snapshot evaluation
  (`snapshotFromCtx`, offline still evaluates installed data/layout/candidate
  capability and only live host state is unknown), apply/refuse/mask/store_failed
  and reset. No candidate-enable preference is added; `candidate_select_keys` is
  not offered (documented #482 tap-only exception); selection bindings remain
  zeroed. Keypad rows depend on feature presence with hidden-for-editor note;
  VOICE uses recognizer capability vs permission-prompt note; suggestion rows
  are omitted in default builds and exposed when the build flag is ON; user
  dictionary remains manual file removal only.
- `HunminAdapter` accepts `CandidateDisplayOptions` from the stored rows and
  applies them (including the absent-list-cap fallback) to every layer with the
  soft surface flag only for touch; `HunminInputMethodService` wires stored
  options, live-apply hook, special bindings, suggestion opt-in/reset and
  auto-switch. Live layout changes rebuild the FE7 two-slot key-path pair with
  the updated Hangul/Latin slot (preserving mode, commit behavior, candidate
  options, special host/chords and user words), and rebuild the one-slot Latin
  adapter on Latin changes; the E1 test asserts the pair keeps
  `ownsLanguageAction` and toggles/uses both new layout slots. `OverlayActivity` now renders the shared row model directly
  (routing existing host sections for layouts/style/keypad/key-bindings) and
  `SettingsActivity` renders the same row list with the shared editor.
  `AndroidConfigUi.kt` is the shared row renderer/editor (choices, toggles,
  numbers, grammar text field, reset, confirmation for reset actions).

## Hints and user dictionary

- Input hints remain mandatory policy (`InputScope`/`inputType` bypass) and
  keycap hints remain layout-data presentation: no new preference row was
  added.
- The person-owned user dictionary remains the documented read-only
  manual-removal path (#482); no in-app reset action was added.

## FE11 adapter LOC deltas (measured after implementation)

`PYTHONUTF8=1 python3 tools/check-frontend-invariants.py`:
- fcitx5 adapter code LOC **1534** (approved baseline **968**, delta **+566**:
  `hunminadapter.cpp` 1274 + `hunminadapter.h` 53 + `config.h` 207). Shared
  evaluator/option logic lives in `frontends/common/config` and the candidate
  option application in `frontends/common/candidate`; this is an advisory
  review signal, not a pass/fail budget.
- IBus adapter code LOC **1104** (approved baseline **998**, delta **+106**:
  `hunmin_engine.c` 424 + `hunmin_state.c` 572 + `main.c` 22 +
  `hunmin_engine.h` 23 + `hunmin_state.h` 63); exceeds the advisory 1000 mark.
  Structural invariants hold; the same shared homes hold the evaluator/codec.

## Verification measured on this Windows host

- Merge: `git merge --no-ff scobyseo/task/308-candidate-select-keys` → `0c526ef`
  after resolving only `docs/REQ-MAP.md` and `docs/SPEC-FRONTEND.md` conflicts
  (FE24/FE25 #308 rows and FE26/#498 rows both kept). `git status` clean at
  commit time.
- Shared model: `frontend-config-model-test` **13/13 passed** (direct gtest
  brief reports 13 tests, 0 skipped); `candidate-frontend`
  passed (includes new full-option round-trip/no-overwrite and absent-list-cap
  fallback cases).
- MinGW (`build-mingw`, `-DHUNMIN_SUGGESTION_RECORD=ON`):
  `ctest --test-dir build-mingw -j12 -LE slow` **134/134 passed** (7
  environment-gated skips: candidate-public-reproduction, keymap-fixture,
  android-goldens, android-e2e, align-16k, builds-fcitx5-addon,
  modes-corpus-selfcheck), including `frontend-config-model`,
  `candidate-frontend`, `schema-contract`, `req-map`, `frontend-invariants`.
- Android tier E1 (`HUNMIN_BUILD_DIR=<worktree>/build-mingw`,
  `bash tools/android-unit.sh`): **346/346 passed** (includes new
  `FrontendConfigTest`: inventory/exceptions, dependency matrix, store
  failure/guard/masking, fallback/row states, offline local context, adapter
  option application, key grammar/special modifiers).
- TSF tier F1 (MSVC VS 2022 x64, static engine `build-msvc/Release/hunmin_static.lib`
  built with `HUNMIN_SUGGESTION_RECORD=ON` and static runtime, standalone TSF
  `HUNMIN_SUGGESTION_RECORD=ON`): `ctest --test-dir frontends/tsf/build-msvc -C
  Release -R ^tsf-test$` **passed** (167 tests, 18 suites, includes new
  `TsfConfig498` extended-row/merge/env/conflict/HostState-row cases and all
  existing tier-F1 cases). Default-OFF build (`build-msvc-off`, OFF engine +
  OFF TSF `HUNMIN_SUGGESTION_RECORD=OFF`): `ctest ... -R ^tsf-test$` exits 0,
  but direct `tsf-test.exe --gtest_brief=1` reports **158 passed, 9 skipped**
  of 167 tests across 17 suites (the 9 skips are the
  `HUNMIN_SUGGESTION_RECORD build only` cases; ctest rc 0 does not surface
  gtest skips). WinUI exe `dotnet build` ON and OFF both **0 errors**.
- Static/schema checks: `PYTHONUTF8=1 python3 tools/req-map-check.py` all 116
  rows resolve; `tools/docs-lint.py --build-dir build-mingw` 0 errors;
  `tools/wiki-lint.py` 0 errors; `tools/check-frontend-invariants.py` all
  invariants hold (advisory LOC above); `tools/doctor.py libhunmin/data` 0
  errors (11 pre-existing duplicate warnings).
- `tools/ci-time-budget.sh build-mingw` was run before registering the new
  `frontend-config-model` test (baseline on this Windows host: inner loop
  106.6 s vs 30 s budget, slow 338.4 s vs 60 s, explicitly over budget due to
  host-registered Android/emulator tiers; this is host-specific, not evidence
  about the Linux CI runner, per AGENTS.md).

## Validation must-fix pass (2026-12-25)

After validator found 9 must-fix items against `c87045a`, this branch fixes:

1. **TSF row UI/HostState semantics:** `configchannel` publishes resolved layout
   IDs, complete generations with `PublishedAtUnixMs` last and checked writes;
   readers reject stale/PID-reuse/partial generations, compare all
   effective/status/reason/source/revision across live hosts, and report
   absent/stale/pending/disagreement. `hunmin_tsf_settings_row_state` renders row
   state for the interim dialog (status box, disabled controls with reasons,
   static rows still validatable offline/no-live dependency rows UNKNOWN_HOST);
   the WinUI exe reads per-row HostState, disables dependency/unsupported rows
   (VOICE/AUTOSWITCH/candidate/syllable) with reasons, shows pending/stale/
   disagreement and never labels stored preferences as active. Live-host
   enforcement and UNKNOWN_HOST paths are wired through `HUNMIN_CFG_REQ_LIVE_HOST`
   + `enforce_live_host` and tested.
2. **TSF suggestion rows build gate:** interim dialog and WinUI both gate
   record rows on `HUNMIN_SUGGESTION_RECORD` (C# csproj define parity; default
   OFF shows an explicit build-capability note/omission); default-OFF TSF+engine
   build/test passed and HostState reports `build-absent`.
3. **TSF env mask:** required-size probes replace fixed small buffers; long
   (`>7`-char) overrides for layouts, toggle/hanja/commit/special mods and
   candidate keys are detected and tested.
4. **Selection-key UI:** TSF WinUI/interim add per-rank 0..7 capture/editing
   with shown-rank/candidate gating, reset/readback, shared codec validation and
   conflict owner refusal (WinUI P/Invokes `hunmin-tsf-codec` built from the
   shared C codec without linking the engine; interim uses the shared C codec);
   fcitx5 `CandidateSelectKeys` has grammar help/rejection/conflict reasons in
   its annotation and is validated through the shared codec; IBus adds a
   validated entry + rank capture + reset + status row with GSettings changed/
   focus refresh and read-back.
5. **CandidateEnabled circularity:** candidate surface capability is independent
   of the preference in shared/fcitx5/IBus snapshots; off -> on tests added.
6. **fcitx5 preserve + resolve:** guard distinguishes new writes (reject/restore
   impossible requests) from stored preferences (preserve unavailable values and
   annotate reasons); stale layouts resolve to supported defaults; all guarded
   rows carry reason/help annotations; guard tests added.
7. **Android live apply/read-back:** `ImeSettings.liveConfigValue` reads live
   engine/service values (stored vs effective shown separately in row badges);
   `applyConfigRowLive` covers layouts (rebuilding the FE7 two-slot pair and
   one-slot Latin adapter while preserving options/mode), commit, toolbar/keypad,
   suggestions, special modifiers, candidates and reset-all (rebuilds live
   layers); apply
   verifies read-back and reports `store_failed`; reset evaluates/read-backs and
   reset-all live-applies every row; invalid stored rows remain editable/
   resettable; tests added.
8. **Conflict/live-host wiring:** shared `hunmin_config_selection_keys_conflict`
   and conflict-owner detail are wired in TSF/fcitx5/IBus snapshots/store/UI;
   IBus store apply uses the shared evaluator for candidate rows/selection keys;
   `HUNMIN_CFG_REASON_KEY_CONFLICT` reports the winning owner; tests cover
   conflict refusal and UNKNOWN_HOST.
9. **Docs:** `DESIGN-FRONTEND-CONFIG.md` stale per-rank/digit/TBD statements are
   marked superseded by the #308 handoff with current mappings; this record's
   merge hash, suite/test counts and LOC are corrected.
10. **Linux CI follow-up (#500):** fcitx5 layout write refusal copies the
    stored/previous ids before restoring, so wrong-mode refusals report
    `layout-wrong-mode`; IBus store apply preserves stored candidate/selection
    preferences on UNAVAILABLE/UNKNOWN_HOST/MASKED, binds a valid VOICE spelling
    so the host refusal passes the chord through instead of toggling, and reports
    the selection-key conflict owner (`hanja_key`/`language_keys`); default-build
    marker literals were removed from the shared exception code and default UI
    notes so suggestion-optout scans stay clean.

## Unverified / environment-bound items

- **fcitx5 and IBus Linux build/tests were not run** here: this Windows host
  has no Fcitx5Core, IBus 1.5.26+ or GTK3 toolchain. Their source/schema/UI
  edits and updated tests (`engine-d1-fcitx5`, `engine-d2-ui`,
  `engine-d1-ibus-settings`, `engine-d2-ibus-settings-ui`, `engine-d1-ibus`,
  `engine-d2-ibus-ui`) are unmeasured locally; the paired Linux environments
  are the place to compile/run them. Shared logic is compiled and tested by
  `frontend-config-model`/`candidate-frontend`.
- **Android device/emulator/E2E rounds** (`tools/android-e2e.sh`,
  `android-golden-check.sh`, Espresso, live key capture in SettingsActivity,
  rendered dialogs/popups) were not run; `engine-android-e2e`/goldens remain
  environment-gated. Key rows in the generic Android editor use validated
  grammar text entry + reset; OverlayActivity routes key-binding rows to the
  existing capture section.
- **TSF WinUI exe** builds with `dotnet build` in both ON/OFF record modes here
  (0 errors), but live WinUI rendering/HostState interaction was not driven in a
  desktop session and no automated C# test covers the immediate CommitUnit
  normalization path (source/build-verified only); the interim Win32 dialog compiled and its config/row-state
  logic is tier-F1 tested, not manually clicked live. The WinUI codec P/Invoke
  expects `hunmin-tsf-codec.dll` beside the exe (build script copies it when
  present).
- Default-OFF TSF was rebuilt and tested (`build-msvc-off`, ctest rc 0, direct
  gtest **158 passed / 9 skipped** — the 9 record-only tests are skipped; the
  build-absent row test passes); Android E1 uses default build-flag OFF.
- Live multi-process TSF HostState disagreement was not measured with two real
  TSF host processes; the stale/PID-reuse/pending/clear paths are unit-tested.
- Person-owned user-dictionary reset remains the manual file path per #482 and
  is intentionally not an in-app action.
