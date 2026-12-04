/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * tsf-trace-test.cpp - the TIP's personal key-log sink, asserted (issue #374).
 *
 * The sink used to be an anonymous namespace inside keydispatch.cpp, compiled
 * only under -DHUNMIN_TRACE -- which no CI job passed on Windows, so nothing
 * compiled it and nothing checked what it wrote. This target always compiles
 * it (src/trace.cpp) and asserts the VALUES the TIP supplies, plus the bytes
 * they land as: the field set and its order come from the shared writer, and a
 * TSF-local renderer would be the fourth copy issue #374 removed.
 *
 * The two defects this covers were both measured on 2026-12-05:
 *   - `meta.data` was read from HUNMIN_DATA_PATH, which the TIP never sets
 *     (its own source is HUNMIN_DATA_DIR / <module>\data), so a real capture
 *     was refused by tools/personal-log-check.py: "meta lacks data";
 *   - `meta.layout` was the literal "", so the id the engine resolved never
 *     reached the log.
 */
#include <gtest/gtest.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include <windows.h>

#include "cJSON.h"

#include "../src/trace.h"
#include "hunmin-build-id.h"
#include "tsf-testdir.h"

namespace {

std::string tempLogPath() {
    char dir[MAX_PATH];
    DWORD n = GetTempPathA((DWORD)sizeof dir, dir);
    EXPECT_GT(n, 0u) << "GetTempPathA failed";
    char path[MAX_PATH];
    snprintf(path, sizeof path, "%shunmin-tsf-trace-test-%lu.jsonl", n ? dir : ".", (unsigned long)GetCurrentProcessId());
    return path;
}

std::vector<std::string> readLines(const std::string &path) {
    std::vector<std::string> lines;
    FILE *f = fopen(path.c_str(), "rb");
    if (!f)
        return lines;
    char buf[8192];
    while (fgets(buf, sizeof buf, f)) {
        std::string line(buf);
        while (!line.empty() && (line.back() == '\n' || line.back() == '\r'))
            line.pop_back();
        if (!line.empty())
            lines.push_back(line);
    }
    fclose(f);
    return lines;
}

/* The field ORDER is the dialect's, so a TSF-only reorder must be visible as
 * a byte fact rather than as prose. Returns false when `needle` is absent. */
bool inOrder(const std::string &line, const std::vector<std::string> &needles) {
    size_t at = 0;
    for (const std::string &n : needles) {
        const size_t found = line.find(n, at);
        if (found == std::string::npos)
            return false;
        at = found + n.size();
    }
    return true;
}

} // namespace

TEST(Trace, MetaNamesTheProducerAndTheDataItRead) {
    /* The data directory the engine resolves, and the id the slot resolved to,
     * both set BEFORE the first event: the sink writes its meta line on the
     * first one (that is the adapter's contract, not this test's). */
    _putenv_s("HUNMIN_DATA_DIR", HUNMIN_TSF_DATA_DIR);
    const std::string log = tempLogPath();
    remove(log.c_str());
    _putenv_s("HUNMIN_TRACE_OUT", log.c_str());
    hunmin_tsf_trace_set_layout("sin3-p2");

    hunmin_key_event press{};
    press.base = 'd';
    press.id = HUNMIN_KEY_TEXT;
    hunmin_tsf_trace_event(&press, "", "ㅇ", 1);

    hunmin_key_event space{};
    space.base = ' ';
    space.id = HUNMIN_KEY_TEXT;
    hunmin_tsf_trace_event(&space, "안", "", 0);

    /* Every escape kind in one field, through the shared writer: quote,
     * backslash, \n, \t, and a control character only \u00XX can write. */
    hunmin_key_event nasty{};
    nasty.base = 'q';
    nasty.id = HUNMIN_KEY_TEXT;
    hunmin_tsf_trace_event(&nasty, "", "a\"b\\c\nd\te\x01" "f", 0);

    const std::vector<std::string> lines = readLines(log);
    remove(log.c_str());
    ASSERT_EQ(4u, lines.size()) << "meta + three events, one line each:\n" << (lines.empty() ? "" : lines[0]);

    /* --- the meta line ---------------------------------------------------- */
    const std::string &metaLine = lines[0];
    cJSON *root = cJSON_Parse(metaLine.c_str());
    ASSERT_NE(nullptr, root) << "meta is not JSON: " << metaLine;
    cJSON *meta = cJSON_GetObjectItemCaseSensitive(root, "meta");
    ASSERT_TRUE(cJSON_IsObject(meta)) << metaLine;

    cJSON *platform = cJSON_GetObjectItemCaseSensitive(meta, "platform");
    ASSERT_TRUE(cJSON_IsString(platform)) << metaLine;
    EXPECT_STREQ("win32", platform->valuestring);

    cJSON *layout = cJSON_GetObjectItemCaseSensitive(meta, "layout");
    ASSERT_TRUE(cJSON_IsString(layout)) << "meta.layout must be present (checker requires it): " << metaLine;
    EXPECT_STREQ("sin3-p2", layout->valuestring) << "the id the slot resolved, not the literal empty string";

    cJSON *data = cJSON_GetObjectItemCaseSensitive(meta, "data");
    ASSERT_TRUE(cJSON_IsString(data)) << "meta.data is what tools/personal-log-check.py requires: " << metaLine;
    EXPECT_EQ(std::string(HUNMIN_TSF_DATA_DIR), data->valuestring) << "the directory the engine resolved";

    cJSON *dialect = cJSON_GetObjectItemCaseSensitive(meta, "dialect");
    ASSERT_TRUE(cJSON_IsString(dialect)) << metaLine;
    EXPECT_STREQ("personal-key", dialect->valuestring);

    cJSON *started = cJSON_GetObjectItemCaseSensitive(meta, "started");
    ASSERT_TRUE(cJSON_IsString(started)) << metaLine;
    EXPECT_EQ(20u, strlen(started->valuestring)) << "UTC ISO-8601: " << started->valuestring;
    EXPECT_EQ('Z', started->valuestring[19]) << started->valuestring;

    /* The build-time revision (issue #374's first half), from the same header
     * the sink includes: a log analysed days later must name its build. */
    cJSON *engine = cJSON_GetObjectItemCaseSensitive(meta, "engine");
    ASSERT_TRUE(cJSON_IsString(engine)) << metaLine;
    EXPECT_STREQ(HUNMIN_BUILD_ID, engine->valuestring);

    /* Absent values are omitted, never invented: no provenance fields here. */
    EXPECT_EQ(nullptr, cJSON_GetObjectItemCaseSensitive(meta, "source")) << metaLine;
    EXPECT_EQ(nullptr, cJSON_GetObjectItemCaseSensitive(meta, "resumed")) << metaLine;

    /* Order: the dialect's, once (frontends/common/trace/trace_dialect.c). */
    EXPECT_TRUE(inOrder(metaLine,
                        {"\"platform\"", "\"layout\"", "\"data\"", "\"case\"", "\"dialect\"",
                         "\"started\"", "\"engine\""}))
        << metaLine;

    cJSON_Delete(root);

    /* --- the event lines -------------------------------------------------- */
    cJSON *first = cJSON_Parse(lines[1].c_str());
    ASSERT_NE(nullptr, first) << lines[1];
    cJSON *in = cJSON_GetObjectItemCaseSensitive(first, "in");
    ASSERT_TRUE(cJSON_IsObject(in)) << lines[1];
    EXPECT_EQ((int)'d', cJSON_GetObjectItemCaseSensitive(in, "base")->valueint);
    EXPECT_STREQ("ㅇ", cJSON_GetObjectItemCaseSensitive(first, "preedit")->valuestring);
    EXPECT_TRUE(cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(first, "consumed")));
    /* The TIP has no session clock: `t` is omitted rather than faked. */
    EXPECT_EQ(nullptr, cJSON_GetObjectItemCaseSensitive(first, "t")) << lines[1];
    cJSON_Delete(first);

    cJSON *second = cJSON_Parse(lines[2].c_str());
    ASSERT_NE(nullptr, second) << lines[2];
    EXPECT_STREQ("안", cJSON_GetObjectItemCaseSensitive(second, "commit")->valuestring);
    EXPECT_STREQ("", cJSON_GetObjectItemCaseSensitive(second, "preedit")->valuestring)
        << "an empty value is written, not omitted: the dialect says so";
    EXPECT_TRUE(cJSON_IsFalse(cJSON_GetObjectItemCaseSensitive(second, "consumed")));
    cJSON_Delete(second);

    /* The escaping is the shared writer's, so the TSF's line has to show it. */
    EXPECT_NE(std::string::npos, lines[3].find("\"a\\\"b\\\\c\\nd\\te\\u0001f\"")) << lines[3];
    cJSON *third = cJSON_Parse(lines[3].c_str());
    ASSERT_NE(nullptr, third) << "the escaped line must still parse: " << lines[3];
    EXPECT_STREQ("a\"b\\c\nd\te\x01" "f", cJSON_GetObjectItemCaseSensitive(third, "preedit")->valuestring);
    cJSON_Delete(third);
}
