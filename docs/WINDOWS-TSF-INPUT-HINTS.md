# WINDOWS-TSF-INPUT-HINTS — the TSF adapter follows the editor's InputScope (issue #344)

Status: **design and measurement record**, not a requirement home. The
requirement is `docs/SPEC-TSF.md#§TSF19`; the shared decision function is
`libhunmin/include/hunmin/editor_hint.h`. The platform split and the HINT-engine-role ruling
are recorded in issue #344's comment and in
`docs/DESIGN-ANDROID-INPUT-HINTS.md#§9 Ruling questions` (on the parallel,
unmerged #333 branch). Requirement prose is not restated here.

## 1. What was collected

- `readable-prior-art`: the local Windows SDK 10.0.26100 header
  `um/InputScope.h` defines the `InputScope` enum (including `IS_PASSWORD` 31,
  `IS_NUMERIC_PASSWORD` 63, `IS_NUMERIC_PIN` 64, `IS_ALPHANUMERIC_PIN` 65,
  `IS_ALPHANUMERIC_PIN_SET` 66, `IS_URL` 1, `IS_PRIVATE` 61), the
  `GUID_PROP_INPUTSCOPE` property GUID and `ITfInputScope::GetInputScopes`.
  Nothing was copied from Windows sources; this is the API contract.
- `readable-prior-art`: `ITfContext::GetProperty(GUID_PROP_INPUTSCOPE, …)` is
  the same pipeline `frontends/tsf/src/displayattr.cpp` already uses for
  `GUID_PROP_ATTRIBUTE`. The value is a `VT_UNKNOWN` carrying
  `ITfInputScope`; `GetValue` needs an edit session, so the read is one
  synchronous `TF_ES_READ` session on the selection range.
- `engine-measured`: tier F1 drives real `GUID_PROP_INPUTSCOPE` reads through
  the mock property channel and asserts both key phases, the mapping and the
  composition purge (`frontends/tsf/test/tsf-inputscope-test.cpp`).

## 2. The shape

Each frontend maps its own signal to `hunmin_editor_hint`; the single pure
function `hunmin_editor_hint_should_bypass_engine` answers the shared question. TSF
keeps the mechanism local: `CTextService::HintBypass` reads the scope per key
(an app can change it on the same document), and `PurgeHintComposition` ends
the live composition with empty text and resets the layer. That is a
pass-through, **not** a boundary: no word is delivered and no judgement runs.
Both `OnTestKeyDown` and `OnKeyDown` answer the same way, because a host that
accepts a test-phase claim never calls the down phase.

Only the password family bypasses. Autoswitch policy for URL/email/numeric is
#333 §9 HINT-email-uri-judgement and stays open, so those hints are mapped and reported but do not
change behaviour. `IS_PRIVATE` is mapped but is not treated as a password
decision. Fail-open is the rule: a missing property or unknown scope is
`HUNMIN_EDITOR_HINT_DEFAULT`.

## 3. Per-app live measurement table

The issue's first work item asked which real applications advertise scopes.
That measurement has **not** been run in this pass; the table is recorded as a
gap, not filled with an assumption.

| host / field | observed InputScope | grade | note |
|---|---|---|---|
| Notepad (plain text) | not measured | unverifiable-here | the issue's expected `IS_DEFAULT` remains a prediction |
| Chromium login field | not measured | unverifiable-here | #221/#222 are host-interaction rounds, not InputScope reads |
| WPF / WinUI `InputScope` field | not measured | unverifiable-here | the API sets the property; no local round drove it |
| terminal emulator field | not measured | unverifiable-here | no probe app was staged |
| mock probe with `IS_PASSWORD` | bypass asserted | engine-measured | tier F1, both key phases and the purge |

The safe procedure is still `tools/tsf-sandbox.ps1` with a probe app that calls
`SetInputScope(HWND, IS_PASSWORD)`; it stages its own TIP and never touches the
product install. A live round needs a working Windows Sandbox on this host,
which is environment-bound here.

## 4. Verification note

`tsf-test` on this host carries four pre-existing failures at the branch's
base commit (`QuestionAndCommaThenEnterOnTheNativePath`, both corpus replays,
and `Datadir.ModuleDirDataLoadsWithNoEnvironmentHelp`); the same four fail in
an untouched sibling worktree at the same commit, and are fixed on the unmerged
#341 branch. The four hint cases added here pass in the same binary.
