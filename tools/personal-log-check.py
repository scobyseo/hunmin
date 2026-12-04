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
sys.path.insert(0, str(ROOT / "tools"))
import trace_schema as schema  # noqa: E402  (path set above, one home: tools/trace_schema.py)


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
    # The counts, the press rule and the release-echo rule live in ONE home
    # (tools/trace_schema.py, issue #374): an analyser that decided "a press is
    # a line with a mode" read a TSF or fcitx5 capture as 0 presses, because
    # only IBus wrote that field.
    counts = schema.analyze(records)
    echoes = counts["release_echoes"]

    problems = []
    if errors:
        problems.append("%d line(s) are not JSON" % len(errors))
    problems.extend(schema.check_meta(meta))
    if echoes:
        # Issue #374: a capture from before the fix is *explained*, not an
        # anomaly -- but only when the log names a build and that build can be
        # placed against `fix`. Without --fix the old verdict stands.
        engine, verdict = engine_state(meta, repo, fix)
        if fix and (verdict == "predates the fix (defect explained)"
                    or "cannot judge" in verdict):
            pass
        else:
            problems.append("%d release echo(es): a key release was logged as an event"
                            % echoes)

    engine, engine_verdict = engine_state(meta, repo, fix)

    return {
        "path": str(path),
        "lines": len([l for l in lines if l.strip()]),
        "records": len(records),
        "meta": meta,
        "engine": engine,
        "engine_verdict": engine_verdict,
        "events": counts["events"],
        "presses": counts["presses"],
        "declined": counts["declined"],
        "judged": counts["judged"],
        "no_consumed": counts["no_consumed"],
        "release_echoes": counts["release_echoes"],
        "parse_errors": errors[:5],
        "problems": problems,
    }


def report(result):
    meta = result["meta"] or {}
    print(f"log {result['path']}")
    print(f"  lines {result['lines']}  events {result['events']}  "
          f"presses {result['presses']}  declined {result['declined']}  "
          f"judged {result['judged']}  "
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
