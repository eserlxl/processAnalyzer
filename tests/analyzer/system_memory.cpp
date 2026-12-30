// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "gtest/gtest.h"
#include "analyzer/core.h"
#include "analyzer/system_model.h"
#include "utils/testing_framework.h" // For MockProc

using namespace process_analyzer;

class GetSystemMemoryInfoTest : public ::testing::Test {
protected:
    static constexpr unsigned long kMemTotal = 16384;
    static constexpr unsigned long kMemFree = 8192;
    static constexpr unsigned long kMemAvailable = 10000;
    static constexpr unsigned long kBuffers = 256;
    static constexpr unsigned long kCached = 4096;
    static constexpr unsigned long kSwapTotal = 2048;
    static constexpr unsigned long kSwapFree = 2000;

    MockProc mockProc{"mock_proc_meminfo_test"};
    ProcessAnalyzer analyzer{mockProc.getPath()};
};

TEST_F(GetSystemMemoryInfoTest, ParsesMeminfoFields) {
    MockProc::MeminfoData data;
    data.memTotalKb = kMemTotal;
    data.memFreeKb = kMemFree;
    data.memAvailableKb = kMemAvailable;
    data.buffersKb = kBuffers;
    data.cachedKb = kCached;
    data.swapTotalKb = kSwapTotal;
    data.swapFreeKb = kSwapFree;
    // Real files also have a label that contains another one, and lines without a unit.
    mockProc.createFileAt("meminfo", data.toString() + "SwapCached: 1 kB\nHugePages_Total: 0\n");

    auto result = analyzer.getSystemMemoryInfo();
    ASSERT_TRUE(result.has_value());
    const SystemMemoryInfo& info = result.value();
    EXPECT_EQ(info.totalKB, kMemTotal);
    EXPECT_EQ(info.freeKB, kMemFree);
    EXPECT_EQ(info.availableKB, kMemAvailable);
    EXPECT_EQ(info.buffersKB, kBuffers);
    EXPECT_EQ(info.cachedKB, kCached);
    EXPECT_EQ(info.swapTotalKB, kSwapTotal);
    EXPECT_EQ(info.swapFreeKB, kSwapFree);
}

TEST_F(GetSystemMemoryInfoTest, MissingMeminfoReturnsError) {
    auto result = analyzer.getSystemMemoryInfo();
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error(), utils::UtilsError::fileNotFound);
}

TEST_F(GetSystemMemoryInfoTest, RequiresPositiveMemTotal) {
    for (const auto* contents : {"MemFree: 12 kB\n", "MemTotal: 0 kB\n"}) {
        SCOPED_TRACE(contents);
        mockProc.createFileAt("meminfo", contents);
        const auto result = analyzer.getSystemMemoryInfo();
        ASSERT_FALSE(result);
        EXPECT_EQ(result.error(), utils::UtilsError::analyzerParsingError);
    }
}

TEST_F(GetSystemMemoryInfoTest, ParsesMeminfoWithoutSwapFields) {
    // Meminfo with no swap lines — swapTotalKB and swapFreeKB must default to 0.
    mockProc.createFileAt("meminfo",
        "MemTotal:      16384 kB\n"
        "MemFree:        8192 kB\n"
        "MemAvailable:  10000 kB\n"
        "Buffers:         256 kB\n"
        "Cached:         4096 kB\n");

    auto result = analyzer.getSystemMemoryInfo();
    ASSERT_TRUE(result.has_value());
    const SystemMemoryInfo& info = result.value();
    EXPECT_EQ(info.totalKB, 16384UL);
    EXPECT_EQ(info.freeKB, 8192UL);
    EXPECT_EQ(info.swapTotalKB, 0UL);
    EXPECT_EQ(info.swapFreeKB, 0UL);
}
