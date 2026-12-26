#!/usr/bin/env python3
# SPDX-License-Identifier: LGPL-2.1-or-later
"""Build the FE24 shared candidate-model data directory (#456).

The generated artifact may be committed, installed or packaged with its source
attribution and terms: the AI Hub part of B11 is resolved by the maintainer
ruling of 2026-12-21 (docs/DESIGN-CANDIDATE-MODEL.md §4.1: with source
attribution AI Hub data may be used for non-profit research/development and
derivative works may be distributed; raw originals must not be redistributed,
committed or packaged). This tool takes every source path as an argument and
never hardcodes a personal or external path; raw corpora, sentences and
personal text stay out of the repository and packages.

Inputs:
  --sentences JSONL with a "text" field (public training sentences; Hangul runs
              supply M1 word bigram/trigram context counts and, when --counts
              is absent, the word-frequency counts too)
  --counts    TSV "word<TAB>count" or header TSV with token/count (and optional
              class/source columns; class=hangul rows are summed by token) as
              the authoritative word-frequency table"
  --pair surface:layout (repeatable; e.g. physical:sin3-p2-basic,
              onscreen:dubeolsik)
  --data     layout/compose data directory (libhunmin/data)
  --sim      hunmin-sim binary used for key replay verification
  --out      candidate data directory to create (e.g. /tmp/candidate-data)
  --licence / --licence-file   terms/provenance text recorded in meta.json and
              LICENSE.md (required: an artefact without provenance is not
              evidence)

Key sequences are derived from each layout's own data through the engine
(tools/jamo-keytable.py slot probe + hunmin-sim --batch replay verification),
never a hand-written jamo map. Output is deterministic: sorted UTF-8 words,
sorted canonical key bytes, sorted sparse contexts and no timestamps.
"""
import argparse
import collections
import datetime  # noqa: F401  (kept out of output for determinism)
import hashlib
import importlib.util
import json
import math
import pathlib
import re
import struct
import subprocess
import sys
import unicodedata

import candidate_recognition as cr

ROOT = pathlib.Path(__file__).resolve().parent.parent
HANGUL_RUN = re.compile(r"[\uac00-\ud7a3]+")
US_BASE = "`1234567890-=[]\\;',./"
US_SHIFT = "~!@#$%^&*()_+{}|:\"<>?"
_SHIFT_TO_BASE = {s: b for b, s in zip(US_BASE, US_SHIFT)}

# QWERTY physical key-centre coordinates (round-2/4 model extended to the
# punctuation rows sin3-p2-basic uses). Used only to derive the explicit data
# rows stored in error-*.json; the engine itself reads the table, not geometry.
_QWERTY_ROWS = [("`1234567890-=", -1, 0.0),
                ("qwertyuiop[]\\", 0, 0.0),
                ("asdfghjkl;'", 1, 0.25),
                ("zxcvbnm,./", 2, 0.75)]
COORD = {}
for _row, _r, _off in _QWERTY_ROWS:
    for _c, _ch in enumerate(_row):
        COORD[_ch] = (_r, _c + _off)

# KP13 on-screen keypad grid (docs/DESIGN-CANDIDATE-MODEL.md §5; Round-5).
_GRID_ROWS = [
    [("1", 1.0), ("2", 1.0), ("3", 1.0), ("4", 1.0), ("5", 1.0),
     ("6", 1.0), ("7", 1.0), ("8", 1.0), ("9", 1.0), ("0", 1.0)],
    [("q", 1.0), ("w", 1.0), ("e", 1.0), ("r", 1.0), ("t", 1.0),
     ("y", 1.0), ("u", 1.0), ("i", 1.0), ("o", 1.0), ("p", 1.0)],
    [("a", 1.0), ("s", 1.0), ("d", 1.0), ("f", 1.0), ("g", 1.0),
     ("h", 1.0), ("j", 1.0), ("k", 1.0), ("l", 1.0)],
    [("shift", 1.4), ("z", 1.0), ("x", 1.0), ("c", 1.0), ("v", 1.0),
     ("b", 1.0), ("n", 1.0), ("m", 1.0), ("backspace", 1.4)],
    [("language-toggle", 1.0), ("symbols-page", 1.0), (",", 1.0),
     ("space", 4.0), (".", 1.0), ("enter", 1.0)],
]


def build_grid():
    cells = {}
    for r, row in enumerate(_GRID_ROWS):
        total = sum(w for _, w in row)
        x = 0.0
        for key_id, w in row:
            ww = w / total
            cells[key_id] = {"row": r, "x0": x, "x1": x + ww, "w": ww}
            x += ww
    adj = {k: set() for k in cells}
    for row in _GRID_ROWS:
        ids = [k for k, _ in row]
        for i, k in enumerate(ids):
            if i > 0:
                adj[k].add(ids[i - 1])
            if i + 1 < len(ids):
                adj[k].add(ids[i + 1])
    for a, ca in cells.items():
        for b, cb in cells.items():
            if a == b or abs(ca["row"] - cb["row"]) != 1:
                continue
            overlap = min(ca["x1"], cb["x1"]) - max(ca["x0"], cb["x0"])
            if overlap >= 0.25 * min(ca["w"], cb["w"]):
                adj[a].add(b)
    return cells, adj


GRID_CELLS, GRID_ADJ = build_grid()

BOUNDS = {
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
CORRECTION_SEEDS = {
    "sin3-p2-basic": {"context": 0.5292, "frequency": -0.3983, "recent": -5.4090, "edit_cost": 3.0807},
    "dubeolsik": {"context": 0.5295, "frequency": -0.3954, "recent": -5.2474, "edit_cost": 2.6818},
}
# A layout whose canonical key sequences match another layout's measured seed
# may inherit that seed provisionally. The builder checks every lexicon key
# sequence before inheriting and records the result in ranking.json/meta.json;
# a mismatch falls back to the builder default and records that instead. This
# is inherited/provisional data, not a fresh measurement on the new layout.
INHERITED_CORRECTION_SEEDS = {
    "sin3-p2": "sin3-p2-basic",
}


def sha256_file(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def load_layout(path):
    return json.loads(path.read_text(encoding="utf-8"))


def token_spelling(tok):
    base = chr(tok & 0x7F)
    return base + ".shift" if tok & 0x80 else base


def char_to_token(ch, layout):
    """Map a key character returned by jamo-keytable to (base id, shift)."""
    keys = layout["keys"]
    if len(ch) != 1:
        raise ValueError(f"unexpected key token {ch!r}")
    if ch in keys:
        return ord(ch) & 0xFF
    if "A" <= ch <= "Z":
        base = ch.lower()
        if base in keys:
            return ord(base) | 0x80
    if ch in _SHIFT_TO_BASE:
        base = _SHIFT_TO_BASE[ch]
        if base in keys:
            return ord(base) | 0x80
    raise ValueError(f"key {ch!r} has no canonical base id in layout")


def token_to_sim(tok):
    base = chr(tok & 0x7F)
    shift = bool(tok & 0x80)
    if shift:
        return "\\s" + base
    if base == "\\":
        return "\\\\"
    return base


def load_jamo_keytable():
    spec = importlib.util.spec_from_file_location("jamo_keytable", ROOT / "tools" / "jamo-keytable.py")
    if spec is None or spec.loader is None:
        raise SystemExit("jamo-keytable.py not found")
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def read_sources(args):
    sentence_words = collections.Counter()
    count_words = collections.Counter()
    sentences = []
    inputs = []
    if args.sentences:
        src_id, spath = cr.split_logical(args.sentences, "sentences")
        p = pathlib.Path(spath)
        inputs.append({"source": src_id, "sha256": sha256_file(p), "format": "jsonl sentences"})
        with open(p, encoding="utf-8") as f:
            for line in f:
                line = line.strip()
                if not line:
                    continue
                rec = json.loads(line)
                text = unicodedata.normalize("NFC", rec.get("text", ""))
                toks = HANGUL_RUN.findall(text)
                if toks:
                    sentences.append(toks)
                    sentence_words.update(toks)
    if args.counts:
        src_id, cpath = cr.split_logical(args.counts, "counts")
        p = pathlib.Path(cpath)
        with open(p, encoding="utf-8") as f:
            lines = [ln.rstrip("\r\n") for ln in f if ln.strip() and not ln.startswith("#")]
        header = lines[0].split("\t") if lines else []
        if "token" in header and "count" in header:
            ti, ci = header.index("token"), header.index("count")
            kli = header.index("class") if "class" in header else None
            fmt = "tsv header (" + ",".join(header) + ")"
            if kli is not None:
                fmt += "; class=hangul rows summed by token"
            inputs.append({"source": src_id, "sha256": sha256_file(p), "format": fmt})
            for line in lines[1:]:
                parts = line.split("\t")
                if len(parts) <= max(ti, ci, kli or 0):
                    continue
                if kli is not None and parts[kli] != "hangul":
                    continue
                w = unicodedata.normalize("NFC", parts[ti])
                try:
                    c = int(parts[ci])
                except ValueError:
                    continue
                if HANGUL_RUN.fullmatch(w) and c > 0:
                    count_words[w] += c
        else:
            inputs.append({"source": src_id, "sha256": sha256_file(p), "format": "tsv word<TAB>count"})
            for line in lines:
                parts = line.split("\t")
                if len(parts) < 2:
                    continue
                w = unicodedata.normalize("NFC", parts[0])
                try:
                    c = int(parts[1])
                except ValueError:
                    continue
                if HANGUL_RUN.fullmatch(w) and c > 0:
                    count_words[w] += c
    # --counts (when given) is the authoritative word-frequency table; --sentences
    # supplies M1 context counts and, without --counts, the word counts too.
    words = count_words if count_words else sentence_words
    if not words:
        raise SystemExit("no Hangul words in the given source inputs")
    return words, sentences, inputs



# ---- generic layout-data key derivation (static layouts) -------------------
def _load_jamo_module():
    spec = importlib.util.spec_from_file_location("jamo", ROOT / "tools" / "jamo.py")
    if spec is None or spec.loader is None:
        raise SystemExit("jamo.py not found")
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def _layout_has_case(layout):
    def has_case(v):
        if isinstance(v, dict):
            if "case" in v:
                return True
            return any(has_case(x) for x in v.values())
        if isinstance(v, list):
            return any(has_case(x) for x in v)
        return False
    return any(has_case(v) for k in layout.get("keys", {}).values() for v in k.values())


def derive_static_layout_keys(layout_id, words, args):
    """Derive canonical key sequences from layouts/<id>.json + compose tables.

    This is the generic path for a static layout (no state-dependent `case`
    values): the layout data names each key's jamo/literal and the compose
    tables name compound jamo composition. Replay through hunmin-sim remains
    the verifier; no jamo->key table is written by hand.
    """
    jmod = _load_jamo_module()
    data = pathlib.Path(args.data)
    layout = load_layout(data / "layouts" / f"{layout_id}.json")
    keymap = {}
    for base, mods in layout["keys"].items():
        if len(base) != 1:
            continue
        for mod, value in mods.items():
            if mod not in ("plain", "shift"):
                continue
            if not isinstance(value, str) or not value or value.startswith("=") or len(value) != 1:
                continue
            cp = ord(value)
            if jmod.slot(cp) is None:
                continue
            tok = ord(base) | (0x80 if mod == "shift" else 0)
            old = keymap.get(cp)
            cand = (1 if (tok & 0x80) else 0, tok)
            if old is None or cand < (1 if (old & 0x80) else 0, old):
                keymap[cp] = tok
    # compose items across the layout's compose tables
    items = []
    for cid in layout.get("compose", []):
        cp = data / "compose" / f"{cid}.json"
        if not cp.is_file():
            continue
        cd = json.loads(cp.read_text(encoding="utf-8"))
        for it in cd.get("items", []):
            a, b, r = (ord(it["a"]), ord(it["b"]), ord(it["r"]))
            if r not in items:
                items.append((r, a, b))
    by_r = collections.defaultdict(list)
    for r, a, b in items:
        by_r[r].append((a, b))
    cho_to_jong = dict(jmod.CHO2JONG)
    jong_to_cho = {}
    for cho, jong in cho_to_jong.items():
        if jong and jong not in jong_to_cho:
            jong_to_cho[jong] = cho
    memo = {}
    visiting = set()

    def better(seq_a, seq_b):
        if seq_b is None:
            return True
        if seq_a is None:
            return False
        ka = (sum(1 for t in seq_a if t & 0x80), len(seq_a), bytes(seq_a))
        kb = (sum(1 for t in seq_b if t & 0x80), len(seq_b), bytes(seq_b))
        return ka < kb

    def decompose(cp, role):
        key = (cp, role)
        if key in memo:
            return memo[key]
        if key in visiting:
            return None
        visiting.add(key)
        best = None
        if cp in keymap:
            best = bytes([keymap[cp]])
        # cho<->jong modern basic equivalence
        if best is None:
            if role == "T" and cp in jong_to_cho and jong_to_cho[cp] in keymap:
                best = bytes([keymap[jong_to_cho[cp]]])
            elif role == "L" and cp in cho_to_jong:
                j = cho_to_jong[cp]
                if j and j in keymap:
                    best = bytes([keymap[j]])
        # compound jamo through the layout's composition table
        if best is None:
            for a, b in by_r.get(cp, []):
                ok_roles = []
                sa = jmod.slot(a)
                sb = jmod.slot(b)
                if role == "T":
                    # jong compounds compose from cho pairs or jong pairs
                    ok_roles = [("L", "L"), ("T", "T"), ("L", "T")]
                elif role == "V":
                    ok_roles = [("V", "V")]
                else:
                    ok_roles = [("L", "L"), ("T", "L")]
                for ra, rb in ok_roles:
                    # only accept a pair whose slots are plausible for this role
                    if role == "V" and not (sa == "V" and sb == "V"):
                        continue
                    if role in ("L", "T") and (sa == "V" or sb == "V"):
                        continue
                    da = decompose(a, ra)
                    db = decompose(b, rb)
                    if da is None or db is None:
                        continue
                    cand = bytes(da) + bytes(db)
                    if better(cand, best):
                        best = cand
                    break
        visiting.discard(key)
        memo[key] = best
        return best

    def syllable_tokens(ch):
        cp = ord(ch)
        if not (0xAC00 <= cp <= 0xD7A3):
            return None
        x = cp - 0xAC00
        cho = 0x1100 + x // 588
        jung = 0x1161 + (x % 588) // 28
        jong = x % 28
        parts = []
        for jcp, role in ((cho, "L"), (jung, "V"), ((0x11A7 + jong) if jong else 0, "T")):
            if not jcp:
                continue
            seq = decompose(jcp, role)
            if seq is None:
                return None
            parts.extend(seq)
        return bytes(parts)

    seqs = {}
    rejected = []
    for w in sorted(words):
        toks = bytearray()
        ok = True
        for ch in w:
            part = syllable_tokens(ch)
            if part is None:
                ok = False
                break
            toks.extend(part)
        if not ok or not toks or len(toks) > BOUNDS["candidate_max_word_keys"]:
            rejected.append(w)
            continue
        seqs[w] = bytes(toks)
    return seqs, rejected, sha256_file(data / "layouts" / f"{layout_id}.json")


def replay_verify_layout_seqs(layout_id, seqs, args, sim):
    items = sorted(seqs.items())
    bad = set()
    if items:
        sim_lines = ["".join(token_to_sim(t) for t in toks) for _, toks in items]
        r = subprocess.run([str(sim), "--data", str(args.data), "--layout", layout_id, "--batch"],
                           input="\n".join(sim_lines) + "\n", capture_output=True, text=True,
                           encoding="utf-8", errors="replace", timeout=600)
        if r.returncode != 0:
            raise SystemExit(f"hunmin-sim --batch failed for {layout_id}: {r.stderr[:300]}")
        lines = r.stdout.splitlines()
        if len(lines) != len(items):
            raise SystemExit(f"hunmin-sim returned {len(lines)} lines for {len(items)}")
        for (w, _toks), line in zip(items, lines):
            out = json.loads(line)
            text = unicodedata.normalize("NFC", (out.get("commit") or "") + (out.get("preedit") or ""))
            if text != w:
                bad.add(w)
    return bad


def derive_layout_keys(layout_id, words, args, sim, jkt):
    """Canonical key sequence per word, verified by engine replay."""
    layout_path = pathlib.Path(args.data) / "layouts" / f"{layout_id}.json"
    layout = load_layout(layout_path)
    if not _layout_has_case(layout) and layout.get("engine") != "h3":
        seqs, rejected, lhash = derive_static_layout_keys(layout_id, words, args)
        bad = replay_verify_layout_seqs(layout_id, seqs, args, sim)
        for w in bad:
            seqs.pop(w, None)
            rejected.append(w)
        table_priority = []
    else:
        jkt.DATA = pathlib.Path(args.data)
        jkt.set_sim(sim)
        targets = set()
        for w in words:
            targets |= jkt.text_jamo_targets(w)
        table, not_found = jkt.build_table(layout_id, targets=targets)
        seqs = {}
        rejected = []
        for w in sorted(words):
            ks = jkt.type_text(w, table)
            if "?" in ks:
                rejected.append(w)
                continue
            try:
                toks = bytes(char_to_token(ch, layout) for ch in ks)
            except ValueError:
                rejected.append(w)
                continue
            if len(toks) == 0 or len(toks) > BOUNDS["candidate_max_word_keys"]:
                rejected.append(w)
                continue
            seqs[w] = toks
        bad = replay_verify_layout_seqs(layout_id, seqs, args, sim)
        for w in bad:
            seqs.pop(w, None)
            rejected.append(w)
        lhash = sha256_file(layout_path)
        table_priority = sorted(k for k in table.get("cho", {}) if k in targets)
    # duplicate key sequence is a build error: one sequence replays to one word
    seen = {}
    for w, toks in sorted(seqs.items()):
        if toks in seen:
            raise SystemExit(f"duplicate key sequence for {layout_id}: {seen[toks]!r} and {w!r}")
        seen[toks] = w
    return {
        "layout": layout_id,
        "keys": seqs,
        "rejected": sorted(set(rejected)),
        "table_priority": table_priority,
        "layout_sha256": lhash,
    }

def verify_and_write_lexicon(outdir, words, sentences, layouts_info, args, inputs, licence_terms):
    all_verified = set()
    for info in layouts_info.values():
        all_verified |= set(info["keys"].keys())
    kept_words = sorted(w for w in words if w in all_verified)
    rejected_all = sorted(w for w in words if w not in all_verified)
    word_id = {w: i for i, w in enumerate(kept_words)}
    freqs = [int(words[w]) for w in kept_words]
    total_freq = sum(freqs)

    # M1 word context counts from sentences (consecutive Hangul word runs)
    bi_counts = collections.defaultdict(collections.Counter)
    tri_counts = collections.defaultdict(collections.Counter)
    for toks in sentences:
        ids = [word_id[w] for w in toks if w in word_id]
        for i in range(1, len(ids)):
            bi_counts[ids[i - 1]][ids[i]] += 1
        for i in range(2, len(ids)):
            tri_counts[(ids[i - 2], ids[i - 1])][ids[i]] += 1
    # unigram top list (64 by frequency then word bytes; lexicon order is word bytes)
    top_n = min(64, len(kept_words))
    unigram_top = sorted(range(len(kept_words)), key=lambda i: (-freqs[i], kept_words[i].encode("utf-8")))[:top_n]

    # ---- lexicon.bin ----
    blob = bytearray()
    blob += b"HMLEX001"
    blob += struct.pack("<IIQ", 1, len(kept_words), total_freq)
    for w, f in zip(kept_words, freqs):
        wb = w.encode("utf-8")
        blob += struct.pack("<I", len(wb)) + wb + struct.pack("<I", f)
    blob += struct.pack("<I", len(unigram_top))
    for i in unigram_top:
        blob += struct.pack("<I", i)
    bi_items = sorted(bi_counts.items())
    blob += struct.pack("<I", len(bi_items))
    for prev, cmap in bi_items:
        pairs = sorted(cmap.items())
        blob += struct.pack("<III", prev, sum(cmap.values()), len(pairs))
        for wid, c in pairs:
            blob += struct.pack("<II", wid, c)
    tri_items = sorted(tri_counts.items())
    blob += struct.pack("<I", len(tri_items))
    for (a, b), cmap in tri_items:
        pairs = sorted(cmap.items())
        blob += struct.pack("<IIII", a, b, sum(cmap.values()), len(pairs))
        for wid, c in pairs:
            blob += struct.pack("<II", wid, c)
    (outdir / "lexicon.bin").write_bytes(bytes(blob))

    # ---- keys-<layout>.bin ----
    for layout_id, info in layouts_info.items():
        entries = sorted(((toks, word_id[w]) for w, toks in info["keys"].items() if w in word_id),
                         key=lambda x: x[0])
        blob = bytearray()
        blob += b"HMKEY001"
        blob += struct.pack("<I", 1)
        lid = layout_id.encode("utf-8")
        blob += struct.pack("<I", len(lid)) + lid
        blob += struct.pack("<III", len(entries), BOUNDS["short_prefix_keys"], BOUNDS["prefix_top_m"])
        for toks, wid in entries:
            blob += struct.pack("<B", len(toks)) + toks + struct.pack("<I", wid)
        short_key_lengths = range(0, BOUNDS["short_prefix_keys"] + 1)
        lists = []
        for plen in short_key_lengths:
            buckets = collections.defaultdict(list)
            for idx, (toks, wid) in enumerate(entries):
                if len(toks) < plen:
                    continue
                pref = toks[:plen]
                buckets[pref].append((idx, freqs[wid], toks))
            for pref, items in sorted(buckets.items()):
                items.sort(key=lambda x: (-x[1], x[2]))
                lists.append((plen, pref, [x[0] for x in items[:BOUNDS["prefix_top_m"]]]))
        blob += struct.pack("<I", len(lists))
        for plen, pref, idxs in lists:
            blob += struct.pack("<B", plen) + pref + struct.pack("<I", len(idxs))
            for idx in idxs:
                blob += struct.pack("<I", idx)
        (outdir / f"keys-{layout_id}.bin").write_bytes(bytes(blob))

    return {
        "kept_words": kept_words,
        "word_id": word_id,
        "freqs": freqs,
        "total_freq": total_freq,
        "unigram_top": unigram_top,
        "bi_counts": bi_counts,
        "tri_counts": tri_counts,
        "rejected_all": rejected_all,
    }


def write_key_index_v2(outdir, layout_id, base_keys, base_word_id, base_freqs,
                       derived_records, derived_keys):
    """Write HMKEY002 carrying base + derived global word ids."""
    combined_freq = {}
    entries = []
    for w, toks in base_keys.items():
        if w in base_word_id:
            wid = base_word_id[w]
            combined_freq[wid] = int(base_freqs[wid])
            entries.append((toks, wid))
    for text, gid, stem_wid, freq in derived_records:
        toks = derived_keys.get(text)
        if toks is None:
            continue
        combined_freq[gid] = int(freq)
        entries.append((toks, gid))
    entries.sort(key=lambda x: x[0])
    blob = bytearray()
    blob += b"HMKEY002"
    blob += struct.pack("<I", 2)
    lid = layout_id.encode("utf-8")
    blob += struct.pack("<I", len(lid)) + lid
    blob += struct.pack("<IIII", len(entries), len(base_word_id), BOUNDS["short_prefix_keys"], BOUNDS["short_prefix_m"] if "short_prefix_m" in BOUNDS else BOUNDS["prefix_top_m"])
    for toks, wid in entries:
        blob += struct.pack("<B", len(toks)) + toks + struct.pack("<I", wid)
    lists = []
    for plen in range(0, BOUNDS["short_prefix_keys"] + 1):
        buckets = collections.defaultdict(list)
        for idx, (toks, wid) in enumerate(entries):
            if len(toks) < plen:
                continue
            pref = toks[:plen]
            buckets[pref].append((idx, combined_freq.get(wid, 0), toks))
        for pref, items in sorted(buckets.items()):
            items.sort(key=lambda x: (-x[1], x[2]))
            lists.append((plen, pref, [x[0] for x in items[:BOUNDS["prefix_top_m"]]]))
    blob += struct.pack("<I", len(lists))
    for plen, pref, idxs in lists:
        blob += struct.pack("<B", plen) + pref + struct.pack("<I", len(idxs))
        for idx in idxs:
            blob += struct.pack("<I", idx)
    (outdir / f"keys-{layout_id}.bin").write_bytes(bytes(blob))


def build_error_model(surface, layout_id, info, args, model_version, outdir):
    layout = load_layout(pathlib.Path(args.data) / "layouts" / f"{layout_id}.json")
    layout_keys = layout["keys"]
    tokens = sorted(set(b for toks in info["keys"].values() for b in toks))
    alphabet_spell = [token_spelling(t) for t in tokens]
    # token frequencies over lexicon entries (word frequency weighted)
    counts = collections.Counter()
    # derive counts from canonical sequence entries passed in info["freq_by_word"]
    for w, toks in info["keys"].items():
        f = info["freq_by_word"].get(w, 0)
        for t in toks:
            counts[t] += f
    total_occ = sum(counts.values())
    ranked = sorted(tokens, key=lambda t: (counts.get(t, 0), token_spelling(t)))
    qn = max(1, math.ceil(0.25 * len(tokens))) if tokens else 0
    rare = ranked[:qn]
    other = [t for t in tokens if t not in set(rare)]
    denom = sum(max(1, counts.get(t, 0)) for t in other) or 1
    weights = {token_spelling(t): max(1, counts.get(t, 0)) / denom for t in other}

    threshold = 1.0
    normaliser = 1.25 if surface == "physical" else 1.0
    rows = {}

    def add_row(a_tok, b_tok, cost, live=True):
        if a_tok == b_tok:
            return
        key = (a_tok, b_tok)
        cost = round(float(cost), 9)
        if key not in rows or cost < rows[key][0]:
            rows[key] = (cost, live)

    for i, a in enumerate(tokens):
        ba = chr(a & 0x7F)
        for b in tokens[i + 1:]:
            bb = chr(b & 0x7F)
            same_base = (ba == bb)
            if same_base:
                # shift variant of the same keycap: zero-cost same-keycap substitution
                add_row(a, b, 0.0)
                add_row(b, a, 0.0)
                continue
            if surface == "physical":
                if ba not in COORD or bb not in COORD:
                    continue
                ra, xa = COORD[ba]
                rb, xb = COORD[bb]
                dist = math.hypot(ra - rb, xa - xb)
                cost = dist / normaliser
                if cost <= threshold + 1e-9:
                    add_row(a, b, cost)
                    add_row(b, a, cost)
            else:
                # on-screen keypad keycap-grid adjacency (letters/characters)
                if ba not in GRID_ADJ:
                    continue
                if bb not in GRID_ADJ[ba]:
                    continue
                # grid neighbour shift rule: letters keep shift only when shifted
                if (a & 0x80) != (b & 0x80):
                    continue
                if not (ba in layout_keys and bb in layout_keys):
                    continue
                add_row(a, b, 1.0)
                add_row(b, a, 1.0)

    adjacency = []
    for (a, b), (cost, live) in sorted(rows.items(), key=lambda kv: (kv[0][0], kv[0][1])):
        adjacency.append({"a": token_spelling(a), "b": token_spelling(b),
                          "cost": cost, "live": bool(live)})
    evaluation_only = []
    if surface == "onscreen":
        evaluation_only = [
            {"a": "q", "b": "1", "surface": "onscreen", "live": False,
             "note": "evaluation-only boundary shape ㅂ→1; not a live word-key transition (FE2/FE4/FE5/FE18)"},
            {"a": "b", "b": "space", "surface": "onscreen", "live": False,
             "note": "evaluation-only boundary shape ㅠ→space; not a live word-key transition (FE2/FE4/FE5/FE18)"},
        ]
    error_obj = {
        "schema": "hunmin.candidate-error/1",
        "version": 1,
        "identity": {
            "surface": surface,
            "layout": layout_id,
            "model_version": model_version,
            "threshold": threshold,
            "normaliser": normaliser,
        },
        "geometry": {
            "source": ("US-QWERTY key-centre distance extended to punctuation rows, / 1.25"
                       if surface == "physical" else
                       "KP13 on-screen keypad keycap grid rows/weights: horizontal neighbours; vertical overlap >= 25% of narrower key"),
            "threshold": threshold,
            "normaliser": normaliser,
        },
        "alphabet": alphabet_spell,
        "error_classes": {
            "substitution": {"enabled": True, "cost": 1.0, "prior": 1.0},
            "transposition": {"enabled": True, "cost": 1.0, "prior": 1.0},
            "omission": {"enabled": True, "cost": 1.0, "prior": 1.0},
            "doubling": {"enabled": True, "cost": 1.0, "prior": 1.0},
            "rare_key_recall": {"enabled": True, "cost": 1.0, "prior": 1.0},
            "boundary_literal": {"enabled": True, "cost": 1.0, "prior": 1.0, "live": False},
        },
        "rare_key_recall": {
            "definition": f"lowest ceil(0.25 * {len(tokens)}) = {qn} keys by training-split key frequency (ties by token spelling)",
            "total_key_occurrences": total_occ,
            "counts": {token_spelling(t): counts.get(t, 0) for t in tokens},
            "rare_quantile_n": qn,
            "rare_keys": [token_spelling(t) for t in rare],
            "replacement_weights": weights,
            "replacement_weights_role": "evaluation/profile data; the live score uses the class cost per DESIGN-CANDIDATE-MODEL.md §6.1",
            "weighting": "frequency",
            "canonical_token_spelling": "base id or base.shift",
        },
        "adjacency": adjacency,
        "evaluation_only": evaluation_only,
        "definition": {
            "source": info.get("source_note", "training-split lexicon key sequences"),
            "exclusions": "held-out documents excluded; no personal text",
            "basis": "explicit symmetric data rows; the engine reads the table, not geometry",
        },
    }
    (outdir / f"error-{surface}-{layout_id}.json").write_text(
        json.dumps(error_obj, ensure_ascii=False, indent=1, sort_keys=False) + "\n", encoding="utf-8",
        newline="\n")
    return {
        "alphabet": alphabet_spell,
        "rare_keys": [token_spelling(t) for t in rare],
        "quantile_n": qn,
        "rows": len(adjacency),
        "evaluation_only": len(evaluation_only),
    }


def correction_seed_for(layout_id, layouts_info):
    """Return (weights, provenance) for a layout's correction profile.

    Direct seeds are the measured Round-4 values. A layout listed in
    INHERITED_CORRECTION_SEEDS inherits its parent's seed only when its derived
    canonical key sequences equal the parent's for every lexicon entry; the
    provenance records that comparison, so an inherited seed never reads as a
    fresh measurement on the child layout. Any mismatch uses the builder default.
    """
    if layout_id in CORRECTION_SEEDS:
        return dict(CORRECTION_SEEDS[layout_id]), None
    if layout_id in INHERITED_CORRECTION_SEEDS:
        parent = INHERITED_CORRECTION_SEEDS[layout_id]
        child_keys = layouts_info.get(layout_id, {}).get("keys", {})
        parent_keys = layouts_info.get(parent, {}).get("keys", {})
        if parent in CORRECTION_SEEDS and child_keys and child_keys == parent_keys:
            return dict(CORRECTION_SEEDS[parent]), {
                "status": "provisional-inherited",
                "inherited_from": parent,
                "basis": (f"{layout_id} and {parent} canonical key sequences are "
                          f"identical for all {len(child_keys)} lexicon entries "
                          "(builder comparison); no key-map difference was observed"),
                "note": (f"Round-4 D_combined raw coefficients measured on {parent} "
                         f"physical; inherited provisionally for {layout_id} live trial, "
                         f"not freshly measured on {layout_id}"),
            }
        reason = (f"{layout_id} key sequences do not match {parent} or {parent} "
                  "has no measured seed; builder default used")
        return ({"context": 1.0, "frequency": 0.0, "recent": 0.0, "edit_cost": 1.0},
                {"status": "builder-default", "note": reason})
    return ({"context": 1.0, "frequency": 0.0, "recent": 0.0, "edit_cost": 1.0},
            {"status": "builder-default", "note": "no measured Round-4 seed for this layout"})


def build_ranking(pairs, model_version, outdir, layouts_info):
    profiles = []
    seed_provenance = {}
    for surface, layout_id in pairs:
        seeds, provenance = correction_seed_for(layout_id, layouts_info)
        completion = {
            "surface": surface, "layout": layout_id, "kind": "completion",
            "weights": {"context": 1.0, "frequency": 0.0, "recent": 0.0, "edit_cost": 0.0},
            "provider_weights": {"context": 1.0, "frequency": 0.0, "recent": 1.0, "edit_cost": 0.0},
            "bounds": dict(BOUNDS),
        }
        correction = {
            "surface": surface, "layout": layout_id, "kind": "correction",
            "weights": dict(seeds),
            "provider_weights": {"context": seeds["context"], "frequency": 0.0,
                                 "recent": 0.0, "edit_cost": seeds["edit_cost"]},
            "bounds": dict(BOUNDS),
        }
        if provenance is not None:
            correction["seed_provenance"] = provenance
            if layout_id not in seed_provenance:
                seed_provenance[layout_id] = provenance
        profiles.extend([completion, correction])
    obj = {
        "schema": "hunmin.candidate-ranking/1",
        "version": 1,
        "model_version": model_version,
        "profiles": profiles,
    }
    (outdir / "ranking.json").write_text(
        json.dumps(obj, ensure_ascii=False, indent=1) + "\n", encoding="utf-8",
        newline="\n")
    return seed_provenance


def main():
    _rc = getattr(sys.stdout, "reconfigure", None)
    if _rc:
        _rc(encoding="utf-8", errors="replace")
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--data", default=str(ROOT / "libhunmin" / "data"))
    ap.add_argument("--sim", default=str(ROOT / "build" / "hunmin-sim.exe"))
    ap.add_argument("--sentences")
    ap.add_argument("--counts")
    ap.add_argument("--kfreq")
    ap.add_argument("--krdict")
    ap.add_argument("--tldr")
    ap.add_argument("--dotfiles")
    ap.add_argument("--python-docs")
    ap.add_argument("--rust-docs")
    ap.add_argument("--requests")
    ap.add_argument("--flask")
    ap.add_argument("--english-dict",
                    help="explicit en-US dictionary input for the candidate/3 atomic marker "
                         "(logical_id=path; logical id must be hunmin-en-us)")
    ap.add_argument("--pair", action="append", default=[])
    ap.add_argument("--out", required=True)
    ap.add_argument("--licence")
    ap.add_argument("--licence-file")
    ap.add_argument("--redistributable", action="store_true")
    ap.add_argument("--model-version", default="candidate/1")
    ap.add_argument("--source-note", default="")
    args = ap.parse_args()
    if not args.pair:
        args.pair = ["physical:sin3-p2-basic", "onscreen:dubeolsik"]
    pairs = []
    for p in args.pair:
        surface, _, layout = p.partition(":")
        if surface not in ("physical", "onscreen") or not layout:
            raise SystemExit(f"bad --pair {p!r}; expected physical:<layout> or onscreen:<layout>")
        pairs.append((surface, layout))
    if not args.sentences and not args.counts:
        raise SystemExit("need --sentences or --counts")
    if not args.english_dict:
        raise SystemExit("--english-dict hunmin-en-us=<path> is required for the atomic marker (candidate/3)")
    licence_terms = args.licence or ""
    if args.licence_file:
        licence_terms = pathlib.Path(args.licence_file).read_text(encoding="utf-8")
    if not licence_terms.strip():
        raise SystemExit("--licence or --licence-file is required: provenance and terms travel with the data (FE14)")

    sim = pathlib.Path(args.sim)
    if not sim.is_file():
        raise SystemExit(f"hunmin-sim not found at {sim} (build the engine first)")
    words, sentences, inputs = read_sources(args)
    jkt = load_jamo_keytable()
    layouts_info = {}
    for layout_id in sorted({l for _, l in pairs}):
        info = derive_layout_keys(layout_id, words, args, sim, jkt)
        info["source_note"] = args.source_note or "training-split public sentences"
        layouts_info[layout_id] = info

    outdir = pathlib.Path(args.out)
    outdir.mkdir(parents=True, exist_ok=True)
    # clean previous generated files so stale layout indexes cannot survive
    for p in outdir.glob("keys-*.bin"):
        p.unlink()
    for p in outdir.glob("error-*.json"):
        p.unlink()

    lex = verify_and_write_lexicon(outdir, words, sentences, layouts_info, args, inputs, licence_terms)
    for layout_id, info in layouts_info.items():
        info["freq_by_word"] = {w: int(words[w]) for w in info["keys"]}
    errors = {}
    for surface, layout_id in pairs:
        info = layouts_info[layout_id]
        errors[f"{surface}:{layout_id}"] = build_error_model(surface, layout_id, info, args, args.model_version, outdir)

    # ---- shared recognition data (#482) ----
    rec_args = {
        "lexicon_freqs": {w: int(words[w]) for w in lex["kept_words"]},
        "kfreq": args.kfreq, "krdict": args.krdict, "tldr": args.tldr,
        "dotfiles": args.dotfiles, "python_docs": args.python_docs,
        "rust_docs": args.rust_docs, "requests": args.requests, "flask": args.flask,
        "english_dict": args.english_dict,
    }
    rec = cr.collect(rec_args)
    derived_rows = cr.select_derived(rec, lex["kept_words"], lex["freqs"], lex["word_id"])
    # Derive and replay-verify canonical keys for every derived form per layout.
    derived_texts = [r[0] for r in derived_rows]
    per_layout_derived = {}
    rejected_derived = set()
    for layout_id in sorted({l for _, l in pairs}):
        if derived_texts:
            dinfo = derive_layout_keys(layout_id, derived_texts, args, sim, jkt)
            per_layout_derived[layout_id] = dinfo["keys"]
            rejected_derived |= set(dinfo["rejected"])
        else:
            per_layout_derived[layout_id] = {}
    derived_rows = [r for r in derived_rows if r[0] not in rejected_derived]
    derived_records = []
    nbase = len(lex["kept_words"])
    for i, (text, stem_wid, prior) in enumerate(derived_rows):
        derived_records.append((text, nbase + i, stem_wid, prior))
    derived_keys = {text: (stem_wid, prior) for text, stem_wid, prior in derived_rows}
    layout_hashes = {}
    for layout_id in sorted({l for _, l in pairs}):
        dkeys = {r[0]: per_layout_derived[layout_id][r[0]] for r in derived_records}
        write_key_index_v2(outdir, layout_id, layouts_info[layout_id]["keys"],
                           lex["word_id"], lex["freqs"], derived_records, dkeys)
        h = hashlib.sha256()
        for text, gid, _stem, _freq in derived_records:
            toks = dkeys.get(text, b"")
            h.update(struct.pack("<HI", len(toks), gid))
            h.update(toks)
        layout_hashes[layout_id] = int.from_bytes(h.digest()[:8], "little")

    cr.write_rules(outdir / "recognize-rules.json")
    latin_count, latin_atomic_count = cr.write_latin(
        outdir / "recognize-latin.bin", rec["latin"], rec.get("english_words"))
    ending_rows = cr._ending_rows(rec, include_suffixes=True)
    ko_forms_count, ko_endings_count = cr.write_ko(
        outdir / "recognize-ko.bin", rec["krdict"], ending_rows)
    cr.write_derived(outdir / "derived-ko.bin", nbase, derived_records, layout_hashes)
    seed_provenance = cr.build_ranking(pairs, args.model_version, outdir, layouts_info, correction_seed_for)
    rules_sha256 = sha256_file(outdir / "recognize-rules.json")
    ranking_sha256 = sha256_file(outdir / "ranking.json")
    ko_particles_count = sum(1 for _t, _c, a, _d in ending_rows if a == 1)
    ko_verbal_endings_count = sum(1 for _t, _c, a, _d in ending_rows if a == 6)
    ko_suffixes_count = sum(1 for _t, _c, a, _d in ending_rows if a == 9)

    licence_inputs = inputs + rec["inputs"]
    meta_inputs = list(licence_inputs)
    if rec.get("english_input") is not None:
        meta_inputs.append(rec["english_input"])
    source_note = args.source_note or ""
    if "man-pages" not in source_note:
        summary = ("; excluded sources: AI Hub 119 mixed-English list, man-pages 6.20, "
                   "Stack Exchange sample, KLDP, package metadata, OpenJDK, "
                   "Wikimedia edit histories")
        source_note = (source_note + summary) if source_note else summary.lstrip("; ")
    lic_lines = [
        "# Candidate data terms and provenance",
        "",
        "Generated by `tools/build-candidate-lexicon.py`.",
        "",
        "## Source",
        "",
    ]
    for inp in licence_inputs:
        lic_lines.append(f"- `{inp['source']}` ({inp['format']}, sha256 `{inp['sha256']}`)")
    lic_lines += [
        "",
        "## Terms",
        "",
        licence_terms.strip(),
        "",
        "## Shared recognition sources (#482)",
        "",
        *cr.terms_section(rec["inputs"]),
        "",
        "## Exclusions",
        "",
        *cr.exclusions_section(),
        "",
        "## Licence and attribution",
        "",
        "This artifact is isolated in its own directory for FE14, separate from LGPL data.",
        "Maintainer ruling 2026-12-21 (docs/DESIGN-CANDIDATE-MODEL.md §4.1): with source",
        "attribution, AI Hub data may be used for non-profit research and development and",
        "derivative works made from it may be distributed; raw original AI Hub data/corpora",
        "must not be redistributed, committed or packaged. Source attribution for every",
        "input is recorded in meta.json (`source.inputs`) and above; this artifact contains",
        "only derived aggregate/candidate data, not raw corpora, sentences or personal text.",
        "",
    ]
    (outdir / "LICENSE.md").write_text("\n".join(lic_lines), encoding="utf-8",
                                       newline="\n")
    file_info = []
    for name in sorted(p.name for p in outdir.iterdir() if p.is_file() and p.name != "meta.json"):
        p = outdir / name
        file_info.append({"name": name, "bytes": p.stat().st_size, "sha256": sha256_file(p)})

    all_terms = licence_terms.strip()
    rec_terms = "\n".join(cr.terms_section(rec["inputs"]))
    if rec_terms:
        all_terms = all_terms + "\n\n" + rec_terms
    counts = {
        "words": len(lex["kept_words"]),
        "rejected_words": len(lex["rejected_all"]),
        "bigram_contexts": len(lex["bi_counts"]),
        "trigram_contexts": len(lex["tri_counts"]),
        "by_layout": {
            lid: {"entries": len(info["keys"]), "rejected": len(info["rejected"])}
            for lid, info in layouts_info.items()
        },
        "error_models": {k: {"rows": v["rows"], "alphabet": len(v["alphabet"]),
                             "rare_keys": len(v["rare_keys"])} for k, v in errors.items()},
        "recognition": {
            "latin_entries": latin_count,
            "latin_atomic_entries": latin_atomic_count,
            "ko_forms": ko_forms_count,
            "ko_endings": ko_endings_count,
            "ko_particles": ko_particles_count,
            "ko_verbal_endings": ko_verbal_endings_count,
            "ko_suffixes": ko_suffixes_count,
            "derived_forms": len(derived_records),
            "base_words": nbase,
            "rejected": rec["rejected"],
            "derived_rejected": len(rejected_derived),
        },
    }
    meta = {
        "what": "FE24 shared candidate-model lexicon, per-layout key indexes, error models, ranking profiles and shared recognition data (#482)",
        "generator": "tools/build-candidate-lexicon.py",
        "model_version": args.model_version,
        "source": {
            "inputs": meta_inputs,
            "layout_hashes": {lid: info["layout_sha256"] for lid, info in layouts_info.items()},
            "public_data_only": True,
            "personal_text_read": False,
            "source_note": source_note,
            "exclusions": list(cr.EXCLUSIONS),
        },
        "method": {
            "key_sequences": "tools/jamo-keytable.py slot table probed from layout data and hunmin-sim; canonical token bytes (base id + 0x80 shift) with deterministic preference; every sequence replay-verified with hunmin-sim --batch",
            "context": "M1 word bigram/trigram counts over consecutive Hangul word runs of the sentence input (absolute discounting D=0.75 at runtime)",
            "error_model": "explicit symmetric key-pair rows derived from the surface geometry; rare keys = lowest ceil(25%) by training-split key frequency; boundary shapes evaluation-only live:false",
            "ranking": "profiles keyed by (surface, layout, kind); initial weights from DESIGN-CANDIDATE-MODEL.md §6.1; layouts without a measured seed record seed_provenance",
            "deterministic": True,
            "recognition": {
                "rules": "recognize-rules.json schema hunmin.candidate-recognize-rules/1",
                "derived": "bounded high-frequency stem+ending/particle forms (global ids after base lexicon) selected by data caps and replay-verified in keys-<layout>.bin HMKEY002",
                "suffixes": "krdict pos=접사 leading-hyphen suffix forms (stripped, KO_FORM-valid, <=6 syllables) written as recognize-ko.bin ending rows with allow=nominal|adverb, condition=any and count=lexicon frequency of the stripped form (fallback 1); excluded from derived-ko.bin materialisation and recognised dynamically by stem+suffix decomposition",
                "contractions": "recognize-rules.json korean.contractions declares data rules; coda_n strips a final modern Hangul syllable's coda ㄴ when the stripped form is a recognised lexicon word, ko_form standalone word or user word",
                "segmentation": "recognize-rules.json korean.segmentation bounds a deterministic DP that splits an unrecognised Hangul reading of at least min_total_len syllables into 2..max_segments recognised pieces (min_segment_len syllables each, bounded max_work) in the Latin/English composing layer only; commit keeps the typed reading without inserted spaces and parts are reported for diagnostics",
                "mixed": {
                    "rules": "recognize-rules.json mixed group; kfreq-particles particle rows allow=nominal (1); subset class match; exact NFC form; condition not evaluated on Latin stem; ranked competition with whole interpretations; deferred off key path; min_typed_keys gate",
                    "particle_rows": "recognize-ko.bin ending/particle rows from kfreq-particles (allow=1)",
                    "key_mapping": "runtime replay through active layouts; no stored particle key map",
                    "atomic_rows": "recognize-latin.bin version 2 class bit 0x04 atomic/non-combinable; command/code tokens absent from modes/en-US.json; excludes compound-decomposition parts only",
                    "rules_sha256": rules_sha256,
                    "ranking_sha256": ranking_sha256,
                },
                "provenance": "logical source ids + SHA-256 only; no machine-local paths; raw inputs stay outside the repository",
                "files": {
                    name: {**info, "model_version": args.model_version}
                    for name, info in cr.RECOGNITION_FILES.items()
                },
            },
        },
        "counts": counts,
        "licence": {
            "terms": all_terms,
            "redistributable": bool(args.redistributable),
            "gate": "DESIGN-CANDIDATE-MODEL.md §4.1 (maintainer ruling 2026-12-21): derived candidate data may be committed, installed and packaged with source attribution; raw original AI Hub data/corpora must not be redistributed",
        },
        "verification": {
            "replay_verified": True,
            "mismatches": 0,
            "checked_words_by_layout": {lid: len(info["keys"]) for lid, info in layouts_info.items()},
        },
        "artifacts": file_info,
        "does_not_represent": [
            "a redistribution right for raw source corpora (raw originals stay out of the repository and packages)",
            "the maintainer's personal vocabulary or typing-error rates",
            "device latency or memory ([device] pending, #463/#464)",
            "a complete shipped lexicon when built from a fixture or subset",
            "a complete manual morphological analyser: Korean ending/particle recognition, krdict derivational suffixes, the declared coda_n contraction rule and bounded multi-word segmentation are data-driven composition over the recorded public sources",
            "the full external corpora: only derived counts/forms are committed",
            "device latency or memory ([device] pending, #482)",
        ],
    }
    if seed_provenance:
        meta["method"]["correction_seed_provenance"] = seed_provenance
    (outdir / "meta.json").write_text(
        json.dumps(meta, ensure_ascii=False, indent=1) + "\n", encoding="utf-8",
        newline="\n")
    print(json.dumps({"out": str(outdir).replace("\\", "/"), "words": counts["words"],
                      "layouts": {k: v for k, v in counts["by_layout"].items()},
                      "errors": list(errors.keys())}, ensure_ascii=False))


if __name__ == "__main__":
    main()
