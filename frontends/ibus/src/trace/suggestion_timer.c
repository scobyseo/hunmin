/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * suggestion_timer.c - IBus GLib event-loop 15 s timer calling the hook tick.
 */
#include "suggestion_timer.h"

#include "../../../common/suggestion/suggestion_hook.h"

#include <glib.h>

static guint g_timer_id;

static gboolean suggestion_timer_tick(gpointer user) {
    (void)user;
    hunmin_suggestion_frontend_timer_tick();
    return G_SOURCE_CONTINUE;
}

void hunmin_ibus_suggestion_timer_sync(int active) {
    if (active && g_timer_id == 0) {
        g_timer_id = g_timeout_add(HUNMIN_SUGGESTION_FRONTEND_TIMER_MS,
                                   suggestion_timer_tick, NULL);
    } else if (!active && g_timer_id != 0) {
        g_source_remove(g_timer_id);
        g_timer_id = 0;
    }
}
