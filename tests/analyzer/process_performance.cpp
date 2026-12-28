// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "gtest/gtest.h"
#include "analyzer/core.h"
#include "utils/file.h"
#include "utils/testing_framework.h"
#include "utils/types.h"

#include <cerrno>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>
#include <ranges>
#include <sched.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <thread>
#include <unistd.h>
#include <vector>

TEST(SetProcessPriorityTest, SetsPriorityOnChild) {
    ChildProcess child;
    const ProcessAnalyzer analyzer;
    errno = 0;
    const int initialNice = ::getpriority(PRIO_PROCESS, static_cast<id_t>(child.pid()));
    ASSERT_EQ(errno, 0);

    constexpr int maxNice = 19;
    if (initialNice >= maxNice) {
        GTEST_SKIP() << "Child process is already at maximum nice value";
    }

    const int targetNice = initialNice + 1;
    auto result = analyzer.setProcessPriority(child.pid(), targetNice);
    if (!result.has_value() &&
        result.error() == utils::make_error_code(utils::UtilsError::analyzerPermissionDenied)) {
        GTEST_SKIP() << "setpriority not permitted in this environment";
    }
    ASSERT_TRUE(result.has_value()) << result.error().message();

    errno = 0;
    const int updatedNice = ::getpriority(PRIO_PROCESS, static_cast<id_t>(child.pid()));
    ASSERT_EQ(errno, 0);
    EXPECT_EQ(updatedNice, targetNice);
}

// ── getProcessCpuAffinity ────────────────────────────────────────────────────

TEST(GetProcessCpuAffinityTest, ParsesRange) {
    constexpr int kPid = 5500;
    constexpr int cpuCount = 192;

    MockProc mockProc("mock_proc_affinity_test");
    ProcessAnalyzer analyzer(mockProc.getPath());
    mockProc.buildProcess(kPid).withName("affinproc").withParent(1)
        .withStatusField("Cpus_allowed_list", "0-191").create();

    auto result = analyzer.getProcessCpuAffinity(kPid);
    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(result.value().cpus, std::ranges::to<std::vector>(std::views::iota(0, cpuCount)));
}

TEST(GetProcessCpuAffinityTest, AbsentPidReturnsError) {
    MockProc mockProc("mock_proc_affinity_absent_test");
    ProcessAnalyzer analyzer(mockProc.getPath());

    constexpr int kAbsentPid = 99999;
    auto result = analyzer.getProcessCpuAffinity(kAbsentPid);
    EXPECT_FALSE(result.has_value());
}

TEST(GetProcessCpuAffinityTest, MissingFieldReturnsParsingError) {
    constexpr int kPid = 5501;

    MockProc mockProc("mock_proc_affinity_nofield_test");
    ProcessAnalyzer analyzer(mockProc.getPath());
    // Process exists but status has no Cpus_allowed_list field.
    mockProc.buildProcess(kPid).withName("affinproc2").withParent(1).create();

    auto result = analyzer.getProcessCpuAffinity(kPid);
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error(), utils::make_error_code(utils::UtilsError::analyzerParsingError));
}

TEST(GetProcessCpuAffinityTest, ParsesCommaSeparatedList) {
    constexpr int kPid = 5502;

    MockProc mockProc("mock_proc_affinity_comma_test");
    ProcessAnalyzer analyzer(mockProc.getPath());
    mockProc.buildProcess(kPid).withName("commaproc").withParent(1)
        .withStatusField("Cpus_allowed_list", "0,2,4").create();

    auto result = analyzer.getProcessCpuAffinity(kPid);
    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(result.value().cpus, (std::vector<int>{0, 2, 4}));
}

TEST(GetProcessCpuAffinityTest, ParsesMixedRangeAndCommaList) {
    constexpr int kPid = 5503;

    MockProc mockProc("mock_proc_affinity_mixed_test");
    ProcessAnalyzer analyzer(mockProc.getPath());
    mockProc.buildProcess(kPid).withName("mixedproc").withParent(1)
        .withStatusField("Cpus_allowed_list", "0-2,4,6-7").create();

    auto result = analyzer.getProcessCpuAffinity(kPid);
    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(result.value().cpus, (std::vector<int>{0, 1, 2, 4, 6, 7}));
}

TEST(GetProcessCpuAffinityTest, RemovesDuplicatesAndSorts) {
    constexpr int kPid = 5504;

    MockProc mockProc("mock_proc_affinity_dup_test");
    ProcessAnalyzer analyzer(mockProc.getPath());
    mockProc.buildProcess(kPid).withName("dupproc").withParent(1)
        .withStatusField("Cpus_allowed_list", "2,0,2,0-2").create();

    auto result = analyzer.getProcessCpuAffinity(kPid);
    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(result.value().cpus, (std::vector<int>{0, 1, 2}));
}

// ── setProcessCpuAffinity ────────────────────────────────────────────────────

TEST(SetProcessCpuAffinityTest, SetsExactlyTheGivenCpus) {
    const ChildProcess child;
    const auto cpusOfKernel = [&] {
        cpu_set_t mask;
        CPU_ZERO(&mask);
        EXPECT_EQ(::sched_getaffinity(child.pid(), sizeof(mask), &mask), 0);
        std::vector<int> cpus;
        for (int cpu = 0; cpu < CPU_SETSIZE; ++cpu) {
            if (CPU_ISSET(static_cast<size_t>(cpu), &mask) != 0) cpus.push_back(cpu);
        }
        return cpus;
    };
    const auto allowed = cpusOfKernel();
    ASSERT_FALSE(allowed.empty());

    const ProcessAnalyzer analyzer;
    for (const auto& cpus : {std::vector{allowed.front()}, allowed}) {
        const auto result = analyzer.setProcessCpuAffinity(child.pid(), CpuSet{cpus});
        if (result == std::unexpected(utils::make_error_code(utils::UtilsError::analyzerPermissionDenied))) {
            GTEST_SKIP() << "sched_setaffinity not permitted in this environment";
        }
        ASSERT_TRUE(result.has_value()) << result.error().message();
        EXPECT_EQ(cpusOfKernel(), cpus);
    }
}

// ── getProcessCpuUsage ────────────────────────────────────────────────────────

TEST(ProcessCpuUsageTest, ReturnsPercentageInRangeForSelf) {
    ProcessAnalyzer analyzer("/proc");
    const auto selfPid = static_cast<int>(::getpid());
    auto result = analyzer.getProcessCpuUsage(selfPid, std::chrono::milliseconds(1));
    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(result.value().pid, selfPid);
    EXPECT_GE(result.value().cpuPercentage, 0.0);
    EXPECT_LE(result.value().cpuPercentage, 100.0);
}

TEST(ProcessCpuUsageTest, AbsentPidReturnsError) {
    MockProc mockProc("mock_proc_cpu_usage_pid_absent_test");
    ProcessAnalyzer analyzer(mockProc.getPath());
    constexpr int kAbsentPid = 77777;
    auto result = analyzer.getProcessCpuUsage(kAbsentPid, std::chrono::milliseconds(1));
    EXPECT_FALSE(result.has_value());
}

// ── getProcessDiskIoUsage ─────────────────────────────────────────────────────

TEST(ProcessDiskIoUsageTest, ReturnsNonNegativeRatesForSelf) {
    ProcessAnalyzer analyzer("/proc");
    const auto selfPid = static_cast<int>(::getpid());
    auto result = analyzer.getProcessDiskIoUsage(selfPid, std::chrono::milliseconds(1));
    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(result.value().pid, selfPid);
    EXPECT_GE(result.value().readBytesPerSec, 0LL);
    EXPECT_GE(result.value().writeBytesPerSec, 0LL);
}

TEST(ProcessDiskIoUsageTest, AbsentPidReturnsError) {
    MockProc mockProc("mock_proc_disk_io_pid_absent_test");
    ProcessAnalyzer analyzer(mockProc.getPath());
    constexpr int kAbsentPid = 77778;
    auto result = analyzer.getProcessDiskIoUsage(kAbsentPid, std::chrono::milliseconds(1));
    EXPECT_FALSE(result.has_value());
}

// ── getAllProcessesCpuUsage ───────────────────────────────────────────────────

TEST(AllProcessesCpuUsageTest, ReturnsNonEmptyVectorInRange) {
    ProcessAnalyzer analyzer("/proc");
    auto result = analyzer.getAllProcessesCpuUsage(std::chrono::milliseconds(1));
    ASSERT_TRUE(result.has_value());
    EXPECT_FALSE(result->empty());
    for (const auto& entry : *result) {
        EXPECT_GE(entry.cpuPercentage, 0.0);
        EXPECT_LE(entry.cpuPercentage, 100.0);
    }
}

TEST(AllProcessesCpuUsageTest, EmptyMockProcReturnsEmptyVector) {
    MockProc mockProc("mock_proc_all_cpu_empty_test");
    ProcessAnalyzer analyzer(mockProc.getPath());
    mockProc.createFileAt("stat", "cpu  1000 0 500 8000 100 50 30 10 0 0\n");
    auto result = analyzer.getAllProcessesCpuUsage(std::chrono::milliseconds(1));
    ASSERT_TRUE(result.has_value());
    EXPECT_TRUE(result->empty());
}

// ── getAllProcessesDiskIoUsage ────────────────────────────────────────────────

TEST(AllProcessesDiskIoUsageTest, ReturnsNonNegativeRatesInRange) {
    ProcessAnalyzer analyzer("/proc");
    auto result = analyzer.getAllProcessesDiskIoUsage(std::chrono::milliseconds(1));
    ASSERT_TRUE(result.has_value());
    EXPECT_FALSE(result->empty());
    for (const auto& entry : *result) {
        EXPECT_GE(entry.readBytesPerSec, 0LL);
        EXPECT_GE(entry.writeBytesPerSec, 0LL);
    }
}

TEST(AllProcessesDiskIoUsageTest, EmptyMockProcReturnsEmptyVector) {
    MockProc mockProc("mock_proc_all_disk_empty_test");
    ProcessAnalyzer analyzer(mockProc.getPath());
    auto result = analyzer.getAllProcessesDiskIoUsage(std::chrono::milliseconds(1));
    ASSERT_TRUE(result.has_value());
    EXPECT_TRUE(result->empty());
}

namespace {

using UsageSamplingTest = MockProcTest;
constexpr int samplePid = 123;
constexpr std::chrono::milliseconds sampleWait{1};

// The first read of the file waits at a FIFO until the change is made, so the second one always sees it.
auto sampleWithChange(const fs::path& file, auto change, auto sample) {
    const auto first = utils::readTextFile(file).value();
    fs::remove(file);
    EXPECT_EQ(::mkfifo(file.c_str(), 0600), 0);
    std::jthread writer([&] {
        std::ofstream fifo(file);
        fifo << first;
        change();
    });
    return sample();
}

TEST_F(UsageSamplingTest, ReusedPidIsLostForSingleCallsAndSkippedInBulk) {
    const ProcessAnalyzer analyzer(mockRootPath);
    mockProc->createSystemStat(MockProc::SystemStatData{});
    mockProc->createIo(samplePid, {.readBytes = 1});
    constexpr int laterPid = samplePid + 1;
    mockProc->buildProcess(laterPid).create();
    const auto dir = mockRootPath / std::to_string(samplePid);
    const auto sample = [&](auto read) {
        MockProc::ProcStatData stat{.pid = samplePid, .comm = "worker", .starttime = 1};
        mockProc->createStat(samplePid, stat);
        ++stat.starttime;
        mockProc->createProcFile(samplePid, "next", stat.toString());
        return sampleWithChange(dir / "stat", [&] { fs::rename(dir / "next", dir / "stat"); }, read);
    };

    const auto missing = utils::make_error_code(utils::UtilsError::analyzerProcessNotFound);
    const auto cpu = sample([&] { return analyzer.getProcessCpuUsage(samplePid, sampleWait); });
    ASSERT_FALSE(cpu);
    EXPECT_EQ(cpu.error(), missing);
    const auto io = sample([&] { return analyzer.getProcessDiskIoUsage(samplePid, sampleWait); });
    ASSERT_FALSE(io);
    EXPECT_EQ(io.error(), missing);
    const auto allCpu = sample([&] { return analyzer.getAllProcessesCpuUsage(sampleWait); }).value();
    ASSERT_EQ(allCpu.size(), 1U);
    EXPECT_EQ(allCpu.front().pid, laterPid);
    const auto allIo = sample([&] { return analyzer.getAllProcessesDiskIoUsage(sampleWait); }).value();
    ASSERT_EQ(allIo.size(), 1U);
    EXPECT_EQ(allIo.front().pid, laterPid);
}

TEST_F(UsageSamplingTest, SkipsProcessesThatEndedBeforeTheSample) {
    const ProcessAnalyzer analyzer(mockRootPath);
    mockProc->createSystemStat(MockProc::SystemStatData{});
    constexpr int endedPid = samplePid - 1;
    constexpr int otherPid = samplePid - 2;
    mockProc->buildProcess(samplePid).create();
    mockProc->buildProcess(otherPid).create();
    const auto usages = analyzer.getProcessUsage({samplePid, endedPid, otherPid}, sampleWait);
    ASSERT_TRUE(usages);
    ASSERT_EQ(usages->size(), 2U);
    EXPECT_EQ(usages->front().pid, samplePid);
    EXPECT_EQ(usages->back().pid, otherPid);

    // Without any process there is nothing to wait for.
    constexpr std::chrono::seconds longWait{2};
    const auto start = std::chrono::steady_clock::now();
    const auto none = analyzer.getProcessUsage({endedPid}, longWait);
    EXPECT_TRUE(none && none->empty());
    EXPECT_LT(std::chrono::steady_clock::now() - start, longWait);
}

TEST_F(UsageSamplingTest, ReportsDescriptorExhaustionOnSecondScan) {
    const ProcessAnalyzer analyzer(mockRootPath);
    mockProc->buildProcess(samplePid).withIoStats({.readBytes = 1}).create();
    const auto io = mockRootPath / std::to_string(samplePid) / "io";
    EXPECT_EXIT({
        const auto usage = sampleWithChange(io, [] {
            const rlimit none{};
            if (::setrlimit(RLIMIT_NOFILE, &none) != 0) ::_exit(EXIT_FAILURE);
        }, [&] { return analyzer.getAllProcessesDiskIoUsage(sampleWait); });
        ::_exit(usage == std::unexpected(std::errc::too_many_files_open) ? EXIT_SUCCESS : EXIT_FAILURE);
    }, testing::ExitedWithCode(EXIT_SUCCESS), "");
}

TEST_F(UsageSamplingTest, UnchangedUserAndKernelTicksGiveZeroCpuUsage) {
    const ProcessAnalyzer analyzer(mockRootPath);
    mockProc->createSystemStat(MockProc::SystemStatData{});
    constexpr int otherPid = samplePid + 1;
    mockProc->createStat(samplePid, {.pid = samplePid, .comm = "worker", .utime = 2, .stime = 1});
    mockProc->createStat(otherPid, {.pid = otherPid, .comm = "other", .utime = 1, .stime = 2});

    const auto usages = analyzer.getAllProcessesCpuUsage(sampleWait);
    ASSERT_TRUE(usages);
    ASSERT_EQ(usages->size(), 2U);
    for (const auto& usage : *usages) {
        EXPECT_EQ(usage.cpuPercentage, 0.0) << usage.pid;
    }
}

TEST_F(UsageSamplingTest, CpuAndIoUseTheTimeBetweenTheirOwnReads) {
    const ProcessAnalyzer analyzer(mockRootPath);
    constexpr unsigned int cpuCount = 2;
    mockProc->createFileAt("stat", "cpu  0 0 0 0\ncpu0 0 0 0 0\ncpu10 0 0 0 0\n"); // CPUs 1 to 9 are offline.
    MockProc::ProcStatData stat{.pid = samplePid, .comm = "worker", .starttime = 1};
    mockProc->createStat(samplePid, stat);
    stat.utime += 1;
    stat.stime += 2;
    mockProc->createProcFile(samplePid, "stat.next", stat.toString());
    constexpr unsigned long bytes = 10000;
    constexpr unsigned long long firstBytes = 0xFFFF'F000; // The second count needs more than 32 bits.
    mockProc->createIo(samplePid, {.readBytes = firstBytes, .writeBytes = firstBytes});

    const auto dir = mockRootPath / std::to_string(samplePid);
    const auto nextIo = dir / "io.next";
    ASSERT_EQ(::mkfifo(nextIo.c_str(), 0600), 0);
    using Clock = std::chrono::steady_clock;
    constexpr std::chrono::milliseconds firstDelay{20};
    const auto start = Clock::now();
    Clock::time_point firstIo;
    std::chrono::duration<double> maxCpuTime{};
    std::jthread writer([&] {
        std::ofstream second(nextIo);
        // Both stat reads are complete. Keep the I/O interval longer even under load.
        maxCpuTime = Clock::now() - start;
        std::this_thread::sleep_for(2 * maxCpuTime);
        second << MockProc::ProcIoStats{.readBytes = firstBytes + bytes, .writeBytes = firstBytes + bytes}.toString();
    });
    const auto usages = sampleWithChange(dir / "io", [&] {
        fs::rename(dir / "stat.next", dir / "stat");
        fs::remove(dir / "io");
        fs::create_hard_link(nextIo, dir / "io");
        std::this_thread::sleep_for(firstDelay);
        firstIo = Clock::now();
    }, [&] { return analyzer.getProcessUsage({samplePid}, sampleWait); });
    writer.join();
    const std::chrono::duration<double> maxIoTime = Clock::now() - firstIo;

    ASSERT_TRUE(usages);
    ASSERT_EQ(usages->size(), 1U);
    const auto& usage = usages->front();
    EXPECT_EQ(usage.startTimeTicks, stat.starttime);
    const auto ticks = ProcessAnalyzer::getSystemClockTicksPerSecond().value();
    const double percentPerTick = 100.0 / (static_cast<double>(ticks) * cpuCount);
    EXPECT_GE(usage.cpuPercentage, 3 * percentPerTick / maxCpuTime.count());
    EXPECT_LE(usage.cpuPercentage, 3 * percentPerTick / std::chrono::duration<double>(firstDelay).count());
    ASSERT_TRUE(usage.ioAvailable);
    EXPECT_GE(usage.readBytesPerSec, static_cast<long long>(bytes / maxIoTime.count()));
    EXPECT_LE(usage.readBytesPerSec, bytes / (2 * maxCpuTime.count()));
    EXPECT_EQ(usage.writeBytesPerSec, usage.readBytesPerSec);
}

TEST_F(UsageSamplingTest, FallingCountersGiveZeroAndLargeRatesStayNonNegative) {
    const ProcessAnalyzer analyzer(mockRootPath);
    mockProc->createSystemStat(MockProc::SystemStatData{});
    MockProc::ProcStatData stat{.pid = samplePid, .comm = "worker", .utime = 1};
    mockProc->createStat(samplePid, stat);
    mockProc->createIo(samplePid, {.readBytes = 1});
    stat.utime = 0;
    mockProc->createProcFile(samplePid, "stat.next", stat.toString());
    mockProc->createProcFile(samplePid, "io.next", "read_bytes: 0\nwrite_bytes: 9223372036854775807\n");
    const auto dir = mockRootPath / std::to_string(samplePid);
    const auto usages = sampleWithChange(dir / "io", [&] {
        fs::rename(dir / "stat.next", dir / "stat");
        fs::rename(dir / "io.next", dir / "io");
    }, [&] { return analyzer.getProcessUsage({samplePid}, sampleWait); });

    ASSERT_TRUE(usages);
    ASSERT_EQ(usages->size(), 1U);
    EXPECT_EQ(usages->front().cpuPercentage, 0.0);
    EXPECT_EQ(usages->front().readBytesPerSec, 0);
    EXPECT_GT(usages->front().writeBytesPerSec, 0);
}

TEST_F(UsageSamplingTest, CpuShareEndsAtTheWholeMachine) {
    const ProcessAnalyzer analyzer(mockRootPath);
    mockProc->createSystemStat(MockProc::SystemStatData{});
    const auto dir = mockRootPath / std::to_string(samplePid);
    const auto sample = [&](auto read) {
        MockProc::ProcStatData stat{.pid = samplePid, .comm = "worker"};
        mockProc->createStat(samplePid, stat);
        constexpr unsigned long hoursOfTicks = 1'000'000;
        stat.utime = hoursOfTicks;
        mockProc->createProcFile(samplePid, "next", stat.toString());
        return sampleWithChange(dir / "stat", [&] { fs::rename(dir / "next", dir / "stat"); }, read);
    };
    const auto usage = sample([&] { return analyzer.getProcessCpuUsage(samplePid, sampleWait); });
    ASSERT_TRUE(usage);
    EXPECT_EQ(usage->cpuPercentage, 100.0);
    const auto all = sample([&] { return analyzer.getAllProcessesCpuUsage(sampleWait); });
    ASSERT_TRUE(all);
    ASSERT_EQ(all->size(), 1U);
    EXPECT_EQ(all->front().pid, samplePid);
    EXPECT_EQ(all->front().cpuPercentage, 100.0);
    const auto disk = sample([&] {
        return analyzer.getProcessUsage({samplePid}, sampleWait, ProcessUsageMode::diskIo);
    });
    ASSERT_TRUE(disk);
    ASSERT_EQ(disk->size(), 1U);
    EXPECT_EQ(disk->front().cpuPercentage, 0.0); // This mode does not count the CPUs.
}

TEST_F(UsageSamplingTest, DiskFunctionsReportReadsAndWritesSeparately) {
    const ProcessAnalyzer analyzer(mockRootPath);
    mockProc->buildProcess(samplePid).create();
    const auto io = mockRootPath / std::to_string(samplePid) / "io";
    const auto sample = [&](auto read) {
        // Writes grow faster even though the cumulative read count is larger.
        constexpr unsigned long block = 4096;
        mockProc->createIo(samplePid, {.readBytes = 3 * block, .writeBytes = block});
        return sampleWithChange(io, [&] {
            fs::remove(io);
            mockProc->createIo(samplePid, {.readBytes = 4 * block, .writeBytes = 3 * block});
        }, read);
    };

    const auto single = sample([&] { return analyzer.getProcessDiskIoUsage(samplePid, sampleWait); });
    ASSERT_TRUE(single);
    const auto all = sample([&] { return analyzer.getAllProcessesDiskIoUsage(sampleWait); });
    ASSERT_TRUE(all);
    ASSERT_EQ(all->size(), 1U);
    for (const auto& usage : {*single, all->front()}) {
        EXPECT_TRUE(usage.ioAvailable);
        EXPECT_GT(usage.readBytesPerSec, 0);
        EXPECT_GT(usage.writeBytesPerSec, usage.readBytesPerSec);
    }

    mockProc->createSystemStat(MockProc::SystemStatData{});
    const auto cpu = analyzer.getProcessUsage({samplePid}, sampleWait, ProcessUsageMode::cpu);
    ASSERT_TRUE(cpu);
    ASSERT_EQ(cpu->size(), 1U);
    EXPECT_FALSE(cpu->front().ioAvailable); // This mode does not read the counters.
}

TEST_F(UsageSamplingTest, IoReadableOnlyOnSecondReadIsUnavailable) {
    const ProcessAnalyzer analyzer(mockRootPath);
    mockProc->buildProcess(samplePid).create();
    mockProc->createSystemStat(MockProc::SystemStatData{});
    // The system stat read falls between the two process samples.
    const auto usages = sampleWithChange(mockRootPath / "stat", [&] {
        mockProc->createIo(samplePid, {.readBytes = 1, .writeBytes = 2});
    }, [&] { return analyzer.getProcessUsage({samplePid}, sampleWait); });

    ASSERT_TRUE(usages);
    ASSERT_EQ(usages->size(), 1U);
    EXPECT_FALSE(usages->front().ioAvailable);
    EXPECT_EQ(usages->front().readBytesPerSec, 0);
    EXPECT_EQ(usages->front().writeBytesPerSec, 0);
}

TEST_F(UsageSamplingTest, IoDeniedOnSecondReadIsUnavailable) {
    if (::geteuid() == 0) GTEST_SKIP() << "Root can read locked files";
    const ProcessAnalyzer analyzer(mockRootPath);
    mockProc->buildProcess(samplePid).withIoStats({.readBytes = 1}).create();
    const auto dir = mockRootPath / std::to_string(samplePid);
    mockProc->createProcFile(samplePid, "next", MockProc::ProcIoStats{}.toString());
    fs::permissions(dir / "next", fs::perms::none);
    const auto usages = sampleWithChange(dir / "io", [&] {
        fs::rename(dir / "next", dir / "io");
    }, [&] { return analyzer.getProcessUsage({samplePid}, sampleWait, ProcessUsageMode::diskIo); });

    ASSERT_TRUE(usages);
    ASSERT_EQ(usages->size(), 1U);
    EXPECT_FALSE(usages->front().ioAvailable);
    EXPECT_EQ(usages->front().readBytesPerSec, 0);
}

} // namespace
