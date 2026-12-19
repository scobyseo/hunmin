#!/usr/bin/env python3
# SPDX-License-Identifier: LGPL-2.1-or-later
"""Analysis-only probe for #307: content-only signals over the failures and personal traces.

This tool changes no engine behaviour. It reads the built simulator (hunmin-sim)
and already-existing personal traces (paths are arguments, never hardcoded) and
reports aggregate counts only -- no typed word from a personal trace is printed
or written to the report. The four issue #307 failures and the two additional
observed cases (/quit, command-line opencode) are replayed through
`hunmin-sim --judge --trace`; candidate content-only signals are then evaluated
on those cases and on the natural trace token population.

Signals are deliberately simple, transparent measurements of what the shared
key stream exposes without platform context:

  dictionary_exact   the current Latin token is in the shipped en-US set
  compound_split     an unknown Latin token can be split into >=2 dictionary words
  code_punct         the text contains ASCII punctuation other than space
  digit              the text contains a digit
  leading_marker     the text starts with / - ~ . (path/flag/command marker)
  internal_upper     the text has an uppercase letter after position 0
  history_repeat     the same delivered token occurred earlier in the trace
  recent_window      one of the previous 3 delivered word tokens matches code_punct

For every Hangul token in a personal trace the SAME keys are also rendered on
the Latin layout (`hunmin-sim --batch --layout us-qwerty`) and replayed from
Latin mode (`--judge-batch --start-latin`). That is the false-positive surface:
a content signal intended to keep code/shell tokens Latin would also suppress
a legitimate Latin->Hangul switch on those words.

Usage:
  tools/domain-signal-probe.py --sim build-mingw/hunmin-sim.exe
  tools/domain-signal-probe.py --sim build-mingw/hunmin-sim.exe \
      --trace C:/path/to/trace.jsonl --out build-mingw/domain-signal-probe.json
  tools/domain-signal-probe.py --selfcheck
"""
import argparse
import collections
import hashlib
import json
import pathlib
import re
import subprocess
import unicodedata
import sys

try:
    from _common import ROOT as _ROOT
    ROOT = _ROOT
except ImportError:
    ROOT = pathlib.Path(__file__).resolve().parent.parent

DEFAULT_DATA = ROOT / "libhunmin" / "data"
DEFAULT_SIM = ROOT / "build" / "hunmin-sim"

PUNCT = set("!\"#$%&'()*+,-./:;<=>?@[\\]^_`{|}~")
BACKSPACE = 0x08
DELETE = 0x7F

# The issue's four failures plus the additional real-use cases reported
# 2026-12-19. Keys are hunmin-sim's escape alphabet (\\s<char> = Shift key,
# \\\\ = literal backslash). The note says what the person intended; it is not
# used by the measurement, only to read the result.
CASES = [
    dict(name="symbol-jamo-hangul", keys="lfuva;tsm/fs ",
         layout="sin3-p2", latin="us-qwerty", start_latin=True,
         wanted="hangul",
         note="자동변환 typed on sin3-p2 while Latin mode is active (#307)"),
    dict(name="compound-english", keys="opencode ",
         layout="sin3-p2", latin="us-qwerty", start_latin=True,
         wanted="latin",
         note="opencode not recognised as English (#307; also observed in a command line)"),
    dict(name="shell-token-switch", keys="pwd ",
         layout="sin3-p2", latin="us-qwerty", start_latin=True,
         wanted="latin",
         note="shell command pwd flips to Hangul (#307 class)"),
    dict(name="slash-update", keys="/update ",
         layout="sin3-p2", latin="us-qwerty", start_latin=True,
         wanted="latin",
         note="/update slash command swallowed by the consuming layer (#307)"),
    dict(name="slash-quit", keys="/quit ",
         layout="sin3-p2", latin="us-qwerty", start_latin=True,
         wanted="latin",
         note="/quit inside opencode consumed and switched to Hangul (additional real case)"),
]


def load_dictionary(data_dir):
    path = pathlib.Path(data_dir) / "modes" / "en-US.json"
    words = json.loads(path.read_text(encoding="utf-8"))
    return set(words)


def script_of(text):
    has_h = any("\uac00" <= c <= "\ud7a3" or "\u1100" <= c <= "\u11ff" for c in text)
    has_l = any(c.isascii() and c.isalpha() for c in text)
    if has_h and not has_l:
        return "hangul"
    if has_l and not has_h:
        return "latin"
    if has_h and has_l:
        return "mixed"
    return "other"


def has_code_punct(text):
    return any(c in PUNCT for c in text)


def has_digit(text):
    return any(c.isdigit() for c in text)


def starts_code_punct(text):
    return bool(text) and text[0] in PUNCT


def starts_slash(text):
    return bool(text) and text[0] == "/"


def leading_marker(text):
    return bool(text) and (text[0] in "/-~." or text.startswith("./") or text.startswith("../"))


def internal_upper(text):
    return any(c.isupper() for c in text[1:])


def compound_split(text, dictionary):
    """An unknown Latin token split into >=2 known words (open+code)."""
    s = text.lower()
    if not s or s in dictionary:
        return False
    parts = [p for p in re.split(r"[-_.]", s) if p]
    if len(parts) >= 2 and all(len(p) >= 2 and p in dictionary for p in parts):
        return True
    if not s.isalpha() or len(s) < 4:
        return False
    return any(len(s[:i]) >= 2 and len(s[i:]) >= 2 and
               s[:i] in dictionary and s[i:] in dictionary
               for i in range(2, len(s) - 1))


def keytok(base, shift):
    if base == 0x5C:
        return "\\s\\\\" if shift else "\\\\"
    if shift:
        return "\\s" + chr(base)
    return chr(base)


def read_trace(path):
    raw = pathlib.Path(path).read_bytes()
    sha = hashlib.sha256(raw).hexdigest()
    meta, events, flushes = None, [], 0
    for line in raw.decode("utf-8", errors="replace").splitlines():
        line = line.strip()
        if not line:
            continue
        try:
            rec = json.loads(line)
        except json.JSONDecodeError:
            continue
        if "meta" in rec:
            meta = rec["meta"]
        elif "in" in rec:
            events.append(rec)
        elif "flush" in rec:
            flushes += 1
    return meta, events, flushes, sha


def slots_of(events):
    """Word slots in the dialect's accepted-word unit.

    Traces with the `mode` field (Windows TSF) are segmented the way
    `measure_intent.py` does: Hangul words come from the in-flight preedit
    while Hangul mode is active, Latin words accumulate the forwarded/committed
    Latin characters, and a space/Enter/named key (or declined key) ends the
    slot. The legacy path remains for pre-mode captures (Android e3 trace).
    """
    if not any("mode" in e for e in events):
        return slots_of_legacy(events)
    slots, cur = [], None

    def new_slot():
        return {"h": "", "l": "", "keys": "", "has_delete": False,
                "mode": None, "events": 0}

    def finalize(c):
        if c is None:
            return
        h = c["h"]
        l = c["l"]
        delivered = h if h and not l else l if l and not h else (h + l if h or l else "")
        c["delivered"] = unicodedata.normalize("NFC", delivered)
        slots.append(c)

    for ev in events:
        inp = ev.get("in") or {}
        base = int(inp.get("base", 0))
        kid = inp.get("id", 0)
        consumed = bool(ev.get("consumed"))
        commit = ev.get("commit") or ""
        preedit = unicodedata.normalize("NFC", ev.get("preedit") or "")
        mode = ev.get("mode") or ""
        if cur is None:
            cur = new_slot()
            cur["mode"] = mode
        cur["events"] += 1
        kind = None
        if base in (32, 10, 13, 9, 27) or kid != 0:
            kind = "boundary"
        elif base in (BACKSPACE, DELETE):
            kind = "delete" if cur is not None else "noop"
        elif consumed and commit and not preedit:
            kind = "punct_boundary"
        elif mode == "latin" and not consumed and commit:
            if len(commit) == 1 and commit not in (" ", "\n", "\t"):
                kind = "latin_char"
            else:
                kind = "boundary"
        elif consumed and kid == 0 and 0x20 <= base < 0x7F:
            kind = "hangul_key"
        elif not consumed:
            kind = "boundary"
        else:
            kind = "unknown"
        if kind == "hangul_key":
            if 0x20 <= base <= 0x7E:
                cur["keys"] += keytok(base, int(inp.get("shift", 0)))
            cur["h"] = preedit
        elif kind == "latin_char":
            cur["l"] += commit
            if 0x20 <= base <= 0x7E:
                cur["keys"] += keytok(base, int(inp.get("shift", 0)))
        elif kind == "delete":
            cur["has_delete"] = True
            cur["keys"] += "\\b"
            if mode == "latin":
                cur["l"] = cur["l"][:-1]
            else:
                cur["h"] = preedit
        elif kind in ("boundary", "punct_boundary"):
            if cur is not None and (cur["keys"] or cur["h"] or cur["l"]):
                finalize(cur)
            cur = None
    if cur is not None and (cur["keys"] or cur["h"] or cur["l"]):
        finalize(cur)
    return slots


def slots_of_legacy(events):
    """Fallback for a capture without `mode` (Android e3 shape)."""
    slots, cur = [], None
    for ev in events:
        inp = ev.get("in") or {}
        base = int(inp.get("base", 0))
        kid = inp.get("id", 0)
        shift = int(inp.get("shift", 0))
        consumed = bool(ev.get("consumed"))
        is_del = (not consumed) and kid == 0 and base in (BACKSPACE, DELETE)
        is_lang = bool(ev.get("lang"))
        if cur is None:
            cur = {"client": "", "keys": "", "has_delete": False,
                   "mode": ev.get("mode"), "events": 0}
        cur["events"] += 1
        commit = ev.get("commit") or ""
        if commit:
            cur["client"] += commit
        if not consumed:
            if is_del:
                cur["client"] = cur["client"][:-1]
                cur["has_delete"] = True
            elif kid == 0 and 0x20 <= base < 0x7F and base != 0x20:
                cur["client"] += chr(base)
        if kid == 0 and 0x20 <= base <= 0x7E:
            cur["keys"] += keytok(base, shift)
        boundary = (not consumed) and not is_del and not is_lang and kid != 255
        if boundary:
            word = cur["client"]
            if kid == 0 and 0x20 <= base < 0x7F and word.endswith(chr(base)):
                word = word[:-1]
            cur["delivered"] = word
            slots.append(cur)
            cur = None
    if cur is not None:
        cur["delivered"] = cur["client"]
        slots.append(cur)
    return slots


def run_sim_batch(sim, data, layout, lines):
    if not lines:
        return []
    r = subprocess.run(
        [str(sim), "--data", str(data), "--layout", layout, "--batch"],
        input="\n".join(lines), capture_output=True, text=True,
        encoding="utf-8", errors="replace", timeout=180)
    if r.returncode != 0:
        raise RuntimeError("hunmin-sim --batch failed: %s" % r.stderr.strip()[:400])
    out = []
    for line in r.stdout.splitlines():
        if not line.strip():
            continue
        rec = json.loads(line)
        out.append((rec.get("commit") or "") + (rec.get("preedit") or ""))
    return out


def run_judge_batch(sim, data, layout, latin, lines):
    if not lines:
        return []
    r = subprocess.run(
        [str(sim), "--data", str(data), "--layout", layout, "--latin", latin,
         "--judge-batch", "--autoswitch", "1", "--start-latin"],
        input="\n".join(lines), capture_output=True, text=True,
        encoding="utf-8", errors="replace", timeout=180)
    if r.returncode != 0:
        raise RuntimeError("hunmin-sim --judge-batch failed: %s" % r.stderr.strip()[:400])
    return [json.loads(line) for line in r.stdout.splitlines() if line.strip()]


def run_case(sim, data, case):
    cmd = [str(sim), "--data", str(data), "--layout", case["layout"],
           "--latin", case["latin"], "--judge", "--autoswitch", "1",
           "--judge-hold", "0", "--keys", case["keys"], "--trace"]
    if case.get("start_latin"):
        cmd.append("--start-latin")
    r = subprocess.run(cmd, capture_output=True, text=True,
                       encoding="utf-8", errors="replace", timeout=60)
    if r.returncode != 0:
        raise RuntimeError("hunmin-sim --judge failed: %s" % r.stderr.strip()[:400])
    events = []
    for line in r.stdout.splitlines():
        line = line.strip()
        if line.startswith("{"):
            events.append(json.loads(line))
    latin_text = run_sim_batch(sim, data, case["latin"], [case["keys"]])[0]
    hangul_text = run_sim_batch(sim, data, case["layout"], [case["keys"]])[0]
    return {
        "name": case["name"], "note": case["note"], "wanted": case["wanted"],
        "keys": case["keys"], "layout": case["layout"], "latin": case["latin"],
        "delivered": events[-1].get("delivered", "") if events else "",
        "judged": events[-1].get("judged", []) if events else [],
        "mode_after": events[-1].get("mode_after", "") if events else "",
        "first_key_consumed": bool(events[0].get("consumed")) if events else None,
        "all_printable_consumed": all(e.get("consumed") for e in events[:-1]) if events else None,
        "latin_text": latin_text,
        "hangul_text": hangul_text,
        "signals_on_latin_text": None,  # filled by caller with dictionary
    }


def features(text, dictionary):
    return {
        "script": script_of(text),
        "dictionary_exact": text.lower() in dictionary,
        "compound_split": compound_split(text, dictionary),
        "code_punct": has_code_punct(text),
        "digit": has_digit(text),
        "leading_marker": leading_marker(text),
        "internal_upper": internal_upper(text),
    }


def analyze_trace(sim, data, path, dictionary, label=None):
    meta, events, flushes, sha = read_trace(path)
    slots = slots_of(events)
    name = label or pathlib.Path(path).name
    nonempty = [s for s in slots if s["delivered"]]
    # Word = delivered text containing at least one letter (Hangul or Latin).
    words = [s for s in nonempty if script_of(s["delivered"]) in ("hangul", "latin", "mixed")]
    other = [s for s in nonempty if script_of(s["delivered"]) == "other"]
    layout = (meta or {}).get("layout") or "sin3-p2"
    latin_layout = (meta or {}).get("latin_layout") or "us-qwerty"

    long_slots = [s for s in words if len(s["keys"]) > 4000]
    usable = [s for s in words if len(s["keys"]) <= 4000]
    latin_readings = run_sim_batch(sim, data, latin_layout, [s["keys"] for s in usable])
    for s, text in zip(usable, latin_readings):
        s["latin_reading"] = text
    judged = run_judge_batch(sim, data, layout, latin_layout, [s["keys"] + " " for s in usable])
    for s, rec in zip(usable, judged):
        s["judged_from_latin"] = rec.get("judged") or []

    c: collections.Counter[str] = collections.Counter({
        "traces": 1,
        "events": len(events),
        "flushes": flushes,
        "slots_total": len(slots),
        "slots_nonempty": len(nonempty),
        "word_slots": len(words),
        "other_slots": len(other),
        "excluded_long_keys": len(long_slots),
        "script_hangul": sum(1 for s in usable if script_of(s["delivered"]) == "hangul"),
        "script_latin": sum(1 for s in usable if script_of(s["delivered"]) == "latin"),
        "script_mixed": sum(1 for s in usable if script_of(s["delivered"]) == "mixed"),
    })

    seen, seen_latin = set(), set()
    prev_delivered = []
    prev_raw = []
    for s in usable:
        delivered = s["delivered"]
        sc = script_of(delivered)
        low = delivered.lower()
        lat = s.get("latin_reading", "")
        f_del = features(delivered, dictionary)
        f_lat = features(lat, dictionary)
        prev_code = any(has_code_punct(t) for t in prev_delivered[-3:])
        prev_raw_code = any(has_code_punct(t) for t in prev_raw[-3:])
        is_repeat = low in seen
        s["_repeat"] = is_repeat
        if is_repeat:
            c["repeat_occurrences"] += 1
        else:
            seen.add(low)
        c["unique_tokens"] = len(seen)
        if sc == "latin":
            c["latin_total"] += 1
            c["latin_dictionary_exact"] += int(f_del["dictionary_exact"])
            c["latin_unknown"] += int(not f_del["dictionary_exact"])
            c["latin_compound_split"] += int(f_del["compound_split"])
            c["latin_code_punct"] += int(f_del["code_punct"])
            c["latin_digit"] += int(f_del["digit"])
            c["latin_leading_marker"] += int(f_del["leading_marker"])
            c["latin_internal_upper"] += int(f_del["internal_upper"])
            c["latin_prev_delivered_code"] += int(prev_code)
            c["latin_prev_raw_code"] += int(prev_raw_code)
            c["latin_starts_code_punct"] += int(starts_code_punct(delivered))
            c["latin_starts_slash"] += int(starts_slash(delivered))
            if low in seen_latin:
                c["latin_repeat_occurrences"] += 1
            else:
                seen_latin.add(low)
            if not f_del["dictionary_exact"]:
                c["latin_unknown_compound_split"] += int(f_del["compound_split"])
                c["latin_unknown_code_punct"] += int(f_del["code_punct"])
                c["latin_unknown_prev_delivered_code"] += int(prev_code)
        elif sc == "hangul":
            c["hangul_total"] += 1
            c["hangul_latin_reading_dictionary_exact"] += int(f_lat["dictionary_exact"])
            c["hangul_latin_reading_compound_split"] += int(f_lat["compound_split"])
            c["hangul_latin_reading_code_punct"] += int(f_lat["code_punct"])
            c["hangul_latin_reading_digit"] += int(f_lat["digit"])
            c["hangul_latin_reading_leading_marker"] += int(f_lat["leading_marker"])
            c["hangul_latin_reading_internal_upper"] += int(f_lat["internal_upper"])
            c["hangul_prev_delivered_code"] += int(prev_code)
            c["hangul_prev_raw_code"] += int(prev_raw_code)
            c["hangul_latin_reading_starts_code_punct"] += int(starts_code_punct(lat))
            c["hangul_latin_reading_starts_slash"] += int(starts_slash(lat))
            j = s.get("judged_from_latin") or []
            if "hangul" in j:
                c["hangul_judged_hangul_from_latin"] += 1
                c["risk_judged_hangul_code_punct"] += int(f_lat["code_punct"])
                c["risk_judged_hangul_compound_split"] += int(f_lat["compound_split"])
                c["risk_judged_hangul_dictionary_exact"] += int(f_lat["dictionary_exact"])
                c["risk_judged_hangul_leading_marker"] += int(f_lat["leading_marker"])
                c["risk_judged_hangul_digit"] += int(f_lat["digit"])
                c["risk_judged_hangul_internal_upper"] += int(f_lat["internal_upper"])
                c["risk_judged_hangul_prev_delivered_code"] += int(prev_code)
                c["risk_judged_hangul_prev_raw_code"] += int(prev_raw_code)
                c["risk_judged_hangul_starts_code_punct"] += int(starts_code_punct(lat))
                c["risk_judged_hangul_starts_slash"] += int(starts_slash(lat))
            elif "latin" in j:
                c["hangul_judged_latin_from_latin"] += 1
            else:
                c["hangul_no_judge_from_latin"] += 1
        prev_delivered.append(delivered)
        prev_raw.append(lat)
        s["_f_del"] = f_del
        s["_f_lat"] = f_lat
    result: dict[str, object] = dict(c)
    result.update({
        "name": name,
        "platform": (meta or {}).get("platform"),
        "layout": layout,
        "latin_layout": latin_layout,
        "source_sha256": sha,
    })
    return result


def selfcheck(dictionary):
    assert compound_split("opencode", dictionary) is True
    assert compound_split("pwd", dictionary) is False
    assert compound_split("hello", dictionary) is False
    assert has_code_punct("lfuva;tsm/fs") is True
    assert has_code_punct("opencode") is False
    assert leading_marker("/quit") is True
    assert has_digit("k2so4") is True
    inv = {"meta": {"platform": "test", "layout": "sin3-p2"}}
    events = [
        {"meta": inv["meta"]},
        {"in": {"base": ord("h"), "shift": 0, "id": 0}, "commit": "", "preedit": "ㅗ", "consumed": True},
        {"in": {"base": ord("i"), "shift": 0, "id": 0}, "commit": "", "preedit": "하", "consumed": True},
        {"in": {"base": 32, "shift": 0, "id": 0}, "commit": "하", "preedit": "", "consumed": False},
    ]
    raw = "\n".join(json.dumps(x, ensure_ascii=False) for x in events).encode("utf-8")
    path = pathlib.Path(_tmp_name())
    try:
        path.write_bytes(raw)
        meta, ev, flushes, sha = read_trace(path)
        slots = slots_of(ev)
        nonempty = [s for s in slots if s["delivered"]]
        assert len(nonempty) == 1
        assert nonempty[0]["delivered"] == "하"
        assert flushes == 0 and (meta or {}).get("layout") == "sin3-p2"
        assert sha == hashlib.sha256(raw).hexdigest()
    finally:
        path.unlink(missing_ok=True)
    # mode-aware dialect (Windows trace shape): preedit Hangul + space boundary
    mode_events = [
        {"meta": {"platform": "win32", "layout": "sin3-p2-basic"}},
        {"in": {"base": ord("g"), "shift": 0, "id": 0}, "commit": "", "preedit": "ㅎ", "mode": "hangul", "consumed": True},
        {"in": {"base": ord("k"), "shift": 0, "id": 0}, "commit": "", "preedit": "하", "mode": "hangul", "consumed": True},
        {"in": {"base": 32, "shift": 0, "id": 0}, "commit": "", "preedit": "", "mode": "hangul", "consumed": False},
    ]
    raw2 = "\n".join(json.dumps(x, ensure_ascii=False) for x in mode_events).encode("utf-8")
    path2 = pathlib.Path(_tmp_name())
    try:
        path2.write_bytes(raw2)
        _, ev2, _, _ = read_trace(path2)
        slots2 = slots_of(ev2)
        assert len(slots2) == 1 and slots2[0]["delivered"] == "하"
    finally:
        path2.unlink(missing_ok=True)
    print("ok: domain-signal-probe selfcheck")


def _tmp_name():
    import tempfile
    fd, name = tempfile.mkstemp(prefix="domain-signal-selfcheck-", suffix=".jsonl")
    import os
    os.close(fd)
    return name


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--sim", default=str(DEFAULT_SIM))
    ap.add_argument("--data", default=str(DEFAULT_DATA))
    ap.add_argument("--trace", action="append", default=[], help="personal trace JSONL (may repeat)")
    ap.add_argument("--out", help="write the aggregate JSON here; .meta.json is written beside it")
    ap.add_argument("--json", action="store_true", help="print JSON instead of key: value lines")
    ap.add_argument("--selfcheck", action="store_true")
    a = ap.parse_args(argv)
    if a.selfcheck:
        return selfcheck(load_dictionary(a.data))
    sim = pathlib.Path(a.sim)
    data = pathlib.Path(a.data)
    if not sim.exists():
        sys.exit(f"no hunmin-sim at {sim}; pass --sim")
    dictionary = load_dictionary(data)
    result = {"probe": "domain-signal-probe", "cases": [], "traces": []}
    for case in CASES:
        r = run_case(sim, data, case)
        r["signals_on_latin_text"] = features(r["latin_text"], dictionary)
        r["signals_on_hangul_text"] = features(r["hangul_text"], dictionary)
        result["cases"].append(r)
    for trace in a.trace:
        result["traces"].append(analyze_trace(sim, data, trace, dictionary))
    if a.out:
        out = pathlib.Path(a.out)
        out.parent.mkdir(parents=True, exist_ok=True)
        out.write_text(json.dumps(result, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
        meta = {
            "tool": "tools/domain-signal-probe.py",
            "sim": str(sim),
            "data": str(data),
            "traces": [{"path": str(pathlib.Path(t)), "sha256": tsha(t)} for t in a.trace],
            "method": "replay cases through hunmin-sim --judge/--trace and --batch; extract word slots from personal trace events, render each slot on the Latin layout and replay from Latin with --judge-batch",
            "signals": ["dictionary_exact", "compound_split", "code_punct", "digit",
                        "leading_marker", "internal_upper", "history_repeat", "recent_window"],
            "excluded": ["empty slots", "slots whose keys exceed 4000 characters",
                         "text of personal words: aggregate counts only"],
            "does_not_represent": [
                "intent labels: a Hangul token's Latin reading or a replayed switch is a proxy, not an observed intention",
                "shell/TUI prompt context: the shared key stream carries only typed keys, not the focused application or prompt",
                "a verdict on any signal; all counts are findings"],
        }
        out.with_suffix(out.suffix + ".meta.json").write_text(
            json.dumps(meta, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    if a.json:
        print(json.dumps(result, ensure_ascii=False, indent=2))
        return 0
    print("cases:")
    for r in result["cases"]:
        print(f"  {r['name']}: delivered={r['delivered']!r} judged={r['judged']} "
              f"mode_after={r['mode_after']} first_key_consumed={r['first_key_consumed']} "
              f"signals={{{', '.join(f'{k}={v}' for k, v in r['signals_on_latin_text'].items())}}}")
    for t in result["traces"]:
        print(f"trace {t['name']} ({t['platform']}, {t['layout']}):")
        for k in sorted(t):
            if k == "name":
                continue
            print(f"  {k}: {t[k]}")
    return 0


def tsha(path):
    return hashlib.sha256(pathlib.Path(path).read_bytes()).hexdigest()


if __name__ == "__main__":
    sys.exit(main())
