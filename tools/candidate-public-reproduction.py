#!/usr/bin/env python3
# SPDX-License-Identifier: LGPL-2.1-or-later
"""Opt-in public held-out reproduction gate for candidate-eval (#464).

The committed fixture stays synthetic; public held-out lists and corpora stay
outside the repository. Derived candidate data may be committed/packaged with
source attribution (maintainer ruling 2026-12-21, docs/DESIGN-CANDIDATE-MODEL.md
§4.1), while raw originals must not be redistributed; this gate still takes
external paths. A real public run is on demand: set external paths in the
environment and this gate runs baseline-r5-key +
lexfreq on both layouts with a documented expected JSON carrying source table,
query totals, per-class/per-prefix denominators and candidate_set_sha256.

Environment:
  HUNMIN_CANDIDATE_HELDOUT
  HUNMIN_CANDIDATE_DATA
  HUNMIN_CANDIDATE_EXPECTED_DUBEOLSIK
  HUNMIN_CANDIDATE_EXPECTED_SIN3_P2_BASIC
  HUNMIN_CANDIDATE_OUT            optional local result directory
  HUNMIN_CANDIDATE_LAYOUT_DATA    optional layout data dir

Unset inputs return 77 (ctest SKIP); a failed comparison exits nonzero and
writes the failure list. Full --out results stay local/out-of-tree; only the
aggregate summary is passed to --summary-out.
"""
from __future__ import annotations

import importlib.util
import json
import os
import pathlib
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(__file__).resolve().parent.parent
LAYOUTS = (
    ("dubeolsik", "HUNMIN_CANDIDATE_EXPECTED_DUBEOLSIK"),
    ("sin3-p2-basic", "HUNMIN_CANDIDATE_EXPECTED_SIN3_P2_BASIC"),
)


def _load_eval():
    p = ROOT / "tools" / "candidate-eval.py"
    spec = importlib.util.spec_from_file_location("candidate_eval", p)
    if spec is None or spec.loader is None:
        raise SystemExit(f"cannot load {p}")
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def main():
    heldout = os.environ.get("HUNMIN_CANDIDATE_HELDOUT")
    data = os.environ.get("HUNMIN_CANDIDATE_DATA")
    expected = {layout: os.environ.get(var) for layout, var in LAYOUTS}
    if not heldout or not data or any(not v for v in expected.values()):
        print("candidate-public-reproduction: external paths unset; skipping (77)")
        return 77
    assert heldout is not None and data is not None
    assert all(expected[layout] is not None for layout, _var in LAYOUTS)
    ev = _load_eval()
    layout_data = os.environ.get("HUNMIN_CANDIDATE_LAYOUT_DATA", str(ROOT / "libhunmin" / "data"))
    out_env = os.environ.get("HUNMIN_CANDIDATE_OUT")
    out_dir = (pathlib.Path(out_env) if out_env
               else pathlib.Path(tempfile.mkdtemp(prefix="hunmin-cand-public-")))
    out_dir.mkdir(parents=True, exist_ok=True)
    failed = []

    def write_failure(layout, doc):
        path = out_dir / f"failure-{layout}.json"
        path.write_text(json.dumps(doc, ensure_ascii=False, indent=1) + "\n",
                        encoding="utf-8")
        return path

    for layout, var in LAYOUTS:
        exp_value = expected[layout]
        assert exp_value is not None
        exp_path = pathlib.Path(exp_value)
        try:
            exp = json.loads(exp_path.read_text(encoding="utf-8"))
        except Exception as exc:
            reason = f"expected file unreadable or invalid JSON: {type(exc).__name__}"
            path = write_failure(layout, {
                "layout": layout, "expected_env": var, "status": "unverified",
                "equality_eligible": False, "failure": reason})
            failed.append({"layout": layout, "failure_list": str(path),
                           "failure": reason})
            continue
        if not ev.is_equality_eligible(exp):
            reason = ("expected file lacks source_table, numeric accuracy rows, "
                      "per-class/per-prefix denominators or documented candidate_set_sha256")
            path = write_failure(layout, {
                "layout": layout, "expected_env": var, "status": "unverified",
                "equality_eligible": False, "failure": reason})
            failed.append({"layout": layout, "failure_list": str(path),
                           "failure": reason})
            continue
        cmd = [
            sys.executable, str(ROOT / "tools" / "candidate-eval.py"),
            "--profile", "baseline-r5-key", "--ranker", "lexfreq",
            "--layout", layout, "--heldout", heldout, "--data", data,
            "--layout-data", layout_data, "--expected", str(exp_path),
            "--out", str(out_dir / f"eval-{layout}.json"),
            "--summary-out", str(out_dir / f"summary-{layout}.json"),
        ]
        r = subprocess.run(cmd, capture_output=True, text=True,
                           encoding="utf-8", errors="replace")
        if r.returncode != 0:
            try:
                comparison = json.loads(
                    (out_dir / f"eval-{layout}.json").read_text(encoding="utf-8")
                ).get("comparison", {})
            except Exception:
                comparison = {"stderr_tail": r.stderr[-2000:]}
            path = write_failure(layout, {
                "layout": layout, "expected_env": var,
                "returncode": r.returncode,
                "comparison": comparison,
                "failures": comparison.get("failures", []),
            })
            failed.append({"layout": layout, "failure_list": str(path),
                           "returncode": r.returncode})
    if failed:
        print(json.dumps({"candidate_public_reproduction": "failed",
                          "out_dir": str(out_dir),
                          "failures": failed}, ensure_ascii=False))
        return 1
    print(json.dumps({"candidate_public_reproduction": "ok",
                      "out_dir": str(out_dir),
                      "layouts": [layout for layout, _ in LAYOUTS]},
                     ensure_ascii=False))
    return 0


if __name__ == "__main__":
    sys.exit(main())
