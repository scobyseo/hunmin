#!/usr/bin/env python3
# SPDX-License-Identifier: LGPL-2.1-or-later
"""Structural checks for the frontend adapters.

Every failing rule here corresponds to an invariant in docs/DESIGN-FRONTEND.md
Part B §5. Those invariants are the ones tier D1 does *not* cover -- mutation
testing showed that dropping the commit/flush split, or the caps option, still
builds and still passes engine-d1-fcitx5. This script is the only guard on them.

I8 is deliberately different: FE11 (docs/SPEC-FRONTEND.md#§FE11, amended
2026-12-24, #490) makes design ownership the constraint, not a line-count
budget. I8 reports adapter code-LOC as an advisory review signal and never
fails solely on the count; the ownership audit is a review matter, not a number.

Advisory, not a formatter: it reads source and reports violations.
"""
import pathlib
import re
import sys
try:  # issue #272 phase 2: one ROOT derivation, with a file-relative fallback
    from _common import ROOT as _COMMON_ROOT
except ImportError:  # run from outside tools/: derive from this file
    _COMMON_ROOT = __import__("pathlib").Path(__file__).resolve().parent.parent

ENGINE = _COMMON_ROOT / "frontends/fcitx5/src/hunminadapter.cpp"
failures: list[str] = []


def check(label: str, ok: bool, detail: str = "") -> None:
    print(f"{'ok  ' if ok else 'FAIL'}: {label}{' -- ' + detail if detail else ''}")
    if not ok:
        failures.append(label)


def signal(label: str, detail: str = "") -> None:
    """Report an advisory measurement; printed for review, never a failure."""
    print(f"info: {label}{' -- ' + detail if detail else ''}")


def strip_comments(src: str) -> str:
    src = re.sub(r"/\*.*?\*/", "", src, flags=re.S)
    return re.sub(r"//[^\n]*", "", src)


def between(src: str, start: str, end: str) -> str:
    i = src.find(start)
    if i < 0:
        return ""
    j = src.find(end, i)
    return src[i:j if j > 0 else len(src)]


def main() -> int:
    if not ENGINE.is_file():
        print(f"missing {ENGINE}")
        return 1
    raw = ENGINE.read_text()
    code = strip_comments(raw)

    # I1/I2/I3 -- the feed block.
    #
    # Since issue #128 the adapter drives the shared buffered/syllable layer
    # (hunmin_buffered_preedit_*), so the block no longer reads the engine's
    # commit itself: it hands the key to the layer and renders what it is
    # given. The invariants it must keep are the same ones -- one delivery
    # point for committed text, one boundary, one place that answers
    # consumption.
    block = between(code, "hunmin_key_event ev{}", "void reset()")
    if not block:
        check("feed block located", False, "anchor text changed")
        return 1
    check("I3 exactly one commit delivery", block.count("commitString(") == 1,
          f"found {block.count('commitString(')}")
    check("I3 the delivered text is the layer's answer",
          "out.commit" in block,
          "a second read of the engine's destructive commit is how text is lost")
    check("I3 exactly one layer feed", block.count("hunmin_buffered_preedit_process_key(") == 1,
          f"found {block.count('hunmin_buffered_preedit_process_key(')}")
    check("I1 exactly one flush", block.count("flush();") == 1,
          f"found {block.count('flush();')}")
    # The boundary used to be an `else` on the engine's answer; since #128 it is
    # the layer's classified action, which is the point of the shared rule.
    check("I1 the boundary comes from the classifier",
          "HUNMIN_KEY_BOUNDARY_PASS" in block and "hunmin_buffered_preedit_classify(" in block,
          "the chord/unmapped boundary must be the layer's answer, not re-derived here")
    check("I2 exactly one commitString", block.count("commitString(") == 1,
          f"found {block.count('commitString(')}")

    # The candidate switch consumes its own keys (one filterAndAccept per key it
    # routes), so the feed tail -- everything from the consumption gate onwards --
    # is where "exactly one, gated on the answer" applies.
    #
    # The anchor is `if (used) {`, not `if (!used) {`: the declined-key branch
    # existed only to hand the word to the ReqMode8 detector, and the detector retired
    # on 2026-11-01 (issue #164) -- the engine now judges and the adapter acts on
    # its answer. The rule the two checks below assert is unchanged: the key the
    # engine declined reaches the client, and filterAndAccept appears once, in
    # the branch where `used` is true.
    tail = block[block.find("if (used) {"):]
    if not tail:
        tail = block[block.find("updateUI();"):]
    # I3: filterAndAccept belongs to the branch where the engine consumed the
    # key. Returning false is how space, backspace and unmapped keys reach the
    # client, and F9 does not need an exception -- it is intercepted above the
    # printable-ASCII test, on candidates, so `used` is never consulted.
    check("I3 filterAndAccept exactly once", tail.count("filterAndAccept();") == 1,
          f"found {tail.count('filterAndAccept();')}")
    check("I3 filterAndAccept gated on used", "if (used) {" in tail,
          "a key the engine declined must reach the client")
    # I9/I4 -- the modifier vocabulary is mapped into the shared event, and
    # Shift is not a chord. Both rules used to be re-derived in this file with
    # their own local mask; since #128 they are the layer's (tier A
    # engine-key-rule asserts the precedence), so what is checked here is that
    # the adapter maps faithfully and does not smuggle Shift into the chord set.
    mask = between(code, "const KeyStates states = keyEvent.key().states();", "ev.candidates_open")
    check("I4 modifier mapping located", bool(mask))
    if mask:
        check("I4 Shift absent from the chord bits",
              "HUNMIN_MOD_SHIFT" not in mask,
              "Shift selects a layout row; a chord bit would swallow it")
        check("I9 chord bits are the shared ones",
              "HUNMIN_MOD_CTRL" in mask and "HUNMIN_MOD_ALT" in mask and "HUNMIN_MOD_GUI" in mask,
              "the chord set must be the layer's vocabulary, not a local copy")

    # I5 -- caps must be handed to the engine
    check("I5 caps option is set", 'hunmin_buffered_preedit_set_option(preedit_, "caps"' in code)
    check("I5 caps driven by CapsLock key state",
          "test(KeyState::CapsLock)" in code)

    # I7 -- the per-item profile layout must win over the addon default.
    # Checking this structurally catches ignoring the resolved layout even
    # though the two paths look identical once the override is discarded.
    check("I7 per-item layout is consulted",
          "layout.empty() ? *engine_->config().hangulLayout : layout" in code)
    check("I7 layout reaches the engine entry point",
          "state->keyEvent(layoutFor(entry)" in code
          and "std::string HunminAdapter::layoutFor(const InputMethodEntry &entry)" in code)

    # I6 -- the composing state is owned in exactly one place. It used to be
    # the hunmin_ic; since #128 it is the shared layer handle, and the defect
    # this guards (a second owner, so two code paths compose the same keys) is
    # unchanged.
    #
    # A handle is HELD when it is a member (`preedit_`), and only those count:
    # the settings row (issue #176) has to ask the engine for its key before the
    # first key press, and the binding lives on a layer, so it builds a throwaway
    # one (`probe`) long enough to ask `special_chord()` and frees it. That layer
    # never processes a key -- it is a read, not a second owner -- and counting it
    # here would make the invariant demand a literal chord in the addon instead,
    # which is the thing ReqMode13 forbids.
    decl = [ln for ln in code.splitlines() if "hunmin_buffered_preedit *" in ln and "=" in ln]
    held = [ln for ln in decl if re.search(r"hunmin_buffered_preedit \*\w+_", ln)]
    check("I6 exactly one layer handle", len(held) == 1,
          "; ".join(ln.strip()[:60] for ln in decl))

    # I9 -- the Hanja window must not touch surrounding text.
    #
    # PLAN.md's P3 note records this from the fcitx5 wiki Q&A: many clients do
    # not implement it at all (XIM clients, SDL, terminals) and it is buggy in
    # browsers and embedded terminals, so relying on it is worse than working
    # without it. Hangul upstream uses it only for *temporary* Hanja mode.
    #
    # This is the one PLAN invariant with no runtime symptom: an adapter that
    # read or rewrote surrounding text would still type correctly, just less
    # portably, so no tier-A/D test could see it. It is enforced structurally.
    # Against `code`, not `raw`: hunminadapter.cpp has a comment saying the adapter
    # deliberately avoids deleteSurroundingText, and a prose mention of the
    # forbidden call must not fail the check that forbids it.
    # FE22 allows selection access ONLY on the reverse path behind
    # CapabilityFlag::SurroundingText; surrounding-text APIs on the forward path
    # remain forbidden.
    check("I9 adapter never reads surrounding text (`getSurroundingText`) or moves the cursor (`setCursorPos`)",
          not re.search(r"getSurroundingText|setCursorPos", code),
          "PLAN.md P3: the F9 forward flow must not depend on surrounding text")
    # ...and the forward candidates must come from the engine's own preedit, so
    # no path by which client text could reach the forward lookup. The reverse
    # branch starts only after the capability test.
    cand = between(code, "bool openCandidates()", "void updateCandidateList")
    cap_at = cand.find("CapabilityFlag::SurroundingText")
    cand_forward = cand[:cap_at] if cap_at >= 0 else cand
    # FE21 (#301/#303): the core conversion session's begin is the round's
    # lookup -- it carries the span each candidate covers, which the exact
    # lookup cannot.
    check("I9 forward candidates are looked up from the composing text only",
          bool(cand_forward and "hunmin_buffered_preedit_display" in cand_forward
               and "hunmin_candidate_frontend_hanja_begin_conversion" in cand_forward
               and not re.search(r"surrounding|deleteSurrounding", cand_forward, re.I)),
          "openCandidates() must read the layer's display string before the FE22 gate")
    check("I9 reverse selection lookup is capability-gated",
          bool(cand and cap_at >= 0
               and "capabilityFlags().test(CapabilityFlag::SurroundingText)" in cand
               and "hunmin_suggest_reverse" in cand),
          "FE22 openCandidates must require CapabilityFlag::SurroundingText")
    # Choosing a forward candidate replaces the composition; it must not
    # re-insert text behind it. The reverse branch (FE22) is explicitly
    # capability-gated, re-reads the selection and only deletes that selection.
    commit = between(code, "void commitCandidate(", "bool conversionActive()")
    forward_commit_at = commit.find("hunmin_buffered_preedit_reset(preedit_)")
    forward_commit = commit[forward_commit_at:] if forward_commit_at >= 0 else ""
    check("I9 choosing a forward candidate does not re-insert text",
          bool(forward_commit and "commitString(shown.c_str())" in forward_commit
               and not re.search(r"deleteSurrounding|setCursorPos|Surrounding", forward_commit)),
          "commitCandidate() commits and resets on the forward path, no re-insertion")
    check("I9 reverse selection replacement is capability-gated and selection-scoped",
          bool(commit and "if (candidateReverse_)" in commit
               and "CapabilityFlag::SurroundingText" in commit
               and "deleteSurroundingText(" in commit
               and "surroundingText()" in commit),
          "FE22 commitCandidate must re-check capability and replace only the selection")

    # I8 -- adapter code-LOC is an advisory signal, NOT a pass/fail budget.
    #
    # FE11 was redesigned by the maintainer's 2026-12-24 direction (#490):
    # design ownership is the constraint (docs/SPEC-FRONTEND.md#§FE11,
    # docs/DESIGN-FRONTEND.md#§11, docs/architecture.md#§2). Counting code
    # lines (comments and blanks excluded) across the adapter-owned translation
    # units still gives review a signal that shared logic may have leaked into
    # an adapter; it never fails solely on the count. The former ~700 -> 1000
    # budget (#322) is history. Moving code to an uncounted directory does not
    # satisfy FE11 unless the duplication is removed; that is a review fact,
    # not something a LOC threshold can prove.
    counted = 0
    parts = {}
    for name in ("hunminadapter.cpp", "hunminadapter.h", "config.h"):
        f = ENGINE.with_name(name)
        if not f.exists():
            continue
        n = len([ln for ln in strip_comments(f.read_text()).splitlines() if ln.strip()])
        counted += n
        parts[name] = n
    signal("I8 fcitx5 adapter code LOC (advisory signal; never a fail line)",
           f"{counted} code LOC across " + ", ".join(f"{k}={v}" for k, v in parts.items())
           + " -- FE11 ownership boundary is the requirement; a high count cues review for shared logic, not a pass/fail")

    # I11 -- the layout picker's list comes from the core, and the picker keeps
    # it. AGENTS.md rule 1 ("layouts are data, never code") holds at the UI
    # boundary too: a picker whose ids are written out in hunminadapter.{h,cpp} is a
    # second place to edit per layout, and the place a reader looks first.
    #
    # Bound to the loop's own variables inside refreshLayoutList(), because the
    # two looser forms were measured surviving mutation: checking that the two
    # core identifiers appear anywhere in the file pair passed against an empty
    # setLayouts, and checking that *some* assignment exists passed against a
    # hardcoded count that kept the call alive on a `dummy`.
    #
    # Still a grep, with the ceiling that implies: a mutation keeping both
    # bindings and ignoring them passes. D2 is the real guard -- it counts the
    # dumped rows against the shipped data. I11 is the cheap no-build check.
    # setLayouts() moved to config.h with the rest of the config when the ReqMode8
    # adapter needed the room (see I8). Bind to wherever it now lives rather
    # than to the file it was written in, so a later move cannot silently turn
    # this check into a grep for a string that is no longer there -- which would
    # pass on a broken picker, the exact failure I11 exists to catch.
    engine_h = (ENGINE.with_name("config.h").read_text()
                if ENGINE.with_name("config.h").exists()
                else ENGINE.with_name("hunminadapter.h").read_text())
    filler = between(ENGINE.read_text(), "void HunminAdapter::refreshLayoutList()",
                     "void HunminAdapter::reloadConfig()")
    setter = between(engine_h, "void setLayouts(",
                     "void dumpDescription(RawConfig &config) const")
    check("I11 the layout picker reads the layout list from the core",
          bool(filler
               and re.search(r"\bcount\s*=\s*hunmin_ctx_layout_count\(", filler)
               and re.search(r"\bid\s*=\s*hunmin_ctx_layout_id\(", filler)
               and setter and "layouts_" in setter),
          "a hardcoded picker, or one that drops what it is handed, is a "
          "second place to edit per layout (AGENTS.md rule 1)")

    # I10 -- the tests dlopen libhunmin.so, so building a test target must
    # rebuild the library. copy-addon only copies the .conf; without a
    # dependency on the addon target, `make testhunminui` leaves a stale .so
    # and every mutation planted in hunminadapter.cpp survives a green D1/D2.
    addon_cmake = ENGINE.parents[1] / "test/addon/CMakeLists.txt"
    if addon_cmake.exists():
        body = addon_cmake.read_text()
        check("I10 the test addon target depends on the addon library",
              "add_dependencies(copy-addon hunmin_addon)" in body,
              "without it the tests assert against a stale libhunmin.so")

    # The IBus frontend gets the same advisory I8 signal (FE11, amended
    # 2026-12-24): only the shipped adapter under src/ is counted; src/trace/
    # is the opt-in key log compiled under HUNMIN_TRACE and is not adapter
    # logic. Its behaviour is asserted by engine-d1-ibus and engine-d2-ibus-ui.
    ibus_src = _COMMON_ROOT / "frontends/ibus/src"
    if ibus_src.is_dir():
        counted = 0
        parts = {}
        for path in sorted(ibus_src.glob("*.c")) + sorted(ibus_src.glob("*.h")):
            n = len([ln for ln in strip_comments(path.read_text()).splitlines() if ln.strip()])
            counted += n
            parts[path.name] = n
        signal("I8 IBus adapter code LOC (advisory signal; never a fail line)",
               f"{counted} code LOC across " + ", ".join(f"{k}={v}" for k, v in parts.items())
               + " -- FE11 ownership boundary is the requirement; a high count cues review for shared logic, not a pass/fail")

    print()
    if failures:
        print(f"{len(failures)} invariant(s) violated -- see "
              "docs/DESIGN-FRONTEND.md Part B §5")
        return 1
    print("all frontend invariants hold (advisory; D1 does not cover I1/I2/I5)")
    return 0


if __name__ == "__main__":
    sys.exit(main())