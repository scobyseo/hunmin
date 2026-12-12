#!/usr/bin/env python3
# SPDX-License-Identifier: LGPL-2.1-or-later
"""Time the Hanja lookup entry points against a built libhunmin.

WHY THIS EXISTS
---------------
docs/OPTIONS-MEASURED.md §HPX-3 prices a prefix search by the cost of one
exact probe. The prefix entry point (FE21, issue #301) repeats that probe once
per syllable of the buffer, so the number a design needs is the measured cost
of the whole walk, not an estimate from the probe.

WHAT IT MEASURES
----------------
  exact    hunmin_suggest_count() on the whole buffer   (the old operation)
  prefix   hunmin_suggest_prefix() on the same buffer   (longest match walk)
  step     hunmin_suggest_step(-1)                      (one shorter match)

Every figure excludes the first call, which loads the tables lazily. It is a
wall-clock mean over N iterations of a fixed buffer set, so it answers "is this
microseconds per F9" and not "how does it scale with corpus size".

Run:  tools/measure-suggest-prefix.py [--lib build/libhunmin.so] [--data libhunmin/data]
"""
import argparse
import ctypes
import os
import sys
import time

BUFFERS = ["대한민국의", "일반적으로", "국가대표팀", "관계자는", "삼국사기", "가화만사성", "수", "본근"]


def load(lib_path):
    lib = ctypes.CDLL(lib_path)
    lib.hunmin_ctx_new.restype = ctypes.c_void_p
    lib.hunmin_ctx_new.argtypes = [ctypes.POINTER(ctypes.c_char_p), ctypes.c_int]
    for name, args in (
        ("hunmin_suggest_count", [ctypes.c_void_p, ctypes.c_char_p]),
        ("hunmin_suggest_prefix", [ctypes.c_void_p, ctypes.c_char_p]),
        ("hunmin_suggest_step", [ctypes.c_void_p, ctypes.c_int]),
    ):
        fn = getattr(lib, name)
        fn.restype = ctypes.c_int
        fn.argtypes = args
    return lib


def main():
    ap = argparse.ArgumentParser(description="Time the Hanja lookup entry points against a built libhunmin.")
    ap.add_argument("--lib", default=os.path.join("build", "libhunmin.so"))
    ap.add_argument("--data", default=os.path.join("libhunmin", "data"))
    ap.add_argument("-n", "--iterations", type=int, default=20000)
    args = ap.parse_args()

    lib = load(args.lib)
    dirs = (ctypes.c_char_p * 1)(args.data.encode())
    ctx = lib.hunmin_ctx_new(dirs, 1)
    if not ctx:
        sys.exit(f"no ctx: {args.data} does not load as a data dir")

    words = [w.encode() for w in BUFFERS]
    for w in words:  # warm the tables and the session
        lib.hunmin_suggest_count(ctx, w)
        lib.hunmin_suggest_prefix(ctx, w)

    def mean_us(fn, n):
        start = time.perf_counter()
        for i in range(n):
            fn(words[i % len(words)])
        return (time.perf_counter() - start) / n * 1e6

    n = args.iterations
    print(f"exact  {mean_us(lambda w: lib.hunmin_suggest_count(ctx, w), n):.2f} us")
    print(f"prefix {mean_us(lambda w: lib.hunmin_suggest_prefix(ctx, w), n):.2f} us")
    print(f"step   {mean_us(lambda w: lib.hunmin_suggest_step(ctx, -1), n // 4):.2f} us")


if __name__ == "__main__":
    main()
