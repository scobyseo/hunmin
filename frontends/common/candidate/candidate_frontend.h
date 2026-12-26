/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * candidate_frontend.h - shared frontend glue for FE24 candidate suggestions and the
 * fcitx5/IBus candidate surfaces (issue #462, docs/DESIGN-LINUX-CANDIDATE.md).
 *
 * The module owns the one candidate view per layer/context (owner, rows,
 * cursor, suspend bookkeeping), FE24 presentation refresh, key-action routing
 * and (under HUNMIN_SUGGESTION_RECORD) the FE25 suggestion-record writer hook. It stores
 * no raw word buffers and no typed-key counter (FE3); those come from the
 * engine as borrowed pointers (candidate_typed_word / typed_key_count).
 */
#ifndef HUNMIN_CANDIDATE_FRONTEND_H
#define HUNMIN_CANDIDATE_FRONTEND_H

#include <stdint.h>

#include <hunmin.h>

#include "candidate_view.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct hunmin_candidate_frontend hunmin_candidate_frontend;

/* Shared deferred mixed scheduler hooks (#339). The frontend common glue owns
 * the job sequence and request lifetime; host adapters supply an off-thread
 * worker + owner-post mechanism through this table. submit/cancel run on the
 * owner thread; post_owner schedules hunmin_candidate_frontend_mixed_complete
 * on the owner thread. */
typedef struct hunmin_candidate_mixed_hooks {
    void *user;
    int (*submit)(void *user, uint64_t job_seq, hunmin_mixed_request *req);
    void (*cancel)(void *user, uint64_t job_seq);
    int (*post_owner)(void *user, uint64_t job_seq, hunmin_mixed_request *req);
    void (*ui_refresh)(void *user, uint64_t list_generation);
} hunmin_candidate_mixed_hooks;

typedef struct hunmin_candidate_host {
    void *user;
    /* Deliver precomposed commit text to the client (non-empty text only). */
    void (*deliver)(void *user, const char *text);
    /* The candidate window changed: open=1 publish the current view, open=0
     * clear it (and refresh preedit/UI). */
    void (*window_changed)(void *user, int open);
    /* Hanja session operations (owner HANJA). */
    int (*hanja_is_conversion_active)(void *user);
    /* 1 = handled and still open/reopened, 0 = finished/closed, -1 = failed. */
    int (*hanja_commit_row)(void *user, int row);
    /* Left/Right match-length step; returns 1 when handled. */
    int (*hanja_step)(void *user, int direction);
    void (*hanja_finish)(void *user);
    void (*hanja_close)(void *user);
    /* Attempt to open Hanja (forward or reverse); returns 1 opened. On success
     * the callback populates the shared view via hunmin_candidate_frontend_begin_rows/add_row. */
    int (*hanja_open)(void *user);
    int page_size; /* host page ceiling: fcitx5 10, IBus 9 */
    /* Optional: only the cursor moved (keep the existing list object); NULL
     * falls back to window_changed(1). */
    void (*cursor_changed)(void *user);
    /* Clear adapter-owned FE22 reverse-Hanja metadata on reset/rebuild. */
    void (*hanja_reset_metadata)(void *user);
    /* Apply a local pending language judgement after confirmed candidate
     * delivery (HUNMIN_LANGUAGE_HANGUL/LATIN). Return 1 when the adapter
     * switched the layer; the adapter owns host surface updates and any
     * boundary commit the switch produces. NULL keeps the judgement
     * discarded. */
    int (*apply_language)(void *user, int language);
} hunmin_candidate_host;

/* Create/destroy one frontend state (registers in the process registry for
 * opt-in/reset coordination). host is copied. */
hunmin_candidate_frontend *hunmin_candidate_frontend_new(const char *frontend_id,
                                                        const hunmin_candidate_host *host);
void hunmin_candidate_frontend_free(hunmin_candidate_frontend *cf);

/* Bind the layer this state owns and apply candidate options. */
void hunmin_candidate_frontend_bind_layer(hunmin_candidate_frontend *cf,
                                          hunmin_buffered_preedit *layer);
hunmin_buffered_preedit *hunmin_candidate_frontend_layer(const hunmin_candidate_frontend *cf);
void hunmin_candidate_frontend_set_latin_layout(hunmin_candidate_frontend *cf,
                                                const char *latin_layout);
/* The Hangul layout id recorded as FE25 `lay` in every round (including Latin
 * rounds, where the active layout is the Latin one). NULL falls back to the
 * layer's active id while it is in Hangul mode. */
void hunmin_candidate_frontend_set_hangul_layout(hunmin_candidate_frontend *cf,
                                                 const char *hangul_layout);
/* Configure candidate presentation/record options. max is clamped 1..8;
 * min_margin_milli < 0 becomes 0. Disabling closes a stale FE24 window while
 * leaving Hanja/FE21 untouched. The process suggestion hook owns the effective
 * opt-in truth table; `suggestion_record` is accepted for adapter call-site
 * compatibility and is not cached in the view. */
void hunmin_candidate_frontend_configure(hunmin_candidate_frontend *cf, int enabled,
                                         int max, int min_margin_milli, int suggestion_record);

/* #498/FE26: the complete canonical candidate option set applied once by the
 * shared frontend. A field left at -1 (or select_keys == NULL) preserves the
 * documented default rather than overwriting a configured value; list_max == 0
 * with has_list_max == 0 uses the legacy min(16, max(5, shown_max)) fallback. */
typedef struct hunmin_candidate_options {
    int enabled;                 /* 0/1; -1 = keep current */
    int shown_max;               /* 1..8; -1 = default (2) */
    int has_list_max;            /* 1 when list_max is explicitly stored */
    int list_max;                /* 1..16 when has_list_max; else derived */
    int show_exact;              /* 0/1; -1 = default 0 */
    int min_margin_milli;        /* >=0; -1 = default 0 */
    int guard_dist0;             /* 0/1; -1 = default 1 */
    int guard_suppress_valid;    /* 0/1; -1 = default 0 */
    int edit_radius;             /* 0/1; -1 = default 1 */
    int surface;                 /* engine candidate_surface; -1 = keep/0 */
    int suggestion_record;       /* 0/1 (hook owns effective truth) */
    const char *select_keys;     /* NULL/empty = default F1,F2,,,,,, */
} hunmin_candidate_options;

/* Fill *out with the documented defaults for fields a caller leaves unset. */
void hunmin_candidate_options_defaults(hunmin_candidate_options *out);
/* Configure the full canonical candidate option set (#498/FE26). Returns 1
 * when select_keys was valid (or absent), 0 when its default was used. */
int hunmin_candidate_frontend_configure_options(hunmin_candidate_frontend *cf,
                                                const hunmin_candidate_options *opts);
/* Configure + Latin layout + prepare in one call (full option set). */
int hunmin_candidate_frontend_apply_options(hunmin_candidate_frontend *cf,
                                            const hunmin_candidate_options *opts,
                                            const char *latin_layout);
const hunmin_candidate_options *hunmin_candidate_frontend_options(
    const hunmin_candidate_frontend *cf);
/* Set the canonical candidate selection-key list (#308, persisted per
 * frontend config). Valid text is stored and applied to the bound layer's
 * candidate_select_key_0..7/_shift_0..7 options; NULL/empty/invalid stores
 * and applies the default F1,F2,,,,,,. Returns 1 when the text was valid,
 * 0 when the default was used. */
int hunmin_candidate_frontend_set_select_keys(hunmin_candidate_frontend *cf,
                                              const char *keys);
const char *hunmin_candidate_frontend_select_keys(const hunmin_candidate_frontend *cf);
int hunmin_candidate_frontend_enabled(const hunmin_candidate_frontend *cf);
/* Configure, set the Latin layout, and prepare a bound layer in one call. */
void hunmin_candidate_frontend_apply_config(hunmin_candidate_frontend *cf,
                                            int enabled, int max,
                                            int min_margin_milli,
                                            int suggestion_record,
                                            const char *latin_layout);
/* Precompose a borrowed engine string into a newly allocated UTF-8 string. */
char *hunmin_candidate_frontend_precompose_dup(const char *raw);
/* Resolve the Linux person-owned user dictionary path
 * (${HUNMIN_USER_DICT} override, else ${XDG_CONFIG_HOME:-$HOME/.config}/hunmin/user-words.txt).
 * Returns a malloc'd string or NULL when no path can be resolved. */
char *hunmin_candidate_frontend_user_dict_path(void);
/* Load that file read-only into the layer's user dictionary (returns the
 * engine's hunmin_buffered_preedit_load_user_words answer). */
int hunmin_candidate_frontend_load_user_words(hunmin_buffered_preedit *layer);
/* Hanja match-length step and suggestion-row fill (FE21). */
int hunmin_candidate_frontend_hanja_step(hunmin_candidate_frontend *cf,
                                         hunmin_ctx *ctx, int direction);
/* Forward Hanja/conversion open: begin the conversion on `lookup` and fill the
 * shared view; returns the row count (>0) or 0 on failure (conversion cancelled). */
int hunmin_candidate_frontend_hanja_begin_conversion(hunmin_candidate_frontend *cf,
                                                     hunmin_ctx *ctx,
                                                     hunmin_conversion *conv,
                                                     const char *lookup,
                                                     int fallback_kind);
/* Forward conversion row choice: select `chosen`, refill rows on a remainder.
 * Returns >0 reopened rows, 0 finished (caller commits/cancels), -1 failure. */
int hunmin_candidate_frontend_hanja_select_rows(hunmin_candidate_frontend *cf,
                                                hunmin_ctx *ctx,
                                                hunmin_conversion *conv,
                                                const char *chosen, int consumed,
                                                int fallback_kind);

/* Warm the engine candidate data for a layout pair off the key path. */
int hunmin_candidate_warm_probe(hunmin_ctx *ctx, const char *layout, const char *latin,
                                int max, int min_margin_milli);
/* #498/FE26: the same warm probe over the full canonical option set so the
 * off-key-path probe cannot desynchronise from the configured layer. */
int hunmin_candidate_warm_probe_options(hunmin_ctx *ctx, const char *layout,
                                        const char *latin,
                                        const hunmin_candidate_options *opts);

/* Apply options to the bound layer and prepare the data off the key path.
 * Returns 1 ready, 0 absent/failed/disabled. */
int hunmin_candidate_frontend_prepare(hunmin_candidate_frontend *cf);
/* Refresh/present the FE24 list from the engine and write an FE25 suggestion
 * round when enabled. Returns shown row count (0 when closed/absent). */
int hunmin_candidate_frontend_refresh(hunmin_candidate_frontend *cf);
/* Register/clear the deferred mixed worker hooks; NULL disables scheduling
 * (the key path then skips mixed entirely). submit/cancel run on the owner
 * thread; submit return convention:
 *   0 not accepted (glue drops the request fail-closed),
 *   1 accepted; the worker owns the scheduler request ref and, after compute
 *     reaches completed, calls hunmin_candidate_frontend_mixed_post_owner()
 *     from its worker thread (the production path). If post_owner returns 1
 *     the owner-thread callback owns that ref and must call
 *     hunmin_candidate_frontend_mixed_complete() and then release the ref;
 *     if it returns 0 the worker releases the ref itself. Cancellation/stop
 *     without completion releases the ref without posting.
 *   2 compute completed inline; shared glue invokes the post_owner hook
 *     itself on the owner thread with the same ownership rule.
 * post_owner must only schedule/enqueue owner-thread work (never run mixed
 * prepare/commit on the worker thread) and must be drop-safe after teardown. */
int hunmin_candidate_frontend_set_mixed_hooks(hunmin_candidate_frontend *cf,
                                              const hunmin_candidate_mixed_hooks *hooks);
/* Worker-thread bridge that invokes the registered post_owner hook. Requires
 * the host's submit to have started a worker whose lifetime is joined before
 * hunmin_candidate_frontend_free; the bridge checks registry liveness under
 * the shared registry lock and returns 0 for an unregistered/freed frontend
 * or when the hook declines (caller releases the scheduler request ref). */
int hunmin_candidate_frontend_mixed_post_owner(hunmin_candidate_frontend *cf,
                                               uint64_t job_seq,
                                               hunmin_mixed_request *req);
/* Owner-thread completion callback for the deferred mixed worker; validates
 * job_seq/layer state, runs staged prepare -> FE25 precommit -> commit publish
 * (fail-closed on any precommit failure) and swaps the preallocated view. */
void hunmin_candidate_frontend_mixed_complete(hunmin_candidate_frontend *cf,
                                              uint64_t job_seq,
                                              hunmin_mixed_request *req);

/* Refresh reason (#509): a BackSpace-only restore refresh settles the old FE25
 * round from the restored observed word and renders the restored list WITHOUT
 * writing a new pending round until the next typed key. */
typedef enum hunmin_candidate_refresh_reason {
    HUNMIN_CANDIDATE_REFRESH_NORMAL = 0,
    HUNMIN_CANDIDATE_REFRESH_RESTORED = 1,
} hunmin_candidate_refresh_reason;
int hunmin_candidate_frontend_refresh_reason(hunmin_candidate_frontend *cf, int reason);

/* View accessors. */
const hunmin_candidate_view *hunmin_candidate_frontend_view(const hunmin_candidate_frontend *cf);
int hunmin_candidate_frontend_candidates_open(const hunmin_candidate_frontend *cf);
void hunmin_candidate_frontend_begin_rows(hunmin_candidate_frontend *cf,
                                          hunmin_candidate_owner owner);
int hunmin_candidate_frontend_add_row(hunmin_candidate_frontend *cf, const char *text,
                                      const char *detail, int candidate_index, int consumed);
void hunmin_candidate_frontend_set_cursor(hunmin_candidate_frontend *cf, int cursor);
void hunmin_candidate_frontend_notify_window(hunmin_candidate_frontend *cf, int open);
/* Populate the shared view with Hanja/idiom suggestion rows from ctx (n entries);
 * returns kept count, 0 on empty/failure. */
int hunmin_candidate_frontend_fill_suggest_rows(hunmin_candidate_frontend *cf,
                                                hunmin_ctx *ctx, int n, int fallback_kind);

/* Key/event routing. */
/* HUNMIN_KEY_CANDIDATE: 1 consumed, 2 stale choose needs classifier re-run,
 * 0 declined to client (FE24 Left/Right). */
int hunmin_candidate_frontend_handle_candidate_key(hunmin_candidate_frontend *cf,
                                                   const hunmin_key_event *ev);
/* HUNMIN_KEY_CANDIDATE_SELECT: 1 handled, 0 stale (caller reclassifies).
 * Event-aware form resolves the engine target via candidate_select_target
 * (digits 1/2 and configured key/cursor); handle_select_key selects the
 * highlighted cursor row. */
int hunmin_candidate_frontend_handle_select_key(hunmin_candidate_frontend *cf);
int hunmin_candidate_frontend_handle_select_key_event(hunmin_candidate_frontend *cf,
                                                      const hunmin_key_event *ev);
/* Tap/click on view row index: 1 handled (committed/reopened), 0 stale/failed. */
int hunmin_candidate_frontend_select_row(hunmin_candidate_frontend *cf, int row);
/* Hanja trigger (F9 in fcitx5, Hangul_Hanja/Control_R in IBus): 1 consumed,
 * 0 pass-through. Handles settle/suspend/open-failure-unsuspend per design §3.3. */
int hunmin_candidate_frontend_toggle_hanja(hunmin_candidate_frontend *cf);

/* Per-key lifecycle helpers. observed_final_word is a borrowed engine string
 * (commitment normal form) valid for the call; NULL means unobserved. */
void hunmin_candidate_frontend_hide_view(hunmin_candidate_frontend *cf);
void hunmin_candidate_frontend_clear_view(hunmin_candidate_frontend *cf);
void hunmin_candidate_frontend_after_feed(hunmin_candidate_frontend *cf,
                                          const char *observed_final_word,
                                          int word_ended, int mode_changed);
/* Same with the refresh reason marker: a consumed BackSpace passes RESTORED so
 * the old round settles and the restored list renders without a new round. */
void hunmin_candidate_frontend_after_feed_reason(hunmin_candidate_frontend *cf,
                                                 const char *observed_final_word,
                                                 int word_ended, int mode_changed,
                                                 int reason);
void hunmin_candidate_frontend_dismiss(hunmin_candidate_frontend *cf,
                                       const char *observed_word);
void hunmin_candidate_frontend_boundary(hunmin_candidate_frontend *cf,
                                        const char *observed_word);
void hunmin_candidate_frontend_language_switched(hunmin_candidate_frontend *cf);
void hunmin_candidate_frontend_focus_clear(hunmin_candidate_frontend *cf,
                                           const char *observed_word_or_null);
void hunmin_candidate_frontend_suspend(hunmin_candidate_frontend *cf, int suspended);
/* Clear local round/view without writing (secure entry / reset paths). */
void hunmin_candidate_frontend_clear_local(hunmin_candidate_frontend *cf);
/* Reset/suspend helper for adapter reset/rebuild paths. */
void hunmin_candidate_frontend_reset_local(hunmin_candidate_frontend *cf);
/* Settle/close candidate state before a layer rebuild (layout/policy/config).
 * Call after finishing an active Hanja conversion; clears suspend and view. */
void hunmin_candidate_frontend_layer_rebuild(hunmin_candidate_frontend *cf);

/* Call on each non-secure enabled Hangul text key (FE25 live-key queue; no
 * key/file I/O, uses the layout digest prepared at bind/layout change). */
void hunmin_candidate_frontend_live_key(hunmin_candidate_frontend *cf,
                                        uint32_t key_base);

/* Process-level coordination (registry of every live frontend state). */
/* Recompute opt-in under the env/stored truth table; a live ON->OFF transition
 * settles an open round via round boundary with the observed word before
 * disabling writes. Returns effective enabled state. */
int hunmin_candidate_process_set_opt_in(int stored_opt_in);
/* Clear every live helper's view/round and candidate context ring without
 * writing, then reset key/ring/state files under the lock. */
int hunmin_candidate_process_reset(void);
int hunmin_candidate_process_reset_files_only(void);
/* IBus reset nonce coordinator: records the startup baseline and runs one
 * process-wide reset when a newer nonce is observed. Returns 1 on reset. */
int hunmin_candidate_process_handle_reset_nonce(uint32_t nonce, int startup);
/* Number of live candidate frontend states in this process. */
int hunmin_candidate_process_live_count(void);

#ifdef __cplusplus
}
#endif

#endif /* HUNMIN_CANDIDATE_FRONTEND_H */
