# hunmin — module architecture

Single source of module contracts, dependencies, and the data-vs-code rule.
Status: **shape + contract reference only** — no design verdict, no implementation.

---

## 1. Modules and their boundaries

| Module | Lives in | Role | Depends on |
|---|---|---|---|
| **libhunmin** | `libhunmin/` | Core engine: `hunmin_ctx` (layout/load), `hunmin_ic` (per-key composition, commit/preedit, options), the shared word-recognition model behind ReqMode8 and FE24, and the shared FE24 candidate model (`candidate.c`; layer-scoped list, key-index search, scoring, guards, FE21 suspend, FE23 context ring). Stable ABI, append-only. | `data/` (JSON: layouts, compose, hanja, krdict, idioms; candidate and recognition data when present under `candidate/` with its own `LICENSE.md`/`meta.json` attribution/terms; English dictionary under `modes/`) |
| **fcitx5 addon** | `frontends/fcitx5/` | Host-integration adapter (FE11): fcitx5 `InputMethodEngine`/`InputContext`. It carries no judgement of its own since 2026-11-01 (#164) — the engine's answer is `hunmin_buffered_preedit_take_judgement`. | `libhunmin` ABI; `frontends/common` |
| **IBus engine** | `frontends/ibus/` | Host-integration adapter (FE11): IBus engine, settings store and UI. | `libhunmin` ABI; `frontends/common` |
| **Android IME** | `frontends/android/` | Kotlin IME (`HunminInputMethodService`), JNI shim (`HunminNativeBridge`), layout/keys data, settings/UI. | `libhunmin` ABI (shipped as `.so`); `frontends/common` |
| **Windows TSF TIP** | `frontends/tsf/` | Host-integration adapter (FE11): TSF text service, candidates, settings/UI. | `libhunmin` ABI; `frontends/common` |
| **frontends/common** | `frontends/common/` | Shared host-neutral frontend glue/state: candidate view/frontend, trace dialect/session, suggestion record schema/state, session id/clock. One implementation, not a copy per adapter. | `libhunmin` ABI |
| **tools** | `tools/` | `kbd2data`, `extract_tables`, `gen-conformance`, `trace-check`, `doctor.py`, `docs-lint`, etc. | `libhunmin` dev headers |

## 2. Ownership rule

FE11 (`docs/SPEC-FRONTEND.md#§FE11`) is the requirement; the detailed seam is
`docs/DESIGN-FRONTEND.md#§11`.

- **Engine owned (`libhunmin`)**: layout discovery and data interpretation, composition and judgement, commit/preedit, buffer lifecycle, options, `hunmin_ctx_layout_mode()` (the per-layout `hangul`/`latin` split), shared word recognition for ReqMode8/FE24, candidate model/ranking/guards and selection-key precedence, Hanja conversion state, special-function chord table/state/resolution, the editor-hint vocabulary and bypass policy, and the append-only ABI.
- **Shared frontend-owned (`frontends/common`)**: host-neutral behaviour, schema and state that more than one frontend needs — the shared candidate frontend/view, trace dialect/session, suggestion record schema/state/hooks, and the shared session id/clock. One implementation lives here, never a copy in each adapter.
- **Frontend owned**: host integration only — platform key/event translation, host delivery/rendering, host config storage/UI, host capability/permission mapping into a shared contract, and host-specific presentation (including candidate display and the per-IM on/off *surface*, ReqMode13; the engine owns the state, the frontend exposes it).
- **None owned in the core**: anything that differs between frontends (adaptation of the same rule to different event spaces) belongs in the frontend, not `libhunmin`.
- **Adapter code-LOC is a diagnostic signal only** (`tools/check-frontend-invariants.py` I8), not a pass/fail line: a large adapter cues a review for shared logic that leaked into the wrong layer. The fix is moving shared behaviour to its one home, never dropping a feature or shaving tests.

## 2a. Dependency direction

The allowed direction is **frontends → libhunmin**, never the reverse:
`libhunmin` sources and headers never include a frontend or `frontends/common`
path, and every frontend reaches the core through the `hunmin` target /
installed ABI. Frontends may share host-neutral glue through
`frontends/common`; a rule that is the SAME in every frontend (for example the
pure editor-hint bypass decision) lives in `libhunmin` as a platform-free
contract, and the translation of each platform's signal into that contract
stays in the frontend. This is why
`libhunmin/include/hunmin/editor_hint.h` owns the shared `hunmin_editor_hint`
vocabulary and `hunmin_editor_hint_should_bypass_engine()`, while fcitx5,
IBus, TSF and Android each read their own signal. Header-only contracts add
no ABI symbol; `hunmin.h` and `hunmin/editor_hint.h` are installed by the
`libhunmin-dev` package, while `libhunmin` itself carries only the runtime
library.

## 3. The language-detection question (ReqMode8) — design, now decided

Requirement (SPEC-MODES.md): a single judgement rule, owned by one component,
delivered identically in fcitx5, Android, and (planned) Windows. Two virtual
architectures satisfy it:

- **Engine-owned** — guessing/shadow-composition inside `libhunmin`, one ctx
  rule, ABI change.
- **Adaptor-owned** — `language_detect.*` (fcitx5) keeps a shadow `hunmin_ctx` on the
  Latin layout and replays the buffered word at the judgement boundary.

**Decision (2026-10-13): Adaptor-owned.** ReqMode8 is too heavy for the engine: it
touches composition-unit (syllable→word), the composition boundary on every
layout, `STR_CAP` truncation semantics, and preedit length — a load question
with no measurement yet (`DESIGN-MODES.md §4`), plus a `hunmin_ctx` state
model that is not built for dual-layout shadow sessions. The engine's job is
composition and commit/preedit; a cross-frontend validity judgement is a
frontend concern. The engine keeps `hunmin_ctx` as a single-layout session and
stays ABI-stable. `language_detect.*` was the fcitx5 implementation; the same
contract (shadow `hunmin_ctx` + per-boundary replay) was the record for what
Android would do under the same rule.

*Superseded 2026-11-01 (#164):* the maintainer ruled the judgement **engine-owned
and the switch frontend-owned**
(`wiki/decisions/2026-11-01-the-engine-judges-the-frontend-switches.md`). The replay now
lives in `libhunmin/src/buffered_preedit.c#latin_reading`, the formula in
`#judge_boundary`, the answer in `hunmin_buffered_preedit_take_judgement`, and
`language_detect.{h,cpp}` is retired. The paragraph above is kept as the record of
the 2026-10-13 decision and of why the load argument did not survive the data
moving into the core first.

The maintainer's earlier recorded position (`SPEC-MODES.md` ReqMode3, now
requirement-only) is superseded for design; the rule — one state,
`hunmin_ic_set_option(autoswitch)`, no per-frontend settings store — is unaffected.

*Amended 2026-12-21 (#482):* ReqMode8's validity source and FE24's candidate
source are one engine-owned shared word-recognition model covering both
composing layers (Hangul and Latin), with data contract in
`docs/SPEC-SCHEMA.md` §Shared recognition data. Requirement text lives only in
`docs/SPEC-MODES.md` §ReqMode8, `docs/SPEC-FRONTEND.md` §FE24/§FE25 and
`docs/SPEC-ANDROID-KEYPAD.md` §KP27; mechanism and design-review record live in
`docs/DESIGN-AUTOSWITCH-CANDIDATES.md`.

## 4. Data vs code

- **Layout behaviour is data, never code.** `data/layouts/*.json`, `data/compose/*.json` are JSON; adding a layout = adding a file + golden test. The engine knows composition; it does not know what a keyboard is.
- **Layout ids are strings, never numeric**, in the ABI (`id` in layout JSON, `hunmin_ctx_layout_id()`).
- **Invariants**: `id` must equal the filename; `mode` ∈ {`hangul`, `latin`}; `schemaVersion` validated by `tools/doctor.py`. A misspelled mode costs one mis-filed row, not a build failure.
- `romaja` reports `hangul` as its mode: it is typed in Latin but composes Hangul, and its mode says what the layout *produces*.

## 5. Cross-module contracts (anchor symbols)

| Contract | Anchor | Notes |
|---|---|---|
| Context + layout discovery | `hunmin_ctx_new/dirs`, `hunmin_ctx_layout_count/id/mode` | dirs scanned at runtime; NULL dirs → `HUNMIN_DATA_PATH` |
| Input context | `hunmin_ic_new/process/commit/preedit/flush/reset/set_option` | commit is destructive; one read per consumer |
| Mode query | `hunmin_ctx_layout_mode(ctx,i) → "hangul"\|"latin"` | `HM_MODE_HANGUL=0`, `HM_MODE_LATIN=1` |
| Options | `hunmin_ic_set_option(ic,"caps",1)` etc., read back with `hunmin_ic_get_option(ic,"caps"",&v)` | engine-owned state, one home per value; a frontend surfaces it and keeps no copy. `"autoswitch"` (ReqMode13) is one of these: OFF on a fresh ic, it survives the layer's ic re-creation on a language toggle, and ON is refused where the modes word list is not installed (B3's data gate, asked with `hunmin_ctx_autoswitch_data_present()`) |
| External text pass-through | `hunmin_ic_flush` (commits in-flight first) | voice / out-of-band text must never go through the jamo pipeline |
| Android data path | `HunminNativeBridge.kt` ↔ `libhunmin.so` | native shim bridges Kotlin → C ABI |
| fcitx5 addon lifecycle | `HunminAdapter`, `HunminState` | `hunminadapter.cpp#HunminAdapter` owns the adapter; `HunminState::keyEvent` feeds the layer and `HunminState::applyJudgement` performs the mode change the engine's judgement asks for |
| Cross-frontend equivalence | `docs/DESIGN-FRONTEND.md` | same key sequence → same commit/preedit/consumed; TSF interim and native agree |
| Shared candidate model (FE24) | `hunmin_buffered_preedit_candidate_prepare/refresh/choose`, `hunmin_buffered_preedit_classify` | engine owns key sequences, edit search, ranking, guards and replacement span; `candidate.c` reads layout/surface data generically (no layout branch), `docs/DESIGN-CANDIDATE-MODEL.md` holds the design; 2026-12-21 (#482) extends it with cross-script/command candidates and the 1/2 selection trial (`docs/DESIGN-AUTOSWITCH-CANDIDATES.md`) |
| Shared word recognition (ReqMode8, FE24) | symbols per `docs/DESIGN-AUTOSWITCH-CANDIDATES.md` | ctx-cached recognition data loaded through `hm_data_dirs`, per-source fail-closed; mechanism and data contract pointers in `docs/DESIGN-AUTOSWITCH-CANDIDATES.md` / `docs/SPEC-SCHEMA.md` §Shared recognition data; no per-layout code |

## 6. Version / ABI policy

- `HUNMIN_ABI_VERSION` (1) in `libhunmin/include/hunmin.h`.
- Append-only ABI; new symbols added deliberately, not by `switch`/`per-layout` numeric ids.
- Layout identity is always a string.
