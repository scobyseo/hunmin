/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * Tier F1: the Windows editor-hint lane (issue #344). The shared decision
 * function is pure, so the decision table is asserted here without a host;
 * the TSF-specific read and purge are asserted through the real adapter over
 * the mock GetProperty(GUID_PROP_INPUTSCOPE) channel.
 *
 * Ruling: #333 §9 HINT-engine-role (maintainer, 2026-11-29) -- frontend-local hint mode,
 * ONE shared pure policy function, no engine mode flag and no ABI change.
 * engine-measured against this tree, not a claim about real applications.
 */
#include <gtest/gtest.h>

#include <inputscope.h>
#include <windows.h>

#include "../src/inputscope.h"
#include "../src/tsf.h"
#include "mock-tsf.h"
#include "tsf-keystate-mock.h"
#include "tsf-testdir.h"
#ifdef HUNMIN_SUGGESTION_RECORD
extern "C" {
#include "../../common/suggestion/suggestion_hook.h"
#include "../../common/suggestion/suggestion.h"
#include "../../common/suggestion/suggestion_ring.h"
#include "../../common/session/hunmin_session.h"
}
#include <cstdio>
#include <cstring>
#include <string>
#include <direct.h>
#endif

namespace {

HunminTsfSnapshot Snap(CTextService *s) { return s->Snapshot(); }

struct Service {
    tsfmock::MockThreadMgr *tm = nullptr;
    tsfmock::MockContext *ctx = nullptr;
    tsfmock::MockDocumentMgr *dm = nullptr;
    CTextService *svc = nullptr;

    Service() {
        _putenv_s("HUNMIN_DATA_DIR", HUNMIN_TSF_DATA_DIR);
        _putenv_s(HUNMIN_TSF_ENV_HANGUL_LAYOUT, "dubeolsik");
        _putenv_s(HUNMIN_TSF_ENV_LATIN_LAYOUT, "us-qwerty");
        _putenv_s(HUNMIN_TSF_ENV_AUTOSWITCH, "0");
        g_mockKeyState[VK_SHIFT & 0xFF] = 0;
        tsf_test_register_keystate();
        tm = new tsfmock::MockThreadMgr();
        ctx = new tsfmock::MockContext();
        dm = new tsfmock::MockDocumentMgr(ctx);
        ctx->AddRef();
        svc = new CTextService();
        svc->Activate(tm, 1);
    }
    ~Service() {
        svc->Release();
        ctx->Release();
        dm->Release();
        tm->Release();
    }
};

} // namespace

TEST(TsfInputScopePolicyTest, SecureScopesAreTheOnlyBypass) {
    const InputScope url[] = {IS_URL};
    EXPECT_EQ(hunmin_tsf_editor_hint_from_scopes(url, 1), HUNMIN_EDITOR_HINT_URL);
    EXPECT_EQ(hunmin_editor_hint_should_bypass_engine(HUNMIN_EDITOR_HINT_URL), 0);

    const InputScope pw[] = {IS_PASSWORD};
    const InputScope pin[] = {IS_NUMERIC_PIN};
    EXPECT_EQ(hunmin_tsf_editor_hint_from_scopes(pw, 1), HUNMIN_EDITOR_HINT_PASSWORD);
    EXPECT_EQ(hunmin_tsf_editor_hint_from_scopes(pin, 1), HUNMIN_EDITOR_HINT_PASSWORD);
    EXPECT_EQ(hunmin_editor_hint_should_bypass_engine(HUNMIN_EDITOR_HINT_PASSWORD), 1);

    /* A field may advertise several scopes: a secure one wins wherever it
     * appears, so an app cannot accidentally make its password composable by
     * adding IS_TEXT or IS_URL to the list. */
    const InputScope mixed[] = {IS_URL, IS_TEXT, IS_PASSWORD};
    EXPECT_EQ(hunmin_tsf_editor_hint_from_scopes(mixed, 3), HUNMIN_EDITOR_HINT_PASSWORD);

    /* Fail open: no scopes at all, and scopes nobody ruled on, keep today's
     * composition path. PRIVATE is reported but not a password decision. */
    EXPECT_EQ(hunmin_tsf_editor_hint_from_scopes(nullptr, 0), HUNMIN_EDITOR_HINT_NONE);
    const InputScope priv[] = {IS_PRIVATE};
    EXPECT_EQ(hunmin_tsf_editor_hint_from_scopes(priv, 1), HUNMIN_EDITOR_HINT_PRIVATE);
    EXPECT_EQ(hunmin_editor_hint_should_bypass_engine(HUNMIN_EDITOR_HINT_PRIVATE), 0);
    EXPECT_EQ(hunmin_editor_hint_should_bypass_engine(HUNMIN_EDITOR_HINT_NONE), 0);
}

TEST(TsfInputScopeTest, PasswordFieldPassesKeysInBothPhases) {
    Service f;
    f.ctx->inputScopes = {IS_PASSWORD};

    BOOL eaten = TRUE;
    f.svc->OnTestKeyDown(f.ctx, 'R', 0, &eaten);
    EXPECT_EQ(eaten, FALSE) << "test phase must not claim a password key";
    f.svc->OnKeyDown(f.ctx, 'R', 0, &eaten);
    EXPECT_EQ(eaten, FALSE) << "down phase must deliver the raw key to the app";

    EXPECT_EQ(Snap(f.svc).editorHint, (int)HUNMIN_EDITOR_HINT_PASSWORD);
    EXPECT_TRUE(Snap(f.svc).hintBypass);
    EXPECT_TRUE(Snap(f.svc).display.empty()) << "no preedit was formed";
    EXPECT_EQ(f.ctx->compositionStarts, 0) << "no composition was started";
    EXPECT_TRUE(f.ctx->doc.empty()) << "the adapter delivered no text";
    EXPECT_GE(f.ctx->inputScopeReads, 2) << "both key phases read GUID_PROP_INPUTSCOPE";
}

TEST(TsfInputScopeTest, ANonSecureHintStillComposes) {
    Service f;
    f.ctx->inputScopes = {IS_URL};

    BOOL eaten = FALSE;
    f.svc->OnTestKeyDown(f.ctx, 'R', 0, &eaten);
    EXPECT_EQ(eaten, TRUE);
    f.svc->OnKeyDown(f.ctx, 'R', 0, &eaten);
    EXPECT_EQ(eaten, TRUE);

    EXPECT_EQ(Snap(f.svc).editorHint, (int)HUNMIN_EDITOR_HINT_URL);
    EXPECT_FALSE(Snap(f.svc).hintBypass);
    EXPECT_FALSE(Snap(f.svc).display.empty()) << "the engine still owns a plain URL field";
    EXPECT_EQ(f.ctx->compositionStarts, 1);
}

TEST(TsfInputScopeTest, EnteringAPasswordFieldPurgesWithoutDelivering) {
    Service f;
    f.ctx->inputScopes = {IS_URL};

    BOOL eaten = FALSE;
    f.svc->OnTestKeyDown(f.ctx, 'R', 0, &eaten);
    f.svc->OnKeyDown(f.ctx, 'R', 0, &eaten);
    ASSERT_FALSE(Snap(f.svc).display.empty()) << "the first field composed a word";
    const int endsBefore = f.ctx->compositionEnds;

    /* Same document, new field: the per-key read must see the change. */
    f.ctx->inputScopes = {IS_PASSWORD};
    f.svc->OnTestKeyDown(f.ctx, 'S', 0, &eaten);
    EXPECT_EQ(eaten, FALSE);
    f.svc->OnKeyDown(f.ctx, 'S', 0, &eaten);
    EXPECT_EQ(eaten, FALSE);

    EXPECT_EQ(f.ctx->compositionEnds, endsBefore + 1) << "the live composition ended";
    EXPECT_TRUE(f.ctx->compositionText.empty()) << "it ended empty: no word was fused in";
    EXPECT_TRUE(f.ctx->doc.empty()) << "the pending word was dropped, not delivered or judged";
    EXPECT_TRUE(Snap(f.svc).display.empty()) << "the layer forgot the in-flight syllable";
}

#ifdef HUNMIN_SUGGESTION_RECORD
TEST(TsfSuggestionSecureTest, SecureFieldSettlesSelectedAndCreatesNoFiles) {
    char base[MAX_PATH];
    GetTempPathA(sizeof base, base);
    char dir[MAX_PATH];
    snprintf(dir, sizeof dir, "%s\\hunmin-tsf-suggestion-%lu", base,
             (unsigned long)GetTickCount());
    CreateDirectoryA(dir, NULL);
    char saved_appdata[1024] = "";
    char saved_enabled[64] = "";
    char saved_ingest[64] = "";
    if (const char *v = getenv("LOCALAPPDATA")) snprintf(saved_appdata, sizeof saved_appdata, "%s", v);
    if (const char *v = getenv("HUNMIN_SUGGESTION_ENABLED")) snprintf(saved_enabled, sizeof saved_enabled, "%s", v);
    if (const char *v = getenv("HUNMIN_SUGGESTION_INGEST")) snprintf(saved_ingest, sizeof saved_ingest, "%s", v);
    _putenv_s("LOCALAPPDATA", dir);
    _putenv_s("HUNMIN_SUGGESTION_ENABLED", "1");
    /* This case inspects the raw ring slot; keep the engine ingest sink
     * unbound for this test only so the written record is retained. */
    _putenv_s("HUNMIN_SUGGESTION_INGEST", "0");
    hunmin_suggestion_frontend_shutdown();
    hunmin_suggestion_frontend_start();

    {
        Service f;
        f.ctx->inputScopes = {IS_URL};
        hunmin_suggestion_session *os = hunmin_suggestion_frontend_session();
        ASSERT_NE(nullptr, os);
        ASSERT_TRUE(hunmin_suggestion_session_enabled(os));
        hunmin_suggestion_input in;
        memset(&in, 0, sizeof in);
        in.wt = hunmin_session_wall_ms();
        in.t = 100; in.lat = 800; in.mv = "m1"; in.sf = "physical";
        in.fe = "tsf"; in.lay = "sin3-p2-basic"; in.mode = "hangul";
        in.ok = "completion"; in.cause = "none"; in.eu = "none"; in.ei = 255;
        in.ep = "none"; in.mr = 0xFFFFFFFFu; in.kr = 0xFFFFFFFFu;
        in.rk = 0; in.on = 1; in.sid = 7; in.shown = 1;
        in.suggested_word = "TESTWORD"; in.typed_word = "TESTWORD";
        uint64_t seq = 0;
        ASSERT_EQ(0, hunmin_suggestion_write(os, &in, &seq));
        ASSERT_EQ(0, hunmin_suggestion_select(os, seq, 33));
        f.ctx->inputScopes = {IS_PASSWORD};
        BOOL eaten = FALSE;
        f.svc->OnTestKeyDown(f.ctx, 'S', 0, &eaten);
        EXPECT_EQ(eaten, FALSE);
        f.svc->OnKeyDown(f.ctx, 'S', 0, &eaten);
        EXPECT_EQ(eaten, FALSE);

        std::string hdir = std::string(dir) + "\\hunmin";
        uint8_t key[32], kid[8], slot[SUGGESTION_RING_SLOT_BYTES];
        ASSERT_EQ(0, suggestion_key_load(hdir.c_str(), key));
        suggestion_key_id(key, kid);
        suggestion_ring_file rf;
        ASSERT_EQ(0, suggestion_ring_file_open(hdir.c_str(), 0, &rf));
        ASSERT_EQ(0, suggestion_ring_file_read_at(&rf, 256, slot, sizeof slot));
        suggestion_ring_file_close(&rf);
        hunmin_suggestion_record rec;
        ASSERT_EQ(1, suggestion_ring_slot_decode(slot, 0, kid, &rec));
        EXPECT_STREQ("unknown", rec.oc);
        EXPECT_EQ(33u, rec.sd);
        uint64_t seq2 = 0;
        hunmin_suggestion_input in2 = in;
        in2.sid = 8;
        EXPECT_EQ(0, hunmin_suggestion_write(os, &in2, &seq2));
        EXPECT_EQ(0u, seq2) << "secure field write suppressed";
        for (const char *name : {"suggestion-key", "suggestion-ring", "suggestion.lock"}) {
            std::string p = hdir + "\\" + name;
            remove(p.c_str());
        }
        _rmdir(hdir.c_str());
    }
    /* Fresh secure field: typing there creates no key/ring/state. */
    hunmin_suggestion_frontend_shutdown();
    hunmin_suggestion_frontend_start();
    char dir2[MAX_PATH];
    snprintf(dir2, sizeof dir2, "%s\\hunmin-tsf-suggestion2-%lu", base,
             (unsigned long)GetTickCount());
    CreateDirectoryA(dir2, NULL);
    _putenv_s("LOCALAPPDATA", dir2);
    {
        Service f;
        f.ctx->inputScopes = {IS_PASSWORD};
        BOOL eaten = FALSE;
        f.svc->OnTestKeyDown(f.ctx, 'S', 0, &eaten);
        f.svc->OnKeyDown(f.ctx, 'S', 0, &eaten);
        std::string hdir = std::string(dir2) + "\\hunmin";
        std::string k = hdir + "\\suggestion-key";
        std::string r = hdir + "\\suggestion-ring";
        FILE *fk = fopen(k.c_str(), "rb");
        EXPECT_EQ(nullptr, fk) << "secure field created a key";
        if (fk) fclose(fk);
        FILE *fr = fopen(r.c_str(), "rb");
        EXPECT_EQ(nullptr, fr) << "secure field created a ring";
        if (fr) fclose(fr);
    }
    hunmin_suggestion_frontend_shutdown();
    _putenv_s("HUNMIN_SUGGESTION_INGEST", saved_ingest);
    _putenv_s("HUNMIN_SUGGESTION_ENABLED", saved_enabled);
    _putenv_s("LOCALAPPDATA", saved_appdata);
    _rmdir(dir);
    _rmdir(dir2);
}
#endif
