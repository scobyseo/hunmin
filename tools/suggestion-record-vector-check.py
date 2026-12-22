#!/usr/bin/env python3
# SPDX-License-Identifier: LGPL-2.1-or-later
"""Run the C writer vector target and validate the one fixture with the
Python schema contract (FE25 / #428).

    tools/suggestion-record-vector-check.py <suggestion-record-vector binary>
"""
import pathlib
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import suggestion_schema as S  # noqa: E402


def main(argv):
    if len(argv) != 2:
        print("usage: suggestion-record-vector-check.py <suggestion-record-vector binary>", file=sys.stderr)
        return 2
    binary = pathlib.Path(argv[1])
    if not binary.exists():
        print(f"missing target: {binary}", file=sys.stderr)
        return 2
    fixture = ROOT / "tests" / "suggestion" / "vector.json"
    # 1. The C and Kotlin writers declare the same field order as the contract.
    for problem in S.writer_problems(ROOT):
        print("FAIL:", problem, file=sys.stderr)
        return 1
    # 2. The C target must reproduce every byte, HMAC vector, ring case and
    #    negative rejection in the fixture.
    r = subprocess.run([str(binary), str(fixture)], capture_output=True, text=True)
    if r.returncode != 0:
        print(r.stdout, end="")
        print(r.stderr, end="", file=sys.stderr)
        return 1
    # 3. The Python implementation of the same contract must agree as well.
    import json
    data = json.loads(fixture.read_text(encoding="utf-8"))
    key = bytes.fromhex(data["test_key_hex"])
    if S.key_id_hex(key) != data["key_id_hex"]:
        print("FAIL: key_id", file=sys.stderr)
        return 1
    for v in data.get("nf_vectors", []):
        inp = bytes.fromhex(v["input_hex"])
        exp = bytes.fromhex(v["expected_hex"])
        if S.nf_bytes(inp) != exp or S.nf_bytes(exp) != exp:
            print(f"FAIL: Python nf vector {v['name']} differs", file=sys.stderr)
            return 1
    for c in data["cases"]:
        line = S.encode_input(c["input"], key)
        if line != c["expect"]:
            print(f"FAIL: fixture case {c['name']} differs from Python schema",
                  file=sys.stderr)
            return 1
        S.parse_line(line)
    for n in data["negative_cases"]:
        try:
            S.parse_line(n["line"])
            print(f"FAIL: Python accepted negative {n['name']}", file=sys.stderr)
            return 1
        except S.CanonicalError:
            pass
    if data.get("record_fields_v2") != list(S.FIELD_ORDER_V2):
        print("FAIL: record_fields_v2 differs from Python schema", file=sys.stderr)
        return 1
    for c in data.get("v2_cases", []):
        line = S.encode_input(c["input"], key)
        if line != c["expect"]:
            print(f"FAIL: v2 fixture case {c['name']} differs from Python schema",
                  file=sys.stderr)
            return 1
        S.parse_line(line)
    for n in data.get("v2_negative_cases", []):
        try:
            S.parse_line(n["line"])
            print(f"FAIL: Python accepted v2 negative {n['name']}", file=sys.stderr)
            return 1
        except S.CanonicalError:
            pass
    print(f"suggestion-record-vector ok: C + Python + Kotlin field table, "
          f"{len(data['cases'])} v1 cases, {len(data.get('v2_cases', []))} v2 cases, "
          f"{len(data['negative_cases'])} negative cases, "
          f"{len(data.get('v2_negative_cases', []))} v2 negatives")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
