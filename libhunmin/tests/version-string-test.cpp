/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * Issue #374, docs/SPEC-RELEASE.md REL15: the version has one home, the root
 * CMakeLists project(VERSION) line. hunmin_version_string() returned the
 * literal "0.1.0" while every release home said 0.3.0, and no test noticed.
 * The expectation is passed in from that same line, so this test can only pass
 * when the generated header and the project version agree.
 */
#include <gtest/gtest.h>

#include "hunmin.h"

#ifndef HUNMIN_EXPECT_VERSION
#error "HUNMIN_EXPECT_VERSION must be the root CMakeLists project(VERSION)"
#endif

TEST(VersionString, IsTheProjectVersion) {
    EXPECT_STREQ(HUNMIN_EXPECT_VERSION, hunmin_version_string());
}
