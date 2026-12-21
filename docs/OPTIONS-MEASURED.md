# OPTIONS-MEASURED — ten cost questions, measured

Four documents that were one genre: a question nobody had priced, the options
priced against each other, and the maintainer left to choose. They are one file
now — the four shared preambles and provenance blocks were the duplication, and
each section keeps its own status, because two of the four have been decided
since they were written. §URM arrived later, as a section rather than a fifth
document, because an issue that asks a question and leaves it open belongs in
the file that already holds the open ones; §HEK and §KEY-ASSIGN followed the same way.

Section keys are prefixed by subject (`MUT-`, `AND-`, `TST-`, `IC-`, `URM-`,
`HEK-`, `KEY-ASSIGN-`, `PLT-`, `IBC-`, `HPX-`) so a cross-document citation stays unambiguous:
`docs/OPTIONS-MEASURED.md §AND-4.2` is the android sandbox's §4.2. `HEK` and `KEY-ASSIGN`
are the two halves of issue #159 and are deliberately separate, because they
answer different questions: **§HEK** measures whether each environment can
deliver the gesture at all (key shapes), and **§KEY-ASSIGN** prices what the gesture
*means* (the assignment). §HEK-4's shapes and §KEY-ASSIGN-3's assignments are not
alternatives to each other.

**The five modes sections that used to sit after §KEY-ASSIGN — §EDW, §B1, §PAS, §MRO and
§BND — were deleted on 2026-11-08 by the maintainer's order** ("delete the
measurement history … just leave how to remeasure with new data and new
approach"). Their rulings survive in `docs/SPEC-MODES.md` and in the wiki's
decision pages, each with the maintainer's words verbatim; how to measure the
judgement again is `docs/MODES-MEASUREMENT.md`. The figures are in git history
and are not a home anybody can cite as current.

| section | question | status |
|---|---|---|
| MUT | what the mutation self-tests cost, and what each way of cutting that loses | open |
| AND | what `android-mutations` costs, and what isolation buys | open |
| TST | what a test-framework migration would cost | **decided: option 1b**, shipped (#109) |
| IC | the case-encoding `ch` input | **decided: option B**, recorded (#87 close) |
| URM | whether `DllUnregisterServer` mirrors the Start-menu shortcut and `RemoveLanguageProfile` | **Q1 decided: option C**, shipped (#146); Q2 measured 2026-10-30 — the residue is the per-user `Enable` key, one ruling away |
| HEK | whether the Han/Eng key can act as a held modifier in each frontend environment, and what the compound press would cost | measured per environment (Windows live, Android emulator, fcitx5 read-only); the **compound's action is decided** 2026-10-31 — `docs/SPEC-MODES.md` §MODES-key-assignment, §KEY-ASSIGN status below |
| KEY-ASSIGN | the 한/영 key: what each single-press / compound-press assignment costs, and its premises | **assignment decided 2026-10-31**: single = manual switch, modifier + 한/영 = special-function namespace, default, remappable in the config dialog, all three frontends; per-function modifier still open (#159) |
| IBC | the IBus frontend's config store and settings surface: the five option rows, where they live, what edits them, and how a test can touch them without touching the user's | **decided 2026-11-22**, see §IBC-4 — GSettings store, separate setup app, five rows, live apply, own binary package; implementation not started |
| PLT | a second Linux frontend: which host mechanism it plugs into (IBus engine, XIM, immodules, Wayland IME) and what each costs | open (#289); the IBus row measured end to end on this host; scoped 2026-11-09 to adding an Ubuntu 22.04 distribution, which jammy's own package inventory turned into a frontend question; **the 22.04 target is decided the same day** — IBus only, fcitx5 given up for it (§PLT-7, `wiki/decisions/2026-11-09-the-22-04-release-ships-ibus-only.md`), while the other targets and the six sub-decisions stay open |
| HPX | partial-match Hanja: how often a typed buffer has a dictionary prefix, and what recommending it saves in keystrokes against the single-syllable fallback | measured 2026-11-23 (#300, Track 4); the mechanism, the reopen behaviour and the pass line are #286's rulings, open |


Why they were written this way: `AGENTS.md` — "the purpose of an analysis is to
find the optimum design, not to judge one candidate", and a decision is the
maintainer's. Each section states what a choice costs and what it would lose, and
records the ruling once one exists.

## MUT — Mutation tier: what `frontend-mutations` costs

### MUT-0 The premise, checked first

The task this responds to says the tier is "the second-longest thing in the
suite" and that the goal is a whole-suite `ctest` under 30 s. Both halves were
measured before anything else, because AGENTS.md's rule is to check the stated
premise as carefully as one's own result.

**The suite's critical path is not this tier.** Full `ctest -j16` on this host,
55 tests registered:

| rank | test | time |
|---|---|---|
| 1 | `engine-d3-gtk3` | **51.63 s** |
| 2 | `engine-d3-gtk4` | **51.05 s** |
| 3 | `frontend-mutations` | 30.10 s |
| 4 | `docs-lint` | 6.11 s |
| 5 | `engine-d3-x11` | 5.50 s |

Suite total 51.77 s. Excluding the tier entirely (`ctest -E frontend-mutations
-j16`) gives **51.35 s** — a saving of **0.42 s**, because the two GTK D3 tests
run concurrently with everything else and the suite is bounded by them.

So on this host the tier costs nothing at the suite level as long as D3-GTK
runs in parallel with it, and **the 30 s goal is not reachable by any change to
this tier.** That is a finding about the premise, not a verdict on the tier.
Whether the 30 s target is worth restating, and whether D3-GTK's 51 s is itself
addressable, are separate questions this document does not answer.

*(Pre-existing on this base and unrelated to this work: `data-selfcheck`,
`docs-lint` and seven `engine-android-conformance-*` tests fail here. The
`docs-lint` error is a `REMAINING-WORK.md` row about pyright, not a
consequence of anything below.)*

---

### MUT-1 Where the 27 s actually goes

`tools/mutbench.py --mode vanilla` wraps the tier's own `main()` and times
every subprocess. Three runs, sandbox strategy, unoptimised, this host:

| phase | n | run 1 | run 2 | run 3 |
|---|---|---|---|---|
| per-mutation `cmake --build` | 9 | 18.69 s | 18.41 s | 18.46 s |
| sandbox first build | 1 | 5.87 s | 5.38 s | 5.71 s |
| `ctest -R engine-d2-ui` | 8 | 1.28 s | 1.27 s | 1.30 s |
| `cmake -B build` (configure) | 1 | 1.24 s | 1.17 s | 1.21 s |
| `ctest -R engine-d1-fcitx5` | 8 | 0.76 s | 0.77 s | 0.77 s |
| `check-frontend-invariants.py` | 8 | 0.19 s | 0.19 s | 0.18 s |
| `copytree` | 1 | 0.05 s | 0.04 s | 0.05 s |
| python overhead | — | 0.02 s | 0.02 s | 0.02 s |
| **wall** | | **28.10 s** | **27.24 s** | **27.70 s** |

Unattributed time is under 20 ms in every run, so the breakdown is complete.

**Reading it: 67 % is compiling `hunminadapter.cpp` nine times.** Setup (copy +
configure + first build) is 26 %, and the three guards together are 8 %.

#### MUT-1.1 The per-mutation build is one translation unit

Instrumenting the compile and link separately, in a prepared build tree:

| step | time | share |
|---|---|---|
| compile `hunminadapter.cpp` | 1.544–1.602 s | **91 %** |
| link `libhunmin.so` (the addon) | 0.063–0.093 s | 5 % |
| make bookkeeping (no-op targets) | 0.335 s | 4 % |

Two structural facts, both verified by mtime rather than inferred:

- **`testhunmin` and `testhunminui` are never recompiled or relinked.** They
  `dlopen` the addon at runtime (`testhunminui.cpp:302` says so in a comment),
  so a changed `hunminadapter.cpp` leaves both binaries byte-identical and untouched.
  `MUT_TARGETS = ["hunmin", "testhunmin", "testhunminui"]` therefore names two
  targets the mutation cannot affect.
- **Preprocessing is free** (`-E -P`: 0.005 s against 1.544 s). The cost is
  entirely code generation for one 492-line file.
- `-fsyntax-only` is 1.293 s, i.e. 84 % of the full compile is semantic
  analysis and code generation, not parsing.

---

### MUT-2 Which mutations need a compile, and what skipping would lose

The table's own columns say `expect_checker` / `expect_d1` / `expect_d2`, and
the file describes a `False` as "data, not failure" — a marked gap.

| mutation | checker | D1 | D2 | needs a build for its recorded verdict? |
|---|---|---|---|---|
| I1-commit-flush-both | ✔ | ✘ | ✘ | **no** — the checker is the only layer that rejects it; the two ✘ are the recorded gaps |
| I5-caps-dropped | ✔ | ✔ | ✘ | **yes** — D1 is recorded as rejecting it |
| I5-layout-override-ignored | ✔ | ✔ | ✘ | **yes** — same |
| I3-accept-unguarded | ✔ | ✔ | ✘ | **yes** — same |
| D2-preedit-never-set | ✘ | ✘ | ✔ | **yes** — D2 is the *only* guard |
| D2-client-preedit-dropped | ✘ | ✘ | ✔ | **yes** — same |
| D2-cursor-at-zero | ✘ | ✘ | ✔ | **yes** — same |
| D2-panel-never-cleared | ✘ | ✘ | ✔ | **yes** — same |
| I4-shift-chord | ✔ | ✘ | ✘ | **yes, uniquely** — see below |

#### MUT-2.1 `I4-shift-chord` is the one that only a compile can decide

Its comment reads `# does not compile; reported as a build failure below`. The
mutation ORs `KeyState::Shift_L` into a `KeyStates` mask. **The build failing
IS the recorded expectation** — and it is also the checker finding, since I4
checks that `Shift` is absent from the mask textually. So this row is the
strongest argument in the file for keeping a compile: a no-build variant must
still decide it, and the only two ways to do so are a compiler invocation or a
re-implementation of the type rule in the checker.

#### MUT-2.2 Measured saving from a checker-only variant

`--mode skip-checked` runs the checker and stops for the five mutations the
table records as checker-caught; the other four take the full path.

| configuration | wall | build time | builds run |
|---|---|---|---|
| baseline (all nine) | 27.24–28.10 s | 18.4–18.7 s | 9 |
| checker-only for the 5 | **17.35 s** | 8.81 s | 4 |

**Saving: ~9.9 s (36 %).**

**What is lost, precisely.** For four of those five rows the `d1` column stops
being measured and becomes "not measured":

- `I5-caps-dropped`, `I5-layout-override-ignored`, `I3-accept-unguarded` each
  record **D1 rejects** — the guards that per-item `Layout=` handling and the
  caps assertion closed known gaps in. A checker-only tier would no longer prove
  D1 still rejects them, so a future change that silently broke D1's coverage of
  caps/layout/acceptance would leave this file reporting a verdict it never
  observed. That is precisely the
  "guard nobody ever tries is an assumption" failure, one layer down.
- `I1-commit-flush-both` records D1 and D2 as **✘** — a *known gap*. Skipping
  the build stops observing the gap. The gap would not be closed by the
  checker-only variant; it would simply stop being written down, which reads
  the same as closed.
- `I4-shift-chord`'s build-rejection stops being observed (see 2.1).

Nothing is lost for the four D2-only rows, which take the full path anyway.

**Evidence that would change the answer.** If D1's rejection of those three
were considered settled and no longer worth re-measuring per run — a maintainer
call, not an agent's — the 9.9 s is real and the only cost is the gap row
going unwritten.

---

### MUT-3 Narrower target sets

Measured with `--mode targets`, which changes only the per-mutation build's
`--target` list. Setup still builds the tier's full `MUT_TARGETS`, so both test
binaries exist before the first mutation.

| per-mutation targets | wall | build time | verdicts |
|---|---|---|---|
| `hunmin,testhunmin,testhunminui` (registered) | 27.24–28.10 s | 18.41–18.69 s | 9/9 correct |
| `hunmin_addon` | 25.76 s | 16.34 s | 9/9 correct |
| `testhunminui` | 25.34 s | 16.39 s | 9/9 correct |
| `hunmin,testhunmin` | 27.13 s | 17.79 s | 9/9 correct |

**Saving: 1.4–2.4 s (5–9 %)**, not the 9 s one might hope for, because §1.1
already shows the two test binaries are not rebuilt anyway. `hunmin_addon` is
the honest minimum: it is the target that *is* the mutation.

#### MUT-3.1 The trap, measured rather than asserted

Narrowing the target list looks free, and it is not — **unless setup still
builds everything**. Building only `hunmin_addon` from a clean tree gives:

```
first build (hunmin_addon only): rc=0 1.94s
  testhunmin  exists after narrow setup: False
  testhunminui exists after narrow setup: False
  ctest D1: rc=8   1/1 Test #53: engine-d1-fcitx5 ... ***Not Run   0.00 sec
  ctest D2: rc=8   1/1 Test #55: engine-d2-ui   ... ***Not Run   0.00 sec
```

**`ctest` returns 8 for "did not run" exactly as it returns 8 for "failed", and
`frontend-mutations.py:338` reads `d1 != 0` / `d2 != 0` as "rejected".** A tier
that stopped building a test binary would read every row as guarded, on the
strength of a test that never executed. `mutbench.py` therefore checks ctest's
output for `Not Run` and fails on it; all four target variants above pass that
check, which is why their verdicts are believable.

This is the same class of defect as `docs/D3-ROOT-CAUSE.md` — a tier green
because it measured nothing — reached from the opposite direction.

---

### MUT-4 Making the per-mutation rebuild cheaper

The rebuild is 91 % compiling one translation unit, so these are the only
levers that exist.

#### MUT-4.1 ccache — measured as "cannot hit", without installing it

ccache is not installed on this host, and installing a package to watch it miss
is not a measurement worth making. Its hit condition is computable instead: a
hit requires **identical preprocessed source**, compiler and flags. Hashing the
preprocessed form of all nine mutants, compiled with the addon's own exact
flags from `flags.make`:

```
(pristine / first build)     pp-hash 8b3c4226d9f8c39b
I1-commit-flush-both         pp-hash 5a865b7b35c5907a  unique
I5-caps-dropped              pp-hash c990b2b9f4285d99  unique
I5-layout-override-ignored   pp-hash 4e955b6e881cc2ba  unique
I3-accept-unguarded          pp-hash d8f99e2a24b27a7a  unique
D2-preedit-never-set         pp-hash 1351a1e54ce21d6e  unique
D2-client-preedit-dropped    pp-hash 05baa5b2998bf3ea  unique
D2-cursor-at-zero            pp-hash 33e73f9cd7a1a4f1  unique
D2-panel-never-cleared       pp-hash f4673f6704b07376  unique
I4-shift-chord               pp-hash ab80b349e478b208  unique

distinct preprocessed inputs among the 9 mutants: 9
mutants identical to pristine: 0
ccache hits available on a warm cache: 0 of 9
```

**Nine distinct inputs, zero of them equal to the pristine build.** ccache
cannot hit on any of them: each mutation is by construction a source the cache
has never seen. The savings are **0 s**, and the conclusion does not depend on
ccache's configuration, size or version.

A ccache *would* help if the tier ever gained a mode that recompiles the same
source repeatedly — the nine-way loop above does not.

#### MUT-4.2 Precompiled objects — fast, and it only relocates the cost

Copying a known-good `hunminadapter.cpp.o` back over the mutated one and relinking:

| approach | time |
|---|---|
| baseline: compile + link | 1.692 s |
| restore a prebuilt `hunminadapter.cpp.o`, then link | 0.062 s |
| link only, no compile (theoretical floor) | 0.063 s |

Object reuse is as fast as the floor — **but** producing those nine objects
requires compiling the nine mutants, which is exactly the 14 s the tier already
spends. It moves the cost rather than removing it, and adds a cache whose
correctness (which object belongs to which mutation) becomes the tier's problem.

#### MUT-4.3 Precompiled headers — measured, and worse

A PCH over the addon's own headers builds to **126 MB**, and compiling
`hunminadapter.cpp` against it **did not finish within 120 s**, against 1.587 s
without. The fcitx5 headers are template-heavy; forcing them all into one
image is a large cost paid on every compile. **Negative result, measured.**

#### MUT-4.4 Splitting the mutant translation unit — not measured, and why that is honest

The obvious remaining idea is to move the mutated regions into their own small
TU so the big one is compiled once. It was not attempted, because the mutation
anchors are statements inside `HunminAdapter::process()` and `updateUI()` — they
depend on `this`, on `ic_`, on `engine_->config()`, and are read from the member
functions themselves. Any split that made them separately compilable would
restructure the adapter along the lines the I8 thin-adapter budget measures, to
save 1.5 s in a tier that §0 shows is not on the suite's critical path. Stated
as a finding, not a rejection.

---

### MUT-5 Parallel workers — the setup cost, measured

`tools/mutparallel.py` runs the nine mutations across N independent sandboxes,
each with its own copytree, configure and first build. Every worker verifies the
full expectation table, so a fast run that stopped testing something shows up
as a mismatch rather than as a pass.

| workers | `-j` each | all ready at | mutation phase | **wall** |
|---|---|---|---|---|
| 1 (today) | 16 | 6.8 s | 18.5 s | **27.2–28.1 s** |
| 2 | 8 | 7.13 s | 11.25 s | **18.39 s** |
| 3 | 5 | 12.75 s | 9.83 s | **22.58 s** |
| 3 | 5 | 7.88 s | 7.50 s | **15.38 s** |
| 5 | 3 | 11.18 s | 6.20 s | **17.38 s** |
| 9 | 1 | 15.65 s | 4.31 s | **19.96 s** |

All five configurations produced **all nine verdicts matching their recorded
expectations**.

**Per-worker setup is 7–16 s, and it does not shrink** — it grows, because N
configures and N first builds contend for the same 16 cores. The best observed
wall clock is **15.38 s** (3 workers, `-j5`), a saving of ~12 s (43 %).

The spread between the two 3-worker runs (22.58 s vs 15.38 s, identical
arguments) is contention against whatever else the host was doing. **The
honest reading is that the best case is ~15 s and the typical case is worse**;
this host is shared, and CI runners are 2–4 cores, where the parallel variant
would be a loss rather than a saving.

**Evidence that would change the answer.** A dedicated runner with ≥12 cores
and no competing load, where N=3 setup stays near 7.9 s and the mutation phase
near 7.5 s. On a 4-core runner the arithmetic inverts: setup alone is ~7 s per
worker and there is no spare parallelism for the mutation phase.

#### MUT-5.1 Reusing a warm sandbox — 5 s, and only within one checkout

A sandbox kept between runs rather than rebuilt:

| | wall |
|---|---|
| cold sandbox (today) | 6.95 s setup + 18.15 s mutations = **25.1 s** |
| warm sandbox | 2.09 s restore + 18.99 s mutations = **21.1 s** |

**~4 s**, and only when the same checkout runs the tier twice — which `ctest`
does not do. A CI checkout runs it once, so this is 0 s there.

#### MUT-5.2 Seeding a sandbox from a prebuilt template — measured, does not survive relocation

Copying the working tree *including* `build/` and reconfiguring fails outright:

```
CMake Error: The current CMakeCache.txt directory /tmp/seed.../src/build/CMakeCache.txt
is different than the directory /home/scoby/work/hunmin-mut-options/build where
CMakeCache.txt was created.
```

Copying a prebuilt sandbox and rewriting absolute paths (118 files, 0.113 s)
also fails to help: the post-copy build recompiles **everything** — 7 C objects,
`hunminadapter.cpp`, `language_detect.cpp`, both test binaries — because the rewrite
invalidates every dependency file. Setup stays at 5.53 s.

---

### MUT-6 Moving the tier out of the default run

**This is the shape of the option, not a recommendation.** Measured saving on
this host: **0.42 s** (§0), because the suite's critical path is `engine-d3-gtk3`
at 51.63 s.

#### MUT-6.1 What exists today

`.github/workflows/ci.yml` defines **seven** job blocks as of 2026-10-13 —
`linux`, `android`, `deb`, `android-release`, `mingw`, `windows` (disabled,
`if: false`, issue #51) and `nightly-fuzz` — on `push`, `pull_request` and a
daily `schedule`. `docs/ENVIRONMENT.md` §CI carries the lane requirements; an earlier
version of this file listed four jobs and claimed there was no nightly job,
which was already false before the fuzz job existed. `docs/REMAINING-WORK.md`
item **N2** proposes a nightly/fuzz tier and is listed as not started: the
`nightly-fuzz` job is a LeakSanitizer sweep, not the libFuzzer 8h tier N2 asks
for.

No ctest test in this project carries a `LABELS` property — `grep` over
`CMakeLists.txt` finds none, so a label-based exclusion would be the first.

#### MUT-6.2 The two shapes

**Behind a label.** `set_tests_properties(frontend-mutations PROPERTIES LABELS
slow)`, then `ctest -LE slow` in the default run and `ctest -L slow` in a
nightly job. Self-contained, no new CI trigger needed, and reversible by
dropping one `-L`. Cost: the label is a convention nothing enforces, and
`ctest` without `-L` still runs everything — so a developer running bare
`ctest` locally gets the slow tier anyway, which is where its feedback value
is highest.

**Into a nightly job.** A `schedule:`-triggered job running
`ctest -L mutations` or the tool directly. Removes the tier from every push and
PR run.

#### MUT-6.3 What each costs the guards

The guards `docs/DESIGN-FRONTEND.md` Part B §5 claims are checked *only* by this
tier. If it runs nightly instead of per-push:

- A commit that breaks an invariant is caught **up to 24 h later** rather than
  in the PR that introduced it. Nothing else in the suite can catch it:
  `frontend-invariants` (the checker alone, 0.19 s) passes on a mutation the
  checker does not model, and D1/D2 cannot see I1/I2/I5 at all — that is the
  entire reason the tier exists.
- The four D2-only mutations are caught **only** by `engine-d2-ui`, which
  stays in the default run — so those guards are unaffected by this option.
  It is the five checker-caught mutations whose build-layer verification moves.
- The tier is currently the only thing that verifies **the checker itself
  still rejects** what it claims. A nightly run preserves that; a removal does
  not.

**Evidence that would change the answer.** §0 is decisive for the *default run*
on this host: with D3-GTK at 51 s, the tier is free. If D3-GTK is addressed
separately and the suite drops near the tier's own 27 s, then the tier becomes
the critical path and this option acquires a saving it does not have today.

---

### MUT-7 Summary — cost, what is lost, what would change the answer

| option | saving | what is lost or risked | evidence that would change the answer |
|---|---|---|---|
| Baseline (as registered) | — | — | — |
| §2 checker-only for 5 | **9.9 s (36 %)** | D1's rejection of 3 mutations stops being observed; the I1 known-gap row stops being written; I4's build-rejection stops being decided | a maintainer ruling that those D1 results are settled |
| §3 `hunmin_addon` only | **1.4–2.4 s (5–9 %)** | nothing, *provided setup still builds the test binaries* — §3.1 shows `ctest` rc=8 reads "Not Run" as "rejected" | a decision to also narrow setup, which would need the Not Run check first |
| §4 ccache | **0 s** | nothing | a mode that recompiles the same source twice |
| §4 precompiled objects | 0 s net | moves 14 s of compile into a cache the tier must keep correct | — |
| §4 PCH | **negative** (>120 s vs 1.6 s) | 126 MB per build dir | — |
| §5 parallel, best case | **~12 s (43 %)** | contention risk; ~7–16 s setup per worker that does not shrink; only wins on ≥12 idle cores | a dedicated ≥12-core runner; on 4 cores it is a loss |
| §5 warm sandbox | ~4 s | nothing | only if the checkout runs the tier twice; CI does not |
| §6 nightly / label | **0.42 s** here | up to 24 h to catch a broken §5 invariant; nothing else covers it | D3-GTK being addressed, which would make the tier the critical path |

---

### MUT-8 Provenance

**Host.** `~/work/hunmin-mut-options`, branch `task/MUT-options` from the base
where the mutation strategy landed, Linux, 16 cores, gcc 15, cmake 4.2.3, Unix
Makefiles generator, `CMAKE_BUILD_TYPE=` (unoptimised) unless stated. Build
configured with `-DCMAKE_BUILD_TYPE=RelWithDebInfo`.

**What did not change.** `tools/frontend-mutations.py` is byte-identical to its
state on the branch base — `git diff tools/frontend-mutations.py` is empty. The
instrumentation imports the tier's module and wraps its own `_run` /
`Sandbox.__enter__`; the tier's `main()` executes unmodified and its exit status
is propagated verbatim.

**Equivalence, verified.** After adding both harnesses, both strategies were
run end to end and all nine verdicts matched their recorded expectations:

```
$ python3 tools/frontend-mutations.py --strategy sandbox   → rc=0, 9/9 correct
$ python3 tools/frontend-mutations.py --strategy in-tree   → rc=0, 9/9 correct
```

`git status` afterwards: `tools/frontend-mutations.py` unmodified,
`frontends/fcitx5/src/hunminadapter.cpp` unmodified, tree clean apart from the two new
harness files.

**The harnesses are experiments and are marked as such** in their module
docstrings. `tools/mutbench.py` (`--mode vanilla|targets|skip-checked|setup-only`)
and `tools/mutparallel.py` (`--workers N`) exist to reproduce every number
above; neither is registered in CMake, so neither runs in `ctest`.

**Caveats a later session should not have to rediscover.**

- Run-to-run spread on this shared host is real: the same 3-worker parallel
  configuration measured 22.58 s and 15.38 s on two runs. Treat single runs as
  indicative and the ranges above as the honest figure.
- The `d-addon` / `d-tui` / `d-d1` numbers in §3 keep the full setup build, so
  they measure "narrow the per-mutation build", not "never build the binaries".
  §3.1 is the separate experiment for the latter, and it fails.
- `docs/REMAINING-WORK.md`, `docs/TESTING.md` and `PLAN.md` were not edited, and
  no option above is marked adopted or rejected. `docs/REMAINING-WORK.md`'s item
  N2 describes a nightly/fuzz tier as *proposed*; §6 measures what adding this
  tier to such a job would cost and does not change N2's status.


## AND — Android mutation sandbox: what isolation buys

### AND-0 The premise, checked first

The task this responds to says the tier takes **43.64 s**. That number does not
reproduce in this worktree, and the difference is worth recording before any
comparison:

| `tools/android-mutations.sh`, every mutation | run |
|---|---|
| first run after a fresh `cmake` configure | 34.06 s |
| subsequent runs, warm Gradle daemon | 24.69 s, 25.55 s |

The gap is Gradle daemon and page-cache warmth, not the tier. Every figure
below is warm, measured in this worktree, and the tier was run **alternately**
by strategy so drift hits both arms equally.

---

### AND-1 Where the time goes

Nine planted mutations at this measurement (the list is 11 today; see
`tools/android-mutations.py`), each a `apply-mutation.py` call plus one
`tools/android-unit.sh` run. Per-mutation, warm:

| step | in-tree | sandbox |
|---|---|---|
| `android-unit.sh` (one Gradle run) | 2.9 – 3.1 s | 2.9 – 3.2 s |
| apply + restore | < 0.05 s | < 0.05 s |

`android-unit.sh` passes `--rerun-tasks`, so every run recompiles the three
mutated Kotlin files and re-executes all 44 tests. That is the whole cost, and
it is the same cost in both strategies — Gradle does not get faster because the
tree it builds in is on tmpfs.

---

### AND-2 The three sandbox designs, measured

The engine (`build/libhunmin.so`) is not in the sandbox by default:
`tools/build-host-jni.sh` links with `-L$ROOT/build -lhunmin` and bakes that
directory into the shim's RUNPATH, so the sandbox must supply an engine one way
or another.

| design | setup | 9 mutations | total | peak `/tmp` |
|---|---|---|---|---|
| in-tree (old behaviour) | — | — | **24.7 – 25.6 s** | 0 |
| sandbox, **self-built** engine (`cmake -B build` in the sandbox) | 0.05 copy + 1.19 configure + 7.96 build + 0.11 shim + 3.29 first run = **12.6 s** | 26.4 s | **~39 s** | 46 MB |
| sandbox, engine **copied** from the main build, shim rebuilt inside | 0.05 copy + 3.29 first run = **3.3 s** | 26.1 s | **~29 s** | 23 MB |
| sandbox, engine **and** shim copied from the main build | 3.3 s | 26.1 s | ~29 s | 23 MB |

**The implemented strategy is the third row.** The self-built engine is 10 s
more expensive than the tier it would protect, and buys an engine that no
mutation in this set can change.

The difference between rows three and four is one `cc` invocation (0.11 s, run
by `android-unit.sh` itself because the sandbox has no shim) and it is the
difference between a sandbox and a directory that only *looks* like one: the
copied shim carries `RUNPATH=<main checkout>/build`, so every test would load
the main checkout's engine. `tools/android-mutations.py` asserts this with
`ldd` on the first run and fails the tier if the resolved path is outside the
sandbox.

#### AND-2.1 The "copy the warm build" question

`frontends/android/app/build` is 38 MB in a checkout that has run
`assembleDebug` (9.8 MB after `testDebugUnitTest` alone). Copying it plus
`.gradle` into the sandbox, against copying neither:

| sandbox contents | copy | first run | 9 mutations | total |
|---|---|---|---|---|
| cold | 0.06 s / 32 MB | 3.22 s | 27.89 s | 31.17 s |
| warm (`app/build` + `.gradle`) | 0.06 s + 0.05 s / 33 MB | 3.44 s | 26.37 s | 29.86 s |

**Not worth it.** Copying the warm build costs 0.05 s and changes nothing a
run can measure; the 1.3 s difference is inside the run-to-run spread (27.9 s
and 26.1 s for the same configuration elsewhere in this document). The reason
is `frontends/android/gradle.properties:4`, `org.gradle.caching=true`, plus a
30 MB `~/.gradle/caches/build-cache-1`: a first run in a directory that has
never been built costs **3.22 s**, against 4.41 s for a warm one in the same
tree. The build cache already does the job a warm copy would.

That also retires the assumption behind `--rerun-tasks`: it forces the whole
graph to re-run, so the cold/warm distinction is nearly worthless here.

---

### AND-3 What isolation costs, separated from the time

Measured, same conditions, alternating, warm:

| strategy | runs | mean |
|---|---|---|
| in-tree | 26.84, 28.07, 28.35, 29.43, 29.73 | **28.5 s** |
| sandbox | 27.66, 28.24, 28.72, 29.16, 29.96 | **28.5 s** |

**Isolation is free.** The sandbox and the working tree cost the same to the
noise floor. The 3–4 s by which both exceed the old shell version (24.7 –
25.6 s) is not the sandbox — it is the **baseline run** added in §4.1, which
both strategies pay.

So the answer to "does the sandbox bring the tier below its current time while
isolating it" is: **no, it does not go faster, and it does not go slower.**
What it changes is that `android-mutations` is no longer `RUN_SERIAL`.

#### AND-3.1 Concurrency, measured

| configuration | wall | outcome |
|---|---|---|
| `android-mutations --strategy sandbox` alone | 37.77 s | pass |
| sandbox tier ‖ `engine-android-e1` (in-tree, same Gradle project) | 31.04 s | both pass |
| two sandbox tiers at once | 39.33 s | both pass |
| `ctest -j2 -R '^(android-mutations\|frontend-mutations)$'` | 33.15 s (sum 66.16 s) | both pass |

A Gradle daemon serves two projects at once, and two concurrent sandboxes cost
about 1.5 s over one — the second tier is nearly free. `RUN_SERIAL` is dropped
in `CMakeLists.txt`; the change is confined to the `android-mutations` test
properties and its comment.

Note that `engine-android-e1` keeps `RUN_SERIAL`: it builds in the shared
checkout and has no strategy. With ctest, a `RUN_SERIAL` test runs *alone*, so
the tier still cannot overlap it — `ctest -R '^(android-mutations|engine-
android-e1)$' -j2` took 31.65 s, exactly the sum. What `RUN_SERIAL` bought was
protection against *other worktrees and sessions*, not against this suite.

#### AND-3.2 The whole suite, which is what the flag was costing

Full `ctest -j16`, 57 tests, same worktree, both configurations:

| | suite total | the tier's own time |
|---|---|---|
| base, `RUN_SERIAL TRUE` | **78.84 s**, 79.69 s | 25.75 s, 26.37 s |
| sandbox, no `RUN_SERIAL` | **53.99 s**, 54.07 s, 54.68 s | 35.58 s, 45.52 s, 45.73 s |

The tier itself gets **slower** — 26 s to 45 s — because it now shares a
saturated 16-core box with `frontend-mutations` and the D3 GTK tests instead of
running alone. The suite gets **25 s faster**, about a third, because it is no
longer waiting for a test that could have been overlapping all along.

This is the whole argument for the change, and it is not visible in the tier's
own runtime. Anyone reading "the tier went from 26 s to 45 s" and stopping
there has measured the wrong thing.

(`data-selfcheck` fails on the base as well and is unrelated;
`modes-corpus-selfcheck` skips for want of a corpus.)

---

### AND-4 Two defects found while measuring, both of which made the tier green while measuring nothing

#### AND-4.1 A skip was counted as a catch

The old script ran `if android-unit.sh; then SURVIVED; else caught; fi`.
`android-unit.sh` exits **77** when there is no JDK, so on such a host:

```
$ JAVA_HOME=/nonexistent ./tools/android-mutations.sh
  caught: the caps option is never fed to the engine
  ... (nine times)
PASS: 9 caught by tier E1, 1 recorded as known gaps, all as expected
EXIT=0     elapsed 0.31 s
```

(The tenth line is `one tap starts two recognisers`, planted as
`expect_caught=False` on 2026-10-10 — a re-plant of the real defect as it shipped,
which the unit tier cannot see because `start()` needs a Context and the
suite is a plain JVM with no mocking library. See `tools/android-mutations.py`.

`CMakeLists.txt` registers `SKIP_RETURN_CODE 77`, which could never fire
because the script never returned 77. This is `docs/D3-ROOT-CAUSE.md`'s shape
one level above the one `tools/android-unit.sh` was written to close: the
skip-loud check in the unit script is undone by its caller. Both strategies
now propagate 77 and the tier skips.

#### AND-4.2 A red baseline made every mutation look caught

The first version of the rewrite had the same hole in a subtler place. Given a
`gradlew` that builds nothing and exits 0, with no report on disk:

```
android-unit.sh rc=1  "FAIL: no test results at ..."
```

which the old script reads as *caught*, nine times, and reports `PASS`. That
checkout passes a neutered build.

The fix is an **unmutated run first**, and it is load-bearing, not
ceremony. On the same doctored checkout the tier now stops before planting
anything:

```
FAIL: tier E1 is already red with no mutation planted -- every 'caught' below
would be meaningless
```

Cost: one Gradle run, 2.9 s. Without it, a red checkout is indistinguishable
from nine working mutations.

#### AND-4.3 The report is deleted before every run

`android-unit.sh` audits
`frontends/android/app/build/test-results/testDebugUnitTest` and fails when
zero tests ran or any were skipped. That audit is only worth something if the
directory holds *this* run's report. Measured, with a stale all-green XML on
disk and a `gradlew` that builds nothing:

| | result |
|---|---|
| `android-unit.sh` alone, stale report present | `PASS: 44/44` |
| `_run_unit` (wipes first), stale report present | `FAIL: no test results`, and the stale XML is gone |
| `_run_unit`, real build | `PASS: 44/44` |

So `android-unit.sh`'s skip-loud check **is** defeatable by a stale report on
its own — `--rerun-tasks` is what saves it, and only when Gradle actually runs.
Deleting the directory first makes "green because it read a stale report"
impossible: a run that produces nothing fails loudly instead.

Note the direction of the first row. With a stale report present the tier
reports *survived* and goes red, so the pre-existing tier was not exploitable
that way — the exposure was the reverse (§4.1, §4.2). The wipe closes it
anyway, because it costs a `rm -rf`.

---

### AND-5 A pattern file nothing referenced (closed 2026-12-19)

At the 2026-10-10 measurement `tools/android-mutations/voice-double-start` was
on disk and referenced by no tool, test, or document, and the tier planted the
other nine and not this one. It is now planted in `MUTATIONS` with
`expect_caught=True`: `VoiceSession.forStartTest` exposes the permission-gate
and path-picker seams, and `VoiceSessionTest` drives `start()` itself, so the
double `startInProcess()` call is caught. The measurements below are kept as
the historical record of the gap.

Measured, in a sandbox, with the mutation applied:

```
applied: True
tier E1 rc=0 -> SURVIVED    PASS: 44/44 tier E1 tests ran and passed
```

So it is a **second** mutation that no test catches — the same category as the
flush/commit swap, which `tools/android-mutations.py` names in a comment
precisely so it is not quietly omitted.

**This is recorded, not decided.** The harness's own stated principle is that
naming an uncaught mutation is better than omitting it silently, and that
principle currently has an exception nobody wrote down. Options that follow —
plant it as `EXPECTED-TO-SURVIVE`, delete the file, or document it in
`docs/DESIGN-FRONTEND.md` Part B next to §5.1's flush/commit entry — are the
maintainer's to pick. The measurement above is the same shape as the one
`DESIGN-FRONTEND.md` Part B §5.1 already records for flush/commit, so the
documentation route is the closest fit; that is a recommendation, and the
ruling is not this document's to make.

---

### AND-6 What this document does not settle

- **The 43.64 s figure.** Not reproducible here (24.7 s warm, 34.1 s cold).
  Whichever host produced it, the *relative* comparison in §2–3 was measured
  with both arms on this one.
- **The staleness of the copied engine.** The sandbox tests the main build's
  `libhunmin.so`, the same binary the in-tree tier tests, copied rather than
  referenced. No mutation in this set can change C code, so it cannot matter
  today. A future mutation that touches `hunmin-jni.c` or the core would test
  a stale engine unless the tier gains a cmake build (9.1 s). The trade is
  named, not resolved.
- **`engine-android-e1` is still `RUN_SERIAL`**, for the same structural
  reason this tier was, and nothing here changes it.


## TST — Test framework migration (decided: option 1b)

### TST-0 The premise, checked first

Each premise in the issue body was re-verified against this tree before being
relied on.

1. **"No external test-framework dependency anywhere" — verified.**
   `grep -rni -E 'gtest|gmock|googletest' CMakeLists.txt frontends/tsf/
   libhunmin/tests/ frontends/fcitx5/` → 0 hits (2026-10-19, base 5d4206d).
2. **"Engine: hand-rolled `check()`/`expect_str()`" — verified, with a line
   correction.** The pair sits at `libhunmin/tests/commit-text-test.c:23-38`
   (16 lines including the `static int failures` counter), not 22-33. Three C
   executables carry 63 assertion sites total: 28 in commit-text-test.c,
   11 in process-key-test.c, 24 in candidate-tables-test.cpp.
3. **"mock-tsf.h, ~643 lines" — corrected: 658 lines** at base 5d4206d. The
   tier-F1 C++ surface is also wider than the issue's framing (mock + trace
   runner): five files totalling about 2,390 lines, of which the mock is 658
   and the runner is 480. Three files each re-define the same `CHECK` macro
   (tsf-candidate-test.cpp:58, tsf-config-test.cpp:58, tsf-settings-test.cpp:42)
   with 139 `CHECK(` call sites between them (70 + 44 + 25);
   tsf-datadir-test.cpp asserts by exit code with no shared macro, and
   trace-emit.cpp emits traces instead of asserting.
4. **"fcitx5: same trace-emit.cpp pattern" — verified,** plus three more
   runner executables (testhunmin.cpp, testhunminui.cpp, testlanguagedetect.cpp)
   with 5 / 69 / 35 assertion sites, registered as `engine-d1-fcitx5`,
   `engine-d1-language-detect`, `engine-d2-ui`.
5. **"Android: JUnit, outside C++ scope" — verified** (9 `.kt` files under
   `frontends/android/app/src/test`). Nothing below touches it.
6. **"gmock brings no COM QI support; the QI/vtable plumbing stays
   hand-written either way" — verified by inspection.** The mock's
   `QueryInterface` implementations are hand-written per interface
   (mock-tsf.h:76, 152, 189, 252, ...); gmock's model mocks ordinary C++
   classes and has no COM `IUnknown` machinery, so under any framework option
   that plumbing remains manual.
7. **A premise the issue did not state, which the tree forces:** the engine
   public header already carries `extern "C"` guards (libhunmin/include/hunmin.h:10),
   so compiling the C engine tests under a C++ framework requires no header
   retrofit. The "C/C++ split" cost in option 1 is a build-mode decision, not
   an API change.
8. **Another unstated premise:** the tree already vendors a third-party
   dependency — `third_party/cJSON` (MIT, recorded at debian/copyright:65-68,
   "distributed unmodified"), compiled into four targets. The mechanics option
   1 needs (vendored source, per-directory licence recording) are an exercised
   practice here, not a novel pattern.

### TST-1 What "the suite" is here

`ctest -N` on this host (configured without `ANDROID_HOME`) registers 52
entries; the workspace-documented 55 includes the unit tier, which registers only
when the Android SDK is found at configure time. Of those 52, most are
data- or script-driven gates (31 data-driven golden entries
(`ls tests/golden/*.jsonl | wc -l`), the schema/lint/docs gates, the android
tiers). **A C++ test framework migrates assertion code, not those entries.**
The migration surface is the hand-written assertion code:

| surface | code | assertion sites | ctest entries (this host) |
|---|---|---|---|
| engine C executables | 3 files, C | 63 | 3 |
| tsf tier-F1 runners + COM mock | 5 files, ~2,390 lines | native gtest EXPECTs + exit-code + trace emission | 4 (3 per-trace + 1 executable; the four groups merged 2026-10-19) |
| fcitx5 runners | 4 files | ~111 | 3 |

Three assertion shapes coexist: the C `check()`/`expect_str()` pair, the TSF
per-file `CHECK` macro (defined three times), and exit-code-only files. A
framework would replace the first two shapes; the third (tsf-datadir-test)
could adopt either the shared macro or a framework with no behaviour change.

The property that makes tier F1 correct is **not an assertion at all**: it is
the differential comparison `tools/trace-check.py` performs between the
runner's emitted trace and the tier-A expectations carried in each
`.trace.in` file. No framework produces this by itself; every option below
keeps `trace-check.py` and the `.trace.in` contract intact.

### TST-2 The options, measured

Figures measured on this host this session; the spike lived entirely in the
scratch directory (`$TMPDIR/googletest-1.17.0`), not in the repo.

#### Option 1 — GoogleTest + gmock, vendored

- **Dependency weight, measured:** the v1.17.0 release tarball is 885,595
  bytes; the unpacked tree — what a vendored commit actually carries — is
  4,095,045 bytes (~3.9 MiB). The issue's "order-of-magnitude
  ~1 MB" describes the tarball; the tree is ~4 MB.
- **Both toolchains compile it, measured:** llvm-mingw (Ninja) builds
  gtest + gmock + both `_main` libraries in 4.3 s, exit 0. VS 2022 x64
  (Release) configures in 7.4 s and builds in 19.9 s, exit 0, with one benign
  MSB8029 warning caused by placing the build under the system temp directory
  (the spike's scratch location), not by gtest. These are per-toolchain
  figures, not additive — a build tree pays only its own. For scale: the
  repo's full build under llvm-mingw/Ninja (engine, sim, tools, tests — 35
  steps) is 1.9 s, so the Ninja-side gtest cost is about three times the tree
  it joins; the MSVC Release figure is a dev-host shape, and the linux CI
  job's compiler is not measured here (the Ninja figure is the closest proxy).
- **Per-case ctest spawn overhead, measured:** a scratch binary of 20 trivial
  cases, registered via `gtest_discover_tests`, runs 0.595 s under `ctest`
  (20 process spawns) and 0.052 s as a single process — **~27 ms per spawned
  case** on this host. Against the 30 s inner-loop budget, spawn overhead is
  irrelevant at today's granularity (52 entries) and becomes the binding cost
  only if registration granularity explodes to about a thousand cases (for
  scale: the largest golden file alone carries 401 lines of expectations, so
  per-case registration of goldens — which nobody proposes — would spend the
  budget on its own).
  Registration shape, not framework choice, is the budget lever.
- **A host friction, measured:** `gtest_discover_tests` executes the test
  binary at build time; an llvm-mingw-linked binary without `-static` cannot
  launch outside the toolchain's PATH (its runtime DLLs do not resolve) and
  discovery fails with "Error running test executable". With `-static` (or
  the toolchain bin on PATH) discovery works. Linux CI is unaffected; on this
  host, per-case discovery needs one of the two.
- **gmock vs the COM mock:** the QI/vtable plumbing stays hand-written
  (premise 6). gmock's matchers would buy assertion introspection over the
  mock's interaction records that the current printf-style CHECKs do not
  have — the "where a mock pays" part of the request. What it would replace
  first is not the COM plumbing but the three duplicated CHECK macros and
  their 139 sites.
- **C engine tests:** compilable as C++ (premise 7). Sixty-three sites across
  three files map to TEST/EXPECT macros 1:1, or stay hand-rolled if the
  ruling scopes the framework out of C (option 2).

#### Option 1b — the same, fetched at configure time (FetchContent)

The issue disqualifies this with "FetchContent is disqualified: CI cannot
fetch dependencies while the billing failure stands, issue #102". Checked:
the billing failure is real (every CI job dies in ~3 s at billing, so a
configure that fetches cannot be verified on CI today) — but it is a
transient account state, not a property of the mechanism. Measured on this
host, the mechanism itself has two shapes:

- **URL form — fails out of the box here, measured.** cmake's bundled
  downloader rejects GitHub's certificate chain ("SSL peer certificate or
  SSH remote key was not OK ... certificate signer not trusted") where
  git-bash curl succeeds; configure dies at 2.1 s. Content integrity would
  still be pinable (`URL_HASH SHA256=65fab701...` of the v1.17.0 tarball),
  but the default path needs `CMAKE_TLS_CAINFO` pointed at a working CA
  bundle or verification disabled.
- **GIT_REPOSITORY form — works, measured.** A fresh configure including the
  clone of v1.17.0 takes 7.2 s (git's own TLS, unaffected), builds green,
  and its 20-case spike passes in 0.35 s. The same `-static` discovery
  friction as option 1 applies; the acquisition method does not change it.

What stays different from vendoring once billing clears, beyond the fetch
step: a configure without network cannot build the tree (a vendored checkout
is complete by definition); every fresh CI runner repeats the 7.2 s fetch;
and the tree's one existing third-party dependency is vendored (cJSON), so
FetchContent would introduce a second acquisition pattern whose licence
recording (fetched copy under `_deps/`) does not fit debian/copyright's
`Files:` globs — a packaging note, since gtest is test-only and ships in no
binary.

#### Option 2 — GoogleTest for the C++ frontend tiers only

Touches 10 of the migration-surface entries (7 tsf + 3 fcitx5); the 3 C
executables keep the 16-line `check()`/`expect_str()` pair. Same dependency
weight and toolchain measurements as option 1. The C tier's remaining
hand-rolled shape stays a shape (three shapes become two).

#### Option 3 — Catch2 / doctest

Same C++-only reach as option 2 with a lighter dependency (amalgamated
header). **Not measured on this host** — only gtest was compiled this
session; the figures above must not be extrapolated to them. Neither has a
CTest module of gtest's maturity (doctest ships `doctest_discover_tests`,
Catch2 has its own CMake integration), and neither offers something this
tree needs that gtest lacks; gmock's matchers have no equivalent in doctest.

#### Option 4 — keep hand-rolled everywhere

Zero new dependency, zero migration cost; the cheapest shape measured (the
single-process runner at 0.052 s for 20 cases). What it does not buy: one
assertion idiom across the three shapes, the duplicated-CHECK collapse, and
matcher-level introspection on the COM mock's interaction records.

#### What would change the answer

- **If the ruling wants one assertion idiom and the CHECK duplication gone**,
  the framework cost is ~3.9 MiB vendored and two toolchain builds that are
  already measured cheap; the deciding residual is whether the C tier
  migrates too (option 1 vs 2).
- **If the 30 s inner-loop budget is the binding constraint**, it binds on
  registration granularity, not on the framework: keep one ctest entry per
  binary under any option and the measured overhead is ~ms, not seconds.
- **If tier-F1 correctness ever needs richer interaction introspection**, that
  is gmock's matcher layer — and it layers on top of the hand-written COM
  plumbing either way; it is not a reason to switch framework candidates.
- **If billing clears and offline configure is never a scenario**, the
  ~3.9 MiB vendored tree stops buying much: the residual differences are the
  measured 7.2 s cold fetch per fresh configure and hermeticity of the
  checkout, not build cost (the framework compiles either way).
- **Nothing above is verifiable on CI today**: the GitHub Actions jobs fail
  at billing level (issue #102), so toolchain and budget verification is
  host-measured until that clears.

### TST-3 Summary

| option | new vendored tree | C engine tier | tsf tier-F1 | fcitx5 | ctest entries at risk | measured toolchain cost |
|---|---|---|---|---|---|---|
| 1 gtest+gmock vendored | ~3.9 MiB | migrates (63 sites) | migrates CHECK sites; QI stays manual | migrates | 10 | 4.3 s (Ninja) or 19.9 s (MSVC) per fresh build tree, not additive |
| 1b gtest+gmock via FetchContent | none in-tree; ~3.9 MiB under `_deps/` per configure | migrates | same as 1 | migrates | 10 | same builds + 7.2 s cold fetch per fresh configure (URL form fails TLS here) |
| 2 gtest, C++ tiers only | ~3.9 MiB | stays hand-rolled | same as 1 | migrates | 7 | same as 1 |
| 3 Catch2/doctest | lighter, not measured | C++-only reach | same reach as 2 | migrates | 7 | not measured here |
| 4 keep hand-rolled | none | unchanged | unchanged | unchanged | 0 | 0 |

The chosen row is **1b**. Under every option: `trace-check.py` and the `.trace.in` differential
contract stay; the 31 data-driven golden entries and the lint/schema gates
are untouched; the registered-entry count cannot shrink below the 3 + 4 + 3
code-driven entries listed in §1 (each hand-rolled binary maps to at least
one framework case). Amended 2026-10-19, post-ruling: the four TSF runner
entries merged into one executable at the maintainer's direction, so the
option-1 surface 13 became 10 and the MSVC-tree registered count 59 became
56; the never-shrinks gate holds against the merged shape.

### TST-4 Provenance

- Tree state: base 5d4206d, worktree
  `C:/Workspace/hunmin/ci-test-framework-migration-google-test-gmock-wh`,
  clean at start; this branch changes `docs/` only.
- `grep -rni -E 'gtest|gmock|googletest' CMakeLists.txt frontends/tsf/
  libhunmin/tests/ frontends/fcitx5/` → 0 hits.
- `wc -l` on the five tier-F1 files (2,390 total; mock-tsf.h 658).
- `ctest --test-dir build-mingw -N` → 52 entries (llvm-mingw configure,
  no `ANDROID_HOME`; 55 with the unit tier per the workspace record).
- `ls tests/golden/*.jsonl | wc -l` → 31; `wc -l tests/golden/ref-dubeolsik.jsonl`
  → 401 lines.
- Googletest v1.17.0 tarball downloaded to scratch: 885,595 bytes;
  unpacked 4,095,045 bytes. Compiled with llvm-mingw (Ninja, 4.3 s, exit 0)
  and VS 2022 x64 Release (19.9 s, exit 0) — both from the scratch tree,
  never added to this repo.
- Spawn-overhead spike: 20-case scratch binary, `gtest_discover_tests`
  registration, `time ctest` 0.595 s vs `time` direct run 0.052 s; discovery
  without `-static` reproduced the launcher failure, with `-static` it passed.
- FetchContent variants (scratch): URL form failed TLS at 2.1 s (exact error
  quoted in §2); GIT_REPOSITORY form configured fresh in 7.2 s incl. clone,
  built green with `-static`, 20 cases in 0.35 s. Tarball sha256
  65fab701d9829d38cb77c14acdc431d2108bfdbf8979e40eb8ae567edf10b27c recorded
  for a future URL_HASH pin.
- Proportion anchor: `time cmake --build build-mingw` (fresh configure, same
  worktree, 35 build steps) → 1.9 s, exit 0.
- Read-but-not-executed (named so they are not mistaken for measurements):
  Catch2 and doctest builds on this host; gmock matcher behaviour against
  the COM mock's interaction records; anything CI-side (jobs fail at billing,
  issue #102). If a framework ever lands, building it as a repo target and
  running it in the cheap tier would turn these host-side figures into
  in-tree ones.


## IC — IC input: the case-encoding `ch` (decided: option B)

### IC-0 The maintainer's stated premise, checked first

The wording (issue #87 quotes it verbatim from the 2026-10-17 milestone C
session):

> libhunmin engine is case sensitive in current implementation. it would be
> better to receive ascii code and to transmit strings., but some env does
> not support it in my knowledge - check by yourself.

The issue body already carried a check. It was re-measured before being
relied on, and one part is wrong in a way that matters for the ruling.

1. **The engine's only key input is the case-encoded char — verified.**
   `hunmin_ic_process(hunmin_ic*, uint32_t ch)` (`libhunmin/include/hunmin.h:65`,
   implemented at `libhunmin/src/ic.c:594`) is the sole entry point. The ABI
   symbol list under `libhunmin/tests/abi/symbols.txt` carries **22** defined
   symbols, and it is the only `hunmin_ic_process*` among them. There is no
   call arriving as a virtual key with an explicit modifier state, and no
   per-call strings-in for composition (the one text-in exists —
   `hunmin_ic_commit_text` — and is a deliberate pass-through that does not
   touch the jamo pipeline, per the invariant 5 and
   `libhunmin/tests/commit-text-test.c`).

2. **"the tier-A goldens and the conformance corpus encode that convention
   event-by-event" — corrected, and the correction shrinks the regen story.**
   Only the tier-A goldens record `{"in": {"ch": "5"}}`-shaped events
   (`ls tests/golden/*.jsonl | wc -l` → 31 files; `grep -h '"in"'
   tests/golden/*.jsonl | wc -l` → 4243 event lines). The tier-C conformance
   corpora are deliberately at the **native-event level with an explicit
   modifier field**, which is the whole reason tier C exists
   (`docs/trace-spec.md:10-19`): `{"keysym": k, "mods": m}` for x11 (118
   files, 3863 events), `{"vk", "scan", "mods"}` for win32 (2 files, 52
   events), `{"keycode", "mods"}` for android (15 files, 35 events).
   The translation into the case-encoded `ch` happens *below* tier C, in the
   per-platform runners — for win32 the TSF mock injects the `mods` bit into
   `GetKeyState` (`frontends/tsf/test/trace-emit.cpp:49-57, 313-314`) so the
   shifted row is tested through the adapter's own synthesis path. So an
   appended entry point does **not** invalidate the corpora; the double regen
   implied by "changing the input shape is a golden + corpus regen" is a
   measure of the *replacement* option (§2-D) only.

3. **The fragility claim — verified, and sharpened into a duplication
   measurement.** The TSF mock harness has no `ToUnicode`-style layout
   synthesis, so `frontends/tsf/src/tsf.cpp` hand-rolls the VK → character
   mapping including the shift half (`tsf.cpp:483-530`: VK_A…VK_Z with a
   `GetKeyState(VK_SHIFT)` bit, VK_0…VK_9 against a hardcoded
   `"0123456789"` / `")!@#$%^&*("` pair, and 11 `VK_OEM_*` pairs).

4. **The premise the issue did not state: the engine already owns a copy of
   the same US-QWERTY shift map.** At *data-load* time,
   `libhunmin/src/schema_loader.c:30-35` (`shifted_of()`, built from the committed
   `BASE[]` / `SHIFTED[]` tables at `schema_loader.c:18-28`) maps each key's
   `{plain, shift}` halves onto the flat `keys[128]` table, placing the shift
   row at the shifted character's index
   (`schema_loader.c:487-493`: string "shift" → `code = shifted_of(plain_cp)`).
   So at measurement time at least three homes carried the same US-QWERTY
   knowledge:
   `schema_loader.c` (load-time), `tsf.cpp` (hand-rolled, runtime), and
   `frontends/android/…/HunminKeyRegistry.kt` (generated by
   `tools/keymap-fixture.py`, which is ctest `keymap-fixture`); the fcitx5
   adapter buys its mapping from the host XKB resolve instead
   (`docs/DESIGN-FRONTEND.md` Part B A1) and then *undoes* one case at the
   adapter for CapsLock (`hunminadapter.cpp:326-330`,
   `frontends/fcitx5/src/hunminadapter.cpp`).
   **Correction 2026-10-19 (issue #106):** the `tsf.cpp` runtime home is
   gone — the adapter passes the unshifted base + the Shift bit to
   `hunmin_ic_process_key` (`hunmin.h:84`) and the loader's map selects the
   row. Two homes remain (`schema_loader.c`, the generated `HunminKeyRegistry.kt`),
   both fenced. The same correction fixes this section's own stale citation:
   the mapping this document measured as "`tsf.cpp:483-530`" lived at
   `tsf.cpp:1228-1281` on master `198ea15` — the line range quoted here had
   drifted from the tree before the migration deleted it.

### IC-1 What "case sensitive" actually carries (measured)

The layout JSON is authored **per physical key, with both rows explicit**
— no uppercase-row trick in the data:

```
libhunmin/data/layouts/sin3-p2.json
  "q": {"plain": …, "shift": …}     -- and there is no "Q" entry at all:
  "1": {"plain": …, "shift": …}     -- the keys object names base characters only
  (dubeolsik.json is the same shape: "q" → {"shift": "ㅃ", "plain": "ㅂ"})
```

`python3 -c …` over the shipped layouts: sin3-p2 has 47 key entries and
dubeolsik 26, zero of them uppercase keys. **Corrected 2026-10-18 (issue
#105 migration): an earlier revision of this snippet showed `"Q" => null`
placeholders and a dubeolsik "q" row of ㄲ/ㄷ, and neither matches the
shipped files** — no layout's `keys` object names an uppercase or
shifted-punctuation character at all (dubeolsik's q is ㅂ plain / ㅃ
shifted; the uppercase `"H"`/`"W"` strings in the two sin3-p2 files are
`flags` overrides, the 전처리수식 set_option keys, not keys entries). The
uppercase indexes of the runtime `keys[128]` table are purely the loader's
materialisation — the loader puts the shift row at the shifted character's
index — so `docs/DESIGN-FRONTEND.md` Part B A2's "layouts encode shift as
uppercase rows" describes that materialisation, not the authoring
convention. Saying "uppercase rows" as if the data had them is how a reader
ends up concluding a data-model change is required for an explicit-modifier
input; it is not (§2-A/B).

At runtime, the engine only reaches the layout through
`ic.c:624-627`:

```c
if (ch < 128) {
  hm_state st = {.D = ic->b.cho, …, .P = ic->caps, …};
  rv = hm_resolvev(&ic->L->keys[ch], st);
}
```

and the state the resolver sees carries **no case information whatsoever**:
`P` is the CapsLock *option* (`hunmin_ic_set_option(ic, "caps", …)`), `J` is
`supports_case && jung && jvar`. The case of `ch` is consumed entirely by
*table addressing* — the loader pre-split `{plain, shift}` onto
`keys[base]` / `keys[shifted_of(base)]`, so the case bit of the arriving
character is a **transport selector between two rows the data file already
names explicitly**. *(Verified by reading: `hunmin_internal.h:42-46` and
`ic.c:624-627`; `shifted_of` is injective over a–z and the 21 punctuation
base keys by inspection of `schema_loader.c:18-35` — its input space is exactly the
BASE keyspace of the layouts, and each shifted form is distinct there.)*

That is what makes the two conventions informationally equivalent, and it is
measured in the sense that the equivalence is a property of the shipped
tables rather than of any argument about keyboard layouts.

### IC-2 The options

Each states what it costs, what it gains, and what would change the answer.
Outward-facing costs are measured; opportunity costs are stated as such.

#### A. Keep the case-encoding contract (status quo)

**Cost: nothing.** What it leaves as measured residue:

- **The US-QWERTY knowledge in at least three homes.** `schema_loader.c` at load
  time; `tsf.cpp:483-530` at runtime (line range as measured then; see the
  2026-10-19 correction in §0-4 — the range was stale and #106 has since
  removed this home);
  `HunminKeyRegistry.kt` (generated, so
  its divergence risk is the generator drift the registry itself documents);
  the fcitx5 adapter partially from the host. They are fenced —
  `tools/keymap-fixture.py` asserts every key a layout can use has a native
  encoding on each platform, and win32 tier F1 replays the real adapter —
  but being fenced is what makes each new copy *additionally* correct, not
  *single-sourced*.
- **The case decision lives in the adapters.** Three of them each decide
  CapsLock-and-shift interaction on their own, and the Android one is where
  a CapsLock×Shift interaction already shipped wrong in an earlier revision
  (`DESIGN-FRONTEND.md` Part B A3': the revision ignored Shift under CapsLock).
  A second frontend of that shape would inherit the same decision to make
  rather than the made decision.
- **The engine-level composition has only one home today** — tier A
  exercises it, but only after the adapter's synthesis; the adapters'
  correctness beyond that is checked per platform by the corpora, which the
  tree already has.

**What would change the answer:** a second layout-less host adapter
appearing (e.g. another harness like the TSF mock), or a third copy of the
table needing maintenance without a generator.

#### B. Append an explicit-modifier entry point (dual convention, append-only)

The shape whose cost is measured here: `hunmin_ic_process_key(ic,
uint32_t base, uint32_t shift)` (exact signature is a spec detail; the
measured surface is the shape).

**Engine cost, measured against the current code:**

- The implementation is a small public wrapper: `ch = shift ?
  shifted_of(base) : base`, then the existing `hunmin_ic_process` body. The
  wrapper reuses the table the loader already uses — **no new US table, no
  data change** (§1), and no change to any expression/state machine.
- The reversed-contract edge case has to be specified, not invented: a
  `shift=1` on a base char with no shifted form, and a `base` character that
  *is already the shifted form* (e.g. a frontend whose host resolves the
  shifted character before the adapter sees the key — the fcitx5 case). The
  cheap faithful rule is "the char is treated as already
  resolved whenever `shifted_of(char)` is zero and the char is not a
  lowercase/base form", but the wording belongs in the ruling, in
  `docs/SPEC-P2.md` (engine interface) and `docs/DESIGN-FRONTEND.md` Part B.
- ABI: +1 symbol onto the 22 (append-only act, `nm` command in AGENTS.md;
  the `abi` test prints the command when it fails).
- Tier A: an equality test — for every shipped layout and every key row, the
  new call must commit/preedit *identically* to the legacy call — same
  commit, same preedit — which also pins the entry edge above. The
  precedent exists as `libhunmin/tests/commit-text-test.c`
  (ctest `engine-commit-text`); this shape is comparable in size.
- Tools: `tools/sim.c` needs a modifier-carrying key syntax so tier A can
  reach the new entry, and `tools/gen-conformance.py` keeps emitting the
  legacy shape unless a dialect wants both.

**Frontend cost per platform, if each migrates (both calls stay valid in the
dual period, so none of this is forced):**

| frontend | today | under B |
|---|---|---|
| fcitx5 (`hunminadapter.cpp`) | host-resolved keysym + adapter CapsLock undo | unchanged; keysym arrives pre-resolved, its case *is* the row selector. B offers it nothing to delete. |
| Android (`HunminKeyRegistry.kt` + adapter) | generated `(unshifted, shifted)` pairs; adapter computes the case under CapsLock×Shift (`engineChar`, the site of the earlier wrong case). | table keeps generating; the adapter passes `unshifted` + a shift bit and the `caps` option, deleting the CapsLock×Shift case matrix. The table stays either way — it is generated from the fixture. |
| Windows TSF (`tsf.cpp`) | hand-rolled VK→char incl. shifted forms | the switch keeps only the VK→base half; the shift column and the `GetKeyState(VK_SHIFT)` branching leave the adapter. **Shipped 2026-10-19 (issue #106).** |

**What B actually buys, stated exactly:** not "the frontend stops
synthesizing" (the VK→base table stays; only the case half and its
CapsLock×shift interactions migrate), but "the case endpoint (the thing
three adapters get to re-decide, one of which was wrong once) moves into the
engine — a single home, engine-tested without any host layout."

**Corpora effect, measured:** none. Tier C is at `(key, mods)` level already
(§0-2); both runners reach the engine through the legacy call unless a
runner *chooses* to migrate, which changes no recorded expectation.

#### C. Strings in ("receive ascii code and to transmit strings" — the strings half)

Measured rather than assumed, because the tree already has all the pieces:

- **Out is strings already**: `hunmin_ic_commit` /
  `hunmin_ic_preedit` / `hunmin_ic_flush` return UTF-8; the external-text
  pass-through `hunmin_ic_commit_text` accepts strings in, deliberately
  outside the jamo pipeline.
- **In-side strings exist only as tooling**: `tools/sim.c --keys/--batch`
  feeds a whole character string through `hunmin_ic_process` per char
  (`sim.c:320`) — and `tools/sin3p2-ksgen.py` used exactly that (BFS, with
  `hunmin-sim --batch` as oracle) to generate the win32/word corpus keys.
- **An ABI strings-in for composition cannot replace the event stream**
  without losing information: a string carries no modifiers and can express
  backspace only by re-embedding the `0x08` code — i.e. it would re-encode
  the same convention *inside* a string rather than removing it. Measured at
  the code level: `hunmin_ic_process` distinguishes exactly those two things
  today (`ic.c:599`, `ic.c:624`).

So the strings half of the maintainer's sentence is already true for output
and true-but-tooling-only for input; the input half of the ask reduces to
the case-encoding question, which is §2-A/B.

#### D. Full replacement of the convention (no dual period)

Everything B does, plus the tree's own history: the append-only rule exists
*for this*, and a two-call period is a pattern the tree already used once
(`hunmin_ic_commit_text` was appended beside `hunmin_ic_process`, never
replacing it). The replacement's extra cost is the regen the issue's check
named:

- tier-A goldens: 31 files, 4243 event lines under the `{"in": {"ch": …}}`
  shape; regen tooling is `tools/regen-goldens.sh`
- tier C: 118 + 2 + 15 trace files per platform, expectations recomputed by
  `hunmin-sim --trace` (`tools/gen-conformance.py`,
  `tools/trace-check.py --emit`).
- The mechanical cost is not the deciding one: `docs/trace-spec.md`'s
  gate is "Review diffs; never blind-accept" — the review burden is the
  cost an ABI append avoids entirely.

**What would change the answer:** an ABI-size pressure that makes the
22-symbol surface a problem — nothing measured today suggests it.

### IC-3 Summary

| option | ABI | data | tier-A goldens | tier-C corpora | engine LOC | adapters |
|---|---|---|---|---|---|---|
| A status quo | 0 | 0 | 0 | 0 | 0 | keep the case decision in three homes; one of them shipped wrong before |
| B append entry | +1 symbol | 0 | 0 | 0 | small wrapper over `shifted_of`; one equality test; one sim syntax | case half migrates where the adapter's speaker can be freed (Android, TSF); fcitx5 unchanged |
| C strings-in | n/a — output already strings; input already exists as pass-through + tooling | | | | | |
| D replacement | 0 net (same +1) | 0 | full regen, reviewed by hand | full regen, reviewed by hand | same as B | same as B |

C is listed for completeness of the maintainer's sentence, not as a live
candidate: as measured in §2-C the strings-in it would add already exists in
the two forms that can exist for it (pass-through text, and tooling
keystreams).

### IC-4 Provenance

- Host: Windows 11, reading pass over the tree at base `0b9e0e7`
  (branch `scobyseo/engine-question-replace-the-case-encoding-ch-inp`,
  worktree `C:\Workspace\hunmin\engine-question-replace-...`). The
  measurements are file reads, Python over the shipped JSON, and `grep`,
  not executables; nothing depended on a build.
- Changed files: `docs/IC-INPUT-OPTIONS.md` only — that was this section's own
  file until 2026-10-25, when the four options papers became this document. The
  parallel
  work on issue #86 (portable mingw suite, worktree
  `ci-portable-mingw-suite-on-the-windows-host-andr`) is a separate session;
  this branch deliberately leaves `docs/REMAINING-WORK.md`, `AGENTS.md` and
  every engine/frontend file untouched so the two sessions cannot collide,
  and no option above has been implemented here.
- Read-but-not-executed items, labelled: the injectivity of `shifted_of`
  and the case-is-transport-only-claim in §1 are verified from the code
  paths named there (`schema_loader.c`, `hunmin_internal.h`, `ic.c`), not by a
  binary run; if either turns out false the equivalence in §2-B's wrapper
  changes, which the proposed tier-A equality test would then measure as
  red before any frontend moved.
- Issue #87 stays open and decision-gated: closing it records a ruling
  only the maintainer can make.


## URM — Unregister mirror: the Start-menu shortcut and `RemoveLanguageProfile`

**Decided: option C** (the installer owns the Start-menu entry), ruled
2026-10-30; the implementation and its verification are in §URM-7, and the
elevated round that closes question 2 is recorded in §URM-4 (choosing E survives;
the residue is a per-user key nobody in the flow removes). The measurements that
produced both are unchanged below.
Issue #146 asks two questions about whether `DllUnregisterServer` is a complete
mirror of `DllRegisterServer`, and it named, for the first question, the single
fact that would change the answer: "whether the Inno Setup uninstaller deletes
the Start-menu entry". That fact is measured in §URM-1, and it did not read the
way the issue presumed — the uninstaller does delete a Start-menu entry, but a
different one, in a different folder, written by a different program.

### URM-0 The premise, checked first

The issue's own sentences, each re-measured against the tree and the host.

1. **"Registration writes `<Programs>\Hunmin IME 설정.lnk`"** — *verified as a
   path expression, corrected as a location.* The code asks for
   `FOLDERID_Programs` (`frontends/tsf/src/registration.cpp`, `SeamProgramsFolder`).
   `FOLDERID_Programs` is the **per-user** Start-menu folder
   (`%APPDATA%\Microsoft\Windows\Start Menu\Programs`); the all-users folder is
   `FOLDERID_CommonPrograms` (`%ProgramData%\…\Programs`). The installer writes
   to the all-users one. Both files exist on this host — see §URM-1.
2. **"pointing at the settings exe when it is deployed beside the DLL, else
   `rundll32 <dll>,HunminSettingsShow`"** — *verified, and measured live*: the
   installed shortcut's target is
   `C:\Program Files\Hunmin IME\settings-ui\hunmin-tsf-settingsui.exe`.
3. **"`DllUnregisterServer` deletes only two things"** — *verified*. The
   unregister tail is eight steps, no file operation among them:
   `UnregisterProfile`, `Unregister`, four `UnregisterCategory`, then
   `RegDeleteTreeW` on `HKLM\SOFTWARE\Microsoft\CTF\TIP\{CLSID}` and on
   `HKCR\CLSID\{CLSID}` — asserted verbatim by
   `TsfRegistration.UnregisterMirrorsEveryRegisteredArtifact`.
4. **"an unregister-then-move-the-checkout leaves a dead Start-menu entry that
   resolves to nothing"** — *corrected, narrower.* That is the checkout case
   only: with no `settings-ui` beside the DLL, the link is the `rundll32` form
   and its argument is the DLL's absolute path, so moving the checkout kills it.
   On an installed product the link carries the settings-exe path and survives a
   checkout move untouched; it dies at **uninstall** instead, when `{app}` goes.
   Both end dead; the trigger differs, and the second one is the shipped case.
5. **"the installer's uninstall path may already handle it (not measured
   here)"** — *measured, and the answer is "a different artefact"*. Inno's own
   uninstall log (`C:\Program Files\Hunmin IME\unins000.dat`, read as the list
   the uninstaller replays) records the all-users group directory
   `C:\ProgramData\Microsoft\Windows\Start Menu\Programs\Hunmin IME` and the
   `.lnk` inside it. The per-user path is **not** in that log: decoding the log
   and searching for `AppData` returns nothing. So the uninstaller removes its
   own entry and leaves the DLL's.
6. **"nothing calls `RemoveLanguageProfile`"** — *verified*: the issue's own
   command, `grep -c "RemoveLanguageProfile" frontends/tsf/src/registration.cpp`,
   returns 0.
7. **"Unregistering relies on `UnregisterProfile` + `Unregister` + the HKLM tree
   deletion"** — *verified, with one omission*: the HKCR CLSID tree is deleted
   too, and so are the four categories. The issue's list is the profile half.
8. **Premise the issue does not state, which binds both questions:**
   `docs/WINDOWS-TSF-REGISTRATION.md`'s "the HKCU SortOrder/Assemblies store is
   untouched: registration never writes it" is true for `SortOrder` and
   `Assemblies`, and **not** true of HKCU as a whole. `EnableLanguageProfile` is
   documented as enabling a profile "for the current user", and the `Enable`
   value is under **HKCU**, not HKLM — measured in §URM-2, and corrected in that
   document in this branch. So registration already writes one per-user key, and
   the mirror's HKLM tree deletion cannot reach it; whether `UnregisterProfile`
   removes it is the unmeasured half of question 2.

### URM-1 The two Start-menu writers, and the folder mismatch

| writer | code | folder | resolved path on this host | who deletes it |
|---|---|---|---|---|
| `DllRegisterServer` | `CreateStartMenuShortcut` (`registration.cpp`) | `FOLDERID_Programs` — **per-user** | `C:\Users\pc\AppData\Roaming\Microsoft\Windows\Start Menu\Programs\Hunmin IME 설정.lnk` (2198 bytes) | nothing, today — and since the 2026-10-30 ruling the DLL writes no `.lnk` at all (§URM-7) |
| the installer | `[Icons]` in `frontends/tsf/installer/hunmin.iss` | `{group}` = `{commonprograms}\{DefaultGroupName}` — **all users** | `C:\ProgramData\Microsoft\Windows\Start Menu\Programs\Hunmin IME\Hunmin IME 설정.lnk` (1109 bytes) | Inno's uninstaller — that path is in `unins000.dat`; the per-user one is not |

Both files were written in the same minute by the same install
(2026-10-29 22:11) and both target the same executable, so the one visible
effect on a machine with the product installed is **two Start-menu entries with
the same name** — one at the top level of Programs, one inside a `Hunmin IME`
folder. Measured by listing both folders; this is the state the maintainer's
own desktop is in now.

Three consequences — the first two measured, the third read from the code:

- **The uninstaller and the DLL are not two writers of one artefact** — they are
  two writers of two artefacts in two hierarchies. That is what settles the
  issue's deciding question: deleting the DLL's `.lnk` in `DllUnregisterServer`
  would not fight the uninstaller, because the uninstaller never touches that
  path.
- **Per-machine registration, per-user artifact.** Registration is elevated and
  writes HKLM/HKCR, but the shortcut lands in the profile of whoever ran
  `regsvr32`. A machine-wide install therefore gives the Start-menu entry to the
  installing account only; another account on the same machine gets none.
- **The DLL's shortcut is the only artefact in the flow whose read-side is a
  filesystem path a user may rewrite.** Renaming it is not detectable — the code
  recomputes the name and would write a fresh one, leaving the renamed one.

### URM-2 The registry surface question 2 sits on

Measured on this host with the 0.2.0 package registered
(`HKCR\CLSID\{…}\InprocServer32` → `C:\Program Files\Hunmin IME\hunmin-tsf.dll`).
The HKLM TIP tree holds 20 keys: the default `Hunmin`, `Enable = 1`, the four
category pairs under `Category\Category` and `Category\Item`, and

```
HKLM\SOFTWARE\Microsoft\CTF\TIP\{F2C70001-…-0001}\LanguageProfile\0x00000412
    IconIndex = 0x0
    …\{F2C70002-…-0002}   Description = Hunmin
                          IconFile    = C:\Program Files\Hunmin IME\hunmin-tsf.dll
                          IconIndex   = 0x0
```

The per-user halves, which the unregister flow does not read at all:

```
HKCU\SOFTWARE\Microsoft\CTF\TIP\{F2C70001-…-0001}\LanguageProfile\0x00000412\{F2C70002-…-0002}
    Enable = 0x1
HKCU\Software\Microsoft\CTF\SortOrder\AssemblyItem\0x00000412\{34745C63-…}\00000001
    CLSID = {F2C70001-…-0001}   Profile = {F2C70002-…-0002}   KeyboardLayout = 0
```

The calls involved, by their own documentation, one line each:

- `ITfInputProcessorProfiles::AddLanguageProfile` — "Creates a language profile
  that consists of a specific text service and a specific language identifier."
- `ITfInputProcessorProfiles::RemoveLanguageProfile` — "Removes a language
  profile." Its counter-call is `AddLanguageProfile`.
- `ITfInputProcessorProfiles::Unregister` — "Removes a text service from TSF."
  Its counter-call is `Register`.
- `ITfInputProcessorProfileMgr::UnregisterProfile` — "unregisters the text
  service and the profile", and its counter-call is the profile registration
  path this flow uses.

What the tree already settles, without an elevated round: **the HKLM language
profile cannot outlive the unregister flow**, because
`RegDeleteTreeW(HKLM\…\TIP\{CLSID})` deletes the whole subtree including
`LanguageProfile`. `RemoveLanguageProfile` therefore cannot add anything to the
HKLM side. What it could add — and what `Unregister`/`UnregisterProfile` may or
may not remove — is the **per-user** `Enable` value and the SortOrder slot.
Attribution needs the per-call evidence, not another mock: the log line each
call already writes (`hunmin-reg-debug.log`) plus a before/after snapshot of the
HKCU keys, in the elevated round
`tests/manual-checklists/tsf-unregister-cleanup.md` describes and #84 still owes.
That checklist was extended in this branch to snapshot the two keys above and
both Start-menu paths, because without them the round cannot answer either
question.

### URM-3 Question 1 — the surviving shortcut

**A — delete it in unregister (mirror the write).**
Cost: the seam gains a file operation. `HunminRegSeam` has seven entries and no
file delete; `IPersistFile` has no delete either, so the call is `DeleteFileW`
and tier F1 needs a double for it, plus a delete counter beside
`trace.shortcutSaves`. The path must be recomputed exactly as the write does
(`programs_folder` + the same name) so a hand-renamed link is left alone — a
rename is not detectable and would then be preserved, which is the honest
outcome. Gain: the one artefact registration creates without a mirror gets one;
`regsvr32 /u` on a checkout stops leaving a dead entry behind. Loss: an
unregister that runs on a never-registered machine now attempts a delete (it
must tolerate the absent file). What would change the answer: a decision that
the DLL should not write a shortcut at all (option C), which makes A moot.

**B — leave it, and let the documentation carry the asymmetry.**
Cost: zero code; the sentence already exists
(`docs/WINDOWS-TSF-REGISTRATION.md` §"The seam tier F1 drives"). Gain: nothing
but the record. Loss: the dead entry survives uninstall in its checkout form, and
the duplicate name survives while installed. What would change the answer:
nothing measured — B is the status quo restated, so it is the option the other
three are measured against.

**C — stop writing it from the DLL; let the installer own the Start-menu
entry.**
Cost: `CreateStartMenuShortcut` and the `rundll32` fallback leave
`DllRegisterServer`; the F1 tests that assert the save
(`TsfRegistration.TheStartMenuShortcutIsNeverRemoved`,
`…ARefusedShortcutSaveStillRegisters`) lose their subject and would be deleted;
`docs/WINDOWS-TSF-REGISTRATION.md`'s flow loses a step. Gain: one writer, one
artefact, in the hierarchy that matches per-machine registration. Loss: a
checkout-registered DLL (no installer) stops being discoverable, which is
exactly what the `rundll32` fallback was added for. What would change the
answer: evidence that the checkout workflow does not need the entry — this
branch did not measure a developer actually using it.

**D — keep writing it, but to `FOLDERID_CommonPrograms`, and delete in
unregister.**
Cost: A's seam work plus one constant, and the `{group}` name collision with
the installer's folder becomes visible in one place (either coincide into one
entry — impossible, the paths differ by a directory level — or stay two entries
until the installer's `[Icons]` entry is dropped). Gain: the entry matches the
per-machine registration and every account gets it; the duplicate at the top
level disappears if the installer's entry is dropped in the same change. Loss:
an all-users write needs elevation, which `DllRegisterServer` already has, but a
non-elevated `regsvr32` (the per-user dev registration path) would then fail to
write the shortcut at all instead of writing it to a folder it can reach. What
would change the answer: whether a non-elevated registration is a supported
path — measured today only in `frontends/tsf/register-tsf.bat`, which does not
elevate itself.

**Ruling, 2026-10-30 — "C"** (the maintainer's answer to the four options as
presented above; quoted verbatim, and the reason A was measured first survives
in §URM-1: the uninstaller never touches the DLL's path, so A would not have
been a second writer — C was chosen for the single-writer shape, not because A
was impossible). The implementation is §URM-7. A, B and D are not taken; D
remains the shape that would matter if a non-elevated registration ever needed a
Start-menu entry the installer cannot see.

### URM-4 Question 2 — `RemoveLanguageProfile`

**RULED 2026-10-31: option A.** The maintainer chose to delete the per-user
tree in `DllUnregisterServer` — implemented, tier F1 updated (three tree
deletions, HKCU last, and no deletion may name `SortOrder`), and measured
elevated: `LanguageProfile` exits 1 after `regsvr32 /u`, `SortOrder` and
`Assemblies` unchanged, the absent-state re-run still exits 0. The empty
`HKCU\…\CTF\TIP\{CLSID}` container stays: msctf creates it, not this
registration. The measurement text below is kept as it was written.

**E — status quo (not taken).** `UnregisterProfile` + `Unregister` + five category
unregisters + the two tree deletions. The HKLM side is provably covered by the
tree deletion (§URM-2). The per-user `Enable` and SortOrder slot are covered
only if msctf's own unregister calls do it — measured 2026-10-30: they do not
(§"Unregister state" in `docs/WINDOWS-TSF-REGISTRATION.md`), and the residue
reproduced on a clean Windows Sandbox image 2026-10-31
(`tests/manual-checklists/tsf-installer-fresh-vm.md` row 9b). Cost: 0. What
would change the answer: an msctf call that turns out to remove the per-user
value — the elevated round found none, and F does not remove it either.

**F — add `RemoveLanguageProfile` before `UnregisterProfile`.** Cost: one COM
call and one mock expectation; the unregister tail's asserted order changes from
eight steps to nine. Gain: the register side's `AddLanguageProfile` gets its
documented inverse, which is the *shape* the issue is asking about. Loss: the
checklist's own rule — "the mirror is exact, not more: do not add calls that
remove state registration never wrote" — and the risk of a call that removes a
profile `UnregisterProfile` already removed, which must then tolerate a failure.
What would change the answer: the round showing the `Enable` value or a profile
entry surviving E.

**G — decide only after the elevated round.** Cost: it is environment-bound and
owed from #84, so the lane is idle until an elevated session runs
`tests/manual-checklists/tsf-unregister-cleanup.md`. Gain: the answer becomes a
measurement of msctf rather than a reading of its documentation. What would
change the answer: nothing — the round is the discriminator, and the checklist
now names the per-user keys that make it decisive.

**Measured 2026-10-30, elevated — question 2 is answered, and not by
`RemoveLanguageProfile`.** The full rundown is
`docs/WINDOWS-TSF-REGISTRATION.md` §"Unregister state"; one line per finding:

- **E is sufficient on the HKLM side.** `Unregister` alone deletes the whole
  `CTF\TIP\{CLSID}` tree including `LanguageProfile`, and `UnregisterProfile`
  removes the profile's values. In a healthy cycle the four `UnregisterCategory`
  calls and the HKLM `RegDeleteTree` return `E_FAIL` / `0x2` — harmless
  redundancy kept for the partially-removed state, which the two-run edge
  exercises (`UnregisterProfile` → `E_FAIL` on an absent profile, `Unregister` →
  `S_OK`, `regsvr32 /u` exits 0).
- **F buys a shape, not a removal.** `RemoveLanguageProfile` returns `S_OK`
  against a present profile and removes nothing `UnregisterProfile` left behind;
  it returns `E_FAIL` when the profile is absent. It never touched the one
  artefact that does survive.
- **The residue is per-user.** `HKCU\SOFTWARE\Microsoft\CTF\TIP\{CLSID}\LanguageProfile\0x0412\{profile}\Enable = 0x1`
  is still present after `UnregisterProfile` + `Unregister` + `regsvr32 /u`.
  Registration wrote it (`EnableLanguageProfile`), so a literal mirror would
  delete it — nothing in msctf does, and no option here did. Deleting it means a
  `RegDeleteTree` on that HKCU subtree in `DllUnregisterServer`, which crosses
  the line the #84 boundary drew in the other direction ("registration never
  writes HKCU") — that premise is corrected in the registration document, and
  the choice is the maintainer's.

### URM-5 Summary

| option | `registration.cpp` | seam + tier F1 | `hunmin.iss` | docs | user-visible |
|---|---|---|---|---|---|
| A delete the DLL's `.lnk` | + a delete step in the unregister tail | +1 seam entry (file delete), +1 trace counter, 1 new assertion | — | asymmetry paragraph becomes "mirrored" | dead entry gone after `regsvr32 /u`; duplicate name while installed stays |
| B leave it | 0 | 0 | — | already recorded | dead entry after uninstall (installed case); duplicate name |
| **C installer owns it — DECIDED 2026-10-30** | − the shortcut step and the rundll32 fallback | − the Programs-folder seam entry, − the shell-link double, − two tests, + `RegistrationWritesNoFile` | — (the entry is unchanged; it is now the only one) | flow loses a step, the asymmetry becomes the ruling | one entry, one writer; checkout registration undiscoverable |
| D write to all-users + delete | A's delete + one constant | A's seam work | `[Icons]` entry becomes redundant if the names are unified | both documents change | every account gets the entry; one entry if the installer's goes |
| E status quo (Q2) | 0 | 0 | — | — | residue iff msctf leaves any |
| F add `RemoveLanguageProfile` | +1 call | unregister tail 8 → 9 steps | — | mirror list grows | none observable unless E leaves residue |
| G wait for the round | 0 until measured | 0 | — | checklist extended here | — |

### URM-6 Provenance

- Host: Windows 11, worktree
  `C:\Workspace\hunmin\tsf-is-the-unregister-mirror-complete-the-start`, branch
  `scobyseo/tsf-is-the-unregister-mirror-complete-the-start`, base `950490e`.
  The host carries the 0.2.0 package installed at `C:\Program Files\Hunmin IME`
  and registered, which is what makes the two-shortcut and registry
  measurements possible without an elevated round of our own.
- Commands as measurements: `ls` of both Start-menu folders; a Python read of
  both `.lnk` files' UTF-16 string tables for their targets; `reg query … /s` of
  the HKLM TIP tree, the HKCR CLSID tree and the HKCU CTF tree; a decode of
  `unins000.dat` searched for `AppData` (absent) and for `Start Menu` (the
  all-users pair); `grep -c "RemoveLanguageProfile"` in `registration.cpp`.
- Changed files: `docs/OPTIONS-MEASURED.md` (this section and the header table),
  `docs/WINDOWS-TSF-REGISTRATION.md` (the `Enable` hive corrected, the
  Start-menu asymmetry restated with the folder measured),
  `tests/manual-checklists/tsf-unregister-cleanup.md` (the per-user snapshot and
  the two shortcut paths).
- **Read but not executed, labelled:** the uninstaller's deletion is inferred
  from its own recorded uninstall log, not from running an uninstall; Inno's
  `{group}` resolution is the documented rule corroborated by the path in that
  log. The checkout case of premise 4 and the non-elevated registration path in
  option D are read from code and from `register-tsf.bat`, not driven.
- Deliberately untouched: `docs/REMAINING-WORK.md` and `AGENTS.md` (shared
  mutable files, and the board rows for this issue are the maintainer's to flip
  at close), `frontends/tsf/src/registration.cpp` and the tier-F1 tests — no
  option here has been implemented.
- Issue #146 stays open and decision-gated: closing it records a ruling only the
  maintainer can make, and question 2 additionally needs the elevated round.

### URM-7 The ruling as implemented (option C)

What left the registration flow, all of it found by following the ruling rather
than by choosing extra work:

- `CreateStartMenuShortcut` and its call in `DllRegisterServer`
  (`frontends/tsf/src/registration.cpp`), with the `rundll32
  <dll>,HunminSettingsShow` fallback it carried. `HunminSettingsShow` stays
  exported — the interim dialog is still reachable, and `ITfFnConfigure` runs the
  settings exe through `settingspath.cpp`.
- The `programs_folder` seam entry (`frontends/tsf/src/registrationseam.h`): the
  seam reaches outside the process three ways now, not four, because the flow
  writes no file. Its platform double, and the mock's
  `IShellLinkW`/`IPersistFile` class, went with it.
- `hunmin_tsf_settings_exe_in_dir` (`settingspath.h/.cpp`): its only caller was
  the shortcut builder, so the header no longer exports it. The resolver
  `hunmin_tsf_settings_exe_find` is unchanged and still serves the langbar and
  `ITfFnConfigure`.
- The two tests that asserted the save
  (`TsfRegistration.TheStartMenuShortcutIsNeverRemoved`,
  `…ARefusedShortcutSaveStillRegisters`), replaced by one that pins the ruled
  shape positively-when-absent: `TsfRegistration.RegistrationWritesNoFile`
  asserts zero `CoCreateUnknown` activations around a register+unregister cycle,
  and the doubles record that event for any CLSID they do not model — so a shell
  link re-added to the flow fails a test instead of silently rebuilding a
  shortcut.

Verification, on this host: MSVC (`Visual Studio 18 2026`, x64) —
`hunmin_static` built, the tree reconfigured, `tsf-test` and `hunmin-tsf` built,
`ctest --test-dir build-msvc -C Release -L tier-F1` runs the tier, and
`tsf-test.exe --gtest_filter='TsfRegistration.*'` is green (5/5). The `tsf-test`
ctest entry is red on this build tree at BASELINE too: 15 `CandidateTest` cases
fail identically with the change stashed (measured by rebuilding from the
stash), so that red is the tree's, not this ruling's.

What the ruling does NOT settle: a checkout-registered DLL (no installer) now
writes no Start-menu entry at all, which was option C's named loss and is
recorded, not hidden. And question 2 (§URM-4) is untouched — nothing here calls
`RemoveLanguageProfile`.

---

## HEK — the Han/Eng key as a modifier: can each environment deliver it?

**Measurements only. No option is recommended here, and the compound press's
action is not decided here** (that is SPEC-MODES §MODES-key-assignment, issue #159). This section
prices the *key shape* the KEY-ASSIGN question needs — the Han/Eng key held while a
second key arrives — in each frontend environment, and records what the Windows
frontend now does with it.

**Answered later the same day (2026-10-31), so read §HEK-4 with this in hand:** the
maintainer ruled for **modifier + 한/영** — shape **B** below — as the default, on all
three frontends, with the composition remappable in the config dialog
(`docs/SPEC-MODES.md` §MODES-key-assignment; `wiki/decisions/2026-10-31-han-eng-modifier-compound-special-functions.md`;
the assignment itself is priced in §KEY-ASSIGN-3). The TSF change shipped by this section's branch
implements shape **A** — the Han/Eng key itself held, single press settled on release.
Under B no frontend needs that arming to express the assignment, and it carries the
behaviour deltas §HEK-3 lists (toggle on the release, auto-repeat re-arms, a typed key no
longer toggles first), so whether to keep A as well is a decision and not a remainder.
It is recorded here, not reverted.

Produced 2026-10-31 on branch
`scobyseo/modes-ruling-the-han-eng-key-assignment-e5-singl` off `cc65c62`, on the
Windows 11 dev host. `docs/REMAINING-WORK.md` and `AGENTS.md` are untouched
(parallel sessions own them).

### HEK-0 The premise, checked first

The maintainer's words, verbatim:

> han/eng key as modifier. is it possible for all env?

preceded by:

> check all front-ends can use han/eng for composition; android might not
> support it. but in supported env, let's use it as composable key.

Two premises carried by the issue body were checked, one of them against a
running Android image:

1. **"Android has no AOSP keycode for it" — partly corrected.** AOSP defines
   both `KEYCODE_LANGUAGE_SWITCH` (204) and `KEYCODE_KANA` (218); what Android
   lacks is a keycode that *reaches the IME*. Measured (HEK-2): 204 is consumed
   by the framework before any IME sees it, 218 and 212 are delivered.
2. **"the state is one value the engine owns" (ReqMode13) — verified for the
   mode, absent for the compound assignment.** The mode lives in the shared
   layer; the assignment has no home there yet, because the engine's key
   vocabulary is press-only and `hunmin_key_event.language_key` is one boolean
   (`hunmin.h`, "The key rule").

The premise the issue does **not** state, and which every option inherits: the
Han/Eng key fires on key-**down** today in all three frontends — TSF's
`ApplyModeToggle` (`keydispatch.cpp`), Android's `onKeyDown` branch
(`HunminInputMethodService.kt`), and fcitx5's own trigger. A held prefix cannot
exist without moving that decision to the release, which is a behaviour delta
in every environment, not only in the new code.

### HEK-1 What "as a modifier" requires of the shared key vocabulary

The engine's key event carries `base`, `shift`, `mods` (`HUNMIN_MOD_CTRL|ALT|
GUI|SHIFT`), a named-key id, `candidates_open` and the one boolean
`language_key`; `hunmin_buffered_preedit_classify` answers
`LANGUAGE_TOGGLE` **before** the chord branch. So the vocabulary today can say
"this key is the Han/Eng key" and cannot say "this key arrived while the
Han/Eng key was held", nor "the Han/Eng key was released".

Three consequences, all of them work that any option for HEK pays:

| need | today | cost |
|---|---|---|
| distinguish single press from chord | impossible: the toggle fires on the press | the decision moves to key-up, or a timeout appears |
| carry the held state | no field, no bit | a `HUNMIN_MOD_*` bit or a new event field (append-only ABI) |
| hold the assignment (ReqMode13: the engine owns it) | per frontend | a new engine-level value + readers per frontend |

### HEK-2 Per-environment measurement

| environment | can the Han/Eng key be a held prefix? | evidence |
|---|---|---|
| Windows TSF | **yes, measured live** | `langkey down vk=21 held=1` → `langchord prefix-vk=21 chord-vk=68 held=1` → `langkey up vk=21 -> single press, toggled on release`, in one round |
| Android IME | **yes for hardware keyboards; unmeasured on real hardware** | `onKeyDown: keyCode=218`, `=212`, `=58/57/59/60/111/113` logged on the emulator; `keyCode=204` never logged |
| fcitx5 addon | **possible, two changes first; unmeasured here** | read-only: the addon returns early on releases and reports `language_key = 0` |

**Windows — measured live** with the worktree image loaded through a per-user
`HKCU\Software\Classes\CLSID` override (no admin, no installer round), Notepad
as the host, `tools/tsf-devhost-round.py --host notepad --layout dubeolsik --keys
'{L+d}k{L}'`. The trace lines above are the TIP's own log; the round's readback
was **아**, i.e. the chord's second key composed normally and the trailing single
press toggled to English and committed the syllable. Two facts this settles that
the mock tier cannot: Windows still reports `VK_HANGEUL` as **down** while it is
held (`held=1`), and the second key arrives at the TIP while it is held.

**Android — measured on the emulator** (`sdk_gphone64_x86_64`, Android 15 /
API 35, `hunmin-e2e`), by injecting each key into the real APK against the
test-editor activity:

| keycode | arrives at `onKeyDown`? | note |
|---|---|---|
| 204 `KEYCODE_LANGUAGE_SWITCH` | **no** | the platform switches the IME instead: `mCurMethodId` flipped from `org.hunmin.ime` to Gboard in the same round |
| 218 `KEYCODE_KANA` (Samsung 한/영) | yes | fired the Han/Eng action |
| 212 `KEYCODE_EISU` | yes | reserved for 한자 |
| 57/58 Alt, 59/60 Shift, 111/113 Ctrl | yes | modifiers arrive with their own keydowns |

So the `KEYCODE_LANGUAGE_SWITCH` entry in `KeyAction.HANGUL_ENG.platformAlternates`
(`KeyBinding.kt`) names a key that, on this image, never reaches the service and
takes the user *off* hunmin. That is a finding about the tree, separate from
KEY-ASSIGN; it is recorded here and not changed in this branch.

The hold itself is **not measurable by injection**: `adb shell input` emits a
down and an up as one unit, so a "held key while a second key arrives" ordering
cannot be produced without real hardware. The service has both `onKeyDown` and
`onKeyUp`, so the shape is implementable; whether a physical Korean keyboard
delivers that ordering is environment-bound (a device is attached to this host
but not authorised for debugging).

**fcitx5 — read, not executed.** `HunminAdapter::keyEvent` returns immediately
on a release (`hunminadapter.cpp`), so no hold state can exist; the adapter
hard-codes `language_key = 0` because the language switch is fcitx5's own
trigger, and the shared layer is built one-slot (`hunmin_buffered_preedit_new(...,
nullptr, ...)`). All three are ours to change; whether the `Hangul` keysym
reaches the addon at all depends on the host keymap and was **not measured** in
this session (no Linux host was used).

### HEK-3 What the Windows frontend does now

`keydispatch.cpp`/`tsf.h`: a Han/Eng binding whose key is **not itself a
modifier** is *armed* on the key-down instead of applied — the down is eaten, no
mode change. The key-up settles it: released with nothing in between, the press
toggles (the single press); a different key-down in between resolves it as the
**compound press**. Modifier keys used as 한/영 (Right Alt, Android's platform
alternate) keep the immediate toggle, so `Alt+A` stays the application's chord.

The compound press performs **nothing**: its action is undecided (issue #159),
so the second key takes its ordinary path and the event is logged
(`langchord ... action undecided`). The behaviour deltas this creates are:

| behaviour | before | after |
|---|---|---|
| single press | toggle on the key-down | toggle on the key-up |
| auto-repeat of the press | swallowed, no toggle | swallowed, re-arms the same press |
| a configured non-modifier chord (Shift+Space) | toggle on the down | toggle on the release |
| a key arriving while 한/영 is held | toggle happened first, key typed in the new mode | no toggle; the key is typed as before and the chord is logged |
| Right Alt as 한/영 | immediate toggle | unchanged (modifier keys do not arm) |

Pinned by `TsfConfigTest.HanEngHoldIsAPrefixNotAToggle` (three outcomes) plus the
updated drive case and candidate/session fixtures, which now send the release a
real host sends. `ctest --test-dir build-msvc -C Release -L tier-F1` → 12/12.

**Correction, later the same day: shape A was reverted when the ruling picked
shape B.** The arm-and-settle-on-release mechanism exists only to tell a single
press from a *held* 한/영, and the ruled compound is a modifier + 한/영 chord,
which needs no press/release distinction at all. Carrying both would have moved
the single press to the key release for no gain, so the Windows frontend went
back to the key-down toggle and the case above was replaced by
`TsfConfigTest.TheHanEngKeyCarriesTheSpecialFunctionOnAChord`. What survives
from the measurement is §HEK-2's platform rows -- that Windows reports the held
`VK_HANGEUL` as down, and that a second key arrives while it is held -- which is
what made the chord believable before it was built. See
`docs/DESIGN-MODES.md` §3 for what replaced it.

### HEK-4 The options

**A — Han/Eng held as a modifier (the shape measured above).** Gain: the KEY-ASSIGN
assignment becomes expressible at all, and the press/release distinction lives
in one place per frontend. Cost: the toggle moves to the release everywhere; an
engine-side home for the assignment is still owed (ReqMode13); fcitx5 needs
release tracking, a keysym mapping and a two-slot layer; Android needs its own
held-state map because the key is not a modifier bit in `metaState`.
What would change the answer: a measurement showing the release timing is
observable as a user-visible delay on a real keyboard (none was seen on Windows
in one round).

**B — an existing modifier plus 한/영 (Shift+한/영).** Gain: expressible in all
three environments with data that already exists — Android and TSF store and
match `(keycode, modifiers)` pairs today (`KeyBinding.kt` `Shift+LANGUAGE_SWITCH`,
`keybinding.h` `"v1:21:1"`), fcitx5 only needs the binding — and the single press
keeps its key-down contract. Cost: the compound press cannot be pressed with
one hand on the Han/Eng key alone, and it is a different gesture from the
maintainer's phrasing ("han/eng key as modifier"). What would change the answer:
a ruling that the compound gesture must be the Han/Eng key itself.

**C — leave KEY-ASSIGN unshipped.** Gain: no behaviour change in any frontend. Cost:
KEY-ASSIGN's assignment stays unexpressible, and the KEY-ASSIGN candidate ("compound = automatic
switch on/off") cannot be built on any frontend.

| surface | A | B | C |
|---|---|---|---|
| engine ABI | new mod bit or event field + an assignment value | none | none |
| engine data | none | none | none |
| TSF adapter | shipped in this branch (HEK-3) | binding only | revert HEK-3 |
| Android adapter | held-state map + a new field through JNI | binding only (218 works, 204 does not) | none |
| fcitx5 adapter | release tracking + keysym mapping + two-slot layer | binding only | none |
| tier A | none | none | none |
| tier F1 | the new case (shipped) | the new case, re-pointed | the new case reverted |
| tier-C corpora | none (no text change) | none | none |
| user-visible delta | toggle lands on release | a second gesture to learn | none |

### HEK-5 Provenance

- Host: Windows 11, `build-msvc` (Visual Studio 17 2022, x64) for the TSF tree;
  Android SDK emulator `hunmin-e2e` (`sdk_gphone64_x86_64`, API 35) for the
  Android rows; `ANDROID_HOME` from `hunmin-sdk-env`.
- Windows round: `python tools/tsf-devhost-round.py --host notepad --layout
  dubeolsik --keys '{L+d}k{L}'`, run dir `build-tsf-devhost/notepad-20261031-194737`
  (gitignored), TIP log `hunmin-tsf-debug.log`. The image under test was this
  worktree's `build-msvc/frontends/tsf/Release/hunmin-tsf.dll`, loaded via a
  per-user `HKCU\Software\Classes\CLSID\{F2C70001-…-0001}\InprocServer32`
  override; the installed machine-wide registration was left untouched.
- Android rows: `tools/android-langkey-round.sh -s emulator-5554` (the committed
  sweep: it installs, selects the IME, injects the candidate keycodes and prints
  the onKeyDown rows) against the
  debug APK plus `testeditor`, read back from `logcat -s HunminIme` and
  `dumpsys input_method`.
- **Read but not executed**: every fcitx5 claim (no Linux host in this session),
  and the physical-keyboard hold on Android.
- Changed by this section's branch: `frontends/tsf/src/{keydispatch.cpp,tsf.cpp,
  keybinding.{h,cpp},tsf.h}`, `frontends/tsf/test/{tsf-config-test.cpp,
  tsf-session-test.cpp,tsf-candidate-fixture.h}`, `tools/tsf-devhost-round.py`
  (`{L}` / `{L+…}` tokens), and this file/`README.md` index rows.

---

## KEY-ASSIGN — the 한/영 key: what each single-press / compound-press assignment costs

Status: **open** (issue #159). The requirement is `docs/SPEC-MODES.md` §MODES-key-assignment and the
hook's placement is `docs/DESIGN-MODES.md` §3; neither is restated here. What is
priced here is the assignment those two leave open, and the two *mechanisms* the words
"단일 입력 / 복합 입력" can mean.

The maintainer's question, verbatim (KEY-ASSIGN):

> 지금은 한영키를 단순히 한/영 전환을 위해서만 쓰는데, 단일 입력이면 전환, 복합 입력이면
> 특수 키로 만들어도 괜찮지 않을까? 이 기능을 끄고 켜는 데 쓸 수 있을 것 같은데.

**복합 입력 has two readings and they are different mechanisms, not two spellings of
one:** a **chord** (a second key held down with 한/영) and a **sequence** (the same key
pressed twice, which needs a clock). §KEY-ASSIGN-3 prices both, because a chord fits the key
layers that exist and a sequence does not.

### KEY-ASSIGN-0 The premises, checked first

Four premises are carried by the issue, `docs/SPEC-MODES.md` §MODES-key-assignment and
`docs/DESIGN-MODES.md` §3. `AGENTS.md` asks for stated premises to be checked as
carefully as one's own result, so each was run against the tree before anything was
priced.

| # | premise | verdict |
|---|---|---|
| 1 | F9 is occupied by 전처리수식 (the preprocessing expression) | **does not hold as stated.** The 전처리수식 keys are the `flags` overrides on `z`, `h`, `H` (and `w`, `W` in the yet variant) in `libhunmin/data/layouts/sin3-p2.json` — pat.im §2-6, recorded in `docs/SPEC-P2.md` §"ist file anatomy". F9 is a key of **no** layout: 15 layouts × 47 key entries, **0 named (non-printable) keys** — `tools/keymap-fixture.py` prints that count on this tree. F9's only claim in the tree is the fcitx5 adapter's Hanja window (`frontends/fcitx5/src/hunminadapter.cpp` `keyEvent`, `FcitxKey_F9` → the P3 flow): a frontend's window key, not a layout key. **And the maintainer ruled the same day that F9's use as the Hanja key was a test scaffold**, with the Hanja key as the shipped default — `wiki/decisions/2026-10-31-hanja-key-default-f9-was-a-test-scaffold.md`. |
| 2 | Android has no AOSP keycode for F9 | **does not hold as stated.** `android.view.KeyEvent.KEYCODE_F9` exists and is **139**; see below. What is true is narrower and is *not* about the keycode. |
| 3 | the 0.1 half shipped the feature inert | **holds.** `KeyAction.AUTO_TOGGLE` has `defaults = emptyList()`, the service's dispatch skips the action (`if (action == KeyAction.AUTO_TOGGLE) continue`), and the settings row renders disabled at 미정 (0.3). Ruled 2026-10-12, `wiki/decisions/2026-10-12-auto-toggle-disabled-by-default-in-0-1.md`. |
| 4 | the assignment must be a value the engine holds (ReqMode13) | **holds as a requirement; the tree cannot express it.** `grep -rn autoswitch libhunmin/ frontends/ tests/` → **0**. `hunmin_ic_set_option()` accepts one name (`caps`); `hunmin_buffered_preedit_set_option()` takes the same shape; no exported symbol returns a key binding. So the value named on screen has no home today, and nothing can diverge from it yet only because nothing shows it. |

**Correction (2026-11-01, issue #165): row 4's implementation half no longer holds.**
The value has a home now — `"autoswitch"` on `hunmin_ic_set_option()`, read back through
`hunmin_ic_get_option()` / `hunmin_buffered_preedit_get_option()`, OFF on a fresh ic and
carried across a language toggle — the binding this row says no symbol returns is
`hunmin_buffered_preedit_special_chord()`, and the transition is the engine's
(`hunmin_buffered_preedit_special()` flips its own value on a serviced press, ruled
2026-11-01). What survives from the row is its *requirement* half only. Both halves are
recorded in `docs/DESIGN-MODES.md` §3 ("The value the `AUTOSWITCH` function flips").
The row above is left as measured on its own date rather than rewritten.

**Correction (2026-11-02, issue #174): row 3 no longer holds.** The inert shipping state
was a *state of the tree*, and the tree moved: the engine half landed (#164 the judgement,
#165 the `autoswitch` option, #169 the data gate), the Android dispatch no longer skips
`AUTO_TOGGLE`, and the settings list reports the engine's value and chord instead of 미정.
Re-measured here against the adapter (`AutoSwitchTest`, `AutoSwitchGateTest`, unit tier):
with `modes/` present the switch decides an English-valid buffer, and with `modes/` absent
the option write is refused and the judgement abstains. What the row was *about* — that the
0.1 lane chose inert over working — is a dated decision, and it is marked superseded
where it lives (`docs/SPEC-MODES.md` §MODES-key-assignment, `docs/MILESTONES.md` §0.1). The row is left as
measured on its own date.

**Premise 2, measured.** `javap` is not installed on this host, so
`android/view/KeyEvent.class` was read out of `~/Android/Sdk/platforms/android-30/android.jar`
directly (constant pool + `ConstantValue` attributes) — the same method the fixture's own
comment records for API 35 with `javap -constants`:

```
KEYCODE_F9 139   KEYCODE_KANA 218   KEYCODE_EISU 212
KEYCODE_LANGUAGE_SWITCH 204   KEYCODE_ALT_RIGHT 58       (289 KEYCODE_* fields in total)
```

The binding layer already accepts it: `frontends/android/app/src/test/java/org/hunmin/ime/KeyBindingTest.kt`
binds `KeyEvent.KEYCODE_F9` in three cases (free chord, conflict with 한자, 한/영 rebind).
**The fixture's own check was circular, and that is what kept the wrong sentence alive:**
`tools/keymap-fixture.py` set `ANDROID_UNREACHABLE = {"F9"}` with the comment "KEYCODE_F9
does not exist", and the check meant to confirm it asked `android_keycode("F9")` — which
returned `None` **because the fixture's own tables** carry no F9 entry. That is the failure
mode `docs/TESTING.md` says the fixture avoids ("checked against the platform's own header
rather than against a table that would merely restate the code under test"), true for the
X11 keysyms and not here.

**Fixed 2026-10-31**, in the tool rather than in prose: `ANDROID_UNREACHABLE` is now empty
(no layout key lacks an AOSP keycode), and the declaration is verified against
`android.jar` — planting `{"F9": "F9"}` now fails with
`('F9', 'F9', 'KEYCODE_F9 = 139') -- the platform HAS that keycode`, which is the check
doing its job instead of restating itself. The same pass fixed a second defect found while
running it: the header parser accepted `XKB_KEY_*`/`XF86XK_*` but not X11's `XK_*`, so on a
host whose only keysym header is `/usr/include/X11/keysymdef.h` it parsed **0 defines** and
failed; it now reads 2,111.

**What survives is the constraint that matters for KEY-ASSIGN, and it is not a keycode absence:**
no measured *input source* on a phone produces keyCode 139 (the F row is a modifier
combination in hardware), so a phone's on-screen keyboard cannot send F9 while a USB or
Bluetooth keyboard can, and no measurement of that exists in the tree. F9 is therefore
available to every *binding layer* in this repo and unavailable to the *phone keyboard* —
the distinction KEY-ASSIGN needs, and neither the sentence in `docs/TESTING.md` nor the one in
`docs/REMAINING-WORK.md` B4 (which also cites `docs/TESTING.md:280-281`, a line that has
moved) says it.

### KEY-ASSIGN-1 What each frontend does with the 한/영 key today

| | Android | TSF | fcitx5 |
|---|---|---|---|
| the Han/Eng action | `hunmin_buffered_preedit_toggle_language()` over JNI (`frontends/android/app/src/main/cpp/hunmin-jni.c`) | the same symbol, from `ToggleModeCore` (`frontends/tsf/src/tsf.cpp`) | **not in the addon.** fcitx's own trigger owns the key (FE13; `docs/DESIGN-FRONTEND.md` Part A §4, §8.3(1)) |
| the physical key | `platformAlternates` of `KeyAction.HANGUL_ENG`: bare `ALT_RIGHT`, `LANGUAGE_SWITCH`, KANA `218` — no default chord. **Measured (§HEK-2): `LANGUAGE_SWITCH` (204) never reaches the service on the API 35 image — the framework switches the IME to Gboard instead**; 218 and 212 arrive | `{VK_HANGEUL (0x15), mods 0}` appended by `LoadToggleKeys()` whatever the store says | none by default: `Hangul` is one of fcitx's default `triggerKeys`, consumed before the addon (§KEY-ASSIGN-2 addendum) |
| stored form | `"v1:<keycode>:<normalised metaState>"`, one per row | `"v1:<vk>:<mods>;…"`, a list per action (`toggleKeys`, `hanjaKey`) | — |
| remap path | yes: settings window, per action | yes: registry/env list + settings dialog | — |
| does a compound arrive as a distinct event? | **yes, with no code change**: `modifiersMatch()` compares Shift by equality and Alt/Ctrl by family, so a bare alternate does not fire under a modifier | **yes**: `hunmin_tsf_keybindings_match()` compares the three family bits exactly | — |
| precedence / ownership order | `HANGUL_ENG` 0 < `VOICE` 1 < `AUTO_TOGGLE` 2 < `HANJA` 3 (`KeyAction.byPrecedence()`) | toggle first (`IsModeToggle`), then the candidate window, then the chord rule | — |

So the tree holds **three** assignments of one abstract action, plus one absence. ReqMode13
asks for one value with three readers; §KEY-ASSIGN-3 counts the edits that takes.

### KEY-ASSIGN-2 The collision map — measured, per platform

| chord | Android | TSF | fcitx5 |
|---|---|---|---|
| bare 한/영 | `HANGUL_ENG` (three keycodes) | `HANGUL_ENG` (VK_HANGEUL) | fcitx trigger, outside the addon |
| **Shift + 한/영** | `VOICE` when the keyboard reports 218 (`defaults = Shift+KANA`); free on bare `ALT_RIGHT`. `LANGUAGE_SWITCH` is not a working 한/영 key on the measured image (§HEK-2), so the Shift variant of it is moot | free: exact-bit match means the bare toggle does not fire, and Shift is not part of the chord rule | the keysym is a legal `Key` with a Shift state, but the press is eaten by fcitx's trigger first (§KEY-ASSIGN-2 addendum) |
| **Alt / Ctrl + 한/영** | free in the binding layer, but bare `ALT_RIGHT` *is* a 한/영 keycode on some keyboards, so the compound is only expressible against KANA / `LANGUAGE_SWITCH` | **intercepted before any handler.** `keydispatch.cpp` `OnTestKeyDown` answers uneaten for a Ctrl/Alt chord in hangul mode, and the measured note there records that a host never calls `OnKeyDown` for a key its test phase passes — the ruled transient-chord rule (2026-10-18, issue #101). The chord would not arrive unless that rule is carved out. | same as Shift: legal as `Key(FcitxKey_Hangul, Alt)`, eaten by the trigger first |
| Shift + 한자 key | `HANJA` alternate is EISU `212`, bare | `VK_HANJA (0x19)`, bare | — |
| Shift + Space | consumed as a boundary before the action loop (`onKeyDown` commits the word, then `" "`) | same shape (`VK_SPACE` boundary branch) | free keysym the addon does see |
| F9 | keycode 139 declared; no phone input source measured | `VK_F9` unclaimed | the Hanja window (P3) |

Two of these are the real prices: **Shift+한/영 already means 음성 입력 on the Samsung
keycode 218**, and **Alt/Ctrl + 한/영 cannot reach a TSF handler at all** without editing a
rule the maintainer ruled on 2026-10-18.

#### KEY-ASSIGN-2 addendum — fcitx5: not as a modifier; as an event, in two ways (measured 2026-10-31)

The question "can the 한/영 key be a modifier in fcitx5" splits into two, and they have
different answers. Read from fcitx5 `master` on 2026-10-31 (LGPL-2.1; read for semantics,
nothing copied) — `fcitx-utils/keysym.h`, `fcitx-utils/key.cpp`, `fcitx/instance.h`,
`fcitx/instance.cpp`, `fcitx/globalconfig.cpp`. **Read, not run:** no fcitx5 host was
driven here.

**As a modifier: no, and it is structural.** Modifiers in fcitx5 are XKB mod bits, not
keys. `enum class KeyState` is a closed set — `Shift`, `CapsLock`, `Ctrl`(`Mod1`),
`Alt`, `NumLock`(`Mod2`), `Hyper`(`Mod3`), `Super`(`Mod4`), `Mod5`, `Meta`,
`MousePressed`, `Repeat` — and there is no bit a Hangul key could occupy. `Key::isModifier()`
is a hard-coded keysym membership test (`Control_L/R`, `Meta_L/R`, `Alt_L/R`,
`Super_L/R`, `Hyper_L/R`, `Shift_L/R`); `FcitxKey_Hangul` is not in it. And `Key::check()`
with `Key::normalize()` mask every incoming key's states down to
`{Ctrl, Alt, Shift, Super, Mod3}` before comparing — a state bit that is not one of those
five is dropped before any binding is consulted. So "Hangul + X" is not a `Key` fcitx5 can
represent, and no addon can extend the enum.

The only way to make the *physical* key a modifier is the XKB keymap (`modifier_map`
assigning it to `Mod3`/`Mod4`, or mapping it to `Hyper_L`), which is a system-wide
keymap edit outside the IME. It also changes what the key *is*: it stops reporting
`FcitxKey_Hangul`, so fcitx's own `Hangul` trigger and any `FcitxKey_Hangul` binding stop
matching, and only `Mod3`/`Super` survive the mask above (`Mod5` is dropped).

**As an event: yes, but not by the default path.** `HotkeyConfig::triggerKeys` defaults to
`{Control+space, Zenkaku_Hankaku, Hangul}` (`globalconfig.cpp`), and the trigger watcher is
registered at `EventWatcherPhase::InputMethod` in `instance.cpp` and calls
`keyEvent.filterAndAccept()` on a match — so under the shipped defaults the press is
consumed before the addon's `keyEvent` runs at all. That is `docs/DESIGN-FRONTEND.md`
§4/§8.3(1)'s "fcitx owns the trigger", and it is **a default configuration, not an API
limit**. Two routes exist:

1. **The user removes `Hangul` from TriggerKeys.** The keysym then reaches the IM phase
   and the addon can match `keyEvent.key().check(FcitxKey_Hangul)` and consume it. A chord
   is legal on the addon side too: `Key(FcitxKey_Hangul, KeyState::Alt)`.
2. **The addon registers at `EventWatcherPhase::PreInputMethod`**, which runs before the
   trigger watcher. `Instance::watchEvent()` is public, and `fcitx/instance.h` documents
   that phase for exactly this: "Useful for addons that want to implement an independent
   mode … Check a hotkey in PostInputMethod phase to trigger the mode; handle all the key
   event in PreInputMethod phase just like regular input method."

Route 2 is the one that matters for KEY-ASSIGN, and it is not free: it **shadows the user's global
trigger** — 한/영 would stop switching input methods for anyone using the addon, which is a
behaviour change to a setting the user owns, made by an addon rather than by the config
they can see. Route 1 has the mirror-image cost: the assignment only works after a global
setting is changed, so "identical in all environments" becomes "identical once configured".

**Two adapter-side gaps standing between that and a working hook, measured by §HEK-2
(read, not executed there either):** `HunminAdapter::keyEvent` returns immediately on a
release, so no hold state can exist, and the adapter hard-codes `language_key = 0` while
the layer is built one-slot (`hunmin_buffered_preedit_new(..., nullptr, ...)`). Neither is
fatal for a *chord* (Alt+한/영 needs no hold state — the modifier is in the state mask),
but both block the *held-prefix* shape, and both are ours to change.

One more measured negative: the shipped Korean IME, `fcitx5-hangul`, does not attempt any
of this. Its `keyEvent` flushes and returns on any `Ctrl`/`Alt`/`Shift`/`Super`/`Hyper`
state (`src/engine.cpp`), and it never binds `FcitxKey_Hangul` — it relies on the global
trigger. So there is no prior art in fcitx5 for the 한/영 key meaning anything beyond the
trigger.

#### KEY-ASSIGN-2 addendum 2 — the chord, executed on this host (measured 2026-11-01)

The addendum above was **read from source, not run** ("no fcitx5 host was driven here").
There is one now, so the two premises it left open were executed: a 25-line throwaway
`PreInputMethod` watcher inside `HunminAdapter` (removed afterwards; it is a measurement,
not a change), driven through `engine-d1-fcitx5`'s headless instance with fcitx5 **5.1.19**
from the prefix, whose shipped trigger list the run itself prints:
`Trigger Key: Control+space Zenkaku_Hankaku Hangul`.

| # | question | result |
|---|---|---|
| 1 | does the addon see `Hangul` at all under the shipped defaults? | **The IM phase does not** (`HunminAdapter::keyEvent` is never called for it), but a `PreInputMethod` watcher **does**: `PROBE phase key=Hangul accepted=0` arrives, and passing it on lets the trigger take it — the harness's `sendKeyEvent` returned `accepted=1` and `instance->inputMethod(ic)` flipped `hunmin` → `keyboard-us` |
| 2 | can the chord be claimed while `Hangul` stays a trigger? | **Yes.** `Key(FcitxKey_Hangul, KeyState::Ctrl)` reaches the watcher as `Control+Hangul`, the watcher claims it (`filterAndAccept()`), the harness reports `accepted=1`, the active IM is **unchanged** (`hunmin`), and the engine's `autoswitch` value flipped 0 → 1 through the same `pushAutoswitch()` the settings row uses |
| 3 | does claiming the chord shadow the plain press? | **No, and this corrects the addendum above.** It said route 2 "shadows the user's global trigger — 한/영 would stop switching input methods for anyone using the addon". Measured: a watcher that claims only `Ctrl+Hangul` leaves the bare press to the trigger (row 1). Shadowing is a property of *what the watcher claims*, not of the phase it registers at |

So route 2's price is smaller than the addendum priced it: the syntax-level obstacle
(`EventWatcherPhase::PreInputMethod`, `Instance::watchEvent`, both public in 5.1.13+) was
already known, and the behavioural cost the addendum attached to it — losing the user's
trigger — does not apply to the selective form. What remains is real and unchanged:
a watcher at that phase sees **every** key event instance-wide, so it has to answer "is
this my IM" (`instance->inputMethod(ic) == "hunmin"`) before touching anything, and it sits
in front of every other IM's input path.

**What implementing it costs, counted.** The engine seam already exists and is unchanged
by this: `hunmin_buffered_preedit_special()` / `..._special_peek()` resolve the event to a
function and return `>0` / `0` / `-1`, the chord comes from `..._special_chord()`, and a
frontend supplies `hunmin_special_host` (`supports()` may answer 0 — the recorder a VOICE
press needs does not exist here). The addon side is: one watcher registered in the
constructor, the key→(`base`, `mods`, `language_key`) mapping it already does in
`keyEvent`, a `special_peek()` in the test phase and a `special()` in the down, and a
pass-through on `-1`. The pieces that do **not** exist yet on this addon: a
`hunmin_special_host` (so `special()` answers `-1` for everything today — a refusal, which
passes the key, which is the ruled behaviour) and the release handling for a held-prefix
gesture (not needed for a chord).

**What a ruling has to include** (none of it is decided here):

- whether an addon may claim a keysym the desktop also uses as a trigger, even when the
  claim is narrowed to chords — **ruled 2026-11-02: yes, with the cheap guard**;
- whether the watcher answers only while hunmin is the active IM — **ruled: yes only
  while hunmin is active** (the cheap guard, implemented in `frontends/fcitx5/src/hunminadapter.cpp`);
- whether the same watcher carries `VOICE` — **ruled: yes, register the host now** so
  adding a recorder later does not require a new frontend surface (`specialSupports`
  returns 0 for VOICE today, the engine's `-1` refusal passes the key through);
- whether route 1 (the user removes Hangul from TriggerKeys) is still available —
  **ruled: yes, it is required** on hosts whose physical keyboard has no Hangul key,
  so both routes are supported and the watcher does not take it away.

**Not measured here:** a real desktop session (this is the headless D1 instance: no
Wayland/X11 seat, no compositor, no other IM competing), a keymap where 한/영 arrives as
something other than `FcitxKey_Hangul`, and whether any application wants
`Ctrl+Hangul` for itself. Those are environment-bound and they narrow the claim rather
than support it.

### KEY-ASSIGN-3 The options

Each is stated as mechanism, what it costs in this tree, and what it loses. Nothing here
is a verdict: the costs are comparable, and one of them buys a smaller diff for a larger
loss, which is the kind of trade only the maintainer can weigh.

**1 — single = manual toggle, compound = Shift + 한/영 (the proposed reading).**
*Android:* no change to the binding layer, but `AUTO_TOGGLE` needs a **second alternate
list** of its own, because 한/영 arrives as any of three keycodes and one stored chord
covers only one; and it must be moved **above `VOICE`** in `byPrecedence()`, or Shift+KANA
stays 음성 입력 — which reorders the conflict warning too (three tests pin the order).
*TSF:* free chord, but a new action and a third stored list (`toggleKeys`, `hanjaKey`, and
this), plus the settings row.
*fcitx5:* expressible in two ways, neither of them as a modifier (§KEY-ASSIGN-2 addendum): the
addon registers a `PreInputMethod` watcher and matches `Key(FcitxKey_Hangul, Shift)`,
shadowing the user's global trigger; or the user removes `Hangul` from TriggerKeys and the
addon matches it in its own `keyEvent`.
*Loses:* the one-key-two-meanings ambiguity is now on the key whose second meaning is
"voice input" on the most common Android keyboard.

**2 — single = manual toggle, compound = Alt/Ctrl + 한/영.**
*Android:* free, with the caveat that bare Right Alt is itself 한/영 on some hardware.
*TSF:* blocked by the transient chord rule (§KEY-ASSIGN-2) — carving it out touches the 2026-10-18
ruling and its test-phase mirror, which is the largest single edit in this table.
*fcitx5:* as option 1, with the chord written `Key(FcitxKey_Hangul, Alt)` and the same
shadowing or configuration cost.
*Loses:* the autoswitch switch would be the exception to "a Ctrl/Alt chord belongs to the
app", on every Windows host.

**3 — reverse: single = autoswitch on/off, compound = manual toggle.**
*Cost:* the largest prerequisite of any option, because the autoswitch state does not exist
in the engine (§KEY-ASSIGN-0 premise 4), so this is the only one that cannot ship without new
engine surface *and* three re-mappings; and it takes the single press away from the
interaction the physical key exists for on all three platforms.
*Loses:* ReqMode13 said on/off is "a key combination"; a single press is not a combination, so
this reading needs ReqMode13 re-read, not just KEY-ASSIGN answered.

**4 — compound = the 한/영 key pressed twice.**
*Cost:* a clock. Every layer decides one event at a time and statelessly
(`KeyBindings.matches`, `hunmin_tsf_keybindings_match`, `fcitx5 keyEvent`), and the
engine's key path takes `(base, shift, mods)` with no time. Putting the window in each
frontend is three copies of one rule (ReqMode3); putting it in the engine needs a per-event clock
seam that does not exist.
*Loses:* a mistimed second press — the natural reaction when a switch misfires — silently
toggles a feature the user did not aim at. Nothing in the tree measures double-press timing.

**5 — no compound: the single press stays the toggle, and on/off is reachable in the UI
only.**
*Cost:* the smallest in the tree — Android already has the disabled row, TSF and fcitx5
need one settings item each, and the engine still needs the state (§KEY-ASSIGN-0 premise 4).
*Loses:* ReqMode13's stated preference ("the most preferred way is a key combination, not UI"),
and the 0.3 row would show 미정 forever.

**6 — a key combination that is not built on 한/영 (e.g. Shift + Space).**
*Cost:* the only option that needs no change to fcitx's trigger behaviour at all, because
space is a keysym the addon already maps and no trigger list contains it. It needs a
carve-out above the space boundary branch on Android and TSF (`onKeyDown`'s
`KEYCODE_SPACE` branch, `VK_SPACE` in `keydispatch.cpp`), and one engine symbol for the
state.
*Loses:* discoverability — Shift+Space is the 한/영 convention of other IMEs, so it reads
as a language switch rather than as a feature switch; and it does not use the key the
question is about, so it answers ReqMode13 without answering KEY-ASSIGN.

### KEY-ASSIGN-4 What a ruling has to include

The issue's own verification line ("the assignment appears once in the engine, each
frontend's row reads it, one tier-A case drives the action") is satisfiable only when the
ruling says all five of these — otherwise the implementer decides the rest by default:

1. **The shape:** which press is which action, and by which mechanism — a chord, or a
   sequence with a window.
2. **Fixed or remappable.** If remappable, which store owns it; today three do
   (Android preferences, TSF registry/env, and fcitx5 nothing).
3. **What counts as "the 한/영 key" on each platform** — 218 / `LANGUAGE_SWITCH` / bare
   Right Alt on Android, VK_HANGEUL on Windows, and on fcitx5 *nothing the addon sees*.
4. **What the compound does when it meets a shipped chord**: Shift+KANA = 음성 입력,
   TSF's transient Ctrl/Alt rule, Android's and TSF's space boundary.
5. **Whether the addon may take the 한/영 press away from fcitx's global trigger** — by a
   `PreInputMethod` watcher (works with no configuration, shadows the user's own TriggerKeys
   setting) or by requiring that setting to change (no shadowing, but the assignment only
   works once configured). Either answer is implementable; they differ in who owns the key
   (§KEY-ASSIGN-2 addendum). This one sentence decides options 1, 2, 3 and 6.

The engine-side prerequisite is the same for every option and is the one piece that can be
built before the ruling: one append-only symbol that exposes the assignment (and ReqMode13's
state), so the three frontends read one value instead of holding three.

### KEY-ASSIGN-5 Summary

| option | mechanism | Android | TSF | fcitx5 | loses |
|---|---|---|---|---|---|
| 1 Shift+한/영 | chord | alternate list + precedence reorder | new action + store entry | `PreInputMethod` watcher (shadows the trigger), or a TriggerKeys edit | Shift+KANA means 음성 입력 |
| 2 Alt/Ctrl+한/영 | chord | free (Alt caveat) | blocked by the transient chord rule | same two routes as 1 | exception to "chords belong to the app" |
| 3 reversed | chord-less | 3 re-mappings | 3 re-mappings | 3 re-mappings | the key's own purpose; contradicts ReqMode13's wording |
| 4 double press | sequence | clock | clock | clock | silent toggles on a misfire; no measurement |
| 5 UI only | — | smallest | smallest | smallest | ReqMode13's stated preference |
| 6 Shift+Space | chord | boundary carve-out | boundary carve-out | **works** | discoverability; does not answer KEY-ASSIGN |

**If a starting point is wanted rather than a menu:** option 1 keeps the key the user
already reaches for and needs no new mechanism on two of three frontends; the deciding cost
is fcitx5, where the key is currently fcitx's own trigger — and since the addon *can* take
it (§KEY-ASSIGN-2 addendum), the question that would change this is not "is it possible" but
"may an addon shadow the user's TriggerKeys setting", which is a separate ruling, not a
measurement.

### KEY-ASSIGN-6 The shared rule now answers the compound — and what each frontend owes

**Engine (changed 2026-10-31, verified here).** `HUNMIN_KEY_LANGUAGE_CHORD = 4` is
appended to `hunmin_key_action` (`libhunmin/include/hunmin.h`) and
`hunmin_buffered_preedit_classify()` now answers it when `language_key` is set **and**
`mods & HUNMIN_MOD_CHORD` (Ctrl / Alt / GUI). SHIFT is deliberately not a chord bit — it
is a layout row, so a shift-only press stays the plain toggle. `engine-key-rule`'s
`TheLanguageKeyWinsOverEverythingElse` was pinned to the old answer (chord → toggle) and
is updated with the ruling as the reason.

Verified on this host without cmake or gtest — a standalone probe compiled against
`libhunmin/src/*.c` and run over `libhunmin/data` (13 assertions: bare = 2, ctrl/alt/gui/
alt+ctrl = 4 with and without a list open, shift-only = 2, Ctrl+A = 1, plain letter = 0).
All passed. The gtest case carries the same matrix; **it was not compiled here** (no
cmake, no gtest), so `ctest -R engine-key-rule` on a real build is still owed.

**The rule is inert in all three frontends today, measured:** no caller passes
`language_key = 1`. Android's `HunminAdapter.onKey` hard-codes `false` at the
`layerClassify` call (the JNI parameter exists, `hunmin-jni.c`), fcitx5 documents
"this adapter always reports language_key = 0" (`hunminadapter.cpp`), and TSF builds no
`language_key` at all. So the branch is reachable only from tier A until the frontends
route the Han/Eng press through it. That routing *is* the per-frontend work:

| frontend | what it owes | the test that would settle it |
|---|---|---|
| Android | seed the layer's table from its default and its store (`..._special_bind`), register a host whose `perform` starts the recorder, and stop letting the action loop answer before the engine: the `HANGUL_ENG` match must build the event with `languageKey = true` and the metaState-derived `mods`, then call `..._special()` — `>0` serviced, `0` not a compound, `-1` refused (pass the key through) | a `HunminAdapterTest` case: `layerClassify` with `languageKey=1, mods=ALT` → `4`, plus a service-level case that a bound function is performed and the language did **not** toggle. There is no substitute for the JVM run: `./gradlew :app:testDebugUnitTest` needs JDK + SDK 35, and this host has neither (only `platforms/android-30`) |
| fcitx5 | three things before any test can pass: report `language_key = 1` for the `Hangul` keysym, stop returning early on releases (a hold state needs the release), and get the keysym past fcitx's trigger (`TriggerKeys` or a `PreInputMethod` watcher — §KEY-ASSIGN-2 addendum). Then the same three calls as Android, with a host that refuses `VOICE` (`supports()` → 0), because there is no recorder on the platform | a tier-D1 case in `testhunmin`: feed `FcitxKey_Hangul` with the Alt state and assert `..._special()` returns the bound function and the refusal path returns `-1`, plus a release-order case. Not writable here: no fcitx5 tree on this host |

**The dispatch has a home too, ruled the same day** (the maintainer's paragraph quoted in
`docs/DESIGN-MODES.md` §3): the frontend supplies the key codes and the function
implementations, the engine owns each `function → chord` binding, resolves one event to one
function and refuses what nobody can service. Five append-only symbols carry it —
`hunmin_buffered_preedit_special_bind/_special_chord/_special_host/_special` and
`hunmin_special_name` — and `libhunmin/tests/abi/symbols.txt` moved from 41 to 46 lines by
the `nm` command the abi test prints, with the gcc-built `.so` as the source (the diff is
exactly those five, nothing dropped). Two `engine-key-rule` cases pin the semantics: a bound
chord services the function once, an unbound one is not ours, a host that refuses or a
missing host answers `-1`, an ordinary character never reaches a SHIFT binding, and an
unbound Shift+한/영 stays the toggle rather than becoming a dead key.

**The defaults are ruled too (2026-10-31, confirmed from the listed options):** `VOICE =
Alt`, `AUTOSWITCH = Ctrl`, shipped by the engine so a frontend that seeds nothing still
agrees; a store override replaces one entry. Android's own default moves accordingly —
`KeyAction.VOICE` was `Shift + KANA` and is now `Alt + KANA` (`KeyBinding.kt`), with
`KeyBindingTest` asserting both the new default and that Shift+KANA no longer fires it.
**Shift is admitted as a special-combination modifier for the language key only** ("it is
used with normal characters, work as capitalize. but with special combination such as shift
+ han/eng, it should be able to do special work"): the event already carries Shift in its own
field, `special_want()` reads it there, and no character event can reach a SHIFT binding —
capitalize keeps working. A chord nobody bound still answers the toggle, so an unassigned
Shift+한/영 is not a dead key.

The Shift question that used to sit here is therefore closed: the shipped table is Alt/Ctrl,
and Shift is a free slot a frontend or a store may bind, not the default for either function.

### KEY-ASSIGN-7 Provenance

- Host: Linux, worktree
  `~/orca/workspaces/hunmin/modes-ruling-the-han-eng-key-assignment-e5-singl-2`, branch
  `scobyseo/modes-ruling-the-han-eng-key-assignment-e5-singl-2`, base `cc65c62`.
- Commands as measurements: `grep -rn autoswitch libhunmin/ frontends/ tests/` (0);
  `grep -rn "hunmin_buffered_preedit_toggle_language" …` (definition + two call sites);
  `python3 tools/keymap-fixture.py` — its own summary line is the layout census
  (`47 keys used across 15 layouts (47 printable, 0 named)`), and it skips both
  platform-file checks on this host; a JSON read of every `libhunmin/data/layouts/*.json`
  for `keys` and `flags`; a constant-pool parse of `android.jar` (API 30) for the
  `KEYCODE_*` values quoted in §KEY-ASSIGN-0.
- Read, not executed, labelled as such: the TSF behaviour is read from
  `keydispatch.cpp` / `keybinding.cpp` / `tsf.cpp` on Linux — no Windows host was used
  here, so the transient-chord interception is the code's shape, corroborated by the
  2026-10-18 record, not a fresh run. Android's on-device behaviour is likewise unrun: no
  device or emulator.
- The fcitx5 half (§KEY-ASSIGN-2 addendum) is read from upstream source, fetched 2026-10-31 from
  `gitlab.com/fcitx/fcitx5` (`master`): `src/lib/fcitx-utils/keysym.h`, `key.cpp`,
  `src/lib/fcitx/instance.h`, `instance.cpp`, `globalconfig.cpp`; and
  `gitlab.com/fcitx/fcitx5-hangul` `src/engine.cpp` for the prior-art check. LGPL-2.1 — read
  for semantics, nothing copied. No fcitx5 host was driven here, and no fcitx5 tree exists on
  this box (no cmake, no headers), so every claim in that addendum is code-shape, not
  observed keystrokes. The version the tree requires (>= 5.1.13) is what CI builds.
- Changed files: `docs/OPTIONS-MEASURED.md` (this section and the header table),
  `docs/SPEC-MODES.md` §MODES-key-assignment and `docs/DESIGN-MODES.md` §3 (a one-line pointer each —
  no requirement text moves).
- Changed by §KEY-ASSIGN-6 (engine): `libhunmin/include/hunmin.h` (the appended enum value),
  `libhunmin/src/buffered_preedit.c` (`classify`), `libhunmin/tests/key-rule-test.cpp`
  (the pin, updated). Verification: a standalone C probe compiled against
  `libhunmin/src/*.c` + `third_party/cJSON/cJSON.c` with
  `gcc -std=c11 -Ilibhunmin/include -Ilibhunmin/src -Ithird_party/cJSON`, run as
  `HUNMIN_DATA_PATH=libhunmin/data /tmp/keyrule_probe` — 13 assertions, all ok. That
  probe is scratch, not committed: the repo's copy of the same matrix is the gtest case,
  and it was not compiled here.
- **Fixed after it, as its own change with its own verification** (it neither depended on
  the KEY-ASSIGN ruling nor was blocked by it): `tools/keymap-fixture.py`'s circular
  `ANDROID_UNREACHABLE` claim, its missing `XK_*` header support, and the false sentence
  the pair kept alive in `docs/TESTING.md`. Planted-failure checked, not just green.
- Issue #159 stays open and decision-gated: nothing here chooses, and a ruling is the
  maintainer's (`wiki/decisions/decisions-belong-to-the-maintainer.md`).

---

## PLT — a second Linux frontend: which host mechanism, and what each costs

Status: **open** (issue #289). The requirement set every candidate must satisfy is
`docs/SPEC-FRONTEND.md` FE1–FE15; the core/frontend seam is `docs/DESIGN-FRONTEND.md` §11;
the lane and its decision list are `docs/MILESTONES.md` §0.4 Track 1 and issue #283. None of
those is restated here — what is priced here is the **host mechanism** a Linux stand-alone
frontend plugs into, in coverage, code and verification. §PLT-7 records the target the
maintainer set for this work on 2026-11-09 — adding an Ubuntu 22.04 distribution — the
measurement that turned it from a packaging chore into this section's question, and his ruling
the same day that the 22.04 artefact ships an IBus engine only.

The maintainer's words, verbatim (issue #289):

> Comparable analysis: IBus engine (first candidate) vs XIM server, GTK/Qt immodules,
> stand-alone Wayland IME (deferred D4). Present cost/coverage/maintenance as comparable
> designs; the maintainer chooses.

and the scope sentence the issue inherits from issue #283:

> A second Linux frontend beside fcitx5, sharing the common area (widened libhunmin +
> hunmin_buffered_preedit + frontend contract per docs/FRONTEND-EQUIVALENCE.md,
> docs/FRONTEND-CONTRACT.md).

Two corrections before that sentence is used. `docs/FRONTEND-EQUIVALENCE.md` and
`docs/FRONTEND-CONTRACT.md` are now one-line pointers into `docs/DESIGN-FRONTEND.md`
(Part A and Part B), so the design document is the citation. And the four candidates are
**not four alternatives of one kind**: each answers a different question about *who owns the
input-method slot* — a framework that hosts engines (IBus), a protocol our own daemon speaks
(XIM), a library loaded into each application (GTK/Qt immodules), or our own compositor
client plus surfaces (the deferred D4). That is why the costs below differ by class rather
than by degree, and why one of the four is not on the same axis at all.

### PLT-0 The premises, checked first

| # | premise (source) | verdict |
|---|---|---|
| 1 | "IBus engine (lowest new infrastructure)" — #283, #289 | **holds**, measured: one dev package (18 packages with dependencies), a 23-symbol engine API, and an out-of-tree engine registered, launched by the daemon and committing into a real GTK client in this session |
| 2 | "widest coverage via IBus's own X11/Wayland/GTK/Qt frontends" — #283 | **holds for GTK3/GTK4/Qt6/XIM on this host** (measured); the Wayland half is a **compositor** property, not an IBus one, and was not driven here |
| 3 | "the core and the `HunminState` key-path pattern are reusable, the host mapping table is per-frontend" — #283 | **half**: the core is reusable (it is host-agnostic by construction); `HunminState` is **not** — it is an fcitx5 `InputContextProperty`, and only its *shape* transfers |
| 4 | "XIM server (X11-only), GTK/Qt immodules (per-app), stand-alone Wayland IME (highest cost)" — #283 | **holds, and one half is stronger than stated**: on this host the GTK4 immodule directory holds only `libim-ibus.so`, i.e. GTK4 has no XIM module at all, so an XIM-only answer excludes GTK4 applications, not merely Wayland |
| 5 | "a frontend stays thin (FE11)" as a constraint on the second frontend | **holds as a requirement, but the tree cannot express a second adapter inside it today**: the shipped fcitx5 adapter measures 660 code LOC against the 700 budget (§PLT-1), so a second adapter of the same surface shape pays its own budget rather than fitting in the first one's |

Premise 3's correction is worth stating in one line, because the reusable part is the whole
reason this lane is cheap at all: `libhunmin` takes a `hunmin_key_event` and returns
classify/preedit/commit answers (`hunmin_buffered_preedit_classify`, `…_display`,
`…_commit_word`), and every frontend's job is to translate its host's event into that struct
— the same shape `HunminAdapter::keyEvent` implements for fcitx5 (`docs/DESIGN-FRONTEND.md`
§11 records what the core owns and what stays a frontend's). An IBus engine is a *new*
translation of the same struct, not a new composition engine.

Premise 5 is issue #283's own open question ("whether daemon code counts against FE11's thin
budget"), seen from the measurement side: FE11 is stated per frontend, so the second adapter
is inside budget by construction — unless a frontend is read as "the Linux frontend, both
hosts", in which case 660 + N is over 700 by the second line of code. Both readings are
available in the documents today, which is why it is on the ruling list (§PLT-4).

### PLT-1 What exists today, per mechanism

Measured on this host (Linux, Ubuntu 26.04-class, GNOME/mutter session, ibus 1.5.34-rc2
installed as the system input-method framework, fcitx5 5.1.19 **library and binary in a
private prefix only**). "New" marks a mechanism no frontend in the tree implements.

| | fcitx5 (shipped) | IBus engine (measured here) | own XIM server (new) | GTK/Qt immodule (new) | stand-alone Wayland IME (new, D4) |
|---|---|---|---|---|---|
| what owns the slot | fcitx5 process | `ibus-daemon` | our daemon, `XIM_SERVERS` owner | each application | our process + compositor protocol |
| how a key arrives | `InputContext::keyEvent`, `HunminAdapter::keyEvent` | `process_key_event(keyval, keycode, state)` | XIM protocol `ForwardEvent` | toolkit IM context callbacks | compositor `input-method` events |
| preedit surface | `InputPanel` preedit (client or panel) | `ibus_engine_update_preedit_text` | XIM preedit callbacks | the widget's preedit | our own surface |
| candidate surface | fcitx5 panel, or `InputPanel` aux | `ibus_engine_update_lookup_table` + `show_lookup_table`, drawn by the IBus panel | own window | own window, in-process | own surface |
| config store | addon conf, `$XDG_CONFIG_HOME` | GSettings schema (conventional) or engine-owned ini | own file | own file | own file |
| language trigger owner | fcitx5 (FE13) | **ibus-daemon** — measured: the global `trigger` list contains `Hangul` (FE13) | our daemon decides (FE7 would apply) | we decide (FE7) | our daemon decides (FE7) |
| test home today | D1 `engine-d1-fcitx5`, D1 corpus `engine-d1-judgement`, D2 `engine-d2-ui`, D3 `run-d3.sh` | none; the same D-tier shape is reusable (§PLT-3 A) | none | none | none |

Three facts inside that table that decide more than the table's shape:

- **IBus hands the engine a keysym, not a layout.** `process_key_event(keyval, keycode,
  state)` mirrors what `HunminAdapter::keyEvent` already does, so the per-frontend mapping
  table is one more instance of a solved problem — not new logic.
- **IBus's language trigger is the daemon's, measured.** `ibus read-config` lists
  `trigger: ['Control+space', 'Zenkaku_Hankaku', 'Alt+Kanji', 'Alt+grave', 'Hangul',
  'Alt+Release+Alt_R']`. That puts an IBus engine in **FE13's** case (the platform owns the
  trigger; the frontend's duty is that the host's language reaches the engine as the layout
  slot), exactly as fcitx5 is — not in FE7's, which is the TSF/Android case.
- **The shipped fcitx5 adapter is at 660 of FE11's then-700 code LOC** —
  `tools/check-frontend-invariants.py`: "660 code LOC across hunminadapter.cpp=542,
  hunminadapter.h=50, config.h=68 (limit 700)". A second adapter is a second budget, and the
  ruling list has to say so.
  **Correction (2026-11-22, issue #322):** the budget is now **1000**, and the fcitx5 adapter
  measures 715 of it. Every "700" in §PLT is what the tool printed on 2026-11-09 and is kept as
  the measurement it was; §PLT-4's item 6 is read with the new number.

### PLT-2 The occupancy map on this host

| slot | owner here | mechanism that decides it |
|---|---|---|
| the input-method framework | **ibus** | `im-config -m` prints `ibus` for the session; fcitx5 is not the framework on this box |
| the Korean engine id `hangul` | **ibus-hangul 1.5.5** | `/usr/share/ibus/component/hangul.xml`: engine `hangul`, `exec /usr/libexec/ibus-engine-hangul`, layouts `kr`/`kr104`, rank 99 |
| the `Hangul` keysym | **ibus-daemon** | the global trigger list (above); an engine sees the key only if the daemon does not take it |
| the XIM server name on the display | **ibus** | `xprop -root XIM_SERVERS` → `@server=ibus` while `ibus-daemon -x` runs (the fcitx5 d3 notes record the same atom with `@server=fcitx`) |
| GTK3 and GTK4 input modules | **ibus** | `immodules/im-ibus.so` (GTK3) and `immodules/libim-ibus.so` (GTK4), both installed |
| Qt6 input module | **ibus** | `qt6/plugins/platforminputcontexts/libibusplatforminputcontextplugin.so` (Qt5 is not installed on this host) |
| the fcitx5 GTK module | **nothing** | `ls …/gtk-3.0/3.0.0/immodules | grep -E 'fcitx|ibus'` → only `im-ibus.so`; `fcitx5-data`/`fcitx5-modules` are installed as *dev* dependencies, the runtime binary lives in `~/toolchains/fcitx5/usr/bin`, and no GTK frontend is built there |

Two consequences a reader would otherwise skim past. First, **an IBus engine competes with
`ibus-hangul` for the same slot rather than complementing it**: it would be a second engine id
(e.g. `hunmin`) that the user selects in the same panel where `ibus-hangul` sits, and the two
can both be installed. Second, **the existing fcitx5 D3 lane cannot run on this host** — no
`im-fcitx5.so`, so `run-d3.sh`'s GTK client measures "the module was never loaded" here. That
is a host fact about the *shipped* frontend's test, not about the candidates, and it is
recorded so a later session does not read a red D3 as a regression.

### PLT-3 The options

**A — IBus engine (the first candidate, measured end to end here).**
Mechanism: a C engine process that the daemon spawns and drives over D-Bus.
*Cost, measured:* one dev package — `apt-get -s install libibus-1.0-dev` plans 18 packages
including dependencies — and a header surface of **23 `ibus_engine_*` functions**
(1.5.34-rc2), of which an engine of our shape uses ~10 (`commit_text`,
`update_preedit_text`, `update_lookup_table`, `show_lookup_table`, `hide_lookup_table`,
`forward_key_event`, plus the `process_key_event`/`focus_*`/`reset` vfuncs). The engine that
proves it is **29 lines of C** (`tools/ime-host-probe.sh` embeds it, and that is the copy the
jammy build used too): create factory, add
engine, request name. Registration needs a component XML — one file — and the only
out-of-tree route is `IBUS_COMPONENT_PATH`: upstream 1.5.34 has per-user component
directories `#if 0`-ed out
("FIXME Should we support install some IME in user dir?", `src/ibusregistry.c`), so a
packaged engine installs into `/usr/share/ibus/component` and a test engine points the
variable at its own directory. Config: a GSettings schema is the convention; the five option
rows would be a `.gschema.xml` plus `glib-compile-schemas` (present on this host) — or the
engine can own an ini, which is a frontend-choice, not a host constraint. Verification: D1 is
the shared layer's, unchanged; D2 needs an engine-object harness (the analog of
`testhunminui`'s `InputPanel` assertions: preedit text/cursor branches and the lookup table
this engine publishes); D3 is the measured one — a GTK client with `GTK_IM_MODULE=ibus`
receives the engine's commit.
*Loses:* the candidate window and the page ceiling become the **host's** (IBus panel draws
`update_lookup_table`; own UI is impossible on Wayland where only the IM server may create
popups, the same finding `docs/FCITX5-ADDON-NOTES.md` §8c records for fcitx5). It also adds a
**second Korean engine next to `ibus-hangul`** and an IBus dependency to the release
(packaging, `debian/`) that the fcitx5 `.deb` does not have today.
*Prerequisite:* the `FE13` mapping (host language → engine layout slot) and a decision that
an IBus dependency is acceptable.
*Changes the answer:* a ruling that GNOME users are not the target (then the `ibus` framework
advantage disappears), or a candidate-UI requirement that forbids the host lookup table.

**B — our own XIM server.**
Mechanism: our daemon registers a server name on `XIM_SERVERS` and speaks XIM to clients.
*Cost:* the protocol itself. The tree has **no** reusable server: `tests/e2e/xim-harness.c`
is a *client* built against libxcb-imdkit, and libxcb-imdkit's dev package is not even in
this host's apt lists (`apt-cache policy libxcb-imdkit-dev` → no candidate), so the server
would hand-roll XCB framing or vendor a protocol library. Plus a daemon, a selection/atoms
lifecycle, preedit and candidate windows of our own, and a per-display singleton.
*Loses:* coverage — X11 only, and GTK4 cannot consume it on this host (no XIM module), so
GTK4/GNOME applications are out; on Wayland XIM does not exist at all. Candidates and
preedit are our windows, so the candidate-window-drawn gate is mandatory work, not optional.
*Prerequisite:* the candidate UI, the page ceiling, and an X11-only coverage ruling.
*Changes the answer:* if the target is explicitly "X11 legacy applications plus fcitx5
users", this becomes the only mechanism that reaches a client without a toolkit module —
but it still does not reach Wayland.

**C — GTK and Qt immodules.**
Mechanism: a module loaded into each application process; no daemon.
*Cost:* two toolkits by two generations. GTK3 needs `GtkIMContext` subclassing plus the
module entry point; GTK4 needs the same through `gtk/gtkimmodule.h` (measured: shipped by
libgtk-4-dev, i.e. the route exists and is not private-header-only); Qt needs a
`QPlatformInputContextPlugin` per major version (Qt6's IBus plugin exists as the prior-art
shape). Each module is a separate artifact with its own ABI against its toolkit, and the toolkits
release annually.
*Loses:* coverage is "applications built on those toolkits that were told to load us" — no
X11-only applications, no Java, no Electron-style own-stack apps, and the user must set
`GTK_IM_MODULE`-equivalent per toolkit; there is no single "the input method" object for a
settings dialog to configure. Maintenance is 2×N modules rather than one engine.
*Prerequisite:* a ruling that per-application coverage is acceptable.
*Changes the answer:* if the requirement were "no dependency on a framework the user must
install", this is the only mechanism that has none.

**D — a stand-alone Wayland IME (the deferred D4).**
Mechanism: our process speaks a compositor's input-method protocol and draws its own
surfaces.
*Cost:* the compositor must implement the protocol — GNOME/mutter on this host is the session
and does not speak `input-method-unstable-v2`; KDE and wlroots-based compositors do. The
host also has **no Wayland development headers and no `wayland-protocols`**
(`/usr/include/wayland-client.h` and `/usr/share/wayland-protocols` both absent), so the cost
cannot even be measured here without a bootstrap. Add a text-input client path and the full
candidate-window-drawn gate.
*Loses:* everything outside compositors that implement the protocol, and the most work of the
four; #283 already records it as deferred.
*Prerequisite:* a compositor matrix, wayland-protocols, and the candidate window.
*Changes the answer:* a ruling that GNOME/Wayland coverage is the target *and* that a
compositor without the protocol is acceptable to exclude — which would still be priced
against A, whose Wayland story is "whatever the compositor already bridges".

**E — do nothing (keep fcitx5 as the only Linux frontend).**
Mechanism: none.
*Cost:* zero.
*Loses:* GNOME users, on this host measured rather than assumed: the framework `im-config`
selects is `ibus`, so reaching them means installing fcitx5 *and* switching the framework —
which is exactly the friction the lane exists to remove. Their alternative stays
`ibus-hangul`.
*Changes the answer:* a ruling that 0.4 ships without a second Linux frontend.

**F — A, with the host's extras counted as the candidate's.** IBus's `-x` XIM server
(measured: `@server=ibus`) and its GTK3/GTK4/Qt6 modules are IBus's own frontends, not ours:
an IBus engine inherits X11-application coverage and every toolkit IBus ships a module for,
at zero frontend cost. That is the mechanism behind #283's "widest coverage" sentence, and it
is why A and B are not additive: B re-implements the part of the stack A inherits, and the
part it cannot inherit (wayland) is D's.

### PLT-4 What a ruling has to include

Each item is a sentence the answering ruling must contain, phrased so an implementation
cannot settle it by default; the last one is the issue's own verification line.

1. **Target coverage** — all desktop applications, or X11/GTK/Qt only, or "whatever the
   chosen framework already reaches". This decides between A, B, C and D more than any cost
   row does.
2. **Is an IBus dependency acceptable** (a framework the user may have to install and select),
   or must hunmin own the daemon. #283's second decision, restated here only as a pointer.
3. **Language-trigger ownership** — FE13 (host owns the trigger; the frontend maps the
   outcome) or FE7 (the frontend owns a key). Measured input: IBus's daemon owns `Hangul`,
   fcitx5's does too, so the current frontends are both FE13.
4. **Candidate UI and page ceiling** — host lookup table (A, C-in-process, D-own) or our own
   window; and how many candidates a page holds, because the engine publishes the page size.
5. **Config backend** for the same five option rows — GSettings (A's convention), ini, or our
   own dialog — and whether one backend can serve two frontends.
6. **Whether a second frontend's code counts against FE11 individually** (two budgets — 700
   when this was written, 1000 since 2026-11-22)
   or the Linux frontend is one budget in total, given the shipped adapter is already at 660.
7. **D3 placement and budget** — whether the IBus lane joins `run-d3.sh` as a stack argument
   or gets its own runner, and which ctest label pays for it (`tools/ci-time-budget.sh`
   before the first added test, per `AGENTS.md`).
8. **Packaging** — distribution name, `debian/Build-Depends` (libibus-1.0-dev's 18 packages
   measured above), and FE14's data-terms requirement for whatever ships beside the engine.
9. **Voice host** — voice input stays refused on the new frontend until a decision says
   otherwise (the existing frontends' answer; #283 lists it).

The ruling is complete when issue #289's verification line is satisfiable: all candidates
priced with cost, coverage and verification shape; the decision recorded in `docs/` and the
wiki only after the ruling.

### PLT-5 Summary

| option | mechanism | coverage measured on this host | cost, named | loses | verification shape |
|---|---|---|---|---|---|
| A IBus engine | daemon hosts engines over D-Bus | GTK3, GTK4, Qt6, X11 (via IBus's own XIM server) — **driven end to end here** | 1 dev package (18 with deps); 23-symbol API, ~10 used; 29-line probe; 1 component XML; GSettings schema | host owns candidates, pages and the trigger; a second Korean engine; an IBus dependency in the release | D1 shared layer as-is; D2 engine-object harness; D3 GTK client via `run-d3.sh` |
| B own XIM server | our daemon speaks XIM | X11 only, **GTK4 excluded** | protocol server (no dev package on this host), own daemon, own windows | Wayland, GTK4, a singleton per display | own client harness (dkit) + candidate gate |
| C immodules | loaded into each application | apps built on GTK3/GTK4/Qt that were told to load us | 2 toolkits × 2 generations, per-toolkit ABIs | X11-only apps, Java, own-stack apps; no single IM object | in-process tests per toolkit + candidate gate |
| D Wayland IME | our process + compositor protocol | compositors that implement it; GNOME here does not | protocol + surfaces; **not measurable here** (no wayland headers) | most of the tree of coverage, most work | own harness + candidate gate |
| E do nothing | — | whatever fcitx5 reaches, after the user installs and switches | zero | GNOME users (framework here is `ibus`) | existing fcitx5 tiers |

If a starting point is wanted rather than a menu: **A keeps every requirement in
`docs/SPEC-FRONTEND.md` satisfiable with the least new code, and its deciding cost is that
candidates, pages and the language trigger move to the host** — the same trade the fcitx5
frontend already makes, so the two frontends would then agree in shape as well as in text.
What would change it: a ruling that the IBus dependency is not acceptable (§PLT-4 item 2), or
one that requires our own candidate window (item 4), both of which move the answer to B or D.

### PLT-6 Provenance

- Host: Linux (`resolute`-class Ubuntu, kernel 7.0.0-42-generic), GNOME/mutter session live on
  the default display; worktree
  `~/orca/workspaces/hunmin/0.4-t1-2-platform-decision-ibus-engine-vs-altern`, branch
  `scobyseo/0.4-t1-2-platform-decision-ibus-engine-vs-altern`, base `a0a472d`. Measured
  2026-11-09 (KST).
- **Executed here, quoted as measurements**: `apt-get -s install libibus-1.0-dev` → 18 `Inst`
  lines; `pkg-config --modversion ibus-1.0` after `dpkg -x` of the dev package and its
  headers (note: the unversioned `libibus-1.0.so` symlink points at a runtime `.so.5` that
  only the runtime package ships, so a hand-extracted prefix links against the system
  library); `grep -oE 'ibus_engine_[a-z_]+' ibusengine.h | sort -u | wc -l` → 23;
  `python3 tools/check-frontend-invariants.py` → the 660/700 line quoted;
  `im-config -m` → `ibus`; `xprop -root XIM_SERVERS` → `@server=ibus`; the immodule
  directories (`gtk-3.0/…/immodules/im-ibus.so`, `gtk-4.0/…/immodules/libim-ibus.so`,
  `qt6/plugins/platforminputcontexts/libibusplatforminputcontextplugin.so`);
  `find ~/toolchains/fcitx5/usr -name 'im-fcitx5*'` → no hit (and the system immodule
  directory lists only `im-ibus.so`); `dpkg -c libgtk-4-dev*.deb | grep gtkimmodule` → the
  header ships; `cat /usr/share/ibus/component/hangul.xml`; `ibus read-config` for the
  trigger list.
- **The end-to-end probe, committed so the number stays re-derivable:**
  `tools/ime-host-probe.sh` boots a private `Xvfb`, a private session bus and `ibus-daemon -x
  -c /usr/libexec/ibus-memconf -p disable`, builds the 29-line engine from source, points
  `IBUS_COMPONENT_PATH` at a component XML for it, and drives the repository's own
  `tests/e2e/gtk-harness.py` with `GTK_IM_MODULE=ibus`. On this host it printed: `engine
  listed: 1`, `engine processes: 1 spawned by the daemon`, `commits in the client: 8 (keys
  sent: 4)` — 8 because the probe commits on press and release alike. `/proc/self/maps` inside
  the client shows `im-ibus.so` mapped, so the text arrived through the real GTK module, not
  GTK's fallback.
- **The probe was falsified before it was trusted.** Re-running it with the component XML's
  `exec` replaced by `/bin/true` (engine registered, nothing answers) turned the transcript
  into raw keys — `TEXT:r`, `TEXT:rk`, `TEXT:rkd`, `TEXT:rkdk` — and the script exited 1. So
  "the client holds the committed character" is a discriminator, not a fixture property.
  Two measurement defects were caught this way and fixed in the script, not papered over: `tr
  -cd '가'` counts bytes and reported 24 commits for 8, and `pgrep -f "probe-engine"` counted
  a previous session's leftover process as this run's spawn.
- **Two host traps this measurement paid for, both already recorded for fcitx5 and both true
  for IBus:** GDK prefers a Wayland display over `DISPLAY` (measured: `Gdk.Display` is a
  `GdkWaylandDisplay` with `DISPLAY=:97` set, so the harness must run with `GDK_BACKEND=x11`
  — the same class of trap as `docs/FCITX5-ADDON-NOTES.md` §8), and the harness's `MODULE:`
  line hardcodes the string `im-fcitx5.so`, so it reports `none` for any other module and
  cannot be used as evidence as-is (the maps check above is what replaced it).
- **Read, not executed**: upstream IBus 1.5.34 source — `src/ibusregistry.c` (the `#if 0`
  user-component comment and `IBUS_COMPONENT_PATH` are read from it) — fetched from
  `github.com/ibus/ibus`; LGPL-2.1, read for semantics, nothing copied. GNOME's lack of
  `input-method-unstable-v2`, KDE/wlroots support for it, and `ibus-hangul`'s GPL-3 licence
  are prior art read elsewhere, not measured here. Qt5 coverage is a statement about this
  host (not installed), not about Qt5.
- **Not measured, and why**: the Wayland half of A's coverage (a compositor round is needed —
  the host has neither wayland headers nor a compositor that speaks the protocol); the
  candidate-window gate for every option (it needs the panel capture harness that does not
  exist yet); IBus preedit/lookup-table delivery into a client (the probe committed only —
  preedit is the API's, unexercised); and the D1/D2 harness shape, which is a design sentence
  here, not a test written.
- Changed by this section's branch: `docs/OPTIONS-MEASURED.md` (the header count, the prefix
  list, the table row and this section), `README.md` (its one-line index row), and
  `tools/ime-host-probe.sh` (new: the reproducible probe described above; `--help` is not
  implemented, its header comment is the usage). No engine, layout or frontend code; no
  requirement text; no board or `docs/REMAINING-WORK.md` status.
- Deliberately untouched, with the reason: the harness's fcitx5-specific `MODULE:` regex and
  `run-d3.sh`'s fcitx5 startup block are defects *if* A is ruled, and the whole point of the
  ordering is that they are not defects yet — fixing them here would be building one option.
- Issue #289 stays open and decision-gated; so does #283. Nothing in this section chooses,
  and the ruling is the maintainer's
  (`wiki/decisions/decisions-belong-to-the-maintainer.md`).

### PLT-7 The Ubuntu 22.04 target (scope set by the maintainer, 2026-11-09)

The maintainer's words, verbatim:

> 이 작업의 목표로 ubuntu 22.04 를 위한 배포판을 추가하자.

That sentence turns the question from "which host mechanism" into "which host mechanism can
a jammy package contain", and the answer is measurable, because jammy's own archive decides
it. Read from `archive.ubuntu.com/dists/jammy/{main,universe}/binary-amd64/Packages.gz` on
2026-11-09, amd64:

| package | jammy | pocket | against this tree |
|---|---|---|---|
| `ibus`, `libibus-1.0-dev`, `ibus-gtk3`, `ibus-gtk4` | 1.5.26-4 | main | the engine API an IBus frontend needs is present — the 29-line probe **compiles against these headers** (measured, commands below) |
| `ibus-hangul` | 1.5.4-1build2 | main | the Korean engine slot is occupied on jammy too, not only on this host |
| `fcitx5`, `libfcitx5core-dev`, `fcitx5-modules-dev`, `libfcitx5core7` | **5.0.14-1** | universe | **below the tree's 5.1.13 floor** (`FCITX_ADDON_FACTORY_V2` first appears in 5.1.13 — `frontends/fcitx5/CMakeLists.txt`) |
| `cmake` | 3.22.1 | main | equals `cmake_minimum_required(VERSION 3.22)` |
| `debhelper` | 13.6 | main | `debhelper-compat (= 13)` is satisfied |
| `libhangul-dev`, `libxkbcommon-dev`, `libxcb1-dev`, `libglib2.0-dev`, `python3` | 0.1.0+git20191003, 1.4.0, 1.14, 2.72.1, 3.10.4 | main | the core's own build dependencies are all present |
| `libxcb-imdkit-dev` | 1.0.3-1 | universe | **present** — this corrects §PLT-3 B: "no dev package" was a fact about *this host's* apt lists, not about jammy, so an XIM server is not packaging-blocked on jammy, only coverage- and protocol-blocked |
| `libgtk-4-dev` | 4.6.2 | main | the GTK4 immodule route is buildable on jammy |

**The blocking fact, in one line:** today's `debian/control` requires
`libfcitx5core-dev (>= 5.1.13)` and `fcitx5-modules-dev (>= 5.1.13)`, jammy has 5.0.14, so
`dpkg-checkbuilddeps` fails before a line compiles — and even forced, `Depends: fcitx5` on
jammy installs 5.0.14, which cannot load an addon built against 5.1.13's factory macro. **A
jammy distribution is therefore not a port of today's package; it is a package whose
frontend jammy can host.** That is why this subsection belongs to this section rather than
to a packaging checklist: the distro target decides the frontend question.

> **Note added 2026-11-22 (issue #322), not a rewrite of the measurement above.**
> The floor is now **5.1.7**, not 5.1.13, and the two APIs are version-guarded
> (`frontends/fcitx5/CMakeLists.txt`). The finding for jammy is unchanged and
> in fact stronger — jammy's 5.0.14 is below 5.1.7 as well — so a jammy package
> still cannot carry the fcitx5 addon; but the *reason* now reads "below 5.1.7",
> and the "5.1.13 floor" in the paragraph above is the state at the time it was
> measured, kept as the record of that run.

**The 22.04 target is decided (2026-11-09).** The maintainer answered the paths above with
one sentence:

> 22.04 release는 ibus만 지원하면 돼. fcitx5는 포기.

So the jammy package ships **an IBus engine** — §PLT-3 option A — and carries **no fcitx5
dependency in any form**: not an archive dependency, not a bundled build, not a private
prefix. The record, with what the sentence settles and what it leaves open, is
`wiki/decisions/2026-11-09-the-22-04-release-ships-ibus-only.md`.

What that package costs and what it gives up:

- *Cost:* the IBus frontend has to exist first (§PLT-3 A). Its `Build-Depends` is
  `libibus-1.0-dev` from jammy **main**, plus the core's own dependencies; packaging gains one
  component XML and one config store (GSettings schema or an engine-owned ini); `debian/`
  gains either a second packaging dir or a build-profile branch.
- *Coverage on jammy:* GTK3, GTK4 and XIM arrive from `ibus` 1.5.26 and its modules, all
  measured present in the table above.
- *Loses:* the candidate window and the page ceiling are jammy's IBus panel, and jammy users
  get a second Korean engine beside `ibus-hangul` 1.5.4.

**Why the fcitx5 addon is not in this package.** jammy's `fcitx5` is 5.0.14, below the
tree's 5.1.13 floor, so the addon would need fcitx5 built from source and a `Depends: fcitx5`
that jammy's archive cannot satisfy — a private dependency for one target, which is what
"fcitx5는 포기" retires. The measurement stays in the table above: if a future jammy release
moves `fcitx5` past 5.1.13, the cost of putting the addon back is re-readable from it.

The packaging decision this target forces, and which is still open: **one source package can
no longer ship one binary package.** Split by frontend (`hunmin` core / `hunmin-fcitx5` /
`hunmin-ibus`) and `apt install hunmin` stops bringing an IME; or keep `hunmin` as the fcitx5
package and give the jammy package its own name. That changes what 0.3's users get with a
plain `apt install hunmin`, so it is a ruling and not a port.

**Verified on the target, in a VM (2026-11-09).** A 22.04 VM (`ubuntu-24.04` is the CI
runner; this one is the *target*) was provisioned from the cloud image and driven over SSH:
Ubuntu 22.04.5 LTS, `libc6 2.35-0ubuntu3.15`, `IBus 1.5.26`, `libibus-1.0-dev 1.5.26-4`. In
it the tree configures and builds with no fcitx5 present (the addon is skipped, 102 tests
register), the suite passes apart from the tests that skip by design, and
`tools/ime-host-probe.sh` **PASSES with its own build against jammy's headers**: `engine
listed: 1`, `engine processes: 1 spawned by the daemon`, `commits in the client: 8 (keys
sent: 4)`. So the engine story is no longer header-compilation on the wrong distro — it is
driven, on 22.04, from an engine compiled there.

**Not yet verified: the `.deb` itself.** `dpkg-buildpackage` has not been run on the 22.04 VM,
so the package build, its `Build-Depends` resolution and its install are still open; the VM
exists precisely to close that next. Nothing here claims a jammy artefact exists.

**The three packaging questions, decided the same day** (`wiki/decisions/2026-11-09-22-04-packaging-names-and-the-ci-shaped-dev-vm.md`):

- **The jammy package gets its own binary package name** (`hunmin-ibus`); the existing
  `hunmin` package keeps shipping the fcitx5 addon unchanged, so `apt install hunmin` means
  the same thing on both targets.
- **hunmin never redistributes fcitx5** — no bundled build, no private prefix, no second
  source package, for this target or any later one. The addon may depend on a distro fcitx5
  above the 5.1.13 floor; it may not carry one.
- **CI builds the release artefacts**, with development in a VM shaped like the GitHub runner
  so a host-versus-runner difference stops being a reason a run goes red. The VM's own shape
  is not named by the ruling, and `ubuntu-latest` moves, so "like CI" is a target to measure
  rather than a property a VM has once.

What remains open here is therefore not the packaging but the tier-C model: §PLT-8 records the
measurement (a word-ending symbol and a digit are indistinguishable in tier A's stream) and the
three repairs, because item 1's *outcome* — the adapter delivers at the key the engine commits
on — is decided while the mechanism that makes the corpus assert it is not.

**Commands behind the numbers above** (re-derivable, no root): the inventory is
`curl -s http://archive.ubuntu.com/ubuntu/dists/jammy/{main,universe}/binary-amd64/Packages.gz`
parsed for `Package`/`Version`/`Architecture`/`Filename`; the header check is
`dpkg -x libibus-1.0-dev_1.5.26-4_amd64.deb` (and `libibus-1.0-5`, `libglib2.0-dev`) followed
by `cc -o jammy-hdr-engine jammy-probe-engine.c -I<jammy>/include/ibus-1.0 …`; the run is
`HUNMIN_PROBE_ENGINE=<that binary> tools/ime-host-probe.sh`. The engine source is the one
`tools/ime-host-probe.sh` writes, extracted rather than retyped, so the jammy build and the
native build are the same 29-line body.

## PLT-8 — the tier-C model asks the layer, instead of projecting tier A

**Decided 2026-11-09** ("그래", on the reading that the scoring tools ask the engine rather
than the product deferring delivery). This section is the measurement that forced the
question and the shape of the answer.

**Measured: the shared layer commits on the key that ends the word, under both policies.**

| keys | word (`HUNMIN_COMMIT_AT_BOUNDARY`) | syllable (`HUNMIN_COMMIT_PER_SYLLABLE`) |
|---|---|---|
| `jfsh` (안 + ㄴ) | commit `''`, preedit `안ㄴ` | commit `안`, preedit `ㄴ` |
| `kf.` (가 + `.`) | **commit `가.`** | **commit `가.`** |
| `kf4` (가 + a digit) | commit `''`, preedit `가ㅛ` | commit `가`, preedit `ㅛ` |
| `kfks ` (가나 + space) | commit `가ᄀᅠᆫ` | commit `가` then `ᄀᅠᆫ` on the space |

**Measured: tier A cannot distinguish the two delivery reasons.** In tier A's stream a
word-ending symbol and a committed digit both appear as "commit non-empty, preedit empty". A
local rule that catches `.` also fires on `1`: applying one to `case-sebeolsik-final` changed
11 events, eight of them digits. That case's previous `.gold` was produced by such a rule, so
it placed `가.` on the following space and merged `4"`+`~` into a single later commit.

**Implemented, in four places:**

- `hunmin-sim --layer word|syllable` replays `--keys` through `hunmin_buffered_preedit`
  instead of the per-syllable `hunmin_ic`, so the layer's own per-key answers are obtainable
  from the command line. The default is unchanged: tier A's stream still comes from
  `hunmin_ic`, so the goldens stay reproducible.
- `tools/trace-check.py` asks it — leg 2 is now "the `.gold` equals the layer's stream on the
  same keys, event for event" — and hands the per-event list to the runner through
  `HUNMIN_TRACE_EXPECT`, so the checker's expectation and the emitter's `TestFrontend`
  assertions cannot disagree.
- `frontends/fcitx5/test/trace-emit.cpp` uses that list for both the queue it asserts and the
  `commit` column it writes. The column used to be the tool's own derivation, which is why a
  recorded trace placed deliveries one key late.
- `cmake/HunminConformanceTests.cmake` passes `--sim $<TARGET_FILE:hunmin-sim>`, so the check
  does not depend on where a developer's build directory happens to be.

**What changed in the corpus: one file, three events.**
`tests/conformance/x11/case-sebeolsik-final.trace.gold`: `가.` moved from the space to the `.`
key, and `4"~` split into `4"` on `M` and `~` on the space. The delivered text is unchanged
(leg 3), and the `.trace.in` was not touched — it is still tier A's record, verified identical
to a fresh regeneration. 42 tier-C tests pass on this host with the new model.

**What this deliberately leaves as it was:** the emitter keeps its own derivation for a trace
that arrives without `HUNMIN_TRACE_EXPECT` (a hand run of the binary), and delivery at
teardown is still covered only by the cumulative-total leg, because the runner flushes the
last word with no event to report it.

---

## IBC — the IBus frontend's settings: five rows, where they live, and what edits them

Status: **decided 2026-11-22** (issue #327). The four choices the maintainer made are recorded
in §IBC-4 with his words; §IBC-5 is a measurement taken *after* that ruling that changes how
the choice is tested, not what is built. Nothing in this section is implemented yet, and the
decisions that survive the ruling are listed in §IBC-6.

The question: the IBus frontend runs on engine defaults and two environment seams
(`HUNMIN_IBUS_LAYOUT`, `HUNMIN_IBUS_AUTOSWITCH`, both test/evaluation seams). A user cannot
change a layout, the commit unit or the automatic switch, and `docs/TESTING.md`'s
issue-#316 table carries the two rows this leaves empty ("no config backend yet").

### IBC-0 The premises, checked first

| # | premise | verdict |
|---|---|---|
| 1 | "the IBus engine has no config backend" (`docs/TESTING.md`, #316) | **holds**: zero stored rows; `hunmin_ibus_engine_init` reads two env vars and nothing else |
| 2 | "a GSettings schema is the convention for an IBus engine" (`docs/OPTIONS-MEASURED.md` §PLT-3) | **holds on the target**: `ibus-hangul` 1.5.5's installed schema is `org.freedesktop.ibus.engine.hangul`, and its `src/engine.c` opens it with `g_settings_new` and reloads on `changed` — read for semantics, GPL-3, nothing copied |
| 3 | "IBus has its own config service, so no schema is needed" | **half, and the half that fails**: shipped on jammy (`ibus-dconf` and `ibus-memconf` in `ibus` 1.5.26-4; `ibusconfig.h` in `libibus-1.0-dev`), but on this host's 1.5.34 no owner for `org.freedesktop.IBus.Config` appears — measured twice, §IBC-2 |
| 4 | "the settings code fits inside the frontend" | **holds within the 1000 limit, not the >=100 target**: the IBus frontend measured 698/1000 at the 2026-11-22 IBC record and 917/1000 after #467/#462 moved the store outside counted `src/`; FE11 headroom is an open maintainer ruling. What does *not* fit is the settings *surface*: a capture widget and a layout picker are not adapter code (§IBC-4) |
| 5 | "the engine can be set to all five rows" | **4 of 5**: layouts, commit unit, autoswitch and language have setters; **a key list has none** |

Premise 4's measurement, `python3 tools/check-frontend-invariants.py` (after rebasing onto the
2026-11-22 budget ruling):

```
I8 frontend stays inside the thin-adapter budget -- 715 code LOC across
   hunminadapter.cpp=597, hunminadapter.h=50, config.h=68 (limit 1000)
I8 the IBus frontend stays inside the thin-adapter budget -- 698 code LOC across
   hunmin_engine.c=246, hunmin_state.c=368, main.c=22, hunmin_engine.h=20,
   hunmin_state.h=42 (limit 1000)
```

An earlier draft of this section was written against a worktree based before that ruling and
concluded there were two lines of headroom. The conclusion was wrong, and the error is worth
naming because it is the cheap one to make: the base was stale, the figure was copied from a
run of the old tree, and the *recommendation* below rested on it. It does not any more — 3(a)
needs a capture widget, and that is what forces the surface out of the adapter (§IBC-4).

### IBC-1 The five rows, and what each frontend already stores

| row | engine surface | fcitx5 | TSF | Android | IBus |
|---|---|---|---|---|---|
| Hangul layout | `hunmin_state_set_layouts` | `HangulLayout` | `HangulLayout` | settings window | **none** (`HUNMIN_IBUS_LAYOUT`) |
| Latin layout | same | `LatinLayout` | `LatinLayout` | settings window | **none** |
| commit unit | `hunmin_state_set_commit_policy` | `CommitBehavior` | `CommitUnit` | — | **none** |
| automatic switch | `hunmin_state_set_autoswitch` (data-gated) | `AutoSwitch` | — | `autoswitch` | **none** (`HUNMIN_IBUS_AUTOSWITCH`) |
| language-key list | **none** | fcitx5 owns the trigger (FE13) | `HangulEngKeys` | `KeyAction` bindings | **none**, hardcoded |

The fifth row is the one with no engine surface at all: `hunmin_ibus_translate_key` marks
`Hangul` (0xff31) and `Alt_R` (0xffea) as the language key by literal comparison, and the Hanja
key (`Hangul_Hanja`, `Control_R`) is a second hardcoded pair in `hunmin_process_key_event`. The
Hanja key is deliberately **not** one of the five; TSF stores it, this frontend does not, and
nothing in the ruling moved it.

The fifth row is also the one whose meaning is not free, measured:

```
gsettings get org.freedesktop.ibus.general.hotkey trigger
['Control+space', 'Zenkaku_Hankaku', 'Alt+Kanji', 'Alt+grave', 'Hangul', 'Alt+Release+Alt_R']
```

`Hangul` is in the daemon's trigger list, so on an XKB `kr` layout the daemon consumes the key
and `process_key_event` never sees it; the engine's language path is reachable on `us`, where
the physical key reports `Alt_R`. That is why `tests/manual-checklists/ibus-real-use.md` expects
`"raw":65514`. A stored key list is therefore true in one of two ways: it also removes its keys
from the daemon's trigger list (the row means "the 한/영 key is this"), or it only narrows what
the engine accepts (the row means "of the keys the daemon forwards, these switch"). The ruling
took the first (§IBC-4), which makes the setting's owner the daemon's GSettings schema as well
as ours — a coupling recorded here rather than discovered during implementation.

### IBC-2 The options

**A — GSettings schema + a separate setup application.** Mechanism: one
`.gschema.xml` under `/usr/share/glib-2.0/schemas`, `glib-compile-schemas` at install, the
engine opens the schema and reloads on `changed`, a setup binary writes it and is launched from
the panel's Preferences through the component XML's `<setup>` element. *Cost:* one schema file,
one `glib-compile-schemas` packaging trigger, one binary outside the frontend's counted files,
one `<setup>` line. *Measured availability:* `gsettings`, `dconf` and `glib-compile-schemas` are
on this host; jammy's `libglib2.0-*` was already in §PLT-7's table; the panel binary carries
`panel_append_preferences_menu` and `panel_show_setup_dialog`, and `ibus-hangul`'s component XML
wires exactly that (`/usr/share/ibus/component/hangul.xml`, `<setup>` on line 26) — prior art,
read only. *Loses:* the dconf database is a per-uid singleton, so a test cannot isolate it
(§IBC-5).

**B — IBus's own config service (`org.freedesktop.IBus.Config`).** Mechanism: the engine calls
`ibus_bus_get_config()` / `ibus_config_get_value()`; the daemon runs a config component
(`ibus-dconf` persists, `ibus-memconf` is in memory). *Cost:* no schema, no new file, no new
binary, and the value arrives on the daemon's existing connection. *Measured:* shipped on jammy
(`ibus_1.5.26-4_amd64.deb` carries both `/usr/libexec/ibus-dconf` and `/usr/libexec/ibus-memconf`;
the dev package carries `ibusconfig.h`, `ibusconfigservice.h`, `ibusproperty.h`), but **on this
host's 1.5.34 the service name is never owned** — measured under a private `dbus-run-session`
twice, once with `-c /usr/libexec/ibus-memconf` and once with `-c default` (which spawns
`ibus-dconf`): the component process exists, `gdbus` reports
`GetNameOwner org.freedesktop.IBus.Config` → `NameHasNoOwner`, and
`/org/freedesktop/IBus/Config` → `no object at path`. *Loses:* it is a store that works on the
release target and not on the development distro, and `ibus read-config` on 1.5.34 reads GSettings
directly, so the API and the tooling no longer agree about where the values are.

**C — engine-owned ini/JSON + a CLI or GUI.** Mechanism: `$XDG_CONFIG_HOME/hunmin/ibus.json`,
read at engine start, watched with `inotify` or re-read on focus for live apply; a tool writes it.
*Cost:* we own the format, the atomic write, the schema-less validation, the file lock and the
change notification, plus the UI. *Loses:* nothing outside the tree can edit it — no
`gsettings` CLI, no `dconf-editor`, no distro-wide configuration management — and a test's
isolation becomes trivial (an environment variable), which is the one thing A cannot buy.

**D — IBus properties only, no store.** Mechanism: a `PROP_TYPE_MENU` property and a
`property_activate` vfunc; the panel draws the menu. *Cost:* the API exists at both floors
(`ibusproperty.h` `PROP_TYPE_MENU`/`PROP_TYPE_RADIO`/`PROP_TYPE_TOGGLE`, `IBusEngineClass::property_activate`),
and the engine already registers one `PROP_TYPE_NORMAL` property for the mode indicator.
*Loses:* a property is per-engine-process state; without a store the setting dies with the
daemon, and a 15-row layout picker in a panel menu is a bad picker. It is a *UI channel*, not a
backend — this is why the ruling pairs it with a store rather than choosing it.

**E — do nothing.** *Cost:* zero. *Loses:* the two gap rows in `docs/TESTING.md` stay gaps, and
the 22.04 artefact ships an IME whose layout is only changeable by editing an environment
variable.

**F — one store shared by every frontend.** *Cost:* the store would have to be readable from
Windows (registry today), Android (`SharedPreferences`) and Linux. *Loses:* it is not one
mechanism but three with a shared vocabulary, which is what the option *names* already are
(`HangulLayout`/`LatinLayout`/`CommitUnit` in TSF mirror the fcitx5 addon). The vocabulary is
the sharing that is affordable; the file is not.

### IBC-3 What a ruling had to include

1. **Which rows are the user's** — the five, or a subset with the rest fixed.
2. **Where the values live**, and who owns that file.
3. **What edits them** — a panel menu, a separate application, or a command line only.
4. **Whether a change reaches a running engine**, or the next start.
5. **Whether the fifth row may edit the host's own trigger list** (the `Hangul` entry above).
6. **Packaging** — which binary package carries the surface and what dependency it may add.

### IBC-4 The ruling (maintainer, 2026-11-22)

> 3 -> a로 설정할 수 있어야 함.
>
> 나머지는 추천대로 갈게.

Which is: **the five rows, all settable (option (a) of the row question)** — and the rest as
recommended, so:

- **Store: A, a GSettings schema** (`org.freedesktop.ibus.engine.hunmin`), one file, no new
  process. Deciding reason: the same slot's prior art, a `gsettings` round trip as a test, and
  nothing new to package. Would change it: the measurement in §IBC-5 being unacceptable.
- **Surface: a separate setup binary**, launched by the panel's Preferences through `<setup>`,
  with **key capture** for the fifth row rather than a typed keysym name — TSF15's rule
  (2026-10-18: a hand-typed `v1:229:0` bound nothing) applies to any platform where a key
  identifier can be typed by hand. Deciding reason: capture needs a real widget, and a widget
  is not adapter code — an engine-side process would put UI in the file whose size FE11
  measures. (The 1000-line budget would have admitted a panel menu; it would not have admitted
  a capture dialog, so the reason survives the correction in §IBC-0.)
- **Fifth row: the engine's list plus the daemon's trigger list.** The setting removes its keys
  from `org.freedesktop.ibus.general.hotkey trigger`, so the row means what a user means by it.
  Deciding reason: a row that cannot change the behaviour it names is a UI that lies.
- **Live apply: yes.** Deciding reason: the shared layer already delivers the word in flight
  when a policy changes (`CommitPolicyChangeDeliversTheWordFirst`), so this is a signal
  subscription, not a new mechanism.
- **Packaging: a separate binary package** for the surface, so an IBus-only install does not
  pull a toolkit in. Deciding reason: the 2026-11-09 jammy ruling keeps that artefact free of
  dependencies it does not need.
- **Requirement: `docs/SPEC-FRONTEND.md` §FE17**, with its `docs/REQ-MAP.md` row. Deciding
  reason: a ruling that five rows are the user's is a requirement, and a requirement has one
  home.

**Implemented 2026-11-22 (store only).** `frontends/ibus/schema/org.freedesktop.ibus.engine.hunmin.gschema.xml`
holds the rows and their defaults (the five FE17 rows plus the #462 candidate/suggestion rows);
`frontends/ibus/store/store.c` (declared by `frontends/ibus/store/settings.h`) is the only reader, and
`hunmin_engine.c` applies it at init and re-applies on GSettings' `changed`. Two facts came out of
building it that the analysis did not contain:

- **The shipped default layout is `sin3-p2`, and writing it first turned thirteen tier-D2 cases
  red.** The fcitx5 addon and the TSF DLL default to `sin3-p2`; this frontend had no store, so it
  ran on the layer's built-in `dubeolsik`. Writing `sin3-p2` into the schema changed what the D2
  cases composed, because that tier inherited the shipped default instead of stating the layout
  its key sequences are about. The first repair was the wrong one — reverting the default to
  `dubeolsik` — and the maintainer caught it ("sin3-p2에서 테스트가 깨지면 안되는데?"). The right
  repair is in the fixture: `IbusUiTest::SetUp` now sets `HUNMIN_IBUS_LAYOUT=dubeolsik` for the
  cases that need it, so the tier says what it asserts and the shipped default is free to move.
  Verified both ways: with the schema default at `sin3-p2` and at `dubeolsik`, every key-path
  case stays green; the only case that fails on a default change is
  `SettingsTest.DefaultsAreTheDocumentedOnes`, which pins the default on purpose. The default is
  now `sin3-p2`, so the three frontends agree, and an IBus user who was on `dubeolsik` sees a
  change — one schema line reverts it.
- **The fifth row costs nothing in ABI and everything in grammar.** `hunmin_*` symbols are
  unchanged (the append-only list is untouched) because the row is frontend data; what it does
  need is the two refusals §IBC-2's measurement found — `Release` (parses, can never fire here)
  and `Meta` (IBus logs `IBUS-CRITICAL` and returns FALSE). Both are refused in
  `hunmin_ibus_key_entry_reason` before IBus is asked, and `engine-d1-ibus-settings` pins them.

At the 2026-11-22 store-only implementation the IBus frontend measured 923 of FE11's 1000 code
LOC (`settings.c=176`), which is what the 2026-11-22 budget raise bought: the same work against the
old 700 would have needed a budget ruling first. After #467/#462 the reader/application and its
declarations moved to `frontends/ibus/store/` (the counted `src/` files now hold no settings
implementation): `tools/check-frontend-invariants.py` reports 917/1000 (engine 386, state 437,
main 22, headers 72); the >=100-line FE11 target is not settled and needs a maintainer ruling.

**The window (2026-11-22).** `frontends/ibus/settings/main.c`, launched from the panel's
Preferences through the component XML's `<setup>` (the hook `ibus-hangul` uses: measured on this
host's `/usr/share/ibus/component/hangul.xml`, and IBus's GTK3 panel carries
`panel_append_preferences_menu` / `panel_show_setup_dialog`). Five rows, no OK/Apply: every change
goes straight to the schema, which is what the live-apply ruling means from the window's side.
The key row is CAPTURE, not a text field — TSF15's rule, and the spelling of a captured key is
`hunmin_ibus_key_entry_from_event` in `frontends/ibus/store/store.c`, not the window, so the UI cannot hold a second
opinion about `Alt_R` or about the two corners the engine refuses.

Two costs the IBus UI lane paid, now stated as requirements rather than host
inventory: the GTK3 dev files are needed at build time (extracting a dev
package is one way to supply them when the runtime alone is present — repoint
the `.pc` include/lib dirs and relink any dangling `.so` symlink); and GDK
picks Wayland over `DISPLAY`, so a headless check needs
`GDK_BACKEND=x11` — without it the window never maps and `xwininfo` shows
nothing. The CMake
target is optional (`pkg_check_modules(GTK3 QUIET …)`), so the engine and its store build on a
host with no toolkit at all.

Packaging follows §IBC-4: the schema ships in `hunmin-ibus` (the engine reads it), the window in
`hunmin-ibus-settings` (it needs GTK3), and `hunmin-ibus` only Recommends it, so the 22.04
artefact still installs with no toolkit. Build-Depends gains `libgtk-3-dev`, present in jammy main.

**The fifth row's other half (2026-11-22).** `hunmin_ibus_store_reconcile_triggers` removes the
row's keys from `org.freedesktop.ibus.general.hotkey.trigger` and records what it took in the
schema's `managed-triggers`, so a key that leaves the row is given back. Two details that the
implementation forced:

- **The match is by keysym, not by (modifiers, keysym).** The daemon's entry for the physical
  Han/Eng key on XKB `us` is `Alt+Release+Alt_R` while the row stores `Alt_R` (§IBC-1's
  measurement), so a modifier-exact match would leave that entry in place and the row would name
  a key the engine never receives. The cost is that a daemon binding differing only in modifiers
  goes too — it is recorded and restored with the rest.
- **It writes only what changed.** Every engine start runs the reconcile, and a write to the
  daemon's schema is a write to the person's settings.

**A structural consequence, stated rather than smuggled.** The store's plumbing — the schema
handle, the grammar, the trigger list and the store→engine reader/application — lives in
`frontends/ibus/store/`, compiled into a small library that the engine and the window both link;
the counted `frontends/ibus/src/` adapter files hold no settings implementation or declarations
(only `store/settings.h`). That is not a way to make a number smaller: the plumbing is shared by
two processes and is not event mapping, which is what FE11's budget measures. The measurement, for
whoever wants to read the budget instead of this paragraph:
`tools/check-frontend-invariants.py` reports the IBus adapter at **917 of 1000** (engine 386,
state 437, main 22, headers 72); the >=100-line headroom target is not met (83 numeric headroom
and it excludes opt-in trace units only on the trace subdirectory), so FE11 remains an open
maintainer ruling rather than a settled budget fact.

**What the ruled shape costs, now that the budget is measured correctly.** The engine-side
reader lives in `frontends/ibus/store/`, outside the counted `src/` event-mapping files; only
the `src/trace/` opt-in trace sink escapes inside `src/` (documented exclusion). The ruling does
not touch the append-only symbol list — the language-key row is frontend data (which keysyms count
as the language key), not engine behaviour, so no new `hunmin_*` symbol is implied.

What the budget does not buy is room for the *widgets*, which is the second half of why the
surface is a separate process. The distinction matters the moment someone proposes folding the
settings dialog into the engine's counted files: that would be presentation code inside a file
measured for adapter thinness, and it would need a budget ruling rather than 300 free lines.

### IBC-5 Measured after the ruling: a dconf-backed store cannot be isolated by environment

This changes the *test* shape, not the store. It was measured because the round-trip test the
issue's verification line asks for has to be affordable and must not rewrite the developer's
live settings.

- **A `dconf write` inside a private session bus lands in the real database.** Under
  `dbus-run-session -- env XDG_CONFIG_HOME=/tmp/dtest4 sh -c 'dconf write /org/hunmin/probe/w 13'`
  the write reported success, `/tmp/dtest4` stayed empty, and `dconf dump /org/hunmin/` on the
  developer's own bus then showed `w=13` beside every other value the probe had written. The
  dconf service owns the database, per uid, and the client's `XDG_CONFIG_HOME` does not move it.
- **A named database in `DCONF_PROFILE` is not a workaround**: `printf 'user-db:hunmin-test\n'`
  makes `dconf write` abort — `assertion 'object_path != NULL && g_variant_is_object_path
  (object_path)' failed` at `bin/dconf.c:1200`, exit 134.
- **`GSETTINGS_BACKEND=memory` is per process**: `gsettings set` in one process and `gsettings
  get` in the next do not agree, because each process has its own backend. It is usable only
  in-process, which is exactly the shape a ctest binary has.

So the verification splits, and the second half is the one that costs:

| what | how | why it is affordable |
|---|---|---|
| schema loads; each row reads its default; a write is read back; a `changed` signal fires and the engine applies it without a restart | one ctest binary, `GSETTINGS_BACKEND=memory` + `GSETTINGS_SCHEMA_DIR` pointing at the build tree (`engine-d1-ibus-settings`) | in one process the memory backend round-trips and emits `changed`, and no dconf is involved |
| a stored row survives into the NEXT process | `engine-d1-ibus-settings-persist`: the built binary's `--print` reads what `gsettings(1)` wrote, both against `GSETTINGS_BACKEND=keyfile` and a scratch `XDG_CONFIG_HOME` | the keyfile backend persists to a file and honours `XDG_CONFIG_HOME`, so the store is a directory this test owns — measured: the value is in `<scratch>/glib-2.0/settings/keyfile`, and the real dconf is untouched |
| the shipped **dconf** backend, specifically | not asserted anywhere | it cannot be isolated by environment (§IBC-5's first two bullets), so the only honest home would be a throwaway runner; the difference from keyfile is which process owns the file, not what GSettings answers |

The first two rows mean persistence does **not** have to be CI-only, which is what this section
first claimed: switching the test's backend, not the product's, buys the isolation. What remains
uncovered is dconf itself, and that is a smaller claim than "untestable", so it is stated as the
narrow one. The alternative if even that is unacceptable: option C (an ini plus an environment
variable), which makes every case in-process and costs the schema, the CLI and the packaging
trigger. The ruling chose A, so this is recorded as a cost, not as an open question.

### IBC-6 Provenance

- Host: Linux, worktree `~/work/hunmin/0.4-t1-6-ibus-ui`, branch `0.4-t1-6-ibus-ui`, base
  `fa310fc`. Measured 2026-11-22 (KST).
- **Executed, quoted as measurements:** `python3 tools/check-frontend-invariants.py` (the two
  I8 lines above, on a base that includes the 2026-11-22 budget raise — the earlier run
  that said `limit 700` was from a worktree seven commits behind `origin/master`, and is
  superseded rather than kept); `gsettings get org.freedesktop.ibus.general.hotkey trigger`;
  `dpkg -c ibus_1.5.26-4_amd64.deb` and `dpkg -c libibus-1.0-dev_1.5.26-4_amd64.deb`
  (both fetched from `archive.ubuntu.com`'s jammy pool); the `ibus-daemon -c …` probes on
  1.5.34 under `dbus-run-session` with `gdbus GetNameOwner`;
  `strings /usr/libexec/ibus-ui-gtk3 | grep -i setup`;
  `cat /usr/share/ibus/component/hangul.xml` and `memconf.xml`;
  the `dconf`/`gsettings` isolation probes in §IBC-5, whose residue
  (`/org/hunmin/probe/*`) was removed with `dconf reset -f /org/hunmin/` and verified with
  `dconf dump /org/hunmin/`.
- **Read, not executed:** `ibus-hangul-1.5.5`'s `src/engine.c` and `setup/main.py` (GPL-3, read
  for semantics, nothing copied); ibus master's `bus/main.c` and `src/ibusbus.c` (the config
  component is still started, `ibus_bus_get_config` still builds an `IBusConfig`, and the
  service name is nonetheless unowned on 1.5.34 — the mechanism was not established and is not
  claimed). The panel's Preferences path is a code-shape claim backed by `strings`, not by a
  click on a drawn panel.
- **Not measured, and why:** `<setup>` actually launching a binary from a live panel (needs a
  panel under Xvfb and a click); a `kr` XKB session losing the `Hangul` key to the daemon (the
  trigger list is the evidence, the keystroke was not driven); the 1.5.26 jammy config service
  (the target has the packages and the headers, and no jammy host was driven here).
- Changed files: `docs/OPTIONS-MEASURED.md` (the header table, the key list, and this section),
  `docs/SPEC-FRONTEND.md` (§FE17), `docs/REQ-MAP.md` (the FE17 row), `docs/MILESTONES.md`
  (Track 1's open list), `docs/TESTING.md` (the two gap rows), and the wiki decision page named
  in §IBC-4's requirement bullet. No engine, frontend, layout or packaging change.
- Issue #327 stays open: the ruling authorises implementation and verification, and neither
  exists yet.

## HPX — partial-match Hanja: what prefix recommendation buys

**Status: measured 2026-11-23 (issue #300, 0.4 Track 4); open.** The mechanism
(engine-side vs frontend-side vs manual retype), the window re-open behaviour,
the match rule and the keystroke-saved pass line are #286's rulings and belong
to the maintainer. This section is the measurement those rulings asked for
before any code: on the shipped tables, how often a typed Hangul buffer has a
dictionary prefix, how long the prefix is, how many selection rounds an
out-of-dictionary eojeol needs, and what that prices in keystrokes against the
single-syllable fallback.

Reproduce: `tools/measure-hanja-prefix.py` (guard: ctest `hanja-prefix-selfcheck`,
tier-G — fixture aggregates computed by hand, the greedy-vs-optimal gap, a
negative-savings case, and a negative control that must fail). The bulk pass
reads the same JSON tables `candidate_tables.c` loads; `--verify` cross-checks
the table view against `hunmin_suggest_count` on a frequency-ordered sample and
times the probe. All three runs below verified 5,000 forms each with zero
mismatches.

### HPX-0 The premises, checked first

- **The "single-char fallback" is not the same on every frontend.** TSF retries
  the last syllable on a whole-word miss (`docs/SPEC-TSF.md` §TSF10,
  `LastSyllableOf`). fcitx5 (`openCandidates`) and Android
  (`HunminInputMethodService`, the Hanja lookup path) pass the whole preedit to
  `hunmin_suggest_count`, which is exact-match only: on an out-of-dictionary
  multi-syllable buffer F9 offers **nothing**, and the user converts
  syllable-by-syllable while typing. The rounds model below is the same either
  way — one selection per syllable — but the drift that option 2 fears is
  already real: the fallback itself differs per frontend today.
- **The shipped tables, counted from the files (not quoted from prose):**
  krdict 33,184 entries, 31,253 distinct keys, of which 1,275 carry non-syllable
  characters (affix markers like `-가`, spaces) and can never match a
  pure-Hangul buffer; idioms 2,318 readings, all exactly four syllables; hanja
  555 syllables, 19,236 entries — mean 34.7 candidates per syllable.
  `libhunmin/data/krdict/LICENSE.md` still says 34,142 entries, stale since the
  dedupe (issue #272); recorded here as drift, not edited here.
- **The candidate page ceiling is 10 labels** — fcitx5 `kMaxCandidatePageSize`
  (ruled 2026-10-13, issue #45, `tools/repro-f9-candidates.sh` settles it), TSF
  the same 10-row page. Paging past it costs keys this model reports as
  exposure, not as a priced term (HPX-1 assumption 6).
- **The "window already re-opens" premise does not hold on fcitx5 today.**
  #286 says the candidate window already re-opens per selection, so the
  presentation half is mostly reuse. Read from the code: `commitCandidate`
  resets the preedit and closes the window — nothing remains, and re-opening
  takes a fresh composition and F9. The 1-key-per-round line (assumption 5) is
  therefore **new behaviour to build, not reuse**, and the ~2× gain difference
  between the two saved-keys rows is conditional on building it. The TSF and
  Android post-selection paths were not audited here; the discrepancy with
  #286's wording is recorded, not resolved — the older wording may encode an
  intent the code has not caught up with.

### HPX-1 The model — assumptions, parameterised, not rulings

1. A "typed buffer" is one eojeol form from a frequency list, weighted by its
   token count; form-weighted figures are reported beside them because the two
   diverge by orders of magnitude (HPX-3).
2. Only pure precomposed-syllable forms (가..힣) are measurable; exclusions are
   counted in every report.
3. "Has a dictionary prefix" means a **proper prefix of ≥2 syllables** that is
   a krdict key or an idiom reading. A 1-syllable prefix is the existing
   fallback, not a gain. The engine's ≥4-syllable idiom gate applies.
4. **Full-conversion intent:** every syllable with a hanja reading gets
   converted. Baseline rounds = one selection per hanja-capable syllable.
   Prefix rounds = greedy longest dictionary match (≥2 syllables) per step,
   else one syllable — a hanja selection if the syllable has a reading, a free
   Hangul commit if not. A dynamic program computes the minimum-rounds
   segmentation, so the greedy rule's gap to the best possible rule is
   measured, not assumed away.
5. Keystrokes: typing cost is identical under every option and drops out. A
   baseline round costs F9 + one selection key (2). A prefix round costs one
   selection key **if the window re-opens on the remainder by itself**, or
   F9 + one key if it does not; both are reported, because the re-open
   behaviour is an open #286 decision and it roughly doubles the benefit.
6. Candidate paging is rank-dependent — which candidate the user wants is not
   in a frequency list — so it is reported as exposure (candidates per round
   vs the 10-label page), never folded into the headline.
7. **Josa caveat:** the model converts every hanja-capable syllable, including
   particles (`대한민국의` segments as `[대한민국](word) + [의](single)`). A user
   who leaves the particle in Hangul pays one round less under **both** models,
   so the saving delta is robust to that intent; the absolute round counts are
   an upper bound. A josa-aware model needs morphology and was not built.

### HPX-2 The corpora, pinned

Three frequency lists, three registers, each sha256-pinned; none is "the"
population — choosing the pass-line population is a ruling (#286). Bulk stays
outside the repository; each report carries a tool-written `.meta.json` with
the input pins, the command, the exclusions and the assumptions. Artefacts:
`~/work/hunmin-measurements/t4-1-prefix/{kowiki,119,624}.json` (+ `.meta.json`).

| corpus | register | forms | tokens | sha256 |
|---|---|---|---|---|
| `~/work/wikicorpus/full/hangul.txt` (count-form) | ko.wikipedia, CC BY-SA 4.0, shippable | 7,495,250 | 191,498,857 | `f8f7923523de7b456786b777a47e34e2ac1f8cb7de3464ba6cd833fbfa3c086a` |
| `~/work/wikicorpus/119-clean/hangul.txt` (count-form) | AIHub 119 국가기록물, use/training only, byte-identical reproducible | 7,592,702 | 238,721,031 | `c05b26c5db9a7ef74c0dda63cb8952b6e187813e968400e58a550acfbc2ccca8` |
| `~/work/aihub-records-corpus/624-ko.txt` (form-count) | AIHub 624 웹데이터, use/training only, **not reproducible** (original extraction unrecorded) | 12,588,072 | 1,016,338,031 | `e66aaa4f13102abab005db1468a81fea37313225d6441034fe1b490e91656b14` |

The tables measured against (identical in all three runs): krdict
`cbc651bc29d0e6b4bdf6673d0e63980a32e2335425e70a7b9fa27eb46c463b99`, idioms
`9cb00e6403352d7af2d244d2c47f30ffd235797604374434438c76f79318c872`, hanja
`e0f1f0d513c52c8e2f62ee799197f8c75cb0e3b95236a65ab8580197e3db0922`.

Each register's bias is recorded in its own provenance and is not smoothed
over here: the kowiki head is encyclopedia metalanguage (년/분류/월/일), 119 is
official administrative prose (및/제/대한 connectives), 624 is web prose — the
closest available proxy for typed text, and the one whose extraction cannot be
reproduced. The token-weighted head is heavy: the top 200,000 kowiki forms
alone carry 86% of its tokens, which is why form-weighted figures sit beside
every token-weighted one.

Commands (run from the checkout; `--verify` needs `build/libhunmin.so`):

```sh
tools/measure-hanja-prefix.py --corpus ~/work/wikicorpus/full/hangul.txt \
    --format count-form --verify 5000 --out ~/work/hunmin-measurements/t4-1-prefix/kowiki.json
tools/measure-hanja-prefix.py --corpus ~/work/wikicorpus/119-clean/hangul.txt \
    --format count-form --verify 5000 --out ~/work/hunmin-measurements/t4-1-prefix/119.json
tools/measure-hanja-prefix.py --corpus ~/work/aihub-records-corpus/624-ko.txt \
    --format form-count --verify 5000 --out ~/work/hunmin-measurements/t4-1-prefix/624.json
```

### HPX-3 What was measured

Token-weighted, over the multi-syllable population (single-syllable tokens are
12–14% of each corpus and are reported in the artefacts, excluded here because
no prefix mechanism can act on them):

| quantity | kowiki | 119 | 624 |
|---|---|---|---|
| multi-syllable tokens | 164,666,438 | 207,538,428 | 893,110,612 |
| exact dictionary hit, tokens | 22.27% | 23.95% | 17.88% |
| exact dictionary hit, **forms** | 0.34% | 0.29% | 0.21% |
| OOV tokens with a ≥2-syllable proper prefix | 38.29% | 63.12% | 46.28% |
| mean longest proper prefix (syllables) | 2.13 | 2.11 | 2.13 |
| prefix tokens whose longest prefix is exactly 2 | 88.8% | 90.1% | 88.2% |
| rounds per OOV token: baseline → greedy → optimal | 2.71 → 2.16 → 2.16 | 3.30 → 2.27 → 2.27 | 2.81 → 2.13 → 2.13 |
| greedy = optimal, token share | 99.93% | 99.92% | 99.93% |
| OOV tokens saving ≥1 round | 43.2% | 67.3% | 50.2% |
| selection keys per OOV token: baseline | 5.43 | 6.59 | 5.61 |
| saved keys per 1,000 multi tokens, window re-opens | 2,542 | 3,288 | 2,861 |
| saved keys per 1,000 multi tokens, F9 each round | 866 | 1,561 | 1,113 |

Candidate exposure (the 10-label page, assumption 6):

| round class | mean candidates | rounds over the page |
|---|---|---|
| baseline single-syllable rounds | 50–52 | 89.7–91.0% |
| prefix single-syllable rounds (the remainder) | 44.6–47.5 | 81.2–84.8% |
| prefix **dictionary** rounds (word/idiom) | 1.23–1.24 | **0%** |

Lookup cost: the warm exact-match probe — the operation a prefix search
repeats per candidate length — measures **1.9–2.0 µs** per
`hunmin_suggest_count` call (5,000 timed probes per corpus, first call excluded
because the tables load lazily). A longest-prefix search is at most one probe
per syllable of the buffer per round: microseconds per F9. The existing sorted
array + binary search is a viable starting structure; no new index is urgent.

Measured again 2026-12-12 through the prefix entry point itself
(`hunmin_suggest_prefix`, FE21/#301, `tools/measure-suggest-prefix.py`): **1.35
µs** for the whole longest-prefix walk and **0.30 µs** for one shorter step,
against **0.85 µs** for the exact probe in the same harness over eight buffers.
The absolute exact figure differs from the 1.9–2.0 µs above because the harness
and the inputs differ; what this second run records is the ratio, about 1.6×.

Worked examples from the artefacts (rounds baseline → greedy): `대한민국의`
5 → 2 (`[대한민국] + [의]`), `일반적으로` 4 → 2 (`[일반적] + [으] + [로]`, 으 has
no hanja reading and commits free), `국가대표팀` 4 → 1 (`[국가대표] + [팀]`),
624's `관계자는` 3 → 1 (`[관계자] + [는]`).

**Findings, not rulings:**

- Prefix coverage is substantial and register-dependent: administrative prose
  (119) has the most Sino-Korean compounds and the highest prefix rate; the
  exact-hit rate's token/form divergence (22% vs 0.3%) says the dictionary
  covers the frequent head and almost none of the long tail — which is exactly
  the population a prefix mechanism acts on.
- Prefixes are short: ~90% of covered OOV tokens match exactly a 2-syllable
  stem. The mechanism is "convert the stem, leave the rest", not "convert most
  of the word".
- **Greedy longest-prefix is within 0.1% of the DP optimum on tokens.** The
  longest-vs-frequency-ranked match decision (#286) has almost no round-count
  headroom; frequency ranking would be about candidate quality, not rounds.
- Between a third and a half of OOV tokens save nothing (no ≥2 prefix, or a
  prefix that covers no extra hanja-capable syllable). The gain concentrates
  in josa-attached and compound eojeol.
- The fallback's hidden cost is paging, not just rounds: ~90% of its rounds
  face more candidates than the page holds (mean ~50 homophones), while
  dictionary rounds face 1–2 and never page. Which candidate the user wants is
  unmeasured, so this stays exposure — but it is where the fallback hurts
  beyond the round count, and it is rank-dependent data a pass line would need.
- **Coverage expansion is negligible, measured:** tokens whose syllables have
  no hanja reading at all (4.3M / 3.6M / 17.2M) almost never gain a conversion
  from the dictionary either — 12 / 0 / 9 tokens across the three corpora.
  The mechanism is a keystroke saving, not a coverage fix; the zero-candidate
  F9 population stays zero-candidate.
- Negative savings (greedy takes a word where the fallback had nothing to
  convert) exist and are negligible: 80 / 1 / 1,580 tokens.

### HPX-4 The three options, priced

The gain above is **common to options 1 and 2** — both segment the buffer the
same way; the measurement cannot distinguish them and does not try. What
differs is where the segmentation lives and what it costs to build:

1. **Engine-side longest-prefix match** (`candidate_tables.c`): one
   implementation, a consumed-length contract appended to the ABI (append-only
   rule), lookup cost measured above (µs per F9, existing structure viable).
   The re-open decision is worth ~2× the keystroke gain (HPX-3's two saved-keys
   rows): with F9 pressed every round the saving shrinks to 866–1,561 keys per
   1,000 multi tokens; with automatic re-open it is 2,542–3,288.
2. **Frontend-side segmentation**: the same gain, three implementations of the
   split. HPX-0's first bullet is the measured precedent: the *existing*
   fallback already drifted (TSF retries the last syllable, fcitx5/Android do
   not), which is the drift class `docs/FRONTEND-EQUIVALENCE.md` exists to
   prevent.
3. **No engine change, manual retype**: zero ABI work; keeps the baseline
   column of HPX-3 (5.4–6.6 selection keys per OOV token, ~90% of rounds
   paging). It is the line the other two must beat, and the measurement says
   the beatable margin is 0.56–1.03 rounds per OOV token before paging is
   priced.

What this measurement does **not** settle, and no reading of it should pretend
to: the pass-line population and numeric line (a ruling, shaped like Track 2's
INDICATOR-no-net-loss/INDICATOR-pool-capture on a pinned corpus); candidate rank and therefore the paging term; the
re-open behaviour per frontend; gloss coverage for partial candidates
(`docs/HANJA-GLOSS-DESIGN.md`, separate open item); and the engine-side
implementation cost beyond the probe timing (the consumed-length ABI shape is
#286's decision list).

### HPX-5 What would change the reading

- **A typed-message corpus.** All three lists are prose projections; their
  heads are measured biases (HPX-2). A pass line on a different population
  needs its own pin and its own run — the tool takes any count-form/form-count
  list as an argument.
- **A josa-aware intent model** (assumption 7): the saving delta is robust to
  it, the absolute rounds are not. Morphology is not in this tree.
- **Candidate-rank data** — which candidate users actually pick — would turn
  the paging exposure into a priced term and could move the options' ordering.
- **A different match rule**: the DP bound says round-count headroom is ≤0.1%,
  so a rule change would have to justify itself on candidate quality, which
  this instrument does not measure.
