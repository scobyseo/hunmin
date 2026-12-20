/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */
#include "settings.h"

#include <gio/gio.h>
#include <glib.h>
#include <string.h>

#include "hunmin_state.h"
#include "settings_private.h"

int hunmin_ibus_settings_apply(hunmin_ibus_settings *s, struct hunmin_state *state) {
    if (!s || !s->gs || !state) return 0;
    return hunmin_ibus_store_apply(s, state);
}

bool hunmin_ibus_settings_offer_record(const hunmin_ibus_settings *s) {
    return s && s->offer_record;
}

guint32 hunmin_ibus_settings_offer_reset_nonce(const hunmin_ibus_settings *s) {
    return s ? s->offer_reset_nonce : 0;
}

IBusHotkeyProfile *hunmin_ibus_settings_keys(const hunmin_ibus_settings *s) {
    return s ? s->keys : NULL;
}

bool hunmin_ibus_settings_is_language_key(const hunmin_ibus_settings *s, guint keyval,
                                          guint state) {
    if (!s || !s->keys || keyval == 0) return false;
    /* IBus's matcher ignores LOCK and MOD5 (measured 2026-11-22): Caps Lock
     * therefore cannot break a binding, and AltGr cannot distinguish one. */
    return ibus_hotkey_profile_lookup_hotkey(s->keys, keyval, state) != 0;
}

const char *hunmin_ibus_settings_rejected(const hunmin_ibus_settings *s) {
    return (s && s->rejected) ? s->rejected : "";
}

int hunmin_ibus_settings_rejected_count(const hunmin_ibus_settings *s) {
    return s ? s->rejected_count : 0;
}

static void on_changed(GSettings *gs, const gchar *key, gpointer data) {
    (void)gs;
    (void)key; /* every row is re-read by apply(); no per-key dispatch to keep in step */
    hunmin_ibus_settings *s = data;
    if (s->changed) s->changed(s->changed_user);
}

void hunmin_ibus_settings_watch(hunmin_ibus_settings *s, void (*changed)(void *user),
                                void *user) {
    if (!s || !s->gs || !changed) return;
    s->changed = changed;
    s->changed_user = user;
    if (s->changed_id) return; /* one connection, however many times it is watched */
    s->changed_id = g_signal_connect(s->gs, "changed", G_CALLBACK(on_changed), s);
}