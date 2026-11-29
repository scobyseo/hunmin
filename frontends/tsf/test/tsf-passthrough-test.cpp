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
