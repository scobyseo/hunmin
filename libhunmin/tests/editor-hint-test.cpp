/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * The one pure decision, pinned in the CORE test lane (tier A). Every
 * frontend's translation is pinned in its own lane; this executable asserts
 * the shared rule they all call, so fcitx5 / IBus / TSF / Android cannot
 * quietly drift on the answer.
 */
#include <gtest/gtest.h>

#include <hunmin/editor_hint.h>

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
    EXPECT_FALSE(hunmin_editor_hint_should_bypass_engine(HUNMIN_EDITOR_HINT_SEARCH));
}

TEST(EditorHintPolicy, TsfsPrivateScopeIsReportedButDoesNotBypass) {
    // #344's measured TSF behavior, preserved through the consolidation.
    // Merging PRIVATE into SENSITIVE would flip this cell and needs a ruling.
    EXPECT_FALSE(hunmin_editor_hint_should_bypass_engine(HUNMIN_EDITOR_HINT_PRIVATE));
}
