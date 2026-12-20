#!/usr/bin/env python3
# SPDX-License-Identifier: LGPL-2.1-or-later
"""time-attribution.py — where the time of a typing session went (issue #367).

WHAT THIS MEASURES. The maintainer's first result is the time to the final text
(docs/USABILITY-0.4-PLAN.md §2.1), and the plan's first step is to mine the log
that already exists (§3 step 1): of the time a person spent in an editor, how
much went to typing, to deleting, to correcting, to switching language, and to
waiting. This tool answers that from the two Android sinks (`e3.trace`,
`ui.trace`, docs/trace-spec.md "Personal key log" and docs/INPUT-COST.md) and
from any other pair written in that dialect.

WHAT IT DOES NOT DO. It does not decide whether a feature helped, and it does
not know what the person intended: every deletion cause below is a RULE over
the record, and the rules named as hypotheses in the plan (§2.3) stay
hypotheses here. It never writes, prints or returns typed text, a commit, a
preedit or a symbol entry: the report carries counts, durations, ratios, field
names and LINE NUMBERS, so it can be read outside the machine the log lives on
(§4). A gap before a text key cannot tell review from hesitation, so it is
reported as one class and the report says so.

THE UNIT. A session is a `meta` segment (the unit tools/input-cost.py scores).
Two sinks are paired by the shared session id (`meta.started`, KP27) when both
carry it; a capture from before KP27 has no id, and its segments are paired by
ORDINAL position, which is a hypothesis the report names. A session without a
per-record clock (`t`) cannot be time-attributed: it is counted, never guessed.

THE RULES.
  time          every gap between two consecutive presses is attributed to the
                class of the press that ENDS it (typing, deletion, retype after
                a delete run, mode switch, other), unless the gap is longer
                than the idle threshold, when it is idle. Reported at two
                thresholds so the reader sees how much the choice moves it.
  deletion run  consecutive `backspace` presses, classified from the
                COMPLETED text of the editor session (the maintainer's ruling,
                2026-12-18: the intent is read from the final sentence, so no
                span is marked by hand). The session text is rebuilt with
                tools/input-cost.py's reconstruct rule, named with the soft
                keyboard's Hangul layout (dubeolsik); a delete run is compared
                with the text retyped at that place before the text was next
                accepted (a commit with nothing composing, a forwarded space or
                Enter, or the end of the session):
    same-text retype    retyped equals deleted (NFC)
    typo-like           differs by at most the threshold (Levenshtein over
                        code points; reported at --distance, default 1 and 2)
    rewording           differs by more
    abandoned           nothing retyped before the boundary
    unknown             no final text, or the deleted/retyped text cannot be
                        recovered; counted, never guessed
    per class, also: inside the composing word / on committed text, and
    whether the run followed an engine `judged` rewrite.
  geometry      a press with a point is inside the keycap, on its seam (within
                --seam of an edge) or outside it; per outcome. A press that
                landed on a NEIGHBOUR'S keycap is recorded as that neighbour
                with outcome engine, so the record cannot show it.
  unanswered    a press whose outcome is forwarded or none, and whether a
                delete follows within the next N presses.
  delete actions one `ui: delete` record per configured delete unit/path
                (including swipe-left SYLLABLE, which has no ui:press record):
                chars removed, DELs sent, and whether a bare-consonant state
                was followed by a crossed (characters removed >= 2) or
                one-character action.

USAGE
  tools/time-attribution.py --engine e3.trace --ui ui.trace --out DIR
        [--idle-ms 5000 30000] [--seam 0.10] [--window 1 3 5] [--pair-ms 200]
        [--judge-window-ms 10000] [--distance 1 2]
  tools/time-attribution.py --selfcheck

Writes DIR/time-attribution.json and its meta.json beside it. Exit 0
measured, 2 no press record at all, 3 malformed input.
"""
from __future__ import annotations

import argparse
import bisect
import datetime
import hashlib
import json
import re
import statistics
import sys
import unicodedata
from pathlib import Path

DELETE_KEYS = ("backspace", "delete")
TEXT_KINDS = ("CHARACTER", "DIGIT")
MUST_REACH = ("CHARACTER", "DIGIT", "FUNCTION")   # kinds the adapter must answer
UNANSWERED = ("forwarded", "none")
# A composing word whose last position holds consonant(s) only: a syllable that
# is missing its vowel (the representative pattern of issue #397).
BARE_CONSONANT = re.compile(r"^([\uAC00-\uD7A3]+)([\u1100-\u1112\u3131-\u314E]+)$")


OUTCOMES = ("engine", "forwarded", "none", "ui")
# ------------------------------------------------------------------- reading
def read_jsonl(path: Path) -> list[tuple[int, dict]]:
    out: list[tuple[int, dict]] = []
    for n, line in enumerate(path.read_text(encoding="utf-8", errors="replace").splitlines(), 1):
        line = line.strip()
        if not line:
            continue
        try:
            out.append((n, json.loads(line)))
        except json.JSONDecodeError as e:
            raise SystemExit(f"FAIL: {path}:{n}: {e}")
    return out


def segments(records: list[tuple[int, dict]]) -> list[dict]:
    """Split at `meta` lines -> [{"meta": {}, "rows": [(line, rec)]}]."""
    out: list[dict] = []
    cur: dict | None = None
    for n, rec in records:
        if isinstance(rec.get("meta"), dict):
            cur = {"meta": rec["meta"], "rows": []}
            out.append(cur)
        elif cur is not None:
            cur["rows"].append((n, rec))
    return out


def is_press(rec: dict) -> bool:
    return rec.get("ui") in ("press", "tap")


def is_engine(rec: dict) -> bool:
    return isinstance(rec.get("in"), dict)


def _t(rec: dict):
    t = rec.get("t")
    return float(t) if isinstance(t, (int, float)) and not isinstance(t, bool) else None


def outcome_of(rec: dict) -> str:
    o = rec.get("outcome")
    return o if o in OUTCOMES else "unknown"


def pair_sessions(engine: list[dict], ui: list[dict]) -> tuple[list[dict], str]:
    """[(session id or None, ui segments, engine segments)], and how they were paired.

    Segments that carry `started` are grouped by it on both sides. Segments
    without one (a pre-KP27 capture) are paired by ordinal position among
    themselves, and only when the two counts agree -- otherwise a ui segment is
    kept alone rather than given an engine segment it may not belong to.
    """
    def group(segs: list[dict]) -> tuple[dict[str, list[dict]], list[dict]]:
        by: dict[str, list[dict]] = {}
        bare: list[dict] = []
        for s in segs:
            st = s["meta"].get("started")
            if st:
                by.setdefault(st, []).append(s)
            else:
                bare.append(s)
        return by, bare

    e_by, e_bare = group(engine)
    u_by, u_bare = group(ui)
    out: list[dict] = []
    how = []
    for st in list(u_by) + [s for s in e_by if s not in u_by]:
        out.append({"id": st, "ui": u_by.get(st, []), "engine": e_by.get(st, [])})
    if u_by or e_by:
        how.append("started")
    if len(u_bare) == len(e_bare):
        out.extend({"id": None, "ui": [u], "engine": [e]} for e, u in zip(e_bare, u_bare))
        if u_bare:
            how.append("ordinal")
    else:
        out.extend({"id": None, "ui": [u], "engine": []} for u in u_bare)
        out.extend({"id": None, "ui": [], "engine": [e]} for e in e_bare)
        if u_bare or e_bare:
            how.append("unpaired")
    return out, "+".join(how) or "none"


def classify(rec: dict) -> str:
    kind = str(rec.get("kind", ""))
    key = str(rec.get("key", "")).lower()
    if key in DELETE_KEYS:
        return "delete"
    if kind in TEXT_KINDS:
        return "text"
    if kind == "FUNCTION":
        return "function"
    if kind == "MODE":
        return "mode"
    return "ui"


def _median(values: list[float]):
    return statistics.median(values) if values else None


def _is_vowel_jamo(ch: str) -> bool:
    o = ord(ch)
    return 0x1161 <= o <= 0x1175 or 0x314F <= o <= 0x3163


def _added_a_vowel(before: str, after: str) -> bool:
    """The press raised the preedit's vowel count (a vowel key was taken)."""
    def vowels(s: str) -> int:
        return sum(1 for c in unicodedata.normalize("NFD", s) if _is_vowel_jamo(c))
    return vowels(after) > vowels(before)


# --------------------------------------------------------------- time split
def time_split(presses: list[dict], judged_press_idx: set[int], idle_ms: float,
               retype_idx: set[int]) -> dict:
    """Attribute every inter-press gap; a gap over idle_ms is idle."""
    by_class: dict[str, dict] = {}

    def add(cls: str, ms: float) -> None:
        c = by_class.setdefault(cls, {"gaps": 0, "ms": 0.0})
        c["gaps"] += 1
        c["ms"] += ms

    idle_gaps, idle_ms_total = 0, 0.0
    for i in range(1, len(presses)):
        gap = presses[i]["t"] - presses[i - 1]["t"]
        if gap <= 0:
            continue
        if gap > idle_ms:
            idle_gaps += 1
            idle_ms_total += gap
            continue
        cls = classify(presses[i]["rec"])
        if cls == "delete":
            cls = "deletion"
        elif cls == "mode":
            cls = "mode_switch_manual"
        elif i - 1 in judged_press_idx:
            cls = "mode_switch_auto"    # the key that ended a judged word
        elif cls == "text":
            cls = "correction_retype" if i in retype_idx else "input"
        add(cls, gap)
    active = sum(c["ms"] for c in by_class.values())
    span = presses[-1]["t"] - presses[0]["t"] if len(presses) > 1 else 0.0
    return {
        "idle_ms": idle_ms,
        "span_ms": span,
        "active_ms": active,
        "idle_gaps": idle_gaps,
        "idle_ms_total": idle_ms_total,
        "by_class": {k: {**v, "share_of_active": (v["ms"] / active) if active else 0.0}
                     for k, v in sorted(by_class.items())},
    }


# ----------------------------------------------------------- deletion causes
def _load_reconstruct():
    """tools/input-cost.py `reconstruct`, loaded from the same directory: the
    final text of a session is that function's answer, not a second rule."""
    import importlib.util
    here = Path(__file__).resolve().parent / "input-cost.py"
    spec = importlib.util.spec_from_file_location("hunmin_input_cost", here)
    if spec is None or spec.loader is None:
        raise SystemExit(f"FAIL: cannot load {here}")
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod.reconstruct  # type: ignore[no-any-return]


_RECONSTRUCT = _load_reconstruct()
# The layout the reconstruction is named with: the SOFT keyboard's fixed
# Hangul layout (KeypadModel.SOFT_HANGUL_LAYOUT), not the hardware sin3-p2.
# The reconstruct rule itself reads no layout; the layout is recorded because
# the KP25 ideal derived from the same text does (issue #405).
RECONSTRUCT_LAYOUT = "dubeolsik"


def deletion_runs(presses: list[dict]) -> list[list[int]]:
    runs: list[list[int]] = []
    cur: list[int] = []
    for i, p in enumerate(presses):
        if classify(p["rec"]) == "delete":
            cur.append(i)
        elif cur:
            runs.append(cur)
            cur = []
    if cur:
        runs.append(cur)
    return runs


def _is_typed_text(p: dict) -> bool:
    return classify(p["rec"]) == "text" and outcome_of(p["rec"]) == "engine"


def _text_before(presses: list[dict], start: int, n: int) -> list:
    out: list = []
    for i in range(start - 1, -1, -1):
        if len(out) == n:
            break
        if not _is_typed_text(presses[i]):
            break
        out.append(presses[i]["rec"].get("key"))
    return list(reversed(out))


def _text_after(presses: list[dict], start: int, n: int) -> tuple[list, set[int]]:
    out: list = []
    idx: set[int] = set()
    for i in range(start, len(presses)):
        if len(out) == n:
            break
        cls = classify(presses[i]["rec"])
        if cls in ("delete", "mode"):
            break
        if cls != "text":
            continue                      # a shift or page press does not end a retype
        if not _is_typed_text(presses[i]):
            break
        out.append(presses[i]["rec"].get("key"))
        idx.add(i)
    return out, idx


def _levenshtein(a: str, b: str) -> int:
    """Edit distance over CODE POINTS: one insert, delete or substitution costs 1."""
    if a == b:
        return 0
    if not a or not b:
        return len(a) + len(b)
    prev = list(range(len(b) + 1))
    for i, ca in enumerate(a, 1):
        cur = [i]
        for j, cb in enumerate(b, 1):
            cur.append(min(prev[j] + 1, cur[j - 1] + 1, prev[j - 1] + (ca != cb)))
        prev = cur
    return prev[-1]


def _nfc(s: str) -> str:
    return unicodedata.normalize("NFC", s)


def _nfd(s: str) -> str:
    return unicodedata.normalize("NFD", s)


def session_texts(presses: list[dict]) -> list[str] | None:
    """The editor's text after every press: committed text plus the composing word.

    The rule is tools/input-cost.py `reconstruct` applied step by step (a
    commit appends; a delete with no composition on screen before or after
    removes one committed character), so the last entry IS that function's
    result for the session. None when a record carries no preedit, which is a
    capture from before the press record: the text cannot be rebuilt from it.
    """
    texts = [""]
    field = ""
    prev_preedit: str | None = None
    for p in presses:
        rec = p["rec"]
        preedit = rec.get("preedit")
        if not isinstance(preedit, str):
            return None
        commit = rec.get("commit")
        if commit:
            field += commit
        if classify(rec) == "delete" and not preedit and not prev_preedit and field:
            field = field[:-1]
        texts.append(_nfc(field + preedit))
        prev_preedit = preedit
    return texts


def _removed(before: str, after: str) -> str | None:
    """What a delete took away: the tail `before` lost. NFC first (whole
    characters went); else in NFD, because one keystroke can remove a jamo of
    a syllable and change the rendered character (한 -> 하). None when `after`
    is not a prefix of `before` in either form: the editor changed the text
    somewhere else (a cursor move, a hardware key), and nothing is guessed."""
    if after == before:
        return ""
    if len(after) <= len(before) and before.startswith(after):
        return before[len(after):]
    fb, fa = _nfd(before), _nfd(after)
    if len(fa) <= len(fb) and fb.startswith(fa):
        return _nfc(fb[len(fa):])
    return None


def _is_boundary(rec: dict) -> bool:
    """A press that accepts the session's text so far: the engine delivered the
    word (a commit with nothing left composing) or the editor took a key of
    its own (space, Enter) with nothing composing."""
    if rec.get("preedit"):
        return False
    if rec.get("commit"):
        return True
    return outcome_of(rec) == "forwarded" and classify(rec) in ("function", "ui")


def classify_run(deleted: str | None, retyped: str | None, final_text: str,
                 threshold: int) -> tuple[str, int | None]:
    """(class, distance) for one delete run, or ("unknown", None).

    The maintainer's ruling (2026-12-18): the intent is read from the completed
    sentence, so nothing is asked of the person. Every class is a RULE over
    the record; "typo-like" and "rewording" are the same rule at two lines.
    """
    if not final_text.strip():
        return "unknown", None
    if deleted is None or retyped is None:
        return "unknown", None
    if not deleted:
        return "unknown", None          # the run removed nothing
    if not retyped:
        return "abandoned", None
    if retyped == deleted:
        return "same_text_retype", 0
    d = _levenshtein(retyped, deleted)
    return ("typo_like" if d <= threshold else "rewording"), d


CLASSES = ("same_text_retype", "typo_like", "rewording", "abandoned", "unknown")
# The two lines the maintainer chooses between (spec 2026-12-18): a run whose
# retyped text is this far from the deleted text is "typo-like".
DISTANCE_THRESHOLDS = [1, 2]
UNKNOWN_REASONS = ("session_final_text_empty", "session_text_not_rebuildable",
                   "deleted_text_unrecoverable", "retyped_text_unrecoverable",
                   "run_removed_nothing")


def deletion_causes(presses: list[dict], judged_times: list[float], judge_window_ms: float,
                    thresholds: list[int]) -> tuple[dict, set[int]]:
    runs = deletion_runs(presses)
    location = {"composing": 0, "committed_text": 0, "no_effect": 0, "unknown": 0}
    retype_idx: set[int] = set()
    deletes = 0
    texts = session_texts(presses)
    # the final text by the reconstruct function itself, not by this module's copy
    final_text = _RECONSTRUCT([{"commit": p["rec"].get("commit", ""),
                                "preedit": p["rec"].get("preedit", ""),
                                "key": p["rec"].get("key", ""), "char": ""}
                               for p in presses]) if texts is not None else ""
    consistent = texts is not None and _nfc(final_text) == texts[-1]

    per_delete_loc: list[str] = []
    field = ""
    prev_preedit: str | None = None
    for p in presses:
        rec = p["rec"]
        preedit = rec.get("preedit")
        if rec.get("commit") and isinstance(preedit, str):
            field += rec["commit"]
        loc = "unknown"
        if classify(rec) == "delete":
            deletes += 1
            if not isinstance(preedit, str):
                location["unknown"] += 1
            elif prev_preedit:
                location["composing"] += 1
                loc = "composing"
            elif not preedit and field:
                location["committed_text"] += 1
                field = field[:-1]
                loc = "committed_text"
            else:
                location["no_effect"] += 1
                loc = "no_effect"
        if isinstance(preedit, str):
            prev_preedit = preedit
        per_delete_loc.append(loc)

    # per run: what was deleted, what was retyped at that place before the
    # session's text was next accepted
    per_run = []
    unknown_reasons = {r: 0 for r in UNKNOWN_REASONS}
    for run in runs:
        t0 = _t(presses[run[0]]["rec"])
        judged = bool(judged_times and t0 is not None
                      and any(0 <= t0 - tj <= judge_window_ms for tj in judged_times))
        locs = {per_delete_loc[i] for i in run}
        if texts is None or not consistent:
            reason = "session_text_not_rebuildable"
        elif not final_text.strip():
            reason = "session_final_text_empty"
        else:
            reason = None
        deleted = retyped = None
        if reason is None and texts is not None:
            before, after = texts[run[0]], texts[run[-1] + 1]
            deleted = _removed(before, after)
            b = len(presses)
            for k in range(run[-1] + 1, len(presses)):
                if _is_boundary(presses[k]["rec"]):
                    b = k + 1
                    break
            # the state at the boundary minus the state right after the run is
            # what was typed at that place before the text was accepted. When a
            # LATER delete changed text before the boundary (so the boundary
            # state no longer extends the post-run state), the run is compared
            # with what stood there when the next delete run began.
            retyped = _removed(texts[b], after)
            if retyped is None:
                nxt = next((r2[0] for r2 in runs if r2[0] > run[-1]), None)
                if nxt is not None:
                    retyped = _removed(texts[nxt], after)
            if reason is None and deleted is None:
                reason = "deleted_text_unrecoverable"
            elif retyped is None:
                reason = "retyped_text_unrecoverable"
            elif not deleted:
                reason = "run_removed_nothing"
        if reason is not None:
            unknown_reasons[reason] += 1
        after_keys, idx = _text_after(presses, run[-1] + 1, len(run))
        retype_idx |= idx
        per_run.append({"run": run, "deleted": deleted, "retyped": retyped,
                        "reason": reason, "judged": judged, "locs": locs,
                        "deletes": len(run), "retyped_presses": len(after_keys)})

    def table(threshold: int) -> dict:
        rows = {c: {"runs": 0, "composing": 0, "committed": 0, "mixed_or_no_effect": 0,
                    "judged_reverts": 0} for c in CLASSES}
        changed: dict[str, list[float]] = {"typo_like": [], "rewording": []}
        distances: dict[str, int] = {}
        for r in per_run:
            if r["reason"] is not None:
                cls, d = "unknown", None
            else:
                assert r["deleted"] is not None and r["retyped"] is not None
                cls, d = classify_run(r["deleted"], r["retyped"], final_text, threshold)
            row = rows[cls]
            row["runs"] += 1
            locs = r["locs"] - {"no_effect"}
            if locs == {"composing"}:
                row["composing"] += 1
            elif locs == {"committed_text"}:
                row["committed"] += 1
            else:
                row["mixed_or_no_effect"] += 1
            row["judged_reverts"] += int(r["judged"])
            if d is not None and cls in changed:
                changed[cls].append(d / max(len(r["retyped"]), len(r["deleted"])))
                key = str(d) if d < 3 else ("3-5" if d <= 5 else "6+")
                distances[key] = distances.get(key, 0) + 1
        total = len(per_run)
        return {
            "classes": {c: {**v, "share_of_runs": (v["runs"] / total) if total else 0.0}
                        for c, v in rows.items()},
            "changed_share_of_characters": {
                c: {"runs": len(v), "median": _median(v), "mean": (sum(v) / len(v)) if v else None}
                for c, v in changed.items()},
            "distance_distribution_differing_runs": dict(sorted(distances.items())),
            "_changed_lists": changed,
        }

    return {
        "delete_presses": deletes,
        "runs": len(runs),
        "run_lengths": [len(r) for r in runs],
        "by_location": location,
        "judged_reverts": sum(1 for r in per_run if r["judged"]),
        "runs_measurable_for_judged": sum(1 for r in per_run if judged_times and _t(presses[r["run"][0]]["rec"]) is not None),
        "sessions_with_final_text": int(bool(final_text.strip())),
        "unknown_reasons": unknown_reasons,
        "by_threshold": {str(t): table(t) for t in thresholds},
    }, retype_idx


# ----------------------------------------------------------------- geometry
def geometry_class(rec: dict, seam: float) -> str:
    if not all(isinstance(rec.get(k), (int, float)) for k in ("x", "y", "w", "h")):
        return "no_point"
    x, y, w, h = float(rec["x"]), float(rec["y"]), float(rec["w"]), float(rec["h"])
    if w <= 0 or h <= 0:
        return "no_point"
    u, v = x / w, y / h
    if not (-1e-6 <= u <= 1 + 1e-6 and -1e-6 <= v <= 1 + 1e-6):
        return "outside_keycap"
    if min(u, 1 - u, v, 1 - v) < seam:
        return "seam"
    return "inside"


# ------------------------------------------------------------------- report
def analyse(engine_recs, ui_recs, idle_ms: list[int], seam: float, windows: list[int],
            pair_ms: float, judge_window_ms: float,
            distance_thresholds: list[int] | None = None) -> tuple[dict, list[dict]]:
    distance_thresholds = distance_thresholds or DISTANCE_THRESHOLDS
    paired, pairing = pair_sessions(segments(engine_recs), segments(ui_recs))

    inv = {
        "pairing": pairing,
        "sessions_total": len(paired),
        "sessions_with_presses": 0,
        "sessions_engine_events_only": 0,
        "sessions_empty": 0,
        "presses": 0,
        "presses_with_t": 0,
        "engine_events": 0,
        "engine_events_with_t": 0,
        "engine_events_with_judged": 0,
        "engine_events_in_sessions_without_presses": 0,
        "sessions_clocked": 0,
        "sessions_without_clock": 0,
        "sessions_with_started": 0,
        "started_min": None,
        "started_max": None,
        "monotonic_t_violations": 0,
    }
    kinds: dict[str, int] = {}
    outcomes: dict[str, dict[str, int]] = {}
    per_threshold: dict[str, dict] = {}
    for ms in idle_ms:
        per_threshold[str(ms)] = {
            "idle_ms": ms, "sessions": 0, "active_ms": 0.0, "idle_ms_total": 0.0,
            "span_ms": 0.0, "idle_gaps": 0, "by_class": {},
            "per_session_active_ms": [], "per_session_median_ms": {},
            "per_session_share": {},
        }
    run_lengths: list[int] = []
    del_total = {k: 0 for k in ("delete_presses", "runs", "composing", "committed_text",
                                "no_effect", "unknown", "judged_reverts",
                                "runs_measurable_for_judged", "sessions_with_final_text")}
    class_total = {str(t): {c: {"runs": 0, "composing": 0, "committed": 0,
                                "mixed_or_no_effect": 0, "judged_reverts": 0} for c in CLASSES}
                   for t in distance_thresholds}
    changed_shares = {str(t): {"typo_like": [], "rewording": []} for t in distance_thresholds}
    distances_total = {str(t): {} for t in distance_thresholds}
    candidates: list[dict] = []
    unknown_reasons_total = {r: 0 for r in UNKNOWN_REASONS}
    geo_all: dict[str, int] = {}
    geo_unanswered: dict[str, dict[str, int]] = {}
    geo_per_key: dict[str, dict[str, int]] = {}
    unanswered: dict[str, int] = {o: 0 for o in UNANSWERED}
    unanswered_non_delete: dict[str, int] = {o: 0 for o in UNANSWERED}
    del_after_non_delete: dict[str, dict[str, int]] = {o: {str(w): 0 for w in windows} for o in UNANSWERED}
    del_after: dict[str, dict[str, int]] = {o: {str(w): 0 for w in windows} for o in UNANSWERED}
    pattern = {"onsets_bare_consonant_after_syllables": 0, "incidents": 0,
               "of_which_two_or_more_syllables": 0,
               "of_which_an_unanswered_press_between_onset_and_reaction": 0}
    delete_action_records = 0
    delete_action_rows: dict[str, dict] = {}
    for sess in paired:
        ui_rows = [(n, r) for s in sess["ui"] for n, r in s["rows"] if is_press(r)]
        all_ui_rows = [(n, r) for s in sess["ui"] for n, r in s["rows"]]
        eng_rows = [(n, r) for s in sess["engine"] for n, r in s["rows"] if is_engine(r)]
        inv["engine_events"] += len(eng_rows)
        inv["engine_events_with_judged"] += sum(1 for _, r in eng_rows if "judged" in r)
        inv["engine_events_with_t"] += sum(1 for _, r in eng_rows if _t(r) is not None)
        if not ui_rows:
            if eng_rows:
                inv["sessions_engine_events_only"] += 1
                inv["engine_events_in_sessions_without_presses"] += len(eng_rows)
            else:
                inv["sessions_empty"] += 1
            continue
        inv["sessions_with_presses"] += 1
        if sess["id"]:
            inv["sessions_with_started"] += 1
            inv["started_min"] = sess["id"] if inv["started_min"] is None else min(inv["started_min"], sess["id"])
            inv["started_max"] = sess["id"] if inv["started_max"] is None else max(inv["started_max"], sess["id"])
        inv["presses"] += len(ui_rows)

        presses = [{"line": n, "rec": r, "t": _t(r)} for n, r in ui_rows]
        inv["presses_with_t"] += sum(1 for p in presses if p["t"] is not None)
        for p in presses:
            k = str(p["rec"].get("kind", ""))
            kinds[k] = kinds.get(k, 0) + 1
            o = outcome_of(p["rec"])
            outcomes.setdefault(o, {})
            outcomes[o][k] = outcomes[o].get(k, 0) + 1

        clocked = all(p["t"] is not None for p in presses)
        if clocked:
            inv["sessions_clocked"] += 1
            ts = [p["t"] for p in presses]
            inv["monotonic_t_violations"] += sum(1 for a, b in zip(ts, ts[1:]) if b < a)
            presses.sort(key=lambda p: p["t"])
        else:
            inv["sessions_without_clock"] += 1

        # the press whose engine answer carried a judgement: the closest press
        # within --pair-ms of the judged event. Without the clock: not known.
        judged_times: list[float] = []
        judged_press_idx: set[int] = set()
        if clocked:
            pt = [p["t"] for p in presses]
            for _, r in eng_rows:
                tj = _t(r)
                if tj is None or "judged" not in r:
                    continue
                judged_times.append(tj)
                j = bisect.bisect_left(pt, tj)
                near = [c for c in (j - 1, j) if 0 <= c < len(pt) and abs(pt[c] - tj) <= pair_ms]
                if near:
                    judged_press_idx.add(min(near, key=lambda c: abs(pt[c] - tj)))

        for p in presses:
            rec = p["rec"]
            g = geometry_class(rec, seam)
            geo_all[g] = geo_all.get(g, 0) + 1
            if outcome_of(rec) in UNANSWERED:
                o = outcome_of(rec)
                unanswered[o] += 1
                if classify(rec) != "delete":
                    unanswered_non_delete[o] += 1
                geo_unanswered.setdefault(o, {})
                geo_unanswered[o][g] = geo_unanswered[o].get(g, 0) + 1
                kd = geo_per_key.setdefault(str(rec.get("key")), {})
                kd[g] = kd.get(g, 0) + 1

        causes, retype_idx = deletion_causes(presses, judged_times, judge_window_ms,
                                             distance_thresholds)
        for k in del_total:
            if k in causes:
                del_total[k] += causes[k]
        for k in ("composing", "committed_text", "no_effect", "unknown"):
            del_total[k] += causes["by_location"][k]
        run_lengths.extend(causes["run_lengths"])
        for r, n in causes["unknown_reasons"].items():
            unknown_reasons_total[r] += n
        for t_key, tbl in causes["by_threshold"].items():
            for c, row in tbl["classes"].items():
                for col in class_total[t_key][c]:
                    class_total[t_key][c][col] += row[col]
            for c, vals in tbl["_changed_lists"].items():
                changed_shares[t_key][c].extend(vals)
            for k, n in tbl["distance_distribution_differing_runs"].items():
                distances_total[t_key][k] = distances_total[t_key].get(k, 0) + n

        if clocked and len(presses) >= 2:
            for ms in idle_ms:
                ts = time_split(presses, judged_press_idx, ms, retype_idx)
                agg = per_threshold[str(ms)]
                agg["sessions"] += 1
                agg["active_ms"] += ts["active_ms"]
                agg["idle_ms_total"] += ts["idle_ms_total"]
                agg["span_ms"] += ts["span_ms"]
                agg["idle_gaps"] += ts["idle_gaps"]
                agg["per_session_active_ms"].append(ts["active_ms"])
                for cls, v in ts["by_class"].items():
                    c = agg["by_class"].setdefault(cls, {"gaps": 0, "ms": 0.0})
                    c["gaps"] += v["gaps"]
                    c["ms"] += v["ms"]
                    agg["per_session_median_ms"].setdefault(cls, []).append(v["ms"])
                    agg["per_session_share"].setdefault(cls, []).append(v["share_of_active"])

        # #400 C: `ui:delete` is one delete ACTION in its configured unit. A
        # swipe-left delete has no ui:press record, so this is the only place
        # the capture shows what the SYLLABLE path did. The last ui:press
        # preedit before the action classifies the state it started from; a
        # delete clears that known state (a repeated swipe has no press record
        # between, so it is not guessed into another bare-consonant state).
        last_preedit: str | None = None
        last_press_t: float | None = None
        for n, r in all_ui_rows:
            ui_kind = r.get("ui")
            if ui_kind in ("press", "tap"):
                if isinstance(r.get("preedit"), str):
                    last_preedit = r["preedit"]
                rt = _t(r)
                if rt is not None:
                    last_press_t = rt
            elif ui_kind == "delete":
                unit = str(r.get("unit", ""))
                path = str(r.get("path", ""))
                key = f"{unit}/{path}"
                row = delete_action_rows.setdefault(key, {
                    "actions": 0, "chars_removed": {}, "dels_sent": {},
                    "last_char_jamo": {},
                    "after_bare_consonant_state": 0,
                    "crossed_after_bare_consonant_state": 0,
                    "stopped_after_one_after_bare_consonant_state": 0,
                    "crossed_without_bare_consonant_state": 0,
                    "delay_from_last_press_ms": [],
                })
                delete_action_records += 1
                row["actions"] += 1
                cb, ca = r.get("chars_before"), r.get("chars_after")
                removed = (cb - ca) if isinstance(cb, int) and isinstance(ca, int) else None
                if removed is not None:
                    b = str(removed) if removed <= 2 else "3+"
                    row["chars_removed"][b] = row["chars_removed"].get(b, 0) + 1
                ds = r.get("dels_sent")
                if isinstance(ds, int):
                    row["dels_sent"][str(ds)] = row["dels_sent"].get(str(ds), 0) + 1
                lj = r.get("last_char_jamo")
                if isinstance(lj, int):
                    row["last_char_jamo"][str(lj)] = row["last_char_jamo"].get(str(lj), 0) + 1
                bare = isinstance(last_preedit, str) and BARE_CONSONANT.match(last_preedit) is not None
                if bare:
                    row["after_bare_consonant_state"] += 1
                    if removed is not None and removed >= 2:
                        row["crossed_after_bare_consonant_state"] += 1
                    elif removed == 1:
                        row["stopped_after_one_after_bare_consonant_state"] += 1
                elif removed is not None and removed >= 2:
                    row["crossed_without_bare_consonant_state"] += 1
                rt = _t(r)
                if rt is not None and last_press_t is not None:
                    row["delay_from_last_press_ms"].append(rt - last_press_t)
                last_preedit = None     # the delete changed the display

        prev_preedit: str | None = None
        for i, p in enumerate(presses):
            rec = p["rec"]
            if outcome_of(rec) in UNANSWERED:
                for w in windows:
                    if any(classify(q["rec"]) == "delete" for q in presses[i + 1:i + 1 + w]):
                        del_after[outcome_of(rec)][str(w)] += 1
                if classify(rec) != "delete":
                    for w in windows:
                        if any(classify(q["rec"]) == "delete" for q in presses[i + 1:i + 1 + w]):
                            del_after_non_delete[outcome_of(rec)][str(w)] += 1
            post = rec.get("preedit")
            if (classify(rec) == "text" and outcome_of(rec) == "engine"
                    and isinstance(post, str) and isinstance(prev_preedit, str)
                    and BARE_CONSONANT.match(post) and not BARE_CONSONANT.match(prev_preedit)):
                # the state first appears here (a DELETE can also leave it, by
                # taking a syllable's vowel away; that is not a missing press)
                pattern["onsets_bare_consonant_after_syllables"] += 1
                m = BARE_CONSONANT.match(post)
                assert m is not None
                for k in range(i + 1, min(i + 7, len(presses))):
                    q = presses[k]
                    cls = classify(q["rec"])
                    reacted = cls == "delete" or (cls != "text" and q["rec"].get("commit"))
                    if reacted:
                        pattern["incidents"] += 1
                        if len(m.group(1)) >= 2:
                            pattern["of_which_two_or_more_syllables"] += 1
                        if any(outcome_of(x["rec"]) in UNANSWERED and classify(x["rec"]) != "delete"
                               for x in presses[i + 1:k + 1]):
                            pattern["of_which_an_unanswered_press_between_onset_and_reaction"] += 1
                        break
                    if cls == "text" and outcome_of(q["rec"]) == "engine" and _added_a_vowel(post, q["rec"].get("preedit") or ""):
                        break                  # the vowel arrived: typing, not an incident
            if isinstance(post, str):
                prev_preedit = post

    must = sum(v for k, v in kinds.items() if k in MUST_REACH)
    non_engine = {o: sum(v.values()) for o, v in outcomes.items() if o != "engine"}
    non_engine_total = sum(non_engine.values())
    for agg in per_threshold.values():
        active = agg["active_ms"]
        agg["by_class"] = {cls: {**v, "share_of_active": (v["ms"] / active) if active else 0.0}
                           for cls, v in sorted(agg["by_class"].items())}
        agg["per_session_median_ms"] = {c: _median(v) for c, v in sorted(agg["per_session_median_ms"].items())}
        agg["per_session_share"] = {c: _median(v) for c, v in sorted(agg["per_session_share"].items())}
        agg["per_session_active_median_ms"] = _median(agg["per_session_active_ms"])
        del agg["per_session_active_ms"]

    report = {
        "inventory": inv,
        "outcome": {
            "presses_by_kind": dict(sorted(kinds.items())),
            "presses_that_must_reach_the_adapter": must,
            "presses_with_outcome_field": sum(sum(v.values()) for o, v in outcomes.items() if o in OUTCOMES),
            "by_outcome": {o: {"presses": sum(v.values()), "by_kind": dict(sorted(v.items())),
                               "share_of_all_presses": (sum(v.values()) / inv["presses"]) if inv["presses"] else 0.0}
                           for o, v in sorted(outcomes.items())},
            "presses_without_engine_answer": non_engine_total,
            "share_of_presses_without_engine_answer": {
                o: (n / non_engine_total) if non_engine_total else 0.0 for o, n in non_engine.items()},
        },
        "time": {
            "thresholds_ms": idle_ms,
            "per_threshold": per_threshold,
            "sessions_without_clock": inv["sessions_without_clock"],
            "note": "a gap before a text key may be review or hesitation; the record cannot tell them apart, so they are one class (input)",
        },
        "deletions": {
            "delete_presses": del_total["delete_presses"],
            "runs": del_total["runs"],
            "reconstruct_layout": RECONSTRUCT_LAYOUT,
            "distance": "Levenshtein over code points (one insert, delete or substitution costs 1), between the deleted text and the text retyped at that place before the session's text was next accepted",
            "distance_thresholds": list(distance_thresholds),
            "by_threshold": {
                t: {
                    "classes": {c: {**row, "share_of_runs": (row["runs"] / del_total["runs"]) if del_total["runs"] else 0.0}
                                for c, row in sorted(class_total[t].items(), key=lambda kv: CLASSES.index(kv[0]))},
                    "changed_share_of_characters": {
                        c: {"runs": len(v), "median": _median(v), "mean": (sum(v) / len(v)) if v else None}
                        for c, v in changed_shares[t].items()},
                    "distance_distribution_differing_runs": dict(sorted(distances_total[t].items())),
                }
                for t in class_total},
            "by_location": {k: del_total[k] for k in ("composing", "committed_text", "no_effect", "unknown")},
            "judged_reverts": del_total["judged_reverts"],
            "runs_measurable_for_judged": del_total["runs_measurable_for_judged"],
            "sessions_with_final_text": del_total["sessions_with_final_text"],
            "unknown_reasons": unknown_reasons_total,
            "run_length_median_pooled": _median([float(x) for x in run_lengths]),
            "run_length_max": max(run_lengths) if run_lengths else 0,
            "rules": {
                "intent": "the maintainer's ruling (2026-12-18): the intent of a delete run is read from the completed sentence, so no span is marked by hand; each class is a rule over the record",
                "same_text_retype": "the text retyped at that place before the next boundary (a commit with nothing composing, a forwarded space/Enter, or the end of the session; or, if a later delete intervened, when the next delete run began) equals the deleted text (NFC)",
                "typo_like": "it differs from the deleted text by at most the threshold (edit distance over code points)",
                "rewording": "it differs by more than the threshold",
                "abandoned": "nothing was retyped before the boundary",
                "unknown": "the session has no final text, the session text cannot be rebuilt, or the deleted or retyped text is not recoverable from it; counted, never guessed",
                "location": "rule from the press record's preedit before the delete (composing) or its absence with committed text (committed_text)",
                "judged_reverts": "rule: the run starts within --judge-window-ms of an engine event carrying `judged`; 0 with no measurable run means the clock did not allow it",
            },
        },
        "geometry": {
            "seam_fraction": seam,
            "by_class_all_presses": dict(sorted(geo_all.items())),
            "by_outcome_without_engine_answer": {o: dict(sorted(v.items())) for o, v in sorted(geo_unanswered.items())},
            "per_key_without_engine_answer": {k: dict(sorted(v.items())) for k, v in sorted(geo_per_key.items())},
            "note": "a press on a neighbour's keycap is recorded as that neighbour with outcome engine; the record cannot show it, and `outside_keycap` can only appear if the recorder accepted a point beyond the key",
        },
        "delete_after_unanswered": {
            "windows_in_presses": windows,
            "unanswered_presses": unanswered,
            "followed_by_delete": del_after,
            "share": {o: {str(w): (n / unanswered[o]) if unanswered[o] else None
                           for w, n in del_after[o].items()} for o in del_after},
            "excluding_delete_keys": {
                "note": "a delete key forwarded to the editor is the editor's own delete, so it is not an unanswered press; this counts the rest",
                "unanswered_presses": unanswered_non_delete,
                "followed_by_delete": del_after_non_delete,
                "share": {o: {str(w): (n / unanswered_non_delete[o]) if unanswered_non_delete[o] else None
                               for w, n in del_after_non_delete[o].items()} for o in del_after_non_delete},
            },
        },
        "pattern_bare_consonant": {
            **pattern,
            "rule": "a text press first leaves a preedit of complete syllables followed by consonant jamo only, and a delete or a boundary follows before any press adds a vowel; a delete press that leaves that state is not an onset",
        },
        "delete_actions": {
            "records": delete_action_records,
            "by_unit_path": {
                key: {
                    **{k: v for k, v in row.items() if k != "delay_from_last_press_ms"},
                    "delay_from_last_press_median_ms": _median(row["delay_from_last_press_ms"]),
                    "delay_from_last_press_sum_ms": sum(row["delay_from_last_press_ms"]),
                }
                for key, row in sorted(delete_action_rows.items())
            },
            "rule": "from ui:delete records (one action per configured unit/path); after_bare_consonant_state = the nearest preceding ui:press left a preedit matching complete syllables + bare consonant jamo; crossed = chars_before - chars_after >= 2 in one action; stopped_after_one = 1",
            "note": "a swipe-left delete has no ui:press record; these records are what report the SYLLABLE path in a real capture",
        },
    }
    return report, []


# --------------------------------------------------------------- provenance
def sha256(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def provenance(engine: Path, ui: Path, args, extra: dict) -> dict:
    return {
        "tool": "tools/time-attribution.py",
        "source": {"engine": engine.name, "ui": ui.name},
        "source_sha256": {"engine": sha256(engine), "ui": sha256(ui)},
        "method": "meta segments paired by `started` where both sinks carry it (else by ordinal position among segments without one); every inter-press gap is attributed to the class of the press that ends it; delete runs are classified from the session text rebuilt with tools/input-cost.py's reconstruct rule, by comparing the deleted text with the text retyped at that place before the next boundary",
        "distance": "Levenshtein over code points (one insert, delete or substitution costs 1)",
        "distance_thresholds": list(getattr(args, "distance", None) or DISTANCE_THRESHOLDS),
        "reconstruct_layout": RECONSTRUCT_LAYOUT,
        "arguments": {"idle_ms": args.idle_ms, "seam": args.seam, "window": args.window,
                      "pair_ms": args.pair_ms, "judge_window_ms": args.judge_window_ms},
        "created": datetime.datetime.now(datetime.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ"),
        "excluded": ["segments without a press record (counted, not analysed)",
                     "gaps longer than the idle threshold (counted as idle, not attributed)",
                     "presses without a point (geometry only)"],
        "does_not_represent": [
            "the person's intent as observed: the five classes are rules over the completed text (docs/USABILITY-0.4-PLAN.md §2.3), and the typo-like/rewording line is the maintainer's choice between the reported thresholds",
            "review time as distinct from hesitation",
            "a press that landed on a neighbour's keycap",
            "time in a session without a per-record clock",
        ],
        "privacy": "no typed text is written: counts, ratios and distance distributions only",
        **extra,
    }


def write_outputs(out: Path, engine: Path, ui: Path, args) -> dict:
    report = analyse(read_jsonl(engine), read_jsonl(ui), args.idle_ms, args.seam,
                     args.window, args.pair_ms, args.judge_window_ms,
                     getattr(args, "distance", None))[0]
    out.mkdir(parents=True, exist_ok=True)
    (out / "time-attribution.json").write_text(
        json.dumps(report, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    (out / "time-attribution.meta.json").write_text(
        json.dumps(provenance(engine, ui, args, {"artefact": "time-attribution.json"}),
                   ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    return report


# ---------------------------------------------------------------- selfcheck
def _press(key, t=None, kind="CHARACTER", outcome="engine", preedit="", commit="",
           x=50.0, y=60.0):
    rec = {"ui": "press", "page": "TEXT", "key": key, "kind": kind, "x": x, "y": y,
           "w": 100, "h": 120, "outcome": outcome, "consumed": outcome == "engine",
           "commit": commit, "preedit": preedit}
    if t is not None:
        rec["t"] = t
    return rec


def _delete(unit, path, chars_before, chars_after, dels_sent, last_jamo, t=None):
    rec = {"ui": "delete", "unit": unit, "path": path,
           "chars_before": chars_before, "chars_after": chars_after,
           "dels_sent": dels_sent, "last_char_jamo": last_jamo}
    if t is not None:
        rec["t"] = t
    return rec


def _event(t, preedit, commit="", judged=False):
    rec = {"in": {"base": 100, "shift": 0, "mods": 0, "id": 0}, "char": "x", "commit": commit,
           "preedit": preedit, "consumed": True}
    if t is not None:
        rec["t"] = t
    if judged:
        rec["judged"] = "latin"
    return rec


def selfcheck() -> int:
    """One clocked session and one unclocked one, with answers fixed by hand."""
    gan, gun, han = "\uAC04", "\uAC00", "\u1106"     # 간, 가, ᄒ
    ga, gana, da, dal, dalg = "\uAC00", "\uAC00\uB098", "\uB2E4", "\uB2EC", "\uB2ED"
    # 거리: 달->닭 1, 차->카 1, 가나->다라 2, 마바->자차아 3 (the line between typo-like and rewording)
    ma, maba, ja, jacha, sa, ka, dara = ("\uB9C8", "\uB9C8\uBC14", "\uC790", "\uC790\uCC28\uC544",
                                         "\uC0AC", "\uCE74", "\uB2E4\uB77C")
    bare2 = "\uAC00\uAC04" + han                       # two syllables then a bare consonant
    s_presses = [
        _press("d", t=0, preedit="A"), _press("k", t=1000, preedit="AB"),
        _press("s", t=2000, preedit="ABC"), _press("u", t=3000, preedit="ABCD"),
        _press("backspace", t=4000, kind="FUNCTION", preedit="ABC"),
        _press("backspace", t=4100, kind="FUNCTION", preedit="AB"),
        _press("s", t=4200, preedit="ABS"), _press("u", t=4300, preedit="ABSU"),
        _press("space", t=5000, kind="FUNCTION", commit="X", preedit=""),
        _press("q", t=9000, preedit=gan + "\u1100"),
        _press("m", t=29000, outcome="none", preedit=gan + "\u1100", x=99.0),
        _press("backspace", t=29100, kind="FUNCTION", preedit=""),
    ]
    s_engine = [_event(1, "A"), _event(5001, "", "X", judged=True), _event(29001, "")]
    t_presses = [
        _press("d", preedit="\u1100"), _press("k", preedit=gan),
        _press("backspace", kind="FUNCTION", preedit="\u1100"),
        _press("f", preedit=bare2),
        _press("backspace", kind="FUNCTION", preedit=gan + "\u1100"),   # a delete leaves the state: not an onset
        _press("backspace", kind="FUNCTION", preedit=""),
    ]
    t_engine = [_event(None, "\u1100")]
    meta = lambda plat, started=None: {"meta": {"platform": plat, "case": "selfcheck",
                                                **({"started": started} if started else {})}}
    engine = [meta("android", "S"), *s_engine, meta("android"), *t_engine]
    ui = [meta("android-ui", "S"), *s_presses, meta("android-ui"), *t_presses]

    numbered = lambda recs: list(enumerate(recs, 1))   # what read_jsonl yields
    rep, _ = analyse(numbered(engine), numbered(ui), [5000, 30000], 0.10, [1, 3, 5], 200, 30000)
    inv = rep["inventory"]
    assert (inv["pairing"], inv["sessions_with_presses"], inv["sessions_clocked"],
            inv["sessions_without_clock"], inv["sessions_with_started"]) == \
        ("started+ordinal", 2, 1, 1, 1), inv
    assert (inv["presses"], inv["presses_with_t"], inv["engine_events"],
            inv["engine_events_with_judged"]) == (18, 12, 4, 1), inv
    assert inv["monotonic_t_violations"] == 0, inv

    out = rep["outcome"]
    assert out["presses_that_must_reach_the_adapter"] == 18, out
    assert out["by_outcome"]["none"]["presses"] == 1 and out["by_outcome"]["engine"]["presses"] == 17, out
    assert out["share_of_presses_without_engine_answer"] == {"none": 1.0}, out

    p5, p30 = rep["time"]["per_threshold"]["5000"], rep["time"]["per_threshold"]["30000"]
    assert (p5["sessions"], p5["idle_gaps"]) == (1, 1) and p30["idle_gaps"] == 0, (p5, p30)
    c5 = {k: v["ms"] for k, v in p5["by_class"].items()}
    assert c5 == {"input": 3000.0, "deletion": 1200.0, "correction_retype": 200.0,
                  "function": 700.0, "mode_switch_auto": 4000.0}, c5
    assert p5["active_ms"] == 9100.0 and p5["idle_ms_total"] == 20000.0, p5
    assert p5["by_class"]["deletion"]["share_of_active"] == 1200.0 / 9100.0, p5
    # at 30 s the same 20 s gap is attributed to the unanswered key that ends it
    assert p30["active_ms"] == 29100.0 and p30["by_class"]["input"]["ms"] == 23000.0, p30
    assert p30["per_session_active_median_ms"] == 29100.0, p30

    dl = rep["deletions"]
    assert (dl["delete_presses"], dl["runs"], dl["run_length_median_pooled"], dl["run_length_max"]) == (6, 4, 1.5, 2), dl      # run lengths 2,1,1,2
    # S+T carry no realistic commits, so their four runs read as one abandoned
    # (nothing retyped before the end of S) and three unknown (T has no final
    # text, S's first run is followed by a commit the fixture does not model);
    # the five classes are exercised by session U below.
    assert dl["runs"] == 4 and dl["sessions_with_final_text"] == 1, dl
    assert {c: v["runs"] for c, v in dl["by_threshold"]["1"]["classes"].items()} == \
        {"same_text_retype": 0, "typo_like": 0, "rewording": 0, "abandoned": 1, "unknown": 3}, dl
    assert dl["unknown_reasons"]["session_final_text_empty"] == 2, dl
    assert dl["unknown_reasons"]["retyped_text_unrecoverable"] == 1, dl
    assert "candidates" not in json.dumps(rep), "the span list was withdrawn"
    assert dl["by_location"] == {"composing": 6, "committed_text": 0, "no_effect": 0, "unknown": 0}, dl
    assert dl["judged_reverts"] == 1 and dl["runs_measurable_for_judged"] == 2, dl

    # Session U: one delete run per class, read from the completed text. The
    # preedits and commits are synthetic; only their lengths and what the
    # reconstruct rule makes of them matter.
    u = [
        _press("a", t=100000, preedit=ga), _press("b", t=101000, preedit=gana),
        _press("backspace", t=102000, kind="FUNCTION", preedit=ga),
        _press("backspace", t=103000, kind="FUNCTION", preedit=""),
        _press("a", t=104000, preedit=ga), _press("b", t=105000, preedit=gana),
        _press("space", t=106000, kind="FUNCTION", outcome="forwarded", commit=gana, preedit=""),
        _press("c", t=110000, preedit=da), _press("d", t=111000, preedit=dal),
        _press("backspace", t=112000, kind="FUNCTION", preedit=da),
        _press("e", t=113000, preedit=dalg),
        _press("space", t=114000, kind="FUNCTION", outcome="forwarded", commit=da + dalg, preedit=""),
        _press("f", t=120000, preedit=ma), _press("g", t=121000, preedit=maba),
        _press("backspace", t=122000, kind="FUNCTION", preedit=ma),
        _press("backspace", t=123000, kind="FUNCTION", preedit=""),
        _press("h", t=124000, preedit=ja), _press("i", t=125000, preedit=jacha),
        _press("enter", t=126000, kind="FUNCTION", outcome="forwarded", commit=jacha, preedit=""),
        _press("j", t=130000, preedit=sa),
        _press("backspace", t=131000, kind="FUNCTION", preedit=""),
        _press("haneng", t=135000, kind="MODE", outcome="ui", preedit=""),   # not a delete, not a boundary
        _press("backspace", t=140000, kind="FUNCTION", preedit=""),        # committed text
        _press("k", t=141000, preedit=ka),
        _press("space", t=142000, kind="FUNCTION", outcome="forwarded", commit=ka, preedit=""),
        _press("a", t=150000, preedit=ga), _press("b", t=151000, preedit=gana),
        _press("backspace", t=152000, kind="FUNCTION", preedit=ga),
        _press("backspace", t=153000, kind="FUNCTION", preedit=""),
        _press("l", t=154000, preedit=dara[:1]), _press("m", t=155000, preedit=dara),
        _press("enter", t=156000, kind="FUNCTION", outcome="forwarded", commit=dara, preedit=""),
    ]
    u_engine = [_event(121500, maba, judged=True)]     # the rewrite U's third run reverts
    rep_u, _ = analyse(numbered([meta("android", "U"), *u_engine]),
                       numbered([meta("android-ui", "U"), *u]),
                       [5000, 30000], 0.10, [1, 3, 5], 200, 1500)
    du = rep_u["deletions"]
    assert (du["runs"], du["sessions_with_final_text"]) == (6, 1), du
    one = {c: v["runs"] for c, v in du["by_threshold"]["1"]["classes"].items()}
    two = {c: v["runs"] for c, v in du["by_threshold"]["2"]["classes"].items()}
    assert one == {"same_text_retype": 1, "typo_like": 2, "rewording": 2, "abandoned": 1, "unknown": 0}, one
    # the run that retyped two different characters moves when the line moves
    assert two == {"same_text_retype": 1, "typo_like": 3, "rewording": 1, "abandoned": 1, "unknown": 0}, two
    cols = du["by_threshold"]["1"]["classes"]
    assert cols["typo_like"]["composing"] == 1 and cols["typo_like"]["committed"] == 1, cols
    assert cols["rewording"]["judged_reverts"] == 1 and du["judged_reverts"] == 1, cols
    assert cols["abandoned"]["composing"] == 1, cols
    assert sum(v["runs"] for v in cols.values()) == 6
    changed = du["by_threshold"]["1"]["changed_share_of_characters"]
    assert changed["typo_like"]["runs"] == 2 and changed["typo_like"]["median"] == 1.0, changed
    assert du["by_threshold"]["1"]["distance_distribution_differing_runs"] == {"1": 2, "2": 1, "3-5": 1}, du
    assert du["distance"].startswith("Levenshtein") and du["reconstruct_layout"] == "dubeolsik", du
    assert du["unknown_reasons"] == {r: 0 for r in UNKNOWN_REASONS}, du
    # a capture whose session text cannot be rebuilt is unknown, not guessed
    rep_v, _ = analyse(numbered([meta("android")]),
                       numbered([meta("android-ui"), {"ui": "tap", "key": "a", "kind": "CHARACTER"},
                                 {"ui": "tap", "key": "backspace", "kind": "FUNCTION"}]),
                       [5000], 0.10, [1], 200, 10000)
    assert rep_v["deletions"]["by_threshold"]["1"]["classes"]["unknown"]["runs"] == 1, rep_v["deletions"]
    assert rep_v["deletions"]["unknown_reasons"]["session_text_not_rebuildable"] == 1, rep_v["deletions"]

    geo = rep["geometry"]
    assert geo["by_class_all_presses"] == {"inside": 17, "seam": 1}, geo
    assert geo["by_outcome_without_engine_answer"] == {"none": {"seam": 1}}, geo
    assert geo["per_key_without_engine_answer"] == {"m": {"seam": 1}}, geo

    da = rep["delete_after_unanswered"]
    assert da["unanswered_presses"] == {"forwarded": 0, "none": 1}, da
    assert da["followed_by_delete"]["none"] == {"1": 1, "3": 1, "5": 1}, da
    assert da["excluding_delete_keys"]["unanswered_presses"] == {"forwarded": 0, "none": 1}, da
    assert da["excluding_delete_keys"]["followed_by_delete"]["none"] == {"1": 1, "3": 1, "5": 1}, da
    pat = rep["pattern_bare_consonant"]
    assert (pat["onsets_bare_consonant_after_syllables"], pat["incidents"],
            pat["of_which_two_or_more_syllables"],
            pat["of_which_an_unanswered_press_between_onset_and_reaction"]) == (2, 2, 1, 1), pat

    # #400 C: a SYLLABLE swipe has no ui:press record; ui:delete carries the
    # action, and the last press's preedit classifies what it started from.
    d_ui = [
        meta("android-ui", "D"),
        _press("s", t=1000, preedit="한"), _press("s", t=1200, preedit="한ㄴ"),
        _delete("syllable", "swipe_left", 2, 0, 2, 1, t=1500),
        _press("a", t=2000, preedit="가"), _press("b", t=2200, preedit="가ㄴ"),
        _delete("syllable", "swipe_left", 2, 1, 1, 1, t=2500),
        _press("g", t=3000, preedit="하"),
        _delete("syllable", "swipe_left", 1, 0, 1, 2, t=3300),
    ]
    rep_d, _ = analyse(numbered([meta("android", "D")]), numbered(d_ui),
                       [5000], 0.10, [1], 200, 10000)
    da = rep_d["delete_actions"]
    assert da["records"] == 3, da
    sl = da["by_unit_path"]["syllable/swipe_left"]
    assert (sl["actions"], sl["after_bare_consonant_state"],
            sl["crossed_after_bare_consonant_state"],
            sl["stopped_after_one_after_bare_consonant_state"],
            sl["crossed_without_bare_consonant_state"]) == (3, 2, 1, 1, 0), sl
    assert sl["chars_removed"] == {"1": 2, "2": 1}, sl
    assert sl["dels_sent"] == {"1": 2, "2": 1}, sl
    assert sl["delay_from_last_press_median_ms"] == 300.0, sl

    # a capture with no clock at all: counted, never guessed
    rep2, _ = analyse(numbered([meta("android"), _event(None, "A")]),
                      numbered([meta("android-ui"), *t_presses]), [5000], 0.10, [1], 200, 10000)
    assert rep2["inventory"]["sessions_without_clock"] == 1 and rep2["inventory"]["sessions_clocked"] == 0
    assert rep2["time"]["per_threshold"]["5000"]["sessions"] == 0, rep2["time"]
    assert rep2["deletions"]["judged_reverts"] == 0, rep2["deletions"]
    # a delete key forwarded to the editor is the editor's own delete: it is an
    # unanswered press by outcome, but not one that a delete "follows"
    u = [_press("x", outcome="forwarded"), _press("backspace", kind="FUNCTION", outcome="forwarded")]
    rep4, _ = analyse(numbered([meta("android")]), numbered([meta("android-ui"), *u]), [5000], 0.10, [1], 200, 10000)
    da4 = rep4["delete_after_unanswered"]
    assert da4["unanswered_presses"]["forwarded"] == 2, da4
    assert da4["excluding_delete_keys"]["unanswered_presses"]["forwarded"] == 1, da4
    assert da4["followed_by_delete"]["forwarded"] == {"1": 1} and da4["excluding_delete_keys"]["followed_by_delete"]["forwarded"] == {"1": 1}, da4
    # an unpaired sink (different segment counts) is reported, not forced together
    rep3, _ = analyse(numbered([meta("android"), _event(None, "A"), meta("android")]),
                      numbered([meta("android-ui"), *t_presses]), [5000], 0.10, [1], 200, 10000)
    assert rep3["inventory"]["pairing"] == "unpaired" and rep3["inventory"]["engine_events"] == 1

    import tempfile
    with tempfile.TemporaryDirectory() as d:
        d = Path(d)
        (d / "s.e3.trace").write_text("\n".join(json.dumps(x) for x in engine) + "\n", encoding="utf-8")
        (d / "s.ui.trace").write_text("\n".join(json.dumps(x) for x in ui) + "\n", encoding="utf-8")
        args = argparse.Namespace(idle_ms=[5000, 30000], seam=0.10, window=[1, 3, 5],
                                  pair_ms=200, judge_window_ms=30000)
        write_outputs(d / "out", d / "s.e3.trace", d / "s.ui.trace", args)
        for name in ("time-attribution.json", "time-attribution.meta.json"):
            assert (d / "out" / name).is_file(), name
        assert not (d / "out" / "candidates.jsonl").exists(), "the span list was withdrawn"
        text = "".join((d / "out" / n).read_text(encoding="utf-8") for n in
                       ("time-attribution.json",))
        for leaked in ("ABSU", "ABCD", "\uAC04\u1100"):
            assert leaked not in text, "the report leaked a preedit"
        meta = json.loads((d / "out" / "time-attribution.meta.json").read_text(encoding="utf-8"))
        assert meta["source_sha256"] and meta["distance"].startswith("Levenshtein") and meta["distance_thresholds"] == [1, 2]
    print("selfcheck: ok (clocked and unclocked sessions, two idle thresholds, "
          "the five deletion classes at two distance thresholds and their locations, judged reversion, geometry, "
          "delete-after-unanswered, the bare-consonant pattern, delete actions by unit/path, provenance, no span list, no text leaked)")
    return 0


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description=(__doc__ or "").split("\n\n")[0])
    ap.add_argument("--engine", help="the engine sink (e3.trace)")
    ap.add_argument("--ui", help="the ui sink (ui.trace)")
    ap.add_argument("--out", help="directory for the report and its meta.json")
    ap.add_argument("--idle-ms", type=int, nargs="+", default=[5000, 30000],
                    help="idle thresholds in ms; the split is reported at each (default 5000 30000)")
    ap.add_argument("--seam", type=float, default=0.10,
                    help="fraction of the keycap within which a press is on the seam (default 0.10)")
    ap.add_argument("--window", type=int, nargs="+", default=[1, 3, 5],
                    help="press counts for delete-after-unanswered (default 1 3 5)")
    ap.add_argument("--pair-ms", type=float, default=200.0,
                    help="how far a press may sit from the judged event it answers (default 200)")
    ap.add_argument("--judge-window-ms", type=float, default=10000.0,
                    help="a delete run within this time after a judged event is a judged reversion candidate (default 10000)")
    ap.add_argument("--distance", type=int, nargs="+", default=list(DISTANCE_THRESHOLDS),
                    help="edit distances (code points) counted as typo-like; the split is reported at each (default 1 2)")
    ap.add_argument("--selfcheck", action="store_true")
    args = ap.parse_args(argv)

    if args.selfcheck:
        return selfcheck()
    if not (args.engine and args.ui and args.out):
        ap.error("--engine, --ui and --out are required (or --selfcheck)")
    report = write_outputs(Path(args.out), Path(args.engine), Path(args.ui), args)
    inv = report["inventory"]
    if inv["presses"] == 0:
        print("time-attribution: no press record (the ui sink was off, or the capture "
              "predates the press record)", file=sys.stderr)
        return 2
    print(f"sessions        : {inv['sessions_with_presses']} with presses "
          f"({inv['sessions_without_clock']} without a clock), paired by {inv['pairing']}")
    print(f"presses         : {inv['presses']}   engine events: {inv['engine_events']}")
    for thr, agg in report["time"]["per_threshold"].items():
        print(f"idle > {thr:>6} ms: {agg['sessions']} session(s), active {agg['active_ms'] / 1000:.1f} s, "
              f"idle {agg['idle_ms_total'] / 1000:.1f} s")
        for cls, v in agg["by_class"].items():
            print(f"    {cls:20} {v['ms'] / 1000:8.1f} s  {v['share_of_active']:6.1%}  "
                  f"(per-session median {agg['per_session_median_ms'][cls] / 1000:.1f} s)")
    dl = report["deletions"]
    print(f"deletes         : {dl['delete_presses']} in {dl['runs']} run(s); reconstruct layout {dl['reconstruct_layout']}")
    for t, tbl in dl["by_threshold"].items():
        print(f"  typo-like at distance <= {t}:")
        for c, row in tbl["classes"].items():
            print(f"    {c:18} {row['runs']:5}  {row['share_of_runs']:6.1%}  composing {row['composing']:4}  "
                  f"committed {row['committed']:4}  after a judged rewrite {row['judged_reverts']:3}")
    print("  unknown reasons: " + ", ".join(f"{k} {v}" for k, v in dl["unknown_reasons"].items() if v))
    dacts = report["delete_actions"]
    if dacts["records"]:
        print(f"delete actions  : {dacts['records']} record(s) (ui:delete)")
        for key, row in dacts["by_unit_path"].items():
            print(f"    {key:16} actions {row['actions']:4}  after_bare {row['after_bare_consonant_state']:3}"
                  f"  crossed {row['crossed_after_bare_consonant_state']:3}"
                  f"  stopped_after_one {row['stopped_after_one_after_bare_consonant_state']:3}"
                  f"  removed {row['chars_removed']}  dels {row['dels_sent']}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
