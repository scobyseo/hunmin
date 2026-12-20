/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * candidate-model-test.cpp - tier A for FE24 shared candidate model (#456).
 *
 * The fixture is synthetic and lives outside libhunmin/data/candidate/ (B11:
 * no restricted artifact is committed). It is passed as a second search dir to
 * hunmin_ctx_new, the same out-of-tree mechanism the design specifies.
 */
#include <gtest/gtest.h>

#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "libhunmin-test.h"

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

class CandidateTest : public ::testing::Test {
  protected:
    void SetUp() override {
        const char *dirs[2] = {kRepoData, kFixture};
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

TEST_F(CandidateTest, NoCandidateDataFailsClosed) {
    const char *dirs[1] = {kRepoData};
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
    hunmin_buffered_preedit_free(l);
    hunmin_ctx_free(ctx);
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
        const char *dirs[2] = {kRepoData, rootstr.c_str()};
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
        const char *dirs[2] = {kRepoData, rootstr.c_str()};
        ctx_ = hunmin_ctx_new(dirs, 2);
        ASSERT_NE(ctx_, nullptr);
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
    out.consumed = -1;
    EXPECT_EQ(hunmin_buffered_preedit_candidate_choose(l, 0, &out), 1);
    EXPECT_EQ(out.consumed, 1);
    EXPECT_EQ(hunmin_buffered_preedit_process_key(l, 'r', 0, nullptr), 1);
    EXPECT_EQ(hunmin_buffered_preedit_candidate_count(l), 0);
    EXPECT_EQ(hunmin_buffered_preedit_candidate_choose(l, 0, &out), 0);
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
    ASSERT_TRUE(hunmin_buffered_preedit_get_option(l, "candidate_select_key", &v));
    EXPECT_EQ(v, 0);
    EXPECT_FALSE(hunmin_buffered_preedit_set_option(l, "candidate_max", 0));
    EXPECT_FALSE(hunmin_buffered_preedit_set_option(l, "candidate_max", 17));
    EXPECT_FALSE(hunmin_buffered_preedit_set_option(l, "candidate_edit_radius", 2));
    EXPECT_FALSE(hunmin_buffered_preedit_set_option(l, "candidate_surface", 2));
    EXPECT_FALSE(hunmin_buffered_preedit_set_option(l, "candidate_guard_dist0", 2));
    EXPECT_FALSE(hunmin_buffered_preedit_set_option(l, "candidate_select_key", 128));
    EXPECT_FALSE(hunmin_buffered_preedit_set_option(l, "candidate_min_margin_milli", -1));
    EXPECT_TRUE(hunmin_buffered_preedit_set_option(l, "candidate_max", 16));
    EXPECT_TRUE(hunmin_buffered_preedit_get_option(l, "candidate_max", &v));
    EXPECT_EQ(v, 16);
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
    EXPECT_EQ(pre(out.commit), "가나");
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
    EXPECT_EQ(pre(out.commit), "나");
    EXPECT_EQ(std::string(out.preedit), "");
    EXPECT_EQ(std::string(hunmin_buffered_preedit_delivered(l)), out.commit);
    EXPECT_EQ(pre(committed.c_str()) + pre(out.commit), "가나"); /* FE1 equality */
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
    EXPECT_EQ(std::string(out.commit), "");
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
    EXPECT_EQ(pre(out.commit), "나") << "choose never rewrites document text";
    EXPECT_EQ(pre(tw.c_str()) + pre(out.commit), "가나");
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
    EXPECT_EQ(pre(out.commit), "나");
    EXPECT_EQ(pre(committed.c_str()) + pre(out.commit), "가나");
    hunmin_buffered_preedit_free(l);
}

TEST_F(CandidateTest, BackspaceMakesKeyLogUnreliable) {
    hunmin_buffered_preedit *l = make_layer("dubeolsik", 1);
    type(l, keys_of("rk"));
    ASSERT_GT(hunmin_buffered_preedit_candidate_refresh(l), 0);
    hunmin_buffered_preedit_process_key(l, 0x08, 0, nullptr);
    EXPECT_EQ(hunmin_buffered_preedit_candidate_refresh(l), 0);
    hunmin_buffered_preedit_reset(l);
    type(l, keys_of("rk"));
    EXPECT_GT(hunmin_buffered_preedit_candidate_refresh(l), 0) << "new word works after reset";
    hunmin_buffered_preedit_free(l);

    /* declined-layer Backspace pop across a finished syllable also abstains */
    l = make_layer("dubeolsik", 1);
    type(l, keys_of("rks")); /* buffered word 가 + preedit ㄴ */
    hunmin_buffered_preedit_process_key(l, 0x08, 0, nullptr); /* engine deletes ㄴ */
    hunmin_buffered_preedit_process_key(l, 0x08, 0, nullptr); /* layer pops 가? or engine... */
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
    /* default select_key=0: space/selection not claimed */
    EXPECT_EQ(hunmin_buffered_preedit_classify(l, &ev), HUNMIN_KEY_FEED);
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
    const char *dirs[2] = {kRepoData, kFixture};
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
    replace_in_file(rk, "hunmin.candidate-ranking/1", "hunmin.candidate-ranking/999");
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
    replace_in_file(kp, "HMKEY001", "HMKEY999");
    reopen_ctx();
    l = make_layer("dubeolsik", 1);
    EXPECT_EQ(hunmin_buffered_preedit_candidate_prepare(l), 0);
    hunmin_buffered_preedit_free(l);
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

} // namespace
