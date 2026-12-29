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
| `e3.trace` | one line per key the ADAPTER saw: `base`, `char`, `commit`, `preedit`, `consumed`, `t`, `judged`/`mode` |
| `ui.trace` | one line per keycap PRESS (`ui: press`), per gesture decision, delete action (`ui: delete`), symbol commit, page transition, shift change |

`ui: press` is what makes a **press that produced nothing** visible (KP25): the
line is written AFTER the outcome is known, so it carries `outcome` (`engine` /
`forwarded` / `none` / `ui`), the point inside the keycap (`x`/`y`/`w`/`h`) and
the engine's own `consumed`/`commit`/`preedit`. On a `forwarded` press too,
`commit` is what that press actually delivered (empty for a clean declined
BackSpace) and `preedit` is the remaining display, so a stale re-commit like
#515 shows up in `ui.trace` instead of being hidden. A press needs no pairing and
nothing about it has to be guessed — which is what makes a press with no engine
answer countable (`outcome: none`) instead of unattributable. That gap was
measured on the first real session (107 of 1,142 presses, 9.4 %, 2026-12-04,
#367) and its log predates the record, so it is a measurement of the gap, not a
before/after with the record in place.

**Delete action records (`ui: delete`, #400).** One line per delete action in
the configured unit and path (`unit` key/syllable/word/all, `path` tap/
swipe_left/long_press): `chars_before` and `chars_after` are the composing
display's LENGTHS only, `dels_sent` is the number of DEL key events the action
sent, and `last_char_jamo` is the jamo count of the last display character (`0`
for the backspace tap path). A swipe-left delete has no `ui: press` record, so
`ui: delete` is where the SYLLABLE path appears; `tools/time-attribution.py`
reports these under `delete_actions` by unit/path (including
`crossed_after_bare_consonant_state` = one action removed 2+ display characters
after a complete-syllable + bare-consonant preedit, and
`stopped_after_one_after_bare_consonant_state`). That is the measurement C for
the #400 SYLLABLE ruling; a real SYLLABLE capture needs
`meta.settings.delete_unit: "syllable"`.

**One session and one clock.** Both sinks write the same `meta.started` (the
session id) and every event carries `t`, milliseconds from one monotonic origin
(KP27). `tools/input-cost.py` reports the pairing, so a run can say whether the
two files it was handed are one session before any number is read from them.

Secure editors are never traced (#333), so a password session cannot be scored —
and must not be.

## 2. Pull

```sh
tools/e3-trace.sh pull my-case-2026-12     # -> tests/conformance/my-case-2026-12.trace (+ .ui.trace)
# or, without writing into the tree:
adb shell run-as org.hunmin.ime cat files/e3.trace > /tmp/s.e3.trace
adb shell run-as org.hunmin.ime cat files/ui.trace > /tmp/s.ui.trace
```

## 3. The final text

The scoring is *against the text the session was meant to produce*. Two ways to
have it, and the first is the one the lane runs on:

- **`--reconstruct`: from the log alone.** A commit appends, a delete removes one
  character, and a `meta` line is a session boundary. No prompt sheet, no
  clipboard — the maintainer's instruction (2026-12-04, verbatim): "나한테 뭐라고
  쓰라고 하지 마. 그거 안 할 거야. 그 방식으로 평가하는 건 실제 내가 사용하는
  패턴과 다를 확률이 너무 커." Natural usage is the unit, and the text is what the
  person left in the editor.
- **`--text` / `--text-file`: the text itself**, when it is known (a fixed
  sentence, or a field copied out afterwards). The prompt-sheet protocol this
  page once proposed is withdrawn by the instruction above.

## 4. Score

```sh
# natural usage: the text comes from the record
python3 tools/input-cost.py --trace /tmp/s.e3.trace --ui /tmp/s.ui.trace --reconstruct
# a known text
python3 tools/input-cost.py --trace /tmp/s.e3.trace --ui /tmp/s.ui.trace --text "안녕하세요"
python3 tools/input-cost.py --trace /tmp/s.e3.trace --ui /tmp/s.ui.trace --text-file final.txt --json
```

`--reconstruct` output:

```
session         : 2026-12-06T00:00:00Z (both sinks)
presses         : 9   engine events: 8
outcomes        : engine 8, none 1
t e3.trace   : 12..272 ms
t ui.trace   : 10..270 ms
source          : ui:press (per session, no prompt)
sessions        : 1 (1 with text)
strokes         : 9
ideal strokes   : 6
overhead        : +50.0 %   (target <= 10 %)
drops           : 1 press(es) with no engine answer (outcome none)
worst sessions:
    9 strokes vs ideal    6  '안녕'
```

`sessions`/`scored` are per `meta` segment: a service restart resumes the same
session id, so one person's session is one measurement, not two. A run whose
files name a different session prints `MISMATCH` — the two files are not one
session and their numbers must not be combined.

The reader's two-file path is pinned by `tests/input-cost/`: one session with a
dropped press and a delete inside the composition, **shaped, not captured** (its
README names which lines came from `hunmin-sim` and which were synthesised).
`input-cost-selfcheck` reads it, so the pairing, the counts, the `t` spans and
the delete rule cannot regress without a red guard.

A mixed Android capture (soft keypad plus hardware keyboard) has two surfaces:
`--per-surface` scores ui:press keypad strokes with the soft Hangul layout
(dubeolsik by default, `--keypad-layout` to override) and reports its presses,
deletes, ideal strokes, overhead and sessions (the keypad presses exclude
nothing; the ideal is from the text reconstructed from the press records).
The hardware table needs at least one keypad press paired to an engine event
and the shared clock/session id; otherwise it is not computable and the tool
prints that line plus the unpaired engine-event count instead of a table. The
unassigned session count (no press records and no clock to pair) is reported;
the surfaces are never pooled. A single `--layout` run on a mixed capture is
refused with a warning naming how many sessions have ideal strokes > presses and
points at `--per-surface`.

Output for a known text (the `--text` path is unchanged):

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

For layouts whose key values are case trees (`sin3-p2`, `sin3-p2-yet`,
`sin3-p2-basic`), the per-slot jamo → key table is probed from the engine by
`tools/jamo-keytable.py` (the tool `tools/input-cost.py` chains to instead of
inverting the layout JSON); `tools/sin3p2-ksgen.py` is the deeper automaton
search where slot state matters. The stream is replayed word by word because a
space is inserted by the client, not the engine; a stream that does not replay
is reported as unverified rather than scored.

## 6. What the first real session showed is missing (2026-12-04, #367)

The first phone session (1,035 engine events, 1,192 presses, 47 editor sessions)
produced numbers, and produced four things the harness could not answer. They are
kept here with their status, because a gap that closed silently is a gap that is
re-discovered.

### 6.1 Pairing a press with its engine answer — SOLVED (KP27)

**Measured:** 1,142 presses should have reached the adapter; 1,035 did. **107
(9.4 %) had no engine answer**, and nothing in the record could say which ones.

Why not: neither sink wrote a clock, the two sinks opened and closed on different
events (3,227 `ui` session markers vs 2,035 `e3`), and a per-event field in
`e3.trace` would have been a tier-C contract change.

**What was done (KP27):** the press record is written after the outcome is known
and carries it (`outcome` = `engine` / `forwarded` / `none` / `ui`), so a press
needs no pairing at all; `meta` carries the settings in force and the device; and
both sinks share one session id (`meta.started`) and one monotonic origin (`t`).
The 9.4 % and the KP27 reconstruction result are **different measurements of
different sessions** and are not one before/after number.

### 6.2 A session is not a unit of work — the cost number is dominated by drafting

**Measured:** the 47 sessions ranged from +162 % to +833 %, and the whole log was
+247 %. Inspecting the record, much of that is *discarded draft* (a sentence typed,
deleted, replaced), which is editing behaviour, not mistyping. The metric's
denominator is "the final text", so the number is honest — but it mixes two
things the maintainer wants apart.

**The prompt sheet this section proposed is withdrawn** by the maintainer's
instruction (2026-12-04, quoted in §3): the unit is what the person actually did.
Separating typing cost from drafting is therefore an analysis on the
reconstructed text, not a protocol imposed on the person.

### 6.3 The final text has to be typed in by hand — SOLVED (KP27)

`--text-file` was fed from the person's clipboard, which is error-prone. KP27's
`--reconstruct` derives the text from the record (a commit appends, a delete
removes one character), so the natural-usage path needs no clipboard and no
prompt. **Known gap, stated:** a key forwarded to the app (`outcome:
forwarded`, e.g. Enter) is not rebuilt from its key id, so such a session
reconstructs short by those characters; the press count is reported so the gap
is visible.

### 6.4 Per-configuration comparison has no key — SOLVED for recording (KP27)

The `meta` line now records the edge-margin percent, the split flag and the
device string at the time of the session (free: the conformance checker skips
`meta`), so a round can be grouped by configuration. The *analysis* — grouping,
a confidence interval, and the DEL-per-100-characters figure — is still open
(`docs/PLAN-0.5.md` row `P05-EVAL-HARNESS`).

### What this implies for sample size

The 47 sessions averaged 22 keys each — too few to separate a 5-point change from
noise. A round that can answer the maintainer's 10 % question needs on the order
of **1,000–2,000 keystrokes per configuration**. The tool can then report the
overhead with a confidence interval rather than a single ratio.