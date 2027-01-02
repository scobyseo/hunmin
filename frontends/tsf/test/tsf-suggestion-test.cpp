/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * Tier F1 (issue #461): FE24/FE25 TSF candidate suggestion presentation,
 * Hanja/type coexistence, key precedence, FE23 context ring ordering and the
 * FE25 shared record integration (docs/DESIGN-TSF-CANDIDATE.md). The synthetic
 * candidate fixture is staged out-of-tree into a temporary full-data tree so
 * the committed libhunmin/data/candidate artifact (with LICENSE.md/meta.json
 * attribution; AI Hub part of B11 resolved 2026-12-21; raw originals stay out)
 * cannot shadow the synthetic fixture. Missing-candidate cases stage a
 * no-candidate copy of libhunmin/data.
 *
 * Hangul expectations are UTF-8 byte escapes or wide \uXXXX literals (MSVC
 * ANSI-codepage pitfall, docs/ENVIRONMENT.md).
 */
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>
#include <windows.h>

#include "../src/candwindow.h"
#include "../src/utf.h"
#include "mock-tsf-edit.h"
#include "tsf-candidate-fixture.h"

#ifdef HUNMIN_SUGGESTION_RECORD
extern "C" {
#include "../../common/session/hunmin_session.h"
#include "../../common/suggestion/suggestion.h"
#include "../../common/suggestion/suggestion_hook.h"
}
#endif

namespace {

const char *kGana = "\xEA\xB0\x80\xEB\x82\x98"; /* 가나 */
const char *kGada = "\xEA\xB0\x80\xEB\x8B\xA4"; /* 가다 */
const char *kGa = "\xEA\xB0\x80";               /* 가 */
const wchar_t *kGanaW = L"\uAC00\uB098";
const wchar_t *kGadaW = L"\uAC00\uB2E4";

std::string EnvValue(const char *name) {
    char buf[1024] = {0};
    DWORD n = GetEnvironmentVariableA(name, buf, sizeof buf);
    return (n > 0 && n < sizeof buf) ? std::string(buf) : std::string();
}
void RestoreEnv(const char *name, const std::string &v) { _putenv_s(name, v.c_str()); }

struct StagedData {
    std::string dir;
    ~StagedData() {
        if (!dir.empty()) {
            std::error_code ec;
            std::filesystem::remove_all(dir, ec);
        }
    }
};

StagedData &GetStagedData() {
    static StagedData data = [] {
        StagedData d;
        const std::string repoData = HUNMIN_TSF_DATA_DIR;
        const std::string tail = "/libhunmin/data";
        const size_t at = repoData.rfind(tail);
        const std::string root = at == std::string::npos ? repoData : repoData.substr(0, at);
        const std::filesystem::path dest =
            std::filesystem::temp_directory_path() / ("hunmin-tsf-sugdata-" + std::to_string((unsigned long)GetCurrentProcessId()));
        std::error_code ec;
        std::filesystem::remove_all(dest, ec);
        std::filesystem::create_directories(dest, ec);
        std::filesystem::copy(repoData, dest, std::filesystem::copy_options::recursive, ec);
        const std::filesystem::path cand = dest / "candidate";
        std::filesystem::remove_all(cand, ec);
        std::filesystem::copy(root + "/libhunmin/tests/fixtures/candidate/candidate", cand,
                              std::filesystem::copy_options::recursive, ec);
        /* Test-only staging extension: the synthetic fixture's dubeolsik data
         * is on-screen; add an equivalent physical-dubeolsik ranking/error pair
         * in this temporary copy so the declined-feed test can run on dubeolsik
         * (dubeolsik leaves digits unmapped). Nothing in the repository changes. */
        {
            std::ifstream rf((cand / "ranking.json").string(), std::ios::binary);
            std::string body((std::istreambuf_iterator<char>(rf)), std::istreambuf_iterator<char>());
            /* Only the dubeolsik Hangul profiles are copied to physical; the
             * #482 ranking also carries surface-level Latin profiles and
             * replacing those would duplicate the physical Latin entries. */
            const std::string from =
                "\"surface\": \"onscreen\",\n   \"layout\": \"dubeolsik\"";
            const std::string to =
                "\"surface\": \"physical\",\n   \"layout\": \"dubeolsik\"";
            size_t pos = 0;
            while ((pos = body.find(from, pos)) != std::string::npos) {
                body.replace(pos, from.size(), to);
                pos += to.size();
            }
            std::ofstream wf((cand / "ranking.json").string(), std::ios::binary | std::ios::trunc);
            wf.write(body.data(), (std::streamsize)body.size());
            std::error_code ec2;
            std::filesystem::copy_file(cand / "error-onscreen-dubeolsik.json",
                                       cand / "error-physical-dubeolsik.json",
                                       std::filesystem::copy_options::overwrite_existing, ec2);
            std::ifstream ef((cand / "error-physical-dubeolsik.json").string(), std::ios::binary);
            std::string ebody((std::istreambuf_iterator<char>(ef)), std::istreambuf_iterator<char>());
            size_t epos = 0;
            const std::string esurf = "\"surface\": \"onscreen\"";
            const std::string ephys = "\"surface\": \"physical\"";
            while ((epos = ebody.find(esurf, epos)) != std::string::npos) {
                ebody.replace(epos, esurf.size(), ephys);
                epos += ephys.size();
            }
            std::ofstream ewf((cand / "error-physical-dubeolsik.json").string(), std::ios::binary | std::ios::trunc);
            ewf.write(ebody.data(), (std::streamsize)ebody.size());
        }
        d.dir = dest.string();
        return d;
    }();
    return data;
}

StagedData &GetNoCandidateData() {
    static StagedData data = [] {
        StagedData d;
        const std::filesystem::path dest =
            std::filesystem::temp_directory_path() / ("hunmin-tsf-nocand-" + std::to_string((unsigned long)GetCurrentProcessId()));
        std::error_code ec;
        std::filesystem::remove_all(dest, ec);
        std::filesystem::create_directories(dest, ec);
        std::filesystem::copy(HUNMIN_TSF_DATA_DIR, dest,
                              std::filesystem::copy_options::recursive, ec);
        std::filesystem::remove_all(dest / "candidate", ec);
        d.dir = dest.string();
        return d;
    }();
    return data;
}

struct SuggestionTest : public CandidateTest {
    std::filesystem::path localApp_;
    bool interim_ = false;
    tsfmock::MockEditControl ctrl_;
    std::vector<std::pair<std::string, std::string>> savedEnv_;
    static constexpr const char *kEnvNames[] = {
        "LOCALAPPDATA", "HUNMIN_SUGGESTION_ENABLED", "HUNMIN_TSF_CANDIDATE_LAT",
        "HUNMIN_TSF_LOG_DIR", "HUNMIN_TSF_INTERIM", "HUNMIN_TSF_CANDIDATE_DISPLAY_MAX",
        "HUNMIN_TSF_CANDIDATE_MIN_MARGIN_MILLI", "HUNMIN_TSF_CANDIDATE_SELECT_KEY",
        "HUNMIN_TSF_CANDIDATE_SELECT_SHIFT", "HUNMIN_TSF_CANDIDATE_GUARD_SUPPRESS_VALID",
        "HUNMIN_TSF_CANDIDATE_HIDE_EXACT", "HUNMIN_TSF_COMMIT_UNIT", "HUNMIN_TSF_AUTOSWITCH",
        "HUNMIN_USER_DICT", "HUNMIN_TSF_CANDIDATE_SELECT_KEYS",
        "HUNMIN_SUGGESTION_INGEST",
    };

    void SetUp() override {
        for (const char *n : kEnvNames)
            savedEnv_.push_back({n, EnvValue(n)});
        const std::string base = (std::filesystem::temp_directory_path() /
                                  ("hunmin-tsf-sug-" + std::to_string((unsigned long)GetCurrentProcessId()) + "-" +
                                   std::to_string((unsigned long long)GetTickCount64())))
                                     .string();
        localApp_ = base;
        std::error_code ec;
        std::filesystem::create_directories(localApp_, ec);
        _putenv_s("LOCALAPPDATA", localApp_.string().c_str());
        _putenv_s("HUNMIN_SUGGESTION_ENABLED", "1");
        for (size_t i = 5; i < sizeof(kEnvNames) / sizeof(kEnvNames[0]); ++i)
            _putenv_s(kEnvNames[i], "");
        /* These tests read the ring after choose/boundary; use the documented
         * unbound-capture arm so the engine sink does not consume the slots. */
        _putenv_s("HUNMIN_SUGGESTION_INGEST", "0");
        /* Isolate the suite from the user's live registry autoswitch row. */
        _putenv_s("HUNMIN_TSF_AUTOSWITCH", "0");
        _putenv_s("HUNMIN_TSF_CANDIDATE_LAT", "");
        _putenv_s("HUNMIN_TSF_LOG_DIR", "");
#ifdef HUNMIN_SUGGESTION_RECORD
        hunmin_suggestion_frontend_shutdown();
        hunmin_suggestion_frontend_start();
#endif
    }

    void TearDown() override {
        if (svc)
            Teardown();
        ctrl_.Destroy();
#ifdef HUNMIN_SUGGESTION_RECORD
        hunmin_suggestion_frontend_shutdown();
#endif
        std::error_code ec;
        std::filesystem::remove_all(localApp_, ec);
        for (const auto &kv : savedEnv_)
            RestoreEnv(kv.first.c_str(), kv.second);
    }

    void Teardown() {
        ctrl_.Destroy();
        CandidateTest::Teardown();
        interim_ = false;
#ifdef HUNMIN_SUGGESTION_RECORD
        hunmin_suggestion_frontend_shutdown();
        hunmin_suggestion_frontend_start();
        std::error_code ec;
        std::filesystem::remove_all(localApp_ / "hunmin", ec);
#endif
    }

    void BeginSug(const char *layout = "sin3-p2-basic", bool interim = false) {
        interim_ = interim;
        GetStagedData();
        _putenv_s("HUNMIN_DATA_DIR", GetStagedData().dir.c_str());
        _putenv_s("HUNMIN_TSF_HANGUL_LAYOUT", layout);
        _putenv_s("HUNMIN_TSF_LATIN_LAYOUT", "us-qwerty");
        _putenv_s("HUNMIN_TSF_HANJA_KEY", "v1:25:0");
        _putenv_s("HUNMIN_TSF_TOGGLE_KEYS", "v1:21:0");
        _putenv_s("HUNMIN_TSF_INTERIM", interim ? "1" : "");
        if (interim)
            ASSERT_TRUE(ctrl_.Create()) << "interim control not created";
        g_mockKeyState[VK_SHIFT & 0xFF] = 0;
        tsf_test_register_keystate();
        tm = new tsfmock::MockThreadMgr();
        ctx = new tsfmock::MockContext();
        dm = new tsfmock::MockDocumentMgr(ctx);
        ctx->AddRef();
        svc = new CTextService();
        svc->Activate(tm, 1);
        ASSERT_TRUE(tm->keySink) << "Activate did not advise a key sink";
        HunminTsfSnapshot s = svc->Snapshot();
        ASSERT_TRUE(s.ctx && s.layer) << "engine context unavailable";
    }

    void Flush() {
        if (svc)
            svc->FlushPendingDocWrites();
    }

    void Press(WPARAM vk, BOOL *eat = nullptr) {
        Key(vk, eat);
        if (interim_)
            Flush();
    }

    void TypeSug(const char *keys) {
        for (const char *p = keys; *p; ++p)
            Press((WPARAM)toupper((unsigned char)*p));
    }

    double CandidateScoreOf(const char *precomposed) {
        HunminTsfSnapshot s = Snap();
        if (!s.layer)
            return 0.0;
        const int n = hunmin_buffered_preedit_candidate_count(s.layer);
        for (int i = 0; i < n; ++i) {
            if (HunminPrecompose(hunmin_buffered_preedit_candidate_text(s.layer, i)) == precomposed)
                return hunmin_buffered_preedit_candidate_score(s.layer, i);
        }
        return -1.0;
    }

#ifdef HUNMIN_SUGGESTION_RECORD
    struct RingView {
        bool ok = false;
        suggestion_ring_header header{};
        std::vector<hunmin_suggestion_record> records;
    };

    std::string RingDir() const { return localApp_.string() + "\\hunmin"; }

    RingView ReadRing() const {
        RingView v;
        const std::string dir = RingDir();
        uint8_t key[32], kid[8];
        if (suggestion_key_load(dir.c_str(), key) != 0)
            return v;
        suggestion_key_id(key, kid);
        suggestion_ring_file rf;
        if (suggestion_ring_file_open(dir.c_str(), 0, &rf) != 0)
            return v;
        int primary = -1, recovered = 0;
        if (suggestion_ring_load(&rf, kid, &v.header, &primary, &recovered) != 0) {
            suggestion_ring_file_close(&rf);
            return v;
        }
        v.ok = true;
        for (uint64_t seq = 1; seq <= v.header.write_seq; ++seq) {
            const int index = (int)((seq - 1) % SUGGESTION_RING_SLOTS);
            uint8_t slot[SUGGESTION_RING_SLOT_BYTES];
            if (suggestion_ring_file_read_at(&rf, 256ull + (uint64_t)index * 1024ull, slot, sizeof slot) != 0)
                continue;
            hunmin_suggestion_record_v2 rec2{};
            if (suggestion_ring_slot_decode_any(slot, index, kid, &rec2) == 1)
                v.records.push_back(rec2.v1);
        }
        suggestion_ring_file_close(&rf);
        return v;
    }

    std::vector<hunmin_suggestion_record> LatestRound(const RingView &v) const {
        std::vector<hunmin_suggestion_record> out;
        if (v.records.empty())
            return out;
        uint64_t maxSid = 0;
        for (const auto &rec : v.records)
            if (rec.sid > maxSid)
                maxSid = rec.sid;
        for (const auto &rec : v.records)
            if (rec.sid == maxSid)
                out.push_back(rec);
        return out;
    }
    const hunmin_suggestion_record &Latest(const RingView &v) const {
        return v.records.back();
    }

    /* Latest round's record for a shown rank (default 2-entry rounds now
     * include a rank-1 not-chosen row, so selected/settled checks address
     * rank 0 explicitly). */
    const hunmin_suggestion_record *LatestRank(const RingView &v, int rk) const {
        uint64_t maxSid = 0;
        for (const auto &rec : v.records)
            if (rec.sid > maxSid)
                maxSid = rec.sid;
        const hunmin_suggestion_record *found = nullptr;
        for (const auto &rec : v.records)
            if (rec.sid == maxSid && rec.rk == rk)
                found = &rec;
        return found;
    }

    struct RingViewV2 {
        bool ok = false;
        std::vector<hunmin_suggestion_record_v2> records;
    };

    RingViewV2 ReadRingV2() const {
        RingViewV2 v;
        const std::string dir = RingDir();
        uint8_t key[32], kid[8];
        if (suggestion_key_load(dir.c_str(), key) != 0)
            return v;
        suggestion_key_id(key, kid);
        suggestion_ring_file rf;
        if (suggestion_ring_file_open(dir.c_str(), 0, &rf) != 0)
            return v;
        suggestion_ring_header header{};
        int primary = -1, recovered = 0;
        if (suggestion_ring_load(&rf, kid, &header, &primary, &recovered) != 0) {
            suggestion_ring_file_close(&rf);
            return v;
        }
        v.ok = true;
        for (uint64_t seq = 1; seq <= header.write_seq; ++seq) {
            const int index = (int)((seq - 1) % SUGGESTION_RING_SLOTS);
            uint8_t slot[SUGGESTION_RING_SLOT_BYTES];
            if (suggestion_ring_file_read_at(&rf, 256ull + (uint64_t)index * 1024ull, slot, sizeof slot) != 0)
                continue;
            hunmin_suggestion_record_v2 rec{};
            if (suggestion_ring_slot_decode_any(slot, index, kid, &rec) == 1)
                v.records.push_back(rec);
        }
        suggestion_ring_file_close(&rf);
        return v;
    }

    const hunmin_suggestion_record_v2 *LatestKeptV2(const RingViewV2 &v) const {
        if (v.records.empty())
            return nullptr;
        uint64_t maxSid = 0;
        for (const auto &rec : v.records)
            if (rec.v1.sid > maxSid)
                maxSid = rec.v1.sid;
        for (const auto &rec : v.records)
            if (rec.v1.sid == maxSid && strcmp(rec.v1.oc, "kept") == 0)
                return &rec;
        return nullptr;
    }

    const hunmin_suggestion_record_v2 *LatestV2(const RingViewV2 &v) const {
        if (v.records.empty())
            return nullptr;
        uint64_t maxSeq = 0;
        const hunmin_suggestion_record_v2 *found = nullptr;
        for (const auto &rec : v.records)
            if (rec.v1.seq >= maxSeq) {
                maxSeq = rec.v1.seq;
                found = &rec;
            }
        return found;
    }

    std::string RingBytes() const {
        std::ifstream f(RingDir() + "\\suggestion-ring", std::ios::binary);
        if (!f.good())
            return {};
        return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    }
#endif
};

/* 1. Physical completion presentation on the existing surface; separate Hanja
 * state; no insert/composition change until chosen; engine vs shown count. */
TEST_F(SuggestionTest, CompletionPresentedWithoutChangingComposition) {
    BeginSug("sin3-p2-basic");
    EXPECT_FALSE(Snap().suggestActive);
    TypeSug("k");
    HunminTsfSnapshot s = Snap();
    ASSERT_TRUE(s.suggestActive);
    EXPECT_FALSE(s.candActive) << "suggestion state separate from Hanja candActive";
    EXPECT_EQ(s.suggestEngineCount, 5);
    EXPECT_EQ(s.suggestShownCount, 2) << "#308 trial provisional default shows 2";
    EXPECT_EQ(s.suggestText, kGana);
    ASSERT_EQ(s.suggestConfidencePct.size(), (size_t)2);
    for (int pct : s.suggestConfidencePct) {
        EXPECT_GE(pct, 0);
        EXPECT_LE(pct, 100);
    }
    ASSERT_EQ(s.suggestDisplayRows.size(), (size_t)2);
    for (const auto &line : s.suggestDisplayRows)
        EXPECT_NE(line.find(L'%'), std::wstring::npos) << "display row lacks confidence";
    EXPECT_EQ(s.suggestKind, "completion");
    EXPECT_EQ(s.suggestCause, "none");
    EXPECT_TRUE(s.suggestMarginValid);
    EXPECT_FALSE(s.suggestMarginInfinite);
    EXPECT_GT(s.suggestMarginMilli, 0.0);
    EXPECT_EQ(ctx->compositionEnds, 0) << "no delivery until chosen";
    EXPECT_EQ(utf8(ctx->compositionText), std::string("\xE3\x84\xB1")); /* ㄱ */
    EXPECT_TRUE(ctx->insertions.empty());
#ifdef HUNMIN_SUGGESTION_RECORD
    RingView r = ReadRing();
    ASSERT_TRUE(r.ok);
    ASSERT_EQ(r.records.size(), (size_t)2);
    for (const auto &rec : r.records) {
        EXPECT_STREQ("pending", rec.oc);
        EXPECT_STREQ("completion", rec.ok);
        EXPECT_STREQ("none", rec.cause);
        EXPECT_EQ(rec.ew, 0);
        EXPECT_EQ(rec.ei, 255);
        EXPECT_STREQ("none", rec.ep);
    }
#endif
    Teardown();
}

TEST_F(SuggestionTest, DisplayMaxHideExactAndMarginSuppression) {
    _putenv_s("HUNMIN_TSF_CANDIDATE_MIN_MARGIN_MILLI", "0");
    _putenv_s("HUNMIN_TSF_CANDIDATE_DISPLAY_MAX", "3");
    BeginSug("sin3-p2-basic");
    TypeSug("kf"); /* typed 가: engine guard moves exact 가 to row 0 */
    HunminTsfSnapshot s = Snap();
    ASSERT_TRUE(s.suggestActive);
    EXPECT_EQ(s.suggestEngineCount, 5);
    EXPECT_EQ(s.suggestShownCount, 3);
    ASSERT_EQ(s.suggestRows.size(), (size_t)3);
    EXPECT_NE(s.suggestRows[0], std::string(kGa)) << "exact typed entry hidden by default";
    EXPECT_EQ(s.suggestRows[0], std::string(kGana));
    EXPECT_EQ(s.suggestText, kGana);
    EXPECT_EQ(s.suggestRows[1], std::string(kGada));
    Teardown();

    _putenv_s("HUNMIN_TSF_CANDIDATE_DISPLAY_MAX", "1");
    _putenv_s("HUNMIN_TSF_CANDIDATE_HIDE_EXACT", "0");
    BeginSug("sin3-p2-basic");
    TypeSug("kf");
    s = Snap();
    ASSERT_TRUE(s.suggestActive);
    EXPECT_EQ(s.suggestShownCount, 1);
    EXPECT_EQ(s.suggestText, kGa) << "hide_exact=0 shows the exact typed word";
    ASSERT_EQ(s.suggestConfidencePct.size(), (size_t)1);
    EXPECT_EQ(s.suggestConfidencePct[0], 100) << "single shown candidate is 100% under relative-shown-softmax-v2";
    ASSERT_EQ(s.suggestDisplayRows.size(), (size_t)1);
    EXPECT_NE(s.suggestDisplayRows[0].find(L"100%"), std::wstring::npos);
#ifdef HUNMIN_SUGGESTION_RECORD
    RingView r = ReadRing();
    ASSERT_TRUE(r.ok);
    std::vector<hunmin_suggestion_record> lr = LatestRound(r);
    ASSERT_EQ(lr.size(), (size_t)1);
    EXPECT_TRUE(lr[0].gm & 0x0001u);
#endif
    Teardown();

    _putenv_s("HUNMIN_TSF_CANDIDATE_HIDE_EXACT", "1");
    _putenv_s("HUNMIN_TSF_CANDIDATE_MIN_MARGIN_MILLI", "5000");
    BeginSug("sin3-p2-basic");
    TypeSug("kfh"); /* margin ~3.65 < 5.0 */
    s = Snap();
    EXPECT_FALSE(s.suggestActive);
    EXPECT_EQ(s.suggestEngineCount, 0);
    EXPECT_FALSE(s.suggestMarginValid);
#ifdef HUNMIN_SUGGESTION_RECORD
    EXPECT_FALSE(ReadRing().ok) << "suppressed refresh writes no record";
#endif
    Teardown();
}

/* 2. Typo correction record mapping and choose -> kept/delivery. */
TEST_F(SuggestionTest, TypoCorrectionMappingAndChooseKeepsRecord) {
    BeginSug("sin3-p2-basic");
    TypeSug("kfhf"); /* typed 가나 (exact hidden) -> correction 가다 */
    HunminTsfSnapshot s = Snap();
    ASSERT_TRUE(s.suggestActive);
    EXPECT_EQ(s.suggestKind, "correction");
    EXPECT_EQ(s.suggestCause, "substitution");
#ifdef HUNMIN_SUGGESTION_RECORD
    RingView r = ReadRing();
    ASSERT_TRUE(r.ok);
    const hunmin_suggestion_record &rec = Latest(r);
    EXPECT_STREQ("tsf", rec.fe);
    EXPECT_STREQ("physical", rec.sf);
    EXPECT_STREQ("sin3-p2-basic", rec.lay);
    EXPECT_STREQ("hangul", rec.mode);
    EXPECT_STREQ("typo", rec.ok);
    EXPECT_STREQ("physical-neighbour", rec.cause);
    EXPECT_STREQ("key", rec.eu);
    EXPECT_EQ(rec.ei, 2);
    EXPECT_EQ(rec.ew, 4);
    EXPECT_STREQ("middle", rec.ep);
    EXPECT_EQ(rec.ed, 1);
    EXPECT_EQ(rec.gm, 0x0001);
    EXPECT_TRUE(rec.fm & 0x0001u);
    EXPECT_TRUE(rec.fm & 0x0004u);
    EXPECT_TRUE(rec.fm & 0x0008u);
    EXPECT_EQ(rec.mr, 0xFFFFFFFFu);
    EXPECT_EQ(rec.kr, 0xFFFFFFFFu);
    EXPECT_TRUE(rec.has_kh == 0);
    EXPECT_GT(rec.lat, 0u);
    EXPECT_GT(rec.wt, 0u);
    uint8_t key[32];
    ASSERT_EQ(0, suggestion_key_load(RingDir().c_str(), key));
    char expected_th[33];
    suggestion_hash_prefix(key, kGana, expected_th); /* whole typed word 가나, NF once */
    EXPECT_STREQ(expected_th, rec.th);
#endif
    Teardown();
}

TEST_F(SuggestionTest, ChooseDeliversCorrectedWordAndSettlesKept) {
    BeginSug("sin3-p2-basic");
    TypeSug("kfhf");
    ASSERT_TRUE(Snap().suggestActive);
#ifdef HUNMIN_SUGGESTION_RECORD
    ASSERT_FALSE(ReadRing().records.empty());
#endif
    ASSERT_TRUE(svc->ChooseSuggestionAt(ctx, 0));
    EXPECT_EQ(utf8(ctx->compositionText), std::string(kGada) + " ");
    EXPECT_FALSE(Snap().suggestActive);
    EXPECT_EQ(ctx->compositionEnds, 1);
#ifdef HUNMIN_SUGGESTION_RECORD
    RingView r = ReadRing();
    ASSERT_TRUE(r.ok);
    const hunmin_suggestion_record *rank0 = LatestRank(r, 0);
    ASSERT_NE(rank0, nullptr);
    EXPECT_STREQ("kept", rank0->oc);
    EXPECT_TRUE(rank0->has_sd);
    EXPECT_NE(rank0->dt, UINT64_MAX);
    EXPECT_FALSE(rank0->has_fh) << "selected kept carries no final-word hash";
    uint64_t maxSid = 0;
    for (const auto &row : r.records)
        if (row.sid > maxSid) maxSid = row.sid;
    for (const auto &row : r.records) {
        if (row.sid != maxSid || row.rk == 0) continue;
        EXPECT_STREQ("not-chosen", row.oc);
        EXPECT_FALSE(row.has_sd);
        EXPECT_FALSE(row.has_fh);
    }
#endif
    Teardown();
}

/* #515: a space boundary commits the buffered word once. A following declined
 * clean-empty BackSpace is pass-through and must not write/repeat the word in
 * the native/word-unit path (default) or the legacy interim path. */
TEST_F(SuggestionTest, DeclinedBackspaceAfterBoundaryDoesNotRepeatWord) {
    BeginSug("sin3-p2-basic");
    ASSERT_FALSE(interim_) << "native word-unit delivery is the default";
    TypeSug("kf");
    ASSERT_TRUE(ctx->compositionActive);
    const int endsBefore = ctx->compositionEnds;
    Press(VK_SPACE);
    EXPECT_EQ(ctx->compositionEnds, endsBefore + 1) << "space commits the word once";
    EXPECT_FALSE(ctx->compositionActive);
    const std::wstring docAfterCommit = ctx->doc;
    const int endsAfterCommit = ctx->compositionEnds;
    const size_t insertsAfterCommit = ctx->insertions.size();
    BOOL eat = TRUE;
    Press(VK_BACK, &eat);
    EXPECT_FALSE(eat) << "declined clean-empty BackSpace passes to the client";
    EXPECT_EQ(ctx->compositionEnds, endsAfterCommit) << "no second commit/composition end";
    EXPECT_EQ(ctx->insertions.size(), insertsAfterCommit) << "no extra insert";
    EXPECT_EQ(ctx->doc, docAfterCommit) << "no repeated word written";
    eat = TRUE;
    Press(VK_BACK, &eat);
    EXPECT_FALSE(eat);
    EXPECT_EQ(ctx->compositionEnds, endsAfterCommit);
    EXPECT_EQ(ctx->insertions.size(), insertsAfterCommit);
    EXPECT_EQ(ctx->doc, docAfterCommit);
    Teardown();

    BeginSug("sin3-p2-basic", true);
    TypeSug("kf");
    Press(VK_SPACE);
    const std::wstring docAfterDrain = ctrl_.doc();
    const size_t writesAfterDrain = ctrl_.writeCount();
    eat = TRUE;
    Press(VK_BACK, &eat);
    EXPECT_FALSE(eat) << "interim declined BackSpace passes to the client";
    EXPECT_EQ(ctrl_.doc(), docAfterDrain) << "interim BackSpace must not repeat the word";
    EXPECT_EQ(ctrl_.writeCount(), writesAfterDrain);
    Press(VK_BACK, &eat);
    EXPECT_FALSE(eat);
    EXPECT_EQ(ctrl_.doc(), docAfterDrain);
    EXPECT_EQ(ctrl_.writeCount(), writesAfterDrain);
    Teardown();
}

/* 3. Selection keys: default F1/F2 for displayed ranks 0/1; Space/Enter/
 * arrows and digits are unclaimed by default (no digit/Space stealing). */
TEST_F(SuggestionTest, DefaultSelectKeyLeavesPassageKeysUnclaimed) {
    BeginSug("sin3-p2-basic");
    TypeSug("kfh");
    ASSERT_TRUE(Snap().suggestActive);
    BOOL testEat = TRUE, downEat = TRUE;
    TestKey(VK_SPACE, &testEat);
    EXPECT_FALSE(testEat) << "default selection bindings do not claim Space";
    EXPECT_FALSE(Snap().suggestActive) << "space boundary hides/settles the suggestion";
#ifdef HUNMIN_SUGGESTION_RECORD
    RingView r = ReadRing();
    ASSERT_TRUE(r.ok);
    EXPECT_STREQ("dismissed", Latest(r).oc);
#endif
    Key(VK_SPACE, &downEat);
    EXPECT_FALSE(downEat);
    Teardown();

    BeginSug("sin3-p2-basic");
    TypeSug("kfh");
    ASSERT_TRUE(Snap().suggestActive);
    {
        hunmin_key_event ev{};
        ev.candidates_open = 1;
        for (const char *c = "12 ;"; *c; ++c) {
            ev.id = HUNMIN_KEY_TEXT;
            ev.base = (uint32_t)(unsigned char)*c;
            EXPECT_NE(hunmin_buffered_preedit_classify(Snap().layer, &ev),
                      HUNMIN_KEY_CANDIDATE_SELECT)
                << "default does not claim digit/space/punctuation '" << *c << "'";
        }
    }
    testEat = TRUE;
    TestKey(VK_RETURN, &testEat);
    EXPECT_FALSE(testEat) << "default selection bindings do not claim Enter";
    testEat = TRUE;
    TestKey(VK_DOWN, &testEat);
    EXPECT_FALSE(testEat) << "default selection bindings do not claim arrows";
    Teardown();
}

TEST_F(SuggestionTest, DefaultF1F2SelectDisplayedRanks) {
    BeginSug("sin3-p2-basic");
    TypeSug("kf");
    ASSERT_TRUE(Snap().suggestActive);
    ASSERT_GE(Snap().suggestShownCount, 2);
    BOOL testEat = FALSE, downEat = FALSE;
    TestKey(VK_F1, &testEat);
    EXPECT_TRUE(testEat) << "default F1 selects displayed rank 0";
    Key(VK_F1, &downEat);
    EXPECT_TRUE(downEat);
    EXPECT_EQ(utf8(ctx->compositionText), std::string(kGana) + " ")
        << "F1 commits displayed rank 0";
    EXPECT_FALSE(Snap().suggestActive);
    Teardown();

    BeginSug("sin3-p2-basic");
    TypeSug("kf");
    ASSERT_TRUE(Snap().suggestActive);
    ASSERT_GE(Snap().suggestShownCount, 2);
    testEat = FALSE;
    downEat = FALSE;
    TestKey(VK_F2, &testEat);
    EXPECT_TRUE(testEat) << "default F2 selects displayed rank 1";
    Key(VK_F2, &downEat);
    EXPECT_TRUE(downEat);
    EXPECT_EQ(utf8(ctx->compositionText), std::string(kGada) + " ")
        << "F2 commits displayed rank 1";
    EXPECT_FALSE(Snap().suggestActive);
    Teardown();
}

TEST_F(SuggestionTest, ConfiguredSelectionKeyListSelectsDigitAndSpace) {
    _putenv_s("HUNMIN_TSF_CANDIDATE_SELECT_KEYS", "U+0031,U+0020,,,,,,");
    BeginSug("sin3-p2-basic");
    TypeSug("kf");
    ASSERT_TRUE(Snap().suggestActive);
    ASSERT_GE(Snap().suggestShownCount, 2);
    BOOL testEat = FALSE, downEat = FALSE;
    TestKey('1', &testEat);
    EXPECT_TRUE(testEat) << "configured digit 1 selects rank 0";
    Key('1', &downEat);
    EXPECT_TRUE(downEat);
    EXPECT_EQ(utf8(ctx->compositionText), std::string(kGana) + " ");
    EXPECT_FALSE(Snap().suggestActive);
    Teardown();

    _putenv_s("HUNMIN_TSF_CANDIDATE_SELECT_KEYS", "U+0031,U+0020,,,,,,");
    BeginSug("sin3-p2-basic");
    TypeSug("kf");
    ASSERT_TRUE(Snap().suggestActive);
    testEat = FALSE;
    downEat = FALSE;
    TestKey(VK_SPACE, &testEat);
    EXPECT_TRUE(testEat) << "configured Space selects rank 1";
    Key(VK_SPACE, &downEat);
    EXPECT_TRUE(downEat);
    EXPECT_EQ(utf8(ctx->compositionText), std::string(kGada) + " ");
    EXPECT_FALSE(Snap().suggestActive);
    Teardown();

    /* Invalid list fails closed to default F1/F2, never a claimed digit. */
    _putenv_s("HUNMIN_TSF_CANDIDATE_SELECT_KEYS", "F1,F1,,,,,,");
    BeginSug("sin3-p2-basic");
    TypeSug("kf");
    ASSERT_TRUE(Snap().suggestActive);
    {
        hunmin_key_event ev{};
        ev.id = HUNMIN_KEY_TEXT;
        ev.base = '1';
        ev.candidates_open = 1;
        EXPECT_NE(hunmin_buffered_preedit_classify(Snap().layer, &ev),
                  HUNMIN_KEY_CANDIDATE_SELECT)
            << "invalid list falls back to default, digit unclaimed";
    }
    Teardown();
}

TEST_F(SuggestionTest, LegacyCursorEnvStillWorksAndNamedFGuardIgnoresBase) {
    /* Deprecated internal/test compatibility cursor binding. */
    _putenv_s("HUNMIN_TSF_CANDIDATE_SELECT_KEY", "112"); /* 'p' */
    BeginSug("sin3-p2-basic");
    TypeSug("kf");
    ASSERT_TRUE(Snap().suggestActive);
    /* Unbind the default rank bindings to isolate the legacy cursor path. */
    ASSERT_TRUE(hunmin_buffered_preedit_set_option(Snap().layer, "candidate_select_key_0", 0));
    ASSERT_TRUE(hunmin_buffered_preedit_set_option(Snap().layer, "candidate_select_key_1", 0));
    {
        hunmin_key_event ev{};
        ev.id = HUNMIN_KEY_F1;
        ev.base = 'p'; /* named F1 id guard: legacy binding must not match */
        ev.candidates_open = 1;
        int sr = -9;
        EXPECT_EQ(hunmin_buffered_preedit_candidate_select_target(Snap().layer, &ev, &sr), -1);
        ev.id = HUNMIN_KEY_TEXT;
        EXPECT_EQ(hunmin_buffered_preedit_candidate_select_target(Snap().layer, &ev, &sr),
                  HUNMIN_CANDIDATE_SELECT_CURSOR);
    }
    /* F1 has base 0 (MakeKeyEvent) and id named; unclaimed as passage key. */
    BOOL testEat = TRUE;
    TestKey(VK_F1, &testEat);
    EXPECT_FALSE(testEat) << "legacy cursor binding does not claim named F1";
    /* Re-open the suggestion and verify the legacy character key selects. */
    hunmin_buffered_preedit_reset(Snap().layer);
    TypeSug("kf");
    ASSERT_TRUE(Snap().suggestActive);
    testEat = FALSE;
    TestKey('P', &testEat);
    EXPECT_TRUE(testEat) << "legacy cursor binding claims its character";
    Teardown();
}

TEST_F(SuggestionTest, ConfiguredSelectKeyChoosesAndStaleChooseDoesNotSettle) {
    _putenv_s("HUNMIN_TSF_CANDIDATE_SELECT_KEY", "120"); /* 'x' */
    BeginSug("sin3-p2-basic");
    TypeSug("kfh");
    ASSERT_TRUE(Snap().suggestActive);
    BOOL testEat = FALSE, downEat = FALSE;
    TestKey('X', &testEat);
    EXPECT_TRUE(testEat) << "configured selection key claimed in test phase";
    Key('X', &downEat);
    EXPECT_TRUE(downEat) << "configured selection key claimed in down phase";
    EXPECT_EQ(utf8(ctx->compositionText), std::string(kGana) + " ");
    EXPECT_FALSE(Snap().suggestActive);
#ifdef HUNMIN_SUGGESTION_RECORD
    RingView r = ReadRing();
    ASSERT_TRUE(r.ok);
    const hunmin_suggestion_record *rank0 = LatestRank(r, 0);
    ASSERT_NE(rank0, nullptr);
    EXPECT_STREQ("kept", rank0->oc);
#endif
    Teardown();

    /* Configured normally-passage key (Space) selects row 0. */
    _putenv_s("HUNMIN_TSF_CANDIDATE_SELECT_KEY", "32");
    BeginSug("sin3-p2-basic");
    TypeSug("kfh");
    ASSERT_TRUE(Snap().suggestActive);
    testEat = FALSE;
    downEat = FALSE;
    Key(VK_SPACE, &downEat);
    EXPECT_TRUE(downEat) << "configured Space select key consumes";
    EXPECT_EQ(utf8(ctx->compositionText), std::string(kGana) + " ");
    Teardown();

    /* Stale choose: invalidate the engine list behind an active suggestion;
     * choose returns 0 => no select/settle/delivery, stale counter increments. */
    _putenv_s("HUNMIN_TSF_CANDIDATE_SELECT_KEY", "0");
    BeginSug("sin3-p2-basic");
    TypeSug("kfh");
    ASSERT_TRUE(Snap().suggestActive);
    HunminTsfSnapshot before = Snap();
    ASSERT_TRUE(hunmin_buffered_preedit_set_option(before.layer, "candidate_max", 4));
    EXPECT_FALSE(svc->ChooseSuggestionAt(ctx, 0)) << "stale choose returns false";
    EXPECT_EQ(Snap().suggestStaleChoose, 1u);
    EXPECT_FALSE(Snap().suggestActive);
    EXPECT_FALSE(ctx->compositionEnds > 0) << "stale choose must not deliver";
#ifdef HUNMIN_SUGGESTION_RECORD
    RingView rStale = ReadRing();
    ASSERT_TRUE(rStale.ok);
    const hunmin_suggestion_record &staleRec = Latest(rStale);
    EXPECT_STREQ("pending", staleRec.oc) << "stale choose does not select/settle";
    EXPECT_FALSE(staleRec.has_sd);
#endif
    Teardown();
}

TEST_F(SuggestionTest, StaleSelectStillDeliversChosenText) {
#ifdef HUNMIN_SUGGESTION_RECORD
    BeginSug("sin3-p2-basic");
    TypeSug("kfh");
    ASSERT_TRUE(Snap().suggestActive);
    hunmin_suggestion_session *os = hunmin_suggestion_frontend_session();
    ASSERT_NE(nullptr, os);
    ASSERT_EQ(0, hunmin_suggestion_session_reset(os)); /* record now stale */
    EXPECT_TRUE(svc->ChooseSuggestionAt(ctx, 0)) << "choose succeeds; delivery still happens";
    EXPECT_EQ(Snap().suggestStaleSelect, 1u);
    EXPECT_EQ(utf8(ctx->compositionText), std::string(kGana) + " ");
    EXPECT_FALSE(Snap().suggestActive);
    Teardown();
#else
    GTEST_SKIP() << "HUNMIN_SUGGESTION_RECORD build only";
#endif
}

/* 4. Test-phase boundaries settle/hide without any candidate refresh. */
TEST_F(SuggestionTest, TestPhaseBoundarySettlesWithoutRefresh) {
    BeginSug("sin3-p2-basic");
    TypeSug("kfh");
    ASSERT_TRUE(Snap().suggestActive);
#ifdef HUNMIN_SUGGESTION_RECORD
    const size_t recordsBefore = ReadRing().records.size();
    ASSERT_GT(recordsBefore, (size_t)0);
#endif
    BOOL testEat = TRUE;
    TestKey(VK_SPACE, &testEat); /* ONLY OnTestKeyDown, no OnKeyDown */
    EXPECT_FALSE(testEat);
    EXPECT_FALSE(Snap().suggestActive);
    EXPECT_FALSE(ctx->compositionActive) << "test-phase passage key delivered the word";
    EXPECT_EQ(utf8(ctx->compositionText), std::string("\xEA\xB0\x80\xE3\x84\xB4")); /* 가ㄴ */
#ifdef HUNMIN_SUGGESTION_RECORD
    RingView r = ReadRing();
    ASSERT_TRUE(r.ok);
    EXPECT_EQ(r.records.size(), recordsBefore) << "no candidate refresh/computation in test phase";
    EXPECT_STREQ("dismissed", Latest(r).oc);
#endif
    Teardown();
}

TEST_F(SuggestionTest, TestPhaseDeclinedFeedSettlesWithoutRefresh) {
    _putenv_s("HUNMIN_TSF_CANDIDATE_MIN_MARGIN_MILLI", "0");
    BeginSug("dubeolsik");
    TypeSug("r"); /* ㄱ: suggestion active; dubeolsik leaves digit '1' unmapped */
    ASSERT_TRUE(Snap().suggestActive);
#ifdef HUNMIN_SUGGESTION_RECORD
    ASSERT_EQ(ReadRing().records.size(), (size_t)2);
#endif
    BOOL testEat = TRUE;
    /* '3' is outside the trial 1/2 selection ranks, so an open list does not
     * claim it; dubeolsik leaves it unmapped and the test phase declines it. */
    TestKey('3', &testEat); /* OnTestKeyDown declines it and feeds the boundary */
    EXPECT_FALSE(testEat);
    EXPECT_FALSE(Snap().suggestActive);
    EXPECT_FALSE(ctx->compositionActive);
#ifdef HUNMIN_SUGGESTION_RECORD
    RingView r = ReadRing();
    ASSERT_TRUE(r.ok);
    ASSERT_EQ(r.records.size(), (size_t)2) << "declined test-phase feed does not refresh";
    for (const auto &rec : r.records)
        EXPECT_STREQ("dismissed", rec.oc);
#endif
    Teardown();
}

/* 5. Hanja coexistence: separate state, dismiss on hit/miss, suspend/resume,
 * Hanja list keys routed before the shared classifier. */
TEST_F(SuggestionTest, HanjaHitDismissesSuggestionSuspendsAndListKeysStayHanja) {
    _putenv_s("HUNMIN_TSF_CANDIDATE_MIN_MARGIN_MILLI", "0");
    BeginSug("sin3-p2-basic");
    TypeSug("kf"); /* typed 가: suggestion shows completion 가나 */
    ASSERT_TRUE(Snap().suggestActive);
    EXPECT_FALSE(Snap().candActive);
    BOOL testEat = FALSE, downEat = FALSE;
    TestKey(VK_HANJA, &testEat);
    EXPECT_TRUE(testEat) << "Hanja hit claimed in test phase";
    Key(VK_HANJA, &downEat);
    EXPECT_TRUE(downEat);
    HunminTsfSnapshot s = Snap();
    EXPECT_TRUE(s.candActive) << "Hanja opened";
    EXPECT_FALSE(s.suggestActive) << "suggestion closed";
#ifdef HUNMIN_SUGGESTION_RECORD
    RingView r = ReadRing();
    ASSERT_TRUE(r.ok);
    EXPECT_STREQ("dismissed", Latest(r).oc);
#endif
    /* Hanja digits/arrows route to ListKey, never fed to the engine. */
    ASSERT_GE(s.candCount, 2);
    const std::string wordBefore = utf8(ctx->compositionText);
    BOOL eat = FALSE;
    Key(VK_DOWN, &eat);
    EXPECT_TRUE(eat);
    EXPECT_EQ(Snap().candCursor, 1);
    eat = FALSE;
    Key('2', &eat);
    EXPECT_TRUE(eat) << "Hanja digit consumed by ListKey";
    EXPECT_FALSE(Snap().candActive);
    EXPECT_NE(utf8(ctx->compositionText), wordBefore);
    /* Closing Hanja clears suspend: a later word offers again. */
    Press(VK_SPACE);
    TypeSug("k");
    EXPECT_TRUE(Snap().suggestActive) << "FE24 suspended cleared when Hanja closed";
    Teardown();
}

TEST_F(SuggestionTest, HanjaMissDismissesSuggestionAndPassesWithoutSuspend) {
    BeginSug("sin3-p2-basic");
    TypeSug("h"); /* typed ㄴ: suggestion shows 나무; Hanja lookup for ㄴ misses */
    ASSERT_TRUE(Snap().suggestActive);
    BOOL testEat = TRUE, downEat = TRUE;
    TestKey(VK_HANJA, &testEat);
    EXPECT_FALSE(testEat) << "Hanja miss passes in test phase";
    Key(VK_HANJA, &downEat);
    EXPECT_FALSE(downEat) << "Hanja miss passes in down phase";
    EXPECT_FALSE(Snap().candActive);
    EXPECT_FALSE(Snap().suggestActive);
#ifdef HUNMIN_SUGGESTION_RECORD
    RingView r = ReadRing();
    ASSERT_TRUE(r.ok);
    EXPECT_STREQ("dismissed", Latest(r).oc);
#endif
    /* Suspension must not be left set: next composing key refreshes FE24. */
    TypeSug("f"); /* ㄴ + ㅏ */
    EXPECT_TRUE(Snap().suggestActive) << "no suspend left behind after Hanja miss";
    Teardown();
}

/* 6. FE18/FE25 #509 (ruled 2026-12-26): Backspace restores the pre-key
 * candidate state; the old FE25 round settles retyped from the restored
 * observed word and the restored list is shown WITHOUT writing a new pending
 * round. The next typed key resumes normal FE25 recording. */
TEST_F(SuggestionTest, BackspaceSettlesRetypedFromCapturedFinalWord) {
    BeginSug("sin3-p2-basic");
    TypeSug("kfh");
    ASSERT_TRUE(Snap().suggestActive);
#ifdef HUNMIN_SUGGESTION_RECORD
    ASSERT_FALSE(ReadRing().records.empty());
    const size_t roundsBefore = ReadRing().header.write_seq;
#endif
    BOOL eat = FALSE;
    Press(VK_BACK, &eat);
    EXPECT_TRUE(eat) << "Backspace consumed by engine";
    EXPECT_TRUE(Snap().suggestActive)
        << "restored candidate list is rendered as a view (no new FE25 round)";
#ifdef HUNMIN_SUGGESTION_RECORD
    RingView r = ReadRing();
    ASSERT_TRUE(r.ok);
    const hunmin_suggestion_record &rec = Latest(r);
    EXPECT_STREQ("retyped", rec.oc);
    EXPECT_TRUE(rec.has_fh);
    uint8_t key[32];
    ASSERT_EQ(0, suggestion_key_load(RingDir().c_str(), key));
    char expect[33];
    suggestion_hash_word(key, kGa, expect);
    EXPECT_STREQ(expect, rec.fh);
    EXPECT_EQ(r.header.write_seq, roundsBefore)
        << "Backspace-only refresh must not write a new pending round";
#endif
    /* The next typed key resumes recording a new round. */
    Press('f');
    EXPECT_TRUE(Snap().suggestActive);
#ifdef HUNMIN_SUGGESTION_RECORD
    RingView r2 = ReadRing();
    ASSERT_TRUE(r2.ok);
    EXPECT_GT(r2.header.write_seq, roundsBefore);
#endif
    Teardown();
}

TEST_F(SuggestionTest, BackspaceDeleteAllRetypedWithObservedEmptyFinalWord) {
    BeginSug("sin3-p2-basic");
    TypeSug("k");
    ASSERT_TRUE(Snap().suggestActive);
#ifdef HUNMIN_SUGGESTION_RECORD
    ASSERT_FALSE(ReadRing().records.empty());
#endif
    BOOL eat = FALSE;
    Press(VK_BACK, &eat); /* consumes ㄱ, whole word empty */
    EXPECT_TRUE(eat);
    EXPECT_FALSE(Snap().suggestActive);
#ifdef HUNMIN_SUGGESTION_RECORD
    RingView r = ReadRing();
    ASSERT_TRUE(r.ok);
    const hunmin_suggestion_record &rec = Latest(r);
    EXPECT_STREQ("retyped", rec.oc) << "observed empty final word is passed explicitly, not unknown";
    EXPECT_TRUE(rec.has_fh);
    uint8_t key[32];
    ASSERT_EQ(0, suggestion_key_load(RingDir().c_str(), key));
    char expect[33];
    suggestion_hash_word(key, "", expect);
    EXPECT_STREQ(expect, rec.fh);
#endif
    Teardown();
}

/* 7. FE23 context switch: same document keeps the ring even with a live
 * composition (detach preserving context, no ComposeReset); a different
 * document gets fresh isolated state so old context never influences it, while
 * the old document remains parked for its own return. */
TEST_F(SuggestionTest, SameDocumentContextSwitchKeepsRingDifferentClears) {
    BeginSug("sin3-p2-basic");
    /* baseline score for 가다 with an empty ring */
    TypeSug("k");
    ASSERT_TRUE(Snap().suggestActive);
    const double baseline = CandidateScoreOf(kGada);
    ASSERT_NE(baseline, -1.0);
    /* Choose 가나 so the ring holds it as previous context, then start a new
     * word with a live native composition in the old view. */
    ASSERT_TRUE(svc->ChooseSuggestionAt(ctx, 0));
    TypeSug("k");
    ASSERT_TRUE(Snap().suggestActive);
    const double withRing = CandidateScoreOf(kGada);
    ASSERT_NE(withRing, baseline) << "fixture: chosen word changes the context score";
    /* Same-document new view with live composition: ring retained; pending settled dismissed. */
    tsfmock::MockContext *ctx2 = new tsfmock::MockContext();
    ctx2->docMgr = ctx->docMgr;
    svc->SettleOldDocumentNotes(ctx2);
    EXPECT_FALSE(Snap().suggestActive) << "same-document switch closes suggestion";
#ifdef HUNMIN_SUGGESTION_RECORD
    RingView r = ReadRing();
    ASSERT_TRUE(r.ok);
    EXPECT_STREQ("dismissed", Latest(r).oc);
#endif
    /* Still on same layer/ring; type new key in ctx2. */
    BOOL eat = FALSE;
    svc->OnTestKeyDown(ctx2, 'K', 0, &eat);
    svc->OnKeyDown(ctx2, 'K', 0, &eat);
    ASSERT_TRUE(Snap().suggestActive);
    EXPECT_NE(CandidateScoreOf(kGada), baseline) << "same-document context switch kept the context ring";
    ctx2->Release();
    Teardown();

    BeginSug("sin3-p2-basic");
    const double baseline2 = [&] {
        TypeSug("k");
        const double v = CandidateScoreOf(kGada);
        Teardown();
        return v;
    }();
    BeginSug("sin3-p2-basic");
    TypeSug("k");
    ASSERT_TRUE(Snap().suggestActive);
    /* Choose 가나 so the ring holds it as previous context. */
    ASSERT_TRUE(svc->ChooseSuggestionAt(ctx, 0));
    /* Different document manager: old context must not affect the next offer. */
    tsfmock::MockContext *ctx2b = new tsfmock::MockContext();
    tsfmock::MockDocumentMgr *dm2 = new tsfmock::MockDocumentMgr(ctx2b);
    ASSERT_EQ(tm->SetFocus(dm2), S_OK);
    svc->OnSetFocus(dm2, nullptr);
    BOOL eat2 = FALSE;
    svc->OnTestKeyDown(ctx2b, 'K', 0, &eat2);
    svc->OnKeyDown(ctx2b, 'K', 0, &eat2);
    ASSERT_TRUE(Snap().suggestActive);
    EXPECT_NEAR(CandidateScoreOf(kGada), baseline2, 1e-9)
        << "old-document context score has no effect on the next offer in the new document";
    ctx2b->Release();
    dm2->Release();
    Teardown();
}

/* 8. Delivery contract: queued interim keeps selected-uncommitted pending until
 * the drain boundary; refusal settles explicit UNKNOWN preserving sd; native
 * empty remainder ends composition empty. */
TEST_F(SuggestionTest, InterimCandidateQueuedThenSettledKeptAtDrain) {
#ifdef HUNMIN_SUGGESTION_RECORD
    BeginSug("sin3-p2-basic", true);
    TypeSug("k");
    ASSERT_TRUE(Snap().suggestActive);
    ASSERT_TRUE(svc->ChooseSuggestionAt(ctx, 0));
    EXPECT_FALSE(Snap().suggestActive);
    {
        RingView r = ReadRing();
        ASSERT_TRUE(r.ok);
        ASSERT_EQ(r.records.size(), (size_t)2);
        const hunmin_suggestion_record *rank0 = LatestRank(r, 0);
        ASSERT_NE(rank0, nullptr);
        EXPECT_STREQ("pending", rank0->oc) << "selected-uncommitted stays pending";
        EXPECT_TRUE(rank0->has_sd);
        EXPECT_FALSE(rank0->has_fh);
        for (const auto &row : r.records) {
            if (row.rk == 0) continue;
            EXPECT_STREQ("not-chosen", row.oc);
            EXPECT_FALSE(row.has_sd);
            EXPECT_FALSE(row.has_fh);
        }
    }
    Flush(); /* posted candidate drain completes */
    EXPECT_EQ(utf8(ctrl_.doc().c_str()), std::string(kGana) + " ") << "interim span replaced with chosen text";
    RingView after = ReadRing();
    ASSERT_TRUE(after.ok);
    ASSERT_EQ(after.records.size(), (size_t)2);
    const hunmin_suggestion_record *afterRank0 = LatestRank(after, 0);
    ASSERT_NE(afterRank0, nullptr);
    EXPECT_STREQ("kept", afterRank0->oc) << "kept only at the drain boundary";
    EXPECT_TRUE(afterRank0->has_sd);
    EXPECT_FALSE(afterRank0->has_fh) << "queued accepted kept has no final-word hash";
    Teardown();
#else
    GTEST_SKIP() << "HUNMIN_SUGGESTION_RECORD build only";
#endif
}

TEST_F(SuggestionTest, NativeEmptyReplacementDeliversTrailingSpace) {
    _putenv_s("HUNMIN_TSF_COMMIT_UNIT", "syllable");
    _putenv_s("HUNMIN_TSF_CANDIDATE_DISPLAY_MAX", "3");
    _putenv_s("HUNMIN_TSF_CANDIDATE_MIN_MARGIN_MILLI", "0");
    BeginSug("sin3-p2-basic");
    TypeSug("kfh"); /* 가 delivered as client_prefix; ㄴ held; row candidate 가 = empty remainder */
    HunminTsfSnapshot s = Snap();
    ASSERT_TRUE(s.suggestActive);
    int row = -1;
    for (size_t i = 0; i < s.suggestRows.size(); ++i)
        if (s.suggestRows[i] == std::string(kGa))
            row = (int)i;
    ASSERT_NE(row, -1) << "candidate 가 (empty remainder after delivered prefix) not shown";
    ASSERT_TRUE(svc->ChooseSuggestionAt(ctx, row));
    EXPECT_FALSE(ctx->compositionActive);
    EXPECT_EQ(utf8(ctx->compositionText), std::string(" ")) << "empty remainder delivers one trailing space";
    EXPECT_EQ(utf8(ctx->doc), std::string(kGa) + " ") << "document prefix kept and trailing space delivered; held preedit removed";
    EXPECT_TRUE(ctx->insertions.empty()) << "not the early-returning InsertText path";
#ifdef HUNMIN_SUGGESTION_RECORD
    RingView r = ReadRing();
    ASSERT_TRUE(r.ok);
    ASSERT_GE(r.records.size(), (size_t)1);
    bool foundKept = false;
    for (const auto &rec : r.records)
        if (std::string(rec.oc) == "kept")
            foundKept = true;
    EXPECT_TRUE(foundKept);
#endif
    Teardown();
}

TEST_F(SuggestionTest, NativeDeliveryRefusalSettlesUnknownPreservingSd) {
    BeginSug("sin3-p2-basic");
    TypeSug("kfh");
    ASSERT_TRUE(Snap().suggestActive);
    ctx->failEditSessions = true; /* composition end / flush refused */
    ASSERT_TRUE(svc->ChooseSuggestionAt(ctx, 0));
    ctx->failEditSessions = false;
    EXPECT_FALSE(Snap().suggestActive);
    EXPECT_GT(Snap().suggestRefusedDeliveries, 0u);
#ifdef HUNMIN_SUGGESTION_RECORD
    RingView r = ReadRing();
    ASSERT_TRUE(r.ok);
    const hunmin_suggestion_record *rec = LatestRank(r, 0);
    ASSERT_NE(rec, nullptr);
    EXPECT_STREQ("unknown", rec->oc);
    EXPECT_TRUE(rec->has_sd) << "sd preserved on refusal";
    EXPECT_NE(rec->dt, UINT64_MAX);
#endif
    Teardown();
}

TEST_F(SuggestionTest, InterimDrainRefusalSettlesUnknownPreservingSd) {
    BeginSug("sin3-p2-basic", true);
    TypeSug("k");
    ASSERT_TRUE(Snap().suggestActive);
    ASSERT_TRUE(svc->ChooseSuggestionAt(ctx, 0));
    ctrl_.Destroy(); /* control/span gone before the posted drain runs */
    Flush();
    EXPECT_GT(Snap().suggestRefusedDeliveries, 0u);
#ifdef HUNMIN_SUGGESTION_RECORD
    RingView r = ReadRing();
    ASSERT_TRUE(r.ok);
    const hunmin_suggestion_record *rec = LatestRank(r, 0);
    ASSERT_NE(rec, nullptr);
    EXPECT_STREQ("unknown", rec->oc);
    EXPECT_TRUE(rec->has_sd);
#endif
    Teardown();
}

/* 9. Mode/autoswitch ordering: a real autoswitch judgement at a boundary
 * settles the pending round from the captured final word before ApplyJudgement
 * flips the mode; a real ToggleModeCore press settles its captured word first;
 * a manual config switch before any clear boundary outcome is mode-switched. */
TEST_F(SuggestionTest, AutoswitchBoundaryOutcomeAndToggleModeCoreOrdering) {
    _putenv_s("HUNMIN_TSF_AUTOSWITCH", "1");
    _putenv_s("HUNMIN_TSF_CANDIDATE_MIN_MARGIN_MILLI", "0");
    BeginSug("sin3-p2-basic");
    TypeSug("nfl"); /* 사ㅈ prefix; Latin "nfl" is an English dictionary word */
    ASSERT_TRUE(Snap().suggestActive);
    ASSERT_TRUE(Snap().hangulMode);
    BOOL testEat = TRUE;
    TestKey(VK_SPACE, &testEat); /* BoundaryFlush -> settle -> deliver -> ApplyJudgement */
    EXPECT_FALSE(testEat);
    EXPECT_FALSE(Snap().hangulMode) << "autoswitch flipped to Latin through ApplyJudgement";
    EXPECT_EQ(utf8(ctx->compositionText), std::string("nfl")) << "judged Latin word delivered";
#ifdef HUNMIN_SUGGESTION_RECORD
    RingView r = ReadRing();
    ASSERT_TRUE(r.ok);
    EXPECT_STREQ("dismissed", Latest(r).oc) << "boundary final word unchanged => dismissed, not mode-switched";
#endif
    Teardown();

    BeginSug("sin3-p2-basic");
    TypeSug("kfh");
    ASSERT_TRUE(Snap().suggestActive);
    ASSERT_TRUE(Snap().hangulMode);
    BOOL toggleEat = FALSE;
    Key(HUNMIN_TSF_VIRTUAL_HANGEUL, &toggleEat);
    EXPECT_FALSE(Snap().hangulMode) << "real ToggleModeCore switched the mode";
    EXPECT_FALSE(Snap().suggestActive);
#ifdef HUNMIN_SUGGESTION_RECORD
    RingView r2 = ReadRing();
    ASSERT_TRUE(r2.ok);
    EXPECT_STREQ("dismissed", Latest(r2).oc) << "captured word boundary outcome settles before the mode switch";
#endif
    Teardown();

    BeginSug("sin3-p2-basic");
    TypeSug("kfh");
    ASSERT_TRUE(Snap().suggestActive);
    svc->ApplyConfigStore(); /* manual mode/config switch before any clear boundary outcome */
#ifdef HUNMIN_SUGGESTION_RECORD
    RingView r3 = ReadRing();
    ASSERT_TRUE(r3.ok);
    EXPECT_STREQ("mode-switched", Latest(r3).oc);
#endif
    EXPECT_FALSE(Snap().suggestActive);
    Teardown();
}

/* FE23: ApplyConfigStore is a manual mode/config switch, so a queued selected
 * interim candidate drain settles MODE_SWITCHED (preserving sd) and is dropped
 * silently rather than refused as UNKNOWN before the settlement. */
TEST_F(SuggestionTest, ApplyConfigStoreSettlesQueuedSelectedDrainModeSwitched) {
    BeginSug("sin3-p2-basic", true);
    TypeSug("k");
    ASSERT_TRUE(Snap().suggestActive);
    ASSERT_TRUE(svc->ChooseSuggestionAt(ctx, 0)); /* queued selected-uncommitted */
    const uint64_t refusedBefore = Snap().suggestRefusedDeliveries;

    svc->ApplyConfigStore();
    EXPECT_FALSE(Snap().suggestActive);
    EXPECT_EQ(Snap().suggestRefusedDeliveries, refusedBefore)
        << "config apply must not report the queued drain as refused/UNKNOWN";
#ifdef HUNMIN_SUGGESTION_RECORD
    RingView r = ReadRing();
    ASSERT_TRUE(r.ok);
    const hunmin_suggestion_record *rec = LatestRank(r, 0);
    ASSERT_NE(rec, nullptr);
    EXPECT_STREQ("mode-switched", rec->oc);
    EXPECT_TRUE(rec->has_sd) << "sd preserved across the config mode switch";
#endif
    Flush(); /* the dropped drain must not write after the config rebuild */
    Teardown();
}

/* 10. FE23: temporary focus loss defers a queued interim candidate drain;
 * returning to the same editor completes it as the selected delivery (kept),
 * instead of cancelling it into UNKNOWN. */
TEST_F(SuggestionTest, FocusLossRetainsSelectedPendingAndDrainsOnReturn) {
    BeginSug("sin3-p2-basic", true);
    TypeSug("k");
    ASSERT_TRUE(Snap().suggestActive);
    ASSERT_TRUE(svc->ChooseSuggestionAt(ctx, 0)); /* queued, selected-uncommitted */
    const std::string before = utf8(ctrl_.doc());
    const uint64_t refusedBefore = Snap().suggestRefusedDeliveries;
    svc->OnSetFocus(FALSE); /* temporary focus loss before drain */
    Flush(); /* no write while unfocused */
    EXPECT_EQ(utf8(ctrl_.doc()), before) << "focus loss must not write the queued span";
    EXPECT_EQ(Snap().suggestRefusedDeliveries, refusedBefore)
        << "temporary focus loss must not refuse the preserved drain";
    svc->OnSetFocus(TRUE);
    Flush();
    EXPECT_NE(utf8(ctrl_.doc()), before) << "the preserved drain completes on return";
    EXPECT_EQ(Snap().suggestRefusedDeliveries, refusedBefore);
#ifdef HUNMIN_SUGGESTION_RECORD
    RingView r = ReadRing();
    ASSERT_TRUE(r.ok);
    const hunmin_suggestion_record *rec = LatestRank(r, 0);
    ASSERT_NE(rec, nullptr);
    EXPECT_STREQ("kept", rec->oc);
    EXPECT_TRUE(rec->has_sd);
#endif
    Teardown();
}

TEST_F(SuggestionTest, QueuedInterimCandidateDrainCancelledOnLifecyclePaths) {
    auto queueDrain = [&]() {
        BeginSug("sin3-p2-basic", true);
        TypeSug("k");
        EXPECT_TRUE(Snap().suggestActive);
        EXPECT_TRUE(svc->ChooseSuggestionAt(ctx, 0));
        return utf8(ctrl_.doc());
    };

    /* Same-document context switch with a live span/queued candidate drain. */
    std::string before = queueDrain();
    {
        tsfmock::MockContext *ctx2 = new tsfmock::MockContext();
        ctx2->docMgr = ctx->docMgr;
        svc->SettleOldDocumentNotes(ctx2);
        ctx2->Release();
    }
    Flush();
    EXPECT_EQ(utf8(ctrl_.doc()), before) << "same-document context switch cancelled the queued candidate drain";
#ifdef HUNMIN_SUGGESTION_RECORD
    {
        RingView r = ReadRing();
        ASSERT_TRUE(r.ok);
        const hunmin_suggestion_record *r0 = LatestRank(r, 0);
        ASSERT_NE(r0, nullptr);
        EXPECT_STREQ("unknown", r0->oc);
        EXPECT_TRUE(r0->has_sd);
    }
#endif
    Teardown();

    before = queueDrain();
    {
        tsfmock::MockContext *ctx2 = new tsfmock::MockContext();
        tsfmock::MockDocumentMgr *dm2 = new tsfmock::MockDocumentMgr(ctx2);
        ASSERT_EQ(tm->SetFocus(dm2), S_OK);
        svc->OnSetFocus(dm2, nullptr);
        Flush();
        EXPECT_EQ(utf8(ctrl_.doc()), before) << "different-document switch parks the queued candidate drain";
#ifdef HUNMIN_SUGGESTION_RECORD
        {
            RingView r = ReadRing();
            ASSERT_TRUE(r.ok);
            const hunmin_suggestion_record *r0 = LatestRank(r, 0);
            ASSERT_NE(r0, nullptr);
            EXPECT_STREQ("pending", r0->oc) << "different-document switch preserves the old document's drain";
        }
#endif
        // Returning to the first document restores and completes the drain.
        ASSERT_EQ(tm->SetFocus(dm), S_OK);
        svc->OnSetFocus(dm, nullptr);
        Flush();
        EXPECT_NE(utf8(ctrl_.doc()), before) << "preserved drain completes on return";
#ifdef HUNMIN_SUGGESTION_RECORD
        {
            RingView r = ReadRing();
            ASSERT_TRUE(r.ok);
            const hunmin_suggestion_record *r0 = LatestRank(r, 0);
            ASSERT_NE(r0, nullptr);
            EXPECT_STREQ("kept", r0->oc);
        }
#endif
        ctx2->Release();
        dm2->Release();
    }
    Teardown();

    before = queueDrain();
    svc->Deactivate();
    Flush();
    EXPECT_EQ(utf8(ctrl_.doc()), before) << "Deactivate cancelled the queued candidate drain";
#ifdef HUNMIN_SUGGESTION_RECORD
    {
        RingView r = ReadRing();
        ASSERT_TRUE(r.ok);
        const hunmin_suggestion_record *r0 = LatestRank(r, 0);
        ASSERT_NE(r0, nullptr);
        EXPECT_STREQ("unknown", r0->oc);
        EXPECT_TRUE(r0->has_sd) << "sd preserved before shared session shutdown";
    }
#endif
    Teardown();

    /* Parked document: switching away preserves the queued drain; explicit
     * Deactivate then cancels it and settles UNKNOWN preserving sd. */
    before = queueDrain();
    {
        tsfmock::MockContext *ctx2 = new tsfmock::MockContext();
        tsfmock::MockDocumentMgr *dm2 = new tsfmock::MockDocumentMgr(ctx2);
        ASSERT_EQ(tm->SetFocus(dm2), S_OK);
        svc->OnSetFocus(dm2, nullptr);
        svc->Deactivate();
        Flush();
        EXPECT_EQ(utf8(ctrl_.doc()), before)
            << "Deactivate cancelled the parked queued candidate drain";
#ifdef HUNMIN_SUGGESTION_RECORD
        {
            RingView r = ReadRing();
            ASSERT_TRUE(r.ok);
            const hunmin_suggestion_record *r0 = LatestRank(r, 0);
            ASSERT_NE(r0, nullptr);
            EXPECT_STREQ("unknown", r0->oc);
            EXPECT_TRUE(r0->has_sd);
        }
#endif
        tm->SetFocus(nullptr);
        ctx2->Release();
        dm2->Release();
    }
    Teardown();
}

TEST_F(SuggestionTest, HostTerminationClosesSuggestionAndSettlesOutcome) {
    BeginSug("sin3-p2-basic");
    TypeSug("k");
    ASSERT_TRUE(Snap().suggestActive);
    ASSERT_TRUE(ctx->compositionActive);
    ctx->HostTerminateComposition();
    svc->OnCompositionTerminated(tsfmock::MockContext::kCookie, nullptr);
    EXPECT_FALSE(Snap().suggestActive) << "host termination hides the suggestion";
#ifdef HUNMIN_SUGGESTION_RECORD
    RingView r = ReadRing();
    ASSERT_TRUE(r.ok);
    EXPECT_STREQ("dismissed", Latest(r).oc) << "host termination settled the pending round from the captured word";
#endif
    Teardown();
}

/* 10b. Row-click acceptance: window proc installed, row geometry tracked, and
 * the flow's click path matches the shown row before choosing. */
TEST_F(SuggestionTest, CandWindowClickInstallsProcAndReportsClampedRow) {
    HunminCandWindow w;
    RECT anchor{-2000, -2000, -1900, -1980};
    std::vector<std::wstring> lines = {L"  1. row one", L"  2. row two"};
    std::vector<int> clicks;
    w.Show(anchor, nullptr, lines, [&](int row) { clicks.push_back(row); });
    ASSERT_NE(w.WindowForTest(), nullptr) << "candidate window was not created";
    w.ClickClientYForTest(0);
    ASSERT_EQ(clicks.size(), (size_t)1);
    EXPECT_EQ(clicks[0], 0) << "click inside the first row reports row 0";
    w.ClickClientYForTest(10000);
    ASSERT_EQ(clicks.size(), (size_t)2);
    EXPECT_EQ(clicks[1], 1) << "row geometry clamps to the last shown row";
    w.Hide();
}

TEST_F(SuggestionTest, RowClickAcceptsCurrentSuggestionAndIgnoresStaleRow) {
    BeginSug("sin3-p2-basic");
    TypeSug("kfhf");
    HunminTsfSnapshot s = Snap();
    ASSERT_TRUE(s.suggestActive);
    ASSERT_FALSE(s.suggestRows.empty());
    const std::string want = s.suggestRows[0];
    svc->ClickSuggestionRowAt(5); /* stale/out-of-range: no-op */
    EXPECT_TRUE(Snap().suggestActive);
    svc->ClickSuggestionRowAt(0);
    EXPECT_FALSE(Snap().suggestActive);
    EXPECT_EQ(utf8(ctx->compositionText), want + " ") << "row click accepted the shown suggestion";
    Teardown();
}

/* 11. Secure field: entry settles pending UNKNOWN and suppresses; no record
 * while secure. */
TEST_F(SuggestionTest, DeactivateSettlesPendingUnknownBeforeShutdown) {
    BeginSug("sin3-p2-basic", true);
    TypeSug("k");
    ASSERT_TRUE(Snap().suggestActive);
    ASSERT_TRUE(svc->ChooseSuggestionAt(ctx, 0)); /* queued selected-uncommitted */
    const std::string before = utf8(ctrl_.doc());
    svc->Deactivate();
    Flush(); /* later drain must not overwrite unknown with kept nor write */
    EXPECT_EQ(utf8(ctrl_.doc()), before) << "Deactivate cancelled the queued candidate drain";
    EXPECT_GT(Snap().suggestRefusedDeliveries, 0u);
#ifdef HUNMIN_SUGGESTION_RECORD
    RingView r = ReadRing();
    ASSERT_TRUE(r.ok);
    const hunmin_suggestion_record *rec = LatestRank(r, 0);
    ASSERT_NE(rec, nullptr);
    EXPECT_STREQ("unknown", rec->oc);
    EXPECT_TRUE(rec->has_sd) << "sd preserved before shared session shutdown";
#endif
    Teardown();
}

/* Deactivate shuts the process hook down; a later Activate must start a fresh
 * session or TSF records nothing for the rest of the process. */
TEST_F(SuggestionTest, DeactivateThenActivateResumesRecording) {
#ifdef HUNMIN_SUGGESTION_RECORD
    BeginSug("sin3-p2-basic");
    TypeSug("k");
    ASSERT_TRUE(Snap().suggestActive);
    RingView before = ReadRing();
    ASSERT_TRUE(before.ok);
    const size_t n0 = before.records.size();
    ASSERT_GT(n0, (size_t)0);

    svc->Deactivate();
    svc->Activate(tm, 1);
    ASSERT_TRUE(tm->keySink) << "reactivated service did not re-advise the key sink";

    TypeSug("kfh");
    ASSERT_TRUE(Snap().suggestActive) << "candidate presentation after reactivation";
    RingView after = ReadRing();
    ASSERT_TRUE(after.ok);
    EXPECT_GT(after.records.size(), n0)
        << "no suggestion record written after Deactivate -> Activate";
    EXPECT_STREQ("pending", Latest(after).oc);
    Teardown();
#else
    GTEST_SKIP() << "HUNMIN_SUGGESTION_RECORD build only";
#endif
}

TEST_F(SuggestionTest, MergedSchemaCauseMappingInsertionAndOmissionLate) {
#ifdef HUNMIN_SUGGESTION_RECORD
    _putenv_s("HUNMIN_TSF_CANDIDATE_DISPLAY_MAX", "2");
    _putenv_s("HUNMIN_TSF_CANDIDATE_MIN_MARGIN_MILLI", "0");
    BeginSug("sin3-p2-basic");
    TypeSug("kfh"); /* rows: completion 가나 + correction 가 (insertion) */
    RingView r = ReadRing();
    ASSERT_TRUE(r.ok);
    std::vector<hunmin_suggestion_record> lr = LatestRound(r);
    ASSERT_EQ(lr.size(), (size_t)2);
    bool sawInsertion = false;
    for (const auto &rec : lr) {
        if (std::string(rec.cause) == "insertion") {
            sawInsertion = true;
            EXPECT_STREQ("typo", rec.ok);
            EXPECT_STREQ("key", rec.eu);
            EXPECT_EQ(rec.ei, 2);
            EXPECT_EQ(rec.ew, 3);
            EXPECT_STREQ("late", rec.ep);
            EXPECT_EQ(rec.ed, 1);
        }
    }
    EXPECT_TRUE(sawInsertion) << "merged schema represents engine insertion";
    Teardown();

    _putenv_s("HUNMIN_TSF_CANDIDATE_DISPLAY_MAX", "1");
    BeginSug("sin3-p2-basic");
    TypeSug("kff"); /* top correction 가나, omission at end (ei 2, ew 3 -> late) */
    RingView r2 = ReadRing();
    ASSERT_TRUE(r2.ok);
    const hunmin_suggestion_record &rec2 = Latest(r2);
    EXPECT_STREQ("typo", rec2.ok);
    EXPECT_STREQ("omission", rec2.cause);
    EXPECT_STREQ("key", rec2.eu);
    EXPECT_EQ(rec2.ei, 2);
    EXPECT_EQ(rec2.ew, 3);
    EXPECT_STREQ("late", rec2.ep);
    EXPECT_EQ(rec2.ed, 1);
    Teardown();
#else
    GTEST_SKIP() << "HUNMIN_SUGGESTION_RECORD build only";
#endif
}

TEST_F(SuggestionTest, SecureFieldSettlesUnknownAndSuppresses) {
    BeginSug("sin3-p2-basic");
    TypeSug("kfh");
    ASSERT_TRUE(Snap().suggestActive);
    ctx->inputScopes = {IS_PASSWORD};
    BOOL eat = FALSE;
    Press('K', &eat);
    EXPECT_FALSE(eat);
    EXPECT_FALSE(Snap().suggestActive) << "secure entry hides presentation";
    TestKey(VK_F1, &eat);
    EXPECT_FALSE(eat) << "secure field F1 unclaimed";
    TestKey(VK_F2, &eat);
    EXPECT_FALSE(eat) << "secure field F2 unclaimed";
#ifdef HUNMIN_SUGGESTION_RECORD
    size_t countAfterSecure = 0;
    {
        RingView r = ReadRing();
        ASSERT_TRUE(r.ok);
        EXPECT_STREQ("unknown", Latest(r).oc);
        countAfterSecure = r.records.size();
    }
    Press('F', &eat);
    Press('H', &eat);
    RingView after = ReadRing();
    EXPECT_EQ(after.records.size(), countAfterSecure) << "no records written in a secure field";
#else
    Press('F', &eat);
    Press('H', &eat);
    EXPECT_FALSE(Snap().suggestActive) << "secure field keeps the suggestion suppressed";
#endif
    Teardown();
}

/* 12. Context ring retained after choose in native and interim modes. */
TEST_F(SuggestionTest, ContextRingRetainedAfterChooseNativeAndInterim) {
    BeginSug("sin3-p2-basic");
    TypeSug("k");
    ASSERT_TRUE(Snap().suggestActive);
    const double baseline = CandidateScoreOf(kGada);
    ASSERT_NE(baseline, -1.0);
    ASSERT_TRUE(svc->ChooseSuggestionAt(ctx, 0)); /* 가나 */
    TypeSug("k");
    ASSERT_TRUE(Snap().suggestActive);
    const double afterNative = CandidateScoreOf(kGada);
    EXPECT_NE(afterNative, baseline) << "chosen word entered the context ring (native)";
    Teardown();

    BeginSug("sin3-p2-basic", true);
    TypeSug("k");
    ASSERT_TRUE(Snap().suggestActive);
    const double baseInterim = CandidateScoreOf(kGada);
    ASSERT_TRUE(svc->ChooseSuggestionAt(ctx, 0));
    Flush(); /* candidate drain: accepted-now, no ComposeReset */
    EXPECT_EQ(utf8(ctrl_.doc().c_str()), std::string(kGana) + " ");
    TypeSug("k");
    ASSERT_TRUE(Snap().suggestActive);
    EXPECT_NE(CandidateScoreOf(kGada), baseInterim) << "context ring retained after interim choose";
    Teardown();
}

/* 13. Missing data/unserved layout fail closed; record reset/off/raw scan. */
TEST_F(SuggestionTest, UnservedLayoutAndMissingDataFailClosed) {
    BeginSug("sin3-p2"); /* the synthetic fixture serves sin3-p2-basic, not sin3-p2 */
    TypeSug("kfh");
    EXPECT_FALSE(Snap().suggestActive);
    EXPECT_EQ(Snap().suggestEngineCount, 0);
    Teardown();

    _putenv_s("HUNMIN_DATA_DIR", GetNoCandidateData().dir.c_str()); /* no candidate dir */
    interim_ = false;
    _putenv_s("HUNMIN_TSF_INTERIM", "");
    _putenv_s("HUNMIN_TSF_HANGUL_LAYOUT", "dubeolsik");
    g_mockKeyState[VK_SHIFT & 0xFF] = 0;
    tsf_test_register_keystate();
    tm = new tsfmock::MockThreadMgr();
    ctx = new tsfmock::MockContext();
    dm = new tsfmock::MockDocumentMgr(ctx);
    ctx->AddRef();
    svc = new CTextService();
    svc->Activate(tm, 1);
    ASSERT_TRUE(Snap().ctx && Snap().layer);
    TypeSug("dkssud");
    EXPECT_FALSE(Snap().suggestActive);
    EXPECT_EQ(utf8(ctx->compositionText), std::string("\xEC\x95\x88\xEB\x85\x95")); /* 안녕 unchanged */
    Teardown();
}

TEST_F(SuggestionTest, MissingLayoutEnvDefaultsSin3P2UnservedNoOffers) {
    /* The staged synthetic fixture only serves sin3-p2-basic; the committed
     * artifact serves sin3-p2 separately (see candidate-fixture-check). */
    BeginSug("sin3-p2");
    TypeSug("k");
    EXPECT_FALSE(Snap().suggestActive);
    Teardown();
}

TEST_F(SuggestionTest, WordCapHalfFlushCapturesFinalWordAndReplacesOnlyHeldSpan) {
    _putenv_s("HUNMIN_TSF_CANDIDATE_MIN_MARGIN_MILLI", "0");
    BeginSug("sin3-p2-basic");
    HunminTsfSnapshot s = Snap();
    ASSERT_TRUE(hunmin_buffered_preedit_set_option(s.layer, "word_cap", 9));
    TypeSug("kfhf"); /* half-flush at the 4th key commits 가; 나 stays held */
    s = Snap();
    ASSERT_TRUE(s.suggestActive);
    ASSERT_FALSE(s.suggestRows.empty());
    const std::string chosen = s.suggestRows[0];
    ASSERT_TRUE(svc->ChooseSuggestionAt(ctx, 0));
    const std::string doc = utf8(ctx->doc);
    EXPECT_EQ(doc.substr(0, strlen(kGa)), std::string(kGa)) << "prefix 가 never rewritten";
    EXPECT_NE(doc.find(chosen), std::string::npos) << "held span replaced with chosen remainder";
#ifdef HUNMIN_SUGGESTION_RECORD
    RingView r = ReadRing();
    ASSERT_TRUE(r.ok);
    bool sawRetyped = false;
    for (const auto &rec : r.records)
        if (std::string(rec.oc) == "retyped" && rec.has_fh)
            sawRetyped = true;
    EXPECT_TRUE(sawRetyped) << "word_cap half-flush settled prior round from captured whole word";
    EXPECT_STREQ("kept", Latest(r).oc);
#endif
    Teardown();
}

TEST_F(SuggestionTest, SuggestRecordResetOffRawScanAndLatency) {
#ifdef HUNMIN_SUGGESTION_RECORD
    /* OFF creates no directory/key/ring/state. */
    _putenv_s("HUNMIN_SUGGESTION_ENABLED", "0");
    hunmin_suggestion_frontend_shutdown();
    hunmin_suggestion_frontend_start();
    BeginSug("sin3-p2-basic");
    TypeSug("kfh");
    EXPECT_TRUE(Snap().suggestActive) << "presentation still works with recording OFF";
    EXPECT_FALSE(Snap().suggestRecorded);
    EXPECT_FALSE(std::filesystem::exists(RingDir())) << "HUNMIN_SUGGESTION_ENABLED=0 creates no directory";
    Teardown();

    /* Reset deletes key/temp key/ring/state A/B but not suggestion.lock. */
    _putenv_s("HUNMIN_SUGGESTION_ENABLED", "1");
    hunmin_suggestion_frontend_shutdown();
    hunmin_suggestion_frontend_start();
    _putenv_s("HUNMIN_TSF_CANDIDATE_LAT", "");
    const std::string logDir = (localApp_ / "logs").string();
    std::error_code ec;
    std::filesystem::create_directories(logDir, ec);
    _putenv_s("HUNMIN_TSF_LOG_DIR", logDir.c_str());
    BeginSug("sin3-p2-basic");
    TypeSug("kfh");
    ASSERT_TRUE(Snap().suggestActive);
    hunmin_suggestion_session *os = hunmin_suggestion_frontend_session();
    ASSERT_NE(nullptr, os);
    EXPECT_TRUE(std::filesystem::exists(RingDir() + "\\suggestion-key"));
    EXPECT_TRUE(std::filesystem::exists(RingDir() + "\\suggestion-ring"));
    EXPECT_EQ(0, hunmin_suggestion_session_reset(os));
    EXPECT_FALSE(std::filesystem::exists(RingDir() + "\\suggestion-key"));
    EXPECT_FALSE(std::filesystem::exists(RingDir() + "\\suggestion-ring"));
    EXPECT_FALSE(std::filesystem::exists(RingDir() + "\\suggestion-state-a"));
    EXPECT_FALSE(std::filesystem::exists(RingDir() + "\\suggestion-state-b"));
    EXPECT_FALSE(std::filesystem::exists(RingDir() + "\\suggestion-key.tmp"));
    /* Every file name matching suggestion-key.tmp* or .deleted must be gone. */
    for (const auto &entry : std::filesystem::directory_iterator(RingDir(), ec)) {
        const std::string name = entry.path().filename().string();
        EXPECT_EQ(std::string::npos, name.find("suggestion-key.tmp")) << name;
        EXPECT_EQ(std::string::npos, name.find(".deleted")) << name;
    }
    Teardown();

    /* Raw-word scan over full ring bytes and the latency log finds no words. */
    hunmin_suggestion_frontend_shutdown();
    hunmin_suggestion_frontend_start();
    BeginSug("sin3-p2-basic");
    _putenv_s("HUNMIN_TSF_CANDIDATE_LAT", "1");
    _putenv_s("HUNMIN_TSF_LOG_DIR", logDir.c_str());
    TypeSug("kfh");
    TypeSug("kfhf");
    hunmin_suggestion_frontend_shutdown();
    const std::string ringBytes = RingBytes();
    ASSERT_FALSE(ringBytes.empty());
    EXPECT_EQ(std::string::npos, ringBytes.find(kGana));
    EXPECT_EQ(std::string::npos, ringBytes.find(kGada));
    std::ifstream lf(logDir + "\\tsf-candidate-lat.log", std::ios::binary);
    ASSERT_TRUE(lf.good()) << "latency log not produced";
    const std::string latBytes((std::istreambuf_iterator<char>(lf)), std::istreambuf_iterator<char>());
    EXPECT_EQ(std::string::npos, latBytes.find(kGana));
    EXPECT_EQ(std::string::npos, latBytes.find(kGada));
    /* Strict line fields and one-line-per-key dedup (test/down not doubled). */
    std::istringstream iss(latBytes);
    std::string line;
    int lines = 0;
    while (std::getline(iss, line)) {
        if (line.empty())
            continue;
        ++lines;
        EXPECT_EQ(0u, line.find("t_us="));
        EXPECT_NE(std::string::npos, line.find(" total_us="));
        EXPECT_NE(std::string::npos, line.find(" handler_us="));
        EXPECT_NE(std::string::npos, line.find(" drain_us="));
        EXPECT_NE(std::string::npos, line.find(" refresh_us="));
        EXPECT_NE(std::string::npos, line.find(" record_us="));
        EXPECT_NE(std::string::npos, line.find(" mode=native"));
        EXPECT_NE(std::string::npos, line.find(" shown="));
        EXPECT_NE(std::string::npos, line.find(" reason="));
    }
    EXPECT_EQ(lines, 7) << "one latency line per key (k,f,h,k,f,h,f)";
    Teardown();
#else
    GTEST_SKIP() << "HUNMIN_SUGGESTION_RECORD build only";
#endif
}

TEST_F(SuggestionTest, InterimLatencyAttributedToOriginatingKey) {
#ifdef HUNMIN_SUGGESTION_RECORD
    _putenv_s("HUNMIN_TSF_CANDIDATE_LAT", "1");
    const std::string logDir = (localApp_ / "logs-interim").string();
    std::error_code ec;
    std::filesystem::create_directories(logDir, ec);
    _putenv_s("HUNMIN_TSF_LOG_DIR", logDir.c_str());
    BeginSug("sin3-p2-basic", true);
    TypeSug("kfh"); /* each Press flushes the posted InterimWrite */
    Teardown();
    std::ifstream lf(logDir + "\\tsf-candidate-lat.log", std::ios::binary);
    ASSERT_TRUE(lf.good());
    std::string line;
    int lines = 0;
    while (std::getline(lf, line)) {
        if (line.empty())
            continue;
        ++lines;
        EXPECT_NE(std::string::npos, line.find(" mode=interim"));
        unsigned long long total = 0, handler = 0, drain = 0, refresh = 0;
        EXPECT_EQ(4, sscanf_s(line.c_str(),
                              "t_us=%*llu total_us=%llu handler_us=%llu drain_us=%llu refresh_us=%llu",
                              &total, &handler, &drain, &refresh)) << line;
        EXPECT_EQ(total, handler + drain);
        EXPECT_GT(refresh, 0ULL) << "refresh work attributed to the originating key's drain";
    }
    EXPECT_EQ(lines, 3);
#else
    GTEST_SKIP() << "HUNMIN_SUGGESTION_RECORD build only";
#endif
}

TEST_F(SuggestionTest, InterimSelectKeyLatencyAttributesCandidateDrain) {
#ifdef HUNMIN_SUGGESTION_RECORD
    _putenv_s("HUNMIN_TSF_CANDIDATE_LAT", "1");
    _putenv_s("HUNMIN_TSF_CANDIDATE_SELECT_KEY", "120"); /* 'x' */
    const std::string logDir = (localApp_ / "logs-select").string();
    std::error_code ec;
    std::filesystem::create_directories(logDir, ec);
    _putenv_s("HUNMIN_TSF_LOG_DIR", logDir.c_str());
    BeginSug("sin3-p2-basic", true);
    TypeSug("k");
    ASSERT_TRUE(Snap().suggestActive);
    BOOL testEat = FALSE, downEat = FALSE;
    TestKey('X', &testEat);
    EXPECT_TRUE(testEat) << "configured select key claimed in test phase";
    Key('X', &downEat);
    EXPECT_TRUE(downEat) << "configured select key claimed in down phase";
    EXPECT_FALSE(Snap().suggestActive);
    Flush(); /* posted candidate drain completes and emits the choose key line */
    Teardown();
    std::ifstream lf(logDir + "\\tsf-candidate-lat.log", std::ios::binary);
    ASSERT_TRUE(lf.good());
    std::string line;
    int lines = 0;
    bool sawChosenKey = false;
    while (std::getline(lf, line)) {
        if (line.empty())
            continue;
        ++lines;
        EXPECT_NE(std::string::npos, line.find(" mode=interim"));
        unsigned long long total = 0, handler = 0, drain = 0;
        if (sscanf_s(line.c_str(),
                     "t_us=%*llu total_us=%llu handler_us=%llu drain_us=%llu",
                     &total, &handler, &drain) == 3) {
            EXPECT_EQ(total, handler + drain);
        }
        if (line.find(" shown=0 reason=0") != std::string::npos)
            sawChosenKey = true;
    }
    EXPECT_EQ(lines, 2) << "one line per handled key (k, x)";
    EXPECT_TRUE(sawChosenKey) << "queued candidate drain completed the originating key's latency line";
#else
    GTEST_SKIP() << "HUNMIN_SUGGESTION_RECORD build only";
#endif
}

TEST_F(SuggestionTest, InterimLatencyAbandonedOnDeactivate) {
#ifdef HUNMIN_SUGGESTION_RECORD
    _putenv_s("HUNMIN_TSF_CANDIDATE_LAT", "1");
    const std::string logDir = (localApp_ / "logs-abandon").string();
    std::error_code ec;
    std::filesystem::create_directories(logDir, ec);
    _putenv_s("HUNMIN_TSF_LOG_DIR", logDir.c_str());
    BeginSug("sin3-p2-basic", true);
    BOOL eat = FALSE;
    Key('K', &eat); /* OnKeyDown posts InterimWrite; do not flush it */
    EXPECT_TRUE(eat);
    svc->Deactivate(); /* explicit teardown abandons before the drain completes */
    Teardown();
    std::ifstream lf(logDir + "\\tsf-candidate-lat.log", std::ios::binary);
    ASSERT_TRUE(lf.good());
    std::string line;
    int lines = 0;
    while (std::getline(lf, line)) {
        if (line.empty())
            continue;
        ++lines;
        EXPECT_NE(std::string::npos, line.find(" mode=interim"));
        EXPECT_NE(std::string::npos, line.find(" reason=1")) << "abandoned pending drain uses reason=1";
        unsigned long long total = 0, handler = 0, drain = 0;
        ASSERT_EQ(3, sscanf_s(line.c_str(),
                              "t_us=%*llu total_us=%llu handler_us=%llu drain_us=%llu",
                              &total, &handler, &drain)) << line;
        EXPECT_EQ(total, handler + drain);
    }
    EXPECT_EQ(lines, 1);
#else
    GTEST_SKIP() << "HUNMIN_SUGGESTION_RECORD build only";
#endif
}

TEST_F(SuggestionTest, GuardSuppressValidAndLossyFallback) {
    _putenv_s("HUNMIN_TSF_CANDIDATE_GUARD_SUPPRESS_VALID", "1");
    BeginSug("sin3-p2-basic");
    TypeSug("kf"); /* typed 가 is a valid lexicon word -> suppressed empty */
    EXPECT_FALSE(Snap().suggestActive);
#ifdef HUNMIN_SUGGESTION_RECORD
    RingView r = ReadRing();
    ASSERT_TRUE(r.ok);
    ASSERT_EQ(r.records.size(), (size_t)2) << "no record written for the suppressed round";
    for (const auto &rec : r.records)
        EXPECT_STREQ("retyped", rec.oc) << "previous round settled; suppressed empty writes no fabricated record";
#endif
    Teardown();
}

TEST_F(SuggestionTest, InterimTakeWordFinalWordCaptureAndDismissedBoundary) {
    _putenv_s("HUNMIN_TSF_CANDIDATE_MIN_MARGIN_MILLI", "0");
    BeginSug("sin3-p2-basic", true);
    TypeSug("k"); /* suggestion active after posted InterimWrite */
    ASSERT_TRUE(Snap().suggestActive);
    Press('F'); /* TakeFinishedWord + span rewrite, then refresh: prior round retyped */
#ifdef HUNMIN_SUGGESTION_RECORD
    RingView r = ReadRing();
    ASSERT_TRUE(r.ok);
    bool sawRetyped = false;
    for (const auto &rec : r.records)
        if (std::string(rec.oc) == "retyped" && rec.has_fh)
            sawRetyped = true;
    EXPECT_TRUE(sawRetyped) << "interim take_word final-word capture retypes the prior round";
#endif
    ASSERT_TRUE(Snap().suggestActive);
    Press(VK_SPACE); /* boundary settles the latest round dismissed */
    EXPECT_FALSE(Snap().suggestActive);
#ifdef HUNMIN_SUGGESTION_RECORD
    RingView after = ReadRing();
    ASSERT_TRUE(after.ok);
    EXPECT_STREQ("dismissed", Latest(after).oc);
#endif
    Teardown();
}

TEST_F(SuggestionTest, SyllableUnitFinalWordCaptureAndOutcomes) {
    _putenv_s("HUNMIN_TSF_COMMIT_UNIT", "syllable");
    _putenv_s("HUNMIN_TSF_CANDIDATE_MIN_MARGIN_MILLI", "0");
    BeginSug("sin3-p2-basic");
    TypeSug("kf"); /* 가 composing; typed word 가 exact hidden -> suggestion 가나 */
    ASSERT_TRUE(Snap().suggestActive);
    TypeSug("h"); /* changes the composing word: previous round retyped */
#ifdef HUNMIN_SUGGESTION_RECORD
    RingView r = ReadRing();
    ASSERT_TRUE(r.ok);
    bool sawRetypedWithFinal = false;
    for (const auto &rec : r.records)
        if (std::string(rec.oc) == "retyped" && rec.has_fh)
            sawRetypedWithFinal = true;
    EXPECT_TRUE(sawRetypedWithFinal) << "final word captured before the boundary clear; retyped carries fh";
#endif
    Teardown();
}



/* 14. #482 v2 record fields, confidence and trial digit selection. */
TEST_F(SuggestionTest, V2RecordFieldsConfidenceAndDigitSelection) {
    _putenv_s("HUNMIN_TSF_CANDIDATE_MIN_MARGIN_MILLI", "0");
    BeginSug("sin3-p2-basic");
    TypeSug("kf");
    HunminTsfSnapshot s = Snap();
    ASSERT_TRUE(s.suggestActive);
    ASSERT_EQ(s.suggestShownCount, 2);
    ASSERT_EQ(s.suggestConfidencePct.size(), (size_t)2);
    for (int pct : s.suggestConfidencePct) {
        EXPECT_GE(pct, 0);
        EXPECT_LE(pct, 100);
    }
    for (const auto &line : s.suggestDisplayRows)
        EXPECT_NE(line.find(L'%'), std::wstring::npos);
#ifdef HUNMIN_SUGGESTION_RECORD
    {
        RingViewV2 rv = ReadRingV2();
        ASSERT_TRUE(rv.ok);
        ASSERT_FALSE(rv.records.empty());
        uint64_t maxSid = 0;
        for (const auto &rec : rv.records)
            if (rec.v1.sid > maxSid) maxSid = rec.v1.sid;
        int latestCount = 0;
        for (const auto &rec : rv.records) {
            if (rec.v1.sid != maxSid) continue;
            latestCount++;
            EXPECT_STREQ("hangul", rec.v1.mode);
            EXPECT_STREQ("sin3-p2-basic", rec.v1.lay);
            EXPECT_TRUE(rec.v1.has_llay);
            EXPECT_STREQ("us-qwerty", rec.v1.llay);
            EXPECT_STREQ("hangul", rec.cl);
            EXPECT_EQ(rec.co, 0);
            EXPECT_STREQ("lexicon", rec.ck);
            EXPECT_LE(rec.cf, 100);
            EXPECT_STREQ("relative-shown-softmax-v2", rec.cv);
            EXPECT_STREQ("none", rec.mc);
            EXPECT_STREQ("pending", rec.v1.oc);
            EXPECT_EQ(rec.v1.rk < 2, true);
            EXPECT_EQ(rec.v1.on, 2);
        }
        EXPECT_EQ(latestCount, 2);
    }
#endif
    /* Default F2 selects displayed rank 1; default digit 2 stays a normal
     * layout/boundary key and claims no candidate. */
    BOOL testEat = FALSE, downEat = FALSE;
    {
        hunmin_key_event ev{};
        ev.id = HUNMIN_KEY_TEXT;
        ev.base = '2';
        ev.candidates_open = 1;
        EXPECT_NE(hunmin_buffered_preedit_classify(Snap().layer, &ev),
                  HUNMIN_KEY_CANDIDATE_SELECT);
    }
    TestKey(VK_F2, &testEat);
    EXPECT_TRUE(testEat) << "open list claims default F2";
    Key(VK_F2, &downEat);
    EXPECT_TRUE(downEat);
    EXPECT_EQ(utf8(ctx->compositionText), std::string(kGada) + " ")
        << "F2 commits displayed rank 1";
    EXPECT_FALSE(Snap().suggestActive);
    EXPECT_EQ(hunmin_buffered_preedit_take_judgement(Snap().layer), -1)
        << "choose drained engine pending judgement";
    Teardown();

    /* Single shown candidate carries 100% under relative-shown-softmax-v2. */
    _putenv_s("HUNMIN_TSF_CANDIDATE_DISPLAY_MAX", "1");
    BeginSug("sin3-p2-basic");
    TypeSug("kf");
    s = Snap();
    ASSERT_TRUE(s.suggestActive);
    ASSERT_EQ(s.suggestShownCount, 1);
    ASSERT_EQ(s.suggestConfidencePct.size(), (size_t)1);
    EXPECT_EQ(s.suggestConfidencePct[0], 100);
    EXPECT_NE(s.suggestDisplayRows[0].find(L"100%"), std::wstring::npos);
#ifdef HUNMIN_SUGGESTION_RECORD
    {
        RingViewV2 rv = ReadRingV2();
        ASSERT_TRUE(rv.ok);
        uint64_t maxSid = 0;
        for (const auto &rec : rv.records)
            if (rec.v1.sid > maxSid) maxSid = rec.v1.sid;
        int latestCount = 0;
        for (const auto &rec : rv.records) {
            if (rec.v1.sid != maxSid) continue;
            latestCount++;
            EXPECT_EQ(rec.cf, 100);
            EXPECT_EQ(rec.v1.on, 1);
        }
        EXPECT_EQ(latestCount, 1);
    }
#endif
    /* Absent displayed rank 1 is unclaimed: F2 does not fire with only one
     * shown row, nor do default digits/Space. */
    {
        hunmin_key_event ev{};
        ev.id = HUNMIN_KEY_F2;
        ev.candidates_open = 1;
        EXPECT_NE(hunmin_buffered_preedit_classify(Snap().layer, &ev),
                  HUNMIN_KEY_CANDIDATE_SELECT)
            << "F2 with only one shown row is not a selection";
        ev.id = HUNMIN_KEY_TEXT;
        ev.base = '2';
        EXPECT_NE(hunmin_buffered_preedit_classify(Snap().layer, &ev),
                  HUNMIN_KEY_CANDIDATE_SELECT);
    }
    Teardown();

    /* Closed list: F1/F2 and digits are unclaimed / keep normal behaviour. */
    BeginSug("sin3-p2-basic");
    TypeSug("kf");
    Press(VK_SPACE);
    EXPECT_FALSE(Snap().suggestActive);
    testEat = FALSE;
    TestKey(VK_F1, &testEat);
    EXPECT_FALSE(testEat) << "closed list F1 unclaimed";
    TestKey('1', &testEat);
    EXPECT_FALSE(Snap().suggestActive);
    (void)testEat;
    Teardown();
}

/* 15. Latin ON candidate display/v2 records/selection and mode switch. */
TEST_F(SuggestionTest, LatinOnCandidatesV2AndModeSwitch) {
    _putenv_s("HUNMIN_TSF_AUTOSWITCH", "1");
    _putenv_s("HUNMIN_TSF_CANDIDATE_MIN_MARGIN_MILLI", "0");
    _putenv_s("HUNMIN_TSF_CANDIDATE_DISPLAY_MAX", "8");
    BeginSug("sin3-p2-basic");
    ASSERT_TRUE(Snap().autoswitch);
    BOOL toggleEat = FALSE;
    Key(HUNMIN_TSF_VIRTUAL_HANGEUL, &toggleEat);
    ASSERT_FALSE(Snap().hangulMode);
    TypeSug("recieve");
    HunminTsfSnapshot s = Snap();
    ASSERT_TRUE(s.suggestActive) << "Latin layer presents candidates under autoswitch ON";
    ASSERT_FALSE(s.suggestRows.empty());
    int helloRow = -1;
    for (size_t i = 0; i < s.suggestRows.size(); ++i)
        if (s.suggestRows[i] == "receive") helloRow = (int)i;
    std::string rowsDump;
    for (const auto &r : s.suggestRows) rowsDump += "[" + r + "]";
    ASSERT_GE(helloRow, 0) << "recieve correction offers receive, rows=" << rowsDump;
    for (const auto &line : s.suggestDisplayRows)
        EXPECT_NE(line.find(L'%'), std::wstring::npos);
#ifdef HUNMIN_SUGGESTION_RECORD
    {
        RingViewV2 rv = ReadRingV2();
        ASSERT_TRUE(rv.ok);
        uint64_t maxSid = 0;
        for (const auto &rec : rv.records)
            if (rec.v1.sid > maxSid) maxSid = rec.v1.sid;
        const hunmin_suggestion_record_v2 *typo = nullptr;
        for (const auto &rec : rv.records)
            if (!typo && rec.v1.sid == maxSid && rec.v1.ok[0] == 't') typo = &rec;
        ASSERT_NE(typo, nullptr) << "Latin typo row recorded in latest round";
        EXPECT_STREQ("latin", typo->v1.mode);
        EXPECT_STREQ("sin3-p2-basic", typo->v1.lay);
        EXPECT_TRUE(typo->v1.has_llay);
        EXPECT_STREQ("us-qwerty", typo->v1.llay);
        EXPECT_STREQ("latin", typo->cl);
        EXPECT_EQ(typo->co, 0);
        EXPECT_STREQ("dictionary", typo->ck);
        EXPECT_STREQ("transposition-rollover", typo->v1.cause);
        EXPECT_STREQ("key", typo->v1.eu);
        EXPECT_EQ(typo->v1.ei, 3);
        EXPECT_EQ(typo->v1.ew, 7);
        EXPECT_STREQ("middle", typo->v1.ep);
        EXPECT_EQ(typo->v1.ed, 1);
        EXPECT_STREQ("relative-shown-softmax-v2", typo->cv);
        EXPECT_STREQ("none", typo->mc);
        EXPECT_LE(typo->cf, 100);
    }
#endif
    ASSERT_TRUE(svc->ChooseSuggestionAt(ctx, helloRow));
    EXPECT_EQ(utf8(ctx->compositionText), std::string("receive "));
    EXPECT_FALSE(Snap().hangulMode) << "same-language Latin selection keeps Latin";
    EXPECT_EQ(hunmin_buffered_preedit_take_judgement(Snap().layer), -1);
#ifdef HUNMIN_SUGGESTION_RECORD
    {
        RingViewV2 rv = ReadRingV2();
        ASSERT_TRUE(rv.ok);
        const hunmin_suggestion_record_v2 *kept = LatestKeptV2(rv);
        ASSERT_NE(kept, nullptr);
        EXPECT_STREQ("latin", kept->v1.mode);
        EXPECT_STREQ("none", kept->mc) << "same-language kept mc none";
        EXPECT_STREQ("latin", kept->cl);
        EXPECT_EQ(kept->co, 0);
    }
#endif
    Teardown();

    /* Hangul ON: opposite Latin candidate selection switches Hangul->Latin
     * and records mode=hangul, cl=latin, co=1, mc=latin. */
    BeginSug("sin3-p2-basic");
    TypeSug("hello");
    s = Snap();
    ASSERT_TRUE(s.suggestActive);
    int row = -1;
    for (size_t i = 0; i < s.suggestRows.size(); ++i)
        if (s.suggestRows[i] == "hello") row = (int)i;
    ASSERT_GE(row, 0) << "opposite Latin hello offered in Hangul layer";
    ASSERT_TRUE(svc->ChooseSuggestionAt(ctx, row));
    EXPECT_EQ(utf8(ctx->compositionText), std::string("hello "));
    EXPECT_FALSE(Snap().hangulMode) << "opposite Latin selection switched to Latin";
    EXPECT_EQ(hunmin_buffered_preedit_take_judgement(Snap().layer), -1);
#ifdef HUNMIN_SUGGESTION_RECORD
    {
        RingViewV2 rv = ReadRingV2();
        ASSERT_TRUE(rv.ok);
        const hunmin_suggestion_record_v2 *kept = LatestKeptV2(rv);
        ASSERT_NE(kept, nullptr);
        EXPECT_STREQ("hangul", kept->v1.mode);
        EXPECT_STREQ("latin", kept->cl);
        EXPECT_EQ(kept->co, 1);
        EXPECT_STREQ("latin", kept->mc);
    }
#endif
    Teardown();
}

/* 15b. Latin commit-unit gating: word-unit holds and replaces the whole
 * word; syllable unit has no replaceable held span, so no Latin candidates
 * appear and typed text is never rewritten. */
TEST_F(SuggestionTest, LatinCommitUnitGatingWordUnitAndSyllable) {
    _putenv_s("HUNMIN_TSF_AUTOSWITCH", "1");
    _putenv_s("HUNMIN_TSF_CANDIDATE_MIN_MARGIN_MILLI", "0");
    _putenv_s("HUNMIN_TSF_COMMIT_UNIT", "syllable");
    BeginSug("sin3-p2-basic");
    /* ReqMode/issue #207: the per-syllable policy switches autoswitch off. */
    EXPECT_FALSE(Snap().autoswitch) << "syllable commit unit has no autoswitch";
    BOOL toggleEat = FALSE;
    Key(HUNMIN_TSF_VIRTUAL_HANGEUL, &toggleEat);
    ASSERT_FALSE(Snap().hangulMode);
    TypeSug("helo");
    HunminTsfSnapshot s = Snap();
    EXPECT_FALSE(s.suggestActive) << "syllable unit: no replaceable Latin span";
    EXPECT_EQ(s.suggestEngineCount, 0);
    EXPECT_NE(utf8(ctx->compositionText), std::string("hello"));
    EXPECT_NE(utf8(ctx->doc), std::string("hello"));
    Teardown();

    _putenv_s("HUNMIN_TSF_COMMIT_UNIT", "word");
    BeginSug("sin3-p2-basic");
    ASSERT_TRUE(Snap().autoswitch);
    Key(HUNMIN_TSF_VIRTUAL_HANGEUL, &toggleEat);
    ASSERT_FALSE(Snap().hangulMode);
    TypeSug("recieve");
    s = Snap();
    ASSERT_TRUE(s.suggestActive) << "word unit holds the Latin word and offers receive";
    int row = -1;
    for (size_t i = 0; i < s.suggestRows.size(); ++i)
        if (s.suggestRows[i] == "receive") row = (int)i;
    ASSERT_GE(row, 0);
    ASSERT_TRUE(svc->ChooseSuggestionAt(ctx, row));
    EXPECT_EQ(utf8(ctx->compositionText), std::string("receive "));
    Teardown();
}

/* 16. Autoswitch OFF Latin identity: no Latin candidate window/FE25. */
TEST_F(SuggestionTest, LatinOffIdentityNoLatinCandidates) {
    _putenv_s("HUNMIN_TSF_AUTOSWITCH", "0");
    _putenv_s("HUNMIN_TSF_CANDIDATE_MIN_MARGIN_MILLI", "0");
    BeginSug("sin3-p2-basic");
    ASSERT_FALSE(Snap().autoswitch);
    BOOL toggleEat = FALSE;
    Key(HUNMIN_TSF_VIRTUAL_HANGEUL, &toggleEat);
    ASSERT_FALSE(Snap().hangulMode);
    TypeSug("helo");
    EXPECT_FALSE(Snap().suggestActive) << "OFF Latin layer presents no candidates";
    EXPECT_EQ(Snap().suggestEngineCount, 0);
    EXPECT_EQ(utf8(ctx->compositionText), std::string(""))
        << "OFF Latin passthrough leaves document text to the host";
#ifdef HUNMIN_SUGGESTION_RECORD
    EXPECT_FALSE(ReadRing().ok) << "OFF Latin layer writes no FE25 record";
#endif
    Teardown();
}

/* 16b. #339 mixed Latin stem + Korean particle candidate through the shared
 * TSF deferred candidate path: candidate/3 schedules the mixed pass off the
 * key thread and publishes on the owner thread after FlushPendingDocWrites;
 * shown precomposed, chosen with no mode switch, FE25 ck=mixed record; absent
 * under autoswitch OFF. Uses the committed candidate/3 engine data root. */
TEST_F(SuggestionTest, MixedStemParticleCandidateOnAndOff) {
    const char *kSampleEun = "sample\xEC\x9D\x80";
    _putenv_s("HUNMIN_TSF_AUTOSWITCH", "1");
    _putenv_s("HUNMIN_TSF_CANDIDATE_MIN_MARGIN_MILLI", "0");
    _putenv_s("HUNMIN_TSF_CANDIDATE_DISPLAY_MAX", "8");
    Begin("sin3-p2-basic");
    ASSERT_TRUE(Snap().autoswitch);
    BOOL toggleEat = FALSE;
    Key(HUNMIN_TSF_VIRTUAL_HANGEUL, &toggleEat);
    ASSERT_FALSE(Snap().hangulMode);
    TypeSug("samplejgs");
    HunminTsfSnapshot s = Snap();
    for (int attempt = 0; attempt < 400 && !s.suggestActive; ++attempt) {
        Flush();
        s = Snap();
        if (!s.suggestActive)
            Sleep(5);
    }
    ASSERT_TRUE(s.suggestActive) << "mixed candidate row is shown on the TSF surface";
    int mixedRow = -1;
    for (size_t i = 0; i < s.suggestRows.size(); ++i)
        if (s.suggestRows[i] == std::string(kSampleEun)) mixedRow = (int)i;
    std::string rowsDump;
    for (const auto &r : s.suggestRows) rowsDump += "[" + r + "]";
    ASSERT_GE(mixedRow, 0) << "samplejgs offers sample\xEC\x9D\x80, rows=" << rowsDump;
    ASSERT_TRUE(svc->ChooseSuggestionAt(ctx, mixedRow));
    EXPECT_EQ(utf8(ctx->compositionText), std::string(kSampleEun) + " ");
    EXPECT_FALSE(Snap().hangulMode) << "mixed selection keeps the Latin mode";
    EXPECT_EQ(hunmin_buffered_preedit_take_judgement(Snap().layer), -1);
#ifdef HUNMIN_SUGGESTION_RECORD
    {
        RingViewV2 rv = ReadRingV2();
        ASSERT_TRUE(rv.ok);
        const hunmin_suggestion_record_v2 *kept = LatestKeptV2(rv);
        ASSERT_NE(kept, nullptr);
        EXPECT_STREQ("latin", kept->v1.mode);
        EXPECT_STREQ("latin", kept->cl);
        EXPECT_EQ(kept->co, 0);
        EXPECT_STREQ("mixed", kept->ck);
        EXPECT_STREQ("none", kept->mc);
        EXPECT_STREQ("completion", kept->v1.ok);
        EXPECT_STREQ("relative-shown-softmax-v2", kept->cv);
    }
#endif
    Teardown();

    /* OFF Latin identity: no mixed candidate/row/record. */
    _putenv_s("HUNMIN_TSF_AUTOSWITCH", "0");
    Begin("sin3-p2-basic");
    ASSERT_FALSE(Snap().autoswitch);
    toggleEat = FALSE;
    Key(HUNMIN_TSF_VIRTUAL_HANGEUL, &toggleEat);
    ASSERT_FALSE(Snap().hangulMode);
    TypeSug("samplejgs");
    Flush();
    Sleep(50);
    Flush();
    s = Snap();
    EXPECT_FALSE(s.suggestActive) << "OFF Latin layer presents no mixed candidate";
    EXPECT_EQ(s.suggestEngineCount, 0);
    EXPECT_EQ(s.suggestShownCount, 0);
#ifdef HUNMIN_SUGGESTION_RECORD
    EXPECT_FALSE(ReadRing().ok) << "OFF Latin layer writes no mixed FE25 record";
#endif
    Teardown();
}

/* 17. Person-owned user dictionary loaded at layer creation/rebuild. */
TEST_F(SuggestionTest, UserDictionaryLoadedAtLayerRebuild) {
    const std::string dict = (localApp_ / "user-words.txt").string();
    {
        std::ofstream f(dict, std::ios::binary | std::ios::trunc);
        f << "mycustomword\n";
    }
    _putenv_s("HUNMIN_USER_DICT", dict.c_str());
    BeginSug("sin3-p2-basic");
    HunminTsfSnapshot s = Snap();
    ASSERT_TRUE(s.layer);
    EXPECT_EQ(hunmin_buffered_preedit_english_valid(s.layer, "mycustomword"), 1)
        << "user dictionary loaded read-only at layer rebuild";
    Teardown();
}

/* 18. Queued selected candidate: Backspace before settlement is
 * backspace-undone with mc=none and discards the local pending judgement. */
TEST_F(SuggestionTest, QueuedCandidateBackspaceUndoneDiscardsPending) {
#ifdef HUNMIN_SUGGESTION_RECORD
    _putenv_s("HUNMIN_TSF_CANDIDATE_MIN_MARGIN_MILLI", "0");
    BeginSug("sin3-p2-basic", true);
    TypeSug("k");
    ASSERT_TRUE(Snap().suggestActive);
    ASSERT_TRUE(svc->ChooseSuggestionAt(ctx, 0)); /* queued selected-uncommitted */
    BOOL eat = FALSE;
    Key(VK_BACK, &eat);
    Flush();
    RingViewV2 rv = ReadRingV2();
    ASSERT_TRUE(rv.ok);
    const hunmin_suggestion_record_v2 *undone = nullptr;
    for (const auto &rec : rv.records)
        if (strcmp(rec.v1.oc, "backspace-undone") == 0) undone = &rec;
    ASSERT_NE(undone, nullptr) << "queued selection removed by Backspace settles backspace-undone";
    EXPECT_STREQ("none", undone->mc);
    EXPECT_TRUE(undone->v1.has_sd);
    EXPECT_EQ(hunmin_buffered_preedit_take_judgement(Snap().layer), -1);
    Teardown();
#else
    GTEST_SKIP() << "HUNMIN_SUGGESTION_RECORD build only";
#endif
}

/* 19. FE23: null thread-manager focus loss (temporary window switch) keeps
 * the in-flight word, composition, suggestion and pending FE25 round; repeated
 * focus loss is a no-op, and the same context can continue/choose on return. */
TEST_F(SuggestionTest, NullThreadFocusLossRetainsSuggestionAndCompositionForReturn) {
    BeginSug("sin3-p2-basic");
    TypeSug("kfh");
    ASSERT_TRUE(Snap().suggestActive);
    ASSERT_TRUE(ctx->compositionActive);
    ASSERT_FALSE(ctx->compositionText.empty());
    const HunminTsfSnapshot before = Snap();
    const std::wstring docBefore = ctx->doc;
    const std::wstring compBefore = ctx->compositionText;
    const int endsBefore = ctx->compositionEnds;
    const size_t insertsBefore = ctx->insertions.size();
#ifdef HUNMIN_SUGGESTION_RECORD
    ASSERT_GT(ReadRing().records.size(), (size_t)0);
#endif

    ASSERT_EQ(tm->SetFocus(nullptr), S_OK);
    svc->OnSetFocus(static_cast<ITfDocumentMgr *>(nullptr), dm);
    HunminTsfSnapshot s = Snap();
    EXPECT_EQ(s.display, before.display);
    EXPECT_EQ(s.finished, before.finished);
    EXPECT_EQ(s.composing, before.composing);
    EXPECT_EQ(s.composition, before.composition);
    EXPECT_NE(s.composition, nullptr);
    EXPECT_TRUE(s.suggestActive);
    EXPECT_EQ(s.suggestShownCount, before.suggestShownCount);
    EXPECT_EQ(s.suggestRows, before.suggestRows);
    EXPECT_EQ(ctx->compositionEnds, endsBefore) << "the live composition is not ended";
    EXPECT_EQ(ctx->compositionText, compBefore);
    EXPECT_TRUE(ctx->compositionActive);
    EXPECT_EQ(ctx->doc, docBefore) << "focus loss writes nothing";
    EXPECT_EQ(ctx->insertions.size(), insertsBefore);
#ifdef HUNMIN_SUGGESTION_RECORD
    {
        RingView r = ReadRing();
        ASSERT_TRUE(r.ok);
        const hunmin_suggestion_record *r0 = LatestRank(r, 0);
        ASSERT_NE(r0, nullptr);
        EXPECT_STREQ("pending", r0->oc) << "pending suggestion survives focus loss";
    }
#endif
    const uint64_t refusedBefore = Snap().suggestRefusedDeliveries;
    svc->OnSetFocus(FALSE); /* idempotent with the key-sink path */
    svc->OnSetFocus(static_cast<ITfDocumentMgr *>(nullptr), dm);
    EXPECT_EQ(ctx->compositionEnds, endsBefore) << "no composition end";
    EXPECT_EQ(Snap().suggestRefusedDeliveries, refusedBefore) << "no settlement/refusal";
    EXPECT_EQ(ctx->doc, docBefore);
    // Return to the same document/context: candidate selection continues.
    ASSERT_EQ(tm->SetFocus(dm), S_OK);
    svc->OnSetFocus(dm, nullptr);
    ASSERT_TRUE(Snap().suggestActive);
    ASSERT_TRUE(svc->ChooseSuggestionAt(ctx, 0));
    Flush();
    EXPECT_EQ(Snap().suggestRefusedDeliveries, refusedBefore);
    Teardown();
}

/* FE23: a live Hanja candidate window/session is candidate state too;
 * temporary focus loss preserves it and the composition, and the same context
 * can continue after return. */
TEST_F(SuggestionTest, NullThreadFocusLossRetainsHanjaCandidateWindow) {
    _putenv_s("HUNMIN_TSF_CANDIDATE_MIN_MARGIN_MILLI", "0");
    BeginSug("sin3-p2-basic");
    TypeSug("kf");
    ASSERT_TRUE(Snap().suggestActive);
    Key(VK_HANJA);
    ASSERT_TRUE(Snap().candActive);
    ASSERT_FALSE(Snap().suggestActive);
    ASSERT_TRUE(ctx->compositionActive);
    const HunminTsfSnapshot before = Snap();
    const std::wstring docBefore = ctx->doc;
    const int endsBefore = ctx->compositionEnds;

    ASSERT_EQ(tm->SetFocus(nullptr), S_OK);
    svc->OnSetFocus(static_cast<ITfDocumentMgr *>(nullptr), dm);
    HunminTsfSnapshot s = Snap();
    EXPECT_TRUE(s.candActive);
    EXPECT_EQ(s.candCount, before.candCount);
    EXPECT_EQ(s.display, before.display);
    EXPECT_EQ(ctx->compositionEnds, endsBefore);
    EXPECT_TRUE(ctx->compositionActive);
    EXPECT_EQ(ctx->doc, docBefore);
    ASSERT_EQ(tm->SetFocus(dm), S_OK);
    svc->OnSetFocus(dm, nullptr);
    Key(VK_ESCAPE); /* the preserved candidate flow still handles keys */
    EXPECT_FALSE(Snap().candActive);
    Teardown();
}

/* FE23: a deferred mixed pass is parked during temporary focus loss (no
 * publish/mutation while unfocused) and preserved across return: after focus
 * returns, polling publishes the mixed candidate into the same editor. */
TEST_F(SuggestionTest, NullThreadFocusLossParksMixedWorkQuietlyAndPublishesOnReturn) {
    const char *kSampleEun = "sample\xEC\x9D\x80";
    _putenv_s("HUNMIN_TSF_AUTOSWITCH", "1");
    _putenv_s("HUNMIN_TSF_CANDIDATE_MIN_MARGIN_MILLI", "0");
    _putenv_s("HUNMIN_TSF_CANDIDATE_DISPLAY_MAX", "8");
    _putenv_s("HUNMIN_TSF_INTERIM", "");
    Begin("sin3-p2-basic");
    ASSERT_TRUE(Snap().autoswitch);
    BOOL toggleEat = FALSE;
    Key(HUNMIN_TSF_VIRTUAL_HANGEUL, &toggleEat);
    ASSERT_FALSE(Snap().hangulMode);
    TypeSug("samplejgs");
    const HunminTsfSnapshot before = Snap();
    ASSERT_FALSE(before.display.empty());

    ASSERT_EQ(tm->SetFocus(nullptr), S_OK);
    svc->OnSetFocus(static_cast<ITfDocumentMgr *>(nullptr), dm);
    const std::vector<std::string> rowsBefore = Snap().suggestRows;
    const bool activeBefore = Snap().suggestActive;
    /* Poll while unfocused: no mixed publication or candidate mutation. */
    for (int i = 0; i < 40; ++i) {
        Flush();
        Sleep(5);
        EXPECT_EQ(Snap().display, before.display) << "display changed while unfocused at poll " << i;
        EXPECT_EQ(Snap().suggestRows, rowsBefore) << "candidate rows mutated while unfocused at poll " << i;
        EXPECT_EQ(Snap().suggestActive, activeBefore) << "candidate visibility changed while unfocused at poll " << i;
    }

    ASSERT_EQ(tm->SetFocus(dm), S_OK);
    svc->OnSetFocus(dm, nullptr);
    HunminTsfSnapshot s = Snap();
    int mixedRow = -1;
    for (int attempt = 0; attempt < 400; ++attempt) {
        Flush();
        s = Snap();
        for (size_t i = 0; i < s.suggestRows.size(); ++i)
            if (s.suggestRows[i] == std::string(kSampleEun)) mixedRow = (int)i;
        if (mixedRow >= 0)
            break;
        Sleep(5);
    }
    ASSERT_GE(mixedRow, 0) << "preserved mixed candidate was not published after return";
    EXPECT_EQ(Snap().display, before.display);
    EXPECT_TRUE(svc->ChooseSuggestionAt(ctx, mixedRow));
    Teardown();
}

/* Issue #512 / FE23: focus loss followed by a different document must not
 * inherit the discarded document's context ring. */
TEST_F(SuggestionTest, FocusLossThenDifferentDocumentDoesNotInheritContextRing) {
    BeginSug("sin3-p2-basic");
    TypeSug("k");
    ASSERT_TRUE(Snap().suggestActive);
    const double baseline = CandidateScoreOf(kGada);
    ASSERT_NE(baseline, -1.0);
    ASSERT_TRUE(svc->ChooseSuggestionAt(ctx, 0)); /* ring holds the chosen word */
    TypeSug("k");
    ASSERT_TRUE(Snap().suggestActive);
    const double withRing = CandidateScoreOf(kGada);
    ASSERT_NE(withRing, baseline) << "fixture: chosen word changes the context score";

    const HunminTsfSnapshot aBefore = Snap();
    const std::string aDoc = utf8(ctx->doc);
    ASSERT_EQ(tm->SetFocus(nullptr), S_OK);
    svc->OnSetFocus(static_cast<ITfDocumentMgr *>(nullptr), dm);
    EXPECT_EQ(Snap().display, aBefore.display);
    EXPECT_TRUE(Snap().suggestActive) << "temporary focus loss preserves A's suggestion";

    tsfmock::MockContext *ctx2 = new tsfmock::MockContext();
    tsfmock::MockDocumentMgr *dm2 = new tsfmock::MockDocumentMgr(ctx2);
    ASSERT_EQ(tm->SetFocus(dm2), S_OK);
    svc->OnSetFocus(dm2, nullptr);
    EXPECT_TRUE(Snap().display.empty()) << "new document starts fresh";
    BOOL eat = FALSE;
    svc->OnTestKeyDown(ctx2, 'K', 0, &eat);
    svc->OnKeyDown(ctx2, 'K', 0, &eat);
    ASSERT_TRUE(Snap().suggestActive);
    EXPECT_NEAR(CandidateScoreOf(kGada), baseline, 1e-9)
        << "old document context ring has no effect in the new document";

    // Returning to A restores A's preserved layer/word/candidate state; B's
    // input did not contaminate it.
    ASSERT_EQ(tm->SetFocus(dm), S_OK);
    svc->OnSetFocus(dm, nullptr);
    EXPECT_EQ(Snap().display, aBefore.display);
    EXPECT_EQ(utf8(ctx->doc), aDoc);
    // Candidate selection remains continuable on the preserved document too.
    EXPECT_TRUE(Snap().suggestActive);
    EXPECT_TRUE(svc->ChooseSuggestionAt(ctx, 0));
    Flush();

    tm->SetFocus(nullptr);
    dm2->Release();
    ctx2->Release();
    Teardown();
}

/* FE23: a queued selected interim candidate drain is deferred across temporary
 * focus loss and completes as kept on return; it is not cancelled into UNKNOWN
 * and writes nothing while unfocused. */
TEST_F(SuggestionTest, NullThreadFocusLossRetainsSelectedPendingUntilReturn) {
    BeginSug("sin3-p2-basic", true);
    TypeSug("k");
    ASSERT_TRUE(Snap().suggestActive);
    ASSERT_TRUE(svc->ChooseSuggestionAt(ctx, 0)); /* queued selected-uncommitted */
    const std::string before = utf8(ctrl_.doc());
    const uint64_t refusedBefore = Snap().suggestRefusedDeliveries;

    ASSERT_EQ(tm->SetFocus(nullptr), S_OK);
    svc->OnSetFocus(static_cast<ITfDocumentMgr *>(nullptr), dm);
    EXPECT_EQ(utf8(ctrl_.doc()), before) << "focus loss must not write the queued span";
    Flush();
    EXPECT_EQ(utf8(ctrl_.doc()), before) << "flush while unfocused must not write";
    EXPECT_EQ(Snap().suggestRefusedDeliveries, refusedBefore)
        << "temporary focus loss must not refuse the drain";

    ASSERT_EQ(tm->SetFocus(dm), S_OK);
    svc->OnSetFocus(dm, nullptr);
    Flush();
    EXPECT_NE(utf8(ctrl_.doc()), before) << "the drain completes on return";
    EXPECT_EQ(Snap().suggestRefusedDeliveries, refusedBefore);
    Flush();
    EXPECT_EQ(Snap().suggestRefusedDeliveries, refusedBefore)
        << "a repeated flush never settles twice";
#ifdef HUNMIN_SUGGESTION_RECORD
    {
        RingView r = ReadRing();
        ASSERT_TRUE(r.ok);
        const hunmin_suggestion_record *rec = LatestRank(r, 0);
        ASSERT_NE(rec, nullptr);
        EXPECT_STREQ("kept", rec->oc);
        EXPECT_TRUE(rec->has_sd);
    }
#endif
    Teardown();
}

/* FE23: a queued regular interim write/boundary drain is parked over temporary
 * focus loss, writes nothing while unfocused, and completes on return to the
 * same editor/control. */
TEST_F(SuggestionTest, InterimPendingWriteAndDrainDeferredUntilReturn) {
    /* Pending consumed key write (kPendingWrite). */
    BeginSug("sin3-p2-basic", true);
    BOOL eat = FALSE;
    Key('K', &eat); /* OnKeyDown posts InterimWrite; do not flush */
    ASSERT_TRUE(eat);
    const std::wstring writeDocBefore = ctrl_.doc();
    const size_t writeCountBefore = ctrl_.writeCount();
    ASSERT_EQ(tm->SetFocus(nullptr), S_OK);
    svc->OnSetFocus(static_cast<ITfDocumentMgr *>(nullptr), dm);
    Flush();
    EXPECT_EQ(ctrl_.doc(), writeDocBefore) << "parked write must not alter the document while unfocused";
    EXPECT_EQ(ctrl_.writeCount(), writeCountBefore) << "parked write must not run while unfocused";
    ASSERT_EQ(tm->SetFocus(dm), S_OK);
    svc->OnSetFocus(dm, nullptr);
    Flush();
    EXPECT_EQ(ctrl_.writeCount(), writeCountBefore + 1) << "parked write completes on return";
    EXPECT_NE(ctrl_.doc(), writeDocBefore);
    Teardown();

    /* Pending boundary drain (kPendingDrain). */
    BeginSug("sin3-p2-basic", true);
    TypeSug("k");
    const std::wstring drainDocBefore = ctrl_.doc();
    const size_t drainWritesBefore = ctrl_.writeCount();
    BOOL testEat = TRUE;
    TestKey(VK_SPACE, &testEat); /* test-phase boundary posts the drain */
    ASSERT_FALSE(testEat);
    ASSERT_EQ(tm->SetFocus(nullptr), S_OK);
    svc->OnSetFocus(static_cast<ITfDocumentMgr *>(nullptr), dm);
    Flush();
    EXPECT_EQ(ctrl_.doc(), drainDocBefore) << "parked boundary drain must not alter the document while unfocused";
    EXPECT_EQ(ctrl_.writeCount(), drainWritesBefore) << "parked boundary drain must not run while unfocused";
    ASSERT_EQ(tm->SetFocus(dm), S_OK);
    svc->OnSetFocus(dm, nullptr);
    Flush();
    EXPECT_TRUE(Snap().display.empty()) << "parked boundary drain completes on return";
    EXPECT_EQ(ctrl_.writeCount(), drainWritesBefore);
    Teardown();

    /* Key-sink focus loss defers the same way. */
    BeginSug("sin3-p2-basic", true);
    Key('K', &eat);
    ASSERT_TRUE(eat);
    const std::wstring sinkDocBefore = ctrl_.doc();
    const size_t sinkWritesBefore = ctrl_.writeCount();
    svc->OnSetFocus(FALSE);
    Flush();
    EXPECT_EQ(ctrl_.doc(), sinkDocBefore);
    EXPECT_EQ(ctrl_.writeCount(), sinkWritesBefore);
    svc->OnSetFocus(TRUE);
    Flush();
    EXPECT_EQ(ctrl_.writeCount(), sinkWritesBefore + 1);
    Teardown();
}

/* FE23: the posted delivery path's focus guard parks a pending consumed-key
 * write when focus leaves the thread manager without an OnSetFocus callback
 * (tm->SetFocus(nullptr)), and runs it once focus returns to the same document. */
TEST_F(SuggestionTest, DispatchFocusGuardDefersPendingInterimWriteUntilReturn) {
    BeginSug("sin3-p2-basic", true);
    ctrl_.Reset();
    BOOL eat = FALSE;
    Key('K', &eat); /* posts InterimWrite; no Flush yet */
    ASSERT_TRUE(eat);
    ASSERT_FALSE(Snap().display.empty()) << "a word is in flight before focus leaves";
    const HunminTsfSnapshot before = Snap();
    const std::wstring docBefore = ctrl_.doc();
    const size_t writesBefore = ctrl_.writeCount();

    ASSERT_EQ(tm->SetFocus(nullptr), S_OK); /* no svc->OnSetFocus callback */
    Flush();
    EXPECT_EQ(ctrl_.doc(), docBefore) << "focus-guarded dispatch wrote nothing while unfocused";
    EXPECT_EQ(ctrl_.writeCount(), writesBefore) << "parked pending write never ran while unfocused";
    EXPECT_EQ(Snap().display, before.display) << "the preserved word survives the focus guard";

    ASSERT_EQ(tm->SetFocus(dm), S_OK);
    Flush();
    EXPECT_EQ(ctrl_.writeCount(), writesBefore + 1) << "pending write completes after focus returns";
    Teardown();
}

/* FE23: same direct Dispatch focus guard for a queued interim boundary drain
 * (kPendingDrain). */
TEST_F(SuggestionTest, DispatchFocusGuardDefersPendingInterimDrainUntilReturn) {
    BeginSug("sin3-p2-basic", true);
    ctrl_.Reset();
    TypeSug("k");
    BOOL testEat = TRUE;
    TestKey(VK_SPACE, &testEat); /* test-phase boundary posts the drain */
    ASSERT_FALSE(testEat);
    const HunminTsfSnapshot before = Snap();
    const std::wstring docBefore = ctrl_.doc();
    const size_t writesBefore = ctrl_.writeCount();

    ASSERT_EQ(tm->SetFocus(nullptr), S_OK); /* no svc->OnSetFocus callback */
    Flush();
    EXPECT_EQ(ctrl_.doc(), docBefore) << "focus-guarded dispatch wrote nothing while unfocused";
    EXPECT_EQ(ctrl_.writeCount(), writesBefore) << "parked boundary drain never ran while unfocused";
    EXPECT_EQ(Snap().display, before.display) << "the preserved word survives the focus guard";

    ASSERT_EQ(tm->SetFocus(dm), S_OK);
    Flush();
    EXPECT_TRUE(Snap().display.empty()) << "pending drain completes after focus returns";
    EXPECT_EQ(ctrl_.writeCount(), writesBefore);
    Teardown();
}

/* FE23: the Dispatch focus guard defers a queued candidate drain across
 * temporary focus loss; on return it completes the selected delivery (kept)
 * and never refuses it. */
TEST_F(SuggestionTest, DispatchFocusGuardDefersPendingCandidateDrainUntilReturn) {
    BeginSug("sin3-p2-basic", true);
    ctrl_.Reset();
    TypeSug("k");
    ASSERT_TRUE(Snap().suggestActive);
    ASSERT_TRUE(svc->ChooseSuggestionAt(ctx, 0)); /* queued selected-uncommitted */
    const HunminTsfSnapshot before = Snap();
    const std::string beforeDoc = utf8(ctrl_.doc());
    const size_t writesBefore = ctrl_.writeCount();
    const uint64_t refusedBefore = Snap().suggestRefusedDeliveries;

    ASSERT_EQ(tm->SetFocus(nullptr), S_OK); /* no svc->OnSetFocus callback */
    Flush();
    EXPECT_EQ(utf8(ctrl_.doc()), beforeDoc) << "focus-guarded dispatch wrote nothing while unfocused";
    EXPECT_EQ(ctrl_.writeCount(), writesBefore) << "parked candidate drain never ran while unfocused";
    EXPECT_EQ(Snap().suggestRefusedDeliveries, refusedBefore)
        << "temporary focus guard must not refuse the preserved drain";
    EXPECT_EQ(Snap().display, before.display);

    ASSERT_EQ(tm->SetFocus(dm), S_OK);
    Flush();
    EXPECT_EQ(ctrl_.writeCount(), writesBefore + 1) << "candidate drain completes after focus returns";
    EXPECT_EQ(Snap().suggestRefusedDeliveries, refusedBefore);
#ifdef HUNMIN_SUGGESTION_RECORD
    {
        RingView r = ReadRing();
        ASSERT_TRUE(r.ok);
        const hunmin_suggestion_record *rec = LatestRank(r, 0);
        ASSERT_NE(rec, nullptr);
        EXPECT_STREQ("kept", rec->oc);
        EXPECT_TRUE(rec->has_sd);
    }
#endif
    Teardown();
}

/* FE23: a non-null different-document switch parks the old document's pending
 * regular interim writes/drains instead of letting them write the old or the
 * new document; returning to the old document resumes the pending operation on
 * its own control. */
TEST_F(SuggestionTest, DifferentDocumentSwitchParksPendingInterimWrites) {
    for (int drain = 0; drain < 2; ++drain) {
        SCOPED_TRACE(drain ? "pending boundary drain" : "pending consumed-key write");
        BeginSug("sin3-p2-basic", true);
        ctrl_.Reset();
        TypeSug("k");
        ASSERT_FALSE(Snap().display.empty());
        if (drain) {
            BOOL testEat = TRUE;
            TestKey(VK_SPACE, &testEat);
            ASSERT_FALSE(testEat);
        } else {
            BOOL eat = FALSE;
            Key('K', &eat);
            ASSERT_TRUE(eat);
        }
        const HunminTsfSnapshot aBefore = Snap();
        const std::wstring oldDoc = ctrl_.doc();
        const size_t oldWrites = ctrl_.writeCount();
        tsfmock::MockContext *ctx2 = new tsfmock::MockContext();
        tsfmock::MockDocumentMgr *dm2 = new tsfmock::MockDocumentMgr(ctx2);
        ASSERT_EQ(tm->SetFocus(dm2), S_OK);
        svc->OnSetFocus(dm2, nullptr); /* non-null different-document switch */
        EXPECT_EQ(ctrl_.doc(), oldDoc) << "switch itself wrote nothing into the old control";
        EXPECT_EQ(ctrl_.writeCount(), oldWrites);
        EXPECT_TRUE(Snap().display.empty()) << "new document starts with fresh isolated state";
        Flush();
        EXPECT_EQ(ctrl_.doc(), oldDoc) << "flush while the new document is active wrote nothing to the old control";
        EXPECT_EQ(ctrl_.writeCount(), oldWrites);

        // Returning to the old document restores its layer and parked pending
        // operation; the pending write then runs on the old document's control.
        ASSERT_EQ(tm->SetFocus(dm), S_OK);
        svc->OnSetFocus(dm, nullptr);
        EXPECT_EQ(Snap().display, aBefore.display) << "old document's layer/word restored";
        Flush();
        if (drain) {
            EXPECT_TRUE(Snap().display.empty()) << "parked boundary drain completed on return";
            EXPECT_EQ(ctrl_.writeCount(), oldWrites);
        } else {
            EXPECT_EQ(ctrl_.writeCount(), oldWrites + 1) << "parked pending write ran on return";
        }
        Teardown();
        ctx2->Release();
        dm2->Release();
    }
}

/* Issue #512 follow-up / FE23: a same-document view switch also cancels the
 * old pending write/drain/span while preserving the same-document layer and
 * context ring (the FE23 same-document branch is not turned into a reset). */
TEST_F(SuggestionTest, SameDocumentSwitchCancelsPendingInterimWritesAndPreservesLayer) {
    for (int drain = 0; drain < 2; ++drain) {
        SCOPED_TRACE(drain ? "pending boundary drain" : "pending consumed-key write");
        BeginSug("sin3-p2-basic", true);
        ctrl_.Reset();
        TypeSug("k");
        ASSERT_FALSE(Snap().display.empty());
        if (drain) {
            BOOL testEat = TRUE;
            TestKey(VK_SPACE, &testEat);
            ASSERT_FALSE(testEat);
        } else {
            BOOL eat = FALSE;
            Key('K', &eat);
            ASSERT_TRUE(eat);
        }
        const std::wstring oldDoc = ctrl_.doc();
        const size_t oldWrites = ctrl_.writeCount();
        tsfmock::MockContext *ctx2 = new tsfmock::MockContext();
        ctx2->docMgr = ctx->docMgr; /* same document, another view */
        svc->SettleOldDocumentNotes(ctx2);
        EXPECT_EQ(ctrl_.doc(), oldDoc) << "same-document switch itself wrote nothing into the old control";
        EXPECT_EQ(ctrl_.writeCount(), oldWrites);
        EXPECT_FALSE(Snap().display.empty()) << "same-document view switch preserved the layer/context";
        Flush();
        EXPECT_EQ(ctrl_.doc(), oldDoc) << "later flush wrote nothing into the old control";
        EXPECT_EQ(ctrl_.writeCount(), oldWrites);
        ctrl_.Reset();
        Flush();
        EXPECT_TRUE(ctrl_.doc().empty()) << "later flush wrote nothing into the new control";
        EXPECT_EQ(ctrl_.writeCount(), 0u);
        Teardown();
        ctx2->Release();
    }
}

/* Issue #512 validation rec 5 (HUNMIN_SUGGESTION_RECORD): when the selection
 * record write fails, a queued interim candidate drain carries seq 0 and no
 * row is marked selected; focus-loss cleanup must still settle the original
 * pending round UNKNOWN rather than dropping tracking with it left pending. */
TEST_F(SuggestionTest, StaleSelectQueuedDrainFocusCleanupSettlesOriginalPendingRound) {
#ifdef HUNMIN_SUGGESTION_RECORD
    BeginSug("sin3-p2-basic", true);
    ctrl_.Reset();
    TypeSug("k");
    ASSERT_TRUE(Snap().suggestActive);
    {
        RingView before = ReadRing();
        ASSERT_TRUE(before.ok);
        bool sawPending = false;
        for (const auto &rec : LatestRound(before))
            if (std::string(rec.oc) == "pending") sawPending = true;
        ASSERT_TRUE(sawPending) << "fixture: the original round is pending";
    }
    const std::string keyPath = RingDir() + "\\suggestion-key";
    const std::string holdPath = keyPath + ".hold";
    std::error_code ec;
    ASSERT_TRUE(std::filesystem::exists(keyPath)) << "fixture: suggestion key file exists";
    std::filesystem::rename(keyPath, holdPath, ec);
    ASSERT_FALSE(ec) << "could not hold key file: " << ec.message();

    ASSERT_TRUE(svc->ChooseSuggestionAt(ctx, 0)) << "choose still delivers on stale select";
    EXPECT_EQ(Snap().suggestStaleSelect, 1u);
    std::error_code ec2;
    std::filesystem::rename(holdPath, keyPath, ec2);
    ASSERT_FALSE(ec2) << "could not restore key file: " << ec2.message();

    const uint64_t refusedBefore = Snap().suggestRefusedDeliveries;
    svc->Deactivate(); /* explicit teardown cancels the queued drain */
    Flush();
    EXPECT_EQ(Snap().suggestRefusedDeliveries, refusedBefore + 1);
    RingView after = ReadRing();
    ASSERT_TRUE(after.ok);
    const auto latest = LatestRound(after);
    ASSERT_FALSE(latest.empty());
    for (const auto &rec : latest)
        EXPECT_STREQ("unknown", rec.oc)
            << "focus-loss cleanup settled the original pending round, not left it pending";
    Teardown();
#else
    GTEST_SKIP() << "HUNMIN_SUGGESTION_RECORD build only";
#endif
}

/* FE23: an unfocused key passes through without consuming a queued candidate,
 * dropping its deferred drain or flushing pending writes; the preserved work
 * completes on return. */
TEST_F(SuggestionTest, UnfocusedKeyDoesNotMutateQueuedCandidateOrDrain) {
    BeginSug("sin3-p2-basic", true);
    TypeSug("k");
    ASSERT_TRUE(Snap().suggestActive);
    ASSERT_TRUE(svc->ChooseSuggestionAt(ctx, 0)); /* queued selected-uncommitted */
    const std::string beforeDoc = utf8(ctrl_.doc());
    const size_t writesBefore = ctrl_.writeCount();
    const uint64_t refusedBefore = Snap().suggestRefusedDeliveries;

    ASSERT_EQ(tm->SetFocus(nullptr), S_OK);
    svc->OnSetFocus(static_cast<ITfDocumentMgr *>(nullptr), dm);
    BOOL testEat = TRUE, downEat = TRUE;
    svc->OnTestKeyDown(ctx, VK_BACK, 0, &testEat);
    svc->OnKeyDown(ctx, VK_BACK, 0, &downEat);
    EXPECT_FALSE(testEat) << "unfocused VK_BACK passes through untouched";
    EXPECT_FALSE(downEat);
    EXPECT_EQ(utf8(ctrl_.doc()), beforeDoc);
    EXPECT_EQ(ctrl_.writeCount(), writesBefore);
    EXPECT_EQ(Snap().suggestRefusedDeliveries, refusedBefore);
    Flush();
    EXPECT_EQ(utf8(ctrl_.doc()), beforeDoc) << "unfocused flush stays quiet";
    EXPECT_EQ(ctrl_.writeCount(), writesBefore);

    ASSERT_EQ(tm->SetFocus(dm), S_OK);
    svc->OnSetFocus(dm, nullptr);
    Flush();
    EXPECT_NE(utf8(ctrl_.doc()), beforeDoc) << "preserved drain completes on return";
    EXPECT_GT(ctrl_.writeCount(), writesBefore);
    EXPECT_EQ(Snap().suggestRefusedDeliveries, refusedBefore);
#ifdef HUNMIN_SUGGESTION_RECORD
    {
        RingView r = ReadRing();
        ASSERT_TRUE(r.ok);
        const hunmin_suggestion_record *rec = LatestRank(r, 0);
        ASSERT_NE(rec, nullptr);
        EXPECT_STREQ("kept", rec->oc);
        EXPECT_TRUE(rec->has_sd);
    }
#endif
    Teardown();
}

/* FE23: explicit config apply / Deactivate teardown disposes a parked document
 * completely: its composition is ended and its pending suggestion round is
 * settled (mode-switched / unknown), not left pending. */
TEST_F(SuggestionTest, ParkedDocumentTeardownEndsCompositionAndSettlesPending) {
    for (int configApply = 0; configApply < 2; ++configApply) {
        SCOPED_TRACE(configApply ? "ApplyConfigStore" : "Deactivate");
        BeginSug("sin3-p2-basic");
        TypeSug("kf"); /* 가 composing + suggestion round pending */
        ASSERT_TRUE(Snap().suggestActive);
        const int aEnds = ctx->compositionEnds;
        tsfmock::MockContext *ctxB = new tsfmock::MockContext();
        tsfmock::MockDocumentMgr *dmB = new tsfmock::MockDocumentMgr(ctxB);
        ASSERT_EQ(tm->SetFocus(dmB), S_OK);
        svc->OnSetFocus(dmB, nullptr);
        if (configApply)
            svc->ApplyConfigStore();
        else
            svc->Deactivate();
        EXPECT_EQ(ctx->compositionEnds, aEnds + 1)
            << "parked composition ended on explicit teardown";
        EXPECT_FALSE(ctx->compositionActive);
#ifdef HUNMIN_SUGGESTION_RECORD
        {
            RingView r = ReadRing();
            ASSERT_TRUE(r.ok);
            const hunmin_suggestion_record &rec = Latest(r);
            EXPECT_STREQ(configApply ? "mode-switched" : "unknown", rec.oc);
        }
#endif
        tm->SetFocus(nullptr);
        dmB->Release();
        ctxB->Release();
        Teardown();
    }
}


/* FE27/FE23 (#509): a parked interim consumed-BackSpace restore-only marker
 * belongs to its own pending write, not to service-global state. A normal
 * pending write in another document must not consume the BackSpace marker,
 * and the BackSpace document keeps its marker across the switch. */
TEST_F(SuggestionTest, ParkedInterimRestoreOnlyFlagStaysWithItsOwnPendingWrite) {
#ifdef HUNMIN_SUGGESTION_RECORD
    BeginSug("sin3-p2-basic", true);
    /* Document B: normal consumed key with a posted write left pending. */
    tsfmock::MockContext *ctxB = new tsfmock::MockContext();
    tsfmock::MockDocumentMgr *dmB = new tsfmock::MockDocumentMgr(ctxB);
    ASSERT_EQ(tm->SetFocus(dmB), S_OK);
    svc->OnSetFocus(dmB, nullptr);
    BOOL tEat = FALSE, dEat = FALSE;
    svc->OnTestKeyDown(ctxB, 'K', 0, &tEat);
    svc->OnKeyDown(ctxB, 'K', 0, &dEat);
    Flush();
    ASSERT_TRUE(Snap().suggestActive);
    dEat = FALSE;
    svc->OnTestKeyDown(ctxB, 'F', 0, &tEat);
    svc->OnKeyDown(ctxB, 'F', 0, &dEat); /* consumed normal key; posted write left pending */
    ASSERT_TRUE(dEat);
    BOOL eat = FALSE;

    /* Document A: consumed BackSpace with a posted restore-only write. */
    ASSERT_EQ(tm->SetFocus(dm), S_OK);
    svc->OnSetFocus(dm, nullptr);
    TypeSug("kfh");
    ASSERT_TRUE(Snap().suggestActive);
    eat = FALSE;
    Key(VK_BACK, &eat); /* consumed BackSpace; posted write left pending */
    ASSERT_TRUE(eat);

    /* Return to B without flushing either document: B's normal write settles
     * and must write its own pending round (restore-only false). */
    const uint64_t seqBeforeB = [&] {
        RingView r = ReadRing();
        return r.ok ? r.header.write_seq : 0ull;
    }();
    ASSERT_EQ(tm->SetFocus(dmB), S_OK);
    svc->OnSetFocus(dmB, nullptr);
    Flush();
    RingView rb = ReadRing();
    ASSERT_TRUE(rb.ok);
    EXPECT_GT(rb.header.write_seq, seqBeforeB)
        << "document B's normal settlement consumed document A's restore-only bit";
    EXPECT_STREQ("pending", Latest(rb).oc)
        << "document B's normal settlement writes its own pending round";

    /* Return to A: its parked BackSpace write still carries restore-only true,
     * so the old round settles without writing a new pending round. B's own
     * pending round belongs to B's owner token and must stay untouched
     * (FE25 2027-01-01 owner-scoped rounds). */
    const uint64_t seqBeforeA = rb.header.write_seq;
    ASSERT_EQ(tm->SetFocus(dm), S_OK);
    svc->OnSetFocus(dm, nullptr);
    Flush();
    RingView ra = ReadRing();
    ASSERT_TRUE(ra.ok);
    EXPECT_EQ(ra.header.write_seq, seqBeforeA)
        << "document A's parked BackSpace lost its own restore-only bit";
    EXPECT_STREQ("pending", Latest(ra).oc)
        << "returning to A must not settle B's owner-scoped pending round";

    tm->SetFocus(nullptr);
    dmB->Release();
    ctxB->Release();
    Teardown();
#else
    GTEST_SKIP() << "HUNMIN_SUGGESTION_RECORD build only";
#endif
}

/* FE23 2027-01-01 amendment (implicit teardown): retention-cap eviction must
 * discard the evicted document's parked composition/word instead of
 * force-committing it into a context that may be dead, while settling its open
 * FE25 round as UNKNOWN. The retained map holds eight documents. */
TEST_F(SuggestionTest, LruEvictionDiscardsEvictedWordAndSettlesRoundUnknown) {
    BeginSug("sin3-p2-basic");
    TypeSug("kf"); /* 가 composing + suggestion round pending */
    ASSERT_TRUE(Snap().suggestActive);
    ASSERT_FALSE(ctx->doc.empty()) << "fixture: the native composition is in the document";
    const int endsBefore = ctx->compositionEnds;
#ifdef HUNMIN_SUGGESTION_RECORD
    ASSERT_FALSE(ReadRing().records.empty());
#endif
    std::vector<tsfmock::MockContext *> parkedCtx;
    std::vector<tsfmock::MockDocumentMgr *> parkedDm;
    for (int i = 0; i < 9; ++i) {
        tsfmock::MockContext *c = new tsfmock::MockContext();
        tsfmock::MockDocumentMgr *d = new tsfmock::MockDocumentMgr(c);
        parkedCtx.push_back(c);
        parkedDm.push_back(d);
        ASSERT_EQ(tm->SetFocus(d), S_OK);
        svc->OnSetFocus(d, nullptr);
    }
    /* Nine switches park doc1..doc8 and evict the oldest parked doc0. */
    EXPECT_EQ(ctx->compositionEnds, endsBefore + 1) << "evicted composition ended";
    EXPECT_FALSE(ctx->compositionActive);
    EXPECT_TRUE(ctx->doc.empty()) << "evicted document's word discarded, not force-committed";
    EXPECT_TRUE(ctx->insertions.empty()) << "no force-commit insertion into the evicted document";
#ifdef HUNMIN_SUGGESTION_RECORD
    RingView r = ReadRing();
    ASSERT_TRUE(r.ok);
    const auto latest = LatestRound(r);
    ASSERT_FALSE(latest.empty());
    for (const auto &rec : latest)
        EXPECT_STREQ("unknown", rec.oc) << "evicted document's open round settles UNKNOWN";
#endif
    tm->SetFocus(nullptr);
    for (auto *d : parkedDm)
        d->Release();
    for (auto *c : parkedCtx)
        c->Release();
    Teardown();
}

/* FE27: a same-document view switch reconciles the cached suggestion context
 * (suggestPic_) instead of anchoring the restored suggestion view to the old
 * top context. */
TEST_F(SuggestionTest, SameDocumentViewSwitchRebindsSuggestionContext) {
    BeginSug("sin3-p2-basic", true);
    TypeSug("k");
    ASSERT_TRUE(Snap().suggestActive);
    tsfmock::MockContext *ctx2 = new tsfmock::MockContext();
    ctx2->docMgr = ctx->docMgr; /* same document, another top context/view */
    svc->SettleOldDocumentNotes(ctx2);
    EXPECT_FALSE(Snap().suggestActive);
    const int oldSessions = ctx->sessionCount;
    const int newSessions = ctx2->sessionCount;
    BOOL t = FALSE, d = FALSE;
    svc->OnTestKeyDown(ctx2, 'K', 0, &t);
    svc->OnKeyDown(ctx2, 'K', 0, &d);
    Flush();
    ASSERT_TRUE(Snap().suggestActive);
    EXPECT_EQ(ctx->sessionCount, oldSessions)
        << "the old view received no caret/window session after reconciliation";
    EXPECT_GT(ctx2->sessionCount, newSessions)
        << "the suggestion window anchors to the reconciled view";
    ctx2->Release();
    Teardown();
}

} /* namespace */
