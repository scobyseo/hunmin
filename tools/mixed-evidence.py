#!/usr/bin/env python3
# SPDX-License-Identifier: LGPL-2.1-or-later
"""Read-only #339 mixed stem+particle evidence reproduction.

Recalculates the committed-data evidence counts without writing staging data:

  * recognize-latin.bin row/atomic/en-US-coincident counts and dms/opencode rows
  * ending-row collision counts per layout (unique forms whose canonical layout
    keystrokes read as an en-US word on us-qwerty)
  * optional tldr aws-dms.md example-line count and sampledms/sample dms hits

No network and no repository writes. Raw external corpora stay external (only
the optional --tldr archive is read transiently). Deterministic JSON output.
"""
from __future__ import annotations

import argparse
import hashlib
import importlib.util
import json
import pathlib
import re
import struct
import sys
import tarfile
import tempfile
import types

ROOT = pathlib.Path(__file__).resolve().parent.parent
LAYOUTS = ("dubeolsik", "sin3-p2", "sin3-p2-basic")


def sha256_bytes(b: bytes) -> str:
    return hashlib.sha256(b).hexdigest()


def load_module(name: str, path: pathlib.Path):
    spec = importlib.util.spec_from_file_location(name, path)
    if spec is None or spec.loader is None:
        raise SystemExit(f"cannot load {path}")
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def parse_latin_rows(path: pathlib.Path):
    b = path.read_bytes()
    if b[:8] != b"HMLAT001":
        raise SystemExit("recognize-latin.bin bad magic")
    ver, n, cap = struct.unpack_from("<III", b, 8)
    if ver not in (1, 2) or n > cap:
        raise SystemExit("recognize-latin.bin bad header")
    off = 20
    rows = {}
    for _ in range(n):
        ln = struct.unpack_from("<H", b, off)[0]; off += 2
        tok = b[off:off + ln].decode("ascii"); off += ln
        cnt = struct.unpack_from("<I", b, off)[0]; off += 4
        cls = b[off]; off += 1
        rows[tok] = (cnt, cls)
    if off != len(b):
        raise SystemExit("recognize-latin.bin trailing bytes")
    return ver, rows


def parse_ko_ends(path: pathlib.Path):
    b = path.read_bytes()
    if b[:8] != b"HMRKO001":
        raise SystemExit("recognize-ko.bin bad magic")
    ver, nforms, nends, cap = struct.unpack_from("<IIII", b, 8)
    if ver != 1 or nforms + nends > cap:
        raise SystemExit("recognize-ko.bin bad header")
    off = 24
    for _ in range(nforms):
        ln = struct.unpack_from("<H", b, off)[0]; off += 2 + ln + 4 + 2
    rows = []
    for _ in range(nends):
        ln = struct.unpack_from("<H", b, off)[0]; off += 2
        txt = b[off:off + ln].decode("utf-8"); off += ln
        cnt = struct.unpack_from("<I", b, off)[0]; off += 4
        allow = b[off]; cond = b[off + 1]; off += 2
        rows.append({"text": txt, "count": cnt, "allow": allow, "cond": cond})
    if off != len(b):
        raise SystemExit("recognize-ko.bin trailing bytes")
    return rows


def load_en_us(path: pathlib.Path):
    arr = json.loads(path.read_text(encoding="utf-8"))
    return set(arr)


def _find_sim(explicit: str | None) -> pathlib.Path | None:
    if explicit:
        p = pathlib.Path(explicit)
        return p if p.is_file() else None
    for rel in ("build/hunmin-sim.exe", "build-mingw/hunmin-sim.exe",
                "build/hunmin-sim", "build-mingw/hunmin-sim"):
        p = ROOT / rel
        if p.is_file():
            return p
    return None


def _static_layout(layout: pathlib.Path) -> bool:
    d = json.loads(layout.read_text(encoding="utf-8"))
    def has_case(v):
        if isinstance(v, dict):
            if "case" in v: return True
            return any(has_case(x) for x in v.values())
        if isinstance(v, list): return any(has_case(x) for x in v)
        return False
    keys = d.get("keys", {})
    return not any(has_case(v) for v in keys.values()) and d.get("engine") != "h3"


def _jkt_keys_to_latin(keys: str) -> str | None:
    # Split hunmin-sim key tokens; Latin reading of the same physical keys on
    # us-qwerty, lowercased (collision evidence counts lowercase en-US words).
    out = []
    i = 0
    while i < len(keys):
        if keys[i] == "\\" and i + 1 < len(keys):
            if keys[i + 1] == "s" and i + 2 < len(keys):
                ch = keys[i + 2]; i += 3
            else:
                ch = keys[i + 1]; i += 2
        else:
            ch = keys[i]; i += 1
        if ch == "?": return None
        if not ch.isascii() or not (ch.isalpha() or ch.isdigit()):
            return None
        out.append(ch.lower())
    return "".join(out)


def ending_form_latin_readings(data: pathlib.Path, layout_id: str,
                               forms, sim: pathlib.Path | None):
    """Return {form: latin_reading or None} using layout data/engine, no writes."""
    layout_path = data / "layouts" / f"{layout_id}.json"
    readings = {}
    if _static_layout(layout_path):
        sys.path.insert(0, str(ROOT / "tools"))
        bcl = load_module("bcl_evidence", ROOT / "tools" / "build-candidate-lexicon.py")
        args = types.SimpleNamespace(data=str(data))
        seqs, rejected, _sha = bcl.derive_static_layout_keys(
            layout_id, {f: 1 for f in forms}, args)
        rejected_set = set(rejected)
        for f in forms:
            toks = seqs.get(f)
            if f in rejected_set or not toks:
                readings[f] = None
                continue
            readings[f] = "".join(chr(t & 0x7F).lower() for t in toks)
        return readings
    if sim is None:
        raise SystemExit(f"sim binary required to derive keys for stateful layout {layout_id}")
    sys.path.insert(0, str(ROOT / "tools"))
    jkt = load_module("jkt_evidence", ROOT / "tools" / "jamo-keytable.py")
    setattr(jkt, "DATA", data)
    jkt.set_sim(sim)
    targets = set()
    for f in forms:
        targets |= jkt.text_jamo_targets(f)
    table, _nf = jkt.build_table(layout_id, targets)
    for f in forms:
        keys = jkt.type_text(f, table)
        readings[f] = _jkt_keys_to_latin(keys) if "?" not in keys else None
    return readings


def collision_counts(data: pathlib.Path, ends, en_words, sim):
    forms_by_class = {
        "particle": {r["text"] for r in ends if r["allow"] == 1},
        "all": {r["text"] for r in ends if r["allow"] in (1, 6, 9)},
    }
    all_forms = sorted(forms_by_class["all"])
    out = {}
    for layout in LAYOUTS:
        if not (data / "layouts" / f"{layout}.json").is_file():
            continue
        readings = ending_form_latin_readings(data, layout, all_forms, sim)
        hit = {f for f, r in readings.items() if r is not None and r in en_words}
        out[layout] = {
            "particle_unique_forms": len(hit & forms_by_class["particle"]),
            "all_allow_1_6_9_unique_forms": len(hit & forms_by_class["all"]),
            "examples": sorted((hit & forms_by_class["particle"]))[:12],
        }
    return out


def tldr_evidence(path: pathlib.Path):
    aws_examples = 0
    hits_sampledms = 0
    hits_sample_dms = 0
    common_pages = 0
    english_pages = 0
    pat_sampledms = re.compile(r"\bsampledms\b", re.I)
    pat_sample_dms = re.compile(r"\bsample\s+dms\b", re.I)
    with tarfile.open(path, "r:gz") as tf:
        for m in tf:
            if not m.isfile() or not m.name.endswith(".md") or "/pages/" not in m.name:
                continue
            if "/pages.ko/" in m.name:
                continue
            english_pages += 1
            common = "/pages/common/" in m.name
            if common:
                common_pages += 1
            f = tf.extractfile(m)
            if f is None:
                continue
            text = f.read().decode("utf-8", "replace")
            hits_sampledms += len(pat_sampledms.findall(text))
            hits_sample_dms += len(pat_sample_dms.findall(text))
            if m.name.endswith("/pages/common/aws-dms.md"):
                lines = text.splitlines()
                for line in lines[1:]:
                    st = line.strip()
                    if not st or st[0] in ("-", ">", "#"):
                        continue
                    aws_examples += 1
    return {
        "aws_dms_example_lines": aws_examples,
        "sampledms_hits": hits_sampledms,
        "sample_dms_hits": hits_sample_dms,
        "common_english_pages": common_pages,
        "english_pages": english_pages,
    }


def selfcheck(data: pathlib.Path, sim):
    # Synthetic fixture/selftest for parsers and key-string derivation.
    with tempfile.TemporaryDirectory(prefix="hunmin-mixed-evidence-") as td:
        root = pathlib.Path(td)
        latin = root / "recognize-latin.bin"
        rows = [("open", 5, 1), ("dms", 8, 5), ("opencode", 3, 7)]
        blob = bytearray(b"HMLAT001") + struct.pack("<III", 2, len(rows), 100)
        for tok, cnt, cls in rows:
            b = tok.encode("ascii")
            blob += struct.pack("<H", len(b)) + b + struct.pack("<I", cnt) + bytes([cls])
        latin.write_bytes(bytes(blob))
        ver, parsed = parse_latin_rows(latin)
        assert ver == 2 and parsed["dms"] == (8, 5) and len(parsed) == 3
        ko = root / "recognize-ko.bin"
        erows = [("은", 10, 1, 0)]
        blob = bytearray(b"HMRKO001") + struct.pack("<IIII", 1, 0, len(erows), 100)
        for text, cnt, allow, cond in erows:
            b = text.encode("utf-8")
            blob += struct.pack("<H", len(b)) + b + struct.pack("<I", cnt) + bytes([allow, cond])
        ko.write_bytes(bytes(blob))
        assert parse_ko_ends(ko)[0]["text"] == "은"
        # Synthetic dubeolsik-derived static layout keystrokes pinned here.
        # derive_static_layout_keys needs a complete layout corpus; use the
        # committed static layout to test the token->Latin normalization.
        assert _jkt_keys_to_latin("dks") == "dks"
        assert _jkt_keys_to_latin("\\s1") == "1"
        # Optional tldr parser on a synthetic archive.
        tarpath = root / "tldr.tgz"
        md = "# aws dms\n\n> desc\n\n- Run:\n\n`aws dms create`\n`aws dms delete`\n"
        with tarfile.open(tarpath, "w:gz") as tf:
            info = tarfile.TarInfo("tldr-main/pages/common/aws-dms.md")
            b = md.encode()
            info.size = len(b)
            import io
            tf.addfile(info, io.BytesIO(b))
            info2 = tarfile.TarInfo("tldr-main/pages/common/other.md")
            b2 = b"sampledms sample dms\n"
            info2.size = len(b2)
            tf.addfile(info2, io.BytesIO(b2))
        te = tldr_evidence(tarpath)
        assert te["aws_dms_example_lines"] == 2, te
        assert te["sampledms_hits"] == 1 and te["sample_dms_hits"] == 1, te
    return {"selfcheck": "ok"}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--data", default=str(ROOT / "libhunmin" / "data"))
    ap.add_argument("--tldr", default=None)
    ap.add_argument("--sim", default=None)
    ap.add_argument("--selfcheck", action="store_true")
    ap.add_argument("--json", action="store_true")
    args = ap.parse_args()
    data = pathlib.Path(args.data)
    sim = _find_sim(args.sim)
    if args.selfcheck:
        print(json.dumps(selfcheck(data, sim)))
        return 0
    cand = data / "candidate"
    en_path = data / "modes" / "en-US.json"
    if not en_path.is_file():
        en_path = ROOT / "libhunmin" / "data" / "modes" / "en-US.json"
    en_words = load_en_us(en_path)
    ver, rows = parse_latin_rows(cand / "recognize-latin.bin")
    atomic = sum(1 for _c, cls in rows.values() if cls & 4)
    en_coincident = sum(1 for tok in rows if tok in en_words)
    atomic_in_en = sum(1 for tok, (_c, cls) in rows.items()
                       if (cls & 4) and tok in en_words)
    ends = parse_ko_ends(cand / "recognize-ko.bin")
    out = {
        "script": "tools/mixed-evidence.py",
        "script_sha256": sha256_bytes(pathlib.Path(__file__).read_bytes()),
        "data": str(data).replace("\\", "/"),
        "recognize_latin_version": ver,
        "latin_entries": len(rows),
        "latin_atomic_entries": atomic,
        "latin_en_coincident": en_coincident,
        "latin_atomic_in_en_us": atomic_in_en,
        "en_us_sha256": sha256_bytes(en_path.read_bytes()),
        "dms": {"count": rows["dms"][0], "classes": rows["dms"][1],
                "atomic": bool(rows["dms"][1] & 4), "in_en_us": "dms" in en_words},
        "opencode": {"count": rows["opencode"][0], "classes": rows["opencode"][1],
                     "atomic": bool(rows["opencode"][1] & 4),
                     "in_en_us": "opencode" in en_words},
        "collisions": collision_counts(data, ends, en_words, sim),
        "ending_rows": {
            "total": len(ends),
            "particle_allow_1": sum(1 for r in ends if r["allow"] == 1),
            "verbal_allow_6": sum(1 for r in ends if r["allow"] == 6),
            "suffix_allow_9": sum(1 for r in ends if r["allow"] == 9),
        },
    }
    if args.tldr:
        out["tldr"] = tldr_evidence(pathlib.Path(args.tldr))
    text = json.dumps(out, ensure_ascii=False, indent=1, sort_keys=True)
    reconf = getattr(sys.stdout, "reconfigure", None)
    if reconf is not None:
        reconf(encoding="utf-8", errors="replace")
    print(text)
    return 0


if __name__ == "__main__":
    sys.exit(main())
