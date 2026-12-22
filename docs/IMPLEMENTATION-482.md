# IMPLEMENTATION-482 — frontends for shared candidates (phase 2A + 2B)

Implementation record for issue #482, phase 2A (Linux shared glue, fcitx5,
IBus and Windows TSF) and phase 2B (Android/JNI). Design authority is
`docs/DESIGN-AUTOSWITCH-CANDIDATES.md` revision 6 (§5/§6/§13); requirements are
`docs/SPEC-FRONTEND.md` FE24/FE25, `docs/SPEC-MODES.md` ReqMode8 and
`docs/SPEC-ANDROID-KEYPAD.md` KP27.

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

## Android/JNI (phase 2B)

- **JNI append-only pass-throughs (`hunmin-jni.c`, `HunminNativeBridge.kt`):**
  `nativeCtxAutoswitchDataStatus` (combined `hunmin_ctx_autoswitch_data_status`
  enum), `nativeLayerLoadUserWords` (read-only
  `hunmin_buffered_preedit_load_user_words`), and candidate axes/shown mapping
  `nativeCandidateLanguage`, `nativeCandidateSourceKind`,
  `nativeCandidateOpposite`, `nativeCandidateShownCount`,
  `nativeCandidateShownIndex`, `nativeCandidateConfidence`. No engine ABI or
  existing symbol changed.
- **FE25 v2 ingest:** added `nativeSuggestionIngestRoundV2` reading the
  append-only `SuggestionRecord.toIngestFieldsV2()` export (unchanged 40 v1
  fields + `cl/co/ck/cf/cv/mc`) and calling
  `hunmin_suggestion_ingest_round_v2`. `nativeSuggestionIngestRound` remains
  v1-only. Kotlin `SuggestionIngestJni.roundV2` binds v2;
  `SuggestionIngestJni.round` dispatches pure-v2 rounds to v2 and pure-v1 to
  v1 (mixed lists fail closed `RETRY`); `SuggestionRecordSession.nativeSink`
  routes v2 records to `roundV2` and keeps v1 rounds working.
- **Candidate presentation (`CandidateSurface.kt`, `HunminAdapter.kt`,
  `KeypadView.kt`, `HunminInputMethodService.kt`):** removed the local
  `showExact`/`shownMax` filter; `CandidatePresenter` builds chips only from
  the engine's `candidate_shown_count/index` and `candidate_confidence`
  (`relative-shown-softmax-v2`, single shown = 100), with language/source/
  opposite axes carried into the FE25 round. The touch candidate layer applies
  the trial options (`candidate_surface=1`, `candidate_shown_max=2`,
  `candidate_show_exact=0`, `candidate_max=5`, margin 0, distance-0 guard,
  `candidate_digit_select=0` because the Android soft strip is tap-only).
  `CandidateStripModel.pageActive`/`KeypadView.candidatePageActive` shows the
  strip only on ready TEXT pages while `!hintForcedEnglish && (hangulMode ||
  autoswitchOn)`; Android autoswitch is passed from the service and refreshed
  on state changes. `candidateActive` also requires the page gate and
  `!isSecureEditor`, so secure/PASSWORD/RAW and OFF English paths present no
  candidates and write no FE25 round.
- **Selection and mode switch:** `HunminAdapter.chooseCandidate` drains
  `take_judgement()` immediately into a local `CandidateChoice`; the service
  delivers the chosen replacement text, settles `kept` through the existing
  tap FIFO command, then calls `toggleHangulEnglish(CANDIDATE_SELECTION)` for
  a language-changing candidate in both directions.
  `ModeToggleOrigin.CANDIDATE_SELECTION` suppresses the toast/OverlayActivity
  launch per KP19. Choose failure/stale discards the local judgement and
  settles the prior round at the boundary; delivery failure settles the
  selected candidate `unknown` preserving `sd`; Backspace/no-refresh and
  boundary/focus/mode/reset paths settle the pending round with the observed
  word. The kept record's `mc` is written as `cl` on a language change and
  `none` otherwise; pending rows keep `mc=none`.
- **User dictionary and status:** app-private `filesDir/user-words.txt` is
  loaded read-only at hardware/touch layer creation and layout rebuild (no
  editor/writer/UI); missing file is normal, malformed/cap failures are
  logged and fail closed, and FE25 reset does not touch it. `AutoSwitchSettings`
  now exposes the combined data status and `SettingsActivity`/`OverlayActivity`
  name the specific modes/recognition missing/broken or error reason.
- **FE25 v2 Android fields:** service rounds now pass engine `mode`
  (`hangul`/`latin`), `lay=dubeolsik` (FE20 keypad id, never replaced),
  `llay=us-qwerty`, engine candidate language/source/confidence and
  `ew`/Latin typo metadata. `SuggestionMapping` writes v2 `cl/co/ck/cf/cv/mc`;
  Latin-layer rounds validate `llay != lay` and keep `mode=latin`.

## Adapter LOC deltas (measured)

`PYTHONUTF8=1 python3 tools/check-frontend-invariants.py`:

| adapter | baseline | after | delta |
|---|---:|---:|---:|
| fcitx5 (`src/hunminadapter.cpp`, `hunminadapter.h`, `config.h`) | 930 | 977 | +47 |
| IBus (`src/hunmin_engine.c`, `hunmin_state.c`, `main.c`, `hunmin_engine.h`, `hunmin_state.h`) | 917 | 934 | +17 |

Both remain under the 1000-line limit. TSF is not under that script's budget;
measured `frontends/tsf/src` diff against the phase-2A baseline is +254/−80
(net +174) across the adapter files. Android production files (phase 2B, diff
against `9a6656a`): `hunmin-jni.c` +223/−88 (net +135); 13 Kotlin/resource
files +331/−58 (net +273); total 14 files +554/−146 (net +408). The largest
touched Android files are `HunminInputMethodService.kt` (+102/−7),
`HunminAdapter.kt` (+87/−8), `CandidateSurface.kt` (+43/−30) and
`KeypadView.kt` (+18/−1); Android tests add +394/−35 across 5 files.

## Verification (Windows host)

- `ctest --test-dir build-mingw-sug -j8` (record ON): all cases passed except the
  environment-bound `engine-android-e1` (requires `HUNMIN_BUILD_DIR`, not a
  phase-2A target).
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
- Android tier E1 (phase 2B, Windows host, real host JNI shim + engine):
  `HUNMIN_BUILD_DIR=<worktree>/build-mingw-sug HUNMIN_SUGGESTION_RECORD=1
  bash tools/android-unit.sh -PhunminSuggestionRecord=1` -> **333/333 passed**
  (flagged build), and default record-OFF `HUNMIN_BUILD_DIR=<worktree>/build-mingw
  bash tools/android-unit.sh` -> **333/333 passed**. Tests cover engine shown
  mapping/confidence, both-layer opposite candidates and mode pointers, tap-only
  digits, user-dictionary load/missing/over-cap, candidate page gate for
  ON/OFF/forced-English, settings status READY/modes-missing/error, v2
  mapping/Latin metadata/kept `mc`, JNI `toIngestFieldsV2` + `roundV2` ingest
  and mixed-version rejection.
  `tools/check-suggestion-optout.py --build-dir build-mingw --android-classes
  frontends/android/app/build/tmp/kotlin-classes/debug` -> 245 default items
  clean, 0 flagged personal-data items. Android unit test JVM sum 11.4 s
  (Android Gradle wall 40 s flagged / 34 s default on this host). No C/engine
  source changed in phase 2B; no new ctest registration was added. Targeted
  `ctest --test-dir build-mingw-sug -j8 -R "candidate|suggestion"` rechecked
  the shared gates after JNI edits: 10 passed, 1 expected skip
  (`candidate-public-reproduction` without external corpus paths).

## PR CI fixes (Linux conformance and docs-lint)

- Linux tier-C `conformance-tests_conformance_x11_manual-sin3-p2.trace.in` and
  `p2-2-2-tiers.trace.in` (fcitx5 and IBus) aborted because the candidate
  window was shown for a lone incomplete Hangul jamo (`ㅇ` after sin3-p2
  `j`,`k`), so the trial digit `1` selection claimed the sin3-p2 tier literal
  `1` instead of committing `ㅇµ`. The trial digit selection in `candidate_select_target`
  now requires a complete syllable in the Hangul composing text; incomplete
  jamo keeps existing completion display and leaves digits as layout input.
  Added `PartialHangulJamoDoesNotClaimTrialDigits`; SPEC-FRONTEND FE24 and
  design §4.4/§4.5 updated. The first attempt (hiding the shown list for
  incomplete jamo) broke existing FE24 display/IBus tests and was replaced by
  this narrower digit-selection gate.
- Removed a stale bare test-count claim from the Verification section that
  `docs-lint` rejects against the CI build registration count.

## Pending / not measured here

- Linux fcitx5 and IBus compilation and tests (D1/D2) could not run on this
  Windows host; they rely on the paired Linux environment/CI. The edits are
  syntax-checked where possible (`hunmin_state.c` compiled cleanly with the
  MinGW C compiler) and all shared selection/v2 behaviour is covered by
  `candidate-frontend`.
- Android `[device]`/emulator live measurements (candidate strip on the
  English TEXT page under autoswitch ON/OFF, tap/confidence/mode switching,
  secure/PASSWORD/RAW suppression, user-dictionary read path and APK packaging)
  remain open per design §8; the phase 2B runs above are host JVM tier E1 with
  the real engine/JNI shim, not a device round. Hardware physical-keyboard
  candidate surface/digit selection remains explicitly out of scope (M3).
- Live TSF `[person]` and Android `[device]` measurements remain open per
  design §8.

## Validation-4 fixes (out-of-order add_user_word and cleanups)

- `libhunmin/src/wordset.c`: `hm_wordset_add` keeps the sorted user-word list ordered
  (binary/ordered insert; bulk loaders use the unsorted append path then sort once), so
  capped prefix scans stay valid when `hunmin_buffered_preedit_add_user_word` entries
  arrive out of order. Added `UserAddedWordsOutOfOrderStayPrefixSearchable` in
  `libhunmin/tests/candidate-model-test.cpp`.
- `libhunmin/include/hunmin.h`: `hunmin_ctx_candidate_prepare` comment now states core
  readiness with per-source recognition fail-closed.
- `docs/DESIGN-AUTOSWITCH-CANDIDATES.md` §2.6/§7/§10 updated to name the derived
  `old_hangul_structural` capability; `docs/REQ-MAP.md` stale status text updated.
