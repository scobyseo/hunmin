#!/usr/bin/env python3
# SPDX-License-Identifier: LGPL-2.1-or-later
"""Measure #339 mixed stem+particle candidates: fixed acceptance cases,
worst-case N=64 split-pass latency (PC), and optional held-out coverage.

The latency scenarios use staged copies of the engine data (temporary root,
never the committed tree) with a scratch Hangul layout whose `a` key is a noop
and `d` key is the literal particle `은`, so a 64-key run `a*63 + d` evaluates
every declared split length with a real stem recognition/source path:

  initial: max_splits=8,  max_suffix_keys=12 (approved initial data values)
  hard:    max_splits=32, max_suffix_keys=32 (schema hard bounds)
  sources: dictionary, compound, user, command (symbol-prefixed `/a...`)

Timing is wall time around the final key's process_key() +
candidate_refresh() on the same fully-typed 64-key word (warm, no prepare/load;
the prefix is retyped before each timed sample), nearest-rank quantiles in
milliseconds. PC targets (docs/DESIGN-CANDIDATE-MODEL.md §7.1): p50 <= 0.5 ms,
p95 <= 2 ms, no single key+refresh > 5 ms. Deferred mixed compute/publish is
timed separately (off-key-path) and is not part of this key-path measurement.

The optional --corpus path is a public JSONL sentence file (`text` field); each
mixed-script token whose suffix is an allow=1 particle row is replayed through
the Latin layer and counted as offered/exact/false-offer. A corpus with zero
mixed-script tokens is reported with its zero denominator, not silently skipped.
"""
import argparse
import collections
import ctypes
import hashlib
import importlib.util
import json
import math
import pathlib
import re
import shutil
import struct
import sys
import tempfile
import time
import unicodedata

ROOT = pathlib.Path(__file__).resolve().parent.parent
MIXED_TOKEN = re.compile(r"^([A-Za-z][A-Za-z0-9._+#/-]*)([\uac00-\ud7a3]+)$")
TARGETS_MS = {"p50": 0.5, "p95": 2.0, "max": 5.0}
SOURCE_KINDS = ("dictionary", "compound", "user", "command")


def sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def write_ko_ends(path, rows):
    rows = sorted(rows, key=lambda r: (r[0].encode(), r[2], r[3]))
    b = bytearray(b"HMRKO001") + struct.pack("<IIII", 1, 0, len(rows), 500000)
    for text, count, allow, cond in rows:
        tb = text.encode("utf-8")
        b += struct.pack("<H", len(tb)) + tb + struct.pack("<I", count)
        b += bytes([allow, cond])
    path.write_bytes(bytes(b))


def write_latin(path, rows):
    rows = sorted(rows, key=lambda r: r[0])
    b = bytearray(b"HMLAT001") + struct.pack("<III", 2, len(rows), 500000)
    for text, count, classes in rows:
        tb = text.encode("ascii")
        b += struct.pack("<H", len(tb)) + tb + struct.pack("<I", count)
        b += bytes([classes])
    path.write_bytes(bytes(b))


def write_scratch_layout(root, new_id):
    src = root / "layouts" / "dubeolsik.json"
    d = json.loads(src.read_text(encoding="utf-8"))
    d["id"] = new_id
    d["keys"]["a"]["plain"] = {"noop": True}
    d["keys"]["a"]["shift"] = {"noop": True}
    d["keys"]["d"]["plain"] = "=" + "\uc740"
    d["keys"]["d"]["shift"] = "=" + "\uc740"
    (root / "layouts" / f"{new_id}.json").write_text(
        json.dumps(d, ensure_ascii=False, indent=1) + "\n",
        encoding="utf-8", newline="\n")


class Engine:
    def __init__(self, libpath):
        self.lib = ctypes.CDLL(str(libpath))
        L = self.lib
        cv, cp = ctypes.c_void_p, ctypes.c_char_p
        sigs = {
            "hunmin_ctx_new": ([ctypes.POINTER(cp), ctypes.c_int], cv),
            "hunmin_ctx_free": ([cv], None),
            "hunmin_buffered_preedit_new": ([cv, cp, cp, ctypes.c_int], cv),
            "hunmin_buffered_preedit_free": ([cv], None),
            "hunmin_buffered_preedit_load_english_shipped": ([cv], ctypes.c_int),
            "hunmin_buffered_preedit_load_user_words": ([cv, cp], ctypes.c_int),
            "hunmin_buffered_preedit_set_option": ([cv, cp, ctypes.c_int], ctypes.c_bool),
            "hunmin_buffered_preedit_toggle_language": ([cv, cv], ctypes.c_int),
            "hunmin_buffered_preedit_language": ([cv], ctypes.c_int),
            "hunmin_buffered_preedit_process_key": ([cv, ctypes.c_uint32,
                                                       ctypes.c_uint32, cv], ctypes.c_int),
            "hunmin_buffered_preedit_reset": ([cv], None),
            "hunmin_buffered_preedit_candidate_refresh": ([cv], ctypes.c_int),
            "hunmin_buffered_preedit_candidate_count": ([cv], ctypes.c_int),
            "hunmin_buffered_preedit_candidate_text": ([cv, ctypes.c_int], cp),
            "hunmin_buffered_preedit_candidate_source_kind": ([cv, ctypes.c_int], cp),
            "hunmin_buffered_preedit_candidate_language": ([cv, ctypes.c_int], cp),
            "hunmin_buffered_preedit_candidate_feature": ([cv, ctypes.c_int, cp],
                                                           ctypes.c_double),
            "hunmin_buffered_preedit_candidate_language": ([cv, ctypes.c_int], cp),
            "hunmin_buffered_preedit_candidate_mixed_pending": ([cv], ctypes.c_int),
            "hunmin_buffered_preedit_candidate_mixed_request_new": (
                [cv, ctypes.POINTER(cv)], ctypes.c_int),
            "hunmin_buffered_preedit_candidate_mixed_request_compute": (
                [cv, ctypes.c_int], ctypes.c_int),
            "hunmin_buffered_preedit_candidate_mixed_prepare_publish": (
                [cv, cv, ctypes.POINTER(cv)], ctypes.c_int),
            "hunmin_buffered_preedit_candidate_mixed_commit_publish": (
                [cv, cv], ctypes.c_uint64),
            "hunmin_buffered_preedit_candidate_mixed_request_release": ([cv], None),
            "hunmin_buffered_preedit_candidate_list_generation": (
                [cv], ctypes.c_uint64),
            "hunmin_text_precompose": ([cp, cp, ctypes.c_size_t], ctypes.c_int),
        }
        for name, (args, res) in sigs.items():
            f = getattr(L, name)
            f.argtypes = args
            f.restype = res

    def ctx(self, data_dir):
        dirs = (ctypes.c_char_p * 1)(
            str(pathlib.Path(data_dir).resolve()).replace("\\", "/").encode())
        c = self.lib.hunmin_ctx_new(dirs, 1)
        if not c:
            raise SystemExit(f"no layouts loaded from {data_dir}")
        return c

    def pre(self, raw):
        out = ctypes.create_string_buffer(len(raw) * 4 + 16)
        self.lib.hunmin_text_precompose(raw, out, len(out))
        return out.value.decode("utf-8")

    def layer(self, ctx, hangul, latin="us-qwerty", surface=1):
        l = self.lib.hunmin_buffered_preedit_new(
            ctx, hangul.encode(), latin.encode(), 0)
        if not l:
            raise SystemExit(f"no layer for {hangul}/{latin}")
        self.lib.hunmin_buffered_preedit_load_english_shipped(l)
        if not self.lib.hunmin_buffered_preedit_set_option(l, b"candidate_surface", surface):
            raise SystemExit("candidate_surface refused")
        if not self.lib.hunmin_buffered_preedit_set_option(l, b"autoswitch", 1):
            raise SystemExit("autoswitch refused")
        self.lib.hunmin_buffered_preedit_toggle_language(l, None)
        return l

    def candidates(self, l):
        out = []
        for i in range(self.lib.hunmin_buffered_preedit_candidate_count(l)):
            t = self.lib.hunmin_buffered_preedit_candidate_text(l, i) or b""
            sk = self.lib.hunmin_buffered_preedit_candidate_source_kind(l, i) or b""
            out.append((self.pre(t), sk.decode("utf-8", "replace")))
        return out

    def mixed_entry_count(self, l):
        n = 0
        for i in range(self.lib.hunmin_buffered_preedit_candidate_count(l)):
            sk = self.lib.hunmin_buffered_preedit_candidate_source_kind(l, i) or b""
            if sk == b"mixed":
                n += 1
        return n


def type_events(eng, l, events):
    for base, shift in events:
        eng.lib.hunmin_buffered_preedit_process_key(l, base, shift, None)


def pump_mixed(eng, l, per_call=64):
    """Drive the deferred mixed pass through owner prepare/commit."""
    if not eng.lib.hunmin_buffered_preedit_candidate_mixed_pending(l):
        return False
    req = ctypes.c_void_p()
    if not eng.lib.hunmin_buffered_preedit_candidate_mixed_request_new(
            l, ctypes.byref(req)) or not req:
        return False
    committed = False
    try:
        rc = 1
        for _ in range(128):
            rc = eng.lib.hunmin_buffered_preedit_candidate_mixed_request_compute(
                req, per_call)
            if rc != 1:
                break
        if rc == 2:
            staged = ctypes.c_void_p()
            if eng.lib.hunmin_buffered_preedit_candidate_mixed_prepare_publish(
                    l, req, ctypes.byref(staged)) and staged:
                committed = eng.lib.hunmin_buffered_preedit_candidate_mixed_commit_publish(
                    l, staged) != 0
    finally:
        eng.lib.hunmin_buffered_preedit_candidate_mixed_request_release(req)
    return committed


def percentile(nearest_rank_list, pct):
    if not nearest_rank_list:
        raise ValueError("percentile needs at least one sample")
    ordered = sorted(nearest_rank_list)
    k = max(1, math.ceil(pct / 100.0 * len(ordered)))
    return ordered[k - 1]


def fixed_cases(eng, data_dir):
    cases = [
        ("sin3-p2-basic", "us-qwerty", "samplejgs", "sample\uc740"),
        ("sin3-p2", "us-qwerty", "samplejgs", "sample\uc740"),
        ("sin3-p2-basic", "us-qwerty", "/quitjgs", "/quit\uc740"),
        ("dubeolsik", "us-qwerty", "godms", "go\uc740"),
        ("dubeolsik", "us-qwerty", "/quitdms", "/quit\uc740"),
    ]
    ctx = eng.ctx(data_dir)
    rows = []
    try:
        for hangul, latin, keys, want in cases:
            l = eng.layer(ctx, hangul, latin)
            try:
                type_events(eng, l, [(ord(c), 0) for c in keys])
                eng.lib.hunmin_buffered_preedit_candidate_refresh(l)
                pump_mixed(eng, l)
                cs = eng.candidates(l)
                idx = next((k for k, (t, _s) in enumerate(cs) if t == want), -1)
                rows.append({
                    "layout": hangul, "latin": latin, "keys": keys,
                    "expected": want, "offered": idx >= 0,
                    "source_kind": cs[idx][1] if idx >= 0 else None,
                    "candidates": [t for t, _s in cs],
                })
            finally:
                eng.lib.hunmin_buffered_preedit_free(l)
    finally:
        eng.lib.hunmin_ctx_free(ctx)
    return rows


def stage_measure_root(data_dir, tmp, source, max_splits, max_suffix_keys):
    root = pathlib.Path(tmp)
    shutil.copytree(data_dir, root, dirs_exist_ok=True)
    write_scratch_layout(root, "zz-hangul-measure")
    ko_path = root / "candidate" / "recognize-ko.bin"
    write_ko_ends(ko_path, [("\uc740", 100, 1, 1)])
    rules_path = root / "candidate" / "recognize-rules.json"
    rules = json.loads(rules_path.read_text(encoding="utf-8"))
    rules["latin"]["word_max_len"] = 64
    rules["latin"]["symbol_suffix_max_len"] = 64
    rules["latin"]["compound_max_len"] = 64
    rules["latin"]["compound_max_parts"] = 2 if source == "compound" else 8
    if source == "dictionary":
        # avoid the compound source shadowing exact dictionary rows
        rules["latin"]["compound_min_part_len"] = 64
    rules["mixed"] = {
        "particle_attachment_classes": ["nominal"],
        "stem_sources": [source],
        "min_stem_len": 2,
        "max_splits": max_splits,
        "max_suffix_keys": max_suffix_keys,
        "max_candidates": 2,
        "min_typed_keys": 3,
        "deferred_max_splits_per_call": 4,
    }
    rules_path.write_text(json.dumps(rules, ensure_ascii=False, indent=1) + "\n",
                          encoding="utf-8", newline="\n")
    ks = list(range(64 - max_suffix_keys, 64))
    latin_rows = []
    user_words = []
    keys = "a" * 63 + "d"
    if source == "dictionary":
        latin_rows = [("a" * k, 10, 1) for k in ks]
    elif source == "compound":
        # two-part compounds: every prefix a*k (k=32..63) -> a*3 + a*(k-3)
        latin_rows = [("a" * l, 5, 1) for l in range(3, 62)]
    elif source == "user":
        user_words = ["a" * k for k in ks]
    elif source == "command":
        keys = "/" + "a" * 62 + "d"
        latin_rows = [("a" * (k - 1), 5, 2) for k in ks]
    write_latin(root / "candidate" / "recognize-latin.bin", latin_rows)
    user_path = root / "user-words.txt"
    if user_words:
        user_path.write_text("\n".join(user_words) + "\n", encoding="utf-8")
    return root, keys, user_path if user_words else None


def _prepare_layer(eng, data_dir, layout, keys, user_path):
    ctx = eng.ctx(data_dir)
    l = eng.layer(ctx, layout)
    if user_path is not None:
        if not eng.lib.hunmin_buffered_preedit_load_user_words(
                l, str(user_path).encode()):
            raise SystemExit("user words did not load")
    type_events(eng, l, [(ord(c), 0) for c in keys])
    return ctx, l


def latency_scenario(eng, data_dir, name, layout, keys, source, max_splits,
                     max_suffix_keys, user_path, exe_root, iterations):
    # Validate the staged scenario produces a mixed candidate, then time the
    # synchronous key path (refresh must never evaluate the mixed split).
    ctx, l = _prepare_layer(eng, data_dir, layout, keys, user_path)
    try:
        eng.lib.hunmin_buffered_preedit_candidate_refresh(l)
        pump_mixed(eng, l)
        cs = eng.candidates(l)
        mixed = [t for t, s in cs if s == "mixed"]
        if not mixed:
            raise SystemExit(f"{name}: no mixed candidate (list={cs})")
        prefix_events = [(ord(c), 0) for c in keys[:-1]]
        final_event = (ord(keys[-1]), 0)
        eng.lib.hunmin_buffered_preedit_reset(l)
        if eng.lib.hunmin_buffered_preedit_language(l) == 0:
            eng.lib.hunmin_buffered_preedit_toggle_language(l, None)
        type_events(eng, l, prefix_events)
        times = []
        pending_seen = 0
        mixed_entries_seen = 0
        for _ in range(iterations):
            eng.lib.hunmin_buffered_preedit_reset(l)
            if eng.lib.hunmin_buffered_preedit_language(l) == 0:
                eng.lib.hunmin_buffered_preedit_toggle_language(l, None)
            type_events(eng, l, prefix_events)
            t0 = time.perf_counter_ns()
            eng.lib.hunmin_buffered_preedit_process_key(
                l, final_event[0], final_event[1], None)
            eng.lib.hunmin_buffered_preedit_candidate_refresh(l)
            t1 = time.perf_counter_ns()
            times.append((t1 - t0) / 1e6)
            if eng.lib.hunmin_buffered_preedit_candidate_mixed_pending(l):
                pending_seen += 1
            mixed_entries_seen += eng.mixed_entry_count(l)
        if pending_seen != iterations:
            raise SystemExit(
                f"{name}: key+refresh created a pending snapshot in only "
                f"{pending_seen}/{iterations} timed samples")
        if mixed_entries_seen != 0:
            raise SystemExit(
                f"{name}: timed refresh exposed {mixed_entries_seen} mixed entries "
                "without the deferred pass")
        eng.lib.hunmin_buffered_preedit_free(l)
    finally:
        eng.lib.hunmin_ctx_free(ctx)
    p50 = percentile(times, 50)
    p90 = percentile(times, 90)
    p95 = percentile(times, 95)
    p99 = percentile(times, 99)
    mx = max(times)
    return {
        "name": name, "layout": layout, "stem_source": source,
        "n_keys": len(keys), "max_splits": max_splits,
        "max_suffix_keys": max_suffix_keys, "iterations": iterations,
        "mixed_examples": mixed[:2],
        "pending_seen": pending_seen,
        "pending_every_sample": pending_seen == iterations,
        "mixed_entries_seen_without_compute": mixed_entries_seen,
        "key_path": "final process_key+candidate_refresh (deferred mixed compute excluded)",
        "latency_ms": {"p50": round(p50, 6), "p90": round(p90, 6),
                       "p95": round(p95, 6), "p99": round(p99, 6),
                       "max": round(mx, 6)},
        "targets_ms": TARGETS_MS,
        "within_target": (p50 <= TARGETS_MS["p50"] and
                          p95 <= TARGETS_MS["p95"] and mx <= TARGETS_MS["max"]),
    }


def latency_workloads(eng, data_dir, iterations):
    results = []
    # Committed initial rules on the real artifact, N=64 keys, no staged data.
    ctx = eng.ctx(data_dir)
    keys = "a" * 63 + "d"
    prefix_events = [(ord(c), 0) for c in keys[:-1]]
    final_event = (ord(keys[-1]), 0)
    try:
        l = eng.layer(ctx, "sin3-p2-basic")
        eng.lib.hunmin_buffered_preedit_reset(l)
        if eng.lib.hunmin_buffered_preedit_language(l) == 0:
            eng.lib.hunmin_buffered_preedit_toggle_language(l, None)
        type_events(eng, l, prefix_events)
        eng.lib.hunmin_buffered_preedit_process_key(
            l, final_event[0], final_event[1], None)
        eng.lib.hunmin_buffered_preedit_candidate_refresh(l)
        times = []
        pending_seen = 0
        mixed_entries_seen = 0
        for _ in range(iterations):
            eng.lib.hunmin_buffered_preedit_reset(l)
            if eng.lib.hunmin_buffered_preedit_language(l) == 0:
                eng.lib.hunmin_buffered_preedit_toggle_language(l, None)
            type_events(eng, l, prefix_events)
            t0 = time.perf_counter_ns()
            eng.lib.hunmin_buffered_preedit_process_key(
                l, final_event[0], final_event[1], None)
            eng.lib.hunmin_buffered_preedit_candidate_refresh(l)
            t1 = time.perf_counter_ns()
            times.append((t1 - t0) / 1e6)
            if eng.lib.hunmin_buffered_preedit_candidate_mixed_pending(l):
                pending_seen += 1
            mixed_entries_seen += eng.mixed_entry_count(l)
        if pending_seen != iterations:
            raise SystemExit(
                "committed_initial_n64: pending snapshot only in "
                f"{pending_seen}/{iterations} timed samples")
        if mixed_entries_seen != 0:
            raise SystemExit(
                "committed_initial_n64: mixed entries exposed before deferred pass")
        eng.lib.hunmin_buffered_preedit_free(l)
    finally:
        eng.lib.hunmin_ctx_free(ctx)
    p50 = percentile(times, 50)
    p95 = percentile(times, 95)
    mx = max(times)
    results.append({
        "name": "committed_initial_n64", "layout": "sin3-p2-basic",
        "stem_source": "real-data", "n_keys": 64, "max_splits": 8,
        "max_suffix_keys": 12, "iterations": iterations, "mixed_examples": [],
        "pending_seen": pending_seen,
        "pending_every_sample": pending_seen == iterations,
        "mixed_entries_seen_without_compute": mixed_entries_seen,
        "key_path": "final process_key+candidate_refresh (deferred mixed compute excluded)",
        "latency_ms": {"p50": round(p50, 6),
                       "p95": round(p95, 6), "max": round(mx, 6)},
        "targets_ms": TARGETS_MS,
        "within_target": (p50 <= TARGETS_MS["p50"] and
                          p95 <= TARGETS_MS["p95"] and mx <= TARGETS_MS["max"]),
    })
    configs = [("initial", 8, 12), ("hard", 32, 32)]
    for cfg, max_splits, max_suffix in configs:
        for source in SOURCE_KINDS:
            with tempfile.TemporaryDirectory(prefix="hunmin-mixed-measure-") as td:
                root, keys, user_path = stage_measure_root(
                    data_dir, td, source, max_splits, max_suffix)
                results.append(latency_scenario(
                    eng, root, f"staged_{cfg}_{source}", "zz-hangul-measure",
                    keys, source, max_splits, max_suffix, user_path, root,
                    iterations))
    return results


def deferred_workloads(eng, data_dir, iterations):
    """Off-key-path measurement: one compute call, cumulative compute, and
    owner prepare+commit with FE25 disabled (no writer). Reported separately
    from key-refresh latency and lat semantics."""
    results = []
    configs = [("initial", 8, 12), ("hard", 32, 32)]
    for cfg, max_splits, max_suffix in configs:
        for source in SOURCE_KINDS:
            with tempfile.TemporaryDirectory(prefix="hunmin-mixed-deferred-") as td:
                root, keys, user_path = stage_measure_root(
                    data_dir, td, source, max_splits, max_suffix)
                ctx, l = _prepare_layer(eng, root, "zz-hangul-measure", keys, user_path)
                try:
                    eng.lib.hunmin_buffered_preedit_candidate_refresh(l)
                    one_call_ms = []
                    full_ms = []
                    publish_ms = []
                    for _ in range(max(1, iterations // 10)):
                        eng.lib.hunmin_buffered_preedit_reset(l)
                        if eng.lib.hunmin_buffered_preedit_language(l) == 0:
                            eng.lib.hunmin_buffered_preedit_toggle_language(l, None)
                        type_events(eng, l, [(ord(c), 0) for c in keys])
                        eng.lib.hunmin_buffered_preedit_candidate_refresh(l)
                        req = ctypes.c_void_p()
                        if not eng.lib.hunmin_buffered_preedit_candidate_mixed_request_new(
                                l, ctypes.byref(req)) or not req:
                            raise SystemExit(f"deferred {cfg}/{source}: no request")
                        try:
                            t0 = time.perf_counter_ns()
                            rc = eng.lib.hunmin_buffered_preedit_candidate_mixed_request_compute(
                                req, 4)
                            t1 = time.perf_counter_ns()
                            one_call_ms.append((t1 - t0) / 1e6)
                            calls = 1
                            while rc == 1 and calls < 64:
                                rc = eng.lib.hunmin_buffered_preedit_candidate_mixed_request_compute(
                                    req, 4)
                                calls += 1
                            t2 = time.perf_counter_ns()
                            full_ms.append((t2 - t0) / 1e6)
                            if rc == 2:
                                staged = ctypes.c_void_p()
                                t3 = time.perf_counter_ns()
                                ok = eng.lib.hunmin_buffered_preedit_candidate_mixed_prepare_publish(
                                    l, req, ctypes.byref(staged))
                                if ok and staged:
                                    eng.lib.hunmin_buffered_preedit_candidate_mixed_commit_publish(
                                        l, staged)
                                t4 = time.perf_counter_ns()
                                if ok:
                                    publish_ms.append((t4 - t3) / 1e6)
                        finally:
                            eng.lib.hunmin_buffered_preedit_candidate_mixed_request_release(req)
                    def stats(xs):
                        return {"n": len(xs),
                                "p50": round(percentile(xs, 50), 6),
                                "p95": round(percentile(xs, 95), 6),
                                "max": round(max(xs), 6)}
                    results.append({
                        "name": f"deferred_{cfg}_{source}",
                        "layout": "zz-hangul-measure", "stem_source": source,
                        "n_keys": len(keys), "max_splits": max_splits,
                        "max_suffix_keys": max_suffix,
                        "per_call_budget": 4,
                        "one_call_ms": stats(one_call_ms),
                        "cumulative_compute_ms": stats(full_ms),
                        "prepare_precommit_commit_ms": stats(publish_ms) if publish_ms else None,
                        "note": "off-key-path compute/prepare/commit with FE25 writer disabled; no worker-to-owner post measured here",
                    })
                finally:
                    eng.lib.hunmin_buffered_preedit_free(l)
                    eng.lib.hunmin_ctx_free(ctx)
    return results


def heldout_coverage(eng, data_dir, corpus, sim, layout="sin3-p2-basic"):
    path = pathlib.Path(corpus)
    if not path.is_file():
        raise SystemExit(f"corpus not found: {corpus}")
    # Particle forms from the committed recognize-ko allow=1 ending rows.
    kb = (pathlib.Path(data_dir) / "candidate" / "recognize-ko.bin").read_bytes()
    nforms, nend = struct.unpack_from("<II", kb, 12)
    off = 24
    for _ in range(nforms):
        ln = struct.unpack_from("<H", kb, off)[0]; off += 2 + ln + 4 + 2
    particles = set()
    for _ in range(nend):
        ln = struct.unpack_from("<H", kb, off)[0]; off += 2
        text = kb[off:off + ln].decode("utf-8"); off += ln
        _cnt = struct.unpack_from("<I", kb, off)[0]; off += 4
        allow = kb[off]; off += 2
        if allow == 1:
            particles.add(text)
    sentences = 0
    tokens = collections.Counter()
    opportunities = collections.Counter()
    for line in path.read_text(encoding="utf-8").splitlines():
        if not line.strip():
            continue
        rec = json.loads(line)
        text = rec.get("text") if isinstance(rec, dict) else None
        if not isinstance(text, str):
            continue
        sentences += 1
        for word in text.split():
            m = MIXED_TOKEN.match(word)
            if not m:
                continue
            stem, suffix = m.group(1), unicodedata.normalize("NFC", m.group(2))
            tokens[(stem, suffix)] += 1
            if suffix in particles:
                opportunities[(stem, suffix)] += 1
    result = {
        "corpus": str(path), "corpus_sha256": sha256(path),
        "layout": layout, "sentences": sentences,
        "mixed_script_tokens": sum(tokens.values()),
        "mixed_script_unique": len(tokens),
        "particle_suffix_tokens": sum(opportunities.values()),
        "particle_suffix_unique": len(opportunities),
        "offered": 0, "exact_matches": 0, "false_offers": 0,
        "note": "suffix vocabulary is the committed allow=1 particle rows; "
                "a zero denominator is reported as observed, not skipped",
    }
    if not opportunities:
        return result
    spec = importlib.util.spec_from_file_location(
        "modes_metrics", ROOT / "tools" / "modes-metrics.py")
    if spec is None or spec.loader is None:
        raise SystemExit("cannot load tools/modes-metrics.py")
    mm = importlib.util.module_from_spec(spec)
    mm.loader.exec_module(mm)
    table = mm.load_keytable(layout, None, pathlib.Path(sim), pathlib.Path(data_dir))
    ctx = eng.ctx(data_dir)
    try:
        l = eng.layer(ctx, layout)
        for (stem, suffix), mult in opportunities.items():
            eng.lib.hunmin_buffered_preedit_reset(l)
            if eng.lib.hunmin_buffered_preedit_language(l) == 0:
                eng.lib.hunmin_buffered_preedit_toggle_language(l, None)
            ev = [(ord(c.lower()), 1 if (c.isascii() and c.isalpha() and c.isupper()) else 0)
                  for c in stem]
            sev, missing = mm.hangul_events(suffix, table["table"], table["literals"])
            if missing:
                continue
            type_events(eng, l, ev + sev)
            eng.lib.hunmin_buffered_preedit_candidate_refresh(l)
            pump_mixed(eng, l)
            cs = eng.candidates(l)
            mixed = [t for t, s in cs if s == "mixed"]
            if mixed:
                result["offered"] += mult
            want = (stem.lower() + suffix)
            if want in mixed:
                result["exact_matches"] += mult
            elif mixed:
                result["false_offers"] += mult
        eng.lib.hunmin_buffered_preedit_free(l)
    finally:
        eng.lib.hunmin_ctx_free(ctx)
    return result


def main():
    ap = argparse.ArgumentParser(description=(__doc__ or "").splitlines()[0])
    ap.add_argument("--lib", default=str(ROOT / "build-mingw" / "libhunmin.dll"))
    ap.add_argument("--data", default=str(ROOT / "libhunmin" / "data"))
    ap.add_argument("--sim", default=str(ROOT / "build-mingw" / "hunmin-sim.exe"),
                    help="hunmin-sim path for key-table probing when --corpus has opportunities")
    ap.add_argument("--corpus")
    ap.add_argument("--iterations", type=int, default=1000)
    ap.add_argument("--out")
    args = ap.parse_args()
    lib = pathlib.Path(args.lib)
    if not lib.is_file():
        raise SystemExit(f"lib not found: {lib} (build first)")
    eng = Engine(lib)
    report = {
        "tool": "tools/mixed-stem-measure.py",
        "lib": str(lib), "lib_sha256": sha256(lib),
        "data": str(pathlib.Path(args.data).resolve()),
        "sim": str(args.sim), "iterations": args.iterations,
        "out": args.out,
        "fixed_cases": fixed_cases(eng, args.data),
        "fixed_coverage": None,
        "worst_case_latency": latency_workloads(eng, args.data, args.iterations),
        "deferred_workloads": deferred_workloads(eng, args.data, args.iterations),
        "data_sizes": {
            "candidate_files_bytes": sum(
                p.stat().st_size for p in (pathlib.Path(args.data) / "candidate").iterdir()
                if p.is_file()),
            "recognize_latin_bytes": (pathlib.Path(args.data) / "candidate" /
                                      "recognize-latin.bin").stat().st_size,
            "en_us_bytes": (pathlib.Path(args.data) / "modes" / "en-US.json").stat().st_size,
        },
    }
    fc = report["fixed_cases"]
    report["fixed_coverage"] = {
        "cases": len(fc), "offered": sum(1 for c in fc if c["offered"]),
        "exact_source_mixed": sum(1 for c in fc if c["offered"] and
                                  c["source_kind"] == "mixed"),
    }
    if args.corpus:
        report["heldout_coverage"] = heldout_coverage(
            eng, args.data, args.corpus, args.sim)
    text = json.dumps(report, ensure_ascii=False, indent=1)
    if args.out:
        pathlib.Path(args.out).write_text(text + "\n", encoding="utf-8",
                                          newline="\n")
    print(text)
    return 0


if __name__ == "__main__":
    sys.exit(main())
