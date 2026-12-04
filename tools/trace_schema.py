#!/usr/bin/env python3
# SPDX-License-Identifier: LGPL-2.1-or-later
"""The personal key log's reader-side contract -- ONE home (docs/trace-spec.md).

Every tool that reads a capture imports this module, so three questions have one
answer instead of one answer per tool:

  * which fields exist, in which order, and which are required   (the tables)
  * what counts as a press, and what a key the engine declined is (analyze)
  * which lines are release echoes from a capture older than #359 (analyze)

Why it exists (issue #374, measured 2026-12-05): the press/declined split was
"the line has a `mode` field", which only IBus wrote -- so a real TSF or fcitx5
capture was reported as "0 presses" and an analysis that segments words by
`mode` silently saw nothing. The producers now write the same values (the shared
session), and this module is the reader half of that promise. A field added to a
producer without being added here is caught by ctest `trace-fixtures`, which
parses the C writer's field list and reads one fixture per platform.

The tables mirror docs/trace-spec.md's field tables. The document says why each
field exists; this file says what a tool may rely on.
"""
import pathlib
import re

# Meta fields, in the dialect's order (the order the C writer renders).
# (name, kind, when) -- `when` is the document's wording, kept short.
META_FIELDS = (
    ("platform", "str", "always"),
    ("layout", "str", "always: the hangul slot's id"),
    ("latin_layout", "str", "when the frontend has a latin slot"),
    ("data", "str", "when the engine's data directory is known"),
    ("case", "str", "always"),
    ("dialect", "str", "always"),
    ("started", "str", "when the sink has a clock"),
    ("engine", "str", "always"),
    ("source", "str", "optional provenance"),
    ("resumed", "true", "a re-opened session"),
)

# Event fields, in the dialect's order.
EVENT_FIELDS = (
    ("in", "object", "always: base, shift, mods, id"),
    ("char", "str", "when the adapter chose a readable character"),
    ("commit", "str", "always (empty when none)"),
    ("preedit", "str", "always (empty when none)"),
    ("judged", "str", "when the engine judged this key"),
    ("mode", "str", "when the layer's language is known"),
    ("lang", "true", "on the frontend's Han/Eng key"),
    ("t", "number", "when the sink has a session clock"),
    ("raw", "number", "diagnostic only"),
    ("consumed", "bool", "always"),
)

# What a log cannot be read without. `data` is in the list because a replay of
# the same keys against a different data directory is a different measurement
# (measured 2026-11-28: 18 flips in the log, 229 in a mismatched replay).
REQUIRED_META = ("platform", "layout", "data", "dialect")

# X11 keysyms whose press the engine carries as the low byte. A release is
# logged with the RAW keysym, so `0xff08` on a line whose press is `0x08` is the
# same key seen twice (issue #359 measured exactly this for BackSpace).
KEYSYM_TO_BASE = {0xFF08: 0x08, 0xFF09: 0x09, 0xFF0D: 0x0D, 0xFF1B: 0x1B, 0xFFFF: 0x7F}

# How far back a release may sit from its press. IBus delivered them one key
# apart in a real session (measured 2026-12-04: press(106), press(103),
# release(106), press(119), release(103)), so adjacency alone under-counts.
RELEASE_LOOKBACK = 4

HANGUL = "hangul"
LATIN = "latin"


def base_of(rec):
    """`in.base`, or None -- one accessor so the type stays one thing."""
    inner = rec.get("in")
    return inner.get("base") if isinstance(inner, dict) else None


def event_records(records):
    """Every line that is a key event (has an `in` object)."""
    return [r for r in records if isinstance(r.get("in"), dict)]


def looks_like_release(recent, rec):
    """The pre-#359 defect's signature, as narrowly as it can be stated.

    A release line carried no `mode` (the engine's release branch reached the
    sink through declined(), which set the mode to "none"), no output, and
    `consumed: false`; the press it belongs to carried a `mode` and the same
    `in.base` within RELEASE_LOOKBACK events. That window is what keeps a
    legitimate declined press (a bare modifier, a chord the application owns)
    from being mistaken for an echo, and it is why this stays a heuristic: a
    log written before #359 cannot prove which of two identical lines was the
    release, and a log written after it has neither.

    Current producers log no releases at all (the session returns before the
    line), so this only ever fires on a capture older than #359 -- which is
    exactly what it is for.
    """
    if "mode" in rec:
        return False
    if rec.get("consumed") not in (False, 0):
        return False
    if rec.get("commit") or rec.get("preedit"):
        return False
    base = base_of(rec)
    return any("mode" in p and base_of(p) == base for p in recent)


def analyze(records):
    """One record set -> the counts and sequences every reader agrees on.

    `presses` is ONE LINE PER PRESS, the dialect's rule; a release echo is not a
    press and is counted separately. `declined` is the ENGINE's answer for a
    press (`consumed: false`), not a class of key -- a press can be consumed and
    still be a press.

    A line without `consumed` (a producer that forgot it) still counts as a
    press and is reported in `no_consumed`, so the absence is visible instead of
    being read as a decline.
    """
    events = event_records(records)
    echoes, recent = [], []
    for rec in records:
        if not isinstance(rec.get("in"), dict):
            continue
        if looks_like_release(recent, rec):
            echoes.append(rec)
        recent = (recent + [rec])[-RELEASE_LOOKBACK:]

    # The same defect from the other side: a special key's release carries the
    # raw X11 keysym where its press carries the low byte, so adjacency cannot
    # pair them. A keysym line is an echo when the press it belongs to is in the
    # file at all.
    press_bases = {base_of(r) for r in events if "mode" in r}
    keysym_echoes = []
    for rec in events:
        base = base_of(rec)
        if base in KEYSYM_TO_BASE and KEYSYM_TO_BASE[base] in press_bases:
            keysym_echoes.append(rec)
    echo_set = {id(r) for r in echoes + keysym_echoes}

    real = [r for r in events if id(r) not in echo_set]
    return {
        "events": len(events),
        "presses": len(real),
        "declined": len([r for r in real if r.get("consumed") in (False, 0)]),
        "no_consumed": len([r for r in real if "consumed" not in r]),
        "judged": len([r for r in real if "judged" in r]),
        "release_echoes": len(echo_set),
        "modes": tuple(r["mode"] for r in real if r.get("mode") in (HANGUL, LATIN)),
        "judged_words": tuple(r["judged"] for r in real if r.get("judged") in (HANGUL, LATIN)),
    }


def check_meta(meta):
    """Problems with a meta object, in the reader's words (empty when fine)."""
    if not isinstance(meta, dict):
        return ["no meta line (line 1 must be the meta object)"]
    missing = [k for k in REQUIRED_META if k not in meta]
    return ["meta lacks " + ", ".join(missing)] if missing else []


def unknown_fields(rec, kind="event"):
    """Fields this reader does not know -- a producer/schema drift, not a value."""
    known = {name for name, _kind, _when in (META_FIELDS if kind == "meta" else EVENT_FIELDS)}
    return sorted(set(rec) - known)


# --------------------------------------------------------------------------
# The writer and this table must name the same fields in the same order. Parsed
# rather than generated: the writer stays readable C, and a drift fails a test
# instead of quietly changing what a reader sees (issue #374).
# --------------------------------------------------------------------------
ROOT = pathlib.Path(__file__).resolve().parent.parent
WRITER = ROOT / "frontends" / "common" / "trace" / "trace_dialect.c"

_FIELD_STRING = re.compile(r'field_string\(f, &first, "([a-z_]+)"')

# The event fields the writer renders with a literal (they are always present,
# so the comma and the quoting are written out): name -> the fragment as it
# appears in trace_dialect.c. Kept as the file's own bytes so a reworded writer
# fails here instead of silently losing a field.
_FIXED_META = {
    "resumed": r'\"resumed\":true',
}

_FIXED_EVENT = {
    "in": r'{\"in\":{\"base\":%u',
    "commit": r',\"commit\":',
    "preedit": r',\"preedit\":',
    "lang": r',\"lang\":true',
    "t": r',\"t\":%lld',
    "raw": r',\"raw\":%u',
    "consumed": r',\"consumed\":%s',
}


def writer_field_order(source=None):
    """(meta names, event names) as trace_dialect.c renders them, in order."""
    text = source if source is not None else WRITER.read_text(encoding="utf-8")
    try:
        meta_body = text.split("void hunmin_trace_write_meta", 1)[1].split(
            "void hunmin_trace_write_event", 1)[0]
        event_body = text.split("void hunmin_trace_write_event", 1)[1].split(
            "void hunmin_trace_write_flush", 1)[0]
    except IndexError:
        raise ValueError("trace_dialect.c: the writer functions are not where this "
                         "parser expects them; update tools/trace_schema.py")
    meta_pos = [(m.start(), m.group(1)) for m in _FIELD_STRING.finditer(meta_body)]
    for name, fragment in _FIXED_META.items():
        at = meta_body.find(fragment)
        if at >= 0:
            meta_pos.append((at, name))
    event_pos = [(m.start(), m.group(1)) for m in _FIELD_STRING.finditer(event_body)]
    for name, fragment in _FIXED_EVENT.items():
        at = event_body.find(fragment)
        if at >= 0:
            event_pos.append((at, name))
    return ([name for _at, name in sorted(meta_pos)],
            [name for _at, name in sorted(event_pos)])


def writer_problems(source=None):
    """Where the writer and the tables disagree (empty when they agree)."""
    meta, event = writer_field_order(source)
    problems = []
    want_meta = [name for name, _kind, _when in META_FIELDS]
    want_event = [name for name, _kind, _when in EVENT_FIELDS]
    if meta != want_meta:
        problems.append(f"meta order: writer {meta} vs schema {want_meta}")
    if event != want_event:
        problems.append(f"event order: writer {event} vs schema {want_event}")
    return problems


def main():
    """Print the contract and prove the writer agrees with it (dev aid)."""
    problems = writer_problems()
    for p in problems:
        print("FAIL", p)
    if problems:
        return 1
    print(f"ok  : {len(META_FIELDS)} meta field(s), {len(EVENT_FIELDS)} event "
          "field(s) -- writer and schema agree")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
