// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "gtest/gtest.h"
#include "analyzer/core.h"
#include "analyzer/system_model.h"
#include "utils/testing_framework.h"

#include <chrono>
#include <cmath>
#include <filesystem>
#include <memory>
#include <string>

class GetSystemDiskIoStatsTest : public ::testing::Test {
protected:
    ProcessAnalyzer analyzer;
    std::filesystem::path originalProcPath;
    std::unique_ptr<MockProc> mockProc;

    GetSystemDiskIoStatsTest() : analyzer("/proc") {}

    void SetUp() override {
        mockProc = std::make_unique<MockProc>("mock_proc_diskio_test");
        originalProcPath = analyzer.getProcPath();
        analyzer.setProcPath(mockProc->getPath());
    }

    void TearDown() override {
        mockProc.reset();
        analyzer.setProcPath(originalProcPath);
    }
};

TEST_F(GetSystemDiskIoStatsTest, ParsesDiskstatsEntry) {
    mockProc->createFileAt("diskstats",
        "   8   0 sda 1000 200 50000 1200 500 100 20000 600 0 800 1800 0 0 0 0 0 0\n");

    auto result = analyzer.getSystemDiskIoStats();
    ASSERT_TRUE(result.has_value());
    const auto& devices = result.value();
    ASSERT_EQ(devices.size(), 1U);
    const DiskIoDeviceStats& dev = devices[0];
    EXPECT_EQ(dev.deviceName, "sda");
    EXPECT_EQ(dev.readsCompleted, 1000U);
    EXPECT_EQ(dev.readsMerged, 200U);
    EXPECT_EQ(dev.sectorsRead, 50000U);
    EXPECT_EQ(dev.readTimeMs, 1200U);
    EXPECT_EQ(dev.writesCompleted, 500U);
    EXPECT_EQ(dev.writesMerged, 100U);
    EXPECT_EQ(dev.sectorsWritten, 20000U);
    EXPECT_EQ(dev.writeTimeMs, 600U);
    EXPECT_EQ(dev.ioInProgress, 0U);
    EXPECT_EQ(dev.ioProgressMs, 800U);
    EXPECT_EQ(dev.ioWeightedTimeMs, 1800U);
}

TEST_F(GetSystemDiskIoStatsTest, ParsesNonZeroIoInProgress) {
    mockProc->createFileAt("diskstats",
        "   8   0 sda 1000 200 50000 1200 500 100 20000 600 3 800 1800 0 0 0 0 0 0\n");

    auto result = analyzer.getSystemDiskIoStats();
    ASSERT_TRUE(result.has_value());
    ASSERT_EQ(result->size(), 1U);
    const DiskIoDeviceStats& dev = (*result)[0];
    EXPECT_EQ(dev.ioInProgress, 3U);
    EXPECT_EQ(dev.ioProgressMs, 800U);
    EXPECT_EQ(dev.ioWeightedTimeMs, 1800U);
}

TEST_F(GetSystemDiskIoStatsTest, ParsesMultipleDevices) {
    mockProc->createFileAt("diskstats",
        "   8   0 sda 1000 200 50000 1200 500 100 20000 600 0 800 1800 0 0 0 0 0 0\n"
        "   8   1 sda1 100 20 5000 120 50 10 2000 60 0 80 180 0 0 0 0 0 0\n");

    auto result = analyzer.getSystemDiskIoStats();
    ASSERT_TRUE(result.has_value());
    ASSERT_EQ(result.value().size(), 2U);
    EXPECT_EQ(result.value()[0].deviceName, "sda");
    EXPECT_EQ(result.value()[1].deviceName, "sda1");
}

TEST_F(GetSystemDiskIoStatsTest, MissingDiskstatsReturnsError) {
    auto result = analyzer.getSystemDiskIoStats();
    EXPECT_FALSE(result.has_value());
}

TEST_F(GetSystemDiskIoStatsTest, RejectsOneBrokenRowAmongDevices) {
    const std::string rows = "8 0 sda 1 2 3 4 5 6 7 8 9 10 11\n"
                             "8 1 sdb 1 2 3 4 5 6 7 8 9 10 ";
    for (const auto* counter : {"", "-1", "11x", "18446744073709551616", "11 bad"}) {
        SCOPED_TRACE(counter);
        mockProc->createFileAt("diskstats", rows + counter + '\n');
        EXPECT_EQ(analyzer.getSystemDiskIoStats(),
                  std::unexpected(utils::make_error_code(utils::UtilsError::analyzerParsingError)));
    }
}

TEST(SystemDiskIoRatesTest, ReturnsNonNegativeRates) {
    ProcessAnalyzer analyzer("/proc");
    auto result = analyzer.getSystemDiskIoRates(std::chrono::milliseconds(1));
    ASSERT_TRUE(result.has_value());
    for (const auto& r : *result) {
        EXPECT_FALSE(r.deviceName.empty());
        EXPECT_GE(r.readsPerSec,          0.0);
        EXPECT_GE(r.writesPerSec,         0.0);
        EXPECT_GE(r.sectorsReadPerSec,    0.0);
        EXPECT_GE(r.sectorsWrittenPerSec, 0.0);
    }
}

TEST(SystemDiskIoRatesTest, MissingDiskstatsReturnsError) {
    MockProc mockProc("mock_proc_disk_io_rates_absent");
    ProcessAnalyzer analyzer(mockProc.getPath());
    auto result = analyzer.getSystemDiskIoRates(std::chrono::milliseconds(1));
    EXPECT_FALSE(result.has_value());
}

TEST(SystemDiskIoRatesTest, ZeroDurationReturnsFiniteRates) {
    ProcessAnalyzer analyzer("/proc");
    auto result = analyzer.getSystemDiskIoRates(std::chrono::milliseconds(0));
    ASSERT_TRUE(result.has_value());
    for (const auto& r : *result) {
        EXPECT_TRUE(std::isfinite(r.readsPerSec));
        EXPECT_TRUE(std::isfinite(r.writesPerSec));
        EXPECT_TRUE(std::isfinite(r.sectorsReadPerSec));
        EXPECT_TRUE(std::isfinite(r.sectorsWrittenPerSec));
    }
}

TEST(SystemDiskIoRatesTest, SameSnapshotGivesZeroRates) {
    MockProc mockProc("mock_proc_disk_io_rates_same_snap");
    ProcessAnalyzer analyzer(mockProc.getPath());
    mockProc.createFileAt("diskstats",
        "   8   0 sda 1000 200 50000 1200 500 100 20000 600 0 800 1800 0 0 0 0 0 0\n");

    auto result = analyzer.getSystemDiskIoRates(std::chrono::milliseconds(1));
    ASSERT_TRUE(result.has_value());
    ASSERT_EQ(result->size(), 1ULL);
    EXPECT_EQ(result->at(0).deviceName, "sda");
    EXPECT_DOUBLE_EQ(result->at(0).readsPerSec,          0.0);
    EXPECT_DOUBLE_EQ(result->at(0).writesPerSec,         0.0);
    EXPECT_DOUBLE_EQ(result->at(0).sectorsReadPerSec,    0.0);
    EXPECT_DOUBLE_EQ(result->at(0).sectorsWrittenPerSec, 0.0);
}

TEST(SystemDiskIoRatesTest, ResultCountMatchesStatCount) {
    MockProc mockProc("mock_proc_disk_io_rates_count");
    ProcessAnalyzer analyzer(mockProc.getPath());
    mockProc.createFileAt("diskstats",
        "   8   0 sda 1000 200 50000 1200 500 100 20000 600 0 800 1800 0 0 0 0 0 0\n"
        "   8   1 sda1 100 20 5000 120 50 10 2000 60 0 80 180 0 0 0 0 0 0\n"
        " 259   0 nvme0n1 300 40 6000 150 90 15 3000 75 0 95 225 0 0 0 0 0 0\n");

    auto statsResult = analyzer.getSystemDiskIoStats();
    ASSERT_TRUE(statsResult.has_value());
    ASSERT_EQ(statsResult->size(), 3ULL);

    auto ratesResult = analyzer.getSystemDiskIoRates(std::chrono::milliseconds(1));
    ASSERT_TRUE(ratesResult.has_value());

    ASSERT_EQ(ratesResult->size(), statsResult->size());
    for (size_t i = 0; i < statsResult->size(); ++i) {
        EXPECT_EQ(ratesResult->at(i).deviceName, statsResult->at(i).deviceName);
    }
}
