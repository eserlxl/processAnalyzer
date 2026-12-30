// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "gtest/gtest.h"
#include "analyzer/core.h"
#include "analyzer/system_model.h"
#include "utils/testing_framework.h"

#include <chrono>
#include <locale>

using namespace process_analyzer;

class GetSystemLoadAverageTest : public ::testing::Test {
protected:
    MockProc mockProc{"mock_proc_loadavg_test"};
    ProcessAnalyzer analyzer{mockProc.getPath()};
};

TEST_F(GetSystemLoadAverageTest, ParsesLoadAverageFields) {
    mockProc.createFileAt("loadavg", "0.52 1.23 0.87 1/450 12345\n");

    auto result = analyzer.getSystemLoadAverage();
    ASSERT_TRUE(result.has_value());
    const SystemLoadAverage& avg = result.value();
    EXPECT_DOUBLE_EQ(avg.oneMin, 0.52);
    EXPECT_DOUBLE_EQ(avg.fiveMin, 1.23);
    EXPECT_DOUBLE_EQ(avg.fifteenMin, 0.87);
}

TEST_F(GetSystemLoadAverageTest, MissingLoadavgReturnsError) {
    auto result = analyzer.getSystemLoadAverage();
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error(), utils::UtilsError::fileNotFound);
}

TEST_F(GetSystemLoadAverageTest, MalformedLoadavgReturnsError) {
    mockProc.createFileAt("loadavg", "not a number\n");
    auto result = analyzer.getSystemLoadAverage();
    EXPECT_FALSE(result.has_value());
}

// A program that uses the library may set any global locale.
class LocaleIndependenceTest : public GetSystemLoadAverageTest {
protected:
    struct DecimalComma : std::numpunct<char> {
        [[nodiscard]] char do_decimal_point() const override { return ','; }
    };

    std::locale previous = std::locale::global(std::locale(std::locale::classic(), new DecimalComma));

    void TearDown() override {
        std::locale::global(previous);
    }
};

TEST_F(LocaleIndependenceTest, ParsesLoadAverageAndUptimeUnderCommaLocale) {
    mockProc.createFileAt("loadavg", "0.52 1.23 0.87 1/450 12345\n");
    mockProc.createFileAt("uptime", "7200.75 100.25\n");
    mockProc.createVersion("Linux version 6.1.0");
    mockProc.createFileAt("etc/os-release", "NAME=\"Mock OS\"\n");

    auto loadResult = analyzer.getSystemLoadAverage();
    ASSERT_TRUE(loadResult.has_value());
    EXPECT_DOUBLE_EQ(loadResult->oneMin, 0.52);
    EXPECT_DOUBLE_EQ(loadResult->fiveMin, 1.23);
    EXPECT_DOUBLE_EQ(loadResult->fifteenMin, 0.87);

    auto infoResult = analyzer.getSystemInfo();
    ASSERT_TRUE(infoResult.has_value());
    constexpr long long expectedUptimeSecs = 7200;
    EXPECT_EQ(infoResult->uptime, std::chrono::seconds(expectedUptimeSecs));
}
