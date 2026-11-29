# IBus first key after an app switch — evidence collected for issue #342

Status: **measurement record, not a verdict.** The maintainer rules on whether
the reported symptom is a defect and which surface owns it. This page holds what
was checked, what was found, and what still has to be measured on the Ubuntu
22.04 host the issue names.

## The report, in the maintainer's words

> 여러 앱을 왔다갔다 하면서 입력을 하다보면, 첫 글자의 언어 설정이 이상한 건지,
> 예를 들어, 신세벌P2를 사용할 때, 가를 입력하려고 했는데 kㅍ 가 입력이 되는
> 사례가 종종 있었어. 이 때문에 첫 단어를 지우고 다시 쓰는 일이 있었는데, 버퍼
> 상태나 모드 설정 상태가 세션별로 제대로 관리되지 않거나, flush되지 않아서
> 발생하는 문제는 아닌지 궁금하네.

The quoted text is in issue #342; it is `reported`, not `engine-measured` here.
The example's shape — `k` from the Hangul layout and `ㅍ` from the Latin one —
implies a language or boundary event between the two keys, not one uninterrupted
composition (`docs/SPEC-MODES.md` §ReqMode10).

## What the tree already pins (engine-measured, this checkout)

Read at HEAD `43b6f25`, before any change for this task; all four IBus ctest rows
were green in the baseline run.

| Path | What is pinned |
|---|---|
| `frontends/ibus/src/hunmin_engine.c` `hunmin_focus_out` | `hunmin_state_flush` then `hunmin_state_reset`; the word is delivered and the preedit cleared. |
| `frontends/ibus/src/hunmin_engine.c` `hunmin_focus_in` | a no-op — no republish of the mode on entry. |
| `frontends/ibus/src/hunmin_engine.c` `publish_mode` | called on the key path and on settings changes only. The panel indicator can therefore lag the layer after an app switch; this is an indicator-only candidate, not proof of a wrong first key. |
| `frontends/ibus/src/hunmin_state.c` `hunmin_state_reset` | clears the word and key log through `hunmin_buffered_preedit_reset`, not the language or the autoswitch option. One engine-owned state, no frontend copy. |
| `frontends/ibus/test/test_engine_ui.cpp` | `IbusUiTest.FocusOutDeliversTheWordAndKeepsTheMode` and `IbusUiTest.ResetDeliversTheWordAndKeepsTheMode` assert delivery, cleared preedit and surviving mode through the real vfunc. |
| `libhunmin/src/buffered_preedit.c` `judge_boundary` | judges at a boundary, with autoswitch on and at three key inputs or more (`JUDGE_MIN_KEYS`, ReqMode9). A boundary can choose the language of the NEXT word's first key (ReqMode10). |
| `tests/golden/judgement-r8.jsonl` | `hello ` → commit `hello`, `mode_after: latin`; sin3-p2 `jgz.` → commit `음.`, `mode_after: hangul`. No test pins the panel label across a focus cycle. |

A missing flush is not supported as the general path: the flush/reset contract is
deliberate and asserted. That finding narrows the candidates; it does not say
which path produced the reported word.

## What this host could measure, and what it could not

`tools/ibus-first-key-probe.sh` collects the host half read-only: it calls
`tools/ibus-engine-status.sh` and `tools/ibus-trace-enable.sh status`, reads
`gsettings`, and hands every personal log to `tools/ibus-first-key-probe.py`.
It never enables the trace, restarts IBus, writes `/usr` or touches a daemon.

Measured here (host facts, not project requirements):

| What | Value | Grade |
|---|---|---|
| `gsettings get org.freedesktop.ibus.general use-global-engine` | `true` | host-measured, 2026-11-30 |
| `ibus version` | `1.5.34-rc2` | host-measured — **not** Ubuntu 22.04's 1.5.26 |
| trace wrapper | installed; backup `/usr/bin/hunmin-ibus.pkg` matches dpkg | host-measured |
| personal logs | nine files under `~/.local/state/hunmin`, one per engine PID | host-measured |
| `build-trace` in this worktree | absent; installed copies under `/usr/local/lib/hunmin` are used | host-measured |

Issue #342's premise that this host has no IBus did not hold. The distro line is
different, however, so these logs are supporting evidence only; the Ubuntu 22.04
measurement in the issue's Verification remains owed.

The personal logs were read with the new probe:

| Log | Events | Han/Eng presses | `judged` events | Mode-carry candidates | Gaps ≥ 3 s |
|---|---:|---:|---:|---:|---:|
| `key-log-20261128-102109-3271.jsonl` | 19,697 | 73 | 0 | 0 | 76 |
| `key-log-20261130-070330-3260.jsonl` | 536 | 13 | 0 | 0 | 11 |

A "mode-carry candidate" is a first key of a word whose recorded mode differs
from the previous word's last mode. None appeared in the two largest logs. That
is a finding about **these logs**, not a refutation of the report: a gap in `t`
or a new PID is a candidate app switch, not proof of one — the personal-log
dialect has no window identity (`docs/trace-spec.md` §"Personal key log") — and
`judged` is absent from every event, so boundary rewrites are not observable in
these captures. The field exists and is emitted when the trace is built with
judgement support (`engine-d1-ibus-trace-judged`), so a fresh capture can carry it.

## Full-stack measurement on this host (2026-11-30)

`tools/ibus-app-switch-probe.sh` was added and run. It builds a private
session bus + Xephyr + two GTK clients + a **trace** engine from
`build-trace`, moves X focus between the two windows, and leaves the personal
key log in a staged directory. No live daemon, session bus or `/usr` file was
changed; all children were killed by PID. The run artefacts are under
`/tmp/hunmin-appswitch.9gDuFr` (a tmpfs path, kept only for this session).

What was observed in `key-log-20261129-230656-40404.jsonl` (56 press events):

| Observation | Evidence | Grade |
|---|---|---|
| One engine PID across all three app-switch cycles | one log file, pid 40404; no second file appeared at any focus change | host-measured; matches `use-global-engine=true` |
| Mode changes only on the person's Han/Eng key | every `lang: true` row flips `mode`; no other row does | host-measured |
| No boundary judgement in this session | `judged` absent on all 56 events, including `hello ` and `가 ` boundaries | host-measured; the staged store stayed at the schema default (OFF) despite the env seam and a staged schema — the reason is not established here |
| Focus movement itself does not flush the word | the boundary commits at the space, not at `xdotool windowfocus` | host-measured for this X11/GTK stack |
| The `kㅍ` shape can be produced by key ORDER | adversarial round: `k` (Hangul `ㄱ`), then `f` while still Hangul (`ㅍ`), then the Han/Eng key; commit `ㅍ` | host-measured, **shape only** — the language key was placed there by the probe, not by an app switch |

The last row matters and must not be over-read: it reproduces the *shape* the
maintainer described, but by deliberately pressing the language key **after**
the second character. It does not establish that an app switch produces that
order, and it is not a refutation of the report. It does show that a single
shared engine PID plus an OFF autoswitch store is sufficient to produce a
`k`-then-`ㅍ` word without any per-context buffer corruption.

The correct key for 가 in `sin3-p2-basic` is `kf` (`tools/jamo-keytable.py`,
per-slot probe), not `kp`; an earlier draft of the probe used `kp` and its
output was discarded rather than reported.

Limits of this run, stated because the issue's Ubuntu 22.04 measurement is
still not done: this host is 1.5.34-rc2 on Wayland with a private X stack; the
focus switches were synthetic (`xdotool windowfocus`); autoswitch stayed OFF,
so the boundary-judgement candidate is untested here; and the panel indicator
was disabled (`-p disable`), so the indicator-only candidate is untested too.

## Log-free diagnostic for the 22.04 host (2026-11-30)

Some 22.04 hosts cannot export the personal key log. For those, the engine now
publishes a **second IBus property**, `hunmin-diag`, with a compact fact line.
It is not a ruling and it does not change input behaviour; it is the evidence
the maintainer reads on the machine and reports back as text.

After an app switch the label reads:

```
mode=<hangul|latin> judged=<0|1> judged_language=<none|hangul|latin> first_key=-
```

and after the first consumed key:

```
first_key=base<N>-id<N>-used<N>-after<latin|hangul>-preedit=<text>
```

`mode` is the layer's language at entry; `judged=1` means a boundary ran its
judgement since the last entry and `judged_language` is what it decided;
`first_key` names the key the engine actually handled. Those three facts are
enough to classify the candidates **without watching the panel by eye**:

| Label reads | Candidate it supports |
|---|---|
| `mode` is the new word's language, `judged=0`, first key lands elsewhere | mode carried across the focus cycle |
| `judged=1`, `judged_language` matches the wrong first key | boundary judgement |
| a commit/flush happened at entry, or the engine PID changed | focus timing (not visible in the property; report the observed event) |
| `mode` and `first_key.after` agree but the displayed language was wrong | indicator-only — already fixed by `hunmin_focus_in` |

How to read it in 22.04: the property is registered with the engine, so the
IBus panel renders it; copy the `hunmin-diag` line shown after switching apps
and send it back. If the panel does not show properties, use the D2 capture
same as the test does — no file is written by the engine either way.

The getter behind `judged` is `hunmin_state_take_judged_boundary`
(consume-once, so one boundary attributes to one app entry). It is pinned by
`IbusStateTest.JudgedBoundaryIsReportedOnceWithoutChangingTheMode`.

The property itself is **compiled only into the opt-in trace engine** (`-DHUNMIN_TRACE=ON`), like the rest of `frontends/ibus/src/trace/`: a shipped engine carries no diagnostic surface. Its case,
`IbusUiTest.DiagnosticPropertyReportsTheFirstKeyAfterFocusIn`, is registered
only in a trace build. Both normal and trace builds have green `engine-d2-ibus-ui`;
the case list differs exactly by that one test. A host using this diagnostic
therefore runs the trace build — it need not export the key log or use root,
but it does need the opt-in binary.

## Procedure for the Ubuntu 22.04 host

Nothing below touches this host. Run on the maintainer's own session, as the
instructions printed by the tools say:

1. Before: `bash tools/ibus-first-key-probe.sh` and keep the output.
2. With a trace build present (`cmake -B build-trace -DHUNMIN_TRACE=ON &&
   cmake --build build-trace`): `sudo bash tools/ibus-trace-enable.sh enable`,
   then, as the desktop user, `ibus restart`.
3. Reproduce the app-switch sequence with sin3-p2-basic, including an intended
   가 that comes out as `kㅍ`; note the time and the two apps.
4. `sudo bash tools/ibus-trace-enable.sh disable`, then `ibus restart` again.
5. After: `bash tools/ibus-first-key-probe.sh` and compare the PID split, the
   gap around the noted time, `mode_before`/`mode_after` of the first key,
   `used` (`consumed` in the log) and any `judged` row.
6. Record which of the four candidates the capture supports: mode kept from the
   previous context, boundary judgement, focus timing, or indicator-only
   desync. Do not turn that into a ruling in the issue or this page.

The trace wrapper's own documentation records what survives a reboot and what an
apt upgrade overwrites; read it before step 2 rather than assuming the wrapper is
active because a log exists from an older session.

## Fix shipped for the indicator-only candidate (2026-11-30)

`frontends/ibus/src/hunmin_engine.c` `hunmin_focus_in` was a no-op. The key
path and settings changes call `publish_mode()`, but a focus cycle did not —
so a panel redrawn on app entry could show the previous language while the
layer (which deliberately keeps its mode across focus_out) was already in the
other one. The fix publishes the mode on focus_in; it does not flush, reset,
or touch the buffer.

Pinned by `IbusUiTest.FocusInRepublishesTheModeAfterAnAppSwitch` in
`engine-d2-ibus-ui`: Latin mode + a word in flight + focus_out (word delivered)
+ focus_in must publish `영`, and the next key must still compose as Latin.
A negative control with `publish_mode()` removed from focus_in turns ONLY this
case red, so the assertion measures the change rather than the surrounding
contract. All six IBus D1/D2 tests are green with the fix restored.

This addresses the **indicator-only** candidate only. It does not claim to fix
a wrong first KEY caused by mode carry, a boundary judgement, or focus timing;
those still need the maintainer's own 22.04 run and observation. The maintainer
is asked to try the built engine and report whether the panel label and the
first key now agree after an app switch.

## Regression case status

One ctest case was added in the fix above. The shared IBus lane already pins
focus-out delivery and mode survival (`engine-d2-ibus-ui`), the judgement corpus
(`engine-d1-ibus-judgement`) and the panel label on the key path
(`engine-d2-ibus-ui`, `ModePropertyTracksTheLanguage`). What has no case yet is
the panel label **after a focus cycle**, and the reproduced first-key sequence —
both need a captured sequence to pin an expectation, per FE10's rule that a
shared expectation is not duplicated in an IBus-only test.

Baseline before this pass: 123/124 tests passed; `builds-android` failed because
`ANDROID_NDK` was not exported to the ctest process, unrelated to IBus.
`tools/ci-time-budget.sh build` measured the inner loop at 26.8 s (budget 30 s)
and the slow tier at 132.4 s (budget 60 s) — the slow tier was already over
budget at HEAD. No test was added, so neither number moved because of this work.
`tools/docs-lint.py` and `tools/req-map-check.py` were green.
