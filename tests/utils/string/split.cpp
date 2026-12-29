// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "gtest/gtest.h"
#include "utils/string.h"
#include <vector>

using namespace process_analyzer;

namespace {

// --- split(char) ---
TEST(StringSplitTest, SplitCharBasic) {
    std::vector<std::string> expected = {"one", "two", "three"};
    EXPECT_EQ(utils::split("one,two,three", ','), expected);
}

TEST(StringSplitTest, SplitCharMultipleDelimiters) {
    std::vector<std::string> expected = {"one", "two", "three"};
    EXPECT_EQ(utils::split("one,,two,,,three", ',', true), expected);
    EXPECT_EQ(utils::split(",one,,two,", ','), (std::vector<std::string>{"", "one", "", "two", ""}));
}

TEST(StringSplitTest, SplitCharLeadingDelimiter) {
    std::vector<std::string> expected = {"", "one", "two"};
    EXPECT_EQ(utils::split(",one,two", ',', false), expected);
}

TEST(StringSplitTest, SplitCharTrailingDelimiter) {
    std::vector<std::string> expected = {"one", "two", ""};
    EXPECT_EQ(utils::split("one,two,", ',', false), expected);
}

TEST(StringSplitTest, SplitCharOnlyDelimitersSkipEmptyTrue) {
    std::vector<std::string> expected = {};
    EXPECT_EQ(utils::split(",,,", ',', true), expected);
}

TEST(StringSplitTest, SplitCharOnlyDelimitersSkipEmptyFalse) {
    std::vector<std::string> expected = {"", "", "", ""};
    EXPECT_EQ(utils::split(",,,", ',', false), expected);
}

TEST(StringSplitTest, SplitCharEmptyStringSkipEmptyFalse) {
    std::vector<std::string> expected = {""};
    EXPECT_EQ(utils::split("", ',', false), expected);
}

TEST(StringSplitTest, SplitCharEmptyStringSkipEmptyTrue) {
    std::vector<std::string> expected = {};
    EXPECT_EQ(utils::split("", ',', true), expected);
}

TEST(StringSplitTest, EnvironmentRecords) {
    const std::string data("A=1\0B=2\0", 8);
    EXPECT_EQ(utils::split(data, '\0', true), (std::vector<std::string>{"A=1", "B=2"}));
}

} // namespace
