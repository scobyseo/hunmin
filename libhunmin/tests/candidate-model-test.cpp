/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * candidate-model-test.cpp - tier A for FE24 shared candidate model (#456).
 *
 * The fixture is synthetic and lives outside libhunmin/data/candidate/
 * (derived candidate data is committed there with LICENSE.md/meta.json
 * attribution under the 2026-12-21 AI Hub ruling; this test pins the synthetic
 * fixture). The staged-fixture roots are searched BEFORE libhunmin/data so the
 * committed artifact cannot shadow the synthetic candidate data; missing-data
 * tests stage a layout-only root instead.
 */
#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <tuple>
#include <vector>

#include "libhunmin-test.h"
#include "suggestion.h"
#include "suggestion_nf.h"
#include "suggestion_ring.h"
#include "hunmin_suggestion_ingest.h"
#include "candidate_select_keys.h"
#include "cJSON.h"

namespace {

const char *kRepoData = "libhunmin/data";
const char *kFixture = "libhunmin/tests/fixtures/candidate";

struct Key {
    uint32_t base;
    uint32_t shift;
};

Key K(char c, uint32_t shift = 0) { return Key{(uint32_t)(unsigned char)c, shift}; }

std::string precompose(const std::string &nfd) {
    char buf[512];
    int n = hunmin_text_precompose(nfd.c_str(), buf, sizeof buf);
    if (n < 0) return "";
    return std::string(buf, (size_t)n);
}
std::string pre(const char *s) { return precompose(s); }

std::vector<Key> keys_of(const char *s) {
    std::vector<Key> out;
    for (; *s; s++) out.push_back(K(*s));
    return out;
}

void put_u16(std::string &b, uint16_t v) {
    b.push_back((char)(v & 0xff));
    b.push_back((char)((v >> 8) & 0xff));
}
void put_u32(std::string &b, uint32_t v) {
    for (int i = 0; i < 4; i++) b.push_back((char)((v >> (8 * i)) & 0xff));
}
struct KoEndRow {
    const char *text;
    uint32_t count;
    uint8_t allow;
    uint8_t cond;
};
struct KoFormRow {
    const char *text;
    uint32_t count;
    uint8_t classes;
    uint8_t flags;
};

void write_recognize_ko_table(const std::filesystem::path &path,
                              std::vector<KoFormRow> forms,
                              std::vector<KoEndRow> rows) {
    std::sort(forms.begin(), forms.end(), [](const KoFormRow &a, const KoFormRow &b) {
        return std::strcmp(a.text, b.text) < 0;
    });
    std::sort(rows.begin(), rows.end(), [](const KoEndRow &a, const KoEndRow &b) {
        int c = std::strcmp(a.text, b.text);
        if (c != 0) return c < 0;
        if (a.allow != b.allow) return a.allow < b.allow;
        return a.cond < b.cond;
    });
    std::string b = "HMRKO001";
    put_u32(b, 1);                          /* version */
    put_u32(b, (uint32_t)forms.size());     /* nforms */
    put_u32(b, (uint32_t)rows.size());      /* nends */
    put_u32(b, 500000);                     /* cap */
    for (const KoFormRow &r : forms) {
        size_t n = std::strlen(r.text);
        put_u16(b, (uint16_t)n);
        b.append(r.text, n);
        put_u32(b, r.count);
        b.push_back((char)r.classes);
        b.push_back((char)r.flags);
    }
    for (const KoEndRow &r : rows) {
        size_t n = std::strlen(r.text);
        put_u16(b, (uint16_t)n);
        b.append(r.text, n);
        put_u32(b, r.count);
        b.push_back((char)r.allow);
        b.push_back((char)r.cond);
    }
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(b.data(), (std::streamsize)b.size());
}

void write_recognize_ko_ends(const std::filesystem::path &path,
                             std::vector<KoEndRow> rows) {
    write_recognize_ko_table(path, {}, std::move(rows));
}
void write_recognize_ko_one_ending(const std::filesystem::path &path, const char *ending);
struct LatRow {
    const char *text;
    uint32_t count;
    uint8_t classes;
};
void write_recognize_latin_table(const std::filesystem::path &path,
                                 std::vector<LatRow> rows) {
    std::sort(rows.begin(), rows.end(), [](const LatRow &a, const LatRow &b) {
        return std::strcmp(a.text, b.text) < 0;
    });
    std::string b = "HMLAT001";
    put_u32(b, 1);
    put_u32(b, (uint32_t)rows.size());
    put_u32(b, 500000);
    for (const LatRow &r : rows) {
        size_t n = std::strlen(r.text);
        put_u16(b, (uint16_t)n);
        b.append(r.text, n);
        put_u32(b, r.count);
        b.push_back((char)r.classes);
    }
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(b.data(), (std::streamsize)b.size());
}

void write_recognize_latin_table_v2(const std::filesystem::path &path,
                                    std::vector<LatRow> rows) {
    std::sort(rows.begin(), rows.end(), [](const LatRow &a, const LatRow &b) {
        return std::strcmp(a.text, b.text) < 0;
    });
    std::string b = "HMLAT001";
    put_u32(b, 2);
    put_u32(b, (uint32_t)rows.size());
    put_u32(b, 500000);
    for (const LatRow &r : rows) {
        size_t n = std::strlen(r.text);
        put_u16(b, (uint16_t)n);
        b.append(r.text, n);
        put_u32(b, r.count);
        b.push_back((char)r.classes);
    }
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(b.data(), (std::streamsize)b.size());
}

/* Scratch layout copy: mode 0 = key is a noop on both plain/shift; mode 1 =
 * key emits the literal `=<utf8>` on plain/shift. Used for data-driven mixed
 * split, dedupe, truncation and worst-case tests. */
void write_scratch_layout(const std::filesystem::path &root, const char *src_id,
                          const char *new_id,
                          const std::vector<std::tuple<const char *, int, const char *>> &mods) {
    std::filesystem::create_directories(root / "layouts");
    const auto src = std::filesystem::path(kRepoData) / "layouts" / (std::string(src_id) + ".json");
    std::ifstream in(src, std::ios::binary);
    ASSERT_TRUE(in.good()) << src.string();
    std::string txt((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    cJSON *obj = cJSON_Parse(txt.c_str());
    ASSERT_NE(obj, nullptr);
    cJSON_ReplaceItemInObjectCaseSensitive(obj, "id", cJSON_CreateString(new_id));
    cJSON *keys = cJSON_GetObjectItemCaseSensitive(obj, "keys");
    ASSERT_TRUE(cJSON_IsObject(keys));
    for (const auto &m : mods) {
        const char *key = std::get<0>(m);
        int mode = std::get<1>(m);
        const char *lit = std::get<2>(m);
        cJSON *k = cJSON_GetObjectItemCaseSensitive(keys, key);
        ASSERT_TRUE(cJSON_IsObject(k)) << key;
        for (const char *field : {"plain", "shift"}) {
            cJSON *v;
            if (mode == 0) {
                v = cJSON_CreateObject();
                cJSON_AddBoolToObject(v, "noop", 1);
            } else {
                std::string val = std::string("=") + lit;
                v = cJSON_CreateString(val.c_str());
            }
            cJSON_ReplaceItemInObjectCaseSensitive(k, field, v);
        }
    }
    char *out = cJSON_PrintUnformatted(obj);
    ASSERT_NE(out, nullptr);
    std::ofstream w(root / "layouts" / (std::string(new_id) + ".json"),
                    std::ios::binary | std::ios::trunc);
    w << out;
    cJSON_free(out);
    cJSON_Delete(obj);
}

void write_recognize_ko_one_ending(const std::filesystem::path &path, const char *ending) {
    write_recognize_ko_ends(path, {{ending, 10, 1, 0}});
}

class CandidateTest : public ::testing::Test {
  protected:
    void SetUp() override {
        const char *dirs[2] = {kFixture, kRepoData};
        ctx_ = hunmin_ctx_new(dirs, 2);
        ASSERT_NE(ctx_, nullptr);
    }
    void TearDown() override {
        if (ctx_) hunmin_ctx_free(ctx_);
        ctx_ = nullptr;
    }
    hunmin_buffered_preedit *make_layer(const char *layout, int surface,
                                        int policy = HUNMIN_COMMIT_AT_BOUNDARY) {
        hunmin_buffered_preedit *l = hunmin_buffered_preedit_new(ctx_, layout, nullptr, policy);
        EXPECT_NE(l, nullptr);
        if (l) EXPECT_TRUE(hunmin_buffered_preedit_set_option(l, "candidate_surface", surface));
        return l;
    }
    int type(hunmin_buffered_preedit *l, const std::vector<Key> &keys,
             std::string *committed = nullptr) {
        int last = 0;
        for (const Key &k : keys) {
            hunmin_key_result out{};
            last = hunmin_buffered_preedit_process_key(l, k.base, k.shift, &out);
            if (committed && out.commit && *out.commit) *committed += out.commit;
        }
        return last;
    }
    std::vector<std::string> texts(hunmin_buffered_preedit *l) {
        std::vector<std::string> out;
        int n = hunmin_buffered_preedit_candidate_count(l);
        for (int i = 0; i < n; i++) out.push_back(pre(hunmin_buffered_preedit_candidate_text(l, i)));
        return out;
    }
    int find_text(hunmin_buffered_preedit *l, const std::string &word) {
        int n = hunmin_buffered_preedit_candidate_count(l);
        for (int i = 0; i < n; i++)
            if (pre(hunmin_buffered_preedit_candidate_text(l, i)) == word) return i;
        return -1;
    }
    hunmin_ctx *ctx_ = nullptr;
};

TEST_F(CandidateTest, PrepareAndModelVersion) {
    hunmin_buffered_preedit *l = make_layer("dubeolsik", 1);
    ASSERT_NE(l, nullptr);
    EXPECT_EQ(std::string(hunmin_buffered_preedit_candidate_model_version(l)), "");
    EXPECT_EQ(hunmin_buffered_preedit_candidate_prepare(l), 1);
    EXPECT_EQ(std::string(hunmin_buffered_preedit_candidate_model_version(l)), "fixture/1/none");
    EXPECT_EQ(hunmin_buffered_preedit_candidate_count(l), 0);
    EXPECT_EQ(hunmin_buffered_preedit_candidate_refresh(l), 0) << "no composing key";
    EXPECT_EQ(hunmin_buffered_preedit_candidate_prepare(nullptr), 0);
    EXPECT_EQ(std::string(hunmin_buffered_preedit_candidate_model_version(nullptr)), "");
    hunmin_buffered_preedit_free(l);

    /* unserved pair (dubeolsik physical) fails closed */
    l = make_layer("dubeolsik", 0);
    EXPECT_EQ(hunmin_buffered_preedit_candidate_prepare(l), 0);
    type(l, keys_of("rk"));
    EXPECT_EQ(hunmin_buffered_preedit_candidate_refresh(l), 0);
    hunmin_buffered_preedit_free(l);
}

TEST_F(CandidateTest, ContextPrepareLoadsAllFivePairTables) {
    EXPECT_EQ(hunmin_ctx_candidate_prepare(nullptr, "onscreen", "dubeolsik"), 0);
    EXPECT_EQ(hunmin_ctx_candidate_prepare(ctx_, nullptr, "dubeolsik"), 0);
    EXPECT_EQ(hunmin_ctx_candidate_prepare(ctx_, "onscreen", nullptr), 0);
    EXPECT_EQ(hunmin_ctx_candidate_prepare(ctx_, "bogus", "dubeolsik"), 0);
    EXPECT_EQ(hunmin_ctx_candidate_prepare(ctx_, "onscreen", "dubeolsik"), 1);
    EXPECT_EQ(hunmin_ctx_candidate_prepare(ctx_, "physical", "dubeolsik"), 0);
    EXPECT_EQ(hunmin_ctx_candidate_prepare(ctx_, "onscreen", "us-qwerty"), 0);
    EXPECT_EQ(hunmin_ctx_candidate_prepare(ctx_, "onscreen", "dubeolsik"), 1);
    /* #308 candidate data status: ready, missing pair, and error args. */
    EXPECT_EQ(hunmin_ctx_candidate_data_status(nullptr, "onscreen", "dubeolsik"),
              HUNMIN_CANDIDATE_DATA_ERROR);
    EXPECT_EQ(hunmin_ctx_candidate_data_status(ctx_, nullptr, "dubeolsik"),
              HUNMIN_CANDIDATE_DATA_ERROR);
    EXPECT_EQ(hunmin_ctx_candidate_data_status(ctx_, "onscreen", nullptr),
              HUNMIN_CANDIDATE_DATA_ERROR);
    EXPECT_EQ(hunmin_ctx_candidate_data_status(ctx_, "bogus", "dubeolsik"),
              HUNMIN_CANDIDATE_DATA_ERROR);
    EXPECT_EQ(hunmin_ctx_candidate_data_status(ctx_, "onscreen", "dubeolsik"),
              HUNMIN_CANDIDATE_DATA_READY);
    EXPECT_EQ(hunmin_ctx_candidate_data_status(ctx_, "physical", "dubeolsik"),
              HUNMIN_CANDIDATE_DATA_PAIR_MISSING);
}

TEST_F(CandidateTest, NoCandidateDataFailsClosed) {
    /* libhunmin/data now carries the committed candidate artifact; stage a
     * layouts+compose root without candidate/ so absent data stays testable. */
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    static unsigned long long seq = 0;
    std::error_code ec;
    auto bare = std::filesystem::temp_directory_path(ec) /
                ("hunmin-nocand-" + std::to_string(stamp) + "-" + std::to_string(seq++));
    std::filesystem::remove_all(bare, ec);
    std::filesystem::create_directories(bare, ec);
    ASSERT_FALSE(ec) << ec.message();
    for (const char *sub : {"layouts", "compose"}) {
        std::filesystem::copy(std::filesystem::path(kRepoData) / sub, bare / sub,
                              std::filesystem::copy_options::recursive, ec);
        ASSERT_FALSE(ec) << sub << ": " << ec.message();
    }
    std::string barestr = bare.string();
    const char *dirs[1] = {barestr.c_str()};
    hunmin_ctx *ctx = hunmin_ctx_new(dirs, 1);
    ASSERT_NE(ctx, nullptr);
    hunmin_buffered_preedit *l = hunmin_buffered_preedit_new(ctx, "dubeolsik", nullptr, HUNMIN_COMMIT_AT_BOUNDARY);
    ASSERT_NE(l, nullptr);
    EXPECT_TRUE(hunmin_buffered_preedit_set_option(l, "candidate_surface", 1));
    EXPECT_EQ(hunmin_buffered_preedit_candidate_prepare(l), 0);
    EXPECT_EQ(std::string(hunmin_buffered_preedit_candidate_model_version(l)), "");
    type(l, keys_of("rk"));
    EXPECT_EQ(hunmin_buffered_preedit_candidate_refresh(l), 0);
    EXPECT_EQ(hunmin_buffered_preedit_candidate_count(l), 0);
    EXPECT_EQ(hunmin_ctx_candidate_data_status(ctx, "onscreen", "dubeolsik"),
              HUNMIN_CANDIDATE_DATA_CORE_MISSING);
    hunmin_buffered_preedit_free(l);
    hunmin_ctx_free(ctx);
    std::error_code rmec;
    std::filesystem::remove_all(bare, rmec);
}

struct ProviderData {
    int fail_metrics = 0;
    int fail_recent = 0;
    int fail_recency = 0;
    int fail_calib = 0;
    int recent_called = 0;
    uint32_t recent_id = 2; /* 가다 */
    double personal_count = 9.0;
    double recent_flag = 1.0;
    double multiplier = 2.0;
    double scale = 2.0;
    double offset = 0.5;
    char layout_seen[64] = {0};
    char surface_seen[32] = {0};
};

int prov_metrics(void *user, uint32_t, double *recent, double *personal) {
    ProviderData *d = (ProviderData *)user;
    if (d->fail_metrics) return 1;
    *recent = d->recent_flag;
    *personal = d->personal_count;
    return 0;
}
int prov_recent_ids(void *user, void (*emit)(void *, uint32_t), void *ctx) {
    ProviderData *d = (ProviderData *)user;
    d->recent_called++;
    if (d->fail_recent) return 1;
    emit(ctx, d->recent_id);
    return 0;
}
int prov_recency(void *user, const char *layout, uint8_t token, double *mult) {
    ProviderData *d = (ProviderData *)user;
    (void)token;
    if (layout) {
        strncpy(d->layout_seen, layout, sizeof d->layout_seen - 1);
        d->layout_seen[sizeof d->layout_seen - 1] = 0;
    }
    if (d->fail_recency) return 1;
    *mult = d->multiplier;
    return 0;
}
int prov_calib(void *user, const char *surface, double *scale, double *offset) {
    ProviderData *d = (ProviderData *)user;
    if (surface) {
        strncpy(d->surface_seen, surface, sizeof d->surface_seen - 1);
        d->surface_seen[sizeof d->surface_seen - 1] = 0;
    }
    if (d->fail_calib) return 1;
    *scale = d->scale;
    *offset = d->offset;
    return 0;
}


class StagedCandidateTest : public CandidateTest {
  protected:
    void SetUp() override {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        static unsigned long long seq = 0;
        std::error_code ec;
        root_ = std::filesystem::temp_directory_path(ec) /
                ("hunmin-candidate-test-" + std::to_string(stamp) + "-" + std::to_string(seq++));
        std::filesystem::remove_all(root_, ec);
        std::filesystem::create_directories(root_, ec);
        ASSERT_FALSE(ec) << ec.message();
        std::filesystem::copy(std::filesystem::path(kFixture) / "candidate", root_ / "candidate",
                              std::filesystem::copy_options::recursive, ec);
        ASSERT_FALSE(ec) << ec.message();
        std::string rootstr = root_.string();
        const char *dirs[2] = {rootstr.c_str(), kRepoData};
        ctx_ = hunmin_ctx_new(dirs, 2);
        ASSERT_NE(ctx_, nullptr);
    }
    void TearDown() override {
        if (ctx_) hunmin_ctx_free(ctx_);
        ctx_ = nullptr;
        std::error_code ec;
        std::filesystem::remove_all(root_, ec);
    }
    void replace_in_file(const std::filesystem::path &p, const std::string &from,
                         const std::string &to, bool all = false) {
        std::ifstream in(p, std::ios::binary);
        std::string s((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        size_t pos = s.find(from);
        ASSERT_NE(pos, std::string::npos) << from;
        if (all) {
            while (pos != std::string::npos) {
                s.replace(pos, from.size(), to);
                pos = s.find(from, pos + to.size());
            }
        } else {
            s.replace(pos, from.size(), to);
        }
        std::ofstream out(p, std::ios::binary | std::ios::trunc);
        out << s;
    }
    void reopen_ctx() {
        if (ctx_) hunmin_ctx_free(ctx_);
        std::string rootstr = root_.string();
        const char *dirs[2] = {rootstr.c_str(), kRepoData};
        ctx_ = hunmin_ctx_new(dirs, 2);
        ASSERT_NE(ctx_, nullptr);
    }
    void enable_mixed_rules(int min_stem = 2, int max_splits = 8,
                            int max_suffix = 12, int max_candidates = 2,
                            bool suppress = true,
                            const char *classes = "\"nominal\"",
                            const char *sources =
                                "\"dictionary\", \"command\", \"compound\", \"user\"") {
        char mixed[512];
        snprintf(mixed, sizeof mixed,
                 "  \"prefix_scan_cap\": 64\n },\n"
                 " \"mixed\": {\n"
                 "  \"particle_attachment_classes\": [%s],\n"
                 "  \"stem_sources\": [%s],\n"
                 "  \"min_stem_len\": %d,\n"
                 "  \"max_splits\": %d,\n"
                 "  \"max_suffix_keys\": %d,\n"
                 "  \"max_candidates\": %d,\n"
                 "  \"suppress_when_whole_recognized\": %s\n"
                 " }\n}",
                 classes, sources, min_stem, max_splits, max_suffix,
                 max_candidates, suppress ? "true" : "false");
        replace_in_file(root_ / "candidate" / "recognize-rules.json",
                        "  \"prefix_scan_cap\": 64\n }\n}", mixed);
    }
    void set_mixed_weights(double w, double b) {
        char repl[256];
        snprintf(repl, sizeof repl,
                 "\"mixed_weight\": %.6f,\n   \"mixed_bias\": %.6f,\n   \"neutral_context\": 0.0",
                 w, b);
        replace_in_file(root_ / "candidate" / "ranking.json",
                        "\"neutral_context\": 0.0", repl, true);
    }
    void set_mixed_floor(double floor_v) {
        if (floor_v == -9999.0) {
            replace_in_file(root_ / "candidate" / "ranking.json",
                            "\"neutral_context\": 0.0", "\"neutral_context\": 0.0",
                            true);
            return;
        }
        char repl[256];
        snprintf(repl, sizeof repl,
                 "\"mixed_display_min_score\": %.6f,\n   \"neutral_context\": 0.0",
                 floor_v);
        replace_in_file(root_ / "candidate" / "ranking.json",
                        "\"neutral_context\": 0.0", repl, true);
    }
    void enable_mixed_rules_new(int min_stem = 2, int max_splits = 8,
                                int max_suffix = 12, int max_candidates = 2,
                                int min_typed = 3, int deferred = 4,
                                const char *classes = "\"nominal\"",
                                const char *sources =
                                    "\"dictionary\", \"command\", \"compound\", \"user\"") {
        char mixed[768];
        snprintf(mixed, sizeof mixed,
                 "  \"prefix_scan_cap\": 64\n },\n"
                 " \"mixed\": {\n"
                 "  \"particle_attachment_classes\": [%s],\n"
                 "  \"stem_sources\": [%s],\n"
                 "  \"min_stem_len\": %d,\n"
                 "  \"max_splits\": %d,\n"
                 "  \"max_suffix_keys\": %d,\n"
                 "  \"max_candidates\": %d,\n"
                 "  \"min_typed_keys\": %d,\n"
                 "  \"deferred_max_splits_per_call\": %d\n"
                 " }\n}",
                 classes, sources, min_stem, max_splits, max_suffix,
                 max_candidates, min_typed, deferred);
        replace_in_file(root_ / "candidate" / "recognize-rules.json",
                        "  \"prefix_scan_cap\": 64\n }\n}", mixed);
    }
    double candidate_freq(hunmin_buffered_preedit *l, int i) {
        return hunmin_buffered_preedit_candidate_feature(l, i, "frequency");
    }
    int find_pre_text(hunmin_buffered_preedit *l, const char *text) {
        int n = hunmin_buffered_preedit_candidate_count(l);
        for (int i = 0; i < n; i++)
            if (pre(hunmin_buffered_preedit_candidate_text(l, i)) == text) return i;
        return -1;
    }
    std::pair<std::string, int> run_keys(const char *keys, const char *layout,
                                         bool latin_mode, int autoswitch = 1) {
        hunmin_buffered_preedit *l = hunmin_buffered_preedit_new(
            ctx_, layout, "us-qwerty", HUNMIN_COMMIT_AT_BOUNDARY);
        if (!l) return {std::string(), -99};
        hunmin_buffered_preedit_set_option(l, "candidate_surface", 1);
        hunmin_buffered_preedit_set_option(l, "autoswitch", autoswitch);
        if (latin_mode) {
            hunmin_key_result t{};
            hunmin_buffered_preedit_toggle_language(l, &t);
        }
        std::string committed;
        int judged = -1;
        for (const char *q = keys; *q; q++) {
            hunmin_key_result out{};
            hunmin_buffered_preedit_process_key(l, (unsigned char)*q, 0, &out);
            if (out.commit && *out.commit) committed += out.commit;
            int j = hunmin_buffered_preedit_take_judgement(l);
            if (j >= 0) judged = j;
        }
        hunmin_buffered_preedit_free(l);
        return {committed, judged};
    }
    std::filesystem::path root_;
};

TEST_F(StagedCandidateTest, MalformedAndNewerDataFailClosed) {
    replace_in_file(root_ / "candidate" / "lexicon.bin", "HMLEX001", "HMLEX999");
    hunmin_buffered_preedit *l = make_layer("dubeolsik", 1);
    EXPECT_EQ(hunmin_buffered_preedit_candidate_prepare(l), 0);
    type(l, keys_of("rk"));
    EXPECT_EQ(hunmin_buffered_preedit_candidate_refresh(l), 0);
    hunmin_buffered_preedit_free(l);
}

TEST_F(StagedCandidateTest, TinyBoundsKeepExactAndFallbackCompletions) {
    const auto rk = root_ / "candidate" / "ranking.json";
    replace_in_file(rk, "\"prefix_scan_cap\": 4096", "\"prefix_scan_cap\": 1");
    replace_in_file(rk, "\"prefix_top_m\": 64", "\"prefix_top_m\": 1");
    replace_in_file(rk, "\"context_top_k\": 32", "\"context_top_k\": 1");
    replace_in_file(rk, "\"correction_pool_cap\": 1024", "\"correction_pool_cap\": 1");
    hunmin_buffered_preedit *l = make_layer("dubeolsik", 1);
    ASSERT_EQ(hunmin_buffered_preedit_candidate_prepare(l), 1);
    type(l, keys_of("rksk")); /* exact 가나 */
    int n = hunmin_buffered_preedit_candidate_refresh(l);
    EXPECT_GT(n, 0);
    EXPECT_EQ(hunmin_buffered_preedit_candidate_guard(l, 0) & HUNMIN_CANDIDATE_GUARD_DIST0_FIRST_ENTRY,
              HUNMIN_CANDIDATE_GUARD_DIST0_FIRST_ENTRY);
    EXPECT_EQ(pre(hunmin_buffered_preedit_candidate_text(l, 0)), "가나");
    hunmin_buffered_preedit_free(l);

    /* longer prefix falls back to the shorter-prefix static list; exact/source
     * union still reaches the prefix completion 가나 from typed "rk". */
    l = make_layer("dubeolsik", 1);
    type(l, keys_of("rk"));
    n = hunmin_buffered_preedit_candidate_refresh(l);
    EXPECT_GT(n, 0);
    EXPECT_NE(find_text(l, "가나"), -1);
    hunmin_buffered_preedit_free(l);

    /* provider recent candidate is never dropped by tiny prefix/bounds caps */
    ProviderData pd;
    hunmin_candidate_personal_state st{};
    st.user = &pd;
    st.schema_version = HUNMIN_CANDIDATE_PERSONAL_SCHEMA;
    st.recent_word_ids = prov_recent_ids;
    pd.recent_id = 2; /* 가다, prefix rk but not the top-1 static list */
    l = make_layer("dubeolsik", 1);
    hunmin_buffered_preedit_candidate_set_personal_state(l, &st);
    type(l, keys_of("rk"));
    n = hunmin_buffered_preedit_candidate_refresh(l);
    EXPECT_GT(n, 0);
    EXPECT_NE(find_text(l, "가다"), -1);
    hunmin_buffered_preedit_free(l);
}

TEST_F(CandidateTest, CanonicalKeyShapesAgree) {
    /* A-Z already-resolved path vs lowercase + explicit shift: one token byte. */
    for (int shape = 0; shape < 2; shape++) {
        hunmin_buffered_preedit *l = make_layer("dubeolsik", 1);
        if (shape == 0) type(l, {K('R', 0), K('k', 0)});
        else type(l, {K('r', 1), K('k', 0)});
        int n = hunmin_buffered_preedit_candidate_refresh(l);
        ASSERT_GT(n, 0);
        EXPECT_EQ(pre(hunmin_buffered_preedit_candidate_text(l, 0)), "까");
        EXPECT_EQ(std::string(hunmin_buffered_preedit_candidate_kind(l, 0)), "completion");
        hunmin_buffered_preedit_free(l);
    }
    /* Already-resolved shifted punctuation ('#') vs base '3' + shift on a
     * third, data-only served layout (sebeolsik-final 갖 = kf + 3.shift). */
    for (int shape = 0; shape < 2; shape++) {
        hunmin_buffered_preedit *l = make_layer("sebeolsik-final", 0);
        ASSERT_EQ(hunmin_buffered_preedit_candidate_prepare(l), 1);
        if (shape == 0) type(l, {K('k'), K('f'), K('#', 0)});
        else type(l, {K('k'), K('f'), K('3', 1)});
        int n = hunmin_buffered_preedit_candidate_refresh(l);
        ASSERT_GT(n, 0) << "shape " << shape;
        EXPECT_EQ(pre(hunmin_buffered_preedit_candidate_text(l, 0)), "갖");
        EXPECT_EQ(std::string(hunmin_buffered_preedit_candidate_kind(l, 0)), "completion");
        hunmin_buffered_preedit_free(l);
    }
    /* An unmapped shifted punctuation key is declined (boundary), so it cannot
     * enter the word key log; the next key starts a fresh word. */
    hunmin_buffered_preedit *l = make_layer("dubeolsik", 1);
    EXPECT_EQ(hunmin_buffered_preedit_process_key(l, '!', 0, nullptr), 0);
    EXPECT_EQ(hunmin_buffered_preedit_candidate_refresh(l), 0);
    hunmin_buffered_preedit_free(l);
}

TEST_F(CandidateTest, ExactGuardAndSuppressValid) {
    hunmin_buffered_preedit *l = make_layer("dubeolsik", 1);
    type(l, keys_of("rksk")); /* exact 가나 */
    int n = hunmin_buffered_preedit_candidate_refresh(l);
    ASSERT_GT(n, 0);
    EXPECT_EQ(hunmin_buffered_preedit_candidate_list_guard(l) & HUNMIN_CANDIDATE_GUARD_DIST0_FIRST_ACTIVE,
              HUNMIN_CANDIDATE_GUARD_DIST0_FIRST_ACTIVE);
    EXPECT_EQ(pre(hunmin_buffered_preedit_candidate_text(l, 0)), "가나");
    EXPECT_EQ(hunmin_buffered_preedit_candidate_guard(l, 0) & HUNMIN_CANDIDATE_GUARD_DIST0_FIRST_ENTRY,
              HUNMIN_CANDIDATE_GUARD_DIST0_FIRST_ENTRY);
    double gm = hunmin_buffered_preedit_candidate_margin(l);
    EXPECT_FALSE(std::isnan(gm));
    if (n == 1) EXPECT_TRUE(std::isinf(gm) && gm > 0);
    hunmin_buffered_preedit_free(l);

    /* guard off: no guard bits; exact word no longer forced to slot 0 when
     * another completion has a higher score (context/frequency weights are 0
     * for completion in this fixture, so use score text check only when diff). */
    l = make_layer("dubeolsik", 1);
    EXPECT_TRUE(hunmin_buffered_preedit_set_option(l, "candidate_guard_dist0", 0));
    type(l, keys_of("rksk"));
    n = hunmin_buffered_preedit_candidate_refresh(l);
    ASSERT_GT(n, 0);
    EXPECT_EQ(hunmin_buffered_preedit_candidate_list_guard(l), 0u);
    EXPECT_EQ(hunmin_buffered_preedit_candidate_guard(l, 0), 0u);
    hunmin_buffered_preedit_free(l);

    /* suppress-valid: empty list, bit 4 */
    l = make_layer("dubeolsik", 1);
    ASSERT_TRUE(hunmin_buffered_preedit_set_option(l, "candidate_guard_suppress_valid", 1));
    type(l, keys_of("rksk"));
    EXPECT_EQ(hunmin_buffered_preedit_candidate_refresh(l), 0);
    EXPECT_EQ(hunmin_buffered_preedit_candidate_count(l), 0);
    EXPECT_EQ(hunmin_buffered_preedit_candidate_list_guard(l),
              HUNMIN_CANDIDATE_GUARD_SUPPRESS_VALID_ACTIVE);
    /* a typo (not a valid lexicon word) is not suppressed */
    hunmin_buffered_preedit_reset(l);
    type(l, keys_of("ksrk"));
    EXPECT_GT(hunmin_buffered_preedit_candidate_refresh(l), 0);
    hunmin_buffered_preedit_free(l);
}

TEST_F(CandidateTest, OrderingMaxAndAccessorBounds) {
    hunmin_buffered_preedit *l = make_layer("dubeolsik", 1);
    ASSERT_TRUE(hunmin_buffered_preedit_set_option(l, "candidate_max", 2));
    type(l, keys_of("rk"));
    int n = hunmin_buffered_preedit_candidate_refresh(l);
    EXPECT_LE(n, 2);
    EXPECT_GT(n, 0);
    auto v = texts(l);
    for (size_t i = 1; i < v.size(); i++) EXPECT_NE(v[i], v[i - 1]);
    EXPECT_EQ(std::string(hunmin_buffered_preedit_candidate_text(l, -1)), "");
    EXPECT_EQ(std::string(hunmin_buffered_preedit_candidate_text(l, 99)), "");
    EXPECT_EQ(std::string(hunmin_buffered_preedit_candidate_kind(l, 99)), "");
    EXPECT_EQ(std::string(hunmin_buffered_preedit_candidate_cause(l, 99)), "");
    EXPECT_EQ(hunmin_buffered_preedit_candidate_first_error(l, 99), -1);
    EXPECT_EQ(hunmin_buffered_preedit_candidate_guard(l, 99), 0u);
    EXPECT_TRUE(std::isnan(hunmin_buffered_preedit_candidate_score(l, 99)));
    EXPECT_TRUE(std::isnan(hunmin_buffered_preedit_candidate_feature(l, 0, "nope")));
    EXPECT_TRUE(std::isnan(hunmin_buffered_preedit_candidate_feature(l, 99, "context")));
    const char *names[] = {"edit_cost", "frequency", "recent", "context", "distance0"};
    for (const char *nm : names)
        EXPECT_FALSE(std::isnan(hunmin_buffered_preedit_candidate_feature(l, 0, nm))) << nm;
    hunmin_buffered_preedit_free(l);
}

TEST_F(CandidateTest, EditClassesAndFirstError) {
    struct Case {
        const char *typed;
        const char *word;
        const char *cause;
        int first_error;
    } cases[] = {
        {"rkrk", "가다", "substitution", 2},
        {"ksrk", "나가", "transposition", 0},
        {"ksk", "가나", "omission", 0},
        {"rksak", "가나", "insertion", 3},
        {"rkssk", "가나", "doubling", 2},
        {"tkkk", "사자", "rare_key_recall", 2},
    };
    for (const Case &c : cases) {
        hunmin_buffered_preedit *l = make_layer("dubeolsik", 1);
        type(l, keys_of(c.typed));
        int n = hunmin_buffered_preedit_candidate_refresh(l);
        int idx = find_text(l, c.word);
        ASSERT_NE(idx, -1) << c.typed << " -> " << c.word << " (n=" << n << ")";
        EXPECT_EQ(std::string(hunmin_buffered_preedit_candidate_kind(l, idx)), "correction") << c.typed;
        EXPECT_EQ(std::string(hunmin_buffered_preedit_candidate_cause(l, idx)), c.cause) << c.typed;
        EXPECT_EQ(hunmin_buffered_preedit_candidate_first_error(l, idx), c.first_error) << c.typed;
        EXPECT_GT(hunmin_buffered_preedit_candidate_feature(l, idx, "edit_cost"), 0.0) << c.typed;
        EXPECT_EQ(hunmin_buffered_preedit_candidate_feature(l, idx, "distance0"), 0.0) << c.typed;
        hunmin_buffered_preedit_free(l);
    }
    /* completion extra_key_cost = |K|-|T| and distance0 for exact */
    hunmin_buffered_preedit *l = make_layer("dubeolsik", 1);
    type(l, keys_of("rk"));
    ASSERT_GT(hunmin_buffered_preedit_candidate_refresh(l), 0);
    int gi = find_text(l, "가");
    ASSERT_NE(gi, -1);
    EXPECT_EQ(hunmin_buffered_preedit_candidate_feature(l, gi, "distance0"), 1.0);
    EXPECT_DOUBLE_EQ(hunmin_buffered_preedit_candidate_feature(l, gi, "edit_cost"), 0.0);
    int gni = find_text(l, "가나");
    ASSERT_NE(gni, -1);
    EXPECT_EQ(std::string(hunmin_buffered_preedit_candidate_kind(l, gni)), "completion");
    EXPECT_DOUBLE_EQ(hunmin_buffered_preedit_candidate_feature(l, gni, "edit_cost"), 2.0); /* 4-2 keys */
    hunmin_buffered_preedit_free(l);
}

TEST_F(CandidateTest, EditRadiusZeroDisablesCorrections) {
    hunmin_buffered_preedit *l = make_layer("dubeolsik", 1);
    ASSERT_TRUE(hunmin_buffered_preedit_set_option(l, "candidate_edit_radius", 0));
    type(l, keys_of("ksrk"));
    EXPECT_EQ(hunmin_buffered_preedit_candidate_refresh(l), 0);
    /* prefix completion still works */
    hunmin_buffered_preedit_reset(l);
    type(l, keys_of("rk"));
    ASSERT_GT(hunmin_buffered_preedit_candidate_refresh(l), 0);
    for (const std::string &w : texts(l)) EXPECT_NO_THROW((void)w);
    EXPECT_EQ(find_text(l, "까"), -1);
    hunmin_buffered_preedit_free(l);
}

TEST_F(CandidateTest, StaleGenerationAndOptionInvalidation) {
    hunmin_buffered_preedit *l = make_layer("dubeolsik", 1);
    type(l, keys_of("rk"));
    ASSERT_GT(hunmin_buffered_preedit_candidate_refresh(l), 0);
    hunmin_key_result out{};
    EXPECT_EQ(hunmin_buffered_preedit_candidate_choose(l, 99, &out), 0);
    EXPECT_EQ(out.consumed, 0);
    EXPECT_STREQ(out.commit, "");
    out.consumed = -1;
    EXPECT_EQ(hunmin_buffered_preedit_candidate_choose(l, 0, &out), 1);
    EXPECT_EQ(out.consumed, 1);
    EXPECT_EQ(hunmin_buffered_preedit_process_key(l, 'r', 0, nullptr), 1);
    EXPECT_EQ(hunmin_buffered_preedit_candidate_count(l), 0);
    EXPECT_EQ(hunmin_buffered_preedit_candidate_choose(l, 0, &out), 0);
    EXPECT_EQ(out.consumed, 0);
    EXPECT_STREQ(out.commit, "");
    EXPECT_STREQ(out.preedit, "");
    /* every selection option is routing-only: set/get does not invalidate */
    type(l, keys_of("k"));
    ASSERT_GT(hunmin_buffered_preedit_candidate_refresh(l), 0);
    int before = hunmin_buffered_preedit_candidate_count(l);
    ASSERT_GT(before, 0);
    ASSERT_TRUE(hunmin_buffered_preedit_set_option(l, "candidate_select_key_0", 'q'));
    ASSERT_TRUE(hunmin_buffered_preedit_set_option(l, "candidate_select_key_1", 'w'));
    ASSERT_TRUE(hunmin_buffered_preedit_set_option(l, "candidate_select_key_2", 0x100 + (int)HUNMIN_KEY_F3));
    ASSERT_TRUE(hunmin_buffered_preedit_set_option(l, "candidate_select_shift_0", 1));
    ASSERT_TRUE(hunmin_buffered_preedit_set_option(l, "candidate_select_shift_1", 0));
    ASSERT_TRUE(hunmin_buffered_preedit_set_option(l, "candidate_select_key", ';'));
    ASSERT_TRUE(hunmin_buffered_preedit_set_option(l, "candidate_select_shift", 0));
    EXPECT_EQ(hunmin_buffered_preedit_candidate_count(l), before);
    EXPECT_TRUE(hunmin_buffered_preedit_candidate_choose(l, 0, &out));
    /* option change invalidates */
    type(l, keys_of("k"));
    ASSERT_GT(hunmin_buffered_preedit_candidate_refresh(l), 0);
    ASSERT_TRUE(hunmin_buffered_preedit_set_option(l, "candidate_max", 3));
    EXPECT_EQ(hunmin_buffered_preedit_candidate_count(l), 0);
    EXPECT_EQ(hunmin_buffered_preedit_candidate_choose(l, 0, &out), 0);
    /* commit_word / reset / external_text invalidate */
    ASSERT_GT(hunmin_buffered_preedit_candidate_refresh(l), 0);
    (void)hunmin_buffered_preedit_commit_word(l);
    EXPECT_EQ(hunmin_buffered_preedit_candidate_count(l), 0);
    type(l, keys_of("r"));
    ASSERT_GT(hunmin_buffered_preedit_candidate_refresh(l), 0);
    (void)hunmin_buffered_preedit_external_text(l, "x");
    EXPECT_EQ(hunmin_buffered_preedit_candidate_count(l), 0);
    hunmin_buffered_preedit_free(l);
}

TEST_F(CandidateTest, OptionsDefaultsAndValidation) {
    hunmin_buffered_preedit *l = make_layer("dubeolsik", 1);
    int v = 0;
    ASSERT_TRUE(hunmin_buffered_preedit_get_option(l, "candidate_surface", &v));
    EXPECT_EQ(v, 1);
    ASSERT_TRUE(hunmin_buffered_preedit_get_option(l, "candidate_max", &v));
    EXPECT_EQ(v, 5);
    ASSERT_TRUE(hunmin_buffered_preedit_get_option(l, "candidate_edit_radius", &v));
    EXPECT_EQ(v, 1);
    ASSERT_TRUE(hunmin_buffered_preedit_get_option(l, "candidate_guard_dist0", &v));
    EXPECT_EQ(v, 1);
    ASSERT_TRUE(hunmin_buffered_preedit_get_option(l, "candidate_guard_suppress_valid", &v));
    EXPECT_EQ(v, 0);
    /* #308 defaults: rank 0 = F1, rank 1 = F2, ranks 2..7 unbound; no legacy
     * cursor; removed candidate_digit_select reads/writes false. */
    EXPECT_EQ(std::string(), "");
    ASSERT_TRUE(hunmin_buffered_preedit_get_option(l, "candidate_select_key_0", &v));
    EXPECT_EQ(v, 0x100 + (int)HUNMIN_KEY_F1);
    ASSERT_TRUE(hunmin_buffered_preedit_get_option(l, "candidate_select_key_1", &v));
    EXPECT_EQ(v, 0x100 + (int)HUNMIN_KEY_F2);
    for (int r = 2; r < 8; r++) {
        char name[40];
        snprintf(name, sizeof name, "candidate_select_key_%d", r);
        ASSERT_TRUE(hunmin_buffered_preedit_get_option(l, name, &v)) << name;
        EXPECT_EQ(v, 0) << name;
        snprintf(name, sizeof name, "candidate_select_shift_%d", r);
        ASSERT_TRUE(hunmin_buffered_preedit_get_option(l, name, &v)) << name;
        EXPECT_EQ(v, 0) << name;
    }
    ASSERT_TRUE(hunmin_buffered_preedit_get_option(l, "candidate_select_key", &v));
    EXPECT_EQ(v, 0);
    ASSERT_TRUE(hunmin_buffered_preedit_get_option(l, "candidate_select_shift", &v));
    EXPECT_EQ(v, 0);
    EXPECT_FALSE(hunmin_buffered_preedit_get_option(l, "candidate_digit_select", &v));
    EXPECT_FALSE(hunmin_buffered_preedit_set_option(l, "candidate_digit_select", 0));
    EXPECT_FALSE(hunmin_buffered_preedit_set_option(l, "candidate_digit_select", 1));
    EXPECT_FALSE(hunmin_buffered_preedit_set_option(l, "candidate_max", 0));
    EXPECT_FALSE(hunmin_buffered_preedit_set_option(l, "candidate_max", 17));
    EXPECT_FALSE(hunmin_buffered_preedit_set_option(l, "candidate_edit_radius", 2));
    EXPECT_FALSE(hunmin_buffered_preedit_set_option(l, "candidate_surface", 2));
    EXPECT_FALSE(hunmin_buffered_preedit_set_option(l, "candidate_guard_dist0", 2));
    EXPECT_FALSE(hunmin_buffered_preedit_set_option(l, "candidate_min_margin_milli", -1));
    /* Selection bindings accept canonical printable US bases (including digits
     * and Space), F1..F12 named codes, and 0; reject uppercase/non-US/other
     * named/unknown values. */
    EXPECT_TRUE(hunmin_buffered_preedit_set_option(l, "candidate_select_key_0", '1'));
    EXPECT_TRUE(hunmin_buffered_preedit_set_option(l, "candidate_select_key_0", 0x20));
    EXPECT_TRUE(hunmin_buffered_preedit_set_option(l, "candidate_select_key_0", ';'));
    EXPECT_TRUE(hunmin_buffered_preedit_set_option(l, "candidate_select_key_0", 0x100 + (int)HUNMIN_KEY_F12));
    EXPECT_TRUE(hunmin_buffered_preedit_set_option(l, "candidate_select_key_0", 0));
    EXPECT_FALSE(hunmin_buffered_preedit_set_option(l, "candidate_select_key_0", 'A'));
    EXPECT_FALSE(hunmin_buffered_preedit_set_option(l, "candidate_select_key_0", '!'));
    EXPECT_FALSE(hunmin_buffered_preedit_set_option(l, "candidate_select_key_0", 0x7f));
    EXPECT_FALSE(hunmin_buffered_preedit_set_option(l, "candidate_select_key_0", 128));
    EXPECT_FALSE(hunmin_buffered_preedit_set_option(l, "candidate_select_key_0", 0x100 + (int)HUNMIN_KEY_ESCAPE));
    EXPECT_FALSE(hunmin_buffered_preedit_set_option(l, "candidate_select_key_0", 0x100 + (int)HUNMIN_KEY_ENTER));
    EXPECT_FALSE(hunmin_buffered_preedit_set_option(l, "candidate_select_key_0", -1));
    EXPECT_FALSE(hunmin_buffered_preedit_set_option(l, "candidate_select_key_8", 'a'));
    EXPECT_FALSE(hunmin_buffered_preedit_set_option(l, "candidate_select_shift_0", 2));
    /* Legacy cursor accepts the same canonical printable set and 0; no named F. */
    EXPECT_TRUE(hunmin_buffered_preedit_set_option(l, "candidate_select_key", '1'));
    EXPECT_TRUE(hunmin_buffered_preedit_set_option(l, "candidate_select_key", 0x20));
    EXPECT_TRUE(hunmin_buffered_preedit_set_option(l, "candidate_select_key", 0));
    EXPECT_FALSE(hunmin_buffered_preedit_set_option(l, "candidate_select_key", 'A'));
    EXPECT_FALSE(hunmin_buffered_preedit_set_option(l, "candidate_select_key", 0x100 + (int)HUNMIN_KEY_F1));
    EXPECT_FALSE(hunmin_buffered_preedit_set_option(l, "candidate_select_key", 128));
    EXPECT_FALSE(hunmin_buffered_preedit_set_option(l, "candidate_select_shift", 2));
    EXPECT_TRUE(hunmin_buffered_preedit_set_option(l, "candidate_max", 16));
    EXPECT_TRUE(hunmin_buffered_preedit_get_option(l, "candidate_max", &v));
    EXPECT_EQ(v, 16);
    hunmin_buffered_preedit_free(l);
}

TEST_F(CandidateTest, SharedSelectionKeyCodecAndNormalization) {
    const char *good = "F1,F2,,,,,,";
    hunmin_candidate_select_keys keys;
    ASSERT_EQ(hunmin_candidate_select_keys_parse(good, &keys), 1);
    EXPECT_EQ(keys.key[0], 0x100 + (int)HUNMIN_KEY_F1);
    EXPECT_EQ(keys.key[1], 0x100 + (int)HUNMIN_KEY_F2);
    for (int r = 2; r < 8; r++) EXPECT_EQ(keys.key[r], 0);
    char out[HUNMIN_CANDIDATE_SELECT_KEYS_CAP];
    ASSERT_EQ(hunmin_candidate_select_keys_format(&keys, out, sizeof out), 1);
    EXPECT_STREQ(out, good);
    const char *digitSpace = "U+0031,U+0020,,,,,,";
    ASSERT_EQ(hunmin_candidate_select_keys_parse(digitSpace, &keys), 1);
    EXPECT_EQ(keys.key[0], '1');
    EXPECT_EQ(keys.key[1], ' ');
    ASSERT_EQ(hunmin_candidate_select_keys_format(&keys, out, sizeof out), 1);
    EXPECT_STREQ(out, digitSpace);
    ASSERT_EQ(hunmin_candidate_select_keys_parse("Shift+U+0031,Shift+F1,,,,,,", &keys), 1);
    EXPECT_EQ(keys.key[0], '1'); EXPECT_EQ(keys.shift[0], 1);
    EXPECT_EQ(keys.key[1], 0x100 + (int)HUNMIN_KEY_F1); EXPECT_EQ(keys.shift[1], 1);
    /* max canonical length is 103 chars / 104 bytes with NUL */
    std::string worst;
    const char *tok[8] = {"Shift+U+0061","Shift+U+0062","Shift+U+0063","Shift+U+0064",
                          "Shift+U+0065","Shift+U+0066","Shift+U+0067","Shift+U+0068"};
    for (int i = 0; i < 8; i++) { if (i) worst += ","; worst += tok[i]; }
    EXPECT_EQ(worst.size(), (size_t)103);
    ASSERT_EQ(hunmin_candidate_select_keys_parse(worst.c_str(), &keys), 1);
    ASSERT_EQ(hunmin_candidate_select_keys_format(&keys, out, sizeof out), 1);
    EXPECT_EQ(std::string(out), worst);
    EXPECT_EQ(hunmin_candidate_select_keys_valid((worst + ",F1").c_str()), 0);
    char small[20];
    EXPECT_EQ(hunmin_candidate_select_keys_format(&keys, small, sizeof small), 0);
    for (const char *bad : {"", ",", "F0,,,,,,,", "F13,,,,,,,", "F01,,,,,,,",
                            "U+0041,,,,,,,", "U+0021,,,,,,,", "U+0061,U+0061,,,,,,",
                            "F1,F1,,,,,,", "F1,F2,,,,,,,", "F1,F2,F3,F4,F5,F6,F7,F8,F9",
                            " F1,F2,,,,,,", "F1,F2,,,,,,x", "U+00a1,,,,,,,",
                            "Shift+,,,,,,,", "F1,Shift+,,,,,,",
                            "Shift+Shift+F1,,,,,,,", "F1,F2,F3,F4,F5,F6,F7,F8,F9"}) {
        EXPECT_EQ(hunmin_candidate_select_keys_valid(bad), 0) << bad;
    }
    /* formatter rejects duplicate (key, shift) structs and empty+shift */
    {
        hunmin_candidate_select_keys dup;
        memset(&dup, 0, sizeof dup);
        dup.key[0] = 'a'; dup.key[1] = 'a';
        char txt[HUNMIN_CANDIDATE_SELECT_KEYS_CAP];
        EXPECT_EQ(hunmin_candidate_select_keys_format(&dup, txt, sizeof txt), 0);
        dup.shift[0] = 1; dup.shift[1] = 1;
        EXPECT_EQ(hunmin_candidate_select_keys_format(&dup, txt, sizeof txt), 0);
        dup.shift[0] = 0; dup.shift[1] = 1;
        ASSERT_EQ(hunmin_candidate_select_keys_format(&dup, txt, sizeof txt), 1);
        EXPECT_STREQ(txt, "U+0061,Shift+U+0061,,,,,,");
        hunmin_candidate_select_keys parsed;
        ASSERT_EQ(hunmin_candidate_select_keys_parse(txt, &parsed), 1);
        EXPECT_EQ(memcmp(&dup, &parsed, sizeof dup), 0);
        hunmin_candidate_select_keys dup_f = {};
        dup_f.key[0] = 0x100 + (int)HUNMIN_KEY_F1;
        dup_f.key[1] = 0x100 + (int)HUNMIN_KEY_F1;
        EXPECT_EQ(hunmin_candidate_select_keys_format(&dup_f, txt, sizeof txt), 0);
        hunmin_candidate_select_keys empty_shift = {};
        empty_shift.shift[0] = 1;
        EXPECT_EQ(hunmin_candidate_select_keys_format(&empty_shift, txt, sizeof txt), 0);
    }
    /* canonical US normalization across frontend key shapes */
    struct V { uint32_t sym, in_shift, base, out_shift; } vs[] = {
        {'A', 0, 'a', 1}, {'z', 1, 'z', 1}, {'1', 1, '1', 1},
        {'!', 0, '1', 1}, {'@', 1, '2', 1}, {':', 0, ';', 1},
        {'"', 0, '\'', 1}, {'?', 0, '/', 1}, {'~', 0, '`', 1},
        {'_', 0, '-', 1}, {'+', 0, '=', 1}, {'{', 0, '[', 1},
        {'}', 0, ']', 1}, {'|', 0, '\\', 1}, {'<', 0, ',', 1},
        {'>', 0, '.', 1}, {' ', 0, ' ', 0}, {' ', 1, ' ', 1},
        {';', 0, ';', 0}, {'0', 0, '0', 0},
    };
    for (const V &v : vs) {
        uint32_t base = 0, sh = 0;
        ASSERT_EQ(hunmin_candidate_select_normalize_key(v.sym, v.in_shift, &base, &sh), 1) << v.sym;
        EXPECT_EQ(base, v.base); EXPECT_EQ(sh, v.out_shift);
    }
    uint32_t b = 0, sh = 0;
    EXPECT_EQ(hunmin_candidate_select_normalize_key(0x00e9, 0, &b, &sh), 0);
    EXPECT_EQ(hunmin_candidate_select_normalize_key('!', 0, nullptr, &sh), 0);

    /* Shared C/Python codec + normalization fixture (same file consumed by
     * tools/suggestion-record.py --selfcheck). */
    {
        std::ifstream f("tests/suggestion/selection-key-vectors.json", std::ios::binary);
        ASSERT_TRUE(f.good()) << "selection-key shared fixture missing";
        std::string body((std::istreambuf_iterator<char>(f)),
                         std::istreambuf_iterator<char>());
        cJSON *root = cJSON_ParseWithLength(body.data(), body.size());
        ASSERT_NE(root, nullptr) << "selection-key fixture JSON";
        const cJSON *valid = cJSON_GetObjectItemCaseSensitive(root, "valid");
        const cJSON *invalid = cJSON_GetObjectItemCaseSensitive(root, "invalid");
        const cJSON *roundtrip = cJSON_GetObjectItemCaseSensitive(root, "format_roundtrip");
        const cJSON *freject = cJSON_GetObjectItemCaseSensitive(root, "format_reject");
        const cJSON *norm = cJSON_GetObjectItemCaseSensitive(root, "normalize");
        ASSERT_TRUE(cJSON_IsArray(valid) && cJSON_IsArray(invalid) &&
                    cJSON_IsArray(roundtrip) && cJSON_IsArray(freject) &&
                    cJSON_IsArray(norm));
        if (cJSON_IsArray(valid)) {
            const cJSON *it = nullptr;
            cJSON_ArrayForEach(it, valid) {
                ASSERT_TRUE(cJSON_IsString(it));
                ASSERT_EQ(hunmin_candidate_select_keys_valid(it->valuestring), 1)
                    << it->valuestring;
                ASSERT_EQ(hunmin_candidate_select_keys_parse(it->valuestring, &keys), 1)
                    << it->valuestring;
                ASSERT_EQ(hunmin_candidate_select_keys_format(&keys, out, sizeof out), 1)
                    << it->valuestring;
                EXPECT_STREQ(out, it->valuestring);
            }
        }
        if (cJSON_IsArray(invalid)) {
            const cJSON *it = nullptr;
            cJSON_ArrayForEach(it, invalid) {
                ASSERT_TRUE(cJSON_IsString(it));
                EXPECT_EQ(hunmin_candidate_select_keys_valid(it->valuestring), 0)
                    << it->valuestring;
            }
        }
        auto load_keys = [](const cJSON *obj, hunmin_candidate_select_keys *k) {
            memset(k, 0, sizeof *k);
            const cJSON *karr = cJSON_GetObjectItemCaseSensitive(obj, "keys");
            const cJSON *sarr = cJSON_GetObjectItemCaseSensitive(obj, "shifts");
            for (int i = 0; i < 8 && cJSON_IsArray(karr) && cJSON_IsArray(sarr); i++) {
                k->key[i] = cJSON_GetArrayItem(karr, i)->valueint;
                k->shift[i] = cJSON_GetArrayItem(sarr, i)->valueint;
            }
        };
        auto check_roundtrip = [&](const cJSON *it) {
            ASSERT_TRUE(cJSON_IsObject(it));
            hunmin_candidate_select_keys k;
            load_keys(it, &k);
            char txt[HUNMIN_CANDIDATE_SELECT_KEYS_CAP];
            ASSERT_EQ(hunmin_candidate_select_keys_format(&k, txt, sizeof txt), 1);
            ASSERT_TRUE(cJSON_IsString(cJSON_GetObjectItemCaseSensitive(it, "text")));
            const char *want = cJSON_GetObjectItemCaseSensitive(it, "text")->valuestring;
            EXPECT_STREQ(txt, want);
            hunmin_candidate_select_keys parsed;
            ASSERT_EQ(hunmin_candidate_select_keys_parse(txt, &parsed), 1) << want;
            EXPECT_EQ(memcmp(&k, &parsed, sizeof k), 0) << want;
        };
        if (cJSON_IsArray(roundtrip)) {
            const cJSON *it = nullptr;
            cJSON_ArrayForEach(it, roundtrip) check_roundtrip(it);
        }
        if (cJSON_IsArray(freject)) {
            const cJSON *it = nullptr;
            cJSON_ArrayForEach(it, freject) {
                ASSERT_TRUE(cJSON_IsObject(it));
                hunmin_candidate_select_keys k;
                load_keys(it, &k);
                char txt[HUNMIN_CANDIDATE_SELECT_KEYS_CAP];
                EXPECT_EQ(hunmin_candidate_select_keys_format(&k, txt, sizeof txt), 0)
                    << (cJSON_GetObjectItemCaseSensitive(it, "name") &&
                        cJSON_GetObjectItemCaseSensitive(it, "name")->valuestring
                            ? cJSON_GetObjectItemCaseSensitive(it, "name")->valuestring
                            : "?");
            }
        }
        if (cJSON_IsArray(norm)) {
            const cJSON *it = nullptr;
            cJSON_ArrayForEach(it, norm) {
                ASSERT_TRUE(cJSON_IsObject(it));
                const cJSON *sym = cJSON_GetObjectItemCaseSensitive(it, "sym");
                const cJSON *ins = cJSON_GetObjectItemCaseSensitive(it, "shift");
                const cJSON *bout = cJSON_GetObjectItemCaseSensitive(it, "base");
                const cJSON *sout = cJSON_GetObjectItemCaseSensitive(it, "out_shift");
                ASSERT_TRUE(cJSON_IsNumber(sym) && cJSON_IsNumber(ins) &&
                            cJSON_IsNumber(bout) && cJSON_IsNumber(sout));
                uint32_t base = 0, shift_out = 0;
                ASSERT_EQ(hunmin_candidate_select_normalize_key(
                              (uint32_t)sym->valueint, (uint32_t)ins->valueint,
                              &base, &shift_out), 1)
                    << "sym " << sym->valueint;
                EXPECT_EQ((int)base, bout->valueint) << "sym " << sym->valueint;
                EXPECT_EQ((int)shift_out, sout->valueint) << "sym " << sym->valueint;
            }
        }
        cJSON_Delete(root);
    }
    /* parse_or_default falls back to F1/F2; apply sets layer options */
    EXPECT_EQ(hunmin_candidate_select_keys_parse_or_default("bad", &keys), 0);
    EXPECT_EQ(keys.key[0], 0x100 + (int)HUNMIN_KEY_F1);
    EXPECT_EQ(keys.key[1], 0x100 + (int)HUNMIN_KEY_F2);
    hunmin_buffered_preedit *l = make_layer("dubeolsik", 1);
    EXPECT_EQ(hunmin_candidate_select_keys_apply(l, "U+0031,U+0020,,,,,,"), 1);
    int v = 0;
    ASSERT_TRUE(hunmin_buffered_preedit_get_option(l, "candidate_select_key_0", &v));
    EXPECT_EQ(v, '1');
    ASSERT_TRUE(hunmin_buffered_preedit_get_option(l, "candidate_select_key_1", &v));
    EXPECT_EQ(v, ' ');
    EXPECT_EQ(hunmin_candidate_select_keys_apply(l, "invalid"), 0);
    ASSERT_TRUE(hunmin_buffered_preedit_get_option(l, "candidate_select_key_0", &v));
    EXPECT_EQ(v, 0x100 + (int)HUNMIN_KEY_F1);
    hunmin_buffered_preedit_free(l);
}

TEST_F(CandidateTest, WordModeChooseDeliversWholeWordOnceAndClearsState) {
    hunmin_buffered_preedit *l = make_layer("dubeolsik", 1, HUNMIN_COMMIT_AT_BOUNDARY);
    ASSERT_TRUE(hunmin_buffered_preedit_set_option(l, "W", 1));
    type(l, keys_of("rk")); /* 가 composing, held in preedit */
    ASSERT_GT(hunmin_buffered_preedit_candidate_refresh(l), 0);
    int gi = find_text(l, "가나");
    ASSERT_NE(gi, -1);
    hunmin_key_result out{};
    ASSERT_EQ(hunmin_buffered_preedit_candidate_choose(l, gi, &out), 1);
    EXPECT_EQ(out.consumed, 1);
    EXPECT_EQ(pre(out.commit), "가나 ");
    EXPECT_EQ(std::string(out.preedit), "");
    EXPECT_EQ(std::string(hunmin_buffered_preedit_delivered(l)), out.commit);
    EXPECT_EQ(std::string(hunmin_buffered_preedit_display(l)), "");
    EXPECT_EQ(hunmin_buffered_preedit_candidate_count(l), 0);
    EXPECT_EQ(hunmin_buffered_preedit_candidate_refresh(l), 0);
    int ovr = 99;
    ASSERT_TRUE(hunmin_buffered_preedit_get_option(l, "W", &ovr));
    EXPECT_EQ(ovr, 1) << "candidate_choose clears composition without wiping option overrides";
    hunmin_buffered_preedit_free(l);
}

TEST_F(CandidateTest, StaleAndFailedChooseClearDeliveredAfterCommit) {
    /* #515: a successful choose leaves its commit in the layer's delivered
     * slot. A following stale/failed choose returns 0 and commits nothing, so
     * delivered must not keep exposing the earlier candidate/key text. */
    hunmin_buffered_preedit *l = make_layer("dubeolsik", 1);
    ASSERT_NE(l, nullptr);
    type(l, keys_of("rk"));
    ASSERT_GT(hunmin_buffered_preedit_candidate_refresh(l), 0);
    int gi = find_text(l, "가나");
    ASSERT_NE(gi, -1);
    uint64_t gen = hunmin_buffered_preedit_candidate_list_generation(l);
    ASSERT_NE(gen, 0u);
    hunmin_key_result out{};
    ASSERT_EQ(hunmin_buffered_preedit_candidate_choose(l, gi, &out), 1);
    ASSERT_TRUE(out.commit && *out.commit);
    ASSERT_STREQ(hunmin_buffered_preedit_delivered(l), out.commit);

    out = hunmin_key_result{};
    EXPECT_EQ(hunmin_buffered_preedit_candidate_choose_at(l, 0, gen, &out), 0)
        << "stale generation after the real commit is rejected";
    EXPECT_EQ(out.consumed, 0);
    EXPECT_STREQ(out.commit, "");
    EXPECT_STREQ(hunmin_buffered_preedit_delivered(l), "")
        << "stale choose_at must not leak an earlier candidate commit";
    hunmin_buffered_preedit_free(l);

    /* A failed choose after a real boundary commit likewise clears delivered. */
    l = make_layer("dubeolsik", 1);
    ASSERT_NE(l, nullptr);
    type(l, keys_of("rk"));
    const std::string committed = hunmin_buffered_preedit_commit_word(l);
    ASSERT_FALSE(committed.empty());
    ASSERT_STREQ(hunmin_buffered_preedit_delivered(l), committed.c_str());
    out = hunmin_key_result{};
    EXPECT_EQ(hunmin_buffered_preedit_candidate_choose(l, 0, &out), 0);
    EXPECT_EQ(out.consumed, 0);
    EXPECT_STREQ(out.commit, "");
    EXPECT_STREQ(hunmin_buffered_preedit_delivered(l), "")
        << "failed choose must not leak the preceding boundary commit";
    hunmin_buffered_preedit_free(l);
}

TEST_F(CandidateTest, SyllableModeReplacesOnlyLayerHeldSpan) {
    hunmin_buffered_preedit *l = make_layer("dubeolsik", 1, HUNMIN_COMMIT_PER_SYLLABLE);
    std::string committed;
    type(l, keys_of("rksk"), &committed);
    EXPECT_EQ(pre(committed.c_str()), "가") << "syllable mode delivered 가, holds 나";
    ASSERT_GT(hunmin_buffered_preedit_candidate_refresh(l), 0);
    int gi = find_text(l, "가나");
    ASSERT_NE(gi, -1);
    EXPECT_EQ(std::string(hunmin_buffered_preedit_candidate_kind(l, gi)), "completion");
    /* 가 delivered; held 나; whole-word search finds 가나 and replaces only 나 */
    hunmin_key_result out{};
    ASSERT_EQ(hunmin_buffered_preedit_candidate_choose(l, gi, &out), 1);
    EXPECT_EQ(out.consumed, 1);
    EXPECT_EQ(pre(out.commit), "나 ");
    EXPECT_EQ(std::string(out.preedit), "");
    EXPECT_EQ(std::string(hunmin_buffered_preedit_delivered(l)), out.commit);
    EXPECT_EQ(pre(committed.c_str()) + pre(out.commit), "가나 "); /* FE1 equality + trailing space */
    EXPECT_EQ(hunmin_buffered_preedit_candidate_count(l), 0);
    hunmin_buffered_preedit_free(l);
}

TEST_F(CandidateTest, SyllableModeRejectsDifferentDeliveredSyllableAndAllowsEmptySuffix) {
    /* sin3-p2-basic: kf = 가; third key h commits 가 and leaves the single cho
     * ᄂ composing, so word_keys is kfh and candidate 가 is one deletion away
     * (empty suffix after the delivered syllable). */
    hunmin_buffered_preedit *l = make_layer("sin3-p2-basic", 0, HUNMIN_COMMIT_PER_SYLLABLE);
    std::string committed;
    type(l, keys_of("kfh"), &committed);
    EXPECT_EQ(pre(committed.c_str()), "가");
    ASSERT_GT(hunmin_buffered_preedit_candidate_refresh(l), 0);
    EXPECT_NE(find_text(l, "가나"), -1);
    EXPECT_EQ(find_text(l, "각"), -1) << "가 delivered, 각 differs in the delivered syllable";
    int gi = find_text(l, "가");
    ASSERT_NE(gi, -1) << "candidate ending at delivered prefix is eligible with empty suffix";
    hunmin_key_result out{};
    ASSERT_EQ(hunmin_buffered_preedit_candidate_choose(l, gi, &out), 1);
    EXPECT_EQ(std::string(out.commit), " ");
    EXPECT_EQ(std::string(out.preedit), "");
    EXPECT_EQ(std::string(hunmin_buffered_preedit_display(l)), "");
    hunmin_buffered_preedit_free(l);
}

TEST_F(CandidateTest, TsfInterimTakeWordUsesWholeWordKeys) {
    hunmin_buffered_preedit *l = make_layer("dubeolsik", 1, HUNMIN_COMMIT_AT_BOUNDARY);
    type(l, keys_of("rksk"));
    const char *twp = hunmin_buffered_preedit_take_word(l);
    std::string tw = twp ? twp : ""; /* layer buffer; copy before choose overwrites it */
    EXPECT_EQ(pre(tw.c_str()), "가") << "finished syllable moved to document";
    ASSERT_GT(hunmin_buffered_preedit_candidate_refresh(l), 0);
    int gi = find_text(l, "가나");
    ASSERT_NE(gi, -1) << "whole-word word_keys rksk finds 가나 after 가 delivered";
    hunmin_key_result out{};
    ASSERT_EQ(hunmin_buffered_preedit_candidate_choose(l, gi, &out), 1);
    EXPECT_EQ(pre(out.commit), "나 ") << "choose never rewrites document text";
    EXPECT_EQ(pre(tw.c_str()) + pre(out.commit), "가나 ");
    EXPECT_EQ(hunmin_buffered_preedit_candidate_refresh(l), 0) << "no held text -> no candidates";
    hunmin_buffered_preedit_free(l);
}

TEST_F(CandidateTest, WordCapHalfFlushTracksClientPrefix) {
    hunmin_buffered_preedit *l = make_layer("dubeolsik", 1, HUNMIN_COMMIT_AT_BOUNDARY);
    ASSERT_TRUE(hunmin_buffered_preedit_set_option(l, "word_cap", 10)); /* 9-byte 가 + 3-byte ㄴ > 10 */
    std::string committed;
    type(l, keys_of("rksk"), &committed);
    EXPECT_EQ(pre(committed.c_str()), "가");
    ASSERT_GT(hunmin_buffered_preedit_candidate_refresh(l), 0);
    int gi = find_text(l, "가나");
    ASSERT_NE(gi, -1);
    hunmin_key_result out{};
    ASSERT_EQ(hunmin_buffered_preedit_candidate_choose(l, gi, &out), 1);
    EXPECT_EQ(pre(out.commit), "나 ");
    EXPECT_EQ(pre(committed.c_str()) + pre(out.commit), "가나 ");
    hunmin_buffered_preedit_free(l);
}

TEST_F(CandidateTest, BackspaceRestoresKeyStateAndCandidates) {
    /* #509: a successful BackSpace pop restores the exact pre-key state; it
     * never marks keys_bad/keys_unreliable, and the recomputed candidate list
     * equals the list the restored prefix (P) produced fresh. */
    hunmin_buffered_preedit *l = make_layer("dubeolsik", 1);
    hunmin_buffered_preedit *fresh = make_layer("dubeolsik", 1);
    ASSERT_NE(l, nullptr);
    ASSERT_NE(fresh, nullptr);
    type(l, keys_of("rksk"));
    ASSERT_GT(hunmin_buffered_preedit_candidate_refresh(l), 0);
    hunmin_buffered_preedit_process_key(l, 0x08, 0, nullptr);
    type(fresh, keys_of("rks"));
    ASSERT_GT(hunmin_buffered_preedit_candidate_refresh(fresh), 0);
    ASSERT_GT(hunmin_buffered_preedit_candidate_refresh(l), 0)
        << "restored candidates are recomputed, not abstained";
    EXPECT_EQ(texts(l), texts(fresh));
    EXPECT_STREQ(hunmin_buffered_preedit_candidate_typed_word(l),
                 hunmin_buffered_preedit_candidate_typed_word(fresh));
    EXPECT_EQ(hunmin_buffered_preedit_candidate_typed_key_count(l), 3);
    hunmin_buffered_preedit_free(l);
    hunmin_buffered_preedit_free(fresh);

    /* A second BackSpace restores the empty whole word and applies the
     * fresh-word reset (empty candidates, no flags). */
    l = make_layer("dubeolsik", 1);
    type(l, keys_of("rk"));
    ASSERT_GT(hunmin_buffered_preedit_candidate_refresh(l), 0);
    hunmin_buffered_preedit_process_key(l, 0x08, 0, nullptr);
    EXPECT_STREQ(hunmin_buffered_preedit_candidate_typed_word(l), "\u3131");
    EXPECT_EQ(hunmin_buffered_preedit_candidate_typed_key_count(l), 1);
    EXPECT_GT(hunmin_buffered_preedit_candidate_refresh(l), 0);
    hunmin_buffered_preedit_process_key(l, 0x08, 0, nullptr);
    EXPECT_STREQ(hunmin_buffered_preedit_candidate_typed_word(l), "");
    EXPECT_EQ(hunmin_buffered_preedit_candidate_typed_key_count(l), 0);
    EXPECT_EQ(hunmin_buffered_preedit_candidate_refresh(l), 0);
    hunmin_buffered_preedit_free(l);
}

TEST_F(CandidateTest, SuspendClearsAndClassifierPrecedence) {
    hunmin_buffered_preedit *l = make_layer("dubeolsik", 1);
    type(l, keys_of("rk"));
    ASSERT_GT(hunmin_buffered_preedit_candidate_refresh(l), 0);
    hunmin_key_event ev{};
    ev.id = HUNMIN_KEY_TEXT;
    ev.base = ';';
    ev.candidates_open = 1;
    /* default: F1/F2 are the only selection bindings; digits, Space,
     * punctuation and named non-F keys are not claimed. */
    EXPECT_EQ(hunmin_buffered_preedit_classify(l, &ev), HUNMIN_KEY_FEED);
    for (char c : std::string("1 2\t;q")) {
        hunmin_key_event plain{};
        plain.id = HUNMIN_KEY_TEXT;
        plain.base = (uint8_t)c;
        plain.candidates_open = 1;
        EXPECT_EQ(hunmin_buffered_preedit_classify(l, &plain), HUNMIN_KEY_FEED)
            << (int)c;
    }
    {
        hunmin_key_event f1{};
        f1.id = HUNMIN_KEY_F1;
        f1.base = 0x70; /* TSF-like nonzero base: named match is id-only */
        f1.candidates_open = 1;
        int sr = -9;
        int ei = hunmin_buffered_preedit_candidate_select_target(l, &f1, &sr);
        ASSERT_GE(ei, 0);
        EXPECT_EQ(sr, 0);
        EXPECT_EQ(hunmin_buffered_preedit_classify(l, &f1), HUNMIN_KEY_CANDIDATE_SELECT);
        hunmin_key_event f2 = f1;
        f2.id = HUNMIN_KEY_F2;
        EXPECT_GE(hunmin_buffered_preedit_candidate_select_target(l, &f2, &sr), 0);
        EXPECT_EQ(sr, 1);
    }
    ASSERT_TRUE(hunmin_buffered_preedit_set_option(l, "candidate_select_key", ';'));
    ASSERT_GT(hunmin_buffered_preedit_candidate_refresh(l), 0);
    EXPECT_EQ(hunmin_buffered_preedit_classify(l, &ev), HUNMIN_KEY_CANDIDATE_SELECT);
    ev.candidates_open = 0;
    EXPECT_NE(hunmin_buffered_preedit_classify(l, &ev), HUNMIN_KEY_CANDIDATE_SELECT);
    ev.candidates_open = 1;
    ev.shift = 1;
    EXPECT_NE(hunmin_buffered_preedit_classify(l, &ev), HUNMIN_KEY_CANDIDATE_SELECT);
    ev.shift = 0;

    /* suspend(l,1) clears the cached list and ignores FE24 select; Hanja
     * navigation keys still route to HUNMIN_KEY_CANDIDATE */
    hunmin_buffered_preedit_candidate_suspend(l, 1);
    EXPECT_EQ(hunmin_buffered_preedit_candidate_count(l), 0);
    EXPECT_EQ(hunmin_buffered_preedit_candidate_refresh(l), 0);
    EXPECT_NE(hunmin_buffered_preedit_classify(l, &ev), HUNMIN_KEY_CANDIDATE_SELECT);
    hunmin_key_event enter{};
    enter.id = HUNMIN_KEY_ENTER;
    enter.candidates_open = 1;
    EXPECT_EQ(hunmin_buffered_preedit_classify(l, &enter), HUNMIN_KEY_CANDIDATE);
    hunmin_buffered_preedit_candidate_suspend(l, 0);
    EXPECT_GT(hunmin_buffered_preedit_candidate_refresh(l), 0);
    EXPECT_EQ(hunmin_buffered_preedit_classify(l, &ev), HUNMIN_KEY_CANDIDATE_SELECT);
    /* reset clears the FE21 suspend flag too: a new layer context is unsuspended */
    hunmin_buffered_preedit_candidate_suspend(l, 1);
    EXPECT_EQ(hunmin_buffered_preedit_candidate_refresh(l), 0);
    hunmin_buffered_preedit_reset(l);
    type(l, keys_of("rk"));
    EXPECT_GT(hunmin_buffered_preedit_candidate_refresh(l), 0)
        << "reset must clear suspended";
    hunmin_buffered_preedit_reset(l);
    type(l, keys_of("rk"));
    ASSERT_GT(hunmin_buffered_preedit_candidate_refresh(l), 0);
    /* select_shift row */
    ASSERT_TRUE(hunmin_buffered_preedit_set_option(l, "candidate_select_shift", 1));
    ASSERT_GT(hunmin_buffered_preedit_candidate_refresh(l), 0);
    ev.shift = 1;
    EXPECT_EQ(hunmin_buffered_preedit_classify(l, &ev), HUNMIN_KEY_CANDIDATE_SELECT);
    ev.shift = 0;
    EXPECT_NE(hunmin_buffered_preedit_classify(l, &ev), HUNMIN_KEY_CANDIDATE_SELECT);
    /* language key precedes selection binding; a chord mod means not selection */
    hunmin_key_event lang{};
    lang.base = ';';
    lang.candidates_open = 1;
    lang.language_key = 1;
    EXPECT_NE(hunmin_buffered_preedit_classify(l, &lang), HUNMIN_KEY_CANDIDATE_SELECT);
    ev.candidates_open = 1;
    ev.shift = 1;
    ev.mods = HUNMIN_MOD_CTRL;
    EXPECT_NE(hunmin_buffered_preedit_classify(l, &ev), HUNMIN_KEY_CANDIDATE_SELECT);
    hunmin_buffered_preedit_free(l);
}

TEST_F(CandidateTest, ContextRingUpdatesAndClears) {
    hunmin_buffered_preedit *l = make_layer("dubeolsik", 1);
    /* baseline: no previous word */
    type(l, keys_of("rk"));
    ASSERT_GT(hunmin_buffered_preedit_candidate_refresh(l), 0);
    double base_score = hunmin_buffered_preedit_candidate_score(l, find_text(l, "가나"));
    hunmin_buffered_preedit_free(l);

    /* boundary commits 가: context ring has previous 가 */
    l = make_layer("dubeolsik", 1);
    type(l, keys_of("rk"));
    const char *w = hunmin_buffered_preedit_commit_word(l);
    EXPECT_EQ(pre(w), "가");
    type(l, keys_of("rk"));
    ASSERT_GT(hunmin_buffered_preedit_candidate_refresh(l), 0);
    int gi = find_text(l, "가나");
    ASSERT_NE(gi, -1);
    double with_ctx = hunmin_buffered_preedit_candidate_score(l, gi);
    EXPECT_NE(with_ctx, base_score);
    /* context_clear invalidates and reverts to no previous word */
    hunmin_buffered_preedit_candidate_context_clear(l);
    EXPECT_EQ(hunmin_buffered_preedit_candidate_count(l), 0);
    ASSERT_GT(hunmin_buffered_preedit_candidate_refresh(l), 0);
    EXPECT_NEAR(hunmin_buffered_preedit_candidate_score(l, find_text(l, "가나")), base_score, 1e-9);
    /* reset clears the ring too */
    type(l, keys_of("rk"));
    (void)hunmin_buffered_preedit_commit_word(l);
    hunmin_buffered_preedit_reset(l);
    type(l, keys_of("rk"));
    ASSERT_GT(hunmin_buffered_preedit_candidate_refresh(l), 0);
    EXPECT_NEAR(hunmin_buffered_preedit_candidate_score(l, find_text(l, "가나")), base_score, 1e-9);
    hunmin_buffered_preedit_free(l);
    /* chosen candidate ending the word updates the ring with that word */
    l = make_layer("dubeolsik", 1);
    type(l, keys_of("rk"));
    ASSERT_GT(hunmin_buffered_preedit_candidate_refresh(l), 0);
    double plain_gada = hunmin_buffered_preedit_candidate_score(l, find_text(l, "가다"));
    hunmin_buffered_preedit_free(l);
    l = make_layer("dubeolsik", 1);
    type(l, keys_of("rksk"));
    ASSERT_GT(hunmin_buffered_preedit_candidate_refresh(l), 0);
    int ci = find_text(l, "가나");
    ASSERT_NE(ci, -1);
    hunmin_key_result out{};
    ASSERT_EQ(hunmin_buffered_preedit_candidate_choose(l, ci, &out), 1);
    type(l, keys_of("rk"));
    ASSERT_GT(hunmin_buffered_preedit_candidate_refresh(l), 0);
    int gi2 = find_text(l, "가다");
    ASSERT_NE(gi2, -1);
    EXPECT_NE(hunmin_buffered_preedit_candidate_score(l, gi2), plain_gada);
    hunmin_buffered_preedit_candidate_context_clear(l);
    ASSERT_GT(hunmin_buffered_preedit_candidate_refresh(l), 0);
    EXPECT_NEAR(hunmin_buffered_preedit_candidate_score(l, find_text(l, "가다")), plain_gada, 1e-9);
    /* external_text clears the ring and invalidates */
    type(l, keys_of(" "));
    type(l, keys_of("rk"));
    ASSERT_GT(hunmin_buffered_preedit_candidate_refresh(l), 0);
    (void)hunmin_buffered_preedit_external_text(l, "x");
    EXPECT_EQ(hunmin_buffered_preedit_candidate_count(l), 0);
    hunmin_buffered_preedit_free(l);
}

TEST_F(CandidateTest, LanguageChangeClearsContextRing) {
    const char *dirs[2] = {kFixture, kRepoData};
    hunmin_ctx *ctx = hunmin_ctx_new(dirs, 2);
    ASSERT_NE(ctx, nullptr);
    hunmin_buffered_preedit *l = hunmin_buffered_preedit_new(ctx, "dubeolsik", "us-qwerty", HUNMIN_COMMIT_AT_BOUNDARY);
    ASSERT_NE(l, nullptr);
    ASSERT_TRUE(hunmin_buffered_preedit_set_option(l, "candidate_surface", 1));
    type(l, keys_of("rk"));
    ASSERT_GT(hunmin_buffered_preedit_candidate_refresh(l), 0);
    int gi = find_text(l, "가나");
    ASSERT_NE(gi, -1);
    double base_score = hunmin_buffered_preedit_candidate_score(l, gi);
    (void)hunmin_buffered_preedit_commit_word(l); /* ring holds 가 */
    hunmin_key_result out{};
    ASSERT_EQ(hunmin_buffered_preedit_toggle_language(l, &out), 1);
    ASSERT_EQ(hunmin_buffered_preedit_toggle_language(l, &out), 1);
    type(l, keys_of("rk"));
    ASSERT_GT(hunmin_buffered_preedit_candidate_refresh(l), 0);
    gi = find_text(l, "가나");
    ASSERT_NE(gi, -1);
    EXPECT_NEAR(hunmin_buffered_preedit_candidate_score(l, gi), base_score, 1e-9);
    hunmin_buffered_preedit_free(l);
    hunmin_ctx_free(ctx);
}

TEST_F(CandidateTest, PersonalProviderOverlayAndFallback) {
    /* public baseline */
    hunmin_buffered_preedit *l = make_layer("dubeolsik", 1);
    type(l, keys_of("rk"));
    ASSERT_GT(hunmin_buffered_preedit_candidate_refresh(l), 0);
    int bi = find_text(l, "가나");
    ASSERT_NE(bi, -1);
    double public_score = hunmin_buffered_preedit_candidate_score(l, bi);
    double public_freq = hunmin_buffered_preedit_candidate_feature(l, bi, "frequency");
    EXPECT_EQ(hunmin_buffered_preedit_candidate_feature(l, bi, "recent"), 0.0);
    hunmin_buffered_preedit_free(l);

    ProviderData pd;
    hunmin_candidate_personal_state st{};
    st.user = &pd;
    st.schema_version = HUNMIN_CANDIDATE_PERSONAL_SCHEMA;
    st.word_metrics = prov_metrics;
    st.recent_word_ids = prov_recent_ids;
    st.key_recency = prov_recency;
    st.calibration = prov_calib;

    l = make_layer("dubeolsik", 1);
    hunmin_buffered_preedit_candidate_set_personal_state(l, &st);
    EXPECT_EQ(std::string(hunmin_buffered_preedit_candidate_model_version(l)), "fixture/1/fe25-personal/1");
    ASSERT_EQ(hunmin_buffered_preedit_candidate_prepare(l), 1);
    type(l, keys_of("rk"));
    ASSERT_GT(hunmin_buffered_preedit_candidate_refresh(l), 0);
    EXPECT_GT(pd.recent_called, 0);
    bi = find_text(l, "가나");
    ASSERT_NE(bi, -1);
    EXPECT_EQ(hunmin_buffered_preedit_candidate_feature(l, bi, "recent"), 1.0);
    double pfreq = hunmin_buffered_preedit_candidate_feature(l, bi, "frequency");
    EXPECT_GT(pfreq, public_freq);
    double ctx = hunmin_buffered_preedit_candidate_feature(l, bi, "context");
    /* provider completion weights: context=1, recent=1; calibration scale 2 */
    EXPECT_NEAR(hunmin_buffered_preedit_candidate_score(l, bi), 2.0 * (ctx + 1.0), 1e-9);
    double margin = hunmin_buffered_preedit_candidate_margin(l);
    double top = hunmin_buffered_preedit_candidate_score(l, 0);
    double second = hunmin_buffered_preedit_candidate_score(l, 1);
    EXPECT_NEAR(margin, top - second + 0.5, 1e-9);
    EXPECT_GT(public_score, -100.0);
    hunmin_buffered_preedit_free(l);

    /* provider failure -> public-only behaviour for that refresh */
    pd.fail_metrics = 1;
    l = make_layer("dubeolsik", 1);
    hunmin_buffered_preedit_candidate_set_personal_state(l, &st);
    type(l, keys_of("rk"));
    ASSERT_GT(hunmin_buffered_preedit_candidate_refresh(l), 0);
    bi = find_text(l, "가나");
    ASSERT_NE(bi, -1);
    EXPECT_EQ(hunmin_buffered_preedit_candidate_feature(l, bi, "recent"), 0.0);
    EXPECT_NEAR(hunmin_buffered_preedit_candidate_feature(l, bi, "frequency"), public_freq, 1e-12);
    EXPECT_NEAR(hunmin_buffered_preedit_candidate_score(l, bi), public_score, 1e-12);
    hunmin_buffered_preedit_free(l);

    /* schema mismatch ignores the provider */
    pd.fail_metrics = 0;
    hunmin_candidate_personal_state bad = st;
    bad.schema_version = "fe25-personal/999";
    l = make_layer("dubeolsik", 1);
    hunmin_buffered_preedit_candidate_set_personal_state(l, &bad);
    EXPECT_EQ(std::string(hunmin_buffered_preedit_candidate_model_version(l)), "fixture/1/fe25-personal/999");
    type(l, keys_of("rk"));
    ASSERT_GT(hunmin_buffered_preedit_candidate_refresh(l), 0);
    bi = find_text(l, "가나");
    ASSERT_NE(bi, -1);
    EXPECT_EQ(hunmin_buffered_preedit_candidate_feature(l, bi, "recent"), 0.0);
    EXPECT_NEAR(hunmin_buffered_preedit_candidate_feature(l, bi, "frequency"), public_freq, 1e-12);
    EXPECT_NEAR(hunmin_buffered_preedit_candidate_score(l, bi), public_score, 1e-12);
    hunmin_buffered_preedit_free(l);

    /* rare-key recency multiplier scales the rare correction edit_cost */
    l = make_layer("dubeolsik", 1);
    type(l, keys_of("tkkk"));
    ASSERT_GT(hunmin_buffered_preedit_candidate_refresh(l), 0);
    int si = find_text(l, "사자");
    ASSERT_NE(si, -1);
    EXPECT_DOUBLE_EQ(hunmin_buffered_preedit_candidate_feature(l, si, "edit_cost"), 1.0);
    hunmin_buffered_preedit_free(l);
    pd = ProviderData{};
    l = make_layer("dubeolsik", 1);
    hunmin_buffered_preedit_candidate_set_personal_state(l, &st);
    type(l, keys_of("tkkk"));
    ASSERT_GT(hunmin_buffered_preedit_candidate_refresh(l), 0);
    si = find_text(l, "사자");
    ASSERT_NE(si, -1);
    EXPECT_DOUBLE_EQ(hunmin_buffered_preedit_candidate_feature(l, si, "edit_cost"), 2.0);
    EXPECT_EQ(std::string(pd.layout_seen), "dubeolsik")
        << "key_recency receives the layout id, not the surface string";
    EXPECT_EQ(std::string(pd.surface_seen), "onscreen");
    hunmin_buffered_preedit_free(l);

    /* recent_word_ids / calibration / key_recency failures all fall back to
     * public-only for that refresh */
    for (int which = 0; which < 3; which++) {
        ProviderData pd2;
        if (which == 0) pd2.fail_recent = 1;
        if (which == 1) pd2.fail_calib = 1;
        if (which == 2) pd2.fail_recency = 1;
        l = make_layer("dubeolsik", 1);
        hunmin_buffered_preedit_candidate_set_personal_state(l, &st);
        pd = pd2;
        /* st.user points to pd (old variable) above; point a fresh struct */
        hunmin_candidate_personal_state st2 = st;
        st2.user = &pd2;
        hunmin_buffered_preedit_candidate_set_personal_state(l, &st2);
        type(l, keys_of(which == 2 ? "tkkk" : "rk"));
        ASSERT_GT(hunmin_buffered_preedit_candidate_refresh(l), 0);
        if (which == 0) {
            bi = find_text(l, "가나");
            ASSERT_NE(bi, -1);
            EXPECT_EQ(hunmin_buffered_preedit_candidate_feature(l, bi, "recent"), 0.0);
            EXPECT_NEAR(hunmin_buffered_preedit_candidate_feature(l, bi, "frequency"), public_freq, 1e-12);
        } else if (which == 1) {
            bi = find_text(l, "가나");
            ASSERT_NE(bi, -1);
            EXPECT_NEAR(hunmin_buffered_preedit_candidate_score(l, bi),
                        hunmin_buffered_preedit_candidate_feature(l, bi, "context"), 1e-9);
        } else {
            si = find_text(l, "사자");
            ASSERT_NE(si, -1);
            EXPECT_DOUBLE_EQ(hunmin_buffered_preedit_candidate_feature(l, si, "edit_cost"), 1.0);
        }
        hunmin_buffered_preedit_free(l);
    }

    /* detach returns to none */
    l = make_layer("dubeolsik", 1);
    hunmin_buffered_preedit_candidate_set_personal_state(l, &st);
    hunmin_buffered_preedit_candidate_set_personal_state(l, nullptr);
    EXPECT_EQ(std::string(hunmin_buffered_preedit_candidate_model_version(l)), "fixture/1/none");
    hunmin_buffered_preedit_free(l);
}

TEST_F(CandidateTest, MarginSuppression) {
    hunmin_buffered_preedit *l = make_layer("dubeolsik", 1);
    type(l, keys_of("rk"));
    ASSERT_GT(hunmin_buffered_preedit_candidate_refresh(l), 0);
    double m = hunmin_buffered_preedit_candidate_margin(l);
    ASSERT_TRUE(std::isfinite(m));
    /* raising threshold above current margin suppresses the list */
    int thr = (int)std::ceil(std::fabs(m) * 1000.0) + 100;
    ASSERT_TRUE(hunmin_buffered_preedit_set_option(l, "candidate_min_margin_milli", thr));
    EXPECT_EQ(hunmin_buffered_preedit_candidate_refresh(l), 0);
    EXPECT_EQ(hunmin_buffered_preedit_candidate_count(l), 0);
    EXPECT_TRUE(std::isnan(hunmin_buffered_preedit_candidate_margin(l)));
    hunmin_buffered_preedit_free(l);
    /* threshold 0 is the default: no policy suppression */
    l = make_layer("dubeolsik", 1);
    type(l, keys_of("rk"));
    ASSERT_GT(hunmin_buffered_preedit_candidate_refresh(l), 0);
    hunmin_buffered_preedit_free(l);
}


/* ---------------------------------------------------------------- #467 core */
static std::string hex_decode_str(const std::string &hex) {
    std::string out;
    for (size_t i = 0; i + 1 < hex.size(); i += 2) {
        auto v = [](char c) -> int {
            if (c >= '0' && c <= '9') return c - '0';
            if (c >= 'a' && c <= 'f') return c - 'a' + 10;
            return c - 'A' + 10;
        };
        out.push_back((char)((v(hex[i]) << 4) | v(hex[i + 1])));
    }
    return out;
}

static std::string json_str_field(const std::string &block, const char *name) {
    std::string key = std::string("\"") + name + "\": \"";
    size_t p = block.find(key);
    if (p == std::string::npos) return "";
    p += key.size();
    size_t e = block.find('"', p);
    return e == std::string::npos ? "" : block.substr(p, e - p);
}

TEST_F(CandidateTest, TypedWordAndKeyCountAcrossModes) {
    /* word mode: prefix + held word + in-flight preedit */
    hunmin_buffered_preedit *l = make_layer("dubeolsik", 1, HUNMIN_COMMIT_AT_BOUNDARY);
    type(l, keys_of("rksk"));
    EXPECT_EQ(pre(hunmin_buffered_preedit_candidate_typed_word(l)), "가나");
    EXPECT_EQ(hunmin_buffered_preedit_candidate_typed_key_count(l), 4);
    EXPECT_GT(hunmin_buffered_preedit_candidate_refresh(l), 0);
    hunmin_buffered_preedit_free(l);

    /* syllable mode: delivered prefix + in-flight preedit; display only holds
     * the in-flight syllable */
    l = make_layer("dubeolsik", 1, HUNMIN_COMMIT_PER_SYLLABLE);
    std::string committed;
    type(l, keys_of("rksk"), &committed);
    EXPECT_EQ(pre(committed.c_str()), "가");
    EXPECT_EQ(pre(hunmin_buffered_preedit_candidate_typed_word(l)), "가나");
    EXPECT_NE(pre(hunmin_buffered_preedit_display(l)), "가나");
    EXPECT_EQ(hunmin_buffered_preedit_candidate_typed_key_count(l), 4);
    EXPECT_GT(hunmin_buffered_preedit_candidate_refresh(l), 0);
    hunmin_buffered_preedit_free(l);

    /* TSF interim take_word keeps the whole word across prefix+held text */
    l = make_layer("dubeolsik", 1, HUNMIN_COMMIT_AT_BOUNDARY);
    type(l, keys_of("rksk"));
    (void)hunmin_buffered_preedit_take_word(l);
    EXPECT_EQ(pre(hunmin_buffered_preedit_candidate_typed_word(l)), "가나");
    EXPECT_EQ(hunmin_buffered_preedit_candidate_typed_key_count(l), 4);
    hunmin_buffered_preedit_free(l);

    /* word_cap half flush keeps the flushed half in the whole typed word */
    l = make_layer("dubeolsik", 1, HUNMIN_COMMIT_AT_BOUNDARY);
    ASSERT_TRUE(hunmin_buffered_preedit_set_option(l, "word_cap", 10));
    committed.clear();
    type(l, keys_of("rksk"), &committed);
    EXPECT_EQ(pre(committed.c_str()), "가");
    EXPECT_EQ(pre(hunmin_buffered_preedit_candidate_typed_word(l)), "가나");
    EXPECT_EQ(hunmin_buffered_preedit_candidate_typed_key_count(l), 4);
    hunmin_buffered_preedit_free(l);

    /* typed_word_copy contract and independence from the layer */
    EXPECT_STREQ(hunmin_buffered_preedit_candidate_typed_word(nullptr), "");
    EXPECT_EQ(hunmin_buffered_preedit_candidate_typed_key_count(nullptr), 0);
    EXPECT_EQ(hunmin_buffered_preedit_candidate_typed_word_copy(nullptr, nullptr, 0), 1);
    char emptybuf[2] = {'x', 'y'};
    EXPECT_EQ(hunmin_buffered_preedit_candidate_typed_word_copy(nullptr, emptybuf, 1), 0);
    EXPECT_EQ(emptybuf[0], '\0');
    l = make_layer("dubeolsik", 1);
    type(l, keys_of("rksk"));
    const std::string whole = hunmin_buffered_preedit_candidate_typed_word(l);
    int need = hunmin_buffered_preedit_candidate_typed_word_copy(l, nullptr, 0);
    EXPECT_EQ(need, (int)whole.size() + 1);
    char small[4] = {'q', 'q', 'q', 'q'};
    EXPECT_EQ(hunmin_buffered_preedit_candidate_typed_word_copy(l, small, sizeof small), -1);
    EXPECT_EQ(small[0], 'q') << "small cap writes nothing";
    std::string copy(need, '\0');
    EXPECT_EQ(hunmin_buffered_preedit_candidate_typed_word_copy(l, &copy[0], copy.size()),
              (int)whole.size());
    copy.resize(whole.size());
    EXPECT_EQ(copy, whole);
    /* mutate/clear the layer: caller-owned copy remains valid */
    hunmin_buffered_preedit_reset(l);
    EXPECT_EQ(copy, whole);
    EXPECT_STREQ(hunmin_buffered_preedit_candidate_typed_word(l), "");
    EXPECT_EQ(hunmin_buffered_preedit_candidate_typed_key_count(l), 0);
    EXPECT_EQ(hunmin_buffered_preedit_candidate_typed_word_copy(l, small, sizeof small), 0);
    EXPECT_EQ(hunmin_buffered_preedit_candidate_typed_word_copy(l, nullptr, 0), 1);
    /* every clear path: boundary/commit/choose/external/toggle/layout */
    const char *clear_keys[] = {"commit_word", "choose", "external", "toggle", "reset"};
    for (const char *which : clear_keys) {
        l = make_layer("dubeolsik", 1);
        type(l, keys_of("rk"));
        char buf[32];
        ASSERT_GT(hunmin_buffered_preedit_candidate_typed_word_copy(l, buf, sizeof buf), 0);
        if (!strcmp(which, "commit_word")) (void)hunmin_buffered_preedit_commit_word(l);
        else if (!strcmp(which, "choose")) {
            ASSERT_GT(hunmin_buffered_preedit_candidate_refresh(l), 0);
            hunmin_key_result out{};
            ASSERT_EQ(hunmin_buffered_preedit_candidate_choose(l, 0, &out), 1);
        } else if (!strcmp(which, "external")) (void)hunmin_buffered_preedit_external_text(l, "x");
        else if (!strcmp(which, "toggle")) {
            hunmin_key_result out{};
            (void)hunmin_buffered_preedit_toggle_language(l, &out);
        } else hunmin_buffered_preedit_reset(l);
        EXPECT_STREQ(hunmin_buffered_preedit_candidate_typed_word(l), "") << which;
        EXPECT_EQ(hunmin_buffered_preedit_candidate_typed_word_copy(l, nullptr, 0), 1) << which;
        EXPECT_EQ(hunmin_buffered_preedit_candidate_typed_word_copy(l, buf, sizeof buf), 0) << which;
        EXPECT_EQ(buf[0], '\0') << which;
        EXPECT_EQ(hunmin_buffered_preedit_candidate_typed_key_count(l), 0) << which;
        hunmin_buffered_preedit_free(l);
    }
}

TEST_F(CandidateTest, LatinModeTypedWordButNoCandidateKeyLog) {
    /* two-language layer switched to Latin */
    hunmin_buffered_preedit *l = hunmin_buffered_preedit_new(
        ctx_, "dubeolsik", "us-qwerty", HUNMIN_COMMIT_AT_BOUNDARY);
    ASSERT_NE(l, nullptr);
    ASSERT_TRUE(hunmin_buffered_preedit_set_option(l, "candidate_surface", 1));
    hunmin_key_result out{};
    ASSERT_EQ(hunmin_buffered_preedit_toggle_language(l, &out), 1);
    type(l, keys_of("abc"));
    std::string tw = hunmin_buffered_preedit_candidate_typed_word(l);
    EXPECT_EQ(tw, "abc");
    EXPECT_EQ(hunmin_buffered_preedit_candidate_typed_key_count(l), 0);
    EXPECT_EQ(hunmin_buffered_preedit_candidate_refresh(l), 0);
    hunmin_buffered_preedit_free(l);
    /* one-language Latin layer */
    l = hunmin_buffered_preedit_new(ctx_, "us-qwerty", nullptr, HUNMIN_COMMIT_AT_BOUNDARY);
    ASSERT_NE(l, nullptr);
    type(l, keys_of("abc"));
    EXPECT_EQ(std::string(hunmin_buffered_preedit_candidate_typed_word(l)), "abc");
    EXPECT_EQ(hunmin_buffered_preedit_candidate_typed_key_count(l), 0);
    EXPECT_EQ(hunmin_buffered_preedit_candidate_refresh(l), 0);
    hunmin_buffered_preedit_free(l);
}

TEST_F(CandidateTest, MarginMaxAndDisplayOptions) {
    /* multi-candidate margin is finite and unchanged by candidate_max truncation */
    hunmin_buffered_preedit *l = make_layer("dubeolsik", 1);
    type(l, keys_of("rk"));
    ASSERT_GT(hunmin_buffered_preedit_candidate_refresh(l), 0);
    int n5 = hunmin_buffered_preedit_candidate_count(l);
    double m5 = hunmin_buffered_preedit_candidate_margin(l);
    ASSERT_TRUE(std::isfinite(m5));
    ASSERT_TRUE(hunmin_buffered_preedit_set_option(l, "candidate_max", 1));
    ASSERT_GT(hunmin_buffered_preedit_candidate_refresh(l), 0);
    EXPECT_EQ(hunmin_buffered_preedit_candidate_count(l), 1);
    double m1 = hunmin_buffered_preedit_candidate_margin(l);
    EXPECT_TRUE(std::isfinite(m1));
    EXPECT_NEAR(m1, m5, 1e-12);
    (void)n5;
    /* margin suppression uses pre-truncation ln >= 2 even with max 1 */
    int thr = (int)std::ceil(std::fabs(m5) * 1000.0) + 100;
    ASSERT_TRUE(hunmin_buffered_preedit_set_option(l, "candidate_min_margin_milli", thr));
    EXPECT_EQ(hunmin_buffered_preedit_candidate_refresh(l), 0);
    EXPECT_TRUE(std::isnan(hunmin_buffered_preedit_candidate_margin(l)));
    hunmin_buffered_preedit_free(l);

    /* one live candidate -> +INFINITY margin, never suppressed by threshold */
    l = make_layer("dubeolsik", 1);
    ASSERT_TRUE(hunmin_buffered_preedit_set_option(l, "candidate_edit_radius", 0));
    type(l, keys_of("rksk"));
    int n = hunmin_buffered_preedit_candidate_refresh(l);
    ASSERT_EQ(n, 1);
    double inf = hunmin_buffered_preedit_candidate_margin(l);
    EXPECT_TRUE(std::isinf(inf) && inf > 0);
    ASSERT_TRUE(hunmin_buffered_preedit_set_option(l, "candidate_min_margin_milli", 1000000));
    EXPECT_EQ(hunmin_buffered_preedit_candidate_refresh(l), 1);
    EXPECT_TRUE(std::isinf(hunmin_buffered_preedit_candidate_margin(l)));
    /* empty margin NAN */
    hunmin_buffered_preedit_reset(l);
    EXPECT_TRUE(std::isnan(hunmin_buffered_preedit_candidate_margin(l)));
    hunmin_buffered_preedit_free(l);

    /* display options: defaults, validation, no invalidation */
    l = make_layer("dubeolsik", 1);
    int v = -1;
    ASSERT_TRUE(hunmin_buffered_preedit_get_option(l, "candidate_shown_max", &v));
    EXPECT_EQ(v, 2) << "#308 trial provisional default, not a ruling";
    ASSERT_TRUE(hunmin_buffered_preedit_get_option(l, "candidate_show_exact", &v));
    EXPECT_EQ(v, 0);
    EXPECT_FALSE(hunmin_buffered_preedit_set_option(l, "candidate_shown_max", 0));
    EXPECT_FALSE(hunmin_buffered_preedit_set_option(l, "candidate_shown_max", 9));
    EXPECT_FALSE(hunmin_buffered_preedit_set_option(l, "candidate_shown_max", -1));
    EXPECT_FALSE(hunmin_buffered_preedit_set_option(l, "candidate_show_exact", 2));
    EXPECT_FALSE(hunmin_buffered_preedit_set_option(l, "candidate_show_exact", -1));
    type(l, keys_of("rk"));
    ASSERT_GT(hunmin_buffered_preedit_candidate_refresh(l), 0);
    int before_n = hunmin_buffered_preedit_candidate_count(l);
    double before_m = hunmin_buffered_preedit_candidate_margin(l);
    ASSERT_TRUE(hunmin_buffered_preedit_set_option(l, "candidate_shown_max", 8));
    ASSERT_TRUE(hunmin_buffered_preedit_set_option(l, "candidate_show_exact", 1));
    EXPECT_EQ(hunmin_buffered_preedit_candidate_count(l), before_n)
        << "display options must not invalidate the engine list";
    EXPECT_DOUBLE_EQ(hunmin_buffered_preedit_candidate_margin(l), before_m);
    hunmin_key_result out{};
    ASSERT_EQ(hunmin_buffered_preedit_candidate_choose(l, 0, &out), 1);
    hunmin_buffered_preedit_free(l);

    /* shown-list mapping: exact hidden vs shown, shown_max 1..8, all-filtered */
    l = make_layer("dubeolsik", 1);
    type(l, keys_of("rksk"));
    ASSERT_GT(hunmin_buffered_preedit_candidate_refresh(l), 0);
    int engine_n = hunmin_buffered_preedit_candidate_count(l);
    auto shown = [&](int shown_max, int show_exact) {
        std::vector<int> out;
        for (int i = 0; i < engine_n && (int)out.size() < shown_max; i++) {
            if (!show_exact &&
                (hunmin_buffered_preedit_candidate_guard(l, i) &
                 HUNMIN_CANDIDATE_GUARD_DIST0_FIRST_ENTRY))
                continue;
            out.push_back(i);
        }
        return out;
    };
    EXPECT_EQ(shown(1, 0).size(), engine_n > 1 ? 1u : 0u);
    EXPECT_EQ(shown(8, 0).size(), (size_t)(engine_n - 1));
    EXPECT_EQ(shown(8, 1).size(), (size_t)engine_n);
    for (int sm = 1; sm <= 8; sm++) {
        size_t sz = shown(sm, 0).size();
        EXPECT_LE(sz, (size_t)sm);
    }
    EXPECT_EQ(hunmin_buffered_preedit_candidate_count(l), engine_n)
        << "shown options leave engine count unchanged";
    hunmin_buffered_preedit_free(l);
    /* all-filtered empty presentation: single guarded exact entry hidden */
    l = make_layer("dubeolsik", 1);
    ASSERT_TRUE(hunmin_buffered_preedit_set_option(l, "candidate_edit_radius", 0));
    type(l, keys_of("rksk"));
    ASSERT_EQ(hunmin_buffered_preedit_candidate_refresh(l), 1);
    EXPECT_NE(hunmin_buffered_preedit_candidate_guard(l, 0) &
                  HUNMIN_CANDIDATE_GUARD_DIST0_FIRST_ENTRY, 0u);
    int visible = 0;
    if (hunmin_buffered_preedit_candidate_guard(l, 0) &
        HUNMIN_CANDIDATE_GUARD_DIST0_FIRST_ENTRY)
        visible = 0; /* show_exact=0 skips it */
    EXPECT_EQ(visible, 0);
    hunmin_buffered_preedit_free(l);
}

TEST_F(CandidateTest, BackspaceDeleteAllClearsWholeLayerStateBothModes) {
    /* word mode: partial delete restores the pre-key state; delete-all clears all */
    hunmin_buffered_preedit *l = make_layer("dubeolsik", 1, HUNMIN_COMMIT_AT_BOUNDARY);
    type(l, keys_of("rk"));
    ASSERT_GT(hunmin_buffered_preedit_candidate_refresh(l), 0);
    hunmin_buffered_preedit_process_key(l, 0x08, 0, nullptr);
    /* partial delete restores the pre-key state (r: ㄱ) with its candidate
     * key log, not an unreliable abstention. */
    EXPECT_STREQ(hunmin_buffered_preedit_candidate_typed_word(l), "\u3131");
    EXPECT_EQ(hunmin_buffered_preedit_candidate_typed_key_count(l), 1);
    EXPECT_GT(hunmin_buffered_preedit_candidate_refresh(l), 0);
    hunmin_buffered_preedit_process_key(l, 0x08, 0, nullptr);
    EXPECT_STREQ(hunmin_buffered_preedit_candidate_typed_word(l), "");
    EXPECT_EQ(hunmin_buffered_preedit_candidate_typed_key_count(l), 0);
    EXPECT_EQ(hunmin_buffered_preedit_candidate_refresh(l), 0);
    /* new word after delete-all works: typo suggestion + valid FE25 ew/status */
    type(l, keys_of("ksk"));
    ASSERT_GT(hunmin_buffered_preedit_candidate_refresh(l), 0);
    int idx = find_text(l, "가나");
    ASSERT_NE(idx, -1);
    EXPECT_EQ(std::string(hunmin_buffered_preedit_candidate_cause(l, idx)), "omission");
    int ew = hunmin_buffered_preedit_candidate_typed_key_count(l);
    EXPECT_EQ(ew, 3);
    {
        hunmin_suggestion_input in{};
        in.seq = 1;
        in.s = "2026-12-20T12:00:00Z";
        in.wt = 1797768000000ull;
        in.t = 100;
        in.lat = 800;
        in.mv = "fixture/1";
        in.sf = "onscreen";
        in.fe = "android";
        in.lay = "dubeolsik";
        in.mode = "hangul";
        in.ok = "typo";
        in.cause = "omission";
        in.eu = "key";
        int fe = hunmin_buffered_preedit_candidate_first_error(l, idx);
        EXPECT_EQ(fe, 0);
        in.ei = (uint16_t)fe;
        in.ep = "start";
        in.ew = (uint16_t)ew;
        in.ed = 1;
        in.mr = 0xFFFFFFFFu;
        in.kr = 0xFFFFFFFFu;
        in.rk = 0;
        in.on = 1;
        in.sid = 1;
        in.shown = 1;
        in.suggested_word = hunmin_buffered_preedit_candidate_text(l, idx);
        in.typed_word = hunmin_buffered_preedit_candidate_typed_word(l);
        in.oc = "kept";
        in.has_sd = 1;
        in.sd = 20;
        in.has_dt = 1;
        in.dt = 100;
        uint8_t key[32];
        for (int i = 0; i < 32; i++) key[i] = (uint8_t)i;
        hunmin_suggestion_record rec;
        ASSERT_EQ(hunmin_suggestion_make_record(key, &in, &rec), 0);
        EXPECT_EQ(rec.ew, 3);
        EXPECT_STREQ(rec.ok, "typo");
        EXPECT_STREQ(rec.oc, "kept");
    }
    hunmin_buffered_preedit_free(l);
    /* MODES readings no longer poisoned after delete-all (two-language layer) */
    l = hunmin_buffered_preedit_new(ctx_, "dubeolsik", "us-qwerty",
                                    HUNMIN_COMMIT_AT_BOUNDARY);
    ASSERT_NE(l, nullptr);
    ASSERT_TRUE(hunmin_buffered_preedit_set_option(l, "candidate_surface", 1));
    type(l, keys_of("rk"));
    hunmin_buffered_preedit_process_key(l, 0x08, 0, nullptr);
    hunmin_buffered_preedit_process_key(l, 0x08, 0, nullptr);
    type(l, keys_of("rksk"));
    (void)hunmin_buffered_preedit_commit_word(l);
    EXPECT_NE(std::string(hunmin_buffered_preedit_latin_text(l)), "")
        << "keys_unreliable must be cleared by delete-all";
    hunmin_buffered_preedit_free(l);

    /* empty-prefix syllable mode: Backspace deletes the in-flight syllable */
    l = make_layer("dubeolsik", 1, HUNMIN_COMMIT_PER_SYLLABLE);
    type(l, keys_of("r"));
    ASSERT_GT(hunmin_buffered_preedit_candidate_refresh(l), 0);
    hunmin_buffered_preedit_process_key(l, 0x08, 0, nullptr);
    EXPECT_STREQ(hunmin_buffered_preedit_candidate_typed_word(l), "");
    EXPECT_EQ(hunmin_buffered_preedit_candidate_typed_key_count(l), 0);
    type(l, keys_of("rkrk")); /* 가 + 가: substitution typo suggestion 가다 */
    ASSERT_GT(hunmin_buffered_preedit_candidate_refresh(l), 0);
    idx = find_text(l, "가다");
    ASSERT_NE(idx, -1);
    EXPECT_EQ(std::string(hunmin_buffered_preedit_candidate_kind(l, idx)), "correction");
    EXPECT_NE(std::string(hunmin_buffered_preedit_candidate_cause(l, idx)), "none");
    EXPECT_EQ(hunmin_buffered_preedit_candidate_typed_key_count(l), 4);
    hunmin_buffered_preedit_free(l);
}

TEST_F(CandidateTest, BackspaceRestoredCandidatesFollowContextClearAndSuspend) {
    /* Context clear mid-word is not a history checkpoint: BackSpace restores
     * composition/keys and candidates recompute under the cleared ring. */
    hunmin_buffered_preedit *l = make_layer("dubeolsik", 1);
    type(l, keys_of("rk"));
    (void)hunmin_buffered_preedit_commit_word(l); /* context ring: 가 */
    type(l, keys_of("rksk"));
    ASSERT_GT(hunmin_buffered_preedit_candidate_refresh(l), 0);
    hunmin_buffered_preedit_candidate_context_clear(l);
    EXPECT_EQ(hunmin_buffered_preedit_candidate_count(l), 0);
    hunmin_buffered_preedit_process_key(l, 0x08, 0, nullptr);
    ASSERT_GT(hunmin_buffered_preedit_candidate_refresh(l), 0);
    EXPECT_EQ(std::string(hunmin_buffered_preedit_candidate_typed_word(l)),
              std::string("\u1100\u1161\u11ab"));
    hunmin_buffered_preedit *fresh = make_layer("dubeolsik", 1);
    type(fresh, keys_of("rks"));
    ASSERT_GT(hunmin_buffered_preedit_candidate_refresh(fresh), 0);
    EXPECT_EQ(texts(l), texts(fresh));
    hunmin_buffered_preedit_free(l);
    hunmin_buffered_preedit_free(fresh);

    /* Suspend is a candidate-session gate, not a snapshot-stack clear: a
     * BackSpace routed to the layer restores composition/keys, refresh stays
     * closed while suspended, and resume recomputes the restored list. */
    l = make_layer("dubeolsik", 1);
    type(l, keys_of("rksk"));
    ASSERT_GT(hunmin_buffered_preedit_candidate_refresh(l), 0);
    hunmin_buffered_preedit_candidate_suspend(l, 1);
    EXPECT_EQ(hunmin_buffered_preedit_candidate_count(l), 0);
    hunmin_buffered_preedit_process_key(l, 0x08, 0, nullptr);
    EXPECT_EQ(hunmin_buffered_preedit_candidate_refresh(l), 0);
    EXPECT_EQ(std::string(hunmin_buffered_preedit_candidate_typed_word(l)),
              std::string("\u1100\u1161\u11ab"));
    EXPECT_EQ(hunmin_buffered_preedit_candidate_typed_key_count(l), 3);
    hunmin_buffered_preedit_candidate_suspend(l, 0);
    ASSERT_GT(hunmin_buffered_preedit_candidate_refresh(l), 0);
    fresh = make_layer("dubeolsik", 1);
    type(fresh, keys_of("rks"));
    ASSERT_GT(hunmin_buffered_preedit_candidate_refresh(fresh), 0);
    EXPECT_EQ(texts(l), texts(fresh));
    hunmin_buffered_preedit_free(l);
    hunmin_buffered_preedit_free(fresh);
}

TEST_F(CandidateTest, DeliveryCheckpointsKeepPrefixAndTakeWordNoOps) {
    /* Empty take_word: true no-op, keeping cached list/generation and stack. */
    hunmin_buffered_preedit *l = make_layer("dubeolsik", 1);
    type(l, keys_of("rks")); /* word empty; preedit 간 */
    ASSERT_GT(hunmin_buffered_preedit_candidate_refresh(l), 0);
    const int n0 = hunmin_buffered_preedit_candidate_count(l);
    const std::vector<std::string> list0 = texts(l);
    ASSERT_STREQ(hunmin_buffered_preedit_take_word(l), "");
    EXPECT_EQ(hunmin_buffered_preedit_candidate_count(l), n0)
        << "empty take_word must not invalidate the cached list";
    EXPECT_EQ(texts(l), list0);
    EXPECT_EQ(hunmin_buffered_preedit_candidate_typed_key_count(l), 3);
    hunmin_buffered_preedit_free(l);

    /* Non-empty take_word delivers the finished word 가, leaves in-flight 나;
     * pop removes new composition only, preserving delivered prefix/key log. */
    l = make_layer("dubeolsik", 1);
    type(l, keys_of("rksk"));
    ASSERT_EQ(pre(hunmin_buffered_preedit_take_word(l)), "가");
    EXPECT_EQ(pre(hunmin_buffered_preedit_candidate_typed_word(l)), "가나");
    EXPECT_EQ(hunmin_buffered_preedit_candidate_typed_key_count(l), 4);
    ASSERT_GT(hunmin_buffered_preedit_candidate_refresh(l), 0);
    ASSERT_EQ(hunmin_buffered_preedit_process_key(l, 0x08, 0, nullptr), 1);
    EXPECT_STREQ(hunmin_buffered_preedit_display(l), "");
    EXPECT_EQ(pre(hunmin_buffered_preedit_candidate_typed_word(l)), "가");
    EXPECT_EQ(hunmin_buffered_preedit_candidate_typed_key_count(l), 4)
        << "no keys_bad/keys_unreliable after a successful pop";
    EXPECT_EQ(hunmin_buffered_preedit_candidate_refresh(l), 0);
    /* Only the delivered prefix remains: next BackSpace passes and the prefix
     * is not wiped by a boundary. */
    EXPECT_EQ(hunmin_buffered_preedit_process_key(l, 0x08, 0, nullptr), 0);
    EXPECT_EQ(pre(hunmin_buffered_preedit_candidate_typed_word(l)), "가");
    EXPECT_STREQ(hunmin_buffered_preedit_commit_word(l), "");
    hunmin_buffered_preedit_free(l);

    /* word_cap half flush checkpoint: delivered half never reassembled/judged
     * by a later boundary; new in-flight pops over the fixed prefix. */
    l = make_layer("dubeolsik", 1);
    ASSERT_TRUE(hunmin_buffered_preedit_set_option(l, "word_cap", 10));
    std::string committed;
    type(l, keys_of("rksk"), &committed);
    EXPECT_EQ(pre(committed.c_str()), "가");
    EXPECT_EQ(pre(hunmin_buffered_preedit_candidate_typed_word(l)), "가나");
    EXPECT_EQ(hunmin_buffered_preedit_candidate_typed_key_count(l), 4);
    ASSERT_EQ(hunmin_buffered_preedit_process_key(l, 0x08, 0, nullptr), 1);
    EXPECT_STREQ(hunmin_buffered_preedit_display(l), "");
    EXPECT_EQ(pre(hunmin_buffered_preedit_candidate_typed_word(l)), "가");
    EXPECT_EQ(hunmin_buffered_preedit_candidate_typed_key_count(l), 4);
    EXPECT_EQ(hunmin_buffered_preedit_candidate_refresh(l), 0);
    EXPECT_EQ(hunmin_buffered_preedit_process_key(l, 0x08, 0, nullptr), 0);
    EXPECT_STREQ(hunmin_buffered_preedit_commit_word(l), "")
        << "flushed half must not be delivered/judged again";
    hunmin_buffered_preedit_free(l);
}

TEST_F(StagedCandidateTest, OmittedFinalKeyFirstErrorEqualsEw) {
    /* Tiny prefix bounds let the end-insertion correction surface instead of
     * being absorbed as a prefix completion; live first_error == len(T). */
    replace_in_file(root_ / "candidate" / "ranking.json",
                    "\"prefix_scan_cap\": 4096", "\"prefix_scan_cap\": 1", true);
    replace_in_file(root_ / "candidate" / "ranking.json",
                    "\"prefix_top_m\": 64", "\"prefix_top_m\": 1", true);
    replace_in_file(root_ / "candidate" / "ranking.json",
                    "\"context_top_k\": 32", "\"context_top_k\": 1", true);
    replace_in_file(root_ / "candidate" / "ranking.json",
                    "\"correction_pool_cap\": 1024", "\"correction_pool_cap\": 1", true);
    reopen_ctx();
    hunmin_buffered_preedit *l = make_layer("dubeolsik", 1);
    type(l, keys_of("r"));
    ASSERT_GT(hunmin_buffered_preedit_candidate_refresh(l), 0);
    int idx = find_text(l, "가");
    ASSERT_NE(idx, -1);
    EXPECT_EQ(std::string(hunmin_buffered_preedit_candidate_kind(l, idx)), "correction");
    EXPECT_EQ(std::string(hunmin_buffered_preedit_candidate_cause(l, idx)), "omission");
    int ew = hunmin_buffered_preedit_candidate_typed_key_count(l);
    EXPECT_EQ(ew, 1);
    EXPECT_EQ(hunmin_buffered_preedit_candidate_first_error(l, idx), ew);
    hunmin_buffered_preedit_free(l);
}

TEST_F(CandidateTest, FinalWordCaptureSettlesSameDismissedChangedRetyped) {
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    auto root = std::filesystem::temp_directory_path() /
        ("hunmin-capture-test-" + std::to_string(stamp));
    std::error_code ec;
    std::filesystem::remove_all(root, ec);
    std::filesystem::create_directories(root, ec);
    ASSERT_FALSE(ec);
    std::string dir = root.string();
    hunmin_suggestion_session *s = hunmin_suggestion_session_new(dir.c_str(), 1);
    ASSERT_NE(s, nullptr);
    uint64_t sid = 1;
    auto make_input = [&](const std::string &suggested, const std::string &typed,
                          uint64_t o) {
        hunmin_suggestion_input in{};
        in.seq = 1;
        in.s = "2026-12-20T12:00:00Z";
        in.wt = 1797768000000ull;
        in.t = 100;
        in.lat = 800;
        in.mv = "fixture/1";
        in.sf = "onscreen";
        in.fe = "android";
        in.lay = "dubeolsik";
        in.mode = "hangul";
        in.ok = "completion";
        in.cause = "none";
        in.eu = "none";
        in.ei = 255;
        in.ep = "none";
        in.mr = 0xFFFFFFFFu;
        in.kr = 0xFFFFFFFFu;
        in.rk = 0;
        in.on = 1;
        in.sid = o;
        in.shown = 1;
        in.suggested_word = suggested.c_str();
        in.typed_word = typed.c_str();
        return in;
    };
    auto read_slot = [&](uint64_t seq, hunmin_suggestion_record *rec) {
        uint8_t key[32], kid[8], slot[SUGGESTION_RING_SLOT_BYTES];
        if (suggestion_key_load(dir.c_str(), key) != 0) return false;
        suggestion_key_id(key, kid);
        suggestion_ring_file rf;
        if (suggestion_ring_file_open(dir.c_str(), 0, &rf) != 0) return false;
        int idx = (int)((seq - 1) % SUGGESTION_RING_SLOTS);
        int ok = suggestion_ring_file_read_at(
            &rf, 256ull + (uint64_t)idx * 1024ull, slot, sizeof slot) == 0;
        suggestion_ring_file_close(&rf);
        return ok && suggestion_ring_slot_decode(slot, idx, kid, rec) == 1;
    };
    auto run_path = [&](int policy, const char *keys, int word_cap) {
        hunmin_buffered_preedit *l = make_layer("dubeolsik", 1, policy);
        if (word_cap) ASSERT_TRUE(hunmin_buffered_preedit_set_option(l, "word_cap", word_cap));
        type(l, keys_of(keys));
        char snap[256];
        int sn = hunmin_buffered_preedit_candidate_typed_word_copy(l, snap, sizeof snap);
        ASSERT_GT(sn, 0);
        std::string typed_copy(snap, (size_t)sn);
        std::string display = hunmin_buffered_preedit_display(l);
        /* snapshot is the whole typed word, not the display-only held span */
        EXPECT_EQ(pre(typed_copy.c_str()), "가나");
        /* clear the layer before settling; only the caller-owned copy remains */
        hunmin_buffered_preedit_reset(l);
        hunmin_suggestion_input in = make_input(pre(typed_copy.c_str()), typed_copy, sid++);
        hunmin_suggestion_write_result wr;
        ASSERT_EQ(hunmin_suggestion_write_at(s, &in, 100000ull + sid * 1000ull,
                                        1797768000000ull, &wr), 0);
        ASSERT_EQ(wr.rc, 0);
        ASSERT_EQ(hunmin_suggestion_session_round_boundary_at(
                      s, typed_copy.c_str(), 200000ull + sid * 1000ull), 0);
        hunmin_suggestion_record rec;
        ASSERT_TRUE(read_slot(wr.seq, &rec));
        EXPECT_STREQ(rec.oc, "dismissed");
        EXPECT_FALSE(rec.has_fh);
        /* changed final word -> retyped with word-domain fh */
        in.sid = sid++;
        ASSERT_EQ(hunmin_suggestion_write_at(s, &in, 300000ull + sid * 1000ull,
                                        1797768000000ull, &wr), 0);
        std::string changed = "\xEB\x8B\xA4\xEB\xA5\xB8"; /* 다른 */
        ASSERT_EQ(hunmin_suggestion_session_round_boundary_at(
                      s, changed.c_str(), 400000ull + sid * 1000ull), 0);
        ASSERT_TRUE(read_slot(wr.seq, &rec));
        EXPECT_STREQ(rec.oc, "retyped");
        EXPECT_TRUE(rec.has_fh);
        /* the display-only held span on syllable mode is shorter and would not
         * have matched the whole typed word */
        if (policy == HUNMIN_COMMIT_PER_SYLLABLE)
            EXPECT_NE(pre(display.c_str()), "가나");
        hunmin_buffered_preedit_free(l);
    };
    run_path(HUNMIN_COMMIT_PER_SYLLABLE, "rksk", 0);
    run_path(HUNMIN_COMMIT_AT_BOUNDARY, "rksk", 0);
    run_path(HUNMIN_COMMIT_AT_BOUNDARY, "rksk", 10);
    hunmin_suggestion_session_free(s);
    std::filesystem::remove_all(root, ec);
}

TEST_F(CandidateTest, NfParityAgainstFixtureVectors) {
    std::ifstream f("tests/suggestion/vector.json", std::ios::binary);
    ASSERT_TRUE(f.good());
    std::string text((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    size_t pos = text.find("\"nf_vectors\"");
    ASSERT_NE(pos, std::string::npos);
    size_t end = text.find("]", pos);
    ASSERT_NE(end, std::string::npos);
    std::string block = text.substr(pos, end - pos);
    size_t p = 0;
    int n = 0;
    while (true) {
        size_t ih = block.find("\"input_hex\"", p);
        if (ih == std::string::npos) break;
        size_t sh = block.find("\"expected_hex\"", ih);
        if (sh == std::string::npos) break;
        size_t obj_end = block.find('}', sh);
        if (obj_end == std::string::npos) obj_end = block.size();
        std::string in_hex = json_str_field(block.substr(ih, obj_end - ih), "input_hex");
        std::string ex_hex = json_str_field(block.substr(sh, obj_end - sh), "expected_hex");
        std::string in = hex_decode_str(in_hex);
        std::string ex = hex_decode_str(ex_hex);
        ASSERT_FALSE(in.empty());
        char out[600], pre[600];
        int on = suggestion_nf(in.c_str(), out, sizeof out);
        ASSERT_GE(on, 0);
        EXPECT_EQ(std::string(out, (size_t)on), ex) << "suggestion_nf vector " << n;
        /* core hunmin_text_precompose must equal suggestion_nf on the same bytes */
        int pn = hunmin_text_precompose(in.c_str(), pre, sizeof pre);
        if (pn >= 0) {
            EXPECT_EQ(pn, on) << "precompose length vector " << n;
            EXPECT_EQ(std::string(pre, (size_t)pn), ex) << "precompose vector " << n;
        } else {
            /* malformed bytes: core precompose also copies byte-for-byte */
            FAIL() << "hunmin_text_precompose rejected a vector";
        }
        /* idempotence and NFC fixed point */
        char out2[600];
        int on2 = suggestion_nf(out, out2, sizeof out2);
        EXPECT_EQ(on2, on);
        EXPECT_EQ(std::string(out2, (size_t)on2), ex);
        p = obj_end + 1;
        n++;
    }
    EXPECT_GE(n, 7);
}

TEST_F(StagedCandidateTest, OverlargeBoundsRejectedByLoader) {
    replace_in_file(root_ / "candidate" / "ranking.json",
                    "\"candidate_max_word_keys\": 64", "\"candidate_max_word_keys\": 256", true);
    reopen_ctx();
    hunmin_buffered_preedit *l = make_layer("dubeolsik", 1);
    EXPECT_EQ(hunmin_buffered_preedit_candidate_prepare(l), 0);
    type(l, keys_of("rk"));
    EXPECT_EQ(hunmin_buffered_preedit_candidate_refresh(l), 0);
    hunmin_buffered_preedit_free(l);

    replace_in_file(root_ / "candidate" / "ranking.json",
                    "\"candidate_max_word_keys\": 256", "\"candidate_max_word_keys\": 64", true);
    reopen_ctx();
    l = make_layer("dubeolsik", 1);
    EXPECT_EQ(hunmin_buffered_preedit_candidate_prepare(l), 1);
    hunmin_buffered_preedit_free(l);
}

TEST_F(StagedCandidateTest, MaxVariantsAbortsOnlyCorrectionSearch) {
    replace_in_file(root_ / "candidate" / "ranking.json",
                    "\"candidate_max_variants\": 4096", "\"candidate_max_variants\": 1", true);
    replace_in_file(root_ / "candidate" / "ranking.json",
                    "\"context_top_k\": 32", "\"context_top_k\": 0", true);
    reopen_ctx();
    hunmin_buffered_preedit *l = make_layer("dubeolsik", 1);
    ASSERT_EQ(hunmin_buffered_preedit_candidate_prepare(l), 1);
    type(l, keys_of("ksrk"));
    EXPECT_EQ(hunmin_buffered_preedit_candidate_refresh(l), 0);
    hunmin_buffered_preedit_reset(l);
    type(l, keys_of("rk"));
    EXPECT_GT(hunmin_buffered_preedit_candidate_refresh(l), 0);
    hunmin_buffered_preedit_reset(l);
    type(l, keys_of("rksk"));
    ASSERT_GT(hunmin_buffered_preedit_candidate_refresh(l), 0);
    EXPECT_EQ(pre(hunmin_buffered_preedit_candidate_text(l, 0)), "가나");
    hunmin_buffered_preedit_free(l);
}

TEST_F(StagedCandidateTest, OtherMalformedDataFailClosed) {
    const auto rk = root_ / "candidate" / "ranking.json";
    std::ifstream in(rk, std::ios::binary);
    std::string rk_orig((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    in.close();
    replace_in_file(rk, "hunmin.candidate-ranking/2", "hunmin.candidate-ranking/999");
    reopen_ctx();
    hunmin_buffered_preedit *l = make_layer("dubeolsik", 1);
    EXPECT_EQ(hunmin_buffered_preedit_candidate_prepare(l), 0);
    hunmin_buffered_preedit_free(l);
    { std::ofstream out(rk, std::ios::binary | std::ios::trunc); out << rk_orig; }

    const auto ep = root_ / "candidate" / "error-onscreen-dubeolsik.json";
    std::ifstream ei(ep, std::ios::binary);
    std::string ep_orig((std::istreambuf_iterator<char>(ei)), std::istreambuf_iterator<char>());
    replace_in_file(ep, "\"layout\": \"dubeolsik\"", "\"layout\": \"wrong-layout\"");
    reopen_ctx();
    l = make_layer("dubeolsik", 1);
    EXPECT_EQ(hunmin_buffered_preedit_candidate_prepare(l), 0);
    hunmin_buffered_preedit_free(l);
    { std::ofstream out(ep, std::ios::binary | std::ios::trunc); out << ep_orig; }

    const auto kp = root_ / "candidate" / "keys-dubeolsik.bin";
    replace_in_file(kp, "HMKEY002", "HMKEY999");
    reopen_ctx();
    l = make_layer("dubeolsik", 1);
    EXPECT_EQ(hunmin_buffered_preedit_candidate_prepare(l), 0);
    hunmin_buffered_preedit_free(l);
}

TEST_F(StagedCandidateTest, CandidateDataStatusReportsPairAndCoreBroken) {
    EXPECT_EQ(hunmin_ctx_candidate_data_status(ctx_, "onscreen", "dubeolsik"),
              HUNMIN_CANDIDATE_DATA_READY);
    EXPECT_EQ(hunmin_ctx_candidate_data_status(ctx_, "physical", "dubeolsik"),
              HUNMIN_CANDIDATE_DATA_PAIR_MISSING);
    EXPECT_EQ(hunmin_ctx_candidate_data_status(ctx_, "onscreen", "no-such-layout"),
              HUNMIN_CANDIDATE_DATA_ERROR);
    EXPECT_EQ(hunmin_ctx_candidate_data_status(ctx_, "onscreen", "us-qwerty"),
              HUNMIN_CANDIDATE_DATA_ERROR);
    const auto kp = root_ / "candidate" / "keys-dubeolsik.bin";
    std::ifstream in(kp, std::ios::binary);
    std::string orig((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    in.close();
    replace_in_file(kp, "HMKEY002", "HMKEY999", true);
    reopen_ctx();
    EXPECT_EQ(hunmin_ctx_candidate_data_status(ctx_, "onscreen", "dubeolsik"),
              HUNMIN_CANDIDATE_DATA_PAIR_BROKEN);
    { std::ofstream out(kp, std::ios::binary | std::ios::trunc); out << orig; }
    const auto rk = root_ / "candidate" / "ranking.json";
    std::ifstream rin(rk, std::ios::binary);
    std::string rorig((std::istreambuf_iterator<char>(rin)), std::istreambuf_iterator<char>());
    rin.close();
    replace_in_file(rk, "hunmin.candidate-ranking/2", "hunmin.candidate-ranking/999");
    reopen_ctx();
    EXPECT_EQ(hunmin_ctx_candidate_data_status(ctx_, "onscreen", "dubeolsik"),
              HUNMIN_CANDIDATE_DATA_CORE_BROKEN);
    { std::ofstream out(rk, std::ios::binary | std::ios::trunc); out << rorig; }
    /* schema-valid ranking without this pair's profiles is not READY even
     * when the key index and error model files are present. */
    replace_in_file(rk, "\"layout\": \"dubeolsik\"",
                    "\"layout\": \"other-layout\"", true);
    reopen_ctx();
    EXPECT_EQ(hunmin_ctx_candidate_data_status(ctx_, "onscreen", "dubeolsik"),
              HUNMIN_CANDIDATE_DATA_PAIR_MISSING);
    { std::ofstream out(rk, std::ios::binary | std::ios::trunc); out << rorig; }
}

TEST_F(StagedCandidateTest, SyntheticLayoutIdNeedsOnlyDataFiles) {
    std::filesystem::create_directories(root_ / "layouts");
    const auto src_layout = std::filesystem::path(kRepoData) / "layouts" / "dubeolsik.json";
    std::ifstream li(src_layout, std::ios::binary);
    std::string layout((std::istreambuf_iterator<char>(li)), std::istreambuf_iterator<char>());
    size_t p = layout.find("\"id\": \"dubeolsik\"");
    ASSERT_NE(p, std::string::npos);
    layout.replace(p, std::string("\"id\": \"dubeolsik\"").size(), "\"id\": \"zz-synth1\"");
    { std::ofstream out(root_ / "layouts" / "zz-synth1.json", std::ios::binary | std::ios::trunc); out << layout; }

    const auto cand = root_ / "candidate";
    std::filesystem::rename(cand / "keys-dubeolsik.bin", cand / "keys-zz-synth1.bin");
    std::filesystem::rename(cand / "error-onscreen-dubeolsik.json", cand / "error-onscreen-zz-synth1.json");
    replace_in_file(cand / "keys-zz-synth1.bin", "dubeolsik", "zz-synth1");
    replace_in_file(cand / "error-onscreen-zz-synth1.json",
                    "\"layout\": \"dubeolsik\"", "\"layout\": \"zz-synth1\"");
    replace_in_file(cand / "ranking.json",
                    "\"layout\": \"dubeolsik\"", "\"layout\": \"zz-synth1\"", true);
    reopen_ctx();
    hunmin_buffered_preedit *l = make_layer("zz-synth1", 1);
    ASSERT_NE(l, nullptr);
    ASSERT_EQ(hunmin_buffered_preedit_candidate_prepare(l), 1);
    type(l, keys_of("rk"));
    ASSERT_GT(hunmin_buffered_preedit_candidate_refresh(l), 0);
    EXPECT_EQ(pre(hunmin_buffered_preedit_candidate_text(l, 0)), "가");
    hunmin_buffered_preedit_free(l);
}

TEST_F(StagedCandidateTest, ContextPrepareLoadsAllTablesBeforeRefresh) {
    ASSERT_EQ(hunmin_ctx_candidate_prepare(ctx_, "onscreen", "dubeolsik"), 1);
    for (const char *name : {"lexicon.bin", "ranking.json", "meta.json",
                             "keys-dubeolsik.bin", "error-onscreen-dubeolsik.json"}) {
        const auto p = root_ / "candidate" / name;
        std::error_code ec;
        std::filesystem::remove(p, ec);
        ASSERT_FALSE(ec) << name;
        ASSERT_FALSE(std::filesystem::exists(p)) << name;
    }
    hunmin_buffered_preedit *l = make_layer("dubeolsik", 1);
    ASSERT_NE(l, nullptr);
    type(l, keys_of("rk"));
    ASSERT_GT(hunmin_buffered_preedit_candidate_refresh(l), 0);
    EXPECT_EQ(pre(hunmin_buffered_preedit_candidate_text(l, 0)), "가");
    EXPECT_EQ(hunmin_ctx_candidate_prepare(ctx_, "onscreen", "dubeolsik"), 1);
    hunmin_buffered_preedit_free(l);
}

/* ------------------------------------------------ #482 cross-script model */
struct LayerPair {
    hunmin_ctx *ctx = nullptr;
    hunmin_buffered_preedit *l = nullptr;
    LayerPair() {
        const char *dir = kRepoData;
        ctx = hunmin_ctx_new(&dir, 1);
        if (ctx) l = hunmin_buffered_preedit_new(ctx, "dubeolsik", "us-qwerty",
                                                 HUNMIN_COMMIT_AT_BOUNDARY);
        if (l) {
            hunmin_buffered_preedit_set_option(l, "candidate_surface", 1);
            hunmin_buffered_preedit_set_option(l, "autoswitch", 1);
        }
    }
    ~LayerPair() {
        if (l) hunmin_buffered_preedit_free(l);
        if (ctx) hunmin_ctx_free(ctx);
    }
    std::string type(const char *s) {
        std::string commits;
        for (; *s; s++) {
            hunmin_key_result out{};
            hunmin_buffered_preedit_process_key(l, (unsigned char)*s, 0, &out);
            if (out.commit && *out.commit) commits += out.commit;
        }
        return commits;
    }
    int find(const char *text) {
        int n = hunmin_buffered_preedit_candidate_count(l);
        for (int i = 0; i < n; i++)
            if (strcmp(hunmin_buffered_preedit_candidate_text(l, i), text) == 0) return i;
        return -1;
    }
    int find_pre(const char *text) {
        int n = hunmin_buffered_preedit_candidate_count(l);
        for (int i = 0; i < n; i++)
            if (pre(hunmin_buffered_preedit_candidate_text(l, i)) == text) return i;
        return -1;
    }
    void to_latin() {
        hunmin_key_result out{};
        hunmin_buffered_preedit_toggle_language(l, &out);
    }
};

TEST(AutoswitchCandidateTest, LatinLayerCompletionTypoCommandCompound) {
    LayerPair p;
    ASSERT_NE(p.l, nullptr);
    p.to_latin();
    ASSERT_EQ(HUNMIN_LANGUAGE_LATIN, hunmin_buffered_preedit_language(p.l));
    p.type("helo");
    ASSERT_GT(hunmin_buffered_preedit_candidate_refresh(p.l), 0);
    int i = p.find("hello");
    ASSERT_NE(i, -1);
    EXPECT_EQ(std::string(hunmin_buffered_preedit_candidate_language(p.l, i)), "latin");
    /* hello is command-class in the committed recognize-latin (tldr); §4.1
     * precedence command > dictionary applies to corrections too. */
    EXPECT_EQ(std::string(hunmin_buffered_preedit_candidate_source_kind(p.l, i)), "command");
    EXPECT_EQ(std::string(hunmin_buffered_preedit_candidate_kind(p.l, i)), "correction");
    EXPECT_EQ(std::string(hunmin_buffered_preedit_candidate_cause(p.l, i)), "omission");
    EXPECT_EQ(hunmin_buffered_preedit_candidate_first_error(p.l, i), 3);
    EXPECT_EQ(hunmin_buffered_preedit_candidate_typed_key_count(p.l), 4);
    hunmin_key_result out{};
    ASSERT_EQ(hunmin_buffered_preedit_candidate_choose(p.l, i, &out), 1);
    EXPECT_STREQ(out.commit, "hello ");
    EXPECT_EQ(hunmin_buffered_preedit_take_judgement(p.l), -1);

    hunmin_buffered_preedit_reset(p.l);
    p.type("/qu");
    ASSERT_GT(hunmin_buffered_preedit_candidate_refresh(p.l), 0);
    i = p.find("/quit");
    ASSERT_NE(i, -1);
    EXPECT_EQ(std::string(hunmin_buffered_preedit_candidate_source_kind(p.l, i)), "command");
    EXPECT_EQ(std::string(hunmin_buffered_preedit_candidate_kind(p.l, i)), "completion");

    hunmin_buffered_preedit_reset(p.l);
    p.type("/qiot");
    ASSERT_GT(hunmin_buffered_preedit_candidate_refresh(p.l), 0);
    i = p.find("/quit");
    ASSERT_NE(i, -1);
    EXPECT_EQ(std::string(hunmin_buffered_preedit_candidate_kind(p.l, i)), "correction");
    EXPECT_EQ(std::string(hunmin_buffered_preedit_candidate_cause(p.l, i)), "transposition");
    EXPECT_EQ(hunmin_buffered_preedit_candidate_first_error(p.l, i), 2);
    EXPECT_EQ(hunmin_buffered_preedit_candidate_typed_key_count(p.l), 5);

    hunmin_buffered_preedit_reset(p.l);
    p.type("opencod");
    ASSERT_GT(hunmin_buffered_preedit_candidate_refresh(p.l), 0);
    i = p.find("opencode");
    ASSERT_NE(i, -1);
    /* Committed recognize-latin carries opencode as command-class from tldr;
     * design §4.1 precedence is user > command > ending > compound > dictionary. */
    EXPECT_EQ(std::string(hunmin_buffered_preedit_candidate_source_kind(p.l, i)), "command");
    EXPECT_EQ(std::string(hunmin_buffered_preedit_candidate_kind(p.l, i)), "completion");
    ASSERT_TRUE(hunmin_buffered_preedit_set_option(p.l, "candidate_show_exact", 1));
    hunmin_buffered_preedit_reset(p.l);
    p.type("hello");
    ASSERT_GT(hunmin_buffered_preedit_candidate_refresh(p.l), 0);
    i = p.find("hello");
    ASSERT_NE(i, -1);
    EXPECT_TRUE(hunmin_buffered_preedit_candidate_guard(p.l, i) &
                HUNMIN_CANDIDATE_GUARD_DIST0_FIRST_ENTRY);
    EXPECT_GE(hunmin_buffered_preedit_candidate_shown_count(p.l), 1);
}

TEST(AutoswitchCandidateTest, LatinLayerOppositeKoreanAndModeSwitch) {
    LayerPair p;
    ASSERT_NE(p.l, nullptr);
    p.to_latin();
    p.type("dkssud");
    ASSERT_GT(hunmin_buffered_preedit_candidate_refresh(p.l), 0);
    int i = p.find_pre("안녕");
    ASSERT_NE(i, -1);
    EXPECT_EQ(std::string(hunmin_buffered_preedit_candidate_language(p.l, i)), "hangul");
    EXPECT_EQ(std::string(hunmin_buffered_preedit_candidate_source_kind(p.l, i)), "lexicon");
    EXPECT_EQ(hunmin_buffered_preedit_candidate_opposite(p.l, i), 1);
    EXPECT_EQ(hunmin_buffered_preedit_candidate_guard(p.l, i) &
              HUNMIN_CANDIDATE_GUARD_DIST0_FIRST_ENTRY, 0u);
    hunmin_key_result out{};
    ASSERT_EQ(hunmin_buffered_preedit_candidate_choose(p.l, i, &out), 1);
    EXPECT_EQ(pre(out.commit), "안녕 ");
    EXPECT_EQ(hunmin_buffered_preedit_take_judgement(p.l), HUNMIN_LANGUAGE_HANGUL);
    EXPECT_EQ(hunmin_buffered_preedit_take_judgement(p.l), -1);
}

TEST(AutoswitchCandidateTest, HangulLayerOppositeLatinAndChoice) {
    LayerPair p;
    ASSERT_NE(p.l, nullptr);
    p.type("hello");
    ASSERT_GT(hunmin_buffered_preedit_candidate_refresh(p.l), 0);
    int i = p.find("hello");
    ASSERT_NE(i, -1);
    EXPECT_EQ(std::string(hunmin_buffered_preedit_candidate_language(p.l, i)), "latin");
    EXPECT_EQ(hunmin_buffered_preedit_candidate_opposite(p.l, i), 1);
    EXPECT_EQ(hunmin_buffered_preedit_candidate_guard(p.l, i) &
              HUNMIN_CANDIDATE_GUARD_DIST0_FIRST_ENTRY, 0u);
    hunmin_key_result out{};
    ASSERT_EQ(hunmin_buffered_preedit_candidate_choose(p.l, i, &out), 1);
    EXPECT_STREQ(out.commit, "hello ");
    EXPECT_EQ(hunmin_buffered_preedit_take_judgement(p.l), HUNMIN_LANGUAGE_LATIN);
    /* OFF: Latin layer returns no candidates and no key count */
    hunmin_buffered_preedit_reset(p.l);
    ASSERT_TRUE(hunmin_buffered_preedit_set_option(p.l, "autoswitch", 0));
    p.to_latin();
    p.type("hello");
    EXPECT_EQ(hunmin_buffered_preedit_candidate_refresh(p.l), 0);
    EXPECT_EQ(hunmin_buffered_preedit_candidate_typed_key_count(p.l), 0);
}

TEST(AutoswitchCandidateTest, ShownMappingConfidenceAndSelectTarget) {
    LayerPair p;
    ASSERT_NE(p.l, nullptr);
    p.to_latin();
    p.type("helo");
    ASSERT_GT(hunmin_buffered_preedit_candidate_refresh(p.l), 0);
    int shown = hunmin_buffered_preedit_candidate_shown_count(p.l);
    ASSERT_GE(shown, 2);
    EXPECT_LE(shown, 2);
    for (int r = 0; r < shown; r++) {
        int ei = hunmin_buffered_preedit_candidate_shown_index(p.l, r);
        EXPECT_GE(ei, 0);
        double conf = hunmin_buffered_preedit_candidate_confidence(p.l, ei);
        EXPECT_TRUE(std::isfinite(conf));
        EXPECT_GE(conf, 0.0);
        EXPECT_LE(conf, 100.0);
        /* #308 default bindings F1/F2 for displayed ranks 0/1. */
        hunmin_key_event ev{};
        ev.id = (r == 0) ? HUNMIN_KEY_F1 : HUNMIN_KEY_F2;
        ev.candidates_open = 1;
        int sr = -9;
        int target = hunmin_buffered_preedit_candidate_select_target(p.l, &ev, &sr);
        EXPECT_EQ(target, ei);
        EXPECT_EQ(sr, r);
        /* named bindings match id only: nonzero base ignored */
        ev.base = 0x70;
        sr = -9;
        EXPECT_EQ(hunmin_buffered_preedit_candidate_select_target(p.l, &ev, &sr), ei);
        EXPECT_EQ(sr, r);
    }
    hunmin_key_event ev{};
    ev.id = HUNMIN_KEY_TEXT;
    ev.candidates_open = 1;
    /* default digit/Space: unclaimed even while list open/current */
    for (uint32_t digit = '1'; digit <= '3'; digit++) {
        ev.base = digit;
        EXPECT_EQ(hunmin_buffered_preedit_candidate_select_target(p.l, &ev, nullptr), -1);
    }
    ev.base = ' ';
    EXPECT_EQ(hunmin_buffered_preedit_candidate_select_target(p.l, &ev, nullptr), -1);
    ev.base = '1';
    ev.candidates_open = 0;
    EXPECT_EQ(hunmin_buffered_preedit_candidate_select_target(p.l, &ev, nullptr), -1);
    ev.candidates_open = 1;
    /* legacy cursor binding returns -2 with shown rank -1, only for TEXT */
    ASSERT_TRUE(hunmin_buffered_preedit_set_option(p.l, "candidate_select_key", '1'));
    ASSERT_GT(hunmin_buffered_preedit_candidate_refresh(p.l), 0);
    int sr = -9;
    EXPECT_EQ(hunmin_buffered_preedit_candidate_select_target(p.l, &ev, &sr),
              HUNMIN_CANDIDATE_SELECT_CURSOR);
    EXPECT_EQ(sr, -1);
    /* named F1 event with a nonzero base cannot match a character/legacy
     * binding (explicit ev->id == HUNMIN_KEY_TEXT guard) */
    {
        hunmin_key_event f = {};
        f.id = HUNMIN_KEY_F1;
        f.base = '1';
        f.candidates_open = 1;
        /* F1 default bound to rank 0, but not via the legacy '1' path */
        EXPECT_GE(hunmin_buffered_preedit_candidate_select_target(p.l, &f, &sr), 0);
    }
    ASSERT_TRUE(hunmin_buffered_preedit_set_option(p.l, "candidate_select_key", 0));
    ASSERT_TRUE(hunmin_buffered_preedit_set_option(p.l, "candidate_select_key", 0));
    ASSERT_GT(hunmin_buffered_preedit_candidate_refresh(p.l), 0);

    /* Explicit digit and Space bindings work while open/current, including
     * shift exactness; absent binding leaves digits/Space unclaimed. */
    ASSERT_TRUE(hunmin_buffered_preedit_set_option(p.l, "candidate_select_key_0", '1'));
    ASSERT_TRUE(hunmin_buffered_preedit_set_option(p.l, "candidate_select_key_1", ' '));
    ev.base = '1';
    ASSERT_GE(hunmin_buffered_preedit_candidate_select_target(p.l, &ev, &sr), 0);
    EXPECT_EQ(sr, 0);
    ev.base = ' ';
    ASSERT_GE(hunmin_buffered_preedit_candidate_select_target(p.l, &ev, &sr), 0);
    EXPECT_EQ(sr, 1);
    ASSERT_TRUE(hunmin_buffered_preedit_set_option(p.l, "candidate_select_shift_0", 1));
    ev.base = '1';
    EXPECT_EQ(hunmin_buffered_preedit_candidate_select_target(p.l, &ev, &sr), -1);
    ev.shift = 1;
    EXPECT_GE(hunmin_buffered_preedit_candidate_select_target(p.l, &ev, &sr), 0);
    ev.shift = 0;
    ev.mods = HUNMIN_MOD_SHIFT;
    EXPECT_GE(hunmin_buffered_preedit_candidate_select_target(p.l, &ev, &sr), 0);
    ev.mods = 0;
    ASSERT_TRUE(hunmin_buffered_preedit_set_option(p.l, "candidate_select_shift_0", 0));

    /* Duplicate configured rank bindings resolve to the lowest rank. */
    ASSERT_TRUE(hunmin_buffered_preedit_set_option(p.l, "candidate_select_key_0", 'q'));
    ASSERT_TRUE(hunmin_buffered_preedit_set_option(p.l, "candidate_select_key_1", 'q'));
    ev.base = 'q';
    ASSERT_GE(hunmin_buffered_preedit_candidate_select_target(p.l, &ev, &sr), 0);
    EXPECT_EQ(sr, 0);

    /* Higher-rank bindings are dormant until that displayed rank exists. */
    ASSERT_TRUE(hunmin_buffered_preedit_set_option(p.l, "candidate_select_key_2", 'z'));
    ASSERT_TRUE(hunmin_buffered_preedit_set_option(p.l, "candidate_shown_max", 2));
    ev.base = 'z';
    EXPECT_EQ(hunmin_buffered_preedit_candidate_select_target(p.l, &ev, &sr), -1);
    ASSERT_TRUE(hunmin_buffered_preedit_set_option(p.l, "candidate_shown_max", 3));
    /* Raising shown max activates the rank-2 binding only when a third row is
     * actually displayed (the fixture has at least two shown rows). */
    ev.base = 'z';
    if (hunmin_buffered_preedit_candidate_shown_count(p.l) >= 3)
        EXPECT_GE(hunmin_buffered_preedit_candidate_select_target(p.l, &ev, &sr), 0);
    else
        EXPECT_EQ(hunmin_buffered_preedit_candidate_select_target(p.l, &ev, &sr), -1);

    /* single shown = 100% confidence; hidden exact row not selectable */
    ASSERT_TRUE(hunmin_buffered_preedit_set_option(p.l, "candidate_shown_max", 1));
    ASSERT_EQ(hunmin_buffered_preedit_candidate_shown_count(p.l), 1);
    int only = hunmin_buffered_preedit_candidate_shown_index(p.l, 0);
    EXPECT_NEAR(hunmin_buffered_preedit_candidate_confidence(p.l, only), 100.0, 1e-9);
    EXPECT_TRUE(std::isnan(hunmin_buffered_preedit_candidate_confidence(p.l, 99)));
    /* closed/suspended states return -1 and mutate nothing */
    ev.id = HUNMIN_KEY_F2;
    ev.base = 0;
    EXPECT_EQ(hunmin_buffered_preedit_candidate_select_target(p.l, &ev, &sr), -1);
    hunmin_buffered_preedit_candidate_suspend(p.l, 1);
    EXPECT_EQ(hunmin_buffered_preedit_candidate_select_target(p.l, &ev, &sr), -1);
    EXPECT_EQ(sr, -1);
}

TEST(AutoswitchCandidateTest, SelectionTargetStateGatesAndHangulOffSelection) {
    /* Hangul layer under autoswitch OFF: FE24 candidates exist with OFF, and
     * selection commits with the mode rule unchanged (same-language Hangul). */
    const char *dir = kRepoData;
    hunmin_ctx *ctx = hunmin_ctx_new(&dir, 1);
    ASSERT_NE(ctx, nullptr);
    hunmin_buffered_preedit *l = hunmin_buffered_preedit_new(
        ctx, "sin3-p2-basic", "us-qwerty", HUNMIN_COMMIT_AT_BOUNDARY);
    ASSERT_NE(l, nullptr);
    ASSERT_TRUE(hunmin_buffered_preedit_set_option(l, "candidate_surface", 0));
    ASSERT_TRUE(hunmin_buffered_preedit_set_option(l, "autoswitch", 0));
    ASSERT_TRUE(hunmin_buffered_preedit_set_option(l, "candidate_shown_max", 2));
    ASSERT_GT(hunmin_buffered_preedit_candidate_prepare(l), 0);
    hunmin_key_result out{};
    for (const char *q = "kf"; *q; q++)
        hunmin_buffered_preedit_process_key(l, (unsigned char)*q, 0, &out);
    ASSERT_GT(hunmin_buffered_preedit_candidate_refresh(l), 0);
    int shown = hunmin_buffered_preedit_candidate_shown_count(l);
    ASSERT_GE(shown, 1);
    int target = hunmin_buffered_preedit_candidate_shown_index(l, 0);
    hunmin_key_event f1{};
    f1.id = HUNMIN_KEY_F1;
    f1.candidates_open = 1;
    int sr = -9;
    EXPECT_EQ(hunmin_buffered_preedit_candidate_select_target(l, &f1, &sr), target);
    EXPECT_EQ(sr, 0);
    ASSERT_EQ(hunmin_buffered_preedit_candidate_choose(l, target, &out), 1);
    EXPECT_EQ(hunmin_buffered_preedit_take_judgement(l), -1)
        << "same-language Hangul OFF selection does not switch mode";
    hunmin_buffered_preedit_free(l);

    /* State gates: closed candidates_open=0, stale list, hidden exact row
     * leaving zero shown, suspended and empty list all unclaimed. */
    l = hunmin_buffered_preedit_new(ctx, "dubeolsik", "us-qwerty",
                                    HUNMIN_COMMIT_AT_BOUNDARY);
    ASSERT_NE(l, nullptr);
    ASSERT_TRUE(hunmin_buffered_preedit_set_option(l, "candidate_surface", 1));
    ASSERT_TRUE(hunmin_buffered_preedit_candidate_prepare(l));
    for (const char *q = "rk"; *q; q++)
        hunmin_buffered_preedit_process_key(l, (unsigned char)*q, 0, nullptr);
    ASSERT_GT(hunmin_buffered_preedit_candidate_refresh(l), 0);
    hunmin_key_event f1b{};
    f1b.id = HUNMIN_KEY_F1;
    f1b.candidates_open = 1;
    sr = -9;
    EXPECT_GE(hunmin_buffered_preedit_candidate_select_target(l, &f1b, &sr), 0);
    f1b.candidates_open = 0;
    EXPECT_EQ(hunmin_buffered_preedit_candidate_select_target(l, &f1b, &sr), -1);
    f1b.candidates_open = 1;
    /* stale generation after a key */
    hunmin_buffered_preedit_process_key(l, 'k', 0, nullptr);
    EXPECT_EQ(hunmin_buffered_preedit_candidate_select_target(l, &f1b, &sr), -1);
    ASSERT_GT(hunmin_buffered_preedit_candidate_refresh(l), 0);
    /* hidden exact rows all filtered -> zero shown -> F1/F2 unclaimed */
    ASSERT_TRUE(hunmin_buffered_preedit_set_option(l, "candidate_show_exact", 0));
    if (hunmin_buffered_preedit_candidate_shown_count(l) == 0)
        EXPECT_EQ(hunmin_buffered_preedit_candidate_select_target(l, &f1b, &sr), -1);
    /* suspended clears list and target */
    hunmin_buffered_preedit_candidate_suspend(l, 1);
    EXPECT_EQ(hunmin_buffered_preedit_candidate_count(l), 0);
    EXPECT_EQ(hunmin_buffered_preedit_candidate_select_target(l, &f1b, &sr), -1);
    /* unknown/named non-function keys are never selection bindings */
    hunmin_buffered_preedit_candidate_suspend(l, 0);
    ASSERT_GT(hunmin_buffered_preedit_candidate_refresh(l), 0);
    hunmin_key_event named{};
    named.id = HUNMIN_KEY_ESCAPE;
    named.candidates_open = 1;
    EXPECT_EQ(hunmin_buffered_preedit_candidate_select_target(l, &named, &sr), -1);
    hunmin_buffered_preedit_free(l);
    hunmin_ctx_free(ctx);
}

TEST(AutoswitchCandidateTest, ChooseFailureClearsPendingJudgement) {
    LayerPair p;
    ASSERT_NE(p.l, nullptr);
    p.to_latin();
    p.type("dkssud");
    ASSERT_GT(hunmin_buffered_preedit_candidate_refresh(p.l), 0);
    int i = p.find_pre("안녕");
    ASSERT_NE(i, -1);
    hunmin_key_result out{};
    ASSERT_EQ(hunmin_buffered_preedit_candidate_choose(p.l, i, &out), 1);
    EXPECT_EQ(hunmin_buffered_preedit_candidate_choose(p.l, 99, &out), 0);
    EXPECT_EQ(out.consumed, 0);
    EXPECT_STREQ(out.commit, "");
    EXPECT_EQ(hunmin_buffered_preedit_take_judgement(p.l), -1);
}

TEST(AutoswitchCandidateTest, LatinSymbolPrefixDelimiters) {
    LayerPair p;
    ASSERT_NE(p.l, nullptr);
    p.to_latin();
    EXPECT_EQ(p.type("/quit"), "");
    ASSERT_GT(hunmin_buffered_preedit_candidate_refresh(p.l), 0);
    EXPECT_NE(p.find("/quit"), -1);
    hunmin_key_result out{};
    hunmin_buffered_preedit_process_key(p.l, ' ', 0, &out);
    EXPECT_STREQ(out.commit, "/quit");

    hunmin_buffered_preedit_reset(p.l);
    EXPECT_EQ(p.type("hello."), "hello.");
    hunmin_buffered_preedit_reset(p.l);
    EXPECT_EQ(p.type("/quit."), "/quit.");
    hunmin_buffered_preedit_reset(p.l);
    EXPECT_EQ(p.type("hello/"), "hello/");
    hunmin_buffered_preedit_reset(p.l);
    EXPECT_EQ(p.type("/xyzzy"), "");
}

TEST(AutoswitchCandidateTest, OpencodeSwitchesToLatinOnSin3P2Layouts) {
    for (const char *layout : {"sin3-p2", "sin3-p2-basic"}) {
        const char *dir = kRepoData;
        hunmin_ctx *ctx = hunmin_ctx_new(&dir, 1);
        ASSERT_NE(ctx, nullptr) << layout;
        hunmin_buffered_preedit *l = hunmin_buffered_preedit_new(
            ctx, layout, "us-qwerty", HUNMIN_COMMIT_AT_BOUNDARY);
        ASSERT_NE(l, nullptr) << layout;
        ASSERT_TRUE(hunmin_buffered_preedit_set_option(l, "candidate_surface", 1));
        ASSERT_TRUE(hunmin_buffered_preedit_set_option(l, "autoswitch", 1));
        std::string committed;
        for (const char *q = "opencode "; *q; q++) {
            hunmin_key_result out{};
            hunmin_buffered_preedit_process_key(l, (unsigned char)*q, 0, &out);
            if (out.commit && *out.commit) committed += out.commit;
        }
        EXPECT_EQ(committed, "opencode") << layout;
        EXPECT_EQ(hunmin_buffered_preedit_take_judgement(l), HUNMIN_LANGUAGE_LATIN)
            << layout << " opencode must be one-sided Latin (old-Hangul carve-out narrowed)";
        hunmin_buffered_preedit_free(l);
        hunmin_ctx_free(ctx);
    }
}

TEST(AutoswitchCandidateTest, LatinLayerKoreanContractionSuffixAndSegmentation) {
    struct Case {
        const char *keys;
        const char *commit;
    } cases[] = {
        {"iors ", "뭔"},
        {"jrslclrc ", "언제적"},
        {"iorsnvydjw ", "뭔소리야"},
        {"jrslclrcjdjw ", "언제적이야"},
    };
    for (const Case &c : cases) {
        const char *dir = kRepoData;
        hunmin_ctx *ctx = hunmin_ctx_new(&dir, 1);
        ASSERT_NE(ctx, nullptr);
        hunmin_buffered_preedit *l = hunmin_buffered_preedit_new(
            ctx, "sin3-p2-basic", "us-qwerty", HUNMIN_COMMIT_AT_BOUNDARY);
        ASSERT_NE(l, nullptr);
        ASSERT_TRUE(hunmin_buffered_preedit_set_option(l, "candidate_surface", 0));
        ASSERT_TRUE(hunmin_buffered_preedit_set_option(l, "autoswitch", 1));
        hunmin_key_result tog{};
        ASSERT_EQ(hunmin_buffered_preedit_toggle_language(l, &tog), 1);
        std::string committed;
        for (const char *q = c.keys; *q; q++) {
            hunmin_key_result out{};
            hunmin_buffered_preedit_process_key(l, (unsigned char)*q, 0, &out);
            if (out.commit && *out.commit) committed += pre(out.commit);
        }
        EXPECT_EQ(committed, c.commit) << c.keys;
        EXPECT_EQ(hunmin_buffered_preedit_take_judgement(l), HUNMIN_LANGUAGE_HANGUL)
            << c.keys;
        hunmin_buffered_preedit_free(l);
        hunmin_ctx_free(ctx);
    }
}

TEST(AutoswitchCandidateTest, LatinLayerSpacedKoreanInputStillCommitsWords) {
    auto type_word = [](hunmin_buffered_preedit *l, const char *keys) {
        std::string committed;
        int judged = -1;
        for (const char *q = keys; *q; q++) {
            hunmin_key_result out{};
            hunmin_buffered_preedit_process_key(l, (unsigned char)*q, 0, &out);
            if (out.commit && *out.commit) committed += pre(out.commit);
            int j = hunmin_buffered_preedit_take_judgement(l);
            if (j >= 0) judged = j;
        }
        return std::pair<std::string, int>{committed, judged};
    };
    const char *dir = kRepoData;
    hunmin_ctx *ctx = hunmin_ctx_new(&dir, 1);
    ASSERT_NE(ctx, nullptr);
    /* Spaced input in Latin mode: both words are recognised, the judgement
     * switches the frontend to Hangul after the first word. */
    hunmin_buffered_preedit *l = hunmin_buffered_preedit_new(
        ctx, "sin3-p2-basic", "us-qwerty", HUNMIN_COMMIT_AT_BOUNDARY);
    ASSERT_NE(l, nullptr);
    ASSERT_TRUE(hunmin_buffered_preedit_set_option(l, "candidate_surface", 0));
    ASSERT_TRUE(hunmin_buffered_preedit_set_option(l, "autoswitch", 1));
    hunmin_key_result tog{};
    ASSERT_EQ(hunmin_buffered_preedit_toggle_language(l, &tog), 1);
    auto first = type_word(l, "iors ");
    EXPECT_EQ(first.first, "뭔");
    EXPECT_EQ(first.second, HUNMIN_LANGUAGE_HANGUL);
    hunmin_key_result switched{};
    ASSERT_EQ(hunmin_buffered_preedit_toggle_language(l, &switched), 1);
    auto second = type_word(l, "nvydjw ");
    EXPECT_EQ(second.first, "소리야");
    EXPECT_EQ(second.second, -1);
    hunmin_buffered_preedit_free(l);
    /* Spaced input without an intervening frontend switch: each word still
     * commits its own Hangul reading. */
    l = hunmin_buffered_preedit_new(
        ctx, "sin3-p2-basic", "us-qwerty", HUNMIN_COMMIT_AT_BOUNDARY);
    ASSERT_NE(l, nullptr);
    ASSERT_TRUE(hunmin_buffered_preedit_set_option(l, "candidate_surface", 0));
    ASSERT_TRUE(hunmin_buffered_preedit_set_option(l, "autoswitch", 1));
    hunmin_key_result tog2{};
    ASSERT_EQ(hunmin_buffered_preedit_toggle_language(l, &tog2), 1);
    first = type_word(l, "iors ");
    EXPECT_EQ(first.first, "뭔");
    EXPECT_EQ(first.second, HUNMIN_LANGUAGE_HANGUL);
    second = type_word(l, "nvydjw ");
    EXPECT_EQ(second.first, "소리야");
    EXPECT_EQ(second.second, HUNMIN_LANGUAGE_HANGUL);
    hunmin_buffered_preedit_free(l);
    hunmin_ctx_free(ctx);
}

TEST(AutoswitchCandidateTest, LatinLayerRecognitionOffIdentity) {
    const char *keys[] = {"iors ", "jrslclrc ", "iorsnvydjw "};
    for (const char *k : keys) {
        const char *dir = kRepoData;
        hunmin_ctx *ctx = hunmin_ctx_new(&dir, 1);
        ASSERT_NE(ctx, nullptr);
        hunmin_buffered_preedit *l = hunmin_buffered_preedit_new(
            ctx, "sin3-p2-basic", "us-qwerty", HUNMIN_COMMIT_AT_BOUNDARY);
        ASSERT_NE(l, nullptr);
        ASSERT_TRUE(hunmin_buffered_preedit_set_option(l, "candidate_surface", 0));
        ASSERT_TRUE(hunmin_buffered_preedit_set_option(l, "autoswitch", 0));
        hunmin_key_result tog{};
        ASSERT_EQ(hunmin_buffered_preedit_toggle_language(l, &tog), 1);
        std::string committed;
        for (const char *q = k; *q; q++) {
            hunmin_key_result out{};
            hunmin_buffered_preedit_process_key(l, (unsigned char)*q, 0, &out);
            if (out.commit && *out.commit) committed += out.commit;
        }
        std::string want(k);
        if (!want.empty() && want.back() == ' ') want.pop_back();
        EXPECT_EQ(committed, want) << k;
        EXPECT_EQ(hunmin_buffered_preedit_take_judgement(l), -1) << k;
        hunmin_buffered_preedit_free(l);
        hunmin_ctx_free(ctx);
    }
}

TEST(AutoswitchCandidateTest, HangulModeLatinSwitchesStayOneSided) {
    struct Case {
        const char *keys;
        const char *commit;
    } cases[] = {
        {"opencode ", "opencode"},
        {"hello ", "hello"},
        {"/quit ", "/quit"},
    };
    for (const Case &c : cases) {
        const char *dir = kRepoData;
        hunmin_ctx *ctx = hunmin_ctx_new(&dir, 1);
        ASSERT_NE(ctx, nullptr);
        hunmin_buffered_preedit *l = hunmin_buffered_preedit_new(
            ctx, "sin3-p2-basic", "us-qwerty", HUNMIN_COMMIT_AT_BOUNDARY);
        ASSERT_NE(l, nullptr);
        ASSERT_TRUE(hunmin_buffered_preedit_set_option(l, "candidate_surface", 0));
        ASSERT_TRUE(hunmin_buffered_preedit_set_option(l, "autoswitch", 1));
        std::string committed;
        for (const char *q = c.keys; *q; q++) {
            hunmin_key_result out{};
            hunmin_buffered_preedit_process_key(l, (unsigned char)*q, 0, &out);
            if (out.commit && *out.commit) committed += pre(out.commit);
        }
        EXPECT_EQ(committed, c.commit) << c.keys;
        EXPECT_EQ(hunmin_buffered_preedit_take_judgement(l), HUNMIN_LANGUAGE_LATIN)
            << c.keys << " must stay one-sided Latin";
        hunmin_buffered_preedit_free(l);
        hunmin_ctx_free(ctx);
    }
}

TEST(AutoswitchCandidateTest, LatinDeliveredPrefixFiltersOppositeKorean) {
    LayerPair p;
    ASSERT_NE(p.l, nullptr);
    p.to_latin();
    p.type("dks");
    (void)hunmin_buffered_preedit_take_word(p.l); /* delivered prefix "dks" */
    p.type("sud");
    ASSERT_GE(hunmin_buffered_preedit_candidate_refresh(p.l), 0);
    EXPECT_EQ(p.find_pre("안녕"), -1)
        << "opposite Korean candidate differing from the delivered prefix must be filtered";
}

TEST(AutoswitchCandidateTest, UserSourceNotOverwrittenByDictionaryPrefix) {
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const auto uf = std::filesystem::temp_directory_path() /
                    ("hunmin-user-prefix-" + std::to_string(stamp) + ".txt");
    {
        std::ofstream f(uf, std::ios::binary | std::ios::trunc);
        f << "worldview\n";
    }
    LayerPair p;
    ASSERT_NE(p.l, nullptr);
    p.to_latin();
    ASSERT_EQ(hunmin_buffered_preedit_load_user_words(p.l, uf.string().c_str()), 1);
    p.type("worldvie");
    ASSERT_GT(hunmin_buffered_preedit_candidate_refresh(p.l), 0);
    int i = p.find("worldview");
    ASSERT_NE(i, -1);
    EXPECT_EQ(std::string(hunmin_buffered_preedit_candidate_source_kind(p.l, i)), "user");
    std::error_code ec;
    std::filesystem::remove(uf, ec);
}

TEST(AutoswitchCandidateTest, PartialHangulJamoDigitsKeepLayoutAndExplicitBindingSelects) {
    const char *dir = kRepoData;
    hunmin_ctx *ctx = hunmin_ctx_new(&dir, 1);
    ASSERT_NE(ctx, nullptr);
    hunmin_buffered_preedit *l = hunmin_buffered_preedit_new(
        ctx, "sin3-p2", "us-qwerty", HUNMIN_COMMIT_PER_SYLLABLE);
    ASSERT_NE(l, nullptr);
    ASSERT_TRUE(hunmin_buffered_preedit_set_option(l, "candidate_surface", 0));
    hunmin_key_result out{};
    hunmin_buffered_preedit_process_key(l, 'j', 0, &out);
    hunmin_buffered_preedit_process_key(l, 'k', 0, &out);
    ASSERT_GT(hunmin_buffered_preedit_candidate_refresh(l), 0);
    EXPECT_GT(hunmin_buffered_preedit_candidate_count(l), 0);
    EXPECT_GT(hunmin_buffered_preedit_candidate_shown_count(l), 0)
        << "existing FE24 completion display on a partial jamo is unchanged";
    /* Default: no digit selection key; tier digit 1 keeps its layout meaning. */
    hunmin_key_event digit{};
    digit.id = HUNMIN_KEY_TEXT;
    digit.base = '1';
    digit.candidates_open = 1;
    EXPECT_EQ(hunmin_buffered_preedit_classify(l, &digit), HUNMIN_KEY_FEED);
    hunmin_buffered_preedit_process_key(l, '1', 0, &out);
    ASSERT_NE(out.commit, nullptr);
    EXPECT_NE(std::string(out.commit).find("\xE3\x85\x87"), std::string::npos)
        << "sin3-p2 tier digit 1 still commits after the partial jamo";
    /* Explicitly configured digit/Space bindings are ordinary selection
     * bindings while the list is current/open/displayed, in both layers. */
    hunmin_buffered_preedit_reset(l);
    hunmin_buffered_preedit_process_key(l, 'j', 0, &out);
    hunmin_buffered_preedit_process_key(l, 'k', 0, &out);
    ASSERT_TRUE(hunmin_buffered_preedit_set_option(l, "candidate_select_key_0", '1'));
    ASSERT_GT(hunmin_buffered_preedit_candidate_refresh(l), 0);
    EXPECT_EQ(hunmin_buffered_preedit_classify(l, &digit), HUNMIN_KEY_CANDIDATE_SELECT);
    digit.candidates_open = 0;
    EXPECT_NE(hunmin_buffered_preedit_classify(l, &digit), HUNMIN_KEY_CANDIDATE_SELECT);
    hunmin_buffered_preedit_free(l);
    hunmin_ctx_free(ctx);
}

TEST(AutoswitchCandidateTest, UserAddedWordsOutOfOrderStayPrefixSearchable) {
    LayerPair p;
    ASSERT_NE(p.l, nullptr);
    p.to_latin();
    ASSERT_EQ(hunmin_buffered_preedit_add_user_word(p.l, "zzzzword"), 1);
    ASSERT_EQ(hunmin_buffered_preedit_add_user_word(p.l, "qwzxaa"), 1);
    p.type("qwzx");
    ASSERT_GT(hunmin_buffered_preedit_candidate_refresh(p.l), 0);
    const int i = p.find("qwzxaa");
    ASSERT_NE(i, -1) << "out-of-order add_user_word must remain visible to capped prefix scan";
    EXPECT_EQ(std::string(hunmin_buffered_preedit_candidate_source_kind(p.l, i)), "user");
}

TEST(AutoswitchCandidateTest, DerivedCandidateUsesStemContextAndOwnProviderId) {
    const char *dir = kRepoData;
    hunmin_ctx *ctx = hunmin_ctx_new(&dir, 1);
    ASSERT_NE(ctx, nullptr);
    hunmin_buffered_preedit *l = hunmin_buffered_preedit_new(
        ctx, "dubeolsik", "us-qwerty", HUNMIN_COMMIT_AT_BOUNDARY);
    ASSERT_NE(l, nullptr);
    ASSERT_TRUE(hunmin_buffered_preedit_set_option(l, "candidate_surface", 1));
    ASSERT_TRUE(hunmin_buffered_preedit_set_option(l, "candidate_max", 16));
    /* context baseline for exact derived form 가격고 (global id 214493, stem 36 가격) */
    std::string committed;
    for (const char *q = "rkrurrh"; *q; q++) {
        hunmin_key_result out{};
        hunmin_buffered_preedit_process_key(l, (unsigned char)*q, 0, &out);
        if (out.commit && *out.commit) committed += out.commit;
    }
    ASSERT_GT(hunmin_buffered_preedit_candidate_refresh(l), 0);
    int wi = -1;
    for (int i = 0; i < hunmin_buffered_preedit_candidate_count(l); i++)
        if (pre(hunmin_buffered_preedit_candidate_text(l, i)) == "가격고") wi = i;
    ASSERT_NE(wi, -1);
    double ctx_plain = hunmin_buffered_preedit_candidate_feature(l, wi, "context");
    hunmin_buffered_preedit_free(l);

    l = hunmin_buffered_preedit_new(ctx, "dubeolsik", "us-qwerty", HUNMIN_COMMIT_AT_BOUNDARY);
    ASSERT_NE(l, nullptr);
    ASSERT_TRUE(hunmin_buffered_preedit_set_option(l, "candidate_surface", 1));
    ASSERT_TRUE(hunmin_buffered_preedit_set_option(l, "candidate_max", 16));
    /* previous word 가량 has a bigram context row for stem 가격 (id 36) */
    for (const char *q = "rkfid "; *q; q++) {
        hunmin_key_result out{};
        hunmin_buffered_preedit_process_key(l, (unsigned char)*q, 0, &out);
    }
    for (const char *q = "rkrurrh"; *q; q++) {
        hunmin_key_result out{};
        hunmin_buffered_preedit_process_key(l, (unsigned char)*q, 0, &out);
    }
    ASSERT_GT(hunmin_buffered_preedit_candidate_refresh(l), 0);
    wi = -1;
    for (int i = 0; i < hunmin_buffered_preedit_candidate_count(l); i++)
        if (pre(hunmin_buffered_preedit_candidate_text(l, i)) == "가격고") wi = i;
    ASSERT_NE(wi, -1);
    double ctx_with = hunmin_buffered_preedit_candidate_feature(l, wi, "context");
    EXPECT_GT(ctx_with, ctx_plain + 1.0)
        << "derived M1 context must come from stem_word_id, not the derived global id";
    hunmin_buffered_preedit_free(l);

    /* provider identity uses the derived global id (214493), not the stem id */
    ProviderData pd;
    pd.recent_id = 214493;
    pd.personal_count = 9.0;
    hunmin_candidate_personal_state st{};
    st.user = &pd;
    st.schema_version = HUNMIN_CANDIDATE_PERSONAL_SCHEMA;
    st.word_metrics = prov_metrics;
    st.recent_word_ids = prov_recent_ids;
    l = hunmin_buffered_preedit_new(ctx, "dubeolsik", "us-qwerty", HUNMIN_COMMIT_AT_BOUNDARY);
    ASSERT_NE(l, nullptr);
    ASSERT_TRUE(hunmin_buffered_preedit_set_option(l, "candidate_surface", 1));
    ASSERT_TRUE(hunmin_buffered_preedit_set_option(l, "candidate_max", 16));
    hunmin_buffered_preedit_candidate_set_personal_state(l, &st);
    for (const char *q = "rkrurrh"; *q; q++) {
        hunmin_key_result out{};
        hunmin_buffered_preedit_process_key(l, (unsigned char)*q, 0, &out);
    }
    ASSERT_GT(hunmin_buffered_preedit_candidate_refresh(l), 0);
    wi = -1;
    for (int i = 0; i < hunmin_buffered_preedit_candidate_count(l); i++)
        if (pre(hunmin_buffered_preedit_candidate_text(l, i)) == "가격고") wi = i;
    ASSERT_NE(wi, -1);
    EXPECT_EQ(hunmin_buffered_preedit_candidate_feature(l, wi, "recent"), 1.0);
    hunmin_buffered_preedit_free(l);
    hunmin_ctx_free(ctx);
}

TEST_F(StagedCandidateTest, RecognitionRulesCapsAndShapesAreEnforced) {
    const auto rules = root_ / "candidate" / "recognize-rules.json";
    const auto uf = root_ / "user-words.txt";
    {
        std::ofstream f(uf, std::ios::binary | std::ios::trunc);
        f << "qqqqzzza\nqqqqzzzb\n";
    }
    replace_in_file(rules, "\"prefix_scan_cap\": 64", "\"prefix_scan_cap\": 1", true);
    reopen_ctx();
    hunmin_buffered_preedit *l = hunmin_buffered_preedit_new(
        ctx_, "dubeolsik", "us-qwerty", HUNMIN_COMMIT_AT_BOUNDARY);
    ASSERT_NE(l, nullptr);
    ASSERT_TRUE(hunmin_buffered_preedit_set_option(l, "candidate_surface", 1));
    ASSERT_TRUE(hunmin_buffered_preedit_set_option(l, "autoswitch", 1));
    ASSERT_EQ(hunmin_buffered_preedit_load_user_words(l, uf.string().c_str()), 1);
    hunmin_key_result out{};
    ASSERT_EQ(hunmin_buffered_preedit_toggle_language(l, &out), 1);
    type(l, keys_of("qqqq"));
    ASSERT_GT(hunmin_buffered_preedit_candidate_refresh(l), 0);
    int a = find_text(l, "qqqqzzza"), b = find_text(l, "qqqqzzzb");
    EXPECT_TRUE((a >= 0) != (b >= 0))
        << "user prefix scan cap=1 must truncate to one matching user word";
    hunmin_buffered_preedit_free(l);

    /* dictionary prefix scan cap=1 and edit_max_edits=0: only one completion */
    replace_in_file(rules, "\"edit_max_edits\": 1", "\"edit_max_edits\": 0");
    reopen_ctx();
    l = hunmin_buffered_preedit_new(ctx_, "dubeolsik", "us-qwerty", HUNMIN_COMMIT_AT_BOUNDARY);
    ASSERT_NE(l, nullptr);
    ASSERT_TRUE(hunmin_buffered_preedit_set_option(l, "candidate_surface", 1));
    ASSERT_TRUE(hunmin_buffered_preedit_set_option(l, "autoswitch", 1));
    ASSERT_EQ(hunmin_buffered_preedit_toggle_language(l, &out), 1);
    type(l, keys_of("worl"));
    EXPECT_EQ(hunmin_buffered_preedit_candidate_refresh(l), 1)
        << "dictionary prefix scan cap=1 must truncate to one completion";
    hunmin_buffered_preedit_free(l);

    /* user_dictionary max_entries cap fails closed */
    replace_in_file(rules, "\"max_entries\": 20000", "\"max_entries\": 1");
    reopen_ctx();
    l = hunmin_buffered_preedit_new(ctx_, "dubeolsik", "us-qwerty", HUNMIN_COMMIT_AT_BOUNDARY);
    ASSERT_NE(l, nullptr);
    EXPECT_EQ(hunmin_buffered_preedit_load_user_words(l, uf.string().c_str()), 0);
    hunmin_buffered_preedit_free(l);

    /* word_max_len is enforced in Latin recognition (hello length 5 > 2) */
    replace_in_file(rules, "\"word_max_len\": 48", "\"word_max_len\": 2");
    replace_in_file(rules, "\"command_max_len\": 48", "\"command_max_len\": 2");
    reopen_ctx();
    l = hunmin_buffered_preedit_new(ctx_, "dubeolsik", "us-qwerty", HUNMIN_COMMIT_AT_BOUNDARY);
    ASSERT_NE(l, nullptr);
    ASSERT_TRUE(hunmin_buffered_preedit_set_option(l, "candidate_surface", 1));
    ASSERT_TRUE(hunmin_buffered_preedit_set_option(l, "autoswitch", 1));
    for (const char *q = "hello "; *q; q++) {
        hunmin_key_result ko{};
        hunmin_buffered_preedit_process_key(l, (unsigned char)*q, 0, &ko);
    }
    EXPECT_EQ(hunmin_buffered_preedit_take_judgement(l), -1)
        << "word_max_len=2 makes hello unrecognized Latin, so no one-sided switch";
    hunmin_buffered_preedit_free(l);

    /* unsupported declared word_shape fails closed for recognition, not lexicon */
    replace_in_file(rules, "\"word_shape\": \"[a-z]+(?:['-][a-z]+)*\"",
                    "\"word_shape\": \"[a-z]+\"");
    reopen_ctx();
    l = hunmin_buffered_preedit_new(ctx_, "dubeolsik", "us-qwerty", HUNMIN_COMMIT_AT_BOUNDARY);
    ASSERT_NE(l, nullptr);
    ASSERT_TRUE(hunmin_buffered_preedit_set_option(l, "candidate_surface", 1));
    ASSERT_TRUE(hunmin_buffered_preedit_set_option(l, "autoswitch", 1));
    hunmin_key_result out2{};
    ASSERT_EQ(hunmin_buffered_preedit_toggle_language(l, &out2), 1);
    type(l, keys_of("helo"));
    EXPECT_EQ(hunmin_buffered_preedit_candidate_refresh(l), 0)
        << "unsupported word_shape fails closed for Latin recognition";
    hunmin_buffered_preedit_free(l);
}

TEST_F(StagedCandidateTest, MissingRecognitionFileKeepsKoreanCandidates) {
    std::error_code ec;
    std::filesystem::remove(root_ / "candidate" / "recognize-ko.bin", ec);
    ASSERT_FALSE(ec);
    std::filesystem::remove(root_ / "candidate" / "recognize-rules.json", ec);
    ASSERT_FALSE(ec);
    reopen_ctx();
    hunmin_buffered_preedit *l = make_layer("dubeolsik", 1);
    ASSERT_NE(l, nullptr);
    ASSERT_EQ(hunmin_buffered_preedit_candidate_prepare(l), 1);
    type(l, keys_of("rk"));
    ASSERT_GT(hunmin_buffered_preedit_candidate_refresh(l), 0);
    EXPECT_NE(find_text(l, "가나"), -1)
        << "missing recognition source must fail closed per source, keeping Korean candidates";
    EXPECT_EQ(hunmin_ctx_autoswitch_data_status(ctx_),
              HUNMIN_AUTOSWITCH_DATA_RECOGNITION_MISSING);
    hunmin_buffered_preedit_free(l);
}

TEST_F(StagedCandidateTest, SuffixRowDecomposesAndBareSuffixIsDenied) {
    /* 적 as a krdict-derived suffix row (allow nominal|adverb, condition any) */
    write_recognize_ko_ends(root_ / "candidate" / "recognize-ko.bin",
                            {{"적", 10, 9, 0}});
    reopen_ctx();
    auto r = run_keys("rkwjr ", "dubeolsik", true, 1);
    EXPECT_EQ(pre(r.first.c_str()), "가적");
    EXPECT_EQ(r.second, HUNMIN_LANGUAGE_HANGUL);
    /* the bare suffix row alone is not a standalone word */
    r = run_keys("wjr ", "dubeolsik", true, 1);
    EXPECT_EQ(r.first, "wjr");
    EXPECT_EQ(r.second, -1);
}

TEST_F(StagedCandidateTest, ContractionRuleIsDataDrivenAndBounded) {
    /* Old fixture rules (no contractions): 간 is not a fixture word */
    auto r = run_keys("rks ", "dubeolsik", true, 1);
    EXPECT_EQ(r.first, "rks");
    EXPECT_EQ(r.second, -1);
    const std::string conds =
        "\"conditions\": [\n"
        "   \"any\",\n"
        "   \"final_consonant_present\",\n"
        "   \"final_consonant_absent\",\n"
        "   \"final_consonant_present_not_rieul\",\n"
        "   \"final_consonant_absent_or_rieul\"\n"
        "  ]";
    replace_in_file(root_ / "candidate" / "recognize-rules.json", conds,
                    conds + ",\n  \"contractions\": [\n   \"coda_n\"\n  ]");
    reopen_ctx();
    /* coda_n strips final ㄴ: 간 -> 가 (fixture lexicon word) */
    r = run_keys("rks ", "dubeolsik", true, 1);
    EXPECT_EQ(pre(r.first.c_str()), "간");
    EXPECT_EQ(r.second, HUNMIN_LANGUAGE_HANGUL);
    /* stripped form must be an exact standalone word, not an ending row */
    write_recognize_ko_ends(root_ / "candidate" / "recognize-ko.bin",
                            {{"나", 10, 1, 0}});
    reopen_ctx();
    r = run_keys("sks ", "dubeolsik", true, 1);
    EXPECT_EQ(r.first, "sks");
    EXPECT_EQ(r.second, -1);
}

TEST_F(StagedCandidateTest, SegmentationIsBoundedDataDrivenAndLatinLayerOnly) {
    /* Absent segmentation rules: whole unrecognised string stays Latin */
    auto r = run_keys("rksktkrhk ", "dubeolsik", true, 1);
    EXPECT_EQ(r.first, "rksktkrhk");
    EXPECT_EQ(r.second, -1);
    const std::string conds =
        "\"conditions\": [\n"
        "   \"any\",\n"
        "   \"final_consonant_present\",\n"
        "   \"final_consonant_absent\",\n"
        "   \"final_consonant_present_not_rieul\",\n"
        "   \"final_consonant_absent_or_rieul\"\n"
        "  ]";
    replace_in_file(root_ / "candidate" / "recognize-rules.json", conds,
                    conds + ",\n  \"segmentation\": {\n"
                    "   \"max_segments\": 2,\n"
                    "   \"min_segment_len\": 1,\n"
                    "   \"min_total_len\": 3,\n"
                    "   \"max_work\": 64\n"
                    "  }");
    reopen_ctx();
    /* 가나사과 = 가나 + 사과; commit keeps the typed reading without a space */
    r = run_keys("rksktkrhk ", "dubeolsik", true, 1);
    EXPECT_EQ(pre(r.first.c_str()), "가나사과");
    EXPECT_EQ(r.second, HUNMIN_LANGUAGE_HANGUL);
    /* two single-syllable words (가각 = 가+각) stay below min_total_len=3:
     * no over-recognition of short intermediate readings like 뚜히 */
    r = run_keys("rkrkr ", "dubeolsik", true, 1);
    EXPECT_EQ(r.first, "rkrkr");
    EXPECT_EQ(r.second, -1);
    /* three pieces exceed max_segments=2 (no recursive segmentation) */
    r = run_keys("rksktkrhkrksk ", "dubeolsik", true, 1);
    EXPECT_EQ(r.first, "rksktkrhkrksk");
    EXPECT_EQ(r.second, -1);
    /* Hangul mode does not segment: a valid Latin user word stays one-sided */
    hunmin_buffered_preedit *l = hunmin_buffered_preedit_new(
        ctx_, "dubeolsik", "us-qwerty", HUNMIN_COMMIT_AT_BOUNDARY);
    ASSERT_NE(l, nullptr);
    ASSERT_TRUE(hunmin_buffered_preedit_set_option(l, "candidate_surface", 1));
    ASSERT_TRUE(hunmin_buffered_preedit_set_option(l, "autoswitch", 1));
    ASSERT_EQ(hunmin_buffered_preedit_add_user_word(l, "rksktkrhk"), 1);
    std::string committed;
    int judged = -1;
    for (const char *q = "rksktkrhk "; *q; q++) {
        hunmin_key_result out{};
        hunmin_buffered_preedit_process_key(l, (unsigned char)*q, 0, &out);
        if (out.commit && *out.commit) committed += out.commit;
        int j = hunmin_buffered_preedit_take_judgement(l);
        if (j >= 0) judged = j;
    }
    EXPECT_EQ(committed, "rksktkrhk");
    EXPECT_EQ(judged, HUNMIN_LANGUAGE_LATIN);
    hunmin_buffered_preedit_free(l);
    /* a bare suffix row cannot be used as a segment (적 + 사과 fails) */
    write_recognize_ko_ends(root_ / "candidate" / "recognize-ko.bin",
                            {{"적", 10, 9, 0}});
    reopen_ctx();
    r = run_keys("wjrtkrhk ", "dubeolsik", true, 1);
    EXPECT_EQ(r.first, "wjrtkrhk");
    EXPECT_EQ(r.second, -1);
}

TEST_F(StagedCandidateTest, BareEndingAloneIsNotRecognizedKorean) {
    write_recognize_ko_one_ending(root_ / "candidate" / "recognize-ko.bin",
                                  "\xED\x96\x89"); /* 행 */
    reopen_ctx();
    hunmin_buffered_preedit *l = hunmin_buffered_preedit_new(
        ctx_, "dubeolsik", "us-qwerty", HUNMIN_COMMIT_AT_BOUNDARY);
    ASSERT_NE(l, nullptr);
    ASSERT_TRUE(hunmin_buffered_preedit_set_option(l, "candidate_surface", 1));
    ASSERT_TRUE(hunmin_buffered_preedit_set_option(l, "autoswitch", 1));
    std::string committed;
    for (const char *q = "god "; *q; q++) {
        hunmin_key_result out{};
        hunmin_buffered_preedit_process_key(l, (unsigned char)*q, 0, &out);
        if (out.commit && *out.commit) committed += out.commit;
    }
    /* god -> 행 on dubeolsik; 행 is only a bare ending row, not a word */
    EXPECT_EQ(committed, "god");
    EXPECT_EQ(hunmin_buffered_preedit_take_judgement(l), HUNMIN_LANGUAGE_LATIN);
    hunmin_buffered_preedit_free(l);
}

TEST_F(StagedCandidateTest, OpencodeFallsBackToCompoundWithoutCommandEntry) {
    hunmin_buffered_preedit *l = hunmin_buffered_preedit_new(
        ctx_, "dubeolsik", "us-qwerty", HUNMIN_COMMIT_AT_BOUNDARY);
    ASSERT_NE(l, nullptr);
    ASSERT_TRUE(hunmin_buffered_preedit_set_option(l, "candidate_surface", 1));
    ASSERT_TRUE(hunmin_buffered_preedit_set_option(l, "autoswitch", 1));
    ASSERT_TRUE(hunmin_buffered_preedit_set_option(l, "candidate_show_exact", 1));
    hunmin_key_result out{};
    ASSERT_EQ(hunmin_buffered_preedit_toggle_language(l, &out), 1);
    type(l, keys_of("opencode"));
    ASSERT_GT(hunmin_buffered_preedit_candidate_refresh(l), 0);
    int i = find_text(l, "opencode");
    ASSERT_NE(i, -1);
    EXPECT_EQ(std::string(hunmin_buffered_preedit_candidate_source_kind(l, i)), "compound");
    hunmin_buffered_preedit_free(l);
}

TEST_F(StagedCandidateTest, NonFiniteShownScoreHasNoConfidence) {
    replace_in_file(root_ / "candidate" / "ranking.json",
                    "\"context\": 1.0", "\"context\": 1e308", true);
    {
        std::ifstream rf(root_ / "candidate" / "ranking.json", std::ios::binary);
        std::string body((std::istreambuf_iterator<char>(rf)), std::istreambuf_iterator<char>());
        ASSERT_NE(body.find("\"context\": 1e308"), std::string::npos);
    }
    reopen_ctx();
    hunmin_buffered_preedit *l = make_layer("dubeolsik", 1);
    ASSERT_NE(l, nullptr);
    ASSERT_TRUE(hunmin_buffered_preedit_set_option(l, "candidate_shown_max", 8));
    ASSERT_TRUE(hunmin_buffered_preedit_set_option(l, "candidate_max", 8));
    type(l, keys_of("rk"));
    ASSERT_GT(hunmin_buffered_preedit_candidate_refresh(l), 0);
    bool saw_nonfinite = false;
    int shown = hunmin_buffered_preedit_candidate_shown_count(l);
    for (int r = 0; r < shown; r++) {
        int ei = hunmin_buffered_preedit_candidate_shown_index(l, r);
        ASSERT_GE(ei, 0);
        if (!std::isfinite(hunmin_buffered_preedit_candidate_score(l, ei))) {
            saw_nonfinite = true;
            EXPECT_TRUE(std::isnan(hunmin_buffered_preedit_candidate_confidence(l, ei)))
                << "non-finite shown score must fail closed (not 100% for one shown)";
        }
    }
    ASSERT_TRUE(saw_nonfinite) << "overflowed ranking weight should yield a non-finite score";
    hunmin_buffered_preedit_free(l);
}

/* ------------------------------------------------ #339 mixed stem+particle */
static int pump_mixed(hunmin_buffered_preedit *l, int per_call = 64) {
    if (!l || !hunmin_buffered_preedit_candidate_mixed_pending(l)) return 0;
    hunmin_mixed_request *req = nullptr;
    if (!hunmin_buffered_preedit_candidate_mixed_request_new(l, &req) || !req)
        return 0;
    int rc = 1;
    for (int i = 0; i < 64 && rc == 1; i++)
        rc = hunmin_buffered_preedit_candidate_mixed_request_compute(req, per_call);
    int committed = 0;
    if (rc == 2) {
        hunmin_mixed_stage *staged = nullptr;
        if (hunmin_buffered_preedit_candidate_mixed_prepare_publish(l, req, &staged) &&
            staged) {
            if (hunmin_buffered_preedit_candidate_mixed_commit_publish(l, staged) != 0)
                committed = 1;
            else
                hunmin_buffered_preedit_candidate_mixed_stage_discard(staged);
        }
    }
    hunmin_buffered_preedit_candidate_mixed_request_release(req);
    return committed;
}

static hunmin_buffered_preedit *make_latin_layer(hunmin_ctx *ctx,
                                                 const char *hangul_layout,
                                                 int autoswitch = 1) {
    hunmin_buffered_preedit *l = hunmin_buffered_preedit_new(
        ctx, hangul_layout, "us-qwerty", HUNMIN_COMMIT_AT_BOUNDARY);
    if (!l) return nullptr;
    hunmin_buffered_preedit_set_option(l, "candidate_surface", 1);
    hunmin_buffered_preedit_set_option(l, "autoswitch", autoswitch);
    hunmin_key_result out{};
    hunmin_buffered_preedit_toggle_language(l, &out);
    return l;
}

static hunmin_buffered_preedit *make_latin_layer_ids(hunmin_ctx *ctx,
                                                      const char *hangul_layout,
                                                      const char *latin_layout,
                                                      int autoswitch = 1) {
    hunmin_buffered_preedit *l = hunmin_buffered_preedit_new(
        ctx, hangul_layout, latin_layout, HUNMIN_COMMIT_AT_BOUNDARY);
    if (!l) return nullptr;
    hunmin_buffered_preedit_set_option(l, "candidate_surface", 1);
    if (!hunmin_buffered_preedit_set_option(l, "autoswitch", autoswitch)) {
        hunmin_buffered_preedit_free(l);
        return nullptr;
    }
    hunmin_key_result out{};
    hunmin_buffered_preedit_toggle_language(l, &out);
    return l;
}

static int find_pre_in(hunmin_buffered_preedit *l, const char *text) {
    int n = hunmin_buffered_preedit_candidate_count(l);
    for (int i = 0; i < n; i++)
        if (pre(hunmin_buffered_preedit_candidate_text(l, i)) == text) return i;
    return -1;
}

static std::string type_latin_literal(hunmin_buffered_preedit *l, const char *keys) {
    std::string committed;
    for (const char *q = keys; *q; q++) {
        hunmin_key_result out{};
        hunmin_buffered_preedit_process_key(l, (unsigned char)*q, 0, &out);
        if (out.commit && *out.commit) committed += pre(out.commit);
    }
    return committed;
}

TEST(AutoswitchCandidateTest, RealDataMixedStemParticleRequiredCases) {
    const char *dir = kRepoData;
    hunmin_ctx *ctx = hunmin_ctx_new(&dir, 1);
    ASSERT_NE(ctx, nullptr);
    const char *layouts[] = {"sin3-p2-basic", "sin3-p2"};
    for (const char *layout : layouts) {
        hunmin_buffered_preedit *l = make_latin_layer(ctx, layout);
        ASSERT_NE(l, nullptr);
        type_latin_literal(l, "samplejgs");
        (void)hunmin_buffered_preedit_candidate_refresh(l);
        ASSERT_GT(pump_mixed(l), 0) << layout;
        int i = find_pre_in(l, "sample은");
        ASSERT_NE(i, -1) << layout;
        EXPECT_EQ(std::string(hunmin_buffered_preedit_candidate_source_kind(l, i)), "mixed");
        EXPECT_EQ(std::string(hunmin_buffered_preedit_candidate_language(l, i)), "latin");
        EXPECT_EQ(hunmin_buffered_preedit_candidate_opposite(l, i), 0);
        EXPECT_EQ(std::string(hunmin_buffered_preedit_candidate_kind(l, i)), "completion");
        EXPECT_EQ(std::string(hunmin_buffered_preedit_candidate_cause(l, i)), "none");
        EXPECT_EQ(hunmin_buffered_preedit_candidate_first_error(l, i), -1);
        EXPECT_EQ(hunmin_buffered_preedit_candidate_guard(l, i) &
                  HUNMIN_CANDIDATE_GUARD_DIST0_FIRST_ENTRY, 0u);
        EXPECT_DOUBLE_EQ(hunmin_buffered_preedit_candidate_feature(l, i, "edit_cost"), 0.0);
        EXPECT_DOUBLE_EQ(hunmin_buffered_preedit_candidate_feature(l, i, "distance0"), 0.0);
        EXPECT_DOUBLE_EQ(hunmin_buffered_preedit_candidate_feature(l, i, "context"), 0.0);
        EXPECT_DOUBLE_EQ(hunmin_buffered_preedit_candidate_feature(l, i, "recent"), 0.0);
        EXPECT_EQ(hunmin_buffered_preedit_candidate_typed_key_count(l), 9);
        hunmin_key_result out{};
        ASSERT_EQ(hunmin_buffered_preedit_candidate_choose(l, i, &out), 1) << layout;
        EXPECT_EQ(pre(out.commit), "sample은 ") << layout;
        EXPECT_EQ(hunmin_buffered_preedit_take_judgement(l), -1);
        EXPECT_EQ(hunmin_buffered_preedit_language(l), HUNMIN_LANGUAGE_LATIN);
        /* Next key stays Latin. */
        out = hunmin_key_result{};
        hunmin_buffered_preedit_process_key(l, 'a', 0, &out);
        EXPECT_EQ(hunmin_buffered_preedit_language(l), HUNMIN_LANGUAGE_LATIN);
        hunmin_buffered_preedit_free(l);
    }
    /* Command stem / symbol-prefixed form sourced through `command`. */
    {
        hunmin_buffered_preedit *l = make_latin_layer(ctx, "sin3-p2-basic");
        ASSERT_NE(l, nullptr);
        type_latin_literal(l, "/quitjgs");
        (void)hunmin_buffered_preedit_candidate_refresh(l);
        ASSERT_GT(pump_mixed(l), 0);
        int i = find_pre_in(l, "/quit은");
        ASSERT_NE(i, -1);
        EXPECT_EQ(std::string(hunmin_buffered_preedit_candidate_source_kind(l, i)), "mixed");
        hunmin_buffered_preedit_free(l);
    }
    /* dubeolsik suffix dms -> 은 (stem go and command /quit avoid the whole
     * Latin compound reading that suppress_when_whole_recognized handles). */
    {
        hunmin_buffered_preedit *l = make_latin_layer(ctx, "dubeolsik");
        ASSERT_NE(l, nullptr);
        type_latin_literal(l, "godms");
        (void)hunmin_buffered_preedit_candidate_refresh(l);
        ASSERT_GT(pump_mixed(l), 0);
        int i = find_pre_in(l, "go은");
        ASSERT_NE(i, -1);
        EXPECT_EQ(std::string(hunmin_buffered_preedit_candidate_source_kind(l, i)), "mixed");
        EXPECT_EQ(std::string(hunmin_buffered_preedit_candidate_language(l, i)), "latin");
        hunmin_buffered_preedit_free(l);
        l = make_latin_layer(ctx, "dubeolsik");
        type_latin_literal(l, "/quitdms");
        (void)hunmin_buffered_preedit_candidate_refresh(l);
        ASSERT_GT(pump_mixed(l), 0);
        ASSERT_NE(find_pre_in(l, "/quit은"), -1);
        hunmin_buffered_preedit_free(l);
    }
    /* Whole-reading recognized guard: `sample` is a recognized dictionary word. */
    {
        hunmin_buffered_preedit *l = make_latin_layer(ctx, "sin3-p2-basic");
        type_latin_literal(l, "sample");
        ASSERT_GT(hunmin_buffered_preedit_candidate_refresh(l), 0);
        (void)pump_mixed(l);
        EXPECT_EQ(find_pre_in(l, "sample은"), -1);
        hunmin_buffered_preedit_free(l);
    }
    /* Candidate-only boundary: space never auto-applies the mixed string. */
    {
        hunmin_buffered_preedit *l = make_latin_layer(ctx, "sin3-p2-basic");
        std::string committed = type_latin_literal(l, "samplejgs");
        hunmin_key_result out{};
        hunmin_buffered_preedit_process_key(l, ' ', 0, &out);
        if (out.commit && *out.commit) committed += pre(out.commit);
        EXPECT_NE(committed.find("samplejgs"), std::string::npos);
        EXPECT_EQ(committed.find("은"), std::string::npos);
        EXPECT_EQ(hunmin_buffered_preedit_take_judgement(l), -1);
        hunmin_buffered_preedit_free(l);
    }
    hunmin_ctx_free(ctx);
}

TEST_F(StagedCandidateTest, MixedDeliveredPrefixSpanAndSelection) {
    write_recognize_ko_ends(root_ / "candidate" / "recognize-ko.bin",
                            {{"은", 35606, 1, 1}});
    enable_mixed_rules();
    reopen_ctx();
    hunmin_buffered_preedit *l = make_latin_layer(ctx_, "sin3-p2-basic");
    ASSERT_NE(l, nullptr);
    type_latin_literal(l, "samplejgs");
    (void)hunmin_buffered_preedit_candidate_refresh(l);
    ASSERT_GT(pump_mixed(l), 0);
    int i = find_pre_in(l, "sample은");
    ASSERT_NE(i, -1);
    EXPECT_EQ(std::string(hunmin_buffered_preedit_candidate_source_kind(l, i)), "mixed");
    hunmin_key_result out{};
    ASSERT_EQ(hunmin_buffered_preedit_candidate_choose(l, i, &out), 1);
    EXPECT_EQ(pre(out.commit), "sample은 ");
    EXPECT_EQ(hunmin_buffered_preedit_take_judgement(l), -1);
    EXPECT_EQ(hunmin_buffered_preedit_language(l), HUNMIN_LANGUAGE_LATIN);
    hunmin_buffered_preedit_free(l);

    /* Delivered prefix `sample`: candidate eligible; choosing returns only the
     * suffix `은` so the client's delivered `sample` survives. */
    l = make_latin_layer(ctx_, "sin3-p2-basic");
    type_latin_literal(l, "sample");
    (void)hunmin_buffered_preedit_take_word(l);
    type_latin_literal(l, "jgs");
    (void)hunmin_buffered_preedit_candidate_refresh(l);
    ASSERT_GT(pump_mixed(l), 0);
    i = find_pre_in(l, "sample은");
    ASSERT_NE(i, -1);
    out = hunmin_key_result{};
    ASSERT_EQ(hunmin_buffered_preedit_candidate_choose(l, i, &out), 1);
    EXPECT_EQ(pre(out.commit), "은 ");
    EXPECT_EQ(hunmin_buffered_preedit_take_judgement(l), -1);
    hunmin_buffered_preedit_free(l);

    /* Delivered prefix `samplej`: mixed text does not start with it, so it is
     * filtered out; a stale choose returns 0. */
    l = make_latin_layer(ctx_, "sin3-p2-basic");
    type_latin_literal(l, "samplej");
    (void)hunmin_buffered_preedit_take_word(l);
    type_latin_literal(l, "gs");
    (void)hunmin_buffered_preedit_candidate_refresh(l);
    (void)pump_mixed(l);
    EXPECT_EQ(find_pre_in(l, "sample은"), -1);
    out = hunmin_key_result{};
    EXPECT_EQ(hunmin_buffered_preedit_candidate_choose(l, 0, &out), 0);
    EXPECT_EQ(hunmin_buffered_preedit_language(l), HUNMIN_LANGUAGE_LATIN);
    hunmin_buffered_preedit_free(l);
}

TEST_F(StagedCandidateTest, MixedParticlePredicateMultiClassAndNegatives) {
    const auto ko_path = root_ / "candidate" / "recognize-ko.bin";
    const auto rules_path = root_ / "candidate" / "recognize-rules.json";
    write_recognize_ko_ends(ko_path, {{"가", 20, 1, 0}, {"가", 50, 6, 0}, {"가", 30, 9, 0}});
    enable_mixed_rules();
    reopen_ctx();
    auto run = [&]() -> std::pair<int, double> {
        hunmin_buffered_preedit *l = make_latin_layer(ctx_, "dubeolsik");
        type_latin_literal(l, "samplerk");
        int n = hunmin_buffered_preedit_candidate_refresh(l);
        (void)pump_mixed(l);
        int idx = find_pre_in(l, "sample가");
        double f = idx >= 0 ? hunmin_buffered_preedit_candidate_feature(l, idx, "frequency")
                            : NAN;
        hunmin_buffered_preedit_free(l);
        (void)n;
        return {idx, f};
    };
    auto r = run();
    ASSERT_GE(r.first, 0) << "nominal mask must match allow=1 particle row";
    EXPECT_NEAR(r.second, std::log(1.0 + std::sqrt(20.0)), 1e-9);
    replace_in_file(rules_path, "\"particle_attachment_classes\": [\"nominal\"]",
                    "\"particle_attachment_classes\": [\"nominal\", \"adverb\"]");
    reopen_ctx();
    r = run();
    ASSERT_GE(r.first, 0) << "M=9 matches allow=1 and allow=9";
    EXPECT_NEAR(r.second, std::log(1.0 + std::sqrt(30.0)), 1e-9);
    replace_in_file(rules_path,
                    "\"particle_attachment_classes\": [\"nominal\", \"adverb\"]",
                    "\"particle_attachment_classes\": [\"nominal\", \"verb\", \"adjective\"]");
    reopen_ctx();
    r = run();
    ASSERT_GE(r.first, 0) << "M=7 matches allow=1 and allow=6";
    EXPECT_NEAR(r.second, std::log(1.0 + std::sqrt(50.0)), 1e-9);
    replace_in_file(rules_path,
                    "\"particle_attachment_classes\": [\"nominal\", \"verb\", \"adjective\"]",
                    "\"particle_attachment_classes\": [\"verb\", \"adjective\"]");
    reopen_ctx();
    r = run();
    ASSERT_GE(r.first, 0) << "M=6 matches allow=6 only";
    EXPECT_NEAR(r.second, std::log(1.0 + std::sqrt(50.0)), 1e-9);
    /* Only allow=9 / only allow=6 with nominal mask: no mixed candidate. */
    replace_in_file(rules_path,
                    "\"particle_attachment_classes\": [\"verb\", \"adjective\"]",
                    "\"particle_attachment_classes\": [\"nominal\"]");
    write_recognize_ko_ends(ko_path, {{"가", 30, 9, 0}});
    reopen_ctx();
    EXPECT_LT(run().first, 0) << "allow=9 suffix row must not match nominal";
    write_recognize_ko_ends(ko_path, {{"가", 50, 6, 0}});
    reopen_ctx();
    EXPECT_LT(run().first, 0) << "allow=6 ending row must not match nominal";
    /* ko_form table entry with the same text is never selected. */
    write_recognize_ko_table(ko_path, {{"가", 999, 1, 1}}, {});
    reopen_ctx();
    EXPECT_LT(run().first, 0) << "ko_form word row must not be used as a particle";
    write_recognize_ko_table(ko_path, {{"가", 999, 1, 1}}, {{"가", 7, 1, 0}});
    reopen_ctx();
    r = run();
    ASSERT_GE(r.first, 0);
    EXPECT_NEAR(r.second, std::log(1.0 + std::sqrt(7.0)), 1e-9)
        << "only ending/particle row count supplies particle_count";
    /* Tie-break: highest count wins (cond ignored for matching). */
    write_recognize_ko_ends(ko_path, {{"가", 5, 1, 0}, {"가", 9, 1, 1}, {"가", 9, 1, 2}});
    reopen_ctx();
    r = run();
    ASSERT_GE(r.first, 0);
    EXPECT_NEAR(r.second, std::log(1.0 + std::sqrt(9.0)), 1e-9);
}

TEST_F(StagedCandidateTest, MixedBoundsSplitsAndFailClosed) {
    const auto ko_path = root_ / "candidate" / "recognize-ko.bin";
    const auto rules_path = root_ / "candidate" / "recognize-rules.json";
    write_recognize_ko_ends(ko_path, {{"가", 10, 1, 0}});
    enable_mixed_rules(2, 1, 12, 2);
    reopen_ctx();
    auto run = [&](const char *keys, const char *want) -> bool {
        hunmin_buffered_preedit *l = make_latin_layer(ctx_, "dubeolsik");
        type_latin_literal(l, keys);
        int n = hunmin_buffered_preedit_candidate_refresh(l);
        (void)pump_mixed(l);
        bool found = find_pre_in(l, want) != -1;
        hunmin_buffered_preedit_free(l);
        (void)n;
        return found;
    };
    /* max_splits=1: only suffix_len=1 evaluated (skipped, incomplete jamo),
     * which still counts, so suffix_len=2 split is never evaluated. */
    EXPECT_FALSE(run("samplerk", "sample가"));
    replace_in_file(rules_path, "\"max_splits\": 1", "\"max_splits\": 2");
    reopen_ctx();
    EXPECT_TRUE(run("samplerk", "sample가")) << "max_splits=2 reaches the suffix_len=2 split";
    /* max_suffix_keys=1 does not evaluate suffix_len=2. */
    replace_in_file(rules_path, "\"max_suffix_keys\": 12", "\"max_suffix_keys\": 1");
    replace_in_file(rules_path, "\"max_splits\": 2", "\"max_splits\": 8");
    reopen_ctx();
    EXPECT_FALSE(run("samplerk", "sample가"));
    replace_in_file(rules_path, "\"max_suffix_keys\": 1", "\"max_suffix_keys\": 12");
    replace_in_file(rules_path, "\"max_splits\": 8", "\"max_splits\": 2");
    reopen_ctx();
    EXPECT_TRUE(run("samplerk", "sample가"));
    /* min_stem_len: sample has 6 characters. */
    replace_in_file(rules_path, "\"min_stem_len\": 2", "\"min_stem_len\": 7");
    reopen_ctx();
    EXPECT_FALSE(run("samplerk", "sample가"));
    replace_in_file(rules_path, "\"min_stem_len\": 7", "\"min_stem_len\": 6");
    reopen_ctx();
    EXPECT_TRUE(run("samplerk", "sample가"));
    /* Malformed mixed object fails closed only for the mixed pool. */
    replace_in_file(rules_path, "\"particle_attachment_classes\": [\"nominal\"]",
                    "\"particle_attachment_classes\": [\"bogus\"]");
    reopen_ctx();
    EXPECT_FALSE(run("samplerk", "sample가"));
    {
        hunmin_buffered_preedit *l = make_latin_layer(ctx_, "sin3-p2-basic");
        type_latin_literal(l, "sample");
        ASSERT_GT(hunmin_buffered_preedit_candidate_refresh(l), 0);
        EXPECT_NE(find_pre_in(l, "sample"), -1)
            << "malformed mixed rules must not disable existing Latin candidates";
        hunmin_buffered_preedit_free(l);
    }
    /* Missing recognize-ko.bin fails closed for mixed without disabling Latin. */
    std::error_code ec;
    std::filesystem::remove(ko_path, ec);
    ASSERT_FALSE(ec);
    reopen_ctx();
    EXPECT_FALSE(run("samplerk", "sample가"));
    /* Existing Korean candidates in the Hangul layer remain available. */
    {
        hunmin_buffered_preedit *l = make_layer("dubeolsik", 1);
        ASSERT_NE(l, nullptr);
        ASSERT_EQ(hunmin_buffered_preedit_candidate_prepare(l), 1);
        type(l, keys_of("rk"));
        ASSERT_GT(hunmin_buffered_preedit_candidate_refresh(l), 0);
        EXPECT_NE(find_text(l, "가나"), -1);
        hunmin_buffered_preedit_free(l);
    }
}

TEST_F(StagedCandidateTest, MixedSourceFilteringDataDriven) {
    const auto ko_path = root_ / "candidate" / "recognize-ko.bin";
    const auto rules_path = root_ / "candidate" / "recognize-rules.json";
    write_recognize_ko_ends(ko_path, {{"은", 100, 1, 1}});
    write_recognize_latin_table(root_ / "candidate" / "recognize-latin.bin",
                                {{"sample", 10, 1}, {"quit", 3, 2}});
    enable_mixed_rules();
    reopen_ctx();
    auto run = [&](const char *keys, const char *want, const char *layout = "sin3-p2-basic")
        -> std::pair<int, double> {
        hunmin_buffered_preedit *l = make_latin_layer(ctx_, layout);
        type_latin_literal(l, keys);
        (void)hunmin_buffered_preedit_candidate_refresh(l);
        (void)pump_mixed(l);
        int idx = find_pre_in(l, want);
        double f = idx >= 0 ? hunmin_buffered_preedit_candidate_feature(l, idx, "frequency")
                            : NAN;
        hunmin_buffered_preedit_free(l);
        return {idx, f};
    };
    auto r = run("/quitjgs", "/quit은");
    ASSERT_GE(r.first, 0);
    EXPECT_NEAR(r.second, std::log(1.0 + std::sqrt(3.0 * 100.0)), 1e-9);
    r = run("samplejgs", "sample은");
    ASSERT_GE(r.first, 0);
    EXPECT_NEAR(r.second, std::log(1.0 + std::sqrt(10.0 * 100.0)), 1e-9);
    replace_in_file(rules_path,
                    "\"stem_sources\": [\"dictionary\", \"command\", \"compound\", \"user\"]",
                    "\"stem_sources\": [\"command\"]");
    reopen_ctx();
    EXPECT_LT(run("samplejgs", "sample은").first, 0)
        << "dictionary stem filtered out by stem_sources";
    EXPECT_GE(run("/quitjgs", "/quit은").first, 0);
    replace_in_file(rules_path, "\"stem_sources\": [\"command\"]",
                    "\"stem_sources\": [\"dictionary\"]");
    reopen_ctx();
    EXPECT_GE(run("samplejgs", "sample은").first, 0);
    EXPECT_LT(run("/quitjgs", "/quit은").first, 0)
        << "command stem filtered out by stem_sources";
    /* user source via the person-owned user dictionary */
    replace_in_file(rules_path, "\"stem_sources\": [\"dictionary\"]",
                    "\"stem_sources\": [\"user\"]");
    reopen_ctx();
    const auto uf = root_ / "user-words.txt";
    {
        std::ofstream f(uf, std::ios::binary | std::ios::trunc);
        f << "myword\n";
    }
    {
        hunmin_buffered_preedit *l = make_latin_layer(ctx_, "sin3-p2-basic");
        ASSERT_EQ(hunmin_buffered_preedit_load_user_words(l, uf.string().c_str()), 1);
        type_latin_literal(l, "mywordjgs");
        (void)hunmin_buffered_preedit_candidate_refresh(l);
        ASSERT_GT(pump_mixed(l), 0);
        int idx = find_pre_in(l, "myword은");
        ASSERT_NE(idx, -1);
        EXPECT_NEAR(hunmin_buffered_preedit_candidate_feature(l, idx, "frequency"),
                    std::log(1.0 + std::sqrt(1.0 * 100.0)), 1e-9);
        hunmin_buffered_preedit_free(l);
    }
    /* compound stem via open+code from the shared dictionary */
    replace_in_file(rules_path, "\"stem_sources\": [\"user\"]",
                    "\"stem_sources\": [\"compound\"]");
    reopen_ctx();
    r = run("opencodejgs", "opencode은");
    EXPECT_GE(r.first, 0) << "compound stem should be accepted when declared";
}

TEST_F(StagedCandidateTest, MixedWeightsWholeSuppressionAndOffIdentity) {
    const auto ko_path = root_ / "candidate" / "recognize-ko.bin";
    const auto rules_path = root_ / "candidate" / "recognize-rules.json";
    write_recognize_ko_ends(ko_path, {{"은", 100, 1, 1}});
    write_recognize_latin_table(root_ / "candidate" / "recognize-latin.bin",
                                {{"dms", 8, 1}, {"sample", 10, 1}});
    enable_mixed_rules();
    reopen_ctx();
    auto score_of = [&](const char *layout, const char *keys, const char *want) -> double {
        hunmin_buffered_preedit *l = make_latin_layer(ctx_, layout);
        type_latin_literal(l, keys);
        (void)hunmin_buffered_preedit_candidate_refresh(l);
        (void)pump_mixed(l);
        int i = find_pre_in(l, want);
        double s = i >= 0 ? hunmin_buffered_preedit_candidate_score(l, i) : NAN;
        hunmin_buffered_preedit_free(l);
        return s;
    };
    double s0 = score_of("sin3-p2-basic", "samplejgs", "sample은");
    ASSERT_TRUE(std::isfinite(s0));
    /* Absent mixed_weight/mixed_bias default to 0.0: score = frequency * b. */
    {
        hunmin_buffered_preedit *l = make_latin_layer(ctx_, "sin3-p2-basic");
        type_latin_literal(l, "samplejgs");
        (void)hunmin_buffered_preedit_candidate_refresh(l);
        (void)pump_mixed(l);
        int i = find_pre_in(l, "sample은");
        ASSERT_GE(i, 0);
        double f = hunmin_buffered_preedit_candidate_feature(l, i, "frequency");
        EXPECT_NEAR(s0, f, 1e-6);
        hunmin_buffered_preedit_free(l);
    }
    set_mixed_weights(5.0, -1.0);
    reopen_ctx();
    double s1 = score_of("sin3-p2-basic", "samplejgs", "sample은");
    ASSERT_TRUE(std::isfinite(s1));
    EXPECT_NEAR(s1 - s0, 4.0, 1e-6) << "mixed_weight + mixed_bias applied";
    /* Whole-reading suppression: sample+dms is recognized as compound when
     * `dms` is a Latin dictionary row; suppress true hides mixed, false shows. */
    EXPECT_TRUE(std::isnan(score_of("dubeolsik", "sampledms", "sample은")));
    replace_in_file(rules_path, "\"suppress_when_whole_recognized\": true",
                    "\"suppress_when_whole_recognized\": false");
    reopen_ctx();
    double s2 = score_of("dubeolsik", "sampledms", "sample은");
    EXPECT_TRUE(std::isfinite(s2)) << "suppress=false emits the mixed candidate";
    /* autoswitch OFF: no mixed candidate, no key log. */
    {
        hunmin_buffered_preedit *l = make_latin_layer(ctx_, "sin3-p2-basic", 0);
        ASSERT_NE(l, nullptr);
        type_latin_literal(l, "samplejgs");
        EXPECT_EQ(hunmin_buffered_preedit_candidate_refresh(l), 0);
        EXPECT_EQ(hunmin_buffered_preedit_candidate_count(l), 0);
        EXPECT_EQ(hunmin_buffered_preedit_candidate_typed_key_count(l), 0);
        hunmin_buffered_preedit_free(l);
    }
}

TEST_F(StagedCandidateTest, MixedSplitFollowsActiveLayoutKeys) {
    /* A scratch layout with key `k` changed from ㅏ to ㅣ changes the suffix
     * reading rk from 가 to 기; the mixed candidate follows the layout data. */
    std::filesystem::create_directories(root_ / "layouts");
    const auto src_layout = std::filesystem::path(kRepoData) / "layouts" / "dubeolsik.json";
    {
        std::ifstream in(src_layout, std::ios::binary);
        std::string txt((std::istreambuf_iterator<char>(in)),
                        std::istreambuf_iterator<char>());
        cJSON *obj = cJSON_Parse(txt.c_str());
        ASSERT_NE(obj, nullptr);
        cJSON *id = cJSON_GetObjectItemCaseSensitive(obj, "id");
        ASSERT_TRUE(cJSON_IsString(id));
        cJSON_ReplaceItemInObjectCaseSensitive(obj, "id", cJSON_CreateString("zz-mixed"));
        cJSON *keys = cJSON_GetObjectItemCaseSensitive(obj, "keys");
        ASSERT_TRUE(cJSON_IsObject(keys));
        cJSON *k = cJSON_GetObjectItemCaseSensitive(keys, "k");
        ASSERT_TRUE(cJSON_IsObject(k));
        cJSON_ReplaceItemInObjectCaseSensitive(k, "shift", cJSON_CreateString("\xE1\x85\xB5"));
        cJSON_ReplaceItemInObjectCaseSensitive(k, "plain", cJSON_CreateString("\xE1\x85\xB5"));
        char *out = cJSON_PrintUnformatted(obj);
        ASSERT_NE(out, nullptr);
        std::ofstream w(root_ / "layouts" / "zz-mixed.json", std::ios::binary | std::ios::trunc);
        w << out;
        cJSON_free(out);
        cJSON_Delete(obj);
    }
    write_recognize_ko_ends(root_ / "candidate" / "recognize-ko.bin",
                            {{"가", 10, 1, 0}, {"기", 44, 1, 0}});
    enable_mixed_rules();
    reopen_ctx();
    hunmin_buffered_preedit *l = make_latin_layer(ctx_, "zz-mixed");
    ASSERT_NE(l, nullptr);
    type_latin_literal(l, "samplerk");
    (void)hunmin_buffered_preedit_candidate_refresh(l);
    ASSERT_GT(pump_mixed(l), 0);
    int gi = find_pre_in(l, "sample기");
    ASSERT_NE(gi, -1) << "layout-derived suffix rk now reads 기";
    EXPECT_EQ(find_pre_in(l, "sample가"), -1);
    EXPECT_NEAR(hunmin_buffered_preedit_candidate_feature(l, gi, "frequency"),
                std::log(1.0 + std::sqrt(1.0 * 44.0)), 1e-9);
    hunmin_buffered_preedit_free(l);
}

TEST_F(StagedCandidateTest, MixedMalformedRankingFieldsFailClosedForMixedOnly) {
    const auto ko_path = root_ / "candidate" / "recognize-ko.bin";
    const auto rules_path = root_ / "candidate" / "recognize-rules.json";
    const auto rk_path = root_ / "candidate" / "ranking.json";
    write_recognize_ko_ends(ko_path, {{"은", 100, 1, 1}});
    enable_mixed_rules();
    set_mixed_weights(0.0, 0.0);
    replace_in_file(rk_path, "\"mixed_weight\": 0.000000", "\"mixed_weight\": \"bad\"", true);
    replace_in_file(rk_path, "\"mixed_bias\": 0.000000", "\"mixed_bias\": \"bad2\"", true);
    reopen_ctx();
    hunmin_buffered_preedit *l = make_latin_layer(ctx_, "sin3-p2-basic");
    ASSERT_NE(l, nullptr);
    ASSERT_TRUE(hunmin_buffered_preedit_set_option(l, "candidate_surface", 0));
    ASSERT_EQ(hunmin_buffered_preedit_candidate_prepare(l), 1)
        << "malformed mixed ranking fields must not fail the ranking/data load";
    int v = 0;
    ASSERT_TRUE(hunmin_buffered_preedit_get_option(l, "autoswitch", &v));
    EXPECT_EQ(v, 1) << "malformed mixed ranking fields leave autoswitch ON";
    type_latin_literal(l, "samplejgs");
    (void)hunmin_buffered_preedit_candidate_refresh(l);
    (void)pump_mixed(l);
    EXPECT_EQ(find_pre_in(l, "sample은"), -1)
        << "malformed mixed ranking fields fail closed for mixed candidates";
    hunmin_buffered_preedit_reset(l);
    type_latin_literal(l, "sample");
    ASSERT_GT(hunmin_buffered_preedit_candidate_refresh(l), 0)
        << "existing Latin candidates remain available";
    EXPECT_NE(find_pre_in(l, "sample"), -1);
    hunmin_buffered_preedit_free(l);
    (void)rules_path;
}

TEST_F(StagedCandidateTest, MixedTieBreakConditionAndAllowObservable) {
    const auto ko_path = root_ / "candidate" / "recognize-ko.bin";
    const auto rules_path = root_ / "candidate" / "recognize-rules.json";
    write_recognize_ko_ends(ko_path, {{"가", 50, 1, 2}, {"가", 50, 1, 0}, {"가", 50, 1, 1}});
    enable_mixed_rules();
    reopen_ctx();
    auto probe = [&]() -> std::tuple<int, double, double> {
        hunmin_buffered_preedit *l = make_latin_layer(ctx_, "dubeolsik");
        type_latin_literal(l, "samplerk");
        (void)hunmin_buffered_preedit_candidate_refresh(l);
        (void)pump_mixed(l);
        int i = find_pre_in(l, "sample가");
        double allow = i >= 0 ? hunmin_buffered_preedit_candidate_feature(l, i, "mixed_row_allow") : NAN;
        double cond = i >= 0 ? hunmin_buffered_preedit_candidate_feature(l, i, "mixed_row_cond") : NAN;
        hunmin_buffered_preedit_free(l);
        return {i, allow, cond};
    };
    auto [i, allow, cond] = probe();
    ASSERT_GE(i, 0);
    EXPECT_EQ(allow, 1.0);
    EXPECT_EQ(cond, 0.0) << "equal count picks the lowest condition id";
    /* Higher count wins over a lower condition id. */
    write_recognize_ko_ends(ko_path, {{"가", 99, 1, 2}, {"가", 50, 1, 0}});
    reopen_ctx();
    std::tie(i, allow, cond) = probe();
    ASSERT_GE(i, 0);
    EXPECT_EQ(cond, 2.0);
    /* Equal count and condition: lowest allow mask wins among matching rows. */
    replace_in_file(rules_path, "\"particle_attachment_classes\": [\"nominal\"]",
                    "\"particle_attachment_classes\": [\"nominal\", \"adverb\"]");
    write_recognize_ko_ends(ko_path, {{"가", 50, 1, 0}, {"가", 50, 9, 0}});
    reopen_ctx();
    std::tie(i, allow, cond) = probe();
    ASSERT_GE(i, 0);
    EXPECT_EQ(cond, 0.0);
    EXPECT_EQ(allow, 1.0) << "equal count/condition picks the lowest allow mask";
}

TEST_F(StagedCandidateTest, MixedWholeReadingGuardLatinAndKoreanNonVacuous) {
    const auto ko_path = root_ / "candidate" / "recognize-ko.bin";
    const auto rules_path = root_ / "candidate" / "recognize-rules.json";
    write_recognize_ko_table(ko_path, {{"해은", 50, 1, 1}}, {{"은", 100, 1, 1}});
    write_recognize_latin_table(root_ / "candidate" / "recognize-latin.bin",
                                {{"dms", 8, 1}, {"go", 10, 1}, {"sample", 10, 1}});
    enable_mixed_rules();
    reopen_ctx();
    auto find = [&](const char *keys, const char *want) -> int {
        hunmin_buffered_preedit *l = make_latin_layer(ctx_, "dubeolsik");
        type_latin_literal(l, keys);
        (void)hunmin_buffered_preedit_candidate_refresh(l);
        (void)pump_mixed(l);
        int i = find_pre_in(l, want);
        hunmin_buffered_preedit_free(l);
        return i;
    };
    /* suppress=true: Latin whole reading `sampledms` is a recognized compound
     * (sample + dms) and Korean whole reading `godms` is recognized `해은`. */
    EXPECT_EQ(find("sampledms", "sample은"), -1);
    EXPECT_EQ(find("godms", "go은"), -1);
    replace_in_file(rules_path, "\"suppress_when_whole_recognized\": true",
                    "\"suppress_when_whole_recognized\": false");
    reopen_ctx();
    /* Non-vacuous: the exact same runs yield the mixed candidate when the
     * whole-reading guard is turned off. */
    EXPECT_NE(find("sampledms", "sample은"), -1);
    EXPECT_NE(find("godms", "go은"), -1);
}

TEST_F(StagedCandidateTest, MixedMergedOrderDedupeLatinOppositeAndWeights) {
    const auto ko_path = root_ / "candidate" / "recognize-ko.bin";
    write_recognize_ko_table(ko_path, {{"해은", 50, 1, 1}}, {{"은", 100, 1, 1}});
    write_recognize_latin_table(root_ / "candidate" / "recognize-latin.bin",
                                {{"go", 10, 1}, {"godmsx", 5, 1}});
    write_scratch_layout(root_, "us-qwerty", "zz-latin-xnoop", {{"x", 0, ""}});
    write_scratch_layout(root_, "dubeolsik", "zz-hangul-xnoop", {{"x", 0, ""}});
    enable_mixed_rules(2, 8, 12, 2, false);
    reopen_ctx();
    struct Snapshot {
        int mixed = -1, latin = -1, korean = -1;
        int occurrences = 0;
        double mixed_score = NAN;
        double allow = NAN, cond = NAN;
    };
    auto run = [&]() -> Snapshot {
        Snapshot sn;
        hunmin_buffered_preedit *l =
            make_latin_layer_ids(ctx_, "zz-hangul-xnoop", "zz-latin-xnoop");
        EXPECT_NE(l, nullptr);
        if (!l) return sn;
        EXPECT_TRUE(hunmin_buffered_preedit_set_option(l, "candidate_max", 16));
        type_latin_literal(l, "goxdms"); /* x is noop on both scratch layouts */
        (void)hunmin_buffered_preedit_candidate_refresh(l);
        EXPECT_GT(pump_mixed(l), 0);
        int n = hunmin_buffered_preedit_candidate_count(l);
        for (int i = 0; i < n; i++) {
            std::string p = pre(hunmin_buffered_preedit_candidate_text(l, i));
            if (p == "go은") {
                sn.occurrences++;
                if (sn.mixed < 0) {
                    sn.mixed = i;
                    sn.mixed_score = hunmin_buffered_preedit_candidate_score(l, i);
                    sn.allow = hunmin_buffered_preedit_candidate_feature(l, i, "mixed_row_allow");
                    sn.cond = hunmin_buffered_preedit_candidate_feature(l, i, "mixed_row_cond");
                }
            } else if (p == "godmsx") {
                sn.latin = i;
            } else if (p == "해은") {
                sn.korean = i;
            }
        }
        hunmin_buffered_preedit_free(l);
        return sn;
    };
    Snapshot a = run();
    ASSERT_GE(a.mixed, 0);
    ASSERT_GE(a.latin, 0) << "same-language Latin prefix completion present";
    ASSERT_GE(a.korean, 0) << "opposite-language Korean candidate present";
    EXPECT_EQ(a.occurrences, 1) << "duplicate-text mixed splits deduplicate to one record";
    EXPECT_EQ(a.allow, 1.0);
    EXPECT_EQ(a.cond, 1.0);
    /* Two valid splits (prefix go+x and go) both yield go은; one survives.
     * Mixed score outranks the Latin completion before the weight change; the
     * opposite Korean entry keeps its existing distance0 precedence. */
    EXPECT_EQ(a.korean, 0);
    EXPECT_LT(a.mixed, a.latin);
    set_mixed_weights(-5.0, -1.0);
    reopen_ctx();
    Snapshot b = run();
    ASSERT_GE(b.mixed, 0);
    ASSERT_GE(b.latin, 0);
    ASSERT_GE(b.korean, 0);
    EXPECT_EQ(b.occurrences, 1);
    EXPECT_NEAR(b.mixed_score - a.mixed_score, -6.0, 1e-6)
        << "mixed_weight + mixed_bias adjust the merged candidate score";
    EXPECT_GT(b.mixed, b.latin) << "negative mixed weight moves the mixed row below Latin completion";
    EXPECT_GT(b.mixed, b.korean) << "negative mixed weight moves the mixed row below opposite Korean";
}

TEST_F(StagedCandidateTest, MixedMaxCandidatesTruncation) {
    const auto ko_path = root_ / "candidate" / "recognize-ko.bin";
    const auto rules_path = root_ / "candidate" / "recognize-rules.json";
    write_recognize_ko_ends(ko_path, {{"가은", 10, 1, 0}, {"은", 20, 1, 0}});
    write_recognize_latin_table(root_ / "candidate" / "recognize-latin.bin",
                                {{"ab", 5, 1}, {"abc", 7, 1}});
    /* literals: c -> 가, d -> 은; dc? `abcd` splits into ab+cd (가은) and
     * abc+d (은) as two valid mixed candidates with different scores. */
    write_scratch_layout(root_, "dubeolsik", "zz-lit",
                         {{"c", 1, "가"}, {"d", 1, "은"}});
    enable_mixed_rules(2, 8, 12, 1, false);
    reopen_ctx();
    auto run = [&](const char *want) -> bool {
        hunmin_buffered_preedit *l = make_latin_layer_ids(ctx_, "zz-lit", "us-qwerty");
        EXPECT_NE(l, nullptr);
        if (!l) return false;
        type_latin_literal(l, "abcd");
        (void)hunmin_buffered_preedit_candidate_refresh(l);
        (void)pump_mixed(l);
        bool found = find_pre_in(l, want) != -1;
        hunmin_buffered_preedit_free(l);
        return found;
    };
    /* max_candidates=1 keeps the higher-scoring abc+은 only. */
    EXPECT_TRUE(run("abc은"));
    EXPECT_FALSE(run("ab가은"));
    replace_in_file(rules_path, "\"max_candidates\": 1", "\"max_candidates\": 2");
    reopen_ctx();
    EXPECT_TRUE(run("abc은"));
    EXPECT_TRUE(run("ab가은"));
}

TEST_F(StagedCandidateTest, MixedWorstCaseN64EvaluatedSplitBounds) {
    const auto ko_path = root_ / "candidate" / "recognize-ko.bin";
    const auto rules_path = root_ / "candidate" / "recognize-rules.json";
    write_recognize_ko_ends(ko_path, {{"은", 100, 1, 1}});
    std::string stem(32, 'a');
    write_recognize_latin_table(root_ / "candidate" / "recognize-latin.bin",
                                {{stem.c_str(), 10, 1}});
    /* Hangul scratch: x noop, d literal 은. The 64-key run is 32 a + 31 x + d;
     * only suffix length 32 replays a complete particle with a recognized
     * prefix (32 a), so it appears only when the 32nd split index is evaluated. */
    write_scratch_layout(root_, "dubeolsik", "zz-hangul-dlit",
                         {{"x", 0, ""}, {"d", 1, "은"}});
    std::string keys = stem + std::string(31, 'x') + "d";
    ASSERT_EQ(keys.size(), (size_t)64);
    enable_mixed_rules(2, 31, 32, 2, false);
    reopen_ctx();
    auto run = [&]() -> int {
        hunmin_buffered_preedit *l =
            make_latin_layer_ids(ctx_, "zz-hangul-dlit", "us-qwerty");
        EXPECT_NE(l, nullptr);
        if (!l) return -1;
        type_latin_literal(l, keys.c_str());
        (void)hunmin_buffered_preedit_candidate_refresh(l);
        (void)pump_mixed(l);
        std::string want = stem + "은";
        int i = find_pre_in(l, want.c_str());
        if (i >= 0) {
            EXPECT_EQ(hunmin_buffered_preedit_candidate_typed_key_count(l), 64);
            EXPECT_EQ(std::string(hunmin_buffered_preedit_candidate_source_kind(l, i)), "mixed");
        }
        hunmin_buffered_preedit_free(l);
        return i;
    };
    EXPECT_EQ(run(), -1) << "max_splits=31 stops before suffix length 32";
    replace_in_file(rules_path, "\"max_splits\": 31", "\"max_splits\": 32");
    reopen_ctx();
    EXPECT_GE(run(), 0) << "max_splits=32 evaluates the 32nd (hard-bound) split index";
}


TEST_F(StagedCandidateTest, AtomicMarkerCompoundAndMixedStemRules) {
    const auto lat_path = root_ / "candidate" / "recognize-latin.bin";
    const auto ko_path = root_ / "candidate" / "recognize-ko.bin";
    write_recognize_ko_ends(ko_path, {{"은", 100, 1, 1}});
    std::vector<LatRow> v2 = {
        {"aws", 518, 3}, {"code", 104, 3}, {"dms", 8, 5},
        {"open", 141, 3}, {"opencode", 103, 7}, {"sample", 12, 1},
    };
    write_recognize_latin_table_v2(lat_path, v2);
    enable_mixed_rules_new();
    reopen_ctx();
    auto probe_nonmixed = [&](const char *keys, const char *want) -> int {
        hunmin_buffered_preedit *l = make_latin_layer(ctx_, "sin3-p2-basic");
        if (!l) return -2;
        type_latin_literal(l, keys);
        (void)hunmin_buffered_preedit_candidate_refresh(l);
        int i = find_pre_in(l, want);
        hunmin_buffered_preedit_free(l);
        return i;
    };
    /* Atomic dms rejects sample+dms compound and aws+dms; exact/prefix remain. */
    EXPECT_EQ(probe_nonmixed("sampledms", "sampledms"), -1);
    EXPECT_EQ(probe_nonmixed("awsdms", "awsdms"), -1);
    EXPECT_NE(probe_nonmixed("dms", "dms"), -1) << "dms exact recognition stays";
    EXPECT_NE(probe_nonmixed("dm", "dms"), -1) << "dm -> dms prefix completion stays";
    EXPECT_NE(probe_nonmixed("aws", "aws"), -1) << "aws remains recognized vocabulary";
    EXPECT_NE(probe_nonmixed("opencode", "opencode"), -1)
        << "opencode exact/command recognition stays";
    /* Mixed stem eligibility ignores the atomic marker: AWS는 remains offered. */
    {
        hunmin_buffered_preedit *l = make_latin_layer(ctx_, "sin3-p2-basic");
        ASSERT_NE(l, nullptr);
        type_latin_literal(l, "awsjgs");
        (void)hunmin_buffered_preedit_candidate_refresh(l);
        ASSERT_GT(pump_mixed(l), 0);
        int i = find_pre_in(l, "aws은");
        ASSERT_NE(i, -1);
        EXPECT_EQ(std::string(hunmin_buffered_preedit_candidate_source_kind(l, i)), "mixed");
        hunmin_buffered_preedit_free(l);
    }
    /* open+code compound remains because both are en-US words; drop opencode row. */
    write_recognize_latin_table_v2(lat_path, {
        {"aws", 518, 3}, {"code", 104, 3}, {"dms", 8, 5},
        {"open", 141, 3}, {"sample", 12, 1},
    });
    reopen_ctx();
    {
        hunmin_buffered_preedit *l = make_latin_layer(ctx_, "sin3-p2-basic");
        ASSERT_NE(l, nullptr);
        type_latin_literal(l, "opencode");
        (void)hunmin_buffered_preedit_candidate_refresh(l);
        int i = find_pre_in(l, "opencode");
        ASSERT_NE(i, -1);
        EXPECT_EQ(std::string(hunmin_buffered_preedit_candidate_source_kind(l, i)),
                  "compound");
        hunmin_buffered_preedit_free(l);
    }
    /* Atomic part with a user-dictionary match still combines via user eligibility. */
    write_recognize_latin_table_v2(lat_path, v2);
    const auto userdict = root_ / "user-atomic.txt";
    {
        std::ofstream f(userdict, std::ios::binary | std::ios::trunc);
        f << "dms\n";
    }
    reopen_ctx();
    {
        hunmin_buffered_preedit *l = make_latin_layer(ctx_, "sin3-p2-basic");
        ASSERT_NE(l, nullptr);
        EXPECT_EQ(hunmin_buffered_preedit_load_user_words(l, userdict.string().c_str()), 1);
        type_latin_literal(l, "sampledms");
        (void)hunmin_buffered_preedit_candidate_refresh(l);
        int i = find_pre_in(l, "sampledms");
        ASSERT_NE(i, -1);
        EXPECT_EQ(std::string(hunmin_buffered_preedit_candidate_source_kind(l, i)),
                  "compound");
        hunmin_buffered_preedit_free(l);
    }
    /* v1 legacy root has no atomic bit: old compound behavior is preserved. */
    write_recognize_latin_table(lat_path, {
        {"aws", 518, 3}, {"code", 104, 3}, {"dms", 8, 1},
        {"open", 141, 3}, {"sample", 12, 1},
    });
    reopen_ctx();
    {
        hunmin_buffered_preedit *l = make_latin_layer(ctx_, "sin3-p2-basic");
        ASSERT_NE(l, nullptr);
        type_latin_literal(l, "sampledms");
        (void)hunmin_buffered_preedit_candidate_refresh(l);
        int i = find_pre_in(l, "sampledms");
        ASSERT_NE(i, -1) << "legacy v1 rows remain combinable";
        EXPECT_EQ(std::string(hunmin_buffered_preedit_candidate_source_kind(l, i)),
                  "compound");
        hunmin_buffered_preedit_free(l);
    }
}

TEST_F(StagedCandidateTest, DeferredMixedCursorPendingPrepareCommit) {
    write_scratch_layout(root_, "dubeolsik", "zz-mix-cursor",
                         {{"x", 0, ""}, {"d", 1, "은"}});
    write_recognize_ko_ends(root_ / "candidate" / "recognize-ko.bin",
                            {{"은", 100, 1, 1}});
    write_recognize_latin_table(root_ / "candidate" / "recognize-latin.bin",
                                {{"sample", 10, 1}});
    enable_mixed_rules_new(2, 8, 12, 2, 3, 4);
    reopen_ctx();
    hunmin_buffered_preedit *l =
        make_latin_layer_ids(ctx_, "zz-mix-cursor", "us-qwerty");
    ASSERT_NE(l, nullptr);
    type_latin_literal(l, "sa");
    (void)hunmin_buffered_preedit_candidate_refresh(l);
    EXPECT_EQ(hunmin_buffered_preedit_candidate_mixed_pending(l), 0)
        << "below min_typed_keys=3 no snapshot";
    /* Valid only at suffix length 6 (5 x noop + d); call 1 evaluates 1..4. */
    type_latin_literal(l, "mplexxxxxd");
    (void)hunmin_buffered_preedit_candidate_refresh(l);
    ASSERT_EQ(hunmin_buffered_preedit_candidate_mixed_pending(l), 1);
    hunmin_mixed_request *req = nullptr;
    ASSERT_EQ(hunmin_buffered_preedit_candidate_mixed_request_new(l, &req), 1);
    ASSERT_NE(req, nullptr);
    EXPECT_EQ(hunmin_buffered_preedit_candidate_mixed_request_compute(req, 64), 1)
        << "per-call budget 4 does not complete 8 splits in call 1";
    EXPECT_EQ(hunmin_buffered_preedit_candidate_mixed_pending(l), 1);
    hunmin_mixed_stage *staged = nullptr;
    EXPECT_EQ(hunmin_buffered_preedit_candidate_mixed_prepare_publish(
                  l, req, &staged), 0)
        << "incomplete request cannot publish; request survives";
    EXPECT_EQ(staged, nullptr);
    EXPECT_EQ(hunmin_buffered_preedit_candidate_mixed_pending(l), 1);
    EXPECT_EQ(hunmin_buffered_preedit_candidate_mixed_request_compute(req, 64), 2)
        << "call 2 resumes at suffix length 5 and completes";
    EXPECT_EQ(hunmin_buffered_preedit_candidate_mixed_pending(l), 1)
        << "completed snapshot pending until commit/abort";
    uint64_t old_gen = hunmin_buffered_preedit_candidate_list_generation(l);
    int old_count = hunmin_buffered_preedit_candidate_count(l);
    ASSERT_EQ(hunmin_buffered_preedit_candidate_mixed_prepare_publish(
                  l, req, &staged), 1);
    ASSERT_NE(staged, nullptr);
    EXPECT_EQ(hunmin_buffered_preedit_candidate_list_generation(l), old_gen)
        << "prepare does not mutate list epoch";
    EXPECT_EQ(hunmin_buffered_preedit_candidate_count(l), old_count);
    int sshown = hunmin_buffered_preedit_candidate_mixed_stage_count(staged);
    int sei = -1;
    for (int r = 0; r < hunmin_buffered_preedit_candidate_mixed_stage_shown_count(staged); r++) {
        int cand = hunmin_buffered_preedit_candidate_mixed_stage_shown_index(staged, r);
        if (cand >= 0 &&
            pre(hunmin_buffered_preedit_candidate_mixed_stage_text(staged, cand)) ==
                "sample은") {
            sei = cand;
            break;
        }
    }
    ASSERT_GE(sei, 0) << "staged list contains the mixed candidate; entries=" << sshown;
    EXPECT_EQ(std::string(hunmin_buffered_preedit_candidate_mixed_stage_source_kind(
                  staged, sei)), "mixed");
    uint64_t new_epoch =
        hunmin_buffered_preedit_candidate_mixed_commit_publish(l, staged);
    EXPECT_NE(new_epoch, 0u);
    EXPECT_NE(new_epoch, old_gen);
    EXPECT_EQ(hunmin_buffered_preedit_candidate_mixed_pending(l), 0);
    EXPECT_EQ(hunmin_buffered_preedit_candidate_list_generation(l), new_epoch);
    int ei = find_pre_in(l, "sample은");
    ASSERT_GE(ei, 0);
    EXPECT_EQ(std::string(hunmin_buffered_preedit_candidate_source_kind(l, ei)),
              "mixed");
    hunmin_buffered_preedit_candidate_mixed_request_release(req);
    hunmin_buffered_preedit_free(l);

    /* cancel and discard clear pending without publishing. */
    l = make_latin_layer_ids(ctx_, "zz-mix-cursor", "us-qwerty");
    ASSERT_NE(l, nullptr);
    type_latin_literal(l, "samplexxxxxd");
    (void)hunmin_buffered_preedit_candidate_refresh(l);
    ASSERT_EQ(hunmin_buffered_preedit_candidate_mixed_pending(l), 1);
    ASSERT_EQ(hunmin_buffered_preedit_candidate_mixed_request_new(l, &req), 1);
    hunmin_buffered_preedit_candidate_mixed_request_cancel(req);
    EXPECT_EQ(hunmin_buffered_preedit_candidate_mixed_request_compute(req, 64), 0);
    EXPECT_EQ(hunmin_buffered_preedit_candidate_mixed_pending(l), 0);
    EXPECT_EQ(hunmin_buffered_preedit_candidate_count(l), 0);
    EXPECT_EQ(hunmin_buffered_preedit_candidate_mixed_prepare_publish(
                  l, req, &staged), 0);
    hunmin_buffered_preedit_candidate_mixed_request_release(req);
    hunmin_buffered_preedit_free(l);

    l = make_latin_layer_ids(ctx_, "zz-mix-cursor", "us-qwerty");
    ASSERT_NE(l, nullptr);
    type_latin_literal(l, "samplexxxxxd");
    (void)hunmin_buffered_preedit_candidate_refresh(l);
    ASSERT_EQ(hunmin_buffered_preedit_candidate_mixed_request_new(l, &req), 1);
    hunmin_buffered_preedit_candidate_mixed_discard(l);
    EXPECT_EQ(hunmin_buffered_preedit_candidate_mixed_pending(l), 0);
    hunmin_buffered_preedit_candidate_mixed_request_release(req);
    hunmin_buffered_preedit_free(l);

    /* max_splits=1 completes after the first evaluated (skipped) index. */
    replace_in_file(root_ / "candidate" / "recognize-rules.json",
                    "\"max_splits\": 8", "\"max_splits\": 1");
    reopen_ctx();
    l = make_latin_layer_ids(ctx_, "zz-mix-cursor", "us-qwerty");
    ASSERT_NE(l, nullptr);
    type_latin_literal(l, "samplexxxxxd");
    (void)hunmin_buffered_preedit_candidate_refresh(l);
    ASSERT_EQ(hunmin_buffered_preedit_candidate_mixed_request_new(l, &req), 1);
    EXPECT_EQ(hunmin_buffered_preedit_candidate_mixed_request_compute(req, 64), 2);
    EXPECT_EQ(hunmin_buffered_preedit_candidate_mixed_prepare_publish(
                  l, req, &staged), 0)
        << "completed-empty request is discarded";
    EXPECT_EQ(hunmin_buffered_preedit_candidate_mixed_pending(l), 0);
    hunmin_buffered_preedit_candidate_mixed_request_release(req);
    hunmin_buffered_preedit_free(l);
}

TEST_F(StagedCandidateTest, LiveUserWordMutationCancelsRequestAndFrozenViewCleansUp) {
    write_scratch_layout(root_, "dubeolsik", "zz-mix-user",
                         {{"x", 0, ""}, {"d", 1, "은"}});
    write_recognize_ko_ends(root_ / "candidate" / "recognize-ko.bin",
                            {{"은", 100, 1, 1}});
    write_recognize_latin_table(root_ / "candidate" / "recognize-latin.bin",
                                {{"sample", 10, 1}});
    enable_mixed_rules_new(2, 8, 12, 2, 3, 4);
    reopen_ctx();
    hunmin_buffered_preedit *l =
        make_latin_layer_ids(ctx_, "zz-mix-user", "us-qwerty");
    ASSERT_NE(l, nullptr);
    type_latin_literal(l, "samplexxxxxd");
    (void)hunmin_buffered_preedit_candidate_refresh(l);
    ASSERT_EQ(hunmin_buffered_preedit_candidate_mixed_pending(l), 1);
    hunmin_mixed_request *req = nullptr;
    ASSERT_EQ(hunmin_buffered_preedit_candidate_mixed_request_new(l, &req), 1);
    ASSERT_NE(req, nullptr);
    /* Mutate the layer user wordset while the request/prepared view is live:
     * hook clears cached view, cancels the installed request, and the retained
     * snapshot remains refcounted/safe until its caller releases it. */
    EXPECT_EQ(hunmin_buffered_preedit_add_user_word(l, "mutateduserword"), 1);
    EXPECT_EQ(hunmin_buffered_preedit_candidate_mixed_pending(l), 0);
    EXPECT_EQ(hunmin_buffered_preedit_candidate_mixed_request_compute(req, 64), 0)
        << "cancelled request does not run against mutated user words";
    hunmin_mixed_stage *staged = nullptr;
    EXPECT_EQ(hunmin_buffered_preedit_candidate_mixed_prepare_publish(
                  l, req, &staged), 0);
    EXPECT_EQ(staged, nullptr);
    hunmin_buffered_preedit_candidate_mixed_request_release(req);

    /* A fresh request after the mutation builds a new frozen view and still
     * publishes the mixed candidate cleanly (no stale cache/ref leak). */
    (void)hunmin_buffered_preedit_candidate_refresh(l);
    ASSERT_EQ(hunmin_buffered_preedit_candidate_mixed_pending(l), 1);
    ASSERT_EQ(hunmin_buffered_preedit_candidate_mixed_request_new(l, &req), 1);
    ASSERT_NE(req, nullptr);
    int rc = 1;
    for (int i = 0; i < 8 && rc == 1; i++)
        rc = hunmin_buffered_preedit_candidate_mixed_request_compute(req, 64);
    EXPECT_EQ(rc, 2);
    ASSERT_EQ(hunmin_buffered_preedit_candidate_mixed_prepare_publish(
                  l, req, &staged), 1);
    ASSERT_NE(staged, nullptr);
    uint64_t epoch =
        hunmin_buffered_preedit_candidate_mixed_commit_publish(l, staged);
    EXPECT_NE(epoch, 0u);
    EXPECT_GE(find_pre_in(l, "sample은"), 0);
    hunmin_buffered_preedit_candidate_mixed_request_release(req);
    hunmin_buffered_preedit_free(l);
}

TEST_F(StagedCandidateTest, RankedCompetitionFloorAndChooseAtStale) {
    write_recognize_ko_ends(root_ / "candidate" / "recognize-ko.bin",
                            {{"은", 100, 1, 1}});
    write_recognize_latin_table(root_ / "candidate" / "recognize-latin.bin",
                                {{"dms", 8, 1}, {"go", 10, 1}, {"sample", 10, 1}});
    enable_mixed_rules_new();
    reopen_ctx();
    auto layer = [&]() { return make_latin_layer(ctx_, "dubeolsik"); };
    /* No blanket suppression: v1 whole compound sampledms and mixed sample은
     * coexist; show_exact=0 hides the guarded exact entry but keeps mixed. */
    hunmin_buffered_preedit *l = layer();
    ASSERT_NE(l, nullptr);
    type_latin_literal(l, "sampledms");
    (void)hunmin_buffered_preedit_candidate_refresh(l);
    ASSERT_GT(pump_mixed(l), 0);
    int mixed_i = find_pre_in(l, "sample은");
    int whole_i = find_pre_in(l, "sampledms");
    ASSERT_GE(mixed_i, 0);
    ASSERT_GE(whole_i, 0);
    ASSERT_TRUE(hunmin_buffered_preedit_set_option(l, "candidate_show_exact", 0));
    bool shown_mixed = false, shown_whole = false;
    for (int r = 0; r < hunmin_buffered_preedit_candidate_shown_count(l); r++) {
        int ei = hunmin_buffered_preedit_candidate_shown_index(l, r);
        if (ei == mixed_i) shown_mixed = true;
        if (ei == whole_i) shown_whole = true;
    }
    EXPECT_TRUE(shown_mixed);
    EXPECT_FALSE(shown_whole) << "show_exact=0 hides the typed exact entry only";
    ASSERT_TRUE(hunmin_buffered_preedit_set_option(l, "candidate_show_exact", 1));
    ASSERT_GT(hunmin_buffered_preedit_candidate_shown_count(l), 0);
    EXPECT_EQ(hunmin_buffered_preedit_candidate_shown_index(l, 0), whole_i)
        << "show_exact=1 keeps exact-first, mixed stays in shown list";
    bool mixed_in_shown = false;
    for (int r = 0; r < hunmin_buffered_preedit_candidate_shown_count(l); r++)
        if (hunmin_buffered_preedit_candidate_shown_index(l, r) == mixed_i)
            mixed_in_shown = true;
    EXPECT_TRUE(mixed_in_shown);
    hunmin_buffered_preedit_free(l);

    /* prepare does not mutate the old list/epoch; stale choose_at fails and
     * leaves the new list unchanged; current epoch selects the mixed row. */
    l = layer();
    ASSERT_NE(l, nullptr);
    type_latin_literal(l, "sampledms");
    (void)hunmin_buffered_preedit_candidate_refresh(l);
    uint64_t old_epoch = hunmin_buffered_preedit_candidate_list_generation(l);
    ASSERT_NE(old_epoch, 0u);
    int old_count = hunmin_buffered_preedit_candidate_count(l);
    hunmin_mixed_request *req = nullptr;
    ASSERT_EQ(hunmin_buffered_preedit_candidate_mixed_request_new(l, &req), 1);
    while (hunmin_buffered_preedit_candidate_mixed_request_compute(req, 64) == 1) {}
    hunmin_mixed_stage *staged = nullptr;
    ASSERT_EQ(hunmin_buffered_preedit_candidate_mixed_prepare_publish(
                  l, req, &staged), 1);
    ASSERT_NE(staged, nullptr);
    EXPECT_EQ(hunmin_buffered_preedit_candidate_list_generation(l), old_epoch);
    EXPECT_EQ(hunmin_buffered_preedit_candidate_count(l), old_count);
    uint64_t new_epoch =
        hunmin_buffered_preedit_candidate_mixed_commit_publish(l, staged);
    ASSERT_NE(new_epoch, 0u);
    ASSERT_NE(new_epoch, old_epoch);
    int new_count = hunmin_buffered_preedit_candidate_count(l);
    hunmin_key_result out{};
    out.consumed = 99;
    EXPECT_EQ(hunmin_buffered_preedit_candidate_choose_at(
                  l, 0, old_epoch, &out), 0);
    EXPECT_EQ(out.consumed, 0);
    EXPECT_EQ(hunmin_buffered_preedit_candidate_count(l), new_count)
        << "stale choose_at changes no list state";
    EXPECT_EQ(hunmin_buffered_preedit_language(l), HUNMIN_LANGUAGE_LATIN);
    int mi = find_pre_in(l, "sample은");
    ASSERT_GE(mi, 0);
    EXPECT_EQ(hunmin_buffered_preedit_candidate_choose_at(
                  l, mi, new_epoch, &out), 1);
    EXPECT_EQ(pre(out.commit), "sample은 ");
    EXPECT_EQ(hunmin_buffered_preedit_take_judgement(l), -1);
    hunmin_buffered_preedit_candidate_mixed_request_release(req);
    hunmin_buffered_preedit_free(l);

    /* mixed_display_min_score above omits mixed only; below retains it. */
    set_mixed_floor(100.0);
    reopen_ctx();
    l = layer();
    ASSERT_NE(l, nullptr);
    type_latin_literal(l, "sampledms");
    (void)hunmin_buffered_preedit_candidate_refresh(l);
    (void)pump_mixed(l);
    EXPECT_EQ(find_pre_in(l, "sample은"), -1) << "above floor hides mixed";
    EXPECT_NE(find_pre_in(l, "sampledms"), -1)
        << "other whole-reading candidate unaffected by floor";
    hunmin_buffered_preedit_free(l);
    replace_in_file(root_ / "candidate" / "ranking.json",
                    "\"mixed_display_min_score\": 100.000000",
                    "\"mixed_display_min_score\": -10.000000", true);
    reopen_ctx();
    l = layer();
    ASSERT_NE(l, nullptr);
    type_latin_literal(l, "sampledms");
    (void)hunmin_buffered_preedit_candidate_refresh(l);
    (void)pump_mixed(l);
    EXPECT_NE(find_pre_in(l, "sample은"), -1) << "below floor retains mixed";
    hunmin_buffered_preedit_free(l);
    /* invalid threshold fails closed for mixed only, existing candidates stay. */
    replace_in_file(root_ / "candidate" / "ranking.json",
                    "\"mixed_display_min_score\": -10.000000",
                    "\"mixed_display_min_score\": \"bad\"", true);
    reopen_ctx();
    l = layer();
    ASSERT_NE(l, nullptr);
    type_latin_literal(l, "sampledms");
    (void)hunmin_buffered_preedit_candidate_refresh(l);
    EXPECT_EQ(hunmin_buffered_preedit_candidate_mixed_pending(l), 0);
    EXPECT_EQ(pump_mixed(l), 0);
    EXPECT_EQ(find_pre_in(l, "sample은"), -1);
    EXPECT_NE(find_pre_in(l, "sampledms"), -1);
    hunmin_buffered_preedit_free(l);
}

TEST(AutoswitchCandidateTest, ChooseAtStaleClearsPriorJudgement) {
    LayerPair p;
    ASSERT_NE(p.l, nullptr);
    p.to_latin();
    p.type("dkssud");
    ASSERT_GT(hunmin_buffered_preedit_candidate_refresh(p.l), 0);
    int i = p.find_pre("안녕");
    ASSERT_NE(i, -1);
    hunmin_key_result out{};
    ASSERT_EQ(hunmin_buffered_preedit_candidate_choose(p.l, i, &out), 1);
    /* choose set a prior pending judgement to Hangul; stale choose_at clears. */
    uint64_t gen = hunmin_buffered_preedit_candidate_list_generation(p.l);
    (void)gen;
    out = hunmin_key_result{};
    EXPECT_EQ(hunmin_buffered_preedit_candidate_choose_at(p.l, 0, 12345u, &out), 0);
    EXPECT_EQ(hunmin_buffered_preedit_take_judgement(p.l), -1)
        << "stale choose_at clears prior pending judgement at entry";
    EXPECT_EQ(out.consumed, 0);
    EXPECT_STREQ(out.commit, "");
    EXPECT_STREQ(out.preedit, "");
}

} // namespace
