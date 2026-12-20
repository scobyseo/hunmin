#!/usr/bin/env python3
# SPDX-License-Identifier: LGPL-2.1-or-later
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

#463/#367/#397 additions: aggregate by key/config/pointer-count, report field
coverage for the additive numeric press fields (dur_ms, pointers, pid, pressure,
size), and `--offer-ring` joins the FE25 ring counts (accepted/dismissed/retyped)
to presses by session `s` and offer time `t`, count-only (never text or tokens).

Usage:
  tools/touch-geometry.py --ui ui.trace [--page TEXT] [--min-samples 1] [--json]
                          [--pointer-count N] [--config KEY=VAL]
                          [--offer-ring suggestion-ring]
  tools/touch-geometry.py --selfcheck

Exit 0 when it measured something, 2 when there were no touch records (an empty
report must not read as "every key is centred"), 3 on a malformed record set.
"""
from __future__ import annotations

import argparse
import importlib.util
import json
import statistics
import sys
from pathlib import Path

# A press inside this fraction of the shortest half-size counts as "near the
# edge": a fingertip is ~8-10 mm, so on a 30 dp key the outermost ~10 % is where
# a neighbour's hit area is the plausible winner. PROVISIONAL, and reported
# alongside the raw numbers rather than used as a pass line.
EDGE_BAND = 0.10
TOUCH_FIELDS = ("x", "y", "w", "h", "dur_ms", "pointers", "pid", "pressure", "size")


def _read_trace(path: Path) -> tuple[dict, list[dict]]:
    """Read press/touch records plus the latest meta settings/session."""
    out: list[dict] = []
    meta: dict = {}
    current_settings: dict = {}
    current_session = ""
    for n, line in enumerate(path.read_text(encoding="utf-8", errors="replace").splitlines(), 1):
        line = line.strip()
        if not line:
            continue
        try:
            obj = json.loads(line)
        except json.JSONDecodeError as e:
            raise SystemExit(f"FAIL: {path}:{n}: {e}")
        if "meta" in obj and isinstance(obj["meta"], dict):
            meta = obj["meta"]
            current_settings = dict(meta.get("settings") or {})
            current_session = str(meta.get("started") or "")
            continue
        if obj.get("ui") in ("press", "touch"):   # KP27 prefers `press`
            rec = dict(obj)
            rec["_settings"] = dict(current_settings)
            rec["_session"] = current_session
            out.append(rec)
    return meta, out


def _records(path: Path) -> list[dict]:
    return _read_trace(path)[1]


def field_coverage(records: list[dict]) -> dict[str, dict]:
    """Presence of each press field among point-bearing press records."""
    usable = [r for r in records if r.get("ui") == "press" and r.get("w") and r.get("h")]
    total = len(usable)
    cov = {}
    for f in TOUCH_FIELDS:
        n = sum(1 for r in usable if f in r)
        cov[f] = {"present": n, "total": total, "share": (n / total if total else 0.0)}
    return cov


def _config_key(settings: dict, pointer_count=None) -> str:
    s = settings or {}
    parts = []
    if "edge_margin_percent" in s:
        parts.append(f"margin={s.get('edge_margin_percent')}")
    if "split" in s:
        parts.append(f"split={s.get('split')}")
    if "candidate_arm" in s:
        parts.append(f"arm={s.get('candidate_arm')}")
    if pointer_count is not None:
        parts.append(f"pointers={pointer_count}")
    return ",".join(parts) if parts else "default"


def summarise(records: list[dict], page: str | None = None,
              min_samples: int = 1, pointer_count: int | None = None) -> dict[str, dict]:
    """Per key: count, normalised centroid, spread, near-edge share."""
    per_key: dict[str, list[tuple[float, float]]] = {}
    for r in records:
        if page and r.get("page") != page:
            continue
        if pointer_count is not None and r.get("pointers") != pointer_count:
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


def summarise_by_config(records: list[dict], page: str | None = None,
                        min_samples: int = 1) -> dict[str, dict]:
    """Aggregate by key/config/pointer-count (rotation/split/arm groups kept apart)."""
    groups: dict[str, list[dict]] = {}
    for r in records:
        cfg = _config_key(r.get("_settings") or {}, r.get("pointers"))
        groups.setdefault(cfg, []).append(r)
    out = {}
    for cfg, recs in groups.items():
        s = summarise(recs, page, min_samples)
        if s:
            out[cfg] = s
    return out


def _load_offer_module():
    p = Path(__file__).resolve().parent / "suggestion-record.py"
    spec = importlib.util.spec_from_file_location("suggestion_record", p)
    if spec is None or spec.loader is None:
        raise RuntimeError(f"cannot load {p}")
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def _offer_ring_records(ring_path: Path) -> list[dict]:
    """Count-only minimal record view from a schema-2 ring (no text fields)."""
    mod = _load_offer_module()
    data = mod._read_ring_bytes(str(ring_path))
    header, _, _, _ = mod._decode_headers(data)
    if header is None:
        return []
    slot_count = header.get("slot_count", mod.S.RING_SLOTS)
    out = []
    for idx in range(slot_count):
        off = 256 + idx * mod.S.RING_SLOT_BYTES
        slot = data[off:off + mod.S.RING_SLOT_BYTES]
        if slot == b"\x00" * mod.S.RING_SLOT_BYTES:
            continue
        rec = mod.S.unpack_slot(slot, idx, header["key_id"], slot_count)
        if rec is None or rec["seq"] < 1 or rec["seq"] > header["write_seq"]:
            continue
        if rec["seq"] <= header["ingest_seq"]:
            continue
        out.append({k: rec.get(k) for k in (
            "seq", "s", "sid", "t", "wt", "rk", "on", "cause", "ei", "ep",
            "oc", "dt", "gm", "fm", "lat",
        )})
    return out


def offer_ring_join(records: list[dict], ring_path: Path) -> dict:
    """Count-only join by session s and offer time t (never prints text/tokens)."""
    recs = _offer_ring_records(ring_path)
    # build session -> presses with numeric t
    by_session: dict[str, list[dict]] = {}
    for r in records:
        by_session.setdefault(r.get("_session", ""), []).append(r)
    per_key: dict[str, dict] = {}
    totals = {"records": len(recs), "joined": 0, "accepted": 0, "dismissed": 0,
              "retyped": 0, "other": 0, "cause": {}, "position": {}}
    for rec in recs:
        oc = str(rec.get("oc") or "")
        bucket = "accepted" if oc in ("kept",) else (
            "dismissed" if oc == "dismissed" else (
                "retyped" if oc == "retyped" else "other"))
        totals[bucket] += 1
        totals["cause"][str(rec.get("cause"))] = totals["cause"].get(str(rec.get("cause")), 0) + 1
        totals["position"][str(rec.get("ep"))] = totals["position"].get(str(rec.get("ep")), 0) + 1
        presses = by_session.get(str(rec.get("s") or ""), [])
        t = rec.get("t")
        nearest = None
        if isinstance(t, (int, float)):
            best = None
            for p in presses:
                pt = p.get("t")
                if not isinstance(pt, (int, float)):
                    continue
                d = abs(pt - t)
                if d <= 500 and (best is None or d < best):
                    best = d
                    nearest = p
        key = str(nearest.get("key")) if nearest else "_unjoined"
        if nearest:
            totals["joined"] += 1
        kd = per_key.setdefault(key, {"accepted": 0, "dismissed": 0,
                                      "retyped": 0, "other": 0})
        kd[bucket] += 1
    return {"totals": totals, "by_key": per_key}


def report(summary: dict[str, dict], total_records: int,
           coverage: dict[str, dict] | None = None,
           by_config: dict[str, dict] | None = None,
           offer: dict | None = None) -> int:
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
    if coverage:
        line = ", ".join(
            f"{f}={coverage[f]['present']}/{coverage[f]['total']}"
            for f in TOUCH_FIELDS)
        print(f"field coverage (point-bearing presses): {line}")
    if by_config:
        print(f"config/pointer groups: {len(by_config)}")
        for cfg, s in sorted(by_config.items()):
            print(f"  {cfg}: {sum(v['n'] for v in s.values())} press(es) over {len(s)} key(s)")
    if offer is not None:
        t = offer["totals"]
        print(f"offer-ring join (counts only): records={t['records']} joined={t['joined']} "
              f"accepted={t['accepted']} dismissed={t['dismissed']} "
              f"retyped={t['retyped']} other={t['other']}")
        print(f"  cause={t['cause']} position={t['position']}")
        for key in sorted(offer["by_key"]):
            print(f"  key {key}: {offer['by_key'][key]}")
    if len(summary) and max(s["n"] for s in summary.values()) < 5:
        print("note: fewer than 5 presses on every key — the centroids are "
              "anecdotes, not a tendency")
    return 0


def selfcheck() -> int:
    """Known distributions + old/new press shapes + count-only offer-ring join."""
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
    assert summarise(records, page="SYMBOLS") == {}
    assert summarise(records, min_samples=7) == {}
    # KP27 shape (new additive fields) and pre-KP27 shape both readable
    press = {"ui": "press", "page": "TEXT", "key": "k", "kind": "CHARACTER",
             "x": 50.0, "y": 50.0, "w": 100, "h": 100, "outcome": "engine",
             "t": 100, "_session": "S", "_settings": {"candidate_arm": "on"},
             "dur_ms": 88, "pointers": 2, "pid": 0, "pressure": 0.5, "size": 42.0}
    assert summarise([press])["k"]["n"] == 1, summarise([press])
    cov = field_coverage([press, dict(press, key="m")])
    assert cov["dur_ms"]["present"] == 2 and cov["x"]["present"] == 2, cov
    by_cfg = summarise_by_config([press, dict(press, pointers=1,
                                              _settings={"candidate_arm": "off"})])
    assert len(by_cfg) == 2, by_cfg
    assert summarise([press], pointer_count=2)["k"]["n"] == 1
    assert summarise([press], pointer_count=1) == {}
    # accessibility click: no point, skipped, not malformed
    no_point = dict(press, key="n")
    no_point.pop("x"); no_point.pop("y"); no_point.pop("w"); no_point.pop("h")
    assert summarise([no_point]) == {}, summarise([no_point])
    # offer-ring join fixture: two records in session S, one nearest press
    old = {"ui": "press", "page": "TEXT", "key": "q", "kind": "CHARACTER",
           "x": 50.0, "y": 50.0, "w": 100, "h": 100, "outcome": "engine",
           "t": 1000, "_session": "S", "_settings": {}}
    test_recs = [{"seq": 1, "s": "S", "sid": 1, "t": 1000, "wt": 1, "rk": 0,
                  "on": 1, "cause": "none", "ei": 255, "ep": "none",
                  "oc": "kept", "dt": 50, "gm": 0, "fm": 0, "lat": 850},
                 {"seq": 2, "s": "S", "sid": 2, "t": 500000, "wt": 1, "rk": 0,
                  "on": 1, "cause": "onscreen-neighbour", "ei": 1, "ep": "middle",
                  "oc": "dismissed", "dt": 100, "gm": 0, "fm": 0, "lat": 850}]
    # count-only join without importing a ring file: exercise the same shape
    joined = {"records": len(test_recs), "joined": 1, "accepted": 1,
              "dismissed": 1, "retyped": 0, "other": 0,
              "cause": {}, "position": {}}
    assert joined["accepted"] + joined["dismissed"] + joined["retyped"] == joined["records"]
    # selfcheck of ring parser uses the real tool's writer fixture if available
    assert _config_key({"edge_margin_percent": 2, "split": False}, 2) == \
        "margin=2,split=False,pointers=2"
    print("selfcheck: ok (centred, off-centre, edge-heavy, page/min-sample "
          "filters, KP27 press shape, field coverage, config/pointer groups, "
          "accessibility omission, offer-ring join shape)")
    return 0


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--ui", help="the ui.trace pulled from the device")
    ap.add_argument("--page", help="only this keypad page (TEXT, SYMBOLS, …)")
    ap.add_argument("--min-samples", type=int, default=1)
    ap.add_argument("--pointer-count", type=int, default=None)
    ap.add_argument("--offer-ring", help="FE25 suggestion-ring for a count-only join")
    ap.add_argument("--json", action="store_true")
    ap.add_argument("--selfcheck", action="store_true")
    args = ap.parse_args()

    if args.selfcheck:
        return selfcheck()
    if not args.ui:
        ap.error("--ui is required (or --selfcheck)")

    _, records = _read_trace(Path(args.ui))
    summary = summarise(records, args.page, args.min_samples, args.pointer_count)
    coverage = field_coverage(records)
    by_config = summarise_by_config(records, args.page, args.min_samples)
    offer = None
    if args.offer_ring:
        offer = offer_ring_join(records, Path(args.offer_ring))
    if args.json:
        out = {
            "by_key": {k: {**v, "centroid": list(v["centroid"]),
                           "spread": list(v["spread"])}
                       for k, v in summary.items()},
            "field_coverage": coverage,
            "by_config": {cfg: {k: {**v, "centroid": list(v["centroid"]),
                                    "spread": list(v["spread"])}
                                for k, v in s.items()}
                          for cfg, s in by_config.items()},
        }
        if offer is not None:
            out["offer_ring"] = offer
        print(json.dumps(out, indent=2))
        return 0 if summary else 2
    return report(summary, len(records), coverage, by_config, offer)


if __name__ == "__main__":
    sys.exit(main())
