// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "gtest/gtest.h"
#include "analyzer/core.h"
#include "utils/testing_framework.h"

#include <vector>

using namespace process_analyzer;

class GetSystemBootTimeTest : public ::testing::Test {
protected:
    static constexpr long long kBootTime = 1700000000LL;

    MockProc mockProc{"mock_proc_boot_time_test"};
    ProcessAnalyzer analyzer{mockProc.getPath()};
};

TEST_F(GetSystemBootTimeTest, ParsesBootTimeFromStatFile) {
    // The time needs more than 32 signed bits.
    mockProc.createFileAt("stat",
        "cpu  100 0 50 800 0 0 0 0 0 0\n"
        "ctxt 54321\n"
        "btime 2147483648\n"
        "processes 678\n");

    auto result = analyzer.getSystemBootTimeUnix();
    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(result.value(), 2147483648LL);
}

TEST_F(GetSystemBootTimeTest, ParsesBootTimeAfterManyCpus) {
    constexpr size_t cpuCount = 192;
    // These counters put btime beyond the first 8 KiB.
    std::vector<MockProc::SystemStatData> cpus(cpuCount + 1,
        {.user = 3'000'000, .nice = 44, .system = 700'000, .idle = 123'456'789,
         .iowait = 13, .irq = 54, .softirq = 210});
    cpus.front().btime = static_cast<unsigned long long>(kBootTime);
    mockProc.createSystemStat(cpus);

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
