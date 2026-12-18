#!/usr/bin/env python3
# SPDX-License-Identifier: LGPL-2.1-or-later
"""The builds-android guard: assembleDebug and the tier-C classpath in ONE Gradle call.

Before this script, the linux CI job paid two Gradle invocations per run:
tools/android-trace-emit.sh ran :app:printTraceEmitClasspath for the first
tier-C Android test, and the builds-android ctest test ran assembleDebug later.
The second invocation starts another Gradle configuration/daemon cycle for
almost the same task graph (measured 2026-12-19, issue #410).

This script runs one Gradle invocation with both tasks, using
printTraceEmitClasspath's optional -PtraceEmitClasspathOut= path (see
frontends/android/app/build.gradle.kts) so build output cannot contaminate the
classpath file. tools/android-trace-emit.sh then finds its normal classpath
cache fresh and runs java without consulting Gradle.
"""
from __future__ import annotations

import argparse
import os
import pathlib
import subprocess
import sys

try:
    from _common import ROOT
except ImportError:
    ROOT = pathlib.Path(__file__).resolve().parents[1]


def main() -> int:
    ap = argparse.ArgumentParser(description=(__doc__ or "").splitlines()[0])
    ap.add_argument("--cache", type=pathlib.Path,
                    help="where android-trace-emit.sh reads the classpath "
                         "(default: <HUNMIN_BUILD_DIR>/android-trace-emit-classpath.txt)")
    args = ap.parse_args()
    build_dir = pathlib.Path(os.environ.get("HUNMIN_BUILD_DIR") or ROOT / "build")
    cache = args.cache or (build_dir / "android-trace-emit-classpath.txt")
    cache = pathlib.Path(cache)
    cache.parent.mkdir(parents=True, exist_ok=True)
    tmp = pathlib.Path(str(cache) + ".tmp")
    if tmp.exists():
        tmp.unlink()
    android = ROOT / "frontends" / "android"
    if os.name == "nt":
        gradlew = [os.environ.get("COMSPEC", "cmd.exe"), "/c", "gradlew.bat"]
    else:
        gradlew = ["./gradlew"]
    cmd = gradlew + [
        "--no-daemon", "--quiet",
        f"-PtraceEmitClasspathOut={tmp}",
        ":app:assembleDebug", ":app:printTraceEmitClasspath",
    ]
    proc = subprocess.run(cmd, cwd=android)
    if proc.returncode != 0:
        try:
            tmp.unlink()
        except OSError:
            pass
        return proc.returncode
    if not tmp.is_file() or tmp.stat().st_size == 0:
        print(f"builds-android: Gradle did not write the classpath cache at {tmp}",
              file=sys.stderr)
        return 1
    os.replace(tmp, cache)
    return 0


if __name__ == "__main__":
    sys.exit(main())
