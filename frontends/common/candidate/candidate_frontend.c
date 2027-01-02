/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * candidate_frontend.c - shared frontend glue for FE24/FE25 on fcitx5 and IBus
 * (docs/DESIGN-LINUX-CANDIDATE.md revision 3, issue #462).
 */
#include "candidate_frontend.h"
#include "candidate_confidence.h"
#include "candidate_select_keys.h"
#include "../config/hunmin_config.h"

#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if defined(_MSC_VER) && !defined(__clang__)
#include <intrin.h>
#endif

#ifdef HUNMIN_SUGGESTION_RECORD
#include "suggestion.h"
#include "suggestion_hook.h"
#include "suggestion_model.h"
#include "../session/hunmin_session.h"
#if defined(HUNMIN_SUGGESTION_ENGINE_SINK)
#include "hunmin_suggestion_ingest.h"
#endif
#endif

#define CANDIDATE_FE24_MAX 8

#ifndef HUNMIN_SUGGESTION_RECORD
#define HUNMIN_SUGGESTION_OUTCOME_MODE_SWITCHED 6
#define HUNMIN_SUGGESTION_OUTCOME_UNKNOWN 7
#endif

typedef struct candidate_round {
    int open;
    uint64_t sid;
    uint64_t seq[CANDIDATE_FE24_MAX];
    int nseq;
    uint64_t suggestion_us;
    uint64_t wall_ms;
} candidate_round;

struct hunmin_candidate_frontend {
    char frontend_id[16];
    hunmin_candidate_host host;
    hunmin_candidate_view view;
    hunmin_buffered_preedit *layer;
    char *hangul_layout;
    char *latin_layout;
    int enabled;
    int max_rows;
    int min_margin_milli;
    hunmin_candidate_options options;
    char select_keys[HUNMIN_CANDIDATE_SELECT_KEYS_CAP];
    int suspended;
    int pending_language; /* choose-origin local judgement, -1 when none */
    int user_dict_loaded;
    uint64_t record_owner; /* FE25 round owner (editor/context instance) */
    candidate_round round;
    uint64_t job_seq;
    uint64_t pending_job_seq;
    hunmin_mixed_request *pending_req;
    uint64_t pending_suggestion_us;
    uint64_t pending_wall_ms;
    uint64_t view_generation;
    int mixed_hooks_set;
    hunmin_candidate_mixed_hooks mixed_hooks;
#if defined(HUNMIN_SUGGESTION_RECORD) && defined(HUNMIN_SUGGESTION_ENGINE_SINK)
    char engine_model[49];
    hunmin_buffered_preedit *attached_layer;
    int engine_synced;
    int layouts_prepared;
#endif
    struct hunmin_candidate_frontend *next;
};

static hunmin_candidate_frontend *g_frontends;
/* Registry lock protects worklist publication and the worker->owner bridge
 * lookup against teardown; hooks themselves execute under this lock only for
 * the short post_owner enqueue, so free waits for an in-flight bridge call
 * before unlinking. */
static volatile int g_frontends_lock;
static void frontends_lock_acquire(void) {
#if defined(_MSC_VER) && !defined(__clang__)
    while (_InterlockedCompareExchange((volatile long *)&g_frontends_lock, 1, 0) != 0) {}
#else
    while (__atomic_exchange_n(&g_frontends_lock, 1, __ATOMIC_ACQUIRE) != 0) {}
#endif
}
static void frontends_lock_release(void) {
#if defined(_MSC_VER) && !defined(__clang__)
    _InterlockedExchange((volatile long *)&g_frontends_lock, 0);
#else
    __atomic_store_n(&g_frontends_lock, 0, __ATOMIC_RELEASE);
#endif
}

static int finite_double(double x) {
    return x == x && x <= 1e308 && x >= -1e308;
}

static void notify_window(hunmin_candidate_frontend *cf, int open);

/* Invalidate the deferred mixed job sequence, cancel/drop the outstanding
 * owner request + its hook/scheduler reference, and bump job_seq so any later
 * completion callback is ignored. Owner-thread only. */
static void frontend_mixed_invalidate(hunmin_candidate_frontend *cf) {
    if (!cf) return;
    uint64_t oldjob = cf->pending_job_seq;
    hunmin_mixed_request *req = cf->pending_req;
    cf->pending_req = NULL;
    cf->pending_job_seq = 0;
    cf->job_seq++;
    if (cf->mixed_hooks_set && cf->mixed_hooks.cancel && oldjob)
        cf->mixed_hooks.cancel(cf->mixed_hooks.user, oldjob);
    if (req) {
        hunmin_buffered_preedit_candidate_mixed_request_cancel(req);
        hunmin_buffered_preedit_candidate_mixed_request_release(req);
    }
    if (cf->layer)
        hunmin_buffered_preedit_candidate_mixed_discard(cf->layer);
}

#if defined(HUNMIN_SUGGESTION_RECORD) && defined(HUNMIN_SUGGESTION_ENGINE_SINK)
static void detach_attached_layer(hunmin_candidate_frontend *cf,
                                  hunmin_suggestion_ingest_state *handle) {
    if (!cf) return;
    if (handle && cf->attached_layer)
        hunmin_suggestion_ingest_detach_layer(handle, cf->attached_layer);
    cf->attached_layer = NULL;
}

static void prepare_suggestion_layouts(hunmin_candidate_frontend *cf,
                                       hunmin_suggestion_ingest_state *handle) {
    if (!cf || !handle || cf->layouts_prepared) return;
    int ok = 1;
    const char *active = cf->layer ? hunmin_buffered_preedit_layout_id(cf->layer)
                                   : NULL;
    if (active && *active)
        ok &= (hunmin_suggestion_ingest_prepare_layout(handle, active) == 0);
    if (cf->hangul_layout && *cf->hangul_layout &&
        (!active || strcmp(active, cf->hangul_layout) != 0))
        ok &= (hunmin_suggestion_ingest_prepare_layout(handle, cf->hangul_layout) == 0);
    if (cf->latin_layout && *cf->latin_layout &&
        (!active || strcmp(active, cf->latin_layout) != 0) &&
        (!cf->hangul_layout || strcmp(cf->latin_layout, cf->hangul_layout) != 0))
        ok &= (hunmin_suggestion_ingest_prepare_layout(handle, cf->latin_layout) == 0);
    cf->layouts_prepared = ok;
}

/* Bind/sync the shared FE25 engine sink off the key path, prepare the active
 * layouts and attach this context's layer once a handle exists. While OFF the
 * hook records only the desired base model (no files/handle/provider); while
 * keyless sync returns 0 and attach registers a pending detach hook. */
static void sync_suggestion_engine(hunmin_candidate_frontend *cf) {
    if (!cf || !cf->layer) return;
    char base[49];
    if (!hunmin_suggestion_base_model_version(
            hunmin_buffered_preedit_candidate_model_version(cf->layer), base))
        return;
    hunmin_suggestion_ingest_state *h = hunmin_suggestion_frontend_ingest_handle();
    if (!cf->engine_model[0] || strcmp(cf->engine_model, base) != 0) {
        detach_attached_layer(cf, h);
        cf->engine_synced = 0;
        cf->layouts_prepared = 0;
        snprintf(cf->engine_model, sizeof cf->engine_model, "%s", base);
        (void)hunmin_suggestion_frontend_bind_engine_sink(base);
    } else if (!h) {
        /* The hook dropped the context on disable/reset/shutdown; re-apply the
         * recorded desired binding so sync/attach can rebuild it. */
        cf->engine_synced = 0;
        cf->layouts_prepared = 0;
        detach_attached_layer(cf, h);
        (void)hunmin_suggestion_frontend_bind_engine_sink(base);
    }
    if (!cf->engine_synced) {
        if (hunmin_suggestion_frontend_sync_engine_sink() == 1)
            cf->engine_synced = 1;
    }
    h = hunmin_suggestion_frontend_ingest_handle();
    if (!h) {
        cf->attached_layer = NULL;
        return;
    }
    prepare_suggestion_layouts(cf, h);
    if (cf->attached_layer != cf->layer) {
        if (cf->attached_layer)
            hunmin_suggestion_ingest_detach_layer(h, cf->attached_layer);
        (void)hunmin_suggestion_ingest_attach_layer(h, cf->layer);
        cf->attached_layer = cf->layer;
    }
}

static void trigger_ingest(hunmin_candidate_frontend *cf) {
    (void)cf;
    (void)hunmin_suggestion_frontend_ingest();
}
#else
static void sync_suggestion_engine(hunmin_candidate_frontend *cf) { (void)cf; }
static void trigger_ingest(hunmin_candidate_frontend *cf) { (void)cf; }
#endif

#ifdef HUNMIN_SUGGESTION_RECORD
static uint64_t g_round_sid;
static uint64_t g_round_owner;
static uint32_t g_reset_nonce;
static int g_reset_nonce_init;

static uint64_t next_sid(void) {
    g_round_sid++;
    if (g_round_sid == 0) g_round_sid = 1;
    return g_round_sid;
}

static uint64_t next_owner(void) {
    g_round_owner++;
    if (g_round_owner == 0) g_round_owner = 1;
    return g_round_owner;
}

static uint64_t now_us(void) { return hunmin_session_now_us(NULL); }

static int schema_allowed(const char *s, size_t max_len) {
    if (!s || !*s) return 0;
    size_t n = strlen(s);
    if (n > max_len) return 0;
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
              (c >= '0' && c <= '9') || c == '.' || c == '_' || c == ':' ||
              c == '/' || c == '%' || c == '+' || c == '-'))
            return 0;
    }
    return 1;
}

/* Locale-independent round half away from zero, saturated. */
static int32_t round_i32_sat(double x) {
    if (x >= 2147483646.5) return 2147483647;
    if (x <= -2147483647.5) return (-2147483647 - 1);
    double r = x >= 0 ? x + 0.5 : x - 0.5;
    return (int32_t)r;
}

static uint32_t round_u32_sat(double x) {
    if (x <= 0.0) return 0;
    if (x >= 4294967294.5) return 4294967295u;
    return (uint32_t)(x + 0.5);
}

static const char *map_cause(const char *cause, int surface) {
    if (!cause || !*cause) return "unknown";
    if (strcmp(cause, "none") == 0) return "none";
    if (strcmp(cause, "substitution") == 0)
        return surface ? "onscreen-neighbour" : "physical-neighbour";
    if (strcmp(cause, "transposition") == 0) return "transposition-rollover";
    if (strcmp(cause, "rare_key_recall") == 0) return "rare-key-recall";
    if (strcmp(cause, "omission") == 0) return "omission";
    if (strcmp(cause, "doubling") == 0) return "doubling";
    if (strcmp(cause, "insertion") == 0) return "insertion";
    return "unknown";
}

static int shown_confidence_pct(const hunmin_buffered_preedit *l, int ei,
                                uint8_t *out) {
    double c = hunmin_buffered_preedit_candidate_confidence(l, ei);
    if (!finite_double(c) || c < 0.0 || c > 100.0) return 0;
    int p = (int)floor(c + 0.5);
    if (p < 0) p = 0;
    if (p > 100) p = 100;
    *out = (uint8_t)p;
    return 1;
}

static int build_suggestion_inputs(hunmin_candidate_frontend *cf, int n,
                              hunmin_suggestion_input_v2 in2[CANDIDATE_FE24_MAX],
                              const char *mv,
                              uint64_t sid, uint64_t wall_ms, uint64_t suggestion_us,
                              uint64_t lat_us) {
    hunmin_buffered_preedit *l = cf->layer;
    if (!l || n < 1 || n > CANDIDATE_FE24_MAX) return 0;
    int mode_lang = hunmin_buffered_preedit_language(l);
    const char *mode = mode_lang == HUNMIN_LANGUAGE_LATIN ? "latin" : "hangul";
    const char *lay = (cf->hangul_layout && *cf->hangul_layout)
                          ? cf->hangul_layout
                          : (mode_lang == HUNMIN_LANGUAGE_HANGUL
                                 ? hunmin_buffered_preedit_layout_id(l) : NULL);
    if (!schema_allowed(mv, 48) || !schema_allowed(lay, 31)) return 0;
    const char *llay = cf->latin_layout;
    if (llay && (!*llay || !schema_allowed(llay, 31))) llay = NULL;
    if (mode_lang == HUNMIN_LANGUAGE_LATIN) {
        if (!llay || strcmp(llay, lay) == 0) return 0;
    }
    const char *typed = hunmin_buffered_preedit_candidate_typed_word(l);
    if (!typed) typed = "";
    const char *fe = cf->frontend_id[0] ? cf->frontend_id : "fcitx5";
    const unsigned list_guard = hunmin_buffered_preedit_candidate_list_guard(l);
    const int surface = 0; /* physical on Linux */
    for (int r = 0; r < n; r++) {
        const int i = hunmin_buffered_preedit_candidate_shown_index(l, r);
        if (i < 0) return 0;
        const char *text = hunmin_buffered_preedit_candidate_text(l, i);
        const char *kind = hunmin_buffered_preedit_candidate_kind(l, i);
        const char *engine_cause = hunmin_buffered_preedit_candidate_cause(l, i);
        const char *cl = hunmin_buffered_preedit_candidate_language(l, i);
        const char *ck = hunmin_buffered_preedit_candidate_source_kind(l, i);
        const int co = hunmin_buffered_preedit_candidate_opposite(l, i);
        if (!text || !*text || !kind || !cl || !*cl || !ck || !*ck || co < 0)
            return 0;
        if (!schema_allowed(cl, 15) || !schema_allowed(ck, 23)) return 0;
        if ((co != 0) != (strcmp(cl, mode) != 0)) return 0;
        uint8_t cf_pct = 0;
        if (!shown_confidence_pct(l, i, &cf_pct)) return 0;
        const char *ok = NULL;
        if (strcmp(kind, "completion") == 0)
            ok = "completion";
        else if (strcmp(kind, "correction") == 0)
            ok = "typo";
        else
            return 0;
        const char *cause = map_cause(engine_cause, surface);
        if (strcmp(ok, "completion") == 0 && strcmp(cause, "none") != 0) return 0;
        if (strcmp(ok, "typo") == 0 && strcmp(cause, "none") == 0) return 0;

        hunmin_suggestion_input_v2 *x2 = &in2[r];
        memset(x2, 0, sizeof *x2);
        hunmin_suggestion_input *x = &x2->v1;
        x->sid = sid;
        x->wt = wall_ms;
        x->t = suggestion_us / 1000ull;
        x->lat = lat_us;
        x->mv = mv;
        x->sf = "physical";
        x->fe = fe;
        x->lay = lay;
        x->llay = llay;
        x->mode = mode;
        x->ok = ok;
        x->cause = cause;
        if (strcmp(ok, "completion") == 0) {
            x->eu = "none";
            x->ei = 255;
            x->ep = "none";
            x->ew = 0;
            x->ed = 0;
        } else {
            int ew = hunmin_buffered_preedit_candidate_typed_key_count(l);
            if (ew <= 0 || ew > 255) return 0;
            if (strcmp(cause, "unknown") == 0) {
                x->eu = "none";
                x->ei = 255;
                x->ep = "none";
                x->ew = 0;
                x->ed = 255;
            } else {
                int fe_pos = hunmin_buffered_preedit_candidate_first_error(l, i);
                if (fe_pos < 0 || fe_pos > ew || fe_pos > 254) return 0;
                const int end_ok = strcmp(cause, "omission") == 0 ||
                                   strcmp(cause, "doubling") == 0;
                if (fe_pos == ew && (!end_ok || ew > 254)) return 0;
                x->eu = "key";
                x->ei = (uint16_t)fe_pos;
                x->ew = (uint16_t)ew;
                if (fe_pos == 0)
                    x->ep = "start";
                else if (ew > 0 && fe_pos >= ew - 1)
                    x->ep = "late";
                else
                    x->ep = "middle";
                x->ed = 1;
            }
        }
        x->gm = (uint16_t)suggestion_map_guard_bits(
            hunmin_buffered_preedit_candidate_guard(l, i), list_guard);
        double fq = hunmin_buffered_preedit_candidate_feature(l, i, "frequency");
        double cx = hunmin_buffered_preedit_candidate_feature(l, i, "context");
        double ec = hunmin_buffered_preedit_candidate_feature(l, i, "edit_cost");
        double sc = hunmin_buffered_preedit_candidate_score(l, i);
        if (!finite_double(fq) || !finite_double(cx) || !finite_double(ec) ||
            !finite_double(sc))
            return 0;
        const bool korean_source = strcmp(ck, "lexicon") == 0 ||
                                   strcmp(ck, "ending") == 0;
        x->fm = 0x0001u | 0x0008u;
        x->fq = round_i32_sat(fq * 1e6);
        x->ec = round_u32_sat(ec * 1000.0);
        if (korean_source) {
            x->fm |= 0x0004u;
            x->cx = round_i32_sat(cx * 1e6);
        } else {
            x->cx = 0; /* context unavailable: bit clear, canonical zero */
        }
        x->sc = round_i32_sat(sc * 1e6);
        x->mr = 0xFFFFFFFFu;
        x->kf = 0;
        x->kr = 0xFFFFFFFFu;
        x->rk = (uint8_t)r;
        x->on = (uint8_t)n;
        x->shown = 1;
        x->suggested_word = text;
        x->typed_word = typed;
        x2->cl = cl;
        x2->co = (uint8_t)co;
        x2->ck = ck;
        x2->cf = cf_pct;
        x2->cv = HUNMIN_CANDIDATE_CONFIDENCE_FORMULA;
        x2->mc = "none";
    }
    return 1;
}

#ifdef HUNMIN_SUGGESTION_RECORD
static int build_staged_suggestion_inputs(
    hunmin_candidate_frontend *cf, const hunmin_mixed_stage *staged, int n,
    hunmin_suggestion_input_v2 in2[CANDIDATE_FE24_MAX], const char *mv,
    uint64_t sid, uint64_t wall_ms, uint64_t suggestion_us, uint64_t lat_us) {
    hunmin_buffered_preedit *l = cf->layer;
    if (!l || !staged || n < 1 || n > CANDIDATE_FE24_MAX) return 0;
    int mode_lang = hunmin_buffered_preedit_language(l);
    const char *mode = mode_lang == HUNMIN_LANGUAGE_LATIN ? "latin" : "hangul";
    const char *lay = (cf->hangul_layout && *cf->hangul_layout)
                          ? cf->hangul_layout
                          : (mode_lang == HUNMIN_LANGUAGE_HANGUL
                                 ? hunmin_buffered_preedit_layout_id(l) : NULL);
    if (!schema_allowed(mv, 48) || !schema_allowed(lay, 31)) return 0;
    const char *llay = cf->latin_layout;
    if (llay && (!*llay || !schema_allowed(llay, 31))) llay = NULL;
    if (mode_lang == HUNMIN_LANGUAGE_LATIN) {
        if (!llay || strcmp(llay, lay) == 0) return 0;
    }
    const char *typed = hunmin_buffered_preedit_candidate_typed_word(l);
    if (!typed) typed = "";
    const char *fe = cf->frontend_id[0] ? cf->frontend_id : "fcitx5";
    const unsigned list_guard =
        hunmin_buffered_preedit_candidate_mixed_stage_list_guard(staged);
    for (int r = 0; r < n; r++) {
        const int i = hunmin_buffered_preedit_candidate_mixed_stage_shown_index(
            staged, r);
        if (i < 0) return 0;
        const char *text =
            hunmin_buffered_preedit_candidate_mixed_stage_text(staged, i);
        const char *kind =
            hunmin_buffered_preedit_candidate_mixed_stage_kind(staged, i);
        const char *engine_cause =
            hunmin_buffered_preedit_candidate_mixed_stage_cause(staged, i);
        const char *cl =
            hunmin_buffered_preedit_candidate_mixed_stage_language(staged, i);
        const char *ck =
            hunmin_buffered_preedit_candidate_mixed_stage_source_kind(staged, i);
        const int co =
            hunmin_buffered_preedit_candidate_mixed_stage_opposite(staged, i);
        if (!text || !*text || !kind || !cl || !*cl || !ck || !*ck || co < 0)
            return 0;
        if (!schema_allowed(cl, 15) || !schema_allowed(ck, 23)) return 0;
        if ((co != 0) != (strcmp(cl, mode) != 0)) return 0;
        double conf = hunmin_buffered_preedit_candidate_mixed_stage_confidence(
            staged, i);
        uint8_t cf_pct = 0;
        if (!finite_double(conf) || conf < 0.0 || conf > 100.0) return 0;
        int pct = (int)floor(conf + 0.5);
        if (pct < 0) pct = 0;
        if (pct > 100) pct = 100;
        cf_pct = (uint8_t)pct;
        const char *ok = NULL;
        if (strcmp(kind, "completion") == 0) ok = "completion";
        else if (strcmp(kind, "correction") == 0) ok = "typo";
        else return 0;
        const char *cause = map_cause(engine_cause, 0);
        if (strcmp(ok, "completion") == 0 && strcmp(cause, "none") != 0)
            return 0;
        if (strcmp(ok, "typo") == 0 && strcmp(cause, "none") == 0) return 0;
        hunmin_suggestion_input_v2 *x2 = &in2[r];
        memset(x2, 0, sizeof *x2);
        hunmin_suggestion_input *x = &x2->v1;
        x->sid = sid;
        x->wt = wall_ms;
        x->t = suggestion_us / 1000ull;
        x->lat = lat_us;
        x->mv = mv;
        x->sf = "physical";
        x->fe = fe;
        x->lay = lay;
        x->llay = llay;
        x->mode = mode;
        x->ok = ok;
        x->cause = cause;
        if (strcmp(ok, "completion") == 0) {
            x->eu = "none";
            x->ei = 255;
            x->ep = "none";
            x->ew = 0;
            x->ed = 0;
        } else {
            int ew = hunmin_buffered_preedit_candidate_typed_key_count(l);
            if (ew <= 0 || ew > 255) return 0;
            if (strcmp(cause, "unknown") == 0) {
                x->eu = "none";
                x->ei = 255;
                x->ep = "none";
                x->ew = 0;
                x->ed = 255;
            } else {
                int fe_pos =
                    hunmin_buffered_preedit_candidate_mixed_stage_first_error(
                        staged, i);
                if (fe_pos < 0 || fe_pos > ew || fe_pos > 254) return 0;
                const int end_ok = strcmp(cause, "omission") == 0 ||
                                   strcmp(cause, "doubling") == 0;
                if (fe_pos == ew && (!end_ok || ew > 254)) return 0;
                x->eu = "key";
                x->ei = (uint16_t)fe_pos;
                x->ew = (uint16_t)ew;
                if (fe_pos == 0) x->ep = "start";
                else if (ew > 0 && fe_pos >= ew - 1) x->ep = "late";
                else x->ep = "middle";
                x->ed = 1;
            }
        }
        x->gm = (uint16_t)suggestion_map_guard_bits(
            hunmin_buffered_preedit_candidate_mixed_stage_guard(staged, i),
            list_guard);
        double fq = hunmin_buffered_preedit_candidate_mixed_stage_feature(
            staged, i, "frequency");
        double cx = hunmin_buffered_preedit_candidate_mixed_stage_feature(
            staged, i, "context");
        double ec = hunmin_buffered_preedit_candidate_mixed_stage_feature(
            staged, i, "edit_cost");
        double sc =
            hunmin_buffered_preedit_candidate_mixed_stage_score(staged, i);
        if (!finite_double(fq) || !finite_double(cx) || !finite_double(ec) ||
            !finite_double(sc))
            return 0;
        const bool korean_source = strcmp(ck, "lexicon") == 0 ||
                                   strcmp(ck, "ending") == 0;
        x->fm = 0x0001u | 0x0008u;
        x->fq = round_i32_sat(fq * 1e6);
        x->ec = round_u32_sat(ec * 1000.0);
        if (korean_source) {
            x->fm |= 0x0004u;
            x->cx = round_i32_sat(cx * 1e6);
        } else {
            x->cx = 0;
        }
        x->sc = round_i32_sat(sc * 1e6);
        x->mr = 0xFFFFFFFFu;
        x->kf = 0;
        x->kr = 0xFFFFFFFFu;
        x->rk = (uint8_t)r;
        x->on = (uint8_t)n;
        x->shown = 1;
        x->suggested_word = text;
        x->typed_word = typed;
        x2->cl = cl;
        x2->co = (uint8_t)co;
        x2->ck = ck;
        x2->cf = cf_pct;
        x2->cv = HUNMIN_CANDIDATE_CONFIDENCE_FORMULA;
        x2->mc = "none";
    }
    return 1;
}
#endif

static void round_clear(hunmin_candidate_frontend *cf) {
    cf->round.open = 0;
    cf->round.nseq = 0;
    cf->round.sid = 0;
    cf->round.suggestion_us = 0;
    cf->round.wall_ms = 0;
    memset(cf->round.seq, 0, sizeof cf->round.seq);
}

static void record_suggestion(hunmin_candidate_frontend *cf, int n, uint64_t lat_us) {
    if (!cf->enabled || !cf->layer) return;
    if (!hunmin_suggestion_frontend_enabled()) return;
    hunmin_suggestion_session *sess = hunmin_suggestion_frontend_session();
    if (!sess) return;
    uint64_t suggestion_us = now_us();
    uint64_t wall_ms = hunmin_session_wall_ms();
    uint64_t sid = next_sid();
    /* Base model version (never the provider-suffixed presentation string):
     * validate every row before any write; a malformed round is fail-closed
     * (settle the old round, write nothing for the new one). */
    char base_mv[49];
    if (!hunmin_suggestion_base_model_version(
            hunmin_buffered_preedit_candidate_model_version(cf->layer), base_mv)) {
        if (cf->round.open) {
            const char *observed =
                hunmin_buffered_preedit_candidate_typed_word(cf->layer);
            (void)hunmin_suggestion_round_boundary_at_v2_owner(
                sess, cf->record_owner, cf->round.sid, observed, suggestion_us);
            round_clear(cf);
        }
        return;
    }
    hunmin_suggestion_input_v2 in[CANDIDATE_FE24_MAX];
    if (!build_suggestion_inputs(cf, n, in, base_mv, sid, wall_ms, suggestion_us,
                                 lat_us)) {
        if (cf->round.open) {
            const char *observed = hunmin_buffered_preedit_candidate_typed_word(cf->layer);
            (void)hunmin_suggestion_round_boundary_at_v2_owner(
                sess, cf->record_owner, cf->round.sid, observed, suggestion_us);
            round_clear(cf);
        }
        return;
    }
    /* Defensive: an open old round must be settled before a new sid is
     * written; after_feed already did this through the event's observed word. */
    if (cf->round.open) {
        const char *observed = hunmin_buffered_preedit_candidate_typed_word(cf->layer);
        (void)hunmin_suggestion_round_boundary_at_v2_owner(
            sess, cf->record_owner, cf->round.sid, observed, suggestion_us);
        round_clear(cf);
    }
    cf->round.seq[0] = 0;
    cf->round.nseq = 0;
    int failed = 0;
    for (int i = 0; i < n; i++) {
        hunmin_suggestion_write_result res;
        int rc = hunmin_suggestion_write_at_v2_owner(
            sess, cf->record_owner, &in[i], suggestion_us, wall_ms, &res);
        if (rc != 0 || res.seq == 0) {
            failed = 1;
            break;
        }
        cf->round.seq[i] = res.seq;
        cf->round.nseq++;
    }
    if (!failed && cf->round.nseq == n) {
        cf->round.open = 1;
        cf->round.sid = sid;
        cf->round.suggestion_us = suggestion_us;
        cf->round.wall_ms = wall_ms;
        /* First non-secure write creates the key: sync the engine sink and
         * install the provider on any pending attached layer. */
        sync_suggestion_engine(cf);
        return;
    }
    /* Partial/locked writes are fail-closed: settle every written member
     * unknown (preserving nothing) so no partial round stays pending. If the
     * lock itself is unavailable the writer's implicit boundary handles it on
     * the next write. */
    if (cf->round.nseq > 0) {
        uint64_t now = now_us();
        uint64_t dt = now >= suggestion_us ? (now - suggestion_us) / 1000ull : 0;
        for (int i = 0; i < n; i++)
            if (cf->round.seq[i])
                (void)hunmin_suggestion_settle_v2(sess, cf->round.seq[i],
                                                  HUNMIN_SUGGESTION_OUTCOME_UNKNOWN, dt,
                                                  UINT64_MAX, NULL, NULL);
    }
    round_clear(cf);
}

static void record_round_boundary(hunmin_candidate_frontend *cf, const char *observed) {
    if (!cf->round.open) return;
    hunmin_suggestion_session *sess = hunmin_suggestion_frontend_session();
    if (sess)
        (void)hunmin_suggestion_round_boundary_at_v2_owner(
            sess, cf->record_owner, cf->round.sid, observed, now_us());
    round_clear(cf);
}

static void record_settle_all(hunmin_candidate_frontend *cf, int outcome) {
    if (!cf->round.open) return;
    hunmin_suggestion_session *sess = hunmin_suggestion_frontend_session();
    if (sess) {
        uint64_t now = now_us();
        uint64_t dt = now >= cf->round.suggestion_us
                          ? (now - cf->round.suggestion_us) / 1000ull : 0;
        for (int i = 0; i < CANDIDATE_FE24_MAX; i++) {
            if (cf->round.seq[i] == 0) continue;
            (void)hunmin_suggestion_settle_v2(sess, cf->round.seq[i], outcome, dt,
                                              UINT64_MAX, NULL, NULL);
        }
    }
    round_clear(cf);
}

static void record_select(hunmin_candidate_frontend *cf, int rank, uint64_t event_us) {
    if (!cf->round.open) return;
    if (rank < 0 || rank >= CANDIDATE_FE24_MAX || cf->round.seq[rank] == 0) {
        round_clear(cf);
        return;
    }
    hunmin_suggestion_session *sess = hunmin_suggestion_frontend_session();
    if (sess) {
        uint64_t dt = event_us >= cf->round.suggestion_us
                          ? (event_us - cf->round.suggestion_us) / 1000ull : 0;
        uint64_t seq = cf->round.seq[rank];
        int rc = hunmin_suggestion_select_at_v2(sess, seq, dt, event_us);
        if (rc == 0)
            (void)hunmin_suggestion_settle_v2(sess, seq, HUNMIN_SUGGESTION_OUTCOME_KEPT,
                                              dt, UINT64_MAX, NULL, NULL);
    }
    round_clear(cf);
}
#else /* !HUNMIN_SUGGESTION_RECORD */
static void round_clear(hunmin_candidate_frontend *cf) {
    cf->round.open = 0;
    cf->round.nseq = 0;
    cf->round.sid = 0;
    cf->round.suggestion_us = 0;
    cf->round.wall_ms = 0;
    memset(cf->round.seq, 0, sizeof cf->round.seq);
}
static void record_suggestion(hunmin_candidate_frontend *, int, uint64_t) {}
static void record_round_boundary(hunmin_candidate_frontend *cf, const char *) {
    round_clear(cf);
}
static void record_settle_all(hunmin_candidate_frontend *cf, int) { round_clear(cf); }
static void record_select(hunmin_candidate_frontend *cf, int, uint64_t) {
    round_clear(cf);
}
#endif

static char *precompose_dup(const char *raw) {
    if (!raw) raw = "";
    size_t cap = strlen(raw) + 1;
    char *buf = (char *)malloc(cap);
    if (!buf) return NULL;
    int n = hunmin_text_precompose(raw, buf, cap);
    if (n < 0) {
        memcpy(buf, raw, cap);
        return buf;
    }
    return buf;
}

static int build_staged_view(hunmin_candidate_frontend *cf,
                             const hunmin_mixed_stage *staged,
                             hunmin_candidate_view *out) {
    hunmin_candidate_view_init(out);
    int shown =
        hunmin_buffered_preedit_candidate_mixed_stage_shown_count(staged);
    if (shown > CANDIDATE_FE24_MAX) shown = CANDIDATE_FE24_MAX;
    if (shown <= 0) return 0;
    for (int r = 0; r < shown; r++) {
        int ei = hunmin_buffered_preedit_candidate_mixed_stage_shown_index(
            staged, r);
        if (ei < 0) { hunmin_candidate_view_clear(out); return 0; }
        const char *raw =
            hunmin_buffered_preedit_candidate_mixed_stage_text(staged, ei);
        char *row_text = precompose_dup(raw);
        char detail[16] = "";
        double conf =
            hunmin_buffered_preedit_candidate_mixed_stage_confidence(staged, ei);
        if (finite_double(conf)) {
            int pct = (int)floor(conf + 0.5);
            if (pct < 0) pct = 0;
            if (pct > 100) pct = 100;
            snprintf(detail, sizeof detail, "%d%%", pct);
        }
        int ok = row_text && hunmin_candidate_view_add(out, row_text, detail, ei, 0);
        free(row_text);
        if (!ok) { hunmin_candidate_view_clear(out); return 0; }
    }
    out->owner = HUNMIN_CANDIDATE_OWNER_FE24;
    out->cursor = 0;
    (void)cf;
    return 1;
}

int hunmin_candidate_frontend_set_mixed_hooks(hunmin_candidate_frontend *cf,
                                              const hunmin_candidate_mixed_hooks *hooks) {
    if (!cf) return 0;
    frontend_mixed_invalidate(cf);
    if (hooks) {
        cf->mixed_hooks = *hooks;
        cf->mixed_hooks_set = 1;
    } else {
        memset(&cf->mixed_hooks, 0, sizeof cf->mixed_hooks);
        cf->mixed_hooks_set = 0;
    }
    return 1;
}

static int mixed_frontend_live(const hunmin_candidate_frontend *cf) {
    for (const hunmin_candidate_frontend *p = g_frontends; p; p = p->next)
        if (p == cf) return 1;
    return 0;
}

void hunmin_candidate_frontend_mixed_complete(hunmin_candidate_frontend *cf,
                                              uint64_t job_seq,
                                              hunmin_mixed_request *req) {
    /* Drop post-teardown completions without dereferencing a freed cf. */
    if (!cf || !mixed_frontend_live(cf) || !cf->layer || !req) return;
    if (!cf->pending_req || cf->pending_req != req ||
        cf->pending_job_seq != job_seq || job_seq == 0)
        return;
    hunmin_buffered_preedit *layer = cf->layer;
    if (!cf->enabled || cf->suspended) {
        frontend_mixed_invalidate(cf);
        return;
    }
    hunmin_mixed_stage *staged = NULL;
    if (!hunmin_buffered_preedit_candidate_mixed_prepare_publish(
            layer, req, &staged) || !staged) {
        cf->pending_req = NULL;
        cf->pending_job_seq = 0;
        cf->job_seq++;
        hunmin_buffered_preedit_candidate_mixed_request_release(req);
        hunmin_buffered_preedit_candidate_mixed_discard(layer);
        return;
    }
    int shown =
        hunmin_buffered_preedit_candidate_mixed_stage_shown_count(staged);
    hunmin_candidate_view new_view;
    hunmin_candidate_view_init(&new_view);
    if (shown <= 0 || shown > CANDIDATE_FE24_MAX ||
        !build_staged_view(cf, staged, &new_view)) {
        hunmin_candidate_view_clear(&new_view);
        hunmin_buffered_preedit_candidate_mixed_stage_discard(staged);
        cf->pending_req = NULL;
        cf->pending_job_seq = 0;
        cf->job_seq++;
        hunmin_buffered_preedit_candidate_mixed_request_release(req);
        hunmin_buffered_preedit_candidate_mixed_discard(layer);
        return;
    }
    uint64_t suggestion_us = cf->round.open ? cf->round.suggestion_us
                                             : cf->pending_suggestion_us;
    uint64_t wall_ms = cf->round.open ? cf->round.wall_ms
                                      : cf->pending_wall_ms;
    int abort_publish = 0;
#ifdef HUNMIN_SUGGESTION_RECORD
    int fe25_on = hunmin_suggestion_frontend_enabled() &&
                  !hunmin_suggestion_frontend_is_secure();
    hunmin_suggestion_session *sess =
        fe25_on ? hunmin_suggestion_frontend_session() : NULL;
    if (sess) {
        uint64_t precommit_us = now_us();
        uint64_t lat = precommit_us >= suggestion_us
                           ? precommit_us - suggestion_us : 0;
        char base_mv[49];
        if (!hunmin_suggestion_base_model_version(
                hunmin_buffered_preedit_candidate_model_version(layer),
                base_mv)) {
            abort_publish = 1;
        } else {
            int new_round = !cf->round.open;
            uint64_t sid = new_round ? next_sid() : cf->round.sid;
            hunmin_suggestion_input_v2 in[CANDIDATE_FE24_MAX];
            if (!build_staged_suggestion_inputs(cf, staged, shown, in, base_mv,
                                                sid, wall_ms, suggestion_us,
                                                lat)) {
                abort_publish = 1;
            } else if (!new_round) {
                if (cf->round.suggestion_us != suggestion_us ||
                    cf->round.wall_ms != wall_ms) {
                    abort_publish = 1;
                } else {
                    hunmin_suggestion_round_handle h;
                    memset(&h, 0, sizeof h);
                    h.sid = cf->round.sid;
                    h.suggestion_us = cf->round.suggestion_us;
                    h.wall_ms = cf->round.wall_ms;
                    h.nseq = cf->round.nseq;
                    for (int i = 0; i < h.nseq && i < 8; i++)
                        h.seq[i] = cf->round.seq[i];
                    if (hunmin_suggestion_replace_shown_round_at_v2(
                            sess, &h, in, shown, precommit_us) != 0) {
                        abort_publish = 1;
                    } else {
                        cf->round.nseq = h.nseq;
                        for (int i = 0; i < h.nseq && i < 8; i++)
                            cf->round.seq[i] = h.seq[i];
                    }
                }
            } else {
                hunmin_suggestion_round_handle h;
                memset(&h, 0, sizeof h);
                uint64_t wall_attempt = wall_ms;
                int rc = hunmin_suggestion_write_round_at_v2_owner(
                    sess, cf->record_owner, in, shown, suggestion_us, wall_attempt, &h);
                if (rc != 0 || h.nseq < 1) {
                    round_clear(cf);
                    abort_publish = 1;
                } else {
                    cf->round.open = 1;
                    cf->round.sid = h.sid;
                    cf->round.suggestion_us = h.suggestion_us;
                    cf->round.wall_ms = h.wall_ms;
                    cf->round.nseq = h.nseq;
                    for (int i = 0; i < h.nseq && i < 8; i++)
                        cf->round.seq[i] = h.seq[i];
                }
            }
        }
    }
#else
    (void)wall_ms;
#endif
    if (abort_publish) {
        hunmin_candidate_view_clear(&new_view);
        hunmin_buffered_preedit_candidate_mixed_stage_discard(staged);
        cf->pending_req = NULL;
        cf->pending_job_seq = 0;
        cf->job_seq++;
        hunmin_buffered_preedit_candidate_mixed_request_release(req);
        hunmin_buffered_preedit_candidate_mixed_discard(layer);
        return;
    }
    uint64_t epoch =
        hunmin_buffered_preedit_candidate_mixed_commit_publish(layer, staged);
    if (epoch == 0) {
#ifdef HUNMIN_SUGGESTION_RECORD
        /* Precommit already wrote the round; fail-closed commit means the user
         * never saw it, so settle those rows UNKNOWN and close the round. */
        if (cf->round.open) {
            hunmin_suggestion_session *sess =
                hunmin_suggestion_frontend_enabled() &&
                        !hunmin_suggestion_frontend_is_secure()
                    ? hunmin_suggestion_frontend_session() : NULL;
            if (sess) {
                uint64_t now = now_us();
                uint64_t dt = now >= cf->round.suggestion_us
                                  ? (now - cf->round.suggestion_us) / 1000ull : 0;
                for (int i = 0; i < cf->round.nseq && i < 8; i++)
                    if (cf->round.seq[i])
                        (void)hunmin_suggestion_settle_v2(
                            sess, cf->round.seq[i],
                            HUNMIN_SUGGESTION_OUTCOME_UNKNOWN, dt,
                            UINT64_MAX, NULL, NULL);
            }
            round_clear(cf);
        }
#endif
        hunmin_candidate_view_clear(&new_view);
        cf->pending_req = NULL;
        cf->pending_job_seq = 0;
        cf->job_seq++;
        hunmin_buffered_preedit_candidate_mixed_request_release(req);
        hunmin_buffered_preedit_candidate_mixed_discard(layer);
        return;
    }
    hunmin_candidate_view_clear(&cf->view);
    cf->view = new_view;
    cf->view_generation = epoch;
    cf->pending_req = NULL;
    cf->pending_job_seq = 0;
    cf->job_seq++;
    hunmin_buffered_preedit_candidate_mixed_request_release(req);
#ifdef HUNMIN_SUGGESTION_RECORD
    if (cf->round.open) sync_suggestion_engine(cf);
#endif
    if (cf->mixed_hooks_set && cf->mixed_hooks.ui_refresh)
        cf->mixed_hooks.ui_refresh(cf->mixed_hooks.user, epoch);
    else
        notify_window(cf, 1);
}

static void view_clear_notify(hunmin_candidate_frontend *cf) {
    int had = cf->view.count > 0 || cf->view.owner != HUNMIN_CANDIDATE_OWNER_NONE;
    hunmin_candidate_view_clear(&cf->view);
    if (had && cf->host.window_changed)
        cf->host.window_changed(cf->host.user, 0);
}

static void notify_window(hunmin_candidate_frontend *cf, int open) {
    if (cf->host.window_changed)
        cf->host.window_changed(cf->host.user, open ? 1 : 0);
}

static void notify_cursor(hunmin_candidate_frontend *cf) {
    if (cf->host.cursor_changed) cf->host.cursor_changed(cf->host.user);
    else notify_window(cf, 1);
}

void hunmin_candidate_options_defaults(hunmin_candidate_options *out) {
    if (!out) return;
    memset(out, 0, sizeof *out);
    out->enabled = -1;
    out->shown_max = -1;
    out->has_list_max = 0;
    out->list_max = 0;
    out->show_exact = -1;
    out->min_margin_milli = -1;
    out->guard_dist0 = -1;
    out->guard_suppress_valid = -1;
    out->edit_radius = -1;
    out->surface = -1;
    out->suggestion_record = 0;
    out->select_keys = NULL;
}

static void apply_options(hunmin_candidate_frontend *cf) {
    hunmin_buffered_preedit *l = cf->layer;
    if (!l) return;
    const hunmin_candidate_options *o = &cf->options;
    const int shown = hunmin_config_clamp_shown_max(
        o->shown_max < 0 ? 2 : o->shown_max);
    const int list_max = hunmin_config_candidate_list_max_effective(
        o->has_list_max, o->list_max, shown);
    const int surface = o->surface >= 0 ? o->surface : 0;
    hunmin_buffered_preedit_set_option(l, "candidate_surface", surface);
    hunmin_buffered_preedit_set_option(l, "candidate_shown_max", shown);
    hunmin_buffered_preedit_set_option(l, "candidate_show_exact",
                                       o->show_exact < 0 ? 0 : (o->show_exact ? 1 : 0));
    hunmin_buffered_preedit_set_option(l, "candidate_max", list_max);
    hunmin_buffered_preedit_set_option(
        l, "candidate_min_margin_milli",
        o->min_margin_milli < 0 ? 0 : o->min_margin_milli);
    hunmin_buffered_preedit_set_option(
        l, "candidate_guard_dist0", o->guard_dist0 < 0 ? 1 : (o->guard_dist0 ? 1 : 0));
    hunmin_buffered_preedit_set_option(
        l, "candidate_guard_suppress_valid",
        o->guard_suppress_valid < 0 ? 0 : (o->guard_suppress_valid ? 1 : 0));
    hunmin_buffered_preedit_set_option(
        l, "candidate_edit_radius", o->edit_radius < 0 ? 1 : (o->edit_radius ? 1 : 0));
    /* Keep the legacy cursor options inert; #308 owns selection keys. */
    hunmin_buffered_preedit_set_option(l, "candidate_select_key", 0);
    hunmin_buffered_preedit_set_option(l, "candidate_select_shift", 0);
    (void)hunmin_candidate_select_keys_apply(
        l, cf->select_keys[0] ? cf->select_keys : HUNMIN_CANDIDATE_SELECT_KEYS_DEFAULT);
}

int hunmin_candidate_frontend_set_select_keys(hunmin_candidate_frontend *cf,
                                              const char *keys) {
    if (!cf) return 0;
    hunmin_candidate_select_keys parsed;
    int valid = hunmin_candidate_select_keys_parse_or_default(keys, &parsed);
    if (!hunmin_candidate_select_keys_format(&parsed, cf->select_keys,
                                             sizeof cf->select_keys))
        snprintf(cf->select_keys, sizeof cf->select_keys, "%s",
                 HUNMIN_CANDIDATE_SELECT_KEYS_DEFAULT);
    if (cf->layer) apply_options(cf);
    return valid;
}

const char *hunmin_candidate_frontend_select_keys(const hunmin_candidate_frontend *cf) {
    return cf ? cf->select_keys : HUNMIN_CANDIDATE_SELECT_KEYS_DEFAULT;
}

hunmin_candidate_frontend *hunmin_candidate_frontend_new(const char *frontend_id,
                                                        const hunmin_candidate_host *host) {
    hunmin_candidate_frontend *cf =
        (hunmin_candidate_frontend *)calloc(1, sizeof *cf);
    if (!cf) return NULL;
    if (frontend_id) snprintf(cf->frontend_id, sizeof cf->frontend_id, "%s", frontend_id);
    if (host) cf->host = *host;
    if (cf->host.page_size <= 0) cf->host.page_size = 10;
    hunmin_candidate_view_init(&cf->view);
    cf->enabled = 1;
#ifdef HUNMIN_SUGGESTION_RECORD
    cf->record_owner = next_owner();
#endif
    /* #308 trial provisional default (not a ruling): show two candidates. */
    cf->max_rows = 2;
    cf->min_margin_milli = 0;
    hunmin_candidate_options_defaults(&cf->options);
    snprintf(cf->select_keys, sizeof cf->select_keys, "%s",
             HUNMIN_CANDIDATE_SELECT_KEYS_DEFAULT);
    cf->pending_language = -1;
    frontends_lock_acquire();
    cf->next = g_frontends;
    g_frontends = cf;
    frontends_lock_release();
    return cf;
}

void hunmin_candidate_frontend_free(hunmin_candidate_frontend *cf) {
    if (!cf) return;
    frontend_mixed_invalidate(cf);
#if defined(HUNMIN_SUGGESTION_RECORD) && defined(HUNMIN_SUGGESTION_ENGINE_SINK)
    detach_attached_layer(cf, hunmin_suggestion_frontend_ingest_handle());
#endif
    frontends_lock_acquire();
    hunmin_candidate_frontend **pp = &g_frontends;
    while (*pp) {
        if (*pp == cf) {
            *pp = cf->next;
            break;
        }
        pp = &(*pp)->next;
    }
    frontends_lock_release();
    hunmin_candidate_view_clear(&cf->view);
    record_settle_all(cf, HUNMIN_SUGGESTION_OUTCOME_UNKNOWN);
    free(cf->hangul_layout);
    free(cf->latin_layout);
    free(cf);
}

void hunmin_candidate_frontend_bind_layer(hunmin_candidate_frontend *cf,
                                          hunmin_buffered_preedit *layer) {
    if (!cf) return;
    frontend_mixed_invalidate(cf);
#if defined(HUNMIN_SUGGESTION_RECORD) && defined(HUNMIN_SUGGESTION_ENGINE_SINK)
    if (cf->attached_layer && cf->layer != layer) {
        hunmin_suggestion_ingest_state *h =
            hunmin_suggestion_frontend_ingest_handle();
        detach_attached_layer(cf, h);
        cf->engine_synced = 0;
        cf->layouts_prepared = 0;
    }
#endif
    cf->layer = layer;
    cf->suspended = 0;
    cf->pending_language = -1;
    cf->user_dict_loaded = 0;
    if (layer) {
        apply_options(cf);
        (void)hunmin_candidate_frontend_load_user_words(layer);
        cf->user_dict_loaded = 1;
        sync_suggestion_engine(cf);
    }
}

hunmin_buffered_preedit *hunmin_candidate_frontend_layer(const hunmin_candidate_frontend *cf) {
    return cf ? cf->layer : NULL;
}

void hunmin_candidate_frontend_set_latin_layout(hunmin_candidate_frontend *cf,
                                                const char *latin_layout) {
    if (!cf) return;
    frontend_mixed_invalidate(cf);
    free(cf->latin_layout);
    cf->latin_layout = NULL;
    if (latin_layout && *latin_layout) {
        size_t n = strlen(latin_layout) + 1;
        cf->latin_layout = (char *)malloc(n);
        if (cf->latin_layout) memcpy(cf->latin_layout, latin_layout, n);
    }
#if defined(HUNMIN_SUGGESTION_RECORD) && defined(HUNMIN_SUGGESTION_ENGINE_SINK)
    cf->layouts_prepared = 0;
    if (cf->layer) sync_suggestion_engine(cf);
#endif
}

void hunmin_candidate_frontend_set_hangul_layout(hunmin_candidate_frontend *cf,
                                                 const char *hangul_layout) {
    if (!cf) return;
    frontend_mixed_invalidate(cf);
    free(cf->hangul_layout);
    cf->hangul_layout = NULL;
    if (hangul_layout && *hangul_layout) {
        size_t n = strlen(hangul_layout) + 1;
        cf->hangul_layout = (char *)malloc(n);
        if (cf->hangul_layout) memcpy(cf->hangul_layout, hangul_layout, n);
    }
#if defined(HUNMIN_SUGGESTION_RECORD) && defined(HUNMIN_SUGGESTION_ENGINE_SINK)
    cf->layouts_prepared = 0;
    if (cf->layer) sync_suggestion_engine(cf);
#endif
}

void hunmin_candidate_frontend_configure(hunmin_candidate_frontend *cf, int enabled,
                                         int max, int min_margin_milli, int suggestion_record) {
    if (!cf) return;
    (void)suggestion_record; /* hook owns the opt-in truth table */
    if (max < 1) max = 1;
    if (max > CANDIDATE_FE24_MAX) max = CANDIDATE_FE24_MAX;
    if (min_margin_milli < 0) min_margin_milli = 0;
    int old_enabled = cf->enabled;
    int old_max = cf->max_rows;
    int old_margin = cf->min_margin_milli;
    cf->enabled = enabled ? 1 : 0;
    cf->max_rows = max;
    cf->min_margin_milli = min_margin_milli;
    cf->options.enabled = cf->enabled;
    cf->options.shown_max = max;
    cf->options.has_list_max = 0;
    cf->options.list_max = 0;
    cf->options.min_margin_milli = min_margin_milli;
    cf->options.suggestion_record = suggestion_record ? 1 : 0;
    int options_changed = old_max != max || old_margin != min_margin_milli;
    if (!cf->enabled || (old_enabled && options_changed)) {
        frontend_mixed_invalidate(cf);
        if (cf->view.owner == HUNMIN_CANDIDATE_OWNER_FE24) {
            const char *observed = cf->layer
                ? hunmin_buffered_preedit_candidate_typed_word(cf->layer) : NULL;
            record_round_boundary(cf, observed);
            view_clear_notify(cf);
        }
        if (!cf->enabled) {
            round_clear(cf);
            cf->pending_language = -1;
            if (cf->view.owner == HUNMIN_CANDIDATE_OWNER_FE24) view_clear_notify(cf);
        }
    }
    if (cf->layer) apply_options(cf);
}

int hunmin_candidate_frontend_enabled(const hunmin_candidate_frontend *cf) {
    return cf ? cf->enabled : 0;
}

int hunmin_candidate_frontend_configure_options(hunmin_candidate_frontend *cf,
                                                const hunmin_candidate_options *opts) {
    if (!cf || !opts) return 0;
    hunmin_candidate_options merged;
    hunmin_candidate_options_defaults(&merged);
    /* Preserve unspecified fields from the current configured options. */
    merged = cf->options;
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
    if (opts->select_keys != NULL) merged.select_keys = NULL;

    const int old_enabled = cf->enabled;
    const int old_shown = cf->max_rows;
    const int old_margin = cf->min_margin_milli;
    const int old_exact = cf->options.show_exact;
    const int old_list = cf->options.has_list_max ? cf->options.list_max : 0;
    const int old_has_list = cf->options.has_list_max;
    const int old_dist0 = cf->options.guard_dist0;
    const int old_suppress = cf->options.guard_suppress_valid;
    const int old_radius = cf->options.edit_radius;
    const int new_enabled = merged.enabled < 0 ? 1 : (merged.enabled ? 1 : 0);
    const int new_shown = hunmin_config_clamp_shown_max(
        merged.shown_max < 0 ? 2 : merged.shown_max);
    const int new_margin = merged.min_margin_milli < 0 ? 0 : merged.min_margin_milli;

    cf->enabled = new_enabled;
    cf->max_rows = new_shown;
    cf->min_margin_milli = new_margin;
    cf->options = merged;
    cf->options.enabled = new_enabled;
    cf->options.shown_max = new_shown;
    cf->options.min_margin_milli = new_margin;

    int valid = 1;
    if (opts->select_keys != NULL) {
        valid = hunmin_candidate_frontend_set_select_keys(cf, opts->select_keys);
        /* set_select_keys re-applied apply_options; keep the stored text. */
    }
    const int changed = old_enabled != new_enabled || old_shown != new_shown ||
                        old_margin != new_margin || old_exact != cf->options.show_exact ||
                        old_has_list != cf->options.has_list_max ||
                        old_list != (cf->options.has_list_max ? cf->options.list_max : 0) ||
                        old_dist0 != cf->options.guard_dist0 ||
                        old_suppress != cf->options.guard_suppress_valid ||
                        old_radius != cf->options.edit_radius;
    if (!cf->enabled || (old_enabled && changed)) {
        frontend_mixed_invalidate(cf);
        if (cf->view.owner == HUNMIN_CANDIDATE_OWNER_FE24) {
            const char *observed = cf->layer
                ? hunmin_buffered_preedit_candidate_typed_word(cf->layer) : NULL;
            record_round_boundary(cf, observed);
            view_clear_notify(cf);
        }
        if (!cf->enabled) {
            round_clear(cf);
            cf->pending_language = -1;
        }
    }
    if (cf->layer) apply_options(cf);
    return valid;
}

int hunmin_candidate_frontend_apply_options(hunmin_candidate_frontend *cf,
                                            const hunmin_candidate_options *opts,
                                            const char *latin_layout) {
    if (!cf) return 0;
    int valid = hunmin_candidate_frontend_configure_options(cf, opts);
    if (latin_layout)
        hunmin_candidate_frontend_set_latin_layout(cf, latin_layout);
    if (cf->layer) (void)hunmin_candidate_frontend_prepare(cf);
    return valid;
}

const hunmin_candidate_options *hunmin_candidate_frontend_options(
    const hunmin_candidate_frontend *cf) {
    return cf ? &cf->options : NULL;
}

void hunmin_candidate_frontend_apply_config(hunmin_candidate_frontend *cf,
                                            int enabled, int max,
                                            int min_margin_milli,
                                            int suggestion_record,
                                            const char *latin_layout) {
    if (!cf) return;
    hunmin_candidate_frontend_configure(cf, enabled, max, min_margin_milli,
                                        suggestion_record);
    if (latin_layout)
        hunmin_candidate_frontend_set_latin_layout(cf, latin_layout);
    if (cf->layer) (void)hunmin_candidate_frontend_prepare(cf);
}

char *hunmin_candidate_frontend_precompose_dup(const char *raw) {
    return precompose_dup(raw);
}

char *hunmin_candidate_frontend_user_dict_path(void) {
    const char *override = getenv("HUNMIN_USER_DICT");
    if (override && *override) {
        size_t n = strlen(override) + 1;
        char *p = (char *)malloc(n);
        if (p) memcpy(p, override, n);
        return p;
    }
    const char *xdg = getenv("XDG_CONFIG_HOME");
    const char *home = getenv("HOME");
    char path[2048];
    int n;
    if (xdg && *xdg)
        n = snprintf(path, sizeof path, "%s/hunmin/user-words.txt", xdg);
    else if (home && *home)
        n = snprintf(path, sizeof path, "%s/.config/hunmin/user-words.txt", home);
    else
        return NULL;
    if (n <= 0 || (size_t)n >= sizeof path) return NULL;
    char *p = (char *)malloc((size_t)n + 1);
    if (p) memcpy(p, path, (size_t)n + 1);
    return p;
}

int hunmin_candidate_frontend_load_user_words(hunmin_buffered_preedit *layer) {
    if (!layer) return -1;
    char *path = hunmin_candidate_frontend_user_dict_path();
    if (!path) return -1;
    int rc = hunmin_buffered_preedit_load_user_words(layer, path);
    free(path);
    return rc;
}

int hunmin_candidate_frontend_hanja_step(hunmin_candidate_frontend *cf,
                                         hunmin_ctx *ctx, int direction) {
    if (!cf || !ctx) return 0;
    const int n = hunmin_suggest_step(ctx, direction);
    return (n > 0 && hunmin_candidate_frontend_fill_suggest_rows(cf, ctx, n, 1) > 0)
               ? 1 : 0;
}

int hunmin_candidate_frontend_hanja_begin_conversion(hunmin_candidate_frontend *cf,
                                                     hunmin_ctx *ctx,
                                                     hunmin_conversion *conv,
                                                     const char *lookup,
                                                     int fallback_kind) {
    if (!cf || !ctx || !conv || !lookup || !*lookup) return 0;
    const int n = hunmin_conversion_begin(conv, lookup);
    if (n <= 0) return 0;
    if (hunmin_candidate_frontend_fill_suggest_rows(cf, ctx, n, fallback_kind) <= 0) {
        if (hunmin_conversion_active(conv)) hunmin_conversion_cancel(conv);
        return 0;
    }
    return n;
}

int hunmin_candidate_frontend_hanja_select_rows(hunmin_candidate_frontend *cf,
                                                hunmin_ctx *ctx,
                                                hunmin_conversion *conv,
                                                const char *chosen, int consumed,
                                                int fallback_kind) {
    if (!cf || !ctx || !conv || !chosen) return -1;
    const int n = hunmin_conversion_select(conv, chosen, consumed);
    if (n < 0) return -1;
    if (n == 0) return 0;
    return hunmin_candidate_frontend_fill_suggest_rows(cf, ctx, n, fallback_kind) > 0
               ? n : -1;
}

int hunmin_candidate_warm_probe(hunmin_ctx *ctx, const char *layout, const char *latin,
                                int max, int min_margin_milli) {
    if (!ctx || !layout || !*layout) return 0;
    if (max < 1) max = 1;
    if (max > CANDIDATE_FE24_MAX) max = CANDIDATE_FE24_MAX;
    if (min_margin_milli < 0) min_margin_milli = 0;
    hunmin_buffered_preedit *l = hunmin_buffered_preedit_new(
        ctx, layout, (latin && *latin) ? latin : NULL, HUNMIN_COMMIT_AT_BOUNDARY);
    if (!l) return 0;
    hunmin_buffered_preedit_set_option(l, "candidate_surface", 0);
    hunmin_buffered_preedit_set_option(l, "candidate_shown_max", max);
    hunmin_buffered_preedit_set_option(l, "candidate_show_exact", 0);
    hunmin_buffered_preedit_set_option(l, "candidate_max", max > 5 ? max : 5);
    hunmin_buffered_preedit_set_option(l, "candidate_min_margin_milli", min_margin_milli);
    hunmin_buffered_preedit_set_option(l, "candidate_guard_dist0", 1);
    hunmin_buffered_preedit_set_option(l, "candidate_guard_suppress_valid", 0);
    hunmin_buffered_preedit_set_option(l, "candidate_edit_radius", 1);
    int ok = hunmin_buffered_preedit_candidate_prepare(l);
    hunmin_buffered_preedit_free(l);
    return ok;
}

int hunmin_candidate_warm_probe_options(hunmin_ctx *ctx, const char *layout,
                                        const char *latin,
                                        const hunmin_candidate_options *opts) {
    if (!ctx || !layout || !*layout) return 0;
    hunmin_candidate_options defaults;
    if (!opts) {
        hunmin_candidate_options_defaults(&defaults);
        opts = &defaults;
    }
    const int shown = hunmin_config_clamp_shown_max(
        opts->shown_max < 0 ? 2 : opts->shown_max);
    const int list_max = hunmin_config_candidate_list_max_effective(
        opts->has_list_max, opts->list_max, shown);
    hunmin_buffered_preedit *l = hunmin_buffered_preedit_new(
        ctx, layout, (latin && *latin) ? latin : NULL, HUNMIN_COMMIT_AT_BOUNDARY);
    if (!l) return 0;
    hunmin_buffered_preedit_set_option(l, "candidate_surface",
                                       opts->surface >= 0 ? opts->surface : 0);
    hunmin_buffered_preedit_set_option(l, "candidate_shown_max", shown);
    hunmin_buffered_preedit_set_option(
        l, "candidate_show_exact", opts->show_exact < 0 ? 0 : (opts->show_exact ? 1 : 0));
    hunmin_buffered_preedit_set_option(l, "candidate_max", list_max);
    hunmin_buffered_preedit_set_option(
        l, "candidate_min_margin_milli",
        opts->min_margin_milli < 0 ? 0 : opts->min_margin_milli);
    hunmin_buffered_preedit_set_option(
        l, "candidate_guard_dist0", opts->guard_dist0 < 0 ? 1 : (opts->guard_dist0 ? 1 : 0));
    hunmin_buffered_preedit_set_option(
        l, "candidate_guard_suppress_valid",
        opts->guard_suppress_valid < 0 ? 0 : (opts->guard_suppress_valid ? 1 : 0));
    hunmin_buffered_preedit_set_option(
        l, "candidate_edit_radius", opts->edit_radius < 0 ? 1 : (opts->edit_radius ? 1 : 0));
    (void)hunmin_candidate_select_keys_apply(
        l, (opts->select_keys && *opts->select_keys)
               ? opts->select_keys
               : HUNMIN_CANDIDATE_SELECT_KEYS_DEFAULT);
    int ok = hunmin_buffered_preedit_candidate_prepare(l);
    hunmin_buffered_preedit_free(l);
    return ok;
}

int hunmin_candidate_frontend_prepare(hunmin_candidate_frontend *cf) {
    if (!cf || !cf->layer || !cf->enabled) return 0;
    apply_options(cf);
    if (!cf->user_dict_loaded) {
        (void)hunmin_candidate_frontend_load_user_words(cf->layer);
        cf->user_dict_loaded = 1;
    }
    int ok = hunmin_buffered_preedit_candidate_prepare(cf->layer);
    if (ok > 0) sync_suggestion_engine(cf);
    return ok;
}

static int mixed_dispatch_post_owner(hunmin_candidate_frontend *cf,
                                     uint64_t job_seq,
                                     hunmin_mixed_request *req) {
    if (!cf || !req || !cf->mixed_hooks_set || !cf->mixed_hooks.post_owner)
        return 0;
    return cf->mixed_hooks.post_owner(cf->mixed_hooks.user, job_seq, req);
}

int hunmin_candidate_frontend_mixed_post_owner(hunmin_candidate_frontend *cf,
                                               uint64_t job_seq,
                                               hunmin_mixed_request *req) {
    if (!cf || !req) return 0;
    frontends_lock_acquire();
    int ret = 0;
    if (mixed_frontend_live(cf) && cf->mixed_hooks_set &&
        cf->mixed_hooks.post_owner)
        ret = cf->mixed_hooks.post_owner(cf->mixed_hooks.user, job_seq, req);
    frontends_lock_release();
    return ret;
}

static void mixed_schedule_after_refresh(hunmin_candidate_frontend *cf,
                                           uint64_t suggestion_us,
                                           uint64_t wall_ms) {
    if (!cf || !cf->layer) return;
    if (!cf->mixed_hooks_set || !cf->mixed_hooks.submit ||
        !cf->mixed_hooks.post_owner) {
        hunmin_buffered_preedit_candidate_mixed_discard(cf->layer);
        return;
    }
    hunmin_mixed_request *req = NULL;
    if (!hunmin_buffered_preedit_candidate_mixed_request_new(cf->layer, &req) ||
        !req) {
        hunmin_buffered_preedit_candidate_mixed_discard(cf->layer);
        return;
    }
    cf->job_seq++;
    uint64_t job = cf->job_seq;
    cf->pending_job_seq = job;
    cf->pending_req = req;
    cf->pending_suggestion_us = suggestion_us;
    cf->pending_wall_ms = wall_ms;
    /* Scheduler/worker reference: transferred to submit (async/inline result)
     * or to post_owner/owner callback; released on fail-closed. */
    hunmin_buffered_preedit_candidate_mixed_request_retain(req);
    int submitted = cf->mixed_hooks.submit(cf->mixed_hooks.user, job, req);
    if (submitted == 0) {
        hunmin_buffered_preedit_candidate_mixed_request_release(req);
        if (cf->pending_job_seq == job && cf->pending_req == req)
            frontend_mixed_invalidate(cf);
        return;
    }
    if (submitted == 2) {
        /* Inline compute completed in submit: shared glue dispatches post_owner
         * on the owner thread; ownership of the scheduler ref transfers when it
         * returns 1, otherwise release and drop the request fail-closed. */
        int posted = mixed_dispatch_post_owner(cf, job, req);
        if (!posted) {
            hunmin_buffered_preedit_candidate_mixed_request_release(req);
            if (cf->pending_job_seq == job && cf->pending_req == req)
                frontend_mixed_invalidate(cf);
        }
    }
}

static int candidate_refresh_impl(hunmin_candidate_frontend *cf, int reason) {
    if (!cf || !cf->layer || !cf->enabled) return 0;
    if (cf->view.owner == HUNMIN_CANDIDATE_OWNER_HANJA) return 0;
    if (cf->suspended) return 0;
    frontend_mixed_invalidate(cf);
#ifdef HUNMIN_SUGGESTION_RECORD
    uint64_t t0 = now_us();
    uint64_t wall_ms = hunmin_session_wall_ms();
#endif
    (void)hunmin_buffered_preedit_candidate_refresh(cf->layer);
#ifdef HUNMIN_SUGGESTION_RECORD
    uint64_t t1 = now_us();
    uint64_t lat_us = t1 >= t0 ? (t1 - t0) : 0;
#else
    uint64_t t0 = 0, wall_ms = 0;
    uint64_t lat_us = 0;
#endif
    int shown = hunmin_buffered_preedit_candidate_shown_count(cf->layer);
    if (shown > CANDIDATE_FE24_MAX) shown = CANDIDATE_FE24_MAX;
    if (shown <= 0) {
        cf->view_generation = 0;
        if (cf->view.owner == HUNMIN_CANDIDATE_OWNER_FE24) view_clear_notify(cf);
        if (reason != HUNMIN_CANDIDATE_REFRESH_RESTORED)
            mixed_schedule_after_refresh(cf, t0, wall_ms);
        return cf->view.count > 0 ? cf->view.count : 0;
    }
    hunmin_candidate_view_begin(&cf->view, HUNMIN_CANDIDATE_OWNER_FE24);
    for (int r = 0; r < shown; r++) {
        const int ei = hunmin_buffered_preedit_candidate_shown_index(cf->layer, r);
        if (ei < 0) {
            hunmin_candidate_view_clear(&cf->view);
            cf->view_generation = 0;
            return 0;
        }
        const char *raw = hunmin_buffered_preedit_candidate_text(cf->layer, ei);
        char *row_text = precompose_dup(raw);
        char detail[16] = "";
        double conf = hunmin_buffered_preedit_candidate_confidence(cf->layer, ei);
        if (finite_double(conf)) {
            int pct = (int)floor(conf + 0.5);
            if (pct < 0) pct = 0;
            if (pct > 100) pct = 100;
            snprintf(detail, sizeof detail, "%d%%", pct);
        }
        int ok = row_text && hunmin_candidate_view_add(&cf->view, row_text, detail, ei, 0);
        free(row_text);
        if (!ok) {
            hunmin_candidate_view_clear(&cf->view);
            cf->view_generation = 0;
            return 0;
        }
    }
    cf->view.cursor = 0;
    cf->view_generation =
        hunmin_buffered_preedit_candidate_list_generation(cf->layer);
    if (reason != HUNMIN_CANDIDATE_REFRESH_RESTORED)
        record_suggestion(cf, shown, lat_us);
    else
        (void)lat_us;
    notify_window(cf, 1);
    if (reason != HUNMIN_CANDIDATE_REFRESH_RESTORED)
        mixed_schedule_after_refresh(cf, t0, wall_ms);
    return cf->view.count > 0 ? cf->view.count : shown;
}

int hunmin_candidate_frontend_refresh(hunmin_candidate_frontend *cf) {
    return candidate_refresh_impl(cf, HUNMIN_CANDIDATE_REFRESH_NORMAL);
}

int hunmin_candidate_frontend_refresh_reason(hunmin_candidate_frontend *cf, int reason) {
    return candidate_refresh_impl(cf, reason);
}

const hunmin_candidate_view *hunmin_candidate_frontend_view(const hunmin_candidate_frontend *cf) {
    return cf ? &cf->view : NULL;
}

int hunmin_candidate_frontend_candidates_open(const hunmin_candidate_frontend *cf) {
    if (!cf) return 0;
    if (cf->view.owner == HUNMIN_CANDIDATE_OWNER_HANJA) return cf->view.count > 0;
    if (cf->view.owner == HUNMIN_CANDIDATE_OWNER_FE24) {
        if (cf->suspended || !cf->layer) return 0;
        return cf->view.count > 0 &&
               hunmin_buffered_preedit_candidate_shown_count(cf->layer) > 0;
    }
    return 0;
}

void hunmin_candidate_frontend_begin_rows(hunmin_candidate_frontend *cf,
                                          hunmin_candidate_owner owner) {
    if (!cf) return;
    hunmin_candidate_view_begin(&cf->view, owner);
}

int hunmin_candidate_frontend_add_row(hunmin_candidate_frontend *cf, const char *text,
                                      const char *detail, int candidate_index, int consumed) {
    if (!cf) return 0;
    return hunmin_candidate_view_add(&cf->view, text, detail, candidate_index, consumed);
}

void hunmin_candidate_frontend_set_cursor(hunmin_candidate_frontend *cf, int cursor) {
    if (cf) hunmin_candidate_view_set_cursor(&cf->view, cursor);
}

void hunmin_candidate_frontend_notify_window(hunmin_candidate_frontend *cf, int open) {
    if (cf) notify_window(cf, open);
}

int hunmin_candidate_frontend_fill_suggest_rows(hunmin_candidate_frontend *cf,
                                                hunmin_ctx *ctx, int n, int fallback_kind) {
    if (!cf || !ctx || n <= 0) return 0;
    hunmin_candidate_view_begin(&cf->view, HUNMIN_CANDIDATE_OWNER_HANJA);
    int kept = 0;
    for (int i = 0; i < n; i++) {
        const char *t = hunmin_suggest_text(ctx, i);
        if (!t || !*t) continue;
        const char *d = hunmin_suggest_detail(ctx, i);
        if ((!d || !*d) && fallback_kind) d = hunmin_suggest_kind(ctx, i);
        if (!hunmin_candidate_view_add(&cf->view, t, d, i,
                                       hunmin_suggest_consumed(ctx, i))) {
            view_clear_notify(cf);
            return 0;
        }
        ++kept;
    }
    if (kept == 0) {
        view_clear_notify(cf);
        return 0;
    }
    return kept;
}

void hunmin_candidate_frontend_hide_view(hunmin_candidate_frontend *cf) {
    if (!cf) return;
    if (cf->view.count > 0 || cf->view.owner != HUNMIN_CANDIDATE_OWNER_NONE)
        view_clear_notify(cf);
}

void hunmin_candidate_frontend_clear_view(hunmin_candidate_frontend *cf) {
    if (cf) view_clear_notify(cf);
}

static void discard_pending_language(hunmin_candidate_frontend *cf) {
    if (cf) cf->pending_language = -1;
}

static void clear_local_state(hunmin_candidate_frontend *cf) {
    if (!cf) return;
    frontend_mixed_invalidate(cf);
    round_clear(cf);
    discard_pending_language(cf);
    view_clear_notify(cf);
}

void hunmin_candidate_frontend_clear_local(hunmin_candidate_frontend *cf) {
    clear_local_state(cf);
}

void hunmin_candidate_frontend_suspend(hunmin_candidate_frontend *cf, int suspended) {
    if (!cf) return;
    frontend_mixed_invalidate(cf);
    cf->suspended = suspended ? 1 : 0;
    if (cf->suspended) discard_pending_language(cf);
    if (cf->layer) hunmin_buffered_preedit_candidate_suspend(cf->layer, cf->suspended);
    if (cf->suspended && cf->view.owner == HUNMIN_CANDIDATE_OWNER_FE24)
        view_clear_notify(cf);
}

static void cancel_active_hanja(hunmin_candidate_frontend *cf) {
    if (!cf) return;
    if (cf->host.hanja_is_conversion_active &&
        cf->host.hanja_is_conversion_active(cf->host.user) &&
        cf->host.hanja_close)
        cf->host.hanja_close(cf->host.user);
    if (cf->host.hanja_reset_metadata)
        cf->host.hanja_reset_metadata(cf->host.user);
}

void hunmin_candidate_frontend_reset_local(hunmin_candidate_frontend *cf) {
    if (!cf) return;
    cancel_active_hanja(cf);
    clear_local_state(cf);
    cf->suspended = 0;
    if (cf->layer) hunmin_buffered_preedit_candidate_suspend(cf->layer, 0);
}

void hunmin_candidate_frontend_layer_rebuild(hunmin_candidate_frontend *cf) {
    if (!cf || !cf->layer) return;
    frontend_mixed_invalidate(cf);
    if (cf->view.owner == HUNMIN_CANDIDATE_OWNER_HANJA) {
        hunmin_candidate_frontend_suspend(cf, 0);
        view_clear_notify(cf);
        return;
    }
    if (cf->round.open) {
        const char *observed = hunmin_buffered_preedit_candidate_typed_word(cf->layer);
        record_round_boundary(cf, observed);
    }
    view_clear_notify(cf);
    trigger_ingest(cf);
}

void hunmin_candidate_frontend_after_feed_reason(hunmin_candidate_frontend *cf,
                                                 const char *observed_final_word,
                                                 int word_ended, int mode_changed,
                                                 int reason) {
    if (!cf) return;
    frontend_mixed_invalidate(cf);
    discard_pending_language(cf);
    if (!cf->enabled) {
        if (cf->view.owner == HUNMIN_CANDIDATE_OWNER_FE24) view_clear_notify(cf);
        round_clear(cf);
        return;
    }
    if (mode_changed) {
        record_settle_all(cf, HUNMIN_SUGGESTION_OUTCOME_MODE_SWITCHED);
    } else if (cf->round.open) {
        record_round_boundary(cf, observed_final_word);
    }
    if (word_ended || mode_changed) trigger_ingest(cf);
    if (word_ended || !observed_final_word || !*observed_final_word) {
        if (cf->view.owner == HUNMIN_CANDIDATE_OWNER_FE24) view_clear_notify(cf);
        return;
    }
    (void)hunmin_candidate_frontend_refresh_reason(cf, reason);
}

void hunmin_candidate_frontend_after_feed(hunmin_candidate_frontend *cf,
                                          const char *observed_final_word,
                                          int word_ended, int mode_changed) {
    hunmin_candidate_frontend_after_feed_reason(cf, observed_final_word, word_ended,
                                                mode_changed, HUNMIN_CANDIDATE_REFRESH_NORMAL);
}

void hunmin_candidate_frontend_dismiss(hunmin_candidate_frontend *cf,
                                       const char *observed_word) {
    if (!cf) return;
    frontend_mixed_invalidate(cf);
    discard_pending_language(cf);
    if (cf->round.open) record_round_boundary(cf, observed_word);
    view_clear_notify(cf);
    trigger_ingest(cf);
}

void hunmin_candidate_frontend_boundary(hunmin_candidate_frontend *cf,
                                        const char *observed_word) {
    hunmin_candidate_frontend_dismiss(cf, observed_word);
}

void hunmin_candidate_frontend_language_switched(hunmin_candidate_frontend *cf) {
    if (!cf) return;
    frontend_mixed_invalidate(cf);
    discard_pending_language(cf);
    record_settle_all(cf, HUNMIN_SUGGESTION_OUTCOME_MODE_SWITCHED);
    view_clear_notify(cf);
    trigger_ingest(cf);
}

void hunmin_candidate_frontend_focus_clear(hunmin_candidate_frontend *cf,
                                           const char *observed_word_or_null) {
    if (!cf) return;
    frontend_mixed_invalidate(cf);
    discard_pending_language(cf);
    if (cf->round.open) record_round_boundary(cf, observed_word_or_null);
    view_clear_notify(cf);
    if (cf->layer) hunmin_buffered_preedit_candidate_context_clear(cf->layer);
    cf->suspended = 0;
    if (cf->layer) hunmin_buffered_preedit_candidate_suspend(cf->layer, 0);
    trigger_ingest(cf);
}

static int select_fe24_engine(hunmin_candidate_frontend *cf, int engine_idx,
                              int shown_rank) {
    hunmin_buffered_preedit *l = cf->layer;
    if (!l || engine_idx < 0) return 0;
    frontend_mixed_invalidate(cf);
    cf->pending_language = -1;
    hunmin_key_result out;
    memset(&out, 0, sizeof out);
    int ok = hunmin_buffered_preedit_candidate_choose_at(
        l, engine_idx, cf->view_generation, &out);
    if (!ok) {
        /* Failed/stale choose: the engine cleared any prior pending judgement
         * at entry; keep the pending round for normal boundary settlement. */
        discard_pending_language(cf);
        const char *observed = hunmin_buffered_preedit_candidate_typed_word(l);
        record_round_boundary(cf, observed);
        round_clear(cf);
        view_clear_notify(cf);
        return 0;
    }
    /* Immediate drain once: the engine holds no choose-origin judgement
     * across another key. It is applied only after delivery + kept settlement. */
    int judged = hunmin_buffered_preedit_take_judgement(l);
    if (judged >= 0) cf->pending_language = judged;
    if (out.commit && *out.commit) {
        char *shown = precompose_dup(out.commit);
        if (shown) {
            if (cf->host.deliver) cf->host.deliver(cf->host.user, shown);
            free(shown);
        }
    }
#ifdef HUNMIN_SUGGESTION_RECORD
    uint64_t event_us = now_us();
#else
    uint64_t event_us = 0;
#endif
    record_select(cf, shown_rank, event_us);
    trigger_ingest(cf);
    view_clear_notify(cf);
    int pending = cf->pending_language;
    cf->pending_language = -1;
    if (pending >= 0 && pending != hunmin_buffered_preedit_language(l) &&
        cf->host.apply_language) {
        (void)cf->host.apply_language(cf->host.user, pending);
    }
    return 1;
}

static int select_fe24_row(hunmin_candidate_frontend *cf, int row) {
    if (!cf || row < 0 || row >= cf->view.count) return 0;
    int idx = hunmin_candidate_view_candidate_index(&cf->view, row);
    if (idx < 0) idx = row;
    return select_fe24_engine(cf, idx, row);
}

int hunmin_candidate_frontend_select_row(hunmin_candidate_frontend *cf, int row) {
    if (!cf) return 0;
    if (cf->view.owner == HUNMIN_CANDIDATE_OWNER_FE24)
        return select_fe24_row(cf, row);
    if (cf->view.owner == HUNMIN_CANDIDATE_OWNER_HANJA) {
        if (row < 0 || row >= cf->view.count) return 0;
        int r = cf->host.hanja_commit_row
                    ? cf->host.hanja_commit_row(cf->host.user, row) : -1;
        if (r == 0) {
            hunmin_candidate_frontend_suspend(cf, 0);
            view_clear_notify(cf);
            return 1;
        }
        if (r > 0) {
            if (cf->view.owner == HUNMIN_CANDIDATE_OWNER_NONE && cf->view.count > 0)
                cf->view.owner = HUNMIN_CANDIDATE_OWNER_HANJA;
            if (cf->view.count > 0) {
                notify_window(cf, 1);
                return 1;
            }
            hunmin_candidate_frontend_suspend(cf, 0);
            view_clear_notify(cf);
            return 1;
        }
        return 0;
    }
    return 0;
}

int hunmin_candidate_frontend_handle_select_key(hunmin_candidate_frontend *cf) {
    if (!cf || cf->view.owner != HUNMIN_CANDIDATE_OWNER_FE24 ||
        cf->view.count <= 0)
        return 0;
    int row = cf->view.cursor;
    if (row < 0 || row >= cf->view.count) row = 0;
    int r = select_fe24_row(cf, row);
    return r ? 1 : 0;
}

int hunmin_candidate_frontend_handle_select_key_event(hunmin_candidate_frontend *cf,
                                                      const hunmin_key_event *ev) {
    if (!cf || !ev || !cf->layer ||
        cf->view.owner != HUNMIN_CANDIDATE_OWNER_FE24 || cf->view.count <= 0)
        return 0;
    uint64_t cur = hunmin_buffered_preedit_candidate_list_generation(cf->layer);
    if (cf->view_generation == 0 || cur != cf->view_generation) return 0;
    int shown_rank = -1;
    int engine_idx = hunmin_buffered_preedit_candidate_select_target(cf->layer, ev,
                                                                     &shown_rank);
    if (engine_idx == -2) {
        /* Configured selection key: cursor row semantics. */
        return hunmin_candidate_frontend_handle_select_key(cf);
    }
    if (engine_idx < 0) return 0;
    if (shown_rank < 0 || shown_rank >= cf->view.count) return 0;
    int r = select_fe24_engine(cf, engine_idx, shown_rank);
    return r ? 1 : 0;
}

int hunmin_candidate_frontend_handle_candidate_key(hunmin_candidate_frontend *cf,
                                                   const hunmin_key_event *ev) {
    if (!cf || !ev) return 0;
    if (cf->view.owner == HUNMIN_CANDIDATE_OWNER_HANJA) {
        if (cf->view.count <= 0) return 0;
        const int page = cf->host.page_size > 0 ? cf->host.page_size : 10;
        switch (ev->id) {
        case HUNMIN_KEY_ESCAPE:
            if (cf->host.hanja_is_conversion_active &&
                cf->host.hanja_is_conversion_active(cf->host.user)) {
                if (cf->host.hanja_finish) cf->host.hanja_finish(cf->host.user);
            } else {
                if (cf->host.hanja_close) cf->host.hanja_close(cf->host.user);
            }
            hunmin_candidate_frontend_suspend(cf, 0);
            view_clear_notify(cf);
            return 1;
        case HUNMIN_KEY_ENTER:
            (void)hunmin_candidate_frontend_select_row(cf, cf->view.cursor);
            return 1;
        case HUNMIN_KEY_UP:
            cf->view.cursor = (cf->view.cursor + cf->view.count - 1) % cf->view.count;
            notify_cursor(cf);
            return 1;
        case HUNMIN_KEY_DOWN:
            cf->view.cursor = (cf->view.cursor + 1) % cf->view.count;
            notify_cursor(cf);
            return 1;
        case HUNMIN_KEY_PAGE_UP: {
            int target = cf->view.cursor - page;
            cf->view.cursor = target > 0 ? target : 0;
            notify_cursor(cf);
            return 1;
        }
        case HUNMIN_KEY_PAGE_DOWN: {
            int target = cf->view.cursor + page;
            int last = cf->view.count > 0 ? cf->view.count - 1 : 0;
            cf->view.cursor = target < last ? target : last;
            notify_cursor(cf);
            return 1;
        }
        case HUNMIN_KEY_LEFT:
        case HUNMIN_KEY_RIGHT:
            if (cf->host.hanja_step) {
                int dir = ev->id == HUNMIN_KEY_LEFT ? -1 : 1;
                if (cf->host.hanja_step(cf->host.user, dir) && cf->view.count > 0)
                    notify_window(cf, 1);
            }
            return 1;
        default:
            return 1;
        }
    }
    if (cf->view.owner == HUNMIN_CANDIDATE_OWNER_FE24) {
        if (cf->view.count <= 0) return 0;
        const int page = cf->host.page_size > 0 ? cf->host.page_size : 10;
        switch (ev->id) {
        case HUNMIN_KEY_ENTER:
            return hunmin_candidate_frontend_select_row(cf, cf->view.cursor) ? 1 : 2;
        case HUNMIN_KEY_ESCAPE: {
            const char *observed = cf->layer
                ? hunmin_buffered_preedit_candidate_typed_word(cf->layer) : NULL;
            hunmin_candidate_frontend_dismiss(cf, observed);
            return 1;
        }
        case HUNMIN_KEY_UP:
            cf->view.cursor = (cf->view.cursor + cf->view.count - 1) % cf->view.count;
            notify_cursor(cf);
            return 1;
        case HUNMIN_KEY_DOWN:
            cf->view.cursor = (cf->view.cursor + 1) % cf->view.count;
            notify_cursor(cf);
            return 1;
        case HUNMIN_KEY_PAGE_UP: {
            int target = cf->view.cursor - page;
            cf->view.cursor = target > 0 ? target : 0;
            notify_cursor(cf);
            return 1;
        }
        case HUNMIN_KEY_PAGE_DOWN: {
            int target = cf->view.cursor + page;
            int last = cf->view.count > 0 ? cf->view.count - 1 : 0;
            cf->view.cursor = target < last ? target : last;
            notify_cursor(cf);
            return 1;
        }
        case HUNMIN_KEY_LEFT:
        case HUNMIN_KEY_RIGHT: {
            const char *observed = cf->layer
                ? hunmin_buffered_preedit_candidate_typed_word(cf->layer) : NULL;
            hunmin_candidate_frontend_dismiss(cf, observed);
            return 0; /* declined to the client (design §3.4/§3.2) */
        }
        default:
            return 1;
        }
    }
    return 0;
}

int hunmin_candidate_frontend_toggle_hanja(hunmin_candidate_frontend *cf) {
    if (!cf) return 0;
    if (cf->view.owner == HUNMIN_CANDIDATE_OWNER_HANJA && cf->view.count > 0) {
        /* The Hanja key during a conversion cancels every round in one gesture
         * (FE21); with no round chosen it only closes. */
        if (cf->host.hanja_close) cf->host.hanja_close(cf->host.user);
        hunmin_candidate_frontend_suspend(cf, 0);
        view_clear_notify(cf);
        return 1;
    }
    int fe24_open = cf->view.owner == HUNMIN_CANDIDATE_OWNER_FE24 &&
                    cf->view.count > 0;
    if (fe24_open) {
        const char *observed = cf->layer
            ? hunmin_buffered_preedit_candidate_typed_word(cf->layer) : NULL;
        hunmin_candidate_frontend_dismiss(cf, observed);
    }
    hunmin_candidate_frontend_suspend(cf, 1);
    int opened = cf->host.hanja_open && cf->host.hanja_open(cf->host.user);
    if (opened) {
        if (cf->view.owner == HUNMIN_CANDIDATE_OWNER_NONE && cf->view.count > 0)
            cf->view.owner = HUNMIN_CANDIDATE_OWNER_HANJA;
        if (cf->view.count > 0) {
            notify_window(cf, 1);
            return 1;
        }
        hunmin_candidate_frontend_suspend(cf, 0);
        return fe24_open ? 1 : 0;
    }
    hunmin_candidate_frontend_suspend(cf, 0);
    /* A failed open while FE24 was open is the close gesture: consumed, FE24
     * stays closed and refresh resumes on the next key. */
    return fe24_open ? 1 : 0;
}

/* One non-secure enabled Hangul text key for the FE25 key-recency queue. No
 * key/file I/O: lookup only, using the digest prepared at bind/layout change. */
void hunmin_candidate_frontend_live_key(hunmin_candidate_frontend *cf,
                                        uint32_t key_base) {
#if defined(HUNMIN_SUGGESTION_RECORD) && defined(HUNMIN_SUGGESTION_ENGINE_SINK)
    if (!cf || !cf->layer || !key_base) return;
    if (!hunmin_suggestion_frontend_enabled() ||
        hunmin_suggestion_frontend_is_secure())
        return;
    if (hunmin_buffered_preedit_language(cf->layer) != HUNMIN_LANGUAGE_HANGUL)
        return;
    hunmin_suggestion_ingest_state *h = hunmin_suggestion_frontend_ingest_handle();
    if (!h) return;
    const char *layout = hunmin_buffered_preedit_layout_id(cf->layer);
    if (!layout || !*layout) return;
    (void)hunmin_suggestion_ingest_live_key(h, layout,
                                            (uint16_t)(key_base & 0x7fu));
#else
    (void)cf;
    (void)key_base;
#endif
}

int hunmin_candidate_process_set_opt_in(int stored_opt_in) {
#ifdef HUNMIN_SUGGESTION_RECORD
    int new_eff = hunmin_suggestion_frontend_effective(stored_opt_in);
    int was = hunmin_suggestion_frontend_enabled();
    if (was && !new_eff) {
        hunmin_suggestion_session *sess = hunmin_suggestion_frontend_session();
        for (hunmin_candidate_frontend *cf = g_frontends; cf; cf = cf->next) {
            frontend_mixed_invalidate(cf);
            if (cf->round.open && cf->layer && sess) {
                const char *observed =
                    hunmin_buffered_preedit_candidate_typed_word(cf->layer);
                (void)hunmin_suggestion_round_boundary_at_v2_owner(
                    sess, cf->record_owner, cf->round.sid, observed, now_us());
            }
            round_clear(cf);
            if (cf->view.owner == HUNMIN_CANDIDATE_OWNER_FE24)
                view_clear_notify(cf);
            if (cf->layer)
                hunmin_buffered_preedit_candidate_context_clear(cf->layer);
        }
    }
    int eff = hunmin_suggestion_frontend_set_opt_in(stored_opt_in);
#if defined(HUNMIN_SUGGESTION_ENGINE_SINK)
    for (hunmin_candidate_frontend *cf = g_frontends; cf; cf = cf->next) {
        cf->attached_layer = NULL;
        cf->engine_synced = 0;
        cf->layouts_prepared = 0;
        if (!eff) continue;
        sync_suggestion_engine(cf);
    }
#endif
    return eff;
#else
    (void)stored_opt_in;
    return 0;
#endif
}

int hunmin_candidate_process_reset(void) {
    for (hunmin_candidate_frontend *cf = g_frontends; cf; cf = cf->next) {
        cancel_active_hanja(cf);
        hunmin_candidate_frontend_reset_local(cf);
        if (cf->layer)
            hunmin_buffered_preedit_candidate_context_clear(cf->layer);
#if defined(HUNMIN_SUGGESTION_RECORD) && defined(HUNMIN_SUGGESTION_ENGINE_SINK)
        cf->attached_layer = NULL;
        cf->engine_synced = 0;
        cf->layouts_prepared = 0;
#endif
    }
#ifdef HUNMIN_SUGGESTION_RECORD
    return hunmin_suggestion_frontend_reset();
#else
    return 0;
#endif
}

int hunmin_candidate_process_reset_files_only(void) {
#ifdef HUNMIN_SUGGESTION_RECORD
    return hunmin_suggestion_frontend_reset_files_only();
#else
    return 0;
#endif
}

int hunmin_candidate_process_live_count(void) {
    int n = 0;
    for (hunmin_candidate_frontend *cf = g_frontends; cf; cf = cf->next) ++n;
    return n;
}

int hunmin_candidate_process_handle_reset_nonce(uint32_t nonce, int startup) {
#ifdef HUNMIN_SUGGESTION_RECORD
    if (startup) {
        if (!g_reset_nonce_init) {
            g_reset_nonce = nonce;
            g_reset_nonce_init = 1;
        }
        return 0;
    }
    if (!g_reset_nonce_init) {
        g_reset_nonce = nonce;
        g_reset_nonce_init = 1;
        return 0;
    }
    if (nonce == g_reset_nonce) return 0;
    g_reset_nonce = nonce;
    (void)hunmin_candidate_process_reset();
    return 1;
#else
    (void)nonce;
    (void)startup;
    return 0;
#endif
}
