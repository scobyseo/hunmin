#!/usr/bin/env python3
# SPDX-License-Identifier: LGPL-2.1-or-later
"""The one count-only reader for the shared candidate suggestion record (FE25).

Design: docs/DESIGN-SUGGESTION-RECORD.md §4 and the #464 section (revision 5),
issue #428 / #464.

Usage:
  tools/suggestion-record.py --ring <path> [--key-log <path>]... \
      [--tsf-latency-log <path>]... [--run-meta <run-meta.json>] \
      [--eval-result <candidate-eval-summary.json>]... \
      [--split-cutoff-wt <uint64-ms>] [--json] [--out <dir>] \
      [--proposals-out <proposals.json>]
  tools/suggestion-record.py --selfcheck

It never prints text, tokens, record hashes, session ids, paths, raw log lines
or key ids. `--out` writes report.json and tool-written meta.json with
provenance (source, method, exclusions, limits, deterministic inputs).
`--proposals-out` writes proposals.json; nothing is auto-applied.
"""
from __future__ import annotations

import argparse
import contextlib
import hashlib
import importlib.util
import io
import json
import math
import pathlib
import re
import struct
import sys
import tempfile
import zlib

ROOT = pathlib.Path(__file__).resolve().parent.parent
TOOLS = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(TOOLS))
import suggestion_schema as S  # noqa: E402
import trace_schema  # noqa: E402

TOOL_VERSION = "4"
SOURCE = "tools/suggestion-record.py"
SESSION_RE = re.compile(r"\d{4}-\d{2}-\d{2}T\d{2}:\d{2}:\d{2}Z")
HEX32_RE = re.compile(r"(?<![0-9a-f])[0-9a-f]{32}(?![0-9a-f])")
MIN_DECIDED = 200
MIN_SELECTED = 50


class NewerSchemaError(Exception):
    pass


def _load_tool(filename: str, modname: str):
    path = TOOLS / filename
    spec = importlib.util.spec_from_file_location(modname, path)
    if spec is None or spec.loader is None:
        raise RuntimeError(f"cannot load {path}")
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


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


CONFIDENCE_FORMULA = "relative-shown-softmax-v2"
CONFIDENCE_FORMULA_V1 = "relative-shown-softmax-v1"


def score_to_sc(score):
    """Same FE25 scalar as the display helper: round half away from zero,
    saturated int32; non-finite -> None."""
    if isinstance(score, bool) or not isinstance(score, (int, float)):
        return None
    v = float(score)
    if not math.isfinite(v):
        return None
    x = v * 1_000_000.0
    if x >= 2_147_483_646.5:
        return 2_147_483_647
    if x <= -2_147_483_647.5:
        return -2_147_483_648
    r = math.floor(x + 0.5) if x >= 0.0 else math.ceil(x - 0.5)
    return int(r)


def relative_confidence_from_sc(scores_sc):
    """Provisional relative shown-candidate confidence percentages v2 from
    FE25 integer `sc` values; single shown = 100, None for 0 or >8 shown."""
    n = len(scores_sc)
    if n < 1 or n > 8:
        return None
    if n == 1:
        return [100]
    mx = max(scores_sc)
    exps = [math.exp((int(s) - int(mx)) / 1_000_000.0) for s in scores_sc]
    total = sum(exps)
    if not math.isfinite(total) or total <= 0.0:
        return None
    return [max(0, min(100, math.floor((e / total) * 100.0 + 0.5)))
            for e in exps]


def relative_confidence_from_sc_v1(scores_sc):
    """Legacy v1 derived confidence: fewer than two shown -> None."""
    if len(scores_sc) < 2 or len(scores_sc) > 8:
        return None
    return relative_confidence_from_sc(scores_sc)


def relative_confidence(scores):
    """Relative percentages from engine score doubles (v2; single = 100)."""
    if len(scores) < 1 or len(scores) > 8:
        return None
    sc = []
    for score in scores:
        v = score_to_sc(score)
        if v is None:
            return None
        sc.append(v)
    return relative_confidence_from_sc(sc)


def _confidence_bucket(values):
    if not values:
        return {"count": 0}
    xs = sorted(values)

    def q(p):
        idx = min(len(xs) - 1, max(0, int(round((len(xs) - 1) * p))))
        return xs[idx]

    return {
        "count": len(xs), "min": xs[0], "p50": q(0.50),
        "p90": q(0.90), "p99": q(0.99), "max": xs[-1],
        "mean": round(sum(xs) / len(xs), 3),
    }


def _ring_geometry(size: int) -> tuple[int, int]:
    if size == S.RING_FILE_BYTES:
        return S.RING_SCHEMA, S.RING_SLOTS
    if size == S.RING_LEGACY_FILE_BYTES:
        return S.RING_LEGACY_SCHEMA, S.RING_LEGACY_SLOTS
    raise ValueError("bad ring size")


def _read_ring_bytes(path):
    p = pathlib.Path(path)
    try:
        data = p.read_bytes()
    except FileNotFoundError as exc:
        raise ValueError("ring file is missing") from exc
    except OSError as exc:
        raise ValueError(f"ring file `{p.name}` is unreadable") from exc
    if len(data) == 0:
        raise ValueError("ring file is zero bytes")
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


def _ratio(num, den):
    return {"numerator": num, "denominator": den,
            "value": (num / den) if den else None}


def _false_offer(num, den):
    return {"count": num, "denominator": den,
            "value": (num / den) if den else None}


def _record_dims(rec):
    base, prov = S.derive_model_versions(rec["mv"])
    return {
        "offer_kind": rec["ok"],
        "error_cause": rec["cause"],
        "first_error_unit": rec["eu"],
        "first_error_index": str(rec["ei"]),
        "first_error_place": rec["ep"],
        "guard": str(rec["gm"]),
        "surface": rec["sf"],
        "layout": rec["lay"],
        "latin_layout": rec.get("llay", "absent"),
        "model_version": rec["mv"],
        "base_model_version": base,
        "provider_schema": prov,
        "frontend": rec["fe"],
        "mode": rec["mode"],
        "edit_ops": str(rec["ed"]),
    }


def _candidate_dims(rec):
    d = _record_dims(rec)
    d["feature_mask"] = str(rec["fm"])
    return d


def _empty_tsf_aggregate():
    modes = {}
    for name in ("native", "interim"):
        modes[name] = {"handled": 0, "shown": 0, "not_shown": 0, "reasons": {}}
    return {"handled": 0, "ignored_lines": 0, "capped": False, "modes": modes}


def _empty_tsf_latency():
    return {"logs": [], "aggregate": _empty_tsf_aggregate()}


def _empty_key_log():
    return {
        "provided": False, "events": 0, "presses": 0, "sessions_seen": 0,
        "matched": 0, "declined": 0, "no_consumed": 0, "release_echoes": 0,
        "missing_started": 0, "missing_t": 0, "slots": 0, "keys": 0,
        "deletes": 0, "lang_keys": 0, "keys_per_slot": {"count": 0},
        "time_to_boundary_ms": {"count": 0},
        "backspaces_per_100_keys": None, "matched_rounds": 0,
        "matched_rounds_by_outcome": {k: 0 for k in sorted(S.MATCHED_OUTCOME_KEYS)},
    }


def _new_round_bucket():
    return {
        "shown": 0, "selected": 0, "kept": 0, "undone": 0,
        "dismissed": 0, "retyped": 0, "mode_switched": 0, "unknown": 0,
        "ambiguous": 0, "mixed_attribute_rounds": 0,
        "_lat": [], "_dt": [], "_sd": [],
    }


def _new_candidate_bucket():
    return {k: 0 for k in S.CANDIDATE_BUCKET_KEYS}


def _new_slice():
    return {
        "records": 0, "rounds_shown": 0, "selected": 0, "kept": 0,
        "backspace_undone": 0, "dismissed": 0, "retyped": 0, "decided": 0,
        "by_version": {}, "by_surface": {}, "by_layout": {}, "by_kind": {},
        "by_cause": {}, "_lat": [], "_dt": [], "_sd": [],
    }


def _finish_slice(sl):
    out = {
        "records": sl["records"], "rounds_shown": sl["rounds_shown"],
        "selected": sl["selected"], "kept": sl["kept"],
        "backspace_undone": sl["backspace_undone"],
        "dismissed": sl["dismissed"], "retyped": sl["retyped"],
        "decided": sl["decided"],
        "accepted_share": _ratio(sl["selected"], sl["decided"]),
        "accepted_precision": _ratio(sl["kept"], sl["selected"]),
        "false_offers": _false_offer(sl["dismissed"] + sl["retyped"],
                                     sl["decided"]),
        "by_version": sl["by_version"], "by_surface": sl["by_surface"],
        "by_layout": sl["by_layout"], "by_kind": sl["by_kind"],
        "by_cause": sl["by_cause"],
        "latency_us": _quantiles(sl["_lat"]),
        "dt_ms": _quantiles(sl["_dt"]), "sd_ms": _quantiles(sl["_sd"]),
    }
    return out


def _classify_round(ocs):
    selected = "kept" in ocs or "backspace-undone" in ocs
    kept = "kept" in ocs
    dismissed = "dismissed" in ocs
    retyped = "retyped" in ocs
    decided_kinds = sum([selected, dismissed, retyped])
    if "mode-switched" in ocs and not (selected or dismissed or retyped):
        return "mode-switched"
    if "unknown" in ocs and not (selected or dismissed or retyped):
        return "unknown"
    if decided_kinds > 1:
        return "ambiguous"
    if selected:
        return "kept" if kept else "backspace-undone"
    if dismissed:
        return "dismissed"
    if retyped:
        return "retyped"
    return "unknown"


def _zero_counts():
    return {
        "shown": 0, "selected": 0, "kept": 0, "dismissed": 0, "retyped": 0,
        "ambiguous": 0, "mode_switched": 0, "unknown": 0, "decided": 0,
        "backspace_undone": 0, "false_offers": 0, "pending": 0,
    }


def analyze_ring_bytes(data: bytes, sessions_out=None, rounds_out=None,
                       split_cutoff_wt=None, ingest_binding="unknown",
                       run_meta=None):
    """Parse one ring image into the count-only report (no raw strings leaked)."""
    file_schema, slot_count = _ring_geometry(len(data))
    header, primary_pos, recovered, _ = _decode_headers(data)
    if header is None:
        header = {
            "schema": file_schema, "generation": 1, "write_seq": 0,
            "ingest_seq": 0, "dropped_overflow": 0, "dropped_expired": 0,
            "dropped_encode": 0, "dropped_corrupt": 0,
            "key_id": b"\x00" * 8, "last_wall_ms": 0,
            "dropped_old_schema": 0, "slot_count": slot_count,
        }
    key_id = header["key_id"]
    slot_count = header.get("slot_count", slot_count)
    records = {}
    torn = stale_ignored = nonempty = 0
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
            stale_ignored += 1
            continue
        records[rec["seq"]] = rec
        if sessions_out is not None:
            sessions_out.add(rec["s"])

    outcomes = {}
    by_version, by_surface, by_layout, by_kind, by_cause = {}, {}, {}, {}, {}
    by_frontend, by_guard, by_latin_layout = {}, {}, {}
    by_base_version, by_provider_schema = {}, {}
    by_candidate_language, by_candidate_kind = {}, {}
    by_opposite, by_mode_change = {}, {}
    cand = {"shown": 0, "not_shown": 0, "selected": 0, "not_chosen": 0}
    lat, dts, sds = [], [], []
    pending_records = 0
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
            pending_records += 1
        lat.append(rec["lat"])
        if oc != "pending" and rec["dt"] != S.UINT64_MAX:
            dts.append(rec["dt"])
        if "sd" in rec:
            sds.append(rec["sd"])
        base, prov = S.derive_model_versions(rec["mv"])
        for key, table in (
            (rec["mv"], by_version), (rec["sf"], by_surface),
            (rec["lay"], by_layout), (rec["ok"], by_kind),
            (rec["cause"], by_cause), (rec["fe"], by_frontend),
            (str(rec["gm"]), by_guard),
            (rec.get("llay", "absent"), by_latin_layout),
            (base, by_base_version), (prov, by_provider_schema),
            (rec.get("cl", "not-recorded"), by_candidate_language),
            (rec.get("ck", "not-recorded"), by_candidate_kind),
            (str(rec["co"]) if "co" in rec else "unknown", by_opposite),
            (rec.get("mc", "unknown"), by_mode_change),
        ):
            table[key] = table.get(key, 0) + 1

    # --- round extraction (contiguous seq runs starting at rk=0) ------------
    ordered = [records[k] for k in sorted(records)]
    round_stats_raw = {d: {} for d in S.DIMENSIONS}
    round_counters = _zero_counts()
    on_counts = {str(i): 0 for i in range(1, 9)}
    rounds_list = []  # (members, carrier, outcome, wt, s)
    ri = 0
    while ri < len(ordered):
        first = ordered[ri]
        if first["rk"] != 0:
            ri += 1
            continue
        on = first["on"]
        members = []
        j = ri
        while j < len(ordered) and len(members) < on:
            m = ordered[j]
            if m["s"] != first["s"] or m["sid"] != first["sid"] or m["on"] != on:
                break
            if m["rk"] != len(members):
                break
            if len(members) > 0 and m["seq"] != first["seq"] + len(members):
                break
            members.append(m)
            j += 1
        if len(members) != on:
            ri = max(ri + 1, j)
            continue
        ri = j
        if all(not r["shown"] for r in members):
            continue
        if any(r["oc"] == "pending" for r in members):
            round_counters["pending"] += 1
            continue
        ocs = {r["oc"] for r in members}
        outcome = _classify_round(ocs)
        with_sd = [r for r in members if "sd" in r]
        carrier = with_sd[0] if with_sd else next(
            (r for r in members if r["rk"] == 0), members[0])
        round_counters["shown"] += 1
        if outcome in ("kept", "backspace-undone"):
            round_counters["selected"] += 1
        if outcome == "kept":
            round_counters["kept"] += 1
        elif outcome == "backspace-undone":
            round_counters["backspace_undone"] += 1
        elif outcome == "dismissed":
            round_counters["dismissed"] += 1
        elif outcome == "retyped":
            round_counters["retyped"] += 1
        elif outcome == "mode-switched":
            round_counters["mode_switched"] += 1
        elif outcome == "unknown":
            round_counters["unknown"] += 1
        elif outcome == "ambiguous":
            round_counters["ambiguous"] += 1
        if str(first["on"]) in on_counts:
            on_counts[str(first["on"])] += 1
        rounds_list.append((members, carrier, outcome, carrier["wt"], first["s"]))
        if rounds_out is not None:
            rounds_out.append({"s": first["s"], "outcome": outcome})
        # round_stats attribution to the carrier, with mixed flags
        shown_members = [r for r in members if r["shown"]]
        dim_values = [_record_dims(r) for r in shown_members]
        carrier_dims = _record_dims(carrier)
        for dim in S.DIMENSIONS:
            value = carrier_dims[dim]
            buckets = round_stats_raw[dim]
            bucket = buckets.get(value)
            if bucket is None:
                bucket = buckets[value] = _new_round_bucket()
            bucket["shown"] += 1
            if outcome == "kept":
                bucket["selected"] += 1
                bucket["kept"] += 1
            elif outcome == "backspace-undone":
                bucket["selected"] += 1
                bucket["undone"] += 1
            elif outcome == "dismissed":
                bucket["dismissed"] += 1
            elif outcome == "retyped":
                bucket["retyped"] += 1
            elif outcome == "mode-switched":
                bucket["mode_switched"] += 1
            elif outcome == "unknown":
                bucket["unknown"] += 1
            elif outcome == "ambiguous":
                bucket["ambiguous"] += 1
            if len({d[dim] for d in dim_values}) > 1:
                bucket["mixed_attribute_rounds"] += 1
            bucket["_lat"].append(carrier["lat"])
            if carrier["dt"] != S.UINT64_MAX:
                bucket["_dt"].append(carrier["dt"])
            if "sd" in carrier:
                bucket["_sd"].append(carrier["sd"])

    round_counters["decided"] = (round_counters["selected"] +
                                 round_counters["dismissed"] +
                                 round_counters["retyped"])
    round_counters["false_offers"] = (round_counters["dismissed"] +
                                      round_counters["retyped"])

    # --- round_stats finalisation ------------------------------------------
    round_stats = {}
    for dim in S.DIMENSIONS:
        buckets = {}
        for key, b in sorted(round_stats_raw[dim].items()):
            decided = b["selected"] + b["dismissed"] + b["retyped"]
            buckets[key] = {
                "shown": b["shown"], "selected": b["selected"],
                "kept": b["kept"], "undone": b["undone"],
                "dismissed": b["dismissed"], "retyped": b["retyped"],
                "mode_switched": b["mode_switched"], "unknown": b["unknown"],
                "ambiguous": b["ambiguous"], "decided": decided,
                "mixed_attribute_rounds": b["mixed_attribute_rounds"],
                "accepted_share": _ratio(b["selected"], decided),
                "accepted_precision": _ratio(b["kept"], b["selected"]),
                "false_offers": _false_offer(b["dismissed"] + b["retyped"],
                                             decided),
                "latency_us": _quantiles(b["_lat"]),
                "dt_ms": _quantiles(b["_dt"]),
                "sd_ms": _quantiles(b["_sd"]),
            }
        round_stats[dim] = buckets

    # --- candidate_stats: every shown record attributed independently -------
    candidate_stats_raw = {d: {} for d in S.CANDIDATE_DIMS}
    not_shown = {"total": 0, **{d: {} for d in S.CANDIDATE_DIMS}}
    for rec in records.values():
        dims = _candidate_dims(rec)
        shown = bool(rec["shown"]) and rec["oc"] != "not-shown"
        if not shown:
            not_shown["total"] += 1
            for dim in S.CANDIDATE_DIMS:
                table = not_shown[dim]
                table[dims[dim]] = table.get(dims[dim], 0) + 1
            continue
        for dim in S.CANDIDATE_DIMS:
            buckets = candidate_stats_raw[dim]
            bucket = buckets.get(dims[dim])
            if bucket is None:
                bucket = buckets[dims[dim]] = _new_candidate_bucket()
            bucket["shown_total"] += 1
            if rec["ok"] == "completion":
                bucket["completion"] += 1
            else:
                bucket["typo"] += 1
            if rec["oc"] in bucket and rec["oc"] != "shown_total":
                bucket[rec["oc"]] += 1
    candidate_stats = {}
    for dim in S.CANDIDATE_DIMS:
        candidate_stats[dim] = {
            key: dict(bucket)
            for key, bucket in sorted(candidate_stats_raw[dim].items())
        }
    candidate_stats["not_shown"] = {
        "total": not_shown["total"],
        **{d: dict(sorted(not_shown[d].items())) for d in S.CANDIDATE_DIMS},
    }

    # --- feature stats ------------------------------------------------------
    recs = list(records.values())
    fm_bits = {
        "freq": sum(1 for r in recs if r["fm"] & 0x0001),
        "mru": sum(1 for r in recs if r["fm"] & 0x0002),
        "context": sum(1 for r in recs if r["fm"] & 0x0004),
        "edit_cost": sum(1 for r in recs if r["fm"] & 0x0008),
        "key_freq": sum(1 for r in recs if r["fm"] & 0x0010),
        "key_recency": sum(1 for r in recs if r["fm"] & 0x0020),
    }
    bit_for_field = {
        "fq": 0x0001, "mr": 0x0002, "cx": 0x0004, "ec": 0x0008,
        "kf": 0x0010, "kr": 0x0020, "sc": None,
    }
    feature_values = {}
    for field, bit in bit_for_field.items():
        vals = [r[field] for r in recs if bit is None or (r["fm"] & bit)]
        q = _quantiles(vals)
        q["canonical_zero"] = sum(1 for r in recs if r[field] == 0)
        q["sentinel"] = sum(1 for r in recs if r[field] == S.UINT32_MAX)
        feature_values[field] = q
    feature_stats = {
        "fm_bits": fm_bits, "feature_values": feature_values,
        "kh_present": sum(1 for r in recs if "kh" in r),
        "formula_status": "open",
    }
    ew_vals = [r["ew"] for r in recs]
    ew_stats = {
        "zero": sum(1 for r in recs if r["ew"] == 0),
        "nonzero": sum(1 for r in recs if r["ew"] != 0),
        "eu_none": sum(1 for r in recs if r["eu"] == "none"),
        "quantiles": _quantiles(ew_vals),
    }
    ed_counts = {k: 0 for k in S.ED_STATS_KEYS}
    for r in recs:
        key = str(r["ed"])
        if key in ed_counts:
            ed_counts[key] += 1
    ed_counts["ed_unknown"] = sum(1 for r in recs if r["ed"] == 255)
    ed_stats = ed_counts

    # --- provisional relative confidence: v1 derived under legacy formula,
    # v2 stored cf/cv under its own formula; never mixed under one formula ---
    def _empty_confidence_bucket(name):
        return {
            "formula": name, "rounds_shown": 0,
            "rounds_with_confidence": 0, "rounds_without_confidence": 0,
            "candidates_scored": 0,
            "candidate_pct": _confidence_bucket([]),
            "top1_pct": _confidence_bucket([]),
            "selected_pct": _confidence_bucket([]),
            "by_outcome": {},
        }

    conf = {
        CONFIDENCE_FORMULA_V1: {
            "bucket": _empty_confidence_bucket(CONFIDENCE_FORMULA_V1),
            "candidates": [], "top1": [], "selected": [],
            "by_outcome": {},
        },
        CONFIDENCE_FORMULA: {
            "bucket": _empty_confidence_bucket(CONFIDENCE_FORMULA),
            "candidates": [], "top1": [], "selected": [],
            "by_outcome": {},
        },
    }
    for members, carrier, outcome, _wt, _s in rounds_list:
        ver = members[0].get("v", 1)
        if any(m.get("v", 1) != ver for m in members):
            continue
        fname = CONFIDENCE_FORMULA if ver == 2 else CONFIDENCE_FORMULA_V1
        state = conf[fname]
        bucket = state["bucket"]
        bucket["rounds_shown"] += 1
        shown_members = [r for r in members if r["shown"]]
        if ver == 2:
            pcts = [int(r["cf"]) for r in shown_members if "cf" in r]
            if len(pcts) != len(shown_members):
                pcts = None
        else:
            pcts = (relative_confidence_from_sc_v1(
                [int(r["sc"]) for r in shown_members])
                if len(shown_members) >= 2 else None)
        if pcts is not None:
            bucket["rounds_with_confidence"] += 1
            state["candidates"].extend(pcts)
            state["by_outcome"].setdefault(outcome, []).extend(pcts)
            for r, pct in zip(shown_members, pcts):
                if r["rk"] == 0:
                    state["top1"].append(pct)
                if r["oc"] in ("kept", "backspace-undone"):
                    state["selected"].append(pct)
        else:
            bucket["rounds_without_confidence"] += 1
    for fname, state in conf.items():
        b = state["bucket"]
        b["candidates_scored"] = len(state["candidates"])
        b["candidate_pct"] = _confidence_bucket(state["candidates"])
        b["top1_pct"] = _confidence_bucket(state["top1"])
        b["selected_pct"] = _confidence_bucket(state["selected"])
        b["by_outcome"] = {
            k: _confidence_bucket(state["by_outcome"][k])
            for k in sorted(state["by_outcome"])
        }
    present = [f for f in (CONFIDENCE_FORMULA_V1, CONFIDENCE_FORMULA)
               if conf[f]["bucket"]["rounds_shown"] > 0]
    if len(present) == 1:
        top_formula = present[0]
        top = dict(conf[top_formula]["bucket"])
        by_formula = {top_formula: dict(conf[top_formula]["bucket"])}
        mixed_formula = False
    elif len(present) == 2:
        top_formula = "mixed"
        top = {
            "formula": "mixed",
            "rounds_shown": sum(conf[f]["bucket"]["rounds_shown"] for f in present),
            "rounds_with_confidence": sum(
                conf[f]["bucket"]["rounds_with_confidence"] for f in present),
            "rounds_without_confidence": sum(
                conf[f]["bucket"]["rounds_without_confidence"] for f in present),
            "candidates_scored": sum(
                conf[f]["bucket"]["candidates_scored"] for f in present),
            "candidate_pct": _confidence_bucket([]),
            "top1_pct": _confidence_bucket([]),
            "selected_pct": _confidence_bucket([]),
            "by_outcome": {},
        }
        by_formula = {f: dict(conf[f]["bucket"]) for f in present}
        mixed_formula = True
    else:
        top_formula = CONFIDENCE_FORMULA
        empty = _empty_confidence_bucket(CONFIDENCE_FORMULA)
        top = dict(empty)
        by_formula = {CONFIDENCE_FORMULA: dict(empty)}
        mixed_formula = False
    confidence_stats = dict(top)
    confidence_stats["mixed_formula"] = mixed_formula
    confidence_stats["by_formula"] = by_formula

    backspaces_saved = 0
    for members, carrier, outcome, _wt, _s in rounds_list:
        if outcome == "kept" and carrier["ok"] == "typo" and \
                carrier["ed"] in (1, 2):
            backspaces_saved += carrier["ed"]

    # --- time split ---------------------------------------------------------
    wts = sorted(r["wt"] for r in records.values())
    if split_cutoff_wt is not None:
        cutoff = split_cutoff_wt
        split_method = "cutoff"
    elif wts:
        cutoff = wts[len(wts) // 2]
        split_method = "midpoint"
    else:
        cutoff = None
        split_method = "midpoint"
    earlier = _new_slice()
    later = _new_slice()
    for r in records.values():
        side = earlier if (cutoff is None or r["wt"] <= cutoff) else later
        side["records"] += 1
        for name, value in (("by_version", r["mv"]),
                            ("by_surface", r["sf"]),
                            ("by_layout", r["lay"]),
                            ("by_kind", r["ok"]),
                            ("by_cause", r["cause"])):
            table = side[name]
            table[value] = table.get(value, 0) + 1
    for members, carrier, outcome, wt, _s in rounds_list:
        side = earlier if (cutoff is None or wt <= cutoff) else later
        side["rounds_shown"] += 1
        if outcome in ("kept", "backspace-undone"):
            side["selected"] += 1
        if outcome == "kept":
            side["kept"] += 1
        elif outcome == "backspace-undone":
            side["backspace_undone"] += 1
        elif outcome == "dismissed":
            side["dismissed"] += 1
        elif outcome == "retyped":
            side["retyped"] += 1
        side["decided"] = side["selected"] + side["dismissed"] + side["retyped"]
        side["_lat"].append(carrier["lat"])
        if carrier["dt"] != S.UINT64_MAX:
            side["_dt"].append(carrier["dt"])
        if "sd" in carrier:
            side["_sd"].append(carrier["sd"])
    earlier_f = _finish_slice(earlier)
    later_f = _finish_slice(later)
    if ingest_binding == "unbound":
        records_excluded = sum(1 for r in records.values()
                               if r["shown"] and cutoff is not None and
                               r["wt"] > cutoff)
        rounds_excluded = later_f["rounds_shown"]
    else:
        records_excluded = None
        rounds_excluded = None
    time_split = {
        "earlier": earlier_f, "later": later_f,
        "records_excluded_from_ingest": records_excluded,
        "rounds_excluded_from_ingest": rounds_excluded,
    }

    # --- sessions, duration, coverage, run config ---------------------------
    session_set = {r["s"] for r in recs}
    session_spans = {}
    for r in recs:
        t = r["t"]
        lo_hi = session_spans.get(r["s"])
        if lo_hi is None:
            session_spans[r["s"]] = [t, t]
        else:
            lo_hi[0] = min(lo_hi[0], t)
            lo_hi[1] = max(lo_hi[1], t)
    durations = [hi - lo for lo, hi in session_spans.values()]
    coverage = {
        "on_counts": on_counts,
        "duration_ms": _quantiles(durations),
        "sessions_with_records": len(session_set),
        "sessions_missing_started": 0,
        "rounds_shown": round_counters["shown"],
        "records_valid": len(records),
        "records_torn": torn,
        "records_stale_ignored": stale_ignored,
        "dropped_overflow": header["dropped_overflow"],
        "dropped_expired": header["dropped_expired"],
        "dropped_encode": header["dropped_encode"],
        "dropped_corrupt": header["dropped_corrupt"],
        "dropped_old_schema": header.get("dropped_old_schema", 0),
    }

    if run_meta is None:
        run_config = S.default_run_config()
    else:
        run_config = dict(run_meta)
        run_config["options"] = dict(run_config.get("options", {}))
    provided = bool(run_config.get("provided"))
    ingest_binding = run_config.get("ingest_binding", "unknown")
    if not provided:
        ingest_binding = "unknown"
    identity_ambiguous = False
    if not provided:
        identity_ambiguous = True
    else:
        if run_config.get("session_count") is not None and \
                run_config["session_count"] != len(session_set):
            identity_ambiguous = True
        if run_config.get("provider") == "unknown" or \
                run_config.get("ingest_binding") == "unknown" or \
                run_config.get("arm") == "unknown":
            identity_ambiguous = True
        if run_config.get("provider") == "attached" and \
                run_config.get("state_sha256") is None:
            identity_ambiguous = True
    ingest_controlled = ingest_binding == "unbound"

    report = {
        "schema": header["schema"],
        "tool_version": TOOL_VERSION,
        "records": {
            "seen": nonempty, "valid": len(records),
            "live": len(records), "torn": torn,
            "pending": pending_records,
        },
        "outcomes": outcomes,
        "candidates": cand,
        "rounds": round_counters,
        "overflow": header["dropped_overflow"],
        "expired": header["dropped_expired"],
        "torn": torn,
        "dropped_encode": header["dropped_encode"],
        "dropped_corrupt": header["dropped_corrupt"],
        "dropped_old_schema": header.get("dropped_old_schema", 0),
        "accepted_share": _ratio(round_counters["selected"],
                                 round_counters["decided"]),
        "accepted_precision": _ratio(round_counters["kept"],
                                     round_counters["selected"]),
        "false_offers": _false_offer(round_counters["false_offers"],
                                     round_counters["decided"]),
        "backspaces_saved_lower_bound": backspaces_saved,
        "latency_us": _quantiles(lat),
        "dt_ms": _quantiles(dts),
        "sd_ms": _quantiles(sds),
        "by_version": by_version,
        "by_surface": by_surface,
        "by_layout": by_layout,
        "by_kind": by_kind,
        "by_cause": by_cause,
        "by_frontend": by_frontend,
        "by_guard": by_guard,
        "by_latin_layout": by_latin_layout,
        "by_base_version": by_base_version,
        "by_provider_schema": by_provider_schema,
        "by_candidate_language": by_candidate_language,
        "by_candidate_kind": by_candidate_kind,
        "by_opposite": by_opposite,
        "by_mode_change": by_mode_change,
        "round_stats": round_stats,
        "candidate_stats": candidate_stats,
        "feature_stats": feature_stats,
        "confidence_stats": confidence_stats,
        "ew_stats": ew_stats,
        "ed_stats": ed_stats,
        "time_split": time_split,
        "key_log": _empty_key_log(),
        "sessions": {"distinct": len(session_set)},
        "tsf_latency": _empty_tsf_latency(),
        "coverage": coverage,
        "run_config": run_config,
        "ingest_binding": ingest_binding,
        "ingest_controlled": ingest_controlled,
        "identity_ambiguous": identity_ambiguous,
    }
    # The time-split exclusion fields depend on the final binding.
    if ingest_binding == "unbound":
        later_f = report["time_split"]["later"]
        report["time_split"]["records_excluded_from_ingest"] = sum(
            1 for r in records.values()
            if r["shown"] and cutoff is not None and r["wt"] > cutoff)
        report["time_split"]["rounds_excluded_from_ingest"] = \
            later_f["rounds_shown"]
    else:
        report["time_split"]["records_excluded_from_ingest"] = None
        report["time_split"]["rounds_excluded_from_ingest"] = None
    report["_split_method"] = split_method  # stripped before output/validation
    return report


def _strip_split_method(report):
    report.pop("_split_method", None)
    return report


def analyze_tsf_logs(paths):
    tsf = _load_tool("tsf-candidate-latency.py", "tsf_candidate_latency")
    logs = []
    agg = _empty_tsf_aggregate()
    for path in paths:
        p = pathlib.Path(path)
        if not p.is_file():
            raise ValueError("tsf latency log is missing")
        out = tsf.analyze_path(str(p))
        logs.append(out)
        agg["handled"] += out["handled"]
        agg["ignored_lines"] += out["ignored_lines"]
        agg["capped"] = agg["capped"] or bool(out["capped"])
        for mode in ("native", "interim"):
            src = out["modes"][mode]
            dst = agg["modes"][mode]
            dst["handled"] += src["handled"]
            dst["shown"] += src["shown"]
            dst["not_shown"] += src["not_shown"]
            for reason, count in src["reasons"].items():
                key = int(reason) if str(reason).lstrip("-").isdigit() else str(reason)
                dst["reasons"][key] = dst["reasons"].get(key, 0) + count
    return {"logs": logs, "aggregate": agg}


def _analyze_key_logs(paths, report, ring_sessions, ring_rounds=None):
    trace_schema = globals()["trace_schema"]
    plw = _load_tool("personal-log-words.py", "personal_log_words")
    out = _empty_key_log()
    out["provided"] = True
    seen_sessions = set()
    matched_sessions = set()
    slot_counts = []
    boundaries = []
    matched_rounds_by_outcome = {k: 0 for k in sorted(S.MATCHED_OUTCOME_KEYS)}
    matched_rounds = 0
    for path in paths:
        p = pathlib.Path(path)
        if not p.is_file():
            raise ValueError("key log is missing")
        records = []
        meta = None
        try:
            with open(p, encoding="utf-8", errors="replace") as fh:
                for line in fh:
                    line = line.strip()
                    if not line:
                        continue
                    try:
                        rec = json.loads(line)
                    except json.JSONDecodeError:
                        continue
                    if not isinstance(rec, dict):
                        continue
                    if isinstance(rec.get("meta"), dict):
                        meta = rec["meta"]
                    records.append(rec)
        except OSError as exc:
            raise ValueError(f"key log `{p.name}` is unreadable") from exc
        analysis = trace_schema.analyze(records)
        out["events"] += analysis["events"]
        out["presses"] += analysis["presses"]
        out["declined"] += analysis["declined"]
        out["no_consumed"] += analysis["no_consumed"]
        out["release_echoes"] += analysis["release_echoes"]
        started = meta.get("started") if isinstance(meta, dict) else None
        started_ok = isinstance(started, str) and bool(started)
        if started_ok:
            seen_sessions.add(started)
            if started in ring_sessions:
                matched_sessions.add(started)
        else:
            out["missing_started"] += 1
        events = trace_schema.event_records(records)
        slots = plw.slots_of(events, with_times=True)
        out["slots"] += len(slots)
        out["keys"] += sum(s["keys"] for s in slots)
        out["deletes"] += sum(s["deletes"] for s in slots)
        out["lang_keys"] += sum(s["lang_keys"] for s in slots)
        slot_counts.extend(s["keys"] for s in slots)
        if started_ok:
            for s in slots:
                if s.get("_missing_t") or s.get("_start_t") is None or \
                        s.get("_end_t") is None:
                    out["missing_t"] += 1
                else:
                    boundaries.append(s["_end_t"] - s["_start_t"])
    out["sessions_seen"] = len(seen_sessions)
    out["matched"] = len(matched_sessions)
    out["keys_per_slot"] = _quantiles(slot_counts)
    out["time_to_boundary_ms"] = _quantiles(boundaries)
    out["backspaces_per_100_keys"] = (
        (100.0 * out["deletes"] / out["keys"]) if out["keys"] else None)
    if ring_rounds:
        outcome_key = {
            "kept": "kept", "backspace-undone": "backspace_undone",
            "dismissed": "dismissed", "retyped": "retyped",
            "mode-switched": "mode_switched", "unknown": "unknown",
            "ambiguous": "ambiguous",
        }
        for r in ring_rounds:
            if r["s"] in matched_sessions:
                matched_rounds += 1
                oc = r["outcome"]
                if oc in ("kept", "backspace-undone"):
                    matched_rounds_by_outcome["selected"] += 1
                key = outcome_key.get(oc)
                if key is not None:
                    matched_rounds_by_outcome[key] += 1
    out["matched_rounds"] = matched_rounds
    out["matched_rounds_by_outcome"] = matched_rounds_by_outcome
    report["key_log"] = out
    report["coverage"]["sessions_missing_started"] = out["missing_started"]
    return out


def analyze_key_log(path, report, ring_sessions, ring_rounds=None):
    """Join one count-only key log by s == meta.started; never reads words out."""
    return _analyze_key_logs([path], report, ring_sessions, ring_rounds)


def make_meta(data: bytes, report: dict, inputs=None, flags=None,
              split_method="midpoint") -> dict:
    if inputs is None:
        inputs = [{
            "role": "ring", "index": 0,
            "sha256": hashlib.sha256(data).hexdigest(), "bytes": len(data),
        }]
    if flags is None:
        flags = {
            "split_cutoff_provided": False, "run_meta_provided": False,
            "eval_result_count": 0, "key_log_count": 0,
            "tsf_latency_log_count": 0,
        }
    meta = {
        "schema": report["schema"],
        "tool_version": TOOL_VERSION,
        "sources": {
            "source": SOURCE,
            "method": "count-only ring reader over the canonical suggestion schema; "
                      "key-log join reuses tools/trace_schema.py and "
                      "tools/personal-log-words.py; TSF latency embeds "
                      "tools/tsf-candidate-latency.py output",
            "exclusions": [
                "no raw text, tokens, session ids, paths, timestamps beyond quantiles, "
                "record hashes or key ids",
                "no press geometry; that belongs to the press-record tools",
                "eval-result set hash from --eval-result is input-only and never emitted",
            ],
            "limits": [
                "counts only; ring records expired by the last wall time are not re-dated",
                "relative confidence is provisional (#308 trial), an uncalibrated softmax "
                "over shown candidates' recorded sc; not a calibrated probability",
                "no percentage is derived for a round with fewer than two shown candidates",
                "key-log join is counts only and never feeds ingest",
                "baseline mid/earlier/later split is count-only; cutoff wt is not emitted",
                "reader takes no suggestion.lock; a live read can show torn slots "
                "counted torn/ignored rather than corrupt",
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
        "by_candidate_language": report["by_candidate_language"],
        "by_candidate_kind": report["by_candidate_kind"],
        "by_opposite": report["by_opposite"],
        "by_mode_change": report["by_mode_change"],
        "time_split": report["time_split"],
        "confidence_stats": report["confidence_stats"],
        "inputs": inputs,
        "flags": flags,
        "split_method": split_method,
        "coverage": report["coverage"],
        "run_config": report["run_config"],
        "ingest_binding": report["ingest_binding"],
        "ingest_controlled": report["ingest_controlled"],
        "identity_ambiguous": report["identity_ambiguous"],
        "tsf_latency": report["tsf_latency"],
        "key_log": report["key_log"],
    }
    return meta


def _single_key(table):
    if len(table) == 1:
        return next(iter(table))
    return None


def _proposal_evidence(report, slice_name="all"):
    rc = report["run_config"]
    counts = {
        "shown_rounds": report["rounds"]["shown"],
        "decided": report["rounds"]["decided"],
        "selected": report["rounds"]["selected"],
        "kept": report["rounds"]["kept"],
        "dismissed": report["rounds"]["dismissed"],
        "retyped": report["rounds"]["retyped"],
        "backspace_undone": report["rounds"]["backspace_undone"],
        "shown_candidates": report["candidates"]["shown"],
        "false_offers": report["false_offers"]["count"],
        "latency_p50_us": report["latency_us"].get("p50", 0),
        "latency_p90_us": report["latency_us"].get("p90", 0),
        "eval_results": 0,
        "eval_metrics": [],
    }
    dens = {
        "decided": report["rounds"]["decided"],
        "selected": report["rounds"]["selected"],
        "min_decided": MIN_DECIDED,
        "min_selected": MIN_SELECTED,
        "eval_total": 0,
    }
    cov = {
        "rounds_shown": report["coverage"]["rounds_shown"],
        "records_valid": report["coverage"]["records_valid"],
        "identity_ambiguous": report["identity_ambiguous"],
        "ingest_binding": report["ingest_binding"],
        "ingest_controlled": report["ingest_controlled"],
        "on_counts": report["coverage"]["on_counts"],
        "dropped_overflow": report["coverage"]["dropped_overflow"],
        "dropped_expired": report["coverage"]["dropped_expired"],
        "dropped_encode": report["coverage"]["dropped_encode"],
        "dropped_corrupt": report["coverage"]["dropped_corrupt"],
        "dropped_old_schema": report["coverage"]["dropped_old_schema"],
    }
    rc_summary = {
        "provided": rc["provided"], "run_label": rc["run_label"],
        "setup": rc["setup"], "build": rc["build"],
        "options": rc["options"], "switch": rc["switch"],
        "ingest_binding": rc["ingest_binding"], "arm": rc["arm"],
        "provider": rc["provider"], "session_count": rc["session_count"],
        "layout": rc["layout"], "surface": rc["surface"],
        "frontend": rc["frontend"],
    }
    return {
        "counts": counts, "denominators": dens, "slice": slice_name,
        "surface": rc["surface"], "layout": rc["layout"], "kind": None,
        "cause": None, "position": None, "guard": None,
        "model_version": _single_key(report["by_version"]),
        "base_model_version": _single_key(report["by_base_version"]),
        "provider_schema": _single_key(report["by_provider_schema"]),
        "run_label": rc["run_label"], "run_config": rc_summary,
        "coverage": cov,
    }


def _eval_item_sort_key(item):
    return (
        item.get("profile") or "", item.get("layout") or "",
        item.get("surface") or "", item.get("ranker") or "",
        item.get("total", 0), item.get("suggested", 0),
        item.get("top1_acc") if item.get("top1_acc") is not None else -1.0,
        item.get("top3_acc") if item.get("top3_acc") is not None else -1.0,
    )


def _attach_eval_evidence(ev, eval_summaries):
    counts = ev["counts"]
    dens = ev["denominators"]
    items = []
    for summary in eval_summaries:
        if not isinstance(summary, dict):
            continue
        metrics = summary.get("metrics")
        if not isinstance(metrics, dict):
            continue
        profile = summary.get("profile") if summary.get("profile") in S.EVAL_PROFILES else None
        layout = summary.get("layout") if S.safe_layout_id(summary.get("layout")) else None
        surface = summary.get("surface") if summary.get("surface") in S.ENUMS["sf"] else None
        ranker = summary.get("ranker") if summary.get("ranker") in S.EVAL_RANKERS else None
        acc1 = metrics.get("top1_acc")
        acc3 = metrics.get("top3_acc")
        if not (isinstance(acc1, (int, float)) and not isinstance(acc1, bool) and
                math.isfinite(acc1)):
            acc1 = None
        if not (isinstance(acc3, (int, float)) and not isinstance(acc3, bool) and
                math.isfinite(acc3)):
            acc3 = None
        total = metrics.get("total") if type(metrics.get("total")) is int and metrics["total"] >= 0 else 0
        suggested = metrics.get("suggested") if type(metrics.get("suggested")) is int and metrics["suggested"] >= 0 else 0
        items.append({
            "profile": profile, "layout": layout, "surface": surface,
            "ranker": ranker, "top1_acc": acc1, "top3_acc": acc3,
            "total": total, "suggested": suggested,
        })
    items.sort(key=_eval_item_sort_key)
    counts["eval_metrics"] = items
    counts["eval_results"] = len(items)
    dens["eval_total"] = sum(item["total"] for item in items)


def _eval_weighted_top1(eval_metrics):
    rows = [
        m for m in eval_metrics
        if m.get("total", 0) > 0 and
        isinstance(m.get("top1_acc"), (int, float)) and
        not isinstance(m.get("top1_acc"), bool) and
        math.isfinite(m["top1_acc"])
    ]
    if not rows:
        return None
    rows.sort(key=_eval_item_sort_key)
    total = sum(m["total"] for m in rows)
    if total <= 0:
        return None
    return sum(m["top1_acc"] * m["total"] for m in rows) / total


def _eval_direction(eval_metrics, kind):
    acc = _eval_weighted_top1(eval_metrics)
    low = acc is not None and acc < 0.5
    if kind == "ranking_weight":
        return "increase_context_weight" if low else "hold_weights"
    if kind == "error_cost":
        return "recalibrate_error_costs" if low else "hold_error_costs"
    return "review_error_priors" if low else "hold_error_priors"

def _cell_evidence(report, slice_name, dim, value, bucket, eval_summaries):
    ev = _proposal_evidence(report, slice_name)
    rc = report["run_config"]
    ev["counts"] = {
        "shown_rounds": bucket["shown"],
        "decided": bucket["decided"],
        "selected": bucket["selected"],
        "kept": bucket["kept"],
        "dismissed": bucket["dismissed"],
        "retyped": bucket["retyped"],
        "backspace_undone": bucket["undone"],
        "shown_candidates": report["candidates"]["shown"],
        "false_offers": bucket["false_offers"]["count"],
        "latency_p50_us": bucket["latency_us"].get("p50", 0),
        "latency_p90_us": bucket["latency_us"].get("p90", 0),
        "eval_results": 0,
        "eval_metrics": [],
    }
    ev["denominators"] = {
        "decided": bucket["decided"],
        "selected": bucket["selected"],
        "min_decided": MIN_DECIDED,
        "min_selected": MIN_SELECTED,
        "eval_total": 0,
    }
    ev["surface"] = value if dim == "surface" else rc["surface"]
    ev["layout"] = value if dim == "layout" else rc["layout"]
    ev["kind"] = value if dim == "offer_kind" else None
    ev["cause"] = value if dim == "error_cause" else None
    ev["position"] = value if dim == "first_error_place" else None
    ev["guard"] = value if dim == "guard" else None
    if dim == "model_version":
        ev["model_version"] = value
    elif dim == "base_model_version":
        ev["base_model_version"] = value
    elif dim == "provider_schema":
        ev["provider_schema"] = value
    _attach_eval_evidence(ev, eval_summaries)
    return ev


def _cell_meets(bucket):
    return bucket["decided"] >= MIN_DECIDED and bucket["selected"] >= MIN_SELECTED


def _cell_rate(bucket, num, den):
    n = bucket[num]
    d = bucket[den]
    return (n / d) if d else None


def _show_direction_from_cell(bucket):
    precision = _cell_rate(bucket, "kept", "selected")
    fo = bucket["dismissed"] + bucket["retyped"]
    false_rate = (fo / bucket["decided"]) if bucket["decided"] else None
    undo_share = _cell_rate(bucket, "undone", "selected")
    lat90 = bucket["latency_us"].get("p90", 0) if isinstance(bucket.get("latency_us"), dict) else 0
    if precision is not None and precision < 0.5:
        return "decrease_candidate_shown_max_or_raise_margin"
    if false_rate is not None and false_rate > 0.5:
        return "raise_min_margin_or_show_exact"
    if undo_share is not None and undo_share > 0.25:
        return "review_undo_rate_and_margin"
    if lat90 > 2000:
        return "review_latency_before_expanding_shown"
    if precision is not None and precision >= 0.7:
        return "hold_current_show_policy"
    return "measure_more_before_changing_show_policy"


def build_proposals(report, eval_summaries, inputs):
    ev = _proposal_evidence(report)
    _attach_eval_evidence(ev, eval_summaries)
    rc = report["run_config"]
    rounds = report["rounds"]
    decided = rounds["decided"]
    selected = rounds["selected"]
    meets = decided >= MIN_DECIDED and selected >= MIN_SELECTED
    counts = ev["counts"]
    eval_present = counts["eval_results"] > 0
    artifact_missing = rc.get("artifact_sha256") is None
    later = report["time_split"]["later"]

    def entry(target_kind, target, status, direction, current_value,
              metric, ruling, owner, sample_size=decided, entry_ev=None,
              entry_meets=None):
        return {
            "target_kind": target_kind, "target": target,
            "current_value": current_value, "proposed_value": None,
            "direction": direction, "status": status,
            "evidence": entry_ev if entry_ev is not None else ev,
            "sample_size": sample_size,
            "meets_min_sample": meets if entry_meets is None else entry_meets,
            "expected_effect_metric": metric,
            "required_ruling": ruling, "owner_task": owner,
            "auto_applied": False,
        }

    def dim_cells(dim):
        buckets = report["round_stats"].get(dim, {})
        return [(value, buckets[value]) for value in sorted(buckets)]

    proposals = []
    option_names = (
        S.CURRENT_OPTION_VALUE_KEYS
        if "candidate_select_keys" in rc["options"]
        else S.LEGACY_OPTION_VALUE_KEYS
    )
    observed_options = (rc["provided"] and
                        rc["options"].get("option_source") != "default" and
                        any(rc["options"].get(k) is not None
                            for k in option_names))
    show_dims = ("offer_kind", "error_cause", "first_error_place", "guard")
    show_cells = [(dim, value, bucket) for dim in show_dims
                  for value, bucket in dim_cells(dim)]
    for opt in option_names:
        current = rc["options"].get(opt)
        if not observed_options:
            proposals.append(entry(
                "show_policy", opt, "insufficient_evidence", None,
                current, "accepted_precision",
                "#308 show/select policy ruling", "#308"))
        elif not show_cells:
            proposals.append(entry(
                "show_policy", opt, "insufficient_evidence", None,
                current, "accepted_precision",
                "#308 show/select policy ruling", "#308"))
        else:
            for dim, value, bucket in show_cells:
                cell_meets = _cell_meets(bucket)
                status = "proposed" if cell_meets else "insufficient_sample"
                direction = (_show_direction_from_cell(bucket)
                             if cell_meets else None)
                cell_ev = _cell_evidence(report, "all", dim, value, bucket,
                                         eval_summaries)
                proposals.append(entry(
                    "show_policy", opt, status, direction, current,
                    "accepted_precision", "#308 show/select policy ruling",
                    "#308", sample_size=bucket["decided"],
                    entry_ev=cell_ev, entry_meets=cell_meets))

    guard_cells = [(dim, value, bucket)
                   for dim in ("offer_kind", "guard")
                   for value, bucket in dim_cells(dim)]
    if not guard_cells:
        if not eval_present:
            st, dr = "insufficient_evidence", None
        elif not meets:
            st, dr = "insufficient_sample", None
        else:
            st, dr = "proposed", "hold_guards"
        proposals.append(entry(
            "guard", "guard_options", st, dr,
            {"distance_0_first": "on", "suppress_when_valid": "off"},
            "false_offers", "fresh held-out and live measurement ruling",
            "#456 core/#308"))
    else:
        for dim, value, bucket in guard_cells:
            cell_meets = _cell_meets(bucket)
            if not eval_present:
                st, dr = "insufficient_evidence", None
            elif not cell_meets:
                st, dr = "insufficient_sample", None
            else:
                st = "proposed"
                fo = bucket["false_offers"]["count"]
                false_rate = (fo / bucket["decided"]) if bucket["decided"] else None
                undo_share = _cell_rate(bucket, "undone", "selected")
                if ((false_rate is not None and false_rate > 0.5) or
                        (undo_share is not None and undo_share > 0.25)):
                    dr = "review_guard_suppression"
                else:
                    dr = "hold_guards"
            cell_ev = _cell_evidence(report, "all", dim, value, bucket,
                                     eval_summaries)
            proposals.append(entry(
                "guard", "guard_options", st, dr,
                {"distance_0_first": "on", "suppress_when_valid": "off"},
                "false_offers", "fresh held-out and live measurement ruling",
                "#456 core/#308", sample_size=bucket["decided"],
                entry_ev=cell_ev, entry_meets=cell_meets))

    def eval_direction(kind):
        return _eval_direction(counts["eval_metrics"], kind)

    weight_cells = [(dim, value, bucket)
                    for dim in ("surface", "layout", "offer_kind")
                    for value, bucket in dim_cells(dim)]
    for kind, target in (("ranking_weight", "ranking.json"),
                         ("error_cost", "error-costs"),
                         ("error_prior", "error-priors")):
        if not weight_cells:
            if artifact_missing or not eval_present:
                st, dr = "insufficient_evidence", None
            elif not meets:
                st, dr = "insufficient_sample", None
            else:
                st, dr = "proposed", eval_direction(kind)
            proposals.append(entry(
                kind, target, st, dr, None, "eval_top1_acc",
                "maintainer ruling after held-out comparison", "#456/#464"))
            continue
        for dim, value, bucket in weight_cells:
            cell_meets = _cell_meets(bucket)
            if artifact_missing or not eval_present:
                st, dr = "insufficient_evidence", None
            elif not cell_meets:
                st, dr = "insufficient_sample", None
            else:
                st, dr = "proposed", eval_direction(kind)
            cell_ev = _cell_evidence(report, "all", dim, value, bucket,
                                     eval_summaries)
            proposals.append(entry(
                kind, target, st, dr, None, "eval_top1_acc",
                "maintainer ruling after held-out comparison", "#456/#464",
                sample_size=bucket["decided"], entry_ev=cell_ev,
                entry_meets=cell_meets))

    feature_recency = report["feature_stats"]["fm_bits"]["key_recency"] > 0
    formula_cells = [(dim, value, bucket)
                     for dim in ("surface", "offer_kind", "error_cause")
                     for value, bucket in dim_cells(dim)]
    for kind, target in (("calibration_formula", "calibration"),
                         ("key_recency_formula", "key-recency")):
        if not formula_cells:
            if artifact_missing or not feature_recency:
                st, dr = "insufficient_evidence", None
            elif not meets:
                st, dr = "insufficient_sample", None
            else:
                st, dr = "proposed", "measure_formula_offline_first"
            proposals.append(entry(
                kind, target, st, dr, None, "accepted_precision",
                "formula adoption and implementation location ruling",
                "#456/#468"))
            continue
        for dim, value, bucket in formula_cells:
            cell_meets = _cell_meets(bucket)
            if artifact_missing or not feature_recency:
                st, dr = "insufficient_evidence", None
            elif not cell_meets:
                st, dr = "insufficient_sample", None
            else:
                st, dr = "proposed", "measure_formula_offline_first"
            cell_ev = _cell_evidence(report, "all", dim, value, bucket,
                                     eval_summaries)
            proposals.append(entry(
                kind, target, st, dr, None, "accepted_precision",
                "formula adoption and implementation location ruling",
                "#456/#468", sample_size=bucket["decided"], entry_ev=cell_ev,
                entry_meets=cell_meets))

    if later["decided"] == 0:
        rb_st, rb_dr = "insufficient_evidence", None
    elif later["decided"] < MIN_DECIDED or later["selected"] < MIN_SELECTED:
        rb_st, rb_dr = "insufficient_sample", None
    else:
        rb_st = "proposed"
        lp = later["accepted_precision"]["value"]
        rb_dr = ("tighten_rollback_limits" if lp is not None and lp < 0.5
                 else "keep_rollback_off_until_later_slice")
    rb_ev = _proposal_evidence(report, "later")
    _attach_eval_evidence(rb_ev, eval_summaries)
    proposals.append(entry(
        "rollback_threshold", "rollback-policy", rb_st, rb_dr, "off",
        "later_accepted_precision",
        "automatic rollback threshold ruling", "#308/#468",
        sample_size=later["decided"], entry_ev=rb_ev,
        entry_meets=later["decided"] >= MIN_DECIDED and later["selected"] >= MIN_SELECTED))

    fe_ev = _proposal_evidence(report)
    _attach_eval_evidence(fe_ev, eval_summaries)
    fe_status = "proposed" if rounds["shown"] > 0 else "insufficient_evidence"
    proposals.append(entry(
        "frontend_surface", "frontend-surface", fe_status,
        "report_only_no_frontend_change" if fe_status == "proposed" else None,
        rc.get("frontend"), "presentation_evidence",
        "frontend owner review (#461-#463/#429)", "#461/#462/#463/#429",
        entry_ev=fe_ev))

    return {
        "schema": report["schema"],
        "tool_version": TOOL_VERSION,
        "source": SOURCE,
        "inputs": inputs,
        "proposals": proposals,
    }

def _file_digest(path):
    p = pathlib.Path(path)
    try:
        data = p.read_bytes()
    except FileNotFoundError as exc:
        raise ValueError(f"input file is missing: role file {p.name}") from exc
    except OSError as exc:
        raise ValueError(f"input file `{p.name}` is unreadable") from exc
    return data


def _validate_outputs(report, meta, proposals=None):
    problems = []
    problems += [f"report: {p}" for p in S.check_report(report)]
    problems += [f"meta: {p}" for p in S.check_meta(meta)]
    problems += [f"report digest: {p}" for p in S.digest_problems("report", report)]
    problems += [f"meta digest: {p}" for p in S.digest_problems("meta", meta)]
    if proposals is not None:
        problems += [f"proposals: {p}" for p in S.check_proposals(proposals)]
        problems += [f"proposals digest: {p}" for p in S.digest_problems("proposals", proposals)]
    return problems


# ---------------------------------------------------------------------------
# Selfcheck
# ---------------------------------------------------------------------------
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
        "ingest_seq": 0, "dropped_overflow": 0, "dropped_expired": 0,
        "dropped_encode": 0, "dropped_corrupt": 0, "key_id": kid,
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


def _human_summary(report):
    r = report
    line = (
        f"records={r['records']['valid']} "
        f"rounds_shown={r['rounds']['shown']} "
        f"selected={r['rounds']['selected']} kept={r['rounds']['kept']} "
        f"dismissed={r['rounds']['dismissed']} "
        f"retyped={r['rounds']['retyped']} "
        f"backspace_undone={r['rounds']['backspace_undone']} "
        f"false_offers={r['rounds']['false_offers']} "
        f"pending={r['rounds']['pending']}"
    )
    cs = r.get("confidence_stats", {})
    if cs.get("candidate_pct", {}).get("count", 0) > 0:
        line += (f" confidence_rounds={cs['rounds_with_confidence']}"
                 f" confidence_p50={cs['candidate_pct'].get('p50', 0)}")
    if r["key_log"]["provided"]:
        line += f" key_presses={r['key_log']['presses']}"
    if r["tsf_latency"]["logs"]:
        line += f" tsf_handled={r['tsf_latency']['aggregate']['handled']}"
    return line


def selfcheck():
    problems = []
    # Producer guard mapping: engine bits 1/2/4 -> record 0/1/2/3, never raw 4.
    for eg, lg, want in (
        (0, 0, 0), (0, 1, 1), (2, 0, 1), (2, 1, 1),
        (0, 4, 2), (0, 5, 3), (2, 4, 3), (0xFF, 0xFF, 3),
        (4, 0, 0), (4, 4, 2), (6, 0, 1), (6, 4, 3),
    ):
        if S.map_guard_bits(eg, lg) != want:
            problems.append(f"guard mapping {eg}/{lg} -> "
                            f"{S.map_guard_bits(eg, lg)} != {want}")
    # Model version derivation mirrors the C/Kotlin helper.
    for raw, base, prov in (
        ("rules-1", "rules-1", "none"),
        ("fixture/1/none", "fixture/1", "none"),
        ("fixture/1/fe25-personal/1", "fixture/1", "fe25-personal/1"),
        ("a/fe25-personal/2", "a", "fe25-personal/2"),
        ("bad version", "unparsed", "unparsed"),
        ("x/fe25-personal/", "unparsed", "unparsed"),
    ):
        got = S.derive_model_versions(raw)
        if got != (base, prov):
            problems.append(f"model derivation {raw!r} -> {got} != {(base, prov)}")

    key = bytes((i * 7 + 3) % 256 for i in range(32))
    kid = S.key_id_bytes(key)
    other_key = bytes((i * 11 + 5) % 256 for i in range(32))
    other_kid = S.key_id_bytes(other_key)
    session = "2026-12-20T12:00:00Z"
    words = ["SYNTHWORD", "OTHERWORD", "UNDONEWORD", "PREVWORD", "FINALWORD"]

    # --- all 42 vector cases ------------------------------------------------
    fixture = ROOT / "tests" / "suggestion" / "vector.json"
    vec = json.loads(fixture.read_text(encoding="utf-8"))
    vec_records = {}
    for i, case in enumerate(vec["cases"]):
        inp = dict(case["input"])
        inp["seq"] = i + 1
        inp.setdefault("sid", 1000 + i)
        inp.setdefault("s", session)
        # ensure separate rounds so every case is visible as a record
        inp["on"] = max(inp.get("on", 1), inp.get("rk", 0) + 1)
        line = _rec(key, inp)
        vec_records[inp["seq"]] = (line, kid)
    vec_img = _synth_ring(key, vec_records,
                          header_over={"write_seq": len(vec_records), "ingest_seq": 0})
    vec_report = analyze_ring_bytes(vec_img)
    _strip_split_method(vec_report)
    if vec_report["records"]["valid"] != len(vec["cases"]):
        problems.append(f"vector ring valid={vec_report['records']['valid']} "
                        f"!= {len(vec['cases'])}")
    feature_bits = {
        "fq": 0x0001, "mr": 0x0002, "cx": 0x0004, "ec": 0x0008,
        "kf": 0x0010, "kr": 0x0020, "sc": None,
    }
    vec_inputs = [c["input"] for c in vec["cases"]]
    for field, bit in feature_bits.items():
        q = vec_report["feature_stats"]["feature_values"].get(field)
        if q is None:
            problems.append(f"feature_values missing {field}")
            continue
        vals = [i[field] for i in vec_inputs
                if bit is None or (i["fm"] & bit)]
        if q["count"] != len(vals):
            problems.append(f"feature_values {field} count {q['count']} != {len(vals)}")
        if vals and (q.get("min") != min(vals) or q.get("max") != max(vals)):
            problems.append(f"feature_values {field} min/max {q}")
        if q.get("canonical_zero") != sum(1 for i in vec_inputs if i[field] == 0):
            problems.append(f"feature_values {field} canonical_zero {q.get('canonical_zero')}")
        if q.get("sentinel") != sum(1 for i in vec_inputs if i[field] == S.UINT32_MAX):
            problems.append(f"feature_values {field} sentinel {q.get('sentinel')}")
    if vec_report["feature_stats"].get("formula_status") != "open":
        problems.append("feature_stats formula_status not open")
    if vec_report["feature_stats"]["kh_present"] != 5:
        problems.append(f"kh_present {vec_report['feature_stats']['kh_present']} != 5")
    if vec_report["feature_stats"]["fm_bits"]["key_recency"] < 1:
        problems.append("fm_bits key_recency not counted")
    if vec_report["ed_stats"]["255"] < 1:
        problems.append("ed_stats 255 not counted")
    if vec_report["by_latin_layout"].get("absent", 0) < 1 or \
            "qqqqqqqqqqqqqqqqqqqqqqqqqqqqqqq" not in vec_report["by_latin_layout"]:
        problems.append("latin_layout buckets missing")
    if sum(vec_report["ew_stats"][k] for k in ("zero", "nonzero")) != len(vec["cases"]):
        problems.append("ew_stats partition")

    # --- shared provisional #308 confidence vectors (C/Kotlin/Python agree) --
    conf_fixture = ROOT / "tests" / "suggestion" / "confidence-vectors.json"
    conf = json.loads(conf_fixture.read_text(encoding="utf-8"))
    if conf.get("formula") != CONFIDENCE_FORMULA:
        problems.append("confidence fixture formula mismatch")
    for case in conf.get("cases", []):
        name = case.get("name", "?")
        scores = case.get("scores", [])
        got_sc = [score_to_sc(x) for x in scores]
        if got_sc != case.get("sc"):
            problems.append(f"confidence vector {name}: sc {got_sc} != {case.get('sc')}")
        got_pct = relative_confidence_from_sc(case.get("sc", []))
        if got_pct != case.get("pct"):
            problems.append(f"confidence vector {name}: sc pct {got_pct} != {case.get('pct')}")
        got_direct = relative_confidence(scores)
        if got_direct != case.get("pct"):
            problems.append(f"confidence vector {name}: score pct {got_direct} != {case.get('pct')}")

    # --- outcomes / rounds / stats / mixed / multi-candidate ---------------
    raw = [
        dict(seq=1, oc="dismissed", dt=200, sid=0),  # stale below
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
             wt=1_997_768_000_000),
        dict(seq=12, sid=10, on=2, rk=0, oc="kept", dt=100, sd=50,
             ok="typo", cause="doubling", eu="key", ei=0, ep="start", ew=1, ed=2,
             sc=0),
        dict(seq=13, sid=10, on=2, rk=1, oc="not-chosen", dt=60,
             llay="us-qwerty", mv="synth-model-1/fe25-personal/1",
             sc=-1_000_000),
        dict(seq=14, sid=11, on=2, rk=0, oc="dismissed", dt=140,
             ok="typo", cause="omission", eu="key", ei=2, ep="late", ew=2, ed=1),
        dict(seq=15, sid=11, on=2, rk=1, oc="not-chosen", dt=80,
             ok="typo", cause="omission", eu="key", ei=2, ep="late", ew=2, ed=1),
    ]
    records = {}
    for spec in raw:
        inp = _valid_inp(key)
        # default typo-compatible fields only when typo requested
        inp.update(spec)
        if inp["oc"] in ("dismissed", "retyped", "not-chosen", "not-shown"):
            inp.pop("sd", None)
        if spec["seq"] == 1:
            inp["sid"] = 0
        records[inp["seq"]] = (_rec(key, inp), kid)
    live = {k: v for k, v in records.items() if k >= 2}
    over = {"ingest_seq": 1, "write_seq": 15, "dropped_expired": 1,
            "dropped_overflow": 2, "dropped_corrupt": 1}
    img = bytearray(_synth_ring(key, live, header_over=over))
    img[256:256 + 1024] = S.pack_slot(records[1][0], kid, seq=1)
    # torn slot and foreign-ki slot
    torn_inp = _valid_inp(key, seq=41, sid=12, oc="kept", dt=250, sd=120)
    torn_slot = bytearray(S.pack_slot(_rec(key, torn_inp), kid, seq=41))
    torn_slot[5] ^= 0x5A
    img[256 + 40 * 1024:256 + 41 * 1024] = torn_slot
    foreign_inp = _valid_inp(other_key, seq=42, sid=13, oc="kept", dt=250, sd=120)
    img[256 + 41 * 1024:256 + 42 * 1024] = S.pack_slot(
        _rec(other_key, foreign_inp), other_kid, seq=42)
    img_bytes = bytes(img)
    sessions = set()
    ring_rounds = []
    split = 1_797_768_000_000
    report = analyze_ring_bytes(
        img_bytes, sessions_out=sessions, rounds_out=ring_rounds,
        split_cutoff_wt=split, ingest_binding="unbound",
        run_meta={"provided": True, "run_label": "selfcheck",
                  "setup": "synthetic", "build": "build-abc",
                  "artifact_sha256": None, "state_sha256": None,
                  "state_version": None, "layout": "sin3-p2-basic",
                  "surface": "physical", "frontend": "tsf",
                  "session_count": 1,
                  "options": {"candidate_shown_max": 2,
                              "candidate_show_exact": 0,
                              "candidate_min_margin_milli": 0,
                              "candidate_select_key": "tap",
                              "candidate_digit_select": 1,
                              "option_source": "settings"},
                  "switch": "on", "ingest_binding": "unbound", "arm": "on",
                  "provider": "absent"})
    split_method = report["_split_method"]
    _strip_split_method(report)
    if split_method != "cutoff":
        problems.append(f"explicit cutoff split_method {split_method}")
    if report["outcomes"].get("kept") != 2:
        problems.append(f"kept records {report['outcomes']}")
    if report["outcomes"].get("not-shown") != 1:
        problems.append("not-shown count")
    if report["rounds"]["selected"] != 3:
        problems.append(f"rounds selected {report['rounds']['selected']}")
    if report["rounds"]["kept"] != 2 or report["rounds"]["backspace_undone"] != 1:
        problems.append(f"rounds kept/undone {report['rounds']}")
    if report["rounds"]["dismissed"] != 2 or report["rounds"]["retyped"] != 1:
        problems.append(f"rounds dismissed/retyped {report['rounds']}")
    if report["rounds"]["pending"] != 2:
        problems.append(f"rounds pending {report['rounds']['pending']}")
    if report["rounds"]["mode_switched"] != 1 or report["rounds"]["unknown"] != 1:
        problems.append("rounds mode_switched/unknown")
    if report["overflow"] != 2 or report["expired"] != 1 or report["torn"] != 2:
        problems.append(f"counters {report['overflow']}/{report['expired']}/{report['torn']}")
    if report["coverage"]["records_stale_ignored"] < 1:
        problems.append("stale ignored not counted")
    share = report["accepted_share"]
    if share["numerator"] != 3 or share["denominator"] != 6:
        problems.append(f"accepted share {share}")
    if report["accepted_precision"]["numerator"] != 2 or \
            report["accepted_precision"]["denominator"] != 3:
        problems.append(f"accepted precision {report['accepted_precision']}")
    if report["false_offers"]["count"] != 3 or \
            report["false_offers"]["denominator"] != 6:
        problems.append(f"false offers {report['false_offers']}")
    if report["backspaces_saved_lower_bound"] != 2:
        problems.append(f"backspaces saved {report['backspaces_saved_lower_bound']}")
    if report["time_split"]["earlier"]["records"] + \
            report["time_split"]["later"]["records"] != report["records"]["valid"]:
        problems.append("time split does not partition records")
    if report["time_split"]["earlier"]["records"] != 13 or \
            report["time_split"]["later"]["records"] != 1:
        problems.append(f"time split record counts {report['time_split']['earlier']['records']}/"
                        f"{report['time_split']['later']['records']}")
    if report["time_split"]["earlier"]["rounds_shown"] != 8 or \
            report["time_split"]["later"]["rounds_shown"] != 0:
        problems.append("time split round counts")
    if report["time_split"]["records_excluded_from_ingest"] != 1 or \
            report["time_split"]["rounds_excluded_from_ingest"] != 0:
        problems.append(f"unbound time split exclusion "
                        f"{report['time_split']['records_excluded_from_ingest']}/"
                        f"{report['time_split']['rounds_excluded_from_ingest']}")
    if report["identity_ambiguous"]:
        problems.append("valid run config marked ambiguous")
    if report["ingest_controlled"] is not True:
        problems.append("unbound ingest_controlled not true")
    # mixed attribute round: seq12/13 differ on llay and mv
    llay_bucket = report["round_stats"]["latin_layout"].get("absent")
    if not llay_bucket or llay_bucket["mixed_attribute_rounds"] < 1:
        problems.append("mixed_attribute_rounds not flagged")
    # raw vs suffixed mv buckets
    if "synth-model-1/fe25-personal/1" not in report["by_version"] or \
            "fe25-personal/1" not in report["by_provider_schema"]:
        problems.append("suffixed mv derivation buckets missing")
    if report["candidate_stats"]["not_shown"]["total"] != 1:
        problems.append("candidate_stats not_shown total")
    if report["candidate_stats"]["offer_kind"].get("completion", {}).get(
            "not-chosen", 0) < 2:
        problems.append("candidate_stats not-chosen count")
    if report["coverage"]["on_counts"]["2"] != 3:
        problems.append(f"on_counts {report['coverage']['on_counts']}")
    cs = report["confidence_stats"]
    if cs["formula"] != CONFIDENCE_FORMULA_V1 or cs["mixed_formula"] is not False:
        problems.append(f"confidence formula {cs['formula']}")
    if CONFIDENCE_FORMULA_V1 not in cs.get("by_formula", {}):
        problems.append("confidence v1 by_formula missing")
    if cs["rounds_shown"] != 8 or cs["rounds_with_confidence"] != 3 or \
            cs["rounds_without_confidence"] != 5 or cs["candidates_scored"] != 6:
        problems.append(f"confidence round counts {cs}")
    if cs["candidate_pct"].get("count") != 6 or cs["candidate_pct"].get("min") != 27 or \
            cs["candidate_pct"].get("max") != 73:
        problems.append(f"confidence candidate bucket {cs['candidate_pct']}")
    if cs["top1_pct"].get("count") != 3 or cs["top1_pct"].get("p50") != 50 or \
            cs["top1_pct"].get("max") != 73:
        problems.append(f"confidence top1 bucket {cs['top1_pct']}")
    if cs["selected_pct"].get("count") != 2 or cs["selected_pct"].get("max") != 73:
        problems.append(f"confidence selected bucket {cs['selected_pct']}")
    if cs["by_outcome"].get("kept", {}).get("count") != 4 or \
            cs["by_outcome"].get("dismissed", {}).get("count") != 2:
        problems.append(f"confidence by_outcome {cs['by_outcome']}")

    meta = make_meta(img_bytes, report)
    problems += _validate_outputs(report, meta)
    if meta["input_sha256"] != hashlib.sha256(img_bytes).hexdigest() or \
            meta["input_bytes"] != len(img_bytes):
        problems.append("meta legacy ring digest mismatch")
    if meta["inputs"] != [{"role": "ring", "index": 0,
                           "sha256": hashlib.sha256(img_bytes).hexdigest(),
                           "bytes": len(img_bytes)}]:
        problems.append("meta ring input digest mismatch")
    meta2 = make_meta(img_bytes, analyze_ring_bytes(
        img_bytes, split_cutoff_wt=split, ingest_binding="unbound",
        run_meta={"provided": True, "run_label": "selfcheck",
                  "setup": "synthetic", "build": "build-abc",
                  "artifact_sha256": None, "state_sha256": None,
                  "state_version": None, "layout": "sin3-p2-basic",
                  "surface": "physical", "frontend": "tsf",
                  "session_count": 1,
                  "options": {"candidate_shown_max": 2,
                              "candidate_show_exact": 0,
                              "candidate_min_margin_milli": 0,
                              "candidate_select_key": "tap",
                              "candidate_digit_select": 1,
                              "option_source": "settings"},
                  "switch": "on", "ingest_binding": "unbound", "arm": "on",
                  "provider": "absent"}))
    # Analyze includes a temporary _split_method key; build_meta ignores it.
    meta2["time_split"] = report["time_split"]
    if meta != meta2:
        problems.append("meta is not deterministic")

    # newer schema refusal, bytes unchanged
    newer = _synth_ring(key, live, newer_schema=True)
    try:
        analyze_ring_bytes(newer)
        problems.append("newer schema was accepted")
    except NewerSchemaError:
        pass
    if bytes(newer) != bytes(_synth_ring(key, live, newer_schema=True)):
        problems.append("newer schema bytes changed")

    # legacy schema-1 ring
    leg_records = {}
    for spec_seq in (2, 4):
        inp = _valid_inp(key, seq=spec_seq, sid=spec_seq, oc="dismissed", dt=200)
        inp.pop("sd", None)
        leg_records[spec_seq] = (_rec(key, inp), kid)
    legacy_img = _synth_ring(key, leg_records, schema=S.RING_LEGACY_SCHEMA,
                             slot_count=S.RING_LEGACY_SLOTS,
                             header_over={"write_seq": 4, "ingest_seq": 0,
                                          "dropped_old_schema": 0})
    lr = _strip_split_method(analyze_ring_bytes(bytes(legacy_img)))
    if lr["schema"] != 1 or lr["dropped_old_schema"] != 0 or \
            lr["records"]["valid"] != 2:
        problems.append(f"legacy reader {lr['schema']}/{lr['records']['valid']}")
    if lr["by_cause"].get("none") != 2:
        problems.append("legacy reader cause counts")

    # mixed v1/v2 schema-2 ring: both counted, formulas never mixed under one
    # formula name, v1 absent v2 dims bucketed not-recorded/unknown
    mix = {}
    v1in = _valid_inp(key, seq=20, sid=20, oc="kept", dt=250, sd=120)
    mix[20] = (_rec(key, v1in), kid)
    v2in = _valid_inp(key, seq=21, sid=21, oc="kept", dt=250, sd=120,
                      v=2, cl="latin", co=1, ck="lexicon", cf=100,
                      cv=S.CONFIDENCE_FORMULA, mc="latin")
    mix[21] = (_rec(key, v2in), kid)
    mix_img = _synth_ring(key, mix, header_over={"write_seq": 21,
                                                 "ingest_seq": 0})
    mix_rep = _strip_split_method(analyze_ring_bytes(
        mix_img, ingest_binding="unbound"))
    if mix_rep["records"]["valid"] != 2 or mix_rep["outcomes"].get("kept") != 2:
        problems.append(f"mixed v1/v2 ring counts {mix_rep['records']}")
    if mix_rep["by_candidate_language"] != {"latin": 1, "not-recorded": 1} or \
            mix_rep["by_candidate_kind"] != {"lexicon": 1, "not-recorded": 1} or \
            mix_rep["by_opposite"] != {"1": 1, "unknown": 1} or \
            mix_rep["by_mode_change"] != {"latin": 1, "unknown": 1}:
        problems.append(f"mixed v1/v2 new dimensions {mix_rep['by_candidate_language']}/"
                        f"{mix_rep['by_candidate_kind']}/"
                        f"{mix_rep['by_opposite']}/{mix_rep['by_mode_change']}")
    mcs = mix_rep["confidence_stats"]
    if mcs.get("formula") != "mixed" or mcs.get("mixed_formula") is not True:
        problems.append(f"mixed confidence formula {mcs.get('formula')}")
    byf = mcs.get("by_formula", {})
    v1b = byf.get(CONFIDENCE_FORMULA_V1, {})
    v2b = byf.get(CONFIDENCE_FORMULA, {})
    if v1b.get("rounds_shown") != 1 or v1b.get("rounds_with_confidence") != 0 or \
            v2b.get("rounds_shown") != 1 or v2b.get("rounds_with_confidence") != 1 or \
            v2b.get("candidate_pct", {}).get("count") != 1 or \
            v2b.get("candidate_pct", {}).get("min") != 100:
        problems.append(f"mixed confidence buckets {mcs}")
    mix_meta = make_meta(mix_img, mix_rep)
    problems += [f"mixed report: {p}" for p in _validate_outputs(mix_rep, mix_meta)]

    # v2 mixed stem+particle candidate: count-only mixed bucket (#339)
    mix2_in = _valid_inp(key, seq=22, sid=22, v=2, mode="latin",
                         cl="latin", co=0, ck="mixed", cf=100,
                         cv=S.CONFIDENCE_FORMULA, mc="none",
                         oc="kept", dt=250, sd=120,
                         llay="us-qwerty")
    mix2_img = _synth_ring(key, {22: (_rec(key, mix2_in), kid)},
                           header_over={"write_seq": 22, "ingest_seq": 0})
    mix2_rep = _strip_split_method(analyze_ring_bytes(
        mix2_img, ingest_binding="unbound"))
    if mix2_rep["records"]["valid"] != 1 or \
            mix2_rep["by_candidate_kind"] != {"mixed": 1} or \
            mix2_rep["by_candidate_language"] != {"latin": 1} or \
            mix2_rep["by_opposite"] != {"0": 1} or \
            mix2_rep["by_mode_change"] != {"none": 1}:
        problems.append(f"mixed v2 candidate dims {mix2_rep['by_candidate_kind']}/"
                        f"{mix2_rep['by_candidate_language']}/"
                        f"{mix2_rep['by_opposite']}/{mix2_rep['by_mode_change']}")
    mix2_meta = make_meta(mix2_img, mix2_rep)
    problems += [f"mixed v2 report: {p}" for p in _validate_outputs(mix2_rep, mix2_meta)]

    # schema-2 header dropped_old_schema
    img2 = _synth_ring(key, live, header_over={
        "ingest_seq": 1, "write_seq": 15, "dropped_old_schema": 1})
    rep2 = _strip_split_method(analyze_ring_bytes(img2, split_cutoff_wt=split))
    if rep2["schema"] != 2 or rep2["dropped_old_schema"] != 1:
        problems.append("schema-2 dropped_old_schema")

    # both-header recovery
    recovered = _synth_ring(key, {3: records[3]}, both_headers_bad=True)
    rr = _strip_split_method(analyze_ring_bytes(recovered))
    if rr["records"]["valid"] < 1:
        problems.append("both-header recovery lost the valid slot")

    # same-second/colliding sessions and reused sid
    def one_round(seq, session_id):
        inp = _valid_inp(key, seq=seq, s=session_id, sid=1, oc="kept",
                         dt=250, sd=120)
        return _rec(key, inp), kid
    for label, s1, s2 in (
        ("different sessions", "2026-12-20T12:00:00Z", "2026-12-20T12:00:01Z"),
        ("same-second collision", "2026-12-20T12:00:00Z", "2026-12-20T12:00:00Z"),
    ):
        ms_img = _synth_ring(key, {1: one_round(1, s1), 2: one_round(2, s2)},
                             header_over={"write_seq": 2, "ingest_seq": 0})
        mr = _strip_split_method(analyze_ring_bytes(ms_img))
        if mr["rounds"]["shown"] != 2 or mr["rounds"]["selected"] != 2 or \
                mr["rounds"]["kept"] != 2:
            problems.append(f"{label}: rounds {mr['rounds']}")
        if mr["accepted_share"]["value"] != 1.0 or \
                mr["accepted_precision"]["value"] != 1.0:
            problems.append(f"{label}: share/precision")

    # valid zero-record ring vs missing/0-byte/wrong-size ring
    zero_img = _synth_ring(key, {}, header_over={"write_seq": 0, "ingest_seq": 0})
    zr = _strip_split_method(analyze_ring_bytes(zero_img))
    problems += [f"zero report: {p}" for p in S.check_report(zr)]
    if zr["records"]["valid"] != 0 or zr["rounds"]["shown"] != 0:
        problems.append("zero-record ring counts")
    if zr["identity_ambiguous"] is not True:
        problems.append("absent run meta not ambiguous")
    for bad_data in (b"", b"x" * 123):
        try:
            _ring_geometry(len(bad_data))
            problems.append("bad ring size accepted")
        except ValueError:
            pass
    try:
        _read_ring_bytes("/nonexistent/hunmin-ring")
        problems.append("missing ring accepted")
    except ValueError:
        pass

    # reset fresh seq 1 is readable, no old-epoch ignore rule
    fresh = _synth_ring(key, {1: one_round(1, session)},
                        header_over={"write_seq": 1, "ingest_seq": 0})
    fr = _strip_split_method(analyze_ring_bytes(fresh))
    if fr["records"]["valid"] != 1 or fr["rounds"]["kept"] != 1:
        problems.append("fresh seq 1 not counted")

    # --- synthetic key log with release echoes, missing started/t ----------
    with tempfile.NamedTemporaryFile("w", suffix=".jsonl", delete=False,
                                     encoding="utf-8") as kf:
        kf.write(json.dumps({"meta": {"started": session, "layout": "sin3-p2-basic",
                                       "platform": "win32", "dialect": "win32",
                                       "data": "x"}}) + "\n")
        raw_key_line = json.dumps({"in": {"base": 0x6b, "mods": 0},
                                   "commit": "", "preedit": "",
                                   "consumed": True, "mode": "hangul", "t": 100})
        kf.write(raw_key_line + "\n")
        # pre-#359 release echo (no mode, no output, consumed false)
        kf.write(json.dumps({"in": {"base": 0x6b, "mods": 0}, "commit": "",
                             "preedit": "", "consumed": False, "t": 110}) + "\n")
        kf.write(json.dumps({"in": {"base": 0x20, "mods": 0}, "commit": "안",
                             "preedit": "", "consumed": False, "mode": "hangul",
                             "t": 250}) + "\n")
        kpath = kf.name
    with tempfile.NamedTemporaryFile("w", suffix=".jsonl", delete=False,
                                     encoding="utf-8") as kf2:
        kf2.write(json.dumps({"meta": {"layout": "sin3-p2-basic",
                                       "platform": "win32", "dialect": "win32",
                                       "data": "x"}}) + "\n")
        kf2.write(json.dumps({"in": {"base": 0x6b, "mods": 0}, "commit": "",
                              "preedit": "", "consumed": True, "mode": "hangul",
                              "t": 10}) + "\n")
        kf2.write(json.dumps({"in": {"base": 0x20, "mods": 0}, "commit": "가",
                              "preedit": "", "consumed": False, "mode": "hangul",
                              "t": 20}) + "\n")
        kpath2 = kf2.name
    join_report = _strip_split_method(analyze_ring_bytes(
        img_bytes, split_cutoff_wt=split, ingest_binding="unbound"))
    ring_sessions = {r["s"] for r in []}
    # collect via analyze output sessions set
    sess = set(); rrounds = []
    analyze_ring_bytes(img_bytes, sessions_out=sess, rounds_out=rrounds,
                       split_cutoff_wt=split, ingest_binding="unbound")
    _analyze_key_logs([kpath, kpath2], join_report, sess, rrounds)
    kl = join_report["key_log"]
    if kl["presses"] != 4:
        problems.append(f"key log presses {kl['presses']}")
    if kl["release_echoes"] != 1:
        problems.append(f"key log release echoes {kl['release_echoes']}")
    if kl["events"] < 5:
        problems.append("key log events")
    if kl["missing_started"] != 1 or kl["missing_t"] != 0:
        problems.append(f"key log missing {kl['missing_started']}/{kl['missing_t']}")
    if kl["matched"] != 1 or kl["matched_rounds"] != 8:
        problems.append(f"key log matched {kl['matched']}/{kl['matched_rounds']}")
    expect_by_outcome = {
        "selected": 3, "kept": 2, "backspace_undone": 1,
        "dismissed": 2, "retyped": 1, "mode_switched": 1,
        "unknown": 1, "ambiguous": 0,
    }
    if kl["matched_rounds_by_outcome"] != expect_by_outcome:
        problems.append(f"matched_rounds_by_outcome {kl['matched_rounds_by_outcome']}")
    if join_report["coverage"]["sessions_missing_started"] != 1:
        problems.append("coverage missing_started")
    # missing t in a slot with started present
    with tempfile.NamedTemporaryFile("w", suffix=".jsonl", delete=False,
                                     encoding="utf-8") as kf3:
        kf3.write(json.dumps({"meta": {"started": session,
                                       "layout": "sin3-p2-basic",
                                       "platform": "win32", "dialect": "win32",
                                       "data": "x"}}) + "\n")
        kf3.write(json.dumps({"in": {"base": 0x6b, "mods": 0},
                              "consumed": True, "mode": "hangul"}) + "\n")
        kpath3 = kf3.name
    j3 = _strip_split_method(analyze_ring_bytes(
        img_bytes, split_cutoff_wt=split, ingest_binding="unbound"))
    _analyze_key_logs([kpath3], j3, sess, rrounds)
    if j3["key_log"]["missing_t"] != 1:
        problems.append(f"key log missing_t {j3['key_log']['missing_t']}")
    for p in (kpath, kpath2, kpath3):
        try:
            pathlib.Path(p).unlink()
        except OSError:
            pass
    join_meta = make_meta(img_bytes, join_report)
    problems += _validate_outputs(join_report, join_meta)

    # --- TSF latency logs (including capped) --------------------------------
    def lat_line(t, total, handler, drain, mode, shown, reason, refresh=5, record=6):
        return (f"t_us={t} total_us={total} handler_us={handler} "
                f"drain_us={drain} refresh_us={refresh} record_us={record} "
                f"mode={mode} shown={shown} reason={reason}")
    raw_tsf_line = lat_line(1, 30, 10, 20, "native", 1, 0)
    with tempfile.NamedTemporaryFile("w", suffix=".log", delete=False,
                                     encoding="ascii") as tf:
        tf.write(raw_tsf_line + "\n")
        tf.write(lat_line(2, 25, 5, 20, "interim", 1, 0) + "\n")
        tf.write("cap=1\n")
        tpath = tf.name
    with tempfile.NamedTemporaryFile("w", suffix=".log", delete=False,
                                     encoding="ascii") as tf2:
        tf2.write(lat_line(3, 40, 40, 0, "native", 0, 2) + "\n")
        tf2.write("garbage\n")
        tpath2 = tf2.name
    tsf = analyze_tsf_logs([tpath, tpath2])
    if tsf["aggregate"]["handled"] != 3 or tsf["aggregate"]["ignored_lines"] != 1:
        problems.append(f"tsf aggregate {tsf['aggregate']}")
    if not tsf["aggregate"]["capped"]:
        problems.append("tsf capped any")
    if len(tsf["logs"]) != 2 or tsf["logs"][0]["modes"]["native"]["handled"] != 1:
        problems.append("tsf per-log verbatim shape")
    if "quantiles" in tsf["aggregate"]["modes"]["native"]:
        problems.append("tsf aggregate carries merged quantiles")
    if tsf["aggregate"]["modes"]["native"]["reasons"] != {0: 1, 2: 1} or \
            tsf["aggregate"]["modes"]["interim"]["reasons"] != {0: 1}:
        problems.append(f"tsf aggregate reasons {tsf['aggregate']['modes']}")
    for p in (tpath, tpath2):
        try:
            pathlib.Path(p).unlink()
        except OSError:
            pass

    # --- run-meta omission normalisation + ambiguity rules ------------------
    rm_omitted = S.normalize_run_meta({
        "run_label": "run1", "layout": "sin3-p2-basic", "surface": "physical",
        "frontend": "tsf", "session_count": 1,
        "options": {"option_source": "settings", "candidate_shown_max": 2},
        "switch": "on", "ingest_binding": "unbound", "arm": "on",
        "provider": "absent"})
    if rm_omitted["artifact_sha256"] is not None or \
            rm_omitted["state_sha256"] is not None or \
            rm_omitted["state_version"] is not None:
        problems.append("run-meta omitted digests did not normalise to null")
    r_ok = _strip_split_method(analyze_ring_bytes(
        img_bytes, split_cutoff_wt=split, ingest_binding="unbound",
        run_meta=rm_omitted))
    if r_ok["identity_ambiguous"]:
        problems.append("provider absent + null state marked ambiguous")
    rm_attached = S.normalize_run_meta({
        "run_label": "run1", "session_count": 1, "ingest_binding": "unbound",
        "arm": "on", "provider": "attached"})
    r_att = _strip_split_method(analyze_ring_bytes(
        img_bytes, split_cutoff_wt=split, ingest_binding="unbound",
        run_meta=rm_attached))
    if not r_att["identity_ambiguous"]:
        problems.append("provider attached + null state not ambiguous")
    rm_badcount = dict(rm_omitted); rm_badcount["session_count"] = 9
    r_bad = _strip_split_method(analyze_ring_bytes(
        img_bytes, split_cutoff_wt=split, ingest_binding="unbound",
        run_meta=rm_badcount))
    if not r_bad["identity_ambiguous"]:
        problems.append("session_count mismatch not ambiguous")
    for field, value in (("provider", "unknown"), ("arm", "unknown")):
        rm_unknown = dict(rm_omitted)
        rm_unknown[field] = value
        r_unknown = _strip_split_method(analyze_ring_bytes(
            img_bytes, split_cutoff_wt=split, ingest_binding="unbound",
            run_meta=rm_unknown))
        if not r_unknown["identity_ambiguous"]:
            problems.append(f"{field}={value} not ambiguous")
    for bad in (
        {"unknown_key": 1},
        {"setup": "C:/path/to/setup"},
        {"setup": "two words"},
        {"build": "bad;build"},
        {"artifact_sha256": "zz"},
        {"options": {"bad_option": 1}},
    ):
        try:
            S.normalize_run_meta(bad)
            problems.append(f"invalid run meta accepted: {bad}")
        except ValueError:
            pass

    # --- FE25 option shapes and partial run-meta merge (#308 decision 4A) ---
    dflt = S.default_run_config()
    if dflt.get("provided") is not False or dflt.get("options") != {
            "candidate_shown_max": None, "candidate_show_exact": None,
            "candidate_min_margin_milli": None, "candidate_select_keys": None,
            "option_source": "default"}:
        problems.append(f"default_run_config current shape mismatch: {dflt.get('options')}")
    if "candidate_digit_select" in dflt.get("options", {}):
        problems.append("current default_run_config writes candidate_digit_select")
    if S.default_legacy_run_config().get("options") != {
            "candidate_shown_max": None, "candidate_show_exact": None,
            "candidate_min_margin_milli": None, "candidate_select_key": None,
            "candidate_digit_select": None, "option_source": "default"}:
        problems.append("legacy default shape mismatch")

    rm_cur = S.normalize_run_meta({
        "run_label": "run1", "options": {
            "candidate_shown_max": 3,
            "candidate_select_keys": "U+0031,U+0020,,,,,,",
            "option_source": "settings"}})
    if rm_cur["options"] != {
            "candidate_shown_max": 3, "candidate_show_exact": None,
            "candidate_min_margin_milli": None,
            "candidate_select_keys": "U+0031,U+0020,,,,,,",
            "option_source": "settings"}:
        problems.append(f"partial current shape merge: {rm_cur['options']}")
    # common-only options detect current and keep candidate_select_keys null
    rm_common = S.normalize_run_meta({
        "options": {"option_source": "settings", "candidate_shown_max": 2}})
    if rm_common["options"].get("candidate_select_keys") is not None or \
            "candidate_select_key" in rm_common["options"]:
        problems.append("common-only options did not normalise to current defaults")
    # legacy-only shape stays legacy and fills legacy defaults
    rm_legacy = S.normalize_run_meta({
        "options": {"candidate_select_key": "tap",
                    "candidate_digit_select": 1}})
    if rm_legacy["options"] != {
            "candidate_shown_max": None, "candidate_show_exact": None,
            "candidate_min_margin_milli": None,
            "candidate_select_key": "tap", "candidate_digit_select": 1,
            "option_source": "default"}:
        problems.append(f"partial legacy shape merge: {rm_legacy['options']}")
    # canonical selection-key grammar coverage including explicit digit/Space,
    # shared C/Python fixture vectors and bare Shift+ rejection.
    sel_fix = json.loads((ROOT / "tests" / "suggestion" /
                          "selection-key-vectors.json").read_text(encoding="utf-8"))
    for good in tuple(sel_fix.get("valid", ())) + (
                 "F1,F2,,,,,,", "U+0031,U+0020,,,,,,",
                 "Shift+U+0031,Shift+F12,,,,,,",
                 "U+0061,U+0062,U+0063,U+0064,U+0065,U+0066,U+0067,U+0068",
                 "," * 7):
        if not S.candidate_select_keys_valid(good):
            problems.append(f"valid candidate_select_keys rejected: {good}")
    worst = ",".join(["Shift+U+00%02X" % (0x61 + i) for i in range(8)])
    if len(worst) != 103 or not S.candidate_select_keys_valid(worst):
        problems.append(f"103-char canonical max invalid: {worst}")
    for bad in tuple(sel_fix.get("invalid", ())) + (
                "", ",", "F1,F1,,,,,,", "F0,,,,,,,", "F13,,,,,,,",
                "F01,,,,,,,", "U+0041,,,,,,,", "U+0021,,,,,,,",
                "U+0061,U+0061,,,,,,", "F1,F2,F3,F4,F5,F6,F7,F8,F9",
                " F1,F2,,,,,,", "U+00a1,,,,,,,",
                "Shift+,,,,,,,", "F1,Shift+,,,,,,",
                "Shift+Shift+F1,,,,,,,", worst + ",F1"):
        if S.candidate_select_keys_valid(bad):
            problems.append(f"invalid candidate_select_keys accepted: {bad}")
    if not sel_fix.get("format_roundtrip") or not sel_fix.get("format_reject"):
        problems.append("selection-key fixture missing format vectors")
    for it in sel_fix.get("format_roundtrip", ()):
        if not S.candidate_select_keys_valid(it.get("text", "")):
            problems.append(f"selection-key roundtrip fixture invalid text: {it}")
    # current-shape run_meta through analyze/report/meta/proposals (not only
    # legacy option fixtures above).
    rm_current_full = S.normalize_run_meta({
        "run_label": "selfcheck-current", "layout": "sin3-p2-basic",
        "surface": "physical", "frontend": "tsf",
        "options": {"candidate_shown_max": 3, "candidate_show_exact": 1,
                    "candidate_min_margin_milli": 0,
                    "candidate_select_keys": "U+0031,U+0020,,,,,,",
                    "option_source": "settings"},
        "switch": "on", "ingest_binding": "unbound", "arm": "on",
        "provider": "absent"})
    current_report = _strip_split_method(analyze_ring_bytes(
        img_bytes, split_cutoff_wt=split, ingest_binding="unbound",
        run_meta=rm_current_full))
    problems += [f"current-shape report: {p}"
                 for p in S.check_report(current_report)]
    want_cur_opts = {
        "candidate_shown_max": 3, "candidate_show_exact": 1,
        "candidate_min_margin_milli": 0,
        "candidate_select_keys": "U+0031,U+0020,,,,,,",
        "option_source": "settings"}
    if current_report["run_config"]["options"] != want_cur_opts:
        problems.append(f"current-shape report options {current_report['run_config']['options']}")
    current_meta = make_meta(img_bytes, current_report)
    problems += [f"current-shape meta: {p}" for p in S.check_meta(current_meta)]
    current_props = build_proposals(
        current_report, [],
        [{"role": "ring", "index": 0,
          "sha256": hashlib.sha256(img_bytes).hexdigest(),
          "bytes": len(img_bytes)}])
    problems += [f"current-shape proposals: {p}"
                 for p in S.check_proposals(current_props)]
    cur_dump = json.dumps(current_props)
    if "candidate_digit_select" in cur_dump:
        problems.append("current-shape proposals mention candidate_digit_select")
    if not any(p["target"] == "candidate_select_keys"
               for p in current_props["proposals"]):
        problems.append("current-shape proposals lack candidate_select_keys target")
    for bad_opts in (
        {"candidate_select_key": "tap", "candidate_select_keys": "F1,F2,,,,,,"},
        {"candidate_digit_select": 1, "candidate_select_keys": "F1,F2,,,,,,"},
        {"candidate_select_keys": "F1,F1,,,,,,"},
        {"candidate_select_keys": "U+0041,,,,,,,"},
        {"candidate_select_keys": "U+0021,,,,,,,"},
        {"candidate_select_keys": worst + ",F1"},
        {"candidate_digit_select": 2},
        {"candidate_digit_select": "1"},
        {"candidate_select_key": "a b"},
        {"unknown_option": 1},
    ):
        try:
            S.normalize_run_meta({"options": bad_opts})
            problems.append(f"invalid options accepted: {bad_opts}")
        except ValueError:
            pass
    # one shape validator: complete current/legacy pass; mixed/incomplete fail
    def opts_problems(opts):
        out = []
        S._check_options_complete(opts, "x.options", out)
        return out
    if opts_problems(dflt["options"]) or opts_problems(S.default_legacy_run_config()["options"]):
        problems.append("complete current/legacy option shapes rejected")
    if not opts_problems({"candidate_select_key": "tap",
                          "candidate_select_keys": "F1,F2,,,,,,"}):
        problems.append("mixed option shape not rejected")
    if not opts_problems({"candidate_select_keys": None}):
        problems.append("incomplete current option shape not rejected")
    if not opts_problems({"candidate_select_key": "tap"}):
        problems.append("incomplete legacy option shape not rejected")
    if not opts_problems({"candidate_select_keys": "F1,F1,,,,,,"}):
        problems.append("invalid current candidate_select_keys not rejected")
    if opts_problems({"candidate_digit_select": 1,
                      "candidate_shown_max": None, "candidate_show_exact": None,
                      "candidate_min_margin_milli": None,
                      "candidate_select_key": None, "option_source": "default"}):
        problems.append("legacy candidate_digit_select validation rejected valid default")

    # --- proposals no-auto-apply / insufficient_sample / invalid input -------
    prop_small = build_proposals(report, [], [{
        "role": "ring", "index": 0,
        "sha256": hashlib.sha256(img_bytes).hexdigest(), "bytes": len(img_bytes)}])
    problems += [f"proposals: {p}" for p in S.check_proposals(prop_small)]
    for p in prop_small["proposals"]:
        if p["auto_applied"] is not False:
            problems.append("proposal auto_applied not false")
    show_entries = [p for p in prop_small["proposals"]
                    if p["target_kind"] == "show_policy"]
    if not show_entries or any(p["status"] != "insufficient_sample"
                               for p in show_entries):
        problems.append("small sample show_policy not insufficient_sample")
    # enough synthetic rounds for a sufficient sample
    many = {}
    seq = 1
    for i in range(210):
        sid = 1000 + i
        inp = _valid_inp(key, seq=seq, sid=sid, oc="kept", dt=100, sd=50)
        many[seq] = (_rec(key, inp), kid)
        seq += 1
    many_img = _synth_ring(key, many, header_over={"write_seq": seq - 1,
                                                   "ingest_seq": 0})
    many_report = _strip_split_method(analyze_ring_bytes(
        many_img, ingest_binding="unbound", run_meta=rm_omitted))
    ev_summary = {"profile": "live", "layout": "dubeolsik",
                  "surface": "onscreen", "ranker": "live",
                  "metrics": {"total": 10, "suggested": 8, "top1_acc": 0.8},
                  "candidate_set_sha256": "a" * 64}
    inputs = [{"role": "ring", "index": 0,
               "sha256": hashlib.sha256(many_img).hexdigest(),
               "bytes": len(many_img)}]
    prop_big = build_proposals(many_report, [ev_summary], inputs)
    problems += [f"proposals big: {p}" for p in S.check_proposals(prop_big)]
    show_big = [p for p in prop_big["proposals"]
                if p["target_kind"] == "show_policy"]
    if not show_big or any(p["status"] != "proposed" for p in show_big):
        problems.append("sufficient sample show_policy not proposed")
    if show_big and not any(p["evidence"]["kind"] == "completion"
                            for p in show_big):
        problems.append("show_policy lacks per-kind cell evidence")
    guard_big = [p for p in prop_big["proposals"]
                 if p["target_kind"] == "guard"]
    if not guard_big or any(p["status"] != "proposed" for p in guard_big):
        problems.append("guard proposals with held-out+live sample not proposed")
    weight_big = [p for p in prop_big["proposals"]
                  if p["target_kind"] in ("ranking_weight", "error_cost",
                                          "error_prior")]
    if not weight_big or not any(p["evidence"]["surface"] == "physical"
                                 for p in weight_big):
        problems.append("weight/error proposals lack per-surface evidence")
    if any(p["status"] != "insufficient_evidence" for p in weight_big):
        problems.append("weight/error proposals without artifact not insufficient_evidence")
    if "candidate_set_sha256" in json.dumps(prop_big):
        problems.append("candidate_set_sha256 leaked into proposals")
    # multiple --eval-result inputs aggregate deterministically, order-independent
    rm_artifact = dict(rm_omitted)
    rm_artifact["artifact_sha256"] = "b" * 64
    many_artifact = _strip_split_method(analyze_ring_bytes(
        many_img, ingest_binding="unbound", run_meta=rm_artifact))
    ev_low = {"profile": "live", "layout": "dubeolsik",
              "surface": "onscreen", "ranker": "live",
              "metrics": {"total": 100, "suggested": 90,
                          "top1_acc": 0.2, "top3_acc": 0.3}}
    ev_high = {"profile": "baseline-r5-key", "layout": "sin3-p2-basic",
               "surface": "physical", "ranker": "lexfreq",
               "metrics": {"total": 300, "suggested": 280,
                           "top1_acc": 0.9, "top3_acc": 0.95}}
    S.validate_eval_result(ev_low)
    S.validate_eval_result(ev_high)
    prop_a = build_proposals(many_artifact, [ev_low, ev_high], inputs)
    prop_b = build_proposals(many_artifact, [ev_high, ev_low], inputs)
    if prop_a != prop_b:
        problems.append("multi eval-result proposal output is order-dependent")
    problems += [f"proposals multi-eval: {p}" for p in S.check_proposals(prop_a)]
    weight_a = [p for p in prop_a["proposals"]
                if p["target_kind"] == "ranking_weight"]
    if not weight_a or any(p["status"] != "proposed" or
                           p["direction"] != "hold_weights" for p in weight_a):
        problems.append("weighted multi-eval direction not hold_weights")
    weight_low = [p for p in build_proposals(
        many_artifact, [ev_low], inputs)["proposals"]
        if p["target_kind"] == "ranking_weight"]
    if not weight_low or any(p["direction"] != "increase_context_weight"
                             for p in weight_low):
        problems.append("single low-eval direction not increase_context_weight")
    # invalid eval results rejected (queries / unknown field / leaks / types /
    # non-finite numbers / empty rows / bad comparison fields)
    base_metric = {"total": 1, "suggested": 1, "top1_acc": 1.0, "top3_acc": 1.0}
    for bad in (
        {"profile": "live", "queries": []},
        {"profile": "live", "other": 1},
        {"profile": "live", "candidate_set_sha256": "abc"},
        {"profile": "RAW_LEAK_WORD", "layout": "dubeolsik",
         "surface": "onscreen", "ranker": "live", "metrics": base_metric},
        {"profile": "live", "layout": "C:/private/path",
         "surface": "onscreen", "ranker": "live", "metrics": base_metric},
        {"profile": "live", "layout": "dubeolsik",
         "surface": "onscreen", "ranker": "live",
         "metrics": {"total": 1, "suggested": 1, "top1_acc": "text"}},
        {"profile": "live", "layout": "dubeolsik",
         "surface": "onscreen", "ranker": "live",
         "metrics": {"total": 1, "suggested": 1, "top1_acc": float("nan")}},
        {"profile": "live", "layout": "dubeolsik",
         "surface": "onscreen", "ranker": "live",
         "metrics": {"total": 1, "suggested": 1, "top3_acc": float("inf")}},
        {"profile": "live", "layout": "dubeolsik",
         "surface": "onscreen", "ranker": "live", "metrics": base_metric,
         "by_class": {"completion": {"total": 1, "suggested": 1,
                                     "top1_acc": float("nan")}}},
        {"profile": "live", "layout": "dubeolsik",
         "surface": "onscreen", "ranker": "live", "metrics": {}},
        {"profile": "live", "layout": "dubeolsik",
         "surface": "onscreen", "ranker": "live", "metrics": base_metric,
         "by_class": {"completion": {}}},
        {"profile": "live", "layout": "dubeolsik",
         "surface": "onscreen", "ranker": "live", "metrics": base_metric,
         "comparison": {"status": "RAW_LEAK_WORD"}},
        {"profile": "live", "layout": "dubeolsik",
         "surface": "onscreen", "ranker": "live", "metrics": base_metric,
         "comparison": {"status": "reproduced", "tolerance_pp": float("nan")}},
        {"profile": "live", "layout": "dubeolsik",
         "surface": "onscreen", "ranker": "live", "metrics": base_metric,
         "comparison": {"status": "reproduced", "tolerance_pp": -1}},
        {"profile": "live", "layout": "dubeolsik",
         "surface": "onscreen", "ranker": "live", "metrics": base_metric,
         "comparison": {"status": "reproduced", "tolerance_pp": "0.05"}},
    ):
        try:
            S.validate_eval_result(bad)
            problems.append(f"invalid eval result accepted: {bad}")
        except ValueError:
            pass
    valid_comp_eval = {
        "profile": "live", "layout": "dubeolsik",
        "surface": "onscreen", "ranker": "live", "metrics": base_metric,
        "by_class": {"completion": dict(base_metric)},
        "comparison": {"expected": "expected.json", "tolerance_pp": 0.05,
                       "failures": [], "ok": True, "equality_eligible": True,
                       "status": "reproduced"},
    }
    try:
        S.validate_eval_result(valid_comp_eval)
    except ValueError as exc:
        problems.append(f"valid eval result rejected: {exc}")
    # proposal evidence value types and nested options are validated
    import copy
    bad_prop = copy.deepcopy(prop_big)
    for entry in bad_prop["proposals"]:
        em = entry["evidence"]["counts"]["eval_metrics"]
        if em:
            em[0]["profile"] = "RAW_LEAK_WORD"
            break
    if not S.check_proposals(bad_prop):
        problems.append("invalid proposal eval profile accepted")
    bad_prop2 = copy.deepcopy(prop_big)
    bad_prop2["proposals"][0]["evidence"]["run_config"]["options"]["option_source"] = "bogus"
    if not S.check_proposals(bad_prop2):
        problems.append("invalid nested proposal option accepted")

    # --- allowlist/digest/privacy scans over report/meta/proposals/stdout ----
    for label, obj, kind in (("report", report, "report"),
                             ("meta", meta, "meta"),
                             ("proposals", prop_big, "proposals")):
        problems += S.digest_problems(kind, obj)
    blobs = [json.dumps(report, ensure_ascii=False),
             json.dumps(meta, ensure_ascii=False),
             json.dumps(prop_big, ensure_ascii=False),
             _human_summary(report)]
    problems += S.privacy_problems(
        blobs, words=words, session_ids=[session],
        paths=["/tmp/x", kpath if False else "/nonexistent/hunmin-ring"],
        key_id=kid.hex(), key_hex=key.hex(),
        raw_lines=[raw_tsf_line, raw_key_line],
        candidate_set_sha256="a" * 64)
    # negative digest scans: embedded 64-hex and disallowed paths are caught
    if not S.digest_problems("report", {"x": "prefix" + "a" * 64}):
        problems.append("embedded 64-hex digest not caught")
    if not S.digest_problems("meta", {"run_config": {
            "artifact_sha256": "x" + "a" * 64}}):
        problems.append("malformed digest at allowed path not caught")
    if S.digest_problems("meta", {"run_config": {
            "artifact_sha256": "a" * 64, "state_sha256": None}}):
        problems.append("allowed meta digest location rejected")
    if not S.privacy_problems(["prefix" + "a" * 64],
                              candidate_set_sha256="a" * 64):
        problems.append("embedded candidate_set_sha256 not caught")
    # 64-hex appears only in the exact digest locations
    for label, obj, kind in (("report", report, "report"),
                             ("meta", meta, "meta"),
                             ("proposals", prop_big, "proposals")):
        if S.digest_problems(kind, obj):
            problems.append(f"{label} digest locations")

    # --- CLI: missing/0-byte/wrong-size ring, stdout/out allowlists, deterministic
    # multi-input meta, --eval-result candidate_set_sha256 never emitted --------
    with tempfile.TemporaryDirectory(prefix="hunmin-sr-") as td:
        root = pathlib.Path(td)
        ring_path = root / "suggestion-ring"
        ring_path.write_bytes(img_bytes)
        out1 = root / "out1"
        out2 = root / "out2"
        prop_path = root / "proposals.json"
        run_meta_path = root / "run-meta.json"
        run_meta_path.write_text(json.dumps({
            "run_label": "selfcheck", "setup": "synthetic", "build": "build-abc",
            "artifact_sha256": None, "state_sha256": None, "state_version": None,
            "layout": "sin3-p2-basic", "surface": "physical", "frontend": "tsf",
            "session_count": 1,
            "options": {"candidate_shown_max": 2, "candidate_show_exact": 0,
                        "candidate_min_margin_milli": 0,
                        "candidate_select_key": "tap",
                        "candidate_digit_select": 1,
                        "option_source": "settings"},
            "switch": "on", "ingest_binding": "unbound", "arm": "on",
            "provider": "absent"}), encoding="utf-8")
        kl_path = root / "key.jsonl"
        raw_cli_key_line = json.dumps({"in": {"base": 0x6b, "mods": 0},
                                       "consumed": True, "mode": "hangul",
                                       "t": 100, "commit": "",
                                       "preedit": ""})
        kl_path.write_text(json.dumps({"meta": {"started": session,
                                                "layout": "sin3-p2-basic",
                                                "platform": "win32",
                                                "dialect": "win32",
                                                "data": "x"}}) + "\n" +
                           raw_cli_key_line + "\n",
                           encoding="utf-8")
        tsf_path = root / "lat.log"
        tsf_path.write_text(lat_line(1, 30, 10, 20, "native", 1, 0) + "\n",
                            encoding="utf-8")
        eval_path = root / "summary.json"
        eval_path.write_text(json.dumps({
            "profile": "live", "layout": "dubeolsik",
            "surface": "onscreen", "ranker": "live",
            "metrics": {"total": 10, "suggested": 8, "top1_acc": 0.8},
            "candidate_set_sha256": "a" * 64}), encoding="utf-8")
        common = ["--ring", str(ring_path), "--key-log", str(kl_path),
                  "--tsf-latency-log", str(tsf_path),
                  "--eval-result", str(eval_path),
                  "--run-meta", str(run_meta_path),
                  "--split-cutoff-wt", str(split)]
        buf = io.StringIO()
        with contextlib.redirect_stdout(buf):
            rc = main(["suggestion-record.py", *common, "--out", str(out1),
                       "--proposals-out", str(prop_path), "--json"])
        if rc != 0:
            problems.append(f"CLI run1 rc={rc}")
        buf2 = io.StringIO()
        with contextlib.redirect_stdout(buf2):
            rc2 = main(["suggestion-record.py", *common, "--out", str(out2)])
        if rc2 != 0:
            problems.append(f"CLI run2 rc={rc2}")
        if not (out1 / "meta.json").is_file() or not (out2 / "meta.json").is_file():
            problems.append("CLI meta not written")
        else:
            m1 = (out1 / "meta.json").read_bytes()
            m2 = (out2 / "meta.json").read_bytes()
            if m1 != m2:
                problems.append("multi-input meta.json not deterministic")
            meta_obj = json.loads(m1.decode("utf-8"))
            roles = [i["role"] for i in meta_obj["inputs"]]
            if roles != ["ring", "key_log", "tsf_latency_log", "eval_result",
                         "run_meta"]:
                problems.append(f"multi-input order {roles}")
            if meta_obj["split_method"] != "cutoff":
                problems.append("meta split_method not cutoff")
            problems += [f"CLI meta: {p}" for p in S.check_meta(meta_obj)]
        if prop_path.is_file():
            pobj = json.loads(prop_path.read_text(encoding="utf-8"))
            problems += [f"CLI proposals: {p}" for p in S.check_proposals(pobj)]
        else:
            problems.append("CLI proposals not written")
        all_outputs = [buf.getvalue(), buf2.getvalue()]
        for f in (out1 / "report.json", out1 / "meta.json",
                  out2 / "report.json", out2 / "meta.json", prop_path):
            if f.is_file():
                all_outputs.append(f.read_text(encoding="utf-8"))
        joined = "\n".join(all_outputs)
        if "candidate_set_sha256" in joined or "a" * 64 in joined:
            problems.append("CLI emitted candidate_set_sha256")
        problems += S.privacy_problems(
            all_outputs, words=words, session_ids=[session],
            paths=[str(root), str(ring_path), str(kl_path), str(tsf_path),
                   str(eval_path), str(run_meta_path)],
            key_id=kid.hex(), key_hex=key.hex(),
            raw_lines=[raw_tsf_line, raw_key_line, raw_cli_key_line],
            candidate_set_sha256="a" * 64)
        # human-readable stdout is the same no-text surface
        hbuf = io.StringIO()
        with contextlib.redirect_stdout(hbuf):
            rh = main(["suggestion-record.py", "--ring", str(ring_path)])
        if rh != 0:
            problems.append(f"CLI human rc={rh}")
        problems += S.privacy_problems(
            [hbuf.getvalue()], words=words, session_ids=[session],
            paths=[str(root), str(ring_path)], key_id=kid.hex(),
            key_hex=key.hex(),
            raw_lines=[raw_tsf_line, raw_key_line, raw_cli_key_line])
        # missing / zero-byte / wrong-size rings exit nonzero and write no report
        bad_out = root / "bad-out"
        for label, contents in (("missing", None), ("zero", b""),
                                ("wrong", b"x" * 123)):
            p = root / f"bad-{label}"
            if contents is not None:
                p.write_bytes(contents)
            with contextlib.redirect_stderr(io.StringIO()):
                rc_bad = main(["suggestion-record.py", "--ring", str(p),
                               "--out", str(bad_out)])
            if rc_bad == 0:
                problems.append(f"{label} ring accepted")
            if (bad_out / "report.json").exists():
                problems.append(f"{label} ring wrote a report")
        # invalid run-meta / eval-result inputs exit nonzero and write nothing
        bad_meta = root / "bad-meta.json"
        bad_meta.write_text(json.dumps({"setup": "C:/path/x"}), encoding="utf-8")
        with contextlib.redirect_stderr(io.StringIO()):
            if main(["suggestion-record.py", "--ring", str(ring_path),
                     "--run-meta", str(bad_meta), "--out", str(bad_out)]) == 0:
                problems.append("invalid run-meta accepted")
        bad_eval = root / "bad-eval.json"
        bad_eval.write_text(json.dumps({"profile": "live", "queries": []}),
                            encoding="utf-8")
        with contextlib.redirect_stderr(io.StringIO()):
            if main(["suggestion-record.py", "--ring", str(ring_path),
                     "--eval-result", str(bad_eval), "--out", str(bad_out)]) == 0:
                problems.append("eval-result with queries accepted")
        if (bad_out / "report.json").exists():
            problems.append("invalid inputs wrote a report")
        # unreadable key log exits nonzero with filename-only stderr
        bad_key_dir = root / "keydir"
        bad_key_dir.mkdir()
        errbuf = io.StringIO()
        with contextlib.redirect_stderr(errbuf):
            rk = main(["suggestion-record.py", "--ring", str(ring_path),
                       "--key-log", str(bad_key_dir), "--out", str(bad_out)])
        if rk == 0:
            problems.append("unreadable key log accepted")
        if str(root) in errbuf.getvalue():
            problems.append("key-log OSError leaked a full path")
        if "keydir" not in errbuf.getvalue():
            problems.append("key-log OSError lacks the file name")
        # valid zero-record ring exits 0 and writes a zero-count report
        zero_path = root / "zero-ring"
        zero_path.write_bytes(zero_img)
        zero_out = root / "zero-out"
        with contextlib.redirect_stdout(io.StringIO()):
            rz = main(["suggestion-record.py", "--ring", str(zero_path),
                       "--out", str(zero_out), "--json"])
        if rz != 0 or not (zero_out / "report.json").is_file() or \
                not (zero_out / "meta.json").is_file():
            problems.append("zero-record CLI exit/report")
        else:
            zrep = json.loads((zero_out / "report.json").read_text(encoding="utf-8"))
            zmeta = json.loads((zero_out / "meta.json").read_text(encoding="utf-8"))
            if zrep["records"]["valid"] != 0 or zrep["rounds"]["shown"] != 0:
                problems.append("zero-record CLI counts")
            problems += [f"zero CLI report: {p}" for p in S.check_report(zrep)]
            problems += [f"zero CLI meta: {p}" for p in S.check_meta(zmeta)]

    if problems:
        for p in problems:
            print("FAIL:", p, file=sys.stderr)
        return 1
    print("suggestion-record selfcheck ok: 42-field vector matrix, rounds/"
          "candidates/features, confidence vectors/stats, key-log join, TSF multi-log, "
          "coverage/run_config, option shapes/selection-key codec, digests/allowlists, "
          "time split, proposals no-auto-apply, zero/missing ring")
    return 0


def main(argv):
    ap = argparse.ArgumentParser(add_help=True)
    ap.add_argument("--ring")
    ap.add_argument("--key-log", action="append", default=[])
    ap.add_argument("--tsf-latency-log", action="append", default=[])
    ap.add_argument("--run-meta")
    ap.add_argument("--eval-result", action="append", default=[])
    ap.add_argument("--split-cutoff-wt", type=int)
    ap.add_argument("--json", action="store_true")
    ap.add_argument("--out")
    ap.add_argument("--proposals-out")
    ap.add_argument("--selfcheck", action="store_true")
    args = ap.parse_args(argv[1:])
    if args.selfcheck:
        return selfcheck()
    if not args.ring:
        ap.error("--ring is required unless --selfcheck")
    if args.split_cutoff_wt is not None and args.split_cutoff_wt < 0:
        print("suggestion-record: --split-cutoff-wt must be non-negative",
              file=sys.stderr)
        return 2

    # Read and validate all inputs before writing any output.
    try:
        data = _read_ring_bytes(args.ring)
    except ValueError as exc:
        print(f"suggestion-record: {exc}; no report written", file=sys.stderr)
        return 2

    run_meta = None
    input_items = []
    if args.run_meta:
        try:
            raw = _file_digest(args.run_meta)
        except ValueError as exc:
            print(f"suggestion-record: {exc}", file=sys.stderr)
            return 2
        try:
            obj = json.loads(raw.decode("utf-8"))
            run_meta = S.normalize_run_meta(obj)
        except (UnicodeDecodeError, json.JSONDecodeError, ValueError) as exc:
            print(f"suggestion-record: invalid --run-meta: {exc}", file=sys.stderr)
            return 2
        run_meta["provided"] = True

    eval_summaries = []
    for path in args.eval_result:
        try:
            raw = _file_digest(path)
        except ValueError as exc:
            print(f"suggestion-record: {exc}", file=sys.stderr)
            return 2
        try:
            obj = json.loads(raw.decode("utf-8"))
            S.validate_eval_result(obj)
        except (UnicodeDecodeError, json.JSONDecodeError, ValueError) as exc:
            print(f"suggestion-record: invalid --eval-result: {exc}",
                  file=sys.stderr)
            return 2
        eval_summaries.append(obj)

    try:
        tsf = analyze_tsf_logs(args.tsf_latency_log)
    except (ValueError, OSError) as exc:
        print(f"suggestion-record: {exc}", file=sys.stderr)
        return 2

    # Deterministic input list: ring, key_log CLI order, tsf CLI order,
    # eval_result CLI order, run_meta.
    input_items.append({
        "role": "ring", "index": 0,
        "sha256": hashlib.sha256(data).hexdigest(), "bytes": len(data),
    })
    for i, path in enumerate(args.key_log):
        try:
            raw = _file_digest(path)
        except ValueError as exc:
            print(f"suggestion-record: {exc}", file=sys.stderr)
            return 2
        input_items.append({
            "role": "key_log", "index": i,
            "sha256": hashlib.sha256(raw).hexdigest(), "bytes": len(raw),
        })
    for i, path in enumerate(args.tsf_latency_log):
        try:
            raw = _file_digest(path)
        except ValueError as exc:
            print(f"suggestion-record: {exc}", file=sys.stderr)
            return 2
        input_items.append({
            "role": "tsf_latency_log", "index": i,
            "sha256": hashlib.sha256(raw).hexdigest(), "bytes": len(raw),
        })
    for i, path in enumerate(args.eval_result):
        raw = _file_digest(path)
        input_items.append({
            "role": "eval_result", "index": i,
            "sha256": hashlib.sha256(raw).hexdigest(), "bytes": len(raw),
        })
    if args.run_meta:
        raw = _file_digest(args.run_meta)
        input_items.append({
            "role": "run_meta", "index": 0,
            "sha256": hashlib.sha256(raw).hexdigest(), "bytes": len(raw),
        })

    ring_sessions = set()
    ring_rounds = []
    binding = (run_meta or {}).get("ingest_binding", "unknown")
    try:
        report = analyze_ring_bytes(
            data, sessions_out=ring_sessions, rounds_out=ring_rounds,
            split_cutoff_wt=args.split_cutoff_wt, ingest_binding=binding,
            run_meta=run_meta)
    except NewerSchemaError as exc:
        print(f"suggestion-record: {exc}; file left untouched", file=sys.stderr)
        return 3
    split_method = report.pop("_split_method", "midpoint")

    if args.key_log:
        try:
            _analyze_key_logs(args.key_log, report, ring_sessions, ring_rounds)
        except (ValueError, OSError) as exc:
            print(f"suggestion-record: {exc}", file=sys.stderr)
            return 2

    report["tsf_latency"] = tsf
    flags = {
        "split_cutoff_provided": args.split_cutoff_wt is not None,
        "run_meta_provided": bool(args.run_meta),
        "eval_result_count": len(args.eval_result),
        "key_log_count": len(args.key_log),
        "tsf_latency_log_count": len(args.tsf_latency_log),
    }
    meta = make_meta(data, report, inputs=input_items, flags=flags,
                     split_method=split_method)
    proposals = None
    if args.proposals_out:
        proposals = build_proposals(report, eval_summaries, input_items)
    problems = _validate_outputs(report, meta, proposals)
    if problems:
        for p in problems[:20]:
            print("FAIL:", p, file=sys.stderr)
        return 4

    if args.out:
        outdir = pathlib.Path(args.out)
        outdir.mkdir(parents=True, exist_ok=True)
        (outdir / "report.json").write_text(
            json.dumps(report, sort_keys=True, indent=2) + "\n", encoding="utf-8")
        (outdir / "meta.json").write_text(
            json.dumps(meta, sort_keys=True, indent=2) + "\n", encoding="utf-8")
    if args.proposals_out:
        outpath = pathlib.Path(args.proposals_out)
        outpath.parent.mkdir(parents=True, exist_ok=True)
        outpath.write_text(
            json.dumps(proposals, sort_keys=True, indent=2) + "\n",
            encoding="utf-8")
    if args.json:
        print(json.dumps(report, sort_keys=True))
    else:
        print(_human_summary(report))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
