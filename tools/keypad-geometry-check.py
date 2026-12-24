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
    rows = len({b[1] for b in boxes})
    row_height = max(b[3] - b[1] for b in boxes)
    cand_note = ""
    cand_min_h = None
    if cand_boxes:
        ctop = min(b[1] for b in cand_boxes)
        cbottom = max(b[3] for b in cand_boxes)
        chips = [(b[2] - b[0], b[3] - b[1], b) for b in cand_boxes]
        cand_min_h = min(h for _, h, _ in chips)
        dims = ", ".join(f"{w}x{h}px" for w, h, _ in chips)
        # #429: landscape candidate lists are vertical and sit in the centre
        # gap/side gutter beside the key grid (no vertical charge). Portrait
        # keeps the horizontal strip above the grid. Accept either, but reject
        # any candidate that overlaps a keycap or sits below the grid.
        above = all(b[3] <= top + 2 for b in cand_boxes)
        if any(b[1] >= bottom for b in cand_boxes):
            print(f"FAIL: candidate chip is below the key grid (grid bottom {bottom}px)",
                  file=sys.stderr)
            return 1
        if above:
            strip = cbottom - ctop
            top = min(top, ctop)
            cand_note = f", candidate chip(s) {len(cand_boxes)} above grid " \
                        f"{dims} span {strip}px"
        else:
            overlaps = [
                (cb, kb) for cb in cand_boxes for kb in boxes
                if cb[0] < kb[2] and cb[2] > kb[0] and cb[1] < kb[3] and cb[3] > kb[1]
            ]
            if overlaps:
                print("FAIL: candidate chip overlaps the key grid "
                      f"(chip {overlaps[0][0]} vs key {overlaps[0][1]})", file=sys.stderr)
                return 1
            key_left = min(b[0] for b in boxes)
            key_right = max(b[2] for b in boxes)
            if all(b[0] >= key_right for b in cand_boxes):
                where = "right side gutter"
            elif all(b[2] <= key_left for b in cand_boxes):
                where = "left side gutter"
            else:
                where = "centre gap column"
            cand_note = f", candidate chip(s) {len(cand_boxes)} vertical in {where} " \
                        f"{dims} (no vertical charge)"
    height = bottom - top
    share = height / args.display_height if args.display_height else 0.0
    label = f"{args.label}: " if args.label else ""
    print(f"keypad-geometry: {label}{len(boxes)} keycaps, {rows} rows, "
          f"row height {row_height}px, grid {height}px = {share:.1%} of "
          f"{args.display_height}px (top {top}, bottom {bottom}){cand_note}")
    if cand_boxes and args.min_candidate_height_px is not None and cand_min_h is not None and cand_min_h < args.min_candidate_height_px:
        print(f"FAIL: candidate chip is {cand_min_h}px tall, under the "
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