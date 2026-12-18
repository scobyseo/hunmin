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

struct ParsedState {
    std::string tag;
    std::string phase;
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
    const int got = std::sscanf(line.c_str(), "%31s pid=%ld doclen=%ld sel=[%ld,%ld) comp=[%ld,%ld) textlen=%ld phase=%63s%n", tag, &pid,
                                &doclen, &ss, &se, &cs, &ce, &textlen, phase, &end);
    if (got != 9 || end < 0 || (size_t)end != line.size())
        return false;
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

struct HostStateLogTest : public CandidateTest {};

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

    for (const std::string &line : lines) {
        ParsedState st;
        if (!ParseStateLine(line, &st))
            continue;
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

    Teardown();
}

} /* namespace */
