# DESIGN-LINUX-INPUT-HINTS — editor hints on the fcitx5 and IBus lanes (issue #343)

Status: **design and measurement record, not a requirement.** The requirement
home stays `docs/SPEC-*.md`; no REQ id or `docs/REQ-MAP.md` row was added here,
because issue #343 says that row is written only after a separate ruling. This
file records what was read, what was run, and where the code lives.

## 1. Source of the rule, and the missing parent document

Issue #343 cites `docs/DESIGN-ANDROID-INPUT-HINTS.md` as its parent and points
at its §5 and §9 HINT-engine-role. That file is **not present** in this checkout or any ref
fetched from `origin`, and issue #333 has no comments. The rule actually
available is the maintainer's comment on #343, quoted verbatim:

> HINT-engine-role = A1 — the frontend owns the hint mode; the DECISION LOGIC is shared as a
> pure function across frontends; no engine mode flag, no ABI change. For this
> Linux issue: read capabilityFlags / set-content-type into a common EditorHint
> value, call one shared pure policy function (e.g. should_bypass_engine(hint)),
> and keep the bypass mechanism (raw key delivery / composition purge,
> engine option untouched) platform-local. The same function is used by #344
> (TSF).

That quote is the authority for the shape below. The absent parent document is
a finding, not a reason to invent §5 or §9 content.

## 2. What the signals are

Grades follow `docs/MODES-MEASUREMENT.md` §7. No code was copied from upstream;
these are behaviour facts read from headers and from the issue's own source
reads.

### fcitx5

`fcitx::CapabilityFlag` in `Fcitx5/Utils/fcitx-utils/capabilityflags.h` is the
client's capability set; the adapter reads it with `ic->capabilityFlags()`.
`PasswordOrSensitive` is the composite of two distinct bits.

| editor state | flag(s) | who reports it | grade |
|---|---|---|---|
| password / sensitive | `Password`, `Sensitive`, composite `PasswordOrSensitive` | fcitx5-gtk on GTK input purpose and entry visibility; fcitx5-qt on hidden-text and sensitive-data hints | `readable-prior-art` (issue #343's source reads) |
| numeric | `Digit`, `Number` | GTK `DIGITS`/`NUMBER`; Qt digits-only / formatted-numbers / prefer-numbers | `readable-prior-art` |
| phone | `Dialable` | GTK `PHONE`; Qt dialable-only | `readable-prior-art` |
| email / URL | `Email`, `Url` | GTK purpose; Qt character-class hints | `readable-prior-art` |
| name / Latin | `Name`, `Alpha` | GTK `NAME`/`ALPHA`; Qt prefer-Latin | `readable-prior-art` |
| raw editor | `Disable` | Qt `ImEnabled == false` | `readable-prior-art` |
| date / time | `Date`, `Time` | flags exist in the header; no setting client was found | `readable-prior-art` (finding kept open) |
| multiline / terminal | `Multiline`, `Terminal` | Qt sets `Multiline`; who sets `Terminal` is unmeasured | `readable-prior-art` |

### IBus

The engine-side vfunc `IBusEngineClass.set_content_type(purpose, hints)` carries
GTK's `IBusInputPurpose` values through. `IBusCapabilite` is event capability,
not an editor hint, and is not used here.

| purpose | common value | grade |
|---|---|---|
| `PASSWORD`, `PIN` | password | `readable-prior-art` |
| `DIGITS`, `NUMBER` | numeric | `readable-prior-art` |
| `PHONE` | phone | `readable-prior-art` |
| `URL`, `EMAIL` | URL, email | `readable-prior-art` |
| `NAME`, `ALPHA` | name | `readable-prior-art` |
| `TERMINAL` (from IBus 1.5.24) | terminal | `readable-prior-art` |
| `DATE`, `DATETIME`, `TIME` (from IBus 1.5.34) | date / time | `readable-prior-art` |

The `hints` word carries portable-field bits from the same client. On the IBus
lane (#488) the mapping is:

| hint bit | common value | disposition | grade |
|---|---|---|---|
| `IBUS_INPUT_HINT_HIDDEN_TEXT` | password | bypass (the secure path, same as `PASSWORD`) | `readable-prior-art` |
| `IBUS_INPUT_HINT_PRIVATE` | private | reported, not a bypass (the shared header keeps `PRIVATE` distinct from `SENSITIVE`; TSF `IS_PRIVATE` ruling) | `readable-prior-art` |
| `IBUS_INPUT_HINT_MULTILINE` | multiline | reported, not a bypass | `readable-prior-art` |
| `IBUS_INPUT_HINT_LATIN` | none | no matching shared enum value; ignored, no bypass without a ruling | `readable-prior-art` |

`HIDDEN_TEXT` is checked before the purpose switch, so a hidden-text field
cannot be downgraded by a non-secure purpose. A recognized purpose keeps its
previous mapping; `PRIVATE` and `MULTILINE` are applied when the purpose
itself has no more specific mapping (`FREE_FORM`/unknown). Other hint bits are
unmapped.

The Qt-to-IBus path is declared but never set: Qt's IBus proxy declares the
ContentType D-Bus property and no code in the readable proxy writes it. That
gap was measured on 2026-11-29 and is recorded here rather than treated as a
client bug to fix in this frontend. Grade: `readable-prior-art`.

## 3. Live measurement on this host

This is not a claim that real desktop applications were exercised. The
environment facts came from package queries and isolated probes; no package,
daemon, or desktop input method was installed, replaced, or reconfigured.
Repeat the GTK control with `tools/linux-hint-probe.sh build`; the Qt6 row
needs a small `QApplication` probe (password `QLineEdit`, focus, `QT_IM_MODULE=ibus`)
run under the same isolated `dbus-run-session` with `IBUS_ADDRESS` unset and a
private `XDG_CONFIG_HOME`/`XDG_RUNTIME_DIR`, comparing the engine log against
the GTK control. The fcitx5 and Qt-to-IBus rows were measured with
`dbus-monitor --session "type=method_call"` inside a private `dbus-run-session`;
repeat them with a focused password widget and real key events, otherwise Qt
does not create an input context and no capability call is emitted. Check that
`org.freedesktop.IBus` actually has an owner (`qdbus`/`dbus-monitor`) before
reading a missing input context as a Qt defect: the same Qt widget opened an
IBus input context when fcitx5's ibusfrontend owned that name. Compare against
the GTK control in the same session before reading a missing call as an engine
defect.

| lane / app class | what was observed | grade |
|---|---|---|
| fcitx5, host 26.04 / fcitx5 5.1.19 | `fcitx5 5.1.19` is installed (contrary to the earlier note that no runtime package existed), and `/usr/include/Fcitx5/Utils/fcitx-utils/capabilityflags.h` carries `Password`, `Sensitive`, `PasswordOrSensitive`, `Digit`, `Number`, `Email`, `Url`, `Disable`, `Terminal`, `Multiline`. The hunmin fcitx5 addon is **not** among the installed package files — only in this checkout's build tree — so a live capability-flag read against an installed hunmin addon cannot be run on the host. | package fact + `engine-measured` absence |
| fcitx5, Ubuntu 22.04 VM / fcitx5 5.0.14 | The VM's distro fcitx5 is 5.0.14, below the project's declared `Fcitx5Core >= 5.1.7` floor; a fresh CMake configure prints `Fcitx5Core not found: fcitx5 addon disabled`, so the hunmin addon cannot be built there without changing the floor. Client-side signals were still measured with `dbus-monitor` in an isolated `dbus-run-session`: a Qt5 `QLineEdit` with `ImhHiddenText | ImhSensitiveData | ImhNoPredictiveText` issued `org.fcitx.Fcitx.InputContext1.SetCapability` with the `Password` bit set (`962081063034`, then `1030800539770` with `Sensitive` too), and a GTK3 `GtkEntry` with `InputPurpose.PASSWORD` issued the same method with `Password` set (`962072674394`). Focus had to be real (`xdotool windowfocus`) before Qt created an input context. No host daemon or input method was touched. | `engine-measured` (client call observed; addon receipt not measured here) |
| IBus, GTK `GtkEntry` with `InputPurpose.PASSWORD` | `tools/linux-hint-probe.sh` ran a real GTK entry in a private D-Bus session. The client selected `IMCTX:ibus`, and the engine logged `content-type purpose=8 hints=0 -> hint=1` — GTK's PASSWORD purpose reached the shared policy. The first probe attempt had no window-manager focus and made no IBus call; the harness fix was `GdkWindow.focus()`, the same one `tests/e2e/gtk-harness.py` uses. | `engine-measured` |
| IBus, Python IBus client calling `set_content_type(PASSWORD, 0)` | the call was issued against a live private `ibus-daemon` and the hunmin engine was selected; engine receipt is asserted in `engine-d2-ibus-ui` | `engine-measured` |
| Qt5 and Qt6 applications to IBus | Cross-measured on host 26.04 / Qt 6.10.2 / IBus 1.5.34 and in the Ubuntu 22.04 VM / Qt 5.15 / IBus 1.5.26. With `QT_IM_MODULE=ibus` and a focused, keyed `QLineEdit` (`ImhHiddenText | ImhSensitiveData`), the IBus plugin loaded but **no** `org.freedesktop.IBus.InputContext` was created and the engine logged no `content-type`; the GTK3 control in the same session did deliver its purpose. **This row is a harness finding, not a frontend verdict.** In a second VM run with the same Qt5 widget and `QT_IM_MODULE=ibus` but with fcitx5's `libibusfrontend.so` owning `org.freedesktop.IBus` instead of a private `ibus-daemon`, Qt **did** create an IBus input context and issued `SetCapabilities` — it still did not change the ContentType property. So the missing input context in the first run tracks how the private daemon registered its D-Bus name, not Qt5-vs-Qt6 or the engine. The earlier reading that the Qt IBus proxy never opens a context was retracted on this evidence. Qt-to-IBus ContentType delivery with a properly registered daemon remains **unverified-here**; Qt-to-fcitx5 capability delivery is measured above. No host daemon or desktop input method was changed. | `engine-measured` (harness), `unverifiable-here` (real Qt-to-IBus hint) |
| terminal (`gnome-terminal` present) | no purpose or hint was observed from the live terminal | `unverifiable-here` |
| Chromium / Electron (`google-chrome` present) | no live hint was observed; the browser's field classification is not measured here | `unverifiable-here` |

A second, more consequential fcitx5 fact was measured while writing
`engine-d2-ui`: setting `CapabilityFlag::Password` **after** a context already
has focus deactivates the input method immediately. The test therefore asserts
`Sensitive` (the other half of `PasswordOrSensitive`) for the adapter's
purge-and-decline path, and asserts the `Password` bit with the flag set before
focus, which is how a real client reports it. Grade: `engine-measured`.

## 4. Design as built

- `libhunmin/include/hunmin/editor_hint.h` owns the shared `hunmin_editor_hint` value
  and the one pure decision `hunmin_editor_hint_should_bypass_engine(hint)`.
  It is a header-only core contract: `libhunmin` gains no mode flag, no ABI
  symbol and no schema field; only the platform-specific signal translation
  stays in each frontend (`docs/architecture.md#§2a`).
- `HunminAdapter::keyEvent` in `frontends/fcitx5/src/hunminadapter.cpp` maps
  `capabilityFlags()` into that value. A secure or raw-editor field calls
  `HunminState::reset()` -- a **silent** drop, never `flush()`, because a flush
  would commit the in-flight Hangul into the field the person must type in
  Latin -- clears the candidate window, and declines the key.
- `hunmin_ibus_editor_hint(purpose, hints)` in `frontends/ibus/src/hunmin_engine.c`
  maps both the GTK purpose and the hint bits into the same value. Entering a
  secure field (purpose `PASSWORD`/`PIN` or hint `HIDDEN_TEXT`) calls
  `hunmin_state_reset()`; `hunmin_process_key_event` then declines every key
  without re-purging, so a password field does not get an empty preedit event
  per keystroke. `PRIVATE`, `MULTILINE` and `LATIN` keep the ordinary
  composition path; `LATIN` has no shared vocabulary value and is recorded as
  ignored rather than given an unruled bypass.
- Numeric, phone, email, URL, name, date, time, multiline, terminal and private
  values are carried in the common vocabulary but do **not** bypass. An
  autoswitch policy for those fields is priced by the Android analysis, but no
  ruling for the desktop lanes is recorded here, so none was implemented.

The bypass is deliberately a decline, not an accepted key: accepting would
make fcitx5 or IBus believe the input method consumed the character, and the
client would receive nothing.

## 5. Verification and boundaries

- `engine-editor-hint-policy` (tier A, libhunmin) pins the shared pure function
  without a frontend. `engine-d2-ui` pins fcitx5's mapping, silent purge and
  raw-key decline. `engine-d2-ibus-ui` pins IBus's `set-content-type` handler,
  the purpose and hint-bit mapping (`HIDDEN_TEXT` bypass; `PRIVATE`,
  `MULTILINE`, `LATIN` non-bypass), silent purge, raw-key decline and return
  to composition.
- The GTK half is an environment-bound procedure, not a ctest tier: run
  `tools/linux-hint-probe.sh build`; its engine-side assertion is the logged
  content-type line quoted in §3. The opt-in `HUNMIN_IBUS_HINT_PROBE` message
  is silent unless that procedure runs.
- No change to `libhunmin/`, the ABI symbol list, layout data, goldens, or a
  REQ row. The issue's last checklist item remains explicitly unmet until the
  maintainer rules on the REQ entry.
- The per-app live measurement table in §3 is intentionally incomplete. A
  future session with a real fcitx5 desktop and a Qt-to-IBus probe can replace
  the `unverifiable-here` rows; this file records the gap, not a verdict.
