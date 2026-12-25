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
#include "ui.h"

#include <gtk/gtk.h>
#include <ibus.h>

#include <stdlib.h>
#include <string.h>

#include "hunmin_state.h"
#include "candidate_frontend.h"
#include "hunmin_config.h"
#include "candidate_select_keys.h"

#define SCHEMA_ID "org.freedesktop.ibus.engine.hunmin"

struct hunmin_ibus_ui {
    GSettings *gs;
    hunmin_ctx *ctx;
    GtkWidget *window;
    GtkWidget *hangul_combo;
    GtkWidget *latin_combo;
    GtkWidget *commit_combo;
    GtkWidget *autoswitch_check;
    GtkWidget *auto_switch_mod_combo;
    GtkWidget *voice_mod_combo;
    GtkWidget *candidate_enabled_check;
    GtkWidget *candidate_select_keys_entry;
    GtkWidget *candidate_select_keys_rank;
    GtkWidget *candidate_select_keys_capture;
    GtkWidget *candidate_select_keys_reset;
    GtkWidget *candidate_select_keys_status;
    GtkWidget *candidate_max_spin;
    GtkWidget *candidate_list_max_spin;
    GtkWidget *candidate_show_exact_check;
    GtkWidget *candidate_min_margin_spin;
    GtkWidget *candidate_guard_dist0_check;
    GtkWidget *candidate_guard_suppress_valid_check;
    GtkWidget *candidate_edit_radius_check;
    GtkWidget *suggestion_record_check;
    GtkWidget *suggestion_reset_button;
    GtkWidget *keys_list;
    GtkWidget *hanja_keys_list;
    GtkWidget *autoswitch_note;
    GtkWidget *auto_mod_note;
    GtkWidget *voice_mod_note;
    GtkWidget *candidate_note;
    GtkWidget *reset_all_button;
    GtkWidget *status;
};

typedef struct {
    GSettings *gs;
    hunmin_ctx *ctx;
    GtkWidget *window;
    GtkWidget *hangul_combo;
    GtkWidget *latin_combo;
    GtkWidget *commit_combo;
    GtkWidget *autoswitch_check;
    GtkWidget *auto_switch_mod_combo;
    GtkWidget *voice_mod_combo;
    GtkWidget *candidate_enabled_check;
    GtkWidget *candidate_max_spin;
    GtkWidget *candidate_min_margin_spin;
    GtkWidget *suggestion_record_check;
    GtkWidget *suggestion_reset_button;
    GtkWidget *keys_list;
    GtkWidget *status;
} App;

/* ----------------------------------------------------------------- layout data */

/* FE12 / invariant I11: the picker reads the shipped list from the core. A
 * hardcoded list here would be a second place to edit per layout. */
static void fill_layouts(hunmin_ibus_ui *a, GtkWidget *combo, const char *mode, const char *selected) {
    gtk_combo_box_text_remove_all(GTK_COMBO_BOX_TEXT(combo));
    const int n = a->ctx ? hunmin_ctx_layout_count(a->ctx) : 0;
    int active = -1;
    int row = 0;
    for (int i = 0; i < n; ++i) {
        if (!hunmin_ctx_layout_supported(a->ctx, i)) continue;
        const char *layout_mode = hunmin_ctx_layout_mode(a->ctx, i);
        if (g_strcmp0(layout_mode, mode) != 0) continue;
        const char *id = hunmin_ctx_layout_id(a->ctx, i);
        const char *name = hunmin_ctx_layout_name(a->ctx, i, NULL);
        gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(combo), id, name && *name ? name : id);
        if (g_strcmp0(id, selected) == 0) active = row;
        ++row;
    }
    if (active < 0 && row > 0) active = 0;
    gtk_combo_box_set_active(GTK_COMBO_BOX(combo), active);
}

static void reload_layouts(hunmin_ibus_ui *a) {
    char *hangul = g_settings_get_string(a->gs, "hangul-layout");
    char *latin = g_settings_get_string(a->gs, "latin-layout");
    fill_layouts(a, a->hangul_combo, "hangul", hangul);
    fill_layouts(a, a->latin_combo, "latin", latin);
    g_free(hangul);
    g_free(latin);
}

/* #498/#308 conflict helper: collect bare/Shift host-key bindings from a
 * strv GSettings key into the shared candidate-codec representation. */
static void ibus_collect_conflict_keys(GSettings *gs, const char *key, int *keys,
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
        } else if (strlen(base) == 1) {
            unsigned char ch = (unsigned char)base[0];
            if (hunmin_candidate_select_is_printable_base(ch)) code = ch;
        }
        if (code) { keys[*count] = code; shifts[*count] = shift; ++(*count); }
    }
    g_strfreev(v);
}

static const char *ibus_selection_conflict_owner(GSettings *gs, const char *text) {
    static int hk[32], hs[32], lk[32], ls[32];
    int nhk = 0, nlk = 0, idx = -1;
    if (!text || !*text) return NULL;
    ibus_collect_conflict_keys(gs, "hanja-keys", hk, hs, &nhk);
    ibus_collect_conflict_keys(gs, "switch-keys", lk, ls, &nlk);
    if (nhk > 0 && hunmin_config_selection_keys_conflict(text, hk, hs, nhk, &idx) >= 0)
        return "hanja_key";
    if (nlk > 0 && hunmin_config_selection_keys_conflict(text, lk, ls, nlk, &idx) >= 0)
        return "language_keys";
    return NULL;
}

/* #498/FE26: the shared option evaluator's snapshot. The adapter supplies only
 * owner answers and stored values; no dependency predicate is written here. */
static hunmin_cfg_snapshot ui_snapshot(hunmin_ibus_ui *a) {
    hunmin_cfg_snapshot snap = {0};
    static const char *h_ids[HUNMIN_CONFIG_MAX_LAYOUTS];
    static const char *l_ids[HUNMIN_CONFIG_MAX_LAYOUTS];
    int hn = 0, ln = 0;
    const int n = a->ctx ? hunmin_ctx_layout_count(a->ctx) : 0;
    for (int i = 0; i < n; ++i) {
        const char *id = hunmin_ctx_layout_id(a->ctx, i);
        const char *mode = hunmin_ctx_layout_mode(a->ctx, i);
        if (!id || !mode) continue;
        if (g_strcmp0(mode, "hangul") == 0 && hn < HUNMIN_CONFIG_MAX_LAYOUTS) h_ids[hn++] = id;
        else if (g_strcmp0(mode, "latin") == 0 && ln < HUNMIN_CONFIG_MAX_LAYOUTS) l_ids[ln++] = id;
    }
    snap.hangul_layouts = h_ids;
    snap.hangul_layout_count = hn;
    snap.latin_layouts = l_ids;
    snap.latin_layout_count = ln;
    char *stored_h = g_settings_get_string(a->gs, "hangul-layout");
    snap.resolved_hangul = stored_h;
    snap.layout_data_missing = (hn == 0 || ln == 0) ? 1 : 0;
    snap.autoswitch_data_status = a->ctx ? hunmin_ctx_autoswitch_data_status(a->ctx)
                                         : HUNMIN_AUTOSWITCH_DATA_ERROR;
    snap.candidate_data_status = a->ctx
        ? hunmin_ctx_candidate_data_status(a->ctx, "physical", stored_h)
        : HUNMIN_CANDIDATE_DATA_ERROR;
    /* Host capability only; CandidateEnabled is a preference, not the
     * capability answer, so off -> on is always reachable (#498 MUST-FIX 5). */
    snap.candidate_surface_present = 1;
    snap.selection_key_surface = 1;
    char *unit = g_settings_get_string(a->gs, "commit-unit");
    snap.commit_syllable = g_strcmp0(unit, "syllable") == 0 ? 1 : 0;
    g_free(unit);
    snap.voice_capability = 0; /* IBus refuses VOICE (no recorder) */
#ifdef HUNMIN_SUGGESTION_RECORD
    snap.record_build = 1;
#else
    snap.record_build = 0;
#endif
    snap.live_host_state_known = 1;
    snap.env_record_override = -1;
    snap.env_autoswitch = -1;
    const char *env = g_getenv("HUNMIN_SUGGESTION_ENABLED");
    if (env && *env) snap.env_record_override = g_strcmp0(env, "0") == 0 ? 0 : 1;
    const char *env_as = g_getenv("HUNMIN_IBUS_AUTOSWITCH");
    if (env_as && *env_as) snap.env_autoswitch = g_strcmp0(env_as, "0") == 0 ? 0 : 1;
    /* #498/#308 selection-key conflict owner answer against hanja-keys and
     * switch-keys (bare F1..F12 / Shift+ key entries). */
    {
        static int hk[32], hs[32], lk[32], ls[32];
        int nhk = 0, nlk = 0, idx = -1;
        char *stored_sel = g_settings_get_string(a->gs, "candidate-select-keys");
        ibus_collect_conflict_keys(a->gs, "hanja-keys", hk, hs, &nhk);
        ibus_collect_conflict_keys(a->gs, "switch-keys", lk, ls, &nlk);
        if (stored_sel && nhk > 0 &&
            hunmin_config_selection_keys_conflict(stored_sel, hk, hs, nhk, &idx) >= 0) {
            snap.selection_key_conflict = 1;
            snap.selection_conflict_owner = "hanja_key";
        } else if (stored_sel && nlk > 0 &&
                   hunmin_config_selection_keys_conflict(stored_sel, lk, ls, nlk, &idx) >= 0) {
            snap.selection_key_conflict = 1;
            snap.selection_conflict_owner = "language_keys";
        }
        g_free(stored_sel);
    }
    g_free(stored_h);
    return snap;
}

static int ui_eval(int id, const hunmin_cfg_snapshot *snap, int64_t iv,
                   const char *sv, hunmin_cfg_result *r) {
    return hunmin_config_evaluate(id, snap, iv, sv, r);
}

static void set_note(GtkWidget *note, const char *text) {
    if (!note) return;
    gtk_label_set_text(GTK_LABEL(note), text ? text : "");
    gtk_widget_set_visible(note, text && *text);
}

static void set_selection_status(hunmin_ibus_ui *a, const char *text) {
    if (a && a->candidate_select_keys_status)
        set_note(a->candidate_select_keys_status, text);
}

static int set_selection_keys_text(hunmin_ibus_ui *a, const char *text) {
    if (!a || !text) return 0;
    if (text[0] != '\0' && !hunmin_candidate_select_keys_valid(text)) {
        set_selection_status(a, "Invalid candidate selection-key list (shared codec).");
        return 0;
    }
    const char *owner = ibus_selection_conflict_owner(a->gs, text);
    if (owner) {
        char buf[128];
        snprintf(buf, sizeof buf, "Candidate selection key conflicts with %s; not saved.", owner);
        set_selection_status(a, buf);
        return 0;
    }
    hunmin_cfg_snapshot snap = ui_snapshot(a);
    hunmin_cfg_result r;
    const int ev = ui_eval(HUNMIN_CFG_OPT_CANDIDATE_SELECT_KEYS, &snap, 0, text, &r);
    if (!ev || r.status == HUNMIN_CFG_STATUS_UNAVAILABLE ||
        r.status == HUNMIN_CFG_STATUS_UNKNOWN_HOST) {
        set_selection_status(a, "Unavailable: candidate data/surface missing; not saved.");
        return 0;
    }
    if (r.status == HUNMIN_CFG_STATUS_REFUSED || r.status == HUNMIN_CFG_STATUS_INVALID) {
        char buf[128];
        if (r.reason == HUNMIN_CFG_REASON_KEY_CONFLICT)
            snprintf(buf, sizeof buf, "Conflict with %s; not saved.",
                     r.detail[0] ? r.detail : "host-binding");
        else
            snprintf(buf, sizeof buf, "Refused: %s; not saved.",
                     hunmin_config_reason_code(r.reason));
        set_selection_status(a, buf);
        return 0;
    }
    g_settings_set_string(a->gs, "candidate-select-keys",
                          text[0] ? text : HUNMIN_CANDIDATE_SELECT_KEYS_DEFAULT);
    set_selection_status(a, "");
    return 1;
}

static void on_candidate_select_keys_changed(GtkEditable *editable, gpointer user) {
    hunmin_ibus_ui *a = user;
    (void)set_selection_keys_text(a, gtk_entry_get_text(GTK_ENTRY(editable)));
}

static void on_candidate_select_keys_reset_clicked(GtkButton *button, gpointer user) {
    (void)button;
    hunmin_ibus_ui *a = user;
    g_settings_reset(a->gs, "candidate-select-keys");
    set_selection_status(a, "");
    if (a->candidate_select_keys_entry)
        gtk_entry_set_text(GTK_ENTRY(a->candidate_select_keys_entry),
                           HUNMIN_CANDIDATE_SELECT_KEYS_DEFAULT);
}

static int selection_token_from_event(guint keyval, guint state, int *key_out, int *shift_out) {
    const int shift = (state & GDK_SHIFT_MASK) ? 1 : 0;
    if (state & (GDK_CONTROL_MASK | GDK_MOD1_MASK | GDK_SUPER_MASK | GDK_HYPER_MASK))
        return 0;
    /* XKB F1..F12 keysyms: 0xffbe..0xffc9. */
    if (keyval >= 0xffbeu && keyval <= 0xffc9u) {
        *key_out = HUNMIN_CANDIDATE_SELECT_NAMED_BASE + (int)HUNMIN_KEY_F1 +
                   (int)(keyval - 0xffbeu);
        *shift_out = shift;
        return 1;
    }
    uint32_t base = 0, sh = 0;
    if (!hunmin_candidate_select_normalize_key((uint32_t)keyval, (uint32_t)shift, &base, &sh))
        return 0;
    *key_out = (int)base;
    *shift_out = sh ? 1 : 0;
    return 1;
}

int hunmin_ibus_ui_selection_key(hunmin_ibus_ui *ui, int rank, guint keyval, guint gdk_state) {
    if (!ui || rank < 0 || rank >= HUNMIN_CANDIDATE_SELECT_SLOTS) return 0;
    const int shown = g_settings_get_int(ui->gs, "candidate-max");
    if (rank >= (shown < 1 ? 1 : (shown > 8 ? 8 : shown))) {
        set_selection_status(ui, "Rank outside candidate_shown_max; not captured.");
        return 0;
    }
    {
        hunmin_cfg_snapshot snap = ui_snapshot(ui);
        hunmin_cfg_result r;
        char *stored = g_settings_get_string(ui->gs, "candidate-select-keys");
        const int ev = ui_eval(HUNMIN_CFG_OPT_CANDIDATE_SELECT_KEYS, &snap, 0,
                               stored ? stored : "", &r);
        g_free(stored);
        if (!ev || r.status == HUNMIN_CFG_STATUS_UNAVAILABLE ||
            r.status == HUNMIN_CFG_STATUS_UNKNOWN_HOST) {
            set_selection_status(ui, "Unavailable: candidate data/surface missing; not captured.");
            return 0;
        }
    }
    int key = 0, shift = 0;
    if (!selection_token_from_event(keyval, gdk_state, &key, &shift)) return 0;
    const char *cur = ui->candidate_select_keys_entry
                          ? gtk_entry_get_text(GTK_ENTRY(ui->candidate_select_keys_entry))
                          : HUNMIN_CANDIDATE_SELECT_KEYS_DEFAULT;
    hunmin_candidate_select_keys parsed;
    hunmin_candidate_select_keys_parse_or_default(cur, &parsed);
    parsed.key[rank] = key;
    parsed.shift[rank] = shift;
    char formatted[HUNMIN_CANDIDATE_SELECT_KEYS_CAP];
    if (!hunmin_candidate_select_keys_format(&parsed, formatted, sizeof formatted)) {
        set_selection_status(ui, "Duplicate or invalid candidate selection-key binding.");
        return 0;
    }
    if (ui->candidate_select_keys_entry)
        gtk_entry_set_text(GTK_ENTRY(ui->candidate_select_keys_entry), formatted);
    return set_selection_keys_text(ui, formatted);
}

static gboolean on_selection_capture_key(GtkWidget *widget, GdkEventKey *event, gpointer user) {
    hunmin_ibus_ui *a = user;
    if (event->keyval == GDK_KEY_Escape) {
        gtk_dialog_response(GTK_DIALOG(gtk_widget_get_toplevel(widget)), GTK_RESPONSE_CANCEL);
        return TRUE;
    }
    int rank = 0;
    if (a->candidate_select_keys_rank)
        rank = gtk_combo_box_get_active(GTK_COMBO_BOX(a->candidate_select_keys_rank));
    if (rank < 0) rank = 0;
    if (hunmin_ibus_ui_selection_key(a, rank, event->keyval, event->state)) {
        gtk_dialog_response(GTK_DIALOG(gtk_widget_get_toplevel(widget)), GTK_RESPONSE_ACCEPT);
    } else {
        set_selection_status(a, "Unsupported or conflicting selection key.");
    }
    return TRUE;
}

static void on_candidate_select_capture_clicked(GtkButton *button, gpointer user) {
    (void)button;
    hunmin_ibus_ui *a = user;
    GtkWidget *dialog = gtk_dialog_new_with_buttons("후보 선택 키 입력", GTK_WINDOW(a->window),
                                                   GTK_DIALOG_MODAL, "취소", GTK_RESPONSE_CANCEL,
                                                   NULL);
    GtkWidget *hint = gtk_label_new("키를 누르세요 (F1..F12 또는 미국 배열 문자; ESC 취소)");
    gtk_box_pack_start(GTK_BOX(gtk_dialog_get_content_area(GTK_DIALOG(dialog))), hint, TRUE, TRUE, 12);
    gtk_widget_add_events(dialog, GDK_KEY_PRESS_MASK);
    g_signal_connect(dialog, "key-press-event", G_CALLBACK(on_selection_capture_key), a);
    gtk_widget_show_all(dialog);
    (void)gtk_dialog_run(GTK_DIALOG(dialog));
    gtk_widget_destroy(dialog);
}

static void refresh_selection_keys_ui(hunmin_ibus_ui *a) {
    if (!a || !a->gs) return;
    char *stored = g_settings_get_string(a->gs, "candidate-select-keys");
    if (a->candidate_select_keys_entry &&
        !gtk_widget_has_focus(a->candidate_select_keys_entry))
        gtk_entry_set_text(GTK_ENTRY(a->candidate_select_keys_entry),
                           stored && *stored ? stored : HUNMIN_CANDIDATE_SELECT_KEYS_DEFAULT);
    hunmin_cfg_snapshot snap = ui_snapshot(a);
    hunmin_cfg_result r;
    const int ok = ui_eval(HUNMIN_CFG_OPT_CANDIDATE_SELECT_KEYS, &snap, 0,
                           stored ? stored : "", &r);
    const gboolean unavailable = r.status == HUNMIN_CFG_STATUS_UNAVAILABLE ||
                                 r.status == HUNMIN_CFG_STATUS_UNKNOWN_HOST;
    if (a->candidate_select_keys_entry)
        gtk_widget_set_sensitive(a->candidate_select_keys_entry, unavailable ? FALSE : TRUE);
    if (a->candidate_select_keys_reset)
        gtk_widget_set_sensitive(a->candidate_select_keys_reset, unavailable ? FALSE : TRUE);
    if (a->candidate_select_keys_capture)
        gtk_widget_set_sensitive(a->candidate_select_keys_capture, unavailable ? FALSE : TRUE);
    {
        const int shown = g_settings_get_int(a->gs, "candidate-max");
        const int maxRank = shown < 1 ? 1 : (shown > 8 ? 8 : shown);
        if (a->candidate_select_keys_rank) {
            gtk_widget_set_sensitive(a->candidate_select_keys_rank, unavailable ? FALSE : TRUE);
            if (!unavailable) {
                int cur = gtk_combo_box_get_active(GTK_COMBO_BOX(a->candidate_select_keys_rank));
                gtk_combo_box_text_remove_all(GTK_COMBO_BOX_TEXT(a->candidate_select_keys_rank));
                for (int i = 0; i < maxRank; ++i) {
                    char num[8];
                    snprintf(num, sizeof num, "%d", i);
                    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(a->candidate_select_keys_rank),
                                              num, num);
                }
                if (cur < 0 || cur >= maxRank) cur = maxRank - 1;
                gtk_combo_box_set_active(GTK_COMBO_BOX(a->candidate_select_keys_rank), cur);
            }
        }
    }
    if (r.status == HUNMIN_CFG_STATUS_REFUSED && r.reason == HUNMIN_CFG_REASON_KEY_CONFLICT) {
        char buf[128];
        snprintf(buf, sizeof buf, "Conflict with %s; engine/host binding wins.",
                 r.detail[0] ? r.detail : "host-binding");
        set_selection_status(a, buf);
    } else if (!ok || r.status == HUNMIN_CFG_STATUS_INVALID) {
        set_selection_status(a, "Invalid candidate selection-key list (shared codec).");
    } else if (unavailable) {
        set_selection_status(a, "Unavailable: candidate data/selection surface missing.");
    } else {
        set_selection_status(a, "");
    }
    if (a->candidate_select_keys_status)
        gtk_widget_set_sensitive(a->candidate_select_keys_status, TRUE);
    g_free(stored);
}

/* Per-row disabled-with-reason state and live transition refresh (#498). */
static void refresh_dependencies(hunmin_ibus_ui *a) {
    if (!a || !a->gs) return;
    hunmin_cfg_snapshot snap = ui_snapshot(a);
    hunmin_cfg_result r;

    char *auto_mod = g_settings_get_string(a->gs, "auto-switch-mod");
    char *voice_mod = g_settings_get_string(a->gs, "voice-mod");
    char *unit = g_settings_get_string(a->gs, "commit-unit");
    char *keys = g_settings_get_string(a->gs, "candidate-select-keys");

    const int as_want = g_settings_get_boolean(a->gs, "autoswitch") ? 1 : 0;
    (void)ui_eval(HUNMIN_CFG_OPT_AUTOSWITCH, &snap, as_want, NULL, &r);
    const gboolean as_ok = r.status == HUNMIN_CFG_STATUS_OK ||
                           r.status == HUNMIN_CFG_STATUS_MASKED;
    gtk_widget_set_sensitive(a->autoswitch_check, as_ok);
    if (r.status == HUNMIN_CFG_STATUS_MASKED)
        set_note(a->autoswitch_note, "음절 커밋 단위에서는 자동 전환이 꺼집니다.");
    else if (r.status == HUNMIN_CFG_STATUS_UNAVAILABLE)
        set_note(a->autoswitch_note, "사용할 수 없음: 자동 전환 데이터가 없습니다.");
    else
        set_note(a->autoswitch_note, NULL);

    (void)ui_eval(HUNMIN_CFG_OPT_SPECIAL_AUTOSWITCH_MOD, &snap, 0, auto_mod, &r);
    const gboolean auto_mod_ok = r.status == HUNMIN_CFG_STATUS_OK;
    gtk_widget_set_sensitive(a->auto_switch_mod_combo, auto_mod_ok);
    set_note(a->auto_mod_note, auto_mod_ok ? NULL
        : (r.reason == HUNMIN_CFG_REASON_SYLLABLE_COMMIT
               ? "사용할 수 없음: 음절 커밋 단위에서는 자동 전환 수정자를 쓸 수 없습니다."
               : "사용할 수 없음: 자동 전환 데이터가 없습니다."));

    (void)ui_eval(HUNMIN_CFG_OPT_SPECIAL_VOICE_MOD, &snap, 0, voice_mod, &r);
    const gboolean voice_ok = r.status == HUNMIN_CFG_STATUS_OK;
    gtk_widget_set_sensitive(a->voice_mod_combo, voice_ok);
    set_note(a->voice_mod_note, voice_ok ? NULL
        : "사용할 수 없음: IBus는 음성 입력(VOICE) 기능을 지원하지 않습니다.");

    (void)ui_eval(HUNMIN_CFG_OPT_CANDIDATE_SHOWN_MAX, &snap,
                  g_settings_get_int(a->gs, "candidate-max"), NULL, &r);
    const gboolean cand_ok = r.status == HUNMIN_CFG_STATUS_OK;
    GtkWidget *cand_widgets[] = {a->candidate_enabled_check, a->candidate_max_spin,
        a->candidate_list_max_spin, a->candidate_show_exact_check,
        a->candidate_min_margin_spin, a->candidate_guard_dist0_check,
        a->candidate_guard_suppress_valid_check, a->candidate_edit_radius_check,
        a->candidate_select_keys_entry, a->candidate_select_keys_rank,
        a->candidate_select_keys_capture};
    for (size_t i = 0; i < sizeof cand_widgets / sizeof cand_widgets[0]; ++i)
        if (cand_widgets[i]) gtk_widget_set_sensitive(cand_widgets[i], cand_ok);
    set_note(a->candidate_note, cand_ok ? NULL
        : "사용할 수 없음: 후보 데이터가 없어 후보 설정을 쓸 수 없습니다.");
    (void)ui_eval(HUNMIN_CFG_OPT_CANDIDATE_SELECT_KEYS, &snap, 0, keys, &r);
    refresh_selection_keys_ui(a);
    (void)unit;

    g_free(auto_mod);
    g_free(voice_mod);
    g_free(unit);
    g_free(keys);
}

/* ------------------------------------------------------------------ the rows */

static void on_hangul_changed(GtkComboBox *combo, gpointer user) {
    hunmin_ibus_ui *a = user;
    const char *id = gtk_combo_box_get_active_id(combo);
    if (id) g_settings_set_string(a->gs, "hangul-layout", id);
}

static void on_latin_changed(GtkComboBox *combo, gpointer user) {
    hunmin_ibus_ui *a = user;
    const char *id = gtk_combo_box_get_active_id(combo);
    if (id) g_settings_set_string(a->gs, "latin-layout", id);
}

/* The commit unit's two values, in the schema's own spelling. */
static void on_commit_changed(GtkComboBox *combo, gpointer user) {
    hunmin_ibus_ui *a = user;
    const char *id = gtk_combo_box_get_active_id(combo);
    if (id) {
        g_settings_set_string(a->gs, "commit-unit", id);
        refresh_dependencies(a);
    }
}

static void on_autoswitch_toggled(GtkToggleButton *button, gpointer user) {
    hunmin_ibus_ui *a = user;
    hunmin_cfg_snapshot snap = ui_snapshot(a);
    const int want = gtk_toggle_button_get_active(button) ? 1 : 0;
    hunmin_cfg_result r;
    if (!ui_eval(HUNMIN_CFG_OPT_AUTOSWITCH, &snap, want, NULL, &r) ||
        !r.store_writable || r.status == HUNMIN_CFG_STATUS_UNAVAILABLE) {
        gtk_toggle_button_set_active(button, g_settings_get_boolean(a->gs, "autoswitch"));
        return;
    }
    if (r.status == HUNMIN_CFG_STATUS_MASKED) {
        g_settings_set_boolean(a->gs, "autoswitch", FALSE);
        gtk_toggle_button_set_active(button, FALSE);
    } else {
        g_settings_set_boolean(a->gs, "autoswitch", want != 0);
    }
    refresh_dependencies(a);
}

static void on_auto_switch_mod_changed(GtkComboBox *combo, gpointer user) {
    hunmin_ibus_ui *a = user;
    const char *id = gtk_combo_box_get_active_id(combo);
    if (!id) return;
    hunmin_cfg_snapshot snap = ui_snapshot(a);
    hunmin_cfg_result r;
    if (!ui_eval(HUNMIN_CFG_OPT_SPECIAL_AUTOSWITCH_MOD, &snap, 0, id, &r) ||
        !r.store_writable) {
        char *stored = g_settings_get_string(a->gs, "auto-switch-mod");
        gtk_combo_box_set_active_id(combo, stored);
        g_free(stored);
        return;
    }
    g_settings_set_string(a->gs, "auto-switch-mod", id);
}

static void on_voice_mod_changed(GtkComboBox *combo, gpointer user) {
    hunmin_ibus_ui *a = user;
    const char *id = gtk_combo_box_get_active_id(combo);
    if (!id) return;
    hunmin_cfg_snapshot snap = ui_snapshot(a);
    hunmin_cfg_result r;
    if (!ui_eval(HUNMIN_CFG_OPT_SPECIAL_VOICE_MOD, &snap, 0, id, &r) ||
        !r.store_writable) {
        /* Unsupported VOICE is disabled with reason; keep the stored value
         * visible rather than claiming the refused request. */
        char *stored = g_settings_get_string(a->gs, "voice-mod");
        gtk_combo_box_set_active_id(combo, stored);
        g_free(stored);
        return;
    }
    g_settings_set_string(a->gs, "voice-mod", id);
}

static GtkWidget *special_mod_combo(void) {
    GtkWidget *combo = gtk_combo_box_text_new();
    static const char *const names[] = {"", "ctrl", "alt", "shift", "ctrl+alt", "super"};
    static const char *const labels[] = {"엔진 기본", "Ctrl", "Alt", "Shift", "Ctrl+Alt", "Super"};
    for (int i = 0; i < 6; ++i)
        gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(combo), names[i], labels[i]);
    return combo;
}

static void on_candidate_enabled_toggled(GtkToggleButton *button, gpointer user) {
    hunmin_ibus_ui *a = user;
    g_settings_set_boolean(a->gs, "candidate-enabled", gtk_toggle_button_get_active(button));
}

static void on_candidate_max_changed(GtkSpinButton *spin, gpointer user) {
    hunmin_ibus_ui *a = user;
    g_settings_set_int(a->gs, "candidate-max", gtk_spin_button_get_value_as_int(spin));
}

static void on_candidate_min_margin_changed(GtkSpinButton *spin, gpointer user) {
    hunmin_ibus_ui *a = user;
    g_settings_set_int(a->gs, "candidate-min-margin-milli",
                       gtk_spin_button_get_value_as_int(spin));
}

static void on_candidate_list_max_changed(GtkSpinButton *spin, gpointer user) {
    hunmin_ibus_ui *a = user;
    int v = gtk_spin_button_get_value_as_int(spin);
    if (v < 0) v = 0;
    if (v > 16) v = 16;
    g_settings_set_int(a->gs, "candidate-list-max", v);
}

static void on_candidate_show_exact_toggled(GtkToggleButton *button, gpointer user) {
    hunmin_ibus_ui *a = user;
    g_settings_set_boolean(a->gs, "candidate-show-exact",
                           gtk_toggle_button_get_active(button));
}

static void on_candidate_guard_dist0_toggled(GtkToggleButton *button, gpointer user) {
    hunmin_ibus_ui *a = user;
    g_settings_set_boolean(a->gs, "candidate-guard-dist0",
                           gtk_toggle_button_get_active(button));
}

static void on_candidate_guard_suppress_toggled(GtkToggleButton *button, gpointer user) {
    hunmin_ibus_ui *a = user;
    g_settings_set_boolean(a->gs, "candidate-guard-suppress-valid",
                           gtk_toggle_button_get_active(button));
}

static void on_candidate_edit_radius_toggled(GtkToggleButton *button, gpointer user) {
    hunmin_ibus_ui *a = user;
    g_settings_set_boolean(a->gs, "candidate-edit-radius",
                           gtk_toggle_button_get_active(button));
}

static void on_reset_all_clicked(GtkButton *button, gpointer user) {
    (void)button;
    hunmin_ibus_ui *a = user;
    const char *keys[] = {"hangul-layout", "latin-layout", "hanja-keys",
        "commit-unit", "autoswitch", "auto-switch-mod", "voice-mod",
        "switch-keys", "candidate-enabled", "candidate-max",
        "candidate-list-max", "candidate-show-exact",
        "candidate-min-margin-milli", "candidate-guard-dist0",
        "candidate-guard-suppress-valid", "candidate-edit-radius",
        "candidate-select-keys", "suggestion-record"};
    for (size_t i = 0; i < sizeof keys / sizeof keys[0]; ++i)
        g_settings_reset(a->gs, keys[i]);
    hunmin_ibus_ui_refresh(a);
    refresh_dependencies(a);
}

#ifdef HUNMIN_SUGGESTION_RECORD
static void on_suggestion_record_toggled(GtkToggleButton *button, gpointer user) {
    hunmin_ibus_ui *a = user;
    g_settings_set_boolean(a->gs, "suggestion-record",
                           gtk_toggle_button_get_active(button));
}

static void on_suggestion_reset_clicked(GtkButton *button, gpointer user) {
    (void)button;
    hunmin_ibus_ui *a = user;
    const guint32 nonce = g_settings_get_uint(a->gs, "suggestion-reset-nonce");
    g_settings_set_uint(a->gs, "suggestion-reset-nonce", nonce + 1);
    /* The settings process deletes key/ring/state under the writer lock too,
     * so reset works while no engine is running (design §5.3). */
    (void)hunmin_candidate_process_reset_files_only();
}
#endif

/* ------------------------------------------------------------- the fifth row */

static char **stored_keys(hunmin_ibus_ui *a, gsize *n) {
    char **keys = g_settings_get_strv(a->gs, "switch-keys");
    *n = keys ? g_strv_length(keys) : 0;
    return keys;
}

static void store_keys(hunmin_ibus_ui *a, char **keys) {
    g_settings_set_strv(a->gs, "switch-keys", (const gchar *const *)keys);
}

static void refresh_keys(hunmin_ibus_ui *a);

static void on_remove_clicked(GtkButton *button, gpointer user) {
    hunmin_ibus_ui *a = user;
    const guint index = GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(button), "index"));
    gsize n = 0;
    char **keys = stored_keys(a, &n);
    if (index < n) {
        g_free(keys[index]);
        for (gsize j = index; j + 1 < n; ++j) keys[j] = keys[j + 1];
        keys[n - 1] = NULL;
        store_keys(a, keys);
    }
    g_strfreev(keys);
    refresh_keys(a);
}

static void refresh_keys(hunmin_ibus_ui *a) {
    GList *children = gtk_container_get_children(GTK_CONTAINER(a->keys_list));
    for (GList *l = children; l; l = l->next) gtk_widget_destroy(GTK_WIDGET(l->data));
    g_list_free(children);

    gsize n = 0;
    int bad = 0;
    char **keys = stored_keys(a, &n);
    for (gsize i = 0; i < n; ++i) {
        /* Each entry is validated as it is SHOWN, so a value that would never
         * fire says so instead of looking stored. */
        bool ok = false;
        const char *reason = hunmin_ibus_stored_key_ok(keys[i], &ok);
        GtkWidget *row = gtk_list_box_row_new();
        GtkWidget *hbox = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
        GtkWidget *label = gtk_label_new(keys[i]);
        gtk_widget_set_hexpand(label, TRUE);
        gtk_widget_set_halign(label, GTK_ALIGN_START);
        gtk_box_pack_start(GTK_BOX(hbox), label, TRUE, TRUE, 0);
        if (!ok) {
            ++bad;
            GtkWidget *why = gtk_label_new(reason ? reason : "invalid");
            gtk_style_context_add_class(gtk_widget_get_style_context(why), "dim-label");
            gtk_box_pack_start(GTK_BOX(hbox), why, FALSE, FALSE, 0);
        }
        GtkWidget *remove = gtk_button_new_with_label("제거");
        g_object_set_data(G_OBJECT(remove), "index", GUINT_TO_POINTER((guint)i));
        g_signal_connect(remove, "clicked", G_CALLBACK(on_remove_clicked), a);
        gtk_box_pack_start(GTK_BOX(hbox), remove, FALSE, FALSE, 0);
        gtk_container_add(GTK_CONTAINER(row), hbox);
        gtk_list_box_insert(GTK_LIST_BOX(a->keys_list), row, -1);
        gtk_widget_show_all(row);
    }
    g_strfreev(keys);

    if (!a->status) return;
    if (bad > 0) {
        char *text = g_strdup_printf("%d개 항목은 사용할 수 없어 무시됩니다.", bad);
        gtk_label_set_text(GTK_LABEL(a->status), text);
        g_free(text);
        gtk_widget_set_visible(a->status, TRUE);
    } else {
        gtk_widget_set_visible(a->status, FALSE);
    }
}

/* Capture: the user presses a key and the gesture becomes the entry. TSF15's
 * rule — a binding is captured, never typed — and everything the capture decides
 * is spelled by the engine-side helper, not here. */
static gboolean on_capture_key(GtkWidget *widget, GdkEventKey *event, gpointer user) {
    hunmin_ibus_ui *a = user;
    (void)widget;
    if (event->keyval == GDK_KEY_Escape) {
        gtk_dialog_response(GTK_DIALOG(gtk_widget_get_toplevel(widget)), GTK_RESPONSE_CANCEL);
        return TRUE;
    }
    const guint state = event->state;
    char *entry = hunmin_ibus_key_entry_from_event(
        event->keyval, (state & GDK_SHIFT_MASK) != 0, (state & GDK_CONTROL_MASK) != 0,
        (state & GDK_MOD1_MASK) != 0, (state & GDK_SUPER_MASK) != 0,
        (state & GDK_HYPER_MASK) != 0);
    if (!entry) return TRUE;

    bool ok = false;
    const char *reason = hunmin_ibus_stored_key_ok(entry, &ok);
    if (!ok) {
        gtk_label_set_text(GTK_LABEL(g_object_get_data(G_OBJECT(a->window), "capture-hint")),
                           reason ? reason : "invalid");
        g_free(entry);
        return TRUE;
    }
    gtk_dialog_response(GTK_DIALOG(gtk_widget_get_toplevel(widget)), GTK_RESPONSE_ACCEPT);
    g_object_set_data_full(G_OBJECT(a->window), "captured", entry, g_free);
    return TRUE;
}

static void on_add_clicked(GtkButton *button, gpointer user) {
    hunmin_ibus_ui *a = user;
    (void)button;
    g_object_set_data(G_OBJECT(a->window), "captured", NULL);

    GtkWidget *dialog = gtk_dialog_new_with_buttons("한/영 키 입력", GTK_WINDOW(a->window),
                                                   GTK_DIALOG_MODAL, "취소", GTK_RESPONSE_CANCEL,
                                                   NULL);
    GtkWidget *hint = gtk_label_new("키를 누르세요 (ESC: 취소)");
    g_object_set_data(G_OBJECT(a->window), "capture-hint", hint);
    gtk_box_pack_start(GTK_BOX(gtk_dialog_get_content_area(GTK_DIALOG(dialog))), hint, TRUE, TRUE,
                       12);
    /* Key events reach the dialog only if it asks for them. */
    gtk_widget_add_events(dialog, GDK_KEY_PRESS_MASK);
    g_signal_connect(dialog, "key-press-event", G_CALLBACK(on_capture_key), a);
    gtk_widget_show_all(dialog);
    const gint response = gtk_dialog_run(GTK_DIALOG(dialog));
    gtk_widget_destroy(dialog);
    g_object_set_data(G_OBJECT(a->window), "capture-hint", NULL);

    char *captured = g_object_get_data(G_OBJECT(a->window), "captured");
    if (response != GTK_RESPONSE_ACCEPT || !captured) return;

    /* Append unless the chord is already there: two entries that match the same
     * event are a duplicate a person cannot tell apart in the list. */
    gsize n = 0;
    char **keys = stored_keys(a, &n);
    bool present = false;
    for (gsize i = 0; i < n; ++i)
        if (g_strcmp0(keys[i], captured) == 0) present = true;
    if (!present) {
        char **grown = g_new0(char *, n + 2);
        for (gsize i = 0; i < n; ++i) grown[i] = keys[i];
        grown[n] = g_strdup(captured);
        store_keys(a, grown);
        g_free(grown);
    }
    for (gsize i = 0; i < n; ++i) g_free(keys[i]);
    g_free(keys);
    refresh_keys(a);
}

/* #498/FE26: hanja-keys row, same validated capture/list pattern as
 * switch-keys (2026-10-31 ruling: default Hangul_Hanja + Control_R). */
static char **stored_hanja_keys(hunmin_ibus_ui *a, gsize *n) {
    char **keys = g_settings_get_strv(a->gs, "hanja-keys");
    *n = keys ? g_strv_length(keys) : 0;
    return keys;
}
static void store_hanja_keys(hunmin_ibus_ui *a, char **keys) {
    g_settings_set_strv(a->gs, "hanja-keys", (const gchar *const *)keys);
}
static void refresh_hanja_keys(hunmin_ibus_ui *a);
static void on_hanja_remove_clicked(GtkButton *button, gpointer user) {
    hunmin_ibus_ui *a = user;
    const guint index = GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(button), "hindex"));
    gsize n = 0;
    char **keys = stored_hanja_keys(a, &n);
    if (index < n) {
        g_free(keys[index]);
        for (gsize j = index; j + 1 < n; ++j) keys[j] = keys[j + 1];
        keys[n - 1] = NULL;
        store_hanja_keys(a, keys);
    }
    g_strfreev(keys);
    refresh_hanja_keys(a);
}
static void refresh_hanja_keys(hunmin_ibus_ui *a) {
    if (!a->hanja_keys_list) return;
    GList *children = gtk_container_get_children(GTK_CONTAINER(a->hanja_keys_list));
    for (GList *l = children; l; l = l->next) gtk_widget_destroy(GTK_WIDGET(l->data));
    g_list_free(children);
    gsize n = 0;
    char **keys = stored_hanja_keys(a, &n);
    for (gsize i = 0; i < n; ++i) {
        bool ok = false;
        const char *reason = hunmin_ibus_stored_key_ok(keys[i], &ok);
        GtkWidget *row = gtk_list_box_row_new();
        GtkWidget *hbox = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
        GtkWidget *label = gtk_label_new(keys[i]);
        gtk_widget_set_hexpand(label, TRUE);
        gtk_widget_set_halign(label, GTK_ALIGN_START);
        gtk_box_pack_start(GTK_BOX(hbox), label, TRUE, TRUE, 0);
        if (!ok) {
            GtkWidget *why = gtk_label_new(reason ? reason : "invalid");
            gtk_style_context_add_class(gtk_widget_get_style_context(why), "dim-label");
            gtk_box_pack_start(GTK_BOX(hbox), why, FALSE, FALSE, 0);
        }
        GtkWidget *remove = gtk_button_new_with_label("제거");
        g_object_set_data(G_OBJECT(remove), "hindex", GUINT_TO_POINTER((guint)i));
        g_signal_connect(remove, "clicked", G_CALLBACK(on_hanja_remove_clicked), a);
        gtk_box_pack_start(GTK_BOX(hbox), remove, FALSE, FALSE, 0);
        gtk_container_add(GTK_CONTAINER(row), hbox);
        gtk_list_box_insert(GTK_LIST_BOX(a->hanja_keys_list), row, -1);
        gtk_widget_show_all(row);
    }
    g_strfreev(keys);
}
static gboolean on_hanja_capture_key(GtkWidget *widget, GdkEventKey *event, gpointer user) {
    hunmin_ibus_ui *a = user;
    (void)widget;
    if (event->keyval == GDK_KEY_Escape) {
        gtk_dialog_response(GTK_DIALOG(gtk_widget_get_toplevel(widget)), GTK_RESPONSE_CANCEL);
        return TRUE;
    }
    const guint state = event->state;
    char *entry = hunmin_ibus_key_entry_from_event(
        event->keyval, (state & GDK_SHIFT_MASK) != 0, (state & GDK_CONTROL_MASK) != 0,
        (state & GDK_MOD1_MASK) != 0, (state & GDK_SUPER_MASK) != 0,
        (state & GDK_HYPER_MASK) != 0);
    if (!entry) return TRUE;
    bool ok = false;
    const char *reason = hunmin_ibus_stored_key_ok(entry, &ok);
    if (!ok) {
        gtk_label_set_text(GTK_LABEL(a->status), reason ? reason : "invalid");
        gtk_widget_set_visible(a->status, TRUE);
        g_free(entry);
        return TRUE;
    }
    gtk_dialog_response(GTK_DIALOG(gtk_widget_get_toplevel(widget)), GTK_RESPONSE_ACCEPT);
    g_object_set_data_full(G_OBJECT(a->window), "hanja-captured", entry, g_free);
    return TRUE;
}
static void on_hanja_add_clicked(GtkButton *button, gpointer user) {
    hunmin_ibus_ui *a = user;
    (void)button;
    g_object_set_data(G_OBJECT(a->window), "hanja-captured", NULL);
    GtkWidget *dialog = gtk_dialog_new_with_buttons("한자 키 입력", GTK_WINDOW(a->window),
                                                   GTK_DIALOG_MODAL, "취소", GTK_RESPONSE_CANCEL,
                                                   NULL);
    GtkWidget *hint = gtk_label_new("키를 누르세요 (ESC: 취소)");
    gtk_box_pack_start(GTK_BOX(gtk_dialog_get_content_area(GTK_DIALOG(dialog))), hint, TRUE, TRUE, 12);
    gtk_widget_add_events(dialog, GDK_KEY_PRESS_MASK);
    g_signal_connect(dialog, "key-press-event", G_CALLBACK(on_hanja_capture_key), a);
    gtk_widget_show_all(dialog);
    const gint response = gtk_dialog_run(GTK_DIALOG(dialog));
    gtk_widget_destroy(dialog);
    char *captured = g_object_get_data(G_OBJECT(a->window), "hanja-captured");
    if (response != GTK_RESPONSE_ACCEPT || !captured) return;
    gsize n = 0;
    char **keys = stored_hanja_keys(a, &n);
    bool present = false;
    for (gsize i = 0; i < n; ++i) if (g_strcmp0(keys[i], captured) == 0) present = true;
    if (!present) {
        char **grown = g_new0(char *, n + 2);
        for (gsize i = 0; i < n; ++i) grown[i] = keys[i];
        grown[n] = g_strdup(captured);
        store_hanja_keys(a, grown);
        g_free(grown);
    }
    for (gsize i = 0; i < n; ++i) g_free(keys[i]);
    g_free(keys);
    refresh_hanja_keys(a);
}

/* ------------------------------------------------------------------ the window */

static GtkWidget *labelled_row(GtkGrid *grid, int row, const char *text, GtkWidget *control,
                               const char *why) {
    GtkWidget *label = gtk_label_new(text);
    gtk_widget_set_halign(label, GTK_ALIGN_START);
    gtk_grid_attach(grid, label, 0, row, 1, 1);
    gtk_grid_attach(grid, control, 1, row, 1, 1);
    if (why) {
        GtkWidget *note = gtk_label_new(why);
        gtk_style_context_add_class(gtk_widget_get_style_context(note), "dim-label");
        gtk_widget_set_halign(note, GTK_ALIGN_START);
        gtk_label_set_line_wrap(GTK_LABEL(note), TRUE);
        gtk_grid_attach(grid, note, 1, row + 1, 1, 1);
    }
    return control;
}

static void on_gs_changed_refresh(GSettings *gs, const gchar *key, gpointer user) {
    (void)gs; (void)key;
    hunmin_ibus_ui *a = user;
    refresh_dependencies(a);
    refresh_selection_keys_ui(a);
}

static gboolean on_window_focus_refresh(GtkWidget *w, GdkEventFocus *ev, gpointer user) {
    (void)w; (void)ev;
    hunmin_ibus_ui *a = user;
    refresh_dependencies(a);
    refresh_selection_keys_ui(a);
    return FALSE;
}

static void build_window(hunmin_ibus_ui *a) {
    a->window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(a->window), "hunmin 설정");
    /* Tall content is what makes a settings window feel heavy: the five rows fit
     * in a small window, and an explanation belongs on the control as a tooltip
     * rather than as a paragraph beside it. Only a STATE keeps a visible note
     * (the autoswitch row when its data is absent), because that one is a fact
     * the person cannot discover by hovering. */
    gtk_window_set_default_size(GTK_WINDOW(a->window), 360, -1);
    g_signal_connect(a->window, "destroy", G_CALLBACK(gtk_main_quit), NULL);

    GtkWidget *outer = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
    gtk_container_set_border_width(GTK_CONTAINER(outer), 16);
    gtk_container_add(GTK_CONTAINER(a->window), outer);

    GtkWidget *grid = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(grid), 8);
    gtk_grid_set_column_spacing(GTK_GRID(grid), 12);
    gtk_box_pack_start(GTK_BOX(outer), grid, FALSE, FALSE, 0);

    /* Row 1-2: layouts. */
    a->hangul_combo = gtk_combo_box_text_new();
    labelled_row(GTK_GRID(grid), 0, "한글 배열", a->hangul_combo, NULL);
    a->latin_combo = gtk_combo_box_text_new();
    labelled_row(GTK_GRID(grid), 1, "영어 배열", a->latin_combo, NULL);

    /* Row 3: the commit unit, with the reason it is a preference at all. */
    a->commit_combo = gtk_combo_box_text_new();
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(a->commit_combo), "word", "단어 단위");
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(a->commit_combo), "syllable", "음절 단위");
    gtk_widget_set_tooltip_text(a->commit_combo,
                                "두 값의 차이는 언제 전달되는가이고, 전달되는 글자는 같습니다.");
    labelled_row(GTK_GRID(grid), 2, "커밋 단위", a->commit_combo, NULL);

    /* Row 4: the automatic switch. Its value is a REQUEST: the engine refuses ON
     * without the English word list (B3), and the schema's description says so —
     * this window does not restate the data gate, it shows whether the data is
     * here at all. */
    a->autoswitch_check = gtk_check_button_new_with_label("자동 한/영 전환");
    const int status = a->ctx ? hunmin_ctx_autoswitch_data_status(a->ctx)
                              : HUNMIN_AUTOSWITCH_DATA_ERROR;
    const bool data = status == HUNMIN_AUTOSWITCH_DATA_READY;
    const char *unavailable = NULL;
    switch (status) {
    case HUNMIN_AUTOSWITCH_DATA_READY:
        break;
    case HUNMIN_AUTOSWITCH_DATA_MODES_BROKEN:
        unavailable = "사용할 수 없음: 사전(modes/en-US.json)을 읽을 수 없습니다.";
        break;
    case HUNMIN_AUTOSWITCH_DATA_RECOGNITION_MISSING:
        unavailable = "사용할 수 없음: 후보 데이터(candidate/lexicon.bin 등)가 설치되어 있지 않습니다.";
        break;
    case HUNMIN_AUTOSWITCH_DATA_RECOGNITION_BROKEN:
        unavailable = "사용할 수 없음: 후보 데이터를 읽을 수 없습니다.";
        break;
    case HUNMIN_AUTOSWITCH_DATA_ERROR:
        unavailable = "사용할 수 없음: 자동 전환 데이터를 확인할 수 없습니다.";
        break;
    case HUNMIN_AUTOSWITCH_DATA_MODES_MISSING:
    default:
        unavailable = "사용할 수 없음: 사전(modes/en-US.json)이 설치되어 있지 않습니다.";
        break;
    }
    gtk_widget_set_sensitive(a->autoswitch_check, data);
    (void)unavailable;
    labelled_row(GTK_GRID(grid), 3, "자동 전환", a->autoswitch_check, NULL);
    a->autoswitch_note = gtk_label_new("");
    gtk_style_context_add_class(gtk_widget_get_style_context(a->autoswitch_note), "dim-label");
    gtk_widget_set_halign(a->autoswitch_note, GTK_ALIGN_START);
    gtk_label_set_line_wrap(GTK_LABEL(a->autoswitch_note), TRUE);
    gtk_grid_attach(GTK_GRID(grid), a->autoswitch_note, 1, 4, 1, 1);
    a->auto_switch_mod_combo = special_mod_combo();
    labelled_row(GTK_GRID(grid), 5, "자동 전환 수정자", a->auto_switch_mod_combo, NULL);
    a->auto_mod_note = gtk_label_new("");
    gtk_style_context_add_class(gtk_widget_get_style_context(a->auto_mod_note), "dim-label");
    gtk_widget_set_halign(a->auto_mod_note, GTK_ALIGN_START);
    gtk_grid_attach(GTK_GRID(grid), a->auto_mod_note, 1, 6, 1, 1);
    a->voice_mod_combo = special_mod_combo();
    labelled_row(GTK_GRID(grid), 7, "음성 입력 수정자", a->voice_mod_combo, NULL);
    a->voice_mod_note = gtk_label_new("");
    gtk_style_context_add_class(gtk_widget_get_style_context(a->voice_mod_note), "dim-label");
    gtk_widget_set_halign(a->voice_mod_note, GTK_ALIGN_START);
    gtk_grid_attach(GTK_GRID(grid), a->voice_mod_note, 1, 8, 1, 1);

    /* FE24 candidate presentation and FE25 suggestion record rows (#462).
     * The record rows are hidden in builds without HUNMIN_SUGGESTION_RECORD:
     * that build creates no record files, so a reset control would be inert. */
    a->candidate_enabled_check = gtk_check_button_new_with_label("후보 제안");
    labelled_row(GTK_GRID(grid), 10, "후보 제안", a->candidate_enabled_check, NULL);
    a->candidate_note = gtk_label_new("");
    gtk_style_context_add_class(gtk_widget_get_style_context(a->candidate_note), "dim-label");
    gtk_widget_set_halign(a->candidate_note, GTK_ALIGN_START);
    gtk_label_set_line_wrap(GTK_LABEL(a->candidate_note), TRUE);
    gtk_grid_attach(GTK_GRID(grid), a->candidate_note, 1, 11, 1, 1);
    a->candidate_max_spin = gtk_spin_button_new_with_range(1, 8, 1);
    labelled_row(GTK_GRID(grid), 12, "후보 최대 개수", a->candidate_max_spin, NULL);
    a->candidate_list_max_spin = gtk_spin_button_new_with_range(0, 16, 1);
    labelled_row(GTK_GRID(grid), 13, "후보 목록 상한 (0=자동)", a->candidate_list_max_spin, NULL);
    a->candidate_show_exact_check = gtk_check_button_new_with_label("입력 원문 후보 표시");
    labelled_row(GTK_GRID(grid), 14, "입력 원문 후보 표시", a->candidate_show_exact_check, NULL);
    a->candidate_min_margin_spin = gtk_spin_button_new_with_range(0, 1000000000, 1000);
    labelled_row(GTK_GRID(grid), 15, "후보 최소 마진", a->candidate_min_margin_spin, NULL);
    /* #308/FE26 selection-key editor: validated shared-codec entry + per-rank
     * capture + reset + read-back status. */
    {
        GtkWidget *skbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
        GtkWidget *skline = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
        a->candidate_select_keys_entry = gtk_entry_new();
        gtk_widget_set_hexpand(a->candidate_select_keys_entry, TRUE);
        gtk_entry_set_placeholder_text(GTK_ENTRY(a->candidate_select_keys_entry), "F1,F2,,,,,,");
        gtk_widget_set_tooltip_text(a->candidate_select_keys_entry,
            "8 comma-separated slots (ranks 0..7): empty, F1..F12, Shift+F1..F12, "
            "U+XXXX, or Shift+U+XXXX (canonical US printable). Default F1,F2,,,,,,.");
        a->candidate_select_keys_rank = gtk_combo_box_text_new();
        for (int r = 0; r < 8; ++r) {
            char num[8];
            snprintf(num, sizeof num, "%d", r);
            gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(a->candidate_select_keys_rank), num, num);
        }
        gtk_combo_box_set_active(GTK_COMBO_BOX(a->candidate_select_keys_rank), 0);
        gtk_widget_set_tooltip_text(a->candidate_select_keys_rank, "Rank to fill on capture");
        a->candidate_select_keys_capture = gtk_button_new_with_label("입력");
        a->candidate_select_keys_reset = gtk_button_new_with_label("기본값");
        gtk_box_pack_start(GTK_BOX(skline), a->candidate_select_keys_entry, TRUE, TRUE, 0);
        gtk_box_pack_start(GTK_BOX(skline), a->candidate_select_keys_rank, FALSE, FALSE, 0);
        gtk_box_pack_start(GTK_BOX(skline), a->candidate_select_keys_capture, FALSE, FALSE, 0);
        gtk_box_pack_start(GTK_BOX(skline), a->candidate_select_keys_reset, FALSE, FALSE, 0);
        gtk_box_pack_start(GTK_BOX(skbox), skline, FALSE, FALSE, 0);
        a->candidate_select_keys_status = gtk_label_new("");
        gtk_style_context_add_class(gtk_widget_get_style_context(a->candidate_select_keys_status),
                                    "dim-label");
        gtk_widget_set_halign(a->candidate_select_keys_status, GTK_ALIGN_START);
        gtk_label_set_line_wrap(GTK_LABEL(a->candidate_select_keys_status), TRUE);
        gtk_box_pack_start(GTK_BOX(skbox), a->candidate_select_keys_status, FALSE, FALSE, 0);
        labelled_row(GTK_GRID(grid), 24, "후보 선택 키", skbox, NULL);
    }
    a->candidate_guard_dist0_check = gtk_check_button_new_with_label("거리 0 가드");
    labelled_row(GTK_GRID(grid), 16, "거리 0 가드", a->candidate_guard_dist0_check, NULL);
    a->candidate_guard_suppress_valid_check = gtk_check_button_new_with_label("유효 후보 억제 가드");
    labelled_row(GTK_GRID(grid), 17, "유효 후보 억제 가드",
                 a->candidate_guard_suppress_valid_check, NULL);
    a->candidate_edit_radius_check = gtk_check_button_new_with_label("편집 반경 1");
    labelled_row(GTK_GRID(grid), 18, "편집 반경 1", a->candidate_edit_radius_check, NULL);
#ifdef HUNMIN_SUGGESTION_RECORD
    a->suggestion_record_check = gtk_check_button_new_with_label("제안 기록");
    labelled_row(GTK_GRID(grid), 19, "제안 기록", a->suggestion_record_check, NULL);
    a->suggestion_reset_button = gtk_button_new_with_label("제안 기록 초기화");
    labelled_row(GTK_GRID(grid), 20, "제안 기록 초기화", a->suggestion_reset_button, NULL);
#endif

    /* Row 5: the language keys. */
    a->keys_list = gtk_list_box_new();
    gtk_list_box_set_selection_mode(GTK_LIST_BOX(a->keys_list), GTK_SELECTION_NONE);
    GtkWidget *keys_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    /* The list is capped, not the window: a person may add several keys, and a
     * window that grows with them moves the buttons out from under the pointer. */
    GtkWidget *keys_view = gtk_scrolled_window_new(NULL, NULL);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(keys_view), GTK_POLICY_NEVER,
                                   GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_max_content_height(GTK_SCROLLED_WINDOW(keys_view), 96);
    gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(keys_view), TRUE);
    gtk_widget_set_size_request(keys_view, -1, 72);
    gtk_container_add(GTK_CONTAINER(keys_view), a->keys_list);
    gtk_box_pack_start(GTK_BOX(keys_box), keys_view, TRUE, TRUE, 0);
    GtkWidget *add = gtk_button_new_with_label("키 추가");
    g_signal_connect(add, "clicked", G_CALLBACK(on_add_clicked), a);
    gtk_widget_set_halign(add, GTK_ALIGN_START);
    gtk_box_pack_start(GTK_BOX(keys_box), add, FALSE, FALSE, 0);
    gtk_widget_set_tooltip_text(keys_box,
                                "한 물리 키가 배열에 따라 다른 키심으로 오므로 보통 두 개가 필요합니다"
                                " (us: Alt_R, kr: Hangul). 여기 있는 키는 IBus의 전역 트리거에서도"
                                " 빠집니다.");
    labelled_row(GTK_GRID(grid), 21, "한/영 키", keys_box, NULL);
    /* #498: hanja-keys row, same validated capture/reset pattern. */
    a->hanja_keys_list = gtk_list_box_new();
    gtk_list_box_set_selection_mode(GTK_LIST_BOX(a->hanja_keys_list), GTK_SELECTION_NONE);
    GtkWidget *hkeys_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    GtkWidget *hkeys_view = gtk_scrolled_window_new(NULL, NULL);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(hkeys_view), GTK_POLICY_NEVER,
                                   GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_max_content_height(GTK_SCROLLED_WINDOW(hkeys_view), 96);
    gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(hkeys_view), TRUE);
    gtk_widget_set_size_request(hkeys_view, -1, 72);
    gtk_container_add(GTK_CONTAINER(hkeys_view), a->hanja_keys_list);
    gtk_box_pack_start(GTK_BOX(hkeys_box), hkeys_view, TRUE, TRUE, 0);
    GtkWidget *hadd = gtk_button_new_with_label("한자 키 추가");
    g_signal_connect(hadd, "clicked", G_CALLBACK(on_hanja_add_clicked), a);
    gtk_widget_set_halign(hadd, GTK_ALIGN_START);
    gtk_box_pack_start(GTK_BOX(hkeys_box), hadd, FALSE, FALSE, 0);
    labelled_row(GTK_GRID(grid), 22, "한자 키", hkeys_box, NULL);
    /* Reset action row (#498/FE26): resets every value row to schema defaults. */
    a->reset_all_button = gtk_button_new_with_label("기본값으로 되돌리기");
    g_signal_connect(a->reset_all_button, "clicked", G_CALLBACK(on_reset_all_clicked), a);
    gtk_widget_set_halign(a->reset_all_button, GTK_ALIGN_START);
    labelled_row(GTK_GRID(grid), 23, "초기화", a->reset_all_button, NULL);

    a->status = gtk_label_new("");
    gtk_widget_set_no_show_all(a->status, TRUE);
    gtk_widget_set_visible(a->status, FALSE);
    gtk_widget_set_halign(a->status, GTK_ALIGN_START);
    gtk_label_set_line_wrap(GTK_LABEL(a->status), TRUE);
    gtk_box_pack_start(GTK_BOX(outer), a->status, FALSE, FALSE, 0);

    GtkWidget *close = gtk_button_new_with_label("닫기");
    g_signal_connect_swapped(close, "clicked", G_CALLBACK(gtk_widget_destroy), a->window);
    gtk_widget_set_halign(close, GTK_ALIGN_END);
    gtk_box_pack_start(GTK_BOX(outer), close, FALSE, FALSE, 0);

    /* The rows are read once at build time; the engine is the live reader. A
     * change here is written immediately (no OK/Apply), which is what §FE17's
     * live-apply ruling means from the window's side. */
    reload_layouts(a);
    char *unit = g_settings_get_string(a->gs, "commit-unit");
    gtk_combo_box_set_active_id(GTK_COMBO_BOX(a->commit_combo), unit);
    g_free(unit);
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(a->autoswitch_check),
                                 g_settings_get_boolean(a->gs, "autoswitch"));
    char *auto_mod = g_settings_get_string(a->gs, "auto-switch-mod");
    char *voice_mod = g_settings_get_string(a->gs, "voice-mod");
    gtk_combo_box_set_active_id(GTK_COMBO_BOX(a->auto_switch_mod_combo), auto_mod);
    gtk_combo_box_set_active_id(GTK_COMBO_BOX(a->voice_mod_combo), voice_mod);
    g_free(auto_mod);
    g_free(voice_mod);
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(a->candidate_enabled_check),
                                 g_settings_get_boolean(a->gs, "candidate-enabled"));
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(a->candidate_max_spin),
                              g_settings_get_int(a->gs, "candidate-max"));
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(a->candidate_min_margin_spin),
                              g_settings_get_int(a->gs, "candidate-min-margin-milli"));
    {
        char *sk = g_settings_get_string(a->gs, "candidate-select-keys");
        gtk_entry_set_text(GTK_ENTRY(a->candidate_select_keys_entry),
                           sk && *sk ? sk : HUNMIN_CANDIDATE_SELECT_KEYS_DEFAULT);
        g_free(sk);
    }
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(a->candidate_list_max_spin),
                              g_settings_get_int(a->gs, "candidate-list-max"));
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(a->candidate_show_exact_check),
                                 g_settings_get_boolean(a->gs, "candidate-show-exact"));
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(a->candidate_guard_dist0_check),
                                 g_settings_get_boolean(a->gs, "candidate-guard-dist0"));
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(a->candidate_guard_suppress_valid_check),
                                 g_settings_get_boolean(a->gs, "candidate-guard-suppress-valid"));
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(a->candidate_edit_radius_check),
                                 g_settings_get_boolean(a->gs, "candidate-edit-radius"));
    if (a->suggestion_record_check)
        gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(a->suggestion_record_check),
                                     g_settings_get_boolean(a->gs, "suggestion-record"));
    refresh_keys(a);
    refresh_hanja_keys(a);
    refresh_dependencies(a);

    g_signal_connect(a->hangul_combo, "changed", G_CALLBACK(on_hangul_changed), a);
    g_signal_connect(a->latin_combo, "changed", G_CALLBACK(on_latin_changed), a);
    g_signal_connect(a->commit_combo, "changed", G_CALLBACK(on_commit_changed), a);
    g_signal_connect(a->autoswitch_check, "toggled", G_CALLBACK(on_autoswitch_toggled), a);
    g_signal_connect(a->auto_switch_mod_combo, "changed",
                     G_CALLBACK(on_auto_switch_mod_changed), a);
    g_signal_connect(a->voice_mod_combo, "changed",
                     G_CALLBACK(on_voice_mod_changed), a);
    g_signal_connect(a->candidate_enabled_check, "toggled",
                     G_CALLBACK(on_candidate_enabled_toggled), a);
    g_signal_connect(a->candidate_max_spin, "value-changed",
                     G_CALLBACK(on_candidate_max_changed), a);
    g_signal_connect(a->candidate_min_margin_spin, "value-changed",
                     G_CALLBACK(on_candidate_min_margin_changed), a);
    g_signal_connect(a->candidate_list_max_spin, "value-changed",
                     G_CALLBACK(on_candidate_list_max_changed), a);
    g_signal_connect(a->candidate_show_exact_check, "toggled",
                     G_CALLBACK(on_candidate_show_exact_toggled), a);
    g_signal_connect(a->candidate_guard_dist0_check, "toggled",
                     G_CALLBACK(on_candidate_guard_dist0_toggled), a);
    g_signal_connect(a->candidate_guard_suppress_valid_check, "toggled",
                     G_CALLBACK(on_candidate_guard_suppress_toggled), a);
    g_signal_connect(a->candidate_edit_radius_check, "toggled",
                     G_CALLBACK(on_candidate_edit_radius_toggled), a);
    g_signal_connect(a->candidate_select_keys_entry, "changed",
                     G_CALLBACK(on_candidate_select_keys_changed), a);
    g_signal_connect(a->candidate_select_keys_capture, "clicked",
                     G_CALLBACK(on_candidate_select_capture_clicked), a);
    g_signal_connect(a->candidate_select_keys_reset, "clicked",
                     G_CALLBACK(on_candidate_select_keys_reset_clicked), a);
    /* GSettings changed and window focus refresh dependency/readback rows. */
    g_signal_connect(a->gs, "changed", G_CALLBACK(on_gs_changed_refresh), a);
    g_signal_connect(a->window, "focus-in-event", G_CALLBACK(on_window_focus_refresh), a);
#ifdef HUNMIN_SUGGESTION_RECORD
    if (a->suggestion_record_check)
        g_signal_connect(a->suggestion_record_check, "toggled",
                         G_CALLBACK(on_suggestion_record_toggled), a);
    if (a->suggestion_reset_button)
        g_signal_connect(a->suggestion_reset_button, "clicked",
                         G_CALLBACK(on_suggestion_reset_clicked), a);
#endif

    gtk_widget_show_all(a->window);
}


/* ------------------------------------------------------------- the public API */

hunmin_ibus_ui *hunmin_ibus_ui_new(GSettings *gs, hunmin_ctx *ctx) {
    hunmin_ibus_ui *ui = g_new0(hunmin_ibus_ui, 1);
    ui->gs = g_object_ref(gs);
    ui->ctx = ctx;
    build_window(ui);
    return ui;
}

void hunmin_ibus_ui_free(hunmin_ibus_ui *ui) {
    if (!ui) return;
    /* Disconnect the GSettings "changed" handler bound to this UI before the
     * UI is freed; the GSettings object outlives a temporary window (and the
     * persistent test store), so a dangling user pointer would be a
     * use-after-free on the next external write. */
    if (ui->gs) g_signal_handlers_disconnect_by_data(ui->gs, ui);
    if (ui->window && gtk_widget_get_toplevel(ui->window) == ui->window)
        gtk_widget_destroy(ui->window);
    g_clear_object(&ui->gs);
    g_free(ui);
}

GtkWidget *hunmin_ibus_ui_window(hunmin_ibus_ui *ui) { return ui ? ui->window : NULL; }

GtkWidget *hunmin_ibus_ui_layout_combo(hunmin_ibus_ui *ui, const char *mode) {
    if (!ui) return NULL;
    return g_strcmp0(mode, "latin") == 0 ? ui->latin_combo : ui->hangul_combo;
}

GtkWidget *hunmin_ibus_ui_commit_combo(hunmin_ibus_ui *ui) { return ui ? ui->commit_combo : NULL; }
GtkWidget *hunmin_ibus_ui_autoswitch(hunmin_ibus_ui *ui) {
    return ui ? ui->autoswitch_check : NULL;
}
GtkWidget *hunmin_ibus_ui_auto_switch_mod(hunmin_ibus_ui *ui) {
    return ui ? ui->auto_switch_mod_combo : NULL;
}
GtkWidget *hunmin_ibus_ui_voice_mod(hunmin_ibus_ui *ui) {
    return ui ? ui->voice_mod_combo : NULL;
}
GtkWidget *hunmin_ibus_ui_keys_list(hunmin_ibus_ui *ui) { return ui ? ui->keys_list : NULL; }
GtkWidget *hunmin_ibus_ui_candidate_enabled(hunmin_ibus_ui *ui) {
    return ui ? ui->candidate_enabled_check : NULL;
}
GtkWidget *hunmin_ibus_ui_candidate_max(hunmin_ibus_ui *ui) {
    return ui ? ui->candidate_max_spin : NULL;
}
GtkWidget *hunmin_ibus_ui_candidate_min_margin(hunmin_ibus_ui *ui) {
    return ui ? ui->candidate_min_margin_spin : NULL;
}
GtkWidget *hunmin_ibus_ui_candidate_list_max(hunmin_ibus_ui *ui) {
    return ui ? ui->candidate_list_max_spin : NULL;
}
GtkWidget *hunmin_ibus_ui_candidate_show_exact(hunmin_ibus_ui *ui) {
    return ui ? ui->candidate_show_exact_check : NULL;
}
GtkWidget *hunmin_ibus_ui_candidate_guard_dist0(hunmin_ibus_ui *ui) {
    return ui ? ui->candidate_guard_dist0_check : NULL;
}
GtkWidget *hunmin_ibus_ui_candidate_guard_suppress_valid(hunmin_ibus_ui *ui) {
    return ui ? ui->candidate_guard_suppress_valid_check : NULL;
}
GtkWidget *hunmin_ibus_ui_candidate_edit_radius(hunmin_ibus_ui *ui) {
    return ui ? ui->candidate_edit_radius_check : NULL;
}
GtkWidget *hunmin_ibus_ui_suggestion_record(hunmin_ibus_ui *ui) {
    return ui ? ui->suggestion_record_check : NULL;
}
GtkWidget *hunmin_ibus_ui_suggestion_reset(hunmin_ibus_ui *ui) {
    return ui ? ui->suggestion_reset_button : NULL;
}
GtkWidget *hunmin_ibus_ui_hanja_keys_list(hunmin_ibus_ui *ui) {
    return ui ? ui->hanja_keys_list : NULL;
}
GtkWidget *hunmin_ibus_ui_candidate_select_keys(hunmin_ibus_ui *ui) {
    return ui ? ui->candidate_select_keys_entry : NULL;
}
GtkWidget *hunmin_ibus_ui_candidate_select_keys_status(hunmin_ibus_ui *ui) {
    return ui ? ui->candidate_select_keys_status : NULL;
}
GtkWidget *hunmin_ibus_ui_candidate_select_keys_reset(hunmin_ibus_ui *ui) {
    return ui ? ui->candidate_select_keys_reset : NULL;
}
GtkWidget *hunmin_ibus_ui_candidate_select_keys_rank(hunmin_ibus_ui *ui) {
    return ui ? ui->candidate_select_keys_rank : NULL;
}
GtkWidget *hunmin_ibus_ui_candidate_select_keys_capture(hunmin_ibus_ui *ui) {
    return ui ? ui->candidate_select_keys_capture : NULL;
}
GtkWidget *hunmin_ibus_ui_reset_all(hunmin_ibus_ui *ui) {
    return ui ? ui->reset_all_button : NULL;
}
void hunmin_ibus_ui_refresh(hunmin_ibus_ui *ui) {
    if (!ui) return;
    if (ui->candidate_enabled_check)
        gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(ui->candidate_enabled_check),
                                     g_settings_get_boolean(ui->gs, "candidate-enabled"));
    if (ui->candidate_max_spin)
        gtk_spin_button_set_value(GTK_SPIN_BUTTON(ui->candidate_max_spin),
                                  g_settings_get_int(ui->gs, "candidate-max"));
    if (ui->candidate_min_margin_spin)
        gtk_spin_button_set_value(GTK_SPIN_BUTTON(ui->candidate_min_margin_spin),
                                  g_settings_get_int(ui->gs, "candidate-min-margin-milli"));
    if (ui->candidate_list_max_spin)
        gtk_spin_button_set_value(GTK_SPIN_BUTTON(ui->candidate_list_max_spin),
                                  g_settings_get_int(ui->gs, "candidate-list-max"));
    if (ui->candidate_show_exact_check)
        gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(ui->candidate_show_exact_check),
                                     g_settings_get_boolean(ui->gs, "candidate-show-exact"));
    if (ui->candidate_guard_dist0_check)
        gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(ui->candidate_guard_dist0_check),
                                     g_settings_get_boolean(ui->gs, "candidate-guard-dist0"));
    if (ui->candidate_guard_suppress_valid_check)
        gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(ui->candidate_guard_suppress_valid_check),
                                     g_settings_get_boolean(ui->gs, "candidate-guard-suppress-valid"));
    if (ui->candidate_edit_radius_check)
        gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(ui->candidate_edit_radius_check),
                                     g_settings_get_boolean(ui->gs, "candidate-edit-radius"));
    if (ui->candidate_select_keys_entry) {
        char *sk = g_settings_get_string(ui->gs, "candidate-select-keys");
        if (!gtk_widget_has_focus(ui->candidate_select_keys_entry))
            gtk_entry_set_text(GTK_ENTRY(ui->candidate_select_keys_entry),
                               sk && *sk ? sk : HUNMIN_CANDIDATE_SELECT_KEYS_DEFAULT);
        g_free(sk);
    }
    if (ui->candidate_list_max_spin)
        gtk_spin_button_set_value(GTK_SPIN_BUTTON(ui->candidate_list_max_spin),
                                  g_settings_get_int(ui->gs, "candidate-list-max"));
    if (ui->candidate_show_exact_check)
        gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(ui->candidate_show_exact_check),
                                     g_settings_get_boolean(ui->gs, "candidate-show-exact"));
    if (ui->candidate_guard_dist0_check)
        gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(ui->candidate_guard_dist0_check),
                                     g_settings_get_boolean(ui->gs, "candidate-guard-dist0"));
    if (ui->candidate_guard_suppress_valid_check)
        gtk_toggle_button_set_active(
            GTK_TOGGLE_BUTTON(ui->candidate_guard_suppress_valid_check),
            g_settings_get_boolean(ui->gs, "candidate-guard-suppress-valid"));
    if (ui->candidate_edit_radius_check)
        gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(ui->candidate_edit_radius_check),
                                     g_settings_get_boolean(ui->gs, "candidate-edit-radius"));
    if (ui->suggestion_record_check)
        gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(ui->suggestion_record_check),
                                     g_settings_get_boolean(ui->gs, "suggestion-record"));
    refresh_keys(ui);
    refresh_hanja_keys(ui);
    refresh_dependencies(ui);
}

int hunmin_ibus_ui_hanja_key(hunmin_ibus_ui *ui, guint keyval, guint gdk_state) {
    if (!ui) return 0;
    char *entry = hunmin_ibus_key_entry_from_event(
        keyval, (gdk_state & GDK_SHIFT_MASK) != 0, (gdk_state & GDK_CONTROL_MASK) != 0,
        (gdk_state & GDK_MOD1_MASK) != 0, (gdk_state & GDK_SUPER_MASK) != 0,
        (gdk_state & GDK_HYPER_MASK) != 0);
    if (!entry) return 0;
    bool ok = false;
    if (hunmin_ibus_stored_key_ok(entry, &ok) || !ok) {
        g_free(entry);
        return 0;
    }
    gsize n = 0;
    char **keys = stored_hanja_keys(ui, &n);
    for (gsize i = 0; i < n; ++i) {
        if (g_strcmp0(keys[i], entry) == 0) {
            g_strfreev(keys);
            g_free(entry);
            return 0;
        }
    }
    char **grown = g_new0(char *, n + 2);
    for (gsize i = 0; i < n; ++i) grown[i] = keys[i];
    grown[n] = entry;
    store_hanja_keys(ui, grown);
    g_free(grown);
    for (gsize i = 0; i < n; ++i) g_free(keys[i]);
    g_free(keys);
    refresh_hanja_keys(ui);
    return 1;
}

void hunmin_ibus_ui_remove_hanja_key_at(hunmin_ibus_ui *ui, guint index) {
    if (!ui) return;
    gsize n = 0;
    char **keys = stored_hanja_keys(ui, &n);
    if (index < n) {
        g_free(keys[index]);
        for (gsize j = index; j + 1 < n; ++j) keys[j] = keys[j + 1];
        keys[n - 1] = NULL;
        store_hanja_keys(ui, keys);
    }
    g_strfreev(keys);
    refresh_hanja_keys(ui);
}

int hunmin_ibus_ui_suggestion_key(hunmin_ibus_ui *ui, guint keyval, guint gdk_state) {
    if (!ui) return 0;
    char *entry = hunmin_ibus_key_entry_from_event(
        keyval, (gdk_state & GDK_SHIFT_MASK) != 0, (gdk_state & GDK_CONTROL_MASK) != 0,
        (gdk_state & GDK_MOD1_MASK) != 0, (gdk_state & GDK_SUPER_MASK) != 0,
        (gdk_state & GDK_HYPER_MASK) != 0);
    if (!entry) return 0;
    bool ok = false;
    if (hunmin_ibus_stored_key_ok(entry, &ok) && !ok) {
        g_free(entry);
        return 0;
    }
    if (!ok) {
        g_free(entry);
        return 0;
    }
    gsize n = 0;
    char **keys = stored_keys(ui, &n);
    for (gsize i = 0; i < n; ++i) {
        if (g_strcmp0(keys[i], entry) == 0) {
            g_strfreev(keys);
            g_free(entry);
            return 0;
        }
    }
    char **grown = g_new0(char *, n + 2);
    for (gsize i = 0; i < n; ++i) grown[i] = keys[i];
    grown[n] = entry;
    store_keys(ui, grown);
    g_free(grown);
    for (gsize i = 0; i < n; ++i) g_free(keys[i]);
    g_free(keys);
    refresh_keys(ui);
    return 1;
}

void hunmin_ibus_ui_remove_key_at(hunmin_ibus_ui *ui, guint index) {
    if (!ui) return;
    gsize n = 0;
    char **keys = stored_keys(ui, &n);
    if (index < n) {
        g_free(keys[index]);
        for (gsize j = index; j + 1 < n; ++j) keys[j] = keys[j + 1];
        keys[n - 1] = NULL;
        store_keys(ui, keys);
    }
    g_strfreev(keys);
    refresh_keys(ui);
}
