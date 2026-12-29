// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "gtest/gtest.h"
#include "analyzer/core.h"
#include "analyzer/system_model.h"
#include "utils/scoped_fd.h"
#include "utils/testing_framework.h"

#include <array>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <fcntl.h>
#include <filesystem>
#include <latch>
#include <string>
#include <sys/stat.h>
#include <thread>
#include <unistd.h>

using namespace process_analyzer;

class GetSystemActivityStatsTest : public ::testing::Test {
protected:
    static constexpr unsigned long long kCtxt = 54321;
    static constexpr unsigned long long kProcesses = 678;
    static constexpr unsigned long long kIntrTotal = 1000000;

    MockProc mockProc{"mock_proc_activity_test"};
    ProcessAnalyzer analyzer{mockProc.getPath()};
};

TEST_F(GetSystemActivityStatsTest, ParsesCtxtAndProcesses) {
    MockProc::SystemStatData data;
    data.ctxt = kCtxt;
    data.processes = kProcesses;
    mockProc.createSystemStat(data);

    auto result = analyzer.getSystemActivityStats();
    ASSERT_TRUE(result.has_value());
    const SystemActivityStats& stats = result.value();
    EXPECT_EQ(stats.contextSwitches, kCtxt);
    EXPECT_EQ(stats.processesForked, kProcesses);
}

TEST_F(GetSystemActivityStatsTest, ParsesInterruptsTotal) {
    mockProc.createFileAt("stat",
        "cpu  100 0 50 800 0 0 0 0 0 0\n"
        "intr 1000000 500 200 300\n"
        "ctxt 54321\n"
        "processes 678\n");

    auto result = analyzer.getSystemActivityStats();
    ASSERT_TRUE(result.has_value());
    const SystemActivityStats& stats = result.value();
    EXPECT_EQ(stats.interruptsTotal, kIntrTotal);
    EXPECT_EQ(stats.contextSwitches, kCtxt);
    EXPECT_EQ(stats.processesForked, kProcesses);
}

TEST_F(GetSystemActivityStatsTest, ParsesInterruptsByNumber) {
    mockProc.createFileAt("stat",
        "cpu  100 0 50 800 0 0 0 0 0 0\n"
        "intr 1000000 500 0 300\n"
        "ctxt 54321\n"
        "processes 678\n");

    auto result = analyzer.getSystemActivityStats();
    ASSERT_TRUE(result.has_value());
    const SystemActivityStats& stats = result.value();
    ASSERT_EQ(stats.interruptsByNumber.size(), 3ULL);
    EXPECT_EQ(stats.interruptsByNumber.at(0), 500ULL);
    EXPECT_EQ(stats.interruptsByNumber.at(1), 0ULL);
    EXPECT_EQ(stats.interruptsByNumber.at(2), 300ULL);
}

TEST_F(GetSystemActivityStatsTest, MissingStatReturnsError) {
    auto result = analyzer.getSystemActivityStats();
    EXPECT_FALSE(result.has_value());
}

TEST(SystemActivityRatesTest, ReturnsNonNegativeRates) {
    ProcessAnalyzer analyzer("/proc");
    auto result = analyzer.getSystemActivityRates(std::chrono::milliseconds(1));
    ASSERT_TRUE(result.has_value());
    EXPECT_GE(result->contextSwitchesPerSec, 0.0);
    EXPECT_GE(result->interruptsPerSec,      0.0);
    EXPECT_GE(result->processForkRate,       0.0);
}

TEST(SystemActivityRatesTest, MissingStatReturnsError) {
    MockProc mockProc("mock_proc_activity_rates_absent");
    ProcessAnalyzer analyzer(mockProc.getPath());
    auto result = analyzer.getSystemActivityRates(std::chrono::milliseconds(1));
    EXPECT_FALSE(result.has_value());
}

class SystemRatesTest : public ::testing::Test {
protected:
    static constexpr std::chrono::milliseconds sampleWait{150};
    static constexpr std::chrono::milliseconds fifoHold{150};

    MockProc mockProc{"mock_proc_system_rates"};
    ProcessAnalyzer analyzer{mockProc.getPath()};

    template <typename Fn>
    auto runWithDelayedFifo(
        const std::filesystem::path& relativePath,
        const std::string& firstContent,
        const std::string& secondContent,
        std::chrono::milliseconds betweenReadsDelay,
        Fn&& sampleFn,
        double& totalCallSeconds,
        std::chrono::milliseconds firstReadDelay = {}) {
        const auto fifoPath = analyzer.getProcPath() / relativePath;
        if (relativePath.has_parent_path()) {
            mockProc.createDirectoryAt(relativePath.parent_path());
        }
        constexpr mode_t fifoMode = 0600;
        const auto nextFifo = fifoPath.string() + ".next";
        EXPECT_EQ(::mkfifo(fifoPath.c_str(), fifoMode), 0);
        EXPECT_EQ(::mkfifo(nextFifo.c_str(), fifoMode), 0);

        std::latch ready{1};
        std::atomic<bool> stop{false};
        std::atomic<bool> finished{false};

        auto writeOnce = [&](const std::string& content, bool first) -> bool {
            while (!stop.load(std::memory_order_acquire)) {
                const int rawFd = ::open(fifoPath.c_str(), O_WRONLY | O_NONBLOCK | O_CLOEXEC);
                if (rawFd < 0) {
                    if (errno == ENXIO || errno == EINTR) {
                        std::this_thread::sleep_for(std::chrono::milliseconds(1));
                        continue;
                    }
                    return false;
                }
                utils::ScopedFd fd(rawFd);
                if (first) {
                    // The first reader may still be open when the second write starts.
                    std::filesystem::rename(nextFifo, fifoPath);
                }
                std::this_thread::sleep_for(first ? firstReadDelay : betweenReadsDelay);
                size_t written = 0;
                while (written < content.size()) {
                    const ssize_t n = ::write(fd.get(), content.data() + written, content.size() - written);
                    if (n < 0) {
                        if (errno == EINTR || errno == EAGAIN) {
                            continue;
                        }
                        return false;
                    }
                    written += static_cast<size_t>(n);
                }
                return true;
            }
            return false;
        };

        std::thread writer([&] {
            ready.count_down();
            if (writeOnce(firstContent, true) && writeOnce(secondContent, false)) {
                finished.store(true, std::memory_order_release);
            }
        });

        ready.wait();
        const auto start = std::chrono::steady_clock::now();
        auto result = sampleFn();
        const auto end = std::chrono::steady_clock::now();
        totalCallSeconds = std::chrono::duration<double>(end - start).count();

        stop.store(true, std::memory_order_release);
        writer.join();
        std::filesystem::remove(fifoPath);
        EXPECT_TRUE(finished.load(std::memory_order_acquire));
        return result;
    }

    // The first read gets another text than the second.
    auto runWithReplacedFile(const std::filesystem::path& relativePath, const std::string& firstContent,
                             const std::string& secondContent, const auto& sampleFn) {
        double totalCallSeconds = 0.0;
        auto result = runWithDelayedFifo(relativePath, firstContent, secondContent, std::chrono::milliseconds::zero(),
                                         sampleFn, totalCallSeconds);
        EXPECT_GE(totalCallSeconds, std::chrono::duration<double>(sampleWait).count());
        return result;
    }
};

TEST_F(SystemRatesTest, PerCpuUsageMatchesByIdWhenCpuGoesOfflineAndNewCpuAppears) {
    const std::string sample1 =
        "cpu  700 0 0 2790 0 0 0 0 0 0\n"
        "cpu0 100 0 0 900 0 0 0 0 0 0\n"
        "cpu1 100 0 0 990 0 0 0 0 0 0\n"
        "cpu10 500 0 0 900 0 0 0 0 0 0\n";
    const std::string sample2 =
        "cpu  730 0 20 2900 20 0 0 0 0 0\n"
        "cpu0 120 0 20 920 20 0 0 0 0 0\n"
        "cpu2 400 0 0 600 0 0 0 0 0 0\n"
        "cpu10 510 0 0 990 0 0 0 0 0 0\n";

    constexpr auto noWait = std::chrono::milliseconds::zero();
    double elapsed = 0.0;
    const auto result = runWithDelayedFifo("stat", sample1, sample2, noWait,
        [&] { return analyzer.getPerCpuUsage(noWait); }, elapsed);

    ASSERT_TRUE(result.has_value());
    ASSERT_EQ(result->cpuUsages.size(), 2ULL);
    EXPECT_EQ(result->cpuUsages[0].cpuId, 0);
    EXPECT_DOUBLE_EQ(result->cpuUsages[0].cpuPercentage, 50.0);
    EXPECT_EQ(result->cpuUsages[1].cpuId, 10);
    EXPECT_DOUBLE_EQ(result->cpuUsages[1].cpuPercentage, 10.0);
}

TEST_F(SystemRatesTest, CpuUsageCountsEveryBusyTimeOnce) {
    constexpr std::array cases{
        MockProc::SystemStatData{.user = 5, .idle = 3, .guest = 4}, // Guest times are part of the first two.
        MockProc::SystemStatData{.nice = 5, .idle = 3, .guestNice = 4},
        MockProc::SystemStatData{.system = 5, .idle = 3},
        MockProc::SystemStatData{.idle = 3, .irq = 5},
        MockProc::SystemStatData{.idle = 3, .softirq = 5},
        MockProc::SystemStatData{.idle = 3, .steal = 5},
        MockProc::SystemStatData{.user = 5, .idle = 1, .iowait = 2},
    };
    const auto snapshot = [](const MockProc::SystemStatData& delta) {
        const MockProc::SystemStatData stats{
            .user = 200 + delta.user, .nice = 300 + delta.nice, .system = 100 + delta.system,
            .idle = 400 + delta.idle, .iowait = 500 + delta.iowait, .irq = 10 + delta.irq,
            .softirq = 20 + delta.softirq, .steal = 30 + delta.steal,
            .guest = 1 + delta.guest, .guestNice = 2 + delta.guestNice,
        };
        const auto times = stats.toString() + '\n';
        return "cpu  " + times + "cpu0 " + times;
    };
    const auto first = snapshot({});
    constexpr auto noWait = std::chrono::milliseconds::zero();
    for (const auto& delta : cases) {
        const auto second = snapshot(delta);
        SCOPED_TRACE(second);
        double elapsed = 0.0;
        const auto machine = runWithDelayedFifo("stat", first, second, noWait,
            [&] { return analyzer.getSystemCpuUsage(noWait); }, elapsed);
        ASSERT_TRUE(machine);
        EXPECT_DOUBLE_EQ(machine->cpuPercentage, 62.5);
        constexpr double percentPerTick = 12.5;
        EXPECT_DOUBLE_EQ(machine->ioWaitPercentage, percentPerTick * static_cast<double>(delta.iowait));
        EXPECT_DOUBLE_EQ(machine->stealPercentage, percentPerTick * static_cast<double>(delta.steal));

        const auto perCpu = runWithDelayedFifo("stat", first, second, noWait,
            [&] { return analyzer.getPerCpuUsage(noWait); }, elapsed);
        ASSERT_TRUE(perCpu);
        ASSERT_EQ(perCpu->cpuUsages.size(), 1U);
        EXPECT_DOUBLE_EQ(perCpu->cpuUsages.front().cpuPercentage, 62.5);
    }
}

TEST_F(SystemRatesTest, SystemCpuUsageClampsFallingIowaitToValidRange) {
    const std::string sample1 = "cpu  100 0 0 800 10 0 0 0 0 0\n";
    const std::string sample2 = "cpu  110 0 0 800 5 0 0 0 0 0\n";

    auto result = runWithReplacedFile("stat", sample1, sample2, [&] {
        return analyzer.getSystemCpuUsage(sampleWait);
    });

    ASSERT_TRUE(result.has_value());
    EXPECT_GE(result->cpuPercentage, 0.0);
    EXPECT_LE(result->cpuPercentage, 100.0);
    EXPECT_DOUBLE_EQ(result->cpuPercentage, 100.0);
    EXPECT_EQ(result->ioWaitPercentage, 0.0);
}

TEST_F(SystemRatesTest, PerCpuUsageClampsFallingIowaitToValidRange) {
    const std::string sample1 =
        "cpu  200 0 0 1600 20 0 0 0 0 0\n"
        "cpu0 100 0 0 800 10 0 0 0 0 0\n"
        "cpu1 100 0 0 800 10 0 0 0 0 0\n";
    const std::string sample2 =
        "cpu  220 0 0 1630 10 0 0 0 0 0\n"
        "cpu0 110 0 0 800 5 0 0 0 0 0\n"
        "cpu1 110 0 0 830 5 0 0 0 0 0\n";

    auto result = runWithReplacedFile("stat", sample1, sample2, [&] {
        return analyzer.getPerCpuUsage(sampleWait);
    });

    ASSERT_TRUE(result.has_value());
    ASSERT_EQ(result->cpuUsages.size(), 2ULL);
    EXPECT_EQ(result->cpuUsages[0].cpuId, 0);
    EXPECT_DOUBLE_EQ(result->cpuUsages[0].cpuPercentage, 100.0);
    EXPECT_EQ(result->cpuUsages[1].cpuId, 1);
    EXPECT_DOUBLE_EQ(result->cpuUsages[1].cpuPercentage, 25.0);
}

TEST_F(SystemRatesTest, NetworkRatesZeroRestartedCountersAndOmitUnmatchedInterfaces) {
    const std::string sample1 =
        "Inter-|   Receive                                                |  Transmit\n"
        " face |bytes    packets errs drop fifo frame compressed multicast|bytes    packets errs drop fifo colls carrier compressed\n"
        "  eth0: 1000000    5000    0    0    0     0          0         0 2000000    6000    0    0    0     0       0          0\n"
        "  eth1:    5000      50    0    0    0     0          0         0    5000      50    0    0    0     0       0          0\n";
    const std::string sample2 =
        "Inter-|   Receive                                                |  Transmit\n"
        " face |bytes    packets errs drop fifo frame compressed multicast|bytes    packets errs drop fifo colls carrier compressed\n"
        "  eth2:    9000      90    0    0    0     0          0         0    9000      90    0    0    0     0       0          0\n"
        "  eth0:     100       1    0    0    0     0          0         0     200       2    0    0    0     0       0          0\n";

    auto result = runWithReplacedFile("net/dev", sample1, sample2, [&] {
        return analyzer.getNetworkInterfaceRates(sampleWait);
    });

    ASSERT_TRUE(result.has_value());
    ASSERT_EQ(result->size(), 1ULL);
    EXPECT_EQ(result->at(0).interfaceName, "eth0");
    EXPECT_DOUBLE_EQ(result->at(0).rxBytesPerSec, 0.0);
    EXPECT_DOUBLE_EQ(result->at(0).txBytesPerSec, 0.0);
    EXPECT_DOUBLE_EQ(result->at(0).rxPacketsPerSec, 0.0);
    EXPECT_DOUBLE_EQ(result->at(0).txPacketsPerSec, 0.0);
}

TEST_F(SystemRatesTest, DiskIoRatesZeroRestartedCountersAndOmitUnmatchedDevices) {
    const std::string sample1 =
        "   8  16 sdb 100 0 200 10 100 0 200 10 0 10 20 0 0 0 0 0 0\n"
        "   8   0 sda 10000 0 500000 100 8000 0 400000 100 0 100 200 0 0 0 0 0 0\n";
    const std::string sample2 =
        "   8  32 sdc 500 0 1000 10 500 0 1000 10 0 10 20 0 0 0 0 0 0\n"
        "   8   0 sda 10 0 50 1 8 0 40 1 0 1 2 0 0 0 0 0 0\n";

    auto result = runWithReplacedFile("diskstats", sample1, sample2, [&] {
        return analyzer.getSystemDiskIoRates(sampleWait);
    });

    ASSERT_TRUE(result.has_value());
    ASSERT_EQ(result->size(), 1ULL);
    EXPECT_EQ(result->at(0).deviceName, "sda");
    EXPECT_DOUBLE_EQ(result->at(0).readsPerSec, 0.0);
    EXPECT_DOUBLE_EQ(result->at(0).writesPerSec, 0.0);
    EXPECT_DOUBLE_EQ(result->at(0).sectorsReadPerSec, 0.0);
    EXPECT_DOUBLE_EQ(result->at(0).sectorsWrittenPerSec, 0.0);
}

TEST_F(SystemRatesTest, ActivityRatesZeroRestartedCounters) {
    const std::string sample1 =
        "cpu  100 0 50 800 0 0 0 0 0 0\n"
        "intr 1000000 500 200\n"
        "ctxt 500000\n"
        "processes 2000\n";
    const std::string sample2 =
        "cpu  110 0 55 885 0 0 0 0 0 0\n"
        "intr 100 1 2\n"
        "ctxt 50\n"
        "processes 2\n";

    auto result = runWithReplacedFile("stat", sample1, sample2, [&] {
        return analyzer.getSystemActivityRates(sampleWait);
    });

    ASSERT_TRUE(result.has_value());
    EXPECT_DOUBLE_EQ(result->contextSwitchesPerSec, 0.0);
    EXPECT_DOUBLE_EQ(result->interruptsPerSec, 0.0);
    EXPECT_DOUBLE_EQ(result->processForkRate, 0.0);
}

TEST_F(SystemRatesTest, ActivityRatesUseMeasuredElapsedTime) {
    const std::string sample1 =
        "cpu  100 0 50 800 0 0 0 0 0 0\n"
        "intr 2000 500\n"
        "ctxt 1000\n"
        "processes 100\n";
    const std::string sample2 =
        "cpu  110 0 55 885 0 0 0 0 0 0\n"
        "intr 4000 500\n"
        "ctxt 2000\n"
        "processes 300\n";

    double totalCallSeconds = 0.0;
    auto result = runWithDelayedFifo(
        "stat", sample1, sample2, fifoHold,
        [&] { return analyzer.getSystemActivityRates(std::chrono::milliseconds(1)); },
        totalCallSeconds);

    ASSERT_TRUE(result.has_value());
    ASSERT_GT(totalCallSeconds, 0.0);
    // Requested sleep was 1 ms (which would yield 1,000,000 ctxt/s), while measured time was >= 150 ms.
    EXPECT_GT(result->contextSwitchesPerSec, 0.0);
    EXPECT_LT(result->contextSwitchesPerSec, 50000.0);
    EXPECT_GE(result->contextSwitchesPerSec, (1000.0 / totalCallSeconds) * 0.99);
    EXPECT_NEAR(result->interruptsPerSec, result->contextSwitchesPerSec * 2.0, 1e-6);
    EXPECT_NEAR(result->processForkRate, result->contextSwitchesPerSec * 0.2, 1e-6);
}

TEST_F(SystemRatesTest, DiskIoRatesUseMeasuredElapsedTime) {
    const std::string sample1 =
        "   8  16 sdb 10000 0 50000 100 20000 0 60000 100 0 100 200 0 0 0 0 0 0\n"
        "   8   0 sda 1000 0 5000 100 2000 0 6000 100 0 100 200 0 0 0 0 0 0\n";
    const std::string sample2 =
        "   8   0 sda 2000 0 9000 100 2500 0 8000 100 0 100 200 0 0 0 0 0 0\n"
        "   8  16 sdb 12000 0 58000 100 21000 0 64000 100 0 100 200 0 0 0 0 0 0\n";

    double totalCallSeconds = 0.0;
    auto result = runWithDelayedFifo(
        "diskstats", sample1, sample2, fifoHold,
        [&] { return analyzer.getSystemDiskIoRates(std::chrono::milliseconds(1)); },
        totalCallSeconds);

    ASSERT_TRUE(result.has_value());
    ASSERT_EQ(result->size(), 2ULL);
    ASSERT_GT(totalCallSeconds, 0.0);
    const auto& dev = result->at(0);
    EXPECT_EQ(dev.deviceName, "sda");
    EXPECT_GT(dev.readsPerSec, 0.0);
    EXPECT_LT(dev.readsPerSec, 50000.0);
    EXPECT_GE(dev.readsPerSec, (1000.0 / totalCallSeconds) * 0.99);
    EXPECT_NEAR(dev.writesPerSec, dev.readsPerSec * 0.5, 1e-6);
    EXPECT_NEAR(dev.sectorsReadPerSec, dev.readsPerSec * 4.0, 1e-6);
    EXPECT_NEAR(dev.sectorsWrittenPerSec, dev.readsPerSec * 2.0, 1e-6);
    const auto& other = result->at(1);
    EXPECT_EQ(other.deviceName, "sdb");
    EXPECT_DOUBLE_EQ(other.readsPerSec, dev.readsPerSec * 2.0);
    EXPECT_DOUBLE_EQ(other.writesPerSec, dev.writesPerSec * 2.0);
    EXPECT_DOUBLE_EQ(other.sectorsReadPerSec, dev.sectorsReadPerSec * 2.0);
    EXPECT_DOUBLE_EQ(other.sectorsWrittenPerSec, dev.sectorsWrittenPerSec * 2.0);
}

TEST_F(SystemRatesTest, NetworkRatesUseMeasuredElapsedTime) {
    const std::string sample1 =
        "Inter-|   Receive                                                |  Transmit\n"
        " face |bytes    packets errs drop fifo frame compressed multicast|bytes    packets errs drop fifo colls carrier compressed\n"
        "  eth1:   10000     500    0    0    0     0          0         0   20000     600    0    0    0     0       0          0\n"
        "  eth0:    1000      10    0    0    0     0          0         0    2000      20    0    0    0     0       0          0\n"
        "  eth2: 9007199254740992 1 0 0 0 0 0 0 0 0 0 0 0 0 0 0\n";
    const std::string sample2 =
        "Inter-|   Receive                                                |  Transmit\n"
        " face |bytes    packets errs drop fifo frame compressed multicast|bytes    packets errs drop fifo colls carrier compressed\n"
        "  eth0:    2000      60    0    0    0     0          0         0    5000     120    0    0    0     0       0          0\n"
        "  eth1:   12000     600    0    0    0     0          0         0   26000     800    0    0    0     0       0          0\n"
        "  eth2: 9007199254741057 2 0 0 0 0 0 0 0 0 0 0 0 0 0 0\n";

    double totalCallSeconds = 0.0;
    auto result = runWithDelayedFifo(
        "net/dev", sample1, sample2, fifoHold,
        [&] { return analyzer.getNetworkInterfaceRates(std::chrono::milliseconds(1)); },
        totalCallSeconds, fifoHold);

    ASSERT_TRUE(result.has_value());
    ASSERT_EQ(result->size(), 3ULL);
    // Waiting for the first counters cannot count towards the sample.
    const double maxSampleSeconds = totalCallSeconds - std::chrono::duration<double>(fifoHold).count();
    ASSERT_GT(maxSampleSeconds, 0.0);
    const auto& iface = result->at(0);
    EXPECT_EQ(iface.interfaceName, "eth0");
    EXPECT_GT(iface.rxBytesPerSec, 0.0);
    EXPECT_LT(iface.rxBytesPerSec, 50000.0);
    EXPECT_GE(iface.rxBytesPerSec, (1000.0 / maxSampleSeconds) * 0.99);
    EXPECT_NEAR(iface.txBytesPerSec, iface.rxBytesPerSec * 3.0, 1e-6);
    EXPECT_NEAR(iface.rxPacketsPerSec, iface.rxBytesPerSec * 0.05, 1e-6);
    EXPECT_NEAR(iface.txPacketsPerSec, iface.rxBytesPerSec * 0.1, 1e-6);
    const auto& other = result->at(1);
    EXPECT_EQ(other.interfaceName, "eth1");
    EXPECT_DOUBLE_EQ(other.rxBytesPerSec, iface.rxBytesPerSec * 2.0);
    EXPECT_DOUBLE_EQ(other.txBytesPerSec, iface.txBytesPerSec * 2.0);
    EXPECT_DOUBLE_EQ(other.rxPacketsPerSec, iface.rxPacketsPerSec * 2.0);
    EXPECT_DOUBLE_EQ(other.txPacketsPerSec, iface.txPacketsPerSec * 2.0);
    // Above 2^53, converting both totals to double before subtracting loses a byte.
    const auto& wide = result->at(2);
    EXPECT_EQ(wide.interfaceName, "eth2");
    EXPECT_GT(wide.rxPacketsPerSec, 0.0);
    EXPECT_DOUBLE_EQ(wide.rxBytesPerSec, wide.rxPacketsPerSec * 65.0);
}

TEST_F(SystemRatesTest, NonPositiveDurationReturnsZeroForStaticSnapshots) {
    mockProc.createFileAt("stat",
        "cpu  100 0 50 800 0 0 0 0 0 0\n"
        "intr 2000 500\n"
        "ctxt 1000\n"
        "processes 100\n");
    mockProc.createFileAt("diskstats",
        "   8   0 sda 1000 0 5000 100 2000 0 6000 100 0 100 200 0 0 0 0 0 0\n");
    mockProc.createFileAt("net/dev",
        "Inter-|   Receive                                                |  Transmit\n"
        " face |bytes    packets errs drop fifo frame compressed multicast|bytes    packets errs drop fifo colls carrier compressed\n"
        "  eth0:    1000      10    0    0    0     0          0         0    2000      20    0    0    0     0       0          0\n");

    for (const auto duration : {std::chrono::milliseconds(0), std::chrono::milliseconds(-10)}) {
        auto act = analyzer.getSystemActivityRates(duration);
        ASSERT_TRUE(act.has_value());
        EXPECT_DOUBLE_EQ(act->contextSwitchesPerSec, 0.0);
        EXPECT_DOUBLE_EQ(act->interruptsPerSec, 0.0);
        EXPECT_DOUBLE_EQ(act->processForkRate, 0.0);

        auto disk = analyzer.getSystemDiskIoRates(duration);
        ASSERT_TRUE(disk.has_value());
        ASSERT_EQ(disk->size(), 1ULL);
        EXPECT_DOUBLE_EQ(disk->at(0).readsPerSec, 0.0);
        EXPECT_DOUBLE_EQ(disk->at(0).writesPerSec, 0.0);
        EXPECT_DOUBLE_EQ(disk->at(0).sectorsReadPerSec, 0.0);
        EXPECT_DOUBLE_EQ(disk->at(0).sectorsWrittenPerSec, 0.0);

        auto net = analyzer.getNetworkInterfaceRates(duration);
        ASSERT_TRUE(net.has_value());
        ASSERT_EQ(net->size(), 1ULL);
        EXPECT_DOUBLE_EQ(net->at(0).rxBytesPerSec, 0.0);
        EXPECT_DOUBLE_EQ(net->at(0).txBytesPerSec, 0.0);
        EXPECT_DOUBLE_EQ(net->at(0).rxPacketsPerSec, 0.0);
        EXPECT_DOUBLE_EQ(net->at(0).txPacketsPerSec, 0.0);
    }
}
