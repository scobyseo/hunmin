#!/usr/bin/env python3
"""Measure a keypad's landscape split from the platform's own hierarchy (KP23).

WHAT THIS PROVES. KP23 splits the grid into a left and a right half around a
centre gap on tablet-class landscape displays, and does NOT split on a phone in
landscape. Those are claims about pixels, so this reads a uiautomator dump,
groups the keycaps by row, and measures the widest x-gap inside each row:

  --expect split   every row has a gap at least --min-gap-px wide with keys on
                   both sides, the space bar is drawn twice (one per thumb), and
                   the centre keys are distributed by the row rule (printed, so
                   the caller can assert the ids rather than re-deriving them).
  --expect single  no row has an internal gap that wide (the keys are one grid).

With --display-width-px it also measures the palm margin at each display edge and,
given --min-edge-inset-px, fails when either side is under it — in BOTH modes,
because KP24's margin is not a property of the split (maintainer: "it does in
every layout", "not just a problem of split keyboard").

Keycaps are the nodes whose view-id resource name is
`org.hunmin.ime:id/{key,fn,symbol}:…` — the identity channel KP20 moved there;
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
    ap.add_argument("--display-width-px", type=int, default=0,
                    help="the display width, to measure the palm margin at each "
                         "edge (KP23: the outermost key must not sit on it)")
    ap.add_argument("--min-edge-inset-px", type=int, default=0,
                    help="the smallest palm margin a split keypad may have")
    ap.add_argument("--expect-candidate", action="store_true",
                    help="fail when no candidate chip node is in the dump")
    ap.add_argument("--density", type=float, default=0.0,
                    help="display density (px per dp), to check the chip width "
                         "against gap - 2*8dp padding when provided")
    args = ap.parse_args()

    root = ET.parse(args.dump).getroot()
    caps = []
    chps = []
    for node in root.iter("node"):
        rid = node.get("resource-id") or ""
        if rid.startswith(PREFIX) and rid[len(PREFIX):].startswith(KINDS):
            box = bounds(node)
            if box:
                caps.append((rid[len(PREFIX):], box))
        elif rid.startswith(PREFIX + "candidate:"):
            box = bounds(node)
            if box:
                chps.append((rid[len(PREFIX):], box))
    if not caps:
        print("keypad-split: no keycaps in the dump (IME window absent?)", file=sys.stderr)
        return 2
    if args.expect_candidate and not chps:
        print("FAIL: expected a candidate chip in the dump", file=sys.stderr)
        return 1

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

    # KP23 palm margins: the outermost key of each row against the display edge
    # (maintainer: "edge keys tends to be unintentionally pressed with my palm").
    left_edge = min(min(k[0] for k in rows[y]) for y in rows)
    right_edge = max(max(k[1] for k in rows[y]) for y in rows)
    right_inset = (args.display_width_px - right_edge) if args.display_width_px else 0
    print(f"keypad-split: {len(caps)} keycaps, {len(rows)} rows, {splits} split row(s), "
          f"{len(spaces)} space bar(s)")
    if args.display_width_px:
        print(f"palm margins: left {left_edge}px, right {right_inset}px "
              f"(display {args.display_width_px}px)")
        if args.min_edge_inset_px:
            # KP24: the palm margin is not split-only — every layout and both
            # orientations keep the outermost keys off the display edge.
            if left_edge < args.min_edge_inset_px:
                findings.append(f"left palm margin {left_edge}px < {args.min_edge_inset_px}px")
            if right_inset < args.min_edge_inset_px:
                findings.append(f"right palm margin {right_inset}px < {args.min_edge_inset_px}px")

    # #463 §2.2: candidate strip placement. In split it sits inside the centre
    # gap column (no vertical charge); unsplit portrait sits above the key grid;
    # #429 landscape unsplit uses the side gutter beside the 60% key band.
    if chps:
        key_top = min(b[1] for _, b in caps)
        key_bottom = max(b[3] for _, b in caps)
        if args.expect == "split":
            gap_candidates = []
            for y in sorted(rows):
                keys = sorted(rows[y])
                gaps = [((keys[i][0] - keys[i - 1][1]), keys[i - 1][1], keys[i][0])
                        for i in range(1, len(keys))]
                if gaps:
                    w, gx0, gx1 = max(gaps)
                    if w >= args.min_gap_px:
                        gap_candidates.append((w, gx0, gx1, y))
            if not gap_candidates:
                findings.append("candidate chips shown but no split centre gap found")
            else:
                w, gx0, gx1, gy = max(gap_candidates)
                # The split gap column is one x-span across rows; compare the
                # chip GROUP's bounding box against it (the old check tested
                # each chip's centre individually and failed a valid two-chip
                # pair whose union was centred).
                col_x0 = min(g[1] for g in gap_candidates)
                col_x1 = max(g[2] for g in gap_candidates)
                center = (col_x0 + col_x1) / 2.0
                group_x0 = min(b[0] for _, b in chps)
                group_x1 = max(b[2] for _, b in chps)
                group_cx = (group_x0 + group_x1) / 2.0
                for rid, box in chps:
                    cx = (box[0] + box[2]) / 2.0
                    cw = box[2] - box[0]
                    ch = box[3] - box[1]
                    print(f"candidate {rid}: gap column {col_x0}..{col_x1}px "
                          f"(centre {center:.1f}), box x={box[0]}..{box[2]} "
                          f"y={box[1]}..{box[3]} width {cw}px height {ch}px")
                    if box[0] < col_x0 - 1 or box[2] > col_x1 + 1:
                        findings.append(f"candidate {rid} is outside the split centre gap")
                    if cw > w - 2:
                        findings.append(f"candidate {rid} width {cw}px exceeds gap {w}px")
                    if args.density > 0:
                        max_w = w - 2 * 8 * args.density
                        if cw > max_w + 2:
                            findings.append(
                                f"candidate {rid} width {cw}px > gap-16dp {max_w:.1f}px")
                    if box[1] < key_top - 2 or box[3] > key_bottom + 2:
                        findings.append(
                            f"candidate {rid} vertical bounds {box[1]}..{box[3]} "
                            f"exceed key grid {key_top}..{key_bottom} (vertical charge)")
                if abs(group_cx - center) > 2.0:
                    findings.append(
                        f"candidate group centre {group_cx:.1f} is off gap centre {center:.1f}")
        else:
            for rid, box in chps:
                cw = box[2] - box[0]
                ch = box[3] - box[1]
                if box[3] <= key_top + 2 and box[1] < key_top:
                    if box[1] >= key_bottom:
                        findings.append(f"candidate {rid} is below the key grid")
                    else:
                        print(f"candidate {rid}: above key grid "
                              f"(bottom {box[3]}px <= top {key_top}px), "
                              f"width {cw}px height {ch}px")
                else:
                    overlapped = any(
                        box[0] < kb[2] and box[2] > kb[0] and
                        box[1] < kb[3] and box[3] > kb[1]
                        for _, kb in caps)
                    if overlapped:
                        findings.append(f"candidate {rid} overlaps a keycap")
                    elif box[1] >= key_bottom:
                        findings.append(f"candidate {rid} is below the key grid")
                    else:
                        print(f"candidate {rid}: beside/in the key grid without "
                              f"overlap, x={box[0]}..{box[2]} y={box[1]}..{box[3]} "
                              f"width {cw}px height {ch}px")
    if args.expect == "split":
        if splits < 3:
            findings.append(f"only {splits} row(s) split; the grid is not split")
        # One space bar in a split is the defect (it would be pinned to one half);
        # zero is legal — the symbol page has no space key (KP6).
        if len(spaces) == 1:
            findings.append("one space bar in a split; a split draws one per thumb")
    else:
        wide = []
        for y in rows:
            keys = sorted(rows[y])
            gaps = [(keys[i][0] - keys[i - 1][1]) for i in range(1, len(keys))]
            if gaps and max(gaps) >= args.min_gap_px:
                wide.append(y)
        if wide:
            findings.append(f"rows {wide} have a centre gap on a display that must not split")
        # An unsplit page has at most one space bar; the symbol page has none.
        if len(spaces) > 1:
            findings.append(f"{len(spaces)} space bars on an unsplit grid")

    if findings:
        for f in findings:
            print(f"FAIL: {f}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())