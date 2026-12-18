#!/usr/bin/env python3
# SPDX-License-Identifier: LGPL-2.1-or-later
"""Replay a personal Win32 key capture against the TSF probe and diff lengths.

    tools/tsf-replay.py --capture windows.trace --out-dir RUN_DIR \
        [--speed 20] [--floor-ms 20] [--chords skip|replay] \
        [--non-text skip|replay] [--toggle skip|replay] \
        [--ambiguous auto|text|non-text] [--session last|first|INDEX]

    tools/tsf-replay.py --compare-expected RUN_DIR/expected.jsonl \
        --compare-probe RUN_DIR/replay-trace.txt [--report-out RUN_DIR/report.json]

    tools/tsf-replay.py --selfcheck

Build mode reads a capture (docs/trace-spec.md personal-key dialect; one or
more meta+event sessions), keeps the text-key events of the selected session
in order, scales their recorded gaps by `t` and emits:

  replay-script.txt   one line per replayed event:
                      idx=<capture event index> vk=0x<vk> shift=<0|1> delay=<ms>
  expected.jsonl      one line per replayed event with the expected document
                      length in Unicode code points, plus key facts and lengths
  meta.json           capture hash/line count, selected meta layouts, options,
                      event counts and the model definition

The expected document model is computed from the capture alone:

  expected_len = committed_len + current preedit code points

where committed_len is the model's document text outside the live composition.
The model tracks the committed document as stream tokens and a caret:

  - a commit inserts `commit_len` tokens at the caret;
  - a forwarded (not consumed) BackSpace removes the token before the caret;
  - a forwarded text key of passage inserts the host's own character even when
    the same event also carried a commit;
  - a boundary event first flushes the previous preedit into committed tokens;
  - a modifier-only row leaves composition state unchanged, Enter models the
    RICHEDIT50W host's two-code-point paragraph break and a BackSpace over that
    break removes both code points, Delete removes one token after the caret,
    and arrow/Home/End navigation moves the caret over tokens.

Nothing from the capture's commit/preedit text is written into any artefact:
only lengths, indices and keys.

Compare mode reads the probe's per-key rows and reports the first event where
the host document is shorter than expected and every later such divergence.
Exit 0 when no shorter divergence is found (or selfcheck passes), 1 otherwise.
"""
from __future__ import annotations

import argparse
import hashlib
import json
import pathlib
import re
import sys
import tempfile
from dataclasses import dataclass, field


# Inverse of the TIP's own CTextService::VkToBase (frontends/tsf/src/keydispatch.cpp).
TEXT_BASE_TO_VK: dict[int, int] = {}
for _c in range(ord("a"), ord("z") + 1):
    TEXT_BASE_TO_VK[_c] = _c - 32
for _c in range(ord("0"), ord("9") + 1):
    TEXT_BASE_TO_VK[_c] = _c
TEXT_BASE_TO_VK.update(
    {
        0x20: 0x20,  # space -> VK_SPACE
        0x08: 0x08,  # backspace -> VK_BACK
        ord(";"): 0xBA,  # VK_OEM_1
        ord("'"): 0xDE,  # VK_OEM_7
        ord(","): 0xBC,  # VK_OEM_COMMA
        ord("."): 0xBE,  # VK_OEM_PERIOD
        ord("/"): 0xBF,  # VK_OEM_2
        ord("`"): 0xC0,  # VK_OEM_3
        ord("["): 0xDB,  # VK_OEM_4
        ord("\\"): 0xDC,  # VK_OEM_5
        ord("]"): 0xDD,  # VK_OEM_6
        ord("-"): 0xBD,  # VK_OEM_MINUS
        ord("="): 0xBB,  # VK_OEM_PLUS
    }
)

# VK constants that VkToBase's 0x20..0x7E fallback turns into the same base
# value as the punctuation key: the capture does not carry the raw VK, so an
# event is put in this collision class unless its result (consumed or a
# non-empty commit/preedit) shows the text key.
AMBIGUOUS_TEXT_BASE: dict[int, int] = {
    ord("'"): 0x27,  # VK_RIGHT vs VK_OEM_7
    ord("-"): 0x2D,  # VK_INSERT vs VK_OEM_MINUS
    ord("."): 0x2E,  # VK_DELETE vs VK_OEM_PERIOD
}
AMBIGUOUS_TEXT_VK = {ord("'"): 0xDE, ord("-"): 0xBD, ord("."): 0xBE}

# Non-text keys whose VkToBase value is distinct from every text base, plus
# modifier-only events (the modifier branch logs the raw VK as base).
NON_TEXT_BASE_TO_VK: dict[int, int] = {
    16: 0x10,  # VK_SHIFT
    17: 0x11,  # VK_CONTROL
    33: 0x21,  # VK_PRIOR
    34: 0x22,  # VK_NEXT
    35: 0x23,  # VK_END
    36: 0x24,  # VK_HOME
    37: 0x25,  # VK_LEFT
    38: 0x26,  # VK_UP
    40: 0x28,  # VK_DOWN
}
NON_TEXT_ID_TO_VK: dict[int, int] = {7: 0x0D}  # HUNMIN_KEY_ENTER


@dataclass
class CaptureEvent:
    capture_index: int
    capture_line: int
    raw: dict


@dataclass
class Session:
    meta: dict
    events: list[CaptureEvent]


@dataclass
class PlannedEvent:
    replay_index: int
    capture_index: int
    capture_line: int
    category: str
    base: int
    vk: int
    shift: int
    t_ms: int
    gap_ms: int
    delay_ms: int
    commit_len: int
    preedit_len: int
    consumed: bool
    expected_len: int
    is_backspace: bool = False
    is_space: bool = False
    note: str = ""
    row: dict = field(default_factory=dict)


def cp_len(text: object) -> int:
    """Unicode code point count of a JSON string value (0 when absent/empty)."""
    return len(text) if isinstance(text, str) else 0


def read_sessions(path: pathlib.Path) -> tuple[list[Session], int, int]:
    """Read the capture into meta+event sessions. Returns (sessions, lines, bad)."""
    sessions: list[Session] = []
    current: Session | None = None
    lines = 0
    bad = 0
    for lineno, raw_line in enumerate(path.read_text(encoding="utf-8", errors="replace").splitlines(), 1):
        line = raw_line.strip()
        if not line:
            continue
        lines += 1
        try:
            rec = json.loads(line)
        except json.JSONDecodeError:
            bad += 1
            continue
        if not isinstance(rec, dict):
            bad += 1
            continue
        if "meta" in rec and isinstance(rec["meta"], dict):
            current = Session(meta=rec["meta"], events=[])
            sessions.append(current)
            continue
        if "in" not in rec or not isinstance(rec["in"], dict):
            bad += 1
            continue
        if current is None:
            current = Session(meta={}, events=[])
            sessions.append(current)
        current.events.append(CaptureEvent(capture_index=len(current.events), capture_line=lineno, raw=rec))
    return sessions, lines, bad


def pick_session(sessions: list[Session], selector: str) -> tuple[int, Session]:
    if not sessions:
        raise SystemExit("capture holds no session")
    if selector == "last":
        idx = len(sessions) - 1
    elif selector == "first":
        idx = 0
    else:
        try:
            idx = int(selector)
        except ValueError:
            raise SystemExit(f"invalid --session {selector!r}: use last, first or an index")
        if idx < 0 or idx >= len(sessions):
            raise SystemExit(f"--session {idx} out of range (0..{len(sessions) - 1})")
    return idx, sessions[idx]


def classify_event(ev: dict, ambiguous: str) -> tuple[str, int | None, str]:
    """Return (category, virtual key or None, note)."""
    inp = ev.get("in", {})
    base = int(inp.get("base", 0))
    mods = int(inp.get("mods", 0))
    key_id = int(inp.get("id", 0))
    if ev.get("lang") is True or base == 0x15:
        return "toggle", None, ""
    if mods != 0:
        return "chord", None, ""
    if key_id != 0:
        return "nontext", NON_TEXT_ID_TO_VK.get(key_id), f"id={key_id}"
    if base in AMBIGUOUS_TEXT_BASE:
        text_behavior = bool(ev.get("consumed")) or bool(ev.get("commit")) or bool(ev.get("preedit"))
        if ambiguous == "text":
            is_text = True
        elif ambiguous == "non-text":
            is_text = False
        else:
            is_text = text_behavior
        if is_text:
            return "text", AMBIGUOUS_TEXT_VK[base], "ambiguous=text"
        return "nontext", AMBIGUOUS_TEXT_BASE[base], "ambiguous=non-text"
    if base in TEXT_BASE_TO_VK:
        return "text", TEXT_BASE_TO_VK[base], ""
    if base in (16, 17):
        return "nontext", NON_TEXT_BASE_TO_VK[base], "modifier"
    if base in NON_TEXT_BASE_TO_VK:
        return "nontext", NON_TEXT_BASE_TO_VK[base], ""
    return "nontext", None, "unknown-nontext"


def option_keeps(category: str, chords: str, non_text: str, toggle: str) -> bool:
    if category == "text":
        return True
    if category == "chord":
        return chords == "replay"
    if category == "nontext":
        return non_text == "replay"
    if category == "toggle":
        return toggle == "replay"
    return False


def scale_delay(gap_ms: int, speed: float, floor_ms: int) -> int:
    scaled = int(round(gap_ms / speed)) if speed > 0 else gap_ms
    return max(0, floor_ms, scaled)


def build_plan(
    session: Session,
    *,
    speed: float,
    floor_ms: int,
    chords: str,
    non_text: str,
    toggle: str,
    ambiguous: str,
) -> tuple[list[PlannedEvent], dict[str, int]]:
    counts = {"text": 0, "nontext": 0, "chord": 0, "toggle": 0}
    kept: list[tuple[CaptureEvent, str, int, str]] = []
    for ce in session.events:
        category, vk, note = classify_event(ce.raw, ambiguous)
        counts[category] += 1
        if not option_keeps(category, chords, non_text, toggle):
            continue
        if vk is None:
            continue
        kept.append((ce, category, vk, note))

    plan: list[PlannedEvent] = []
    tokens: list[int] = []  # committed stream tokens: 1 per char, 2 for a CRLF paragraph break
    caret = 0  # token index where composition/insertion currently sits
    committed = 0  # weighted code-point length of `tokens`
    prev_preedit = 0
    prev_t: int | None = None
    first_t = int(session.events[0].raw.get("t", 0)) if session.events else 0

    def insert_tokens(count: int, weight: int = 1) -> None:
        nonlocal caret, committed
        # Tokens inserted at the caret sit between tokens[caret-1] and tokens[caret].
        for _ in range(count):
            tokens.insert(caret, weight)
            caret += 1
            committed += weight

    def delete_before_caret() -> None:
        nonlocal caret, committed
        if caret > 0:
            w = tokens.pop(caret - 1)
            caret -= 1
            committed -= w

    def delete_at_caret() -> None:
        nonlocal committed
        if caret < len(tokens):
            committed -= tokens.pop(caret)

    for replay_index, (ce, category, vk, note) in enumerate(kept):
        ev = ce.raw
        inp = ev.get("in", {})
        base = int(inp.get("base", 0))
        shift = int(inp.get("shift", 0))
        t_ms = int(ev.get("t", 0))
        if prev_t is None:
            gap_ms = max(0, t_ms - first_t)
        else:
            gap_ms = max(0, t_ms - prev_t)
        prev_t = t_ms
        delay_ms = scale_delay(gap_ms, speed, floor_ms)

        commit_len = cp_len(ev.get("commit"))
        preedit_len = cp_len(ev.get("preedit"))
        consumed = bool(ev.get("consumed"))
        is_backspace = category == "text" and base == 0x08
        is_space = category == "text" and base == 0x20
        is_modifier = category == "nontext" and note == "modifier"

        # The capture's commit/preedit strings are the model's only text input.
        # A modifier row carries the trace reset's empty preedit, not a layer
        # change: the TIP's modifier branch leaves the composition untouched.
        if is_modifier:
            row_preedit = prev_preedit
        elif category == "nontext":
            row_preedit = 0
            # A key of passage drains the composition at its test phase; the
            # host action then edits the committed document.
            if prev_preedit > 0:
                insert_tokens(prev_preedit)
            if vk == 0x0D:  # Enter: RICHEDIT50W inserts CRLF (2 code points)
                tokens.insert(caret, 2)
                caret += 1
                committed += 2
            elif vk == 0x2E:  # Delete: the host removes the char after the caret
                delete_at_caret()
            elif vk == 0x2D:  # Insert: no document length change
                pass
            elif vk == 0x25:  # Left
                caret = max(0, caret - 1)
            elif vk == 0x27:  # Right
                caret = min(len(tokens), caret + 1)
            elif vk == 0x24:  # Home
                caret = 0
            elif vk == 0x23:  # End
                caret = len(tokens)
            # PageUp/PageDown/Up/Down: line movement is not a length change and
            # is left as a no-op in this length-only model.
        elif category == "chord":
            row_preedit = 0
            if prev_preedit > 0:
                insert_tokens(prev_preedit)
        elif category == "toggle":
            row_preedit = prev_preedit
        else:
            row_preedit = preedit_len
            if commit_len > 0:
                insert_tokens(commit_len)
            elif not consumed and is_backspace:
                delete_before_caret()
            else:
                if not consumed and prev_preedit > 0 and preedit_len == 0:
                    insert_tokens(prev_preedit)
                # A forwarded text key of passage: the host inserts its own
                # character even when the same event also carried a commit.
                if not consumed and not is_backspace:
                    insert_tokens(1)
        expected_len = committed + row_preedit
        prev_preedit = row_preedit

        item = PlannedEvent(
            replay_index=replay_index,
            capture_index=ce.capture_index,
            capture_line=ce.capture_line,
            category=category,
            base=base,
            vk=vk,
            shift=shift,
            t_ms=t_ms,
            gap_ms=gap_ms,
            delay_ms=delay_ms,
            commit_len=commit_len,
            preedit_len=preedit_len,
            consumed=consumed,
            expected_len=expected_len,
            is_backspace=is_backspace,
            is_space=is_space,
            note=note,
        )
        item.row = {
            "replay_index": replay_index,
            "capture_index": ce.capture_index,
            "capture_line": ce.capture_line,
            "category": category,
            "base": base,
            "vk": vk,
            "vk_hex": f"0x{vk:02X}",
            "shift": shift,
            "t_ms": t_ms,
            "gap_ms": gap_ms,
            "delay_ms": delay_ms,
            "commit_len": commit_len,
            "preedit_len": preedit_len,
            "consumed": consumed,
            "is_backspace": is_backspace,
            "is_space": is_space,
            "expected_len": expected_len,
            "row_preedit_len": row_preedit,
        }
        if note:
            item.row["note"] = note
        plan.append(item)
    return plan, counts


def build_capture(
    capture: pathlib.Path,
    out_dir: pathlib.Path,
    *,
    session_selector: str,
    speed: float,
    floor_ms: int,
    chords: str,
    non_text: str,
    toggle: str,
    ambiguous: str,
) -> dict:
    raw_bytes = capture.read_bytes()
    sessions, lines, bad = read_sessions(capture)
    session_idx, session = pick_session(sessions, session_selector)
    plan, counts = build_plan(
        session, speed=speed, floor_ms=floor_ms, chords=chords, non_text=non_text, toggle=toggle, ambiguous=ambiguous
    )
    out_dir.mkdir(parents=True, exist_ok=True)
    script_path = out_dir / "replay-script.txt"
    expected_path = out_dir / "expected.jsonl"
    meta_path = out_dir / "meta.json"

    script_lines = ["# idx=<capture event index> vk=0x<virtual key> shift=<0|1> delay=<ms>"]
    for item in plan:
        script_lines.append(f"idx={item.capture_index} vk=0x{item.vk:02X} shift={item.shift} delay={item.delay_ms}")
    script_path.write_text("\n".join(script_lines) + "\n", encoding="ascii")

    expected_lines = [json.dumps(item.row, ensure_ascii=True, separators=(",", ":")) for item in plan]
    expected_path.write_text("\n".join(expected_lines) + "\n", encoding="ascii")

    skipped_state = 0
    kept_by_index = {item.capture_index for item in plan}
    for ce in session.events:
        if ce.capture_index in kept_by_index:
            continue
        if cp_len(ce.raw.get("commit")) or cp_len(ce.raw.get("preedit")):
            skipped_state += 1

    meta_out = session.meta
    meta = {
        "tool": "tools/tsf-replay.py",
        "capture_sha256": hashlib.sha256(raw_bytes).hexdigest(),
        "capture_bytes": len(raw_bytes),
        "capture_lines": lines,
        "capture_unparseable_lines": bad,
        "sessions": len(sessions),
        "session_selected": session_idx,
        "meta_platform": meta_out.get("platform"),
        "meta_layout": meta_out.get("layout"),
        "meta_latin_layout": meta_out.get("latin_layout"),
        "meta_engine": meta_out.get("engine"),
        "session_events": len(session.events),
        "category_counts": counts,
        "replayed_events": len(plan),
        "skipped_events": len(session.events) - len(plan),
        "skipped_state_events": skipped_state,
        "options": {
            "session": session_selector,
            "speed": speed,
            "floor_ms": floor_ms,
            "chords": chords,
            "non_text": non_text,
            "toggle": toggle,
            "ambiguous": ambiguous,
        },
        "replay_start_mode": "hangul",
        "expected_model": (
            "expected_len = committed_tokens + preedit code points; the committed model tracks stream tokens "
            "(CRLF paragraph breaks weigh 2) and a caret, inserts commit_len on a commit, deletes one token for a "
            "forwarded BackSpace (2 over a paragraph break), inserts the host character for a forwarded text key "
            "even when commit_len is also present, and flushes the previous preedit on boundary events"
        ),
        "script": script_path.name,
        "expected": expected_path.name,
    }
    meta_path.write_text(json.dumps(meta, ensure_ascii=True, indent=2) + "\n", encoding="ascii")
    return {"meta": meta, "plan": plan, "script": script_path, "expected": expected_path, "meta_path": meta_path}


PROBE_ROW_RE = re.compile(
    r"^step=(-?\d+)\s+idx=(-?\d+)\s+vk=0x([0-9A-Fa-f]+)\s+shift=(\d+)\s+len=(\d+)(?:\s|$)"
)


def parse_probe_trace(path: pathlib.Path) -> dict[int, dict]:
    rows: dict[int, dict] = {}
    for lineno, line in enumerate(path.read_text(encoding="utf-8", errors="replace").splitlines(), 1):
        m = PROBE_ROW_RE.match(line.strip())
        if not m:
            continue
        step = int(m.group(1))
        if step < 0:
            continue
        rows[step] = {
            "step": step,
            "idx": int(m.group(2)),
            "vk": int(m.group(3), 16),
            "shift": int(m.group(4)),
            "len": int(m.group(5)),
            "line": lineno,
        }
    return rows


def compare_expected(expected_path: pathlib.Path, probe_path: pathlib.Path) -> dict:
    expected_rows = [json.loads(line) for line in expected_path.read_text(encoding="utf-8").splitlines() if line.strip()]
    probe_rows = parse_probe_trace(probe_path)
    divergences: list[dict] = []
    missing: list[int] = []
    compare_rows: list[tuple[int, dict, dict]] = []
    for row in expected_rows:
        step = int(row["replay_index"])
        actual = probe_rows.get(step)
        if actual is None:
            missing.append(step)
            continue
        compare_rows.append((step, row, actual))
        if actual["len"] < int(row["expected_len"]):
            divergences.append(
                {
                    "replay_index": step,
                    "capture_index": int(row["capture_index"]),
                    "capture_line": int(row["capture_line"]),
                    "category": row["category"],
                    "base": int(row["base"]),
                    "vk": int(row["vk"]),
                    "vk_hex": row["vk_hex"],
                    "shift": int(row["shift"]),
                    "expected_len": int(row["expected_len"]),
                    "actual_len": int(actual["len"]),
                    "deficit": int(row["expected_len"]) - int(actual["len"]),
                }
            )
    equal = 0
    longer = 0
    shorter = 0
    for _, row, actual in compare_rows:
        if actual["len"] == int(row["expected_len"]):
            equal += 1
        elif actual["len"] > int(row["expected_len"]):
            longer += 1
        else:
            shorter += 1
    first = divergences[0] if divergences else None
    later = divergences[1:] if len(divergences) > 1 else []
    result = {
        "expected_events": len(expected_rows),
        "probe_rows": len(probe_rows),
        "compared_events": len(compare_rows),
        "missing_steps": missing,
        "divergence_count": len(divergences),
        "first_divergence": first,
        "later_divergence_count": len(later),
        "later_divergences": later,
        "equal_count": equal,
        "longer_count": longer,
        "shorter_count": shorter,
    }
    return result


def print_compare(result: dict) -> None:
    first = result["first_divergence"]
    print(f"compared_events={result['compared_events']} expected_events={result['expected_events']}")
    print(f"divergence_count={result['divergence_count']} later_divergence_count={result['later_divergence_count']}")
    print(
        f"equal_count={result['equal_count']} longer_count={result['longer_count']} shorter_count={result['shorter_count']}"
    )
    if result["missing_steps"]:
        print(f"missing_steps={len(result['missing_steps'])} first_missing={result['missing_steps'][0]}")
    if first is None:
        print("first_divergence=none")
        return
    print(
        "first_divergence: "
        f"replay_index={first['replay_index']} capture_index={first['capture_index']} "
        f"vk={first['vk_hex']} base={first['base']} shift={first['shift']} "
        f"expected_len={first['expected_len']} actual_len={first['actual_len']} deficit={first['deficit']}"
    )
    if result["later_divergences"]:
        preview = ", ".join(
            f"cap={d['capture_index']}(vk={d['vk_hex']},want={d['expected_len']},got={d['actual_len']},short={d['deficit']})"
            for d in result["later_divergences"][:12]
        )
        more = "" if len(result["later_divergences"]) <= 12 else f" ... (+{len(result['later_divergences']) - 12})"
        print(f"later_divergences: {preview}{more}")


def write_probe_trace_from_expected(expected_path: pathlib.Path, probe_path: pathlib.Path, *,
                                    force_step: int | None = None, force_len: int | None = None) -> None:
    rows = [json.loads(line) for line in expected_path.read_text(encoding="utf-8").splitlines() if line.strip()]
    lines = ["step=-1 idx=-1 vk=0x00 shift=0 len=0"]
    for row in rows:
        step = int(row["replay_index"])
        length = int(row["expected_len"])
        if force_step == step and force_len is not None:
            length = force_len
        lines.append(f"step={step} idx={int(row['capture_index'])} vk={row['vk_hex']} shift={int(row['shift'])} len={length}")
    probe_path.write_text("\n".join(lines) + "\n", encoding="ascii")


def synthetic_capture() -> list[dict]:
    meta = {"meta": {"platform": "win32", "layout": "sin3-p2-basic", "latin_layout": "us-qwerty", "case": "selfcheck"}}
    word = "\uac00"
    word2 = "\uac00\ub098"
    events = [
        # One word: a composing key, then a commit that delivers the word.
        {"in": {"base": ord("r"), "shift": 0, "mods": 0, "id": 0}, "commit": "", "preedit": word, "mode": "hangul", "t": 0, "consumed": True},
        {"in": {"base": ord("k"), "shift": 0, "mods": 0, "id": 0}, "commit": word, "preedit": "", "mode": "hangul", "t": 50, "consumed": True},
        # A space: a forwarded key of passage; the host inserts its own space.
        {"in": {"base": 0x20, "shift": 0, "mods": 0, "id": 0}, "commit": "", "preedit": "", "mode": "hangul", "t": 120, "consumed": False},
        # A BackSpace on committed text: declined and forwarded to the host.
        {"in": {"base": 0x08, "shift": 0, "mods": 0, "id": 0}, "commit": "", "preedit": "", "mode": "hangul", "t": 200, "consumed": False},
        # A forwarded punctuation key that also carried a commit: the model
        # must add both the committed text and the host-inserted character.
        {"in": {"base": ord("."), "shift": 0, "mods": 0, "id": 0}, "commit": word2, "preedit": "", "mode": "hangul", "t": 260, "consumed": False},
    ]
    return [meta] + events


def selfcheck() -> int:
    with tempfile.TemporaryDirectory(prefix="hunmin-replay-selfcheck-") as td:
        tmp = pathlib.Path(td)
        cap = tmp / "synthetic.trace"
        cap.write_text("\n".join(json.dumps(x, ensure_ascii=True) for x in synthetic_capture()) + "\n", encoding="ascii")
        out = tmp / "out"
        built = build_capture(
            cap, out, session_selector="last", speed=2.0, floor_ms=10,
            chords="skip", non_text="skip", toggle="skip", ambiguous="auto",
        )
        plan = built["plan"]
        expected_lengths = [item.expected_len for item in plan]
        vks = [item.vk for item in plan]
        delays = [item.delay_ms for item in plan]
        if expected_lengths != [1, 1, 2, 1, 3]:
            raise SystemExit(f"selfcheck: expected lengths {expected_lengths} != [1, 1, 2, 1, 3]")
        if vks != [0x52, 0x4B, 0x20, 0x08, 0xBE]:
            raise SystemExit(f"selfcheck: vks {vks} != [0x52, 0x4B, 0x20, 0x08, 0xBE]")
        if delays != [10, 25, 35, 40, 30]:
            raise SystemExit(f"selfcheck: delays {delays} != [10, 25, 35, 40, 30]")
        for p in (built["script"], built["expected"], built["meta_path"]):
            blob = p.read_text(encoding="utf-8")
            if "\uac00" in blob or "\ub098" in blob:
                raise SystemExit(f"selfcheck: capture text leaked into {p.name}")
        expected_path = built["expected"]
        good_probe = tmp / "good-probe.txt"
        write_probe_trace_from_expected(expected_path, good_probe)
        good = compare_expected(expected_path, good_probe)
        if good["divergence_count"] != 0 or good["first_divergence"] is not None:
            raise SystemExit(f"selfcheck: clean probe reported divergence: {good['first_divergence']}")
        bad_probe = tmp / "bad-probe.txt"
        write_probe_trace_from_expected(expected_path, bad_probe, force_step=1, force_len=0)
        bad = compare_expected(expected_path, bad_probe)
        first = bad["first_divergence"]
        if bad["divergence_count"] != 1 or not first:
            raise SystemExit(f"selfcheck: short probe not detected: {bad}")
        if (first["replay_index"], first["expected_len"], first["actual_len"], first["deficit"]) != (1, 1, 0, 1):
            raise SystemExit(f"selfcheck: wrong first divergence {first}")
        print(
            "selfcheck ok: word/space/backspace/forwarded-punctuation lengths [1, 1, 2, 1, 3], "
            "short probe detected at event 1"
        )
    return 0


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description="Replay a personal Win32 key capture against the TSF probe")
    ap.add_argument("--selfcheck", action="store_true", help="run on a synthetic capture and exit 0 on success")
    ap.add_argument("--capture", type=pathlib.Path, help="personal key capture (windows.trace)")
    ap.add_argument("--out-dir", type=pathlib.Path, help="directory for replay script/expected/meta")
    ap.add_argument("--session", default="last", help="last, first, or 0-based session index (default: last)")
    ap.add_argument("--speed", type=float, default=1.0, help="divide recorded gaps by this factor (default: 1)")
    ap.add_argument("--floor-ms", type=int, default=0, help="minimum delay per event in ms (default: 0)")
    ap.add_argument("--chords", choices=("skip", "replay"), default="skip")
    ap.add_argument("--non-text", choices=("skip", "replay"), default="replay")
    ap.add_argument("--toggle", choices=("skip", "replay"), default="skip")
    ap.add_argument("--ambiguous", choices=("auto", "text", "non-text"), default="auto")
    ap.add_argument("--compare-expected", type=pathlib.Path, help="expected.jsonl produced by build mode")
    ap.add_argument("--compare-probe", type=pathlib.Path, help="probe replay trace")
    ap.add_argument("--report-out", type=pathlib.Path, help="write compare result JSON here")
    args = ap.parse_args(argv)

    if args.selfcheck:
        return selfcheck()
    if args.compare_expected or args.compare_probe:
        if not args.compare_expected or not args.compare_probe:
            ap.error("--compare-expected and --compare-probe must be given together")
        result = compare_expected(args.compare_expected, args.compare_probe)
        if args.report_out:
            args.report_out.parent.mkdir(parents=True, exist_ok=True)
            args.report_out.write_text(json.dumps(result, ensure_ascii=True, indent=2) + "\n", encoding="ascii")
        print_compare(result)
        return 0 if result["divergence_count"] == 0 else 1
    if not args.capture or not args.out_dir:
        ap.error("--capture and --out-dir are required (or --compare-* or --selfcheck)")
    if args.speed <= 0:
        ap.error("--speed must be > 0")
    if args.floor_ms < 0:
        ap.error("--floor-ms must be >= 0")
    built = build_capture(
        args.capture, args.out_dir, session_selector=args.session, speed=args.speed,
        floor_ms=args.floor_ms, chords=args.chords, non_text=args.non_text, toggle=args.toggle, ambiguous=args.ambiguous,
    )
    meta = built["meta"]
    print(
        f"built: sessions={meta['sessions']} session_selected={meta['session_selected']} "
        f"session_events={meta['session_events']} replayed_events={meta['replayed_events']} "
        f"category_counts={meta['category_counts']} layout={meta['meta_layout']}"
    )
    print(f"script={built['script']}")
    print(f"expected={built['expected']}")
    print(f"meta={built['meta_path']}")
    if meta["skipped_state_events"]:
        print(f"warning: {meta['skipped_state_events']} skipped events carried commit/preedit state")
    return 0


if __name__ == "__main__":
    sys.exit(main())
