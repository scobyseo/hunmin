#!/usr/bin/env python3
# SPDX-License-Identifier: LGPL-2.1-or-later
"""Compare the shared trace-dialect writer's bytes with the one vector.

Docs: docs/trace-spec.md "Personal key log", issue #374.

The vector (tests/trace/dialect-vector.jsonl) is the expected line set: a meta
line with every field, a press with every optional event field, a declined key
with none, a string carrying all four escape kinds, and a flush. The renderer
(libhunmin/tests/trace-dialect-vector.c) passes fixed values through
frontends/common/trace/trace_dialect.c, the one C/C++ writer three frontends
call. A field reordered, renamed, dropped, or an escaper weakened changes the
bytes and this fails -- that is the point: the three sinks no longer each carry
a copy of the dialect to disagree with.

The Android recorder is the one writer for Kotlin; its own unit test asserts
the same field set and order (frontends/android/.../HunminTraceRecorderTest.kt)
rather than sharing this byte vector, because its meta carries a platform value
and a build id that are not this vector's.

USAGE
  tools/trace-dialect-vector.py build/trace-dialect-vector
"""
import difflib
import json
import pathlib
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
VECTOR = ROOT / "tests" / "trace" / "dialect-vector.jsonl"


def main(argv):
    if len(argv) != 2:
        print((__doc__ or "").strip().splitlines()[-1], file=sys.stderr)
        return 2
    renderer = pathlib.Path(argv[1])
    if not renderer.exists():
        print(f"renderer not found: {renderer}", file=sys.stderr)
        return 2

    expected = VECTOR.read_text(encoding="utf-8")
    for number, line in enumerate(expected.splitlines(), 1):
        try:
            json.loads(line)
        except json.JSONDecodeError as exc:
            print(f"vector line {number} is not JSON: {exc}", file=sys.stderr)
            return 2

    result = subprocess.run([str(renderer)], capture_output=True, text=True)
    if result.returncode != 0:
        print(f"renderer failed ({result.returncode}): {result.stderr}", file=sys.stderr)
        return 2
    actual = result.stdout

    if actual != expected:
        print("the shared trace-dialect writer's bytes differ from the vector:",
              file=sys.stderr)
        for line in difflib.unified_diff(
                expected.splitlines(), actual.splitlines(),
                fromfile="tests/trace/dialect-vector.jsonl",
                tofile=str(renderer), lineterm=""):
            print("  " + line, file=sys.stderr)
        return 1

    print(f"trace dialect vector ok: {len(expected.splitlines())} lines, byte-for-byte")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
