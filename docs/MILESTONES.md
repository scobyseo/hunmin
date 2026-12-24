# MILESTONES — the release plan

Written 2026-10-11. The ordering below is the **maintainer's instruction**, recorded
verbatim:

> 일단 fcitx + android 초판으로 0.1을 만들 생각이고 윈도우는 0.2, 한영 자동 변환은
> 0.3으로 할까 해. 그 후 사용성 개선을 거쳐 1.0으로 가는 방향이야.

This file assigns the open items of `docs/REMAINING-WORK.md` to release lanes. It is
a **rearrangement, not a status board**: it claims nothing is done or open — those
facts live in `REMAINING-WORK.md` and its assertion block, and a second home of the
same claim is how they drift apart (AGENTS.md, "Do not write a figure into two
places"). Item ids (B1–B9, §2's items, W/N rows) are cited, never restated.

| Release | Target |
|---|---|
| 0.1 | fcitx5 + Android first edition |
| 0.2 | Windows TSF frontend (P6) |
| 0.3 | 자동 한/영 전환 (the language detection feature, ReqMode8/MODES-key-assignment) |
| 0.4 | Linux stand-alone IME + auto-switch improvement + Android 소프트 키보드 + 한자 부분 매칭 |
| 1.0 | after a usage-polish pass |

The 0.4 lane was added by the maintainer on 2026-10-11, after the first cut of this
file recorded the soft keyboard as laneless. Its original goal, stated by the
maintainer: 두벌식 + qwerty + 기호 입력 지원. On 2026-11-08 the lane was
expanded by the maintainer to four tracks (§0.4 below): a Linux stand-alone IME
alongside fcitx5, auto-switch performance improvement, the Android virtual
keypads, and partial-match Hanja recommendation. All decisions in §0.4 are made in earlier issues of the milestone work —
this section lists them; it does not settle them.

**Lane assignment is a plan, and a plan can be re-cut.** Nothing here settles a
blocked item; B1–B9 remain the maintainer's rulings wherever they are named.

---

## 0.1 — fcitx5 + Android

The release closes with four decisions and two measurements. No engine work is on
the path. All four decisions are recorded below — this lane named B3, B4, B8 and
B9 — so what is left on it is the measurement list further down and
`REMAINING-WORK.md` §2, which is the 0.3 lane's.

**Must be decided to ship (from `REMAINING-WORK.md` §1):**

- ~~**B8** — the keystore path contradiction in `build.gradle.kts`. A signed
  release APK cannot exist until the packaging decision names one truth. GitHub
  issue #1.~~ **DECIDED 2026-10-13**: the keystore resolves from
  `HUNMIN_RELEASE_STORE`, else gitignored `local.properties`, else a throwaway
  key generated at build time. Ruling in
  `wiki/decisions/2026-10-13-b8-keystore-path-resolved.md`. What the ruling left
  to the maintainer: whether `local.properties` is the permanent canonical
  keystore, and whether the throwaway-key fallback stays.
- ~~**B3** — ON or OFF by default.~~ **DECIDED 2026-10-11: OFF by default until
  0.3**, so the language detection feature and `REMAINING-WORK.md` §2 leave the
    0.1 lane. The ruling and the separate-data-package
  direction are in `wiki/decisions/2026-10-11-auto-switch-off-by-default.md`.
- ~~**B4** — the 한/영 key (MODES-key-assignment). Voice-input stage 2 (Right Alt + Enter
  auto-toggle) is a stub in the tree; 0.1 either ships it inert or ships it
  working. Either is shippable; silence is not.~~ **DECIDED 2026-10-12: 0.1
  ships it inert, by disabling the default key composition** — no default chord
  (Right Alt + Enter is unbound; Enter reaches the editor), the service skips the
  `AUTO_TOGGLE` action even against a stale stored binding, and the settings row
  shows 미정 (0.3), disabled. Ruling quoted in
  `wiki/decisions/2026-10-12-auto-toggle-disabled-by-default-in-0-1.md`.
  **SUPERSEDED 2026-11-02 (issue #174):** the engine half landed (#164/#165/#169)
  and Android implements the feature, so the dispatch fires and the row reports
  the engine's value; the inert shipping state no longer describes the tree.
  The **MODES-key-assignment itself** (single vs compound meaning) is not decided by
  this and lands here in 0.3 as before.
- ~~**B9** — the ReqMode8/ReqMode3 documentation contradiction. A release must not ship two
  documents describing two architectures as one.~~ **DECIDED 2026-10-14: ReqMode8 is
  adaptor-owned** — one judgement rule, one owning component, identical on every
  frontend; `docs/SPEC-MODES.md` ReqMode3 is requirement-only and `docs/architecture.md`
  records the owner and the mechanism. Ruling quoted in
  `wiki/decisions/2026-10-13-r8-mode-guessing-is-adaptor-owned.md` (issue #3,
  `a5c46dc`). ReqMode8's engine integration leaves with it — and it now waits on the
  judgement's implementation (#166, #168), not on a source: B1 retired 2026-11-01.

**Must be measured before shipping (environment-bound, not decision-gated):**

- ~~The **ReqMode8 shrinker path end-to-end** (`assembleRelease` + emulator run).~~ **Measured
  2026-10-11** — green; see the row in `REMAINING-WORK.md` §3 and
  `tests/manual-checklists/release-r8-shrinker.md` (issue #4, merged). It left this lane.
  What remains true of it: `tools/android-e2e.sh` drives the **debug** APK by design and
  no CI job does an `adb install` of the release build — the release APK is built in CI
  (job `android-release`, issue #8) but never typed into there — and the release
  `signingConfig` still hardcodes a keystore (#1), so a CI release build proves the build,
  not a releasable signature (both tracked: #8, #1).
- The **Bluetooth-keyboard tier physical-device sign-off** (three rows,
  `tests/manual-checklists/tier-e3-bt-keyboard.md`). This is the last open line of the
  P5 gate.

**Known limitation if shipped unmeasured:** voice recognition quality — no
microphone on the AVD, nothing in the repo measures it.

**Version-string convention (ruled 2026-10-12, issue #9):** the release is
`0.1.0` everywhere — `CMakeLists.txt` and `debian/changelog` carry it bare.
The Android `versionName` keeps its phase suffix (`0.1.0-p5`, and
`0.1.0-p5.5` for the keymaps APK): the `-pN` label is the Android build phase
(`docs/ENVIRONMENT.md` batch 2 — P5 the IME, P5.5 the KCM APK), not a
different release. A user comparing an installed APK against the .deb reads
the `0.1.0` part as the release and the `-pN` part as "built during phase N".
The convention is restated in `wiki/decisions/2026-10-12-versionname-keeps-the-phase-suffix.md`.

**Distribution channel for 0.1 (decided 2026-10-12, issue #7):**
GitHub Release on tag `0.1.0` with `hunmin_0.1.0_amd64.deb` attached. The
reproducible method is:

```sh
# clean checkout, gate is the tier-D ctest suite (PLAN.md:156)
cmake -B build && cmake --build build
ctest --test-dir build -N
dpkg-buildpackage -us -uc -b     # hunmin_0.1.0_amd64.deb
git tag 0.1.0
gh release create 0.1.0 --title "hunmin 0.1.0" --notes-file docs/release-notes/0.1.0.md
gh release upload 0.1.0 hunmin_0.1.0_amd64.deb
```

The procedure is scripted in `tools/release-0.1.sh` (dry-run with `--dry-run`,
or `--yes` to build/tag/release/upload). The `.deb` is unsigned (`-us -uc`) and
is only published after the tier-D gate passes; the signed, minified release
APK remains blocked on issue #1 (B8 keystore path).

## 0.2 — Windows TSF

- **This is the first release intended to reach people who do not already have
  access to the repository.** The repository is **private until after 0.2**
  (maintainer ruling 2026-10-16), so every artefact published up to and including
  0.1 is account-gated: the GitHub Release on tag `0.1.0` exists and its
  `.deb` is the one built at that tag, but the asset URL returns 404
  unauthenticated and the release page is not readable. 0.2 is where the tree's
  user-facing words are read by a stranger for the first time, which makes the
  state of `README.md`, `docs/release-notes/` and the packaged
  `/usr/share/doc/hunmin/README.md.gz` part of the 0.2 definition of done, not
  incidental prose. Measured 2026-10-16; recorded in
  `wiki/decisions/2026-10-16-the-repository-is-private-until-after-0.2.md`.
- The precondition was a **Windows environment**, marked absent in
  `docs/ENVIRONMENT.md` batch 4. **Superseded 2026-10-16/17:** the Windows 11
  host itself carries VS2022 BuildTools 14.44 + Windows SDK 10.0.26100, the
  core and the milestone-A TSF DLL both build natively there (measured again
  after the PR-#76 merge); see `docs/ENVIRONMENT.md` §"Windows 0.2 development
  environment". TIP registration/activation stays device-bound.
- The engine ABI is append-only and layouts are data, so 0.2 is expected to be a
  frontend-only lane: `docs/SPEC-P2.md`'s "planned TSF frontend" becomes an actual
  frontend. No core work is planned.
- The mingw cross-compile CI job exists (`BUILD_TESTING=OFF`); it proves the core
  compiles on Windows, nothing more.
- B4's 날개셋 unit table is an Android framing. Windows key assignment
  (Alt+Shift / Win+Space class) is a separate decision when 0.2 starts.

## 0.3 — 자동 한/영 전환

The lane now has its shape from the 2026-10-11 ruling
(`wiki/decisions/2026-10-11-auto-switch-off-by-default.md`): OFF by default, and
**the feature's additional data ships as a separate distribution — the feature is
enable-able only where that data is present.** That sentence is the lane's design
direction; the mechanism is new work:

- **Data-package distribution** — packaging, licence isolation (the krdict
  CC-BY-SA precedent in `debian/copyright` and `libhunmin/data/krdict/LICENSE.md`
  shows the pattern), and **presence detection**: how the engine/frontend learns
  the data is installed. `hunmin_ic_set_option()` is the precedent for the on/off
  option itself (`docs/SPEC-MODES.md` ReqMode13); the presence half now has one too —
  `hunmin_ctx_autoswitch_data_present()` plus the refusal in the option writer and
  the chord, issue #169, `docs/DESIGN-MODES.md` §3. What is still new work is
  the distribution itself (#190): nothing ships the data separately yet.
- The lane inherits **all five items of `REMAINING-WORK.md` §2**, restated 2026-11-01
  after B1's retirement:

- They are no longer children of a source question. §2's five items (③-bis
  wrong-direction switch metric, MODES-symmetric-rule, MODES-buffer-cap/MODES-short-word-threshold/MODES-display-flicker/MODES-android-windows-identity thresholds, third-party
  correctness 두/세벌식, word-list schema) now wait on the judgement's implementation
  (#166, #168), on a harness (#181), or on their own rulings (#163, #180) — MODES-symmetric-rule has
  since been ruled and implemented (§MODES-symmetric-rule, 2026-11-01), so none of them is ownerless.
- ~~B2 — the pass lines for all three metrics — is the exit gate: the feature is
  shippable when its own metrics have a number the maintainer set.~~ **Retired as
  this lane's exit gate 2026-11-08.** The maintainer's words: *"no measurement
  until i mention. current rule - using english dict only for auto-switch is
  enough for me."* — scoped the same day to *"i mean enough for 0.3"*. So 0.3
  exits on the mixed-sentence gate below and nothing else; B2's pass lines (and
  every metric reading behind them) move past 0.3 and wait on the maintainer
  raising the measurement, not on a corpus, a harness or a budget.
- **The feature's own gate, ruled 2026-11-01:** *"내 예제가 동작하는 것까지를 0.3
  release gate로 보자."* The maintainer's mixed sentence
  `English는 좋은 Language입니다` typed as one key stream must come out in the languages
  the person meant — Hangul to English for the two English words and English to
  Hangul for the three Korean ones (MODES-symmetric-rule). It is pinned by
  `WordSetTest.TheZeroThreeGateMixedSentenceWorksInOneStream`, which fails when
  either direction is removed; the sentence's expectations are the engine's own
  rendering per word, not typed Hangul.
- B4's key assignment lands here rather than in 0.1.

One consequence worth naming, and then correcting: the first cut of this file found
**soft keyboard with no lane** — `REMAINING-WORK.md` recorded it as having no
assigned priority, and that re-cut did not assign one. On 2026-10-11 the maintainer
gave it one: it is release **0.4**, below. Voice stage 7 (configurable key bindings)
remains unplaced; whether it joins the 0.4 lane is the same decision the lane now
makes concrete.

## 0.4 — stand-alone IME + auto-switch + 소프트 키보드

Expanded 2026-11-08 to three tracks. The soft-keyboard track below keeps its
original goal, verbatim: 두벌식 + qwerty + 기호 입력 지원. This was the
item `REMAINING-WORK.md` §3 recorded as "no priority has been assigned to it by
anyone" — the assignment is now made, and the board pointer at the top of that file
reflects the plan, not the item rows (status claims stay there; this lane cites).

**Goal of the lane (revised 2026-12-06).** The lane's purpose is to reduce the time
from the first input to the text the person finally accepts, on **both** the physical
and the on-screen keyboard. Total keystrokes and deletions are diagnostics that explain
where the time went, not the outcome. Three constraints bind the measurement:
the maintainer cannot run another input method alongside this one, so **there is no
cross-product comparison and no commercial baseline**; the personal key log is analysed
locally and never shared; and the sample is one person, so effects are judged by
within-person ON/OFF comparison rather than by a population statistic or an absolute
pass line. Completion remains the maintainer's judgement that the quality is "0.4
level". Method, cause taxonomy, technique catalogue, experiment order and reversal
signals: `docs/USABILITY-0.4-PLAN.md`. The four tracks below are means to that goal.

**Common area (all tracks):** widen `libhunmin` + `hunmin_buffered_preedit` and
the frontend contract (`docs/FRONTEND-EQUIVALENCE.md`, `docs/FRONTEND-CONTRACT.md`)
so every frontend reuses the same shared layer; each frontend owns host integration only (FE11).
Design rationale lives in `docs/DESIGN-*.md` (umbrella #272); requirement text
stays in `docs/SPEC-*.md`; `docs/TESTING.md` keeps only the evaluation method.

**Phases.** Each track begins with ruling issues (decided in earlier issues of
the milestone work — listed below); implementation issues follow, one per PR.

- **Phase A — baseline + rulings.** Capture the `ctest -N` baseline; file the
  ruling issues in "Decisions" below; record each ruling in `docs/` + wiki.
- **Phase B — Track 3 keypad** (frontend-only, smallest, shippable first).
- **Phase C — Track 2 judgement measurement** (INDICATOR-no-net-loss–INDICATOR-pool-capture below, read as diagnostics since
  2026-12-06, not pass lines; the earlier INDICATOR-baseline-reproduce gate is retired).
- **Phase D — Track 1 stand-alone IME** D1/D2 → D3 full-stack.
- **Phase E — Track 2 expectability/latency** (INDICATOR-expectability/INDICATOR-latency as diagnostics, subordinate to the
  design comparison in #339) + Track 1 candidate gate.
- **Phase F — Track 4 partial-match Hanja** (engine lookup first, then frontend
  window re-open on the remainder).

**Verification (every phase):** `ctest -N` diff identical to baseline,
`ctest --test-dir build -j16 -LE slow`, `docs-lint`, `req-map`, `abi`,
`schema-contract`, and `tools/ci-time-budget.sh build` before adding any test.

### Track 1 — Linux stand-alone IME (fcitx5 also supported)

A second Linux frontend beside fcitx5, sharing the common area above.
The first candidate evaluated is an IBus engine (lowest new infrastructure,
widest coverage via IBus's own X11/Wayland/GTK/Qt frontends; the core and the
`HunminState` key-path pattern are reusable, the host mapping table is per-frontend).
XIM server (X11-only), GTK/Qt immodules (per-app), and a stand-alone Wayland
IME (highest cost, the deferred D4) remain comparable alternatives in the
ruling issue. Verification mirrors the fcitx5 D-tiers: D1 host-independent
state object against a fake sink, D2 host UI capture, D3 real daemon + client
harness reusing `tests/e2e/run-d3.sh` with expectations from `hunmin-sim --trace`;
a candidate-window-drawn gate is mandatory for any own-window candidate UI.

**Decisions (earlier issues):** target coverage (all desktop apps vs X11/GTK/Qt
only); accept an IBus dependency or build a hunmin-owned daemon; language-trigger
ownership FE7 vs FE13; candidate UI (host lookup table vs own window) and page
ceiling; config backend (gsettings/ini/own dialog) for the same five option rows;
voice special host now or keep refusing; whether daemon code counts against FE11's
thin budget; test placement/budget for the new D3; packaging (distribution name,
debian Build-Depends, FE14 data terms).

**Ruled 2026-11-09, for the Ubuntu 22.04 target only:** that artefact ships an IBus engine
and carries no fcitx5 dependency of any kind — decision and open residue in
`wiki/decisions/2026-11-09-the-22-04-release-ships-ibus-only.md`, pricing and the jammy
package inventory in `docs/OPTIONS-MEASURED.md` §PLT-7. The list above is not narrowed by it
otherwise: the same target's package layout, the dev-distro addon, the candidate UI, the
config store, the build host and FE11's reading are still open.

**Measured 2026-11-22 (issue #288, TRACK-linux-standalone-ime-3):** the engine exists.
`frontends/ibus/` builds against **libibus 1.5.26** (22.04's own) and 26.04's 1.5.34 from
one source — the two header sets were diffed and differ by two symbols, neither used. D1 and
D2 are registered and green (`engine-d1-ibus`, `engine-d1-ibus-judgement`,
`engine-d2-ibus-ui`), the corpus lane runs every case of `tests/golden/judgement-r8.jsonl`,
and a one-off run through a real `ibus-daemon` + GTK client delivered `안녕 ` (ad-hoc at
the time).

**Implemented 2026-11-22 (issue #292, TRACK-linux-standalone-ime-4).** That ad-hoc run is now a ctest:
`engine-d3-ibus` drives a real daemon + GTK client through the shared
`tests/e2e/run-d3.sh` with `hunmin-sim --trace --layer word` expectations, and is
green. The candidate gate is satisfied by documentation rather than a window:
this frontend uses IBus's host lookup table, whose page size and contents
`engine-d2-ibus-ui` asserts. Packaging follows the 2026-11-09 ruling — a separate
`hunmin-ibus` binary package, with the core in a shared `libhunmin` runtime
package and the frontend-neutral data in `hunmin-data`, so the jammy artefact
carries no fcitx5 dependency and still has its layouts — and FE14's licence
and provenance files are now present beside every data directory, enforced by
`schema-contract`. The IBus frontend also carries TRACK-autoswitch-improvement-1's opt-in personal key log
(`docs/trace-spec.md`), compiled out of shipped builds.

**CI activated 2026-11-22, maintainer request.** Both packaging jobs run on the
nightly rung (not per PR). The `deb` job (noble artefact) is
re-enabled, and a new `ibus-jammy` job builds the 22.04 artefact on a real
`ubuntu-22.04` runner with the `nobilus` build profile — which drops the fcitx5
Build-Depends and the `hunmin` binary package, leaving IBus 1.5.26 plus the core.
That job runs the four IBus lanes on the target, not only on the 26.04 host:
the header diff earlier in this section proves source compatibility, and the
2026-11-09 jammy VM probe proves a commit path with a *probe* engine, but neither
proves that the shipped engine behaves identically. `linux` also runs on nightly
because `deb` needs its fcitx5 install-tree artefact. Each packaging step prints
its own `dpkg-buildpackage` wall time; the numbers belong to the first nightly
run, not to prose here.

**Resolved 2026-12-24 (issue #490):** FE11's reading is no longer a per-frontend
LOC budget. The maintainer direction is that design ownership is the constraint:
shared behaviour lives in `libhunmin` or `frontends/common`, and
`tools/check-frontend-invariants.py` reports adapter code-LOC as an advisory
signal only (the former 1000-line budget from #322 is history). The opt-in trace
sink still lives outside the adapter files.

**The config store is decided (2026-11-22, issue #327).** Not open any more, and not yet
built: five rows, a GSettings schema, a separate setup binary launched from the panel's
Preferences, live apply, and its own binary package. Pricing, the measurements behind it,
and the one cost the ruling accepted after the fact (a dconf store cannot be isolated from a
test by environment, so persistence is a CI-only case) are in `docs/OPTIONS-MEASURED.md`
§IBC; the requirement is `docs/SPEC-FRONTEND.md` §FE17. Until it is built the engine still
runs engine defaults, and `HUNMIN_IBUS_LAYOUT` is still a D3 test seam rather than a backend.

### Track 2 — auto-switch improvement (correctness, expectability, …)

The earlier "reproduce the recorded baseline" gate (INDICATOR-baseline-reproduce) is **retired** on the
maintainer's 2026-11-21 instruction: the baseline figures and the corpus behind them
were removed on 2026-11-08 together with `docs/MODES-METRICS.md`, and the judgement
definition changed, so there is nothing left to reproduce and no pass line to compare
against. The retirement and its reason are recorded in
`wiki/raw/sessions/2026-11-21-modes-failures-and-the-domain-mode-idea.md`.

**Purpose (recorded 2026-11-27).** The maintainer stopped the INDICATOR-expectability lane on this,
verbatim:

> "내가 기대하는 건 이런 아이디어들을 제안하고, 구현해서 실험해 보는 걸 T2의 주요
> 태스크로 생각하고 있었는데 그 방향으로 진행하지 않는 것 같아서, 작업을 다 마쳤을
> 때, 엉뚱한 결론을 내고 있을까 걱정된다."

So this track's task is to **find the design** the feature should have — proposing
alternatives, building them, and measuring them against each other — not to keep
grading the shipped one. The harm it exists to remove is the mid-word conversion
itself, in the same session's words:

> "자동 변환 기능이 제공했으면 하는 기능 중, 중간 변환이 적었으면 하는 건, 이런
> 방식으로 개선할 수 있지 않을까 생각하고 있어."

The three alternatives named that day — show the alternative instead of replacing
the input; convert only when a key asks; allow an English word + Korean particle —
are quoted in `wiki/raw/sessions/2026-11-27-t2-direction-and-the-three-proposals.md`
§1 with their costs, and the shipped practice they are compared against is
`docs/MODES-PRIOR-ART.md`. What that binds every issue in this track to:

- **Name the design the issue serves.** INDICATOR-no-net-loss–INDICATOR-latency grade the shipped judgement (deliver,
  then let the person repair), so an issue that only tightens a gate keeps that
  design and has to say so.
- **A proposal carries its cost and what would falsify it** in the track's own
  measurement terms (`docs/MODES-MEASUREMENT.md`); a gate passing is not a design
  being chosen.
- **A ruling stays the maintainer's.** Issues carry measurements and options.
- **The quality target is KP25's** (maintainer, 2026-12-01: "이건 T2에서도 동일하게
  품질 목표로 삼아도 될 것 같아"). Typing cost — strokes over the minimum the final
  text needed — is measured and attributed the same way for this track's designs
  as for the keypad; the definition, the 10 % usable line and the procedure live
  in `docs/SPEC-ANDROID-KEYPAD.md#§KP25` and `docs/INPUT-COST.md`, and are not
  restated here.
- The track exits on **a comparison the maintainer can choose from**, not on a
  greener number for one design.

Problems felt in actual use, collected to feed the next ruling rather than graded by
a reproduced number (findings, not rulings — same session page carries the detail):

- typing `자동변환` on sin3-p2 in Latin mode is not recognised as Hangul: a jamo key
  that is punctuation on the Latin layout ends the word and is dropped from the slot
  log, so the Hangul reading is truncated.
- `opencode` is not recognised as English: exact-token lookup against en_US does not
  expand compounds; `open` and `code` are each present, the concatenation is not.
- shell commands sometimes flip to Hangul: a token absent from the dictionary is read
  as positive evidence for the other script, and on a jamo-only layout almost any key
  run is a well-formed syllable.
- a `/update` slash command is unreliable: `/` is a mapped key, so with autoswitch on
  the engine consumes it and the host never sees the raw event that opens the palette.
- Alt+Enter at the end of a word appears to move the edited text to the next line
  (unverified observation; needs a frontend and a reproduction).

Improvement therefore means firing more *correctly*, not firing more — success stays
ReqMode11/ReqMode12's keystroke aim with repairs priced in (`docs/SPEC-MODES.md` §ReqMode11/§ReqMode12). The
harness (`tools/modes-metrics.py`, ctest `modes-metrics-selfcheck`) emits the quantities
below; no new harness is needed for INDICATOR-no-net-loss–INDICATOR-pool-capture. Issue #307 carries the domain-mode discussion.

- **INDICATOR-no-net-loss** — `q_pool_share_measured ≥ 0` on the pinned corpus.
- **INDICATOR-pool-capture** — stepwise pool-share + manual-intervention lines (K2/`METRIC-ratio-to-manual-baseline`
  corpus-invariant shapes), each stated with its implied misfire budget at the
  measured repair cost, plus a wrong-direction guard per direction.
- **INDICATOR-expectability** — mid-word display flips reduced at equal pool share
  (MODES-display-flicker, `docs/SPEC-MODES.md` §MODES-display-flicker); changing the ruled per-key default is
  a ruling, not an optimization.
- **INDICATOR-latency** — per-keystroke wall time of the display path measured first,
  numeric line set after the first measurement (no baseline exists today).

Every run uses a sha256-pinned corpus artefact (provenance in `meta.json`, bulk
corpora stay outside the repo per AGENTS.md) and is stratified by direction,
guard class, and token class. `tools/autoswitch-gates.py` grades INDICATOR-no-net-loss/INDICATOR-pool-capture from the
`tools/modes-metrics.py` report; `docs/MODES-GATES.md` records its inputs,
arithmetic and current finding.

**Measured 2026-11-24 (issue #295, INDICATOR-expectability).** The report now emits the mid-word display
flips (`docs/MODES-MEASUREMENT.md` §2.5) and the checker grades a pair of runs at
an equal pool share. On the pinned corpora one key of display stability cuts the
flips by roughly 80–82% with `q` unchanged to the digit; the mechanism is MODES-display-flicker's
`judge_hold` option, which ships at its `0` (the ruled rendering) because the
default is a ruling and not an optimisation. The numbers, the option's contract
and the open default question are in `docs/SPEC-MODES.md` §MODES-display-flicker; the gate's inputs
and fixture are in `docs/MODES-GATES.md`. Issue #239 (옛한글 byte-exact) stays a separate
SPEC decision and is not folded into these gates.

**Decisions (earlier issues):** target corpus population (typed messages vs broad
text); aggregation (per-sentence mean vs corpus-wide ratio); assumed repair cost
`k`; whether a repair counts as a manual intervention; two numbers or three for
MODES-metric-pass-line/B2; data-absent precondition statement; the numeric INDICATOR-no-net-loss–INDICATOR-latency lines themselves;
ReqMode9 threshold re-basing now that `hangul_valid` is structural; second-dictionary
distribution shape; `word_cap`/`judge_timing` settings rows; app preedit-tolerance
measurement.

### Track 3 — Android virtual keypads (original 0.4 lane)

**The Korean keypad form is 두벌식.** The maintainer clarified the goal
(2026-11-22, quoted verbatim): *"그 입력기들이 제공하는 레이아웃을 보면 천지인 등의
다양한 입력 방식이 있는데, 그 중에서 두벌식 형태를 채용하자는 거였어."* So 두벌식 is
chosen among the Korean input methods (천지인/세벌식/모아키…); the symbol-layer
home is a separate question. Prior art: `docs/ANDROID-KOREAN-IME-SURVEY.md`
(두벌식 is the common denominator of Hangul-supporting open-source Android IMEs;
their mainstream symbol mechanism is a separate symbol page). The usability
problem behind 기호 입력 — the mode-switch tax of typing numbers/symbols
mid-Hangul — is analysed in interaction counts in
`docs/ANDROID-SYMBOL-INTERACTION.md`.

**What already exists, measured against the tree:**

- **Layouts as data.** `dubeolsik.json` (26 keys) and `us-qwerty.json` (47 keys)
  are in `libhunmin/data/layouts/`, each key carrying a `plain` and a `shift`
  layer. The engine maps a key event to jamo/literal; it does not care whether the
  event came from hardware or a touch. AGENTS.md's one idea — layout behaviour is
  data — is exactly what makes this lane mostly presentation work.
- **The composition engine and eojeol buffer** already serve the hardware path on
  Android (`LayoutPicker.kt` renders the layout strip today; it is a strip plus a
  mic, not keys).
- **Keymap export tooling** (`tools/kcm_export.py`, 16 files under
  `frontends/android/keymaps/`) exists for hardware keymaps and is a candidate
  source for key-cap labels — unverified whether it covers labels or only codes.

**The design question the lane owns — and the data says it is real:**

Three-goal support means **three layers per key** (plain / shift / 기호), but the
layout JSON encodes only `plain` and `shift` (measured: 47/47 keys in `us-qwerty`
carry both, nothing carries a third). So 기호 입력 needs a decision before any
pixel is drawn, and the honest options are comparable:

1. **A symbol layer in the layout data** — a third per-key entry (e.g. `alt` or
   `symbol`), still data — but **not** engine-free: the loader and key API select
   only `plain`/`shift` today, so an engine change is required (measured in
   `docs/DESIGN-ANDROID-SYMBOLS.md`). The engine already takes key
   primitives (`Literal | SlotJamo | Ambiguous | Sequence`). Cost: a schema change
   to `docs/SPEC-SCHEMA.md` territory and `doctor.py` validation, and every layout
   file grows.
2. **A separate symbol layout/page in the frontend** — the keyboard shows a
   symbol grid that sends ordinary key events or direct commit strings. Cost: the
   symbol set lives in the frontend or a new data file, not in `data/layouts/`;
   two homes for what "what symbols exist" means.
3. **Hardware-convention emulation** (long-press on a key yields its shifted/symbol
   variant, Android-style) on top of option 1.

Which is the optimum is a design analysis for the lane to write, not a ruling here
(AGENTS.md: analysis presents designs as comparable; the maintainer chooses).
The analysis is `docs/DESIGN-ANDROID-SYMBOLS.md` (issue #298); it separates the
data home, the selection mechanism and the interaction, and records the measured
engine/doctor costs. What the measurement above does settle is that **doing 0.4
as "just render the JSON" is not sufficient** — the third layer does not exist in
the data today.

**Scope boundaries implied by the goal:**

- 두벌식 + QWERTY only, so 0.4 does not block on 세벌식/sin3-p2 key-grid ergonomics;
  but because layouts are data, shipping more is a content decision, not a code one.
- Android first (where "soft keyboard" names a real gap: the input view today).
  Whether fcitx5 needs anything (onboard etc.) is out of scope unless named.
- QWERTY means the Latin path through the engine must survive touch: `us-qwerty`
  is marked "Latin, no composition" in its own name field — the commit path for
  direct Latin text from touch needs at least one golden test.
- Shift state, auto-capitals, and gesture (swipe) input are not in the stated goal;
  they enter only if the lane's spec asks.

**Prior-art note:** absence of prior art in this repo is a gap, not a verdict —
Android IMEs universally ship a soft keyboard, so this lane closes a standard
capability, and the interesting question is only which layer model the data should
carry.

**Decisions (earlier issues):** symbol layer — third layer in layout data
(schema+engine+doctor change, golden-testable) vs separate frontend symbol page
(zero ABI cost, 0.4-shippable) vs long-press emulation; geometry home (hardcoded
US rows vs schema field); keypad coverage for the default `sin3-p2` (case
values, no `.kcm`) vs dubeolsik-only; shift behaviour (one-shot minimum, lock /
auto-capitals out unless the lane spec asks); functional-key placement and
gestures (in or out); candidate window (`onCreateCandidatesView()` vs
preedit-only + existing Hanja dialog); mic button in English mode; touch-key
data source (build-time codegen vs runtime JSON vs new JNI); fcitx5 stays out of
scope unless named. **Since 2026-11-23 (#296)** the accessibility / haptics /
landscape item is closed as three requirements: KP20/KP21/KP22 in
`docs/SPEC-ANDROID-KEYPAD.md`, each following the Android platform convention
the issue names, with the platform-contract facts measured rather than assumed.

### Track 4 — partial-match Hanja recommendation

Today (A3, `docs/SPEC-OVERVIEW.md` §A3): word candidates first, single char as
fallback — `hunmin_suggest_*` (`libhunmin/src/candidate_tables.c`) answers from
krdict/hanja/idioms for the whole buffer, and the F9 window commits the whole
word or nothing. When the buffer is not in the dictionary the user gets only
single-syllable candidates and types the rest by hand. The maintainer's idea,
recorded here for the ruling issues: recommend up to the matching part of the
dictionary, let the user select it, then recommend again for the remaining
buffer up to its next matching part — iterating until the buffer is consumed.

The mechanism is comparable, not decided (AGENTS.md: analysis presents designs
as comparable; the maintainer chooses):

1. **Engine-side longest-prefix match** — `candidate_tables.c` tries the
   buffer's prefixes against krdict (word entries first, then idioms), returns
   partial candidates with the consumed length, and the frontend commits the
   selected Hanja plus keeps the remainder as a fresh composition for a second
   `suggest` round. Cost: a new suggest contract (consumed length in the ABI),
   prefix-search cost measurement, and a clear rule for what "matching part"
   means when several prefixes match (longest? highest frequency?). Still data +
   rule tables, no per-layout anything in the core.
2. **Frontend-side segmentation** — the adapter splits the buffer and queries
   each part. Cost: the split logic lives in three frontends instead of one
   shared place, and every frontend must re-derive the same segmentation —
   the drift class `docs/FRONTEND-EQUIVALENCE.md` exists to prevent.
3. **No engine change, manual retype** — after a partial selection the user
   retypes the remainder. Cost: zero ABI work, but the efficiency gain the
   track exists for is unmeasured and likely small; it is the baseline the
   other two options must beat.

What the measurement must settle before any code: on the shipped krdict, how
often a typed Hangul buffer has a dictionary prefix at all, how long that prefix
is on average, and how many selection rounds the average out-of-dictionary word
needs — priced in keystrokes against the current single-char fallback, the same
way Track 2 prices auto-switch. The candidate window already re-opens per
selection on fcitx5/TSF/Android, so the presentation half is mostly reuse; the
open half is the lookup contract and what happens to the remainder of the
buffer (re-compose as Hangul, commit as-is, or keep in preedit).

**Measured 2026-11-23 (issue #300, TRACK-partial-match-hanja-1):** the measurement exists —
`tools/measure-hanja-prefix.py` (guard: ctest `hanja-prefix-selfcheck`) on three
sha256-pinned frequency lists (kowiki, AIHub 119, AIHub 624), engine-cross-checked
via `hunmin_suggest_count`. Figures, model assumptions, corpus pins and the
priced options live once in `docs/OPTIONS-MEASURED.md` §HPX; the artefacts and
their tool-written provenance are outside the repository. Two findings change
the decision shape: greedy longest-prefix is within 0.1% of the minimum-rounds
segmentation (the match-rule decision has almost no round-count headroom), and
the single-char fallback is already frontend-drifted (TSF retries the last
syllable; fcitx5/Android offer nothing on an OOV buffer). The pass-line
population and numeric line remain rulings, not measurements.

**Decisions (earlier issues):** match rule and list policy (ruled: longest
match only, steppable shorter/longer, Hangul entry first, cursor after the
remainder -- `docs/SPEC-FRONTEND.md#§FE21`); single-char candidates (the anchor
when nothing longer matches); consumed-length representation in the ABI (per
candidate vs per list -- still open); remainder handling (ruled: in-place
composing session, `§FE21`); cancel (ruled: one gesture, the Hanja key,
`§FE21`); prefix-search data structure and its measured cost; gloss coverage
for partial candidates (`docs/HANJA-GLOSS-DESIGN.md` hanja/2 approval is a
separate open item); window re-open behaviour per frontend (ruled: the window
re-opens on the remainder; the per-frontend key placement is in
`docs/DESIGN-FRONTEND.md`); keystroke-saved pass line on a pinned corpus,
shaped like Track 2's INDICATOR-no-net-loss/INDICATOR-pool-capture.

**Next-lane intake, not a lane:** ideas found while shipping 0.4 (autocomplete,
remaining hint policies, carry-ins) are collected in `docs/PLAN-0.5.md`. The
0.4 release hands that file to the maintainer; it creates no issue and commits
to no 0.5 scope by itself.

## 1.0 — after usage polish

Open by definition; nothing may be asserted here yet.

---

## What this plan does not do

- It settles no B-item. B1–B9 are rulings and stay the maintainer's
  (AGENTS.md: "네 멋대로 기각하지마").
- It does not duplicate status. If `REMAINING-WORK.md` and this file ever disagree
  about *whether something is open*, `REMAINING-WORK.md` wins — this file only
  says *which release* a thing is planned for, and the disagreement itself is a
  finding to report, not to resolve here.
