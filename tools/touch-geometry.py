#!/usr/bin/env python3
"""touch-geometry.py — where inside each keycap the presses actually land (KP26).

WHAT THIS ANSWERS. The cost metric (KP25) says a stroke was wasted; this says
whether the finger was in the middle of the key or on the seam between two. That
distinction is the difference between "the key is too small" and "the hit area is
in the wrong place", and across many presses of one key it is a distribution: the
centroid says where the person aims, the spread says how consistently, and the
near-edge share says how often the press was one rounding error from a neighbour.

Input is the UI trace's press records — KP27's `ui: press` line, which carries
the point with the outcome; the older `ui: touch` line is still read so a
capture from before KP27 scores (contract: docs/TOUCH-GEOMETRY.md):
    {"ui":"press","page":"TEXT","key":"q","kind":"CHARACTER",
     "x":12.0,"y":40.0,"w":82,"h":121,"outcome":"engine",...}
`x`/`y` are the press point in the keycap's own pixels, `w`/`h` its size at press
time, so every position is normalised here — a density or geometry change cannot
silently move yesterday's points.

Usage:
  tools/touch-geometry.py --ui ui.trace [--page TEXT] [--min-samples 1] [--json]
  tools/touch-geometry.py --selfcheck

Exit 0 when it measured something, 2 when there were no touch records (an empty
report must not read as "every key is centred"), 3 on a malformed record set.
"""
from __future__ import annotations

import argparse
import json
import statistics
import sys
from pathlib import Path

# A press inside this fraction of the shortest half-size counts as "near the
# edge": a fingertip is ~8-10 mm, so on a 30 dp key the outermost ~10 % is where
# a neighbour's hit area is the plausible winner. PROVISIONAL, and reported
# alongside the raw numbers rather than used as a pass line.
EDGE_BAND = 0.10


def _records(path: Path) -> list[dict]:
    out = []
    for n, line in enumerate(path.read_text(encoding="utf-8", errors="replace").splitlines(), 1):
        line = line.strip()
        if not line:
            continue
        try:
            obj = json.loads(line)
        except json.JSONDecodeError as e:
            raise SystemExit(f"FAIL: {path}:{n}: {e}")
        if obj.get("ui") in ("press", "touch"):   # KP27 prefers `press`
            out.append(obj)
    return out


def summarise(records: list[dict], page: str | None = None,
              min_samples: int = 1) -> dict[str, dict]:
    """Per key: count, normalised centroid, spread, near-edge share."""
    per_key: dict[str, list[tuple[float, float]]] = {}
    for r in records:
        if page and r.get("page") != page:
            continue
        w, h = r.get("w"), r.get("h")
        if not w or not h:
            # A KP27 press without a point is a real shape: an accessibility
            # click reaches the key without a finger on it. It is skipped, not
            # failed — the older `touch` record had no such case, so a missing
            # size there is still malformed.
            if r.get("ui") == "press":
                continue
            raise SystemExit("FAIL: a touch record has no w/h; cannot normalise")
        # Reject impossible geometry rather than folding it into the average.
        x, y = float(r["x"]), float(r["y"])
        if not (-1 <= x <= w + 1 and -1 <= y <= h + 1):
            continue
        per_key.setdefault(str(r.get("key")), []).append((x / w, y / h))

    out: dict[str, dict] = {}
    for key, points in per_key.items():
        if len(points) < min_samples:
            continue
        us = [p[0] for p in points]
        vs = [p[1] for p in points]
        cu, cv = statistics.fmean(us), statistics.fmean(vs)
        near = sum(1 for u, v in points if min(u, 1 - u, v, 1 - v) < EDGE_BAND)
        out[key] = {
            "n": len(points),
            "centroid": (cu, cv),
            "spread": (statistics.pstdev(us) if len(us) > 1 else 0.0,
                       statistics.pstdev(vs) if len(vs) > 1 else 0.0),
            # How far the aim is from the key's centre, in normalised units.
            "off_centre": ((cu - 0.5) ** 2 + (cv - 0.5) ** 2) ** 0.5,
            "near_edge": near / len(points),
        }
    return out


def report(summary: dict[str, dict], total_records: int) -> int:
    if not summary:
        print("touch-geometry: no touch records (the sink was off, or the page "
              "filter matched nothing)", file=sys.stderr)
        return 2
    keys = sorted(summary, key=lambda k: -summary[k]["n"])
    print(f"{'key':10} {'n':>4}  {'centroid (u,v)':>16}  {'spread':>14}  "
          f"{'off-centre':>10}  {'near-edge':>9}")
    for k in keys:
        s = summary[k]
        u, v = s["centroid"]
        su, sv = s["spread"]
        print(f"{k:10} {s['n']:>4}  ({u:5.2f}, {v:5.2f})  "
              f"({su:5.2f}, {sv:5.2f})  {s['off_centre']:>10.2f}  "
              f"{s['near_edge']:>8.0%}")
    print(f"\n{total_records} touch record(s), {len(summary)} key(s) with a "
          f"centroid; near-edge = within {EDGE_BAND:.0%} of the nearest edge")
    if len(summary) and max(s["n"] for s in summary.values()) < 5:
        print("note: fewer than 5 presses on every key — the centroids are "
              "anecdotes, not a tendency")
    return 0


def selfcheck() -> int:
    """Known distributions: a centred key, an off-centre key, an edge-heavy key."""
    rec = lambda key, u, v: {"ui": "touch", "page": "TEXT", "key": key,
                             "kind": "CHARACTER", "x": u * 100.0, "y": v * 100.0,
                             "w": 100, "h": 100}
    # r/f: dead centre; q: low-left (the maintainer's own example); a: on the seam
    records = ([rec("r", 0.5, 0.5) for _ in range(6)]
               + [rec("q", 0.25, 0.75) for _ in range(6)]
               + [rec("a", 0.5, 0.98) for _ in range(6)])
    s = summarise(records)
    assert s["r"]["off_centre"] < 0.01, s["r"]
    assert s["q"]["centroid"] == (0.25, 0.75), s["q"]
    assert s["q"]["off_centre"] > 0.3, s["q"]   # (0.25,0.75) is 0.354 from centre
    assert s["a"]["near_edge"] == 1.0, s["a"]
    assert s["r"]["near_edge"] == 0.0, s["r"]
    # a page filter and a small-sample filter behave
    assert summarise(records, page="SYMBOLS") == {}
    assert summarise(records, min_samples=7) == {}
    # KP27's `ui: press` carries the same point/size and is read as a press
    # record; the older `ui: touch` stays readable so a pre-KP27 capture scores.
    press = {"ui": "press", "page": "TEXT", "key": "k", "kind": "CHARACTER",
             "x": 50.0, "y": 50.0, "w": 100, "h": 100, "outcome": "engine"}
    assert summarise([press])["k"]["n"] == 1, summarise([press])
    # an accessibility click writes a press with no finger position: skipped,
    # not a malformed record
    no_point = dict(press, key="m")
    no_point.pop("x"); no_point.pop("y"); no_point.pop("w"); no_point.pop("h")
    assert summarise([no_point]) == {}, summarise([no_point])
    print("selfcheck: ok (centred, off-centre, edge-heavy, page/min-sample "
          "filters, the KP27 press record)")
    return 0


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--ui", help="the ui.trace pulled from the device")
    ap.add_argument("--page", help="only this keypad page (TEXT, SYMBOLS, …)")
    ap.add_argument("--min-samples", type=int, default=1)
    ap.add_argument("--json", action="store_true")
    ap.add_argument("--selfcheck", action="store_true")
    args = ap.parse_args()

    if args.selfcheck:
        return selfcheck()
    if not args.ui:
        ap.error("--ui is required (or --selfcheck)")

    records = _records(Path(args.ui))
    summary = summarise(records, args.page, args.min_samples)
    if args.json:
        print(json.dumps({k: {**v, "centroid": list(v["centroid"]),
                              "spread": list(v["spread"])}
                          for k, v in summary.items()}, indent=2))
        return 0 if summary else 2
    return report(summary, len(records))


if __name__ == "__main__":
    sys.exit(main())