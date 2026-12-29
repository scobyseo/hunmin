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

/* FE23 2026-12-29 amendment (#518): switching to another document/app keeps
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

    tm->SetFocus(nullptr);
    dmB->Release();
    ctxB->Release();
    Teardown();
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

/* FE23 2026-12-29 amendment (#518): temporary keystroke focus loss (another
 * app/window) keeps the same editor's word, composition and snapshot history;
 * keys while unfocused still pass through (TSF20), and the same editor's return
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

/* FE23 2026-12-29 amendment (#518): thread-manager null focus loss (a
 * temporary window switch) retains the same editor's word and is idempotent
 * with the key-sink OnSetFocus(FALSE) path; unfocused keys still pass through
 * untouched (TSF20). */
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

    svc->OnSetFocus(static_cast<ITfDocumentMgr *>(nullptr), dm);
    EXPECT_EQ(Snap().display, utf8Of("가")) << "the in-flight word survives temporary focus loss";
    EXPECT_EQ(Snap().composition, static_cast<ITfComposition *>(nullptr) == Snap().composition ? nullptr : Snap().composition);
    EXPECT_NE(Snap().composition, nullptr);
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

    /* While the thread manager reports no focused document, TSF20 keys still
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

/* FE23 2026-12-29 amendment (#518): after a null focus loss, returning to the
 * SAME context continues the preserved word and composition. */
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

/* FE23 2026-12-29 amendment (#518): a host-fused note belongs to the same
 * editor's in-flight state and survives a temporary app/window switch, so a
 * same-context return re-adopts and replaces the fused copy instead of
 * duplicating it. */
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
