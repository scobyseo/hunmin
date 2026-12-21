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
    dropped taps  a keycap press with NO engine event after it: the press
                  never reached the adapter (no input connection, a declined
                  dispatch, an unwired callback). This is the "특정 키 입력이
                  들어가지 않는" case, and it is only visible because KP25
                  added the press record. Since KP27 the press carries its own
                  `outcome`, so it is also readable from ui.trace alone.
    wrong keys    an engine event whose character is not the next one the text
                  needed — the "엉뚱한 키가 눌린" case; the expected and the
                  produced character are both printed, with the key id that was
                  hit.

NATURAL USAGE, NO PROMPT. `--reconstruct` takes the final text from the log
instead of from the person: a `ui: press` commit appends, a delete removes one
character, and the session boundaries are the `meta` lines. The maintainer's
instruction (2026-12-04, verbatim): "나한테 뭐라고 쓰라고 하지 마. 그거 안 할
거야. 그 방식으로 평가하는 건 실제 내가 사용하는 패턴과 다를 확률이 너무 커."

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
  tools/input-cost.py --trace e3.trace --ui ui.trace --reconstruct
  tools/input-cost.py --trace e3.trace --ui ui.trace --reconstruct --per-surface
  tools/input-cost.py --trace e3.trace --text-file final.txt --json
  tools/input-cost.py --selfcheck

A capture that mixes the soft keypad and the hardware keyboard has two
surfaces with different layouts; `--per-surface` scores keypad presses with
the soft layout (default dubeolsik) and the remaining engine events with
--layout, reported apart. The hardware table needs paired keypad presses and
the shared clock/session id; a clockless capture prints not-computable instead.
A single --layout run on such a capture is refused with a warning naming how
many sessions have ideal strokes > presses.

Exit 0 measured, 1 the ratio is over the target or the log disagrees with the
text, 2 bad input, 3 the ideal stream did not reproduce the text, the log has
no scorable session, or a mixed capture was handed to a single-layout run.
"""
from __future__ import annotations

import argparse
import importlib.util
import json
import subprocess
import sys
import unicodedata
from pathlib import Path
from typing import Any

ROOT = Path(__file__).resolve().parent.parent
DATA = ROOT / "libhunmin" / "data"
SIM = ROOT / "build" / "hunmin-sim"
# Windows builds name the binary with the platform suffix; `Path.exists()` on
# "hunmin-sim" is false here, which read as "hunmin-sim not built" and made the
# ideal UNVERIFIED on a host that had built it (measured 2026-12-06).
if not SIM.exists() and (ROOT / "build" / "hunmin-sim.exe").exists():
    SIM = ROOT / "build" / "hunmin-sim.exe"

# How a correction enters the trace, MEASURED on the AVD 2026-12-01: the
# adapter resolves the backspace to `char: "\x08"` and records `base: 8` (the
# KEYCODE_DEL value 67 never appears in the trace's `base` — the touch path
# resolves it through the key table first). Both spellings are accepted so a
# change of mapping cannot silently turn every correction into an "extra key".
DEL_BASES = (8, 67)
DEL_CHAR = "\x08"
# KP27: the on-screen delete is a press record, and its key id is the keypad's
# own name for the key. No engine event carries the keycode there — the press
# line has `key`/`kind` and the engine's preedit before and after.
DEL_KEY = "backspace"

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


def _find_key_table(layout: str):
    path = DATA / "layouts" / f"{layout}.json"
    return json.loads(path.read_text(encoding="utf-8"))["keys"]


def _layout_jamo_keys(layout: str) -> dict[str, str]:
    """letter -> key id, from the LAYOUT'S OWN data (inverted).

    Keyed by [_letter] so a jongseong finds the key its choseong sits on. If two
    keys render the same letter the first (by key id) wins; the replay in
    [_ideal] is what proves the choice reproduces the text.

    Only flat (string-valued) layouts go through this inversion; a case-tree
    layout is handled by [_case_tree_layout] and [_case_tree_jamo_table].
    """
    keys = _find_key_table(layout)
    table: dict[str, str] = {}
    for kid in sorted(keys):
        layers = keys[kid]
        for layer in ("plain", "shift"):
            value = layers.get(layer)
            if not value or not isinstance(value, str):
                continue
            v = value[1:] if value.startswith("=") else value
            # A shift-layer letter is the shifted physical key token, not the
            # plain key id: dubeolsik's ㄸ/ㄲ/ㅃ/ㅆ/ㅉ live on Shift of the base
            # key, and appending the plain id typed the base jamo instead.
            if layer == "shift":
                key_tok = (kid.upper() if len(kid) == 1 and kid.isalpha()
                           else "\\s" + kid)
            else:
                key_tok = kid
            for c in v:
                for j in unicodedata.normalize("NFD", c):
                    table.setdefault(_letter(j), key_tok)
    return table


def _direct_jamo_keys(j: str, table: dict[str, str],
                      rules: dict[str, tuple[str, str]]) -> list[str]:
    """Keys for one jamo: a key that renders it directly wins over compose.

    A direct key is one stroke; only a jamo the layout does not name directly
    is expanded through the layout's compose rules (ㅘ -> ㅗ+ㅏ, 겹받침 -> two
    jong keys). Splitting ㄸ through its compose rule was measured as a wrong
    ideal for dubeolsik even though the layout has Shift+e for ㄸ.
    """
    kid = table.get(_letter(j))
    if kid is not None:
        return [kid]
    if j in rules:
        a, b = rules[j]
        return (_direct_jamo_keys(a, table, rules)
                + _direct_jamo_keys(b, table, rules))
    return []


_KT: Any = None
_CASE_TREE_TABLES: dict[str, tuple[dict, set[str]]] = {}


def _load_keytable_tool() -> Any:
    """Load tools/jamo-keytable.py, the per-slot probe table for 세벌식."""
    global _KT
    if _KT is None:
        spec = importlib.util.spec_from_file_location(
            "jamo_keytable", ROOT / "tools" / "jamo-keytable.py")
        if spec is None or spec.loader is None:
            raise RuntimeError("cannot load tools/jamo-keytable.py")
        mod: Any = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(mod)
        mod.set_sim(SIM)
        _KT = mod
    return _KT


def _case_tree_layout(layout: str) -> bool:
    """True when the layout's key values are case trees (dicts, not strings)."""
    for layers in _find_key_table(layout).values():
        if not isinstance(layers, dict):
            continue
        for value in (layers.get("plain"), layers.get("shift")):
            if isinstance(value, dict):
                return True
    return False


def _case_tree_jamo_table(layout: str, text: str) -> dict:
    """Per-slot jamo -> key table from tools/jamo-keytable.py.

    A case-tree layout's key values depend on slot state (cho/jung/jong sit on
    separate keys in 세벌식), so [_layout_jamo_keys] cannot invert them. The
    keys come from tools/jamo-keytable.py's engine probes, chained here (the
    tool's own `text_jamo_targets` limits the probe to the jamo this text uses);
    tools/sin3p2-ksgen.py is the deeper automaton search for cases a slot table
    cannot express, and the replay in [_ideal] is the oracle for the stream.
    """
    kt = _load_keytable_tool()
    need = kt.text_jamo_targets(text)
    cached = _CASE_TREE_TABLES.get(layout)
    if cached and need <= cached[1]:
        return cached[0]
    targets = need | (cached[1] if cached else set())
    table, _ = kt.build_table(layout, targets=targets)
    _CASE_TREE_TABLES[layout] = (table, targets)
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
    case_tree = _case_tree_layout(layout)
    if case_tree and not SIM.exists():
        return [], "hunmin-sim not built: the ideal is UNVERIFIED"
    rules: dict[str, tuple[str, str]] = ({} if case_tree
                                         else _compose_rules(layout))
    table = (_case_tree_jamo_table(layout, text) if case_tree
             else _layout_jamo_keys(layout))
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
            if case_tree:
                kt = _load_keytable_tool()
                if 0x3131 <= ord(ch) <= 0x318E:
                    key_str = kt.standalone_table(layout).get(ch)
                    if not key_str:
                        return [], f"no key renders {ch!r} in layout {layout!r}"
                else:
                    key_str = kt.type_text(ch, table)
                    if "?" in key_str:
                        return [], f"no key renders {ch!r} in layout {layout!r}"
                keys.extend(key_str)
            else:
                for j in unicodedata.normalize("NFD", ch):
                    jk = _direct_jamo_keys(j, table, rules)
                    if not jk:
                        return [], f"no key renders {j!r} in layout {layout!r}"
                    keys.extend(jk)
        else:
            keys.append(ch)                  # a literal types itself
        run_keys.extend(keys[before:])     # exactly the keys this character cost
        run_text += ch
    flush()

    if not SIM.exists():
        return keys, "hunmin-sim not built: the ideal is UNVERIFIED"
    for seg_layout, seg_keys, seg_text in segments:
        # hunmin-sim does not model space (the client inserts it, sim.c), so a
        # segment is verified word by word and the spaces are checked against
        # the split itself. Every non-space character must still replay to the
        # text, word for word -- not dropped and not guessed.
        key_words = seg_keys.split(" ")
        text_words = seg_text.split(" ")
        if len(key_words) != len(text_words):
            return keys, (f"the ideal keys and text disagree on spaces in "
                          f"layout {seg_layout!r} — refusing to divide by an "
                          f"unverified ideal")
        replay_idx = [i for i, w in enumerate(text_words) if w]
        if not replay_idx:
            continue
        inp = "\n".join(key_words[i] for i in replay_idx)
        r = subprocess.run(
            [str(SIM), "--data", str(DATA), "--layout", seg_layout, "--batch"],
            input=inp, capture_output=True, text=True, encoding="utf-8",
            timeout=600,
        )
        if r.returncode != 0:
            return keys, f"hunmin-sim failed on {seg_keys!r}: {r.stderr.strip()[:160]}"
        recs = [json.loads(line) for line in r.stdout.splitlines() if line.strip()]
        if len(recs) != len(replay_idx):
            return keys, (f"hunmin-sim returned {len(recs)} records for "
                          f"{len(replay_idx)} words — refusing to divide by an "
                          f"unverified ideal")
        for i, rec in zip(replay_idx, recs):
            produced = rec.get("commit", "") + rec.get("preedit", "")
            if unicodedata.normalize("NFC", produced) != unicodedata.normalize("NFC", text_words[i]):
                return keys, (f"the ideal keys produce {produced!r}, not "
                              f"{text_words[i]!r} — refusing to divide by an "
                              f"unverified ideal")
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


def _meta(records: list[dict]) -> dict:
    """The first `meta` object, or {} — one accessor for both sinks."""
    for r in records:
        m = r.get("meta")
        if isinstance(m, dict):
            return m
    return {}


def _sessions(records: list[dict]) -> list[tuple[dict, list[dict]]]:
    """Split a trace at its `meta` lines -> [(meta, [records])].

    A resumed session writes a second meta line with `resumed: true`; it names
    the same session (`started`), so splitting there and summing per session is
    what makes a service restart one measurement instead of two.
    """
    out: list[tuple[dict, list[dict]]] = []
    cur: list[dict] | None = None
    meta: dict = {}
    for r in records:
        m = r.get("meta")
        if isinstance(m, dict):
            meta = m
            cur = []
            out.append((meta, cur))
        elif cur is not None:
            cur.append(r)
    return out


def reconstruct(engine: list[dict]) -> str:
    """The editor's text at the end of the run, rebuilt from the log alone.

    NATURAL USAGE ONLY. The maintainer's instruction (2026-12-04, verbatim):

        "나한테 뭐라고 쓰라고 하지 마. 그거 안 할 거야. 그 방식으로 평가하는 건
         실제 내가 사용하는 패턴과 다를 확률이 너무 커."

    so a prompt sheet is out and the text has to come from the record. It can:
    a commit appends to the field, and a DEL removes one character — from the
    composition if one is on screen, otherwise from the committed text. The
    result is what the person left in the editor, which is the denominator the
    requirement names ("최종 문장").

    A session boundary is a `meta` line; call this per session, in order. Both
    record shapes are accepted: an engine event names the delete by `in.base`
    (or a raw `char`), a KP27 press record by `key` (the keypad's own id).

    A delete removes a character from the COMPOSITION when one is on screen,
    and from the committed text only when there is none — which is what the
    editor does with the cursor at the end of the composing region. That is
    why the test is "preedit empty before and after" and not a length compare:
    the preedit is an NFC snapshot, so 녕 → 녀 is 1 → 1 characters (measured;
    a length rule would delete a committed character that the editor kept).

    KNOWN GAP, stated rather than smoothed over: a key forwarded to the app
    (`outcome: forwarded`) is not rebuilt from its key id — its text is the
    app's, not the engine's. On the on-screen surface that is Enter and the
    editor's own keys; a session that used them reconstructs short by those
    characters, and the report says the press count so the gap is visible.
    """
    field = ""
    prev_preedit = ""
    for ev in engine:
        commit = ev.get("commit") or ""
        preedit = ev.get("preedit") or ""
        if commit:
            field += commit
        is_del = (ev.get("char") == DEL_CHAR
                  or ev.get("in", {}).get("base") in DEL_BASES
                  or ev.get("key") == DEL_KEY)
        if is_del and not preedit and not prev_preedit and field:
            field = field[:-1]      # the delete reached the committed text
        prev_preedit = preedit
    return field + prev_preedit


def score_natural(trace: list[dict], ui: list[dict], layout: str,
                  require_verified: bool = True) -> tuple[dict, str]:
    """Score a NATURAL-USAGE log, per session, with no prompt and no clipboard.

    The unit is whatever the person actually did, and the text comes from the
    record:

    * from `ui.trace`'s `ui: press` records when they exist (KP27) — they carry
      the outcome AND the engine's commit/preedit, so one file is self-sufficient
      and the stroke count is the press count;
    * otherwise from `e3.trace`, session by session.

    A session whose reconstructed text is empty is skipped (the person opened an
    editor and typed nothing, or deleted it all — the second is counted as
    rework only when text was produced at some point in that session).
    """
    presses = [r for r in ui if r.get("ui") == "press"]
    rows: list[dict] = []
    if presses:
        for meta, sess in _sessions(ui):
            ps = [r for r in sess if r.get("ui") == "press"]
            if not ps:
                continue
            events = [{"commit": r.get("commit", ""),
                       "preedit": r.get("preedit", ""),
                       "key": r.get("key", ""), "char": ""} for r in ps]
            rows.append({"session": meta.get("started"),
                         "strokes": len(ps), "text": reconstruct(events),
                         "drops": sum(1 for r in ps if r.get("outcome") == "none")})
        source = "ui:press"
    else:
        for meta, sess in _sessions(trace):
            if not sess:
                continue
            rows.append({"session": meta.get("started"),
                         "strokes": len(sess), "text": reconstruct(sess),
                         # Not observable from the engine log alone: it has no
                         # press record and therefore no outcome to count.
                         "drops": 0})
        source = "e3"

    total_s = total_i = 0
    scored = []
    unverified = []
    for r in rows:
        if not r["text"].strip():
            continue
        keys, note = _ideal(r["text"], layout)
        if require_verified and not note.startswith("verified:"):
            unverified.append({"session": r["session"], "reason": note})
            continue
        r["ideal"] = len(keys)
        total_s += r["strokes"]
        total_i += r["ideal"]
        scored.append(r)
    # #463: ui: candidate events are NOT keycap strokes; count acceptances
    # separately so the accepted share is visible without changing strokes.
    cand_events = [r for r in ui if r.get("ui") == "candidate"]
    cand_counts = {
        "shown": sum(1 for r in cand_events if r.get("action") == "shown"),
        "accepted": sum(1 for r in cand_events if r.get("action") == "accepted"),
        "dismissed": sum(1 for r in cand_events if r.get("action") == "dismissed"),
    }
    summary = {
        "source": source,
        "sessions": len(rows),
        "scored": len(scored),
        "strokes": total_s,
        "ideal": total_i,
        "overhead": (total_s - total_i) / total_i if total_i else 0.0,
        "drops": sum(r["drops"] for r in rows),
        "session_ids": sorted({r["session"] for r in rows if r.get("session")}),
        "over_ideal": sum(1 for r in scored if r["ideal"] > r["strokes"]),
        "candidates": cand_counts,
    }
    if unverified:
        summary["unverified"] = len(unverified)
    detail = [f"{r['strokes']:5} strokes vs ideal {r['ideal']:4}  {r['text'][:40]!r}"
              for r in sorted(scored, key=lambda r: -(r["strokes"] - r["ideal"]))[:12]]
    for u in unverified:
        detail.append(f"UNVERIFIED session {u['session']}: {u['reason']}")
    return summary, "\n".join(detail)


# ------------------------------------------------------- mixed-surface score
# The soft keypad and the hardware keyboard are two surfaces with different
# layouts (KeypadModel.SOFT_HANGUL_LAYOUT is dubeolsik; the hardware layout is
# the session's --layout, sin3-p2 in the #367 capture). Their keystrokes and
# their UIs must not be pooled (docs/USABILITY-0.4-PLAN.md §6.1 item 6).
UI_TEXT_LABEL_KINDS = ("MODE", "SHIFT", "SYMBOLS_PAGE")


def _keypad_event(r: dict) -> dict:
    """A ui: press record as the reconstruct rule sees it.

    An outcome=ui press is a UI action, not a text commit, except for a symbol
    or shifted-alternate commit (kind SYMBOL/CHARACTER). The recorder stores
    the action label in `commit` for MODE/SHIFT/SYMBOLS_PAGE; treating that as
    typed text invented a Latin word no key produced.
    """
    commit = r.get("commit", "")
    if r.get("outcome") == "ui" and r.get("kind") in UI_TEXT_LABEL_KINDS:
        commit = ""
    return {"commit": commit, "preedit": r.get("preedit", ""),
            "key": r.get("key", ""), "char": ""}


def _keypad_delete(r: dict) -> bool:
    return str(r.get("key", "")).lower() in ("backspace", "delete")


def _engine_delete(r: dict) -> bool:
    return (r.get("char") == DEL_CHAR
            or r.get("in", {}).get("base") in DEL_BASES
            or r.get("key") == DEL_KEY)


def _pair_meta_sessions(trace: list[dict], ui: list[dict]):
    """Pair ui.trace and e3.trace meta segments.

    `started` pairs segments by session id where either sink carries it; bare
    segments pair by ordinal only when both sides have the same count, the
    same convention time-attribution uses. A side with no partner is kept
    alone rather than assigned to another session.
    """
    e_segs = _sessions(trace)
    u_segs = _sessions(ui)
    has_id = (any(m.get("started") for m, _ in e_segs)
              or any(m.get("started") for m, _ in u_segs))
    if has_id:
        def split(segs):
            by, bare = {}, []
            for seg in segs:
                st = seg[0].get("started")
                if st:
                    by.setdefault(st, []).append(seg)
                else:
                    bare.append(seg)
            return by, bare
        e_by, e_bare = split(e_segs)
        u_by, u_bare = split(u_segs)
        out = []
        for st in list(u_by) + [k for k in e_by if k not in u_by]:
            us, es = u_by.get(st, []), e_by.get(st, [])
            for i in range(max(len(us), len(es))):
                out.append((us[i] if i < len(us) else None,
                            es[i] if i < len(es) else None))
        if len(e_bare) == len(u_bare) and (e_bare or u_bare):
            out.extend(zip(u_bare, e_bare))
        else:
            out.extend((u, None) for u in u_bare)
            out.extend((None, e) for e in e_bare)
        return out
    if len(e_segs) == len(u_segs):
        return list(zip(u_segs, e_segs))
    return ([(u, None) for u in u_segs]
            + [(None, e) for e in e_segs])


def _numeric_t(r: dict):
    t = r.get("t")
    return float(t) if isinstance(t, (int, float)) and not isinstance(t, bool) else None


def _norm_pair_key(k) -> str:
    s = str(k)
    low = s.lower()
    if low in ("backspace", "delete"):
        return "\b"
    if low == "space":
        return " "
    if low == "enter":
        return "\n"
    return low if len(s) == 1 and s.isalpha() else s


def _engine_char(ev: dict):
    c = ev.get("char")
    if isinstance(c, str):
        return c
    base = ev.get("in", {}).get("base")
    if isinstance(base, int) and 0 <= base < 0x110000:
        try:
            return chr(base)
        except ValueError:
            return None
    return None


def _match_keypad_engine(presses: list[dict], engine_events: list[dict],
                         tolerance_ms: float = 200.0) -> set[int]:
    """Indices of engine events that are the engine answer of a keypad press.

    Pairing needs a shared clock: both records carry `t`, the press outcome is
    engine, the time difference is within tolerance, and the key ids agree
    where both sides carry one. Without clocks no event is assumed to be
    keypad: an engine event with no pairable keypad press record is hardware.
    """
    if not presses or not engine_events:
        return set()
    matched: set[int] = set()
    used: set[int] = set()
    for ei, ev in enumerate(engine_events):
        te = _numeric_t(ev)
        if te is None:
            continue
        ec = _engine_char(ev)
        best = None
        for pi, p in enumerate(presses):
            if pi in used or p.get("outcome") not in (None, "engine"):
                continue
            tp = _numeric_t(p)
            if tp is None or abs(tp - te) > tolerance_ms:
                continue
            if ec is not None and _norm_pair_key(p.get("key", "")) != _norm_pair_key(ec):
                continue
            d = abs(tp - te)
            if best is None or d < best[0]:
                best = (d, pi)
        if best is not None:
            used.add(best[1])
            matched.add(ei)
    return matched


def _session_has_clock(u_seg, e_seg) -> bool:
    for seg in (u_seg, e_seg):
        if seg and seg[0].get("started"):
            return True
        if seg:
            if any(_numeric_t(r) is not None for r in seg[1]):
                return True
    return False


def _classify_capture(trace: list[dict], ui: list[dict]):
    """Split a capture's sessions into keypad / hardware / unassigned records.

    A ui.trace press record is a soft-keypad press (dubeolsik by default).
    An engine event with a keypad press record (paired by the shared clock)
    belongs to that press and is not counted again. The remaining engine
    events are hardware-key events (the session's hardware layout). A session
    with no keypad press records and no clock to pair is unassigned, not
    guessed into either surface.
    """
    sessions = []
    for u_seg, e_seg in _pair_meta_sessions(trace, ui):
        u_records = u_seg[1] if u_seg else []
        e_records = e_seg[1] if e_seg else []
        presses = [r for r in u_records if r.get("ui") == "press"]
        if not presses:
            presses = [r for r in u_records if r.get("ui") == "tap"]
        engine_events = [r for r in e_records if "in" in r]
        matched = _match_keypad_engine(presses, engine_events)
        hardware_events = [ev for i, ev in enumerate(engine_events)
                           if i not in matched]
        gestures = [r for r in u_records if r.get("ui") == "gesture"
                    and r.get("action") == "SHIFTED_KEY"]
        clock = _session_has_clock(u_seg, e_seg)
        nonempty = bool(u_records or e_records)
        unassigned = nonempty and not presses and not clock
        sessions.append({
            "ui_meta": u_seg[0] if u_seg else {},
            "engine_meta": e_seg[0] if e_seg else {},
            "presses": presses,
            "gestures": gestures,
            "hardware": hardware_events,
            "matched_engine": len(matched),
            "paired_presses": len(matched),
            "clock": clock,
            "unassigned": unassigned,
        })
    keypad_sessions = [s for s in sessions if s["presses"]]
    hardware_sessions = [s for s in sessions
                         if s["hardware"] and not s["unassigned"]]
    mixed = bool(keypad_sessions and hardware_sessions)
    return sessions, mixed


def _score_surface_rows(rows: list[dict], layout: str,
                        require_verified: bool = True) -> dict:
    total_s = total_d = total_i = 0
    scored = []
    unverified = 0
    for r in rows:
        if not r["text"].strip():
            continue
        keys, note = _ideal(r["text"], layout)
        if require_verified and not note.startswith("verified:"):
            unverified += 1
            continue
        r = dict(r)
        r["ideal"] = len(keys)
        total_s += r["strokes"]
        total_d += r["deletes"]
        total_i += r["ideal"]
        scored.append(r)
    out = {
        "layout": layout,
        "sessions": len(rows),
        "scored": len(scored),
        "presses": total_s,
        "deletes": total_d,
        "ideal_strokes": total_i,
        "overhead": (total_s - total_i) / total_i if total_i else 0.0,
    }
    if unverified:
        out["unverified"] = unverified
    return out


HARDWARE_NOT_COMPUTABLE = (
    "hardware surface: not computable in this capture (no paired presses; "
    "a capture with the shared clock and session id is needed)"
)
KEYPAD_SCOPE = (
    "presses exclude nothing; ideal is from the text reconstructed from the "
    "press records"
)


def surface_report_lines(summary: dict) -> list[str]:
    """The per-surface tables as text lines (numbers only, no typed text)."""
    lines = [
        f"source          : per-surface (keypad {summary['keypad']['layout']}; "
        f"hardware {summary.get('hardware_layout', '?')})",
        f"paired keypad presses: {summary['paired_presses']}",
    ]
    k = summary["keypad"]
    lines += [
        f"keypad ({k['layout']}):",
        f"  note          : {KEYPAD_SCOPE}",
        f"  sessions      : {k['sessions']} ({k['scored']} scored)",
        f"  presses       : {k['presses']}",
        f"  deletes       : {k['deletes']}",
        f"  ideal strokes : {k['ideal_strokes']}",
        f"  overhead      : {k['overhead']*100:+.1f} %   "
        f"(target <= {TARGET_OVERHEAD*100:.0f} %)",
    ]
    if k.get("unverified"):
        lines.append(f"  unverified    : {k['unverified']} session(s)")
    if summary.get("hardware") is None:
        lines += [
            HARDWARE_NOT_COMPUTABLE,
            f"  unpaired engine events: {summary['unpaired_engine_events']}",
        ]
    else:
        h = summary["hardware"]
        lines += [
            f"hardware ({h['layout']}):",
            f"  sessions      : {h['sessions']} ({h['scored']} scored)",
            f"  presses       : {h['presses']}",
            f"  deletes       : {h['deletes']}",
            f"  ideal strokes : {h['ideal_strokes']}",
            f"  overhead      : {h['overhead']*100:+.1f} %   "
            f"(target <= {TARGET_OVERHEAD*100:.0f} %)",
        ]
        if h.get("unverified"):
            lines.append(f"  unverified    : {h['unverified']} session(s)")
    lines.append(
        f"unassigned      : {summary['unassigned']} session(s) "
        f"({summary['unassigned_with_engine_events']} with engine events; "
        f"{summary['unassigned_reason']})")
    return lines


def score_surfaces(trace: list[dict], ui: list[dict], hardware_layout: str,
                   keypad_layout: str = "dubeolsik",
                   require_verified: bool = True) -> dict:
    """Per-surface score for a mixed Android capture; never pools the surfaces.

    keypad: ui.trace press records (plus typing gestures with SHIFTED_KEY that
            reached the soft engine without a press record) against keypad_layout
            (default dubeolsik, the fixed soft Hangul layout).
    hardware: remaining engine events against hardware_layout (--layout) only
              when the shared clock paired at least one keypad press to an
              engine event; otherwise the hardware table is omitted and the
              unpaired engine-event count is reported.
    unassigned: sessions with no keypad press records and no clock to pair.
    """
    sessions, mixed = _classify_capture(trace, ui)
    paired_presses = sum(s["paired_presses"] for s in sessions)
    unpaired_engine_events = sum(len(s["hardware"]) for s in sessions)
    clocked = any(s["clock"] for s in sessions)
    key_rows, hw_rows = [], []
    for s in sessions:
        if s["presses"]:
            strokes = len(s["presses"]) + len(s["gestures"])
            deletes = sum(1 for r in s["presses"] if _keypad_delete(r))
            text = reconstruct([_keypad_event(r) for r in s["presses"]])
            key_rows.append({"strokes": strokes, "deletes": deletes,
                             "text": text})
        if s["hardware"] and not s["unassigned"]:
            deletes = sum(1 for r in s["hardware"] if _engine_delete(r))
            text = reconstruct(s["hardware"])
            hw_rows.append({"strokes": len(s["hardware"]),
                            "deletes": deletes, "text": text})
    unassigned = [s for s in sessions if s["unassigned"]]
    keypad = _score_surface_rows(key_rows, keypad_layout, require_verified)
    keypad["press_scope"] = KEYPAD_SCOPE
    hardware_computable = bool(clocked and paired_presses > 0)
    summary = {
        "source": "per-surface",
        "mixed": mixed,
        "paired_presses": paired_presses,
        "unpaired_engine_events": unpaired_engine_events,
        "hardware_layout": hardware_layout,
        "hardware": (_score_surface_rows(hw_rows, hardware_layout, require_verified)
                     if hardware_computable else None),
        "hardware_computable": hardware_computable,
        "keypad": keypad,
        "unassigned": len(unassigned),
        "unassigned_with_engine_events": sum(
            1 for s in unassigned if s["hardware"]),
        "unassigned_engine_events": sum(len(s["hardware"]) for s in unassigned),
        "unassigned_reason": "sessions with no keypad press records and no clock to pair",
    }
    if not hardware_computable:
        summary["hardware_reason"] = HARDWARE_NOT_COMPUTABLE
    return summary


def mixed_capture_warning(over_ideal: int, scored: int, layout: str,
                          keypad_layout: str = "dubeolsik") -> str:
    """The warning a single --layout run prints on a mixed capture."""
    return (
        f"WARNING: this capture mixes surfaces (soft keypad + hardware). "
        f"A single --layout {layout} run scored both: {over_ideal} of "
        f"{scored} scored sessions have ideal strokes > presses (an impossible "
        f"denominator, wrong layout for one surface). Use --per-surface "
        f"(keypad {keypad_layout}, hardware {layout}) and do not read the "
        f"pooled number as the cost."
    )


def sink_pairing(trace: list[dict], ui: list[dict]) -> dict:
    """The two Android sinks of ONE session, as one reader sees them (KP27).

    `e3.trace` and `ui.trace` are written by the same session when the session
    id (`meta.started`) and the monotonic origin (`t`) are shared. This is the
    reader that asks whether that is true: same id, and per-record `t` on both,
    so an on-screen press and an engine answer can be put on one timeline.

    A missing `started` on the ui side is not a mismatch — it is a log written
    before KP27, and it says so.
    """
    em, um = _meta(trace), _meta(ui)
    e_started, u_started = em.get("started"), um.get("started")
    e_t = [r["t"] for r in _engine_events(trace) if isinstance(r.get("t"), int)]
    u_t = [r["t"] for r in _taps(ui) if isinstance(r.get("t"), int)]
    outcomes: dict[str, int] = {}
    for r in _taps(ui):
        o = r.get("outcome")
        if o:
            outcomes[o] = outcomes.get(o, 0) + 1
    return {
        "engine_started": e_started,
        "ui_started": u_started,
        "same_session": bool(e_started) and e_started == u_started,
        "ui_predates_kp27": bool(ui) and bool(e_started) and not u_started,
        "engine_events": len(_engine_events(trace)),
        "presses": len(_taps(ui)),
        "outcomes": outcomes,
        "engine_t": [min(e_t), max(e_t)] if e_t else None,
        "ui_t": [min(u_t), max(u_t)] if u_t else None,
    }


def report_pairing(p: dict) -> None:
    """Print the pairing lines; a MISMATCH is a finding, not a failure."""
    if p["same_session"]:
        print(f"session         : {p['ui_started']} (both sinks)")
    elif p["ui_predates_kp27"]:
        print("session         : unpaired — ui.trace predates KP27 (no `started`)")
    elif p["engine_started"] and p["ui_started"]:
        print(f"session         : MISMATCH  e3 {p['engine_started']!r} vs "
              f"ui {p['ui_started']!r} — the two files are not one session")
    elif p["engine_started"] and not p["presses"]:
        print(f"session         : {p['engine_started']} (e3 only — no ui.trace handed in)")
    print(f"presses         : {p['presses']}   engine events: {p['engine_events']}")
    if p["outcomes"]:
        keys = ("engine", "forwarded", "none", "ui")
        print("outcomes        : " + ", ".join(
            f"{k} {p['outcomes'].get(k, 0)}" for k in keys
            if p["outcomes"].get(k, 0) or k in p["outcomes"]))
    for label, span in (("e3.trace", p["engine_t"]), ("ui.trace", p["ui_t"])):
        if span:
            print(f"t {label:11}: {span[0]}..{span[1]} ms")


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
    press = lambda key, commit="", preedit="", outcome="engine", t=0: {
        "ui": "press", "page": "TEXT", "key": key, "kind": "CHARACTER",
        "x": 10.0, "y": 20.0, "w": 100, "h": 100, "t": t,
        "outcome": outcome, "consumed": outcome == "engine",
        "commit": commit, "preedit": preedit,
    }
    ui = [
        {"meta": {"platform": "android-ui", "case": "selfcheck", "started": "S"}},
        press("d", preedit="\u110b", t=10), press("k", preedit="\uc544", t=40),
        press("s", outcome="none", t=60),   # a press that produced nothing at all
        press("s", commit="\uc548", preedit="", t=90),   # boundary: 안 committed
        {"meta": {"platform": "android-ui", "case": "selfcheck", "started": "S"}},
        press("d", preedit="\u110b", t=120), press("k", commit="\uc544", preedit="", t=150),
    ]
    # #463: a candidate acceptance is counted separately and is NOT a stroke.
    ui.append({"t": 100, "ui": "candidate", "action": "shown", "rank": 0,
               "engine_index": 1, "kind": "completion", "shown_count": 1})
    ui.append({"t": 110, "ui": "candidate", "action": "accepted", "rank": 0,
               "engine_index": 1, "kind": "completion", "shown_count": 1})
    summary, _ = score_natural([], ui, "dubeolsik", require_verified=False)
    assert summary["source"] == "ui:press", summary
    assert summary["sessions"] == 2 and summary["scored"] == 2, summary
    assert summary["session_ids"] == ["S"], summary
    # session 1 typed 4 strokes for 안 (3 jamo) -> +33 %; session 2 typed 2 for 아
    assert summary["strokes"] == 6 and summary["ideal"] == 5, summary
    assert summary["drops"] == 1, summary
    assert summary["candidates"]["accepted"] == 1, summary
    assert reconstruct([{"commit": "\uc548", "preedit": ""},
                        {"commit": "", "preedit": "\ub155"}]) == "\uc548\ub155"
    # a delete with no composition removes a committed character — both shapes:
    # an engine event (`char`/`in.base`) and a KP27 press (`key`)
    assert reconstruct([{"commit": "\uc548", "preedit": ""},
                        {"commit": "", "preedit": "", "char": DEL_CHAR}]) == ""
    assert reconstruct([{"commit": "\uc548", "preedit": ""},
                        {"commit": "", "preedit": "", "key": DEL_KEY}]) == ""
    # a delete INSIDE the composition leaves the committed text alone
    assert reconstruct([{"commit": "\uc548", "preedit": "\ub155"},
                        {"commit": "", "preedit": "\ub140", "key": DEL_KEY}]) == "\uc548\ub140"
    # emptying the composition does not reach back into the committed text
    assert reconstruct([{"commit": "\uc548", "preedit": "\ub155"},
                        {"commit": "", "preedit": "", "key": DEL_KEY}]) == "\uc548"

    # KP27's pairing: one session id and one monotonic origin on both sinks.
    trace = [{"meta": {"platform": "android", "started": "S"}},
             {"in": {"base": 100}, "commit": "", "preedit": "\u110b", "t": 12}]
    p = sink_pairing(trace, ui)
    assert p["same_session"] and p["presses"] == 6 and p["engine_events"] == 1, p
    assert p["ui_t"] == [10, 150] and p["engine_t"] == [12, 12], p
    assert p["outcomes"] == {"engine": 5, "none": 1}, p
    # a different session id is reported as a mismatch, not smoothed over
    other = [{"meta": {"platform": "android-ui", "started": "T"}},
             press("d", preedit="\u110b", t=1)]
    assert not sink_pairing(trace, other)["same_session"]
    # a ui log from before KP27 has no `started`: unpaired, not mismatched
    old = [{"meta": {"platform": "android-ui", "case": "old"}},
           {"ui": "tap", "kind": "CHARACTER"}]
    p = sink_pairing(trace, old)
    assert p["ui_predates_kp27"] and not p["same_session"], p

    # The only TWO-FILE session the reader has (tests/input-cost/, shaped not
    # captured — its README names which lines are derived and which are
    # synthesised). E1 covers the recorder shapes and the assertions above use
    # in-memory dicts; nothing else reads an e3.trace AND a ui.trace and checks
    # that they are one session, so this is the test that would have caught the
    # reconstruct rule regressing on a real record shape.
    fixture = ROOT / "tests" / "input-cost"
    fe = _read_jsonl(fixture / "session.e3.trace")
    fu = _read_jsonl(fixture / "session.ui.trace")
    p = sink_pairing(fe, fu)
    assert p["same_session"], p
    assert (p["presses"], p["engine_events"]) == (9, 8), p
    assert p["outcomes"] == {"engine": 8, "none": 1}, p
    assert p["ui_t"] == [10, 270] and p["engine_t"] == [12, 272], p
    summary, _ = score_natural(fe, fu, "dubeolsik", require_verified=False)
    assert (summary["strokes"], summary["ideal"], summary["drops"]) == (9, 6, 1), summary
    assert reconstruct(fe[1:]) == "\uc548\ub155", reconstruct(fe[1:])

    # 세벌식 layouts whose key values are case trees: the per-slot table comes
    # from tools/jamo-keytable.py's engine probe; the stream is replay-verified
    # by hunmin-sim. Spaces are verified word by word because the client, not
    # the engine, inserts a space.
    for layout in ("sin3-p2", "sin3-p2-yet", "sin3-p2-basic"):
        ks, note = _ideal("\uc548\ub155", layout)
        assert note.startswith("verified:") and len(ks) == 6, (layout, note)
    ks, note = _ideal("\uc65c \uc549\uc544", "sin3-p2")
    assert note.startswith("verified:") and len(ks) == 10, note
    for ch in ("\u314f", "\u3134"):
        ks, note = _ideal(ch, "sin3-p2")
        assert note.startswith("verified:") and len(ks) == 1, (ch, note)
    # a case the slot table cannot type is reported unverified, not scored
    _, note = _ideal("\u3133", "sin3-p2")
    assert not note.startswith("verified:"), note
    unver_ui = [
        {"meta": {"platform": "android-ui", "case": "selfcheck-s3", "started": "U"}},
        press("x", commit="\u3133", preedit=""),
    ]
    s, _ = score_natural([], unver_ui, "sin3-p2")
    assert s["scored"] == 0 and s.get("unverified") == 1, s

    # KP27 natural-usage trace in the ui:press shape, sin3-p2, --reconstruct,
    # through the verified ideal (engine commit/preedit come from hunmin-sim).
    text = "\uc548\ub155"
    skeys, note = _ideal(text, "sin3-p2")
    assert note.startswith("verified:"), note
    prefixes = ["".join(skeys[:i]) for i in range(1, len(skeys) + 1)]
    r = subprocess.run(
        [str(SIM), "--data", str(DATA), "--layout", "sin3-p2", "--batch"],
        input="\n".join(prefixes), capture_output=True, text=True,
        encoding="utf-8", timeout=120,
    )
    assert r.returncode == 0, r.stderr
    recs = [json.loads(line) for line in r.stdout.splitlines() if line.strip()]
    assert len(recs) == len(skeys), recs
    ui_s3 = [{"meta": {"platform": "android-ui", "case": "selfcheck-sin3-p2",
                       "started": "S3"}}]
    prev = ""
    for i, (k, rec) in enumerate(zip(skeys, recs)):
        c = rec.get("commit", "")
        assert c.startswith(prev), (prev, c)
        ui_s3.append(press(k, commit=c[len(prev):], preedit=rec.get("preedit", ""),
                           t=10 + i * 10))
        prev = c
    s, _ = score_natural([], ui_s3, "sin3-p2")
    assert s["source"] == "ui:press" and s["scored"] == 1, s
    assert s["session_ids"] == ["S3"], s
    assert s["strokes"] == len(skeys) == s["ideal"] == 6, s
    assert s["overhead"] == 0.0 and s["drops"] == 0, s

    # clocked mixed capture: one soft keypad press (dubeolsik) paired to its
    # engine event, plus one unpaired hardware key (sin3-p2), in the SAME
    # session -> two separate tables.
    soft_press = press("d", preedit="\u3147", t=100)
    kp_ev = {"in": {"base": 100, "shift": 0, "mods": 0, "id": 1},
             "char": "d", "commit": "", "preedit": "\u3147",
             "consumed": True, "t": 101}
    hw_ev = {"in": {"base": 106, "shift": 0, "mods": 0, "id": 2},
             "char": "j", "commit": "", "preedit": "\u3147",
             "consumed": True, "t": 200}
    sm = score_surfaces(
        [{"meta": {"platform": "android", "layout": "sin3-p2", "started": "S4"}},
         kp_ev, hw_ev],
        [{"meta": {"platform": "android-ui", "surface": "touch+hardware",
                   "started": "S4"}}, soft_press],
        "sin3-p2")
    assert sm["mixed"] and sm["paired_presses"] == 1, sm
    assert sm["unpaired_engine_events"] == 1, sm
    k = sm["keypad"]
    assert (k["layout"], k["sessions"], k["scored"]) == ("dubeolsik", 1, 1), k
    assert (k["presses"], k["deletes"], k["ideal_strokes"]) == (1, 0, 1), k
    assert k["overhead"] == 0.0 and KEYPAD_SCOPE in k["press_scope"], k
    h = sm["hardware"]
    assert h is not None, sm
    assert (h["layout"], h["sessions"], h["scored"]) == ("sin3-p2", 1, 1), h
    assert (h["presses"], h["deletes"], h["ideal_strokes"]) == (1, 0, 1), h
    assert h["overhead"] == 0.0, h
    assert sm["unassigned"] == 0, sm
    lines = "\n".join(surface_report_lines(sm))
    assert KEYPAD_SCOPE in lines and "hardware (sin3-p2):" in lines, lines

    # CLOCKLESS mixed capture: no press pairs to an engine event, so the
    # hardware table is NOT computable and must not be printed at all; the
    # keypad table stays (its presses are the press records).
    soft_press = press("d", preedit="\u3147")
    del soft_press["t"]
    hw_ev = {"in": {"base": 106, "shift": 0, "mods": 0, "id": 1},
             "char": "j", "commit": "", "preedit": "\u3147", "consumed": True}
    smc = score_surfaces(
        [{"meta": {"platform": "android", "layout": "sin3-p2"}}, hw_ev],
        [{"meta": {"platform": "android-ui", "surface": "touch+hardware"}},
         soft_press], "sin3-p2")
    assert smc["paired_presses"] == 0 and smc["hardware"] is None, smc
    assert smc["unpaired_engine_events"] == 1, smc
    ck = smc["keypad"]
    assert (ck["sessions"], ck["scored"], ck["presses"],
            ck["ideal_strokes"]) == (1, 1, 1, 1), ck
    clockless_lines = "\n".join(surface_report_lines(smc))
    assert HARDWARE_NOT_COMPUTABLE in clockless_lines, clockless_lines
    assert "hardware (" not in clockless_lines, clockless_lines
    assert clockless_lines.count("overhead") == 1, clockless_lines
    assert f"paired keypad presses: 0" in clockless_lines, clockless_lines
    assert "unpaired engine events: 1" in clockless_lines, clockless_lines
    assert KEYPAD_SCOPE in clockless_lines, clockless_lines
    # no press records and no clock to pair -> unassigned, not guessed hardware
    su = score_surfaces(
        [{"meta": {"platform": "android"}}, hw_ev], [], "sin3-p2")
    assert su["unassigned"] == 1 and su["hardware"] is None, su
    warn = mixed_capture_warning(33, 99, "sin3-p2")
    assert "33 of 99" in warn and "--per-surface" in warn, warn

    print("selfcheck: ok (match, correction, one wrong key, dropped input, "
          "shift/mode taps are strokes without an engine answer, the "
          "natural-usage path: ui:press -> reconstructed text -> per-session "
          "cost, the two sinks' shared session id and clock, the two-file "
          "session in tests/input-cost/, the 세벌식 paths: case-tree jamo "
          "tables for sin3-p2/sin3-p2-yet/sin3-p2-basic, standalone jamo, "
          "verified replay, a KP27 sin3-p2 ui:press reconstruct session, the "
          "mixed-capture per-surface score: one paired keypad press and one "
          "hardware key in the same session -> two separate tables, the "
          "clockless capture -> keypad table plus not-computable hardware "
          "line and no hardware overhead, unassigned without a press record "
          "and a clock, and the single-layout warning)")
    return 0


def main() -> int:
    global SIM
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
    ap.add_argument("--per-surface", action="store_true",
                    help="mixed Android capture: score keypad presses with the "
                         "soft Hangul layout and remaining engine events with "
                         "--layout, reported separately")
    ap.add_argument("--keypad-layout", default="dubeolsik",
                    help="soft Hangul layout for --per-surface (default dubeolsik)")
    ap.add_argument("--verify", dest="verify", action="store_true", default=True)
    ap.add_argument("--no-verify", dest="verify", action="store_false")
    ap.add_argument("--json", action="store_true")
    ap.add_argument("--selfcheck", action="store_true")
    ap.add_argument("--sim", help="path to hunmin-sim (default: build/hunmin-sim)")
    args = ap.parse_args()
    if args.sim:
        SIM = Path(args.sim)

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
    if args.per_surface and text is not None:
        ap.error("--per-surface is only for --reconstruct")
    if args.per_surface and not args.ui:
        ap.error("--per-surface needs --ui (the keypad press records)")
    if text is None:
        # natural usage: the text comes from the record, not from a prompt.
        if args.per_surface:
            summary = score_surfaces(trace, ui, args.layout, args.keypad_layout)
            summary["pairing"] = sink_pairing(trace, ui)
            if args.json:
                print(json.dumps(summary, ensure_ascii=False, indent=2))
            else:
                report_pairing(summary["pairing"])
                print("\n".join(surface_report_lines(summary)))
            any_scored = (summary["keypad"]["scored"] > 0
                          or (summary["hardware"] is not None
                              and summary["hardware"]["scored"] > 0))
            if not any_scored:
                print("FAIL: no scorable session on either surface", file=sys.stderr)
                return 3
            over = bool(
                (summary["keypad"]["scored"]
                 and summary["keypad"]["overhead"] > TARGET_OVERHEAD)
                or (summary["hardware"] is not None
                    and summary["hardware"]["scored"]
                    and summary["hardware"]["overhead"] > TARGET_OVERHEAD))
            return 1 if over else 0
        summary, detail = score_natural(trace, ui, args.layout)
        summary["pairing"] = sink_pairing(trace, ui)
        _sessions_c, mixed = _classify_capture(trace, ui) if ui else ([], False)
        if mixed:
            warn = mixed_capture_warning(summary.get("over_ideal", 0),
                                         summary["scored"], args.layout,
                                         args.keypad_layout)
            print(warn, file=sys.stderr)
            if args.json:
                print(json.dumps({"mixed": True, "warning": warn,
                                  "layout": args.layout,
                                  "keypad_layout": args.keypad_layout,
                                  "scored": summary["scored"],
                                  "over_ideal": summary.get("over_ideal", 0)},
                                 ensure_ascii=False, indent=2))
            return 3
        if args.json:
            print(json.dumps(summary, ensure_ascii=False, indent=2))
        else:
            report_pairing(summary["pairing"])
            print(f"source          : {summary['source']} (per session, no prompt)")
            print(f"sessions        : {summary['sessions']} ({summary['scored']} with text)")
            if summary.get("unverified"):
                print(f"unverified      : {summary['unverified']} session(s) "
                      "(ideal did not replay; not scored)")
            print(f"strokes         : {summary['strokes']}")
            print(f"ideal strokes   : {summary['ideal']}")
            print(f"overhead        : {summary['overhead']*100:+.1f} %   "
                  f"(target <= {TARGET_OVERHEAD*100:.0f} %)")
            print(f"drops           : {summary['drops']} press(es) with no engine "
                  "answer (outcome none)")
            c = summary.get("candidates", {})
            print(f"candidates      : accepted {c.get('accepted', 0)} of "
                  f"{c.get('shown', 0)} shown, dismissed {c.get('dismissed', 0)} "
                  "(not keycap strokes)")
            if detail:
                print("worst sessions:")
                print(detail)
        if summary["scored"] == 0:
            print("FAIL: the log reconstructs to no scorable session — nothing to "
                  "divide by", file=sys.stderr)
            return 3
        return 0 if summary["overhead"] <= TARGET_OVERHEAD else 1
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