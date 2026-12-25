/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */
#include "settings_private.h"

#include "hunmin_state.h"
#include "../../common/special/special_mod.h"
#include "../../common/candidate/candidate_select_keys.h"
#include "../../common/config/hunmin_config.h"

#include <gio/gio.h>
#include <glib.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define HUNMIN_SCHEMA_ID "org.freedesktop.ibus.engine.hunmin"

/* The daemon's own trigger list. §IBC-4's ruling: the language-key row removes
 * its keys from here, because a key in this list never reaches an engine. */
#define HUNMIN_DAEMON_SCHEMA_ID "org.freedesktop.ibus.general.hotkey"
#define HUNMIN_DAEMON_TRIGGER_KEY "trigger"
/* What we took, so we can put it back. */
#define HUNMIN_MANAGED_KEY "managed-triggers"

/* --------------------------------------------------------------- the grammar */

/* A term is exactly one '+' separated piece: comparing with strstr would also
 * reject a keysym that merely contains the word. */
static bool has_term(const char *entry, const char *want) {
    if (!entry || !*entry) return false;
    const char *p = entry;
    while (*p) {
        const char *end = strchr(p, '+');
        const size_t n = end ? (size_t)(end - p) : strlen(p);
        if (strlen(want) == n && strncmp(p, want, n) == 0) return true;
        if (!end) break;
        p = end + 1;
    }
    return false;
}

const char *hunmin_ibus_key_entry_reason(const char *entry) {
    if (!entry || !*entry) return "empty";
    /* IBus's own default trigger for the physical Han/Eng key is
     * "Alt+Release+Alt_R". The pattern parses, so nothing warns — but this
     * engine returns before classifying a release (hunmin_engine.c's
     * `state & IBUS_RELEASE_MASK` guard), so a stored Release entry is a
     * binding that can never fire. Measured 2026-11-22: parse ok, and it fires
     * only for an event this engine never classifies. */
    if (has_term(entry, "Release")) return "Release: this engine acts on key presses only";
    /* Measured 2026-11-22 against libibus 1.5.34 and 1.5.26 (identical
     * ibushotkey.h): "Meta+Hangul" makes ibushotkey.c reach an unimplemented
     * switch branch, which logs `IBUS-CRITICAL ... should not be reached` and
     * returns FALSE. Refused here so a stored value cannot put that in the
     * journal. */
    if (has_term(entry, "Meta")) return "Meta: IBus cannot express it as a modifier";
    return NULL;
}

const char *hunmin_ibus_stored_key_ok(const char *entry, bool *ok) {
    if (ok) *ok = false;
    const char *reason = hunmin_ibus_key_entry_reason(entry);
    if (reason) return reason;
    IBusHotkeyProfile *probe = ibus_hotkey_profile_new();
    if (!probe) return "no memory for a hotkey profile";
    const gboolean parsed =
        ibus_hotkey_profile_add_hotkey_from_string(probe, entry, g_quark_from_string(entry));
    g_object_unref(probe);
    if (!parsed) return "not an IBus hotkey: keysym or mod+keysym, names case-sensitive";
    if (ok) *ok = true;
    return NULL;
}

char *hunmin_ibus_key_entry_from_event(guint keyval, bool shift, bool control, bool alt,
                                       bool super, bool hyper) {
    if (keyval == 0) return NULL;
    char *base = g_strdup(ibus_keyval_name(keyval));
    if (!base) return NULL;
    /* Fixed order, so one chord has one spelling and a duplicate is a duplicate
     * rather than a second entry that matches the same event. */
    GString *out = g_string_new(NULL);
    if (control) g_string_append(out, "Control+");
    if (shift) g_string_append(out, "Shift+");
    if (alt) g_string_append(out, "Alt+");
    if (super) g_string_append(out, "Super+");
    if (hyper) g_string_append(out, "Hyper+");
    g_string_append(out, base);
    g_free(base);
    return g_string_free(out, FALSE);
}

/* ------------------------------------------------- the daemon's trigger list */

/* The keysym of an entry: IBus's grammar is `modifier+…+keysym`, so the last
 * '+' separated term is the key.
 *
 * Matching is by KEY, not by (modifiers, key): the daemon's entry for the
 * physical Han/Eng key on XKB `us` is `Alt+Release+Alt_R` while the row stores
 * `Alt_R` (measured, §IBC-1), so a modifier-exact match would leave that entry
 * in place and the row would name a key the engine never receives. The cost of
 * matching by key is that a daemon binding differing only in modifiers goes too;
 * it is recorded in managed-triggers and restored with the rest. */
static const char *entry_keysym(const char *entry) {
    if (!entry) return "";
    const char *last = strrchr(entry, '+');
    return last ? last + 1 : entry;
}

static bool keysym_owned(char **const keys, gsize n, const char *keysym) {
    for (gsize i = 0; i < n; ++i)
        if (g_strcmp0(entry_keysym(keys[i]), keysym) == 0) return true;
    return false;
}

static void write_if_changed(GSettings *gs, const char *key, GPtrArray *list) {
    char **cur = g_settings_get_strv(gs, key);
    const gsize ncur = cur ? g_strv_length(cur) : 0;
    gboolean differs = ncur != list->len;
    for (gsize i = 0; !differs && i < ncur; ++i)
        differs = g_strcmp0(cur[i], g_ptr_array_index(list, i)) != 0;
    /* Only what changed is written: every engine start runs this, and a write to
     * the daemon's schema is a write to the person's settings. */
    if (differs) {
        /* GPtrArray is not a GStrv. Supply the terminator g_settings_set_strv()
         * requires without depending on GLib 2.74's null-terminated array API. */
        const gchar **values = g_new0(const gchar *, list->len + 1);
        for (gsize i = 0; i < list->len; ++i)
            values[i] = g_ptr_array_index(list, i);
        g_settings_set_strv(gs, key, values);
        g_free(values);
    }
    g_strfreev(cur);
}

/* Give back what we took that is no longer ours, then take what is ours. Both
 * halves are idempotent, so an engine restart cannot accumulate removals. */
void hunmin_ibus_store_reconcile_triggers(hunmin_ibus_settings *s, char **const keys, gsize nkeys) {
    GSettingsSchemaSource *source = g_settings_schema_source_get_default();
    if (!source) return;
    GSettingsSchema *schema = g_settings_schema_source_lookup(source, HUNMIN_DAEMON_SCHEMA_ID, TRUE);
    if (!schema) return;
    const gboolean present = g_settings_schema_has_key(schema, HUNMIN_DAEMON_TRIGGER_KEY);
    g_settings_schema_unref(schema);
    if (!present) return;

    GSettings *daemon = g_settings_new(HUNMIN_DAEMON_SCHEMA_ID);
    if (!daemon) return;
    /* g_ptr_array_new_null_terminated() is GLib 2.74+, while the supported
     * Ubuntu 22.04 target ships GLib 2.72. */
    GPtrArray *trigger = g_ptr_array_new_with_free_func(g_free);
    GPtrArray *managed = g_ptr_array_new_with_free_func(g_free);
    char **v = g_settings_get_strv(daemon, HUNMIN_DAEMON_TRIGGER_KEY);
    for (gsize i = 0; v && v[i]; ++i) g_ptr_array_add(trigger, g_strdup(v[i]));
    g_strfreev(v);
    v = g_settings_get_strv(s->gs, HUNMIN_MANAGED_KEY);
    for (gsize i = 0; v && v[i]; ++i) g_ptr_array_add(managed, g_strdup(v[i]));
    g_strfreev(v);

    /* 1. Restore every recorded entry whose key is no longer ours. */
    for (guint i = 0; i < managed->len;) {
        const char *entry = g_ptr_array_index(managed, i);
        if (keysym_owned(keys, nkeys, entry_keysym(entry))) {
            ++i;
            continue;
        }
        gboolean known = FALSE;
        for (guint j = 0; j < trigger->len && !known; ++j)
            known = g_strcmp0(g_ptr_array_index(trigger, j), entry) == 0;
        if (!known) g_ptr_array_add(trigger, g_strdup(entry));
        g_ptr_array_remove_index(managed, i);
    }
    /* 2. Take every entry whose key is ours, recording it first. */
    for (guint i = 0; i < trigger->len;) {
        const char *entry = g_ptr_array_index(trigger, i);
        if (!keysym_owned(keys, nkeys, entry_keysym(entry))) {
            ++i;
            continue;
        }
        gboolean recorded = FALSE;
        for (guint j = 0; j < managed->len && !recorded; ++j)
            recorded = g_strcmp0(g_ptr_array_index(managed, j), entry) == 0;
        if (!recorded) g_ptr_array_add(managed, g_strdup(entry));
        g_ptr_array_remove_index(trigger, i);
    }

    write_if_changed(daemon, HUNMIN_DAEMON_TRIGGER_KEY, trigger);
    write_if_changed(s->gs, HUNMIN_MANAGED_KEY, managed);
    g_ptr_array_unref(trigger);
    g_ptr_array_unref(managed);
    g_object_unref(daemon);
}

/* ------------------------------------------------------------------ the store */

void hunmin_ibus_store_record_rejection(hunmin_ibus_settings *s, const char *entry) {
    ++s->rejected_count;
    if (!s->rejected) s->rejected = g_strdup(entry ? entry : "");
}

/* Compile the fifth row. Rejections are counted, not fatal: a user's mistyped
 * entry must cost that one binding, not the whole surface (the B3 shape — a
 * missing thing is a normal state, not an error). */
void hunmin_ibus_store_rebuild_keys(hunmin_ibus_settings *s, char **const entries, gsize n) {
    if (s->keys) {
        g_object_unref(s->keys);
        s->keys = NULL;
    }
    g_free(s->bare_keys);
    s->bare_keys = NULL;
    s->n_bare_keys = 0;
    IBusHotkeyProfile *profile = NULL;
    guint *bare = g_new0(guint, n ? n : 1);
    gsize nbare = 0;
    for (gsize i = 0; i < n; ++i) {
        bool ok = false;
        const char *reason = hunmin_ibus_stored_key_ok(entries[i], &ok);
        if (!ok) {
            hunmin_ibus_store_record_rejection(s, entries[i]);
            g_debug("hunmin: switch-keys entry `%s` dropped: %s", entries[i], reason);
            continue;
        }
        if (!profile) profile = ibus_hotkey_profile_new();
        if (!profile) break;
        ibus_hotkey_profile_add_hotkey_from_string(profile, entries[i],
                                                   g_quark_from_string(entries[i]));
        if (strchr(entries[i], '+') == NULL) {
            guint kv = ibus_keyval_from_name(entries[i]);
            if (kv != 0 && kv != IBUS_KEY_VoidSymbol) bare[nbare++] = kv;
        }
    }
    s->keys = profile;
    s->bare_keys = bare;
    s->n_bare_keys = nbare;
}

static void build_hanja_keys(hunmin_ibus_settings *s, char **entries, gsize n) {
    if (s->hanja_keys) {
        g_object_unref(s->hanja_keys);
        s->hanja_keys = NULL;
    }
    IBusHotkeyProfile *profile = NULL;
    for (gsize i = 0; i < n; ++i) {
        bool ok = false;
        const char *reason = hunmin_ibus_stored_key_ok(entries[i], &ok);
        if (!ok) {
            hunmin_ibus_store_record_rejection(s, entries[i]);
            g_debug("hunmin: hanja-keys entry `%s` dropped: %s", entries[i], reason);
            continue;
        }
        if (!profile) profile = ibus_hotkey_profile_new();
        if (!profile) break;
        ibus_hotkey_profile_add_hotkey_from_string(profile, entries[i],
                                                   g_quark_from_string(entries[i]));
    }
    s->hanja_keys = profile;
}

hunmin_ibus_settings *hunmin_ibus_settings_new(void) {
    GSettingsSchemaSource *source = g_settings_schema_source_get_default();
    if (!source) return NULL;
    GSettingsSchema *schema = g_settings_schema_source_lookup(source, HUNMIN_SCHEMA_ID, TRUE);
    if (!schema) return NULL;
    const gboolean installed = g_settings_schema_has_key(schema, "hangul-layout");
    g_settings_schema_unref(schema);
    if (!installed) return NULL;

    hunmin_ibus_settings *s = g_new0(hunmin_ibus_settings, 1);
    s->gs = g_settings_new(HUNMIN_SCHEMA_ID);
    if (!s->gs) {
        g_free(s);
        return NULL;
    }
    /* The key list is compiled here as well as in apply(): a caller that asks
     * for the profile before applying (the D2 translation cases do) gets the
     * stored rows, not an empty profile. */
    char **keys = g_settings_get_strv(s->gs, "switch-keys");
    hunmin_ibus_store_rebuild_keys(s, keys, keys ? g_strv_length(keys) : 0);
    g_strfreev(keys);
    /* Default hanja-keys compiled at open so the engine's first key check
     * has the store's list even before apply(). */
    char **hkeys = g_settings_get_strv(s->gs, "hanja-keys");
    build_hanja_keys(s, hkeys, hkeys ? g_strv_length(hkeys) : 0);
    g_strfreev(hkeys);
    return s;
}

void hunmin_ibus_settings_free(hunmin_ibus_settings *s) {
    if (!s) return;
    if (s->changed_id && s->gs) g_signal_handler_disconnect(s->gs, s->changed_id);
    if (s->keys) g_object_unref(s->keys);
    if (s->hanja_keys) g_object_unref(s->hanja_keys);
    g_free(s->bare_keys);
    g_clear_object(&s->gs);
    g_free(s->rejected);
    g_free(s);
}

/* The schema's default for a key, as a string. Used only where a stored value
 * was rejected, so a bad value cannot leave the engine on a layout it could not
 * load. Read from the schema rather than written here as a literal: a second
 * copy of "sin3-p2" is the drift this file exists to avoid. */
char *hunmin_ibus_store_default_string(hunmin_ibus_settings *s, const char *key) {
    if (!s || !s->gs) return NULL;
    GVariant *value = g_settings_get_default_value(s->gs, key);
    char *out = value ? g_variant_dup_string(value, NULL) : NULL;
    if (value) g_variant_unref(value);
    return out;
}


/* ------------------------------------------------------------ row apply */

/* The schema constrains this row to the two values; an unknown one reaches
 * here from a hand-edited dconf db, which is why the fallback exists. */
static const char *commit_unit_to_policy(const char *unit) {
    if (g_strcmp0(unit, "syllable") == 0) return "syllable";
    if (g_strcmp0(unit, "word") == 0) return "word";
    return NULL;
}

static void store_collect_conflict_keys(GSettings *gs, const char *key, int *keys,
                                        int *shifts, int *count) {
    char **v = g_settings_get_strv(gs, key);
    for (gsize i = 0; v && v[i] && *count < 32; ++i) {
        const char *entry = v[i];
        if (strstr(entry, "Control+") || strstr(entry, "Alt+") ||
            strstr(entry, "Super+") || strstr(entry, "Hyper+") ||
            strstr(entry, "Release") || strstr(entry, "Meta"))
            continue;
        const int shift = strstr(entry, "Shift+") != NULL ? 1 : 0;
        const char *last = strrchr(entry, '+');
        const char *base = last ? last + 1 : entry;
        int code = 0;
        if (base[0] == 'F' && base[1] >= '1' && base[1] <= '9') {
            char *end = NULL;
            long fn = strtol(base + 1, &end, 10);
            if (end && *end == '\0' && fn >= 1 && fn <= 12)
                code = HUNMIN_CANDIDATE_SELECT_NAMED_BASE +
                       (int)HUNMIN_KEY_F1 + (int)fn - 1;
        } else if (base[0] && !base[1]) {
            unsigned char ch = (unsigned char)base[0];
            if (ch >= 'A' && ch <= 'Z') code = ch + ('a' - 'A');
            else if (hunmin_candidate_select_is_printable_base(ch)) code = ch;
        }
        if (code) { keys[*count] = code; shifts[*count] = shift; ++(*count); }
    }
    g_strfreev(v);
}

static void store_fill_snapshot(GSettings *gs, struct hunmin_state *state,
                                const char *select_keys, hunmin_cfg_snapshot *snap) {
    static const char *h_ids[HUNMIN_CONFIG_MAX_LAYOUTS];
    static const char *l_ids[HUNMIN_CONFIG_MAX_LAYOUTS];
    int hn = 0, ln = 0;
    hunmin_ctx *ctx = hunmin_state_ctx(state);
    if (ctx) {
        const int n = hunmin_ctx_layout_count(ctx);
        for (int i = 0; i < n; ++i) {
            const char *id = hunmin_ctx_layout_id(ctx, i);
            const char *mode = hunmin_ctx_layout_mode(ctx, i);
            if (!id || !mode) continue;
            if (strcmp(mode, "hangul") == 0 && hn < HUNMIN_CONFIG_MAX_LAYOUTS)
                h_ids[hn++] = id;
            else if (strcmp(mode, "latin") == 0 && ln < HUNMIN_CONFIG_MAX_LAYOUTS)
                l_ids[ln++] = id;
        }
    }
    memset(snap, 0, sizeof *snap);
    snap->hangul_layouts = h_ids;
    snap->hangul_layout_count = hn;
    snap->latin_layouts = l_ids;
    snap->latin_layout_count = ln;
    snap->resolved_hangul = hunmin_state_hangul_layout_id(state);
    snap->resolved_latin = hunmin_state_latin_layout_id(state);
    snap->layout_data_missing = (ctx == NULL || hn == 0 || ln == 0) ? 1 : 0;
    snap->autoswitch_data_status = hunmin_state_autoswitch_data_status(state);
    snap->candidate_data_status = hunmin_state_candidate_data_status(
        state, "physical", snap->resolved_hangul);
    snap->candidate_surface_present = 1;
    snap->selection_key_surface = 1;
    snap->commit_syllable = hunmin_state_commit_policy(state) == HUNMIN_COMMIT_PER_SYLLABLE;
    snap->voice_capability = 0;
#ifdef HUNMIN_SUGGESTION_RECORD
    snap->record_build = 1;
#else
    snap->record_build = 0;
#endif
    snap->live_host_state_known = 1;
    snap->enforce_live_host = 0;
    snap->env_record_override = -1;
    const char *env = g_getenv("HUNMIN_SUGGESTION_ENABLED");
    if (env && *env) snap->env_record_override = strcmp(env, "0") == 0 ? 0 : 1;
    const char *as_env = g_getenv("HUNMIN_IBUS_AUTOSWITCH");
    if (as_env && *as_env) snap->env_autoswitch = strcmp(as_env, "0") == 0 ? 0 : 1;
    {
        static int hk[32], hs[32], lk[32], ls[32];
        int nhk = 0, nlk = 0, idx = -1;
        store_collect_conflict_keys(gs, "hanja-keys", hk, hs, &nhk);
        store_collect_conflict_keys(gs, "switch-keys", lk, ls, &nlk);
        if (select_keys && nhk > 0 &&
            hunmin_config_selection_keys_conflict(select_keys, hk, hs, nhk, &idx) >= 0) {
            snap->selection_key_conflict = 1;
            snap->selection_conflict_owner = "hanja_key";
        } else if (select_keys && nlk > 0 &&
                   hunmin_config_selection_keys_conflict(select_keys, lk, ls, nlk, &idx) >= 0) {
            snap->selection_key_conflict = 1;
            snap->selection_conflict_owner = "language_keys";
        }
    }
}

/* Statuses whose stored preference is preserved rather than rejected:
 * successful application, deliberate masking/clamping, and dependency states
 * where the row is unavailable on this host/data but the stored setting is
 * still valid. INVALID/REFUSED/STORE_FAILED are the rejection statuses. */
static bool store_eval_preserves(const hunmin_cfg_result *r) {
    return r->status == HUNMIN_CFG_STATUS_OK ||
           r->status == HUNMIN_CFG_STATUS_CLAMPED ||
           r->status == HUNMIN_CFG_STATUS_UNAVAILABLE ||
           r->status == HUNMIN_CFG_STATUS_UNKNOWN_HOST ||
           r->status == HUNMIN_CFG_STATUS_MASKED;
}

int hunmin_ibus_store_apply(hunmin_ibus_settings *s, struct hunmin_state *state) {
    if (!s || !s->gs || !state) return 0;
    g_free(s->rejected);
    s->rejected = NULL;
    s->rejected_count = 0;

    /* Layouts. A stored id that does not load is a rejection AND a fallback. */
    char *hangul = g_settings_get_string(s->gs, "hangul-layout");
    char *latin = g_settings_get_string(s->gs, "latin-layout");
    if (!hangul || !*hangul || !hunmin_state_set_layouts(state, hangul, latin)) {
        char *bad = g_strdup_printf("%s/%s", hangul ? hangul : "", latin ? latin : "");
        hunmin_ibus_store_record_rejection(s, bad);
        g_free(bad);
        char *h = hunmin_ibus_store_default_string(s, "hangul-layout");
        char *l = hunmin_ibus_store_default_string(s, "latin-layout");
        if (h && *h) hunmin_state_set_layouts(state, h, l);
        g_free(h);
        g_free(l);
    }
    g_free(hangul);
    g_free(latin);

    char *unit = g_settings_get_string(s->gs, "commit-unit");
    const char *policy = commit_unit_to_policy(unit);
    if (!policy) {
        hunmin_ibus_store_record_rejection(s, unit);
        char *fallback = hunmin_ibus_store_default_string(s, "commit-unit");
        policy = commit_unit_to_policy(fallback);
        g_free(fallback);
    }
    hunmin_state_set_commit_policy(state, g_strcmp0(policy, "syllable") == 0
                                              ? HUNMIN_COMMIT_PER_SYLLABLE
                                              : HUNMIN_COMMIT_AT_BOUNDARY);
    g_free(unit);

    hunmin_state_set_autoswitch(state, g_settings_get_boolean(s->gs, "autoswitch") ? 1 : 0);

    /* Shared snapshot for special modifiers and all candidate rows. */
    char *select_keys = g_settings_get_string(s->gs, "candidate-select-keys");
    hunmin_cfg_snapshot snap;
    store_fill_snapshot(s->gs, state, select_keys && *select_keys ? select_keys
                                                                  : HUNMIN_CANDIDATE_SELECT_KEYS_DEFAULT,
                        &snap);
    hunmin_cfg_result r;

    /* #498/FE26 MUST-FIX 1: special modifier rows go through the shared
     * evaluator too (VOICE unsupported on IBus; AUTOSWITCH unavailable under
     * syllable commit/data missing). Unavailable/invalid stored preferences
     * are preserved in GSettings but never applied as an active chord; only
     * accepted values reach the engine. */
    {
        char *auto_mod = g_settings_get_string(s->gs, "auto-switch-mod");
        char *voice_mod = g_settings_get_string(s->gs, "voice-mod");
        unsigned auto_bits = 0, voice_bits = 0;
        if (hunmin_config_evaluate(HUNMIN_CFG_OPT_SPECIAL_AUTOSWITCH_MOD, &snap, 0,
                                   auto_mod ? auto_mod : "", &r) &&
            (r.status == HUNMIN_CFG_STATUS_OK || r.status == HUNMIN_CFG_STATUS_CLAMPED)) {
            auto_bits = hunmin_special_mods_from_name(auto_mod);
        } else if (r.status == HUNMIN_CFG_STATUS_INVALID || r.status == HUNMIN_CFG_STATUS_REFUSED) {
            hunmin_ibus_store_record_rejection(s, auto_mod ? auto_mod : "");
        }
        /* IBus has no voice recorder, so the shared evaluator reports the VOICE
         * row UNAVAILABLE(host-unsupported). Keep the grammar validation in the
         * shared evaluator, but still bind a valid spelling onto the layer: the
         * state's special host refuses PERFORM while special_peek sees VOICE, so
         * the configured chord passes through instead of falling through to the
         * plain language toggle. An invalid spelling is still rejected. */
        hunmin_cfg_snapshot vsnap = snap;
        vsnap.voice_capability = 1; /* capability satisfied only for grammar check */
        if (hunmin_config_evaluate(HUNMIN_CFG_OPT_SPECIAL_VOICE_MOD, &vsnap, 0,
                                   voice_mod ? voice_mod : "", &r) &&
            (r.status == HUNMIN_CFG_STATUS_OK || r.status == HUNMIN_CFG_STATUS_CLAMPED)) {
            voice_bits = hunmin_special_mods_from_name(voice_mod);
        } else if (r.status == HUNMIN_CFG_STATUS_INVALID || r.status == HUNMIN_CFG_STATUS_REFUSED) {
            hunmin_ibus_store_record_rejection(s, voice_mod ? voice_mod : "");
        }
        hunmin_state_set_special_mods(state, auto_bits, voice_bits);
        g_free(auto_mod);
        g_free(voice_mod);
    }

    /* FE24/FE25 candidate rows through the shared evaluator + full canonical
     * option set once (#498/FE26 §5.4); no hard-coded overwrite. Stored
     * preferences are preserved when a prerequisite is unavailable; invalid
     * domain/grammar falls back/clamps and is reported. */
    hunmin_candidate_options cand;
    hunmin_candidate_options_defaults(&cand);
    /* candidate-enabled: host capability is independent of this preference.
     * Unavailable/unknown data preserves the stored preference; an owner
     * refusal still leaves the stored value untouched. */
    {
        int want = g_settings_get_boolean(s->gs, "candidate-enabled") ? 1 : 0;
        const int ev = hunmin_config_evaluate(HUNMIN_CFG_OPT_CANDIDATE_ENABLED, &snap,
                                              want, "", &r);
        if (ev && (r.status == HUNMIN_CFG_STATUS_OK || r.status == HUNMIN_CFG_STATUS_CLAMPED))
            cand.enabled = want;
        else
            cand.enabled = want; /* preserved stored preference; dependency row unavailable */
    }
    /* candidate-max = canonical candidate_shown_max (1..8). */
    {
        int want = g_settings_get_int(s->gs, "candidate-max");
        int clamped = hunmin_config_clamp_shown_max(want);
        if (clamped != want) {
            char msg[64];
            snprintf(msg, sizeof msg, "candidate-max:%d", want);
            hunmin_ibus_store_record_rejection(s, msg);
            g_settings_set_int(s->gs, "candidate-max", clamped);
        }
        const int ev = hunmin_config_evaluate(HUNMIN_CFG_OPT_CANDIDATE_SHOWN_MAX, &snap,
                                              clamped, "", &r);
        if (ev && (r.status == HUNMIN_CFG_STATUS_OK || r.status == HUNMIN_CFG_STATUS_CLAMPED))
            cand.shown_max = clamped;
        else
            cand.shown_max = clamped; /* preserved stored preference */
    }
    /* candidate-list-max: 0 absent sentinel, explicit 1..16. */
    {
        int want = g_settings_get_int(s->gs, "candidate-list-max");
        if (want != 0 && (want < 1 || want > 16)) {
            int fixed = want < 1 ? 0 : 16;
            char msg[64];
            snprintf(msg, sizeof msg, "candidate-list-max:%d", want);
            hunmin_ibus_store_record_rejection(s, msg);
            g_settings_set_int(s->gs, "candidate-list-max", fixed);
            want = fixed;
        }
        if (want > 0) {
            const int ev = hunmin_config_evaluate(HUNMIN_CFG_OPT_CANDIDATE_MAX, &snap,
                                                  want, "", &r);
            cand.has_list_max = ev &&
                (r.status == HUNMIN_CFG_STATUS_OK || r.status == HUNMIN_CFG_STATUS_CLAMPED)
                ? 1 : 0;
            cand.list_max = want;
        } else {
            cand.has_list_max = 0;
            cand.list_max = 0;
        }
    }
    {
        const int want = g_settings_get_boolean(s->gs, "candidate-show-exact") ? 1 : 0;
        const int ev = hunmin_config_evaluate(HUNMIN_CFG_OPT_CANDIDATE_SHOW_EXACT, &snap,
                                              want, "", &r);
        (void)ev;
        if (!store_eval_preserves(&r)) {
            hunmin_ibus_store_record_rejection(s, "candidate-show-exact");
        }
        cand.show_exact = want; /* preserved preference; evaluator guarded the write */
    }
    {
        int want = g_settings_get_int(s->gs, "candidate-min-margin-milli");
        if (want < 0) {
            char msg[64];
            snprintf(msg, sizeof msg, "candidate-min-margin-milli:%d", want);
            hunmin_ibus_store_record_rejection(s, msg);
            want = 0;
            g_settings_set_int(s->gs, "candidate-min-margin-milli", 0);
        }
        const int ev = hunmin_config_evaluate(HUNMIN_CFG_OPT_CANDIDATE_MIN_MARGIN_MILLI, &snap,
                                              want, "", &r);
        (void)ev;
        if (!store_eval_preserves(&r)) {
            hunmin_ibus_store_record_rejection(s, "candidate-min-margin-milli");
        }
        cand.min_margin_milli = want; /* preserved stored preference */
    }
    {
        const int want = g_settings_get_boolean(s->gs, "candidate-guard-dist0") ? 1 : 0;
        const int ev = hunmin_config_evaluate(HUNMIN_CFG_OPT_CANDIDATE_GUARD_DIST0, &snap,
                                              want, "", &r);
        (void)ev;
        if (!store_eval_preserves(&r)) {
            hunmin_ibus_store_record_rejection(s, "candidate-guard-dist0");
        }
        cand.guard_dist0 = want;
    }
    {
        const int want = g_settings_get_boolean(s->gs, "candidate-guard-suppress-valid") ? 1 : 0;
        const int ev = hunmin_config_evaluate(HUNMIN_CFG_OPT_CANDIDATE_GUARD_SUPPRESS_VALID, &snap,
                                              want, "", &r);
        (void)ev;
        if (!store_eval_preserves(&r)) {
            hunmin_ibus_store_record_rejection(s, "candidate-guard-suppress-valid");
        }
        cand.guard_suppress_valid = want;
    }
    {
        const int want = g_settings_get_boolean(s->gs, "candidate-edit-radius") ? 1 : 0;
        const int ev = hunmin_config_evaluate(HUNMIN_CFG_OPT_CANDIDATE_EDIT_RADIUS, &snap,
                                              want, "", &r);
        (void)ev;
        if (!store_eval_preserves(&r)) {
            hunmin_ibus_store_record_rejection(s, "candidate-edit-radius");
        }
        cand.edit_radius = want;
    }
    cand.surface = 0;
    s->suggestion_record =
        g_settings_get_boolean(s->gs, "suggestion-record") ? 1 : 0;
    s->suggestion_reset_nonce =
        g_settings_get_uint(s->gs, "suggestion-reset-nonce");
    cand.suggestion_record = s->suggestion_record;
    /* selection keys: shared codec + conflict owner answer. */
    {
        const char *text = select_keys ? select_keys : "";
        (void)hunmin_config_evaluate(HUNMIN_CFG_OPT_CANDIDATE_SELECT_KEYS, &snap,
                                     0, text, &r);
        if (r.status == HUNMIN_CFG_STATUS_INVALID ||
            r.status == HUNMIN_CFG_STATUS_STORE_FAILED) {
            hunmin_ibus_store_record_rejection(s, text);
            g_debug("hunmin: candidate-select-keys `%s` invalid; using default", text);
            cand.select_keys = HUNMIN_CANDIDATE_SELECT_KEYS_DEFAULT;
            (void)hunmin_state_set_candidate_select_keys(
                state, HUNMIN_CANDIDATE_SELECT_KEYS_DEFAULT);
        } else if (r.status == HUNMIN_CFG_STATUS_REFUSED &&
                   r.reason == HUNMIN_CFG_REASON_KEY_CONFLICT) {
            char msg[96];
            snprintf(msg, sizeof msg, "key-conflict(%s)",
                     r.detail[0] ? r.detail : "host-binding");
            hunmin_ibus_store_record_rejection(s, msg);
            g_debug("hunmin: candidate-select-keys conflict with %s; using default",
                    r.detail[0] ? r.detail : "host-binding");
            cand.select_keys = HUNMIN_CANDIDATE_SELECT_KEYS_DEFAULT;
            (void)hunmin_state_set_candidate_select_keys(
                state, HUNMIN_CANDIDATE_SELECT_KEYS_DEFAULT);
        } else if (!*text) {
            cand.select_keys = HUNMIN_CANDIDATE_SELECT_KEYS_DEFAULT;
            (void)hunmin_state_set_candidate_select_keys(
                state, HUNMIN_CANDIDATE_SELECT_KEYS_DEFAULT);
        } else if (store_eval_preserves(&r)) {
            /* Valid stored preference; preserved even when candidate data or
             * live-host state keeps it inactive for now. */
            cand.select_keys = text;
        } else {
            hunmin_ibus_store_record_rejection(s, text);
            cand.select_keys = HUNMIN_CANDIDATE_SELECT_KEYS_DEFAULT;
            (void)hunmin_state_set_candidate_select_keys(
                state, HUNMIN_CANDIDATE_SELECT_KEYS_DEFAULT);
        }
    }
    hunmin_state_set_candidate_full_options(state, &cand);
    g_free(select_keys);

    /* #498: autoswitch under syllable commit is masked to effective 0; the
     * stored value is normalised to the read-back so the store cannot claim ON. */
    {
        hunmin_ctx *ctx = hunmin_state_ctx(state);
        hunmin_cfg_snapshot snap = {0};
        snap.autoswitch_data_status = hunmin_state_autoswitch_data_status(state);
        snap.commit_syllable = hunmin_state_commit_policy(state) == HUNMIN_COMMIT_PER_SYLLABLE;
        snap.candidate_data_status = hunmin_state_candidate_data_status(
            state, "physical", hunmin_state_hangul_layout_id(state));
        snap.live_host_state_known = 1;
        snap.env_record_override = -1;
        snap.env_autoswitch = -1;
        (void)ctx;
        hunmin_cfg_result r;
        const int want = g_settings_get_boolean(s->gs, "autoswitch") ? 1 : 0;
        if (hunmin_config_evaluate(HUNMIN_CFG_OPT_AUTOSWITCH, &snap, want, "", &r) &&
            r.status == HUNMIN_CFG_STATUS_MASKED && r.effective_int == 0 &&
            want != 0) {
            g_settings_set_boolean(s->gs, "autoswitch", FALSE);
            hunmin_state_set_autoswitch(state, 0);
        }
    }

    /* #498: hanja-keys row (§6.3), same validator as switch-keys. */
    {
        char **hkeys = g_settings_get_strv(s->gs, "hanja-keys");
        build_hanja_keys(s, hkeys, hkeys ? g_strv_length(hkeys) : 0);
        g_strfreev(hkeys);
    }

    char **keys = g_settings_get_strv(s->gs, "switch-keys");
    const gsize nkeys = keys ? g_strv_length(keys) : 0;
    hunmin_ibus_store_rebuild_keys(s, keys, nkeys);
    hunmin_ibus_store_reconcile_triggers(s, keys, nkeys);
    g_strfreev(keys);

    return s->rejected_count;
}

/* ------------------------------------------------- settings public surface
 * The reader and engine-side application live here in the store rather than
 * in the counted adapter (design §2.1 step 2). */

int hunmin_ibus_settings_apply(hunmin_ibus_settings *s, struct hunmin_state *state) {
    return (s && s->gs && state) ? hunmin_ibus_store_apply(s, state) : 0;
}
bool hunmin_ibus_settings_suggestion_record(const hunmin_ibus_settings *s) {
    return s && s->suggestion_record;
}
guint32 hunmin_ibus_settings_suggestion_reset_nonce(const hunmin_ibus_settings *s) {
    return s ? s->suggestion_reset_nonce : 0;
}
guint32 hunmin_ibus_settings_current_suggestion_reset_nonce(
    const hunmin_ibus_settings *s) {
    if (!s || !s->gs) return 0;
    return g_settings_get_uint(s->gs, "suggestion-reset-nonce");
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
bool hunmin_ibus_settings_is_hanja_key(const hunmin_ibus_settings *s, guint keyval,
                                       guint state) {
    if (!s || !s->hanja_keys || keyval == 0) return false;
    return ibus_hotkey_profile_lookup_hotkey(s->hanja_keys, keyval, state) != 0;
}
bool hunmin_ibus_settings_is_language_base_key(const hunmin_ibus_settings *s, guint keyval) {
    if (!s || !s->bare_keys || keyval == 0) return false;
    for (gsize i = 0; i < s->n_bare_keys; ++i)
        if (s->bare_keys[i] == keyval) return true;
    return false;
}
void hunmin_ibus_settings_sync_autoswitch(hunmin_ibus_settings *s, struct hunmin_state *state) {
    if (!s || !s->gs || !state) return;
    int held = 0;
    if (!hunmin_state_get_autoswitch(state, &held)) return;
    if (g_settings_get_boolean(s->gs, "autoswitch") != (held != 0))
        g_settings_set_boolean(s->gs, "autoswitch", held != 0);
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
