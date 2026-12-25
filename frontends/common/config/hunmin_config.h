/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * hunmin_config.h - one shared frontend configuration inventory, dependency
 * evaluator and read-back/write-guard model (FE11/FE26, issue #498;
 * docs/DESIGN-FRONTEND-CONFIG.md).
 *
 * The option descriptors (canonical ids, owners, categories, native store
 * mappings and FE26 exceptions) live once in hunmin_config.c. Each frontend
 * adapter supplies only storage, UI widgets, key capture, capability answers
 * and its store defaults; it never hand-codes a dependency predicate.
 */
#ifndef HUNMIN_COMMON_CONFIG_H_
#define HUNMIN_COMMON_CONFIG_H_

#include <stddef.h>
#include <stdint.h>

#include <hunmin.h>

#ifdef __cplusplus
extern "C" {
#endif

#define HUNMIN_CONFIG_STR_CAP 512
#define HUNMIN_CONFIG_MAX_LAYOUTS 64

typedef enum {
    HUNMIN_CFG_FRONTEND_TSF = 0,
    HUNMIN_CFG_FRONTEND_FCITX5 = 1,
    HUNMIN_CFG_FRONTEND_IBUS = 2,
    HUNMIN_CFG_FRONTEND_ANDROID = 3,
    HUNMIN_CFG_FRONTEND_COUNT = 4
} hunmin_cfg_frontend;

typedef enum {
    HUNMIN_CFG_OWNER_ENGINE_SHARED = 0,
    HUNMIN_CFG_OWNER_HOST = 1
} hunmin_cfg_owner;

typedef enum {
    HUNMIN_CFG_KIND_VALUE = 0,
    HUNMIN_CFG_KIND_ACTION = 1
} hunmin_cfg_kind;

typedef enum {
    HUNMIN_CFG_CAT_LAYOUT = 0,
    HUNMIN_CFG_CAT_INPUT,
    HUNMIN_CFG_CAT_CANDIDATE,
    HUNMIN_CFG_CAT_SPECIAL,
    HUNMIN_CFG_CAT_SUGGESTION,
    HUNMIN_CFG_CAT_HOST_UI,
    HUNMIN_CFG_CAT_ACTION
} hunmin_cfg_category;

typedef enum {
    HUNMIN_CFG_TYPE_STRING = 0,
    HUNMIN_CFG_TYPE_INT,
    HUNMIN_CFG_TYPE_BOOL,
    HUNMIN_CFG_TYPE_ENUM,
    HUNMIN_CFG_TYPE_KEYLIST,
    HUNMIN_CFG_TYPE_ACTION
} hunmin_cfg_type;

/* Canonical option ids. The enum is the index into the one descriptor table;
 * the canonical string id is descriptor.name. */
typedef enum {
    HUNMIN_CFG_OPT_HANGUL_LAYOUT = 0,
    HUNMIN_CFG_OPT_LATIN_LAYOUT,
    HUNMIN_CFG_OPT_COMMIT_UNIT,
    HUNMIN_CFG_OPT_AUTOSWITCH,
    HUNMIN_CFG_OPT_LANGUAGE_KEYS,
    HUNMIN_CFG_OPT_HANJA_KEY,
    HUNMIN_CFG_OPT_CANDIDATE_ENABLED,
    HUNMIN_CFG_OPT_CANDIDATE_SHOWN_MAX,
    HUNMIN_CFG_OPT_CANDIDATE_MAX,
    HUNMIN_CFG_OPT_CANDIDATE_SHOW_EXACT,
    HUNMIN_CFG_OPT_CANDIDATE_MIN_MARGIN_MILLI,
    HUNMIN_CFG_OPT_CANDIDATE_GUARD_DIST0,
    HUNMIN_CFG_OPT_CANDIDATE_GUARD_SUPPRESS_VALID,
    HUNMIN_CFG_OPT_CANDIDATE_EDIT_RADIUS,
    HUNMIN_CFG_OPT_CANDIDATE_SELECT_KEYS,
    HUNMIN_CFG_OPT_SPECIAL_AUTOSWITCH_MOD,
    HUNMIN_CFG_OPT_SPECIAL_VOICE_MOD,
    HUNMIN_CFG_OPT_SUGGESTION_RECORD_ENABLED,
    HUNMIN_CFG_OPT_SUGGESTION_RECORD_RESET,
    HUNMIN_CFG_OPT_TOOLBAR_STYLE,
    HUNMIN_CFG_OPT_KEYPAD_DELETE_UNIT,
    HUNMIN_CFG_OPT_KEYPAD_EDGE_MARGIN,
    HUNMIN_CFG_OPT_KEYPAD_LONG_PRESS_TIMEOUT,
    HUNMIN_CFG_OPT_KEY_BINDING_VOICE,
    HUNMIN_CFG_OPT_KEY_BINDING_AUTO_TOGGLE,
    HUNMIN_CFG_OPT_RESET_ALL,
    HUNMIN_CFG_OPT_COUNT
} hunmin_cfg_option_id;

typedef enum {
    HUNMIN_CFG_STATUS_OK = 0,
    HUNMIN_CFG_STATUS_UNAVAILABLE,
    HUNMIN_CFG_STATUS_INVALID,
    HUNMIN_CFG_STATUS_REFUSED,
    HUNMIN_CFG_STATUS_CLAMPED,
    HUNMIN_CFG_STATUS_MASKED,
    HUNMIN_CFG_STATUS_STORE_FAILED,
    HUNMIN_CFG_STATUS_UNKNOWN_HOST
} hunmin_cfg_status;

typedef enum {
    HUNMIN_CFG_REASON_NONE = 0,
    HUNMIN_CFG_REASON_DATA_MISSING,
    HUNMIN_CFG_REASON_DATA_BROKEN,
    HUNMIN_CFG_REASON_LAYOUT_UNSUPPORTED,
    HUNMIN_CFG_REASON_LAYOUT_WRONG_MODE,
    HUNMIN_CFG_REASON_DOMAIN_INVALID,
    HUNMIN_CFG_REASON_AUTOSWITCH_DATA_MISSING,
    HUNMIN_CFG_REASON_AUTOSWITCH_DATA_BROKEN,
    HUNMIN_CFG_REASON_AUTOSWITCH_DATA_ERROR,
    HUNMIN_CFG_REASON_SYLLABLE_COMMIT,
    HUNMIN_CFG_REASON_CANDIDATE_DATA_MISSING,
    HUNMIN_CFG_REASON_CANDIDATE_DATA_BROKEN,
    HUNMIN_CFG_REASON_CANDIDATE_SURFACE_UNSUPPORTED,
    HUNMIN_CFG_REASON_SELECTION_SURFACE_UNSUPPORTED,
    HUNMIN_CFG_REASON_HOST_UNSUPPORTED,
    HUNMIN_CFG_REASON_FEATURE_ABSENT,
    HUNMIN_CFG_REASON_BUILD_ABSENT,
    HUNMIN_CFG_REASON_ENV_OVERRIDE,
    HUNMIN_CFG_REASON_STORE_FAILED,
    HUNMIN_CFG_REASON_NO_LIVE_HOST,
    HUNMIN_CFG_REASON_STALE_HOST,
    HUNMIN_CFG_REASON_HOST_DISAGREEMENT,
    HUNMIN_CFG_REASON_KEY_GRAMMAR_INVALID,
    HUNMIN_CFG_REASON_KEY_CONFLICT,
    HUNMIN_CFG_REASON_OWNER_REFUSED
} hunmin_cfg_reason;

typedef enum {
    HUNMIN_CFG_NOTE_NONE = 0,
    HUNMIN_CFG_NOTE_VOICE_PERMISSION_PROMPT,
    HUNMIN_CFG_NOTE_KEYPAD_HIDDEN_FOR_EDITOR,
    HUNMIN_CFG_NOTE_INTERIM_DELIVERY,
    HUNMIN_CFG_NOTE_RESOLVED_DEFAULT,
    HUNMIN_CFG_NOTE_MASKED_BY_ENV
} hunmin_cfg_note;

/* Requirement bits declared per option and answered by the adapter snapshot. */
#define HUNMIN_CFG_REQ_LAYOUT_DATA      (1u << 0)
#define HUNMIN_CFG_REQ_AUTOSWITCH_READY (1u << 1)
#define HUNMIN_CFG_REQ_VOICE_CAP        (1u << 2)
#define HUNMIN_CFG_REQ_CANDIDATE_DATA   (1u << 3)
#define HUNMIN_CFG_REQ_CANDIDATE_SURFACE (1u << 4)
#define HUNMIN_CFG_REQ_SELECTION_SURFACE (1u << 5)
#define HUNMIN_CFG_REQ_RECORD_BUILD     (1u << 6)
#define HUNMIN_CFG_REQ_KEYPAD_FEATURE   (1u << 7)
#define HUNMIN_CFG_REQ_LIVE_HOST        (1u << 8)
#define HUNMIN_CFG_REQ_AUTOSWITCH_MOD   (1u << 9)
#define HUNMIN_CFG_REQ_SELECTION_CODEC  (1u << 10)
#define HUNMIN_CFG_REQ_MODIFIER_CODEC   (1u << 11)
#define HUNMIN_CFG_REQ_COMMIT_CODEC     (1u << 12)
#define HUNMIN_CFG_REQ_RESET_ACTION     (1u << 13)

typedef struct hunmin_cfg_option {
    const char *id;                 /* canonical shared id */
    hunmin_cfg_category category;
    hunmin_cfg_owner owner;
    hunmin_cfg_kind kind;
    hunmin_cfg_type type;
    const char *default_source;     /* where the adapter's store default lives */
    int64_t min_value;
    int64_t max_value;
    int has_range;
    /* Native store key/entry per frontend, or NULL when the option is not
     * persisted there (actions, UI-only controls). */
    const char *native[HUNMIN_CFG_FRONTEND_COUNT];
    /* FE26 exception code when a shared/engine option is not offered on that
     * frontend; NULL when offered or host-only. */
    const char *exception[HUNMIN_CFG_FRONTEND_COUNT];
    int host_only;                  /* host-only presentation row (exempt) */
    unsigned requires;              /* HUNMIN_CFG_REQ_* bits */
    int layout_slot;                /* 0 none, 1 hangul, 2 latin */
    int env_override_bit;           /* -1 or index into snapshot env override */
} hunmin_cfg_option;

/* Owner's own answer for grammar/domain validation. Returns 1 accepted, 0
 * refused. May be NULL when no adapter validator is installed. */
typedef int (*hunmin_cfg_validator)(int option_id, int64_t int_value,
                                    const char *str_value, void *user);

typedef struct hunmin_cfg_snapshot {
    /* Layout data: supported ids per slot. count 0 means data missing. */
    const char *const *hangul_layouts;
    int hangul_layout_count;
    const char *const *latin_layouts;
    int latin_layout_count;
    const char *resolved_hangul;
    const char *resolved_latin;
    int layout_data_missing;

    /* Engine capability/status answers. */
    int autoswitch_data_status;     /* HUNMIN_AUTOSWITCH_DATA_* */
    int candidate_data_status;      /* HUNMIN_CANDIDATE_DATA_* */
    int candidate_surface_present;  /* host presents candidates */
    int selection_key_surface;      /* host has a selection-key config surface */
    int commit_syllable;            /* commit_unit is syllable */
    int voice_capability;           /* 0 none, 1 supported, 2 permission prompt */
    int record_build;               /* HUNMIN_SUGGESTION_RECORD compiled */
    int keypad_feature_present;
    int keypad_visible;
    int live_host_state_known;
    int host_state_stale;
    int host_state_disagreement;
    int host_delivery_interim;

    /* Environment/override answers reported by read-back. */
    int env_record_override;        /* -1 none, 0 off, 1 on */
    int env_autoswitch;             /* -1 none, 0/1 */
    const char *env_hangul_layout;  /* NULL/empty none */
    const char *env_latin_layout;
    uint32_t env_override_mask;     /* bit per option id */

    /* Extra notes/answers. */
    int selection_key_conflict;     /* 1 when a binding collides with host action */
    const char *selection_conflict_owner; /* winner/owner name for the detail */
    int store_failed;
    /* 1 when this surface needs a live host publisher for dependency rows
     * (TSF WinUI/settings); 0 for offline local-context evaluation (Android)
     * and in-process adapters that answer from the engine directly. */
    int enforce_live_host;

    hunmin_cfg_validator owner_accept;
    void *owner_accept_user;
} hunmin_cfg_snapshot;

typedef struct hunmin_cfg_result {
    hunmin_cfg_status status;
    hunmin_cfg_reason reason;
    hunmin_cfg_note note;
    int store_writable;             /* may the adapter persist the request */
    int64_t effective_int;
    char effective_str[HUNMIN_CONFIG_STR_CAP];
    char detail[64];                /* conflict winner or extra owner detail */
    const char *effective_from;     /* "request", "default", "owner", "env", "build" */
} hunmin_cfg_result;

/* One table, one definition per canonical id. */
const hunmin_cfg_option *hunmin_config_options(int *count_out);
const hunmin_cfg_option *hunmin_config_by_index(int option_id);
const hunmin_cfg_option *hunmin_config_find(const char *id);
int hunmin_config_index(const char *id); /* -1 unknown */
const char *hunmin_config_status_name(hunmin_cfg_status status);
const char *hunmin_config_reason_code(hunmin_cfg_reason reason);

/* Per-frontend native mapping lookup (one native store key per canonical id
 * and one canonical id per native store key for that frontend). NULL when the
 * option is not offered or has no persisted key there. */
const char *hunmin_config_native_name(int option_id, hunmin_cfg_frontend fe);
const char *hunmin_config_exception_code(int option_id, hunmin_cfg_frontend fe);
int hunmin_config_offered(int option_id, hunmin_cfg_frontend fe);

/* Dependency evaluation: one evaluator, no per-UI predicates. desired_str may
 * be NULL for numeric/bool/action options; desired_int is used for INT/BOOL.
 * For STRING/ENUM/KEYLIST, desired_str is required (NULL treated as empty). */
int hunmin_config_evaluate(int option_id, const hunmin_cfg_snapshot *snap,
                           int64_t desired_int, const char *desired_str,
                           hunmin_cfg_result *out);

/* Legacy absent candidate_max fallback: min(16, max(5, shown_max)). */
int hunmin_config_candidate_list_max_effective(int has_stored_row,
                                               int stored_max,
                                               int shown_max);
int hunmin_config_clamp_shown_max(int value);

/* #498/#308 conflict detection shared across frontends: parse the canonical
 * selection-key list and compare each selected binding against host bindings
 * expressed in the same canonical key representation (0 = unset,
 * HUNMIN_CANDIDATE_SELECT_NAMED_BASE + hunmin_key_id for F1..F12, printable US
 * base otherwise; shift 0/1). Returns the first conflicting rank 0..7 and the
 * index of the colliding host binding (or -1 when none). */
int hunmin_config_selection_keys_conflict(const char *select_keys,
                                          const int *host_keys,
                                          const int *host_shifts,
                                          int host_count,
                                          int *host_index_out);
int hunmin_config_clamp_candidate_max(int value);

/* Read-back reconciliation: owner returned readback after a write; a masked
 * or refused/clamped answer becomes the result the UI shows. */
void hunmin_config_reconcile_readback(int option_id,
                                      int64_t requested_int,
                                      const char *requested_str,
                                      int64_t readback_int,
                                      const char *readback_str,
                                      hunmin_cfg_result *out);

/* Store write failure: previous effective value stays visible and the request
 * is not presented as active. */
void hunmin_config_store_failed(int64_t previous_int,
                                const char *previous_str,
                                hunmin_cfg_result *out);

/* Build-capability row visibility: suggestion record/reset rows are omitted
 * (not shown inert) when the capability is absent on these frontends. */
int hunmin_config_hidden_by_build(int option_id, const hunmin_cfg_snapshot *snap,
                                  hunmin_cfg_frontend fe);

/* Reset writes the adapter's store default through the same evaluate path.
 * The adapter supplies the default value (read from its store declaration);
 * this is a convenience wrapper so reset has one contract. */
int hunmin_config_evaluate_reset(int option_id, const hunmin_cfg_snapshot *snap,
                                 int64_t default_int, const char *default_str,
                                 hunmin_cfg_result *out);

/* Canonical layout resolution read-back: stored id in slot list, else default,
 * else first supported; records whether the stored id resolved to the default. */
int hunmin_config_resolve_layout(const hunmin_cfg_snapshot *snap, int layout_slot,
                                 const char *stored, char *out, size_t cap,
                                 int *resolved_default);

#ifdef __cplusplus
}
#endif

#endif /* HUNMIN_COMMON_CONFIG_H_ */
