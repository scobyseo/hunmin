#!/usr/bin/env python3
# SPDX-License-Identifier: LGPL-2.1-or-later
"""Prove the spelling of `meta.engine`: <sha>, <sha>-dirty, or unknown.

Docs: docs/trace-spec.md "Personal key log", issue #374.

WHY THIS EXISTS. The value is generated at BUILD time by
tools/gen-build-id.cmake and the four trace producers write it into `meta`.
Three of the spellings are contractual, and two of them are the ones a
convenient implementation gets wrong:

  <sha>          a clean tree, built from that commit
  <sha>-dirty    tracked files modified; the content is not that commit
  unknown        no .git at all (deb/Mingw/chroot builds) -- an honest
                 "cannot say" beats a guess

A dirty build that claims a clean sha lies about its content, and a `unknown`
that is really "the script failed" means an analyser will judge a log it cannot
attribute. This check builds the three trees and reads the header, so the
spelling is asserted rather than described. It also asserts that rerunning on an
unchanged tree does not rewrite the header (the generator's cheap-rebuild
property: an unchanged value must not force every trace TU to recompile).

USAGE
  tools/build-id-check.py
"""
import pathlib
import shutil
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(__file__).resolve().parent.parent
GENERATOR = ROOT / "tools" / "gen-build-id.cmake"

HEADER = """/* Generated at build time by tools/gen-build-id.cmake -- do not edit.
 * The source revision the binaries were built from: a commit sha, <sha>-dirty
 * when the worktree had tracked modifications, or the literal unknown when
 * there is no .git (deb/Mingw/chroot builds). docs/trace-spec.md, issue #374. */
#ifndef HUNMIN_BUILD_ID_H
#define HUNMIN_BUILD_ID_H
#define HUNMIN_BUILD_ID \"{id}\"
#endif
"""


def generate(tree, header):
    result = subprocess.run(
        ["cmake", f"-DSRC_DIR={tree}", f"-DOUT={header}", "-P", str(GENERATOR)],
        capture_output=True, text=True,
    )
    if result.returncode != 0:
        raise SystemExit(f"gen-build-id.cmake failed:\n{result.stdout}{result.stderr}")
    return header.read_text(encoding="utf-8")


def value(text):
    for line in text.splitlines():
        if line.startswith("#define HUNMIN_BUILD_ID "):
            return line.split('"', 2)[1]
    raise AssertionError(f"no HUNMIN_BUILD_ID in:\n{text}")


def git(repo, *args):
    result = subprocess.run(["git", "-C", str(repo), *args],
                            capture_output=True, text=True)
    if result.returncode != 0:
        raise SystemExit(f"git {' '.join(args)} failed: {result.stderr}")
    return result.stdout.strip()


def commit(repo, name, body="x\n"):
    (repo / name).write_text(body, encoding="utf-8")
    git(repo, "add", name)
    git(repo, "-c", "user.email=check@example.invalid",
        "-c", "user.name=build-id-check", "commit", "-q", "-m", name)


def main():
    problems = []
    with tempfile.TemporaryDirectory() as tmp:
        tmp = pathlib.Path(tmp)
        header = tmp / "out" / "hunmin-build-id.h"

        # 1. No .git: unknown, never an empty string or a failure.
        no_git = tmp / "no-git"
        no_git.mkdir()
        got = value(generate(no_git, header))
        if got != "unknown":
            problems.append(f"no .git should be 'unknown', got {got!r}")

        # 2. Clean tree: the full sha.
        repo = tmp / "repo"
        repo.mkdir()
        git(repo, "init", "-q")
        commit(repo, "a.txt")
        sha = git(repo, "rev-parse", "HEAD")
        got = value(generate(repo, header))
        if got != sha:
            problems.append(f"clean tree should be {sha}, got {got!r}")

        # 3. Rerun is a no-op on an unchanged tree.
        before = header.stat().st_mtime_ns
        generate(repo, header)
        if header.stat().st_mtime_ns != before:
            problems.append("an unchanged build id rewrote the header "
                            "(every trace TU would recompile)")

        # 4. Dirty tree: the same sha with -dirty appended.
        (repo / "a.txt").write_text("changed\n", encoding="utf-8")
        got = value(generate(repo, header))
        if got != f"{sha}-dirty":
            problems.append(f"dirty tree should be {sha}-dirty, got {got!r}")

        # 5. The header template is the documented one, not an older shape.
        if header.read_text(encoding="utf-8") != HEADER.format(id=f"{sha}-dirty"):
            problems.append("the generated header does not match the documented shape")

    if problems:
        for problem in problems:
            print(f"FAIL {problem}", file=sys.stderr)
        return 1
    print("build id spellings ok: sha, <sha>-dirty, unknown; unchanged value is a no-op")
    return 0


if __name__ == "__main__":
    sys.exit(main())
