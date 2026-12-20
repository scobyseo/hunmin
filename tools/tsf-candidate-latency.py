#!/usr/bin/env python3
# SPDX-License-Identifier: LGPL-2.1-or-later
"""Count-only parser for the TSF FE24 candidate latency log.

Design: docs/DESIGN-TSF-CANDIDATE.md §7.3. The log is written only when the
HUNMIN_SUGGESTION_RECORD build/runtime opt-in is on and
HUNMIN_TSF_CANDIDATE_LAT=1. Each line has the strict ASCII form

  t_us=<u64> total_us=<u64> handler_us=<u64> drain_us=<u64>
  refresh_us=<u64> record_us=<u64> mode=<native|interim> shown=<0|1>
  reason=<id>

with total_us = handler_us + drain_us. The file stops at 1 MiB with one
`cap=1` marker. Nothing else in the file is accepted; malformed lines are
ignored and counted. This tool prints counts and p50/p90/p95 only, never raw
lines (no words, hashes, session ids or key ids).

Usage:
  tools/tsf-candidate-latency.py --log <tsf-candidate-lat.log> [--json]
  tools/tsf-candidate-latency.py --selfcheck
"""
from __future__ import annotations

import argparse
import json
import pathlib
import re
import sys

TOOL_VERSION = "1"
LINE_RE = re.compile(
    r"^t_us=(\d+) total_us=(\d+) handler_us=(\d+) drain_us=(\d+) "
    r"refresh_us=(\d+) record_us=(\d+) mode=(native|interim) "
    r"shown=([01]) reason=(\d+)$"
)
METRICS = ("total_us", "handler_us", "drain_us", "refresh_us", "record_us")


def _quantiles(values):
    if not values:
        return {"count": 0}
    xs = sorted(values)

    def q(p):
        idx = min(len(xs) - 1, max(0, int(round((len(xs) - 1) * p))))
        return xs[idx]

    return {
        "count": len(xs),
        "min": xs[0],
        "p50": q(0.50),
        "p90": q(0.90),
        "p95": q(0.95),
        "max": xs[-1],
    }


def _empty_group():
    return {
        "handled": 0,
        "shown": 0,
        "not_shown": 0,
        "attributed": {
            "shown": {"handled": 0, **{m: [] for m in METRICS}},
            "not_shown": {"handled": 0, **{m: [] for m in METRICS}},
        },
        "reasons": {},
    }


def _finish(group):
    out = {
        "handled": group["handled"],
        "shown": group["shown"],
        "not_shown": group["not_shown"],
        "reasons": dict(sorted(group["reasons"].items())),
        "attributed": {},
    }
    for label in ("shown", "not_shown"):
        src = group["attributed"][label]
        out["attributed"][label] = {
            "handled": src["handled"],
            **{m: _quantiles(src[m]) for m in METRICS},
        }
    return out


def parse_log_text(text: str):
    """Parse strict lines; ignore junk and count it. Never returns raw lines."""
    modes = {"native": _empty_group(), "interim": _empty_group()}
    ignored = 0
    capped = False
    for raw in text.splitlines():
        line = raw.rstrip("\r")
        if not line:
            continue
        if line == "cap=1":
            capped = True
            continue
        m = LINE_RE.match(line)
        if not m:
            ignored += 1
            continue
        vals = [int(m.group(i)) for i in range(1, 7)]
        t_us, total_us, handler_us, drain_us, refresh_us, record_us = vals
        mode = m.group(7)
        shown = int(m.group(8))
        reason = int(m.group(9))
        if total_us != handler_us + drain_us:
            ignored += 1
            continue
        g = modes[mode]
        if shown:
            g["shown"] += 1
            label = "shown"
        else:
            g["not_shown"] += 1
            label = "not_shown"
        g["handled"] += 1
        g["reasons"][reason] = g["reasons"].get(reason, 0) + 1
        bucket = g["attributed"][label]
        bucket["handled"] += 1
        for name, value in zip(
            ("total_us", "handler_us", "drain_us", "refresh_us", "record_us"),
            (total_us, handler_us, drain_us, refresh_us, record_us),
        ):
            bucket[name].append(value)
    return {
        "tool_version": TOOL_VERSION,
        "source": "tools/tsf-candidate-latency.py",
        "handled": sum(g["handled"] for g in modes.values()),
        "ignored_lines": ignored,
        "capped": capped,
        "modes": {name: _finish(g) for name, g in modes.items()},
    }


def analyze_path(path: str):
    text = pathlib.Path(path).read_text(encoding="ascii", errors="replace")
    return parse_log_text(text)


def selfcheck():
    lines = [
        "t_us=100 total_us=30 handler_us=10 drain_us=20 refresh_us=5 record_us=6 mode=native shown=1 reason=0",
        "t_us=200 total_us=40 handler_us=40 drain_us=0 refresh_us=7 record_us=0 mode=native shown=0 reason=2",
        "t_us=300 total_us=25 handler_us=5 drain_us=20 refresh_us=3 record_us=4 mode=interim shown=1 reason=0",
        "t_us=310 total_us=35 handler_us=15 drain_us=20 refresh_us=4 record_us=5 mode=interim shown=1 reason=0",
        "t_us=320 total_us=45 handler_us=25 drain_us=20 refresh_us=5 record_us=6 mode=interim shown=1 reason=1",
        "t_us=330 total_us=15 handler_us=15 drain_us=0 refresh_us=0 record_us=0 mode=interim shown=0 reason=2",
        "garbage line that must be ignored",
        "t_us=400 total_us=99 handler_us=1 drain_us=1 refresh_us=0 record_us=0 mode=native shown=1 reason=0",
        "cap=1",
    ]
    report = parse_log_text("\n".join(lines) + "\n")
    problems = []
    if report["handled"] != 6:
        problems.append("handled count")
    if report["ignored_lines"] != 2:
        problems.append("ignored count")
    if not report["capped"]:
        problems.append("cap marker")
    if report["modes"]["native"]["handled"] != 2:
        problems.append("native handled")
    if report["modes"]["interim"]["handled"] != 4:
        problems.append("interim handled")
    if report["modes"]["interim"]["shown"] != 3 or report["modes"]["interim"]["not_shown"] != 1:
        problems.append("interim shown/not_shown counts")
    if report["modes"]["interim"]["reasons"] != {0: 2, 1: 1, 2: 1}:
        problems.append("interim reasons")
    nat = report["modes"]["native"]["attributed"]
    if nat["shown"]["handled"] != 1 or nat["not_shown"]["handled"] != 1:
        problems.append("native shown/not_shown denominators")
    imp = report["modes"]["interim"]["attributed"]["shown"]
    if imp["handled"] != 3:
        problems.append("interim shown denominator")
    if (imp["total_us"]["p50"], imp["total_us"]["p90"], imp["total_us"]["p95"]) != (35, 45, 45):
        problems.append("interim total quantiles")
    if (imp["refresh_us"]["p50"], imp["refresh_us"]["p90"], imp["refresh_us"]["p95"]) != (4, 5, 5):
        problems.append("interim refresh quantiles")
    if report["modes"]["interim"]["attributed"]["not_shown"]["drain_us"]["p50"] != 0:
        problems.append("interim not_shown drain")
    if parse_log_text("")["handled"] != 0:
        problems.append("empty log")
    out = json.dumps(report, sort_keys=True)
    for forbidden in ("garbage", "t_us=100", "mode=native"):
        if forbidden in out:
            problems.append("raw line leaked")
    if problems:
        for p in problems:
            print("FAIL:", p, file=sys.stderr)
        return 1
    print("tsf-candidate-latency selfcheck ok: strict parse, quantiles, modes, shown split, reasons, cap, no raw lines")
    return 0


def main(argv=None):
    ap = argparse.ArgumentParser()
    ap.add_argument("--log")
    ap.add_argument("--json", action="store_true")
    ap.add_argument("--selfcheck", action="store_true")
    args = ap.parse_args(argv)
    if args.selfcheck:
        return selfcheck()
    if not args.log:
        ap.error("--log is required unless --selfcheck")
    if not pathlib.Path(args.log).is_file():
        print(f"FAIL: log not found: {args.log}", file=sys.stderr)
        return 2
    report = analyze_path(args.log)
    if args.json:
        print(json.dumps(report, indent=2, sort_keys=True))
    else:
        print(
            f"handled={report['handled']} ignored={report['ignored_lines']} "
            f"capped={int(report['capped'])}"
        )
        for mode in ("native", "interim"):
            g = report["modes"][mode]
            print(
                f"{mode}: handled={g['handled']} shown={g['shown']} "
                f"not_shown={g['not_shown']} reasons={g['reasons']}"
            )
            for label in ("shown", "not_shown"):
                a = g["attributed"][label]
                if not a["handled"]:
                    continue
                t = a["total_us"]
                h = a["handler_us"]
                d = a["drain_us"]
                r = a["refresh_us"]
                w = a["record_us"]
                print(
                    f"  {label}: n={a['handled']} "
                    f"total p50/p90/p95={t['p50']}/{t['p90']}/{t['p95']} "
                    f"handler p50/p90/p95={h['p50']}/{h['p90']}/{h['p95']} "
                    f"drain p50/p90/p95={d['p50']}/{d['p90']}/{d['p95']} "
                    f"refresh p50/p90/p95={r['p50']}/{r['p90']}/{r['p95']} "
                    f"record p50/p90/p95={w['p50']}/{w['p90']}/{w['p95']}"
                )
    return 0


if __name__ == "__main__":
    sys.exit(main())
