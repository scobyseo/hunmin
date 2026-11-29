/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * The shared decision itself, pinned without a frontend. The lane tests below
 * pin each platform's translation and purge; this one pins the one pure rule
 * both translations call, so #343 and #344 cannot drift apart quietly.
 */
#include <gtest/gtest.h>

#include "editor_hint.h"

TEST(EditorHintPolicy, SecureAndRawEditorsBypass) {
    EXPECT_TRUE(hunmin_editor_hint_should_bypass_engine(HUNMIN_EDITOR_HINT_PASSWORD));
    EXPECT_TRUE(hunmin_editor_hint_should_bypass_engine(HUNMIN_EDITOR_HINT_SENSITIVE));
    EXPECT_TRUE(hunmin_editor_hint_should_bypass_engine(HUNMIN_EDITOR_HINT_DISABLED));
}

TEST(EditorHintPolicy, OrdinaryHintsKeepTheCompositionPath) {
    EXPECT_FALSE(hunmin_editor_hint_should_bypass_engine(HUNMIN_EDITOR_HINT_NONE));
    EXPECT_FALSE(hunmin_editor_hint_should_bypass_engine(HUNMIN_EDITOR_HINT_NUMERIC));
    EXPECT_FALSE(hunmin_editor_hint_should_bypass_engine(HUNMIN_EDITOR_HINT_PHONE));
    EXPECT_FALSE(hunmin_editor_hint_should_bypass_engine(HUNMIN_EDITOR_HINT_EMAIL));
    EXPECT_FALSE(hunmin_editor_hint_should_bypass_engine(HUNMIN_EDITOR_HINT_URL));
    EXPECT_FALSE(hunmin_editor_hint_should_bypass_engine(HUNMIN_EDITOR_HINT_NAME));
    EXPECT_FALSE(hunmin_editor_hint_should_bypass_engine(HUNMIN_EDITOR_HINT_DATE));
    EXPECT_FALSE(hunmin_editor_hint_should_bypass_engine(HUNMIN_EDITOR_HINT_TIME));
    EXPECT_FALSE(hunmin_editor_hint_should_bypass_engine(HUNMIN_EDITOR_HINT_MULTILINE));
    EXPECT_FALSE(hunmin_editor_hint_should_bypass_engine(HUNMIN_EDITOR_HINT_TERMINAL));
}
