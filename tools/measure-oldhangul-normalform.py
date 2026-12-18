#!/usr/bin/env python3
"""Measure the three 옛한글 normal-form options on the 훈민정음 언해 text.

Issue #239 asks how far each option moves the engine before the maintainer
chooses one:

  A  current engine: precomposed when all three jamo are modern, conjoining
     otherwise (what `tools/type-hunminjeong.py` records today);
  B  engine emits the conjoining form for every commitment;
  C  both sides are normalised to a written-down rule (the four Unicode
     normal forms are measured here; a rule that maps distinct archaic jamo
     to modern ones is NOT a Unicode normal form and is counted separately).

The text is `tests/golden/texts/hunminjeongum.txt`, typed through
`sin3-p2-yet` with `tools/type-hunminjeong.py`'s measured slot probe. Non-Hangul
characters (hanja, the 언해 marks, compatibility ㅀ) are client-delivered and are
excluded, as in that tool. Everything is ASCII on stdout so the CP949 console
cannot turn a measurement into an encoding error.

    python3 tools/measure-oldhangul-normalform.py
    python3 tools/measure-oldhangul-normalform.py --json-out /tmp/normalform.json
"""
import argparse
import importlib.util
import json
import pathlib
import unicodedata
from typing import Any, Literal, cast

try:  # issue #272 phase 2: one ROOT derivation, with a file-relative fallback
    from _common import ROOT as _COMMON_ROOT
except ImportError:  # run from outside tools/: derive from this file
    _COMMON_ROOT = pathlib.Path(__file__).resolve().parent.parent

ROOT = _COMMON_ROOT
DEFAULT_TEXT = ROOT / "tests" / "golden" / "texts" / "hunminjeongum.txt"
DEFAULT_DATA = ROOT / "libhunmin" / "data"
DEFAULT_SIM = ROOT / "build" / "hunmin-sim"
DEFAULT_LAYOUT = "sin3-p2-yet"
FORMS = ("raw", "NFC", "NFD", "NFKD")


def load_typer() -> Any:
    spec = importlib.util.spec_from_file_location(
        "type_hunminjeong", ROOT / "tools" / "type-hunminjeong.py")
    if spec is None or spec.loader is None:
        raise SystemExit("cannot load tools/type-hunminjeong.py")
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def hangul(ch: str) -> bool:
    return 0xAC00 <= ord(ch) <= 0xD7A3 or 0x1100 <= ord(ch) <= 0x11FF


def clusters(s: str) -> list[str]:
    """Hangul syllable groups: a precomposed syllable or a cho-led jamo run."""
    out: list[str] = []
    cur = ""

    def flush() -> None:
        nonlocal cur
        if cur:
            out.append(cur)
            cur = ""

    for ch in s:
        cp = ord(ch)
        if 0xAC00 <= cp <= 0xD7A3:
            flush()
            out.append(ch)
        elif 0x1100 <= cp <= 0x11FF:
            if cp <= 0x115F:
                flush()
            cur += ch
        else:
            flush()
    flush()
    return out


NormalForm = Literal["NFC", "NFD", "NFKC", "NFKD"]


def normalize(form: str, s: str) -> str:
    return s if form == "raw" else unicodedata.normalize(cast(NormalForm, form), s)


def is_precomposed(cluster: str) -> bool:
    return bool(cluster) and 0xAC00 <= ord(cluster[0]) <= 0xD7A3


def type_text(th: Any, text_file: pathlib.Path, layout: str) -> list[tuple[str, str, str, str]]:
    raw = text_file.read_text(encoding="utf-8")
    text = " ".join(line for line in raw.splitlines()
                    if line.strip() and not line.lstrip().startswith("#"))
    C, J, G, _C2, J2, G2, JC, CH = th.probe_slots(layout)
    COMPOSE = th.build_compose(C, G)
    JG = dict(th.build_jong_compose(G))
    for jamo, keys in G2.items():
        JG[jamo] = keys
    out = []
    for word in text.split(" "):
        target = "".join(ch for ch in word if hangul(ch))
        if not target:
            continue
        keys = "".join(th.build(*th.slots_of(t), C, J, G, COMPOSE, JG, J2, JC, CH)
                       for t in th.split_syllables(target) if t != " ")
        rec = th.batch([keys + " "], layout)[0]
        engine = rec["commit"] + rec["preedit"]
        out.append((word, target, keys, engine))
    return out


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--text-file", type=pathlib.Path, default=DEFAULT_TEXT)
    ap.add_argument("--layout", default=DEFAULT_LAYOUT)
    ap.add_argument("--sim", type=pathlib.Path, default=DEFAULT_SIM)
    ap.add_argument("--data", type=pathlib.Path, default=DEFAULT_DATA)
    ap.add_argument("--json-out", type=pathlib.Path, default=None)
    a = ap.parse_args()

    th = load_typer()
    th.SIM = a.sim
    th.DATA = a.data
    words = type_text(th, a.text_file, a.layout)

    matches = {f: sum(1 for _w, t, _k, e in words
                      if normalize(f, e) == normalize(f, t)) for f in FORMS}

    text_syllables: list[str] = []
    for _w, t, _k, _e in words:
        text_syllables += clusters(t)
    text_pre = sum(1 for c in text_syllables if is_precomposed(c))
    text_changed = {f: sum(1 for c in text_syllables
                           if normalize(f, c) != c) for f in ("NFC", "NFD", "NFKD")}

    matched_engine: list[str] = []
    for _w, t, _k, e in words:
        if e == t:
            matched_engine += clusters(e)
    engine_pre = sum(1 for c in matched_engine if is_precomposed(c))
    engine_changed = {f: sum(1 for c in matched_engine
                             if normalize(f, c) != c) for f in ("NFC", "NFD", "NFKD")}

    # Option B: every commitment is emitted as conjoining jamo (NFD).
    b_raw = sum(1 for _w, t, _k, e in words if normalize("NFD", e) == t)
    b_nfd = sum(1 for _w, t, _k, e in words
                if normalize("NFD", e) == normalize("NFD", t))
    mismatches = [(w, t, k, e) for w, t, k, e in words if e != t]

    print(f"text: {a.text_file.relative_to(ROOT) if a.text_file.is_relative_to(ROOT) else a.text_file}"
          f"  layout: {a.layout}")
    print(f"words: {len(words)}  text syllables: {len(text_syllables)}"
          f" ({text_pre} precomposed, {len(text_syllables) - text_pre} conjoining jamo)")
    print()
    print("Option A (current engine emission), word match / %d:" % len(words))
    for f in FORMS:
        print(f"  {f:4}: {matches[f]}/{len(words)}")
    print(f"  engine-emitted syllables compared on the {matches['raw']} raw-matching words:"
          f" {len(matched_engine)} ({engine_pre} precomposed,"
          f" {len(matched_engine) - engine_pre} conjoining jamo)")
    for w, t, k, e in mismatches:
        print(f"  mismatch: keys={ascii(k)} text={ascii(t)} engine={ascii(e)}"
              f" codepoints={[f'U+{ord(c):04X}' for c in t]}"
              f" vs {[f'U+{ord(c):04X}' for c in e]}")
    print()
    print("Option B (engine emits conjoining jamo for every commitment):")
    print(f"  engine syllable emissions that change form: {engine_pre}/{len(matched_engine)}"
          f" (every precomposed cluster becomes conjoining)")
    print(f"  word match against raw text: {b_raw}/{len(words)}")
    print(f"  word match against NFD text: {b_nfd}/{len(words)}")
    print()
    print("Option C (both sides normalised to one written rule):")
    for f in ("NFC", "NFD", "NFKD"):
        print(f"  rule {f:4}: word match {matches[f]}/{len(words)};"
              f" text syllables changing form {text_changed[f]}/{len(text_syllables)};"
              f" engine syllables changing form {engine_changed[f]}/{len(matched_engine)}")
    print()
    print("Letter identity not bridged by any Unicode normal form:")
    print("  U+1121 HANGUL CHOSEONG PIEUP-SIOS vs U+110A HANGUL CHOSEONG SSANGSIOS")
    print("  (both are singleton canonical decompositions; NFC/NFD/NFKC/NFKD keep them distinct)")
    print("  text syllables that use an archaic-to-modern mapping outside Unicode: "
          f"{sum(1 for c in text_syllables if 'ᄡ' in c)}")

    if a.json_out:
        report = {
            "meta": {
                "tool": "tools/measure-oldhangul-normalform.py",
                "source": str(a.text_file),
                "layout": a.layout,
                "method": "tools/type-hunminjeong.py measured slot probe + hunmin-sim "
                          "--batch; cluster/render comparison over raw, NFC, NFD, NFKD; "
                          "Option B simulated as NFD of each engine emission",
                "excluded": "non-Hangul characters (hanja, 언해 marks, compatibility ㅀ) "
                            "are client-delivered and stripped as type-hunminjeong.py does",
                "not_represented": "a rule mapping distinct archaic jamo to modern ones is "
                                   "not a Unicode normal form; Unicode normalization leaves "
                                   "U+1121 (ᄡ) and U+110A (ᄊ) distinct",
            },
            "words": len(words),
            "text_syllables": {"total": len(text_syllables), "precomposed": text_pre,
                               "jamo": len(text_syllables) - text_pre},
            "matches": matches,
            "text_changed": text_changed,
            "engine_changed": engine_changed,
            "engine_syllables_matched_words": {
                "total": len(matched_engine), "precomposed": engine_pre,
                "jamo": len(matched_engine) - engine_pre},
            "option_b": {"engine_form_changes": engine_pre, "match_raw": b_raw,
                         "match_nfd": b_nfd},
            "mismatches": [{"keys": k, "text": t, "engine": e} for _w, t, k, e in mismatches],
        }
        a.json_out.write_text(json.dumps(report, ensure_ascii=False, indent=1) + "\n",
                              encoding="utf-8")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
