/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * candidate_frontend.c - shared frontend glue for FE24/FE25 on fcitx5 and IBus
 * (docs/DESIGN-LINUX-CANDIDATE.md revision 3, issue #462).
 */
#include "candidate_frontend.h"
#include "candidate_confidence.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef HUNMIN_SUGGESTION_RECORD
#include "suggestion.h"
#include "suggestion_hook.h"
#include "../session/hunmin_session.h"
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
    char *latin_layout;
    int enabled;
    int max_rows;
    int min_margin_milli;
    int suspended;
    candidate_round round;
    struct hunmin_candidate_frontend *next;
};

static hunmin_candidate_frontend *g_frontends;

#ifdef HUNMIN_SUGGESTION_RECORD
static uint64_t g_round_sid;
static uint32_t g_reset_nonce;
static int g_reset_nonce_init;

static uint64_t next_sid(void) {
    g_round_sid++;
    if (g_round_sid == 0) g_round_sid = 1;
    return g_round_sid;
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

static int finite_double(double x) {
    return x == x && x <= 1e308 && x >= -1e308;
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

static int build_suggestion_inputs(hunmin_candidate_frontend *cf, int n,
                              hunmin_suggestion_input in[CANDIDATE_FE24_MAX],
                              uint64_t sid, uint64_t wall_ms, uint64_t suggestion_us,
                              uint64_t lat_us) {
    hunmin_buffered_preedit *l = cf->layer;
    if (!l || n < 1 || n > CANDIDATE_FE24_MAX) return 0;
    const char *mv = hunmin_buffered_preedit_candidate_model_version(l);
    const char *lay = hunmin_buffered_preedit_layout_id(l);
    if (!schema_allowed(mv, 48) || !schema_allowed(lay, 31)) return 0;
    const char *llay = cf->latin_layout;
    if (llay && (!*llay || !schema_allowed(llay, 31))) llay = NULL;
    const char *typed = hunmin_buffered_preedit_candidate_typed_word(l);
    if (!typed) typed = "";
    const char *fe = cf->frontend_id[0] ? cf->frontend_id : "fcitx5";
    const unsigned list_guard = hunmin_buffered_preedit_candidate_list_guard(l);
    const int surface = 0; /* physical on Linux */
    for (int i = 0; i < n; i++) {
        const char *text = hunmin_buffered_preedit_candidate_text(l, i);
        const char *kind = hunmin_buffered_preedit_candidate_kind(l, i);
        const char *engine_cause = hunmin_buffered_preedit_candidate_cause(l, i);
        if (!text || !*text || !kind) return 0;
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

        hunmin_suggestion_input *x = &in[i];
        memset(x, 0, sizeof *x);
        x->sid = sid;
        x->wt = wall_ms;
        x->t = suggestion_us / 1000ull;
        x->lat = lat_us;
        x->mv = mv;
        x->sf = "physical";
        x->fe = fe;
        x->lay = lay;
        x->llay = llay;
        x->mode = "hangul";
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
        x->fm = 0x0001u | 0x0004u | 0x0008u;
        x->fq = round_i32_sat(fq * 1e6);
        x->cx = round_i32_sat(cx * 1e6);
        x->ec = round_u32_sat(ec * 1000.0);
        x->sc = round_i32_sat(sc * 1e6);
        x->mr = 0xFFFFFFFFu;
        x->kf = 0;
        x->kr = 0xFFFFFFFFu;
        x->rk = (uint8_t)i;
        x->on = (uint8_t)n;
        x->shown = 1;
        x->suggested_word = text;
        x->typed_word = typed;
    }
    return 1;
}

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
    /* Validate every row before any write: a malformed round is fail-closed
     * (settle the old round, write nothing for the new one). */
    hunmin_suggestion_input in[CANDIDATE_FE24_MAX];
    if (!build_suggestion_inputs(cf, n, in, sid, wall_ms, suggestion_us, lat_us)) {
        if (cf->round.open) {
            const char *observed = hunmin_buffered_preedit_candidate_typed_word(cf->layer);
            (void)hunmin_suggestion_session_round_boundary_at(sess, observed, suggestion_us);
            round_clear(cf);
        }
        return;
    }
    /* Defensive: an open old round must be settled before a new sid is
     * written; after_feed already did this through the event's observed word. */
    if (cf->round.open) {
        const char *observed = hunmin_buffered_preedit_candidate_typed_word(cf->layer);
        (void)hunmin_suggestion_session_round_boundary_at(sess, observed, suggestion_us);
        round_clear(cf);
    }
    cf->round.seq[0] = 0;
    cf->round.nseq = 0;
    int failed = 0;
    for (int i = 0; i < n; i++) {
        hunmin_suggestion_write_result res;
        int rc = hunmin_suggestion_write_at(sess, &in[i], suggestion_us, wall_ms, &res);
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
                (void)hunmin_suggestion_settle(sess, cf->round.seq[i],
                                               HUNMIN_SUGGESTION_OUTCOME_UNKNOWN, dt,
                                               UINT64_MAX, NULL);
    }
    round_clear(cf);
}

static void record_round_boundary(hunmin_candidate_frontend *cf, const char *observed) {
    if (!cf->round.open) return;
    hunmin_suggestion_session *sess = hunmin_suggestion_frontend_session();
    if (sess)
        (void)hunmin_suggestion_session_round_boundary_at(sess, observed, now_us());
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
            (void)hunmin_suggestion_settle(sess, cf->round.seq[i], outcome, dt,
                                           UINT64_MAX, NULL);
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
        int rc = hunmin_suggestion_select_at(sess, seq, dt, event_us);
        if (rc == 0)
            (void)hunmin_suggestion_settle(sess, seq, HUNMIN_SUGGESTION_OUTCOME_KEPT,
                                           dt, UINT64_MAX, NULL);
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

static void apply_options(hunmin_candidate_frontend *cf) {
    hunmin_buffered_preedit *l = cf->layer;
    if (!l) return;
    hunmin_buffered_preedit_set_option(l, "candidate_surface", 0);
    hunmin_buffered_preedit_set_option(l, "candidate_max", cf->max_rows);
    hunmin_buffered_preedit_set_option(l, "candidate_min_margin_milli",
                                       cf->min_margin_milli);
    hunmin_buffered_preedit_set_option(l, "candidate_guard_dist0", 1);
    hunmin_buffered_preedit_set_option(l, "candidate_guard_suppress_valid", 0);
    hunmin_buffered_preedit_set_option(l, "candidate_edit_radius", 1);
    hunmin_buffered_preedit_set_option(l, "candidate_select_key", 0);
    hunmin_buffered_preedit_set_option(l, "candidate_select_shift", 0);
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
    /* #308 trial provisional default (not a ruling): show two candidates. */
    cf->max_rows = 2;
    cf->min_margin_milli = 0;
    cf->next = g_frontends;
    g_frontends = cf;
    return cf;
}

void hunmin_candidate_frontend_free(hunmin_candidate_frontend *cf) {
    if (!cf) return;
    hunmin_candidate_frontend **pp = &g_frontends;
    while (*pp) {
        if (*pp == cf) {
            *pp = cf->next;
            break;
        }
        pp = &(*pp)->next;
    }
    hunmin_candidate_view_clear(&cf->view);
    record_settle_all(cf, HUNMIN_SUGGESTION_OUTCOME_UNKNOWN);
    free(cf->latin_layout);
    free(cf);
}

void hunmin_candidate_frontend_bind_layer(hunmin_candidate_frontend *cf,
                                          hunmin_buffered_preedit *layer) {
    if (!cf) return;
    cf->layer = layer;
    cf->suspended = 0;
    if (layer) apply_options(cf);
}

hunmin_buffered_preedit *hunmin_candidate_frontend_layer(const hunmin_candidate_frontend *cf) {
    return cf ? cf->layer : NULL;
}

void hunmin_candidate_frontend_set_latin_layout(hunmin_candidate_frontend *cf,
                                                const char *latin_layout) {
    if (!cf) return;
    free(cf->latin_layout);
    cf->latin_layout = NULL;
    if (latin_layout && *latin_layout) {
        size_t n = strlen(latin_layout) + 1;
        cf->latin_layout = (char *)malloc(n);
        if (cf->latin_layout) memcpy(cf->latin_layout, latin_layout, n);
    }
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
    int options_changed = old_max != max || old_margin != min_margin_milli;
    if (!cf->enabled || (old_enabled && options_changed)) {
        if (cf->view.owner == HUNMIN_CANDIDATE_OWNER_FE24) {
            const char *observed = cf->layer
                ? hunmin_buffered_preedit_candidate_typed_word(cf->layer) : NULL;
            record_round_boundary(cf, observed);
            view_clear_notify(cf);
        }
        if (!cf->enabled) {
            round_clear(cf);
            if (cf->view.owner == HUNMIN_CANDIDATE_OWNER_FE24) view_clear_notify(cf);
        }
    }
    if (cf->layer) apply_options(cf);
}

int hunmin_candidate_frontend_enabled(const hunmin_candidate_frontend *cf) {
    return cf ? cf->enabled : 0;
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
    hunmin_buffered_preedit_set_option(l, "candidate_max", max);
    hunmin_buffered_preedit_set_option(l, "candidate_min_margin_milli", min_margin_milli);
    hunmin_buffered_preedit_set_option(l, "candidate_guard_dist0", 1);
    hunmin_buffered_preedit_set_option(l, "candidate_guard_suppress_valid", 0);
    hunmin_buffered_preedit_set_option(l, "candidate_edit_radius", 1);
    int ok = hunmin_buffered_preedit_candidate_prepare(l);
    hunmin_buffered_preedit_free(l);
    return ok;
}

int hunmin_candidate_frontend_prepare(hunmin_candidate_frontend *cf) {
    if (!cf || !cf->layer || !cf->enabled) return 0;
    apply_options(cf);
    return hunmin_buffered_preedit_candidate_prepare(cf->layer);
}

int hunmin_candidate_frontend_refresh(hunmin_candidate_frontend *cf) {
    if (!cf || !cf->layer || !cf->enabled) return 0;
    if (cf->view.owner == HUNMIN_CANDIDATE_OWNER_HANJA) return 0;
    if (cf->suspended) return 0;
#ifdef HUNMIN_SUGGESTION_RECORD
    uint64_t t0 = now_us();
#endif
    int n = hunmin_buffered_preedit_candidate_refresh(cf->layer);
#ifdef HUNMIN_SUGGESTION_RECORD
    uint64_t t1 = now_us();
    uint64_t lat_us = t1 >= t0 ? (t1 - t0) : 0;
#else
    uint64_t lat_us = 0;
#endif
    if (n <= 0) {
        if (cf->view.owner == HUNMIN_CANDIDATE_OWNER_FE24) view_clear_notify(cf);
        return 0;
    }
    if (n > CANDIDATE_FE24_MAX) n = CANDIDATE_FE24_MAX;
    double scores[CANDIDATE_FE24_MAX];
    for (int i = 0; i < n; i++)
        scores[i] = hunmin_buffered_preedit_candidate_score(cf->layer, i);
    int pct[CANDIDATE_FE24_MAX];
    const int have_pct = hunmin_candidate_relative_confidence(scores, n, pct);
    hunmin_candidate_view_begin(&cf->view, HUNMIN_CANDIDATE_OWNER_FE24);
    for (int i = 0; i < n; i++) {
        const char *raw = hunmin_buffered_preedit_candidate_text(cf->layer, i);
        char *shown = precompose_dup(raw);
        char detail[8] = "";
        if (have_pct)
            snprintf(detail, sizeof detail, "%d%%", pct[i]);
        int ok = shown && hunmin_candidate_view_add(&cf->view, shown, detail, i, 0);
        free(shown);
        if (!ok) {
            hunmin_candidate_view_clear(&cf->view);
            return 0;
        }
    }
    cf->view.cursor = 0;
    record_suggestion(cf, n, lat_us);
    notify_window(cf, 1);
    return n;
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
               hunmin_buffered_preedit_candidate_count(cf->layer) > 0;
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

static void clear_local_state(hunmin_candidate_frontend *cf) {
    if (!cf) return;
    round_clear(cf);
    view_clear_notify(cf);
}

void hunmin_candidate_frontend_clear_local(hunmin_candidate_frontend *cf) {
    clear_local_state(cf);
}

void hunmin_candidate_frontend_suspend(hunmin_candidate_frontend *cf, int suspended) {
    if (!cf) return;
    cf->suspended = suspended ? 1 : 0;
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
}

void hunmin_candidate_frontend_after_feed(hunmin_candidate_frontend *cf,
                                          const char *observed_final_word,
                                          int word_ended, int mode_changed) {
    if (!cf) return;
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
    if (word_ended || !observed_final_word || !*observed_final_word) {
        if (cf->view.owner == HUNMIN_CANDIDATE_OWNER_FE24) view_clear_notify(cf);
        return;
    }
    (void)hunmin_candidate_frontend_refresh(cf);
}

void hunmin_candidate_frontend_dismiss(hunmin_candidate_frontend *cf,
                                       const char *observed_word) {
    if (!cf) return;
    if (cf->round.open) record_round_boundary(cf, observed_word);
    view_clear_notify(cf);
}

void hunmin_candidate_frontend_boundary(hunmin_candidate_frontend *cf,
                                        const char *observed_word) {
    hunmin_candidate_frontend_dismiss(cf, observed_word);
}

void hunmin_candidate_frontend_language_switched(hunmin_candidate_frontend *cf) {
    if (!cf) return;
    record_settle_all(cf, HUNMIN_SUGGESTION_OUTCOME_MODE_SWITCHED);
    view_clear_notify(cf);
}

void hunmin_candidate_frontend_focus_clear(hunmin_candidate_frontend *cf,
                                           const char *observed_word_or_null) {
    if (!cf) return;
    if (cf->round.open) record_round_boundary(cf, observed_word_or_null);
    view_clear_notify(cf);
    if (cf->layer) hunmin_buffered_preedit_candidate_context_clear(cf->layer);
    cf->suspended = 0;
    if (cf->layer) hunmin_buffered_preedit_candidate_suspend(cf->layer, 0);
}

static int select_fe24_row(hunmin_candidate_frontend *cf, int row) {
    hunmin_buffered_preedit *l = cf->layer;
    if (!l || row < 0 || row >= cf->view.count) return 0;
    int idx = hunmin_candidate_view_candidate_index(&cf->view, row);
    if (idx < 0) idx = row;
    hunmin_key_result out;
    memset(&out, 0, sizeof out);
    int ok = hunmin_buffered_preedit_candidate_choose(l, idx, &out);
    if (!ok) {
        const char *observed = hunmin_buffered_preedit_candidate_typed_word(l);
        record_round_boundary(cf, observed);
        round_clear(cf);
        view_clear_notify(cf);
        return 0;
    }
#ifdef HUNMIN_SUGGESTION_RECORD
    uint64_t event_us = now_us();
#else
    uint64_t event_us = 0;
#endif
    record_select(cf, idx, event_us);
    if (out.commit && *out.commit) {
        char *shown = precompose_dup(out.commit);
        if (shown) {
            if (cf->host.deliver) cf->host.deliver(cf->host.user, shown);
            free(shown);
        }
    }
    view_clear_notify(cf);
    return 1;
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

int hunmin_candidate_process_set_opt_in(int stored_opt_in) {
#ifdef HUNMIN_SUGGESTION_RECORD
    int new_eff = hunmin_suggestion_frontend_effective(stored_opt_in);
    int was = hunmin_suggestion_frontend_enabled();
    if (was && !new_eff) {
        hunmin_suggestion_session *sess = hunmin_suggestion_frontend_session();
        for (hunmin_candidate_frontend *cf = g_frontends; cf; cf = cf->next) {
            if (cf->round.open && cf->layer && sess) {
                const char *observed =
                    hunmin_buffered_preedit_candidate_typed_word(cf->layer);
                (void)hunmin_suggestion_session_round_boundary_at(sess, observed,
                                                                  now_us());
            }
            round_clear(cf);
            if (cf->view.owner == HUNMIN_CANDIDATE_OWNER_FE24)
                view_clear_notify(cf);
            if (cf->layer)
                hunmin_buffered_preedit_candidate_context_clear(cf->layer);
        }
    }
    hunmin_suggestion_frontend_set_opt_in(stored_opt_in);
    return hunmin_suggestion_frontend_enabled();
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
