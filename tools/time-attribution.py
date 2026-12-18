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
  deletion run  consecutive `backspace` presses.
    (a) same-keys retype   the key ids typed right before the run are typed
                            again, in order, right after it
    (b) different keys      other text keys follow the run
    (c) location            per delete: inside the composing word (a preedit
                            was on screen), committed text, or no effect
    (d) judged reversion    a run that starts shortly after an engine event
                            carrying `judged` (needs the clock on both sinks)
  candidates    every (a)/(b) run, by ui.trace line number, for a person to
                mark by intent later.
  geometry      a press with a point is inside the keycap, on its seam (within
                --seam of an edge) or outside it; per outcome. A press that
                landed on a NEIGHBOUR'S keycap is recorded as that neighbour
                with outcome engine, so the record cannot show it.
  unanswered    a press whose outcome is forwarded or none, and whether a
                delete follows within the next N presses.

USAGE
  tools/time-attribution.py --engine e3.trace --ui ui.trace --out DIR
        [--idle-ms 5000 30000] [--seam 0.10] [--window 1 3 5] [--pair-ms 200]
        [--judge-window-ms 10000]
  tools/time-attribution.py --selfcheck

Writes DIR/time-attribution.json, DIR/candidates.jsonl (line numbers only) and
a meta.json beside each. Exit 0 measured, 2 no press record at all, 3 malformed
input.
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


def deletion_causes(presses: list[dict], judged_times: list[float],
                    judge_window_ms: float) -> tuple[dict, list[dict], set[int]]:
    runs = deletion_runs(presses)
    causes = {"same_keys_retype": 0, "different_keys": 0, "no_retype": 0}
    location = {"composing": 0, "committed_text": 0, "no_effect": 0, "unknown": 0}
    candidates: list[dict] = []
    retype_idx: set[int] = set()
    field = ""            # the reconstruct rule of tools/input-cost.py
    prev_preedit: str | None = None
    deletes = 0

    for p in presses:
        rec = p["rec"]
        preedit = rec.get("preedit")
        if rec.get("commit") and isinstance(preedit, str):
            field += rec["commit"]
        if classify(rec) == "delete":
            deletes += 1
            if not isinstance(preedit, str):
                location["unknown"] += 1
            elif prev_preedit:
                location["composing"] += 1
            elif not preedit and field:
                location["committed_text"] += 1
                field = field[:-1]
            else:
                location["no_effect"] += 1
        if isinstance(preedit, str):
            prev_preedit = preedit

    judged_reverts, runs_measurable = 0, 0
    for run in runs:
        n = len(run)
        before = _text_before(presses, run[0], n)
        after, idx = _text_after(presses, run[-1] + 1, n)
        if after and len(after) == n and after == before:
            causes["same_keys_retype"] += 1
            cls = "same_keys_retype"
        elif after:
            causes["different_keys"] += 1
            cls = "different_keys"
        else:
            causes["no_retype"] += 1
            cls = "no_retype"
        retype_idx |= idx
        if cls != "no_retype":
            candidates.append({
                "ui_line_first": presses[run[0]]["line"],
                "ui_line_last": presses[run[-1]]["line"],
                "deletes": n,
                "retyped": len(after),
                "class": cls,
                "hypothesis": True,
            })
        t0 = _t(presses[run[0]]["rec"])
        if judged_times and t0 is not None:
            runs_measurable += 1
            if any(0 <= t0 - tj <= judge_window_ms for tj in judged_times):
                judged_reverts += 1

    return {
        "delete_presses": deletes,
        "runs": len(runs),
        "run_lengths": [len(r) for r in runs],
        "by_cause": causes,
        "by_location": location,
        "judged_reverts": judged_reverts,
        "runs_measurable_for_judged": runs_measurable,
    }, candidates, retype_idx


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
            pair_ms: float, judge_window_ms: float) -> tuple[dict, list[dict]]:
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
    del_total = {k: 0 for k in ("delete_presses", "runs", "same_keys_retype",
                                "different_keys", "no_retype", "composing",
                                "committed_text", "no_effect", "unknown",
                                "judged_reverts", "runs_measurable_for_judged")}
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
    candidates: list[dict] = []

    for sess in paired:
        ui_rows = [(n, r) for s in sess["ui"] for n, r in s["rows"] if is_press(r)]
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

        causes, cands, retype_idx = deletion_causes(presses, judged_times, judge_window_ms)
        del_total["delete_presses"] += causes["delete_presses"]
        del_total["runs"] += causes["runs"]
        for k in ("same_keys_retype", "different_keys", "no_retype"):
            del_total[k] += causes["by_cause"][k]
        for k in ("composing", "committed_text", "no_effect", "unknown"):
            del_total[k] += causes["by_location"][k]
        del_total["judged_reverts"] += causes["judged_reverts"]
        del_total["runs_measurable_for_judged"] += causes["runs_measurable_for_judged"]
        run_lengths.extend(causes["run_lengths"])
        candidates.extend(cands)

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
            "by_cause": {k: del_total[k] for k in ("same_keys_retype", "different_keys", "no_retype")},
            "by_location": {k: del_total[k] for k in ("composing", "committed_text", "no_effect", "unknown")},
            "judged_reverts": del_total["judged_reverts"],
            "runs_measurable_for_judged": del_total["runs_measurable_for_judged"],
            "run_length_median_pooled": _median([float(x) for x in run_lengths]),
            "run_length_max": max(run_lengths) if run_lengths else 0,
            "rules": {
                "same_keys_retype": "hypothesis (docs/USABILITY-0.4-PLAN.md §2.3): the n text keys before the run are the n text keys after it",
                "different_keys": "rule: text keys other than the deleted ones follow the run (correction or rewording; the two are not separated)",
                "location": "rule from the press record's preedit before the delete (composing) or its absence with committed text (committed_text)",
                "judged_reverts": "rule: the run starts within --judge-window-ms of an engine event carrying `judged`; null means the clock did not allow it",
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
        "candidate_count": len(candidates),
    }
    return report, candidates


# --------------------------------------------------------------- provenance
def sha256(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def provenance(engine: Path, ui: Path, args, extra: dict) -> dict:
    return {
        "tool": "tools/time-attribution.py",
        "source": {"engine": engine.name, "ui": ui.name},
        "source_sha256": {"engine": sha256(engine), "ui": sha256(ui)},
        "method": "meta segments paired by `started` where both sinks carry it (else by ordinal position among segments without one); every inter-press gap is attributed to the class of the press that ends it; delete runs are classified by the key ids typed before and after",
        "arguments": {"idle_ms": args.idle_ms, "seam": args.seam, "window": args.window,
                      "pair_ms": args.pair_ms, "judge_window_ms": args.judge_window_ms},
        "created": datetime.datetime.now(datetime.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ"),
        "excluded": ["segments without a press record (counted, not analysed)",
                     "gaps longer than the idle threshold (counted as idle, not attributed)",
                     "presses without a point (geometry only)"],
        "does_not_represent": [
            "the person's intent: every deletion cause is a rule over the record (docs/USABILITY-0.4-PLAN.md §2.3), not an observation",
            "review time as distinct from hesitation",
            "a press that landed on a neighbour's keycap",
            "time in a session without a per-record clock",
        ],
        "privacy": "no typed text is written; candidates carry ui.trace line numbers only",
        **extra,
    }


def write_outputs(out: Path, engine: Path, ui: Path, args) -> tuple[dict, list[dict]]:
    report, candidates = analyse(read_jsonl(engine), read_jsonl(ui), args.idle_ms, args.seam,
                                 args.window, args.pair_ms, args.judge_window_ms)
    out.mkdir(parents=True, exist_ok=True)
    (out / "time-attribution.json").write_text(
        json.dumps(report, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    (out / "time-attribution.meta.json").write_text(
        json.dumps(provenance(engine, ui, args, {"artefact": "time-attribution.json"}),
                   ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    (out / "candidates.jsonl").write_text(
        "".join(json.dumps(c) + "\n" for c in candidates), encoding="utf-8")
    (out / "candidates.meta.json").write_text(
        json.dumps(provenance(engine, ui, args, {
            "artefact": "candidates.jsonl", "candidate_count": len(candidates),
            "method": "delete runs followed by text keys, one line per run, ui.trace line numbers only",
        }), ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    return report, candidates


# ---------------------------------------------------------------- selfcheck
def _press(key, t=None, kind="CHARACTER", outcome="engine", preedit="", commit="",
           x=50.0, y=60.0):
    rec = {"ui": "press", "page": "TEXT", "key": key, "kind": kind, "x": x, "y": y,
           "w": 100, "h": 120, "outcome": outcome, "consumed": outcome == "engine",
           "commit": commit, "preedit": preedit}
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
    rep, cands = analyse(numbered(engine), numbered(ui), [5000, 30000], 0.10, [1, 3, 5], 200, 30000)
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
    assert dl["by_cause"] == {"same_keys_retype": 1, "different_keys": 1, "no_retype": 2}, dl
    assert dl["by_location"] == {"composing": 6, "committed_text": 0, "no_effect": 0, "unknown": 0}, dl
    assert dl["judged_reverts"] == 1 and dl["runs_measurable_for_judged"] == 2, dl
    assert len(cands) == 2 and {c["class"] for c in cands} == {"same_keys_retype", "different_keys"}, cands
    assert all(set(c) == {"ui_line_first", "ui_line_last", "deletes", "retyped", "class", "hypothesis"}
               for c in cands), cands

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
        _, written = write_outputs(d / "out", d / "s.e3.trace", d / "s.ui.trace", args)
        for name in ("time-attribution.json", "time-attribution.meta.json",
                     "candidates.jsonl", "candidates.meta.json"):
            assert (d / "out" / name).is_file(), name
        text = "".join((d / "out" / n).read_text(encoding="utf-8") for n in
                       ("time-attribution.json", "candidates.jsonl"))
        for leaked in ("ABSU", "ABCD", "\uAC04\u1100"):
            assert leaked not in text, "the report leaked a preedit"
        assert json.loads((d / "out" / "time-attribution.meta.json").read_text(encoding="utf-8"))["source_sha256"]
        assert len(written) == 2
    print("selfcheck: ok (clocked and unclocked sessions, two idle thresholds, "
          "deletion causes and locations, judged reversion, geometry, "
          "delete-after-unanswered, the bare-consonant pattern, provenance, no text leaked)")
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
    ap.add_argument("--selfcheck", action="store_true")
    args = ap.parse_args(argv)

    if args.selfcheck:
        return selfcheck()
    if not (args.engine and args.ui and args.out):
        ap.error("--engine, --ui and --out are required (or --selfcheck)")
    report, _ = write_outputs(Path(args.out), Path(args.engine), Path(args.ui), args)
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
    cause = dl["by_cause"]
    print(f"deletes         : {dl['delete_presses']} in {dl['runs']} run(s); "
          f"same-keys retype {cause['same_keys_retype']}, different keys {cause['different_keys']}, "
          f"no retype {cause['no_retype']}")
    print(f"candidates      : {report['candidate_count']} delete run(s) listed by line number")
    return 0


if __name__ == "__main__":
    sys.exit(main())
