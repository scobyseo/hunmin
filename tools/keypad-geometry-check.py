#!/usr/bin/env python3
"""Measure the keypad's grid against the display height (KP22, #296).

WHAT THIS PROVES. In portrait the grid is the mockup picture's 46 dp rows. In
LANDSCAPE the same rows are too tall: five rows of 46 dp plus gaps is ~250 dp,
which on the measured AVD (411 dp of landscape height) is 61% of the display,
leaving the editor above the keyboard a sliver. KeypadGeometry shrinks the rows
so the grid stays within half the display; this script measures the result from
the platform's own hierarchy — the keycap bounds — rather than trusting the
constant.

Usage:
  keypad-geometry-check.py <dump.xml> --display-height PX [--max-fraction F]
                           [--max-row-height PX] [--label TEXT]

It prints the grid's top, height, row height and share of the display, and
exits 1 when the grid is taller than F of the display height.

The keycaps are the nodes whose view-id resource name is
`org.hunmin.ime:id/{key,fn,symbol}:…` (KP20's identity channel).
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
    ap.add_argument("--display-height", type=int, required=True,
                    help="the display height in px for the CURRENT orientation")
    ap.add_argument("--max-fraction", type=float, default=0.5)
    ap.add_argument("--max-row-height", type=int, default=None,
                    help="a row taller than this fails (the picture's 46 dp in "
                         "portrait, less in landscape)")
    ap.add_argument("--label", default="")
    ap.add_argument("--expect-candidate", action="store_true",
                    help="fail when no candidate chip node is in the dump")
    ap.add_argument("--min-candidate-height-px", type=int, default=None)
    args = ap.parse_args()

    root = ET.parse(args.dump).getroot()
    boxes = [bounds(n) for n in root.iter("node")
             if (n.get("resource-id") or "").startswith(PREFIX)
             and n.get("resource-id", "")[len(PREFIX):].startswith(KINDS)]
    boxes = [b for b in boxes if b]
    cand_boxes = [bounds(n) for n in root.iter("node")
                  if (n.get("resource-id") or "").startswith(PREFIX + "candidate:")]
    cand_boxes = [b for b in cand_boxes if b]
    if not boxes:
        print("keypad-geometry: no keycaps in the dump (IME window absent?)",
              file=sys.stderr)
        return 2
    if args.expect_candidate and not cand_boxes:
        print("FAIL: expected a candidate chip (resource-id candidate:<engineIndex>)",
              file=sys.stderr)
        return 1

    top = min(b[1] for b in boxes)
    bottom = max(b[3] for b in boxes)
    height = bottom - top
    rows = len({b[1] for b in boxes})
    row_height = max(b[3] - b[1] for b in boxes)
    share = height / args.display_height if args.display_height else 0.0
    strip = 0
    if cand_boxes:
        ctop = min(b[1] for b in cand_boxes)
        cbottom = max(b[3] for b in cand_boxes)
        strip = cbottom - ctop
        # #463 §2.2: in the unsplit geometry the chip must sit ABOVE the key
        # grid. Reject a chip below the grid or overlapping it explicitly —
        # the old condition only adjusted the span when the chip happened to be
        # above, so a chip below the grid silently passed.
        if ctop >= bottom:
            print(f"FAIL: candidate chip is below the key grid (chip top {ctop}px "
                  f">= grid bottom {bottom}px)", file=sys.stderr)
            return 1
        if cbottom > top + 2:
            print(f"FAIL: candidate chip overlaps the key grid or is not above it "
                  f"(chip bottom {cbottom}px > grid top {top}px)", file=sys.stderr)
            return 1
        # above the grid (unsplit portrait/landscape): keypad span includes strip
        top = min(top, ctop)
        height = bottom - top
        share = height / args.display_height if args.display_height else 0.0
    label = f"{args.label}: " if args.label else ""
    print(f"keypad-geometry: {label}{len(boxes)} keycaps, {rows} rows, "
          f"row height {row_height}px, grid {height}px = {share:.1%} of "
          f"{args.display_height}px (top {top}, bottom {bottom})"
          + (f", candidate chip(s) {len(cand_boxes)} height {strip}px" if cand_boxes else ""))
    if cand_boxes and args.min_candidate_height_px is not None and strip < args.min_candidate_height_px:
        print(f"FAIL: candidate strip is {strip}px tall, under the "
              f"{args.min_candidate_height_px}px bound", file=sys.stderr)
        return 1
    if share > args.max_fraction:
        print(f"FAIL: the keypad takes {share:.1%} of the display, over the "
              f"{args.max_fraction:.0%} bound", file=sys.stderr)
        return 1
    if args.max_row_height is not None and row_height > args.max_row_height:
        print(f"FAIL: a row is {row_height}px tall, over the {args.max_row_height}px "
              f"bound", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())