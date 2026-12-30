// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "gtest/gtest.h"
#include "analyzer/core.h"
#include "analyzer/process_model.h"
#include "utils/testing_framework.h"

#include <filesystem>
#include <memory>
#include <string>

using namespace process_analyzer;

class GetProcessResourceLimitsTest : public ::testing::Test {
protected:
    std::unique_ptr<MockProc> mockProc{std::make_unique<MockProc>("mock_proc_limits_test")};
    ProcessAnalyzer analyzer{mockProc->getPath()};

    static constexpr int kPid = 8100;
    static constexpr int kAbsentPid = 9999;

    void SetUp() override {
        mockProc->buildProcess(kPid).withName("limitsproc").withParent(1).create();
    }
};

TEST_F(GetProcessResourceLimitsTest, ParsesLimitsFile) {
    // Use fixed-column format matching the Linux kernel: %-25s %-20s %-20s %-10s
    std::string limitsContent =
        "Limit                     Soft Limit           Hard Limit           Units     \n"
        "Max cpu time              unlimited            unlimited            seconds   \n"
        "Max file size             1048576              unlimited            bytes     \n"
        "Max address space         18446744073709551614 18446744073709551615 bytes     \n";
    mockProc->createFileAt(std::to_string(kPid) + "/limits", limitsContent);

    auto result = analyzer.getProcessResourceLimits(kPid);
    ASSERT_TRUE(result.has_value());
    const ResourceLimitInfo& info = result.value();
    ASSERT_EQ(info.limits.size(), 3U);

    EXPECT_EQ(info.limits[0].resource, "Max cpu time");
    EXPECT_EQ(info.limits[0].softLimit, "unlimited");
    EXPECT_EQ(info.limits[0].hardLimit, "unlimited");
    EXPECT_EQ(info.limits[0].units, "seconds");

    EXPECT_EQ(info.limits[1].resource, "Max file size");
    EXPECT_EQ(info.limits[1].softLimit, "1048576");
    EXPECT_EQ(info.limits[1].hardLimit, "unlimited");
    EXPECT_EQ(info.limits[1].units, "bytes");

    EXPECT_EQ(info.limits[2].resource, "Max address space");
    EXPECT_EQ(info.limits[2].softLimit, "18446744073709551614");
    EXPECT_EQ(info.limits[2].hardLimit, "18446744073709551615");
    EXPECT_EQ(info.limits[2].units, "bytes");
}

TEST_F(GetProcessResourceLimitsTest, AbsentPidReturnsError) {
    auto result = analyzer.getProcessResourceLimits(kAbsentPid);
    EXPECT_FALSE(result.has_value());
}

TEST_F(GetProcessResourceLimitsTest, MissingLimitsFileReturnsError) {
    // Process dir exists but no limits file
    auto result = analyzer.getProcessResourceLimits(kPid);
    EXPECT_FALSE(result.has_value());
}

TEST_F(GetProcessResourceLimitsTest, AllowsEmptyUnitsColumn) {
    const std::string limitsContent =
        "Limit                     Soft Limit           Hard Limit           Units     \n"
        "Max realtime priority     0                    0                    \n";
    mockProc->createFileAt(std::to_string(kPid) + "/limits", limitsContent);

    auto result = analyzer.getProcessResourceLimits(kPid);
    ASSERT_TRUE(result.has_value());
    ASSERT_EQ(result->limits.size(), 1U);
    EXPECT_EQ(result->limits[0].resource, "Max realtime priority");
    EXPECT_EQ(result->limits[0].softLimit, "0");
    EXPECT_EQ(result->limits[0].hardLimit, "0");
    EXPECT_TRUE(result->limits[0].units.empty());
}
