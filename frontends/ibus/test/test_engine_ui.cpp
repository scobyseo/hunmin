/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * Tier D2 for the IBus frontend (issue #288): what the engine publishes to the
 * host's UI.
 *
 * D1 asks the state object; this lane asks the real IBusEngine object through
 * the host's own transport. A private session bus (GTestDBus) takes the place
 * of the daemon, so every assertion here reads a D-Bus signal that a panel
 * would have received: CommitText, UpdatePreeditText and UpdateLookupTable,
 * deserialized with libibus's own API rather than by re-parsing our own shape.
 *
 * What this does NOT prove, and D3 (#292) is where it is measured: that a
 * daemon spawns the engine, that a client's text view receives the commit, and
 * that a panel draws the table at this page size. No display is touched here.
 *
 * The bus is private and torn down per test; GTestDBus needs dbus-daemon on
 * PATH (present on a normal Ubuntu install and on the CI runner).
 */
#include <gtest/gtest.h>

#include <ibus.h>

#include <unistd.h>
#include <cstdlib>
#include <cstring>
#include <algorithm>
#include <clocale>
#include <initializer_list>
#include <string>
#include <vector>

extern "C" {
#include "hunmin_engine.h"
#include "hunmin_state.h"
#include "settings.h"
#ifdef HUNMIN_SUGGESTION_RECORD
#include "../../common/suggestion/suggestion_hook.h"
#include "../../common/suggestion/suggestion.h"
#include "../../common/suggestion/suggestion_ring.h"
#include "../../common/session/hunmin_session.h"
#endif
}

namespace {

struct PreeditEvent {
    std::string text;
    guint cursor = 0;
    bool visible = false;
};

struct TableEvent {
    bool visible = false;
    guint page_size = 0;
    guint cursor = 0;
    std::vector<std::string> candidates;
};

struct Captured {
    std::vector<std::string> commits;
    std::vector<PreeditEvent> preedits;
    std::vector<TableEvent> tables;
    std::vector<PreeditEvent> aux; /* FE16: auxiliary text events, same shape */
    std::vector<std::pair<int, guint>> deletes; /* FE22 DeleteSurroundingText */
    std::vector<std::string> prop_labels;
    /* Issue #342: the diagnostic property's own label, kept separate so the
     * mode-label assertions do not have to know about it. */
    std::vector<std::string> diag_labels;
    int shows = 0;
    int hides = 0;
};

void on_signal(GDBusConnection *, const gchar *, const gchar *, const gchar *, const gchar *member,
               GVariant *params, gpointer user) {
    auto *cap = static_cast<Captured *>(user);
    if (g_strcmp0(member, "CommitText") == 0) {
        GVariant *serialized = nullptr;
        g_variant_get(params, "(v)", &serialized);
        IBusSerializable *object = ibus_serializable_deserialize_object(serialized);
        if (object && IBUS_IS_TEXT(object)) cap->commits.emplace_back(IBUS_TEXT(object)->text);
        if (object) g_object_unref(object);
        g_variant_unref(serialized);
    } else if (g_strcmp0(member, "UpdatePreeditText") == 0) {
        GVariant *serialized = nullptr;
        guint cursor = 0;
        gboolean visible = FALSE;
        g_variant_get(params, "(vubu)", &serialized, &cursor, &visible, nullptr);
        IBusSerializable *object = ibus_serializable_deserialize_object(serialized);
        PreeditEvent ev;
        if (object && IBUS_IS_TEXT(object)) ev.text = IBUS_TEXT(object)->text;
        ev.cursor = cursor;
        ev.visible = visible != FALSE;
        cap->preedits.push_back(ev);
        if (object) g_object_unref(object);
        g_variant_unref(serialized);
    } else if (g_strcmp0(member, "UpdateLookupTable") == 0) {
        GVariant *serialized = nullptr;
        gboolean visible = FALSE;
        g_variant_get(params, "(vb)", &serialized, &visible);
        IBusSerializable *object = ibus_serializable_deserialize_object(serialized);
        TableEvent ev;
        ev.visible = visible != FALSE;
        if (object && IBUS_IS_LOOKUP_TABLE(object)) {
            auto *table = IBUS_LOOKUP_TABLE(object);
            ev.page_size = ibus_lookup_table_get_page_size(table);
            ev.cursor = ibus_lookup_table_get_cursor_pos(table);
            const guint n = ibus_lookup_table_get_number_of_candidates(table);
            for (guint i = 0; i < n; ++i) {
                IBusText *candidate = ibus_lookup_table_get_candidate(table, i);
                ev.candidates.emplace_back(candidate ? candidate->text : "");
            }
        }
        cap->tables.push_back(ev);
        if (object) g_object_unref(object);
        g_variant_unref(serialized);
    } else if (g_strcmp0(member, "DeleteSurroundingText") == 0) {
        gint offset = 0;
        guint nchars = 0;
        g_variant_get(params, "(iu)", &offset, &nchars);
        cap->deletes.emplace_back((int)offset, nchars);
    } else if (g_strcmp0(member, "ShowLookupTable") == 0) {
        ++cap->shows;
    } else if (g_strcmp0(member, "HideLookupTable") == 0) {
        ++cap->hides;
    } else if (g_strcmp0(member, "UpdateAuxiliaryText") == 0) {
        GVariant *serialized = nullptr;
        gboolean visible = FALSE;
        g_variant_get(params, "(vb)", &serialized, &visible);
        IBusSerializable *object = ibus_serializable_deserialize_object(serialized);
        PreeditEvent ev;
        if (object && IBUS_IS_TEXT(object)) ev.text = IBUS_TEXT(object)->text;
        ev.visible = visible != FALSE;
        cap->aux.push_back(ev);
        if (object) g_object_unref(object);
        g_variant_unref(serialized);
        } else if (g_strcmp0(member, "UpdateProperty") == 0) {
        GVariant *serialized = nullptr;
        g_variant_get(params, "(v)", &serialized);
        IBusSerializable *object = ibus_serializable_deserialize_object(serialized);
        if (object && IBUS_IS_PROPERTY(object)) {
            IBusProperty *prop = IBUS_PROPERTY(object);
            IBusText *label = ibus_property_get_label(prop);
            const gchar *name = ibus_property_get_key(prop);
            if (g_strcmp0(name, "hunmin-diag") == 0)
                cap->diag_labels.emplace_back(label ? label->text : "");
            else
                cap->prop_labels.emplace_back(label ? label->text : "");
        }
        if (object) g_object_unref(object);
        g_variant_unref(serialized);
    }
}

class IbusUiTest : public ::testing::Test {
protected:
    void SetUp() override {
        setlocale(LC_ALL, "");
        /* The layout these key sequences are about, stated by the tier that
         * asserts them. Without this the cases inherit the SHIPPED default, and
         * then a change to the default (or to the schema) turns them red for a
         * reason that has nothing to do with the mapping they test — which is
         * exactly what happened on 2026-11-22 when the store's default was
         * first written. A case that needs another layout sets it itself
         * (LayoutOverrideKeepsTheLanguageKeyAlive, CapsLockBlocksTheSymbolTier). */
        setenv("HUNMIN_IBUS_LAYOUT", "dubeolsik", 1);
        /* Fixture first: libhunmin/data now carries the committed candidate
         * artifact, which would otherwise shadow the synthetic fixture. */
        setenv("HUNMIN_DATA_PATH", HUNMIN_CANDIDATE_FIXTURE ":" HUNMIN_REPO_DATA, 1);
        /* #488 rows live in the shared memory-backed store; every case starts
         * from the schema defaults so one case cannot arm a chord for the next. */
        if (GSettings *fresh = g_settings_new("org.freedesktop.ibus.engine.hunmin")) {
            g_settings_reset(fresh, "autoswitch");
            g_settings_reset(fresh, "auto-switch-mod");
            g_settings_reset(fresh, "voice-mod");
            g_settings_reset(fresh, "switch-keys");
            g_object_unref(fresh);
        }
        dbus_ = g_test_dbus_new(G_TEST_DBUS_NONE);
        g_test_dbus_up(dbus_);
        ibus_init();
        GError *error = nullptr;
        connection_ = g_bus_get_sync(G_BUS_TYPE_SESSION, nullptr, &error);
        if (!connection_) {
            g_test_dbus_down(dbus_);
            g_clear_object(&dbus_);
            GTEST_SKIP() << "no private session bus: " << (error ? error->message : "?");
        }
        engine_ = ibus_engine_new_with_type(HUNMIN_TYPE_IBUS_ENGINE, "hunmin",
                                            "/org/freedesktop/IBus/Engine/hunmin", connection_);
        ASSERT_NE(engine_, nullptr);
        ASSERT_NE(hunmin_ibus_engine_state(HUNMIN_IBUS_ENGINE(engine_)), nullptr)
            << "the engine could not load layout data (HUNMIN_DATA_PATH)";
        subscription_ = g_dbus_connection_signal_subscribe(
            connection_, nullptr, "org.freedesktop.IBus.Engine", nullptr,
            "/org/freedesktop/IBus/Engine/hunmin", nullptr, G_DBUS_SIGNAL_FLAGS_NONE, on_signal,
            &captured_, nullptr);
        Pump();
    }

    void TearDown() override {
        if (subscription_) g_dbus_connection_signal_unsubscribe(connection_, subscription_);
        if (engine_) g_object_unref(engine_);
        if (connection_) g_object_unref(connection_);
        if (dbus_) {
            g_test_dbus_down(dbus_);
            g_object_unref(dbus_);
        }
    }

    /* A key as IBus delivers it: keyval, keycode, modifier state. Waits for the
     * signals it produced instead of sleeping a fixed time -- ~1 ms on a
     * private bus, and the D2 lane has to stay inside the 30 s inner loop. */
    gboolean Key(guint keyval, guint state = 0) {
        last_used_ = IBUS_ENGINE_GET_CLASS(engine_)->process_key_event(engine_, keyval, 0, state);
        Settle();
        return last_used_;
    }

    /* A client's content-type signal (issue #343). The vfunc is the same one
     * ibus-daemon invokes on GTK's set-content-type call, so no D-Bus fake
     * beyond the engine object already under test is needed. */
    void SetContentType(guint purpose, guint hints = 0) {
        IBUS_ENGINE_GET_CLASS(engine_)->set_content_type(engine_, purpose, hints);
        Settle();
    }

    /* Wait until the signals a call produced have all arrived. The engine's
     * sink calls queue their messages on this same connection before the vfunc
     * returns, so a synchronous round-trip orders every signal before its
     * reply: GDBus writes in order and dbus-daemon routes the signal back
     * before answering the call. Draining the main context after the reply
     * therefore sees all of them. A 2 ms quiet window (issue #410) could end
     * between two signals of one key under a loaded runner -- measured in
     * workflow_dispatch 50504267890 (job 155834157543), where the partial
     * selection test read the old preedit after UpdateLookupTable arrived.
     * A call that publishes nothing returns at once instead of paying the old
     * 250 ms miss deadline. Shared by Key() and the vfunc calls below
     * (focus_out, candidate_clicked, page_down). */
    void Settle() {
        GError *error = nullptr;
        GVariant *reply = g_dbus_connection_call_sync(
            connection_, "org.freedesktop.DBus", "/org/freedesktop/DBus",
            "org.freedesktop.DBus", "GetId", nullptr, G_VARIANT_TYPE("(s)"),
            G_DBUS_CALL_FLAGS_NONE, 250, nullptr, &error);
        if (reply) g_variant_unref(reply);
        if (error) g_clear_error(&error);
        while (g_main_context_iteration(nullptr, FALSE)) {}
    }

    void Type(const char *keys) {
        for (const char *p = keys; *p; ++p) Key(static_cast<unsigned char>(*p));
    }

    size_t Events() const {
        return captured_.commits.size() + captured_.preedits.size() + captured_.tables.size() +
               captured_.aux.size() + captured_.prop_labels.size() +
               captured_.diag_labels.size() + static_cast<size_t>(captured_.shows) +
               static_cast<size_t>(captured_.hides);
    }

    /* Setup-time drain: no key has been sent, so wait for whatever the engine
     * published while initialising (today: nothing). */
    void Pump() {
        const gint64 end = g_get_monotonic_time() + 50 * 1000;
        while (g_get_monotonic_time() < end) {
            g_main_context_iteration(nullptr, FALSE);
            g_usleep(500);
        }
    }

    GTestDBus *dbus_ = nullptr;
    GDBusConnection *connection_ = nullptr;
    IBusEngine *engine_ = nullptr;
    guint subscription_ = 0;
    Captured captured_;
    gboolean last_used_ = FALSE;
};

/* The preedit is the state's display and the cursor is a CHARACTER index; both
 * have to survive the trip through IBus, whose cursor_pos is character-based
 * (a byte count would be 3 for 「ㄱ」 and the panel would place the caret in the
 * wrong cell). */
TEST_F(IbusUiTest, PreeditIsPublishedWithACursorInCharacters) {
    EXPECT_TRUE(Key('r'));
    ASSERT_FALSE(captured_.preedits.empty());
    EXPECT_EQ(captured_.preedits.back().text, "ㄱ");
    EXPECT_EQ(captured_.preedits.back().cursor, 1u);
    EXPECT_TRUE(captured_.preedits.back().visible);

    EXPECT_TRUE(Key('k'));
    EXPECT_EQ(captured_.preedits.back().text, "가");
    EXPECT_EQ(captured_.preedits.back().cursor, 1u);

    captured_.preedits.clear();
    /* Start a clean word: the composition above is still in flight, and this
     * lane asserts the display of one word, not of a concatenation. */
    Key(IBUS_KEY_space);
    captured_.commits.clear();
    captured_.preedits.clear();
    Type("dkssud");
    ASSERT_FALSE(captured_.preedits.empty());
    EXPECT_EQ(captured_.preedits.back().text, "안녕");
    EXPECT_EQ(captured_.preedits.back().cursor, 2u) << "two characters, six bytes";
    EXPECT_TRUE(captured_.preedits.back().visible);
}

TEST_F(IbusUiTest, WordIsCommittedAtTheBoundaryAndThePreeditClears) {
    Type("rk");
    captured_.commits.clear();
    EXPECT_FALSE(Key(' ')) << "space is the client's key, not the engine's";
    ASSERT_FALSE(captured_.commits.empty());
    EXPECT_EQ(captured_.commits.back(), "가");
    ASSERT_FALSE(captured_.preedits.empty());
    EXPECT_EQ(captured_.preedits.back().text, "");
    EXPECT_FALSE(captured_.preedits.back().visible) << "the slot is cleared, not left stale";
}

/* HINT-engine-role on #343: the IBus lane reads set-content-type and asks the SAME shared
 * pure policy the fcitx5 lane asks. A GTK PASSWORD purpose must purge the word
 * without committing it, then let every key through unchanged. */
TEST_F(IbusUiTest, PasswordPurposePurgesSilentlyAndPassesKeysThrough) {
    Type("rk"); // "가" in flight
    ASSERT_FALSE(captured_.preedits.empty());
    EXPECT_EQ(captured_.preedits.back().text, "가");
    captured_.commits.clear();
    captured_.preedits.clear();

    SetContentType(IBUS_INPUT_PURPOSE_PASSWORD, 0);
    ASSERT_FALSE(captured_.preedits.empty()) << "the purge must clear the published preedit slot";
    EXPECT_EQ(captured_.preedits.back().text, "");
    EXPECT_TRUE(captured_.commits.empty()) << "a password field must not receive the composing word";

    captured_.preedits.clear();
    EXPECT_FALSE(Key('s')) << "the key belongs to the password client";
    EXPECT_TRUE(captured_.preedits.empty()) << "a bypassed key must not start a new composition";
    EXPECT_TRUE(captured_.commits.empty());

    // Leaving the secure field restores the ordinary composition path.
    SetContentType(IBUS_INPUT_PURPOSE_FREE_FORM, 0);
    EXPECT_TRUE(Key('r'));
    ASSERT_FALSE(captured_.preedits.empty());
    EXPECT_EQ(captured_.preedits.back().text, "ㄱ");
}

/* #488: purpose keeps its existing mapping and the hint bits join it.
 * HIDDEN_TEXT is the secure bypass; PRIVATE/MULTILINE are reported only; LATIN
 * has no shared enum value and is ignored. */
TEST_F(IbusUiTest, EditorHintMapsPurposeAndHintsIntoTheSharedVocabulary) {
    EXPECT_EQ(hunmin_ibus_editor_hint(IBUS_INPUT_PURPOSE_FREE_FORM, 0), HUNMIN_EDITOR_HINT_NONE);
    EXPECT_EQ(hunmin_ibus_editor_hint(IBUS_INPUT_PURPOSE_PASSWORD, 0), HUNMIN_EDITOR_HINT_PASSWORD);
    EXPECT_EQ(hunmin_ibus_editor_hint(IBUS_INPUT_PURPOSE_PIN, 0), HUNMIN_EDITOR_HINT_PASSWORD);
    EXPECT_EQ(hunmin_ibus_editor_hint(IBUS_INPUT_PURPOSE_DIGITS, 0), HUNMIN_EDITOR_HINT_NUMERIC);
    EXPECT_EQ(hunmin_ibus_editor_hint(IBUS_INPUT_PURPOSE_NUMBER, 0), HUNMIN_EDITOR_HINT_NUMERIC);
    EXPECT_EQ(hunmin_ibus_editor_hint(IBUS_INPUT_PURPOSE_PHONE, 0), HUNMIN_EDITOR_HINT_PHONE);
    EXPECT_EQ(hunmin_ibus_editor_hint(IBUS_INPUT_PURPOSE_URL, 0), HUNMIN_EDITOR_HINT_URL);
    EXPECT_EQ(hunmin_ibus_editor_hint(IBUS_INPUT_PURPOSE_EMAIL, 0), HUNMIN_EDITOR_HINT_EMAIL);
    EXPECT_EQ(hunmin_ibus_editor_hint(IBUS_INPUT_PURPOSE_NAME, 0), HUNMIN_EDITOR_HINT_NAME);
    EXPECT_EQ(hunmin_ibus_editor_hint(IBUS_INPUT_PURPOSE_ALPHA, 0), HUNMIN_EDITOR_HINT_NAME);
    EXPECT_EQ(hunmin_ibus_editor_hint(IBUS_INPUT_PURPOSE_TERMINAL, 0), HUNMIN_EDITOR_HINT_TERMINAL);
#if defined(IBUS_CHECK_VERSION) && IBUS_CHECK_VERSION(1, 5, 34)
    EXPECT_EQ(hunmin_ibus_editor_hint(IBUS_INPUT_PURPOSE_DATE, 0), HUNMIN_EDITOR_HINT_DATE);
    EXPECT_EQ(hunmin_ibus_editor_hint(IBUS_INPUT_PURPOSE_DATETIME, 0), HUNMIN_EDITOR_HINT_DATE);
    EXPECT_EQ(hunmin_ibus_editor_hint(IBUS_INPUT_PURPOSE_TIME, 0), HUNMIN_EDITOR_HINT_TIME);
#endif
#if defined(IBUS_CHECK_VERSION) && IBUS_CHECK_VERSION(1, 5, 34)
    EXPECT_EQ(hunmin_ibus_editor_hint(IBUS_INPUT_PURPOSE_FREE_FORM, IBUS_INPUT_HINT_HIDDEN_TEXT),
              HUNMIN_EDITOR_HINT_PASSWORD);
    EXPECT_TRUE(hunmin_editor_hint_should_bypass_engine(
        hunmin_ibus_editor_hint(IBUS_INPUT_PURPOSE_FREE_FORM, IBUS_INPUT_HINT_HIDDEN_TEXT)));
    EXPECT_EQ(hunmin_ibus_editor_hint(IBUS_INPUT_PURPOSE_NAME, IBUS_INPUT_HINT_HIDDEN_TEXT),
              HUNMIN_EDITOR_HINT_PASSWORD) << "hidden text wins over a non-secure purpose";
#endif
    EXPECT_EQ(hunmin_ibus_editor_hint(IBUS_INPUT_PURPOSE_FREE_FORM, IBUS_INPUT_HINT_PRIVATE),
              HUNMIN_EDITOR_HINT_PRIVATE);
    EXPECT_FALSE(hunmin_editor_hint_should_bypass_engine(HUNMIN_EDITOR_HINT_PRIVATE));
#if defined(IBUS_CHECK_VERSION) && IBUS_CHECK_VERSION(1, 5, 34)
    EXPECT_EQ(hunmin_ibus_editor_hint(IBUS_INPUT_PURPOSE_FREE_FORM, IBUS_INPUT_HINT_MULTILINE),
              HUNMIN_EDITOR_HINT_MULTILINE);
    EXPECT_FALSE(hunmin_editor_hint_should_bypass_engine(HUNMIN_EDITOR_HINT_MULTILINE));
    EXPECT_EQ(hunmin_ibus_editor_hint(IBUS_INPUT_PURPOSE_FREE_FORM, IBUS_INPUT_HINT_LATIN),
              HUNMIN_EDITOR_HINT_NONE) << "LATIN has no shared value and no bypass ruling";
#endif
    EXPECT_EQ(hunmin_ibus_editor_hint(IBUS_INPUT_PURPOSE_EMAIL, IBUS_INPUT_HINT_PRIVATE),
              HUNMIN_EDITOR_HINT_EMAIL) << "a known purpose mapping is preserved";
}

/* #488: HIDDEN_TEXT takes the same silent purge + raw-key path as PASSWORD. */
#if defined(IBUS_CHECK_VERSION) && IBUS_CHECK_VERSION(1, 5, 34)
TEST_F(IbusUiTest, HiddenTextHintPurgesSilentlyAndPassesKeysThrough) {
    Type("rk");
    captured_.commits.clear();
    captured_.preedits.clear();
    SetContentType(IBUS_INPUT_PURPOSE_FREE_FORM, IBUS_INPUT_HINT_HIDDEN_TEXT);
    ASSERT_FALSE(captured_.preedits.empty());
    EXPECT_EQ(captured_.preedits.back().text, "");
    EXPECT_TRUE(captured_.commits.empty());
    captured_.preedits.clear();
    EXPECT_FALSE(Key('s'));
    EXPECT_TRUE(captured_.preedits.empty());
    SetContentType(IBUS_INPUT_PURPOSE_FREE_FORM, 0);
    EXPECT_TRUE(Key('r'));
    ASSERT_FALSE(captured_.preedits.empty());
    EXPECT_EQ(captured_.preedits.back().text, "ㄱ");
}
#endif

/* #488: PRIVATE, MULTILINE and LATIN are reported values, not bypass bits. */
TEST_F(IbusUiTest, PrivateMultilineAndLatinHintsKeepTheCompositionPath) {
    hunmin_state *state = hunmin_ibus_engine_state(HUNMIN_IBUS_ENGINE(engine_));
    for (guint hint : {
             IBUS_INPUT_HINT_PRIVATE,
#if defined(IBUS_CHECK_VERSION) && IBUS_CHECK_VERSION(1, 5, 34)
             IBUS_INPUT_HINT_MULTILINE,
             IBUS_INPUT_HINT_LATIN,
#endif
         }) {
        hunmin_state_reset(state);
        captured_.preedits.clear();
        captured_.commits.clear();
        SetContentType(IBUS_INPUT_PURPOSE_FREE_FORM, hint);
        EXPECT_TRUE(Key('r')) << "hint " << hint;
        EXPECT_TRUE(Key('k')) << "hint " << hint;
        ASSERT_FALSE(captured_.preedits.empty()) << "hint " << hint;
        EXPECT_EQ(captured_.preedits.back().text, "가") << "hint " << hint;
        EXPECT_FALSE(Key(IBUS_KEY_space)) << "hint " << hint;
        ASSERT_FALSE(captured_.commits.empty()) << "hint " << hint;
        EXPECT_EQ(captured_.commits.back(), "가") << "hint " << hint;
    }
}

/* #488: default Ctrl + configured Han/Eng services AUTOSWITCH (engine host),
 * a bare key still toggles, and Alt (VOICE) is refused and passes. */
TEST_F(IbusUiTest, SpecialDefaultChordsServiceAutoswitchAndRefuseVoice) {
    hunmin_state *state = hunmin_ibus_engine_state(HUNMIN_IBUS_ENGINE(engine_));
    Type("rk");
    captured_.commits.clear();
    EXPECT_TRUE(Key(IBUS_KEY_Hangul, IBUS_CONTROL_MASK));
    ASSERT_FALSE(captured_.commits.empty());
    EXPECT_EQ(captured_.commits.back(), "가");
    int held = 0;
    ASSERT_TRUE(hunmin_state_get_autoswitch(state, &held));
    EXPECT_EQ(held, 1);
    EXPECT_EQ(hunmin_state_language(state), HUNMIN_LANGUAGE_HANGUL);

    EXPECT_TRUE(Key(IBUS_KEY_Hangul));
    EXPECT_EQ(hunmin_state_language(state), HUNMIN_LANGUAGE_LATIN);

    EXPECT_FALSE(Key(IBUS_KEY_Hangul, IBUS_MOD1_MASK))
        << "VOICE is refused: the key passes through instead of toggling";
    EXPECT_EQ(hunmin_state_language(state), HUNMIN_LANGUAGE_LATIN);
    ASSERT_TRUE(hunmin_state_get_autoswitch(state, &held));
    EXPECT_EQ(held, 1);
}

/* #488: live-applied modifier rows change which chord fires; stored autoswitch
 * follows a serviced chord across the store. */
TEST_F(IbusUiTest, SpecialModifierRowsApplyLiveAndPersistTheToggledState) {
    GSettings *gs = g_settings_new("org.freedesktop.ibus.engine.hunmin");
    ASSERT_NE(nullptr, gs);
    hunmin_state *state = hunmin_ibus_engine_state(HUNMIN_IBUS_ENGINE(engine_));
    ASSERT_TRUE(g_settings_set_string(gs, "auto-switch-mod", "ctrl+alt"));
    ASSERT_TRUE(g_settings_set_string(gs, "voice-mod", "super"));
    Settle();

    EXPECT_TRUE(Key(IBUS_KEY_Hangul, IBUS_CONTROL_MASK | IBUS_MOD1_MASK));
    int held = 0;
    ASSERT_TRUE(hunmin_state_get_autoswitch(state, &held));
    EXPECT_EQ(held, 1);
    EXPECT_TRUE(g_settings_get_boolean(gs, "autoswitch"))
        << "the serviced chord is mirrored into the store";

    EXPECT_TRUE(Key(IBUS_KEY_Hangul, IBUS_CONTROL_MASK))
        << "plain Ctrl is no longer the configured chord: unbound toggle";
    EXPECT_EQ(hunmin_state_language(state), HUNMIN_LANGUAGE_LATIN);
    ASSERT_TRUE(hunmin_state_get_autoswitch(state, &held));
    EXPECT_EQ(held, 1) << "the unbound Ctrl chord did not change autoswitch";
    EXPECT_TRUE(Key(IBUS_KEY_Hangul));
    EXPECT_EQ(hunmin_state_language(state), HUNMIN_LANGUAGE_HANGUL);

    EXPECT_FALSE(Key(IBUS_KEY_Hangul, IBUS_SUPER_MASK))
        << "VOICE chord (Super) is bound but refused, so the key passes";
    EXPECT_EQ(hunmin_state_language(state), HUNMIN_LANGUAGE_HANGUL);
    g_object_unref(gs);
}

/* #488: secure fields bypass before any special chord can toggle state. */
TEST_F(IbusUiTest, SecureFieldDeclinesSpecialChordWithoutChangingState) {
    hunmin_state *state = hunmin_ibus_engine_state(HUNMIN_IBUS_ENGINE(engine_));
    SetContentType(IBUS_INPUT_PURPOSE_PASSWORD, 0);
    EXPECT_FALSE(Key(IBUS_KEY_Hangul, IBUS_CONTROL_MASK));
    int held = 0;
    ASSERT_TRUE(hunmin_state_get_autoswitch(state, &held));
    EXPECT_EQ(held, 0);
    EXPECT_EQ(hunmin_state_language(state), HUNMIN_LANGUAGE_HANGUL);
    SetContentType(IBUS_INPUT_PURPOSE_FREE_FORM, 0);
}

#ifdef HUNMIN_SUGGESTION_RECORD
/* FE25 secure-field path through the real IBus set-content-type vfunc: a
 * selected-uncommitted suggestion settles as unknown preserving sd, typing in the
 * secure field adds no record/key, and leaving resumes. */
TEST_F(IbusUiTest, SecurePurposeSuppressesSuggestionRecordAndSettlesSelected) {
    char base[] = "/tmp/hunmin-ibus-suggestion-XXXXXX";
    ASSERT_NE(nullptr, mkdtemp(base)) << "cannot create secure test dir";
    const char *old_enabled = getenv("HUNMIN_SUGGESTION_ENABLED");
    const char *old_xdg = getenv("XDG_STATE_HOME");
    const std::string saved_enabled = old_enabled ? old_enabled : "";
    const std::string saved_xdg = old_xdg ? old_xdg : "";
    setenv("HUNMIN_SUGGESTION_ENABLED", "1", 1);
    setenv("XDG_STATE_HOME", base, 1);
    hunmin_suggestion_frontend_shutdown();
    hunmin_suggestion_frontend_start();
    std::string dir = std::string(base) + "/hunmin";
    hunmin_suggestion_session *os = hunmin_suggestion_frontend_session();
    ASSERT_NE(nullptr, os);
    ASSERT_TRUE(hunmin_suggestion_session_enabled(os));
    hunmin_suggestion_input in;
    memset(&in, 0, sizeof in);
    in.wt = hunmin_session_wall_ms();
    in.t = 100; in.lat = 800; in.mv = "m1"; in.sf = "physical";
    in.fe = "ibus"; in.lay = "sin3-p2-basic"; in.mode = "hangul";
    in.ok = "completion"; in.cause = "none"; in.eu = "none"; in.ei = 255;
    in.ep = "none"; in.mr = 0xFFFFFFFFu; in.kr = 0xFFFFFFFFu;
    in.rk = 0; in.on = 1; in.sid = 7; in.shown = 1;
    in.suggested_word = "TESTWORD"; in.typed_word = "TESTWORD";
    uint64_t seq = 0;
    ASSERT_EQ(0, hunmin_suggestion_write(os, &in, &seq));
    ASSERT_EQ(0, hunmin_suggestion_select(os, seq, 40));
    SetContentType(IBUS_INPUT_PURPOSE_PASSWORD, 0);
    uint8_t key[32], kid[8], slot[SUGGESTION_RING_SLOT_BYTES];
    ASSERT_EQ(0, suggestion_key_load(dir.c_str(), key));
    suggestion_key_id(key, kid);
    suggestion_ring_file rf;
    ASSERT_EQ(0, suggestion_ring_file_open(dir.c_str(), 0, &rf));
    ASSERT_EQ(0, suggestion_ring_file_read_at(&rf, 256, slot, sizeof slot));
    suggestion_ring_file_close(&rf);
    hunmin_suggestion_record rec;
    ASSERT_EQ(1, suggestion_ring_slot_decode(slot, 0, kid, &rec));
    EXPECT_STREQ("unknown", rec.oc);
    EXPECT_EQ(40u, rec.sd);
    suggestion_ring_header h;
    int pos = -1;
    int recov = 0;
    suggestion_ring_file_open(dir.c_str(), 0, &rf);
    ASSERT_EQ(0, suggestion_ring_load(&rf, kid, &h, &pos, &recov));
    suggestion_ring_file_close(&rf);
    const uint64_t before = h.write_seq;
    captured_.preedits.clear();
    EXPECT_FALSE(Key('s'));
    EXPECT_TRUE(captured_.preedits.empty());
    recov = 0;
    suggestion_ring_file_open(dir.c_str(), 0, &rf);
    ASSERT_EQ(0, suggestion_ring_load(&rf, kid, &h, &pos, &recov));
    suggestion_ring_file_close(&rf);
    EXPECT_EQ(before, h.write_seq) << "secure field must add no suggestion record";
    SetContentType(IBUS_INPUT_PURPOSE_FREE_FORM, 0);
    hunmin_suggestion_input in2 = in;
    in2.sid = 8;
    uint64_t seq2 = 0;
    EXPECT_EQ(0, hunmin_suggestion_write(os, &in2, &seq2));
    EXPECT_EQ(seq + 1, seq2) << "leaving the secure field resumes recording";
    hunmin_suggestion_frontend_shutdown();
    if (old_enabled) setenv("HUNMIN_SUGGESTION_ENABLED", saved_enabled.c_str(), 1);
    else unsetenv("HUNMIN_SUGGESTION_ENABLED");
    if (old_xdg) setenv("XDG_STATE_HOME", saved_xdg.c_str(), 1);
    else unsetenv("XDG_STATE_HOME");
    for (const char *f : {"suggestion-key", "suggestion-ring", "suggestion.lock",
                              "suggestion-state-a", "suggestion-state-b",
                              "suggestion-state-a.tmp", "suggestion-state-b.tmp"}) {
        std::string p = dir + "/" + f;
        remove(p.c_str());
    }
    rmdir(dir.c_str());
    rmdir(base);
}
#endif

/* M1: secure entry resets (does not flush) and cancels an active Hanja
 * conversion; the stale conversion display is not published in the password
 * field and cannot commit after leaving it. */
TEST_F(IbusUiTest, SecureResetCancelsActiveHanjaConversion) {
    Type("eogksalsrnrdml"); /* 대한민국의 */
    ASSERT_TRUE(Key(IBUS_KEY_Hangul_Hanja));
    ASSERT_TRUE(Key(IBUS_KEY_Down));
    ASSERT_TRUE(Key(IBUS_KEY_Return));
    ASSERT_FALSE(captured_.preedits.empty());
    EXPECT_EQ(captured_.preedits.back().text, "大韓民國의");
    captured_.commits.clear();
    captured_.preedits.clear();

    SetContentType(IBUS_INPUT_PURPOSE_PASSWORD, 0);
    ASSERT_FALSE(captured_.preedits.empty())
        << "the reset must publish the cleared preedit slot";
    EXPECT_EQ(captured_.preedits.back().text, "")
        << "the active conversion display leaked into the password field";
    EXPECT_TRUE(captured_.commits.empty()) << "secure reset must not commit";

    SetContentType(IBUS_INPUT_PURPOSE_FREE_FORM, 0);
    captured_.commits.clear();
    Type("rk");
    EXPECT_FALSE(Key(IBUS_KEY_space));
    ASSERT_FALSE(captured_.commits.empty());
    EXPECT_EQ(captured_.commits.back(), "가") << "stale conversion committed after secure";
}

/* FE13 on this platform: IBus delivers the Han/Eng keyval, so the engine owns
 * the trigger and answers it. The word in flight is delivered on the way. */
TEST_F(IbusUiTest, LanguageKeyvalSwitchesThroughTheHost) {
    Type("rk");
    captured_.commits.clear();
    EXPECT_TRUE(Key(IBUS_KEY_Hangul));
    ASSERT_FALSE(captured_.commits.empty());
    EXPECT_EQ(captured_.commits.back(), "가");
    captured_.commits.clear();
    EXPECT_TRUE(Key('r'));
    ASSERT_FALSE(captured_.preedits.empty());
    EXPECT_EQ(captured_.preedits.back().text, "r")
        << "the Latin half is still the layer's word: delivered at its boundary";
    captured_.commits.clear();
    EXPECT_FALSE(Key(IBUS_KEY_space)) << "the boundary key itself is the client's";
    ASSERT_FALSE(captured_.commits.empty());
    EXPECT_EQ(captured_.commits.back(), "r");
}

/* The lookup table is the host's candidate window: these are the fields a
 * panel pages and draws. 64 entries against a page of 9 is the pagination
 * path, not a one-page list. */
/* Regression for the HUNMIN_IBUS_LAYOUT init seam (2026-11-22, issue #292):
 * changing ONLY the Hangul layout must keep the Latin half. Passing NULL there
 * makes the layer single-language and the 한/영 key is silently declined while
 * flushing the word. The real-use trace log caught it; this pins it. */
TEST_F(IbusUiTest, LayoutOverrideKeepsTheLanguageKeyAlive) {
    hunmin_state *state = hunmin_ibus_engine_state(HUNMIN_IBUS_ENGINE(engine_));
    // Copy: set_layouts frees the id strings, so a borrowed pointer dangles.
    const std::string hangul = hunmin_state_hangul_layout_id(state);
    ASSERT_FALSE(hangul.empty());
    // NULL latin is the engine's D3 seam call: it must KEEP the Latin half.
    ASSERT_TRUE(hunmin_state_set_layouts(state, hangul.c_str(), NULL));
    ASSERT_EQ(hangul, hunmin_state_hangul_layout_id(state));

    /* Both spellings must work: Hangul 0xff31 on a Korean XKB layout, and
     * Alt_R 0xffea on "us", where the physical 한/영 key reports that instead.
     * Toggle back between the two halves so each starts from Hangul. */
    for (guint keyval : {IBUS_KEY_Hangul, IBUS_KEY_Alt_R}) {
        Type("rk");
        captured_.commits.clear();
        EXPECT_TRUE(Key(keyval))
            << "language keyval 0x" << std::hex << keyval << " was declined";
        ASSERT_FALSE(captured_.commits.empty());
        EXPECT_EQ(captured_.commits.back(), "가");
        EXPECT_EQ(hunmin_state_language(state), HUNMIN_LANGUAGE_LATIN);
        // Return to Hangul for the next spelling without another key dependency.
        captured_.commits.clear();
        EXPECT_TRUE(Key(keyval));
        ASSERT_EQ(hunmin_state_language(state), HUNMIN_LANGUAGE_HANGUL);
    }
}

TEST_F(IbusUiTest, LookupTableIsPublishedForTheHanjaList) {
    Type("rk");
    captured_.tables.clear();
    EXPECT_TRUE(Key(IBUS_KEY_Hangul_Hanja));
    ASSERT_FALSE(captured_.tables.empty());
    const TableEvent &table = captured_.tables.back();
    EXPECT_TRUE(table.visible);
    EXPECT_EQ(table.page_size, 9u);
    EXPECT_EQ(table.page_size, std::min<guint>(9u, table.candidates.size()))
        << "the page is the host ceiling, and a shorter list keeps its own size";
    ASSERT_GT(table.candidates.size(), 9u) << "the case must exercise pagination";
    /* FE21: row 0 is the round's buffer as Hangul; the match follows. */
    EXPECT_EQ(table.candidates[0], "가");
    EXPECT_EQ(table.candidates[1], "可");
    EXPECT_EQ(table.cursor, 0u);
    EXPECT_GT(captured_.shows, 0);

    EXPECT_TRUE(Key(IBUS_KEY_Escape));
    EXPECT_GT(captured_.hides, 0) << "closing hides the host window";
    ASSERT_FALSE(captured_.tables.empty());
    /* Escape keeps the composition (D1 asserts the text); the window is gone. */
    ASSERT_FALSE(captured_.preedits.empty());
    EXPECT_EQ(captured_.preedits.back().text, "가");
}

TEST_F(IbusUiTest, ReturnCommitsTheHighlightedCandidate) {
    Type("rk");
    ASSERT_TRUE(Key(IBUS_KEY_Hangul_Hanja));
    ASSERT_FALSE(captured_.tables.empty());
    const std::string second = captured_.tables.back().candidates.at(1);

    EXPECT_TRUE(Key(IBUS_KEY_Down));
    ASSERT_FALSE(captured_.tables.empty());
    EXPECT_EQ(captured_.tables.back().cursor, 1u) << "the panel is told where Return will land";

    captured_.commits.clear();
    EXPECT_TRUE(Key(IBUS_KEY_Return));
    ASSERT_FALSE(captured_.commits.empty());
    EXPECT_EQ(captured_.commits.back(), second);
    ASSERT_FALSE(captured_.preedits.empty());
    EXPECT_EQ(captured_.preedits.back().text, "");
    EXPECT_GT(captured_.hides, 0);
}

/* Half the frontend contract is the declined key: it must reach the client.
 * A lane that only asserts commits never sees this. */
TEST_F(IbusUiTest, DeclinedKeyReturnsFalseAndPublishesNothing) {
    captured_.commits.clear();
    EXPECT_FALSE(Key(IBUS_KEY_Return)) << "no composition, no candidate list: the client's key";
    EXPECT_TRUE(captured_.commits.empty());
    EXPECT_FALSE(Key(' '));
    EXPECT_TRUE(captured_.commits.empty());
}

TEST_F(IbusUiTest, CandidateKeyWithoutCandidatesReachesTheClient) {
    EXPECT_FALSE(Key(IBUS_KEY_Hangul_Hanja));
    EXPECT_EQ(captured_.shows, 0);
}

/* The translation itself, asserted where it lives: one rule for Caps Lock,
 * Shift and the keys that carry no character. */
TEST_F(IbusUiTest, KeyTranslationKeepsTheLayoutRowAndTheCapsInversionApart) {
    hunmin_key_event shifted = hunmin_ibus_translate_key('P', IBUS_SHIFT_MASK, 0, nullptr);
    EXPECT_EQ(shifted.base, static_cast<uint32_t>('p'));
    EXPECT_EQ(shifted.shift, 1u) << "case selects the row; Shift is not a chord bit";
    EXPECT_EQ(shifted.mods, 0u);

    hunmin_key_event caps = hunmin_ibus_translate_key('P', IBUS_LOCK_MASK, 0, nullptr);
    EXPECT_EQ(caps.base, static_cast<uint32_t>('p'));
    EXPECT_EQ(caps.shift, 0u) << "Caps Lock is the layout's `caps` variable, not a shifted row";
    EXPECT_EQ(caps.mods, 0u);

    hunmin_key_event backspace = hunmin_ibus_translate_key(IBUS_KEY_BackSpace, 0, 0, nullptr);
    EXPECT_EQ(backspace.id, HUNMIN_KEY_TEXT);
    EXPECT_EQ(backspace.base, 0x08u);

    hunmin_key_event ctrl_a = hunmin_ibus_translate_key('a', IBUS_CONTROL_MASK, 0, nullptr);
    EXPECT_EQ(ctrl_a.mods, HUNMIN_MOD_CTRL);
    EXPECT_EQ(ctrl_a.base, static_cast<uint32_t>('a'));

    /* #308 canonical printable normalization across frontends. */
    const struct { guint sym; guint state; uint32_t base; uint32_t shift; } norm[] = {
        {'!', 0, '1', 1u}, {'!', IBUS_SHIFT_MASK, '1', 1u},
        {'@', 0, '2', 1u}, {':', 0, ';', 1u}, {'"', 0, '\'', 1u},
        {'?', 0, '/', 1u}, {'~', 0, '`', 1u}, {'_', 0, '-', 1u},
        {'+', 0, '=', 1u}, {'{', 0, '[', 1u}, {'|', 0, '\\', 1u},
        {'<', 0, ',', 1u}, {'>', 0, '.', 1u},
        {' ', 0, ' ', 0u}, {' ', IBUS_SHIFT_MASK, ' ', 1u},
        {'p', IBUS_SHIFT_MASK, 'p', 1u}, {'1', IBUS_SHIFT_MASK, '1', 1u},
    };
    for (const auto &v : norm) {
        const hunmin_key_event ev = hunmin_ibus_translate_key(v.sym, v.state, 0, nullptr);
        EXPECT_EQ(ev.id, HUNMIN_KEY_TEXT);
        EXPECT_EQ(ev.base, v.base) << "sym " << v.sym;
        EXPECT_EQ(ev.shift, v.shift) << "sym " << v.sym;
    }
    const hunmin_key_event nonus = hunmin_ibus_translate_key(0x00e9, 0, 0, nullptr);
    EXPECT_EQ(nonus.base, 0u) << "non-US symbol is not a printable binding";

    /* #308 named F keys map by id only with base=0 and carry shifted state. */
    const struct { guint sym; hunmin_key_id id; } fkeys[] = {
        {IBUS_KEY_F1, HUNMIN_KEY_F1}, {IBUS_KEY_F2, HUNMIN_KEY_F2},
        {IBUS_KEY_F12, HUNMIN_KEY_F12},
    };
    for (const auto &f : fkeys) {
        const hunmin_key_event ev = hunmin_ibus_translate_key(f.sym, 0, 0, nullptr);
        EXPECT_EQ(ev.id, f.id);
        EXPECT_EQ(ev.base, 0u);
        EXPECT_EQ(ev.shift, 0u);
        const hunmin_key_event sh = hunmin_ibus_translate_key(f.sym, IBUS_SHIFT_MASK, 0, nullptr);
        EXPECT_EQ(sh.id, f.id);
        EXPECT_EQ(sh.shift, 1u);
    }

    /* The language key is a STORED row, so this needs the schema's compiled
     * default (§FE17). Read it through the same reader the engine uses rather
     * than restating the pair here. */
    hunmin_ibus_settings *settings = hunmin_ibus_settings_new();
    ASSERT_NE(settings, nullptr);
    hunmin_key_event hangul = hunmin_ibus_translate_key(
        IBUS_KEY_Hangul, 0, 0, hunmin_ibus_settings_keys(settings));
    EXPECT_EQ(hangul.language_key, 1);
    hunmin_ibus_settings_free(settings);
}

/* FE16, option A (issue #319, maintainer ruling 2026-11-22): the highlighted
 * candidate's gloss is published as auxiliary text, tracks the cursor, and
 * clears with the list. The expectation is the STATE's own detail accessor,
 * not a hardcoded string -- one source for the gloss, the signal is what is
 * asserted. The candidate text itself must stay bare Hanja: option A's whole
 * point is that the shared candidate expectations do not move. */
/* FE22: with no composition, the Hanja trigger reads the client selection
 * from set-surrounding-text (only when the client advertises surrounding
 * text), suggestions the Hangul readings, and Return deletes that selection before
 * committing the chosen reading. */
TEST_F(IbusUiTest, ReverseHanjaSelectionDeletesSelectionAndCommitsReading) {
    auto *klass = IBUS_ENGINE_GET_CLASS(engine_);
    klass->set_capabilities(engine_, IBUS_CAP_SURROUNDING_TEXT);
    /* ab水cd, selection 水 = chars [2,3): cursor 3, anchor 2. */
    IBusText *surrounding = ibus_text_new_from_string("ab\xE6\xB0\xB4" "cd");
    g_object_ref_sink(surrounding);
    klass->set_surrounding_text(engine_, surrounding, 3, 2);
    g_object_unref(surrounding);

    captured_.tables.clear();
    captured_.deletes.clear();
    ASSERT_TRUE(Key(IBUS_KEY_Hangul_Hanja));
    ASSERT_FALSE(captured_.tables.empty());
    ASSERT_TRUE(captured_.tables.back().visible);
    ASSERT_EQ(captured_.tables.back().candidates.size(), 1u);
    EXPECT_EQ(captured_.tables.back().candidates[0], "\xEC\x88\x98");

    captured_.commits.clear();
    EXPECT_TRUE(Key(IBUS_KEY_Return));
    ASSERT_EQ(captured_.deletes.size(), 1u);
    EXPECT_EQ(captured_.deletes[0].first, -1);
    EXPECT_EQ(captured_.deletes[0].second, 1u);
    ASSERT_FALSE(captured_.commits.empty());
    EXPECT_EQ(captured_.commits.back(), "\xEC\x88\x98");

    /* Without the surrounding-text capability the same trigger passes through. */
    klass->set_capabilities(engine_, 0);
    surrounding = ibus_text_new_from_string("ab\xE6\xB0\xB4" "cd");
    g_object_ref_sink(surrounding);
    klass->set_surrounding_text(engine_, surrounding, 3, 2);
    g_object_unref(surrounding);
    captured_.tables.clear();
    EXPECT_FALSE(Key(IBUS_KEY_Hangul_Hanja))
        << "Hanja key on an unreadable selection must reach the client";
    EXPECT_TRUE(captured_.tables.empty());
}

TEST_F(IbusUiTest, CandidateGlossRidesTheAuxiliaryTextAndTracksTheCursor) {
    hunmin_state *state = hunmin_ibus_engine_state(HUNMIN_IBUS_ENGINE(engine_));
    Type("rk");
    captured_.aux.clear();
    ASSERT_TRUE(Key(IBUS_KEY_Hangul_Hanja));
    ASSERT_FALSE(captured_.aux.empty()) << "opening the list published no auxiliary text";
    /* FE21 makes row 0 the Hangul buffer, which has no gloss; the first Hanja
     * match is row 1, so the gloss appears once the cursor steps onto it. */
    const std::string gloss0 = hunmin_state_candidate_detail(state, 0);
    EXPECT_TRUE(gloss0.empty()) << "the buffer entry carries no gloss";
    EXPECT_FALSE(captured_.aux.back().visible) << "no gloss on the Hangul entry";
    EXPECT_EQ(captured_.aux.back().text, "");
    ASSERT_FALSE(captured_.tables.empty());
    EXPECT_EQ(captured_.tables.back().candidates[0], "가");
    EXPECT_EQ(captured_.tables.back().candidates[1], "可");

    EXPECT_TRUE(Key(IBUS_KEY_Down));
    const std::string gloss1 = hunmin_state_candidate_detail(state, 1);
    ASSERT_FALSE(gloss1.empty()) << "可 carries a gloss in the data";
    ASSERT_FALSE(captured_.aux.empty());
    EXPECT_TRUE(captured_.aux.back().visible);
    EXPECT_EQ(captured_.aux.back().text, gloss1) << "the gloss must track the cursor";
    EXPECT_NE(gloss1, gloss0) << "the case must distinguish the two candidates' glosses";

    /* Escape closes the list: the gloss goes with it. */
    EXPECT_TRUE(Key(IBUS_KEY_Escape));
    ASSERT_FALSE(captured_.aux.empty());
    EXPECT_FALSE(captured_.aux.back().visible);
    EXPECT_EQ(captured_.aux.back().text, "");

    /* Re-open, step onto the match and commit: the gloss clears too. */
    ASSERT_TRUE(Key(IBUS_KEY_Hangul_Hanja));
    EXPECT_TRUE(Key(IBUS_KEY_Down));
    EXPECT_TRUE(Key(IBUS_KEY_Return));
    ASSERT_FALSE(captured_.aux.empty());
    EXPECT_FALSE(captured_.aux.back().visible);
}


/* The Hanja trigger's platform spellings (issue #319, maintainer instruction
 * 2026-11-22): F9 is the catalogue key, Hangul_Hanja the standard XKB Hanja
 * key (ibus-hangul's default), Control_R what the maintainer's physical Hanja
 * key reports. Each opens the list over a composing word, toggles it closed,
 * and with nothing composing reaches the client. */
TEST_F(IbusUiTest, HanjaTriggerSpellingsOpenAndToggleTheList) {
    for (guint keyval : {IBUS_KEY_Hangul_Hanja, IBUS_KEY_Control_R}) {
        Type("rk");
        captured_.tables.clear();
        EXPECT_TRUE(Key(keyval)) << "trigger 0x" << std::hex << keyval << " declined";
        ASSERT_FALSE(captured_.tables.empty());
        EXPECT_GT(captured_.tables.back().candidates.size(), 0u);
        EXPECT_GT(captured_.shows, 0);
        /* Second press toggles closed, composition kept. */
        EXPECT_TRUE(Key(keyval));
        EXPECT_GT(captured_.hides, 0);
        ASSERT_FALSE(captured_.preedits.empty());
        EXPECT_EQ(captured_.preedits.back().text, "가");
        /* Clean up for the next spelling. */
        Key(IBUS_KEY_space);
        captured_.commits.clear();
        captured_.preedits.clear();
    }
    /* No composition: the trigger is the client's key. */
    EXPECT_FALSE(Key(IBUS_KEY_Hangul_Hanja));
    EXPECT_FALSE(Key(IBUS_KEY_Control_R));
    /* F9 is EXCLUDED (maintainer, 2026-11-22): even over a composing word it
     * is the client's key -- applications map it to their own functions. */
    Type("rk");
    const int shows_before = captured_.shows;
    EXPECT_FALSE(Key(IBUS_KEY_F9)) << "F9 must reach the client on this frontend";
    EXPECT_EQ(captured_.shows, shows_before) << "F9 opened the list";
    Key(IBUS_KEY_space);
}

/* --- issue #316: the fcitx5-pinned behaviours this lane was missing ------- */

/* FE23 identity amendment (2027-01-01): the IBus global engine shares one state
 * across input contexts and the 1.5.26 floor carries no client identity, so
 * focus_out commits the in-flight word to the outgoing client and clears state;
 * focus_in discards anything orphaned (for example a killed client) without
 * committing it to the newly focused client. A fresh composition works after
 * the cycle. */
TEST_F(IbusUiTest, FocusOutCommitsTheWordAndFocusInStartsClean) {
    Type("rk");
    captured_.commits.clear();
    captured_.preedits.clear();
    IBUS_ENGINE_GET_CLASS(engine_)->focus_out(engine_);
    Settle();
    ASSERT_FALSE(captured_.commits.empty())
        << "focus_out flushes the word to the outgoing client";
    EXPECT_EQ(captured_.commits.back(), "가");
    ASSERT_FALSE(captured_.preedits.empty());
    EXPECT_EQ(captured_.preedits.back().text, "");

    IBUS_ENGINE_GET_CLASS(engine_)->focus_in(engine_);
    Settle();
    EXPECT_EQ(captured_.commits.size(), 1u) << "focus_in reset must not commit";
    ASSERT_FALSE(captured_.preedits.empty());
    EXPECT_EQ(captured_.preedits.back().text, "");

    Type("rk");
    ASSERT_FALSE(captured_.preedits.empty());
    EXPECT_EQ(captured_.preedits.back().text, "가")
        << "a fresh composition starts clean after the focus cycle";
}

/* FE23 identity amendment: focus_out tears the candidate window down with the
 * rest of the shared state, and focus_in does not restore a dead client's list.
 * A freshly opened list after the cycle still selects and commits once. */
TEST_F(IbusUiTest, FocusOutClosesTheCandidateWindowAndFocusInDoesNotRestoreIt) {
    Type("rk");
    ASSERT_TRUE(Key(IBUS_KEY_Hangul_Hanja));
    ASSERT_FALSE(captured_.tables.empty());
    EXPECT_TRUE(captured_.tables.back().visible);

    captured_.tables.clear();
    IBUS_ENGINE_GET_CLASS(engine_)->focus_out(engine_);
    Settle();
    for (const auto &t : captured_.tables)
        EXPECT_FALSE(t.visible) << "candidate table hidden on focus_out";

    captured_.tables.clear();
    IBUS_ENGINE_GET_CLASS(engine_)->focus_in(engine_);
    Settle();
    for (const auto &t : captured_.tables)
        EXPECT_FALSE(t.visible) << "a previous client's candidate window is not restored";

    Type("rk");
    ASSERT_TRUE(Key(IBUS_KEY_Hangul_Hanja));
    ASSERT_FALSE(captured_.tables.empty());
    ASSERT_TRUE(captured_.tables.back().visible);
    const std::string second = captured_.tables.back().candidates.at(1);
    captured_.commits.clear();
    IBUS_ENGINE_GET_CLASS(engine_)->candidate_clicked(engine_, 1, 1, 0);
    Settle();
    ASSERT_FALSE(captured_.commits.empty());
    EXPECT_EQ(captured_.commits.back(), second);
    EXPECT_EQ(captured_.commits.size(), 1u) << "one selection commits exactly once";
}

/* IBus calls reset() where fcitx5's host resets the context. This engine's
 * reset delivers then drops (the same flush the focus path performs); a
 * missing vfunc would leave the composition to be silently discarded. */
TEST_F(IbusUiTest, ResetDeliversTheWordAndKeepsTheMode) {
    EXPECT_TRUE(Key(IBUS_KEY_Hangul));
    Type("r");
    captured_.commits.clear();
    IBUS_ENGINE_GET_CLASS(engine_)->reset(engine_);
    Settle();
    ASSERT_FALSE(captured_.commits.empty());
    EXPECT_EQ(captured_.commits.back(), "r");
    EXPECT_TRUE(Key('k'));
    ASSERT_FALSE(captured_.preedits.empty());
    EXPECT_EQ(captured_.preedits.back().text, "k") << "reset returned the mode to Hangul";
}

/* FE23 explicit teardown: IBus calls disable() when the IM is deactivated. The
 * in-flight word is committed to the outgoing client and the shared state is
 * reset so the next client starts clean and no candidate window leaks. */
TEST_F(IbusUiTest, DisableFlushesTheWordAndResets) {
    ASSERT_NE(nullptr, IBUS_ENGINE_GET_CLASS(engine_)->disable);
    Type("rk");
    ASSERT_FALSE(captured_.preedits.empty());
    EXPECT_EQ(captured_.preedits.back().text, "가");
    captured_.commits.clear();
    captured_.preedits.clear();
    captured_.tables.clear();

    IBUS_ENGINE_GET_CLASS(engine_)->disable(engine_);
    Settle();
    ASSERT_FALSE(captured_.commits.empty());
    EXPECT_EQ(captured_.commits.back(), "가");
    EXPECT_EQ(captured_.commits.size(), 1u);
    ASSERT_FALSE(captured_.preedits.empty());
    EXPECT_EQ(captured_.preedits.back().text, "");
    for (const auto &t : captured_.tables)
        EXPECT_FALSE(t.visible) << "candidate table leaked across disable";

    /* The next client starts from an empty composition. */
    Type("rk");
    ASSERT_FALSE(captured_.preedits.empty());
    EXPECT_EQ(captured_.preedits.back().text, "가");
}

/* The mouse half of candidate selection: fcitx5's D2 selects through
 * list->candidate(i).select(ic); the IBus panel reports a click through the
 * candidate_clicked vfunc. The chosen text is committed, the source syllable
 * is dropped, and the host window is told to hide. */
TEST_F(IbusUiTest, CandidateClickedCommitsTheChosenText) {
    Type("rk");
    ASSERT_TRUE(Key(IBUS_KEY_Hangul_Hanja));
    ASSERT_FALSE(captured_.tables.empty());
    const std::string second = captured_.tables.back().candidates.at(1);
    captured_.commits.clear();
    IBUS_ENGINE_GET_CLASS(engine_)->candidate_clicked(engine_, 1, 1, 0);
    Settle();
    ASSERT_FALSE(captured_.commits.empty());
    EXPECT_EQ(captured_.commits.back(), second);
    ASSERT_FALSE(captured_.preedits.empty());
    EXPECT_EQ(captured_.preedits.back().text, "");
    EXPECT_GT(captured_.hides, 0);
}

/* FE21 partial conversion (#303) on the host surface: a selection publishes
 * the remainder as the new table, the converted prefix + remainder as the
 * preedit, and the Hanja key cancels the whole session in one gesture. */
TEST_F(IbusUiTest, PartialSelectionReopensTheLookupTableOnTheRemainder) {
    /* 대한민국의 in dubeolsik; the keys are engine-measured. */
    Type("eogksalsrnrdml");
    ASSERT_TRUE(Key(IBUS_KEY_Hangul_Hanja));
    ASSERT_FALSE(captured_.tables.empty());
    EXPECT_EQ(captured_.tables.back().candidates[0], "대한민국의");
    EXPECT_EQ(captured_.tables.back().candidates[1], "大韓民國");

    ASSERT_TRUE(Key(IBUS_KEY_Down));
    const size_t showsBefore = captured_.shows;
    captured_.commits.clear();
    ASSERT_TRUE(Key(IBUS_KEY_Return));
    ASSERT_FALSE(captured_.tables.empty());
    EXPECT_TRUE(captured_.tables.back().visible) << "the table must stay shown";
    EXPECT_EQ(captured_.tables.back().candidates[0], "의")
        << "the round is the uncovered remainder";
    ASSERT_FALSE(captured_.preedits.empty());
    EXPECT_EQ(captured_.preedits.back().text, "大韓民國의");
    EXPECT_TRUE(captured_.commits.empty()) << "nothing is delivered mid-session";
    EXPECT_GT(captured_.shows, showsBefore) << "the host was not shown the new list";

    /* The Hanja key cancels every round: the composition is the original
     * Hangul again and no text reached the client. */
    ASSERT_TRUE(Key(IBUS_KEY_Hangul_Hanja));
    ASSERT_FALSE(captured_.preedits.empty());
    EXPECT_EQ(captured_.preedits.back().text, "대한민국의");
    EXPECT_TRUE(captured_.commits.empty());
    EXPECT_GT(captured_.hides, 0) << "cancel must hide the host window";
}

/* Paging keys are the panel's vfuncs, not key events: the cursor moves by a
 * page and the published table says where Return will land. 가 has 65
 * candidates against a page of 9, so this is the pagination path. */
TEST_F(IbusUiTest, PageDownAndPageUpMoveTheCursorByAPage) {
    Type("rk");
    ASSERT_TRUE(Key(IBUS_KEY_Hangul_Hanja));
    ASSERT_FALSE(captured_.tables.empty());
    ASSERT_GT(captured_.tables.back().candidates.size(), 9u);

    IBUS_ENGINE_GET_CLASS(engine_)->page_down(engine_);
    Settle();
    ASSERT_FALSE(captured_.tables.empty());
    EXPECT_EQ(captured_.tables.back().cursor, 9u);

    IBUS_ENGINE_GET_CLASS(engine_)->page_up(engine_);
    Settle();
    ASSERT_FALSE(captured_.tables.empty());
    EXPECT_EQ(captured_.tables.back().cursor, 0u);
}

/* Keys that are not composition input must reach the client. A key RELEASE
 * (IBus delivers both halves) and a bare Shift press are declined BEFORE the
 * state: they publish nothing and leave the word in flight alone. A Ctrl
 * chord is declined too, but through the shared layer's boundary rule
 * (classify(): "a chord belongs to the application") -- so it delivers the
 * word in flight on its way out, exactly as space does. */
TEST_F(IbusUiTest, ReleaseBareShiftAndChordAreDeclined) {
    Type("rk");
    const size_t before = Events();
    EXPECT_FALSE(Key('r', IBUS_RELEASE_MASK));
    EXPECT_FALSE(Key(IBUS_KEY_Shift_L));
    EXPECT_EQ(Events(), before) << "a release or a bare Shift published something";
    EXPECT_EQ(captured_.preedits.back().text, "가") << "the word in flight was disturbed";

    captured_.commits.clear();
    EXPECT_FALSE(Key('a', IBUS_CONTROL_MASK)) << "Ctrl+A is the application's key";
    ASSERT_FALSE(captured_.commits.empty());
    EXPECT_EQ(captured_.commits.back(), "가") << "the chord is a boundary: the word is delivered";
    ASSERT_FALSE(captured_.preedits.empty());
    EXPECT_EQ(captured_.preedits.back().text, "");
}

/* The host panel's language indicator: fcitx5 draws the IM label in auxUp;
 * IBus's equivalent is the engine property the panel shows. The label must
 * track the mode the engine is actually in, on every switch. */
TEST_F(IbusUiTest, ModePropertyTracksTheLanguage) {
    EXPECT_TRUE(Key('r'));
    ASSERT_FALSE(captured_.prop_labels.empty());
    EXPECT_EQ(captured_.prop_labels.back(), "한");
    EXPECT_TRUE(Key(IBUS_KEY_Hangul));
    ASSERT_FALSE(captured_.prop_labels.empty());
    EXPECT_EQ(captured_.prop_labels.back(), "영");
    EXPECT_TRUE(Key(IBUS_KEY_Hangul));
    EXPECT_EQ(captured_.prop_labels.back(), "한");
}

/* Issue #342 / FE23 identity amendment: after an app switch the panel must say
 * the language the first key will actually land in, but a dead client's preedit
 * is not republished to the newly focused client. The assertion is the
 * OBSERVABLE label/preedit after the vfunc, not internal state. */
TEST_F(IbusUiTest, FocusInRepublishesTheModeButNotADeadPreedit) {
    EXPECT_TRUE(Key(IBUS_KEY_Hangul));
    ASSERT_FALSE(captured_.prop_labels.empty());
    EXPECT_EQ(captured_.prop_labels.back(), "영");

    Type("r");
    IBUS_ENGINE_GET_CLASS(engine_)->focus_out(engine_);
    Settle();

    captured_.prop_labels.clear();
    captured_.preedits.clear();
    IBUS_ENGINE_GET_CLASS(engine_)->focus_in(engine_);
    Settle();
    ASSERT_FALSE(captured_.prop_labels.empty()) << "focus_in must republish the panel language";
    EXPECT_EQ(captured_.prop_labels.back(), "영") << "the panel said Hangul while the next key would be Latin";
    ASSERT_FALSE(captured_.preedits.empty());
    EXPECT_EQ(captured_.preedits.back().text, "")
        << "a previous client's preedit is discarded, not republished";
}

#ifdef HUNMIN_TRACE
/* Issue #342: a 22.04 host may not be able to export the personal key log.
 * The diagnostic property is the log-free substitute: after an app switch it
 * states the mode and whether a boundary judged, then the first key the
 * engine actually handled. These are facts for the maintainer to classify,
 * not a verdict -- the test pins that the facts reach the property surface.
 * Compiled only with the opt-in trace engine, which owns the property. */
TEST_F(IbusUiTest, DiagnosticPropertyReportsTheFirstKeyAfterFocusIn) {
    EXPECT_TRUE(Key(IBUS_KEY_Hangul));        /* Latin */
    captured_.diag_labels.clear();
    IBUS_ENGINE_GET_CLASS(engine_)->focus_in(engine_);
    Settle();
    ASSERT_FALSE(captured_.diag_labels.empty())
        << "focus_in must publish a diagnostic on the property surface";
    EXPECT_NE(captured_.diag_labels.back().find("mode=latin"), std::string::npos);
    EXPECT_NE(captured_.diag_labels.back().find("judged=0"), std::string::npos);

    captured_.diag_labels.clear();
    EXPECT_TRUE(Key('k'));
    Settle();
    ASSERT_FALSE(captured_.diag_labels.empty())
        << "the first key after entry must publish its own fact";
    EXPECT_NE(captured_.diag_labels.back().find("first_key="), std::string::npos);
    EXPECT_NE(captured_.diag_labels.back().find("used1"),
              std::string::npos) << "the key was consumed in Latin";
}
#endif

/* Caps Lock is the layout's `caps` variable, not a shifted row -- asserted
 * here as COMPOSITION, the half the translation unit test cannot see. The
 * expectations are tests/golden/p2-2-4-3-caps.jsonl (cases caps-tier-blocked /
 * caps-tier-open), the same authority fcitx5's D1 replays: on sin3-p2-yet
 * with Caps Lock the symbol tier is BLOCKED (j k stays choseong jamo), and
 * without it the tier opens (j k 1 -> ㅇµ). The word layer holds the text to
 * the boundary, so the commit lands on space. */
TEST_F(IbusUiTest, CapsLockBlocksTheSymbolTier) {
    hunmin_state *state = hunmin_ibus_engine_state(HUNMIN_IBUS_ENGINE(engine_));
    ASSERT_TRUE(hunmin_state_set_layouts(state, "sin3-p2-yet", NULL));

    EXPECT_TRUE(Key('J', IBUS_LOCK_MASK));
    EXPECT_TRUE(Key('K', IBUS_LOCK_MASK));
    ASSERT_FALSE(captured_.preedits.empty());
    EXPECT_EQ(captured_.preedits.back().text, "ᅁᅠ") << "caps must block the symbol tier";
    EXPECT_TRUE(Key('1', IBUS_LOCK_MASK));
    captured_.commits.clear();
    EXPECT_FALSE(Key(IBUS_KEY_space));
    ASSERT_FALSE(captured_.commits.empty());
    EXPECT_EQ(captured_.commits.back(), "ᅁᅠ1");

    /* The same keys without Caps Lock: the tier opens. */
    EXPECT_TRUE(Key('j'));
    EXPECT_TRUE(Key('k'));
    EXPECT_TRUE(Key('1'));
    ASSERT_FALSE(captured_.preedits.empty());
    EXPECT_EQ(captured_.preedits.back().text, "ㅇµ");
    captured_.commits.clear();
    EXPECT_FALSE(Key(IBUS_KEY_space));
    ASSERT_FALSE(captured_.commits.empty());
    EXPECT_EQ(captured_.commits.back(), "ㅇµ");
}


/* #308 selection keys on the shared Linux frontend: default F1/F2 select
 * displayed ranks 0/1, an explicit digit/Space config selects its rank while
 * open, and an invalid stored list falls closed to F1/F2. */
TEST_F(IbusUiTest, Fe24SelectionKeysDefaultAndConfigured) {
    hunmin_state *state = hunmin_ibus_engine_state(HUNMIN_IBUS_ENGINE(engine_));
    ASSERT_NE(nullptr, state);
    ASSERT_TRUE(hunmin_state_set_layouts(state, "sin3-p2-basic", "us-qwerty"));
    hunmin_state_set_candidate_options(state, 1, 2, 0, 0);

    Type("kf");
    ASSERT_FALSE(captured_.tables.empty());
    captured_.commits.clear();
    EXPECT_TRUE(Key(IBUS_KEY_F1));
    ASSERT_FALSE(captured_.commits.empty());
    EXPECT_EQ(captured_.commits.back(), "가나 ");

    hunmin_state_reset(state);
    Type("kf");
    captured_.commits.clear();
    EXPECT_TRUE(Key(IBUS_KEY_F2));
    ASSERT_FALSE(captured_.commits.empty());
    EXPECT_EQ(captured_.commits.back(), "가다 ");

    ASSERT_EQ(hunmin_state_set_candidate_select_keys(state, "U+0031,U+0020,,,,,,"), 1);
    hunmin_state_reset(state);
    Type("kf");
    captured_.commits.clear();
    EXPECT_TRUE(Key('1'));
    ASSERT_FALSE(captured_.commits.empty());
    EXPECT_EQ(captured_.commits.back(), "가나 ");

    hunmin_state_reset(state);
    Type("kf");
    captured_.commits.clear();
    EXPECT_TRUE(Key(IBUS_KEY_space));
    ASSERT_FALSE(captured_.commits.empty());
    EXPECT_EQ(captured_.commits.back(), "가다 ");

    /* Invalid list falls back to default F1/F2. */
    ASSERT_EQ(hunmin_state_set_candidate_select_keys(state, "F1,F1,,,,,,"), 0);
    EXPECT_STREQ(hunmin_state_candidate_select_keys(state), "F1,F2,,,,,,");
    hunmin_state_reset(state);
    Type("kf");
    captured_.commits.clear();
    EXPECT_TRUE(Key(IBUS_KEY_F1));
    ASSERT_FALSE(captured_.commits.empty());
    EXPECT_EQ(captured_.commits.back(), "가나 ");
    hunmin_state_reset(state);
}

/* FE24 candidates ride the one lookup table surface (page 9 ceiling), with
 * the trial relative-confidence auxiliary detail when at least two rows are
 * shown, and Return commits the highlighted row. */
TEST_F(IbusUiTest, Fe24CandidatesRideTheOneLookupTable) {
#ifdef HUNMIN_SUGGESTION_RECORD
    char base[] = "/tmp/hunmin-ibus-fe24-XXXXXX";
    ASSERT_NE(nullptr, mkdtemp(base));
    const char *old_en = getenv("HUNMIN_SUGGESTION_ENABLED");
    const char *old_xdg = getenv("XDG_STATE_HOME");
    const std::string saved_en = old_en ? old_en : "", saved_xdg = old_xdg ? old_xdg : "";
    setenv("HUNMIN_SUGGESTION_ENABLED", "1", 1);
    setenv("XDG_STATE_HOME", base, 1);
    hunmin_suggestion_frontend_shutdown();
    hunmin_suggestion_frontend_start();
    const std::string sdir = std::string(base) + "/hunmin";
#endif
    hunmin_state *state = hunmin_ibus_engine_state(HUNMIN_IBUS_ENGINE(engine_));
    ASSERT_NE(nullptr, state);
    ASSERT_TRUE(hunmin_state_set_layouts(state, "sin3-p2-basic", "us-qwerty"));
    hunmin_state_set_candidate_options(state, 1, 2, 0, 1);
    captured_.tables.clear();
    captured_.aux.clear();
    captured_.commits.clear();
    Type("kf");
    ASSERT_FALSE(captured_.tables.empty());
    const auto &table = captured_.tables.back();
    EXPECT_TRUE(table.visible);
    EXPECT_EQ(table.page_size, 9u);
    ASSERT_EQ(table.candidates.size(), 2u);
    EXPECT_EQ(table.candidates[0], "가나");
    EXPECT_EQ(table.candidates[1], "가다");
    ASSERT_FALSE(captured_.aux.empty());
    EXPECT_TRUE(captured_.aux.back().visible);
    ASSERT_FALSE(captured_.aux.back().text.empty());
    EXPECT_EQ('%', captured_.aux.back().text.back());
    EXPECT_EQ(captured_.aux.back().text,
              std::string(hunmin_state_candidate_detail(
                  state, hunmin_state_candidate_cursor(state))));
#ifdef HUNMIN_SUGGESTION_RECORD
    auto ring_ingest_seq = [&]() -> uint64_t {
        uint8_t key[32], kid[8];
        if (suggestion_key_load(sdir.c_str(), key) != 0) return 0;
        suggestion_key_id(key, kid);
        suggestion_ring_file rf;
        if (suggestion_ring_file_open(sdir.c_str(), 0, &rf) != 0) return 0;
        suggestion_ring_header h;
        int pos = -1, recov = 0;
        uint64_t seq = suggestion_ring_load(&rf, kid, &h, &pos, &recov) == 0
            ? h.ingest_seq : 0;
        suggestion_ring_file_close(&rf);
        return seq;
    };
    auto scan_latest = [&](hunmin_suggestion_record *out) {
        uint8_t key[32], kid[8], slot[SUGGESTION_RING_SLOT_BYTES];
        if (suggestion_key_load(sdir.c_str(), key) != 0) return false;
        suggestion_key_id(key, kid);
        suggestion_ring_file rf;
        if (suggestion_ring_file_open(sdir.c_str(), 0, &rf) != 0) return false;
        bool got = false;
        uint64_t best = 0;
        for (int i = 0; i < SUGGESTION_RING_SLOTS; i++) {
            if (suggestion_ring_file_read_at(&rf, 256ull + (uint64_t)i * 1024ull, slot, sizeof slot) != 0) break;
            hunmin_suggestion_record_v2 tmp2;
            if (suggestion_ring_slot_decode_any(slot, i, kid, &tmp2) == 1 && tmp2.v1.seq >= best) {
                best = tmp2.v1.seq; *out = tmp2.v1; got = true;
            }
        }
        suggestion_ring_file_close(&rf);
        return got;
    };
    hunmin_suggestion_record rec;
    ASSERT_TRUE(scan_latest(&rec));
    const uint64_t sid = rec.sid;
    EXPECT_GE(rec.seq, 1u);
    EXPECT_STREQ(rec.fe, "ibus");
    EXPECT_STREQ(rec.lay, "sin3-p2-basic");
    EXPECT_STREQ(rec.mv, "fixture/1") << "record mv must be the base model, not provider-suffixed";
    EXPECT_STREQ(rec.ok, "completion");
    EXPECT_STREQ(rec.oc, "pending");
    EXPECT_GE(rec.on, 1u);
    EXPECT_LE(rec.on, 2u);
    EXPECT_LT(rec.rk, rec.on);
#endif
    EXPECT_TRUE(Key(IBUS_KEY_Down));
    const int hides_before = captured_.hides;
    EXPECT_TRUE(Key(IBUS_KEY_Return));
    ASSERT_FALSE(captured_.commits.empty());
    EXPECT_FALSE(captured_.commits.back().empty());
    EXPECT_GT(captured_.hides, hides_before);

    /* One shown candidate: 100% under relative-shown-softmax-v2. */
    hunmin_state_reset(state);
    captured_.tables.clear();
    captured_.aux.clear();
    Type("kk");
    ASSERT_FALSE(captured_.tables.empty());
    const auto &one = captured_.tables.back();
    ASSERT_EQ(one.candidates.size(), 1u);
    EXPECT_EQ(one.candidates[0], "까");
    ASSERT_FALSE(captured_.aux.empty());
    EXPECT_TRUE(captured_.aux.back().visible);
    EXPECT_EQ(captured_.aux.back().text, "100%");
#ifdef HUNMIN_SUGGESTION_RECORD
    {
        /* Selection is a trigger: the kept round was ingested into engine state
         * (header ingest_seq advanced, ring slot consumed, snapshot written)
         * and a later pending round still appears in the ring. */
        EXPECT_GE(ring_ingest_seq(), rec.seq)
            << "selection trigger did not ingest the settled kept round";
        EXPECT_TRUE(g_file_test((sdir + "/suggestion-state-a").c_str(), G_FILE_TEST_EXISTS) ||
                    g_file_test((sdir + "/suggestion-state-b").c_str(), G_FILE_TEST_EXISTS))
            << "engine sink wrote no personal-state snapshot";
        hunmin_suggestion_record latest;
        ASSERT_TRUE(scan_latest(&latest));
        EXPECT_STREQ(latest.oc, "pending") << "new shown round should remain pending after ingest";
        (void)sid;
    }
    hunmin_suggestion_frontend_shutdown();
    if (old_en) setenv("HUNMIN_SUGGESTION_ENABLED", saved_en.c_str(), 1);
    else unsetenv("HUNMIN_SUGGESTION_ENABLED");
    if (old_xdg) setenv("XDG_STATE_HOME", saved_xdg.c_str(), 1);
    else unsetenv("XDG_STATE_HOME");
    for (const char *f : {"suggestion-key", "suggestion-ring", "suggestion.lock",
                              "suggestion-state-a", "suggestion-state-b",
                              "suggestion-state-a.tmp", "suggestion-state-b.tmp"}) {
        std::string p = sdir + "/" + f;
        remove(p.c_str());
    }
    rmdir(sdir.c_str());
    rmdir(base);
#endif
}

#ifdef HUNMIN_SUGGESTION_RECORD
/* M4: reset nonce / opt-in / candidate row changes with an open FE24 round
 * must not commit the composing word; reset clears state/files before apply,
 * and a live ON->OFF settles the open round while the writer is still enabled. */
TEST_F(IbusUiTest, SuggestionSettingsChangesDoNotCommitOpenRound) {
    char base[] = "/tmp/hunmin-ibus-m4-XXXXXX";
    ASSERT_NE(nullptr, mkdtemp(base));
    const char *old_en = getenv("HUNMIN_SUGGESTION_ENABLED");
    const char *old_xdg = getenv("XDG_STATE_HOME");
    const std::string saved_en = old_en ? old_en : "", saved_xdg = old_xdg ? old_xdg : "";
    unsetenv("HUNMIN_SUGGESTION_ENABLED");
    setenv("XDG_STATE_HOME", base, 1);
    hunmin_suggestion_frontend_shutdown();
    const std::string sdir = std::string(base) + "/hunmin";
    GSettings *gs = g_settings_new("org.freedesktop.ibus.engine.hunmin");
    ASSERT_NE(nullptr, gs);
    g_settings_set_string(gs, "hangul-layout", "sin3-p2-basic");
    g_settings_set_string(gs, "latin-layout", "us-qwerty");
    g_settings_set_string(gs, "commit-unit", "word");
    g_settings_set_boolean(gs, "candidate-enabled", TRUE);
    g_settings_set_int(gs, "candidate-max", 2);
    g_settings_set_int(gs, "candidate-min-margin-milli", 0);
    g_settings_set_boolean(gs, "suggestion-record", TRUE);
    g_settings_set_uint(gs, "suggestion-reset-nonce", 0);

    auto scan_latest = [&](hunmin_suggestion_record *out) {
        uint8_t key[32], kid[8], slot[SUGGESTION_RING_SLOT_BYTES];
        if (suggestion_key_load(sdir.c_str(), key) != 0) return false;
        suggestion_key_id(key, kid);
        suggestion_ring_file rf;
        if (suggestion_ring_file_open(sdir.c_str(), 0, &rf) != 0) return false;
        bool got = false;
        uint64_t best = 0;
        for (int i = 0; i < SUGGESTION_RING_SLOTS; i++) {
            if (suggestion_ring_file_read_at(&rf, 256ull + (uint64_t)i * 1024ull,
                                             slot, sizeof slot) != 0) break;
            hunmin_suggestion_record_v2 tmp2;
            if (suggestion_ring_slot_decode_any(slot, i, kid, &tmp2) == 1 && tmp2.v1.seq >= best) {
                best = tmp2.v1.seq; *out = tmp2.v1; got = true;
            }
        }
        suggestion_ring_file_close(&rf);
        return got;
    };
    hunmin_state *state = hunmin_ibus_engine_state(HUNMIN_IBUS_ENGINE(engine_));
    ASSERT_NE(nullptr, state);
    ASSERT_TRUE(hunmin_state_set_layouts(state, "sin3-p2-basic", "us-qwerty"));
    hunmin_state_set_candidate_options(state, 1, 2, 0, 1);

    /* Open an FE24 round and write a pending record. */
    Type("kf");
    ASSERT_FALSE(captured_.tables.empty());
    hunmin_suggestion_record rec;
    ASSERT_TRUE(scan_latest(&rec));
    ASSERT_STREQ(rec.oc, "pending");
    captured_.commits.clear();
    captured_.preedits.clear();

    /* Reset nonce: reset/files delete must run before row application and must
     * not commit the composing word or write a stale settlement. */
    g_settings_set_uint(gs, "suggestion-reset-nonce", 1);
    EXPECT_TRUE(captured_.commits.empty()) << "reset nonce committed the composing word";
    EXPECT_FALSE(scan_latest(&rec)) << "reset nonce left suggestion files";
    EXPECT_FALSE(g_file_test((sdir + "/suggestion-ring").c_str(), G_FILE_TEST_EXISTS));

    /* Live ON -> OFF with an open round: settle before disabling, no commit. */
    hunmin_state_reset(state);
    hunmin_state_set_candidate_options(state, 1, 2, 0, 1);
    captured_.commits.clear();
    Type("kf");
    ASSERT_TRUE(scan_latest(&rec));
    ASSERT_STREQ(rec.oc, "pending");
    captured_.commits.clear();
    g_settings_set_boolean(gs, "suggestion-record", FALSE);
    EXPECT_TRUE(captured_.commits.empty()) << "opt-in change committed the composing word";
    /* Disable settles the open round dismissed then runs one ingest/flush
     * before unbinding: the ring slot is consumed into state. */
    uint64_t off_ingest = 0;
    {
        uint8_t key[32], kid[8];
        ASSERT_EQ(0, suggestion_key_load(sdir.c_str(), key));
        suggestion_key_id(key, kid);
        suggestion_ring_file rf;
        ASSERT_EQ(0, suggestion_ring_file_open(sdir.c_str(), 0, &rf));
        suggestion_ring_header h;
        int pos = -1, recov = 0;
        if (suggestion_ring_load(&rf, kid, &h, &pos, &recov) == 0) off_ingest = h.ingest_seq;
        suggestion_ring_file_close(&rf);
    }
    EXPECT_GE(off_ingest, rec.seq) << "OFF settlement was not ingested into engine state";
    EXPECT_TRUE(g_file_test((sdir + "/suggestion-state-a").c_str(), G_FILE_TEST_EXISTS) ||
                g_file_test((sdir + "/suggestion-state-b").c_str(), G_FILE_TEST_EXISTS))
        << "engine sink wrote no state snapshot on OFF";

    /* Candidate option change with an open round: no client commit. */
    g_settings_set_boolean(gs, "suggestion-record", TRUE);
    hunmin_state_reset(state);
    hunmin_state_set_candidate_options(state, 1, 2, 0, 1);
    captured_.commits.clear();
    Type("kf");
    ASSERT_TRUE(scan_latest(&rec));
    ASSERT_STREQ(rec.oc, "pending");
    captured_.commits.clear();
    g_settings_set_int(gs, "candidate-max", 3);
    EXPECT_TRUE(captured_.commits.empty()) << "candidate row change committed the word";

    hunmin_suggestion_frontend_shutdown();
    g_settings_reset(gs, "hangul-layout");
    g_settings_reset(gs, "latin-layout");
    g_settings_reset(gs, "commit-unit");
    g_settings_reset(gs, "candidate-enabled");
    g_settings_reset(gs, "candidate-max");
    g_settings_reset(gs, "candidate-min-margin-milli");
    g_settings_reset(gs, "candidate-select-keys");
    g_settings_reset(gs, "suggestion-record");
    g_settings_reset(gs, "suggestion-reset-nonce");
    g_clear_object(&gs);
    if (old_en) setenv("HUNMIN_SUGGESTION_ENABLED", saved_en.c_str(), 1);
    else unsetenv("HUNMIN_SUGGESTION_ENABLED");
    if (old_xdg) setenv("XDG_STATE_HOME", saved_xdg.c_str(), 1);
    else unsetenv("XDG_STATE_HOME");
    for (const char *f : {"suggestion-key", "suggestion-ring", "suggestion.lock",
                              "suggestion-state-a", "suggestion-state-b",
                              "suggestion-state-a.tmp", "suggestion-state-b.tmp"}) {
        std::string p = sdir + "/" + f;
        remove(p.c_str());
    }
    rmdir(sdir.c_str());
    rmdir(base);
}
#endif

#ifdef HUNMIN_SUGGESTION_RECORD
/* M3: disposing one IBus engine settles its own state while the process session
 * and secure state survive for other live engines; the last engine shuts the
 * process hook down. */
TEST_F(IbusUiTest, SuggestionHookLifecycleMultiEngineDispose) {
    char base[] = "/tmp/hunmin-ibus-lifecycle-XXXXXX";
    ASSERT_NE(nullptr, mkdtemp(base));
    const char *old_en = getenv("HUNMIN_SUGGESTION_ENABLED");
    const char *old_xdg = getenv("XDG_STATE_HOME");
    const std::string saved_en = old_en ? old_en : "", saved_xdg = old_xdg ? old_xdg : "";
    setenv("HUNMIN_SUGGESTION_ENABLED", "1", 1);
    setenv("XDG_STATE_HOME", base, 1);
    hunmin_suggestion_frontend_shutdown();
    hunmin_suggestion_frontend_start();
    const std::string sdir = std::string(base) + "/hunmin";
    hunmin_suggestion_session *s0 = hunmin_suggestion_frontend_session();
    ASSERT_NE(nullptr, s0);
    ASSERT_TRUE(hunmin_suggestion_session_enabled(s0));

    IBusEngine *second = ibus_engine_new_with_type(
        HUNMIN_TYPE_IBUS_ENGINE, "hunmin-extra",
        "/org/freedesktop/IBus/Engine/hunmin_extra_462", connection_);
    ASSERT_NE(nullptr, second);
    hunmin_state *s2 = hunmin_ibus_engine_state(HUNMIN_IBUS_ENGINE(second));
    ASSERT_NE(nullptr, s2);
    ASSERT_TRUE(hunmin_state_set_layouts(s2, "sin3-p2-basic", "us-qwerty"));
    hunmin_state_set_candidate_options(s2, 1, 2, 0, 1);
    hunmin_key_event ev{};
    ev.id = HUNMIN_KEY_TEXT;
    ev.base = 'k';
    ev.candidates_open = hunmin_state_candidates_open(s2);
    (void)hunmin_state_key(s2, &ev);
    ev.base = 'f';
    ev.candidates_open = hunmin_state_candidates_open(s2);
    (void)hunmin_state_key(s2, &ev);

    auto scan_latest = [&](hunmin_suggestion_record *out) {
        uint8_t key[32], kid[8], slot[SUGGESTION_RING_SLOT_BYTES];
        if (suggestion_key_load(sdir.c_str(), key) != 0) return false;
        suggestion_key_id(key, kid);
        suggestion_ring_file rf;
        if (suggestion_ring_file_open(sdir.c_str(), 0, &rf) != 0) return false;
        bool got = false;
        uint64_t best = 0;
        for (int i = 0; i < SUGGESTION_RING_SLOTS; i++) {
            if (suggestion_ring_file_read_at(&rf, 256ull + (uint64_t)i * 1024ull,
                                             slot, sizeof slot) != 0) break;
            hunmin_suggestion_record_v2 tmp2;
            if (suggestion_ring_slot_decode_any(slot, i, kid, &tmp2) == 1 && tmp2.v1.seq >= best) {
                best = tmp2.v1.seq; *out = tmp2.v1; got = true;
            }
        }
        suggestion_ring_file_close(&rf);
        return got;
    };
    hunmin_suggestion_record rec;
    ASSERT_TRUE(scan_latest(&rec));
    const uint64_t seq = rec.seq;
    ASSERT_STREQ(rec.oc, "pending");

    g_object_run_dispose(G_OBJECT(second));
    g_object_unref(second);
    EXPECT_EQ(s0, hunmin_suggestion_frontend_session())
        << "disposing one engine shut down the process session used by another";
    EXPECT_TRUE(scan_latest(&rec) && strcmp(rec.oc, "unknown") == 0)
        << "disposed engine's pending round did not settle unknown: " << rec.oc;

    hunmin_suggestion_frontend_set_secure(1);
    ASSERT_TRUE(hunmin_suggestion_frontend_is_secure());
    g_object_run_dispose(G_OBJECT(engine_));
    EXPECT_EQ(nullptr, hunmin_suggestion_frontend_session())
        << "last engine dispose must shut down the process hook";
    EXPECT_FALSE(hunmin_suggestion_frontend_is_secure());

    if (old_en) setenv("HUNMIN_SUGGESTION_ENABLED", saved_en.c_str(), 1);
    else unsetenv("HUNMIN_SUGGESTION_ENABLED");
    if (old_xdg) setenv("XDG_STATE_HOME", saved_xdg.c_str(), 1);
    else unsetenv("XDG_STATE_HOME");
    for (const char *f : {"suggestion-key", "suggestion-ring", "suggestion.lock",
                              "suggestion-state-a", "suggestion-state-b",
                              "suggestion-state-a.tmp", "suggestion-state-b.tmp"}) {
        std::string p = sdir + "/" + f;
        remove(p.c_str());
    }
    rmdir(sdir.c_str());
    rmdir(base);
}
#endif

}  // namespace
