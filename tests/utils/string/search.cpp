// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "gtest/gtest.h"
#include "utils/string.h"

using namespace process_analyzer;

namespace {

// --- containsIgnoreCase ---
TEST(StringSearchTest, ContainsIgnoreCasePositive) {
    EXPECT_TRUE(utils::containsIgnoreCase("Hello World", "lo wo"));
    EXPECT_TRUE(utils::containsIgnoreCase("Hello World", "LO WO"));
    EXPECT_TRUE(utils::containsIgnoreCase("Hello World", "Lo wO"));
}

TEST(StringSearchTest, ContainsIgnoreCaseNegative) {
    EXPECT_FALSE(utils::containsIgnoreCase("Hello World", "foo"));
}

TEST(StringSearchTest, ContainsIgnoreCaseEmptySubstring) {
    EXPECT_TRUE(utils::containsIgnoreCase("Hello World", ""));
}

TEST(StringSearchTest, ContainsIgnoreCaseEmptyString) {
    EXPECT_FALSE(utils::containsIgnoreCase("", "foo"));
}

TEST(StringSearchTest, CaseInsensitiveNonASCII) {
    // These functions are ASCII-only. They should match non-ASCII bytes exactly.
    // They should not lowercase non-ASCII chars.
    EXPECT_TRUE(utils::containsIgnoreCase("Grüße", "üß"));
    EXPECT_FALSE(utils::containsIgnoreCase("Grüße", "Üß"));
    EXPECT_FALSE(utils::containsIgnoreCase("job[1]", "job{1}"));
}

} // namespace
