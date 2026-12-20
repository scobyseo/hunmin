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

# Allowed output fields for the reader's count-only report/meta (§4).
REPORT_KEYS = frozenset((
    "schema", "tool_version", "records", "rounds", "outcomes", "candidates",
    "overflow", "expired", "torn", "dropped_encode", "dropped_corrupt",
    "dropped_old_schema",
    "accepted_share", "accepted_precision", "latency_ms", "dt_ms", "sd_ms",
    "by_version", "by_surface", "by_layout", "by_kind", "by_cause",
    "ambiguous", "mode_switched", "unknown", "not_shown", "pending",
))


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
    """Validate every domain, optional-field and consistency rule of §1."""
    if not isinstance(rec, dict):
        return "record is not an object"
    keys = canonical_order if canonical_order is not None else list(rec.keys())
    if keys != [f for f in FIELD_ORDER if f in rec]:
        return "fields are not in canonical order or an unknown field exists"
    unknown = [k for k in rec if k not in FIELD_ORDER]
    if unknown:
        return f"unknown field `{unknown[0]}`"
    missing = [f for f in FIELD_ORDER if f not in OPTIONAL_FIELDS and f not in rec]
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
    if rec["v"] != 1:
        return "`v` is not schema version 1"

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
    body_parts = []
    for name in FIELD_ORDER:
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
