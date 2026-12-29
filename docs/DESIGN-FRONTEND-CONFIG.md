# DESIGN-FRONTEND-CONFIG — complete, dependency-aware frontend configuration (issue #498)

Status: **design revision 4, 2026-12-25, issue #498 (maintainer rulings
applied).** This record designs the configuration surface required by
`docs/SPEC-FRONTEND.md#§FE26` (`FE26`, approved 2026-12-25; `FE17` remains the
five-row minimum). No runtime code, frontend implementation, data, ABI or test
is changed in this worktree.

The maintainer direction (2026-12-25, quoted in issue #498 and
`docs/SPEC-FRONTEND.md#§FE26`):

> "configuration UI는 각 frontend가 제공하는 기능을 모두 설정할 수 있게 기능을 제공해야 해. 설정의 의존성을 잘 반영해서, 논리적으로 있을 수 없는 설정을 하지 않게 도와줘야 하고."

`FE26` owns the requirement wording and the ruled configuration exceptions
(`docs/SPEC-FRONTEND.md` §"Frontend configuration exceptions (FE26)"); this
document owns the design choices and the measured inventory. Where another
document already owns a mechanism (candidate model, suggestion record,
special-function chords), that owner is cited and not duplicated.

Ids at first use: `FE11` = shared behaviour has one home under the frontend
ownership boundary; `FE13` = where the platform owns the language trigger the
frontend maps it; `FE15` = the frontend/library ABI is append-only;
`FE17` = the five shared option rows are the user's; `FE24` = one shared
candidate model presented by every frontend; `FE25` = one shared
suggestion-record schema; `TSF12` = the TSF settings read order;
`TSF14`/`TSF15` = the TSF settings surface is out of process and a setting
appears on both surfaces; `TSF19` = a secure editor field never composes or
judges; `KP12`/`KP17` = Android keypad visibility and the fixed on-screen
layout pair; `ReqMode13` = one engine-owned automatic-switch state and its key
binding; `HINT-engine-role` = editor input-hint policy and frontend role;
issue `#308` = candidate selection-key policy/defaults; issue `#482` = the
shared-candidate amendment that sets TSF/Android surface scope.

---

## 1. Scope, premises and non-goals

### 1.1 What this design establishes

- One inventory of every configuration option each frontend offers today,
  including gaps where a feature exists but is not settable on the
  configuration surface (`§2`).
- One shared option model under the frontend ownership boundary: canonical
  option identity, owner, type/domain, default source, persistence source,
  live-apply path, read-back, reset action and dependency declaration (`§3`,
  `§4`, `§5`).
- Dependency evaluation over a snapshot of the state the owner reads, and the
  presentation rules for unavailable, refused, failed-store, reset and
  dependent rows (`§4`).
- Concrete per-frontend integration for Windows TSF (WinUI and the interim
  Win32 dialog), fcitx5, IBus and Android (`§6`), including the candidate
  selection-key integration contract owned by issue #308 (`§7`).
- Compatibility, migration, test plan and verification (`§8`, `§9`), with
  maintainer rulings recorded in `§10` and remaining #308/ABI coordination
  noted separately.

### 1.2 What is deliberately not decided here

- Candidate selection-key defaults and the removal or replacement of
  `candidate_digit_select` belonged to issue #308 (resolved 2026-12-25: the
  canonical `candidate_select_keys` list, default `F1,F2,,,,,,`; digit/Space
  tokens only when explicitly configured; `candidate_digit_select` removed).
  This design defines how that resolved #308 option plugs into the shared
  option model. Candidate display/exact/margin/guard/list-cap options are
  **not** deferred to #308: they already exist in the engine and are exposed
  now (`§3.4`, `§4.2`, `§6`).
- No default behaviour changes. New stored rows default to the value the
  frontend already applies (including provisional trial values), and dependency
  enforcement is the only runtime behaviour change.
- No new frontend feature is added. A feature that exists on one frontend and
  not another stays a recorded host exception, not a new implementation. In
  particular, person-owned user-dictionary reset is the documented manual file
  removal under the ruled `#482` design; no in-app reset action is added here.
- Prompt sheets, forced input for validation, issue closure, merging or any
  maintainer ruling are outside this task. The maintainer decisions on the
  #498 open items are recorded as resolved in `§10.1`; separate #308
  maintainer decisions and candidate data status/read-back coordination are
  noted in `§10.3` and are not silently decided here.

### 1.3 Premises checked against the tree (2026-12-25, revision 4)

The issue's premises hold in the main; reading the current tree found these
specific facts to encode:

- **TSF read order** (`TSF12`) is environment → registry → default, measured in
  `frontends/tsf/src/config.cpp#loadSlot`/`loadToggleKeys`/`loadSpecialMods`.
  The candidate environment variables are read per layer in
  `frontends/tsf/src/tsf.cpp#RebuildLayer`; when they move to stored rows the
  same order applies: environment override → registry → default. No reverse
  order is proposed; if a store-wins precedence were wanted it would be a
  `TSF12` change requiring a ruling.
- **Syllable commit and automatic switch.** The engine's
  `hunmin_buffered_preedit_set_option(..., "autoswitch", …)` delegates to
  `hunmin_ic_set_option`; it does not reject on syllable policy. With data
  present it returns true and stores the raw `ic->autoswitch`, while
  `hunmin_buffered_preedit_get_option(..., "autoswitch", …)` masks the value to
  0 for `HUNMIN_COMMIT_PER_SYLLABLE`, and
  `hunmin_buffered_preedit_autoswitch_reason` names the policy
  (`libhunmin/tests/key-rule-test.cpp#Issue207SyllableCommitForcesAutoswitchOffAndNamesTheReason`).
  The frontend contract therefore disables/normalises before write from the
  commit-unit dependency and treats `get_option = 0` with the reason as the
  effective state; it must not rely on a refusal boolean the setter does not
  return.
- **TSF suggestion record runtime switch.** `HUNMIN_SUGGESTION_RECORD` is the
  build-time option that compiles the writer (frontend CMake options in
  fcitx5/IBus/TSF; Android's Gradle gate is the `hunminSuggestionRecord`
  project property or `HUNMIN_SUGGESTION_RECORD` environment value, default
  OFF, which also drives the native `HUNMIN_SUGGESTION_RECORD` define). All
  four frontends therefore have a record build capability; default-build row
  treatment is specified per frontend below. Runtime enablement is the shared
  hook's `hunmin_suggestion_frontend_effective`: `HUNMIN_SUGGESTION_ENABLED`
  non-empty `0` forces OFF, any other non-empty value forces ON, and
  unset/empty uses the stored opt-in. TSF calls
  `HUNMIN_SUGGESTION_HOOK_START()` at `Activate` but never calls
  `hunmin_suggestion_frontend_set_opt_in`, so with the build ON and the
  environment unset the stored opt-in is never enabled. TSF tests set
  `HUNMIN_SUGGESTION_ENABLED=1`. Stored opt-in and reset must be added, and the
  env override must be reported by read-back as masking the stored value. In
  default builds fcitx5 exposes `SuggestionRecord`/`SuggestionReset` rows whose
  adapter calls are stubs (inert rows), while IBus hides its record rows in
  the window under `#ifdef`; both need the default-build treatment in `§6.2`/
  `§6.3` and the exception table.
- **Person-owned user dictionary.** The tree has read-only load paths only
  (`hunmin_tsf_user_dict_path`, `hunmin_candidate_frontend_user_dict_path`,
  Android `filesDir/user-words.txt`), and no in-app reset control. The ruled
  `#482` design (`docs/DESIGN-AUTOSWITCH-CANDIDATES.md#§2.4`) explicitly states
  the reset/delete path is the person removing/emptying the documented platform
  file (Linux `$XDG_CONFIG_HOME/hunmin/user-words.txt` or the
  `HUNMIN_USER_DICT` override; TSF `%APPDATA%\hunmin\user-words.txt`; Android
  app-private `filesDir/user-words.txt`), with user-visible add/edit/learn UI,
  writer and per-frontend reset controls deferred and not claimed. That manual
  path is the separate user-dictionary reset `FE25` distinguishes from the
  suggestion-record reset; adding an in-app action here would contradict the
  ruled design and needs a separate maintainer decision if later requested.
- **Shared candidate frontend application.** `frontends/common/candidate`
  (`apply_options` in `candidate_frontend.c`) currently hard-codes
  `candidate_show_exact=0`, guard/radius defaults, selection defaults and
  derives `candidate_max = max(5, shown_max)` clamped 8. `hunmin_candidate_frontend_configure`
  / `apply_config` accept only enabled/max/min_margin/suggestion_record, and
  fcitx5 `applyCandidateConfig` and IBus `hunmin_state_set_candidate_options`
  pass only those fields. Exposing the new rows without extending this shared
  frontend would overwrite them at every prepare/refresh; `§5` and `§6.2`/
  `§6.3` plan the shared change once under `FE11`.
- **Android write persistence.** `SharedPreferences.Editor.apply()` is
  asynchronous and has no failure callback or return value; `commit()` returns
  a boolean, or the adapter can verify by re-reading the store. `store_failed`
  is observable on Android only through `commit()` or read-back verification.
- **Candidate display/guard options exist in the engine today.** `hm_cand_set_option`
  / `hm_cand_get_option` define `candidate_shown_max` (1..8, default 2 trial),
  `candidate_show_exact` (0/1, default 0), `candidate_max` (1..16, default 5),
  `candidate_min_margin_milli` (>=0, default 0), `candidate_guard_dist0`
  (0/1, default 1), `candidate_guard_suppress_valid` (0/1, default 0),
  `candidate_edit_radius` (0/1, default 1), the #308 selection-key group
  `candidate_select_key_0..7` / `candidate_select_shift_0..7` (derived from the
  canonical `candidate_select_keys` list) and internal `candidate_surface`
  (0 physical / 1 onscreen). `candidate_digit_select` was removed by #308;
  display, exact, margin, guard and list-cap options are user-facing feature
  options exposed now.
- **Existing frontend candidate-enable rows.** Only fcitx5
  (`HunminConfig.CandidateEnabled`, default true) and IBus
  (`candidate-enabled`, default true) have a candidate-enable preference.
  Android's `HunminAdapter.applyCandidateTrialOptions` has no enabled flag
  (only surface/shown/exact/max/margin/guards/select/digit options), and TSF
  has none by the `#482` ruling recorded in `FE24`. No new candidate-enable
  preference is added to TSF or Android.
- **Hanja-key default (ruled 2026-10-31).** The active ruling
  (`wiki/decisions/2026-10-31-hanja-key-default-f9-was-a-test-scaffold.md`) says
  the Hanja key is the default trigger for 한자 입력: Android `KEYCODE_EISU`,
  Windows `VK_HANJA`, fcitx5 `Hangul_Hanja`; F9 was a test scaffold, not a
  shipped default; and the binding is configurable in each frontend's settings
  dialog as the Han/Eng assignment is. Current tree: TSF already has
  `HanjaKey` (`v1:25:0`), Android has the `Hanja` key action and EISU platform
  alternate, while fcitx5 still matches F9 in the adapter and IBus still
  matches fixed `Hangul_Hanja`/`Control_R` values. This design adds configurable
  `hanja_key` rows for fcitx5 and IBus; F9 remains only a test scaffold/optional
  implementation alternate.
- **Existing fcitx5/IBus max-row keys.** `CandidateMax` (fcitx5) and
  `candidate-max` (IBus) are the legacy 1..8 shown cap passed to the shared
  candidate frontend; `candidate_frontend` writes that value as
  `candidate_shown_max` and derives engine `candidate_max = max(5, shown_max)`
  clamped to 8. They are mapped to canonical `candidate_shown_max` in the
  compatibility table; engine list cap `candidate_max` is a separate option
  with domain 1..16.
- **TSF** stores seven values in `HKCU\Software\Hunmin\TSF` (`HangulLayout`,
  `LatinLayout`, `HangulEngKeys`, `HanjaKey`, `CommitUnit`, `Autoswitch`,
  `SpecialMods`). The interim Win32 dialog edits automatic switch and the two
  special-function modifier rows; the WinUI settings application does not yet
  expose `Autoswitch` or `SpecialMods` (disabled placeholder only), so `TSF15`
  is currently violated by those rows. Candidate display/selection options
  remain process-environment overrides; suggestion record has no runtime
  opt-in/reset row on either surface.
- **fcitx5** `HunminConfig` holds eleven rows including `AutoSwitchMod` and
  `VoiceMod`, candidate enabled/max/minimum margin, and suggestion
  record/reset; it has no candidate shown/exact/guard rows and no selection-key
  rows. fcitx5's configuration page is rendered by fcitx5-configtool from this
  schema; `frontends/fcitx5/src/config.h` records that the fcitx5 config
  protocol has no disabled state (`OptionBase` carries no enable flag), only
  description/tooltip. fcitx5 has no language-key list row; its host owns the
  trigger list (`FE13`).
- **IBus** stores the five `FE17` rows plus `#488` special modifiers, candidate
  enabled/max/minimum margin and suggestion record/reset nonce in
  `org.freedesktop.ibus.engine.hunmin`; `managed-triggers` is internal
  bookkeeping. It has no candidate shown/exact/guard rows or selection-key
  rows. Its Gtk window already uses sensitivity for the data gate and a
  validated key list; it does not disable `voice-mod` though the engine refuses
  `VOICE`.
- **Android** stores layouts, commit unit, toolbar style, keypad edge margin,
  swipe-left delete unit, long-press timeout, automatic switch and the
  suggestion-record opt-in in `SharedPreferences` (`hunmin`), and key bindings
  and special modifiers in `hunmin_keys`. `OverlayActivity` exposes layouts,
  window style, keypad settings, automatic switch, key bindings/special
  modifiers and flag-gated suggestion rows; `SettingsActivity` exposes only
  automatic switch. Stored `commit_behavior` and candidate display/guard
  options hard-coded in `HunminAdapter` have no settings row. The on-screen
  keypad uses the fixed `dubeolsik`/`us-qwerty` pair independent of the stored
  hardware layout rows (`KP17`).

---

## 2. Measured inventory of configuration surfaces and gaps

### 2.1 What is an option here

An **option** is a value a person can choose or change on a frontend's
configuration surface. Three nearby things are not options and are recorded so
they are not mistaken for gaps:

1. **Engine policy / requirement**, not a preference: editor input-hint
   bypass (`TSF19`, `HINT-engine-role`), FE21 Hanja conversion cycles, FE23
   focus retention/teardown, secure-field suppression, layout data semantics. These
   must not become user-switchable.
2. **Measurement / test / debug environment seam**: listed in `§2.2`. A seam
   may stay, and must not be the sole setting for a feature the product offers.
3. **Internal bookkeeping**: IBus `managed-triggers`, TSF binding grammar
   internals, Android trace flags, candidate `candidate_surface` selected by
   the host surface. Not a user row.

### 2.2 Environment and build seams (inventory)

| Seam | Where / behaviour | Class | Design treatment |
|---|---|---|---|
| `HUNMIN_DATA_PATH` | engine data search path (else build default; `SPEC-SCHEMA`) | load/portable/test seam | not an option; data availability is evaluated from the loaded context |
| `HUNMIN_DATA_DIR` | TSF context/settings data-directory override, first candidate in TSF's data search | load/test seam | not an option; data availability status explains missing layouts/candidate data |
| `HUNMIN_USER_DICT` | Linux/TSF person-dictionary path override (Android uses app-private path only) | test/portable path seam | not an option; documents the manual file path used as the separate user-dictionary reset per #482; active override reported |
| `HUNMIN_IBUS_LAYOUT` | IBus engine-start override of stored Hangul layout (D3 test/real-use seam) | runtime override (test seam) | not an option; read-back snapshot reports override active and resolved layout so the window does not show a stale stored value as active |
| `HUNMIN_IBUS_AUTOSWITCH` | IBus engine-start override forcing automatic switch ON | runtime override (test/real-use seam) | not an option; read-back reports effective ON/override active |
| `HUNMIN_TSF_INTERIM` | TSF debug/probe escape hatch forcing interim delivery (`1`/`on`/`true`) | debug/probe delivery override | not an option; delivery condition reported with the automatic-switch row; never claims the switch is honoured under interim |
| `HUNMIN_TSF_CANDIDATE_LAT` | TSF `=1` latency logging/probe enable | measurement-only | not an option; no settings surface |
| `HUNMIN_SUGGESTION_ENABLED` | shared suggestion hook (TSF/fcitx5/IBus): non-empty `0` forces OFF, other non-empty forces ON, unset/empty uses stored opt-in | runtime override / test feature flag | stored opt-in row added where missing; read-back reports effective vs stored and the active override; UI never presents masked store as active |
| `HUNMIN_SUGGESTION_INGEST` | shared hook `=0` leaves engine sink unbound while writer stays ON (evaluation arm) | evaluation-only | not an option; evaluation metadata only |
| `HUNMIN_SUGGESTION_RECORD` | build capability: fcitx5/IBus/TSF CMake option `HUNMIN_SUGGESTION_RECORD` (default OFF); Android Gradle property `hunminSuggestionRecord` or environment `HUNMIN_SUGGESTION_RECORD` (default OFF; passed to native build as the same CMake define) | build capability | build-absent capability is recorded in the `FE26` exception table; default-build treatment makes currently inert rows unavailable/omitted with the build reason per frontend (§6.2 fcitx5 inert-row removal, §6.3 IBus hidden rows, §6.1 TSF, §6.4 Android); when built, stored opt-in/reset rows are offered |
| `HUNMIN_TSF_CANDIDATE_*` (`DISPLAY_MAX`, `MIN_MARGIN_MILLI`, `SELECT_KEY`, `SELECT_SHIFT`, `GUARD_SUPPRESS_VALID`, `HIDE_EXACT`) | TSF per-layer measurement overrides (old phase trial) | runtime override / test seam | stored rows added (`§6.1`); precedence becomes `TSF12` environment → registry → default; read-back reports an active override rather than presenting the store as active |
| `HUNMIN_TSF_HANGUL_LAYOUT`, `..._LATIN_LAYOUT`, `..._TOGGLE_KEYS`, `..._HANJA_KEY`, `..._COMMIT_UNIT`, `..._AUTOSWITCH`, `..._SPECIAL_MODS` | TSF tier-F1/config test overrides (`TSF12`) | test seam (runtime override) | remain; read-back reports active overrides |
| `HUNMIN_TSF_SETTINGS_EXE` | launcher path override for the settings exe / test stand-in | install/test seam | not an option |
| `HUNMIN_TRACE` and Android `trace_case` / `trace_source` prefs | trace capture controls | test/measurement seam | not an option |

### 2.3 TSF — stored, exposed, and gaps

Store: `frontends/tsf/src/config.h` / `config.cpp`, read order environment →
`HKCU\Software\Hunmin\TSF` → default (`TSF12`). Surfaces: interim Win32 dialog
(`settingsdialog.cpp`) and WinUI 3 exe (`settings-ui/`).

| Option | Store key / current default | Owner | Interim | WinUI | Gap |
|---|---|---|---|---|---|
| Hangul layout | `HangulLayout`, `sin3-p2` | shared/engine layout data | yes | yes | — |
| Latin layout | `LatinLayout`, `us-qwerty` | shared/engine layout data | yes | yes | — |
| Language-toggle bindings | `HangulEngKeys`, empty = platform physical Han/Eng key plus stored chords | host key binding, engine classification | yes, capture | yes, capture | reset/default and read-back wording |
| Hanja/candidate key | `HanjaKey`, `v1:25:0` (bare Hanja) | host binding, engine candidate open | yes, capture | yes, capture | reset/default |
| Commit unit | `CommitUnit`, `word` | engine preference | yes | yes (writes on change) | dependency against automatic switch |
| Automatic switch | `Autoswitch`, `0` | engine (`ReqMode13`) | yes, engine-derived label/state | **no** (disabled placeholder) | missing on WinUI (`TSF15`); engine masks under syllable policy; store must not claim ON when effective is 0 |
| Special-function modifiers | `SpecialMods`, empty = engine defaults | shared special-chord table, host applies | yes, `AUTOSWITCH`/`VOICE` combos | **no** | missing on WinUI; `VOICE` offered though TSF refuses it; `AUTOSWITCH` depends on automatic-switch availability including word commit |
| Candidate displayed rows | only `HUNMIN_TSF_CANDIDATE_DISPLAY_MAX`, default 2 (provisional) | engine candidate model + shared display mapping | no | no | environment-only; expose as `candidate_shown_max` 1..8 default 2 |
| Candidate exact-entry visibility | only `HUNMIN_TSF_CANDIDATE_HIDE_EXACT`, default 1 (maps to `candidate_show_exact` 0) | engine candidate model | no | no | environment-only; expose `candidate_show_exact` 0/1 default 0 (inverse of hide) |
| Candidate minimum margin | only `HUNMIN_TSF_CANDIDATE_MIN_MARGIN_MILLI`, default 0 | engine candidate model | no | no | environment-only; expose `candidate_min_margin_milli` >=0 (env range 0..2000000000) |
| Candidate list cap | derived `maxN = displayMax > 5 ? displayMax : 5` capped 8 | engine candidate model | no | no | expose `candidate_max` 1..16; when the stored row is absent derive legacy `min(16, max(5, candidate_shown_max))` so shown max > 5 and stored 8 keep the current list cap |
| Candidate guards/radius | `candidate_guard_dist0=1`, `candidate_guard_suppress_valid` env default 0, `candidate_edit_radius=1` | engine candidate model | no | no | expose guard options (0/1) and edit radius; env override remains test seam |
| Candidate selection keys | `CandidateSelectKeys` canonical list, default `F1,F2,,,,,,`; legacy `HUNMIN_TSF_CANDIDATE_SELECT_KEY`/`_SHIFT` env stay internal/test-only | engine candidate model, #308 contract | yes (per-rank capture/validated rows) | yes | resolved by #308; shared canonical codec, rank gating, reset/read-back |
| Suggestion record opt-in / reset | build-time `HUNMIN_SUGGESTION_RECORD`; runtime only `HUNMIN_SUGGESTION_ENABLED` env; no TSF stored opt-in/reset | shared FE25 record state | no | no | add stored `SuggestionRecord` opt-in + reset action on both surfaces; report env override; runtime opt-in is required by `FE25`/`FE26`, not an open policy question |
| Person user dictionary | path `HUNMIN_USER_DICT` or `%APPDATA%\hunmin\user-words.txt` | person-owned data (`FE25`), read-only load | no | no | not a settings value row or action; reset is manual file removal per #482 (`docs/DESIGN-AUTOSWITCH-CANDIDATES.md#§2.4`), no in-app reset control (recorded `FE26` exception/deferral); existing read-only load only |

Additional TSF constraints already ruled and to preserve: the interim delivery
cannot carry the automatic switch (`docs/DESIGN-FRONTEND.md#§2.1`), so the
automatic-switch row names the support condition on that surface rather than
claiming the running host honours it; the WinUI exe is out of process and
cannot see the live host's delivery mode (`TSF14`, issue #215). No TSF
candidate-enable preference is added (`#482` ruling recorded in `FE24`): under
automatic switch ON, candidate display is active whenever data is prepared.

### 2.4 fcitx5 — `HunminConfig` rows and gaps

Store: `frontends/fcitx5/src/config.h`, rendered by fcitx5-configtool.

| Row | Default | Owner | Gap / dependency need |
|---|---|---|---|
| `HangulLayout` | `sin3-p2` | shared/engine | list from engine; stale/unsupported handling alongside engine |
| `LatinLayout` | `us-qwerty` | shared/engine | same |
| **(language-key list)** | no row; host global trigger | platform (`FE13`) | recorded `FE17`/`FE26` exception: fcitx5 owns no language-key row; configured trigger key is read by the host for labels/chords |
| **`HanjaKey`** | new stored row; default `Hangul_Hanja` (fcitx keysym spelling); F9 only a test scaffold | host key binding, engine candidate open | configurable row per ruling 2026-10-31; validated keysym |
| `CommitBehavior` | `word` | engine preference | `syllable` masks automatic switch off (`#207`) — dependent rows disabled/normalised |
| `AutoSwitch` | `false` | engine `ReqMode13` | annotation shows engine chord and data status; dependency with commit unit and data status; no per-row reset control |
| `AutoSwitchMod` | empty = engine default | shared special-chord table | unavailable when automatic switch unavailable (data or syllable commit); relies on fcitx global trigger key (`FE13`) |
| `VoiceMod` | empty = engine default | shared special-chord table | fcitx5 refuses `VOICE` (no voice recorder) — currently active-looking inert row; disable with reason |
| `CandidateEnabled` | `true` | host feature + engine/shared candidate frontend | keep existing preference; unavailable/off-with-reason when candidate data absent |
| `CandidateMax` | `2` (provisional) | shared candidate config | **legacy shown cap** (1..8, maps to canonical `candidate_shown_max`); not engine `candidate_max` |
| `CandidateMinMarginMilli` | `0` | engine candidate model | depends on candidate feature; expose engine value and restore default |
| `SuggestionRecord` | `false` | shared FE25 record | depends on candidate feature/record build; currently defined even in default build and calls stubs (inert row) — default build must omit/disable with build reason or record build-capability exception |
| `SuggestionReset` | `false`, one-shot | shared FE25 record action | action row, not a persisted preference; same default-build inert-row treatment as `SuggestionRecord` |
| — | — | — | Missing: separate engine list cap (`candidate_max`), `candidate_show_exact`, guards/edit radius, candidate selection key/shift (#308), overall reset action, `VOICE` unavailable state. No user-dictionary reset row is missing: #482 rules manual file removal, not an in-app action. The configurable `HanjaKey` row is added by this design (`§6.2`). |

### 2.5 IBus — GSettings rows and gaps

Store: `frontends/ibus/schema/org.freedesktop.ibus.engine.hunmin.gschema.xml`,
applied by `frontends/ibus/store/store.c`; Gtk window in
`frontends/ibus/settings/ui.c` plus `--print` read-back path in `main.c`.

| Key | Default | Owner | Gap / dependency need |
|---|---|---|---|
| `hangul-layout` | `sin3-p2` | shared/engine | stale id falls back with reason; expose resolved/read-back state in window |
| `latin-layout` | `us-qwerty` | shared/engine | same |
| **`hanja-keys`** | new stored row; default `Hangul_Hanja` plus physical-key spelling `Control_R` (IBus hotkey grammar, both validated) | host key binding, engine candidate open | configurable row per ruling 2026-10-31 |
| `commit-unit` | `word` | engine preference | dependency with `autoswitch` and automatic-switch modifier |
| `autoswitch` | `false` | engine `ReqMode13` | window already disables with data-status sentence; sync from engine exists; syllable masking must show effective 0 with policy reason |
| `auto-switch-mod` | empty | shared special-chord table | disable with same reason when automatic switch unavailable (data or syllable commit) or language key list has no usable key |
| `voice-mod` | empty | shared special-chord table | IBus refuses `VOICE`; currently shown active |
| `switch-keys` | `['Hangul', 'Alt_R']` | host language-key list + daemon trigger reconcile | validation reasons exist; dependency against special modifiers; reset restores entries no longer owned after keys leave the list |
| `candidate-enabled` | `true` | host feature + shared candidate frontend | keep existing preference; disable/off with reason when candidate data unavailable |
| `candidate-max` | `2` (provisional) | shared candidate config | **legacy shown cap**, schema range 1..8 maps to canonical `candidate_shown_max`; not engine `candidate_max` |
| `candidate-min-margin-milli` | `0` | engine candidate model | depends on candidate feature; schema range 0..1000000000 |
| `suggestion-record` | `false` | shared FE25 record | depends on candidate feature and build capability; live nonce ordering exists; window rows are hidden under `#ifdef HUNMIN_SUGGESTION_RECORD` in default builds (record build-capability exception) |
| `suggestion-reset-nonce` | `0` | shared FE25 action | action nonce; reset availability; same default-build hidden treatment |
| `managed-triggers` | empty | internal bookkeeping | not user row |
| — | — | — | Missing: separate engine list cap, `candidate-show-exact`, guard/edit-radius options, candidate selection keys (#308), reset controls for other rows, unavailable-state enforcement beyond autoswitch, `VOICE` unavailable state. No user-dictionary reset row is missing: #482 rules manual file removal. The configurable `hanja-keys` row is added by this design (`§6.3`). |

### 2.6 Android — preferences, surfaces and gaps

Stores: `SharedPreferences` `hunmin` (`HunminPrefs.kt`; keys declared also in
`HunminInputMethodService.kt`) and `hunmin_keys` (`KeyBinding.kt`); platform
`Settings.System` haptics are a host switch read per press, not an owned
option. Surfaces: `OverlayActivity` (in-keyboard dialog) and `SettingsActivity`
(system IME settings entry).

| Option | Store / default | Owner | Overlay | SettingsActivity | Gap / dependency need |
|---|---|---|---|---|---|
| Hangul hardware layout | `layout_hangul` (legacy `layout` fallback), `sin3-p2` | shared/engine | yes | **no** | SettingsActivity lacks; fixed soft keypad pair is independent (`KP17`) |
| Latin hardware layout | `layout_latin`, `us-qwerty` | shared/engine | yes | **no** | same |
| Commit unit | `commit_behavior`, `word` | engine preference | **no** | **no** | stored but no setting row; dependency with automatic switch |
| Automatic switch | `autoswitch` (last engine read-back), `false` | engine `ReqMode13` | yes, engine-derived | yes, engine-derived | good reference for data-gate reason; syllable masking must be reflected |
| Toolbar/window style | `input_view_style`, `one_line`; choices `one_line`, `two_line` | host presentation | yes | **no** | host-owned; SettingsActivity lacks; reset |
| Keypad swipe-left delete unit | `swipe_left_delete`, `key`; choices `key`, `syllable`, `word`, `all` | host keypad gesture | yes (keypad section) | **no** | host-owned; depends on soft-keypad feature existing (not current visibility); reset |
| Keypad edge margin | `keypad_edge_margin`, `2` percent; choices 0,1,2,3,5,8 | host keypad geometry | yes (keypad section) | **no** | host-owned; availability = soft-keypad feature, not visibility; reset |
| Keypad long-press timeout | `long_press_timeout_ms`, `200`; choices 100..500 ms | host keypad gesture | yes (keypad section + top-level badge) | **no** | host-owned; availability = soft-keypad feature; reset |
| Key bindings | `hunmin_keys` values for `HangulEng`, `Voice`, `AutoToggle`, `Hanja`; default platform alternates / EISU / empty | host binding, engine classifier | yes (key-binding section, capture) | **no** | conflict warning only (defined precedence, not an impossible combination); reset to defaults |
| Special-function modifiers | `special_mods`, `v1:<fn>:<mods>;...`, empty = engine defaults; functions AUTOSWITCH, VOICE | shared special-chord table, host applies | yes | **no** | dependency on host capability (VOICE recognizer, AUTOSWITCH data and word commit) and language key; permission is prompt-on-use, not unavailability; reset |
| Suggestion record opt-in / reset | `suggestion_record_enabled`, `false`; reset action | shared FE25 record | flag-gated yes | **no** | rows compiled only when Gradle property/env `hunminSuggestionRecord`/`HUNMIN_SUGGESTION_RECORD` is ON (default OFF); build-capability exception when absent; dependency on candidate feature and record build; offline vs connected; reset controls on both surfaces |
| Candidate presentation: shown/exact/max/margin/guards/radius | hard-coded on layer: surface 1, shown max 2, show exact 0, candidate max 5, margin 0, guard dist0 1, guard suppress valid 0, edit radius 1, trial digits off for on-screen | engine/shared candidate model | **no** | **no** | not user-settable; expose display/guard/margin/list-cap rows (no candidate-enable preference on Android); depend on candidate surface/data; #308 policy/defaults apply only to selection-key/shift/digit group |
| Candidate selection keys | canonical `candidate_select_keys` not offered; layer rank bindings zeroed | engine candidate model, #308 contract | **no** | **no** | recorded `FE26` exception: on-screen tap selection stays; physical candidate surface out of scope per #482 |
| Person user dictionary | no stored value; `filesDir/user-words.txt` read-only | person-owned data (`FE25`) | no | no | not a settings value or action; reset is manual removal of the app-private file per #482 (`docs/DESIGN-AUTOSWITCH-CANDIDATES.md#§2.4`), no in-app reset action (recorded `FE26` exception/deferral); existing read-only load only |
| Editor input hints (`inputType`) | none | shared policy + host mapping (`HINT-engine-role`) | read-only state, not a row | none | not a user option; secure/numeric behavior is requirement, not preference |
| Keycap corner hints/sublabels | drawn from layout data (`KP13`, `KP16`) | host presentation + layout data | not a row | none | data-derived; no separate user option in this design |

Existing Android patterns to reuse: `HunminPrefs`/`KeyBindings` storage and the
service-installed `ImeSettings` callback bus. `SettingsActivity` often opens
with no connected service (its class comment records the shipped flow); it can
create a local engine context/data directory like `AutoSwitchSettings.offline()`
to evaluate layout/data/capability dependencies from installed data. Reserve
`unknown-host-state` for live host state that truly cannot be answered offline
(for example the live TSF delivery mode or a currently running layer value),
not for all engine dependencies.

---

## 3. Option ownership and one definition per option

### 3.1 Owners and the shared model

Every option declares exactly one **owner**:

- **engine/shared-owned**: the value changes behaviour the engine or shared
  frontend layer owns (layouts, commit policy, automatic switch, candidate
  model options, special-function chord bindings, suggestion-record runtime
  state). The engine/shared layer validates it and returns the value it holds;
  the frontend stores the preference and presents the read-back. Where the
  engine's contract masks a value instead of refusing the setter (automatic
  switch under syllable commit), the effective read-back is authoritative and
  the dependency guard disables/normalises before write.
- **host-owned**: the value changes only host integration or presentation
  (window style, keypad geometry/gesture tuning, Android capture bindings, TSF
  Win32 virtual-key list, suggestion opt-in storage). The host validates its
  own value; where the engine consumes it (language-key list, candidate
  selection key), the host also confirms the engine's classification or
  acceptance.

The option **definition** — canonical id, category, owner, type/domain,
dependency declarations, whether it is a persisted value or a destructive
action, and its reset semantics — lives once in the shared option model
(`§5`). The **value** lives in exactly one persistence home per frontend
(registry value, GSettings key, fcitx5 config option, SharedPreferences key)
and the **default** stays in the same store declaration that owns it today
(`TSF12`, GSettings schema, fcitx5 option initializer, Android preference
constant). The shared model asks the adapter for the default rather than
carrying a second literal; a test asserts the declared default and the
adapter's store default agree. This preserves
`docs/OPTIONS-MEASURED.md#§IBC` ("the schema is their only home") and avoids a
second default home.

Actions are modeled beside values but not persisted as preferences:
suggestion-record reset, restoring an option's default, and restoring all
options in a section. An action has no stored "on" state after it completes.
The person-owned user dictionary is not an action or option here: under the
ruled `#482` design its separate reset is manual removal/emptying of the
documented platform file, and per-frontend in-app reset controls remain
deferred (recorded in the `FE26` exception table).

### 3.2 Categories and canonical option IDs

One category list is shared by every surface, mapped to host labels:

1. **Layout** — Hangul layout, Latin layout.
2. **Input** — commit unit, automatic switch, language-key bindings/list.
3. **Candidate** — enabled (where already offered), shown cap, list cap,
   minimum margin, exact-entry visibility, guard options, edit radius, and the
   #308 canonical `candidate_select_keys` list.
4. **Special functions** — automatic-switch modifier, voice-input modifier,
   and any future engine special function, sourced from the engine's
   `hunmin_special_function` vocabulary.
5. **Suggestion record / user dictionary** — record opt-in and record reset;
   the person-owned user dictionary is not an option here (the documented
   platform file and its manual removal are the separate reset path per
   `#482`).
6. **Keypad / presentation (host-owned)** — Android keypad erase unit, edge
   margin, long-press timeout, toolbar style; TSF host-only items.
7. **Input hints / presentation** — only if a host genuinely offers a user
   choice; editor-hint policy is a requirement, not an option.

Canonical shared option IDs and native store mappings (this is the table the
shared model and tests use; a legacy key name never defines a second option):

| Category | Canonical ID | fcitx5 key | IBus key | TSF key | Android key |
|---|---|---|---|---|---|
| Layout | `hangul_layout` | `HangulLayout` | `hangul-layout` | `HangulLayout` | `layout_hangul` (legacy `layout`) |
| Layout | `latin_layout` | `LatinLayout` | `latin-layout` | `LatinLayout` | `layout_latin` |
| Input | `commit_unit` | `CommitBehavior` | `commit-unit` | `CommitUnit` | `commit_behavior` |
| Input | `autoswitch` | `AutoSwitch` | `autoswitch` | `Autoswitch` | `autoswitch` |
| Input | `language_keys` | not a row (`FE13` exception) | `switch-keys` | `HangulEngKeys` | `hunmin_keys` binding `hangul_eng` |
| Input | `hanja_key` | `HanjaKey` (new; default `Hangul_Hanja`) | `hanja-keys` (new; default `Hangul_Hanja`, `Control_R`) | `HanjaKey` | `hunmin_keys` binding `hanja` |
| Candidate | `candidate_enabled` | `CandidateEnabled` | `candidate-enabled` | not a row (`FE26` exception; `FE24` #482) | not a row; no preference (`FE26` exception) |
| Candidate | `candidate_shown_max` | `CandidateMax` (legacy key, shown cap) | `candidate-max` (legacy key, shown cap) | `CandidateShownMax` (new) | `candidate_shown_max` (new) |
| Candidate | `candidate_max` | `CandidateListMax` (new) | `candidate-list-max` (new) | `CandidateListMax` (new) | `candidate_max` (new) |
| Candidate | `candidate_show_exact` | `CandidateShowExact` (new) | `candidate-show-exact` (new) | `CandidateShowExact` (new) | `candidate_show_exact` (new) |
| Candidate | `candidate_min_margin_milli` | `CandidateMinMarginMilli` | `candidate-min-margin-milli` | `CandidateMinMarginMilli` (new) | `candidate_min_margin_milli` (new) |
| Candidate | `candidate_guard_dist0` | `CandidateGuardDist0` (new) | `candidate-guard-dist0` (new) | `CandidateGuardDist0` (new) | `candidate_guard_dist0` (new) |
| Candidate | `candidate_guard_suppress_valid` | `CandidateGuardSuppressValid` (new) | `candidate-guard-suppress-valid` (new) | `CandidateGuardSuppressValid` (new) | `candidate_guard_suppress_valid` (new) |
| Candidate | `candidate_edit_radius` | `CandidateEditRadius` (new) | `candidate-edit-radius` (new) | `CandidateEditRadius` (new) | `candidate_edit_radius` (new) |
| Candidate | `candidate_select_keys` | `CandidateSelectKeys` | `CandidateSelectKeys` | `candidate-select-keys` | not offered (`FE24`/`#482` tap-only exception) |

The #308 handoff resolved the selection-key vocabulary above; the earlier
per-rank `candidate_select_key` / `candidate_select_shift` / `candidate_digit_select`
rows are retired/internal (rank options are derived from the one canonical
list by the shared codec and are not separate user rows).
| Special | `special_autoswitch_mod` | `AutoSwitchMod` | `auto-switch-mod` | `SpecialMods` entry `AUTOSWITCH` | `special_mods` entry `AUTOSWITCH` |
| Special | `special_voice_mod` | `VoiceMod` | `voice-mod` | `SpecialMods` entry `VOICE` | `special_mods` entry `VOICE` |
| Suggestion | `suggestion_record_enabled` | `SuggestionRecord` | `suggestion-record` | `SuggestionRecord` (new) | `suggestion_record_enabled` |
| Suggestion | `suggestion_record_reset` (action) | `SuggestionReset` one-shot | `suggestion-reset-nonce` | new reset action | reset action |
| Host UI | `toolbar_style` | — (not offered) | — (not offered) | — (not offered) | `input_view_style` |
| Host UI | `keypad_delete_unit` | — (not offered) | — (not offered) | — (not offered) | `swipe_left_delete` |
| Host UI | `keypad_edge_margin` | — (not offered) | — (not offered) | — (not offered) | `keypad_edge_margin` |
| Host UI | `keypad_long_press_timeout` | — (not offered) | — (not offered) | — (not offered) | `long_press_timeout_ms` |
| Host UI | `key_binding_voice` | — (not offered) | — (not offered) | — (not offered) | `hunmin_keys` `voice` |
| Host UI | `key_binding_auto_toggle` | — (not offered) | — (not offered) | — (not offered) | `hunmin_keys` `auto_toggle` |

Where a frontend has no row for a **shared or engine canonical ID**, the
exception is the one recorded in the `FE26` exception table; no frontend
invents a second canonical id for the same value. **Native mapping uniqueness:** each canonical ID maps to at most one
native store key/entry per frontend, and one native store key/entry is mapped
by at most one canonical descriptor (`language_keys` is the single descriptor
for TSF `HangulEngKeys` / Android `hangul_eng`; `hanja_key` is the single
descriptor for TSF `HanjaKey` / Android `hanja`); no duplicate host-UI alias
rows are added. Collection-valued native keys such as TSF/Android
special-modifier maps map one different entry per canonical function
descriptor. Host UI rows marked `— (not offered)` are host-only presentation
options that frontend does not offer (for example Android keypad geometry is
not a TSF or fcitx5 surface); they are exempt from the missing-row rule and
need no exception entry. The person-owned user dictionary is deliberately not
in this table: it is person-owned data with a manual file reset, not a
configuration option.

### 3.3 Persistence, live apply, read-back, reset

The write sequence is one shared contract, implemented by each adapter's
storage/apply callback:

1. **Read** the stored preference using the frontend's documented store (with
   environment override only where `TSF12`/test seams already say so), and
   record whether an environment override is active.
2. **Evaluate** its declared dependencies against a fresh snapshot (`§4.1`).
   An unavailable or invalid request is refused before storage; the surface
   shows the reason and keeps the last effective value.
3. **Write** the requested value to the host store only when the shared model
   permits it as a valid request. A store write is not complete until the
   adapter confirms it succeeded. If storage fails (`hunmin_tsf_config_save`
   returns false; GSettings write reports failure; Android `SharedPreferences.Editor.commit()`
   returns false or a follow-up read-back does not match the requested value —
   note `apply()` is asynchronous with no failure signal, so Android must use
   `commit()` or read-back verification for `store_failed`), the status is
   `store_failed`; the previous persisted/effective value stays visible, the
   failure is reported, and no new value is presented as stored or active. If
   `commit()` is avoided on the UI thread, the read-back verification path
   defines `store_failed` instead.
4. **Apply** to the live owner (engine option write, layer rebuild, or host
   widget update). Live apply must not silently break an in-flight word;
   existing delivery rules stay with their owners (`FE5`, `FE23`, engine layer
   rebuild semantics).
5. **Read back** the effective value (`hunmin_buffered_preedit_get_option` /
   `hunmin_ic_get_option`, data status, layout resolution, host state,
   effective override state). If the engine masks or clamps, the read-back is
   what the surface displays. For engine-owned values whose effective state is
   masked by a dependency (for example automatic switch under syllable commit),
   the stored value is normalised to the effective read-back with the reason so
   the store cannot claim an impossible ON; the UI shows the effective value
   and reason. A refused, clamped or failed write is reported as such.
6. **Reset** writes the adapter's store default through the same
   evaluate/write/apply/read-back sequence. Resetting the suggestion-record
   action invokes the record owner and never writes a fake persisted value.
   Where the host presentation has no per-row reset control, one explicit
   reset action for the section performs the same step; every value row has a
   reachable reset path on every surface (per-row or section action). Resets
   are user actions, never automatic. Person-owned user-dictionary reset is
   not a UI action: it is manual file removal at the documented path per
   `#482`.

Read-back states are part of the model: `effective`, `stored`, `override`
(environment or debug seam active), `status` (`ready`, `unavailable` with
reason, `refused` with reason, `clamped` with effective value, `store_failed`
with reason, `unknown-host-state`). Presentation renders `effective` for active
controls and reports the rest; it never shows the requested value as active
until the read-back agrees.

### 3.4 Per-option domains and defaults (current tree)

These are the measured domains/defaults the shared descriptor and tests pin.
Values marked provisional are the current trial values, not rulings.

| Canonical option | Domain / default (owner and host bounds) |
|---|---|
| `hangul_layout` | layout id string; supported and mode `hangul`; default `sin3-p2` |
| `latin_layout` | layout id string; supported and mode `latin`; default `us-qwerty` |
| `commit_unit` | `word` / `syllable`; default `word` |
| `autoswitch` | 0/1; default 0; effective 0 with policy reason under `HUNMIN_COMMIT_PER_SYLLABLE` |
| `language_keys` | host binding list; TSF `v1:<vk>:<mods>;...` empty = physical Han/Eng alternate; IBus keysym pattern list default `Hangul`, `Alt_R`; Android key action default platform alternates/EISU; fcitx5 no row (`FE13`) |
| `hanja_key` | fcitx5 `HanjaKey` keysym spelling default `Hangul_Hanja`; IBus `hanja-keys` hotkey list default `Hangul_Hanja` plus physical-key spelling `Control_R`; TSF `v1:<vk>:<mods>`, default `v1:25:0`; Android key binding default EISU (`KEYCODE_EISU`) with platform alternates; F9 is a test scaffold only |
| `candidate_enabled` | 0/1; default 1; fcitx5 and IBus only |
| `candidate_shown_max` | 1..8; default 2 (provisional); existing fcitx5 `CandidateMax`/IBus `candidate-max` are 1..8 and map here; shared frontend clamps `max_rows` 1..8 |
| `candidate_max` | engine 1..16 default 5 when explicitly stored or unconstrained; **when the row is absent the effective list cap is the legacy derivation `min(16, max(5, candidate_shown_max))`** (so legacy shown cap 8 yields list cap 8, preserving current fcitx5/IBus `CandidateMax`/`candidate-max`=8 and TSF `displayMax`>5 behaviour); once the user sets the row, its stored 1..16 value is used; legacy max-row input remains 1..8 |
| `candidate_show_exact` | 0/1; default 0 (exact typed entry hidden) |
| `candidate_min_margin_milli` | engine accepts int >= 0; default 0; host storage bounds: fcitx5 int option, IBus schema 0..1000000000, TSF env 0..2000000000 (new stored row uses captured host bound), Android new row uses 0..2000000000; negative is invalid |
| `candidate_guard_dist0` | 0/1; default 1 |
| `candidate_guard_suppress_valid` | 0/1; default 0 |
| `candidate_edit_radius` | 0/1; default 1 |
| `candidate_select_keys` | canonical 8-slot list (max 103 chars); each slot empty, `F1..F12`, `Shift+F1..F12`, `U+XXXX`, `Shift+U+XXXX` (canonical US printable); default `F1,F2,,,,,,`; explicit digit/Space tokens allowed; invalid/empty falls closed to the default; engine rank bindings `candidate_select_key_0..7` / `_shift_0..7` are derived and not separate user rows; `candidate_digit_select` is retired |
| `special_autoswitch_mod` | empty = engine default (`Ctrl`), `ctrl`/`alt`/`shift`/`ctrl+alt`/`super`; requires word commit and autoswitch data ready |
| `special_voice_mod` | same modifier domain; requires host VOICE capability (not merely permission grant on Android) |
| `suggestion_record_enabled` | 0/1; default 0; effective follows `HUNMIN_SUGGESTION_ENABLED` override when set; requires record build capability and candidate feature; build-absent rows omitted/disabled with reason per frontend |
| `suggestion_record_reset` | action; no persisted on-state; available when record capability built |
| `toolbar_style` | `one_line` / `two_line`; default `one_line` |
| `keypad_delete_unit` | `key` / `syllable` / `word` / `all`; default `key` |
| `keypad_edge_margin` | 0, 1, 2, 3, 5, 8 percent; default 2 |
| `keypad_long_press_timeout` | 100, 150, 200, 300, 400, 500 ms; default 200 |
| key bindings | host binding grammar/action defaults; conflicts resolved by the documented host precedence with the effective winner shown |

---

## 4. Dependency model

### 4.1 One evaluator, three inputs

Dependencies are evaluated once in the shared layer, not per surface. The
evaluator takes:

- the **option declarations** (what depends on what, and what can be selected
  given the domain);
- a **capability/status snapshot** produced by the adapter from the owner's own
  answers where it can: layout resolution (`hunmin_ctx_layout_supported`,
  `hunmin_ctx_layout_mode`), automatic-switch data status
  (`hunmin_ctx_autoswitch_data_status`) and commit policy, candidate readiness
  and status for the active surface/layout (`hunmin_ctx_candidate_prepare` /
  candidate frontend prepare result; `§5.3`), special-function host support
  (`hunmin_special_host.supports` / engine special peek), build capabilities
  (suggestion record compiled, voice recognizer present), effective env/debug
  overrides, and host availability (connected IME, soft-keypad feature
  present);
- the current **stored/effective values** of the options the rule references.

An adapter never hand-codes a dependency predicate in a surface. It supplies
snapshot fields and renders the evaluator's state and reason. If a dependency
needs a fact the adapter cannot answer, the result is `unknown-host-state`
with the missing fact named, not a guessed enabled row. On Android
`SettingsActivity` without a connected service, installed data and a local
engine context can answer data/layout/capability facts; only truly live host
state is `unknown-host-state` (`§6.4`).

### 4.2 Rules per option family

The following are the initial dependency declarations. They are data in the
shared model; new options (including #308 selection-key options) add rows
rather than code branches.

| Option family | Requires | Unavailable / effective rule | Reason shown |
|---|---|---|---|
| Hangul layout / Latin layout | engine data directory and a supported layout of matching `mode` | no supported layout for slot; stored id unresolved → resolved default reported; write of wrong-mode/unsupported id refused | data missing / unsupported layout / wrong mode; resolved value |
| Commit unit | always available (`word`/`syllable`); changes what dependent rows may hold | never unavailable; selecting `syllable` makes automatic switch effective 0 (engine read-back masks; reason accessor names policy), disables its row before write, and disables automatic-switch special-function modifier | dependency reason on dependent rows, not on commit unit |
| Automatic switch | engine `ReqMode13` state; modes data + candidate recognition data ready; **word commit policy** | data missing/broken or commit unit `syllable`: row disabled with reason; syllable case disables/normalises before write because the engine setter does NOT refuse on syllable (it returns true and stores raw ic state; `get_option` returns 0 and `hunmin_buffered_preedit_autoswitch_reason` names the policy); stored/readback normalised to 0 so it cannot claim ON; candidate/judgement paths already treat effective state as OFF (`#207` test) | engine status detail (specific missing/broken component); `hunmin_buffered_preedit_autoswitch_reason` for syllable policy |
| Language-key bindings/list | host binding surface; engine classifier accepts grammar; platform physical alternate rules | key cannot be captured (modifier-only, reserved/refused grammar) or host owns trigger and offers no row (`FE13`); fcitx5 has no list row (exception) | invalid/reserved key; platform-owned trigger exception |
| Special-function modifier (`VOICE`) | host supports voice function/capability; language key/chord namespace valid | host refuses function (`VOICE` on TSF/fcitx5/IBus) or no voice recognizer/path on Android; ungranted Android `RECORD_AUDIO` is NOT unavailability (available; prompt/explain on use) | function unsupported by this frontend/device; chord invalid; permission prompt note |
| Special-function modifier (`AUTOSWITCH`) | same prerequisites as automatic switch (data ready **and word commit policy**), plus language key/chord namespace valid | automatic switch unavailable, including `syllable` commit policy; disable with the same reason as the automatic-switch row; do not claim an active chord override while unavailable | same reason as automatic switch row; invalid modifier |
| Candidate feature (data/presentation) | candidate model supported by active surface; candidate data present and prepared for active layout pair; engine option accepted | candidate data absent/broken, surface has no candidate presentation, or surface out of scope (Android physical candidate surface under `#482`; TSF has no candidate-enable row under `#482`); Android no candidate-enable option | data missing/broken; surface unsupported; model option not applicable |
| Candidate display options (shown cap, list cap, margin, exact visibility, guards, edit radius) | candidate feature available; engine accepts range | feature off/absent; value outside declared domain; engine read-back clamps/rejects; shown count effective = `min(shown_max, returned list, 8)`, list cap and shown cap are separate (raising shown max does not widen engine list; raising list cap `candidate_max` is its own option); clamp reported with effective value | prerequisite off; data unavailable; range/validation; effective/clamped value |
| Candidate selection keys (#308 handoff) | candidate feature available; selection-key surface exists (not Android #482 tap-only); shared codec accepts the list; no conflict with Hanja/language/special bindings | candidate feature off/absent; tap-only/out-of-scope surface; invalid/duplicate token; key collides with a host/binding action (refused with the winner named) | prerequisites; tap-only/out-of-scope; conflict owner; grammar rejection |
| Suggestion record opt-in | record capability built; candidate feature available; stored opt-in exists; effective override check | build flag absent; candidate feature unavailable/off; env `HUNMIN_SUGGESTION_ENABLED` forces OFF/ON → effective state reported and stored value shown as masked, never active when env masks it | not built in / candidate unavailable / env override active / no producer |
| Suggestion record reset | record capability built | build flag absent | not built in |
| Android keypad rows (delete unit, edge margin, long-press timeout) | soft-keypad feature/surface exists for the build/device | **not** current visibility; a hardware keyboard may add an informational note that the keypad is hidden for this editor, while rows remain persistable/resettable; unavailable only if build/device has no soft-keypad surface | feature absent; informational hidden-for-editor note |
| Android key bindings/special modifiers | host binding surface; physical/hardware key event; function capability | action cannot be triggered (unsupported function/no voice path); ungranted permission is prompt-on-use, not disabled; conflicts keep documented precedence and show winner | unsupported on this device; conflict winner; permission note |
| Host presentation rows (toolbar style, TSF layout/key list) | host surface exists | row not applicable on that entry point (recorded exception rather than inert row) | exception from the `FE26` exception table |

Additional cross-option rules encoded once:

- **Automatic switch under syllable commit:** engine `set_option` returns true
  and stores raw ic state when data exists; layer `get_option` masks it to 0
  and `hunmin_buffered_preedit_autoswitch_reason` names
  `HUNMIN_COMMIT_PER_SYLLABLE`. The shared evaluator disables the row and
  normalises stored/read-back to 0 before relying on it; a test proves
  candidate/judgement paths treat the state as OFF and the store/read-back
  cannot claim ON. No new engine refusal boolean is assumed.
- **Automatic-switch special modifier under syllable commit:** the chord cannot
  produce an active switch state; the row is disabled with the same reason and
  transitions with the commit unit. Existing seeding in
  `applySpecialModsToLayer`, `hunmin_state_set_special_mods`, TSF dialog and
  Android `SpecialBindings` must not make the row look available.
- **Candidate counts:** raising `candidate_shown_max` above the engine list cap
  is valid when engine mapping defines effective shown count as
  `min(shown_max, returned list, 8)`; the effective/clamped value is reported.
  Raising list cap `candidate_max` is a separate option in 1..16. When the
  `candidate_max` row is absent, the legacy derivation
  `min(16, max(5, candidate_shown_max))` preserves the current behaviour for
  shown max 6..8; when the row is explicitly stored its value is used and the
  effective shown count is `min(shown_max, returned list, 8)`. Out-of-domain
  values are rejected by the engine/domain check.
- **Binding conflicts:** a chord used by two actions follows the existing host
  binding owner rules (Android warning + precedence; TSF appends unavoidable
  physical alternate; IBus drops/reports invalid entries). The shared model
  reports the conflict/winner; a chord that can never fire (grammar-refused,
  reserved, platform-impossible) is unavailable with the reason.
- **Host-default preservation / failure:** unavailable options do not silently
  rewrite stored values except owner-normalised read-back (automatic switch
  under syllable). A store write failure is `store_failed`; reset always runs
  through the same path.

### 4.3 What the user interface does

- **Disabled with a visible reason** is the default on toolkits that support a
  disabled state (WinUI, Win32, Gtk, Android). The reason names the concrete
  missing/broken prerequisite or capability, not merely "disabled". Existing
  patterns to preserve: TSF automatic-switch row names the specific
  missing/broken component; IBus Gtk dims and shows the sentence; Android
  `SettingItem` carries `enabled` + reason badge.
- **Hidden** is reserved for a row that does not belong to that surface at all
  (a feature the frontend does not implement, an option whose surface is out of
  scope, or a build without the feature). The omission is recorded in the
  `Frontend configuration exceptions (FE26)` section or the frontend's own
  SPEC with its reason.
- **Cannot select an impossible combination:** a disabled control is not
  activatable; a write that bypasses the control (capture, config file edit,
  stale window, external `gsettings` write, configtool field) still goes
  through the evaluator and is refused/clamped; the surface shows the owner's
  read-back and refusal.
- **Backend rejection / masked effective value:** the surface keeps the
  previous effective value, refreshes from read-back, and shows the status line
  or row reason. If automatic switch is disabled under syllable commit, the
  row shows OFF/unavailable with the policy reason even though the raw ic field
  may hold 1; the store is normalised to effective 0. An external write
  (GSettings change, registry edit) re-evaluates on the next refresh/live
  notification and shows the same effective state.
- **Store write failure:** a failed persistence write shows `store_failed`,
  leaves the previous value visible and does not mark the request as active.
- **Environment override active:** the row reports the override and effective
  value; the stored preference is not presented as active while an override
  masks it.
- **Change in prerequisite:** when an option changes (commit unit, automatic
  switch, candidate data prepared, keypad feature/page state, override
  unset/set), the evaluator re-runs and dependent rows update immediately.
- **Unknown host state:** when no owner answer exists offline (live host state
  only), rows whose dependency cannot be evaluated show unavailable/unknown
  with the named limitation rather than acting as active.

### 4.4 fcitx5 host presentation constraint (approved exception)

fcitx5-configtool has no disabled widget state in its config protocol
(`frontends/fcitx5/src/config.h`: `OptionBase` carries no enable flag; only
compile-time `HiddenOption`/`ConditionalHidden` and description/tooltip). This
is a measured host constraint, not a reason to drop dependency enforcement.
**Maintainer ruling 2026-12-25 (option A): approved as a documented
host-toolkit exception (`docs/SPEC-FRONTEND.md` exception table).** The row
stays visible with its annotation `Description`/`ToolTip` naming the reason,
and the adapter rejects/clamps the write in `setConfig`/`onChange`, rewriting
the config to the engine's read-back. The pre-write guard and read-back are
part of the requirement, not optional; no separate fcitx5 settings executable
is proposed or added.

---

## 5. Shared home and implementation shape

### 5.1 Where the shared model lives

The option model and dependency evaluator are host-neutral shared behaviour
and live once in `frontends/common/config/` (a C library/header compiled into
each frontend's adapter/settings process, as the shared candidate, trace,
suggestion and session modules already are). It owns:

- the canonical option descriptors, categories and cross-frontend native-key
  mapping;
- the dependency declarations and `evaluate(snapshot, request)` result;
- reset/action semantics and read-back/refusal states.

`libhunmin` remains the owner/source of truth for engine-owned values and their
validation; this design adds no per-option state to the core. The shared
candidate frontend in `frontends/common/candidate` is also updated once under
`FE11` (`§5.4`) so its layer-option application passes the complete canonical
candidate option set instead of overwriting it with hard-coded defaults. If the
existing public read-back cannot answer a dependency (for example a candidate data
status distinguishing missing from broken, or a resolved layout status), the
engine gets an append-only read-only query with a closed status enum, accepted
deliberately in `libhunmin/tests/abi/symbols.txt` under `FE15`; the exact
symbol name is an implementation decision, not fixed here. Adapters keep only
host storage, storage defaults, UI widgets, key capture and capability mapping
(`FE11`).

### 5.2 Adapter contract (conceptual)

Each frontend supplies one adapter with the same shape; no UI class contains a
dependency branch:

- `snapshot()` — reads owner status and host capability fields plus
  environment-override state; returns values plus status/reason enums, never
  localized prose.
- `read(id)` / `read_default(id)` — reads the single store home and its
  default.
- `write(id, value)` — persists only a request the shared evaluator allowed;
  returns persistence success/failure.
- `apply(id, value)` — pushes to the engine/layer or host view and returns the
  owner's answer.
- `readback(id)` — asks the owner what it effectively holds.
- `reset(id)` / `reset_all()` — invokes the same write/apply/read-back path
  with defaults; reset actions invoke the owning action.
- `label`/`reason` resources — host UI turns status/reason enums into its own
  localized text. No localized reason is stored in configuration or shared
  state.

A code sketch only (illustrative, not an implementation):

```c
/* frontends/common/config/option_model.h (shape only) */
typedef enum {
    HUNMIN_CFG_OWNER_ENGINE_SHARED,
    HUNMIN_CFG_OWNER_HOST
} hunmin_cfg_owner;

typedef enum {
    HUNMIN_CFG_OK = 0,
    HUNMIN_CFG_UNAVAILABLE,   /* prerequisite/data/host capability missing */
    HUNMIN_CFG_INVALID,       /* outside domain / malformed */
    HUNMIN_CFG_REFUSED,       /* owner's apply rejected the value */
    HUNMIN_CFG_CLAMPED,       /* owner defined a different effective value */
    HUNMIN_CFG_MASKED,        /* owner masks effective value under a dependency */
    HUNMIN_CFG_STORE_FAILED,  /* persistence write did not succeed */
    HUNMIN_CFG_UNKNOWN_HOST   /* offline/live dependency cannot be answered */
} hunmin_cfg_status;

typedef struct {
    const char *id;              /* canonical shared option id */
    hunmin_cfg_owner owner;
    int kind;                    /* value or action */
    /* type/range/enum, native name per frontend, dependencies; defaults from store */
} hunmin_cfg_option;

/* evaluate one request against a fresh snapshot; fills state/reason/effective */
hunmin_cfg_status hunmin_cfg_evaluate(const hunmin_cfg_option *opt,
                                      const hunmin_cfg_snapshot *snap,
                                      const hunmin_cfg_value *desired,
                                      hunmin_cfg_result *out);
```

The actual API is deliberately not fixed here; the invariants are: one table,
no per-UI rules, status/reason are enums, and UI-localized text is outside the
stored value.

### 5.3 Engine read-back status requirements and ABI step

Existing calls cover most dependencies:

- layouts: `hunmin_ctx_layout_supported`, `hunmin_ctx_layout_mode`,
  `hunmin_ctx_layout_id`, and the frontend's resolve-slot rule;
- automatic switch: `hunmin_buffered_preedit_set_option/get_option("autoswitch")`
  (effective getter masks under syllable), `hunmin_buffered_preedit_autoswitch_reason`,
  and `hunmin_ctx_autoswitch_data_status`;
- special functions: `hunmin_buffered_preedit_special_chord`, `special_bind`,
  `special_peek`, `special` and the host `supports` callback;
- candidate display/guard options: `hunmin_buffered_preedit_set_option/get_option`
  for `candidate_shown_max`, `candidate_show_exact`, `candidate_max`,
  `candidate_min_margin_milli`, `candidate_guard_dist0`,
  `candidate_guard_suppress_valid`, `candidate_edit_radius`, `candidate_surface`,
  and the #308 `candidate_select_keys` list / derived rank options
  `candidate_select_key_0..7` / `candidate_select_shift_0..7` (`candidate_digit_select`
  is retired; `hunmin_ctx_candidate_data_status` provides the owner status);
- suggestion record: candidate process opt-in/reset functions, the record hook
  effective state including `HUNMIN_SUGGESTION_ENABLED`, and build capability.

The gap is a **representable answer for why** candidate presentation is
unavailable: `hunmin_ctx_candidate_prepare` returns a boolean and does not
distinguish absent data, malformed data and unsupported surface/layout, while
`FE26` requires a specific reason. The implementation plan is a read-only
append-only status query from the engine (closed enum, one provider of the data
status) or an equivalent status derived from the engine's own prepare result
plus its declared missing/broken components, never a second readiness
computation in a frontend. This is an implementation choice within `FE11`/
`FE15`, not a policy ruling; if new symbols are added they require deliberate
ABI acceptance and updating `libhunmin/tests/abi/symbols.txt`.

### 5.4 Shared candidate frontend option application (`frontends/common/candidate`)

The shared candidate frontend is the single home for layer-option application
used by fcitx5 and IBus (and the `hunmin_candidate_warm_probe` path), so its
change is planned here once rather than per adapter:

- Extend the shared configure/apply interface (currently
  `hunmin_candidate_frontend_configure` / `apply_config` accepting only enabled,
  shown max, minimum margin and suggestion record) to accept the canonical
  candidate option set: `candidate_shown_max`, `candidate_max`,
  `candidate_show_exact`, `candidate_min_margin_milli`, `candidate_guard_dist0`,
  `candidate_guard_suppress_valid`, `candidate_edit_radius`, `candidate_surface`
  (host-set; 0 for these physical surfaces), and the #308 selection-key group
  once defined. Missing/unspecified fields use the documented defaults rather
  than overwriting stored rows.
- Change `apply_options()` so it no longer unconditionally writes
  `candidate_show_exact=0`, guard/radius constants, `select_key=0`,
  `select_shift=0`, `digit_select=1` or a derived
  `candidate_max = max(5, shown_max)` over the configured values. When
  `candidate_max` is absent, apply the compatibility fallback
  `min(16, max(5, candidate_shown_max))`; when explicitly supplied, apply its
  1..16 value. `candidate_surface` remains caller-supplied and is not forced to
  0 for surfaces beyond the physical path. `hunmin_candidate_warm_probe` uses
  the same canonical option set/fallback so the off-key-path warm probe cannot
  desynchronise from the configured layer.
- Update fcitx5 `applyCandidateConfig()` / `HunminConfig` option passing and
  IBus `hunmin_state_set_candidate_options()` / `apply_config` to give the full
  canonical set, including the new display/exact/list-cap/margin/guard/radius
  rows; preserve existing defaults for unset fields and the legacy shown-cap
  mapping (`CandidateMax`/`candidate-max` → `candidate_shown_max`). The shared
  frontend does not own settings storage or UI; adapters still map their store
  keys to the canonical option set.
- TSF and Android pass their layer options through their own adapter paths
  (`tsf.cpp#RebuildLayer`, `HunminAdapter.applyCandidateTrialOptions` → stored
  option wiring) because they do not use the fcitx5/IBus shared frontend path;
  both use the same canonical names/domains and the same absent-row fallback.
- Tests: `candidate-frontend` must prove every canonical option round-trips
  from configure/apply to the engine option read-back and survives
  prepare/refresh without being overwritten; preserve legacy tests for
  `CandidateMax`/`candidate-max` and TSF env `DISPLAY_MAX` values 5..8. Add
  fcitx5/IBus settings tests that change each new row and observe the engine
  option and candidate display behavior.

---

## 6. Per-frontend plan

All four adapters call the same `frontends/common/config` evaluator; each
section names only what changes in host integration and presentation. Every
value row gets a reachable reset path; every action has its own distinct
action id, confirmation (for destructive resets) and test.

### 6.1 Windows TSF — WinUI 3 and interim Win32 dialog

**Store, precedence and rows.** Extend `HunminTsfConfig`
(`frontends/tsf/src/config.h`) with the missing stored rows, each following the
**same `TSF12` order everywhere: environment override → registry → default**:
the candidate display options (`CandidateShownMax`, `CandidateListMax`,
`CandidateShowExact`, `CandidateMinMarginMilli`, `CandidateGuardDist0`,
`CandidateGuardSuppressValid`, `CandidateEditRadius`), suggestion record opt-in
(`SuggestionRecord`) and the reset actions. Existing environment variables
`HUNMIN_TSF_CANDIDATE_*` map to the same canonical options and become overrides
in that order, not a separate store-above-environment policy. Candidate
selection key/shift/digit rows are added only through the #308 integration
contract (`§7`); no defaults are invented here. Keep existing values/defaults
unchanged; migrate the candidate read sites from process-only values to the
`TSF12` order **environment → registry → default**; the current effective
defaults (shown 2, show exact 0,
margin 0, guard dist0 1, guard suppress 0, list cap derived as
`min(16, max(5, candidate_shown_max))` when absent, preserving displayMax > 5) are
preserved. Record an active env override in read-back so the UI does not show a
masked stored value as active. `HUNMIN_TSF_CANDIDATE_LAT` and test overrides
remain measurement/test seams; no user feature is env-only once the rows exist.

**Registry as the TSF state channel (issue #71 constraint kept; maintainer
ruling 2026-12-25, option B).** The WinUI settings exe does not link the
engine and holds no candidate logic. The registry is the shared state channel
in both directions; no native read-only probe library, installer staging or
engine-link change is added.

- **Stored preferences (user-editable) and TIP owner-intended writes.**
  `HKCU\Software\Hunmin\TSF` keeps
the existing seven values (`HangulLayout`, `LatinLayout`, `HangulEngKeys`,
`HanjaKey`, `CommitUnit`, `Autoswitch`, `SpecialMods`) and gains the new
canonical rows (`CandidateShownMax`, `CandidateListMax`, `CandidateShowExact`,
`CandidateMinMarginMilli`, `CandidateGuardDist0`, `CandidateGuardSuppressValid`,
`CandidateEditRadius`, `SuggestionRecord` + one-shot reset values/actions as
appropriate). Settings surfaces write the user-requested rows; the live TIP is
also a legitimate preference writer for **owner-initiated transitions only**:
`Autoswitch` when it services the `HUNMIN_SPECIAL_AUTOSWITCH` chord
(`CTextService::SpecialPerform` reads the engine option and persists the new
state — existing ReqMode13/TSF behaviour and tests are preserved, not removed),
and owner-normalisation of a refused/masked engine-owned value as specified
below. Every TIP read of preferences uses the unchanged `TSF12` order
**environment override → registry → default**.
- **Serialized preference write protocol.** All preference writers (settings
exe, interim dialog where reachable, and the TIP owner-initiated writes) use
one per-user named mutex (`Local\HunminTsfConfigWrite`) around
read-modify-write:
  1. Validate all values/terminators before writing; read current stored values
     and `ConfigRevision` under the mutex.
  2. Merge only the fields this writer owns or the user changed (settings
     writes changed rows only; a TIP chord/normalisation write changes only its
     single owner field). Do not rewrite untouched fields from a stale
     snapshot; if `ConfigRevision` changed between read and write, re-read and
     merge again or fail with a retryable `store_failed` reason.
  3. Write only the changed preferences individually (not the whole seven-slot
     `hunmin_tsf_config_save` snapshot), then increment and write
     `ConfigRevision` last as the commit marker. A successful settings write or
     TIP chord/normalisation write both bump `ConfigRevision` and become the
     revision the TIP publishes in `HostState`.
  4. **Partial-failure semantics:** on any value write failure, do not bump
     `ConfigRevision`; attempt to restore already-written values from the
     pre-read snapshot under the same mutex and report `store_failed`. If
     rollback also fails (or the revision write itself fails after value
     writes), leave `ConfigRevision` at the previous value, publish/report
     `store_failed` (TIP publishes a refused/unknown status for the affected
     row and the previous effective value), and never present the partial
     snapshot as stored/applied. If a retry succeeds, it is a new serialized
     write.
  5. After a successful TIP chord/normalisation write, the TIP publishes
     `HostState` with the same bumped `ConfigRevision` and the effective/
     status/source values so the UI sees the change as applied rather than
     pending. If an environment override masks `Autoswitch`, the TIP still
     persists the engine answer as before but publishes `Source=env` and the
     override-effective value; the UI does not claim the stored value is
     active.
- **ConfigRevision and storage failure.** A sibling `ConfigRevision`
REG_DWORD (monotonic, bumped on every successful settings or TIP
preference write; never bumped on failure) records the stored edit
generation. Storage failure (`hunmin_tsf_config_save`/registry write false or
the partial-failure case above) shows `store_failed` and leaves the previous
effective/persisted value visible.
- **Published effective/dependency state (TIP-owned, read-only to the UI).**
The live TIP publishes its owner answers under a separate subtree
`HKCU\Software\Hunmin\TSF\HostState\<pid>` — only the TIP writes it; the
settings exe and interim dialog never write there. The schema is shared as
plain constants (no engine link): `SchemaVersion` REG_DWORD = 1,
`ProcessStartTime` REG_QWORD (Unix ms, guards PID reuse), `PublishedAtUnixMs`
REG_QWORD (written last as the publish commit marker), `ConfigRevision`
REG_DWORD (the applied preference generation), `DeliveryMode` REG_DWORD
(native/interim), and for each canonical row `Effective.<id>` REG_SZ,
`Status.<id>` REG_DWORD (closed enum: ready/unavailable/refused/clamped/masked/
unknown), `Reason.<id>` REG_SZ (closed reason code, never localized prose),
`Source.<id>` REG_DWORD (`registry`, `env`, `default`, `build-absent`, host
capability). The TIP publishes after `Activate`, `ApplyConfigStore` /
`hunmin_tsf_apply_config_store`, every layout/config rebuild and dependency
state change (data status, delivery mode, env override, candidate readiness,
record build), with `PublishedAtUnixMs`/revision written last; it removes or
marks its subkey on `Deactivate`/process teardown. Publish failures are logged
and leave the previous generation, which readers treat as stale rather than
current.
- **Freshness and staleness.** The settings exe enumerates `HostState\*`,
accepts only entries with `SchemaVersion` = 1, a `ProcessStartTime` matching the
live process for that PID (checked with the Win32 process query; absent/dead
or PID reuse = stale), a complete generation (all expected row values present;
partial read retried once, then stale) and `ConfigRevision` at least the stored
revision while showing which revision was applied. A live publisher with an
older `ConfigRevision` than the stored preference is **pending apply**, not
stale: its effective values are shown as the live host's current state while
the newer saved preference is shown as pending, never as active. Multiple live
TSF host processes may publish different states (for example native vs interim
delivery): the UI considers all live entries, uses the common effective/status
only when all live hosts agree, and otherwise marks the row `unknown-host-state`
with the per-host difference named rather than picking one host's value as
active.
- **Absent or stale state.** With no live publisher, stale schema/process/
incomplete read, or no TSF host running, the settings exe shows stored
preferences as **saved/unconfirmed**, not active; dependency-dependent rows are
unavailable with the reason `no live host state`/`stale host state`. Static
format/domain validation that needs no engine (types, ranges, keysym/binding
grammar, layout id characters) still runs before save; no candidate/ranking/
judgement logic is duplicated in the exe. A save while no host is live is
labelled pending apply and becomes confirmed only when a live TIP publishes it.
- **Timing after a modal save.** `ITfFnConfigure::Show` waits for the settings
exe to exit and then calls `hunmin_tsf_apply_config_store`; therefore the
current dialog cannot display the result of that post-exit apply. It labels a
save as saved/pending until an existing published generation confirms it; on
the next opening/refresh the TIP's published `Status`/`Effective`/`Reason` is
shown (including `refused`/`masked` and the engine effective value), while the
stored preference that was normalised is visible as such. The UI never turns a
pending/refused stored value into an active state on its own.

**Both surfaces (`TSF15`).** Bring the WinUI exe to parity with the interim
dialog: automatic-switch row with engine/data-status label and exact
missing/broken component or syllable-policy reason; special-function modifier
rows with unsupported `VOICE` disabled with reason and `AUTOSWITCH` disabled
with the same prerequisite reason as the automatic-switch row; candidate
display/guard rows; suggestion-record runtime opt-in/reset on both surfaces
when built. Both surfaces read the same row model/reason codes and render them.
Reset controls: both surfaces provide per-row reset or one explicit
"restore defaults" action per section plus the suggestion-record reset action;
each writes defaults through the same apply/read-back path; destructive resets
confirm.

**Dependencies specific to TSF.** Automatic switch: data status and word
commit; under syllable commit the row is disabled, engine effective reads 0
with `hunmin_buffered_preedit_autoswitch_reason`, and stored value is
normalised to 0 so it cannot claim ON. Interim delivery caveat stays the
condition wording already ruled (`docs/DESIGN-FRONTEND.md#§2.1`, issue #215),
not misrepresented as a data prerequisite; the TIP publishes `DeliveryMode`
and the effective/support status so the UI names the condition without
claiming the switch is honoured in interim delivery. Special `AUTOSWITCH` modifier
requires word commit and data ready; special `VOICE` is unsupported on TSF and
disabled with reason. Candidate display/guard rows require candidate data
prepared for the active pair; TSF has no candidate-enable preference
(`#482`) and must not add one. Suggestion record requires build capability;
when built, runtime opt-in/reset is required and `HUNMIN_SUGGESTION_ENABLED`
env override is reported by read-back/published `Source`. The person-owned user
dictionary is
loaded read-only from `HUNMIN_USER_DICT`/`%APPDATA%\hunmin\user-words.txt`;
under the ruled `#482` design its separate reset is manual removal/emptying of
that documented file, with no in-app reset action or control (recorded `FE26`
exception).

**Tests.** Extend tier-F1 `tsf-config-test` / `tsf-test` (and the flagged-ON
record build test) for every row's store round trip, default, reset, `TSF12`
precedence with env override read-back, dependency states, engine read-back,
syllable normalisation (store/readback cannot claim ON; candidate/judgement
paths OFF), legacy `HUNMIN_TSF_CANDIDATE_DISPLAY_MAX` > 5 list-cap behavior,
short-option/absence defaults, both-surface row parity, and the registry state
channel: TIP publish schema/generation/effective/status/reason/source, stale
and PID-reuse rejection, missing/partial state, pending `ConfigRevision`, save
failure, partial-failure/rollback semantics, multiple-host disagreement, and
that the settings exe never opens or links the engine (issue #71 constraint).
TSF chord tests must cover `HUNMIN_SPECIAL_AUTOSWITCH` serviced-transition
persistence to `Autoswitch` with `ConfigRevision` bump and matching published
`HostState` visibility, and concurrent settings edit + chord write preserving
both changes via serialized read-modify-write/merge (no whole-snapshot
clobber). No in-app user-dictionary reset action
is claimed or tested; existing read-only load tests remain. Live WinUI rendering
and capture remain `[person]`/device-bound as today.

### 6.2 fcitx5 — `HunminConfig`

**Rows.** Keep existing eleven rows and add the missing candidate display/guard
rows (`CandidateShowExact`, `CandidateListMax`/`candidate_max`, guard options,
edit radius), the configurable `HanjaKey` row (default `Hangul_Hanja` keysym
spelling per the 2026-10-31 ruling; F9 is only a test scaffold/optional
implementation alternate), and selection-key rows only when #308 defines
them. Existing
`CandidateMax` maps to canonical `candidate_shown_max` (legacy 1..8 key
retained; display label updated/clear it is the shown cap); when `candidate_max`
is absent the shared fallback `min(16, max(5, candidate_shown_max))` preserves
legacy `CandidateMax`/`candidate-max` = 8 and shown values 6..8. `CandidateEnabled`
stays the only fcitx5 candidate-enable preference. Canonical IDs/native names
are the shared table (`§3.2`); all options use one descriptor definition. The
`frontends/common/candidate` option-application change (`§5.4`) must be made
once for fcitx5/IBus rather than per adapter: `applyCandidateConfig()` passes
the complete canonical candidate set so exact/guards/radius/list-cap/selection
rows are not overwritten by hard-coded defaults.

**Dependency enforcement.** `setConfig`/`onChange` and `reloadConfig` go
through the shared evaluator and owner write guard before applying. A row
whose prerequisite is unavailable is annotated with the reason in its
description/tooltip; an impossible write is rejected/clamped, read-back is
saved into config, and configtool shows effective value. `AutoSwitch` keeps its
annotation label/status and shows syllable-policy disabled state/effective 0;
`AutoSwitchMod` is unavailable with the same reason; `VoiceMod` is unavailable
with "fcitx5 has no voice recorder" reason. Candidate rows are unavailable
when candidate data is absent; candidate display rows are exposed now (not
deferred to #308). Suggestion record/reset follow shared record state; in the
default build (`HUNMIN_SUGGESTION_RECORD=OFF`) the currently inert
`SuggestionRecord`/`SuggestionReset` rows must not look active: omit them or
show unavailable with the build-capability reason (recorded in the `FE26`
exception table), and only offer stored opt-in/reset in flag-ON builds. Add an
explicit reset-defaults action row (one-shot option pattern) that resets all
value rows to their store defaults through the evaluator; keep the
suggestion-record reset as its own action. The fcitx5 configtool
no-disabled-state limitation is the approved host-toolkit exception
(maintainer ruling 2026-12-25, option A; recorded in the `FE26` exception
table): rows remain visible with reason, the pre-write guard/clamp and
engine/host read-back apply, and no separate fcitx5 settings executable is
proposed. Person-owned user dictionary has no in-app reset action; its manual
file removal path is documented per `#482` (recorded `FE26` exception).

**Tests.** Extend fcitx5 config/UI tiers (`engine-d1-fcitx5`, `engine-d2-ui`
and their config cases) with dependency state, rejected/masked write
normalising to read-back, store failure, reset actions, persistence, env
override reporting, candidate display rows through the shared candidate
frontend (`candidate-frontend` covers the option round-trip), legacy
`CandidateMax`=8 behavior, default-build vs flag-ON suggestion row treatment,
and #308 selection rows once defined. Record any approved host exceptions in
`docs/SPEC-FRONTEND.md` §"Frontend configuration exceptions (FE26)" or the
frontend's own SPEC (`SPEC-TSF.md`, `SPEC-ANDROID-KEYPAD.md`). The `HanjaKey`
row must be configurable and the hook must honour the stored value (not
adapter-fixed F9); test default `Hangul_Hanja`, set/read-back/reset and that
the Hanja window opens on the configured key, with validated keysym spelling
(F9 remains a test scaffold only).

### 6.3 IBus — GSettings and settings window

**Schema and read-back.** Keep `org.freedesktop.ibus.engine.hunmin` as the
single store/default home. Add `hanja-keys` rows default `['Hangul_Hanja',
'Control_R']` (public keysym spelling plus the physical-key value, both
validated with the stored-key grammar and configurable in the window like the
Han/Eng list; no daemon trigger-list edit), plus candidate display/guard rows (`candidate-show-
exact`, `candidate-list-max`, guard/radius rows) with canonical mapping; retain
`candidate-max` as legacy `candidate_shown_max` alias; when `candidate_max` is
absent use the shared fallback `min(16, max(5, candidate_shown_max))`; add #308
selection rows when defined. The `frontends/common/candidate` change (`§5.4`)
and `hunmin_state_set_candidate_options()` must pass the full canonical set
from the store and stop hard-coded overwrites. `switch-keys` already validates stored entries and reports
invalid ones; `voice-mod` becomes unavailable with the "IBus refuses VOICE"
reason; `auto-switch-mod` disabled with the same prerequisite reason as
`autoswitch` (data or syllable policy). `--print` reports stored value, owner
read-back, effective/override state, status/rejection reason and effective
values for tests; no private content. In default builds the window already
hides `suggestion-record`/reset rows under `#ifdef HUNMIN_SUGGESTION_RECORD`;
keep that omission as the recorded build-capability exception (schema keys
remain but no offered row), and offer stored opt-in/reset only in flag-ON
builds.

**Window.** `frontends/ibus/settings/ui.c` renders rows from the shared
evaluator using Gtk sensitivity + reason labels for all dependent rows
(automatic-switch data/syllable gate, candidate data/feature off, unsupported
function, invalid key list, env overrides, record build). Remove/disable
`voice-mod` with reason. Add a `hanja-keys` row edited with the same key-capture
and validation helper as `switch-keys`; capture and stored values are read back
from the hook's configured key set. Missing rows and dependency transitions refresh on
GSettings `changed` and window focus. Add explicit reset controls/actions:
per-row reset or a section reset action plus the suggestion-record reset action;
reset writes schema defaults through the same apply/read-back path. For
`switch-keys` reset, restore entries in
`managed-triggers` that are no longer owned by the resulting `switch-keys`
list; a default reset still owns `Hangul`/`Alt_R`, so those daemon trigger
entries remain removed; tests assert the exact resulting lists rather than
claiming the daemon trigger list returns to its pre-edit state. Suggestion reset
remains the GSettings nonce action and live apply watcher re-reads. Person-owned
user dictionary has no in-app reset; its manual file removal path is documented
per `#482` (recorded `FE26` exception).

**Tests.** Extend `engine-d1-ibus-settings`, `engine-d1-ibus-settings-persist`
and `engine-d2-ibus-settings-ui` with every row's set/apply/read-back/reset,
store failure, dependency transitions, syllable masking, environment override
states, invalid-store rejection, `hanja-keys` default `Hangul_Hanja`/`Control_R`
capture/validation/read-back/reset, candidate display rows through the shared
candidate frontend, legacy `candidate-max`=8 behavior, default-build vs flag-ON
suggestion row treatment, managed-trigger reset exact lists. Keep the memory vs
keyfile backend split from `docs/OPTIONS-MEASURED.md#§IBC-5`. No in-app
user-dictionary reset action is claimed or tested; existing read-only load paths
remain.

### 6.4 Android — `OverlayActivity` and `SettingsActivity`

**One row model, both entry points.** Put Android rows in a shared Kotlin row
model driven by the shared C option evaluator (via JNI or a thin extension
using the existing bridge). Both `OverlayActivity` and `SettingsActivity` render
the same row list: `SettingsActivity` must not stay automatic-switch-only.
Offline it creates a local engine context/data directory like
`AutoSwitchSettings.offline()` to evaluate installed data, layout support,
candidate readiness, build capability and stored/default values from a fresh
layer. Only live host state (currently connected service/layer, active editor
mode/page, live delivery condition) is `unknown-host-state`; do not mark all
engine dependencies unknown offline. Writes from either Activity go through
`ImeSettings` callbacks when connected and the offline helper path otherwise,
then re-render from read-back. Android `SharedPreferences.Editor.apply()` is
asynchronous with no failure callback, so a store write is confirmed for
`store_failed` reporting by using `commit()` (boolean return) or by re-reading
the stored value after write and comparing; if a row remains on `apply()`, the
adapter must perform the read-back verification and report `store_failed` when
the stored value does not match. Tests cover a failed `commit()`/mismatched
read-back leaving the previous effective value visible.

**Rows to add/fix.**
- Add the missing **commit unit** row (`commit_behavior`) to both surfaces.
- Add candidate display/guard/margin/list-cap rows now (new stored prefs
  `candidate_shown_max`, `candidate_max`, `candidate_show_exact`,
  `candidate_min_margin_milli`, `candidate_guard_dist0`,
  `candidate_guard_suppress_valid`, `candidate_edit_radius`) matching current
  trial defaults (2, 5, 0, 0, 1, 0, 1) with current engine domains; absent
  `candidate_max` uses the shared fallback `min(16, max(5, candidate_shown_max))`;
  stop relying solely on hard-coded `applyCandidateTrialOptions` values and
  pass stored/effective values into layer options. No candidate-enable
  preference is added to Android. Candidate selection
  key/shift/digit rows follow #308 once defined; on-screen tap selection
  remains, and physical candidate surface is out of scope (`#482`) with
  recorded exception.
- Keep keypad rows (delete unit, edge margin, long-press timeout) available
  whenever the soft-keypad feature exists on the build/device, **not** gated
  on current visibility. A hardware keyboard may show an informational note
  that the keypad is hidden for this editor; persistence and reset remain
  available (`KP12`/`KP17`; soft keypad fixed pair independent of hardware
  layout rows). Add reset for each row.
- Key bindings/special modifiers: `VOICE` availability is a device capability
  question (recognizer/voice path); if no recognizer exists, disable with
  reason. An ungranted `RECORD_AUDIO` permission is **not** unavailability:
  `SpecialServices.supports` returns true for VOICE, `startVoiceInput()` asks
  for permission on use; show a permission-prompt note and test unavailable
  (no recognizer) vs permission-prompt state. `AUTOSWITCH` modifier depends on
  data status and word commit. Key conflicts keep existing precedence warning
  and effective winner; impossible/reserved chords are refused. Reset returns
  each binding to platform default/alternate.
- Suggestion record opt-in/reset: expose flag-gated rows on both surfaces when
  the Gradle property `hunminSuggestionRecord` or environment
  `HUNMIN_SUGGESTION_RECORD` builds the capability; in default builds record as
  build-capability exception in the `FE26` exception table instead of an inert
  row or hidden env-only switch. Both surfaces share offline/connected handling.
- Person-owned user dictionary: read-only `filesDir/user-words.txt` load only;
  no in-app reset action is added. Under the ruled `#482` design its separate
  reset is manual removal/emptying of that documented app-private file
  (recorded `FE26` exception); if the maintainer later requests an in-app
  reset, that is a separate feature decision.
- Input hints/keycap hints: no new user option; editor-hint policy remains
  shared requirement (`HINT-engine-role`, `TSF19`); keycap hints are
  layout-data presentation (`KP13`, `KP16`). Maintainer ruling 2026-12-25
  (option A) closes the scope question: these stay non-options; any future
  hint-display preference is a separate future feature/ruling.

**Tests.** Extend JVM unit tests (`engine-android-e1` family: new
row-model/dependency tests plus existing `AutoSwitchTest`, `CandidateSurfaceTest`,
`Keypad*Test`, `SpecialBindingsTest`, `SecureEditorTest`-adjacent policy
where relevant) for every row, dependency transitions, reset/persistence,
offline local-context evaluation vs `unknown-host-state`, store failure via
`commit()` boolean/read-back verification, refusal/read-back, candidate display
rows and absent `candidate_max` fallback, VOICE unavailable vs permission
note, keypad rows with hardware keyboard hidden note, and both Activity row
parity. Device/E2E rounds for rendered dialogs remain `[device]`; unit tests
must not require an emulator. No in-app user-dictionary reset action is
claimed or tested; existing read-only user-word load tests remain.

---

## 7. Candidate selection-key integration contract (issue #308)

Status: **resolved by the #308 handoff (2026-12-25)**. The contract below is
the handoff record; #308 implemented `candidate_select_keys` (default
`F1,F2,,,,,,`, explicit digit/Space tokens when configured, `candidate_digit_select`
removed), derived rank options and `hunmin_ctx_candidate_data_status`, and
`docs/IMPLEMENTATION-498.md` records how the shared model/frontends consume it.
The earlier "until #308 defines" wording below is historical context, not an
open item. Candidate display/exact/margin/guard/list-cap options are exposed
under `FE26` (`§3.4`, `§4.2`, `§6`).

- **Ownership.** Issue #308 owns the candidate selection-key option set,
  their defaults, the fate of `candidate_digit_select`, and the engine's
  selection precedence. The shared option model consumes those definitions as
  `candidate`-category descriptors; it must not define a second key option or
  copy a digit/key map into a frontend.
- **Names and identity.** Every candidate selection option has one canonical
  descriptor id that maps to the engine option name(s) chosen by #308. If #308
  replaces `candidate_digit_select` with a new option set, the shared table
  changes entry-by-entry (add new, mark old internal/migrated); no frontend UI
  condition is edited to add a second key source. Until #308 defines them, the
  rows are recorded as waiting for definition (design-record exception in the
  `FE26` context), not fabricated.
- **Dependencies.** Selection-key rows are evaluated under the candidate
  dependency rules in `§4.2`: candidate feature available and a selection-key
  surface exists. A tap-only/out-of-scope surface (`#482`, e.g. Android
  on-screen trial) exposes the option as unavailable with reason unless #308
  explicitly defines key selection for it. Collisions with language key, Hanja
  key, special chords or higher-precedence actions use the engine's own
  classifier/precedence; UI names the winner or refuses an impossible/no-effect
  binding.
- **Defaults and migration.** Stored values for whatever option names #308
  settles are migrated by the #308 implementation (including a removed
  `candidate_digit_select` key: ignore/retire under the generic unknown-key
  rule rather than letting it become a hidden active setting). Until #308
  lands, the descriptor table carries current engine names as unexposed /
  placeholder entries and the existing env seams remain test/measurement seams.
- **Tests required from the integrating change.** For every new #308 option:
  dependency-disabled states (candidate off/data absent/no key surface),
  set/persist/read-back/reset, refusal on conflict/reserved value, and the
  removal/retirement path for superseded option names. Added to shared model
  tests and per-frontend settings tests in the same change that implements
  #308; no duplicate option definitions merged first.

---

## 8. Compatibility and migration

- **Existing stores remain readable.** No existing registry value, GSettings
  key, fcitx5 config key or Android preference changes name/default in this
  design. New options are added with defaults equal to today's effective
  values; missing keys use those defaults; unknown keys are ignored/reported,
  never guessed. Legacy candidate max-row keys are explicitly mapped as
  `§3.2`/`§3.4` say (`CandidateMax`/`candidate-max` → canonical
  `candidate_shown_max`); engine list cap uses new canonical `candidate_max`
  keys. When the new `candidate_max` row is absent, its effective list cap is
  the legacy derivation `min(16, max(5, candidate_shown_max))`, so a migrated
  `CandidateMax`/`candidate-max` value of 8 or TSF env `DISPLAY_MAX` > 5 keeps
  the pre-change list cap rather than dropping to 5; tests cover those legacy
  inputs and a newly stored 1..16 value.
- **Environment overrides keep their documented precedence only as seams.**
  `TSF12` **environment → registry → default** remains for every TSF row
  including the migrated candidate rows; the candidate `HUNMIN_TSF_CANDIDATE_*`
  variables retain measurement meaning as overrides, but each option also has
  a stored row/UI so no user-facing feature is environment-only (`FE26`). An
  active env override is reported by read-back so a UI does not present a
  masked store value as active. `HUNMIN_SUGGESTION_ENABLED` is reported the
  same way; `HUNMIN_IBUS_LAYOUT`/`AUTOSWITCH` overrides are reported in IBus
  read-back. No store-wins-over-environment reordering is introduced; that
  would change `TSF12` and require a ruling.
- **New stored rows are opt-in-compatible.** Existing users get current
  defaults and current behavior; dependency enforcement may disable a row
  whose data is absent, which is required rather than a behavior default
  change. `#308` owns the only default-behavior change lane (selection keys,
  digit removal, F1/F2 defaults). Person-owned user-dictionary reset is not a
  new action: it is the documented manual file removal under `#482`, separate
  from the suggestion-record reset and recorded in the `FE26` exception table.
- **ABI and packaging.** The shared option model has no per-layout or
  per-frontend branch (`FE11`, `FE12`) and adds no engine state. Any new engine
  read-only status symbol is append-only (`FE15`) and accepted in
  `libhunmin/tests/abi/symbols.txt`; no symbol is added if existing status is
  sufficient. Packaging additions are the shared common config object linked
  into existing targets; no TSF probe library, installer staging, new data
  files or network/update path is added (issue #71 constraint kept; TSF state
  travels through the registry `HostState` subtree).
- **Exception home.** Ruled exceptions live in
  `docs/SPEC-FRONTEND.md` §"Frontend configuration exceptions (FE26)" or a
  frontend's own SPEC (`SPEC-TSF.md`, `SPEC-ANDROID-KEYPAD.md`). All four
  2026-12-25 maintainer decisions are resolved (`§10.1`), so no proposed
  exception is awaiting ruling; fcitx5 configtool host-toolkit exception is
  entered in the table, issue #71 is kept (no probe), input hints remain
  non-option policy, and the expanded `FE26` wording is confirmed
  authoritative. Build-capability entries are recorded with their frontend
  build gates; no open item masquerades as ruled.
- **Current build capabilities are exceptions, not inert rows.** All four
  frontends have an `HUNMIN_SUGGESTION_RECORD` build capability (fcitx5/IBus/
  TSF CMake options; Android Gradle property `hunminSuggestionRecord` or env
  `HUNMIN_SUGGESTION_RECORD`): default-build TSF/Android omit record rows
  (recorded in the exception table); default-build fcitx5 must hide/disable
  its currently inert `SuggestionRecord`/`SuggestionReset` rows with the build
  reason (recorded exception; no active-looking rows on stub calls); and
  default-build IBus keeps its existing `#ifdef`-hidden window rows (recorded
  exception; schema keys remain internal). Builds with the flag expose runtime
  stored opt-in/reset on all four.
- **TSF owner-initiated preference writes stay compatible.** The live TIP
  continues to persist the serviced `HUNMIN_SPECIAL_AUTOSWITCH` chord transition
  to `Autoswitch` (ReqMode13/TSF behaviour and its tests are preserved) and may
  owner-normalise a refused/masked engine value. These writes use the serialized
  mutex/read-modify-write/merge protocol, write only the affected field, bump
  `ConfigRevision`, and publish the same revision in `HostState`; a concurrent
  settings edit and chord write merge rather than clobbering each other. A
  partial/failed write never advances `ConfigRevision`, rolls back when
  possible, and reports `store_failed`; no partial snapshot is presented as
  active.
- **Current tree gaps to close under implementation.** TSF WinUI missing
  autoswitch/special rows (`TSF15`); TSF no stored suggestion opt-in/reset;
  Android `commit_behavior` and
  candidate display rows unexposed; Android `SettingsActivity` partial; missing
  candidate display/guard rows on fcitx5/IBus/TSF/Android; `frontends/common/candidate`
  hard-coded option apply must be replaced (`§5.4`); fcitx5/IBus
  `voice-mod` inert row; fcitx5 adapter F9 scaffold and IBus fixed Hanja trigger
  spellings must become the configurable `HanjaKey`/`hanja-keys` rows per the
  2026-10-31 ruling; fcitx5 default-build suggestion rows need
  unavailable/omitted treatment; no reset controls across surfaces;
  environment-seam read-back reporting. Person-owned user-dictionary in-app
  reset is not a gap: `#482` rules manual file removal and defers per-frontend
  reset controls, recorded as an `FE26` exception.

---

## 9. Test plan and verification

### 9.1 Shared model tests (new, before per-frontend wiring)

A host-neutral test binary in the common/frontends test area (for example a
future `frontend-config-model` ctest id, registration only after the
`tools/ci-time-budget.sh` check) pins:

- every canonical descriptor has one id, owner, category, native mapping and
  declared default source; no duplicate id/default; **native mapping
  uniqueness per frontend** (one canonical ID per native store key/entry, and
  one native store key/entry per canonical descriptor); legacy alias mapping
  (`CandidateMax`/`candidate-max` → `candidate_shown_max`) resolves once;
  every shared/engine canonical missing-row case has an `FE26` exception, and
  host-only `— (not offered)` cells are exempt;
- dependency table over every snapshot combination: available, data missing,
  data broken, prerequisite off, host unsupported, build absent, env override
  active, unknown host, out-of-domain value, clamped/masked value, engine
  refusal, store write failure;
- a refused/unavailable request never writes the store and yields a reason; a
  read-back mismatch yields `refused`/`clamped`/`masked` with effective value;
  a failed store write yields `store_failed` and does not show active;
- reset writes adapter default through the same path; action rows have no
  persisted value; suggestion-record reset is independent of the manual
  person-owned user-dictionary file path (`#482`);
- absent `candidate_max` resolves to `min(16, max(5, candidate_shown_max))`
  including shown=8, while an explicit row uses its stored 1..16 value;
- every #308 selection-key descriptor plugs into the table without a second
  key map once defined.

### 9.2 Engine/read-back tests

Extend existing engine tests (`engine-buffered-preedit`,
`engine-candidate-model`, `engine-key-rule` or their suites) only where new
read-only status/validation is added: automatic-switch effective masking and
reason under syllable policy (including proof raw setter returns true while
getter returns 0, and candidate/judgement paths treat it as OFF; no false
boolean-refusal promise), candidate display/guard option domains/read-back,
and any append-only status query. No engine behavior change beyond read-only
status unless a dependency rejection already exists; do not add a new engine
mode flag.

### 9.3 Per-frontend tests

For each frontend, cover for every option:

1. **Surface presence**: row present on each applicable configuration surface
   (TSF both surfaces; Android both Activities; IBus window; fcitx5 config),
   with expected default and reset value; build-capability/exception rows
   absent/recorded with reason.
2. **Persistence and reload**: write survives process restart/reload; offline
   Android `SettingsActivity` evaluates installed-data facts with a local
   context and marks only live host state unknown.
3. **Live apply and read-back**: write reaches owner without restart where the
   frontend's live-apply rule allows (TSF keeps activation/apply-store timing);
   surface displays owner read-back; masked/refused/clamped value never shown
   as active; stored normalised where contract says.
4. **Dependency transitions**: prerequisites toggle on/off/absent/broken update
   availability/reason/effective values for every rule in `§4.2` (data gates,
   commit unit ↔ automatic switch and automatic-switch modifier, candidate
   data/display, special function support, keypad feature vs visibility, record
   build/env, env overrides).
5. **Invalid-state rejection**: direct store edits/programmatic requests for
   impossible combinations refused/clamped/reported; no UI shows unapplied
   stored value as active; store failure visible and previous value preserved
   (Android via `commit()` boolean or read-back verification, including a
   simulated failed commit/mismatch).
6. **Reset/actions**: per-row/section reset returns defaults through the same
   path; suggestion reset clears record state; IBus trigger-list reset restores
   exactly entries no longer owned; reset does not reset unrelated options. No
   in-app user-dictionary reset action is claimed or tested (`#482` manual file
   removal remains the separate reset path); existing read-only user-word load
   tests remain.

Reuse existing test homes and commands:

| Frontend | Existing test ids / seams | Add |
|---|---|---|
| TSF | tier-F1 `tsf-test`, `tsf-config-test`, flagged `HUNMIN_SUGGESTION_RECORD=ON` standalone run | both-surface rows, `TSF12` precedence/env readback, candidate display rows and legacy `DISPLAY_MAX` > 5 list-cap fallback, `HanjaKey` default `v1:25:0` capture/read-back/reset, suggestion opt-in/reset with `HUNMIN_SUGGESTION_ENABLED` masking, syllable normalisation, registry `HostState` publish/read schema, stale/PID-reuse/missing/partial/pending-config-revision/multi-host states, chord-toggle Autoswitch persistence and concurrent settings/chord merge under `ConfigRevision`, no-engine-link invariant, resets (no in-app user-dict action) |
| fcitx5 | `engine-d1-fcitx5`, `engine-d2-ui`, config cases in `testhunminui.cpp` | config write guard/read-back/mask, store failure (save fail), resets, `HanjaKey` default `Hangul_Hanja` validation/read-back/hook behavior, candidate display rows through `candidate-frontend`, legacy `CandidateMax`=8 fallback, env override reporting, `VOICE` unavailable, default vs flag-ON suggestion rows |
| IBus | `engine-d1-ibus-settings`, `engine-d1-ibus-settings-persist`, `engine-d2-ibus-settings-ui` (memory/keyfile split per `IBC-5`) | all-row deps, syllable masking, store failure, resets including managed-trigger exact lists, `hanja-keys` default `Hangul_Hanja`/`Control_R` capture/read-back/reset, candidate display rows through `candidate-frontend`, legacy `candidate-max`=8 fallback, default vs flag-ON suggestion rows, env overrides |
| Android | JVM `engine-android-e1` unit tests; `bash tools/android-unit.sh` (needs SDK/JDK and absolute `HUNMIN_BUILD_DIR` on this host) | shared row model/deps/reset/offline local context vs unknown-live, both Activity parity, candidate display rows and absent `candidate_max` fallback, keypad hardware-hidden note, VOICE recognizer vs permission-prompt, store failure via `commit()`/read-back, default vs flag-ON suggestion rows |
| Shared/engine | new common model test; `candidate-frontend`; existing engine suites for read-back | full dependency/domain matrix, shared candidate option application round-trip/no-overwrite, store failure/masking, ABI acceptance step if status query added |

### 9.4 Budget and verification commands

Before any test is added, run `tools/ci-time-budget.sh` against a configured
build per `AGENTS.md` time-budget rule; keep new shared/unit tests in cheap
tiers (no sleeps, no UI device dependency) and record any slow-tier placement
with a measured line. Design/requirement acceptance in this task:

```sh
PYTHONUTF8=1 python3 tools/req-map-check.py
PYTHONUTF8=1 python3 tools/docs-lint.py --build-dir build
PYTHONUTF8=1 python3 tools/wiki-lint.py
```

With no configured build dir `docs-lint` warns that the ctest count is not
checked; the design changes are in `docs/` and must leave docs-lint's error
count at zero. Implementation verification after this design is approved is
the per-frontend suite plus `ctest --test-dir build -j$(nproc) -LE slow` (with
host-appropriate Android/Windows/Linux tiers listed in `AGENTS.md`).

---

## 10. Resolved maintainer rulings and implementation choices

### 10.1 Maintainer rulings (2026-12-25, all resolved)

No open maintainer decision remains from the #498 design. The four previously
open items were ruled as follows:

1. **fcitx5 configtool disabled-row exception — A (approve exception).** The
   host-toolkit limitation is accepted: rows may remain visible with the reason,
   plus the pre-write guard/clamp and engine/host read-back. The exception is
   entered in the `FE26` exception table with its reason; `§4.4`, `§6.2`, `§8`
   and the test plan treat it as approved. No separate fcitx5 settings
   executable is proposed.
2. **TSF WinUI state channel — B (no native probe; keep issue #71).** Do not add
   the native read-only probe library, installer staging or engine link to the
   settings exe; issue #71's constraint that the settings exe does not link the
   engine and holds no candidate logic is kept. The TIP publishes
   effective/read-back/dependency state through the registry `HostState`
   channel specified in `§6.1`; the earlier engine-linking probe plan and its
   "unknown/unavailable fallback" alternative are removed. `§6.1`, `§8`, `§9`
   and `§10.2` use the registry channel as the selected design.
3. **Input hints — A.** Editor input hints (`InputScope`/`inputType` bypass)
   remain existing mandatory shared policy (`HINT-engine-role`, `TSF19`), and
   keycap hints/sublabels remain layout-data presentation (`KP13`, `KP16`);
   neither is a new user-configurable option. The scope question in the prior
   design is closed; any future hint-display preference would be a separate
   future feature/ruling.
4. **Corrective `FE26` wording — A (confirmed authoritative).** The revised
   `FE26` text is authoritative: owner-scoped source-of-truth/rejection wording
   (engine-owned versus host/shared-owned), documented host-toolkit/
   build-capability/unsupported-feature exceptions, the named exception home,
   and the issue #308 candidate-selection-key deferral pointer. Build-capability
   entries in the exception table now rely on this confirmed wording; no open
   item is recorded as ruled.

### 10.2 Resolved implementation choices (no policy ruling needed)

- **Engine candidate-data status query and read-back seam.**
  `hunmin_ctx_candidate_prepare` returns a boolean and does not name
  missing/broken/unsupported surface-layout. A read-only status/read-back query
  with a closed enum (working name `hunmin_ctx_candidate_data_status`; exact
  symbol name/final enum encoding pending implementation coordination) is the
  recommended implementation within `FE11`/`FE15`; any new exported symbol is a
  deliberate append-only ABI acceptance updating
  `libhunmin/tests/abi/symbols.txt`. No frontend may compute a second readiness
  rule in place of this engine/owner answer.
- **Unsupported special-function rows.** Disabled-with-reason on surfaces that
  already carry the row (TSF interim and WinUI for parity, fcitx5, IBus);
  omit only where the host never had the feature and the exception is recorded.
  Driven by the shared dependency table, same choice on every surface.
- **Android `SettingsActivity` completeness.** Issue #498's scope requires both
  Android surfaces to expose the options; use the full shared row list on both
  `OverlayActivity` and `SettingsActivity`, with offline local-context
  evaluation distinct from unknown live host state. No partial-surface exception
  is needed.
- **Shared candidate frontend option application.** Extend
  `frontends/common/candidate` once (`§5.4`) to accept/apply the full canonical
  candidate option set and stop overwriting it with constants; missing
  `candidate_max` uses `min(16, max(5, candidate_shown_max))` compatibility
  fallback. Covered by `candidate-frontend` and fcitx5/IBus settings tests.
- **Hanja-key rows.** The active 2026-10-31 ruling
  (`wiki/decisions/2026-10-31-hanja-key-default-f9-was-a-test-scaffold.md`)
  makes the Hanja key a configurable setting on each frontend: fcitx5
  `HanjaKey` default `Hangul_Hanja` and IBus `hanja-keys` default
  `Hangul_Hanja` plus physical-key spelling `Control_R`. F9 remains only a test
  scaffold; no fixed-key exception is recorded.
- **TSF registry state channel.** The `HostState\<pid>` schema, publish timing,
  freshness/staleness checks, pending-`ConfigRevision` handling, multi-host
  disagreement handling and absent/stale UI states are specified in `§6.1`,
  including the TIP's owner-initiated `Autoswitch`/normalisation preference
  writes under the serialized mutex/merge protocol and their `ConfigRevision`
  and `HostState` visibility; the settings exe remains registry-reading only
  and never links the engine.
- **Build capability treatment for suggestion record.** All four frontends have
  the build capability (fcitx5/IBus/TSF CMake option; Android Gradle property
  or env). Default builds must not show active-looking inert rows: TSF/Android
  omit theirs, IBus keeps its hidden `#ifdef` rows, and fcitx5 omits or disables
  its `SuggestionRecord`/`SuggestionReset` rows with the build reason. These are
  recorded in the `FE26` exception table; flag-ON builds expose stored
  opt-in/reset.
- **Person-owned user-dictionary reset.** Under the ruled `#482` design the
  separate reset is the documented manual removal/emptying of the platform
  user-words file (`HUNMIN_USER_DICT`/XDG path on Linux, `%APPDATA%` on TSF,
  app-private `filesDir` on Android). No in-app reset action is added in this
  design; per-frontend reset controls remain deferred and are recorded in the
  `FE26` exception table. An in-app action would be a separate maintainer
  decision.
- **Android store-failure observability.** `SharedPreferences.Editor.apply()`
  has no failure signal; use `commit()` boolean or post-write read-back
  verification to produce `store_failed` (and test a failed commit/mismatch).
  The previous effective value remains visible.
- **TSF suggestion-record opt-in.** `FE25` already requires opt-in with clear
  reset path and `FE26` requires every user-facing option/action to be
  settable/resettable. Add stored runtime opt-in + reset on both TSF surfaces
  when built with `HUNMIN_SUGGESTION_RECORD=ON`; fix the false build-only
  premise and report `HUNMIN_SUGGESTION_ENABLED` env masking in published
  read-back. Build-absent capability is a recorded exception.
- **IBus trigger reset.** `managed-triggers` restores entries no longer owned
  by `switch-keys`; a default reset still owns `Hangul`/`Alt_R`, so those
  entries remain removed. Test exact resulting lists.

### 10.3 Coordination notes (not decided here)

- **Issue #308 candidate selection options.** The selection-key option set,
  defaults (including F1/F2 default/F2/removal of `candidate_digit_select`), and
  selection precedence remain #308's separate maintainer decisions; this design
  only reserves the integration contract (`§7`) and records the selection-key
  row as a requirement deferral in `FE26`. It does not decide those defaults
  and does not fabricate descriptors until #308 defines them.
- **Candidate data status/read-back seam.** The exact append-only symbol and
  enum encoding for the pending `hunmin_ctx_candidate_data_status`/read-back
  query (or equivalent owner status answer) remain an implementation/ABI
  coordination item with the engine and shared-config owners. The design
  requirement is fixed: one closed status/reason answer from the owner, no
  frontend-side readiness recomputation, and deliberate `FE15` symbol-list
  acceptance if a new symbol is added.
- **Resolved by the #308 handoff (2026-12-25, no design change).** Issue #308
  implemented the canonical `candidate_select_keys` list option (default
  `F1,F2,,,,,,`, explicit digit/Space tokens allowed, `candidate_digit_select`
  removed) and the append-only `hunmin_ctx_candidate_data_status` query with
  the `HUNMIN_CANDIDATE_DATA_*` enum. The shared model consumes that one
  descriptor/native mapping list and that one owner status answer; no second
  selection-key option or readiness computation was added. The implementation
  record is `docs/IMPLEMENTATION-498.md`.
