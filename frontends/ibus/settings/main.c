/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * hunmin-ibus-settings — the IBus frontend's settings window (issue #327,
 * docs/SPEC-FRONTEND.md §FE17, priced in docs/OPTIONS-MEASURED.md §IBC).
 *
 * A separate process, and that is the design rather than an accident:
 *
 *   - the IBus panel launches it from Preferences, because the component XML
 *     names it in a <setup> element — the same hook ibus-hangul uses;
 *   - it is not the engine, so nothing here is measured against FE11's
 *     thin-adapter budget: this is presentation, which is what a budget that
 *     measures adapters does not measure (the same split TSF's settings exe
 *     makes);
 *   - every row it writes goes through GSettings, so the engine picks the change
 *     up through its own watcher and no restart is involved.
 *
 * What it deliberately does NOT do: decide what a key binding means. Capture
 * produces flags, hunmin_ibus_key_entry_from_event spells them, and
 * hunmin_ibus_stored_key_ok asks IBus — one validator, two callers, so the window
 * cannot hold a second opinion about "Alt_R" or about the two grammar corners
 * (Release, Meta) that this engine refuses.
 */
#include <gtk/gtk.h>
#include <ibus.h>

#include <hunmin.h>

#include "hunmin_state.h"
#include "settings.h"
#include "ui.h"
#include "hunmin_config.h"

#define SCHEMA_ID "org.freedesktop.ibus.engine.hunmin"

/* `--print [row]` reads the five rows the way the ENGINE reads them and prints
 * them: no display, no GTK, no window. It exists because "the value I set is the
 * value the engine gets" is otherwise only observable by typing into a session,
 * and it is the reader side of the cross-process persistence case in
 * test_settings_persist.cpp. */
static int print_rows(const char *row) {
    hunmin_ibus_settings *s = hunmin_ibus_settings_new();
    if (!s) {
        g_printerr("hunmin-ibus-settings: schema %s is not installed\n", SCHEMA_ID);
        return 1;
    }
    hunmin_ctx *ctx = hunmin_ctx_new(NULL, 0);
    hunmin_state *state = hunmin_state_new(NULL, 0);
    if (state) hunmin_ibus_settings_apply(s, state);

    GSettings *gs = g_settings_new(SCHEMA_ID);
    /* Each row prints what the STORE holds — that is what a settings tool is
     * asked about — and the two rows the engine may answer differently print
     * their engine answer beside it. A refused value is then visible as a
     * disagreement rather than as a value that works. */
    const char *rows_str[] = {"hangul-layout", "latin-layout", "commit-unit",
                              "auto-switch-mod", "voice-mod",
                              "candidate-select-keys", NULL};
    /* #498/FE26: every canonical row's stored value is readable from --print;
     * dependency/effective answers are added below from the shared evaluator. */
    for (int i = 0; rows_str[i]; ++i) {
        if (row && g_strcmp0(row, rows_str[i]) != 0) continue;
        char *v = g_settings_get_string(gs, rows_str[i]);
        g_print("%s=%s\n", rows_str[i], v);
        g_free(v);
    }
    if (!row || g_strcmp0(row, "autoswitch") == 0)
        g_print("autoswitch=%s\n", g_settings_get_boolean(gs, "autoswitch") ? "true" : "false");
    if (!row || g_strcmp0(row, "hanja-keys") == 0) {
        char **v = g_settings_get_strv(gs, "hanja-keys");
        GString *out = g_string_new("hanja-keys=");
        for (gsize i = 0; v && v[i]; ++i)
            g_string_append_printf(out, "%s%s", i ? "," : "", v[i]);
        g_print("%s\n", out->str);
        g_string_free(out, TRUE);
        g_strfreev(v);
    }
    struct BoolRow { const char *name; };
    struct BoolRow bool_rows[] = {
        {"candidate-enabled"}, {"candidate-show-exact"},
        {"candidate-guard-dist0"}, {"candidate-guard-suppress-valid"},
        {"candidate-edit-radius"}, {"suggestion-record"}, {NULL}};
    for (int i = 0; bool_rows[i].name; ++i) {
        if (row && g_strcmp0(row, bool_rows[i].name) != 0) continue;
        g_print("%s=%s\n", bool_rows[i].name,
                g_settings_get_boolean(gs, bool_rows[i].name) ? "true" : "false");
    }
    const char *int_rows[] = {"candidate-max", "candidate-list-max",
                              "candidate-min-margin-milli", NULL};
    for (int i = 0; int_rows[i]; ++i) {
        if (row && g_strcmp0(row, int_rows[i]) != 0) continue;
        g_print("%s=%d\n", int_rows[i], g_settings_get_int(gs, int_rows[i]));
    }
    if (!row || g_strcmp0(row, "suggestion-reset-nonce") == 0)
        g_print("suggestion-reset-nonce=%u\n",
                g_settings_get_uint(gs, "suggestion-reset-nonce"));
    if (!row || g_strcmp0(row, "switch-keys") == 0) {
        char **v = g_settings_get_strv(gs, "switch-keys");
        GString *out = g_string_new("switch-keys=");
        for (gsize i = 0; v && v[i]; ++i)
            g_string_append_printf(out, "%s%s", i ? "," : "", v[i]);
        g_print("%s\n", out->str);
        g_string_free(out, TRUE);
        g_strfreev(v);
    }
    /* The engine's answers for the two rows it can refuse: the layout it actually
     * loaded, and the switch state it actually holds (B3 may refuse ON). The
     * commit unit and the key list have no engine-side getter. */
    if (!row || g_strcmp0(row, "hangul-layout") == 0) {
        const char *resolved = state ? hunmin_state_hangul_layout_id(state) : NULL;
        g_print("engine-hangul-layout=%s\n", resolved && *resolved ? resolved : "(none)");
    }
    if (!row || g_strcmp0(row, "autoswitch") == 0) {
        int held = 0;
        const bool ok = state && hunmin_state_get_autoswitch(state, &held);
        g_print("engine-autoswitch=%s\n", ok && held ? "true" : "false");
    }
    if (!row || g_strcmp0(row, "hanja-keys") == 0) {
        g_print("engine-hanja-key-Hangul_Hanja=%s\n",
                hunmin_ibus_settings_is_hanja_key(s, IBUS_KEY_Hangul_Hanja, 0) ? "true" : "false");
    }
    /* #498/FE26: shared evaluator read-back for the dependency-gated rows, so a
     * test observes status/effective/override without a display. */
    if (ctx && state) {
        hunmin_cfg_snapshot snap = {0};
        static const char *h_ids[HUNMIN_CONFIG_MAX_LAYOUTS];
        static const char *l_ids[HUNMIN_CONFIG_MAX_LAYOUTS];
        int hn = 0, ln = 0;
        const int n = hunmin_ctx_layout_count(ctx);
        for (int i = 0; i < n; ++i) {
            const char *id = hunmin_ctx_layout_id(ctx, i);
            const char *mode = hunmin_ctx_layout_mode(ctx, i);
            if (!id || !mode) continue;
            if (g_strcmp0(mode, "hangul") == 0 && hn < HUNMIN_CONFIG_MAX_LAYOUTS) h_ids[hn++] = id;
            else if (g_strcmp0(mode, "latin") == 0 && ln < HUNMIN_CONFIG_MAX_LAYOUTS) l_ids[ln++] = id;
        }
        snap.hangul_layouts = h_ids; snap.hangul_layout_count = hn;
        snap.latin_layouts = l_ids; snap.latin_layout_count = ln;
        snap.resolved_hangul = hunmin_state_hangul_layout_id(state);
        snap.resolved_latin = hunmin_state_latin_layout_id(state);
        snap.layout_data_missing = (hn == 0 || ln == 0) ? 1 : 0;
        snap.autoswitch_data_status = hunmin_state_autoswitch_data_status(state);
        snap.candidate_data_status = hunmin_state_candidate_data_status(
            state, "physical", snap.resolved_hangul);
        snap.candidate_surface_present = 1;
        snap.selection_key_surface = 1;
        snap.commit_syllable = hunmin_state_commit_policy(state) == HUNMIN_COMMIT_PER_SYLLABLE;
        snap.voice_capability = 0;
#ifdef HUNMIN_SUGGESTION_RECORD
        snap.record_build = 1;
#else
        snap.record_build = 0;
#endif
        snap.live_host_state_known = 1;
        snap.env_record_override = -1;
        snap.env_autoswitch = -1;
        const char *as_env = g_getenv("HUNMIN_IBUS_AUTOSWITCH");
        if (as_env && *as_env) snap.env_autoswitch = g_strcmp0(as_env, "0") == 0 ? 0 : 1;
        char *am = g_settings_get_string(gs, "auto-switch-mod");
        char *vm = g_settings_get_string(gs, "voice-mod");
        char *unit = g_settings_get_string(gs, "commit-unit");
        char *sel = g_settings_get_string(gs, "candidate-select-keys");
        const struct { int id; int64_t iv; const char *sv; } eval_rows[] = {
            {HUNMIN_CFG_OPT_AUTOSWITCH, g_settings_get_boolean(gs, "autoswitch") ? 1 : 0, NULL},
            {HUNMIN_CFG_OPT_SPECIAL_AUTOSWITCH_MOD, 0, am},
            {HUNMIN_CFG_OPT_SPECIAL_VOICE_MOD, 0, vm},
            {HUNMIN_CFG_OPT_CANDIDATE_SHOWN_MAX, g_settings_get_int(gs, "candidate-max"), NULL},
            {HUNMIN_CFG_OPT_CANDIDATE_SELECT_KEYS, 0, sel},
            {HUNMIN_CFG_OPT_SUGGESTION_RECORD_ENABLED,
             g_settings_get_boolean(gs, "suggestion-record") ? 1 : 0, NULL},
            {HUNMIN_CFG_OPT_SUGGESTION_RECORD_RESET, 0, NULL},
            {HUNMIN_CFG_OPT_COMMIT_UNIT, 0, unit},
        };
        for (size_t i = 0; i < sizeof eval_rows / sizeof eval_rows[0]; ++i) {
            const hunmin_cfg_option *o = hunmin_config_by_index(eval_rows[i].id);
            hunmin_cfg_result r;
            (void)hunmin_config_evaluate(eval_rows[i].id, &snap, eval_rows[i].iv,
                                         eval_rows[i].sv ? eval_rows[i].sv : "", &r);
            if (!row || g_strcmp0(row, o->id) == 0 ||
                g_strcmp0(row, o->native[HUNMIN_CFG_FRONTEND_IBUS]) == 0) {
                g_print("status-%s=%s/%s\n", o->id,
                        hunmin_config_status_name(r.status),
                        hunmin_config_reason_code(r.reason));
                if (o->type == HUNMIN_CFG_TYPE_INT || o->type == HUNMIN_CFG_TYPE_BOOL)
                    g_print("effective-%s=%lld\n", o->id, (long long)r.effective_int);
                else
                    g_print("effective-%s=%s\n", o->id, r.effective_str);
            }
        }
        g_free(am); g_free(vm); g_free(unit); g_free(sel);
    }
    /* Rejected values are part of what the store says, not a detail: a row whose
     * value the engine refused is not the row the person set. */
    if (!row) g_print("rejected=%d\n", hunmin_ibus_settings_rejected_count(s));

    g_clear_object(&gs);
    if (state) hunmin_state_free(state);
    if (ctx) hunmin_ctx_free(ctx);
    hunmin_ibus_settings_free(s);
    return 0;
}

int main(int argc, char **argv) {
    if (argc >= 2 && g_strcmp0(argv[1], "--print") == 0)
        return print_rows(argc >= 3 ? argv[2] : NULL);
    if (argc >= 2 && (g_strcmp0(argv[1], "--help") == 0 || g_strcmp0(argv[1], "-h") == 0)) {
        g_print("usage: hunmin-ibus-settings [--print [row]]\n"
                "  (no arguments)  open the settings window\n"
                "  --print [row]   print the stored rows as the engine reads them\n");
        return 0;
    }

    gtk_init(&argc, &argv);

    GSettings *gs = g_settings_new(SCHEMA_ID);
    if (!gs) {
        g_printerr("hunmin-ibus-settings: schema %s is not installed\n", SCHEMA_ID);
        return 1;
    }
    /* The layout list is the core's, resolved from HUNMIN_DATA_PATH and then the
     * installed data directory — the same rule every other consumer follows. No
     * path is compiled in here. */
    hunmin_ctx *ctx = hunmin_ctx_new(NULL, 0);
    hunmin_ibus_ui *ui = hunmin_ibus_ui_new(gs, ctx);
    gtk_main();

    hunmin_ibus_ui_free(ui);
    if (ctx) hunmin_ctx_free(ctx);
    g_clear_object(&gs);
    return 0;
}