# Implementation report — issue #462 Linux FE24/FE25 candidate surfaces

Status: **FE24/FE25 on fcitx5 and IBus implemented (merged #476) and the
remaining real-stack Linux measurement recorded 2026-12-24.** This document is
the measurement and follow-up record for #462; the design is
`docs/DESIGN-LINUX-CANDIDATE.md`, the shared engine artifact is
`docs/IMPLEMENTATION-456.md`, and the record contract is
`docs/DESIGN-SUGGESTION-RECORD.md`. No requirement text or ruling is changed
here.

## Live-stack measurement (2026-12-24, #462 verification)

### Method and provenance

- **Host:** `scoby-Swift-SFE16-43`, Linux 7.0.0-48-generic x86_64 (glibc 2.43),
  AMD Ryzen 7 7840U. Frontend versions: fcitx5 5.1.19 and IBus 1.5.34-rc2.
- **Build:** clean source `e163190b2d8cbc9ae1bc30c8dd10741bfb8f2ea3`, configured
  with `cmake -S . -B build-462 -G Ninja -DHUNMIN_SUGGESTION_RECORD=ON`.
  Layout: `sin3-p2-basic`. Data: the committed 14-file, 26,215,503-byte
  candidate artifact under `libhunmin/data/candidate/` (per-file hashes are
  recorded in the result `meta.json`), **never the synthetic fixture**. Model
  version: `candidate/1`.
- **Isolation:** `tools/linux-candidate-live.py --build-dir build-462 --out
  <dir>` starts a private Xvfb display and a private D-Bus session; it touches
  no desktop bus, daemon, or settings. fcitx5 runs with the freshly built addon
  and classicui enabled; IBus runs `ibus-daemon -x` with the freshly built
  engine and its panel disabled (`-p disable`). The real clients are
  `tests/e2e/xim-harness` (fcitx5) and `tests/e2e/gtk-harness.py` (IBus), driven
  by XTEST through `tests/e2e/xtest-type.py`.
- **Recording mode:** `HUNMIN_SUGGESTION_ENABLED=1` keeps the shared FE25 writer
  on, and `HUNMIN_SUGGESTION_INGEST=0` selects the `unbound-capture`
  evaluation arm defined in `docs/DESIGN-SUGGESTION-RECORD.md` § EVAL-ARMS:
  the engine sink stays unbound, so the ring retains the whole 280-record slice
  instead of #468 production ingest consuming/zeroing it. The default
  (unset/non-zero) keeps production ingest bound.
- **Workload:** a fixed synthetic sequence of layout prefixes and candidate
  actions: 48 action rounds over four prefixes, 176 injected keys, with accept
  rank 0/1, Escape dismiss, and one-key retype actions, separated by space
  boundaries. Because every composing key refreshes the candidate list, the
  sequence yields 280 valid ring records = 140 shown rounds (2 candidates
  each). It is a real-daemon/real-addon/real-artifact latency and wiring
  measurement, **not** a maintainer natural-use session, not a prompt sheet, and
  not a typing-quality evaluation.
- **Report:** `PYTHONUTF8=1 python3 tools/suggestion-record.py --ring
  <state>/hunmin/suggestion-ring --run-meta <run-meta.json> --out <dir> --json`.
  `run-meta.json` records `ingest_binding: unbound`, `provider: absent`,
  layout `sin3-p2-basic`, surface `physical`, and the trial option values; the
  reader's report contains counts, latency quantiles and hashes only, never
  typed or candidate text. The output directory is supplied with `--out`; the
  tool writes `meta.json` beside per-frontend `report.json`/`meta.json`.

### Results (same workload on both frontends)

Both frontends produced the same counts and the same clean coverage; only
latency differed slightly.

| row | fcitx5 | IBus |
|---|---:|---:|
| valid ring records | 280 | 280 |
| shown rounds | 140 | 140 |
| selected / kept | 36 / 36 | 36 / 36 |
| dismissed | 12 | 12 |
| retyped | 92 | 92 |
| pending / unknown / mode-switched | 0 / 0 / 0 | 0 / 0 / 0 |
| candidates shown / selected / not-chosen | 280 / 36 / 36 | 280 / 36 / 36 |
| accepted share (selected / shown) | 36/140 = 0.2571 | 36/140 = 0.2571 |
| accepted precision (kept / selected) | 36/36 = 1.0 | 36/36 = 1.0 |
| false offers (dismissed + retyped / shown) | 104/140 = 0.7429 | 104/140 = 0.7429 |
| `lat` µs count / min / p50 / p90 / p99 / max | 280 / 110 / 216 / 396 / 579 / 656 | 280 / 111 / 219 / 397 / 735 / 748 |
| `by_layout` | `sin3-p2-basic`: 280 | `sin3-p2-basic`: 280 |
| `by_version` | `candidate/1`: 280 | `candidate/1`: 280 |
| `by_kind` | completion 268, typo 12 | completion 268, typo 12 |
| dropped overflow/expired/encode/corrupt | 0/0/0/0 | 0/0/0/0 |
| torn / stale ignored | 0 / 0 | 0 / 0 |
| `ingest_binding` / `ingest_controlled` / `identity_ambiguous` | unbound / true / false | unbound / true / false |

The `lat` field is the FE25 refresh window (from immediately before
`candidate_refresh` through the shown-list accessor reads); UI rendering,
writer I/O and XTEST injection delay are outside it. The accepted share and
precision are synthetic-workload consequences (every selection in the sequence
was deliberately accepted; most intermediate keystroke rounds are superseded by
the next key), not a natural-use acceptance claim. The maintainer's natural-use
`[person]` session remains separate.

### Findings and small fixes made for the measurement

- **Unbound capture mode for the evaluation arm.**
  `frontends/common/suggestion/suggestion_hook.c` now recognises
  `HUNMIN_SUGGESTION_INGEST=0` and leaves the engine sink unbound (no
  ingest/state/provider update), while the writer stays enabled and the ring
  retains every finalized round. Unset/non-zero keeps the production binding.
  `suggestion-hook-test` covers the mode: writer ON, no engine handle, no
  state snapshot, trigger/timer no-op, ring retained.
- **fcitx5 per-profile layout in FE25 records.** The live run exposed that the
  fcitx5 candidate frontend was given the global `HangulLayout` fallback
  (`sin3-p2`) instead of the active per-profile item `Layout`
  (`sin3-p2-basic`) when recording `lay` and preparing layouts.
  `HunminState::applyCandidateConfig()` now prefers `layout_` (the layer's
  actual layout) over the global fallback; `frontends/fcitx5/test/testhunminui.cpp`
  pins the distinction by setting the profile layout to `sin3-p2-basic` while
  leaving `HangulLayout=sin3-p2` and asserting the recorded `lay`. After the fix
  both frontends report `by_layout.sin3-p2-basic = 280`.

### Verification run for this record

- `ctest --test-dir build-462 -j16 --output-on-failure -R
  '^(engine-d2-ui|engine-d2-ibus-ui|candidate-frontend|suggestion-.*|engine-candidate-model)$'`
  — 10/10 passed.
- `ctest --test-dir build-462 -j2 --output-on-failure -R
  '^(engine-d3-candidate|engine-d3-ibus-candidate)$'` — 2/2 passed
  (real fcitx5/IBus stacks with the F9 candidate window lane).
- `pyright tools/linux-candidate-live.py` — 0 errors; the full `docs-lint` /
  `req-map` gates are run at the documentation commit.
- Tool output: `meta.json` and each frontend's `report.json`/`meta.json` were
  written outside the repository (`tools/linux-candidate-live.py` writes only
  to its `--out` directory); the files contain no typed or candidate text.
