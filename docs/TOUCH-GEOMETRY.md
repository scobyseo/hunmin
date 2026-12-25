# TOUCH-GEOMETRY — where inside a keycap the presses land, and what it can be used for

Requirement: `docs/SPEC-ANDROID-KEYPAD.md#§KP26`. Related: KP25 (typing cost —
*how many* strokes were wasted), KP24 (the edge margin), KP23 (the split).

## 1. What is recorded, and why it is the point rather than the key

Every press writes one line to `ui.trace` — the point is captured on ACTION_DOWN
and written with the outcome on ACTION_UP (KP27's `ui: press`):

```json
{"t": 10, "ui": "press", "page": "TEXT", "key": "q", "kind": "CHARACTER",
 "x": 51.0, "y": 60.0, "w": 102, "h": 121,
 "outcome": "engine", "consumed": true, "commit": "", "preedit": "ㅂ"}
```

`x`/`y` are the press point in the keycap's own pixels; `w`/`h` are the keycap's
size at press time. The size goes in the record because the reader normalises
(`u = x/w`, `v = y/h`): a density change, a re-layout, or the KP24 margin
changing tomorrow must not silently move yesterday's points.

Before this, the trace had no position at all: `ui: gesture` carries `dx`/`dy`,
which is displacement *from* the down point and is 0 for a tap. A press on the
seam between two keys and a press in the middle of one were the same record.
The geometry record was a separate `ui: touch` line until KP27 folded it into the
press: one press, one line, so the cost reader and this one cannot disagree about
which presses happened. A capture from before that still reads (the older
`ui: touch` line is accepted).

### 1.1 Additive press fields and candidate UI events (#463, #367, #397)

`ui: press` also carries optional numeric touch fields, emitted only when a real
touch produced the record (an accessibility click omits them with the same
absence rule as `x`/`y`/`w`/`h`):

```json
{"t": 10, "ui": "press", "page": "TEXT", "key": "q", "kind": "CHARACTER",
 "x": 51.0, "y": 60.0, "w": 102, "h": 121,
 "dur_ms": 87, "pointers": 2, "pid": 0, "pressure": 0.750, "size": 44.50,
 "outcome": "engine", "consumed": true, "commit": "", "preedit": "ㅂ"}
```

- `dur_ms` — UP eventTime minus DOWN eventTime.
- `pointers` — the maximum number of simultaneously active pointers on the input
  view during the gesture (a second finger landing after DOWN is counted).
- `pid` — the pointer id that hit the keycap at DOWN.
- `pressure` / `size` — raw `MotionEvent` pressure and the larger of touch major/
  minor at DOWN; omitted unless `TOOL_TYPE_FINGER` with `size > 0`.
- No raw text field is added: the text stays in the existing `commit`/`preedit`
  fields and in FE25's keyed hashes.

Candidate acceptance is not a keycap press. An additive `ui: candidate` record
carries numbers/enums only — `action` (`shown`/`accepted`/`dismissed`), `rank`,
`engine_index`, `kind`, `shown_count` — and no text; `tools/input-cost.py`
reports acceptances separately and never counts them as keycap strokes. The
session meta's `settings.candidate_arm` (`on`/`off`) groups natural-session
comparisons by candidate-data arm.

The reader reports field coverage and keeps rotation/split/arm/pointer-count
groups apart:

```sh
tools/touch-geometry.py --ui ui.trace --pointer-count 2
tools/touch-geometry.py --ui ui.trace --offer-ring suggestion-ring
```

`--offer-ring` is the count-only #397 join consumer: it reads a suggestion ring
(schema-2, or legacy schema-1 at its own 512-slot file geometry), joins records
to presses by session `s` and offer time `t` (±500 ms), and reports
accepted/dismissed/retyped counts per key, cause and position — never text,
tokens or hashes. FE25 remains authoritative for promise outcomes; this page
only attributes them to key geometry.

### 1.2 Correction fields (KP28)

Once touch-position correction is active (KP28), `ui: press` carries optional
additive correction fields on a point-bearing touch press:

```json
{"ui": "press", "page": "TEXT", "key": "q", "kind": "CHARACTER",
 "x": -6.0, "y": 60.0, "w": 102, "h": 121,
 "corr_u": -0.12, "corr_v": 0.04, "static_key": "w",
 "outcome": "engine", "consumed": true, "commit": "ㅂ", "preedit": "ㅂ"}
```

- `corr_u` / `corr_v` — the normalised learned offset applied to the target
  key's hit rect (`-0.20..0.20`); omitted when no offset was applied.
- `static_key` — present only when correction changed the chosen key; it is the
  key id the static rects would have chosen, or `""` for a gap/margin point. It
  is an identifier, never typed text.
- The point can lie slightly outside the static keycap when a corrected seam
  assigned it; the reader tolerates up to 0.5 normalised past the edge and
  reports a count-only `correction` summary (applied offsets, reassignments by
  key) beside `by_key` and `field_coverage`.

The `--json` shape is an object with `by_key` (each key's centroid/spread are
JSON arrays), `field_coverage`, `by_config`, `correction` (the count-only KP28
summary: applied offsets and static-key reassignments), and `offer_ring` when
`--offer-ring` was given. Before #463 the per-key map sat at the top level;
readers that expected that shape move to `.by_key`. `tools/touch-geometry.py
--selfcheck` asserts this shape from a real schema-2 ring and a legacy 512-slot
ring, plus the correction fields.

## 2. What the numbers say

```sh
tools/touch-geometry.py --ui ui.trace [--page TEXT] [--min-samples 5]
```

```
key           n    centroid (u,v)          spread  off-centre  near-edge
q            18  ( 0.38,  0.71)  ( 0.09,  0.07)        0.23       33%
r            21  ( 0.50,  0.50)  ( 0.05,  0.04)        0.01        0%
```

- **centroid** — where the person aims at that key. The maintainer's own example
  is the hypothesis to test: `q`/`a` low-left, `r`/`f` dead centre.
- **spread** — how consistently. A wide spread on one key and narrow on its
  neighbours is a geometric problem, not a hand problem.
- **near-edge** — the share of presses within 10 % of the nearest edge: the
  presses that a neighbouring hit area could have won. This is the "ambiguous
  press between keys" count the requirement exists for.
- The tool refuses to report from zero records rather than print an empty table
  that reads as "every key is centred", and it says so when every key has fewer
  than five presses ("the centroids are anecdotes, not a tendency").

## 3. What this can support, and what was chosen

Supported by the data: per-key aim offsets, per-key consistency, how often a
press lands in the ambiguous band, and the *difference* between two devices, two
layouts or two people — each is a comparison of distributions, not a verdict.

Three designs act on that data, and they are not equivalent —

1. change key **sizes** so the ambiguous band shrinks (costs total area, and the
   keys are already below the 48 dp guidance on a phone's densest row);
2. keep the keys and shift their **hit areas** (offset or enlarge one key's
   touch rect into a neighbour's, invisible to the eye but it moves the seam);
3. learn a per-device / per-person **offset** from the recorded points.

The maintainer's direction (2026-12-25, verbatim: "3을 거쳐서 2로 가려는 거야.")
chose **3 then 2**: learn the local per-key offset, then use it for invisible
hit-area adjustment; key sizes stay unchanged. The requirement is
`docs/SPEC-ANDROID-KEYPAD.md#§KP28` and the mechanism is
`docs/DESIGN-ANDROID-KEYPAD.md#§18`. The evidence both steps need is still this
page's distributions plus KP25's cost numbers before and after: the [device]
before/after capture and rollback comparison remain the open verification lanes.
`docs/PLAN-0.5.md` row `P05-KEY-GEOM` records the intake and ruling.

## 4. The measurement protocol

1. Collect: `tools/e3-trace.sh start <case>` … type … `tools/e3-trace.sh stop`.
2. Pull **both** files: `tools/e3-trace.sh pull <case>`, or
   `adb shell run-as org.hunmin.ime cat files/ui.trace > /tmp/x.ui.trace`.
3. Summarise: `tools/touch-geometry.py --ui /tmp/x.ui.trace --page TEXT`.
4. Score the same session's cost: `tools/input-cost.py --trace … --ui … --text …`
   (`docs/INPUT-COST.md`) — the two pages answer different questions about one
   recording and are meant to be read together: *how many* strokes were wasted,
   and *where* the wasted ones landed.

A single session of a few dozen words is enough for a centroid to be a tendency
rather than an anecdote; one word is not.

## 5. Prior art, retrieved 2026-12-01

**Grade: `readable-prior-art`, metadata only.** Each entry below was retrieved by
title/author/venue/DOI from the Crossref API or the Google Patents API on
2026-12-01; **the full texts were not read**, so each line states what the *title
and venue* establish, not what the paper concludes. The maintainer's question was
whether the feature exists elsewhere ("일부 키보드 앱들이 이런 보정 기능을 제공하고
있는 걸로 알고 있는데, 한번 확인해 봐. 논문 같은 게 있을 수도 있어") — the answer
is yes on the research side, and the product side is recorded as unverified
rather than assumed.

### 5.1 The idea has three separate research lineages

| source | what it establishes | why it matters here |
|---|---|---|
| **Holz & Baudisch, CHI '10** — *The generalized perceived input point model and how to double touch accuracy by extracting fingerprints*, `10.1145/1753326.1753413` | the point the user *intends* differs from the point the device *reports*, as a distribution, and correcting for it can double accuracy | this is the justification for logging the point at all: the seam press is a measured offset, not a careless finger |
| **Himberg & Häkkilä, MobileHCI '03** — *On-line personalization of a touch screen based keyboard*, `10.1145/604045.604061` | a touch keyboard that **adapts its key geometry online per user** | the maintainer's "사용자에 대한 학습을 통해 offset을 부여하는 방식" is a 2003 result, not a new idea — which is good: it means the design space is charted |
| **Bi & Zhai, UIST '16** — *Predicting Finger-Touch Accuracy Based on the Dual Gaussian Distribution Model*, `10.1145/2984511.2984546` | a touch is a **centroid plus a spread** (two Gaussians: the finger's, the motor system's) | exactly the two numbers `tools/touch-geometry.py` reports; it gives the analysis a model instead of an ad-hoc average |
| **Bi & Zhai, UIST '13** — *Bayesian touch: a statistical criterion of target selection with finger touch*, `10.1145/2501988.2502058` | choosing the target by touch distribution rather than by which rectangle contains the point | the principled version of "adjust the recognised area": the boundary moves to where the distributions cross |
| **Tani & Yamada, TAAI '13 / ROMAN '15** — *Tap model to improve input accuracy of touch panels* (+ *…that considers key arrangement*) | per-key tap models — including key arrangement — to correct input | per-key offsets are established practice in the literature, and the 2015 title names the neighbour-context dependency |
| **Lertvittayakumjorn & Cai, UIST '24** — *Can Capacitive Touch Images Enhance Mobile Keyboard Decoding?*, `10.1145/3654777.3676420` | the shape of the touch contact (not just its centre) is usable signal for keyboard decoding | the next step after centroids: our `ui: touch` record carries the centre only, and this paper is the reason to say so explicitly |
| **Yang, Grossman & Irani, CHI '11** — *TouchCuts and TouchZoom*, `10.1145/1978942.1979319` | techniques that **enlarge or offset** touch targets to make selection easier | the "키는 그대로 두고 인식 영역을 조정" option, in the literature |
| **Kang & Tjolleng, Applied Sciences 2023** — *Investigation into Touch Performance on a QWERTY Soft Keyboard on a Smartphone: Touch Time, Accuracy*, `10.3390/app13116825` | measured touch time and accuracy on a QWERTY soft keyboard | gives the measurement vocabulary (accuracy/time) for comparing a corrected keypad against a plain one |

### 5.2 The mechanism is patented, which is evidence the products have it

| patent | title |
|---|---|
| `US10156981B2` | *User-centric soft keyboard predictive technologies* |
| `KR102079985B1` | *Method And Device For Processing Touch Input* |
| `CN119806376A` | *A touch accuracy optimization method integrating user feature modeling* |
| `CN122816525A` | *Virtual keyboard touch recognition methods, devices, equipment, storage media* |

Grades: the patents are `readable-prior-art` for the *claim*, not for a product
shipping it. Whether a named commercial keyboard exposes a **user-facing**
per-key offset calibration was **not verifiable here**: the vendor documentation
fetched earlier in this lane returned 200-without-the-topic (Google), 429 (Apple)
and 404 (Samsung), and no product page naming such a setting was retrieved. That
stays `unverifiable-here` until someone retrieves one; the research and patent
lines above are what the design does *not* have to invent.

### 5.3 What this means for the plan (not a ruling)

All three candidate fixes in §3 — sizes, hit areas, learned offsets — have prior
art, and the literature says the *learned* form is the oldest (2003) and the
*touch-distribution* form is the most principled (Bayesian touch). Nothing here
selects one; that remains the ruling recorded in
`docs/PLAN-0.5.md` row `P05-KEY-GEOM`.
