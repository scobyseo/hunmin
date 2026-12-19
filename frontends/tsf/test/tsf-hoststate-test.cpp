/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * Tier F1, issue #412: the host-state debug log is parseable and present in
 * the mock. One word is typed, BackSpace is pressed twice (the first consumed
 * by the engine, the second declined and forwarded), then a key of passage.
 * The captured debug log must hold bs-state and comp-state lines whose offsets
 * are non-negative, and the document length must not grow across the consumed
 * BackSpace write.
 */
#include <gtest/gtest.h>

#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include <windows.h>

#include "tsf-candidate-fixture.h"

namespace {

struct HostStateCapture {
    std::string dir;
    std::string file;

    HostStateCapture() {
        char temp[MAX_PATH] = {0};
        const DWORD n = GetTempPathA(MAX_PATH, temp);
        if (n == 0 || n >= MAX_PATH)
            return;
        char name[64];
        std::snprintf(name, sizeof name, "hunmin-tsf-hoststate-%lu", (unsigned long)GetCurrentProcessId());
        dir = std::string(temp) + name;
        CreateDirectoryA(dir.c_str(), nullptr);
        file = dir + "\\hunmin-tsf-debug.log";
        _putenv_s("HUNMIN_TSF_LOG_DIR", dir.c_str());
        _putenv_s("HUNMIN_TSF_DEBUG_LOG", "1");
    }
    ~HostStateCapture() {
        _putenv_s("HUNMIN_TSF_DEBUG_LOG", "");
        _putenv_s("HUNMIN_TSF_LOG_DIR", "");
        if (!file.empty())
            DeleteFileA(file.c_str());
        if (!dir.empty())
            RemoveDirectoryA(dir.c_str());
    }

    std::vector<std::string> Lines() const {
        std::vector<std::string> lines;
        if (file.empty())
            return lines;
        FILE *f = std::fopen(file.c_str(), "rb");
        if (!f)
            return lines;
        char buf[2048];
        while (std::fgets(buf, sizeof buf, f)) {
            std::string line(buf);
            while (!line.empty() && (line.back() == '\n' || line.back() == '\r'))
                line.pop_back();
            lines.push_back(line);
        }
        std::fclose(f);
        return lines;
    }
};

static std::string StripTimestamp(const std::string &line) {
    if (line.size() > 2 && line[0] == 't' && line[1] == '=') {
        const size_t sp = line.find(' ');
        if (sp != std::string::npos)
            return line.substr(sp + 1);
    }
    return line;
}

struct ParsedState {
    std::string tag;
    std::string phase;
    long long tms = -1;
    long pid = -1;
    long doclen = -1;
    long selStart = -1;
    long selEnd = -1;
    long compStart = -1;
    long compEnd = -1;
    long textlen = -1;

    bool NonNegative() const { return doclen >= 0 && selStart >= 0 && selEnd >= 0 && compStart >= 0 && compEnd >= 0 && textlen >= 0; }
};

bool ParseStateLine(const std::string &line, ParsedState *out) {
    char tag[32] = {0};
    char phase[64] = {0};
    long pid = -1, doclen = -1, ss = -1, se = -1, cs = -1, ce = -1, textlen = -1;
    int end = 0;
    const std::string body = StripTimestamp(line);
    long long tms = -1;
    if (body.size() != line.size())
        tms = std::strtoll(line.c_str() + 2, nullptr, 10);
    const int got = std::sscanf(body.c_str(), "%31s pid=%ld doclen=%ld sel=[%ld,%ld) comp=[%ld,%ld) textlen=%ld phase=%63s%n", tag, &pid,
                                &doclen, &ss, &se, &cs, &ce, &textlen, phase, &end);
    if (got != 9 || end < 0 || (size_t)end != body.size())
        return false;
    out->tms = tms;
    out->tag = tag;
    out->phase = phase;
    out->pid = pid;
    out->doclen = doclen;
    out->selStart = ss;
    out->selEnd = se;
    out->compStart = cs;
    out->compEnd = ce;
    out->textlen = textlen;
    return true;
}

struct HostStateLogTest : public CandidateTest {
    /* The host writing its own passthrough character at the caret. */
    void HostInsert(const char *ascii) {
        const std::wstring text(ascii, ascii + std::strlen(ascii));
        const LONG start = (LONG)ctx->doc.size();
        tsfmock::MockRange *range = new tsfmock::MockRange(ctx, start, start);
        ASSERT_EQ(range->SetText(tsfmock::MockContext::kCookie, 0, text.c_str(), -1), S_OK);
        range->Release();
        tsfmock::MockRange *caret = new tsfmock::MockRange(ctx, (LONG)ctx->doc.size(), (LONG)ctx->doc.size());
        TF_SELECTION sel = {};
        sel.range = caret;
        ASSERT_EQ(ctx->SetSelection(tsfmock::MockContext::kCookie, 1, &sel), S_OK);
        caret->Release();
    }
};

TEST_F(HostStateLogTest, BackspaceAndCompositionLinesAreParseable) {
    HostStateCapture capture;
    Begin();

    Type("r"); /* dubeolsik: a one-jamo word (ㄱ) */

    BOOL consumedEat = FALSE;
    Key(VK_BACK, &consumedEat);
    EXPECT_TRUE(consumedEat) << "the first BackSpace is consumed by the live composition";

    BOOL declinedEat = TRUE;
    Key(VK_BACK, &declinedEat);
    EXPECT_FALSE(declinedEat) << "the second BackSpace is declined and forwarded";

    Key(VK_SPACE); /* a key of passage */

    const std::vector<std::string> lines = capture.Lines();
    int bsLines = 0, compLines = 0;
    int bsNonNegative = 0, compNonNegative = 0;
    bool haveBefore = false, haveAfter = false, sawDeclined = false;
    long beforeDoclen = -1, afterDoclen = -1;
    std::string sampleBs, sampleComp;
    int stampedStates = 0;
    long long lastTms = -1;

    for (const std::string &line : lines) {
        ParsedState st;
        if (!ParseStateLine(line, &st))
            continue;
        if (st.tms >= 0 && st.tms >= lastTms) {
            ++stampedStates;
            lastTms = st.tms;
        }
        if (st.tag == "bs-state") {
            ++bsLines;
            if (sampleBs.empty())
                sampleBs = line;
            if (st.NonNegative())
                ++bsNonNegative;
            if (st.phase == "down-before" && !haveBefore) {
                haveBefore = true;
                beforeDoclen = st.doclen;
            } else if (st.phase == "after-write" && haveBefore && !haveAfter) {
                haveAfter = true;
                afterDoclen = st.doclen;
            } else if (st.phase == "declined-pass") {
                sawDeclined = true;
            }
        } else if (st.tag == "comp-state") {
            ++compLines;
            if (sampleComp.empty())
                sampleComp = line;
            if (st.NonNegative())
                ++compNonNegative;
        }
    }

    EXPECT_GE(bsLines, 1) << "no bs-state line in the debug log";
    EXPECT_GE(compLines, 1) << "no comp-state line in the debug log";
    EXPECT_GE(bsNonNegative, 1) << "no bs-state line with non-negative offsets; sample: " << sampleBs;
    EXPECT_GE(compNonNegative, 1) << "no comp-state line with non-negative offsets; sample: " << sampleComp;
    EXPECT_TRUE(haveBefore) << "no bs-state down-before line";
    EXPECT_TRUE(haveAfter) << "no bs-state after-write line for the consumed BackSpace";
    EXPECT_LE(afterDoclen, beforeDoclen) << "doclen grew across the consumed BackSpace (before=" << beforeDoclen << " after=" << afterDoclen << ")";
    EXPECT_TRUE(sawDeclined) << "no declined-pass bs-state line for the forwarded BackSpace";
    EXPECT_GE(stampedStates, bsNonNegative + compNonNegative) << "every state line carries a monotonic t= ms timestamp";

    Teardown();
}


/* Issue #412 how-found (A/B): English mode types a short Latin word, the
 * Han/Eng key toggles back to Hangul, and the first Hangul key starts a
 * composition. The pass-state line records the selection when the host inserted
 * the client text, and the comp-state phase=first-key line records the
 * selection, GetText result and offsets finally passed to StartComposition. */
TEST_F(HostStateLogTest, EnglishWordToggleFirstHangulLogsPassAndFirstKeyState) {
    HostStateCapture capture;
    Begin();
    ASSERT_TRUE(Snap().hangulMode) << "starts in Hangul mode";

    Key(HUNMIN_TSF_VIRTUAL_HANGEUL); /* English mode */
    ASSERT_FALSE(Snap().hangulMode) << "Han/Eng key enters English passthrough";

    for (const char *p = "mut"; *p; ++p) {
        Key((WPARAM)std::toupper((unsigned char)*p)); /* English passthrough branch */
        HostInsert(std::string(1, *p).c_str()); /* the host writes the key itself */
    }
    ASSERT_EQ(ctx->doc, std::wstring(L"mut")) << "the host-owned Latin word";
    const LONG lenBeforeHangul = (LONG)ctx->doc.size();

    Key(HUNMIN_TSF_VIRTUAL_HANGEUL); /* back to Hangul */
    ASSERT_TRUE(Snap().hangulMode) << "Han/Eng key returns to Hangul";
    Key('R'); /* dubeolsik: first Hangul key starts the composition */
    Key('K'); /* completes the one syllable */

    EXPECT_EQ(ctx->doc.size(), (size_t)(lenBeforeHangul + 1)) << "one Hangul syllable is one character";
    EXPECT_EQ(ctx->doc.substr(0, (size_t)lenBeforeHangul), std::wstring(L"mut")) << "the Latin word is not overwritten";

    const std::vector<std::string> lines = capture.Lines();
    int passLines = 0;
    int firstKeyLines = 0;
    bool passParseable = false;
    ParsedState firstKey;
    long startStart = -1, startEnd = -1;
    int adopted = -1, pending = -1;
    long covered = -999, adoptedLen = -1;
    std::string gethr;
    bool firstKeyStamped = false;
    for (const std::string &line : lines) {
        const std::string body = StripTimestamp(line);
        if (body.rfind("pass-state ", 0) == 0) {
            ++passLines;
            ParsedState st;
            /* pass-state uses the shared host-state format (phase=english).
             * No composition is open in English mode, so comp may be [-1,-1). */
            if (ParseStateLine(line, &st) && st.tms >= 0 && st.pid > 0 && st.doclen >= 0 && st.selStart >= 0 && st.selEnd >= 0)
                passParseable = true;
        } else if (body.rfind("comp-state ", 0) == 0 && body.find("phase=first-key") != std::string::npos) {
            ++firstKeyLines;
            firstKeyStamped = line.size() > 2 && line[0] == 't' && line[1] == '=';
            char hr[16] = {0};
            long selS = -1, selE = -1, cs = -1, ce = -1, doclen = -1, textlen = -1;
            const int got = std::sscanf(
                body.c_str(),
                "comp-state pid=%*lu doclen=%ld sel=[%ld,%ld) comp=[%ld,%ld) textlen=%ld phase=first-key "
                "adopted=%d adoptedlen=%ld pending=%d gethr=%15s covered=%ld start=[%ld,%ld)",
                &doclen, &selS, &selE, &cs, &ce, &textlen, &adopted, &adoptedLen, &pending, hr, &covered,
                &startStart, &startEnd);
            if (got == 13) {
                firstKey.tag = "comp-state";
                firstKey.phase = "first-key";
                firstKey.doclen = doclen;
                firstKey.selStart = selS;
                firstKey.selEnd = selE;
                gethr = hr;
            }
        }
    }

    EXPECT_GE(passLines, 3) << "one pass-state line per English key that set hostInsertPending_";
    EXPECT_TRUE(passParseable) << "pass-state line must be parseable with pid/doclen/sel";
    EXPECT_EQ(firstKeyLines, 1) << "exactly one first-key comp-state line";
    EXPECT_EQ(firstKey.phase, "first-key") << "first-key line parseable";
    EXPECT_EQ(firstKey.doclen, lenBeforeHangul) << "doclen before the Hangul composition starts";
    EXPECT_EQ(firstKey.selStart, lenBeforeHangul) << "selection start before StartComposition";
    EXPECT_EQ(firstKey.selEnd, lenBeforeHangul) << "selection end before StartComposition";
    EXPECT_EQ(pending, 1) << "hostInsertPending_ was set by the English word";
    EXPECT_EQ(adopted, 0) << "no fused copy in this synthetic case";
    EXPECT_EQ(adoptedLen, 0);
    EXPECT_EQ(covered, 0) << "collapsed selection: GetText reports zero covered characters";
    EXPECT_EQ(startStart, lenBeforeHangul) << "offset passed to StartComposition";
    EXPECT_EQ(startEnd, lenBeforeHangul) << "offset passed to StartComposition";
    EXPECT_FALSE(gethr.empty()) << "gethr token present";
    EXPECT_TRUE(firstKeyStamped) << "first-key line carries a t= ms timestamp";

    Teardown();
}

/* Issue #412 second live instance: after the first composition write, the host
 * reports a collapsed selection at the composition START instead of the
 * composition range. The next key must still replace only the composition range
 * and leave the character before it untouched. */
TEST_F(HostStateLogTest, CollapsedSelectionAtCompositionStartPreservesPrecedingText) {
    Begin();
    HostInsert("X");
    ASSERT_EQ(ctx->doc, std::wstring(L"X")) << "one host-owned character before the composition";
    const size_t before = ctx->doc.size();

    Key('R'); /* dubeolsik: first composition key writes one character at the caret */
    ASSERT_EQ(ctx->doc.size(), before + 1) << "first write adds the composition text";
    ASSERT_EQ(Snap().composition != nullptr, true) << "composition is open";

    /* The host reports a collapsed caret at the composition START for the next key. */
    tsfmock::MockRange *caret = new tsfmock::MockRange(ctx, (LONG)before, (LONG)before);
    TF_SELECTION sel = {};
    sel.range = caret;
    ASSERT_EQ(ctx->SetSelection(tsfmock::MockContext::kCookie, 1, &sel), S_OK);
    caret->Release();

    Key('K'); /* second key rewrites the composition text (same length: one syllable) */
    EXPECT_EQ(ctx->doc.size(), before + 1) << "second write must replace only the composition range";
    EXPECT_EQ(ctx->doc.substr(0, before), std::wstring(L"X")) << "the character before the composition stays";
    Teardown();
}



/* Issue #412 measured sequence: a consumed BackSpace empties the composing
 * text; the composition must end there, so the English passthrough keys that
 * follow are plain host text and the next Hangul key cannot replace them. */
TEST_F(HostStateLogTest, EmptyCompositionEndsBeforeEnglishPassthroughAndBackspace) {
    Begin();
    HostInsert("ab");
    ASSERT_EQ(ctx->doc, std::wstring(L"ab")) << "two committed characters before the composition";
    Key('R'); /* dubeolsik: opens a composition with one character */
    ASSERT_EQ(ctx->doc.size(), 3u) << "one composing character in the document";

    BOOL eat = FALSE;
    Key(VK_BACK, &eat);
    EXPECT_TRUE(eat) << "the BackSpace empties the composing text and is consumed";
    EXPECT_EQ(Snap().composition, nullptr) << "no composition may stay open after the BackSpace emptied its text";

    for (int i = 0; i < 2; ++i) {
        BOOL forwarded = TRUE;
        Key(VK_BACK, &forwarded);
        EXPECT_FALSE(forwarded) << "a BackSpace with an empty composition is forwarded to the host";
        /* The host deletes the character before the caret. */
        const LONG caret = (LONG)ctx->doc.size();
        ASSERT_GT(caret, 0);
        tsfmock::MockRange *del = new tsfmock::MockRange(ctx, caret - 1, caret);
        ASSERT_EQ(del->SetText(tsfmock::MockContext::kCookie, 0, L"", -1), S_OK);
        del->Release();
        tsfmock::MockRange *at = new tsfmock::MockRange(ctx, caret - 1, caret - 1);
        TF_SELECTION sel = {};
        sel.range = at;
        ASSERT_EQ(ctx->SetSelection(tsfmock::MockContext::kCookie, 1, &sel), S_OK);
        at->Release();
    }
    ASSERT_EQ(ctx->doc, std::wstring()) << "the host deleted the two committed characters";

    Key(HUNMIN_TSF_VIRTUAL_HANGEUL);
    ASSERT_FALSE(Snap().hangulMode) << "Han/Eng key enters English";
    for (const char *p = "test"; *p; ++p) {
        Key((WPARAM)std::toupper((unsigned char)*p));
        HostInsert(std::string(1, *p).c_str());
    }
    ASSERT_EQ(ctx->doc, std::wstring(L"test")) << "four English passthrough characters in the document";

    Key(HUNMIN_TSF_VIRTUAL_HANGEUL);
    ASSERT_TRUE(Snap().hangulMode) << "Han/Eng key returns to Hangul";
    Key('R'); /* one Hangul key */
    EXPECT_EQ(ctx->doc.size(), 5u) << "one Hangul character follows the four preserved characters";
    EXPECT_EQ(ctx->doc.substr(0, 4), std::wstring(L"test")) << "the four passthrough characters survive the Hangul key";
    Teardown();
}

} /* namespace */
