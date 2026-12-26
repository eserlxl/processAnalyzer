// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "gtest/gtest.h"
#include "analyzer/core.h"
#include "analyzer/system_model.h"
#include "utils/testing_framework.h"
#include "utils/types.h"

#include <array>
#include <chrono>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>

class GetSystemInfoTest : public ::testing::Test {
protected:
    ProcessAnalyzer analyzer;
    std::filesystem::path originalProcPath;
    std::unique_ptr<MockProc> mockProc;

    static constexpr double kUptimeSecs = 7200.0;
    static constexpr double kIdleSecs = 100.0;

    GetSystemInfoTest() : analyzer("/proc") {}

    void SetUp() override {
        mockProc = std::make_unique<MockProc>("mock_proc_sysinfo_test");
        originalProcPath = analyzer.getProcPath();
        analyzer.setProcPath(mockProc->getPath());
    }

    void TearDown() override {
        mockProc.reset();
        analyzer.setProcPath(originalProcPath);
    }
};

TEST_F(GetSystemInfoTest, ParsesUptimeKernelAndHostname) {
    mockProc->createUptime(kUptimeSecs, kIdleSecs);
    mockProc->createVersion("Linux version 6.1.0-test (gcc) #1 SMP");
    mockProc->createFileAt("sys/kernel/hostname", "testhost\n");

    auto result = analyzer.getSystemInfo();
    ASSERT_TRUE(result.has_value());
    const SystemInfo& info = result.value();
    EXPECT_EQ(info.uptime, std::chrono::seconds(static_cast<long long>(kUptimeSecs)));
    EXPECT_NE(info.kernelVersion.find("6.1.0"), std::string::npos);
    EXPECT_EQ(info.hostname, "testhost");
}

TEST_F(GetSystemInfoTest, ParsesOsNameFromOsRelease) {
    mockProc->createUptime(kUptimeSecs, kIdleSecs);
    mockProc->createVersion("Linux version 6.1.0");
    mockProc->createFileAt("etc/os-release", "NAME=\"Arch Linux\"\nVERSION=rolling\n");

    auto result = analyzer.getSystemInfo();
    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(result.value().osName, "Arch Linux");
}

TEST_F(GetSystemInfoTest, OsNameIsNonEmptyWhenMockOsReleaseAbsent) {
    // <proc>/etc/os-release is read first; /etc/os-release is the fallback when missing,
    // and "Linux" is the sentinel when neither provides a name.
    mockProc->createUptime(kUptimeSecs, kIdleSecs);
    mockProc->createVersion("Linux version 6.1.0");

    auto result = analyzer.getSystemInfo();
    ASSERT_TRUE(result.has_value());
    EXPECT_FALSE(result.value().osName.empty());
}

TEST_F(GetSystemInfoTest, MockOsReleaseOverridesHostAndAcceptsSingleQuotes) {
    mockProc->createUptime(kUptimeSecs, kIdleSecs);
    mockProc->createVersion("Linux version 6.1.0");
    mockProc->createFileAt("etc/os-release", "NAME='Mock Test OS'\nVERSION=1\n");

    auto result = analyzer.getSystemInfo();
    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(result.value().osName, "Mock Test OS");
}

TEST_F(GetSystemInfoTest, MissingUptimeReturnsError) {
    mockProc->createVersion("Linux version 6.1.0");
    auto result = analyzer.getSystemInfo();
    EXPECT_FALSE(result.has_value());
}

TEST_F(GetSystemInfoTest, MissingVersionReturnsError) {
    mockProc->createUptime(kUptimeSecs, kIdleSecs);
    auto result = analyzer.getSystemInfo();
    EXPECT_FALSE(result.has_value());
}

TEST(SystemClockTicksTest, ReturnsPositiveValueOnLinux) {
    auto result = ProcessAnalyzer::getSystemClockTicksPerSecond();
    ASSERT_TRUE(result.has_value());
    EXPECT_GT(result.value(), 0L);
}

TEST(SystemCpuStatsTest, ParsesCpuLine) {
    MockProc mockProc("mock_proc_cpu_stats_test");
    ProcessAnalyzer analyzer(mockProc.getPath());
    // cpu  user nice system idle iowait irq softirq steal guest guestNice
    mockProc.createFileAt("stat",
        "cpu  100 20 50 800 10 5 3 1 0 0\n"
        "cpu0 100 20 50 800 10 5 3 1 0 0\n"
        "ctxt 12345\n");

    auto result = analyzer.getSystemCpuStats();
    ASSERT_TRUE(result.has_value());
    const SystemCpuStats& stats = result.value();
    EXPECT_EQ(stats.user,    100ULL);
    EXPECT_EQ(stats.nice,    20ULL);
    EXPECT_EQ(stats.system,  50ULL);
    EXPECT_EQ(stats.idle,    800ULL);
    EXPECT_EQ(stats.iowait,  10ULL);
    EXPECT_EQ(stats.irq,     5ULL);
    EXPECT_EQ(stats.softirq, 3ULL);
    EXPECT_EQ(stats.steal,   1ULL);
    EXPECT_EQ(stats.guest,   0ULL);
    EXPECT_EQ(stats.guestNice, 0ULL);
}

TEST(SystemCpuStatsTest, MissingStatReturnsError) {
    MockProc mockProc("mock_proc_cpu_stats_absent_test");
    ProcessAnalyzer analyzer(mockProc.getPath());

    auto result = analyzer.getSystemCpuStats();
    EXPECT_FALSE(result.has_value());
}

TEST(SystemCpuStatsTest, MalformedCpuLineReturnsError) {
    MockProc mockProc("mock_proc_cpu_stats_malformed_test");
    ProcessAnalyzer analyzer(mockProc.getPath());
    // cpu line has only 2 numeric fields instead of the 8 required for parsing.
    mockProc.createFileAt("stat", "cpu  100 20\n");

    auto result = analyzer.getSystemCpuStats();
    EXPECT_FALSE(result.has_value());
}

TEST(SystemCpuStatsTest, StatFileWithNoCpuAggregateLineReturnsError) {
    MockProc mockProc("mock_proc_cpu_stats_no_aggregate_test");
    ProcessAnalyzer analyzer(mockProc.getPath());
    // Only per-CPU lines — no "cpu " aggregate line. The loop exits without returning,
    // falling through to the final error return.
    mockProc.createFileAt("stat",
        "cpu0 100 20 50 800 10 5 3 1 0 0\n"
        "cpu1 80 10 40 900 5 2 1 0 0 0\n");

    auto result = analyzer.getSystemCpuStats();
    EXPECT_FALSE(result.has_value());
}

TEST(SystemCpuStatsTest, ParsesCpuLineWithoutOptionalFields) {
    MockProc mockProc("mock_proc_cpu_stats_8field_test");
    ProcessAnalyzer analyzer(mockProc.getPath());
    // Exactly 8 numeric fields — no guest/guestNice; the optional reads fail silently.
    mockProc.createFileAt("stat",
        "cpu  200 30 60 900 15 8 4 2\n"
        "ctxt 99\n");

    auto result = analyzer.getSystemCpuStats();
    ASSERT_TRUE(result.has_value());
    const auto& stats = result.value();
    EXPECT_EQ(stats.user,      200ULL);
    EXPECT_EQ(stats.steal,     2ULL);
    EXPECT_EQ(stats.guest,     0ULL);
    EXPECT_EQ(stats.guestNice, 0ULL);
}

TEST(SystemCpuStatsTest, ParsesCpuLineWithNonZeroGuestFields) {
    MockProc mockProc("mock_proc_cpu_stats_guest_test");
    ProcessAnalyzer analyzer(mockProc.getPath());
    mockProc.createFileAt("stat",
        "cpu  100 20 50 800 10 5 3 1 7 4\n"
        "ctxt 42\n");

    auto result = analyzer.getSystemCpuStats();
    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(result.value().guest,     7ULL);
    EXPECT_EQ(result.value().guestNice, 4ULL);
}

TEST(SystemCpuUsageTest, ReturnsPercentageInRange) {
    // Use real /proc so both snapshots read actual CPU data.
    ProcessAnalyzer analyzer("/proc");
    auto result = analyzer.getSystemCpuUsage(std::chrono::milliseconds(1));
    ASSERT_TRUE(result.has_value());
    EXPECT_GE(result.value().cpuPercentage, 0.0);
    EXPECT_LE(result.value().cpuPercentage, 100.0);
}

TEST(SystemCpuUsageTest, MissingStatReturnsError) {
    MockProc mockProc("mock_proc_cpu_usage_absent_test");
    ProcessAnalyzer analyzer(mockProc.getPath());
    // No stat file — getSystemCpuStats() will fail on the first call.
    auto result = analyzer.getSystemCpuUsage(std::chrono::milliseconds(1));
    EXPECT_FALSE(result.has_value());
}

TEST(PerCpuUsageTest, ReturnsUsageForEachCoreInRange) {
    ProcessAnalyzer analyzer("/proc");
    auto result = analyzer.getPerCpuUsage(std::chrono::milliseconds(1));
    ASSERT_TRUE(result.has_value());
    const PerCpuUsage& usage = result.value();
    EXPECT_FALSE(usage.cpuUsages.empty());
    for (const auto& core : usage.cpuUsages) {
        EXPECT_GE(core.cpuId, 0);
        EXPECT_GE(core.cpuPercentage, 0.0);
        EXPECT_LE(core.cpuPercentage, 100.0);
    }
}

TEST(PerCpuUsageTest, MissingStatReturnsError) {
    MockProc mockProc("mock_proc_per_cpu_usage_absent_test");
    ProcessAnalyzer analyzer(mockProc.getPath());
    auto result = analyzer.getPerCpuUsage(std::chrono::milliseconds(1));
    EXPECT_FALSE(result.has_value());
}

TEST(SystemCpuUsageTest, ReturnZeroWhenStatUnchanged) {
    MockProc mockProc("mock_proc_cpu_usage_zero_delta_test");
    ProcessAnalyzer analyzer(mockProc.getPath());
    mockProc.createFileAt("stat", "cpu  1000 200 500 8000 100 50 30 10 0 0\n");
    auto result = analyzer.getSystemCpuUsage(std::chrono::milliseconds(1));
    ASSERT_TRUE(result.has_value());
    EXPECT_DOUBLE_EQ(result->cpuPercentage, 0.0);
}

TEST(PerCpuUsageTest, ParsesCoreCountAndIdsFromMockData) {
    MockProc mockProc("mock_proc_per_cpu_parse_test");
    ProcessAnalyzer analyzer(mockProc.getPath());
    mockProc.createFileAt("stat",
        "cpu  200 0 100 1600 0 0 0 0 0 0\n"
        "cpu0 120 0 60 800 0 0 0 0 0 0\n"
        "cpu1 80 0 40 800 0 0 0 0 0 0\n");
    auto result = analyzer.getPerCpuUsage(std::chrono::milliseconds(1));
    ASSERT_TRUE(result.has_value());
    ASSERT_EQ(result->cpuUsages.size(), 2ULL);
    EXPECT_EQ(result->cpuUsages[0].cpuId, 0);
    EXPECT_EQ(result->cpuUsages[1].cpuId, 1);
    EXPECT_DOUBLE_EQ(result->cpuUsages[0].cpuPercentage, 0.0);
    EXPECT_DOUBLE_EQ(result->cpuUsages[1].cpuPercentage, 0.0);
}

TEST(NetworkInterfaceRatesTest, ReturnsFourRates) {
    ProcessAnalyzer analyzer("/proc");
    auto result = analyzer.getNetworkInterfaceRates(std::chrono::milliseconds(1));
    ASSERT_TRUE(result.has_value());
    ASSERT_FALSE(result->empty());
    for (const auto& r : *result) {
        EXPECT_FALSE(r.interfaceName.empty());
        EXPECT_GE(r.rxBytesPerSec,   0.0);
        EXPECT_GE(r.txBytesPerSec,   0.0);
        EXPECT_GE(r.rxPacketsPerSec, 0.0);
        EXPECT_GE(r.txPacketsPerSec, 0.0);
    }
}

TEST(NetworkInterfaceRatesTest, MissingNetDevReturnsError) {
    MockProc mockProc("mock_proc_net_rates_absent_test");
    ProcessAnalyzer analyzer(mockProc.getPath());
    auto result = analyzer.getNetworkInterfaceRates(std::chrono::milliseconds(1));
    EXPECT_FALSE(result.has_value());
}

class BrokenProcTextTest : public ::testing::Test {
protected:
    std::unique_ptr<MockProc> mockProc;
    std::unique_ptr<ProcessAnalyzer> analyzer;
    const std::error_code parseError = utils::make_error_code(utils::UtilsError::analyzerParsingError);

    void SetUp() override {
        mockProc = std::make_unique<MockProc>("mock_proc_broken_text_test");
        analyzer = std::make_unique<ProcessAnalyzer>(mockProc->getPath());
    }

    void TearDown() override {
        analyzer.reset();
        mockProc.reset();
    }
};

TEST_F(BrokenProcTextTest, RejectsBrokenUptime) {
    EXPECT_EQ(SystemInfo{}.uptime, std::chrono::seconds{0});
    mockProc->createVersion("Linux version 6.1.0");
    constexpr std::array<std::string_view, 7> badUptimes{
        "bad\n",
        "\n",
        "-1.0 0.0\n",
        "1e30 0.0\n",
        "inf 0.0\n",
        "nan 0.0\n",
        "123abc 0.0\n",
    };
    for (const auto content : badUptimes) {
        mockProc->createFileAt("uptime", std::string(content));
        auto result = analyzer->getSystemInfo();
        ASSERT_FALSE(result.has_value()) << content;
        EXPECT_EQ(result.error(), parseError) << content;
    }
}

TEST_F(BrokenProcTextTest, SkipsBrokenPerCpuLabels) {
    mockProc->createFileAt("stat",
        "cpu  200 0 100 1600 0 0 0 0 0 0\n"
        "cpu999999999999 100 0 50 800 0 0 0 0 0 0\n"
        "cpu0X 100 0 50 800 0 0 0 0 0 0\n"
        "cpu-1 100 0 50 800 0 0 0 0 0 0\n"
        "cpu0 120 0 60 800 0 0 0 0 0 0\n");
    auto mixed = analyzer->getPerCpuUsage(std::chrono::milliseconds(1));
    ASSERT_TRUE(mixed.has_value());
    ASSERT_EQ(mixed->cpuUsages.size(), 1U);
    EXPECT_EQ(mixed->cpuUsages[0].cpuId, 0);
}

TEST_F(BrokenProcTextTest, RejectsBrokenMeminfo) {
    constexpr std::array<std::string_view, 6> badMeminfo{
        "MemTotal: 12 MB\n",
        "MemTotal: 12\n",
        "MemTotal: bad kB\n",
        "MemTotal: 12x kB\n",
        "MemFree: -5 kB\n",
        "SwapTotal: 12 kB extra\n",
    };
    for (const auto content : badMeminfo) {
        mockProc->createFileAt("meminfo", std::string(content));
        auto result = analyzer->getSystemMemoryInfo();
        ASSERT_FALSE(result.has_value()) << content;
        EXPECT_EQ(result.error(), parseError) << content;
    }
}

TEST_F(BrokenProcTextTest, RejectsBrokenLoadAverage) {
    constexpr std::array<std::string_view, 5> badLoadavg{
        "bad 1.0 2.0 1/2 3\n",
        "0.52x 1.0 2.0 1/2 3\n",
        "nan 1.0 2.0 1/2 3\n",
        "inf 1.0 2.0 1/2 3\n",
        "0.52 1.23\n",
    };
    for (const auto content : badLoadavg) {
        mockProc->createFileAt("loadavg", std::string(content));
        auto result = analyzer->getSystemLoadAverage();
        ASSERT_FALSE(result.has_value()) << content;
        EXPECT_EQ(result.error(), parseError) << content;
    }
}

TEST_F(BrokenProcTextTest, RejectsBrokenStatActivityBootTimeAndCpu) {
    constexpr std::array<std::string_view, 5> badActivity{
        "ctxt invalid\n",
        "ctxt 12x\n",
        "processes bad\n",
        "intr bad\n",
        "intr 100 bad 50\n",
    };
    for (const auto content : badActivity) {
        mockProc->createFileAt("stat", std::string(content));
        auto result = analyzer->getSystemActivityStats();
        ASSERT_FALSE(result.has_value()) << content;
        EXPECT_EQ(result.error(), parseError) << content;
    }

    constexpr std::array<std::string_view, 4> badBootTime{
        "btime bad\n",
        "btime 1700000000x\n",
        "btime -5\n",
        "btime 1700000000 extra\n",
    };
    for (const auto content : badBootTime) {
        mockProc->createFileAt("stat", std::string(content));
        auto result = analyzer->getSystemBootTimeUnix();
        ASSERT_FALSE(result.has_value()) << content;
        EXPECT_EQ(result.error(), parseError) << content;
    }

    constexpr std::array<std::string_view, 3> badCpu{
        "cpu  100 0 50 800 0 0 0\n",
        "cpu  100x 0 50 800 0 0 0 0\n",
        "cpu  100 0 50 800 0 0 0 0 bad 0\n",
    };
    for (const auto content : badCpu) {
        mockProc->createFileAt("stat", std::string(content));
        auto result = analyzer->getSystemCpuStats();
        ASSERT_FALSE(result.has_value()) << content;
        EXPECT_EQ(result.error(), parseError) << content;
    }
}

TEST_F(BrokenProcTextTest, RejectsBrokenCpuAffinityList) {
    constexpr int pid = 6100;
    constexpr std::array<std::string_view, 9> badLists{
        "0,broken,3",
        "3-1",
        "0-2000000000",
        "0-2147483647",
        "",
        "0,,2",
        "-1",
        "0-1-2",
        "1a",
    };
    for (const auto list : badLists) {
        mockProc->buildProcess(pid).withName("badcpu").withParent(1)
            .withStatusField("Cpus_allowed_list", std::string(list)).create();
        auto result = analyzer->getProcessCpuAffinity(pid);
        ASSERT_FALSE(result.has_value()) << list;
        EXPECT_EQ(result.error(), parseError) << list;
    }
}

TEST_F(BrokenProcTextTest, RejectsBrokenResourceLimits) {
    constexpr int pid = 6101;
    mockProc->buildProcess(pid).withName("badlim").withParent(1).create();
    const std::string header =
        "Limit                     Soft Limit           Hard Limit           Units     \n";
    constexpr std::array<std::string_view, 6> badRows{
        "Max cpu time              100                  \n",
        "Max cpu time              100\n",
        "Max cpu time                                   unlimited            seconds   \n",
        "Max cpu time              bad                  unlimited            seconds   \n",
        "Max cpu time              unlimited            bad                  seconds   \n",
        "Max cpu time\n",
    };
    for (const auto row : badRows) {
        mockProc->createFileAt(std::to_string(pid) + "/limits", header + std::string(row));
        auto result = analyzer->getProcessResourceLimits(pid);
        ASSERT_FALSE(result.has_value()) << row;
        EXPECT_EQ(result.error(), parseError) << row;
    }
}

TEST_F(BrokenProcTextTest, RejectsBrokenMemoryMaps) {
    constexpr int pid = 6102;
    mockProc->buildProcess(pid).withName("badmap").withParent(1).create();
    constexpr std::array<std::string_view, 6> badRows{
        "7f0000000000-7f0000010000 r-xp nothex 08:01 1234 /usr/bin/ls\n",
        "7f0000000000-7f0000010000 r-xp 00001000 08:01 bad /usr/bin/ls\n",
        "nothex-7f0000010000 r-xp 00001000 08:01 1234 /usr/bin/ls\n",
        "7f0000010000-7f0000000000 r-xp 00001000 08:01 1234 /usr/bin/ls\n",
        "7f0000000000 r-xp 00001000 08:01 1234 /usr/bin/ls\n",
        "7f0000000000-7f0000010000 r-xp\n",
    };
    for (const auto row : badRows) {
        mockProc->createFileAt(std::to_string(pid) + "/maps", std::string(row));
        auto result = analyzer->getProcessMemoryMaps(pid);
        ASSERT_FALSE(result.has_value()) << row;
        EXPECT_EQ(result.error(), parseError) << row;
    }
}
