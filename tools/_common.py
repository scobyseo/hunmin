#!/usr/bin/env python3
# SPDX-License-Identifier: LGPL-2.1-or-later
"""Shared helpers for standalone tools under tools/.

Issue #272 Phase 2: reduce duplicated ROOT/runner patterns while keeping each
tool runnable as `python tools/<tool>.py` (sibling imports). Registered
filenames and module-level anchors required by tests/CMake stay in place.

This module is additive; tools migrate here incrementally.
"""
from __future__ import annotations

import os
import pathlib
import subprocess
from typing import Sequence

ROOT = pathlib.Path(__file__).resolve().parents[1]
DEFAULT_DATA = ROOT / "libhunmin" / "data"
DEFAULT_SIM = ROOT / "build" / "hunmin-sim"
UTF8 = "utf-8"

_SOURCE_CMAKE_CACHE: dict[str, list[tuple[str, str]]] = {}


def source_cmake_files(root: str | pathlib.Path | None = None) -> list[tuple[str, str]]:
    """(repo-relative path, text) for every source CMakeLists.txt and cmake/*.cmake.

    Cached per root for the process. Recursive glob(**/CMakeLists.txt) costs ~1.75 s
    per call on a Windows checkout because it descends build*; callers used to run it
    once per lookup (docs-lint 39 calls / 54 s, req-map 65 calls / 76 s, measured
    2026-12-18). Pruned os.walk is ~40 ms once.
    """
    rootp = pathlib.Path(root or ROOT)
    key = str(rootp)
    if key in _SOURCE_CMAKE_CACHE:
        return _SOURCE_CMAKE_CACHE[key]
    files: list[tuple[str, str]] = []
    for dp, dns, fns in os.walk(rootp):
        dns[:] = [d for d in dns if d != ".git" and not d.startswith("build") and d not in ("node_modules", ".venv")]
        relbase = os.path.relpath(dp, rootp).replace(os.sep, "/")
        if relbase == ".":
            relbase = ""
        for f in fns:
            if f == "CMakeLists.txt" or (relbase == "cmake" and f.endswith(".cmake")):
                full = os.path.join(dp, f)
                rel = os.path.relpath(full, rootp).replace(os.sep, "/")
                try:
                    text = open(full, encoding="utf-8", errors="replace").read()
                except OSError:
                    continue
                files.append((rel, text))
    files.sort(key=lambda item: item[0])
    _SOURCE_CMAKE_CACHE[key] = files
    return files


def sim_path(explicit: str | pathlib.Path | None = None) -> pathlib.Path:
    """Resolve hunmin-sim path: explicit arg, else in-tree build default."""
    return pathlib.Path(explicit) if explicit else DEFAULT_SIM


def run_sim(args: Sequence[str], *, sim: str | pathlib.Path | None = None,
            check: bool = True, text: bool = True, **kwargs) -> subprocess.CompletedProcess:
    """Run hunmin-sim with common defaults."""
    cmd = [str(sim_path(sim)), *[str(a) for a in args]]
    return subprocess.run(cmd, check=check, text=text, capture_output=True, **kwargs)


def write_lf(path: pathlib.Path, text: str) -> None:
    """Write UTF-8 with LF on every host (see tools/_hostcompat.py)."""
    path.write_bytes(text.replace("\r\n", "\n").encode(UTF8))


def native_tools_path(explicit: str | pathlib.Path | None = None,
                      sim: str | pathlib.Path | None = None) -> pathlib.Path | None:
    """Locate the Rust hunmin-tools binary (issue #408).

    Order: explicit argument, HUNMIN_TOOLS_BIN, beside hunmin-sim (the build dir
    the test passes), then <repo>/build. Returns None so callers can print a
    named skip (rc 77) instead of a green run that measured nothing.
    """
    names = ("hunmin-tools.exe", "hunmin-tools") if os.name == "nt" else ("hunmin-tools", "hunmin-tools.exe")
    candidates: list[pathlib.Path] = []
    if explicit is not None:
        p = pathlib.Path(explicit)
        return p if p.is_file() else None
    env = os.environ.get("HUNMIN_TOOLS_BIN")
    if env:
        candidates.append(pathlib.Path(env))
    if sim:
        parent = pathlib.Path(sim).parent
        candidates.extend(parent / n for n in names)
    candidates.extend(ROOT / "build" / n for n in names)
    for c in candidates:
        if c.is_file():
            return c
    return None
