/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * The personal key log's `judged` field (Track 2, issue #295's follow-up).
 *
 * Why this test exists: the commit alone cannot tell "the person typed Hangul"
 * from "the engine rewrote it", so the log needs the judgement the engine acted
 * on — and a log field that is only ever inspected by eye is the "compiled out"
 * claim this tree refuses to accept without a check (tools/check-trace-optout.py
 * is the other half: the field must NOT be in a shipped engine).
 *
 * This binary compiles hunmin_state.c WITH -DHUNMIN_TRACE=1 and trace.c beside
 * it, drives the same key path a frontend does, and reads back the file. It is
 * the only place the sink and the key path are exercised together on the host;
 * D3 runs the same engine through a real daemon.
 */
#include <gtest/gtest.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <unistd.h>

extern "C" {
#include "cJSON.h"
#include "hunmin-build-id.h"
#include "hunmin_state.h"
#include "trace.h"
}

namespace {

size_t file_size(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    fseek(f, 0, SEEK_END);
    const long n = ftell(f);
    fclose(f);
    return n > 0 ? static_cast<size_t>(n) : 0;
}

std::string slurp(const char *path) {
    std::string out;
    FILE *f = fopen(path, "rb");
    if (!f) return out;
    char buf[4096];
    size_t n;
    while ((n = fread(buf, 1, sizeof buf, f)) > 0) out.append(buf, n);
    fclose(f);
    return out;
}

/* Every line of the log that carries a `judged` value. */
int judged_lines(const std::string &log, const char *want) {
    const std::string needle = std::string("\"judged\":\"") + want + "\"";
    int n = 0;
    size_t pos = 0;
    while ((pos = log.find(needle, pos)) != std::string::npos) {
        ++n;
        pos += needle.size();
    }
    return n;
}

/* Per-process unique path: concurrent ctest shards used to share the fixed
 * /tmp/hunmin-trace-judged-test.jsonl and corrupt each other's event counts. */
const std::string &trace_path() {
    static const std::string path = [] {
        char tmpl[] = "/tmp/hunmin-trace-judged-test-XXXXXX";
        const int fd = mkstemp(tmpl);
        if (fd >= 0) {
            close(fd);
            remove(tmpl);
            return std::string(tmpl);
        }
        return std::string("/tmp/hunmin-trace-judged-test-") +
               std::to_string(static_cast<long long>(getpid())) + ".jsonl";
    }();
    return path;
}

/* The sink opens its file ONCE per process and appends, so every test in this
 * binary shares one path and reads only what IT appended. The file is removed by
 * the environment below, not per test: removing it in TearDown would leave the
 * sink writing to an unlinked inode and the next test reading an empty file. */
class TraceFileAtExit : public ::testing::Environment {
  public:
    void TearDown() override { remove(trace_path().c_str()); }
};

class TraceJudged : public ::testing::Test {
  protected:
    void SetUp() override {
        const char *data = getenv("HUNMIN_DATA_PATH");
        ASSERT_NE(data, nullptr) << "HUNMIN_DATA_PATH is what the engine reads";
        ASSERT_EQ(0, setenv("HUNMIN_TRACE_OUT", path_.c_str(), 1));
        offset_ = file_size(path_.c_str());
        const char *dirs[1] = {data};
        s_ = hunmin_state_new(dirs, 1);
        ASSERT_NE(s_, nullptr);
        ASSERT_TRUE(hunmin_state_set_layouts(s_, "dubeolsik", "us-qwerty"));
        ASSERT_EQ(1, hunmin_state_set_autoswitch(s_, 1))
            << "the shipped English list must load, or nothing is ever judged";
    }
    void TearDown() override { hunmin_state_free(s_); }
    /* Only this test's lines: the sink is a process-wide append-only file. */
    std::string own_log() const {
        const std::string all = slurp(path_.c_str());
        return offset_ < all.size() ? all.substr(offset_) : std::string();
    }
    /* One key, in the order hunmin_engine.c drives it (the sequence IS the
     * contract: RESET clears the previous key's judgement, the state takes it,
     * MODE records the layer's language after it, the event line prints both).
     * Reproducing the four calls here is what lets the state path and the sink
     * be tested without an IBus bus; the engine's own call sites are the four
     * lines in hunmin_process_key_event().
     *
     * A release takes the engine's OTHER path: it never reaches the state, so
     * the mode is -1 (declined()), and it is marked as a release for the sink. */
    void key(uint32_t base, bool release) {
        hunmin_key_event ev = {};
        ev.base = base;
        ev.id = HUNMIN_KEY_TEXT;
        hunmin_ibus_trace_reset();
        int used = 0;
        if (release) {
            hunmin_ibus_trace_mode(-1);
        } else {
            used = hunmin_state_key(s_, &ev);
            hunmin_ibus_trace_mode(hunmin_state_language(s_));
        }
        hunmin_ibus_trace_event(&ev, used, ev.base, release ? 1 : 0);
    }
    void type(const char *keys) {
        for (const char *p = keys; *p; ++p)
            key(static_cast<uint32_t>(static_cast<unsigned char>(*p)), false);
    }
    /* Event lines, i.e. every line that is not a meta line. The meta line is
     * written once per process, so it is NOT necessarily line 1 of own_log(). */
    static int event_lines(const std::string &log) {
        int n = 0;
        for (size_t start = 0; start < log.size();) {
            size_t end = log.find('\n', start);
            if (end == std::string::npos) end = log.size();
            const std::string line = log.substr(start, end - start);
            start = end + 1;
            if (line.empty()) continue;
            if (line.find("\"meta\":") == std::string::npos) ++n;
        }
        return n;
    }
    std::string path_ = trace_path();
    size_t offset_ = 0;
    hunmin_state *s_ = nullptr;
};

/* `hello` typed in Hangul mode: the engine judges the word Latin at the space
 * and rewrites it, so the boundary key's line carries the judgement. */
TEST_F(TraceJudged, TheBoundaryLineCarriesTheJudgementTheEngineActedOn) {
    type("hello ");
    const std::string log = own_log();
    ASSERT_FALSE(log.empty()) << "the sink wrote nothing";
    EXPECT_NE(std::string::npos, log.find("\"case\":\"personal\""))
        << "the meta line is the dialect's first line";
    EXPECT_EQ(1, judged_lines(log, "latin"))
        << "one word, one judgement, one line: log was\n" << log;
    /* Only the boundary key judged; the letters before it are not rewrites. */
    size_t first = log.find("\"judged\"");
    ASSERT_NE(first, std::string::npos);
    const size_t line_start = log.rfind('\n', first) + 1;
    const std::string line = log.substr(line_start, log.find('\n', line_start) - line_start);
    EXPECT_NE(std::string::npos, line.find("\"preedit\":\"\""))
        << "the judged line is the boundary key (nothing left composing): " << line;
    /* The two fields that make a flip readable: the mode after the key, and a
     * clock. Without `mode` a preedit cannot say which language rendered it;
     * without `t` "the person noticed and stopped" is invisible. */
    EXPECT_NE(std::string::npos, line.find("\"mode\":\"latin\"")) << line;
    EXPECT_NE(std::string::npos, line.find("\"t\":")) << line;
    EXPECT_NE(std::string::npos, log.find("\"started\":\""))
        << "the meta line carries wall-clock start, so a log can be aligned with a session";
}

/* The mode is on every key, and the clock is monotone: those are the two
 * fields a 도깨비 analysis needs (a flip is the SAME text rendered by the other
 * mode, and a repair is a DEL gap followed by the same keys). */
TEST_F(TraceJudged, EveryKeyCarriesTheModeAndAMonotoneClock) {
    type("gksrmf ");
    const std::string log = own_log();
    ASSERT_FALSE(log.empty());
    int hangul = 0, clocks = 0;
    long long last = -1;
    bool ordered = true;
    size_t pos = 0;
    while ((pos = log.find("\"t\":", pos)) != std::string::npos) {
        const long long t = atoll(log.c_str() + pos + 4);
        if (last >= 0 && t < last) ordered = false;
        last = t;
        ++clocks;
        pos += 4;
    }
    pos = 0;
    while ((pos = log.find("\"mode\":\"hangul\"", pos)) != std::string::npos) {
        ++hangul;
        pos += 15;
    }
    EXPECT_EQ(7, clocks) << "one clock per key (gksrmf + space): " << log;
    EXPECT_TRUE(ordered) << "the clock must not go backwards";
    EXPECT_EQ(7, hangul) << "한글 keys stay in Hangul mode: " << log;
}

/* A word that keeps its mode logs no judgement at all: the field marks a
 * rewrite, not every key. */
TEST_F(TraceJudged, AWordThatKeepsItsModeLogsNoJudgement) {
    type("gksrmf ");
    const std::string log = own_log();
    ASSERT_FALSE(log.empty());
    EXPECT_EQ(0, judged_lines(log, "latin") + judged_lines(log, "hangul"))
        << "한글 was typed and kept, so nothing was rewritten: log was\n" << log;
}

/* Issue #359: the meta line carried `"data":"""` -- trace_json() already
 * writes the quotes, and the sink wrote a second pair around it -- so `jq .
 * FILE` failed on line 1 and no consumer could attribute anything after it.
 * Every line of the log is asserted to parse, not only line 1: a field added
 * to an event line can break the file the same way. */
TEST_F(TraceJudged, EveryLineOfTheLogParsesAsJson) {
    type("hello ");
    /* The WHOLE file, meta line included: the sink opens it once per process,
     * so the meta line belongs to whichever test ran first. */
    const std::string whole = slurp(path_.c_str());
    ASSERT_FALSE(whole.empty()) << "the sink wrote nothing";
    int lines = 0;
    for (size_t start = 0; start < whole.size();) {
        size_t end = whole.find('\n', start);
        if (end == std::string::npos) end = whole.size();
        const std::string line = whole.substr(start, end - start);
        start = end + 1;
        if (line.empty()) continue;
        cJSON *root = cJSON_Parse(line.c_str());
        ASSERT_NE(nullptr, root) << "line " << lines + 1 << " is not JSON: " << line;
        cJSON_Delete(root);
        ++lines;
    }
    EXPECT_EQ(6, event_lines(own_log()))
        << "hello + space is six event lines, and every one parses: " << own_log();
    EXPECT_GE(lines, 7) << "six event lines and the meta line: " << whole;

    /* And `meta.data` is the directory the state was given, so a replay reads
     * the same layouts and dictionaries (2026-11-28: the wrong one produced 229
     * flips where the log showed 18). */
    const std::string meta = whole.substr(0, whole.find('\n'));
    cJSON *root = cJSON_Parse(meta.c_str());
    ASSERT_NE(nullptr, root) << "the meta line is not JSON: " << meta;
    cJSON *object = cJSON_GetObjectItemCaseSensitive(root, "meta");
    ASSERT_TRUE(cJSON_IsObject(object)) << meta;
    cJSON *data = cJSON_GetObjectItemCaseSensitive(object, "data");
    ASSERT_TRUE(cJSON_IsString(data)) << meta;
    EXPECT_EQ(std::string(getenv("HUNMIN_DATA_PATH")), data->valuestring) << meta;
    cJSON *dialect = cJSON_GetObjectItemCaseSensitive(object, "dialect");
    ASSERT_TRUE(cJSON_IsString(dialect)) << meta;
    EXPECT_STREQ("personal-key", dialect->valuestring) << meta;
    /* Issue #374: the meta names the source revision the binary was built from,
     * because a log is analysed days later next to logs from other builds. The
     * generated header is the only source; a missing field or a value that is
     * not the configured one is what this asserts. */
    cJSON *engine = cJSON_GetObjectItemCaseSensitive(object, "engine");
    ASSERT_TRUE(cJSON_IsString(engine)) << meta;
    EXPECT_STREQ(HUNMIN_BUILD_ID, engine->valuestring) << meta;
    EXPECT_TRUE(std::string(HUNMIN_BUILD_ID) == "unknown" ||
                std::strchr(HUNMIN_BUILD_ID, '-') != nullptr ||
                std::string(HUNMIN_BUILD_ID).size() >= 7)
        << "build id must be a sha, <sha>-dirty, or unknown: " << HUNMIN_BUILD_ID;
    cJSON_Delete(root);
}

/* Issue #359: IBus delivers a release for every press and the release branch
 * reaches the sink through declined(), so a session of N presses wrote 2N lines
 * -- 659 for 329 presses -- and a released BackSpace was logged with the raw X11
 * keysym (65288) as `in.base` where the press has 0x08, so a DEL analysis saw
 * twice as many keys as the person typed. A release is not an event: one line
 * per press, and the release leaves no trace at all. */
TEST_F(TraceJudged, AReleaseIsNotAnEvent) {
    const int before = event_lines(own_log());
    key(0x08, false); /* BackSpace press: a normal event, consumed or not */
    key(0x08, true);  /* ...and the release IBus sends after it */
    const std::string log = own_log();
    ASSERT_FALSE(log.empty());
    EXPECT_EQ(before + 1, event_lines(log))
        << "the press is one line and the release is none: log was\n" << log;
    EXPECT_EQ(std::string::npos, log.find("\"base\":65288"))
        << "the release's raw keysym was recorded as a key: " << log;
    EXPECT_NE(std::string::npos, log.find("\"base\":8,"))
        << "the press itself must still be there: " << log;
}

/* Issue #359: every string field is escaped COMPLETELY, so no value can end a
 * line early. The escaper this replaced covered `"` and `\\` only, which left a
 * raw newline -- a data directory, a commit or a preedit -- able to split a
 * record into two unparseable lines. The value below carries all four kinds: a
 * quote, a backslash, the two short escapes, and a control character that only
 * `\u00XX` can write. */
TEST_F(TraceJudged, AStringFieldCannotBreakTheLine) {
    const std::string nasty = "a\"b\\c\nd\te\x01" "f";
    hunmin_key_event ev = {};
    ev.base = 'q';
    ev.id = HUNMIN_KEY_TEXT;
    hunmin_ibus_trace_reset();
    hunmin_ibus_trace_commit(nasty.c_str());
    hunmin_ibus_trace_preedit(nasty.c_str());
    hunmin_ibus_trace_mode(HUNMIN_LANGUAGE_HANGUL);
    hunmin_ibus_trace_event(&ev, 1, ev.base, 0);

    const std::string log = own_log();
    ASSERT_EQ(1, event_lines(log)) << "a value split the record: " << log;
    const std::string line = log.substr(0, log.find('\n'));
    cJSON *root = cJSON_Parse(line.c_str());
    ASSERT_NE(nullptr, root) << "the line is not JSON: " << line;
    const cJSON *commit = cJSON_GetObjectItemCaseSensitive(root, "commit");
    const cJSON *preedit = cJSON_GetObjectItemCaseSensitive(root, "preedit");
    ASSERT_TRUE(cJSON_IsString(commit)) << line;
    ASSERT_TRUE(cJSON_IsString(preedit)) << line;
    /* Round trip: the analyser must read back the bytes the engine had. */
    EXPECT_EQ(nasty, std::string(commit->valuestring)) << line;
    EXPECT_EQ(nasty, std::string(preedit->valuestring)) << line;
    cJSON_Delete(root);
}

} // namespace

int main(int argc, char **argv) {
    ::testing::InitGoogleTest(&argc, argv);
    ::testing::AddGlobalTestEnvironment(new TraceFileAtExit);
    return RUN_ALL_TESTS();
}