// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "gtest/gtest.h"
#include "analyzer/core.h"
#include "analyzer/system_model.h"
#include "utils/testing_framework.h" // For MockProc

#include <vector>
#include <string>
#include <filesystem>
#include <memory>
#include <unistd.h>

// Test suite for ProcessAnalyzer::getNetworkInterfaceStats
class GetNetworkInterfaceStatsTest : public ::testing::Test {
protected:
    ProcessAnalyzer analyzer;
    std::filesystem::path originalProcPath;
    std::unique_ptr<MockProc> mockProc;

    GetNetworkInterfaceStatsTest() : analyzer("/proc") {}

    void SetUp() override {
        mockProc = std::make_unique<MockProc>("mock_proc_net_stats_test");
        originalProcPath = analyzer.getProcPath();
        analyzer.setProcPath(mockProc->getPath());
        mockProc->createDirectoryAt("net");
    }

    void TearDown() override {
        mockProc.reset();
        analyzer.setProcPath(originalProcPath);
    }
};

TEST_F(GetNetworkInterfaceStatsTest, ParsesValidDevFile) {
    std::string mockDevContent = 
        "Inter-|   Receive                                                |  Transmit\n"
        " face |bytes    packets errs drop fifo frame compressed multicast|bytes    packets errs drop fifo colls carrier compressed\n"
        "    lo: 16186026  163821    0    0    0     0          0         0 16186026  163821    0    0    0     0       0          0\n"
        "  eth0: 12345678    1000    1    2    3     4          5         6 87654321    2000    7    8    9    10      11          12\n";
    
    mockProc->createFileAt("net/dev", mockDevContent);

    auto statsResult = analyzer.getNetworkInterfaceStats();
    ASSERT_TRUE(statsResult.has_value());
    const auto& stats = statsResult.value();

    ASSERT_EQ(stats.size(), 2);
    
    // Check lo
    const auto& lo = stats[0];
    EXPECT_EQ(lo.interfaceName, "lo");
    EXPECT_EQ(lo.rxBytes, 16186026);
    EXPECT_EQ(lo.rxPackets, 163821);
    EXPECT_EQ(lo.txBytes, 16186026);
    
    // Check eth0
    const auto& eth0 = stats[1];
    EXPECT_EQ(eth0.interfaceName, "eth0");
    EXPECT_EQ(eth0.rxBytes, 12345678);
    EXPECT_EQ(eth0.rxPackets, 1000);
    EXPECT_EQ(eth0.rxErrors, 1);
    EXPECT_EQ(eth0.rxDropped, 2);
    EXPECT_EQ(eth0.txBytes, 87654321);
    EXPECT_EQ(eth0.txPackets, 2000);
    EXPECT_EQ(eth0.txErrors, 7);
    EXPECT_EQ(eth0.txDropped, 8);
}

TEST_F(GetNetworkInterfaceStatsTest, HandlesMissingFile) {
    auto statsResult = analyzer.getNetworkInterfaceStats();
    ASSERT_FALSE(statsResult.has_value());
    EXPECT_EQ(statsResult.error().value(), static_cast<int>(utils::UtilsError::fileNotFound));
}

TEST_F(GetNetworkInterfaceStatsTest, ReportsPermissionDeniedForLockedFile) {
    if (::geteuid() == 0) GTEST_SKIP() << "Root can read locked files";

    mockProc->createFileAt("net/dev", "");
    fs::permissions(analyzer.getProcPath() / "net/dev", fs::perms::none);
    const auto stats = analyzer.getNetworkInterfaceStats();
    ASSERT_FALSE(stats);
    EXPECT_EQ(stats.error(), utils::UtilsError::permissionDenied);
}

TEST_F(GetNetworkInterfaceStatsTest, RejectsOneBrokenRowAmongInterfaces) {
    const std::string rows = "header\nheader\nlo: 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15 16\n"
                             "eth0: 1 2 3 4 5 6 7 8 9 10 11 ";
    for (const auto* counter : {"", "-1", "12x", "18446744073709551616", "12 13 14 15 bad", "12\nwlan0 1 2"}) {
        SCOPED_TRACE(counter);
        mockProc->createFileAt("net/dev", rows + counter + '\n');
        EXPECT_EQ(analyzer.getNetworkInterfaceStats(),
                  std::unexpected(utils::make_error_code(utils::UtilsError::analyzerParsingError)));
    }
}

TEST_F(GetNetworkInterfaceStatsTest, HandlesEmptyFile) {
    mockProc->createFileAt("net/dev", "");
    auto statsResult = analyzer.getNetworkInterfaceStats();
    ASSERT_FALSE(statsResult.has_value());
    // Expect analyzerParsingError because it's empty
    EXPECT_EQ(statsResult.error().value(), static_cast<int>(utils::UtilsError::analyzerParsingError)); 
}

TEST_F(GetNetworkInterfaceStatsTest, ParsesWideCountersGeneratedByMockProc) {
    constexpr unsigned long long wideRxBytes = 1234567890ULL;
    constexpr unsigned long long wideRxPackets = 9876543210ULL;
    constexpr unsigned long long wideRxErrs = 123456ULL;
    constexpr unsigned long long wideRxDrop = 654321ULL;
    constexpr unsigned long long wideTxBytes = 1122334455ULL;
    constexpr unsigned long long wideTxPackets = 5544332211ULL;
    constexpr unsigned long long wideTxErrs = 77777ULL;
    constexpr unsigned long long wideTxDrop = 88888ULL;

    MockProc::NetDevStats wide;
    wide.interface = "enp0s31f6";
    wide.rx_bytes = wideRxBytes;
    wide.rx_packets = wideRxPackets;
    wide.rx_errs = wideRxErrs;
    wide.rx_drop = wideRxDrop;
    wide.tx_bytes = wideTxBytes;
    wide.tx_packets = wideTxPackets;
    wide.tx_errs = wideTxErrs;
    wide.tx_drop = wideTxDrop;

    mockProc->createNetDev({wide});

    auto statsResult = analyzer.getNetworkInterfaceStats();
    ASSERT_TRUE(statsResult.has_value());
    ASSERT_EQ(statsResult.value().size(), 1U);

    const auto& dev = statsResult.value()[0];
    EXPECT_EQ(dev.interfaceName, "enp0s31f6");
    EXPECT_EQ(dev.rxBytes, wideRxBytes);
    EXPECT_EQ(dev.rxPackets, wideRxPackets);
    EXPECT_EQ(dev.rxErrors, wideRxErrs);
    EXPECT_EQ(dev.rxDropped, wideRxDrop);
    EXPECT_EQ(dev.txBytes, wideTxBytes);
    EXPECT_EQ(dev.txPackets, wideTxPackets);
    EXPECT_EQ(dev.txErrors, wideTxErrs);
    EXPECT_EQ(dev.txDropped, wideTxDrop);
}
