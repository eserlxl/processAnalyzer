// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "gtest/gtest.h"
#include "analyzer/core.h"
#include "utils/testing_framework.h"

using namespace process_analyzer;

class GetSystemBootTimeTest : public ::testing::Test {
protected:
    static constexpr long long kBootTime = 1700000000LL;

    MockProc mockProc{"mock_proc_boot_time_test"};
    ProcessAnalyzer analyzer{mockProc.getPath()};
};

TEST_F(GetSystemBootTimeTest, ParsesBootTimeFromStatFile) {
    mockProc.createFileAt("stat",
        "cpu  100 0 50 800 0 0 0 0 0 0\n"
        "ctxt 54321\n"
        "btime 1700000000\n"
        "processes 678\n");

    auto result = analyzer.getSystemBootTimeUnix();
    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(result.value(), kBootTime);
}

TEST_F(GetSystemBootTimeTest, ParsesBootTimeFromSingleRecordMockSystemStat) {
    MockProc::SystemStatData data;
    data.btime = static_cast<unsigned long long>(kBootTime);
    mockProc.createSystemStat(data);

    auto result = analyzer.getSystemBootTimeUnix();
    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(result.value(), kBootTime);
}

TEST_F(GetSystemBootTimeTest, MissingStatFileReturnsError) {
    auto result = analyzer.getSystemBootTimeUnix();
    EXPECT_FALSE(result.has_value());
}

TEST_F(GetSystemBootTimeTest, StatFileWithNoBtimeReturnsError) {
    mockProc.createFileAt("stat",
        "cpu  100 0 50 800 0 0 0 0 0 0\n"
        "intr 1000000 500 200 300\n"
        "ctxt 54321\n"
        "processes 678\n");

    auto result = analyzer.getSystemBootTimeUnix();
    EXPECT_FALSE(result.has_value());
}
