/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * Tests for the shared frontend configuration inventory, dependency evaluator
 * and read-back/write-guard model (FE11/FE26, issue #498).
 */
#include <gtest/gtest.h>

#include <cstring>
#include <string>

#include "hunmin_config.h"
#include "candidate_select_keys.h"

namespace {

hunmin_cfg_snapshot ReadySnapshot() {
    static const char *h[] = {"sin3-p2", "dubeolsik"};
    static const char *l[] = {"us-qwerty"};
    hunmin_cfg_snapshot s = {};
    s.hangul_layouts = h;
    s.hangul_layout_count = 2;
    s.latin_layouts = l;
    s.latin_layout_count = 1;
    s.resolved_hangul = "sin3-p2";
    s.resolved_latin = "us-qwerty";
    s.autoswitch_data_status = HUNMIN_AUTOSWITCH_DATA_READY;
    s.candidate_data_status = HUNMIN_CANDIDATE_DATA_READY;
    s.candidate_surface_present = 1;
    s.selection_key_surface = 1;
    s.voice_capability = 2;
    s.record_build = 1;
    s.keypad_feature_present = 1;
    s.keypad_visible = 1;
    s.live_host_state_known = 1;
    s.env_record_override = -1;
    s.env_autoswitch = -1;
    return s;
}

int Eval(int id, const hunmin_cfg_snapshot &s, int64_t iv, const char *sv,
         hunmin_cfg_result *r) {
    return hunmin_config_evaluate(id, &s, iv, sv, r);
}

TEST(FrontendConfigModel, InventoryHasOneDefinitionPerIdAndUniqueNativeMappings) {
    int n = 0;
    const hunmin_cfg_option *opts = hunmin_config_options(&n);
    ASSERT_EQ(n, HUNMIN_CFG_OPT_COUNT);
    for (int i = 0; i < n; ++i) {
        EXPECT_NE(opts[i].id, nullptr);
        EXPECT_FALSE(opts[i].id[0] == '\0');
        EXPECT_EQ(hunmin_config_index(opts[i].id), i);
        EXPECT_NE(opts[i].default_source, nullptr);
        for (int fe = 0; fe < HUNMIN_CFG_FRONTEND_COUNT; ++fe) {
            const char *native = opts[i].native[fe];
            if (!native) continue;
            for (int j = 0; j < n; ++j) {
                if (j == i) continue;
                const char *other = opts[j].native[fe];
                if (other && strcmp(native, other) == 0)
                    ADD_FAILURE() << "duplicate native mapping " << native << " on fe " << fe
                                  << " for " << opts[i].id << " and " << opts[j].id;
            }
        }
    }
    EXPECT_EQ(hunmin_config_find("candidate_digit_select"), nullptr)
        << "candidate_digit_select is retired (#308)";
    EXPECT_EQ(hunmin_config_find("candidate_select_keys") == nullptr, false);
}

TEST(FrontendConfigModel, EveryUnofferedSharedOptionHasARecordedException) {
    int n = 0;
    const hunmin_cfg_option *opts = hunmin_config_options(&n);
    for (int i = 0; i < n; ++i) {
        for (int fe = 0; fe < HUNMIN_CFG_FRONTEND_COUNT; ++fe) {
            if (opts[i].host_only) continue;
            const bool offered = hunmin_config_offered(i, (hunmin_cfg_frontend)fe);
            const char *exc = hunmin_config_exception_code(i, (hunmin_cfg_frontend)fe);
            if (!offered)
                EXPECT_NE(exc, nullptr) << opts[i].id << " missing on fe " << fe;
            else
                EXPECT_TRUE(exc == nullptr || strncmp(exc, "build-capability", 16) == 0)
                    << opts[i].id << " offered with exception " << (exc ? exc : "");
        }
    }
    EXPECT_FALSE(hunmin_config_offered(HUNMIN_CFG_OPT_CANDIDATE_ENABLED, HUNMIN_CFG_FRONTEND_TSF));
    EXPECT_FALSE(hunmin_config_offered(HUNMIN_CFG_OPT_CANDIDATE_ENABLED, HUNMIN_CFG_FRONTEND_ANDROID));
    EXPECT_FALSE(hunmin_config_offered(HUNMIN_CFG_OPT_LANGUAGE_KEYS, HUNMIN_CFG_FRONTEND_FCITX5));
    EXPECT_FALSE(hunmin_config_offered(HUNMIN_CFG_OPT_CANDIDATE_SELECT_KEYS, HUNMIN_CFG_FRONTEND_ANDROID));
    EXPECT_STREQ(hunmin_config_native_name(HUNMIN_CFG_OPT_CANDIDATE_SHOWN_MAX, HUNMIN_CFG_FRONTEND_FCITX5),
                 "CandidateMax");
}

TEST(FrontendConfigModel, AutoswitchReadySyllableMaskedDataUnavailableAndEnvReported) {
    hunmin_cfg_snapshot s = ReadySnapshot();
    hunmin_cfg_result r;
    ASSERT_TRUE(Eval(HUNMIN_CFG_OPT_AUTOSWITCH, s, 1, "", &r));
    EXPECT_EQ(r.status, HUNMIN_CFG_STATUS_OK);
    EXPECT_EQ(r.effective_int, 1);
    EXPECT_TRUE(r.store_writable);

    s.commit_syllable = 1;
    ASSERT_TRUE(Eval(HUNMIN_CFG_OPT_AUTOSWITCH, s, 1, "", &r));
    EXPECT_EQ(r.status, HUNMIN_CFG_STATUS_MASKED);
    EXPECT_EQ(r.reason, HUNMIN_CFG_REASON_SYLLABLE_COMMIT);
    EXPECT_EQ(r.effective_int, 0);
    EXPECT_TRUE(r.store_writable);

    s = ReadySnapshot();
    s.autoswitch_data_status = HUNMIN_AUTOSWITCH_DATA_RECOGNITION_MISSING;
    EXPECT_FALSE(Eval(HUNMIN_CFG_OPT_AUTOSWITCH, s, 1, "", &r));
    EXPECT_EQ(r.status, HUNMIN_CFG_STATUS_UNAVAILABLE);
    EXPECT_EQ(r.reason, HUNMIN_CFG_REASON_AUTOSWITCH_DATA_MISSING);
    EXPECT_FALSE(r.store_writable);

    s = ReadySnapshot();
    s.env_autoswitch = 1;
    ASSERT_TRUE(Eval(HUNMIN_CFG_OPT_AUTOSWITCH, s, 0, "", &r));
    EXPECT_EQ(r.status, HUNMIN_CFG_STATUS_MASKED);
    EXPECT_EQ(r.reason, HUNMIN_CFG_REASON_ENV_OVERRIDE);
    EXPECT_EQ(r.effective_int, 1);
    EXPECT_TRUE(r.store_writable);

    s = ReadySnapshot();
    s.commit_syllable = 1;
    EXPECT_FALSE(Eval(HUNMIN_CFG_OPT_SPECIAL_AUTOSWITCH_MOD, s, 0, "alt", &r));
    EXPECT_EQ(r.status, HUNMIN_CFG_STATUS_UNAVAILABLE);
    EXPECT_EQ(r.reason, HUNMIN_CFG_REASON_SYLLABLE_COMMIT);
    ASSERT_TRUE(Eval(HUNMIN_CFG_OPT_SPECIAL_AUTOSWITCH_MOD, ReadySnapshot(), 0, "alt", &r));
    EXPECT_EQ(r.status, HUNMIN_CFG_STATUS_OK);
}

TEST(FrontendConfigModel, CandidateOptionsGateOnDataSurfaceAndDomain) {
    hunmin_cfg_snapshot s = ReadySnapshot();
    hunmin_cfg_result r;
    ASSERT_TRUE(Eval(HUNMIN_CFG_OPT_CANDIDATE_SHOWN_MAX, s, 4, "", &r));
    EXPECT_EQ(r.status, HUNMIN_CFG_STATUS_OK);
    ASSERT_FALSE(Eval(HUNMIN_CFG_OPT_CANDIDATE_SHOWN_MAX, s, 9, "", &r));
    EXPECT_EQ(r.status, HUNMIN_CFG_STATUS_INVALID);
    EXPECT_FALSE(r.store_writable);
    ASSERT_TRUE(Eval(HUNMIN_CFG_OPT_CANDIDATE_MAX, s, 12, "", &r));
    EXPECT_EQ(r.status, HUNMIN_CFG_STATUS_OK);
    ASSERT_FALSE(Eval(HUNMIN_CFG_OPT_CANDIDATE_MIN_MARGIN_MILLI, s, -1, "", &r));
    EXPECT_EQ(r.status, HUNMIN_CFG_STATUS_INVALID);
    ASSERT_TRUE(Eval(HUNMIN_CFG_OPT_CANDIDATE_GUARD_DIST0, s, 0, "", &r));
    EXPECT_EQ(r.status, HUNMIN_CFG_STATUS_OK);

    s.candidate_data_status = HUNMIN_CANDIDATE_DATA_CORE_MISSING;
    EXPECT_FALSE(Eval(HUNMIN_CFG_OPT_CANDIDATE_SHOWN_MAX, s, 4, "", &r));
    EXPECT_EQ(r.status, HUNMIN_CFG_STATUS_UNAVAILABLE);
    EXPECT_EQ(r.reason, HUNMIN_CFG_REASON_CANDIDATE_DATA_MISSING);

    s = ReadySnapshot();
    s.candidate_data_status = HUNMIN_CANDIDATE_DATA_PAIR_BROKEN;
    EXPECT_FALSE(Eval(HUNMIN_CFG_OPT_CANDIDATE_SHOW_EXACT, s, 1, "", &r));
    EXPECT_EQ(r.reason, HUNMIN_CFG_REASON_CANDIDATE_DATA_BROKEN);

    s = ReadySnapshot();
    s.candidate_surface_present = 0;
    EXPECT_FALSE(Eval(HUNMIN_CFG_OPT_CANDIDATE_SHOWN_MAX, s, 2, "", &r));
    EXPECT_EQ(r.reason, HUNMIN_CFG_REASON_CANDIDATE_SURFACE_UNSUPPORTED);
}

TEST(FrontendConfigModel, CandidateListMaxAbsentFallbackAndSelectionCodec) {
    EXPECT_EQ(hunmin_config_candidate_list_max_effective(0, 0, 2), 5);
    EXPECT_EQ(hunmin_config_candidate_list_max_effective(0, 0, 6), 6);
    EXPECT_EQ(hunmin_config_candidate_list_max_effective(0, 0, 8), 8);
    EXPECT_EQ(hunmin_config_candidate_list_max_effective(0, 12, 2), 5);
    EXPECT_EQ(hunmin_config_candidate_list_max_effective(1, 12, 2), 12);
    EXPECT_EQ(hunmin_config_candidate_list_max_effective(1, 0, 2), 5);

    hunmin_cfg_snapshot s = ReadySnapshot();
    hunmin_cfg_result r;
    ASSERT_TRUE(Eval(HUNMIN_CFG_OPT_CANDIDATE_SELECT_KEYS, s, 0,
                     "U+0031,U+0020,,,,,,", &r));
    EXPECT_EQ(r.status, HUNMIN_CFG_STATUS_OK);
    EXPECT_STREQ(r.effective_str, "U+0031,U+0020,,,,,,");
    ASSERT_TRUE(Eval(HUNMIN_CFG_OPT_CANDIDATE_SELECT_KEYS, s, 0, "", &r));
    EXPECT_EQ(r.status, HUNMIN_CFG_STATUS_OK);
    EXPECT_STREQ(r.effective_str, HUNMIN_CANDIDATE_SELECT_KEYS_DEFAULT);
    EXPECT_FALSE(Eval(HUNMIN_CFG_OPT_CANDIDATE_SELECT_KEYS, s, 0, "F1,F1,,,,,,", &r));
    EXPECT_EQ(r.status, HUNMIN_CFG_STATUS_INVALID);
    EXPECT_EQ(r.reason, HUNMIN_CFG_REASON_KEY_GRAMMAR_INVALID);
    s.selection_key_conflict = 1;
    EXPECT_FALSE(Eval(HUNMIN_CFG_OPT_CANDIDATE_SELECT_KEYS, s, 0, "F1,F2,,,,,,", &r));
    EXPECT_EQ(r.status, HUNMIN_CFG_STATUS_REFUSED);
    EXPECT_EQ(r.reason, HUNMIN_CFG_REASON_KEY_CONFLICT);
    s = ReadySnapshot();
    s.selection_key_surface = 0;
    EXPECT_FALSE(Eval(HUNMIN_CFG_OPT_CANDIDATE_SELECT_KEYS, s, 0, "F1,F2,,,,,,", &r));
    EXPECT_EQ(r.reason, HUNMIN_CFG_REASON_SELECTION_SURFACE_UNSUPPORTED);
}

TEST(FrontendConfigModel, SuggestionRecordBuildEnvAndResetAction) {
    hunmin_cfg_snapshot s = ReadySnapshot();
    hunmin_cfg_result r;
    ASSERT_TRUE(Eval(HUNMIN_CFG_OPT_SUGGESTION_RECORD_ENABLED, s, 1, "", &r));
    EXPECT_EQ(r.status, HUNMIN_CFG_STATUS_OK);
    s.env_record_override = 0;
    ASSERT_TRUE(Eval(HUNMIN_CFG_OPT_SUGGESTION_RECORD_ENABLED, s, 1, "", &r));
    EXPECT_EQ(r.status, HUNMIN_CFG_STATUS_MASKED);
    EXPECT_EQ(r.effective_int, 0);
    EXPECT_EQ(r.note, HUNMIN_CFG_NOTE_MASKED_BY_ENV);
    EXPECT_TRUE(r.store_writable);
    ASSERT_TRUE(Eval(HUNMIN_CFG_OPT_SUGGESTION_RECORD_RESET, s, 0, "", &r));
    EXPECT_EQ(r.status, HUNMIN_CFG_STATUS_OK);

    s = ReadySnapshot();
    s.record_build = 0;
    EXPECT_FALSE(Eval(HUNMIN_CFG_OPT_SUGGESTION_RECORD_ENABLED, s, 1, "", &r));
    EXPECT_EQ(r.reason, HUNMIN_CFG_REASON_BUILD_ABSENT);
    EXPECT_FALSE(Eval(HUNMIN_CFG_OPT_SUGGESTION_RECORD_RESET, s, 0, "", &r));
    EXPECT_EQ(r.reason, HUNMIN_CFG_REASON_BUILD_ABSENT);
    EXPECT_EQ(hunmin_config_hidden_by_build(HUNMIN_CFG_OPT_SUGGESTION_RECORD_ENABLED, &s,
                                            HUNMIN_CFG_FRONTEND_ANDROID), 1);
    EXPECT_EQ(hunmin_config_hidden_by_build(HUNMIN_CFG_OPT_CANDIDATE_MAX, &s,
                                            HUNMIN_CFG_FRONTEND_ANDROID), 0);
    s.record_build = 1;
    ASSERT_TRUE(Eval(HUNMIN_CFG_OPT_SUGGESTION_RECORD_RESET, s, 0, "", &r));
    EXPECT_EQ(r.status, HUNMIN_CFG_STATUS_OK);
    EXPECT_EQ(r.store_writable, 0);
}

TEST(FrontendConfigModel, VoiceCapabilityAndPermissionPromptAreDistinct) {
    hunmin_cfg_snapshot s = ReadySnapshot();
    hunmin_cfg_result r;
    ASSERT_TRUE(Eval(HUNMIN_CFG_OPT_SPECIAL_VOICE_MOD, s, 0, "alt", &r));
    EXPECT_EQ(r.status, HUNMIN_CFG_STATUS_OK);
    EXPECT_EQ(r.note, HUNMIN_CFG_NOTE_VOICE_PERMISSION_PROMPT);
    s.voice_capability = 0;
    EXPECT_FALSE(Eval(HUNMIN_CFG_OPT_SPECIAL_VOICE_MOD, s, 0, "alt", &r));
    EXPECT_EQ(r.status, HUNMIN_CFG_STATUS_UNAVAILABLE);
    EXPECT_EQ(r.reason, HUNMIN_CFG_REASON_HOST_UNSUPPORTED);
    s = ReadySnapshot();
    EXPECT_FALSE(Eval(HUNMIN_CFG_OPT_SPECIAL_VOICE_MOD, s, 0, "hyper", &r));
    EXPECT_EQ(r.reason, HUNMIN_CFG_REASON_KEY_GRAMMAR_INVALID);
}

TEST(FrontendConfigModel, LayoutsValidateSupportedAndModeAndReportEnv) {
    hunmin_cfg_snapshot s = ReadySnapshot();
    hunmin_cfg_result r;
    ASSERT_TRUE(Eval(HUNMIN_CFG_OPT_HANGUL_LAYOUT, s, 0, "dubeolsik", &r));
    EXPECT_EQ(r.status, HUNMIN_CFG_STATUS_OK);
    EXPECT_STREQ(r.effective_str, "dubeolsik");
    EXPECT_FALSE(Eval(HUNMIN_CFG_OPT_HANGUL_LAYOUT, s, 0, "us-qwerty", &r));
    EXPECT_EQ(r.reason, HUNMIN_CFG_REASON_LAYOUT_WRONG_MODE);
    EXPECT_FALSE(Eval(HUNMIN_CFG_OPT_HANGUL_LAYOUT, s, 0, "no-such", &r));
    EXPECT_EQ(r.reason, HUNMIN_CFG_REASON_LAYOUT_UNSUPPORTED);
    s.env_hangul_layout = "dubeolsik";
    ASSERT_TRUE(Eval(HUNMIN_CFG_OPT_HANGUL_LAYOUT, s, 0, "sin3-p2", &r));
    EXPECT_EQ(r.status, HUNMIN_CFG_STATUS_MASKED);
    EXPECT_EQ(r.reason, HUNMIN_CFG_REASON_ENV_OVERRIDE);
    EXPECT_STREQ(r.effective_str, "dubeolsik");
    EXPECT_TRUE(r.store_writable);
    s = ReadySnapshot();
    s.layout_data_missing = 1;
    EXPECT_FALSE(Eval(HUNMIN_CFG_OPT_HANGUL_LAYOUT, s, 0, "sin3-p2", &r));
    EXPECT_EQ(r.reason, HUNMIN_CFG_REASON_DATA_MISSING);
}

TEST(FrontendConfigModel, KeypadRowsUseFeaturePresenceNotVisibility) {
    hunmin_cfg_snapshot s = ReadySnapshot();
    hunmin_cfg_result r;
    s.keypad_visible = 0;
    ASSERT_TRUE(Eval(HUNMIN_CFG_OPT_KEYPAD_EDGE_MARGIN, s, 2, "", &r));
    EXPECT_EQ(r.status, HUNMIN_CFG_STATUS_OK);
    EXPECT_EQ(r.note, HUNMIN_CFG_NOTE_KEYPAD_HIDDEN_FOR_EDITOR);
    s.keypad_feature_present = 0;
    EXPECT_FALSE(Eval(HUNMIN_CFG_OPT_KEYPAD_EDGE_MARGIN, s, 2, "", &r));
    EXPECT_EQ(r.reason, HUNMIN_CFG_REASON_FEATURE_ABSENT);
    EXPECT_FALSE(Eval(HUNMIN_CFG_OPT_KEYPAD_EDGE_MARGIN, ReadySnapshot(), 4, "", &r));
    EXPECT_EQ(r.status, HUNMIN_CFG_STATUS_INVALID);
}

TEST(FrontendConfigModel, ReadbackReconcileStoreFailureAndReset) {
    hunmin_cfg_result r;
    hunmin_config_reconcile_readback(HUNMIN_CFG_OPT_CANDIDATE_SHOWN_MAX, 4, "",
                                     4, "", &r);
    EXPECT_EQ(r.status, HUNMIN_CFG_STATUS_OK);
    hunmin_config_reconcile_readback(HUNMIN_CFG_OPT_AUTOSWITCH, 1, "", 0, "", &r);
    EXPECT_EQ(r.status, HUNMIN_CFG_STATUS_MASKED);
    EXPECT_EQ(r.effective_int, 0);
    hunmin_config_reconcile_readback(HUNMIN_CFG_OPT_CANDIDATE_SHOWN_MAX, 4, "",
                                     2, "", &r);
    EXPECT_EQ(r.status, HUNMIN_CFG_STATUS_REFUSED);
    EXPECT_EQ(r.effective_int, 2);
    hunmin_config_store_failed(3, "word", &r);
    EXPECT_EQ(r.status, HUNMIN_CFG_STATUS_STORE_FAILED);
    EXPECT_FALSE(r.store_writable);
    EXPECT_EQ(r.effective_int, 3);
    EXPECT_STREQ(r.effective_str, "word");
    hunmin_cfg_snapshot s = ReadySnapshot();
    ASSERT_TRUE(hunmin_config_evaluate_reset(HUNMIN_CFG_OPT_COMMIT_UNIT, &s, 0, "word", &r));
    EXPECT_EQ(r.status, HUNMIN_CFG_STATUS_OK);
    EXPECT_STREQ(r.effective_str, "word");
}

TEST(FrontendConfigModel, UnknownHostStateIsNamedNotGuessed) {
    hunmin_cfg_snapshot s = ReadySnapshot();
    hunmin_cfg_result r;
    /* Offline local-context evaluation (Android) answers engine capability from
     * local data without a live host publisher. */
    s.live_host_state_known = 0;
    ASSERT_TRUE(Eval(HUNMIN_CFG_OPT_CANDIDATE_SHOWN_MAX, s, 2, "", &r));
    EXPECT_EQ(r.status, HUNMIN_CFG_STATUS_OK);

    /* A surface that requires the live TSF publisher reports UNKNOWN_HOST with
     * the specific reason for absent, stale and disagreeing hosts. */
    s.enforce_live_host = 1;
    EXPECT_FALSE(Eval(HUNMIN_CFG_OPT_AUTOSWITCH, s, 0, "", &r));
    EXPECT_EQ(r.status, HUNMIN_CFG_STATUS_UNKNOWN_HOST);
    EXPECT_EQ(r.reason, HUNMIN_CFG_REASON_NO_LIVE_HOST);
    EXPECT_FALSE(r.store_writable);
    s.live_host_state_known = 1;
    s.host_state_stale = 1;
    EXPECT_FALSE(Eval(HUNMIN_CFG_OPT_CANDIDATE_SHOWN_MAX, s, 2, "", &r));
    EXPECT_EQ(r.status, HUNMIN_CFG_STATUS_UNKNOWN_HOST);
    EXPECT_EQ(r.reason, HUNMIN_CFG_REASON_STALE_HOST);
    s.host_state_stale = 0;
    s.host_state_disagreement = 1;
    EXPECT_FALSE(Eval(HUNMIN_CFG_OPT_CANDIDATE_SELECT_KEYS, s, 0, "F1,F2,,,,,,", &r));
    EXPECT_EQ(r.status, HUNMIN_CFG_STATUS_UNKNOWN_HOST);
    EXPECT_EQ(r.reason, HUNMIN_CFG_REASON_HOST_DISAGREEMENT);
    /* Static layout row still validates without a live host. */
    s = ReadySnapshot();
    s.enforce_live_host = 1;
    s.live_host_state_known = 0;
    ASSERT_TRUE(Eval(HUNMIN_CFG_OPT_HANGUL_LAYOUT, s, 0, "sin3-p2", &r));
    EXPECT_EQ(r.status, HUNMIN_CFG_STATUS_OK);
    s = ReadySnapshot();
    ASSERT_TRUE(Eval(HUNMIN_CFG_OPT_RESET_ALL, s, 0, "", &r));
    EXPECT_EQ(r.status, HUNMIN_CFG_STATUS_OK);
}

TEST(FrontendConfigModel, SelectionKeyConflictUsesSharedCodecAndReportsWinner) {
    const int host_keys[] = {0x100 + HUNMIN_KEY_F2};
    const int host_shifts[] = {0};
    int host_idx = -1;
    EXPECT_EQ(hunmin_config_selection_keys_conflict("F1,F2,,,,,,", host_keys, host_shifts, 1,
                                                    &host_idx), 1);
    EXPECT_EQ(host_idx, 0);
    EXPECT_EQ(hunmin_config_selection_keys_conflict("F1,F3,,,,,,", host_keys, host_shifts, 1,
                                                    &host_idx), -1);
    /* explicit digit/Space tokens also collide when a host action binds them */
    const int digit[] = {'1'};
    const int dshift[] = {0};
    EXPECT_EQ(hunmin_config_selection_keys_conflict("U+0031,,,,,,,", digit, dshift, 1,
                                                    &host_idx), 0);

    hunmin_cfg_snapshot s = ReadySnapshot();
    s.selection_key_conflict = 1;
    s.selection_conflict_owner = "hanja_key";
    hunmin_cfg_result r;
    EXPECT_FALSE(Eval(HUNMIN_CFG_OPT_CANDIDATE_SELECT_KEYS, s, 0, "F1,F2,,,,,,", &r));
    EXPECT_EQ(r.status, HUNMIN_CFG_STATUS_REFUSED);
    EXPECT_EQ(r.reason, HUNMIN_CFG_REASON_KEY_CONFLICT);
    EXPECT_STREQ(r.detail, "hanja_key");
}

TEST(FrontendConfigModel, CandidateEnabledCanBeToggledOffAndOn) {
    hunmin_cfg_snapshot s = ReadySnapshot();
    hunmin_cfg_result r;
    ASSERT_TRUE(Eval(HUNMIN_CFG_OPT_CANDIDATE_ENABLED, s, 0, "", &r));
    EXPECT_EQ(r.status, HUNMIN_CFG_STATUS_OK);
    EXPECT_EQ(r.effective_int, 0);
    ASSERT_TRUE(Eval(HUNMIN_CFG_OPT_CANDIDATE_ENABLED, s, 1, "", &r));
    EXPECT_EQ(r.status, HUNMIN_CFG_STATUS_OK);
    EXPECT_EQ(r.effective_int, 1);
    /* Candidate display rows remain evaluable while CandidateEnabled is off. */
    EXPECT_TRUE(s.candidate_surface_present);
    ASSERT_TRUE(Eval(HUNMIN_CFG_OPT_CANDIDATE_SHOWN_MAX, s, 3, "", &r));
    EXPECT_EQ(r.status, HUNMIN_CFG_STATUS_OK);
}

} // namespace
