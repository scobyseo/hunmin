#!/usr/bin/env python3
# SPDX-License-Identifier: LGPL-2.1-or-later
"""Selfcheck for the synthetic FE24 candidate fixture (#456).

Verifies the committed fixture is self-consistent and stays out of
libhunmin/data/candidate/ (B11 licence/AI-Hub gate), checks the canonical
token byte/spelling goldens against the fixture key indexes, runs doctor.py on
the fixture and the evaluation tool's --selfcheck.
"""
import json
import pathlib
import struct
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
FIX = ROOT / "libhunmin" / "tests" / "fixtures" / "candidate"
US_BASE = "`1234567890-=[]\\;',./"
US_SHIFT = "~!@#$%^&*()_+{}|:\"<>?"
SHIFT_TO_BASE = {s: b for b, s in zip(US_BASE, US_SHIFT)}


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
    assert b[:8] == b"HMKEY001"
    off = 8
    off += 4
    lidlen = struct.unpack_from("<I", b, off)[0]; off += 4
    lid = b[off:off + lidlen].decode(); off += lidlen
    n, spk, ptm = struct.unpack_from("<III", b, off); off += 12
    entries = []
    for _ in range(n):
        kl = b[off]; off += 1
        key = b[off:off + kl]; off += kl
        wid = struct.unpack_from("<I", b, off)[0]; off += 4
        entries.append((key, wid))
    return lid, entries


def main():
    _rc = getattr(sys.stdout, "reconfigure", None)
    if _rc:
        _rc(encoding="utf-8", errors="replace")
    gold = json.loads((FIX / "goldens.json").read_text(encoding="utf-8"))
    # B11: no candidate artefact may be committed under libhunmin/data yet.
    assert not (ROOT / "libhunmin" / "data" / "candidate").exists(), \
        "B11 gate: libhunmin/data/candidate must not exist before the licence ruling"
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
    # doctor on the fixture
    r = subprocess.run([sys.executable, str(ROOT / "tools" / "doctor.py"), str(FIX)],
                       capture_output=True, text=True, encoding="utf-8", errors="replace")
    assert r.returncode == 0, r.stdout + r.stderr
    # evaluation tool selfcheck
    r = subprocess.run([sys.executable, str(ROOT / "tools" / "candidate-eval.py"), "--selfcheck"],
                       capture_output=True, text=True, encoding="utf-8", errors="replace")
    assert r.returncode == 0, r.stdout + r.stderr
    # provenance recorded by the builder
    meta = json.loads((FIX / "candidate" / "meta.json").read_text(encoding="utf-8"))
    assert meta["licence"]["redistributable"] is True
    assert meta["source"]["public_data_only"] is True
    assert meta["source"]["personal_text_read"] is False
    assert meta["verification"]["replay_verified"] is True
    print(json.dumps({"fixture_check": "ok", "bits": len(gold["canonical_tokens"]),
                      "eval": r.stdout.strip()}, ensure_ascii=False))


if __name__ == "__main__":
    main()
