#!/usr/bin/env python3
# SPDX-License-Identifier: LGPL-2.1-or-later
"""One evaluation, four frontends: the same session read four ways.

Issue #374's goal is not "four logs in the same format" -- it is that ONE
evaluation can compare them. That holds only if (a) every producer writes the
fields the contract names, (b) the reader derives every count from the contract
and not from one frontend's habits, and (c) the writer and the contract say the
same thing.

This test asserts all three against `tests/trace/fixtures/*.jsonl`: the same
short session (안 typed, delivered, then a word the engine judged Latin),
written in each platform's shape. See the README there for where each shape
came from and which field each producer does not write yet.

    tools/trace-fixtures-check.py            # all checks, human-readable
"""
import json
import pathlib
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools"))
import trace_schema as schema  # noqa: E402

FIXTURES = ROOT / "tests" / "trace" / "fixtures"
PLATFORMS = ("ibus", "fcitx5", "tsf", "android")

# What each producer writes TODAY (measured 2026-12-05). This table is a
# statement of capability, not a target: the point of asserting it is that a
# producer can neither gain nor lose a field without this table moving in the
# same change. Android's row was empty until step 4 of #374 gave its recorder
# `judged`/`mode`/`t`.
PRESENCE = {
    "ibus": {"mode", "judged", "t"},
    "fcitx5": {"mode", "judged", "t"},
    "tsf": {"mode", "judged", "t"},
    "android": {"mode", "judged", "t"},
}

# The session the fixtures carry: 안 from three keys, the boundary space that
# delivers it, and one word the engine judged Latin.
EXPECTED_MODES = ("hangul", "hangul", "hangul", "hangul", "latin")
EXPECTED_JUDGED = ("latin",)


def load(name):
    lines = (FIXTURES / f"{name}.jsonl").read_text(encoding="utf-8").splitlines()
    return [json.loads(line) for line in lines if line.strip()]


def main():
    problems = []

    def fail(msg):
        problems.append(msg)

    # 1. The writer and the reader contract name the same fields, in order.
    for p in schema.writer_problems():
        fail(p)

    readings = {}
    for name in PLATFORMS:
        path = FIXTURES / f"{name}.jsonl"
        if not path.is_file():
            fail(f"{name}: fixture missing at {path}")
            continue
        records = load(name)
        meta = records[0].get("meta")
        problems.extend(f"{name}: {p}" for p in schema.check_meta(meta))
        if isinstance(meta, dict):
            for field in schema.unknown_fields(meta, "meta"):
                fail(f"{name}: meta.{field} is not in the contract")
            # Both slots (maintainer ruling 2026-12-05): `mode` says which one
            # produced a key, so a capture that switched languages is only
            # replayable when the log names the layout of each.
            if "latin_layout" not in meta:
                fail(f"{name}: meta.latin_layout is missing -- a capture that "
                     "switched languages cannot be replayed from one id")
        for n, rec in enumerate(records):
            if "in" not in rec:
                continue
            for field in schema.unknown_fields(rec, "event"):
                fail(f"{name}: line {n + 1} carries {field}, which is not in the contract")

        counts = schema.analyze(records)
        have = {f for f in ("mode", "judged", "t")
                if any(f in r for r in schema.event_records(records))}
        if have != PRESENCE[name]:
            fail(f"{name}: writes {sorted(have)}, the table says {sorted(PRESENCE[name])} "
                 "-- a producer changed what a log can answer")

        want_judged = len(EXPECTED_JUDGED) if "judged" in PRESENCE[name] else 0
        if counts["judged"] != want_judged:
            fail(f"{name}: {counts['judged']} judged line(s), expected {want_judged}")
        if "mode" in PRESENCE[name] and counts["modes"] != EXPECTED_MODES:
            fail(f"{name}: modes {counts['modes']}, expected {EXPECTED_MODES}")
        if "judged" in PRESENCE[name] and counts["judged_words"] != EXPECTED_JUDGED:
            fail(f"{name}: judged {counts['judged_words']}, expected {EXPECTED_JUDGED}")
        if counts["no_consumed"]:
            fail(f"{name}: {counts['no_consumed']} line(s) without `consumed`")
        if counts["release_echoes"]:
            fail(f"{name}: {counts['release_echoes']} release echo(es) in a current capture")
        readings[name] = counts

    # 2. The SAME evaluation: the counts a reader must agree on, across all four.
    for field in ("events", "presses", "declined", "release_echoes"):
        values = {name: r[field] for name, r in readings.items()}
        if len(set(values.values())) != 1:
            fail(f"{field} differs across the fixtures: {values}")

    if problems:
        print("trace-fixtures: FAIL", file=sys.stderr)
        for p in problems:
            print("  - " + p, file=sys.stderr)
        return 1

    print("trace-fixtures: the four producers' logs read the same way")
    print(f"  {'fixture':8} {'events':>6} {'presses':>7} {'declined':>8} "
          f"{'judged':>6}  writes")
    for name in PLATFORMS:
        r = readings[name]
        writes = ", ".join(sorted(PRESENCE[name])) or "(mode/judged/t: step 4)"
        print(f"  {name:8} {r['events']:6} {r['presses']:7} {r['declined']:8} "
              f"{r['judged']:6}  {writes}")
    print(f"  writer and contract agree on {len(schema.EVENT_FIELDS)} event field(s)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
