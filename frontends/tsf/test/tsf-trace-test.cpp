/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * tsf-trace-test.cpp - the TIP's personal key log, asserted (issue #374).
 *
 * The sink used to be an anonymous namespace inside keydispatch.cpp, compiled
 * only under -DHUNMIN_TRACE -- which no CI job passed on Windows, so nothing
 * compiled it and nothing checked what it wrote. This target always compiles
 * it (src/trace.cpp over the shared session) and asserts the VALUES the TIP
 * supplies and the bytes they land as: the field set and its order come from
 * the shared writer, and a TSF-local renderer would be the fourth copy issue
 * #374 removed.
 *
 * What each case is here for:
 *   - `meta.data` was read from HUNMIN_DATA_PATH, which the TIP never sets (its
 *     own source is HUNMIN_DATA_DIR / <module>\data), so a real capture was
 *     refused by tools/personal-log-check.py: "meta lacks data" (2026-12-05);
 *   - `meta.layout` was the literal "", so the id the engine resolved never
 *     reached the log;
 *   - `judged`/`mode`/`t` were absent from every TSF line while IBus wrote
 *     them: the four logs carried different information in the same format;
 *   - `reset` is what keeps one key's values out of the next key's line.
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
 * a byte fact rather than as prose. */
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

cJSON *field(cJSON *object, const char *name) { return cJSON_GetObjectItemCaseSensitive(object, name); }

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
    hunmin_tsf_trace_set_latin_layout("us-qwerty");

    /* Key 1: the engine judged the word Latin and switched; the layer is Latin
     * after the key, Hangul was the mode the key was typed in. */
    hunmin_tsf_trace_reset();
    hunmin_tsf_trace_judged(HUNMIN_LANGUAGE_LATIN);
    hunmin_tsf_trace_mode(HUNMIN_LANGUAGE_LATIN);
    hunmin_key_event press{};
    press.base = 'd';
    press.id = HUNMIN_KEY_TEXT;
    hunmin_tsf_trace_event(&press, "", "ㅇ", 1);

    /* Key 2: no judgement (the engine kept the language), mode still known. */
    hunmin_tsf_trace_reset();
    hunmin_tsf_trace_mode(HUNMIN_LANGUAGE_LATIN);
    hunmin_key_event space{};
    space.base = ' ';
    space.id = HUNMIN_KEY_TEXT;
    hunmin_tsf_trace_event(&space, "안", "", 0);

    /* Key 3: reset and then nothing set -- the previous key's judgement and mode
     * must NOT leak into this line, and every escape kind rides one field. */
    hunmin_tsf_trace_reset();
    hunmin_key_event nasty{};
    nasty.base = 'q';
    nasty.id = HUNMIN_KEY_TEXT;
    hunmin_tsf_trace_event(&nasty, "", "a\"b\\c\nd\te\x01" "f", 0);

    /* Key 4 (issue #412, maintainer ruling 2026-12-19): an English-passthrough
     * line through the same writer: consumed=false, preedit="", mode="latin",
     * commit = the character the TIP handed to the host. */
    hunmin_key_event pass{};
    pass.base = 'a';
    pass.shift = 1;
    pass.mods = 0;
    pass.id = HUNMIN_KEY_TEXT;
    hunmin_tsf_trace_passthrough(&pass, "A");

    const std::vector<std::string> lines = readLines(log);
    remove(log.c_str());
    ASSERT_EQ(5u, lines.size()) << "meta + four events, one line each";

    /* --- the meta line ---------------------------------------------------- */
    const std::string &metaLine = lines[0];
    cJSON *root = cJSON_Parse(metaLine.c_str());
    ASSERT_NE(nullptr, root) << "meta is not JSON: " << metaLine;
    cJSON *meta = field(root, "meta");
    ASSERT_TRUE(cJSON_IsObject(meta)) << metaLine;

    cJSON *platform = field(meta, "platform");
    ASSERT_TRUE(cJSON_IsString(platform)) << metaLine;
    EXPECT_STREQ("win32", platform->valuestring);

    cJSON *layout = field(meta, "layout");
    ASSERT_TRUE(cJSON_IsString(layout)) << "meta.layout must be present (the checker requires it): " << metaLine;
    EXPECT_STREQ("sin3-p2", layout->valuestring) << "the id the slot resolved, not the literal empty string";

    /* Both slots (maintainer ruling, 2026-12-05): `mode` says which one produced
     * each key, so a capture that switched languages is only replayable when the
     * meta names the layout of each. */
    cJSON *latin = field(meta, "latin_layout");
    ASSERT_TRUE(cJSON_IsString(latin)) << "meta.latin_layout is the second slot: " << metaLine;
    EXPECT_STREQ("us-qwerty", latin->valuestring);

    cJSON *data = field(meta, "data");
    ASSERT_TRUE(cJSON_IsString(data)) << "meta.data is what tools/personal-log-check.py requires: " << metaLine;
    EXPECT_EQ(std::string(HUNMIN_TSF_DATA_DIR), data->valuestring) << "the directory the engine resolved";

    cJSON *dialect = field(meta, "dialect");
    ASSERT_TRUE(cJSON_IsString(dialect)) << metaLine;
    EXPECT_STREQ("personal-key", dialect->valuestring);

    cJSON *started = field(meta, "started");
    ASSERT_TRUE(cJSON_IsString(started)) << metaLine;
    EXPECT_EQ(20u, strlen(started->valuestring)) << "UTC ISO-8601: " << started->valuestring;
    EXPECT_EQ('Z', started->valuestring[19]) << started->valuestring;

    /* The build-time revision (issue #374's first half), from the same header
     * the sink includes: a log analysed days later must name its build. */
    cJSON *engine = field(meta, "engine");
    ASSERT_TRUE(cJSON_IsString(engine)) << metaLine;
    EXPECT_STREQ(HUNMIN_BUILD_ID, engine->valuestring);

    /* Absent values are omitted, never invented: no provenance fields here. */
    EXPECT_EQ(nullptr, field(meta, "source")) << metaLine;
    EXPECT_EQ(nullptr, field(meta, "resumed")) << metaLine;

    /* Order: the dialect's, once (frontends/common/trace/trace_dialect.c). */
    EXPECT_TRUE(inOrder(metaLine,
                        {"\"platform\"", "\"layout\"", "\"latin_layout\"", "\"data\"", "\"case\"",
                         "\"dialect\"", "\"started\"", "\"engine\""}))
        << metaLine;
    cJSON_Delete(root);

    /* --- key 1: the judgement, the mode, the clock ------------------------ */
    cJSON *first = cJSON_Parse(lines[1].c_str());
    ASSERT_NE(nullptr, first) << lines[1];
    cJSON *in = field(first, "in");
    ASSERT_TRUE(cJSON_IsObject(in)) << lines[1];
    EXPECT_EQ((int)'d', field(in, "base")->valueint);
    EXPECT_STREQ("ㅇ", field(first, "preedit")->valuestring);
    EXPECT_TRUE(cJSON_IsTrue(field(first, "consumed")));
    cJSON *judged = field(first, "judged");
    ASSERT_TRUE(cJSON_IsString(judged)) << "the engine judged this word: " << lines[1];
    EXPECT_STREQ("latin", judged->valuestring) << lines[1];
    cJSON *mode = field(first, "mode");
    ASSERT_TRUE(cJSON_IsString(mode)) << lines[1];
    EXPECT_STREQ("latin", mode->valuestring) << "the layer's language AFTER the key";
    cJSON *t1 = field(first, "t");
    ASSERT_TRUE(cJSON_IsNumber(t1)) << "the session clock, borrowed from GetTickCount64: " << lines[1];
    const double firstT = t1->valuedouble;
    cJSON_Delete(first);

    /* --- key 2: a key with no judgement, still a mode --------------------- */
    cJSON *second = cJSON_Parse(lines[2].c_str());
    ASSERT_NE(nullptr, second) << lines[2];
    EXPECT_STREQ("안", field(second, "commit")->valuestring);
    EXPECT_STREQ("", field(second, "preedit")->valuestring)
        << "an empty value is written, not omitted: the dialect says so";
    EXPECT_TRUE(cJSON_IsFalse(field(second, "consumed")));
    EXPECT_EQ(nullptr, field(second, "judged")) << "no judgement this key: " << lines[2];
    EXPECT_STREQ("latin", field(second, "mode")->valuestring) << lines[2];
    cJSON *t2 = field(second, "t");
    ASSERT_TRUE(cJSON_IsNumber(t2)) << lines[2];
    EXPECT_GE(t2->valuedouble, firstT) << "monotone: " << lines[2];
    cJSON_Delete(second);

    /* --- key 3: nothing leaked, and the escaping is the shared writer's --- */
    cJSON *third = cJSON_Parse(lines[3].c_str());
    ASSERT_NE(nullptr, third) << "the escaped line must still parse: " << lines[3];
    EXPECT_EQ(nullptr, field(third, "judged")) << "key 1's judgement must not follow: " << lines[3];
    EXPECT_EQ(nullptr, field(third, "mode")) << "key 2's mode must not follow: " << lines[3];
    EXPECT_NE(std::string::npos, lines[3].find("\"a\\\"b\\\\c\\nd\\te\\u0001f\"")) << lines[3];
    EXPECT_STREQ("a\"b\\c\nd\te\x01" "f", field(third, "preedit")->valuestring);
    cJSON_Delete(third);

    /* --- key 4: the English-passthrough line ------------------------------ */
    cJSON *fourth = cJSON_Parse(lines[4].c_str());
    ASSERT_NE(nullptr, fourth) << lines[4];
    cJSON *pin = field(fourth, "in");
    ASSERT_TRUE(cJSON_IsObject(pin)) << lines[4];
    EXPECT_EQ((int)'a', field(pin, "base")->valueint) << lines[4];
    EXPECT_EQ(1, field(pin, "shift")->valueint) << lines[4];
    EXPECT_EQ(0, field(pin, "mods")->valueint) << lines[4];
    EXPECT_EQ((int)HUNMIN_KEY_TEXT, field(pin, "id")->valueint) << lines[4];
    ASSERT_TRUE(cJSON_IsString(field(fourth, "commit"))) << lines[4];
    EXPECT_STREQ("A", field(fourth, "commit")->valuestring) << "the character the TIP handed to the host";
    ASSERT_TRUE(cJSON_IsString(field(fourth, "preedit"))) << lines[4];
    EXPECT_STREQ("", field(fourth, "preedit")->valuestring) << lines[4];
    ASSERT_TRUE(cJSON_IsString(field(fourth, "mode"))) << lines[4];
    EXPECT_STREQ("latin", field(fourth, "mode")->valuestring) << lines[4];
    EXPECT_TRUE(cJSON_IsFalse(field(fourth, "consumed"))) << lines[4];
    EXPECT_EQ(nullptr, field(fourth, "judged")) << "the engine did not judge this key: " << lines[4];
    ASSERT_TRUE(cJSON_IsNumber(field(fourth, "t"))) << "the session clock, as on every line: " << lines[4];
    EXPECT_TRUE(inOrder(lines[4], {"\"in\"", "\"commit\"", "\"preedit\"", "\"mode\"", "\"t\"", "\"consumed\""})) << lines[4];
    cJSON_Delete(fourth);
}
