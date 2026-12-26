/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * Tier F1 (issue #67): the Hanja-key candidate window, driven over the mock
 * TSF layer exactly like tsf-trace-emit drives the buffering contract. The
 * adapter logic under test is the compiled DLL's logic (linked TUs; the
 * white-box seam reads the shell's Snapshot, tsf-candidate-fixture.h), and
 * the candidate state (candActive/candCount/candCursor/candTop), the
 * pop-up's hide path (no metrics in a headless run) and the ONE insert the
 * commit produces are all assertable.
 *
 * Standalone TU (the include-.cpp seam is retired): the ctest entry
 * `tsf-candidate-test` selects this group with --gtest_filter=CandidateTest.*;
 * the rc-77 skip probe lives in tools/tsf-run-if-data.py.
 *
 * Hangul in expected strings is written as UTF-8 byte escapes (\xEC\x95\x88
 * style): MSVC builds this TU under the ANSI codepage (949), where a raw
 * UTF-8 literal is fatal (C2001) and a \uXXXX escape encodes through the
 * codepage, not the engine's UTF-8 - both measured (docs/ENVIRONMENT.md
 * pitfalls).
 */
#include "tsf-candidate-fixture.h"

/* 1. Empty buffer: the candidate key belongs to the client, in test
 * and down alike (default: the bare Hanja key, 0x19). */
TEST_F(CandidateTest, EmptyBufferKeyBelongsToTheClient) {
    Begin();
    BOOL testEat = TRUE, downEat = TRUE;
    TestKey(VK_HANJA, &testEat);
    Key(VK_HANJA, &downEat);
    EXPECT_EQ(testEat, FALSE) << "case 1: key test ate with no buffer";
    EXPECT_EQ(downEat, FALSE) << "case 1: key down ate with no buffer";
    EXPECT_FALSE(Snap().candActive) << "case 1: candidate state active after empty buffer key";
    AssertNoInsert("case 1");
    Teardown();
}

/* 2. `dkssud` + the Hanja key: the window opens over the whole
 * buffered word. */
TEST_F(CandidateTest, HanjaKeyOpensTheWindowOverTheWholeWord) {
    Begin();
    TypeAnNyeng(*this);
    BOOL testEat = FALSE;
    TestKey(VK_HANJA, &testEat);
    EXPECT_EQ(testEat, TRUE) << "case 2: Hanja-key test did not eat for `dkssud`";
    BOOL eat = TRUE;
    Key(VK_HANJA, &eat);
    EXPECT_EQ(eat, TRUE) << "case 2: Hanja-key down did not eat";
    EXPECT_TRUE(Snap().candActive) << "case 2: window not active after the Hanja key";
    /* FE21: candidate 0 is the buffer as Hangul, the deduped 安寧 row follows
     * (krdict dedupe merged the sense rows, tools/krdict-dedupe.py). */
    EXPECT_EQ(Snap().candCount, 2) << "case 2: candidate count";
    EXPECT_EQ(Snap().candCursor, 0) << "case 2: cursor";
    EXPECT_EQ(Snap().candTop, 0) << "case 2: top";
    EXPECT_EQ(Snap().candSource, kAnchorAnNyeng) << "case 2: anchored to the whole word";
    AssertNoInsert("case 2");
    /* 2b. While open, the window's keys are eaten in the test phase. */
    BOOL dEat = TRUE;
    TestKey('1', &dEat);
    EXPECT_EQ(dEat, TRUE) << "case 2b: digit '1' not eaten in test phase";
    Teardown();
}

/* 3. Return commits the cursor: exactly one insert, the Hanja text,
 * window closed, buffer empty, engine reset. Candidate 0 is the buffer
 * (FE21), so Down moves onto the 安寧 match first. */
TEST_F(CandidateTest, ReturnCommitsTheCursor) {
    Begin();
    TypeAnNyeng(*this);
    Key(VK_HANJA);
    Key(VK_DOWN);
    std::string expected(hunmin_suggest_text(Snap().ctx, 1));
    EXPECT_FALSE(expected.empty()) << "case 3: candidate 1 text empty";
    BOOL eat = FALSE;
    Key(VK_RETURN, &eat);
    EXPECT_EQ(eat, TRUE) << "case 3: Return not consumed";
    AssertCompositionEnded(expected.c_str(), "case 3");
    EXPECT_FALSE(Snap().candActive) << "case 3: window still open after commit";
    AssertWordbuf(nullptr, "case 3");
    AssertPreedit(nullptr, "case 3");
    Teardown();
}

/* 4. Down moves the cursor; the moved cursor commits with Return.
 * FE21's buffer entry makes every list at least two rows, so Down is a
 * real move rather than a clamp. */
TEST_F(CandidateTest, DownMovesAndReturnCommitsTheCursor) {
    Begin();
    TypeAnNyeng(*this);
    Key(VK_HANJA);
    Key(VK_DOWN);
    EXPECT_EQ(Snap().candCursor, 1) << "case 4: cursor after Down";
    std::string expected(hunmin_suggest_text(Snap().ctx, 1));
    Key(VK_RETURN);
    AssertCompositionEnded(expected.c_str(), "case 4");
    Teardown();
}

/* 5. Up at the top stays put (clamped, no rotation, no insertion). */
TEST_F(CandidateTest, UpAtTheTopStaysPut) {
    Begin();
    TypeAnNyeng(*this);
    Key(VK_HANJA);
    Key(VK_UP);
    EXPECT_EQ(Snap().candCursor, 0) << "case 5: Up moved cursor below 0";
    AssertNoInsert("case 5");
    EXPECT_TRUE(Snap().candActive) << "case 5: window closed by Up";
    Teardown();
}

/* 6. Digit select, dedupe edition: the two 安寧 senses merged into ONE
 * row (tools/krdict-dedupe.py), so digit '2' is now PAST the list end.
 * The measured rule for an out-of-range digit (the keys-of-passage
 * answer, same class as the unbound F-key and the edit keys): the list
 * closes, the pending word drains through the boundary flush, and the
 * digit itself passes to the app uneaten. */
TEST_F(CandidateTest, OutOfRangeDigitDrainsAndPasses) {
    Begin();
    TypeAnNyeng(*this);
    Key(VK_HANJA);
    BOOL eat = TRUE;
    Key('3', &eat);
    EXPECT_EQ(eat, FALSE) << "case 6: digit '3' past the end was consumed";
    AssertCompositionEnded(kAnchorAnNyeng, "case 6");
    EXPECT_FALSE(Snap().candActive) << "case 6: window left open after the drain";
    Teardown();
}

/* 6b. In-range digit select commits the page-relative index — digit '2'
 * is the 安寧 match (row 0 is the buffer under FE21). */
TEST_F(CandidateTest, InRangeDigitCommits) {
    Begin();
    TypeAnNyeng(*this);
    Key(VK_HANJA);
    std::string expected(hunmin_suggest_text(Snap().ctx, 1));
    BOOL eat = TRUE;
    Key('2', &eat);
    EXPECT_EQ(eat, TRUE) << "case 6b: in-range digit '2' not consumed";
    AssertCompositionEnded(expected.c_str(), "case 6b");
    EXPECT_FALSE(Snap().candActive) << "case 6b: window left open after digit commit";
    Teardown();
}

/* 7. Esc closes without touching the composition; typing continues. */
TEST_F(CandidateTest, EscClosesAndTypingContinues) {
    Begin();
    TypeAnNyeng(*this);
    Key(VK_HANJA);
    BOOL eat = FALSE;
    Key(VK_ESCAPE, &eat);
    EXPECT_EQ(eat, TRUE) << "case 7: Esc not consumed";
    EXPECT_FALSE(Snap().candActive) << "case 7: window open after Esc";
    AssertNoInsert("case 7");
    AssertWordbuf(kAnchorAn, "case 7");
    AssertPreedit(kAnchorPreeditNyeng, "case 7");
    /* Typing continues where the user left off — the key is consumed and
     * the preedit grows (engine composes; the exact glyph is the
     * engine's business, asserted nonempty). */
    Key('d');
    std::string now = utf8(Snap().composing);
    EXPECT_FALSE(now.empty()) << "case 7: preedit empty after resuming typing";
    AssertNoInsert("case 7 (resumed typing)");
    Teardown();
}

/* 8. Multi-syllable word with a prefix match: `rkrkrk` -> `가가가`.
 * FE21 (#301) makes the longest dictionary prefix the round, so the list
 * opens on the WHOLE buffer (candidate 0) plus the `가` match -- not as a
 * last-syllable fallback. Issue #100's fallback remains the no-prefix-at-all
 * case (case 16). */
TEST_F(CandidateTest, PrefixListOpensOnTheLongestMatch) {
    Begin();
    Type("rkrkrk");
    AssertWordbuf(kAnchorGaGa, "rkrkrk");
    AssertPreedit(kAnchorGa, "rkrkrk");
    BOOL testEat = FALSE, eat = FALSE;
    TestKey(VK_HANJA, &testEat);
    Key(VK_HANJA, &eat);
    EXPECT_EQ(testEat, TRUE) << "case 8: Hanja-key test did not eat over the prefix list";
    EXPECT_EQ(eat, TRUE) << "case 8: Hanja-key down did not eat over the prefix list";
    EXPECT_TRUE(Snap().candActive) << "case 8: prefix list did not open";
    EXPECT_FALSE(Snap().candFallback) << "case 8: a prefix match is not a fallback list";
    EXPECT_EQ(Snap().candSource, kAnchorGaGaGa) << "case 8: anchored to the whole buffer";
    EXPECT_GE(Snap().candCount, 11) << "case 8: prefix list count";
    AssertNoInsert("case 8");
    Teardown();
}

/* 9. A digit past the end of the count closes the window and falls
 * through: the key itself reaches the composition boundary, the whole
 * word inserts once, the digit is not swallowed. */
TEST_F(CandidateTest, DeadDigitClosesAndFallsThrough) {
    Begin();
    TypeAnNyeng(*this);
    Key(VK_HANJA);
    BOOL eat = TRUE;
    Key('9', &eat);
    EXPECT_EQ(eat, FALSE) << "case 9: '9' swallowed (eat false expected)";
    EXPECT_FALSE(Snap().candActive) << "case 9: window survived the dead digit";
    AssertCompositionEnded(kAnchorAnNyeng, "case 9");
    Teardown();
}

/* 10. The mode toggle is a composition boundary with the window open:
 * the candidate list closes and the buffered word inserts once. */
TEST_F(CandidateTest, ModeToggleIsABoundaryWithTheWindowOpen) {
    Begin();
    TypeAnNyeng(*this);
    Key(VK_HANJA);
    EXPECT_TRUE(Snap().candActive) << "case 10: window did not open";
    Key(HUNMIN_TSF_VIRTUAL_HANGEUL);
    EXPECT_FALSE(Snap().candActive) << "case 10: window open after toggle";
    EXPECT_FALSE(Snap().hangulMode) << "case 10: mode did not switch";
    AssertCompositionEnded(kAnchorAnNyeng, "case 10");
    Teardown();
}

/* 11. Backspace pops the exact pre-key snapshot (#509 FE18 2026-12-26):
 * each consumed key saved the state before it, so repeated BackSpace walks
 * 안녕 -> 안녀 (word 안 + preedit 녀) -> 안ㄴ (word 안 + ㄴ) -> 안 (empty
 * word, preedit 안) -> 아 -> ㅇ -> empty; the next BackSpace is declined and
 * passed through. No BackSpace commits anything. */
TEST_F(CandidateTest, BackspaceEditsThePendingComposition) {
    Begin();
    TypeAnNyeng(*this);
    BOOL eat = FALSE;
    Key(VK_BACK, &eat);
    EXPECT_EQ(eat, TRUE) << "case 11a: BS not consumed";
    AssertPreedit(kAnchorPreeditNyee, "case 11a");
    AssertWordbuf(kAnchorAn, "case 11a");
    AssertNoInsert("case 11a");
    Key(VK_BACK);
    AssertPreedit(kAnchorPreeditNieun, "case 11b");
    Key(VK_BACK, &eat);
    EXPECT_EQ(eat, TRUE) << "case 11c: BS not consumed";
    AssertPreedit(kAnchorAn, "case 11c");
    AssertWordbuf(nullptr, "case 11c");
    AssertNoInsert("case 11c");
    Key(VK_BACK, &eat);
    EXPECT_EQ(eat, TRUE) << "case 11d: BS not consumed";
    AssertPreedit("\xEC\x95\x84", "case 11d"); /* 아 */
    AssertWordbuf(nullptr, "case 11d");
    AssertNoInsert("case 11d");
    Key(VK_BACK, &eat);
    EXPECT_EQ(eat, TRUE) << "case 11e: BS not consumed";
    AssertPreedit("\xE3\x85\x87", "case 11e"); /* ㅇ */
    AssertWordbuf(nullptr, "case 11e");
    AssertNoInsert("case 11e");
    Key(VK_BACK, &eat);
    EXPECT_EQ(eat, TRUE) << "case 11f: BS on the last key not consumed";
    AssertPreedit(nullptr, "case 11f");
    AssertWordbuf(nullptr, "case 11f");
    AssertNoInsert("case 11f");
    Key(VK_BACK, &eat);
    EXPECT_EQ(eat, FALSE) << "case 11g: BS past the emptied word eaten anyway";
    AssertNoInsert("case 11g");
    Teardown();
}

/* 11b. #509: TSF OnTestKeyDown and OnKeyDown for VK_BACK both ask the shared
 * peek/decision, so the test phase agrees with the down phase for a snapshot
 * pop, an empty-layer decline, and the unrecoverable-history fallback. */
TEST_F(CandidateTest, BackspaceTestPhaseAgreesWithDownPhase) {
    Begin();
    TypeAnNyeng(*this);
    BOOL testEat = FALSE, downEat = FALSE;
    TestKey(VK_BACK, &testEat);
    EXPECT_EQ(testEat, TRUE) << "test phase claims a snapshot pop";
    Key(VK_BACK, &downEat);
    EXPECT_EQ(downEat, TRUE) << "down phase consumes the predicted pop";
    AssertPreedit(kAnchorPreeditNyee, "pop test-phase agreement");
    AssertWordbuf(kAnchorAn, "pop test-phase agreement");
    /* Pop the remaining five keys to the empty word, then both phases agree
     * the next BackSpace is declined/passed through. */
    for (int i = 0; i < 5; i++) Key(VK_BACK);
    AssertPreedit(nullptr, "emptied");
    AssertWordbuf(nullptr, "emptied");
    TestKey(VK_BACK, &testEat);
    EXPECT_EQ(testEat, FALSE) << "test phase passes BackSpace on an empty layer";
    Key(VK_BACK, &downEat);
    EXPECT_EQ(downEat, FALSE) << "down phase passes BackSpace on an empty layer";
    Teardown();

    /* Fallback: fill past the snapshot entry cap, pop the retained records to
     * depth zero (history_lost remains set), then both phases agree the next
     * BackSpace takes the fail-closed fallback over held text. */
    Begin();
    hunmin_buffered_preedit *layer = Snap().layer;
    ASSERT_TRUE(hunmin_buffered_preedit_set_option(layer, "word_cap", 0));
    for (int i = 0; i < 600; i++) {
        hunmin_key_result out{};
        ASSERT_EQ(hunmin_buffered_preedit_process_key(layer, (uint32_t)'d', 0, &out), 1);
    }
    for (int i = 0; i < 512; i++) {
        hunmin_key_result out{};
        ASSERT_EQ(hunmin_buffered_preedit_process_key(layer, 0x08, 0, &out), 1);
    }
    TestKey(VK_BACK, &testEat);
    EXPECT_EQ(testEat, TRUE) << "test phase claims the fallback deletion";
    Key(VK_BACK, &downEat);
    EXPECT_EQ(downEat, TRUE) << "down phase agrees on the fallback deletion";
    Teardown();
}

/* 12. Paging over a 65-candidate list (`가` through the hanja table):
 * PageDown moves top by the page and the cursor with it. */
TEST_F(CandidateTest, PageDownMovesTopAndCursor) {
    Begin();
    Type("rk");
    AssertPreedit(kAnchorGa, "case 12 (rk)");
    Key(VK_HANJA);
    EXPECT_TRUE(Snap().candActive) << "case 12: window not active on single syllable";
    EXPECT_GE(Snap().candCount, 11) << "case 12: want >= 11 for paging";
    Key(VK_NEXT);
    EXPECT_EQ(Snap().candTop, 10) << "case 12: top after PageDown";
    EXPECT_EQ(Snap().candCursor, 10) << "case 12: cursor after PageDown";
    std::string expected(hunmin_suggest_text(Snap().ctx, 0 + 10));
    Key(VK_RETURN);
    AssertCompositionEnded(expected.c_str(), "case 12");
    Teardown();
}

/* 13. PageUp from the first page stays at 0 (clamped). */
TEST_F(CandidateTest, PageUpFromTheFirstPageStaysAtZero) {
    Begin();
    Type("rk");
    Key(VK_HANJA);
    Key(VK_PRIOR);
    EXPECT_EQ(Snap().candTop, 0) << "case 13: top";
    EXPECT_TRUE(Snap().candActive) << "case 13: window closed by PageUp";
    Teardown();
}

/* 14. F9 is deliberately unbound by default (maintainer instruction:
 * the Hanja key is the candidate toggle). MEASURED here: unbound F9
 * (VK 0x78) does not disappear into the printable fallback — it is a
 * key of passage like the edit keys (the #95 rule, extended to the
 * F1..F12 block this case forced): the pending word drains once, and
 * F9 reaches the application uneaten. */
TEST_F(CandidateTest, UnboundF9IsAKeyOfPassage) {
    Begin();
    TypeAnNyeng(*this);
    BOOL testEat = TRUE, eat = TRUE;
    TestKey(VK_F9, &testEat);
    Key(VK_F9, &eat);
    EXPECT_EQ(testEat, FALSE) << "case 14: unbound F9 eaten in test phase";
    EXPECT_EQ(eat, FALSE) << "case 14: unbound F9 eaten in down phase";
    EXPECT_FALSE(Snap().candActive) << "case 14: unbound F9 opened the window";
    AssertCompositionEnded(kAnchorAnNyeng, "case 14");
    EXPECT_TRUE(Snap().finished.empty()) << "case 14: nothing held after the F-key boundary";
    Teardown();
}

/* 15. The configured key is the store's word: the env seam sets F9
 * (v1:120:0) as the candidate key and the adapter honours it — both
 * phases mirror the open decision. */
TEST_F(CandidateTest, ConfiguredKeyIsTheStoresWord) {
    _putenv_s("HUNMIN_TSF_HANJA_KEY", "v1:120:0");
    Begin();
    TypeAnNyeng(*this);
    BOOL testEat = FALSE, eat = TRUE;
    TestKey(VK_F9, &testEat);
    Key(VK_F9, &eat);
    EXPECT_EQ(testEat, TRUE) << "case 15: configured F9 not eaten in test phase";
    EXPECT_EQ(eat, TRUE) << "case 15: configured F9 not eaten in down phase";
    EXPECT_TRUE(Snap().candActive) << "case 15: configured F9 did not open the window";
    EXPECT_EQ(Snap().candCount, 2) << "case 15: walking the env seam (deduped)";
    _putenv_s("HUNMIN_TSF_HANJA_KEY", "");
    Teardown();
}

/* 16. Issue #100 still owns the no-prefix case: `qnpfrrk` composes `뷁가`
 * (뷁 has no table entry at all, so FE21's prefix lookup returns 0) and the
 * LAST syllable's list opens. Committing row 0 inserts `뷁` + the chosen
 * Hanja (the word prefix stays Hangul), exactly one insert, buffer drained
 * once like the ordinary commit. */
TEST_F(CandidateTest, FallbackCommitReplacesOnlyTheLastSyllable) {
    Begin();
    Type("qnpfrrk");
    EXPECT_EQ(utf8(Snap().finished), std::string("\xEB\xB7\x81")) << "case 16: finished half is not 뷁";
    AssertPreedit(kAnchorGa, "case 16");
    Key(VK_HANJA); /* no prefix match -> the last-syllable fallback list */
    EXPECT_TRUE(Snap().candFallback) << "case 16: fallback list did not open";
    std::string expected(hunmin_suggest_text(Snap().ctx, 0));
    EXPECT_FALSE(expected.empty()) << "case 16: candidate 0 text empty against the data";
    if (!expected.empty()) {
        BOOL eat = FALSE;
        Key(VK_RETURN, &eat);
        EXPECT_EQ(eat, TRUE) << "case 16: Return not consumed on a fallback list";
        /* Issue #98: the commit is the composition's END (the candidate
         * replaces the composition the list anchored to), so the fused
         * text is observed on the composition channel, not the plain
         * edit-session insert channel (mock-tsf.h: insertions = one
         * entry per NON-composition SetText). Exactly one fused content
         * and zero plain inserts is the one-insert contract here. */
        EXPECT_FALSE(Snap().candActive) << "case 16: window still open after fallback commit";
        AssertCompositionEnded((std::string("\xEB\xB7\x81") + expected).c_str(), "case 16");
        AssertNoInsert("case 16");
        AssertWordbuf(nullptr, "case 16");
        AssertPreedit(nullptr, "case 16");
    }
    Teardown();
}

/* 17. Zero-and-zero (`qnpfrqnpfr` -> `뷁뷁`: 0 prefix, 0 on the last
 * syllable, measured): the Hanja key passes through in both phases,
 * no window, no state, no insert. `rkel` (가디) no longer belongs here:
 * FE21 finds `가` as a prefix and opens the round legitimately. */
TEST_F(CandidateTest, ZeroAndZeroPassesThrough) {
    Begin();
    Type("qnpfrqnpfr");
    EXPECT_EQ(utf8(Snap().finished) + utf8(Snap().composing), std::string("\xEB\xB7\x81\xEB\xB7\x81"))
        << "case 17: composed buffer is not 뷁뷁";
    AssertPreedit("\xEB\xB7\x81", "case 17");
    BOOL testEat = TRUE, eat = TRUE;
    TestKey(VK_HANJA, &testEat);
    Key(VK_HANJA, &eat);
    EXPECT_EQ(testEat, FALSE) << "case 17: Hanja-key test ate on a zero-and-zero buffer";
    EXPECT_EQ(eat, FALSE) << "case 17: Hanja-key down ate on a zero-and-zero buffer";
    EXPECT_FALSE(Snap().candActive) << "case 17: state active on a zero-and-zero buffer";
    AssertNoInsert("case 17");
    Teardown();
}

/* 19. FE21 partial conversion (issue #303): a selection converts exactly
 * its span, the remainder keeps composing in the same composition, the
 * window re-opens on it, and the Hanja key cancels every round in one
 * gesture. `rkrkrk` -> 가가가; row 1 is 可, which covers one syllable. */
TEST_F(CandidateTest, PrefixConversionReopensAndCancels) {
    Begin();
    Type("rkrkrk");
    Key(VK_HANJA);
    ASSERT_TRUE(Snap().candActive) << "case 19: no window";
    ASSERT_EQ(Snap().candSource, kAnchorGaGaGa) << "case 19: the round must be the whole buffer";
    std::string hanja(hunmin_suggest_text(Snap().ctx, 1));
    ASSERT_FALSE(hanja.empty()) << "case 19: no match to convert with";

    /* One round: the first 가 becomes 可, 가가 keeps composing, the window
     * re-opens on it, and the composition shows converted + remainder. */
    Key('2');
    EXPECT_TRUE(Snap().candConverting) << "case 19: the session did not start";
    EXPECT_TRUE(Snap().candActive) << "case 19: the window did not re-open";
    EXPECT_EQ(Snap().candSource, kAnchorGaGa) << "case 19: the re-opened round is the remainder";
    EXPECT_EQ(utf8(Snap().display), hanja + kAnchorGaGa) << "case 19: the display is converted prefix + remainder";
    EXPECT_EQ(Snap().candRemaining, kAnchorGaGa) << "case 19: uncovered remainder";
    AssertCompositionText((hanja + kAnchorGaGa).c_str(), "case 19 (one round)");
    AssertNoInsert("case 19 (nothing is delivered mid-session)");

    /* The Hanja key cancels: every round is undone, the Hangul buffer is
     * back, and nothing reached the document. */
    Key(VK_HANJA);
    EXPECT_FALSE(Snap().candActive) << "case 19: cancel left the window open";
    EXPECT_FALSE(Snap().candConverting) << "case 19: cancel left the session active";
    AssertCompositionText(kAnchorGaGaGa, "case 19 (after cancel)");
    AssertNoInsert("case 19 (cancel delivered nothing)");

    /* Again, then Escape: the shown text is kept and delivered once. */
    Key(VK_HANJA);
    ASSERT_TRUE(Snap().candActive) << "case 19: the window did not re-open after cancel";
    Key('2');
    ASSERT_TRUE(Snap().candActive) << "case 19: no re-open before Escape";
    Key(VK_ESCAPE);
    EXPECT_FALSE(Snap().candActive) << "case 19: Escape left the window open";
    AssertCompositionEnded((hanja + kAnchorGaGa).c_str(), "case 19 (Escape keeps what is shown)");
    AssertWordbuf(nullptr, "case 19 (Escape)");
    AssertPreedit(nullptr, "case 19 (Escape)");

    /* A full walk consumes the buffer: three rounds, one delivery. */
    Type("rkrkrk");
    Key(VK_HANJA);
    for (int round = 0; round < 3; ++round) {
        Key('2');
        if (round < 2)
            EXPECT_TRUE(Snap().candActive) << "case 19: round " << round << " did not re-open";
    }
    EXPECT_FALSE(Snap().candActive) << "case 19: the window stayed open on an empty remainder";
    AssertCompositionEnded((hanja + hanja + hanja).c_str(), "case 19 (buffer consumed)");
    AssertNoInsert("case 19 (one fused delivery, no plain inserts)");

    /* A boundary (the mode toggle) ends a live conversion with what is shown
     * instead of draining the layer underneath it. */
    Type("rkrkrk");
    Key(VK_HANJA);
    Key('2');
    ASSERT_TRUE(Snap().candConverting) << "case 19: no live session before the boundary";
    Key(HUNMIN_TSF_VIRTUAL_HANGEUL); /* language chord: a boundary */
    AssertCompositionEnded((hanja + kAnchorGaGa).c_str(), "case 19 (boundary keeps what is shown)");
    EXPECT_FALSE(Snap().candConverting) << "case 19: the boundary left the session live";
    EXPECT_FALSE(Snap().candActive) << "case 19: the boundary left the window open";
    Teardown();
}

/* 18. One-syllable zero (`el` -> `디`: 0 hits, and the fallback lookup
 * would be the same single syllable — word == last): pass-through in
 * both phases (issue #100 keeps one-syllable words as they were). */
TEST_F(CandidateTest, OneSyllableZeroPassesThrough) {
    Begin();
    Type("el");
    BOOL testEat = TRUE, eat = TRUE;
    TestKey(VK_HANJA, &testEat);
    Key(VK_HANJA, &eat);
    EXPECT_EQ(testEat, FALSE) << "case 18: Hanja-key test ate on a one-syllable zero";
    EXPECT_EQ(eat, FALSE) << "case 18: Hanja-key down ate on a one-syllable zero";
    EXPECT_FALSE(Snap().candActive) << "case 18: state active on a one-syllable zero";
    AssertNoInsert("case 18");
    Teardown();
}

/* 19. Issue #106: the shifted row is the ENGINE's decision now. The
 * adapter hands the unshifted base + the Shift bit to
 * hunmin_ic_process_key; the row comes from the loader's own US-QWERTY
 * map. Injected shift + VK_R ('r'): dubeolsik plain ㄱ, shift row ㄲ
 * (dubeolsik.json) — the adapter's deleted shift column used to decide
 * exactly this, so a regression here is the migration undone. */
TEST_F(CandidateTest, ShiftedRowIsTheEnginesDecision) {
    Begin();
    Type("r");
    AssertPreedit("\xE3\x84\xB1", "case 19: plain r is not gigyeong");
    Teardown();
}
TEST_F(CandidateTest, InjectedShiftSelectsTheShiftRow) {
    Begin();
    g_mockKeyState[VK_SHIFT & 0xFF] = (SHORT)-32768;
    Key('R'); /* the VK the OS sends for the key; case is the engine's */
    g_mockKeyState[VK_SHIFT & 0xFF] = 0;
    AssertPreedit("\xE3\x84\xB2", "case 19: shifted r is not ssang-gigyeong");
    AssertNoInsert("case 19");
    Teardown();
}

/* 20. Issue #112 (ruling "wire and make it common to all platform"): the
 * adapter feeds the engine `caps` option per key event, and CapsLock still
 * selects NO row — the Shift bit is the only row transport (issue #106's
 * engine case endpoint). The issue's sketch expected dubeolsik r -> ㄲ under
 * CapsLock; measured against the tree that premise is wrong: the option
 * feeds only the yethangul P variable (hunmin.h:93), and both other
 * frontends leave the row plain under caps alone (fcitx5 even UNDOES the
 * host's uppercase sym, hunminadapter.cpp:324-326). The common behaviour is the
 * plain row, pinned here through the real engine. */
TEST_F(CandidateTest, CapsLockFeedsTheOptionButSelectsNoRow) {
    Begin();
    g_mockKeyState[VK_CAPITAL & 0xFF] = (SHORT)0x0001; /* the toggle bit */
    Key('R');
    g_mockKeyState[VK_CAPITAL & 0xFF] = 0;
    AssertPreedit("\xE3\x84\xB1", "caps 20: r under CapsLock is the plain row");
    AssertNoInsert("caps 20");
    Teardown();
}

/* 21. What the wiring is FOR, end to end: sin3-p2-yet resolves a different
 * tier under the P variable, the exact pair tier A pins in
 * tests/golden/p2-2-4-3-caps.jsonl — j then k with caps=1 resolves the
 * yet-form preedit (U+1141 U+1160), with caps=0 the plain ㅇ (U+3147).
 * Both rounds run on this adapter with the mock's VK_CAPITAL toggle bit
 * injected, so the option's per-event shape (1 when on, 0 when off) is
 * what the engine saw — the TSF frontend honours the yethangul P variable
 * exactly like fcitx5 and Android now do. */
TEST_F(CandidateTest, CapsLockDrivesTheYethangulPVariable) {
    Begin("sin3-p2-yet");
    g_mockKeyState[VK_CAPITAL & 0xFF] = (SHORT)0x0001;
    Type("jk");
    AssertPreedit("\xE1\x85\x81\xE1\x85\xA0", "caps 21: P=1 tier with CapsLock toggled on");
    g_mockKeyState[VK_CAPITAL & 0xFF] = 0;
    Teardown();

    Begin("sin3-p2-yet");
    Type("jk");
    AssertPreedit("\xE3\x85\x87", "caps 21: plain tier with CapsLock off");
    Teardown();
}

/* --- FE22 reverse Hanja selection (issue #389) ---
 *
 * With Hanja text selected in the client and no composition, the Hanja key
 * offers the Hangul readings of the selection through the same candidate
 * flow; choosing one replaces the selection. The selection is set in the
 * mock document/selection state (what a client hands the TIP), and the
 * assertions read the document, not a log line. */
namespace {
struct ReverseSelectionTest : public CandidateTest {
    /* Replace the document with `before + selected + after` and select only
     * `selected` (UTF-16 anchors, the mock's selection model). */
    void HostSelectHanja(const char *before, const char *selected, const char *after) {
        std::wstring b = utf8Of(before);
        std::wstring s = utf8Of(selected);
        std::wstring a = utf8Of(after);
        ctx->doc = b + s + a;
        const LONG start = (LONG)b.size();
        const LONG end = start + (LONG)s.size();
        tsfmock::MockRange *range = new tsfmock::MockRange(ctx, start, end);
        TF_SELECTION sel = {};
        sel.range = range;
        ASSERT_EQ(ctx->SetSelection(tsfmock::MockContext::kCookie, 1, &sel), S_OK);
        range->Release();
    }
};
} /* namespace */

TEST_F(ReverseSelectionTest, SelectedHanjaOffersItsHangulReadingAndReplacesInPlace) {
    Begin();
    /* 水 (E6 B0 B4) -> 수 (EC 88 98) */
    HostSelectHanja("ab", "\xE6\xB0\xB4", "cd");
    BOOL testEat = FALSE, eat = FALSE;
    TestKey(VK_HANJA, &testEat);
    Key(VK_HANJA, &eat);
    EXPECT_EQ(testEat, TRUE) << "selected Hanja: test phase did not eat the Hanja key";
    EXPECT_EQ(eat, TRUE) << "selected Hanja: down phase did not eat the Hanja key";
    EXPECT_TRUE(Snap().candActive) << "the reading list did not open";
    EXPECT_TRUE(Snap().candReverse) << "the list was not marked as reverse selection";
    EXPECT_EQ(Snap().candCount, 1) << "水 has one reading";
    EXPECT_EQ(Snap().candSource, "\xE6\xB0\xB4") << "anchored to the selected Hanja";
    EXPECT_EQ(std::string(hunmin_suggest_text(Snap().ctx, 0)), "\xEC\x88\x98");
    Key(VK_RETURN, &eat);
    EXPECT_EQ(eat, TRUE) << "Return did not commit the reading";
    EXPECT_EQ(ctx->doc, utf8Of("ab\xEC\x88\x98" "cd")) << "the selected Hanja was not replaced in place";
    EXPECT_FALSE(Snap().candActive) << "window stayed open after replacement";
    EXPECT_EQ(ctx->compositionStarts, 0) << "reverse selection must not open a composition";
    Teardown();
}

TEST_F(ReverseSelectionTest, AmbiguousHanjaOffersEachReadingAndDigitPicksOne) {
    Begin();
    /* 樂 (E6 A8 82) -> 낙/락/악/요; digit 2 picks 락 (EB 9D BD). */
    HostSelectHanja("x", "\xE6\xA8\x82", "y");
    Key(VK_HANJA);
    ASSERT_TRUE(Snap().candActive);
    ASSERT_TRUE(Snap().candReverse);
    ASSERT_EQ(Snap().candCount, 4) << "樂 reads four ways in hanja.json";
    EXPECT_EQ(std::string(hunmin_suggest_text(Snap().ctx, 0)), "\xEB\x82\x99");
    EXPECT_EQ(std::string(hunmin_suggest_text(Snap().ctx, 1)), "\xEB\x9D\xBD");
    BOOL eat = FALSE;
    Key('2', &eat);
    EXPECT_EQ(eat, TRUE) << "digit 2 was not consumed by the reading list";
    EXPECT_EQ(ctx->doc, utf8Of("x\xEB\x9D\xBDy")) << "the chosen reading did not replace the selection";
    EXPECT_FALSE(Snap().candActive);
    Teardown();
}

TEST_F(ReverseSelectionTest, SelectedHanjaWordReversesThroughKrdict) {
    Begin();
    /* 根本 (E6 A0 B9 E6 9C AC) -> 근본 (EA B7 BC EB B3 B8). */
    HostSelectHanja("", "\xE6\xA0\xB9\xE6\x9C\xAC", "");
    Key(VK_HANJA);
    ASSERT_TRUE(Snap().candActive);
    ASSERT_TRUE(Snap().candReverse);
    ASSERT_EQ(Snap().candCount, 1);
    EXPECT_EQ(std::string(hunmin_suggest_text(Snap().ctx, 0)), "\xEA\xB7\xBC\xEB\xB3\xB8");
    BOOL eat = FALSE;
    Key(VK_RETURN, &eat);
    EXPECT_EQ(eat, TRUE);
    EXPECT_EQ(ctx->doc, utf8Of("\xEA\xB7\xBC\xEB\xB3\xB8"));
    Teardown();
}

TEST_F(ReverseSelectionTest, NonHanjaSelectionLeavesTheKeyToTheClient) {
    Begin();
    ctx->doc = L"hello";
    tsfmock::MockRange *range = new tsfmock::MockRange(ctx, 0, 5);
    TF_SELECTION sel = {};
    sel.range = range;
    ASSERT_EQ(ctx->SetSelection(tsfmock::MockContext::kCookie, 1, &sel), S_OK);
    range->Release();
    BOOL testEat = TRUE, eat = TRUE;
    TestKey(VK_HANJA, &testEat);
    Key(VK_HANJA, &eat);
    EXPECT_EQ(testEat, FALSE) << "non-Hanja selection: test phase ate the key";
    EXPECT_EQ(eat, FALSE) << "non-Hanja selection: down phase ate the key";
    EXPECT_FALSE(Snap().candActive);
    EXPECT_EQ(ctx->doc, L"hello") << "the selection was touched";
    EXPECT_EQ(ctx->insertions.size(), (size_t)0);
    Teardown();
}

TEST_F(ReverseSelectionTest, PlatformSelectionReadFailureIsANoOp) {
    Begin();
    HostSelectHanja("", "\xE6\xB0\xB4", "");
    ctx->getSelectionHr = E_FAIL; /* host has no selection surface */
    BOOL testEat = TRUE, eat = TRUE;
    TestKey(VK_HANJA, &testEat);
    Key(VK_HANJA, &eat);
    EXPECT_EQ(testEat, FALSE) << "unreadable selection: test phase ate the key";
    EXPECT_EQ(eat, FALSE) << "unreadable selection: down phase ate the key";
    EXPECT_FALSE(Snap().candActive) << "a list opened without a readable selection";
    EXPECT_EQ(ctx->doc, utf8Of("\xE6\xB0\xB4")) << "the document changed";
    Teardown();
}

TEST_F(ReverseSelectionTest, PlatformSelectionReplaceFailureLeavesTheDocumentAlone) {
    Begin();
    HostSelectHanja("", "\xE6\xB0\xB4", "");
    Key(VK_HANJA);
    ASSERT_TRUE(Snap().candActive);
    ctx->getSelectionHr = E_FAIL; /* selection became unreachable before choose */
    BOOL eat = FALSE;
    Key(VK_RETURN, &eat);
    EXPECT_EQ(eat, TRUE) << "Return belongs to the open reading list";
    EXPECT_FALSE(Snap().candActive) << "window stayed open after refused replace";
    EXPECT_EQ(ctx->doc, utf8Of("\xE6\xB0\xB4")) << "refused replace must not touch the document";
    EXPECT_EQ(ctx->insertions.size(), (size_t)0);
    Teardown();
}
