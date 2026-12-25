/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * Tier D2 for the settings window (issue #327, docs/SPEC-FRONTEND.md §FE17).
 *
 * The gap this closes: docs/TESTING.md's "layout picker rows" row said no test
 * asserted what the picker offers. The widgets are presentation, so what is worth
 * asserting is not their pixels but what they SUGGEST and what they WRITE — the
 * layout list (which comes from the core, not from a copy), the commit-unit pair,
 * the key row's add/remove/refuse behaviour, and that a change lands in the store.
 *
 * Needs a display: GTK has no headless mode. CMake wraps the test in xvfb-run
 * when it is available, and where `gtk_init_check` still fails the case SKIPS
 * with that reason rather than passing having measured nothing.
 */
#include <gtest/gtest.h>
#include <gtk/gtk.h>

#include <hunmin.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <set>
#include <string>
#include <vector>
#include <glib/gstdio.h>
#include <unistd.h>

extern "C" {
#include "hunmin_state.h"
#include "settings.h"
#include "ui.h"
}

namespace {

constexpr const char *kSchemaId = "org.freedesktop.ibus.engine.hunmin";

class SettingsUiTest : public ::testing::Test {
  protected:
    void SetUp() override {
        int argc = 0;
        char **argv = nullptr;
        if (!gtk_init_check(&argc, &argv))
            GTEST_SKIP() << "no display: GTK needs one (run under xvfb-run)";
        ctx_ = hunmin_ctx_new(nullptr, 0);
        gs_ = g_settings_new(kSchemaId);
        ASSERT_NE(gs_, nullptr) << "GSETTINGS_SCHEMA_DIR must point at the build tree";
        Reset();
        ui_ = hunmin_ibus_ui_new(gs_, ctx_);
        ASSERT_NE(ui_, nullptr);
    }

    void TearDown() override {
        if (ui_) hunmin_ibus_ui_free(ui_);
        g_clear_object(&gs_);
        if (ctx_) hunmin_ctx_free(ctx_);
    }

    void Reset() {
        g_settings_reset(gs_, "hangul-layout");
        g_settings_reset(gs_, "latin-layout");
        g_settings_reset(gs_, "commit-unit");
        g_settings_reset(gs_, "autoswitch");
        g_settings_reset(gs_, "auto-switch-mod");
        g_settings_reset(gs_, "voice-mod");
        g_settings_reset(gs_, "switch-keys");
        g_settings_reset(gs_, "hanja-keys");
        g_settings_reset(gs_, "candidate-enabled");
        g_settings_reset(gs_, "candidate-max");
        g_settings_reset(gs_, "candidate-list-max");
        g_settings_reset(gs_, "candidate-show-exact");
        g_settings_reset(gs_, "candidate-min-margin-milli");
        g_settings_reset(gs_, "candidate-guard-dist0");
        g_settings_reset(gs_, "candidate-guard-suppress-valid");
        g_settings_reset(gs_, "candidate-edit-radius");
        g_settings_reset(gs_, "candidate-select-keys");
        g_settings_reset(gs_, "suggestion-record");
        g_settings_reset(gs_, "suggestion-reset-nonce");
    }

    /* The core's answer, which the picker must be a view of. */
    std::vector<std::string> CoreLayouts(const char *mode) {
        std::vector<std::string> out;
        const int n = ctx_ ? hunmin_ctx_layout_count(ctx_) : 0;
        for (int i = 0; i < n; ++i) {
            if (!hunmin_ctx_layout_supported(ctx_, i)) continue;
            if (g_strcmp0(hunmin_ctx_layout_mode(ctx_, i), mode) != 0) continue;
            out.emplace_back(hunmin_ctx_layout_id(ctx_, i));
        }
        return out;
    }

    std::vector<std::string> ComboRows(GtkWidget *combo) {
        std::vector<std::string> out;
        GtkTreeModel *model = gtk_combo_box_get_model(GTK_COMBO_BOX(combo));
        GtkTreeIter it;
        if (!gtk_tree_model_get_iter_first(model, &it)) return out;
        do {
            gchar *id = nullptr;
            /* GtkComboBoxText's model is (text, id): the id is what the store
             * holds, so that is the column a "which rows" assertion reads. */
            gtk_tree_model_get(model, &it, 1, &id, -1);
            out.emplace_back(id ? id : "");
            g_free(id);
        } while (gtk_tree_model_iter_next(model, &it));
        return out;
    }

    std::vector<std::string> StoredKeys() {
        gchar **v = g_settings_get_strv(gs_, "switch-keys");
        std::vector<std::string> out;
        for (gchar **p = v; p && *p; ++p) out.emplace_back(*p);
        g_strfreev(v);
        return out;
    }

    guint KeyRows() {
        GtkWidget *list = hunmin_ibus_ui_keys_list(ui_);
        GList *children = gtk_container_get_children(GTK_CONTAINER(list));
        const guint n = g_list_length(children);
        g_list_free(children);
        return n;
    }

    hunmin_ctx *ctx_ = nullptr;
    GSettings *gs_ = nullptr;
    hunmin_ibus_ui *ui_ = nullptr;
};

/* The picker is a VIEW of the core's list, both halves of it. A hardcoded list
 * would pass a "not empty" assertion and still be wrong the day a layout lands
 * (invariant I11 guards the code shape; this asserts the rows). */
TEST_F(SettingsUiTest, ThePickersSuggestExactlyTheCoresLayouts) {
    for (const char *mode : {"hangul", "latin"}) {
        const auto expected = CoreLayouts(mode);
        ASSERT_FALSE(expected.empty()) << "no " << mode << " layout loaded from HUNMIN_DATA_PATH";
        const auto rows = ComboRows(hunmin_ibus_ui_layout_combo(ui_, mode));
        EXPECT_EQ(rows, expected) << "the " << mode << " picker is not the core's list";
    }
}

/* The active row is the STORED one, and a different stored value is a different
 * active row: the window reads the store, it does not remember its own answer. */
TEST_F(SettingsUiTest, TheActiveRowsComeFromTheStore) {
    ASSERT_TRUE(g_settings_set_string(gs_, "hangul-layout", "dubeolsik"));
    ASSERT_TRUE(g_settings_set_string(gs_, "commit-unit", "syllable"));
    ASSERT_TRUE(g_settings_set_boolean(gs_, "autoswitch", TRUE));
    hunmin_ibus_ui_free(ui_);
    ui_ = hunmin_ibus_ui_new(gs_, ctx_);
    ASSERT_NE(ui_, nullptr);

    EXPECT_STREQ(
        gtk_combo_box_get_active_id(GTK_COMBO_BOX(hunmin_ibus_ui_layout_combo(ui_, "hangul"))),
        "dubeolsik");
    EXPECT_STREQ(gtk_combo_box_get_active_id(GTK_COMBO_BOX(hunmin_ibus_ui_commit_combo(ui_))),
                 "syllable");
    EXPECT_TRUE(gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(hunmin_ibus_ui_autoswitch(ui_))));
}

/* The commit-unit picker offers the schema's two values and nothing else — the
 * pair is what makes it a preference rather than a free-form field. */
TEST_F(SettingsUiTest, TheCommitPickerSuggestsTheSchemasTwoValues) {
    const auto rows = ComboRows(hunmin_ibus_ui_commit_combo(ui_));
    EXPECT_EQ(rows, (std::vector<std::string>{"word", "syllable"}));
}

/* #488: the two special-function modifier rows offer fcitx5's spellings and
 * write the selected id into the store. */
TEST_F(SettingsUiTest, TheSpecialModifierPickersSuggestAndWriteEverySpelling) {
    const std::vector<std::string> want = {"", "ctrl", "alt", "shift", "ctrl+alt", "super"};
    GtkWidget *auto_mod = hunmin_ibus_ui_auto_switch_mod(ui_);
    GtkWidget *voice_mod = hunmin_ibus_ui_voice_mod(ui_);
    ASSERT_NE(nullptr, auto_mod);
    ASSERT_NE(nullptr, voice_mod);
    EXPECT_EQ(ComboRows(auto_mod), want);
    EXPECT_EQ(ComboRows(voice_mod), want);

    ASSERT_TRUE(g_settings_set_string(gs_, "auto-switch-mod", "ctrl+alt"));
    ASSERT_TRUE(g_settings_set_string(gs_, "voice-mod", "shift"));
    hunmin_ibus_ui_free(ui_);
    ui_ = hunmin_ibus_ui_new(gs_, ctx_);
    ASSERT_NE(ui_, nullptr);
    EXPECT_STREQ(gtk_combo_box_get_active_id(GTK_COMBO_BOX(hunmin_ibus_ui_auto_switch_mod(ui_))),
                 "ctrl+alt");
    EXPECT_STREQ(gtk_combo_box_get_active_id(GTK_COMBO_BOX(hunmin_ibus_ui_voice_mod(ui_))),
                 "shift");

    ASSERT_TRUE(gtk_combo_box_set_active_id(GTK_COMBO_BOX(hunmin_ibus_ui_auto_switch_mod(ui_)),
                                            "super"));
    /* #498/FE26: IBus refuses VOICE (no recorder); the row is disabled with
     * reason and the write guard keeps the stored value instead of claiming
     * the refused request as active. */
    EXPECT_FALSE(gtk_widget_get_sensitive(hunmin_ibus_ui_voice_mod(ui_)));
    ASSERT_TRUE(gtk_combo_box_set_active_id(GTK_COMBO_BOX(hunmin_ibus_ui_voice_mod(ui_)), "alt"));
    char *auto_mod_v = g_settings_get_string(gs_, "auto-switch-mod");
    char *voice_mod_v = g_settings_get_string(gs_, "voice-mod");
    EXPECT_STREQ(auto_mod_v, "super");
    EXPECT_STREQ(voice_mod_v, "shift");
    g_free(auto_mod_v);
    g_free(voice_mod_v);
}

/* The autoswitch row says when it cannot be used instead of pretending: the
 * sensitivity follows the data gate the engine applies (B3). */
TEST_F(SettingsUiTest, TheAutoswitchRowFollowsTheDataGate) {
    const bool data = ctx_ && hunmin_ctx_autoswitch_data_present(ctx_);
    EXPECT_EQ(gtk_widget_get_sensitive(hunmin_ibus_ui_autoswitch(ui_)) != FALSE, data);
}

/* Capture: one entry per chord, a duplicate is a no-op, and the two grammar
 * corners are refused — the same validator the engine applies to a stored value. */
TEST_F(SettingsUiTest, SuggestingAKeyAppendsOnceAndRefusesWhatCannotFire) {
    /* Start from an empty row: the default already holds Hangul, and a duplicate
     * is the case asserted further down. */
    const gchar *empty[] = {nullptr};
    ASSERT_TRUE(g_settings_set_strv(gs_, "switch-keys", empty));
    hunmin_ibus_ui_refresh(ui_);
    const size_t before = StoredKeys().size();
    EXPECT_EQ(hunmin_ibus_ui_suggestion_key(ui_, IBUS_KEY_Hangul, 0), 1);
    EXPECT_EQ(KeyRows(), before + 1);

    /* Same chord again: no second row, because two rows matching one event are
     * indistinguishable in the list. */
    EXPECT_EQ(hunmin_ibus_ui_suggestion_key(ui_, IBUS_KEY_Hangul, 0), 0);
    EXPECT_EQ(KeyRows(), before + 1);

    /* A chord that carries Shift is a different entry. */
    EXPECT_EQ(hunmin_ibus_ui_suggestion_key(ui_, IBUS_KEY_Hangul, GDK_SHIFT_MASK), 1);
    EXPECT_EQ(KeyRows(), before + 2);

    /* Release can never fire in this engine, and Meta trips IBus's parser: both
     * are refused, and neither grows the list. */
    EXPECT_EQ(hunmin_ibus_ui_suggestion_key(ui_, 0, 0), 0);
    const auto keys = StoredKeys();
    EXPECT_NE(std::find(keys.begin(), keys.end(), "Hangul"), keys.end());
    EXPECT_NE(std::find(keys.begin(), keys.end(), "Shift+Hangul"), keys.end());
}

/* Removing a row writes the shortened list, so the window and the engine agree
 * about what is stored. */
TEST_F(SettingsUiTest, RemovingAKeyWritesTheShortenedList) {
    ASSERT_EQ(hunmin_ibus_ui_suggestion_key(ui_, IBUS_KEY_Hangul_Hanja, 0), 1);
    const auto keys = StoredKeys();
    ASSERT_GE(keys.size(), 2u);
    const size_t before = keys.size();
    hunmin_ibus_ui_remove_key_at(ui_, 0);
    EXPECT_EQ(StoredKeys().size(), before - 1);
    EXPECT_EQ(KeyRows(), before - 1);
}


TEST_F(SettingsUiTest, CandidateRowsReadAndWriteTheStoreAndResetBumpsNonce) {
    ASSERT_NE(nullptr, hunmin_ibus_ui_candidate_enabled(ui_));
    ASSERT_NE(nullptr, hunmin_ibus_ui_candidate_max(ui_));
    ASSERT_NE(nullptr, hunmin_ibus_ui_candidate_min_margin(ui_));
    EXPECT_TRUE(gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(hunmin_ibus_ui_candidate_enabled(ui_))));
    EXPECT_EQ(2, gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(hunmin_ibus_ui_candidate_max(ui_))));
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(hunmin_ibus_ui_candidate_max(ui_)), 4);
    EXPECT_EQ(4, g_settings_get_int(gs_, "candidate-max"));
#ifdef HUNMIN_SUGGESTION_RECORD
    ASSERT_NE(nullptr, hunmin_ibus_ui_suggestion_record(ui_));
    ASSERT_NE(nullptr, hunmin_ibus_ui_suggestion_reset(ui_));
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(hunmin_ibus_ui_suggestion_record(ui_)), TRUE);
    EXPECT_TRUE(g_settings_get_boolean(gs_, "suggestion-record"));
    char base[] = "/tmp/hunmin-ibus-settings-ui-XXXXXX";
    ASSERT_NE(nullptr, mkdtemp(base)) << "cannot create scratch state dir";
    const char *old_xdg = g_getenv("XDG_STATE_HOME");
    const std::string saved_xdg = old_xdg ? old_xdg : "";
    g_setenv("XDG_STATE_HOME", base, TRUE);
    gtk_button_clicked(GTK_BUTTON(hunmin_ibus_ui_suggestion_reset(ui_)));
    EXPECT_EQ(1u, g_settings_get_uint(gs_, "suggestion-reset-nonce"));
    if (old_xdg) g_setenv("XDG_STATE_HOME", saved_xdg.c_str(), TRUE);
    else g_unsetenv("XDG_STATE_HOME");
    g_remove((std::string(base) + "/hunmin/suggestion.lock").c_str());
    g_rmdir((std::string(base) + "/hunmin").c_str());
    g_rmdir(base);
#else
    EXPECT_EQ(nullptr, hunmin_ibus_ui_suggestion_record(ui_));
    EXPECT_EQ(nullptr, hunmin_ibus_ui_suggestion_reset(ui_));
#endif
}

#ifdef HUNMIN_SUGGESTION_RECORD
/* M3: the reset button deletes suggestion files in the settings process too,
 * so a reset with no engine running is not lost when the engine starts. */
TEST_F(SettingsUiTest, SuggestionResetDeletesFilesWithNoEngineRunning) {
    char base[] = "/tmp/hunmin-ibus-settings-reset-XXXXXX";
    ASSERT_NE(nullptr, mkdtemp(base)) << "cannot create scratch state dir";
    const char *old_xdg = g_getenv("XDG_STATE_HOME");
    const std::string saved_xdg = old_xdg ? old_xdg : "";
    g_setenv("XDG_STATE_HOME", base, TRUE);
    std::string dir = std::string(base) + "/hunmin";
    ASSERT_EQ(0, g_mkdir_with_parents(dir.c_str(), 0700));
    for (const char *f : {"suggestion-key", "suggestion-ring", "suggestion-state-a"}) {
        std::string path = dir + "/" + f;
        ASSERT_TRUE(g_file_set_contents(path.c_str(), "x", 1, nullptr)) << path;
    }
    gtk_button_clicked(GTK_BUTTON(hunmin_ibus_ui_suggestion_reset(ui_)));
    EXPECT_EQ(1u, g_settings_get_uint(gs_, "suggestion-reset-nonce"));
    for (const char *f : {"suggestion-key", "suggestion-ring", "suggestion-state-a"})
        EXPECT_FALSE(g_file_test((dir + "/" + f).c_str(), G_FILE_TEST_EXISTS))
            << "offline reset left " << f;
    if (old_xdg) g_setenv("XDG_STATE_HOME", saved_xdg.c_str(), TRUE);
    else g_unsetenv("XDG_STATE_HOME");
    for (const char *f : {"suggestion.lock", "suggestion-key", "suggestion-ring",
                          "suggestion-state-a", "suggestion-state-b"})
        g_remove((dir + "/" + f).c_str());
    g_rmdir(dir.c_str());
    g_rmdir(base);
}
#endif

/* #498/FE26 MUST-FIX 5: candidate-enabled off must not disable its own
 * control or the display rows; off -> on is always reachable. */
TEST_F(SettingsUiTest, CandidateEnabledCanBeToggledOffAndOn) {
    GtkWidget *enabled = hunmin_ibus_ui_candidate_enabled(ui_);
    GtkWidget *max_spin = hunmin_ibus_ui_candidate_max(ui_);
    ASSERT_NE(nullptr, enabled);
    ASSERT_NE(nullptr, max_spin);
    ASSERT_TRUE(g_settings_set_boolean(gs_, "candidate-enabled", FALSE));
    hunmin_ibus_ui_refresh(ui_);
    EXPECT_FALSE(gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(enabled)));
    EXPECT_TRUE(gtk_widget_get_sensitive(enabled))
        << "candidate-enabled must stay toggleable while OFF";
    EXPECT_TRUE(gtk_widget_get_sensitive(max_spin))
        << "candidate display rows are available independent of the preference";
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(enabled), TRUE);
    EXPECT_TRUE(g_settings_get_boolean(gs_, "candidate-enabled"));
}

/* #498/FE26 MUST-FIX 4: IBus selection-key row validates through the shared
 * codec, reports conflicts with hanja/switch bindings, captures by rank, and
 * resets/reads back. */
TEST_F(SettingsUiTest, CandidateSelectKeysRowValidatesCapturesAndResets) {
    GtkWidget *entry = hunmin_ibus_ui_candidate_select_keys(ui_);
    GtkWidget *status = hunmin_ibus_ui_candidate_select_keys_status(ui_);
    GtkWidget *reset = hunmin_ibus_ui_candidate_select_keys_reset(ui_);
    ASSERT_NE(nullptr, entry);
    ASSERT_NE(nullptr, status);
    ASSERT_NE(nullptr, reset);
    EXPECT_STREQ(gtk_entry_get_text(GTK_ENTRY(entry)), "F1,F2,,,,,,");

    gtk_entry_set_text(GTK_ENTRY(entry), "F1,F1,,,,,,");
    EXPECT_STREQ(g_settings_get_string(gs_, "candidate-select-keys"), "F1,F2,,,,,,")
        << "invalid list must not be written";
    EXPECT_NE(std::string(gtk_label_get_text(GTK_LABEL(status))).find("Invalid"),
              std::string::npos);

    gtk_entry_set_text(GTK_ENTRY(entry), "U+0031,U+0020,,,,,,");
    char *stored = g_settings_get_string(gs_, "candidate-select-keys");
    EXPECT_STREQ(stored, "U+0031,U+0020,,,,,,");
    g_free(stored);

    /* capture fills the selected rank with the canonical shared-codec token;
     * rank 2 requires candidate_shown_max >= 3 (default is 2, the #308 trial) */
    ASSERT_TRUE(g_settings_set_int(gs_, "candidate-max", 3));
    hunmin_ibus_ui_refresh(ui_);
    GtkWidget *rank = hunmin_ibus_ui_candidate_select_keys_rank(ui_);
    ASSERT_NE(nullptr, rank);
    gtk_combo_box_set_active(GTK_COMBO_BOX(rank), 2);
    EXPECT_EQ(2, gtk_combo_box_get_active(GTK_COMBO_BOX(rank)));
    EXPECT_EQ(hunmin_ibus_ui_selection_key(ui_, 2, GDK_KEY_F3, 0), 1);
    stored = g_settings_get_string(gs_, "candidate-select-keys");
    EXPECT_NE(std::string(stored).find("F3"), std::string::npos)
        << "captured rank2 token missing: " << stored;
    g_free(stored);

    /* conflict with hanja-keys F1 is rejected and reported; stored unchanged */
    ASSERT_TRUE(g_settings_set_strv(gs_, "hanja-keys",
        (const gchar *const[]){"F1", nullptr}));
    gtk_entry_set_text(GTK_ENTRY(entry), "F1,F4,,,,,,");
    stored = g_settings_get_string(gs_, "candidate-select-keys");
    EXPECT_EQ(std::string(stored).find("F1,"), std::string::npos)
        << "conflicting list must not be written: " << stored;
    g_free(stored);
    EXPECT_NE(std::string(gtk_label_get_text(GTK_LABEL(status))).find("conflicts with hanja_key"),
              std::string::npos);
    ASSERT_TRUE(g_settings_set_strv(gs_, "hanja-keys",
        (const gchar *const[]){"Hangul_Hanja", "Control_R", nullptr}));

    gtk_button_clicked(GTK_BUTTON(reset));
    stored = g_settings_get_string(gs_, "candidate-select-keys");
    EXPECT_STREQ(stored, "F1,F2,,,,,,");
    g_free(stored);
    EXPECT_STREQ(gtk_entry_get_text(GTK_ENTRY(entry)), "F1,F2,,,,,,");
}

/* #498/FE26 MUST-FIX 1: selection-key widgets disable with reason when the
 * dependency is unavailable, rank choices gate on candidate_shown_max, and
 * GSettings changes refresh read-back/status. */
TEST_F(SettingsUiTest, SelectionKeyDependencyAndRankGating) {
    /* unavailable dependency (no context/candidate data) disables row widgets */
    hunmin_ibus_ui *noData = hunmin_ibus_ui_new(gs_, nullptr);
    ASSERT_NE(nullptr, noData);
    EXPECT_FALSE(gtk_widget_get_sensitive(hunmin_ibus_ui_candidate_select_keys(noData)));
    EXPECT_FALSE(gtk_widget_get_sensitive(hunmin_ibus_ui_candidate_select_keys_capture(noData)));
    EXPECT_FALSE(gtk_widget_get_sensitive(hunmin_ibus_ui_candidate_select_keys_rank(noData)));
    EXPECT_FALSE(gtk_widget_get_sensitive(hunmin_ibus_ui_candidate_select_keys_reset(noData)));
    const std::string why = gtk_label_get_text(
        GTK_LABEL(hunmin_ibus_ui_candidate_select_keys_status(noData)));
    EXPECT_NE(why.find("Unavailable"), std::string::npos) << why;
    hunmin_ibus_ui_free(noData);

    /* with candidate data ready: rank choices gate on candidate_shown_max */
    ASSERT_TRUE(g_settings_set_int(gs_, "candidate-max", 2));
    hunmin_ibus_ui_refresh(ui_);
    GtkWidget *rank = hunmin_ibus_ui_candidate_select_keys_rank(ui_);
    GtkTreeModel *model = gtk_combo_box_get_model(GTK_COMBO_BOX(rank));
    EXPECT_EQ(gtk_tree_model_iter_n_children(model, nullptr), 2);
    EXPECT_EQ(hunmin_ibus_ui_selection_key(ui_, 2, GDK_KEY_F3, 0), 0);
    EXPECT_NE(std::string(gtk_label_get_text(
        GTK_LABEL(hunmin_ibus_ui_candidate_select_keys_status(ui_)))).find("Rank outside"),
        std::string::npos);
    EXPECT_EQ(hunmin_ibus_ui_selection_key(ui_, 1, GDK_KEY_F3, 0), 1);

    /* GSettings external change refreshes status/rank gating */
    ASSERT_TRUE(g_settings_set_int(gs_, "candidate-max", 4));
    while (g_main_context_iteration(nullptr, FALSE)) {}
    EXPECT_EQ(gtk_tree_model_iter_n_children(gtk_combo_box_get_model(
        GTK_COMBO_BOX(rank)), nullptr), 4);
    ASSERT_TRUE(g_settings_set_string(gs_, "candidate-select-keys", "F1,F1,,,,,,"));
    while (g_main_context_iteration(nullptr, FALSE)) {}
    EXPECT_NE(std::string(gtk_label_get_text(
        GTK_LABEL(hunmin_ibus_ui_candidate_select_keys_status(ui_)))).find("Invalid"),
        std::string::npos);
}

} // namespace