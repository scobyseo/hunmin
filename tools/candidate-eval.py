#!/usr/bin/env python3
# SPDX-License-Identifier: LGPL-2.1-or-later
"""On-demand evaluation tool for the FE24 shared candidate model (#456).

The core implements one score form (docs/DESIGN-CANDIDATE-MODEL.md §6); the
offline comparison rankers and baseline operators live only here. Bulk public
held-out data stays outside the repository and is passed by path:

  python3 tools/candidate-eval.py --profile live --layout dubeolsik \
      --heldout <path.jsonl> --data <candidate-data-dir> --out <json>

Profiles:
  baseline-r1-r4    full-range, measured Round 1-4 operator set (physical
                    weighted substitution + deletion/insertion, no transposition)
  baseline-r5-key   full-range one-edit key-string candidate set over the layout
                    alphabet (Round 5 key-set baseline)
  baseline-r5-replay  candidate set by replaying edited key sequences through
                    hunmin-sim (needs --sim and --layout-data)
  live              design operators (grid/physical error rows, transposition,
                    doubling, rare-key, omission/insertion) and §6 score
Rankers:
  lexfreq, charlm, hybrid, m1, m2, m3, d_combined, live
  (m2/m3 are accepted comparison names; this implementation maps m2 to the
  M1 word-context model and m3 to the combined logistic score — a fresh
  held-out measurement is still required before treating them as equality
  baselines).
"""
import argparse
import bisect
import collections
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

ROOT = pathlib.Path(__file__).resolve().parent.parent
TOOLS = ROOT / "tools"
DEFAULT_FIXTURE = ROOT / "libhunmin" / "tests" / "fixtures" / "candidate"
US_BASE = "`1234567890-=[]\\;',./"
US_SHIFT = "~!@#$%^&*()_+{}|:\"<>?"
SHIFT_TO_BASE = {s: b for b, s in zip(US_BASE, US_SHIFT)}
_QWERTY_ROWS = [("`1234567890-=", -1, 0.0),
                ("qwertyuiop[]\\", 0, 0.0),
                ("asdfghjkl;'", 1, 0.25),
                ("zxcvbnm,./", 2, 0.75)]
COORD = {}
for _row, _r, _off in _QWERTY_ROWS:
    for _c, _ch in enumerate(_row):
        COORD[_ch] = (_r, _c + _off)
ABS_DISCOUNT = 0.75


def _load_builder():
    spec = importlib.util.spec_from_file_location("build_candidate_lexicon", TOOLS / "build-candidate-lexicon.py")
    if spec is None or spec.loader is None:
        raise SystemExit("build-candidate-lexicon.py not found")
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def _layout_json(layout_data, layout_id):
    return json.loads((pathlib.Path(layout_data) / "layouts" / f"{layout_id}.json").read_text(encoding="utf-8"))


def token_from_spelling(s, layout):
    keys = layout["keys"]
    if s.endswith(".shift"):
        shift = True
        s = s[:-6]
    else:
        shift = False
    if len(s) != 1:
        raise ValueError(f"bad token {s!r}")
    ch = s
    if "A" <= ch <= "Z":
        shift = True
        ch = ch.lower()
    if ch not in keys:
        raise ValueError(f"token {ch!r} not in layout keys")
    return ord(ch) | (0x80 if shift else 0)


def token_to_sim(tok):
    base = chr(tok & 0x7F)
    return "\\s" + base if (tok & 0x80) else ("\\\\" if base == "\\" else base)


def token_spelling(tok):
    return chr(tok & 0x7F) + (".shift" if tok & 0x80 else "")


def token_to_layout_symbol(tok):
    """Round-5 key-string representation: shifted letters are uppercase."""
    base = chr(tok & 0x7F)
    if not (tok & 0x80):
        return base
    if "a" <= base <= "z":
        return base.upper()
    if base in US_BASE:
        return US_SHIFT[US_BASE.index(base)]
    return base


def key_layout_string(key_bytes):
    return "".join(token_to_layout_symbol(t) for t in key_bytes)


def symbols_to_tokens(s, layout):
    out = []
    for ch in s:
        if ch in layout["keys"]:
            out.append(ord(ch))
        elif "A" <= ch <= "Z":
            out.append(ord(ch.lower()) | 0x80)
        elif ch in SHIFT_TO_BASE and SHIFT_TO_BASE[ch] in layout["keys"]:
            out.append(ord(SHIFT_TO_BASE[ch]) | 0x80)
        elif ch == " " or 0x21 <= ord(ch) <= 0x7E:
            # evaluation-only boundary shape (digit/space/etc.): keep the
            # typed symbol as an evaluation token; the live API never records
            # these keys in a word log (DESIGN §3.3/§5).
            out.append(ord(ch))
        else:
            raise ValueError(f"key symbol {ch!r} has no canonical token in layout")
    return bytes(out)


# ------------------------------------------------------------------ readers
def read_lexicon(path):
    b = pathlib.Path(path).read_bytes()
    if b[:8] != b"HMLEX001":
        raise ValueError("bad lexicon magic")
    off = 8
    def u32():
        nonlocal off
        v = struct.unpack_from("<I", b, off)[0]; off += 4; return v
    ver = u32()
    if ver != 1:
        raise ValueError("bad lexicon version")
    nw = u32()
    total = struct.unpack_from("<Q", b, off)[0]; off += 8
    words, freqs = [], []
    for _ in range(nw):
        ln = u32(); w = b[off:off + ln].decode("utf-8"); off += ln
        f = u32(); words.append(w); freqs.append(f)
    ntop = u32(); top = [u32() for _ in range(ntop)]
    nbi = u32(); bi = {}
    for _ in range(nbi):
        prev, tot, dist = u32(), u32(), u32()
        pairs = {}
        for _ in range(dist):
            wid, c = u32(), u32(); pairs[wid] = c
        bi[prev] = (tot, pairs)
    ntri = u32(); tri = {}
    for _ in range(ntri):
        a, bb, tot, dist = u32(), u32(), u32(), u32()
        pairs = {}
        for _ in range(dist):
            wid, c = u32(), u32(); pairs[wid] = c
        tri[(a, bb)] = (tot, pairs)
    return {"words": words, "freqs": freqs, "total": total, "top": top,
            "bi": bi, "tri": tri, "word_id": {w: i for i, w in enumerate(words)}}


def read_keys(path):
    b = pathlib.Path(path).read_bytes()
    if b[:8] not in (b"HMKEY001", b"HMKEY002"):
        raise ValueError("bad key index magic")
    v2 = b[:8] == b"HMKEY002"
    off = 8
    ver = struct.unpack_from("<I", b, off)[0]; off += 4
    lidlen = struct.unpack_from("<I", b, off)[0]; off += 4
    lid = b[off:off + lidlen].decode(); off += lidlen
    if v2:
        n, nbase, spk, ptm = struct.unpack_from("<IIII", b, off); off += 16
    else:
        n, spk, ptm = struct.unpack_from("<III", b, off); off += 12
    entries = []
    key_to_wid = {}
    for _ in range(n):
        kl = b[off]; off += 1
        key = bytes(b[off:off + kl]); off += kl
        wid = struct.unpack_from("<I", b, off)[0]; off += 4
        entries.append((key, wid))
        key_to_wid[key] = wid
    keys = [e[0] for e in entries]
    return {"layout": lid, "entries": entries, "keys": keys, "key_to_wid": key_to_wid,
            "short_prefix_keys": spk, "prefix_top_m": ptm, "word_to_entry": {wid: i for i, (_, wid) in enumerate(entries)}}


def read_json(path):
    return json.loads(pathlib.Path(path).read_text(encoding="utf-8"))


def find_ranking(ranking, surface, layout, kind):
    for p in ranking.get("profiles", []):
        if p.get("surface") == surface and p.get("layout") == layout and p.get("kind") == kind:
            return p
    raise KeyError(f"no ranking profile for {surface}/{layout}/{kind}")


def m1_prob(lex, prev2, prev1, wid):
    p0 = lex["freqs"][wid] / max(1, lex["total"])
    p2 = p0
    if prev1 is not None and prev1 in lex["bi"]:
        tot, pairs = lex["bi"][prev1]
        lam = min(1.0, ABS_DISCOUNT * len(pairs) / tot)
        cnt = pairs.get(wid, 0)
        p2 = max(cnt - ABS_DISCOUNT, 0.0) / tot + lam * p0
    p3 = p2
    if prev2 is not None and prev1 is not None and (prev2, prev1) in lex["tri"]:
        tot, pairs = lex["tri"][(prev2, prev1)]
        lam = min(1.0, ABS_DISCOUNT * len(pairs) / tot)
        cnt = pairs.get(wid, 0)
        p3 = max(cnt - ABS_DISCOUNT, 0.0) / tot + lam * p2
    return max(p3, 1e-300)


def context_feature(lex, prev2, prev1, wid):
    return math.log(m1_prob(lex, prev2, prev1, wid))


# ----------------------------------------------------------- model loading
class Model:
    def __init__(self, data_dir, layout_id, layout_data, surface=None):
        self.data_dir = pathlib.Path(data_dir)
        self.layout_id = layout_id
        self.layout = _layout_json(layout_data, layout_id)
        self.lex = read_lexicon(self.data_dir / "lexicon.bin")
        self.keys = read_keys(self.data_dir / f"keys-{layout_id}.bin")
        if surface is None:
            surface = "onscreen" if layout_id == "dubeolsik" else "physical"
        self.surface = surface
        self.error = read_json(self.data_dir / f"error-{surface}-{layout_id}.json")
        self.ranking = read_json(self.data_dir / "ranking.json")
        self.alpha = sorted(token_from_spelling(s, self.layout) for s in self.error["alphabet"])
        self.threshold = float(self.error["identity"]["threshold"])
        self.rare = [token_from_spelling(s, self.layout) for s in self.error["rare_key_recall"]["rare_keys"]]
        self.adj = collections.defaultdict(dict)
        for row in self.error["adjacency"]:
            if not row.get("live", True):
                continue
            a = token_from_spelling(row["a"], self.layout)
            b = token_from_spelling(row["b"], self.layout)
            self.adj[a][b] = min(self.adj[a].get(b, 1e9), float(row["cost"]))
        self.classes = self.error["error_classes"]

    def prefix_range(self, T):
        lo = bisect.bisect_left(self.keys["keys"], T)
        hi = lo
        while hi < len(self.keys["keys"]) and self.keys["keys"][hi].startswith(T):
            hi += 1
        return lo, hi

    def exact(self, T):
        wid = self.keys["key_to_wid"].get(T)
        if wid is None:
            return None
        return self.keys["word_to_entry"][wid]


def sub_cost_physical(a, b):
    if a == b:
        return 0.0
    ca, cb = chr(a & 0x7F), chr(b & 0x7F)
    if (a & 0x80) != (b & 0x80):
        # shift variant of same base: same keycap (round-5 weighted rule)
        if ca == cb:
            return 0.0
    if ca in COORD and cb in COORD:
        ra, xa = COORD[ca]; rb, xb = COORD[cb]
        return math.hypot(ra - rb, xa - xb) / 1.25
    return 1.0


def class_cost(model, name):
    c = model.classes[name]
    if not c.get("enabled", True):
        return None
    return float(c["cost"]) - math.log(float(c.get("prior", 1.0)))


def generate_pool(model, T, profile, operators, ranker, layout_data, sim_args=None, include_prefix=True):
    """Return {word_id: candidate dict} for a query T and operator profile."""
    pool = {}
    entries = model.keys["entries"]

    def add_entry(ei, kind, cause="none", first=-1, edit_cost=0.0, cost_key=None):
        key, wid = entries[ei]
        existing = pool.get(wid)
        info = {
            "wid": wid, "kind": kind, "cause": cause, "first_error": first,
            "edit_cost": edit_cost, "key": key, "distance0": 1.0 if key == T else 0.0,
            "cost_rank": cost_key if cost_key is not None else edit_cost,
        }
        if existing is None:
            pool[wid] = info
        else:
            # completion wins over correction; keep cheaper correction otherwise
            if kind == "completion" and existing["kind"] != "completion":
                pool[wid] = info
            elif kind == "correction" and existing["kind"] != "completion":
                if edit_cost < existing["edit_cost"] - 1e-12:
                    pool[wid] = info

    def is_prefix(T):
        lo, hi = model.prefix_range(T)
        for i in range(lo, hi):
            key, wid = entries[i]
            if key == T:
                add_entry(i, "completion", edit_cost=0.0, cost_key=0.0)
            else:
                extra = float(profile.get("bounds", {}).get("extra_key_cost", 1.0))
                add_entry(i, "completion", edit_cost=extra * (len(key) - len(T)), cost_key=0.0)

    # Completion pools are prefix candidates; correction baselines are the
    # exact/edited key set (the live core unions both, DESIGN §3.3).
    if include_prefix:
        is_prefix(T)
    exact_ei = model.exact(T)
    if exact_ei is not None:
        add_entry(exact_ei, "completion", edit_cost=0.0, cost_key=0.0)

    if operators == "r1_r4":
        alpha = model.alpha
        thr = model.threshold
        L = len(T)
        # physical weighted substitutions among alphabet keys
        for pos in range(L):
            orig = T[pos]
            for a in alpha:
                if a == orig:
                    continue
                c = sub_cost_physical(orig, a)
                if c <= thr + 1e-9:
                    K = T[:pos] + bytes([a]) + T[pos + 1:]
                    ei = model.exact(K)
                    if ei is not None:
                        add_entry(ei, "correction", "substitution", pos, c, c)
        # deletions (typed extra key -> insertion) and insertions (omission)
        for pos in range(L):
            K = T[:pos] + T[pos + 1:]
            if K:
                ei = model.exact(K)
                if ei is not None:
                    add_entry(ei, "correction", "insertion", pos, 1.0, 1.0)
        for pos in range(L + 1):
            for a in alpha:
                K = T[:pos] + bytes([a]) + T[pos:]
                ei = model.exact(K)
                if ei is not None:
                    add_entry(ei, "correction", "omission", pos, 1.0, 1.0)
        return pool

    if operators == "r5_key":
        alpha = model.alpha
        L = len(T)
        for pos in range(L):
            orig = T[pos]
            for a in alpha:
                if a != orig:
                    K = T[:pos] + bytes([a]) + T[pos + 1:]
                    ei = model.exact(K)
                    if ei is not None:
                        add_entry(ei, "correction", "substitution", pos, sub_cost_physical(orig, a), 1.0)
        for pos in range(L):
            K = T[:pos] + T[pos + 1:]
            if K:
                ei = model.exact(K)
                if ei is not None:
                    add_entry(ei, "correction", "insertion", pos, 1.0, 1.0)
        for pos in range(L + 1):
            for a in alpha:
                K = T[:pos] + bytes([a]) + T[pos:]
                ei = model.exact(K)
                if ei is not None:
                    add_entry(ei, "correction", "omission", pos, 1.0, 1.0)
        return pool

    if operators == "r5_replay":
        # Replay edited sequences through hunmin-sim; map rendered NFD to lexicon words.
        if not sim_args:
            raise SystemExit("baseline-r5-replay needs --sim and --layout-data")
        sim, layout_data = sim_args
        alpha = model.alpha
        L = len(T)
        seqs = [T]
        for pos in range(L):
            for a in alpha:
                if a != T[pos]:
                    seqs.append(T[:pos] + bytes([a]) + T[pos + 1:])
        for pos in range(L):
            if L > 1:
                seqs.append(T[:pos] + T[pos + 1:])
        for pos in range(L + 1):
            for a in alpha:
                seqs.append(T[:pos] + bytes([a]) + T[pos:])
        # lexicon word -> NFD word (first match; duplicate rendered handled by lex id)
        nfd_to_wid = {}
        for wid, w in enumerate(model.lex["words"]):
            nfd = unicodedata.normalize("NFD", w)
            nfd_to_wid.setdefault(nfd, wid)
        lines = ["".join(token_to_sim(t) for t in s) for s in seqs]
        r = subprocess.run([str(sim), "--data", str(layout_data), "--layout", model.layout_id, "--batch"],
                           input="\n".join(lines) + "\n", capture_output=True, text=True,
                           encoding="utf-8", errors="replace", timeout=600)
        if r.returncode != 0:
            raise SystemExit(f"hunmin-sim --batch failed: {r.stderr[:200]}")
        for seq, line in zip(seqs, r.stdout.splitlines()):
            out = json.loads(line)
            raw = (out.get("commit") or "") + (out.get("preedit") or "")
            wid = nfd_to_wid.get(raw)
            if wid is not None:
                ei = model.exact(seq)
                kind = "correction" if seq != T else "completion"
                edit_cost = 0.0 if seq == T else 1.0
                if ei is not None:
                    add_entry(ei, kind, "none" if kind == "completion" else "substitution",
                              0 if kind == "completion" else (len(T) - len(seq) if len(T) > len(seq) else 0),
                              edit_cost, 1.6 if seq != T else 0.0)
        return pool

    # live: error-model rows, rare keys, transposition, doubling, omission/insertion
    alpha = model.alpha
    L = len(T)
    thr = model.threshold
    subst = model.classes["substitution"]
    subst_on = subst.get("enabled", True)
    for pos in range(L):
        orig = T[pos]
        if subst_on:
            for a, rowcost in model.adj.get(orig, {}).items():
                c = rowcost * float(subst["cost"]) - math.log(float(subst.get("prior", 1.0)))
                if c <= thr + 1e-9:
                    K = T[:pos] + bytes([a]) + T[pos + 1:]
                    ei = model.exact(K)
                    if ei is not None:
                        add_entry(ei, "correction", "substitution", pos, c, c)
        rc = class_cost(model, "rare_key_recall")
        if rc is not None:
            for a in model.rare:
                if a == orig:
                    continue
                K = T[:pos] + bytes([a]) + T[pos + 1:]
                ei = model.exact(K)
                if ei is not None and rc <= thr + 1e-9:
                    add_entry(ei, "correction", "rare_key_recall", pos, rc, rc)
    tc = class_cost(model, "transposition")
    if tc is not None and L >= 2:
        for pos in range(L - 1):
            if T[pos] != T[pos + 1] and tc <= thr + 1e-9:
                K = T[:pos] + bytes([T[pos + 1], T[pos]]) + T[pos + 2:]
                ei = model.exact(K)
                if ei is not None:
                    add_entry(ei, "correction", "transposition", pos, tc, tc)
    omc = class_cost(model, "omission")
    dblc = class_cost(model, "doubling")
    if L >= 2 and omc is not None:
        for pos in range(L):
            dbl = (pos > 0 and T[pos - 1] == T[pos]) or (pos + 1 < L and T[pos + 1] == T[pos])
            c = dblc if (dbl and dblc is not None) else omc
            cause = "doubling" if dbl else "insertion"
            if c is None or c > thr + 1e-9:
                continue
            K = T[:pos] + T[pos + 1:]
            ei = model.exact(K)
            if ei is not None:
                add_entry(ei, "correction", cause, pos, c, c)
    if alpha and omc is not None:
        for pos in range(L + 1):
            for a in alpha:
                dbl = (pos > 0 and T[pos - 1] == a) or (pos < L and T[pos] == a)
                c = dblc if (dbl and dblc is not None) else omc
                cause = "doubling" if dbl else "omission"
                if c is None or c > thr + 1e-9:
                    continue
                K = T[:pos] + bytes([a]) + T[pos:]
                ei = model.exact(K)
                if ei is not None:
                    add_entry(ei, "correction", cause, pos, c, c)
    return pool


# ------------------------------------------------------------ char ngram
class CharNgram:
    def __init__(self):
        self.uni = collections.Counter(); self.bi = collections.Counter(); self.tri = collections.Counter()
        self.uni_total = 0; self.V = 0
        self.bi_tot = collections.Counter(); self.bi_dist = collections.Counter()
        self.tri_tot = collections.Counter(); self.tri_dist = collections.Counter()

    @classmethod
    def train(cls, streams):
        m = cls()
        for s in streams:
            for i, tok in enumerate(s):
                m.uni[tok] += 1
                if i >= 1: m.bi[(s[i - 1], tok)] += 1
                if i >= 2: m.tri[(s[i - 2], s[i - 1], tok)] += 1
        m.uni_total = sum(m.uni.values()); m.V = len(m.uni)
        for (b, c), v in m.bi.items():
            m.bi_tot[b] += v; m.bi_dist[b] += 1
        for (a, b, c), v in m.tri.items():
            m.tri_tot[(a, b)] += v; m.tri_dist[(a, b)] += 1
        return m

    def p_uni(self, c):
        alpha = 0.1
        return (self.uni.get(c, 0) + alpha) / (self.uni_total + alpha * self.V)

    def p_bi(self, c, b):
        denom = self.bi_tot.get(b, 0)
        if denom <= 0: return self.p_uni(c)
        cnt = self.bi.get((b, c), 0); n1 = self.bi_dist.get(b, 0)
        lam = 0.75 * n1 / denom
        return max(cnt - 0.75, 0.0) / denom + lam * self.p_uni(c)

    def p_tri(self, c, a, b):
        denom = self.tri_tot.get((a, b), 0)
        if denom <= 0: return self.p_bi(c, b)
        cnt = self.tri.get((a, b, c), 0); n1 = self.tri_dist.get((a, b), 0)
        lam = 0.75 * n1 / denom
        return max(cnt - 0.75, 0.0) / denom + lam * self.p_bi(c, b)

    def logp(self, c, a, b):
        return math.log(self.p_tri(c, a, b))

    def word_score(self, key_bytes, prev_tokens):
        a, b = (prev_tokens[-2], prev_tokens[-1]) if len(prev_tokens) >= 2 else (("\x02", "\x02") if not prev_tokens else ("\x02", prev_tokens[-1]))
        toks = [token_spelling(t) for t in key_bytes] + [" "]
        s = 0.0
        for tok in toks:
            s += self.logp(tok, a, b)
            a, b = b, tok
        return s


def train_char_ngram(model, train_sentences, layout_data, sim):
    """Train the order-3 key-stream n-gram on public training sentences."""
    builder = _load_builder()
    sentences = []
    words = collections.Counter()
    HANGUL_RUN = re.compile(r"[\uac00-\ud7a3]+")
    with open(train_sentences, encoding="utf-8") as f:
        for line in f:
            line = line.strip()
            if not line:
                continue
            rec = json.loads(line)
            toks = HANGUL_RUN.findall(unicodedata.normalize("NFC", rec.get("text", "")))
            if toks:
                sentences.append(toks)
                words.update(toks)
    args = argparse.Namespace(data=str(layout_data), sim=str(sim))
    info = builder.derive_layout_keys(model.layout_id, words, args, pathlib.Path(sim), builder.load_jamo_keytable())
    keys = info["keys"]
    streams = []
    for toks in sentences:
        if not all(w in keys for w in toks):
            continue
        stream = ["\x02", "\x02"]
        for w in toks:
            stream.extend(token_spelling(t) for t in keys[w])
            stream.append(" ")
        streams.append(stream)
    return CharNgram.train(streams)


# -------------------------------------------------------------- ranking
def rank_pool(model, pool, T, ranker, profile, prev2=None, prev1=None, guard_dist0=True,
              suppress_valid=False, min_margin_milli=0, charlm=None, round5_order=False):
    if not pool:
        return []
    exact_wid = model.keys["key_to_wid"].get(T)
    if suppress_valid and exact_wid is not None:
        return []
    weights = profile.get("weights", {"context": 1.0, "frequency": 0.0, "recent": 0.0, "edit_cost": 0.0})
    for c in pool.values():
        wid = c["wid"]
        if c["kind"] == "completion":
            extra = float(profile.get("bounds", {}).get("extra_key_cost", 1.0))
            c["edit_cost"] = 0.0 if c["key"] == T else extra * (len(c["key"]) - len(T))
        c["context"] = context_feature(model.lex, prev2, prev1, wid)
        c["frequency"] = math.log(1.0 + model.lex["freqs"][wid])
        c["recent"] = 0.0
        c["distance0"] = 1.0 if c["key"] == T else 0.0
        if ranker in ("lexfreq",):
            score = float(model.lex["freqs"][wid])
        elif ranker in ("charlm", "hybrid"):
            if charlm is None:
                score = c["context"]
            else:
                cs = charlm.word_score(c["key"], [])
                if ranker == "hybrid":
                    score = 0.5 * cs + 0.5 * math.log(1.0 + model.lex["freqs"][wid])
                else:
                    score = cs
        elif ranker in ("m1", "m2"):
            score = c["context"]
        elif ranker in ("d_combined", "m3", "live"):
            w = weights
            score = (float(w.get("context", 1.0)) * c["context"] +
                     float(w.get("frequency", 0.0)) * c["frequency"] +
                     float(w.get("recent", 0.0)) * c["recent"] -
                     float(w.get("edit_cost", 0.0)) * c["edit_cost"])
        else:
            score = c["context"]
        c["score"] = score
        c["key_str"] = key_layout_string(c["key"])
    items = list(pool.values())
    if ranker == "lexfreq" and round5_order:
        items.sort(key=lambda c: (-model.lex["freqs"][c["wid"]], c["key_str"]))
    elif ranker == "lexfreq":
        items.sort(key=lambda c: (-c["score"], -model.lex["freqs"][c["wid"]],
                                  len(c["key"]), c["key"], model.lex["words"][c["wid"]]))
    elif round5_order:
        items.sort(key=lambda c: (-c["score"], -model.lex["freqs"][c["wid"]],
                                  c["key_str"], model.lex["words"][c["wid"]]))
    else:
        items.sort(key=lambda c: (-c["score"], -model.lex["freqs"][c["wid"]],
                                  len(c["key"]), c["key"], model.lex["words"][c["wid"]]))
    if guard_dist0 and exact_wid is not None:
        for i, c in enumerate(items):
            if c["wid"] == exact_wid:
                if i:
                    items.insert(0, items.pop(i))
                break
    if min_margin_milli > 0 and len(items) >= 2:
        margin = (items[0]["score"] - items[1]["score"]) * 1000.0
        if margin < min_margin_milli:
            return []
    return items[:3]


def keys_for_record(rec, model, layout_data, sim, builder, cache):
    if "keys_canonical" in rec:
        return bytes(token_from_spelling(s, model.layout) for s in rec["keys_canonical"])
    if "typed_canonical" in rec:
        return bytes(token_from_spelling(s, model.layout) for s in rec["typed_canonical"])
    if isinstance(rec.get("typed"), str):
        return symbols_to_tokens(rec["typed"], model.layout)
    if isinstance(rec.get("keys"), str) and "typed" in rec:
        return symbols_to_tokens(rec["keys"], model.layout)
    word = rec["word"]
    if word in cache:
        return cache[word]
    if isinstance(rec.get("keys"), list):
        out = bytes(token_from_spelling(s, model.layout) for s in rec["keys"])
    elif isinstance(rec.get("keys"), str):
        out = symbols_to_tokens(rec["keys"], model.layout)
    else:
        args = argparse.Namespace(data=str(layout_data), sim=str(sim))
        info = builder.derive_layout_keys(model.layout_id, collections.Counter([word]), args, pathlib.Path(sim), builder.load_jamo_keytable())
        if word not in info["keys"]:
            return None
        out = info["keys"][word]
    cache[word] = out
    return out


def evaluate(model, records, profile_name, ranker, operators, layout_data, sim,
             guard_dist0, suppress_valid, min_margin_milli, train_sentences):
    builder = _load_builder()
    charlm = None
    if ranker in ("charlm", "hybrid"):
        if not train_sentences:
            raise SystemExit("--ranker charlm/hybrid needs --train-sentences")
        charlm = train_char_ngram(model, train_sentences, layout_data, sim)
    cache = {}
    totals = collections.Counter()
    by_class = collections.defaultdict(collections.Counter)
    by_prefix = collections.defaultdict(collections.Counter)
    query_rows = []
    set_hash = hashlib.sha256()
    for rec in records:
        word = rec.get("word")
        if not word:
            continue
        wid = model.lex["word_id"].get(word)
        typed_rec = "typed" in rec or "typed_canonical" in rec
        if typed_rec:
            queries = [("typo:" + str(rec.get("class", "typo")), keys_for_record(rec, model, layout_data, sim, builder, cache), None)]
        else:
            K = keys_for_record(rec, model, layout_data, sim, builder, cache)
            if not K:
                continue
            queries = []
            L = len(K)
            seen = set()
            for frac in (0.25, 0.5, 0.75):
                n = max(1, int(round(L * frac)))
                if n not in seen:
                    seen.add(n)
                    queries.append(("completion-frac", K[:n], None))
            for n in (2, 4, 6):
                if n < L and n > 0 and n not in seen:
                    seen.add(n)
                    queries.append((f"completion-pos{n}", K[:n], None))
        for tag, T, _ in queries:
            if not T:
                continue
            prof_kind = "correction" if typed_rec else "completion"
            prof = find_ranking(model.ranking, model.surface, model.layout_id, prof_kind)
            include_prefix = (not typed_rec) or operators == "live"
            pool = generate_pool(model, T, prof, operators, ranker, layout_data,
                                 (sim, layout_data) if operators == "r5_replay" else None,
                                 include_prefix=include_prefix)
            prev2 = prev1 = None
            if "prev2" in rec:
                prev2 = model.lex["word_id"].get(rec["prev2"])
            if "prev1" in rec:
                prev1 = model.lex["word_id"].get(rec["prev1"])
            ranked = rank_pool(model, pool, T, ranker, prof, prev2, prev1,
                               guard_dist0, suppress_valid, min_margin_milli, charlm,
                               round5_order=(profile_name in ("baseline-r5-key", "baseline-r5-replay")))
            top = [c["wid"] for c in ranked]
            cand_words = sorted(model.lex["words"][c["wid"]] for c in pool.values())
            set_hash.update(json.dumps([tag, " ".join(token_spelling(t) for t in T),
                                        rec.get("word"), cand_words],
                                       ensure_ascii=False, separators=(",", ":")).encode("utf-8"))
            set_hash.update(b"\n")
            key = "top1" if top and wid is not None and top[0] == wid else ""
            dec = {(tag): 1, "suggested": 1 if top else 0,
                   "top1": 1 if key else 0,
                   "top3": 1 if (wid is not None and wid in top[:3]) else 0}
            totals["total"] += 1
            for k, v in dec.items():
                if k != "total":
                    totals[k] += v
            for grp, label in ((by_class, str(rec.get("class", "completion" if not typed_rec else "typo"))),
                               (by_prefix, tag)):
                grp[label]["total"] += 1
                for k, v in dec.items():
                    if k != "total":
                        grp[label][k] += v
            query_rows.append({"tag": tag, "typed": " ".join(token_spelling(t) for t in T),
                               "word": word, "top3": [model.lex["words"][w] for w in top[:3]]})
    def pct(ct):
        t = ct.get("total", 0); o = ct.get("suggested", 0)
        return {
            "total": t, "suggested": o,
            "suggested_rate": (o / t) if t else None,
            "top1": ct.get("top1", 0), "top3": ct.get("top3", 0),
            "top1_acc": (ct.get("top1", 0) / t) if t else None,
            "top3_acc": (ct.get("top3", 0) / t) if t else None,
            "false_suggestion_rate_among_suggestions": ((o - ct.get("top1", 0)) / o) if o else None,
        }
    return {
        "profile": profile_name, "layout": model.layout_id, "surface": model.surface,
        "ranker": ranker, "operators": operators,
        "guards": {"dist0": bool(guard_dist0), "suppress_valid": bool(suppress_valid),
                   "min_margin_milli": min_margin_milli},
        "metrics": pct(totals),
        "by_class": {k: pct(v) for k, v in sorted(by_class.items())},
        "by_prefix": {k: pct(v) for k, v in sorted(by_prefix.items())},
        "queries": query_rows,
        "candidate_set_sha256": set_hash.hexdigest(),
    }


def summary_of(result):
    """Aggregate-only candidate-eval result for --summary-out / --eval-result."""
    allowed = ("profile", "layout", "surface", "ranker", "operators",
               "guards", "metrics", "by_class", "by_prefix", "comparison",
               "candidate_set_sha256")
    return {k: result[k] for k in allowed if k in result}


def _is_num(value):
    if isinstance(value, bool):
        return False
    if isinstance(value, int):
        return True
    if isinstance(value, float):
        return math.isfinite(value)
    return False


def _row_values_finite(row):
    for k, v in row.items():
        if isinstance(v, bool) or v is None or isinstance(v, (int, float)):
            if isinstance(v, float) and not math.isfinite(v):
                return False
        else:
            return False
    return True


def is_equality_eligible(exp):
    """True only when provenance, denominators, accuracy rows and a documented set hash pin it."""
    if not isinstance(exp, dict):
        return False
    src = exp.get("source_table")
    if not isinstance(src, str) or not src.strip():
        return False
    if not isinstance(exp.get("candidate_set_sha256"), str):
        return False
    if len(exp["candidate_set_sha256"]) != 64 or any(
            c not in "0123456789abcdef" for c in exp["candidate_set_sha256"]):
        return False
    metrics = exp.get("metrics")
    if not isinstance(metrics, dict) or not _row_values_finite(metrics):
        return False
    for k in ("total", "suggested"):
        val = metrics.get(k)
        if type(val) is not int or val < 0:
            return False
    if metrics.get("suggested", 0) > metrics.get("total", 0):
        return False
    for k in ("top1_acc", "top3_acc"):
        if not _is_num(metrics.get(k)):
            return False
    for group in ("by_class", "by_prefix"):
        rows = exp.get(group)
        if not isinstance(rows, dict) or not rows:
            return False
        for row in rows.values():
            if not isinstance(row, dict) or not _row_values_finite(row):
                return False
            for k in ("total", "suggested"):
                val = row.get(k)
                if type(val) is not int or val < 0:
                    return False
            if row.get("suggested", 0) > row.get("total", 0):
                return False
            for k in ("top1_acc", "top3_acc"):
                if not _is_num(row.get(k)):
                    return False
    return True


def compare_expected(result, expected_path, tol_pp):
    exp = read_json(expected_path)
    failures = []
    if not _is_num(tol_pp) or tol_pp < 0:
        failures.append({"key": "tolerance_pp", "got": tol_pp,
                         "error": "invalid tolerance"})
        tol = 0.0
    else:
        tol = tol_pp / 100.0

    def walk(prefix, got, want):
        if isinstance(want, dict):
            if not isinstance(got, dict):
                failures.append({"key": prefix, "got": got, "want": want,
                                 "error": "expected object"})
                return
            for k, v in want.items():
                child = prefix + "." + k if prefix else k
                if k not in got:
                    failures.append({"key": child, "got": None, "want": v})
                    continue
                walk(child, got[k], v)
        elif isinstance(want, bool):
            if not isinstance(got, bool) or got != want:
                failures.append({"key": prefix, "got": got, "want": want})
        elif isinstance(want, (int, float)) and not isinstance(want, bool):
            if not _is_num(want):
                failures.append({"key": prefix, "got": got, "want": want,
                                 "error": "non-finite expected number"})
                return
            if not _is_num(got):
                failures.append({"key": prefix, "got": got, "want": want,
                                 "error": "expected numeric"})
                return
            leaf = prefix.split(".")[-1]
            if leaf in ("total", "suggested"):
                if got != want:
                    failures.append({"key": prefix, "got": got, "want": want,
                                     "exact": True})
            elif abs(got - want) > tol + 1e-12:
                failures.append({"key": prefix, "got": got, "want": want,
                                 "tol_pp": tol_pp})
        elif want is None:
            if got is not None:
                failures.append({"key": prefix, "got": got, "want": want})
        else:
            failures.append({"key": prefix, "got": got, "want": want,
                             "error": "unsupported expected value type"})
    if "candidate_set_sha256" in exp:
        if result.get("candidate_set_sha256") != exp["candidate_set_sha256"]:
            failures.append({"key": "candidate_set_sha256",
                             "got": result.get("candidate_set_sha256"),
                             "want": exp["candidate_set_sha256"]})
    for top in ("metrics", "by_class", "by_prefix"):
        if top in exp:
            walk(top, result.get(top, {}), exp[top])
    return failures

def compare_status(result, expected_path, tol_pp):
    exp = read_json(expected_path)
    failures = compare_expected(result, expected_path, tol_pp)
    eligible = is_equality_eligible(exp)
    if not eligible:
        status = "unverified"
    elif failures:
        status = "not_reproduced"
    else:
        status = "reproduced"
    return {"failures": failures, "equality_eligible": eligible,
            "status": status}


def selfcheck():
    data = DEFAULT_FIXTURE / "candidate"
    held = DEFAULT_FIXTURE / "heldout.jsonl"
    records = [json.loads(l) for l in held.read_text(encoding="utf-8").splitlines() if l.strip()]
    model = Model(data, "dubeolsik", ROOT / "libhunmin" / "data")
    res = evaluate(model, records, "live", "m1", "live", ROOT / "libhunmin" / "data", None,
                   True, False, 0, None)
    assert res["metrics"]["total"] >= 8, res["metrics"]
    assert res["metrics"]["top1_acc"] and res["metrics"]["top1_acc"] > 0.5, res["metrics"]
    tags = {q["tag"] for q in res["queries"]}
    assert any(t.startswith("typo:") for t in tags), tags
    res2 = evaluate(model, records, "baseline-r1-r4", "lexfreq", "r1_r4",
                    ROOT / "libhunmin" / "data", None, True, False, 0, None)
    assert res2["metrics"]["total"] == res["metrics"]["total"]
    assert res2["candidate_set_sha256"]
    res3 = evaluate(model, records, "baseline-r5-key", "lexfreq", "r5_key",
                    ROOT / "libhunmin" / "data", None, True, False, 0, None)
    failures = compare_expected(res3, DEFAULT_FIXTURE / "expected-baseline-r5-key.json", 0.05)
    assert not failures, failures
    summary = summary_of(res3)
    assert "queries" not in summary and summary["candidate_set_sha256"]
    exp_path = DEFAULT_FIXTURE / "expected-baseline-r5-key.json"
    assert not is_equality_eligible(read_json(exp_path)), "fixture expected lacks denominators/source"
    st = compare_status(res3, exp_path, 0.05)
    assert st["status"] == "unverified" and not st["failures"], st
    # denominator identity is exact even when accuracy passes tolerance
    import tempfile
    def expected_from(res, **over):
        doc = {
            "source_table": "synthetic selfcheck",
            "candidate_set_sha256": res["candidate_set_sha256"],
            "metrics": {k: res["metrics"][k] for k in
                        ("total", "suggested", "top1_acc", "top3_acc")},
            "by_class": {k: {kk: row[kk] for kk in
                             ("total", "suggested", "top1_acc", "top3_acc")}
                         for k, row in res["by_class"].items()},
            "by_prefix": {k: {kk: row[kk] for kk in
                              ("total", "suggested", "top1_acc", "top3_acc")}
                          for k, row in res["by_prefix"].items()},
        }
        doc.update(over)
        return doc
    with tempfile.TemporaryDirectory(prefix="hunmin-cand-selfcheck-") as td:
        td = pathlib.Path(td)
        good_doc = expected_from(res3)
        assert is_equality_eligible(good_doc), "complete expected not eligible"
        good = td / "good.json"
        good.write_text(json.dumps(good_doc), encoding="utf-8")
        st_good = compare_status(res3, good, 0.05)
        assert st_good["status"] == "reproduced" and not st_good["failures"], st_good

        def check_case(name, doc, want_status, key_check=None):
            path = td / f"{name}.json"
            path.write_text(json.dumps(doc), encoding="utf-8")
            st = compare_status(res3, path, 0.05)
            assert st["status"] == want_status, (name, st)
            if key_check is not None:
                assert any(key_check(f) for f in st["failures"]), (name, st["failures"])

        bad_metrics = expected_from(res3)
        bad_metrics["metrics"]["total"] = res3["metrics"]["total"] + 1
        check_case("bad_total", bad_metrics, "not_reproduced",
                   lambda f: f.get("key") == "metrics.total" and f.get("exact"))
        bad_class = expected_from(res3)
        first_cls = next(iter(bad_class["by_class"]))
        bad_class["by_class"][first_cls]["total"] += 1
        check_case("bad_class_total", bad_class, "not_reproduced",
                   lambda f: f.get("key", "").endswith(".total") and f.get("exact"))
        bad_prefix = expected_from(res3)
        first_pfx = next(iter(bad_prefix["by_prefix"]))
        bad_prefix["by_prefix"][first_pfx]["suggested"] -= 1
        check_case("bad_prefix_suggested", bad_prefix, "not_reproduced",
                   lambda f: f.get("key", "").endswith(".suggested") and f.get("exact"))
        bad_hash = expected_from(res3)
        bad_hash["candidate_set_sha256"] = "0" * 64
        check_case("bad_hash", bad_hash, "not_reproduced",
                   lambda f: f.get("key") == "candidate_set_sha256")
        bad_acc = expected_from(res3)
        bad_acc["metrics"]["top1_acc"] = 1.0 - (bad_acc["metrics"]["top1_acc"] or 0)
        check_case("bad_acc", bad_acc, "not_reproduced",
                   lambda f: f.get("key") == "metrics.top1_acc")
        malformed = expected_from(res3)
        malformed["by_class"][first_cls]["top1_acc"] = "not-a-number"
        check_case("malformed_leaf", malformed, "unverified",
                   lambda f: f.get("error") == "unsupported expected value type")
        no_prefix = expected_from(res3)
        no_prefix.pop("by_prefix")
        assert not is_equality_eligible(no_prefix)
        no_acc = expected_from(res3)
        no_acc["metrics"].pop("top1_acc")
        assert not is_equality_eligible(no_acc)
        no_class_denoms = expected_from(res3)
        no_class_denoms["by_class"][first_cls].pop("total")
        assert not is_equality_eligible(no_class_denoms)
        # non-finite numbers and negative denominators are rejected
        nan_doc = expected_from(res3)
        nan_doc["metrics"]["top1_acc"] = float("nan")
        assert not is_equality_eligible(nan_doc)
        nan_path = td / "nan.json"
        nan_path.write_text(json.dumps(nan_doc, allow_nan=True), encoding="utf-8")
        st_nan = compare_status(res3, nan_path, 0.05)
        assert st_nan["status"] == "unverified", st_nan
        assert any(f.get("error") == "non-finite expected number"
                   for f in st_nan["failures"]), st_nan["failures"]
        nan_class = expected_from(res3)
        nan_class["by_class"][first_cls]["top1_acc"] = float("nan")
        assert not is_equality_eligible(nan_class)
        nan_class_path = td / "nan_class.json"
        nan_class_path.write_text(json.dumps(nan_class, allow_nan=True),
                                  encoding="utf-8")
        st_nan_c = compare_status(res3, nan_class_path, 0.05)
        assert st_nan_c["status"] == "unverified"
        assert any(f.get("error") == "non-finite expected number"
                   for f in st_nan_c["failures"]), st_nan_c["failures"]
        inf_doc = expected_from(res3)
        inf_doc["metrics"]["top3_acc"] = float("inf")
        assert not is_equality_eligible(inf_doc)
        neg_den = expected_from(res3)
        neg_den["metrics"]["total"] = -1
        assert not is_equality_eligible(neg_den)
        nan_got = json.loads(json.dumps(res3))
        nan_got["metrics"]["top1_acc"] = float("nan")
        got_fail = compare_expected(nan_got, good, 0.05)
        assert any(f.get("key") == "metrics.top1_acc" and
                   f.get("error") == "expected numeric" for f in got_fail), got_fail
    print(json.dumps({"selfcheck": "ok", "queries": res["metrics"]["total"],
                      "live_top1": res["metrics"]["top1_acc"],
                      "baseline_top1": res3["metrics"]["top1_acc"]}, ensure_ascii=False))


def main():
    _rc = getattr(sys.stdout, "reconfigure", None)
    if _rc:
        _rc(encoding="utf-8", errors="replace")
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--profile", choices=["baseline-r1-r4", "baseline-r5-key",
                                          "baseline-r5-replay", "live"], default="live")
    ap.add_argument("--ranker", choices=["lexfreq", "charlm", "hybrid", "m1", "m2", "m3",
                                         "d_combined", "live"], default=None)
    ap.add_argument("--operators", choices=["r1_r4", "live", "r5_key", "r5_replay"], default=None)
    ap.add_argument("--layout", default="dubeolsik")
    ap.add_argument("--surface", choices=["physical", "onscreen"], default=None)
    ap.add_argument("--heldout")
    ap.add_argument("--data", default=None, help="candidate data directory")
    ap.add_argument("--layout-data", default=str(ROOT / "libhunmin" / "data"))
    ap.add_argument("--sim", default=str(ROOT / "build" / "hunmin-sim.exe"))
    ap.add_argument("--train-sentences")
    ap.add_argument("--out")
    ap.add_argument("--summary-out")
    ap.add_argument("--expected")
    ap.add_argument("--tolerance-pp", type=float, default=0.05)
    ap.add_argument("--guard-dist0", type=int, default=1)
    ap.add_argument("--suppress-valid", type=int, default=0)
    ap.add_argument("--min-margin-milli", type=int, default=0)
    ap.add_argument("--selfcheck", action="store_true")
    args = ap.parse_args()
    if args.selfcheck:
        selfcheck()
        return
    if not args.heldout or not args.data:
        ap.error("--heldout and --data are required unless --selfcheck")
    data = pathlib.Path(args.data)
    model = Model(data, args.layout, args.layout_data, args.surface)
    records = []
    with open(args.heldout, encoding="utf-8") as f:
        txt = f.read().strip()
    if not txt:
        raise SystemExit("empty heldout file")
    if txt.startswith("[") or txt.startswith("{"):
        try:
            obj = json.loads(txt)
        except json.JSONDecodeError:
            obj = None
        if isinstance(obj, dict) and "instances" in obj:
            records = obj["instances"]
        elif isinstance(obj, list):
            records = obj
        else:
            records = [json.loads(l) for l in txt.splitlines() if l.strip()]
    else:
        records = [json.loads(l) for l in txt.splitlines() if l.strip()]
    operators = args.operators
    if operators is None:
        operators = {"baseline-r1-r4": "r1_r4", "baseline-r5-key": "r5_key",
                     "baseline-r5-replay": "r5_replay", "live": "live"}[args.profile]
    ranker = args.ranker
    if ranker is None:
        ranker = "live" if args.profile == "live" else "m1"
    result = evaluate(model, records, args.profile, ranker, operators, args.layout_data,
                      args.sim, bool(args.guard_dist0), bool(args.suppress_valid),
                      args.min_margin_milli, args.train_sentences)
    if args.expected:
        st = compare_status(result, args.expected, args.tolerance_pp)
        result["comparison"] = {"expected": args.expected,
                                "tolerance_pp": args.tolerance_pp,
                                "failures": st["failures"],
                                "ok": not st["failures"],
                                "equality_eligible": st["equality_eligible"],
                                "status": st["status"]}
    if args.summary_out:
        pathlib.Path(args.summary_out).write_text(
            json.dumps(summary_of(result), ensure_ascii=False, indent=1) + "\n",
            encoding="utf-8")
    text = json.dumps(result, ensure_ascii=False, indent=1) + "\n"
    if args.out:
        pathlib.Path(args.out).write_text(text, encoding="utf-8")
    else:
        sys.stdout.write(text)
    if args.expected and result["comparison"]["failures"]:
        raise SystemExit(1)


if __name__ == "__main__":
    main()
