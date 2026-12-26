#!/usr/bin/env python3
# SPDX-License-Identifier: LGPL-2.1-or-later
"""The shared candidate suggestion-record contract -- the ONE reader-side home.

Docs: docs/DESIGN-SUGGESTION-RECORD.md (approved revision 3), docs/SPEC-FRONTEND.md
FE25, issue #428.

This module carries the field order, the canonical renderer/validator, CRC-32,
HMAC-SHA-256 domains, ring header/slot framing and the state byte layout. The C
writer (frontends/common/suggestion/), the Kotlin writer (SuggestionRecordWriter.kt) and
the reader tool (tools/suggestion-record.py) all implement the same bytes; the
fixture tests/suggestion/vector.json pins all three.

The production writers never read this module or the fixture.
"""
from __future__ import annotations

import hashlib
import hmac
import json
import math
import pathlib
import re
import struct
import zlib

ROOT = pathlib.Path(__file__).resolve().parent.parent

# ---------------------------------------------------------------------------
# Record schema (docs/DESIGN-SUGGESTION-RECORD.md §1)
# ---------------------------------------------------------------------------
# Field order is the canonical JSON order.  `optional` says whether the field
# is omitted when absent; every other field is always present.
FIELD_ORDER = (
    "crc", "v", "ki", "seq", "s", "wt", "t", "dt", "sd", "lat", "mv", "sf",
    "fe", "lay", "llay", "mode", "ok", "cause", "eu", "ei", "ep", "ew", "ed",
    "gm", "fm", "fq", "mr", "cx", "ec", "kf", "kr", "kh", "sc", "rk", "on",
    "sid", "shown", "sh", "th", "ph", "fh", "oc",
)
FIELD_ORDER_V2 = FIELD_ORDER + ("cl", "co", "ck", "cf", "cv", "mc")

OPTIONAL_FIELDS = frozenset(("sd", "llay", "kh", "ph", "fh"))

# Logical types / caps.  Strings are restricted to the ASCII allowlist with no
# escaping; hex strings are lowercase hex of the stated length.
STRING_RE = re.compile(r"^[A-Za-z0-9._:/%+-]+$")
HEX_RE = re.compile(r"^[0-9a-f]+$")
SESSION_RE = re.compile(r"^[0-9]{4}-[0-9]{2}-[0-9]{2}T[0-9]{2}:[0-9]{2}:[0-9]{2}Z$")

# Domain sizes.
U8 = (0, 255)
U16 = (0, 65535)
U32 = (0, 4294967295)
U64 = (0, 18446744073709551615)
I32 = (-2147483648, 2147483647)
UINT64_MAX = 18446744073709551615
UINT32_MAX = 4294967295

ENUMS = {
    "sf": ("physical", "onscreen"),
    "fe": ("tsf", "fcitx5", "ibus", "android"),
    "mode": ("hangul", "latin"),
    "ok": ("completion", "typo"),
    "cause": (
        "none", "physical-neighbour", "transposition-rollover",
        "rare-key-recall", "omission", "doubling", "onscreen-neighbour",
        "digit-in-word", "space-in-word", "unknown", "insertion",
    ),
    "eu": ("none", "key", "syllable"),
    "ep": ("none", "start", "middle", "late"),
    "oc": (
        "pending", "kept", "dismissed", "retyped", "backspace-undone",
        "not-chosen", "mode-switched", "unknown", "not-shown",
    ),
}
CANDIDATE_LANGUAGES = ("hangul", "latin")
CANDIDATE_KINDS = (
    "lexicon", "dictionary", "command", "compound", "ending", "user",
    "mixed", "other",
)
MODE_CHANGES = ("none", "hangul", "latin", "unknown")
CONFIDENCE_FORMULA_V1 = "relative-shown-softmax-v1"
CONFIDENCE_FORMULA = "relative-shown-softmax-v2"
CONFIDENCE_FORMULAS = frozenset((CONFIDENCE_FORMULA,))
ENUMS_V2 = {
    "cl": CANDIDATE_LANGUAGES,
    "ck": CANDIDATE_KINDS,
    "mc": MODE_CHANGES,
}

TYPO_CAUSES = tuple(c for c in ENUMS["cause"] if c != "none")
KNOWN_TYPO_CAUSES = tuple(c for c in TYPO_CAUSES if c != "unknown")

# Calibration cause order is the §1.3 enum order 0..10 (insertion appended last).
CAUSE_INDEX = {name: i for i, name in enumerate(ENUMS["cause"])}

GM_BITS = 0x0003
FM_BITS = 0x003F

# Ring constants (§3 / §467.3). Schema 2 is current; schema 1 is read-only legacy.
RING_MAGIC = b"HUNSUG01"
RING_SCHEMA = 2
RING_HEADER_BYTES = 128
RING_SLOTS = 1024
RING_SLOT_BYTES = 1024
RING_SLOT_DATA = 1023
RING_HEADER_OFFSETS = (0, 128)
RING_FILE_BYTES = 256 + RING_SLOTS * RING_SLOT_BYTES  # 1048832
RING_LEGACY_SCHEMA = 1
RING_LEGACY_SLOTS = 512
RING_LEGACY_SLOT_BYTES = 1024
RING_LEGACY_FILE_BYTES = 256 + RING_LEGACY_SLOTS * RING_LEGACY_SLOT_BYTES  # 524544
RING_MAX_AGE_MS = 3_600_000
INGEST_TIMER_MS = 15_000
RING_LAYOUTS = {
    RING_LEGACY_SCHEMA: (RING_LEGACY_SLOTS, RING_LEGACY_SLOT_BYTES),
    RING_SCHEMA: (RING_SLOTS, RING_SLOT_BYTES),
}

# State constants (§5).
STATE_MAGIC = b"HUNST001"
STATE_SCHEMA = 1
STATE_HEADER_BYTES = 256
STATE_FILE_BYTES = 265616
STATE_SNAPSHOT_A = "suggestion-state-a"
STATE_SNAPSHOT_B = "suggestion-state-b"
STATE_WORDS = (256, 4096, 32)
STATE_PREFIXES = (131328, 4096, 28)
STATE_MRU = (246016, 512, 24)
STATE_KEYS = (258304, 256, 24)
STATE_CALIBRATION = (264448, 64, 12)
STATE_WINDOW = (265216, 50, 8)
WINDOW_CODES = {0: "empty", 1: "kept", 2: "selected-undone", 3: "dismissed", 4: "retyped"}

# Allowed output fields for the reader's count-only report/meta/proposals and
# its input contracts (docs/DESIGN-SUGGESTION-RECORD.md #464).
REPORT_KEYS = frozenset((
    "schema", "tool_version", "records", "rounds", "outcomes", "candidates",
    "overflow", "expired", "torn", "dropped_encode", "dropped_corrupt",
    "dropped_old_schema", "accepted_share", "accepted_precision",
    "latency_us", "dt_ms", "sd_ms", "by_version", "by_surface",
    "by_layout", "by_kind", "by_cause", "time_split", "key_log",
    "by_frontend", "by_guard", "by_latin_layout", "by_base_version",
    "by_provider_schema", "by_candidate_language", "by_candidate_kind",
    "by_opposite", "by_mode_change", "round_stats", "candidate_stats",
    "feature_stats", "ew_stats", "ed_stats", "confidence_stats", "false_offers",
    "backspaces_saved_lower_bound", "sessions", "tsf_latency", "coverage",
    "run_config", "ingest_binding", "ingest_controlled",
    "identity_ambiguous",
))

META_KEYS = frozenset((
    "schema", "tool_version", "sources", "input_sha256", "input_bytes",
    "schema_in", "records", "rounds", "outcomes", "candidates", "overflow",
    "expired", "torn", "dropped_encode", "dropped_corrupt",
    "dropped_old_schema", "accepted_share", "accepted_precision",
    "latency_us", "dt_ms", "sd_ms", "by_version", "by_surface",
    "by_layout", "by_kind", "by_cause", "time_split", "inputs", "flags",
    "split_method", "coverage", "run_config", "ingest_binding",
    "ingest_controlled", "identity_ambiguous", "tsf_latency", "key_log",
    "confidence_stats", "by_candidate_language", "by_candidate_kind",
    "by_opposite", "by_mode_change",
))

PROPOSAL_KEYS = frozenset((
    "schema", "tool_version", "source", "inputs", "proposals",
))

RUN_META_KEYS = frozenset((
    "run_label", "setup", "build", "artifact_sha256", "state_sha256",
    "state_version", "layout", "surface", "frontend", "session_count",
    "options", "switch", "ingest_binding", "arm", "provider",
))

EVAL_RESULT_KEYS = frozenset((
    "profile", "layout", "surface", "ranker", "operators", "guards",
    "metrics", "by_class", "by_prefix", "comparison",
    "candidate_set_sha256",
))

CURRENT_OPTION_VALUE_KEYS = (
    "candidate_shown_max", "candidate_show_exact",
    "candidate_min_margin_milli", "candidate_select_keys",
)
LEGACY_OPTION_VALUE_KEYS = (
    "candidate_shown_max", "candidate_show_exact",
    "candidate_min_margin_milli", "candidate_select_key",
    "candidate_digit_select",
)
CURRENT_OPTION_KEYS = frozenset(CURRENT_OPTION_VALUE_KEYS + ("option_source",))
LEGACY_OPTION_KEYS = frozenset(LEGACY_OPTION_VALUE_KEYS + ("option_source",))
OPTION_KEYS = CURRENT_OPTION_KEYS | LEGACY_OPTION_KEYS
LEGACY_ONLY_OPTION_KEYS = frozenset(("candidate_select_key",
                                     "candidate_digit_select"))
CURRENT_ONLY_OPTION_KEYS = frozenset(("candidate_select_keys",))
CANDIDATE_SELECT_KEYS_MAX = 103
CANDIDATE_SELECT_KEYS_DEFAULT = "F1,F2,,,,,,"
OPTION_SOURCES = ("env", "registry", "settings", "ui", "default")
INPUT_KEYS = frozenset(("role", "index", "sha256", "bytes"))
INPUT_ROLES = ("ring", "key_log", "tsf_latency_log", "eval_result", "run_meta")

COVERAGE_KEYS = frozenset((
    "on_counts", "duration_ms", "sessions_with_records",
    "sessions_missing_started", "rounds_shown", "records_valid",
    "records_torn", "records_stale_ignored", "dropped_overflow",
    "dropped_expired", "dropped_encode", "dropped_corrupt",
    "dropped_old_schema",
))

RUN_CONFIG_KEYS = frozenset((
    "provided", "run_label", "setup", "build", "artifact_sha256",
    "state_sha256", "state_version", "layout", "surface", "frontend",
    "session_count", "options", "switch", "ingest_binding", "arm",
    "provider",
))

QUANTILE_KEYS = frozenset(("count", "min", "p50", "p90", "p99", "max"))
TSF_QUANTILE_KEYS = frozenset(("count", "min", "p50", "p90", "p95", "max"))
RATIO_KEYS = frozenset(("numerator", "denominator", "value"))
FALSE_OFFER_KEYS = frozenset(("count", "denominator", "value"))
RECORDS_KEYS = frozenset(("seen", "valid", "live", "torn", "pending"))
ROUNDS_KEYS = frozenset((
    "shown", "selected", "kept", "dismissed", "retyped", "ambiguous",
    "mode_switched", "unknown", "decided", "backspace_undone",
    "false_offers", "pending",
))
CANDIDATES_KEYS = frozenset(("shown", "not_shown", "selected", "not_chosen"))
TIME_SPLIT_KEYS = frozenset((
    "earlier", "later", "records_excluded_from_ingest",
    "rounds_excluded_from_ingest",
))
TIME_SLICE_KEYS = frozenset((
    "records", "rounds_shown", "selected", "kept", "backspace_undone",
    "dismissed", "retyped", "decided", "accepted_share",
    "accepted_precision", "false_offers", "by_version", "by_surface",
    "by_layout", "by_kind", "by_cause", "latency_us", "dt_ms", "sd_ms",
))
KEY_LOG_KEYS = frozenset((
    "provided", "events", "presses", "sessions_seen", "matched",
    "declined", "no_consumed", "release_echoes", "missing_started",
    "missing_t", "slots", "keys", "deletes", "lang_keys",
    "keys_per_slot", "time_to_boundary_ms", "backspaces_per_100_keys",
    "matched_rounds", "matched_rounds_by_outcome",
))
MATCHED_OUTCOME_KEYS = frozenset((
    "selected", "kept", "backspace_undone", "dismissed", "retyped",
    "mode_switched", "unknown", "ambiguous",
))
EW_STATS_KEYS = frozenset(("zero", "nonzero", "eu_none", "quantiles"))
ED_STATS_KEYS = frozenset(("0", "1", "2", "255", "ed_unknown"))
FM_BITS_KEYS = frozenset((
    "freq", "mru", "context", "edit_cost", "key_freq", "key_recency",
))
FEATURE_FIELDS = ("fq", "mr", "cx", "ec", "kf", "kr", "sc")
FEATURE_STATS_KEYS = frozenset((
    "fm_bits", "feature_values", "kh_present", "formula_status",
))
FEATURE_VALUE_KEYS = frozenset((
    "count", "min", "p50", "p90", "p99", "max", "canonical_zero",
    "sentinel",
))
CONFIDENCE_STATS_KEYS = frozenset((
    "formula", "mixed_formula", "by_formula", "rounds_shown",
    "rounds_with_confidence", "rounds_without_confidence",
    "candidates_scored", "candidate_pct", "top1_pct", "selected_pct",
    "by_outcome",
))
CONFIDENCE_FORMULA_KEYS = frozenset((
    "formula", "rounds_shown", "rounds_with_confidence",
    "rounds_without_confidence", "candidates_scored", "candidate_pct",
    "top1_pct", "selected_pct", "by_outcome",
))
CONFIDENCE_BUCKET_KEYS = frozenset((
    "count", "min", "p50", "p90", "p99", "max", "mean",
))
CONFIDENCE_OUTCOMES = (
    "kept", "backspace-undone", "dismissed", "retyped",
    "mode-switched", "unknown", "ambiguous",
)
SESSIONS_KEYS = frozenset(("distinct",))
SOURCE_KEYS = frozenset(("source", "method", "exclusions", "limits"))
FLAGS_KEYS = frozenset((
    "split_cutoff_provided", "run_meta_provided", "eval_result_count",
    "key_log_count", "tsf_latency_log_count",
))
TSF_LATENCY_KEYS = frozenset(("logs", "aggregate"))
TSF_AGGREGATE_KEYS = frozenset(("handled", "ignored_lines", "capped", "modes"))
TSF_MODE_AGG_KEYS = frozenset(("handled", "shown", "not_shown", "reasons"))
TSF_LOG_KEYS = frozenset((
    "tool_version", "source", "handled", "ignored_lines", "capped",
    "modes",
))
TSF_MODE_KEYS = frozenset((
    "handled", "shown", "not_shown", "reasons", "attributed",
))
TSF_ATTRIBUTED_KEYS = frozenset(("shown", "not_shown"))
TSF_ATTRIBUTED_BUCKET_KEYS = frozenset((
    "handled", "total_us", "handler_us", "drain_us", "refresh_us",
    "record_us",
))

DIMENSIONS = (
    "offer_kind", "error_cause", "first_error_unit", "first_error_index",
    "first_error_place", "guard", "surface", "layout", "latin_layout",
    "model_version", "base_model_version", "provider_schema", "frontend",
    "mode", "edit_ops",
)
CANDIDATE_DIMS = DIMENSIONS + ("feature_mask",)
ROUND_BUCKET_KEYS = frozenset((
    "shown", "selected", "kept", "undone", "dismissed", "retyped",
    "mode_switched", "unknown", "ambiguous", "decided",
    "mixed_attribute_rounds", "accepted_share", "accepted_precision",
    "false_offers", "latency_us", "dt_ms", "sd_ms",
))
CANDIDATE_BUCKET_KEYS = frozenset((
    "shown_total", "completion", "typo", "kept", "dismissed", "retyped",
    "backspace-undone", "not-chosen", "mode-switched", "unknown",
    "pending",
))

PROPOSAL_ENTRY_KEYS = frozenset((
    "target_kind", "target", "current_value", "proposed_value", "direction",
    "status", "evidence", "sample_size", "meets_min_sample",
    "expected_effect_metric", "required_ruling", "owner_task",
    "auto_applied",
))
PROPOSAL_TARGET_KINDS = (
    "show_policy", "guard", "ranking_weight", "error_cost", "error_prior",
    "calibration_formula", "key_recency_formula", "rollback_threshold",
    "frontend_surface",
)
PROPOSAL_STATUSES = ("proposed", "insufficient_sample", "insufficient_evidence")
PROPOSAL_EVIDENCE_KEYS = frozenset((
    "counts", "denominators", "slice", "surface", "layout", "kind",
    "cause", "position", "guard", "model_version", "base_model_version",
    "provider_schema", "run_label", "run_config", "coverage",
))
EVIDENCE_COUNTS_KEYS = frozenset((
    "shown_rounds", "decided", "selected", "kept", "dismissed", "retyped",
    "backspace_undone", "shown_candidates", "false_offers",
    "latency_p50_us", "latency_p90_us", "eval_results", "eval_metrics",
))
EVIDENCE_EVAL_METRIC_KEYS = frozenset((
    "profile", "layout", "surface", "ranker", "top1_acc", "top3_acc",
    "total", "suggested",
))
EVIDENCE_DENOM_KEYS = frozenset((
    "decided", "selected", "min_decided", "min_selected", "eval_total",
))
EVIDENCE_RUN_CONFIG_KEYS = frozenset((
    "provided", "run_label", "setup", "build", "options", "switch",
    "ingest_binding", "arm", "provider", "session_count", "layout",
    "surface", "frontend",
))
EVIDENCE_COVERAGE_KEYS = frozenset((
    "rounds_shown", "records_valid", "identity_ambiguous", "ingest_binding",
    "ingest_controlled", "on_counts", "dropped_overflow", "dropped_expired",
    "dropped_encode", "dropped_corrupt", "dropped_old_schema",
))

ALLOWED_SCHEMA_CHARS = frozenset(
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789._:/%+-"
)
MODEL_VERSION_RE = re.compile(r"^[A-Za-z0-9._:/%+-]{1,48}$")
LAYOUT_RE = re.compile(r"^[A-Za-z0-9._:/%+\-]{1,31}$")
RUN_LABEL_RE = re.compile(r"^[A-Za-z0-9._:-]{1,128}$")
SHA256_RE = re.compile(r"^[0-9a-f]{64}$")
HEX64_RE = re.compile(r"[0-9a-f]{64}")
HEX32_RE = re.compile(r"(?<![0-9A-Za-z.])[0-9a-f]{32}(?![0-9A-Za-z.])")
HEX16_RE = re.compile(r"(?<![0-9A-Za-z.])[0-9a-f]{16}(?![0-9A-Za-z.])")
EVAL_PROFILES = ("baseline-r1-r4", "baseline-r5-key", "baseline-r5-replay", "live")
EVAL_RANKERS = ("lexfreq", "charlm", "hybrid", "m1", "m2", "m3", "d_combined", "live")
EVAL_OPERATORS = ("r1_r4", "live", "r5_key", "r5_replay")
EVAL_METRIC_KEYS = frozenset((
    "total", "suggested", "suggested_rate", "top1", "top3", "top1_acc",
    "top3_acc", "false_suggestion_rate_among_suggestions",
))
EVAL_COMPARISON_KEYS = frozenset((
    "expected", "tolerance_pp", "failures", "ok", "equality_eligible", "status",
))
EVAL_COMPARISON_STATUSES = ("reproduced", "not_reproduced", "unverified")


def safe_layout_id(value) -> bool:
    """Schema-valid layout id that is not a path/drive (run-meta / eval-result)."""
    return (isinstance(value, str) and bool(LAYOUT_RE.fullmatch(value)) and
            not any(c in value for c in "/\\:"))


def _valid_base_model(s: str) -> bool:
    return 1 <= len(s) <= 48 and all(c in ALLOWED_SCHEMA_CHARS for c in s)


def base_model_version(raw: str):
    """Mirror hunmin_suggestion_base_model_version / Kotlin baseModelVersion."""
    if not isinstance(raw, str) or not raw or len(raw) > 192:
        return None
    if raw.endswith("/none"):
        cut = len(raw) - 5
    else:
        tag = "/fe25-personal/"
        last = raw.rfind(tag)
        if last >= 0:
            schema = raw[last + len(tag):]
            if not schema or not _valid_base_model(schema):
                return None
            cut = last
        else:
            cut = len(raw)
    base = raw[:cut]
    return base if _valid_base_model(base) else None


def provider_schema_of(raw: str) -> str:
    """`none` for bare or `/none`, the suffix for a provider version, else `unparsed`."""
    base = base_model_version(raw)
    if base is None:
        return "unparsed"
    if isinstance(raw, str) and "/fe25-personal/" in raw and not raw.endswith("/none"):
        return raw[raw.rfind("/fe25-personal/") + 1:]
    return "none"


def derive_model_versions(raw: str) -> tuple[str, str]:
    base = base_model_version(raw)
    if base is None:
        return "unparsed", "unparsed"
    return base, provider_schema_of(raw)


_PRINTABLE_SELECT_BASES = frozenset(
    [0x20, *range(ord("0"), ord("9") + 1),
     *range(ord("a"), ord("z") + 1),
     *map(ord, "`-=[]\\;',./")]
)


def _is_printable_select_base(value) -> bool:
    return isinstance(value, int) and value in _PRINTABLE_SELECT_BASES


def candidate_select_keys_valid(value) -> bool:
    """Explicit canonical eight-slot selection-key list validator (#308).

    Grammar: exactly eight comma-separated slots; each empty, F1..F12, or
    [Shift+]U+XXXX where XXXX is four uppercase hex digits of a canonical
    unshifted US printable base keycap (lowercase a-z, digits, US punctuation,
    Space). Max 103 ASCII chars (104 bytes with NUL); uppercase base letters,
    non-US/non-ASCII tokens and duplicate (key, shift) bindings are rejected.
    """
    if not isinstance(value, str) or not (1 <= len(value) <= CANDIDATE_SELECT_KEYS_MAX):
        return False
    if not value.isascii():
        return False
    slots = value.split(",")
    if len(slots) != 8:
        return False
    seen = set()
    hex_digits = frozenset("0123456789ABCDEF")
    for slot in slots:
        if slot == "":
            continue
        shift = 0
        token = slot
        if token.startswith("Shift+"):
            shift = 1
            token = token[6:]
        if not token:
            return False
        if token.startswith("F"):
            digits = token[1:]
            if not digits or not digits.isdigit():
                return False
            if digits[0] == "0":
                return False
            num = int(digits)
            if not (1 <= num <= 12):
                return False
            key = ("F", num)
        elif len(token) == 6 and token[:2] == "U+" and all(
            c in hex_digits for c in token[2:]
        ):
            val = int(token[2:], 16)
            if not _is_printable_select_base(val):
                return False
            key = ("U", val)
        else:
            return False
        pair = (key, shift)
        if pair in seen:
            return False
        seen.add(pair)
    return True


def _default_options(shape: str) -> dict:
    keys = CURRENT_OPTION_VALUE_KEYS if shape == "current" else LEGACY_OPTION_VALUE_KEYS
    out: dict[str, object] = {k: None for k in keys}
    out["option_source"] = "default"
    return out


def default_run_config(legacy: bool = False) -> dict:
    return {
        "provided": False,
        "run_label": None,
        "setup": None,
        "build": None,
        "artifact_sha256": None,
        "state_sha256": None,
        "state_version": None,
        "layout": None,
        "surface": None,
        "frontend": None,
        "session_count": None,
        "options": _default_options("legacy" if legacy else "current"),
        "switch": "unknown",
        "ingest_binding": "unknown",
        "arm": "unknown",
        "provider": "unknown",
    }


def default_legacy_run_config() -> dict:
    return default_run_config(legacy=True)


def _option_shape(opts: dict) -> str:
    has_legacy = bool(set(opts) & LEGACY_ONLY_OPTION_KEYS)
    has_current = bool(set(opts) & CURRENT_ONLY_OPTION_KEYS)
    if has_legacy and has_current:
        raise ValueError("run meta options mixes legacy and current keys")
    return "legacy" if has_legacy else "current"


def _normalize_options(opts, where: str = "run meta options") -> dict:
    if not isinstance(opts, dict):
        raise ValueError(f"{where} is not an object")
    extra = sorted(set(opts) - OPTION_KEYS)
    if extra:
        raise ValueError(f"{where} has unknown field `{extra[0]}`")
    shape = _option_shape(opts)
    out = _default_options(shape)
    if "candidate_shown_max" in opts and opts["candidate_shown_max"] is not None:
        v = opts["candidate_shown_max"]
        if type(v) is not int or not (1 <= v <= 8):
            raise ValueError(f"{where} candidate_shown_max is invalid")
        out["candidate_shown_max"] = v
    if "candidate_show_exact" in opts and opts["candidate_show_exact"] is not None:
        v = opts["candidate_show_exact"]
        if type(v) is not int or v not in (0, 1):
            raise ValueError(f"{where} candidate_show_exact is invalid")
        out["candidate_show_exact"] = v
    if "candidate_min_margin_milli" in opts and opts["candidate_min_margin_milli"] is not None:
        v = opts["candidate_min_margin_milli"]
        if type(v) is not int or v < 0:
            raise ValueError(f"{where} candidate_min_margin_milli is invalid")
        out["candidate_min_margin_milli"] = v
    if shape == "current":
        if "candidate_select_keys" in opts and opts["candidate_select_keys"] is not None:
            v = opts["candidate_select_keys"]
            if not candidate_select_keys_valid(v):
                raise ValueError(f"{where} candidate_select_keys is invalid")
            out["candidate_select_keys"] = v
    else:
        if "candidate_select_key" in opts and opts["candidate_select_key"] is not None:
            v = opts["candidate_select_key"]
            if not _no_path_string(v, 32):
                raise ValueError(f"{where} candidate_select_key is invalid")
            out["candidate_select_key"] = v
        if "candidate_digit_select" in opts and opts["candidate_digit_select"] is not None:
            v = opts["candidate_digit_select"]
            if type(v) is not int or v not in (0, 1):
                raise ValueError(f"{where} candidate_digit_select is invalid")
            out["candidate_digit_select"] = v
    if "option_source" in opts and opts["option_source"] is not None:
        v = opts["option_source"]
        if v not in OPTION_SOURCES:
            raise ValueError(f"{where} option_source is invalid")
        out["option_source"] = v
    return out


def _check_options_complete(opts, where, problems):
    if not isinstance(opts, dict):
        problems.append(f"{where} is not an object")
        return
    extra = sorted(set(opts) - OPTION_KEYS)
    if extra:
        problems.append(f"{where} has unknown key `{extra[0]}`")
        return
    has_legacy = bool(set(opts) & LEGACY_ONLY_OPTION_KEYS)
    has_current = bool(set(opts) & CURRENT_ONLY_OPTION_KEYS)
    if has_legacy and has_current:
        problems.append(f"{where} mixes legacy and current keys")
        return
    shape = "legacy" if has_legacy else "current"
    want = LEGACY_OPTION_KEYS if shape == "legacy" else CURRENT_OPTION_KEYS
    missing = sorted(want - set(opts))
    if missing:
        problems.append(f"{where} missing key `{missing[0]}`")
        return
    if opts.get("option_source") not in OPTION_SOURCES:
        problems.append(f"{where}.option_source is invalid")
    if "candidate_shown_max" in opts and opts["candidate_shown_max"] is not None:
        v = opts["candidate_shown_max"]
        if not (_is_int(v) and 1 <= v <= 8):
            problems.append(f"{where}.candidate_shown_max is invalid")
    if "candidate_show_exact" in opts and opts["candidate_show_exact"] is not None:
        v = opts["candidate_show_exact"]
        if not (_is_int(v) and v in (0, 1)):
            problems.append(f"{where}.candidate_show_exact is invalid")
    if "candidate_min_margin_milli" in opts and opts["candidate_min_margin_milli"] is not None:
        v = opts["candidate_min_margin_milli"]
        if not (_is_int(v) and v >= 0):
            problems.append(f"{where}.candidate_min_margin_milli is invalid")
    if shape == "current":
        v = opts.get("candidate_select_keys")
        if v is not None and not candidate_select_keys_valid(v):
            problems.append(f"{where}.candidate_select_keys is invalid")
    else:
        v = opts.get("candidate_select_key")
        if v is not None and not _no_path_string(v, 32):
            problems.append(f"{where}.candidate_select_key is invalid")
        v = opts.get("candidate_digit_select")
        if v is not None and not (_is_int(v) and v in (0, 1)):
            problems.append(f"{where}.candidate_digit_select is invalid")


def _no_path_string(value, cap: int = 64) -> bool:
    if not (isinstance(value, str) and 1 <= len(value) <= cap and value.isascii()):
        return False
    return bool(re.fullmatch(rf"[A-Za-z0-9._:+@-]{{1,{cap}}}", value))


def normalize_run_meta(obj):
    """Validate and normalise one --run-meta object; raises ValueError."""
    if not isinstance(obj, dict):
        raise ValueError("run meta is not an object")
    unknown = sorted(set(obj) - RUN_META_KEYS)
    if unknown:
        raise ValueError(f"run meta has unknown field `{unknown[0]}`")
    rc = default_run_config()
    rc["provided"] = True
    for name, cap in (("run_label", 128), ("setup", 128), ("build", 64)):
        if name in obj and obj[name] is not None:
            v = obj[name]
            if name == "run_label":
                if not (isinstance(v, str) and RUN_LABEL_RE.fullmatch(v)):
                    raise ValueError("run meta `run_label` is invalid")
            elif not _no_path_string(v, cap):
                raise ValueError(f"run meta `{name}` is invalid or carries a path")
            rc[name] = v
    for name in ("artifact_sha256", "state_sha256"):
        if name in obj and obj[name] is not None:
            v = obj[name]
            if not (isinstance(v, str) and SHA256_RE.fullmatch(v)):
                raise ValueError(f"run meta `{name}` is not 64 lowercase hex")
            rc[name] = v
    if "state_version" in obj and obj["state_version"] is not None:
        v = obj["state_version"]
        if type(v) is not int or v < 0:
            raise ValueError("run meta `state_version` is not a non-negative integer")
        rc["state_version"] = v
    if "layout" in obj and obj["layout"] is not None:
        v = obj["layout"]
        if not safe_layout_id(v):
            raise ValueError("run meta `layout` is invalid")
        rc["layout"] = v
    if "surface" in obj and obj["surface"] is not None:
        v = obj["surface"]
        if v not in ENUMS["sf"]:
            raise ValueError("run meta `surface` is invalid")
        rc["surface"] = v
    if "frontend" in obj and obj["frontend"] is not None:
        v = obj["frontend"]
        if v not in ENUMS["fe"]:
            raise ValueError("run meta `frontend` is invalid")
        rc["frontend"] = v
    if "session_count" in obj and obj["session_count"] is not None:
        v = obj["session_count"]
        if type(v) is not int or v < 0:
            raise ValueError("run meta `session_count` is not a non-negative integer")
        rc["session_count"] = v
    if "options" in obj and obj["options"] is not None:
        rc["options"] = _normalize_options(obj["options"], "run meta option")
    for name, allowed in (
        ("switch", ("on", "off", "unknown")),
        ("ingest_binding", ("unbound", "bound", "unknown")),
        ("arm", ("on", "off", "unknown")),
        ("provider", ("attached", "absent", "unknown")),
    ):
        if name in obj and obj[name] is not None:
            v = obj[name]
            if v not in allowed:
                raise ValueError(f"run meta `{name}` is invalid")
            rc[name] = v
    return rc


def _metric_number(value) -> bool:
    if value is None:
        return True
    if isinstance(value, bool):
        return False
    if isinstance(value, int):
        return True
    if isinstance(value, float):
        return math.isfinite(value)
    return False


def _reject_nonfinite(obj, where):
    if isinstance(obj, dict):
        for k, v in obj.items():
            _reject_nonfinite(v, f"{where}.{k}")
    elif isinstance(obj, list):
        for i, v in enumerate(obj):
            _reject_nonfinite(v, f"{where}[{i}]")
    elif isinstance(obj, float) and not math.isfinite(obj):
        raise ValueError(f"eval result {where} contains a non-finite number")


def _validate_metric_row(row, where):
    if not isinstance(row, dict):
        raise ValueError(f"eval result {where} is not an object")
    if not row:
        raise ValueError(f"eval result {where} is an empty metric row")
    extra = sorted(set(row) - EVAL_METRIC_KEYS)
    if extra:
        raise ValueError(f"eval result {where} has unknown metric `{extra[0]}`")
    for k, v in row.items():
        if k in ("total", "suggested", "top1", "top3"):
            if type(v) is not int or v < 0:
                raise ValueError(f"eval result {where}.{k} is not a non-negative integer")
        elif not _metric_number(v):
            raise ValueError(f"eval result {where}.{k} is not a finite number or null")
    for a, b in (("suggested", "total"), ("top3", "total")):
        if a in row and b in row and row[a] > row[b]:
            raise ValueError(f"eval result {where}.{a} exceeds {b}")


def validate_eval_result(obj):
    """Validate one --eval-result aggregate object; raises ValueError."""
    if not isinstance(obj, dict):
        raise ValueError("eval result is not an object")
    _reject_nonfinite(obj, "object")
    def has_queries(x):
        if isinstance(x, dict):
            return "queries" in x or any(has_queries(v) for v in x.values())
        if isinstance(x, list):
            return any(has_queries(v) for v in x)
        return False
    if has_queries(obj):
        raise ValueError("eval result contains `queries`; pass candidate-eval --summary-out instead")
    extra = sorted(set(obj) - EVAL_RESULT_KEYS)
    if extra:
        raise ValueError(f"eval result has unknown field `{extra[0]}`")
    if "candidate_set_sha256" in obj and obj["candidate_set_sha256"] is not None:
        v = obj["candidate_set_sha256"]
        if not (isinstance(v, str) and SHA256_RE.fullmatch(v)):
            raise ValueError("eval result candidate_set_sha256 is not 64 lowercase hex")
    if "profile" in obj and obj["profile"] is not None and obj["profile"] not in EVAL_PROFILES:
        raise ValueError("eval result `profile` is not a candidate-eval profile")
    if "ranker" in obj and obj["ranker"] is not None and obj["ranker"] not in EVAL_RANKERS:
        raise ValueError("eval result `ranker` is not a candidate-eval ranker")
    if "operators" in obj and obj["operators"] is not None and obj["operators"] not in EVAL_OPERATORS:
        raise ValueError("eval result `operators` is not a candidate-eval operator profile")
    if "surface" in obj and obj["surface"] is not None and obj["surface"] not in ENUMS["sf"]:
        raise ValueError("eval result `surface` is invalid")
    if "layout" in obj and obj["layout"] is not None and not safe_layout_id(obj["layout"]):
        raise ValueError("eval result `layout` is invalid or carries a path")
    if "metrics" in obj and obj["metrics"] is not None:
        _validate_metric_row(obj["metrics"], "metrics")
    for group in ("by_class", "by_prefix"):
        rows = obj.get(group)
        if rows is None:
            continue
        if not isinstance(rows, dict):
            raise ValueError(f"eval result `{group}` is not an object")
        for key, row in rows.items():
            if not (isinstance(key, str) and
                    re.fullmatch(r"[A-Za-z0-9._:+/-]{1,64}", key)):
                raise ValueError(f"eval result `{group}` has an invalid key")
            _validate_metric_row(row, f"{group}.{key}")
    if "guards" in obj and obj["guards"] is not None:
        guards = obj["guards"]
        if not isinstance(guards, dict):
            raise ValueError("eval result `guards` is not an object")
        for k, v in guards.items():
            if not isinstance(k, str) or not re.fullmatch(r"[A-Za-z0-9_]{1,32}", k):
                raise ValueError("eval result `guards` has an invalid key")
            if not (isinstance(v, bool) or type(v) is int or
                    (isinstance(v, float) and math.isfinite(v))):
                raise ValueError(f"eval result `guards.{k}` is not scalar")
    if "comparison" in obj and obj["comparison"] is not None:
        comp = obj["comparison"]
        if not isinstance(comp, dict):
            raise ValueError("eval result `comparison` is not an object")
        extra = sorted(set(comp) - EVAL_COMPARISON_KEYS)
        if extra:
            raise ValueError(f"eval result `comparison` has unknown field `{extra[0]}`")
        if "status" in comp and comp["status"] not in EVAL_COMPARISON_STATUSES:
            raise ValueError("eval result `comparison.status` is invalid")
        if "tolerance_pp" in comp:
            v = comp["tolerance_pp"]
            if isinstance(v, bool) or not isinstance(v, (int, float)) or \
                    not math.isfinite(v) or v < 0:
                raise ValueError("eval result `comparison.tolerance_pp` is invalid")
        if "failures" in comp:
            if not isinstance(comp["failures"], list):
                raise ValueError("eval result `comparison.failures` is not a list")
            if not all(isinstance(f, dict) for f in comp["failures"]):
                raise ValueError("eval result `comparison.failures` entries are not objects")
        if "expected" in comp and comp["expected"] is not None and not isinstance(comp["expected"], str):
            raise ValueError("eval result `comparison.expected` is not a string")
        if "ok" in comp and not isinstance(comp["ok"], bool):
            raise ValueError("eval result `comparison.ok` is not a bool")
        if "equality_eligible" in comp and not isinstance(comp["equality_eligible"], bool):
            raise ValueError("eval result `comparison.equality_eligible` is not a bool")
    return True

def _check_keys(obj, want, where, problems):
    if not isinstance(obj, dict):
        problems.append(f"{where} is not an object")
        return False
    got = set(obj)
    missing = sorted(set(want) - got)
    extra = sorted(got - set(want))
    if missing:
        problems.append(f"{where} missing key `{missing[0]}`")
    if extra:
        problems.append(f"{where} has unknown key `{extra[0]}`")
    return not missing and not extra


def _is_int(v):
    return type(v) is int


def _check_quantiles(obj, where, problems, keys: frozenset[str] = QUANTILE_KEYS):
    if not isinstance(obj, dict):
        problems.append(f"{where} is not an object")
        return
    extra = sorted(set(obj) - keys)
    if extra:
        problems.append(f"{where} has unknown key `{extra[0]}`")
    if "count" not in obj or not _is_int(obj.get("count")):
        problems.append(f"{where}.count is missing or not an integer")
    for k in keys - {"count"}:
        if k in obj and not _is_int(obj[k]):
            problems.append(f"{where}.{k} is not an integer")


def _check_confidence_bucket(obj, where, problems):
    if not isinstance(obj, dict):
        problems.append(f"{where} is not an object")
        return
    extra = sorted(set(obj) - CONFIDENCE_BUCKET_KEYS)
    if extra:
        problems.append(f"{where} has unknown key `{extra[0]}`")
    if not _is_int(obj.get("count")) or obj["count"] < 0:
        problems.append(f"{where}.count is missing or not a non-negative integer")
    if obj.get("count") == 0:
        return
    for k in ("min", "p50", "p90", "p99", "max"):
        if not _is_int(obj.get(k)) or not (0 <= obj[k] <= 100):
            problems.append(f"{where}.{k} is not an integer percentage 0..100")
    mean = obj.get("mean")
    if isinstance(mean, bool) or not isinstance(mean, (int, float)) or \
            not math.isfinite(mean) or not (0.0 <= mean <= 100.0):
        problems.append(f"{where}.mean is not a finite percentage 0..100")


def _check_confidence_bucket_stats(obj, where, problems, keys):
    if not _check_keys(obj, keys, where, problems):
        return
    for k in ("rounds_shown", "rounds_with_confidence",
              "rounds_without_confidence", "candidates_scored"):
        if not _is_int(obj.get(k)) or obj[k] < 0:
            problems.append(f"{where}.{k} is not a non-negative integer")
    if _is_int(obj.get("rounds_shown")) and \
            _is_int(obj.get("rounds_with_confidence")) and \
            _is_int(obj.get("rounds_without_confidence")) and \
            obj["rounds_with_confidence"] + obj["rounds_without_confidence"] != \
            obj["rounds_shown"]:
        problems.append(f"{where} round confidence partition is invalid")
    for k in ("candidate_pct", "top1_pct", "selected_pct"):
        _check_confidence_bucket(obj.get(k), f"{where}.{k}", problems)
    by_out = obj.get("by_outcome")
    if not isinstance(by_out, dict):
        problems.append(f"{where}.by_outcome is not an object")
    else:
        for key, bucket in by_out.items():
            if key not in CONFIDENCE_OUTCOMES:
                problems.append(f"{where}.by_outcome has unknown key `{key}`")
            _check_confidence_bucket(bucket, f"{where}.by_outcome.{key}", problems)


def _check_confidence_stats(obj, where, problems):
    if not _check_keys(obj, CONFIDENCE_STATS_KEYS, where, problems):
        return
    formula = obj.get("formula")
    if formula not in (CONFIDENCE_FORMULA_V1, CONFIDENCE_FORMULA, "mixed"):
        problems.append(f"{where}.formula is not a known formula or mixed")
    if not isinstance(obj.get("mixed_formula"), bool):
        problems.append(f"{where}.mixed_formula is not a bool")
    elif obj["mixed_formula"] != (formula == "mixed"):
        problems.append(f"{where}.mixed_formula does not match formula")
    byf = obj.get("by_formula")
    if not isinstance(byf, dict):
        problems.append(f"{where}.by_formula is not an object")
    else:
        for key, bucket in byf.items():
            if key not in (CONFIDENCE_FORMULA_V1, CONFIDENCE_FORMULA):
                problems.append(f"{where}.by_formula has unknown formula `{key}`")
                continue
            bw = f"{where}.by_formula.{key}"
            _check_confidence_bucket_stats(bucket, bw,
                                           problems, CONFIDENCE_FORMULA_KEYS)
            if bucket.get("formula") != key:
                problems.append(f"{bw}.formula does not match key")
        if formula in (CONFIDENCE_FORMULA_V1, CONFIDENCE_FORMULA):
            if set(byf) != {formula}:
                problems.append(f"{where}.by_formula must contain only `{formula}`")
        elif set(byf) - {CONFIDENCE_FORMULA_V1, CONFIDENCE_FORMULA}:
            problems.append(f"{where}.by_formula has impossible mixed formula")
    base = {k: obj.get(k) for k in CONFIDENCE_FORMULA_KEYS if k != "formula"}
    base["formula"] = formula
    _check_confidence_bucket_stats(base, where, problems, CONFIDENCE_FORMULA_KEYS)


def _check_ratio(obj, where, problems, keys: frozenset[str] = RATIO_KEYS):
    if not _check_keys(obj, keys, where, problems):
        return
    for k in keys - {"value"}:
        if not _is_int(obj.get(k)):
            problems.append(f"{where}.{k} is not an integer")
    if obj.get("value") is not None and not isinstance(obj.get("value"), (int, float)):
        problems.append(f"{where}.value is not a number or null")


def _dim_key_ok(dim: str, key) -> bool:
    k = str(key)
    if dim == "offer_kind":
        return k in ENUMS["ok"]
    if dim == "error_cause":
        return k in ENUMS["cause"]
    if dim == "first_error_unit":
        return k in ENUMS["eu"]
    if dim == "first_error_place":
        return k in ENUMS["ep"]
    if dim == "guard":
        return k in ("0", "1", "2", "3")
    if dim == "first_error_index":
        return k.isdigit() and 0 <= int(k) <= 255
    if dim == "edit_ops":
        return k.isdigit() and 0 <= int(k) <= 255
    if dim == "feature_mask":
        return k.isdigit() and 0 <= int(k) <= 65535
    if dim == "surface":
        return k in ENUMS["sf"]
    if dim == "frontend":
        return k in ENUMS["fe"]
    if dim == "mode":
        return k in ENUMS["mode"]
    if dim == "latin_layout":
        return k == "absent" or bool(LAYOUT_RE.fullmatch(k))
    if dim == "candidate_language":
        return k in CANDIDATE_LANGUAGES or k == "not-recorded"
    if dim == "candidate_kind":
        return k in CANDIDATE_KINDS or k == "not-recorded"
    if dim == "opposite":
        return k in ("0", "1", "unknown")
    if dim == "mode_change":
        return k in MODE_CHANGES or k == "unknown"
    if dim == "layout":
        return bool(LAYOUT_RE.fullmatch(k))
    if dim == "model_version":
        return bool(MODEL_VERSION_RE.fullmatch(k)) or k == "unparsed"
    if dim == "base_model_version":
        return bool(MODEL_VERSION_RE.fullmatch(k)) or k == "unparsed"
    if dim == "provider_schema":
        if k in ("none", "unparsed"):
            return True
        tag = "fe25-personal/"
        return k.startswith(tag) and _valid_base_model(k[len(tag):])
    return False


def _check_round_stats(obj, where, problems):
    if not _check_keys(obj, DIMENSIONS, where, problems):
        return
    for dim in DIMENSIONS:
        buckets = obj[dim]
        if not isinstance(buckets, dict):
            problems.append(f"{where}.{dim} is not an object")
            continue
        for key, bucket in buckets.items():
            if not _dim_key_ok(dim, key):
                problems.append(f"{where}.{dim} has disallowed bucket `{key}`")
            bwhere = f"{where}.{dim}.{key}"
            if not _check_keys(bucket, ROUND_BUCKET_KEYS, bwhere, problems):
                continue
            for k in ("shown", "selected", "kept", "undone", "dismissed",
                      "retyped", "mode_switched", "unknown", "ambiguous",
                      "decided", "mixed_attribute_rounds"):
                if not _is_int(bucket.get(k)):
                    problems.append(f"{bwhere}.{k} is not an integer")
            _check_ratio(bucket.get("accepted_share"), bwhere + ".accepted_share", problems)
            _check_ratio(bucket.get("accepted_precision"), bwhere + ".accepted_precision", problems)
            _check_ratio(bucket.get("false_offers"), bwhere + ".false_offers", problems, FALSE_OFFER_KEYS)
            for q in ("latency_us", "dt_ms", "sd_ms"):
                _check_quantiles(bucket.get(q), bwhere + "." + q, problems)


def _check_candidate_stats(obj, where, problems):
    want = set(CANDIDATE_DIMS) | {"not_shown"}
    if not _check_keys(obj, want, where, problems):
        return
    for dim in CANDIDATE_DIMS:
        buckets = obj[dim]
        if not isinstance(buckets, dict):
            problems.append(f"{where}.{dim} is not an object")
            continue
        for key, bucket in buckets.items():
            if not _dim_key_ok(dim, key):
                problems.append(f"{where}.{dim} has disallowed bucket `{key}`")
            bwhere = f"{where}.{dim}.{key}"
            if _check_keys(bucket, CANDIDATE_BUCKET_KEYS, bwhere, problems):
                for k in CANDIDATE_BUCKET_KEYS:
                    if not _is_int(bucket.get(k)):
                        problems.append(f"{bwhere}.{k} is not an integer")
    ns = obj.get("not_shown")
    if _check_keys(ns, {"total"} | set(CANDIDATE_DIMS), where + ".not_shown", problems):
        if not _is_int(ns.get("total")):
            problems.append(f"{where}.not_shown.total is not an integer")
        for dim in CANDIDATE_DIMS:
            m = ns.get(dim)
            if not isinstance(m, dict):
                problems.append(f"{where}.not_shown.{dim} is not an object")
                continue
            for key, v in m.items():
                if not _dim_key_ok(dim, key):
                    problems.append(f"{where}.not_shown.{dim} has disallowed bucket `{key}`")
                if not _is_int(v):
                    problems.append(f"{where}.not_shown.{dim}.{key} is not an integer")


def _check_by_map(obj, where, dim, problems):
    if not isinstance(obj, dict):
        problems.append(f"{where} is not an object")
        return
    for key, v in obj.items():
        if not _dim_key_ok(dim, key):
            problems.append(f"{where} has disallowed key `{key}`")
        if not _is_int(v):
            problems.append(f"{where}.{key} is not an integer")


def _check_time_split(obj, where, problems):
    if not _check_keys(obj, TIME_SPLIT_KEYS, where, problems):
        return
    for side in ("earlier", "later"):
        s = obj.get(side)
        sw = f"{where}.{side}"
        if not _check_keys(s, TIME_SLICE_KEYS, sw, problems):
            continue
        for k in ("records", "rounds_shown", "selected", "kept",
                  "backspace_undone", "dismissed", "retyped", "decided"):
            if not _is_int(s.get(k)):
                problems.append(f"{sw}.{k} is not an integer")
        _check_ratio(s.get("accepted_share"), sw + ".accepted_share", problems)
        _check_ratio(s.get("accepted_precision"), sw + ".accepted_precision", problems)
        _check_ratio(s.get("false_offers"), sw + ".false_offers", problems, FALSE_OFFER_KEYS)
        for name, dim in (("by_version", "model_version"),
                          ("by_surface", "surface"),
                          ("by_layout", "layout"),
                          ("by_kind", "offer_kind"),
                          ("by_cause", "error_cause")):
            _check_by_map(s.get(name), sw + "." + name, dim, problems)
        for q in ("latency_us", "dt_ms", "sd_ms"):
            _check_quantiles(s.get(q), sw + "." + q, problems)
    for k in ("records_excluded_from_ingest", "rounds_excluded_from_ingest"):
        v = obj.get(k)
        if v is not None and not _is_int(v):
            problems.append(f"{where}.{k} is not an integer or null")


def _check_key_log(obj, where, problems):
    if not _check_keys(obj, KEY_LOG_KEYS, where, problems):
        return
    for k in ("provided", "events", "presses", "sessions_seen", "matched",
              "declined", "no_consumed", "release_echoes", "missing_started",
              "missing_t", "slots", "keys", "deletes", "lang_keys",
              "matched_rounds"):
        if k == "provided":
            if not isinstance(obj.get(k), bool):
                problems.append(f"{where}.provided is not a bool")
        elif not _is_int(obj.get(k)):
            problems.append(f"{where}.{k} is not an integer")
    b = obj.get("backspaces_per_100_keys")
    if b is not None and not isinstance(b, (int, float)):
        problems.append(f"{where}.backspaces_per_100_keys is not a number or null")
    for q in ("keys_per_slot", "time_to_boundary_ms"):
        _check_quantiles(obj.get(q), where + "." + q, problems)
    mro = obj.get("matched_rounds_by_outcome")
    if _check_keys(mro, MATCHED_OUTCOME_KEYS, where + ".matched_rounds_by_outcome", problems):
        for k in MATCHED_OUTCOME_KEYS:
            if not _is_int(mro.get(k)):
                problems.append(f"{where}.matched_rounds_by_outcome.{k} is not an integer")


def _check_tsf_latency(obj, where, problems):
    if not _check_keys(obj, TSF_LATENCY_KEYS, where, problems):
        return
    logs = obj.get("logs")
    if not isinstance(logs, list):
        problems.append(f"{where}.logs is not a list")
    else:
        for i, log in enumerate(logs):
            lw = f"{where}.logs[{i}]"
            if not _check_keys(log, TSF_LOG_KEYS, lw, problems):
                continue
            modes = log.get("modes")
            if not _check_keys(modes, {"native", "interim"}, lw + ".modes", problems):
                continue
            for name in ("native", "interim"):
                g = modes[name]
                gw = f"{lw}.modes.{name}"
                if not _check_keys(g, TSF_MODE_KEYS, gw, problems):
                    continue
                for k in ("handled", "shown", "not_shown"):
                    if not _is_int(g.get(k)):
                        problems.append(f"{gw}.{k} is not an integer")
                if not isinstance(g.get("reasons"), dict):
                    problems.append(f"{gw}.reasons is not an object")
                att = g.get("attributed")
                if _check_keys(att, TSF_ATTRIBUTED_KEYS, gw + ".attributed", problems):
                    for label in TSF_ATTRIBUTED_KEYS:
                        a = att[label]
                        aw = f"{gw}.attributed.{label}"
                        if not _check_keys(a, TSF_ATTRIBUTED_BUCKET_KEYS, aw, problems):
                            continue
                        if not _is_int(a.get("handled")):
                            problems.append(f"{aw}.handled is not an integer")
                        for m in TSF_ATTRIBUTED_BUCKET_KEYS - {"handled"}:
                            _check_quantiles(a.get(m), aw + "." + m, problems, TSF_QUANTILE_KEYS)
    agg = obj.get("aggregate")
    if _check_keys(agg, TSF_AGGREGATE_KEYS, where + ".aggregate", problems):
        for k in ("handled", "ignored_lines"):
            if not _is_int(agg.get(k)):
                problems.append(f"{where}.aggregate.{k} is not an integer")
        if not isinstance(agg.get("capped"), bool):
            problems.append(f"{where}.aggregate.capped is not a bool")
        modes = agg.get("modes")
        if _check_keys(modes, {"native", "interim"}, where + ".aggregate.modes", problems):
            for name in ("native", "interim"):
                g = modes[name]
                gw = f"{where}.aggregate.modes.{name}"
                if not _check_keys(g, TSF_MODE_AGG_KEYS, gw, problems):
                    continue
                for k in ("handled", "shown", "not_shown"):
                    if not _is_int(g.get(k)):
                        problems.append(f"{gw}.{k} is not an integer")
                if not isinstance(g.get("reasons"), dict):
                    problems.append(f"{gw}.reasons is not an object")


def _check_run_config(obj, where, problems):
    if not _check_keys(obj, RUN_CONFIG_KEYS, where, problems):
        return
    if not isinstance(obj.get("provided"), bool):
        problems.append(f"{where}.provided is not a bool")
    for name, cap in (("run_label", 128), ("setup", 128), ("build", 64)):
        v = obj.get(name)
        if v is not None:
            if name == "run_label":
                if not (isinstance(v, str) and RUN_LABEL_RE.fullmatch(v)):
                    problems.append(f"{where}.{name} is invalid")
            elif not _no_path_string(v, cap):
                problems.append(f"{where}.{name} is invalid or carries a path")
    for name in ("artifact_sha256", "state_sha256"):
        v = obj.get(name)
        if v is not None and not (isinstance(v, str) and SHA256_RE.fullmatch(v)):
            problems.append(f"{where}.{name} is not null or 64 lowercase hex")
    sv = obj.get("state_version")
    if sv is not None and not (_is_int(sv) and sv >= 0):
        problems.append(f"{where}.state_version is not null or a non-negative integer")
    if obj.get("layout") is not None and not safe_layout_id(obj.get("layout")):
        problems.append(f"{where}.layout is invalid")
    if obj.get("surface") is not None and obj["surface"] not in ENUMS["sf"]:
        problems.append(f"{where}.surface is invalid")
    if obj.get("frontend") is not None and obj["frontend"] not in ENUMS["fe"]:
        problems.append(f"{where}.frontend is invalid")
    sc = obj.get("session_count")
    if sc is not None and not (_is_int(sc) and sc >= 0):
        problems.append(f"{where}.session_count is not null or a non-negative integer")
    _check_options_complete(obj.get("options"), where + ".options", problems)
    for name, allowed in (("switch", ("on", "off", "unknown")),
                          ("ingest_binding", ("unbound", "bound", "unknown")),
                          ("arm", ("on", "off", "unknown")),
                          ("provider", ("attached", "absent", "unknown"))):
        if obj.get(name) not in allowed:
            problems.append(f"{where}.{name} is invalid")


def _check_inputs(obj, where, problems):
    if not isinstance(obj, list):
        problems.append(f"{where} is not a list")
        return
    if not obj:
        problems.append(f"{where} is empty")
        return
    last = {r: -1 for r in INPUT_ROLES}
    order = {r: i for i, r in enumerate(INPUT_ROLES)}
    prev_rank = -1
    for i, item in enumerate(obj):
        iw = f"{where}[{i}]"
        if not _check_keys(item, INPUT_KEYS, iw, problems):
            continue
        role = item.get("role")
        if role not in INPUT_ROLES:
            problems.append(f"{iw}.role is invalid")
            continue
        if order[role] < prev_rank:
            problems.append(f"{iw}.role is out of deterministic order")
        prev_rank = order[role]
        if not _is_int(item.get("index")) or item["index"] < 0:
            problems.append(f"{iw}.index is invalid")
        elif item["index"] <= last[role]:
            problems.append(f"{iw}.index is not increasing per role")
        else:
            last[role] = item["index"]
        if not (isinstance(item.get("sha256"), str) and SHA256_RE.fullmatch(item["sha256"])):
            problems.append(f"{iw}.sha256 is not 64 lowercase hex")
        if not _is_int(item.get("bytes")) or item["bytes"] < 0:
            problems.append(f"{iw}.bytes is invalid")


def check_report(report):
    problems = []
    if not _check_keys(report, REPORT_KEYS, "report", problems):
        return problems
    if not _is_int(report.get("schema")):
        problems.append("report.schema is not an integer")
    if not isinstance(report.get("tool_version"), str):
        problems.append("report.tool_version is not a string")
    if _check_keys(report.get("records"), RECORDS_KEYS, "report.records", problems):
        for k in RECORDS_KEYS:
            if not _is_int(report["records"].get(k)):
                problems.append(f"report.records.{k} is not an integer")
    if _check_keys(report.get("rounds"), ROUNDS_KEYS, "report.rounds", problems):
        for k in ROUNDS_KEYS:
            if not _is_int(report["rounds"].get(k)):
                problems.append(f"report.rounds.{k} is not an integer")
    outcomes = report.get("outcomes")
    if not isinstance(outcomes, dict):
        problems.append("report.outcomes is not an object")
    else:
        for k, v in outcomes.items():
            if k not in ENUMS["oc"]:
                problems.append(f"report.outcomes has disallowed key `{k}`")
            if not _is_int(v):
                problems.append(f"report.outcomes.{k} is not an integer")
    if _check_keys(report.get("candidates"), CANDIDATES_KEYS, "report.candidates", problems):
        for k in CANDIDATES_KEYS:
            if not _is_int(report["candidates"].get(k)):
                problems.append(f"report.candidates.{k} is not an integer")
    for k in ("overflow", "expired", "torn", "dropped_encode",
              "dropped_corrupt", "dropped_old_schema",
              "backspaces_saved_lower_bound"):
        if not _is_int(report.get(k)):
            problems.append(f"report.{k} is not an integer")
    _check_ratio(report.get("accepted_share"), "report.accepted_share", problems)
    _check_ratio(report.get("accepted_precision"), "report.accepted_precision", problems)
    _check_ratio(report.get("false_offers"), "report.false_offers", problems, FALSE_OFFER_KEYS)
    for q in ("latency_us", "dt_ms", "sd_ms"):
        _check_quantiles(report.get(q), "report." + q, problems)
    for name, dim in (("by_version", "model_version"),
                      ("by_surface", "surface"),
                      ("by_layout", "layout"),
                      ("by_kind", "offer_kind"),
                      ("by_cause", "error_cause"),
                      ("by_frontend", "frontend"),
                      ("by_guard", "guard"),
                      ("by_latin_layout", "latin_layout"),
                      ("by_base_version", "base_model_version"),
                      ("by_provider_schema", "provider_schema"),
                      ("by_candidate_language", "candidate_language"),
                      ("by_candidate_kind", "candidate_kind"),
                      ("by_opposite", "opposite"),
                      ("by_mode_change", "mode_change")):
        _check_by_map(report.get(name), "report." + name, dim, problems)
    _check_time_split(report.get("time_split"), "report.time_split", problems)
    _check_key_log(report.get("key_log"), "report.key_log", problems)
    _check_round_stats(report.get("round_stats"), "report.round_stats", problems)
    _check_candidate_stats(report.get("candidate_stats"), "report.candidate_stats", problems)
    fs = report.get("feature_stats")
    if _check_keys(fs, FEATURE_STATS_KEYS, "report.feature_stats", problems):
        if _check_keys(fs.get("fm_bits"), FM_BITS_KEYS, "report.feature_stats.fm_bits", problems):
            for k in FM_BITS_KEYS:
                if not _is_int(fs["fm_bits"].get(k)):
                    problems.append(f"report.feature_stats.fm_bits.{k} is not an integer")
        fv = fs.get("feature_values")
        if _check_keys(fv, set(FEATURE_FIELDS), "report.feature_stats.feature_values", problems):
            for k in FEATURE_FIELDS:
                v = fv[k]
                vw = "report.feature_stats.feature_values." + k
                if not isinstance(v, dict):
                    problems.append(vw + " is not an object")
                    continue
                extra = sorted(set(v) - FEATURE_VALUE_KEYS)
                if extra:
                    problems.append(f"{vw} has unknown key `{extra[0]}`")
                for q in ("min", "p50", "p90", "p99", "max", "canonical_zero", "sentinel"):
                    if q in v and not _is_int(v[q]):
                        problems.append(f"{vw}.{q} is not an integer")
                if not _is_int(v.get("count")):
                    problems.append(vw + ".count is not an integer")
        if not _is_int(fs.get("kh_present")):
            problems.append("report.feature_stats.kh_present is not an integer")
        if fs.get("formula_status") != "open":
            problems.append("report.feature_stats.formula_status is not open")
    ew = report.get("ew_stats")
    if _check_keys(ew, EW_STATS_KEYS, "report.ew_stats", problems):
        for k in ("zero", "nonzero", "eu_none"):
            if not _is_int(ew.get(k)):
                problems.append(f"report.ew_stats.{k} is not an integer")
        _check_quantiles(ew.get("quantiles"), "report.ew_stats.quantiles", problems)
    ed = report.get("ed_stats")
    if _check_keys(ed, ED_STATS_KEYS, "report.ed_stats", problems):
        for k in ED_STATS_KEYS:
            if not _is_int(ed.get(k)):
                problems.append(f"report.ed_stats.{k} is not an integer")
    _check_confidence_stats(report.get("confidence_stats"),
                            "report.confidence_stats", problems)
    if _check_keys(report.get("sessions"), SESSIONS_KEYS, "report.sessions", problems):
        if not _is_int(report["sessions"].get("distinct")):
            problems.append("report.sessions.distinct is not an integer")
    _check_tsf_latency(report.get("tsf_latency"), "report.tsf_latency", problems)
    cov = report.get("coverage")
    if _check_keys(cov, COVERAGE_KEYS, "report.coverage", problems):
        oc = cov.get("on_counts")
        if _check_keys(oc, {str(i) for i in range(1, 9)}, "report.coverage.on_counts", problems):
            for k in oc:
                if not _is_int(oc[k]):
                    problems.append(f"report.coverage.on_counts.{k} is not an integer")
        _check_quantiles(cov.get("duration_ms"), "report.coverage.duration_ms", problems)
        for k in ("sessions_with_records", "sessions_missing_started",
                  "rounds_shown", "records_valid", "records_torn",
                  "records_stale_ignored", "dropped_overflow",
                  "dropped_expired", "dropped_encode", "dropped_corrupt",
                  "dropped_old_schema"):
            if not _is_int(cov.get(k)):
                problems.append(f"report.coverage.{k} is not an integer")
    _check_run_config(report.get("run_config"), "report.run_config", problems)
    if report.get("ingest_binding") not in ("unbound", "bound", "unknown"):
        problems.append("report.ingest_binding is invalid")
    if not isinstance(report.get("ingest_controlled"), bool):
        problems.append("report.ingest_controlled is not a bool")
    if not isinstance(report.get("identity_ambiguous"), bool):
        problems.append("report.identity_ambiguous is not a bool")
    return problems


def check_meta(meta):
    problems = []
    if not _check_keys(meta, META_KEYS, "meta", problems):
        return problems
    if not _is_int(meta.get("schema")):
        problems.append("meta.schema is not an integer")
    if not isinstance(meta.get("tool_version"), str):
        problems.append("meta.tool_version is not a string")
    src = meta.get("sources")
    if _check_keys(src, SOURCE_KEYS, "meta.sources", problems):
        if not isinstance(src.get("source"), str) or not isinstance(src.get("method"), str):
            problems.append("meta.sources source/method is not a string")
        for k in ("exclusions", "limits"):
            v = src.get(k)
            if not isinstance(v, list) or not all(isinstance(x, str) for x in v):
                problems.append(f"meta.sources.{k} is not a list of strings")
    if not (isinstance(meta.get("input_sha256"), str) and SHA256_RE.fullmatch(meta["input_sha256"])):
        problems.append("meta.input_sha256 is not 64 lowercase hex")
    if not _is_int(meta.get("input_bytes")) or meta["input_bytes"] < 0:
        problems.append("meta.input_bytes is invalid")
    _check_inputs(meta.get("inputs"), "meta.inputs", problems)
    flags = meta.get("flags")
    if _check_keys(flags, FLAGS_KEYS, "meta.flags", problems):
        for k in ("split_cutoff_provided", "run_meta_provided"):
            if not isinstance(flags.get(k), bool):
                problems.append(f"meta.flags.{k} is not a bool")
        for k in ("eval_result_count", "key_log_count", "tsf_latency_log_count"):
            if not _is_int(flags.get(k)) or flags[k] < 0:
                problems.append(f"meta.flags.{k} is invalid")
    if meta.get("split_method") not in ("cutoff", "midpoint"):
        problems.append("meta.split_method is invalid")
    # Remaining fields reuse the report's exact shapes.
    dummy = {
        "schema": meta["schema"], "tool_version": meta["tool_version"],
        "records": meta.get("records"), "rounds": meta.get("rounds"),
        "outcomes": meta.get("outcomes"), "candidates": meta.get("candidates"),
        "overflow": meta.get("overflow"), "expired": meta.get("expired"),
        "torn": meta.get("torn"), "dropped_encode": meta.get("dropped_encode"),
        "dropped_corrupt": meta.get("dropped_corrupt"),
        "dropped_old_schema": meta.get("dropped_old_schema"),
        "accepted_share": meta.get("accepted_share"),
        "accepted_precision": meta.get("accepted_precision"),
        "latency_us": meta.get("latency_us"), "dt_ms": meta.get("dt_ms"),
        "sd_ms": meta.get("sd_ms"), "by_version": meta.get("by_version"),
        "by_surface": meta.get("by_surface"), "by_layout": meta.get("by_layout"),
        "by_kind": meta.get("by_kind"), "by_cause": meta.get("by_cause"),
        "by_candidate_language": meta.get("by_candidate_language"),
        "by_candidate_kind": meta.get("by_candidate_kind"),
        "by_opposite": meta.get("by_opposite"),
        "by_mode_change": meta.get("by_mode_change"),
        "time_split": meta.get("time_split"), "key_log": meta.get("key_log"),
        "coverage": meta.get("coverage"),
        "run_config": meta.get("run_config"),
        "ingest_binding": meta.get("ingest_binding"),
        "ingest_controlled": meta.get("ingest_controlled"),
        "identity_ambiguous": meta.get("identity_ambiguous"),
        "tsf_latency": meta.get("tsf_latency"),
    }
    # Validate those fields with the report helpers without requiring absent keys.
    if _check_keys(dummy.get("records"), RECORDS_KEYS, "meta.records", problems):
        for k in RECORDS_KEYS:
            if not _is_int(dummy["records"].get(k)):
                problems.append(f"meta.records.{k} is not an integer")
    if _check_keys(dummy.get("rounds"), ROUNDS_KEYS, "meta.rounds", problems):
        for k in ROUNDS_KEYS:
            if not _is_int(dummy["rounds"].get(k)):
                problems.append(f"meta.rounds.{k} is not an integer")
    if not isinstance(dummy.get("outcomes"), dict):
        problems.append("meta.outcomes is not an object")
    if _check_keys(dummy.get("candidates"), CANDIDATES_KEYS, "meta.candidates", problems):
        for k in CANDIDATES_KEYS:
            if not _is_int(dummy["candidates"].get(k)):
                problems.append(f"meta.candidates.{k} is not an integer")
    for k in ("overflow", "expired", "torn", "dropped_encode",
              "dropped_corrupt", "dropped_old_schema"):
        if not _is_int(dummy.get(k)):
            problems.append(f"meta.{k} is not an integer")
    _check_ratio(dummy.get("accepted_share"), "meta.accepted_share", problems)
    _check_ratio(dummy.get("accepted_precision"), "meta.accepted_precision", problems)
    for q in ("latency_us", "dt_ms", "sd_ms"):
        _check_quantiles(dummy.get(q), "meta." + q, problems)
    for name, dim in (("by_version", "model_version"),
                      ("by_surface", "surface"),
                      ("by_layout", "layout"),
                      ("by_kind", "offer_kind"),
                      ("by_cause", "error_cause"),
                      ("by_candidate_language", "candidate_language"),
                      ("by_candidate_kind", "candidate_kind"),
                      ("by_opposite", "opposite"),
                      ("by_mode_change", "mode_change")):
        _check_by_map(dummy.get(name), "meta." + name, dim, problems)
    _check_time_split(dummy.get("time_split"), "meta.time_split", problems)
    _check_key_log(dummy.get("key_log"), "meta.key_log", problems)
    _check_tsf_latency(dummy.get("tsf_latency"), "meta.tsf_latency", problems)
    _check_confidence_stats(meta.get("confidence_stats"),
                            "meta.confidence_stats", problems)
    cov = dummy.get("coverage")
    if isinstance(cov, dict) and _check_keys(cov, COVERAGE_KEYS, "meta.coverage", problems):
        oc = cov.get("on_counts")
        if isinstance(oc, dict) and _check_keys(oc, {str(i) for i in range(1, 9)}, "meta.coverage.on_counts", problems):
            for k in oc:
                if not _is_int(oc[k]):
                    problems.append(f"meta.coverage.on_counts.{k} is not an integer")
        _check_quantiles(cov.get("duration_ms"), "meta.coverage.duration_ms", problems)
        for k in ("sessions_with_records", "sessions_missing_started",
                  "rounds_shown", "records_valid", "records_torn",
                  "records_stale_ignored", "dropped_overflow",
                  "dropped_expired", "dropped_encode", "dropped_corrupt",
                  "dropped_old_schema"):
            if not _is_int(cov.get(k)):
                problems.append(f"meta.coverage.{k} is not an integer")
    _check_run_config(dummy.get("run_config"), "meta.run_config", problems)
    if dummy.get("ingest_binding") not in ("unbound", "bound", "unknown"):
        problems.append("meta.ingest_binding is invalid")
    if not isinstance(dummy.get("ingest_controlled"), bool):
        problems.append("meta.ingest_controlled is not a bool")
    if not isinstance(dummy.get("identity_ambiguous"), bool):
        problems.append("meta.identity_ambiguous is not a bool")
    return problems


def check_proposals(proposals):
    problems = []
    if not _check_keys(proposals, PROPOSAL_KEYS, "proposals", problems):
        return problems
    if not _is_int(proposals.get("schema")):
        problems.append("proposals.schema is not an integer")
    if not isinstance(proposals.get("tool_version"), str):
        problems.append("proposals.tool_version is not a string")
    if not isinstance(proposals.get("source"), str):
        problems.append("proposals.source is not a string")
    _check_inputs(proposals.get("inputs"), "proposals.inputs", problems)
    entries = proposals.get("proposals")
    if not isinstance(entries, list):
        problems.append("proposals.proposals is not a list")
        return problems
    for i, e in enumerate(entries):
        ew = f"proposals.proposals[{i}]"
        if not _check_keys(e, PROPOSAL_ENTRY_KEYS, ew, problems):
            continue
        if e.get("target_kind") not in PROPOSAL_TARGET_KINDS:
            problems.append(f"{ew}.target_kind is invalid")
        if not isinstance(e.get("target"), str):
            problems.append(f"{ew}.target is not a string")
        if e.get("status") not in PROPOSAL_STATUSES:
            problems.append(f"{ew}.status is invalid")
        if e.get("auto_applied") is not False:
            problems.append(f"{ew}.auto_applied is not false")
        if not _is_int(e.get("sample_size")) or not isinstance(e.get("meets_min_sample"), bool):
            problems.append(f"{ew}.sample_size/meets_min_sample invalid")
        for k in ("expected_effect_metric", "required_ruling", "owner_task"):
            if not isinstance(e.get(k), str):
                problems.append(f"{ew}.{k} is not a string")
        if e.get("direction") is not None and not isinstance(e.get("direction"), str):
            problems.append(f"{ew}.direction is not a string or null")
        ev = e.get("evidence")
        if not _check_keys(ev, PROPOSAL_EVIDENCE_KEYS, ew + ".evidence", problems):
            continue
        ewhere = ew + ".evidence"
        _check_proposal_evidence(ev, ewhere, problems)
    return problems


def _check_proposal_evidence(ev, where, problems):
    counts = ev.get("counts")
    if _check_keys(counts, EVIDENCE_COUNTS_KEYS, where + ".counts", problems):
        for k in EVIDENCE_COUNTS_KEYS - {"eval_metrics"}:
            if not _is_int(counts.get(k)) or counts[k] < 0:
                problems.append(f"{where}.counts.{k} is not a non-negative integer")
        em = counts.get("eval_metrics")
        if not isinstance(em, list):
            problems.append(f"{where}.counts.eval_metrics is not a list")
        else:
            for j, item in enumerate(em):
                iw = f"{where}.counts.eval_metrics[{j}]"
                if not _check_keys(item, EVIDENCE_EVAL_METRIC_KEYS, iw, problems):
                    continue
                if item.get("profile") is not None and item["profile"] not in EVAL_PROFILES:
                    problems.append(f"{iw}.profile is invalid")
                if item.get("ranker") is not None and item["ranker"] not in EVAL_RANKERS:
                    problems.append(f"{iw}.ranker is invalid")
                if item.get("surface") is not None and item["surface"] not in ENUMS["sf"]:
                    problems.append(f"{iw}.surface is invalid")
                if item.get("layout") is not None and not safe_layout_id(item["layout"]):
                    problems.append(f"{iw}.layout is invalid or carries a path")
                for k in ("top1_acc", "top3_acc"):
                    v = item.get(k)
                    if v is not None and not (isinstance(v, (int, float)) and
                                              not isinstance(v, bool) and
                                              math.isfinite(v)):
                        problems.append(f"{iw}.{k} is not finite numeric or null")
                for k in ("total", "suggested"):
                    v = item.get(k)
                    if not _is_int(v) or v < 0:
                        problems.append(f"{iw}.{k} is not a non-negative integer")
    dens = ev.get("denominators")
    if _check_keys(dens, EVIDENCE_DENOM_KEYS, where + ".denominators", problems):
        for k in EVIDENCE_DENOM_KEYS:
            if not _is_int(dens.get(k)) or dens[k] < 0:
                problems.append(f"{where}.denominators.{k} is not a non-negative integer")
    if ev.get("slice") not in ("all", "earlier", "later"):
        problems.append(f"{where}.slice is invalid")
    if ev.get("surface") is not None and ev["surface"] not in ENUMS["sf"]:
        problems.append(f"{where}.surface is invalid")
    if ev.get("layout") is not None and not safe_layout_id(ev["layout"]):
        problems.append(f"{where}.layout is invalid or carries a path")
    if ev.get("kind") is not None and ev["kind"] not in ENUMS["ok"]:
        problems.append(f"{where}.kind is invalid")
    if ev.get("cause") is not None and ev["cause"] not in ENUMS["cause"]:
        problems.append(f"{where}.cause is invalid")
    if ev.get("position") is not None and ev["position"] not in ENUMS["ep"]:
        problems.append(f"{where}.position is invalid")
    if ev.get("guard") is not None and ev["guard"] not in ("0", "1", "2", "3"):
        problems.append(f"{where}.guard is invalid")
    for name in ("model_version", "base_model_version"):
        v = ev.get(name)
        if v is not None and not (isinstance(v, str) and
                                  (MODEL_VERSION_RE.fullmatch(v) or v == "unparsed")):
            problems.append(f"{where}.{name} is invalid")
    v = ev.get("provider_schema")
    if v is not None and not (v in ("none", "unparsed") or
                              (isinstance(v, str) and v.startswith("fe25-personal/") and
                               _valid_base_model(v[len("fe25-personal/"):]))):
        problems.append(f"{where}.provider_schema is invalid")
    rl = ev.get("run_label")
    if rl is not None and not (isinstance(rl, str) and RUN_LABEL_RE.fullmatch(rl)):
        problems.append(f"{where}.run_label is invalid")
    rc = ev.get("run_config")
    if rc is not None and _check_keys(rc, EVIDENCE_RUN_CONFIG_KEYS, where + ".run_config", problems):
        rw = where + ".run_config"
        if not isinstance(rc.get("provided"), bool):
            problems.append(f"{rw}.provided is not a bool")
        for name, cap in (("run_label", 128), ("setup", 128), ("build", 64)):
            val = rc.get(name)
            if val is not None:
                if name == "run_label":
                    if not (isinstance(val, str) and RUN_LABEL_RE.fullmatch(val)):
                        problems.append(f"{rw}.{name} is invalid")
                elif not _no_path_string(val, cap):
                    problems.append(f"{rw}.{name} is invalid or carries a path")
        _check_options_complete(rc.get("options"), rw + ".options", problems)
        if rc.get("layout") is not None and not safe_layout_id(rc["layout"]):
            problems.append(f"{rw}.layout is invalid")
        if rc.get("surface") is not None and rc["surface"] not in ENUMS["sf"]:
            problems.append(f"{rw}.surface is invalid")
        if rc.get("frontend") is not None and rc["frontend"] not in ENUMS["fe"]:
            problems.append(f"{rw}.frontend is invalid")
        for name, allowed in (("switch", ("on", "off", "unknown")),
                              ("ingest_binding", ("unbound", "bound", "unknown")),
                              ("arm", ("on", "off", "unknown")),
                              ("provider", ("attached", "absent", "unknown"))):
            if rc.get(name) not in allowed:
                problems.append(f"{rw}.{name} is invalid")
        sc = rc.get("session_count")
        if sc is not None and not (_is_int(sc) and sc >= 0):
            problems.append(f"{rw}.session_count is invalid")
    cov = ev.get("coverage")
    if cov is not None and _check_keys(cov, EVIDENCE_COVERAGE_KEYS, where + ".coverage", problems):
        cw = where + ".coverage"
        for k in ("rounds_shown", "records_valid", "dropped_overflow",
                  "dropped_expired", "dropped_encode", "dropped_corrupt",
                  "dropped_old_schema"):
            if not _is_int(cov.get(k)) or cov[k] < 0:
                problems.append(f"{cw}.{k} is not a non-negative integer")
        for k in ("identity_ambiguous", "ingest_controlled"):
            if not isinstance(cov.get(k), bool):
                problems.append(f"{cw}.{k} is not a bool")
        if cov.get("ingest_binding") not in ("unbound", "bound", "unknown"):
            problems.append(f"{cw}.ingest_binding is invalid")
        oc = cov.get("on_counts")
        if isinstance(oc, dict) and _check_keys(oc, {str(i) for i in range(1, 9)}, cw + ".on_counts", problems):
            for k in oc:
                if not _is_int(oc[k]):
                    problems.append(f"{cw}.on_counts.{k} is not an integer")
    return problems


def digest_problems(kind: str, obj) -> list[str]:
    """Structural check of 64-hex file digests and banned 32/16-hex tokens."""
    problems = []

    def walk(x, path):
        if isinstance(x, dict):
            for k, v in x.items():
                walk(v, path + (str(k),))
        elif isinstance(x, list):
            for i, v in enumerate(x):
                walk(v, path + (str(i),))
        elif isinstance(x, str):
            allowed_digest = False
            if kind == "meta" and path in (
                    ("input_sha256",),
                    ("run_config", "artifact_sha256"),
                    ("run_config", "state_sha256")):
                allowed_digest = True
            if kind in ("report", "meta") and path in (
                    ("run_config", "artifact_sha256"),
                    ("run_config", "state_sha256")):
                allowed_digest = True
            if kind in ("meta", "proposals") and len(path) == 3 and \
                    path[0] == "inputs" and path[1].isdigit() and \
                    path[2] == "sha256":
                allowed_digest = True
            if allowed_digest:
                if not SHA256_RE.fullmatch(x):
                    problems.append(f"{kind} digest at {'/'.join(path)} is not 64 lowercase hex")
            elif HEX64_RE.search(x):
                problems.append(f"{kind} carries a 64-hex digest at unexpected path {'/'.join(path)}")
            if HEX32_RE.search(x):
                problems.append(f"{kind} carries a 32-hex record hash at {'/'.join(path)}")
            if HEX16_RE.search(x):
                problems.append(f"{kind} carries a 16-hex key id at {'/'.join(path)}")
    walk(obj, ())
    return problems


def privacy_problems(blobs, *, words=(), session_ids=(), paths=(), key_id=None,
                     key_hex=None, raw_lines=(), candidate_set_sha256=None):
    """Generic no-text/no-token scan over output strings (report/meta/proposals/stdout)."""
    problems = []
    for blob in blobs:
        for w in words:
            if w and w in blob:
                problems.append("output contains a synthetic word")
        for s in session_ids:
            if s and s in blob:
                problems.append("output contains a session id")
        for p in paths:
            if p and str(p) in blob:
                problems.append("output contains an input path")
        for line in raw_lines:
            if line and line in blob:
                problems.append("output contains a raw log line")
        if key_id and key_id in blob:
            problems.append("output contains the key id")
        if key_hex and key_hex in blob:
            problems.append("output contains the key bytes")
        if candidate_set_sha256 and candidate_set_sha256 in blob:
            problems.append("output contains candidate_set_sha256")
        if HEX32_RE.search(blob):
            problems.append("output contains a 32-hex token")
        if HEX16_RE.search(blob):
            problems.append("output contains a 16-hex token")
    return problems


def _nf_decode(data: bytes, i: int):
    """Decode one UTF-8 code point like the C suggestion_nf helper; None if malformed."""
    b = data[i]
    if b < 0x80:
        return b, 1
    if (b & 0xE0) == 0xC0:
        n, v = 2, b & 0x1F
    elif (b & 0xF0) == 0xE0:
        n, v = 3, b & 0x0F
    elif (b & 0xF8) == 0xF0:
        n, v = 4, b & 0x07
    else:
        return None
    if i + n > len(data):
        return None
    for k in range(1, n):
        c = data[i + k]
        if (c & 0xC0) != 0x80:
            return None
        v = (v << 6) | (c & 0x3F)
    if n == 2 and v < 0x80:
        return None
    if n == 3 and v < 0x800:
        return None
    if n == 4 and v < 0x10000:
        return None
    if v > 0x10FFFF or 0xD800 <= v <= 0xDFFF:
        return None
    return v, n


def nf_bytes(data: bytes) -> bytes:
    """Hash normal form NF (§467.1): compose complete modern L+V(+T) jamo to
    precomposed Hangul syllables; copy every other/malformed byte unchanged."""
    out = bytearray()
    p = 0
    while p < len(data):
        dec = _nf_decode(data, p)
        if dec is None:
            out.append(data[p])
            p += 1
            continue
        c, n = dec
        if 0x1100 <= c <= 0x1112 and p + n < len(data):
            dv = _nf_decode(data, p + n)
            if dv is not None and 0x1161 <= dv[0] <= 0x1175:
                v, vn = dv
                composed = 0xAC00 + ((c - 0x1100) * 21 + (v - 0x1161)) * 28
                skip = n + vn
                if p + skip < len(data):
                    dt = _nf_decode(data, p + skip)
                    if dt is not None and 0x11A8 <= dt[0] <= 0x11C2:
                        composed += dt[0] - 0x11A7
                        skip += dt[1]
                out.extend(chr(composed).encode("utf-8"))
                p += skip
                continue
        out.extend(data[p:p + n])
        p += n
    return bytes(out)


def nf_text(s: str) -> str:
    data = nf_bytes(s.encode("utf-8"))
    return data.decode("utf-8", errors="surrogateescape")


def hmac16(key: bytes, domain: str, payload: bytes) -> bytes:
    """RFC 4231 HMAC-SHA-256, first 16 bytes; message = label || 0x00 || payload."""
    msg = domain.encode("ascii") + b"\x00" + payload
    return hmac.new(key, msg, hashlib.sha256).digest()[:16]


def hmac16_hex(key: bytes, domain: str, payload: bytes) -> str:
    return hmac16(key, domain, payload).hex()


def key_id_bytes(key: bytes) -> bytes:
    """First 8 bytes of HMAC `suggestion1:key-id` (empty payload)."""
    return hmac16(key, "suggestion1:key-id", b"")[:8]


def key_id_hex(key: bytes) -> str:
    return key_id_bytes(key).hex()


def layout_digest(key: bytes, layout: str) -> bytes:
    """First 8 bytes of HMAC `suggestion1:layout` over the layout id."""
    return hmac16(key, "suggestion1:layout", layout.encode("utf-8"))[:8]


def model_digest(key: bytes, model: str) -> bytes:
    """First 8 bytes of HMAC `suggestion1:model` over the model version."""
    return hmac16(key, "suggestion1:model", model.encode("ascii"))[:8]


def key_hash(key: bytes, layout: str, key_code: int) -> str:
    payload = layout.encode("utf-8") + b"\x00" + struct.pack("<H", key_code & 0xFFFF)
    return hmac16_hex(key, "suggestion1:key", payload)


def crc32(data: bytes) -> int:
    return zlib.crc32(data) & 0xFFFFFFFF


def _int_field(rec: dict, name: str, lo: int, hi: int) -> str | None:
    if name not in rec:
        return f"missing field `{name}`"
    v = rec[name]
    if type(v) is not int:
        return f"`{name}` is not an integer"
    if v < lo or v > hi:
        return f"`{name}` out of range"
    return None


def _str_field(rec: dict, name: str, cap: int, hex_only: bool = False,
               min_len: int = 1) -> str | None:
    if name not in rec:
        return f"missing field `{name}`"
    v = rec[name]
    if not isinstance(v, str):
        return f"`{name}` is not a string"
    if len(v) < min_len or len(v) > cap:
        return f"`{name}` length out of range"
    if hex_only:
        if not HEX_RE.match(v):
            return f"`{name}` is not lowercase hex"
    elif not STRING_RE.match(v):
        return f"`{name}` contains a byte outside the canonical set"
    return None


def map_guard_bits(entry_guard: int, list_guard: int) -> int:
    """Map engine guard bits (1/2/4) to the record gm mask (0x1/0x2)."""
    gm = 0
    if (entry_guard & 2) or (list_guard & 1):
        gm |= 0x0001
    if list_guard & 4:
        gm |= 0x0002
    return gm


def _derived_ep(ei: int, ew: int) -> str:
    if ei == 0:
        return "start"
    if ei > 0 and (ew == 0 or ei >= ew - 1):
        return "late"
    return "middle"


def validate_record(rec: dict, *, canonical_order: list[str] | None = None) -> str | None:
    """Validate every domain, optional-field and consistency rule of §1
    (v1 42 fields, v2 48 appended fields)."""
    if not isinstance(rec, dict):
        return "record is not an object"
    version = rec.get("v")
    order = FIELD_ORDER_V2 if version == 2 else FIELD_ORDER
    keys = canonical_order if canonical_order is not None else list(rec.keys())
    if keys != [f for f in order if f in rec]:
        return "fields are not in canonical order or an unknown field exists"
    unknown = [k for k in rec if k not in order]
    if unknown:
        return f"unknown field `{unknown[0]}`"
    missing = [f for f in order if f not in OPTIONAL_FIELDS and f not in rec]
    if missing:
        return f"missing field `{missing[0]}`"

    for name, lo, hi in (
        ("v", *U16), ("seq", 1, U64[1]), ("wt", *U64), ("t", *U64),
        ("dt", *U64), ("lat", *U64), ("ei", 0, 255), ("ew", 0, 255),
        ("ed", 0, 255), ("gm", 0, 0xFFFF), ("fm", 0, 0xFFFF),
        ("fq", *I32), ("mr", *U32), ("cx", *I32), ("ec", *U32),
        ("kf", *I32), ("kr", *U32), ("sc", *I32), ("rk", 0, 7),
        ("on", 1, 8), ("sid", *U64), ("shown", 0, 1),
    ):
        err = _int_field(rec, name, lo, hi)
        if err:
            return err
    if rec["v"] not in (1, 2):
        return "`v` is not schema version 1 or 2"

    for name, cap, hex_only in (
        ("crc", 8, True), ("ki", 16, True), ("s", 20, False),
        ("mv", 48, False), ("lay", 31, False),
        ("sh", 32, True), ("th", 32, True),
    ):
        err = _str_field(rec, name, cap, hex_only=hex_only, min_len=8 if name == "crc" else 1)
        if err:
            return err
    if len(rec["crc"]) != 8:
        return "`crc` is not 8 hex characters"
    if len(rec["ki"]) != 16:
        return "`ki` is not 16 hex characters"
    if len(rec["s"]) != 20 or not SESSION_RE.match(rec["s"]):
        return "`s` is not YYYY-MM-DDTHH:MM:SSZ"
    for name, min_len in (("mv", 1), ("lay", 1)):
        if len(rec[name]) < min_len:
            return f"`{name}` is empty"

    for name in ("sd",):
        if name in rec:
            if type(rec[name]) is not int or rec[name] < 0 or rec[name] > UINT64_MAX:
                return f"`{name}` out of range"
    if "llay" in rec:
        err = _str_field(rec, "llay", 31)
        if err:
            return err
    if "kh" in rec:
        err = _str_field(rec, "kh", 32, hex_only=True)
        if err:
            return err
        if len(rec["kh"]) != 32:
            return "`kh` is not 32 hex characters"
    for name in ("ph", "fh"):
        if name in rec:
            err = _str_field(rec, name, 32, hex_only=True)
            if err:
                return err
            if len(rec[name]) != 32:
                return f"`{name}` is not 32 hex characters"
    for name, values in ENUMS.items():
        if rec[name] not in values:
            return f"`{name}` is not a known value"

    # Guards/features masks.
    if rec["gm"] & ~GM_BITS:
        return "`gm` has an unknown bit set"
    if rec["fm"] & ~FM_BITS:
        return "`fm` has an unknown bit set"
    fm = rec["fm"]
    for bit, name in ((0x0001, "fq"), (0x0004, "cx"), (0x0008, "ec"), (0x0010, "kf")):
        if not (fm & bit) and rec[name] != 0:
            return f"`{name}` must be canonical zero when its feature bit is clear"
    if not (fm & 0x0002) and rec["mr"] != UINT32_MAX:
        return "`mr` must be 4294967295 when its feature bit is clear"
    if (fm & 0x0002) and rec["mr"] > 499:
        return "`mr` must be 0..499 when its feature bit is set"
    if not (fm & 0x0020) and rec["kr"] != UINT32_MAX:
        return "`kr` must be 4294967295 when its feature bit is clear"
    if (fm & 0x0020) and rec["kr"] > 4294967294:
        return "`kr` exceeds its saturation value"
    if bool(fm & 0x0030) != ("kh" in rec):
        return "`kh` presence must match feature bits 0x0010/0x0020"

    # Suggestion kind / cause / unit / position consistency.
    ok, cause, eu, ei, ep, ew, ed = (
        rec["ok"], rec["cause"], rec["eu"], rec["ei"], rec["ep"], rec["ew"], rec["ed"]
    )
    if ok == "completion":
        if (cause, eu, ei, ep, ew, ed) != ("none", "none", 255, "none", 0, 0):
            return "completion has non-canonical cause/unit/edit fields"
    else:
        if cause == "none":
            return "typo cannot have cause=none"
        if ed not in (1, 2, 255):
            return "typo `ed` must be 1, 2 or 255"
        end_ok = cause in ("omission", "doubling")
        if eu == "none":
            if (ei, ew, ep) != (255, 0, "none"):
                return "eu=none requires ei=255, ew=0, ep=none"
        else:
            if ew == 0 or ei > 254 or ei > ew:
                return "error index/length/place are inconsistent"
            if ei == ew and (not end_ok or ew > 254):
                return "error index/length/place are inconsistent"
            if ep != _derived_ep(ei, ew):
                return "error index/length/place are inconsistent"
        if cause in KNOWN_TYPO_CAUSES:
            if eu == "none" or ed not in (1, 2):
                return "known typo cause requires a unit and ed 1-2"
        if cause == "digit-in-word" and eu != "key":
            return "digit-in-word uses eu=key"
        if cause == "space-in-word" and eu != "syllable":
            return "space-in-word uses eu=syllable"
        if cause in ("physical-neighbour", "transposition-rollover",
                     "rare-key-recall", "omission", "doubling",
                     "onscreen-neighbour", "digit-in-word",
                     "insertion") and eu != "key":
            return f"{cause} uses eu=key"

    if version not in (1, 2):
        return "`v` is not schema version 1 or 2"
    if version == 2:
        for name, lo, hi in (("co", 0, 1), ("cf", 0, 255)):
            err = _int_field(rec, name, lo, hi)
            if err:
                return err
        for name, cap in (("cl", 15), ("ck", 23), ("cv", 32), ("mc", 15)):
            err = _str_field(rec, name, cap)
            if err:
                return err
        for name, values in ENUMS_V2.items():
            if rec[name] not in values:
                return f"`{name}` is not a known value"
        if rec["cv"] not in CONFIDENCE_FORMULAS:
            return "`cv` is not a registered confidence formula"
        if rec["co"] != (1 if rec["cl"] != rec["mode"] else 0):
            return "`co` must equal (cl != mode ? 1 : 0)"
        if rec["mode"] == "latin":
            if "llay" not in rec or rec["llay"] == rec["lay"]:
                return "mode=latin requires a distinct `llay`"
        if rec["shown"] == 1:
            if not (0 <= rec["cf"] <= 100):
                return "shown record `cf` must be 0..100"
        elif rec["cf"] != 255:
            return "shown=0 record `cf` must be 255"
        oc_v2, mc_v2 = rec["oc"], rec["mc"]
        if oc_v2 == "pending":
            if mc_v2 != "none":
                return "pending requires mc=none"
        elif oc_v2 == "kept":
            want = rec["cl"] if rec["co"] else "none"
            if mc_v2 != want:
                return "kept mc must be cl on a language switch else none"
        elif oc_v2 in ("backspace-undone", "dismissed", "retyped",
                       "not-chosen", "not-shown"):
            if mc_v2 != "none":
                return f"{oc_v2} requires mc=none"
        elif oc_v2 == "mode-switched":
            if mc_v2 not in ("hangul", "latin", "unknown"):
                return "mode-switched mc must be hangul/latin/unknown"
        elif oc_v2 == "unknown":
            if mc_v2 not in ("none", "unknown"):
                return "unknown mc must be none or unknown"
        if rec["mode"] == "latin" and rec["ok"] == "typo":
            if rec["cause"] in ("digit-in-word", "space-in-word") or \
                    rec["eu"] == "syllable":
                return "Latin typo uses key units, not dubeolsik split causes"
        if rec["ck"] == "mixed":
            # FE25 2026-12-26 (#339): mixed stem+particle correlations.
            if rec["mode"] != "latin":
                return "ck=mixed requires mode=latin"
            if rec["cl"] != "latin":
                return "ck=mixed requires cl=latin"
            if rec["co"] != 0:
                return "ck=mixed requires co=0"
            if rec["ok"] != "completion":
                return "ck=mixed requires ok=completion"
            if (rec["cause"], rec["eu"], rec["ei"], rec["ep"], rec["ew"], rec["ed"]) != (
                    "none", "none", 255, "none", 0, 0):
                return "ck=mixed requires canonical completion metadata"
            if rec["oc"] == "mode-switched":
                if rec["mc"] not in ("hangul", "latin", "unknown"):
                    return "mixed mode-switched mc must be hangul/latin/unknown"
            elif rec["oc"] == "unknown":
                if rec["mc"] not in ("none", "unknown"):
                    return "mixed unknown mc must be none or unknown"
            else:
                if rec["mc"] != "none":
                    return f"mixed {rec['oc']} requires mc=none"
    # Outcome state machine (§1.2).
    oc, shown, dt = rec["oc"], rec["shown"], rec["dt"]
    has_sd, has_fh = "sd" in rec, "fh" in rec
    if oc == "not-shown":
        if shown != 0:
            return "oc=not-shown requires shown=0"
        if dt != 0 or has_sd or has_fh:
            return "not-shown has dt=0 and no sd/fh"
    elif shown == 0:
        return "shown=0 is only legal with oc=not-shown"
    elif oc == "pending":
        if dt != UINT64_MAX or has_fh:
            return "pending requires dt sentinel and no fh"
    elif oc == "kept":
        if dt == UINT64_MAX or not has_sd or has_fh:
            return "kept requires observed dt, sd and no fh (=sh)"
    elif oc == "dismissed":
        if dt == UINT64_MAX or has_sd or has_fh:
            return "dismissed requires observed dt and no sd/fh"
    elif oc == "retyped":
        if dt == UINT64_MAX or has_sd or not has_fh:
            return "retyped requires observed dt, fh and no sd"
        if rec["fh"] == rec["th"]:
            return "retyped final hash must differ from th"
    elif oc == "backspace-undone":
        if dt == UINT64_MAX or not has_sd:
            return "backspace-undone requires observed dt and sd"
    elif oc == "not-chosen":
        if dt == UINT64_MAX or has_sd or has_fh:
            return "not-chosen requires observed dt and no sd/fh"
    elif oc == "mode-switched":
        if dt == UINT64_MAX or has_fh:
            return "mode-switched requires observed dt and no fh"
    elif oc == "unknown":
        if has_fh:
            return "unknown has no fh"
    if rec["rk"] >= rec["on"]:
        return "`rk` must be < `on`"
    return None


def render_record(rec: dict) -> str:
    """Canonical line for a validated record; CRC is computed here."""
    err = validate_record(rec)
    if err:
        raise ValueError(err)
    order = FIELD_ORDER_V2 if rec.get("v") == 2 else FIELD_ORDER
    body_parts = []
    for name in order:
        if name == "crc" or name not in rec:
            continue
        v = rec[name]
        if isinstance(v, str):
            body_parts.append(f'"{name}":"{v}"')
        else:
            body_parts.append(f'"{name}":{v}')
    body = ",".join(body_parts)
    crc = crc32(("," + body + "}").encode("ascii"))
    return f'{{"crc":"{crc:08x}",{body}}}'


def record_from_input(inp: dict, key: bytes) -> dict:
    """Build the logical record from a fixture/writer input and the test key.

    Raw words are hashed transiently here; the production writers never keep
    them.  `suggested_word`/`typed_word` are required; `prev_word`/`final_word`
    are present only when the caller observed them.
    """
    rec: dict = {}
    rec["crc"] = "00000000"  # placeholder; render_record recomputes
    rec["v"] = inp.get("v", 1)
    rec["ki"] = inp.get("ki", key_id_hex(key))
    for name in ("seq", "s", "wt", "t", "dt"):
        if name in inp:
            rec[name] = inp[name]
    if "sd" in inp:
        rec["sd"] = inp["sd"]
    rec["lat"] = inp["lat"]
    rec["mv"] = inp["mv"]
    rec["sf"] = inp["sf"]
    rec["fe"] = inp["fe"]
    rec["lay"] = inp["lay"]
    if "llay" in inp:
        rec["llay"] = inp["llay"]
    rec["mode"] = inp["mode"]
    rec["ok"] = inp["ok"]
    rec["cause"] = inp["cause"]
    rec["eu"] = inp["eu"]
    rec["ei"] = inp["ei"]
    rec["ep"] = inp["ep"]
    rec["ew"] = inp["ew"]
    rec["ed"] = inp["ed"]
    rec["gm"] = inp["gm"]
    rec["fm"] = inp["fm"]
    rec["fq"] = inp["fq"]
    rec["mr"] = inp["mr"]
    rec["cx"] = inp["cx"]
    rec["ec"] = inp["ec"]
    rec["kf"] = inp["kf"]
    rec["kr"] = inp["kr"]
    if inp["fm"] & 0x0030:
        key_layout = inp.get("key_layout", inp["lay"])
        rec["kh"] = inp.get("kh", key_hash(key, key_layout, inp["key_code"]))
    elif "kh" in inp:
        rec["kh"] = inp["kh"]
    rec["sc"] = inp["sc"]
    rec["rk"] = inp["rk"]
    rec["on"] = inp["on"]
    rec["sid"] = inp["sid"]
    rec["shown"] = inp["shown"]
    rec["sh"] = inp.get("sh", hmac16_hex(
        key, "suggestion1:word", nf_bytes(inp["suggested_word"].encode("utf-8"))))
    rec["th"] = inp.get("th", hmac16_hex(
        key, "suggestion1:prefix", nf_bytes(inp["typed_word"].encode("utf-8"))))
    if "ph" in inp:
        rec["ph"] = inp["ph"]
    elif "prev_word" in inp:
        rec["ph"] = hmac16_hex(key, "suggestion1:word",
                               nf_bytes(inp["prev_word"].encode("utf-8")))
    if "fh" in inp:
        rec["fh"] = inp["fh"]
    elif "final_word" in inp:
        rec["fh"] = hmac16_hex(key, "suggestion1:word",
                               nf_bytes(inp["final_word"].encode("utf-8")))
    rec["oc"] = inp["oc"]
    if rec["v"] == 2:
        for name in ("cl", "co", "ck", "cf", "cv", "mc"):
            rec[name] = inp[name]
    # Reflect any outcome-implied fields the input omitted by keeping them
    # explicit: the fixture input names every present field.
    rec["crc"] = "00000000"
    err = validate_record(rec)
    if err:
        raise ValueError(err)
    return rec


def encode_input(inp: dict, key: bytes) -> str:
    return render_record(record_from_input(inp, key))


# ---------------------------------------------------------------------------
# Canonical parser / validator for a line or padded ring slot
# ---------------------------------------------------------------------------
class CanonicalError(ValueError):
    pass


def parse_line(raw: bytes | str) -> dict:
    """Parse one canonical record; trailing ASCII spaces are stripped."""
    if isinstance(raw, bytes):
        try:
            text = raw.decode("ascii")
        except UnicodeDecodeError as exc:
            raise CanonicalError("non-ASCII line") from exc
    else:
        text = raw
    text = text.rstrip(" ")
    if not text:
        raise CanonicalError("empty line")
    if not text.startswith("{") or not text.endswith("}"):
        raise CanonicalError("not one object")
    keys_seen: list[str] = []
    duplicate = False

    def hook(pairs):
        nonlocal duplicate
        d = {}
        for k, v in pairs:
            if k in d:
                duplicate = True
            keys_seen.append(k)
            d[k] = v
        return d

    try:
        rec = json.loads(text, object_pairs_hook=hook)
    except (json.JSONDecodeError, ValueError) as exc:
        raise CanonicalError(f"JSON parse failed: {exc}") from exc
    if duplicate:
        raise CanonicalError("duplicate field")
    if not isinstance(rec, dict):
        raise CanonicalError("not an object")
    # object_pairs_hook runs for nested objects too, but the schema is flat;
    # verify the top-level key order through the parsed dict and a second check.
    top_keys = list(rec.keys())
    err = validate_record(rec, canonical_order=top_keys)
    if err:
        raise CanonicalError(err)
    if "crc" not in rec:
        raise CanonicalError("missing crc")
    # CRC covers bytes from the comma after crc through the closing brace.
    idx = text.find(',"v":')
    if idx < 0:
        raise CanonicalError("crc is not followed by the canonical comma")
    want = crc32(text[idx:].encode("ascii"))
    if rec["crc"] != f"{want:08x}":
        raise CanonicalError("crc mismatch")
    expected = render_record(rec)
    if expected != text:
        raise CanonicalError("non-canonical bytes")
    return rec


# ---------------------------------------------------------------------------
# Ring header / slot byte layout (§3)
# ---------------------------------------------------------------------------
def ring_layout(schema: int) -> tuple[int, int]:
    """(slot_count, slot_bytes) for a supported ring schema."""
    if schema not in RING_LAYOUTS:
        raise ValueError("unsupported ring schema")
    return RING_LAYOUTS[schema]


def pack_header(*, generation: int, write_seq: int, ingest_seq: int,
                dropped_overflow: int = 0, dropped_expired: int = 0,
                dropped_encode: int = 0, dropped_corrupt: int = 0,
                key_id: bytes = b"\x00" * 8, last_wall_ms: int = 0,
                schema: int = RING_SCHEMA,
                slot_count: int | None = None,
                dropped_old_schema: int = 0) -> bytes:
    if len(key_id) != 8:
        raise ValueError("key_id must be 8 bytes")
    if slot_count is None:
        slot_count = ring_layout(schema)[0]
    if ring_layout(schema) != (slot_count, RING_SLOT_BYTES):
        raise ValueError("unsupported ring layout")
    buf = bytearray(RING_HEADER_BYTES)
    buf[0:8] = RING_MAGIC
    struct.pack_into("<HHHH", buf, 8, schema, RING_HEADER_BYTES, slot_count,
                     RING_SLOT_BYTES)
    struct.pack_into("<IQQIIII", buf, 16, generation, write_seq, ingest_seq,
                     dropped_overflow, dropped_expired, dropped_encode,
                     dropped_corrupt)
    buf[52:60] = key_id
    struct.pack_into("<Q", buf, 60, last_wall_ms)
    if schema >= RING_SCHEMA:
        struct.pack_into("<I", buf, 68, dropped_old_schema)
    # remaining bytes up to 123 are reserved zero
    struct.pack_into("<I", buf, 124, crc32(bytes(buf[0:124])))
    return bytes(buf)


def unpack_header(buf: bytes) -> dict | None:
    if len(buf) != RING_HEADER_BYTES:
        return None
    if buf[0:8] != RING_MAGIC:
        return None
    fields = struct.unpack_from("<HHHH", buf, 8)
    schema, header_bytes, slot_count, slot_bytes = fields
    if schema not in RING_LAYOUTS:
        return None
    if (header_bytes, slot_count, slot_bytes) != (
            RING_HEADER_BYTES, *ring_layout(schema)):
        return None
    if struct.unpack_from("<I", buf, 124)[0] != crc32(buf[0:124]):
        return None
    gen, write_seq, ingest_seq, d_over, d_exp, d_enc, d_cor = \
        struct.unpack_from("<IQQIIII", buf, 16)
    dropped_old = struct.unpack_from("<I", buf, 68)[0] if schema >= 2 else 0
    return {
        "schema": schema, "generation": gen, "write_seq": write_seq,
        "ingest_seq": ingest_seq, "dropped_overflow": d_over,
        "dropped_expired": d_exp, "dropped_encode": d_enc,
        "dropped_corrupt": d_cor, "key_id": bytes(buf[52:60]),
        "last_wall_ms": struct.unpack_from("<Q", buf, 60)[0],
        "dropped_old_schema": dropped_old,
    }


def pack_slot(line: str | bytes, key_id: bytes, seq: int | None = None,
              slot_count: int = RING_SLOTS) -> bytes:
    """Canonical slot: line right-padded with ASCII spaces, newline at 1023."""
    if isinstance(line, str):
        raw = line.encode("ascii")
    else:
        raw = line
    if len(raw) > RING_SLOT_DATA:
        raise ValueError("line exceeds 1023 bytes")
    rec = parse_line(raw)
    if len(rec["ki"]) != 16:
        raise ValueError("ki")
    if key_id.hex() != rec["ki"]:
        raise ValueError("slot key_id mismatch")
    if seq is not None and rec["seq"] != seq:
        raise ValueError("slot seq mismatch")
    return raw + b" " * (RING_SLOT_DATA - len(raw)) + b"\n"


def unpack_slot(buf: bytes, index: int, key_id: bytes,
                slot_count: int = RING_SLOTS) -> dict | None:
    if len(buf) != RING_SLOT_BYTES:
        return None
    if buf == b"\x00" * RING_SLOT_BYTES:
        return None
    if buf[0:1] != b"{" or buf[RING_SLOT_DATA] != 0x0A:
        return None
    try:
        rec = parse_line(buf[0:RING_SLOT_DATA])
    except CanonicalError:
        return None
    if rec["ki"] != key_id.hex():
        return None
    if rec["seq"] < 1 or ((rec["seq"] - 1) % slot_count) != index:
        return None
    return rec


# ---------------------------------------------------------------------------
# Field-contract agreement with the C and Kotlin writers
# ---------------------------------------------------------------------------
def writer_problems(root: pathlib.Path = ROOT) -> list[str]:
    """Check the C and Kotlin writers declare the same field order, cause
    order, guard bits and ring schema/slot constants as this contract."""
    problems: list[str] = []
    c_path = root / "frontends/common/suggestion/suggestion_schema.c"
    types_path = root / "libhunmin/include/hunmin_suggestion_types.h"
    ring_h_path = root / "frontends/common/suggestion/suggestion_ring.h"
    kt_path = (root / "frontends/android/app/src/suggestionRecord/java/org/hunmin/ime/"
               "SuggestionRecordWriter.kt")
    patterns = (
        (c_path, "C writer", r"SUGGESTION_FIELD_ORDER\[\][^=]*=\s*\{(.*?)\}\s*;"),
        (kt_path, "Kotlin writer",
         r"SUGGESTION_FIELD_ORDER\s*=\s*listOf\s*\((.*?)\)\s*;"),
    )
    for path, label, pattern in patterns:
        if not path.is_file():
            problems.append(f"{label}: missing {path.relative_to(root)}")
            continue
        text = path.read_text(encoding="utf-8")
        m = re.search(pattern, text, re.S)
        if not m:
            problems.append(f"{label}: no SUGGESTION_FIELD_ORDER table found")
            continue
        found = tuple(re.findall(r'"([A-Za-z0-9_]+)"', m.group(1)))
        if found != FIELD_ORDER:
            problems.append(
                f"{label}: field order differs from tools/suggestion_schema.py: "
                f"{list(found)}")

    # v2 appended field order parity (C and Kotlin writers).
    for path, label, pattern in (
        (c_path, "C writer", r"SUGGESTION_FIELD_ORDER_V2\[\][^=]*=\s*\{(.*?)\}\s*;"),
        (kt_path, "Kotlin writer",
         r"SUGGESTION_FIELD_ORDER_V2\s*=\s*listOf\s*\((.*?)\)\s*;"),
    ):
        if not path.is_file():
            continue
        text = path.read_text(encoding="utf-8")
        m = re.search(pattern, text, re.S)
        if not m:
            problems.append(f"{label}: no v2 field-order table found")
            continue
        found = tuple(re.findall(r'"([A-Za-z0-9_]+)"', m.group(1)))
        if found != FIELD_ORDER_V2:
            problems.append(
                f"{label}: v2 field order differs from tools/suggestion_schema.py: "
                f"{list(found)}")

    if types_path.is_file():
        text = types_path.read_text(encoding="utf-8")
        m = re.search(r'#define\s+HUNMIN_SUGGESTION_CONFIDENCE_FORMULA_V2\s+"([^"]+)"', text)
        if not m:
            problems.append("C types: no v2 confidence formula constant")
        elif m.group(1) not in CONFIDENCE_FORMULAS:
            problems.append("C types: v2 confidence formula differs from tools/suggestion_schema.py")
    if kt_path.is_file():
        text = kt_path.read_text(encoding="utf-8")
        m = re.search(r'const\s+val\s+(?:FORMULA|CONFIDENCE_FORMULA)\s*=\s*"([^"]+)"', text)
        if not m:
            problems.append("Kotlin writer: no confidence FORMULA constant")
        elif m.group(1) not in CONFIDENCE_FORMULAS:
            problems.append("Kotlin writer: confidence formula differs from tools/suggestion_schema.py")

    def check_causes(path: pathlib.Path, label: str, pattern: str):
        if not path.is_file():
            problems.append(f"{label}: missing {path.relative_to(root)}")
            return
        text = path.read_text(encoding="utf-8")
        m = re.search(pattern, text, re.S)
        if not m:
            problems.append(f"{label}: no cause table found")
            return
        found = tuple(re.findall(r'"([A-Za-z0-9_-]+)"', m.group(1)))
        if found != ENUMS["cause"]:
            problems.append(
                f"{label}: cause order differs from tools/suggestion_schema.py: "
                f"{list(found)}")

    check_causes(c_path, "C writer",
                 r"CAUSE_VALUES\[\]\s*=\s*\{(.*?)\}\s*;")
    check_causes(kt_path, "Kotlin writer",
                 r'"cause"\s+to\s+setOf\s*\((.*?)\)')

    # GM_BITS parity.
    if types_path.is_file():
        text = types_path.read_text(encoding="utf-8")
        m = re.search(r"#define\s+HUNMIN_SUGGESTION_GM_BITS\s+(0x[0-9A-Fa-f]+)", text)
        if not m:
            problems.append("C types: no HUNMIN_SUGGESTION_GM_BITS constant")
        elif int(m.group(1), 16) != GM_BITS:
            problems.append("C types: GM_BITS differs from tools/suggestion_schema.py")
    if kt_path.is_file():
        text = kt_path.read_text(encoding="utf-8")
        m = re.search(r"const\s+val\s+GM_BITS\s*=\s*(0x[0-9A-Fa-f]+)", text)
        if not m:
            problems.append("Kotlin writer: no GM_BITS constant")
        elif int(m.group(1), 16) != GM_BITS:
            problems.append("Kotlin writer: GM_BITS differs from tools/suggestion_schema.py")

    # Ring schema/slot constants parity.
    if ring_h_path.is_file():
        text = ring_h_path.read_text(encoding="utf-8")
        vals = {}
        for name in ("SUGGESTION_RING_SCHEMA", "SUGGESTION_RING_HEADER_BYTES",
                     "SUGGESTION_RING_SLOTS", "SUGGESTION_RING_SLOT_BYTES",
                     "SUGGESTION_RING_LEGACY_SCHEMA", "SUGGESTION_RING_LEGACY_SLOTS",
                     "SUGGESTION_RING_LEGACY_FILE_BYTES"):
            m = re.search(rf"#define\s+{name}\s+(0x[0-9A-Fa-f]+|\d+)", text)
            if not m:
                problems.append(f"C ring header: missing {name}")
            else:
                vals[name] = int(m.group(1), 0)
        if vals.get("SUGGESTION_RING_SCHEMA") != RING_SCHEMA:
            problems.append("C ring header: schema differs from tools/suggestion_schema.py")
        if vals.get("SUGGESTION_RING_SLOTS") != RING_SLOTS:
            problems.append("C ring header: slots differs from tools/suggestion_schema.py")
        if vals.get("SUGGESTION_RING_SLOT_BYTES") != RING_SLOT_BYTES:
            problems.append("C ring header: slot bytes differs from tools/suggestion_schema.py")
        if vals.get("SUGGESTION_RING_HEADER_BYTES") != RING_HEADER_BYTES:
            problems.append("C ring header: header bytes differs from tools/suggestion_schema.py")
        if vals.get("SUGGESTION_RING_LEGACY_SLOTS") != RING_LEGACY_SLOTS:
            problems.append("C ring header: legacy slots differs from tools/suggestion_schema.py")
        if vals.get("SUGGESTION_RING_LEGACY_FILE_BYTES") != RING_LEGACY_FILE_BYTES:
            problems.append("C ring header: legacy file bytes differs from tools/suggestion_schema.py")
        if vals.get("SUGGESTION_RING_SCHEMA") == RING_SCHEMA and \
                vals.get("SUGGESTION_RING_SLOTS") == RING_SLOTS and \
                vals.get("SUGGESTION_RING_SLOT_BYTES") == RING_SLOT_BYTES and \
                256 + vals["SUGGESTION_RING_SLOTS"] * vals["SUGGESTION_RING_SLOT_BYTES"] != RING_FILE_BYTES:
            problems.append("C ring header: file bytes differs from tools/suggestion_schema.py")
    if kt_path.is_file():
        text = kt_path.read_text(encoding="utf-8")
        want = {
            "RING_SCHEMA": RING_SCHEMA,
            "HEADER_BYTES": RING_HEADER_BYTES,
            "SLOT_COUNT": RING_SLOTS,
            "SLOT_BYTES": RING_SLOT_BYTES,
            "LEGACY_SCHEMA": RING_LEGACY_SCHEMA,
            "LEGACY_SLOT_COUNT": RING_LEGACY_SLOTS,
            "LEGACY_FILE_BYTES": RING_LEGACY_FILE_BYTES,
        }
        got = {}
        for name, val in want.items():
            m = re.search(rf"const\s+val\s+{name}\s*=\s*(0x[0-9A-Fa-f]+|\d+)", text)
            if not m:
                problems.append(f"Kotlin writer: missing {name}")
            else:
                got[name] = int(m.group(1), 0)
                if got[name] != val:
                    problems.append(f"Kotlin writer: {name} differs from tools/suggestion_schema.py")
        if got.get("SLOT_COUNT") == RING_SLOTS and \
                got.get("SLOT_BYTES") == RING_SLOT_BYTES and \
                got.get("LEGACY_SLOT_COUNT") == RING_LEGACY_SLOTS and \
                "FILE_BYTES" not in got:
            pass
        if got.get("SLOT_COUNT") == RING_SLOTS and got.get("SLOT_BYTES") == RING_SLOT_BYTES:
            want_file = 256 + RING_SLOTS * RING_SLOT_BYTES
            m = re.search(r"const\s+val\s+FILE_BYTES\s*=\s*([^\n]+)", text)
            if not m:
                problems.append("Kotlin writer: missing FILE_BYTES")
            else:
                expr = m.group(1).strip()
                if not re.fullmatch(rf"256\s*\+\s*{RING_SLOTS}\s*\*\s*{RING_SLOT_BYTES}", expr):
                    problems.append(f"Kotlin writer: FILE_BYTES expression {expr!r} differs from {want_file}")
    return problems

if __name__ == "__main__":
    import sys
    probs = writer_problems()
    for p in probs:
        print(p, file=sys.stderr)
    raise SystemExit(1 if probs else 0)
