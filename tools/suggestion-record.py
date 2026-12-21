#!/usr/bin/env python3
# SPDX-License-Identifier: LGPL-2.1-or-later
"""The one count-only reader for the shared candidate suggestion record (FE25).

Design: docs/DESIGN-SUGGESTION-RECORD.md §4 (approved revision 3), issue #428.

Usage:
  tools/suggestion-record.py --ring <path> [--key-log <path>] [--json] [--out <dir>]
  tools/suggestion-record.py --selfcheck

It never prints text, tokens, session ids, paths, timestamps (beyond
quantiles), or key ids. `--out` writes report.json and tool-written meta.json
with provenance (source, method, exclusions, limits).
"""
from __future__ import annotations

import argparse
import hashlib
import json
import pathlib
import re
import struct
import sys
import tempfile
import zlib

ROOT = pathlib.Path(__file__).resolve().parent.parent
sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import suggestion_schema as S  # noqa: E402

TOOL_VERSION = "1"
SOURCE = "tools/suggestion-record.py"
SESSION_RE = re.compile(r"\d{4}-\d{2}-\d{2}T\d{2}:\d{2}:\d{2}Z")
HEX32_RE = re.compile(r"(?<![0-9a-f])[0-9a-f]{32}(?![0-9a-f])")


class NewerSchemaError(Exception):
    pass


def _quantiles(values):
    if not values:
        return {"count": 0}
    xs = sorted(values)
    def q(p):
        idx = min(len(xs) - 1, max(0, int(round((len(xs) - 1) * p))))
        return xs[idx]
    return {
        "count": len(xs), "min": xs[0], "p50": q(0.50),
        "p90": q(0.90), "p99": q(0.99), "max": xs[-1],
    }


def _ring_geometry(size: int) -> tuple[int, int]:
    if size == S.RING_FILE_BYTES:
        return S.RING_SCHEMA, S.RING_SLOTS
    if size == S.RING_LEGACY_FILE_BYTES:
        return S.RING_LEGACY_SCHEMA, S.RING_LEGACY_SLOTS
    raise ValueError("bad ring size")


def _read_ring_bytes(path):
    data = pathlib.Path(path).read_bytes()
    _ring_geometry(len(data))
    return data


def _decode_headers(data):
    """Return (header dict, primary pos, recovered, saw_newer)."""
    file_schema, slot_count = _ring_geometry(len(data))
    hdrs = []
    for i, off in enumerate(S.RING_HEADER_OFFSETS):
        if data[off:off + 8] == S.RING_MAGIC:
            schema = struct.unpack_from("<H", data, off + 8)[0]
            if schema > S.RING_SCHEMA:
                raise NewerSchemaError("newer ring schema")
        h = S.unpack_header(data[off:off + 128])
        if h is not None:
            if h["schema"] > S.RING_SCHEMA:
                raise NewerSchemaError("newer ring schema")
            if h["schema"] == file_schema:
                h["pos"] = i
                hdrs.append(h)
            # an older/different-schema header is not this image's header
    if hdrs:
        hdrs.sort(key=lambda h: h["generation"])
        return hdrs[-1], hdrs[-1]["pos"], False, False
    # Both headers failed: scan valid slots with key_id unknown; use slot ki.
    key_id = None
    best = None
    for idx in range(slot_count):
        off = 256 + idx * S.RING_SLOT_BYTES
        slot = data[off:off + S.RING_SLOT_BYTES]
        if slot == b"\x00" * S.RING_SLOT_BYTES:
            continue
        if slot[0:1] != b"{" or slot[S.RING_SLOT_DATA] != 0x0A:
            continue
        try:
            rec = S.parse_line(slot[0:S.RING_SLOT_DATA])
        except S.CanonicalError:
            continue
        if rec["seq"] < 1 or ((rec["seq"] - 1) % slot_count) != idx:
            continue
        if key_id is None:
            key_id = bytes.fromhex(rec["ki"])
        if rec["ki"] != key_id.hex():
            continue
        if best is None or rec["seq"] > best:
            best = rec["seq"]
    if best is None:
        return None, 0, False, False
    hdr = {
        "schema": file_schema, "generation": 1, "write_seq": best,
        "ingest_seq": max(0, best - slot_count), "dropped_overflow": 0,
        "dropped_expired": 0, "dropped_encode": 0, "dropped_corrupt": 1,
        "key_id": key_id, "last_wall_ms": 0, "dropped_old_schema": 0,
        "slot_count": slot_count,
    }
    return hdr, 0, True, False


def analyze_ring_bytes(data: bytes, sessions_out=None):
    """Parse one ring image into counts only (no raw strings leaked)."""
    file_schema, slot_count = _ring_geometry(len(data))
    header, primary_pos, recovered, _ = _decode_headers(data)
    if header is None:
        return {
            "schema": file_schema, "tool_version": TOOL_VERSION,
            "records": {"seen": 0, "valid": 0, "torn": 0},
            "outcomes": {}, "candidates": {}, "rounds": {},
            "overflow": 0, "expired": 0, "torn": 0,
            "dropped_encode": 0, "dropped_corrupt": 0,
            "dropped_old_schema": 0,
            "accepted_share": {"numerator": 0, "denominator": 0, "value": None},
            "accepted_precision": {"numerator": 0, "denominator": 0, "value": None},
            "latency_us": {"count": 0}, "dt_ms": {"count": 0},
            "sd_ms": {"count": 0},
            "by_version": {}, "by_surface": {}, "by_layout": {},
            "by_kind": {}, "by_cause": {},
            "time_split": {"earlier": 0, "later": 0},
            "key_log": {"provided": False},
        }
    key_id = header["key_id"]
    slot_count = header.get("slot_count", slot_count)
    # slot validation
    records = {}
    torn = 0
    nonempty = 0
    for idx in range(slot_count):
        off = 256 + idx * S.RING_SLOT_BYTES
        slot = data[off:off + S.RING_SLOT_BYTES]
        if slot == b"\x00" * S.RING_SLOT_BYTES:
            continue
        nonempty += 1
        rec = S.unpack_slot(slot, idx, key_id, slot_count)
        if rec is None:
            torn += 1
            continue
        if rec["seq"] < 1 or rec["seq"] > header["write_seq"]:
            torn += 1
            continue
        if rec["seq"] <= header["ingest_seq"]:
            # consumed/stale slot is not a live record
            continue
        records[rec["seq"]] = rec
        if sessions_out is not None:
            sessions_out.add(rec["s"])

    outcomes = {}
    by_version, by_surface, by_layout, by_kind, by_cause = {}, {}, {}, {}, {}
    cand = {"shown": 0, "not_shown": 0, "selected": 0, "not_chosen": 0}
    lat, dts, sds = [], [], []
    pending = 0
    for rec in records.values():
        oc = rec["oc"]
        outcomes[oc] = outcomes.get(oc, 0) + 1
        if rec["shown"]:
            cand["shown"] += 1
            if oc in ("kept", "backspace-undone") or (
                    oc == "pending" and "sd" in rec):
                cand["selected"] += 1
            if oc == "not-chosen":
                cand["not_chosen"] += 1
        else:
            cand["not_shown"] += 1
        if oc == "pending":
            pending += 1
        lat.append(rec["lat"])
        if oc != "pending" and rec["dt"] != S.UINT64_MAX:
            dts.append(rec["dt"])
        if "sd" in rec:
            sds.append(rec["sd"])
        for key, table in (
            (rec["mv"], by_version), (rec["sf"], by_surface),
            (rec["lay"], by_layout), (rec["ok"], by_kind),
            (rec["cause"], by_cause),
        ):
            table[key] = table.get(key, 0) + 1

    # Round-level counts scanned as contiguous runs in seq order, grouped by
    # (s, sid) and split on rk==0. `sid` is monotonic per session, and two
    # sessions sharing one ring can reuse the same sid (including a same-second
    # restart whose `s` repeats), so sid alone is not a round identity.
    ordered = [records[k] for k in sorted(records)]
    rounds_shown = rounds_selected = rounds_kept = rounds_dismissed = 0
    rounds_retyped = rounds_ambiguous = rounds_mode_switched = rounds_unknown = 0
    ri = 0
    while ri < len(ordered):
        first = ordered[ri]
        if first["oc"] == "not-shown" or first["rk"] != 0:
            ri += 1
            continue
        on = first["on"]
        members = []
        j = ri
        while j < len(ordered) and len(members) < on:
            m = ordered[j]
            if m["oc"] == "not-shown" and first["oc"] == "not-shown":
                break
            if m["s"] != first["s"] or m["sid"] != first["sid"]:
                break
            if m["rk"] != len(members):
                break
            members.append(m)
            j += 1
        if len(members) != on:
            # Partial run (overwritten/gap): never passed as a round; advance
            # past what was gathered so another session's round can start.
            ri = max(ri + 1, j)
            continue
        ri = j
        if all(r["oc"] == "not-shown" for r in members):
            continue
        if any(r["oc"] == "pending" for r in members):
            continue
        if not any(r["shown"] for r in members):
            continue
        rounds_shown += 1
        ocs = {r["oc"] for r in members}
        selected = "kept" in ocs or "backspace-undone" in ocs
        kept = "kept" in ocs
        dismissed = "dismissed" in ocs
        retyped = "retyped" in ocs
        decided_kinds = sum([selected, dismissed, retyped])
        if "mode-switched" in ocs and not (selected or dismissed or retyped):
            rounds_mode_switched += 1
        elif "unknown" in ocs and not (selected or dismissed or retyped):
            rounds_unknown += 1
        elif decided_kinds > 1:
            rounds_ambiguous += 1
        elif selected:
            rounds_selected += 1
            if kept:
                rounds_kept += 1
        elif dismissed:
            rounds_dismissed += 1
        elif retyped:
            rounds_retyped += 1
    decided = rounds_selected + rounds_dismissed + rounds_retyped
    share = ({"numerator": rounds_selected, "denominator": decided,
              "value": rounds_selected / decided} if decided else
             {"numerator": rounds_selected, "denominator": 0, "value": None})
    precision = ({"numerator": rounds_kept, "denominator": rounds_selected,
                  "value": rounds_kept / rounds_selected} if rounds_selected else
                 {"numerator": rounds_kept, "denominator": 0, "value": None})
    # deterministic wt time split (counts only; no absolute boundary emitted)
    wts = sorted(r["wt"] for r in records.values())
    earlier = later = 0
    if wts:
        mid = wts[len(wts) // 2]
        for rec in records.values():
            if rec["wt"] <= mid:
                earlier += 1
            else:
                later += 1
    report = {
        "schema": header["schema"],
        "tool_version": TOOL_VERSION,
        "records": {
            "seen": nonempty, "valid": len(records),
            "live": len(records), "torn": torn,
            "pending": pending,
        },
        "outcomes": outcomes,
        "candidates": cand,
        "rounds": {
            "shown": rounds_shown, "selected": rounds_selected,
            "kept": rounds_kept, "dismissed": rounds_dismissed,
            "retyped": rounds_retyped, "ambiguous": rounds_ambiguous,
            "mode_switched": rounds_mode_switched,
            "unknown": rounds_unknown,
            "decided": decided,
        },
        "overflow": header["dropped_overflow"],
        "expired": header["dropped_expired"],
        "torn": torn,
        "dropped_encode": header["dropped_encode"],
        "dropped_corrupt": header["dropped_corrupt"],
        "dropped_old_schema": header.get("dropped_old_schema", 0),
        "accepted_share": share,
        "accepted_precision": precision,
        "latency_us": _quantiles(lat),
        "dt_ms": _quantiles(dts),
        "sd_ms": _quantiles(sds),
        "by_version": by_version,
        "by_surface": by_surface,
        "by_layout": by_layout,
        "by_kind": by_kind,
        "by_cause": by_cause,
        "time_split": {"earlier": earlier, "later": later},
        "key_log": {"provided": False},
    }
    return report


def analyze_key_log(path, report, ring_sessions):
    """Join counts only by s == meta.started; never reads words out."""
    matched_sessions = set()
    seen_sessions = set()
    events = presses = 0
    session = None
    with open(path, encoding="utf-8", errors="replace") as fh:
        for line in fh:
            line = line.strip()
            if not line:
                continue
            try:
                rec = json.loads(line)
            except json.JSONDecodeError:
                continue
            if "meta" in rec and isinstance(rec["meta"], dict):
                session = rec["meta"].get("started")
                if isinstance(session, str):
                    seen_sessions.add(session)
                    if session in ring_sessions:
                        matched_sessions.add(session)
            if "in" in rec:
                events += 1
            if rec.get("consumed") is not None:
                presses += 1
    report["key_log"] = {
        "provided": True, "events": events, "presses": presses,
        "sessions_seen": len(seen_sessions),
        "matched": len(matched_sessions),
    }


def make_meta(data: bytes, report: dict) -> dict:
    meta = {
        "schema": report["schema"],
        "tool_version": TOOL_VERSION,
        "sources": {
            "source": SOURCE,
            "method": "count-only ring reader over the canonical suggestion schema",
            "exclusions": [
                "no raw text, tokens, session ids, paths, timestamps beyond quantiles or key ids",
                "no press geometry; that belongs to the press-record tools",
            ],
            "limits": [
                "counts only; ring records expired by the last wall time are not re-dated",
                "key-log join is counts only and never feeds ingest",
            ],
        },
        "input_sha256": hashlib.sha256(data).hexdigest(),
        "input_bytes": len(data),
        "schema_in": report["schema"],
        "records": report["records"],
        "rounds": report["rounds"],
        "outcomes": report["outcomes"],
        "candidates": report["candidates"],
        "overflow": report["overflow"],
        "expired": report["expired"],
        "torn": report["torn"],
        "dropped_encode": report["dropped_encode"],
        "dropped_corrupt": report["dropped_corrupt"],
        "dropped_old_schema": report["dropped_old_schema"],
        "accepted_share": report["accepted_share"],
        "accepted_precision": report["accepted_precision"],
        "latency_us": report["latency_us"],
        "dt_ms": report["dt_ms"],
        "sd_ms": report["sd_ms"],
        "by_version": report["by_version"],
        "by_surface": report["by_surface"],
        "by_layout": report["by_layout"],
        "by_kind": report["by_kind"],
        "by_cause": report["by_cause"],
        "time_split": report["time_split"],
    }
    return meta


def _rec(key, inp):
    return S.encode_input(inp, key)


def _valid_inp(key, **over):
    base = {
        "v": 1, "seq": 1, "s": "2026-12-20T12:00:00Z",
        "wt": 1_797_768_000_000, "t": 100, "dt": 250, "lat": 800,
        "mv": "synth-model-1", "sf": "physical", "fe": "tsf",
        "lay": "sin3-p2-basic", "mode": "hangul", "ok": "completion",
        "cause": "none", "eu": "none", "ei": 255, "ep": "none", "ew": 0,
        "ed": 0, "gm": 0, "fm": 0, "fq": 0, "mr": 4294967295,
        "cx": 0, "ec": 0, "kf": 0, "kr": 4294967295, "sc": 0, "rk": 0,
        "on": 1, "sid": 1, "shown": 1, "oc": "kept", "sd": 120,
        "suggested_word": "SYNTHWORD", "typed_word": "SYNTHWORD",
        "prev_word": "PREVWORD", "final_word": "FINALWORD",
    }
    base.update(over)
    return base


def _synth_ring(key, records_by_seq, header_over=None, both_headers_bad=False,
                newer_schema=False, schema=None, slot_count=None):
    kid = S.key_id_bytes(key)
    if schema is None:
        schema = S.RING_SCHEMA
    if slot_count is None:
        slot_count = S.ring_layout(schema)[0]
    file_bytes = 256 + slot_count * S.RING_SLOT_BYTES
    header_fields = {
        "generation": 2, "write_seq": max(records_by_seq.keys()) if records_by_seq else 0,
        "ingest_seq": 0, "dropped_overflow": 2, "dropped_expired": 3,
        "dropped_encode": 0, "dropped_corrupt": 1, "key_id": kid,
        "last_wall_ms": 1_797_768_000_000, "schema": schema,
        "slot_count": slot_count,
    }
    if header_over:
        header_fields.update(header_over)
    if schema != S.RING_SCHEMA:
        header_fields["schema"] = schema
    img = bytearray(file_bytes)
    if newer_schema:
        hdr = bytearray(S.pack_header(**{**header_fields, "schema": S.RING_SCHEMA}))
        struct.pack_into("<H", hdr, 8, S.RING_SCHEMA + 1)
        struct.pack_into("<I", hdr, 124, S.crc32(bytes(hdr[0:124])))
        img[0:128] = hdr
        img[128:256] = hdr
    elif both_headers_bad:
        bad = bytearray(S.pack_header(**header_fields))
        bad[0] ^= 0xFF
        img[0:128] = bad
        img[128:256] = bad
    else:
        img[0:128] = S.pack_header(**{**header_fields, "generation": 1})
        img[128:256] = S.pack_header(**header_fields)
    for seq, (line, kid_bytes) in records_by_seq.items():
        idx = (seq - 1) % slot_count
        slot = S.pack_slot(line, kid_bytes, seq=seq, slot_count=slot_count)
        off = 256 + idx * S.RING_SLOT_BYTES
        img[off:off + S.RING_SLOT_BYTES] = slot
    return bytes(img)


def _forbidden_scan(report, meta, key, key_id, session, path, words):
    blob = json.dumps(report, ensure_ascii=False) + json.dumps(meta, ensure_ascii=False)
    problems = []
    for w in words:
        if w and w in blob:
            problems.append(f"report/meta contains synthetic word")
    if HEX32_RE.search(blob):
        problems.append("report/meta contains a 32-hex token")
    if key_id in blob:
        problems.append("report/meta contains the key id")
    if session in blob:
        problems.append("report/meta contains the session id")
    if str(path) in blob:
        problems.append("report/meta contains the input path")
    if key.hex() in blob:
        problems.append("report/meta contains the key")
    allowed_top = S.REPORT_KEYS | {
        "schema", "tool_version", "tool", "source", "sources", "method",
        "exclusions", "limits", "input_sha256", "input_bytes", "schema_in",
        "time_split", "key_log", "records", "rounds", "outcomes",
        "candidates", "overflow", "expired", "torn", "dropped_encode",
        "dropped_corrupt", "dropped_old_schema", "accepted_share", "accepted_precision",
        "latency_us", "dt_ms", "sd_ms", "by_version", "by_surface",
        "by_layout", "by_kind", "by_cause", "provided", "seen", "valid",
        "live", "pending", "selected", "kept", "dismissed", "retyped",
        "ambiguous", "mode_switched", "unknown", "decided", "shown",
        "not_shown", "not_chosen", "numerator", "denominator", "value",
        "count", "min", "p50", "p90", "p99", "max", "earlier", "later",
        "events", "presses", "sessions_seen", "matched", "schema",
    }
    def walk_keys(obj):
        if isinstance(obj, dict):
            for k, v in obj.items():
                if k not in allowed_top and k not in S.ENUMS["sf"] and \
                        k not in S.ENUMS["fe"] and k not in S.ENUMS["cause"] and \
                        k not in S.ENUMS["ok"] and k != "hangul" and k != "latin":
                    # aggregate keys are version/layout strings from records
                    if not (re.match(r"^[A-Za-z0-9._:/%+-]{1,48}$", str(k))):
                        problems.append("disallowed key in report/meta")
                walk_keys(v)
        elif isinstance(obj, list):
            for v in obj:
                walk_keys(v)
    walk_keys(report)
    walk_keys(meta)
    return problems


def selfcheck():
    # Producer guard mapping: engine bits 1/2/4 -> record 0/1/2/3, never raw 4.
    for eg, lg, want in (
        (0, 0, 0), (0, 1, 1), (2, 0, 1), (2, 1, 1),
        (0, 4, 2), (0, 5, 3), (2, 4, 3), (0xFF, 0xFF, 3),
        (4, 0, 0), (4, 4, 2), (6, 0, 1), (6, 4, 3),
    ):
        if S.map_guard_bits(eg, lg) != want:
            print(f"FAIL: guard mapping {eg}/{lg} -> {S.map_guard_bits(eg, lg)} != {want}",
                  file=sys.stderr)
            return 1
    key = bytes((i * 7 + 3) % 256 for i in range(32))
    kid = S.key_id_bytes(key)
    session = "2026-12-20T12:00:00Z"
    raw = [
        dict(seq=1, oc="dismissed", dt=200, sid=0),  # consumed/stale below
        dict(seq=2, sid=1, on=2, rk=0, oc="kept", dt=250, sd=120),
        dict(seq=3, sid=1, on=2, rk=1, oc="not-chosen", dt=120),
        dict(seq=4, sid=2, oc="dismissed", dt=200),
        dict(seq=5, sid=3, oc="retyped", dt=300, final_word="OTHERWORD"),
        dict(seq=6, sid=4, oc="backspace-undone", dt=180, sd=90,
             final_word="UNDONEWORD"),
        dict(seq=7, sid=5, oc="mode-switched", dt=150, mode="latin"),
        dict(seq=8, sid=6, oc="unknown", dt=S.UINT64_MAX),
        dict(seq=9, sid=7, oc="pending", dt=S.UINT64_MAX),
        dict(seq=10, sid=8, shown=0, oc="not-shown", dt=0),
        dict(seq=11, sid=9, oc="pending", dt=S.UINT64_MAX,
             wt=1_000_000_000_000),
    ]
    records = {}
    for spec in raw:
        inp = {
            "v": 1, "seq": spec["seq"], "s": session, "wt": 1_797_768_000_000,
            "t": 100, "lat": 800, "mv": "synth-model-1", "sf": "physical",
            "fe": "tsf", "lay": "sin3-p2-basic", "mode": "hangul",
            "ok": "completion", "cause": "none", "eu": "none", "ei": 255,
            "ep": "none", "ew": 0, "ed": 0, "gm": 0, "fm": 0, "fq": 0,
            "mr": 4294967295, "cx": 0, "ec": 0, "kf": 0, "kr": 4294967295,
            "sc": 0, "on": 1, "rk": 0, "shown": 1, "oc": "kept",
            "suggested_word": "SYNTHWORD", "typed_word": "SYNTHWORD",
        }
        inp.update(spec)
        records[inp["seq"]] = (S.encode_input(inp, key), kid)
    live = {k: v for k, v in records.items() if k >= 2}
    over = {"ingest_seq": 1, "write_seq": 11, "dropped_expired": 1,
            "dropped_overflow": 2, "dropped_corrupt": 1}
    img = bytearray(_synth_ring(key, live, header_over=over))
    # stale duplicate of consumed seq 1 at slot 0 (outside live range)
    img[256:256 + 1024] = S.pack_slot(records[1][0], kid, seq=1)
    # torn slot at index 40: valid-looking bytes with a corrupted byte + seq 41
    torn_inp = _valid_inp(key, seq=41, s=session, sid=10, oc="kept", dt=250, sd=120)
    torn_inp.pop("final_word", None)
    torn_inp.pop("prev_word", None)
    torn_slot = bytearray(S.pack_slot(S.encode_input(torn_inp, key), kid, seq=41))
    torn_slot[5] ^= 0x5A
    img[256 + 40 * 1024:256 + 41 * 1024] = torn_slot
    img_bytes = bytes(img)
    report = analyze_ring_bytes(img_bytes)
    meta = make_meta(img_bytes, report)
    problems = []
    if report["outcomes"].get("kept") != 1:
        problems.append("kept count")
    if report["outcomes"].get("not-shown") != 1:
        problems.append("not-shown count")
    if report["rounds"]["selected"] != 2:
        problems.append(f"rounds selected {report['rounds']['selected']}")
    if report["rounds"]["dismissed"] != 1:
        problems.append("round dismissed")
    if report["rounds"]["retyped"] != 1:
        problems.append("round retyped")
    if report["rounds"]["mode_switched"] != 1 or report["rounds"]["unknown"] != 1:
        problems.append("rounds ambiguous/reported")
    if report["overflow"] != 2 or report["expired"] != 1 or report["torn"] < 1:
        problems.append(
            f"counters {report['overflow']}/{report['expired']}/{report['torn']}")
    share = report["accepted_share"]
    if share["numerator"] != 2 or share["denominator"] != 4:
        problems.append(f"accepted share {share}")
    prec = report["accepted_precision"]
    if prec["numerator"] != 1 or prec["denominator"] != 2:
        problems.append(f"accepted precision {prec}")
    if report["time_split"]["earlier"] + report["time_split"]["later"] != \
            report["records"]["valid"]:
        problems.append("time split does not partition records")
    meta2 = make_meta(img_bytes, analyze_ring_bytes(img_bytes))
    if meta != meta2:
        problems.append("meta is not deterministic")
    words = ["SYNTHWORD", "OTHERWORD", "UNDONEWORD", "PREVWORD", "FINALWORD"]
    problems += _forbidden_scan(report, meta, key, kid.hex(), session, "/tmp/x", words)
    newer = _synth_ring(key, live, newer_schema=True)
    try:
        analyze_ring_bytes(newer)
        problems.append("newer schema was accepted")
    except NewerSchemaError:
        pass
    if bytes(newer) != bytes(_synth_ring(key, live, newer_schema=True)):
        problems.append("newer schema bytes changed")
    # Legacy schema-1 ring (512 slots, 524544 bytes) is still read for counts.
    legacy_live = {2: records[2], 4: records[4]}
    # rebuild a valid legacy image from scratch for schema 1
    leg_records = {}
    for spec_seq in (2, 4):
        inp = {
            "v": 1, "seq": spec_seq, "s": session,
            "wt": 1_797_768_000_000, "t": 100, "lat": 800,
            "mv": "synth-model-1", "sf": "physical", "fe": "tsf",
            "lay": "sin3-p2-basic", "mode": "hangul", "ok": "completion",
            "cause": "none", "eu": "none", "ei": 255, "ep": "none",
            "ew": 0, "ed": 0, "gm": 0, "fm": 0, "fq": 0,
            "mr": 4294967295, "cx": 0, "ec": 0, "kf": 0, "kr": 4294967295,
            "sc": 0, "on": 1, "rk": 0, "shown": 1,
            "suggested_word": "SYNTHWORD", "typed_word": "SYNTHWORD",
            "sid": spec_seq, "oc": "dismissed", "dt": 200,
        }
        leg_records[spec_seq] = (S.encode_input(inp, key), kid)
    legacy_img = bytearray(_synth_ring(key, leg_records, schema=S.RING_LEGACY_SCHEMA,
                                       slot_count=S.RING_LEGACY_SLOTS,
                                       header_over={"write_seq": 4, "ingest_seq": 0,
                                                    "dropped_old_schema": 0}))
    lr2 = analyze_ring_bytes(bytes(legacy_img))
    if lr2["schema"] != 1 or lr2["dropped_old_schema"] != 0 or \
            lr2["records"]["valid"] != 2:
        problems.append(f"legacy schema-1 reader {lr2['schema']}/{lr2['records']['valid']}")
    if lr2["by_cause"].get("none") != 2:
        problems.append("legacy reader cause counts")
    # schema-2 reader reports dropped_old_schema from header offset 68
    over68 = {"ingest_seq": 1, "write_seq": 11, "dropped_old_schema": 1}
    img2 = _synth_ring(key, live, header_over=over68)
    rep2 = analyze_ring_bytes(img2)
    if rep2["schema"] != 2 or rep2["dropped_old_schema"] != 1:
        problems.append("schema-2 report schema/dropped_old_schema")
    meta2 = make_meta(img2, rep2)
    if meta2.get("dropped_old_schema") != 1 or meta2.get("schema") != 2:
        problems.append("schema-2 meta schema/dropped_old_schema")
    recovered = _synth_ring(key, {3: records[3]}, both_headers_bad=True)
    rr = analyze_ring_bytes(recovered)
    if rr["records"]["valid"] < 1:
        problems.append("both-header recovery lost the valid slot")
    # Two sessions reusing sid=1 (including a same-second s collision) must
    # produce two complete rounds, not one merged/incomplete round.
    def one_round(seq, session_id):
        inp = _valid_inp(key, seq=seq, s=session_id, sid=1, oc="kept",
                         dt=250, sd=120)
        inp.pop("final_word", None); inp.pop("prev_word", None)
        return S.encode_input(inp, key), kid
    for label, s1, s2 in (
        ("different sessions", "2026-12-20T12:00:00Z", "2026-12-20T12:00:01Z"),
        ("same-second collision", "2026-12-20T12:00:00Z", "2026-12-20T12:00:00Z"),
    ):
        ms_img = _synth_ring(key, {1: one_round(1, s1), 2: one_round(2, s2)},
                             header_over={"write_seq": 2, "ingest_seq": 0})
        mr = analyze_ring_bytes(ms_img)
        if mr["rounds"]["shown"] != 2 or mr["rounds"]["selected"] != 2 \
                or mr["rounds"]["kept"] != 2:
            problems.append(f"{label}: rounds {mr['rounds']}")
        if mr["accepted_share"]["value"] != 1.0 or mr["accepted_precision"]["value"] != 1.0:
            problems.append(f"{label}: share/precision {mr['accepted_share']}/{mr['accepted_precision']}")
    # Key-log join is counts-only and matched by s == meta.started.
    import tempfile
    with tempfile.NamedTemporaryFile("w", suffix=".jsonl", delete=False, encoding="utf-8") as kf:
        kf.write(json.dumps({"meta": {"started": session}}) + "\n")
        kf.write(json.dumps({"in": {"base": 1}, "consumed": True}) + "\n")
        kpath = kf.name
    join_report = analyze_ring_bytes(img_bytes)
    analyze_key_log(kpath, join_report, {session})
    try:
        pathlib.Path(kpath).unlink()
    except OSError:
        pass
    if join_report["key_log"]["matched"] != 1 or join_report["key_log"]["events"] != 1:
        problems.append(f"key-log join {join_report['key_log']}")
    join_meta = make_meta(img_bytes, join_report)
    problems += _forbidden_scan(join_report, join_meta, key, kid.hex(), session,
                                kpath, words)
    if problems:
        for p in problems:
            print("FAIL:", p, file=sys.stderr)
        return 1
    print("suggestion-record selfcheck ok: counts, rounds, time split, allowlist, "
          "newer-schema refusal, both-header recovery")
    return 0


def main(argv):
    ap = argparse.ArgumentParser(add_help=True)
    ap.add_argument("--ring")
    ap.add_argument("--key-log")
    ap.add_argument("--json", action="store_true")
    ap.add_argument("--out")
    ap.add_argument("--selfcheck", action="store_true")
    args = ap.parse_args(argv[1:])
    if args.selfcheck:
        return selfcheck()
    if not args.ring:
        ap.error("--ring is required unless --selfcheck")
    data = _read_ring_bytes(args.ring)
    ring_sessions = set()
    try:
        report = analyze_ring_bytes(data, ring_sessions)
    except NewerSchemaError as exc:
        print(f"suggestion-record: {exc}; file left untouched", file=sys.stderr)
        return 3
    if args.key_log:
        analyze_key_log(args.key_log, report, ring_sessions)
    meta = make_meta(data, report)
    if args.out:
        outdir = pathlib.Path(args.out)
        outdir.mkdir(parents=True, exist_ok=True)
        (outdir / "report.json").write_text(
            json.dumps(report, sort_keys=True, indent=2) + "\n", encoding="utf-8")
        (outdir / "meta.json").write_text(
            json.dumps(meta, sort_keys=True, indent=2) + "\n", encoding="utf-8")
    if args.json:
        print(json.dumps(report, sort_keys=True))
    else:
        print(f"records={report['records']['valid']} "
              f"rounds_shown={report['rounds']['shown']} "
              f"selected={report['rounds']['selected']} "
              f"kept={report['rounds']['kept']} "
              f"dismissed={report['rounds']['dismissed']} "
              f"retyped={report['rounds']['retyped']}")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
