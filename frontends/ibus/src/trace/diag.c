/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * diag.c - issue #342 read-only IBus diagnostic property, compiled only into
 * the opt-in HUNMIN_TRACE engine (not into the trace-file writer test).
 */
#include "trace.h"

#include "../hunmin_state.h"
#include <hunmin.h>
#include <ibus.h>
/* Issue #342 diagnostic surface: compact read-only property labels that a host
 * unable to export the personal key log can read from the panel. Opt-in with
 * HUNMIN_TRACE; the shipped engine carries none of this. */
static IBusProperty *g_diag_prop;
static gboolean g_diag_first_key_pending;

void hunmin_ibus_trace_engine_init(void *engine, void *prop_list) {
    (void)engine;
    g_diag_prop = ibus_property_new("hunmin-diag", PROP_TYPE_NORMAL,
        ibus_text_new_from_string("mode=hangul judged=0"), NULL,
        ibus_text_new_from_string("issue-342-diagnostic"), TRUE, TRUE,
        PROP_STATE_UNCHECKED, NULL);
    g_object_ref_sink(g_diag_prop);
    ibus_prop_list_append((IBusPropList *)prop_list, g_diag_prop);
}

void hunmin_ibus_trace_engine_dispose(void) {
    g_clear_object(&g_diag_prop);
    g_diag_first_key_pending = FALSE;
}

void hunmin_ibus_trace_focus_in(void *engine, void *state) {
    hunmin_state *s = (hunmin_state *)state;
    int judged_language = -1;
    const bool judged = hunmin_state_take_judged_boundary(s, &judged_language);
    const int mode = hunmin_state_language(s);
    g_diag_first_key_pending = TRUE;
    gchar *diag = g_strdup_printf(
        "mode=%s judged=%d judged_language=%s first_key=-",
        mode == HUNMIN_LANGUAGE_LATIN ? "latin" : "hangul",
        judged ? 1 : 0,
        judged_language < 0 ? "none" :
            (judged_language == HUNMIN_LANGUAGE_LATIN ? "latin" : "hangul"));
    if (g_diag_prop) {
        ibus_property_set_label(g_diag_prop, ibus_text_new_from_string(diag));
        ibus_engine_update_property((IBusEngine *)engine, g_diag_prop);
    }
    g_free(diag);
}

void hunmin_ibus_trace_first_key(void *engine, void *state, const hunmin_key_event *ev,
                                 int used) {
    if (!g_diag_first_key_pending || !used || ev->language_key) return;
    g_diag_first_key_pending = FALSE;
    hunmin_state *s = (hunmin_state *)state;
    const int after = hunmin_state_language(s);
    gchar *diag = g_strdup_printf(
        "first_key=base%d-id%d-used%d-after%s-preedit=%s",
        ev->base, ev->id, used,
        after == HUNMIN_LANGUAGE_LATIN ? "latin" : "hangul",
        hunmin_state_preedit(s));
    if (g_diag_prop) {
        ibus_property_set_label(g_diag_prop, ibus_text_new_from_string(diag));
        ibus_engine_update_property((IBusEngine *)engine, g_diag_prop);
    }
    g_free(diag);
}

void hunmin_ibus_trace_declined(unsigned int keyval, unsigned int state) {
    const hunmin_key_event ev = { .base = keyval, .id = HUNMIN_KEY_TEXT };
    HUNMIN_TRACE_MODE(-1); /* no state change follows a declined key */
    HUNMIN_TRACE_EVENT(&ev, 0, keyval, (state & IBUS_RELEASE_MASK) != 0);
}
