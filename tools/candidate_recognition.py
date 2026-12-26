#!/usr/bin/env python3
# SPDX-License-Identifier: LGPL-2.1-or-later
"""Recognition-data helpers for tools/build-candidate-lexicon.py (#482).

Builds the shared word-recognition files beside the FE24 candidate artifact:
recognize-rules.json, recognize-latin.bin, recognize-ko.bin and derived-ko.bin.
Source paths are accepted as CLI arguments by the caller; this module writes
only logical source ids and SHA-256 hashes into meta.json/LICENSE.md. Output is
deterministic (sorted, LF, no timestamps).
"""
from __future__ import annotations

import collections
import hashlib
import io
import json
import pathlib
import re
import tarfile
import tokenize
import unicodedata
import zipfile

# Class bits shared by recognize-ko.bin and the engine.
KO_NOMINAL = 1
KO_VERB = 2
KO_ADJ = 4
KO_ADVERB = 8
KO_OTHER = 16
KO_STANDALONE = 1
KO_STEM = 2

# Condition ids shared with recognize-rules.json / the engine.
COND_ANY = 0
COND_FINAL_PRESENT = 1
COND_FINAL_ABSENT = 2
COND_FINAL_PRESENT_NOT_RIEUL = 3
COND_FINAL_ABSENT_OR_RIEUL = 4
CONDITIONS = [
    "any",
    "final_consonant_present",
    "final_consonant_absent",
    "final_consonant_present_not_rieul",
    "final_consonant_absent_or_rieul",
]

LATIN_WORD = re.compile(r"[A-Za-z]+(?:['-][A-Za-z]+)*")
LATIN_TOKEN = re.compile(r"[A-Za-z][A-Za-z0-9._+-]*")
KO_FORM = re.compile(r"[가-힣]{1,12}")
# Krdict affix suffix rows (pos=접사, leading '-') are bounded to the ending
# scan window declared by recognize-rules.json (max_ending_len initial 6).
SUFFIX_MAX_LEN = 6
# Derivational suffixes attach to nominal/adverb stems; condition is 'any'.
KO_SUFFIX_CLASSES = KO_NOMINAL | KO_ADVERB

# Derived candidate caps (DESIGN-AUTOSWITCH-CANDIDATES §4.2).
DERIVED_CAP = 20000
DERIVED_PER_STEM = 16
DERIVED_STEM_LIMIT = 5000

# Schema/version recorded per recognition file in meta.json.
RECOGNITION_FILES = {
    "recognize-rules.json": {
        "schema": "hunmin.candidate-recognize-rules/1",
        "version": 1,
    },
    "recognize-latin.bin": {"schema": "HMLAT001", "version": 2},
    "recognize-ko.bin": {"schema": "HMRKO001", "version": 1},
    "derived-ko.bin": {"schema": "HMRDK001", "version": 1},
}

# Explicit exclusions for the first recognition artefact (SPEC-SCHEMA
# §Shared recognition data; docs/INTENT-RANKING.md §3.1). Written into
# meta.json source.exclusions and LICENSE.md so the contract is machine-checked.
EXCLUSIONS = [
    "AI Hub 119 mixed-English list: excluded from the first recognize-latin.bin "
    "(not needed for command vocabulary; attributable under the AI Hub ruling if added later)",
    "man-pages 6.20: excluded (mixed per-page terms, not audited per token)",
    "Stack Exchange sample: excluded (CC BY-SA 4.0 mixed vintage; not needed for command vocabulary)",
    "KLDP: excluded (no reuse permission found)",
    "package metadata (PyPI/npm/crates): excluded (no bulk-dataset licence)",
    "OpenJDK: excluded (GPL-2.0)",
    "Wikimedia edit histories: excluded (inventoried, not used)",
]

# Source terms recorded in LICENSE.md/meta.json for the recognition inputs.
SOURCE_TERMS = {
    "kfreq": (
        "National Institute of Korean Language (국립국어원) 2003 usage-frequency "
        "survey (kfreq-particles, kfreq-endings): KOGL Type 1 attribution "
        "(제1유형 출처표시) per docs/MODES-MEASUREMENT.md §4; no notice/readme is "
        "present inside kfreq.zip. Attribution: National Institute of Korean "
        "Language (국립국어원) 2003 usage-frequency survey."
    ),
    "krdict": (
        "National Institute of Korean Language Korean Basic Dictionary "
        "(국립국어원 한국어기초사전), public dump via spellcheck-ko/korean-dict-nikl: "
        "CC-BY-SA 2.0 KR. Attribution: 국립국어원 한국어기초사전. The derived "
        "stem/POS table is isolated in libhunmin/data/candidate under its own "
        "LICENSE.md; raw XML/dump is not included."
    ),
    "tldr": (
        "tldr-pages contributors: content CC BY 4.0, scripts MIT. "
        "Attribution: tldr-pages contributors."
    ),
    "dotfiles": (
        "mathiasbynens/dotfiles: MIT. Attribution: Mathias Bynens."
    ),
    "python-docs": (
        "Python documentation module index: PSF License Version 2; examples and "
        "recipes additionally 0BSD. Attribution: Python Software Foundation."
    ),
    "rust-docs": (
        "Rust standard library documentation: Apache-2.0 OR MIT. "
        "Attribution: The Rust Project Developers."
    ),
    "requests": (
        "psf/requests: Apache-2.0. Attribution: Kenneth Reitz and contributors."
    ),
    "flask": (
        "pallets/flask: BSD-3-Clause. Attribution: Armin Ronacher and contributors."
    ),
}


ENGLISH_DICT_SOURCE = "hunmin-en-us"
ENGLISH_DICT_FORMAT = ("sorted JSON string array (lowercase ASCII English dictionary; "
                       "hunmin-en-us)")
ENGLISH_DICT_ROLE = ("English dictionary membership for the atomic marker: command/code "
                     "tokens absent from en-US are marked atomic; en-US-coincident tokens "
                     "stay combinable")
ENGLISH_DICT_ATTRIBUTION = ("libhunmin/data/modes/LICENSE.md and meta.json "
                            "(SCOWL/BSD terms; no new source or licence)")


def read_english_dict(logical_id, path):
    """Load the explicit en-US dictionary membership input for candidate/3.

    The file is the committed hunspell/SCOWL-derived JSON string array. It must
    be a sorted, unique list of lowercase ASCII dictionary words; malformed
    input fails closed rather than silently producing an empty membership set.
    Returns (set_of_words, provenance_input_dict).
    """
    p = pathlib.Path(path)
    if not p.is_file():
        raise SystemExit(f"english dictionary source not found: {p}")
    try:
        obj = json.loads(p.read_text(encoding="utf-8"))
    except Exception as e:
        raise SystemExit(f"english dictionary source is not valid JSON: {e}")
    if not isinstance(obj, list) or not obj:
        raise SystemExit("english dictionary source must be a non-empty JSON string array")
    words = set()
    prev = None
    word_re = re.compile(r"[a-z]+(?:['-][a-z]+)*")
    for i, w in enumerate(obj):
        if not isinstance(w, str) or not w or not word_re.fullmatch(w):
            raise SystemExit(f"english dictionary entry[{i}] is not lowercase ASCII word shape: {w!r}")
        if not w.isascii():
            raise SystemExit(f"english dictionary entry[{i}] is not ASCII: {w!r}")
        if prev is not None and w <= prev:
            raise SystemExit(f"english dictionary entry[{i}] is not sorted/unique: {w!r}")
        prev = w
        words.add(w)
    inp = {
        "source": logical_id,
        "sha256": sha256_file(p),
        "format": ENGLISH_DICT_FORMAT,
        "role": ENGLISH_DICT_ROLE,
        "attribution": ENGLISH_DICT_ATTRIBUTION,
    }
    return words, inp


def sha256_file(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def split_logical(value, fallback) -> tuple[str, str]:
    """Return (logical_id, path). `logical_id=path` passes an explicit id;
    otherwise the basename becomes the logical id (never a host path)."""
    if value is None:
        raise ValueError(f"missing source path for {fallback}")
    if "=" in value:
        left, right = value.split("=", 1)
        if left and "/" not in left and "\\" not in left:
            return left, right
    return fallback + "/" + pathlib.Path(value).name, value


def _hangul_class(pos):
    if pos in ("명사", "대명사", "수사", "의존 명사"):
        return KO_NOMINAL
    if pos in ("동사", "보조 동사"):
        return KO_VERB
    if pos in ("형용사", "보조 형용사"):
        return KO_ADJ
    if pos in ("부사", "관형사", "감탄사"):
        return KO_ADVERB
    if pos == "접사":
        return KO_OTHER
    return KO_OTHER


def _zip_member_name(info):
    raw = info.filename
    if info.flag_bits & 0x800:
        return raw
    try:
        return raw.encode("cp437").decode("cp949")
    except (UnicodeEncodeError, UnicodeDecodeError):
        return raw


def read_kfreq(logical_id, path):
    """Read particles/endings (form, count) from the 2003 survey archive."""
    p = pathlib.Path(path)
    zpath = p
    if p.is_dir():
        zpath = p / "kfreq.zip"
    if not zpath.is_file():
        raise SystemExit(f"kfreq source not found: {zpath}")
    particles, endings = collections.Counter(), collections.Counter()
    with zipfile.ZipFile(zpath) as z:
        for info in z.infolist():
            name = _zip_member_name(info)
            kind = None
            if "조사_빈도색인" in name:
                kind = "particle"
            elif "어미_빈도색인" in name:
                kind = "ending"
            if kind is None:
                continue
            text = z.read(info).decode("cp949", "replace")
            lines = text.splitlines()
            if not lines:
                continue
            header = lines[0].split("\t")
            try:
                ti = header.index("항목")
                fi = header.index("빈도")
            except ValueError:
                continue
            target = particles if kind == "particle" else endings
            for line in lines[1:]:
                cols = line.split("\t")
                if len(cols) <= max(ti, fi):
                    continue
                tok = re.sub(r"\d+$", "", cols[ti].strip())
                tok = unicodedata.normalize("NFC", tok)
                if not KO_FORM.fullmatch(tok) or len(tok) > 6:
                    continue
                try:
                    count = int(cols[fi].replace(",", "").strip())
                except ValueError:
                    continue
                if count > 0:
                    target[tok] += count
    inp = {
        "source": logical_id,
        "sha256": sha256_file(zpath),
        "format": "2003 usage-frequency survey archive (조사_빈도색인, 어미_빈도색인; CP949)",
        "role": "Korean ending/particle forms and counts",
    }
    return particles, endings, inp


def _particle_condition(form):
    if form in ("이", "은", "을", "으로", "이나", "이란", "이야", "이요",
                "이지", "이랑", "이며", "이고", "이다", "이면", "이라", "이므로",
                "과"):
        return COND_FINAL_PRESENT
    if form == "로":
        return COND_FINAL_ABSENT_OR_RIEUL
    if form in ("가", "는", "를", "와", "나", "란", "야", "요", "지", "랑", "며"):
        return COND_FINAL_ABSENT
    return COND_ANY


def read_krdict(logical_id, path, lexicon_freqs):
    """Read POS/stem classes and Hangul forms from the committed krdict extract.

    Krdict affix entries (pos=접사) with a leading '-' are derivational suffixes;
    their stripped forms are collected as bounded ending rows (allow nominal|
    adverb, condition any, count = lexicon frequency of the stripped form or 1).
    Prefix entries (trailing '-') stay rejected as before.
    """
    p = pathlib.Path(path)
    if not p.is_file():
        raise SystemExit(f"krdict source not found: {p}")
    obj = json.loads(p.read_text(encoding="utf-8"))
    entries = obj.get("entries") if isinstance(obj, dict) else None
    if not isinstance(entries, list):
        raise SystemExit("krdict source is not the expected entries JSON")
    forms = {}
    suffixes = {}
    rejected = 0
    for e in entries:
        if not isinstance(e, dict):
            continue
        raw_ko = str(e.get("ko") or "").strip()
        pos = str(e.get("pos") or "")
        if pos == "접사" and raw_ko.startswith("-"):
            suf = unicodedata.normalize("NFC", raw_ko[1:])
            if not KO_FORM.fullmatch(suf) or len(suf) > SUFFIX_MAX_LEN:
                rejected += 1
                continue
            freq = int(lexicon_freqs.get(suf, 1))
            if freq > suffixes.get(suf, 0):
                suffixes[suf] = freq
            continue
        ko = raw_ko.strip("-")
        if not KO_FORM.fullmatch(ko):
            rejected += 1
            continue
        cls = _hangul_class(pos)
        if cls == KO_OTHER and pos == "접사":
            rejected += 1
            continue
        freq = int(lexicon_freqs.get(ko, 1))

        def add(text, classes, flags, f):
            old = forms.get(text)
            if old is None:
                forms[text] = [int(f), int(classes), int(flags)]
            else:
                old[0] = max(old[0], int(f))
                old[1] |= int(classes)
                old[2] |= int(flags)

        if cls in (KO_VERB, KO_ADJ) and len(ko) >= 2 and ko.endswith("다"):
            add(ko, cls, KO_STANDALONE, freq)
            add(ko[:-1], cls, KO_STEM, max(1, freq))
        else:
            add(ko, cls, KO_STANDALONE | KO_STEM, freq)
    inp = {
        "source": logical_id,
        "sha256": sha256_file(p),
        "format": "krdict entries JSON (ko, pos; Hanja-origin extraction)",
        "role": "Korean stem-class/POS table, word forms and derivational suffix forms",
    }
    return forms, suffixes, rejected, inp


def _latin_add(counter, text, command=False):
    for m in LATIN_TOKEN.finditer(text):
        tok = m.group(0).lower()
        if len(tok) > 48 or len(tok) < 2:
            continue
        if not (re.fullmatch(r"[a-z][a-z0-9._+-]*", tok) or
                re.fullmatch(r"[a-z]+(?:['-][a-z]+)*", tok)):
            continue
        c = counter[tok]
        c[0] += 1
        if command:
            c[1] |= 2
        c[1] |= 1


def read_latin_sources(args):
    """Extract Latin counts/classes from the approved public sources."""
    entries = collections.defaultdict(lambda: [0, 0])  # token -> [count, classes]
    inputs = []
    rejected = 0

    def add_input(logical_id, path, fmt, role):
        inputs.append({
            "source": logical_id,
            "sha256": sha256_file(path),
            "format": fmt,
            "role": role,
        })

    if args.get("tldr"):
        lid, raw = split_logical(args["tldr"], "tldr")
        p = pathlib.Path(raw)
        local = collections.Counter()
        with tarfile.open(p, "r:gz") as tf:
            for m in tf:
                if not m.isfile() or not m.name.endswith(".md"):
                    continue
                if "/pages/" not in m.name or "/pages.ko/" in m.name:
                    continue
                f = tf.extractfile(m)
                if f is None:
                    continue
                text = f.read(32768).decode("utf-8", "replace")
                lines = text.splitlines()
                first = lines[0] if lines else ""
                title_cmd = first.startswith("# ")
                if title_cmd:
                    cmd = first[2:].strip().split()[0] if first[2:].strip() else ""
                    cmd = cmd.strip("`").lower()
                    if cmd and 2 <= len(cmd) <= 48 and re.fullmatch(r"[a-z][a-z0-9._+-]*", cmd):
                        entries[cmd][1] |= 3
                        entries[cmd][0] += 3
                # Command examples only: skip prose headings/descriptions (`- `, `> `,
                # `# `); the command vocabulary is the example lines and the title.
                for line in lines[1:]:
                    st = line.strip()
                    if not st or st[0] in ("-", ">", "#"):
                        continue
                    for m2 in LATIN_TOKEN.finditer(st):
                        tok = m2.group(0).lower()
                        if len(tok) > 48 or len(tok) < 2:
                            continue
                        if not (re.fullmatch(r"[a-z][a-z0-9._+-]*", tok) or
                                re.fullmatch(r"[a-z]+(?:['-][a-z]+)*", tok)):
                            continue
                        e = entries[tok]
                        e[0] += 1
                        e[1] |= 1
                        local[tok] += 1
        # Commands named in title positions and all tldr tokens are allowed
        # command-vocabulary input; mark tokens seen in title positions already.
        add_input(lid, p, "tldr-pages tarball (.md English pages/ command examples and titles; other languages and prose lines excluded)",
                  "Latin command vocabulary and counts")
    if args.get("dotfiles"):
        lid, raw = split_logical(args["dotfiles"], "dotfiles")
        p = pathlib.Path(raw)
        with tarfile.open(p, "r:gz") as tf:
            for m in tf:
                if not m.isfile() or m.size > 200000:
                    continue
                f = tf.extractfile(m)
                if f is None:
                    continue
                rawb = f.read()
                if b"\x00" in rawb[:200]:
                    continue
                text = rawb.decode("utf-8", "replace")
                for line in text.splitlines():
                    first = line.strip().split()
                    cmd = first[0].lower() if first else ""
                    if cmd and 2 <= len(cmd) <= 48 and re.fullmatch(r"[a-z][a-z0-9._+-]*", cmd):
                        e = entries[cmd]
                        e[0] += 1
                        e[1] |= 3
                    _latin_add(entries, line, command=False)
        add_input(lid, p, "dotfiles tarball (text files <=200000 B)",
                  "Latin command vocabulary and counts")
    if args.get("python_docs"):
        lid, raw = split_logical(args["python_docs"], "python-docs")
        p = pathlib.Path(raw)
        h = p.read_text(encoding="utf-8", errors="replace")
        chunks = re.findall(r"<code[^>]*>(.*?)</code>", h, re.S)
        text = " ".join(re.sub(r"<[^>]+>", " ", x) for x in chunks)
        _latin_add(entries, text, command=False)
        for mod in re.findall(r"#module-([A-Za-z0-9_.]+)", h):
            t = mod.lower()
            if not (re.fullmatch(r"[a-z][a-z0-9._+-]*", t) or
                    re.fullmatch(r"[a-z]+(?:['-][a-z]+)*", t)) or len(t) > 48 or len(t) < 2:
                continue
            e = entries[t]
            e[0] += 1
            e[1] |= 1
        add_input(lid, p, "Python documentation module index HTML",
                  "Latin identifier/word counts")
    if args.get("rust_docs"):
        lid, raw = split_logical(args["rust_docs"], "rust-docs")
        p = pathlib.Path(raw)
        h = p.read_text(encoding="utf-8", errors="replace")
        names = " ".join(re.findall(r">([A-Za-z_][A-Za-z0-9_]*)</a>", h))
        _latin_add(entries, names, command=False)
        add_input(lid, p, "Rust standard library documentation index HTML",
                  "Latin identifier/word counts")
    for slug in ("requests", "flask"):
        if not args.get(slug):
            continue
        lid, raw = split_logical(args[slug], slug)
        p = pathlib.Path(raw)
        with tarfile.open(p, "r:gz") as tf:
            for m in tf:
                if not m.isfile() or not m.name.endswith(".py"):
                    continue
                f = tf.extractfile(m)
                if f is None:
                    continue
                src = f.read().decode("utf-8", "replace")
                try:
                    for tok in tokenize.generate_tokens(io.StringIO(src).readline):
                        if tok.type == tokenize.NAME:
                            t = tok.string.lower()
                            if re.fullmatch(r"[a-z][a-z0-9._+-]*", t) and 2 <= len(t) <= 48:
                                e = entries[t]
                                e[0] += 1
                                e[1] |= 1
                except Exception:
                    _latin_add(entries, src, command=False)
        add_input(lid, p, "Python source tarball (.py token names)",
                  "Latin identifier/word counts")
    return dict(entries), inputs, rejected


def collect(args):
    """Collect all recognition inputs; returns a dict used by the writer."""
    lexicon_freqs = args["lexicon_freqs"]
    result = {
        "particles": {},
        "endings": {},
        "krdict": {},
        "suffixes": {},
        "latin": {},
        "inputs": [],
        "rejected": {"krdict": 0, "latin": 0},
        "kfreq_present": False,
        "krdict_present": False,
    }
    if args.get("kfreq"):
        lid, raw = split_logical(args["kfreq"], "kfreq")
        particles, endings, inp = read_kfreq(lid, raw)
        result["particles"] = dict(particles)
        result["endings"] = dict(endings)
        result["inputs"].append(inp)
        result["kfreq_present"] = True
    if args.get("krdict"):
        lid, raw = split_logical(args["krdict"], "krdict")
        forms, suffixes, rejected, inp = read_krdict(lid, raw, lexicon_freqs)
        result["krdict"] = forms
        result["suffixes"] = suffixes
        result["rejected"]["krdict"] = rejected
        result["inputs"].append(inp)
        result["krdict_present"] = True
    latin, inputs, rejected = read_latin_sources(args)
    result["latin"] = latin
    result["inputs"].extend(inputs)
    result["rejected"]["latin"] = rejected
    result["english_input"] = None
    if args.get("english_dict"):
        lid, raw = split_logical(args["english_dict"], ENGLISH_DICT_SOURCE)
        if lid != ENGLISH_DICT_SOURCE:
            raise SystemExit(f"--english-dict logical id must be {ENGLISH_DICT_SOURCE!r}, got {lid!r}")
        en_words, inp = read_english_dict(lid, raw)
        result["english_input"] = inp
        result["english_words"] = en_words
    return result


def _last_syllable_has_jong(text):
    if not text:
        return False
    cp = ord(text[-1])
    if not (0xAC00 <= cp <= 0xD7A3):
        return False
    return (cp - 0xAC00) % 28 != 0


def _last_syllable_jong(text):
    if not text:
        return 0
    cp = ord(text[-1])
    if not (0xAC00 <= cp <= 0xD7A3):
        return 0
    return (cp - 0xAC00) % 28


def condition_holds(cond, stem):
    if cond == COND_ANY:
        return True
    if cond == COND_FINAL_PRESENT:
        return _last_syllable_has_jong(stem)
    if cond == COND_FINAL_ABSENT:
        return not _last_syllable_has_jong(stem)
    if cond == COND_FINAL_PRESENT_NOT_RIEUL:
        j = _last_syllable_jong(stem)
        return j != 0 and j != 8
    if cond == COND_FINAL_ABSENT_OR_RIEUL:
        j = _last_syllable_jong(stem)
        return j == 0 or j == 8
    return False


def _ending_rows(rec, include_suffixes=False):
    rows = []
    for form, count in sorted(rec["particles"].items()):
        rows.append((form, int(count), KO_NOMINAL, _particle_condition(form)))
    for form, count in sorted(rec["endings"].items()):
        rows.append((form, int(count), KO_VERB | KO_ADJ, COND_ANY))
    if include_suffixes:
        for form, count in sorted((rec.get("suffixes") or {}).items()):
            rows.append((form, int(count), KO_SUFFIX_CLASSES, COND_ANY))
    # unique by (form, allow, condition)
    ded = {}
    for form, count, allow, cond in rows:
        key = (form, allow, cond)
        if key not in ded or count > ded[key]:
            ded[key] = count
    rows2 = [(f, c, a, cd) for (f, a, cd), c in ded.items()]
    rows2.sort(key=lambda r: (r[0], r[2], r[3]))
    return rows2


def select_derived(rec, kept_words, freqs, word_id):
    """Materialise bounded high-frequency stem+ending/particle forms."""
    derived = {}
    if not rec.get("kfreq_present"):
        return []
    endings = _ending_rows(rec)
    particle_rows = [(f, c, a, cd) for (f, c, a, cd) in endings if a & KO_NOMINAL]
    verbal_rows = [(f, c, a, cd) for (f, c, a, cd) in endings if a & (KO_VERB | KO_ADJ)]
    particle_rows.sort(key=lambda x: (-x[1], x[0]))
    verbal_rows.sort(key=lambda x: (-x[1], x[0]))
    particle_rows = particle_rows[:48]
    verbal_rows = verbal_rows[:48]

    # Stems: words with a krdict POS class, plus top lexicon words as fallback
    # nominals (the committed krdict extract only holds Hanja-origin entries).
    krdict = rec.get("krdict") or {}
    stem_candidates = []
    for w, wid in word_id.items():
        info = krdict.get(w)
        if not info:
            continue
        cls = info[1]
        stem = w
        stem_wid = wid
        if info and (cls & (KO_VERB | KO_ADJ)) and len(w) >= 2 and w.endswith("다"):
            stem = w[:-1]
            stem_wid = wid
            if stem in word_id:
                stem_wid = word_id[stem]
        if len(stem) < 1 or len(stem) > 10:
            continue
        if not KO_FORM.fullmatch(stem):
            continue
        stem_candidates.append((freqs[wid], stem, cls, stem_wid, w))
    stem_candidates.sort(key=lambda x: (-x[0], x[1]))
    # Keep the highest frequency stems plus every krdict-derived verbal stem.
    chosen = []
    seen = set()
    for row in stem_candidates:
        if row[1] in seen:
            continue
        seen.add(row[1])
        chosen.append(row)
        if len(chosen) >= DERIVED_STEM_LIMIT:
            break

    for freq, stem, cls, stem_wid, base_form in chosen:
        if cls & KO_NOMINAL:
            pool = particle_rows
        elif cls & (KO_VERB | KO_ADJ):
            pool = verbal_rows
        else:
            continue
        taken = 0
        for form, count, allow, cond in pool:
            if not (allow & cls):
                continue
            if not condition_holds(cond, stem):
                continue
            text = stem + form
            if len(text) > 12 or text in word_id or text in derived:
                continue
            prior = max(1, int((float(freq) * float(count)) ** 0.5) + 1)
            derived[text] = (stem_wid, min(prior, 0xFFFFFFFF))
            taken += 1
            if taken >= DERIVED_PER_STEM:
                break
    rows = []
    for text, (stem_wid, prior) in derived.items():
        rows.append((text, stem_wid, prior))
    # Deterministic selection by prior/source then text; the global id is
    # assigned after sorting by text.
    rows.sort(key=lambda r: (-r[2], r[0]))
    rows = rows[:DERIVED_CAP]
    rows.sort(key=lambda r: r[0])
    return rows


def _latin_adjacency():
    rows = [(0, "qwertyuiop"), (1, "asdfghjkl"), (2, "zxcvbnm")]
    coords = {}
    for r, row in rows:
        off = 0.25 if r == 1 else 0.75 if r == 2 else 0.0
        for i, ch in enumerate(row):
            coords[ch] = (float(r), i + off)
    out = {}
    for a, (ra, xa) in coords.items():
        adj = []
        for b, (rb, xb) in coords.items():
            if a == b:
                continue
            if abs(ra - rb) <= 1 and abs(xa - xb) <= 1.25:
                adj.append(b)
        out[a] = sorted(adj)
    return out


def write_rules(path):
    obj = {
        "schema": "hunmin.candidate-recognize-rules/1",
        "version": 1,
        "latin": {
            "word_shape": "[a-z]+(?:['-][a-z]+)*",
            "word_min_len": 1,
            "word_max_len": 48,
            "command_shape": "[a-z][a-z0-9._+-]*",
            "command_min_len": 1,
            "command_max_len": 48,
            "symbol_prefixes": ["/"],
            "symbol_suffix_min_len": 2,
            "symbol_suffix_max_len": 48,
            "symbol_suffix_classes": ["command", "dictionary", "user"],
            "compound_min_part_len": 3,
            "compound_max_parts": 3,
            "compound_max_len": 32,
            "compound_prefix_splits": 4,
            "compound_prefix_candidates": 8,
            "edit_alphabet": "abcdefghijklmnopqrstuvwxyz",
            "latin_adjacency": _latin_adjacency(),
            "edit_max_edits": 1,
            "prefix_scan_cap": 64,
            "prefix_top_m": 32,
            "correction_pool_cap": 128,
        },
        "korean": {
            "max_ending_len": 6,
            "max_attachments": 2,
            "min_stem_len": 1,
            "max_word_len": 32,
            "conditions": CONDITIONS,
            "contractions": ["coda_n"],
            "segmentation": {
                "max_segments": 3,
                "min_segment_len": 1,
                "min_total_len": 3,
                "max_work": 256,
            },
        },
        "user_dictionary": {
            "max_line_bytes": 256,
            "max_file_bytes": 1048576,
            "max_entries": 20000,
            "prefix_scan_cap": 64,
        },
        "mixed": {
            "particle_attachment_classes": ["nominal"],
            "stem_sources": ["dictionary", "command", "compound", "user"],
            "min_stem_len": 2,
            "max_splits": 8,
            "max_suffix_keys": 12,
            "max_candidates": 2,
            "min_typed_keys": 3,
            "deferred_max_splits_per_call": 4,
        },
    }
    path.write_text(json.dumps(obj, ensure_ascii=False, indent=1) + "\n",
                    encoding="utf-8", newline="\n")
    return obj


def write_latin(path, latin, english_words=None):
    """Write HMLAT001 version 2 with the atomic/non-combinable marker (0x04).

    Policy: every command/code token absent from the explicit en-US dictionary
    membership input is marked atomic (class |= 0x04); en-US-coincident tokens
    remain combinable by their dictionary eligibility. Tokens are preserved.
    """
    if english_words is None:
        raise SystemExit("write_latin requires the explicit en-US membership set")
    entries = sorted((tok, v) for tok, v in latin.items()
                     if 1 <= len(tok) <= 48 and v[0] > 0 and v[1])
    atomic = 0
    blob = bytearray()
    blob += b"HMLAT001"
    blob += (2).to_bytes(4, "little")
    blob += len(entries).to_bytes(4, "little")
    blob += (500000).to_bytes(4, "little")
    for tok, (count, classes) in entries:
        cls = int(classes)
        if not (cls & 0x03):
            raise SystemExit(f"latin token {tok!r} has no dictionary/command class bit")
        if tok not in english_words:
            cls |= 0x04
            atomic += 1
        cls &= 0x07
        b = tok.encode("ascii")
        blob += len(b).to_bytes(2, "little") + b
        blob += int(count).to_bytes(4, "little")
        blob += bytes([cls])
    path.write_bytes(bytes(blob))
    return len(entries), atomic


def write_ko(path, forms, ending_rows):
    entries = sorted(forms.items())
    erows = sorted(ending_rows, key=lambda r: (r[0], r[2], r[3]))
    blob = bytearray()
    blob += b"HMRKO001"
    blob += (1).to_bytes(4, "little")
    blob += len(entries).to_bytes(4, "little")
    blob += len(erows).to_bytes(4, "little")
    blob += (500000).to_bytes(4, "little")
    for text, (count, classes, flags) in entries:
        b = text.encode("utf-8")
        blob += len(b).to_bytes(2, "little") + b
        blob += int(count).to_bytes(4, "little")
        blob += bytes([int(classes) & 0xFF, int(flags) & 0xFF])
    for text, count, allow, cond in erows:
        b = text.encode("utf-8")
        blob += len(b).to_bytes(2, "little") + b
        blob += int(count).to_bytes(4, "little")
        blob += bytes([int(allow) & 0xFF, int(cond) & 0xFF])
    path.write_bytes(bytes(blob))
    return len(entries), len(erows)


def write_derived(path, nbase, records, layout_hashes):
    """records: list of (text, global_id, stem_word_id, freq), sorted by text."""
    blob = bytearray()
    blob += b"HMRDK001"
    blob += (1).to_bytes(4, "little")
    blob += int(nbase).to_bytes(4, "little")
    blob += len(records).to_bytes(4, "little")
    lids = sorted(layout_hashes)
    blob += len(lids).to_bytes(4, "little")
    for lid in lids:
        b = lid.encode("utf-8")
        blob += len(b).to_bytes(2, "little") + b
        blob += int(layout_hashes[lid]).to_bytes(8, "little")
    blob += (30000).to_bytes(4, "little")
    for text, gid, stem_wid, freq in records:
        b = text.encode("utf-8")
        blob += int(gid).to_bytes(4, "little")
        blob += len(b).to_bytes(2, "little") + b
        blob += bytes([0])  # source = ending
        blob += int(stem_wid).to_bytes(4, "little")
        blob += int(freq).to_bytes(4, "little")
    path.write_bytes(bytes(blob))


def build_ranking(pairs, model_version, outdir, layouts_info, seed_fn):
    """Write the version-2 ranking profiles (Hangul + Latin, source weights)."""
    profiles = []
    seed_provenance = {}
    source_weights_hangul = {
        "lexicon": 0.0, "ending": 0.0, "user": 1.0, "compound": 0.25,
        "dictionary": 0.0, "command": 0.5, "other": 0.0,
    }
    source_weights_latin = {
        "lexicon": 0.0, "ending": 0.0, "user": 1.0, "compound": 0.25,
        "dictionary": 0.0, "command": 0.5, "other": 0.0,
    }
    source_biases = {k: 0.0 for k in source_weights_hangul}
    for surface, layout_id in pairs:
        seeds, provenance = seed_fn(layout_id, layouts_info)
        completion = {
            "surface": surface, "layout": layout_id, "script": "hangul",
            "kind": "completion",
            "weights": {"context": 1.0, "frequency": 0.0, "recent": 0.0, "edit_cost": 0.0},
            "provider_weights": {"context": 1.0, "frequency": 0.0, "recent": 1.0, "edit_cost": 0.0},
            "source_weights": source_weights_hangul,
            "source_biases": source_biases,
            "mixed_weight": 0.0,
            "mixed_bias": 0.0,
            "neutral_context": 0.0,
            "neutral_frequency": 0.0,
            "bounds": _bounds(),
        }
        correction = {
            "surface": surface, "layout": layout_id, "script": "hangul",
            "kind": "correction",
            "weights": dict(seeds),
            "provider_weights": {"context": seeds["context"], "frequency": 0.0,
                                 "recent": 0.0, "edit_cost": seeds["edit_cost"]},
            "source_weights": source_weights_hangul,
            "source_biases": source_biases,
            "mixed_weight": 0.0,
            "mixed_bias": 0.0,
            "neutral_context": 0.0,
            "neutral_frequency": 0.0,
            "bounds": _bounds(),
        }
        if provenance is not None:
            correction["seed_provenance"] = provenance
            if layout_id not in seed_provenance:
                seed_provenance[layout_id] = provenance
        profiles.extend([completion, correction])
    # Latin string-pool profiles are layout-independent: one pair per surface.
    for surface in sorted({s for s, _ in pairs}):
        profiles.append({
            "surface": surface, "script": "latin", "kind": "completion",
            "weights": {"context": 0.0, "frequency": 1.0, "recent": 0.0,
                        "edit_cost": 0.0},
            "provider_weights": {"context": 0.0, "frequency": 1.0, "recent": 0.0,
                                 "edit_cost": 0.0},
            "source_weights": source_weights_latin,
            "source_biases": source_biases,
            "mixed_weight": 0.0,
            "mixed_bias": 0.0,
            "neutral_context": 0.0,
            "neutral_frequency": 0.0,
            "bounds": _bounds(),
        })
        profiles.append({
            "surface": surface, "script": "latin", "kind": "correction",
            "weights": {"context": 0.0, "frequency": 1.0, "recent": 0.0,
                        "edit_cost": 1.0},
            "provider_weights": {"context": 0.0, "frequency": 1.0, "recent": 0.0,
                                 "edit_cost": 1.0},
            "source_weights": source_weights_latin,
            "source_biases": source_biases,
            "mixed_weight": 0.0,
            "mixed_bias": 0.0,
            "neutral_context": 0.0,
            "neutral_frequency": 0.0,
            "bounds": _bounds(),
        })
    obj = {
        "schema": "hunmin.candidate-ranking/2",
        "version": 2,
        "model_version": model_version,
        "profiles": profiles,
    }
    (outdir / "ranking.json").write_text(
        json.dumps(obj, ensure_ascii=False, indent=1) + "\n", encoding="utf-8",
        newline="\n")
    return seed_provenance


_BOUNDS = {
    "candidate_max_word_keys": 64,
    "candidate_max_variants": 4096,
    "short_prefix_keys": 2,
    "prefix_top_m": 64,
    "prefix_heap_extra": 8,
    "prefix_scan_cap": 4096,
    "context_top_k": 32,
    "correction_pool_cap": 1024,
    "extra_key_cost": 1.0,
}


def _bounds():
    return dict(_BOUNDS)


def terms_section(inputs):
    lines = []
    for inp in inputs:
        src = inp.get("source", "")
        words = SOURCE_TERMS.get(src.split("/")[0])
        if words is None:
            for key in sorted(SOURCE_TERMS):
                if key in src:
                    words = SOURCE_TERMS[key]
                    break
        if words:
            lines.append(f"- `{src}`: {words}")
    return lines


def exclusions_section():
    return [f"- {x}" for x in EXCLUSIONS]
