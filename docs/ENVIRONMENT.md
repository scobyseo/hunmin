# hunmin — Development Environment

This document is the **requirement and procedure** reference: which toolchain
version a lane needs, how to invoke it, and which platform rules a contributor
must respect. It does not record what happens to be installed on any particular
machine — that is host state and belongs outside the repository.

The tier names and what each asserts live in `docs/TESTING.md`; the time budgets
live in `AGENTS.md` and `docs/CI-TIMING.md`.

## General rules

- Keep the project-local Python environment (`tools/.venv`) separate from any
  ambient interpreter; invoke repo tools with that interpreter when a tool does
  not pin one itself.
- Never kill a shared daemon by pattern (for example `pkill -9 dbus-daemon`):
  cleanup by recorded PID, or a session/compositor that other processes own goes
  down with it.
- An exclusive-create lock is `( set -C; : > FILE )` or a syscall, not the
  `mkdir` binary: on hosts where `mkdir` is a non-atomic reimplementation, two
  processes can both "win" the same path. The D3 display reservation uses the
  noclobber form.
- Path form is a contract, not a preference. On a Windows host a native program
  (Gradle's JVM, CMake, `java.exe`, python) needs `C:/...` (`cygpath -m`), while
  an MSYS `PATH` entry needs `/c/...` (`cygpath -u`) — a `C:/...` entry is split
  at the drive colon. Gradle's classpath needs `\r` stripped before joining with
  `;`. A committed `.sh` invoked from CMake or Python runs through `bash <path>`
  on Windows; cmd.exe rejects `./gradlew` (use the `.bat`).
- Do not hardcode a host path in a committed tool: take it as an argument, a
  derived path, or an environment variable.

## Batch 1 — Linux core, goldens and the fcitx5 addon

```sh
sudo apt install -y clang llvm ninja-build \
    python3-evdev python3-venv \
    xvfb x11-utils \
    devscripts debhelper dh-cmake equivs
```

- `clang` + `llvm` for the libFuzzer harnesses and `llvm-cov`; GCC cannot drive
  libFuzzer.
- `xvfb` + `x11-utils` for tiers D2/D3. D3 injects with **XTEST**, not uinput:
  Xvfb has no evdev backend and `/dev/uinput` is root-only in CI, so keys enter
  at the X server.
- `python3 -m venv tools/.venv && tools/.venv/bin/pip install evdev pytest`.
- The fcitx5 addon needs the distro dev packages (`fcitx5-modules-dev`,
  `extra-cmake-modules`). The supported floor is the version shipped by
  Ubuntu 24.04 (5.1.7); building 5.1.13 from source is no longer required
  (`docs/CI-TIMING.md` §5).

`tests/e2e/run-d3.sh` must not inherit a desktop session: fcitx5 prefers
`WAYLAND_DISPLAY` over `DISPLAY` and can attach to the real compositor instead
of the test Xvfb. The script unsets `WAYLAND_DISPLAY`, `XDG_SESSION_TYPE`,
`XDG_CURRENT_DESKTOP` and `XDG_SESSION_DESKTOP` before launching. Do the same
when invoking fcitx5 by hand for debugging.

For package builds, `debhelper` 13.31+ passes
`-DFETCHCONTENT_FULLY_DISCONNECTED=ON`; pre-populate the googletest dependency
and configure with `-nc` (as `tools/build-deb-wsl.sh` does), otherwise
`dh_auto_configure` fails before the tests exist. Check executable bits after a
checkout on filesystems that ignore mode bits.

The `windows-latest` CI job is **disabled** by ruling (issue #51 — Windows is
out of scope for this version). There is therefore no MSVC coverage in CI; the
portable tier uses mingw. Re-enabling MSVC is a separate decision, not a
failed job to silently keep red. Wine is deliberately excluded: incomplete TSF
support makes the signal invalid.

## Batch 2 — Android IME

| component | required version / floor |
|---|---|
| JDK | 17 |
| Android platform / build-tools | 35 / 35.0.0 |
| NDK | **27.3.13750724** (the shipped `cmake/android.toolchain.cmake` targets it) |
| emulator image | API 35, x86_64, Google APIs |
| Gradle | the in-repo wrapper (no system Gradle) |

```sh
export JAVA_HOME=<jdk-17-root>
export ANDROID_HOME=<sdk-root>
export ANDROID_NDK=$ANDROID_HOME/ndk/27.3.13750724
export PATH=$JAVA_HOME/bin:$ANDROID_HOME/cmdline-tools/latest/bin:$ANDROID_HOME/platform-tools:$ANDROID_HOME/emulator:$PATH
```

The end-to-end tier requires an accelerated x86_64 AVD — KVM on Linux, WHPX on Windows —
at the version required by the pinned SDK tools. `emulator -accel-check` is the
availability probe. `tools/android-e2e.sh` launches headless with
`-no-window -no-audio -no-boot-anim -gpu swiftshader_indirect -no-snapshot`,
waits for `sys.boot_completed`, and **skips by design** when no device is
attached. Whether a given machine has the driver is host state, not a
repository fact.

`tools/keymap-fixture.py` verifies the Android keycode table against
`android.jar` with `javap`; without `JAVA_HOME` it prints a skip and exits 0, so
a green run on a host without a JDK has not checked that column. It also needs a
keysym header (`libxkbcommon-dev` or `libx11-dev`).

### Signing a release APK for the debuggable gate

`assembleRelease` produces an unsigned APK, and `adb` refuses to install it
(`INSTALL_PARSE_FAILED_NO_CERTIFICATES`). The gate check therefore needs a
throwaway debug keystore; this is **not** release packaging:

```sh
export JAVA_HOME=<jdk-17-root>
export PATH="$JAVA_HOME/bin:$PATH"          # apksigner execs a bare `java`
export ANDROID_HOME=<sdk-root>
keytool -genkeypair -keystore $ANDROID_HOME/debug.keystore \
  -storepass android -keypass android -alias androiddebugkey \
  -keyalg RSA -keysize 2048 -validity 10000 \
  -dname "CN=Android Debug,O=Android,C=US"
cd frontends/android && ./gradlew assembleRelease
BT=$ANDROID_HOME/build-tools/35.0.0
$BT/zipalign -f 4 app/build/outputs/apk/release/app-release-unsigned.apk /tmp/aligned.apk
$BT/apksigner sign --ks $ANDROID_HOME/debug.keystore \
  --ks-pass pass:android --key-pass pass:android --ks-key-alias androiddebugkey /tmp/aligned.apk
adb install -r -g /tmp/aligned.apk
```

A release build installed this way must ignore the Bluetooth-keyboard tier trace broadcast and
refuse `run-as`; that is `FLAG_DEBUGGABLE` doing its job.

For key injection through `adb`, the source is a positional argument before the
command: `adb shell input keyboard keyevent 29`. The form
`adb shell input -source keyboard keyevent 29` does not exist.

## Batch 3 — Windows portable cross-builds

```sh
sudo apt install -y mingw-w64
cmake --toolchain x86_64-w64-mingw32 ...   # libhunmin.dll + conformance traces
```

The engine cross-builds with mingw (same core target, GCC). MSVC proper is not
needed for this tier, and there is no MSVC coverage in CI while the Windows job
is disabled. Wine is not a substitute (TSF support incomplete).

## Batch 4 — Windows TSF TIP

The TIP subproject needs Visual Studio 2022 (Desktop development with C++,
C++ ATL, Windows SDK) and the Windows SDK's TSF Accommodation Tool for
interactive COM debugging; `pywinauto` is used for the F2 UIA assertions.
Physical Bluetooth-keyboard checks (F3) need a USB dongle passed through to the
VM; injected keys are the automatable fallback. The TIP builds with
`tools/build-msvc.bat`; see `docs/WINDOWS-TSF-API-NOTES.md` and
`docs/BUILD-SYSTEM.md` for the CMake wiring.

A `.bat` for cmd.exe must be pure ASCII: cmd reads bat files under CP949 and a
single UTF-8 non-ASCII character can garble the parse. Check with
`grep -nP '[^\x00-\x7F]' file.bat`.

## Batch 5 — IBus engine dev headers

The IBus frontend needs `ibus-1.0.pc` and `ibus-1.0/` headers at build time and
the distro `libibus-1.0.so.5` at run time; the compile-time floor is 1.5.26
(Ubuntu 22.04). `frontends/ibus/CMakeLists.txt` accepts
`-DHUNMIN_IBUS_PREFIX=<prefix>` when the `.pc` cannot be repaired:

- the shipped `.pc` says `prefix=/usr`; `PKG_CONFIG_PATH` finds the file but
  every `-I` still points at `/usr/include`, so a relocated prefix must be
  written into it or the prefix passed explicitly;
- a dev package may ship only the `libibus-1.0.so` symlink, pointing at a
  `so.5.0.x` it does not contain — relink it to the runtime `so.5`;
- `pkg-config --define-prefix` does not repair that: for
  `usr/lib/<arch>/pkgconfig` it derives `usr/lib`.

The build needs neither `ibus-daemon` (D1 uses the engine directly) nor a
display (D2 uses `GTestDBus`).

## Batch 6 — Rust tool helpers (`hunmin-tools`, issue #408)

The evaluation tools `tools/modes-metrics.py` (sentence replay) and
`tools/measure-hanja-prefix.py` (corpus prefix loop) call a small native helper,
`hunmin-tools`, whose sources live in `tools/native/` (Rust, edition 2021).
Python still owns corpus reading, key-table probing, report assembly,
`--selfcheck` and `--verify`; the helper is built from the same tree by CMake.

- **Requirement:** `cargo` and `rustc` from a stable toolchain (`rustup` default
  toolchain). The tree was built and tested with rustc/cargo 1.100.1 on
  2026-12-19; no nightly features are used. Dependencies are `serde`,
  `serde_json`, `libloading` from crates.io (no vendored crates; `Cargo.lock`
  is committed and CMake builds with `--locked`).
- **Install — Windows:** `winget install Rustlang.Rustup` (or run
  `rustup-init.exe` from <https://rustup.rs>), then make sure
  `%USERPROFILE%\.cargo\bin` is on `PATH` — `rustup` adds it for new shells;
  an existing shell needs `export PATH="$HOME/.cargo/bin:$PATH"`.
- **Install — Linux:** `curl --proto '=https' --tlsv1.2 -sSf https://sh.rustup.rs | sh -s -- -y`
  (preferred: current stable), then `source "$HOME/.cargo/env"`. The distro
  alternative is `sudo apt install rustc cargo`, whose version may lag.
- **Build and navigation:** a normal configure finds `cargo` (also via
  `CARGO_HOME`, `%USERPROFILE%\.cargo\bin`, `$HOME/.cargo/bin`) and the default
  build target produces `<build-dir>/hunmin-tools` (`hunmin-tools.exe` on
  Windows). Pass `--native-tools PATH` (or set `HUNMIN_TOOLS_BIN`) when the
  helper lives elsewhere; the tools also look beside `--sim`. A missing helper
  (and therefore missing `cargo`) makes the two selfchecks exit 77 with a skip
  message naming the binary and `cargo`, never a silent green.
- **CI:** the `linux` job installs stable Rust with
  `dtolnay/rust-toolchain@stable` before configure; jobs that build only a
  named C target do not build the helper.

## LSP — off by default

`opencode` starts without LSP because `opencode.json` deliberately omits the
`lsp` key; `hunmin-lsp` is the one-word switch that adds `.opencode/lsp.json`.
The config file is committed and diffable but inert on its own.

- `clangd` needs the compilation database; `CMakeLists.txt` exports
  `CMAKE_EXPORT_COMPILE_COMMANDS ON`. A server that returns `[]` without a
  database is parsing every translation unit with guessed flags — the
  "measured nothing" failure in `docs/D3-ROOT-CAUSE.md`.
- A zero-diagnostic result is ambiguous until the server has been given a
  deliberate defect and reported it.
- `bash-language-server` is inert without `shellcheck` on `PATH`.

## CI

CI mirrors the lanes locally so no dual-boot is required:

| lane | what it provides |
|---|---|
| `linux` | engine, fcitx5, IBus, cheap tiers; the unit tier excluded (the `android` job runs it) |
| `android` | SDK, both ABI cross-builds, device tiers: engine-on-device, unit and end-to-end |
| `deb` | package build with the suite inside it |
| `mingw` | portable Windows core build |
| `nightly-fuzz` | fuzz tier on a schedule |
| `windows` | disabled by the issue #51 ruling — out of scope for this version |

See `.github/workflows/ci.yml` for the current selection and
`docs/CI-TIMING.md` for the measured budgets; local timing numbers belong in
that measurement document, with their own provenance, not here.

The `linux`, `deb`, and `ibus-jammy-package` jobs install stable Rust
(`dtolnay/rust-toolchain@stable`) so CMake builds the `hunmin-tools` helper for
the two native selfchecks (`modes-metrics-selfcheck`,
`hanja-prefix-selfcheck`); without `cargo` those builds are skipped and the two
tests exit 77 naming the missing helper. The two packaging jobs also export
`RUSTUP_HOME` and `CARGO_HOME` before `dpkg-buildpackage`, because
`debian/rules` runs under fakeroot (euid 0) where rustup would not read the
runner user's default toolchain.

## Windows 0.2 development environment

The 0.2 Windows lane uses VS2022 BuildTools (C++ desktop workload + ATL) with
Windows SDK 10.0.26100 and the native llvm-mingw toolchain for the portable
build. The 0.2 stretch ran on a WSL guest; `tools/build-deb-wsl.sh` and
`docs/release-notes/0.2.0.md` are that historical record. A native checkout
uses the same version pins with no guest layer. Host state (which generator
was configured in a given worktree, which DLL is registered for live TSF) is
not a repository fact; the live-TSF lane is `tools/tsf-sandbox.ps1`.

## Orca GUI

Orca's orchestration procedure is `docs/ORCHESTRATION.md`; this note holds only
the generic rule: detect the environment with `orca agent-context --json`
rather than assuming a terminal, and use `tools/orchestrate.sh` for the
repo's defaults (branch `task/<id>-<slug>`, base `master`, issue number). Work
visible in an Orca window goes through the CLI's terminal/worktree commands;
where Orca runs and whether a shim is installed are host facts.

## Sequencing rule

Install only what the lane being worked on needs, in small batches. A missing
tool must produce a skip naming the tool, never a green report that measured
nothing — this is why the Android unit tier counts skipped tests and the D3
tier refuses an ambiguous zero.
