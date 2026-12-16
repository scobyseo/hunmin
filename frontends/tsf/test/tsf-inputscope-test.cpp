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
