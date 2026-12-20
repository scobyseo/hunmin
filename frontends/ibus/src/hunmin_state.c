/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */
#define _POSIX_C_SOURCE 200809L

#include "hunmin_state.h"

#include "candidate_frontend.h"
#include "trace/trace.h"

#include <stdlib.h>
#include <string.h>

struct hunmin_state {
    hunmin_ctx *ctx;
    hunmin_buffered_preedit *layer;

    char *hangul_id; /* owned; what the caller asked for */
    char *latin_id;  /* owned or NULL */
    int policy;      /* HUNMIN_COMMIT_*, the policy layer was built with */
    int caps;
    int autoswitch_want; /* what the frontend asked for; re-applied per layer */
    int autoswitch_held; /* what the engine accepted (B3 can refuse ON) */
    int judged_pending;
    int judged_language;

    hunmin_state_sink sink;

    /* Shared candidate view/frontend (owner, rows, cursor, FE24/FE25 glue). */
    hunmin_candidate_frontend *cand;
    int cand_enabled;
    int cand_max;
    int cand_min_margin;
    int cand_offer_record;
    /* FE22 reverse selection metadata stays adapter-owned. */
    int cand_reverse;
    char *selection_text; /* FE22: owned UTF-8 selection */
    int selection_offset;
    unsigned int selection_nchars;

    /* FE21 conversion session (issue #303): the core owns the split. */
    hunmin_conversion *conv;

    /* The preedit as this frontend shows it (precomposed syllables). */
    char *preedit_conv;
};

/* ------------------------------------------------------------------ helpers */

static char *dup_or_empty(const char *s) {
    if (!s) s = "";
    size_t n = strlen(s) + 1; char *p = malloc(n);
    if (p) memcpy(p, s, n);
    return p;
}

static char *precompose_dup(const char *text) {
    if (!text) return NULL;
    size_t n = strlen(text) + 1;
    char *buf = malloc(n);
    if (!buf) return NULL;
    if (hunmin_text_precompose(text, buf, n) < 0) {
        free(buf);
        return NULL;
    }
    return buf;
}

static void emit_commit(hunmin_state *s, const char *text) {
    if (!text || !*text) return;
    if (s->sink.commit) {
        char *shown = precompose_dup(text);
        s->sink.commit(s->sink.user, shown ? shown : text);
        free(shown);
    }
}

static const char *current_display(const hunmin_state *s) {
    if (s->conv && hunmin_conversion_active(s->conv)) return hunmin_conversion_display(s->conv);
    return s->layer ? hunmin_buffered_preedit_display(s->layer) : "";
}

static void emit_preedit(hunmin_state *s) {
    const char *raw = current_display(s);
    if (!raw) raw = "";
    char *shown = precompose_dup(raw);
    if (!shown) shown = dup_or_empty(raw);
    free(s->preedit_conv);
    s->preedit_conv = shown;
    if (!s->sink.preedit) return;
    if (!shown) shown = "";
    int chars = 0;
    for (const unsigned char *p = (const unsigned char *)shown; *p; ++p) if ((*p & 0xC0) != 0x80) ++chars;
    s->sink.preedit(s->sink.user, shown, chars);
}

static void candidates_notify(hunmin_state *s, int open) {
    if (s->sink.candidates) s->sink.candidates(s->sink.user, open);
}

/* Fill shared view rows from the Hanja/idiom suggestion table. */
static int hanja_fill_rows(hunmin_state *s, int n) {
    if (n <= 0) return 0;
    hunmin_candidate_frontend_begin_rows(s->cand, HUNMIN_CANDIDATE_OWNER_HANJA);
    int kept = 0;
    for (int i = 0; i < n; ++i) {
        const char *t = hunmin_suggest_text(s->ctx, i);
        if (!t || !*t) continue;
        if (!hunmin_candidate_frontend_add_row(
                s->cand, t, hunmin_suggest_detail(s->ctx, i), i,
                hunmin_suggest_consumed(s->ctx, i))) {
            hunmin_candidate_frontend_clear_view(s->cand);
            return 0;
        }
        ++kept;
    }
    if (kept == 0) {
        hunmin_candidate_frontend_clear_view(s->cand);
        return 0;
    }
    return kept;
}

/* Deliver what the conversion ended with, reset the layer, keep window close
 * to the shared view caller. */
static void deliver_conversion(hunmin_state *s) {
    const char *shown = hunmin_conversion_display(s->conv);
    if (s->layer) hunmin_buffered_preedit_reset(s->layer);
    if (shown && *shown) emit_commit(s, shown);
    s->cand_reverse = 0;
}

static void finish_conversion(hunmin_state *s) {
    if (!s || !s->conv || !hunmin_conversion_active(s->conv)) return;
    hunmin_conversion_finish(s->conv); deliver_conversion(s);
}

static void layer_free(hunmin_state *s) {
    if (!s->layer) return;
    hunmin_buffered_preedit_free(s->layer); s->layer = NULL;
}

static bool ensure_layer(hunmin_state *s);

/* Shared host callbacks. */
static void host_deliver(void *user, const char *text) {
    emit_commit((hunmin_state *)user, text);
}

static void host_window_changed(void *user, int open) {
    hunmin_state *s = (hunmin_state *)user;
    candidates_notify(s, open);
    emit_preedit(s);
}

static int host_hanja_active(void *user) {
    hunmin_state *s = (hunmin_state *)user;
    return s->conv && hunmin_conversion_active(s->conv);
}

static void host_hanja_close(void *user) {
    hunmin_state *s = (hunmin_state *)user;
    if (s->conv) hunmin_conversion_cancel(s->conv);
    s->cand_reverse = 0;
}

static void host_hanja_finish(void *user) {
    finish_conversion((hunmin_state *)user);
}

static int host_hanja_step(void *user, int direction) {
    hunmin_state *s = (hunmin_state *)user;
    const int n = hunmin_suggest_step(s->ctx, direction);
    if (n > 0 && hanja_fill_rows(s, n) > 0) return 1;
    return 0;
}

static int host_hanja_commit_row(void *user, int row) {
    hunmin_state *s = (hunmin_state *)user;
    const hunmin_candidate_view *v = hunmin_candidate_frontend_view(s->cand);
    const int count = hunmin_candidate_view_count(v);
    if (row < 0 || row >= count) return -1;
    char *chosen = dup_or_empty(hunmin_candidate_view_text(v, row));
    if (!chosen) return -1;
    if (s->cand_reverse) {
        const int offset = s->selection_offset;
        const unsigned int nchars = s->selection_nchars;
        s->cand_reverse = 0;
        free(s->selection_text); s->selection_text = NULL;
        s->selection_offset = 0; s->selection_nchars = 0;
        if (s->sink.delete_surrounding) s->sink.delete_surrounding(s->sink.user, offset, nchars);
        emit_commit(s, chosen);
        free(chosen);
        return 0;
    }
    const int consumed = hunmin_candidate_view_consumed(v, row);
    const int n = hunmin_conversion_select(s->conv, chosen, consumed);
    free(chosen);
    if (n < 0) return -1;
    if (n == 0) { deliver_conversion(s); return 0; }
    if (hanja_fill_rows(s, n) > 0) return 1;
    return 0;
}

static int host_hanja_open(void *user) {
    hunmin_state *s = (hunmin_state *)user;
    if (!ensure_layer(s)) return 0;
    const char *raw = hunmin_buffered_preedit_display(s->layer);
    const int reverse = (!raw || !*raw);
    char *shown = reverse ? NULL : precompose_dup(raw);
    const char *lookup = reverse ? s->selection_text : (shown ? shown : raw);
    if (!lookup || !*lookup ||
        (reverse && (s->selection_nchars == 0 || !s->sink.delete_surrounding))) {
        free(shown);
        return 0;
    }
    const int n = reverse ? hunmin_suggest_reverse(s->ctx, lookup)
                          : hunmin_conversion_begin(s->conv, lookup);
    free(shown);
    if (n <= 0) return 0;
    if (hanja_fill_rows(s, n) == 0) {
        if (!reverse) hunmin_conversion_cancel(s->conv);
        return 0;
    }
    s->cand_reverse = reverse;
    return 1;
}

/* Build the layer, or keep the live one. A rebuild delivers the old word first. */
static bool ensure_layer(hunmin_state *s) {
    if (!s->ctx) return false;
    if (s->layer) {
        if (hunmin_buffered_preedit_commit_policy(s->layer) == s->policy) return true;
        finish_conversion(s);
        hunmin_candidate_frontend_suspend(s->cand, 0);
        char *observed = dup_or_empty(hunmin_buffered_preedit_candidate_typed_word(s->layer));
        hunmin_candidate_frontend_boundary(s->cand, observed);
        free(observed);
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
    if (!hunmin_buffered_preedit_get_option(s->layer, "autoswitch", &s->autoswitch_held))
        s->autoswitch_held = 0;
    hunmin_candidate_frontend_bind_layer(s->cand, s->layer);
    hunmin_candidate_frontend_set_latin_layout(s->cand, s->latin_id ? s->latin_id : "");
    hunmin_candidate_frontend_configure(s->cand, s->cand_enabled, s->cand_max,
                                       s->cand_min_margin, s->cand_offer_record);
    (void)hunmin_candidate_frontend_prepare(s->cand);
    return true;
}

/* ------------------------------------------------------------------- public */

hunmin_state *hunmin_state_new(const char *const *dirs, int ndirs) {
    hunmin_state *s = calloc(1, sizeof *s);
    if (!s) return NULL;
    s->ctx = hunmin_ctx_new(dirs, ndirs);
    if (!s->ctx || !(s->conv = hunmin_conversion_new(s->ctx))) {
        hunmin_state_free(s);
        return NULL;
    }
    s->hangul_id = dup_or_empty("dubeolsik");
    s->latin_id = dup_or_empty("us-qwerty");
    s->policy = HUNMIN_COMMIT_AT_BOUNDARY;
    if (!s->hangul_id || !s->latin_id) {
        hunmin_state_free(s);
        return NULL;
    }
    hunmin_candidate_host host;
    memset(&host, 0, sizeof host);
    host.user = s;
    host.deliver = host_deliver;
    host.window_changed = host_window_changed;
    host.hanja_is_conversion_active = host_hanja_active;
    host.hanja_commit_row = host_hanja_commit_row;
    host.hanja_step = host_hanja_step;
    host.hanja_finish = host_hanja_finish;
    host.hanja_close = host_hanja_close;
    host.hanja_open = host_hanja_open;
    host.page_size = 9;
    s->cand = hunmin_candidate_frontend_new("ibus", &host);
    if (!s->cand) {
        hunmin_state_free(s);
        return NULL;
    }
    s->cand_enabled = 1;
    s->cand_max = 1;
    s->cand_min_margin = 0;
    s->cand_offer_record = 0;
    hunmin_candidate_frontend_configure(s->cand, s->cand_enabled, s->cand_max,
                                       s->cand_min_margin, s->cand_offer_record);
    return s;
}

void hunmin_state_free(hunmin_state *s) {
    if (!s) return;
    hunmin_candidate_frontend_free(s->cand); s->cand = NULL;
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
    if (sink) s->sink = *sink;
    else memset(&s->sink, 0, sizeof s->sink);
}

void hunmin_state_set_candidate_options(hunmin_state *s, int enabled, int max,
                                        int min_margin_milli, int offer_record) {
    if (!s) return;
    if (max < 1) max = 1;
    if (max > 8) max = 8;
    if (min_margin_milli < 0) min_margin_milli = 0;
    s->cand_enabled = enabled ? 1 : 0;
    s->cand_max = max;
    s->cand_min_margin = min_margin_milli;
    s->cand_offer_record = offer_record ? 1 : 0;
    hunmin_candidate_frontend_configure(s->cand, s->cand_enabled, s->cand_max,
                                       s->cand_min_margin, s->cand_offer_record);
}

bool hunmin_state_prepare_candidates(hunmin_state *s) {
    if (!s || !s->ctx) return false;
    int ok = hunmin_candidate_warm_probe(s->ctx, s->hangul_id, s->latin_id,
                                         s->cand_max, s->cand_min_margin);
    if (s->layer && hunmin_candidate_frontend_prepare(s->cand)) ok = 1;
    return ok != 0;
}

bool hunmin_state_set_layouts(hunmin_state *s, const char *hangul_id, const char *latin_id) {
    if (!s || !hangul_id || !*hangul_id) return false;
    char *h = dup_or_empty(hangul_id);
    char *l = dup_or_empty(latin_id ? latin_id : (s->latin_id ? s->latin_id : ""));
    if (!h) {
        free(l);
        return false;
    }
    if (s->layer) {
        finish_conversion(s);
        hunmin_candidate_frontend_suspend(s->cand, 0);
        char *observed = dup_or_empty(hunmin_buffered_preedit_candidate_typed_word(s->layer));
        hunmin_candidate_frontend_boundary(s->cand, observed);
        free(observed);
        emit_commit(s, hunmin_buffered_preedit_commit_word(s->layer));
        layer_free(s);
    } else {
        hunmin_candidate_frontend_clear_view(s->cand);
    }
    free(s->hangul_id);
    free(s->latin_id);
    s->hangul_id = h;
    s->latin_id = l;
    const bool ok = ensure_layer(s);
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
    hunmin_candidate_frontend_suspend(s->cand, 0);
    char *observed = dup_or_empty(hunmin_buffered_preedit_candidate_typed_word(s->layer));
    hunmin_candidate_frontend_boundary(s->cand, observed);
    free(observed);
    emit_commit(s, hunmin_buffered_preedit_commit_word(s->layer));
    layer_free(s);
    const bool ok = ensure_layer(s);
    emit_preedit(s);
    return ok;
}

int hunmin_state_commit_policy(const hunmin_state *s) { return s ? s->policy : 0; }

int hunmin_state_set_language(hunmin_state *s, int language) {
    if (!s) return language == HUNMIN_LANGUAGE_LATIN ? HUNMIN_LANGUAGE_LATIN
                                                     : HUNMIN_LANGUAGE_HANGUL;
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
    emit_commit(s, out.commit);
    emit_preedit(s);
    return hunmin_buffered_preedit_language(s->layer);
}

int hunmin_state_set_autoswitch(hunmin_state *s, int want) {
    if (!s) return want ? 1 : 0;
    s->autoswitch_want = want ? 1 : 0;
    if (!ensure_layer(s)) return 0;
    hunmin_buffered_preedit_set_option(s->layer, "autoswitch", s->autoswitch_want);
    s->autoswitch_held = s->autoswitch_want;
    if (!hunmin_buffered_preedit_get_option(s->layer, "autoswitch", &s->autoswitch_held))
        s->autoswitch_held = 0;
    return s->autoswitch_held;
}

bool hunmin_state_get_autoswitch(const hunmin_state *s, int *out) {
    if (!s || !s->layer) return false;
    return hunmin_buffered_preedit_get_option(s->layer, "autoswitch", out);
}

bool hunmin_state_autoswitch_data_present(const hunmin_state *s) {
    return s && s->ctx && hunmin_ctx_autoswitch_data_present(s->ctx);
}

void hunmin_state_set_caps(hunmin_state *s, int on) {
    if (!s) return;
    s->caps = on ? 1 : 0;
    if (s->layer) hunmin_buffered_preedit_set_option(s->layer, "caps", s->caps);
}

static void apply_judgement(hunmin_state *s, char **switched_out) {
    *switched_out = NULL;
    if (!s->layer) return;
    const int judged = hunmin_buffered_preedit_take_judgement(s->layer);
    if (judged < 0) return;
    HUNMIN_TRACE_JUDGED(judged);
    s->judged_pending = 1;
    s->judged_language = judged;
    if (judged == hunmin_buffered_preedit_language(s->layer)) return;
    hunmin_key_result out = {0};
    if (!hunmin_buffered_preedit_toggle_language(s->layer, &out)) return;
    *switched_out = dup_or_empty(out.commit);
}

int hunmin_state_key(hunmin_state *s, const hunmin_key_event *ev) {
    if (!s || !ev) return 0;
    if (!ensure_layer(s)) return 0;
    const hunmin_key_event *use = ev;
    hunmin_key_action action = hunmin_buffered_preedit_classify(s->layer, use);
    if (action == HUNMIN_KEY_CANDIDATE_SELECT) {
        if (hunmin_candidate_frontend_handle_select_key(s->cand)) {
            emit_preedit(s);
            return 1;
        }
        hunmin_key_event reclassified = *ev;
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
        const int toggled = hunmin_buffered_preedit_toggle_language(s->layer, &out);
        emit_commit(s, out.commit); emit_preedit(s);
        return toggled;
    }
    if (action == HUNMIN_KEY_CANDIDATE)
        return hunmin_candidate_frontend_handle_candidate_key(s->cand, use);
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
    const int lang_before = hunmin_buffered_preedit_language(s->layer);
    hunmin_buffered_preedit_set_option(s->layer, "caps", s->caps);
    hunmin_key_result out = {0};
    const int used = hunmin_buffered_preedit_process_key(s->layer, use->base, use->shift, &out) != 0;
    char *delivered = dup_or_empty(out.commit), *switched = NULL;
    apply_judgement(s, &switched);
    if (delivered && *delivered) emit_commit(s, delivered);
    if (switched && *switched) emit_commit(s, switched);
    const char *tw = hunmin_buffered_preedit_candidate_typed_word(s->layer);
    const int word_ended = (!tw || !*tw);
    const char *observed = word_ended ? (delivered && *delivered ? delivered : "") : tw;
    const int lang_after = hunmin_buffered_preedit_language(s->layer);
    hunmin_candidate_frontend_after_feed(s->cand, observed, word_ended,
                                         lang_after != lang_before);
    free(delivered); free(switched);
    emit_preedit(s);
    return used;
}

int hunmin_state_toggle_candidates(hunmin_state *s) {
    if (!s) return 0;
    return hunmin_candidate_frontend_toggle_hanja(s->cand);
}

void hunmin_state_flush(hunmin_state *s) {
    if (!s || !s->layer) return;
    if (hunmin_conversion_active(s->conv)) finish_conversion(s);
    char *raw = dup_or_empty(hunmin_buffered_preedit_commit_word(s->layer));
    hunmin_candidate_frontend_focus_clear(s->cand, raw);
    emit_commit(s, raw);
    free(raw);
    emit_preedit(s);
}

void hunmin_state_reset(hunmin_state *s) {
    if (!s) return;
    hunmin_candidate_frontend_reset_local(s->cand);
    if (s->layer) hunmin_buffered_preedit_reset(s->layer);
    emit_preedit(s);
}

int hunmin_state_candidates_open(const hunmin_state *s) {
    return s && hunmin_candidate_frontend_candidates_open(s->cand);
}

int hunmin_state_candidate_commit(hunmin_state *s, int i) {
    if (!s) return 0;
    return hunmin_candidate_frontend_select_row(s->cand, i);
}

int hunmin_state_candidate_count(const hunmin_state *s) {
    return s ? hunmin_candidate_view_count(hunmin_candidate_frontend_view(s->cand)) : 0;
}

const char *hunmin_state_candidate_text(const hunmin_state *s, int i) {
    return hunmin_candidate_view_text(
        s ? hunmin_candidate_frontend_view(s->cand) : NULL, i);
}

const char *hunmin_state_candidate_detail(const hunmin_state *s, int i) {
    return hunmin_candidate_view_detail(
        s ? hunmin_candidate_frontend_view(s->cand) : NULL, i);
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
