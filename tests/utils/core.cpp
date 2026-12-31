// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "gtest/gtest.h"
#include "utils/core.h"

using namespace process_analyzer;

TEST(UtilsTest, CoreHeaderProvidesPathStringAndTimeFunctions) {
    EXPECT_FALSE(utils::hasEmbeddedNul("logs/run.txt"));
    EXPECT_EQ(utils::split("a,b", ',').size(), 2U);
    EXPECT_EQ(utils::formatElapsedTime(1).value_or("an error"), "1s");
}
