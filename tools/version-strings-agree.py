#!/usr/bin/env python3
# SPDX-License-Identifier: LGPL-2.1-or-later
"""Check that every home of the release version agrees with project(VERSION).

Docs: docs/SPEC-RELEASE.md REL15, issue #374.

THE ONE SOURCE. The root `CMakeLists.txt` line

    project(hunmin LANGUAGES C VERSION x.y.z)

is the only place the release version is written. Everything else is derived:

  hunmin_version_string()      libhunmin/src/version.c -> generated hunmin-version.h
  Android versionName/code     frontends/android/app/build.gradle.kts parses the line
  Windows installer            tools/build-windows-installer.{sh,py} parse the line
  release tag/asset names      tools/release-<version>.sh derives VERSION, TAG=$VERSION
  release notes path           docs/release-notes/<version>.md

A DERIVED HOME THAT IS EDITED BY HAND IS THE DEFECT. Before issue #374 the tree
carried seven homes and two of them disagreed (hunmin_version_string() said
"0.1.0" while CMake said 0.3.0), and no test noticed because nothing compared
them. This checker is the comparison: a version bump in CMakeLists.txt alone is
red until debian/changelog agrees, and a hard-coded literal reappearing in a
derived home is red immediately.

WHAT IT CANNOT CHECK. A release-notes file that does not exist yet is reported
as a warning, not a failure: the version can be bumped before the notes are
written, and the release script's own preconditions already refuse to publish
without them. Historical release scripts (release-0.1.sh, release-0.2.sh) are
records of past releases, not homes of the current version, and are skipped.

USAGE
  tools/version-strings-agree.py            # check; exit 1 on a disagreement
  tools/version-strings-agree.py --print    # print project(VERSION), for scripts
"""
import argparse
import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent


def project_version(root=ROOT):
    text = (root / "CMakeLists.txt").read_text(encoding="utf-8")
    match = re.search(
        r"project\(\s*hunmin\b[^)]*\bVERSION\s+([0-9]+\.[0-9]+\.[0-9]+)", text
    )
    if not match:
        raise SystemExit(
            f"{root / 'CMakeLists.txt'}: no project(hunmin ... VERSION x.y.z) line"
        )
    return match.group(1)


def check(root=ROOT):
    """Return (problems, warnings, rows). A problem is a disagreement."""
    version = project_version(root)
    problems, warnings, rows = [], [], []

    def row(home, value, ok):
        rows.append((home, value, ok))
        if not ok:
            problems.append(f"{home}: {value} (project version is {version})")

    # debian/changelog: the one home that cannot be generated, so it is the
    # home a bump forgets. Its top entry must name the project version.
    changelog = root / "debian" / "changelog"
    if not changelog.exists():
        problems.append("debian/changelog: missing")
    else:
        first = next(
            (line for line in changelog.read_text(encoding="utf-8").splitlines()
             if line.strip() and not line.startswith("#")),
            "",
        )
        match = re.match(r"^hunmin \(([0-9]+\.[0-9]+\.[0-9]+)[^)]*\)", first)
        row("debian/changelog", match.group(1) if match else first[:80],
            bool(match) and match.group(1) == version)

    # The generated C header, when a build directory is available. Its absence
    # is not a problem: the check runs before the first configure in CI too.
    for build in (root / "build", root / "build-msvc", root / "build-oracle"):
        header = build / "generated" / "hunmin-version.h"
        if header.exists():
            match = re.search(r'#define HUNMIN_VERSION_STRING "([^"]*)"',
                              header.read_text(encoding="utf-8"))
            row(str(header.relative_to(root)),
                match.group(1) if match else "no HUNMIN_VERSION_STRING",
                bool(match) and match.group(1) == version)
            break

    # A literal version in a derived home is the drift this exists to prevent.
    # Match ASSIGNMENTS only: comments carry dated examples (hunmin-0.3.0.apk)
    # and those are documentation, not a second home.
    gradle = root / "frontends" / "android" / "app" / "build.gradle.kts"
    gradle_text = gradle.read_text(encoding="utf-8") if gradle.exists() else ""
    gradle_literal = re.search(
        r'versionName\s*=\s*"|versionCode\s*=\s*[0-9]+', gradle_text
    )
    row("frontends/android/app/build.gradle.kts",
        "literal versionName/versionCode" if gradle_literal else "derives",
        not gradle_literal)

    for name in ("tools/build-windows-installer.sh", "tools/build-windows-installer.py"):
        path = root / name
        text = path.read_text(encoding="utf-8") if path.exists() else ""
        install_literal = re.search(
            r'^\s*APP_VERSION\s*=\s*["\']?[0-9]', text, re.MULTILINE
        )
        row(name, "literal APP_VERSION" if install_literal else "derives",
            bool(text) and not install_literal)

    # The release script for THIS version, when it exists. Older release-*.sh
    # files are historical records of releases that already happened. The file
    # drops the patch digit (release-0.3.sh serves 0.3.0), so both names count.
    major_minor = ".".join(version.split(".")[:2])
    release = next(
        (root / "tools" / name
         for name in (f"release-{version}.sh", f"release-{major_minor}.sh")
         if (root / "tools" / name).exists()),
        None,
    )
    if release is not None:
        text = release.read_text(encoding="utf-8")
        release_literal = re.search(
            r'^\s*(?:VERSION|TAG)\s*=\s*["\']?[0-9]', text, re.MULTILINE
        )
        row(str(release.relative_to(root)),
            "literal VERSION/TAG" if release_literal else "derives",
            not release_literal)
    else:
        warnings.append(
            f"tools/release-{major_minor}.sh: absent (not needed until this version is released)"
        )

    notes = root / "docs" / "release-notes" / f"{version}.md"
    if notes.exists():
        row(str(notes.relative_to(root)), "exists", True)
    else:
        warnings.append(f"{notes.relative_to(root)}: absent (write it before tagging)")

    # The C literal that was wrong for months cannot come back.
    c_source = (root / "libhunmin" / "src" / "version.c").read_text(encoding="utf-8")
    row("libhunmin/src/version.c",
        "literal version string" if re.search(r'return\s+"[0-9]+\.[0-9]+\.[0-9]+"', c_source)
        else "returns HUNMIN_VERSION_STRING",
        not re.search(r'return\s+"[0-9]+\.[0-9]+\.[0-9]+"', c_source))

    return version, problems, warnings, rows


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--print", action="store_true", dest="print_version",
                        help="print project(VERSION) and exit; no check")
    parser.add_argument("--root", type=pathlib.Path, default=ROOT)
    args = parser.parse_args(argv)

    if args.print_version:
        print(project_version(args.root))
        return 0

    version, problems, warnings, rows = check(args.root)
    print(f"project version: {version}")
    for home, value, ok in rows:
        print(f"  {'ok  ' if ok else 'FAIL'} {home}: {value}")
    for warning in warnings:
        print(f"  warn {warning}")
    if problems:
        print(f"\n{len(problems)} disagreement(s): bump debian/changelog with "
              f"project(VERSION), and derive -- do not type -- the other homes.", file=sys.stderr)
        return 1
    print("\nall version homes agree")
    return 0


if __name__ == "__main__":
    sys.exit(main())
