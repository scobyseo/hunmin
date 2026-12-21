#!/usr/bin/env python3
# SPDX-License-Identifier: LGPL-2.1-or-later
"""Assert suggestion-record markers/data are absent from default outputs and personal
data is absent from flagged build/APK outputs (FE25-INGEST-VERIFY / #468).

Default build (`HUNMIN_SUGGESTION_RECORD=OFF`): markers must not appear in any
default binary, Android main class or APK, and no candidate data assets may be
embedded. The flagged build (`HUNMIN_SUGGESTION_RECORD=ON`) is allowed to carry
those markers, but its build/APK outputs must contain no personal data files
(keys/rings/state snapshots/locks) and no candidate data assets.

    tools/check-suggestion-optout.py --build-dir build \
        --android-classes app/build/tmp/kotlin-classes/debug \
        --android-apk-dir app/build/outputs/apk/release
    tools/check-suggestion-optout.py --build-dir build \
        --flagged-build-dir build-on \
        --android-classes app/build/tmp/kotlin-classes/debug \
        --flagged-apk-dir app/build-suggestion/outputs/apk/release
"""
import argparse
import pathlib
import sys
import zipfile

MARKERS = (
    b"HUNMIN_SUGGESTION_RECORD",
    b"suggestion-key",
    b"suggestion-ring",
    b"HUNSUG01",
    b"hunmin_suggestion_ingest",
    b"SuggestionIngestJni",
    b"SuggestionKeyVault",
    b"SuggestionModel",
    # #463 flag-gated FE25 UI/session classes (class descriptors, not the
    # always-generated wiring hook name) and their labels
    b"Lorg/hunmin/ime/SuggestionRecordSettingsUi;",
    b"Lorg/hunmin/ime/SuggestionRecordSession;",
    b"Lorg/hunmin/ime/SuggestionMapping;",
    b"Lorg/hunmin/ime/SuggestionCommandQueue;",
    "입력 제안 기록".encode("utf-8"), "입력 제안 기록 지우기".encode("utf-8"),
)
FORBIDDEN_FILES = (
    "suggestion-key",
    "suggestion-key.deleted",
    "suggestion-ring",
    "suggestion-state-a",
    "suggestion-state-b",
    "suggestion.lock",
)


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


def personal_name(name: str) -> bool:
    base = pathlib.PurePosixPath(name.replace("\\", "/")).name
    return (base in FORBIDDEN_FILES or base.startswith("suggestion-key.tmp")
            or base.startswith("suggestion-state-") and base.endswith((".tmp", ".old")))


def scan_flagged_build(path: pathlib.Path, problems: list[str]) -> int:
    count = 0
    if not path.is_dir():
        problems.append(f"flagged build dir {path} does not exist")
        return 0
    for p in path.rglob("*"):
        if not p.is_file():
            continue
        if personal_name(p.name):
            problems.append(f"{p}: personal suggestion data staged in flagged build output")
        norm = p.as_posix()
        if norm.endswith(("candidate/lexicon.bin", "candidate/meta.json",
                          "candidate/ranking.json")):
            problems.append(f"{p}: candidate data asset staged in flagged build output")
        count += 1
    print(f"ok  : flagged build {path} scanned for staged personal data ({count} file(s))")
    return count


def scan_flagged_apk_dir(adir: pathlib.Path, problems: list[str]) -> int:
    count = 0
    if not adir.is_dir():
        return 0
    for apk in sorted(adir.glob("*.apk")):
        count += 1
        try:
            with zipfile.ZipFile(apk) as zf:
                for name in zf.namelist():
                    if (name.startswith("assets/data/candidate/") or
                            "/candidate/" in name):
                        problems.append(f"{apk.name}: contains candidate data asset {name}")
                    if personal_name(name):
                        problems.append(f"{apk.name}: embeds personal suggestion data {name}")
        except zipfile.BadZipFile:
            problems.append(f"{apk.name}: not a zip APK")
    if count:
        print(f"ok  : flagged APK dir {adir} scanned ({count} apk)")
    return count


def main(argv=None):
    ap = argparse.ArgumentParser()
    ap.add_argument("--build-dir", default="build")
    ap.add_argument("--android-classes", action="append", default=[])
    ap.add_argument("--android-apk-dir", default="")
    ap.add_argument("--flagged-build-dir", action="append", default=[])
    ap.add_argument("--flagged-android-classes", action="append", default=[])
    ap.add_argument("--flagged-apk-dir", action="append", default=[])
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
    elif args.android_classes or args.extra or args.flagged_build_dir:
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
    flagged_scanned = 0
    for d in args.flagged_build_dir:
        flagged_scanned += scan_flagged_build(pathlib.Path(d), problems)
    for d in args.flagged_apk_dir:
        flagged_scanned += scan_flagged_apk_dir(pathlib.Path(d), problems)
    for d in args.flagged_android_classes:
        p = pathlib.Path(d)
        if p.is_dir():
            files = sorted(p.rglob("*.class"))
            marked = 0
            for c in files:
                blob = c.read_bytes()
                if any(m in blob for m in MARKERS):
                    marked += 1
                if personal_name(c.name):
                    problems.append(f"flagged android:{c.name}: personal data class")
            if files and marked == 0:
                problems.append(f"flagged android classes {p}: expected suggestion markers, found none")
            flagged_scanned += len(files)
            print(f"ok  : flagged Android classes {p} scanned ({marked}/{len(files)} marker-bearing)")
    if not scanned and not flagged_scanned and not args.flagged_build_dir and not args.flagged_apk_dir:
        print("FAIL: no default-build binary found to scan", file=sys.stderr)
        return 2
    if problems:
        for p in problems:
            print("FAIL:", p, file=sys.stderr)
        return 1
    print(f"suggestion-optout ok: {scanned} default item(s) clean, "
          f"{flagged_scanned} flagged item(s) free of personal data")
    return 0


if __name__ == "__main__":
    sys.exit(main())
