#!/usr/bin/env python3
# SPDX-License-Identifier: LGPL-2.1-or-later
"""Assert the default build carries no offer-record code/markers.

The build flag HUNMIN_OFFER_RECORD is OFF by default; the writer/key/ring/state
sources and their marker strings must be compiled out, like HUNMIN_TRACE
(tools/check-trace-optout.py is the sibling check). The flagged behaviour --
switch OFF and secure fields create no directory/key/ring/state -- is asserted
by ctest offer-ring-test and the Android OfferRecordWriterTest.

    tools/check-offer-optout.py --build-dir build [extra binaries...]
"""
import argparse
import pathlib
import sys

MARKERS = (b"HUNMIN_OFFER_RECORD", b"offer-key", b"offer-ring", b"HUNROF01")


def scan(path: pathlib.Path, problems: list[str]) -> None:
    try:
        blob = path.read_bytes()
    except OSError as exc:
        problems.append(f"{path}: could not read ({exc})")
        return
    hits = [m.decode() for m in MARKERS if m in blob]
    if hits:
        problems.append(f"{path.name}: contains offer-record markers {hits}")
    else:
        print(f"ok  : {path.name} carries no offer-record code")


def main(argv=None):
    ap = argparse.ArgumentParser()
    ap.add_argument("--build-dir", default="build")
    ap.add_argument("extra", nargs="*")
    args = ap.parse_args(argv)
    build = pathlib.Path(args.build_dir)
    if not build.is_dir():
        print(f"FAIL: build dir {build} does not exist", file=sys.stderr)
        return 2
    targets = []
    for pat in ("libhunmin*.dll", "libhunmin*.so*", "libhunmin*.a",
                "hunmin-tsf*.dll", "libhunmin_tsf*", "hunmin_addon*.so",
                "hunmin-ibus*"):
        targets.extend(sorted(build.glob(pat)))
    targets.extend(pathlib.Path(e) for e in args.extra)
    if not targets:
        print("FAIL: no default-build binary found to scan", file=sys.stderr)
        return 2
    problems: list[str] = []
    for t in targets:
        if t.is_file():
            scan(t, problems)
    if problems:
        for p in problems:
            print("FAIL:", p, file=sys.stderr)
        return 1
    print(f"offer-optout ok: {len(targets)} default binary/binaries clean")
    return 0


if __name__ == "__main__":
    sys.exit(main())
