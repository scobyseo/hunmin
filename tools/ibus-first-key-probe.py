#!/usr/bin/env python3
# SPDX-License-Identifier: LGPL-2.1-or-later
"""Collect the evidence issue #342 asks for, from one or more IBus personal logs.

  tools/ibus-first-key-probe.py --log LOG [--log LOG ...] [--json]

The issue asks which path produced a bad first key after an app switch: a mode
kept from the previous context, a boundary judgement, focus timing, or an
indicator-only desync. This tool does NOT rule on that. It prints what a personal
log can observe, with the limits stated:

  - one file is one engine process (the wrapper names it with the PID), so a NEW
    PID at an app switch is visible only when the files are given in time order;
  - `mode` is the layer's language AFTER each key; `lang` names the person's
    Han/Eng press; `consumed` is the frontend's answer to the key; `judged` is
    the boundary rewrite, and its ABSENCE in a log is reported, not filled in;
  - a gap in `t` is a candidate app switch, not proof of one -- there is no
    window-identity field in the personal-log dialect (docs/trace-spec.md);
  - the host's `use-global-engine` and engine status are collected separately by
    tools/ibus-first-key-probe.sh, because this tool reads files only.

For each log: the meta line, first key of every word (a word starts after a
declined boundary key or a Han/Eng press), the mode before and after that key,
whether the key was consumed, and the long gaps that could hold a focus change.
A "first key of a word" whose mode differs from the last mode of the previous
word is printed as a `mode_carry` candidate; that is a finding, not a verdict.
"""
import argparse
import collections
import json
import pathlib

HANGUL, LATIN = "hangul", "latin"
GAP_MS = 3000  # a person switching apps and window focus; stated, not inferred


def read_log(path):
    meta, events = None, []
    # COMPATIBILITY WITH CAPTURES OLDER THAN #359 (2026-12-04). Those logs wrote
    # a release for every press; only the press carries `mode`, so the first
    # mode-bearing line switches the reader to presses-only. A current capture
    # never needs it (the sink returns before a release, issue #359), and the
    # log's `meta.engine` now says whether the capture predates the fix, so this
    # is kept only because a past capture stays evidence (issue #374).
    presses_only = False
    with open(path, encoding="utf-8", errors="replace") as f:
        for line in f:
            line = line.strip()
            if not line:
                continue
            try:
                rec = json.loads(line)
            except json.JSONDecodeError:
                # COMPATIBILITY WITH CAPTURES OLDER THAN #359: meta.data was
                # wrapped in a second pair of quotes (trace.c emitted them
                # itself), so line 1 did not parse. The event lines are intact;
                # do not lose the whole capture over meta. A current log's meta
                # parses (tools/personal-log-check.py asserts it).
                if '"meta"' in line:
                    rec = {"meta": {"parse_error": "doubled quotes in data"}}
                else:
                    raise
            if "meta" in rec:
                meta = rec["meta"]
            elif "in" in rec:
                if "mode" in rec:
                    presses_only = True
                if not presses_only or "mode" in rec:
                    events.append(rec)
    return meta, events


def boundaries(events):
    """Indices of keys that START a new word: a declined key or a Han/Eng press."""
    starts = [0]
    for i, ev in enumerate(events):
        if i == 0:
            continue
        prev = events[i - 1]
        if prev.get("lang") or not prev.get("consumed"):
            starts.append(i)
    return starts


def describe(path, meta, events):
    starts = boundaries(events)
    words = []
    for n, i in enumerate(starts):
        end = starts[n + 1] if n + 1 < len(starts) else len(events)
        word = events[i:end]
        if len(word) < 2:  # a lone boundary key is not a word
            continue
        first = word[0]
        before = events[i - 1].get("mode") if i else None
        words.append({
            "t": first.get("t"),
            "base": first["in"].get("base"),
            "key_id": first["in"].get("id"),
            "char": first.get("char", ""),
            "mode_before": before,
            "mode_after": first.get("mode"),
            "consumed": first.get("consumed"),
            "judged": first.get("judged"),
            "preedit": first.get("preedit", ""),
        })
    gaps = []
    for a, b in zip(events, events[1:]):
        dt = (b.get("t") or 0) - (a.get("t") or 0)
        if dt >= GAP_MS:
            gaps.append({"t": a.get("t"), "gap_ms": dt,
                         "mode_before": a.get("mode"), "mode_after": b.get("mode"),
                         "base": b["in"].get("base")})
    return {
        "log": path.name,
        "pid_from_filename": path.stem.rsplit("-", 1)[-1],
        "meta": meta,
        "events": len(events),
        "modes": dict(collections.Counter(e.get("mode") for e in events if e.get("mode"))),
        "lang_presses": sum(1 for e in events if e.get("lang")),
        "judged_events": sum(1 for e in events if e.get("judged")),
        "first_keys": words,
        "long_gaps": gaps,
    }


def report(records):
    for rec in records:
        print(f"== {rec['log']}  pid={rec['pid_from_filename']}  "
              f"events={rec['events']}  modes={rec['modes']}")
        print(f"   lang presses={rec['lang_presses']}  judged events={rec['judged_events']}"
              + ("  (NO judged field: boundary rewrites are not observable here)"
                 if not rec["judged_events"] else ""))
        candidates = [w for w in rec["first_keys"]
                      if w["mode_before"] and w["mode_after"]
                      and w["mode_before"] != w["mode_after"]]
        print(f"   first keys of words={len(rec['first_keys'])}, "
              f"mode_carry candidates={len(candidates)}")
        for w in candidates[:10]:
            print(f"     t={w['t']}  base={w['base']}  char={w['char']!r}  "
                  f"{w['mode_before']}->{w['mode_after']}  consumed={w['consumed']}")
        print(f"   gaps >= {GAP_MS} ms: {len(rec['long_gaps'])}")
        for g in rec["long_gaps"][:10]:
            print(f"     t={g['t']}  gap={g['gap_ms']} ms  "
                  f"mode {g['mode_before']}->{g['mode_after']}  next base={g['base']}")
    print("NOTE: a PID change or a gap is a candidate app switch, not proof; "
          "the personal log has no window identity. No verdict is rendered here.")


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--log", type=pathlib.Path, action="append", required=True,
                    help="a personal key log; repeat in time order")
    ap.add_argument("--json", action="store_true")
    args = ap.parse_args()
    records = [describe(p, *read_log(p)) for p in args.log]
    if args.json:
        print(json.dumps(records, ensure_ascii=False, indent=2))
    else:
        report(records)


if __name__ == "__main__":
    main()
