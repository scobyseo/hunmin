#!/usr/bin/env python3
"""hunmin-doctor v0: schema + semantic validation of libhunmin/data.

Exit != 0 on any error. Warnings are advisory. Contract: docs/SPEC-SCHEMA.md.
"""
import json
import math
import re
import struct
import sys
import unicodedata
import hashlib
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import jamo

ID_RE = re.compile(r"^[a-z0-9][a-z0-9.-]*$")
MODS = {"plain", "shift", "ctrl", "alt"}
ENGINES = {"std", "h3", "romaja"}
# Which half of the two-mode IME a layout belongs to. The engine mirrors these
# two strings (hm_layout_mode / hunmin_ctx_layout_mode); a third value here
# would be one the engine has never heard of.
LAYOUT_MODES = {"hangul", "latin"}
REQUIRED_TOP = {"schemaVersion", "id", "name", "engine", "compose", "keys"}


def jamo_slot(ch):
    cp = ord(ch)
    if 0x1100 <= cp <= 0x115E:
        return "L"
    if (0x1161 <= cp <= 0x11A7 or 0xA960 <= cp <= 0xA97C
            or 0xD7B0 <= cp <= 0xD7C6):
        return "V"
    if 0x11A8 <= cp <= 0x11FF or 0xD7CB <= cp <= 0xD7FB:
        return "T"
    return None


class V:
    def __init__(self, data):
        self.errors, self.warnings, self.data = [], [], data

    def err(self, msg):
        self.errors.append(f"{self.data}: {msg}")

    def j(self, x, where):
        if len(x) != 1 or jamo_slot(x) is None:
            self.err(f"{where}: {x!r} is not a single non-filler jamo")
            return None
        return x


def check_value(v, where, vfile):
    if v is None:
        return
    if isinstance(v, str):
        if v.startswith("="):
            if len(v) < 2:
                vfile.err(f"{where}: empty literal")
            return
        vfile.j(v, where)
        return
    if isinstance(v, dict):
        if "seq" in v:
            if not isinstance(v["seq"], list) or not v["seq"]:
                vfile.err(f"{where}: seq must be non-empty array")
            else:
                for i, item in enumerate(v["seq"]):
                    if not isinstance(item, str) or not item:
                        vfile.err(f"{where}: seq[{i}] must be non-empty string")
            return
        if "tier" in v or "noop" in v:
            return
        if "g" in v:
            if set(v) != {"g"}:
                vfile.err(f"{where}: g marker must wrap exactly one value")
            else:
                check_value(v["g"], where + ".g", vfile)
            return
        if "case" in v:
            c = v["case"]
            if not isinstance(c, dict) or set(c) != {"if", "then", "else"}:
                vfile.err(f"{where}: case needs if/then/else"); return
            expr = c["if"]
            if not isinstance(expr, str):
                vfile.err(f"{where}: case.if must be string"); return
            try:
                ast = jamo.parse_expr(expr)
                bad = {a[1] for a in _ids(ast)} - set(
                    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz")
                if bad:
                    vfile.err(f"{where}: case.if bad token {bad}")
            except jamo.ExprError as e:
                vfile.err(f"{where}: case.if parse error: {e}")
            check_value(c["then"], where + ".then", vfile)
            check_value(c["else"], where + ".else", vfile)
            return
        if "j" in v:
            vfile.j(v["j"], where)
            if not isinstance(v.get("compose", True), bool):
                vfile.err(f"{where}: compose must be bool")
            extra = set(v) - {"j", "compose", "variant"}
            if extra:
                vfile.err(f"{where}: unknown value keys {extra}")
            return
        if "amb" in v:
            amb = v["amb"]
            if not (isinstance(amb, list) and len(amb) == 2):
                vfile.err(f"{where}: amb must be 2 jamo")
                return
            s0, s1 = (vfile.j(a, where) for a in amb)
            if s0 and s1:
                if s0 == s1:
                    vfile.err(f"{where}: amb parts share slot {s0}")
                if v.get("first") not in amb:
                    vfile.err(f"{where}: first must be one of amb parts")
            if set(v) - {"amb", "first"}:
                vfile.err(f"{where}: unknown value keys")
            return
        vfile.err(f"{where}: unrecognised value object {sorted(v)}")
        return
    vfile.err(f"{where}: value must be string/object/null")


def check_layout(path: Path, aliases: dict, compose_ids: set, vfile: V):
    try:
        d = json.loads(path.read_text(encoding="utf-8"))
    except Exception as e:
        vfile.data = path.name
        vfile.err(f"invalid JSON: {e}")
        return
    vfile.data = path.name
    missing = REQUIRED_TOP - set(d)
    if missing:
        vfile.err(f"missing fields {sorted(missing)}")
        return
    if d["schemaVersion"] not in (1, 2):
        vfile.err(f"unsupported schemaVersion {d['schemaVersion']}")
    if not ID_RE.match(d["id"]):
        vfile.err(f"bad id {d['id']!r}")
    if path.stem != d["id"]:
        vfile.err(f"filename {path.name} != id {d['id']}")
    for a in d.get("aliases", []):
        if a in aliases:
            vfile.err(f"alias {a!r} collides with {aliases[a]}")
        aliases[a] = d["id"]
    if d["engine"] not in ENGINES:
        vfile.err(f"bad engine {d['engine']!r}")
    # `mode` decides which half of the two-mode settings list a layout appears
    # in (issue #12). The ENGINE defaults an absent or misspelt value to
    # "hangul" so a typo costs one mis-filed row rather than the layout; this
    # is what makes the typo loud instead. Required, because "which list does
    # this belong in" has exactly one right answer and it is the file's.
    if "mode" not in d:
        vfile.err("missing 'mode' (\"hangul\" | \"latin\")")
    elif d["mode"] not in LAYOUT_MODES:
        vfile.err(f"bad mode {d['mode']!r}; expected one of {sorted(LAYOUT_MODES)}")
    for c in d["compose"]:
        if c not in compose_ids:
            vfile.err(f"compose {c!r} not found in data/compose")
    if "ko" not in d.get("name", {}) or "en" not in d.get("name", {}):
        vfile.warnings.append("name should carry en and ko")
    if not isinstance(d["keys"], dict) or not d["keys"]:
        vfile.err("keys empty or wrong type")
        return
    for k, mods in d["keys"].items():
        if k == "\n":
            krepr = "enter"
        else:
            krepr = k
        if not (len(k) == 1 or k in {"space", "enter", "backspace"}):
            vfile.err(f"key {krepr!r}: not a char id or named special")
        if not isinstance(mods, dict) or not (set(mods) <= MODS) or not mods:
            vfile.err(f"key {krepr!r}: mods must be non-empty subset of {sorted(MODS)}")
            continue
        for mod, val in mods.items():
            check_value(val, f"key {krepr!r}.{mod}", vfile)


def check_compose(path: Path, vfile: V, ids: set):
    try:
        d = json.loads(path.read_text(encoding="utf-8"))
    except Exception as e:
        vfile.data = path.name
        vfile.err(f"invalid JSON: {e}")
        return
    vfile.data = path.name
    ids.add(d.get("id"))
    if d.get("schemaVersion") not in (1, 2):
        vfile.err("bad schemaVersion")
    seen = set()
    for it in d.get("items", []):
        if set(it) != {"a", "b", "r"}:
            vfile.err(f"bad item {it}")
            continue
        for f in "abr":
            vfile.j(it[f], f"item {f}")
        key = (it["a"], it["b"])
        if key in seen:
            vfile.err(f"duplicate pair {key}")
        seen.add(key)


def _ids(ast):
    if ast[0] == "id":
        yield ast
    for c in ast[1:]:
        if isinstance(c, tuple):
            yield from _ids(c)


def check_hanja(path: Path, vfile: V):
    try:
        d = json.loads(path.read_text(encoding="utf-8"))
    except Exception as e:
        vfile.data = path.name
        vfile.err(f"invalid JSON: {e}")
        return
    vfile.data = path.name
    if d.get("schema") != "hunmin.hanja/2":
        vfile.err(f"bad schema {d.get('schema')!r}")
    if d.get("version") != 2:
        vfile.err(f"bad version {d.get('version')!r}")
    entries = d.get("entries")
    if not isinstance(entries, dict):
        vfile.err("entries must be dict")
        return
    seen = set()
    for reading, hanja_list in entries.items():
        if reading in seen:
            vfile.err(f"duplicate reading {reading!r}")
        seen.add(reading)
        if not isinstance(hanja_list, list):
            vfile.err(f"reading {reading!r}: value must be list")
            continue
        for i, h in enumerate(hanja_list):
            # v2: each candidate is {"v": <hanja>, "ko"/"en": <gloss>,
            # optional "jp"/"cn": true}
            if not isinstance(h, dict) or not isinstance(h.get("v"), str):
                vfile.err(f"reading {reading!r}[{i}]: must be an object with str 'v'")
                continue
            hv = h["v"]
            if len(hv) != 1:
                vfile.err(f"reading {reading!r}[{i}]: 'v' must be single char")
            for gloss_key in ("ko", "en"):
                if gloss_key in h and not isinstance(h[gloss_key], str):
                    vfile.err(f"reading {reading!r}[{i}]: '{gloss_key}' must be str")
            for tag_key in ("jp", "cn"):
                if tag_key in h and h[tag_key] is not True:
                    vfile.err(f"reading {reading!r}[{i}]: '{tag_key}' must be true")
            cp = ord(hv) if len(hv) == 1 else None
            if cp is not None and not (0x3400 <= cp <= 0x4DBF or 0x4E00 <= cp <= 0x9FFF or 0xF900 <= cp <= 0xFAFF or 0x20000 <= cp <= 0x2A6DF or 0x2A700 <= cp <= 0x2B73F or 0x2B740 <= cp <= 0x2B81F or 0x2B820 <= cp <= 0x2CEAF):
                vfile.warnings.append(f"reading {reading!r}[{i}]: {hv!r} not in CJK Unified Ideographs blocks")


def check_idioms(path: Path, vfile: V):
    try:
        d = json.loads(path.read_text(encoding="utf-8"))
    except Exception as e:
        vfile.data = path.name
        vfile.err(f"invalid JSON: {e}")
        return
    vfile.data = path.name
    if d.get("schema") != "hunmin.idioms/1":
        vfile.err(f"bad schema {d.get('schema')!r}")
    if d.get("version") != 1:
        vfile.err(f"bad version {d.get('version')!r}")
    entries = d.get("entries")
    if not isinstance(entries, list):
        vfile.err("entries must be list")
        return
    seen_hanja = set()
    seen_reading = set()
    for i, e in enumerate(entries):
        if not isinstance(e, dict):
            vfile.err(f"entry[{i}]: must be object")
            continue
        required = {"hanja", "reading", "meaning"}
        missing = required - set(e)
        if missing:
            vfile.err(f"entry[{i}]: missing fields {sorted(missing)}")
            continue
        hanja = e["hanja"]
        reading = e["reading"]
        meaning = e["meaning"]
        if not isinstance(hanja, str) or len(hanja) != 4:
            vfile.err(f"entry[{i}]: hanja must be 4 chars")
        if not isinstance(reading, str) or not reading:
            vfile.err(f"entry[{i}]: reading must be non-empty string")
        if not isinstance(meaning, str) or not meaning:
            vfile.err(f"entry[{i}]: meaning must be non-empty string")
        if hanja in seen_hanja:
            vfile.warnings.append(f"entry[{i}]: duplicate hanja {hanja!r} (multiple readings)")
        seen_hanja.add(hanja)
        if reading in seen_reading:
            vfile.warnings.append(f"entry[{i}]: duplicate reading {reading!r}")
        seen_reading.add(reading)


def check_krdict(path: Path, vfile: V):
    try:
        d = json.loads(path.read_text(encoding="utf-8"))
    except Exception as e:
        vfile.data = path.name
        vfile.err(f"invalid JSON: {e}")
        return
    vfile.data = path.name
    if d.get("schema") != "hunmin.krdict/1":
        vfile.err(f"bad schema {d.get('schema')!r}")
    if d.get("version") != 1:
        vfile.err(f"bad version {d.get('version')!r}")
    entries = d.get("entries")
    if not isinstance(entries, list):
        vfile.err("entries must be list")
        return
    seen = set()
    for i, e in enumerate(entries):
        if not isinstance(e, dict):
            vfile.err(f"entry[{i}]: must be object")
            continue
        required = {"ko", "hanja", "meanings", "pos"}
        missing = required - set(e)
        if missing:
            vfile.err(f"entry[{i}]: missing fields {sorted(missing)}")
            continue
        ko = e["ko"]
        hanja = e["hanja"]
        meanings = e["meanings"]
        pos = e["pos"]
        if not isinstance(ko, str) or not ko:
            vfile.err(f"entry[{i}]: ko must be non-empty string")
        if not isinstance(hanja, str) or not hanja:
            vfile.err(f"entry[{i}]: hanja must be non-empty string")
        if not isinstance(meanings, list) or not meanings:
            vfile.err(f"entry[{i}]: meanings must be non-empty list")
        elif not all(isinstance(m, str) and m for m in meanings):
            vfile.err(f"entry[{i}]: all meanings must be non-empty strings")
        if not isinstance(pos, str) or not pos:
            vfile.err(f"entry[{i}]: pos must be non-empty string")
        if "level" in e and (not isinstance(e["level"], str) or not e["level"]):
            vfile.err(f"entry[{i}]: level must be non-empty string if present")
        if "category" in e and (not isinstance(e["category"], str) or not e["category"]):
            vfile.err(f"entry[{i}]: category must be non-empty string if present")
        # Duplicate ko is EXPECTED and load-bearing: krdict re-uses the same
        # headword for a different hanja (동음이의어) or a different pos
        # (품사 중복 등재, e.g. 가가호호 명사/부사), and upstream order is
        # reproduced rather than de-duplicated. 873 of the 2,461 repeated ko
        # values repeat the SAME hanja with a different pos. The only case
        # that is a defect is a ko+hanja+pos triple that appears twice --
        # same word, same spelling, same part of speech, twice.
        trip = (ko, hanja, pos)
        if trip in seen:
            vfile.warnings.append(
                f"entry[{i}]: duplicate ko/hanja/pos {ko!r} {hanja!r} {pos!r} "
                f"-- same word, spelling and part of speech twice"
            )
        seen.add(trip)


# ------------------------------------------------------------------ modes/
# docs/SPEC-SCHEMA.md "English word list": a JSON array of lowercase words,
# sorted, `[a-z]` with word-internal `'` or `-`. The lookup POLICY is stated in
# that same section -- the loader folds ASCII A-Z before comparing and never
# strips an apostrophe or a hyphen -- and this check is what keeps the FILE
# honest about it, because a word the lookup would still match (uppercase,
# duplicated, out of order) passes every behaviour test and only the schema
# check can notice.
#
# The declared shape and this pattern are one rule read twice, deliberately:
# tools/en-us2data.py writes both, and check_modes fails when they disagree.
MODES_WORD_RE = re.compile(r"^[a-z]+(?:['-][a-z]+)*$")
MODES_META_TYPES = {
    "what": str,
    "generator": str,
    "source": dict,
    "method": dict,
    "counts": dict,
    "licence": dict,
    "does_not_represent": list,
}
MODES_SOURCE_KEYS = {"name", "dic", "dic_sha256", "aff", "aff_sha256",
                     "declared_version", "upstream"}
MODES_METHOD_KEYS = {"expansion", "lowercased", "word_shape"}
MODES_COUNTS_KEYS = {"stems", "expanded_forms", "shipped", "dropped"}


def check_modes(directory: Path, vfile: V):
    """data/modes/: the english word list behind ReqMode8's english_valid."""
    vfile.data = "en-US.json"
    listing = directory / "en-US.json"
    try:
        root = json.loads(listing.read_text(encoding="utf-8"))
    except Exception as e:
        vfile.err(f"en-US.json: invalid JSON: {e}")
        return
    if isinstance(root, dict) and isinstance(root.get("words"), list):
        root = root["words"]
    if not isinstance(root, list):
        vfile.err('en-US.json: root must be an array of words (or an object with "words")')
        return
    prev = None
    for i, w in enumerate(root):
        if not isinstance(w, str) or not w:
            vfile.err(f"word[{i}]: must be a non-empty string")
            prev = None
            continue
        if not MODES_WORD_RE.match(w):
            vfile.err(f"word[{i}]: {w!r} is outside the schema's word shape "
                      f"{MODES_WORD_RE.pattern}")
        if prev is not None and w <= prev:
            vfile.err(f"word[{i}]: {w!r} does not follow {prev!r} -- the list is "
                      f"the lookup's sort contract, so it must be sorted and unique")
        prev = w

    vfile.data = "meta.json"
    try:
        meta = json.loads((directory / "meta.json").read_text(encoding="utf-8"))
    except Exception as e:
        vfile.err(f"missing or invalid: {e}")
        return
    if not isinstance(meta, dict):
        vfile.err("must be an object")
        return
    for key, kind in MODES_META_TYPES.items():
        if key not in meta:
            vfile.err(f"missing {key!r}")
        elif not isinstance(meta[key], kind):
            vfile.err(f"{key!r} must be {kind.__name__}")
    for group, keys in (("source", MODES_SOURCE_KEYS),
                        ("method", MODES_METHOD_KEYS),
                        ("counts", MODES_COUNTS_KEYS)):
        obj = meta.get(group)
        if not isinstance(obj, dict):
            continue
        for key in sorted(keys - set(obj)):
            vfile.err(f"missing {group}.{key!r}")
    method_obj = meta.get("method")
    method = method_obj if isinstance(method_obj, dict) else {}
    if method.get("lowercased") is not True:
        vfile.err("method.lowercased must be true -- the artefact is "
                  "lowercase and the lookup folds ASCII to it")
    shape = method.get("word_shape")
    if isinstance(shape, str) and shape != MODES_WORD_RE.pattern:
        vfile.err(f"method.word_shape {shape!r} is not the shape this "
                  f"check enforces ({MODES_WORD_RE.pattern!r})")
    counts_obj = meta.get("counts")
    counts = counts_obj if isinstance(counts_obj, dict) else {}
    shipped = counts.get("shipped")
    if isinstance(shipped, int) and shipped != len(root):
        vfile.err(f"counts.shipped {shipped} but en-US.json holds {len(root)} words")
    if not (directory / "LICENSE.md").is_file():
        vfile.data = "LICENSE.md"
        vfile.err("missing -- the SCOWL notice is the attribution the licence "
                  "requires beside any redistribution")

# FE14 (SPEC-FRONTEND): data and its terms travel together. Every data
# directory must carry a LICENSE.md beside the data, and a provenance record
# -- either meta.json (the structured form) or a "## Source" section in the
# licence file (the form the pre-FE14 dictionaries used).
DATA_DIRS = ("candidate", "compose", "hanja", "idioms", "krdict", "layouts", "modes")
META_KEYS = {"what", "generator", "source", "method", "counts", "licence",
             "does_not_represent"}


def check_terms(data: Path, vfile: V):
    for name in DATA_DIRS:
        d = data / name
        if not d.is_dir():
            continue
        vfile.data = f"{name}/LICENSE.md"
        lic = d / "LICENSE.md"
        if not lic.is_file():
            vfile.err("missing -- FE14: data and its terms travel together")
            has_source_heading = False
        else:
            has_source_heading = "## Source" in lic.read_text(encoding="utf-8")
        vfile.data = f"{name}/meta.json"
        meta = d / "meta.json"
        if meta.is_file():
            try:
                obj = json.loads(meta.read_text(encoding="utf-8"))
            except Exception as e:
                vfile.err(f"invalid JSON: {e}")
                obj = None
            if isinstance(obj, dict):
                for key in sorted(META_KEYS - set(obj)):
                    vfile.err(f"missing {key!r}")
        elif not has_source_heading:
            vfile.err("missing -- FE14 needs a provenance record here or a "
                      "'## Source' section in LICENSE.md")



# ------------------------------------------------------------------ candidate/
# FE24 shared candidate data (docs/DESIGN-CANDIDATE-MODEL.md §4.3). Mechanical,
# no scoring and no engine inference; validates the file formats, canonical key
# tokens against the layout data, symmetry, profiles and provenance fields.

CANDIDATE_CLASSES = {"substitution", "transposition", "omission", "doubling",
                     "rare_key_recall", "boundary_literal"}
CANDIDATE_BOUNDS = ("candidate_max_word_keys", "candidate_max_variants",
                    "short_prefix_keys", "prefix_top_m", "prefix_heap_extra",
                    "prefix_scan_cap", "context_top_k", "correction_pool_cap",
                    "extra_key_cost")
CANDIDATE_US_BASE = "`1234567890-=[]\\;',./"
CANDIDATE_US_SHIFT = "~!@#$%^&*()_+{}|:\"<>?"
MACHINE_PATH_RE = re.compile(
    r"(?<![A-Za-z])[A-Za-z]:[\\/]|/Users/|/home/|\\\\[A-Za-z0-9._-]+\\")
RECOGNIZE_CONDITIONS = [
    "any", "final_consonant_present", "final_consonant_absent",
    "final_consonant_present_not_rieul", "final_consonant_absent_or_rieul",
]
RECOGNIZE_CONTRACTIONS = {"coda_n"}
RECOGNIZE_WORD_SHAPE = "[a-z]+(?:['-][a-z]+)*"
RECOGNIZE_COMMAND_SHAPE = "[a-z][a-z0-9._+-]*"
RECOGNITION_FILE_SCHEMAS = {
    "recognize-rules.json": ("hunmin.candidate-recognize-rules/1", 1),
    "recognize-latin.bin": ("HMLAT001", 1),
    "recognize-ko.bin": ("HMRKO001", 1),
    "derived-ko.bin": ("HMRDK001", 1),
}
ENGLISH_DICT_SOURCE = "hunmin-en-us"
ENGLISH_DICT_FORMAT = ("sorted JSON string array (lowercase ASCII English dictionary; "
                       "hunmin-en-us)")
ENGLISH_DICT_ROLE = ("English dictionary membership for the atomic marker: command/code "
                     "tokens absent from en-US are marked atomic; en-US-coincident tokens "
                     "stay combinable")
RECOGNITION_EXCLUSIONS_REQUIRED = (
    "ai hub 119", "man-pages", "stack exchange", "kldp",
    "package metadata", "openjdk", "wikimedia edit histories",
)
MIXED_CLASS_BITS = {
    "nominal": 0x01, "verb": 0x02, "adjective": 0x04,
    "adverb": 0x08, "other": 0x10,
}
MIXED_STEM_SOURCES = {"dictionary", "command", "compound", "user"}
MIXED_META_CONSTANTS = {
    "rules": "recognize-rules.json mixed group; kfreq-particles particle rows allow=nominal (1); subset class match; exact NFC form; condition not evaluated on Latin stem",
    "particle_rows": "recognize-ko.bin ending/particle rows from kfreq-particles (allow=1)",
    "key_mapping": "runtime replay through active layouts; no stored particle key map",
}
MIXED_META_TARGET_CONSTANTS = {
    "rules": "recognize-rules.json mixed group; kfreq-particles particle rows allow=nominal (1); subset class match; exact NFC form; condition not evaluated on Latin stem; ranked competition with whole interpretations; deferred off key path; min_typed_keys gate",
    "particle_rows": "recognize-ko.bin ending/particle rows from kfreq-particles (allow=1)",
    "key_mapping": "runtime replay through active layouts; no stored particle key map",
    "atomic_rows": "recognize-latin.bin version 2 class bit 0x04 atomic/non-combinable; command/code tokens absent from modes/en-US.json; excludes compound-decomposition parts only",
}

def _machine_path_hits(text):
    return MACHINE_PATH_RE.findall(text)


def _cand_layouts(data: Path):
    """layout id -> set of base schema key ids from data/layouts/*.json."""
    out = {}
    layout_dir = data / "layouts"
    if not layout_dir.is_dir():
        # A fixture data root may hold only candidate/; the authoritative layout
        # data still lives in the tree, so read it from there rather than
        # duplicating layout JSON beside the fixture.
        layout_dir = Path(__file__).resolve().parent.parent / "libhunmin" / "data" / "layouts"
    for p in sorted(layout_dir.glob("*.json")):
        if p.name == "meta.json":
            continue
        try:
            d = json.loads(p.read_text(encoding="utf-8"))
        except Exception:
            continue
        if isinstance(d, dict) and isinstance(d.get("keys"), dict):
            out[d.get("id", p.stem)] = set(k for k in d["keys"] if len(k) == 1)
    return out


def _cand_token(text, layout_keys, allow_space_eval=False):
    if not isinstance(text, str) or not text:
        return None
    if allow_space_eval and text == "space":
        return 0
    shift = False
    body = text
    if body.endswith(".shift"):
        shift = True
        body = body[:-6]
    if len(body) != 1:
        return None
    ch = body
    if "A" <= ch <= "Z":
        shift = True
        ch = ch.lower()
    if ch not in layout_keys:
        return None
    if not (ch.isalpha() and ch.islower() or ch.isdigit() or ch in CANDIDATE_US_BASE):
        return None
    tok = ord(ch) | (0x80 if shift else 0)
    return tok


def _read_bin(path: Path):
    return path.read_bytes()


def _u32(b, o):
    return struct.unpack_from("<I", b, o)[0]


def _u64(b, o):
    return struct.unpack_from("<Q", b, o)[0]


def check_candidate(directory: Path, vfile: V, data_root: Path):  # pyright: ignore[reportGeneralTypeIssues]
    if not directory.is_dir():
        return
    layouts = _cand_layouts(data_root)
    vfile.data = "candidate/meta.json"
    try:
        meta = json.loads((directory / "meta.json").read_text(encoding="utf-8"))
    except Exception as e:
        vfile.err(f"meta.json: missing or invalid: {e}")
        return
    if not isinstance(meta, dict):
        vfile.err("meta.json: must be an object")
        return
    for key in ("model_version", "method", "counts", "verification"):
        if key not in meta:
            vfile.err(f"meta.json: missing {key!r}")
    if not isinstance(meta.get("model_version"), str) or not meta.get("model_version"):
        vfile.err("meta.json: model_version must be a non-empty string")
    declared_mv = meta.get("model_version") if isinstance(meta.get("model_version"), str) else ""
    if declared_mv not in ("candidate/2", "candidate/3", "fixture/1", "fixture/2", "fixture/3"):
        vfile.err(f"meta.json: unsupported/unknown model_version {declared_mv!r}")
    target_shape = declared_mv in ("candidate/3", "fixture/3")
    legacy_shape = not target_shape
    ver = meta.get("verification")
    if not isinstance(ver, dict) or ver.get("replay_verified") is not True:
        vfile.err("meta.json: verification.replay_verified must be true (builder replay gate)")
    raw_meta = (directory / "meta.json").read_text(encoding="utf-8")
    if _machine_path_hits(raw_meta):
        vfile.err("meta.json: machine-local path in provenance (logical source ids only)")
    lic_path = directory / "LICENSE.md"
    if not lic_path.is_file():
        vfile.err("candidate/LICENSE.md: missing")
    else:
        lic_text = lic_path.read_text(encoding="utf-8")
        if not lic_text.strip() or "## Source" not in lic_text or "## Terms" not in lic_text:
            vfile.err("candidate/LICENSE.md: missing source/terms sections")
        if "attribution" not in lic_text.lower():
            vfile.err("candidate/LICENSE.md: missing attribution terms")
        if "## Exclusions" not in lic_text:
            vfile.err("candidate/LICENSE.md: missing Exclusions section")
        low_lic = lic_text.lower()
        for token in RECOGNITION_EXCLUSIONS_REQUIRED:
            if token not in low_lic:
                vfile.err(f"candidate/LICENSE.md: exclusions do not name {token!r}")
        if _machine_path_hits(lic_text):
            vfile.err("candidate/LICENSE.md: machine-local path in provenance")
    english_input = None
    src = meta.get("source")
    if not isinstance(src, dict):
        vfile.err("meta.json: source must be an object")
    else:
        if src.get("public_data_only") is not True:
            vfile.err("meta.json: source.public_data_only must be true")
        if src.get("personal_text_read") is not False:
            vfile.err("meta.json: source.personal_text_read must be false")
        inputs = src.get("inputs")
        english_input = None
        if not isinstance(inputs, list) or not inputs:
            vfile.err("meta.json: source.inputs must be a non-empty list")
        else:
            for i, inp in enumerate(inputs):
                if not isinstance(inp, dict):
                    vfile.err(f"meta.json: source.inputs[{i}] must be an object")
                    continue
                loc = inp.get("source")
                if not isinstance(loc, str) or not loc.strip():
                    vfile.err(f"meta.json: source.inputs[{i}] needs logical source id")
                elif _machine_path_hits(loc):
                    vfile.err(f"meta.json: source.inputs[{i}] source is a machine path")
                if inp.get("source") == ENGLISH_DICT_SOURCE:
                    english_input = inp
                sha = inp.get("sha256")
                if not isinstance(sha, str) or not re.fullmatch(r"[0-9a-f]{64}", sha):
                    vfile.err(f"meta.json: source.inputs[{i}] needs 64-hex sha256")
                for fname in ("source", "format", "role", "attribution"):
                    fv = inp.get(fname)
                    if isinstance(fv, str) and _machine_path_hits(fv):
                        vfile.err(f"meta.json: source.inputs[{i}].{fname} is a machine path")
        excl = src.get("exclusions")
        if not isinstance(excl, list) or not excl or not all(
                isinstance(x, str) and x.strip() for x in excl):
            vfile.err("meta.json: source.exclusions must be a non-empty string list")
        else:
            joined = " ".join(excl).lower()
            for token in RECOGNITION_EXCLUSIONS_REQUIRED:
                if token not in joined:
                    vfile.err(f"meta.json: source.exclusions does not name {token!r}")
        note = src.get("source_note")
        if not isinstance(note, str) or not note.strip():
            vfile.err("meta.json: source.source_note must be non-empty")
        else:
            low_note = note.lower()
            for token in RECOGNITION_EXCLUSIONS_REQUIRED:
                if token not in low_note:
                    vfile.err(f"meta.json: source.source_note does not name {token!r}")
    method = meta.get("method")
    rec_method = method.get("recognition") if isinstance(method, dict) else None
    rec_files = rec_method.get("files") if isinstance(rec_method, dict) else None
    if not isinstance(rec_files, dict):
        vfile.err("meta.json: method.recognition.files missing (per-file schema/model version)")
    else:
        for name, (schema, version) in RECOGNITION_FILE_SCHEMAS.items():
            info = rec_files.get(name)
            if not isinstance(info, dict):
                vfile.err(f"meta.json: method.recognition.files missing {name}")
                continue
            want_version = version
            if name == "recognize-latin.bin":
                want_version = 2 if target_shape else 1
            if info.get("schema") != schema or info.get("version") != want_version:
                vfile.err(f"meta.json: {name} schema/version mismatch")
            if info.get("model_version") != meta.get("model_version"):
                vfile.err(f"meta.json: {name} model_version does not match meta.model_version")
    lic_obj = meta.get("licence")
    if not isinstance(lic_obj, dict):
        vfile.err("meta.json: licence must be an object")
    else:
        if lic_obj.get("redistributable") is not True:
            vfile.err("meta.json: licence.redistributable must be true")
        if not isinstance(lic_obj.get("terms"), str) or not lic_obj["terms"].strip():
            vfile.err("meta.json: licence.terms must be non-empty")
        if not isinstance(lic_obj.get("gate"), str) or not lic_obj["gate"].strip():
            vfile.err("meta.json: licence.gate must be non-empty")
    if not isinstance(meta.get("does_not_represent"), list) or not meta["does_not_represent"]:
        vfile.err("meta.json: does_not_represent must be a non-empty list")

    # ---- lexicon.bin ----
    vfile.data = "candidate/lexicon.bin"
    lex_path = directory / "lexicon.bin"
    if not lex_path.is_file():
        vfile.err("missing lexicon.bin")
        return
    try:
        b = _read_bin(lex_path)
        if len(b) < 8 or b[:8] != b"HMLEX001":
            raise ValueError("bad magic")
        off = 8
        ver_v = _u32(b, off); off += 4
        if ver_v != 1:
            raise ValueError(f"unsupported version {ver_v}")
        nw = _u32(b, off); off += 4
        total = _u64(b, off); off += 8
        if nw == 0 or nw > 5000000:
            raise ValueError("bad word count")
        words = []
        freqs = []
        for i in range(nw):
            ln = _u32(b, off); off += 4
            if ln == 0 or off + ln + 4 > len(b):
                raise ValueError(f"word[{i}] truncated")
            try:
                w = b[off:off + ln].decode("utf-8")
            except UnicodeDecodeError as e:
                raise ValueError(f"word[{i}] bad utf-8: {e}")
            off += ln
            f = _u32(b, off); off += 4
            if f == 0:
                raise ValueError(f"word[{i}] frequency must be positive")
            if not re.fullmatch(r"[\uac00-\ud7a3]+", w):
                raise ValueError(f"word[{i}] {w!r} is not Hangul syllables")
            if unicodedata.normalize("NFC", w) != w:
                raise ValueError(f"word[{i}] {w!r} is not NFC")
            if words and w <= words[-1]:
                raise ValueError(f"word[{i}] {w!r} not sorted/unique after {words[-1]!r}")
            words.append(w); freqs.append(f)
        if total != sum(freqs):
            raise ValueError("total_freq does not equal sum of frequencies")
        ntop = _u32(b, off); off += 4
        if ntop > nw or off + 4 * ntop > len(b):
            raise ValueError("bad unigram_top")
        top = [_u32(b, off + 4 * i) for i in range(ntop)]
        off += 4 * ntop
        if any(x >= nw for x in top):
            raise ValueError("unigram_top id out of range")
        nbi = _u32(b, off); off += 4
        if nbi > 5000000:
            raise ValueError("too many bigram contexts")
        prev_prev = -1
        for i in range(nbi):
            prev = _u32(b, off); tot = _u32(b, off + 4); dist = _u32(b, off + 8); off += 12
            if prev >= nw or tot == 0 or dist == 0 or dist > nw or prev <= prev_prev:
                raise ValueError(f"bigram context[{i}] invalid/unsorted")
            prev_prev = prev
            last_w = -1
            s = 0
            for j in range(dist):
                if off + 8 > len(b):
                    raise ValueError("bigram pair truncated")
                wid = _u32(b, off); cnt = _u32(b, off + 4); off += 8
                if wid >= nw or cnt == 0 or wid <= last_w:
                    raise ValueError(f"bigram pair[{i},{j}] invalid/unsorted")
                last_w = wid; s += cnt
            if s != tot:
                raise ValueError(f"bigram context[{i}] total mismatch")
        ntri = _u32(b, off); off += 4
        if ntri > 5000000:
            raise ValueError("too many trigram contexts")
        prev_key = None
        for i in range(ntri):
            if off + 16 > len(b):
                raise ValueError("trigram header truncated")
            a = _u32(b, off); bb = _u32(b, off + 4); tot = _u32(b, off + 8); dist = _u32(b, off + 12)
            off += 16
            if a >= nw or bb >= nw or tot == 0 or dist == 0 or dist > nw:
                raise ValueError(f"trigram context[{i}] invalid")
            key = (a, bb)
            if prev_key is not None and key <= prev_key:
                raise ValueError(f"trigram context[{i}] unsorted")
            prev_key = key
            last_w = -1
            s = 0
            for j in range(dist):
                if off + 8 > len(b):
                    raise ValueError("trigram pair truncated")
                wid = _u32(b, off); cnt = _u32(b, off + 4); off += 8
                if wid >= nw or cnt == 0 or wid <= last_w:
                    raise ValueError(f"trigram pair[{i},{j}] invalid/unsorted")
                last_w = wid; s += cnt
            if s != tot:
                raise ValueError(f"trigram context[{i}] total mismatch")
        if off != len(b):
            raise ValueError("trailing bytes")
        counts_obj = meta.get("counts")
        counts: dict = counts_obj if isinstance(counts_obj, dict) else {}
        if isinstance(counts.get("words"), int) and counts["words"] != nw:
            vfile.err(f"meta counts.words {counts['words']} != lexicon words {nw}")
    except Exception as e:
        vfile.err(f"lexicon.bin: {e}")
        return

    # ---- ranking.json ----
    vfile.data = "candidate/ranking.json"
    profiles = {}
    try:
        rk = json.loads((directory / "ranking.json").read_text(encoding="utf-8"))
        if not isinstance(rk, dict) or rk.get("schema") != "hunmin.candidate-ranking/2":
            raise ValueError("bad schema")
        if not isinstance(rk.get("model_version"), str) or not rk.get("model_version"):
            raise ValueError("model_version must be a non-empty string")
        if rk.get("model_version") != meta.get("model_version"):
            vfile.err("ranking.json: model_version does not match meta.model_version")
        profs = rk.get("profiles")
        if not isinstance(profs, list) or not profs:
            raise ValueError("profiles must be a non-empty list")
        for i, p in enumerate(profs):
            if not isinstance(p, dict):
                raise ValueError(f"profile[{i}] must be object")
            surf = p.get("surface"); lay = p.get("layout"); kind = p.get("kind")
            script = p.get("script", "hangul")
            if surf not in ("physical", "onscreen"):
                raise ValueError(f"profile[{i}] bad surface {surf!r}")
            if kind not in ("completion", "correction"):
                raise ValueError(f"profile[{i}] bad kind {kind!r}")
            if script not in ("hangul", "latin"):
                raise ValueError(f"profile[{i}] bad script {script!r}")
            if script == "hangul":
                if lay not in layouts:
                    vfile.err(f"profile[{i}] layout {lay!r} does not exist in data/layouts")
                key = (surf, lay, kind)
            else:
                if lay is not None and lay != "":
                    raise ValueError(f"profile[{i}] Latin profile must be layout-independent")
                key = (surf, "latin", kind)
            if key in profiles:
                raise ValueError(f"duplicate profile {key}")
            sw = p.get("source_weights")
            sb = p.get("source_biases")
            if not isinstance(sw, dict) or not sw:
                raise ValueError(f"profile[{i}] source_weights missing")
            for k, v in sw.items():
                if not isinstance(v, (int, float)) or not math.isfinite(v):
                    raise ValueError(f"profile[{i}] source_weights[{k}] not finite")
            if not isinstance(sb, dict) or set(sb) != set(sw):
                raise ValueError(f"profile[{i}] source_biases must match source_weights")
            for k, v in sb.items():
                if not isinstance(v, (int, float)) or not math.isfinite(v):
                    raise ValueError(f"profile[{i}] source_biases[{k}] not finite")
            for nk in ("mixed_weight", "mixed_bias"):
                if target_shape and nk not in p:
                    raise ValueError(f"profile[{i}] missing required {nk}")
                if nk in p:
                    nv = p.get(nk)
                    if (isinstance(nv, bool) or not isinstance(nv, (int, float))
                            or not math.isfinite(nv)):
                        raise ValueError(f"profile[{i}] {nk} must be a finite number")
            if "mixed_display_min_score" in p:
                nv = p.get("mixed_display_min_score")
                if (isinstance(nv, bool) or not isinstance(nv, (int, float))
                        or not math.isfinite(nv)):
                    raise ValueError(f"profile[{i}] mixed_display_min_score must be a finite number")
            for nk in ("neutral_context", "neutral_frequency"):
                nv = p.get(nk)
                if not isinstance(nv, (int, float)) or not math.isfinite(nv):
                    raise ValueError(f"profile[{i}] {nk} not finite")
            w = p.get("weights")
            if not isinstance(w, dict) or set(w) != {"context", "frequency", "recent", "edit_cost"}:
                raise ValueError(f"profile[{i}] weights keys invalid")
            for fk, fv in w.items():
                if not isinstance(fv, (int, float)) or not math.isfinite(fv):
                    raise ValueError(f"profile[{i}] weight {fk} not finite")
            pw = p.get("provider_weights")
            if not isinstance(pw, dict) or set(pw) != {"context", "frequency", "recent", "edit_cost"}:
                raise ValueError(f"profile[{i}] provider_weights keys invalid")
            for fk, fv in pw.items():
                if not isinstance(fv, (int, float)) or not math.isfinite(fv):
                    raise ValueError(f"profile[{i}] provider weight {fk} not finite")
            bd = p.get("bounds")
            if not isinstance(bd, dict):
                raise ValueError(f"profile[{i}] missing bounds")
            for bk in CANDIDATE_BOUNDS:
                if bk not in bd or not isinstance(bd[bk], (int, float)) or not math.isfinite(bd[bk]):
                    raise ValueError(f"profile[{i}] bound {bk} missing/non-finite")
                if bd[bk] < 0:
                    raise ValueError(f"profile[{i}] bound {bk} negative")
            if not (1 <= bd["candidate_max_word_keys"] <= 64):
                raise ValueError(f"profile[{i}] candidate_max_word_keys must be in 1..64")
            if not (1 <= bd["candidate_max_variants"] <= 1048576):
                raise ValueError(f"profile[{i}] candidate_max_variants must be in 1..1048576")
            if not (0 <= bd["short_prefix_keys"] <= 3):
                raise ValueError(f"profile[{i}] short_prefix_keys must be in 0..3")
            if not (1 <= bd["prefix_top_m"] <= 4096):
                raise ValueError(f"profile[{i}] prefix_top_m must be in 1..4096")
            if not (0 <= bd["prefix_heap_extra"] <= 1024):
                raise ValueError(f"profile[{i}] prefix_heap_extra must be in 0..1024")
            if not (0 <= bd["prefix_scan_cap"] <= 100000000):
                raise ValueError(f"profile[{i}] prefix_scan_cap must be in 0..100000000")
            if not (0 <= bd["context_top_k"] <= 4096):
                raise ValueError(f"profile[{i}] context_top_k must be in 0..4096")
            if not (0 <= bd["correction_pool_cap"] <= 65536):
                raise ValueError(f"profile[{i}] correction_pool_cap must be in 0..65536")
            if not (0 <= bd["extra_key_cost"] <= 1000):
                raise ValueError(f"profile[{i}] extra_key_cost must be in 0..1000")
            profiles[key] = p
    except Exception as e:
        vfile.err(f"ranking.json: {e}")
        return

    # ---- keys-<layout>.bin ----
    vfile.data = "candidate/"
    key_files = sorted(directory.glob("keys-*.bin"))
    key_layouts = set()
    for kp in key_files:
        layout_id = kp.name[len("keys-"):-len(".bin")]
        vfile.data = f"candidate/{kp.name}"
        key_layouts.add(layout_id)
        if layout_id not in layouts:
            vfile.err(f"layout {layout_id!r} does not exist in data/layouts")
            continue
        lkeys = layouts[layout_id]
        try:
            kb = _read_bin(kp)
            magic = kb[:8]
            if magic not in (b"HMKEY001", b"HMKEY002"):
                raise ValueError("bad magic")
            off = 8
            ver_k = _u32(kb, off); off += 4
            if magic == b"HMKEY001":
                if ver_k != 1:
                    raise ValueError(f"unsupported version {ver_k}")
                nbase_k = None
            else:
                if ver_k != 2:
                    raise ValueError(f"unsupported version {ver_k}")
            lid_len = _u32(kb, off); off += 4
            if off + lid_len > len(kb):
                raise ValueError("layout id truncated")
            lid = kb[off:off + lid_len].decode("utf-8"); off += lid_len
            if lid != layout_id:
                raise ValueError(f"header layout {lid!r} != filename")
            if magic == b"HMKEY002":
                n, nbase_k, spk, ptm = struct.unpack_from("<IIII", kb, off); off += 16
                if nbase_k != nw:
                    raise ValueError("HMKEY002 nbase does not match lexicon words")
                max_wid = nw + nderv if 'nderv' in locals() else 5000000
                if n == 0 or n > 250000:
                    raise ValueError(f"bad entry count {n} (cap 250000)")
                if len(kb) > 10 * 1024 * 1024:
                    raise ValueError("key index exceeds 10 MiB cap")
            else:
                n, spk, ptm = struct.unpack_from("<III", kb, off); off += 12
                if n == 0 or n > nw:
                    raise ValueError(f"bad entry count {n}")
            entries = []
            seen_words = set()
            prev_key = None
            for i in range(n):
                if off + 1 > len(kb):
                    raise ValueError(f"entry[{i}] truncated")
                kl = kb[off]; off += 1
                if kl == 0 or kl > 64 or off + kl + 4 > len(kb):
                    raise ValueError(f"entry[{i}] bad key length {kl}")
                key = bytes(kb[off:off + kl]); off += kl
                wid = _u32(kb, off); off += 4
                if magic == b"HMKEY002":
                    if wid >= nw + 30000:
                        raise ValueError(f"entry[{i}] word_id {wid} out of range")
                elif wid >= nw:
                    raise ValueError(f"entry[{i}] word_id {wid} out of range")
                if wid in seen_words:
                    raise ValueError(f"entry[{i}] duplicate word_id {wid}")
                seen_words.add(wid)
                if prev_key is not None and key <= prev_key:
                    raise ValueError(f"entry[{i}] key bytes not sorted/unique")
                prev_key = key
                for tok in key:
                    base = chr(tok & 0x7F)
                    if not ((base.islower() and base.isalpha()) or base.isdigit() or base in CANDIDATE_US_BASE):
                        raise ValueError(f"entry[{i}] token byte 0x{tok:02x} not a schema key id")
                    if base not in lkeys:
                        raise ValueError(f"entry[{i}] token base {base!r} not in layout keys")
                entries.append((key, wid))
            nshort = _u32(kb, off); off += 4
            if nshort > 5000:
                raise ValueError("too many short prefix lists")
            prev_list = None
            for i in range(nshort):
                if off + 1 > len(kb):
                    raise ValueError("short list truncated")
                plen = kb[off]; off += 1
                if plen > spk or off + plen + 4 > len(kb):
                    raise ValueError(f"short list[{i}] bad prefix length")
                pref = bytes(kb[off:off + plen]); off += plen
                cnt = _u32(kb, off); off += 4
                if cnt > n or off + 4 * cnt > len(kb):
                    raise ValueError(f"short list[{i}] bad count")
                idxs = [_u32(kb, off + 4 * j) for j in range(cnt)]
                off += 4 * cnt
                if prev_list is not None and (plen, pref) <= prev_list:
                    raise ValueError(f"short list[{i}] unsorted/duplicate")
                prev_list = (plen, pref)
                for idx in idxs:
                    if idx >= n:
                        raise ValueError(f"short list[{i}] index out of range")
                    if entries[idx][0][:plen] != pref:
                        raise ValueError(f"short list[{i}] index prefix mismatch")
            if off != len(kb):
                raise ValueError("trailing bytes")
        except Exception as e:
            vfile.err(f"{kp.name}: {e}")

    # ---- error-<surface>-<layout>.json ----
    error_pairs = set()
    for ep in sorted(directory.glob("error-*.json")):
        stem = ep.name[len("error-"):-len(".json")]
        surface, _, layout_id = stem.partition("-")
        vfile.data = f"candidate/{ep.name}"
        if surface not in ("physical", "onscreen"):
            vfile.err(f"bad surface in filename {ep.name}")
            continue
        if layout_id not in layouts:
            vfile.err(f"layout {layout_id!r} does not exist in data/layouts")
            continue
        lkeys = layouts[layout_id]
        try:
            ed = json.loads(ep.read_text(encoding="utf-8"))
            if not isinstance(ed, dict) or ed.get("schema") != "hunmin.candidate-error/1":
                raise ValueError("bad schema")
            ident = ed.get("identity")
            if not isinstance(ident, dict) or ident.get("surface") != surface or ident.get("layout") != layout_id:
                raise ValueError("identity surface/layout mismatch")
            thr = ident.get("threshold")
            if not isinstance(thr, (int, float)) or not math.isfinite(thr) or thr <= 0:
                raise ValueError("identity.threshold must be positive finite")
            if not isinstance(ident.get("model_version"), str) or not ident.get("model_version"):
                raise ValueError("identity.model_version must be non-empty string")
            if ident.get("model_version") != meta.get("model_version"):
                vfile.err(f"{ep.name}: identity.model_version does not match meta.model_version")
            alpha = ed.get("alphabet")
            if not isinstance(alpha, list) or not alpha:
                raise ValueError("alphabet must be a non-empty list")
            alpha_toks = set()
            for a in alpha:
                tok = _cand_token(a, lkeys)
                if tok is None:
                    raise ValueError(f"alphabet token {a!r} is not canonical/present in layout")
                if tok in alpha_toks:
                    raise ValueError(f"duplicate alphabet token {a!r}")
                alpha_toks.add(tok)
            classes = ed.get("error_classes")
            if not isinstance(classes, dict):
                raise ValueError("error_classes missing")
            for cname in CANDIDATE_CLASSES:
                c = classes.get(cname)
                if not isinstance(c, dict):
                    raise ValueError(f"error class {cname!r} missing")
                if not isinstance(c.get("enabled"), bool):
                    raise ValueError(f"class {cname} enabled must be bool")
                cost = c.get("cost"); prior = c.get("prior")
                if not isinstance(cost, (int, float)) or not math.isfinite(cost) or cost < 0:
                    raise ValueError(f"class {cname} cost invalid")
                if not isinstance(prior, (int, float)) or not math.isfinite(prior) or prior <= 0:
                    raise ValueError(f"class {cname} prior invalid")
            rare = ed.get("rare_key_recall")
            if not isinstance(rare, dict):
                raise ValueError("rare_key_recall missing")
            rkeys = rare.get("rare_keys")
            if not isinstance(rkeys, list):
                raise ValueError("rare_keys must be a list")
            rset = set()
            for r in rkeys:
                tok = _cand_token(r, lkeys)
                if tok is None or tok not in alpha_toks:
                    raise ValueError(f"rare key {r!r} invalid or not in alphabet")
                if tok in rset:
                    raise ValueError(f"duplicate rare key {r!r}")
                rset.add(tok)
            qn = math.ceil(0.25 * len(alpha_toks))
            if len(rset) != qn:
                vfile.err(f"rare_keys count {len(rset)} != ceil(25% of {len(alpha_toks)}) = {qn}")
            rw = rare.get("replacement_weights")
            if rw is not None:
                if not isinstance(rw, dict) or not rw:
                    raise ValueError("rare_key_recall.replacement_weights must be a non-empty object")
                for rk, rv in rw.items():
                    tok = _cand_token(rk, lkeys)
                    if tok is None or tok not in alpha_toks:
                        raise ValueError(f"replacement_weights token {rk!r} invalid or not in alphabet")
                    if not isinstance(rv, (int, float)) or not math.isfinite(rv) or rv < 0:
                        raise ValueError(f"replacement_weights[{rk!r}] must be finite non-negative")
            rare_counts_obj = rare.get("counts")
            rcounts: dict = rare_counts_obj if isinstance(rare_counts_obj, dict) else {}
            if rcounts:
                ranked = sorted(alpha_toks, key=lambda t: (
                    rcounts.get(("" if t < 0x80 else "") + chr(t & 0x7F) + (".shift" if t & 0x80 else ""), 0),
                    chr(t & 0x7F) + (".shift" if t & 0x80 else "")))
                # only check membership when every alphabet token has a count
                if all((chr(t & 0x7F) + (".shift" if t & 0x80 else "")) in rcounts for t in alpha_toks):
                    want = set(ranked[:qn])
                    if want != rset:
                        vfile.err("rare_keys do not match the lowest quantile by counts")
            adj = ed.get("adjacency")
            if not isinstance(adj, list):
                raise ValueError("adjacency must be a list")
            edges = {}
            for row in adj:
                if not isinstance(row, dict):
                    raise ValueError("adjacency row must be object")
                a, b = row.get("a"), row.get("b")
                cost = row.get("cost")
                live = row.get("live", True)
                if not isinstance(live, bool):
                    raise ValueError("adjacency live must be bool")
                if not isinstance(cost, (int, float)) or not math.isfinite(cost) or cost < 0:
                    raise ValueError(f"adjacency cost invalid for {a!r}/{b!r}")
                if not live:
                    continue
                ta = _cand_token(a, lkeys); tb = _cand_token(b, lkeys)
                if ta is None or tb is None:
                    raise ValueError(f"adjacency token live pair {a!r}/{b!r} invalid")
                if ta not in alpha_toks or tb not in alpha_toks:
                    raise ValueError(f"adjacency token {a!r}/{b!r} not in alphabet")
                if ta == tb:
                    raise ValueError("adjacency self-pair")
                key = (ta, tb)
                if key in edges and abs(edges[key] - cost) > 1e-6:
                    raise ValueError(f"conflicting adjacency cost for {a!r}/{b!r}")
                edges[key] = float(cost)
            for (ta, tb), c in edges.items():
                rev = edges.get((tb, ta))
                if rev is None:
                    raise ValueError(f"adjacency not symmetric for 0x{ta:02x}/0x{tb:02x}")
                if abs(rev - c) > 1e-6:
                    raise ValueError(f"adjacency asymmetric cost for 0x{ta:02x}/0x{tb:02x}")
            ev = ed.get("evaluation_only")
            if ev is not None:
                if not isinstance(ev, list):
                    raise ValueError("evaluation_only must be a list")
                for row in ev:
                    if not isinstance(row, dict) or row.get("live") is not False:
                        raise ValueError("evaluation_only rows must set live:false")
                    _cand_token(row.get("a"), lkeys, allow_space_eval=True)
                    _cand_token(row.get("b"), lkeys, allow_space_eval=True)
            error_pairs.add((surface, layout_id))
        except Exception as e:
            vfile.err(f"{ep.name}: {e}")

    # ---- shared recognition files (#482) ----
    derived_words = {}
    derived_path = directory / "derived-ko.bin"
    vfile.data = "candidate/derived-ko.bin"
    if not derived_path.is_file():
        vfile.err("missing derived-ko.bin")
    else:
        try:
            db = _read_bin(derived_path)
            if len(db) < 8 or db[:8] != b"HMRDK001":
                raise ValueError("bad magic")
            off = 8
            dver = _u32(db, off); off += 4
            if dver != 1:
                raise ValueError(f"unsupported version {dver}")
            nbase = _u32(db, off); off += 4
            nderv = _u32(db, off); off += 4
            nlay = _u32(db, off); off += 4
            if nbase != nw:
                raise ValueError("derived nbase does not equal lexicon word count")
            if nderv > 30000:
                raise ValueError("derived forms exceed 30000 cap")
            if nbase + nderv > 250000:
                raise ValueError("base+derived word table exceeds 250000 cap")
            if nlay > 32:
                raise ValueError("too many layout replay hashes")
            lhashes = {}
            for _ in range(nlay):
                ll = struct.unpack_from("<H", db, off)[0]; off += 2
                lid = db[off:off + ll].decode("utf-8"); off += ll
                hv = struct.unpack_from("<Q", db, off)[0]; off += 8
                lhashes[lid] = hv
            dcap = _u32(db, off); off += 4
            if dcap > 30000:
                raise ValueError("derived file cap exceeds 30000")
            prev = None
            ids = []
            for i in range(nderv):
                gid = _u32(db, off); off += 4
                tl = struct.unpack_from("<H", db, off)[0]; off += 2
                text = db[off:off + tl].decode("utf-8"); off += tl
                src = db[off]; off += 1
                stem, freq = struct.unpack_from("<II", db, off); off += 8
                if gid != nbase + i:
                    raise ValueError(f"derived[{i}] global_id not contiguous")
                if not re.fullmatch(r"[\uac00-\ud7a3]+", text) or unicodedata.normalize("NFC", text) != text:
                    raise ValueError(f"derived[{i}] not NFC Hangul")
                if prev is not None and text <= prev:
                    raise ValueError(f"derived[{i}] not sorted/unique")
                prev = text
                if src != 0:
                    raise ValueError(f"derived[{i}] unknown source tag {src}")
                if stem >= nbase:
                    raise ValueError(f"derived[{i}] stem_word_id out of range")
                if freq == 0:
                    raise ValueError(f"derived[{i}] frequency must be positive")
                derived_words[gid] = text
                ids.append((text, gid))
            if off != len(db):
                raise ValueError("trailing bytes")
            counts_obj = meta.get("counts")
            rc = counts_obj.get("recognition") if isinstance(counts_obj, dict) else None
            if isinstance(rc, dict):
                if rc.get("derived_forms") != nderv or rc.get("base_words") != nw:
                    vfile.err("meta.json counts.recognition does not match derived-ko.bin")
            for lid, hv in lhashes.items():
                if lid not in layouts:
                    vfile.err(f"derived replay hash layout {lid!r} not in data/layouts")
        except Exception as e:
            vfile.err(f"derived-ko.bin: {e}")
    rules_path = directory / "recognize-rules.json"
    vfile.data = "candidate/recognize-rules.json"
    mixed_rules_present = False
    mixed_rules_mask = 0
    if not rules_path.is_file():
        vfile.err("missing recognize-rules.json")
    else:
        try:
            rl = json.loads(rules_path.read_text(encoding="utf-8"))
            if not isinstance(rl, dict) or rl.get("schema") != "hunmin.candidate-recognize-rules/1" or rl.get("version") != 1:
                raise ValueError("bad schema/version")
            for grp in ("latin", "korean", "user_dictionary"):
                if not isinstance(rl.get(grp), dict):
                    raise ValueError(f"missing {grp} group")
            lat = rl["latin"]
            for bk in ("word_min_len", "word_max_len", "command_min_len", "command_max_len",
                       "symbol_suffix_min_len", "symbol_suffix_max_len", "compound_min_part_len",
                       "compound_max_parts", "compound_max_len", "compound_prefix_splits",
                       "compound_prefix_candidates", "edit_max_edits", "prefix_scan_cap",
                       "prefix_top_m", "correction_pool_cap"):
                v = lat.get(bk)
                if not isinstance(v, int) or isinstance(v, bool) or v < 0:
                    raise ValueError(f"latin.{bk} must be a non-negative integer")
            if not isinstance(lat.get("symbol_prefixes"), list) or not all(
                    isinstance(x, str) and len(x) == 1 for x in lat["symbol_prefixes"]):
                raise ValueError("latin.symbol_prefixes invalid")
            if not isinstance(lat.get("symbol_suffix_classes"), list) or not lat["symbol_suffix_classes"]:
                raise ValueError("latin.symbol_suffix_classes invalid")
            if not isinstance(lat.get("edit_alphabet"), str) or not lat["edit_alphabet"].isascii():
                raise ValueError("latin.edit_alphabet invalid")
            if lat.get("word_shape") != RECOGNIZE_WORD_SHAPE:
                raise ValueError("latin.word_shape is not the supported word shape")
            if lat.get("command_shape") != RECOGNIZE_COMMAND_SHAPE:
                raise ValueError("latin.command_shape is not the supported command shape")
            ko = rl["korean"]
            for bk in ("max_ending_len", "max_attachments", "min_stem_len", "max_word_len"):
                v = ko.get(bk)
                if not isinstance(v, int) or isinstance(v, bool) or v < 0:
                    raise ValueError(f"korean.{bk} must be a non-negative integer")
            conds = ko.get("conditions")
            if conds != RECOGNIZE_CONDITIONS:
                raise ValueError("korean.conditions not the declared vocabulary")
            contr = ko.get("contractions")
            if contr is not None:
                if not isinstance(contr, list) or not all(
                        isinstance(x, str) and x in RECOGNIZE_CONTRACTIONS for x in contr):
                    raise ValueError("korean.contractions not the declared vocabulary")
                if len(contr) != len(set(contr)):
                    raise ValueError("korean.contractions has duplicate entries")
            seg = ko.get("segmentation")
            if seg is not None:
                if not isinstance(seg, dict):
                    raise ValueError("korean.segmentation must be an object")
                for bk, lo, hi in (("max_segments", 2, 8),
                                   ("min_segment_len", 1, 16),
                                   ("min_total_len", 2, 128),
                                   ("max_work", 1, 10000)):
                    v = seg.get(bk)
                    if not isinstance(v, int) or isinstance(v, bool) or v < lo or v > hi:
                        raise ValueError(f"korean.segmentation.{bk} must be an integer in [{lo},{hi}]")
            ud = rl["user_dictionary"]
            for bk in ("max_line_bytes", "max_file_bytes", "max_entries", "prefix_scan_cap"):
                v = ud.get(bk)
                if not isinstance(v, int) or isinstance(v, bool) or v <= 0:
                    raise ValueError(f"user_dictionary.{bk} must be positive integer")
            if ud["max_line_bytes"] > 256 or ud["max_file_bytes"] > 1048576 or ud["max_entries"] > 20000:
                raise ValueError("user_dictionary caps exceed the schema limits")
            mixed = rl.get("mixed")
            if mixed is not None:
                if not isinstance(mixed, dict):
                    raise ValueError("mixed must be an object")
                classes = mixed.get("particle_attachment_classes")
                if not isinstance(classes, list) or not classes:
                    raise ValueError("mixed.particle_attachment_classes must be a non-empty list")
                seen_cls = set()
                cmask = 0
                for c in classes:
                    if not isinstance(c, str) or c not in MIXED_CLASS_BITS:
                        raise ValueError(f"mixed.particle_attachment_classes unknown value {c!r}")
                    if c in seen_cls:
                        raise ValueError(f"mixed.particle_attachment_classes duplicate {c!r}")
                    seen_cls.add(c)
                    cmask |= MIXED_CLASS_BITS[c]
                if cmask == 0:
                    raise ValueError("mixed.particle_attachment_classes yields zero mask")
                sources = mixed.get("stem_sources")
                if not isinstance(sources, list) or not sources:
                    raise ValueError("mixed.stem_sources must be a non-empty list")
                seen_src = set()
                for s in sources:
                    if not isinstance(s, str) or s not in MIXED_STEM_SOURCES:
                        raise ValueError(f"mixed.stem_sources unknown value {s!r}")
                    if s in seen_src:
                        raise ValueError(f"mixed.stem_sources duplicate {s!r}")
                    seen_src.add(s)
                for bk, lo, hi in (("min_stem_len", 1, 48),
                                   ("max_splits", 1, 64),
                                   ("max_suffix_keys", 1, 32),
                                   ("max_candidates", 1, 8)):
                    v = mixed.get(bk)
                    if not isinstance(v, int) or isinstance(v, bool) or v < lo or v > hi:
                        raise ValueError(f"mixed.{bk} must be an integer in [{lo},{hi}]")
                for bk, lo, hi in (("min_typed_keys", 1, 64),
                                   ("deferred_max_splits_per_call", 1, 64)):
                    if target_shape and bk not in mixed:
                        raise ValueError(f"mixed.{bk} is required for candidate/3 shape")
                    if bk in mixed:
                        v = mixed.get(bk)
                        if not isinstance(v, int) or isinstance(v, bool) or v < lo or v > hi:
                            raise ValueError(f"mixed.{bk} must be an integer in [{lo},{hi}]")
                if "suppress_when_whole_recognized" in mixed:
                    if not isinstance(mixed.get("suppress_when_whole_recognized"), bool):
                        raise ValueError("mixed.suppress_when_whole_recognized must be a boolean")
                    if target_shape:
                        raise ValueError("mixed.suppress_when_whole_recognized must be omitted in candidate/3")
                mixed_rules_present = True
                mixed_rules_mask = cmask
            elif target_shape:
                raise ValueError("mixed is required for candidate/3 shape")
        except Exception as e:
            vfile.err(f"recognize-rules.json: {e}")

    def _check_rec_bin(name, magic, header_fields, entry_kind, expected_version=1):
        fp = directory / name
        vfile.data = f"candidate/{name}"
        if not fp.is_file():
            vfile.err(f"missing {name}")
            return None
        try:
            rb = _read_bin(fp)
            if len(rb) > 8 * 1024 * 1024:
                raise ValueError("file exceeds 8 MiB recognition cap")
            if len(rb) < 8 or rb[:8] != magic:
                raise ValueError("bad magic")
            off = 8
            vals = []
            for _ in range(header_fields):
                vals.append(_u32(rb, off)); off += 4
            if vals[0] != expected_version:
                raise ValueError(f"unsupported/mismatched version {vals[0]} (expected {expected_version})")
            return rb, off, vals
        except Exception as e:
            vfile.err(f"{name}: {e}")
            return None

    res = _check_rec_bin("recognize-latin.bin", b"HMLAT001", 3, "latin",
                         expected_version=2 if target_shape else 1)
    if res:
        try:
            rb, off, vals = res
            n, cap = vals[1], vals[2]
            if cap > 500000 or n > cap:
                raise ValueError("entry cap exceeded")
            en_words = None
            en_sha = None
            if target_shape:
                en_path = data_root / "modes" / "en-US.json"
                if not en_path.is_file():
                    en_path = (Path(__file__).resolve().parent.parent /
                               "libhunmin" / "data" / "modes" / "en-US.json")
                if not en_path.is_file():
                    raise ValueError("committed modes/en-US.json unavailable for target shape")
                en_bytes = en_path.read_bytes()
                en_sha = hashlib.sha256(en_bytes).hexdigest()
                try:
                    en_list = json.loads(en_bytes.decode("utf-8"))
                except Exception as e:
                    raise ValueError(f"malformed en-US dictionary: {e}")
                word_re = re.compile(r"[a-z]+(?:['-][a-z]+)*")
                if (not isinstance(en_list, list) or not en_list or
                        not all(isinstance(w, str) and bool(w) and w.isascii() and
                                word_re.fullmatch(w) for w in en_list)):
                    raise ValueError("malformed en-US dictionary shape")
                if any(a >= b for a, b in zip(en_list, en_list[1:])):
                    raise ValueError("en-US dictionary is not sorted/unique")
                en_words = set(en_list)
            prev = None
            atomic_count = 0
            for i in range(n):
                ln = struct.unpack_from("<H", rb, off)[0]; off += 2
                if ln == 0 or off + ln + 5 > len(rb):
                    raise ValueError(f"entry[{i}] truncated")
                text = rb[off:off + ln].decode("ascii"); off += ln
                count = _u32(rb, off); off += 4
                classes = rb[off]; off += 1
                if not re.fullmatch(r"[a-z]+(?:['-][a-z]+)*|[a-z][a-z0-9._+-]*", text):
                    raise ValueError(f"entry[{i}] {text!r} out of Latin shape")
                if not target_shape:
                    if count == 0 or classes == 0 or (classes & ~0x03):
                        raise ValueError(f"entry[{i}] bad count/classes")
                else:
                    if count == 0:
                        raise ValueError(f"entry[{i}] bad count")
                    if (classes & ~0x07) or not (classes & 0x03):
                        raise ValueError(f"entry[{i}] bad v2 classes 0x{classes:02x}")
                    if classes & 0x04:
                        atomic_count += 1
                        if en_words is not None and text in en_words:
                            raise ValueError(f"entry[{i}] {text!r} atomic but present in en-US")
                if prev is not None and text <= prev:
                    raise ValueError(f"entry[{i}] not sorted/unique")
                prev = text
            if off != len(rb):
                raise ValueError("trailing bytes")
            rc = meta.get("counts", {}).get("recognition") if isinstance(meta.get("counts"), dict) else None
            if isinstance(rc, dict):
                if "latin_entries" in rc:
                    got = rc.get("latin_entries")
                    if not isinstance(got, int) or isinstance(got, bool) or got != n:
                        vfile.err(f"meta.json counts.recognition.latin_entries {got!r} != {n}")
                if target_shape:
                    got = rc.get("latin_entries")
                    if not isinstance(got, int) or isinstance(got, bool):
                        vfile.err("meta.json counts.recognition.latin_entries missing for target")
                    got = rc.get("latin_atomic_entries")
                    if not isinstance(got, int) or isinstance(got, bool) or got != atomic_count:
                        vfile.err(f"meta.json counts.recognition.latin_atomic_entries {got!r} != {atomic_count}")
            elif target_shape:
                vfile.err("meta.json counts.recognition missing for target")
            if target_shape:
                if not isinstance(english_input, dict):
                    vfile.err("meta.json source.inputs missing explicit hunmin-en-us en-US provenance entry")
                else:
                    if english_input.get("source") != ENGLISH_DICT_SOURCE:
                        vfile.err("meta.json hunmin-en-us source logical id mismatch")
                    if english_input.get("role") != ENGLISH_DICT_ROLE:
                        vfile.err("meta.json hunmin-en-us provenance role mismatch")
                    if english_input.get("format") != ENGLISH_DICT_FORMAT:
                        vfile.err("meta.json hunmin-en-us provenance format mismatch")
                    if not isinstance(english_input.get("attribution"), str) or not english_input.get("attribution"):
                        vfile.err("meta.json hunmin-en-us provenance attribution pointer missing")
                    if english_input.get("sha256") != en_sha:
                        vfile.err("meta.json hunmin-en-us provenance sha256 does not match committed modes/en-US.json")
        except Exception as e:
            vfile.err(f"recognize-latin.bin: {e}")
    res = _check_rec_bin("recognize-ko.bin", b"HMRKO001", 4, "ko")
    if res:
        try:
            rb, off, vals = res
            nforms, nend, cap = vals[1], vals[2], vals[3]
            if cap > 500000 or nforms + nend > cap:
                raise ValueError("entry cap exceeded")
            prev = None
            for i in range(nforms):
                ln = struct.unpack_from("<H", rb, off)[0]; off += 2
                if ln == 0 or off + ln + 6 > len(rb):
                    raise ValueError(f"form[{i}] truncated")
                text = rb[off:off + ln].decode("utf-8"); off += ln
                count = _u32(rb, off); off += 4
                cls = rb[off]; off += 1
                flags = rb[off]; off += 1
                if not re.fullmatch(r"[\uac00-\ud7a3]+", text) or unicodedata.normalize("NFC", text) != text:
                    raise ValueError(f"form[{i}] not NFC Hangul syllable")
                if count == 0 or cls == 0 or cls & ~0x1f or flags not in (1, 2, 3):
                    raise ValueError(f"form[{i}] bad count/class/flags")
                if prev is not None and text <= prev:
                    raise ValueError(f"form[{i}] not sorted/unique")
                prev = text
            prev = None
            end_rows = []
            for i in range(nend):
                ln = struct.unpack_from("<H", rb, off)[0]; off += 2
                if ln == 0 or off + ln + 6 > len(rb):
                    raise ValueError(f"ending[{i}] truncated")
                text = rb[off:off + ln].decode("utf-8"); off += ln
                count = _u32(rb, off); off += 4
                allow = rb[off]; off += 1
                cond = rb[off]; off += 1
                if not re.fullmatch(r"[\uac00-\ud7a3]+", text) or unicodedata.normalize("NFC", text) != text:
                    raise ValueError(f"ending[{i}] not NFC Hangul syllable")
                if count == 0 or allow == 0 or allow & ~0x1f or cond >= len(RECOGNIZE_CONDITIONS):
                    raise ValueError(f"ending[{i}] bad count/allow/condition")
                if allow not in (1, 6, 9):
                    raise ValueError(
                        f"ending[{i}] allow mask 0x{allow:02x} outside the classification contract {{1,6,9}}")
                key = (text, allow, cond)
                if prev is not None and key <= prev:
                    raise ValueError(f"ending[{i}] not sorted/unique")
                prev = key
                end_rows.append((text, count, allow, cond))
            if off != len(rb):
                raise ValueError("trailing bytes")
            rc = meta.get("counts", {}).get("recognition") if isinstance(meta.get("counts"), dict) else None
            if isinstance(rc, dict):
                if rc.get("ko_forms") != nforms or rc.get("ko_endings") != nend:
                    vfile.err("meta.json counts.recognition does not match recognize-ko.bin")
            if mixed_rules_present or nend > 0:
                n_particles = sum(1 for _t, _c, a, _d in end_rows if a == 1)
                n_verbal = sum(1 for _t, _c, a, _d in end_rows if a == 6)
                n_suffix = sum(1 for _t, _c, a, _d in end_rows if a == 9)
                if not isinstance(rc, dict):
                    vfile.err("meta.json counts.recognition missing for mixed/ending data")
                else:
                    for field, want in (("ko_particles", n_particles),
                                        ("ko_verbal_endings", n_verbal),
                                        ("ko_suffixes", n_suffix),
                                        ("ko_endings", nend)):
                        got = rc.get(field)
                        if not isinstance(got, int) or isinstance(got, bool) or got != want:
                            vfile.err(f"meta.json counts.recognition.{field} {got!r} != {want}")
                    if (n_particles + n_verbal + n_suffix) != nend:
                        vfile.err("recognize-ko.bin classification counts do not sum to ko_endings")
                method_rec = meta.get("method", {}).get("recognition") if isinstance(meta.get("method"), dict) else None
                mx = method_rec.get("mixed") if isinstance(method_rec, dict) else None
                consts = MIXED_META_TARGET_CONSTANTS if target_shape else MIXED_META_CONSTANTS
                if not isinstance(mx, dict):
                    vfile.err("meta.json method.recognition.mixed missing for mixed/ending data")
                else:
                    want_keys = set(consts) | {"rules_sha256", "ranking_sha256"}
                    if set(mx.keys()) != want_keys:
                        shape_n = "six" if target_shape else "five"
                        vfile.err(f"meta.json method.recognition.mixed must have exactly the {shape_n} #339 fields")
                    else:
                        for k, want in consts.items():
                            if mx.get(k) != want:
                                vfile.err(f"meta.json method.recognition.mixed.{k} constant mismatch")
                        for k, fname in (("rules_sha256", "recognize-rules.json"),
                                         ("ranking_sha256", "ranking.json")):
                            got = mx.get(k)
                            if not isinstance(got, str) or not re.fullmatch(r"[0-9a-f]{64}", got):
                                vfile.err(f"meta.json method.recognition.mixed.{k} not 64-hex")
                            elif got != hashlib.sha256((directory / fname).read_bytes()).hexdigest():
                                vfile.err(f"meta.json method.recognition.mixed.{k} does not match {fname}")
            if mixed_rules_present:
                if not any(a != 0 and (a & ~mixed_rules_mask) == 0
                           for _t, _c, a, _d in end_rows):
                    vfile.err("recognize-rules.json: mixed declaration has no matching ending/particle rows in recognize-ko.bin")
        except Exception as e:
            vfile.err(f"recognize-ko.bin: {e}")

    # every served (surface, layout) has both kind profiles, and every layout
    # index has a matching error model for at least one surface
    for (surface, layout_id) in sorted(error_pairs):
        for kind in ("completion", "correction"):
            if (surface, layout_id, kind) not in profiles:
                vfile.err(f"ranking.json missing profile ({surface}, {layout_id}, {kind})")
    for key in sorted(profiles):
        surf, lay, kind = key
        if lay == "latin":
            continue
        if (surf, lay) not in error_pairs:
            vfile.err(f"ranking profile {key} has no matching error-{surf}-{lay}.json")
    for surface in sorted({s for s, _ in error_pairs}):
        for kind in ("completion", "correction"):
            if (surface, "latin", kind) not in profiles:
                vfile.err(f"ranking.json missing Latin profile ({surface}, latin, {kind})")
    for layout_id in sorted(key_layouts):
        if not any(l == layout_id for (_, l) in error_pairs):
            vfile.err(f"keys-{layout_id}.bin has no error model (layout is not served)")


def main():
    data = Path(sys.argv[1] if len(sys.argv) > 1 else "libhunmin/data")
    vfile = V(data)
    check_terms(data, vfile)
    check_candidate(data / "candidate", vfile, data)
    compose_ids = set()
    for p in sorted((data / "compose").glob("*.json")):
        if p.name == "meta.json":
            continue  # FE14 provenance record, not a composition table
        check_compose(p, vfile, compose_ids)
    aliases = {}
    for p in sorted((data / "layouts").glob("*.json")):
        if p.name == "meta.json":
            continue  # FE14 provenance record, not a keyboard layout
        check_layout(p, aliases, compose_ids, vfile)
    for p in sorted((data / "hanja").glob("*.json")):
        check_hanja(p, vfile)
    for p in sorted((data / "idioms").glob("*.json")):
        check_idioms(p, vfile)
    for p in sorted((data / "krdict").glob("*.json")):
        check_krdict(p, vfile)
    modes = data / "modes"
    if (modes / "en-US.json").is_file():
        check_modes(modes, vfile)
    else:
        # B3 (#190) lets the dictionary ship as its own package, so an absent
        # word list is a warning and not a red gate; what must not happen is a
        # silent skip, which is why the summary line counts it.
        vfile.warnings.append("modes/: no english word list in this tree "
                              "(B3 allows it to ship separately); nothing linted")
    for w in vfile.warnings:
        print(f"warn: {w}", file=sys.stderr)
    for e in vfile.errors:
        print(f"error: {e}", file=sys.stderr)
    print(f"hunmin-doctor: {len(vfile.errors)} errors, {len(vfile.warnings)} warnings")
    sys.exit(1 if vfile.errors else 0)


if __name__ == "__main__":
    main()
