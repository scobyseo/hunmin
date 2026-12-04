# INPUT-COST — scoring a typing session: strokes vs the minimum, and why the extras happened

Requirement: `docs/SPEC-ANDROID-KEYPAD.md#§KP25`. The maintainer's target: up to
**10 % more strokes than the final text needed** is usable, and bringing that
number down is the goal. The same target governs Track 2
(`docs/MILESTONES.md` §"Track 2 — auto-switch improvement").

This page is the **procedure**: how to record a session on a device, pull it, and
score it. The metric's definition lives in KP25 and is not repeated here.

## 1. Record

The sink ships in the debug APK and is off until told otherwise; it resumes
across service restarts and reboots because the case label is stored.

```sh
export ANDROID_SERIAL=<device>          # the phone, when more than one is attached
tools/e3-trace.sh start my-case-2026-12   # opens e3.trace + ui.trace
# … type for a while …
tools/e3-trace.sh mark end-of-paragraph    # optional: annotate a moment
tools/e3-trace.sh stop                     # close both files
```

Two files in the app's `files/`:

| file | what it holds |
|---|---|
| `e3.trace` | one line per key the ADAPTER saw: `base`, `char`, `commit`, `preedit`, `consumed` |
| `ui.trace` | one line per keycap PRESS (`ui: tap`), per gesture decision, symbol commit, page transition, shift change |

`ui: tap` is what makes a **press that produced nothing** visible (KP25); the
engine's answer is the `e3.trace` line that follows, or its absence. Secure
editors are never traced (#333), so a password session cannot be scored — and
must not be.

## 2. Pull

```sh
tools/e3-trace.sh pull my-case-2026-12     # -> tests/conformance/my-case-2026-12.trace (+ .ui.trace)
# or, without writing into the tree:
adb shell run-as org.hunmin.ime cat files/e3.trace > /tmp/s.e3.trace
adb shell run-as org.hunmin.ime cat files/ui.trace > /tmp/s.ui.trace
```

## 3. The final text

The scoring is *against the text the session was meant to produce*, so take it
from the editor the person typed into, not from memory: copy the field's text,
or (for a long session) keep the text in a file and pass `--text-file`.

## 4. Score

```sh
tools/input-cost.py --trace /tmp/s.e3.trace --ui /tmp/s.ui.trace --text "안녕하세요"
tools/input-cost.py --trace /tmp/s.e3.trace --ui /tmp/s.ui.trace --text-file final.txt --json
```

Output:

```
ideal strokes   : 6
actual strokes  : 10   (taps 10, engine events 10)
overhead        : +66.7 %   (target <= 10 %)
  corrections   : 2 (a delete + its retype)
  dropped taps  : 0
  wrong keys    : 0
ideal stream    : verified: 6 strokes replay to the text
detail:
  DEL at event 5 (correction)
  DEL at event 6 (correction)
```

Exit codes: `0` scored and inside the target, `1` scored and **over** it, `3`
the ideal could not be verified (the tool refuses to divide by a denominator it
could not replay through `hunmin-sim` — a wrong ideal is a wrong evaluation).

## What the number does and does not include

Included: every keycap press; every gesture that typed; the deletes; the mode
switches. Excluded, and named here so the number is not read as more than it is:

- **The ideal assumes a perfect typist with the right layout already chosen.** A
  한/영 switch is charged one stroke; if the person would have needed it anyway,
  that stroke is in both numbers.
- **Corrections are counted, not attributed to a cause beyond the four classes**
  (correction / dropped press / wrong key / extra gesture). "Why" in the deeper
  sense — a key that needs too much reach, a threshold that misreads a swipe —
  is read from the `ui.trace` evidence next to the finding (the gesture record
  carries the trajectory and the gates).
- **Scoring one session at a time.** The trend across sessions is the goal; the
  tool reports one, and two sessions are compared in the same terms by running
  it twice.

## Why the ideal is derived, not listed

The ideal stream comes from the layout's own data (jamo → key, compose rules →
extra keystrokes) and is then **replayed**: the keys must reproduce the text, or
nothing is reported. That is the rule the other key tooling in this tree
follows (`tools/jamo-keytable.py`, `tools/sin3p2-ksgen.py`, `tools/modes-metrics.py`),
and the reason is recorded in `docs/CODE_RULES.md`: six harnesses once returned
confident zeros from hand-derived mappings. A denominator that is silently wrong
is worse than no measurement.
## 6. What the first real session showed is missing (2026-12-04)

The first phone session (1,035 engine events, 1,192 presses, 47 editor sessions,
`#367`) produced numbers, and produced **four things the harness cannot answer**.
They are listed here with the cost of fixing each, in the order they block the
evaluation.

### 6.1 Pairing a press with its engine answer — SOLVED by KP27 (2026-12-05)

**Measured:** 1,142 presses must reach the adapter; 1,035 did. **107 (9.4 %) have
no engine answer**, and nothing can say which ones.

Why not:

- neither sink writes a clock (`ui: gesture` has `dur_ms`, not a timestamp);
- the two sinks open and close on **different events** (3,227 `ui` session markers
  vs 2,035 `e3`), so there is no shared session id to align them; and
- `e3.trace` cannot gain a per-event field casually: `tools/trace-check.py`
  rejects any record field the spec does not define, so a timestamp there is a
  change to the tier-C contract (`docs/trace-spec.md` + the checker), not ours
  alone.

**What was done (KP27):** one `ui: press` record per press, written after the
outcome is known, carrying the press point, the outcome (`engine` / `forwarded` /
`none` / `ui`) and the engine's own commit/preedit — so there is nothing left to
pair. `meta` lines are skipped by the conformance checker, so the session id, the
surface, the settings in force and the device string go there for free; a
per-*event* field would have been a tier-C contract change and was not needed.
The `ui: tap` / `ui: touch` pair is retired in favour of `ui: press`, and both
tools still read the older records so the first phone recording keeps scoring.

### 6.2 A session is not a unit of work — the cost number is dominated by drafting

**Measured:** the 47 sessions range from +162 % to +833 %, and the whole log is
+247 %. Inspecting the record, much of that is *discarded draft* (a sentence typed,
deleted, replaced), which is editing behaviour, not mistyping. The metric's
denominator is "the final text", so the number is honest — but it mixes two
things the maintainer wants apart.

**Prompts are withdrawn.** A prompt sheet was proposed here and the maintainer
rejected it, verbatim (2026-12-04): "나한테 뭐라고 쓰라고 하지 마. 그거 안 할 거야.
그 방식으로 평가하는 건 실제 내가 사용하는 패턴과 다를 확률이 너무 커." So the unit
is what the person actually did, and the text comes from the record:
**`input-cost.py --reconstruct`** rebuilds each session's final text (a commit
appends, a DEL removes one character) and scores per session with no `--text` at
all. Separating typing cost from drafting then becomes an analysis question on
the reconstructed text, not a protocol imposed on the person.

### 6.3 The final text has to be typed in by hand

`--text-file` is fed from the person's clipboard. That is error-prone and it is
why I9 (no surrounding-text reads) is not violated — but for a prompt sheet it
becomes unnecessary: the prompt *is* the expected text.

### 6.4 Per-configuration comparison has no key

Comparing "margin 2 % vs 8 %", "split vs not", or two devices needs the
configuration recorded **at the time**, not inferred later. Nothing in either file
records it today (`ui: touch` carries the page and the keycap, not the margin).

### What this implies for sample size

The 47 sessions averaged 22 keys each — too few to separate a 5-point change from
noise. A round that can answer the maintainer's 10 % question needs on the order
of **1,000–2,000 keystrokes per configuration**, i.e. ~10 prompts × 40 characters
each, repeated. The tool can then report the overhead with a confidence interval
rather than a single ratio.
