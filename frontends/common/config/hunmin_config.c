/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * hunmin_config.c - the one shared option inventory, dependency evaluator and
 * read-back/write-guard model (docs/DESIGN-FRONTEND-CONFIG.md, issue #498).
 */
#include "hunmin_config.h"

#include "../candidate/candidate_select_keys.h"

#include <stdio.h>
#include <string.h>

#define TSF_IDX HUNMIN_CFG_FRONTEND_TSF
#define FCITX_IDX HUNMIN_CFG_FRONTEND_FCITX5
#define IBUS_IDX HUNMIN_CFG_FRONTEND_IBUS
#define ANDROID_IDX HUNMIN_CFG_FRONTEND_ANDROID

#define EXC_NO_CANDIDATE_ENABLE "FE24-482-no-candidate-enable"
#define EXC_FCITX_LANGKEY "FE13-host-trigger-list"
#define EXC_ANDROID_SELECTION "FE24-482-physical-candidate-out-of-scope"
#define EXC_BUILD_RECORD "build-capability-suggestion-record"

/*
 * The single option table. Native keys are the per-frontend store names from
 * DESIGN-FRONTEND-CONFIG.md §3.2; collection keys name the entry after '#'.
 * Defaults are NOT stored here: each adapter reads its own store declaration
 * (default_source names that home) so a default has exactly one home.
 */
static const hunmin_cfg_option g_options[HUNMIN_CFG_OPT_COUNT] = {
    [HUNMIN_CFG_OPT_HANGUL_LAYOUT] = {
        .id = "hangul_layout", .category = HUNMIN_CFG_CAT_LAYOUT,
        .owner = HUNMIN_CFG_OWNER_ENGINE_SHARED, .kind = HUNMIN_CFG_KIND_VALUE,
        .type = HUNMIN_CFG_TYPE_STRING, .default_source = "store-declaration",
        .native = { [TSF_IDX] = "HangulLayout", [FCITX_IDX] = "HangulLayout",
                    [IBUS_IDX] = "hangul-layout", [ANDROID_IDX] = "layout_hangul" },
        .exception = { NULL, NULL, NULL, NULL },
        .requires_bits = HUNMIN_CFG_REQ_LAYOUT_DATA, .layout_slot = 1,
        .env_override_bit = 2,
    },
    [HUNMIN_CFG_OPT_LATIN_LAYOUT] = {
        .id = "latin_layout", .category = HUNMIN_CFG_CAT_LAYOUT,
        .owner = HUNMIN_CFG_OWNER_ENGINE_SHARED, .kind = HUNMIN_CFG_KIND_VALUE,
        .type = HUNMIN_CFG_TYPE_STRING, .default_source = "store-declaration",
        .native = { [TSF_IDX] = "LatinLayout", [FCITX_IDX] = "LatinLayout",
                    [IBUS_IDX] = "latin-layout", [ANDROID_IDX] = "layout_latin" },
        .exception = { NULL, NULL, NULL, NULL },
        .requires_bits = HUNMIN_CFG_REQ_LAYOUT_DATA, .layout_slot = 2,
        .env_override_bit = 3,
    },
    [HUNMIN_CFG_OPT_COMMIT_UNIT] = {
        .id = "commit_unit", .category = HUNMIN_CFG_CAT_INPUT,
        .owner = HUNMIN_CFG_OWNER_ENGINE_SHARED, .kind = HUNMIN_CFG_KIND_VALUE,
        .type = HUNMIN_CFG_TYPE_ENUM, .default_source = "store-declaration",
        .native = { [TSF_IDX] = "CommitUnit", [FCITX_IDX] = "CommitBehavior",
                    [IBUS_IDX] = "commit-unit", [ANDROID_IDX] = "commit_behavior" },
        .exception = { NULL, NULL, NULL, NULL },
        .requires_bits = HUNMIN_CFG_REQ_COMMIT_CODEC, .env_override_bit = -1,
    },
    [HUNMIN_CFG_OPT_AUTOSWITCH] = {
        .id = "autoswitch", .category = HUNMIN_CFG_CAT_INPUT,
        .owner = HUNMIN_CFG_OWNER_ENGINE_SHARED, .kind = HUNMIN_CFG_KIND_VALUE,
        .type = HUNMIN_CFG_TYPE_BOOL, .default_source = "store-declaration",
        .has_range = 1, .min_value = 0, .max_value = 1,
        .native = { [TSF_IDX] = "Autoswitch", [FCITX_IDX] = "AutoSwitch",
                    [IBUS_IDX] = "autoswitch", [ANDROID_IDX] = "autoswitch" },
        .exception = { NULL, NULL, NULL, NULL },
        .requires_bits = HUNMIN_CFG_REQ_AUTOSWITCH_READY | HUNMIN_CFG_REQ_LIVE_HOST,
        .env_override_bit = 1,
    },
    [HUNMIN_CFG_OPT_LANGUAGE_KEYS] = {
        .id = "language_keys", .category = HUNMIN_CFG_CAT_INPUT,
        .owner = HUNMIN_CFG_OWNER_HOST, .kind = HUNMIN_CFG_KIND_VALUE,
        .type = HUNMIN_CFG_TYPE_KEYLIST, .default_source = "store-declaration",
        .native = { [TSF_IDX] = "HangulEngKeys", [FCITX_IDX] = NULL,
                    [IBUS_IDX] = "switch-keys", [ANDROID_IDX] = "hunmin_keys#hangul_eng" },
        .exception = { NULL, EXC_FCITX_LANGKEY, NULL, NULL },
        .env_override_bit = -1,
    },
    [HUNMIN_CFG_OPT_HANJA_KEY] = {
        .id = "hanja_key", .category = HUNMIN_CFG_CAT_INPUT,
        .owner = HUNMIN_CFG_OWNER_HOST, .kind = HUNMIN_CFG_KIND_VALUE,
        .type = HUNMIN_CFG_TYPE_KEYLIST, .default_source = "store-declaration",
        .native = { [TSF_IDX] = "HanjaKey", [FCITX_IDX] = "HanjaKey",
                    [IBUS_IDX] = "hanja-keys", [ANDROID_IDX] = "hunmin_keys#hanja" },
        .exception = { NULL, NULL, NULL, NULL },
        .env_override_bit = -1,
    },
    [HUNMIN_CFG_OPT_CANDIDATE_ENABLED] = {
        .id = "candidate_enabled", .category = HUNMIN_CFG_CAT_CANDIDATE,
        .owner = HUNMIN_CFG_OWNER_HOST, .kind = HUNMIN_CFG_KIND_VALUE,
        .type = HUNMIN_CFG_TYPE_BOOL, .default_source = "store-declaration",
        .has_range = 1, .min_value = 0, .max_value = 1,
        .native = { [TSF_IDX] = NULL, [FCITX_IDX] = "CandidateEnabled",
                    [IBUS_IDX] = "candidate-enabled", [ANDROID_IDX] = NULL },
        .exception = { EXC_NO_CANDIDATE_ENABLE, NULL, NULL, EXC_NO_CANDIDATE_ENABLE },
        .requires_bits = HUNMIN_CFG_REQ_CANDIDATE_DATA | HUNMIN_CFG_REQ_LIVE_HOST,
        .env_override_bit = -1,
    },
    [HUNMIN_CFG_OPT_CANDIDATE_SHOWN_MAX] = {
        .id = "candidate_shown_max", .category = HUNMIN_CFG_CAT_CANDIDATE,
        .owner = HUNMIN_CFG_OWNER_ENGINE_SHARED, .kind = HUNMIN_CFG_KIND_VALUE,
        .type = HUNMIN_CFG_TYPE_INT, .default_source = "store-declaration",
        .has_range = 1, .min_value = 1, .max_value = 8,
        .native = { [TSF_IDX] = "CandidateShownMax", [FCITX_IDX] = "CandidateMax",
                    [IBUS_IDX] = "candidate-max", [ANDROID_IDX] = "candidate_shown_max" },
        .exception = { NULL, NULL, NULL, NULL },
        .requires_bits = HUNMIN_CFG_REQ_CANDIDATE_DATA | HUNMIN_CFG_REQ_CANDIDATE_SURFACE | HUNMIN_CFG_REQ_LIVE_HOST,
        .env_override_bit = -1,
    },
    [HUNMIN_CFG_OPT_CANDIDATE_MAX] = {
        .id = "candidate_max", .category = HUNMIN_CFG_CAT_CANDIDATE,
        .owner = HUNMIN_CFG_OWNER_ENGINE_SHARED, .kind = HUNMIN_CFG_KIND_VALUE,
        .type = HUNMIN_CFG_TYPE_INT, .default_source = "store-declaration",
        .has_range = 1, .min_value = 1, .max_value = 16,
        .native = { [TSF_IDX] = "CandidateListMax", [FCITX_IDX] = "CandidateListMax",
                    [IBUS_IDX] = "candidate-list-max", [ANDROID_IDX] = "candidate_max" },
        .exception = { NULL, NULL, NULL, NULL },
        .requires_bits = HUNMIN_CFG_REQ_CANDIDATE_DATA | HUNMIN_CFG_REQ_CANDIDATE_SURFACE | HUNMIN_CFG_REQ_LIVE_HOST,
        .env_override_bit = -1,
    },
    [HUNMIN_CFG_OPT_CANDIDATE_SHOW_EXACT] = {
        .id = "candidate_show_exact", .category = HUNMIN_CFG_CAT_CANDIDATE,
        .owner = HUNMIN_CFG_OWNER_ENGINE_SHARED, .kind = HUNMIN_CFG_KIND_VALUE,
        .type = HUNMIN_CFG_TYPE_BOOL, .default_source = "store-declaration",
        .has_range = 1, .min_value = 0, .max_value = 1,
        .native = { [TSF_IDX] = "CandidateShowExact", [FCITX_IDX] = "CandidateShowExact",
                    [IBUS_IDX] = "candidate-show-exact", [ANDROID_IDX] = "candidate_show_exact" },
        .exception = { NULL, NULL, NULL, NULL },
        .requires_bits = HUNMIN_CFG_REQ_CANDIDATE_DATA | HUNMIN_CFG_REQ_CANDIDATE_SURFACE | HUNMIN_CFG_REQ_LIVE_HOST,
        .env_override_bit = -1,
    },
    [HUNMIN_CFG_OPT_CANDIDATE_MIN_MARGIN_MILLI] = {
        .id = "candidate_min_margin_milli", .category = HUNMIN_CFG_CAT_CANDIDATE,
        .owner = HUNMIN_CFG_OWNER_ENGINE_SHARED, .kind = HUNMIN_CFG_KIND_VALUE,
        .type = HUNMIN_CFG_TYPE_INT, .default_source = "store-declaration",
        .has_range = 1, .min_value = 0, .max_value = 2000000000,
        .native = { [TSF_IDX] = "CandidateMinMarginMilli",
                    [FCITX_IDX] = "CandidateMinMarginMilli",
                    [IBUS_IDX] = "candidate-min-margin-milli",
                    [ANDROID_IDX] = "candidate_min_margin_milli" },
        .exception = { NULL, NULL, NULL, NULL },
        .requires_bits = HUNMIN_CFG_REQ_CANDIDATE_DATA | HUNMIN_CFG_REQ_CANDIDATE_SURFACE | HUNMIN_CFG_REQ_LIVE_HOST,
        .env_override_bit = -1,
    },
    [HUNMIN_CFG_OPT_CANDIDATE_GUARD_DIST0] = {
        .id = "candidate_guard_dist0", .category = HUNMIN_CFG_CAT_CANDIDATE,
        .owner = HUNMIN_CFG_OWNER_ENGINE_SHARED, .kind = HUNMIN_CFG_KIND_VALUE,
        .type = HUNMIN_CFG_TYPE_BOOL, .default_source = "store-declaration",
        .has_range = 1, .min_value = 0, .max_value = 1,
        .native = { [TSF_IDX] = "CandidateGuardDist0", [FCITX_IDX] = "CandidateGuardDist0",
                    [IBUS_IDX] = "candidate-guard-dist0", [ANDROID_IDX] = "candidate_guard_dist0" },
        .exception = { NULL, NULL, NULL, NULL },
        .requires_bits = HUNMIN_CFG_REQ_CANDIDATE_DATA | HUNMIN_CFG_REQ_CANDIDATE_SURFACE | HUNMIN_CFG_REQ_LIVE_HOST,
        .env_override_bit = -1,
    },
    [HUNMIN_CFG_OPT_CANDIDATE_GUARD_SUPPRESS_VALID] = {
        .id = "candidate_guard_suppress_valid", .category = HUNMIN_CFG_CAT_CANDIDATE,
        .owner = HUNMIN_CFG_OWNER_ENGINE_SHARED, .kind = HUNMIN_CFG_KIND_VALUE,
        .type = HUNMIN_CFG_TYPE_BOOL, .default_source = "store-declaration",
        .has_range = 1, .min_value = 0, .max_value = 1,
        .native = { [TSF_IDX] = "CandidateGuardSuppressValid",
                    [FCITX_IDX] = "CandidateGuardSuppressValid",
                    [IBUS_IDX] = "candidate-guard-suppress-valid",
                    [ANDROID_IDX] = "candidate_guard_suppress_valid" },
        .exception = { NULL, NULL, NULL, NULL },
        .requires_bits = HUNMIN_CFG_REQ_CANDIDATE_DATA | HUNMIN_CFG_REQ_CANDIDATE_SURFACE | HUNMIN_CFG_REQ_LIVE_HOST,
        .env_override_bit = -1,
    },
    [HUNMIN_CFG_OPT_CANDIDATE_EDIT_RADIUS] = {
        .id = "candidate_edit_radius", .category = HUNMIN_CFG_CAT_CANDIDATE,
        .owner = HUNMIN_CFG_OWNER_ENGINE_SHARED, .kind = HUNMIN_CFG_KIND_VALUE,
        .type = HUNMIN_CFG_TYPE_BOOL, .default_source = "store-declaration",
        .has_range = 1, .min_value = 0, .max_value = 1,
        .native = { [TSF_IDX] = "CandidateEditRadius", [FCITX_IDX] = "CandidateEditRadius",
                    [IBUS_IDX] = "candidate-edit-radius", [ANDROID_IDX] = "candidate_edit_radius" },
        .exception = { NULL, NULL, NULL, NULL },
        .requires_bits = HUNMIN_CFG_REQ_CANDIDATE_DATA | HUNMIN_CFG_REQ_CANDIDATE_SURFACE | HUNMIN_CFG_REQ_LIVE_HOST,
        .env_override_bit = -1,
    },
    [HUNMIN_CFG_OPT_CANDIDATE_SELECT_KEYS] = {
        .id = "candidate_select_keys", .category = HUNMIN_CFG_CAT_CANDIDATE,
        .owner = HUNMIN_CFG_OWNER_ENGINE_SHARED, .kind = HUNMIN_CFG_KIND_VALUE,
        .type = HUNMIN_CFG_TYPE_STRING, .default_source = "candidate_select_keys-default",
        .native = { [TSF_IDX] = "CandidateSelectKeys", [FCITX_IDX] = "CandidateSelectKeys",
                    [IBUS_IDX] = "candidate-select-keys", [ANDROID_IDX] = NULL },
        .exception = { NULL, NULL, NULL, EXC_ANDROID_SELECTION },
        .requires_bits = HUNMIN_CFG_REQ_CANDIDATE_DATA | HUNMIN_CFG_REQ_CANDIDATE_SURFACE |
                    HUNMIN_CFG_REQ_SELECTION_SURFACE | HUNMIN_CFG_REQ_SELECTION_CODEC |
                    HUNMIN_CFG_REQ_LIVE_HOST,
        .env_override_bit = -1,
    },
    [HUNMIN_CFG_OPT_SPECIAL_AUTOSWITCH_MOD] = {
        .id = "special_autoswitch_mod", .category = HUNMIN_CFG_CAT_SPECIAL,
        .owner = HUNMIN_CFG_OWNER_ENGINE_SHARED, .kind = HUNMIN_CFG_KIND_VALUE,
        .type = HUNMIN_CFG_TYPE_ENUM, .default_source = "store-declaration",
        .native = { [TSF_IDX] = "SpecialMods#AUTOSWITCH", [FCITX_IDX] = "AutoSwitchMod",
                    [IBUS_IDX] = "auto-switch-mod", [ANDROID_IDX] = "special_mods#AUTOSWITCH" },
        .exception = { NULL, NULL, NULL, NULL },
        .requires_bits = HUNMIN_CFG_REQ_AUTOSWITCH_MOD | HUNMIN_CFG_REQ_MODIFIER_CODEC |
                    HUNMIN_CFG_REQ_LIVE_HOST,
        .env_override_bit = -1,
    },
    [HUNMIN_CFG_OPT_SPECIAL_VOICE_MOD] = {
        .id = "special_voice_mod", .category = HUNMIN_CFG_CAT_SPECIAL,
        .owner = HUNMIN_CFG_OWNER_ENGINE_SHARED, .kind = HUNMIN_CFG_KIND_VALUE,
        .type = HUNMIN_CFG_TYPE_ENUM, .default_source = "store-declaration",
        .native = { [TSF_IDX] = "SpecialMods#VOICE", [FCITX_IDX] = "VoiceMod",
                    [IBUS_IDX] = "voice-mod", [ANDROID_IDX] = "special_mods#VOICE" },
        .exception = { NULL, NULL, NULL, NULL },
        .requires_bits = HUNMIN_CFG_REQ_VOICE_CAP | HUNMIN_CFG_REQ_MODIFIER_CODEC |
                    HUNMIN_CFG_REQ_LIVE_HOST,
        .env_override_bit = -1,
    },
    [HUNMIN_CFG_OPT_SUGGESTION_RECORD_ENABLED] = {
        .id = "suggestion_record_enabled", .category = HUNMIN_CFG_CAT_SUGGESTION,
        .owner = HUNMIN_CFG_OWNER_ENGINE_SHARED, .kind = HUNMIN_CFG_KIND_VALUE,
        .type = HUNMIN_CFG_TYPE_BOOL, .default_source = "store-declaration",
        .has_range = 1, .min_value = 0, .max_value = 1,
        .native = { [TSF_IDX] = "SuggestionRecord", [FCITX_IDX] = "SuggestionRecord",
                    [IBUS_IDX] = "suggestion-record", [ANDROID_IDX] = "suggestion_record_enabled" },
        .exception = { EXC_BUILD_RECORD, EXC_BUILD_RECORD, EXC_BUILD_RECORD, EXC_BUILD_RECORD },
        .requires_bits = HUNMIN_CFG_REQ_RECORD_BUILD | HUNMIN_CFG_REQ_CANDIDATE_DATA |
                    HUNMIN_CFG_REQ_CANDIDATE_SURFACE | HUNMIN_CFG_REQ_LIVE_HOST,
        .env_override_bit = 0,
    },
    [HUNMIN_CFG_OPT_SUGGESTION_RECORD_RESET] = {
        .id = "suggestion_record_reset", .category = HUNMIN_CFG_CAT_ACTION,
        .owner = HUNMIN_CFG_OWNER_ENGINE_SHARED, .kind = HUNMIN_CFG_KIND_ACTION,
        .type = HUNMIN_CFG_TYPE_ACTION, .default_source = "action",
        .native = { [TSF_IDX] = "SuggestionReset", [FCITX_IDX] = "SuggestionReset",
                    [IBUS_IDX] = "suggestion-reset-nonce", [ANDROID_IDX] = "suggestion_record_reset" },
        .exception = { EXC_BUILD_RECORD, EXC_BUILD_RECORD, EXC_BUILD_RECORD, EXC_BUILD_RECORD },
        .requires_bits = HUNMIN_CFG_REQ_RECORD_BUILD | HUNMIN_CFG_REQ_LIVE_HOST,
        .env_override_bit = -1,
    },
    [HUNMIN_CFG_OPT_TOOLBAR_STYLE] = {
        .id = "toolbar_style", .category = HUNMIN_CFG_CAT_HOST_UI,
        .owner = HUNMIN_CFG_OWNER_HOST, .kind = HUNMIN_CFG_KIND_VALUE,
        .type = HUNMIN_CFG_TYPE_ENUM, .default_source = "store-declaration",
        .native = { [ANDROID_IDX] = "input_view_style" },
        .exception = { NULL, NULL, NULL, NULL },
        .host_only = 1, .env_override_bit = -1,
    },
    [HUNMIN_CFG_OPT_KEYPAD_DELETE_UNIT] = {
        .id = "keypad_delete_unit", .category = HUNMIN_CFG_CAT_HOST_UI,
        .owner = HUNMIN_CFG_OWNER_HOST, .kind = HUNMIN_CFG_KIND_VALUE,
        .type = HUNMIN_CFG_TYPE_ENUM, .default_source = "store-declaration",
        .native = { [ANDROID_IDX] = "swipe_left_delete" },
        .exception = { NULL, NULL, NULL, NULL },
        .host_only = 1, .requires_bits = HUNMIN_CFG_REQ_KEYPAD_FEATURE,
        .env_override_bit = -1,
    },
    [HUNMIN_CFG_OPT_KEYPAD_EDGE_MARGIN] = {
        .id = "keypad_edge_margin", .category = HUNMIN_CFG_CAT_HOST_UI,
        .owner = HUNMIN_CFG_OWNER_HOST, .kind = HUNMIN_CFG_KIND_VALUE,
        .type = HUNMIN_CFG_TYPE_INT, .default_source = "store-declaration",
        .has_range = 1, .min_value = 0, .max_value = 8,
        .native = { [ANDROID_IDX] = "keypad_edge_margin" },
        .exception = { NULL, NULL, NULL, NULL },
        .host_only = 1, .requires_bits = HUNMIN_CFG_REQ_KEYPAD_FEATURE,
        .env_override_bit = -1,
    },
    [HUNMIN_CFG_OPT_KEYPAD_LONG_PRESS_TIMEOUT] = {
        .id = "keypad_long_press_timeout", .category = HUNMIN_CFG_CAT_HOST_UI,
        .owner = HUNMIN_CFG_OWNER_HOST, .kind = HUNMIN_CFG_KIND_VALUE,
        .type = HUNMIN_CFG_TYPE_INT, .default_source = "store-declaration",
        .has_range = 1, .min_value = 100, .max_value = 500,
        .native = { [ANDROID_IDX] = "long_press_timeout_ms" },
        .exception = { NULL, NULL, NULL, NULL },
        .host_only = 1, .requires_bits = HUNMIN_CFG_REQ_KEYPAD_FEATURE,
        .env_override_bit = -1,
    },
    [HUNMIN_CFG_OPT_KEY_BINDING_VOICE] = {
        .id = "key_binding_voice", .category = HUNMIN_CFG_CAT_HOST_UI,
        .owner = HUNMIN_CFG_OWNER_HOST, .kind = HUNMIN_CFG_KIND_VALUE,
        .type = HUNMIN_CFG_TYPE_KEYLIST, .default_source = "store-declaration",
        .native = { [ANDROID_IDX] = "hunmin_keys#voice" },
        .exception = { NULL, NULL, NULL, NULL },
        .host_only = 1, .requires_bits = HUNMIN_CFG_REQ_VOICE_CAP,
        .env_override_bit = -1,
    },
    [HUNMIN_CFG_OPT_KEY_BINDING_AUTO_TOGGLE] = {
        .id = "key_binding_auto_toggle", .category = HUNMIN_CFG_CAT_HOST_UI,
        .owner = HUNMIN_CFG_OWNER_HOST, .kind = HUNMIN_CFG_KIND_VALUE,
        .type = HUNMIN_CFG_TYPE_KEYLIST, .default_source = "store-declaration",
        .native = { [ANDROID_IDX] = "hunmin_keys#auto_toggle" },
        .exception = { NULL, NULL, NULL, NULL },
        .host_only = 1, .requires_bits = HUNMIN_CFG_REQ_AUTOSWITCH_MOD,
        .env_override_bit = -1,
    },
    [HUNMIN_CFG_OPT_RESET_ALL] = {
        .id = "reset_all", .category = HUNMIN_CFG_CAT_ACTION,
        .owner = HUNMIN_CFG_OWNER_HOST, .kind = HUNMIN_CFG_KIND_ACTION,
        .type = HUNMIN_CFG_TYPE_ACTION, .default_source = "action",
        .native = { [FCITX_IDX] = "ResetDefaults" },
        .exception = { NULL, NULL, NULL, NULL },
        .requires_bits = HUNMIN_CFG_REQ_RESET_ACTION, .env_override_bit = -1,
    },
};

const hunmin_cfg_option *hunmin_config_options(int *count_out) {
    if (count_out) *count_out = HUNMIN_CFG_OPT_COUNT;
    return g_options;
}

const hunmin_cfg_option *hunmin_config_by_index(int option_id) {
    if (option_id < 0 || option_id >= HUNMIN_CFG_OPT_COUNT) return NULL;
    return &g_options[option_id];
}

int hunmin_config_index(const char *id) {
    if (!id) return -1;
    for (int i = 0; i < HUNMIN_CFG_OPT_COUNT; ++i)
        if (strcmp(g_options[i].id, id) == 0) return i;
    return -1;
}

const hunmin_cfg_option *hunmin_config_find(const char *id) {
    const int i = hunmin_config_index(id);
    return i < 0 ? NULL : &g_options[i];
}

const char *hunmin_config_status_name(hunmin_cfg_status status) {
    switch (status) {
    case HUNMIN_CFG_STATUS_OK: return "ok";
    case HUNMIN_CFG_STATUS_UNAVAILABLE: return "unavailable";
    case HUNMIN_CFG_STATUS_INVALID: return "invalid";
    case HUNMIN_CFG_STATUS_REFUSED: return "refused";
    case HUNMIN_CFG_STATUS_CLAMPED: return "clamped";
    case HUNMIN_CFG_STATUS_MASKED: return "masked";
    case HUNMIN_CFG_STATUS_STORE_FAILED: return "store_failed";
    case HUNMIN_CFG_STATUS_UNKNOWN_HOST: return "unknown-host-state";
    }
    return "unknown";
}

const char *hunmin_config_reason_code(hunmin_cfg_reason reason) {
    switch (reason) {
    case HUNMIN_CFG_REASON_NONE: return "none";
    case HUNMIN_CFG_REASON_DATA_MISSING: return "data-missing";
    case HUNMIN_CFG_REASON_DATA_BROKEN: return "data-broken";
    case HUNMIN_CFG_REASON_LAYOUT_UNSUPPORTED: return "layout-unsupported";
    case HUNMIN_CFG_REASON_LAYOUT_WRONG_MODE: return "layout-wrong-mode";
    case HUNMIN_CFG_REASON_DOMAIN_INVALID: return "domain-invalid";
    case HUNMIN_CFG_REASON_AUTOSWITCH_DATA_MISSING: return "autoswitch-data-missing";
    case HUNMIN_CFG_REASON_AUTOSWITCH_DATA_BROKEN: return "autoswitch-data-broken";
    case HUNMIN_CFG_REASON_AUTOSWITCH_DATA_ERROR: return "autoswitch-data-error";
    case HUNMIN_CFG_REASON_SYLLABLE_COMMIT: return "syllable-commit";
    case HUNMIN_CFG_REASON_CANDIDATE_DATA_MISSING: return "candidate-data-missing";
    case HUNMIN_CFG_REASON_CANDIDATE_DATA_BROKEN: return "candidate-data-broken";
    case HUNMIN_CFG_REASON_CANDIDATE_SURFACE_UNSUPPORTED: return "candidate-surface-unsupported";
    case HUNMIN_CFG_REASON_SELECTION_SURFACE_UNSUPPORTED: return "selection-surface-unsupported";
    case HUNMIN_CFG_REASON_HOST_UNSUPPORTED: return "host-unsupported";
    case HUNMIN_CFG_REASON_FEATURE_ABSENT: return "feature-absent";
    case HUNMIN_CFG_REASON_BUILD_ABSENT: return "build-absent";
    case HUNMIN_CFG_REASON_ENV_OVERRIDE: return "env-override";
    case HUNMIN_CFG_REASON_STORE_FAILED: return "store-failed";
    case HUNMIN_CFG_REASON_NO_LIVE_HOST: return "no-live-host-state";
    case HUNMIN_CFG_REASON_STALE_HOST: return "stale-host-state";
    case HUNMIN_CFG_REASON_HOST_DISAGREEMENT: return "host-disagreement";
    case HUNMIN_CFG_REASON_KEY_GRAMMAR_INVALID: return "key-grammar-invalid";
    case HUNMIN_CFG_REASON_KEY_CONFLICT: return "key-conflict";
    case HUNMIN_CFG_REASON_OWNER_REFUSED: return "owner-refused";
    }
    return "unknown";
}

const char *hunmin_config_native_name(int option_id, hunmin_cfg_frontend fe) {
    if (option_id < 0 || option_id >= HUNMIN_CFG_OPT_COUNT) return NULL;
    if (fe < 0 || fe >= HUNMIN_CFG_FRONTEND_COUNT) return NULL;
    return g_options[option_id].native[fe];
}

const char *hunmin_config_exception_code(int option_id, hunmin_cfg_frontend fe) {
    if (option_id < 0 || option_id >= HUNMIN_CFG_OPT_COUNT) return NULL;
    if (fe < 0 || fe >= HUNMIN_CFG_FRONTEND_COUNT) return NULL;
    return g_options[option_id].exception[fe];
}

int hunmin_config_offered(int option_id, hunmin_cfg_frontend fe) {
    if (option_id < 0 || option_id >= HUNMIN_CFG_OPT_COUNT) return 0;
    if (fe < 0 || fe >= HUNMIN_CFG_FRONTEND_COUNT) return 0;
    const hunmin_cfg_option *o = &g_options[option_id];
    if (o->host_only) return o->native[fe] != NULL;
    if (o->exception[fe]) {
        /* A build-capability entry is offered when the capability is built. */
        return strncmp(o->exception[fe], "build-capability", 16) == 0;
    }
    return 1;
}

static void clear_result(hunmin_cfg_result *out) {
    memset(out, 0, sizeof *out);
    out->status = HUNMIN_CFG_STATUS_OK;
    out->reason = HUNMIN_CFG_REASON_NONE;
    out->note = HUNMIN_CFG_NOTE_NONE;
    out->detail[0] = '\0';
    out->effective_from = "request";
}

static void set_str(hunmin_cfg_result *out, const char *s) {
    if (!s) s = "";
    snprintf(out->effective_str, sizeof out->effective_str, "%s", s);
}

static int layout_in_list(const char *const *list, int n, const char *id) {
    if (!list || !id || !*id) return 0;
    for (int i = 0; i < n; ++i)
        if (list[i] && strcmp(list[i], id) == 0) return 1;
    return 0;
}

static const char *const k_modifier_names[] = {"", "ctrl", "alt", "shift",
                                               "ctrl+alt", "super"};

static int modifier_valid(const char *s) {
    if (!s) return 0;
    for (size_t i = 0; i < sizeof k_modifier_names / sizeof k_modifier_names[0]; ++i)
        if (strcmp(s, k_modifier_names[i]) == 0) return 1;
    return 0;
}

static hunmin_cfg_reason autoswitch_status_reason(int status) {
    switch (status) {
    case HUNMIN_AUTOSWITCH_DATA_READY: return HUNMIN_CFG_REASON_NONE;
    case HUNMIN_AUTOSWITCH_DATA_MODES_BROKEN: return HUNMIN_CFG_REASON_AUTOSWITCH_DATA_BROKEN;
    case HUNMIN_AUTOSWITCH_DATA_RECOGNITION_MISSING:
        return HUNMIN_CFG_REASON_AUTOSWITCH_DATA_MISSING;
    case HUNMIN_AUTOSWITCH_DATA_RECOGNITION_BROKEN: return HUNMIN_CFG_REASON_AUTOSWITCH_DATA_BROKEN;
    case HUNMIN_AUTOSWITCH_DATA_MODES_MISSING: return HUNMIN_CFG_REASON_AUTOSWITCH_DATA_MISSING;
    case HUNMIN_AUTOSWITCH_DATA_ERROR:
    default: return HUNMIN_CFG_REASON_AUTOSWITCH_DATA_ERROR;
    }
}

static hunmin_cfg_reason candidate_status_reason(int status) {
    switch (status) {
    case HUNMIN_CANDIDATE_DATA_READY: return HUNMIN_CFG_REASON_NONE;
    case HUNMIN_CANDIDATE_DATA_CORE_MISSING: return HUNMIN_CFG_REASON_CANDIDATE_DATA_MISSING;
    case HUNMIN_CANDIDATE_DATA_PAIR_MISSING: return HUNMIN_CFG_REASON_CANDIDATE_DATA_MISSING;
    case HUNMIN_CANDIDATE_DATA_CORE_BROKEN: return HUNMIN_CFG_REASON_CANDIDATE_DATA_BROKEN;
    case HUNMIN_CANDIDATE_DATA_PAIR_BROKEN: return HUNMIN_CFG_REASON_CANDIDATE_DATA_BROKEN;
    case HUNMIN_CANDIDATE_DATA_ERROR:
    default: return HUNMIN_CFG_REASON_DATA_MISSING;
    }
}

int hunmin_config_selection_keys_conflict(const char *select_keys,
                                          const int *host_keys,
                                          const int *host_shifts,
                                          int host_count,
                                          int *host_index_out) {
    if (host_index_out) *host_index_out = -1;
    hunmin_candidate_select_keys parsed;
    if (!hunmin_candidate_select_keys_parse(select_keys, &parsed)) return -1;
    for (int r = 0; r < HUNMIN_CANDIDATE_SELECT_SLOTS; ++r) {
        if (parsed.key[r] == 0) continue;
        for (int h = 0; h < host_count; ++h) {
            if (!host_keys || host_keys[h] == 0) continue;
            const int hs = host_shifts ? (host_shifts[h] ? 1 : 0) : 0;
            if (host_keys[h] == parsed.key[r] &&
                hs == (parsed.shift[r] ? 1 : 0)) {
                if (host_index_out) *host_index_out = h;
                return r;
            }
        }
    }
    return -1;
}

int hunmin_config_candidate_list_max_effective(int has_stored_row, int stored_max,
                                               int shown_max) {
    /* An explicitly stored row uses its 1..16 value; absent or out-of-domain
     * falls back to the legacy derivation min(16, max(5, shown_max)). */
    if (has_stored_row && stored_max >= 1 && stored_max <= 16) return stored_max;
    if (shown_max < 1) shown_max = 1;
    int derived = shown_max > 5 ? shown_max : 5;
    if (derived > 16) derived = 16;
    return derived;
}

int hunmin_config_clamp_shown_max(int value) {
    if (value < 1) return 1;
    if (value > 8) return 8;
    return value;
}

int hunmin_config_clamp_candidate_max(int value) {
    if (value < 1) return 1;
    if (value > 16) return 16;
    return value;
}

int hunmin_config_evaluate(int option_id, const hunmin_cfg_snapshot *snap,
                           int64_t desired_int, const char *desired_str,
                           hunmin_cfg_result *out) {
    if (!out) return 0;
    clear_result(out);
    const hunmin_cfg_option *opt = hunmin_config_by_index(option_id);
    if (!opt) {
        out->status = HUNMIN_CFG_STATUS_INVALID;
        out->reason = HUNMIN_CFG_REASON_DOMAIN_INVALID;
        return 0;
    }
    if (!snap) {
        out->status = HUNMIN_CFG_STATUS_UNKNOWN_HOST;
        out->reason = HUNMIN_CFG_REASON_NO_LIVE_HOST;
        out->effective_from = "unknown";
        return 0;
    }
    if (!desired_str) desired_str = "";

    /* Live host state required but unavailable: offline answers that need a
     * live host are unknown, not guessed. */
    if ((opt->requires_bits & HUNMIN_CFG_REQ_LIVE_HOST) && snap->enforce_live_host) {
        if (snap->host_state_disagreement) {
            out->status = HUNMIN_CFG_STATUS_UNKNOWN_HOST;
            out->reason = HUNMIN_CFG_REASON_HOST_DISAGREEMENT;
            out->effective_from = "unknown";
            return 0;
        }
        if (snap->host_state_stale) {
            out->status = HUNMIN_CFG_STATUS_UNKNOWN_HOST;
            out->reason = HUNMIN_CFG_REASON_STALE_HOST;
            out->effective_from = "unknown";
            return 0;
        }
        if (!snap->live_host_state_known) {
            out->status = HUNMIN_CFG_STATUS_UNKNOWN_HOST;
            out->reason = HUNMIN_CFG_REASON_NO_LIVE_HOST;
            out->effective_from = "unknown";
            return 0;
        }
    }

    /* Build capability gates the record rows. */
    if ((opt->requires_bits & HUNMIN_CFG_REQ_RECORD_BUILD) && !snap->record_build) {
        out->status = HUNMIN_CFG_STATUS_UNAVAILABLE;
        out->reason = HUNMIN_CFG_REASON_BUILD_ABSENT;
        out->effective_from = "build";
        return 0;
    }

    /* Candidate feature/data/surface gates. */
    if (opt->requires_bits & HUNMIN_CFG_REQ_CANDIDATE_DATA) {
        if (snap->candidate_data_status != HUNMIN_CANDIDATE_DATA_READY) {
            out->status = HUNMIN_CFG_STATUS_UNAVAILABLE;
            out->reason = candidate_status_reason(snap->candidate_data_status);
            out->effective_from = "owner";
            return 0;
        }
    }
    if ((opt->requires_bits & HUNMIN_CFG_REQ_CANDIDATE_SURFACE) &&
        !snap->candidate_surface_present) {
        out->status = HUNMIN_CFG_STATUS_UNAVAILABLE;
        out->reason = HUNMIN_CFG_REASON_CANDIDATE_SURFACE_UNSUPPORTED;
        out->effective_from = "owner";
        return 0;
    }
    if ((opt->requires_bits & HUNMIN_CFG_REQ_SELECTION_SURFACE) &&
        !snap->selection_key_surface) {
        out->status = HUNMIN_CFG_STATUS_UNAVAILABLE;
        out->reason = HUNMIN_CFG_REASON_SELECTION_SURFACE_UNSUPPORTED;
        out->effective_from = "owner";
        return 0;
    }

    /* Automatic switch and its dependent modifier: syllable commit masks the
     * switch effective value to 0 and makes the modifier unavailable. */
    if (opt->requires_bits & (HUNMIN_CFG_REQ_AUTOSWITCH_READY | HUNMIN_CFG_REQ_AUTOSWITCH_MOD)) {
        if (snap->commit_syllable) {
            if ((opt->requires_bits & HUNMIN_CFG_REQ_AUTOSWITCH_READY)) {
                out->status = HUNMIN_CFG_STATUS_MASKED;
                out->reason = HUNMIN_CFG_REASON_SYLLABLE_COMMIT;
                out->effective_int = 0;
                out->store_writable = 1; /* normalized to effective 0 */
                out->effective_from = "owner";
                return 1;
            }
            out->status = HUNMIN_CFG_STATUS_UNAVAILABLE;
            out->reason = HUNMIN_CFG_REASON_SYLLABLE_COMMIT;
            out->effective_from = "owner";
            return 0;
        }
        const hunmin_cfg_reason why = autoswitch_status_reason(snap->autoswitch_data_status);
        if (why != HUNMIN_CFG_REASON_NONE) {
            out->status = HUNMIN_CFG_STATUS_UNAVAILABLE;
            out->reason = why;
            out->effective_int = 0;
            out->effective_from = "owner";
            return 0;
        }
    }

    /* Voice capability: ungranted Android RECORD_AUDIO is a prompt note, not
     * unavailability; a missing recognizer/voice path is unavailable. */
    if (opt->requires_bits & HUNMIN_CFG_REQ_VOICE_CAP) {
        if (snap->voice_capability == 0) {
            out->status = HUNMIN_CFG_STATUS_UNAVAILABLE;
            out->reason = HUNMIN_CFG_REASON_HOST_UNSUPPORTED;
            out->effective_from = "host";
            return 0;
        }
        if (snap->voice_capability == 2)
            out->note = HUNMIN_CFG_NOTE_VOICE_PERMISSION_PROMPT;
    }

    /* Android keypad rows depend on the feature existing, not current
     * visibility; hidden for an editor is an informational note. */
    if (opt->requires_bits & HUNMIN_CFG_REQ_KEYPAD_FEATURE) {
        if (!snap->keypad_feature_present) {
            out->status = HUNMIN_CFG_STATUS_UNAVAILABLE;
            out->reason = HUNMIN_CFG_REASON_FEATURE_ABSENT;
            out->effective_from = "host";
            return 0;
        }
        if (!snap->keypad_visible)
            out->note = HUNMIN_CFG_NOTE_KEYPAD_HIDDEN_FOR_EDITOR;
    }

    /* Layout resolution / write guard. */
    if (opt->requires_bits & HUNMIN_CFG_REQ_LAYOUT_DATA) {
        const int hangul_slot = opt->layout_slot == 1;
        const char *const *list = hangul_slot ? snap->hangul_layouts : snap->latin_layouts;
        const int n = hangul_slot ? snap->hangul_layout_count : snap->latin_layout_count;
        const char *const *other = hangul_slot ? snap->latin_layouts : snap->hangul_layouts;
        const int n_other = hangul_slot ? snap->latin_layout_count : snap->hangul_layout_count;
        if (snap->layout_data_missing || !list || n <= 0) {
            out->status = HUNMIN_CFG_STATUS_UNAVAILABLE;
            out->reason = HUNMIN_CFG_REASON_DATA_MISSING;
            out->effective_from = "owner";
            return 0;
        }
        if (!*desired_str) {
            /* Empty means the documented default/resolved id, never a wrong id. */
            const char *resolved = hangul_slot ? snap->resolved_hangul : snap->resolved_latin;
            const char *pick = (resolved && *resolved && layout_in_list(list, n, resolved))
                                   ? resolved
                                   : list[0];
            set_str(out, pick);
            out->note = HUNMIN_CFG_NOTE_RESOLVED_DEFAULT;
            out->effective_from = "default";
        } else if (!layout_in_list(list, n, desired_str)) {
            out->status = HUNMIN_CFG_STATUS_INVALID;
            out->reason = layout_in_list(other, n_other, desired_str)
                              ? HUNMIN_CFG_REASON_LAYOUT_WRONG_MODE
                              : HUNMIN_CFG_REASON_LAYOUT_UNSUPPORTED;
            out->effective_from = "owner";
            return 0;
        } else {
            set_str(out, desired_str);
        }
    }

    /* Domain/type validation. */
    if (opt->kind == HUNMIN_CFG_KIND_ACTION) {
        out->store_writable = 0;
        out->effective_int = desired_int;
        if (opt->type == HUNMIN_CFG_TYPE_ACTION)
            out->effective_from = "action";
        return 1;
    }

    switch (opt->type) {
    case HUNMIN_CFG_TYPE_INT:
    case HUNMIN_CFG_TYPE_BOOL:
        if (opt->type == HUNMIN_CFG_TYPE_BOOL &&
            !(desired_int == 0 || desired_int == 1)) {
            out->status = HUNMIN_CFG_STATUS_INVALID;
            out->reason = HUNMIN_CFG_REASON_DOMAIN_INVALID;
            out->effective_from = "owner";
            return 0;
        }
        if (opt->has_range &&
            (desired_int < opt->min_value || desired_int > opt->max_value)) {
            out->status = HUNMIN_CFG_STATUS_INVALID;
            out->reason = HUNMIN_CFG_REASON_DOMAIN_INVALID;
            out->effective_from = "owner";
            return 0;
        }
        if (option_id == HUNMIN_CFG_OPT_KEYPAD_EDGE_MARGIN) {
            const int allowed[] = {0, 1, 2, 3, 5, 8};
            int ok = 0;
            for (size_t i = 0; i < sizeof allowed / sizeof allowed[0]; ++i)
                if (desired_int == allowed[i]) ok = 1;
            if (!ok) {
                out->status = HUNMIN_CFG_STATUS_INVALID;
                out->reason = HUNMIN_CFG_REASON_DOMAIN_INVALID;
                out->effective_from = "owner";
                return 0;
            }
        }
        if (option_id == HUNMIN_CFG_OPT_KEYPAD_LONG_PRESS_TIMEOUT) {
            const int allowed[] = {100, 150, 200, 300, 400, 500};
            int ok = 0;
            for (size_t i = 0; i < sizeof allowed / sizeof allowed[0]; ++i)
                if (desired_int == allowed[i]) ok = 1;
            if (!ok) {
                out->status = HUNMIN_CFG_STATUS_INVALID;
                out->reason = HUNMIN_CFG_REASON_DOMAIN_INVALID;
                out->effective_from = "owner";
                return 0;
            }
        }
        out->effective_int = desired_int;
        break;
    case HUNMIN_CFG_TYPE_STRING:
    case HUNMIN_CFG_TYPE_ENUM:
    case HUNMIN_CFG_TYPE_KEYLIST:
        if (strlen(desired_str) >= HUNMIN_CONFIG_STR_CAP - 1) {
            out->status = HUNMIN_CFG_STATUS_INVALID;
            out->reason = HUNMIN_CFG_REASON_DOMAIN_INVALID;
            out->effective_from = "owner";
            return 0;
        }
        /* Codec checks that must be identical on every frontend. */
        if (opt->requires_bits & HUNMIN_CFG_REQ_COMMIT_CODEC) {
            if (strcmp(desired_str, "word") != 0 && strcmp(desired_str, "syllable") != 0) {
                out->status = HUNMIN_CFG_STATUS_INVALID;
                out->reason = HUNMIN_CFG_REASON_DOMAIN_INVALID;
                out->effective_from = "owner";
                return 0;
            }
        }
        if (opt->requires_bits & HUNMIN_CFG_REQ_MODIFIER_CODEC) {
            if (!modifier_valid(desired_str)) {
                out->status = HUNMIN_CFG_STATUS_INVALID;
                out->reason = HUNMIN_CFG_REASON_KEY_GRAMMAR_INVALID;
                out->effective_from = "owner";
                return 0;
            }
        }
        if (opt->requires_bits & HUNMIN_CFG_REQ_SELECTION_CODEC) {
            if (snap->selection_key_conflict) {
                out->status = HUNMIN_CFG_STATUS_REFUSED;
                out->reason = HUNMIN_CFG_REASON_KEY_CONFLICT;
                snprintf(out->detail, sizeof out->detail, "%s",
                         snap->selection_conflict_owner ? snap->selection_conflict_owner
                                                        : "host-binding");
                out->effective_from = "owner";
                return 0;
            }
            if (desired_str[0] == '\0') {
                set_str(out, HUNMIN_CANDIDATE_SELECT_KEYS_DEFAULT);
                out->effective_from = "default";
            } else if (!hunmin_candidate_select_keys_valid(desired_str)) {
                out->status = HUNMIN_CFG_STATUS_INVALID;
                out->reason = HUNMIN_CFG_REASON_KEY_GRAMMAR_INVALID;
                out->effective_from = "owner";
                return 0;
            } else {
                set_str(out, desired_str);
            }
        } else if (!(opt->requires_bits & HUNMIN_CFG_REQ_LAYOUT_DATA)) {
            set_str(out, desired_str);
        }
        break;
    case HUNMIN_CFG_TYPE_ACTION:
        break;
    }

    /* Owner grammar/domain validation (host-specific key grammar etc.). */
    if (snap->owner_accept &&
        !snap->owner_accept(option_id, desired_int, desired_str,
                            snap->owner_accept_user)) {
        out->status = HUNMIN_CFG_STATUS_REFUSED;
        out->reason = HUNMIN_CFG_REASON_OWNER_REFUSED;
        out->effective_from = "owner";
        return 0;
    }

    /* Environment overrides are read-back, never hidden as stored active.
     * The store write remains permitted; effective reports the override. */
    if (option_id == HUNMIN_CFG_OPT_HANGUL_LAYOUT &&
        snap->env_hangul_layout && *snap->env_hangul_layout) {
        out->status = HUNMIN_CFG_STATUS_MASKED;
        out->reason = HUNMIN_CFG_REASON_ENV_OVERRIDE;
        out->note = HUNMIN_CFG_NOTE_MASKED_BY_ENV;
        set_str(out, snap->env_hangul_layout);
        out->store_writable = 1;
        out->effective_from = "env";
        return 1;
    }
    if (option_id == HUNMIN_CFG_OPT_LATIN_LAYOUT &&
        snap->env_latin_layout && *snap->env_latin_layout) {
        out->status = HUNMIN_CFG_STATUS_MASKED;
        out->reason = HUNMIN_CFG_REASON_ENV_OVERRIDE;
        out->note = HUNMIN_CFG_NOTE_MASKED_BY_ENV;
        set_str(out, snap->env_latin_layout);
        out->store_writable = 1;
        out->effective_from = "env";
        return 1;
    }
    if (option_id == HUNMIN_CFG_OPT_AUTOSWITCH && snap->env_autoswitch >= 0) {
        out->status = HUNMIN_CFG_STATUS_MASKED;
        out->reason = HUNMIN_CFG_REASON_ENV_OVERRIDE;
        out->note = HUNMIN_CFG_NOTE_MASKED_BY_ENV;
        out->effective_int = snap->env_autoswitch ? 1 : 0;
        out->store_writable = 1;
        out->effective_from = "env";
        return 1;
    }
    if (option_id == HUNMIN_CFG_OPT_SUGGESTION_RECORD_ENABLED &&
        snap->env_record_override >= 0) {
        out->status = HUNMIN_CFG_STATUS_MASKED;
        out->reason = HUNMIN_CFG_REASON_ENV_OVERRIDE;
        out->note = HUNMIN_CFG_NOTE_MASKED_BY_ENV;
        out->effective_int = snap->env_record_override ? 1 : 0;
        out->store_writable = 1;
        out->effective_from = "env";
        return 1;
    }
    if (option_id >= 0 && option_id < 32 &&
        (snap->env_override_mask & (1u << option_id))) {
        out->status = HUNMIN_CFG_STATUS_MASKED;
        out->reason = HUNMIN_CFG_REASON_ENV_OVERRIDE;
        out->note = HUNMIN_CFG_NOTE_MASKED_BY_ENV;
        out->store_writable = 1;
        out->effective_from = "env";
        return 1;
    }

    if (option_id == HUNMIN_CFG_OPT_AUTOSWITCH && snap->host_delivery_interim)
        out->note = HUNMIN_CFG_NOTE_INTERIM_DELIVERY;

    out->store_writable = 1;
    if (!out->effective_from || strcmp(out->effective_from, "request") != 0)
        out->effective_from = "request";
    return 1;
}

void hunmin_config_reconcile_readback(int option_id,
                                      int64_t requested_int,
                                      const char *requested_str,
                                      int64_t readback_int,
                                      const char *readback_str,
                                      hunmin_cfg_result *out) {
    if (!out) return;
    clear_result(out);
    if (!requested_str) requested_str = "";
    if (!readback_str) readback_str = "";
    const hunmin_cfg_option *opt = hunmin_config_by_index(option_id);
    if (!opt) {
        out->status = HUNMIN_CFG_STATUS_INVALID;
        out->reason = HUNMIN_CFG_REASON_DOMAIN_INVALID;
        return;
    }
    const int int_type = opt->type == HUNMIN_CFG_TYPE_INT ||
                         opt->type == HUNMIN_CFG_TYPE_BOOL;
    const int same = int_type ? (readback_int == requested_int)
                              : (strcmp(readback_str, requested_str) == 0);
    out->effective_int = readback_int;
    set_str(out, readback_str);
    out->effective_from = "owner";
    if (same) {
        out->status = HUNMIN_CFG_STATUS_OK;
        out->reason = HUNMIN_CFG_REASON_NONE;
        return;
    }
    /* A dependency mask (autoswitch under syllable) is reported as masked. */
    if (option_id == HUNMIN_CFG_OPT_AUTOSWITCH && requested_int != 0 && readback_int == 0) {
        out->status = HUNMIN_CFG_STATUS_MASKED;
        out->reason = HUNMIN_CFG_REASON_SYLLABLE_COMMIT;
        return;
    }
    out->status = HUNMIN_CFG_STATUS_REFUSED;
    out->reason = HUNMIN_CFG_REASON_OWNER_REFUSED;
}

void hunmin_config_store_failed(int64_t previous_int,
                                const char *previous_str,
                                hunmin_cfg_result *out) {
    if (!out) return;
    clear_result(out);
    out->status = HUNMIN_CFG_STATUS_STORE_FAILED;
    out->reason = HUNMIN_CFG_REASON_STORE_FAILED;
    out->store_writable = 0;
    out->effective_int = previous_int;
    set_str(out, previous_str ? previous_str : "");
    out->effective_from = "owner";
}

int hunmin_config_hidden_by_build(int option_id, const hunmin_cfg_snapshot *snap,
                                  hunmin_cfg_frontend fe) {
    if (!snap) return 0;
    if (option_id != HUNMIN_CFG_OPT_SUGGESTION_RECORD_ENABLED &&
        option_id != HUNMIN_CFG_OPT_SUGGESTION_RECORD_RESET)
        return 0;
    if (snap->record_build) return 0;
    (void)fe;
    /* All four frontends omit the rows in a default build (fcitx5 option is
     * compile-time absent; IBus window #ifdef; TSF/Android flag-gated). */
    return 1;
}

int hunmin_config_evaluate_reset(int option_id, const hunmin_cfg_snapshot *snap,
                                 int64_t default_int, const char *default_str,
                                 hunmin_cfg_result *out) {
    return hunmin_config_evaluate(option_id, snap, default_int, default_str, out);
}

int hunmin_config_resolve_layout(const hunmin_cfg_snapshot *snap, int layout_slot,
                                 const char *stored, char *out, size_t cap,
                                 int *resolved_default) {
    if (resolved_default) *resolved_default = 0;
    if (!snap || !out || cap == 0) return 0;
    out[0] = '\0';
    const char *const *list = layout_slot == 1 ? snap->hangul_layouts : snap->latin_layouts;
    const int n = layout_slot == 1 ? snap->hangul_layout_count : snap->latin_layout_count;
    if (snap->layout_data_missing || !list || n <= 0) return 0;
    if (stored && *stored && layout_in_list(list, n, stored)) {
        snprintf(out, cap, "%s", stored);
        return 1;
    }
    const char *resolved = layout_slot == 1 ? snap->resolved_hangul : snap->resolved_latin;
    const char *pick = (resolved && *resolved && layout_in_list(list, n, resolved))
                           ? resolved
                           : list[0];
    snprintf(out, cap, "%s", pick);
    if (resolved_default) *resolved_default = 1;
    return 1;
}
