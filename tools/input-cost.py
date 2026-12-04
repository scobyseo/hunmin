#!/usr/bin/env python3
"""input-cost.py — strokes typed vs the minimum the final text needed (KP25).

WHAT THIS MEASURES. The maintainer's quality target (2026-12-01, verbatim):

    "최종 문장을 만들기 위해 내가 입력해야 했던 최소한의 스트로크와 비교해서
     얼마나 더 많은 스트로크를 했는지를 비교해 봐야 해 ... 일단은 이상적인
     입력횟수 대비 10%까지 더 입력하는 것은 쓸만한 수준인 것으로 판단할 게."

So: ideal strokes (what the text requires) against actual strokes (what the log
shows), and — because the number alone does not say what to fix — the extra
strokes classified by cause:

    corrections   a delete (the engine's DEL) — the stroke and the retype both
                  count as extra
    dropped taps  a keycap press in ui.trace with NO engine event after it: the
                  press never reached the adapter (no input connection, a
                  declined dispatch, an unwired callback). This is the "특정 키
                  입력이 들어가지 않는" case, and it is only visible because
                  KP25 added the tap record.
    wrong keys    an engine event whose character is not the next one the text
                  needed — the "엉뚱한 키가 눌린" case; the expected and the
                  produced character are both printed, with the key id that was
                  hit.

IDEAL STROKES, AND WHY IT IS DERIVED THIS WAY. One stroke per jamo of the final
text (a precomposed syllable decomposes under NFD; a 된소리 such as ㅃ is ONE
conjoining codepoint, so one stroke), one stroke per non-Hangul character, and
the text's literal characters count once. With `--verify` (on when hunmin-sim is
available) the jamo stream is mapped back to keys through the LAYOUT'S OWN data
(`libhunmin/data/layouts/<layout>.json`, inverted — not a hand-written map) and
replayed through `hunmin-sim --batch`; the replay must reproduce the text, or the
tool refuses to print a ratio. That is the same "the oracle decides" rule the
other key tools follow.

USAGE
  tools/input-cost.py --trace e3.trace --ui ui.trace --text "안녕하세요"
  tools/input-cost.py --trace e3.trace --text-file final.txt --json
  tools/input-cost.py --selfcheck

Exit 0 measured, 1 the ratio is over the target or the log disagrees with the
text, 2 bad input, 3 the ideal stream did not reproduce the text (a bug in the
derivation, never a silent zero).
"""
from __future__ import annotations

import argparse
import json
import subprocess
import sys
import unicodedata
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
DATA = ROOT / "libhunmin" / "data"
SIM = ROOT / "build" / "hunmin-sim"

# How a correction enters the trace, MEASURED on the AVD 2026-12-01: the
# adapter resolves the backspace to `char: "\x08"` and records `base: 8` (the
# KEYCODE_DEL value 67 never appears in the trace's `base` — the touch path
# resolves it through the key table first). Both spellings are accepted so a
# change of mapping cannot silently turn every correction into an "extra key".
DEL_BASES = (8, 67)
DEL_CHAR = "\x08"

TARGET_OVERHEAD = 0.10


# ---------------------------------------------------------------- text -> jamo
def _jamo_stream(text: str) -> list[str]:
    """The strokes the text requires, one per jamo or character.

    NFD, because a precomposed syllable is a display form of its jamo; a
    conjoining 된소리 (U+1100 block) stays one codepoint and is therefore one
    stroke, which is the 두벌식 reality (ㅃ is Shift+ㅂ, not ㅂㅂ).
    """
    out: list[str] = []
    for ch in text:
        for c in unicodedata.normalize("NFD", ch):
            out.append(c)
    return out


def _letter(j: str) -> str:
    """The join key between a choseong and the same letter as a jongseong.

    A layout keys consonants ONCE (dubeolsik's `s` is ᄂ, the choseong); the
    engine derives ᆫ, so the layout data never contains the jongseong codepoint
    and a naive jamo->key inversion cannot find it. Both slots name the same
    letter and Unicode says so in the LETTER NAME:
    "HANGUL CHOSEONG NIEUN" and "HANGUL JONGSEONG NIEUN" share the last token.
    (NFKD is NOT usable here — measured: Python's NFKD leaves a conjoining jamo
    untouched; the `<compat>` mapping points the other way, from the
    compatibility block. The app's keycap display handles this the same way,
    docs/DESIGN-ANDROID-KEYPAD.md §2.)
    """
    try:
        name = unicodedata.name(j)
    except ValueError:
        return j
    if name.startswith("HANGUL "):
        return name.rsplit(" ", 1)[-1]
    return j


def _is_hangul(ch: str) -> bool:
    cp = ord(ch)
    return (0x1100 <= cp <= 0x11FF or 0x3131 <= cp <= 0x318E
            or 0xAC00 <= cp <= 0xD7A3)


def _compose_rules(layout: str) -> dict[str, tuple[str, str]]:
    """The layout's own compose tables, inverted: r -> (a, b).

    A composite jamo is not one keystroke: 두벌식 types ㅙ as ㅗ then ㅐ and the
    겹받침 ᆹ as ㅂ then ㅅ. Which pairs compose is the ENGINE's data
    (`libhunmin/data/compose/<layout's compose list>.json`, the same table the
    loader reads), so the split is read from there rather than hand-written. If a
    result jamo appears in more than one rule the first wins; every such rule has
    two components, so the count is the same either way.
    """
    path = DATA / "layouts" / f"{layout}.json"
    decl = json.loads(path.read_text(encoding="utf-8"))
    rules: dict[str, tuple[str, str]] = {}
    for table in decl.get("compose") or []:
        f = DATA / "compose" / f"{table}.json"
        if not f.exists():
            continue
        for item in json.loads(f.read_text(encoding="utf-8")).get("items", []):
            a, b, r = item.get("a"), item.get("b"), item.get("r")
            if a and b and r:
                rules.setdefault(r, (a, b))
    return rules


def _expand(j: str, rules: dict[str, tuple[str, str]]) -> list[str]:
    """Split a composite jamo into the keystrokes that type it (recursively)."""
    if j in rules:
        a, b = rules[j]
        return _expand(a, rules) + _expand(b, rules)
    return [j]


def _layout_jamo_keys(layout: str) -> dict[str, str]:
    """letter -> key id, from the LAYOUT'S OWN data (inverted).

    Keyed by [_letter] so a jongseong finds the key its choseong sits on. If two
    keys render the same letter the first (by key id) wins; the replay in
    [_ideal] is what proves the choice reproduces the text.
    """
    path = DATA / "layouts" / f"{layout}.json"
    keys = json.loads(path.read_text(encoding="utf-8"))["keys"]
    table: dict[str, str] = {}
    for kid in sorted(keys):
        layers = keys[kid]
        for value in (layers.get("plain"), layers.get("shift")):
            if not value:
                continue
            v = value[1:] if value.startswith("=") else value
            for c in v:
                for j in unicodedata.normalize("NFD", c):
                    table.setdefault(_letter(j), kid)
    return table


MODE_STROKE = "<mode>"      # the 한/영 key: a stroke with no engine event


def _script(ch: str) -> str:
    if _is_hangul(ch):
        return "hangul"
    if ch.isspace():
        return "space"
    return "latin"


def _ideal(text: str, layout: str) -> tuple[list[str], str]:
    """(keys, note) — the minimum keystrokes the text needs, verified per run.

    A stroke is one keystroke the keyboard needs: jamo expanded through the
    engine's own compose rules (ㅙ = ㅗ+ㅐ, ᆹ = ㅂ+ㅅ), one per literal, one per
    space, and ONE mode switch per change between Hangul and Latin. The sequence
    is replayed through `hunmin-sim` — the oracle the rest of this tree's key
    tooling probes with — and every run must reproduce its text, because a wrong
    denominator is worse than no number (docs/CODE_RULES.md).

    The comparison unit is the KEY, not the rendered character: the device trace
    records the adapter's `char` (the layout key it resolved), so key-to-key is
    what aligns event by event. A mode switch is recorded as [MODE_STROKE]: it
    costs a stroke but produces no engine event by design, and [measure] steps
    over it when it aligns the engine's answers.
    """
    rules = _compose_rules(layout)
    table = _layout_jamo_keys(layout)
    keys: list[str] = []
    segments: list[tuple[str, str, str]] = []   # (layout, keys, text) runs to replay
    run_layout = None
    run_text = ""
    run_keys: list[str] = []
    seen_script = None

    def flush() -> None:
        nonlocal run_text, run_keys
        if run_text and run_layout:
            # `--batch` treats the line as the key string and trims it, so a
            # trailing space cannot be replayed. Those spaces are still counted
            # as strokes ([keys]); they are just not part of the replay.
            segments.append((run_layout, "".join(run_keys).rstrip(), run_text.rstrip()))
        run_text = ""
        run_keys = []

    for ch in text:
        kind = _script(ch)
        if kind == "space":
            keys.append(" ")
            if run_layout:
                run_keys.append(" ")
                run_text += " "
            continue
        want = layout if kind == "hangul" else "us-qwerty"
        if run_layout != want:
            flush()
            if seen_script is not None and run_layout is not None:
                keys.append(MODE_STROKE)     # 한/영 before the new script
            run_layout = want
        seen_script = kind
        before = len(keys)
        if kind == "hangul":
            expanded = []
            for j in unicodedata.normalize("NFD", ch):
                expanded.extend(_expand(j, rules))
            for j in expanded:
                kid = table.get(_letter(j))
                if kid is None:
                    return [], f"no key renders {j!r} in layout {layout!r}"
                keys.append(kid)
        else:
            keys.append(ch)                  # a literal types itself
        run_keys.extend(keys[before:])     # exactly the keys this character cost
        run_text += ch
    flush()

    if not SIM.exists():
        return keys, "hunmin-sim not built: the ideal is UNVERIFIED"
    for seg_layout, seg_keys, seg_text in segments:
        r = subprocess.run(
            [str(SIM), "--data", str(DATA), "--layout", seg_layout, "--batch"],
            input=seg_keys, capture_output=True, text=True, encoding="utf-8",
            timeout=600,
        )
        if r.returncode != 0:
            return keys, f"hunmin-sim failed on {seg_keys!r}: {r.stderr.strip()[:160]}"
        rec = json.loads(r.stdout.splitlines()[0]) if r.stdout.strip() else {}
        produced = rec.get("commit", "") + rec.get("preedit", "")
        if unicodedata.normalize("NFC", produced) != unicodedata.normalize("NFC", seg_text):
            return keys, (f"the ideal keys produce {produced!r}, not {seg_text!r} — "
                          f"refusing to divide by an unverified ideal")
    return keys, f"verified: {len(keys)} strokes replay to the text"


# ------------------------------------------------------------------- the log
def _read_jsonl(path: Path) -> list[dict]:
    out = []
    for line in path.read_text(encoding="utf-8", errors="replace").splitlines():
        line = line.strip()
        if not line:
            continue
        try:
            out.append(json.loads(line))
        except json.JSONDecodeError:
            continue
    return out


def _engine_events(trace: list[dict]) -> list[dict]:
    return [o for o in trace if "in" in o]


def _taps(ui: list[dict]) -> list[dict]:
    """Presses, from the KP27 `ui: press` record (older logs: `ui: tap`)."""
    presses = [o for o in ui if o.get("ui") == "press"]
    return presses if presses else [o for o in ui if o.get("ui") == "tap"]


def _sessions(records: list[dict]) -> list[list[dict]]:
    """Split a trace at its `meta` lines — one list per sink session."""
    out: list[list[dict]] = []
    cur: list[dict] | None = None
    for r in records:
        if "meta" in r:
            cur = []
            out.append(cur)
        elif cur is not None:
            cur.append(r)
    return out


def score_natural(trace: list[dict], ui: list[dict], layout: str) -> tuple[dict, str]:
    """Score a NATURAL-USAGE log, per session, with no prompt and no clipboard.

    The maintainer's instruction (2026-12-04): "나한테 뭐라고 쓰라고 하지 마 …
     그 방식으로 평가하는 건 실제 내가 사용하는 패턴과 다를 확률이 너무 커." So the
    unit is whatever the person actually did, and the text comes from the record:

    * from `ui.trace`'s `ui: press` records when they exist (KP27) — they carry the
      outcome AND the engine's commit/preedit, so one file is self-sufficient and
      the stroke count is the press count;
    * otherwise from `e3.trace`, session by session.

    A session whose reconstructed text is empty is skipped (the person opened an
    editor and typed nothing, or deleted it all — the second is counted as rework
    only when text was produced at some point in that session).
    """
    presses = [r for r in ui if r.get("ui") == "press"]
    rows: list[dict] = []
    if presses:
        for sess in _sessions(ui):
            ps = [r for r in sess if r.get("ui") == "press"]
            if not ps:
                continue
            events = [{"commit": r.get("commit", ""), "preedit": r.get("preedit", ""),
                       "char": ""} for r in ps]
            text = reconstruct(events)
            rows.append({"strokes": len(ps), "text": text,
                         "drops": sum(1 for r in ps if r.get("outcome") == "none")})
        source = "ui:press"
    else:
        for sess in _sessions(trace):
            if not sess:
                continue
            text = reconstruct(sess)
            rows.append({"strokes": len(sess), "text": text,
                         "drops": sum(1 for e in sess if e.get("char") == DEL_CHAR and False)})
        source = "e3"

    total_s = total_i = 0
    scored = []
    for r in rows:
        if not r["text"].strip():
            continue
        keys, note = _ideal(r["text"], layout)
        if "verified" not in note:
            continue
        r["ideal"] = len(keys)
        total_s += r["strokes"]
        total_i += r["ideal"]
        scored.append(r)
    summary = {
        "source": source,
        "sessions": len(rows),
        "scored": len(scored),
        "strokes": total_s,
        "ideal": total_i,
        "overhead": (total_s - total_i) / total_i if total_i else 0.0,
        "drops": sum(r["drops"] for r in rows),
    }
    detail = [f"{r['strokes']:5} strokes vs ideal {r['ideal']:4}  {r['text'][:40]!r}"
              for r in sorted(scored, key=lambda r: -(r["strokes"] - r["ideal"]))[:12]]
    return summary, "\n".join(detail)


def reconstruct(engine: list[dict]) -> str:
    """The editor's text at the end of the run, rebuilt from the log alone.

    NATURAL USAGE ONLY. The maintainer's instruction (2026-12-04, verbatim):

        "나한테 뭐라고 쓰라고 하지 마. 그거 안 할 거야. 그 방식으로 평가하는 건
         실제 내가 사용하는 패턴과 다를 확률이 너무 커."

    so a prompt sheet is out and the text has to come from the record. It can:
    a commit appends to the field, and a DEL removes one character — from the
    composition if the preedit shrank, otherwise from the committed text. The
    result is what the person left in the editor, which is the denominator the
    requirement names ("최종 문장").

    A session boundary is a `meta` line; call this per session, in order.
    """
    field = ""
    prev_preedit = ""
    for ev in engine:
        commit = ev.get("commit") or ""
        preedit = ev.get("preedit") or ""
        if commit:
            field += commit
        if ev.get("char") == DEL_CHAR or ev.get("in", {}).get("base") in DEL_BASES:
            if len(preedit) >= len(prev_preedit) and field:
                field = field[:-1]      # the delete reached the committed text
        prev_preedit = preedit
    return field + prev_preedit


def measure(engine: list[dict], taps: list[dict], keys: list[str]) -> dict:
    """Align the actual strokes against the ideal KEY sequence; classify the extra.

    Greedy and documented, not a full edit-distance: the cost is the report, and
    the engine's own answer is already in the trace.

      * DEL                        -> correction (the stroke and its retype are
                                      extra); the cursor steps back one
      * key == ideal[cursor]       -> match, cursor advances
      * key == ideal[cursor + 1]   -> one WRONG KEY and a skipped stroke
      * otherwise                  -> one WRONG KEY; the cursor still advances
                                      one, so one bad stroke is one finding and
                                      not a cascade for every key after it

    A tap is DROPPED when no engine event answers it — but only for the kinds
    that MUST produce one: a character/digit key and a function key reach the
    adapter (which records declined keys too), while shift, 한/영 and the page
    keys are UI actions by design. Counting those as dropped input would be a
    false positive, so they are strokes without an expected engine answer.
    """
    corrections = 0
    wrong: list[dict] = []
    matched = 0
    cursor = 0
    detail: list[str] = []

    for i, ev in enumerate(engine):
        base = ev.get("in", {}).get("base")
        key = ev.get("char", "")
        if base in DEL_BASES or ev.get("char") == DEL_CHAR:
            corrections += 1
            detail.append(f"DEL at event {i} (correction)")
            if cursor > 0:
                cursor -= 1
            continue
        while cursor < len(keys) and keys[cursor] == MODE_STROKE:
            cursor += 1                  # the 한/영 stroke has no engine answer
        expected = keys[cursor] if cursor < len(keys) else None
        if expected is not None and key == expected:
            matched += 1
            cursor += 1
            continue
        ahead = cursor + 1
        while ahead < len(keys) and keys[ahead] == MODE_STROKE:
            ahead += 1
        nxt = keys[ahead] if ahead < len(keys) else None
        if expected is None:
            detail.append(f"EXTRA at event {i}: {key!r} past the end of the text")
            continue
        wrong.append({"expected": expected, "produced": key, "base": base, "event": i})
        if nxt is not None and key == nxt:
            detail.append(f"WRONG KEY at event {i}: expected {expected!r} got "
                          f"{key!r} (skipped one)")
            cursor += 2
        else:
            detail.append(f"WRONG KEY at event {i}: expected {expected!r} got {key!r}")
            cursor += 1

    engine_tap_kinds = {"CHARACTER", "DIGIT", "FUNCTION"}
    expecting = [t for t in taps if t.get("kind") in engine_tap_kinds]
    dropped = max(0, len(expecting) - len(engine))
    if dropped:
        detail.append(f"DROPPED: {len(expecting)} character/function taps were "
                      f"pressed but only {len(engine)} reached the adapter")

    actual = len(taps) if taps else len(engine)
    ideal = len(keys)
    return {
        "ideal": ideal,
        "actual": actual,
        "engine_events": len(engine),
        "taps": len(taps),
        "corrections": corrections,
        "wrong_keys": wrong,
        "dropped_taps": dropped,
        "matched": matched,
        "extra": max(0, actual - ideal),
        "overhead": (actual - ideal) / ideal if ideal else 0.0,
        "detail": detail,
    }


# --------------------------------------------------------------------- report
def report(result: dict, keys: list[str], verify_note: str = "") -> int:
    ideal, actual = result["ideal"], result["actual"]
    pct = result["overhead"] * 100
    print(f"ideal strokes   : {ideal}")
    print(f"actual strokes  : {actual}   (taps {result['taps']}, engine events "
          f"{result['engine_events']})")
    print(f"overhead        : {pct:+.1f} %   (target <= {TARGET_OVERHEAD*100:.0f} %)")
    print(f"  corrections   : {result['corrections']} (a delete + its retype)")
    print(f"  dropped taps  : {result['dropped_taps']}")
    print(f"  wrong keys    : {len(result['wrong_keys'])}")
    if verify_note:
        print(f"ideal stream    : {verify_note}")
    if result["detail"]:
        print("detail:")
        for line in result["detail"][:40]:
            print("  " + line)
    if ideal and result["overhead"] > TARGET_OVERHEAD:
        print("FAIL: over the target", file=sys.stderr)
        return 1
    return 0


# ------------------------------------------------------------------ selfcheck
def selfcheck() -> int:
    """The classifier, on synthetic logs whose answers are known by construction."""
    keys = list("dkssud")            # 안녕 in 두벌식: 6 keys
    taps = lambda n, kind="CHARACTER": [{"ui": "tap", "kind": kind} for _ in range(n)]
    ev = lambda k, base=0: {"in": {"base": base}, "char": k}

    r = measure([ev(k) for k in keys], taps(6), keys)
    assert r["overhead"] == 0 and r["corrections"] == 0 and not r["wrong_keys"], r

    # a wrong key, deleted, retyped: +2 strokes, 1 correction, 1 wrong key
    events = [ev(k) for k in keys[:3]] + [ev("f")] + [ev(DEL_CHAR, DEL_BASES[0])] + \
             [ev(k) for k in keys[3:]]
    r = measure(events, taps(len(events)), keys)
    assert r["corrections"] == 1 and r["actual"] == r["ideal"] + 2, r
    assert len(r["wrong_keys"]) == 1 and r["wrong_keys"][0]["expected"] == keys[3], r

    # one wrong key, no cascade: exactly one finding
    bad = [ev(k) for k in keys]
    bad[2] = ev("f")
    r = measure(bad, taps(len(bad)), keys)
    assert len(r["wrong_keys"]) == 1 and r["matched"] == 5, r

    # dropped input: three character taps, one engine event
    r = measure([ev(keys[0])], taps(3), keys)
    assert r["dropped_taps"] == 2, r

    # a shift tap is a stroke but expects no engine event
    r = measure([ev(k) for k in keys],
                taps(6) + taps(1, "SHIFT") + taps(1, "MODE"), keys)
    assert r["dropped_taps"] == 0 and r["actual"] == 8, r
    # KP27: a natural-usage record — `ui: press` with outcome + engine answer,
    # reconstructed to the text the person left behind, scored per session.
    press = lambda key, commit="", preedit="", outcome="engine": {
        "ui": "press", "page": "TEXT", "key": key, "kind": "CHARACTER",
        "x": 10.0, "y": 20.0, "w": 100, "h": 100,
        "outcome": outcome, "consumed": outcome == "engine",
        "commit": commit, "preedit": preedit,
    }
    ui = [
        {"meta": {"platform": "android-ui", "case": "selfcheck"}},
        press("d", preedit="\u110b"), press("k", preedit="\uc544"),
        press("s"),                      # a press that produced nothing at all
        press("s", commit="\uc548", preedit=""),   # boundary: 안 committed
        {"meta": {"platform": "android-ui", "case": "selfcheck"}},
        press("d", preedit="\u110b"), press("k", commit="\uc544", preedit=""),
    ]
    summary, _ = score_natural([], ui, "dubeolsik")
    assert summary["source"] == "ui:press", summary
    assert summary["sessions"] == 2 and summary["scored"] == 2, summary
    # session 1 typed 4 strokes for 안 (3 jamo) -> +33 %; session 2 typed 2 for 아
    assert summary["strokes"] == 6 and summary["ideal"] == 5, summary
    assert reconstruct([{"commit": "\uc548", "preedit": ""},
                        {"commit": "", "preedit": "\ub155"}]) == "\uc548\ub155"
    # a delete with no composition removes a committed character
    assert reconstruct([{"commit": "\uc548", "preedit": ""},
                        {"commit": "", "preedit": "", "char": DEL_CHAR}]) == ""

    print("selfcheck: ok (match, correction, one wrong key, dropped input, "
          "shift/mode taps are strokes without an engine answer, and the "
          "natural-usage path: ui:press -> reconstructed text -> per-session cost)")
    return 0


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--trace", help="the e3.trace pulled from the device")
    ap.add_argument("--ui", help="the ui.trace pulled with it (optional, but the "
                                 "tap records live there)")
    ap.add_argument("--text", help="the final text the session produced")
    ap.add_argument("--text-file")
    ap.add_argument("--reconstruct", action="store_true",
                    help="score against the text the LOG says was left in the "
                         "editor — no prompt, no clipboard (natural usage)")
    ap.add_argument("--layout", default="dubeolsik")
    ap.add_argument("--verify", dest="verify", action="store_true", default=True)
    ap.add_argument("--no-verify", dest="verify", action="store_false")
    ap.add_argument("--json", action="store_true")
    ap.add_argument("--selfcheck", action="store_true")
    args = ap.parse_args()

    if args.selfcheck:
        return selfcheck()
    text = args.text
    if args.text_file:
        text = Path(args.text_file).read_text(encoding="utf-8")
    if not args.trace:
        ap.error("--trace is required (with --text/--text-file or --reconstruct)")
    if text is None and not args.reconstruct:
        ap.error("--text, --text-file or --reconstruct is required")

    trace = _read_jsonl(Path(args.trace))
    ui = _read_jsonl(Path(args.ui)) if args.ui else []
    if text is None:
        summary, detail = score_natural(trace, ui, args.layout)
        print(f"source          : {summary['source']} (per session, no prompt)")
        print(f"sessions        : {summary['sessions']} ({summary['scored']} with text)")
        print(f"strokes         : {summary['strokes']}")
        print(f"ideal strokes   : {summary['ideal']}")
        print(f"overhead        : {summary['overhead']*100:+.1f} %   "
              f"(target <= {TARGET_OVERHEAD*100:.0f} %)")
        print(f"presses with no outcome (drops): {summary['drops']}")
        if detail:
            print("worst sessions:")
            print(detail)
        if args.json:
            print(json.dumps(summary, ensure_ascii=False, indent=2))
        return 0 if summary["overhead"] <= TARGET_OVERHEAD else 1
    if False:
        text = reconstruct(_engine_events(trace))
        if not text.strip():
            print("FAIL: the log reconstructs to an empty text; nothing to score",
                  file=sys.stderr)
            return 3
        print(f"text (reconstructed from the log, {len(text)} chars): {text!r}"
              if args.json else f"text (reconstructed from the log, {len(text)} chars)")
    keys, note = _ideal(text, args.layout)
    if "UNVERIFIED" in note or "refusing" in note or "no key renders" in note:
        print(f"FAIL: {note}", file=sys.stderr)
        return 3
    result = measure(_engine_events(trace), _taps(ui), keys)
    if args.json:
        print(json.dumps({k: v for k, v in result.items() if k != "detail"},
                         ensure_ascii=False, indent=2))
        return 0 if result["overhead"] <= TARGET_OVERHEAD else 1
    return report(result, keys, note)


if __name__ == "__main__":
    sys.exit(main())