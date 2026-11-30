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
    args = ap.parse_args()

    root = ET.parse(args.dump).getroot()
    boxes = [bounds(n) for n in root.iter("node")
             if (n.get("resource-id") or "").startswith(PREFIX)
             and n.get("resource-id", "")[len(PREFIX):].startswith(KINDS)]
    boxes = [b for b in boxes if b]
    if not boxes:
        print("keypad-geometry: no keycaps in the dump (IME window absent?)",
              file=sys.stderr)
        return 2

    top = min(b[1] for b in boxes)
    bottom = max(b[3] for b in boxes)
    height = bottom - top
    rows = len({b[1] for b in boxes})
    row_height = max(b[3] - b[1] for b in boxes)
    share = height / args.display_height if args.display_height else 0.0
    label = f"{args.label}: " if args.label else ""
    print(f"keypad-geometry: {label}{len(boxes)} keycaps, {rows} rows, "
          f"row height {row_height}px, grid {height}px = {share:.1%} of "
          f"{args.display_height}px (top {top}, bottom {bottom})")
    if share > args.max_fraction:
        print(f"FAIL: the grid takes {share:.1%} of the display, over the "
              f"{args.max_fraction:.0%} bound", file=sys.stderr)
        return 1
    if args.max_row_height is not None and row_height > args.max_row_height:
        print(f"FAIL: a row is {row_height}px tall, over the {args.max_row_height}px "
              f"bound", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())