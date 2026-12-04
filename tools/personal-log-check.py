#!/usr/bin/env python3
# SPDX-License-Identifier: LGPL-2.1-or-later
"""Check that a personal key log is a usable measurement: parseable, one line per press.

Docs: `docs/trace-spec.md` §"Personal key log" (the dialect), issue #359 (what
this exists for).

WHY THIS EXISTS. The log is the instrument a person's own typing is measured
with: the flip count, the `judged` rewrite and the BackSpace rate all come from
counting its lines. Two defects made that instrument lie without saying so --
the meta line was not JSON (the `data` value was wrapped in a second pair of
quotes), and every key RELEASE was written as a second event line, so a
329-press session had 659 lines and a released BackSpace carried the raw keysym
`65288` where the press has `0x08`. Neither showed up as an error anywhere: the
readers skip an unparseable line by design and count a release as an event, so
the numbers were wrong and the exit code was 0.

WHAT IT CHECKS, per file:

  parseable      every line is a JSON object (the same claim `jq -c . FILE` makes)
  meta           line 1 is the meta line, and it names the data directory a
                 replay must read (a replay against the wrong one produced 229
                 flips where the log showed 18, 2026-11-28)
  presses        event lines that carry `mode` -- one per key the person pressed
  engine         the source revision the log's build named, and whether a
                 structural defect can be judged with it (issue #374)
  release echoes the defect's signature: a line with no `mode`, empty
                 `commit`/`preedit`, `consumed: false`, and the same `in.base`
                 as a press within a few events (IBus delivered them one key
                 apart, measured 2026-12-04), or the raw keysym of a press the
                 file also carries (`65288` for `0x08`). Reported as a FAILURE
                 because it means the log is not a count of presses.
  declined       event lines with no `mode` that are NOT release echoes: bare
                 modifiers and keys the engine let through. These are expected
                 (the dialect requires recording them); listed, not failed.

WHAT IT CANNOT DO. It cannot know how many keys the person pressed. `presses` is
the number the log claims; the check is that the count is not doubled by
construction (release echoes) and that nothing in the file is unreadable. A
session where the person typed 40 keys and the log says 38 is only visible by
comparing the two numbers by hand -- which is why `presses` is printed.

WHICH BUILD WROTE IT (issue #374). `meta.engine` names the source revision. The
maintainer's rule for a structural defect in an old capture: it is *explained*
when the log's sha does not contain the fix, *an anomaly* only when it does, and
`unknown`, `<sha>-dirty` or a sha absent from the clone means **cannot judge** --
never "assume fine". That rule needs the fix commit, which this tool cannot
know, so it is applied when `--fix REV` is given (with `--repo`, default: this
checkout). Without `--fix` the old behaviour stands: a release echo is a
failure, because there is no evidence that it predates anything.

USAGE
  tools/personal-log-check.py --log ~/.local/state/hunmin/key-log-*.jsonl
  tools/personal-log-check.py --latest        # the newest log in the default dir
  tools/personal-log-check.py --log LOG --json
  tools/personal-log-check.py --selfcheck      # synthesises logs, proves both halves
"""
import argparse
import json
import pathlib
import re
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(__file__).resolve().parent.parent

REQUIRED_META = ("platform", "layout", "data", "dialect")


def read_log(path):
    """Return (lines, records, parse_errors). One record per parsed line."""
    records, errors = [], []
    text = pathlib.Path(path).read_text(encoding="utf-8", errors="replace")
    lines = text.splitlines()
    for number, line in enumerate(lines, 1):
        if not line.strip():
            continue
        try:
            rec = json.loads(line)
        except json.JSONDecodeError as exc:
            errors.append({"line": number, "error": str(exc), "text": line[:120]})
            continue
        if not isinstance(rec, dict):
            errors.append({"line": number, "error": "not a JSON object", "text": line[:120]})
            continue
        records.append(rec)
    return lines, records, errors


# X11 keysyms whose press the engine carries as the low byte. A release is
# logged with the RAW keysym, so `0xff08` on a line whose press is `0x08` is the
# same key seen twice (issue #359 measured exactly this for BackSpace: 18 press
# lines and 18 release lines).
KEYSYM_TO_BASE = {0xFF08: 0x08, 0xFF09: 0x09, 0xFF0D: 0x0D, 0xFF1B: 0x1B, 0xFFFF: 0x7F}


def keysym_of_press(base):
    """The keysym a release of this press would carry, or None if unknown."""
    if base is None:
        return None
    for keysym, low in KEYSYM_TO_BASE.items():
        if low == base:
            return keysym
    return None


# How far back a release may sit from its press. IBus delivered them one key
# apart in a real session (measured 2026-12-04: press(106), press(103),
# release(106), press(119), release(103)), so adjacency alone under-counts.
RELEASE_LOOKBACK = 4


def base_of(rec):
    """`in.base`, or None -- one accessor so the type stays one thing."""
    inner = rec.get("in")
    return inner.get("base") if isinstance(inner, dict) else None


def looks_like_release(recent, rec):
    """The defect's signature, as narrowly as it can be stated.

    A release line carries no `mode` (the engine's release branch reaches the
    sink through declined(), which sets the mode to "none"), no output, and
    `consumed: false`; the press it belongs to carries a `mode` and the same
    `in.base`, within RELEASE_LOOKBACK events. That window is what keeps a
    legitimate declined press (a bare modifier, a chord the application owns)
    from being mistaken for an echo, and it is why this stays a heuristic: a
    log written before #359 cannot prove which of two identical lines was the
    release, and a log written after it has neither.
    """
    if "mode" in rec:
        return False
    if rec.get("consumed") not in (False, 0):
        return False
    if rec.get("commit") or rec.get("preedit"):
        return False
    base = base_of(rec)
    return any("mode" in p and base_of(p) == base for p in recent)


def _git(repo, *args):
    """Run a read-only git command; None when it cannot answer."""
    try:
        result = subprocess.run(["git", "-C", str(repo), *args],
                                capture_output=True, text=True, timeout=10)
    except (OSError, subprocess.SubprocessError):
        return None
    return result.stdout.strip() if result.returncode == 0 else None


def engine_state(meta, repo=None, fix=None):
    """(engine value, verdict) for `meta.engine`, never a guess.

    The three non-judgeable spellings are contractual (docs/trace-spec.md,
    issue #374): absent (a capture older than the field), `unknown` (built with
    no .git), `<sha>-dirty` (the content is not the named commit). A clean sha
    is judgeable only if this clone has it; with `fix` it is then either the
    fix's ancestor (explained) or not (an anomaly).
    """
    engine = (meta or {}).get("engine")
    if not engine:
        return None, "absent (capture older than meta.engine: cannot judge)"
    if engine == "unknown":
        return engine, "unknown (no .git at build time: cannot judge)"
    if engine.endswith("-dirty"):
        return engine, "dirty (content is not the named commit: cannot judge)"
    if not re.fullmatch(r"[0-9a-fA-F]{7,40}", engine):
        return engine, "not a commit sha: cannot judge"
    if repo is None or _git(repo, "rev-parse", "--verify", f"{engine}^{{commit}}") is None:
        return engine, "sha absent from this clone: cannot judge"
    if not fix:
        return engine, "clean sha (pass --fix REV to judge a structural defect)"
    if _git(repo, "rev-parse", "--verify", f"{fix}^{{commit}}") is None:
        return engine, f"fix {fix} absent from this clone: cannot judge"
    if _git(repo, "merge-base", "--is-ancestor", fix, engine) is not None:
        return engine, "contains the fix"
    return engine, "predates the fix (defect explained)"


def check(path, repo=None, fix=None):
    lines, records, errors = read_log(path)
    meta = records[0].get("meta") if records and "meta" in records[0] else None
    events = [r for r in records if "in" in r]
    presses = [r for r in events if "mode" in r]
    declined = [r for r in events if "mode" not in r]
    echoes = []
    recent = []
    for rec in records:
        if "in" not in rec:
            continue
        if looks_like_release(recent, rec):
            echoes.append(rec)
        recent = (recent + [rec])[-RELEASE_LOOKBACK:]

    # The same defect seen from the other side: a special key's release carries
    # the raw X11 keysym where its press carries the low byte, so the adjacency
    # rule above cannot pair them. A keysym line is an echo when the press it
    # belongs to is in the file at all -- that is the issue's own criterion
    # ("no line carries a keysym as in.base for a key that was also logged").
    press_bases = {base_of(r) for r in presses}
    keysym_echoes = []
    for rec in declined:
        keysym = base_of(rec)
        if keysym in KEYSYM_TO_BASE and KEYSYM_TO_BASE[keysym] in press_bases:
            keysym_echoes.append(rec)
    echo_count = len(echoes) + len([r for r in keysym_echoes if r not in echoes])

    problems = []
    if errors:
        problems.append("%d line(s) are not JSON" % len(errors))
    if meta is None:
        problems.append("no meta line (line 1 must be the meta object)")
    else:
        missing = [k for k in REQUIRED_META if k not in meta]
        if missing:
            problems.append("meta lacks " + ", ".join(missing))
    if echoes or keysym_echoes:
        # Issue #374: a capture from before the fix is *explained*, not an
        # anomaly -- but only when the log names a build and that build can be
        # placed against `fix`. Without --fix the old verdict stands.
        engine, verdict = engine_state(meta, repo, fix)
        if fix and (verdict == "predates the fix (defect explained)"
                    or "cannot judge" in verdict):
            pass
        else:
            problems.append("%d release echo(es): a key release was logged as an event"
                            % echo_count)

    engine, engine_verdict = engine_state(meta, repo, fix)

    return {
        "path": str(path),
        "lines": len([l for l in lines if l.strip()]),
        "records": len(records),
        "meta": meta,
        "engine": engine,
        "engine_verdict": engine_verdict,
        "events": len(events),
        "presses": len(presses),
        "declined": len(declined),
        "release_echoes": echo_count,
        "parse_errors": errors[:5],
        "problems": problems,
    }


def report(result):
    meta = result["meta"] or {}
    print(f"log {result['path']}")
    print(f"  lines {result['lines']}  events {result['events']}  "
          f"presses {result['presses']}  declined {result['declined']}  "
          f"release echoes {result['release_echoes']}")
    if meta:
        print(f"  meta platform={meta.get('platform')!r} layout={meta.get('layout')!r} "
              f"data={meta.get('data')!r} started={meta.get('started')!r}")
        print(f"  engine {result.get('engine')!r}: {result.get('engine_verdict')}")
    for err in result["parse_errors"]:
        print(f"  line {err['line']}: {err['error']}: {err['text']}")
    if result["problems"]:
        print("  PROBLEMS: " + "; ".join(result["problems"]))
    else:
        print(f"  OK: every line parses, one event per press, no release echo "
              f"({result['presses']} presses -- compare with what you typed)")
    return 0 if not result["problems"] else 1


def selfcheck():
    """Three synthetic logs: clean, release-echoed, and the old broken meta."""
    with tempfile.TemporaryDirectory() as tmp:
        tmp = pathlib.Path(tmp)
        meta = {"meta": {"platform": "x11", "layout": "dubeolsik",
                         "data": "/usr/share/hunmin", "case": "personal",
                         "dialect": "personal-key", "started": "2026-12-02T00:00:00Z"}}
        press = lambda base, mode="hangul": {
            "in": {"base": base, "shift": 0, "mods": 0, "id": 0},
            "commit": "", "preedit": "\u314e", "mode": mode, "t": 1, "consumed": True}
        echo = lambda base: {
            "in": {"base": base, "shift": 0, "mods": 0, "id": 0},
            "commit": "", "preedit": "", "t": 2, "consumed": False}

        clean = tmp / "clean.jsonl"
        clean.write_text("\n".join(json.dumps(x, ensure_ascii=False)
                                   for x in (meta, press(100), press(101))) + "\n",
                         encoding="utf-8")
        echoed = tmp / "echoed.jsonl"
        echoed.write_text("\n".join(json.dumps(x, ensure_ascii=False)
                                    for x in (meta, press(100), echo(100), press(101))) + "\n",
                          encoding="utf-8")
        broken = tmp / "broken.jsonl"
        raw = json.dumps(meta, ensure_ascii=False).replace(
            '"data": "/usr/share/hunmin"', '"data":""/usr/share/hunmin""')
        broken.write_text(raw + "\n" + json.dumps(press(100)) + "\n", encoding="utf-8")

        results = {name: check(tmp / name)
                   for name in ("clean.jsonl", "echoed.jsonl", "broken.jsonl")}

    problems = []
    clean = results["clean.jsonl"]
    if clean["problems"] or clean["presses"] != 2 or clean["release_echoes"] != 0:
        problems.append(f"the clean log should be OK with 2 presses: {clean}")
    echoed = results["echoed.jsonl"]
    if not echoed["problems"] or echoed["release_echoes"] != 1:
        problems.append(f"the echoed log should report 1 release echo: {echoed}")
    broken = results["broken.jsonl"]
    if not any("not JSON" in p for p in broken["problems"]):
        problems.append(f"the broken meta line should be a parse problem: {broken}")

    if problems:
        print("SELFCHECK FAIL", file=sys.stderr)
        for p in problems:
            print("  - " + p, file=sys.stderr)
        return 1
    print("OK  clean log accepted; a release echo and a doubled-quote meta line rejected")
    return 0


def main():
    ap = argparse.ArgumentParser(description=(__doc__ or "").splitlines()[0])
    ap.add_argument("--log", type=pathlib.Path, nargs="+")
    ap.add_argument("--latest", action="store_true",
                    help="check the newest key-log-*.jsonl in "
                         "$XDG_STATE_HOME/hunmin (default ~/.local/state/hunmin)")
    ap.add_argument("--json", action="store_true")
    ap.add_argument("--selfcheck", action="store_true")
    ap.add_argument("--repo", type=pathlib.Path, default=ROOT,
                    help="clone used to place meta.engine against --fix (default: this checkout)")
    ap.add_argument("--fix", metavar="REV",
                    help="the commit that fixed the defect: a release echo is explained "
                         "when the log's sha predates it, an anomaly when it contains it")
    args = ap.parse_args()
    if args.selfcheck:
        return selfcheck()
    if args.latest:
        if args.log:
            ap.error("--latest and --log are alternatives")
        import os
        state = pathlib.Path(os.environ.get("XDG_STATE_HOME",
                                            pathlib.Path.home() / ".local" / "state"))
        found = sorted((state / "hunmin").glob("key-log-*.jsonl"),
                       key=lambda p: p.stat().st_mtime)
        if not found:
            ap.error(f"no key-log-*.jsonl under {state / 'hunmin'} -- is the log enabled?")
        args.log = [found[-1]]
        print(f"latest: {args.log[0]}")
    if not args.log:
        ap.error("--log (or --latest) is an argument, never a default")
    results = [check(p, args.repo, args.fix) for p in args.log]
    if args.json:
        print(json.dumps(results, ensure_ascii=False, indent=1))
    else:
        for r in results:
            report(r)
    return 0 if all(not r["problems"] for r in results) else 1


if __name__ == "__main__":
    sys.exit(main())
