#!/usr/bin/env python3
# SPDX-License-Identifier: LGPL-2.1-or-later
"""Build the ranker's base training data from public sources already on disk.

Docs: docs/RANKER-DATA.md (sources, licences, gaps, what the set answers).

WHAT THIS ANSWERS. One learning question only: **is this word typed in Hangul
or in another mode?** Every example is one keystroke prefix of one token,
replayed on the Hangul layout and labelled 0 (Hangul) or 1 (Latin). The Latin
tokens are further recorded by source kind (command, identifier, dictionary
word) so the counts are auditable.

WHAT THIS DOES NOT DO. No ranker, no offer surface, no learning, no log input.
The maintainer's own logs are not read: the only inputs are the four data
directories passed on the command line. Raw sentence text is not written to the
output directory; sentences are read only into token counts, and the pair file
holds character ids of rendered token prefixes.

NOBODY TYPES SUPPLIED TEXT. Latin tokens get their physical keys from
`libhunmin/data/layouts/<latin-layout>.json` and are replayed with
`hunmin-sim --batch --layout <layout>`. Korean tokens get their keys from the
repository probe (`tools/jamo-keytable.py` via `tools/modes-metrics.py`) and
are verified by `hunmin-sim --batch`. No hand-rolled key map exists here.

PROVENANCE IS WRITTEN BY THE TOOL. Every file under the four input directories
is inventoried (path, size, sha256, what it is, licence as stated by the source
or archive notice, derivative policy, whether its token form list is a
substantial part), and `meta.json` is written beside the output artefacts.

USAGE
  python3 tools/build-ranker-base-data.py \\
      --aihub-records <dir> --kowiki-dump <dir> --kfreq-dir <dir> \\
      --round2 <dir> --out <dir> --layout sin3-p2-basic --latin-layout us-qwerty \\
      --sim <build>/hunmin-sim --data libhunmin/data
  python3 tools/build-ranker-base-data.py --selfcheck \\
      --sim <build>/hunmin-sim --data libhunmin/data
"""
from __future__ import annotations

import argparse
import collections
import datetime
import hashlib
import html
import importlib.util
import io
import json
import pathlib
import re
import shutil
import sys
import tarfile
import tempfile
import tokenize
import typing
import unicodedata
import zipfile

try:
    from _common import ROOT as REPO, DEFAULT_DATA as DATA
except ImportError:  # pragma: no cover - run outside tools/
    REPO = pathlib.Path(__file__).resolve().parents[1]
    DATA = REPO / "libhunmin" / "data"

try:
    from _hostcompat import write_lf
except ImportError:  # pragma: no cover - run outside tools/
    def write_lf(path, text):
        path.write_bytes(text.replace("\r\n", "\n").encode("utf-8"))

TOOLS = pathlib.Path(__file__).resolve().parent

CLASSES = ["hangul", "latin-command", "latin-identifier", "latin-word"]
CLASS_DESC = {
    "hangul": "Korean tokens from AI Hub, Korean Wikipedia, the 2003 survey and round-2 Korean artefacts",
    "latin-command": "Latin command/option tokens from tldr-en, man-pages and dotfiles",
    "latin-identifier": "Latin code identifiers from python-docs, rust-std, requests and flask",
    "latin-word": "Latin dictionary/prose words from the Stack Exchange English samples",
}
CLASS_ID = {name: i for i, name in enumerate(CLASSES)}
LABEL = {"hangul": 0, "latin-command": 1, "latin-identifier": 1, "latin-word": 1}

# Fixed source order within each class; this is also the complete set of
# sources a build must produce non-zero counts for. A missing or empty source
# is a loud failure, never a silent zero.
CLASS_SOURCES = {
    "hangul": ["aihub-ko", "aihub-sentences", "kowiki-clean", "kowiki-sentences",
               "kfreq-words", "kfreq-propernouns", "kfreq-particles", "kfreq-endings",
               "kowiki-intros", "tldr-ko"],
    "latin-command": ["tldr-en", "man-pages", "dotfiles"],
    "latin-identifier": ["python-docs", "rust-std", "requests", "flask"],
    "latin-word": ["stackexchange-unix", "stackexchange-so"],
}
EXPECTED_SOURCES = [s for cls in CLASSES for s in CLASS_SOURCES[cls]]

HANGUL_TOKEN = re.compile(r"[가-힣]+")
LATIN_TOKEN = re.compile(r"[A-Za-z][A-Za-z0-9_'-]{1,23}")
MAX_HANGUL_LEN = 12
MAX_LATIN_LEN = 24
SENT_SPLIT = re.compile(r"(?<=[.!?])\s+")

# Source-level licence records. The archive/file notices are inspected where the
# source has one; these strings are the facts recorded in this repository.
AIHUB_LICENCE = (
    "AI Hub data usage policy: use and training permitted; redistribution/transfer "
    "requires approval and is otherwise prohibited (docs/MODES-MEASUREMENT.md §4; "
    "624-ko.provenance.json)"
)
KOWIKI_LICENCE = (
    "CC BY-SA 4.0 (and GFDL for some text), Wikimedia Terms of Use "
    "(docs/MODES-MEASUREMENT.md §4; round-2 inventory.json)"
)
KFREQ_LICENCE = (
    "KOGL Type 1 attribution (제1유형 출처표시) per docs/MODES-MEASUREMENT.md §4; "
    "no notice/readme is present inside kfreq.zip (8 EUC-KR data files, empty zip "
    "comment), so the archive itself states no additional terms"
)

ROUND2_POLICY = {
    "tldr": (False, "permissive CC-BY 4.0 / MIT with attribution; token list may be "
                    "committed with attribution, kept outside by the repository bulk-data rule"),
    "man_pages": (True, "mixed per-page free/open-source licences not audited per "
                        "token; token list stays outside the repository"),
    "python_docs": (False, "PSF-2 / 0BSD; notices retained; token list may be "
                           "committed with notice, kept outside by repository rule"),
    "rust_docs": (False, "Apache-2.0 OR MIT; token list may be committed with "
                         "notice, kept outside by repository rule"),
    "requests": (False, "Apache-2.0; token list may be committed with notice, "
                        "kept outside by repository rule"),
    "flask": (False, "BSD-3-Clause; token list may be committed with notice, "
                     "kept outside by repository rule"),
    "dotfiles": (False, "MIT; token list may be committed with notice, kept "
                        "outside by repository rule"),
    "kowiki": (True, "CC BY-SA 4.0 / GFDL ShareAlike; derived token list is "
                     "ShareAlike text and stays outside the repository"),
    "stackexchange": (True, "CC BY-SA 4.0 ShareAlike; token list stays outside "
                            "the repository"),
    "wikimedia_edits": (True, "CC BY-SA 4.0 / GFDL ShareAlike; not used as a "
                              "training corpus in round 2"),
}


def _load_tool(name: str) -> typing.Any:
    path = TOOLS / f"{name}.py"
    spec = importlib.util.spec_from_file_location(name.replace("-", "_"), path)
    if spec is None or spec.loader is None:
        raise SystemExit(f"cannot load {path}")
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def sg_event(ch: str):
    """One character of a key string -> (base, shift), the engine convention."""
    if ch.isascii() and ch.isalpha() and ch.isupper():
        return ord(ch.lower()), 1
    return ord(ch), 0


def encode_event(ev) -> str:
    base, shift = ev
    c = chr(base)
    if shift:
        return "\\s" + c
    if c == "\\":
        return "\\\\"
    return c


def sha256_file(path: pathlib.Path) -> str:
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def zip_member_name(info: zipfile.ZipInfo) -> str:
    """Recover a Korean filename stored as CP949 bytes without the UTF-8 flag."""
    raw = info.filename
    if info.flag_bits & 0x800:
        return raw
    try:
        return raw.encode("cp437").decode("cp949")
    except (UnicodeEncodeError, UnicodeDecodeError):
        return raw


def norm_text(text: str) -> str:
    return re.sub(r"\s+", " ", text).strip()


def add_hangul(counter: collections.Counter, text: str) -> None:
    for m in HANGUL_TOKEN.finditer(text):
        tok = unicodedata.normalize("NFC", m.group(0))
        if 1 <= len(tok) <= MAX_HANGUL_LEN:
            counter[tok] += 1


def add_latin(counter: collections.Counter, text: str) -> None:
    for m in LATIN_TOKEN.finditer(text):
        tok = m.group(0)
        if 2 <= len(tok) <= MAX_LATIN_LEN:
            counter[tok] += 1


# --------------------------------------------------------- context features
# Optional (--context-windows) preceding-word features attached to each pair.
# The default build writes none of this and is byte-identical to round 3.
CONTEXT_WINDOWS = ("w1", "w3", "segment")
CTX_SCRIPTS = ("hangul", "latin", "mixed", "symbol", "none")
CTX_LEN_BUCKETS = ("none", "len1-2", "len3-5", "len6+")
CTX_KINDS = ("command-like", "identifier-like", "prose", "punctuation", "none")
CTX_NONE = ["none", "none", "none"]
CTX_SENTENCE_END = frozenset(". ! ? 。 ！ ？".split())
# Longest/ordered tokenisation for the context stream: Hangul runs, path-like
# and flag-like command forms, identifier/word forms (with internal dots),
# numbers, then single punctuation/symbol characters. Deliberately small and
# deterministic; it is applied identically to every order-bearing source.
CTX_TOKEN = re.compile(
    r"[가-힣]+"
    r"|(?:\.{0,2}|~)?/[A-Za-z0-9_.-]+(?:/[A-Za-z0-9_.-]+)*"
    r"|--?[A-Za-z0-9][A-Za-z0-9_.-]*"
    r"|[A-Za-z_][A-Za-z0-9_'-]*(?:\.[A-Za-z0-9_'-]+)*"
    r"|[0-9]+(?:\.[0-9]+)*"
    r"|[^\s]"
)
# Source order used for context fallback (the order the builder attaches).
CONTEXT_SOURCE_ORDER = (
    "aihub-sentences", "kowiki-sentences", "kowiki-intros",
    "tldr-ko", "tldr-en", "man-pages", "dotfiles",
    "python-docs", "rust-std", "requests", "flask",
    "stackexchange-unix", "stackexchange-so",
)


def _is_hangul_char(ch: str) -> bool:
    o = ord(ch)
    return (0xAC00 <= o <= 0xD7A3 or 0x1100 <= o <= 0x11FF
            or 0x3131 <= o <= 0x318E)


def ctx_word_features(word: str) -> list:
    """(script, length bucket, kind) for one word or punctuation token."""
    if not word:
        return list(CTX_NONE)
    has_h = any(_is_hangul_char(c) for c in word)
    has_l = any(c.isalpha() and not _is_hangul_char(c) for c in word)
    if has_h and has_l:
        script = "mixed"
    elif has_h:
        script = "hangul"
    elif has_l:
        script = "latin"
    else:
        script = "symbol"
    n = len(word)
    if n <= 2:
        bucket = "len1-2"
    elif n <= 5:
        bucket = "len3-5"
    else:
        bucket = "len6+"
    has_letter = has_h or has_l
    if not has_letter:
        kind = "punctuation"
    elif (word.startswith(("-", "/", "~", "./")) or "/" in word
          or "-" in word):
        kind = "command-like"
    elif ("_" in word or "." in word or "::" in word
          or (any(c.isupper() for c in word) and any(c.islower() for c in word))
          or re.search(r"[A-Za-z][0-9]", word)):
        kind = "identifier-like"
    else:
        kind = "prose"
    return [script, bucket, kind]


def ctx_triple(segment: list) -> tuple:
    """(w1, w3, segment) from the current segment's word feature lists."""
    w1 = list(segment[-1]) if segment else list(CTX_NONE)
    w3 = []
    for dist in (1, 2, 3):
        idx = len(segment) - dist
        if idx >= 0:
            w3.append([dist] + list(segment[idx]))
        else:
            w3.append([dist] + list(CTX_NONE))
    return w1, w3, [list(f) for f in segment]


class ContextCollector:
    """Representative context per (source, wanted token) from source order.

    For each token the most frequent immediate-previous-word feature signature
    in that source is chosen (ties broken lexicographically), then the first
    occurrence of that signature provides the w3 and segment words. This is
    deterministic and avoids pinning a token to an arbitrary first occurrence.
    """

    def __init__(self, wanted):
        self.wanted = set(wanted)
        self.counts: dict = {}
        self.first: dict = {}
        self.by_source: dict = {}
        self.token_occurrences = collections.Counter()

    def feed_text(self, source: str, text: str) -> None:
        if not text:
            return
        for line in re.split(r"\r\n|\r|\n", text):
            segment: list = []
            for m in CTX_TOKEN.finditer(line):
                tok = unicodedata.normalize("NFC", m.group(0))
                if tok in self.wanted:
                    self.token_occurrences[source] += 1
                    w1 = list(segment[-1]) if segment else list(CTX_NONE)
                    w1k = tuple(w1)
                    key = (source, tok)
                    c = self.counts.get(key)
                    if c is None:
                        c = collections.Counter()
                        self.counts[key] = c
                    c[w1k] += 1
                    fkey = (source, tok, w1k)
                    if fkey not in self.first:
                        self.first[fkey] = ctx_triple(segment)
                segment.append(ctx_word_features(tok))
                if tok in CTX_SENTENCE_END:
                    segment = []

    def finalize(self) -> None:
        self.by_source = {}
        for (source, tok), counter in self.counts.items():
            w1k = min(counter.items(), key=lambda kv: (-kv[1], kv[0]))[0]
            triple = self.first[(source, tok, w1k)]
            self.by_source.setdefault(source, {})[tok] = triple


def resolve_context(token: str, source: str, ctx: ContextCollector, cache: dict):
    key = (source, token)
    hit = cache.get(key)
    if hit is not None:
        return hit
    for src in (source,) + CONTEXT_SOURCE_ORDER:
        entry = ctx.by_source.get(src, {}).get(token)
        if entry is not None:
            cache[key] = entry
            return entry
    empty = (list(CTX_NONE), [[d] + list(CTX_NONE) for d in (1, 2, 3)], [])
    cache[key] = empty
    return empty


def collect_contexts(args, wanted) -> ContextCollector:
    """Second deterministic pass over the order-bearing public sources.

    The first pass selects tokens exactly as before; this pass records the
    immediately preceding words only for the requested token forms. No extra
    source text is written to the output directory.
    """
    ctx = ContextCollector(wanted)
    counters = {cls: {} for cls in CLASSES}
    stats: dict = {}
    meta_extra: dict = {}
    read_aihub_sentences(pathlib.Path(args.aihub_records), counters, stats,
                         args.max_aihub_members, meta_extra, ctx=ctx)
    read_kowiki_xml(pathlib.Path(args.kowiki_dump), counters, stats,
                    args.max_korean_pages, meta_extra, ctx=ctx)
    read_round2(pathlib.Path(args.round2), counters, stats, meta_extra, ctx=ctx)
    ctx.finalize()
    return ctx


# ------------------------------------------------------------------ inventory

def _round2_meta(round2: pathlib.Path) -> dict:
    out = {}
    data = round2 / "data"
    if data.is_dir():
        for slug_dir in sorted(data.iterdir()):
            mp = slug_dir / "meta.json"
            if slug_dir.is_dir() and mp.is_file():
                try:
                    out[slug_dir.name] = json.loads(mp.read_text(encoding="utf-8"))
                except (OSError, json.JSONDecodeError):
                    out[slug_dir.name] = {}
    return out


def _describe_known(source: str, rel: str) -> str:
    name = pathlib.PurePosixPath(rel).name
    if source == "aihub-records-corpus":
        if name == "624-ko.txt":
            return "AI Hub 624 (dataset 030 web text) Hangul frequency list, form<TAB>count, 12,588,072 rows (projected from the dataset)"
        if name == "624-ko.provenance.json":
            return "provenance for 624-ko.txt (what it is, source schema, licence, known gaps)"
        if name == "624-en-mixed.txt":
            return "Latin frequency list of English mixed into AI Hub 624 web text"
        if name == "624-en.txt":
            return "English frequency list delivered with AI Hub 624"
        if name == "aihubshell":
            return "AI Hub download helper shell script (not a data input)"
        if name.endswith(".zip"):
            return f"AI Hub dataset archive ({rel})"
        return f"AI Hub collection file ({rel})"
    if source == "kowiki-dump":
        return {
            "kowiki.xml": "Korean Wikipedia MediaWiki XML dump",
            "kowiki.xml.bz2": "bzip2-compressed Korean Wikipedia XML dump",
            "wiki_freq.txt": "Wikipedia derived frequency list, form<TAB>count",
            "wiki_ko_clean.txt": "Wikipedia derived Korean frequency list, form<TAB>count",
            "wiki_en_mixed.txt": "Wikipedia derived mixed-context English frequency list",
            "stripped.txt": "earlier-session extraction statistics",
            "stats.txt": "earlier-session classifier statistics",
            "sin3.txt": "empty file left by an earlier session",
        }.get(name, f"Wikipedia dump directory file ({rel})")
    if source == "kfreq-2003":
        if name == "kfreq.zip":
            return "2003 usage-frequency survey archive: 8 EUC-KR frequency/alphabetical indexes (word, proper noun, ending, particle)"
        if name == "ranked.txt":
            return "ranked Korean form<TAB>count list derived from the 2003 survey"
        if name.endswith(".txt"):
            return f"2003 usage-frequency survey index ({name}, EUC-KR)"
        return f"2003 usage-frequency survey file ({rel})"
    return f"round-2 study file ({rel})"


def _policy_for(source: str, rel: str, round2_meta: dict) -> dict:
    if source == "aihub-records-corpus":
        return {
            "licence": AIHUB_LICENCE,
            "licence_source": "AI Hub usage policy as recorded in docs/MODES-MEASUREMENT.md §4 and 624-ko.provenance.json; not re-fetched",
            "derivative_commit_policy": "aggregate counts only (no raw text, no token form list, no pairs committed)",
            "token_form_list_is_substantial_part": True,
            "token_form_list_commit_policy": "must stay outside the repository",
            "token_form_reason": "624-ko.provenance.json: a re-sorted or re-filtered table is still the dataset reshaped; redistribution is not permitted",
        }
    if source == "kowiki-dump":
        return {
            "licence": KOWIKI_LICENCE,
            "licence_source": "docs/MODES-MEASUREMENT.md §4; Wikimedia Terms of Use quote in round-2 inventory.json",
            "derivative_commit_policy": "aggregate counts only (ShareAlike bulk data stays outside the repository)",
            "token_form_list_is_substantial_part": True,
            "token_form_list_commit_policy": "must stay outside the repository",
            "token_form_reason": "derived text of a CC BY-SA 4.0 / GFDL dump; a token form list is a derived work and stays outside",
        }
    if source == "kfreq-2003":
        return {
            "licence": KFREQ_LICENCE,
            "licence_source": "docs/MODES-MEASUREMENT.md §4 (KOGL Type 1 attribution); kfreq.zip inspection found no notice inside",
            "derivative_commit_policy": "aggregate counts only in the repository; attribution required for any reuse",
            "token_form_list_is_substantial_part": True,
            "token_form_list_commit_policy": "must stay outside the repository",
            "token_form_reason": "the survey's frequency indexes are the work itself; reproducing the table would be a substantial part",
        }
    # round-2 fetched data
    parts = pathlib.PurePosixPath(rel).parts
    if len(parts) >= 2 and parts[0] == "data":
        slug = parts[1]
        meta = round2_meta.get(slug, {})
        substantive, reason = ROUND2_POLICY.get(
            slug, (True, "licence not classified; token list stays outside the repository"))
        licence = meta.get("licence_name", "unknown (no meta.json found for this slug)")
        quote = meta.get("licence_quote", "")
        url = meta.get("licence_url", "")
        lic_source = "round-2 data/<slug>/meta.json"
        if url or quote:
            lic_source += f": {url} — {quote}"
        return {
            "licence": licence,
            "licence_source": lic_source,
            "derivative_commit_policy": "aggregate counts only (bulk data and token forms stay outside the repository)",
            "token_form_list_is_substantial_part": substantive,
            "token_form_list_commit_policy": ("must stay outside the repository" if substantive
                                              else "may be committed with attribution/notice, kept outside by repository rule"),
            "token_form_reason": reason,
        }
    if rel == "inventory.json" or rel.endswith("/meta.json"):
        return {
            "licence": "provenance metadata written by round-2 tools; no external data licence",
            "licence_source": "round-2 fetch_public_data.py / inventory.json.meta.json",
            "derivative_commit_policy": "metadata; not a data source",
            "token_form_list_is_substantial_part": False,
            "token_form_list_commit_policy": "not a token source",
            "token_form_reason": "provenance record",
        }
    return {
        "licence": "round-2 study code/artefact; source licences recorded per fetched artefact in inventory.json",
        "licence_source": "round-2 inventory.json and per-script meta.json",
        "derivative_commit_policy": "not a training data source; outside repository",
        "token_form_list_is_substantial_part": False,
        "token_form_list_commit_policy": "not a token source",
        "token_form_reason": "round-2 code/checkpoint/evaluation artefact",
    }


USED_ROUND2_FILES = {
    "data/tldr/tldr-main.tar.gz",
    "data/man_pages/man-pages-6.20.tar.xz",
    "data/python_docs/py-modindex.html",
    "data/rust_docs/std-all.html",
    "data/requests/requests-main.tar.gz",
    "data/flask/flask-main.tar.gz",
    "data/dotfiles/dotfiles-main.tar.gz",
    "data/stackexchange/unix.stackexchange-questions.json",
    "data/stackexchange/stackoverflow-questions.json",
    "data/kowiki/kowiki-intros.jsonl",
    "inventory.json",
}


def build_inventory(args) -> tuple[list[dict], dict]:
    round2_meta = _round2_meta(pathlib.Path(args.round2))
    roots = [
        ("aihub-records-corpus", pathlib.Path(args.aihub_records)),
        ("kowiki-dump", pathlib.Path(args.kowiki_dump)),
        ("kfreq-2003", pathlib.Path(args.kfreq_dir)),
        ("round2", pathlib.Path(args.round2)),
    ]
    entries = []
    skipped = {}
    for source, root in roots:
        if not root.is_dir():
            skipped[source] = f"missing directory: {root}"
            continue
        for p in sorted(root.rglob("*")):
            if not p.is_file():
                continue
            rel = p.relative_to(root).as_posix()
            if source == "round2":
                parts = pathlib.PurePosixPath(rel).parts
                if parts and (parts[0] in ("pydeps", "__pycache__")
                              or "__pycache__" in parts):
                    continue
            policy = _policy_for(source, rel, round2_meta)
            if source == "aihub-records-corpus":
                used = rel in ("624-ko.txt", "624-ko.provenance.json") or (
                    rel.endswith("TS1.zip") and "030" in rel)
            elif source == "kowiki-dump":
                used = rel in ("kowiki.xml", "wiki_ko_clean.txt")
            elif source == "kfreq-2003":
                used = rel == "kfreq.zip"
            else:
                used = rel in USED_ROUND2_FILES
            entries.append({
                "source": source,
                "path": str(p),
                "relative_path": rel,
                "size_bytes": p.stat().st_size,
                "sha256": sha256_file(p),
                "what": _describe_known(source, rel),
                "used_by_builder": used,
                **policy,
            })
    entries.sort(key=lambda e: (e["source"], e["relative_path"]))
    scope = {
        "roots": {source: str(root) for source, root in roots if root.is_dir()},
        "missing_roots": skipped,
        "skipped_round2_dirs": ["pydeps", "__pycache__"],
        "note": "every file under the four data roots is inventoried; round-2 pydeps/ "
                "and __pycache__ are Python dependencies, not input data",
    }
    return entries, scope


# ------------------------------------------------------------------ readers

def _mark_missing(stats: dict, source: str, path: pathlib.Path) -> None:
    raise SystemExit(f"build-ranker-base-data: missing input for {source}: {path}")


def _missing_required_inputs(args) -> list[str]:
    """Every data root and source file the builder expects, checked up front.

    A missing root or file is an error that names the path; it is never a
    source that silently contributes 0 tokens.
    """
    missing: list[str] = []

    def need_dir(label: str, p: pathlib.Path) -> None:
        if not p.is_dir():
            missing.append(f"{label} directory not found: {p}")

    def need_file(label: str, p: pathlib.Path) -> None:
        if not p.is_file():
            missing.append(f"{label} not found: {p}")

    def need_glob(label: str, directory: pathlib.Path, pattern: str) -> None:
        if not directory.is_dir():
            missing.append(f"{label} directory not found: {directory}")
        elif not any(p.is_file() for p in directory.glob(pattern)):
            missing.append(f"{label} not found: {directory}/{pattern}")

    aihub = pathlib.Path(args.aihub_records)
    kowiki = pathlib.Path(args.kowiki_dump)
    kfreq = pathlib.Path(args.kfreq_dir)
    round2 = pathlib.Path(args.round2)
    need_dir("AI Hub records root", aihub)
    need_dir("Korean Wikipedia dump root", kowiki)
    need_dir("2003 survey root", kfreq)
    need_dir("round-2 root", round2)
    if aihub.is_dir():
        need_file("AI Hub 624 Hangul frequency list", aihub / "624-ko.txt")
        need_file("AI Hub 624 provenance", aihub / "624-ko.provenance.json")
        if not any(p.is_file() and "030" in p.as_posix()
                   for p in aihub.rglob("TS1.zip")):
            missing.append(f"AI Hub 030 raw archive (030.../TS1.zip) not found under: {aihub}")
    if kowiki.is_dir():
        need_file("Korean Wikipedia XML dump", kowiki / "kowiki.xml")
        need_file("Korean Wikipedia derived frequency list", kowiki / "wiki_ko_clean.txt")
    if kfreq.is_dir():
        need_file("2003 survey archive", kfreq / "kfreq.zip")
    if round2.is_dir():
        need_file("round-2 inventory", round2 / "inventory.json")
        data = round2 / "data"
        need_file("tldr pages tarball", data / "tldr" / "tldr-main.tar.gz")
        need_glob("man-pages tarball", data / "man_pages", "*.tar.xz")
        need_file("Python docs module index", data / "python_docs" / "py-modindex.html")
        need_file("Rust std index", data / "rust_docs" / "std-all.html")
        need_glob("requests source tarball", data / "requests", "*.tar.gz")
        need_glob("flask source tarball", data / "flask", "*.tar.gz")
        need_glob("dotfiles tarball", data / "dotfiles", "*.tar.gz")
        need_file("Stack Exchange unix sample",
                  data / "stackexchange" / "unix.stackexchange-questions.json")
        need_file("Stack Exchange Stack Overflow sample",
                  data / "stackexchange" / "stackoverflow-questions.json")
        need_file("Korean Wikipedia intros", data / "kowiki" / "kowiki-intros.jsonl")
    return missing


def read_freq_list(path, cls, source, counters, stats, scan_limit, kind="frequency-list"):
    if not path.is_file():
        _mark_missing(stats, source, path)
        return
    c = collections.Counter()
    rows = non_tab = valid = 0
    prev = None
    descending = True
    with open(path, encoding="utf-8", errors="replace") as fh:
        for line in fh:
            if rows >= scan_limit:
                break
            rows += 1
            line = line.rstrip("\r\n")
            if "\t" not in line:
                non_tab += 1
                continue
            form, raw_count = line.split("\t", 1)
            form = form.strip()
            try:
                count = int(raw_count.strip().split()[0].replace(",", ""))
            except (ValueError, IndexError):
                continue
            if prev is not None and count > prev:
                descending = False
            prev = count
            if cls == "hangul":
                tok = unicodedata.normalize("NFC", form)
                if not re.fullmatch(r"[가-힣]{1,%d}" % MAX_HANGUL_LEN, tok):
                    continue
            else:
                tok = form
                if not re.fullmatch(r"[A-Za-z][A-Za-z0-9_'-]{1,23}", tok):
                    continue
            valid += 1
            c[tok] += count
    counters[cls][source] = c
    stats[source] = {
        "kind": kind,
        "file": str(path),
        "rows_scanned": rows,
        "non_tab_rows": non_tab,
        "valid_rows": valid,
        "tokens_collected": len(c),
        "descending_verified_in_scan": descending,
    }


def read_kfreq(root, counters, stats, meta_extra):
    zpath = root / "kfreq.zip"
    if not zpath.is_file():
        _mark_missing(stats, "kfreq-words", zpath)
    targets = [
        ("단어_빈도색인", "kfreq-words"),
        ("고유명사_빈도색인", "kfreq-propernouns"),
        ("조사_빈도색인", "kfreq-particles"),
        ("어미_빈도색인", "kfreq-endings"),
    ]
    with zipfile.ZipFile(zpath) as z:
        names = [zip_member_name(i) for i in z.infolist()]
        notice_names = [n for n in names
                        if re.search(r"(notice|readme|license|공지|안내|저작|이용)", n, re.I)]
        comment = z.comment.decode("utf-8", "replace") if z.comment else ""
        notice = None
        if notice_names:
            for info in z.infolist():
                if zip_member_name(info) in notice_names:
                    notice = z.read(info)[:1000].decode("utf-8", "replace")
                    break
        meta_extra["kfreq_archive"] = {
            "members": names,
            "zip_comment_empty": comment == "",
            "notice_members": notice_names,
            "notice_inside_archive": notice,
            "notice_result": ("notice read from archive" if notice else
                              "no notice/readme inside kfreq.zip; terms recorded from docs/MODES-MEASUREMENT.md §4"),
        }
        for info in z.infolist():
            name = zip_member_name(info)
            source = next((src for pat, src in targets if pat in name), None)
            if source is None:
                continue
            c = collections.Counter()
            text = z.read(info).decode("cp949", "replace")
            lines = text.splitlines()
            rows_parsed = 0
            bad_rows = 0
            if not lines:
                continue
            header = lines[0].split("\t")
            try:
                tok_idx = header.index("항목")
                freq_idx = header.index("빈도")
            except ValueError:
                stats[source] = {"file": str(zpath) + ":" + name, "parse_error": "header lacks 항목/빈도",
                                 "tokens_collected": 0}
                continue
            for line in lines[1:]:
                cols = line.split("\t")
                if len(cols) <= max(tok_idx, freq_idx):
                    bad_rows += 1
                    continue
                tok = re.sub(r"\d+$", "", cols[tok_idx].strip())
                tok = unicodedata.normalize("NFC", tok)
                try:
                    count = int(cols[freq_idx].replace(",", "").strip())
                except ValueError:
                    bad_rows += 1
                    continue
                if not re.fullmatch(r"[가-힣]{1,%d}" % MAX_HANGUL_LEN, tok):
                    continue
                c[tok] += count
                rows_parsed += 1
            counters["hangul"][source] = c
            stats[source] = {
                "kind": "2003-frequency-index",
                "file": str(zpath),
                "member": name,
                "rows_parsed": rows_parsed,
                "bad_rows": bad_rows,
                "tokens_collected": len(c),
            }


def strip_wiki_deterministic(corpus, text: str) -> str:
    """Self-contained wiki markup strip, identical on every host.

    mwparserfromhell is an optional parser (installed on the Windows host,
    absent on the paired Linux host). Calling tools/build-modes-corpus.py's
    strip_wiki() made the token counts depend on which host ran the build
    (measured 2026-12-19: 200,558 vs 200,556 pairs). This path uses only the
    stdlib regex strip plus the dump reader/HTML blocker from
    tools/build-modes-corpus.py, so Python 3.13 and 3.14 produce byte-identical
    tokens.
    """
    t = corpus._strip_html(text)
    t = re.sub(r"\{\{[^{}]*\}\}", " ", t)
    t = re.sub(r"\[\[(?:[^|\]]*\|)?([^\]]+)\]\]", r"\1", t)
    t = re.sub(r"\[https?://\S+\s+([^\]]+)\]", r"\1", t)
    return t


def read_kowiki_xml(root, counters, stats, max_pages, meta_extra, ctx=None):
    xml = root / "kowiki.xml"
    if not xml.is_file():
        _mark_missing(stats, "kowiki-sentences", xml)
    corpus = _load_tool("build-modes-corpus")
    bodies, page_meta = corpus.read_pages(xml, max_pages)
    c = collections.Counter()
    sentences = 0
    stripper = ("tools/build-ranker-base-data.py strip_wiki_deterministic "
                "(tools/build-modes-corpus.py read_pages/_strip_html; no optional parser)")
    for body in bodies:
        text = strip_wiki_deterministic(corpus, body)
        if ctx is not None:
            ctx.feed_text("kowiki-sentences", text)
        text = norm_text(text)
        sentences += len([s for s in SENT_SPLIT.split(text) if s.strip()])
        add_hangul(c, text)
    counters["hangul"]["kowiki-sentences"] = c
    stats["kowiki-sentences"] = {
        "kind": "sentence-source",
        "file": str(xml),
        "pages_read": len(bodies),
        "longest_body": page_meta.get("longest_body"),
        "sentences_read": sentences,
        "stripper": stripper,
        "tokens_collected": len(c),
    }
    meta_extra["kowiki_reader"] = {
        "pages_limit": max_pages,
        "stripper": stripper,
        "note": "the dump's own page order is not a random sample",
    }


def read_aihub_sentences(root, counters, stats, max_members, meta_extra, ctx=None):
    zips = sorted(root.rglob("TS1.zip"))
    if not zips:
        _mark_missing(stats, "aihub-sentences", root / "030.../TS1.zip")
    zpath = next((p for p in zips if "030" in p.as_posix()), zips[0])
    c = collections.Counter()
    sentences = bad_json = bad_schema = members_read = 0
    with zipfile.ZipFile(zpath) as z:
        infos = [i for i in z.infolist() if not i.is_dir() and i.filename.endswith(".json")]
        total = len(infos)
        for info in infos[:max_members]:
            members_read += 1
            raw = z.read(info).decode("utf-8", "replace").lstrip("\ufeff")
            try:
                obj = json.loads(raw)
            except json.JSONDecodeError:
                bad_json += 1
                continue
            if not isinstance(obj, dict) or "SJML" not in obj:
                bad_schema += 1
                continue
            for row in obj["SJML"].get("text") or []:
                if not isinstance(row, dict):
                    continue
                for field in ("title", "subtitle", "content"):
                    value = row.get(field)
                    if isinstance(value, str) and value:
                        if ctx is not None:
                            ctx.feed_text("aihub-sentences", value)
                        text = norm_text(value)
                        sentences += len([s for s in SENT_SPLIT.split(text) if s.strip()])
                        add_hangul(c, text)
    counters["hangul"]["aihub-sentences"] = c
    stats["aihub-sentences"] = {
        "kind": "sentence-source",
        "file": str(zpath),
        "members_total": total,
        "members_read": members_read,
        "bad_json": bad_json,
        "bad_schema": bad_schema,
        "sentences_read": sentences,
        "tokens_collected": len(c),
    }
    meta_extra["aihub_reader"] = {"members_limit": max_members, "archive": str(zpath)}


def read_round2(round2, counters, stats, meta_extra, ctx=None):
    data = round2 / "data"
    # 1. tldr: English command pages (latin-command) + pages.ko (hangul)
    p = data / "tldr" / "tldr-main.tar.gz"
    if p.is_file():
        en, ko = collections.Counter(), collections.Counter()
        pages_en = pages_ko = 0
        with tarfile.open(p, "r:gz") as tf:
            for m in tf:
                if not m.isfile() or not m.name.endswith(".md"):
                    continue
                f = tf.extractfile(m)
                if f is None:
                    continue
                if "/pages.ko/" in m.name:
                    pages_ko += 1
                    text = f.read(8192).decode("utf-8", "replace")
                    if ctx is not None:
                        ctx.feed_text("tldr-ko", text)
                    add_hangul(ko, text)
                elif "/pages" in m.name:
                    pages_en += 1
                    text = f.read(16384).decode("utf-8", "replace")
                    if ctx is not None:
                        ctx.feed_text("tldr-en", text)
                    add_latin(en, text)
        counters["latin-command"]["tldr-en"] = en
        counters["hangul"]["tldr-ko"] = ko
        stats["tldr-en"] = {"kind": "command", "file": str(p), "pages_read": pages_en,
                            "tokens_collected": len(en)}
        stats["tldr-ko"] = {"kind": "hangul", "file": str(p), "pages_read": pages_ko,
                            "tokens_collected": len(ko)}
    else:
        _mark_missing(stats, "tldr-en", p)
    # 2. man-pages
    p = next(iter(sorted((data / "man_pages").glob("*.tar.xz"))), data / "man_pages" / "man-pages.tar.xz")
    if p.is_file():
        c = collections.Counter()
        pages = 0
        with tarfile.open(p, "r:xz") as tf:
            for m in tf:
                if not m.isfile() or "/man/man" not in m.name:
                    continue
                pages += 1
                stem = pathlib.PurePosixPath(m.name).name.rsplit(".", 1)[0]
                add_latin(c, stem)
                f = tf.extractfile(m)
                if f is not None:
                    text = f.read(2500).decode("utf-8", "replace")
                    if ctx is not None:
                        ctx.feed_text("man-pages", stem + "\n" + text)
                    add_latin(c, text)
        counters["latin-command"]["man-pages"] = c
        stats["man-pages"] = {"kind": "command", "file": str(p), "pages_read": pages,
                              "tokens_collected": len(c)}
    else:
        _mark_missing(stats, "man-pages", p)
    # 3. python docs module index
    p = data / "python_docs" / "py-modindex.html"
    if p.is_file():
        h = p.read_text(encoding="utf-8", errors="replace")
        c = collections.Counter()
        chunks = re.findall(r"<code[^>]*>(.*?)</code>", h, re.S)
        chunk_text = " ".join(re.sub(r"<[^>]+>", " ", x) for x in chunks)
        add_latin(c, chunk_text)
        mods = re.findall(r"#module-([A-Za-z0-9_.]+)", h)
        if ctx is not None:
            ctx.feed_text("python-docs", chunk_text + "\n" + " ".join(mods))
        for mod in mods:
            add_latin(c, mod)
        counters["latin-identifier"]["python-docs"] = c
        stats["python-docs"] = {"kind": "identifier", "file": str(p), "tokens_collected": len(c)}
    else:
        _mark_missing(stats, "python-docs", p)
    # 4. rust std docs index
    p = data / "rust_docs" / "std-all.html"
    if p.is_file():
        h = p.read_text(encoding="utf-8", errors="replace")
        c = collections.Counter()
        rust_text = " ".join(re.findall(r">([A-Za-z_][A-Za-z0-9_]*)</a>", h))
        if ctx is not None:
            ctx.feed_text("rust-std", rust_text)
        add_latin(c, rust_text)
        counters["latin-identifier"]["rust-std"] = c
        stats["rust-std"] = {"kind": "identifier", "file": str(p), "tokens_collected": len(c)}
    else:
        _mark_missing(stats, "rust-std", p)
    # 5. permissive OSS Python sources
    for slug in ("requests", "flask"):
        p = next(iter(sorted((data / slug).glob("*.tar.gz"))), data / slug / f"{slug}.tar.gz")
        if not p.is_file():
            _mark_missing(stats, slug, p)
            continue
        c = collections.Counter()
        files = 0
        with tarfile.open(p, "r:gz") as tf:
            for m in tf:
                if not m.isfile() or not m.name.endswith(".py"):
                    continue
                files += 1
                f = tf.extractfile(m)
                if f is None:
                    continue
                src = f.read().decode("utf-8", "replace")
                if ctx is not None:
                    ctx.feed_text(slug, src)
                try:
                    for tok in tokenize.generate_tokens(io.StringIO(src).readline):
                        if tok.type == tokenize.NAME:
                            add_latin(c, tok.string)
                except Exception:
                    add_latin(c, " ".join(re.findall(r"[A-Za-z_][A-Za-z0-9_]*", src)))
        counters["latin-identifier"][slug] = c
        stats[slug] = {"kind": "identifier", "file": str(p), "files_read": files,
                       "tokens_collected": len(c)}
    # 6. dotfiles
    p = next(iter(sorted((data / "dotfiles").glob("*.tar.gz"))), data / "dotfiles" / "dotfiles.tar.gz")
    if p.is_file():
        c = collections.Counter()
        files = 0
        with tarfile.open(p, "r:gz") as tf:
            for m in tf:
                if not m.isfile() or m.size > 200000:
                    continue
                f = tf.extractfile(m)
                if f is None:
                    continue
                b = f.read()
                if b"\x00" in b[:200]:
                    continue
                files += 1
                text = b.decode("utf-8", "replace")
                if ctx is not None:
                    ctx.feed_text("dotfiles", text)
                add_latin(c, text)
        counters["latin-command"]["dotfiles"] = c
        stats["dotfiles"] = {"kind": "command", "file": str(p), "files_read": files,
                             "tokens_collected": len(c)}
    else:
        _mark_missing(stats, "dotfiles", p)
    # 7. Stack Exchange English samples
    for p in sorted((data / "stackexchange").glob("*.json")):
        if p.name == "meta.json":
            continue
        source = "stackexchange-unix" if "unix" in p.name else "stackexchange-so"
        obj = json.loads(p.read_text(encoding="utf-8"))
        c = collections.Counter()
        items = obj.get("items", [])
        for it in items:
            raw = (it.get("title") or "") + " " + (it.get("body") or "")
            text = html.unescape(re.sub(r"<[^>]+>", " ", raw))
            if ctx is not None:
                ctx.feed_text(source, text)
            add_latin(c, text)
        counters["latin-word"][source] = c
        stats[source] = {"kind": "word", "file": str(p), "items_read": len(items),
                         "tokens_collected": len(c)}
    # 8. Korean Wikipedia intros (round-2 Korean artefact)
    p = data / "kowiki" / "kowiki-intros.jsonl"
    if p.is_file():
        c = collections.Counter()
        records = 0
        with open(p, encoding="utf-8") as fh:
            for line in fh:
                if not line.strip():
                    continue
                records += 1
                r = json.loads(line)
                extract = r.get("extract") or ""
                if ctx is not None:
                    ctx.feed_text("kowiki-intros", extract)
                add_hangul(c, extract)
        counters["hangul"]["kowiki-intros"] = c
        stats["kowiki-intros"] = {"kind": "sentence-source", "file": str(p),
                                  "records_read": records, "sentences_read": records,
                                  "tokens_collected": len(c)}
    else:
        _mark_missing(stats, "kowiki-intros", p)
    # inventory.json is read for provenance; keep its sha in the meta
    inv = round2 / "inventory.json"
    if inv.is_file():
        meta_extra["round2_inventory_sha256"] = sha256_file(inv)


# ------------------------------------------------------------------- replay

def load_replay(layout: str, latin_layout: str, sim: pathlib.Path, data: pathlib.Path):
    mm = _load_tool("modes-metrics")
    kt = _load_tool("jamo-keytable")
    kt.SIM_OVERRIDE = sim
    kt.DATA = data
    mm.DATA = data
    mm.SIM = sim
    mm._KT = kt
    table, not_found = kt.build_table(layout)
    literals = mm.probe_literals(layout, sim, data)
    blob = {"layout": layout, "table": table, "literals": literals,
            "not_found": not_found, "jung_twins": kt.TWINS,
            "layout_sha256": sha256_file(data / "layouts" / f"{layout}.json")}
    us = json.loads((data / "layouts" / f"{latin_layout}.json").read_text(encoding="utf-8"))
    char_events = {}
    for key, forms in us["keys"].items():
        if len(key) != 1:
            continue
        for shift, field in ((0, "plain"), (1, "shift")):
            v = forms.get(field)
            if isinstance(v, str) and len(v) == 2 and v.startswith("="):
                char_events[v[1]] = (ord(key), shift)
    for key in us["keys"]:
        if len(key) == 1 and key not in char_events:
            char_events[key] = (ord(key), 0)
    return mm, blob, char_events


def select_tokens(class_name, sources, counters, stats, max_tokens, target_points,
                  tokens_per_source, keys_for, exclusions):
    """Round-robin across the class's sources, deduping tokens within the class."""
    lists = {}
    for source in sources:
        c = counters[class_name].get(source)
        if not c:
            lists[source] = []
            continue
        ordered = sorted(c.items(), key=lambda kv: (-kv[1], kv[0]))[:tokens_per_source]
        lists[source] = ordered
    iters = {s: iter(v) for s, v in lists.items() if v}
    active = [s for s in sources if s in iters]
    selected = []
    seen = set()
    points = 0
    while active and len(selected) < max_tokens and points < target_points:
        progressed = False
        for source in list(active):
            if len(selected) >= max_tokens or points >= target_points:
                break
            while True:
                try:
                    tok, count = next(iters[source])
                except StopIteration:
                    active.remove(source)
                    break
                if tok in seen:
                    exclusions["duplicate_token_across_sources"] += 1
                    continue
                events = keys_for(tok)
                if events is None:
                    exclusions["no_keys"] += 1
                    continue
                if not events:
                    exclusions["empty_keys"] += 1
                    continue
                seen.add(tok)
                selected.append((source, tok, count, events))
                points += len(events)
                progressed = True
                break
        if not progressed and not active:
            break
    return selected, points, {s: len(v) for s, v in lists.items()}


def render_pairs(selected_by_class, layout, sim, data, latin_layout=None):
    all_lines = []
    slices = []
    for cls in CLASSES:
        for source, tok, count, events in selected_by_class[cls]:
            start = len(all_lines)
            seq = ""
            for ev in events:
                seq += encode_event(ev)
                all_lines.append(seq)
            slices.append((cls, source, tok, count, events, start, len(all_lines)))
    if not all_lines:
        return [], [], collections.Counter(), ([] if latin_layout else None)
    cmd = [str(sim), "--data", str(data), "--layout", layout, "--batch"]
    r = subprocess_run(cmd, "\n".join(all_lines) + "\n")
    outs = r.stdout.splitlines()
    if len(outs) != len(all_lines):
        raise SystemExit(f"hunmin-sim --batch returned {len(outs)} lines for {len(all_lines)} prefixes")
    rendered = []
    for line in outs:
        o = json.loads(line)
        rendered.append(unicodedata.normalize(
            "NFC", (o.get("commit") or "") + (o.get("preedit") or "")))
    rendered_latin = None
    if latin_layout:
        cmd_l = [str(sim), "--data", str(data), "--layout", latin_layout, "--batch"]
        rl = subprocess_run(cmd_l, "\n".join(all_lines) + "\n")
        outs_l = rl.stdout.splitlines()
        if len(outs_l) != len(all_lines):
            raise SystemExit(f"hunmin-sim --batch ({latin_layout}) returned {len(outs_l)} "
                             f"lines for {len(all_lines)} prefixes")
        rendered_latin = []
        for line in outs_l:
            o = json.loads(line)
            rendered_latin.append(unicodedata.normalize(
                "NFC", (o.get("commit") or "") + (o.get("preedit") or "")))
    examples = []
    example_latin: typing.Optional[list] = [] if latin_layout else None
    accepted_tokens = []
    exclusions = collections.Counter()
    for cls, source, tok, count, events, start, end in slices:
        full = rendered[end - 1] if end > start else ""
        if cls == "hangul" and full != tok:
            exclusions["hangul_render_mismatch"] += 1
            continue
        accepted_tokens.append((cls, source, tok, count, events))
        for offset, prefix in enumerate(rendered[start:end]):
            nfd = unicodedata.normalize("NFD", prefix)
            if not nfd:
                exclusions["empty_prefix"] += 1
                continue
            if rendered_latin is not None:
                assert example_latin is not None
                latin_nfd = unicodedata.normalize("NFD", rendered_latin[start + offset])
                if not latin_nfd:
                    exclusions["empty_latin_prefix"] += 1
                    continue
                example_latin.append(latin_nfd)
            examples.append((cls, nfd, source, tok))
    return examples, accepted_tokens, exclusions, example_latin


def subprocess_run(cmd, stdin_text):
    import subprocess
    r = subprocess.run(cmd, input=stdin_text, text=True, encoding="utf-8",
                       errors="replace", capture_output=True, timeout=1800)
    if r.returncode != 0:
        raise SystemExit(f"{' '.join(cmd)} failed: {r.stderr.strip()[:400]}")
    return r


# ------------------------------------------------------------------- build

def run_build(args, out: pathlib.Path) -> dict:
    sim = pathlib.Path(args.sim)
    data = pathlib.Path(args.data)
    if not sim.is_file():
        raise SystemExit(f"hunmin-sim not found: {sim}")
    if not (data / "layouts" / f"{args.layout}.json").is_file():
        raise SystemExit(f"layout not found: {args.layout} under {data}")
    missing = _missing_required_inputs(args)
    if missing:
        raise SystemExit(
            "build-ranker-base-data: refusing to build because required input(s) "
            "are missing (a missing source must not silently produce 0):\n  - "
            + "\n  - ".join(missing))
    out.mkdir(parents=True, exist_ok=True)

    inventory, inventory_scope = build_inventory(args)
    counters = {cls: {} for cls in CLASSES}
    stats = {}
    meta_extra = {}

    # AI Hub: frequency list (stream head) + raw 030 TS1.zip sentences (head)
    aihub = pathlib.Path(args.aihub_records)
    prov = aihub / "624-ko.provenance.json"
    if prov.is_file():
        try:
            pj = json.loads(prov.read_text(encoding="utf-8"))
            meta_extra["aihub_624_provenance"] = {
                "what_this_is": pj.get("_provenance", {}).get("what_this_is"),
                "rows": pj.get("rows"),
                "hangul_forms": pj.get("hangul_forms"),
                "hangul_tokens": pj.get("hangul_tokens"),
            }
        except (OSError, json.JSONDecodeError):
            meta_extra["aihub_624_provenance"] = {"error": "unreadable provenance file"}
    read_freq_list(aihub / "624-ko.txt", "hangul", "aihub-ko", counters, stats,
                   args.scan_per_source)
    read_aihub_sentences(aihub, counters, stats, args.max_aihub_members, meta_extra)

    # Korean Wikipedia: derived frequency list (stream head) + XML dump sentences (head)
    kowiki = pathlib.Path(args.kowiki_dump)
    read_freq_list(kowiki / "wiki_ko_clean.txt", "hangul", "kowiki-clean", counters, stats,
                   args.scan_per_source)
    read_kowiki_xml(kowiki, counters, stats, args.max_korean_pages, meta_extra)

    # 2003 usage-frequency survey
    read_kfreq(pathlib.Path(args.kfreq_dir), counters, stats, meta_extra)

    # round-2 fetched public artefacts
    read_round2(pathlib.Path(args.round2), counters, stats, meta_extra)

    # Which sources feed each class (fixed order for determinism)
    class_sources = CLASS_SOURCES

    # A source that ran but collected nothing is the same silent-zero defect a
    # missing file was: refuse instead of reporting 0 for that source.
    empty_sources = []
    for source in EXPECTED_SOURCES:
        info = stats.get(source)
        if info is None:
            empty_sources.append(f"{source}: no reader produced a count")
        elif info.get("missing"):
            empty_sources.append(f"{source}: missing input {info.get('expected_path')}")
        elif info.get("tokens_collected", 0) <= 0:
            empty_sources.append(f"{source}: 0 tokens collected from {info.get('file', '?')}")
    if empty_sources:
        raise SystemExit(
            "build-ranker-base-data: refusing to build because source(s) are "
            "missing or empty (a silent 0 is not a measurement):\n  - "
            + "\n  - ".join(empty_sources))

    mm, replay_blob, char_events = load_replay(args.layout, args.latin_layout, sim, data)

    def keys_for_hangul(tok):
        events, missing = mm.hangul_events(tok, replay_blob["table"], replay_blob["literals"])
        if missing:
            return None
        return events

    def keys_for_latin(tok):
        ev = []
        for ch in tok:
            if ch not in char_events:
                return None
            ev.append(char_events[ch])
        return ev

    exclusions = collections.Counter()
    selected_by_class = {}
    selection_info = {}
    for cls in CLASSES:
        keys_for = keys_for_hangul if cls == "hangul" else keys_for_latin
        sel, pts, available = select_tokens(
            cls, class_sources[cls], counters, stats, args.max_tokens_per_class,
            args.target_per_class, args.tokens_per_source, keys_for, exclusions)
        selected_by_class[cls] = sel
        selection_info[cls] = {
            "sources": class_sources[cls],
            "tokens_cap": args.max_tokens_per_class,
            "decision_points_cap": args.target_per_class,
            "tokens_per_source_cap": args.tokens_per_source,
            "tokens_selected_before_validation": len(sel),
            "decision_points_before_validation": pts,
            "unique_tokens_available_per_source": available,
        }

    two_channel = bool(getattr(args, "two_channel_keys", False))
    if two_channel and not (data / "layouts" / f"{args.latin_layout}.json").is_file():
        raise SystemExit(f"latin layout not found: {args.latin_layout} under {data}")
    examples, accepted_tokens, render_exclusions, example_latin = render_pairs(
        selected_by_class, args.layout, sim, data,
        latin_layout=args.latin_layout if two_channel else None)
    exclusions.update(render_exclusions)
    if not examples:
        raise SystemExit("no training pairs rendered — refusing to write an empty set")
    if two_channel and len(example_latin or []) != len(examples):
        raise SystemExit("two-channel rendering lost alignment with examples")

    requested_windows = tuple(
        w for w in (getattr(args, "context_windows", "") or "").split(",") if w)
    bad_windows = [w for w in requested_windows if w not in CONTEXT_WINDOWS]
    if bad_windows:
        raise SystemExit("unknown --context-windows value(s): "
                         + ", ".join(bad_windows)
                         + " (known: " + ", ".join(CONTEXT_WINDOWS) + ")")
    requested_windows = tuple(w for w in CONTEXT_WINDOWS if w in requested_windows)
    context_meta = None
    example_contexts = None
    if requested_windows:
        wanted = {tok for _, _, _, tok in examples}
        ctx = collect_contexts(args, wanted)
        ctx_cache: dict = {}
        example_contexts = []
        counts_ctx = collections.Counter()
        tokens_with_ctx = set()
        w1_scripts = collections.Counter()
        w1_lens = collections.Counter()
        w1_kinds = collections.Counter()
        seg_len_buckets = collections.Counter()
        for cls, seq, source, tok in examples:
            w1, w3, seg = resolve_context(tok, source, ctx, ctx_cache)
            entry = {}
            if "w1" in requested_windows:
                entry["w1"] = w1
            if "w3" in requested_windows:
                entry["w3"] = w3
            if "segment" in requested_windows:
                entry["segment"] = seg
            example_contexts.append(entry)
            has_w1 = w1 != list(CTX_NONE)
            has_w3 = any(item[1:] != list(CTX_NONE) for item in w3)
            w3_n = sum(1 for item in w3 if item[1:] != list(CTX_NONE))
            counts_ctx["pairs_total"] += 1
            if has_w1:
                counts_ctx["pairs_with_w1"] += 1
                tokens_with_ctx.add(tok)
                w1_scripts[w1[0]] += 1
                w1_lens[w1[1]] += 1
                w1_kinds[w1[2]] += 1
            if has_w3:
                counts_ctx["pairs_with_w3_1plus"] += 1
            if w3_n >= 2:
                counts_ctx["pairs_with_w3_2plus"] += 1
            if w3_n >= 3:
                counts_ctx["pairs_with_w3_3plus"] += 1
            if seg:
                counts_ctx["pairs_with_segment_1plus"] += 1
            if len(seg) >= 4:
                counts_ctx["pairs_with_segment_4plus"] += 1
            nseg = len(seg)
            if nseg == 0:
                seg_len_buckets["0"] += 1
            elif nseg == 1:
                seg_len_buckets["1"] += 1
            elif nseg <= 3:
                seg_len_buckets["2-3"] += 1
            elif nseg <= 7:
                seg_len_buckets["4-7"] += 1
            else:
                seg_len_buckets["8+"] += 1
        context_meta = {
            "windows": list(requested_windows),
            "per_word": {
                "script": list(CTX_SCRIPTS),
                "length_bucket": list(CTX_LEN_BUCKETS),
                "kind": list(CTX_KINDS),
            },
            "columns": {w: f"pairs.tsv column {w} (compact JSON)" for w in requested_windows},
            "w1_format": "[script, length_bucket, kind] of the immediately previous word in the segment; all none at segment start",
            "w3_format": "[[1, script, length_bucket, kind], [2, ...], [3, ...]]; distance 1 is immediately previous, missing positions carry none",
            "segment_format": "list of [script, length_bucket, kind] for every word since the last line break or sentence punctuation, chronological order (last item is the immediately previous word)",
            "boundaries": "line breaks (LF/CR/CRLF) and sentence-ending punctuation . ! ? 。 ！ ？ reset the segment for all three windows",
            "tokenisation": "Hangul runs; path/flag command forms; Latin words/identifiers with internal dots; numbers; single punctuation/symbol characters; identical on every order-bearing public source",
            "attachment": "one context per selected token form: the most frequent immediate-previous-word feature signature in the same source if that source carries order (ties lexicographic, first occurrence of that signature supplies w3/segment), else the same in fixed source order (" + ", ".join(CONTEXT_SOURCE_ORDER) + "); tokens absent from order-bearing sources get the none feature",
            "counts": {
                "pairs_total": counts_ctx.get("pairs_total", 0),
                "pairs_with_w1": counts_ctx.get("pairs_with_w1", 0),
                "pairs_with_w3_1plus": counts_ctx.get("pairs_with_w3_1plus", 0),
                "pairs_with_w3_2plus": counts_ctx.get("pairs_with_w3_2plus", 0),
                "pairs_with_w3_3plus": counts_ctx.get("pairs_with_w3_3plus", 0),
                "pairs_with_segment_1plus": counts_ctx.get("pairs_with_segment_1plus", 0),
                "pairs_with_segment_4plus": counts_ctx.get("pairs_with_segment_4plus", 0),
                "tokens_total": len(wanted),
                "tokens_with_any_context": len(tokens_with_ctx),
                "tokens_without_context": len(wanted) - len(tokens_with_ctx),
                "w1_script_counts": dict(sorted(w1_scripts.items())),
                "w1_length_bucket_counts": dict(sorted(w1_lens.items())),
                "w1_kind_counts": dict(sorted(w1_kinds.items())),
                "segment_length_bucket_counts": dict(sorted(seg_len_buckets.items())),
            },
            "no_personal_data": "context words come only from the public source inputs; no raw sentence or context text is written (features only)",
        }

    # Vocabulary: 0 = pad, 1 = unk, 2.. = sorted NFD characters.
    # With --two-channel-keys the vocabulary is the union of both channels so
    # one embedding table indexes the Hangul and Latin readings.
    chars = collections.Counter()
    hangul_chars = collections.Counter()
    for cls, seq, _, _ in examples:
        for ch in seq:
            chars[ch] += 1
            hangul_chars[ch] += 1
    if two_channel:
        for lseq in example_latin or []:
            for ch in lseq:
                chars[ch] += 1
    vocab_chars = sorted(chars)
    vocab = {ch: i + 2 for i, ch in enumerate(vocab_chars)}
    max_len = max(len(seq) for _, seq, _, _ in examples)
    max_len_latin = max((len(lseq) for lseq in (example_latin or [])), default=0)
    key_channels_meta = None
    if two_channel:
        per_class_pairs = collections.Counter()
        per_class_latin_max = {}
        for (cls, seq, _, _), lseq in zip(examples, example_latin or []):
            per_class_pairs[cls] += 1
            per_class_latin_max[cls] = max(per_class_latin_max.get(cls, 0), len(lseq))
        latin_chars = collections.Counter()
        for lseq in example_latin or []:
            for ch in lseq:
                latin_chars[ch] += 1
        key_channels_meta = {
            "enabled": True,
            "hangul_layout": args.layout,
            "latin_layout": args.latin_layout,
            "columns": {
                "hangul": "char_ids",
                "latin": "latin_ids",
            },
            "what_it_is": "each example's physical key prefix rendered through both layouts: char_ids is the NFD Hangul-layout preedit/commit reading, latin_ids is the NFD Latin-layout reading of the same key prefix; both index the union vocab.json",
            "counts": {
                "pairs_total": len(examples),
                "pairs_with_both_channels": sum(
                    1 for seq, lseq in zip(examples, example_latin or [])
                    if seq and lseq),
                "pairs_by_class": {cls: per_class_pairs.get(cls, 0) for cls in CLASSES},
                "latin_nonempty": sum(1 for lseq in (example_latin or []) if lseq),
                "latin_max_chars": max_len_latin,
                "latin_max_chars_by_class": {
                    cls: per_class_latin_max.get(cls, 0) for cls in CLASSES},
                "latin_unique_chars": len(latin_chars),
                "hangul_unique_chars": len(hangul_chars),
                "vocab_union_chars": len(vocab_chars),
            },
            "no_personal_data": "both channels are rendered from the public source tokens; no personal log is read",
        }

    vocab_path = out / "vocab.json"
    write_lf(vocab_path, json.dumps(
        {"chars": vocab_chars, "char_to_id": vocab, "pad": 0, "unk": 1},
        ensure_ascii=False, indent=1) + "\n")

    pairs_path = out / "pairs.tsv"
    with open(pairs_path, "w", encoding="utf-8", newline="\n") as f:
        if two_channel:
            assert example_latin is not None
            header = "class_id\tlabel\tchar_ids\tlatin_ids"
            if requested_windows:
                header += "\t" + "\t".join(requested_windows)
            f.write(header + "\n")
            for idx, (cls, seq, _, _) in enumerate(examples):
                ids = ",".join(str(vocab[ch]) for ch in seq)
                lids = ",".join(str(vocab[ch]) for ch in example_latin[idx])
                row = f"{CLASS_ID[cls]}\t{LABEL[cls]}\t{ids}\t{lids}"
                if requested_windows:
                    assert example_contexts is not None
                    cdict = example_contexts[idx]
                    extra = [json.dumps(cdict[w], ensure_ascii=False, separators=(",", ":"))
                             for w in requested_windows]
                    row += "\t" + "\t".join(extra)
                f.write(row + "\n")
        elif requested_windows:
            assert example_contexts is not None
            f.write("class_id\tlabel\tchar_ids\t" + "\t".join(requested_windows) + "\n")
            for (cls, seq, _, _), cdict in zip(examples, example_contexts):
                ids = ",".join(str(vocab[ch]) for ch in seq)
                extra = [json.dumps(cdict[w], ensure_ascii=False, separators=(",", ":"))
                         for w in requested_windows]
                f.write(f"{CLASS_ID[cls]}\t{LABEL[cls]}\t{ids}\t" + "\t".join(extra) + "\n")
        else:
            f.write("class_id\tlabel\tchar_ids\n")
            for cls, seq, _, _ in examples:
                ids = ",".join(str(vocab[ch]) for ch in seq)
                f.write(f"{CLASS_ID[cls]}\t{LABEL[cls]}\t{ids}\n")

    # Token frequency derivative: all tokens collected, with selected marker.
    selected_rows = {(cls, src, tok) for cls, src, tok, _, _ in accepted_tokens}
    tokens_path = out / "tokens.tsv"
    with open(tokens_path, "w", encoding="utf-8", newline="\n") as f:
        f.write("class\tsource\ttoken\tcount\tselected\n")
        for cls in CLASSES:
            for source in class_sources[cls]:
                c = counters[cls].get(source)
                if not c:
                    continue
                for tok, count in sorted(c.items(), key=lambda kv: (-kv[1], kv[0])):
                    mark = 1 if (cls, source, tok) in selected_rows else 0
                    f.write(f"{cls}\t{source}\t{tok}\t{count}\t{mark}\n")

    by_class_examples = collections.Counter(cls for cls, _, _, _ in examples)
    by_class_tokens = collections.Counter(cls for cls, _, _, _, _ in accepted_tokens)
    by_source = {}
    for cls, source, tok, count, events in accepted_tokens:
        entry = by_source.setdefault(source, {
            "class": cls,
            "tokens_used": 0,
            "decision_points": len(events),
        })
        entry["tokens_used"] += 1
    for source, entry in by_source.items():
        entry["decision_points"] = sum(
            len(ev) for _, src, _, _, ev in accepted_tokens if src == source)
    for source in stats:
        if source not in by_source:
            info = stats[source]
            by_source[source] = {
                "class": next((cls for cls in CLASSES if source in class_sources[cls]), "unknown"),
                "tokens_used": 0,
                "decision_points": 0,
                "tokens_collected": info.get("tokens_collected", 0),
                "missing": info.get("missing", False),
            }
        else:
            by_source[source]["tokens_collected"] = stats.get(source, {}).get("tokens_collected", 0)
            for key in ("sentences_read", "pages_read", "records_read", "items_read",
                        "members_read", "files_read", "rows_scanned", "rows_parsed"):
                if key in stats.get(source, {}):
                    by_source[source][key] = stats[source][key]

    # Licence decisions, rolled up per source root and round-2 slug.
    licence_decisions = collections.OrderedDict()
    for src in ("aihub-records-corpus", "kowiki-dump", "kfreq-2003"):
        sample = next((e for e in inventory if e["source"] == src), None)
        if sample:
            licence_decisions[src] = {
                k: sample[k] for k in ("licence", "licence_source",
                                       "derivative_commit_policy",
                                       "token_form_list_is_substantial_part",
                                       "token_form_list_commit_policy",
                                       "token_form_reason")
            }
    for entry in inventory:
        if entry["source"] != "round2":
            continue
        parts = pathlib.PurePosixPath(entry["relative_path"]).parts
        if len(parts) >= 2 and parts[0] == "data":
            slug = parts[1]
            if slug not in licence_decisions:
                licence_decisions[slug] = {
                    k: entry[k] for k in ("licence", "licence_source",
                                          "derivative_commit_policy",
                                          "token_form_list_is_substantial_part",
                                          "token_form_list_commit_policy",
                                          "token_form_reason")
                }

    gaps = [
        "no redistributable typed-message (chat/messenger-style, shortened-form) Korean corpus: none of the three collections or the round-2 artefacts provides one",
        "AI Hub raw corpora (030/119/006 zips) are use-only/no-redistribution; only aggregate counts are committed, token forms and pairs stay outside the repository",
        "Korean Wikipedia is encyclopedic prose; tldr-ko is terse command help; neither is colloquial typed Korean",
        "the 2003 frequency survey is stale as a measurement of what people type today and kfreq.zip contains no licence notice inside (terms recorded from docs/MODES-MEASUREMENT.md §4)",
        "Latin tokens are synthetic wrong-mode renderings of public tokens, not observed wrong-mode events; command/flag/path forms beyond the token regex are absent",
        "no held-out public validation set is built; evaluation remains the maintainer's log test split on this machine only",
        "the set answers word-level mode (Hangul vs Latin) only; it does not represent domain/register, sentence completion, next-word prediction, or the maintainer's personal vocabulary",
    ]
    meta = {
        "artifact": "ranker-base-training-pairs",
        "tool": "tools/build-ranker-base-data.py",
        "generated_utc": datetime.datetime.now(datetime.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ"),
        "question": "is this word typed in Hangul or in another mode?",
        "personal_data_rule": "The maintainer's own logs are not part of this base set and are not read by the builder; the only inputs are the four data directories passed on the command line.",
        "layout": args.layout,
        "latin_layout": args.latin_layout,
        "class_ids": CLASS_ID,
        "class_descriptions": CLASS_DESC,
        "labels": {"0": "Hangul", "1": "Latin"},
        "method": {
            "pairs": "one example per keystroke prefix (decision point) of each selected token, rendered as the NFD Hangul-layout preedit/commit text; label 0 Hangul, 1 Latin; class_id records the Latin source kind",
            "korean_keys": "tools/jamo-keytable.py build_table() + tools/modes-metrics.py probe_literals(), verified by hunmin-sim --batch; no hand-rolled key map",
            "latin_keys": f"physical keys mapped from libhunmin/data/layouts/{args.latin_layout}.json and replayed with hunmin-sim --batch --layout {args.layout}",
            "keytable": {
                "layout": args.layout,
                "layout_sha256": replay_blob["layout_sha256"],
                "not_found": replay_blob["not_found"],
                "literals_count": len(replay_blob["literals"]),
            },
            "tokenisation": {
                "hangul": "NFC [가-힣]{1,12}",
                "latin": "[A-Za-z][A-Za-z0-9_'-]{1,23}",
                "latin_sources": "round-2 artefacts only; AI Hub 624-en*.txt and NIKL Latin proper nouns are inventoried but not used for Latin",
                "sentences": "sentences are read only into Hangul token counts; raw sentence text is never written to the output directory",
            },
            "frequency_lists": "first scan_per_source valid rows of frequency-descending files, streaming; rows_scanned and descending_verified_in_scan recorded per source",
            "selection": {
                "ordering": "per-source descending count then token; round-robin across sources; deduplicated by token within a class; deterministic",
                "caps": {
                    "target_per_class": args.target_per_class,
                    "max_tokens_per_class": args.max_tokens_per_class,
                    "tokens_per_source": args.tokens_per_source,
                    "scan_per_source": args.scan_per_source,
                },
            },
            "readers": meta_extra,
            "output_format": {
                "pairs.tsv": "header class_id,label,char_ids; char ids index vocab.json (0 pad, 1 unk, 2.. chars)",
                "tokens.tsv": "header class,source,token,count,selected; token forms and counts are outside the repository",
                "vocab.json": "NFD character vocabulary",
            },
        },
        "sources": inventory_scope["roots"],
        "inventory_scope": inventory_scope,
        "inventory": inventory,
        "licence_decisions": licence_decisions,
        "counts": {
            "examples_total": len(examples),
            "by_class": {cls: by_class_examples.get(cls, 0) for cls in CLASSES},
            "tokens_used_by_class": {cls: by_class_tokens.get(cls, 0) for cls in CLASSES},
            "vocabulary_size": len(vocab_chars),
            "max_sequence_chars": max_len,
            "token_forms_used_total": len(accepted_tokens),
            "by_source": by_source,
        },
        "selection": selection_info,
        "exclusions": {
            **dict(exclusions),
            "skipped_or_missing_sources": sorted(s for s, v in stats.items() if v.get("missing")),
            "round2_dirs_not_inventoried": ["pydeps", "__pycache__"],
        },
        "gaps": gaps,
        "does_not_represent": [
            "typed-message or the maintainer's own usage distribution",
            "domain/register: encyclopedic Wikipedia prose and terse command help are not colloquial chat",
            "completion/context: only word-level Hangul-vs-Latin mode decision points are built, no sentence completion or next-word labels",
            "English/Latin tokens are synthetic wrong-mode renderings of public tokens, not observed wrong-mode user events",
            "real-proportion frequencies: classes and sources are capped/round-robined by construction, not sampled by real typing volume",
            "a held-out public validation split; the evaluation target remains the maintainer's log test split on this machine only",
        ],
        "files_written": ["meta.json", "pairs.tsv", "vocab.json", "tokens.tsv"],
    }
    if context_meta is not None:
        meta["context_features"] = context_meta
    if key_channels_meta is not None:
        meta["method"]["pairs"] = (
            "one example per keystroke prefix (decision point) of each selected token; "
            "with --two-channel-keys each example carries both readings of the same "
            "physical key prefix (char_ids Hangul layout, latin_ids Latin layout), "
            "both as NFD characters; label 0 Hangul, 1 Latin; class_id records the "
            "Latin source kind")
        meta["method"]["latin_keys"] = (
            f"physical keys mapped from libhunmin/data/layouts/{args.latin_layout}.json "
            f"and replayed with hunmin-sim --batch --layout {args.layout} (hangul channel) "
            f"and --layout {args.latin_layout} (latin channel)")
        meta["method"]["output_format"]["pairs.tsv"] = (
            "header class_id,label,char_ids,latin_ids[,context windows]; "
            "char_ids index vocab.json as the Hangul-layout reading; latin_ids index "
            "the same union vocab.json as the Latin-layout reading of the same keys")
        meta["key_channels"] = key_channels_meta
        meta["counts"]["max_latin_sequence_chars"] = max_len_latin
    meta_path = out / "meta.json"
    write_lf(meta_path, json.dumps(meta, ensure_ascii=False, indent=1) + "\n")
    return meta


# ---------------------------------------------------------------- selfcheck

def _build_fixture(root: pathlib.Path) -> dict:
    """A small synthetic fixture with all four input roots and their licences."""
    roots = {
        "aihub": root / "aihub-records-corpus",
        "kowiki": root / "kowiki-dump",
        "kfreq": root / "kfreq-2003",
        "round2": root / "round2",
    }
    for r in roots.values():
        r.mkdir(parents=True, exist_ok=True)
    # AI Hub fixture
    (roots["aihub"] / "624-ko.txt").write_text("사람\t10\n하나\t5\n나라\t2\n", encoding="utf-8")
    (roots["aihub"] / "624-ko.provenance.json").write_text(json.dumps({
        "_provenance": {"what_this_is": "synthetic fixture frequency list",
                        "source": {"licence": "AI Hub terms: use permitted, redistribution not"}}
    }, ensure_ascii=False), encoding="utf-8")
    (roots["aihub"] / "624-en-mixed.txt").write_text("api\t3\n", encoding="utf-8")
    zdir = roots["aihub"] / "030.fixture" / "1.Training"
    zdir.mkdir(parents=True)
    with zipfile.ZipFile(zdir / "TS1.zip", "w") as z:
        rec = {"SJML": {"header": {}, "text": [{
            "title": "제목", "subtitle": "", "content": "사람 나라 하나."}]}}
        z.writestr("sample.json", json.dumps(rec, ensure_ascii=False))
    # Korean Wikipedia fixture
    (roots["kowiki"] / "wiki_ko_clean.txt").write_text("사람\t7\n나라\t4\n문장\t2\n", encoding="utf-8")
    (roots["kowiki"] / "kowiki.xml").write_text(
        '<?xml version="1.0"?>\n<mediawiki>\n<page>\n<ns>0</ns>\n'
        '<text xml:space="preserve">\n사람 나라 하나.\n</text>\n</page>\n</mediawiki>\n',
        encoding="utf-8")
    (roots["kowiki"] / "stats.txt").write_text("fixture stats\n", encoding="utf-8")
    # 2003 survey fixture: EUC-KR/CP949 member inside kfreq.zip, no notice
    (roots["kfreq"] / "ranked.txt").write_text("사람\t10\n나라\t4\n", encoding="utf-8")
    with zipfile.ZipFile(roots["kfreq"] / "kfreq.zip", "w") as z:
        members = {
            "단어_빈도색인.txt": ("차례\t항목\t풀이\t품사\t빈도\t개수\r\n"
                                 "1\t사람01\t\t명\t9\t1\r\n"
                                 "2\t나라\t\t명\t4\t1\r\n"),
            "고유명사_빈도색인.txt": ("차례\t항목\t빈도\t개수\r\n"
                                       "1\t서울\t5\t1\r\n"),
            "조사_빈도색인.txt": ("차례\t항목\t품사\t빈도\t개수\r\n"
                                  "1\t은\t조\t8\t1\r\n"),
            "어미_빈도색인.txt": ("차례\t항목\t품사\t빈도\t개수\r\n"
                                  "1\t하다\t동\t6\t1\r\n"),
        }
        for member, content in members.items():
            z.writestr(member, content.encode("cp949"))
    # round-2 fixture
    r2 = roots["round2"]
    (r2 / "inventory.json").write_text(json.dumps({"artefacts": [], "sources": []}), encoding="utf-8")
    data = r2 / "data"
    for slug, licence, quote in [
        ("tldr", "CC-BY 4.0 (content); MIT (scripts/)", "CC-BY 4.0"),
        ("man_pages", "mixed free/open-source per page", "free/open-source"),
        ("python_docs", "PSF License Version 2", "PSF-2"),
        ("rust_docs", "Apache-2.0 OR MIT", "Apache-2.0 OR MIT"),
        ("requests", "Apache-2.0", "Apache-2.0"),
        ("flask", "BSD-3-Clause", "BSD-3-Clause"),
        ("dotfiles", "MIT", "MIT"),
        ("stackexchange", "CC BY-SA 4.0", "ShareAlike"),
        ("kowiki", "CC BY-SA 4.0 (and GFDL for some text)", "ShareAlike"),
    ]:
        (data / slug).mkdir(parents=True)
        (data / slug / "meta.json").write_text(json.dumps({
            "licence_name": licence, "licence_url": "fixture://" + slug,
            "licence_quote": quote}, ensure_ascii=False), encoding="utf-8")
    # tldr tarball
    import tarfile as _tar
    tdir = data / "tldr"
    with _tar.open(tdir / "tldr-main.tar.gz", "w:gz") as tf:
        for name, text in [
            ("tldr-main/pages/common/ls.md", "# ls\n\nList files with ls -la and grep.\n"),
            ("tldr-main/pages.ko/common/ls.md", "# ls\n\n파일 목록을 보여준다.\n"),
        ]:
            b = text.encode("utf-8")
            info = _tar.TarInfo(name)
            info.size = len(b)
            tf.addfile(info, io.BytesIO(b))
    (tdir / "LICENSE.md").write_text("CC-BY 4.0 fixture\n", encoding="utf-8")
    # man-pages tarball (xz)
    mp = data / "man_pages"
    with _tar.open(mp / "man-pages-fixture.tar.xz", "w:xz") as tf:
        b = ".TH LS 1\nls \\- list directory contents\nSYNOPSIS ls [OPTION]\n".encode("utf-8")
        info = _tar.TarInfo("man-pages-fixture/man/man1/ls.1")
        info.size = len(b)
        tf.addfile(info, io.BytesIO(b))
    # python docs index
    pd = data / "python_docs"
    (pd / "py-modindex.html").write_text(
        '<html><code>os module</code><a href="#module-json">json</a>'
        '<code>pathlib</code></html>\n', encoding="utf-8")
    # rust std index
    rd = data / "rust_docs"
    (rd / "std-all.html").write_text(
        '<html><a href="#">Vec</a> <a href="#">HashMap</a></html>\n', encoding="utf-8")
    # permissive source tarballs
    for slug, member, text in [
        ("requests", "requests-main/requests/__init__.py",
         "def get_session(url):\n    return url\n"),
        ("flask", "flask-main/src/flask/app.py",
         "class Flask:\n    def run_app(self):\n        pass\n"),
        ("dotfiles", "dotfiles-main/.bashrc",
         "alias ll='ls -la'\nexport EDITOR=vim\n"),
    ]:
        sd = data / slug
        with _tar.open(sd / f"{slug}-main.tar.gz", "w:gz") as tf:
            b = text.encode("utf-8")
            info = _tar.TarInfo(member)
            info.size = len(b)
            tf.addfile(info, io.BytesIO(b))
    # stackexchange questions
    se = data / "stackexchange"
    (se / "unix.stackexchange-questions.json").write_text(json.dumps({
        "items": [{"title": "How to list files", "body": "<p>Use ls and grep to list files.</p>"}]
    }), encoding="utf-8")
    (se / "stackoverflow-questions.json").write_text(json.dumps({
        "items": [{"title": "How to parse JSON", "body": "<p>Use json and parse text.</p>"}]
    }), encoding="utf-8")
    # kowiki intros
    kw = data / "kowiki"
    (kw / "kowiki-intros.jsonl").write_text(
        json.dumps({"extract": "사람 나라 하나."}, ensure_ascii=False) + "\n",
        encoding="utf-8")
    return roots


def _run_from_args(args, out: pathlib.Path) -> dict:
    return run_build(args, out)


def selfcheck(args) -> int:
    sim = pathlib.Path(args.sim)
    data = pathlib.Path(args.data)
    if not sim.is_file():
        print(f"skip: hunmin-sim not found at {sim} (77 = skip)")
        return 77
    if not (data / "layouts").is_dir():
        print(f"skip: layout data not found at {data} (77 = skip)")
        return 77
    with tempfile.TemporaryDirectory(prefix="ranker-base-selfcheck-") as td:
        root = pathlib.Path(td)
        roots = _build_fixture(root)
        out1 = root / "out1"
        out2 = root / "out2"

        def ns(out, use_roots=None, context_windows=""):
            r = use_roots or roots
            return argparse.Namespace(
                aihub_records=str(r["aihub"]),
                kowiki_dump=str(r["kowiki"]),
                kfreq_dir=str(r["kfreq"]),
                round2=str(r["round2"]),
                out=str(out),
                layout="sin3-p2-basic",
                latin_layout="us-qwerty",
                sim=str(sim),
                data=str(data),
                target_per_class=200,
                max_tokens_per_class=40,
                tokens_per_source=20,
                scan_per_source=50,
                max_korean_pages=2,
                max_aihub_members=2,
                context_windows=context_windows,
                two_channel_keys=False,
            )

        meta1 = _run_from_args(ns(out1), out1)
        meta2 = _run_from_args(ns(out2), out2)

        # 1. inventory covers every fixture file and hashes are right
        inv = meta1["inventory"]
        fixture_files = sorted(p for r in roots.values()
                               for p in r.rglob("*") if p.is_file())
        if len(inv) != len(fixture_files):
            raise SystemExit(f"selfcheck: inventory has {len(inv)} entries for "
                             f"{len(fixture_files)} fixture files")
        for entry in inv:
            p = pathlib.Path(entry["path"])
            if entry["size_bytes"] != p.stat().st_size:
                raise SystemExit(f"selfcheck: size mismatch for {p}")
            if entry["sha256"] != sha256_file(p):
                raise SystemExit(f"selfcheck: sha256 mismatch for {p}")
        for field in ("what", "licence", "licence_source",
                      "derivative_commit_policy", "token_form_list_is_substantial_part",
                      "token_form_list_commit_policy"):
            if any(field not in e for e in inv):
                raise SystemExit(f"selfcheck: inventory entry lacks {field}")

        # 2. counts by class are non-zero and sum to examples_total
        counts = meta1["counts"]
        by_class = counts["by_class"]
        for cls in CLASSES:
            if by_class.get(cls, 0) <= 0:
                raise SystemExit(f"selfcheck: class {cls} has no examples: {by_class}")
        if sum(by_class.values()) != counts["examples_total"]:
            raise SystemExit("selfcheck: by_class sum != examples_total")
        if counts["vocabulary_size"] <= 0 or counts["max_sequence_chars"] <= 0:
            raise SystemExit("selfcheck: empty vocabulary or sequence length")
        if counts["token_forms_used_total"] <= 0:
            raise SystemExit("selfcheck: no token forms used")

        # 3. pairs.tsv and vocab.json agree
        vocab = json.loads((out1 / "vocab.json").read_text(encoding="utf-8"))
        lines = (out1 / "pairs.tsv").read_text(encoding="utf-8").splitlines()
        if lines[0] != "class_id\tlabel\tchar_ids":
            raise SystemExit("selfcheck: bad pairs.tsv header")
        rows = lines[1:]
        if len(rows) != counts["examples_total"]:
            raise SystemExit("selfcheck: pairs.tsv row count mismatch")
        for line in rows[:200]:
            cid, label, ids = line.split("\t")
            cid = int(cid)
            label = int(label)
            if label != (0 if cid == 0 else 1):
                raise SystemExit("selfcheck: label/class mismatch")
            for i in ids.split(","):
                if int(i) < 2 or int(i) - 2 >= len(vocab["chars"]):
                    raise SystemExit("selfcheck: char id outside vocab")

        # 4. no raw sentence text in meta.json (sentences become token counts only)
        raw_meta = (out1 / "meta.json").read_text(encoding="utf-8")
        for sentence in ("사람 나라 하나", "파일 목록을 보여준다"):
            if sentence in raw_meta:
                raise SystemExit(f"selfcheck: raw sentence text leaked into meta.json: {sentence}")

        # 5. licence policy + no-notice finding
        by_source = {e["source"]: e for e in inv}
        if by_source["aihub-records-corpus"]["token_form_list_is_substantial_part"] is not True:
            raise SystemExit("selfcheck: AI Hub token form list must be a substantial part")
        if "must stay outside" not in by_source["aihub-records-corpus"]["token_form_list_commit_policy"]:
            raise SystemExit("selfcheck: AI Hub token forms must stay outside")
        if "Type 1 attribution" not in by_source["kfreq-2003"]["licence"]:
            raise SystemExit("selfcheck: survey licence missing")
        if meta1["method"]["readers"]["kfreq_archive"]["notice_inside_archive"] is not None:
            raise SystemExit("selfcheck: fixture has no notice; reader invented one")
        ar = next(e for e in inv if e["source"] == "round2"
                  and e["relative_path"].startswith("data/tldr/"))
        if "CC-BY" not in ar["licence"]:
            raise SystemExit("selfcheck: round-2 licence not read from meta.json")

        # 6. personal-data rule recorded; determinism of pairs/tokens
        if "logs are not" not in meta1["personal_data_rule"]:
            raise SystemExit("selfcheck: personal-data rule missing")
        if "strip_wiki_deterministic" not in meta1["method"]["readers"]["kowiki_reader"]["stripper"]:
            raise SystemExit("selfcheck: kowiki reader is not on the deterministic stripper")
        for name in ("pairs.tsv", "tokens.tsv", "vocab.json"):
            if (out1 / name).read_bytes() != (out2 / name).read_bytes():
                raise SystemExit(f"selfcheck: {name} is not deterministic")
            if b"\r\n" in (out1 / name).read_bytes():
                raise SystemExit(f"selfcheck: {name} is not LF-only on this host")
        if meta1["counts"] != meta2["counts"]:
            raise SystemExit("selfcheck: counts are not deterministic")
        if "context_features" in meta1:
            raise SystemExit("selfcheck: default build must not attach context features")

        # 6b. optional context windows attach features and stay deterministic
        out3 = root / "out3"
        out4 = root / "out4"
        meta3 = _run_from_args(
            ns(out3, context_windows="w1,w3,segment"), out3)
        meta4 = _run_from_args(
            ns(out4, context_windows="w1,w3,segment"), out4)
        if "context_features" not in meta3:
            raise SystemExit("selfcheck: context meta missing with option")
        cf = meta3["context_features"]
        if cf.get("windows") != ["w1", "w3", "segment"]:
            raise SystemExit("selfcheck: context meta did not record the windows")
        ctf = cf.get("counts", {})
        if ctf.get("pairs_total") != meta3["counts"]["examples_total"]:
            raise SystemExit("selfcheck: context pairs_total mismatch")
        if ctf.get("pairs_with_w1", 0) <= 0:
            raise SystemExit("selfcheck: context option attached no w1 context")
        if ctf.get("pairs_with_segment_1plus", 0) <= 0:
            raise SystemExit("selfcheck: context option attached no segment context")
        lines3 = (out3 / "pairs.tsv").read_text(encoding="utf-8").splitlines()
        if lines3[0] != "class_id\tlabel\tchar_ids\tw1\tw3\tsegment":
            raise SystemExit("selfcheck: bad context pairs.tsv header")
        rows0 = (out1 / "pairs.tsv").read_text(encoding="utf-8").splitlines()[1:]
        rows3 = lines3[1:]
        if len(rows3) != len(rows0):
            raise SystemExit("selfcheck: context changed the pair count")
        if any(r3.split("\t")[:3] != r0.split("\t")[:3]
               for r0, r3 in zip(rows0, rows3)):
            raise SystemExit("selfcheck: context changed the default pair columns")
        for line in rows3[:200]:
            parts = line.split("\t")
            if len(parts) != 6:
                raise SystemExit("selfcheck: context row does not have 6 columns")
            w1 = json.loads(parts[3])
            w3 = json.loads(parts[4])
            seg = json.loads(parts[5])
            if not (isinstance(w1, list) and len(w1) == 3):
                raise SystemExit("selfcheck: w1 is not a 3-item feature list")
            if len(w3) != 3 or [x[0] for x in w3] != [1, 2, 3]:
                raise SystemExit("selfcheck: w3 does not carry distances 1,2,3")
            for feat in [w1] + [x[1:] for x in w3] + seg:
                if len(feat) != 3:
                    raise SystemExit("selfcheck: context word feature is not 3 items")
                if (feat[0] not in CTX_SCRIPTS or feat[1] not in CTX_LEN_BUCKETS
                        or feat[2] not in CTX_KINDS):
                    raise SystemExit(f"selfcheck: bad context feature value {feat}")
            if not isinstance(seg, list):
                raise SystemExit("selfcheck: segment is not a list")
        raw_meta3 = (out3 / "meta.json").read_text(encoding="utf-8")
        for sentence in ("사람 나라 하나", "파일 목록을 보여준다"):
            if sentence in raw_meta3:
                raise SystemExit("selfcheck: raw context text leaked into meta.json")
        for name in ("pairs.tsv", "vocab.json", "tokens.tsv"):
            if (out3 / name).read_bytes() != (out4 / name).read_bytes():
                raise SystemExit(f"selfcheck: context {name} is not deterministic")
            if b"\r\n" in (out3 / name).read_bytes():
                raise SystemExit(f"selfcheck: context {name} is not LF-only")
        if meta3["counts"] != meta4["counts"]:
            raise SystemExit("selfcheck: context counts are not deterministic")

        # 6c. optional two-channel keys stay aligned and deterministic
        out5 = root / "out5"
        out6 = root / "out6"
        ns5 = ns(out5, context_windows="w1,w3,segment")
        ns5.two_channel_keys = True
        ns6 = ns(out6, context_windows="w1,w3,segment")
        ns6.two_channel_keys = True
        meta5 = _run_from_args(ns5, out5)
        meta6 = _run_from_args(ns6, out6)
        if "key_channels" not in meta5:
            raise SystemExit("selfcheck: key_channels meta missing with option")
        kc = meta5["key_channels"]
        if kc.get("latin_layout") != "us-qwerty" or kc.get("hangul_layout") != "sin3-p2-basic":
            raise SystemExit("selfcheck: key_channels did not record both layouts")
        kcc = kc.get("counts", {})
        if kcc.get("pairs_total") != meta5["counts"]["examples_total"]:
            raise SystemExit("selfcheck: key_channels pairs_total mismatch")
        if kcc.get("pairs_with_both_channels") != meta5["counts"]["examples_total"]:
            raise SystemExit("selfcheck: two-channel pairs not all aligned")
        if kcc.get("latin_nonempty", 0) != meta5["counts"]["examples_total"]:
            raise SystemExit("selfcheck: latin channel empty on some pairs")
        if "max_latin_sequence_chars" not in meta5["counts"]:
            raise SystemExit("selfcheck: two-channel latin max length missing")
        lines5 = (out5 / "pairs.tsv").read_text(encoding="utf-8").splitlines()
        if lines5[0] != "class_id\tlabel\tchar_ids\tlatin_ids\tw1\tw3\tsegment":
            raise SystemExit("selfcheck: bad two-channel pairs.tsv header")
        rows5 = lines5[1:]
        if len(rows5) != len(rows0):
            raise SystemExit("selfcheck: two-channel changed the pair count")
        vocab5 = json.loads((out5 / "vocab.json").read_text(encoding="utf-8"))
        vchars5 = vocab5["chars"]
        for line in rows5[:200]:
            parts = line.split("\t")
            if len(parts) != 7:
                raise SystemExit("selfcheck: two-channel row does not have 7 columns")
            h_ids = [int(x) for x in parts[2].split(",")]
            l_ids = [int(x) for x in parts[3].split(",")]
            if not h_ids or not l_ids:
                raise SystemExit("selfcheck: two-channel row has an empty channel")
            h_text = "".join(vchars5[i - 2] for i in h_ids)
            l_text = "".join(vchars5[i - 2] for i in l_ids)
            if not h_text or not l_text:
                raise SystemExit("selfcheck: two-channel decoded empty text")
            json.loads(parts[4]); json.loads(parts[5]); json.loads(parts[6])
        for name in ("pairs.tsv", "vocab.json", "tokens.tsv"):
            if (out5 / name).read_bytes() != (out6 / name).read_bytes():
                raise SystemExit(f"selfcheck: two-channel {name} is not deterministic")
            if b"\r\n" in (out5 / name).read_bytes():
                raise SystemExit(f"selfcheck: two-channel {name} is not LF-only")
        if meta5["counts"] != meta6["counts"]:
            raise SystemExit("selfcheck: two-channel counts are not deterministic")
        if (out3 / "pairs.tsv").read_bytes() == (out5 / "pairs.tsv").read_bytes():
            raise SystemExit("selfcheck: two-channel option did not change pairs.tsv")

        # 7. a missing data root or source file must fail loudly, writing nothing
        for label, remove in (("source file kowiki.xml", ("kowiki", "kowiki.xml")),
                              ("data root aihub-records-corpus", ("aihub", None))):
            bad_roots = _build_fixture(root / ("bad-" + remove[0] + "-" + str(remove[1])))
            if remove[1] is None:
                shutil.rmtree(bad_roots[remove[0]])
            else:
                (bad_roots[remove[0]] / remove[1]).unlink()
            bad_out = root / ("badout-" + remove[0] + "-" + str(remove[1]))
            try:
                _run_from_args(ns(bad_out, bad_roots), bad_out)
                raise SystemExit(f"selfcheck: builder accepted missing {label}")
            except SystemExit as exc:
                msg = str(exc)
                if "missing" not in msg.lower():
                    raise SystemExit(f"selfcheck: {label} error did not say missing: {msg}")
                if remove[1] is not None and remove[1] not in msg:
                    raise SystemExit(f"selfcheck: {label} error did not name {remove[1]}: {msg}")
                if remove[1] is None and "aihub-records-corpus" not in msg:
                    raise SystemExit(f"selfcheck: {label} error did not name the root: {msg}")
            if bad_out.exists():
                raise SystemExit(f"selfcheck: builder wrote output despite missing {label}")

    print(f"OK  ranker-base-data selfcheck: classes {by_class}, "
          f"vocab {counts['vocabulary_size']}, inventory {len(inv)} files")
    return 0


# ---------------------------------------------------------------------- CLI

def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description=(__doc__ or "").splitlines()[0])
    ap.add_argument("--aihub-records", type=pathlib.Path)
    ap.add_argument("--kowiki-dump", type=pathlib.Path)
    ap.add_argument("--kfreq-dir", type=pathlib.Path)
    ap.add_argument("--round2", type=pathlib.Path)
    ap.add_argument("--out", type=pathlib.Path)
    ap.add_argument("--layout", default="sin3-p2-basic")
    ap.add_argument("--latin-layout", default="us-qwerty")
    ap.add_argument("--sim", type=pathlib.Path, default=REPO / "build" / "hunmin-sim")
    ap.add_argument("--data", type=pathlib.Path, default=DATA)
    ap.add_argument("--target-per-class", type=int, default=60000)
    ap.add_argument("--max-tokens-per-class", type=int, default=12000)
    ap.add_argument("--tokens-per-source", type=int, default=3000)
    ap.add_argument("--scan-per-source", type=int, default=8000)
    ap.add_argument("--max-korean-pages", type=int, default=200)
    ap.add_argument("--max-aihub-members", type=int, default=40)
    ap.add_argument("--context-windows", default="",
                    help="optional comma-separated context windows to attach: "
                         "w1,w3,segment (default empty = no context columns)")
    ap.add_argument("--two-channel-keys", action="store_true",
                    help="render each example's key prefix through both layouts "
                         "(Hangul reading in char_ids, Latin reading in latin_ids) "
                         "and use the union vocabulary; default off keeps round-4 bytes")
    ap.add_argument("--selfcheck", action="store_true")
    args = ap.parse_args(argv)

    if args.selfcheck:
        return selfcheck(args)
    for name in ("aihub_records", "kowiki_dump", "kfreq_dir", "round2", "out"):
        if getattr(args, name) is None:
            ap.error(f"--{name.replace('_', '-')} is required for a build "
                     "(or pass --selfcheck)")
    meta = run_build(args, pathlib.Path(args.out))
    c = meta["counts"]
    print(f"wrote {args.out}: {c['examples_total']} examples, "
          f"classes {c['by_class']}, vocab {c['vocabulary_size']}, "
          f"tokens {c['token_forms_used_total']}")
    print(f"meta: {pathlib.Path(args.out) / 'meta.json'}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
