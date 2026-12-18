#!/usr/bin/env bash
# SPDX-License-Identifier: LGPL-2.1-or-later
#
# Tier C Android trace emitter runner.
#
# Reads a .trace.in file, replays it through the Android JNI bridge (host JNI
# shim), and emits the observed trace to stdout.
#
#   tools/android-trace-emit.sh <trace.in>
#
# Exit codes: 0 success, 1 error, 77 skip (no JDK / no host JNI shim / build
# failure in the host-JNI builder).
#
# The emitter is plain Java (tools/android-trace-emit/org/hunmin/ime/) and is
# compiled with the JDK's javac into the build directory. It needs neither
# Gradle, Kotlin, the Android SDK nor the Android unit-test source set: the
# JNI method names are the ones hunmin-jni.c exports for HunminNativeBridge.
# It runs on the HOST (JVM), not on the emulator.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
# The JVM receiving HUNMIN_REPO_ROOT is a native Windows program: an MSYS
# /c/... value fails its existence check (measured: "data not found at
# \c\Workspace\..."). All program arguments below come from ROOT, so convert
# ROOT once, here; POSIX hosts are unaffected.
case "$(uname -s)" in
    MINGW*|MSYS*|CYGWIN*) ROOT="$(cygpath -m "$ROOT")" ;;
esac
HUNMIN_BUILD_DIR="${HUNMIN_BUILD_DIR:-$ROOT/build}"
TRACE_IN_ABS="$(realpath "$1")"

JDK="${JAVA_HOME:-$HOME/toolchains/jdk-17.0.20.1+1}"
case "$(uname -s)" in
    MINGW*|MSYS*|CYGWIN*) JDK="$(cygpath -m "$JDK")" ;;
esac
JAVA_BIN="$JDK/bin/java"
JAVAC_BIN="$JDK/bin/javac"
case "$(uname -s)" in
    MINGW*|MSYS*|CYGWIN*) JAVA_BIN="$JDK/bin/java.exe"; JAVAC_BIN="$JDK/bin/javac.exe" ;;
esac
if [ ! -f "$JAVA_BIN" ] || [ ! -f "$JAVAC_BIN" ]; then
    echo "skip: no JDK at $JDK (export JAVA_HOME)" >&2
    exit 77
fi
export JAVA_HOME="$JDK"
export PATH="$JDK/bin:$PATH"

# Host build of the JNI shim (same as android-unit.sh). HUNMIN_BUILD_DIR
# defaults to build/ and is set by a packaging build (debian/rules) to its own
# dir -- issue #8, measured 2026-10-13.
SHIM="$HUNMIN_BUILD_DIR/libhunjni-host.so"
case "$(uname -s)" in
    MINGW*|MSYS*|CYGWIN*)
        # llvm-mingw keeps the lib/ prefix on Windows shared libraries
        # (measured: build-mingw/ holds libhunmin.dll + libhunmin.dll.a).
        SHIM="$HUNMIN_BUILD_DIR/libhunjni-host.dll"
        ;;
esac
# Build-log to stderr, stdout left clean.
#
# trace-check.py parses this script's ENTIRE stdout as JSONL (it feeds
# proc.stdout straight to load_text_as_records), so a single non-JSON line
# here fails the test. build-host-jni.sh prints its ldd proof and the
# output path to stdout for a human running it by hand, and on a cold
# build/ that text landed in front of TraceEmit's output and every one of
# the fourteen Android conformance tests failed deterministically.
#
# Called UNCONDITIONALLY, not behind `[ ! -f "$SHIM" ]`: build-host-jni.sh's
# shim_is_fresh() skips the compile when the shim is newer than both
# hunmin-jni.c and the real engine, and that check was unreachable while this
# call sat behind the existence test. Measured 2026-11-22 (docs/CI-TIMING.md
# §6) and 2026-12-16 (#375): a stale shim from an older tree failed tier E1
# with UnsatisfiedLinkError on every newly added JNI symbol.
"$ROOT/tools/build-host-jni.sh" >&2 || exit $?

# --- Java trace emitter ----------------------------------------------------
SRC_DIR="$ROOT/tools/android-trace-emit/org/hunmin/ime"
CLASSES="$HUNMIN_BUILD_DIR/android-trace-emit-java"
MARKER="$CLASSES/.stamp"
LOCK="$HUNMIN_BUILD_DIR/android-trace-emit-java.lock"

java_is_fresh() {
    [ -f "$MARKER" ] || return 1
    [ -z "$(find "$SRC_DIR" -name '*.java' -newer "$MARKER" -print -quit 2>/dev/null)" ]
}

compile_java() {
    local tmp="$CLASSES.tmp.$$"
    rm -rf "$tmp"
    mkdir -p "$tmp"
    "$JAVAC_BIN" -encoding UTF-8 -d "$tmp" \
        "$SRC_DIR/HunminNativeBridge.java" "$SRC_DIR/TraceEmit.java" >&2 || {
        rm -rf "$tmp"
        return 1
    }
    rm -rf "$CLASSES"
    mv "$tmp" "$CLASSES"
    : > "$MARKER"
}

if ! java_is_fresh; then
    mkdir -p "$HUNMIN_BUILD_DIR"
    if command -v flock >/dev/null 2>&1; then
        exec {lockfd}>"$LOCK"
        flock "$lockfd"
        if ! java_is_fresh; then compile_java || { flock -u "$lockfd"; exit 1; }; fi
        flock -u "$lockfd"
        exec {lockfd}>&-
    else
        waited=0
        while ! mkdir "$LOCK" 2>/dev/null; do
            waited=$((waited + 1))
            [ "$waited" -ge 120 ] && break
            sleep 1
        done
        if ! java_is_fresh; then compile_java || { rmdir "$LOCK" 2>/dev/null || true; exit 1; }; fi
        rmdir "$LOCK" 2>/dev/null || true
    fi
fi

if [ ! -f "$CLASSES/org/hunmin/ime/TraceEmit.class" ]; then
    echo "trace-emit: Java emitter classes are missing at $CLASSES" >&2
    exit 1
fi

# On Windows the JVM loader must resolve the shim's dependent engine DLL;
# putting the build dir on PATH does that for a native child of this bash.
# The entry must be the MSYS form (a C:/... entry is split at the drive colon
# when the list is converted for the child), and a multi-config tree keeps the
# DLL under the per-config dir, so those join too when present.
case "$(uname -s)" in
    MINGW*|MSYS*|CYGWIN*)
        export PATH="$(cygpath -u "$HUNMIN_BUILD_DIR"):$PATH"
        for d in "$HUNMIN_BUILD_DIR/Release" "$HUNMIN_BUILD_DIR/Debug"; do
            if [ -f "$d/libhunmin.dll" ] || [ -f "$d/hunmin.dll" ]; then
                export PATH="$(cygpath -u "$d"):$PATH"
            fi
        done
        ;;
esac

# The stdout encoding is pinned because the JVM does not inherit a UTF-8 locale
# the way CPython does. Under debian/rules' `export LC_ALL=C` (measured in the
# obj-x86_64-linux-gnu build tree, all 14 Android conformance cases) Java 17's
# default stdout charset is US-ASCII and every Korean preedit became '?': the
# JSON still parsed -- that half of the cold-build failure was build-host-jni.sh
# leaking its ldd proof into stdout -- but the values were destroyed. Both
# properties: file.encoding covers older code paths, stdout.encoding covers the
# PrintStream itself (18+ ignore sun.*, 17 knows only sun.stdout.encoding).
HUNMIN_JNI_LIB="$SHIM" HUNMIN_REPO_ROOT="$ROOT" \
    exec "$JDK/bin/java" -Dfile.encoding=UTF-8 \
    -Dsun.stdout.encoding=UTF-8 -Dstdout.encoding=UTF-8 \
    -cp "$CLASSES" org.hunmin.ime.TraceEmit "$TRACE_IN_ABS"
