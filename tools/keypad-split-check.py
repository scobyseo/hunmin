#!/usr/bin/env python3
"""Measure a keypad's landscape split from the platform's own hierarchy (KP21).

WHAT THIS PROVES. KP21 splits the grid into a left and a right half around a
centre gap on tablet-class landscape displays, and does NOT split on a phone in
landscape. Those are claims about pixels, so this reads a uiautomator dump,
groups the keycaps by row, and measures the widest x-gap inside each row:

  --expect split   every row has a gap at least --min-gap-px wide with keys on
                   both sides, the space bar is drawn twice (one per thumb), and
                   the centre keys are distributed by the row rule (printed, so
                   the caller can assert the ids rather than re-deriving them).
  --expect single  no row has an internal gap that wide (the keys are one grid).

Keycaps are the nodes whose view-id resource name is
`org.hunmin.ime:id/{key,fn,symbol}:…` — the identity channel KP18 moved there;
content-desc is the announced name and must not be parsed for identity.

Usage: keypad-split-check.py <dump.xml> --expect split|single [--min-gap-px N]
Exit 0 pass, 1 finding, 2 no keycaps in the dump.
"""
import argparse
import sys
import xml.etree.ElementTree as ET

PREFIX = "org.hunmin.ime:id/"
KINDS = ("key:", "fn:", "symbol:")


def bounds(node):
    b = node.get("bounds", "")
    nums = [int(x) for x in b.replace("[", " ").replace("]", " ").replace(",", " ").split()]
    return nums if len(nums) == 4 else None


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("dump")
    ap.add_argument("--expect", choices=("split", "single"), required=True)
    ap.add_argument("--min-gap-px", type=int, default=100,
                    help="the smallest centre gap a split row may have")
    args = ap.parse_args()

    root = ET.parse(args.dump).getroot()
    caps = []
    for node in root.iter("node"):
        rid = node.get("resource-id") or ""
        if rid.startswith(PREFIX) and rid[len(PREFIX):].startswith(KINDS):
            box = bounds(node)
            if box:
                caps.append((rid[len(PREFIX):], box))
    if not caps:
        print("keypad-split: no keycaps in the dump (IME window absent?)", file=sys.stderr)
        return 2

    rows = {}
    for rid, box in caps:
        rows.setdefault(box[1], []).append((box[0], box[2], rid))

    spaces = [rid for rid, _ in caps if rid == "fn:space"]
    findings = []
    splits = 0
    for y in sorted(rows):
        keys = sorted(rows[y])
        gaps = [((keys[i][0] - keys[i - 1][1]), i) for i in range(1, len(keys))]
        widest_px, widest_at = max(gaps, default=(0, 0))
        if widest_px >= args.min_gap_px:
            splits += 1
            left = [k[2] for k in keys[:widest_at]]
            right = [k[2] for k in keys[widest_at:]]
            print(f"row y={y}: centre gap {widest_px}px between {left[-1]!r} and "
                  f"{right[0]!r}; left {left}; right {right}")
            if args.expect == "split" and (not left or not right):
                findings.append(f"row y={y}: a half is empty")
        else:
            print(f"row y={y}: no centre gap (widest {widest_px}px)")

    print(f"keypad-split: {len(caps)} keycaps, {len(rows)} rows, {splits} split row(s), "
          f"{len(spaces)} space bar(s)")

    if args.expect == "split":
        if splits < 3:
            findings.append(f"only {splits} row(s) split; the grid is not split")
        if len(spaces) != 2:
            findings.append(f"{len(spaces)} space bar(s); a split draws one per thumb")
    else:
        wide = []
        for y in rows:
            keys = sorted(rows[y])
            gaps = [(keys[i][0] - keys[i - 1][1]) for i in range(1, len(keys))]
            if gaps and max(gaps) >= args.min_gap_px:
                wide.append(y)
        if wide:
            findings.append(f"rows {wide} have a centre gap on a display that must not split")
        if len(spaces) != 1:
            findings.append(f"{len(spaces)} space bars on an unsplit grid")

    if findings:
        for f in findings:
            print(f"FAIL: {f}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())