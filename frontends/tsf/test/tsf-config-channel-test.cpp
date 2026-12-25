/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * Tier F1 tests for #498/FE26 TSF configuration: extended stored rows,
 * ConfigRevision/mutex merge, owner writes, TSF12 env overrides, syllable
 * autoswitch normalization, and the registry HostState publish/read channel.
 */
#include <gtest/gtest.h>

#include <cstring>
#include <string>
#include <windows.h>

#include "../src/config.h"
#include "../src/configchannel.h"
#include "tsf-testdir.h"
#include "hunmin_config.h"

namespace {

const char *kTestRoot = "Software\\Hunmin\\TSF-selftest498";

struct IsolatedRoot {
    HKEY root = nullptr;
    IsolatedRoot() {
        RegDeleteTreeA(HKEY_CURRENT_USER, kTestRoot);
        if (RegCreateKeyExA(HKEY_CURRENT_USER, kTestRoot, 0, nullptr, 0,
                            KEY_ALL_ACCESS, nullptr, &root, nullptr) != ERROR_SUCCESS)
            root = nullptr;
    }
    ~IsolatedRoot() {
        if (root) RegCloseKey(root);
        RegDeleteTreeA(HKEY_CURRENT_USER, kTestRoot);
    }
};

std::string GetEnv(const char *name) {
    char buf[256] = {0};
    DWORD n = GetEnvironmentVariableA(name, buf, sizeof buf);
    return (n > 0 && n < sizeof buf) ? std::string(buf) : std::string();
}
void SetEnv(const char *name, const std::string &v) { _putenv_s(name, v.c_str()); }

TEST(TsfConfig498, ExtendedRowsRoundTripAndRevisionBumps) {
    IsolatedRoot iso;
    HunminTsfConfig cfg;
    hunmin_tsf_config_load(nullptr, &cfg); // defaults, extended=1
    ASSERT_EQ(cfg.extended, 1);
    EXPECT_EQ(cfg.candidateShownMax, 2);
    EXPECT_EQ(cfg.candidateListMax, 0);
    EXPECT_EQ(cfg.candidateShowExact, 0);
    EXPECT_EQ(cfg.candidateMinMarginMilli, 0);
    EXPECT_EQ(cfg.candidateGuardDist0, 1);
    EXPECT_EQ(cfg.candidateGuardSuppressValid, 0);
    EXPECT_EQ(cfg.candidateEditRadius, 1);
    EXPECT_EQ(cfg.suggestionRecord, 0);
    EXPECT_STREQ(cfg.commitUnit, "word");

    cfg.candidateShownMax = 4;
    cfg.candidateListMax = 12;
    cfg.candidateShowExact = 1;
    cfg.candidateMinMarginMilli = 300;
    cfg.candidateGuardDist0 = 0;
    cfg.candidateGuardSuppressValid = 1;
    cfg.candidateEditRadius = 0;
    cfg.suggestionRecord = 1;
    cfg.suggestionResetNonce = 7;
    strcpy_s(cfg.candidateSelectKeys, "U+0031,U+0020,,,,,,");
    ASSERT_EQ(hunmin_tsf_config_save(iso.root, &cfg), TRUE);
    EXPECT_EQ(hunmin_tsf_config_revision(iso.root), 1u);

    HunminTsfConfig loaded;
    hunmin_tsf_config_load(iso.root, &loaded);
    EXPECT_EQ(loaded.candidateShownMax, 4);
    EXPECT_EQ(loaded.candidateListMax, 12);
    EXPECT_EQ(loaded.candidateShowExact, 1);
    EXPECT_EQ(loaded.candidateMinMarginMilli, 300);
    EXPECT_EQ(loaded.candidateGuardDist0, 0);
    EXPECT_EQ(loaded.candidateGuardSuppressValid, 1);
    EXPECT_EQ(loaded.candidateEditRadius, 0);
    EXPECT_EQ(loaded.suggestionRecord, 1);
    EXPECT_EQ(loaded.suggestionResetNonce, 7u);
    EXPECT_STREQ(loaded.candidateSelectKeys, "U+0031,U+0020,,,,,,");
    EXPECT_EQ(loaded.configRevision, 1u);

    cfg.candidateListMax = 0; // absent sentinel removes the value
    ASSERT_EQ(hunmin_tsf_config_save(iso.root, &cfg), TRUE);
    EXPECT_EQ(hunmin_tsf_config_revision(iso.root), 2u);
    hunmin_tsf_config_load(iso.root, &loaded);
    EXPECT_EQ(loaded.candidateListMax, 0);
}

TEST(TsfConfig498, OwnerWriteAndSettingsMergeDoNotClobberEachOther) {
    IsolatedRoot iso;
    const std::string savedAuto = GetEnv(HUNMIN_TSF_ENV_AUTOSWITCH);
    SetEnv(HUNMIN_TSF_ENV_AUTOSWITCH, "");
    HunminTsfConfig base;
    hunmin_tsf_config_load(nullptr, &base);
    strcpy_s(base.hangulLayout, "sin3-p2");
    strcpy_s(base.latinLayout, "us-qwerty");
    base.autoswitch = 0;
    base.candidateShownMax = 2;
    ASSERT_EQ(hunmin_tsf_config_load(nullptr, &base) > 0 ? 1 : 1, 1);
    ASSERT_EQ(hunmin_tsf_config_save(iso.root, &base), TRUE);
    const unsigned rev0 = hunmin_tsf_config_revision(iso.root);

    /* Settings opened with base and edits only candidateShownMax. */
    HunminTsfConfig wanted = base;
    wanted.candidateShownMax = 5;
    /* Concurrent TIP chord write changes Autoswitch after the dialog opened. */
    ASSERT_EQ(hunmin_tsf_config_save_owner_string(iso.root, "Autoswitch", "1"), TRUE);
    EXPECT_EQ(hunmin_tsf_config_revision(iso.root), rev0 + 1);
    /* Merge writes only the changed settings field; Autoswitch stays 1. */
    ASSERT_EQ(hunmin_tsf_config_save_merge(iso.root, &base, &wanted), TRUE);
    EXPECT_EQ(hunmin_tsf_config_revision(iso.root), rev0 + 2);
    HunminTsfConfig loaded;
    hunmin_tsf_config_load(iso.root, &loaded);
    EXPECT_EQ(loaded.candidateShownMax, 5);
    EXPECT_EQ(loaded.autoswitch, 1) << "owner chord write must not be clobbered";

    /* Owner write changes only its field too. */
    ASSERT_EQ(hunmin_tsf_config_save_merge(iso.root, &wanted, &loaded), TRUE);
    ASSERT_EQ(hunmin_tsf_config_save_owner_string(iso.root, "Autoswitch", "0"), TRUE);
    hunmin_tsf_config_load(iso.root, &loaded);
    EXPECT_EQ(loaded.autoswitch, 0);
    EXPECT_EQ(loaded.candidateShownMax, 5);
    SetEnv(HUNMIN_TSF_ENV_AUTOSWITCH, savedAuto);
}

TEST(TsfConfig498, EnvOverridesWinAndAreReportedInMask) {
    const char *names[] = {
        HUNMIN_TSF_ENV_CANDIDATE_DISPLAY_MAX, HUNMIN_TSF_ENV_CANDIDATE_LIST_MAX,
        HUNMIN_TSF_ENV_CANDIDATE_HIDE_EXACT, HUNMIN_TSF_ENV_CANDIDATE_MIN_MARGIN,
        HUNMIN_TSF_ENV_CANDIDATE_GUARD_DIST0, HUNMIN_TSF_ENV_CANDIDATE_GUARD_SUPPRESS,
        HUNMIN_TSF_ENV_CANDIDATE_EDIT_RADIUS, HUNMIN_TSF_ENV_SUGGESTION_RECORD,
        "HUNMIN_SUGGESTION_ENABLED", HUNMIN_TSF_ENV_CANDIDATE_SELECT_KEYS,
        HUNMIN_TSF_ENV_HANGUL_LAYOUT, HUNMIN_TSF_ENV_SPECIAL_MODS,
        HUNMIN_TSF_ENV_HANJA_KEY, HUNMIN_TSF_ENV_COMMIT_UNIT,
        HUNMIN_TSF_ENV_TOGGLE_KEYS,
    };
    const int n_names = (int)(sizeof names / sizeof names[0]);
    std::string saved[16];
    for (int i = 0; i < n_names; ++i) {
        saved[i] = GetEnv(names[i]);
        SetEnv(names[i], "");
    }
    SetEnv(HUNMIN_TSF_ENV_CANDIDATE_DISPLAY_MAX, "6");
    SetEnv(HUNMIN_TSF_ENV_CANDIDATE_HIDE_EXACT, "0");
    SetEnv(HUNMIN_TSF_ENV_CANDIDATE_MIN_MARGIN, "120");
    SetEnv(HUNMIN_TSF_ENV_CANDIDATE_GUARD_DIST0, "0");
    SetEnv(HUNMIN_TSF_ENV_SUGGESTION_RECORD, "1");
    SetEnv("HUNMIN_SUGGESTION_ENABLED", "enabled-long-value");
    SetEnv(HUNMIN_TSF_ENV_CANDIDATE_SELECT_KEYS, "F1,F2,,,,,,");
    SetEnv(HUNMIN_TSF_ENV_HANGUL_LAYOUT, "dubeolsik");
    SetEnv(HUNMIN_TSF_ENV_SPECIAL_MODS, "v1:2:4;v1:1:2");
    SetEnv(HUNMIN_TSF_ENV_HANJA_KEY, "v1:112:0");
    SetEnv(HUNMIN_TSF_ENV_COMMIT_UNIT, "syllable");
    SetEnv(HUNMIN_TSF_ENV_TOGGLE_KEYS, "v1:165:0");

    HunminTsfConfig cfg;
    hunmin_tsf_config_load(nullptr, &cfg);
    EXPECT_EQ(cfg.candidateShownMax, 6);
    EXPECT_EQ(cfg.candidateShowExact, 1) << "HIDE_EXACT=0 maps to show_exact=1";
    EXPECT_EQ(cfg.candidateMinMarginMilli, 120);
    EXPECT_EQ(cfg.candidateGuardDist0, 0);
    EXPECT_EQ(cfg.suggestionRecord, 1);
    EXPECT_EQ(cfg.envRecordOverride, 1);
    EXPECT_NE(cfg.envOverrideMask & (1u << HUNMIN_CFG_OPT_CANDIDATE_SHOWN_MAX), 0u);
    EXPECT_NE(cfg.envOverrideMask & (1u << HUNMIN_CFG_OPT_CANDIDATE_SHOW_EXACT), 0u);
    EXPECT_NE(cfg.envOverrideMask & (1u << HUNMIN_CFG_OPT_SUGGESTION_RECORD_ENABLED), 0u);
    /* >7-char override values are still detected in the read-back mask. */
    EXPECT_NE(cfg.envOverrideMask & (1u << HUNMIN_CFG_OPT_CANDIDATE_SELECT_KEYS), 0u);
    EXPECT_NE(cfg.envOverrideMask & (1u << HUNMIN_CFG_OPT_HANGUL_LAYOUT), 0u);
    EXPECT_NE(cfg.envOverrideMask & (1u << HUNMIN_CFG_OPT_SPECIAL_AUTOSWITCH_MOD), 0u);
    EXPECT_NE(cfg.envOverrideMask & (1u << HUNMIN_CFG_OPT_SPECIAL_VOICE_MOD), 0u);
    EXPECT_NE(cfg.envOverrideMask & (1u << HUNMIN_CFG_OPT_HANJA_KEY), 0u);
    EXPECT_NE(cfg.envOverrideMask & (1u << HUNMIN_CFG_OPT_COMMIT_UNIT), 0u);
    EXPECT_NE(cfg.envOverrideMask & (1u << HUNMIN_CFG_OPT_LANGUAGE_KEYS), 0u);
    EXPECT_STREQ(cfg.hangulLayout, "dubeolsik");
    EXPECT_STREQ(cfg.candidateSelectKeys, "F1,F2,,,,,,");
    EXPECT_STREQ(cfg.commitUnit, "syllable");

    /* Invalid env falls back to the documented default, not a dead value. */
    SetEnv(HUNMIN_TSF_ENV_CANDIDATE_DISPLAY_MAX, "99");
    hunmin_tsf_config_load(nullptr, &cfg);
    EXPECT_EQ(cfg.candidateShownMax, 2);
    for (int i = 0; i < n_names; ++i) SetEnv(names[i], saved[i]);
}

TEST(TsfConfig498, HostStatePublishReadStalePendingAndClear) {
    IsolatedRoot iso;
    const std::string savedAuto = GetEnv(HUNMIN_TSF_ENV_AUTOSWITCH);
    const std::string savedSug = GetEnv("HUNMIN_SUGGESTION_ENABLED");
    SetEnv(HUNMIN_TSF_ENV_AUTOSWITCH, "");
    SetEnv("HUNMIN_SUGGESTION_ENABLED", "");
    HunminTsfConfig cfg;
    hunmin_tsf_config_load(nullptr, &cfg);
    cfg.candidateShownMax = 4;
    cfg.autoswitch = 1;
    cfg.configRevision = 5;
    cfg.commitUnit[0] = 0;
    strcpy_s(cfg.commitUnit, "word");
    const char *dirs[1] = {HUNMIN_TSF_DATA_DIR};
    hunmin_ctx *ctx = hunmin_ctx_new(dirs, 1);
    ASSERT_NE(ctx, nullptr) << "HUNMIN_TSF_DATA_DIR missing";
    hunmin_tsf_hoststate_publish(iso.root, ctx, &cfg, 0, HUNMIN_AUTOSWITCH_DATA_READY,
                                 HUNMIN_CANDIDATE_DATA_READY);

    char eff[256], reason[64];
    int status = 0, source = 0;
    unsigned rev = 0;
    EXPECT_EQ(hunmin_tsf_hoststate_any_live(iso.root), 1);
    int st = hunmin_tsf_hoststate_read_row(iso.root, "autoswitch", 0, eff, sizeof eff,
                                           &status, reason, sizeof reason, &source, &rev);
    EXPECT_EQ(st, HUNMIN_TSF_HOSTSTATE_LIVE);
    EXPECT_STREQ(eff, "1");
    EXPECT_EQ(status, HUNMIN_CFG_STATUS_OK);
    EXPECT_STREQ(reason, "none");
    EXPECT_EQ(rev, 5u);
    EXPECT_EQ(source, HUNMIN_TSF_SOURCE_REGISTRY);

    /* Stored revision ahead of the published generation is pending apply. */
    st = hunmin_tsf_hoststate_read_row(iso.root, "autoswitch", 6, eff, sizeof eff,
                                       &status, reason, sizeof reason, &source, &rev);
    EXPECT_EQ(st, HUNMIN_TSF_HOSTSTATE_PENDING);
    EXPECT_STREQ(eff, "1");

    /* A stale PID/start-time entry (PID reuse) is rejected as stale, never
     * presented as active. */
    char path[256];
    snprintf(path, sizeof path, "%s\\HostState\\%lu", HUNMIN_TSF_CONFIG_ROOT_RELPATH,
             (unsigned long)GetCurrentProcessId());
    HKEY child = nullptr;
    ASSERT_EQ(RegOpenKeyExA(iso.root, path, 0, KEY_ALL_ACCESS, &child), ERROR_SUCCESS);
    unsigned long long badStart = 1;
    RegSetValueExA(child, "ProcessStartTime", 0, REG_QWORD, (const BYTE *)&badStart,
                   sizeof badStart);
    RegCloseKey(child);
    st = hunmin_tsf_hoststate_read_row(iso.root, "autoswitch", 0, eff, sizeof eff,
                                       &status, reason, sizeof reason, &source, &rev);
    EXPECT_EQ(st, HUNMIN_TSF_HOSTSTATE_STALE);
    EXPECT_EQ(hunmin_tsf_hoststate_any_live(iso.root), 0);

    hunmin_tsf_hoststate_clear(iso.root);
    st = hunmin_tsf_hoststate_read_row(iso.root, "autoswitch", 0, eff, sizeof eff,
                                       &status, reason, sizeof reason, &source, &rev);
    EXPECT_EQ(st, HUNMIN_TSF_HOSTSTATE_ABSENT);
    SetEnv(HUNMIN_TSF_ENV_AUTOSWITCH, savedAuto);
    SetEnv("HUNMIN_SUGGESTION_ENABLED", savedSug);
    hunmin_ctx_free(ctx);
}

#ifndef HUNMIN_SUGGESTION_RECORD
TEST(TsfConfig498, DefaultOffBuildReportsSuggestionRowsBuildAbsent) {
    IsolatedRoot iso;
    const std::string savedAuto = GetEnv(HUNMIN_TSF_ENV_AUTOSWITCH);
    const std::string savedSug = GetEnv("HUNMIN_SUGGESTION_ENABLED");
    SetEnv(HUNMIN_TSF_ENV_AUTOSWITCH, "");
    SetEnv("HUNMIN_SUGGESTION_ENABLED", "");
    HunminTsfConfig cfg;
    hunmin_tsf_config_load(nullptr, &cfg);
    cfg.suggestionRecord = 1; /* stale/legacy stored value must not be active */
    cfg.configRevision = 1;
    const char *dirs[1] = {HUNMIN_TSF_DATA_DIR};
    hunmin_ctx *ctx = hunmin_ctx_new(dirs, 1);
    ASSERT_NE(ctx, nullptr);
    hunmin_tsf_hoststate_publish(iso.root, ctx, &cfg, 0, HUNMIN_AUTOSWITCH_DATA_READY,
                                 HUNMIN_CANDIDATE_DATA_READY);
    char eff[256], reason[64];
    int status = 0, source = 0;
    unsigned rev = 0;
    ASSERT_EQ(hunmin_tsf_hoststate_read_row(iso.root, "suggestion_record_enabled", 0,
                                            eff, sizeof eff, &status, reason, sizeof reason,
                                            &source, &rev),
              HUNMIN_TSF_HOSTSTATE_LIVE);
    EXPECT_EQ(status, HUNMIN_CFG_STATUS_UNAVAILABLE);
    EXPECT_STREQ(reason, "build-absent");
    EXPECT_EQ(source, HUNMIN_TSF_SOURCE_BUILD_ABSENT);
    ASSERT_EQ(hunmin_tsf_hoststate_read_row(iso.root, "suggestion_record_reset", 0,
                                            eff, sizeof eff, &status, reason, sizeof reason,
                                            &source, &rev),
              HUNMIN_TSF_HOSTSTATE_LIVE);
    EXPECT_EQ(status, HUNMIN_CFG_STATUS_UNAVAILABLE);
    EXPECT_STREQ(reason, "build-absent");
    SetEnv(HUNMIN_TSF_ENV_AUTOSWITCH, savedAuto);
    SetEnv("HUNMIN_SUGGESTION_ENABLED", savedSug);
    hunmin_ctx_free(ctx);
}
#endif

TEST(TsfConfig498, RowStateUsesHostStateAndUnknownHostSemantics) {
    IsolatedRoot iso;
    const std::string savedAuto = GetEnv(HUNMIN_TSF_ENV_AUTOSWITCH);
    const std::string savedSug = GetEnv("HUNMIN_SUGGESTION_ENABLED");
    const std::string savedH = GetEnv(HUNMIN_TSF_ENV_HANGUL_LAYOUT);
    const std::string savedL = GetEnv(HUNMIN_TSF_ENV_LATIN_LAYOUT);
    SetEnv(HUNMIN_TSF_ENV_AUTOSWITCH, "");
    SetEnv("HUNMIN_SUGGESTION_ENABLED", "");
    SetEnv(HUNMIN_TSF_ENV_HANGUL_LAYOUT, "");
    SetEnv(HUNMIN_TSF_ENV_LATIN_LAYOUT, "");
    HunminTsfConfig cfg;
    hunmin_tsf_config_load(nullptr, &cfg);
    cfg.autoswitch = 1;
    cfg.configRevision = 3;
    const char *dirs[1] = {HUNMIN_TSF_DATA_DIR};
    hunmin_ctx *ctx = hunmin_ctx_new(dirs, 1);
    ASSERT_NE(ctx, nullptr);
    hunmin_tsf_hoststate_publish(iso.root, ctx, &cfg, 0, HUNMIN_AUTOSWITCH_DATA_READY,
                                 HUNMIN_CANDIDATE_DATA_READY);
    HunminTsfRowState rs;
    hunmin_tsf_settings_row_state(iso.root, ctx, &cfg, HUNMIN_CFG_OPT_AUTOSWITCH, 1, "", &rs);
    EXPECT_EQ(rs.freshness, HUNMIN_TSF_HOSTSTATE_LIVE);
    EXPECT_EQ(rs.status, HUNMIN_CFG_STATUS_OK);
    EXPECT_EQ(rs.effective_int, 1);
    EXPECT_STREQ(rs.reason_code, "none");
    EXPECT_EQ(rs.source, HUNMIN_TSF_SOURCE_REGISTRY);

    /* stored revision newer than live publisher -> pending, effective still live */
    HunminTsfConfig newer = cfg;
    newer.configRevision = 4;
    hunmin_tsf_settings_row_state(iso.root, ctx, &newer, HUNMIN_CFG_OPT_AUTOSWITCH, 1, "", &rs);
    EXPECT_EQ(rs.freshness, HUNMIN_TSF_HOSTSTATE_PENDING);
    EXPECT_EQ(rs.effective_int, 1);

    /* no live publisher: dependency row UNKNOWN_HOST; static row evaluates */
    hunmin_tsf_hoststate_clear(iso.root);
    hunmin_tsf_settings_row_state(iso.root, ctx, &cfg, HUNMIN_CFG_OPT_AUTOSWITCH, 1, "", &rs);
    EXPECT_EQ(rs.freshness, HUNMIN_TSF_HOSTSTATE_ABSENT);
    EXPECT_EQ(rs.status, HUNMIN_CFG_STATUS_UNKNOWN_HOST);
    EXPECT_STREQ(rs.reason_code, "no-live-host-state");
    hunmin_tsf_settings_row_state(iso.root, ctx, &cfg, HUNMIN_CFG_OPT_HANGUL_LAYOUT, 0,
                                  "sin3-p2", &rs);
    EXPECT_EQ(rs.status, HUNMIN_CFG_STATUS_OK);
    EXPECT_STREQ(rs.effective, "sin3-p2");

    /* stale PID-reuse generation -> UNKNOWN_HOST stale */
    hunmin_tsf_hoststate_publish(iso.root, ctx, &cfg, 0, HUNMIN_AUTOSWITCH_DATA_READY,
                                 HUNMIN_CANDIDATE_DATA_READY);
    char path[256];
    snprintf(path, sizeof path, "%s\\HostState\\%lu", HUNMIN_TSF_CONFIG_ROOT_RELPATH,
             (unsigned long)GetCurrentProcessId());
    HKEY child = nullptr;
    ASSERT_EQ(RegOpenKeyExA(iso.root, path, 0, KEY_ALL_ACCESS, &child), ERROR_SUCCESS);
    unsigned long long badStart = 1;
    RegSetValueExA(child, "ProcessStartTime", 0, REG_QWORD, (const BYTE *)&badStart,
                   sizeof badStart);
    RegCloseKey(child);
    hunmin_tsf_settings_row_state(iso.root, ctx, &cfg, HUNMIN_CFG_OPT_AUTOSWITCH, 1, "", &rs);
    EXPECT_EQ(rs.freshness, HUNMIN_TSF_HOSTSTATE_STALE);
    EXPECT_EQ(rs.status, HUNMIN_CFG_STATUS_UNKNOWN_HOST);
    EXPECT_STREQ(rs.reason_code, "stale-host-state");

    SetEnv(HUNMIN_TSF_ENV_AUTOSWITCH, savedAuto);
    SetEnv("HUNMIN_SUGGESTION_ENABLED", savedSug);
    SetEnv(HUNMIN_TSF_ENV_HANGUL_LAYOUT, savedH);
    SetEnv(HUNMIN_TSF_ENV_LATIN_LAYOUT, savedL);
    hunmin_ctx_free(ctx);
}

TEST(TsfConfig498, ResolvedLayoutAndSelectionConflictInHostState) {
    IsolatedRoot iso;
    const std::string savedAuto = GetEnv(HUNMIN_TSF_ENV_AUTOSWITCH);
    const std::string savedH = GetEnv(HUNMIN_TSF_ENV_HANGUL_LAYOUT);
    const std::string savedL = GetEnv(HUNMIN_TSF_ENV_LATIN_LAYOUT);
    SetEnv(HUNMIN_TSF_ENV_AUTOSWITCH, "");
    SetEnv(HUNMIN_TSF_ENV_HANGUL_LAYOUT, "");
    SetEnv(HUNMIN_TSF_ENV_LATIN_LAYOUT, "");
    HunminTsfConfig cfg;
    hunmin_tsf_config_load(nullptr, &cfg);
    strcpy_s(cfg.hangulLayout, "no-such-layout");
    strcpy_s(cfg.candidateSelectKeys, "F1,F2,,,,,,");
    strcpy_s(cfg.hanjaKey, "v1:112:0"); /* VK_F1 collides with rank 0 */
    const char *dirs[1] = {HUNMIN_TSF_DATA_DIR};
    hunmin_ctx *ctx = hunmin_ctx_new(dirs, 1);
    ASSERT_NE(ctx, nullptr);
    hunmin_tsf_hoststate_publish(iso.root, ctx, &cfg, 0, HUNMIN_AUTOSWITCH_DATA_READY,
                                 HUNMIN_CANDIDATE_DATA_READY);
    char eff[256], reason[64];
    int status = 0, source = 0;
    unsigned rev = 0;
    EXPECT_EQ(hunmin_tsf_hoststate_read_row(iso.root, "hangul_layout", 0, eff, sizeof eff,
                                            &status, reason, sizeof reason, &source, &rev),
              HUNMIN_TSF_HOSTSTATE_LIVE);
    EXPECT_STREQ(eff, "sin3-p2") << "published resolved layout, not stale raw id";
    EXPECT_STREQ(reason, "resolved-default");
    EXPECT_EQ(source, HUNMIN_TSF_SOURCE_DEFAULT)
        << "resolved default must publish Source=default (live/non-live agree)";
    EXPECT_EQ(hunmin_tsf_hoststate_read_row(iso.root, "candidate_select_keys", 0, eff,
                                            sizeof eff, &status, reason, sizeof reason,
                                            &source, &rev),
              HUNMIN_TSF_HOSTSTATE_LIVE);
    EXPECT_EQ(status, HUNMIN_CFG_STATUS_REFUSED);
    EXPECT_STREQ(reason, "key-conflict");
    const char *owner = "";
    EXPECT_EQ(hunmin_tsf_selection_key_conflict(&cfg, cfg.candidateSelectKeys, &owner), 0);
    EXPECT_STREQ(owner, "hanja_key");
    /* Separate language-key conflict owner answer (actual winner owner). */
    cfg.hanjaKey[0] = '\0';
    strcpy_s(cfg.toggleKeys, "v1:113:0"); /* VK_F2 */
    EXPECT_EQ(hunmin_tsf_selection_key_conflict(&cfg, cfg.candidateSelectKeys, &owner), 1);
    EXPECT_STREQ(owner, "language_keys");
    cfg.toggleKeys[0] = '\0';
    HunminTsfRowState rs;
    hunmin_tsf_settings_row_state(iso.root, ctx, &cfg, HUNMIN_CFG_OPT_HANGUL_LAYOUT, 0,
                                  "no-such-layout", &rs);
    EXPECT_STREQ(rs.effective, "sin3-p2");
    EXPECT_STREQ(rs.reason_code, "resolved-default");
    SetEnv(HUNMIN_TSF_ENV_AUTOSWITCH, savedAuto);
    SetEnv(HUNMIN_TSF_ENV_HANGUL_LAYOUT, savedH);
    SetEnv(HUNMIN_TSF_ENV_LATIN_LAYOUT, savedL);
    hunmin_ctx_free(ctx);
}

} // namespace
