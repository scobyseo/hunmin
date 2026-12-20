#!/usr/bin/env python3
# SPDX-License-Identifier: LGPL-2.1-or-later
"""Assert the default build carries no suggestion-record code/markers.

The build flag HUNMIN_SUGGESTION_RECORD is OFF by default; the writer/key/ring/state
sources and their marker strings must be compiled out, like HUNMIN_TRACE
(tools/check-trace-optout.py is the sibling check). The flagged behaviour --
switch OFF and secure fields create no directory/key/ring/state -- is asserted
by ctest suggestion-ring-test and the Android SuggestionRecordWriterTest.

    tools/check-suggestion-optout.py --build-dir build [extra binaries...]
"""
import argparse
import pathlib
import sys
import zipfile

MARKERS = (b"HUNMIN_SUGGESTION_RECORD", b"suggestion-key", b"suggestion-ring", b"HUNSUG01",
           b"hunmin_suggestion_ingest", b"SuggestionIngestJni",
           # #463 flag-gated FE25 UI/session classes (class descriptors, not
           # the always-generated wiring hook name) and their labels
           b"Lorg/hunmin/ime/SuggestionRecordSettingsUi;",
           b"Lorg/hunmin/ime/SuggestionRecordSession;",
           b"Lorg/hunmin/ime/SuggestionMapping;",
           b"Lorg/hunmin/ime/SuggestionCommandQueue;",
           "입력 제안 기록".encode("utf-8"), "입력 제안 기록 지우기".encode("utf-8"))


def scan(path: pathlib.Path, problems: list[str]) -> None:
    try:
        blob = path.read_bytes()
    except OSError as exc:
        problems.append(f"{path}: could not read ({exc})")
        return
    hits = [m.decode() for m in MARKERS if m in blob]
    if hits:
        problems.append(f"{path.name}: contains suggestion-record markers {hits}")
    else:
        print(f"ok  : {path.name} carries no suggestion-record code")


def scan_bytes(label: str, blob: bytes, problems: list[str]) -> None:
    hits = [m.decode() for m in MARKERS if m in blob]
    if hits:
        problems.append(f"{label}: contains suggestion-record markers {hits}")
    else:
        print(f"ok  : {label} carries no suggestion-record code")


def main(argv=None):
    ap = argparse.ArgumentParser()
    ap.add_argument("--build-dir", default="build")
    ap.add_argument("--android-classes", action="append", default=[])
    ap.add_argument("--android-apk-dir", default="")
    ap.add_argument("extra", nargs="*")
    args = ap.parse_args(argv)
    build = pathlib.Path(args.build_dir)
    problems: list[str] = []
    scanned = 0
    if build.is_dir():
        targets = []
        for pat in ("libhunmin*.dll", "libhunmin*.so*", "libhunmin*.a",
                    "libhunjni*.dll", "libhunjni*.so*", "libhunjni*.a",
                    "hunmin-tsf*.dll", "libhunmin_tsf*", "hunmin_addon*.so",
                    "hunmin-ibus*"):
            targets.extend(sorted(build.glob(pat)))
        targets.extend(pathlib.Path(e) for e in args.extra)
        for t in targets:
            if t.is_file():
                scan(t, problems)
                scanned += 1
    elif args.android_classes or args.extra:
        pass
    else:
        print(f"FAIL: build dir {build} does not exist", file=sys.stderr)
        return 2
    android_seen = False
    for d in args.android_classes:
        p = pathlib.Path(d)
        if p.is_dir():
            files = sorted(p.rglob("*.class"))
            if files:
                android_seen = True
                for c in files:
                    scan_bytes(f"android:{c.name}", c.read_bytes(), problems)
                    scanned += 1
    if args.android_apk_dir:
        adir = pathlib.Path(args.android_apk_dir)
        if adir.is_dir():
            for apk in sorted(adir.glob("*.apk")):
                android_seen = True
                try:
                    with zipfile.ZipFile(apk) as zf:
                        for name in zf.namelist():
                            if name.endswith(".dex") or name.endswith(".so"):
                                scan_bytes(f"{apk.name}:{name}", zf.read(name), problems)
                                scanned += 1
                            if (name.startswith("assets/data/candidate/") or
                                    "/candidate/" in name):
                                problems.append(f"{apk.name}: contains candidate data asset {name}")
                except zipfile.BadZipFile:
                    problems.append(f"{apk.name}: not a zip APK")
    if args.android_classes or args.android_apk_dir:
        if not android_seen:
            print("skip: Android main classes/APK not built yet", file=sys.stderr)
            return 77
    if not scanned:
        print("FAIL: no default-build binary found to scan", file=sys.stderr)
        return 2
    if problems:
        for p in problems:
            print("FAIL:", p, file=sys.stderr)
        return 1
    print(f"suggestion-optout ok: {scanned} default binary/class/APK item(s) clean")
    return 0


if __name__ == "__main__":
    sys.exit(main())
