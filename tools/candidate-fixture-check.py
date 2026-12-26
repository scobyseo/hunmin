#!/usr/bin/env python3
# SPDX-License-Identifier: LGPL-2.1-or-later
"""Selfcheck for the synthetic FE24 candidate fixture (#456).

Verifies the committed fixture is self-consistent, and if a derived candidate
artifact exists under libhunmin/data/candidate/ validates its attribution,
provenance, meta.json and licence-redistributable rules (the AI Hub part of
B11 is resolved by the maintainer ruling of 2026-12-21,
docs/DESIGN-CANDIDATE-MODEL.md §4.1: derived data distributable with source
attribution, raw originals not). Also checks the canonical token
byte/spelling goldens against the fixture key indexes, runs doctor.py on the
fixture and the evaluation tool's --selfcheck.
"""
import argparse
import ctypes
import hashlib
import importlib.util
import json
import pathlib
import struct
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
FIX = ROOT / "libhunmin" / "tests" / "fixtures" / "candidate"
DATA_CANDIDATE = ROOT / "libhunmin" / "data" / "candidate"
US_BASE = "`1234567890-=[]\\;',./"
US_SHIFT = "~!@#$%^&*()_+{}|:\"<>?"
SHIFT_TO_BASE = {s: b for b, s in zip(US_BASE, US_SHIFT)}


def check_committed_candidate():
    """Validate a committed libhunmin/data/candidate artifact when present.

    The committed artifact is present in this tree; absent data remains a normal
    fail-closed state for out-of-tree/test data roots. Present data must carry
    FE14 attribution/terms, valid provenance, redistributability true, and only
    derived artifact files (no raw corpora/sentences/personal text).
    """
    if not DATA_CANDIDATE.exists():
        return "absent"
    assert DATA_CANDIDATE.is_dir(), \
        "libhunmin/data/candidate exists but is not a directory"
    lic = DATA_CANDIDATE / "LICENSE.md"
    meta_p = DATA_CANDIDATE / "meta.json"
    assert lic.is_file(), \
        "committed candidate data requires LICENSE.md (FE14 attribution/terms)"
    assert meta_p.is_file(), \
        "committed candidate data requires meta.json (FE14 provenance)"
    lic_text = lic.read_text(encoding="utf-8")
    assert lic_text.strip(), "candidate LICENSE.md is empty"
    assert "## Source" in lic_text, \
        "candidate LICENSE.md must record source attribution (## Source)"
    assert "## Terms" in lic_text, \
        "candidate LICENSE.md must record licence/attribution terms (## Terms)"
    assert "attribution" in lic_text.lower(), \
        "candidate LICENSE.md must record attribution terms"
    meta = json.loads(meta_p.read_text(encoding="utf-8"))
    assert isinstance(meta, dict), "candidate meta.json must be an object"
    for key in ("what", "generator", "source", "method", "counts", "licence",
                "does_not_represent"):
        assert key in meta, f"candidate meta.json missing {key!r}"
    src = meta.get("source")
    assert isinstance(src, dict), "candidate source must be an object"
    assert src.get("public_data_only") is True, \
        "candidate source.public_data_only must be true"
    assert src.get("personal_text_read") is False, \
        "candidate source.personal_text_read must be false"
    inputs = src.get("inputs")
    assert isinstance(inputs, list) and inputs, \
        "candidate source.inputs must record attribution/provenance for every source"
    for i, inp in enumerate(inputs):
        assert isinstance(inp, dict), f"candidate source.inputs[{i}] must be an object"
        loc = inp.get("path") or inp.get("url") or inp.get("source")
        assert isinstance(loc, str) and loc.strip(), \
            f"candidate source.inputs[{i}] needs a path/url/source attribution"
        sha = inp.get("sha256")
        assert isinstance(sha, str) and len(sha) == 64 and all(
            c in "0123456789abcdef" for c in sha), \
            f"candidate source.inputs[{i}] needs a 64-hex sha256"
    lic_obj = meta.get("licence")
    assert isinstance(lic_obj, dict), "candidate licence must be an object"
    assert lic_obj.get("redistributable") is True, \
        "candidate licence.redistributable must be true (only derived data may be redistributed)"
    terms = lic_obj.get("terms")
    assert isinstance(terms, str) and terms.strip(), \
        "candidate licence.terms must record attribution and terms"
    gate = lic_obj.get("gate")
    assert isinstance(gate, str) and gate.strip(), \
        "candidate licence.gate must record the ruling/terms"
    assert "must not be committed" not in gate.lower(), \
        "candidate licence.gate still describes the obsolete no-commit block"
    exclusions = src.get("exclusions")
    assert isinstance(exclusions, list) and exclusions, \
        "candidate source.exclusions must name excluded sources"
    excl_text = " ".join(str(x) for x in exclusions).lower()
    for token in ("ai hub 119", "man-pages", "stack exchange", "kldp",
                  "package metadata", "openjdk", "wikimedia edit histories"):
        assert token in excl_text, f"source.exclusions missing {token!r}"
    note_text = str(src.get("source_note", "")).lower()
    for token in ("man-pages", "stack exchange", "openjdk"):
        assert token in note_text, f"source_note missing excluded source {token!r}"
    rec_files = meta.get("method", {}).get("recognition", {}).get("files", {})
    committed_mv = meta.get("model_version")
    assert committed_mv in ("candidate/2", "candidate/3"), \
        f"committed model_version must be candidate/2 or candidate/3, got {committed_mv!r}"
    target_shape = committed_mv == "candidate/3"
    for name, schema in (("recognize-rules.json", "hunmin.candidate-recognize-rules/1"),
                         ("recognize-latin.bin", "HMLAT001"),
                         ("recognize-ko.bin", "HMRKO001"),
                         ("derived-ko.bin", "HMRDK001")):
        info = rec_files.get(name)
        want_ver = 2 if (name == "recognize-latin.bin" and target_shape) else 1
        assert isinstance(info, dict) and info.get("schema") == schema and info.get("version") == want_ver, \
            f"method.recognition.files missing schema/version for {name}"
        assert info.get("model_version") == meta.get("model_version"), \
            f"method.recognition.files model_version mismatch for {name}"
    # #339 mixed stem+particle fields: rules, ranking weights, model_version
    # equality and deterministic method hashes/counts.
    rules = json.loads((DATA_CANDIDATE / "recognize-rules.json").read_text(encoding="utf-8"))
    mixed = rules.get("mixed")
    assert isinstance(mixed, dict), "committed recognize-rules.json missing mixed group"
    for key in ("particle_attachment_classes", "stem_sources", "min_stem_len",
                "max_splits", "max_suffix_keys", "max_candidates"):
        assert key in mixed, f"committed recognize-rules.json mixed missing {key}"
    if target_shape:
        for key in ("min_typed_keys", "deferred_max_splits_per_call"):
            assert key in mixed, f"committed recognize-rules.json mixed missing {key}"
        assert "suppress_when_whole_recognized" not in mixed, \
            "committed candidate/3 recognize-rules.json must omit suppress_when_whole_recognized"
    rk_bytes = (DATA_CANDIDATE / "ranking.json").read_bytes()
    rk = json.loads(rk_bytes.decode("utf-8"))
    assert rk.get("model_version") == meta.get("model_version"), \
        "committed ranking.json model_version does not match meta.model_version"
    for i, prof in enumerate(rk.get("profiles", [])):
        for key in ("mixed_weight", "mixed_bias"):
            v = prof.get(key)
            assert isinstance(v, (int, float)) and not isinstance(v, bool), \
                f"committed ranking profile[{i}] missing numeric {key}"
        if "mixed_display_min_score" in prof:
            v = prof.get("mixed_display_min_score")
            assert isinstance(v, (int, float)) and not isinstance(v, bool) and v == v and abs(v) != float("inf"), \
                f"committed ranking profile[{i}] invalid mixed_display_min_score"
    for ep in sorted(DATA_CANDIDATE.glob("error-*.json")):
        ed = json.loads(ep.read_text(encoding="utf-8"))
        assert ed.get("identity", {}).get("model_version") == meta.get("model_version"), \
            f"committed {ep.name} identity.model_version mismatch"
    rec_counts = meta.get("counts", {}).get("recognition", {})
    assert isinstance(rec_counts, dict), "committed meta counts.recognition missing"
    for key in ("ko_particles", "ko_verbal_endings", "ko_suffixes", "ko_endings"):
        assert isinstance(rec_counts.get(key), int) and not isinstance(rec_counts.get(key), bool), \
            f"committed meta counts.recognition missing int {key}"
    # classification contract on recognize-ko.bin ending rows
    kb = (DATA_CANDIDATE / "recognize-ko.bin").read_bytes()
    assert kb[:8] == b"HMRKO001"
    nforms, nend, _cap = struct.unpack_from("<III", kb, 12)
    off = 24
    for _ in range(nforms):
        ln = struct.unpack_from("<H", kb, off)[0]; off += 2 + ln + 4 + 2
    n1 = n6 = n9 = 0
    for _ in range(nend):
        ln = struct.unpack_from("<H", kb, off)[0]; off += 2 + ln
        cnt = struct.unpack_from("<I", kb, off)[0]; off += 4
        allow = kb[off]; cond = kb[off + 1]; off += 2
        assert cnt > 0 and cond < 5 and allow in (1, 6, 9), \
            f"committed recognize-ko.bin ending allow {allow} outside {{1,6,9}}"
        n1 += allow == 1; n6 += allow == 6; n9 += allow == 9
    assert (n1, n6, n9) == (rec_counts["ko_particles"],
                            rec_counts["ko_verbal_endings"],
                            rec_counts["ko_suffixes"]), \
        "committed recognize-ko.bin classification counts do not match meta"
    assert rec_counts["ko_endings"] == nend == n1 + n6 + n9, \
        "committed ko_endings does not match recognize-ko.bin"
    if target_shape:
        # v2 recognize-latin: header version 2, atomic marker and counts.
        lb = (DATA_CANDIDATE / "recognize-latin.bin").read_bytes()
        assert lb[:8] == b"HMLAT001"
        lver, ln, lcap = struct.unpack_from("<III", lb, 8)
        assert lver == 2, f"committed recognize-latin.bin version {lver} != 2"
        off = 20
        atomic = 0
        en_words = set(json.loads(
            (ROOT / "libhunmin" / "data" / "modes" / "en-US.json").read_text(encoding="utf-8")))
        for i in range(ln):
            llen = struct.unpack_from("<H", lb, off)[0]; off += 2
            tok = lb[off:off + llen].decode("ascii"); off += llen
            cnt = struct.unpack_from("<I", lb, off)[0]; off += 4
            cls = lb[off]; off += 1
            assert cnt > 0 and (cls & 3) and not (cls & ~7), f"latin row {i} invalid"
            if cls & 4:
                atomic += 1
                assert tok not in en_words, f"atomic token {tok!r} present in en-US"
        assert off == len(lb)
        assert rec_counts.get("latin_entries") == ln, "committed latin_entries mismatch"
        assert rec_counts.get("latin_atomic_entries") == atomic, "committed latin_atomic_entries mismatch"
        inputs = meta.get("source", {}).get("inputs", [])
        en_in = [x for x in inputs if isinstance(x, dict) and x.get("source") == "hunmin-en-us"]
        assert len(en_in) == 1, "committed meta source.inputs missing hunmin-en-us"
        assert en_in[0].get("sha256") == hashlib.sha256(
            (ROOT / "libhunmin" / "data" / "modes" / "en-US.json").read_bytes()).hexdigest(), \
            "committed hunmin-en-us provenance sha256 mismatch"
        assert en_in[0].get("role") == (
            "English dictionary membership for the atomic marker: command/code "
            "tokens absent from en-US are marked atomic; en-US-coincident tokens "
            "stay combinable")
        assert en_in[0].get("format") == (
            "sorted JSON string array (lowercase ASCII English dictionary; hunmin-en-us)")
    mr = meta.get("method", {}).get("recognition", {}).get("mixed")
    want_mr_keys = ({"rules", "particle_rows", "key_mapping", "atomic_rows",
                     "rules_sha256", "ranking_sha256"} if target_shape else
                    {"rules", "particle_rows", "key_mapping", "rules_sha256", "ranking_sha256"})
    assert isinstance(mr, dict) and set(mr.keys()) == want_mr_keys, \
        "committed meta method.recognition.mixed missing/invalid fields"
    want_consts = {
        "rules": ("recognize-rules.json mixed group; kfreq-particles particle rows allow=nominal (1); "
                  "subset class match; exact NFC form; condition not evaluated on Latin stem" +
                  ("; ranked competition with whole interpretations; deferred off key path; "
                   "min_typed_keys gate" if target_shape else "")),
        "particle_rows": "recognize-ko.bin ending/particle rows from kfreq-particles (allow=1)",
        "key_mapping": "runtime replay through active layouts; no stored particle key map",
    }
    if target_shape:
        want_consts["atomic_rows"] = (
            "recognize-latin.bin version 2 class bit 0x04 atomic/non-combinable; "
            "command/code tokens absent from modes/en-US.json; excludes "
            "compound-decomposition parts only")
    for key, want in want_consts.items():
        assert mr.get(key) == want, f"committed method.recognition.mixed.{key} mismatch"
    assert mr["rules_sha256"] == hashlib.sha256(
        (DATA_CANDIDATE / "recognize-rules.json").read_bytes()).hexdigest(), \
        "committed method.recognition.mixed.rules_sha256 mismatch"
    assert mr["ranking_sha256"] == hashlib.sha256(rk_bytes).hexdigest(), \
        "committed method.recognition.mixed.ranking_sha256 mismatch"
    allowed_exact = {"LICENSE.md", "meta.json", "lexicon.bin", "ranking.json",
                     "derived-ko.bin", "recognize-rules.json",
                     "recognize-latin.bin", "recognize-ko.bin"}
    for p in sorted(DATA_CANDIDATE.rglob("*")):
        if not p.is_file():
            continue
        rel = p.relative_to(DATA_CANDIDATE).as_posix()
        ok = rel in allowed_exact or (
            p.parent == DATA_CANDIDATE and (
                (p.name.startswith("keys-") and p.suffix == ".bin") or
                (p.name.startswith("error-") and p.suffix == ".json")))
        assert ok, \
            f"committed candidate directory contains non-derived/unexpected file {rel}"
    # The committed artifact serves the FE24 layout pairs, including the
    # maintainer's daily TSF layout sin3-p2 (physical) and Android's onscreen
    # dubeolsik. Each served pair needs its key index, error model and both
    # ranking profiles.
    rk = json.loads((DATA_CANDIDATE / "ranking.json").read_text(encoding="utf-8"))
    profs = {(p.get("surface"), p.get("layout"), p.get("kind"))
             for p in rk.get("profiles", [])}
    for surface, layout in (("physical", "sin3-p2"),
                            ("physical", "sin3-p2-basic"),
                            ("onscreen", "dubeolsik")):
        assert (DATA_CANDIDATE / f"keys-{layout}.bin").is_file(), \
            f"committed candidate data is missing keys-{layout}.bin"
        assert (DATA_CANDIDATE / f"error-{surface}-{layout}.json").is_file(), \
            f"committed candidate data is missing error-{surface}-{layout}.json"
        for kind in ("completion", "correction"):
            assert (surface, layout, kind) in profs, \
                f"committed ranking.json lacks ({surface}, {layout}, {kind})"
    return "present"


def layout_keys(layout_id):
    d = json.loads((ROOT / "libhunmin" / "data" / "layouts" / f"{layout_id}.json").read_text(encoding="utf-8"))
    return set(k for k in d["keys"] if len(k) == 1)


def canon_token(s, keys):
    shift = s.endswith(".shift")
    b = s[:-6] if shift else s
    if len(b) != 1:
        raise ValueError(s)
    ch = b
    if "A" <= ch <= "Z":
        shift = True; ch = ch.lower()
    elif ch in SHIFT_TO_BASE:
        shift = True; ch = SHIFT_TO_BASE[ch]
    if ch not in keys:
        raise ValueError(f"base {ch!r} not in layout")
    return ord(ch) | (0x80 if shift else 0)


def read_keys(path):
    b = path.read_bytes()
    assert b[:8] in (b"HMKEY001", b"HMKEY002")
    v2 = b[:8] == b"HMKEY002"
    off = 8
    off += 4
    lidlen = struct.unpack_from("<I", b, off)[0]; off += 4
    lid = b[off:off + lidlen].decode(); off += lidlen
    if v2:
        n, nbase, spk, ptm = struct.unpack_from("<IIII", b, off); off += 16
    else:
        n, spk, ptm = struct.unpack_from("<III", b, off); off += 12
    entries = []
    for _ in range(n):
        kl = b[off]; off += 1
        key = b[off:off + kl]; off += kl
        wid = struct.unpack_from("<I", b, off)[0]; off += 4
        entries.append((key, wid))
    return lid, entries


def check_core_tool_parity(lib_path, data_root, layout_data):
    """Compare the core's live candidate top-3 with the eval tool on fixture
    typo queries (deterministic, no prior-word context)."""
    spec = importlib.util.spec_from_file_location("candidate_eval", ROOT / "tools" / "candidate-eval.py")
    assert spec is not None and spec.loader is not None
    ev = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(ev)
    L = ctypes.CDLL(str(lib_path))
    c_void, c_char_p = ctypes.c_void_p, ctypes.c_char_p
    L.hunmin_ctx_new.argtypes = [ctypes.POINTER(c_char_p), ctypes.c_int]
    L.hunmin_ctx_new.restype = c_void
    L.hunmin_ctx_free.argtypes = [c_void]
    L.hunmin_buffered_preedit_new.argtypes = [c_void, c_char_p, c_char_p, ctypes.c_int]
    L.hunmin_buffered_preedit_new.restype = c_void
    L.hunmin_buffered_preedit_free.argtypes = [c_void]
    L.hunmin_buffered_preedit_set_option.argtypes = [c_void, c_char_p, ctypes.c_int]
    L.hunmin_buffered_preedit_set_option.restype = ctypes.c_bool
    L.hunmin_buffered_preedit_process_key.argtypes = [c_void, ctypes.c_uint32, ctypes.c_uint32, c_void]
    L.hunmin_buffered_preedit_process_key.restype = ctypes.c_int
    L.hunmin_buffered_preedit_candidate_refresh.argtypes = [c_void]
    L.hunmin_buffered_preedit_candidate_refresh.restype = ctypes.c_int
    L.hunmin_buffered_preedit_candidate_text.argtypes = [c_void, ctypes.c_int]
    L.hunmin_buffered_preedit_candidate_text.restype = c_char_p
    L.hunmin_text_precompose.argtypes = [c_char_p, c_char_p, ctypes.c_size_t]
    L.hunmin_text_precompose.restype = ctypes.c_int

    def pre(b):
        out = ctypes.create_string_buffer(len(b) * 4 + 16)
        L.hunmin_text_precompose(b, out, len(out))
        return out.value.decode("utf-8")

    # Fixture first: libhunmin/data may also carry a committed candidate
    # artifact, which would otherwise shadow the synthetic fixture this parity
    # check compares against.
    dirs = (c_char_p * 2)(str(data_root.parent).encode(), str(ROOT / "libhunmin" / "data").encode())
    ctx = L.hunmin_ctx_new(dirs, 2)
    assert ctx, "core context failed to load"
    model = ev.Model(pathlib.Path(data_root), "dubeolsik", pathlib.Path(layout_data))
    records = [json.loads(l) for l in (FIX / "heldout.jsonl").read_text(encoding="utf-8").splitlines() if l.strip()]
    checked = 0
    try:
        for rec in records:
            if "typed_canonical" not in rec:
                continue
            layer = L.hunmin_buffered_preedit_new(ctx, b"dubeolsik", None, 0)
            assert layer
            L.hunmin_buffered_preedit_set_option(layer, b"candidate_surface", 1)
            for tok in rec["typed_canonical"]:
                base = tok[:-6] if tok.endswith(".shift") else tok
                shift = 1 if tok.endswith(".shift") else 0
                L.hunmin_buffered_preedit_process_key(layer, ord(base), shift, None)
            n = L.hunmin_buffered_preedit_candidate_refresh(layer)
            core = [pre(L.hunmin_buffered_preedit_candidate_text(layer, i)) for i in range(min(3, n))]
            tool = ev.evaluate(model, [rec], "live", "live", "live", pathlib.Path(layout_data),
                               None, True, False, 0, None)
            tool_top = [q["top3"] for q in tool["queries"]][0]
            assert core == tool_top, (rec["word"], rec["class"], core, tool_top)
            checked += 1
            L.hunmin_buffered_preedit_free(layer)
    finally:
        L.hunmin_ctx_free(ctx)
    return checked


MIXED_META_CONSTANTS = {
    "rules": "recognize-rules.json mixed group; kfreq-particles particle rows allow=nominal (1); subset class match; exact NFC form; condition not evaluated on Latin stem",
    "particle_rows": "recognize-ko.bin ending/particle rows from kfreq-particles (allow=1)",
    "key_mapping": "runtime replay through active layouts; no stored particle key map",
}


def _write_ko_ends(path, rows):
    rows = sorted(rows, key=lambda r: (r[0], r[2], r[3]))
    blob = bytearray(b"HMRKO001")
    blob += struct.pack("<IIII", 1, 0, len(rows), 500000)
    for text, count, allow, cond in rows:
        b = text.encode("utf-8")
        blob += struct.pack("<H", len(b)) + b
        blob += struct.pack("<I", int(count))
        blob += bytes([int(allow), int(cond)])
    path.write_bytes(bytes(blob))


def _stage_mixed_root(root, rows, classes=None):
    """Stage a synthetic fixture root carrying a valid #339 mixed object."""
    import shutil
    shutil.copytree(FIX / "candidate", root / "candidate")
    cand = root / "candidate"
    _write_ko_ends(cand / "recognize-ko.bin", rows)
    meta = json.loads((cand / "meta.json").read_text(encoding="utf-8"))
    meta["model_version"] = "fixture/2"
    for key, info in meta.get("method", {}).get("recognition", {}).get("files", {}).items():
        if isinstance(info, dict):
            info["model_version"] = "fixture/2"
    for ep in sorted(cand.glob("error-*.json")):
        ed = json.loads(ep.read_text(encoding="utf-8"))
        ed.setdefault("identity", {})["model_version"] = "fixture/2"
        ep.write_text(json.dumps(ed, ensure_ascii=False, indent=1) + "\n",
                      encoding="utf-8", newline="\n")
    rc = meta["counts"]["recognition"]
    rc["ko_forms"] = 0
    rc["ko_endings"] = len(rows)
    rc["ko_particles"] = sum(1 for _t, _c, a, _d in rows if a == 1)
    rc["ko_verbal_endings"] = sum(1 for _t, _c, a, _d in rows if a == 6)
    rc["ko_suffixes"] = sum(1 for _t, _c, a, _d in rows if a == 9)
    rules = json.loads((cand / "recognize-rules.json").read_text(encoding="utf-8"))
    rules["mixed"] = {
        "particle_attachment_classes": list(classes or ["nominal"]),
        "stem_sources": ["dictionary", "command", "compound", "user"],
        "min_stem_len": 2,
        "max_splits": 8,
        "max_suffix_keys": 12,
        "max_candidates": 2,
        "suppress_when_whole_recognized": True,
    }
    (cand / "recognize-rules.json").write_text(
        json.dumps(rules, ensure_ascii=False, indent=1) + "\n",
        encoding="utf-8", newline="\n")
    rk = json.loads((cand / "ranking.json").read_text(encoding="utf-8"))
    rk["model_version"] = "fixture/2"
    for prof in rk["profiles"]:
        prof["mixed_weight"] = 0.0
        prof["mixed_bias"] = 0.0
    (cand / "ranking.json").write_text(
        json.dumps(rk, ensure_ascii=False, indent=1) + "\n",
        encoding="utf-8", newline="\n")
    method_mixed = dict(MIXED_META_CONSTANTS)
    method_mixed["rules_sha256"] = hashlib.sha256(
        (cand / "recognize-rules.json").read_bytes()).hexdigest()
    method_mixed["ranking_sha256"] = hashlib.sha256(
        (cand / "ranking.json").read_bytes()).hexdigest()
    meta["method"]["recognition"]["mixed"] = method_mixed
    (cand / "meta.json").write_text(
        json.dumps(meta, ensure_ascii=False, indent=1) + "\n",
        encoding="utf-8", newline="\n")
    return cand


ENGLISH_DICT_SOURCE = "hunmin-en-us"
ENGLISH_DICT_FORMAT = "sorted JSON string array (lowercase ASCII English dictionary; hunmin-en-us)"
ENGLISH_DICT_ROLE = ("English dictionary membership for the atomic marker: command/code "
                     "tokens absent from en-US are marked atomic; en-US-coincident tokens "
                     "stay combinable")
ENGLISH_DICT_ATTRIBUTION = ("libhunmin/data/modes/LICENSE.md and meta.json "
                            "(SCOWL/BSD terms; no new source or licence)")
MIXED_META_TARGET_CONSTANTS = {
    "rules": "recognize-rules.json mixed group; kfreq-particles particle rows allow=nominal (1); subset class match; exact NFC form; condition not evaluated on Latin stem; ranked competition with whole interpretations; deferred off key path; min_typed_keys gate",
    "particle_rows": "recognize-ko.bin ending/particle rows from kfreq-particles (allow=1)",
    "key_mapping": "runtime replay through active layouts; no stored particle key map",
    "atomic_rows": "recognize-latin.bin version 2 class bit 0x04 atomic/non-combinable; command/code tokens absent from modes/en-US.json; excludes compound-decomposition parts only",
}


def _write_latin_v2(path, rows):
    rows = sorted(rows, key=lambda r: r[0])
    blob = bytearray(b"HMLAT001")
    blob += struct.pack("<III", 2, len(rows), 500000)
    for text, count, classes in rows:
        b = text.encode("ascii")
        blob += struct.pack("<H", len(b)) + b
        blob += struct.pack("<I", int(count))
        blob += bytes([int(classes) & 0xFF])
    path.write_bytes(bytes(blob))


def _stage_new_mixed_root(root, rows, latin_rows=None, classes=None):
    """Stage a synthetic fixture/3 (candidate/3-shape) root."""
    import shutil
    shutil.copytree(FIX / "candidate", root / "candidate")
    cand = root / "candidate"
    _write_ko_ends(cand / "recognize-ko.bin", rows)
    if latin_rows is None:
        latin_rows = [("open", 5, 1), ("sample", 10, 1),
                      ("dms", 8, 5), ("opencode", 3, 7)]
    _write_latin_v2(cand / "recognize-latin.bin", latin_rows)
    meta = json.loads((cand / "meta.json").read_text(encoding="utf-8"))
    meta["model_version"] = "fixture/3"
    for info in meta.get("method", {}).get("recognition", {}).get("files", {}).values():
        if isinstance(info, dict):
            info["model_version"] = "fixture/3"
    meta["method"]["recognition"]["files"]["recognize-latin.bin"]["version"] = 2
    for ep in sorted(cand.glob("error-*.json")):
        ed = json.loads(ep.read_text(encoding="utf-8"))
        ed.setdefault("identity", {})["model_version"] = "fixture/3"
        ep.write_text(json.dumps(ed, ensure_ascii=False, indent=1) + "\n",
                      encoding="utf-8", newline="\n")
    rc = meta["counts"]["recognition"]
    rc["ko_forms"] = 0
    rc["ko_endings"] = len(rows)
    rc["ko_particles"] = sum(1 for _t, _c, a, _d in rows if a == 1)
    rc["ko_verbal_endings"] = sum(1 for _t, _c, a, _d in rows if a == 6)
    rc["ko_suffixes"] = sum(1 for _t, _c, a, _d in rows if a == 9)
    rc["latin_entries"] = len(latin_rows)
    rc["latin_atomic_entries"] = sum(1 for _t, _c, cls in latin_rows if cls & 4)
    en_path = ROOT / "libhunmin" / "data" / "modes" / "en-US.json"
    meta["source"]["inputs"] = [x for x in meta["source"].get("inputs", [])
                                if not (isinstance(x, dict) and x.get("source") == ENGLISH_DICT_SOURCE)]
    meta["source"]["inputs"].append({
        "source": ENGLISH_DICT_SOURCE,
        "sha256": hashlib.sha256(en_path.read_bytes()).hexdigest(),
        "format": ENGLISH_DICT_FORMAT,
        "role": ENGLISH_DICT_ROLE,
        "attribution": ENGLISH_DICT_ATTRIBUTION,
    })
    rules = json.loads((cand / "recognize-rules.json").read_text(encoding="utf-8"))
    rules["mixed"] = {
        "particle_attachment_classes": list(classes or ["nominal"]),
        "stem_sources": ["dictionary", "command", "compound", "user"],
        "min_stem_len": 2,
        "max_splits": 8,
        "max_suffix_keys": 12,
        "max_candidates": 2,
        "min_typed_keys": 3,
        "deferred_max_splits_per_call": 4,
    }
    (cand / "recognize-rules.json").write_text(
        json.dumps(rules, ensure_ascii=False, indent=1) + "\n",
        encoding="utf-8", newline="\n")
    rk = json.loads((cand / "ranking.json").read_text(encoding="utf-8"))
    rk["model_version"] = "fixture/3"
    for prof in rk["profiles"]:
        prof["mixed_weight"] = 0.0
        prof["mixed_bias"] = 0.0
    (cand / "ranking.json").write_text(
        json.dumps(rk, ensure_ascii=False, indent=1) + "\n",
        encoding="utf-8", newline="\n")
    method_mixed = dict(MIXED_META_TARGET_CONSTANTS)
    method_mixed["rules_sha256"] = hashlib.sha256(
        (cand / "recognize-rules.json").read_bytes()).hexdigest()
    method_mixed["ranking_sha256"] = hashlib.sha256(
        (cand / "ranking.json").read_bytes()).hexdigest()
    meta["method"]["recognition"]["mixed"] = method_mixed
    (cand / "meta.json").write_text(
        json.dumps(meta, ensure_ascii=False, indent=1) + "\n",
        encoding="utf-8", newline="\n")
    return cand


def main():
    _rc = getattr(sys.stdout, "reconfigure", None)
    if _rc:
        _rc(encoding="utf-8", errors="replace")
    ap = argparse.ArgumentParser()
    ap.add_argument("--lib", help="hunmin shared library for core/tool parity check")
    args = ap.parse_args()
    gold = json.loads((FIX / "goldens.json").read_text(encoding="utf-8"))
    committed_candidate = check_committed_candidate()
    # canonical token goldens across layouts (layout base key set)
    dkeys = layout_keys("dubeolsik")
    skey = layout_keys("sebeolsik-final")
    for item in gold["canonical_tokens"]:
        f = item["frontend"]
        ch = f["base"]
        shift = f["shift"]
        if "A" <= ch <= "Z":
            shift = 1
            ch = ch.lower()
        # resolved shifted punctuation test uses sebeolsik-final's '1' base
        use = skey if f["base"] in ("#", "3") else dkeys
        tok = None
        if ch in use:
            tok = ord(ch) | (0x80 if shift else 0)
        elif ch in SHIFT_TO_BASE and SHIFT_TO_BASE[ch] in use:
            tok = ord(SHIFT_TO_BASE[ch]) | 0x80
        assert tok is not None and tok == item["byte"], (item, tok)
        assert chr(tok & 0x7F) + (".shift" if tok & 0x80 else "") == item["spelling"], item
    # word key goldens match the fixture key indexes
    for layout_id, words in gold["word_keys"].items():
        lid, entries = read_keys(FIX / "candidate" / f"keys-{layout_id}.bin")
        assert lid == layout_id
        # fixture lexicon word order
        b = (FIX / "candidate" / "lexicon.bin").read_bytes()
        off = 24
        nw = struct.unpack_from("<I", b, 12)[0]
        lexicon = []
        for _ in range(nw):
            ln = struct.unpack_from("<I", b, off)[0]; off += 4
            lexicon.append(b[off:off + ln].decode("utf-8")); off += ln + 4
        by_key = {}
        for key, wid in entries:
            by_key[lexicon[wid]] = key
        keyset = layout_keys(layout_id)
        for word, spellings in words.items():
            if spellings is None:
                continue
            want = bytes(canon_token(s, keyset) for s in spellings)
            assert by_key.get(word) == want, (layout_id, word, by_key.get(word), want)
    # #463 §3.2: the boundary rows (1<->ㅂ / space<->ㅠ) exist only as
    # evaluation_only with live:false and are absent from live adjacency.
    ed = json.loads((FIX / "candidate" / "error-onscreen-dubeolsik.json").read_text(encoding="utf-8"))
    ev_only = ed.get("evaluation_only") or []
    pairs = {(r.get("a"), r.get("b")) for r in ev_only}
    assert ("q", "1") in pairs and ("b", "space") in pairs, pairs
    assert all(r.get("live") is False for r in ev_only), ev_only
    live_pairs = {(r.get("a"), r.get("b")) for r in ed.get("adjacency", []) if r.get("live") is not False}
    assert ("q", "1") not in live_pairs and ("b", "space") not in live_pairs, live_pairs
    # doctor on the fixture
    r = subprocess.run([sys.executable, str(ROOT / "tools" / "doctor.py"), str(FIX)],
                       capture_output=True, text=True, encoding="utf-8", errors="replace")
    assert r.returncode == 0, r.stdout + r.stderr
    # evaluation tool selfcheck
    r = subprocess.run([sys.executable, str(ROOT / "tools" / "candidate-eval.py"), "--selfcheck"],
                       capture_output=True, text=True, encoding="utf-8", errors="replace")
    assert r.returncode == 0, r.stdout + r.stderr
    eval_out = r.stdout.strip()
    # doctor rejects out-of-range profile bounds (candidate_max_word_keys > 64)
    import shutil, tempfile
    with tempfile.TemporaryDirectory(prefix="hunmin-cand-bounds-") as td:
        root = pathlib.Path(td)
        shutil.copytree(FIX / "candidate", root / "candidate")
        rk = root / "candidate" / "ranking.json"
        txt = rk.read_text(encoding="utf-8").replace('"candidate_max_word_keys": 64',
                                                     '"candidate_max_word_keys": 256')
        rk.write_text(txt, encoding="utf-8")
        r = subprocess.run([sys.executable, str(ROOT / "tools" / "doctor.py"), str(root)],
                           capture_output=True, text=True, encoding="utf-8", errors="replace")
        assert r.returncode != 0, "doctor accepted candidate_max_word_keys=256"
    # doctor rejects missing exclusions and missing per-file schema/model versions
    with tempfile.TemporaryDirectory(prefix="hunmin-cand-prov-") as td:
        root = pathlib.Path(td)
        shutil.copytree(FIX / "candidate", root / "candidate")
        mp = root / "candidate" / "meta.json"
        meta_obj = json.loads(mp.read_text(encoding="utf-8"))
        del meta_obj["source"]["exclusions"]
        mp.write_text(json.dumps(meta_obj, ensure_ascii=False), encoding="utf-8")
        r = subprocess.run([sys.executable, str(ROOT / "tools" / "doctor.py"), str(root)],
                           capture_output=True, text=True, encoding="utf-8", errors="replace")
        assert r.returncode != 0, "doctor accepted missing source.exclusions"
    with tempfile.TemporaryDirectory(prefix="hunmin-cand-files-") as td:
        root = pathlib.Path(td)
        shutil.copytree(FIX / "candidate", root / "candidate")
        mp = root / "candidate" / "meta.json"
        meta_obj = json.loads(mp.read_text(encoding="utf-8"))
        del meta_obj["method"]["recognition"]["files"]
        mp.write_text(json.dumps(meta_obj, ensure_ascii=False), encoding="utf-8")
        r = subprocess.run([sys.executable, str(ROOT / "tools" / "doctor.py"), str(root)],
                           capture_output=True, text=True, encoding="utf-8", errors="replace")
        assert r.returncode != 0, "doctor accepted missing recognition.files"
    parity = 0
    if args.lib:
        parity = check_core_tool_parity(pathlib.Path(args.lib), FIX / "candidate",
                                        ROOT / "libhunmin" / "data")
        assert parity == 6, parity
    # #464 profile-status contract: provenance/denominator/status rules.
    spec = importlib.util.spec_from_file_location("candidate_eval", ROOT / "tools" / "candidate-eval.py")
    assert spec is not None and spec.loader is not None
    ev_mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(ev_mod)
    ps = json.loads((FIX / "profile-status.json").read_text(encoding="utf-8"))
    allowed_status = {"reproduced", "partial", "unverified", "different-shaped", "absent"}
    rows = ps.get("profiles")
    assert isinstance(rows, list) and rows, "profile-status has no profiles"
    by_key = {}
    required = ("profile", "ranker", "layout", "status", "source_table",
                "expected_file", "tolerance_pp", "partial",
                "equality_eligible")
    for row in rows:
        for key in required:
            assert key in row, (row, key)
        assert row["status"] in allowed_status, row
        assert isinstance(row["source_table"], str) and row["source_table"].strip(), row
        assert isinstance(row["tolerance_pp"], (int, float)) and row["tolerance_pp"] > 0, row
        assert isinstance(row["partial"], bool), row
        assert isinstance(row["equality_eligible"], bool), row
        assert row["denominators"] is None or isinstance(row["denominators"], dict), row
        by_key[(row["profile"], row["ranker"], row["layout"])] = row
        if row["expected_file"] is not None:
            ef_path = FIX / row["expected_file"]
            assert ef_path.is_file(), row
            ef = json.loads(ef_path.read_text(encoding="utf-8"))
            h = ef.get("candidate_set_sha256")
            if h is not None:
                assert isinstance(h, str) and len(h) == 64 and all(
                    c in "0123456789abcdef" for c in h), (row, h)
                if row.get("candidate_set_sha256") is not None:
                    assert row["candidate_set_sha256"] == h, row
            if row["status"] == "reproduced":
                assert row["equality_eligible"] is True, row
                assert ev_mod.is_equality_eligible(ef), row
            else:
                assert row["equality_eligible"] is False, row
                assert not ev_mod.is_equality_eligible(ef), row
        else:
            assert row["status"] != "reproduced", row
            assert row["equality_eligible"] is False, row
    # documented statuses that must not drift into equality claims
    legacy = by_key[("baseline-r5-key", "lexfreq", "dubeolsik")]
    assert legacy["status"] == "unverified" and legacy["equality_eligible"] is False
    assert legacy["expected_file"] == "expected-public-r5-key-dubeolsik.json"
    sin3 = by_key[("baseline-r5-key", "lexfreq", "sin3-p2-basic")]
    assert sin3["status"] == "partial" and sin3["expected_file"] is None
    for ranker in ("lexfreq", "m1", "d_combined"):
        for layout in ("dubeolsik", "sin3-p2-basic"):
            r1 = by_key.get(("baseline-r1-r4", ranker, layout))
            assert r1 is not None and r1["status"] == "partial", (ranker, layout, r1)
    for prof, st in (("charlm", "different-shaped"), ("hybrid", "different-shaped"),
                     ("m2", "different-shaped"), ("m3", "different-shaped"),
                     ("m4", "absent"), ("m5", "absent")):
        for layout in ("dubeolsik", "sin3-p2-basic"):
            row = by_key.get((prof, prof, layout))
            assert row is not None and row["status"] == st, (prof, layout, row)
    assert any(r["status"] == "reproduced" for r in rows) is False, \
        "no committed profile is equality-eligible without a documented external reproduction run"
    # #339 staged mixed roots: valid root accepted; malformed/classification/
    # count/metadata negative roots rejected by doctor.py.
    import shutil
    import tempfile

    def doctor_rc(root_path):
        return subprocess.run([sys.executable, str(ROOT / "tools" / "doctor.py"),
                               str(root_path)], capture_output=True, text=True,
                              encoding="utf-8", errors="replace").returncode

    with tempfile.TemporaryDirectory(prefix="hunmin-cand-mixed-") as td:
        root = pathlib.Path(td)
        _stage_mixed_root(root, [("은", 35606, 1, 1)])
        assert doctor_rc(root) == 0, "doctor rejected valid staged mixed root"

    def expect_fail(label, rows, mutate=None, classes=None):
        with tempfile.TemporaryDirectory(prefix="hunmin-cand-mixed-neg-") as td:
            root = pathlib.Path(td)
            cand = _stage_mixed_root(root, rows, classes=classes)
            if mutate:
                mutate(cand)
            assert doctor_rc(root) != 0, f"doctor accepted negative mixed root: {label}"

    expect_fail("unexpected-allow-mask", [("은", 100, 3, 0)])
    expect_fail("no-matching-particle-row", [("은", 100, 9, 0)], classes=["nominal"])
    expect_fail("only-verbal-ending", [("은", 100, 6, 0)], classes=["nominal"])

    def mut_rules(fn):
        def go(cand):
            p = cand / "recognize-rules.json"
            obj = json.loads(p.read_text(encoding="utf-8"))
            fn(obj["mixed"])
            p.write_text(json.dumps(obj, ensure_ascii=False, indent=1) + "\n",
                         encoding="utf-8", newline="\n")
        return go

    expect_fail("mixed-unknown-class", [("은", 1, 1, 0)],
                mut_rules(lambda m: m.__setitem__("particle_attachment_classes", ["bogus"])))
    expect_fail("mixed-duplicate-class", [("은", 1, 1, 0)],
                mut_rules(lambda m: m.__setitem__("particle_attachment_classes", ["nominal", "nominal"])))
    expect_fail("mixed-empty-classes", [("은", 1, 1, 0)],
                mut_rules(lambda m: m.__setitem__("particle_attachment_classes", [])))
    expect_fail("mixed-unknown-source", [("은", 1, 1, 0)],
                mut_rules(lambda m: m.__setitem__("stem_sources", ["ending"])))
    expect_fail("mixed-duplicate-source", [("은", 1, 1, 0)],
                mut_rules(lambda m: m.__setitem__("stem_sources", ["dictionary", "dictionary"])))
    expect_fail("mixed-empty-sources", [("은", 1, 1, 0)],
                mut_rules(lambda m: m.__setitem__("stem_sources", [])))
    expect_fail("mixed-bound-range", [("은", 1, 1, 0)],
                mut_rules(lambda m: m.__setitem__("max_splits", 65)))
    expect_fail("mixed-bound-bool", [("은", 1, 1, 0)],
                mut_rules(lambda m: m.__setitem__("max_splits", True)))
    expect_fail("mixed-missing-field", [("은", 1, 1, 0)],
                mut_rules(lambda m: m.pop("max_suffix_keys")))
    expect_fail("mixed-nonbool-flag", [("은", 1, 1, 0)],
                mut_rules(lambda m: m.__setitem__("suppress_when_whole_recognized", 1)))

    def mut_text(fn):
        def go(cand):
            p = cand / "ranking.json"
            p.write_text(fn(p.read_text(encoding="utf-8")), encoding="utf-8")
        return go

    expect_fail("ranking-mixed-weight-string", [("은", 1, 1, 0)],
                mut_text(lambda t: t.replace('"mixed_weight": 0.0', '"mixed_weight": "x"', 1)))
    expect_fail("ranking-mixed-weight-nonfinite", [("은", 1, 1, 0)],
                mut_text(lambda t: t.replace('"mixed_weight": 0.0', '"mixed_weight": 1e999', 1)))

    def mut_meta_count(cand):
        p = cand / "meta.json"
        m = json.loads(p.read_text(encoding="utf-8"))
        m["counts"]["recognition"]["ko_particles"] += 1
        p.write_text(json.dumps(m, ensure_ascii=False, indent=1) + "\n",
                     encoding="utf-8", newline="\n")

    expect_fail("meta-count-mismatch", [("은", 1, 1, 0)], mut_meta_count)

    def mut_versions(cand):
        p = cand / "ranking.json"
        obj = json.loads(p.read_text(encoding="utf-8"))
        obj["model_version"] = "fixture/3"
        p.write_text(json.dumps(obj, ensure_ascii=False, indent=1) + "\n",
                     encoding="utf-8", newline="\n")

    expect_fail("model-version-mismatch", [("은", 1, 1, 0)], mut_versions)

    def mut_meta(fn):
        def go(cand):
            p = cand / "meta.json"
            obj = json.loads(p.read_text(encoding="utf-8"))
            fn(obj)
            p.write_text(json.dumps(obj, ensure_ascii=False, indent=1) + "\n",
                         encoding="utf-8", newline="\n")
        return go

    expect_fail("meta-mixed-missing", [("은", 1, 1, 0)],
                mut_meta(lambda m: m["method"]["recognition"].pop("mixed")))
    expect_fail("meta-mixed-rules-hash-mismatch", [("은", 1, 1, 0)],
                mut_meta(lambda m: m["method"]["recognition"]["mixed"].__setitem__(
                    "rules_sha256", "0" * 64)))
    expect_fail("meta-mixed-constant-mismatch", [("은", 1, 1, 0)],
                mut_meta(lambda m: m["method"]["recognition"]["mixed"].__setitem__(
                    "key_mapping", "stored particle key map")))
    expect_fail("meta-recognition-file-model-version-mismatch", [("은", 1, 1, 0)],
                mut_meta(lambda m: m["method"]["recognition"]["files"]["recognize-ko.bin"].__setitem__(
                    "model_version", "fixture/1")))

    def mut_error_version(cand):
        p = cand / "error-onscreen-dubeolsik.json"
        obj = json.loads(p.read_text(encoding="utf-8"))
        obj["identity"]["model_version"] = "fixture/1"
        p.write_text(json.dumps(obj, ensure_ascii=False, indent=1) + "\n",
                     encoding="utf-8", newline="\n")

    expect_fail("error-model-version-mismatch", [("은", 1, 1, 0)], mut_error_version)

    # target candidate/3-shape staged roots: valid accepted; marker/version/
    # provenance/threshold/legacy-field negatives rejected.
    def _rewrite_rules(cand, fn):
        rp = cand / "recognize-rules.json"
        obj = json.loads(rp.read_text(encoding="utf-8"))
        fn(obj["mixed"])
        rp.write_text(json.dumps(obj, ensure_ascii=False, indent=1) + "\n",
                      encoding="utf-8", newline="\n")

    with tempfile.TemporaryDirectory(prefix="hunmin-cand-v3-") as td:
        root = pathlib.Path(td)
        _stage_new_mixed_root(root, [("은", 35606, 1, 1)])
        assert doctor_rc(root) == 0, "doctor rejected valid staged fixture/3 root"
        # finite optional mixed_display_min_score accepted
        rp = root / "candidate" / "ranking.json"
        rk_obj = json.loads(rp.read_text(encoding="utf-8"))
        for prof in rk_obj["profiles"]:
            prof["mixed_display_min_score"] = 0.25
        rp.write_text(json.dumps(rk_obj, ensure_ascii=False, indent=1) + "\n",
                      encoding="utf-8", newline="\n")
        meta_p = root / "candidate" / "meta.json"
        mo = json.loads(meta_p.read_text(encoding="utf-8"))
        mo["method"]["recognition"]["mixed"]["ranking_sha256"] = hashlib.sha256(
            rp.read_bytes()).hexdigest()
        meta_p.write_text(json.dumps(mo, ensure_ascii=False, indent=1) + "\n",
                          encoding="utf-8", newline="\n")
        assert doctor_rc(root) == 0, "doctor rejected finite mixed_display_min_score"

    def expect_fail_v3(label, mutate=None, rows=None, latin_rows=None,
                       classes=None, make_bad_en=False):
        with tempfile.TemporaryDirectory(prefix="hunmin-cand-v3-neg-") as td:
            root = pathlib.Path(td)
            cand = _stage_new_mixed_root(root, rows or [("은", 100, 1, 0)],
                                         latin_rows=latin_rows, classes=classes)
            if make_bad_en:
                (root / "modes").mkdir(exist_ok=True)
                (root / "modes" / "en-US.json").write_text("{bad", encoding="utf-8")
            if mutate:
                mutate(cand, root)
            assert doctor_rc(root) != 0, f"doctor accepted negative fixture/3 root: {label}"

    def _meta_edit(fn):
        def go(cand, _root):
            p = cand / "meta.json"
            m = json.loads(p.read_text(encoding="utf-8"))
            fn(m)
            p.write_text(json.dumps(m, ensure_ascii=False, indent=1) + "\n",
                         encoding="utf-8", newline="\n")
        return go

    def _ranking_edit(fn):
        def go(cand, _root):
            p = cand / "ranking.json"
            m = json.loads(p.read_text(encoding="utf-8"))
            fn(m)
            text = json.dumps(m, ensure_ascii=False, indent=1) + "\n"
            p.write_text(text, encoding="utf-8", newline="\n")
            mp = cand / "meta.json"
            mo = json.loads(mp.read_text(encoding="utf-8"))
            mo["method"]["recognition"]["mixed"]["ranking_sha256"] = \
                hashlib.sha256(p.read_bytes()).hexdigest()
            mp.write_text(json.dumps(mo, ensure_ascii=False, indent=1) + "\n",
                          encoding="utf-8", newline="\n")
        return go

    expect_fail_v3("stale-suppress-field",
                   mutate=lambda c, r: _rewrite_rules(
                       c, lambda m: m.__setitem__("suppress_when_whole_recognized", True)))
    expect_fail_v3("missing-min-typed-keys",
                   mutate=lambda c, r: _rewrite_rules(c, lambda m: m.pop("min_typed_keys")))
    expect_fail_v3("missing-deferred-budget",
                   mutate=lambda c, r: _rewrite_rules(
                       c, lambda m: m.pop("deferred_max_splits_per_call")))
    expect_fail_v3("min-typed-out-of-range",
                   mutate=lambda c, r: _rewrite_rules(
                       c, lambda m: m.__setitem__("min_typed_keys", 65)))
    expect_fail_v3("atomic-only-class", latin_rows=[("dms", 8, 4)])
    expect_fail_v3("unknown-class-bit", latin_rows=[("dms", 8, 0x0c)])
    expect_fail_v3("atomic-in-en-us", latin_rows=[("open", 5, 5)])
    expect_fail_v3("atomic-count-mismatch", mutate=_meta_edit(
        lambda m: m["counts"]["recognition"].__setitem__("latin_atomic_entries", 99)))

    def _bad_v2_header(cand, _root):
        p = cand / "recognize-latin.bin"
        b = p.read_bytes()
        p.write_bytes(b[:8] + struct.pack("<I", 1) + b[12:])
    expect_fail_v3("v2-header-version-mismatch", mutate=_bad_v2_header)
    expect_fail_v3("missing-en-provenance", mutate=_meta_edit(
        lambda m: m["source"].__setitem__(
            "inputs", [x for x in m["source"]["inputs"]
                       if x.get("source") != "hunmin-en-us"])))

    def _wrong_role(m):
        for x in m["source"]["inputs"]:
            if x.get("source") == "hunmin-en-us":
                x["role"] = "wrong"
    expect_fail_v3("wrong-en-role", mutate=_meta_edit(_wrong_role))

    def _wrong_hash(m):
        for x in m["source"]["inputs"]:
            if x.get("source") == "hunmin-en-us":
                x["sha256"] = "0" * 64
    expect_fail_v3("wrong-en-hash", mutate=_meta_edit(_wrong_hash))
    expect_fail_v3("malformed-en-dict", make_bad_en=True)
    expect_fail_v3("threshold-non-numeric", mutate=_ranking_edit(
        lambda m: [prof.__setitem__("mixed_display_min_score", "bad")
                   for prof in m["profiles"]]))
    expect_fail_v3("unknown-model-version", mutate=_meta_edit(
        lambda m: m.__setitem__("model_version", "fixture/9")))

    # provenance recorded by the builder
    meta = json.loads((FIX / "candidate" / "meta.json").read_text(encoding="utf-8"))
    assert meta["licence"]["redistributable"] is True
    assert meta["source"]["public_data_only"] is True
    assert meta["source"]["personal_text_read"] is False
    assert meta["verification"]["replay_verified"] is True
    print(json.dumps({"fixture_check": "ok", "bits": len(gold["canonical_tokens"]),
                      "eval": eval_out, "core_tool_parity": parity,
                      "committed_candidate": committed_candidate},
                     ensure_ascii=False))


if __name__ == "__main__":
    main()
