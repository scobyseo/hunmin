/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * Tier F1, issue #350: the boundary between text the HOST put in the
 * document and the first composition the TIP starts afterwards.
 *
 * The live debug log (installed DLL from b81acea) shows a Latin key in
 * English mode with no "consumed" line, then a mode toggle, then a Hangul
 * composition whose first key rewrites the range at the caret. The log is
 * TIP-only, so these cases emulate the missing half: the client inserts its
 * own text and leaves the caret after it, exactly as a host does for a
 * passed-through key or a Ctrl+V paste. The assertion is on the host's
 * document, not on the TIP's event log.
 */
#include <gtest/gtest.h>

#include "tsf-candidate-fixture.h"

namespace {
struct PassthroughBoundaryTest : CandidateTest {
    /* The mock has no application: a passed-through key or a paste is a
     * document edit made by the host, at its current caret. Insert it on
     * the plain (non-composition) channel, then park the caret after it. */
    void HostInsert(const char *utf8Text, bool leaveSelected = false) {
        const std::wstring text = utf8Of(utf8Text);
        const LONG start = (LONG)ctx->doc.size();
        tsfmock::MockRange *range = new tsfmock::MockRange(ctx, start, start);
        ASSERT_EQ(range->SetText(tsfmock::MockContext::kCookie, 0, text.c_str(), -1), S_OK);
        range->Release();
        /* Two host shapes: a caret after the insert (what RICHEDIT50W's
         * SendInput replay measured) and a range that still covers the
         * inserted text (the candidate boundary for the reported loss). */
        tsfmock::MockRange *caret =
            new tsfmock::MockRange(ctx, leaveSelected ? start : (LONG)ctx->doc.size(), (LONG)ctx->doc.size());
        TF_SELECTION sel = {};
        sel.range = caret;
        ASSERT_EQ(ctx->SetSelection(tsfmock::MockContext::kCookie, 1, &sel), S_OK);
        caret->Release();
    }
};
} /* namespace */

TEST_F(PassthroughBoundaryTest, EnglishKeyBeforeToggleStaysInTheDocument) {
    /* The log's shape: hangul -> toggle -> 'a' passes to the host ->
     * toggle back -> a Hangul word. Only the down phase reaches this TIP
     * on the live host, but the fixture drives both phases. */
    _putenv_s("HUNMIN_TSF_TOGGLE_KEYS", "v1:21:0");
    Begin();
    Key(HUNMIN_TSF_VIRTUAL_HANGEUL);
    ASSERT_FALSE(Snap().hangulMode) << "the first toggle reaches English mode";
    Key('A'); /* down-only passthrough: the client owns this character */
    HostInsert("a");
    ASSERT_EQ(ctx->doc, L"a") << "the host owns the passthrough character";
    Key(HUNMIN_TSF_VIRTUAL_HANGEUL);
    ASSERT_TRUE(Snap().hangulMode) << "the second toggle returns to Hangul";
    Type("rk"); /* dubeolsik: ㄱ then 가 */
    Key(VK_SPACE);
    EXPECT_EQ(ctx->doc, utf8Of("a\uAC00")) << "the first composition must start after the passed-through character";
    Teardown();
}

TEST_F(PassthroughBoundaryTest, PastedTextBeforeCompositionStaysInTheDocument) {
    /* The second reported shape has no live log yet. Paste is the same
     * host-side half: text lands in the control, then the next composition
     * starts on the caret the host reports. */
    _putenv_s("HUNMIN_TSF_TOGGLE_KEYS", "v1:21:0");
    Begin();
    Key(HUNMIN_TSF_VIRTUAL_HANGEUL);
    ASSERT_FALSE(Snap().hangulMode) << "paste case starts in English mode";
    g_mockKeyState[VK_CONTROL & 0xFF] = (SHORT)-32768;
    Key('V');
    g_mockKeyState[VK_CONTROL & 0xFF] = 0;
    HostInsert("paste");
    ASSERT_EQ(ctx->doc, L"paste") << "the host owns the pasted text";
    Key(HUNMIN_TSF_VIRTUAL_HANGEUL);
    ASSERT_TRUE(Snap().hangulMode) << "the toggle returns to Hangul";
    Type("rk");
    Key(VK_SPACE);
    EXPECT_EQ(ctx->doc, utf8Of("paste\uAC00")) << "the first composition must start after the pasted text";
    Teardown();
}

TEST_F(PassthroughBoundaryTest, EnglishKeySelectedByTheHostSurvivesTheNextComposition) {
    /* The failing shape: the client inserted 'a' but handed back a selection
     * covering it; composition start must not rewrite that client text. */
    _putenv_s("HUNMIN_TSF_TOGGLE_KEYS", "v1:21:0");
    Begin();
    Key(HUNMIN_TSF_VIRTUAL_HANGEUL);
    ASSERT_FALSE(Snap().hangulMode);
    Key('A');
    HostInsert("a", true);
    ASSERT_EQ(ctx->doc, L"a");
    Key(HUNMIN_TSF_VIRTUAL_HANGEUL);
    Type("rk");
    Key(VK_SPACE);
    EXPECT_EQ(ctx->doc, utf8Of("a\uAC00")) << "the passed-through character must survive a selected host insert";
    Teardown();
}

TEST_F(PassthroughBoundaryTest, PasteSelectedByTheHostSurvivesTheNextComposition) {
    /* Ctrl+V is a chord that this adapter passes, so it is the one client
     * insert the TIP can know about without reading the clipboard. */
    _putenv_s("HUNMIN_TSF_TOGGLE_KEYS", "v1:21:0");
    Begin();
    Key(HUNMIN_TSF_VIRTUAL_HANGEUL);
    ASSERT_FALSE(Snap().hangulMode);
    g_mockKeyState[VK_CONTROL & 0xFF] = (SHORT)-32768;
    Key('V');
    g_mockKeyState[VK_CONTROL & 0xFF] = 0;
    HostInsert("paste", true);
    ASSERT_EQ(ctx->doc, L"paste");
    Key(HUNMIN_TSF_VIRTUAL_HANGEUL);
    Type("rk");
    Key(VK_SPACE);
    EXPECT_EQ(ctx->doc, utf8Of("paste\uAC00")) << "pasted text must survive a selected host insert";
    Teardown();
}

TEST_F(PassthroughBoundaryTest, FocusSwitchToAnotherDocumentKeepsItsText) {
    /* Issue #401: the fused-copy note belongs to the document it was recorded
     * in. A key in another document used to re-adopt it and rewrite the new
     * document's own text when that text happened to match. */
    _putenv_s("HUNMIN_TSF_TOGGLE_KEYS", "v1:21:0");
    Begin();
    Type("dk"); /* dubeolsik: 아 */
    const std::wstring fused = ctx->compositionText;
    ASSERT_FALSE(fused.empty()) << "the composition has text to fuse";
    ctx->HostTerminateComposition();
    svc->OnCompositionTerminated(tsfmock::MockContext::kCookie, nullptr);

    /* The next document already holds the same text, with the caret after it. */
    tsfmock::MockContext *next = new tsfmock::MockContext();
    {
        tsfmock::MockRange *ins = new tsfmock::MockRange(next, 0, 0);
        ASSERT_EQ(ins->SetText(tsfmock::MockContext::kCookie, 0, fused.c_str(), -1), S_OK);
        ins->Release();
        tsfmock::MockRange *caret = new tsfmock::MockRange(next, (LONG)fused.size(), (LONG)fused.size());
        TF_SELECTION sel = {};
        sel.range = caret;
        ASSERT_EQ(next->SetSelection(tsfmock::MockContext::kCookie, 1, &sel), S_OK);
        caret->Release();
    }
    ASSERT_EQ(next->doc, fused);
    BOOL testEat = FALSE, downEat = FALSE;
    svc->OnTestKeyDown(next, 'R', 0, &testEat);
    svc->OnKeyDown(next, 'R', 0, &downEat);
    EXPECT_EQ(next->doc.compare(0, fused.size(), fused), 0) << "the new document's own text stays";
    EXPECT_EQ(next->doc.size(), fused.size() + Snap().display.size()) << "the composition lands after it";
    next->Release();
    Teardown();
}

TEST_F(PassthroughBoundaryTest, HangulModePasteLeavesThePastedTextBeforeTheComposition) {
    /* Issue #401: Ctrl+V's own chord boundary used to clear the pending-insert
     * note before the host pasted, so the next composition rewrote the paste. */
    _putenv_s("HUNMIN_TSF_TOGGLE_KEYS", "v1:21:0");
    Begin();
    ASSERT_TRUE(Snap().hangulMode) << "paste case starts in Hangul mode";
    g_mockKeyState[VK_CONTROL & 0xFF] = (SHORT)-32768;
    Key('V');
    g_mockKeyState[VK_CONTROL & 0xFF] = 0;
    HostInsert("paste", true);
    ASSERT_EQ(ctx->doc, L"paste") << "the host owns the pasted text";
    Type("rk"); /* dubeolsik: 가 */
    Key(VK_SPACE);
    EXPECT_EQ(ctx->doc, utf8Of("paste\uAC00")) << "the pasted text must survive the next composition";
    Teardown();
}

TEST_F(PassthroughBoundaryTest, FocusSwitchWithinTheSameDocumentStillReAdopts) {
    /* Issue #401 / FE23: a second view of ONE document (the same document
     * manager, another context object) keeps the fused-copy note, so the
     * composition continues the word instead of appending after it. */
    _putenv_s("HUNMIN_TSF_TOGGLE_KEYS", "v1:21:0");
    Begin();
    Type("dk"); /* dubeolsik: 아 */
    const std::wstring fused = ctx->compositionText;
    ASSERT_FALSE(fused.empty()) << "the composition has text to fuse";
    ctx->HostTerminateComposition();
    svc->OnCompositionTerminated(tsfmock::MockContext::kCookie, nullptr);

    tsfmock::MockContext *next = new tsfmock::MockContext();
    next->docMgr = dm; /* the same document seen through another context */
    {
        tsfmock::MockRange *ins = new tsfmock::MockRange(next, 0, 0);
        ASSERT_EQ(ins->SetText(tsfmock::MockContext::kCookie, 0, fused.c_str(), -1), S_OK);
        ins->Release();
        tsfmock::MockRange *caret = new tsfmock::MockRange(next, (LONG)fused.size(), (LONG)fused.size());
        TF_SELECTION sel = {};
        sel.range = caret;
        ASSERT_EQ(next->SetSelection(tsfmock::MockContext::kCookie, 1, &sel), S_OK);
        caret->Release();
    }
    BOOL testEat = FALSE, downEat = FALSE;
    svc->OnTestKeyDown(next, 'R', 0, &testEat);
    svc->OnKeyDown(next, 'R', 0, &downEat);
    EXPECT_EQ(next->doc, Snap().display) << "the fused copy is replaced by the continued composition";
    EXPECT_EQ(next->doc.size(), fused.size()) << "nothing was appended after the copy";
    next->Release();
    Teardown();
}

/* FE23 (#518): switching to another document/app keeps
 * the first document's layer and BackSpace snapshot history; the other document
 * gets fresh isolated state, and returning continues A with typing/BackSpace. */
TEST_F(PassthroughBoundaryTest, DifferentDocumentSwitchRetainsAForReturnContinuation) {
    _putenv_s("HUNMIN_TSF_TOGGLE_KEYS", "v1:21:0");
    Begin();
    ASSERT_EQ(tm->SetFocus(dm), S_OK);
    Type("rks"); /* dubeolsik: 간 composing */
    ASSERT_EQ(Snap().display, utf8Of("간"));
    const std::wstring aDoc = ctx->doc;
    const int aEnds = ctx->compositionEnds;

    /* Switch to another document B; B is fresh and cannot see A's word. */
    tsfmock::MockContext *ctxB = new tsfmock::MockContext();
    tsfmock::MockDocumentMgr *dmB = new tsfmock::MockDocumentMgr(ctxB);
    ASSERT_EQ(tm->SetFocus(dmB), S_OK);
    svc->OnSetFocus(dmB, nullptr);
    EXPECT_TRUE(Snap().display.empty()) << "B starts with fresh state, not A's word";
    BOOL testEat = FALSE, downEat = FALSE;
    svc->OnTestKeyDown(ctxB, 'D', 0, &testEat);
    svc->OnKeyDown(ctxB, 'D', 0, &downEat);
    EXPECT_TRUE(testEat);
    EXPECT_TRUE(downEat);
    const std::wstring bDisplay = Snap().display;
    EXPECT_FALSE(bDisplay.empty());
    EXPECT_NE(bDisplay, utf8Of("간"));
    EXPECT_EQ(ctx->doc, aDoc) << "B's typing did not change A's document";
    EXPECT_EQ(ctx->compositionEnds, aEnds) << "A's composition stayed live while away";

    /* Return to A: the same composition/word/snapshots continue. */
    ASSERT_EQ(tm->SetFocus(dm), S_OK);
    svc->OnSetFocus(dm, nullptr);
    EXPECT_EQ(Snap().display, utf8Of("간"));
    BOOL backEat = FALSE;
    Key(VK_BACK, &backEat);
    EXPECT_TRUE(backEat) << "BackSpace pops the preserved snapshot";
    EXPECT_EQ(Snap().display, utf8Of("가"));
    BOOL sEat = FALSE;
    Key((WPARAM)'S', &sEat);
    EXPECT_TRUE(sEat);
    EXPECT_EQ(Snap().display, utf8Of("간"));
    EXPECT_EQ(ctx->compositionEnds, aEnds) << "A's composition was never ended/recreated by the switch";
    EXPECT_EQ(ctxB->doc, bDisplay) << "returning to A left B's document untouched";

    /* Candidate choice and boundary/commit are also continuable after return. */
    Key(VK_HANJA);
    ASSERT_TRUE(Snap().candActive);
    ASSERT_GT(Snap().candCount, 1);
    const std::string chosen(hunmin_suggest_text(Snap().ctx, 1));
    ASSERT_FALSE(chosen.empty());
    Key((WPARAM)'2'); /* choose candidate 1 in A's restored list */
    const std::wstring chosenWide = utf8Of(chosen.c_str());
    EXPECT_EQ(ctx->doc, chosenWide) << "A's own candidate committed, not B's";
    BOOL rEat = FALSE, kEat = FALSE;
    Key((WPARAM)'R', &rEat);
    Key((WPARAM)'K', &kEat);
    EXPECT_TRUE(rEat);
    EXPECT_TRUE(kEat);
    BOOL spaceEat = FALSE;
    Key(VK_SPACE, &spaceEat);
    EXPECT_FALSE(spaceEat) << "space is the boundary key passed to the app";
    EXPECT_EQ(ctx->doc, chosenWide + utf8Of("가")) << "Boundary/commit delivered the next word once";
    EXPECT_FALSE(Snap().candActive);

    tm->SetFocus(nullptr);
    dmB->Release();
    ctxB->Release();
    Teardown();
}

/* FE23: returning to the same document through a different top context
 * reconciles the restored state immediately (old composition detached with
 * same-document view handling, current context adopted) instead of leaving a
 * stale lastCtx for the next key to trip over. */
TEST_F(PassthroughBoundaryTest, ReturnViaDifferentTopContextOfSameDocumentReconciles) {
    _putenv_s("HUNMIN_TSF_TOGGLE_KEYS", "v1:21:0");
    Begin();
    ASSERT_EQ(tm->SetFocus(dm), S_OK);
    Type("rk"); /* 가 composing in the original view */
    ASSERT_EQ(Snap().display, utf8Of("가"));
    const int endsBefore = ctx->compositionEnds;

    tsfmock::MockContext *ctxB = new tsfmock::MockContext();
    tsfmock::MockDocumentMgr *dmB = new tsfmock::MockDocumentMgr(ctxB);
    ASSERT_EQ(tm->SetFocus(dmB), S_OK);
    svc->OnSetFocus(dmB, nullptr);

    /* A is parked; return to document dm through a second top context. */
    tsfmock::MockContext *view = new tsfmock::MockContext();
    view->docMgr = dm;
    dm->SetTopContext(view);
    ASSERT_EQ(tm->SetFocus(dm), S_OK);
    svc->OnSetFocus(dm, nullptr);
    EXPECT_EQ(ctx->compositionEnds, endsBefore + 1)
        << "same-document view handling detaches the old view's composition on restore";
    EXPECT_EQ(Snap().display, std::wstring()) << "old composition was not left stale on the new view";

    BOOL testEat = TRUE, downEat = TRUE;
    svc->OnTestKeyDown(view, 'S', 0, &testEat);
    svc->OnKeyDown(view, 'S', 0, &downEat);
    EXPECT_TRUE(testEat);
    EXPECT_TRUE(downEat);
    EXPECT_EQ(Snap().display, utf8Of("ㄴ")) << "new view starts from a clean composing state";
    dm->SetTopContext(ctx);
    tm->SetFocus(nullptr);
    view->Release();
    dmB->Release();
    ctxB->Release();
    Teardown();
}

/* FE23: closing/destroying a document disposes its active or parked state:
 * parked compositions are ended and returning to the document starts fresh
 * instead of restoring dead state. */
TEST_F(PassthroughBoundaryTest, UninitDocumentMgrDisposesActiveAndParkedState) {
    _putenv_s("HUNMIN_TSF_TOGGLE_KEYS", "v1:21:0");
    Begin();
    ASSERT_EQ(tm->SetFocus(dm), S_OK);
    Type("rk");
    ASSERT_EQ(Snap().display, utf8Of("가"));
    const int activeEnds = ctx->compositionEnds;
    svc->OnUninitDocumentMgr(dm);
    EXPECT_EQ(ctx->compositionEnds, activeEnds + 1) << "active composition ended on document close";
    EXPECT_EQ(Snap().composition, nullptr);
    EXPECT_TRUE(Snap().display.empty());
    /* The next focused key creates a fresh state for the next document. */
    BOOL testEat = FALSE, downEat = FALSE;
    svc->OnTestKeyDown(ctx, 'S', 0, &testEat);
    svc->OnKeyDown(ctx, 'S', 0, &downEat);
    EXPECT_TRUE(testEat);
    EXPECT_TRUE(downEat);
    EXPECT_EQ(Snap().display, utf8Of("ㄴ"));
    Teardown();

    /* Parked document: close A while B is active. */
    Begin();
    ASSERT_EQ(tm->SetFocus(dm), S_OK);
    Type("rk");
    ASSERT_EQ(Snap().display, utf8Of("가"));
    const int parkedEnds = ctx->compositionEnds;
    tsfmock::MockContext *ctxB = new tsfmock::MockContext();
    tsfmock::MockDocumentMgr *dmB = new tsfmock::MockDocumentMgr(ctxB);
    ASSERT_EQ(tm->SetFocus(dmB), S_OK);
    svc->OnSetFocus(dmB, nullptr);
    svc->OnUninitDocumentMgr(dm);
    EXPECT_EQ(ctx->compositionEnds, parkedEnds + 1) << "parked composition ended on document close";
    /* Returning to the closed document's manager cannot restore the old word. */
    ASSERT_EQ(tm->SetFocus(dm), S_OK);
    svc->OnSetFocus(dm, nullptr);
    EXPECT_TRUE(Snap().display.empty()) << "closed document state was disposed, not restored";
    BOOL t2 = FALSE, d2 = FALSE;
    svc->OnTestKeyDown(ctx, 'S', 0, &t2);
    svc->OnKeyDown(ctx, 'S', 0, &d2);
    EXPECT_TRUE(t2);
    EXPECT_TRUE(d2);
    EXPECT_EQ(Snap().display, utf8Of("ㄴ"));
    tm->SetFocus(nullptr);
    dmB->Release();
    ctxB->Release();
    Teardown();
}

/* FE23: a host termination of a parked document's composition is routed to
 * that document; it must not mutate the active document, and returning to the
 * parked document must recover its own fused copy instead of a dead pointer. */
TEST_F(PassthroughBoundaryTest, ParkedCompositionTerminationIsIsolatedAndRecovered) {
    _putenv_s("HUNMIN_TSF_TOGGLE_KEYS", "v1:21:0");
    Begin();
    ASSERT_EQ(tm->SetFocus(dm), S_OK);
    Type("rk");
    ASSERT_EQ(Snap().display, utf8Of("가"));
    ITfComposition *compA = Snap().composition;
    ASSERT_NE(compA, nullptr);

    tsfmock::MockContext *ctxB = new tsfmock::MockContext();
    tsfmock::MockDocumentMgr *dmB = new tsfmock::MockDocumentMgr(ctxB);
    ASSERT_EQ(tm->SetFocus(dmB), S_OK);
    svc->OnSetFocus(dmB, nullptr);
    BOOL bTest = FALSE, bDown = FALSE;
    svc->OnTestKeyDown(ctxB, 'D', 0, &bTest);
    svc->OnKeyDown(ctxB, 'D', 0, &bDown);
    ASSERT_TRUE(bTest);
    ASSERT_TRUE(bDown);
    const std::wstring bDisplay = Snap().display;
    const std::wstring bDoc = ctxB->doc;
    ITfComposition *compB = Snap().composition;
    ASSERT_NE(compB, nullptr);
    ASSERT_FALSE(bDoc.empty());

    /* The host terminates A's parked composition while B is active. */
    ctx->HostTerminateComposition();
    svc->OnCompositionTerminated(tsfmock::MockContext::kCookie, compA);
    EXPECT_EQ(Snap().display, bDisplay) << "B's composition display untouched";
    EXPECT_EQ(ctxB->doc, bDoc) << "B's document untouched";
    EXPECT_EQ(Snap().composition, compB) << "B's live composition untouched";
    EXPECT_TRUE(ctxB->compositionActive);

    /* Return to A: its dead composition is not restored; its fused copy is
     * re-adopted so the next key replaces it instead of appending. */
    ASSERT_EQ(tm->SetFocus(dm), S_OK);
    svc->OnSetFocus(dm, nullptr);
    EXPECT_EQ(Snap().composition, nullptr);
    EXPECT_EQ(Snap().display, utf8Of("가"));
    BOOL aTest = FALSE, aDown = FALSE;
    svc->OnTestKeyDown(ctx, 'S', 0, &aTest);
    svc->OnKeyDown(ctx, 'S', 0, &aDown);
    EXPECT_TRUE(aTest);
    EXPECT_TRUE(aDown);
    EXPECT_EQ(ctx->doc, Snap().display)
        << "recovered A composition replaces its host-fused copy";
    tm->SetFocus(nullptr);
    dmB->Release();
    ctxB->Release();
    Teardown();
}

/* FE23: an explicit configuration reset on the active document ends its live
 * composition instead of leaving the old composition range alive while the
 * layer is rebuilt. */
TEST_F(PassthroughBoundaryTest, ActiveConfigApplyEndsLiveComposition) {
    _putenv_s("HUNMIN_TSF_TOGGLE_KEYS", "v1:21:0");
    Begin("dubeolsik");
    ASSERT_EQ(tm->SetFocus(dm), S_OK);
    Type("rk");
    ASSERT_NE(Snap().composition, nullptr);
    ASSERT_TRUE(ctx->compositionActive);
    const std::wstring docBefore = ctx->doc;
    const size_t insertionsBefore = ctx->insertions.size();
    ASSERT_FALSE(docBefore.empty());
    const int endsBefore = ctx->compositionEnds;

    svc->ApplyConfigStore();
    EXPECT_EQ(ctx->compositionEnds, endsBefore + 1)
        << "ApplyConfigStore ended the active host composition";
    EXPECT_FALSE(ctx->compositionActive);
    EXPECT_EQ(Snap().composition, nullptr);
    EXPECT_TRUE(Snap().display.empty()) << "the rebuilt layer starts clean";
    EXPECT_EQ(ctx->doc, docBefore) << "the buffered word stayed in the document once";
    EXPECT_EQ(ctx->insertions.size(), insertionsBefore)
        << "config apply did not duplicate an insertion";

    BOOL t = FALSE, d = FALSE;
    svc->OnTestKeyDown(ctx, 'R', 0, &t);
    svc->OnKeyDown(ctx, 'R', 0, &d);
    EXPECT_TRUE(t);
    EXPECT_TRUE(d);
    EXPECT_EQ(Snap().display, utf8Of("ㄱ")) << "typing continues on the rebuilt layer";
    Teardown();
}

/* FE23: Hanja candidate state is per-document; B's Hanja activity cannot
 * overwrite A's preserved candidate list/session. */
TEST_F(PassthroughBoundaryTest, HanjaCandidateListIsIsolatedAcrossDocuments) {
    _putenv_s("HUNMIN_TSF_TOGGLE_KEYS", "v1:21:0");
    Begin("dubeolsik");
    ASSERT_EQ(tm->SetFocus(dm), S_OK);
    Type("rk"); /* 가 */
    Key(VK_HANJA);
    ASSERT_TRUE(Snap().candActive);
    ASSERT_GT(Snap().candCount, 1);
    const int aCount = Snap().candCount;
    const std::string aCandidate1(hunmin_suggest_text(Snap().ctx, 1));
    ASSERT_FALSE(aCandidate1.empty());

    tsfmock::MockContext *ctxB = new tsfmock::MockContext();
    tsfmock::MockDocumentMgr *dmB = new tsfmock::MockDocumentMgr(ctxB);
    ASSERT_EQ(tm->SetFocus(dmB), S_OK);
    svc->OnSetFocus(dmB, nullptr);
    BOOL t = FALSE, d = FALSE;
    svc->OnTestKeyDown(ctxB, 'T', 0, &t);
    svc->OnKeyDown(ctxB, 'T', 0, &d);
    svc->OnTestKeyDown(ctxB, 'K', 0, &t);
    svc->OnKeyDown(ctxB, 'K', 0, &d);
    EXPECT_EQ(Snap().display, utf8Of("사"));
    BOOL ht = FALSE, hd = FALSE;
    svc->OnTestKeyDown(ctxB, VK_HANJA, 0, &ht);
    svc->OnKeyDown(ctxB, VK_HANJA, 0, &hd);
    ASSERT_TRUE(ht);
    ASSERT_TRUE(hd);
    ASSERT_TRUE(Snap().candActive);
    const std::string bCandidate1(hunmin_suggest_text(Snap().ctx, 1));
    ASSERT_FALSE(bCandidate1.empty());
    ASSERT_NE(aCandidate1, bCandidate1);

    /* Return to A: its own list/session is restored and its candidate commits. */
    ASSERT_EQ(tm->SetFocus(dm), S_OK);
    svc->OnSetFocus(dm, nullptr);
    ASSERT_TRUE(Snap().candActive);
    EXPECT_EQ(Snap().candCount, aCount);
    EXPECT_EQ(std::string(hunmin_suggest_text(Snap().ctx, 1)), aCandidate1);
    Key((WPARAM)'2');
    EXPECT_EQ(ctx->doc, utf8Of(aCandidate1.c_str()))
        << "A committed its own preserved Hanja candidate, not B's";
    tm->SetFocus(nullptr);
    dmB->Release();
    ctxB->Release();
    Teardown();
}

/* FE23: disposing a parked document must not clear the active document's
 * process-global legacy Hanja list/session. A selected Hanja candidate leaves
 * A's conversion object allocated; disposing A while B has a live list used
 * to cancel that conversion and wipe B's list. */
TEST_F(PassthroughBoundaryTest, ParkedTeardownKeepsActiveLegacyHanjaList) {
    _putenv_s("HUNMIN_TSF_TOGGLE_KEYS", "v1:21:0");
    Begin("dubeolsik");
    ASSERT_EQ(tm->SetFocus(dm), S_OK);
    Type("rk"); /* 가 */
    Key(VK_HANJA);
    ASSERT_TRUE(Snap().candActive);
    ASSERT_GT(Snap().candCount, 1);
    Key((WPARAM)'1'); /* A runs a Hanja conversion; conv_ stays allocated */

    tsfmock::MockContext *ctxB = new tsfmock::MockContext();
    tsfmock::MockDocumentMgr *dmB = new tsfmock::MockDocumentMgr(ctxB);
    ASSERT_EQ(tm->SetFocus(dmB), S_OK);
    svc->OnSetFocus(dmB, nullptr);
    BOOL t = FALSE, d = FALSE;
    svc->OnTestKeyDown(ctxB, 'T', 0, &t);
    svc->OnKeyDown(ctxB, 'T', 0, &d);
    svc->OnTestKeyDown(ctxB, 'K', 0, &t);
    svc->OnKeyDown(ctxB, 'K', 0, &d);
    ASSERT_EQ(Snap().display, utf8Of("사"));
    svc->OnTestKeyDown(ctxB, VK_HANJA, 0, &t);
    svc->OnKeyDown(ctxB, VK_HANJA, 0, &d);
    ASSERT_TRUE(Snap().candActive);
    const int bCount = Snap().candCount;
    const std::string bCandidate1(hunmin_suggest_text(Snap().ctx, 1));
    ASSERT_FALSE(bCandidate1.empty());

    /* Parked A is disposed while B is active with its own list. */
    svc->OnUninitDocumentMgr(dm);
    EXPECT_TRUE(Snap().candActive) << "B's candidate window stays open";
    EXPECT_EQ(Snap().candCount, bCount);
    EXPECT_EQ(std::string(hunmin_suggest_text(Snap().ctx, 1)), bCandidate1)
        << "A's teardown must not clear B's active legacy list";

    /* B still steps/selects its own candidate after A's teardown. */
    svc->OnTestKeyDown(ctxB, (WPARAM)'2', 0, &t);
    svc->OnKeyDown(ctxB, (WPARAM)'2', 0, &d);
    EXPECT_EQ(ctxB->doc, utf8Of(bCandidate1.c_str()))
        << "B committed its own candidate after parked A was disposed";
    tm->SetFocus(nullptr);
    dmB->Release();
    ctxB->Release();
    Teardown();
}

/* FE23: when B is temporarily unfocused (its candidate flow already parked),
 * disposing a parked A or terminating A's parked composition must keep B's
 * legacy Hanja snapshot until the actual focus return, not consume it and
 * cancel B's list on return. */
TEST_F(PassthroughBoundaryTest, TemporarilyUnfocusedParkedTeardownKeepsActiveHanjaList) {
    _putenv_s("HUNMIN_TSF_TOGGLE_KEYS", "v1:21:0");
    for (int mode = 0; mode < 2; ++mode) {
        SCOPED_TRACE(mode ? "parked composition termination" : "parked document teardown");
        Begin("dubeolsik");
        ASSERT_EQ(tm->SetFocus(dm), S_OK);
        Type("rk"); /* A native composition 가 */
        ITfComposition *compA = Snap().composition;
        ASSERT_NE(compA, nullptr);

        tsfmock::MockContext *ctxB = new tsfmock::MockContext();
        tsfmock::MockDocumentMgr *dmB = new tsfmock::MockDocumentMgr(ctxB);
        ASSERT_EQ(tm->SetFocus(dmB), S_OK);
        svc->OnSetFocus(dmB, nullptr);
        BOOL t = FALSE, d = FALSE;
        svc->OnTestKeyDown(ctxB, 'T', 0, &t);
        svc->OnKeyDown(ctxB, 'T', 0, &d);
        svc->OnTestKeyDown(ctxB, 'K', 0, &t);
        svc->OnKeyDown(ctxB, 'K', 0, &d);
        ASSERT_EQ(Snap().display, utf8Of("사"));
        svc->OnTestKeyDown(ctxB, VK_HANJA, 0, &t);
        svc->OnKeyDown(ctxB, VK_HANJA, 0, &d);
        ASSERT_TRUE(Snap().candActive);
        const int bCount = Snap().candCount;
        const std::string bCandidate1(hunmin_suggest_text(Snap().ctx, 1));
        ASSERT_FALSE(bCandidate1.empty());

        /* B's window loses focus: its candidate flow is parked while B stays
         * the active document. A remains parked behind it. */
        tm->SetFocus(nullptr);
        svc->OnSetFocus(static_cast<ITfDocumentMgr *>(nullptr), nullptr);
        if (mode == 0) {
            svc->OnUninitDocumentMgr(dm);
        } else {
            ctx->HostTerminateComposition();
            svc->OnCompositionTerminated(tsfmock::MockContext::kCookie, compA);
        }

        /* B's focus returns: its list and session are still intact. */
        ASSERT_EQ(tm->SetFocus(dmB), S_OK);
        svc->OnSetFocus(dmB, nullptr);
        ASSERT_TRUE(Snap().candActive);
        EXPECT_EQ(Snap().candCount, bCount);
        EXPECT_EQ(std::string(hunmin_suggest_text(Snap().ctx, 1)), bCandidate1)
            << "unfocused B's legacy list survives A's exchange";
        svc->OnTestKeyDown(ctxB, (WPARAM)'2', 0, &t);
        svc->OnKeyDown(ctxB, (WPARAM)'2', 0, &d);
        EXPECT_EQ(ctxB->doc, utf8Of(bCandidate1.c_str()))
            << "B still commits its preserved candidate after return";
        tm->SetFocus(nullptr);
        dmB->Release();
        ctxB->Release();
        Teardown();
    }
}

/* FE23: the legacy prefix conversion session (g_session) is also preserved
 * across a temporary focus loss plus parked A teardown; step after return uses
 * the restored session buffer, not only the candidate list text. */
TEST_F(PassthroughBoundaryTest, TemporarilyUnfocusedParkedTeardownKeepsActivePrefixSession) {
    _putenv_s("HUNMIN_TSF_TOGGLE_KEYS", "v1:21:0");
    for (int mode = 0; mode < 2; ++mode) {
        SCOPED_TRACE(mode ? "parked composition termination" : "parked document teardown");
        Begin("dubeolsik");
        ASSERT_EQ(tm->SetFocus(dm), S_OK);
        Type("rk");
        ITfComposition *compA = Snap().composition;
        ASSERT_NE(compA, nullptr);

        tsfmock::MockContext *ctxB = new tsfmock::MockContext();
        tsfmock::MockDocumentMgr *dmB = new tsfmock::MockDocumentMgr(ctxB);
        ASSERT_EQ(tm->SetFocus(dmB), S_OK);
        svc->OnSetFocus(dmB, nullptr);
        ASSERT_GT(hunmin_suggest_prefix(Snap().ctx, "대한민국의"), 0);
        const int longest = hunmin_suggest_consumed(Snap().ctx, 1);
        ASSERT_EQ(longest, (int)strlen("대한민국"));

        tm->SetFocus(nullptr);
        svc->OnSetFocus(static_cast<ITfDocumentMgr *>(nullptr), nullptr);
        if (mode == 0) {
            svc->OnUninitDocumentMgr(dm);
        } else {
            ctx->HostTerminateComposition();
            svc->OnCompositionTerminated(tsfmock::MockContext::kCookie, compA);
        }
        ASSERT_EQ(tm->SetFocus(dmB), S_OK);
        svc->OnSetFocus(dmB, nullptr);

        EXPECT_STREQ(hunmin_suggest_text(Snap().ctx, 0), "대한민국의");
        EXPECT_EQ(hunmin_suggest_consumed(Snap().ctx, 1), longest);
        ASSERT_GT(hunmin_suggest_step(Snap().ctx, -1), 0);
        EXPECT_EQ(hunmin_suggest_consumed(Snap().ctx, 1), (int)strlen("대한"))
            << "step uses B's restored prefix session";
        ASSERT_GT(hunmin_suggest_step(Snap().ctx, 1), 0);
        EXPECT_EQ(hunmin_suggest_consumed(Snap().ctx, 1), longest);

        tm->SetFocus(nullptr);
        dmB->Release();
        ctxB->Release();
        Teardown();
    }
}

/* FE23: config reset is an explicit teardown boundary. It must clear legacy
 * process-global list/session state even when the active flow is temporarily
 * unfocused and a retained document is disposed afterwards, so returning to
 * focus cannot restore the pre-reset prefix/list. */
TEST_F(PassthroughBoundaryTest, ApplyConfigResetDiscardsLegacyStateWithRetainedDocument) {
    _putenv_s("HUNMIN_TSF_TOGGLE_KEYS", "v1:21:0");
    for (int unfocused = 0; unfocused < 2; ++unfocused) {
        SCOPED_TRACE(unfocused ? "active unfocused" : "active focused");
        Begin("dubeolsik");
        ASSERT_EQ(tm->SetFocus(dm), S_OK);
        Type("rk"); /* A parked composition */

        tsfmock::MockContext *ctxB = new tsfmock::MockContext();
        tsfmock::MockDocumentMgr *dmB = new tsfmock::MockDocumentMgr(ctxB);
        ASSERT_EQ(tm->SetFocus(dmB), S_OK);
        svc->OnSetFocus(dmB, nullptr);
        ASSERT_GT(hunmin_suggest_prefix(Snap().ctx, "대한민국의"), 0);
        ASSERT_EQ(hunmin_suggest_consumed(Snap().ctx, 1), (int)strlen("대한민국"));

        if (unfocused) {
            tm->SetFocus(nullptr);
            svc->OnSetFocus(static_cast<ITfDocumentMgr *>(nullptr), nullptr);
        }
        svc->ApplyConfigStore();
        if (unfocused) {
            ASSERT_EQ(tm->SetFocus(dmB), S_OK);
            svc->OnSetFocus(dmB, nullptr);
        }

        EXPECT_EQ(hunmin_suggest_consumed(Snap().ctx, 1), 0)
            << "config reset discarded the legacy prefix session";
        EXPECT_EQ(std::string(hunmin_suggest_text(Snap().ctx, 0)), "")
            << "config reset cleared the legacy list";
        EXPECT_EQ(hunmin_suggest_step(Snap().ctx, -1), 0)
            << "no stale prefix session survives config reset";

        tm->SetFocus(nullptr);
        dmB->Release();
        ctxB->Release();
        Teardown();
    }
}

/* Issue #420 (tier F1): the recorded run was keys arriving for a document
 * whose context was not the top of the focused document manager (the live log
 * shows TM-OnSetFocus alternating between two document managers and every key
 * consumed without a write). The required behaviour: while no edit context has
 * keyboard focus the key reaches the host unchanged (not eaten, not fed to the
 * layer, no composition), and the layer holds nothing for the next focused key
 * to release. */
TEST_F(PassthroughBoundaryTest, KeysForAnUnfocusedDocumentPassThroughAndAreNotBuffered) {
    _putenv_s("HUNMIN_TSF_TOGGLE_KEYS", "v1:21:0");
    Begin();
    tsfmock::MockContext *otherCtx = new tsfmock::MockContext();
    tsfmock::MockDocumentMgr *otherDm = new tsfmock::MockDocumentMgr(otherCtx);
    otherCtx->AddRef();
    ASSERT_EQ(tm->SetFocus(otherDm), S_OK) << "focus moves to another document";

    const WPARAM unfocused[] = {'H', 'F', 'W', 'L'};
    for (WPARAM vk : unfocused) {
        BOOL testEat = TRUE, downEat = TRUE;
        svc->OnTestKeyDown(ctx, vk, 0, &testEat);
        svc->OnKeyDown(ctx, vk, 0, &downEat);
        EXPECT_EQ(testEat, FALSE) << "key " << (unsigned long)vk << " must pass the test phase unclaimed";
        EXPECT_EQ(downEat, FALSE) << "key " << (unsigned long)vk << " must pass the down phase unclaimed";
        if (!testEat && !downEat)
            ++ctx->keyForwards;
    }
    EXPECT_EQ(ctx->keyForwards, 4) << "every key that arrived without focus reached the host unchanged";
    EXPECT_TRUE(ctx->doc.empty()) << "no composition text was written while unfocused";
    EXPECT_EQ(ctx->compositionStarts, 0) << "no composition started while unfocused";
    EXPECT_FALSE(Snap().candActive) << "no candidate window opened while unfocused";
    EXPECT_TRUE(Snap().display.empty()) << "the layer holds no display after unfocused keys";
    EXPECT_TRUE(Snap().finished.empty()) << "the layer holds no finished word after unfocused keys";
    EXPECT_TRUE(Snap().composing.empty()) << "the layer holds no in-flight syllable after unfocused keys";

    /* Focus returns to the key's document: the first focused key starts a
     * fresh one-character composition, releasing no buffered display. */
    ASSERT_EQ(tm->SetFocus(dm), S_OK) << "focus returns to the original document";
    BOOL testEat = TRUE, downEat = TRUE;
    svc->OnTestKeyDown(ctx, 'R', 0, &testEat);
    svc->OnKeyDown(ctx, 'R', 0, &downEat);
    EXPECT_EQ(testEat, TRUE) << "the focused composing key is claimed";
    EXPECT_EQ(downEat, TRUE) << "the focused composing key is consumed";
    EXPECT_EQ(ctx->compositionStarts, 1) << "the first focused key starts one fresh composition";
    EXPECT_EQ(Snap().display, utf8Of("\xE3\x84\xB1"))
        << "the composition shows one character, not a buffered display released into it";
    EXPECT_EQ(Snap().finished, std::wstring()) << "nothing was held before the focused key";
    EXPECT_EQ(ctx->doc, utf8Of("\xE3\x84\xB1")) << "the fresh composition holds one character in the document";

    otherDm->Release();
    otherCtx->Release();
    Teardown();
}

/* FE23 (#518): temporary keystroke focus loss (another
 * app/window) keeps the same editor's word, composition and snapshot history;
 * keys while unfocused still pass through (FE23), and the same editor's return
 * continues with typing/BackSpace. */
TEST_F(PassthroughBoundaryTest, KeystrokeFocusLossRetainsInFlightWordForReturn) {
    _putenv_s("HUNMIN_TSF_TOGGLE_KEYS", "v1:21:0");
    Begin();
    ASSERT_EQ(tm->SetFocus(dm), S_OK);
    Type("rk"); /* dubeolsik: 가 composing */
    ASSERT_EQ(Snap().display, utf8Of("가")) << "a word is in flight before focus leaves";
    ASSERT_EQ(ctx->compositionStarts, 1);
    const std::wstring docBefore = ctx->doc;
    const int endsBefore = ctx->compositionEnds;

    svc->OnSetFocus(FALSE); /* ITfKeyEventSink::OnSetFocus(FALSE) */
    EXPECT_EQ(Snap().display, utf8Of("가")) << "the in-flight word survives temporary focus loss";
    EXPECT_EQ(ctx->compositionEnds, endsBefore) << "the live composition is not ended";
    EXPECT_TRUE(ctx->compositionActive);
    EXPECT_EQ(ctx->doc, docBefore) << "focus loss writes nothing";

    for (WPARAM vk : {WPARAM('H'), WPARAM('F')}) {
        BOOL testEat = TRUE, downEat = TRUE;
        svc->OnTestKeyDown(ctx, vk, 0, &testEat);
        svc->OnKeyDown(ctx, vk, 0, &downEat);
        EXPECT_EQ(testEat, FALSE);
        EXPECT_EQ(downEat, FALSE);
        if (!testEat && !downEat)
            ++ctx->keyForwards;
    }
    EXPECT_EQ(ctx->keyForwards, 2) << "keys while the keystroke sink has no focus pass through";
    EXPECT_EQ(Snap().display, utf8Of("가")) << "no unfocused key disturbed the preserved word";

    svc->OnSetFocus(TRUE);
    BOOL testEat = TRUE, downEat = TRUE;
    svc->OnTestKeyDown(ctx, VK_BACK, 0, &testEat);
    svc->OnKeyDown(ctx, VK_BACK, 0, &downEat);
    EXPECT_EQ(testEat, TRUE) << "BackSpace on return pops the preserved snapshot";
    EXPECT_EQ(downEat, TRUE);
    EXPECT_EQ(Snap().display, utf8Of("ㄱ")) << "BackSpace popped the last key on the preserved stack";
    BOOL kEat = FALSE;
    Key((WPARAM)'K', &kEat);
    EXPECT_TRUE(kEat);
    EXPECT_EQ(Snap().display, utf8Of("가")) << "typing continues the same word after return";
    EXPECT_EQ(ctx->compositionStarts, 1) << "the same composition continued, no fresh composition";
    Teardown();
}

/* FE23: thread-manager null focus loss (a temporary window switch) retains
 * the same editor's word and is idempotent with the key-sink OnSetFocus(FALSE)
 * path; unfocused keys still pass through untouched. */
TEST_F(PassthroughBoundaryTest, ThreadMgrNullFocusLossRetainsInFlightWordWithoutWriting) {
    _putenv_s("HUNMIN_TSF_TOGGLE_KEYS", "v1:21:0");
    Begin();
    ASSERT_EQ(tm->SetFocus(dm), S_OK);
    Type("rk"); /* dubeolsik: 가 composing */
    ASSERT_EQ(Snap().display, utf8Of("가")) << "a word is in flight before focus leaves";
    ASSERT_EQ(ctx->compositionStarts, 1);
    const int endsBefore = ctx->compositionEnds;
    const size_t insertsBefore = ctx->insertions.size();
    const std::wstring docBefore = ctx->doc;
    const ITfComposition *compositionBefore = Snap().composition;
    ASSERT_NE(compositionBefore, nullptr);

    svc->OnSetFocus(static_cast<ITfDocumentMgr *>(nullptr), dm);
    EXPECT_EQ(Snap().display, utf8Of("가")) << "the in-flight word survives temporary focus loss";
    EXPECT_EQ(Snap().composition, compositionBefore);
    EXPECT_EQ(ctx->compositionEnds, endsBefore) << "the live composition is not ended";
    EXPECT_TRUE(ctx->compositionActive);
    EXPECT_EQ(ctx->doc, docBefore) << "focus loss writes nothing";
    EXPECT_EQ(ctx->insertions.size(), insertsBefore);

    /* Repeating through either overload is a no-op. */
    svc->OnSetFocus(FALSE);
    svc->OnSetFocus(static_cast<ITfDocumentMgr *>(nullptr), dm);
    EXPECT_EQ(ctx->compositionEnds, endsBefore);
    EXPECT_EQ(ctx->doc, docBefore);
    EXPECT_EQ(ctx->insertions.size(), insertsBefore);

    /* While the thread manager reports no focused document, FE23 keys still
     * pass through untouched and do not alter the preserved layer. */
    ASSERT_EQ(tm->SetFocus(nullptr), S_OK);
    for (WPARAM vk : {WPARAM('H'), WPARAM('F')}) {
        BOOL testEat = TRUE, downEat = TRUE;
        svc->OnTestKeyDown(ctx, vk, 0, &testEat);
        svc->OnKeyDown(ctx, vk, 0, &downEat);
        EXPECT_EQ(testEat, FALSE);
        EXPECT_EQ(downEat, FALSE);
        if (!testEat && !downEat)
            ++ctx->keyForwards;
    }
    EXPECT_EQ(ctx->keyForwards, 2);
    EXPECT_EQ(ctx->doc, docBefore);
    EXPECT_EQ(Snap().display, utf8Of("가"));
    Teardown();
}

/* FE23: after a null focus loss, returning to the SAME context continues the
 * preserved word and composition. */
TEST_F(PassthroughBoundaryTest, ThreadMgrNullFocusLossThenSameContextContinuesComposition) {
    _putenv_s("HUNMIN_TSF_TOGGLE_KEYS", "v1:21:0");
    Begin();
    ASSERT_EQ(tm->SetFocus(dm), S_OK);
    Type("rk"); /* 가 composing */
    ASSERT_EQ(Snap().display, utf8Of("가"));
    const int startsBefore = ctx->compositionStarts;
    const int endsBefore = ctx->compositionEnds;

    tm->SetFocus(nullptr);
    svc->OnSetFocus(static_cast<ITfDocumentMgr *>(nullptr), dm);
    EXPECT_EQ(Snap().display, utf8Of("가"));
    EXPECT_EQ(ctx->compositionEnds, endsBefore);

    /* Focus returns to the same document/context and typing continues. */
    ASSERT_EQ(tm->SetFocus(dm), S_OK);
    svc->OnSetFocus(static_cast<ITfDocumentMgr *>(dm), nullptr);
    BOOL testEat = TRUE, downEat = TRUE;
    svc->OnTestKeyDown(ctx, 'S', 0, &testEat);
    svc->OnKeyDown(ctx, 'S', 0, &downEat);
    EXPECT_EQ(testEat, TRUE);
    EXPECT_EQ(downEat, TRUE);
    EXPECT_EQ(ctx->compositionStarts, startsBefore) << "the existing composition continues";
    EXPECT_EQ(Snap().display, utf8Of("간")) << "the return key continues from 가";
    EXPECT_EQ(ctx->doc, utf8Of("간"));
    EXPECT_EQ(ctx->compositionText, utf8Of("간"));
    Teardown();
}

/* FE23: a host-fused note belongs to the same editor's in-flight state and
 * survives a temporary app/window switch, so a same-context return re-adopts
 * and replaces the fused copy instead of duplicating it. */
TEST_F(PassthroughBoundaryTest, ThreadMgrNullFocusLossRetainsFusedNoteOnSameContextReturn) {
    _putenv_s("HUNMIN_TSF_TOGGLE_KEYS", "v1:21:0");
    Begin();
    ASSERT_EQ(tm->SetFocus(dm), S_OK);
    Type("dk"); /* dubeolsik: 아 */
    const std::wstring fused = ctx->compositionText;
    ASSERT_FALSE(fused.empty()) << "the composition has text to fuse";
    ctx->HostTerminateComposition();
    svc->OnCompositionTerminated(tsfmock::MockContext::kCookie, nullptr);
    ASSERT_EQ(ctx->doc, fused);
    ASSERT_FALSE(Snap().display.empty()) << "the layer still holds the host-fused word";

    tm->SetFocus(nullptr);
    svc->OnSetFocus(static_cast<ITfDocumentMgr *>(nullptr), dm);
    EXPECT_FALSE(Snap().display.empty()) << "focus loss keeps the fused-word layer";

    ASSERT_EQ(tm->SetFocus(dm), S_OK);
    svc->OnSetFocus(static_cast<ITfDocumentMgr *>(dm), nullptr);
    BOOL testEat = FALSE, downEat = FALSE;
    svc->OnTestKeyDown(ctx, 'R', 0, &testEat);
    svc->OnKeyDown(ctx, 'R', 0, &downEat);
    ASSERT_TRUE(testEat);
    ASSERT_TRUE(downEat);
    EXPECT_EQ(ctx->doc, Snap().display) << "the preserved fused copy is replaced by the continued composition";
    EXPECT_EQ(ctx->doc.size(), fused.size()) << "nothing is appended after the preserved fused copy";
    Teardown();
}
