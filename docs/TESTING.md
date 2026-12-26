# hunmin — Verification & Testing Plan

## Strategy in one paragraph

The engine's *behavior* is data + pure C logic, so it is unit-testable to near-100% on a
plain host. The hard part — an IME only truly lives inside foreign frameworks (fcitx5,
IBus, Android IMMS, Windows TSF) — is handled by making every frontend a *host-integration
adapter* (FE11, `docs/SPEC-FRONTEND.md#§FE11`): it owns platform key/event translation,
host delivery/rendering, host config storage/UI, host capability/permission mapping, and
host-specific presentation, while shared behaviour lives in `libhunmin` or
`frontends/common` with one implementation. Adapter line count is only a review signal,
never a pass/fail line. Tests therefore attack a pyramid: golden engine vectors (A),
ABI/data contracts (B), a **platform-neutral conformance-trace suite** that every adapter
must reproduce (C), then the smallest possible real-framework end-to-end layer per
platform (D/E/F). Any behavior bug must be reproducible at tier A or C; tiers D–F exist
only to catch *adapter* bugs.

Legend: 🤖 fully automated in CI · 🧑 manual (scripted checklist) · 📦 required per-release gate

---

## Test labels — selecting part of the suite

`ctest -L <regex>` selects tests by label, `-LE <regex>` excludes them, and
every test in this repo carries at least one. **Labels are for the local loop,
never for a gate**: `.github/workflows/ci.yml` runs the plain unfiltered
`ctest`, because a filtered run cannot prove what it left out.

**What that costs, measured 2026-10-14 for issue #59: 269 s of the linux job's
8 m 24 s, and 402 s of the deb job's 13 m 30 s.** The per-job figures are in
`docs/CI-TIMING.md`; the short version is that three tests are 252 of the
linux job's 269 test-seconds and 386 of the deb job's 402, so the unfiltered
run and a 1–2 minute job are not currently compatible.

**The deb job is now the one exception, and it says so where it runs.**
`debian/rules`' `override_dh_auto_test` runs `ctest -j4 -LE 'tier-E1'`, because
the .deb does not ship the Android adapter and the adapter's own gate is the
`android` job. That is a filtered run inside a package build, which is exactly
the shape the paragraph above warns about, so the exclusion is written as a
label rather than a name list and the reason is recorded in the recipe's own
comment — the one place a reader of the package build will look. The linux job
still runs the plain unfiltered `ctest`, and the property above is unchanged
there: a label-selected run cannot prove what it left out, which is why the
exception is one recipe with its reason attached rather than a workflow-wide
`-LE`.

### Why labels rather than a `-R` regex over names

Test names are partly machine-generated. The Android tier-C registrations are
named from the corpus filename —
`engine-android-conformance-tests_conformance_android_basic-syllables.trace.in`
— so renaming a case label silently breaks anyone's saved `-R` expression, with
no error anywhere. A label is declared once next to the test that earns it and
does not move when the corpus does.

### The vocabulary

Two **independent** axes. Axis 1 answers "which tier did I touch?"; axis 2
answers "what does this test cost me, and what does it do to my working tree?"

| Label | Meaning |
|---|---|
| `tier-A` | engine unit + golden vectors, host, C |
| `tier-B` | ABI and data contracts (`abi`, `schema-contract`, `krdict-fixture`) |
| `tier-C` | cross-platform adapter conformance + the keycode fixtures |
| `tier-D1` / `tier-D2` / `tier-D3` | the desktop tiers below, on both Linux frontends |
| `tier-E0` | the engine-on-device tier below — the tier-A goldens replayed through libhunmin on the device |
| `tier-E1` | the unit tier below — JVM unit tests over the adapter and the real engine |
| `tier-E2` | the end-to-end tier below — the emulator e2e and Espresso instrumentation suites |
| `tier-E` | the Android toolchain check outside a device tier (`align-16k`) |
| `tier-F1` | the Windows TSF mock/conformance tier (`tsf-mock-*`, `tsf-test`, `tsf-trace-writer`) |
| `tier-G` | process: `docs-lint`, `modes-corpus-selfcheck` |
| `mutation` | the test rewrites repo source and rebuilds, to prove a guard can fail |
| `slow` | measured ≥ 2 s on the host where the label was assigned |
| `guard` | cheap enough to run on **every commit**; orthogonal to the tier axis |

The Bluetooth-keyboard tier and the voice tier are manual Android tiers with no ctest
label (see Tier E below). The label is the command form of the tier name: `ctest -LE tier-E1`
selects the unit tier.

Two membership facts that are not derivable from the tier name:

- **The mutation sandbox inherits the parent's dependency prefixes.**
  `tools/frontend-mutations.py` configures a copy of the tree, so a dependency
  installed outside the system prefix (a source-built fcitx5 under `$HOME` on the WSL
  host) must reach it twice: `CMAKE_PREFIX_PATH` from the parent cache, and a
  `PKG_CONFIG_PATH` derived from it for the build. Both are handled since
  2026-10-25; a build tree that lives OUTSIDE the repo (the WSL layout keeps one
  in `$HOME`) has no parent cache to read, so export both before invoking ctest
  — with neither, the sandbox reports `initial build failed`, which reads as a
  code failure and is not one. The harness now prints the tail of its build log
  so that message names the missing target or header instead of asserting
  itself. It takes its cache from `HUNMIN_MUTATION_CACHE` (the ctest
  registration points at the running build dir); without that, it skips any
  `build*/CMakeCache.txt` whose compilers are not on this host, so a Windows
  build dir beside a Linux one cannot supply `C:/llvm-mingw-*/gcc.exe` to a
  POSIX configure (issue #202).
- **`frontend-mutations` carries both `tier-D1` and `tier-D2`.** It plants each
  mutation and requires something to catch it, and what catches it is
  `ctest -R engine-d1-fcitx5` and `ctest -R engine-d2-ui` (the selections in
  `tools/frontend-mutations.py`). It belongs to both tiers and to
  neither alone, so it says so with two labels rather than being hidden behind
  a synthetic "tier-D-mutations".
- **`tier-C` covers the platform adapters.** 24 X11 source traces are replayed
  by the fcitx5 emitter (`conformance-*`) and the IBus emitter
  (`conformance-ibus-*`), and 17 Android traces are replayed by
  `engine-android-conformance-*`; the win32 dialect is replayed by tier F1
  (`tsf-mock-*`). Narrow to one with `-R conformance-` /
  `-R engine-android-conformance-` / `-L tier-F1`.

`slow` is a measured cut, not a round number: on this host the seven slowest
tests take 2.8–50.3 s and the eighth takes 1.7 s, so any cut in (1.7, 2.8] s
yielded the same partition and the label only had to be re-measured when that
gap closes. **That gap has closed (2026-11-02):** `engine-off-identity` — the
`#179` OFF-identity check over the whole corpus — measures 2.25 s alone and
2.70 s under `-j16`, i.e. inside the old interval, so its label is now assigned
rather than inherited. It carries `slow`, which keeps `tier-A` (and therefore
"I touched the engine") and leaves the cheap inner loop. It is **host-relative**,
and `engine-android-e1` sits at the boundary — 2.8 s against a warm Gradle cache,
15.9 s cold.

Both mutation tests are also `slow` today, so `-LE 'slow|mutation'` currently
selects exactly what `-LE slow` selects. That is a fact about these two tests,
not a redundancy in the scheme; the composition starts to differ the moment a
cheap mutation test exists.

### Selecting

```sh
ctest --test-dir build -N -L tier-D          # list, run nothing
ctest --test-dir build -j16 -L tier-A        # run
ctest --test-dir build -j16 -L 'tier-A|tier-B'   # several -L's are OR'd
ctest --test-dir build -j16 -LE slow         # everything cheap
ctest --test-dir build -j16 -LE mutation     # nothing that rewrites your tree
ctest --test-dir build -j4 -L guard          # the commit-level check (see below)
```

`-L`/`-LE` take a **regex matched unanchored against each label**, which is what
makes the families work: `-L tier-D` selects tier-D1, -D2 and -D3 together, and
`-L tier-E` selects the engine-on-device, unit, end-to-end and `align-16k` checks
(the last carries the label `tier-E`). There is no `tier-D` label of its own, and
that is intentional — one that matched only itself would be a label whose
meaning depends on the regex you typed.

Counts are **configuration-dependent** and so are the numbers below. The
tables that follow are dated historical measurements, not a current total; read
`ctest -N` or `tools/ci-env-snapshot.sh` for the current build. (On 2026-12-19 a
Windows llvm-mingw configure with `ANDROID_HOME` and no fcitx5/IBus/MSVC/trace
build registered 126 tests; the Linux CI run on 2026-11-22 reported 176.) The
2026-10-10 table was measured on the maintainer's host,
`-DCMAKE_BUILD_TYPE=RelWithDebInfo`, one run each, `ctest -j16`:

| configuration | tests |
|---|---|
| default (no Android toolchain in the environment) | 56 |
| `JAVA_HOME` + `ANDROID_HOME` exported — **the row below** | 58 |
| … plus `ANDROID_NDK` and `adb`, which register the engine-on-device and end-to-end tiers | 60 |
| … plus `-DHUNMIN_TRACE_BUILD=ON` (all of the above) | 178 |

This branch adds **one** registration, `engine-android-espresso`
(`tools/android-espresso.sh`), and it appears only where the Android toolchain
is present — measured 0 occurrences in a no-toolchain configure, so it is
inside the `ANDROID_NDK` + `adb` guard with the engine-on-device and end-to-end tiers as intended.

Re-measured 2026-10-13 in a clean `env -i`, master then this branch, `ctest -N`
on a freshly configured tree:

| configuration | master | this branch |
|---|---|---|
| default (no Android toolchain) | 60 | 61 |
| `JAVA_HOME` + `ANDROID_HOME` | 61 | 61 |
| … plus `ANDROID_NDK` and `adb` | 63 | 64 |
| … plus `-DHUNMIN_TRACE_BUILD=ON` | 181 | 182 |

**The first row was re-measured 2026-10-15 (issue #53):** master now
configures 60 tests, this branch 61 — the +1 is `engine-d3-candidate`, the F9
candidate-window tier (see tier-D3-candidate below). Only the default-config
row was re-measured on this host; the three Android/trace rows above are the
2026-10-13 figures and were **not** re-measured here (no Android toolchain in
this environment), so they are carried forward, not re-verified. A later
measurement with the toolchain present should re-check them rather than trust
this line.

**The first two rows are not this change's** — `engine-android-espresso` does
not register there at all, so its only row is the third: +1, and only where the
Android toolchain is present. Rows 1 and 2 carry master's own drift since the
table above was written (+3 each); rows 3 and 4 drifted +1 each on master. The
drift is left un-attributed here rather than claimed either way.

**Re-measured again 2026-10-13, after the registration was actually added.** The
first measurement of this table was taken when the branch had no `add_test` at
all — only `tools/android-espresso.sh` and the CI step — so its branch column read
63/181 one lower than the branch's real count. A table that credits a
registration the tree does not contain is the defect issue #13 records, one
level down from the directory it started as; the numbers above come from
`ctest -N` on a freshly configured tree, `env -i` with only the row's variables.

Per-label, in the 59-test configuration. No test fails in this configuration
in a fresh worktree. The dump-dependent data selfcheck was unregistered
2026-10-17 (maintainer instruction — revisit at its own dev stage), so the
krdict converter's registered guard is `krdict-fixture`
(`tests/fixtures/krdict/`); the dump-dependent full run is the maintainer-only
`tools/selfcheck-krdict.sh`. On the maintainer's primary tree, where the dump
is present, the full check still runs by hand.

| Selection | Tests | Wall clock, `ctest -j16` |
|---|---|---|
| everything, no filter | 57 | 79.25 s |
| `-L tier-A` | 26 | 0.89 s |
| `-L 'tier-A\|tier-B'` | 29 | 0.96 s |
| `-L tier-B` | 3 | 0.77 s |
| `-L tier-C` | 16 | 1.26 s |
| `-L 'tier-D1\|tier-D2' -LE mutation` | 4 | 0.09 s |
| `-L tier-D` | 8 | 49.76 s |
| `-L tier-E1` | 2 | 27.22 s |
| `-L tier-G` | 2 | 3.32 s |
| `-L slow` | 7 | 78.15 s |
| `-L mutation` | 2 | 54.05 s |
| `-LE slow` | 50 | 1.87 s |
| `-LE mutation` | 55 | 52.81 s |

The shape worth knowing: **95% of the serial sum is seven tests** — tier D3 ×3,
the two mutation tiers, `docs-lint` and `engine-android-e1` — and every other
test in the suite costs under 2 s. `-LE slow` is therefore not a marginal
convenience: it turns a 78 s run into a 1.9 s one. `-L tier-D` at 49.8 s is
entirely its three D3 tests; D1 and D2 together are 0.23 s and
`frontend-invariants` 0.03 s, so a change to the fcitx5 adapter that does not
touch the full stack should select `-L 'tier-D1|tier-D2' -LE mutation` (0.09 s),
not `-L tier-D`.

**Re-measured 2026-11-22, with the IBus lanes registered** (`engine-d1-ibus`,
`engine-d1-ibus-judgement`, `engine-d2-ibus-ui`): the selection above is now
**7 tests, 5.7 s** in the 107-test configuration (three consecutive runs:
5.76 / 5.64 / 5.69 s), and `-L tier-D` grows by the same three.

| test | wall, on its own |
|---|---|
| `engine-d1-fcitx5` | 0.15 s |
| `engine-d1-judgement` | 1.11 s |
| `engine-d2-ui` | 0.18 s |
| `engine-d1-ibus` | 0.47 s |
| `engine-d1-ibus-judgement` | 0.92 s |
| `engine-d2-ibus-ui` | **2.82 s** (five runs: 2.81–2.85) |
| `frontend-invariants` | 0.09 s |

The figure this paragraph carried earlier the same day — `6 tests, 1.07 s`, with
the IBus D2 lane at ~0.8 s — **does not reproduce on this tree**. The lane is
2.8 s, and the cost is its bus: one case alone is 115 ms, all eight are 2794 ms,
and the fixture spawns a private `GTestDBus` and tears it down *per case*. A
shared bus would be ~0.3 s for the whole lane, so ~0.8 s is consistent with a
shared-bus number and not with a per-case one here — and the adaptive pump
(`Key()` now waits for the signals a key published, with a 2 s miss ceiling,
instead of a fixed sleep) landed last, after the measurement table was taken.
That is a hypothesis about where the number came from, not a finding about the
fixture, and the cheaper bus is one possible answer.

The conclusion is unaffected: 5.7 s is far under the `slow` cut, and the inner
loop still fits its 30 s budget (`docs/CI-TIMING.md` §5 owns those numbers).
Whether ~0.3 s a case is worth a shared bus is a trade against per-case
isolation, and it is not one this measurement makes.

ctest also prints a **Label Time Summary** at the end of any labelled run, which
is the cheapest way to see where a selection's time went:

```
Label Time Summary:
tier-A    =   1.47 sec*proc (26 tests)
```

### The three levels: commit < PR < nightly == release

The maintainer's ladder, 2026-10-16, with what each rung runs. **Cumulative** —
each level contains the ones below it, which is what makes "nightly == release"
mean something: a release gate that is stricter than what every PR ran has not
been measuring the same thing the PR measured.

| Level | Command | Measured, this host | Contains |
|---|---|---|---|
| **commit** | `ctest --test-dir build -j4 -L guard` | **19.4 s**, 7 tests | 4 guaranteed + 3 conditional — see below |
| **PR** | `ctest --test-dir build -j4 -LE 'tier-E1'` | ~78 s projected for CI; **251 s** local at `-j4` | everything above, plus tiers A–D, the engine-on-device and end-to-end tiers, the mutation self-tests |
| **nightly == release** | `tools/release-gate.sh` | 234 s at `-j4`, 184 tests, 2 declared skips | everything, the unit tier included, plus the artefacts |

**Which event runs which rung is `.github/workflows/ci.yml`'s routing** — that
file states it, this one states what each rung CONTAINS.

**As of 2026-12-04 CI has no commit rung.** The maintainer's instructions of
2026-11-01, verbatim — "now enable mingw test only, and disable all others until
i request." then "let's disable commit test too. only pr-test is enough." — are
why it is absent. **What each rung contains is the routing table at the top of
`.github/workflows/ci.yml`**, one home, cited here rather than copied: `mingw` on
every event; `linux` (this PR rung, `-LE tier-E1`) on a pull request; the
packaging jobs, `windows-tsf`, `nightly-fuzz` and — since 2026-12-04 — the
`android (emulator)` job (the engine-on-device and unit tiers on device plus both end-to-end suites) on the nightly
rung. That last one is issue #368's own lesson: with the job `if: false`, no
trigger reached the only place the device tiers run, so four failing Espresso
assertions sat inside a green CI for two months.

So **this commit level is a LOCAL selection**, not a CI job: `ctest -L guard` is
how a person gates their own commit, and the PR rung contains the same tests
anyway. This paragraph is the dated status and it goes when the jobs come back.

Two properties make the rungs trustworthy rather than aspirational, and both are
the reason the local numbers are quoted next to the CI ones rather than instead
of them (§2 above, and `docs/CI-TIMING.md`):

1. **A level's exclusions are declared, not implied.** `ctest -L` prints what it
   selected and nothing about what it did not, so a green selection is
   indistinguishable on its face from a green full run —
   `wiki/raw/measurements/2026-10-10-d3-case-coverage.md`. `tools/ctest-select.sh`
   closes that for a selection, and `tools/release-gate.sh` closes it for the
   release rung by failing on any skipped test that is not in its exception
   table, **and on a declared exception that stopped skipping** — an exception
   that no longer applies is a stale claim, not a free pass.
2. **The commit rung has to be under a minute**, or it stops being run — and it
   has to survive an **empty cache**, because the repository's Actions caches are
   currently empty (`total_count 0`: no job has executed since 2026-10-13, so
   neither `actions/cache` step ever completed). So the rung is split in two:

   | | tests | cost | if unavailable |
   |---|---|---|---|
   | **guaranteed** | `abi`, `schema-contract`, `docs-lint` (which also runs `wiki-lint` and verifies every mutation anchor), `shell-lint` | **~5 s** | cannot be unavailable — no SDK, no Gradle, no cache |
   | **conditional** | `builds` (engine), `builds-fcitx5-addon`, `builds-android` | **~14 s** warm | **skip, by name, with the cause printed** |

   The conditional legs are not free coverage and must never be read as it. A
   skip is exit 77, which ctest prints by name, and each one says what it did
   *not* check:

   ```
   builds-fcitx5-addon: SKIPPED -- no hunmin_addon target, which means
   Fcitx5Core >= 5.1.7 was not found when this tree was configured
   ```

   That is the shape that makes "the cache will be warm" unnecessary. Since
   issue #322 the addon's floor is 5.1.7, which Ubuntu 24.04 ships, so the
   linux job installs the distro fcitx5 via apt and there is no 197 s source
   build to skip over: the addon leg compiles on the runner's own packages. (A
   host that has neither the distro packages nor a newer fcitx5 still skips this
   leg, and `tools/ci-env-snapshot.sh` records the version that was found.) **A
   green `guard` therefore means "the guaranteed checks passed and the
   conditional ones that could run did"; it never means "the frontends
   compiled".**

   All three behaviours are verified by planting the failure, not by reading the
   green: a compile error in `libhunmin/src/ic.c` turns `builds` red in 0.11 s, a
   script without a shebang turns `shell-lint` red, and a tree configured with
   `-DCMAKE_DISABLE_FIND_PACKAGE_Fcitx5Core=ON` makes `builds-fcitx5-addon`
   **Skipped** with the message above rather than Passed.

**What the commit rung cannot do, stated so nobody assumes it:** with a cold
cache it compiles only `libhunmin` — the fcitx5 addon and the Android frontend
skip by name. It runs no tier tests beyond `abi`/`schema-contract`, and no
linting of C or Kotlin: `shell-lint` covers the shell at `-S error` severity,
and `docs-lint` covers the Python by type-checking `tools/` with pyright (the
(M5-CLOSED row). That check is evaluated on whatever host runs it, and `tools/`
holds Windows host tools: `pyrightconfig.json` pins `pythonPlatform` to `Windows`
so a Linux build resolves `winreg` instead of reporting every attribute of it as
unknown (measured 2026-10-29 on the .deb gate: 21 errors on Linux, all `winreg`
in `tools/tsf-devhost-round.py`; 0 with the setting on either platform).
clang-tidy and clang-format are on the GitHub image and unused;
adding CI gating for them is a separate decision about how much noise this
project is willing to gate on. clang-format itself *is* the tree's formatting
standard since 2026-10-17 (issue #77, option 2) — retuned 2026-10-24 to the
user-requested whole-tree shape: a root `.clang-format` for the C core
(4-space, `ColumnLimit: 150`, reflowed comments, sorted includes) and
per-directory configs for the two C++ frontends (4-space, `public:` flush
with `class` via `AccessModifierOffset: -4`, `ColumnLimit: 150`), plus a
`.clang-format-ignore` for the vendored
and generated trees. The machine-checkable state is `clang-format -n` reporting
no changes on tracked files after a clean application commit; run
`clang-format -i` on the files you touch and let the second pass be idempotent.

**Why the commit rung is cheap is not obvious and is worth stating:** the two
real defects this ladder exists to catch were both *text* drifting from *text*.
A rename in `hunminadapter.cpp` moved a mutation anchor out from under
`frontend-mutations` and no `.deb` could be built (2026-10-16); the same class of
drift had already broken three `ci.yml` comments and two `README.md` paragraphs.
`docs-lint` check 7 verifies every mutation anchor against its source in
milliseconds, which is the guard that ran 26 seconds earlier than the self-test
did and with a build in between.

### Make the selection visible

`ctest -L` prints what it selected and says nothing about what it did not, so a
green selected run is indistinguishable on its face from a green full run. That
is the exact shape of the defect in
`wiki/raw/measurements/2026-10-10-d3-case-coverage.md`, where `engine-d3-x11`
reported `Passed` in 5.01 s having run one of its eight cases and nothing
errored. `tools/ctest-select.sh` is the wrapper that closes it:

```sh
tools/ctest-select.sh -L tier-D      # prints the selection AND the omissions, then runs
tools/ctest-select.sh -n -L tier-D   # print only
```

It names every omitted test before running anything, and it derives the
selected set by asking `ctest -N` for it rather than re-reading the label
vocabulary — a wrapper that selects something other than what it printed is
worse than no wrapper.

### One CMake trap, recorded because it is silent

`LABELS` is a test **property**, not an `add_test()` keyword:

```cmake
add_test(NAME x COMMAND y LABELS tier-A)      # WRONG, and it does not error
set_tests_properties(x PROPERTIES LABELS "tier-A")   # right
```

The first form appends `LABELS` and `tier-A` to the command line as two more
`argv` entries, `ctest -N` still reports the same test count, and configure
still succeeds. It was measured here: the first pass of this change used it for
all 57 registrations and `ctest -N -L tier-A` reported `Total Tests: 0`.

---

## Where a claim is measured — JVM / AVD / device / the person

The evidence source is chosen by **what the claim depends on**, not by how
important the feature feels. The input is the requirement plus the diff — never
an issue's checklist (a checklist can be wrong; this rule decides, and the
checklist is corrected to match it, with the reason recorded).

1. Pull the variables out of the claim.
2. **Can you name a variable the AVD cannot instantiate?**
   - **No** → the AVD (or the JVM) *is* the evaluation. The device round is
     **skipped in this issue**, and the AVD test asserts the claim to the end —
     it is not a smoke test.
   - **Yes, and the AVD approximates it** (density, window insets, rotation, API
     level) → the AVD is an instance of that variable. A device round is added
     only when the claim is about the variable's real distribution.
   - **Yes, and the AVD cannot** (a named OEM/device, a physical keyboard,
     haptics or another sensor, a real third-party app, the person's own
     usage) → the device round is **required**. **Only then** is the AVD stage a
     *reach gate* — "a device evaluation is possible at all" — and it must enter
     through the same path the device round uses, or it proves reach for a
     different path.
3. Record the answer in the issue, one line: `AVD-blind variable: none` or
   `AVD-blind variable: <name>`.

A stage added without a named AVD-blind variable is duplicate cost; a device
round absent while one is named is an unmeasured claim. Neither is decided by
habit: **"both" is not a default.** If step 2 yields "no AVD-blind variable"
but the AVD also cannot assert the claim to the end, the claim itself is
under-specified — that is a requirement question, not a reason to test twice.

**Issue tag.** Every Verification item names its evidence source:
`[ctest]` (host/JVM), `[AVD]`, `[device]`, or `[person]` (the maintainer's own
session). `tools/agent-brief.sh` prints the tags and warns on an untagged item;
this section is what the tag means. A `[device]`/`[person]` item whose only
AVD-blind variable is the person's usage belongs to the release evaluation
(`docs/USABILITY-0.4-PLAN.md` §5), not to a feature issue's acceptance.

## Tier A — Engine unit + golden tests (host, C) 🤖📦

- **Golden transcripts** `tests/golden/<layout>.jsonl` — one file per layout, one case per
  line: `{keys: [{k,mods}], expect: [{commit?, preedit?, candidates?, consumed}]}`.
  Runner: `hunmin-sim --check tests/golden/*.jsonl`; regen for review: `tools/regen-goldens.sh`
  (NEVER blind-accept; diffs reviewed line-by-line). There is no `make retrace` — this repo
  has no Makefile; the script is the command. The whole `ref-*` family is frozen and
  checksum-guarded (ctest `golden-integrity`, below); a `ref-*` regeneration needs a
  `-DHUNMIN_LIBHANGUL_ORACLE=ON` build, which is the on-demand oracle described there.
  Sources: pat.im worked examples (갭/겹, `cq`→ㄱㅅ, `cQ`→ㄳ, 있 repeat, tier samples),
  kime test expectations (transcribed facts, clean-room), one case per line of SPEC-P2.md.
- **Judgement corpus** `tests/golden/judgement-r8.jsonl` — the SPEC-MODES ReqMode8
  formula and the guards around it (both switch directions, both-valid and
  both-invalid, ReqMode9's three-key boundary from each side, ReqMode4's boundary-only
  moment, ReqMode6's digit run, and the OFF identity state). One case per line: the
  input (`layout`, `latin`, `mode`, `autoswitch`, `keys`) plus the engine's own
  answer (`commit`, `judged[]`, `mode_after`, and `step_commits` where delivery
  timing is the point). It is driven through `hunmin_buffered_preedit`, not the
  `hunmin_ic` the corpus above drives, because the judgement lives in the shared
  layer: `hunmin-sim --judge-check tests/golden/judgement-r8.jsonl`, ctest
  `engine-golden-judgement`. Replay one case by hand with
  `hunmin-sim --data libhunmin/data --layout dubeolsik --latin us-qwerty --judge
  --autoswitch 1 --keys 'hello ' --trace`. Regen for review:
  `python3 tools/gen-judgement-golden.py --sim build/hunmin-sim` — the expected
  values are read back from the engine, never typed. **A frontend lane reads the
  same file**: ctest `engine-d1-judgement` (tier D1) replays it through the real
  fcitx5 addon — commits per key and the mode after each word, asserted through
  the corpus's probe — so the frontend is measured against the corpus rather than
  a second copy of the expectations (`docs/DESIGN-FRONTEND.md` Part A §6.2.1).
- **Designed cases** `tests/golden/case-<layout>.jsonl` — the other kind of
  corpus, for a layout whose identity is its key arrangement rather than its
  parity with libhangul. `ref-*.jsonl` catches a data change but cannot say what
  it asserts; a designed case names the feature and pins it. Today:
  `case-sebeolsik-final.jsonl` (ctest `engine-golden-case-sebeolsik-final`, 10
  cases) — three-key syllable assembly, the unshifted number row as jongseong
  jamo, the shifted number row as 된소리/겹받침, literal digits on the shifted
  letter rows, `=` literals, the conjoining filler for a jamo pair with no
  precomposed form, and a symbol as the boundary. It uses the ordinary
  `hunmin-sim --check` schema; regen:
  `python3 tools/gen-case-golden.py --sim build/hunmin-sim`.
- **Regenerating a case golden is two stages, and only the first is checked by
  the generator.** `tools/gen-case-golden.py` writes one `meta.case` header per
  designed case; `tools/merge-golden-cases.py --write` then merges the family
  into the one trace the policy ships (a case boundary is replay state, so the
  merge is the step that decides the committed file). `gen-case-golden.py
  --check` therefore reports a *merged* family as stale by design — it compares
  per-case output against a merged header, and no flag makes those agree. The
  check that guards the committed artefact is the merge's own: it refuses to
  write unless `hunmin-sim --check` replays the merged result identically. Read
  a `--check` failure as "the generator's cases moved"; re-run the generator,
  re-merge, and review the diff.
- **Case boundaries are state, so merging is not free.** Tier A replays each
  `{"meta": {"case": ...}}` case from a clean engine, and the split is only a
  label when the cases would also replay identically **as one stream**. Measure
  that with `python3 tools/golden-case-merge-check.py` (it concatenates each
  golden's cases, replays the result with `hunmin-sim --check`, and reports the
  first divergence). Measured 2026-11-03: of the corpus's nine families only
  `p2-2-2-tiers` qualified and was merged into one 25-event case; every other
  family's cases end with a syllable in flight, and `p2-2-4-3-caps` /
  `p2-2-6-flags*` carry different `caps`/flag options per case, which one case
  cannot express at all. `patim-sin3-p2-basic` is the counter-example that
  sharpens the rule: **none** of its 37 cases ends mid-composition, yet the
  merged stream diverges (a repeated key doubles the consonant across a
  boundary), so "the buffer is empty" is necessary and not sufficient — replay
  the merged stream, never reason about the endings. The goldens that do merge
  (`case-sebeolsik-final`, `ref-colemak`, `ref-dvorak`, `words-sin3-p2` today)
  are outside the shared corpus and gain nothing: their labels are feature
  names, and each is already a single ctest.
- **Property fuzz** (`-fsanitize=fuzzer,address,undefined`, corpus = jamo key streams):
  invariants only — every committed string is valid UTF-8 and re-decomposes to
  current-buffer jamo, and `hunmin_text_precompose()` produces NFC-valid modern
  syllables from it (issue #239); `press` never leaks (LSan); state always
  resettable; preedit length bounded.
- **Differential fuzz vs libhangul** (system `.so`, dlopen harness): random streams on the
  *shared* layouts (2/2y/32/39/3f/3s/3y/ro/ahn) must produce the same commit +
  preedit after normalising both to the engine's conjoining-jamo form (issue
  #239; `ref-*` corpora are stored in that form). This is the compatibility
  guarantee for "others" adopting hunmin.
  **It is an on-demand check, not part of the default suite** (issue #335): ctest
  `goldens-reproducible` and `parity-sweep` register only under
  `-DHUNMIN_LIBHANGUL_ORACLE=ON`, so a checkout with no libhangul still configures,
  builds and tests, and neither entry silently disappears from a run that never had it.
  Run it with `tools/oracle-check.sh <prefix-or-build-dir>` (a libhangul install prefix
  such as `/usr`, an in-tree libhangul build directory, or the `libhangul.pc` itself).
  The script configures `build-oracle` with the option, prints the oracle version and
  its upstream tag, runs both entries, and writes `tests/golden/oracle-check.json`
  (date, version, tag, result). That file is a **run report, not a source artefact**:
  `.gitignore` excludes it, `HUNMIN_ORACLE_REPORT` moves it, and nothing reads it back.
  **It never rewrites `tests/golden/*.jsonl`:** a
  difference is the maintainer's decision, and the script exits nonzero and stops.
  **Cadence:** at a release/milestone boundary, and on any change that touches the
  composition path — `libhunmin/src/tables.c`, `expr.c`, `ic.c` or
  `libhunmin/data/layouts/`. Between those runs the libhangul-derived `ref-*` corpora
  are frozen and guarded by ctest `golden-integrity` (below).
  **A residual limitation, stated rather than hidden:** libhangul is no longer a build
  dependency, but a host that still has the development package installed cannot prove
  the default build works without it — `dpkg-checkbuilddeps` stops asking for it (it is
  not in `debian/control`) while the package's presence still satisfies a pkg-config
  probe that no longer runs. The stand-in until a clean host runs the suite is a
  configure with `PKG_CONFIG_LIBDIR=/nonexistent` (no `.pc` at all, so no libhangul and
  no oracle entries), which is what the removal was measured against.
- **OFF identity** (ctest `engine-off-identity`, `tools/off-identity-check.py`):
  replays every golden and x11 trace through the shared layer with `autoswitch`
  written 0 and read back. The engine `--check` corpus and the per-syllable
  policy remain the byte-for-byte oracle where no delivered-prefix checkpoint
  is involved; for the word-commit layer after a FE18 BackSpace compose, and for
  the per-syllable layer after a BackSpace over a syllable delivery checkpoint
  (2026-12-26 FE18/#509 ruling; e.g. the per-syllable BackSpace walk after the
  `rkrk` delivery checkpoint in `tests/golden/case-dubeolsik.jsonl`), the oracle
  is the same layer with the autoswitch feature absent (no second language, no
  English data). Through the case's first BackSpace the boundary layer is also
  compared with the engine; the per-syllable layer is compared with the engine
  before the delivery-checkpoint BackSpace, including non-checkpoint BackSpace
  cases. The comparison and its ruling live in `docs/SPEC-MODES.md#§ReqMode14`.
- **Golden integrity** (ctest `golden-integrity`, tier A, every configure):
  `tests/golden/SHA256SUMS` holds the sha256 of every `ref-*.jsonl`, and
  `tools/golden-checksums.py --check` fails on an edited transcript, a missing one,
  or a `ref-*` corpus that is not listed. It is the half of `goldens-reproducible`
  that needs no oracle: catching an accidental edit of a committed reference golden.
  `case-*`, `words-*`, `cultural-*` and `coverage-*` are deliberately excluded — they
  are regenerated from the engine by design. After a reviewed golden change,
  `tools/golden-checksums.py --write` rewrites the list and the diff is the review.
  **Two listed files are not oracle transcripts:** `ref-dvorak.jsonl` and
  `ref-colemak.jsonl` are hunmin-sim Latin-layout output (the English-mode layouts added
  for `docs/SPEC-MODES.md` §ReqMode2), because libhangul's keyboard set — frozen at
  0.2.0 — has no dvorak or colemak id, so neither `tools/regen-goldens.sh` nor
  `tools/parity-sweep.sh` can sweep them. They are pinned for the same reason as the
  rest, an accidental edit is still a bug, and the manifest's own comment header says so.

## Tier B — ABI & data contracts 🤖

- **ABI guard**: `libhunmin/tests/abi/symbols.txt` vs `nm --defined-only -g libhunmin.so`
  (the path is under `libhunmin/`, not `tests/`); any removal/rename fails CI. The policy
  and the exact re-emit command live in `AGENTS.md` §Hard rules and in
  `libhunmin/include/hunmin.h` — not twice here — and the failing `abi` test prints the
  command, so CI hands it to whoever broke it.
  Header compiles as C99/C11/C++17 `-Werror` on gcc/clang/**MSVC/MinGW/NDK-clang** matrix
  (portability is a tested claim, not a hope).
  ⚠️ Partly aspirational: CI builds the core on linux-gcc and mingw, and there is no
  C99/C11/C++17 `-Werror` header compile. The toolchains do get real coverage; the
  language-standard matrix is not tested. *(Corrected 2026-10-09: this used to also claim
  "no NDK-clang job at all" on the evidence of `grep -c android .github/workflows/ci.yml`
  = 0. That grep is 19, and the `android` job installs NDK 27.3.13750724 and cross-compiles
  the core with its clang — so the NDK half of the claim was already false.)*
  *(Corrected again 2026-10-13: the MSVC half is now false too — the `windows` job is
  disabled per issue #51, so no job compiles the core with `cl`. The bold "MSVC" in the
  claim above still stands as the intent, not as coverage.)*
- **`hunmin-doctor`** (data-file gate for external contributors): JSON-schema validation +
  semantic lints — duplicate triggers, unreachable modifier combos, symbol-tier key
  collisions, rule tables referencing unknown jamo ids, hanja rules dangling. Nonzero exit
  with actionable messages; run in CI on every `data/` PR.
  ⚠️ Two corrections. "hanja rules dangling" is **not implemented** — `tools/doctor.py`
  globs `compose/` and `layouts/` only, so the three hanja directories are unlinted and a
  data PR touching them is not actually gated. And "every `data/` PR" is narrower than it
  sounds: nothing validates the hanja files' *shape* (a hand-edited `krdict.json` with a
  typo'd key passes today). Their schemas are recorded in SPEC-SCHEMA.md but have no
  validator yet.
- **Schema versioning**: loader rejects newer `schemaVersion` with a clear error (forward
  compat of third-party data).

## Tier C — Cross-platform adapter conformance (the linchpin) 🤖📦

Problem: each platform encodes keys differently (X keysyms vs Android KeyEvents vs Windows
VK codes) and presents text buffers differently. Solution:

1. **`docs/trace-spec.md`**: a normalized interaction format —
   `in: <platform-event>  out: [commit "…", preedit "…" @sel, candidates […], consumed|pass]`.
2. Every frontend builds with `HUNMIN_TRACE=1` → emits this trace for a given input stream.
3. Shared corpus `tests/conformance/*.trace.{in,gold}` — same sequences as Tier A but with
   *platform-native* events. **Gate:** all frontends must diff-clean against the corpus.
   A new platform (e.g. Windows TIP) is "engine-correct" iff it passes C + its own Tier F.
4. **Keycode-map fixture tests**: per platform, a generated table test (headers as source
   of truth: XKB keysyms / `android.view.KeyEvent` / Win `winuser.h`) asserting
   (platform event, mods) → hunmin key id for *every key the layouts use*, both shift and
   alt, plus CapsLock interaction. These tables are where adapters actually break.

⚠️ **Historical status (2026-10-03): at that date steps 1 and 3 existed for
fcitx5/X11 while 2 and 4 did not; the rest of this section records what was
added after — step 2 (`-DHUNMIN_TRACE=ON`) and step 4 (`keymap-fixture`) are
implemented now.**

Implemented: `docs/trace-spec.md` (the format, with its invariants); the corpus under
`tests/conformance/<platform>/`, **generated** from tier A goldens by
`tools/gen-conformance.py` so the two tiers cannot drift; `tools/trace-check.py`, which
replays a trace through a real adapter and diffs it, exit 1 on mismatch and 77 to skip;
and `frontends/fcitx5/test/trace-emit.cpp`, which does that for fcitx5/X11.

**24 traces, 694 events**`conformance-*` (`-DHUNMIN_TRACE_BUILD=ON`), plus `conformance-coverage`, which asserts
that every tier-A case of every family the corpus replays has a trace and that every
trace belongs to a recorded family (`tools/conformance-coverage.py`). Eight of the
twenty-four are the per-layout word probes of issue #186 (`words-<layout>`, one case
each), which is also what closes that issue's coverage hole: every shipped layout now
appears on some platform, and `docs/DESIGN-FRONTEND.md` Part A §6.3 records which.

**One coverage golden per layout, since 2026-11-04.** `coverage-<layout>.jsonl`
(`engine-golden-coverage-<layout>`) asserts the slots a layout admits, not a word:
`cho/ㄲ` → `까`, `jung/ㅘ` → `와`, `jong/ㄳ` → `앍`, so the diff reads as a letter
rather than a keystroke. The instrument is `tools/type-hunminjeong.py`'s
`probe_slots()`; `tools/gen-coverage-golden.py` imports it and **refuses to write**
a golden whose admitted count is below `--require-modern`, because a file with ten
of sixty-seven slots would look like coverage and be one. The admitted and
`not_reached` counts live in each golden's own `meta` — deliberately not repeated
here, so they cannot drift from the data.

Four instrument defects were found by the numbers themselves, and each is recorded
in the generator's comments: a batched answer read against the wrong probe, a
two-key 초성 truncated to its first key (ㅉ is ㅈ twice), the literal `\` key
dropped from the alphabet (세벌식 no-shift's ㅋ), and a hand-written compose pair
preferred over the layout's measured one (ᄍ = ᄌ+ㅅ against 3-2's ᄌ+ᄌ). What
remains `not_reached` in the 옛한글 and roman-letter layouts is a measurement of
those layouts, not a gap this corpus hides.

**One trace per family, since 2026-11-03.** A case boundary in tier A is state, so a
merge is only free when the cases also replay identically as ONE stream — measured, not
assumed (`tools/golden-case-merge-check.py`): `patim-sin3-p2-basic` ends all 37 cases
with an empty buffer and still diverges when concatenated, because a repeated key doubles
the consonant across the boundary. A **space** is the boundary that works: the engine
declines it, so it finalises the syllable in flight and the next case starts clean, and
its own expectation is mechanical rather than engine-read (the syllable in preedit is
committed, the buffer empties). `tools/merge-golden-cases.py` applies that, one merged
case per distinct engine-option set, and refuses to write unless `hunmin-sim --check`
replays the result identically — which it does for every golden in the corpus. The corpus
went 102 traces to 13, 263 events to 589 (24 / 685 with issue #186's eight one-word
probes, the `shift-field` schema fixture and issue #229's two digit-row families below): one merged trace per family, plus all ten of
세벌식 최종's designed cases under the word-buffered model (issue #220 took two of them
for its boundary assertion; the other eight had no tier-C trace at all, which is why that
layout's identity — three-key assembly, the number row as jongseong, 겹받침 on shifted
keys — was asserted only at tier A). Those ten were then merged into ONE file on
2026-11-03, the same day they arrived, because the policy is one trace per family: the
nine interior boundaries are the merge's declined spaces, not labels, so the merge kept
them rather than erasing them.
The same day, 두벌식 and 신세벌식 P2 got designed families of the same shape
(`tests/golden/case-dubeolsik.jsonl`, `case-sin3-p2.jsonl`, merged to one trace each —
twelve cases since #229 added the digit row, thirteen in 두벌식 since FE18 added the
BackSpace walk): one jamo per key with Shift-is-된소리 and a number row the layout does **not**
map for 두벌식, and for P2 the 갈마들이 pairs, 종성 on its own letter key, the 2024 받침
rule and a number row spent on literal digits. Those five designed families are
**projection corpora** (`meta.assert = "projection"`, `docs/SPEC-SCHEMA.md`): tier A
asserts `visible` per key and the traces' per-key split is generated from the engine,
byte-identically to what the corpora carried before (measured 2026-11-27).
Both families' `.in` equals their `.gold`
event by event: they replay under tier A's own policy, because what they add is the
layout's key table and its declined characters, not a delivery model — that is the
`sebeolsik-final` family's job and doing both here would blur them.
`p2-2-2-tiers` was merged the same day without a boundary because its cases already ended
with an empty buffer; `manual-sin3-p2-yet` is the corpus's one exception and keeps two
cases, because one of its cases runs with `caps` on and one engine state cannot be two.
The `sebeolsik-final` family trace declares the shipped word-buffered model via
`meta.delivery` (its `total` is the concatenation of the designed cases' text, eleven of
them since #229), which is the
other answer to the same question and the reason that family's `.in` differs from its
`.gold` below.

**A `.in` and its `.gold` legitimately differ on a `delivery` trace.** Those traces keep
tier A's per-key commit and state the cumulative total instead
(`docs/trace-spec.md` "Word-buffered adapters"); the runner compares the `.gold` against
the model *projected from* the `.in`, so a diff between the two files is the model working,
not drift. Every other trace in the corpus keeps `.in` identical to `.gold` event by event,
and `tools/trace-check.py` is the check in both cases — a textual `diff` is only a review
aid on the first kind.

**What that costs:** failure attribution. A red test now names an event index inside one
family trace instead of a case label (which for these families repeated the expected
text — `가`, `나` — that the event carries anyway). **What it buys, besides 92 fewer
files:** those space boundaries are *declined keys*, so the x11 corpus now observes the
pass-through half of `DESIGN-FRONTEND.md` Part B invariant 3 — 0 events to 92 when the merge
landed, 193 now that the 두벌식 family adds declined characters and every designed family
ends with a BackSpace into an empty buffer (#229) — which is the gap
`tools/tier-c-wiring-coverage.py` was written to expose.

Earlier history, kept because it explains the `commit_mode` field: the corpus was reduced
2026-10-25 for word buffering (#74) from 118 files to 87, dropping 22 per-case traces and
the nine `ref-*` corpora (libhangul parity, 401 events each). The 22 came back on
2026-11-03 (issue #187), not by re-emitting them under the buffered policy but by saying
which policy each case needs: tier A records commit **per event**, so a case whose golden
commits mid-stream is observable only under `HUNMIN_COMMIT_PER_SYLLABLE`, and the
generator derives that from the golden into the trace's `commit_mode`
(`docs/trace-spec.md` "meta"). libhangul parity is still asserted at tier A (engine
boundary) only, until the `ref-*` traces are regenerated against the buffered adapter —
and since issue #335 that tier-A assertion is an on-demand run (`tools/oracle-check.sh`),
not a default ctest entry.

The trace format now answers the delivery question two ways, and a trace carries at most
one: `meta.delivery` (issue #220) names the **shipped** word-buffered model and compares
cumulative delivered text, while `meta.commit_mode` (issue #187, below) switches the
adapter to **per-syllable** delivery so tier A applies verbatim. `docs/trace-spec.md`
"`meta`" carries the rule; `tools/gen-conformance.py` writes one or the other.

**A boundary is now crossed (2026-11-03, issue #220).** Until then no x11 trace
contained a boundary key, so the frontend lane asserted composing text only: an adapter
that dropped or duplicated the commit at a word end kept tier C green. The
`case-sebeolsik-final` trace ends each of its ten designed cases on a space, so its `.gold`
carries a non-empty `commit` — the whole eojeol the client receives. It also reintroduces
the multi-syllable model the 2026-10-25 reduction had to
drop, as data rather than as a drop: `tools/gen-conformance.py --delivery word-buffered`
writes `meta.delivery = {"model": "word-buffered", "total": <text>}` and
`tools/trace-check.py` compares three things a per-key model cannot (the cumulative text
the `.in` implies, the `.gold` projected through the adapter's word policy, and the
runner's own sum) — see `docs/trace-spec.md` "Word-buffered adapters". Word-buffered
per-key expectations are still not taken from tier A verbatim, by design: the engine's
mid-word commit is not what the client sees.

Three properties the generator had to get right, each found by making the gate
adversarial rather than by reading the code:

- A golden's `{"meta": {"case": ...}}` lines are **independent** cases, each replayed
  from a clean engine; concatenating them leaks composition across case boundaries. One
  trace file per case, with a stable ASCII `case_index`/`case_id` in the filename —
  case labels are Hangul and may contain `;`, neither usable in a CMake test name.
- `consumed` **cannot be derived from tier A** (which records only commit and preedit) and
  was guessed wrong twice. It is now derived: a character is consumed iff the *layout's
  key table* maps it after shift normalisation, and backspace iff the previous line's
  preedit was non-empty.
- The runner compares `.in` against `.gold` **before** comparing the adapter's output.
  Without that, a wrong expectation in the `.in` is asserted against a different authority
  than the preedit beside it and passes silently.

Step 2 is `-DHUNMIN_TRACE=ON` (not a `HUNMIN_TRACE=1` *environment* variable): the sink
lives in the shipped addon, `#ifdef`'d out otherwise, writing JSONL to `HUNMIN_TRACE_OUT`
or stderr. It belongs in the shipped library rather than only in the test harness because
D1/D2/Tier C already `dlopen` the installed `libhunmin.so` — the traced binary is the
shipped one. Ctest `trace-optout` asserts the packaged build contains neither the env-var
name nor the write literal, so "compiled out" is checked rather than asserted.

Step 4 is ctest `keymap-fixture`: every key a layout can use (47 across 12 layouts) must
have an encoding on each platform, checked against **the platform's own header**
(`/usr/include/xkbcommon/xkbcommon-keysyms.h`, 2,630 defines parsed) rather than against a
table that would merely restate the code under test. It asserts the printable range really
is ASCII-keysym, that named values match, and that anything unreachable on Android is
declared. Two corrections, measured 2026-10-31: **`F9` is not an unreachable key** —
`KeyEvent.KEYCODE_F9` is 139, and the fixture had been asserting the opposite against its
own table, so `ANDROID_UNREACHABLE` is now empty and the declaration is verified against
`android.jar` (planting F9 there now fails). And the authority may be either header —
`xkbcommon-keysyms.h` (`XKB_KEY_*`) or `X11/keysymdef.h` (`XK_*`); the parser only accepted
the first, which left a host without libxkbcommon-dev at "0 defines". That is the same fact
that forces the F9 *flow* into the adapter everywhere, but it is not a keycode fact.
CapsLock and modifiers are now covered deliberately rather than incidentally.

The two tiers are not equal in strength, and the difference is measurable. The fixture
proves every key has a correct native **encoding**; the corpus proves the adapter applies
it — but only for the keys it presses and only for the answers it carries. See "What the
corpus covers of the adapter" below for that number; the x11 dialect presses 38 of
sin3-p2's 47 keys and takes the decline path on the space boundary, on characters a
layout does not map, and on a BackSpace into an empty buffer.

### What the corpus covers of the adapter (the metric)

Tier C's claim is per event — "the adapter mapped this native key and applied the answer" —
so the tier's strength is measured in events through the adapter, never in trace count.
`python3 tools/tier-c-wiring-coverage.py` reports it per dialect and layout; it is a
report, not a gate, because a gap is a statement about the corpus and widening it is a
decision.

- **keys** — distinct layout keys pressed / keys the layout maps. This is where a mapping
  bug lives: an unpressed key is an unproven mapping.
- **consumed vs passed** — the adapter's two outcomes. `passed` is the half of
  `docs/DESIGN-FRONTEND.md` Part B invariant 3 that decides what the *client* receives; a corpus
  with `passed = 0` never observes it.
- **mods** — events carrying CapsLock or Shift state (`docs/trace-spec.md` "`in`").
- **commit policy** — events per `meta.commit_mode`; the same case replayed once is one
  policy, and the text arrives at a different point under the other.
- **families** — which tier-A goldens the dialect replays at all.

Measured 2026-12-19 (`tier-c-wiring-coverage.py`, this host; the Android
figures now include the AOSP keycode/mod encoding and the adapter path):

| dialect | events | consumed | passed | layout keys pressed |
|---|---|---|---|---|
| x11 | 694 | 498 | 196 | 38/47 (sin3-p2), 28/47 (yet), 24/47 (basic), 22/47 (sebeolsik-final), 15/26 (dubeolsik); 2/47-2/26 for the eight one-word probes |
| win32 | 797 | 507 | 290 | 26/26 (dubeolsik), 27/47 (sin3-p2), 13/47 (basic), 17/47 (yet) |
| android | 1947 | 1686 | 261 | 47/47 (colemak, dvorak, us-qwerty), 38/47 (sin3-p2), 24/26 (dubeolsik), 14/47 (basic) |

Three gaps that follow, none of them a defect in a frontend:

1. **x11 declines three kinds of key: space, what a layout does not map, and a BackSpace
   into an empty buffer.** 193 of its passed events are the merge's case-boundary spaces,
   the digits, shifted digits and `.` the 두벌식 family presses (that layout maps 26
   letters and nothing else), and one BackSpace per layout that finds the buffer empty.
   The pass-through half of `docs/DESIGN-FRONTEND.md` Part B invariant 3 is therefore observed
   for a character, for whitespace, and for the deletion key that has nothing to delete.
   Still unobserved on x11: a key the platform maps to nothing at all (an arrow, Return,
   Tab), which the shared layer answers with `HUNMIN_KEY_BOUNDARY_PASS` from `base == 0`
   rather than from the layout table. Tier A has no encoding for such a key — it feeds the
   engine a character — so a generated trace cannot assert one; that row is
   `TIER-C-WIRING-ARROW` in `docs/REMAINING-WORK.md`. android now carries 183 passed
   events (punctuation and spaces of the cultural texts, plus the Shift+arrow selection
   trace), win32 198 (the dubeolsik prose trace, which also carries arrows and unmapped
   keys).
2. **The digit row is pressed in full, on every x11 layout.** `0`-`9` enter x11 events
   through the digit-row case each designed family now carries: 두벌식 declines all ten,
   P2's three layouts deliver them as text (`commit: "<the digit>"`, `consumed: true` — the
   engine's answer, not the client's echo), and 세벌식 최종 turns them into jongseong jamo
   that the closing space delivers. This is the row whose rules differ most between
   layouts and modes (ReqMode6's digit run, the unshifted row as jongseong on 세벌식), and before
   2026-11-03 `4`-`9` appeared in no x11 event in any layout. Most punctuation
   (`, - = [ \ ]`, and the backtick) is still unpressed; that is what the same sweep
   would widen next.
3. **The dialects do not replay the same corpus.** All 15 shipped layouts now appear in
   some conformance trace, but the FAMILY sets differ: x11 replays 22 layout families plus
   the `shift-field` schema fixture, android 14, win32 8 (`p2-2-2-tiers` absent). x11 and
   android share `p2-2-1-basic` and the eight one-word probes, which is what
   "fcitx5 and Android agree" is measured on; the designed families, the cultural texts
   and the P2 gate corpora are replayed on one dialect each.

The Android dialect carries AOSP `KEYCODE_*` values plus `mods` bits
(`0x01` = `META_SHIFT_ON`, `0x00100000` = `META_CAPS_LOCK_ON`); the generator's
table is checked against android.jar by ctest `keymap-fixture`. The plain-Java
runner (`tools/android-trace-emit/org/hunmin/ime/TraceEmit.java`, issue #410)
drives the shared buffered layer with the same AOSP keycode -> US-QWERTY base,
caps option and modifier-chord classification `HunminAdapter.onKey` uses, so the
corpus exercises that keycode/`metaState` path rather than only the raw JNI
`nativeProcess` call. It does not instantiate the Kotlin adapter; the adapter's
own unit coverage stays tier E1. All Android traces name `commit_mode: syllable`
so tier A's per-key expectations are observed at the recorded delivery points.

**Equivalence extension (2026-10-24, requirement).** The rule in
`docs/DESIGN-FRONTEND.md` Part A makes this tier the cross-frontend authority:
the same key sequence must produce the same commit, preedit, and consumed
decision in fcitx5, Android, and TSF, and TSF's interim and native delivery
modes must agree. The corpus must be replayed in both buffered and syllable
commit modes; commit boundaries are not part of the expectation. The existing
Windows emitter (`frontends/tsf/test/trace-emit.cpp`, tier F1) already replays
the win32 dialect through the mock; it must run once per delivery mode, and
the expectations must not be duplicated per frontend.

The Android corpus **runs** (corrected 2026-11-03; the paragraph here said it had "one
`.trace.in` and no `.gold`", which the tree stopped matching). `tests/conformance/android/`
holds 17 trace/`.gold` pairs: `basic-syllables` from one tier-A golden
(`p2-2-1-basic.jsonl`, layout `sin3-p2-basic`), the eight word probes, seven cultural
text traces, and the designed `shift-arrow-selection`. `tools/android-trace-emit.sh`
is the runner: it compiles the plain Java emitter with javac and replays each trace
through the shared buffered layer with the adapter-equivalent keycode/mods mapping
(no emulator, no Gradle, `java` per trace), validates the observed
commit/preedit/consumed against the `.in`, and emits it for `trace-check.py` to
diff. All 17 register as `engine-android-conformance-*` and pass here; where there
is no JDK or host JNI shim the runner exits 77 and the tests skip, which is what the
earlier note was reading.

**The two dialects still replay different corpora, and that is the remaining gap.**
Android replays `p2-2-1-basic`, the eight per-layout word probes and the cultural texts
(14 layout families); x11 replays 22 plus the `shift-field` fixture. The families they
SHARE are `p2-2-1-basic` and the word probes, so "fcitx5 and Android agree" is measured
for basic syllable composition and one-syllable layout wiring, not for the designed
families or the P2 gate corpora — which is the shape PLAN.md gates P5 on. Which layouts
each platform covers, and why the Latin ones are measured by a text rather than a word,
is `docs/DESIGN-FRONTEND.md` Part A §6.3 — it is not restated here.

## Tier D — Desktop integration: real fcitx5 🤖 (Linux CI)

Four layers, cheap→real:

- **D1 in-process addon test** (ctest): link the addon sources into a test binary,
  instantiate `fcitx::Instance` headless + `InputContext` directly, inject `KeyEvent`s,
  assert entry commit/preedit strings. Pattern exists in fcitx5's own `test/` suite
  (`testinstance.cpp`, `eventlooptests.*`, `xvfb_wrapper.sh` in the local 5.1.19 tree).
  Covers: key routing, config keys, layout switching, hanja mode toggles, focus events.
- **D2 fake-UI capture**: preedit + candidate *content* asserted in-process, no pixels.
  ⚠️ Correction (2026-10-02): this tier previously cited
  `fcitx5-5.1.19/test/testuserinterfacemanager.cpp` as the UI fake. It is not one — that
  file only tests `UserInterfaceManager` action registration. fcitx5 5.1.19 ships no
  assert-capable UI fake; `testing/testui/` prints status area and input panel to stdout,
  which cannot be asserted against.
  What is actually available: `InputPanel::candidateList()` / `setCandidateList()`
  (`src/lib/fcitx/inputpanel.h:67-68`) and `setClientPreedit()` / `setPreedit()`. A D2 test
  is a D1-style headless `Instance` that reads those accessors after `updateUI()` and
  asserts texts and ordering. Note `UserInterface::update()` is only ever called with
  `InputPanel` or `StatusArea` (`userinterface.h:21-31`) — there is no candidate-specific
  UI hook, so candidates must be read off the `InputPanel`, not from UI callbacks.
  Implemented 2026-10-02 as ctest `engine-d2-ui`
  (`frontends/fcitx5/test/testhunminui.cpp`), preedit-only as predicted above.
  It asserts: per-keystroke preedit text, clearing on flush and on a rejected
  key, both capability branches (`setPreedit` vs `setClientPreedit`) and that
  only one of them is written, and cursor placement. Expectations are
  `hunmin-sim --trace` for sin3-p2, so tier A remains the authority.
  Mutation-verified: dropping `setPreedit`, dropping `setClientPreedit`,
  dropping `setCursor`, or dropping `inputPanel().reset()` each makes it fail
  while D1 still passes — see `tools/frontend-mutations.py`.
  ✅ Candidate assertions added 2026-10-03 when P3 landed. `testhunminui.cpp:168-200`
  opens the Hanja window with F9 over a candidate preedit, then asserts the list is
  non-null and non-empty, that `candidate(0).comment()` is the `hanja` kind label, and
  that `candidate(0).text()` is U+4B0C — the single candidate for 푸 in `hanja.json`.
  *(This line used to read "Candidate assertions remain impossible until P3 adds
  candidates." It was true when written and is now false; the prediction was correct and
  the prediction was kept as though it were the present tense.)*

### The IBus frontend's D1/D2 (0.4 `TRACK-linux-standalone-ime`, issue #288)

The second Linux frontend repeats the same two tiers over a different host
interface, and the split is what makes them cheap:

- **D1 — the key path with no IBus in it** (ctest `engine-d1-ibus`,
  `frontends/ibus/test/test_state.cpp`). `frontends/ibus/src/hunmin_state.c`
  includes no IBus header. It owns the shared `hunmin_buffered_preedit` layer and
  calls a `hunmin_state_sink` when a word is delivered, the preedit changes, or
  the candidate list opens. The lane supplies a recording sink and drives keys
  directly, so it asserts the frontend's behaviour — boundary delivery,
  backspace, the language key, the autoswitch half of ReqMode8, the Hanja list,
  focus flush — with no bus, no daemon and no display. This is the tier a
  frontend defect should fail first.
- **D2 — what the host's UI is told** (ctest `engine-d2-ibus-ui`,
  `frontends/ibus/test/test_engine_ui.cpp`). It builds the real
  `HunminIbusEngine` (a `IBusEngine` subclass) on a **private session bus**
  (`GTestDBus`) and reads the D-Bus signals a panel would receive —
  `CommitText`, `UpdatePreeditText`, `UpdateLookupTable`,
  `Show/HideLookupTable` — deserialized with libibus's own
  `ibus_serializable_deserialize_object()`, not re-parsed from our own shape.
  It asserts the preedit text **and that its cursor is a character index**
  (`ㄱ` is one character, three bytes — a byte count puts the caret in the wrong
  cell), the clear on a boundary commit, the lookup table's page size and
  candidates, Return committing the highlighted one, and — the half a
  commit-only lane never sees — that a declined key returns `FALSE` so the
  client receives it. The key translation itself (`hunmin_ibus_translate_key`)
  is asserted here: Caps Lock lowercases without setting the row shift bit,
  Shift+letter does the opposite, backspace travels as `0x08`.
- **libibus floor.** The component builds against **1.5.26**, Ubuntu 22.04's own
  package (the release that ships this engine), and against 26.04's 1.5.34. The
  two header sets were diffed: only `ibus_engine_send_message` and
  `ibus_bus_set_global_shortcut_keys_async` differ, and neither is used.
- **D3 — real daemon + real client (ctest `engine-d3-ibus`, issue #292).** The
  same `tests/e2e/run-d3.sh` runner as the fcitx5 D3, selected by
  `HUNMIN_D3_HOST=ibus`: a real `ibus-daemon` loads the build-tree engine from a
  staged component XML (its `<exec>` rewritten to `$<TARGET_FILE:hunmin-ibus>`),
  a GTK 3 client loads `im-ibus.so`, and `xtest-type.py` injects the case keys.
  The runner's case loop, private bus, X servers and harness are shared with the
  fcitx5 path; only daemon startup and the readiness gate differ. The engine is
  spawned lazily on the first input context, so the gate waits for the engine
  process before injecting (otherwise the first case of every layout group is
  lost). Expectations still come from `hunmin-sim --trace`, with `--layer word`:
  this frontend drives `hunmin_buffered_preedit` at the commit-at-boundary
  policy, so the word-buffered stream is its oracle (`docs/OPTIONS-MEASURED.md`
  §PLT-8), not a hand-written expectation. The runner refuses a case whose GTK
  module is not `im-ibus.so`, so a green run cannot be GTK's fallback.
  ⚠️ **Two ibus-host-only defects made every one of these lanes red on the 22.04
  runner, and neither could be seen on a fcitx5 host** (measured 2026-11-22,
  issue #325, dispatch run 45026960367 / job 137221976486; both fixed, both
  pinned by ctest `d3-expectation`, which needs no daemon):
  1. **The `{F9}` translation was truncated.** `inject_keys` used
     `${k//\{F9\}/{Control_R}}`, and bash ends that expansion at the `}` of the
     *replacement*, so `kfs{F9}{Return}` became `kfs{Control_R{Return}` (the
     injector reported `unknown named key {Control_R{Return}`) and a case with
     no `{F9}` at all came back with a stray `}` appended — the log's
     `actual: TEXT:안녕ㄴ}`. The substitution is `sed` now.
  2. **The expectation dropped the trailing in-flight word.** `expected_text`
     folded only commits, so a case with no space produced `expected: TEXT:`
     against `actual: TEXT:안녕ㄴ`, and a long case stopped at its last space.
     The buffer holds it (a declined key flushes the composition), so the fold
     appends the trace's final `preedit`; see the GTK section for the same fact
     from the fcitx5 side.
  Both are text transformations, which is why the regression test extracts the
  two shipped functions and drives them against `hunmin-sim` instead of
  pretending a 22.04 runner is available here.
  - **The tier states its own layout.** `IbusUiTest::SetUp` sets
    `HUNMIN_IBUS_LAYOUT=dubeolsik`, the layout its key sequences are about. It used
    to inherit the shipped default, which made thirteen cases go red the first time
    the store supplied `sin3-p2` (2026-11-22) — a test defect, not a behaviour
    defect. `SettingsTest.DefaultsAreTheDocumentedOnes` is now the only case that
    asserts the shipped default.
  - **Layouts: the store, and the seam above it.** `hunmin_ibus_engine_init` now
    applies the store (`docs/SPEC-FRONTEND.md` §FE17); `HUNMIN_IBUS_LAYOUT` is
    still read *after* it, because the D3 lane drives case-file layouts through
    an environment variable rather than by writing a person's settings.
  - **Candidate window.** This frontend publishes IBus's **host lookup table**,
    not an own window, so the tier's own-window "window drawn" gate does not
    apply; the table's page size and contents are asserted by `engine-d2-ibus-ui`.
  - **The window's behaviour is asserted, its pixels are not.** `engine-d2-ibus-settings-ui`
    builds the real widgets and asks what they offer and write; a layout that looks wrong is
    still a manual check, and `tests/manual-checklists/` is where that belongs.
  - **The engine reconciles settings at startup**, which includes removing the
    language-key row's keys from the daemon's global trigger list — a real
    GSettings write. A dconf store cannot be isolated by environment (§IBC-5), so
    `run-d3.sh` runs this lane with `GSETTINGS_BACKEND=memory`: a harness run must
    never edit the operator's IBus settings.
  - **This lane was red on this host for a reason that had its own issue, and is
    green now.** Measured 2026-11-22: at `2bdde6d` (a throwaway `git worktree`, its
    own build) `engine-d3-ibus` failed identically with and without the store — so a
    local red was not evidence about the settings code, which is why it was written
    down here. Issue #325 then fixed the two ibus-host-only defects above (the
    `{F9}` substitution and the dropped trailing word), and after rebasing onto it
    the lane passes on this host (40.3 s). The note is kept as the history of a red
    that looked like ours and was not.
  - **Both 한/영 spellings are language keys** (FE13, 2026-11-22): `Hangul`
    0xff31 on a Korean XKB layout and `Alt_R` 0xffea on `us`, where the physical
    key reports that instead. D2's `LayoutOverrideKeepsTheLanguageKeyAlive`
    toggles with each in turn; the real-use trace shows `raw:65514,
    consumed:true`. No env var is needed for either.
  - **On CI** this lane runs in the `ibus-jammy` job on `ubuntu-22.04` (issue #292),
    so the engine is built and driven against IBus 1.5.26, not only the 26.04
    host. That job installs Xvfb and im-ibus explicitly: a SKIP would be the
    "green having measured nothing" shape this target exists to avoid.
  - **Real-use evaluation** (not a harness): `tools/ibus-real-use.sh desktop`
    opens a real GTK editor on the operator's own desktop with a private IBus
    daemon and the built `.deb` artefacts extracted into a repo-local prefix;
    `portable` does the same in a nested Xephyr display. The engine's layout is
    `HUNMIN_REALUSE_LAYOUT` (default `sin3-p2`, the maintainer's layout; it is
    exported to the daemon as `HUNMIN_IBUS_LAYOUT`). Neither mode touches the
    session bus or the desktop's fcitx5. The driving checklist is
    `tests/manual-checklists/ibus-real-use.md`. This is where preedit timing and
    candidate-window feel are judged; D3 only answers whether text is delivered.
  - **Not implied by a green run:** a panel actually drawing the table, or a
    Wayland session. Neither is measured here.

### IBus ↔ fcitx5 evaluation coverage (issue #316)

The inventory the issue asks for: every fcitx5 evaluation family, its IBus
counterpart, or the documented reason one does not apply. Expectations are
single-sourced (FE10) — the same corpus files, the same `hunmin-sim` oracle,
the same `.gold` files; a row that names a host difference says so beside the
shared assertion rather than copying the corpus.

| Tier / case family | What it asserts | fcitx5 lane | IBus lane |
|---|---|---|---|
| C: x11 native-trace corpus | per-event commit/preedit/consumed against the tier-A goldens, through the frontend's own key path | `conformance-tests_conformance_x11_*` (`trace-emit`) | `conformance-ibus-tests_conformance_x11_*` (`ibus-trace-emit`, same `.in`/`.gold`) |
| C: trace opt-out | the shipped binary carries no personal-key sink | `trace-optout` | `trace-optout-ibus` |
| D1: key routing, composition, boundary delivery | the word is delivered where it ends, preedit while composing | `engine-d1-fcitx5` | `engine-d1-ibus` |
| D1: symbol tier + word end | sin3-p2 `jk1` composes ㅇµ and delivers at the boundary; punctuation ends the word | `engine-d1-fcitx5` | `engine-d1-ibus` (`SymbolTierComposesAndDeliversAtTheBoundary`, `PunctuationEndsTheWord`) |
| D1: commit policy syllable/word | both policies deliver the same text at their own points; a policy change delivers the word first | `engine-d1-fcitx5` | `engine-d1-ibus` (`CommitPolicyChangeDeliversTheWordFirst`) |
| D1: autoswitch ON/OFF identity | the judged reading and the mode half; OFF is the identity path | `engine-d1-fcitx5` | `engine-d1-ibus` (`AutoswitchDeliversTheWordInTheJudgedLanguage`, `AutoswitchOffKeepsTheHangulReading`) |
| D1: autoswitch value survives a layer rebuild | the preference belongs to the person, not the layer | `engine-d1-fcitx5` (two config applies) | `engine-d1-ibus` (`AutoswitchValueSurvivesLayerRebuild`) |
| D1: mode persistence across the focus cycle | flush delivers, reset drops the composition, the MODE survives both | shared-layer semantics (`hunmin_buffered_preedit_reset`); fcitx5's reset() contract | `engine-d1-ibus` (`ModeSurvivesTheFocusFlushAndReset`), `engine-d2-ibus-ui` (`FocusOutDeliversTheWordAndKeepsTheMode`, `ResetDeliversTheWordAndKeepsTheMode`) |
| D1: judgement corpus | `tests/golden/judgement-r8.jsonl`, step_commits timing, mode_after, probe | `engine-d1-judgement` (skips the `mode: latin` starts — the initial language is the host's) | `engine-d1-ibus-judgement` (runs every case, including the latin starts: this frontend can set the starting mode) |
| D1: CapsLock tier block/open | caps is the layout's variable, not a shifted row (sin3-p2-yet, `p2-2-4-3-caps.jsonl`) | `engine-d1-fcitx5` | `engine-d2-ibus-ui` (`CapsLockBlocksTheSymbolTier`) — the caps DETECTION lives in the IBus engine object, so the composition is asserted where the detection is |
| D1: autoswitch config row (description/tooltip/default/data-missing) | the settings surface teaches and stores the value | `engine-d1-fcitx5` | mostly covered: the store, the reader and the row's data gate are asserted (`engine-d1-ibus-settings`, `engine-d2-ibus-settings-ui` — the row is insensitive exactly when the word list is absent). What remains a gap is the fcitx5 side's tooltip text, which the IBus window replaces with a label rather than a tooltip |
| D1: Ctrl+Hangul watcher chord | the host watcher flips the stored value | `engine-d1-fcitx5` | does not apply: FE13 — the platform delivers the trigger to the engine, there is no host watcher; the chord binding table ships empty |
| D2: per-keystroke preedit, clear, cursor | the display the host is told, and its caret | `engine-d2-ui` (cursor is a BYTE offset, fcitx5's Text API) | `engine-d2-ibus-ui` (`PreeditIsPublishedWithACursorInCharacters` — IBus cursor_pos is a CHARACTER index; host difference, same display) |
| D2: both preedit capability branches | `setPreedit` vs `setClientPreedit`, only one written | `engine-d2-ui` | does not apply: IBus has one preedit channel (`UpdatePreeditText`); there is no second branch to keep exclusive |
| D2: F9 open/close, pass-through | the window opens over a candidate preedit; F9 with no candidates reaches the client | `engine-d2-ui` | `engine-d2-ibus-ui` (`LookupTableIsPublishedForTheHanjaList`, `CandidateKeyWithoutCandidatesReachesTheClient`), `engine-d1-ibus` (`CandidateKeyWithoutCandidatesIsDeclined`, `EscapeClosesTheListWithoutCommitting`) |
| D2: candidate gloss | the comment slot carries the Unihan gloss | `engine-d2-ui` | implemented via auxiliary text (FE16 option A, issue #319): the highlighted candidate's gloss tracks the cursor, asserted by `engine-d2-ibus-ui`; maintainer usability verdict 2026-11-22: "잘 동작하네". The Hanja trigger is Hangul_Hanja/Control_R — F9 excluded (applications own it). Analysis: `wiki/raw/measurements/2026-11-22-ibus-gloss-paths.md`, decision: `wiki/decisions/2026-11-22-ibus-gloss-option-a.md` |
| D2: candidate selection (mouse) | choosing commits the candidate, drops the source, closes the window | `engine-d2-ui` (`candidate.select`) | `engine-d2-ibus-ui` (`CandidateClickedCommitsTheChosenText`) |
| D2: keyboard navigation | Down moves the cursor, Return commits it, Escape cancels | `engine-d2-ui` | `engine-d1-ibus` (`CandidateListOpensForTheComposingWord`), `engine-d2-ibus-ui` (`ReturnCommitsTheHighlightedCandidate`) |
| D2: page ceiling + paging | the page the host can draw; paging moves the cursor | `engine-d2-ui` (≤ 10, fcitx5's label ceiling, issue #45) | `engine-d2-ibus-ui` (page 9, the host panel's ceiling; `PageDownAndPageUpMoveTheCursorByAPage`) |
| D2: declined keys | a key the engine does not take reaches the client, publishes nothing | `engine-d2-ui` (F9 pass-through) | `engine-d2-ibus-ui` (`DeclinedKeyReturnsFalseAndPublishesNothing`, `ReleaseBareShiftAndChordAreDeclined` — a Ctrl chord is a boundary by the shared classify() rule) |
| D2: 한/영 trigger translation | both spellings (Hangul 0xff31, Alt_R 0xffea) switch; Caps/Shift/backspace translate | `engine-d1-fcitx5` (the host owns the trigger) | `engine-d2-ibus-ui` (`LayoutOverrideKeepsTheLanguageKeyAlive`, `KeyTranslationKeepsTheLayoutRowAndTheCapsInversionApart`) |
| D2: mode indicator | the panel's language label tracks the mode | fcitx5 draws the IM label in auxUp (not asserted) | `engine-d2-ibus-ui` (`ModePropertyTracksTheLanguage`) |
| D2: layout picker rows | the combobox offers exactly the shipped layouts | `engine-d2-ui` | covered: `engine-d2-ibus-settings-ui` compares each picker's rows to `hunmin_ctx_layout_*` for that mode, so a hardcoded or mis-filtered list fails. It needs a display — CMake wraps it in `xvfb-run -a` when that exists and registers nothing when no display can had |
| D3: ordinary corpus (`cases.tsv`) | real daemon + real client, cultural sentences, declined space arrives | `engine-d3-x11` (XIM), `engine-d3-gtk3`, `engine-d3-gtk4` | `engine-d3-ibus` (GTK, `im-ibus.so` verified in-process) |
| D3: edit family (`cases-edit.tsv`) | backspace mid-word, Return, the `^` boundary, F9 pick/cancel through the daemon | `engine-d3-edit` (XIM) | `engine-d3-ibus-edit` (GTK; same case file, same sim oracle `--layer word`) |
| D3: candidate family (`cases-candidate.tsv`) | the F9 path's commits reach the client; the deep list does not kill the host | `engine-d3-candidate` (window geometry + survival, classicui) | `engine-d3-ibus-candidate` (daemon + engine survival + delivery; host difference: the HOST's lookup table, no own window to draw — the table itself is `engine-d2-ibus-ui`'s assertion) |
| D3: display reservation | concurrent D3 runs cannot type into each other's client | `d3-reservation` | shared: the same runner and reservation primitive |
| D3: the ibus-host text paths | `{F9}` → the host's Hanja key, and the expected buffer after the trailing in-flight word | `d3-expectation` (extracts both functions from `run-d3.sh`, no daemon, no X) | shared: the same two functions, so the IBus lanes' expectations are guarded on a host that cannot run them |
| D3: GTK 4 client | the second GTK module's different forward mechanism | `engine-d3-gtk4` | gap, documented: the IBus lanes run GTK 3 (the jammy CI job's client); GTK 4 `im-ibus` is not measured here |
| D1/D2 mutation | dropping a UI call turns the tier red | `frontend-mutations` (fcitx5 seams) | gap, documented: the mutation harness targets the fcitx5 adapter's seams; an IBus equivalent is roadmap, not built by this issue |

**Why the IBus D3 lanes use the GTK client, measured (issue #316).** The XIM
client was probed first, because fcitx5's edit lane uses it. Three host facts
made its COMMIT stream a different shape from the shared oracle:

1. IBus's XIM server ignores the UTF-8_STRING negotiation and sends compound
   text — `ESC $( C` (ISO-2022-KR) for Hangul, `ESC $( A` (GB2312) for Hanja,
   `ESC % G` (UTF-8) for characters in neither. glibc's `iconv` ISO-2022-KR
   module passes the 7-bit form through unchanged; Xlib's
   `Xutf8TextPropertyToTextList` decodes all three (measured).
2. Beside a boundary or candidate commit, the server also commits a STALE
   preedit snapshot (`dkssud^` arrived as `COMMIT:안녀ㅕ | COMMIT:안녕`, the
   candidate pick as `COMMIT:간 | COMMIT:刊`). The engine's own stream, read
   on the D-Bus signals at D2, is correct — this is ibus-x11's preedit
   termination, not the frontend's delivery.
3. A teardown flush is routed into the NEXT case's client: the engine
   process persists across cases, and the focus-out commit lands on the next
   XIC to take focus.

The GTK immodule is the path issue #292 measured, and the one these lanes
reuse; the findings above are recorded so the XIM probe is not repeated.

**Two shared-harness defects the IBus lanes exposed, fixed for both frontends:**

- `tests/e2e/xtest-type.py` sent no Shift for shifted SYMBOLS: `^` typed `6`
  (its unshifted keycode), so `dkssud^` compared the engine's answer to `^`
  against a `6` that was actually typed. Uppercase letters were handled;
  the shifted-symbol row now is too.
- `run-d3.sh`'s edit loop did not tear down the reused GTK harness on a
  layout change (the ordinary loop does): two harnesses wrote one case log
  (a sparse, NUL-filled file) and the old window could hold the X focus.
  The edit loop now performs the same teardown.

**And the reason the first defect stayed hidden: a second one masked it.**
`xim-harness.c`'s `on_forward` passed the KEYCODE as `mods_depressed` to
`xkb_state_update_mask`. Keycode 15 (the 6/^ key) is the bit pattern
Shift|Lock|Control|Mod1, so a `6` typed WITHOUT Shift resolved to `^` — the
fcitx5 edit lane's `dkssud^` case passed for the wrong reason, two defects
cancelling. The IBus GTK lane resolves keys correctly, so it exposed the
injector; fixing the injector alone would then have turned the fcitx5 XIM
lane red. Measured falsification pair (issue #316): fixed harness + old
injector → `FAIL ... FORWARD:6`; fixed harness + fixed injector → green,
and the whole XIM D3 set re-run green. The mask is now `ev->state`, the
event's own modifiers.

- **D3 full-stack X11 e2e**: launch **stock distro `fcitx5`** under Xvfb; start our harness
  app (tiny XIM client window echoing every received commit as `COMMIT:<utf8>` on stdout,
  `tests/e2e/xim-harness.c`); drive a real input path with **XTEST** (libXtst via ctypes,
  script `tests/e2e/xtest-type.py`). Xvfb has no evdev/uinput backend and `/dev/uinput` is
  root-only in CI, so injection enters at the X server instead of at HID level; everything
  *below* X (XKB → fcitx5 XIM → addon → libhunmin → client buffer) is real.
  Test bodies = golden sequences from Tier A, expectations computed at run time by
  `hunmin-sim --trace` so tier A stays the single source of truth → expected COMMIT lines.
  Runner: `testfcitx5d3` wrapping `tests/e2e/run-d3.sh` (ctest `engine-d3-x11`, skips rc 77 without Xvfb/fcitx5).
  ✅ Status: **green** (2026-10-03). All three cases pass and the full `ctest`
  suite passes (ctest is green with `-DHUNMIN_TRACE_BUILD=ON`,
  up from 140 at the P5 merge, which added
  `engine-commit-text` and `engine-android-goldens`; the latter skips rc 77
  without a device). Expectation line for `dubeolsik/dkssuds` is `안|녕`, and the
  client receives exactly that.
  ⚠️ **It was green-looking and measuring nothing until 2026-10-03.** The
  harness called `XOpenIM()`/`XCreateIC()` while linking only `X11::X11`, so the
  client ran libX11's *built-in* XIM against fcitx5's libxcb-imdkit *server*.
  libX11's XIM answers with its own local IM when no server is reachable, so it
  returned non-NULL, decoded every key itself, and D3 compared libX11's output
  against tier A. The old symptom (`expected: 안|녕` / `actual: d|k|s|s|u|d|s`)
  was therefore not the adapter missing keys — those were keys libX11 never sent
  to fcitx5. The harness is now written against dkit's `xcb_xim_*` client API and
  linked against `libxcb-imdkit`.
  Four defects, each found only after the one before it was removed:
  1. *Fixed.* The addon was not loaded at all — `run-d3.sh` staged it under
     `$STAGE/pkgdata/fcitx5/addon` while fcitx5 looks in `$STAGE/pkgdata/addon`,
     because `FCITX_DATA_DIRS` entries are used verbatim.
  2. *Fixed, non-issue.* Focus and nesting were suspected and are ruled out by
     measurement: a standalone probe confirms `XSetInputFocus` takes effect under
     Xvfb and XTEST delivers; Xephyr changes nothing.
  3. *Fixed.* `fcitx5-remote -s hunmin` returns **rc=0** and changes nothing —
     `Instance::setCurrentInputMethod` returns silently when no context is
     focused. It is removed, not retried.
  4. *Fixed.* Two independent ways the engine was misconfigured and the
     expectation still lined up. The profile's **second** item wins the default
     IM regardless of `DefaultIM=` (`InputMethodGroup`,
     inputmethodgroup.cpp:100), and the layout was written to
     `data/fcitx5/conf/hunmin.conf` — a config file the addon never reads —
     instead of the profile's per-item `Layout=`. With the layout empty the
     engine used its `sin3-p2` default, so the two `sin3-p2` cases passed **for
     the wrong reason** while `dkssuds` produced `ㅎ|곈`.
  ⚠️ **It was green-looking and measuring one case in eight until 2026-10-10.**
  A fifth defect, in the same family as the four above: the tier reported
  `Passed` in 5.01s having run `dubeolsik/dkssuds` and nothing else. The cause
  was the case-marker machinery introduced to reuse one harness per layout
  group. `xim-harness.c` polled `STDIN_FILENO` in its event loop and drained it,
  and `run-d3.sh` fed its case list to the main loop on **stdin** — so the
  harness ate `cases.tsv` 256 bytes at a time until the file was at EOF and
  `while read` stopped. Nothing errored; the loop simply had no more input.
  The case that ran is the first of the first group, which is the one case that
  cannot inherit state from another, so the defect also hid the reuse problem
  below. The harness's own comment said "no case-id traffic is expected on
  stdin in this design" and then drained it anyway; the arm is now gone, the
  runner starts the harness with `</dev/null`, and the runner reads its case
  list on **fd 3** so no process it starts can eat it again. With the eight
  cases actually running, `engine-d3-x11` takes ~46s and all eight pass.
  ⚠️ **Harness reuse is not sound for the XIM client, measured 2026-10-10.**
  One XIC is kept for the whole layout group, and an XIC carries the
  server-side composition with it. **Four of the eight cases end with a preedit
  still in flight** (`hunmin-sim --trace`: `dubeolsik/dkssuds` → ㄴ,
  `sin3-p2 kfcQ` → ㅒ, and 세 / 를 for the two long `stream` cases), so the next
  case in the same group starts on top of it: `sin3-p2 jk1` came back
  `COMMIT:ㅒ|COMMIT:ㅇµ` where tier A says `COMMIT:ㅇµ`. An input-context focus
  cycle (`xcb_xim_unset_ic_focus` / `xcb_xim_set_ic_focus`) was tried as the
  reset and did **not** clear the preedit. `engine-d3-x11` therefore starts a
  fresh harness per case again; what that costs is ~1.1s, because this harness
  starts in 0.14s — not the ~5s its own comment claimed, which is where the
  "80% of the tier" figure came from. A per-case input context is
  the untried option, and is a maintainer call, not a settled one.
  harness (stdout is a redirect `run-d3.sh` greps, so `READY` would sit in the
  buffer), the readiness gate waiting for `Loaded addon hunmin` and not just
  `@server=fcitx`, and `FCITX_LOG_RULE` being a **variable fcitx5 does not read** —
  the log rule is `--verbose <rule>`, and `XIM Key Event` is category `xim_key`,
  not `xim`.
  Full account with measurements: `docs/D3-ROOT-CAUSE.md`. The wrong turns are
  kept in `docs/FCITX5-ADDON-NOTES.md` §11b–§11d so they are not repeated.
  ⏳ **Still not covered:** every non-XIM client. A declined key becomes text on
  the GTK path too (D3-GTK below, measured 2026-10-09) but by a different
  mechanism in each module, and the `FORWARD:` line above is a statement about
  fcitx5's XIM server only — it does not transfer to Qt or to Wayland.
  **The candidate window is now covered — by `engine-d3-candidate`, not here.**
  See the tier-D3-candidate section below; the F9 window was drawn for the
  first time in any ctest tier there (2026-10-15, issue #53). What remains
  true here: an F9 *consumption* case does not belong in this XIM run. An F9
  case was added to the ordinary D3 corpus and removed after measurement: two
  mutations of the adapter (dropping `filterAndAccept()`, flushing inside
  `openCandidates()`) both left the ordinary D3 green and both turned D2 red,
  because its distinguishing property is *consumption* and the F9 keycode
  reaches the client either way, so the case would pass regardless. D2's
  `sendKeyEvent` return value remains the only place consumption is asserted.

  **Correction, 2026-10-09 — this paragraph previously said consumption was
  "unobservable from an XIM client at any level", on the grounds that "a
  declined key never becomes text either". That was wrong, and the way it was
  wrong is the reason to record it.** The first half was right and still is:
  `nKeySym` is structurally 0, because fcitx5 sends `XCB_XIM_LOOKUP_CHARS` and
  that XIM message type has no keysym field. But the conclusion drawn from it
  was not. A declined key *does* become text, over a different channel:
  `XIM_FORWARD_EVENT`. fcitx5's XIM server forwards any key the IM declined
  (`src/frontend/xim/xim.cpp:664`, `if (!result) xcb_im_forward_event(...)`),
  and a real toolkit turns that into text by running the key through its
  default input context. D3 could not see it because `tests/e2e/xim-harness.c`
  registered no `forward_event` callback, so dkit discarded every forwarded key
  (`clientprotocolhandler.c:502` tests the pointer for NULL before calling it).
  The absence of a space case from `cases.tsv` was therefore a property of the
  harness, not of the design, and the comment that said so was wrong about the
  reason.

  D3 observes forwarded keys now, as `FORWARD:` lines. What that buys, measured
  on `dkssuds<space>` under dubeolsik:

  ```
  COMMIT:안 | COMMIT:녕 | COMMIT:ㄴ | FORWARD:<space>
  ```

  The space ends the composition *and* is emitted. What it does not buy is the
  other XIM forward path: `instance.cpp:1672` re-forwards an *accepted* key for
  `KeyEventOrderFix`, which would make `FORWARD` ambiguous. It cannot reach an
  XIM client — it is gated on `CapabilityFlag::KeyEventOrderFix` and the XIM
  server only ever sets `ReportKeyRepeat`/`Preedit`/`FormattedPreedit`
  (`xim.cpp:270`) — so every `FORWARD` in D3 is a decline. That is a property
  of the XIM frontend, not of D3, and it is why the ambiguity does not exist
  here rather than why it was never checked.
  Measurements: `docs/D3-ROOT-CAUSE.md`.

- **D3-GTK — the same full stack, a GTK client** ✅ (2026-10-09, ctest
  `engine-d3-gtk3` / `engine-d3-gtk4`): the question the XIM result cannot
  answer, because a GTK application never speaks XIM. `run-d3.sh` with
  `HUNMIN_D3_CLIENT=gtk` reuses everything above the X server — private bus,
  staged addon, `FCITX_*` dirs, the `Loaded addon hunmin` gate, `cases.tsv`,
  XTEST injection — and swaps only the client for `tests/e2e/gtk-harness.py`:
  a real `GtkEntry` in a real `libgtk`, driven by real `GdkEventKey`s, with
  fcitx5's own GTK input method module loaded into the process.
  Measured: the key the engine declines becomes text on both GTK versions.
  `dkssuds<space>` under dubeolsik leaves `TEXT:안녕ㄴ ` — the three commits and
  the space — matching what `hunmin-sim --trace` says the client should hold.
  The expectation is still derived at run time from tier A; for a widget the
  trace is folded into one string (`expected_text`) because a `GtkEntry` has one
  buffer, not an event stream.
  **Two tests, not one, because the two modules are not the same code.** GTK 3
  re-queues the declined key from fcitx5's `ForwardKey` D-Bus signal with
  `IgnoredMask` set, through an xkb compose state, into a `GtkIMContextSimple`
  slave (`gtk3/fcitximcontext.cpp:1299`, `:530`, `:348`). GTK 4's
  `_fcitx_im_context_forward_key_cb` is an **empty function**
  (`gtk4/fcitximcontext.cpp:1228`), `ForwardKey` is never seen on the bus, and
  the character arrives because a declined event is re-queued by pointer
  identity into `pending_events` and handed to the same slave
  (`:537`, `:486`). Confirmed by `dbus-monitor` on the private D3 bus: 3
  `CommitString` + 1 `ForwardKey`(keysym 32) under GTK 3, no `ForwardKey` under
  GTK 4. One test over both would have kept the answer and lost the mechanism.
  ⚠️ Three harness facts, each of which produced a *passing* run while measuring
  something else. (1) `GtkEntry.has_focus()` is `False` indefinitely under a
  bare Xvfb for GTK 3 **and also for GTK 4 — where keys nevertheless arrive**
  and `Gtk.Window.is_active()` is `True`; gating on `has_focus()` reports
  "harness never became ready" for a harness receiving every key. GTK 4 is
  focused with `xdotool windowfocus` because its toplevel is a `GdkSurface` and
  the `GdkX11` 4.0 typelib exposes no xid. (2) The first `python3` on `PATH`
  here is a venv without `gi`, and the failure surfaced as "harness never
  became ready" — a statement about the input method that was really about the
  interpreter; the runner now probes for a `python3` that can `import gi` and
  prints which. (3) **With `GTK_IM_MODULE=xim` every case passes** — `run-d3.sh`
  exports `XMODIFIERS=@im=fcitx` for the XIM server and GTK's XIM module honours
  it, so the buffer is right by the XIM path this test exists to distinguish
  from. The harness prints the `IMCTX:` line — the module id a focused
  `Gtk.IMMulticontext` resolves to — plus every immodule mapped into its
  `/proc/self/maps`, and the
  runner **refuses** a GTK case whose selection is not the expected module; the
  `xim` control now fails. The mapped libraries alone were never enough: under
  GTK 4 GIO maps *every* immodule in the cache to enumerate the extension
  point, so a "which library won" label was a guess (issue #325 — that label
  is what made `engine-d4-gtk4` fail its own check while its cases passed).
  Falsified both ways: dropping the space from the expectation fails the case,
  and adding `" "` to dubeolsik's key table so the engine *consumes* the space
  changes the buffer to `TEXT:안녕ㄴ` and the case passes — the result tracks the
  engine's `consumed` flag, so it is evidence about the declined key and not
  about GTK inserting a space regardless.
  ✅ **The harness is reused per layout group (2026-10-10), and the per-case
  reset is a fresh `GtkEntry` rather than a cleared one.** Reuse needs the
  client to start each case from nothing, and two things would otherwise carry
  over: the buffer, which accumulates, and the input context, which carries the
  composition — the same four cases with a trailing preedit that make XIM reuse
  unsound above. A new `GtkEntry` gives a new buffer **and** a new
  `GtkIMContext`, hence a new fcitx5 input context; `entry.set_text("")` would
  clear only the first. The case marker is printed only once the new entry holds
  the X focus, so it is a stronger gate than the `sleep 0.4` it sits in front
  of. Two measured facts behind it: `Gtk.Window.get_focus()` under GTK 4 is
  **never** the `GtkEntry` — it is the `GtkText` the entry is built on, parent
  chain `Text → Entry → Window` — so the check walks up from the focus widget,
  and asking for the entry directly makes every case time out. The
  `sleep 0.4` that used to follow it is gone (issue #325): the marker proves
  focus, not that the toolkit finished connecting that entry's `GtkIMContext` to
  fcitx5, and fcitx5 *does* expose that fact — `Controller1.DebugInfo` lists
  every input context with an id and its focus flag (this is what
  `fcitx5-diagnose` prints; `fcitx5-remote` is not it, it answers the same thing
  for every case). Each fresh `GtkEntry`'s context becomes a **new** id, so the
  runner snapshots the focused ids *before* the entry swap and gates injection
  on a new one: measured 2026-11-22, every case resolved its own context in
  10–124 ms where the clock was 400 ms. Injecting before it exists is the
  measured failure this prevents — an empty first case, or keys landing in the
  previous case's entry. The IBus host keeps the clock, because it exposes no
  per-context listing (the `GtkIMContext` object belongs to the client and
  `org.freedesktop.IBus` has no method that enumerates contexts); that is a
  gap in the signal, not a preference.
  ⚠️ **The 0.8 s post-injection read is gone too, and a clock was not what it
  should have been.** The harness prints `TEXT:` per **buffer change**, and the
  engine commits per syllable/word, so the buffer is legitimately unchanged for
  up to ~1.1 s in the middle of a sentence — a quiet-window detector over
  `TEXT:` therefore exits mid-sentence, which was measured (191–201 ms settles,
  four of eight cases truncated). The replacement is a **barrier key**: the
  injection ends with `{F12}`, an unbound key the engine declines as a boundary
  (which flushes the composing word) and a single-line `GtkEntry` ignores, so
  neither the buffer nor the expectation moves, and the harness prints
  `KEYSINK:<keyval>` from an after-handler, i.e. only once that key has been
  through the widget's `GtkIMContext`. `KEYSINK:ffc9` for the last injected key
  is then a fence: every earlier key has been processed, and since
  the daemon answers a key synchronously, its commit is already in the buffer.
  GTK 4 has no `key-press-event` signal (event signals became controllers), so
  the same line comes from a `Gtk.EventControllerKey` there. The falsifier is
  the recorded history rather than a knob: with the 0.8 s read the case compared
  truncated buffers, and a settle that reads before the barrier truncates again.
  The whole change moves `engine-d3-gtk3` from 48.7 s to ~36 s; the parallel
  selection, the `-j16` skip that hides this lane, and the numbers are in
  `docs/D3-PERFORMANCE.md` (§2026-11-22).
  ⚠️ **The expectation gained the trailing in-flight word, and that is a
  modelling change with a measurement behind it.** A declined key flushes the
  composition, so the buffer after the barrier holds every commit *and* the
  trace's final `preedit`: `dkssuds` ends `TEXT:안녕ㄴ`, not `TEXT:안녕`. The
  fold is now identical on both hosts (the IBus adapter's `--layer word` only
  delays commits to a boundary, so the total is the same), which is pinned by
  ctest `d3-expectation`.
  Falsified by construction as well as by comparison: with `make_entry()`
  stubbed out to keep the existing entry, every case that is not first in its
  layout group fails on both GTK versions (4 of 8), and with the reset in place
  the reused-harness run's eight case lines are byte-for-byte identical to the
  per-case-harness run's on both.
  ❌ **It does not make the tier fast, and the reason is not the harness.**
  Measured 2026-10-10, the ~50s GTK run is: ~24s inside `xtest-type.py`, whose
  default 40ms-per-event delay over the four long-text cases is 44% of it;
  ~10s in four fcitx5 restarts (~2.6s each); ~8s in fixed sleeps; and **~4s in
  harness startup, 8% of the total** — a GTK harness reaches `READY` in 0.56s,
  not "several seconds". Reuse therefore buys ~2s, and reaching ~15s would mean
  changing the injector's pacing or the fcitx5 restart gate, which is a
  different change with a different risk. See `docs/D3-PERFORMANCE.md`.
  ⚠️ The client is written against GObject introspection, **not** compiled
  against `gtk/gtk.h`: `pkg-config --exists gtk+-3.0 gtk4` fails on this host
  (`libgtk-3-dev`/`libgtk4-dev` absent, `sudo -n` unavailable). The toolkit,
  the `GtkIMContext` multicontext and the fcitx5 module under test are the real
  ones — the module is loaded into the GTK process either way — so the binding
  is the only difference; the tests **skip** (rc 77) where the runtime, the
  module or `xdotool` is missing rather than failing. A real application
  (`gnome-text-editor` is installed) is not driven: input hints, IM-module
  selection and the candidate window are all still unexercised.
  **Still not covered:** Wayland `text-input-v3` — GTK over X11 does **not**
  stand in for it, and D4 stands unchanged — and Qt
  (`fcitx5-frontend-qt5`/`-qt6`, a third fallback implementation).
  Measurements: `wiki/raw/measurements/2026-10-09-gtk-forward-path.md`.

- **D3-CANDIDATE — the F9 candidate window, drawn for real** ✅ (2026-10-15,
  issue #53, ctest `engine-d3-candidate`): the tier no other one could be.
  `run-d3.sh` with `HUNMIN_D3_CLIENT=candidate` reuses the whole XIM stack —
  private bus, staged addon, XTEST injection, `xwininfo` oracle — with **one**
  difference: `classicui` is loaded, so the F9 candidate window is actually
  drawn. The abort in #45 lives exactly here: `classicui` calls `label()` once
  per candidate on the page, and a `CommonCandidateList` that never calls
  `setLabels()` holds 10 — past that, `label()` throws `std::invalid_argument`,
  nothing catches it, and fcitx5 SIGABRTs. `engine-d2-ui` loads no UI addon at
  all and the ordinary D3 lists `DisabledAddons=classicui`, so both were
  structurally incapable of the crash; the tree fact (page size ≤ 10) was
  asserted by D2 while the failure it prevents was not.
  **Per case it asserts three things:** fcitx5 survives the keystrokes
  (`kill -0` — the abort oracle, checked before the window so a dead fcitx5
  reports as a death and not as a missing window); the input window is drawn
  (`xwininfo -root -children` finds `Fcitx5 Input Window` — a one-character
  preedit is ~27px, a candidate column 300–700px, so "is there a window at
  all" is answerable from geometry); and the expected COMMIT text, where the
  case carries one. **Measured red with the cap reverted (2026-10-15):**
  `kMaxCandidatePageSize` set to 1000 makes the deep case fail with
  `CommonCandidateList: invalid label idx` and a core dump — the #45 abort,
  reproduced by a ctest tier for the first time. Green with the cap.
  **Two injector facts, both measured.** `tests/e2e/xtest-type.py` gained
  `{F9}`/`{Return}`/`{Down}` named-keysym tokens (XK_F9 = 0xFFC6, not F5 — an
  earlier run sent F5 and the transcript read "F9 committed the syllable").
  Named keys must be braced: a bare `Return` is six Latin characters, and
  `kfs{F9}Return` committed `간|ᅟᅥᆸ|ㅋ|더` instead of the candidate it was
  meant to pick (刊 at the time, pre-FE21) until it was `kfs{F9}{Return}`. And
  F9 opens the window **asynchronously**, so the
  injector settles 0.8s after it: a `Return` at the default 40ms arrives
  before `candidateActive()` is true, is not handled as a candidate key,
  flushes the source syllable to the client, and the rest lands as Latin
  garbage. The case file `tests/e2e/cases-candidate.tsv` carries a
  hand-written expected-commit column (the sim cannot type `{F9}`, so a
  sim-derived expectation would be a fiction); the expectations were verified
  against `tools/repro-f9-candidates.sh` on the same build, and re-measured on
  the Linux desktop after FE21 made candidate 0 the buffer (#303): `{F9}{Return}`
  commits 간 and `{F9}{Down},{Return}` commits 刊. Skips rc 77 like
  every D3 variant and shares the `reserve_display` reservation, so it cannot
  collide with a concurrent `engine-d3-x11` run.
  ⚠️ **What this test costs, measured 2026-10-15, and it is not free.**
  `engine-d3-candidate` is **16.41 s** on a 16-core host, serial (`ctest -j1`).
  The D3 tier goes from 143.53 s (x11 46.43 + gtk3 48.47 + gtk4 48.63) to
  **159.94 s — +16.41 s, +11.4%**. Stated plainly rather than buried: this
  change makes the suite measurably slower, and the reason it was accepted is
  that no other tier can fail on the #45 abort at all, not that the cost is
  small. Where the 16.41 s goes: one fcitx5 start (~2.6 s, same as every D3
  variant), one XIM harness start, and **~9 s of fixed settle** — the
  injector's 0.8 s after F9 plus the runner's 1.5 s, over four cases. The
  settle is the compressible part and it is the next thing to attack if the
  `slow` budget needs room; the fcitx5 start is not.
  **And the budget this lands in was already over.** The `slow` tier was
  **184.84 s** against the 60 s budget AGENTS.md sets — a 3× overrun that
  predates this test, because the three GTK/X11 D3 runs are ~48 s each. (The
  2026-11-22 measurement in `docs/D3-PERFORMANCE.md` supersedes these numbers:
  gtk3 36.0–36.9 s, gtk4 35.19 s, slow tier ~100.66 s — still over the 60 s
  budget.) This test did not create the overrun and did not fit inside it; see
  `docs/CI-TIMING.md` and `tools/ci-time-budget.sh`, which is where the
  overrun is measured rather than argued about. The honest summary: tier D3
  as a whole needs a structural decision (fewer cases, shared fcitx5 across
  the four variants, or a `slow` budget that matches reality), and this test
  is one more reason to have it.

- **D4 Wayland plumbing (optional, later)**: `weston --backend=headless` + minimal
  `zwp_input_method_v2`/text-input-v3 client harness. Not blocking P4; fcitx5's Wayland
  module is not our code, so we treat it as environment risk documented, not tested.

## Tier E — Android integration 🤖 (emulator CI) + 🧑 device matrix

- **Engine-on-device tier** ✅ (2026-10-03): the tier-A goldens replayed through
  libhunmin *on the device*, before any adapter exists.
  `tools/build-android.sh <abi>` cross-compiles the core with the NDK's clang
  (no ndk-build; `cmake/android.toolchain.cmake`), and
  `tools/android-golden-check.sh` pushes the binaries, the shipped `data/` and
  `tests/golden/` and replays every `tests/golden/*.jsonl` corpus — ctest `engine-android-goldens`,
  rc 77 without a device or SDK. This is the only tier that runs on bionic, and
  it is here because it earned its place: replaying the goldens on the emulator
  found engine output that depended on the C library (compose dedup after an
  unstable `qsort` — glibc `ᄈᅠᆸ`, bionic `ㅃ`, same source and same data).
  **A host-only tier structurally cannot see that class of bug**, so "the suite
  is green" on Linux says nothing about Android until this passes.
  Mutation-tested: restoring the unstable dedup turns it red on-device while the
  host suite stays green.
- **Unit tier (JVM)** ✅ (2026-10-03; extended since): `ctest engine-android-e1`,
  via `tools/android-unit.sh` (259/259 on 2026-12-19; the script prints the
  current count). The adapter runs against the REAL engine — the same
  `hunmin-jni.c` the APK ships, compiled for the host and linked to the host
  `build/libhunmin.so` (`tools/build-host-jni.sh`) — and a
  `RecordingInputConnection` that records `commitText`/`setComposingText` and
  routes every surrounding-text call to a `violations` list, so invariant I9 is
  checked rather than assumed.
  Two harness details earn their own note, because both produced a suite that
  was **green while measuring nothing**: Gradle reports `BUILD SUCCESSFUL` when
  every test was SKIPPED, and JUnit 4 records an initialisation error in
  `@Before` as a *skipped* test rather than a failure. `tools/android-unit.sh`
  therefore counts skipped tests out of the XML and fails if any were skipped,
  and passes `--rerun-tasks` because the test task is keyed on test classes
  only, so an env-var change leaves the previous run's report on disk.
  Expectations come from the repo's own tier-A corpora, replayed **case by
  case** (each `{"meta":{"case":...}}` opens a fresh `hunmin_ic`, as
  `hunmin-sim` does); concatenating the cases into one stream interleaves them
  and compares nonsense. `ctest android-mutations` plants eleven defects and
  requires all eleven to be caught, including `voice-double-start` (closed
  2026-12-19 by driving `VoiceSession.start()` through its permission-gate and
  path-picker seams); a surviving mutation fails the harness. The tier
  runs the unmutated suite once before planting anything, because a checkout
  that is already red reports every mutation as "caught" for the wrong reason; see
  `docs/OPTIONS-MEASURED.md` §AND-4.2 for the measurement and §AND-2/§AND-3 for
  the harness, and what its sandbox strategy costs.
  **The 2026-10-11 character-loss trio** is asserted here, because every one of
  the three bugs was invisible on the build machine and each lost text the user
  had already typed. The 한/영 toggle lost the composing syllable (no flush);
  a bare Alt — its own `ACTION_DOWN` before a Hanja chord (`Alt+X` at the time;
  the fixed key is EISU since 2026-10-11, issue #12) — reached
  `HunminAdapter.onKey`, whose modifier path flushed it; and the picked Hanja was
  never committed at all, because an IME is a Service and receives no activity
  result. The three tests in `HunminAdapterTest` state the shared property —
  *whatever interrupts a composition, the composing characters reach the client:
  committed or still composing, never neither* — and they caught a real defect
  while being written: the Hanja path went through `commitExternalText`, whose
  contract is invariant 5's voice pass-through, so it appended the Hanja after
  the Hangul (`가恨`) instead of replacing it. `HunminAdapter.commitHanja` is the
  replacement path, and the test that found the bug is the one that guards it.
- **align-16k** ✅ (2026-10-11): `ctest align-16k`, `tools/check-align-16k.py`.
  Android 15+ on 16KB-page devices refuses an install whose native libraries are
  not 16KB-aligned, and the failure never appears on the build machine — it
  compiles, links, packages, installs, and only the device complains. The bug it
  was written for was a two-build-system split: `libhunmin.so` gets
  `-Wl,-z,max/common-page-size=16384` from `cmake/android.toolchain.cmake`, but
  `libhunjni.so` is built by AGP's `externalNativeBuild`, a separate CMake
  project that does not inherit it, so the shim shipped at the 4KB default and
  the runtime reported *both* libraries as unaligned. The check reads every
  PT_LOAD `p_align` out of the APK's libraries **and** runs `zipalign -c -P 16`:
  the ELF header align and the stored-offset align are separate mechanisms and
  neither implies the other. Verified to fail by patching a real `libhunjni.so`
  back to `p_align 0x1000`. rc 77 with no APK, so the inner loop stays green —
  build `tools/build-android.sh <abi>` + `./gradlew assembleDebug` first.
- **End-to-end tier — emulator e2e** ✅ (2026-10-03, `ctest engine-android-e2e`,
  `tools/android-e2e.sh`): the real APK on the emulator, asserted end to end.
  Install → `ime enable` + `ime set` → focus a real `EditText` → inject real key
  events → read the committed text back out of the platform's own view
  hierarchy with `uiautomator`.
  **The assertion is the on-screen text, never a log line.** A trace sink is our
  code judging our own code: a wrong adapter would be wrong in its log too and
  the test would pass. `uiautomator` has no knowledge of hunmin. Measured:
  `dkssud` under `sin3-p2` puts exactly `ㅎ곈디` in the field, byte-identical to
  `hunmin-sim --trace`.
  This tier exists because the unit tier structurally cannot fail here: key events reach an
  IME through the IME window, and an `InputMethodService` with no input view has
  no such window. Verified on the platform: `mShowInInputMethodPicker=true`, the
  service binds, and one `input keyevent KEYCODE_K` alone produces `ㄱ` in the
  field.
  The editor is the `testeditor` APK (`frontends/android/testeditor`), a
  separate fixture with one `EditText` whose id is
  `org.hunmin.testeditor:id/editor`. It replaced Settings' search field, whose
  widget differs by image and which restores its previous query across a
  force-stop; `pm clear` on the fixture starts every run empty, and clearing it
  cannot destroy a user's data because it holds none.
  Each run force-stops the IME and removes `shared_prefs/hunmin.xml` (the selected
  layout and the Hangul/English mode). The tier's final F9 leaves English
  selected; without the reset the next run typed literal ASCII. The reset wipes
  the IME's own layout/mode prefs, so the end-to-end tier is an AVD tier.
  Measured platform facts the harness encodes: (1) `input text` injects
  *characters*, never reaching `onKeyDown` -- the text appears whether or not an
  IME is installed, so it proves nothing; `input keyevent KEYCODE_*` is the key
  path. (2) The first key after the tap is warm-up: it lands before the IME
  window is bound, so the run spends one key and removes it with one backspace.
  (3) `uiautomator dump` writes the hierarchy as one line; the harness waits on
  byte size, not line count.
  **The soft keypad rounds (#299, #296).** The same tier taps real keycaps: an
  English word with a shifted letter, a symbol-page commit, the return key, a
  두벌식 word, backspace/enter, shift on the frequent keys, and KP14's swipe
  delete per unit. A tap is selected by the keycap node's **view-id resource
  name** (`org.hunmin.ime:id/key:q`), never by its contentDescription — that is
  the announced name since #296 (KP20), and before it the identity itself was
  leaked to the accessibility tree as `content-desc="key:q"` (measured). #296
  added three measurement-only assertions on top: `tools/keycap-accessibility-check.py`
  (every keycap named, no name equal to an identity), the platform's vibration
  record in both switch arms via `dumpsys vibrator_manager` (KP21), and
  `tools/keypad-geometry-check.py` after a real rotation (KP22). Flake modes
  measured and fixed rather than retried away: a refused UiAutomation
  registration used to make `dump_ui` return the PREVIOUS dump, and a keycap
  absent from one dump is retried once.
  **KP23's split arm** (added 2026-11-26) runs on a tablet-sized display made
  with `wm size 2560x1600` (975x610 dp, short side >= 600): `tools/keypad-split-check.py`
  asserts five split rows, the centre gap between the keys the distribution rule
  names (`g|h`, `c|v`), the palm margin at each display edge (≥ 100 px on the
  overridden 2560 px display — the maintainer's "edge keys … pressed with my
  palm"), one space bar per thumb, and that both space bars and both halves
  type; the same margin check runs on the portrait text page, on the symbol
  page and on the phone's landscape, because KP24's margin is not a split
  property ("it does in every layout"), and the 키패드 section's
  가장자리 여백 list is driven for real: 8 % is chosen in the window, the
  stored `keypad_edge_margin=8` is read back and the widened margin is
  re-measured, which is the only way to prove a setting that the window,
  the store and the grid all have to agree about; the display is then restored and the same tool asserts the
  phone's own 914x411 dp landscape does NOT split (one space bar, no gap).
- **End-to-end tier — Espresso instrumentation** ✅ (2026-10-13, `ctest engine-android-espresso`,
  `tools/android-espresso.sh`): the suite under `app/src/androidTest/`, run through
  `am instrument` on the AVD. It is registered because of issue #13: the suite
  existed, the board's N5 row read "present" — a fact about a *directory* — and no
  tier ever compiled it. `docs-lint` check 6 verifies paths, not builds, so the
  claim was unfalsifiable; `grep -rn connectedAndroidTest` found nothing outside
  the file that names the command, so the tier did not exist even as a command.
  **The harness drives the IME the way the platform does**, which is the part the
  original nine tests got wrong: `setUp` used
  `targetContext.startService(...) as HunminInputMethodService`, and an
  `InputMethodService` is *bound* with `BIND_INPUT_METHOD`, never startable — the
  cast has no path to succeeding, and a service started that way is not *the*
  IME. The suite instead enables and selects the IME from inside the test process
  with `UiAutomation.executeShellCommand()` (the same shell command
  `adb shell ime set` runs), brings up the fixture editor `org.hunmin.testeditor`
  — which lives in its own app process, see the #368 note below — and sends keys
  with `Instrumentation.sendKeySync()` — the path a hardware keyboard takes, which
  `ViewActions.typeText()` is not. The result is read back out of the platform's
  own view tree with UiAutomator: under an IME the app holds no window focus, and
  the tier's job is to assert what the platform displays rather than what hunmin's
  own log believes.
  **Measured on the AVD 2026-12-04 (issue #368): the whole suite executes and
  passes, four consecutive runs, ~25 s.** Reaching that was a harness change, not
  a product change. The fixture editor used to be a `TestActivity` inside this
  app, so the IME service and its client were one process; `dumpsys input_method`
  then showed the editor served (`mServedInputConnection=Editable...`) beside an
  IME binding that was a fallback `BaseInputConnection`, so keys reached
  `onKeyDown`, the engine composed `ㅍ기ㅈ` correctly, and the field stayed `""`
  because the composition went into a buffer nobody displays. Neither
  `requestFocus()` versus a tap, nor rebinding the IME after the editor existed,
  moved it (n=5). With the editor in its own process the same keystream commits
  `ㅍ기ㅈ`, `dumpsys` shows `mInputBinding=InputBinding{BinderProxy ...}` and
  `mInputShown=true`, and the suite reads the text back through UiAutomator.
  **The product was never the cause**: the same keys into the same editor from
  the shell (`tools/android-e2e.sh`) committed `ㅍ기ㅈ` throughout, and every
  expected string re-derives from `hunmin-sim`.
  The suite still proves the surface before asserting on it — `setUp` types a
  digit and requires it to read back, and a failure prints the `dumpsys
  input_method` lines — so an arrangement that stops serving the editor reports
  the harness instead of four correct expectations as failures.
  `secure_field_does_not_compose_Hangul` asserts a COUNT rather than the letters:
  the platform exposes a password field masked (`••••` for `pass`), so the claim
  is "four keys arrived as four characters, not composed syllables", which is
  exactly what the defect it was born from fails — `퓬ㄴ` is two characters.
  The 2026-10-13 "12 of 12" figure was the same six `@Test` methods counted
  twice — `am instrument -r` prints a start record and an end record per test —
  and `tools/android-espresso.sh` counts end records now.
  The candidate device measurement harness (`CandidateDeviceMeasurementTest`,
  `tools/android-candidate-measure.py`, #456) is deliberately not part of this
  tier: its tests carry `@DeviceMeasurementOnly`, and
  `tools/android-espresso.sh` passes
  `-e notAnnotation org.hunmin.ime.DeviceMeasurementOnly`, so the six behaviour
  tests above stay the suite's count while the measurement is run explicitly by
  the host script (results in `docs/IMPLEMENTATION-456.md` § Device
  measurement).
  The tier found a real adapter defect on its first full run, which is the reason
  it exists: `secure_field_does_not_compose_Hangul` sent `p,a,s,s` into a
  password editor and the field read `퓬ㄴ` with `ime-target=true` — the keys
  reached the bound IME and the IME composed Hangul in an editor where the user
  cannot see it. `HunminInputMethodService.onStartInput` never inspected the
  `EditorInfo`, so a password field was treated exactly like a plain one. Fixed
  by an `isSecureEditor` guard set per-editor in `onStartInput` from
  `isSecureEditorInputType()`, which routes password-editor keys through
  `super.onKeyDown()` — the platform's own insertion path — instead of through
  either engine. Guarded at the unit tier by `SecureEditorTest`, so a regression is a
  JVM failure on every commit rather than only a device one.
  **Two constants were got wrong once and are now verified against android.jar
  (API 35) with `javap -p -v -constants`: `TYPE_MASK_VARIATION` is 0xff0 (4080),
  not 0xfff, and the two password variations are 0x80 and 0x90.** The 0xfff mask
  was caught by SecureEditorTest failing on "0x80 must survive the mask" — the
  guard as first written would have mis-read a password editor as plain in the
  field, i.e. the fix would have shipped broken.
  The runner distinguishes three outcomes and only the first is a failure:
  **0 tests executed → FAIL** (the suite ran nothing — the exact shape issue #13
  records, and the reason the script counts tests rather than trusting
  `am instrument`'s exit code); **tests executed, none failed → PASS**;
  **tests executed, some failed → PASS WITH FAILURES**, printed to stderr,
  because the assertions did their job and the failure is the product's.
  Two measured host facts are encoded in the runner. A physical device attached
  alongside the AVD is *ignored*: on a Samsung Galaxy Z Fold (API 37) every
  `Espresso.onView()` died in `setUp` with
  `NoSuchMethodException: android.hardware.input.InputManager.getInstance []`,
  the reflective resolution Espresso's event injector needs, so a "whatever is
  attached" default would install the APK on the maintainer's own phone and fail
  seven times. (The suite no longer calls `Espresso.onView()` — it reads the
  accessibility tree since #368 — so that exact failure is history; the rule stays
  because `ime set` on someone's own phone changes the keyboard they type on, and
  a tier is not allowed to do that to a session surface.) And the previous
  `default_input_method` is snapshotted and restored on exit, because `ime set` is
  a Secure-setting write that survives reboot.
  **Not covered, and not claimed anywhere:** the candidate-view, Hanja-F9 and
  `inputView` show/hide assertions from the original nine were never reachable
  and remain unwritten.
- **Voice tier — voice check, with a person in the loop** 🧑🎙 (`tools/android-voice-check.sh`,
  `tests/manual-checklists/tier-e4-voice.md`): the voice path on real hardware, with
  the accuracy judgement left to a human and the *contract* left to the script.
  The split is forced by the platform, not chosen: the transcript comes from
  `SpeechRecognizer` and recorded audio cannot be replayed into it, so there is no
  deterministic accuracy assertion — a threshold would be a test that fails on a bad
  network day. What the script asserts is ours: the key is found, a tap reaches the
  voice path, the mic reports LISTENING, **the mic is painted while it listens**,
  the session returns to idle, the result reaches the editor, and nothing died.
  What the person answers is whether it was heard.
  The paint check is a screencap pixel, not a `uiautomator` dump, and the reason is
  measured: a dump of the IME window takes longer than the ~5 s listening session,
  so it reports the state *after* the session has ended. That timing artefact made
  a real dock defect look fixed for a day — `bind()` was repainting an `ImageView`
  never added to the view tree, so the state was right and the screen was not. No
  other tier can see that class: the unit tier asserts the state value, the end-to-end tier samples a moment
  chosen by the harness.
  Not registered in ctest, like the Bluetooth-keyboard tier: a test that only passes when someone is at
  the keyboard is not a regression test. The script does not start, clear, or
  force-stop an editor: it waits for the person to focus a text field and then
  asserts the keyboard is up, so no app's saved state is touched.
- **End-to-end tier planned extensions**: GitHub Actions android emulator (x86_64,
  API ≥ 30, `-no-window`):
  `adb shell ime enable/set org.hunmin.ime/.HunminService` →
  inject physical-key events. ⚠️ the source is a **positional** argument that comes
  *before* the command — `adb shell input keyboard keyevent 29`, not
  `input -source keyboard keyevent 29`, which fails with "Unknown command"
  (measured on API 35, see ENVIRONMENT.md "Batch 2") → assertions inside a fixture `EditText` via Espresso:
  committed text (`getText`), **composing span** (`Spannable.getSpans(SPAN_COMPOSING)`) =
  preedit, candidate view via UiAutomator on the IME window, hanja flow via F9-chord.
  Corpus = same golden sequences → identical expectations as D3. Secure-field behavior and
  `inputView` show/hide policy get dedicated negative tests.
- **Bluetooth-keyboard tier — physical BT-keyboard matrix** 🧑📦: **checklist written, NO SESSION RUN.**
  `tests/manual-checklists/tier-e3-bt-keyboard.md` — typing smoke, shift, CapsLock,
  voice, one-tap IME switch and back, focus change mid-composition. Expectations are
  `hunmin-sim` invocations, not remembered answers.
  ✅ **The trace capture it depends on works, and is not just claimed.** A tier-C
  trace sink in the **shipped** APK (`HunminTraceRecorder`) — a test-only sink would capture a
  different adapter than the one a person holds, the mistake DESIGN-FRONTEND.md Part B §3
  already records for fcitx5. It is inert unless a broadcast opens it, and only on a
  debuggable build, so a release IME cannot be made to write files. `tools/e3-trace.sh`
  drives open/close/pull over adb.
  **The end-to-end tier now proves that round trip on a device**: it enables the sink, types, and
  asserts the trace holds meta plus an event per key — because a sink that silently
  records nothing would make every Bluetooth-keyboard tier session collect an empty file that reads as
  "no quirks found", which is the worst possible outcome for a manual tier.
  ⚠️ Enabling the sink is placement-sensitive, and the reason is worth keeping: the
  broadcast is handled by the IME service, so it can only be opened once the service
  is bound to the field being typed into. Enabling it before the warm-up keypress
  leaves the file present with its meta line and every subsequent keystroke
  unrecorded — measured, and it looked like a working sink.
  Non-automatable forever, and that's accepted: coverage comes from the end-to-end tier + trace capture.
  **PLAN.md's P5 gate stays open**: no device is signed off.
- **Voice tier — monkey/soak** (nightly, cheap): random HW-key streams into the emulator IME +
  LeakSan/JNI reference checks; crash reports auto-filed.

## Tier F — Windows TSF (P6) 🤖~ / 🧑

- **F1 Tier-C conformance** on the TIP (trace mode via a harness app) — required.
  The harness is `frontends/tsf/test/tsf-trace-emit` + the mock TSF layer
  (`frontends/tsf/test/mock-tsf.h`, issue #80): in-memory COM doubles, no registry
  and no real windows, with the adapter source included unmodified. ctest label
  `tier-F1`, corpus `tests/conformance/win32/*.trace.in` (same generator, win32
  dialect), registered only where MSVC found the engine. Milestone C (issue #66)
  added `tsf-config-test` (the layout-pair store and slot resolution),
  `tsf-datadir-test` (staged `<module>\data` loads with the env cleared) and a
  dubeolsik win32 trace — until then every win32 trace selected the hard-coded
  sin3-p2 and no test could see a layout-wiring regression. The harness also pins
  both slots from the trace's own meta, so a host's real TIP settings cannot move
  a conformance run. Registration caveat, measured 2026-10-17: the tier lives in
  a standalone `frontends/tsf` configure, which needs its own `enable_testing()`
  (now present — before it, ctest reported "No tests were found" while the
  harness built) and `-DPython3_EXECUTABLE` passed explicitly works only with
  the executable-keyed guard.
  Issue #107 extended the harness from the key/buffering path to the TSF
  surfaces the adapter had only ever exercised by hand:
  `tsf-registration-test.cpp` drives `DllRegisterServer`/`DllUnregisterServer`
  over the registration seam (`frontends/tsf/src/registrationseam.h`, whose
  DEFAULT table is the platform call itself) and asserts the
  register-to-unregister mirror, the parameters (CLSID, 0x0412, the profile
  GUID, the category GUIDs) and both activation branches;
  `tsf-session-test.cpp` covers the conversion-compartment writes, the
  key-event-sink advise/unadvise pairing, and the language-bar
  AddItem/RemoveItem path including the measured `0x80004005` refusal.
  Neither asserts what the real msctf servers do to the registry: that stays
  the elevated cycle in `tests/manual-checklists/tsf-unregister-cleanup.md`,
  and a green run here does not close it.

  Milestone F (issue #69) widened the win32 corpus from 3 traces to the
  families the x11 corpus replays: `p2-2-1-basic` and its `sin3-p2` alias run
  (`dkssud-combo`), `p2-2-3-chosung`, `p2-2-4-1-yetrules`, `p2-2-4-2-eung`,
  `p2-3-swapped`, `manual-sin3-p2` and `manual-sin3-p2-yet`. All eight are
  generated from the same tier-A goldens with
  `tools/gen-conformance.py --platform win32 --batch` and golded with
  `tools/trace-check.py --emit`. Measured 2026-10-31: 11 traces / 106 cases /
  688 events over four layouts (dubeolsik, sin3-p2, sin3-p2-basic,
  sin3-p2-yet), 12/12 green on `ctest --test-dir build-msvc -C Release -L
  tier-F1`. Each emitted `.gold` was diffed against the `.in` expectations the
  generator copies verbatim from tier A — identical on all 688 events, so
  nothing was accepted blind. Regenerated 2026-11-06 from the goldens after
  the 2026-11-03 case merge (issue #231): each family is one merged case, so
  the corpus was 11 traces / 14 cases / 780 events and tier-F1 was 23/23
  green in both delivery modes; the 92 added events were exactly the space
  boundaries the merge introduced, every `.gold` equalled its `.in` on all
  780 events, and each family's cumulative text was unchanged — the merge
  moved where the boundaries sit, not what the corpus asserts. On 2026-11-07
  the caps family (issue #184) brought it to 12 traces / 21 cases / 797
  events and tier-F1 to 25/25 green, with every `.gold` equal to its `.in` on
  all 797 events.

  The current registration is **26 entries**: the 12 traces in both delivery
  modes (`tsf-mock-native-*` / `tsf-mock-interim-*`, 24 entries), `tsf-test`,
  and `tsf-trace-writer` (issue #374).

  Caps-on `k/` is now covered (issue #184): win32 `mods` bit `0x02` is the
  CapsLock state, and `tests/conformance/win32/manual-sin3-p2-yet.trace.in`
  replays all merged cases with no `meta.excluded`. (The 2026-10-31
  measurement — 고 where tier A records commit ㄱ + preedit ㅋ — was the
  caps-OFF emission that proved the bit was necessary.) `p2-2-4-3-caps`
  joins the corpus with its six cases, including the per-case `w`/`W` engine
  options: the case separator's `options` object (docs/trace-spec.md) is
  applied through `hunmin_buffered_preedit_set_option` on the fresh engine,
  and its `.gold` was re-emitted and compared event for event to the `.in`.

  Not yet covered: a backspace boundary (no sin3-p2 tier-A golden
  carries one) and overlay-window presentation (needs real HWNDs, stubbed via
  `ITfContextView::GetTextExt`).
- **F2 TAT** (Microsoft TSF Accommodation Tool, the official TIP stress-tester) driven on
  a Windows runner; plus UIAutomation-based text assertions in Notepad/test edit control
  with injected keys (`SendKeys`/`keybd_event`) — best-effort automation, flaky-allowed,
  results logged.
- **F3 x86+x64 dual-arch install/activate matrix** 🧑 scripted checklist.

## Tier G — Release gates & process

| Gate | Requirement |
|---|---|
| Any PR | Tier A+B+C green (host CI, minutes) |
| Frontend PR | + that platform's Tier D/E/F automated subset |
| Desktop release | D3 e2e suite green on the Ubuntu LTS + current dev target |
| Android release | the end-to-end emulator suite green; the Bluetooth-keyboard tier checklist signed off for listed devices; signed release build |
| Data-only PR (new layout, external contributor) | A + B(`hunmin-doctor`) + C green; docs/SPEC diff review |
| Release / milestone boundary, and any composition-path change | libhangul parity: `tools/oracle-check.sh <prefix-or-build-dir>` (`goldens-reproducible` + `parity-sweep`); a difference is a finding, never a golden update |
| Weekly | fuzz 8h + voice-tier soak |

- `tools/regen-goldens.sh` regenerates goldens — output always human-reviewed; trace corpora are
  append-only. It needs the on-demand oracle build (`-DHUNMIN_LIBHANGUL_ORACLE=ON`);
  `tools/golden-checksums.py --write` follows only a reviewed change, and
  `tools/oracle-check.sh` is the check that decides whether one is warranted.
- Known untestable-by-design corners (documented, not hidden): ASR results (voice),
  OEM IMMS deviations (One UI), fcitx5 Wayland module internals, SmartScreen reputation.
- Tooling inventory to validate at P0: clang libFuzzer, `python3-evdev`+uinput, Xvfb,
  Espresso/UiAutomator + emulator-runner action, TAT + pywinauto, `nm`, ctest.
