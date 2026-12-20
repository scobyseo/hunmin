/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * offer_hook.c - per-process hook shared by TSF, fcitx5 and IBus.
 */
#include "offer_hook.h"

#include <stdlib.h>
#include <string.h>

static hunmin_offer_session *g_session;
static int g_secure;

static void ensure_session(void) {
    if (g_session) return;
    const char *flag = getenv("HUNMIN_OFFER_ENABLED");
    int enabled = flag && *flag && strcmp(flag, "0") != 0;
    char dir[2048];
    dir[0] = '\0';
    if (enabled) {
        if (hunmin_offer_default_dir(dir, sizeof dir) != 0) enabled = 0;
    }
    g_session = hunmin_offer_session_new(enabled ? dir : NULL, enabled);
    g_secure = 0;
}

void hunmin_offer_frontend_set_secure(int secure) {
    ensure_session();
    if (!g_session) return;
    int want = secure ? 1 : 0;
    if (want == g_secure) return;
    if (want) {
        hunmin_offer_session_enter_secure(g_session, NULL);
    } else {
        hunmin_offer_session_leave_secure(g_session);
    }
    g_secure = want;
}

void hunmin_offer_frontend_shutdown(void) {
    if (!g_session) return;
    hunmin_offer_ingest(g_session, NULL);
    hunmin_offer_session_free(g_session);
    g_session = NULL;
    g_secure = 0;
}

hunmin_offer_session *hunmin_offer_frontend_session(void) {
    ensure_session();
    return g_session;
}
