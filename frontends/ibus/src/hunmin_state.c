/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */
#define _POSIX_C_SOURCE 200809L
#include "hunmin_state.h"
#include "candidate_frontend.h"
#include "candidate_select_keys.h"
#include "../../common/config/hunmin_config.h"
#include "../../common/special/special_mod.h"
#include "trace/trace.h"
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct hunmin_mixed_job {
    uint64_t job;
    hunmin_mixed_request *req;
    struct hunmin_mixed_job *next;
};

struct hunmin_state {
    hunmin_ctx *ctx;
    hunmin_buffered_preedit *layer;
    char *hangul_id, *latin_id;
    int policy, caps, autoswitch_want, autoswitch_held;
    int judged_pending, judged_language;
    hunmin_state_sink sink;
    hunmin_candidate_frontend *cand;
    int cand_enabled, cand_max, cand_min_margin, cand_suggestion_record;
    hunmin_candidate_options cand_full;
    char cand_select_keys[HUNMIN_CANDIDATE_SELECT_KEYS_CAP];
    int cand_reverse; /* FE22 selection metadata, adapter-owned */
    char *selection_text;
    int selection_offset;
    unsigned int selection_nchars;
    hunmin_conversion *conv;
    char *preedit_conv;
    unsigned special_auto, special_voice; /* stored overrides (#488), 0 = default */
    unsigned special_auto_default, special_voice_default;
    /* Deferred mixed worker (issue #339): owner request is held by the shared
     * candidate glue; this worker only owns the scheduler request ref. */
    pthread_t mixed_thread;
    pthread_mutex_t mixed_mu;
    pthread_cond_t mixed_cv;
    int mixed_thread_started;
    int mixed_stop;
    int mixed_alive;
    struct hunmin_mixed_job *mixed_head, *mixed_tail;
    uint64_t mixed_cancel[32];
    int mixed_ncancel;
    uint64_t mixed_ready_job;
    hunmin_mixed_request *mixed_ready_req;
    /* FE23: saved legacy suggest list/session while this engine is unfocused. */
    hunmin_suggest_state *legacy_suggest;
};

static int mixed_cancel_has_locked(hunmin_state *s, uint64_t job) {
    for (int i = 0; i < s->mixed_ncancel; i++)
        if (s->mixed_cancel[i] == job) return 1;
    return 0;
}
static void mixed_cancel_erase_locked(hunmin_state *s, uint64_t job) {
    for (int i = 0; i < s->mixed_ncancel; i++) {
        if (s->mixed_cancel[i] == job) {
            s->mixed_cancel[i] = s->mixed_cancel[--s->mixed_ncancel];
            return;
        }
    }
}
static void mixed_cancel_add_locked(hunmin_state *s, uint64_t job) {
    if (mixed_cancel_has_locked(s, job)) return;
    if (s->mixed_ncancel >= (int)(sizeof s->mixed_cancel / sizeof s->mixed_cancel[0])) {
        memmove(&s->mixed_cancel[0], &s->mixed_cancel[1],
                (sizeof s->mixed_cancel / sizeof s->mixed_cancel[0] - 1) *
                    sizeof s->mixed_cancel[0]);
        s->mixed_ncancel--;
    }
    s->mixed_cancel[s->mixed_ncancel++] = job;
}

static char *dup_or_empty(const char *s) {
    if (!s) s = "";
    size_t n = strlen(s) + 1;
    char *p = malloc(n);
    if (p) memcpy(p, s, n);
    return p;
}

static void emit_commit(hunmin_state *s, const char *text) {
    if (!text || !*text || !s->sink.commit) return;
    char *shown = hunmin_candidate_frontend_precompose_dup(text);
    s->sink.commit(s->sink.user, shown ? shown : text);
    free(shown);
}

static const char *current_display(const hunmin_state *s) {
    if (s->conv && hunmin_conversion_active(s->conv)) return hunmin_conversion_display(s->conv);
    return s->layer ? hunmin_buffered_preedit_display(s->layer) : "";
}

static void emit_preedit(hunmin_state *s) {
    const char *raw = current_display(s);
    if (!raw) raw = "";
    char *shown = hunmin_candidate_frontend_precompose_dup(raw);
    if (!shown) shown = dup_or_empty(raw);
    free(s->preedit_conv);
    s->preedit_conv = shown;
    if (!s->sink.preedit) return;
    if (!shown) shown = "";
    int chars = 0;
    for (const unsigned char *p = (const unsigned char *)shown; *p; ++p)
        if ((*p & 0xC0) != 0x80) ++chars;
    s->sink.preedit(s->sink.user, shown, chars);
}

static void candidates_notify(hunmin_state *s, int open) {
    if (s->sink.candidates) s->sink.candidates(s->sink.user, open);
}

static void deliver_conversion(hunmin_state *s) {
    char *shown = dup_or_empty(hunmin_conversion_display(s->conv));
    if (s->layer) hunmin_buffered_preedit_reset(s->layer);
    if (s->conv) hunmin_conversion_cancel(s->conv);
    if (shown && *shown) emit_commit(s, shown);
    free(shown);
    s->cand_reverse = 0;
}

static void finish_conversion(hunmin_state *s) {
    if (!s || !s->conv || !hunmin_conversion_active(s->conv)) return;
    hunmin_conversion_finish(s->conv);
    deliver_conversion(s);
}

static void layer_free(hunmin_state *s) {
    /* Unbind before freeing: the shared view's layer pointer must never
     * dangle after a rebuild/failure (design §4.3). */
    if (s->cand) hunmin_candidate_frontend_bind_layer(s->cand, NULL);
    if (s->layer) hunmin_buffered_preedit_free(s->layer);
    s->layer = NULL;
}

static bool ensure_layer(hunmin_state *s);
static void special_perform(void *user, hunmin_special_function fn) {
    hunmin_state *s = (hunmin_state *)user;
    int held = 0;
    if (fn == HUNMIN_SPECIAL_AUTOSWITCH && s->layer &&
        hunmin_buffered_preedit_get_option(s->layer, "autoswitch", &held))
        s->autoswitch_want = held;
}
static void host_deliver(void *u, const char *t) { emit_commit((hunmin_state *)u, t); }
static void host_window_changed(void *u, int open) {
    hunmin_state *s = (hunmin_state *)u;
    candidates_notify(s, open);
    emit_preedit(s);
}
static int host_hanja_active(void *u) {
    hunmin_state *s = (hunmin_state *)u;
    return s->conv && hunmin_conversion_active(s->conv);
}
static void host_hanja_close(void *u) {
    hunmin_state *s = (hunmin_state *)u;
    if (s->conv) hunmin_conversion_cancel(s->conv);
    s->cand_reverse = 0;
}
static void host_hanja_reset_metadata(void *u) {
    hunmin_state *s = (hunmin_state *)u;
    s->cand_reverse = 0;
    free(s->selection_text);
    s->selection_text = NULL;
    s->selection_offset = 0;
    s->selection_nchars = 0;
}
static void host_hanja_finish(void *u) { finish_conversion((hunmin_state *)u); }
static int host_hanja_step(void *u, int dir) {
    hunmin_state *s = (hunmin_state *)u;
    return hunmin_candidate_frontend_hanja_step(s->cand, s->ctx, dir);
}
static int host_hanja_commit_row(void *u, int row) {
    hunmin_state *s = (hunmin_state *)u;
    const hunmin_candidate_view *v = hunmin_candidate_frontend_view(s->cand);
    if (row < 0 || row >= hunmin_candidate_view_count(v)) return -1;
    char *chosen = dup_or_empty(hunmin_candidate_view_text(v, row));
    if (!chosen) return -1;
    if (s->cand_reverse) {
        int offset = s->selection_offset;
        unsigned int nchars = s->selection_nchars;
        s->cand_reverse = 0;
        free(s->selection_text); s->selection_text = NULL; s->selection_offset = 0; s->selection_nchars = 0;
        if (s->sink.delete_surrounding) s->sink.delete_surrounding(s->sink.user, offset, nchars);
        emit_commit(s, chosen); free(chosen);
        return 0;
    }
    int consumed = hunmin_candidate_view_consumed(v, row);
    int n = hunmin_candidate_frontend_hanja_select_rows(
        s->cand, s->ctx, s->conv, chosen, consumed, 0);
    free(chosen);
    if (n < 0) return -1;
    if (n == 0) { deliver_conversion(s); return 0; }
    return 1;
}
static int host_apply_language(void *u, int language) {
    hunmin_state *s = (hunmin_state *)u;
    if (!s->layer) return 0;
    if (hunmin_buffered_preedit_language(s->layer) == language) return 0;
    HUNMIN_TRACE_JUDGED(language);
    s->judged_pending = 1;
    s->judged_language = language;
    hunmin_key_result out = {0};
    if (!hunmin_buffered_preedit_toggle_language(s->layer, &out)) return 0;
    if (out.commit && *out.commit) emit_commit(s, out.commit);
    emit_preedit(s);
    return 1;
}

static void state_mixed_cancel(void *u, uint64_t job) {
    hunmin_state *s = (hunmin_state *)u;
    if (!s) return;
    pthread_mutex_lock(&s->mixed_mu);
    mixed_cancel_add_locked(s, job);
    pthread_mutex_unlock(&s->mixed_mu);
    pthread_cond_signal(&s->mixed_cv);
}
static void state_mixed_ui_refresh(void *u, uint64_t list_generation) {
    (void)list_generation;
    hunmin_state *s = (hunmin_state *)u;
    if (!s || !s->cand) return;
    const int open = hunmin_candidate_view_count(
        hunmin_candidate_frontend_view(s->cand)) > 0;
    candidates_notify(s, open);
    emit_preedit(s);
}
static int state_mixed_post_owner(void *u, uint64_t job,
                                  hunmin_mixed_request *req) {
    hunmin_state *s = (hunmin_state *)u;
    if (!s || !req) return 0;
    void (*notify)(void *) = NULL;
    void *user = NULL;
    hunmin_mixed_request *old = NULL;
    pthread_mutex_lock(&s->mixed_mu);
    if (!s->mixed_alive || s->mixed_stop) {
        pthread_mutex_unlock(&s->mixed_mu);
        return 0;
    }
    if (mixed_cancel_has_locked(s, job)) {
        mixed_cancel_erase_locked(s, job);
        pthread_mutex_unlock(&s->mixed_mu);
        return 0;
    }
    old = s->mixed_ready_req;
    s->mixed_ready_job = job;
    s->mixed_ready_req = req;
    notify = s->sink.schedule_mixed;
    user = s->sink.user;
    pthread_mutex_unlock(&s->mixed_mu);
    if (old)
        hunmin_buffered_preedit_candidate_mixed_request_release(old);
    if (notify) notify(user);
    return 1;
}
static void *state_mixed_worker(void *arg) {
    hunmin_state *s = (hunmin_state *)arg;
    for (;;) {
        struct hunmin_mixed_job *node = NULL;
        pthread_mutex_lock(&s->mixed_mu);
        while (!s->mixed_stop && !s->mixed_head)
            pthread_cond_wait(&s->mixed_cv, &s->mixed_mu);
        if (s->mixed_stop) {
            pthread_mutex_unlock(&s->mixed_mu);
            break;
        }
        node = s->mixed_head;
        s->mixed_head = node->next;
        if (!s->mixed_head) s->mixed_tail = NULL;
        const uint64_t job = node->job;
        hunmin_mixed_request *req = node->req;
        int skip = mixed_cancel_has_locked(s, job);
        if (skip) mixed_cancel_erase_locked(s, job);
        pthread_mutex_unlock(&s->mixed_mu);
        free(node);
        if (skip) {
            hunmin_buffered_preedit_candidate_mixed_request_release(req);
            continue;
        }
        int rc = 1;
        int stopped_or_cancelled = 0;
        while (rc == 1) {
            pthread_mutex_lock(&s->mixed_mu);
            const int stopping = s->mixed_stop || !s->mixed_alive;
            const int cancelled = mixed_cancel_has_locked(s, job);
            if (cancelled) mixed_cancel_erase_locked(s, job);
            pthread_mutex_unlock(&s->mixed_mu);
            if (stopping || cancelled) {
                stopped_or_cancelled = 1;
                break;
            }
            rc = hunmin_buffered_preedit_candidate_mixed_request_compute(req, 4);
        }
        if (rc == 2 && !stopped_or_cancelled) {
            hunmin_candidate_frontend *cf = NULL;
            pthread_mutex_lock(&s->mixed_mu);
            if (s->mixed_alive && !s->mixed_stop &&
                !mixed_cancel_has_locked(s, job))
                cf = s->cand;
            pthread_mutex_unlock(&s->mixed_mu);
            int posted = cf
                ? hunmin_candidate_frontend_mixed_post_owner(cf, job, req)
                : 0;
            if (!posted)
                hunmin_buffered_preedit_candidate_mixed_request_release(req);
        } else {
            pthread_mutex_lock(&s->mixed_mu);
            mixed_cancel_erase_locked(s, job);
            pthread_mutex_unlock(&s->mixed_mu);
            hunmin_buffered_preedit_candidate_mixed_request_release(req);
        }
    }
    return NULL;
}
static int state_mixed_submit(void *u, uint64_t job,
                              hunmin_mixed_request *req) {
    hunmin_state *s = (hunmin_state *)u;
    if (!s || !req) return 0;
    /* The shared glue already retained the scheduler ref before submit. */
    pthread_mutex_lock(&s->mixed_mu);
    if (s->mixed_stop || !s->mixed_alive) {
        pthread_mutex_unlock(&s->mixed_mu);
        return 0;
    }
    if (!s->mixed_thread_started) {
        if (pthread_create(&s->mixed_thread, NULL, state_mixed_worker, s) == 0)
            s->mixed_thread_started = 1;
    }
    if (!s->mixed_thread_started) {
        pthread_mutex_unlock(&s->mixed_mu);
        return 0;
    }
    struct hunmin_mixed_job *node = malloc(sizeof *node);
    if (!node) {
        pthread_mutex_unlock(&s->mixed_mu);
        return 0;
    }
    node->job = job;
    node->req = req;
    node->next = NULL;
    if (s->mixed_tail) s->mixed_tail->next = node;
    else s->mixed_head = node;
    s->mixed_tail = node;
    pthread_cond_signal(&s->mixed_cv);
    pthread_mutex_unlock(&s->mixed_mu);
    return 1;
}
static void state_mixed_stop(hunmin_state *s) {
    if (!s) return;
    pthread_mutex_lock(&s->mixed_mu);
    s->mixed_alive = 0;
    s->mixed_stop = 1;
    pthread_mutex_unlock(&s->mixed_mu);
    pthread_cond_broadcast(&s->mixed_cv);
    if (s->mixed_thread_started) {
        pthread_join(s->mixed_thread, NULL);
        s->mixed_thread_started = 0;
    }
    struct hunmin_mixed_job *q = NULL;
    hunmin_mixed_request *ready = NULL;
    pthread_mutex_lock(&s->mixed_mu);
    q = s->mixed_head;
    s->mixed_head = s->mixed_tail = NULL;
    s->mixed_ncancel = 0;
    ready = s->mixed_ready_req;
    s->mixed_ready_req = NULL;
    s->mixed_ready_job = 0;
    pthread_mutex_unlock(&s->mixed_mu);
    while (q) {
        struct hunmin_mixed_job *next = q->next;
        hunmin_buffered_preedit_candidate_mixed_request_release(q->req);
        free(q);
        q = next;
    }
    if (ready)
        hunmin_buffered_preedit_candidate_mixed_request_release(ready);
}

int hunmin_state_poll_mixed(hunmin_state *s) {
    if (!s || !s->cand) return 0;
    uint64_t job = 0;
    hunmin_mixed_request *req = NULL;
    pthread_mutex_lock(&s->mixed_mu);
    job = s->mixed_ready_job;
    req = s->mixed_ready_req;
    s->mixed_ready_job = 0;
    s->mixed_ready_req = NULL;
    pthread_mutex_unlock(&s->mixed_mu);
    if (!req) return 0;
    hunmin_candidate_frontend_mixed_complete(s->cand, job, req);
    hunmin_buffered_preedit_candidate_mixed_request_release(req);
    return 1;
}

static int host_hanja_open(void *u) {
    hunmin_state *s = (hunmin_state *)u;
    if (!ensure_layer(s)) return 0;
    const char *raw = hunmin_buffered_preedit_display(s->layer);
    int reverse = (!raw || !*raw);
    char *shown = reverse ? NULL : hunmin_candidate_frontend_precompose_dup(raw);
    const char *lookup = reverse ? s->selection_text : (shown ? shown : raw);
    if (!lookup || !*lookup || (reverse && (s->selection_nchars == 0 || !s->sink.delete_surrounding))) {
        free(shown); return 0;
    }
    int n = reverse ? hunmin_suggest_reverse(s->ctx, lookup)
                    : hunmin_candidate_frontend_hanja_begin_conversion(
                          s->cand, s->ctx, s->conv, lookup, 0);
    free(shown);
    if (n <= 0) return 0;
    if (reverse &&
        hunmin_candidate_frontend_fill_suggest_rows(s->cand, s->ctx, n, 0) == 0)
        return 0;
    s->cand_reverse = reverse;
    return 1;
}

static bool ensure_layer(hunmin_state *s) {
    if (!s->ctx) return false;
    if (s->layer) {
        if (hunmin_buffered_preedit_commit_policy(s->layer) == s->policy) return true;
        finish_conversion(s);
        hunmin_candidate_frontend_layer_rebuild(s->cand);
        emit_commit(s, hunmin_buffered_preedit_commit_word(s->layer));
        layer_free(s);
    }
    const char *hangul = s->hangul_id ? s->hangul_id : "dubeolsik";
    s->layer = hunmin_buffered_preedit_new(s->ctx, hangul, s->latin_id, s->policy);
    if (!s->layer) return false;
    hunmin_buffered_preedit_set_option(s->layer, "caps", s->caps);
    hunmin_buffered_preedit_load_english_shipped(s->layer);
    s->autoswitch_held = s->autoswitch_want;
    hunmin_buffered_preedit_set_option(s->layer, "autoswitch", s->autoswitch_want);
    if (!hunmin_buffered_preedit_get_option(s->layer, "autoswitch", &s->autoswitch_held)) s->autoswitch_held = 0;
    s->special_auto_default = hunmin_buffered_preedit_special_chord(s->layer, HUNMIN_SPECIAL_AUTOSWITCH);
    s->special_voice_default = hunmin_buffered_preedit_special_chord(s->layer, HUNMIN_SPECIAL_VOICE);
    if (s->policy == HUNMIN_COMMIT_AT_BOUNDARY)
        hunmin_special_bind_overrides(s->layer, s->special_auto, s->special_auto_default,
                                      s->special_voice, s->special_voice_default);
    else
        hunmin_special_bind_overrides(s->layer, 0, s->special_auto_default,
                                      s->special_voice, s->special_voice_default);
    hunmin_special_host host = {s, hunmin_special_supports_autoswitch_only, special_perform};
    hunmin_buffered_preedit_special_host(s->layer, &host);
    hunmin_candidate_frontend_bind_layer(s->cand, s->layer);
    hunmin_candidate_frontend_set_hangul_layout(s->cand, hangul);
    hunmin_candidate_frontend_set_latin_layout(s->cand, s->latin_id ? s->latin_id : "");
    s->cand_full.select_keys = s->cand_select_keys;
    (void)hunmin_candidate_frontend_apply_options(s->cand, &s->cand_full,
                                                  s->latin_id ? s->latin_id : "");
    return true;
}

hunmin_state *hunmin_state_new(const char *const *dirs, int ndirs) {
    hunmin_state *s = calloc(1, sizeof *s);
    if (!s) return NULL;
    pthread_mutex_init(&s->mixed_mu, NULL);
    pthread_cond_init(&s->mixed_cv, NULL);
    s->ctx = hunmin_ctx_new(dirs, ndirs);
    if (!s->ctx || !(s->conv = hunmin_conversion_new(s->ctx))) { hunmin_state_free(s); return NULL; }
    s->hangul_id = dup_or_empty("dubeolsik");
    s->latin_id = dup_or_empty("us-qwerty");
    s->policy = HUNMIN_COMMIT_AT_BOUNDARY;
    if (!s->hangul_id || !s->latin_id) { hunmin_state_free(s); return NULL; }
    hunmin_candidate_host host = {s, host_deliver, host_window_changed, host_hanja_active,
        host_hanja_commit_row, host_hanja_step, host_hanja_finish, host_hanja_close, host_hanja_open, 9, 0, 0, 0};
    host.hanja_reset_metadata = host_hanja_reset_metadata;
    host.apply_language = host_apply_language;
    s->cand = hunmin_candidate_frontend_new("ibus", &host);
    if (!s->cand) { hunmin_state_free(s); return NULL; }
    s->mixed_alive = 1;
    hunmin_candidate_mixed_hooks mh;
    memset(&mh, 0, sizeof mh);
    mh.user = s;
    mh.submit = state_mixed_submit;
    mh.cancel = state_mixed_cancel;
    mh.post_owner = state_mixed_post_owner;
    mh.ui_refresh = state_mixed_ui_refresh;
    hunmin_candidate_frontend_set_mixed_hooks(s->cand, &mh);
    s->cand_enabled = 1; s->cand_max = 2; s->cand_min_margin = 0; s->cand_suggestion_record = 0;
    snprintf(s->cand_select_keys, sizeof s->cand_select_keys, "%s",
             HUNMIN_CANDIDATE_SELECT_KEYS_DEFAULT);
    hunmin_candidate_options_defaults(&s->cand_full);
    s->cand_full.enabled = s->cand_enabled;
    s->cand_full.shown_max = s->cand_max;
    s->cand_full.min_margin_milli = s->cand_min_margin;
    s->cand_full.suggestion_record = s->cand_suggestion_record;
    hunmin_candidate_frontend_configure_options(s->cand, &s->cand_full);
    return s;
}

void hunmin_state_free(hunmin_state *s) {
    if (!s) return;
    if (s->legacy_suggest) {
        hunmin_suggest_state_free(s->legacy_suggest);
        s->legacy_suggest = NULL;
    }
    state_mixed_stop(s);
    if (s->cand) {
        hunmin_candidate_frontend_set_mixed_hooks(s->cand, NULL);
        hunmin_candidate_frontend_free(s->cand);
        s->cand = NULL;
    }
    pthread_cond_destroy(&s->mixed_cv);
    pthread_mutex_destroy(&s->mixed_mu);
    hunmin_conversion_free(s->conv); layer_free(s);
    free(s->hangul_id); free(s->latin_id); free(s->selection_text); free(s->preedit_conv);
    if (s->ctx) hunmin_ctx_free(s->ctx);
    free(s);
}

void hunmin_state_set_selection(hunmin_state *s, const char *selected, int offset, unsigned int nchars) {
    if (!s) return;
    if (s->cand_reverse) {
        s->cand_reverse = 0;
        hunmin_candidate_frontend_suspend(s->cand, 0);
        hunmin_candidate_frontend_clear_view(s->cand);
    }
    free(s->selection_text); s->selection_text = NULL; s->selection_offset = 0; s->selection_nchars = 0;
    if (!selected || !*selected || nchars == 0) return;
    s->selection_text = dup_or_empty(selected);
    if (s->selection_text) { s->selection_offset = offset; s->selection_nchars = nchars; }
}

void hunmin_state_set_sink(hunmin_state *s, const hunmin_state_sink *sink) {
    if (!s) return;
    if (sink) s->sink = *sink; else memset(&s->sink, 0, sizeof s->sink);
}

void hunmin_state_set_candidate_options(hunmin_state *s, int enabled, int max, int margin, int suggestion_record) {
    if (!s) return;
    if (max < 1) max = 1;
    if (max > 8) max = 8;
    if (margin < 0) margin = 0;
    s->cand_enabled = enabled ? 1 : 0; s->cand_max = max;
    s->cand_min_margin = margin; s->cand_suggestion_record = suggestion_record ? 1 : 0;
    s->cand_full.enabled = s->cand_enabled;
    s->cand_full.shown_max = s->cand_max;
    s->cand_full.has_list_max = 0;
    s->cand_full.list_max = 0;
    s->cand_full.min_margin_milli = s->cand_min_margin;
    s->cand_full.suggestion_record = s->cand_suggestion_record;
    hunmin_candidate_frontend_configure_options(s->cand, &s->cand_full);
}

void hunmin_state_set_candidate_full_options(hunmin_state *s,
                                             const hunmin_candidate_options *opts) {
    if (!s || !opts) return;
    hunmin_candidate_options merged = s->cand_full;
    if (opts->enabled >= 0) merged.enabled = opts->enabled ? 1 : 0;
    if (opts->shown_max >= 0) merged.shown_max = opts->shown_max;
    merged.has_list_max = opts->has_list_max ? 1 : 0;
    merged.list_max = opts->has_list_max ? opts->list_max : 0;
    if (opts->show_exact >= 0) merged.show_exact = opts->show_exact ? 1 : 0;
    if (opts->min_margin_milli >= 0) merged.min_margin_milli = opts->min_margin_milli;
    if (opts->guard_dist0 >= 0) merged.guard_dist0 = opts->guard_dist0 ? 1 : 0;
    if (opts->guard_suppress_valid >= 0)
        merged.guard_suppress_valid = opts->guard_suppress_valid ? 1 : 0;
    if (opts->edit_radius >= 0) merged.edit_radius = opts->edit_radius ? 1 : 0;
    if (opts->surface >= 0) merged.surface = opts->surface;
    merged.suggestion_record = opts->suggestion_record ? 1 : 0;
    const char *sk = opts->select_keys ? opts->select_keys : s->cand_select_keys;
    snprintf(s->cand_select_keys, sizeof s->cand_select_keys, "%s",
             hunmin_candidate_select_keys_valid(sk) ? sk
                                                    : HUNMIN_CANDIDATE_SELECT_KEYS_DEFAULT);
    merged.select_keys = s->cand_select_keys;
    s->cand_full = merged;
    s->cand_enabled = merged.enabled < 0 ? 1 : (merged.enabled ? 1 : 0);
    s->cand_max = merged.shown_max < 0 ? 2 : hunmin_config_clamp_shown_max(merged.shown_max);
    s->cand_min_margin = merged.min_margin_milli < 0 ? 0 : merged.min_margin_milli;
    s->cand_suggestion_record = merged.suggestion_record;
    if (s->cand) hunmin_candidate_frontend_configure_options(s->cand, &s->cand_full);
}

bool hunmin_state_get_candidate_option(const hunmin_state *s, const char *name,
                                       int *out) {
    if (!s || !s->layer || !name || !out) return false;
    return hunmin_buffered_preedit_get_option(s->layer, name, out) != 0;
}

hunmin_ctx *hunmin_state_ctx(const hunmin_state *s) { return s ? s->ctx : NULL; }

int hunmin_state_autoswitch_data_status(const hunmin_state *s) {
    return (s && s->ctx) ? hunmin_ctx_autoswitch_data_status(s->ctx)
                         : HUNMIN_AUTOSWITCH_DATA_ERROR;
}

int hunmin_state_candidate_data_status(const hunmin_state *s, const char *surface,
                                       const char *layout) {
    return (s && s->ctx) ? hunmin_ctx_candidate_data_status(s->ctx, surface, layout)
                         : HUNMIN_CANDIDATE_DATA_ERROR;
}

int hunmin_state_set_candidate_select_keys(hunmin_state *s, const char *keys) {
    if (!s || !s->cand) return 0;
    int valid = hunmin_candidate_frontend_set_select_keys(s->cand, keys);
    snprintf(s->cand_select_keys, sizeof s->cand_select_keys, "%s",
             hunmin_candidate_frontend_select_keys(s->cand));
    s->cand_full.select_keys = s->cand_select_keys;
    return valid;
}

const char *hunmin_state_candidate_select_keys(const hunmin_state *s) {
    return s && s->cand ? hunmin_candidate_frontend_select_keys(s->cand)
                        : HUNMIN_CANDIDATE_SELECT_KEYS_DEFAULT;
}

bool hunmin_state_prepare_candidates(hunmin_state *s) {
    if (!s || !s->ctx || !s->cand_enabled) return false;
    hunmin_candidate_options opts = s->cand_full;
    opts.select_keys = s->cand_select_keys;
    int ok = hunmin_candidate_warm_probe_options(s->ctx, s->hangul_id, s->latin_id, &opts);
    if (s->layer && hunmin_candidate_frontend_prepare(s->cand)) ok = 1;
    return ok != 0;
}

bool hunmin_state_set_layouts(hunmin_state *s, const char *hangul_id, const char *latin_id) {
    if (!s || !hangul_id || !*hangul_id) return false;
    char *h = dup_or_empty(hangul_id);
    char *l = dup_or_empty(latin_id ? latin_id : (s->latin_id ? s->latin_id : ""));
    if (!h || !l) { free(h); free(l); return false; }
    /* Same layout pair: no rebuild, so a live word is not flushed by an
     * unrelated settings apply (design §3.4/§5.3). */
    if (s->hangul_id && s->latin_id && strcmp(s->hangul_id, h) == 0 &&
        strcmp(s->latin_id, l) == 0) {
        free(h); free(l);
        if (!s->layer) { bool ok = ensure_layer(s); emit_preedit(s); return ok; }
        return true;
    }
    if (s->layer) {
        finish_conversion(s);
        hunmin_candidate_frontend_layer_rebuild(s->cand);
        emit_commit(s, hunmin_buffered_preedit_commit_word(s->layer));
        layer_free(s);
    } else {
        hunmin_candidate_frontend_clear_view(s->cand);
    }
    free(s->hangul_id); free(s->latin_id);
    s->hangul_id = h; s->latin_id = l;
    bool ok = ensure_layer(s);
    emit_preedit(s);
    return ok;
}

bool hunmin_state_set_commit_policy(hunmin_state *s, int policy) {
    if (!s) return false;
    if (policy != HUNMIN_COMMIT_PER_SYLLABLE) policy = HUNMIN_COMMIT_AT_BOUNDARY;
    if (s->policy == policy) return true;
    s->policy = policy;
    if (!s->layer) return true;
    finish_conversion(s);
    hunmin_candidate_frontend_layer_rebuild(s->cand);
    emit_commit(s, hunmin_buffered_preedit_commit_word(s->layer));
    layer_free(s);
    bool ok = ensure_layer(s);
    emit_preedit(s);
    return ok;
}

int hunmin_state_commit_policy(const hunmin_state *s) { return s ? s->policy : 0; }

int hunmin_state_set_language(hunmin_state *s, int language) {
    if (!s) return language == HUNMIN_LANGUAGE_LATIN ? HUNMIN_LANGUAGE_LATIN : HUNMIN_LANGUAGE_HANGUL;
    if (!ensure_layer(s)) return hunmin_state_language(s);
    if (hunmin_conversion_active(s->conv)) {
        finish_conversion(s);
        hunmin_candidate_frontend_suspend(s->cand, 0);
        hunmin_candidate_frontend_clear_view(s->cand);
    }
    if (hunmin_buffered_preedit_language(s->layer) == language) return language;
    hunmin_candidate_frontend_language_switched(s->cand);
    hunmin_key_result out = {0};
    if (!hunmin_buffered_preedit_toggle_language(s->layer, &out)) return hunmin_state_language(s);
    emit_commit(s, out.commit); emit_preedit(s);
    return hunmin_buffered_preedit_language(s->layer);
}

int hunmin_state_set_autoswitch(hunmin_state *s, int want) {
    if (!s) return want ? 1 : 0;
    s->autoswitch_want = want ? 1 : 0;
    if (!ensure_layer(s)) return 0;
    hunmin_buffered_preedit_set_option(s->layer, "autoswitch", s->autoswitch_want);
    s->autoswitch_held = s->autoswitch_want;
    if (!hunmin_buffered_preedit_get_option(s->layer, "autoswitch", &s->autoswitch_held)) s->autoswitch_held = 0;
    return s->autoswitch_held;
}

bool hunmin_state_get_autoswitch(const hunmin_state *s, int *out) {
    return s && s->layer && hunmin_buffered_preedit_get_option(s->layer, "autoswitch", out);
}

bool hunmin_state_autoswitch_data_present(const hunmin_state *s) {
    return s && s->ctx && hunmin_ctx_autoswitch_data_present(s->ctx);
}

int hunmin_state_set_special_mods(hunmin_state *s, unsigned auto_mods, unsigned voice_mods) {
    if (!s) return 0;
    s->special_auto = auto_mods;
    s->special_voice = voice_mods;
    hunmin_special_bind_overrides(s->layer, s->special_auto, s->special_auto_default,
                                  s->special_voice, s->special_voice_default);
    return 1;
}

void hunmin_state_set_caps(hunmin_state *s, int on) {
    if (!s) return;
    s->caps = on ? 1 : 0;
    if (s->layer) hunmin_buffered_preedit_set_option(s->layer, "caps", s->caps);
}

static void apply_judgement(hunmin_state *s, char **switched_out) {
    *switched_out = NULL;
    if (!s->layer) return;
    int judged = hunmin_buffered_preedit_take_judgement(s->layer);
    if (judged < 0) return;
    HUNMIN_TRACE_JUDGED(judged);
    s->judged_pending = 1; s->judged_language = judged;
    if (judged == hunmin_buffered_preedit_language(s->layer)) return;
    hunmin_key_result out = {0};
    if (!hunmin_buffered_preedit_toggle_language(s->layer, &out)) return;
    *switched_out = dup_or_empty(out.commit);
}

int hunmin_state_key(hunmin_state *s, const hunmin_key_event *ev) {
    if (!s || !ev || !ensure_layer(s)) return 0;
    if (ev->language_key) {
        const int peek = hunmin_buffered_preedit_special_peek(s->layer, ev);
        if (peek != 0) {
            if (peek < 0 || hunmin_buffered_preedit_special(s->layer, ev) <= 0) return 0;
            if (hunmin_conversion_active(s->conv)) {
                finish_conversion(s);
                hunmin_candidate_frontend_suspend(s->cand, 0);
                hunmin_candidate_frontend_clear_view(s->cand);
            }
            hunmin_candidate_frontend_hide_view(s->cand);
            emit_commit(s, hunmin_buffered_preedit_commit_word(s->layer));
            emit_preedit(s);
            return 1;
        }
    }
    hunmin_key_event reclassified = *ev;
    const hunmin_key_event *use = ev;
    hunmin_key_action action = hunmin_buffered_preedit_classify(s->layer, use);
    if (action == HUNMIN_KEY_CANDIDATE_SELECT) {
        if (hunmin_candidate_frontend_handle_select_key_event(s->cand, use)) { emit_preedit(s); return 1; }
        reclassified.candidates_open = hunmin_state_candidates_open(s);
        use = &reclassified;
        action = hunmin_buffered_preedit_classify(s->layer, use);
    }
    if (action == HUNMIN_KEY_LANGUAGE_TOGGLE || action == HUNMIN_KEY_LANGUAGE_CHORD) {
        if (hunmin_conversion_active(s->conv)) {
            finish_conversion(s);
            hunmin_candidate_frontend_suspend(s->cand, 0);
        }
        hunmin_candidate_frontend_language_switched(s->cand);
        hunmin_key_result out = {0};
        int toggled = hunmin_buffered_preedit_toggle_language(s->layer, &out);
        emit_commit(s, out.commit); emit_preedit(s);
        return toggled;
    }
    if (action == HUNMIN_KEY_CANDIDATE) {
        const int handled = hunmin_candidate_frontend_handle_candidate_key(s->cand, use);
        if (handled != 2) return handled;
        reclassified.candidates_open = hunmin_state_candidates_open(s);
        use = &reclassified;
        action = hunmin_buffered_preedit_classify(s->layer, use);
    }
    if (action == HUNMIN_KEY_BOUNDARY_PASS) {
        if (hunmin_conversion_active(s->conv)) {
            finish_conversion(s);
            hunmin_candidate_frontend_suspend(s->cand, 0);
            hunmin_candidate_frontend_clear_view(s->cand);
        }
        char *observed = dup_or_empty(hunmin_buffered_preedit_candidate_typed_word(s->layer));
        hunmin_candidate_frontend_boundary(s->cand, observed);
        free(observed);
        emit_commit(s, hunmin_buffered_preedit_commit_word(s->layer)); emit_preedit(s);
        return 0;
    }
    if (hunmin_conversion_active(s->conv)) {
        finish_conversion(s);
        hunmin_candidate_frontend_suspend(s->cand, 0);
        hunmin_candidate_frontend_clear_view(s->cand);
    }
    hunmin_candidate_frontend_hide_view(s->cand);
    int lang_before = hunmin_buffered_preedit_language(s->layer);
    hunmin_buffered_preedit_set_option(s->layer, "caps", s->caps);
    hunmin_key_result out = {0};
    int used = hunmin_buffered_preedit_process_key(s->layer, use->base, use->shift, &out) != 0;
    if (used && use->id == HUNMIN_KEY_TEXT && use->base)
        hunmin_candidate_frontend_live_key(s->cand, use->base);
    char *delivered = dup_or_empty(out.commit), *switched = NULL;
    apply_judgement(s, &switched);
    if (delivered && *delivered) emit_commit(s, delivered);
    if (switched && *switched) emit_commit(s, switched);
    const char *tw = hunmin_buffered_preedit_candidate_typed_word(s->layer);
    int word_ended = (!tw || !*tw);
    const char *observed = word_ended ? (delivered && *delivered ? delivered : "") : tw;
    int lang_after = hunmin_buffered_preedit_language(s->layer);
    const int refresh_reason = (used && use->base == 0x08)
        ? HUNMIN_CANDIDATE_REFRESH_RESTORED : HUNMIN_CANDIDATE_REFRESH_NORMAL;
    hunmin_candidate_frontend_after_feed_reason(s->cand, observed, word_ended,
                                                lang_after != lang_before, refresh_reason);
    free(delivered); free(switched);
    emit_preedit(s);
    return used;
}

int hunmin_state_toggle_candidates(hunmin_state *s) {
    return s ? hunmin_candidate_frontend_toggle_hanja(s->cand) : 0;
}

void hunmin_state_flush(hunmin_state *s) {
    if (!s || !s->layer) return;
    if (hunmin_conversion_active(s->conv)) finish_conversion(s);
    char *raw = dup_or_empty(hunmin_buffered_preedit_commit_word(s->layer));
    hunmin_candidate_frontend_focus_clear(s->cand, raw);
    emit_commit(s, raw); free(raw);
    emit_preedit(s);
}

void hunmin_state_reset(hunmin_state *s) {
    if (!s) return;
    if (s->legacy_suggest) {
        hunmin_suggest_state_free(s->legacy_suggest);
        s->legacy_suggest = NULL;
    }
    /* Explicit reset cancels an active Hanja conversion and its FE22 reverse
     * state without writing or committing it (design §5.3/§4.2). */
    if (s->conv) hunmin_conversion_cancel(s->conv);
    s->cand_reverse = 0;
    hunmin_candidate_frontend_reset_local(s->cand);
    if (s->layer) hunmin_buffered_preedit_reset(s->layer);
    emit_preedit(s);
}

void hunmin_state_focus_out(hunmin_state *s) {
    if (!s) return;
    if (s->legacy_suggest) {
        hunmin_suggest_state_free(s->legacy_suggest);
        s->legacy_suggest = NULL;
    }
    s->legacy_suggest = hunmin_suggest_state_save(s->ctx);
    /* Clear only what the host was shown; the layer, snapshots, conversion
     * session, candidate view/pending round and context ring stay intact. */
    if (s->sink.preedit) s->sink.preedit(s->sink.user, "", 0);
    if (s->sink.candidates) s->sink.candidates(s->sink.user, 0);
}

void hunmin_state_focus_in(hunmin_state *s) {
    if (!s) return;
    if (s->legacy_suggest) {
        hunmin_suggest_state_restore(s->ctx, s->legacy_suggest);
        hunmin_suggest_state_free(s->legacy_suggest);
        s->legacy_suggest = NULL;
    } else if (s->ctx) {
        hunmin_suggest_cancel(s->ctx);
    }
    emit_preedit(s);
    if (s->sink.candidates)
        s->sink.candidates(s->sink.user, hunmin_state_candidates_open(s));
}

int hunmin_state_candidates_open(const hunmin_state *s) {
    return s && hunmin_candidate_frontend_candidates_open(s->cand);
}
int hunmin_state_candidate_commit(hunmin_state *s, int i) {
    return s ? hunmin_candidate_frontend_select_row(s->cand, i) : 0;
}
int hunmin_state_candidate_count(const hunmin_state *s) {
    return s ? hunmin_candidate_view_count(hunmin_candidate_frontend_view(s->cand)) : 0;
}
const char *hunmin_state_candidate_text(const hunmin_state *s, int i) {
    return hunmin_candidate_view_text(s ? hunmin_candidate_frontend_view(s->cand) : NULL, i);
}
const char *hunmin_state_candidate_detail(const hunmin_state *s, int i) {
    return hunmin_candidate_view_detail(s ? hunmin_candidate_frontend_view(s->cand) : NULL, i);
}
int hunmin_state_candidate_cursor(const hunmin_state *s) {
    return s ? hunmin_candidate_view_cursor(hunmin_candidate_frontend_view(s->cand)) : 0;
}
int hunmin_state_language(const hunmin_state *s) {
    return s && s->layer ? hunmin_buffered_preedit_language(s->layer) : HUNMIN_LANGUAGE_HANGUL;
}
bool hunmin_state_take_judged_boundary(hunmin_state *s, int *language_out) {
    if (!s || !s->judged_pending) return false;
    s->judged_pending = 0;
    if (language_out) *language_out = s->judged_language;
    return true;
}
const char *hunmin_state_layout_id(const hunmin_state *s) {
    return s && s->layer ? hunmin_buffered_preedit_layout_id(s->layer) : "";
}
const char *hunmin_state_latin_layout_id(const hunmin_state *s) {
    return (s && s->latin_id) ? s->latin_id : "";
}
const char *hunmin_state_hangul_layout_id(const hunmin_state *s) {
    return s ? (s->hangul_id ? s->hangul_id : "") : "";
}
const char *hunmin_state_preedit(const hunmin_state *s) {
    return (s && s->preedit_conv) ? s->preedit_conv : "";
}
