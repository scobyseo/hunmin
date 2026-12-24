# DESIGN-FRONTEND-CONFIG — complete, dependency-aware frontend configuration (issue #498)

Status: **design at revision 1, 2026-12-25, issue #498.** This record designs
the configuration surface required by `docs/SPEC-FRONTEND.md#§FE26` (new
requirement, approved by the maintainer 2026-12-25; `FE17` stays as the
five-row minimum). It changes no runtime code, frontend implementation, data,
ABI or test in this worktree.

The maintainer direction (2026-12-25, quoted in issue #498 and
`docs/SPEC-FRONTEND.md#§FE26`):

> "configuration UI는 각 frontend가 제공하는 기능을 모두 설정할 수 있게 기능을 제공해야 해. 설정의 의존성을 잘 반영해서, 논리적으로 있을 수 없는 설정을 하지 않게 도와줘야 하고."

`FE26` owns the requirement wording; this document owns the design choices and
the measured inventory. Where this record proposes a mechanism that another
document already owns (candidate model, suggestion record, special-function
chords), the existing owner is cited and not duplicated.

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
  including the gaps where a feature exists but is not settable on the
  configuration surface (`§2`).
- One shared option model under the frontend ownership boundary: canonical
  option identity, owner, type/domain, default source, persistence source,
  live-apply path, read-back, reset action and dependency declaration (`§3`,
  `§4`, `§5`).
- Dependency evaluation over a snapshot of the state the engine already reads,
  and the presentation rules for unavailable, refused, reset and dependent
  rows (`§4`).
- Concrete per-frontend integration for Windows TSF (WinUI and the interim
  Win32 dialog), fcitx5, IBus and Android (`§6`), including the candidate
  selection-key integration contract owned by issue #308 (`§7`).
- Compatibility, migration, test plan and verification (`§8`, `§9`).

### 1.2 What is deliberately not decided here

- Candidate selection-key defaults and the removal or replacement of
  `candidate_digit_select` belong to issue #308. This design defines only how
  the #308 options plug into the shared option model, and uses no new default.
- No default behaviour changes. New stored rows default to the value the
  frontend already applies (including the provisional #308 trial values), and
  dependency enforcement is the only runtime behaviour change.
- No new frontend feature is added. A feature that exists on one frontend and
  not another stays a recorded host exception, not a new implementation.
- Prompt sheets, forced input for validation, issue closure, merging or any
  maintainer ruling are outside this task.

### 1.3 Premises checked against the tree (2026-12-25)

The issue's premises hold in the main; reading the current tree found these
specifics to encode rather than repeat the issue's summary:

- **TSF** stores seven values in `HKCU\Software\Hunmin\TSF`
  (`HangulLayout`, `LatinLayout`, `HangulEngKeys`, `HanjaKey`, `CommitUnit`,
  `Autoswitch`, `SpecialMods`), and the interim Win32 dialog already edits the
  automatic-switch row and the two special-function modifier rows. The WinUI
  settings application (`frontends/tsf/settings-ui`) does not yet expose
  `Autoswitch` or `SpecialMods` (it renders a disabled placeholder for the
  automatic switch), so `TSF15` is currently violated by these rows. Candidate
  display/selection options and the latency-enable flag remain process
  environment overrides only, and the suggestion record is gated by the
  build-time `HUNMIN_SUGGESTION_RECORD` option with no runtime opt-in or reset
  row on either surface.
- **fcitx5** `HunminConfig` holds eleven rows, including `AutoSwitchMod` and
  `VoiceMod`, candidate enabled/max/minimum-margin, and suggestion
  record/reset. It has no candidate selection-key, shown-count, exact-entry or
  guard rows. fcitx5's configuration page is rendered by fcitx5-configtool
  from this schema; `frontends/fcitx5/src/config.h` records that the fcitx5
  config protocol has no disabled state (`OptionBase` carries no enable flag),
  only description/tooltip. That toolkit fact is a host presentation
  constraint, not a reason to drop dependency enforcement.
- **IBus** stores the five `FE17` rows plus the `#488` special modifiers,
  candidate enabled/max/minimum-margin and suggestion record/reset nonce in
  `org.freedesktop.ibus.engine.hunmin`, with `managed-triggers` as internal
  bookkeeping. It has no candidate selection-key, shown-count, exact-entry or
  guard rows. Its Gtk settings window (`frontends/ibus/settings/ui.c`) already
  uses sensitivity for the data gate and a validated key list, and has no
  modifier row disabling for the engine's refusal of `VOICE`.
- **Android** stores layouts, commit unit, toolbar style, keypad edge margin,
  swipe-left delete unit, long-press timeout, automatic switch and the
  suggestion-record opt-in in `SharedPreferences` (`hunmin`), and key bindings
  and special modifiers in `hunmin_keys`. `OverlayActivity` exposes layouts,
  window style, keypad settings, automatic switch, key bindings/special
  modifiers and the flag-gated suggestion rows; `SettingsActivity` exposes only
  automatic switch. The stored `commit_behavior` value and the candidate
  presentation options hard-coded on the layer (`applyCandidateTrialOptions`
  in `HunminAdapter.kt`) have no settings row. The on-screen keypad uses the
  fixed `dubeolsik`/`us-qwerty` pair independent of the stored hardware layout
  rows (`KP17`).
- **Shared read-back points already exist**: `hunmin_buffered_preedit_set_option`
  / `get_option` and `hunmin_ic_set_option` / `get_option`, the automatic-switch
  data status, layout support/mode queries, special chord/host APIs and the
  candidate level's `candidate_shown_max` / `candidate_show_exact` options.
  What is missing is one declaration of which options exist, their owner and
  dependencies, and one evaluator that all four surfaces call. Some status
  detail (notably a candidate-data status distinct from prepare failure) may
  need a read-only append-only engine query; `§5.3` states that requirement
  without freezing an ABI name.

---

## 2. Measured inventory of configuration surfaces and gaps

### 2.1 What is an option here

An **option** is a value a person can choose or change on a frontend's
configuration surface. Three nearby things are not options and are recorded so
they are not mistaken for gaps:

1. **Engine policy / requirement**, not a preference: editor input-hint
   bypass (`TSF19`, `HINT-engine-role`), FE21 Hanja conversion cycles, FE23
   focus settlement, secure-field suppression, layout data semantics. These
   must not become user-switchable in a configuration surface.
2. **Measurement / test environment seam**: `HUNMIN_DATA_DIR`,
   `HUNMIN_TSF_CANDIDATE_LAT`, `HUNMIN_TSF_*` layout/key overrides used by
   tier F1. They may stay, and must not be the sole setting for a feature the
   product offers.
3. **Internal bookkeeping**: IBus `managed-triggers`, TSF binding grammar
   internals, Android trace flags. Not a user row.

### 2.2 TSF — stored, exposed, and gaps

Store: `frontends/tsf/src/config.h` / `config.cpp`, read order environment →
`HKCU\Software\Hunmin\TSF` → default (`TSF12`). Surfaces: interim Win32 dialog
(`settingsdialog.cpp`) and WinUI 3 exe (`settings-ui/`).

| Option | Store key / current default | Owner | Interim | WinUI | Gap |
|---|---|---|---|---|---|
| Hangul layout | `HangulLayout`, `sin3-p2` | shared/engine layout data | yes | yes | — |
| Latin layout | `LatinLayout`, `us-qwerty` | shared/engine layout data | yes | yes | — |
| Language-toggle bindings | `HangulEngKeys`, empty = platform physical Han/Eng key plus stored chords | host key binding, engine classification | yes, capture | yes, capture | reset/default and read-back wording only |
| Hanja/candidate key | `HanjaKey`, `v1:25:0` (bare Hanja) | host binding, engine candidate open | yes, capture | yes, capture | reset/default |
| Commit unit | `CommitUnit`, `word` | engine preference | yes | yes (writes on change) | dependency against autoswitch |
| Automatic switch | `Autoswitch`, `0` | engine (`ReqMode13`) | yes, engine-derived label/state | **no** (disabled placeholder) | missing on WinUI (`TSF15`); dependency reason only data status |
| Special-function modifiers | `SpecialMods`, empty = engine defaults | shared special-chord table, host applies | yes, `AUTOSWITCH`/`VOICE` combos | **no** | missing on WinUI; `VOICE` offered though TSF refuses it; depends on language key and function support |
| Candidate display count | only `HUNMIN_TSF_CANDIDATE_DISPLAY_MAX`, default 2 (°trial) | engine candidate model + shared display mapping | no | no | environment-only, not user-settable |
| Candidate minimum margin | only `HUNMIN_TSF_CANDIDATE_MIN_MARGIN_MILLI`, default 0 | engine candidate model | no | no | environment-only |
| Candidate exact-entry visibility | only `HUNMIN_TSF_CANDIDATE_HIDE_EXACT`, default 1 (show-exact 0) | engine candidate model | no | no | environment-only |
| Candidate guard suppression | only `HUNMIN_TSF_CANDIDATE_GUARD_SUPPRESS_VALID`, default 0 | engine candidate model | no | no | environment-only |
| Candidate selection key/shift/digit | only `HUNMIN_TSF_CANDIDATE_SELECT_KEY`/`_SHIFT` env, default 0/0; `candidate_digit_select` set to 1 in layer options | engine candidate model, defaults owned by #308 | no | no | environment-only; #308 owns the eventual option set/defaults |
| Suggestion record opt-in / reset | build-time `HUNMIN_SUGGESTION_RECORD` only | shared FE25 record state | no | no | no runtime opt-in/reset row; build-gated capability |
| Person user dictionary | file path `HUNMIN_USER_DICT` or `%APPDATA%\hunmin\user-words.txt` | person-owned data (`FE25`), read-only | no | no | not a settings row by ruled design; reset separate; record exception |

Additional TSF constraints already ruled and to preserve: the interim delivery
cannot carry the automatic switch (`docs/DESIGN-FRONTEND.md#§2.1`), so the
automatic-switch row names the support condition on that surface rather than
claiming the running host honours it; the WinUI exe is out of process and
cannot see the live host's delivery mode (`TSF14`, issue #215). No TSF
candidate-enable preference is added (`#482` ruling recorded in `FE24`): under
automatic switch ON, candidate display is active whenever data is prepared.

### 2.3 fcitx5 — `HunminConfig` rows and gaps

Store: `frontends/fcitx5/src/config.h`, rendered by fcitx5-configtool.

| Row | Default | Owner | Gap / dependency need |
|---|---|---|---|
| `HangulLayout` | `sin3-p2` | shared/engine | list from engine; stale/unsupported handling alongside engine |
| `LatinLayout` | `us-qwerty` | shared/engine | same |
| `CommitBehavior` | `word` | engine preference | `syllable` forces automatic switch off (`#207`) — must be reflected in the dependent row |
| `AutoSwitch` | `false` | engine `ReqMode13` | annotation already shows engine chord and data status; dependency with commit unit and data status; no per-row reset |
| `AutoSwitchMod` | empty = engine default | shared special-chord table | should be unavailable when automatic switch/data unavailable; relies on fcitx global trigger key (`FE13`) |
| `VoiceMod` | empty = engine default | shared special-chord table | fcitx5 refuses `VOICE` (no voice recorder) — row is currently present with no effect |
| `CandidateEnabled` | `true` | host feature + engine/shared candidate frontend | should be unavailable/off-with-reason when candidate data is absent |
| `CandidateMax` | `2` (°trial) | shared candidate config | shown/list cap currently passed to shared frontend; #308 final semantics; bound 1..8 |
| `CandidateMinMarginMilli` | `0` | engine candidate model | depends on candidate feature; restore default |
| `SuggestionRecord` | `false` | shared FE25 record | depends on candidate feature/record support; current row is present even when no producer can run |
| `SuggestionReset` | `false`, one-shot | shared FE25 record action | action row, not a persisted preference; self-clears/saves in adapter today |
| — | — | — | Missing: `candidate_shown_max`, `candidate_show_exact`, guard options and candidate selection key/shift (#308 integration); per-row reset surface; disabled/unavailable row state in configtool |

### 2.4 IBus — GSettings rows and gaps

Store: `frontends/ibus/schema/org.freedesktop.ibus.engine.hunmin.gschema.xml`,
applied by `frontends/ibus/store/store.c`; Gtk window in
`frontends/ibus/settings/ui.c` plus `--print` read-back path in `main.c`.

| Key | Default | Owner | Gap / dependency need |
|---|---|---|---|
| `hangul-layout` | `sin3-p2` | shared/engine | stale id falls back with reason; expose resolved/read-back state in window |
| `latin-layout` | `us-qwerty` | shared/engine | same |
| `commit-unit` | `word` | engine preference | dependency with `autoswitch` |
| `autoswitch` | `false` | engine `ReqMode13` | window already disables with data-status sentence; sync from engine exists |
| `auto-switch-mod` | empty | shared special-chord table | disable with reason when `autoswitch` unavailable or language key list has no usable key |
| `voice-mod` | empty | shared special-chord table | IBus refuses `VOICE`; currently shown active |
| `switch-keys` | `['Hangul', 'Alt_R']` | host language-key list + daemon trigger reconcile | validation reasons exist; dependency against special modifiers; full reset must restore managed triggers |
| `candidate-enabled` | `true` | host feature + shared candidate frontend | disable/off with reason when candidate data unavailable |
| `candidate-max` | `2` (°trial) | shared candidate config | depends on candidate feature; range 1..8 |
| `candidate-min-margin-milli` | `0` | engine candidate model | depends on candidate feature |
| `suggestion-record` | `false` | shared FE25 record | depends on candidate feature and build capability; live nonce ordering exists |
| `suggestion-reset-nonce` | `0` | shared FE25 action | action nonce; reset availability |
| `managed-triggers` | empty | internal bookkeeping | not user row |
| — | — | — | Missing candidate shown/exact/guard rows and candidate selection keys (#308); reset of other rows; unavailable-state enforcement beyond autoswitch; full reset restoring daemon triggers |

### 2.5 Android — preferences, surfaces and gaps

Stores: `SharedPreferences` `hunmin` (`HunminPrefs.kt`; keys declared also in
`HunminInputMethodService.kt`) and `hunmin_keys` (`KeyBinding.kt`); platform
`Settings.System` haptics are a host switch read per press, not an owned
option. Surfaces: `OverlayActivity` (in-keyboard dialog) and `SettingsActivity`
(system IME settings entry).

| Option | Store / default | Owner | Overlay | SettingsActivity | Gap / dependency need |
|---|---|---|---|---|---|
| Hangul hardware layout | `layout_hangul` (legacy `layout` fallback), `sin3-p2` | shared/engine | yes | **no** | SettingsActivity lacks; fixed soft keypad pair is independent (`KP17`) |
| Latin hardware layout | `layout_latin`, `us-qwerty` | shared/engine | yes | **no** | same |
| Commit unit | `commit_behavior`, `word` | engine preference | **no** | **no** | stored but no setting row; dependency with autoswitch |
| Automatic switch | `autoswitch` (last engine read-back), `false` | engine `ReqMode13` | yes, engine-derived | yes, engine-derived | good reference for data-gate reason; other rows need same |
| Toolbar/window style | `input_view_style`, `one_line`; choices `one_line`, `two_line` | host presentation | yes | **no** | host-owned; SettingsActivity lacks |
| Keypad swipe-left delete unit | `swipe_left_delete`, `key`; choices `key`, `syllable`, `word`, `all` | host keypad gesture | yes (keypad section) | **no** | host-owned; depends on keypad gesture feature; reset |
| Keypad edge margin | `keypad_edge_margin`, `2` percent; choices 0,1,2,3,5,8 | host keypad geometry | yes (keypad section) | **no** | host-owned; only meaningful while soft keypad shown; reset |
| Keypad long-press timeout | `long_press_timeout_ms`, `200`; choices 100..500 ms | host keypad gesture | yes (keypad section + top-level badge) | **no** | host-owned; depends on keypad gesture; reset |
| Key bindings | `hunmin_keys` values for `HangulEng`, `Voice`, `AutoToggle`, `Hanja`; default platform alternates / EISU / empty | host binding, engine classifier | yes (key-binding section, capture) | **no** | conflict warning only (defined precedence, not an impossible combination); reset to defaults |
| Special-function modifiers | `special_mods`, `v1:<fn>:<mods>;...`, empty = engine defaults; functions AUTOSWITCH, VOICE | shared special-chord table, host applies | yes | **no** | dependency on host capability/permission (VOICE recorder/permission; AUTOSWITCH data) and language key; reset |
| Suggestion record opt-in / reset | `suggestion_record_enabled`, `false`; reset action | shared FE25 record | flag-gated yes | **no** | rows exist only in flag-ON builds; dependency on candidate feature and record build; offline vs connected |
| Candidate presentation (enabled/max/shown/exact/margin/guards) | hard-coded on layer: surface 1, shown max 2, show exact 0, candidate max 5, margin 0, guard dist0 1, guard suppress valid 0, edit radius 1, trial digits off for on-screen | engine/shared candidate model | **no** | **no** | not user-settable; should appear only where layer supports option and data is ready; #308 owns policy/defaults |
| Candidate selection keys | layer options `candidate_select_key` 0, `_shift` 0, `candidate_digit_select` 0 for on-screen trial | engine candidate model, #308 | **no** | **no** | integration contract; on-screen tap selection stays; physical candidate surface out of scope per #482 |
| Editor input hints (`inputType`) | none | shared policy + host mapping (`HINT-engine-role`) | read-only state, not a row | none | not a user option; secure/numeric behavior is requirement, not preference |
| Keycap corner hints/sublabels | drawn from layout data (`KP13`, `KP16`) | host presentation + layout data | not a row | none | data-derived; no separate user option in this design |

Existing Android detector-like patterns to reuse: `Dependency` rules can reuse
`HunminPrefs`/`KeyBindings` storage and the service-installed `ImeSettings`
callback bus; when no IME is connected the window must still show stored values
and say which dependencies cannot be evaluated, not fake an active state.

---

## 3. Option ownership and one definition per option

### 3.1 Two owners, one shared vocabulary

Every option declares exactly one **owner**:

- **engine/shared-owned**: the value changes behaviour the engine or shared
  frontend layer owns (layouts, commit policy, automatic switch, candidate
  model options, special-function chord bindings, suggestion-record runtime
  state). The engine/shared layer validates it and returns the value it holds;
  the frontend stores the preference and presents the read-back.
- **host-owned**: the value changes only host integration or presentation
  (window style, keypad geometry/gesture tuning, Android capture bindings, TSF
  Win32 virtual-key list). The host validates its own value; where the engine
  consumes it (for example the language-key list or candidate selection key),
  the host also confirms the engine's classification/acceptance.

The option **definition** — canonical id, category, owner, type/domain,
dependency declarations, whether it is a persisted value or a destructive
action, and its reset semantics — lives once in the shared option model
(`§5`). The **value** lives in exactly one persistence home per frontend
(registry value, GSettings key, fcitx5 config option, SharedPreferences key)
and the **default** stays in the same store declaration that owns it today
(`TSF12`, GSettings schema, fcitx5 option initializer, Android preference
constant). The shared model asks the adapter for the default rather than
carrying a second literal; a test asserts the declared default and the
adapter's store default agree. This preserves `docs/OPTIONS-MEASURED.md#§IBC`
("the schema is their only home") and avoids a second default home.

Actions are modeled beside values but not persisted as preferences:
suggestion-record reset, restoring an option's default, and restoring all
options in a section. An action has no stored "on" state after it completes.

### 3.2 Categories

One category list is shared by every surface, mapped to the host's labels:

1. **Layout** — Hangul layout, Latin layout.
2. **Input** — commit unit, automatic switch, language-key bindings/list.
3. **Candidate** — present candidates, shown/list cap, minimum margin, exact
   entry visibility, guard options, selection key/shift/digit options
   (whatever #308 finally defines; `§7`).
4. **Special functions** — automatic-switch modifier, voice-input modifier,
   and any future engine special function; sourced from the engine's
   `hunmin_special_function` vocabulary.
5. **Suggestion record** — opt-in toggle and reset action (`FE25`).
6. **Keypad / presentation (host-owned)** — Android keypad erase unit, edge
   margin, long-press timeout, toolbar style; TSF and other host-only items.
7. **Input hints / presentation** — only if a host genuinely offers a user
   choice; editor-hint policy itself is a requirement, not an option.

### 3.3 Persistence, live apply, read-back, reset

The write sequence is one shared contract, implemented by each adapter's
storage/apply callback:

1. **Read** the stored preference using the frontend's documented store (with
   environment override only where `TSF12`/test seams already say so).
2. **Evaluate** its declared dependencies against a fresh snapshot (`§4.1`).
   An unavailable or invalid request is refused before storage; the surface
   shows the reason and keeps the last effective value.
3. **Write** the requested value to the host store only when the shared model
   permits it as a valid request.
4. **Apply** to the live owner (engine option write, layer rebuild, or host
   widget update). Live apply is not allowed to silently break an in-flight
   word: existing delivery rules stay with their owners (`FE5`, `FE23`, engine
   layer rebuild semantics).
5. **Read back** the effective value (`hunmin_buffered_preedit_get_option` /
   `hunmin_ic_get_option`, data status, layout resolution, host state). If the
   engine refuses or clamps, the store is updated to the read-back value where
   the value is engine-owned, and the surface always displays the read-back,
   never the requested-but-unapplied store value. The response reports whether
   the write was accepted, clamped, refused or merely stored for next
   activation; a refusal is visible as a refusal.
6. **Reset** writes the adapter's store default through the same
   evaluate/write/apply/read-back sequence. Resetting an action (suggestion
   record) invokes the action owner and never writes a fake persisted value.
   Where the host presentation has no per-row reset control, one explicit
   reset action for the section performs the same step; each reset is a user
   action, never automatic.

Read-back states are part of the model: `effective`, `stored`, `status`
(`ready`, `unavailable` with reason, `refused` with reason, `clamped` with
effective value, `unknown-host-state`). Presentation renders `effective` for
active controls and reports the rest.

---

## 4. Dependency model

### 4.1 One evaluator, three inputs

Dependencies are evaluated once in the shared layer, not per surface. The
evaluator takes:

- the **option declarations** (what depends on what, and what can be selected
  given the domain);
- a **capability/status snapshot** produced by the adapter from the engine's
  own answers where the engine owns the state: layout resolution
  (`hunmin_ctx_layout_supported`, `hunmin_ctx_layout_mode`), automatic-switch
  data status (`hunmin_ctx_autoswitch_data_status`), candidate readiness and
  status for the active surface/layout (`hunmin_ctx_candidate_prepare` /
  candidate frontend prepare result; `§5.3`), special-function host support
  (`hunmin_special_host.supports` / engine special peek), build capabilities
  (suggestion record compiled), and host availability (connected IME, valid
  keypad surface, permission/feature available);
- the current **stored/effective values** of the options the rule references.

An adapter never hand-codes a dependency predicate in a surface. It supplies
snapshot fields and renders the evaluator's state and reason. If a dependency
needs a fact the adapter cannot answer, the result is `unknown-host-state`
with the missing fact named, not a guessed enabled row.

### 4.2 Rules per option family

The following are the initial dependency declarations. They are data in the
shared model; new options (including #308 candidate options) add rows rather
than code branches.

| Option family | Requires | Unavailable when | Reason shown |
|---|---|---|---|
| Hangul layout / Latin layout | engine data directory and a supported layout of the matching `mode` | no supported layout for that slot; stored id unresolved (surface uses resolved default and reports it) | data missing / unsupported layout / wrong mode; resolved value |
| Commit unit | always available (`word` / `syllable`); changes what other rows may hold | never unavailable; selecting `syllable` makes automatic switch and candidate/Latin-layer features unavailable to the extent their owners say so | dependency reason on the dependent rows, not on commit unit |
| Automatic switch | engine `ReqMode13` state; modes data + candidate recognition data ready; word commit policy | modes/recognition data missing or broken, or commit unit is `syllable` (engine refuses ON; `#207`) | engine status detail (the specific missing/broken component); "word commit required" when syllable policy is why |
| Language-key bindings/list | host binding surface; engine classifier accepts the grammar; physical fallback rule per host | key cannot be captured (modifier-only, reserved/refused grammar) or host owns trigger and offers no row (`FE13`) | invalid/reserved key; platform-owned trigger exception in SPEC |
| Special-function modifier | function supported by host; automatic switch data ready when function is automatic switch; a language key exists/chord namespace is valid | host refuses function (`VOICE` on TSF/fcitx5/IBus), engine data gate refuses the function, or chord floor is invalid | function unsupported by this frontend; data reason; invalid modifier |
| Candidate feature (enabled/display rows) | candidate model supported by active surface; candidate data present and prepared for active layout pair; engine option accepted | candidate data absent/broken, surface has no candidate presentation, or surface is out of scope (Android physical candidate surface under `#482`; TSF has no candidate-enable row under `#482`) | data missing/broken; surface unsupported; model option not applicable |
| Candidate display values (`shown_max`, `candidate_max`, margin, exact visibility, guards) | candidate feature available; engine accepts range | feature off/absent; value outside domain; engine read-back clamps/rejects | prerequisite off; data unavailable; range/validation; show effective value when clamped |
| Candidate selection key/shift/digit (#308) | candidate feature available; selection-key surface exists (surface can receive a key binding/selection action); engine classifier accepts and the key does not collide with a higher-precedence binding or reserved key unless the engine's own precedence explicitly allows it | candidate feature off/absent; surface only supports tap/no key selection; key collides with language/Hanja/higher-precedence action or is reserved by the host; defaults/option set not yet defined (#308) | prerequisites; surface tap-only/out of scope; conflict naming the owner; #308 integration entry not yet enabled until defined |
| Suggestion record opt-in | record capability built; candidate feature available (otherwise nothing is recorded); engine/shared record state exists | build flag absent; candidate feature unavailable/off; no connected producer if the host cannot queue offline | not built in / candidate unavailable / no producer |
| Suggestion record reset | record capability built; action available even when opt-in off | build flag absent | not built in |
| Android keypad rows (erase unit, edge margin, long-press timeout) | soft keypad available for the active editor (not hidden by physical-keyboard policy `KP12`; safe-field hint may force surface state) | no soft keypad surface or option has no effect on the active mode | no keypad / not applicable |
| Android key bindings / special modifiers | host binding surface; physical/hardware key event; device supports the function (e.g. voice recogniser and permission) | action cannot be triggered (unsupported function/permission unavailable) | unsupported on this device / permission required; conflict reasons where applicable |
| Host presentation rows (toolbar style, TSF layout/key list) | host surface exists | row is not applicable on that entry point | recorded exception rather than an inert row |

Additional cross-option rules to encode once:

- **Candidate count relationships**: raising `candidate_shown_max` above the
  engine list cap is not an impossible setting if the engine defines the
  effective shown count as `min(shown_max, returned list, 8)`; the shared model
  reports the effective/clamped count and the reason. A value outside the
  declared range (`0` or `> 8`, negative margin) is invalid and rejected.
  Which count option is user-facing and its default belong to `#308`; the
  dependency table must not invent a second count.
- **Binding conflicts**: a chord used by two actions is a defined precedence
  case where the existing binding owner documents it (Android's capture
  warning and precedence table; TSF appends the unavoidable physical
  alternate; IBus drops invalid entries and reports them). The shared model
  does not replace those owner rules; it surfaces the conflict and effective
  winner. A chord that can never fire at all (grammar-refused, reserved,
  platform-impossible) is unavailable with the reason.
- **Host-default preservation**: if an option is unavailable, its stored value
  is not silently rewritten to a default except where the owner's engine
  read-back already normalises it (for example the engine refusing ON for
  automatic switch). The surface shows the effective value and the dependency
  reason; reset always writes the documented default.

### 4.3 What the user interface does

For a row computed unavailable or dependent:

- **Disabled with a visible reason** is the default treatment on toolkits that
  support a disabled state (WinUI, Win32, Gtk, Android). The reason names the
  concrete missing/broken prerequisite or capability, not merely "disabled".
  Existing patterns to preserve: TSF automatic-switch row names the specific
  missing/broken data component; IBus Gtk row dims and shows the sentence;
  Android `SettingItem` has `enabled` + reason badge.
- **Hidden** is reserved for a row that does not belong to that surface at all
  (a feature the frontend does not implement, an option whose surface is out
  of scope, or a build without the feature). The omission is recorded as a
  host exception in the frontend SPEC (`FE26`), with its reason; it is not an
  accidental absence.
- **Cannot select an impossible combination**: a disabled control is not
  activatable; a write that bypasses the control (capture, config file edit,
  stale window, external `gsettings` write, configtool field) still goes
  through the evaluator, is refused or clamped, and shows the engine read-back
  and refusal at the surface. Stored values and UI never show an unapplied
  value as active.
- **Backend rejection presentation**: the surface keeps the previous effective
  value, refreshes from read-back, and displays a status line or row reason
  naming the refusal; it does not silently revert without explanation. If the
  refusal came from an external write (GSettings changed, registry edit), the
  surface re-evaluates on the next refresh/live change notification and shows
  the same effective state.
- **Change in prerequisite**: when an option changes (e.g. commit unit,
  automatic switch, candidate data becomes ready, keypad becomes visible),
  the evaluator re-runs and dependent rows update immediately; a row that
  became unavailable is disabled and its active-looking state replaced by the
  engine's effective value.
- **Unknown host state**: if no engine can answer (no connected Android IME,
  settings window opened offline), rows whose dependency cannot be evaluated
  are shown as unavailable/unknown with the named limitation rather than as
  active values.

### 4.4 fcitx5's host presentation constraint

fcitx5-configtool has no disabled widget state in its config protocol
(measured in `frontends/fcitx5/src/config.h`). That is the one host exception
for presentation: the row stays visible with its annotation `Description`/
`ToolTip` naming the reason, the adapter rejects or clamps the write in
`setConfig`/`onChange`, and the config is rewritten/read back to what the
engine holds. The row cannot be made inert in the stock configtool; this is
recorded in the fcitx5 SPEC as the permitted UI limitation. If a later
implementation chooses a separate settings surface for fcitx5 it may use
disabled rows, but it must keep the same shared evaluator and write guard.
All other frontends are expected to render disabled-with-reason.

---

## 5. Shared home and implementation shape

### 5.1 Where the shared model lives

The option model and dependency evaluator are host-neutral shared behaviour
and live once in `frontends/common/config/` (a C library/header compiled into
each frontend's adapter/settings process, as the shared candidate, trace,
suggestion and session modules already are). It owns:

- the canonical option descriptors and category vocabulary;
- the dependency declarations and `evaluate(snapshot, request)` result;
- reset and action semantics;
- read-back/refusal state transitions.

`libhunmin` remains the source of truth for engine-owned values and their
validation; this design adds no per-option state to the core. If the existing
public read-back functions cannot answer a dependency (for example a candidate
data status distinguishing missing from broken, or a resolved layout status),
the engine gets an append-only read-only query with a closed status enum,
accepted deliberately in `libhunmin/tests/abi/symbols.txt` under `FE15`; the
exact symbol name is an implementation decision, not fixed here. Adapters
keep only host storage, storage defaults, UI widgets, key capture and
capability mapping (`FE11`).

### 5.2 Adapter contract (conceptual)

Each frontend supplies one adapter with the same shape; no UI class contains
a dependency branch:

- `snapshot()` — reads engine status and host capability fields; returns
  values plus status/reason enums, never localized prose.
- `read(id)` / `read_default(id)` — reads the single store home and its
  default.
- `write(id, value)` — persists only the request the shared evaluator allowed.
- `apply(id, value)` — pushes to the engine/layer or host view and returns
  the owner's answer.
- `readback(id)` — asks the engine/owner what it holds.
- `reset(id)` / `reset_all()` — invokes the same write/apply/read-back path
  with defaults; reset actions invoke the owning action.
- `label`/`reason` resources — host UI turns status/reason enums into its own
  localized text (Korean/English as the host presents today). No localized
  reason is stored in configuration or in the shared state.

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
    HUNMIN_CFG_UNKNOWN_HOST   /* adapter cannot answer the dependency */
} hunmin_cfg_status;

typedef struct {
    const char *id;              /* canonical shared option id */
    hunmin_cfg_owner owner;
    int kind;                    /* value or action */
    /* type/range/enum, dependencies; defaults come from the adapter store */
} hunmin_cfg_option;

/* evaluate one request against a fresh snapshot; fills state/reason/effective */
hunmin_cfg_status hunmin_cfg_evaluate(const hunmin_cfg_option *opt,
                                      const hunmin_cfg_snapshot *snap,
                                      const hunmin_cfg_value *desired,
                                      hunmin_cfg_result *out);
```

The actual API is deliberately not fixed here; the invariants are: one table,
no per-UI rules, status/reason are enums and UI-localized text is outside the
stored value.

### 5.3 Engine read-back status requirements

Existing calls cover most dependencies:

- layouts: `hunmin_ctx_layout_supported`, `hunmin_ctx_layout_mode`,
  `hunmin_ctx_layout_id`, and the frontend's resolve-slot rule;
- automatic switch: `hunmin_buffered_preedit_set_option/get_option("autoswitch")`
  and `hunmin_ctx_autoswitch_data_status`;
- special functions: `hunmin_buffered_preedit_special_chord`, `special_bind`,
  `special_peek`, `special` and the host `supports` callback;
- candidate display: `hunmin_buffered_preedit_set_option/get_option` for
  `candidate_shown_max`, `candidate_show_exact`, `candidate_max`,
  `candidate_min_margin_milli`, `candidate_select_key`,
  `candidate_select_shift`, `candidate_digit_select`, guards and surface;
- suggestion record: the candidate process opt-in/reset functions and the
  record hook state.

The gap is a **representable answer for why** candidate presentation is
unavailable: `prepare` currently returns success/failure without distinguishing
absent data, malformed data and unsupported surface/layout, while `FE26`
requires a specific reason. The design requires a read-only status query from
the engine (closed enum, one provider of the data status) or an equivalent
shared status derived from the engine's own prepare result plus its declared
missing/broken components. It must not become a second readiness computation in
a frontend. If new symbols are introduced, they are append-only and accepted
through the documented ABI list update.

---

## 6. Per-frontend plan

All four adapters call the same shared `frontends/common/config` evaluator;
each section names only what changes in the host integration and presentation.

### 6.1 Windows TSF — WinUI 3 and interim Win32 dialog

**Store and canonical mapping.** Extend `HunminTsfConfig`
(`frontends/tsf/src/config.h`) with the missing stored rows, each with an
environment test seam retaining `TSF12` order (environment → registry →
default): candidate display/selection options defined by #308, suggestion
record opt-in/reset (`SuggestionRecord`, reset action), and any host-owned
row that `TSF15` requires on both surfaces. Keep existing values and defaults
unchanged, including the `#308` trial defaults currently read from
`HUNMIN_TSF_CANDIDATE_*`; migrate those read sites from process-only variables
to store → environment → default without changing their effective defaults.
Keep `HUNMIN_TSF_CANDIDATE_LAT` and test-only env overrides as measurement
seams, not user rows.

**Shared read-only probe for the out-of-process WinUI exe.** The WinUI exe
currently loads layout JSON and writes the registry without linking the
engine. To satisfy read-back and dependency state, build one small native
read-only TSF configuration probe library (compiled from the shared config
evaluator + the TSF snapshot, calling `libhunmin` read-only) and consume it
from both the interim dialog and the WinUI exe (native helper loaded by the
C# application, or an equivalent in-process P/Invoke surface). The UI itself
must not reimplement dependency logic; it renders the rows/status the probe
returns. The probe constructs no document composition and performs no candidate
scoring; it only reads engine status/options for the current layout pair and
build/feature capabilities. If the probe cannot answer, the row shows
`unknown` with the named reason.

**Both surfaces (`TSF15`).** Bring the WinUI exe to parity with the interim
dialog: automatic switch row (with engine/data-status label and exact missing
or broken component), special-function modifier rows with unsupported
functions unavailable and reason, then the new candidate/suggestion rows as
their owners define them. Both surfaces read the same row model and reason
codes. Unsupported function rows such as `VOICE` on TSF are disabled with
"not supported on this frontend" instead of offering an inert choice (or
omitted if the host records that as not applicable; the design recommendation
is disabled-with-reason where the row already exists, to keep discoverability
and `TSF15` parity).

**Dependencies specific to TSF.** Automatic switch depends on word commit and
data status; the interim delivery caveat stays the condition wording already
ruled (`docs/DESIGN-FRONTEND.md#§2.1`, issue #215) and is not misrepresented
as a data prerequisite. Special-function modifiers depend on the language-key
binding list/chord rules and host function support. Candidate display/selection
rows depend on candidate data and the current surface; TSF has no
candidate-enable preference under the `#482` ruling and must not add one.
Suggestion record rows depend on the record build capability; when built,
provide runtime opt-in/reset and read-back (no build-flag-only behaviour).

**Tests.** Extend tier-F1 `tsf-config-test` / `tsf-test` (and the flagged-ON
record build test) to cover every row's store round trip, default, reset,
dependency states, engine read-back and both-surface row parity/behavior.
Live WinUI rendering and capture remain `[person]`/device-bound as today.

### 6.2 fcitx5 — `HunminConfig`

**Rows.** Keep the existing eleven rows and add the missing candidate rows
defined by the shared model once #308 fixes their names/defaults (`shown max`,
`show exact`, guard options, selection key/shift/digit replacement). Give each
row its canonical option id via the shared descriptor table; keep fcitx5
config option names stable for compatibility and map them to canonical ids.

**Dependency enforcement.** `setConfig`/`onChange` and `reloadConfig` go
through the shared evaluator and engine write guard before applying. A row
whose prerequisite is unavailable is annotated with the reason in its
description/tooltip (fcitx5 has no disabled widget); an impossible write is
rejected/clamped, engine read-back is saved into the config and the configtool
shows the effective value. `AutoSwitch` keeps its existing annotation-driven
label and status; `AutoSwitchMod`/`VoiceMod` gain the same reason handling.
`VoiceMod` is unavailable with the "fcitx5 has no voice recorder" reason.
Candidate rows are unavailable when candidate data is absent; suggestion
record/reset follow the shared record state; `SuggestionReset` remains an
action and self-clears.

**Reset.** Provide a reset action for settings whose host has no per-row reset
control (for example a one-shot reset option that goes through the same
adapter contract, or the configtool's equivalent). Candidate/model defaults
remain in `config.h` as their single home and are requested from the adapter.

**Tests.** Extend the fcitx5 config/UI tier (`engine-d1-fcitx5`,
`engine-d2-ui` and their config cases) with dependency state, rejected write
normalizing to read-back, reset, persistence and candidate-row #308
integration once names are fixed. Record the configtool limitation in the
fcitx5 frontend SPEC as the `FE26` host exception.

### 6.3 IBus — GSettings and settings window

**Schema and read-back.** Keep `org.freedesktop.ibus.engine.hunmin` as the
single store/default home. Add missing candidate rows and any shared option
rows from #308 after their definitions exist, mapping canonical ids to schema
keys. `switch-keys` already validates stored entries and reports invalid ones;
extend reset so a "restore defaults" action also restores entries recorded in
`managed-triggers` and returns the daemon trigger list to its prior state.
`voice-mod` becomes unavailable with the "IBus refuses VOICE" reason.

**Window.** `frontends/ibus/settings/ui.c` renders rows from the shared
evaluator using Gtk sensitivity + reason labels for all dependent rows
(automatic switch data gate, candidate data/feature off, unsupported function,
commit-unit/special interaction, invalid key list). Missing function rows and
dependency transitions refresh on GSettings `changed` and on window focus
(`hunmin_ibus_ui_refresh` already exists). The `--print` path reports stored
value, engine read-back, status/rejection reason and effective state for tests
and troubleshooting; it remains counts/text-free of personal data.

**Actions and live apply.** Suggestion reset remains the GSettings nonce
action; reset-to-default writes the schema default and lets the engine's
existing live-apply watcher re-read it. Keep the existing "rejected rows count"
reporting and extend it with per-row reason/status.

**Tests.** Extend `engine-d1-ibus-settings`,
`engine-d1-ibus-settings-persist` and `engine-d2-ibus-settings-ui` with every
row's set/apply/read-back/reset, dependency transitions, invalid-store
rejection, candidate rows and reset of managed triggers. Keep the memory vs
keyfile backend split from `docs/OPTIONS-MEASURED.md#§IBC-5`.

### 6.4 Android — `OverlayActivity` and `SettingsActivity`

**One row model, both entry points.** Put the Android rows in a shared Kotlin
row model driven by the shared C option evaluator (via the existing JNI bridge
or a thin extension). `OverlayActivity` and `SettingsActivity` both render the
same row list: `SettingsActivity` must not remain automatic-switch-only; when
an editor/service is connected it uses `ImeSettings` callbacks and engine
read-back, when not connected it reads stored values and marks dependency
state as `unknown-host-state` with the named reason (never shows an unchecked
checkbox as proof of engine state). The two surfaces share the same write
guard and reset actions.

**Rows to add/fix.**
- Add the missing **commit unit** row (`commit_behavior`) to both surfaces.
- Add **candidate** rows when the on-screen candidate surface is active and
  candidate data is ready: display rows and selection-key rows as defined by
  #308, with on-screen tap-only/out-of-scope surfaces (physical candidate
  surface per `#482`) recorded as unavailable/no row with reason. Stop relying
  solely on hard-coded `applyCandidateTrialOptions`; values come from the
  shared model/engine defaults, and no new defaults are invented (`#308`).
- Keep keypad rows (erase unit, edge margin, long-press timeout) but make them
  depend on the soft keypad surface (`KP12`/`KP17`); when only a hardware
  keyboard is active, show the state as unavailable/not-applicable for that
  editor rather than an inert row. Preserve the fixed soft layout pair.
- Key bindings/special modifiers: apply the shared host-function availability
  check; `VOICE` depends on device recogniser/permission state (show reason),
  `AUTOSWITCH` on data status; key conflicts keep the existing precedence
  warning but name the effective winner, and impossible/reserved chords are
  refused. Reset returns each binding to its platform default/alternate.
- Suggestion record opt-in/reset: expose the existing flag-gated rows on both
  surfaces (in flag-ON builds); in default builds record that the feature is
  not built in as a host exception/build capability rather than an inert row
  or hidden env-only switch.
- Input hints/keycap hints: no new user option; editor-hint policy remains
  shared requirement (`HINT-engine-role`, `TSF19`), and keycap corner hints are
  layout-data presentation (`KP13`, `KP16`). If a future request wants a
  hint-display preference, it is a separate feature decision and can plug in
  as a host category row.

**Persistence/apply.** Continue using `HunminPrefs`/`KeyBindings` stores; add
read-back for all engine-owned rows through the existing JNI option getters and
auto-switch status; writes from either Activity go through `ImeSettings`
callbacks when connected and the offline helper path otherwise, then re-render
from read-back. Do not keep a second copy of values in Activity fields.

**Tests.** Extend JVM unit tests (`engine-android-e1` family: e.g. new
dependency/row-model tests plus existing `AutoSwitchTest`,
`CandidateSurfaceTest`, `Keypad*Test`) for every row, dependency transition,
reset/persistence, offline `unknown` state, refusal/read-back, and
`SettingsActivity`/`OverlayActivity` row-model parity. Device/E2E rounds for
rendered dialogs remain `[device]` as today; unit tests must not require an
emulator.

---

## 7. Candidate selection-key integration contract (issue #308)

This section is a contract only. It does not choose defaults, remove
`candidate_digit_select`, or decide F1/F2 behaviour.

- **Ownership.** Issue #308 owns the candidate selection-key option set, their
  defaults, the fate of `candidate_digit_select`, and the engine's selection
  precedence. The shared option model consumes those definitions as
  `candidate`-category descriptors; it must not define a second key option or
  copy a digit/key map into a frontend.
- **Names and identity.** Every candidate selection option has one canonical
  descriptor id that maps to the engine option name(s) chosen by #308. If #308
  replaces `candidate_digit_select` with a new option set, the shared table
  changes entry-by-entry (add new, mark old internal/migrated); no frontend UI
  condition is edited to add a second key source.
- **Dependencies.** Selection-key rows are evaluated under the candidate
  dependency rules in `§4.2`: candidate feature must be available and the
  surface must accept key selection. A surface that is tap-only or whose
  physical candidate surface is out of scope (`#482`, e.g. Android on-screen
  trial) exposes the option as unavailable with the reason, unless #308
  explicitly defines key selection for it. Collisions with the language key,
  Hanja key, special-function chords or higher-precedence actions are
  evaluated with the engine's own classifier/precedence; the UI names the
  winner or refuses an impossible/no-effect binding, never silently accepts
  a dead key.
- **Defaults and migration.** Stored values for whatever option names #308
  settles are migrated by the #308 implementation (including a removed
  `candidate_digit_select` key: ignore/retire it under the generic unknown-key
  rule rather than letting it become a hidden active setting). Until #308
  lands, the descriptor table carries the current names as internal/unexposed
  or probe rows only; the existing env seams remain test/measurement seams.
- **Tests required from the integrating change.** For every new #308 option:
  dependency-disabled states (candidate off/data absent/no key surface),
  set/persist/read-back/reset, refusal on conflict/reserved value, and the
  removal/retirement path for superseded option names. These are added to the
  shared model tests and per-frontend settings tests in the same change that
  implements #308; no duplicate option definitions are merged first.

---

## 8. Compatibility and migration

- **Existing stores remain readable.** No existing registry value, GSettings
  key, fcitx5 config key or Android preference changes name or default in this
  design. New options are added with defaults equal to today's effective
  values; missing keys use those defaults; unknown keys are ignored and
  reported as `unknown`/retired, never guessed into behaviour.
- **Environment overrides keep their documented precedence only as test
  seams.** `TSF12` env → registry → default remains for TSF (and the
  candidate env vars retain their current measurement meaning), but the same
  option becomes settable through the stored row/UI so no user-facing feature
  is environment-only (`FE26`). An env override in a test can still pin a value
  above the user store; the shared model reports when an override is active so
  a UI does not present a store value as active while an override masks it.
- **New stored rows are opt-in-compatible.** Existing users get the current
  defaults and current behavior; dependency enforcement may disable a row
  whose data is absent, which is required rather than a behavior default
  change. `#308` owns the only default-behavior change lane (selection keys,
  digit removal, F1/F2 defaults).
- **ABI and packaging.** The shared option model has no per-layout or
  per-frontend branch and adds no engine state (`FE11`, `FE12`). Any new
  engine read-only status symbol is append-only (`FE15`) and accepted in
  `libhunmin/tests/abi/symbols.txt`; if no symbol is needed, no ABI change is
  made. Packaging additions are only the shared common config object linked
  into existing targets and the TSF read-only probe helper; no new data
  files or network/update path.
- **Host exceptions recorded per frontend SPEC (`FE26`).** At minimum:
  fcitx5's configtool has no disabled row state (description + write guard
  instead); TSF has no candidate-enable preference under `#482` and its
  interim delivery cannot honour automatic switch (existing `§2.1` ruling,
  label names the condition); IBus/fcitx5/TSF refuse `VOICE` (unsupported
  function row); TSF/Android suggestion record may be compiled out (row absent
  or disabled with build reason); Android soft keypad is fixed to
  `dubeolsik`/`us-qwerty` (`KP17`) and physical candidate surface is out of
  scope under `#482`; editor input-hint policy and keycap hints are not user
  preferences.
- **Migration of the current env-only TSF candidate settings.** Move reads to
  the shared store with defaults: display cap 2 (trial), margin 0, hide-exact
  1 / show-exact 0, guard suppress valid 0, select key/shift 0/0 as today;
  these are recorded as provisional values, not rulings. Once #308 defines the
  final names/defaults, the shared table and TSF migration map them once.

---

## 9. Test plan and verification

### 9.1 Shared model tests (new, before per-frontend wiring)

A host-neutral test binary in the common/frontends test area (for example a
future `frontend-config-model` ctest id, registration only after the
`tools/ci-time-budget.sh` check) pins:

- every option descriptor has one id, an owner, a category and a declared
  default source; no duplicate id/default;
- the dependency table over each snapshot combination: available, data
  missing, data broken, prerequisite off, host unsupported, build absent,
  unknown host, out-of-domain value, clamped value, engine refusal;
- a refused/unavailable request never writes the store and yields a reason;
  a read-back mismatch yields `refused`/`clamped` with effective value;
- reset writes the adapter default through the same path; action rows have no
  persisted value;
- every #308 descriptor plugs into the table without a second key map.

### 9.2 Engine/read-back tests

Extend existing engine tests (`engine-buffered-preedit`,
`engine-candidate-model`, `engine-key-rule` or their respective suites) only
where new read-only status/validation is added: automatic-switch refusals under
syllable policy and data status, candidate option domains and read-back, and
any append-only status query. No engine behavior change beyond read-only
status unless a dependency rejection already exists; do not add an engine
mode flag.

### 9.3 Per-frontend tests

For each frontend, cover for every option:

1. **Surface presence**: the row is present on each applicable
   configuration surface (TSF both surfaces; Android both Activities; IBus
   window; fcitx5 config), with the expected default and reset value.
2. **Persistence and reload**: a write survives a process restart/reload and
   an offline-unavailable surface still reads stored value with `unknown`
   dependency state.
3. **Live apply and read-back**: a write reaches the owner without restart
   (where the frontend's live-apply rule already allows it; TSF keeps its
   activation/apply-store timing), and the surface displays the engine
   read-back, not the requested value when refused/clamped.
4. **Dependency transitions**: prerequisite toggles on/off/absent/broken
   update availability/reason and dependent effective values for all rules in
   `§4.2` (including data gates, commit unit ↔ automatic switch, candidate
   data, special function support, keypad surface, suggestion build flag).
5. **Invalid-state rejection**: direct store edits or programmatic requests
   for impossible combinations are refused/clamped and reported; no UI shows
   an unapplied stored value as active.
6. **Reset/action**: per-row/section reset returns the default; suggestion
   reset clears the record path/state (distinct from option reset and from the
   user dictionary reset) and does not reset unrelated options.

Reuse existing test homes and commands:

| Frontend | Existing test ids / seams | Add |
|---|---|---|
| TSF | tier-F1 `tsf-test`, `tsf-config-test`, flagged `HUNMIN_SUGGESTION_RECORD=ON` standalone run | both-surface rows, candidate/suggestion rows/deps, probe read-back, reset |
| fcitx5 | `engine-d1-fcitx5`, `engine-d2-ui`, config cases in `testhunminui.cpp` | config write guard/read-back, deps/reset, new candidate rows |
| IBus | `engine-d1-ibus-settings`, `engine-d1-ibus-settings-persist`, `engine-d2-ibus-settings-ui` (memory/keyfile split per `IBC-5`) | all-row deps, reset managed triggers, candidate/suggestion rows |
| Android | JVM `engine-android-e1` unit tests; `bash tools/android-unit.sh` (needs SDK/JDK and absolute `HUNMIN_BUILD_DIR` on this host) | shared row model/deps/reset/offline state, both Activity row parity, candidate rows |
| Shared/engine | new common model test; existing engine suites for read-back | full dependency matrix and status query |

### 9.4 Budget and verification commands

Before any test is added, run `tools/ci-time-budget.sh` against a configured
build per `AGENTS.md` time-budget rule; keep the new shared/unit tests in the
cheap tiers (no sleeps, no UI device dependency) and record any slow-tier
placement with a measured line. Design/requirement acceptance in this task:

```sh
PYTHONUTF8=1 python3 tools/req-map-check.py
PYTHONUTF8=1 python3 tools/docs-lint.py --build-dir build
```

With no configured build dir `docs-lint` warns that the ctest count is not
checked; the design changes are in `docs/` and must leave docs-lint's error
count at zero. Implementation verification after this design is approved is
the per-frontend suite plus `ctest --test-dir build -j$(nproc) -LE slow` (with
the host-appropriate Android/Windows/Linux tiers listed in `AGENTS.md`).

---

## 10. Open design questions for the coordinator

These do not block the design record, but need a coordinator/maintainer
decision before or during implementation:

1. **fcitx5 configtool limitation.** Accept the host exception (row remains
   visible with a reason description; `setConfig` rejects/clamps and rewrites
   engine read-back) rather than building a separate fcitx5 settings window?
   *Recommendation:* accept the exception; it matches the measured toolkit
   (`OptionBase` has no enable state) and preserves one evaluator. Evidence
   that would change it: a supported fcitx5 config annotation/surface that
   renders a disabled row, or a maintainer requirement for a separate exe.
2. **TSF read-only probe linkage.** Approve a small native TSF configuration
   probe library linked with `frontends/common/config` + read-only `libhunmin`
   facts, consumed by both the interim dialog and WinUI exe, instead of
   duplicating status logic in C# or requiring the user-facing exe to host a
   composition layer? *Recommendation:* the probe library; it is the only way
   to keep the WinUI surface faithful to engine read-back under `TSF14`/`FE11`.
3. **Engine candidate data status.** Approve an append-only read-only status
   query (with closed missing/broken/unsupported enum) if the current prepare
   result cannot name the reason required by `FE26`? *Recommendation:* add the
   query deliberately under `FE15`; otherwise use an equivalent shared status
   derived from engine component status without a frontend recomputation.
4. **Meaning of "input hints" in the inventory.** This design records editor
   input hints as mandatory shared policy (not a user option) and keycap
   hints as layout-data presentation (no option). If the maintainer intended a
   user-configurable hint display in #498, that is a new feature decision and
   needs its own scope/ruling. *Recommendation:* keep them non-options and
   record the host-policy exception in the per-frontend SPECs.
5. **Unsupported special-function rows.** Show a disabled row with reason
   (`VOICE` on TSF/fcitx5/IBus) or hide it on those surfaces? *Recommendation:*
   disabled with reason on surfaces that already carry the row (discoverability
   and `TSF15` parity), and omit only where the host never had the feature and
   the frontend SPEC records it.
6. **Android `SettingsActivity` completeness.** Confirm both Android entry
   points should expose the full row list (same model, live when connected,
   stored/unknown when offline) rather than leaving
   `SettingsActivity` automatic-switch-only. *Recommendation:* full shared row
   list on both; otherwise record the system-settings screen as a deliberate
   partial surface exception in the Android SPEC.
7. **TSF suggestion-record opt-in.** Confirm TSF needs a runtime opt-in/reset
   row when built with `HUNMIN_SUGGESTION_RECORD=ON` (rather than remaining
   build-flag-only), per `FE25` opt-in requirement and `FE26`. *Recommendation:*
   runtime opt-in + reset row on both TSF surfaces when built; build-absent
   capability recorded as a host exception.
