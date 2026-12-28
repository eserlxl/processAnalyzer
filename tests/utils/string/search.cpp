// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "gtest/gtest.h"
#include "utils/string.h"

namespace {

// --- startsWithIgnoreCase ---
TEST(StringSearchTest, StartsWithIgnoreCasePositive) {
    EXPECT_TRUE(utils::startsWithIgnoreCase("Hello World", "hello"));
    EXPECT_TRUE(utils::startsWithIgnoreCase("hello World", "Hello"));
    EXPECT_TRUE(utils::startsWithIgnoreCase("HELLO World", "heLlO"));
}

TEST(StringSearchTest, StartsWithIgnoreCaseNegative) {
    EXPECT_FALSE(utils::startsWithIgnoreCase("Hello World", "world"));
}

TEST(StringSearchTest, StartsWithIgnoreCaseEmptyPrefix) {
    EXPECT_TRUE(utils::startsWithIgnoreCase("Hello World", ""));
}

TEST(StringSearchTest, StartsWithIgnoreCaseEmptyString) {
    EXPECT_FALSE(utils::startsWithIgnoreCase("", "hello"));
}

// --- endsWithIgnoreCase ---
TEST(StringSearchTest, EndsWithIgnoreCasePositive) {
    EXPECT_TRUE(utils::endsWithIgnoreCase("Hello World", "world"));
    EXPECT_TRUE(utils::endsWithIgnoreCase("Hello world", "World"));
    EXPECT_TRUE(utils::endsWithIgnoreCase("Hello WORLD", "wOrLd"));
}

TEST(StringSearchTest, EndsWithIgnoreCaseNegative) {
    EXPECT_FALSE(utils::endsWithIgnoreCase("Hello World", "hello"));
}

TEST(StringSearchTest, EndsWithIgnoreCaseEmptySuffix) {
    EXPECT_TRUE(utils::endsWithIgnoreCase("Hello World", ""));
}

TEST(StringSearchTest, EndsWithIgnoreCaseEmptyString) {
    EXPECT_FALSE(utils::endsWithIgnoreCase("", "world"));
}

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
    EXPECT_TRUE(utils::startsWithIgnoreCase("Grüße", "Gr"));
    EXPECT_TRUE(utils::startsWithIgnoreCase("Grüße", "gr")); // G -> g works
    
    EXPECT_TRUE(utils::endsWithIgnoreCase("Grüße", "ße"));
    // 'ß' (0xDF) does not equal 'S' or 's' in ASCII compare, nor does it have a simple ASCII upper/lower pair.
    // So "SS" or "ss" won't match "ß" in this implementation.
    EXPECT_FALSE(utils::endsWithIgnoreCase("Grüße", "SS")); 
    
    EXPECT_TRUE(utils::containsIgnoreCase("Grüße", "üß"));
}

} // namespace
