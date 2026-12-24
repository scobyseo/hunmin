/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * Tier D1 for the IBus settings store (issue #327, docs/SPEC-FRONTEND.md §FE17).
 *
 * Why these cases exist in this shape: the five rows used to be two environment
 * seams, so nothing could assert what a person sets. Now the schema is the
 * store, and the questions worth a red run are the ones §IBC measured —
 *
 *   does a stored value reach the ENGINE (not just the store)?
 *   does a bad value degrade and say so, instead of becoming a dead row?
 *   does a change reach a RUNNING engine without a restart?
 *   is the fifth row read with IBus's own grammar, including the two corners
 *   that grammar handles badly (Release parses but can never fire here; Meta
 *   trips an IBUS-CRITICAL and is refused before IBus sees it)?
 *
 * No bus, no daemon, no display, and no dconf: GSETTINGS_BACKEND=memory is set
 * by the test's environment (see test/CMakeLists.txt), because a dconf-backed
 * store cannot be isolated from a test by environment — a write under
 * dbus-run-session with a redirected XDG_CONFIG_HOME lands in the developer's
 * own ~/.config/dconf/user (docs/OPTIONS-MEASURED.md §IBC-5). Persistence across
 * a restart is therefore NOT asserted here and is a CI-only case.
 */
#include <gtest/gtest.h>
#include <gio/gio.h>
#include <ibus.h>

#include <hunmin.h>

#include <algorithm>
#include <cstring>
#include <string>
#include <vector>

extern "C" {
#include "hunmin_engine.h"
#include "hunmin_state.h"
#include "settings.h"
}

namespace {

constexpr const char *kSchemaId = "org.freedesktop.ibus.engine.hunmin";

class SettingsTest : public ::testing::Test {
  protected:
    void SetUp() override {
        /* NULL/0: the state resolves HUNMIN_DATA_PATH itself, the same rule the
         * engine follows, so the test does not carry its own path rule. */
        state_ = hunmin_state_new(nullptr, 0);
        ASSERT_NE(state_, nullptr);
        settings_ = hunmin_ibus_settings_new();
        ASSERT_NE(settings_, nullptr) << "the schema is not installed: "
                                        "GSETTINGS_SCHEMA_DIR must point at the build tree";
        gs_ = g_settings_new(kSchemaId);
        ASSERT_NE(gs_, nullptr);
        Reset();
    }

    void TearDown() override {
        g_clear_object(&gs_);
        hunmin_ibus_settings_free(settings_);
        hunmin_state_free(state_);
    }

    /* Every case starts from the schema's defaults, whatever an earlier case
     * stored: the memory backend is per process and the cases share it. */
    void Reset() {
        g_settings_reset(gs_, "hangul-layout");
        g_settings_reset(gs_, "latin-layout");
        g_settings_reset(gs_, "commit-unit");
        g_settings_reset(gs_, "autoswitch");
        g_settings_reset(gs_, "auto-switch-mod");
        g_settings_reset(gs_, "voice-mod");
        g_settings_reset(gs_, "switch-keys");
        g_settings_reset(gs_, "candidate-enabled");
        g_settings_reset(gs_, "hanja-keys");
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
        ASSERT_EQ(hunmin_ibus_settings_apply(settings_, state_), 0);
    }

    hunmin_state *state_ = nullptr;
    hunmin_ibus_settings *settings_ = nullptr;
    GSettings *gs_ = nullptr;
};

/* The default is the schema's, and it is the pair the engine used to hard-code:
 * one physical key, two spellings, because XKB decides which keysym it reports
 * (Alt_R 0xffea on us, Hangul 0xff31 on kr). */
TEST_F(SettingsTest, DefaultsAreTheDocumentedOnes) {
    gchar *hangul = g_settings_get_string(gs_, "hangul-layout");
    gchar *latin = g_settings_get_string(gs_, "latin-layout");
    gchar *unit = g_settings_get_string(gs_, "commit-unit");
    gchar *auto_mod = g_settings_get_string(gs_, "auto-switch-mod");
    gchar *voice_mod = g_settings_get_string(gs_, "voice-mod");
    /* The default is the schema's, and it is the layout the other two frontends
     * default to (fcitx5's config.h, the TSF DLL) — so a person moving between
     * them types the same keys. Pinned here so a change to it is a deliberate
     * edit to this line, not a side effect. */
    EXPECT_STREQ(hangul, "sin3-p2");
    EXPECT_STREQ(latin, "us-qwerty");
    EXPECT_STREQ(unit, "word");
    EXPECT_FALSE(g_settings_get_boolean(gs_, "autoswitch"));
    EXPECT_STREQ(auto_mod, "");
    EXPECT_STREQ(voice_mod, "");
    g_free(hangul);
    g_free(latin);
    g_free(unit);
    g_free(auto_mod);
    g_free(voice_mod);

    gchar **keys = g_settings_get_strv(gs_, "switch-keys");
    ASSERT_NE(keys, nullptr);
    ASSERT_EQ(g_strv_length(keys), 2u);
    EXPECT_STREQ(keys[0], "Hangul");
    EXPECT_STREQ(keys[1], "Alt_R");
    g_strfreev(keys);

    /* #498/FE26 defaults: configurable Hanja key (2026-10-31 ruling) and the
     * candidate display/guard rows; candidate-list-max 0 means absent ->
     * shared min(16,max(5,shown)) fallback. */
    gchar **hj = g_settings_get_strv(gs_, "hanja-keys");
    ASSERT_NE(hj, nullptr);
    ASSERT_EQ(g_strv_length(hj), 2u);
    EXPECT_STREQ(hj[0], "Hangul_Hanja");
    EXPECT_STREQ(hj[1], "Control_R");
    g_strfreev(hj);
    EXPECT_EQ(0, g_settings_get_int(gs_, "candidate-list-max"));
    EXPECT_FALSE(g_settings_get_boolean(gs_, "candidate-show-exact"));
    EXPECT_TRUE(g_settings_get_boolean(gs_, "candidate-guard-dist0"));
    EXPECT_FALSE(g_settings_get_boolean(gs_, "candidate-guard-suppress-valid"));
    EXPECT_TRUE(g_settings_get_boolean(gs_, "candidate-edit-radius"));
}

/* A stored value reaches the engine, not just the store: this is the case the
 * issue's "설정 왕복" line asks for. */
TEST_F(SettingsTest, StoredRowsReachTheEngine) {
    ASSERT_TRUE(g_settings_set_string(gs_, "hangul-layout", "dubeolsik"));
    ASSERT_TRUE(g_settings_set_string(gs_, "commit-unit", "syllable"));
    ASSERT_TRUE(g_settings_set_boolean(gs_, "autoswitch", TRUE));

    EXPECT_EQ(hunmin_ibus_settings_apply(settings_, state_), 0);
    EXPECT_STREQ(hunmin_state_hangul_layout_id(state_), "dubeolsik");
    EXPECT_EQ(hunmin_state_commit_policy(state_), HUNMIN_COMMIT_PER_SYLLABLE);
    int held = 0;
    EXPECT_TRUE(hunmin_state_get_autoswitch(state_, &held));
}

/* A layout id the engine cannot load degrades to the schema's default AND is
 * reported. The alternative — keeping the bad id — is the silent mispair TSF's
 * resolveLayoutSlot exists to prevent. */
TEST_F(SettingsTest, AnUnloadableLayoutDegradesAndIsReported) {
    ASSERT_TRUE(g_settings_set_string(gs_, "hangul-layout", "no-such-layout"));
    EXPECT_EQ(hunmin_ibus_settings_apply(settings_, state_), 1);
    /* The fallback is the SCHEMA's default, not a literal in settings.c: this
     * assertion moves when the default does. */
    EXPECT_STREQ(hunmin_state_hangul_layout_id(state_), "sin3-p2");
    EXPECT_STREQ(hunmin_ibus_settings_rejected(settings_), "no-such-layout/us-qwerty");
}

/* The fifth row is read with IBus's grammar, and the engine's translation is
 * what consumes it — so this asserts the stored list through the same function
 * tier D2 uses, not through a copy of the lookup. */
TEST_F(SettingsTest, TheStoredKeyListDrivesTheTranslation) {
    const gchar *keys[] = {"Control+Hangul", nullptr};
    ASSERT_TRUE(g_settings_set_strv(gs_, "switch-keys", keys));
    ASSERT_EQ(hunmin_ibus_settings_apply(settings_, state_), 0);

    IBusHotkeyProfile *profile = hunmin_ibus_settings_keys(settings_);
    ASSERT_NE(profile, nullptr);

    const hunmin_key_event chord =
        hunmin_ibus_translate_key(IBUS_KEY_Hangul, IBUS_CONTROL_MASK, 0, profile);
    EXPECT_EQ(chord.language_key, 1);

    /* A bare press is no longer a language key: the row replaced the default
     * pair rather than adding to it. */
    const hunmin_key_event bare = hunmin_ibus_translate_key(IBUS_KEY_Hangul, 0, 0, profile);
    EXPECT_EQ(bare.language_key, 0);

    /* With no store the engine composes but never switches — no compiled-in
     * second default to disagree with the schema. */
    const hunmin_key_event none = hunmin_ibus_translate_key(IBUS_KEY_Alt_R, 0, 0, nullptr);
    EXPECT_EQ(none.language_key, 0);
}

/* Caps Lock cannot break a binding (IBus's matcher ignores LOCK), and a stored
 * Shift+한/영 needs the shift bit, which arrives in IBus's state and not in the
 * shared event's `mods`. */
TEST_F(SettingsTest, CapsLockIsIgnoredAndShiftIsPartOfThePattern) {
    EXPECT_TRUE(hunmin_ibus_settings_is_language_key(settings_, IBUS_KEY_Hangul, 0));
    EXPECT_TRUE(hunmin_ibus_settings_is_language_key(settings_, IBUS_KEY_Hangul, IBUS_LOCK_MASK));
    EXPECT_FALSE(
        hunmin_ibus_settings_is_language_key(settings_, IBUS_KEY_Hangul, IBUS_SHIFT_MASK));

    const gchar *keys[] = {"Shift+Hangul", nullptr};
    ASSERT_TRUE(g_settings_set_strv(gs_, "switch-keys", keys));
    ASSERT_EQ(hunmin_ibus_settings_apply(settings_, state_), 0);
    EXPECT_TRUE(hunmin_ibus_settings_is_language_key(settings_, IBUS_KEY_Hangul, IBUS_SHIFT_MASK));
    EXPECT_FALSE(hunmin_ibus_settings_is_language_key(settings_, IBUS_KEY_Hangul, 0));
}

/* The two corners of IBus's grammar this frontend must not hand over blindly.
 *
 * Release: `Alt+Release+Alt_R` is IBus's own default trigger for the physical
 * Han/Eng key, so it is the string a person is most likely to copy in. It parses
 * (checked below through the public validator, which is the only place the two
 * verdicts differ) but this engine returns before classifying a release, so a
 * stored Release entry can never fire.
 *
 * Meta: refused at parse by IBus while logging IBUS-CRITICAL from an
 * unimplemented branch (ibushotkey.c, measured 2026-11-22), so it is refused
 * before IBus is asked. */
TEST_F(SettingsTest, ReleaseAndMetaAreRefusedWithAReason) {
    const char *release_reason = hunmin_ibus_key_entry_reason("Alt+Release+Alt_R");
    ASSERT_NE(release_reason, nullptr);
    EXPECT_NE(std::string(release_reason).find("Release"), std::string::npos);

    const char *meta_reason = hunmin_ibus_key_entry_reason("Meta+Hangul");
    ASSERT_NE(meta_reason, nullptr);
    EXPECT_NE(std::string(meta_reason).find("Meta"), std::string::npos);

    /* The grammar itself accepts an ordinary pattern, so the refusals above are
     * ours and not IBus's. */
    bool ok = false;
    EXPECT_EQ(hunmin_ibus_stored_key_ok("Alt+Shift+Hangul", &ok), nullptr);
    EXPECT_TRUE(ok);
}

/* Capture spells the entry, not the window (TSF15's rule one level down): the
 * window turns its key event into flags, this helper decides the string, and the
 * validator decides whether IBus agrees. One spelling, one order, so the same
 * chord captured twice is the same entry. */
TEST_F(SettingsTest, ACapturedKeyIsSpelledOnce) {
    char *bare = hunmin_ibus_key_entry_from_event(IBUS_KEY_Hangul, false, false, false, false,
                                                  false);
    ASSERT_NE(bare, nullptr);
    EXPECT_STREQ(bare, "Hangul");
    bool ok = false;
    EXPECT_EQ(hunmin_ibus_stored_key_ok(bare, &ok), nullptr);
    EXPECT_TRUE(ok);

    /* The physical key on XKB us arrives as the Alt_R keysym; a capture of it is
     * the bare keysym, not "Alt+Alt_R". */
    char *alt_r = hunmin_ibus_key_entry_from_event(IBUS_KEY_Alt_R, false, false, false, false,
                                                   false);
    ASSERT_NE(alt_r, nullptr);
    EXPECT_STREQ(alt_r, "Alt_R");

    /* Fixed modifier order, so two captures of one chord cannot both be stored. */
    char *chord = hunmin_ibus_key_entry_from_event('h', true, true, false, false, false);
    ASSERT_NE(chord, nullptr);
    EXPECT_STREQ(chord, "Control+Shift+h");

    char *space = hunmin_ibus_key_entry_from_event(IBUS_KEY_space, false, false, false, true,
                                                   false);
    ASSERT_NE(space, nullptr);
    EXPECT_STREQ(space, "Super+space");

    /* Nothing to bind. */
    EXPECT_EQ(hunmin_ibus_key_entry_from_event(0, false, false, false, false, false), nullptr);

    g_free(bare);
    g_free(alt_r);
    g_free(chord);
    g_free(space);
}

/* A mistyped entry costs that one binding and is reported; it does not take the
 * rest of the row with it (the B3 shape: a missing thing is a normal state). */
TEST_F(SettingsTest, ABadEntryIsDroppedAndTheGoodOnesSurvive) {
    const gchar *keys[] = {"Alt+Release+Alt_R", "ctrl+a", "Hangul", nullptr};
    ASSERT_TRUE(g_settings_set_strv(gs_, "switch-keys", keys));
    EXPECT_EQ(hunmin_ibus_settings_apply(settings_, state_), 2);
    EXPECT_EQ(hunmin_ibus_settings_rejected_count(settings_), 2);
    EXPECT_STREQ(hunmin_ibus_settings_rejected(settings_), "Alt+Release+Alt_R");
    EXPECT_TRUE(hunmin_ibus_settings_is_language_key(settings_, IBUS_KEY_Hangul, 0));
}

/* The fifth row has to take its keys OUT of the daemon's global trigger list:
 * a key in that list never reaches an engine, so a row that did not edit it would
 * name keys it cannot receive (§IBC-4). What we take is recorded and given back
 * when the key stops being ours — the alternative is a key a person cannot
 * recover without editing dconf by hand.
 *
 * Matching is by keysym, which is what makes this work at all: the daemon's entry
 * for the physical Han/Eng key on XKB `us` is `Alt+Release+Alt_R` while the row
 * stores `Alt_R`. */
class TriggerTest : public SettingsTest {
  protected:
    void SetUp() override {
        SettingsTest::SetUp();
        daemon_ = g_settings_new("org.freedesktop.ibus.general.hotkey");
        ASSERT_NE(daemon_, nullptr);
        const gchar *initial[] = {"Control+space", "Hangul", "Alt+Release+Alt_R",
                                  "Zenkaku_Hankaku", NULL};
        ASSERT_TRUE(g_settings_set_strv(daemon_, "trigger", initial));
        ASSERT_TRUE(g_settings_set_strv(gs_, "switch-keys",
                                        (const gchar *const *)kDefaultKeys));
        ASSERT_EQ(hunmin_ibus_settings_apply(settings_, state_), 0);
    }
    void TearDown() override {
        g_settings_reset(daemon_, "trigger");
        g_settings_reset(gs_, "managed-triggers");
        g_clear_object(&daemon_);
        SettingsTest::TearDown();
    }
    std::vector<std::string> Triggers() {
        gchar **v = g_settings_get_strv(daemon_, "trigger");
        std::vector<std::string> out;
        for (gchar **p = v; p && *p; ++p) out.emplace_back(*p);
        g_strfreev(v);
        return out;
    }
    std::vector<std::string> Managed() {
        gchar **v = g_settings_get_strv(gs_, "managed-triggers");
        std::vector<std::string> out;
        for (gchar **p = v; p && *p; ++p) out.emplace_back(*p);
        g_strfreev(v);
        return out;
    }
    static constexpr const gchar *kDefaultKeys[] = {"Hangul", "Alt_R", NULL};
    static constexpr const gchar *kEmpty[] = {NULL};
    GSettings *daemon_ = nullptr;
};

TEST_F(TriggerTest, OurKeysLeaveTheDaemonListAndOthersStay) {
    const auto triggers = Triggers();
    /* Hangul and the physical key's release entry are gone; the three unrelated
     * bindings are untouched, in their original order. */
    ASSERT_EQ(triggers.size(), 2u);
    EXPECT_EQ(triggers[0], "Control+space");
    EXPECT_EQ(triggers[1], "Zenkaku_Hankaku");
    const auto managed = Managed();
    ASSERT_EQ(managed.size(), 2u);
    EXPECT_EQ(managed[0], "Hangul");
    EXPECT_EQ(managed[1], "Alt+Release+Alt_R");
}

TEST_F(TriggerTest, ASecondApplyChangesNothing) {
    const auto before = Triggers();
    const auto managed_before = Managed();
    ASSERT_EQ(hunmin_ibus_settings_apply(settings_, state_), 0);
    EXPECT_EQ(Triggers(), before);
    EXPECT_EQ(Managed(), managed_before);
}

TEST_F(TriggerTest, AKeyThatIsNoLongerOursIsGivenBack) {
    const gchar *only_hangul[] = {"Hangul", NULL};
    ASSERT_TRUE(g_settings_set_strv(gs_, "switch-keys", only_hangul));
    ASSERT_EQ(hunmin_ibus_settings_apply(settings_, state_), 0);
    const auto triggers = Triggers();
    /* Alt+Release+Alt_R came back where it belongs; Hangul is still ours. */
    EXPECT_NE(std::find(triggers.begin(), triggers.end(), "Alt+Release+Alt_R"), triggers.end());
    EXPECT_EQ(std::find(triggers.begin(), triggers.end(), "Hangul"), triggers.end());
    EXPECT_EQ(Managed().size(), 1u);
    EXPECT_EQ(Managed()[0], "Hangul");
}

TEST_F(TriggerTest, ClearingTheRowGivesEverythingBack) {
    ASSERT_TRUE(g_settings_set_strv(gs_, "switch-keys", (const gchar *const *)kEmpty));
    ASSERT_EQ(hunmin_ibus_settings_apply(settings_, state_), 0);
    const auto triggers = Triggers();
    EXPECT_NE(std::find(triggers.begin(), triggers.end(), "Hangul"), triggers.end());
    EXPECT_NE(std::find(triggers.begin(), triggers.end(), "Alt+Release+Alt_R"), triggers.end());
    EXPECT_TRUE(Managed().empty());
}

/* Live apply: the store changes, GSettings tells this process, the engine
 * re-reads. No restart, which is what §FE17's ruling asked for. */
TEST_F(SettingsTest, AChangeReachesTheRunningEngine) {
    static int fired;
    fired = 0;
    hunmin_ibus_settings_watch(
        settings_, [](void *user) { ++*static_cast<int *>(user); }, &fired);

    /* The watcher fires synchronously with the write; the shipped engine's
     * callback is the one that re-applies, and the case below then asserts the
     * engine's answer after an explicit apply. */
    ASSERT_TRUE(g_settings_set_string(gs_, "hangul-layout", "dubeolsik"));
    EXPECT_EQ(fired, 1);
    EXPECT_EQ(hunmin_ibus_settings_apply(settings_, state_), 0);
    EXPECT_STREQ(hunmin_state_hangul_layout_id(state_), "dubeolsik");
}


/* #488: the two special-function modifier rows accept the same six spellings
 * as fcitx5 and reach the layer through the engine's binding table. Each row is
 * exercised through a real key press on the state, not only stored text. */
TEST_F(SettingsTest, SpecialModifierRowsAcceptEverySpellingAndReachTheLayer) {
    struct Case {
        const char *name;
        unsigned mods;
        int shift;
    } cases[] = {
        {"", HUNMIN_MOD_CTRL, 0},
        {"ctrl", HUNMIN_MOD_CTRL, 0},
        {"alt", HUNMIN_MOD_ALT, 0},
        {"shift", 0u, 1},
        {"ctrl+alt", HUNMIN_MOD_CTRL | HUNMIN_MOD_ALT, 0},
        {"super", HUNMIN_MOD_GUI, 0},
    };
    auto send_language = [&](unsigned mods, int shift) {
        hunmin_key_event ev{};
        ev.id = HUNMIN_KEY_TEXT;
        ev.language_key = 1;
        ev.mods = mods;
        ev.shift = shift ? 1u : 0u;
        return hunmin_state_key(state_, &ev);
    };
    for (const Case &c : cases) {
        ASSERT_TRUE(g_settings_set_string(gs_, "auto-switch-mod", c.name)) << c.name;
        /* Keep the other function off the chosen chord so the test measures the
         * row under test rather than the engine's two-function collision rule. */
        ASSERT_TRUE(g_settings_set_string(gs_, "voice-mod", strcmp(c.name, "super") == 0 ? "shift" : "super"));
        ASSERT_EQ(hunmin_ibus_settings_apply(settings_, state_), 0) << c.name;
        hunmin_state_set_language(state_, HUNMIN_LANGUAGE_HANGUL);
        EXPECT_EQ(send_language(c.mods, c.shift), 1) << c.name;
        int held = 0;
        ASSERT_TRUE(hunmin_state_get_autoswitch(state_, &held));
        EXPECT_EQ(held, 1) << "auto-switch-mod spelling did not arm the chord: " << c.name;
        EXPECT_EQ(send_language(c.mods, c.shift), 1) << c.name;
        ASSERT_TRUE(hunmin_state_get_autoswitch(state_, &held));
        EXPECT_EQ(held, 0) << c.name;
        EXPECT_EQ(hunmin_state_language(state_), HUNMIN_LANGUAGE_HANGUL) << c.name;
    }
    /* VOICE accepts the same spellings and stays refused; it never toggles. */
    for (const Case &c : cases) {
        ASSERT_TRUE(g_settings_set_string(gs_, "auto-switch-mod",
                                          (strcmp(c.name, "alt") == 0 || c.name[0] == '\0') ? "ctrl" : "alt"));
        ASSERT_TRUE(g_settings_set_string(gs_, "voice-mod", c.name));
        ASSERT_EQ(hunmin_ibus_settings_apply(settings_, state_), 0) << c.name;
        hunmin_state_set_language(state_, HUNMIN_LANGUAGE_HANGUL);
        const unsigned vmods = c.name[0] == '\0' ? HUNMIN_MOD_ALT : c.mods;
        EXPECT_EQ(send_language(vmods, c.shift), 0) << c.name;
        EXPECT_EQ(hunmin_state_language(state_), HUNMIN_LANGUAGE_HANGUL) << c.name;
        int held = 0;
        ASSERT_TRUE(hunmin_state_get_autoswitch(state_, &held));
        EXPECT_EQ(held, 0) << c.name;
    }
}

/* #488: a modifier + a bare switch-keys base is the engine's special chord; a
 * configured chord alias is not a base and does not make the bare key one. */
TEST_F(SettingsTest, BareLanguageBaseKeyIsDistinctFromStoredChordAliases) {
    EXPECT_TRUE(hunmin_ibus_settings_is_language_base_key(settings_, IBUS_KEY_Hangul));
    EXPECT_TRUE(hunmin_ibus_settings_is_language_base_key(settings_, IBUS_KEY_Alt_R));
    EXPECT_FALSE(hunmin_ibus_settings_is_language_base_key(settings_, 'a'));

    const gchar *keys[] = {"Shift+space", nullptr};
    ASSERT_TRUE(g_settings_set_strv(gs_, "switch-keys", keys));
    ASSERT_EQ(hunmin_ibus_settings_apply(settings_, state_), 0);
    EXPECT_FALSE(hunmin_ibus_settings_is_language_base_key(settings_, IBUS_KEY_space))
        << "a configured chord is an alias, not the physical base key";
    EXPECT_TRUE(hunmin_ibus_settings_is_language_key(settings_, IBUS_KEY_space, IBUS_SHIFT_MASK));
}

/* FE24/FE25 config rows: schema defaults, storage round trip, and the stored
 * opt-in/nonce observed by the engine process. */
TEST_F(SettingsTest, CandidateAndSuggestionRowsRoundTrip) {
    EXPECT_TRUE(g_settings_get_boolean(gs_, "candidate-enabled"));
    EXPECT_EQ(2, g_settings_get_int(gs_, "candidate-max"));
    EXPECT_EQ(0, g_settings_get_int(gs_, "candidate-min-margin-milli"));
    gchar *selkeys = g_settings_get_string(gs_, "candidate-select-keys");
    ASSERT_NE(selkeys, nullptr);
    EXPECT_STREQ(selkeys, "F1,F2,,,,,,") << "default selection key list";
    g_free(selkeys);
    EXPECT_FALSE(g_settings_get_boolean(gs_, "suggestion-record"));
    EXPECT_EQ(0u, g_settings_get_uint(gs_, "suggestion-reset-nonce"));
    ASSERT_TRUE(g_settings_set_boolean(gs_, "candidate-enabled", FALSE));
    ASSERT_TRUE(g_settings_set_int(gs_, "candidate-max", 3));
    ASSERT_TRUE(g_settings_set_int(gs_, "candidate-min-margin-milli", 500));
    ASSERT_TRUE(g_settings_set_string(gs_, "candidate-select-keys",
                                     "U+0031,U+0020,,,,,,"));
    ASSERT_TRUE(g_settings_set_boolean(gs_, "suggestion-record", TRUE));
    ASSERT_TRUE(g_settings_set_uint(gs_, "suggestion-reset-nonce", 7));
    ASSERT_EQ(0, hunmin_ibus_settings_apply(settings_, state_));
    EXPECT_STREQ(hunmin_state_candidate_select_keys(state_), "U+0031,U+0020,,,,,,");
    EXPECT_TRUE(hunmin_ibus_settings_suggestion_record(settings_));
    EXPECT_EQ(7u, hunmin_ibus_settings_suggestion_reset_nonce(settings_));

    /* Invalid stored list is rejected/reported and falls back to default. */
    ASSERT_TRUE(g_settings_set_string(gs_, "candidate-select-keys",
                                     "F1,F1,,,,,,"));
    EXPECT_EQ(1, hunmin_ibus_settings_apply(settings_, state_));
    EXPECT_STREQ(hunmin_ibus_settings_rejected(settings_), "F1,F1,,,,,,");
    EXPECT_STREQ(hunmin_state_candidate_select_keys(state_), "F1,F2,,,,,,");
}

/* #498/FE26: every new candidate display/guard row reaches the shared
 * candidate frontend's real engine layer options; absent list cap follows the
 * shared fallback; hanja-keys is configurable and validated. */
TEST_F(SettingsTest, CandidateDisplayRowsAndHanjaKeysReachTheLayer) {
    ASSERT_TRUE(g_settings_set_boolean(gs_, "candidate-show-exact", TRUE));
    ASSERT_TRUE(g_settings_set_int(gs_, "candidate-list-max", 12));
    ASSERT_TRUE(g_settings_set_int(gs_, "candidate-max", 4));
    ASSERT_TRUE(g_settings_set_int(gs_, "candidate-min-margin-milli", 250));
    ASSERT_TRUE(g_settings_set_boolean(gs_, "candidate-guard-dist0", FALSE));
    ASSERT_TRUE(g_settings_set_boolean(gs_, "candidate-guard-suppress-valid", TRUE));
    ASSERT_TRUE(g_settings_set_boolean(gs_, "candidate-edit-radius", FALSE));
    ASSERT_EQ(hunmin_ibus_settings_apply(settings_, state_), 0);
    /* Build the layer through a key and read its engine options back. */
    hunmin_key_event ev{};
    ev.base = 'k';
    ev.id = HUNMIN_KEY_TEXT;
    hunmin_state_set_layouts(state_, "dubeolsik", "us-qwerty");
    (void)hunmin_state_key(state_, &ev);
    int v = -1;
    ASSERT_TRUE(hunmin_state_get_candidate_option(state_, "candidate_shown_max", &v));
    EXPECT_EQ(v, 4);
    ASSERT_TRUE(hunmin_state_get_candidate_option(state_, "candidate_max", &v));
    EXPECT_EQ(v, 12);
    ASSERT_TRUE(hunmin_state_get_candidate_option(state_, "candidate_show_exact", &v));
    EXPECT_EQ(v, 1);
    ASSERT_TRUE(hunmin_state_get_candidate_option(state_, "candidate_min_margin_milli", &v));
    EXPECT_EQ(v, 250);
    ASSERT_TRUE(hunmin_state_get_candidate_option(state_, "candidate_guard_dist0", &v));
    EXPECT_EQ(v, 0);
    ASSERT_TRUE(hunmin_state_get_candidate_option(state_, "candidate_guard_suppress_valid", &v));
    EXPECT_EQ(v, 1);
    ASSERT_TRUE(hunmin_state_get_candidate_option(state_, "candidate_edit_radius", &v));
    EXPECT_EQ(v, 0);

    /* Absent candidate-list-max (0) uses min(16,max(5,shown_max)): 4 -> 5, 8 -> 8. */
    ASSERT_TRUE(g_settings_set_int(gs_, "candidate-list-max", 0));
    ASSERT_TRUE(g_settings_set_int(gs_, "candidate-max", 8));
    ASSERT_EQ(hunmin_ibus_settings_apply(settings_, state_), 0);
    ASSERT_TRUE(hunmin_state_prepare_candidates(state_));
    ASSERT_TRUE(hunmin_state_get_candidate_option(state_, "candidate_max", &v));
    EXPECT_EQ(v, 8);

    /* Hanja key default is Hangul_Hanja + Control_R; a stored binding replaces it. */
    EXPECT_TRUE(hunmin_ibus_settings_is_hanja_key(settings_, IBUS_KEY_Hangul_Hanja, 0));
    EXPECT_TRUE(hunmin_ibus_settings_is_hanja_key(settings_, IBUS_KEY_Control_R, 0));
    const gchar *only_f9[] = {"F9", nullptr};
    ASSERT_TRUE(g_settings_set_strv(gs_, "hanja-keys", only_f9));
    ASSERT_EQ(hunmin_ibus_settings_apply(settings_, state_), 0);
    EXPECT_FALSE(hunmin_ibus_settings_is_hanja_key(settings_, IBUS_KEY_Hangul_Hanja, 0));
    EXPECT_TRUE(hunmin_ibus_settings_is_hanja_key(settings_, IBUS_KEY_F9, 0));
    /* Invalid stored entry is rejected with reason and the good one survives. */
    const gchar *bad_mix[] = {"Alt+Release+Alt_R", "Hangul_Hanja", nullptr};
    ASSERT_TRUE(g_settings_set_strv(gs_, "hanja-keys", bad_mix));
    EXPECT_EQ(hunmin_ibus_settings_apply(settings_, state_), 1);
    EXPECT_STREQ(hunmin_ibus_settings_rejected(settings_), "Alt+Release+Alt_R");
    EXPECT_TRUE(hunmin_ibus_settings_is_hanja_key(settings_, IBUS_KEY_Hangul_Hanja, 0));
}

/* #498/FE26 MUST-FIX 5/8: off -> on candidate-enabled, conflict refusal via
 * shared evaluator and preservation of stored preferences. */
TEST_F(SettingsTest, CandidateEnabledOffOnAndSelectionConflict) {
    ASSERT_TRUE(g_settings_set_boolean(gs_, "candidate-enabled", FALSE));
    ASSERT_TRUE(g_settings_set_int(gs_, "candidate-max", 4));
    ASSERT_EQ(hunmin_ibus_settings_apply(settings_, state_), 0);
    ASSERT_TRUE(g_settings_set_boolean(gs_, "candidate-enabled", TRUE));
    ASSERT_EQ(hunmin_ibus_settings_apply(settings_, state_), 0);
    EXPECT_TRUE(g_settings_get_boolean(gs_, "candidate-enabled"));
    EXPECT_EQ(4, g_settings_get_int(gs_, "candidate-max"));

    /* Selection key collides with configured Hanja key F1 -> rejected with
     * owner and falls back to default; conflict message names the owner. */
    const gchar *hj[] = {"F1", nullptr};
    ASSERT_TRUE(g_settings_set_strv(gs_, "hanja-keys", hj));
    ASSERT_TRUE(g_settings_set_string(gs_, "candidate-select-keys",
                                      "F1,F2,,,,,,"));
    EXPECT_EQ(hunmin_ibus_settings_apply(settings_, state_), 1);
    EXPECT_NE(std::string(hunmin_ibus_settings_rejected(settings_)).find("hanja_key"),
              std::string::npos)
        << "conflict report must name the winning owner: "
        << hunmin_ibus_settings_rejected(settings_);
    EXPECT_STREQ(hunmin_state_candidate_select_keys(state_), "F1,F2,,,,,,");
}

/* #498/FE26 MUST-FIX 1: special modifiers and candidate rows go through the
 * shared evaluator; unavailable/invalid bypass writes do not become active
 * engine values and stored preferences are preserved. */
TEST_F(SettingsTest, SpecialAndCandidateRowsUseSharedEvaluatorOnBypass) {
    /* invalid modifier spelling is rejected and stored value preserved */
    ASSERT_TRUE(g_settings_set_string(gs_, "auto-switch-mod", "bogus"));
    EXPECT_GE(hunmin_ibus_settings_apply(settings_, state_), 1);
    EXPECT_STREQ(hunmin_ibus_settings_rejected(settings_), "bogus");
    char *am = g_settings_get_string(gs_, "auto-switch-mod");
    EXPECT_STREQ(am, "bogus");
    g_free(am);

    /* AUTOSWITCH modifier under syllable commit is unavailable: stored value
     * preserved but not applied as an active chord */
    ASSERT_TRUE(g_settings_set_string(gs_, "auto-switch-mod", "alt"));
    ASSERT_TRUE(g_settings_set_string(gs_, "voice-mod", "shift"));
    ASSERT_TRUE(g_settings_set_string(gs_, "commit-unit", "syllable"));
    EXPECT_EQ(hunmin_ibus_settings_apply(settings_, state_), 0);
    char *am2 = g_settings_get_string(gs_, "auto-switch-mod");
    char *vm2 = g_settings_get_string(gs_, "voice-mod");
    EXPECT_STREQ(am2, "alt");
    EXPECT_STREQ(vm2, "shift");
    g_free(am2);
    g_free(vm2);
    EXPECT_EQ(hunmin_state_commit_policy(state_), HUNMIN_COMMIT_PER_SYLLABLE);

    /* candidate guard rows are evaluated; the schema refuses out-of-range
     * margin (-5, min=0) before the store sees it, while in-range rows pass
     * through the evaluator */
    ASSERT_TRUE(g_settings_set_string(gs_, "commit-unit", "word"));
    EXPECT_FALSE(g_settings_set_int(gs_, "candidate-min-margin-milli", -5))
        << "GSettings schema range 0..1000000000 refuses -5";
    EXPECT_EQ(0, g_settings_get_int(gs_, "candidate-min-margin-milli"));
    ASSERT_TRUE(g_settings_set_int(gs_, "candidate-min-margin-milli", 500));
    ASSERT_TRUE(g_settings_set_boolean(gs_, "candidate-show-exact", TRUE));
    ASSERT_TRUE(g_settings_set_boolean(gs_, "candidate-guard-dist0", FALSE));
    ASSERT_TRUE(g_settings_set_boolean(gs_, "candidate-guard-suppress-valid", TRUE));
    ASSERT_TRUE(g_settings_set_boolean(gs_, "candidate-edit-radius", FALSE));
    EXPECT_EQ(hunmin_ibus_settings_apply(settings_, state_), 0);
    EXPECT_EQ(500, g_settings_get_int(gs_, "candidate-min-margin-milli"));
    EXPECT_TRUE(g_settings_get_boolean(gs_, "candidate-show-exact"));
    EXPECT_FALSE(g_settings_get_boolean(gs_, "candidate-guard-dist0"));
    EXPECT_TRUE(g_settings_get_boolean(gs_, "candidate-guard-suppress-valid"));
    EXPECT_FALSE(g_settings_get_boolean(gs_, "candidate-edit-radius"));
}

} // namespace