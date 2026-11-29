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

## Regression case status

No new ctest case was added in this pass. The shared IBus lane already pins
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
